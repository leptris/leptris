/* leptris.c - Leptris public API implementation
 * Copyright (c) 2024, Ribose Inc.
 *
 * Pure C XML parser and XPath evaluator - Public API.
 */

#include "../include/leptris.h"
#include "leptris_internal.h"
#include "leptris/memory/arena.h"
#include "xpath/parser.h"
#include "xpath/evaluator.h"
#include "xpath/xpath_variables.h"
#include "dom/element.h"
#include "dom/element_index.h"
#include "dom/mut_recycle.h"
#include "dom/node.h"
#include "dom/text.h"
#include "dom/comment.h"
#include "dom/cdata.h"
#include "dom/pi.h"
#include "dom/doctype.h"
#include "encoding/utf16.h"
#include "encoding/encoding.h"   /* declaration verdict (iconv-free) */
#include "dtd/model.h"
/* The flat/ headers are no longer included — flat_parser and
 * flat_promote are deleted. direct_parse (flat/direct_parse.c)
 * is the sole parser. */
#include "common/entities.h"
#include "common/port.h"
#include "common/uri_base.h"
#include "leptris/flat/direct_parse.h"
#include "leptris/memory/pool.h"
#include "leptris/dom/root_doc_map.h"
#include "leptris/dom/diag.h"
#include "leptris/dom/compact.h"
#include "leptris/xpath/functions.h"
#include <string.h>
#include <math.h>
#include <stdlib.h>
#include <stdio.h>
#include <ctype.h>


/* ============================================================================
 * Utility Macros
 * ============================================================================ */

/* Macro for appending strings to a dynamic buffer */
#define APPEND_STRING(str, len) do { \
    if (!buffer) goto cleanup; \
    while (*size + (len) + 1 > *capacity) { \
        size_t new_cap = *capacity * 2; \
        char* new_buf = (char*)realloc(*buffer, new_cap); \
        if (!new_buf) { \
            free(*buffer); \
            *buffer = NULL; \
            goto cleanup; \
        } \
        *buffer = new_buf; \
        *capacity = new_cap; \
    } \
    memcpy(*buffer + *size, str, len); \
    *size += len; \
    (*buffer)[*size] = '\0'; \
} while(0)

/* ============================================================================
 * Version Constants
 * ============================================================================ */


/* ============================================================================
 * Forward Declarations
 * ============================================================================ */

/* ============================================================================
 * Internal Parse Function Implementation
 * ============================================================================ */

/**
 * Parse XML string into document (internal implementation)
 *
 * PERFORMANCE: Uses in-place parsing to avoid buffer copy.
 * The buffer is stored in the document and freed when document is freed.
 */
/* TODO 139 Phase D: detect DOCTYPE with internal subset.
 *
 * The flat parser silently strips DTD entity declarations. If the
 * input has `<!DOCTYPE ... [...]>`, we must route to the legacy
 * parser so entities expand correctly. The check scans up to 4 KB
 * of input — sufficient for any reasonable DOCTYPE declaration.
 *
 * Returns 1 if the input has a DOCTYPE with internal subset, 0
 * otherwise (including no DOCTYPE at all). */
struct leptris_document* leptris_parse(const char* xml, size_t len) {
    /* #2293: the gate owes the channel its cause — NULL / zero-length
     * input returns LEPTRIS_ERROR_PARSE through every public entry,
     * and used to leave leptris_last_error() empty. */
    if (!xml || len == 0) {
        leptris_set_parse_error_at(NULL, 0, 0, "input is empty");
        return NULL;
    }

    /* Fast path: try direct_parse first. It now handles DTD internal
     * subsets (custom entity declarations) via leptris_dtd_parse_-
     * internal_subset, so the DTD gate is removed. The flat_parse
     * + lazy promote fallback remains for inputs direct_parse
     * rejects (malformed constructs, edge cases).
     *
     * Predefined entities (&amp;, &lt;, etc.) expand lazily via
     * leptris_text_get_content / attr accessor. Custom entities
     * (&foo; from DTD) expand eagerly via DTD-aware decoder.
     *
     * direct_parse respects g_leptris_max_depth when set by the
     * caller (custom depth limit). No separate parser is needed. */
    /* direct_parse is the sole parser. It handles:
     * - Elements, attributes, text, CDATA, comments, PIs
     * - XML declaration, DOCTYPE (with DTD entity expansion)
     * - Namespaces (xmlns, prefix:local splitting)
     * - Predefined entities (&amp;, &lt;, etc.) via lazy expansion
     * - Custom DTD entities (&foo;) via DTD-aware expansion
     * - UTF-8 multibyte names (<café>) via CT_UTF8 chartype flag
     * - BOM detection, encoding passthrough
     * - Custom depth limits (g_leptris_max_depth)
     *
     * The flat_parser + lazy-promote path (TODO 139) and the legacy
     * parser (parser_new.c) have been removed. One parser, like
     * pugixml. If direct_parse returns NULL, the input is genuinely
     * malformed. */
    return direct_parse(xml, len);
}

/**
 * Parse XML string into document with in-place optimization (internal implementation)
 *
 * The caller-owned writable buffer is passed to leptris_parse, which
 * The caller's writable buffer is parsed IN-PLACE — no copy. The
 * buffer is modified (NUL-terminated at name/value boundaries).
 * The document does NOT free the buffer — caller must ensure it
 * outlives the document.
 */
static struct leptris_document* leptris_parse_inplace(char* xml, size_t len) {
    return direct_parse_inplace(xml, len);
}

/* ============================================================================
 * Version Information
 * ============================================================================ */

/* ============================================================================
 * Parse Options
 * ============================================================================ */

/**
 * Initialize parse options with defaults
 */
void leptris_parse_options_init(leptris_parse_options* opts) {
    if (!opts) return;

    opts->strict = 1;              /* Strict mode by default */
    opts->preserve_whitespace = 0; /* Don't preserve whitespace by default */
    opts->track_positions = 0;     /* Don't track positions by default */
}

/* ============================================================================
 * Document Functions
 * ============================================================================ */

/**
 * Create an empty document (Public API)
 *
 * Mirrors the document initialization direct_parse performs for
 * parsed documents, minus the buffer and tree: a fresh pool, one
 * pool-allocated (TODO 154) zeroed struct, strict mode inherited
 * from the thread-local setting, standalone unset (-1).
 */
/* #1218: parse entry points that know their input size reserve the
 * arena span ONCE at content-derived scale — an undersized span
 * overflows into tracked extension blocks, which malloc places in a
 * different region (measured 105 TB away on macOS, ~5.5 GB from the
 * span). Every borrowed pointer (text runs, element names, attribute
 * strings) then exceeds the int32 compact range and pays an
 * overflow-table insert per field plus a hash lookup per decode for
 * the REST of the parse. Sized spans keep the whole parse in one
 * contiguous region. */
struct leptris_document* leptris_document_create_with_arena_size(
    size_t arena_size) {

    /* #1127: every document owns exactly one arena — created
     * documents take the same arena-backed pool the parser uses
     * (overflow extends via tracked blocks; the pool's page
     * machinery no longer runs for documents). */
    /* Round 10: the owning pool struct carves the arena head — size
     * it in (callers pass content budgets, not struct budgets). */
    LeptrisArena* arena = leptris_arena_create(
        arena_size + ((sizeof(LeptrisMemoryPool) + 15u) & ~(size_t)15u));
    if (!arena) return NULL;
    LeptrisMemoryPool* pool = leptris_pool_create_arena_backed(arena, 1);
    if (!pool) {
        leptris_arena_destroy(arena);
        return NULL;
    }

    struct leptris_document* doc =
        (struct leptris_document*)leptris_pool_alloc(pool, sizeof(struct leptris_document));
    if (!doc) {
        leptris_pool_destroy(pool);
        return NULL;
    }
    /* Construction zeroing (#2459: skips the lazy mutation-tail
     * cache and the error buffer's body). */
    leptris_doc_storage_zero(doc);
    doc->doc_pool_allocated = 1;
    doc->strict_mode = g_leptris_strict_mode;
    doc->pool = pool;
    doc->page_base = leptris_pool_get_base(pool);
    doc->ref_count = 1;
    doc->standalone = -1;
    return doc;
}

