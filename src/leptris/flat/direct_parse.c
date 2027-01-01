/* flat/direct_parse.c — Single-pass parse into LeptrisElement tree
 * (TODO 147 Phase A).
 *
 * This is the pugixml-style parser: scan XML once, write LeptrisElement
 * records directly. No FlatDoc intermediate, no promote pass.
 *
 * Key techniques:
 *   1. Upfront bulk allocation: estimate element count, malloc one block
 *   2. Zero-copy names: NUL-terminate in-place in the buffer copy
 *   3. Direct edge wiring: set compact-pointer offsets via pointer
 *      arithmetic (no function call, no overflow table)
 *   4. Lookup tables: single-byte char classification (no branch chains)
 *   5. memchr for text scanning: libc vectorized search
 *
 * The parser handles: elements (open/close/self-closing), attributes
 * (single+double quoted), text, comments, CDATA, PIs, XML declaration,
 * DOCTYPE skipping, BOM. Namespace-aware: splits prefix:local names,
 * moves xmlns declarations to elem->namespaces.
 *
 * For inputs the direct parser can't handle (DTD internal subset with
 * entities), the caller falls back to flat_parse + promote.
 */
#include "direct_parse.h"
#include "il_scan.h"
#include "../memory/arena.h"
#include "../dom/element.h"
#include "../dom/edges.h"
#include "../dom/root_doc_map.h"
#include "../dom/text.h"
#include "../dom/comment.h"
#include "../dom/cdata.h"
#include "../dom/pi.h"
#include "../dom/entity_ref.h"
#include "../dom/doctype.h"
#include "../common/string_view.h"
#include "../common/chartype.h"
#include "../common/entities.h"
#include "../common/port.h"
#include "../common/qname.h"
#include "../common/simd_text.h"
#include "dp_swar.h"   /* the 16-byte probes' word helpers (#2279) */
#include "../dtd/model.h"
#include "../include/leptris/dtd.h"  /* leptris_dtd_free is LEPTRIS_API */
#include "../dom/diag.h"
#include "../memory/pool.h"
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include <stdint.h>

/* File-scope externs: engine config TLS defined in core.c (declared
 * in leptris_internal.h; this TU reads it without the umbrella) and
 * a compact-mode hook. File scope, not block scope — block-scope
 * externs break GCC LTO (leptris#1681). */
extern LEPTRIS_THREAD_LOCAL int g_leptris_max_depth;
extern LEPTRIS_THREAD_LOCAL int g_leptris_strict_mode;
extern LEPTRIS_THREAD_LOCAL size_t g_leptris_max_entity_expansion;
extern void leptris_compact_set_current_document(struct leptris_document* doc);
int leptris_element_add_namespace(struct leptris_element* elem,
                                  struct leptris_namespace* ns);

#define DP_MAX_DEPTH 256
#define DP_ELEM_PAGE_CAP 256u
#define DP_TEXT_PAGE_CAP 256u
#define DP_ATTR_PAGE_CAP 128u
#define DP_CPI_PAGE_CAP  32u

/* #2459: the sub-KB document size class. This is the shape a GC-batched
 * runtime (Ruby, JS/WASM) holds thousands of at once — documents die in
 * ~10k batches, so every parse touches a FRESH arena span and pays the
 * allocator's first-touch bill for it. macOS libmalloc serves a span of
 * 32 KB or more from its vm-backed zone: 2,000 live-then-freed spans cost
 * 4.2-5.4 us each at >= 33 KB against 1.1-1.6 us at 15-32 KB. Reservations
 * in this class are therefore sized from the document's legal density
 * rather than from worst-case bounds, which is what keeps the span on the
 * cheap side of that cliff (CensusCopyArena.* pins it). The pool's growth
 * chain still answers anything the tightened reservations cannot hold —
 * correct, just slower — so every term below stays a performance knob. */
#define DP_TINY_DOC_MAX (1024u)
/* First per-kind page slots for the tiny class (dp_*_refill takes over at
 * the steady DP_*_PAGE_CAP once the document proves denser). */
#define DP_TINY_PAGE_SLOTS (32u)
/* Mutation headroom floor for the tiny class. Post-parse append/set calls
 * allocate from the same document arena; 4 KB is ~4x a 1 KB document's own
 * reservation and the growth chain covers anything past it. */
#define DP_TINY_SLACK_FLOOR (4u * 1024u)
/* #2473: sub-KB carve granularity. A dense sub-KB document refills its
 * per-kind pages at the tiny slot count (not the steady 256/128: a 1 KB
 * document holds at most ~250 nodes of any kind, so one steady-class
 * refill would be several times the document) and mints ns-cache /
 * raw-attr chunks at 16 / 32 entries (a tiny document holds at most
 * ~170 namespace-active elements and ~256 attributes; the steady chunks
 * cost 4,096 + 3,072 B for a document with ONE attribute). */
#define DP_TINY_NSC_CHUNK (16u)
#define DP_TINY_RAW_CHUNK (32u)
/* The densest legal sub-KB unit: `<b a=""/>t` spends 10 input bytes on
 * one element (36), one attribute (40), one raw-attr entry (24), one ns
 * cache (64) and one text node (28) = 192 B. `est_elems` counts markup
 * units: 4 input bytes strict (len/4 + margin), 3 under RECOVER (a bare
 * `<a>` fragment is a legal document there). The 10-byte strict unit is
 * 2.5 of its units (192 * 2 / 5 = 76.8 B/unit); the densest RECOVER
 * unit `<b a="">t` is 9 bytes = 3 units (192 / 3 = 64 B/unit). */
#define DP_TINY_UNIT_BYTES (sizeof(struct leptris_element) + \
    sizeof(struct leptris_attribute) + sizeof(struct leptris_raw_attr) + \
    sizeof(struct leptris_ns_cache) + sizeof(struct leptris_text_node))

/* #1125 immutable buffer: the parser scans a scratch COPY of the
 * input — NUL-terminating names/values in place, exactly as the
 * zero-copy path always did — while doc->xml_buffer keeps a pristine
 * copy of the input, byte-identical by construction. Views point
 * into the scratch (document-owned, freed at leptris_document_free),
 * so no restore log and no per-string materialization exist. The
 * cost is one bulk memcpy of the document instead of a log entry
 * plus a pool copy per borrowed string. */

/* #2511/#2591/#2605: DROP_WS_TEXT blank classification state — the
 * libxml2 areBlanks `space` stack (parser.c: spaceTab / spacePush /
 * areBlanks). areBlanks returns 0 (not ignorable) in PRESERVE; every
 * other state is decided by the element-content heuristic:
 *   UNSET    inherited default: heuristic.
 *   DEFAULT  explicit xml:space="default": heuristic.
 *   PRESERVE xml:space="preserve": blank runs are always content;
 *            descendants inherit it until overridden.
 * The heuristic (#2605, areBlanks' "Otherwise, heuristic" block) has
 * no sticky mixed-content state: a whitespace-only run is kept iff it
 * is the element's only content before its end tag, the last kept
 * child is XML_TEXT_NODE, or the first kept child is XML_TEXT_NODE
 * (CDATA and comments are not text; dropped blanks are not children). */
#define DP_SPACE_UNSET    (-1)
#define DP_SPACE_DEFAULT  0
#define DP_SPACE_PRESERVE 1

/* #2544: one input frame for an internal entity's replacement text.
 * When a content reference names an entity whose replacement text is
 * parsed as content (markup / malformed references), the parser saves
 * the parent input position here, switches p.buf/p.pos/p.end to a
 * mutable pool copy of the replacement text, and parses it with the
 * main loop (same open-element stack, pool and document) until the
 * frame is exhausted. Nested frames form a stack; the frame records
 * the rollback snapshot so a failed expansion under RECOVER can be
 * dropped whole (libxml2's balanced-chunk recovery). */
typedef struct {
    char* pos;              /* resume position in the parent input */
    char* end;              /* parent input end */
    char* buf;              /* parent input base (offset base) */
    char* ref_pos;          /* '&' of the reference in the parent input */
    DTDEntityDecl* entity;  /* DTD-owned declaration (name for errors) */
    int base_depth;         /* p.depth when the frame was pushed */
    /* Rollback snapshot (taken at push, restored on a recover drop). */
    int32_t parent_first_child_off;
    uint16_t parent_aux;
    LeptrisNode* prev_last;
    int32_t prev_last_next_off;
    int8_t space_prev;
    int saw_namespace_prev;
    int prev_text_valid;
    const char* prev_text_ptr;
    uint32_t prev_text_len;
} DPEntityFrame;

typedef struct {
    char* buf;
    char* pos;
    char* end;
    LeptrisMemoryPool* pool;
    struct leptris_document* doc;
    LeptrisElement open_stack_buf[DP_MAX_DEPTH];
    /* Round 10: journal slot of each open element's elem_pos entry —
     * the close path updates by slot (O(1)) instead of hashing. */
    int pos_slot_stack_buf[DP_MAX_DEPTH];
    /* TODO 155 Phase C: per-depth last-child cache. Replaces the
     * last_child_off field on element. last_child_stack[i] holds
     * the most recently wired child of open_stack[i], or NULL when
     * no child has been wired yet at that depth. */
    LeptrisNode* last_child_stack_buf[DP_MAX_DEPTH];
    /* #2511/#2591/#2605: per-depth DROP_WS_TEXT space state
     * (DP_SPACE_*, the libxml2 areBlanks `space` stack): a blank run
     * is content under xml:space="preserve" or when the
     * element-content heuristic keeps it. */
    int8_t drop_space_buf[DP_MAX_DEPTH];
    /* Depth-stack indirection (leptris#1577): the in-struct buffers
     * serve the default DP_MAX_DEPTH cap; a configured max depth
     * above that (public leptris_set_max_depth / parse options)
     * switches the pointers to one heap block sized for the cap.
     * The open-tag guard honors the configured depth — with the
     * arrays fixed at 256, any deeper document wrote past them. */
    LeptrisElement* open_stack;
    int* pos_slot_stack;
    LeptrisNode** last_child_stack;
    int8_t* drop_space;
    size_t stack_cap;
    void* stack_heap;
    int depth;
    LeptrisElement root;
    /* Document children (issue #580): [prolog..., root, epilog...]
     * as ONE node chain in document order — the document node's
     * child list. root_chained moves the root element into the
     * chain at the first epilog capture (or at finalize). */
    LeptrisNode* dc_head;
    LeptrisNode* dc_tail;
    int root_chained;
    /* XML declaration fields */
    char* version;
    char* encoding;
    int standalone;
    /* Source line tracking (issue #223). Updated as the scanner
     * crosses '\n' bytes. Frozen into each node at creation. */
    /* Line tracking is LAZY (issue #223 follow-up): parse stores
     * byteOffset+1 in node->base.line and leptris_node_line resolves
     * it against doc->xml_buffer on first query (doc-level newline
     * table, binary search, cached in-place). The per-byte '
'
     * compares this removed were ~30% of text-heavy parse. 0 for
     * documents >= 2 GiB (offsets don't fit; line reads return
     * unknown, matching the pre-#223 behavior). */
    int line_offsets_ok;
    /* leptris#1700: a strict-path failure may carry a specific
     * diagnostic (tag mismatch) instead of the generic message.
     * Storage lives IN the parser struct: the fail goto jumps out
     * of the setting block's scope, so a stack pointer there would
     * be use-after-scope (the Linux ASAN lane caught exactly that). */
    char strict_fail_msg[192];
    /* #2545: strict duplicate-attribute deferral — libxml2 reports
     * "Attribute %s redefined" at the start tag's closing byte ('>'
     * or the '/' of '/>'), after the whole attribute list has been
     * scanned. The first duplicate's name is recorded here by the
     * attribute paths and dp_parse_attrs fails at that closing byte
     * (p->pos carries the position). */
    const char* dup_fail_name;
    size_t dup_fail_len;
    int had_declaration;
    /* leptris#2607: XML declaration said version="1.1" — character
     * references accept the XML 1.1 Char production (restricted chars
     * via refs, no #x0). */
    int xml11;
    /* First content byte after an optional BOM: the only position an
     * XML declaration may occupy (XML 1.0 §2.8, #2537). */
    char* doc_start;
    /* Per-kind bump-page cursors inside the non-compacting arena (#2352). */
    struct leptris_element* elem_cursor;
    struct leptris_element* elem_end;
    struct leptris_element* raw_elem_cursor;
    struct leptris_element* raw_elem_end;
    size_t elem_page_cap;
    size_t elem_count;
    struct leptris_attribute* attr_cursor;
    struct leptris_attribute* attr_end;
    size_t attr_page_cap;
    size_t attr_count;
    /* #1200 → lane-18 round 9: per-element attr-name hash table —
     * OPEN ADDRESSED (power-of-two slots, linear probe, 0 = empty),
     * O(1) expected per attr. The old append+linear-scan array was
     * O(N) per attr / O(N²) per element (the 100-attr wide case
     * measured 38 ns/attr). Pool-backed growth; reset per element.
     *
     * #2255: the reset is a GENERATION stamp, not a memset — slots
     * carry their birth generation in attr_dup_gens[i]; a slot whose
     * generation != attr_dup_gen is dead and probes treat it as
     * empty exactly like the memset did (same probe order, same
     * insertion points). The 64-byte per-element memset was ~1.5% of
     * the attr-heavy row (5000 elements x 16 slots). gen wraps at
     * 256: a stale slot whose generation collides with the live one
     * only acts occupied-with-wrong-hash — the probe walks past it
     * and the memcmp chain confirm stays authoritative. */
    uint32_t* attr_dup_slots;
    uint8_t* attr_dup_gens;
    uint8_t attr_dup_gen;
    size_t attr_dup_used;
    size_t attr_dup_mask;
    /* Wave 2: the inline probe's load ceiling, precomputed at table
     * alloc/grow so the per-attr gate is one compare instead of the
     * (used+1)*8 < (mask+1)*7 chain (three shifts/adds on two
     * stack-resident fields per attribute). Inline probing runs while
     * used < limit; 0 until the table exists (NULL slots then route to
     * dp_dup_seen_or_add exactly as before). */
    size_t attr_dup_limit;
    struct leptris_text_node* text_cursor;
    struct leptris_text_node* text_end;
    size_t text_page_cap;
    /* #2473: sub-KB carve granularity — every per-kind refill keeps the
     * tiny slot count and the ns-cache / raw-attr chunks shrink, so a
     * dense sub-KB document's carve fits the pooled tiny reservation. */
    unsigned char tiny_pages;
    char* cpi_cursor;
    char* cpi_end;
    size_t cpi_stride;
    size_t cpi_page_cap;
    unsigned cur_attr_count;
    /* 1 when the parser owns an over-allocated copy: probe windows
     * may read up to 48 bytes past p->end because the 64-byte zeroed
     * slack after the sentinel stops them (NUL matches neither quote
     * nor '&', and the bounded memchr fallback re-checks). 0 for
     * in-place parses on caller buffers — clamped windows only. */
    int probe_slack;
    /* LEPTRIS_PARSE_DROP_WS_TEXT: skip creating nodes for
     * whitespace-only text runs (pugixml-default semantics). */
    int drop_ws_text;
    /* LEPTRIS_PARSE_KEEP_ENTITY_REFS (#1094): keep &name; references
     * as ENTITY_REF nodes; text runs split around them. Character
     * references (&#...;) still expand — they are not entities. */
    int keep_entity_refs;
    /* LEPTRIS_PARSE_RECOVER (leptris#1660): structural errors keep
     * the best-effort tree (XML_PARSE_RECOVER semantics). */
    int recover;
    /* #2548: set when a failure must never salvage a partial tree
     * (an entity-expansion limit breach — #2281 keeps that fatal). */
    int salvage_blocked;
    /* LEPTRIS_PARSE_ALLOW_HUGE_EXPANSION (leptris#2281): lift the
     * entity-expansion limits armed on the parsed DTD. */
    int allow_huge_expansion;
    /* LEPTRIS_PARSE_REJECT_DOCTYPE (#2386): fail on any <!DOCTYPE
     * before the internal subset is processed. */
    int reject_doctype;
    /* TODO 159 Phase G: parser-local last-attr cache for the element
     * currently being parsed. Eliminates the O(N) walk-to-find-tail
     * in dp_add_attr_inline — O(1) wiring per attr instead of O(N),
     * removing the O(N²) per-element-attrs cost. Reset to NULL at
     * the start of each dp_parse_attrs call.
     *
     * Also caches the last xmlns ns-node for the same reason — the
     * old code walked the ns list to find the tail on every xmlns. */
    struct leptris_attribute* current_elem_last_attr;
    struct leptris_namespace* current_elem_last_ns;
    /* Lane-18 round 9: the current element's ns_cache, ensured ONCE
     * per element (was once per attr — 64 dp_ensure_cache calls on a
     * 4x16 doc, each a non-inlined call + two compact decodes). NULL
     * until the first cache consumer (raw view, xmlns, prefixed
     * attr) in this element; reset at dp_parse_attrs entry. */
    struct leptris_ns_cache* cur_elem_cache;
    int saw_namespace;   /* any xmlns seen → doc->has_namespaces */
    /* Raw-view bulk block (issue #635 perf, pugixml race): raw-attr
     * entries carved from 128-entry pool chunks — one bump per attr,
     * no per-attr pool_alloc, no tail walk. raw_last is the current
     * element's chain tail; reset at dp_parse_attrs start like
     * current_elem_last_attr. */
    struct leptris_raw_attr* raw_cursor;
    struct leptris_raw_attr* raw_end;
    struct leptris_raw_attr* raw_last;
    /* Lane-18 round 17: the #635 raw journal is built LAZILY. A
     * plain element (no xmlns, every value clean) never journals —
     * the public accessor synthesizes from the attribute chain,
     * byte-identical (source order == chain order; clean values are
     * the zero-copy source bytes). The first xmlns declaration or
     * the first ws-normalized/entity value flips this on and
     * backfills the clean prefix, preserving the source-byte
     * contract exactly where synthesis could not. */
    unsigned skip_flags;   /* LEPTRIS_PARSE_SKIP_* (round 18, #1436 Door A) */
    struct leptris_ns_cache* nsc_cursor;
    struct leptris_ns_cache* nsc_end;
    /* DTD parsed from the DOCTYPE internal subset. NULL when the
     * document has no DTD (or only an external subset). When non-NULL,
     * text/attr entity expansion routes through
     * leptris_decode_entities_view_with_dtd so custom entities
     * (&foo; where foo is declared in the DTD) resolve correctly. */
    LeptrisDTD* dtd;
    /* #2544: entity-content input frames (see DPEntityFrame). */
    DPEntityFrame* eframes;
    size_t eframe_count;
    size_t eframe_cap;
    /* 1 when the parsed DTD declares an internal entity whose
     * replacement text must be parsed as content (markup-bearing).
     * 0 for DTDs whose entities are plain text — the content text path
     * then skips the frame-splitting scan entirely. */
    int dtd_frame_mode;
} DParser;

/* Depth stacks (leptris#1577): the default cap stays on the in-struct
 * buffers (zero allocation); a larger configured cap gets one
 * aligned heap block. Returns 0 on OOM (pointers left NULL). */
static int dp_stacks_init(DParser* p, size_t cap) {
    if (cap <= DP_MAX_DEPTH) {
        p->open_stack = p->open_stack_buf;
        p->pos_slot_stack = p->pos_slot_stack_buf;
        p->last_child_stack = p->last_child_stack_buf;
        p->drop_space = p->drop_space_buf;
        p->stack_cap = DP_MAX_DEPTH;
        p->stack_heap = NULL;
        return 1;
    }
    size_t a = (cap * sizeof(LeptrisElement) + 15u) & ~(size_t)15u;
    size_t b = (cap * sizeof(int) + 15u) & ~(size_t)15u;
    size_t c = cap * sizeof(LeptrisNode*);
    size_t d = cap;  /* #2511/#2591 drop_space bytes */
    unsigned char* blk = (unsigned char*)malloc(a + b + c + d);
    if (!blk) return 0;
    p->open_stack = (LeptrisElement*)blk;
    p->pos_slot_stack = (int*)(blk + a);
    p->last_child_stack = (LeptrisNode**)(blk + a + b);
    p->drop_space = (int8_t*)(blk + a + b + c);
    p->stack_cap = cap;
    p->stack_heap = blk;
    return 1;
}

static void dp_stacks_release(DParser* p) {
    free(p->stack_heap);
    p->stack_heap = NULL;
    free(p->eframes);
    p->eframes = NULL;
    p->eframe_count = 0;
    p->eframe_cap = 0;
}

/* #2591: the xml:space override carried by an element's attributes,
 * mirroring libxml2 xmlParseAttribute2's check: the literal qname
 * "xml:space" (the xml prefix is prebound, so a literal compare is
 * the same rule), value "preserve" -> DP_SPACE_PRESERVE, "default"
 * -> DP_SPACE_DEFAULT. Any other value is ignored (libxml2 warns and
 * leaves the state untouched). Returns DP_SPACE_UNSET when the
 * element has no xml:space attribute at all. Only called on the
 * DROP_WS_TEXT lane. */
static int dp_elem_xml_space(DParser* p, LeptrisElement elem) {
    for (struct leptris_attribute* a =
             leptris_element_get_first_attribute(elem);
         a; a = leptris_attr_next(a)) {
        if (a->name_view.length != 9 ||
            memcmp(a->name_view.data, "xml:space", 9) != 0)
            continue;
        LeptrisStringView v = leptris_attr_value_sv(a);
        if (attr_has_entities(a)) {
            /* No-DTD parse keeps the raw view with lazy expansion
             * (dp_add_attr_inline): xml:space="pre&#115;erve" names
             * preserve once character references expand. */
            char* decoded = leptris_decode_entities_view(&v, p->pool);
            if (!decoded) return DP_SPACE_UNSET;
            if (strcmp(decoded, "preserve") == 0)
                return DP_SPACE_PRESERVE;
            if (strcmp(decoded, "default") == 0) return DP_SPACE_DEFAULT;
            return DP_SPACE_UNSET;
        }
        if (v.length == 8 && memcmp(v.data, "preserve", 8) == 0)
            return DP_SPACE_PRESERVE;
        if (v.length == 7 && memcmp(v.data, "default", 7) == 0)
            return DP_SPACE_DEFAULT;
        return DP_SPACE_UNSET;
    }
    return DP_SPACE_UNSET;
}

/* leptris#2281: an entity-expansion limit breached on the parsed DTD.
 * Copies the resolver's message (it names the limit and the opt-in
 * flag) into the strict-failure slot so the fail path reports
 * "XML parse error at byte N: entity expansion limit exceeded: ..."
 * through leptris_last_error. Callers then fail the parse: a limit is
 * never a recovery, not even under LEPTRIS_PARSE_RECOVER — the tree
 * would carry silently unexpanded content. */
static void dp_note_entity_limit(DParser* p) {
    const char* msg = p->dtd ? leptris_dtd_entity_limit_message(p->dtd) : NULL;
    snprintf(p->strict_fail_msg, sizeof(p->strict_fail_msg), "%s",
             msg ? msg : "entity expansion limit exceeded");
    p->salvage_blocked = 1;
}

/* #2428: libxml2 records "Extra content at the end of the document"
 * for an element, text or a close tag that follows the closed root
 * under XML_PARSE_RECOVER — the content is ignored, the record is
 * not. Trailing whitespace, comments and PIs never reach here. */
static void dp_note_extra_content(DParser* p) {
    leptris_diag_emit(&p->doc->parse_diags, &p->doc->parse_diag_count,
                      &p->doc->parse_diag_cap, LEPTRIS_DIAG_RECOVER, NULL,
                      "Extra content at the end of the document");
}

/* #2440: libxml2 XML_PARSE_RECOVER still creates the element whose
 * start tag was cut at EOF — "Couldn't find end of Start Tag %s line
 * N", a fatal error recovered; the element commits empty. The name
 * is the raw QName span (the element's own name is set after the
 * attribute scan). */
static void dp_note_truncated_start_tag(DParser* p, const char* name,
                                        size_t name_len) {
    leptris_diag_emit(&p->doc->parse_diags, &p->doc->parse_diag_count,
                      &p->doc->parse_diag_cap, LEPTRIS_DIAG_UNCLOSED_ELEMENT,
                      NULL, "Couldn't find end of Start Tag %.*s",
                      (int)name_len, name);
}

/* ---- #1125: immutable-buffer logs --------------------------------
 *
 * The zero-copy parse NUL-terminates names/values in place. To keep
 * doc->xml_buffer byte-identical to the input, every in-place NUL is
 * logged with its original byte (restore), and every borrowed string
 * that relies on that NUL is logged for pool materialization (mat).
 * On success dp_logs_replay materializes the strings into pool
 * storage, repoints the owning fields, and restores the bytes. */



/* In-place NUL on the scratch copy — free, no bookkeeping: the
 * scratch is never restored, and views into it live as long as the
 * document. Kept as a helper so NUL sites read uniformly. */
static inline int dp_nul(DParser* p, char* at) {
    (void)p;
    *at = '\0';
    return 0;
}

/* ---- #2459: the canonical XML declaration --------------------------
 * `<?xml version="1.0"?>` — with the optional UTF-8 encoding and/or
 * standalone in grammar order — is the shape virtually every serialized
 * document carries. The byte-wise tokenizer below cost ~25% of a small
 * document's parse on it; one memcmp per shape answers the same
 * version / encoding / standalone, NUL-terminating the values in the
 * scratch exactly where the tokenizer would. Every other spelling
 * (single quotes, another version, odd spacing) takes the tokenizer.
 * The table is pinned by test_parser's Declaration.Canonical* specs. */
typedef struct dp_decl_shape {
    const char* data;
    size_t len;
    size_t ver_off;          /* first byte of "1.0" */
    size_t enc_off;          /* first encoding-value byte; SIZE_MAX = none */
    size_t enc_len;
    int standalone;          /* -1 = absent */
} dp_decl_shape;

#define DP_NO_ENC ((size_t)-1)
static const dp_decl_shape dp_decl_shapes[] = {
    { "version=\"1.0\" encoding=\"UTF-8\"", 30, 9, 24, 5, -1 },
    { "version=\"1.0\" encoding=\"utf-8\"", 30, 9, 24, 5, -1 },
    { "version=\"1.0\"", 13, 9, DP_NO_ENC, 0, -1 },
    { "version=\"1.0\" standalone=\"yes\"", 30, 9, DP_NO_ENC, 0, 1 },
    { "version=\"1.0\" standalone=\"no\"", 29, 9, DP_NO_ENC, 0, 0 },
    { "version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"", 47, 9, 24, 5, 1 },
    { "version=\"1.0\" encoding=\"UTF-8\" standalone=\"no\"", 46, 9, 24, 5, 0 },
    { "version=\"1.0\" encoding=\"utf-8\" standalone=\"yes\"", 47, 9, 24, 5, 1 },
    { "version=\"1.0\" encoding=\"utf-8\" standalone=\"no\"", 46, 9, 24, 5, 0 },
};

static int dp_decl_canonical(char* data, size_t len, DParser* p) {
    for (size_t i = 0; i < sizeof(dp_decl_shapes) / sizeof(dp_decl_shapes[0]);
         i++) {
        const dp_decl_shape* s = &dp_decl_shapes[i];
        if (s->len != len || memcmp(data, s->data, len) != 0) continue;
        data[s->ver_off + 3] = '\0';
        p->version = data + s->ver_off;
        if (s->enc_off != DP_NO_ENC) {
            data[s->enc_off + s->enc_len] = '\0';
            p->encoding = data + s->enc_off;
        }
        p->standalone = s->standalone;
        return 1;
    }
    return 0;
}

/* XML 1.0 §2.8 XMLDecl grammar check (#2537): version first ("1.0"
 * or "1.1"), then optional S encoding (EncName), then optional S
 * standalone ("yes"/"no"), then optional S, nothing else. libxml2
 * rejects every other spelling on the strict lane; the best-effort
 * tokenizer below used to accept malformed declarations. */
static int dp_xml_decl_valid(const char* s, size_t n) {
    size_t i = 0;
#define DP_DECL_WS(c) ((c) == ' ' || (c) == '\t' || (c) == '\r' || \
                       (c) == '\n')
    while (i < n && DP_DECL_WS(s[i])) i++;
    if (i + 7 > n || memcmp(s + i, "version", 7) != 0) return 0;
    i += 7;
    while (i < n && DP_DECL_WS(s[i])) i++;
    if (i >= n || s[i] != '=') return 0;
    i++;
    while (i < n && DP_DECL_WS(s[i])) i++;
    if (i >= n || (s[i] != '"' && s[i] != '\'')) return 0;
    {
        char q = s[i++];
        size_t v0 = i;
        while (i < n && s[i] != q) i++;
        if (i >= n) return 0;
        size_t vlen = i - v0;
        /* VersionNum ::= '1.' [0-9]+ (XML 1.0 §2.8); libxml2 accepts
         * 1.x with a warning, rejects major != 1. (#2537) */
        if (!(vlen >= 3 && s[v0] == '1' && s[v0 + 1] == '.'))
            return 0;
        for (size_t k = 2; k < vlen; k++)
            if (s[v0 + k] < '0' || s[v0 + k] > '9') return 0;
        i++;
    }
    int saw_enc = 0, saw_sa = 0;
    for (;;) {
        size_t ws_start = i;
        while (i < n && DP_DECL_WS(s[i])) i++;
        if (i >= n) return 1;   /* trailing S, end of declaration */
        int had_ws = i > ws_start;
        if (i + 8 <= n && memcmp(s + i, "encoding", 8) == 0) {
            if (!had_ws || saw_enc || saw_sa) return 0;
            saw_enc = 1;
            i += 8;
            while (i < n && DP_DECL_WS(s[i])) i++;
            if (i >= n || s[i] != '=') return 0;
            i++;
            while (i < n && DP_DECL_WS(s[i])) i++;
            if (i >= n || (s[i] != '"' && s[i] != '\'')) return 0;
            char q = s[i++];
            size_t e0 = i;
            while (i < n && s[i] != q) i++;
            if (i >= n) return 0;
            size_t elen = i - e0;
            if (elen == 0) return 0;
            char c0 = s[e0];
            if (!((c0 >= 'A' && c0 <= 'Z') ||
                  (c0 >= 'a' && c0 <= 'z')))
                return 0;
            for (size_t k = 1; k < elen; k++) {
                char c = s[e0 + k];
                if (!((c >= 'A' && c <= 'Z') ||
                      (c >= 'a' && c <= 'z') ||
                      (c >= '0' && c <= '9') || c == '.' || c == '_' ||
                      c == '-'))
                    return 0;
            }
            i++;
            continue;
        }
        if (i + 10 <= n && memcmp(s + i, "standalone", 10) == 0) {
            if (!had_ws || saw_sa) return 0;
            saw_sa = 1;
            i += 10;
            while (i < n && DP_DECL_WS(s[i])) i++;
            if (i >= n || s[i] != '=') return 0;
            i++;
            while (i < n && DP_DECL_WS(s[i])) i++;
            if (i >= n || (s[i] != '"' && s[i] != '\'')) return 0;
            char q = s[i++];
            size_t s0 = i;
            while (i < n && s[i] != q) i++;
            if (i >= n) return 0;
            size_t slen = i - s0;
            if (!((slen == 3 && memcmp(s + s0, "yes", 3) == 0) ||
                  (slen == 2 && memcmp(s + s0, "no", 2) == 0)))
                return 0;
            i++;
            continue;
        }
        return 0;
    }
#undef DP_DECL_WS
}

/* Test hook: the shape table by index. A NULL `data` (or an index past
 * the end) is the count-only query. */
size_t leptris_dp_decl_shape_for_tests(size_t idx, const char** data,
                                        size_t* len, size_t* ver_off,
                                        size_t* enc_off, size_t* enc_len,
                                        int* standalone) {
    size_t n = sizeof(dp_decl_shapes) / sizeof(dp_decl_shapes[0]);
    if (idx >= n || !data) return n;
    const dp_decl_shape* s = &dp_decl_shapes[idx];
    *data = s->data; *len = s->len; *ver_off = s->ver_off;
    *enc_off = s->enc_off; *enc_len = s->enc_len; *standalone = s->standalone;
    return n;
}

static inline void dp_skip_ws(DParser* p) {
    /* Sentinel-terminated (parse endgame): the parse buffer always
     * carries a NUL at buf[len] (copy and in-place entries both
     * write it), and NUL classifies as no chartype — the bounds
     * check per byte was the pugixml delta this loop can drop. */
    while (IS_WS(*p->pos)) p->pos++;
}

/* #1436 fused scanner: skip whitespace AND return the stop byte's
 * chartype class in one table load per byte. The attr loop's head
 * previously probed '>' and '/' by compare plus a second table load
 * for IS_NAME_START after dp_skip_ws had already classified the same
 * byte — one load now feeds both the skip and the dispatch. NUL
 * (the sentinel) carries no bits and reaches every caller's error
 * path, exactly as the former compares did. */
static LEPTRIS_ALWAYS_INLINE unsigned dp_class_after_ws(DParser* p) {
    unsigned ch = leptris_chartype_table[(unsigned char)*p->pos];
    while (ch & CT_WS) {
        p->pos++;
        ch = leptris_chartype_table[(unsigned char)*p->pos];
    }
    return ch;
}

/* Phase B (TODO 166): name-char scan helper.
 *
 * Originally prototyped a 4-byte ASCII fast path
 * (`(w & 0x80808080u) == 0` guard + 4 IS_NAME_CHAR checks per
 * iteration). On the many-attrs benchmark (avg attr-name length
 * 7), the fast path added MORE work per 4 chars than the byte
 * loop saved: the memcpy + mask check + 4 byte extractions cost
 * more than 4 byte loads, while modern branch predictors already
 * make the byte loop nearly free. Measured ~25% regression at
 * K=50 attrs/element. Reverted to the plain byte loop.
 *
 * Kept as a thin LEPTRIS_ALWAYS_INLINE wrapper — preserves the
 * call-site DRY (six name-scan loops collapse to one helper)
 * and guarantees no call-site regression vs the original
 * inline loop. */
#if defined(__GNUC__)
#  define DP_UNLIKELY(x) __builtin_expect(!!(x), 0)
#  define DP_LIKELY(x) __builtin_expect(!!(x), 1)
#else
#  define DP_UNLIKELY(x) (x)
#  define DP_LIKELY(x) (x)
#endif
/* The name-char mask IS_NAME_CHAR tests, spelled out so the fused
 * attr-name scan can keep the stop byte's FULL chartype class in a
 * register (the delimiter byte after the name is whitespace or '=';
 * its class is already in hand from the scan's table load — a
 * dp_class_after_ws re-load of the same byte is pure overhead). */
#define DP_CT_NAME_CHAR (CT_NAME | CT_NAME_START | CT_SAFE)
/* #2533: the fast attr loop's name-scan predicate — name chars EXCEPT
 * ':' (the shared CT_SAFE bit). The fast loop owns no prefixed-attr
 * machinery, so a ':' anywhere in the name must abort to the general
 * loop; folding ':' into the stop predicate removes the per-byte
 * `*s == ':'` compare + branch from the scan (one `tst` per byte). */
#define DP_CT_FAST_NAME_CHAR CT_SAFE
/* Round 6: value-scan stop tables. One table load + one test per
 * byte replaces the three-compare chain - pugixml's ct_parse_attr
 * loop shape. 0 = boring, 1 = this value's quote, 2 = '&', 3 = ws.
 * Two tables because the closing quote matches the OPENING one.
 *
 * #2533: row 0 is the double-quote table ('"' = 34, even), row 1 the
 * single-quote table ('\'' = 39, odd), so the attr loops select the
 * row with `quote & 1` (and+add on the fast path instead of two
 * adrp+add materialisations + csel per attribute).
 *
 * #2132: NUL is now stop class 4 — the slack probe drops its
 * per-byte window bound and runs the bare
 * `while (!vtab[(unsigned char)*q]) q++` (4-5 instructions per byte
 * instead of 6-7; the bound compare/branch leave the hottest loop
 * on the attrparse row). The sentinel gives NUL stops the SAME
 * verdicts the bound did: a stop at scratch[len] (== p->end) is the
 * unterminated error; a stop at an earlier NUL (embedded-NUL
 * input) hands off to the same memchr tail the window exhaustion
 * did, and the tail's fused flag rescan starts at the probe's stop
 * point, so '&' / ws flag coverage over [q0, val_end) is unchanged.
 * Reading past the 48-byte window to the sentinel is safe on the
 * slack path (the scratch allocation extends to len+1 and the
 * sentinel byte stops the scan); the no-slack path keeps its
 * explicit bound. */
static const unsigned char dp_val_stop[2][256] = {
    { [0] = 4, ['"'] = 1, ['&'] = 2,
      ['\t'] = 3, ['\n'] = 3, ['\r'] = 3, ['<'] = 5 },
    { [0] = 4, ['\''] = 1, ['&'] = 2,
      ['\t'] = 3, ['\n'] = 3, ['\r'] = 3, ['<'] = 5 },
};

static LEPTRIS_ALWAYS_INLINE void dp_scan_name_p(char** pos) {
    char* s = *pos;
    for (;;) {
        char c = s[0];
        if (DP_UNLIKELY(!IS_NAME_CHAR(c))) break;
        c = s[1];
        if (DP_UNLIKELY(!IS_NAME_CHAR(c))) { s += 1; break; }
        c = s[2];
        if (DP_UNLIKELY(!IS_NAME_CHAR(c))) { s += 2; break; }
        c = s[3];
        if (DP_UNLIKELY(!IS_NAME_CHAR(c))) { s += 3; break; }
        s += 4;
    }
    *pos = s;
}

/* Name extent scan returning the end (the dp_scan_name_p loop shape;
 * the open and close tags both need the length and the end).
 *
 * Wave 2 (pretty-ws row): stop_class_out receives the chartype class of
 * the byte that ended the name — the scan's own last table load. Both
 * callers dispatch on it (the no-attribute fast-out tests CT_ATTR_GT /
 * CT_ATTR_SLASH; the close tag tests CT_ATTR_GT) instead of re-loading
 * and re-classifying the same byte: one dependent load + one table
 * load per tag. NULL is accepted (the class is optional). */
static LEPTRIS_ALWAYS_INLINE char* dp_scan_name_end(char* s,
                                                    unsigned* stop_class_out) {
    unsigned kstop = 0;
    for (;;) {
        kstop = leptris_chartype_table[(unsigned char)s[0]];
        if (DP_UNLIKELY(!(kstop & DP_CT_NAME_CHAR))) break;
        kstop = leptris_chartype_table[(unsigned char)s[1]];
        if (DP_UNLIKELY(!(kstop & DP_CT_NAME_CHAR))) { s += 1; break; }
        kstop = leptris_chartype_table[(unsigned char)s[2]];
        if (DP_UNLIKELY(!(kstop & DP_CT_NAME_CHAR))) { s += 2; break; }
        kstop = leptris_chartype_table[(unsigned char)s[3]];
        if (DP_UNLIKELY(!(kstop & DP_CT_NAME_CHAR))) { s += 3; break; }
        s += 4;
    }
    if (stop_class_out) *stop_class_out = kstop;
    return s;
}

/* #2279 wave 3: the colon probe for names of up to 16 bytes. The 8-byte
 * dp_has_colon8 probe sent every LONGER name down the NOINLINE
 * dp_find_colon byte loop even when colon-free — on the users shape
 * (created_at / preferences / notifications on BOTH tags) that loop was
 * ~6% of the parse: a data-dependent exit branch per byte, mispredicted
 * at the name end, plus the call. The colon-free majority now pays only
 * the per-word haszero presence test (no branch on the way, one
 * well-predicted branch out); a hit resolves through the lane mask
 * restricted to the name (bytes past it can be anything — the delimiter
 * is never ':' but the next tag may be prefixed). The words are taken
 * in memcpy loading order and dp_swar.h converts them at the boundary
 * (the #2298 law — the first cut hand-reversed the nibble here and
 * broke every prefixed name on big-endian). Returns the FIRST ':' of
 * the name or NULL; never reads past s + 16 (probe16 is the caller's
 * readability contract). The word count is a literal at each call: a
 * runtime count leaves a dispatch on it in the generated code. */
static LEPTRIS_ALWAYS_INLINE uint32_t dp_colon_hits(const uint32_t* w,
                                                     int n) {
    uint32_t m = 0;
    for (int i = 0; i < n; i++) m |= dp_swar_hits(w[i], ':');
    return m;
}

static LEPTRIS_ALWAYS_INLINE const char* dp_colon_probe(const char* s,
                                                         size_t len) {
    uint32_t w[4];
    uint32_t lanes;
    if (len > 8) {
        memcpy(w, s, sizeof(w));
        if (!dp_colon_hits(w, 4)) return NULL;
        lanes = dp_swar_lanes(w, 4, ':', LEPTRIS_HOST_BIG_ENDIAN);
    } else {
        memcpy(w, s, 8);
        if (!dp_colon_hits(w, 2)) return NULL;
        lanes = dp_swar_lanes(w, 2, ':', LEPTRIS_HOST_BIG_ENDIAN);
    }
    int idx = dp_swar_lane_first(lanes, len);
    return idx < 0 ? NULL : s + idx;
}

/* Cold: the FIRST ':' of [s, s + len), or NULL. Runs only for names
 * longer than the 16-byte lane probe (dp_qname_split's gate) — the
 * long-name minority. */
static LEPTRIS_NOINLINE const char* dp_find_colon(const char* s,
                                                  size_t len) {
    for (size_t i = 0; i < len; i++) if (s[i] == ':') return s + i;
    return NULL;
}

/* Prefix-split point of a tag name — ONE rule for the open and the
 * close tag (leptris#2284): the FIRST ':' that has a Prefix on its
 * left and a LocalPart on its right. QName: PrefixedName ::=
 * Prefix ':' LocalPart, where Prefix and LocalPart are NCNames — an
 * NCName has no ':', so the first ':' IS the separator and a second
 * one stays in the local part (data, and the namespace diagnostic's
 * business — not a well-formedness failure: XML 1.0 §2.3 admits ':'
 * in NameChar, libxml2 accepts the spelling without namespace
 * processing). A LEADING ':' has no Prefix and a TRAILING one no
 * LocalPart: neither is a separator, the spelling stays the Name.
 *
 * The open tag used to split at the LAST ':' (dp_split_hash_name's
 * rule, #1842 slice 3 / #2255) and the close tag's strip at the
 * first, so <a:b:c></a:b:c> — identical spellings — failed as a tag
 * mismatch. Writes the prefix length to *prefix_len and returns 1
 * when the name splits.
 *
 * Cost shape (#2255 catalog row): names under 3 bytes never split and
 * the byte loop is the minority path. #2279 wave 3: names of up to 16
 * bytes take the branchless lane probe — the byte loop was still ~6%
 * of the users row for the colon-free 9-16-byte names on both tags.
 * probe16 states the 16-byte readability contract: the scratch's
 * zeroed runway (64 bytes past the sentinel; NUL is not ':'). */
static LEPTRIS_ALWAYS_INLINE int dp_qname_split(const char* s, size_t len,
                                                size_t* prefix_len,
                                                int probe16) {
    if (len < 3) return 0;
    const char* c = (len <= 16 && (len <= 8 || probe16))
        ? dp_colon_probe(s, len)
        : dp_find_colon(s, len);
    if (!c || c == s || c + 1 == s + len) return 0;
    *prefix_len = (size_t)(c - s);
    return 1;
}

static LEPTRIS_ALWAYS_INLINE void dp_scan_name(DParser* p) {
    dp_scan_name_p(&p->pos);
}

/* #2255 catalog row: 16-byte SWAR probe for the next '<'. Four
 * independent 32-bit loads; the classic exact haszero identity on
 * `w ^ '<'` yields one high bit per '<' byte (no false positives —
 * the bytes above 0x80 the subtraction can set are masked by ~x).
 * Returns the byte offset of the first '<' within [s, s+16), or -1
 * when none. The caller guarantees the 16 bytes are readable (the
 * parse scratch's zeroed slack; NUL is not '<').
 *
 * #2545: the same pass rides a ']' haszero; *rb reports whether a
 * literal ']' occurs before the returned '<' (or anywhere in the 16
 * bytes when there is no '<'). The caller falls back to the exact
 * dispatched scan when set — the ']]>' WFC probe gates on it, so the
 * common bracket-free run never pays a second pass. */
static LEPTRIS_ALWAYS_INLINE ptrdiff_t dp_find_lt16(const char* s,
                                                    int* rb) {
    uint32_t w[4];
    memcpy(w, s, sizeof(w));
    int saw_rb = 0;
    for (int i = 0; i < 4; i++) {
        /* #2298 law: the word is converted to LE lane order at the load
         * boundary, so lane 0 is memory byte 0. The haszero subtraction
         * can mark a 0x01 lane that follows a match in lane order (the
         * borrow chain), never one before it — taking the lowest lane is
         * the FIRST '<' in memory order on every host. */
        uint32_t v = w[i];
        if (LEPTRIS_HOST_BIG_ENDIAN) v = LEPTRIS_BSWAP32(v);
        uint32_t x = v ^ 0x3C3C3C3Cu;
        uint32_t m = (x - 0x01010101u) & ~x & 0x80808080u;
        uint32_t y = v ^ 0x5D5D5D5Du;
        uint32_t mr = (y - 0x01010101u) & ~y & 0x80808080u;
        if (m) {
            int b = LEPTRIS_CTZ(m) >> 3;
            /* ']' lanes strictly before the '<' lane only (the borrow
             * false positives sit at or after a true hit, never before). */
            if (b > 0) mr &= (1u << (b * 8)) - 1u;
            else mr = 0;
            saw_rb |= (mr != 0);
            *rb = saw_rb;
            return (ptrdiff_t)(i * 4 + b);
        }
        saw_rb |= (mr != 0);
    }
    *rb = saw_rb;
    return -1;
}

/* #2279 wave 3: the inline 16-byte CONTENT-run probe for amp-free
 * documents (doc_no_amp). The ws-only runs have had their scalar lane
 * since #2255; the CONTENT runs (7,000 of 2-20 bytes on the users shape)
 * still paid the dispatched SIMD scan per run — wrapper load, indirect
 * call, three vector splats, a 16-byte block with a horizontal reduce,
 * then the scalar index and flag loops: ~9% of that parse. The SWAR
 * probe answers the same question inline: the '<' offset by
 * dp_find_lt16, and the CR guard by dp_has_cr16 (saw_amp is 0 by
 * census, saw_cr 0 by the guard). Returns the '<' offset, or -1 when
 * the run reaches past the window or a CR sits anywhere in it — both
 * take the exact dispatched scan, which rescans from s and computes
 * both flags itself.
 *
 * #2279 wave 7: two windows, 32 bytes. The users shape's content runs
 * run 2-20 bytes, so most of them cleared the 16-byte window and then
 * paid the dispatched scan rescanning from byte 0 — the probe and the
 * scan were two passes over every long run. The second window answers
 * 17..32-byte runs inline under the same readability contract (the
 * scratch's 64-byte zeroed runway; NUL is neither '<' nor CR). The CR
 * guard stays conservative: a CR anywhere in the 32 bytes takes the
 * exact scan. */
static LEPTRIS_ALWAYS_INLINE ptrdiff_t dp_find_lt32(const char* s) {
    int rb = 0;
    ptrdiff_t off = dp_find_lt16(s, &rb);
    if (off >= 0) return rb ? -1 : off;
    int rb2 = 0;
    off = dp_find_lt16(s + 16, &rb2);
    if (off < 0) return -1;
    /* #2545: a ']' in either half falls back to the exact dispatched
     * scan, which reports the bracket flag itself. */
    return (rb || rb2) ? -1 : off + 16;
}

/* #2279 wave 9: the text-run probe scans the 32 bytes ONCE for both
 * '<' and CR (two mask chains per word) instead of paying the wave-7
 * shape's second pass — dp_has_cr16 rode the profile at 9% as a leaf,
 * re-reading every byte dp_find_lt32 had just read. Semantics are the
 * wave-7 contract unchanged: the offset of the first '<' when the
 * whole 32 bytes are CR-free, else -1 (a CR anywhere, or no '<' in
 * the window, takes the exact scan). The words are taken in memcpy
 * loading order and each hit lane converts at the boundary (#2298).
 * #2545: a literal ']' before the '<' also returns -1 — the exact
 * scan reports the ']]>' presence gate (saw_rb). */
static LEPTRIS_ALWAYS_INLINE ptrdiff_t dp_text_probe32(const char* s) {
    uint32_t w[8];
    memcpy(w, s, sizeof(w));
    uint32_t mcr = 0;
    for (int i = 0; i < 8; i++) {
        uint32_t v = w[i];
        if (LEPTRIS_HOST_BIG_ENDIAN) v = LEPTRIS_BSWAP32(v);
        uint32_t xc = v ^ 0x0D0D0D0Du;
        mcr |= (xc - 0x01010101u) & ~xc & 0x80808080u;
    }
    if (DP_UNLIKELY(mcr)) return -1;
    int rb_prev = 0;
    for (int i = 0; i < 8; i++) {
        uint32_t v = w[i];
        if (LEPTRIS_HOST_BIG_ENDIAN) v = LEPTRIS_BSWAP32(v);
        uint32_t xl = v ^ 0x3C3C3C3Cu;
        uint32_t m = (xl - 0x01010101u) & ~xl & 0x80808080u;
        uint32_t yr = v ^ 0x5D5D5D5Du;
        uint32_t mr = (yr - 0x01010101u) & ~yr & 0x80808080u;
        if (m) {
            int b = LEPTRIS_CTZ(m) >> 3;
            if (rb_prev) return -1;
            if (b > 0 && (mr & ((1u << (b * 8)) - 1u))) return -1;
            return (ptrdiff_t)(i * 4 + b);
        }
        rb_prev |= (mr != 0);
    }
    return -1;
}

/* Element source-offset journal append (wave 2). The out-of-line
 * leptris_elem_pos_record was 2.3% of the attr-heavy row and 5% of
 * pretty-ws — one real call per element for a capacity check and
 * three stores. The journal is pre-sized from the element census, so
 * the inline append is the whole story; only the grow (census
 * under-count) still calls out. Same entry bytes, same slot index
 * semantics as the shared function. */
static LEPTRIS_ALWAYS_INLINE int dp_pos_record(struct leptris_document* doc,
                                               struct leptris_element* elem,
                                               uint32_t start_tag_end,
                                               uint32_t element_end) {
    if (DP_LIKELY(doc->elem_pos_count < doc->elem_pos_cap)) {
        struct leptris_elem_pos_entry* e =
            &doc->elem_pos[doc->elem_pos_count];
        e->elem = elem;
        e->start_tag_end = start_tag_end;
        e->element_end = element_end;
        return (int)doc->elem_pos_count++;
    }
    return leptris_elem_pos_record(doc, elem, start_tag_end, element_end);
}

static LEPTRIS_ALWAYS_INLINE void dp_pos_close_at(
    struct leptris_document* doc, int slot, uint32_t element_end) {
    if (DP_LIKELY(slot >= 0 && (size_t)slot < doc->elem_pos_count)) {
        doc->elem_pos[slot].element_end = element_end;
    }
}

/* Unified +8/+12 tree-edge wiring (#2352): parent_off and next_sibling_off
 * sit at the same offsets in all six child-bearing node structs, so wiring
 * reads neither prev_last->type nor an offset table. */
static LEPTRIS_ALWAYS_INLINE void dp_wire_typed(
    LeptrisNode** last_slot, LeptrisElement LEPTRIS_RESTRICT parent,
    LeptrisNode* LEPTRIS_RESTRICT child, int is_elem,
    struct leptris_document* doc) {
    int32_t* par_field = &((LeptrisTreeNodeHdr*)child)->parent_off;
    *par_field = leptris_compact_int32_encode_doc_inline(child, parent,
                                                          par_field, doc);
    LeptrisNode* LEPTRIS_RESTRICT prev_last = *last_slot;
    if (prev_last) {
        int32_t* sib_field = &((LeptrisTreeNodeHdr*)prev_last)->next_sibling_off;
        *sib_field = leptris_compact_int32_encode_doc_inline(
            prev_last, child, sib_field, doc);
    } else {
        parent->first_child_off = leptris_compact_int32_encode_doc_inline(
            parent, child, &parent->first_child_off, doc);
    }
    *last_slot = child;
    if (is_elem) elem_child_count_inc(parent);
}

static inline void dp_wire_child(DParser* p, LeptrisElement parent,
                                  LeptrisNode* child) {
    if (!leptris_node_has_edges((unsigned)child->type)) return;
    dp_wire_typed(&p->last_child_stack[p->depth - 1], parent, child,
                  child->type == LEPTRIS_NODE_TYPE_ELEMENT, p->doc);
}
static LEPTRIS_ALWAYS_INLINE void dp_wire_elem(DParser* p,
                                               LeptrisElement parent,
                                               LeptrisElement child) {
    dp_wire_typed(&p->last_child_stack[p->depth - 1], parent,
                  (LeptrisNode*)child, 1, p->doc);
}
static LEPTRIS_ALWAYS_INLINE void dp_wire_text(DParser* p,
                                               LeptrisElement parent,
                                               LeptrisTextNode* child) {
    dp_wire_typed(&p->last_child_stack[p->depth - 1], parent,
                  (LeptrisNode*)child, 0, p->doc);
}
static LEPTRIS_ALWAYS_INLINE void dp_wire_cpi(DParser* p,
                                              LeptrisElement parent,
                                              LeptrisNode* child) {
    dp_wire_typed(&p->last_child_stack[p->depth - 1], parent, child, 0,
                  p->doc);
}

/* Append a node to the document-child chain (issue #580). The first
 * epilog capture moves the root element into the chain between the
 * prolog nodes and everything that follows. */
static LEPTRIS_ALWAYS_INLINE void dp_doc_child(DParser* p, LeptrisNode* n) {
    /* #612: document linkage — the #526 setters resolve the owning
     * document through owner_doc; parse-created doc-level nodes
     * must carry it exactly like leptris_pi_node_create ones. */
    if (n && n->type == LEPTRIS_NODE_TYPE_PI)
        ((LeptrisPINode*)n)->owner_doc = p->doc;
    else if (n && n->type == LEPTRIS_NODE_TYPE_COMMENT)
        ((LeptrisCommentNode*)n)->owner_doc = p->doc;
    if (!p->root_chained && p->root) {
        LeptrisNode* rn = (LeptrisNode*)p->root;
        if (p->dc_tail) leptris_node_set_next_sibling(p->dc_tail, rn);
        else p->dc_head = rn;
        p->dc_tail = rn;
        p->root_chained = 1;
    }
    if (p->dc_tail) leptris_node_set_next_sibling(p->dc_tail, n);
    else p->dc_head = n;
    p->dc_tail = n;
}

/* Lane-18 round 9: per-element lazy ns_cache. dp_ensure_cache was
 * called once per ATTRIBUTE (64 non-inlined calls + double compact
 * decode on a 4x16 doc) — the cache is now ensured once per element
 * on first use and parked on the parser.
 *
 * #2536: plain attribute-bearing elements no longer allocate an
 * ns_cache at all — their raw-attribute journal head rides the
 * bit0-tagged ns_cache_off (see element.h). This helper allocates a
 * FULL cache and is called only where namespace state is actually
 * needed (an xmlns declaration, a prefixed name, child-cache
 * materialization); a tagged journal head on the element is migrated
 * into the new cache's raw_attrs before the store. */
static struct leptris_ns_cache* dp_ensure_cache(DParser* p,
                                                LeptrisElement elem);

/* Lane-18 round 9: O(1) per-attr duplicate probe — open addressing,
 * linear probe, power-of-two slots, 0 = empty (dh 0 remaps to 1).
 * Returns 1 when dh is already present; the caller confirms with the
 * memcmp chain walk (a hash collision is safe, just slower). On OOM
 * returns 0 (dup detection is best-effort, first-wins unchanged). */
/* #2533: allocate the duplicate table (16 slots) or double it when the
 * generation's live load reached the probe limit. Reads p->attr_dup_used
 * as the live count (callers sync it first). Returns 1 when the table
 * changed, 0 when it already has room, -1 on allocation failure. Does
 * NOT probe/insert — the fast attr loop's resource-budget slow path
 * calls this directly, and dp_dup_seen_or_add rides it below. */
static int dp_dup_ensure_capacity(DParser* p) {
    if (DP_UNLIKELY(!p->attr_dup_slots)) {
        /* One block: slot words first, generation bytes after — the
         * probe touch pattern is slot+gen adjacent per probe step. */
        uint8_t* blk = (uint8_t*)leptris_pool_alloc(
            p->pool, 16 * (sizeof(uint32_t) + 1));
        if (!blk) return -1;
        p->attr_dup_slots = (uint32_t*)(void*)blk;
        p->attr_dup_gens = blk + 16 * sizeof(uint32_t);
        memset(blk, 0, 16 * (sizeof(uint32_t) + 1));
        p->attr_dup_mask = 15;
        p->attr_dup_used = 0;
        p->attr_dup_limit = 16 * 7 / 8 - 1;   /* 13: probe while used < 13 */
        /* attr_dup_gen was already bumped for this element by
         * dp_parse_attrs (starts at 1, never 0 mid-element); the
         * zeroed gens make every slot stale. */
        return 1;
    }
    if (DP_LIKELY(p->attr_dup_used < p->attr_dup_limit)) return 0;
    /* ×2 growth (was ×8): a 16-attr element hit the 14-slot
     * threshold inside a 16-slot table, so EVERY such doc paid a
     * 512B alloc + memset + full rehash on its first element, and
     * every later element memset 512B. 32 slots (load ≤50% at 16
     * attrs) keeps the probe at ~1 step; wide elements still grow
     * geometrically. Only THIS generation's entries rehash —
     * stale generations drop, keeping the table at the widest
     * element. */
    size_t ncap = (p->attr_dup_mask + 1) * 2;
    uint8_t* blk = (uint8_t*)leptris_pool_alloc(
        p->pool, ncap * (sizeof(uint32_t) + 1));
    if (!blk) return -1;
    uint32_t* nt = (uint32_t*)(void*)blk;
    uint8_t* ng = blk + ncap * sizeof(uint32_t);
    memset(blk, 0, ncap * (sizeof(uint32_t) + 1));
    for (size_t j = 0; j <= p->attr_dup_mask; j++) {
        if (p->attr_dup_gens[j] != p->attr_dup_gen) continue;
        uint32_t h = p->attr_dup_slots[j];
        size_t k = h & (ncap - 1);
        while (ng[k]) k = (k + 1) & (ncap - 1);
        nt[k] = h;
        ng[k] = p->attr_dup_gen;
    }
    p->attr_dup_slots = nt;
    p->attr_dup_gens = ng;
    p->attr_dup_mask = ncap - 1;
    p->attr_dup_limit = ncap * 7 / 8 - 1;
    return 1;
}

static int dp_dup_seen_or_add(DParser* p, uint32_t dh) {
    if (dp_dup_ensure_capacity(p) < 0) return 0;   /* OOM: best-effort */
    if (DP_UNLIKELY(!p->attr_dup_slots)) return 0;
    if (dh == 0) dh = 1;
    size_t i = dh & p->attr_dup_mask;
    while (p->attr_dup_gens[i] == p->attr_dup_gen) {
        if (p->attr_dup_slots[i] == dh) return 1;
        i = (i + 1) & p->attr_dup_mask;
    }
    p->attr_dup_slots[i] = dh;
    p->attr_dup_gens[i] = p->attr_dup_gen;
    p->attr_dup_used++;
    return 0;
}

/* Duplicate confirm — a hash hit (collision or genuine duplicate) is
 * settled bytewise against the element's real attribute chain; the
 * table is a prefilter only. Shared by dp_add_attr_inline and the
 * #2255 fast loop (wave 2). NOINLINE: the memcmp call setup leaves the
 * hot add body, and the path runs only on a hit. */
static LEPTRIS_NOINLINE int dp_attr_dup_confirm(
    LeptrisElement elem, const struct leptris_attribute* attr) {
    if (elem->first_attribute_off == 0) return 0;
    for (struct leptris_attribute* a =
             (struct leptris_attribute*)((char*)elem +
                                         elem->first_attribute_off);
         a; a = leptris_attr_next(a)) {
        if (a->name_view.length == attr->name_view.length &&
            a->name_view.data[0] == attr->name_view.data[0] &&
            memcmp(a->name_view.data, attr->name_view.data,
                   attr->name_view.length) == 0) {
            return 1;
        }
    }
    return 0;
}

/* "Attribute %s redefined" recovery diagnostic — the duplicate is
 * dropped (first definition wins, libxml2 recover semantics). */
static LEPTRIS_NOINLINE void dp_attr_dup_diag_name(
    DParser* p, const char* name, size_t name_len) {
    if (!p->doc) return;
    char qname[130];
    size_t ql = name_len < 129 ? name_len : 129;
    memcpy(qname, name, ql);
    qname[ql] = '\0';
    leptris_diag_emit(&p->doc->parse_diags, &p->doc->parse_diag_count,
                      &p->doc->parse_diag_cap, LEPTRIS_DIAG_RECOVER, NULL,
                      "Attribute %s redefined", qname);
}

static LEPTRIS_NOINLINE void dp_attr_dup_diag(
    DParser* p, const struct leptris_attribute* attr) {
    dp_attr_dup_diag_name(p, attr->name_view.data, attr->name_view.length);
}

/* #2545: XML 1.0 §3.1 WFC Unique Att Spec — a duplicate attribute on
 * one start tag is fatal on the strict lane. The failure message is
 * libxml2's ("Attribute %s redefined"); dp_parse_attrs stamps the
 * position when the start tag closes (libxml2 reports the closing
 * '>' / '/' byte). */
static LEPTRIS_NOINLINE void dp_attr_dup_fail(DParser* p, const char* name,
                                              size_t name_len) {
    char qname[130];
    size_t ql = name_len < 129 ? name_len : 129;
    memcpy(qname, name, ql);
    qname[ql] = '\0';
    snprintf(p->strict_fail_msg, sizeof(p->strict_fail_msg),
             "Attribute %s redefined", qname);
}

/* #2545: strict-lane record of the first duplicate on this start tag;
 * dp_parse_attrs fails when the tag closes. */
static LEPTRIS_ALWAYS_INLINE void dp_attr_dup_record_strict(
    DParser* p, const char* name, size_t name_len) {
    if (!p->dup_fail_name) {
        p->dup_fail_name = name;
        p->dup_fail_len = name_len;
    }
}

/* #2545: duplicate namespace declaration on one start tag — the
 * declarations chain is the element's own namespace surface (xmlns
 * attrs never enter the attribute chain). A NULL prefix is the
 * default `xmlns=` declaration; otherwise "xmlns:P" carries prefix P
 * (name_len > 6). */
static LEPTRIS_NOINLINE int dp_ns_dup_confirm(DParser* p,
                                              LeptrisElement elem,
                                              const char* name_start,
                                              size_t name_len) {
    struct leptris_ns_cache* ecache =
        elem_get_ns_cache_doc(elem, p->doc);
    if (!ecache) return 0;
    const char* want = name_len > 6 ? name_start + 6 : NULL;
    size_t want_len = name_len > 6 ? name_len - 6 : 0;
    for (struct leptris_namespace* d = ecache->declarations; d;
         d = d->next) {
        if (!want) {
            if (!d->prefix) return 1;
        } else if (d->prefix && strlen(d->prefix) == want_len &&
                   memcmp(d->prefix, want, want_len) == 0) {
            return 1;
        }
    }
    return 0;
}

/* Raw-view journal (#635) refill: one pool chunk (128 entries, 32 in the
 * sub-KB class — #2473); returns the first slot of the fresh chunk
 * (cursor NOT advanced; callers write the slot and bump p->raw_cursor
 * past it — #2533: the fast loop's budget slow path refills capacity
 * before the attribute is committed), or NULL on OOM. Shared by
 * dp_add_attr_inline, dp_raw_attr and the fast loop. */
static LEPTRIS_NOINLINE struct leptris_raw_attr* dp_raw_refill(DParser* p) {
    size_t n = p->tiny_pages ? DP_TINY_RAW_CHUNK : 128u;
    struct leptris_raw_attr* ra = (struct leptris_raw_attr*)leptris_pool_alloc(
        p->pool, n * sizeof(struct leptris_raw_attr));
    if (!ra) return NULL;
    p->raw_end = ra + n;
    p->raw_cursor = ra;
    return ra;
}

/* Per-kind page refillers inside the non-compacting arena (#2352).
 * Each carves a fixed-size page from the pool (falling back to one slot
 * under tight OOM limits) and leaves the cursor past the returned slot. */
static LEPTRIS_NOINLINE LeptrisElement dp_elem_refill(DParser* p) {
    size_t n = p->elem_page_cap;
    p->elem_page_cap = p->tiny_pages ? DP_TINY_PAGE_SLOTS : DP_ELEM_PAGE_CAP;
    LeptrisElement blk = (LeptrisElement)leptris_pool_alloc(
        p->pool, n * sizeof(struct leptris_element));
    if (DP_UNLIKELY(!blk)) {
        n = 1;
        blk = (LeptrisElement)leptris_pool_alloc(
            p->pool, sizeof(struct leptris_element));
        if (!blk) return NULL;
    }
    /* #2604: no whole-page memset — the classic lane zeroes each
     * element it carves from the page (dp_fill_classic_elem), and the
     * unused tail slots of this page are never handed to the page loop
     * (which owns separate raw_elem pages and initializes every field
     * itself). A 32-slot tiny page was 1.15 KB of memset per parse for
     * the one or two elements the classic lane actually creates. */
    p->elem_end = blk + n;
    p->elem_cursor = blk + 1;
    p->elem_count++;
    return blk;
}

static LEPTRIS_NOINLINE struct leptris_attribute* dp_attr_refill(DParser* p) {
    size_t n = p->attr_page_cap;
    p->attr_page_cap = p->tiny_pages ? DP_TINY_PAGE_SLOTS : DP_ATTR_PAGE_CAP;
    struct leptris_attribute* blk = (struct leptris_attribute*)leptris_pool_alloc(
        p->pool, n * sizeof(struct leptris_attribute));
    if (DP_UNLIKELY(!blk)) {
        n = 1;
        blk = (struct leptris_attribute*)leptris_pool_alloc(
            p->pool, sizeof(struct leptris_attribute));
        if (!blk) return NULL;
    }
    p->attr_end = blk + n;
    p->attr_cursor = blk + 1;
    return blk;
}

static LEPTRIS_ALWAYS_INLINE void dp_wire_attr_next(
    struct leptris_attribute* tail, struct leptris_attribute* attr) {
    ptrdiff_t d = (char*)attr - (char*)tail;
    /* One unsigned compare covers both ends (a negative delta wraps
     * above the bound). d < 2^18 is exactly the int16 cp16 range for a
     * positive d: (d >> 3) <= 32767 iff d < 262144, and 2^18 is a
     * single cmp immediate on every target (the 262137 form needed a
     * second movk on AArch64). Attribute slots are 40-byte structs, so
     * d is always a multiple of 8 and the low bits never matter. */
    if (DP_LIKELY((size_t)d < (1u << 18))) {
        tail->next_cp = (int16_t)(d >> 3);
    } else {
        leptris_attr_set_next(tail, attr);
    }
}

/* leptris#2284: a second ':' in the local part — the spelling is no
 * QName (Namespaces 1.0: an NCName has no ':'). Still well-formed XML
 * 1.0 (§2.3 ':' is a NameChar), so the document is usable and the
 * event rides the recover-class parse diagnostic channel exactly like
 * "Attribute %s redefined" — the channel the ns machinery reports
 * non-conformant-but-usable input on — never a tag mismatch. The
 * prefix and local part are the split's NUL-terminated scratch spans.
 * Shared by the open tag, the attribute add, and the interleaved
 * build. */
static LEPTRIS_NOINLINE void dp_note_multicolon(DParser* p,
                                                const char* prefix,
                                                const char* local) {
    if (!p->doc) return;
    leptris_diag_emit(&p->doc->parse_diags, &p->doc->parse_diag_count,
                      &p->doc->parse_diag_cap, LEPTRIS_DIAG_RECOVER, NULL,
                      "QName %s:%s: two colons in a QName", prefix, local);
}

/* #2428 recover-mode entity decoder (defined with the text lane
 * helpers below); the attribute value path reuses it under #2548. */
static char* dp_recover_text_decode(DParser* p, const char* s, size_t len);

/* Inline attribute allocation. Takes the next slot from the
 * pre-allocated attr_block (bump pointer) when capacity remains,
 * else falls back to a per-attr pool_alloc. Both name and value
 * are zero-copy pointers into the buffer copy (already NUL-
 * terminated in-place by the caller). Skips name interning and
 * value pool_strdup entirely — direct_parse path excludes entity
 * inputs, so has_entities is always 0. */
/* #2255: ALWAYS_INLINE is load-bearing now that the fast loop adds a
 * second call site — with two sites clang demoted the add to an
 * out-of-line function and every attribute paid a real call/prologue
 * again (the exact cost #1842 inlined away: the twin loop measured
 * +9% wall clock with the add out-of-line). Wave 2: the fast loop
 * owns its add in register-resident form, so this is the general
 * loop's add again. */
static LEPTRIS_ALWAYS_INLINE int dp_add_attr_inline(DParser* p, LeptrisElement elem,
                                      char* name, char* val,
                                      uint64_t name_len_hash,
                                      size_t val_len, uint32_t ws_amp,
                                      const char* name_colon) {
    /* #2032 arm64 codegen: the 10-argument form overflowed the 8
     * register-argument window — name_colon plus a flags word spilled
     * to the caller's frame, and the entry reload dominated the
     * on-runner profile (the prologue's six store-pairs plus the
     * stack-arg reload were ~13% of the function's samples under
     * gcc-13). Packing len|hash<<32 and the two scan flags into
     * scalars keeps every argument in a register. */
    size_t name_len = (size_t)(name_len_hash & 0xFFFFFFFFu);
    uint32_t name_hash = (uint32_t)(name_len_hash >> 32);
    int has_amp = (int)(ws_amp & 1u);
    int has_ws = (int)((ws_amp >> 1) & 1u);
    /* Bit 2: a second ':' follows the split (leptris#2302). */
    int name_multi = (int)((ws_amp >> 2) & 1u);
    /* Raw-view pointer (pre-normalization) — the #635 surface shows
     * source views; the normalized/entity-expanded replacements
     * below rebind val. */
    const char* raw_val = val;
    /* Live value length — the §2.11 collapse (#326) shrinks it. */
    size_t vlen = val_len;
    /* Attribute-value normalization (XML 1.0 §3.3.3, issue #576):
     * each literal tab/LF/CR in a CDATA attribute becomes a single
     * space. Character references (&#9;) are ASCII text here —
     * untouched by the replacement, so they expand later as literal
     * whitespace, exactly as the spec requires. Clean values keep
     * the zero-copy view; only affected values pay the pool copy. */
    if (has_ws) {
        char* norm = (char*)leptris_pool_alloc(p->pool, val_len + 1);
        if (!norm) return -1;
        /* §2.11 (#326): CRLF is ONE line break — it collapses to a
         * single space (libxml2/pugixml parity) before the §3.3.3
         * break-to-space mapping; lone CR likewise. */
        size_t wl = 0;
        for (size_t i = 0; i < val_len; i++) {
            char ch = val[i];
            if (ch == '\r' && i + 1 < val_len && val[i + 1] == '\n') {
                i++;
            }
            norm[wl++] = (ch == '\t' || ch == '\n' || ch == '\r')
                             ? ' ' : ch;
        }
        norm[wl] = '\0';
        val = norm;
        vlen = wl;
    }
    struct leptris_attribute* attr = p->attr_cursor;
    if (DP_UNLIKELY(attr >= p->attr_end)) {
        attr = dp_attr_refill(p);
        if (!attr) return -1;
    } else {
        p->attr_cursor = attr + 1;
    }
    p->attr_count++;

    attr->name_view = leptris_sv_from_ptr(name, name_len);
    leptris_attr_value_set_heap(attr, leptris_sv_from_ptr(val, vlen));
    /* #1125: the name NUL (at name_end) and the value NUL (at the
     * closing quote) get restored after parse — both views must
     * materialize. The normalized/entity-expanded replacements below
     * overwrite the value view; only the survivor pays the copy. */
    /* Round 19 packed tail: single name_hash store carries both the
     * lazy-hash sentinel (0) and the entity flag (bit 15). Entity
     * routing (has_amp from the caller's fused scan):
     * - DTD present: eagerly expand; the owned pool copy REPLACES
     *   the view, entities=0.
     * - No DTD: view stays raw, entities=1 — accessors expand
     *   predefined entities lazily on first read.
     * - No '&': nothing to do. */
    unsigned ent = 0;
    if (vlen > 0 && has_amp) {
        if (p->dtd) {
            LeptrisStringView dsv = leptris_sv_from_ptr(val, vlen);
            unsigned eflags = LEPTRIS_ENTITY_EXPAND_ATTR_NORMWS;
            if (!p->recover) eflags |= LEPTRIS_ENTITY_EXPAND_ATTR_WFC;
            const char* bad_entity = NULL;
            int cycle = 0;
            char* expanded = leptris_decode_entities_view_with_dtd_ctx(
                &dsv, p->dtd, p->pool, eflags, &bad_entity, &cycle);
            if (expanded) {
                leptris_attr_value_set_heap(attr, leptris_sv_from_cstr(expanded));
            } else if (leptris_dtd_entity_limit_hit(p->dtd)) {
                /* leptris#2281: breached expansion limit — the parse
                 * fails; the lazy-raw fallback below is for cycles and
                 * OOM only, never for a limit (no silent truncation). */
                dp_note_entity_limit(p);
                return -1;
            } else if (bad_entity) {
                /* #2544: WFC: No < in Attribute Values. */
                snprintf(p->strict_fail_msg,
                         sizeof(p->strict_fail_msg),
                         "'<' in entity '%s' is not allowed in "
                         "attributes values", bad_entity);
                return -1;
            } else if (cycle && !p->recover) {
                snprintf(p->strict_fail_msg,
                         sizeof(p->strict_fail_msg),
                         "Detected an entity reference loop");
                return -1;
            } else {
                ent = 1;
            }
        } else if (p->recover) {
            /* #2548: recover-mode attribute values follow the text
             * lane (#2428): valid predefined/numeric references decode
             * and a malformed or undefined reference drops its consumed
             * prefix with a diagnostic (libxml2 XML_PARSE_RECOVER). */
            char* expanded = dp_recover_text_decode(p, val, vlen);
            if (expanded) {
                leptris_attr_value_set_heap(
                    attr, leptris_sv_from_cstr(expanded));
            } else {
                ent = 1;
            }
        } else {
            ent = 1;
        }
    }
    attr->name_hash = (uint16_t)(ent << 15);
    attr->ns_cache_off = 0;  /* TODO 173: side cache allocated on demand */
    /* #542 fused into the parse loop (was the post-loop
     * dp_stamp_attr_owners pass): a prefixed attr name gets its
     * ns side-cache HERE — owner stamped, prefix materialized from
     * the just-scanned name. Per-attr independent; order within the
     * element is irrelevant. Unprefixed names pay one NULL check. */
    if (name_colon) {
        if (DP_UNLIKELY(name_multi)) {
            /* A second ':' in the local part is the namespace
             * diagnostic's business, exactly as for an element name
             * (#2284). The name is NUL-terminated at its end here; the
             * split's two spans are made NUL-terminated for the message
             * and the separator byte restored — the view keeps the
             * spelling. */
            char* sep = (char*)name_colon;
            char saved = *sep;
            *sep = '\0';
            dp_note_multicolon(p, name, sep + 1);
            *sep = saved;
        }
        struct leptris_attr_ns_cache* c =
            (struct leptris_attr_ns_cache*)leptris_pool_alloc(
                p->pool, sizeof(*c));
        if (c) {
            memset(c, 0, sizeof(*c));
            size_t pl = (size_t)(name_colon - name);
            char* pfx = (char*)leptris_pool_alloc(p->pool, pl + 1);
            if (pfx) {
                memcpy(pfx, name, pl);
                pfx[pl] = '\0';
                c->prefix = pfx;
            }
            c->owner_elem = elem;
            attr_set_ns_cache(attr, c);
        }
    }
    /* TODO 183 Phase 5 (TODO 181 Phase D): cp16 sibling edge. Attrs of
     * one element are adjacent attr_block slots (distance ≤ K × 40 B,
     * far inside cp16 range) — direct store, no encoder call on the
     * hot path. The defensive walk below uses the decoder. */
    attr->next_cp = 0;

    /* Wire attr into elem's attr list. TODO 159 Phase G: use the
     * parser-local last-attr cache for O(1) wiring instead of walking
     * to find the tail (was O(N) per attr, O(N²) per element).
     *
     * Careful: first_attribute_off == 0 means empty list. We can't decode
     * the pointer and check for NULL — at offset 0 the decoded pointer
     * is `elem` itself, which is non-NULL. Check the offset field. */
    /* #1200: duplicate-attribute detection. Prefilter on (len,
     * first byte) — a mismatching pair costs two loads; the memcmp
     * only runs on genuine candidates. First definition wins
     * (libxml2 recover semantics, and the digest's first-wins
     * becomes official); the duplicate never enters the chain, it
     * costs its already-carved slot.
     *
     * #1842 cut: the steady-state probe is INLINED here — the
     * out-of-line call per attribute cost ~4-6 cycles of
     * call/prologue on the attrparse row (dp_dup_seen_or_add was
     * 10% of the no-inline profile). The table-miss fast path is
     * five loads/stores; alloc/grow falls back to the function. */
    if (!(p->skip_flags & LEPTRIS_PARSE_SKIP_DUP_DETECTION)) {
        int seen = 0;
        if (DP_LIKELY(p->attr_dup_slots) &&
            DP_LIKELY(p->attr_dup_used < p->attr_dup_limit)) {
            /* #2255: generation-stamped probe — a slot from an
             * earlier element is dead; the memset the reset used to
             * pay is gone. Same probe order: the walk stops at the
             * first slot whose generation differs (or 0, never
             * allocated this generation), which is exactly where the
             * memset'd table's first zero slot sat. */
            uint32_t dh = name_hash ? name_hash : 1;
            size_t i = dh & p->attr_dup_mask;
            while (p->attr_dup_gens[i] == p->attr_dup_gen) {
                if (p->attr_dup_slots[i] == dh) { seen = 1; break; }
                i = (i + 1) & p->attr_dup_mask;
            }
            if (!seen) {
                p->attr_dup_slots[i] = dh;
                p->attr_dup_gens[i] = p->attr_dup_gen;
                p->attr_dup_used++;
            }
        } else {
            seen = dp_dup_seen_or_add(p, name_hash);
        }
        /* Hash hit: the real chain decides (collision vs genuine
         * duplicate) — shared confirm + diagnostic (wave 2). #2545:
         * strict records the violation and fails when the start tag
         * closes (libxml2's position); RECOVER keeps first-wins + the
         * diagnostic (duplicate dropped). */
        if (seen && dp_attr_dup_confirm(elem, attr)) {
            if (DP_UNLIKELY(!p->recover))
                dp_attr_dup_record_strict(p, attr->name_view.data,
                                          attr->name_view.length);
            else
                dp_attr_dup_diag(p, attr);
            /* 1 = duplicate skipped (keep first): the caller skips
             * the raw-attr registration so BOTH surfaces agree. */
            return 1;
        }
    }
    if (elem->first_attribute_off != 0) {
        /* Cache should always be valid mid-parse. Fall back to walk
         * only if cache is NULL (defensive — shouldn't happen). */
        struct leptris_attribute* tail = p->current_elem_last_attr;
        if (tail) {
            dp_wire_attr_next(tail, attr);
        } else {
            tail = (struct leptris_attribute*)((char*)elem + elem->first_attribute_off);
            while (leptris_attr_next(tail)) tail = leptris_attr_next(tail);
            leptris_attr_set_next(tail, attr);
        }
    } else {
        /* First attr of this element: the only place the elem->attr
         * offset is ever needed. Doc-aware encoder: an arena spill can
         * place the attr page in an extension block far outside the
         * int32 range (fuzz: a 1.2 TB delta truncated to a wild
         * pointer) — the overflow table holds the far target, keyed by
         * the field address and cleaned with the document. */
        elem->first_attribute_off =
            leptris_compact_int32_encode_doc_inline(
                elem, attr, &elem->first_attribute_off, p->doc);
    }
    p->current_elem_last_attr = attr;
    p->cur_attr_count++;
    /* Lane-18 round 9: raw-view registration fused here (was a
     * second out-of-line call per attr); the dup path returned 1
     * above so both surfaces still agree.
     *
     * LEPTRIS/leptris#1431 REVERT (round 17a's lazy journal): the
     * raw journal MUST stay eager. The binding GC-frees documents
     * while Element wrappers survive; on a freed element the
     * accessor's journal path reads exactly one stale field
     * (ns_cache_off, stale-zero -> clean early return), while the
     * chain-synthesis path walked the whole freed chain and
     * segfaulted six CI platforms. Restores the 1.9.268 contract;
     * lazy journaling returns only with a real lifetime contract.
     *
     * #2536: the journal no longer forces an ns_cache allocation —
     * plain elements keep the head in ns_cache_off (bit0-tagged); a
     * full cache (xmlns/prefix) receives it in cache->raw_attrs. */
    {
        struct leptris_raw_attr* ra = p->raw_cursor;
        if (DP_UNLIKELY(ra >= p->raw_end)) {
            ra = dp_raw_refill(p);
            if (!ra) return -1;
        }
        p->raw_cursor = ra + 1;
        ra->qname = name;
        ra->value = raw_val;
        ra->next = NULL;
        if (p->raw_last) {
            p->raw_last->next = ra;
        } else {
            struct leptris_ns_cache* cache = p->cur_elem_cache;
            if (!cache)
                cache = elem_get_ns_cache_doc(elem, p->doc);
            if (cache) cache->raw_attrs = ra;
            else elem_set_raw_journal_doc(elem, ra, p->doc);
        }
        p->raw_last = ra;
    }
    return 0;
}

/* ---- Strict DOCTYPE / internal-subset syntax (#2547) ----------------
 *
 * XML 1.0 §2.8 doctypedecl and §3.2–§3.4 markup declarations. The
 * DOCTYPE branch below used to skip the declaration's external ID and
 * internal subset without validating the grammar, so malformed subsets
 * ("<!ELEMENTITY ...>", missing S after a name, a newline inside the
 * ENTITY keyword, unterminated literals, trailing garbage after ']')
 * parsed cleanly on the strict lane while libxml2 rejects them.
 *
 * The validator runs ONLY on the strict lane (!recover) and is
 * read-only over [start, end): on failure it reports the offending
 * buffer position and a static message; on success it hands back the
 * name / external-ID / subset spans so the DOCTYPE extraction uses
 * the grammar's own boundaries (a '>' or '[' inside a literal, or a
 * ']' inside a PI, no longer mis-terminates the superset). Recover
 * mode keeps its best-effort scan. */

#define DP_DTD_MAX_NEST 64

typedef struct {
    char* name;
    size_t name_len;
    char* public_id;
    size_t public_id_len;
    char* system_id;
    size_t system_id_len;
    char* subset_start;
    char* subset_end;
    char* after;             /* first byte past the DOCTYPE's '>' */
} DpDtdInfo;

typedef struct {
    char* pos;
    char* end;
    char* err_pos;
    const char* err_msg;
    int xml11;
} DpDtdSyn;

static int dp_dtd_fail(DpDtdSyn* s, char* at, const char* msg) {
    s->err_pos = at;
    s->err_msg = msg;
    return 0;
}

static void dp_dtd_s_opt(DpDtdSyn* s) {
    while (s->pos < s->end && IS_WS(*s->pos)) s->pos++;
}

/* Required S: at least one XML whitespace byte, skipped. */
static int dp_dtd_s_req(DpDtdSyn* s, const char* msg) {
    char* q = s->pos;
    while (q < s->end && IS_WS(*q)) q++;
    if (q == s->pos)
        return dp_dtd_fail(s, s->pos, msg);
    s->pos = q;
    return 1;
}

static int dp_dtd_name(DpDtdSyn* s, const char* msg) {
    if (s->pos >= s->end || !IS_NAME_START(*s->pos))
        return dp_dtd_fail(s, s->pos, msg);
    s->pos++;
    while (s->pos < s->end && IS_NAME_CHAR(*s->pos)) s->pos++;
    return 1;
}

static int dp_dtd_nmtoken(DpDtdSyn* s, const char* msg) {
    char* start = s->pos;
    while (s->pos < s->end && IS_NAME_CHAR(*s->pos)) s->pos++;
    if (s->pos == start)
        return dp_dtd_fail(s, start, msg);
    return 1;
}

static int dp_dtd_has(const DpDtdSyn* s, const char* lit, size_t len) {
    return (size_t)(s->end - s->pos) >= len &&
           memcmp(s->pos, lit, len) == 0;
}

/* XML 1.0 [2] Char. */
static int dp_dtd_xml_char(unsigned long v) {
    return v == 0x9u || v == 0xAu || v == 0xDu ||
           (v >= 0x20u && v <= 0xD7FFu) ||
           (v >= 0xE000u && v <= 0xFFFDu) ||
           (v >= 0x10000u && v <= 0x10FFFFu);
}

/* XML 1.1 §2.2 Char (defined with the text-reference checks below). */
static int dp_is_xml11_char(unsigned long cp);

/* Reference ::= EntityRef | CharRef (XML 1.0 [67]/[66]). */
static int dp_dtd_reference(DpDtdSyn* s, const char* msg) {
    char* start = s->pos; /* '&' */
    char* q = s->pos + 1;
    if (q >= s->end) return dp_dtd_fail(s, start, msg);
    if (*q == '#') {
        q++;
        unsigned long v = 0;
        int digits = 0;
        if (q < s->end && *q == 'x') {
            q++;
            while (q < s->end) {
                char c = *q;
                unsigned d;
                if (c >= '0' && c <= '9') d = (unsigned)(c - '0');
                else if (c >= 'a' && c <= 'f') d = (unsigned)(c - 'a' + 10);
                else if (c >= 'A' && c <= 'F') d = (unsigned)(c - 'A' + 10);
                else break;
                if (v <= 0x10FFFFu) v = v * 16u + d;
                digits++;
                q++;
            }
        } else {
            while (q < s->end && *q >= '0' && *q <= '9') {
                if (v <= 0x10FFFFu) v = v * 10u + (unsigned)(*q - '0');
                digits++;
                q++;
            }
        }
        if (digits == 0 || q >= s->end || *q != ';')
            return dp_dtd_fail(s, start, msg);
        if (v > 0x10FFFFu ||
            !(s->xml11 ? dp_is_xml11_char(v) : dp_dtd_xml_char(v)))
            return dp_dtd_fail(s, start,
                "character reference out of bounds");
        s->pos = q + 1;
        return 1;
    }
    if (q >= s->end || !IS_NAME_START(*q))
        return dp_dtd_fail(s, start, msg);
    q++;
    while (q < s->end && IS_NAME_CHAR(*q)) q++;
    if (q >= s->end || *q != ';')
        return dp_dtd_fail(s, start, msg);
    s->pos = q + 1;
    return 1;
}

/* SystemLiteral ::= ('"' [^"]* '"') | ("'" [^']* "'"). */
static int dp_dtd_system_literal(DpDtdSyn* s, char** out,
                                 size_t* out_len) {
    if (s->pos >= s->end || (*s->pos != '"' && *s->pos != '\''))
        return dp_dtd_fail(s, s->pos, "quoted system literal expected");
    char q = *s->pos++;
    char* start = s->pos;
    while (s->pos < s->end && *s->pos != q) s->pos++;
    if (s->pos >= s->end)
        return dp_dtd_fail(s, start, "system literal not terminated");
    if (out) *out = start;
    if (out_len) *out_len = (size_t)(s->pos - start);
    s->pos++;
    return 1;
}

/* XML 1.0 [13] PubidChar. */
static int dp_dtd_pubid_char(unsigned char c) {
    if (c == 0) return 0;
    if (c == ' ' || c == '\r' || c == '\n') return 1;
    if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
        (c >= '0' && c <= '9'))
        return 1;
    switch (c) {
    case '-': case '\'': case '(': case ')': case '+': case ',':
    case '.': case '/': case ':': case '=': case '?': case ';':
    case '!': case '*': case '#': case '@': case '$': case '_':
    case '%':
        return 1;
    default:
        return 0;
    }
}

/* PubidLiteral ::= '"' PubidChar* '"' | "'" (PubidChar - "'")* "'". */
static int dp_dtd_pubid_literal(DpDtdSyn* s, char** out,
                                size_t* out_len) {
    if (s->pos >= s->end || (*s->pos != '"' && *s->pos != '\''))
        return dp_dtd_fail(s, s->pos, "quoted public identifier expected");
    char q = *s->pos++;
    char* start = s->pos;
    while (s->pos < s->end && *s->pos != q) {
        if (!dp_dtd_pubid_char((unsigned char)*s->pos))
            return dp_dtd_fail(s, s->pos,
                "invalid character in public identifier");
        s->pos++;
    }
    if (s->pos >= s->end)
        return dp_dtd_fail(s, start, "public identifier not terminated");
    if (out) *out = start;
    if (out_len) *out_len = (size_t)(s->pos - start);
    s->pos++;
    return 1;
}

/* EntityValue in the internal subset: '%' is forbidden (WFC: PEs in
 * Internal Subset — libxml2: "PEReferences forbidden in internal
 * subset"), and '&' must open a well-formed Reference. */
static int dp_dtd_entity_value(DpDtdSyn* s) {
    if (s->pos >= s->end || (*s->pos != '"' && *s->pos != '\''))
        return dp_dtd_fail(s, s->pos, "entity value expected");
    char* start = s->pos;
    char q = *s->pos++;
    while (s->pos < s->end) {
        char c = *s->pos;
        if (c == q) {
            s->pos++;
            return 1;
        }
        if (c == '&') {
            if (!dp_dtd_reference(s, "invalid reference in entity value"))
                return 0;
            continue;
        }
        if (c == '%')
            return dp_dtd_fail(s, s->pos,
                "PEReferences forbidden in internal subset");
        s->pos++;
    }
    return dp_dtd_fail(s, start, "entity value not terminated");
}

/* AttValue ::= '"' ([^<&"] | Reference)* '"' | "'" ([^<&'] | Reference)* "'". */
static int dp_dtd_att_value(DpDtdSyn* s) {
    if (s->pos >= s->end || (*s->pos != '"' && *s->pos != '\''))
        return dp_dtd_fail(s, s->pos,
            "quoted attribute default value expected");
    char* start = s->pos;
    char q = *s->pos++;
    while (s->pos < s->end) {
        char c = *s->pos;
        if (c == q) {
            s->pos++;
            return 1;
        }
        if (c == '<')
            return dp_dtd_fail(s, s->pos,
                "Unescaped '<' not allowed in attributes values");
        if (c == '&') {
            if (!dp_dtd_reference(s,
                    "invalid reference in attribute default value"))
                return 0;
            continue;
        }
        s->pos++;
    }
    return dp_dtd_fail(s, start, "attribute default value not terminated");
}

/* Comment ::= '<!--' ((Char - '-') | ('-' (Char - '-')))* '-->'. */
static int dp_dtd_comment(DpDtdSyn* s) {
    char* start = s->pos;
    s->pos += 4; /* "<!--" */
    while (s->pos < s->end) {
        if (*s->pos == '-' && s->pos + 1 < s->end && s->pos[1] == '-') {
            if (s->pos + 2 < s->end && s->pos[2] == '>') {
                s->pos += 3;
                return 1;
            }
            return dp_dtd_fail(s, s->pos, "Double hyphen within comment");
        }
        s->pos++;
    }
    return dp_dtd_fail(s, start, "Comment not terminated");
}

/* PI ::= '<?' PITarget (S (Char* - (Char* '?>' Char*)))? '?>'. */
static int dp_dtd_pi(DpDtdSyn* s) {
    char* start = s->pos;
    s->pos += 2; /* "<?" */
    char* target = s->pos;
    if (s->pos >= s->end || !IS_NAME_START(*s->pos))
        return dp_dtd_fail(s, start, "invalid processing instruction target");
    s->pos++;
    while (s->pos < s->end && IS_NAME_CHAR(*s->pos)) s->pos++;
    size_t tlen = (size_t)(s->pos - target);
    if (tlen == 3 && (target[0] == 'x' || target[0] == 'X') &&
        (target[1] == 'm' || target[1] == 'M') &&
        (target[2] == 'l' || target[2] == 'L'))
        return dp_dtd_fail(s, start,
            "XML declaration allowed only at the start of the document");
    if (s->pos < s->end && *s->pos == '?') {
        if (s->pos + 1 < s->end && s->pos[1] == '>') {
            s->pos += 2;
            return 1;
        }
        return dp_dtd_fail(s, s->pos, "ParsePI: PI need space or '?>'");
    }
    if (!dp_dtd_s_req(s, "ParsePI: PI target space expected")) return 0;
    while (s->pos < s->end) {
        if (*s->pos == '?' && s->pos + 1 < s->end && s->pos[1] == '>') {
            s->pos += 2;
            return 1;
        }
        s->pos++;
    }
    return dp_dtd_fail(s, start, "Processing instruction not terminated");
}

/* PEReference ::= '%' Name ';' (DeclSep position). */
static int dp_dtd_pe_ref(DpDtdSyn* s) {
    char* start = s->pos;
    s->pos++; /* '%' */
    if (s->pos >= s->end || !IS_NAME_START(*s->pos))
        return dp_dtd_fail(s, start, "invalid parameter entity reference");
    s->pos++;
    while (s->pos < s->end && IS_NAME_CHAR(*s->pos)) s->pos++;
    if (s->pos >= s->end || *s->pos != ';')
        return dp_dtd_fail(s, start,
            "parameter entity reference: expecting ';'");
    s->pos++;
    return 1;
}

/* cp ::= (Name | choice | seq) ('?' | '*' | '+')? */
static int dp_dtd_cp(DpDtdSyn* s, int depth) {
    if (depth > DP_DTD_MAX_NEST)
        return dp_dtd_fail(s, s->pos, "content model nested too deeply");
    if (s->pos >= s->end)
        return dp_dtd_fail(s, s->pos,
            "ContentDecl : Name or '(' expected");
    if (*s->pos == '(') {
        s->pos++; /* '(' */
        dp_dtd_s_opt(s);
        if (!dp_dtd_cp(s, depth + 1)) return 0;
        dp_dtd_s_opt(s);
        int sep = 0;
        if (s->pos < s->end && (*s->pos == '|' || *s->pos == ',')) {
            sep = *s->pos;
            while (s->pos < s->end && *s->pos == sep) {
                s->pos++;
                dp_dtd_s_opt(s);
                if (!dp_dtd_cp(s, depth + 1)) return 0;
                dp_dtd_s_opt(s);
            }
            if (s->pos < s->end &&
                (*s->pos == '|' || *s->pos == ',')) {
                /* mixing ',' and '|' at one level: grammar picks one */
                return dp_dtd_fail(s, s->pos,
                    sep == '|' ? "xmlParseElementChildrenContentDecl : '|' expected"
                               : "xmlParseElementChildrenContentDecl : ',' expected");
            }
        }
        if (s->pos >= s->end || *s->pos != ')')
            return dp_dtd_fail(s, s->pos, "ContentDecl : ')' expected");
        s->pos++;
    } else if (IS_NAME_START(*s->pos)) {
        if (!dp_dtd_name(s, "ContentDecl : Name expected")) return 0;
    } else {
        return dp_dtd_fail(s, s->pos,
            "ContentDecl : Name or '(' expected");
    }
    if (s->pos < s->end &&
        (*s->pos == '?' || *s->pos == '*' || *s->pos == '+'))
        s->pos++;
    return 1;
}

/* contentspec ::= 'EMPTY' | 'ANY' | Mixed | children */
static int dp_dtd_contentspec(DpDtdSyn* s) {
    if (s->pos >= s->end)
        return dp_dtd_fail(s, s->pos, "Content model expected");
    if (*s->pos == '(') {
        char* q = s->pos + 1;
        while (q < s->end && IS_WS(*q)) q++;
        if ((size_t)(s->end - q) >= 7 &&
            memcmp(q, "#PCDATA", 7) == 0) {
            /* Mixed ::= '(' S? '#PCDATA' (S? '|' S? Name)* S? ')*'
             *         | '(' S? '#PCDATA' S? ')' */
            s->pos = q + 7;
            dp_dtd_s_opt(s);
            if (s->pos < s->end && *s->pos == ')') {
                s->pos++;
                /* the lone form has no '*'; (#PCDATA)* also matches */
                if (s->pos < s->end && *s->pos == '*') s->pos++;
                return 1;
            }
            if (s->pos >= s->end || *s->pos != '|')
                return dp_dtd_fail(s, s->pos,
                    "MixedContentDecl : '|' or ')*' expected");
            while (s->pos < s->end && *s->pos == '|') {
                s->pos++;
                dp_dtd_s_opt(s);
                if (!dp_dtd_name(s,
                        "MixedContentDecl : Name expected"))
                    return 0;
                dp_dtd_s_opt(s);
            }
            if (s->pos >= s->end || *s->pos != ')' ||
                s->pos + 1 >= s->end || s->pos[1] != '*')
                return dp_dtd_fail(s, s->pos,
                    "MixedContentDecl : '|' or ')*' expected");
            s->pos += 2;
            return 1;
        }
        return dp_dtd_cp(s, 0);
    }
    if ((size_t)(s->end - s->pos) >= 5 &&
        memcmp(s->pos, "EMPTY", 5) == 0) {
        s->pos += 5;
        return 1;
    }
    if ((size_t)(s->end - s->pos) >= 3 &&
        memcmp(s->pos, "ANY", 3) == 0) {
        s->pos += 3;
        return 1;
    }
    return dp_dtd_fail(s, s->pos, "Content model expected");
}

/* elementdecl ::= '<!ELEMENT' S Name S contentspec S? '>' */
static int dp_dtd_element_decl(DpDtdSyn* s) {
    s->pos += 9; /* "<!ELEMENT" */
    if (!dp_dtd_s_req(s, "Space required after 'ELEMENT'")) return 0;
    if (!dp_dtd_name(s, "xmlParseElementDecl: element name expected"))
        return 0;
    if (!dp_dtd_s_req(s, "Space required after the element name"))
        return 0;
    if (!dp_dtd_contentspec(s)) return 0;
    dp_dtd_s_opt(s);
    if (s->pos >= s->end || *s->pos != '>')
        return dp_dtd_fail(s, s->pos, "expected '>'");
    s->pos++;
    return 1;
}

/* AttType ::= StringType | TokenizedType | EnumeratedType. Leaves the
 * trailing S for the caller (AttType S DefaultDecl). */
static int dp_dtd_att_type(DpDtdSyn* s) {
    static const char* const kws[] = {
        "CDATA", "IDREFS", "IDREF", "ID", "ENTITIES", "ENTITY",
        "NMTOKENS", "NMTOKEN"
    };
    if (s->pos < s->end && *s->pos == '(') {
        /* Enumeration ::= '(' S? Nmtoken (S? '|' S? Nmtoken)* S? ')' */
        s->pos++;
        dp_dtd_s_opt(s);
        if (!dp_dtd_nmtoken(s, "NmToken expected in ATTLIST enumeration"))
            return 0;
        dp_dtd_s_opt(s);
        while (s->pos < s->end && *s->pos == '|') {
            s->pos++;
            dp_dtd_s_opt(s);
            if (!dp_dtd_nmtoken(s,
                    "NmToken expected in ATTLIST enumeration"))
                return 0;
            dp_dtd_s_opt(s);
        }
        if (s->pos >= s->end || *s->pos != ')')
            return dp_dtd_fail(s, s->pos,
                "')' expected in ATTLIST enumeration");
        s->pos++;
        return 1;
    }
    if (dp_dtd_has(s, "NOTATION", 8)) {
        s->pos += 8;
        if (!dp_dtd_s_req(s, "Space required after 'NOTATION'"))
            return 0;
        if (s->pos >= s->end || *s->pos != '(')
            return dp_dtd_fail(s, s->pos,
                "'(' expected after NOTATION");
        s->pos++;
        dp_dtd_s_opt(s);
        if (!dp_dtd_name(s, "Name expected in NOTATION type"))
            return 0;
        dp_dtd_s_opt(s);
        while (s->pos < s->end && *s->pos == '|') {
            s->pos++;
            dp_dtd_s_opt(s);
            if (!dp_dtd_name(s, "Name expected in NOTATION type"))
                return 0;
            dp_dtd_s_opt(s);
        }
        if (s->pos >= s->end || *s->pos != ')')
            return dp_dtd_fail(s, s->pos,
                "')' expected in NOTATION type");
        s->pos++;
        return 1;
    }
    for (size_t i = 0; i < sizeof(kws) / sizeof(kws[0]); i++) {
        size_t len = strlen(kws[i]);
        if (dp_dtd_has(s, kws[i], len)) {
            s->pos += len;
            return 1;
        }
    }
    return dp_dtd_fail(s, s->pos, "invalid attribute type");
}

/* DefaultDecl ::= '#REQUIRED' | '#IMPLIED' | (('#FIXED' S)? AttValue) */
static int dp_dtd_default_decl(DpDtdSyn* s) {
    if (s->pos >= s->end)
        return dp_dtd_fail(s, s->pos,
            "attribute default declaration expected");
    if (*s->pos == '#') {
        if (dp_dtd_has(s, "#REQUIRED", 9)) {
            s->pos += 9;
            return 1;
        }
        if (dp_dtd_has(s, "#IMPLIED", 8)) {
            s->pos += 8;
            return 1;
        }
        if (dp_dtd_has(s, "#FIXED", 6)) {
            s->pos += 6;
            if (!dp_dtd_s_req(s, "Space required after '#FIXED'"))
                return 0;
            return dp_dtd_att_value(s);
        }
        return dp_dtd_fail(s, s->pos,
            "invalid attribute default declaration");
    }
    return dp_dtd_att_value(s);
}

/* AttlistDecl ::= '<!ATTLIST' S Name AttDef* S? '>'
 * AttDef ::= S Name S AttType S DefaultDecl */
static int dp_dtd_attlist_decl(DpDtdSyn* s) {
    s->pos += 9; /* "<!ATTLIST" */
    if (!dp_dtd_s_req(s, "Space required after 'ATTLIST'")) return 0;
    if (!dp_dtd_name(s, "xmlParseAttlistDecl: element name expected"))
        return 0;
    for (;;) {
        char* q = s->pos;
        int had_ws = 0;
        while (q < s->end && IS_WS(*q)) {
            q++;
            had_ws = 1;
        }
        if (q >= s->end)
            return dp_dtd_fail(s, q,
                "'>' required to close ATTLIST declaration");
        if (*q == '>') {
            s->pos = q + 1;
            return 1;
        }
        if (!had_ws)
            return dp_dtd_fail(s, q,
                "Space required after the attribute name");
        s->pos = q;
        if (!dp_dtd_name(s, "ATTLIST: no name for Attribute")) return 0;
        if (!dp_dtd_s_req(s, "Space required after the attribute name"))
            return 0;
        if (!dp_dtd_att_type(s)) return 0;
        if (!dp_dtd_s_req(s, "Space required after the attribute type"))
            return 0;
        if (!dp_dtd_default_decl(s)) return 0;
        if (s->pos < s->end && !IS_WS(*s->pos) && *s->pos != '>')
            return dp_dtd_fail(s, s->pos,
                "Space required after the attribute default value");
    }
}

/* GEDecl ::= '<!ENTITY' S Name S EntityDef S? '>'
 * PEDecl ::= '<!ENTITY' S '%' S Name S PEDef S? '>'
 * NDataDecl ::= S 'NDATA' S Name (external general entities only). */
static int dp_dtd_entity_decl(DpDtdSyn* s) {
    s->pos += 8; /* "<!ENTITY" */
    if (!dp_dtd_s_req(s, "Space required after '<!ENTITY'")) return 0;
    int is_pe = 0;
    if (s->pos < s->end && *s->pos == '%') {
        is_pe = 1;
        s->pos++;
        if (!dp_dtd_s_req(s, "Space required after '%'")) return 0;
    }
    if (!dp_dtd_name(s, "xmlParseEntityDecl: entity name expected"))
        return 0;
    if (!dp_dtd_s_req(s, "Space required after the entity name"))
        return 0;
    if (s->pos >= s->end)
        return dp_dtd_fail(s, s->pos,
            "entity value or external ID expected");
    int is_external = 0;
    if (*s->pos == '"' || *s->pos == '\'') {
        if (!dp_dtd_entity_value(s)) return 0;
    } else if (dp_dtd_has(s, "SYSTEM", 6)) {
        is_external = 1;
        s->pos += 6;
        if (!dp_dtd_s_req(s, "Space required after 'SYSTEM'")) return 0;
        if (!dp_dtd_system_literal(s, NULL, NULL)) return 0;
    } else if (dp_dtd_has(s, "PUBLIC", 6)) {
        is_external = 1;
        s->pos += 6;
        if (!dp_dtd_s_req(s, "Space required after 'PUBLIC'")) return 0;
        if (!dp_dtd_pubid_literal(s, NULL, NULL)) return 0;
        if (!dp_dtd_s_req(s,
                "Space required after the Public Identifier"))
            return 0;
        if (!dp_dtd_system_literal(s, NULL, NULL)) return 0;
    } else {
        return dp_dtd_fail(s, s->pos,
            "entity value or external ID expected");
    }
    {
        char* q = s->pos;
        while (q < s->end && IS_WS(*q)) q++;
        if (q > s->pos && (size_t)(s->end - q) >= 5 &&
            memcmp(q, "NDATA", 5) == 0) {
            if (is_pe || !is_external)
                return dp_dtd_fail(s, q,
                    "NDATA not allowed on parameter or internal entity");
            s->pos = q + 5;
            if (!dp_dtd_s_req(s, "Space required after 'NDATA'"))
                return 0;
            if (!dp_dtd_name(s, "NDATA notation name expected")) return 0;
            dp_dtd_s_opt(s);
        } else {
            dp_dtd_s_opt(s);
        }
    }
    if (s->pos >= s->end || *s->pos != '>')
        return dp_dtd_fail(s, s->pos,
            "entity declaration not terminated");
    s->pos++;
    return 1;
}

/* NotationDecl ::= '<!NOTATION' S Name S (ExternalID | PublicID) S? '>'
 * PublicID ::= 'PUBLIC' S PubidLiteral (system literal optional). */
static int dp_dtd_notation_decl(DpDtdSyn* s) {
    s->pos += 10; /* "<!NOTATION" */
    if (!dp_dtd_s_req(s, "Space required after 'NOTATION'")) return 0;
    if (!dp_dtd_name(s, "xmlParseNotationDecl: notation name expected"))
        return 0;
    if (!dp_dtd_s_req(s, "Space required after the NOTATION name"))
        return 0;
    if (dp_dtd_has(s, "SYSTEM", 6)) {
        s->pos += 6;
        if (!dp_dtd_s_req(s, "Space required after 'SYSTEM'")) return 0;
        if (!dp_dtd_system_literal(s, NULL, NULL)) return 0;
    } else if (dp_dtd_has(s, "PUBLIC", 6)) {
        s->pos += 6;
        if (!dp_dtd_s_req(s, "Space required after 'PUBLIC'")) return 0;
        if (!dp_dtd_pubid_literal(s, NULL, NULL)) return 0;
        char* q = s->pos;
        while (q < s->end && IS_WS(*q)) q++;
        if (q > s->pos && q < s->end && (*q == '"' || *q == '\'')) {
            s->pos = q;
            if (!dp_dtd_system_literal(s, NULL, NULL)) return 0;
        } else {
            s->pos = q;
        }
    } else {
        return dp_dtd_fail(s, s->pos,
            "SYSTEM or PUBLIC keyword expected in NOTATION declaration");
    }
    dp_dtd_s_opt(s);
    if (s->pos >= s->end || *s->pos != '>')
        return dp_dtd_fail(s, s->pos,
            "'>' required to close NOTATION declaration");
    s->pos++;
    return 1;
}

/* intSubset ::= (markupdecl | DeclSep)* */
static int dp_dtd_int_subset(DpDtdSyn* s, char** subset_end_out) {
    for (;;) {
        dp_dtd_s_opt(s);
        if (s->pos >= s->end)
            return dp_dtd_fail(s, s->pos,
                "internal subset not terminated");
        char c = *s->pos;
        if (c == ']') {
            *subset_end_out = s->pos;
            s->pos++;
            return 1;
        }
        if (c == '%') {
            if (!dp_dtd_pe_ref(s)) return 0;
            continue;
        }
        if (c != '<')
            return dp_dtd_fail(s, s->pos,
                "invalid content in internal subset");
        if (dp_dtd_has(s, "<!--", 4)) {
            if (!dp_dtd_comment(s)) return 0;
            continue;
        }
        if (dp_dtd_has(s, "<?", 2)) {
            if (!dp_dtd_pi(s)) return 0;
            continue;
        }
        if (dp_dtd_has(s, "<!ELEMENT", 9)) {
            if (!dp_dtd_element_decl(s)) return 0;
            continue;
        }
        if (dp_dtd_has(s, "<!ATTLIST", 9)) {
            if (!dp_dtd_attlist_decl(s)) return 0;
            continue;
        }
        if (dp_dtd_has(s, "<!ENTITY", 8)) {
            if (!dp_dtd_entity_decl(s)) return 0;
            continue;
        }
        if (dp_dtd_has(s, "<!NOTATION", 10)) {
            if (!dp_dtd_notation_decl(s)) return 0;
            continue;
        }
        return dp_dtd_fail(s, s->pos, "invalid markup declaration");
    }
}

/* doctypedecl ::= '<!DOCTYPE' S Name (S ExternalID)? S?
 *                 ('[' intSubset ']' S?)? '>' */
static int dp_dtd_validate_doctype(char* start, char* end, DpDtdInfo* info,
                                   int xml11, char** err_pos_out,
                                   const char** err_msg_out) {
    DpDtdSyn s;
    s.pos = start;
    s.end = end;
    s.err_pos = start;
    s.err_msg = "malformed DOCTYPE";
    s.xml11 = xml11;
    memset(info, 0, sizeof(*info));
    /* The caller's text-run flusher NUL-terminated the '<' at
     * start[0] before dispatch (#1285), so match "!DOCTYPE" from
     * start[1] — the grammar proper begins after the keyword. */
    if ((size_t)(end - start) < 9 ||
        memcmp(start + 1, "!DOCTYPE", 8) != 0) {
        dp_dtd_fail(&s, start, "invalid markup declaration");
        goto bad;
    }
    s.pos = start + 9;
    if (!dp_dtd_s_req(&s, "Space required after 'DOCTYPE'")) goto bad;
    if (s.pos >= s.end || !IS_NAME_START(*s.pos)) {
        dp_dtd_fail(&s, s.pos, "xmlParseDocTypeDecl : no DOCTYPE name !");
        goto bad;
    }
    info->name = s.pos;
    s.pos++;
    while (s.pos < s.end && IS_NAME_CHAR(*s.pos)) s.pos++;
    info->name_len = (size_t)(s.pos - info->name);
    {
        char* q = s.pos;
        while (q < s.end && IS_WS(*q)) q++;
        if (q > s.pos) {
            s.pos = q;
            if (dp_dtd_has(&s, "SYSTEM", 6)) {
                s.pos += 6;
                if (!dp_dtd_s_req(&s, "Space required after 'SYSTEM'"))
                    goto bad;
                if (!dp_dtd_system_literal(&s, &info->system_id,
                                           &info->system_id_len))
                    goto bad;
            } else if (dp_dtd_has(&s, "PUBLIC", 6)) {
                s.pos += 6;
                if (!dp_dtd_s_req(&s, "Space required after 'PUBLIC'"))
                    goto bad;
                if (!dp_dtd_pubid_literal(&s, &info->public_id,
                                          &info->public_id_len))
                    goto bad;
                if (!dp_dtd_s_req(&s,
                        "Space required after the Public Identifier"))
                    goto bad;
                if (!dp_dtd_system_literal(&s, &info->system_id,
                                           &info->system_id_len))
                    goto bad;
            }
        }
    }
    dp_dtd_s_opt(&s);
    if (s.pos < s.end && *s.pos == '[') {
        s.pos++;
        info->subset_start = s.pos;
        if (!dp_dtd_int_subset(&s, &info->subset_end)) goto bad;
        dp_dtd_s_opt(&s);
    }
    if (s.pos >= s.end || *s.pos != '>') {
        dp_dtd_fail(&s, s.pos, "DOCTYPE improperly terminated");
        goto bad;
    }
    s.pos++;
    info->after = s.pos;
    *err_pos_out = NULL;
    *err_msg_out = NULL;
    return 1;
bad:
    *err_pos_out = s.err_pos;
    *err_msg_out = s.err_msg;
    return 0;
}

/* Create the DOCTYPE node, attach the external identifiers and parse
 * the internal subset into the DTD model. Shared by the strict lane
 * (validator spans) and the recover lane (best-effort scan spans). */
static void dp_doctype_commit(char* dt_name_start, size_t dt_name_len,
                              char* public_id, size_t public_id_len,
                              char* system_id, size_t system_id_len,
                              char* subset_start, char* subset_end,
                              LeptrisMemoryPool* pool,
                              struct leptris_document* doc,
                              LeptrisDTD** dtd_io) {
    LeptrisDTD* dtd = *dtd_io;
    LeptrisDoctypeNode* dt = NULL;
    if (dt_name_len > 0) {
        dt = leptris_doctype_create(dt_name_start, dt_name_len, pool);
        if (dt) {
            doc->doctype = dt;
        }
    }
    /* NUL-terminate and set on the DOCTYPE node. The values point into
     * the mutable buffer copy. */
    if (dt) {
        if (public_id && public_id_len > 0) {
            public_id[public_id_len] = '\0';
            leptris_doctype_set_public_id(dt, public_id, pool);
        }
        if (system_id && system_id_len > 0) {
            system_id[system_id_len] = '\0';
            leptris_doctype_set_system_id(dt, system_id, pool);
        }
    }
    /* Parse internal subset if non-empty — builds the entity table for
     * custom entity expansion, and stores the raw text on the DOCTYPE
     * node so the public API (leptris_doctype_get_internal_subset)
     * returns it (#253). */
    if (subset_start && subset_end > subset_start) {
        *subset_end = '\0';
        if (dt) {
            leptris_doctype_set_internal_subset(dt, subset_start, pool);
        }
        LeptrisDTD* parsed = leptris_dtd_parse_internal_subset(
            subset_start, (size_t)(subset_end - subset_start), pool);
        if (parsed) {
            if (dtd) {
                /* a second <!DOCTYPE: the first model wins (the
                 * duplicate-attribute keep-first rule); the
                 * replacement's heap default_decls array would leak
                 * otherwise (nightly-fuzz leak-168da36a) */
                leptris_dtd_free(parsed);
            } else {
                dtd = parsed;
            }
        }
    }
    *dtd_io = dtd;
}

/* Handle `<!DOCTYPE ...>` markup. Extracted as a cold path
 * (TODO 166 Phase A): runs 0–1 times per document, but the body is
 * ~140 lines including PUBLIC/SYSTEM re-scan, internal-subset
 * extraction, and DTD parsing. Keeping it inline bloats the hot
 * parse loop's i-cache footprint for no benefit.
 *
 * Returns:
 *   0  — handled, caller should `continue` the parse loop.
 *  -1  — parse error, caller should fail. */
/* Takes the parser STATE PIECES, never &p: one &DParser escape
 * anywhere in direct_parse_internal keeps the whole 4 KB state
 * struct memory-resident (no SROA/register promotion) for the entire
 * loop — every p.pos/p.depth/p.end access reloaded from the stack
 * each iteration. pos_io/dtd_io point at the CALLER's local scalars,
 * which sync into p around the call. */
static LEPTRIS_NOINLINE int dp_parse_doctype(char** pos_io, char* end,
                                             LeptrisMemoryPool* pool,
                                             struct leptris_document* doc,
                                             LeptrisDTD** dtd_io,
                                             int strict,
                                             int xml11,
                                             char** fail_pos,
                                             const char** fail_msg) {
    char* pos = *pos_io;
    LeptrisDTD* dtd = *dtd_io;
    if (strict) {
        DpDtdInfo info;
        char* epos = NULL;
        const char* emsg = NULL;
        if (!dp_dtd_validate_doctype(pos, end, &info, xml11, &epos, &emsg)) {
            if (fail_pos) *fail_pos = epos;
            if (fail_msg) *fail_msg = emsg;
            return -1;
        }
        dp_doctype_commit(info.name, info.name_len,
                          info.public_id, info.public_id_len,
                          info.system_id, info.system_id_len,
                          info.subset_start, info.subset_end,
                          pool, doc, &dtd);
        *pos_io = info.after;
        *dtd_io = dtd;
        return 0;
    }
    pos += 2; /* skip "<!" */
    /* Match "DOCTYPE" keyword (case-sensitive per XML spec). */
    if (end - pos < 7 ||
        memcmp(pos, "DOCTYPE", 7) != 0) {
        while (pos < end && *pos != '>') pos++;
        if (pos < end) pos++;
        *pos_io = pos;
        return 0;
    }
    pos += 7;
    while (pos < end && IS_WS(*pos)) pos++;
    /* Scan DOCTYPE name. */
    char* dt_name_start = pos;
    dp_scan_name_p(&pos);
    size_t dt_name_len = pos - dt_name_start;

    /* Skip to '[' (internal subset) or '>' (no subset). */
    char* subset_start = NULL;
    char* subset_end = NULL;
    /* Quote-aware scan: SystemLiteral/PublicID may contain '>' or '['
     * (XML 1.0 §2.3 [11] allows any char except the matching quote;
     * #2537). */
    while (pos < end && *pos != '>' && *pos != '[') {
        if (*pos == '"' || *pos == '\'') {
            char q = *pos++;
            while (pos < end && *pos != q) pos++;
            if (pos < end) pos++;
        } else {
            pos++;
        }
    }
    if (pos < end && *pos == '[') {
        subset_start = ++pos;
        /* Find the subset's closing ']'. ']' is legal inside quoted
         * strings (entity values like "(?-i)[A-Z]+") and inside
         * comments, so the scan tracks both — a bare first-']' scan
         * truncates the subset mid-declaration and the tail parses
         * as document content (malformed). Nested brackets outside
         * quotes/comments are not legal in internal subsets, so no
         * depth tracking. */
        int in_comment = 0;
        char quote = 0;
        while (pos < end) {
            if (in_comment) {
                if (end - pos >= 3 && pos[0] == '-' &&
                    pos[1] == '-' && pos[2] == '>') {
                    in_comment = 0;
                    pos += 3;
                } else {
                    pos++;
                }
            } else if (quote) {
                if (*pos == quote) quote = 0;
                pos++;
            } else if (*pos == '"' || *pos == '\'') {
                quote = *pos++;
            } else if (end - pos >= 4 && memcmp(pos, "<!--", 4) == 0) {
                in_comment = 1;
                pos += 4;
            } else if (*pos == ']') {
                break;
            } else {
                pos++;
            }
        }
        subset_end = pos;
        if (pos < end) pos++; /* skip ']' */
        /* Skip to '>'. */
        while (pos < end && *pos != '>') pos++;
        if (pos < end) pos++; /* skip '>' */
    } else {
        /* No internal subset, skip to '>'. */
        while (pos < end && *pos != '>') pos++;
        if (pos < end) pos++; /* skip '>' */
    }

    /* Parse PUBLIC/SYSTEM identifiers (issue #253).
     * DOCTYPE grammar (XML 1.0 §2.8):
     *   <!DOCTYPE name (SYSTEM quoted | PUBLIC quoted quoted)? subset?>
     * The keywords and quoted strings sit between the name
     * and the '[' or '>'. We need to re-scan that region
     * because the initial skip above skipped past them
     * without extracting values. */
    /* Re-scan from after the name to find PUBLIC/SYSTEM. */
    char* scan = dt_name_start + dt_name_len;
    /* Skip whitespace after name. */
    while (scan < end && IS_WS(*scan)) scan++;
    char* public_id = NULL;
    size_t public_id_len = 0;
    char* system_id = NULL;
    size_t system_id_len = 0;
    if (scan + 6 <= end && memcmp(scan, "SYSTEM", 6) == 0) {
        scan += 6;
        while (scan < end && IS_WS(*scan)) scan++;
        if (scan < end && (*scan == '"' || *scan == '\'')) {
            char q = *scan++;
            system_id = scan;
            while (scan < end && *scan != q) scan++;
            system_id_len = scan - system_id;
            if (scan < end) scan++; /* skip closing quote */
        }
    } else if (scan + 6 <= end && memcmp(scan, "PUBLIC", 6) == 0) {
        scan += 6;
        while (scan < end && IS_WS(*scan)) scan++;
        /* Public ID (quoted) */
        if (scan < end && (*scan == '"' || *scan == '\'')) {
            char q = *scan++;
            public_id = scan;
            while (scan < end && *scan != q) scan++;
            public_id_len = scan - public_id;
            if (scan < end) scan++; /* skip closing quote */
        }
        /* System ID (quoted, after whitespace) */
        while (scan < end && IS_WS(*scan)) scan++;
        if (scan < end && (*scan == '"' || *scan == '\'')) {
            char q = *scan++;
            system_id = scan;
            while (scan < end && *scan != q) scan++;
            system_id_len = scan - system_id;
            if (scan < end) scan++; /* skip closing quote */
        }
    }
    dp_doctype_commit(dt_name_start, dt_name_len,
                      public_id, public_id_len,
                      system_id, system_id_len,
                      subset_start, subset_end,
                      pool, doc, &dtd);
    *pos_io = pos;
    *dtd_io = dtd;
    return 0;
}

/* True when a split local part carries a further ':' (#2284). */
static LEPTRIS_ALWAYS_INLINE int dp_local_has_colon(const char* local,
                                                    size_t local_len) {
    return memchr(local, ':', local_len) != NULL;
}

/* Fused prefix split + 16-bit FNV-1a of the local name (TODO 159
 * hash), one bounded walk instead of strchr + a second walk to NUL.
 * The hash covers exactly the local part under the ONE split rule
 * (#2284, dp_qname_split): the whole name when it does not split,
 * else everything past the first ':' — a second ':' is local data
 * and folds in.
 *
 * Deliberately noinline: inlining this into the element branch of
 * direct_parse_internal grew the hot attr loop's neighborhood and
 * regressed K=100 by ~1.5% (code layout, not work). Called once
 * per element; the call cost is ~1ns against 51us at K=5. */
static LEPTRIS_ALWAYS_INLINE int dp_split_hash_name(DParser* p,
                               LeptrisElement elem, char* name_start,
                               size_t name_len) {
    LeptrisMemoryPool* pool = p->pool;
    size_t prefix_len = 0;
    /* The name sits in the scratch, whose 64-byte zeroed runway makes
     * the 16-byte lane probe readable from any name start. */
    char* colon = dp_qname_split(name_start, name_len, &prefix_len, 1)
        ? name_start + prefix_len : NULL;
    uint16_t h = 0x811C;
    for (const char* c = colon ? colon + 1 : name_start;
         c < name_start + name_len; c++) {
        h ^= (unsigned char)*c;
        h *= 0x0193;
    }
    /* Eager on this lane (the IL build has the name in hand); 0 is
     * the lazy-hash sentinel (#2255), never stored. */
    elem->name_hash = h ? h : 1;
    /* leptris-ruby#778: the IL lane names point into the SCRATCH copy,
     * not the arena, so on a platform where the two sit >2GB apart the
     * name offset spills to the overflow table on EVERY element. The
     * doc-less elem_set_name tags such an entry with the TLS current
     * document — which this lane never sets (direct_parse is
     * overflow-table-free), leaving orphan entries no document
     * cleanup can reach. Stamp with the explicit document instead, the
     * documented form for every site holding one. */
    if (colon) {
        *colon = '\0';
        leptris_elem_set_prefix_doc(elem, name_start, pool, p->doc);
        elem_set_name_doc(elem, colon + 1, p->doc);
        size_t local_len = name_len - prefix_len - 1;
        elem->name_len = (local_len > 254) ? 0xFF : (uint8_t)local_len;
        if (DP_UNLIKELY(dp_local_has_colon(colon + 1, local_len)))
            dp_note_multicolon(p, name_start, colon + 1);
    } else {
        elem_set_name_doc(elem, name_start, p->doc);
        elem->name_len = (name_len > 254) ? 0xFF : (uint8_t)name_len;

    }
    return 0;
}

/* Parse attributes for an element. Writes attr structs into the
 * pre-allocated attr_block (zero-copy name/value, no interning).
 * Names are NUL-terminated in-place AFTER '=' is consumed; values
 * are NUL-terminated in-place at the closing quote. */
static int dp_raw_attr(DParser* p, LeptrisElement elem,
                       const char* qname, size_t qname_len,
                       const char* value, size_t value_len);
static struct leptris_ns_cache* dp_ensure_cache(DParser* p,
                                                LeptrisElement elem);

/* #2533: fast attr-loop resource budget — min(remaining attribute
 * slots, remaining raw-journal slots, remaining duplicate-table slots
 * when dup detection is on). The cursors satisfy cursor <= end by
 * construction (refills leave n >= 1 slots and the fast path only
 * advances one slot per processed attribute). */
static LEPTRIS_ALWAYS_INLINE size_t dp_fast_budget(
    const struct leptris_attribute* cur, const struct leptris_attribute* end,
    const struct leptris_raw_attr* rcur, const struct leptris_raw_attr* rend,
    const uint32_t* slots, size_t used, size_t limit, int dup_on) {
    size_t b = (size_t)(end - cur);
    size_t r = (size_t)(rend - rcur);
    if (r < b) b = r;
    if (dup_on) {
        if (!slots || used >= limit) return 0;
        size_t d = limit - used;
        if (d < b) b = d;
    }
    return b;
}

/* Deliberately noinline (the dp_parse_doctype pattern): under LTO
 * gcc-13 folded this into direct_parse_internal's mega-frame, and the
 * arm64 register allocator spilled the attr loop's state into a ~7KB
 * stack frame (the #2032 on-runner profile: ~13% of the attr face's
 * samples in prologue spill traffic). Own frame = own allocation —
 * the hot fields stay in registers; the call cost is one frame per
 * TAG, not per attribute. */
static int dp_ref_invalid_msg(const char* s, size_t len, const char** msg,
                              int xml11);

static LEPTRIS_NOINLINE LEPTRIS_HOT int dp_parse_attrs(DParser* p,
                                           LeptrisElement elem) {
    /* Reset the per-element caches so dp_add_attr_inline and the
     * xmlns wiring below can both run in O(1) per attr. */
    p->current_elem_last_attr = NULL;
    p->current_elem_last_ns = NULL;
    p->raw_last = NULL;
    p->cur_attr_count = 0;
    /* Round 9: reset the open-addressed dup table in place — 0 marks
     * an empty slot. 16 slots = one 64-byte memset on the common
     * path; a table grown by a wide element costs a proportional
     * memset, still linear (vs the O(N) scans it replaces).
     *
     * #2255: the memset is gone — the reset is a generation bump.
     * Slots carry their birth generation (attr_dup_gens); probes
     * treat any other generation as empty, byte-identical in effect
     * to the memset but without touching memory. gen must never be
     * 0 (0 = never-used slot in a fresh block): the bump wraps to 1
     * through a one-time table re-zero at 256 elements. */
    if (++p->attr_dup_gen == 0) {
        p->attr_dup_gen = 1;
        if (p->attr_dup_slots)
            memset(p->attr_dup_gens, 0, p->attr_dup_mask + 1);
    }
    p->attr_dup_used = 0;
    p->cur_elem_cache = NULL;
    /* #2545: per-start-tag strict duplicate record (see dup_fail_name). */
    p->dup_fail_name = NULL;
    p->dup_fail_len = 0;
    /* #2255 attr-shape fast path: the attrparse profile put 92.7% of
     * the parse in this function on the twins shape (100 elements x
     * 50 attrs), so the dominant pattern gets a specialized loop.
     *
     * The claimed shape: NAMECHARS+ '=' quote simple-value quote
     * followed by a space or the element end — no ':' in the name
     * (no ns prefix machinery), no '&' in the value (no entity
     * routing), no literal tab/LF/CR (no §3.3.3 collapse), no
     * whitespace around '=' (machine-generated style, exactly the
     * twins/bench_matrix generators and the DOM-attr corpus at
     * large). Everything else — the scans, the dup table, the add
     * wiring — behaves identically to the general loop below; the
     * dup hash fold is the general loop's FNV and the add writes the
     * bytes dp_add_attr_inline writes (see "Wave 2" below).
     *
     * Fall-back contract (pinned by the AttrShapeFallback specs):
     * any deviation aborts mid-scan to the general loop FROM THE
     * ATTR START (p->pos never moved during the scan). The general
     * loop re-scans the same attribute, so every NUL the fast path
     * already wrote into the scratch (name end, closing quote) is
     * RESTORED to its exact original byte first — a stale NUL at
     * name_end would reclassify the delimiter and turn a valid
     * attribute into a parse error.
     *
     * Wave 2: the loop OWNS its add. Every per-element invariant the
     * shared dp_add_attr_inline reloaded per attribute from the
     * stack-resident DParser — attr_cursor/attr_end, the element's
     * first_attribute_off + current_elem_last_attr, skip_flags, the dup
     * table's slots/gens/gen/used/limit, cur_elem_cache, raw_cursor/
     * raw_end/raw_last — is a register here (~14 loads per attribute on
     * the attr-heavy profile, a throughput-bound row at ~5.5 IPC).
     * The rare paths stay shared and out of line (dup-table grow, dup
     * confirm, dup diagnostic, cache ensure, journal refill); the
     * stores are the same bytes the shared add writes. Every exit
     * syncs the registers back so the general loop below observes
     * exactly the state the shared add would have left, and p->pos is
     * the START of the attribute that ended the run (the byte after
     * the last value NUL, or the '>' / '/' that closes the tag). */
    struct leptris_attribute* f_cursor = p->attr_cursor;
    struct leptris_attribute* f_end = p->attr_end;
    struct leptris_attribute* f_tail = NULL;
    const int f_dup_on =
        (p->skip_flags & LEPTRIS_PARSE_SKIP_DUP_DETECTION) == 0;
    uint32_t* f_slots = p->attr_dup_slots;
    uint8_t* f_gens = p->attr_dup_gens;
    uint8_t f_gen = p->attr_dup_gen;
    size_t f_used = 0;
    size_t f_mask = p->attr_dup_mask;
    size_t f_limit = p->attr_dup_limit;
    /* #2536: a fresh parse element carries no ns_cache; the journal
     * head rides ns_cache_off tagged. Pick up an existing full cache
     * only if one was set before the attrs (none in the parse lanes). */
    struct leptris_ns_cache* f_cache = elem_get_ns_cache_doc(elem, p->doc);
    struct leptris_raw_attr* f_raw_cursor = p->raw_cursor;
    struct leptris_raw_attr* f_raw_end = p->raw_end;
    struct leptris_raw_attr* f_raw_last = NULL;
    unsigned f_count = 0;
    char* pos = p->pos;
    /* #2533: resource budget — see the slow-path block below. */
    size_t f_budget = dp_fast_budget(f_cursor, f_end, f_raw_cursor, f_raw_end,
                                     f_slots, f_used, f_limit, f_dup_on);
    for (;;) {
        /* Head: skip the separator/leading whitespace inline (the
         * caller enters with p->pos on the space after '<e', and the
         * previous iteration leaves it on the byte after the value
         * NUL — the separator). The steady-state iteration then pays
         * one load + one test on the name byte itself. */
        char* a0 = pos;
        unsigned k0 = leptris_chartype_table[(unsigned char)a0[0]];
        int f_had_ws = (k0 & CT_WS) != 0;
        if (DP_LIKELY(k0 & CT_WS)) {
            /* One-space unroll: the steady-state separator is a single
             * space; a branchy first step lets the next-byte load issue
             * speculatively (an if-converted address select would chain
             * load->csel->load). */
            a0++;
            k0 = leptris_chartype_table[(unsigned char)a0[0]];
            if (DP_UNLIKELY(k0 & CT_WS)) {
                do {
                    a0++;
                    k0 = leptris_chartype_table[(unsigned char)a0[0]];
                } while (k0 & CT_WS);
            }
        }
        /* XML 1.0 §3.1 [40]: an attribute must be preceded by S —
         * "a='1'b='2'" is not well-formed (#2537). The general loop
         * below owns the strict rejection (and the lenient RECOVER
         * parse), so the fast loop defers when the separator was
         * not whitespace. */
        if (DP_UNLIKELY(!(k0 & CT_NAME_START))) {
            break; /* element end / ws / malformed: general dispatch */
        }
        if (DP_UNLIKELY(!f_had_ws)) break;
        /* Name scan + dup-hash fold + ':' probe in ONE pass (wave 2).
         * The attr-heavy profile put the extent walk and the post-scan
         * FNV fold at 14.5% + 13.5% of the row: two loads of every name
         * byte and two loop controls, for names of 2-6 bytes. The fold
         * is byte-for-byte the general loop's (seed ^ b0, *M, ^ b1, *M
         * ...) so the dup table stays consistent when the fast path and
         * the general loop share an element. #2533: the scan walks a
         * bare pointer and derives name_len from the extent afterwards
         * (the old loop-carried name_len counter + indexed load added a
         * mov chain to every byte).
         * #2533: the scan tests DP_CT_FAST_NAME_CHAR (CT_SAFE) — the
         * shared name-char class WITHOUT ':' — so a colon anywhere ends
         * the scan with a non-'=' class and the EQ test below aborts to
         * the general loop's prefixed-attr machinery (before any NUL is
         * written, so the abort is a plain break with p->pos unmoved).
         * The head check requires CT_NAME_START (#2537), so a leading
         * digit, '-' or '.' aborts to the general loop. SKIP_DUP_DETECTION
         * (the ablation lane) skips the
         * multiply chain. The sentinel NUL fails the predicate, so an
         * input that ends mid-name lands here with a non-'=' class and
         * aborts below. */
        uint32_t dh = 2166136261u;
        char* s = a0;
        unsigned k;
        if (DP_LIKELY(f_dup_on)) {
            for (;;) {
                dh ^= (unsigned char)*s;
                dh *= 16777619u;
                s++;
                k = leptris_chartype_table[(unsigned char)*s];
                if (DP_UNLIKELY(!(k & DP_CT_FAST_NAME_CHAR))) break;
            }
        } else {
            for (;;) {
                s++;
                k = leptris_chartype_table[(unsigned char)*s];
                if (DP_UNLIKELY(!(k & DP_CT_FAST_NAME_CHAR))) break;
            }
        }
        size_t name_len = (size_t)(s - a0);
        /* '=' must IMMEDIATELY follow the name. Whitespace around
         * '=', '>' , '/' and every malformed delimiter abort to the
         * general loop, which owns those shapes. */
        if (DP_UNLIKELY(!(k & CT_ATTR_EQ))) break;
        char* name_end = s;
        s++; /* consume '=' */
        *name_end = '\0'; /* name NUL, same site as the general loop */
        unsigned qk = leptris_chartype_table[(unsigned char)s[0]];
        if (DP_UNLIKELY(!(qk & CT_ATTR_QUOTE))) {
            *name_end = '='; /* restore the name NUL */
            break;
        }
        char quote = s[0];
        const unsigned char* vtab = dp_val_stop[(unsigned char)quote & 1];
        char* v0 = s + 1;
        char* v = v0;
        /* Value scan — the same stop tables as the general probe,
         * sentinel-bounded (probe_slack is always 1 on this path),
         * but with a single exit test: ONLY the closing quote may
         * stop the run. '&' (class 2), literal ws (class 3) and the
         * sentinel/embedded NUL (class 4) all abort, so a claimed
         * value is provably free of every flag the add path needs. */
        while (!vtab[(unsigned char)*v]) v++;
        if (DP_UNLIKELY(vtab[(unsigned char)*v] != 1)) {
            *name_end = '='; /* restore the name NUL */
            break;
        }
        char* val_end = v;
        *v = '\0'; /* closing quote -> value NUL, same site as general */
        v++;       /* general's p->pos++ past the NUL */
        /* xmlns prefilter — the identical short-circuit compare the
         * general loop pays; a declaration aborts to the general
         * loop's dedicated wiring. name_len and dh came out of the
         * fused name scan above. */
        if (DP_UNLIKELY(name_len >= 5 && a0[0] == 'x' &&
                        a0[1] == 'm' && a0[2] == 'l' &&
                        a0[3] == 'n' && a0[4] == 's')) {
            *name_end = '=';
            *val_end = quote;
            break;
        }
        /* #2533: resource budget — the hot path carries ONE countdown
         * instead of three per-attribute bounds checks (attribute slot,
         * raw-journal slot, duplicate-table slot), and f_end / f_raw_end
         * / f_limit stay on the slow path. f_budget is the minimum of
         * the three remaining capacities and is decremented once per
         * processed attribute; duplicates consume only the attribute
         * slot, so the countdown is conservative (never larger than any
         * true remaining capacity) and every fast-path write below is
         * provably in bounds. When it reaches zero this slow path
         * refills/grows what ran out, recomputes, and continues; an
         * allocation failure hands the rest of the element to the
         * general loop with the two NULs restored. */
        if (DP_UNLIKELY(f_budget == 0)) {
            p->attr_cursor = f_cursor;
            p->attr_end = f_end;
            p->raw_cursor = f_raw_cursor;
            p->raw_end = f_raw_end;
            p->attr_dup_used = f_used;
            if (f_cursor >= f_end) {
                struct leptris_attribute* blk = dp_attr_refill(p);
                if (!blk) {
                    *name_end = '=';
                    *val_end = quote;
                    return -1;
                }
                f_cursor = blk;
                f_end = p->attr_end;
            }
            if (f_raw_cursor >= f_raw_end) {
                if (!dp_raw_refill(p)) {
                    *name_end = '=';
                    *val_end = quote;
                    return -1;
                }
                f_raw_cursor = p->raw_cursor;
                f_raw_end = p->raw_end;
            }
            if (f_dup_on && (!f_slots || f_used >= f_limit)) {
                if (dp_dup_ensure_capacity(p) < 0) {
                    *name_end = '=';
                    *val_end = quote;
                    break;
                }
                f_slots = p->attr_dup_slots;
                f_gens = p->attr_dup_gens;
                f_mask = p->attr_dup_mask;
                f_limit = p->attr_dup_limit;
                f_used = p->attr_dup_used;
            }
            f_budget = dp_fast_budget(f_cursor, f_end,
                                      f_raw_cursor, f_raw_end,
                                      f_slots, f_used, f_limit, f_dup_on);
            if (DP_UNLIKELY(f_budget == 0)) {
                *name_end = '=';
                *val_end = quote;
                break;
            }
        }
        f_budget--;
        struct leptris_attribute* attr = f_cursor;
        f_cursor = attr + 1;
        attr->name_view = leptris_sv_from_ptr(a0, name_len);
        leptris_attr_value_set_heap(attr,
            leptris_sv_from_ptr(v0, (size_t)(val_end - v0)));
        attr->name_hash = 0;   /* lazy hash sentinel; entities = 0 */
        attr->ns_cache_off = 0;
        attr->next_cp = 0;
        if (f_dup_on) {
            int seen = 0;
            /* Same probe as the shared add: generation-stamped open
             * addressing, 0 hash remapped to 1. The budget guarantees
             * f_slots is non-NULL and f_used < f_limit here. */
            uint32_t dh1 = dh ? dh : 1;
            size_t i = dh1 & f_mask;
            while (f_gens[i] == f_gen) {
                if (f_slots[i] == dh1) { seen = 1; break; }
                i = (i + 1) & f_mask;
            }
            if (!seen) {
                f_slots[i] = dh1;
                f_gens[i] = f_gen;
                f_used++;
            }
            /* Hash hit: the real chain decides (collision vs genuine
             * duplicate). #2545: strict records the WFC Unique Att Spec
             * violation and fails when the start tag closes (libxml2's
             * position); RECOVER keeps first-wins, drops the duplicate,
             * and reports the diagnostic. */
            if (DP_UNLIKELY(seen) && dp_attr_dup_confirm(elem, attr)) {
                if (DP_UNLIKELY(!p->recover))
                    dp_attr_dup_record_strict(p, attr->name_view.data,
                                              attr->name_view.length);
                else
                    dp_attr_dup_diag(p, attr);
                pos = v;
                continue;
            }
        }
        if (f_tail) {
            dp_wire_attr_next(f_tail, attr);
        } else {
            elem->first_attribute_off =
                leptris_compact_int32_encode_doc_inline(
                    elem, attr, &elem->first_attribute_off, p->doc);
        }
        f_tail = attr;
        f_count++;
        /* Raw-view journal (#635) — eager by contract (#1431). #2536:
         * plain elements allocate no ns_cache: the first entry becomes
         * the bit0-tagged journal head in ns_cache_off, a full cache
         * receives it in raw_attrs. #2533: the budget guarantees a raw
         * slot is available here (the countdown is conservative when a
         * duplicate skips the write), so the slot fetch is a bare
         * cursor bump. */
        {
            struct leptris_raw_attr* ra = f_raw_cursor++;
            ra->qname = a0;
            ra->value = v0;
            ra->next = NULL;
            if (f_raw_last) {
                f_raw_last->next = ra;
            } else if (f_cache) {
                f_cache->raw_attrs = ra;
            } else {
                elem_set_raw_journal_doc(elem, ra, p->doc);
            }
            f_raw_last = ra;
        }
        /* pos lands on the byte after the value NUL — the separator
         * space or the element end; the head classifies it next
         * iteration. A '>' / '/' stop byte fails the head test once
         * per element and lets the general loop stamp attr_count and
         * return. */
        pos = v;
    }
    /* Sync the register-resident per-element state for the general
     * loop (p->pos is the start of the attribute that ended the run:
     * pos was only ever advanced past COMMITTED attributes). */
    p->pos = pos;
    p->attr_cursor = f_cursor;
    p->attr_end = f_end;
    p->attr_count += f_count;
    p->current_elem_last_attr = f_tail;
    p->cur_attr_count = f_count;
    p->cur_elem_cache = f_cache;
    p->attr_dup_used = f_used;
    p->raw_cursor = f_raw_cursor;
    p->raw_end = f_raw_end;
    p->raw_last = f_raw_last;
    /* Sentinel-terminated (parse endgame, third application): buf[len]
     * is NUL and NUL fails every classification below — not '>', not
     * '/', not '=' , not a quote, not IS_NAME_START. Each former
     * bounds check returned -1 on overrun; the NUL now reaches the
     * same return -1 through the character checks, so the compares
     * were pure overhead (3-4 per attribute). */
    /* #2548: at least one attribute (including a dropped valueless or
     * duplicate one) precedes this loop point; a following attribute
     * name without a whitespace separator is the recover-mode
     * attribute-construct abort. */
    int had_attr = (p->cur_attr_count > 0);
    for (;;) {
        /* #1436 fused head: dp_class_after_ws skips the whitespace
         * AND classifies the stop byte from the same table load —
         * the '>' / '/' compares and the IS_NAME_START re-probe (a
         * second load of an already-classified byte) leave the
         * per-attribute path. The next-attribute case dispatches on
         * the first test; close-tag bytes pay one predicted miss. */
        char* ws_before = p->pos;
        unsigned ch = dp_class_after_ws(p);
        int had_ws = (p->pos != ws_before);
        if (!(ch & CT_NAME_START)) {
            if (ch & CT_ATTR_GT) {
                /* #2545: a strict duplicate attribute fails at the
                 * tag's closing '>' (libxml2's position). */
                if (DP_UNLIKELY(p->dup_fail_name)) {
                    dp_attr_dup_fail(p, p->dup_fail_name, p->dup_fail_len);
                    return -1;
                }
                p->pos++;
                elem_attr_count_set(elem, p->cur_attr_count);
                /* Issue #542: prefixed attrs got their owner-stamped
                 * side-cache inline in dp_add_attr_inline. */
                return 0;
            }
            if (ch & CT_ATTR_SLASH) {
                if (DP_UNLIKELY(p->pos[1] != '>')) {
                    /* '/' not followed by '>' */
                    if (!p->recover) return -1;
                    /* #2548: malformed '/' after attributes: same
                     * attribute-construct abort as a missing separator
                     * (p->pos stays on the '/', resumed as content). */
                    elem_attr_count_set(elem, p->cur_attr_count);
                    return 2;
                }
                /* #2545: strict duplicate fails at the '/' of '/>'. */
                if (DP_UNLIKELY(p->dup_fail_name)) {
                    dp_attr_dup_fail(p, p->dup_fail_name, p->dup_fail_len);
                    return -1;
                }
                p->pos += 2;
                elem_attr_count_set(elem, p->cur_attr_count);
                return 1;
            }
            return -1;
        }
        /* XML 1.0 §3.1 [40]: S is required before every Attribute
         * (#2537 — libxml2 "attributes construct error"). */
        if (!had_ws) {
            if (!p->recover) {
                snprintf(p->strict_fail_msg,
                         sizeof(p->strict_fail_msg),
                         "attributes construct error");
                return -1;
            }
            if (had_attr) {
                /* #2548: libxml2 RECOVER stops the start tag here,
                 * committing the attributes parsed so far and
                 * resuming at this name as content. */
                elem_attr_count_set(elem, p->cur_attr_count);
                return 2;
            }
        }

        /* Attribute name — scan as (pointer, length), no NUL-term.
         * Lane-18 round 9: ONE fused pass yields the name end, the
         * dup-table hash (FNV-1a), and the ':' position. The old
         * path made three passes over the name bytes (scan, colon
         * probe, hash) — for short names the pass overhead, not the
         * bytes, was the cost. */
        char* name_start = p->pos;
        /* The name hash feeds only the duplicate probe (the dup
         * confirm is bytewise) — SKIP_DUP_DETECTION callers skip the
         * whole serial-multiply chain. */
        const int need_dup_hash =
            (p->skip_flags & LEPTRIS_PARSE_SKIP_DUP_DETECTION) == 0;
        uint32_t dh = 0;
        if (need_dup_hash) {
            dh = 2166136261u ^ (unsigned char)name_start[0];
            dh *= 16777619u;
        }
        /* The split point is the FIRST ':' of the name (leptris#2302 —
         * the tag names' rule, common/qname.h); a later one is local
         * data. Both verdicts ride the ':' branch the scan already
         * takes, so the colon-free majority pays nothing. */
        const char* attr_colon =
            (name_start[0] == ':') ? name_start : NULL;
        int attr_multi = 0;
        p->pos++;
        /* Class of the byte that ended the name — captured from the
         * scan's own table loads (single-pass scan: the byte after
         * the name IS the delimiter, whitespace or '=').
         *
         * #2132: the FNV-1a hash left the scan loop. The in-loop
         * form made the hash a 3-cycle dependent-multiply chain on
         * the scan's critical path (worse on aarch64, where the
         * attrparse row trails); the post-scan loop below runs the
         * identical byte range — name_start[0] via the seed,
         * name_start[1..name_len-1] via the fold — and the OOO
         * window overlaps it with the '=' dispatch instead of
         * serializing on it. The dup-hash VERDICT is unchanged: the
         * same bytes, the same fold order, the same final value. */
        unsigned delim;
        {
            char* s = p->pos;
            unsigned k = leptris_chartype_table[(unsigned char)s[0]];
            for (;;) {
                if (DP_UNLIKELY(!(k & DP_CT_NAME_CHAR))) break;
                if (s[0] == ':') {
                    if (attr_colon) attr_multi = 1; else attr_colon = s;
                }
                unsigned k1 = leptris_chartype_table[(unsigned char)s[1]];
                if (DP_UNLIKELY(!(k1 & DP_CT_NAME_CHAR))) { s += 1; k = k1; break; }
                if (s[1] == ':') {
                    if (attr_colon) attr_multi = 1; else attr_colon = s + 1;
                }
                unsigned k2 = leptris_chartype_table[(unsigned char)s[2]];
                if (DP_UNLIKELY(!(k2 & DP_CT_NAME_CHAR))) { s += 2; k = k2; break; }
                if (s[2] == ':') {
                    if (attr_colon) attr_multi = 1; else attr_colon = s + 2;
                }
                unsigned k3 = leptris_chartype_table[(unsigned char)s[3]];
                if (DP_UNLIKELY(!(k3 & DP_CT_NAME_CHAR))) { s += 3; k = k3; break; }
                if (s[3] == ':') {
                    if (attr_colon) attr_multi = 1; else attr_colon = s + 3;
                }
                s += 4;
                k = leptris_chartype_table[(unsigned char)s[0]];
            }
            delim = k;
            p->pos = s;
        }
        char* name_end = p->pos;
        size_t name_len = name_end - name_start;
        /* A LEADING ':' has no Prefix and a TRAILING one no LocalPart:
         * neither separates (common/qname.h), and without a split there
         * is no second colon to report. */
        if (attr_colon &&
            !leptris_qname_separates(name_start, name_len, attr_colon)) {
            attr_colon = NULL;
            attr_multi = 0;
        }
        if (need_dup_hash) {
            dh = 2166136261u ^ (unsigned char)name_start[0];
            dh *= 16777619u;
            for (const char* h = name_start + 1; h < name_end; h++) {
                dh ^= (unsigned char)*h;
                dh *= 16777619u;
            }
        }

        /* Defer NUL-termination until after '=' is consumed — the
         * delimiter byte (whitespace or '=') is needed for the scan. */

        /* '=' must follow (possibly after whitespace). The stop byte's
         * class came out of the name scan — whitespace continues the
         * skip inline, '=' terminates the dispatch here; the former
         * dp_class_after_ws call re-loaded and re-tested the same byte
         * every attribute. NUL sentinel fails CT_ATTR_EQ exactly as
         * before. */
        if (delim & CT_WS) {
            p->pos = name_end + 1;
            while (leptris_chartype_table[(unsigned char)*p->pos] & CT_WS)
                p->pos++;
            delim = leptris_chartype_table[(unsigned char)*p->pos];
        }
        if (!(delim & CT_ATTR_EQ)) {
            /* #2440: libxml2 XML_PARSE_RECOVER drops an attribute
             * without a value ("Specification mandates value for
             * attribute %s") and keeps the element and its content;
             * strict fails here. p->pos sits on the delimiter the
             * name scan stopped on — the loop head re-reads it (the
             * tag end, the self-close, the next attribute). */
            if (!p->recover) return -1;
            leptris_diag_emit(
                &p->doc->parse_diags, &p->doc->parse_diag_count,
                &p->doc->parse_diag_cap, LEPTRIS_DIAG_RECOVER, NULL,
                "Specification mandates value for attribute %.*s",
                (int)name_len, name_start);
            had_attr = 1;
            continue;
        }
        p->pos++;
        /* '=' consumed — the delimiter byte at name_end is no longer
         * needed. Safe to NUL-terminate the name in-place now. */
        if (dp_nul(p, name_end)) return -1;

        /* Quoted value — FUSED scan (TODO 184): one pass finds the
         * closing quote AND flags '&' for entity routing. Replaces
         * quote-memchr + separate amp check (two passes; memchr pays
         * ~10ns setup even on 6-byte values — the TODO 174 finding,
         * applied to the quote scan too).
         *
         * First 48 bytes inline (byte loop beats memchr setup — the
         * common case: values are 5-15 bytes). Longer values fall
         * back to SIMD: memchr for the quote, leptris_text_contains
         * for '&' over the scanned prefix. pugixml's single-table
         * ct_parse_attr loop is the model; this is its shape with a
         * SIMD tail. */
        /* NUL sentinel fails CT_ATTR_QUOTE. */
        if (!(dp_class_after_ws(p) & CT_ATTR_QUOTE)) return -1;
        char quote = *p->pos;
        p->pos++;
        char* val_start = p->pos;
        int has_amp = 0;
        int has_ws = 0;   /* literal \t/\n/\r — §3.3.3 (#576) */
        int has_lt = 0;   /* unescaped '<' — WFC AttValue, #2537 */
        char* val_end = NULL;
        {
            /* #2132: probe_slack is written once at parse setup and
             * never mid-parse — hoist the per-attribute reload out
             * of the loop (the load sat on the attr loop's dep
             * chain). */
            const int probe_slack = p->probe_slack;
            const char* q = p->pos;
            const char* probe_end = probe_slack
                ? q + 48
                : ((p->end - q > 48) ? q + 48 : p->end);
            const unsigned char* vtab = dp_val_stop[(unsigned char)quote & 1];
            if (probe_slack) {
                /* Sentinel-bounded probe (#2132): no window compare
                 * per byte — the scratch NUL (class 4) ends the run
                 * with the same verdicts the q < probe_end bound
                 * produced. See the table comment. */
                for (;;) {
                    while (!vtab[(unsigned char)*q]) q++;
                    unsigned char vch = (unsigned char)*q;
                    if (vch == (unsigned char)quote) {
                        val_end = (char*)q;
                        goto value_done;
                    }
                    if (vch == '<') {
                        /* AttValue WFC (XML 1.0 §3.1): '<' is not
                         * allowed in an attribute value (#2537). */
                        if (!p->recover) {
                            snprintf(p->strict_fail_msg,
                                     sizeof(p->strict_fail_msg),
                                     "Unescaped '<' not allowed in "
                                     "attributes values");
                            return -1;
                        }
                        q++;
                        continue;
                    }
                    if (vch == '&') has_amp = 1;
                    else if (vch != '\0') has_ws = 1;
                    else break; /* NUL = the sentinel bound */
                    q++;
                }
                if (q >= p->end) return -1; /* unterminated */
                goto memchr_tail;
            }
            while (q < probe_end) {
                if (DP_UNLIKELY(vtab[(unsigned char)*q])) {
                    char vch = *q;
                    if (vch == quote) {
                        val_end = (char*)q;
                        goto value_done;
                    }
                    if (vch == '<') {
                        if (!p->recover) {
                            snprintf(p->strict_fail_msg,
                                     sizeof(p->strict_fail_msg),
                                     "Unescaped '<' not allowed in "
                                     "attributes values");
                            return -1;
                        }
                        q++;
                        continue;
                    }
                    if (vch == '&') has_amp = 1;
                    else if (vch != '\0') has_ws = 1;
                }
                q++;
            }
            if (q >= p->end) return -1; /* unterminated */
        memchr_tail:
            val_end = (char*)memchr(q, quote, p->end - q);
            if (!val_end) return -1;
            if (q < val_end && (!has_amp || !has_ws || !has_lt)) {
                /* One fused pass for '&', literal \t/\n/\r and '<':
                 * the old shape paid a SIMD-contains CALL plus a second
                 * byte loop per attribute — 3 scans of every value on
                 * the #1842 profile (50-byte values just miss the
                 * 48-byte inline probe, so this tail ran for all of
                 * them). */
                for (const char* w = q; w < val_end; w++) {
                    unsigned char c = (unsigned char)*w;
                    has_amp |= (c == '&');
                    has_ws |= (c == '\t' || c == '\n' || c == '\r');
                    has_lt |= (c == '<');
                    if (has_amp && has_ws && has_lt) break;
                }
            }
            if (has_lt && !p->recover) {
                snprintf(p->strict_fail_msg, sizeof(p->strict_fail_msg),
                         "Unescaped '<' not allowed in attributes values");
                return -1;
            }
        }
    value_done:
        if (has_amp && !p->recover) {
            const char* rmsg = NULL;
            if (dp_ref_invalid_msg(val_start,
                                   (size_t)(val_end - val_start), &rmsg,
                                   p->xml11)) {
                snprintf(p->strict_fail_msg, sizeof(p->strict_fail_msg),
                         "%s", rmsg ? rmsg : "malformed entity reference");
                return -1;
            }
        }
        p->pos = val_end;
        if (dp_nul(p, p->pos)) return -1; /* closing quote, not a delimiter */
        size_t val_len = p->pos - val_start;
        p->pos++; /* skip the NUL */

        /* Check for xmlns. Only the exact name `xmlns` or a
         * `xmlns:prefix` name (length > 6 with the colon) is a
         * namespace declaration — `xmlns9`/`xmlnsfoo` are ordinary
         * attributes (#2537). */
        if ((name_len == 5 && memcmp(name_start, "xmlns", 5) == 0) ||
            (name_len > 6 && memcmp(name_start, "xmlns:", 6) == 0)) {
            /* #2545: a duplicate namespace declaration on the same
             * start tag is the same WFC Unique Att Spec violation as
             * a duplicate plain attribute (libxml2: "Attribute xmlns:p
             * redefined"). The dup hash table prefilter is shared with
             * the plain-attribute path; the confirm walks this
             * element's declarations chain (xmlns attrs never enter
             * the attribute chain). Strict records the violation and
             * fails when the start tag closes; RECOVER keeps the first
             * definition, drops the duplicate, and reports the
             * diagnostic. */
            if (need_dup_hash) {
                int ns_dup = 0;
                if (dp_dup_seen_or_add(p, dh)) {
                    ns_dup = dp_ns_dup_confirm(p, elem, name_start,
                                               name_len);
                }
                if (DP_UNLIKELY(ns_dup)) {
                    if (DP_UNLIKELY(!p->recover)) {
                        dp_attr_dup_record_strict(p, name_start, name_len);
                    } else {
                        dp_attr_dup_diag_name(p, name_start, name_len);
                    }
                    had_attr = 1;
                    continue;
                }
            }
            /* xmlns or xmlns:prefix. Name was NUL-terminated at
             * name_end above; value at val_start (closing quote
             * replaced with NUL). For "xmlns:foo" the prefix
             * portion is name_start+6 .. name_end; pool-alloc +
             * memcpy because we can't split the name in-place. */
            const char* ns_prefix = NULL;
            if (name_len > 6) {
                size_t plen = name_len - 6;
                ns_prefix = (char*)leptris_pool_alloc(p->pool, plen + 1);
                if (!ns_prefix) return -1;
                memcpy((void*)ns_prefix, name_start + 6, plen);
                ((char*)ns_prefix)[plen] = '\0';
            }
            struct leptris_namespace* ns =
                (struct leptris_namespace*)leptris_pool_alloc(
                    p->pool, sizeof(struct leptris_namespace));
            if (!ns) return -1;
            ns->prefix = (char*)ns_prefix;
            ns->uri = val_start; /* already NUL-terminated */
            /* #2510: XML 1.0 §3.3.3 attribute-value normalization
             * applies to namespace declarations too (Namespaces 1.0
             * §2.2): literal tab/LF/CR become spaces, then character
             * and predefined references decode — the same normalized
             * URI the regular attribute path and the SAX face
             * deliver. The old code only expanded entity-bearing
             * values when a DTD was parsed (bug-140: xmlns="&svgns;"),
             * so a no-DTD xmlns="foo&#38;bar" kept the literal
             * reference. */
            if (has_ws || has_amp) {
                /* char*: ns->uri borrows these scratch bytes (char*),
                 * so the raw pointer stays non-const here — a const
                 * source made the ns->uri assigns below an
                 * incompatible-pointer-types warning on the wasm32
                 * emcc build (#2510 follow-up). */
                char* ns_raw = val_start;
                size_t ns_raw_len = val_len;
                if (has_ws) {
                    /* §2.11 + §3.3.3 (mirror of the regular attr
                     * path): CRLF/CR fold to one space, and every
                     * literal tab/LF/CR becomes a space. */
                    char* norm = (char*)leptris_pool_alloc(
                        p->pool, ns_raw_len + 1);
                    if (!norm) return -1;
                    size_t wl = 0;
                    for (size_t i = 0; i < ns_raw_len; i++) {
                        char ch = ns_raw[i];
                        if (ch == '\r' && i + 1 < ns_raw_len &&
                            ns_raw[i + 1] == '\n')
                            i++;
                        norm[wl++] = (ch == '\t' || ch == '\n' ||
                                      ch == '\r')
                                         ? ' '
                                         : ch;
                    }
                    norm[wl] = '\0';
                    ns_raw = norm;
                    ns_raw_len = wl;
                }
                if (has_amp && p->recover && !p->dtd) {
                    /* #2548: recover-mode namespace URIs follow the
                     * text lane — valid references decode and an
                     * undefined/malformed one drops its consumed prefix
                     * (libxml2 "Entity 'e' not defined"). */
                    char* dec = dp_recover_text_decode(p, ns_raw,
                                                       ns_raw_len);
                    ns->uri = dec ? dec : ns_raw;
                } else if (has_amp) {
                    LeptrisStringView nsv =
                        leptris_sv_from_ptr(ns_raw, ns_raw_len);
                    unsigned eflags = LEPTRIS_ENTITY_EXPAND_ATTR_NORMWS;
                    if (!p->recover)
                        eflags |= LEPTRIS_ENTITY_EXPAND_ATTR_WFC;
                    const char* bad_entity = NULL;
                    int cycle = 0;
                    char* nuri = leptris_decode_entities_view_with_dtd_ctx(
                        &nsv, p->dtd, p->pool, eflags, &bad_entity,
                        &cycle);
                    if (nuri) {
                        ns->uri = nuri;
                    } else if (p->dtd &&
                               leptris_dtd_entity_limit_hit(p->dtd)) {
                        /* leptris#2281: a breached limit is a parse
                         * failure, never a raw-URI fallback. */
                        dp_note_entity_limit(p);
                        return -1;
                    } else if (bad_entity) {
                        snprintf(p->strict_fail_msg,
                                 sizeof(p->strict_fail_msg),
                                 "'<' in entity '%s' is not allowed in "
                                 "attributes values", bad_entity);
                        return -1;
                    } else if (cycle && !p->recover) {
                        snprintf(p->strict_fail_msg,
                                 sizeof(p->strict_fail_msg),
                                 "Detected an entity reference loop");
                        return -1;
                    } else {
                        /* undecodable reference: normalized raw */
                        ns->uri = ns_raw;
                    }
                } else {
                    ns->uri = ns_raw;
                }
            }
            /* The URI borrows the attr-value bytes in the scratch
             * (NUL-terminated at the closing quote) — no copy. */
            ns->next = NULL;
            /* TODO 155 Phase A: parser has the pool directly; use it
             * to allocate ns_cache without going through the
             * (not-yet-registered) document. */
            struct leptris_ns_cache* ecache = dp_ensure_cache(p, elem);
            if (!ecache) return -1;
            struct leptris_namespace** head_ptr = &ecache->declarations;
            if (!head_ptr) return -1;
            if (!*head_ptr) {
                *head_ptr = ns;
            } else {
                /* TODO 159 Phase G: use cached last-ns pointer for
                 * O(1) wiring instead of walking to the tail. */
                struct leptris_namespace* tail = p->current_elem_last_ns;
                if (tail) {
                    tail->next = ns;
                } else {
                    tail = *head_ptr;
                    while (tail->next) tail = tail->next;
                    tail->next = ns;
                }
            }
            p->current_elem_last_ns = ns;
            p->saw_namespace = 1;
            if (dp_raw_attr(p, elem, name_start, name_len,
                            val_start, val_len) != 0) return -1;
            had_attr = 1;
            continue;
        }

        /* Regular attribute — zero-copy name/value, bulk-allocated
         * struct. 1 = duplicate skipped: neither surface sees it. */
        int arc = dp_add_attr_inline(p, elem, name_start, val_start,
                                     (uint64_t)name_len |
                                         ((uint64_t)dh << 32),
                                     val_len,
                                     (uint32_t)has_amp |
                                         ((uint32_t)has_ws << 1) |
                                         ((uint32_t)attr_multi << 2),
                                     attr_colon);
        if (arc < 0) return -1;
        had_attr = 1;
    }
    /* for (;;): every exit is a return inside the loop (0 = tag
     * closed, 1 = self-closing, 2 = recover attribute-construct abort
     * (#2548: the element commits with the attributes parsed so far
     * and p->pos stays on the offending byte), -1 = error) — there is
     * no fallthrough path, so no trailing statement. */
}
static struct leptris_ns_cache* dp_ensure_cache(DParser* p,
                                                LeptrisElement elem) {
    /* #2536: decode the single field once; an untagged target is a
     * full cache, a bit0-tagged target is a raw-journal head to be
     * migrated into the fresh cache below. */
    void* t = elem_ns_cache_off_target(elem);
    if (t && !((uintptr_t)t & LEPTRIS_RAW_JOURNAL_TAG)) {
        struct leptris_ns_cache* c = (struct leptris_ns_cache*)t;
        p->cur_elem_cache = c;
        return c;
    }
    struct leptris_ns_cache* c;
    if (p->nsc_cursor < p->nsc_end) {
        c = p->nsc_cursor++;
    } else {
        /* One 64-entry chunk (16 in the sub-KB class — #2473). */
        size_t n = p->tiny_pages ? DP_TINY_NSC_CHUNK : 64u;
        c = (struct leptris_ns_cache*)leptris_pool_alloc(
            p->pool, n * sizeof(struct leptris_ns_cache));
        if (!c) return NULL;
        p->nsc_end = c + n;
        p->nsc_cursor = c + 1;
    }
    c->prefix = NULL;
    c->namespace_uri = NULL;
    c->declarations = NULL;
    c->raw_attrs = t ? (struct leptris_raw_attr*)((char*)t - 1) : NULL;
    c->doc_next = NULL;
    c->prefix_heap = 0;
    c->uri_heap = 0;
    c->child_gen = 0;
    c->child_cached_gen = 0;
    c->child_idx = 0;
    c->child_node = NULL;
    elem_set_ns_cache_doc(elem, c, p->doc);
    p->cur_elem_cache = c;
    return c;
}

/* Issue #635: append one raw attribute-view entry (attrs AND xmlns
 * declarations, source order) to the element's cache chain. Entries
 * carve from 128-entry pool chunks (the attr/text block pattern) —
 * one bump per attr, O(1) tail via p->raw_last; the old per-attr
 * pool_alloc + tail walk was the largest single cost of attr-heavy
 * parses (39% of attr-heavy-5k). */
static int dp_raw_attr(DParser* p, LeptrisElement elem,
                       const char* qname, size_t qname_len,
                       const char* value, size_t value_len) {
    struct leptris_raw_attr* ra = p->raw_cursor;
    if (DP_UNLIKELY(ra >= p->raw_end)) {
        ra = dp_raw_refill(p);
        if (!ra) return -1;
    }
    p->raw_cursor = ra + 1;
    ra->qname = qname;
    ra->value = value;
    ra->next = NULL;
    if (p->raw_last) {
        p->raw_last->next = ra;
    } else {
        /* #2536: xmlns entries always have a full cache (dp_ensure_cache
         * ran first); the IL replay may hit a plain element whose
         * journal head rides ns_cache_off tagged. */
        struct leptris_ns_cache* cache = p->cur_elem_cache;
        if (!cache) cache = elem_get_ns_cache_doc(elem, p->doc);
        if (cache) cache->raw_attrs = ra;
        else elem_set_raw_journal_doc(elem, ra, p->doc);
    }
    p->raw_last = ra;
    return 0;
}


/* Inline borrowed-text creation from the bulk block (round 8): the
 * same stores leptris_text_create_borrowed performs, minus the
 * out-of-line pool_alloc call per node. */
/* Carve a comment/CDATA/PI node from the bulk block. Returns a
 * zeroed node with base.type set; callers stamp line/frozen and the
 * content pointers (zero-copy into the document buffer). Returns
 * NULL on exhaustion — callers fall back to the pool constructors. */
static LEPTRIS_NOINLINE void* dp_cpi_refill(DParser* p) {
    size_t n = p->cpi_page_cap;
    p->cpi_page_cap = DP_CPI_PAGE_CAP;
    char* blk = (char*)leptris_pool_alloc(p->pool, n * p->cpi_stride);
    if (DP_UNLIKELY(!blk)) {
        n = 1;
        blk = (char*)leptris_pool_alloc(p->pool, p->cpi_stride);
        if (!blk) return NULL;
    }
    p->cpi_end = blk + n * p->cpi_stride;
    p->cpi_cursor = blk + p->cpi_stride;
    return (void*)blk;
}

static inline void* dp_cpi_carve(DParser* p, int node_type) {
    void* n;
    if (DP_UNLIKELY(p->cpi_cursor >= p->cpi_end)) {
        n = dp_cpi_refill(p);
        if (!n) return NULL;
    } else {
        n = (void*)p->cpi_cursor;
        p->cpi_cursor += p->cpi_stride;
    }
    memset(n, 0, p->cpi_stride);
    ((LeptrisNode*)n)->type = (unsigned char)node_type;
    return n;
}

/* #2279 wave 3: the carve's node fill, shared by the inline fast path
 * and the out-of-line grow tail. `tn` is restrict-qualified: every
 * store below lands in the fresh node, so the compiler may keep the
 * loop's parser state in registers across them (without the qualifier
 * each store through an unknown pool pointer can alias the stack-
 * resident DParser, forcing a reload of pos/end/depth per node). */
static LEPTRIS_ALWAYS_INLINE LeptrisTextNode* dp_text_fill(
    DParser* p, LeptrisTextNode* LEPTRIS_RESTRICT tn, const char* content,
    size_t content_len) {
    tn->base.type = LEPTRIS_NODE_TYPE_TEXT;
    tn->base.frozen = 1;   /* parse-created: set here, not after */
    /* #815: the carve skips the memset dp_cpi_carve pays — a dirty
     * recycled pool page left raw set on ~5-7% of churn-parses and
     * serialize_text_internal then emitted text VERBATIM (raw < in
     * the output, invalid XML). */
    tn->base.raw = 0;
    tn->base.line = 0;     /* caller stamps the offset */
    /* #1285 slice 4: the run is NUL-terminated in place BEFORE this
     * carve (dispatch-entry dp_nul / walker '&' NUL / EOF sentinel)
     * — the terminator write lives with the byte's last reader, not
     * here. */
    leptris_textnode_set_content_ptr_doc(tn, content, content_len,
                                           p->doc);
    tn->content_len = (uint32_t)content_len;
    tn->parent_off = 0;
    tn->next_sibling_off = 0;
    /* moxml#401: carve-time stamp — "attach will fix it" left every
     * parse-carved text unstamped forever (nothing re-stamps at
     * attach), so a DETACHED subtree's text could not resolve its
     * document for mutations. */
    /* #2255: the encode rides the inline _doc fast path — the
     * out-of-line compact.c call was one of the two hot frames of
     * the pretty-ws/text-shape profiles (every carved text node
     * paid a real call for a subtraction). */
    tn->owner_doc_off =
        p->doc ? leptris_compact_int32_encode_doc_inline(tn, p->doc,
                                                         &tn->owner_doc_off,
                                                         p->doc)
               : 0;
    return tn;
}

/* The carve's grow tail (#2279 wave 3: out of line, so the per-node
 * fast path is a straight-line inline and the DParser pointer escapes
 * through it only on the chunk refill). */
static LEPTRIS_NOINLINE LeptrisTextNode* dp_text_create_grow(
    DParser* p, const char* content, size_t content_len) {
    size_t n = p->text_page_cap;
    p->text_page_cap = p->tiny_pages ? DP_TINY_PAGE_SLOTS : DP_TEXT_PAGE_CAP;
    LeptrisTextNode* tn = (LeptrisTextNode*)leptris_pool_alloc(
        p->pool, n * sizeof(LeptrisTextNode));
    if (!tn) {
        LeptrisTextNode* b = leptris_text_create_borrowed(
            content, content_len, p->pool, p->doc);
        if (b) b->base.frozen = 1;
        return b;
    }
    p->text_end = tn + n;
    p->text_cursor = tn + 1;
    return dp_text_fill(p, tn, content, content_len);
}

static LEPTRIS_ALWAYS_INLINE LeptrisTextNode* dp_text_create(
    DParser* p, const char* content, size_t content_len) {
    /* content_len is uint32 on the node (#1285 slice 4): a single
     * text run is capped at 4 GB. */
    if (content_len > 0xFFFFFFFFu) return NULL;
    LeptrisTextNode* tn = p->text_cursor;
    if (DP_UNLIKELY(tn >= p->text_end)) {
        return dp_text_create_grow(p, content, content_len);
    }
    p->text_cursor = tn + 1;
    return dp_text_fill(p, tn, content, content_len);
}

/* #2279 wave 3: the pool-owned mint for the entity/CR paths, with the
 * parse-created frozen stamp inside — leptris_text_create is the API
 * mint (frozen = 0), and every parse site that used it re-stamped the
 * node after a test of its own. */
static LEPTRIS_ALWAYS_INLINE LeptrisTextNode* dp_text_create_pool(
    DParser* p, const char* content, size_t content_len) {
    LeptrisTextNode* tn = leptris_text_create(content, content_len,
                                              p->pool, p->doc);
    if (tn) tn->base.frozen = 1;
    return tn;
}

/* §2.11 End-of-Line Handling (#326): collapse literal CR — CRLF →
 * LF, lone CR → LF — into a pool-owned NUL-terminated copy. Literal
 * bytes only: character references (&#xD;) are ASCII text at this
 * layer and must survive as CR (char refs sit outside §2.11
 * normalization). out_len receives the collapsed length. NULL on
 * allocation failure. */
static char* dp_eol_collapse(LeptrisMemoryPool* pool, const char* s,
                             size_t len, size_t* out_len) {
    char* conv = (char*)leptris_pool_alloc(pool, len + 1);
    if (!conv) return NULL;
    size_t wl = 0;
    for (size_t i = 0; i < len; i++) {
        char ch = s[i];
        if (ch == '\r') {
            conv[wl++] = '\n';
            if (i + 1 < len && s[i + 1] == '\n') i++;
        } else {
            conv[wl++] = ch;
        }
    }
    conv[wl] = '\0';
    *out_len = wl;
    return conv;
}

/* #2428 parity: the recover-mode text copy. Besides the §2.11 CR
 * collapse it drops the NUL bytes the unescaped-'<' fold planted in
 * the run (libxml2 "StartTag: invalid element name" drops the byte);
 * #x0 is never an XML Char, so a NUL inside a run is only ever a
 * planted drop. Same contract as dp_eol_collapse. */
static char* dp_text_normalize_copy(LeptrisMemoryPool* pool, const char* s,
                                    size_t len, size_t* out_len) {
    char* conv = (char*)leptris_pool_alloc(pool, len + 1);
    if (!conv) return NULL;
    size_t wl = 0;
    for (size_t i = 0; i < len; i++) {
        char ch = s[i];
        if (ch == '\0') continue;
        if (ch == '\r') {
            conv[wl++] = '\n';
            if (i + 1 < len && s[i + 1] == '\n') i++;
        } else {
            conv[wl++] = ch;
        }
    }
    conv[wl] = '\0';
    *out_len = wl;
    return conv;
}

/* §2.11 (#326) text mint for the keep-entity-refs segment paths:
 * zero-copy when the segment is CR-free, else a pool-owned
 * collapsed copy (leptris_text_create — ownership differs from the
 * borrowed carve; callers only stamp line/frozen + wire, both
 * ownership-agnostic). A segment carrying a planted drop NUL
 * (recover mode only) takes the copy too. */
static inline LeptrisTextNode* dp_text_create_norm(DParser* p,
                                                   const char* s,
                                                   size_t len) {
    int dropped = p->recover && memchr(s, '\0', len) != NULL;
    if (!dropped && memchr(s, '\r', len) == NULL)
        return dp_text_create(p, s, len);
    size_t wl;
    char* conv = dropped ? dp_text_normalize_copy(p->pool, s, len, &wl)
                         : dp_eol_collapse(p->pool, s, len, &wl);
    if (!conv) return NULL;
    return leptris_text_create(conv, wl, p->pool, p->doc);
}

/* #759: one MALFORMED_ENTITY_REF record per dropped reference.
 * libxml2's XML_PARSE_RECOVER drops the same characters AND records
 * its FATAL xmlParseEntityRef / CharRef / "Entity 'x' not defined"
 * message; the drop was parity, the silence was not. */
#define DP_NOTE_ENTITY_REF(p, ...) do {                                       \
    leptris_diag_emit(&(p)->doc->parse_diags,                                 \
                      &(p)->doc->parse_diag_count,                            \
                      &(p)->doc->parse_diag_cap,                              \
                      LEPTRIS_DIAG_MALFORMED_ENTITY_REF, NULL,                \
                      __VA_ARGS__);                                           \
} while (0)

/* #2428: recover-mode text decoding — libxml2's XML_PARSE_RECOVER
 * drops a malformed entity reference instead of keeping it literal:
 * a bare '&', an unterminated or unknown '&name', a broken '&#'.
 * Well-formed predefined and numeric references decode as
 * leptris_decode_entities_view does; the attempted reference's
 * consumed characters drop at the point libxml2's parser errors
 * ('&#xZZ;' keeps 'ZZ;', '&#65x' keeps 'x', '&;' keeps ';').
 * #759: each dropped reference records libxml2's FATAL message. */
static char* dp_recover_text_decode(DParser* p, const char* s, size_t len) {
    LeptrisMemoryPool* pool = p->pool;
    char* out = (char*)leptris_pool_alloc(pool, len + 1);
    if (!out) return NULL;
    size_t i = 0, o = 0;
    while (i < len) {
        char ch = s[i];
        if (ch != '&') { out[o++] = ch; i++; continue; }
        if (i + 1 < len && s[i + 1] == '#') {
            size_t j = i + 2;
            int hex = j < len && (s[j] == 'x' || s[j] == 'X');
            if (hex) j++;
            unsigned long cp = 0;
            size_t digits = 0;
            while (j < len) {
                char c = s[j];
                unsigned v;
                if (c >= '0' && c <= '9') v = (unsigned)(c - '0');
                else if (hex && c >= 'a' && c <= 'f')
                    v = (unsigned)(c - 'a' + 10);
                else if (hex && c >= 'A' && c <= 'F')
                    v = (unsigned)(c - 'A' + 10);
                else break;
                cp = cp <= 0x10FFFFul ? cp * (hex ? 16ul : 10ul) + v
                                      : 0x110000ul;
                digits++;
                j++;
            }
            if (digits > 0 && j < len && s[j] == ';') {
                if (cp > 0 && cp <= 0x10FFFFul) {
                    if (cp <= 0x7F) {
                        out[o++] = (char)cp;
                    } else if (cp <= 0x7FF) {
                        out[o++] = (char)(0xC0 | (cp >> 6));
                        out[o++] = (char)(0x80 | (cp & 0x3F));
                    } else if (cp <= 0xFFFF) {
                        out[o++] = (char)(0xE0 | (cp >> 12));
                        out[o++] = (char)(0x80 | ((cp >> 6) & 0x3F));
                        out[o++] = (char)(0x80 | (cp & 0x3F));
                    } else {
                        out[o++] = (char)(0xF0 | (cp >> 18));
                        out[o++] = (char)(0x80 | ((cp >> 12) & 0x3F));
                        out[o++] = (char)(0x80 | ((cp >> 6) & 0x3F));
                        out[o++] = (char)(0x80 | (cp & 0x3F));
                    }
                } else if (cp > 0x10FFFFul) {
                    /* libxml2 recovers an out-of-bounds char ref with
                     * U+FFFD. */
                    DP_NOTE_ENTITY_REF(
                        p, "xmlParseCharRef: character reference out "
                           "of bounds");
                    out[o++] = (char)0xEF;
                    out[o++] = (char)0xBF;
                    out[o++] = (char)0xBD;
                } else {
                    DP_NOTE_ENTITY_REF(
                        p, "xmlParseCharRef: invalid xmlChar value 0");
                }
                i = j + 1;
                continue;
            }
            if (digits > 0) {
                DP_NOTE_ENTITY_REF(p, "CharRef: invalid %s value",
                                   hex ? "hexadecimal" : "decimal");
                i = j;
                continue;
            }
            if (j < len && s[j] == ';') {
                DP_NOTE_ENTITY_REF(p,
                                   "xmlParseCharRef: invalid xmlChar "
                                   "value 0");
                i = j + 1;
                continue;
            }
            DP_NOTE_ENTITY_REF(p, "CharRef: invalid %s value",
                               hex ? "hexadecimal" : "decimal");
            /* No digits: '&#;' drops the ';' too; '&#xZZ;' keeps
             * 'ZZ;' — the bytes after the consumed reference prefix. */
            i = j;
            if (i < len && s[i] == ';') i++;
            continue;
        }
        size_t j = i + 1;
        while (j < len && IS_NAME_CHAR(s[j])) j++;
        size_t nlen = j - (i + 1);
        if (nlen == 0) {
            DP_NOTE_ENTITY_REF(p, "xmlParseEntityRef: no name");
            i++;
            continue;
        }
        if (j < len && s[j] == ';') {
            const char* nm = s + i + 1;
            char dec = 0;
            if (nlen == 2 && nm[0] == 'l' && nm[1] == 't') dec = '<';
            else if (nlen == 2 && nm[0] == 'g' && nm[1] == 't') dec = '>';
            else if (nlen == 3 && nm[0] == 'a' && nm[1] == 'm' &&
                     nm[2] == 'p') dec = '&';
            else if (nlen == 4 && nm[0] == 'a' && nm[1] == 'p' &&
                     nm[2] == 'o' && nm[3] == 's') dec = '\'';
            else if (nlen == 4 && nm[0] == 'q' && nm[1] == 'u' &&
                     nm[2] == 'o' && nm[3] == 't') dec = '"';
            if (dec) {
                out[o++] = dec;
            } else {
                DP_NOTE_ENTITY_REF(p, "Entity '%.*s' not defined",
                                   (int)nlen, nm);
            }
            i = j + 1;
            continue;
        }
        /* Unterminated '&name' — dropped up to the error point. */
        DP_NOTE_ENTITY_REF(p, "EntityRef: expecting ';'");
        i = j;
    }
    out[o] = '\0';
    return out;
}

/* #2428: strict-mode syntax check for '&' in a text run — a bare
 * '&', an unterminated '&name', or a broken '&#...' is an entity
 * reference error (libxml2: "xmlParseEntityRef: no name" /
 * "EntityRef: expecting ';'"). Unknown but well-formed references
 * stay literal (leptris's documented lenient decode). Returns 1 when
 * the run carries a malformed reference. */
/* XML 1.0 §2.2 Char production. */
static int dp_is_xml_char(unsigned long cp) {
    return cp == 0x9 || cp == 0xA || cp == 0xD ||
           (cp >= 0x20 && cp <= 0xD7FF) ||
           (cp >= 0xE000 && cp <= 0xFFFD) ||
           (cp >= 0x10000 && cp <= 0x10FFFF);
}

/* XML 1.1 §2.2 Char production (leptris#2607): #x1–#xD7FF, #xE000–
 * #xFFFD, #x10000–#x10FFFF — restricted characters are legal targets of
 * character references. */
static int dp_is_xml11_char(unsigned long cp) {
    return (cp >= 0x1 && cp <= 0xD7FF) ||
           (cp >= 0xE000 && cp <= 0xFFFD) ||
           (cp >= 0x10000 && cp <= 0x10FFFF);
}

/* #2537: strict reference-syntax validation shared by text runs and
 * attribute values. Rejects malformed character references (missing
 * digits / semicolon, invalid XML Char) and malformed entity references
 * (no name, missing semicolon). Well-formed unknown named references
 * stay accepted (leptris's documented lenient decode, disposition
 * libxml2-fatal:1:26). Returns 1 with *msg naming the libxml2 class. */
static int dp_ref_invalid_msg(const char* s, size_t len, const char** msg,
                              int xml11) {
    size_t i = 0;
    while (i < len) {
        if (s[i] != '&') { i++; continue; }
        if (i + 1 < len && s[i + 1] == '#') {
            size_t j = i + 2;
            int hex = j < len && (s[j] == 'x' || s[j] == 'X');
            if (hex) j++;
            size_t digits = 0;
            unsigned long cp = 0;
            while (j < len) {
                char c = s[j];
                unsigned v;
                if (c >= '0' && c <= '9') v = (unsigned)(c - '0');
                else if (hex && c >= 'a' && c <= 'f')
                    v = (unsigned)(c - 'a' + 10);
                else if (hex && c >= 'A' && c <= 'F')
                    v = (unsigned)(c - 'A' + 10);
                else break;
                cp = cp <= 0x10FFFFul ? cp * (hex ? 16ul : 10ul) + v
                                      : 0x110000ul;
                digits++;
                j++;
            }
            if (digits == 0 || j >= len || s[j] != ';') {
                if (msg)
                    *msg = hex ? "CharRef: invalid hexadecimal value"
                               : "CharRef: invalid decimal value";
                return 1;
            }
            if (!(xml11 ? dp_is_xml11_char(cp) : dp_is_xml_char(cp))) {
                if (msg) *msg = "xmlParseCharRef: invalid xmlChar value";
                return 1;
            }
            i = j + 1;
            continue;
        }
        size_t j = i + 1;
        if (j >= len || !IS_NAME_START(s[j])) {
            if (msg) *msg = "xmlParseEntityRef: no name";
            return 1;
        }
        while (j < len && IS_NAME_CHAR(s[j])) j++;
        if (j >= len || s[j] != ';') {
            if (msg) *msg = "EntityRef: expecting ';'";
            return 1;
        }
        i = j + 1;
    }
    return 0;
}

static int dp_text_amp_malformed(const char* s, size_t len, int xml11);

/* ========================================================================
 * #2544: internal entity replacement text parsed as content
 *
 * XML 1.0 §4.4.2: when a parsed entity is referenced in content, its
 * replacement text is processed as part of the document. An internal
 * entity whose replacement text carries markup (or a malformed
 * reference) is therefore parsed by the main loop itself: the parser
 * pushes an input frame holding a mutable pool copy of the replacement
 * text (the DTD declaration's text, character references already
 * included at declaration) and resumes the parent input when the frame
 * is exhausted. Using the main loop keeps element/attribute/namespace/
 * comment/PI/CDATA handling and the open-element stack identical to
 * the document's own content; the frame stack gives nesting, cycle
 * detection (WFC: No Recursion) and recover-mode rollback.
 * ====================================================================== */

static int dp_predef_entity_name(const char* nm, size_t nlen) {
    if (nlen == 2)
        return (nm[0] == 'l' && nm[1] == 't') ||
               (nm[0] == 'g' && nm[1] == 't');
    if (nlen == 3) return nm[0] == 'a' && nm[1] == 'm' && nm[2] == 'p';
    if (nlen == 4)
        return (nm[0] == 'a' && nm[1] == 'p' && nm[2] == 'o' &&
                nm[3] == 's') ||
               (nm[0] == 'q' && nm[1] == 'u' && nm[2] == 'o' &&
                nm[3] == 't');
    return 0;
}

/* Classify an internal entity's replacement text: 1 when the main
 * content parser must process it (it contains literal markup '<', a
 * malformed reference, or a reference to another such entity — a
 * cycle routes here too so the frame stack reports the loop), 0 when
 * flat text expansion is semantically identical. Cached on the
 * declaration (frame_class: 0 unknown, 1 text-only, 2 content,
 * 3 classifying). */
static int dp_entity_frame_classify(LeptrisDTD* dtd, DTDEntityDecl* ent,
                                    int depth) {
    if (!ent || ent->type != DTD_ENTITY_INTERNAL || !ent->value) return 0;
    if (ent->frame_class == 1) return 0;
    if (ent->frame_class == 2) return 1;
    if (ent->frame_class == 3) return 1;   /* cycle → frame path */
    if (depth > 64) return 1;
    ent->frame_class = 3;
    int result = 0;
    const char* q = ent->value;
    while (*q) {
        if (*q == '<') { result = 1; break; }
        if (*q == '&') {
            if (q[1] == '#') {
                const char* r = q + 2;
                int hex = (*r == 'x' || *r == 'X');
                if (hex) r++;
                const char* dg = r;
                unsigned long cp = 0;
                while (*r) {
                    char c = *r;
                    unsigned d;
                    if (c >= '0' && c <= '9')
                        d = (unsigned)(c - '0');
                    else if (hex && c >= 'a' && c <= 'f')
                        d = (unsigned)(c - 'a' + 10);
                    else if (hex && c >= 'A' && c <= 'F')
                        d = (unsigned)(c - 'A' + 10);
                    else
                        break;
                    cp = cp <= 0x10FFFFul
                        ? cp * (hex ? 16ul : 10ul) + d : 0x110000ul;
                    r++;
                }
                if (r > dg && *r == ';' && cp > 0 && cp <= 0x10FFFFul) {
                    q = r + 1;
                    continue;
                }
                result = 1;   /* malformed character reference */
                break;
            }
            const char* nm = q + 1;
            while (IS_NAME_CHAR(*nm)) nm++;
            if (nm == q + 1 || *nm != ';') { result = 1; break; }
            size_t nlen = (size_t)(nm - (q + 1));
            if (!dp_predef_entity_name(q + 1, nlen)) {
                DTDEntityDecl* f = ttdtd_lookup_entity_n(dtd, q + 1, nlen);
                if (f && f->type == DTD_ENTITY_INTERNAL && f->value) {
                    if (f == ent || f->frame_class == 3 ||
                        dp_entity_frame_classify(dtd, f, depth + 1)) {
                        result = 1;
                        break;
                    }
                }
            }
            q = nm + 1;
            continue;
        }
        q++;
    }
    ent->frame_class = result ? 2 : 1;
    return result;
}

typedef struct {
    LeptrisDTD* dtd;
    int found;
} DPDtdFrameScan;

static int dp_dtd_frame_scan_cb(const char* key, size_t key_len,
                                void* value, void* user) {
    (void)key;
    (void)key_len;
    DPDtdFrameScan* s = (DPDtdFrameScan*)user;
    DTDEntityDecl* ent = (DTDEntityDecl*)value;
    if (ent && dp_entity_frame_classify(s->dtd, ent, 0)) {
        s->found = 1;
        return 0;
    }
    return 1;
}

/* 1 when the DTD declares any content-parsed internal entity. */
static int dp_dtd_has_frame_entities(LeptrisDTD* dtd) {
    if (!dtd) return 0;
    DPDtdFrameScan s;
    s.dtd = dtd;
    s.found = 0;
    leptris_hash_table_for_each((StringHashTable*)dtd->tables.entities,
                                dp_dtd_frame_scan_cb, &s);
    return s.found;
}

/* First reference in [s, s+len) to a content-parsed internal entity:
 * returns the '&' address, or NULL. Text-only/predefined/numeric/
 * malformed/unknown references keep the existing flat text path. */
static const char* dp_scan_frame_entity_ref(DParser* p, const char* s,
                                            size_t len) {
    size_t i = 0;
    const char* lim = s + len;
    while (i < len) {
        const char* amp = (const char*)memchr(s + i, '&', len - i);
        if (!amp) return NULL;
        size_t at = (size_t)(amp - s);
        if (amp + 1 < lim && amp[1] == '#') { i = at + 1; continue; }
        const char* nm = amp + 1;
        while (nm < lim && IS_NAME_CHAR(*nm)) nm++;
        if (nm == amp + 1 || nm >= lim || *nm != ';') {
            i = at + 1;
            continue;
        }
        size_t nlen = (size_t)(nm - (amp + 1));
        if (!dp_predef_entity_name(amp + 1, nlen)) {
            DTDEntityDecl* ent =
                ttdtd_lookup_entity_n(p->dtd, amp + 1, nlen);
            if (ent && ent->type == DTD_ENTITY_INTERNAL && ent->value &&
                dp_entity_frame_classify(p->dtd, ent, 0))
                return amp;
        }
        i = (size_t)(nm - s) + 1;
    }
    return NULL;
}

/* Coalesce adjacent text children (libxml2's character-data merge;
 * entity expansion splits a text run around a markup-bearing
 * reference, leaving adjacent text nodes libxml2 would have joined).
 * Out of line: only reachable when the parent's last child is already
 * text, which a DTD-less document's parse never produces. */
static LEPTRIS_NOINLINE void dp_merge_trailing_text(DParser* p,
                                                    LeptrisTextNode* prev,
                                                    LeptrisTextNode* tn) {
    size_t alen = (size_t)prev->content_len;
    size_t blen = (size_t)tn->content_len;
    if (alen <= 0xFFFFFFFFu - blen) {
        char* merged =
            (char*)leptris_pool_alloc(p->pool, alen + blen + 1);
        if (merged) {
            const char* a = leptris_textnode_content(prev);
            const char* b = leptris_textnode_content(tn);
            if (!a) a = "";
            if (!b) b = "";
            if (alen) memcpy(merged, a, alen);
            if (blen) memcpy(merged + alen, b, blen);
            merged[alen + blen] = '\0';
            leptris_textnode_set_content_ptr_doc(prev, merged,
                                                 alen + blen, p->doc);
            prev->content_len = (uint32_t)(alen + blen);
            return;
        }
    }
    /* Merge failed (OOM): keep the node as its own sibling. */
    dp_wire_text(p, p->open_stack[p->depth - 1], tn);
}

/* Wire a text node, coalescing with the parent's trailing text child
 * first. Inline fast path: non-text/no trailing child → dp_wire_text. */
static LEPTRIS_ALWAYS_INLINE void dp_wire_text_merged(
    DParser* p, LeptrisElement parent, LeptrisTextNode* tn) {
    LeptrisNode* last = p->last_child_stack[p->depth - 1];
    if (DP_UNLIKELY(last && last != (LeptrisNode*)tn &&
                   last->type == LEPTRIS_NODE_TYPE_TEXT)) {
        dp_merge_trailing_text(p, (LeptrisTextNode*)last, tn);
        return;
    }
    dp_wire_text(p, parent, tn);
}

/* Emit the text segment before a content-parsed entity reference.
 * Mirrors the main text-node path for the prefix: §2.11 CR collapse /
 * recover lt-drop normalization, strict malformed-reference check,
 * DTD expansion with the limit guard, and adjacent-text merge. */
static int dp_emit_entity_prefix(DParser* p, char* s, size_t len,
                                 uint32_t line_off, int lt_drops) {
    int seg_cr = (memchr(s, '\r', len) != NULL);
    char* collapsed = NULL;
    size_t clen = len;
    if (lt_drops || seg_cr) {
        collapsed = lt_drops
            ? dp_text_normalize_copy(p->pool, s, len, &clen)
            : dp_eol_collapse(p->pool, s, len, &clen);
        if (!collapsed) return -1;
    }
    LeptrisTextNode* tn = NULL;
    if (memchr(s, '&', len) != NULL) {
        const char* amp_src = collapsed ? collapsed : s;
        if (!p->recover && dp_text_amp_malformed(amp_src, clen, p->xml11)) {
            snprintf(p->strict_fail_msg, sizeof(p->strict_fail_msg),
                     "xmlParseEntityRef: malformed entity reference");
            return -1;
        }
        LeptrisStringView sv = leptris_sv_from_ptr(amp_src, clen);
        char* expanded = p->dtd
            ? leptris_decode_entities_view_with_dtd(&sv, p->dtd, p->pool)
            : leptris_decode_entities_view(&sv, p->pool);
        if (!expanded && p->dtd && leptris_dtd_entity_limit_hit(p->dtd)) {
            dp_note_entity_limit(p);
            return -1;
        }
        if (expanded)
            tn = dp_text_create_pool(p, expanded, strlen(expanded));
    }
    if (!tn) {
        tn = collapsed ? dp_text_create_pool(p, collapsed, clen)
                       : dp_text_create(p, s, len);
    }
    if (!tn) return -1;
    tn->base.line = line_off;
    dp_wire_text_merged(p, p->open_stack[p->depth - 1], tn);
    return 0;
}

static int dp_frame_stack_grow(DParser* p) {
    if (p->eframe_count < p->eframe_cap) return 1;
    size_t ncap = p->eframe_cap ? p->eframe_cap * 2 : 8;
    DPEntityFrame* nf =
        (DPEntityFrame*)realloc(p->eframes, ncap * sizeof(*nf));
    if (!nf) return 0;
    p->eframes = nf;
    p->eframe_cap = ncap;
    return 1;
}

static int dp_frame_has_entity(const DParser* p,
                               const DTDEntityDecl* ent) {
    for (size_t i = 0; i < p->eframe_count; i++)
        if (p->eframes[i].entity == ent) return 1;
    return 0;
}

/* Undo everything an expansion wrote into its parent (recover mode:
 * libxml2 discards an entity chunk that failed to parse). Nodes
 * allocated by the frame stay in the pool, unreachable. */
static void dp_entity_frame_rollback(DParser* p, const DPEntityFrame* f) {
    int base = f->base_depth;
    LeptrisElement parent = p->open_stack[base - 1];
    parent->first_child_off = f->parent_first_child_off;
    parent->base.aux = f->parent_aux;
    p->last_child_stack[base - 1] = f->prev_last;
    if (f->prev_last) {
        ((LeptrisTreeNodeHdr*)f->prev_last)->next_sibling_off =
            f->prev_last_next_off;
        if (f->prev_text_valid) {
            LeptrisTextNode* pt = (LeptrisTextNode*)f->prev_last;
            leptris_textnode_set_content_ptr_doc(pt, f->prev_text_ptr,
                                                 (size_t)f->prev_text_len,
                                                 p->doc);
            pt->content_len = f->prev_text_len;
        }
    }
    p->depth = base;
    p->drop_space[base - 1] = f->space_prev;
    p->saw_namespace = f->saw_namespace_prev;
}

/* Push one entity-content frame.
 * Returns 1 pushed, 0 reference dropped (recover: recursion, or not an
 * internal entity), -1 parse failure (strict recursion, limit breach,
 * OOM). */
static int dp_push_entity_frame(DParser* p, char* ref_pos,
                                char* ref_after, const char* name,
                                size_t nlen) {
    DTDEntityDecl* ent = ttdtd_lookup_entity_n(p->dtd, name, nlen);
    if (!ent || ent->type != DTD_ENTITY_INTERNAL || !ent->value) return 0;
    if (dp_frame_has_entity(p, ent)) {
        if (!p->recover) {
            snprintf(p->strict_fail_msg, sizeof(p->strict_fail_msg),
                     "Detected an entity reference loop");
            return -1;
        }
        leptris_diag_emit(&p->doc->parse_diags, &p->doc->parse_diag_count,
                          &p->doc->parse_diag_cap,
                          LEPTRIS_DIAG_MALFORMED_ENTITY_REF, NULL,
                          "Detected an entity reference loop");
        return 0;
    }
    size_t vlen = strlen(ent->value);
    if (vlen > (size_t)-1 - 80) return -1;
    if (p->dtd &&
        !leptris_dtd_limits_charge_frame(p->dtd, p->eframe_count, vlen)) {
        dp_note_entity_limit(p);
        return -1;
    }
    if (!dp_frame_stack_grow(p)) return -1;
    char* fb = (char*)leptris_pool_alloc(p->pool, vlen + 1 + 64);
    if (!fb) return -1;
    if (vlen) memcpy(fb, ent->value, vlen);
    fb[vlen] = '\0';
    memset(fb + vlen + 1, 0, 64);
    int base = p->depth;
    LeptrisElement parent = p->open_stack[base - 1];
    LeptrisNode* prev_last = p->last_child_stack[base - 1];
    DPEntityFrame* f = &p->eframes[p->eframe_count];
    f->pos = ref_after;
    f->end = p->end;
    f->buf = p->buf;
    f->ref_pos = ref_pos;
    f->entity = ent;
    f->base_depth = base;
    f->parent_first_child_off = parent->first_child_off;
    f->parent_aux = parent->base.aux;
    f->prev_last = prev_last;
    f->prev_last_next_off = prev_last
        ? ((LeptrisTreeNodeHdr*)prev_last)->next_sibling_off : 0;
    f->space_prev = p->drop_space[base - 1];
    f->saw_namespace_prev = p->saw_namespace;
    f->prev_text_valid = 0;
    f->prev_text_ptr = NULL;
    f->prev_text_len = 0;
    if (prev_last && prev_last->type == LEPTRIS_NODE_TYPE_TEXT) {
        LeptrisTextNode* pt = (LeptrisTextNode*)prev_last;
        f->prev_text_valid = 1;
        f->prev_text_ptr = leptris_textnode_content(pt);
        f->prev_text_len = pt->content_len;
    }
    p->eframe_count++;
    p->pos = fb;
    p->end = fb + vlen;
    p->buf = fb;
    return 1;
}

/* Pop the top entity-content frame on exhaustion. Returns 0 when the
 * parent input resumes, -1 on a strict-mode imbalance (Entity 'x'
 * failed to parse); recover mode rolls the partial expansion back and
 * resumes. */
static int dp_pop_entity_frame(DParser* p) {
    DPEntityFrame* f = &p->eframes[p->eframe_count - 1];
    if (p->depth != f->base_depth) {
        if (!p->recover) {
            snprintf(p->strict_fail_msg, sizeof(p->strict_fail_msg),
                     "Entity '%s' failed to parse", f->entity->name);
            return -1;
        }
        leptris_diag_emit(&p->doc->parse_diags, &p->doc->parse_diag_count,
                          &p->doc->parse_diag_cap, LEPTRIS_DIAG_RECOVER,
                          NULL, "Entity '%s' failed to parse",
                          f->entity->name);
        dp_entity_frame_rollback(p, f);
    }
    p->eframe_count--;
    p->pos = f->pos;
    p->end = f->end;
    p->buf = f->buf;
    return 0;
}

static int dp_text_amp_malformed(const char* s, size_t len, int xml11) {
    return dp_ref_invalid_msg(s, len, NULL, xml11);
}

/* Internal: parse from a writable, NUL-terminated buffer.
 * owns_buffer: 1 = document frees buf on leptris_document_free,
 *              0 = caller owns buf (in-place mode). */
/* owns_buffer values:
 *   0 — caller owns the buf (in-place parse). Don't free.
 *   1 — legacy value; no caller passes it today (wrappers send 0
 *       or 2).
 *   2 — the input `buf` is const; the parser carves its scratch and
 *       pristine copies from the parse arena (lane-18 round 8) and
 *       never mallocs beside it — pool destroy reclaims them, so
 *       doc_free skips their release.
 */
/* §3.3.2 defaults pass: walk the finished tree; for every default-
 * bearing declaration whose element matches, materialize the value
 * when the element does not carry the attribute. */
/* #2132: encoding helpers defined below the internal — the bounded
 * lane's fused-census gate runs inside the internal. */
static int dp_declares_non_utf8(const char* s, size_t len);
static int dp_utf8_valid(const char* s, size_t len);
/* #2293: the reject's diagnostic (defined with the encoding helpers
 * below the internal). */
static struct leptris_document* dp_fail_invalid_utf8(const char* s,
                                                     size_t len);

static int dp_page_loop_enabled(void);

/* ============================================================================
 * #2352 Phase 2 — Register-promoted page loop (default ON since 1.10.0;
 * LEPTRIS_PAGE_LOOP=0 selects the classic lane for bisection).
 *
 * Runs while depth > 0 inside an arena < 0x70000000 on strict non-RECOVER
 * owned-scratch parses. Keeps pos/end/buf/doc/cur_parent/cur_last/depth and
 * per-kind page cursors in local scalar variables (never address-taken),
 * eliminates memset on element pages, uses direct intra-arena int32 edge
 * offsets, 64-bit SWAR '<' scanning for both ws and content text, leaf
 * element fusion (<name>text</name>), and inline single-attribute tags.
 *
 * Returns:
 *   0 — closed back to depth == 0 or reached end; caller checks p->pos/depth.
 *   1 — cold construct at p->pos (no scratch bytes mutated for it); caller
 *       processes that single token in classic and may re-enter.
 * ============================================================================ */
static LEPTRIS_ALWAYS_INLINE char* dp_pl_find_lt(char* s, char* end,
                                                  int* saw_rb) {
    char* p = s;
    /* #2545: '<' and ']' share ONE masked haszero — (b & 0x9E) == 0x1C
     * holds for both (0x3C & 0x9E == 0x1C, 0x5D & 0x9E == 0x1C) plus
     * the projection's false positives ('=', '\', '|', '}', 0x1C/0x1D).
     * Only the earliest lane matters: a '<' hit is returned (no ']'
     * can precede it — ']' maps to the same code); any other hit
     * (']' or a false positive) sets *saw_rb and the caller bails to
     * the classic lane, which scans the run exactly. One extra AND
     * per 8-byte word instead of a second mask chain. */
    for (int iter = 0; iter < 8; iter++) {
        uint64_t w;
        memcpy(&w, p, 8);
        /* #2298 law: convert to LE lane order at the load so the lowest
         * marked lane is the first hit in memory order. A big-endian
         * borrow chain runs toward EARLIER memory bytes and marks a
         * preceding 0x01 lane — the byte read below rejects it (bails
         * to classic). */
        if (LEPTRIS_HOST_BIG_ENDIAN) w = LEPTRIS_BSWAP64(w);
        uint64_t x =
            (w & 0x9E9E9E9E9E9E9E9EULL) ^ 0x1C1C1C1C1C1C1C1CULL;
        uint64_t m = (x - 0x0101010101010101ULL) & ~x & 0x8080808080808080ULL;
        if (m) {
            char* hit = p + (LEPTRIS_CTZ64(m) >> 3);
            /* The zeroed slack makes *hit readable even when hit
             * reaches past end (never the '<' byte, so the common
             * return needs only the one compare). */
            if (*hit == '<') { *saw_rb = 0; return hit; }
            if (hit >= end) { *saw_rb = 0; return end; }
            *saw_rb = 1;
            return hit;
        }
        p += 8;
        if (DP_UNLIKELY(p >= end)) { *saw_rb = 0; return end; }
    }
    int a = 0, c = 0, rb2 = 0;
    ptrdiff_t off = leptris_text_scan_run_pristine(
        p, (size_t)(end - p), '<', &a, &c, &rb2);
    *saw_rb = rb2;
    return off >= 0 ? p + off : end;
}

static LEPTRIS_ALWAYS_INLINE char* dp_pl_find_lt_guarded(char* s, char* end,
                                                         int* saw_special) {
    char* p = s;
    for (int iter = 0; iter < 8; iter++) {
        uint64_t w;
        memcpy(&w, p, 8);
        if (LEPTRIS_HOST_BIG_ENDIAN) w = LEPTRIS_BSWAP64(w);
        /* #2545: '<' and ']' share one masked haszero (see
         * dp_pl_find_lt); a non-'<' hit — '&', '\r', ']' or a
         * projection false positive — bails to the classic lane, which
         * scans the run exactly. */
        uint64_t x1 =
            (w & 0x9E9E9E9E9E9E9E9EULL) ^ 0x1C1C1C1C1C1C1C1CULL;
        uint64_t x2 = w ^ 0x2626262626262626ULL; /* '&' */
        uint64_t x3 = w ^ 0x0D0D0D0D0D0D0D0DULL; /* '\r' */
        uint64_t m = (((x1 - 0x0101010101010101ULL) & ~x1) |
                      ((x2 - 0x0101010101010101ULL) & ~x2) |
                      ((x3 - 0x0101010101010101ULL) & ~x3)) &
                     0x8080808080808080ULL;
        if (m) {
            char* hit = p + (LEPTRIS_CTZ64(m) >> 3);
            if (*hit == '<') return hit;
            if (hit >= end) return end;
            *saw_special = 1;
            return hit;
        }
        p += 8;
        if (DP_UNLIKELY(p >= end)) return end;
    }
    *saw_special = 1;
    return p;
}

static LEPTRIS_ALWAYS_INLINE int dp_pl_name_eq(const char* a, const char* b,
                                               size_t len) {
    if (len <= 8) {
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
        uint64_t mask = (len == 8) ? ~(uint64_t)0
                                   : (~(uint64_t)0 << (64 - len * 8));
#else
        uint64_t mask = (len == 8) ? ~(uint64_t)0 : ((1ull << (len * 8)) - 1);
#endif
        uint64_t wa, wb;
        memcpy(&wa, a, 8);
        memcpy(&wb, b, 8);
        return ((wa ^ wb) & mask) == 0;
    }
    if (len <= 16) {
        size_t hi = len - 8;
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
        uint64_t hmask = (hi == 8) ? ~(uint64_t)0
                                   : (~(uint64_t)0 << (64 - hi * 8));
#else
        uint64_t hmask = (hi == 8) ? ~(uint64_t)0 : ((1ull << (hi * 8)) - 1);
#endif
        uint64_t a0, a1, b0, b1;
        memcpy(&a0, a, 8);
        memcpy(&a1, a + 8, 8);
        memcpy(&b0, b, 8);
        memcpy(&b1, b + 8, 8);
        return a0 == b0 && ((a1 ^ b1) & hmask) == 0;
    }
    return memcmp(a, b, len) == 0;
}

/* Page-loop edge stores: every pointer (node page slot, scratch, doc)
 * lies inside the single arena span, and dp_page_loop only runs while
 * arena->size < 0x70000000 (< INT32_MAX), so the self-relative int32
 * delta cannot overflow. The general encoder's two-compare range probe
 * was ~4.6% of the small-doc parse (one per node edge); skip it here.
 * Callers pass non-NULL endpoints (a NULL target still encodes 0
 * through the general encoder where nullability is possible). */
static LEPTRIS_ALWAYS_INLINE int32_t dp_pl_edge(const void* base,
                                                const void* target) {
    return (int32_t)((const char*)target - (const char*)base);
}

static LEPTRIS_ALWAYS_INLINE void dp_pl_init_text(
    LeptrisTextNode* LEPTRIS_RESTRICT tn,
    LeptrisElement LEPTRIS_RESTRICT parent,
    const char* content, size_t clen, uint32_t line_off,
    struct leptris_document* doc) {
    tn->base.type = LEPTRIS_NODE_TYPE_TEXT;
    tn->base.frozen = 1;
    tn->base.raw = 0;
    tn->base.eflags = 0;
    tn->base.aux = 0;
    tn->base.line = line_off;
    tn->parent_off = dp_pl_edge(tn, parent);
    tn->next_sibling_off = 0;
    if (DP_UNLIKELY(clen == 0))
        tn->content_off = LEPTRIS_COMPACT_INT32_EMPTY;
    else
        tn->content_off = dp_pl_edge(tn, content);
    tn->content_len = (uint32_t)clen;
    tn->owner_doc_off = dp_pl_edge(tn, doc);
}

static LEPTRIS_ALWAYS_INLINE void dp_pl_init_elem(
    struct leptris_element* LEPTRIS_RESTRICT elem,
    LeptrisElement LEPTRIS_RESTRICT parent,
    const char* name_start, size_t name_len, uint32_t line_off,
    struct leptris_document* doc) {
    (void)doc;
    elem->base.type = LEPTRIS_NODE_TYPE_ELEMENT;
    elem->base.frozen = 1;
    elem->base.raw = 0;
    elem->base.eflags = 0;
    elem->base.aux = 0;
    elem->base.line = line_off;
    elem->parent_off = dp_pl_edge(elem, parent);
    elem->next_sibling_off = 0;
    elem->first_child_off = 0;
    elem->first_attribute_off = 0;
    elem->name_off = dp_pl_edge(elem, name_start);
    elem->ns_cache_off = 0;
    elem->name_hash = 0;
    elem->attr_count = 0;
    elem->name_len = (name_len > 254) ? 0xFF : (uint8_t)name_len;
}

static LEPTRIS_NOINLINE int dp_pl_multi_attr(DParser* p, LeptrisElement elem,
                                             char* name_end) {
    p->pos = name_end;
    int sc = dp_parse_attrs(p, elem);
    if (DP_UNLIKELY(p->pool->first_big_alloc != NULL)) {
        p->attr_cursor = p->attr_end = NULL;
        p->nsc_cursor = p->nsc_end = NULL;
        p->raw_cursor = p->raw_end = NULL;
    }
    return sc;
}

static LEPTRIS_NOINLINE LEPTRIS_HOT int dp_page_loop(
    DParser* p, LeptrisArena* arena, int doc_no_amp, int doc_no_cr,
    int ho_pos_record, int ho_max_depth) {
    char* pos = p->pos;
    char* const end = p->end;
    char* const buf = p->buf;
    struct leptris_document* const doc = p->doc;
    const unsigned char* const ct = leptris_chartype_table;

    struct leptris_element* elem_cur = p->raw_elem_cursor;
    struct leptris_element* elem_end = p->raw_elem_end;
    LeptrisTextNode* text_cur = p->text_cursor;
    LeptrisTextNode* text_end = p->text_end;
    struct leptris_attribute* attr_cur = p->attr_cursor;
    struct leptris_attribute* attr_end = p->attr_end;
    struct leptris_ns_cache* nsc_cur = p->nsc_cursor;
    struct leptris_ns_cache* nsc_end = p->nsc_end;
    struct leptris_raw_attr* raw_cur = p->raw_cursor;
    struct leptris_raw_attr* raw_end = p->raw_end;

    size_t elem_count = p->elem_count;
    size_t attr_count = p->attr_count;

    LeptrisElement* const open_stack = p->open_stack;
    LeptrisNode** const last_stack = p->last_child_stack;
    int* const pos_stack = p->pos_slot_stack;
    int depth = p->depth;
    LeptrisElement cur_parent = open_stack[depth - 1];
    LeptrisNode* cur_last = last_stack[depth - 1];
    const int fast_text = doc_no_amp && doc_no_cr;
    int multi_attr_seen = 0;
    int rc = 0;
    /* #2473: the sub-KB class refills every per-kind page at the tiny
     * slot count (a 1 KB document holds at most ~250 nodes of a kind),
     * and mints ns-cache / raw-attr chunks at the tiny entry count. */
    const size_t elem_refill_cap =
        p->tiny_pages ? DP_TINY_PAGE_SLOTS : DP_ELEM_PAGE_CAP;
    const size_t text_refill_cap =
        p->tiny_pages ? DP_TINY_PAGE_SLOTS : DP_TEXT_PAGE_CAP;
    const size_t attr_refill_cap =
        p->tiny_pages ? DP_TINY_PAGE_SLOTS : DP_ATTR_PAGE_CAP;
    const size_t raw_chunk = p->tiny_pages ? DP_TINY_RAW_CHUNK : 128u;

    /* #2604: dp_pl_edge (unchecked intra-arena edges) is only sound
     * while every pointer an edge derives from sits inside the primary
     * arena span. A document whose sizing estimate overflowed into the
     * pool's grow chain / big-alloc lane (doc, scratch, or an
     * already-open classic-lane ancestor outside the arena) may place
     * endpoints >2 GB apart on ASLR layouts where the general encoder
     * would spill to the overflow table — hand such parses to the
     * classic lane (returns 1, no mutation yet). */
    {
        const char* abase = arena->base;
        const char* aend = abase + arena->size;
        int safe = ((const char*)doc >= abase &&
                    (const char*)doc < aend &&
                    buf >= abase && buf < aend);
        for (int i = 0; safe && i < depth; i++) {
            if ((const char*)open_stack[i] < abase ||
                (const char*)open_stack[i] >= aend)
                safe = 0;
        }
        if (safe && cur_last &&
            ((const char*)cur_last < abase ||
             (const char*)cur_last >= aend))
            safe = 0;
        /* #2604 follow-up: the per-kind page cursors inherited from
         * the classic lane — and any pool grow-chain / big-alloc spill
         * — are allocated through leptris_pool_alloc, which extends
         * the sized arena via separate grow chunks / tracked blocks
         * (macOS places those zones >2 GB away). Endpoints there break
         * dp_pl_edge's int32 delta contract, so fall back whenever any
         * inherited cursor or pool spill lies outside the arena span. */
        if (safe && (p->pool->arena_grow_head != NULL ||
                     p->pool->first_big_alloc != NULL))
            safe = 0;
        if (safe) {
            const void* cursors[5] = {
                (const void*)p->raw_elem_cursor,
                (const void*)p->text_cursor,
                (const void*)p->attr_cursor,
                (const void*)p->nsc_cursor,
                (const void*)p->raw_cursor,
            };
            for (int i = 0; safe && i < 5; i++) {
                if (cursors[i] &&
                    ((const char*)cursors[i] < abase ||
                     (const char*)cursors[i] >= aend))
                    safe = 0;
            }
        }
        if (!safe) return 1;
    }

    while (pos < end) {
        if (*pos != '<') {
            /* #2544: a text run following a text child (entity-frame
             * expansion splits runs and the classic lane coalesces)
             * must go through the classic path's merge helper. */
            if (DP_UNLIKELY(cur_last &&
                            ((LeptrisNode*)cur_last)->type ==
                                LEPTRIS_NODE_TYPE_TEXT)) {
                rc = 1;
                goto sync_exit;
            }
            char* text_start = pos;
            char* lt;
            int rb = 0;
            if (fast_text) {
                lt = dp_pl_find_lt(pos, end, &rb);
            } else {
                int spec = 0;
                lt = dp_pl_find_lt_guarded(pos, end, &spec);
                if (DP_UNLIKELY(spec)) { rc = 1; goto sync_exit; }
            }
            /* #2545: a literal ']' before the run's '<' — the classic
             * lane owns the ']]>' WFC verdict (only it knows the run
             * bounds and the fail path); bail before mutating anything. */
            if (DP_UNLIKELY(rb)) { rc = 1; goto sync_exit; }
            size_t tlen = (size_t)(lt - text_start);
            if (DP_LIKELY(tlen > 0)) {
                LeptrisTextNode* tn = text_cur;
                if (DP_UNLIKELY(tn >= text_end)) {
                    size_t cap = p->text_page_cap;
                    p->text_page_cap = text_refill_cap;
                    tn = (LeptrisTextNode*)leptris_arena_alloc(
                        arena, cap * sizeof(LeptrisTextNode));
                    if (DP_UNLIKELY(!tn)) { rc = 1; goto sync_exit; }
                    text_end = tn + cap;
                }
                text_cur = tn + 1;
                dp_pl_init_text(tn, cur_parent, text_start, tlen,
                                (uint32_t)(text_start - buf) + 1u, doc);
                if (cur_last) {
                    int32_t* sib_f =
                        &((LeptrisTreeNodeHdr*)cur_last)->next_sibling_off;
                    *sib_f = dp_pl_edge(cur_last, tn);
                } else {
                    cur_parent->first_child_off = dp_pl_edge(cur_parent, tn);
                }
                cur_last = (LeptrisNode*)tn;
            }
            pos = lt;
            continue;
        }

        if (DP_UNLIKELY(end - pos < 2)) { rc = 1; goto sync_exit; }
        char next = pos[1];

        if (next == '/') {
            LeptrisElement open = cur_parent;
            uint8_t olen8 = open->name_len;
            if (DP_UNLIKELY(olen8 == 0xFF)) { rc = 1; goto sync_exit; }
            struct leptris_ns_cache* open_nc = elem_get_ns_cache_doc(open, doc);
            if (DP_UNLIKELY(open_nc != NULL)) {
                if (open_nc->prefix != NULL) { rc = 1; goto sync_exit; }
                if (open_nc->declarations != NULL) { rc = 1; goto sync_exit; }
            }
            int32_t noff = open->name_off;
            if (DP_UNLIKELY(noff == 0 ||
                            noff == LEPTRIS_INT32_OVERFLOW_SENTINEL_H)) {
                rc = 1;
                goto sync_exit;
            }
            size_t olen = (size_t)olen8;
            const char* oname = (const char*)open + (ptrdiff_t)noff;
            if (DP_UNLIKELY(pos + 2 + olen >= end ||
                            pos[2 + olen] != '>' ||
                            !dp_pl_name_eq(oname, pos + 2, olen))) {
                rc = 1;
                goto sync_exit;
            }
            *pos = '\0';
            pos += 3 + olen;
            if (ho_pos_record) {
                dp_pos_close_at(doc, pos_stack[depth - 1],
                                (uint32_t)(pos - buf));
            }
            depth--;
            last_stack[depth] = NULL;
            if (DP_UNLIKELY(depth == 0)) { rc = 0; goto sync_exit; }
            cur_parent = open_stack[depth - 1];
            cur_last = last_stack[depth - 1];
            continue;
        }

        if (DP_LIKELY(ct[(unsigned char)next] & CT_NAME_START)) {
            char* tag_lt = pos;
            char* name_start = pos + 1;
            unsigned delim;
            char* name_end = dp_scan_name_end(name_start, &delim);
            size_t name_len = (size_t)(name_end - name_start);
            size_t pfx_len = 0;
            if (DP_UNLIKELY(dp_qname_split(name_start, name_len, &pfx_len, 1))) {
                rc = 1;
                goto sync_exit;
            }

            if (DP_LIKELY(delim & CT_ATTR_GT)) {
                if (DP_UNLIKELY(depth >= ho_max_depth)) { rc = 1; goto sync_exit; }
                struct leptris_element* elem = elem_cur;
                if (DP_UNLIKELY(elem >= elem_end)) {
                    size_t cap = p->elem_page_cap;
                    p->elem_page_cap = elem_refill_cap;
                    elem = (struct leptris_element*)leptris_arena_alloc(
                        arena, cap * sizeof(struct leptris_element));
                    if (DP_UNLIKELY(!elem)) { rc = 1; goto sync_exit; }
                    elem_end = elem + cap;
                }
                elem_cur = elem + 1;
                elem_count++;

                char* after_gt = name_end + 1;
                uint32_t ste = (uint32_t)(after_gt - buf);
                *tag_lt = '\0';
                *name_end = '\0';

                dp_pl_init_elem(elem, cur_parent, name_start, name_len,
                                (uint32_t)(tag_lt - buf) + 1u, doc);
                if (cur_last) {
                    int32_t* sib_f =
                        &((LeptrisTreeNodeHdr*)cur_last)->next_sibling_off;
                    *sib_f = dp_pl_edge(cur_last, elem);
                } else {
                    cur_parent->first_child_off = dp_pl_edge(cur_parent, elem);
                }
                cur_last = (LeptrisNode*)elem;
                elem_child_count_inc(cur_parent);

                if (fast_text && after_gt < end) {
                    if (*after_gt != '<') {
                        int rb = 0;
                        char* lt = dp_pl_find_lt(after_gt, end, &rb);
                        /* #2545: a literal ']' in the fused leaf's text
                         * — push the element and hand the text run to
                         * the classic lane (same sync as the OOM bail
                         * below), which owns the ']]>' verdict. */
                        if (DP_UNLIKELY(rb)) {
                            last_stack[depth - 1] = cur_last;
                            open_stack[depth] = elem;
                            if (ho_pos_record)
                                pos_stack[depth] = dp_pos_record(doc, elem, ste, 0u);
                            cur_parent = elem;
                            cur_last = NULL;
                            depth++;
                            pos = after_gt;
                            rc = 1;
                            goto sync_exit;
                        }
                        LeptrisTextNode* tn = text_cur;
                        if (DP_UNLIKELY(tn >= text_end)) {
                            size_t cap = p->text_page_cap;
                            p->text_page_cap = text_refill_cap;
                            tn = (LeptrisTextNode*)leptris_arena_alloc(
                                arena, cap * sizeof(LeptrisTextNode));
                            if (DP_UNLIKELY(!tn)) {
                                last_stack[depth - 1] = cur_last;
                                open_stack[depth] = elem;
                                if (ho_pos_record)
                                    pos_stack[depth] = dp_pos_record(doc, elem, ste, 0u);
                                cur_parent = elem;
                                cur_last = NULL;
                                depth++;
                                pos = after_gt;
                                rc = 1;
                                goto sync_exit;
                            }
                            text_end = tn + cap;
                        }
                        text_cur = tn + 1;
                        dp_pl_init_text(tn, elem, after_gt,
                                        (size_t)(lt - after_gt),
                                        (uint32_t)(after_gt - buf) + 1u, doc);
                        elem->first_child_off = dp_pl_edge(elem, tn);

                        if (DP_LIKELY(lt < end && lt[1] == '/' &&
                                      (size_t)(end - lt) >= name_len + 3 &&
                                      lt[2 + name_len] == '>' &&
                                      dp_pl_name_eq(name_start, lt + 2,
                                                    name_len))) {
                            *lt = '\0';
                            pos = lt + 3 + name_len;
                            if (ho_pos_record)
                                dp_pos_record(doc, elem, ste,
                                              (uint32_t)(pos - buf));
                            continue;
                        }
                        /* Container followed by leading text/whitespace:
                         * push elem with tn already wired, resume at lt. */
                        last_stack[depth - 1] = cur_last;
                        open_stack[depth] = elem;
                        if (ho_pos_record)
                            pos_stack[depth] = dp_pos_record(doc, elem, ste, 0u);
                        cur_parent = elem;
                        cur_last = (LeptrisNode*)tn;
                        depth++;
                        pos = lt;
                        continue;
                    }
                    if (after_gt + 2 + name_len < end &&
                        after_gt[1] == '/' &&
                        after_gt[2 + name_len] == '>' &&
                        dp_pl_name_eq(name_start, after_gt + 2, name_len)) {
                        *after_gt = '\0';
                        pos = after_gt + 3 + name_len;
                        if (ho_pos_record)
                            dp_pos_record(doc, elem, ste, (uint32_t)(pos - buf));
                        continue;
                    }
                }

                last_stack[depth - 1] = cur_last;
                open_stack[depth] = elem;
                if (ho_pos_record)
                    pos_stack[depth] = dp_pos_record(doc, elem, ste, 0u);
                cur_parent = elem;
                cur_last = NULL;
                depth++;
                pos = after_gt;
                continue;
            }

            if (delim & CT_ATTR_SLASH) {
                if (DP_UNLIKELY(name_end[1] != '>')) { rc = 1; goto sync_exit; }
                struct leptris_element* elem = elem_cur;
                if (DP_UNLIKELY(elem >= elem_end)) {
                    size_t cap = p->elem_page_cap;
                    p->elem_page_cap = elem_refill_cap;
                    elem = (struct leptris_element*)leptris_arena_alloc(
                        arena, cap * sizeof(struct leptris_element));
                    if (DP_UNLIKELY(!elem)) { rc = 1; goto sync_exit; }
                    elem_end = elem + cap;
                }
                elem_cur = elem + 1;
                elem_count++;

                *tag_lt = '\0';
                *name_end = '\0';
                dp_pl_init_elem(elem, cur_parent, name_start, name_len,
                                (uint32_t)(tag_lt - buf) + 1u, doc);
                if (cur_last) {
                    int32_t* sib_f =
                        &((LeptrisTreeNodeHdr*)cur_last)->next_sibling_off;
                    *sib_f = dp_pl_edge(cur_last, elem);
                } else {
                    cur_parent->first_child_off = dp_pl_edge(cur_parent, elem);
                }
                cur_last = (LeptrisNode*)elem;
                elem_child_count_inc(cur_parent);
                pos = name_end + 2;
                if (ho_pos_record) {
                    uint32_t ste = (uint32_t)(pos - buf);
                    dp_pos_record(doc, elem, ste, ste);
                }
                continue;
            }

            /* Attribute-bearing element: inline single clean attribute
             * (<user id="123"> or <item id="123"/>), else delegate to
             * dp_parse_attrs in place without leaving dp_page_loop. */
            if (DP_LIKELY(delim & CT_WS)) {
                if (DP_UNLIKELY(multi_attr_seen)) goto multi_attr;
                char* a0 = name_end + 1;
                while (*a0 == ' ') a0++;
                unsigned ak = ct[(unsigned char)*a0];
                if (DP_UNLIKELY(!(ak & CT_NAME_START)))
                    goto multi_attr;
                char* s = a0;
                for (;;) {
                    if (DP_UNLIKELY(*s == ':')) goto multi_attr;
                    s++;
                    ak = ct[(unsigned char)*s];
                    if (!(ak & DP_CT_NAME_CHAR)) break;
                }
                if (DP_UNLIKELY(!(ak & CT_ATTR_EQ))) goto multi_attr;
                size_t anlen = (size_t)(s - a0);
                if (DP_UNLIKELY(anlen >= 5 && a0[0] == 'x' && a0[1] == 'm' &&
                                a0[2] == 'l' && a0[3] == 'n' && a0[4] == 's'))
                    goto multi_attr;
                char q = s[1];
                if (DP_UNLIKELY(q != '"' && q != '\'')) goto multi_attr;
                const unsigned char* vtab = dp_val_stop[(unsigned char)q & 1];
                char* v0 = s + 2;
                char* v = v0;
                while (!vtab[(unsigned char)*v]) v++;
                if (DP_UNLIKELY(vtab[(unsigned char)*v] != 1)) goto multi_attr;
                int single_sc = 0;
                if (v[1] == '>') {
                    single_sc = 0;
                } else if (v[1] == '/' && v[2] == '>') {
                    single_sc = 1;
                } else {
                    goto multi_attr;
                }
                if (DP_UNLIKELY(!single_sc && depth >= ho_max_depth)) {
                    rc = 1;
                    goto sync_exit;
                }

                /* Ensure the element/attribute/raw arena slots before
                 * mutating any scratch byte. #2536: this branch is
                 * provably namespace-free (the element name and the
                 * attribute name were both colon-checked above, and
                 * the xmlns prefilter bailed to multi_attr), so the
                 * journal head rides ns_cache_off tagged — no ns_cache
                 * slot is carved for it. */
                if (DP_UNLIKELY(elem_cur >= elem_end)) {
                    size_t cap = p->elem_page_cap;
                    p->elem_page_cap = elem_refill_cap;
                    struct leptris_element* blk =
                        (struct leptris_element*)leptris_arena_alloc(
                            arena, cap * sizeof(struct leptris_element));
                    if (DP_UNLIKELY(!blk)) { rc = 1; goto sync_exit; }
                    elem_cur = blk;
                    elem_end = blk + cap;
                }
                if (DP_UNLIKELY(attr_cur >= attr_end)) {
                    size_t cap = p->attr_page_cap;
                    p->attr_page_cap = attr_refill_cap;
                    struct leptris_attribute* blk =
                        (struct leptris_attribute*)leptris_arena_alloc(
                            arena, cap * sizeof(struct leptris_attribute));
                    if (DP_UNLIKELY(!blk)) { rc = 1; goto sync_exit; }
                    attr_cur = blk;
                    attr_end = blk + cap;
                }
                if (DP_UNLIKELY(raw_cur >= raw_end)) {
                    struct leptris_raw_attr* blk =
                        (struct leptris_raw_attr*)leptris_arena_alloc(
                            arena, raw_chunk * sizeof(struct leptris_raw_attr));
                    if (DP_UNLIKELY(!blk)) { rc = 1; goto sync_exit; }
                    raw_cur = blk;
                    raw_end = blk + raw_chunk;
                }

                struct leptris_element* elem = elem_cur++;
                struct leptris_attribute* attr = attr_cur++;
                struct leptris_raw_attr* ra = raw_cur++;
                elem_count++;
                attr_count++;

                *tag_lt = '\0';
                *name_end = '\0';
                *s = '\0';
                *v = '\0';

                attr->name_view.data = a0;
                attr->name_view.length = anlen;
                attr->value.heap.data = v0;
                attr->value.heap.length = (size_t)(v - v0);
                attr->ns_cache_off = 0;
                attr->next_cp = 0;
                attr->name_hash = 0;

                ra->qname = a0;
                ra->value = v0;
                ra->next = NULL;

                dp_pl_init_elem(elem, cur_parent, name_start, name_len,
                                (uint32_t)(tag_lt - buf) + 1u, doc);
                elem->ns_cache_off = dp_pl_edge(
                    elem, (const void*)((uintptr_t)ra |
                                        LEPTRIS_RAW_JOURNAL_TAG));
                elem->first_attribute_off = dp_pl_edge(elem, attr);
                elem->attr_count = 1;

                if (cur_last) {
                    int32_t* sib_f =
                        &((LeptrisTreeNodeHdr*)cur_last)->next_sibling_off;
                    *sib_f = dp_pl_edge(cur_last, elem);
                } else {
                    cur_parent->first_child_off = dp_pl_edge(cur_parent, elem);
                }
                cur_last = (LeptrisNode*)elem;
                elem_child_count_inc(cur_parent);

                if (single_sc) {
                    pos = v + 3;
                    if (ho_pos_record) {
                        uint32_t ste = (uint32_t)(pos - buf);
                        dp_pos_record(doc, elem, ste, ste);
                    }
                    continue;
                }
                pos = v + 2;
                last_stack[depth - 1] = cur_last;
                open_stack[depth] = elem;
                if (ho_pos_record)
                    pos_stack[depth] = dp_pos_record(
                        doc, elem, (uint32_t)(pos - buf), 0u);
                cur_parent = elem;
                cur_last = NULL;
                depth++;
                continue;

            multi_attr:
                multi_attr_seen = 1;
                if (DP_UNLIKELY(elem_cur >= elem_end)) {
                    size_t cap = p->elem_page_cap;
                    p->elem_page_cap = elem_refill_cap;
                    struct leptris_element* blk =
                        (struct leptris_element*)leptris_arena_alloc(
                            arena, cap * sizeof(struct leptris_element));
                    if (DP_UNLIKELY(!blk)) { rc = 1; goto sync_exit; }
                    elem_cur = blk;
                    elem_end = blk + cap;
                }
                {
                    struct leptris_element* elem = elem_cur++;
                    elem_count++;
                    *tag_lt = '\0';
                    dp_pl_init_elem(elem, cur_parent, name_start, name_len,
                                    (uint32_t)(tag_lt - buf) + 1u, doc);
                    p->attr_cursor = attr_cur;
                    p->attr_end = attr_end;
                    p->nsc_cursor = nsc_cur;
                    p->nsc_end = nsc_end;
                    p->raw_cursor = raw_cur;
                    p->raw_end = raw_end;
                    p->attr_count = attr_count;
                    int sc = dp_pl_multi_attr(p, elem, name_end);
                    pos = p->pos;
                    attr_cur = p->attr_cursor;
                    attr_end = p->attr_end;
                    nsc_cur = p->nsc_cursor;
                    nsc_end = p->nsc_end;
                    raw_cur = p->raw_cursor;
                    raw_end = p->raw_end;
                    attr_count = p->attr_count;
                    if (DP_UNLIKELY(sc < 0)) { rc = -1; goto sync_exit; }
                    *name_end = '\0';
                    if (cur_last) {
                        int32_t* sib_f =
                            &((LeptrisTreeNodeHdr*)cur_last)
                                 ->next_sibling_off;
                        *sib_f = dp_pl_edge(cur_last, elem);
                    } else {
                        cur_parent->first_child_off = dp_pl_edge(cur_parent, elem);
                    }
                    cur_last = (LeptrisNode*)elem;
                    elem_child_count_inc(cur_parent);
                    uint32_t ste = (uint32_t)(pos - buf);
                    if (sc) {
                        if (ho_pos_record) dp_pos_record(doc, elem, ste, ste);
                        /* #2604 follow-up: if attribute parsing spilled
                         * the pool past the arena span (grow chain /
                         * big-alloc), this loop's inherited cursors
                         * now live outside [abase, aend) — dp_pl_edge
                         * cannot encode them. Hand the rest to the
                         * classic lane (general encoder). */
                        if (DP_UNLIKELY(p->pool->arena_grow_head != NULL ||
                                        p->pool->first_big_alloc != NULL)) {
                            rc = 1;
                            goto sync_exit;
                        }
                        continue;
                    }
                    if (DP_UNLIKELY(depth >= ho_max_depth)) {
                        rc = -1;
                        goto sync_exit;
                    }
                    last_stack[depth - 1] = cur_last;
                    open_stack[depth] = elem;
                    if (ho_pos_record)
                        pos_stack[depth] = dp_pos_record(doc, elem, ste, 0u);
                    cur_parent = elem;
                    cur_last = NULL;
                    depth++;
                    if (DP_UNLIKELY(p->pool->arena_grow_head != NULL ||
                                    p->pool->first_big_alloc != NULL)) {
                        rc = 1;
                        goto sync_exit;
                    }
                    continue;
                }
            }
        }

        rc = 1;
        goto sync_exit;
    }

sync_exit:
    if (depth > 0) last_stack[depth - 1] = cur_last;
    p->pos = pos;
    p->depth = depth;
    p->raw_elem_cursor = elem_cur;
    p->raw_elem_end = elem_end;
    p->text_cursor = text_cur;
    p->text_end = text_end;
    p->attr_cursor = attr_cur;
    p->attr_end = attr_end;
    p->nsc_cursor = nsc_cur;
    p->nsc_end = nsc_end;
    p->raw_cursor = raw_cur;
    p->raw_end = raw_end;
    p->elem_count = elem_count;
    p->attr_count = attr_count;
    return rc;
}

/* #2459: the LEPTRIS_DEBUG_PARSE memo plus the two values the arena-pin
 * specs read (test_census_copy.cpp). File-scoped, not function-local,
 * for one reason: leptris_dp_env_cache_reset() re-arms the memo, so a
 * spec that sets the env var mid-process is actually recorded (a
 * function-local static would have latched "unset" on the first parse
 * of the run). Nothing here is written on the ambient path — the memo
 * gates both the store and the fprintf, exactly as before. */
static LEPTRIS_THREAD_LOCAL int dp_dbg_parse = -1;
static LEPTRIS_THREAD_LOCAL size_t dp_dbg_arena_cap;
static LEPTRIS_THREAD_LOCAL int dp_dbg_arena_spilled;

/* #2548: close every element still open — the RECOVER EOF contract
 * and the partial-tree salvage path share it. Each implicit close
 * records the UNCLOSED_ELEMENT diagnostic and fills the element's
 * close position. */
static void dp_close_open_elements(DParser* p) {
    while (p->depth > 0) {
        LeptrisElement ce = p->open_stack[p->depth - 1];
        leptris_diag_emit(
            &p->doc->parse_diags, &p->doc->parse_diag_count,
            &p->doc->parse_diag_cap,
            LEPTRIS_DIAG_UNCLOSED_ELEMENT, NULL,
            "Element %s still open at end of document",
            elem_name(ce));
        if (p->line_offsets_ok) {
            dp_pos_close_at(
                p->doc, p->pos_slot_stack[p->depth - 1],
                (uint32_t)(p->pos - p->buf));
        }
        p->depth--;
        p->last_child_stack[p->depth] = NULL;
    }
}

/* #2548: shared success epilogue — commit p->root and the document
 * children chain into doc. Called by the parse loop's clean exit and
 * by the RECOVER partial-tree salvage path. Returns 0, or -1 when a
 * pool meta strdup fails (OOM); the strdups run before any doc/root
 * registration so the fail-path cleanup never leaves a stale root
 * mapping behind. */
static int dp_commit_doc(DParser* p, struct leptris_document* doc,
                         LeptrisMemoryPool* pool, LeptrisArena* arena,
                         int apply_dtd_attrs) {
    /* encoding/xml_version arrive as scratch views (NUL-terminated in
     * the scratch by the declaration scan). The scratch is document-
     * owned and never restored (dp_nul's contract), so the views live
     * exactly as long as the document — point the metadata straight at
     * them instead of copying each value into pool storage (#2604:
     * two strlen + pool_alloc + memcpy per parse for two short fixed
     * strings, ~10% of a small document's parse). The meta_pool_owned
     * bits still mark "not heap" so every release skips the free. */
    if (p->encoding) {
        doc->encoding = p->encoding;
        doc->meta_pool_owned |= 1;
    }
    if (p->version) {
        doc->xml_version = p->version;
        doc->meta_pool_owned |= 2;
    }

    /* 6. Commit to doc. */
    doc->new_dom_root = p->root;
    /* TODO 155 Phase A: attach root→doc mapping so non-root elements
     * can reach the doc via walk + lookup. #2604: the namebp stamp is
     * the authoritative, lock-free resolution for a parse-built root;
     * the locked map entry would only repeat it (falls back to the
     * map itself when the stamp declines). */
    leptris_root_doc_attach_parse_root(p->root, doc);
    /* Tree is eagerly built — no FlatDoc, no lazy promote. */
    doc->doc_children_head = p->dc_head;
    doc->doc_children_tail = p->dc_tail;
    if (!p->root_chained && p->root) {
        LeptrisNode* rn = (LeptrisNode*)p->root;
        if (doc->doc_children_tail)
            leptris_node_set_next_sibling(
                (LeptrisNode*)doc->doc_children_tail, rn);
        else
            doc->doc_children_head = rn;
        doc->doc_children_tail = rn;
    }
    /* Trim trailing whitespace-only TEXT off the chain (AFTER the
     * root splice): libxml2 drops document-tail whitespace (bug-83
     * regression guard); inter-markup nodes keep their position
     * (bug-195). */
    {
        LeptrisNode* last_mark = NULL;
        for (LeptrisNode* c = doc->doc_children_head; c;
             c = leptris_node_get_next_sibling(c)) {
            if (c->type != LEPTRIS_NODE_TYPE_TEXT) last_mark = c;
        }
        if (last_mark) {
            leptris_node_set_next_sibling(last_mark, NULL);
            doc->doc_children_tail = last_mark;
        } else {
            doc->doc_children_head = NULL;
            doc->doc_children_tail = NULL;
        }
    }
    doc->has_namespaces = p->saw_namespace;
    doc->dtd = p->dtd;  /* NULL when no DOCTYPE internal subset */

    /* XML 1.0 §3.3.2: ATTLIST default values materialize on elements
     * that don't carry the attribute (a post-parse pass — the hot
     * parse loop stays untouched; DTD-less documents never enter).
     * First-declaration-wins keeps re-declared attributes stable.
     * OPT-IN via LEPTRIS_PARSE_DTDATTR (#606): the libxml2
     * XML_PARSE_DTDATTR default — without it a non-validating parse
     * leaves defaulted attributes out (W3C C14N ex 3.3 parity). */
    if (apply_dtd_attrs)
        leptris_dtd_apply_attribute_defaults(doc);
    doc->had_declaration = p->had_declaration;
    doc->standalone = p->standalone;

    /* 7. Freeze tree (match legacy parser behavior).
     *
     * TODO 187: the tree walk is GONE — every node is created with
     * frozen=1 above (elements, text, comments, CDATA, PIs). The
     * walk cost ~11% of parse on element-heavy documents (sample
     * profile: leptris_node_freeze + sibling/offset decoders). The
     * public leptris_document_freeze API still walks on demand. */

    {
        if (dp_dbg_parse < 0)
            dp_dbg_parse = getenv("LEPTRIS_DEBUG_PARSE") != NULL;
        if (dp_dbg_parse) {
            dp_dbg_arena_cap = arena->size;
            dp_dbg_arena_spilled = (arena->failed != 0);
            fprintf(stderr, "dp ok: arena_used=%zu arena_cap=%zu elem_idx=%zu attr_idx=%zu\n",
                    arena->used, arena->size, p->elem_count, p->attr_count);
        }
    }

    /* #1125: materialize the borrowed NUL-terminated strings into
     * pool storage, then restore every parser NUL — doc->xml_buffer
     * ends the parse byte-identical to the input. (Runs after the
     * encoding/version strdups above, which read the buffer.) */

    return 0;
}

static LEPTRIS_HOT struct leptris_document* direct_parse_internal(char* buf, size_t len,
                                                      unsigned skip_flags,
                                                     int owns_buffer,
                                                     int drop_ws_text,
                                                     int apply_dtd_attrs,
                                                     int keep_entity_refs,
                                                     int recover,
                                                     int allow_huge_expansion,
                                                     int reject_doctype,
                                                     size_t lt_count_in,
                                                     size_t dq_count_in,
                                                     size_t sq_count_in,
                                                     size_t amp_count_in,
                                                     size_t valws_count_in,
                                                     int census_in_copy) {

    /* 2. Create arena-backed pool (TODO 183 Phase 3).
     *
     * Content-derived sizing: one cheap pre-scan counts '<' (an upper
     * bound on tags — close tags and '<' in text only over-count, which
     * over-allocates in the safe direction) and quote characters (each
     * attribute value contributes exactly 2, single- or double-quoted).
     * This sizes the element and attribute blocks to the document's
     * actual shape instead of a fixed len/10 heuristic — the K=100
     * many-attrs case (884 bytes/element) no longer over-allocates
     * attrs 5×, and text-heavy docs reserve room the old est missed.
     *
     * One arena replaces the old "single 4 MB-capped first pool page"
     * trick (#261): there is no page cap, so the bulk elem+attr block
     * and every text/string/mutation allocation share one contiguous
     * span. Exhaustion is a hard NULL → parse fails cleanly (pugixml
     * semantics) instead of scattering a second page megabytes away.
     *
     * Slack: len covers all text/name/value copies (they're substrings
     * of the document), plus len/2 mutation headroom (post-parse
     * append/set calls allocate from the same arena). */
    /* #1125 scratch design: the scanner NUL-terminates in place, so
     * it runs on a scratch COPY (+64 zeroed probe slack past the
     * sentinel — probe windows may read up to 48 bytes past p->end;
     * zeros stop them, NUL matching neither quote nor '&'), while
     * doc->xml_buffer keeps a pristine copy, byte-identical to the
     * input by construction. Views point into the scratch and live
     * for the document's lifetime.
     *
     * Lane-18 round 8 (malloc consolidation): both copies are
     * carved from the parse arena itself (bump-allocated ahead of
     * the element block) instead of separate retained-buffer
     * mallocs — two fewer malloc/free pairs per document, and the
     * arena already dies with the pool, so there is no release
     * bookkeeping on any path. The count pass runs plain over the
     * caller's buffer; the copy then reads it warm from L1. */
    char* pristine;
    int const_input = (owns_buffer == 2);   /* needs a pristine carve */
    /* Counts arrive precomputed by the entry (the count3_high fused
     * pre-scan doubles as the UTF-8 fast gate there — #1842).
     * census_in_copy (#2132): the entry skipped the standalone
     * pre-scan and passed LEN-DERIVED BOUNDS instead — lt/quote are
     * upper bounds the growth chain covers, each keyed on a legal
     * density: an element costs ≥ 4 input bytes (`<a/>`) on the strict
     * lane and ≥ 3 under RECOVER (a bare `<a>` fragment is a document
     * there), and every attribute costs ≥ 4 (`a=''`, two quotes
     * inside). The amp/valws inputs are the conservative "present"
     * assumption until the fused census below refines them from the
     * scratch copy. */
    size_t lt_count = lt_count_in, dq_count = dq_count_in,
           sq_count = sq_count_in;
    /* Track D: '&' and literal tab/LF/CR are the ONLY sources of
     * content copies at parse time (entity expansion, §3.3.3
     * attribute-value normalization). A document carrying neither
     * copies nothing — the len-sized copy reservation below drops
     * to zero for that class (machine-generated single-line XML,
     * the serialbench/bench shapes), taking arena_size from
     * ~3x len to ~2x len. Any '&' or any of the three whitespace
     * bytes keeps the full worst-case bound: tab/newline/CR
     * structural use (pretty-printed docs) conservatively re-arms
     * it, and CR-only line endings keep it armed. */
    int has_copy_sources = (amp_count_in != 0 || valws_count_in != 0);
    /* leptris#2033 round 2: the census proved zero '&' and zero
     * tab/LF/CR in the whole buffer — text runs cannot carry the
     * f1/f2 flags, so the term-only kernel drops the accumulator
     * chains. The entity/CR branches downstream are unreachable on
     * this class by the same census. The bounded lane starts this
     * at 0 and lets the fused census arm it. */
    int pristine_text = (amp_count_in == 0 && valws_count_in == 0);
    /* #2279 wave 3: the amp-free verdict on its own. A document with no
     * '&' anywhere (machine-generated data, the serialbench users shape)
     * has saw_amp == 0 for every content run by census, so the inline
     * content-run probe (dp_text_probe32) only has to guard CR — the
     * '&' half of the dispatched kernel's work is dead on this class. */
    int doc_no_amp = (amp_count_in == 0);
    int doc_no_cr = (valws_count_in == 0);
    /* Track D A3d: the pristine copy exists so doc->xml_buffer stays
     * byte-identical to the input — the lazy line table (#223)
     * counts '\n' against it, and dp_nul may clobber a newline that
     * TERMINATES a name or value. A document with NO literal
     * tab/LF/CR (valws census == 0) has no newlines to lose and no
     * line breaks to resolve: the scratch itself answers every line
     * query (line 1 everywhere), so the carve + full-buffer memcpy
     * drop for that class. doc->encoding/xml_version are scratch
     * views (dp_commit_doc, #2604), not copies of xml_buffer, so
     * nothing else reads the pristine copy. */
    int can_skip_pristine = (valws_count_in == 0);
    /* #2132: fused-copy census verdicts (bounded lane only). */
    int census_saw_high = 0;
    int census_amp = 0, census_valws = 0;
    pristine = buf;   /* owns_buffer == 0: caller's buffer — never
                       * written, never freed. const_input overwrites
                       * this below with the arena-carved copy. */
    size_t quote_count = dq_count + sq_count;
    size_t est_elems = lt_count + 8;
    size_t elem_bytes = est_elems * sizeof(struct leptris_element);
    /* #2459: the tiny class gets its first per-kind pages and its
     * mutation slack sized for the sub-KB document it is; the
     * bounded-census lane additionally sizes MARKUP from the legal
     * density bounds above (the exact-count lane already holds the
     * document's real counts, so its reservations stay put). */
    int tiny_doc = (len <= DP_TINY_DOC_MAX);
    int tiny_bounded = (census_in_copy && tiny_doc);
    size_t attr_est;
    if (census_in_copy) {
        /* The bounded lane's quote bound is len, so a text run full of
         * quote marks reserves attribute slots for a document that has
         * none — the 281-byte config shape reserved 204 slots and 204
         * raw-attr records for zero attributes. No attribute can beat
         * the 4-byte density bound however many quotes sit in text, so
         * the smaller of the two is still an upper bound. The margin
         * above it shrinks with the class: the bound is exact, and a
         * sub-KB document can hold at most 256 attributes in total. */
        size_t by_quotes = quote_count / 2;
        size_t by_density = len / 4;
        attr_est = (by_quotes < by_density ? by_quotes : by_density) +
                   (tiny_doc ? 16u : 64u);
    } else {
        attr_est = quote_count / 2 + 64;
    }
    size_t attr_bytes = attr_est * sizeof(struct leptris_attribute);
    size_t cpi_stride =
        sizeof(LeptrisPINode) > sizeof(LeptrisCommentNode)
            ? sizeof(LeptrisPINode) : sizeof(LeptrisCommentNode);
    if (cpi_stride < sizeof(LeptrisCDATANode)) cpi_stride = sizeof(LeptrisCDATANode);
    cpi_stride = (cpi_stride + 7u) & ~(size_t)7u;
    size_t elem_page_cap = est_elems < DP_ELEM_PAGE_CAP ? est_elems : DP_ELEM_PAGE_CAP;
    if (elem_page_cap < 8u) elem_page_cap = 8u;
    size_t text_page_cap = lt_count < DP_TEXT_PAGE_CAP ? lt_count : DP_TEXT_PAGE_CAP;
    if (text_page_cap < 8u) text_page_cap = 8u;
    size_t attr_page_cap = attr_est < DP_ATTR_PAGE_CAP ? attr_est : DP_ATTR_PAGE_CAP;
    if (attr_page_cap < 8u) attr_page_cap = 8u;
    /* #2459: the bounded lane's bounds are worst-case counts — a sub-KB
     * document would zero a ~100-slot element page, a ~128-slot attribute
     * page and a ~100-slot text page for a handful of real nodes. Size
     * all three first pages down; a denser document refills once at the
     * steady DP_*_PAGE_CAP (dp_*_refill), which is a bump, not a malloc.
     * Total slot reservations (elem_bytes/attr_bytes/node_overhead) are
     * untouched — only the carve granularity changes. */
    if (tiny_bounded) {
        if (elem_page_cap > DP_TINY_PAGE_SLOTS) elem_page_cap = DP_TINY_PAGE_SLOTS;
        if (text_page_cap > DP_TINY_PAGE_SLOTS) text_page_cap = DP_TINY_PAGE_SLOTS;
        if (attr_page_cap > DP_TINY_PAGE_SLOTS) attr_page_cap = DP_TINY_PAGE_SLOTS;
    }
    size_t cpi_page_cap = len < 4096u ? 4u : DP_CPI_PAGE_CAP;
    size_t page_slack = elem_page_cap * sizeof(struct leptris_element)
        + text_page_cap * sizeof(struct leptris_text_node)
        + attr_page_cap * sizeof(struct leptris_attribute)
        + cpi_page_cap * cpi_stride;
    size_t node_overhead = est_elems * 64;
    size_t text_room = (has_copy_sources ? len : 0) + node_overhead;
    /* Mutation headroom: post-parse append/set calls allocate from the
     * same arena. len/2 plus a floor that keeps a small document's
     * headroom worth having — 16 KB on a 281-byte document put its whole
     * span on the far side of the macOS allocator cliff (#2459), and the
     * growth chain already covers anything the floor cannot. */
    size_t slack = len / 2 +
        (tiny_doc ? DP_TINY_SLACK_FLOOR
         : len * 8 < 16 * 1024 ? 16 * 1024
         : len * 8 > 64 * 1024 ? 64 * 1024
         : len * 8);
    size_t pos_bytes = (est_elems + 8) * sizeof(struct leptris_elem_pos_entry);
    size_t scratch_bytes = (len + 1 + 64 + 15u) & ~(size_t)15u;
    size_t pristine_bytes =
        (const_input && !can_skip_pristine)
            ? ((len + 1 + 15u) & ~(size_t)15u)
            : 0u;
    size_t pool_bytes =
        (sizeof(LeptrisMemoryPool) + 15u) & ~(size_t)15u;
    size_t nsc_bytes = (est_elems * sizeof(struct leptris_ns_cache) + 15u)
        & ~(size_t)15u;
    /* One raw-attr journal entry per reserved attribute slot (#635: the
     * entries exist only for elements with namespace activity, so the
     * reservation is a bound, keyed on the same attr_est). */
    size_t raw_bytes =
        (attr_est * sizeof(struct leptris_raw_attr) + 15u)
        & ~(size_t)15u;
    size_t arena_size;
    if (tiny_bounded) {
        /* #2473: one content pool for the sub-KB class. The terms above
         * are each an independent worst case, and together they reserve
         * for a document that cannot exist: an element (`<a/>`) and an
         * attribute (`a=""`) each cost >= 4 input bytes from the SAME
         * budget, so the 839-byte config-with-attributes shape (31
         * elements, 60 attributes) reserved for 225 of each — 65,782 B
         * for a 30 KB carve. The pool keys on the densest legal unit
         * instead (DP_TINY_UNIT_BYTES per 10 input bytes = 76.8 B per
         * 4-byte markup unit), which covers every legal split because
         * no shape spends its bytes on more node storage per byte:
         * elements alone cost 36 B/unit, attributes alone 64, `<a/>t`
         * text 51, `<?a?>` 32, a prefixed element 67, `<b a=""/>` 73,
         * `<b a=""/>t` 77 — and under RECOVER the 3-byte markup unit
         * carries the densest RECOVER unit `<b a="">t` (9 bytes, 3
         * units) at 192/3 = 64 B per unit, so the pool keys on the
         * lane's own unit cost. Carve granularity rides the same class
         * (DP_TINY_PAGE_SLOTS refills, 16/32-entry chunks: tiny_pages
         * below), so the carve stays inside the pool. The position
         * journal, the first pages, the text-copy budget, the mutation
         * slack and the scratch/pristine/pool carves are not markup
         * and keep their own terms. */
        size_t tiny_pool = recover
            ? (est_elems * DP_TINY_UNIT_BYTES) / 3u
            : (est_elems * DP_TINY_UNIT_BYTES * 2u) / 5u;
        arena_size = tiny_pool
            + page_slack + (has_copy_sources ? len : 0) + slack
            + scratch_bytes + pristine_bytes + pos_bytes + pool_bytes;
    } else {
        arena_size = elem_bytes + page_slack + attr_bytes + text_room
            + slack + scratch_bytes + pristine_bytes + pos_bytes + pool_bytes
            + nsc_bytes + raw_bytes;
    }
    LeptrisArena* arena = leptris_arena_create(arena_size);
    if (!arena) return NULL;   /* nothing owned yet */
    LeptrisMemoryPool* pool = leptris_pool_create_arena_backed(arena, 1);
    if (!pool) {
        leptris_arena_destroy(arena);
        return NULL;
    }
    /* Round 8 carve: scratch first, then the pristine copy for
     * const inputs — the first pool bumps, so the scanner's buffers
     * sit at the front of the document-owned span. doc_free skips
     * their release (parse_scratch_pool_owned / needs_free = 0):
     * pool destroy reclaims the whole span. */
    char* scratch = (char*)leptris_pool_alloc(pool, len + 1 + 64);
    if (!scratch) {
        leptris_pool_destroy(pool);
        return NULL;
    }
    if (census_in_copy) {
        int census_cr = 0;
        leptris_copy_census_cr(scratch, buf, len, &census_saw_high,
                               &census_amp, &census_valws, &census_cr);
        if (!recover && census_saw_high && !dp_declares_non_utf8(buf, len) &&
            !dp_utf8_valid(buf, len)) {
            leptris_pool_destroy(pool);
            return dp_fail_invalid_utf8(buf, len);
        }
        has_copy_sources = (census_amp != 0 || census_valws != 0);
        pristine_text = (census_amp == 0 && census_valws == 0);
        doc_no_amp = (census_amp == 0);
        doc_no_cr = (census_cr == 0);
        can_skip_pristine = (census_valws == 0);
    } else {
        memcpy(scratch, buf, len);
    }
    scratch[len] = '\0';
    memset(scratch + len + 1, 0, 64);
    if (const_input && !can_skip_pristine) {
        pristine = (char*)leptris_pool_alloc(pool, len + 1);
        if (!pristine) {
            leptris_pool_destroy(pool);
            return NULL;
        }
        memcpy(pristine, buf, len);
        pristine[len] = '\0';
    }
    buf = scratch;
    /* A3d skip: xml_buffer must remain DOC-OWNED (parse_string's
     * contract frees the caller's buffer right after the call —
     * the lazy line table reads xml_buffer for the document's
     * lifetime). With the pristine carve skipped, the doc reads
     * the scratch: byte-different from the input at dp_nul points,
     * but a newline-free document loses no newlines, so every line
     * query still answers exactly. */
    if (const_input && can_skip_pristine) pristine = scratch;

    /* 3. Create document right after scratch/pristine so per-kind node
     * pages carve contiguously behind it in document order (#2352). */
    struct leptris_document* doc = (struct leptris_document*)
        leptris_pool_alloc(pool, sizeof(struct leptris_document));
    if (!doc) {
        leptris_pool_destroy(pool);
        return NULL;
    }
    /* Construction zeroing (#2459: skips the lazy mutation-tail
     * cache and the error buffer's body). */
    leptris_doc_storage_zero(doc);
    /* #1842 sprint 1: pre-size the position journal from the
     * count3 element estimate; elem_pos_grow only fires for
     * documents that exceed the estimate (pathological shapes). */
    if (est_elems > 32) {
        size_t pos_cap = est_elems + 8;
        doc->elem_pos = (struct leptris_elem_pos_entry*)
            leptris_pool_alloc(pool, pos_cap * sizeof(*doc->elem_pos));
        if (doc->elem_pos) doc->elem_pos_cap = pos_cap;
    }
    doc->doc_pool_allocated = 1;
    doc->strict_mode = g_leptris_strict_mode;
    doc->pool = pool;
    doc->page_base = leptris_pool_get_base(pool);
    doc->ref_count = 1;
    doc->xml_buffer = pristine;
    doc->xml_buffer_len = len;
    doc->xml_buffer_needs_free = 0;   /* pristine is caller's or arena-carved */
    doc->xml_buffer_slack = 0u;
    doc->parse_scratch = buf;   /* string backing; arena-carved */
    doc->parse_scratch_pool_owned = 1;   /* dies with pool destroy */
    /* Line breaks are LAZY (node_public.c doc_line_breaks): the
     * eager scan here cost a 1KB malloc + a full input pass per
     * document for a diagnostics-only table most documents never
     * read. The lazy builder reads xml_buffer, whose '\n' layout
     * is identical to the scratch copy (NUL substitutions never
     * replace newlines). */
    /* No leptris_compact_set_current_document — direct_parse is
     * overflow-table-free. All compact pointer edges use direct
     * offset arithmetic, never touching the shared thread-local
     * overflow hash table. This eliminates cross-document
     * contamination under high document counts (#261). */

    /* 5. Parse. */
    DParser p;
    p.buf = buf;
    p.pos = buf;
    p.end = buf + len;
    p.pool = pool;
    p.doc = doc;
    /* #2548: state the fail path / RECOVER salvage may read, set
     * before dp_stacks_init can jump to fail on OOM. */
    p.depth = 0;
    p.root = NULL;
    p.recover = recover;
    p.salvage_blocked = 0;
    p.reject_doctype = reject_doctype;
    p.dtd = NULL;
    p.eframes = NULL;
    p.eframe_count = 0;
    p.eframe_cap = 0;
    p.stack_heap = NULL;
    p.strict_fail_msg[0] = '\0';
    /* #2459: one TLS read for the depth limit — the stack sizing and
     * the loop's ho_max_depth take the same value. */
    const int cfg_max_depth = g_leptris_max_depth;
    {
        size_t dcap = cfg_max_depth > 0
            ? (size_t)cfg_max_depth : (size_t)DP_MAX_DEPTH;
        if (!dp_stacks_init(&p, dcap)) goto fail;
    }
    p.skip_flags = skip_flags;
    p.depth = 0;
    p.root = NULL;
    p.dc_head = NULL;
    p.dc_tail = NULL;
    p.root_chained = 0;
    p.version = NULL;
    p.encoding = NULL;
    p.standalone = -1;
    p.had_declaration = 0;
    p.xml11 = 0;
    p.elem_cursor = NULL;
    p.elem_end = NULL;
    p.raw_elem_cursor = NULL;
    p.raw_elem_end = NULL;
    p.elem_page_cap = elem_page_cap;
    p.tiny_pages = tiny_bounded ? 1u : 0u;
    p.elem_count = 0;
    p.attr_cursor = NULL;
    p.attr_end = NULL;
    p.attr_page_cap = attr_page_cap;
    p.attr_count = 0;
    p.attr_dup_slots = NULL;
    p.attr_dup_gens = NULL;
    p.attr_dup_gen = 0;   /* dp_parse_attrs bumps to 1 before any probe */
    p.attr_dup_used = 0;
    p.attr_dup_mask = 0;
    p.attr_dup_limit = 0;   /* no table yet: the inline probe defers */
    p.text_cursor = NULL;
    p.text_end = NULL;
    p.text_page_cap = text_page_cap;
    p.cpi_cursor = NULL;
    p.cpi_end = NULL;
    p.cpi_stride = cpi_stride;
    p.cpi_page_cap = cpi_page_cap;
    p.raw_cursor = NULL;
    p.raw_end = NULL;
    p.raw_last = NULL;
    p.nsc_cursor = NULL;
    p.nsc_end = NULL;
    p.probe_slack = 1;  /* the scratch always carries zeroed slack */
    p.drop_ws_text = drop_ws_text;
    p.keep_entity_refs = keep_entity_refs;
    p.recover = recover;
    p.allow_huge_expansion = allow_huge_expansion;
    p.reject_doctype = reject_doctype;
    p.strict_fail_msg[0] = '\0';
    p.dup_fail_name = NULL;
    p.dup_fail_len = 0;
    p.dtd = NULL;
    p.eframes = NULL;
    p.eframe_count = 0;
    p.eframe_cap = 0;
    p.dtd_frame_mode = 0;
    /* Only ever set to 1 in the loop; without the zero here the
     * field rides the stack (MSVC C4701) and doc->has_namespaces
     * gets garbage on namespace-less documents. */
    p.saw_namespace = 0;
    p.line_offsets_ok = len < 0x7FFFFFFFu;

    /* Skip BOM. */
    if (len >= 3 && (unsigned char)buf[0] == 0xEF &&
        (unsigned char)buf[1] == 0xBB && (unsigned char)buf[2] == 0xBF) {
        p.pos += 3;
    }
    p.doc_start = p.pos;

    /* #2604: canonical declaration fast path. The exact
     * `<?xml version="1.0" encoding="UTF-8"?>` head (what every
     * serializer emits) is consumed here instead of through the
     * classic `<?xml` handler's target scan + memchr('?') +
     * shape-table match (~5-10 ns on the 281-byte fixture). Same
     * NUL cells and value offsets dp_decl_canonical writes. */
    if ((size_t)(p.end - p.pos) >= 38 &&
        memcmp(p.pos, "<?xml version=\"1.0\" encoding=\"UTF-8\"?>", 38) == 0) {
        p.had_declaration = 1;
        p.pos[18] = '\0';   /* closing quote of "1.0" */
        p.pos[35] = '\0';   /* closing quote of "UTF-8" */
        p.version = p.pos + 15;
        p.encoding = p.pos + 30;
        p.pos += 38;
    }

    /* #1842 A4 slice: the loop-invariant DParser fields hoisted to
     * const locals — written once above, never inside the loop, but
     * every per-node read pays a memory load because the compiler
     * cannot prove the DParser*-taking callees (dp_parse_attrs and
     * friends) never store through p. The A4 parse profile's
     * dispatch stubs carry those loads. */
    const int ho_line_offsets_ok = p.line_offsets_ok;
    const int ho_drop_ws_text = p.drop_ws_text;
    const int ho_keep_entity_refs = p.keep_entity_refs;
    const int ho_recover = p.recover;
    /* Wave 2: the position-journal gate joins the hoists — the
     * per-element `p.skip_flags & SKIP_SOURCE_POSITIONS` was a load
     * from the stack-resident parser for every element. */
    const int ho_pos_record =
        p.line_offsets_ok && !(p.skip_flags & LEPTRIS_PARSE_SKIP_SOURCE_POSITIONS);
    /* #2279 wave 3: two more per-node reads leave the loop body — the
     * thread-local depth limit (one TLS load per open tag) and the
     * slack verdict (a DParser field per probe site); neither changes
     * during a parse. */
    const int ho_max_depth =
        cfg_max_depth > 0 ? cfg_max_depth : DP_MAX_DEPTH;
    const int ho_probe_slack = p.probe_slack;
    const int ho_page_loop = dp_page_loop_enabled() &&
        !ho_recover && !ho_drop_ws_text && !ho_keep_entity_refs &&
        ho_line_offsets_ok && ho_probe_slack &&
        arena->size < 0x70000000u;
#define P_LINE_OFFSETS_OK line_offsets_ok
    (void)ho_drop_ws_text; (void)ho_keep_entity_refs; (void)ho_recover;
    /* #2544: entity-content frames. The inner loop parses the current
     * input frame; when a frame's input is exhausted the outer loop
     * pops it and resumes the parent input. Page-loop runs are off
     * while a frame is active (its close paths do not know the frame
     * boundary); breaks inside the inner loop reachable with a frame
     * open only mean "frame exhausted", so the outer loop resumes the
     * parent. */
    int ho_page_loop_now = ho_page_loop;
    for (;;) {
    while (p.pos < p.end) {
        if (ho_page_loop_now && p.depth > 0) {
            int pl_rc = dp_page_loop(&p, arena, doc_no_amp, doc_no_cr,
                                     ho_pos_record, ho_max_depth);
            if (pl_rc < 0) goto fail;
            if (pl_rc == 0) {
                if (p.pos >= p.end) break;
                continue;
            }
        }
        /* Top-level whitespace: a TEXT child of the document node —
         * chained like prolog comments/PIs so /node() counts it and
         * identity transforms copy it (#580 chain completion,
         * bug-195). */
        if (p.depth == 0) {
            char* ws_start = p.pos;
            dp_skip_ws(&p);
            size_t wl = (size_t)(p.pos - ws_start);
            /* libxml2 keeps document-level ws ONLY after a comment
             * or after the root element (bug-195 vs bug-196: ws
             * after a prolog PI is dropped); leading ws is prolog
             * Misc; trailing ws is trimmed after the loop. */
            if (wl > 0 && p.dc_tail &&
                (p.dc_tail->type == LEPTRIS_NODE_TYPE_COMMENT ||
                 (p.root_chained &&
                  p.dc_tail == (LeptrisNode*)p.root))) {
                LeptrisTextNode* wtn =
                    dp_text_create_norm(&p, ws_start, wl);
                if (!wtn) goto fail;
                wtn->base.frozen = 1;
                dp_doc_child(&p, (LeptrisNode*)wtn);
            }
            if (p.pos >= p.end) break;
        }

        if (*p.pos != '<') {
            /* DROP_WS_TEXT (issue #677): drop whitespace-ONLY runs —
             * the boundary whitespace of NON-blank text is data
             * (libxml2 XML_PARSE_NOBLANKS parity). The run is
             * dropped only when every byte up to the next markup
             * delimiter is whitespace; otherwise the text path sees
             * the leading whitespace untouched.
             *
             * #2511/#2605: libxml2's blank classification is per-ELEMENT,
             * not per-run, and is areBlanks' "Otherwise, heuristic"
             * block (no sticky mixed-content state): a blank run
             * survives only when it is the element's only content
             * before its end tag (no kept children, next markup
             * starts with "</"), when the last kept child is an
             * XML_TEXT_NODE, or when the first kept child is an
             * XML_TEXT_NODE. CDATA and comments are not text nodes;
             * dropped blank runs are not children.
             *
             * #2591: areBlanks also returns 0 (keep) in the
             * xml:space="preserve" state, inherited by descendants
             * until an xml:space="default" override; "default" alone
             * keeps the element-content heuristic. */
            if (ho_drop_ws_text &&
                (*p.pos == ' ' || *p.pos == '\t' || *p.pos == '\n' ||
                 *p.pos == '\r')) {
                char* q = p.pos + 1;
                while (q < p.end && *q != '<') {
                    if (*q != ' ' && *q != '\t' && *q != '\n' &&
                        *q != '\r')
                        break;
                    q++;
                }
                if (q >= p.end) break;
                if (*q == '<') {
                    int keep = 0;
                    if (p.depth > 0) {
                        const int d = p.depth - 1;
                        const int sp = p.drop_space[d];
                        if (sp == DP_SPACE_PRESERVE) {
                            /* xml:space="preserve" */
                            keep = 1;
                        } else {
                            LeptrisNode* last = p.last_child_stack[d];
                            if (!last)
                                keep = (q + 1 < p.end && q[1] == '/');
                            else if (last->type ==
                                     LEPTRIS_NODE_TYPE_TEXT)
                                keep = 1;
                            else {
                                LeptrisNode* first =
                                    leptris_elem_first_child(
                                        p.open_stack[d]);
                                keep = (first && first->type ==
                                        LEPTRIS_NODE_TYPE_TEXT);
                            }
                        }
                    }
                    if (!keep) { p.pos = q; continue; }
                    /* keep: fall through to the text path so the run
                     * becomes a text node. */
                }
            }
            /* #2255 pretty-ws lane: in keep-ws mode (the default —
             * pugixml DOM parity), a whitespace-only run between two
             * elements is one TEXT node, and pretty-printed
             * documents are WALLS of these runs (the row's 150k
             * indent nodes). The generic path below pays the full
             * scan_run SIMD setup, the '&'/'\r' flag machinery, the
             * recover fold, and the entity-dispatch ladder for a
             * 2-6 byte run. This lane scalar-scans the ws, and when
             * the run is provably ws-only and ends at real markup
             * (or the buffer end), carves + wires the node directly.
             *
             * Everything else falls through to the generic path:
             * DROP_WS mode (handled above), CR-bearing runs (§2.11
             * collapse changes ownership), a '<' that opens no
             * markup (recover folds it into the run), and runs with
             * '&' (no '&amp;' can appear in a ws-only run — checked
             * by construction: the scan accepts only the four ws
             * bytes). */
            if (!ho_drop_ws_text &&
                (*p.pos == ' ' || *p.pos == '\t' || *p.pos == '\n')) {
                /* NOTE: '\r' is deliberately NOT a lane entry byte —
                 * a CR-bearing run must take the generic path where
                 * §2.11 collapses it into a pool-owned LF copy. A CR
                 * appearing LATER in the run also breaks the scan
                 * below (q lands on it, not on '<'), bailing out. */
                char* q = p.pos + 1;
                while (q < p.end) {
                    char c = *q;
                    if (c == ' ' || c == '\t' || c == '\n') { q++; continue; }
                    break;
                }
                /* q sits on '<', non-ws content, or p.end. CR cannot
                 * be classified here (§2.11): bail to the generic
                 * path so the collapse ownership stays exact. */
                if (q >= p.end || (*q == '<' && !ho_recover)) {
                    if (q < p.end && q[1] != '!' && q[1] != '?' &&
                        q[1] != '/' && !IS_NAME_START(q[1]))
                        goto generic_text;
                    char* text_start = p.pos;
                    LeptrisTextNode* wtn = dp_text_create(
                        &p, text_start, (size_t)(q - text_start));
                    if (!wtn) goto generic_text;
                    wtn->base.line = ho_line_offsets_ok
                        ? (uint32_t)(text_start - p.buf) + 1u : 0u;
                    /* frozen is the carve's own store (dp_text_fill;
                     * the grow tail stamps the borrowed fallback) — the
                     * per-node test-and-store is gone (#2279 wave 3). */
                    dp_wire_text_merged(&p, p.open_stack[p.depth - 1],
                                        wtn);
                    p.pos = q;
                    continue;
                }
            }
        generic_text:;
            /* Text content — one-pass scan (#1842): leptris_text_
             * scan_run finds '<' AND flags '&'/'\r' in a single SIMD
             * pass, replacing the 48-byte inline loop plus up to
             * three per-run memchr calls (the three setup costs
             * dominated on text-heavy shapes: ~90ns of scan per
             * ~55-byte run). Identical semantics: flags cover
             * [text_start, lt) only. */
            char* text_start = p.pos;
            /* #2544: a node produced inside an entity-content frame has
             * no offset in the document buffer (p.buf is the frame copy).
             * 0 = unknown (#223) — the XPath doc-order offset fast path
             * declines and falls back to the tree walk. */
            uint32_t text_off =
                (ho_line_offsets_ok && p.eframe_count == 0)
                    ? (uint32_t)(text_start - p.buf) + 1u : 0u;
            char* lt = NULL;
            int has_amp = 0;
            /* §2.11 (#326): literal-CR tracking rides the same pass —
             * CR-bearing runs take the pool-copy collapse, CR-free
             * runs (the norm) keep the zero-copy carve. */
            int has_cr = 0;
            int saw_amp = 0, saw_cr = 0, saw_rb = 0;
            ptrdiff_t t_off;
            if (pristine_text) {
                /* #2255 catalog row: the census proved this document
                 * free of '&' and tab/LF/CR, so the run scan only
                 * looks for '<' — and the dispatched SIMD call (wrapper
                 * + indirect call + 16-byte block + scalar tail) was
                 * ~7% of the parse for runs of 5-10 bytes. The 16-byte
                 * SWAR probe answers those inline: four independent
                 * loads, no branch until the hit test. Runs that reach
                 * past the probe take the dispatched scan unchanged
                 * (it rescans from p.pos; the probe read nothing it
                 * owns). The zeroed slack after the sentinel makes the
                 * 16-byte read safe for any p.pos < p.end (NUL is not
                 * '<'); probe_slack states that contract. */
                t_off = -1;
                if (ho_probe_slack) t_off = dp_find_lt32(p.pos);
                if (t_off < 0) {
                    t_off = leptris_text_scan_run_pristine(
                        p.pos, (size_t)(p.end - p.pos), '<',
                        &saw_amp, &saw_cr, &saw_rb);
                }
            } else if (doc_no_amp && ho_probe_slack) {
                /* #2279 wave 3: amp-free documents answer short CONTENT
                 * runs inline (dp_text_probe32); only runs that reach
                 * past the 32-byte window, or carry a CR, pay the
                 * dispatched scan. */
                t_off = dp_text_probe32(p.pos);
                if (t_off < 0) {
                    t_off = leptris_text_scan_run(
                        p.pos, (size_t)(p.end - p.pos), '<', '&',
                        '\r', &saw_amp, &saw_cr, &saw_rb);
                }
            } else {
                t_off = leptris_text_scan_run(
                    p.pos, (size_t)(p.end - p.pos), '<', '&',
                    '\r', &saw_amp, &saw_cr, &saw_rb);
            }
            lt = (t_off >= 0) ? (char*)(p.pos + t_off) : NULL;
            has_amp |= saw_amp;
            has_cr |= saw_cr;
            /* leptris#1748: a '<' that opens no markup construct
             * ('!', '?', '/', name-start) is unescaped text. Strict
             * keeps failing at it; RECOVER records a diagnostic and
             * keeps the run going — previously this class aborted to
             * the empty-document fallback with NO tree and NO
             * diagnostic (the silent corruption canon hit). The byte
             * itself is DROPPED like libxml2 XML_PARSE_RECOVER
             * ("StartTag: invalid element name" — `a < b` recovers
             * to `a  b`); it is NUL'd here and the run is minted
             * from a normalized copy below (#2428 parity wave). */
            int lt_drops = 0;
            while (lt && lt + 1 < p.end && ho_recover) {
                char nx = lt[1];
                if (nx == '!' || nx == '?' || nx == '/' ||
                    IS_NAME_START(nx))
                    break;
                leptris_diag_emit(
                    &p.doc->parse_diags, &p.doc->parse_diag_count,
                    &p.doc->parse_diag_cap,
                    LEPTRIS_DIAG_UNESCAPED_LT, NULL,
                    "Unescaped < not allowed in a text node");
                dp_nul(&p, lt);
                lt_drops++;
                const char* nq = lt + 1;
                int saw_amp2 = 0, saw_cr2 = 0;
                ptrdiff_t n_off = leptris_text_scan_run(
                    nq, (size_t)(p.end - nq), '<', '&', '\r',
                    &saw_amp2, &saw_cr2, NULL);
                has_amp |= saw_amp2;
                has_cr |= saw_cr2;
                lt = (n_off >= 0) ? (char*)(nq + n_off) : NULL;
            }
            p.pos = lt ? lt : p.end;
            size_t tlen = p.pos - text_start;

            if (tlen == 0) continue;
            /* #2545: XML 1.0 §2.4 CharData excludes the literal
             * sequence ']]>' — libxml2: "Sequence ']]>' not allowed in
             * content" (fatal). The scan pass flagged a literal ']'
             * before the run's terminator (saw_rb); only such runs pay
             * the three-byte sequence walk. Entity/char references
             * (]]&gt;) decode after this check and stay allowed, and
             * CDATA content never reaches this path. RECOVER keeps the
             * literal text (dispositioned divergence). */
            if (!ho_recover && DP_UNLIKELY(saw_rb)) {
                ptrdiff_t cd =
                    leptris_text_find3(text_start, tlen, ']', ']', '>');
                if (cd >= 0) {
                    p.pos = text_start + cd;
                    snprintf(p.strict_fail_msg, sizeof(p.strict_fail_msg),
                             "Sequence ']]>' not allowed in content");
                    goto fail;
                }
            }
            /* (ws handling lives at the text-branch ENTRY — see the
             * ho_drop_ws_text fast path before text_start.) */
            if (p.depth == 0) {
                /* Whitespace-only between root and PIs. */
                int extra_text = 0;
                for (char* c = text_start; c < p.pos; c++) {
                    if (!IS_WS(*c)) { extra_text = 1; break; }
                }
                if (extra_text) {
                    /* libxml2 XML_PARSE_RECOVER: content after the
                     * closed root is ignored, the root commits
                     * (leptris#2428). */
                    if (p.recover && p.root) {
                        dp_note_extra_content(&p);
                        break;
                    }
                    goto fail;
                }
                continue;
            }
            /* Text node. When a DTD is present (custom entity
             * declarations), eagerly expand entities into a pool-
             * allocated string — borrowed storage can't resolve
             * &foo; without the DTD at access time. Without a DTD,
             * stay borrowed and let leptris_text_get_content expand
             * predefined entities lazily. */
            /* #1094 KEEP_ENTITY_REFS: split the run at each
             * &name; — text segments stay borrowed (predefined and
             * character references still expand lazily on read);
             * named references become ENTITY_REF nodes. A '&' that
             * is not a well-formed reference stays literal text. */
            if (ho_keep_entity_refs && has_amp) {
                /* #2428: a run with planted drop NULs is normalized
                 * FIRST — the segment walk slices raw bytes and the
                 * zero-copy carve must never see them. */
                const char* run = text_start;
                size_t run_len = tlen;
                if (lt_drops) {
                    run = dp_text_normalize_copy(pool, text_start, tlen,
                                                 &run_len);
                    if (!run) goto fail;
                }
                const char* seg = run;
                const char* tq = run;
                const char* t_end = run + run_len;
                while (tq < t_end) {
                    if (*tq != '&') { tq++; continue; }
                    const char* nm = tq + 1;
                    while (nm < t_end && nm - tq - 1 < 64 &&
                           IS_NAME_CHAR(*nm))
                        nm++;
                    if (nm == tq + 1 || nm >= t_end || *nm != ';') {
                        tq++;   /* lone '&' or over-long: literal */
                        continue;
                    }
                    if (tq > seg) {
                        /* Segment text decodes eagerly (predefined +
                         * numeric refs; malformed ones stay literal)
                         * — get_content no longer expands lazily
                         * (#1285 slice 4). */
                        LeptrisTextNode* rt = NULL;
                        size_t slen = (size_t)(tq - seg);
                        if (memchr(seg, '&', slen) != NULL) {
                            LeptrisStringView ssv =
                                leptris_sv_from_ptr(seg, slen);
                            char* sexp =
                                leptris_decode_entities_view(&ssv, pool);
                            if (sexp) {
                                rt = leptris_text_create(
                                    sexp, strlen(sexp), pool, p.doc);
                            }
                        }
                        if (!rt) {
                            rt = dp_text_create_norm(&p, seg, slen);
                            if (!rt) goto fail;
                            /* #1285 slice 4: terminate the segment.
                             * The '&' is dead: the walker has passed
                             * it, the ref name starts at tq+1, and
                             * seg moves past it below. A LONE '&' is
                             * never NUL'd — it is literal text of
                             * the NEXT segment. */
                            dp_nul(&p, (char*)tq);
                        }
                        rt->base.line = text_off;
                        if (!rt->base.frozen) rt->base.frozen = 1;
                        dp_wire_child(&p, p.open_stack[p.depth - 1],
                                      (LeptrisNode*)rt);
                    }
                    LeptrisEntityRefNode* er = leptris_entity_ref_create(
                        tq + 1, (size_t)(nm - tq - 1), pool);
                    if (!er) goto fail;
                    er->base.line = text_off;
                    dp_wire_child(&p, p.open_stack[p.depth - 1],
                                  (LeptrisNode*)er);
                    tq = nm + 1;
                    seg = tq;
                }
                if (t_end > seg) {
                    /* Tail segment: same eager decode as the inner
                     * ones (#1285 slice 4). Terminator: the '<' at
                     * t_end is NUL'd at dispatch entry; at p.end the
                     * buffer sentinel stands. */
                    LeptrisTextNode* rt = NULL;
                    size_t slen = (size_t)(t_end - seg);
                    if (memchr(seg, '&', slen) != NULL) {
                        LeptrisStringView ssv = leptris_sv_from_ptr(seg, slen);
                        char* sexp = leptris_decode_entities_view(&ssv, pool);
                        if (sexp) {
                            rt = leptris_text_create(sexp, strlen(sexp), pool, p.doc);
                        }
                    }
                    if (!rt) {
                        rt = dp_text_create_norm(&p, seg, slen);
                        if (!rt) goto fail;
                    }
                    rt->base.line = text_off;
                    if (!rt->base.frozen) rt->base.frozen = 1;
                    dp_wire_text(&p, p.open_stack[p.depth - 1],
                                   rt);
                }
                continue;
            }
            /* #2544: a reference to an internal entity whose
             * replacement text carries markup (or malformed
             * references) is parsed as content (XML 1.0 §4.4.2):
             * emit the text before the reference, then push an input
             * frame holding the replacement text for the main loop. */
            if (DP_UNLIKELY(has_amp) && p.dtd && p.dtd_frame_mode) {
                const char* fref =
                    dp_scan_frame_entity_ref(&p, text_start, tlen);
                if (fref) {
                    const char* semi = (const char*)memchr(
                        fref + 1, ';',
                        (size_t)((text_start + tlen) - (fref + 1)));
                    if (semi) {
                        char* ref_pos = (char*)fref;
                        char* ref_after = (char*)semi + 1;
                        size_t plen = (size_t)(fref - text_start);
                        size_t nlen = (size_t)(semi - (fref + 1));
                        /* The '&' is dead: terminate the prefix run. */
                        dp_nul(&p, ref_pos);
                        if (plen > 0 &&
                            dp_emit_entity_prefix(&p, text_start, plen,
                                                  text_off, lt_drops) != 0)
                            goto fail;
                        int pr = dp_push_entity_frame(
                            &p, ref_pos, ref_after, fref + 1, nlen);
                        if (pr < 0) goto fail;
                        if (pr == 0) {
                            /* recover: recursive reference dropped */
                            p.pos = ref_after;
                            continue;
                        }
                        ho_page_loop_now = 0;
                        continue;
                    }
                }
            }
            /* Entity-bearing runs decode EAGERLY now (#1285 slice
             * 4): get_content is a plain field read, so the old
             * no-DTD lazy expansion (which mutated the node on
             * first read) has no home. Without a DTD, predefined
             * + numeric refs decode; with a DTD, defined entities
             * decode too and an undefined one falls back to the
             * raw terminated run. Entity-free runs pay one memchr
             * and stay zero-copy. */
            LeptrisTextNode* tn;
            /* §2.11 (#326): collapse literal CR BEFORE entity decode
             * — &#xD; expands after normalization and survives as
             * CR, exactly as the spec orders it. Collapsed runs are
             * pool-owned copies; CR-free runs keep every existing
             * path (entity-free stays zero-copy, entity-decode
             * fallback stays borrowed). */
            char* collapsed = NULL;
            size_t clen = tlen;
            if (lt_drops || has_cr) {
                /* lt_drops: the planted NULs leave the run here (the
                 * libxml2 drop); has_cr: the §2.11 collapse. */
                collapsed = lt_drops
                    ? dp_text_normalize_copy(pool, text_start, tlen, &clen)
                    : dp_eol_collapse(pool, text_start, tlen, &clen);
                if (!collapsed) goto fail;
            }
            if (has_amp) {
                const char* amp_src = collapsed ? collapsed : text_start;
                char* expanded;
                if (!p.recover &&
                    dp_text_amp_malformed(amp_src, clen, p.xml11)) {
                    /* #2428: strict mode rejects a malformed entity
                     * reference (a bare '&' etc.) like libxml2. */
                    snprintf(p.strict_fail_msg,
                             sizeof(p.strict_fail_msg),
                             "xmlParseEntityRef: malformed entity reference");
                    goto fail;
                }
                if (p.recover && !p.dtd) {
                    /* #2428: recover-mode text drops a malformed
                     * entity reference (a bare '&' etc.) like
                     * libxml2 XML_PARSE_RECOVER instead of keeping
                     * it literal; #759: and records libxml2's FATAL
                     * diagnostic for each drop. */
                    expanded = dp_recover_text_decode(&p, amp_src, clen);
                } else {
                    LeptrisStringView sv =
                        leptris_sv_from_ptr(amp_src, clen);
                    expanded = p.dtd
                        ? leptris_decode_entities_view_with_dtd(
                              &sv, p.dtd, pool)
                        : leptris_decode_entities_view(&sv, pool);
                }
                /* leptris#2281: a breached expansion limit fails the
                 * parse here — never the raw-text fallback (that
                 * would hand out silently unexpanded content). */
                if (!expanded && p.dtd &&
                    leptris_dtd_entity_limit_hit(p.dtd)) {
                    dp_note_entity_limit(&p);
                    goto fail;
                }
                if (expanded) {
                    tn = dp_text_create_pool(&p, expanded, strlen(expanded));
                } else if (collapsed) {
                    tn = dp_text_create_pool(&p, collapsed, clen);
                } else {
                    tn = dp_text_create(&p, text_start, tlen);
                }
            } else if (collapsed) {
                tn = dp_text_create_pool(&p, collapsed, clen);
            } else {
                tn = dp_text_create(&p, text_start, tlen);
            }
            if (!tn) goto fail;
            tn->base.line = text_off;
            /* frozen: every producer above stamps its own node (the
             * carve in dp_text_fill, the pool mint in
             * dp_text_create_pool) — the per-node test is gone (#2279
             * wave 3). */
            dp_wire_text_merged(&p, p.open_stack[p.depth - 1], tn);
            continue;
        }

        /* '<' — dispatch. */
        if (DP_UNLIKELY(p.end - p.pos < 2)) {
            if (!p.recover) goto fail;
            /* #2548: a trailing '<' at EOF is dropped like libxml2
             * ("StartTag: invalid element name"). After the closed
             * root it is extra content; inside content it folds away. */
            if (p.depth == 0 && p.root) {
                dp_note_extra_content(&p);
                break;
            }
            leptris_diag_emit(
                &p.doc->parse_diags, &p.doc->parse_diag_count,
                &p.doc->parse_diag_cap, LEPTRIS_DIAG_UNESCAPED_LT, NULL,
                "Unescaped < not allowed in a text node");
            p.pos = p.end;
            continue;
        }
        char next = p.pos[1];
        /* #1285 slice 4: terminate the text run that just ended at
         * this '<'. The byte is dead NOW: every branch below has
         * already loaded `next` and advances p.pos past the '<'
         * (start tag p.pos++, close +=2, comment/CDATA/PI/doctype
         * scan to the construct end, default fails out) without
         * re-reading p.pos[0]. This is the termination point for
         * every dp text flush — plain, DTD-fallback, entity-split
         * tail, and the doc-level ws flush (all end at this '<'
         * or at p.end, where the buffer sentinel stands). */
        dp_nul(&p, p.pos);

        if (IS_NAME_START(next)) {
            /* Element. Snapshot line BEFORE scanning the open tag so
             * the element reports the line where '<' appeared. */
            uint32_t elem_off =
                (ho_line_offsets_ok && p.eframe_count == 0)
                    ? (uint32_t)(p.pos - p.buf) + 1u : 0u;
            LeptrisElement elem = p.elem_cursor;
            if (DP_UNLIKELY(elem >= p.elem_end)) {
                elem = dp_elem_refill(&p);
                if (!elem) goto fail;
            } else {
                p.elem_cursor = elem + 1;
                p.elem_count++;
            }
            /* #2604: zero the carved element here (dp_elem_refill no
             * longer memsets the whole page); the field-init below
             * relies on zeroed edges/flags for the classic lane. */
            memset(elem, 0, sizeof(struct leptris_element));
            elem->base.type = LEPTRIS_NODE_TYPE_ELEMENT;
            elem->base.line = elem_off;
            /* Parse-built trees are frozen (immutable until a
             * mutation copies) — set at creation instead of the old
             * post-parse tree walk, which cost ~11% of parse at
             * K=5 in the sample profile (TODO 187). */
            elem->base.frozen = 1;
            /* TODO 155 Phase A: document field removed; root registered
             * below via leptris_root_doc_register. */

            /* Scan name (zero-copy). DON'T NUL-terminate yet — the
             * byte after the name is '>' or whitespace, which
             * dp_parse_attrs needs to see intact. We NUL-terminate
             * AFTER dp_parse_attrs returns. */
            p.pos++; /* skip '<' */
            char* name_start = p.pos;
            /* #2255: the extent scan is the plain dp_scan_name_p loop
             * again — the FNV-1a fold that rode it (one dependent
             * multiply per name byte on every open tag, ~4.7% of the
             * catalog-5000 parse by ablation) is gone: name_hash keeps
             * the carve-time 0 (the lazy sentinel) and elem_name_hash()
             * computes on the first XPath name probe. The prefix split
             * point comes from dp_qname_split — ONE rule with the close
             * tag (#2284): a branchless lane probe for the colon-free
             * majority of names up to 16 bytes, the byte loop only for
             * long names. */
            unsigned elem_delim;
            p.pos = dp_scan_name_end(p.pos, &elem_delim);
            size_t name_len = (size_t)(p.pos - name_start);
            size_t name_prefix_len = 0;
            const int name_prefixed = dp_qname_split(
                name_start, name_len, &name_prefix_len, ho_probe_slack);

            /* No-attribute fast-out (Track D, text-shape profile
             * 2026-11-11: dp_parse_attrs was 5% of a ZERO-attr
             * document — the call + reset prologue + dup-table memset
             * per element). '>' or '/' directly after the name means
             * no attributes: two stores instead of the call. Any
             * other delimiter (whitespace, '?', unexpected bytes)
             * falls through to the full parser. Wave 2: the delimiter
             * class is the scan's own last table load (the byte the
             * scan stopped on) — the former re-load + re-classify of
             * *p.pos was one dependent load + one table load per
             * element on the pretty-ws row. */
            int self_closing;
            if (elem_delim & (CT_ATTR_GT | CT_ATTR_SLASH)) {
                /* #2255: the per-element parser fields are NOT reset
                 * here — dp_parse_attrs resets every one of them at
                 * entry (current_elem_last_attr/ns, raw_last,
                 * cur_elem_cache, attr_dup_used), and this path never
                 * adds an attribute, so the stale values are dead.
                 * Five stores per no-attribute element were ~7% of
                 * the pretty-ws profile (150k bare <a/> elements).
                 * cur_attr_count needs no reset either: the fast-out
                 * never reads it, and attr_count of a bare element is
                 * zero from the carve-time bulk zeroing. */
                if (elem_delim & CT_ATTR_GT) {
                    p.pos++;
                    self_closing = 0;
                } else {
                    if (p.pos[1] != '>') {
                        if (!p.recover) goto fail;
                        if (p.end - p.pos > 1) {
                            /* #2548: malformed '/' (<z/a>, <b/\n>):
                             * libxml2 treats the start tag as an
                             * empty element ending at the '/', records
                             * "error parsing attribute name" +
                             * "Couldn't find end of Start Tag", and
                             * resumes at the '/' as content. */
                            leptris_diag_emit(
                                &p.doc->parse_diags,
                                &p.doc->parse_diag_count,
                                &p.doc->parse_diag_cap,
                                LEPTRIS_DIAG_RECOVER, NULL,
                                "error parsing attribute name");
                            dp_note_truncated_start_tag(
                                &p, name_start, name_len);
                            /* Copy the name to pool storage so the
                             * later name NUL never clobbers the '/'
                             * that resumes as content. */
                            char* nc = (char*)leptris_pool_alloc(
                                p.pool, name_len + 1);
                            if (!nc) goto fail;
                            memcpy(nc, name_start, name_len);
                            nc[name_len] = '\0';
                            name_start = nc;
                            self_closing = 1;
                        } else {
                            /* "<br/" cut at EOF — #2440 recovery. */
                            dp_note_truncated_start_tag(
                                &p, name_start, name_len);
                            self_closing = 1;
                            p.pos = p.end;
                        }
                    } else {
                        p.pos += 2;
                        self_closing = 1;
                    }
                }
            } else {
                self_closing = dp_parse_attrs(&p, elem);
                if (self_closing < 0) {
                    /* #2440: a start tag cut at EOF still creates its
                     * element under XML_PARSE_RECOVER — libxml2
                     * "Couldn't find end of Start Tag %s line N"; the
                     * element commits empty with the attributes that
                     * did parse. Any other attribute failure keeps
                     * failing. */
                    if (!p.recover || p.end - p.pos > 1) goto fail;
                    dp_note_truncated_start_tag(&p, name_start, name_len);
                    elem_attr_count_set(elem, p.cur_attr_count);
                    self_closing = 1;
                    p.pos = p.end;
                } else if (DP_UNLIKELY(self_closing == 2)) {
                    /* #2548: attribute-construct abort (missing
                     * whitespace before an attribute, a valueless
                     * attribute followed by another, a malformed '/'
                     * after attributes): libxml2 commits the element
                     * with the attributes parsed so far, records
                     * "attributes construct error" + "Couldn't find
                     * end of Start Tag %s", and resumes at p.pos (the
                     * offending byte) as content. */
                    leptris_diag_emit(
                        &p.doc->parse_diags, &p.doc->parse_diag_count,
                        &p.doc->parse_diag_cap, LEPTRIS_DIAG_RECOVER,
                        NULL, "attributes construct error");
                    dp_note_truncated_start_tag(&p, name_start,
                                                name_len);
                    elem_attr_count_set(elem, p.cur_attr_count);
                    self_closing = 1;
                }
            }
            if (ho_pos_record) {
                uint32_t ste = (uint32_t)(p.pos - p.buf);
                p.pos_slot_stack[p.depth] = dp_pos_record(
                    p.doc, elem, ste, self_closing ? ste : 0u);
            }

            /* NOW safe to NUL-terminate the name — dp_parse_attrs
             * has finished scanning the open tag. */
            if (dp_nul(&p, name_start + name_len)) goto fail;

            /* #1842 slice 3 / #2255: the split point came out of the
             * fused name scan — the second walk is gone; the hash is
             * lazy (carve-time 0 stays until the first name probe). */
            if (name_prefixed) {
                char* colon = name_start + name_prefix_len;
                *colon = '\0';
                leptris_elem_set_prefix_doc(elem, name_start, p.pool,
                                           p.doc);
                elem_set_name(elem, colon + 1);
                size_t local_len = name_len - name_prefix_len - 1;
                elem->name_len =
                    (local_len > 254) ? 0xFF : (uint8_t)local_len;
                /* #2284: a further ':' in the local part is the
                 * namespace diagnostic's business, never a mismatch. */
                if (DP_UNLIKELY(dp_local_has_colon(colon + 1, local_len)))
                    dp_note_multicolon(&p, name_start, colon + 1);
            } else {
                elem_set_name(elem, name_start);
                elem->name_len =
                    (name_len > 254) ? 0xFF : (uint8_t)name_len;
            }

            /* Wire into parent. */
            if (p.depth > 0) {
                dp_wire_elem(&p, p.open_stack[p.depth - 1], elem);
            } else {
                if (p.root) {
                    /* libxml2 XML_PARSE_RECOVER: content after the
                     * closed root is ignored, the root commits
                     * (leptris#2428). */
                    if (p.recover) {
                        dp_note_extra_content(&p);
                        break;
                    }
                    goto fail; /* multiple top-level elements */
                }
                p.root = elem;
            }

            if (!self_closing) {
                /* Respect custom depth limit (g_leptris_max_depth)
                 * when set by the caller; fall back to the
                 * compile-time default otherwise — read once per
                 * parse (ho_max_depth), not once per open tag. */
                /* #2548: a depth-cap breach is a caller policy limit
                 * (like the entity-expansion budget, #2281) and is
                 * never salvaged under RECOVER: the caller asked for
                 * documents deeper than max_depth to be rejected with
                 * LEPTris_ERROR_PARSE, so recovery must not turn the
                 * truncated parse into a successful partial tree. */
                if (p.depth >= ho_max_depth) {
                    p.salvage_blocked = 1;
                    goto fail;
                }
                p.open_stack[p.depth++] = elem;
                /* Initialize last_child_stack for the new depth. */
                p.last_child_stack[p.depth - 1] = NULL;
                /* #2511/#2591: libxml2 spacePush — the child inherits
                 * the parent's space state; this element's xml:space
                 * then overrides it. */
                if (ho_drop_ws_text) {
                    int sp = (p.depth >= 2)
                        ? p.drop_space[p.depth - 2] : DP_SPACE_UNSET;
                    const int xs = dp_elem_xml_space(&p, elem);
                    if (xs != DP_SPACE_UNSET) sp = xs;
                    p.drop_space[p.depth - 1] = (int8_t)sp;
                }
            }
        }
        else if (next == '/') {
            /* Close tag. */
            p.pos += 2;
            /* Scan name (includes prefix:local); the prefix strip
             * below takes dp_qname_split — ONE rule with the open tag
             * (#2284) — one branchless lane probe for the colon-free
             * majority of names up to 16 bytes. */
            char* close_start = p.pos;
            unsigned close_delim;
            p.pos = dp_scan_name_end(p.pos, &close_delim);
            size_t close_len = p.pos - close_start;
            /* Wave 2: the scan handed back the stop byte's class — the
             * former `*p.pos != '>'` re-load (and the dp_skip_ws before
             * it, a no-op for `<a>`-style closes) collapse into one test
             * on a register. NUL (the sentinel at p.end) carries no
             * class and fails exactly as `p.pos >= p.end` did. */
            if (DP_UNLIKELY(close_delim & CT_WS)) {
                dp_skip_ws(&p);
                close_delim = leptris_chartype_table[(unsigned char)*p.pos];
            }
            if (DP_UNLIKELY(!(close_delim & CT_ATTR_GT))) {
                if (!p.recover) goto fail;
                /* #2548: libxml2 XML_PARSE_RECOVER "expected '>'":
                 * the end tag is processed with the name scanned so
                 * far; the unexpected byte is not consumed and the
                 * tail resumes as content (a mismatched close still
                 * closes only the innermost open element below). */
                leptris_diag_emit(
                    &p.doc->parse_diags, &p.doc->parse_diag_count,
                    &p.doc->parse_diag_cap, LEPTRIS_DIAG_RECOVER, NULL,
                    "expected '>'");
            } else {
                p.pos++;
            }
            if (p.depth == 0) {
                /* libxml2 XML_PARSE_RECOVER: a stray close after the
                 * closed root is ignored, the root commits
                 * (leptris#2428). */
                if (p.recover && p.root) {
                    dp_note_extra_content(&p);
                    break;
                }
                goto fail;
            }
            /* #2544: an end tag inside an entity-content frame must
             * close an element opened inside that frame (the
             * replacement text must be well-balanced). A close that
             * would reach the element the frame was pushed inside is
             * a strict failure; recover drops the end tag. */
            if (DP_UNLIKELY(p.eframe_count != 0) &&
                p.depth <= p.eframes[p.eframe_count - 1].base_depth) {
                DPEntityFrame* ef = &p.eframes[p.eframe_count - 1];
                if (!p.recover) {
                    snprintf(p.strict_fail_msg,
                             sizeof(p.strict_fail_msg),
                             "Entity '%s' failed to parse",
                             ef->entity->name);
                    goto fail;
                }
                leptris_diag_emit(
                    &p.doc->parse_diags, &p.doc->parse_diag_count,
                    &p.doc->parse_diag_cap, LEPTRIS_DIAG_RECOVER, NULL,
                    "End tag not allowed inside entity '%s'",
                    ef->entity->name);
                continue;
            }
            /* Verify the close tag matches the open element. XML 1.0
             * §3.1: the Name in the EndTag must match the Name in the
             * STag — the QName, prefix included (#2282: comparing the
             * local parts alone let <a>t1</p:a> through). The open
             * element's name is the LOCAL part (prefix stripped) and
             * its prefix lives in the ns_cache.
             *
             * #2279 wave 6: an open element with no ns_cache is
             * prefix-free by construction (both name splits that find a
             * colon attach a cache), so its stored name is the whole
             * QName and comparing the raw close span against it IS the
             * QName rule — no close split, no prefix lookup. Elements
             * WITH a cache take the split compare below; that is
             * conservative-correct (a cache without a prefix only costs
             * the split). RECOVER re-splits after a mismatch (#2282
             * names ancestors by QName parts). */
            LeptrisElement open = p.open_stack[p.depth - 1];
            const char* open_name = elem_name(open);
            size_t open_len = (open->name_len != 0xFF)
                ? (size_t)open->name_len : strlen(open_name);
            const int open_has_cache = elem_get_ns_cache(open) != NULL;
            const char* open_prefix = NULL;
            const char* close_local = close_start;
            size_t close_local_len = close_len;
            size_t close_prefix_len = 0;
            if (DP_UNLIKELY(open_has_cache)) {
                open_prefix = leptris_elem_prefix_doc(open, p.doc);
                /* The close tag's prefix span and local part — the
                 * same split the open tag made (dp_qname_split,
                 * #2284): the open tag used to split at the LAST ':'
                 * and this strip at the first, so a multi-colon Name
                 * with identical spellings (<a:b:c></a:b:c>) compared
                 * prefix "a:b" against "a" and failed as a mismatch. */
                if (dp_qname_split(close_start, close_len,
                                   &close_prefix_len, ho_probe_slack)) {
                    close_local = close_start + close_prefix_len + 1;
                    close_local_len =
                        close_len - close_prefix_len - 1;
                }
            }
            if ((open_prefix != NULL) != (close_prefix_len != 0))
                goto close_mismatch;
            if (close_prefix_len != 0 &&
                (strlen(open_prefix) != close_prefix_len ||
                 memcmp(open_prefix, close_start, close_prefix_len) != 0))
                goto close_mismatch;
            if (open_len != close_local_len) goto close_mismatch;
            /* Masked 64-bit compare for short names — one load
             * each side vs a libc memcmp call (the TODO 174 law:
             * setup dominates sub-8-byte compares; ~9% of the
             * element-heavy corpus profile). The 8-byte load may
             * read past the name: safe outright on the owned copy
             * (zeroed slack), and safe on caller buffers whenever
             * the load stays inside [buf, end] (the sentinel at
             * buf[len] is the +1) — only names within 8 bytes of the
             * document end fall back to memcmp (issue #561: gating
             * the whole fast path on probe_slack cost inplace
             * parsing a memcmp per element). */
            if (close_local_len <= 8 &&
                (ho_probe_slack ||
                 close_local + 8 <= p.end + 1)) {
                /* The mask follows MEMORY order: memcpy fills the low
                 * bytes on little-endian and the high bytes on
                 * big-endian, so each dialect must mask the end its
                 * load populated. The unconditional low-bytes mask
                 * compared bytes past the name on big-endian and
                 * failed every close tag (#1197). */
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
                uint64_t mask = (close_local_len == 8)
                    ? ~(uint64_t)0
                    : (~(uint64_t)0 << (64 - close_local_len * 8));
#else
                uint64_t mask = (close_local_len == 8)
                    ? ~(uint64_t)0
                    : ((1ull << (close_local_len * 8)) - 1);
#endif
                uint64_t a, b;
                memcpy(&a, open_name, 8);
                memcpy(&b, close_local, 8);
                if ((a & mask) != (b & mask)) goto close_mismatch;
            } else if (close_local_len <= 16 &&
                       (ho_probe_slack ||
                        close_local + 16 <= p.end + 1)) {
                /* #2279: two masked words for local names of 9..16
                 * bytes — 30% of the users fixture's names sat here
                 * and each paid a libc memcmp (setup dominates the
                 * compare, the TODO 174 law). The low word is full
                 * (len >= 9); the high word masks its live tail the
                 * same memory-order way as above. The open name sits
                 * EARLIER in the buffer than the close tag, so the
                 * close-side range check covers both loads. */
                size_t hi_len = close_local_len - 8;
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
                uint64_t hi_mask = (hi_len == 8)
                    ? ~(uint64_t)0
                    : (~(uint64_t)0 << (64 - hi_len * 8));
#else
                uint64_t hi_mask = (hi_len == 8)
                    ? ~(uint64_t)0
                    : ((1ull << (hi_len * 8)) - 1);
#endif
                uint64_t a0, a1, b0, b1;
                memcpy(&a0, open_name, 8);
                memcpy(&a1, open_name + 8, 8);
                memcpy(&b0, close_local, 8);
                memcpy(&b1, close_local + 8, 8);
                if (a0 != b0 || (a1 & hi_mask) != (b1 & hi_mask))
                    goto close_mismatch;
            } else if (memcmp(open_name, close_local,
                              close_local_len) != 0) {
                goto close_mismatch;
            }
            if (0) {
            close_mismatch:
                /* leptris#1660: RECOVER keeps the best-effort tree.
                 * libxml2 XML_PARSE_RECOVER semantics (leptris#2428):
                 * on a mismatched end tag, close ONLY the innermost
                 * open element and drop the end tag — even when the
                 * close tag names an open ancestor. The ancestor
                 * stays open. Either way the recovery records a
                 * diagnostic.
                 * leptris#1700: the STRICT path fails with the same
                 * mismatch named — tag names + line:column ride the
                 * error message, not a bare byte offset. Both sides
                 * read as QNames (#2282): the open element's prefix
                 * from its ns_cache, the close tag as scanned. */
                if (!p.recover) {
                    snprintf(p.strict_fail_msg,
                             sizeof(p.strict_fail_msg),
                             "Opening and ending tag mismatch: expected "
                             "</%s%s%s>, got </%.*s>",
                             open_prefix ? open_prefix : "",
                             open_prefix ? ":" : "", open_name,
                             (int)close_len, close_start);
                    goto fail;
                }
                {
                    if (!open_has_cache) {
                        /* The fast path skipped the split; the
                         * recovery diagnostic names the close tag by
                         * its local part (#2282). */
                        if (dp_qname_split(close_start, close_len,
                                           &close_prefix_len,
                                           ho_probe_slack)) {
                            close_local =
                                close_start + close_prefix_len + 1;
                            close_local_len =
                                close_len - close_prefix_len - 1;
                        }
                    }
                    LeptrisElement ce = p.open_stack[p.depth - 1];
                    /* #1749 severity: the implicit close is the
                     * MISMATCH recovery (libxml2 reports a tag
                     * mismatch; recoverable class) —
                     * UNCLOSED_ELEMENT stays reserved for the
                     * still-open-at-EOF fatal class. */
                    leptris_diag_emit(
                        &p.doc->parse_diags,
                        &p.doc->parse_diag_count,
                        &p.doc->parse_diag_cap,
                        LEPTRIS_DIAG_MISMATCHED_TAG, NULL,
                        "Element %s closed implicitly by </%.*s>",
                        elem_name(ce),
                        (int)close_local_len, close_local);
                    if (ho_line_offsets_ok) {
                        dp_pos_close_at(
                            p.doc,
                            p.pos_slot_stack[p.depth - 1],
                            (uint32_t)(p.pos - p.buf));
                    }
                    p.depth--;
                    p.last_child_stack[p.depth] = NULL;
                    continue;  /* p.pos is already past the '>' */
                }
            }
            close_matched:
            if (ho_line_offsets_ok) {
                /* Round 10: fill the open element's journal slot in
                 * place — no hash probe, and the recorded start offset
                 * survives verbatim. open_stack[p.depth-1] is `open`;
                 * its slot sits at the same depth. */
                dp_pos_close_at(
                    p.doc, p.pos_slot_stack[p.depth - 1],
                    (uint32_t)(p.pos - p.buf));
            }
            p.depth--;
            /* Clear the closed level's tail cache (AFTER the
             * decrement: at max depth the pre-decrement index would
             * write past the array): a stale prev_last here wires
             * cross-level siblings (issue #478). */
            p.last_child_stack[p.depth] = NULL;
        }
        else if (next == '!') {
            /* Comment, CDATA, or DOCTYPE. */
            uint32_t markup_off =
                (ho_line_offsets_ok && p.eframe_count == 0)
                    ? (uint32_t)(p.pos - p.buf) + 1u : 0u;
            if (p.end - p.pos >= 4 && p.pos[2] == '-' && p.pos[3] == '-') {
                /* Comment: <!-- ... --> */
                p.pos += 4;
                char* start = p.pos;
                /* TODO 177: SIMD find3 for "-->" (NEON/AVX2 when
                 * available, scalar memchr-anchor fallback). Replaces
                 * the per-candidate dash verify loop; dash-run-heavy
                 * comment bodies no longer re-scan candidates. */
                ptrdiff_t hit = leptris_text_find3(
                    p.pos, (size_t)(p.end - p.pos), '-', '-', '>');
                if (hit < 0) {
                    /* #2548: a named diagnostic for recover-mode
                     * partial-tree salvage (tree = parsed prefix). */
                    if (p.recover)
                        snprintf(p.strict_fail_msg,
                                 sizeof(p.strict_fail_msg),
                                 "Comment not terminated");
                    goto fail;
                }
                p.pos += hit;
                /* XML 1.0 §2.5: the comment body may not contain "--"
                 * and may not end with '-' (which forms "--" with the
                 * closing delimiter) — libxml2 "Double hyphen within
                 * comment" (#2537). RECOVER keeps the comment as-is. */
                {
                    size_t blen = (size_t)(p.pos - start);
                    int bad_dd = blen > 0 && start[blen - 1] == '-';
                    if (!bad_dd) {
                        const char* cq = start;
                        const char* clim = start + blen;
                        while (cq + 1 < clim) {
                            const char* d = (const char*)memchr(
                                cq, '-', (size_t)(clim - 1 - cq));
                            if (!d) break;
                            if (d[1] == '-') { bad_dd = 1; break; }
                            cq = d + 1;
                        }
                    }
                    if (bad_dd && !p.recover) {
                        snprintf(p.strict_fail_msg,
                                 sizeof(p.strict_fail_msg),
                                 "Double hyphen within comment");
                        goto fail;
                    }
                }
                if (dp_nul(&p, p.pos)) goto fail; /* NUL-term content */
                LeptrisCommentNode* cn = (LeptrisCommentNode*)
                    dp_cpi_carve(&p, LEPTRIS_NODE_TYPE_COMMENT);
                if (cn) {
                    cn->content = start;  /* zero-copy, buf-lifetime */
                } else {
                    cn = leptris_comment_create(start, p.pos - start, pool);
                    if (!cn) goto fail;
                }
                cn->base.line = markup_off;
                cn->base.frozen = 1;  /* at creation — TODO 187 */
                if (p.depth > 0) {
                    dp_wire_cpi(&p, p.open_stack[p.depth - 1], (LeptrisNode*)cn);
                } else {
                    /* Doc-level comment: a tree child of the document
                     * node (#580) — the carved node chains directly,
                     * no heap twin. */
                    dp_doc_child(&p, (LeptrisNode*)cn);
                }
                p.pos += 3;
            } else if (p.end - p.pos >= 9 &&
                       memcmp(p.pos + 2, "[CDATA[", 7) == 0) {
                /* CDATA: <![CDATA[ ... ]]> */
                p.pos += 9;
                char* start = p.pos;
                /* TODO 177: SIMD find3 for "]]>". */
                ptrdiff_t hit = leptris_text_find3(
                    p.pos, (size_t)(p.end - p.pos), ']', ']', '>');
                if (hit < 0) {
                    /* #2548: named diagnostic for partial-tree salvage. */
                    if (p.recover)
                        snprintf(p.strict_fail_msg,
                                 sizeof(p.strict_fail_msg),
                                 "CData section not finished");
                    goto fail;
                }
                p.pos += hit;
                if (dp_nul(&p, p.pos)) goto fail;
                LeptrisCDATANode* cd = (LeptrisCDATANode*)
                    dp_cpi_carve(&p, LEPTRIS_NODE_TYPE_CDATA);
                if (cd) {
                    /* §2.11 (#326): CDATA content is Char data —
                     * literal CR collapses to LF; CR-free content
                     * keeps the zero-copy view. */
                    if (memchr(start, '\r', (size_t)(p.pos - start))) {
                        size_t wl;
                        char* conv = dp_eol_collapse(
                            pool, start, (size_t)(p.pos - start), &wl);
                        if (!conv) goto fail;
                        cd->content = conv;
                    } else {
                        cd->content = start;  /* zero-copy, buf-lifetime */
                    }
                } else {
                    cd = leptris_cdata_create(start, p.pos - start, pool);
                    if (!cd) goto fail;
                }
                cd->base.line = markup_off;
                cd->base.frozen = 1;  /* at creation — TODO 187 */
                if (p.depth > 0) {
                    dp_wire_cpi(&p, p.open_stack[p.depth - 1], (LeptrisNode*)cd);
                }
                p.pos += 3;
            } else if (ho_recover &&
                       !(p.end - p.pos >= 9 &&
                         memcmp(p.pos + 2, "DOCTYPE", 7) == 0)) {
                /* #2548: `<!` opening no comment / CDATA / DOCTYPE is
                 * an invalid start tag in libxml2 recover: the '<'
                 * (already NUL'd at dispatch entry) is dropped and the
                 * rest of the run stays text. */
                leptris_diag_emit(
                    &p.doc->parse_diags, &p.doc->parse_diag_count,
                    &p.doc->parse_diag_cap,
                    LEPTRIS_DIAG_UNESCAPED_LT, NULL,
                    "Unescaped < not allowed in a text node");
                p.pos += 1; /* resume at the '!' as text */
                continue;
            } else {
                /* XML 1.0 §2.9: the only markup declarations are
                 * <!DOCTYPE, <![CDATA[ and <!-- (the latter two
                 * handled above). Any other `<!...` construct is a
                 * well-formedness error — libxml2 "StartTag: invalid
                 * element name" (#2537). RECOVER keeps the lenient
                 * skip. */
                if (!p.recover) {
                    int is_doctype =
                        (p.end - p.pos > 9 &&
                         memcmp(p.pos + 2, "DOCTYPE", 7) == 0 &&
                         (p.pos[9] == ' ' || p.pos[9] == '\t' ||
                          p.pos[9] == '\r' || p.pos[9] == '\n'));
                    if (!is_doctype) {
                        snprintf(p.strict_fail_msg,
                                 sizeof(p.strict_fail_msg),
                                 "StartTag: invalid element name");
                        goto fail;
                    }
                }
                /* LEPTRIS_PARSE_REJECT_DOCTYPE (#2386): refuse the
                 * construct before the internal subset is processed. */
                if (p.reject_doctype && p.end - p.pos >= 9 &&
                    memcmp(p.pos + 2, "DOCTYPE", 7) == 0) {
                    snprintf(p.strict_fail_msg, sizeof(p.strict_fail_msg),
                             "DOCTYPE is forbidden "
                             "(LEPTRIS_PARSE_REJECT_DOCTYPE)");
                    goto fail;
                }
                /* #2544: a DOCTYPE declaration may not appear inside an
                 * entity's replacement text. */
                if (DP_UNLIKELY(p.eframe_count != 0) &&
                    p.end - p.pos >= 9 &&
                    memcmp(p.pos + 2, "DOCTYPE", 7) == 0) {
                    if (!p.recover) {
                        snprintf(p.strict_fail_msg,
                                 sizeof(p.strict_fail_msg),
                                 "Entity '%s' failed to parse",
                                 p.eframes[p.eframe_count - 1]
                                     .entity->name);
                        goto fail;
                    }
                    char* q = p.pos + 2;
                    while (q < p.end && *q != '>') q++;
                    if (q < p.end) q++;
                    p.pos = q;
                    continue;
                }
                /* XML 1.0 §2.8: a DOCTYPE declaration may appear only
                 * once, in the prolog before the root element. libxml2
                 * rejects a DOCTYPE after the root ("Extra content at
                 * the end of the document") or a second DOCTYPE
                 * ("StartTag: invalid element name"); #2537 diff fuzz. */
                if (!p.recover && (p.root || p.doc->doctype)) {
                    snprintf(p.strict_fail_msg,
                             sizeof(p.strict_fail_msg),
                             p.root ? "Extra content at the end of the "
                                      "document"
                                    : "StartTag: invalid element name");
                    goto fail;
                }
                /* DOCTYPE: extract name + internal subset. Cold path
                 * extracted to dp_parse_doctype (TODO 166 Phase A). */
                {
                /* Cold path: pass state pieces through locals, sync
                 * back — &p must never escape direct_parse_internal
                 * (keeps the hot fields register-promoted). */
                char* dpos = p.pos;
                LeptrisDTD* ddtd = p.dtd;
                char* dfail_pos = NULL;
                const char* dfail_msg = NULL;
                if (dp_parse_doctype(&dpos, p.end, p.pool, p.doc,
                                     &ddtd, !p.recover, p.xml11,
                                     &dfail_pos, &dfail_msg) != 0) {
                    if (dfail_pos) p.pos = dfail_pos;
                    if (dfail_msg)
                        snprintf(p.strict_fail_msg,
                                 sizeof(p.strict_fail_msg), "%s",
                                 dfail_msg);
                    goto fail;
                }
                p.pos = dpos;
                p.dtd = ddtd;
                /* leptris#2281: arm the entity-expansion budget for
                 * this parse — measured against the whole input, which
                 * is the "consumed" figure libxml2 ratios against once
                 * the prolog is read; HUGE lifts it. #2386: the
                 * caller's max_entity_expansion replaces the default
                 * budget when non-zero. */
                if (p.dtd) {
                    leptris_dtd_entity_limits_configure(
                        p.dtd, (size_t)(p.end - p.buf),
                        p.allow_huge_expansion,
                        g_leptris_max_entity_expansion);
                    /* #2544: mark a DTD with content-parsed internal
                     * entities (markup in the replacement text). */
                    p.dtd_frame_mode =
                        !ho_keep_entity_refs &&
                        dp_dtd_has_frame_entities(p.dtd);
                }
            }
                continue;
            }
        }
        else if (next == '?') {
            /* PI: <?target data?> or XML declaration. */
            char* pi_markup = p.pos;
            uint32_t pi_off =
                (ho_line_offsets_ok && p.eframe_count == 0)
                    ? (uint32_t)(p.pos - p.buf) + 1u : 0u;
            p.pos += 2;
            char* target_start = p.pos;
            if (!IS_NAME_START(*p.pos)) goto fail;
            p.pos++;
            dp_scan_name(&p);
            /* NUL-terminate the target by consuming ONE separator
             * byte — but only when there is one. A dataless PI
             * (`<?pi?>`, issue #577) ends the target at the CLOSING
             * '?'; clobbering it would leave nothing for the data
             * scan to find and fail the whole parse. */
            char* data_start = p.pos;
            size_t target_len = (size_t)(p.pos - target_start);
            if (*p.pos == '?' && !p.recover &&
                (p.pos + 1 >= p.end || p.pos[1] != '>')) {
                /* `<?pi? data?>`: a '?' right after PITarget is only
                 * valid as the immediate `?>` close; otherwise S is
                 * required (libxml2 "ParsePI: PI space expected", #2537). */
                snprintf(p.strict_fail_msg, sizeof(p.strict_fail_msg),
                         "ParsePI: PI space expected");
                goto fail;
            }
            if (*p.pos != '?') {
                /* XML 1.0 §2.6: PITarget must be followed by S or `?>`.
                 * libxml2 "ParsePI: PI <target> space expected" (#2537). */
                if (!p.recover && !IS_WS(*p.pos)) {
                    snprintf(p.strict_fail_msg, sizeof(p.strict_fail_msg),
                             "ParsePI: PI space expected");
                    goto fail;
                }
                if (p.recover && !IS_WS(*p.pos)) {
                    /* #2548: libxml2 recover "ParsePI: PI %s space
                     * expected": the non-whitespace byte after the
                     * target is PI data, not a discarded separator.
                     * Copy the target to pool storage so it can be
                     * NUL-terminated without clobbering the data's
                     * first byte. */
                    char* tc = (char*)leptris_pool_alloc(
                        p.pool, target_len + 1);
                    if (!tc) goto fail;
                    memcpy(tc, target_start, target_len);
                    tc[target_len] = '\0';
                    leptris_diag_emit(
                        &p.doc->parse_diags, &p.doc->parse_diag_count,
                        &p.doc->parse_diag_cap, LEPTRIS_DIAG_RECOVER,
                        NULL, "ParsePI: PI %s space expected", tc);
                    target_start = tc;
                } else {
                if (dp_nul(&p, p.pos)) goto fail;
                p.pos++;
                /* consuming the separator may exhaust the buffer
                 * ("     <?xm" — the fuzzer shape): p.pos one past
                 * p.end made p.end - p.pos underflow to SIZE_MAX and
                 * the data memchr below walked off the allocation
                 * (nightly-fuzz crash-aac3c9bb, no-LTO build) */
                if (p.pos >= p.end) goto fail;
                /* XML 1.0 §2.6: the separator S after PITarget is
                 * not part of the data — all of it is skipped
                 * (libxml2 strips the full whitespace run; #2537). */
                while (p.pos < p.end && IS_WS(*p.pos)) p.pos++;
                if (p.pos >= p.end) goto fail;
                data_start = p.pos;
                }
            }
            /* Find the closing '?>' — a '?' in PI data that is not
             * followed by '>' is ordinary data (#2537: <?pi a?b?>). */
            {
                char* q = p.pos;
                for (;;) {
                    q = (char*)memchr(q, '?', (size_t)(p.end - q));
                    if (!q) goto fail;
                    if (q + 1 >= p.end) goto fail;
                    if (q[1] == '>') break;
                    q++;
                }
                p.pos = q;
            }
            if (dp_nul(&p, p.pos)) goto fail; /* NUL-terminate data */
            size_t data_len = p.pos - data_start;
            p.pos += 2;

            /* XML declaration handling (XML 1.0 §2.8): the target
             * "xml" is reserved in any case. Only a lowercase
             * `<?xml ...?>` sitting at the very start of the content
             * (after an optional BOM, before anything else) is a
             * declaration; anywhere else — or any other case
             * spelling — is a well-formedness error (#2537, libxml2
             * error 64 / "Invalid PI name"). RECOVER keeps the
             * construct as an ordinary PI node, matching libxml2's
             * recovered tree. */
            int xml_target_ci =
                target_len == 3 &&
                (target_start[0] == 'x' || target_start[0] == 'X') &&
                (target_start[1] == 'm' || target_start[1] == 'M') &&
                (target_start[2] == 'l' || target_start[2] == 'L');
            int xml_target = (target_len == 3 && target_start[0] == 'x' &&
                              target_start[1] == 'm' &&
                              target_start[2] == 'l');
            int xml_decl_ok = xml_target && !p.had_declaration &&
                              p.depth == 0 && !p.root &&
                              pi_markup == p.doc_start;
            if (xml_target_ci && !xml_decl_ok) {
                if (!p.recover) {
                    snprintf(p.strict_fail_msg, sizeof(p.strict_fail_msg),
                             "%s",
                             xml_target
                                 ? "XML declaration allowed only at the "
                                   "start of the document"
                                 : "Invalid PI name");
                    goto fail;
                }
            } else if (xml_decl_ok) {
                p.had_declaration = 1;
                /* #2604: the canonical fast shapes are valid XMLDecls
                 * by construction (grammar order, exact single-space
                 * separators, version 1.0) — try the table before the
                 * grammar walk so the common
                 * `version="1.0" encoding="UTF-8"` declaration costs
                 * one memcmp instead of being validated byte-wise and
                 * then matched again. The tokenizer path keeps the
                 * strict grammar check. */
                if (dp_decl_canonical(data_start, data_len, &p)) continue;
                if (!p.recover && !dp_xml_decl_valid(data_start, data_len)) {
                    snprintf(p.strict_fail_msg, sizeof(p.strict_fail_msg),
                             "Malformed XML declaration");
                    goto fail;
                }
                /* Parse version/encoding/standalone from data. Values
                 * are NUL-terminated in-place by overwriting the
                 * closing quote; the final heap-strdup is required
                 * because leptris_document_free calls LEPTRIS_FREE on
                 * these fields. */
                char* scan = data_start;
                while (*scan) {
                    while (IS_WS(*scan)) scan++;
                    if (!*scan) break;
                    char* pname = scan;
                    while (*scan && !IS_WS(*scan) && *scan != '=') scan++;
                    size_t pname_len = scan - pname;
                    while (IS_WS(*scan)) scan++;
                    if (*scan != '=') break;
                    scan++;
                    while (IS_WS(*scan)) scan++;
                    if (*scan != '"' && *scan != '\'') break;
                    char q = *scan++;
                    char* pval = scan;
                    while (*scan && *scan != q) scan++;
                    if (*scan != q) break;
                    if (dp_nul(&p, scan)) goto fail;
                    scan++;

                    if (pname_len == 7 && memcmp(pname, "version", 7) == 0) {
                        p.version = pval;
                        if (strcmp(pval, "1.1") == 0) p.xml11 = 1;
                    } else if (pname_len == 8 && memcmp(pname, "encoding", 8) == 0) {
                        p.encoding = pval;
                    } else if (pname_len == 10 && memcmp(pname, "standalone", 10) == 0) {
                        if (strcmp(pval, "yes") == 0) p.standalone = 1;
                        else if (strcmp(pval, "no") == 0) p.standalone = 0;
                    }
                }
                continue;
            }

            LeptrisPINode* pi = (LeptrisPINode*)
                dp_cpi_carve(&p, LEPTRIS_NODE_TYPE_PI);
            if (pi) {
                pi->target = target_start;  /* zero-copy, buf-lifetime */
                pi->data = data_start;
                (void)target_len;
                (void)data_len;
            } else {
                pi = leptris_pi_create(
                    target_start, strlen(target_start),
                    data_start, data_len, pool);
                if (!pi) goto fail;
            }
            pi->base.line = pi_off;
            pi->base.frozen = 1;  /* at creation — TODO 187 */
            if (p.depth > 0) {
                dp_wire_cpi(&p, p.open_stack[p.depth - 1], (LeptrisNode*)pi);
            } else {
                /* Doc-level PI: a tree child of the document node
                 * (#580) — the carved node chains directly. */
                dp_doc_child(&p, (LeptrisNode*)pi);
            }
        }
        else {
            goto fail;
        }
    }
    if (p.eframe_count == 0) break;
    if (dp_pop_entity_frame(&p) < 0) goto fail;
    if (p.eframe_count == 0) ho_page_loop_now = ho_page_loop;
    }

    if (p.depth != 0) {
        if (!p.recover) goto fail;
        /* leptris#1660: elements still open at EOF close
         * implicitly; the tree commits. */
        dp_close_open_elements(&p);
    }
    if (!p.root) goto fail;

    if (dp_commit_doc(&p, doc, pool, arena, apply_dtd_attrs) != 0)
        goto fail;

    dp_stacks_release(&p);
    return doc;

fail:
    /* #2548: RECOVER partial-tree salvage. A parse failure that
     * leaves a tree (a root element was committed) returns the
     * best-effort tree parsed so far instead of NULL (the #547
     * rootless empty-document fallback downstream). Fatal classes
     * never salvage: an entity-expansion limit breach (#2281), a
     * max-depth cap breach (options.max_depth / leptris_set_max_depth),
     * the REJECT_DOCTYPE caller policy, and an arena OOM. */
    if (p.recover && p.root && !p.salvage_blocked && !p.reject_doctype &&
        !(arena && arena->failed)) {
        /* Discard partial entity-expansion chunks the way the frame
         * pop's recover path does, restoring the document buffer. */
        while (p.eframe_count > 0) {
            if (dp_pop_entity_frame(&p) < 0) break;
        }
        if (p.eframe_count == 0) {
            leptris_diag_emit(
                &doc->parse_diags, &doc->parse_diag_count,
                &doc->parse_diag_cap, LEPTRIS_DIAG_RECOVER, NULL,
                "%s", p.strict_fail_msg[0] ? p.strict_fail_msg
                                           : "malformed input");
            dp_close_open_elements(&p);
            if (dp_commit_doc(&p, doc, pool, arena,
                              apply_dtd_attrs) == 0) {
                dp_stacks_release(&p);
                return doc;
            }
        }
    }
    /* TODO.concurrency/01: record the failure position in the
     * thread-local slot so bindings can read leptris_last_error()
     * when leptris_parse_string returns NULL. One composer for the
     * scan failures and the entry-lane gates (#2293): the reason
     * through leptris_set_error, the 1-based line/column of the byte
     * through leptris_set_error_position (issue #510). */
    {
        char* err_buf = p.buf;
        size_t err_end = (size_t)(p.end - p.buf);
        size_t err_pos = p.pos ? (size_t)(p.pos - p.buf) : 0u;
        if (p.eframe_count > 0) {
            /* #2544: inside an entity-content frame the scan buffer is
             * the frame's own pool copy — report the position of the
             * outermost reference in the document input instead. */
            const DPEntityFrame* f0 = &p.eframes[0];
            err_buf = f0->buf;
            err_end = (size_t)(f0->end - f0->buf);
            err_pos = (size_t)(f0->ref_pos - f0->buf);
        }
        leptris_set_parse_error_at(err_buf, err_end, err_pos,
                                   p.strict_fail_msg[0]
                                       ? p.strict_fail_msg
                                       : "malformed input");
    }
    {
        /* Cached env lookup — getenv is a linear environ scan, too
         * costly to repeat on every parse. Benign init race. */
        if (dp_dbg_parse < 0)
            dp_dbg_parse = getenv("LEPTRIS_DEBUG_PARSE") != NULL;
        if (dp_dbg_parse) {
            fprintf(stderr, "dp fail: pos=%ld off=%ld depth=%d arena_used=%zu arena_cap=%zu elem_idx=%zu attr_idx=%zu lt=%zu q=%zu est=%zu attrcap=%zu\n",
                    (long)(p.pos - p.buf), (long)(p.end - p.pos), p.depth,
                    arena ? arena->used : 0, arena ? arena->size : 0,
                    p.elem_count, p.attr_count,
                    lt_count, quote_count, est_elems,
                    attr_est);
        }
    }
    /* The eagerly-built line-break table is malloc'd, not pool-owned
     * — the fail path never reaches leptris_document_free. Free it
     * BEFORE pool_destroy reclaims the doc struct. The parse-diag
     * array is the same: heap-realloc'd (leptris_diag_emit), and a
     * RECOVER diag (e.g. duplicate attribute) can precede the
     * failure — nightly-fuzz leak-75e0ee81, 2304 bytes. */
    {
        leptris_diag_free(&doc->parse_diags, &doc->parse_diag_count,
                          &doc->parse_diag_cap);
    }
    /* The parsed internal-subset DTD is heap-modelled
     * (default_decls realloc, ttdtd_add_attribute) and never
     * transferred to the doc on this path — the success epilogue
     * assigns doc->dtd; without this free the model leaks
     * (nightly-fuzz leak-e3246602, 8 bytes). */
    {
        if (p.dtd) leptris_dtd_free(p.dtd);
    }
    free(doc->line_breaks);
    /* Round 10: the elem_pos journal + lazy index are pool-carved —
     * pool_destroy below reclaims them. */
    leptris_pool_destroy(pool);
    /* elem_block AND doc are pool-allocated — both freed by
     * pool_destroy above. Don't LEPTRIS_FREE(doc) (TODO 154). */
    /* Round 8: scratch/pristine are arena-carved — pool_destroy
     * above already reclaimed them. */
    dp_stacks_release(&p);
    return NULL;
}

/* ============================================================================
 * Interleaved lane — TODO.max-perf/interleaved-parse, slice 1 (#1222).
 *
 * Second parse lane behind LEPTRIS_INTERLEAVED=1 (default OFF): the
 * scan phase ONLY appends to flat streams (element/text records + a
 * flat attr array, pure (off,len) views — no struct stores, no inline
 * NUL-termination, no restore pass), and a cache-sequential post-pass
 * replays the classic lane's exact field stores and wiring
 * (dp_wire_child, dp_split_hash_name, the attr tail, the doc shell).
 * Children are wired in the post-pass's doc-order replay — the
 * stream keeps only each depth's last-child record to chain siblings.
 *
 * Bail-to-classic (never wrong; one extra parse on bailing docs):
 * '<!' / '<?' / '&' anywhere, any xmlns attr, KEEP_ENTITY_REFS or
 * DTDATTR flags, len >= 2GiB, malformed input, depth over limit, OOM.
 * ============================================================================
 */



static int il_push(IlCtx* c, const IlRec* r) {
    if (c->nrec == c->crec) {
        size_t nc = c->crec ? c->crec * 2 : 256;
        IlRec* g = (IlRec*)realloc(c->recs, nc * sizeof(IlRec));
        if (!g) return 0;
        c->recs = g; c->crec = nc;
    }
    c->recs[c->nrec++] = *r;
    return 1;
}

static int il_push_attr(IlCtx* c, const IlAttr* a) {
    if (c->nattr == c->cattr) {
        size_t nc = c->cattr ? c->cattr * 2 : 128;
        IlAttr* g = (IlAttr*)realloc(c->attrs, nc * sizeof(IlAttr));
        if (!g) return 0;
        c->attrs = g; c->cattr = nc;
    }
    c->attrs[c->nattr++] = *a;
    return 1;
}

static int il_ws_only(const char* p, size_t n) {
    for (size_t q = 0; q < n; q++)
        if (!IS_WS(p[q])) return 0;
    return 1;
}

/* Stream phase: 1 = parsed (root_out/trail set), 0 = bail. */
/* Slice 2: il_scan reads the SCRATCH copy (65-byte NUL runway
 * past len), so scans stop on the sentinel instead of paying a
 * bounds test per byte — classic's endgame discipline. Inline
 * probes of up to 48 bytes are safe: start <= len means
 * start+48 <= len+48 < len+65. */
static LEPTRIS_ALWAYS_INLINE size_t il_name_end(const char* s,
                                                size_t j) {
    const char* p = s + j;
    for (;;) {
        char c = p[0];
        if (DP_UNLIKELY(!IS_NAME_CHAR(c))) break;
        c = p[1];
        if (DP_UNLIKELY(!IS_NAME_CHAR(c))) { p += 1; break; }
        c = p[2];
        if (DP_UNLIKELY(!IS_NAME_CHAR(c))) { p += 2; break; }
        c = p[3];
        if (DP_UNLIKELY(!IS_NAME_CHAR(c))) { p += 3; break; }
        p += 4;
    }
    return (size_t)(p - s);
}

/* leptris#1577: the IL scan's depth stacks sized to the configured
 * max depth (fixed 256 before — same overflow class as the classic
 * lane). The wrapper owns the block so every body exit is covered. */
static int il_stacks_init(IlCtx* c, size_t cap) {
    if (cap <= LEPTRIS_IL_MAX_DEPTH) {
        c->open = c->open_buf;
        c->last_child = c->last_child_buf;
        c->space = c->space_buf;
        c->stack_heap = NULL;
        return 1;
    }
    unsigned char* blk = (unsigned char*)malloc(
        2u * cap * sizeof(uint32_t) + cap);
    if (!blk) return 0;
    c->open = (uint32_t*)blk;
    c->last_child = (uint32_t*)(blk + cap * sizeof(uint32_t));
    c->space = (int8_t*)(blk + 2u * cap * sizeof(uint32_t));
    c->stack_heap = blk;
    return 1;
}

static void il_stacks_release(IlCtx* c) {
    free(c->stack_heap);
    c->stack_heap = NULL;
}

int leptris_il_scan(char* s, size_t len, int drop_ws, IlCtx* c,
                    uint32_t* root_out, size_t* trail_off,
                    size_t* trail_len);

static int il_scan_body(char* s, size_t len, int drop_ws, IlCtx* c,
                   uint32_t* root_out, size_t* trail_off,
                   size_t* trail_len) {
    const char* send = s + len;
    size_t i = 0;
    const int line_ok = len < 0x7FFFFFFFu;
    *root_out = IL_NONE;
    *trail_off = *trail_len = 0;

    if (len >= 3 && (unsigned char)s[0] == 0xEF &&
        (unsigned char)s[1] == 0xBB && (unsigned char)s[2] == 0xBF)
        i = 3;
    while (IS_WS(s[i])) i++;   /* prolog ws — dropped (NUL stops) */
    if (i >= len) return 0;

    for (;;) {
        /* ----- open tag at s[i] == '<' ----- */
        if (i + 1 >= len) return 0;
        char k = s[i + 1];
        if (k == '!' || k == '?') return 0;
        size_t j = i + 1;
        if (!IS_NAME_START(s[j])) return 0;
        size_t n0 = j;
        j = il_name_end(s, j);
        size_t nl = j - n0;

        IlRec r;
        r.kind = 0;
        r.self_closing = 0;
        r.open_prefixed = 0;
        r.elem_end = 0;
        r.off = (uint32_t)n0;
        r.len = (uint32_t)nl;
        r.line = line_ok ? (uint32_t)i + 1u : 0u;
        r.parent = c->depth ? c->open[c->depth - 1] : IL_NONE;
        r.has_open_parent = c->depth ? 1u : 0u;
        r.next_sib = IL_NONE;
        r.first_attr = IL_NONE;
        if (nl >= 3)
            for (size_t q = n0; q < n0 + nl; q++)
                if (s[q] == ':') { r.open_prefixed = 1; break; }

        uint32_t acount = 0;
        /* #2591: xml:space override (libxml2 space state). */
        int attr_space = DP_SPACE_UNSET;
        for (;;) {
            while (IS_WS(s[j])) j++;
            if (s[j] == '>') { j++; break; }
            if (s[j] == '/' && s[j + 1] == '>') {
                j += 2; r.self_closing = 1; break;
            }
            if (!IS_NAME_START(s[j])) return 0;
            size_t a0 = j;
            j = il_name_end(s, j);
            size_t al = j - a0;
            if (al >= 5 && s[a0] == 'x' && s[a0 + 1] == 'm' &&
                s[a0 + 2] == 'l' && s[a0 + 3] == 'n' &&
                s[a0 + 4] == 's')
                return 0;   /* xmlns — classic owns ns machinery */
            while (IS_WS(s[j])) j++;
            if (s[j] != '=') return 0;
            j++;
            while (IS_WS(s[j])) j++;
            if (s[j] != '"' && s[j] != '\'') return 0;
            char qc = s[j++];
            size_t v0 = j;
            /* FUSED value scan (classic TODO 184 shape): 48 bytes
             * inline catching quote/&/ws in one pass, then memchr
             * for the quote + SIMD '&' check over the tail. The
             * scratch runway makes the 48B probe unconditionally
             * safe. '&' = bail (classic owns entities). */
            uint32_t aws = 0;
            const char* q = s + v0;
            const char* vend = NULL;
            while (q < s + v0 + 48) {
                char v = *q;
                if (v == qc) { vend = q; goto vdone; }
                if (v == '&') return 0;
                if (v == '\t' || v == '\n' || v == '\r') aws = 1;
                q++;
            }
            if (q >= send) return 0;   /* ran to the sentinel */
            vend = (const char*)memchr(q, qc, (size_t)(send - q));
            if (!vend) return 0;
            if (q < vend &&
                leptris_text_contains(q, (size_t)(vend - q), '&'))
                return 0;
            for (const char* w = q; w < vend; w++) {
                if (*w == '\t' || *w == '\n' || *w == '\r') {
                    aws = 1;
                    break;
                }
            }
        vdone:
            ;
            size_t vl = (size_t)(vend - (s + v0));
            j = (size_t)(vend - s) + 1;
            IlAttr a = { (uint32_t)a0, (uint32_t)al,
                         (uint32_t)v0, (uint32_t)vl, aws };
            /* XML 1.0 §3.1: duplicate attributes are a fatal error —
             * the classic lane reports "Attribute %s redefined" and
             * the SAX callback path records an ERROR event, but the
             * record table has no error channel. A dup-containing
             * document is therefore outside the scannable subset:
             * bail so callers fall back to the callback path (#281,
             * leptris-ruby#331 adoption). Same-element prior attrs
             * are the contiguous range [r.first_attr, nattr). */
            if (acount > 0) {
                for (uint32_t k = r.first_attr; k < (uint32_t)c->nattr;
                     k++) {
                    const IlAttr* p = &c->attrs[k];
                    if (p->name_len == (uint32_t)al &&
                        memcmp(s + p->name_off, s + a0, al) == 0)
                        return 0;
                }
            }
            if (drop_ws && al == 9 &&
                memcmp(s + a0, "xml:space", 9) == 0) {
                /* libxml2 xmlParseAttribute2: exact "preserve" /
                 * "default"; any other value leaves the state as
                 * inherited. The scan bails on '&', so no character
                 * reference needs expanding here. */
                if (vl == 8 && memcmp(s + v0, "preserve", 8) == 0)
                    attr_space = DP_SPACE_PRESERVE;
                else if (vl == 7 && memcmp(s + v0, "default", 7) == 0)
                    attr_space = DP_SPACE_DEFAULT;
            }
            if (!il_push_attr(c, &a)) return 0;
            if (acount == 0) r.first_attr = (uint32_t)(c->nattr - 1);
            acount++;
        }
        r.attr_count = acount;
        r.start_tag_end = line_ok ? (uint32_t)j : 0u;
        if (r.self_closing) r.elem_end = r.start_tag_end;
        if (!il_push(c, &r)) return 0;
        uint32_t ri = (uint32_t)(c->nrec - 1);
        /* names stay as NUL'd views into scratch (post-pass) */
        if (r.has_open_parent && c->last_child[c->depth - 1] != IL_NONE)
            c->recs[c->last_child[c->depth - 1]].next_sib = ri;
        c->last_child[c->depth - 1] = ri;

        if (!r.self_closing) {
            int max_depth = g_leptris_max_depth > 0
                ? g_leptris_max_depth : DP_MAX_DEPTH;
            if (c->depth >= max_depth) return 0;
            c->open[c->depth] = ri;
            c->last_child[c->depth] = IL_NONE;
            if (drop_ws) {
                /* #2591: libxml2 spacePush — inherit the parent's
                 * state; the element's xml:space overrides it. */
                int sp = (c->depth == 0)
                    ? DP_SPACE_UNSET : c->space[c->depth - 1];
                if (attr_space != DP_SPACE_UNSET) sp = attr_space;
                c->space[c->depth] = (int8_t)sp;
            }
            c->depth++;
        } else if (c->depth == 0) {
            *root_out = ri;
            size_t t0 = j;
            while (IS_WS(s[j])) j++;
            if (s[j] != '\0') return 0;
            *trail_off = t0; *trail_len = j - t0;
            return 1;
        }

        /* ----- content until the matching close ----- */
        for (;;) {
            size_t t0 = j;
            /* FUSED text scan: 48 bytes inline for '<'/'&' (the
             * common text run is short), then memchr('<') + SIMD
             * '&' over the tail. '&' = bail (classic owns entities).
             * #2545: a literal ']' in text also bails — classic owns
             * the strict ']]>' CharData verdict (the record table has
             * no error channel). */
            const char* tq = s + t0;
            const char* tend = NULL;
            while (tq < s + t0 + 48) {
                char v = *tq;
                if (v == '<') { tend = tq; goto tdone; }
                if (v == '&') return 0;
                if (v == ']') return 0;
                tq++;
            }
            if (tq >= send) return 0;   /* ran to the sentinel */
            tend = (const char*)memchr(tq, '<', (size_t)(send - tq));
            if (!tend) return 0;
            if (tq < tend &&
                (leptris_text_contains(tq, (size_t)(tend - tq), '&') ||
                 leptris_text_contains(tq, (size_t)(tend - tq), ']')))
                return 0;
        tdone:
            ;
            size_t tl = (size_t)(tend - (s + t0));
            j = (size_t)(tend - s);
            int keep_text = 1;
            if (tl > 0 && drop_ws && il_ws_only(s + t0, tl)) {
                /* #2511/#2591/#2605: libxml2 areBlanks heuristic —
                 * a blank run is content in PRESERVE state;
                 * otherwise it survives only as a whitespace-only
                 * element's closing content (no kept children yet,
                 * markup is the closing tag), after a text child
                 * (last kept child), or when the first kept child is
                 * text. Dropped blank runs are not children. */
                int d = c->depth - 1;
                int sp = c->space[d];
                if (sp == DP_SPACE_PRESERVE) {
                    keep_text = 1;
                } else if (c->last_child[d] == IL_NONE) {
                    keep_text = (j + 1 < len && s[j + 1] == '/');
                } else if (c->recs[c->last_child[d]].kind == 1) {
                    keep_text = 1;
                } else {
                    /* Records are pre-order: an element with children
                     * has its first kept child at open + 1. */
                    keep_text = (c->recs[c->open[d] + 1].kind == 1);
                }
            }
            if (tl > 0 && keep_text) {
                IlRec tr;
                tr.kind = 1;
                tr.self_closing = 0;
                tr.open_prefixed = 0;
                tr.start_tag_end = 0;
                tr.elem_end = 0;
                tr.first_attr = IL_NONE;
                tr.attr_count = 0;
                tr.off = (uint32_t)t0;
                tr.len = (uint32_t)tl;
                tr.parent = c->open[c->depth - 1];
                tr.has_open_parent = 1;
                tr.next_sib = IL_NONE;
                tr.line = line_ok ? (uint32_t)t0 + 1u : 0u;
                if (!il_push(c, &tr)) return 0;
                uint32_t ti = (uint32_t)(c->nrec - 1);
                if (c->last_child[c->depth - 1] != IL_NONE)
                    c->recs[c->last_child[c->depth - 1]].next_sib = ti;
                c->last_child[c->depth - 1] = ti;
            }
            if (j + 1 >= len) return 0;
            char ck = s[j + 1];
            if (ck == '!' || ck == '?') return 0;
            if (ck != '/') {
                i = j;          /* nested open tag */
                break;          /* -> outer loop */
            }
            size_t cs = j + 2;
            if (!IS_NAME_START(s[cs])) return 0;
            size_t c0 = cs;
            cs = il_name_end(s, cs);
            size_t ccl = cs - c0;
            while (IS_WS(s[cs])) cs++;
            if (s[cs] != '>') return 0;
            cs++;
            if (c->depth == 0) return 0;
            uint32_t or_ = c->open[c->depth - 1];
            IlRec* o = &c->recs[or_];
            const char* cl = s + c0;
            size_t cll = ccl;
            if (o->open_prefixed) {
                const char* colon =
                    (const char*)memchr(s + c0, ':', ccl);
                if (colon) {
                    cll = ccl - (size_t)(colon + 1 - (s + c0));
                    cl = colon + 1;
                }
            }
            if ((size_t)o->len != cll ||
                memcmp(s + o->off, cl, cll) != 0)
                return 0;
            o->elem_end = line_ok ? (uint32_t)cs : 0u;
            c->depth--;
            if (c->depth == 0) {
                *root_out = or_;
                size_t t0b = cs;
                while (IS_WS(s[cs])) cs++;
                if (s[cs] != '\0') return 0;
                *trail_off = t0b; *trail_len = cs - t0b;
                return 1;
            }
            j = cs;             /* continue content at this depth */
        }
    }
}

int leptris_il_scan(char* s, size_t len, int drop_ws, IlCtx* c,
                    uint32_t* root_out, size_t* trail_off,
                    size_t* trail_len) {
    size_t dcap = g_leptris_max_depth > 0
        ? (size_t)g_leptris_max_depth : (size_t)LEPTRIS_IL_MAX_DEPTH;
    if (!il_stacks_init(c, dcap)) return 0;
    int ok = il_scan_body(s, len, drop_ws, c, root_out, trail_off,
                          trail_len);
    il_stacks_release(c);
    return ok;
}


/* Post-pass: build the public tree from the streams, replaying the
 * classic lane's exact stores. Returns NULL on OOM (caller frees). */
static struct leptris_document* dp_il_build(
    char* scratch, size_t len, IlCtx* c, uint32_t root_rec,
    size_t trail_off, size_t trail_len, int drop_ws) {

    /* scratch (with its NUL runway) is caller-built and becomes the
     * document's parse_scratch; pristine is the immutable copy. */
    char* pristine = (char*)malloc(len + 1);
    if (!pristine) goto oom_early;
    memcpy(pristine, scratch, len);
    pristine[len] = '\0';

    {
    size_t need = c->nrec * sizeof(struct leptris_element) +
                  c->nrec * sizeof(LeptrisTextNode) +
                  c->nattr * sizeof(struct leptris_attribute) +
                  ((sizeof(LeptrisMemoryPool) + 15u) & ~(size_t)15u) +
                  8 * 1024 + 64 * 1024;
    LeptrisArena* arena = leptris_arena_create(need);
    if (!arena) goto oom_early;
    LeptrisMemoryPool* pool = leptris_pool_create_arena_backed(arena, 1);
    if (!pool) { leptris_arena_destroy(arena); goto oom_early; }

    struct leptris_document* doc =
        (struct leptris_document*)leptris_pool_alloc(
            pool, sizeof(struct leptris_document));
    if (!doc) goto oom_pool;
    /* Construction zeroing (#2459: skips the lazy mutation-tail
     * cache and the error buffer's body). */
    leptris_doc_storage_zero(doc);
    doc->doc_pool_allocated = 1;
    doc->strict_mode = g_leptris_strict_mode;
    doc->pool = pool;
    doc->page_base = leptris_pool_get_base(pool);
    doc->ref_count = 1;
    doc->xml_buffer = pristine;
    doc->xml_buffer_len = len;
    doc->xml_buffer_needs_free = 1;
    doc->xml_buffer_slack = 0u;
    doc->parse_scratch = scratch;

    /* line-breaks table (classic parity) */
    if (len < 0x7FFFFFFFu) {
        size_t cap = 256, n_ = 0;
        uint32_t* brks = (uint32_t*)malloc(cap * sizeof(uint32_t));
        if (!brks) goto oom_pool;
        for (size_t q = 0; q < len; q++) {
            /* PRISTINE, not scratch: dp_nul may have overwritten a
             * newline that terminated a name/value in the scratch —
             * the table must count the INPUT's newlines (the
             * NewlineTerminatedNameNeedsPristine pin caught the
             * scratch scan: <t/> after a newline-terminated name
             * resolved one line low). With the A3d skip (valws==0)
             * pristine aliases the scratch and holds no newlines,
             * so the table is empty and every query answers line 1. */
            if (scratch[q] != '\n') continue; /* FALSIFICATION */
            if (n_ == cap) {
                cap *= 2;
                uint32_t* g = (uint32_t*)realloc(
                    brks, cap * sizeof(uint32_t));
                if (!g) { free(brks); goto oom_pool; }
                brks = g;
            }
            brks[n_++] = (uint32_t)q;
        }
        doc->line_breaks = brks;
        doc->line_break_count = n_;
    }

    /* Bulk struct blocks, exact counts. */
    struct leptris_element* eblk = NULL;
    LeptrisTextNode* tblk = NULL;
    struct leptris_attribute* ablk = NULL;
    size_t nelem = 0, ntext = 0;
    if (c->nrec) {
        eblk = (struct leptris_element*)leptris_pool_alloc(
            pool, c->nrec * sizeof(struct leptris_element));
        if (!eblk) goto oom_pool;
        memset(eblk, 0, c->nrec * sizeof(struct leptris_element));
        tblk = (LeptrisTextNode*)leptris_pool_alloc(
            pool, c->nrec * sizeof(LeptrisTextNode));
        if (!tblk) goto oom_pool;
        memset(tblk, 0, c->nrec * sizeof(LeptrisTextNode));
    }
    if (c->nattr) {
        ablk = (struct leptris_attribute*)leptris_pool_alloc(
            pool, c->nattr * sizeof(struct leptris_attribute));
        if (!ablk) goto oom_pool;
        memset(ablk, 0, c->nattr * sizeof(struct leptris_attribute));
    }
    /* Pool string arena for element names (writable — split_hash
     * NULs the colon there, as classic does on its copies). */

    DParser pp;
    memset(&pp, 0, sizeof(pp));
    pp.pool = pool;
    pp.doc = doc;

    /* struct map + per-record last-child STRUCT (for dp_wire_child's
     * last_child_stack) and depths. */
    LeptrisNode** smap = (LeptrisNode**)calloc(
        c->nrec ? c->nrec : 1, sizeof(LeptrisNode*));
    uint32_t* rdepth = (uint32_t*)calloc(
        c->nrec ? c->nrec : 1, sizeof(uint32_t));
    LeptrisNode** lc = (LeptrisNode**)calloc(
        c->nrec ? c->nrec : 1, sizeof(LeptrisNode*));
    if (!smap || !rdepth || !lc) {
        free(smap); free(rdepth); free(lc); goto oom_pool;
    }
    /* Depth-stack indirection (leptris#1577): record depths are not
     * bounded by DP_MAX_DEPTH here — the replay indexes
     * last_child_stack by them. Size the stacks to the document. */
    /* Depth computation FIRST: the sizing scan below reads
     * rdepth — computed here, before the max is taken (the sizing
     * pass originally ran on the zero-filled array and sized the
     * stacks to 1, so every deep replay overflowed the in-struct
     * buffers — the exact class this PR fixes). */
    for (size_t i = 0; i < c->nrec; i++) {
        rdepth[i] = (c->recs[i].parent == IL_NONE)
            ? 0 : rdepth[c->recs[i].parent] + 1;
    }
    uint32_t il_max_d = 0;
    for (size_t i = 0; i < c->nrec; i++) {
        if (rdepth[i] > il_max_d) il_max_d = rdepth[i];
    }
    if (!dp_stacks_init(&pp, (size_t)il_max_d + 1)) {
        free(smap); free(rdepth); free(lc); goto oom_pool;
    }

    for (size_t i = 0; i < c->nrec; i++) {
        IlRec* r = &c->recs[i];
        if (r->kind == 0) {
            LeptrisElement e = &eblk[nelem++];
            e->base.type = LEPTRIS_NODE_TYPE_ELEMENT;
            e->base.line = r->line;
            e->base.frozen = 1;
            if (r->start_tag_end)
                leptris_elem_pos_record(doc, e, r->start_tag_end,
                                        r->elem_end);
            /* Element name as a NUL'd scratch view — the byte
             * after the name (ws/'>'/'/') is dead after the scan,
             * same as attr names/values. Removes the per-element
             * name memcpy + the packed region. */
            scratch[r->off + r->len] = '\0';
            dp_split_hash_name(&pp, e, scratch + r->off, r->len);

            /* attrs: dup first-wins + wiring (classic tail).
             * attr_count counts WIRED attrs only — the dup path
             * returns before the classic counter increment. */
            if (r->first_attr != IL_NONE) {
                uint32_t wired = 0;
                struct leptris_attribute* tail = NULL;
                /* #2233: per-element journal resets — the raw-view
                 * chain restarts per element exactly as the classic
                 * lane's dp_parse_attrs does (raw_last NULL lands the
                 * first entry on cache->raw_attrs; cur_elem_cache is
                 * the parked per-element ns_cache). */
                pp.raw_last = NULL;
                pp.cur_elem_cache = NULL;
                for (uint32_t ai = 0; ai < r->attr_count; ai++) {
                    IlAttr* a = &c->attrs[r->first_attr + ai];
                    struct leptris_attribute* at =
                        &ablk[r->first_attr + ai];
                    /* NUL the name's trailing '=' in scratch —
                     * accessors like attr_cname read it as a C
                     * string; views alone aren't enough (RNG/CLI
                     * diag text shipped "version='1"). The byte is
                     * dead after the stream scan, so the write is
                     * free. */
                    scratch[a->name_off + a->name_len] = '\0';
                    at->name_view = leptris_sv_from_ptr(
                        scratch + a->name_off, a->name_len);
                    if (a->has_ws) {
                        char* norm = (char*)leptris_pool_alloc(
                            pool, a->val_len + 1);
                        if (!norm) { free(smap); free(rdepth);
                                     free(lc); goto oom_pool; }
                        /* §2.11 (#326): CRLF is ONE line break — one
                         * space, same collapse as the classic lane. */
                        size_t nw = 0;
                        for (uint32_t w = 0; w < a->val_len; w++) {
                            char ch = scratch[a->val_off + w];
                            if (ch == '\r') {
                                norm[nw++] = ' ';
                                if (w + 1 < a->val_len &&
                                    scratch[a->val_off + w + 1] == '\n')
                                    w++;
                            } else {
                                norm[nw++] = (ch == '\t' || ch == '\n')
                                                 ? ' ' : ch;
                            }
                        }
                        norm[nw] = '\0';
                        /* #2233: the raw view (journaled below) points
                         * at the SOURCE bytes, pre-normalization —
                         * NUL the closing quote so the borrowed view
                         * is strlen-safe, same discipline as the name
                         * NUL above (classic NULs both in its scratch;
                         * the byte is dead after the stream scan). */
                        scratch[a->val_off + a->val_len] = '\0';
                        leptris_attr_value_set_heap(
                            at, leptris_sv_from_cstr(norm));
                    } else {
                        scratch[a->val_off + a->val_len] = '\0';
                        leptris_attr_value_set_heap(
                            at, leptris_sv_from_ptr(
                                scratch + a->val_off, a->val_len));
                    }
                    at->name_hash = 0;  /* lazy-hash sentinel */
                    at->ns_cache_off = 0;
                    at->next_cp = 0;
                    /* #542 ns side-cache stamp, parity with the
                     * classic lane's fused pass: prefixed attrs
                     * carry prefix + owner so the namespace
                     * accessors resolve. Without it xml:space and
                     * every declared prefix read as no-namespace
                     * (#1295). The lane bails on xmlns, so any
                     * colon here is a genuine namespaced attr. The
                     * split is the classic lane's rule (common/qname.h,
                     * leptris#2302), second colon and all; the name is
                     * NUL-terminated in the scratch here. */
                    {
                        char* anm = scratch + a->name_off;
                        const char* acolon =
                            leptris_qname_separator(anm, a->name_len);
                        if (acolon) {
                            if (dp_local_has_colon(
                                    acolon + 1,
                                    a->name_len -
                                        (size_t)(acolon - anm) - 1)) {
                                char* sep = (char*)acolon;
                                char saved = *sep;
                                *sep = '\0';
                                dp_note_multicolon(&pp, anm, sep + 1);
                                *sep = saved;
                            }
                            struct leptris_attr_ns_cache* nc =
                                (struct leptris_attr_ns_cache*)
                                    leptris_pool_alloc(pool, sizeof(*nc));
                            if (nc) {
                                memset(nc, 0, sizeof(*nc));
                                size_t pl = (size_t)(acolon - anm);
                                char* pfx = (char*)leptris_pool_alloc(
                                    pool, pl + 1);
                                if (pfx) {
                                    memcpy(pfx, anm, pl);
                                    pfx[pl] = '\0';
                                    nc->prefix = pfx;
                                }
                                nc->owner_elem = e;
                                attr_set_ns_cache(at, nc);
                            }
                        }
                    }
                    /* dup detection — first wins (#1200) */
                    int dup = 0;
                    for (struct leptris_attribute* d =
                             leptris_element_get_first_attribute(e);
                         d; d = leptris_attr_next(d)) {
                        if (d->name_view.length == a->name_len &&
                            d->name_view.data[0] ==
                                scratch[a->name_off] &&
                            memcmp(d->name_view.data,
                                   scratch + a->name_off,
                                   a->name_len) == 0) {
                            dup = 1;
                            break;
                        }
                    }
                    if (dup) {
                        if (doc) {
                            char qn[130];
                            size_t ql = a->name_len < 129
                                ? a->name_len : 129;
                            memcpy(qn, scratch + a->name_off, ql);
                            qn[ql] = '\0';
                            leptris_diag_emit(
                                &doc->parse_diags,
                                &doc->parse_diag_count,
                                &doc->parse_diag_cap,
                                LEPTRIS_DIAG_RECOVER, NULL,
                                "Attribute %s redefined", qn);
                        }
                        continue;
                    }
                    if (!tail) {
                        e->first_attribute_off =
                            leptris_compact_int32_encode_inline(
                                e, at, &e->first_attribute_off);
                    } else {
                        leptris_attr_set_next(tail, at);
                    }
                    tail = at;
                    wired++;
                    /* #2233: the raw-view journal — the classic lane
                     * registers every wired attr in dp_add_attr_inline
                     * (fused, round 9); the replay skipped it, so
                     * leptris_element_attributes_raw returned 0 on
                     * interleaved-built trees. WIRED attrs only (the
                     * dup path continued above — neither surface sees
                     * a dup), raw SOURCE views, source order. */
                    if (dp_raw_attr(&pp, e, scratch + a->name_off,
                                    a->name_len, scratch + a->val_off,
                                    a->val_len) != 0) {
                        free(smap); free(rdepth); free(lc);
                        goto oom_pool;
                    }
                }
                elem_attr_count_set(e, wired);
            }

            smap[i] = (LeptrisNode*)e;
            if (r->parent != IL_NONE) {
                pp.depth = (int)rdepth[r->parent] + 1;
                pp.last_child_stack[pp.depth - 1] = lc[r->parent];
                dp_wire_child(&pp,
                    (LeptrisElement)smap[r->parent], (LeptrisNode*)e);
                lc[r->parent] = (LeptrisNode*)e;
            } else {
                doc->root = e;
                doc->new_dom_root = e;
            }
        } else {
            LeptrisTextNode* tn = &tblk[ntext++];
            const char* content = scratch + r->off;
            size_t content_len = r->len;
            scratch[r->off + r->len] = '\0';
            /* §2.11 (#326), interleaved lane: same pre-expansion
             * CRLF/CR -> LF normalization as the classic lane;
             * CR-free runs stay in scratch. */
            if (memchr(content, '\r', content_len)) {
                char* norm =
                    (char*)leptris_pool_alloc(pool, content_len + 1);
                if (!norm) { free(smap); free(rdepth);
                             free(lc); goto oom_pool; }
                char* w = norm;
                const char* rr = content;
                const char* r_end = content + content_len;
                while (rr < r_end) {
                    if (*rr == '\r') {
                        *w++ = '\n';
                        if (rr + 1 < r_end && rr[1] == '\n') rr++;
                    } else {
                        *w++ = *rr;
                    }
                    rr++;
                }
                *w = '\0';
                content = norm;
                content_len = (size_t)(w - norm);
            }
            tn->base.type = LEPTRIS_NODE_TYPE_TEXT;
            tn->base.frozen = 1;
            tn->base.line = r->line;
            leptris_textnode_set_content_ptr_doc(tn, content,
                                               content_len, doc);
            tn->content_len = (uint32_t)content_len;
            /* (slice 4: pool/borrowed fields gone; the il scratch
             * run is already NUL-terminated at carve) */
            tn->parent_off = 0;
            tn->next_sibling_off = 0;
            /* moxml#401: carve-time stamp (see the text carve). */
            tn->owner_doc_off =
                doc ? leptris_compact_int32_encode_doc(tn, doc,
                                                       &tn->owner_doc_off,
                                                       doc)
                    : 0;
            smap[i] = (LeptrisNode*)tn;
            pp.depth = (int)rdepth[r->parent] + 1;
            pp.last_child_stack[pp.depth - 1] = lc[r->parent];
            dp_wire_child(&pp,
                (LeptrisElement)smap[r->parent], (LeptrisNode*)tn);
            lc[r->parent] = (LeptrisNode*)tn;
        }
    }

    /* doc-children chain: root (+ trailing top-level ws text) */
    {
        LeptrisNode* rn = smap[root_rec];
        doc->doc_children_head = rn;
        doc->doc_children_tail = rn;
        /* trailing doc-level ws: classic trims it after the loop —
         * not chained. (trail_off/trail_len retained for slices 3+
         * if the #580 chain parity ever needs it.) */
        (void)trail_off; (void)trail_len;
    }

    leptris_root_doc_attach_parse_root(doc->root, doc);
    dp_stacks_release(&pp);
    free(smap); free(rdepth); free(lc);
    return doc;

oom_pool:
    /* Reached only at/after the replay's DParser init — the init
     * failure path leaves stack_heap NULL, so the release is safe. */
    dp_stacks_release(&pp);
    leptris_pool_destroy(pool);
    free(scratch);
    free(pristine);
    return NULL;
    }
oom_early:
    free(scratch);
    free(pristine);
    return NULL;
}

/* Public-gate: the interleaved lane try. NULL = bail to classic. */
int leptris_il_run(const char* xml, size_t len, int drop_ws,
                   IlCtx* c, char** scratch_out, uint32_t* root_out) {
    *scratch_out = NULL;
    c->recs = NULL;
    c->attrs = NULL;
    c->nrec = c->crec = c->nattr = c->cattr = 0;
    c->depth = 0;
    if (!xml || len == 0 || len >= 0x7FFFFFFFu) return 0;

    char* scratch = (char*)malloc(len + 65);
    if (!scratch) return 0;
    memcpy(scratch, xml, len);
    memset(scratch + len, 0, 65);

    memset(c, 0, sizeof(*c));
    /* Same upfront-capacity policy as dp_il_try slice 3a. */
    c->crec = len / 24 + 64;
    c->recs = (IlRec*)malloc(c->crec * sizeof(IlRec));
    c->cattr = len / 48 + 32;
    c->attrs = (IlAttr*)malloc(c->cattr * sizeof(IlAttr));
    if (!c->recs || !c->attrs) {
        leptris_il_run_free(c, scratch);
        return 0;
    }
    size_t toff, tlen;
    if (!leptris_il_scan(scratch, len, drop_ws, c, root_out, &toff,
                         &tlen)) {
        if (getenv("LEPTRIS_PROBE_IL"))
            fprintf(stderr, "IL FALLBACK: il_scan rejected len=%zu\n", len);
        leptris_il_run_free(c, scratch);
        return 0;
    }
    *scratch_out = scratch;
    return 1;
}

void leptris_il_run_free(IlCtx* c, char* scratch) {
    free(c ? c->recs : NULL);
    free(c ? c->attrs : NULL);
    if (c) { c->recs = NULL; c->attrs = NULL; }
    free(scratch);
}

/* Env-gate memo: getenv is a LOCKED LINEAR environ scan, and the
 * gate runs on EVERY parse — ~100-200ns, 5-8% of a small-doc
 * parse (the old comment assumed ~ms parses). Memoized per
 * process; the interleaved tests toggle the env per-case and bump
 * the memo through leptris_dp_env_cache_reset() (the CI forced
 * gate sets the env before process start).
 *
 * Once-init discipline: the fast path is a single acquire load.
 * Racing first parses serialize on the mutex, so only one getenv
 * pair runs; the release store of the ready flag publishes the
 * plain-field writes below to every reader. The old "benign race
 * on the one-word inited flag" was neither benign under TSAN
 * (halt_on_error flags the unsynchronized read — found by the
 * ci/tsan lane) nor under reset: a reset landing between the flag
 * write and a reader could publish a torn memo. A reset racing a
 * first-parse init still resolves safely: the init's env reads
 * happen after the test's setenv, so what it publishes is already
 * fresh, and the next parse re-reads either way. */
static struct {
    int interleaved;
    size_t min_len;
    int page_loop;
} dp_env_memo;

static leptris_mutex_t g_dp_env_lock = LEPTRIS_MUTEX_INIT;
/* Ready gate — never read or written directly; only via the
 * helpers below. long (not int): MSVC's _Interlocked family is
 * declared on long*, and long is 32-bit on every Windows target.
 * Portability per root_doc_map.c: __atomic on GCC/Clang,
 * _Interlocked on MSVC. */
static long g_dp_env_ready;

#if defined(_MSC_VER)
#include <intrin.h>
static int dp_env_ready_load(void) {
    return _InterlockedCompareExchange(&g_dp_env_ready, 0, 0);
}
static void dp_env_ready_store(int v) {
    _InterlockedExchange(&g_dp_env_ready, v);
}
#else
static int dp_env_ready_load(void) {
    return __atomic_load_n(&g_dp_env_ready, __ATOMIC_ACQUIRE);
}
static void dp_env_ready_store(int v) {
    __atomic_store_n(&g_dp_env_ready, v, __ATOMIC_RELEASE);
}
#endif

void leptris_dp_env_cache_reset(void) {
    dp_env_ready_store(0);
    /* #2459: re-arm the LEPTRIS_DEBUG_PARSE memo with the rest of the
     * cached environment, so the arena-pin specs can arm the record
     * path mid-process. */
    dp_dbg_parse = -1;
}

/* #2459 test hooks: the span the last direct parse reserved, and
 * whether the parse outgrew it (leptris_arena.failed is sticky — set
 * by the first request the sized span could not serve, which the pool
 * then answered from its growth chain / an extension block). Written
 * only under LEPTRIS_DEBUG_PARSE; both read 0 on the ambient path. */
size_t leptris_dp_last_arena_cap(void) { return dp_dbg_arena_cap; }
int leptris_dp_last_arena_spilled(void) { return dp_dbg_arena_spilled; }

static void dp_env_memo_init(void) {
    const char* gate = getenv("LEPTRIS_INTERLEAVED");
    dp_env_memo.interleaved = gate && *gate;
    const char* mins = getenv("LEPTRIS_IL_MIN");
    size_t min_len = 64 * 1024;
    if (mins && *mins) {
        long mv = strtol(mins, NULL, 10);
        if (mv > 0) min_len = (size_t)mv;
        else min_len = 0;   /* explicit 0 disables */
    }
    dp_env_memo.min_len = min_len;
    /* #2352 phase 2/4 (LEPTRIS_PAGE_LOOP, default ON since 1.10.0):
     * register-promoted page loop over the phase-1 per-kind bump
     * pages. LEPTRIS_PAGE_LOOP=0 selects the classic lane for
     * bisection. */
    const char* ploop = getenv("LEPTRIS_PAGE_LOOP");
    dp_env_memo.page_loop = !(ploop && ploop[0] == '0');
}

/* Slow path: first parse after process start (or after a reset).
 * The mutex makes racing first parses run the getenv pair once;
 * the loser re-checks under the lock and skips straight to use. */
static void dp_env_memo_ensure(void) {
    LEPTRIS_MUTEX_LOCK(&g_dp_env_lock);
    if (!dp_env_ready_load()) {
        dp_env_memo_init();
        dp_env_ready_store(1);
    }
    LEPTRIS_MUTEX_UNLOCK(&g_dp_env_lock);
}

static LEPTRIS_ALWAYS_INLINE int dp_page_loop_enabled(void) {
    if (!dp_env_ready_load()) dp_env_memo_ensure();
    return dp_env_memo.page_loop;
}

/* #2132: cheap IL-eligibility probe mirroring dp_il_try's env gate.
 * The bounded-census lane must not swallow documents the interleaved
 * lane would take: IL needs the encoding verdict BEFORE it scans,
 * and only the classic entry path runs that gate today. */
static int dp_il_eligible(size_t len) {
    if (!dp_env_ready_load()) dp_env_memo_ensure();
    if (!dp_env_memo.interleaved) return 0;
    if (len == 0 || len >= 0x7FFFFFFFu) return 0;
    return len >= dp_env_memo.min_len;
}

static LEPTRIS_HOT struct leptris_document* dp_il_try(const char* xml, size_t len,
                                          int drop_ws, int keep_ent,
                                          int dtd_attrs) {
    /* Empty string counts as unset: MSVC's _putenv_s(k, "") (the
     * only "unset" the CRT offers) leaves an empty value behind. */
    if (!dp_env_ready_load()) dp_env_memo_ensure();
    if (!dp_env_memo.interleaved) return NULL;
    if (keep_ent || dtd_attrs) return NULL;
    if (len == 0 || len >= 0x7FFFFFFFu) return NULL;
    /* #1258: small documents do not amortize the record pass.
     * Canon's moxml shape (24KB / 902 elements) measured ~25%
     * SLOWER on the lane while allocations stayed identical - the
     * two-phase scan+replay pays fixed setup that a small doc
     * cannot win back; large docs take 0.69-0.74x. Below the
     * minimum the lane defers to the classic parser. LEPTRIS_IL_MIN
     * overrides (bytes; 0 = no threshold) for hosts and for the
     * parity gates, which force it to 0 so the lane stays covered
     * by the suite at fixture sizes. */
    if (len < dp_env_memo.min_len) {
        if (getenv("LEPTRIS_PROBE_IL"))
            fprintf(stderr, "IL SKIP: below min_len=%zu len=%zu\n",
                    dp_env_memo.min_len, len);
        return NULL;
    }

    /* Scratch is built UP FRONT (slice 2): il_scan reads it with
     * the NUL-sentinel discipline, and dp_il_build reuses the same
     * buffer for the two-buffer model. */
    char* scratch = (char*)malloc(len + 65);
    if (!scratch) return NULL;
    memcpy(scratch, xml, len);
    memset(scratch + len, 0, 65);

    IlCtx c;
    memset(&c, 0, sizeof(c));
    /* Slice 3a: upfront capacity from the input size — the growth
     * path started at 0/256 and a 13MB doc pays ~16 reallocs plus
     * the copy-overs. len/24 elems / len/48 attrs covers typical
     * shapes outright; pathological docs still grow. */
    c.crec = len / 24 + 64;
    c.recs = (IlRec*)malloc(c.crec * sizeof(IlRec));
    c.cattr = len / 48 + 32;
    c.attrs = (IlAttr*)malloc(c.cattr * sizeof(IlAttr));
    if (!c.recs || !c.attrs) {
        free(c.recs); free(c.attrs);
        free(scratch);
        return NULL;
    }
    uint32_t root;
    size_t toff, tlen;
    if (!leptris_il_scan(scratch, len, drop_ws, &c, &root, &toff, &tlen)) {
        free(c.recs); free(c.attrs);
        free(scratch);
        return NULL;
    }
    struct leptris_document* d =
        dp_il_build(scratch, len, &c, root, toff, tlen, drop_ws);
    free(c.recs); free(c.attrs);
    /* Uncached like the gate above: a cached stats flag keeps
     * printing after the env is unset (caught by the canary spec). */
    const char* stats = getenv("LEPTRIS_IL_STATS");
    if (stats && *stats)
        fprintf(stderr, "il: records=%zu attrs=%zu\n", c.nrec, c.nattr);
    return d;
}

/* ---- Load-time encoding validation (leptris-ruby#514) ----
 *
 * XML 1.0 §4.3.3: a document without a declaration is UTF-8; a
 * declared non-UTF-8 encoding is exempt (its bytes are legitimately
 * not UTF-8 — leptris_parse_string transcodes declared legacy
 * encodings through iconv before they reach this funnel). Structural
 * UTF-8 (RFC 3629) is strict: overlongs, surrogates, >U+10FFFF and
 * truncated sequences are fatal, matching libxml2's load-time
 * "Invalid bytes in character encoding". */

static int dp_ascii_case_eq(const char* a, const char* b, size_t n) {
    for (size_t i = 0; i < n; i++) {
        char x = a[i];
        char y = b[i];
        if (x >= 'A' && x <= 'Z') x += 32;
        if (y >= 'A' && y <= 'Z') y += 32;
        if (x != y) return 0;
    }
    return 1;
}

/* 1 when the XML declaration names an encoding other than UTF-8 /
 * US-ASCII. No (or unreadable) declaration -> 0, the UTF-8 default. */
static int dp_declares_non_utf8(const char* s, size_t len) {
    size_t i = 0;
    if (len >= 3 && (unsigned char)s[0] == 0xEF &&
        (unsigned char)s[1] == 0xBB && (unsigned char)s[2] == 0xBF) {
        i = 3;
    }
    if (len - i < 5 || memcmp(s + i, "<?xml", 5) != 0) return 0;
    if (len - i > 5) {
        char c = s[i + 5];
        if (c != ' ' && c != '\t' && c != '\r' && c != '\n' && c != '?')
            return 0;
    }
    size_t j = i + 5;
    size_t end = j;
    while (end + 1 < len && !(s[end] == '?' && s[end + 1] == '>')) end++;
    if (end + 1 >= len) return 0;
    while (j < end) {
        if (end - j >= 8 && memcmp(s + j, "encoding", 8) == 0 &&
            (j == i + 5 || s[j - 1] == ' ' || s[j - 1] == '\t' ||
             s[j - 1] == '\r' || s[j - 1] == '\n')) {
            size_t k = j + 8;
            while (k < end && (s[k] == ' ' || s[k] == '\t' ||
                               s[k] == '\r' || s[k] == '\n')) k++;
            if (k < end && s[k] == '=') {
                k++;
                while (k < end && (s[k] == ' ' || s[k] == '\t' ||
                                   s[k] == '\r' || s[k] == '\n')) k++;
                if (k < end && (s[k] == '"' || s[k] == '\'')) {
                    char q = s[k++];
                    size_t v = k;
                    while (k < end && s[k] != q) k++;
                    size_t vl = k - v;
                    if (vl == 5 && dp_ascii_case_eq(s + v, "UTF-8", 5)) return 0;
                    if (vl == 4 && dp_ascii_case_eq(s + v, "UTF8", 4)) return 0;
                    if (vl == 8 && dp_ascii_case_eq(s + v, "US-ASCII", 8))
                        return 0;
                    return 1;
                }
            }
        }
        j++;
    }
    return 0;
}

static int dp_utf8_valid(const char* s, size_t len) {
    /* #1842 A5: the per-byte DFA moved to the SIMD layer —
     * leptris_utf8_valid dispatches to boundary-vector cores (AVX2/
     * NEON) with the DFA as the fallback+oracle. Pure accept/reject
     * on the caller's bytes: no buffer-identity interaction (the A3
     * revert settled that question for xml_buffer; this face only
     * READS). */
    (void)s;
    (void)len;
    return leptris_utf8_valid(s, len);
}

static int dp_input_encoding_ok(const char* s, size_t len) {
    return dp_declares_non_utf8(s, len) || dp_utf8_valid(s, len);
}

/* ---- leptris#2293: entry-lane failures owe the error channel ---------
 *
 * The gates below return NULL BEFORE a DParser exists, so they cannot
 * ride the fail label — and they returned with the channel EMPTY:
 * leptris_parse_string reported LEPTRIS_ERROR_PARSE while
 * leptris_last_error() yielded nothing and no position (the #2292 CLI
 * work had to fall back to the bare status string for exactly these
 * paths). Same contract as the fail label, through the one composer:
 * "XML parse error at byte N: <reason>" + the 1-based line/column of
 * that byte. */

/* The len == 0 / NULL gate of every entry. */
static struct leptris_document* dp_fail_empty(void) {
    leptris_set_parse_error_at(NULL, 0, 0, "input is empty");
    return NULL;
}

/* The invalid-UTF-8 reject (the entry gates and the bounded lane's
 * fused-census gate). The verdict came from the SIMD validator, which
 * is accept/reject only — the offset of the malformed sequence comes
 * from the scalar oracle's cold companion, once per FAILED parse. */
static struct leptris_document* dp_fail_invalid_utf8(const char* s,
                                                     size_t len) {
    size_t off = leptris_utf8_invalid_offset(s, len);
    /* The cores' verdicts are pinned identical to the oracle's; should
     * they ever part, the offset is simply unknown, never garbage. */
    if (off == (size_t)-1) off = 0;
    leptris_set_parse_error_at(s, len, off, "invalid UTF-8 byte sequence");
    return NULL;
}

/* Public: copy the input then parse (standard path).
 *
 * The copy and the arena-sizing pre-scan are ONE fused SIMD pass
 * into a separately-malloc'd buffer (TODO 188) — the old design
 * streamed the input twice (count3 pre-scan + pool memcpy). The
 * document owns the malloc via doc->xml_buffer_needs_free; the
 * arena holds only nodes and strings.
 *
 * #2132 bounded-census lane: documents at or under
 * DP_CENSUS_COPY_MAX_LEN that the interleaved lane would not take
 * skip the standalone whole-document count3_high pre-scan entirely
 * (the attrparse row's 9.3%). The internal sizing falls back to
 * len-derived upper bounds with the existing per-node overflow
 * fallbacks, and the fused copy carries the census + UTF-8 gate
 * (direct_parse_internal, census_in_copy=1).
 *
 * #2255 parse-family: the ceiling rises from 128 KB to 1 MB and
 * the bounds gain caps — the catalog-5000 shape (358 KB) spent HALF
 * its parse-side CPU in the standalone census (the kernel is
 * compute-bound at ~8 GB/s; element-heavy mid-size documents are
 * where the pass stops being noise) and attr-heavy-5k (546 KB,
 * 100k quotes) paid ~13%. The caps keep TOUCHED memory lean: block
 * tails beyond the carved count are never written (chunked elem
 * zeroing touches as carved), so the caps trade address space, not
 * RSS — peak-RSS measured DOWN on all three shapes. A document
 * whose real counts exceed the caps overflows the block into the
 * existing in-arena pool fallback — correct, just slower per node.
 *
 * #2567: the ceiling rises to 8 MB. The "beyond 1 MB the pass IS
 * noise" assumption held for element-dense multi-MB documents but not
 * for text-heavy ones: dom_parse_text-heavy-2MB (2.0 MB, one root,
 * one text node) spent 73% of its parse CPU in the standalone
 * count3_high pre-scan (sample profile; the kernel is compute-bound
 * at ~8 GB/s), and serialbench-c large (4.4 MB) paid ~10%. The bounded
 * lane's fused copy+census replaces that pass with the copy the parse
 * already owes: text-heavy-2MB 315-328 us -> 132.6-134.3 us CPU
 * (2.4x, interleaved LTO A/B), serialbench large 3.63-3.91 ms ->
 * 2.85-3.20 ms, same-shape element-dense 2 MB docs unchanged (the
 * heap-fallback path covers counts over the caps). 8 MB is the
 * largest ceiling that still fits one retained arena span (caps ~55
 * MB + scratch/pristine/slack <= the 96 MB ARENA_RETAIN_MAX_BYTES),
 * so the multi-MB parse/free cycle keeps its parked span. */
#define DP_CENSUS_COPY_MAX_LEN (8u * 1024u * 1024u)
#define DP_CENSUS_COPY_LT_CAP (256u * 1024u)
#define DP_CENSUS_COPY_DQ_CAP (256u * 1024u)

/* Bounded-lane sizing bounds: exact upper bounds under 96 KB (lt ≤
 * len/4 on the strict lane, len/3 under RECOVER; quotes ≤ len), capped
 * above that so mid-size spans stay census-lean.
 *
 * #2459: the element bound keys on the lane's own legality — a legal
 * element costs ≥ 4 input bytes (`<a/>`), while RECOVER accepts a 3-byte
 * `<a>` fragment as a document, so it keeps the wider bound. Strict input
 * that beats len/4 is malformed and fails anyway; the pool's growth chain
 * covers the nodes carved before the failure is detected (that document is
 * discarded, so slower is free). */
static LEPTRIS_ALWAYS_INLINE void dp_bounded_lane_bounds(
    size_t len, int recover, size_t* lt_est, size_t* dq_est) {
    size_t lt = recover ? len / 3 + 16 : len / 4 + 8;
    if (lt > DP_CENSUS_COPY_LT_CAP) lt = DP_CENSUS_COPY_LT_CAP;
    *lt_est = lt;
    *dq_est = len < DP_CENSUS_COPY_DQ_CAP ? len : DP_CENSUS_COPY_DQ_CAP;
}

struct leptris_document* direct_parse(const char* xml, size_t len) {
    if (!xml || len == 0) return dp_fail_empty();
    if (len <= DP_CENSUS_COPY_MAX_LEN && !dp_il_eligible(len)) {
        /* Bounds: lt ≤ len/4 (+margin) — a legal element costs ≥ 4 bytes
         * (`<a/>`); quotes ≤ len (each pair lives inside a ≥4-byte
         * attribute); amp/valws start conservative (copy budget +
         * pristine carve armed) until the fused census refines them.
         * #2255: capped above 96 KB (see the lane comment). */
        size_t lt_est, dq_est;
        dp_bounded_lane_bounds(len, 0, &lt_est, &dq_est);
        return direct_parse_internal((char*)xml, len, 0, 2, 0, 0, 0, 0, 0,
                                     0, lt_est, dq_est, 0, 1, 1, 1);
    }
    size_t lt_count, dq_count, sq_count;
    int saw_high = 0;
    size_t amp_count, valws_count;
    leptris_text_count3_high(xml, len, '<', '"', '\'',
                             &lt_count, &dq_count, &sq_count, &saw_high,
                             &amp_count, &valws_count);
    /* A declared non-UTF-8 encoding is EXEMPT from validation
     * (dp_declares_non_utf8 == 1: its bytes are legitimate in the
     * declared encoding and transcode downstream — leptris-ruby#514).
     * Only UNDECLARED high-byte input must prove valid UTF-8. */
    if (saw_high && !dp_declares_non_utf8(xml, len) &&
        !dp_utf8_valid(xml, len))
        return dp_fail_invalid_utf8(xml, len);
    {
        struct leptris_document* d = dp_il_try(xml, len, 0, 0, 0);
        if (d) return d;
    }
    return direct_parse_internal((char*)xml, len, 0, 2, 0, 0, 0, 0, 0, 0,
                                 lt_count, dq_count, sq_count,
                                 amp_count, valws_count, 0);
}

/* Public flagged entry (LEPTRIS_PARSE_DROP_WS_TEXT et al.). */
struct leptris_document* direct_parse_flags(const char* xml, size_t len,
                                           unsigned parse_flags) {
    if (!xml || len == 0) return dp_fail_empty();
    /* leptris#2607: strict well-formedness + Namespaces in XML 1.0
     * pre-validation (LEPTRIS_PARSE_STRICT_WF). Runs ahead of every
     * lane — bounded, interleaved, recover — so the verdict does not
     * depend on which lane would have taken the input, and RECOVER
     * cannot soften it. Errors land on the normal channel
     * (leptris_last_error / leptris_last_error_position). */
    if ((parse_flags & LEPTRIS_PARSE_STRICT_WF) &&
        !leptris_strict_wf_validate(xml, len,
                                    !dp_declares_non_utf8(xml, len)))
        return NULL;
    /* #2132 bounded-census lane (see direct_parse): keep_ent/dtdattr
     * docs bail dp_il_try, so they are fast-lane eligible; RECOVER is
     * too (the lane's internal gate honors it). */
    int il_maybe = dp_il_eligible(len) &&
        !(parse_flags & (LEPTRIS_PARSE_KEEP_ENTITY_REFS |
                         LEPTRIS_PARSE_DTDATTR));
    if (len <= DP_CENSUS_COPY_MAX_LEN && !il_maybe) {
        size_t lt_est, dq_est;
        dp_bounded_lane_bounds(len,
                              (parse_flags & LEPTRIS_PARSE_RECOVER) ? 1 : 0,
                              &lt_est, &dq_est);
        return direct_parse_internal((char*)xml, len,
                                     parse_flags & (LEPTRIS_PARSE_SKIP_DUP_DETECTION |
                                         LEPTRIS_PARSE_SKIP_SOURCE_POSITIONS),
                                     2,
                                     (parse_flags & LEPTRIS_PARSE_DROP_WS_TEXT)
                                         ? 1 : 0,
                                     (parse_flags & LEPTRIS_PARSE_DTDATTR)
                                         ? 1 : 0,
                                     (parse_flags & LEPTRIS_PARSE_KEEP_ENTITY_REFS)
                                         ? 1 : 0,
                                     (parse_flags & LEPTRIS_PARSE_RECOVER)
                                         ? 1 : 0,
                                     (parse_flags &
                                      LEPTRIS_PARSE_ALLOW_HUGE_EXPANSION)
                                         ? 1 : 0,
                                     (parse_flags & LEPTRIS_PARSE_REJECT_DOCTYPE)
                                         ? 1 : 0,
                                     lt_est, dq_est, 0, 1, 1, 1);
    }
    size_t lt_count, dq_count, sq_count;
    int saw_high = 0;
    size_t amp_count, valws_count;
    leptris_text_count3_high(xml, len, '<', '"', '\'',
                             &lt_count, &dq_count, &sq_count, &saw_high,
                             &amp_count, &valws_count);
    /* RECOVER keeps the #1660 best-effort contract (never NULL for
     * malformed input); the fatal encoding check is strict-lane. */
    if (!(parse_flags & LEPTRIS_PARSE_RECOVER) && saw_high &&
        !dp_declares_non_utf8(xml, len) && !dp_utf8_valid(xml, len)) {
        return dp_fail_invalid_utf8(xml, len);
    }
    /* The interleaved lane has no recovery support (#1660) — RECOVER
     * parses take the default lane. */
    if (!(parse_flags & LEPTRIS_PARSE_RECOVER)) {
        struct leptris_document* d = dp_il_try(
            xml, len,
            (parse_flags & LEPTRIS_PARSE_DROP_WS_TEXT) ? 1 : 0,
            (parse_flags & LEPTRIS_PARSE_KEEP_ENTITY_REFS) ? 1 : 0,
            (parse_flags & LEPTRIS_PARSE_DTDATTR) ? 1 : 0);
        if (d) return d;
    }
    return direct_parse_internal((char*)xml, len,
                                 parse_flags & (LEPTRIS_PARSE_SKIP_DUP_DETECTION |
                                     LEPTRIS_PARSE_SKIP_SOURCE_POSITIONS),
                                 2,
                                 (parse_flags & LEPTRIS_PARSE_DROP_WS_TEXT)
                                     ? 1 : 0,
                                 (parse_flags & LEPTRIS_PARSE_DTDATTR)
                                     ? 1 : 0,
                                 (parse_flags & LEPTRIS_PARSE_KEEP_ENTITY_REFS)
                                     ? 1 : 0,
                                 (parse_flags & LEPTRIS_PARSE_RECOVER)
                                     ? 1 : 0,
                                 (parse_flags &
                                  LEPTRIS_PARSE_ALLOW_HUGE_EXPANSION)
                                     ? 1 : 0,
                                 (parse_flags & LEPTRIS_PARSE_REJECT_DOCTYPE)
                                     ? 1 : 0,
                                 lt_count, dq_count, sq_count,
                                 amp_count, valws_count, 0);
}

/* Public: parse a caller-owned writable buffer without copying. */
struct leptris_document* direct_parse_inplace(char* buf, size_t len) {
    if (!buf || len == 0) return dp_fail_empty();
    size_t lt_count, dq_count, sq_count;
    int saw_high = 0;
    size_t amp_count, valws_count;
    leptris_text_count3_high(buf, len, '<', '"', '\'',
                             &lt_count, &dq_count, &sq_count, &saw_high,
                             &amp_count, &valws_count);
    /* Declared non-UTF-8 is exempt (see direct_parse). */
    if (saw_high && !dp_declares_non_utf8(buf, len) &&
        !dp_utf8_valid(buf, len))
        return dp_fail_invalid_utf8(buf, len);
    /* No sentinel write past len: the caller owns exactly `len`
     * writable bytes (the header contract promises NULL terminators
     * INSIDE the buffer; an exactly-sized caller trips ASAN, and
     * bindings hand read-only views). The scanner takes `len`. */
    /* No bounded lane here: the inplace entry has no scratch copy to
     * fuse the census into — the standalone pre-scan IS its single
     * whole-buffer pass. */
    return direct_parse_internal(buf, len, 0, 0, 0, 0, 0, 0, 0, 0,
                                 lt_count, dq_count, sq_count,
                                 amp_count, valws_count, 0);
}