LEPTRIS_API LeptrisDocument leptris_document_create(void) {
    return leptris_document_create_with_arena_size(64 * 1024);
}

LEPTRIS_API LeptrisDocument leptris_document_create_html(void) {
    struct leptris_document* doc = leptris_document_create();
    if (doc) doc->html_mode = 1;
    return doc;
}

/* Internal (issue #563): a document over a CALLER-OWNED arena.
 * The pool is arena-backed and does not own the arena — destroying
 * the document frees the pool struct and its extension blocks, the
 * arena lives on (and may be bump-reset) under the caller. Used by
 * iterparse, which materializes one subtree per yield and reuses
 * one arena across children instead of paying a 32 KB page create/
 * destroy cycle per element. */
struct leptris_document* leptris_document_create_on_arena(
        LeptrisArena* arena) {
    if (!arena) return NULL;
    LeptrisMemoryPool* pool =
        leptris_pool_create_arena_backed(arena, 0);
    if (!pool) return NULL;
    struct leptris_document* doc =
        (struct leptris_document*)leptris_pool_alloc(
            pool, sizeof(struct leptris_document));
    if (!doc) {
        leptris_pool_destroy(pool);
        return NULL;
    }
    /* Construction zeroing (#2459: skips the lazy mutation-tail
     * cache and the error buffer's body). */
    leptris_doc_storage_zero(doc);
    doc->doc_pool_allocated = 1;
    doc->strict_mode = g_leptris_strict_mode;
    doc->pool = pool;
    doc->page_base = leptris_arena_base(arena);
    doc->ref_count = 1;
    doc->standalone = -1;
    return doc;
}

/**
 * Attach an element as the document root (Public API)
 *
 * Validation mirrors what the parser guarantees for parsed roots:
 * no parent, owned by this document's pool, registered in the
 * thread-local root→doc map. The previous root (if any) is left
 * detached but alive — the pool owns it until document free.
 */
LEPTRIS_API LeptrisStatus leptris_document_set_root(LeptrisDocument doc,
                                                    LeptrisElement root) {
    return leptris_document_set_root_ex(doc, root, NULL);
}

LEPTRIS_API LeptrisStatus leptris_document_set_root_ex(
    LeptrisDocument doc, LeptrisElement root,
    LeptrisElement* out_installed) {
    if (out_installed) *out_installed = NULL;
    if (!doc || !root) {
        leptris_set_error((leptris_error_code)LEPTRIS_ERROR_NULL_ARG,
                          "set_root: NULL document or element");
        return LEPTRIS_ERROR_NULL_ARG;
    }

    /* Already attached under a parent? (parent_off == 0 encodes NULL;
     * leptris_elem_parent is the static inline accessor from dom/element.h) */
    if (leptris_elem_parent(root)) {
        leptris_set_error((leptris_error_code)LEPTRIS_ERROR_INVALID_ARG,
                          "set_root: element is attached to a parent");
        return LEPTRIS_ERROR_INVALID_ARG;
    }

    /* Cross-document attach would dangle the source pool on free.
     * Lane 18 P1: resolve via get_document (map + namebp fallback)
     * — public mut-block creates carry no map entry, and the raw
     * lookup rejected every one of them. Adoption (leptris-ruby
     * #371) satisfies that constraint by DEEP-COPYING the subtree
     * into this document's pool — the source element stays valid in
     * its own pool until the source document is freed. The source
     * loses the element (Nokogiri steal observability); the
     * installed root is a new handle, reported through
     * out_installed for bindings to wrap. */
    if (leptris_element_get_document(root) != doc) {
        LeptrisElement copy = leptris_element_copy(root, doc);
        if (!copy) {
            leptris_set_error((leptris_error_code)LEPTRIS_ERROR_MEMORY,
                              "set_root: adoption copy failed");
            return LEPTRIS_ERROR_MEMORY;
        }
        struct leptris_document* src_doc =
            leptris_element_get_document(root);
        if (src_doc) {
            /* Parsed roots live in new_dom_root; programmatic ones
             * in root — clear whichever names the element. */
            if (src_doc->root == root) src_doc->root = NULL;
            if (src_doc->new_dom_root == root) src_doc->new_dom_root = NULL;
            /* Splice the element out of the source's document-child
             * chain (roots sit between prolog and epilog nodes). */
            LeptrisNode* c = (LeptrisNode*)src_doc->doc_children_head;
            LeptrisNode* prev = NULL;
            while (c && c != (LeptrisNode*)root) {
                prev = c;
                c = leptris_node_get_next_sibling(c);
            }
            if (c) {
                LeptrisNode* next = leptris_node_get_next_sibling(c);
                if (prev) leptris_node_set_next_sibling(prev, next);
                else src_doc->doc_children_head = next;
                if (src_doc->doc_children_tail == c)
                    src_doc->doc_children_tail = prev;
                leptris_node_set_next_sibling(c, NULL);
            }
            /* The detached element stays root-map registered against
             * the source — its handle keeps resolving (the orphan
             * precedent from leptris_node_unlink) until the source
             * document is freed. */
        }
        root = copy;
    }
    if (out_installed) *out_installed = root;

    doc->root = root;
    doc->new_dom_root = root;
    leptris_root_doc_register(root, doc);
    /* #612: keep the document-child chain coherent — the document
     * node's view must list the NEW root at the old root's slot
     * (prolog nodes before, epilog after), not the previous one. */
    {
        LeptrisNode* newn = (LeptrisNode*)root;
        LeptrisNode* c = (LeptrisNode*)doc->doc_children_head;
        LeptrisNode* prev = NULL;
        while (c && c->type != LEPTRIS_NODE_TYPE_ELEMENT) {
            prev = c;
            c = leptris_node_get_next_sibling(c);
        }
        if (doc->doc_children_head) {
            /* Maintain an EXISTING chain only — parsed documents and
             * ones with document-level nodes. Result-fragment docs
             * chain top-level nodes as root SIBLINGS without a chain
             * (their serializer owns that walk); creating one here
             * double-emitted their epilog. */
            if (c) {
                /* Splice new in at the old root's position. */
                if (prev) leptris_node_set_next_sibling(prev, newn);
                else doc->doc_children_head = newn;
                leptris_node_set_next_sibling(
                    newn, leptris_node_get_next_sibling(c));
                /* Epilog nodes after the old root stay the tail. */
                if (doc->doc_children_tail == c)
                    doc->doc_children_tail = newn;
            } else {
                /* Rootless chain: append the root at the tail. */
                LeptrisNode* t = (LeptrisNode*)doc->doc_children_head;
                while (leptris_node_get_next_sibling(t))
                    t = leptris_node_get_next_sibling(t);
                leptris_node_set_next_sibling(t, newn);
                doc->doc_children_tail = newn;
            }
        }
    }
    return LEPTRIS_OK;
}

/* #612: remove a document-level PI. Identifies it by target string
 * (first match in document order) or, when target is NULL, by index
 * among the document's PIs. The node is pool-owned — it is unlinked,
 * not freed; its lifetime remains the document's. */
LEPTRIS_API LeptrisNodeRef leptris_document_remove_pi(LeptrisDocument doc,
                                                      const char* target,
                                                      size_t index) {
    if (!doc) return NULL;
    LeptrisNode* prev = NULL;
    size_t i = 0;
    for (LeptrisNode* c = (LeptrisNode*)doc->doc_children_head; c; ) {
        LeptrisNode* next = leptris_node_get_next_sibling(c);
        if (c->type == LEPTRIS_NODE_TYPE_PI) {
            int hit;
            if (target) {
                const char* t = leptris_pi_get_target((LeptrisPINode*)c);
                hit = t && strcmp(t, target) == 0;
            } else {
                hit = (i == index);
            }
            if (hit) {
                if (prev)
                    leptris_node_set_next_sibling(prev, next);
                else
                    doc->doc_children_head = next;
                if (doc->doc_children_tail == c)
                    doc->doc_children_tail = prev;
                return (LeptrisNodeRef)c;
            }
            i++;
        }
        prev = c;
        c = next;
    }
    return NULL;
}

/**
 * Parse XML string into document (Public API wrapper)
 *
 * This function automatically detects and converts various encodings to UTF-8,
 * including: UTF-16 (LE/BE), EBCDIC, ISO-8859-*, EUC-JP, Shift-JIS, etc.
 */
LEPTRIS_API LeptrisDocument leptris_parse_string(const char* xml, size_t length, LeptrisStatus* status) {
    if (status) *status = LEPTRIS_OK;

    /* #2293: NULL or zero-length input is the empty-input parse error
     * of every public entry — paired with its diagnostic (the channel
     * used to stay empty on this entry). */
    if (!xml || length == 0) {
        if (status) *status = LEPTRIS_ERROR_PARSE;
        leptris_set_parse_error_at(NULL, 0, 0, "input is empty");
        return NULL;
    }

    /* Fast path: skip encoding detection for the overwhelmingly common
     * case — pure UTF-8 (or ASCII subset) input with no XML declaration.
     * Saves two malloc+memcpy per call (iconv auto-convert + direct_parse
     * internal copy) by going straight to direct_parse, which is the
     * only path that needs to copy. Mirrors pugixml's parse_fast path.
     *
     * Triggers when ALL of:
     *   - First non-WS byte is '<' (so it's likely XML).
     *   - Not the UTF-16 BOM byte sequence.
     *   - No NULL byte in the prefix (which would indicate UTF-16).
     *   - Doesn't start with "<?xml" (declaration may specify a
     *     non-UTF-8 encoding — fall through to iconv), UNLESS the
     *     declaration's encoding is UTF-8 verbatim (#2279 wave 3: the
     *     gate below carries the rule). */
    if (xml && length > 0) {
        const unsigned char* d = (const unsigned char*)xml;
        size_t i = 0;
        while (i < length && (d[i] == ' ' || d[i] == '\t' ||
                              d[i] == '\n' || d[i] == '\r')) {
            i++;
        }
        /* UTF-16 BOM? */
        if (length - i >= 2 &&
            ((d[i] == 0xFF && d[i + 1] == 0xFE) ||
             (d[i] == 0xFE && d[i + 1] == 0xFF))) {
            /* Fall through to slow path. */
        } else if (i < length && d[i] == '<' &&
                   /* bound against the REMAINING span: i indexes
                    * past leading whitespace, so an absolute-length
                    * check read d[i+4] one past the buffer
                    * (nightly-fuzz crash-aac3c9bb) */
                   (!(length - i >= 6 && d[i + 1] == '?' &&
                      d[i + 2] == 'x' && d[i + 3] == 'm' &&
                      d[i + 4] == 'l' &&
                      (d[i + 5] == ' ' || d[i + 5] == '\t' ||
                       d[i + 5] == '\n' || d[i + 5] == '\r')) ||
                    /* #2279 wave 3: the UTF-8 declaration rides the
                     * direct lane too — auto_convert copies "UTF-8" /
                     * "utf-8" VERBATIM, so the detour only added a
                     * malloc, a second full-buffer memcpy and the
                     * standalone census pass (the direct lane's fused
                     * copy-census does that work in the scratch copy's
                     * own pass). Only meaningful at offset 0 —
                     * parse_declaration's own rule; with leading
                     * whitespace the slow path's detector must run. */
                    (i == 0 &&
                     leptris_encoding_declaration_is_utf8(xml, length)))) {
            /* Not a "<?xml" declaration. Check for embedded NUL bytes
             * in the first 64 bytes (UTF-16 without BOM indicator).
             * #2604: memchr (SIMD) instead of a 64-iteration byte
             * loop on every parse of a >= 64-byte document. */
            size_t check = (length < 64) ? length : 64;
            int has_nul = (check > i &&
                           memchr(d + i, 0, check - i) != NULL);
            if (!has_nul) {
                struct leptris_document* doc = leptris_parse(xml, length);
                if (!doc && status) *status = LEPTRIS_ERROR_PARSE;
                return doc;
            }
        }
    }

    /* Try native UTF-16 detection first (works without iconv) */
    #include "encoding/utf16.h"

    const unsigned char* data = (const unsigned char*)xml;
    utf16_bom_t bom = utf16_detect_bom(data, length);

    if (bom == UTF16_BOM_LE || bom == UTF16_BOM_BE) {
        /* UTF-16 with BOM - convert to UTF-8 */
        utf16_encoding_t encoding = (bom == UTF16_BOM_LE) ? UTF16_LE : UTF16_BE;

        size_t utf8_size = utf16_to_utf8_size(data, length, encoding);
        char* utf8_buffer = (char*)malloc(utf8_size);
        if (!utf8_buffer) {
            if (status) *status = LEPTRIS_ERROR_MEMORY;
            return NULL;
        }

        size_t utf8_len = utf16_to_utf8(data, length, utf8_buffer, utf8_size, encoding);
        utf8_buffer[utf8_len] = '\0';

        struct leptris_document* doc = leptris_parse(utf8_buffer, utf8_len);

        /* leptris_parse() heap-copies its input into doc->xml_buffer and
         * parses in-place from there; the document's StringViews point
         * into that inner copy, NOT into utf8_buffer.  Free our
         * intermediate conversion buffer — its contents are already
         * preserved inside the document. */
        free(utf8_buffer);

        /* #2439: the detected encoding is conversion input, not
         * document metadata — libxml2 records only a DECLARED
         * encoding (the parser reads it off the converted buffer's
         * declaration). Stamping "UTF-16LE" here made this lane
         * disagree with the flags lane and added an encoding
         * attribute the document never had. */

        if (!doc && status) {
            *status = LEPTRIS_ERROR_PARSE;
        }

        return doc;
    }

    /* Check for UTF-16 without BOM using heuristic detection */
    utf16_encoding_t detected = utf16_detect_encoding(data, length);
    if (detected == UTF16_LE || detected == UTF16_BE) {
        /* UTF-16 without BOM - convert to UTF-8 */
        size_t utf8_size = utf16_to_utf8_size(data, length, detected);
        char* utf8_buffer = (char*)malloc(utf8_size);
        if (!utf8_buffer) {
            if (status) *status = LEPTRIS_ERROR_MEMORY;
            return NULL;
        }

        size_t utf8_len = utf16_to_utf8(data, length, utf8_buffer, utf8_size, detected);
        utf8_buffer[utf8_len] = '\0';

        struct leptris_document* doc = leptris_parse(utf8_buffer, utf8_len);

        /* See UTF-16-with-BOM comment above: leptris_parse already copied
         * the buffer; ours is now redundant. */
        free(utf8_buffer);

        /* #2439: no detected-encoding stamp — see the BOM branch above. */

        if (!doc && status) {
            *status = LEPTRIS_ERROR_PARSE;
        }

        return doc;
    }

    /* leptris#2293: the detect stage. Everything past this point is an
     * 8-bit document (converted, or parsed as UTF-8 without iconv), and
     * #x0 is never an XML Char (§2.2) — name the NUL byte HERE, before
     * any conversion, so the diagnostic is the same on every platform
     * and iconv build. This is the path a NUL byte in the first 64 bytes
     * takes (the fast path defers to detection); it used to be an
     * accident of the heuristic and of the iconv at hand: glibc rejects
     * the misdetected conversion (a silent NULL), BSD produces text that
     * is not UTF-8 (a UTF-8 reject at an offset into the conversion
     * product), and without iconv the NUL parsed as text. */
    if (leptris_set_parse_error_nul(xml, length)) {
        if (status) *status = LEPTRIS_ERROR_PARSE;
        return NULL;
    }

#ifdef LEPTRIS_HAS_ICONV
    /* Include encoding support for other encodings */
    #include "encoding/encoding.h"

    /* Auto-convert to UTF-8 */
    size_t utf8_len = 0;
    char* detected_encoding = NULL;
    char* utf8_xml = leptris_encoding_auto_convert(xml, length, &utf8_len, &detected_encoding);

    if (!utf8_xml) {
        if (status) *status = LEPTRIS_ERROR_PARSE;
        leptris_set_parse_error_convert(xml, length, detected_encoding);
        if (detected_encoding) free(detected_encoding);
        return NULL;
    }

    /* Parse the UTF-8 content. The conversion buffer is heap-owned and
     * the doc ADOPTS it as its xml_buffer (in-place discipline: the
     * scanner mutates its own arena scratch and the parser NULs are
     * restored, so xml_buffer stays byte-identical) — dropping the
     * copy-in AND the arena's pristine carve (leptris#1846 slice 2:
     * the input rode three spans per parse; allocation calls drop
     * 125 -> 43 per parse). */
    struct leptris_document* doc = leptris_parse_inplace(utf8_xml, utf8_len);

    /* #2439: libxml2 records only a DECLARED encoding. auto_convert
     * rewrites the converted buffer's declaration to UTF-8, so a
     * declared document needs its declared name restored; a merely
     * DETECTED encoding (plain UTF-8, a BOM, the UTF-16 heuristics) is
     * conversion input, not metadata — stamping it made this lane
     * report "UTF-8" for undeclared input while the flags lane
     * reported nothing, and put an encoding attribute the document
     * never had into the serialization. */
    if (doc && detected_encoding) {
        char* declared = leptris_encoding_parse_declaration(xml, length);
        if (declared) {
            leptris_doc_release_encoding(doc);
            doc->encoding = leptris_strdup(detected_encoding);
            free(declared);
        }
    }

    if (doc) {
        doc->xml_buffer_needs_free = 1; /* the doc owns the conversion buffer */
    } else {
        free(utf8_xml); /* no doc to adopt it */
    }

    if (detected_encoding) {
        free(detected_encoding);
    }

    if (!doc && status) {
        *status = LEPTRIS_ERROR_PARSE;
    }

    return doc;
#else
    /* No iconv support - fall back to regular parsing (assumes UTF-8) */
    struct leptris_document* doc = leptris_parse(xml, length);

    if (!doc && status) {
        *status = LEPTRIS_ERROR_PARSE;
    }

    return doc;
#endif
}

/**
 * Parse XML string into document with in-place optimization (Public API wrapper)
 */

/* TODO.bindings/05: per-parse options — the thread-global
 * strict/depth setters stay for compatibility, but callers sharing a
 * thread (e.g. pooled bindings) can scope configuration to one call.
 * Save/restore around the parse: NOT reentrant — do not parse from
 * inside custom allocators invoked by this call. */
LEPTRIS_API LeptrisDocument leptris_parse_string_ex(const char* xml,
                                                    size_t length,
                                                    const LeptrisParseOptions* options,
                                                    LeptrisStatus* status) {
    if (status) *status = LEPTRIS_OK;
    if (!options) {
        return leptris_parse_string(xml, length, status);
    }
    int saved_strict = g_leptris_strict_mode;
    int saved_depth = g_leptris_max_depth;
    size_t saved_entity_budget = g_leptris_max_entity_expansion;
    if (options->strict_mode >= 0) g_leptris_strict_mode = options->strict_mode;
    if (options->max_depth > 0) g_leptris_max_depth = options->max_depth;
    g_leptris_max_entity_expansion = options->max_entity_expansion;

    /* #1660: recover maps to the RECOVER parse flag — structural
     * errors keep the best-effort tree with per-recovery parse
     * diagnostics (leptris_document_parse_diag). #2548: a
     * still-unrecoverable failure after a root element was parsed
     * salvages that partial tree (status OK, like every recovered
     * parse); the empty-document fallback below only covers failures
     * with no tree to return (encoding, no root parsed, fatal
     * entity-expansion limit / max-depth cap / REJECT_DOCTYPE),
     * preserving the #547 contract for them. */
    unsigned flags = options->flags;
    if (options->recover) flags |= LEPTRIS_PARSE_RECOVER;
    LeptrisDocument doc = leptris_parse_string_flags(xml, length,
                                                     flags, status);
    g_leptris_strict_mode = saved_strict;
    g_leptris_max_depth = saved_depth;
    g_leptris_max_entity_expansion = saved_entity_budget;
    if (!doc && options->recover) {
        /* #2607: strict XML/Namespaces well-formedness is a verdict,
         * not a best-effort recovery — RECOVER never softens a
         * STRICT_WF failure back into an empty document; the caller
         * gets NULL with the normal error channel. */
        if (options->flags & LEPTRIS_PARSE_STRICT_WF) return NULL;
        /* #547: no partial tree could be salvaged — return an empty
         * document with status PARSE. The failure is already recorded
         * in leptris_last_error via direct_parse. */
        doc = leptris_document_create();
        if (status) *status = LEPTRIS_ERROR_PARSE;
    }
    return doc;
}

LEPTRIS_API LeptrisDocument leptris_parse_string_flags(const char* xml,
                                                    size_t length,
                                                    LeptrisParseFlags flags,
                                                    LeptrisStatus* status) {
    LeptrisDocument doc = direct_parse_flags(xml, length, (unsigned)flags);
    if (status) {
        *status = doc ? LEPTRIS_OK : LEPTRIS_ERROR_PARSE;
    }
    return doc;
}

LEPTRIS_API LeptrisDocument leptris_parse_string_inplace(char* xml, size_t length, LeptrisStatus* status) {
    if (status) *status = LEPTRIS_OK;

    struct leptris_document* doc = leptris_parse_inplace(xml, length);

    if (!doc && status) {
        *status = LEPTRIS_ERROR_PARSE;
    }

    return doc;
}

LEPTRIS_API LeptrisElement leptris_parse_fragment(const char* xml,
                                                size_t length,
                                                LeptrisDocument dest_doc,
                                                LeptrisStatus* status) {
    if (status) *status = LEPTRIS_OK;
    if (!xml || length == 0 || !dest_doc) {
        if (status) *status = LEPTRIS_ERROR_NULL_ARG;
        return NULL;
    }

    /* Wrap the fragment in a synthetic root so the parser sees a
     * well-formed single-rooted document. Use a name with characters
     * that can never appear in real XML names so collisions are
     * impossible. */
    static const char frag_open[] = "<__leptris_frag__>";
    static const char frag_close[] = "</__leptris_frag__>";
    size_t open_len = sizeof(frag_open) - 1;
    size_t close_len = sizeof(frag_close) - 1;

    size_t total = open_len + length + close_len;
    char* wrapped = (char*)malloc(total + 1);
    if (!wrapped) {
        if (status) *status = LEPTRIS_ERROR_MEMORY;
        return NULL;
    }
    memcpy(wrapped, frag_open, open_len);
    memcpy(wrapped + open_len, xml, length);
    memcpy(wrapped + open_len + length, frag_close, close_len);
    wrapped[total] = '\0';

    /* libxml2's xmlParseInNodeContext — the face behind Nokogiri's
     * Document#fragment and Node#add_child(String) — always recovers:
     * a malformed fragment yields a best-effort tree (bare `&` and a
     * stray `<` dropped, an unclosed tag closed at EOF, content after
     * a stray close dropped), never a failure. A strict parse here
     * made every such fragment an error — and 1.10.11's bare-`&`
     * strict rejection turned `add_child("<a>text & more</a>")` into
     * a ParseError (leptris-ruby adoption_spec). */
    LeptrisStatus parse_st = LEPTRIS_OK;
    LeptrisDocument tmp_doc = leptris_parse_string_flags(
        wrapped, total, LEPTRIS_PARSE_RECOVER, &parse_st);
    free(wrapped);
    if (!tmp_doc) {
        if (status) *status = parse_st;
        return NULL;
    }

    /* Force lazy promotion so we can read the tree. */
    leptris_document_ensure_promoted(tmp_doc);
    LeptrisElement tmp_root = leptris_document_root(tmp_doc);
    if (!tmp_root) {
        leptris_document_free(tmp_doc);
        if (status) *status = LEPTRIS_ERROR_PARSE;
        return NULL;
    }

    /* Build the synthetic container in dest_doc and move children. */
    LeptrisElement frag = leptris_element_create(dest_doc, "#document-fragment");
    if (!frag) {
        leptris_document_free(tmp_doc);
        if (status) *status = LEPTRIS_ERROR_MEMORY;
        return NULL;
    }

    /* Walk children of tmp_root; copy each into dest_doc via
     * leptris_element_append_copy on a temp parent, then detach.
     * (TODO 148 Phase 1 will add leptris_element_copy which makes
     * this a one-liner; until that lands we use the well-tested
     * append_copy path.) */
    LeptrisElement tmp_holder = leptris_element_create(dest_doc, "__frag_holder__");
    if (!tmp_holder) {
        leptris_document_free(tmp_doc);
        if (status) *status = LEPTRIS_ERROR_MEMORY;
        return NULL;
    }
    LeptrisNodeRef child = leptris_node_first_child(leptris_element_as_node(tmp_root));
    while (child) {
        LeptrisNodeRef next = leptris_node_next_sibling(child);
        int t = leptris_node_get_type(child);
        if (t == 0 /* ELEMENT */) {
            LeptrisElement copy = leptris_element_append_copy(tmp_holder,
                                                             (LeptrisElement)child);
            if (copy) {
                /* Detach from tmp_holder, attach to frag. */
                leptris_node_unlink(leptris_element_as_node(copy));
                leptris_element_append_child(frag, copy);
            }
        } else if (t == 1 /* TEXT */) {
            const char* s = leptris_text_node_get_content(child);
            LeptrisNodeRef n = leptris_text_node_create(dest_doc, s ? s : "");
            if (n) leptris_element_append_child(frag, (LeptrisElement)n);
        } else if (t == 2 /* COMMENT */) {
            const char* s = leptris_comment_node_get_content(child);
            LeptrisNodeRef n = leptris_comment_node_create(dest_doc, s ? s : "");
            if (n) leptris_element_append_child(frag, (LeptrisElement)n);
        } else if (t == 3 /* CDATA */) {
            const char* s = leptris_cdata_node_get_content(child);
            LeptrisNodeRef n = leptris_cdata_node_create(dest_doc, s ? s : "");
            if (n) leptris_element_append_child(frag, (LeptrisElement)n);
        } else if (t == 4 /* PI */) {
            const char* tgt = leptris_pi_node_get_target(child);
            const char* data = leptris_pi_node_get_data(child);
            LeptrisNodeRef n = leptris_pi_node_create(dest_doc,
                                                     tgt ? tgt : "",
                                                     data ? data : "");
            if (n) leptris_element_append_child(frag, (LeptrisElement)n);
        }
        child = next;
    }
    /* tmp_holder is pool-allocated; leptris_document_free reclaims it. */

    leptris_document_free(tmp_doc);
    return frag;
}


/**
 * Parse XML with custom options
 */
struct leptris_document* leptris_parse_with_options(
    const char* xml,
    size_t len,
    const leptris_parse_options* opts
) {
    /* #2293: same empty-input diagnostic as leptris_parse. */
    if (!xml || len == 0) {
        leptris_set_parse_error_at(NULL, 0, 0, "input is empty");
        return NULL;
    }

    /* For now, ignore options and use new parser
     * TODO: Implement options support in parser */
    (void)opts; /* Suppress unused parameter warning */
    return leptris_parse(xml, len);
}

/* ============================================================================
 * File I/O Operations
 * ============================================================================ */

/**
 * Load file into memory buffer (Public API)
 */
LEPTRIS_API char* leptris_load_file(const char* filepath, size_t* out_size) {
    if (!filepath) {
        if (out_size) *out_size = 0;
        return NULL;
    }

    FILE* f = fopen(filepath, "rb");
    if (!f) {
        if (out_size) *out_size = 0;
        return NULL;
    }

    /* Get file size */
    fseek(f, 0, SEEK_END);
    long fsize = ftell(f);
    fseek(f, 0, SEEK_SET);

    if (fsize < 0) {
        fclose(f);
        if (out_size) *out_size = 0;
        return NULL;
    }

    /* Allocate buffer (+1 for null terminator) */
    char* buffer = LEPTRIS_ALLOC_N(char, fsize + 1);
    if (!buffer) {
        fclose(f);
        if (out_size) *out_size = 0;
        return NULL;
    }

    /* Read file */
    size_t read_size = fread(buffer, 1, fsize, f);
    fclose(f);

    /* Null terminate */
    buffer[read_size] = '\0';

    if (out_size) *out_size = read_size;

    return buffer;
}

/**
 * Parse XML file directly (Public API)
 */
LEPTRIS_API LeptrisDocument leptris_parse_file(const char* filepath, LeptrisStatus* status) {
    if (status) *status = LEPTRIS_OK;

    if (!filepath) {
        if (status) *status = LEPTRIS_ERROR_NULL_ARG;
        return NULL;
    }

    size_t size;
    char* buffer = leptris_load_file(filepath, &size);
    if (!buffer) {
        if (status) *status = LEPTRIS_ERROR_NOT_FOUND;
        return NULL;
    }

    /* Parse the buffer */
    LeptrisDocument doc = leptris_parse_string(buffer, size, status);

    /* Free the buffer (document makes its own copies) */
    LEPTRIS_FREE(buffer);

    /* #2278: the document's URI — the path it was loaded from,
     * resolved absolute and lexically normalized (the name it was
     * loaded under; no symlink chase). fn:base-uri()/fn:document-
     * uri()/fn:static-base-uri() answer from it. A path that
     * cannot be resolved leaves the document URI-less — never a
     * parse failure. */
    if (doc) {
        char uri[8192];
        if (leptris_uri_from_path(filepath, uri, sizeof(uri)) == 0)
            leptris_document_set_uri(doc, uri);
    }

    return doc;
}

/**
 * Free document and all its contents
 */
LEPTRIS_API LeptrisStatus leptris_document_absorb(LeptrisDocument dst,
                                               LeptrisDocument src) {
    if (!dst || !src) return LEPTRIS_ERROR_NULL_ARG;
    if (dst == src) return LEPTRIS_ERROR_INVALID_ARG;
    /* No chains: an absorbed document's lifetime already belongs to
     * its absorber; re-absorbing would give one pool two owners. */
    if (src->absorbed_by || dst->absorbed_by)
        return LEPTRIS_ERROR_INVALID_ARG;

    /* Ride the xi:include child_docs chain (TODO 117): document_free
     * releases adopted children with the parent, AFTER its own tree
     * references are gone — exactly the #1548 lifetime. */
    leptris_document_adopt_child(dst, src);
    src->absorbed_by = dst;
    src->absorbed_handle = 1;
    return LEPTRIS_OK;
}

/* --- leptris_document_unabsorb (leptris-ruby#784) -----------------
 * Bounded absorb retention: an absorbed source whose memory is not
 * borrowed by the absorber's tree (it only ever donated copies) is
 * detached from the absorber's ownership chain so its own free is
 * the real release. The borrowed case keeps the #1548 guarantee. */
struct leptris_unabsorb_probe {
    const struct leptris_document* src;
    int borrowed;
};

/* #807: document-owned NODE memory is not only the pool. Elements
 * created by mutation (leptris_element_create) are carved from the
 * document's mutation blocks (element_modify.c rounds 18/21/22) —
 * malloc'd block chains on the document, released by its free.
 * leptris_pool_contains cannot see them, so a moved-by-reference
 * node carved there was reported "not borrowed" and the source's
 * release turned the absorber's tree into dangling pointers (the
 * next walk — a sibling source's unabsorb probe — SIGSEGV'd in
 * node_visit_rec). Attributes and names ride the same blocks. */
static int absorb_doc_owns_node_memory(const struct leptris_document* doc,
                                       const void* ptr) {
    if (!doc || !ptr) return 0;
    if (doc->pool && leptris_pool_contains(doc->pool, ptr)) return 1;
    for (const struct leptris_mut_elem_block* b = doc->mut_elem_blocks;
         b; b = b->next) {
        const char* lo = b->bytes;
        const char* hi =
            lo + (size_t)MUT_ELEM_BLOCK_COUNT * sizeof(struct leptris_element);
        if ((const char*)ptr >= lo && (const char*)ptr < hi) return 1;
    }
    for (const struct leptris_mut_attr_block* b = doc->mut_attr_blocks;
         b; b = b->next) {
        const char* lo = b->bytes;
        const char* hi =
            lo + (size_t)MUT_ATTR_BLOCK_COUNT * sizeof(struct leptris_attribute);
        if ((const char*)ptr >= lo && (const char*)ptr < hi) return 1;
    }
    for (const struct leptris_mut_name_block* b = doc->mut_name_blocks;
         b; b = b->next) {
        const char* lo = b->bytes;
        const char* hi = lo + MUT_NAME_BLOCK_BYTES;
        if ((const char*)ptr >= lo && (const char*)ptr < hi) return 1;
    }
    return 0;
}

static void unabsorb_probe_visit(void* user, LeptrisNodeRef node,
                                 int entering, int depth) {
    struct leptris_unabsorb_probe* probe =
        (struct leptris_unabsorb_probe*)user;
    (void)entering;
    (void)depth;
    if (probe->borrowed || !node) return;
    if (absorb_doc_owns_node_memory(probe->src, (const void*)node))
        probe->borrowed = 1;
}

/* Unlink `src` from `dst`'s adopted-children chain (the #117 chain
 * leptris_document_adopt_child threads and absorb rides). */
static void absorb_unlink_adopted_child(struct leptris_document* dst,
                                        struct leptris_document* src) {
    struct leptris_document* prev = NULL;
    for (struct leptris_document* ch = dst->child_docs; ch;
         prev = ch, ch = ch->next_adopted) {
        if (ch != src) continue;
        if (prev)
            prev->next_adopted = ch->next_adopted;
        else
            dst->child_docs = ch->next_adopted;
        if (dst->child_docs_tail == ch)
            dst->child_docs_tail = prev;
        ch->next_adopted = NULL;
        return;
    }
}

LEPTRIS_API LeptrisStatus leptris_document_unabsorb(LeptrisDocument src) {
    if (!src) return LEPTRIS_ERROR_NULL_ARG;
    struct leptris_document* dst = src->absorbed_by;
    if (!dst) return LEPTRIS_OK;
    /* #1557: the absorber died first and deferred the real release
     * to this handle — its free already releases; nothing to detach. */
    if (src->absorbed_deferred) return LEPTRIS_OK;

    struct leptris_unabsorb_probe probe;
    probe.src = src;
    probe.borrowed = 0;
    /* #807: a borrowed node can live in ANY absorber tree up the
     * absorb chain, not only the immediate absorber's. Nodes move by
     * reference from a source into its direct absorber; when that
     * absorber is itself absorbed and its tree is moved up into ITS
     * absorber (leptris_document_adopt_move), the direct absorber's
     * own root is detached and its tree empties — the moved nodes
     * (the source's among them) live in the upper absorber's tree.
     * Walking only `dst` reported "not borrowed" and freed the
     * source's memory under the live tree (SIGSEGV on the next walk:
     * node_visit_rec over a sibling source's dangling document node).
     * Walk every tree in the chain up to the top absorber. An
     * ancestor marked absorbed_deferred lost its absorber first —
     * its `absorbed_by` is stale, so stop there. */
    struct leptris_document* a = dst;
    while (a && !probe.borrowed) {
        LeptrisNodeRef doc_node = leptris_document_node(a);
        if (src->pool && doc_node) {
            /* Any node reachable from an absorber tree that lives in
             * src's document memory (pool or mutation blocks) is a
             * borrowed (moved-by-reference) node: that memory must
             * stay with the absorber. */
            leptris_node_visit_entering(doc_node, unabsorb_probe_visit,
                                        &probe);
        }
        if (a->absorbed_deferred) break;
        a = a->absorbed_by;
    }
    if (probe.borrowed) return LEPTRIS_ERROR_INVALID_ARG;

    absorb_unlink_adopted_child(dst, src);
    src->absorbed_by = NULL;
    src->absorbed_handle = 0;
    return LEPTRIS_OK;
}

LEPTRIS_API void leptris_document_adopt_child(LeptrisDocument parent,
                                           LeptrisDocument child) {
    if (!parent || !child) return;
    /* Single-linked list threaded through each child's `next_adopted`.
     * Note: child_docs / child_docs_tail are CHILD's OWN adopted-
     * children list (its nested xi:include descendants).  Do NOT
     * touch them here -- overwriting destroys the chain that frees
     * the child's grandchildren when we recurse into leptris_document_free.
     *
     * Bug found by CI leak check: prior version NULLed child->child_docs
     * here, which orphaned all nested xi:include docs that had
     * already been adopted into the child. */
    child->next_adopted = NULL;
    if (parent->child_docs_tail) {
        parent->child_docs_tail->next_adopted = child;
    } else {
        parent->child_docs = child;
    }
    parent->child_docs_tail = child;
}

LEPTRIS_API void leptris_document_free(struct leptris_document* doc) {
    {
        leptris_root_doc_memo_invalidate(doc);
    }
    if (!doc) return;

    /* #1548: an absorbed document's MEMORY belongs to its absorber
     * (it rides the absorber's child_docs chain). A caller free
     * releases only the outstanding handle. #1557: unless the
     * anchor died first and DEFERRED the release to this holder —
     * then this free is the real one. */
    if (doc->absorbed_by && !doc->absorbed_deferred) {
        if (doc->absorbed_handle > 0) doc->absorbed_handle--;
        return;
    }

    /* Decrement reference count */
    if (doc->ref_count > 0) {
        doc->ref_count--;
        if (doc->ref_count > 0) return;
    }

    /* Handle new DOM tree cleanup based on allocation method */
    if (doc->new_dom_root) {
        /* In compact mode, elements are pool-allocated and freed with the pool
         * No individual free needed */
        /* The pool will be destroyed below, freeing all elements */
    }

    /* Parse diagnostics (#1200): the recover-channel list. */
    {
        leptris_diag_free(&doc->parse_diags, &doc->parse_diag_count,
                          &doc->parse_diag_cap);
    }

    /* Free document fields. Declaration metadata releases through the
     * ownership helpers (#2459: a parsed declaration's strings are
     * pool-owned and die with the pool below). */
    leptris_doc_release_encoding(doc);
    leptris_doc_release_version(doc);

    /* #2278: the document URI (leptris_parse_file / set_uri). */
    LEPTRIS_FREE(doc->doc_uri);

    /* Free DOCTYPE if present */
    if (doc->doctype) {
        leptris_doctype_free((LeptrisDoctypeNode*)doc->doctype);
    }

    /* Free custom XPath function registrations (TODO 148 Phase 5). */
    leptris_xpath_free_custom_fns(doc);

    /* Constructed-node anchors (#691): snapshot copies and
     * analyze-string trees borrowed by evaluation results. */
    for (size_t i = 0; i < doc->n_anchored_docs; i++)
        if (doc->anchored_docs[i])
            leptris_document_free(doc->anchored_docs[i]);
    LEPTRIS_FREE(doc->anchored_docs);

    /* Free element index (TODO 132) */
    if (doc->element_index) {
        leptris_element_index_free(doc->element_index);
        doc->element_index = NULL;
    }

    /* Free document-order rank cache (issue #485) */
    leptris_doc_order_index_free(doc->doc_order_index);
    doc->doc_order_index = NULL;

    /* FlatDoc is no longer used — direct_parse builds the
     * LeptrisElement tree eagerly. doc->flat_doc is always NULL. */

    /* Free DTD if present */
    if (doc->dtd) {
        ttdtd_free((LeptrisDTD*)doc->dtd);
    }

    /* Issue #541: release the serialization mem-cache. */
    free(doc->ser_cache);

    /* Document-level comment/PI nodes are pool-owned (issue #580) —
     * reclaimed with the pool; nothing to free here. */

    /* TODO 117: release adopted child documents from xi:include
     * parse="xml".  Each child was parsed into its own pool; its
     * nodes were MOVED (not copied) into our tree, so the child's
     * pool must outlive us.  Walk `next_adopted` (siblings of THIS doc)
     * and recurse into each via leptris_document_free. */
    {
        struct leptris_document* ch = doc->child_docs;
        while (ch) {
            struct leptris_document* next = ch->next_adopted;
            ch->new_dom_root = NULL;  /* Detach so leptris_document_free
                                       * doesn't try to walk the
                                       * adopted subtree. */
            ch->root = NULL;
            if (ch->absorbed_by && ch->absorbed_handle > 0) {
                /* #1557: a caller still holds this absorbed handle.
                 * Freeing here would strand it on freed memory (its
                 * later free read the cleared flag and re-released
                 * the pool — the leptris-ruby#386 double free).
                 * DEFER: detach from our chain and hand the release
                 * to the holder's leptris_document_free, which sees
                 * absorbed_deferred and runs the full release. */
                ch->absorbed_deferred = 1;
                ch->next_adopted = NULL;
            } else {
                /* #1548: the anchor's free is the REAL one — clear
                 * the absorbed state so the early handle-return
                 * above does not swallow it. */
                ch->absorbed_by = NULL;
                ch->absorbed_handle = 0;
                leptris_document_free(ch);
            }
            ch = next;
        }
        doc->child_docs = NULL;
        doc->child_docs_tail = NULL;
    }

    /* CRITICAL: drop index/root-map registrations BEFORE any
     * element storage is freed — programmatic roots live in the
     * mutation blocks and pool, and both cleanups read element
     * headers. (Round 18 added the mutation-block frees further
     * down; a programmatic root set via leptris_document_set_root
     * was read after its block was freed — ASAN use-after-free.) */
    if (doc->ref_count == 0) {
        leptris_compact_cleanup_document(doc);
    }

    if (doc->new_dom_root) {
        leptris_root_doc_unregister((LeptrisElement)doc->new_dom_root);
    }
    /* #1038: fallback-path registrations (detached elements) die
     * with the doc too — see leptris_root_doc_unregister_doc. The
     * declaration must match root_doc_map.c's size_t return or the
     * amalgamated single-TU build fails (#1217). */
    {
        leptris_root_doc_unregister_doc(doc);
    }

    /* Free owned XML buffer if present
     * For regular parsing, the document owns the buffer (copied during parsing)
     * For in-place parsing, the document also owns the buffer for consistency
     * The buffer is freed here to ensure StringViews remain valid for document lifetime
     * For stack-allocated buffers (files <= 4KB), xml_buffer_needs_free = 0 */
    /* The newline-offset table is malloc'd unconditionally at parse
     * (#1124 eager build) — free it on every path, including
     * inplace documents that don't own the xml_buffer. */
    free(doc->line_breaks);
    doc->line_breaks = NULL;
    /* Round 10: the elem_pos journal and its lazy index are
     * pool-carved — the pool destroy below reclaims them. */
    /* #1285 slice 3b: binding-wrapper map — entries die with the
     * document, so they can never outlive their nodes. */
    free(doc->wrapper_map);
    doc->wrapper_map = NULL;
    doc->wrapper_count = doc->wrapper_cap = 0;
    if (doc->xml_buffer && doc->xml_buffer_needs_free) {
        /* Release through the retained-buffer free list (see
         * memory/arena.c): large inputs would otherwise be munmapped
         * here and re-faulted page-by-page on the next parse. */
        leptris_arena_buffer_release(
            doc->xml_buffer,
            doc->xml_buffer_len + 1 + doc->xml_buffer_slack);
        doc->xml_buffer = NULL;
        /* The newline-offset table indexes the buffer; nothing can
         * resolve lines after it is gone. */
    }
    /* #1125 scratch: string-view backing — every borrowed parse
     * string dies with it. Released on every path, including
     * inplace documents (the scratch is always ours) — unless it
     * was carved from the parse arena (round 8), in which case the
     * pool destroy at the end of doc_free reclaims the whole span. */
    if (doc->parse_scratch && !doc->parse_scratch_pool_owned) {
        leptris_arena_buffer_release(
            doc->parse_scratch, doc->xml_buffer_len + 1 + 64);
        doc->parse_scratch = NULL;
    }
    /* Free mutation element blocks (round 18). Recycle: park on the
     * TLS free-list (the next doc-cycle carves the same sizes); the
     * push refuses beyond the byte cap and we free normally. */
    while (doc->mut_elem_blocks) {
        struct leptris_mut_elem_block* next = doc->mut_elem_blocks->next;
        if (!leptris_mut_recycle_push_elem(doc->mut_elem_blocks))
            free(doc->mut_elem_blocks);
        doc->mut_elem_blocks = next;
    }
    doc->mut_elem_cursor = NULL;
    doc->mut_elem_end = NULL;

    /* Free mutation name blocks (round 21). */
    while (doc->mut_name_blocks) {
        struct leptris_mut_name_block* next = doc->mut_name_blocks->next;
        if (!leptris_mut_recycle_push_name(doc->mut_name_blocks))
            free(doc->mut_name_blocks);
        doc->mut_name_blocks = next;
    }
    doc->mut_name_cursor = NULL;
    doc->mut_name_end = NULL;

    /* Free mutation attr blocks (round 22). */
    while (doc->mut_attr_blocks) {
        struct leptris_mut_attr_block* next = doc->mut_attr_blocks->next;
        if (!leptris_mut_recycle_push_attr(doc->mut_attr_blocks))
            free(doc->mut_attr_blocks);
        doc->mut_attr_blocks = next;
    }
    doc->mut_attr_cursor = NULL;
    doc->mut_attr_end = NULL;

    /* #2274: the attr index directory and every element table are
     * POOL-CARVED — the pool destroy below reclaims the storage; this
     * only clears the document's pointer. */
    doc->attr_index = NULL;

    /* #2132 phase 2: the name-intern table is POOL-CARVED (#1124
     * pattern) — the pool destroy below reclaims its storage; this
     * only clears the document's pointer. */
    leptris_name_intern_doc_release(doc);

    /* Cache the pool-allocated flag BEFORE destroying the pool —
     * pool-allocated docs are freed by leptris_pool_destroy, so
     * reading doc->doc_pool_allocated AFTER destroy is UAF. TODO 154. */
    int doc_pool_allocated = doc->doc_pool_allocated;

    /* Destroy memory pool (frees all DOM nodes allocated from it) */
    if (doc->pool) {
        leptris_pool_destroy(doc->pool);
    }

    /* Free document — UNLESS it was pool-allocated (TODO 154).
     * When pool_alloc allocated the doc, pool_destroy above already
     * reclaimed its memory. Freeing again would be a double-free.
     * leptris_document_copy and leptris_parse_fragment use calloc and
     * leave doc_pool_allocated=0, so they still get LEPTRIS_FREE'd. */
    if (!doc_pool_allocated) {
        LEPTRIS_FREE(doc);
    }
}

/**
 * Get root element of document
 */
/* No-op — direct_parse builds the LeptrisElement tree eagerly. The
 * FlatDoc + lazy-promote path (TODO 139) has been removed. Retained
 * as a single mutation-site chokepoint so callers don't need to
 * change; future lazy-construction strategies can plug in here. */
void leptris_document_ensure_promoted(struct leptris_document* doc) {
    (void)doc;
}

LEPTRIS_API LeptrisElement leptris_document_root(struct leptris_document* doc) {
    if (!doc) return NULL;

    /* TODO 139 Phase D: lazy promote. If the document was produced
     * by the flat-parse fast path, the compact-pointer tree isn't
     * built yet. Build it now — the caller is about to traverse. */
    leptris_document_ensure_promoted(doc);

    /* Check new_dom_root first (new parser), then fall back to root (old parser) */
    if (doc->new_dom_root) {
        return (LeptrisElement)doc->new_dom_root;
    }
    return (LeptrisElement)doc->root;
}

LEPTRIS_API LeptrisNodeRef leptris_document_first_child(
    struct leptris_document* doc) {
    if (!doc) return NULL;
    leptris_document_ensure_promoted(doc);
    /* #580 document-children chain; chain-less documents fall back
     * to the root element — the same view as the document node's
     * first-child semantics. */
    if (doc->doc_children_head) {
        return (LeptrisNodeRef)doc->doc_children_head;
    }
    return (LeptrisNodeRef)(doc->new_dom_root ? doc->new_dom_root
                                              : doc->root);
}

LEPTRIS_API LeptrisDTD* leptris_document_get_dtd(LeptrisDocument doc) {
    if (!doc) return NULL;
    if (!doc->dtd) {
        /* No DOCTYPE internal subset: lazily create an empty DTD on
         * the document's pool — the handle for attaching an external
         * subset. Document-owned (owns_pool stays 0): released by
         * leptris_document_free with the pool. */
        doc->dtd = leptris_dtd_create(doc->pool);
    }
    return (LeptrisDTD*)doc->dtd;
}

/**
 * Serialize document to XML string
 */
LEPTRIS_API char* leptris_serialize_document(struct leptris_document* doc) {
    if (!doc) return NULL;

    /* Set up serialization options based on document properties */
    LeptrisSerializeOptions opts = { 0 };

    /* If document had XML declaration, include it */
    if (doc->had_declaration && doc->xml_version) {
        opts.xml_declaration = 1;
        opts.encoding = doc->encoding;
    } else {
        opts.xml_declaration = 0;
        opts.encoding = NULL;
    }

    /* Default to compact mode */
    opts.indent = 0;

    /* Use the new serialization API */
    return leptris_document_serialize(doc, &opts);
}

/* ============================================================================
 * Memory Management Helpers
 * ============================================================================ */

/**
 * Free string returned by libleptris (Public API)
 */
LEPTRIS_API void leptris_free_string(char* str) {
    if (str) {
        LEPTRIS_FREE(str);
    }
}

/* One-pass entity pre-scan (#745): 1 when the buffer carries a
 * named entity that is not one of the five predefined XML entities
 * (numeric character references are fine too). A bare '&' without
 * a ';' is not an entity reference — the parser reports it. */
LEPTRIS_API int leptris_str_has_nonstandard_entity(const char* s,
                                                   size_t len) {
    if (!s || len < 3) return 0;
    const char* end = s + len;
    for (const char* p = s; p < end; p++) {
        if (*p != '&') continue;
        /* Entity names have no fixed length cap in XML; anything
         * beyond the longest realistic name is not an entity
         * reference (or the parser will say so). */
        size_t span = 0;
        const char* q = p + 1;
        while (q < end && *q != ';' && *q != '&' && *q != '<' &&
               span < 64) {
            q++;
            span++;
        }
        if (q >= end || *q != ';' || span == 0) continue;   /* not &name; */
        if (p[1] == '#') continue;                          /* numeric */
        const char* name = p + 1;
        switch (span) {
            case 2:
                if (name[0] == 'l' && name[1] == 't') continue;
                if (name[0] == 'g' && name[1] == 't') continue;
                break;
            case 3:
                if (name[0] == 'a' && name[1] == 'm' &&
                    name[2] == 'p') continue;
                break;
            case 4:
                if (name[0] == 'q' && name[1] == 'u' &&
                    name[2] == 'o' && name[3] == 't') continue;
                if (name[0] == 'a' && name[1] == 'p' &&
                    name[2] == 'o' && name[3] == 's') continue;
                break;
            default:
                break;
        }
        return 1;
    }
    return 0;
}


/* ============================================================================
 * Document String Finalization
 * ============================================================================ */

/* Forward declaration for recursive helper */
static void finalize_element_strings(LeptrisElement elem, LeptrisMemoryPool* pool);

/* Helper: Finalize strings for a single element.
 *
 * `pool` is passed explicitly (rather than read from elem->document)
 * because child elements may not have their document back-pointer set
 * yet during this recursion — TODO 25.
 *
 * We bypass the lazy-conversion accessors (leptris_element_get_name etc.)
 * and route directly through leptris_sv_to_cstr_pooled so the resulting
 * strings are pool-owned.  The accessors would otherwise fall back to
 * calloc when elem->document is NULL, leaking. */
static void finalize_element_strings(LeptrisElement elem, LeptrisMemoryPool* pool) {
    if (!elem) return;

    /* Convert element name StringView to NULL-terminated string.
     *
     * TODO 25: pool is always non-NULL when called from
     * name_view removed (TODO 90) — name is set eagerly by create_with_view.
     * namespace_uri_view + prefix_view removed (TODO 90) — both are now
     * set eagerly by the parser via pool-strdup. */

    /* Convert all attribute StringViews — direct walk (TODO 185):
     * the old `for i < attr_count: get_attribute_by_index(elem, i)`
     * re-walked the list from the head for every index — O(K²) per
     * element, 4,950 walks at K=100 (~5M per parse). */
    for (struct leptris_attribute* attr = leptris_element_get_first_attribute(elem);
         attr; attr = leptris_attr_next(attr)) {
        if ((uintptr_t)attr < 0x1000) continue;  /* Invalid pointer */

        /* Single representation (round 4): entity values expand INTO
         * the view (owned pool copy); everything else already reads
         * correctly from the zero-copy view. */
        LeptrisStringView ev = leptris_attr_value_sv(attr);
        if (attr_has_entities(attr) && !leptris_sv_is_empty(&ev)) {
            if ((uintptr_t)ev.data >= 0x1000) {
                char* expanded =
                    leptris_decode_entities_view(&ev, pool);
                if (expanded) {
                    leptris_attr_value_set_heap(attr, leptris_sv_from_cstr(expanded));
                    attr_set_entities(attr, 0);
                }
            }
        }
        /* TODO 173: namespace_uri lives in the attr ns_cache side
         * table (int32 offset, round 19). The cache struct itself
         * never moves, so decode once and mutate through it. */
        struct leptris_attr_ns_cache* nsc = attr_get_ns_cache(attr);
        if (nsc && !nsc->namespace_uri &&
            !leptris_sv_is_empty(&nsc->namespace_uri_view)) {
            if ((uintptr_t)nsc->namespace_uri_view.data >= 0x1000) {
                nsc->namespace_uri =
                    leptris_sv_to_cstr_pooled(&nsc->namespace_uri_view, pool);
            }
        }
    }

    /* Recursively finalize strings for all children */
    LeptrisNode* child = (LeptrisNode*)leptris_element_get_first_child(elem);
    while (child) {
        /* Only process element children recursively */
        if (child->type == LEPTRIS_NODE_TYPE_ELEMENT) {
            finalize_element_strings((LeptrisElement)child, pool);
        }

        /* CRITICAL FIX: Use generic next_sibling accessor instead of manual field access!
         * The old code assumed all node types had next_sibling at the same offset,
         * but LeptrisPINode has extra fields (target, data) before next_sibling.
         * This was causing bus errors when accessing next_sibling for PI nodes.
         * The generic leptris_node_get_next_sibling() function handles all node types correctly. */
        child = leptris_node_get_next_sibling(child);
    }
}

/**
 * Finalize all StringViews in document to NULL-terminated strings (Public API)
 *
 * This function eagerly converts all StringViews to NULL-terminated strings,
 * eliminating lazy conversion overhead during queries. This is especially
 * important for Read-Many workloads where the same document is queried multiple times.
 */
LEPTRIS_API int leptris_document_finalize_strings(LeptrisDocument doc) {
    if (!doc) return 0;

    LeptrisElement root = leptris_document_root(doc);
    if (!root) return 0;

    /* Recursively finalize all strings in the document tree.
     * Pass doc->pool explicitly — see TODO 25. */
    finalize_element_strings(root, doc->pool);

    return 1; /* Success */
}

/* ---- Freeze API (TODO 88) ---- */

LEPTRIS_API LeptrisStatus leptris_document_freeze(LeptrisDocument doc) {
    if (!doc) return LEPTRIS_ERROR_NULL_ARG;
    leptris_document_freeze_tree(doc);
    return LEPTRIS_OK;
}

LEPTRIS_API int leptris_document_is_frozen(LeptrisDocument doc) {
    if (!doc) return 0;
    LeptrisElement root = leptris_document_root(doc);
    if (!root) return 0;
    LeptrisNode* root_node = (LeptrisNode*)root;
    return root_node->frozen ? 1 : 0;
}

