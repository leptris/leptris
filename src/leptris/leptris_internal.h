/* libleptris - Internal data structures
 * Copyright (c) 2024, Ribose Inc.
 * All rights reserved.
 *
 * INTERNAL HEADER - Not part of public API
 * These structures are implementation details and may change between versions.
 */

#ifndef LEPTRIS_INTERNAL_H
#define LEPTRIS_INTERNAL_H

/* LEPTRIS_LOCAL (internal-linkage marker) lives in common/port.h,
 * next to its sibling LEPTRIS_THREAD_LOCAL — both are portability
 * markers, and dom/ headers that never see this file use it too. */

#include <stddef.h>
#include <stdint.h>

/* Linkage marker source: declarations mirrored between this header
 * and the public leptris.h must expand LEPTRIS_API identically in
 * every TU (C2375 on MSVC otherwise). Pull the real definition —
 * no fallback macro, which would poison leptris.h's #ifndef guard. */
#include "../include/leptris.h"
#include <stdlib.h>
#include <string.h>

/* Memory pool for fast DOM allocation */
#include "memory/pool.h"

/* StringView for zero-copy string handling */
#include "common/string_view.h"

/* LEPTRIS_THREAD_LOCAL for the parse-default TLS below. */
#include "common/port.h"

/* Forward declarations - actual typedefs in respective headers */
struct leptris_element;  /* typedef in dom/element.h */
struct leptris_compact_overflow_entry;  /* typedef in dom/compact.h */
struct leptris_element_index;  /* typedef in dom/element_index.h */

/* ============================================================================
 * Error Codes (Internal)
 * ============================================================================ */

typedef enum {
    LEPTRIS_ERROR_NONE = 0,
    LEPTRIS_ERROR_MEMORY_ALLOCATION,
    LEPTRIS_ERROR_PARSE_FAILED,
    LEPTRIS_ERROR_XPATH_EVALUATION,
    LEPTRIS_ERROR_XPATH_SYNTAX,
    LEPTRIS_ERROR_XPATH_FUNCTION,
    LEPTRIS_ERROR_EVAL_CONTEXT,
    LEPTRIS_ERROR_INVALID_ARGUMENT,
    LEPTRIS_ERROR_NULL_INPUT,
    LEPTRIS_ERROR_EMPTY_INPUT,
    LEPTRIS_ERROR_OUT_OF_MEMORY,
    LEPTRIS_ERROR_INVALID_XML
} leptris_error_code;

/* ============================================================================
 * Internal Structures - Match ext/leptris/leptris.h but without Ruby
 * ============================================================================ */

/* Tag values for the XPath-SYNTHETIC node structs (LeptrisAttributeNode,
 * LeptrisNamespaceNode, XPathTextNode below). They share the value space
 * of the public LeptrisNodeKind carried by every real DOM node
 * (element=0, text=1, comment=2, cdata=3, pi=4, doctype=5): synthetic
 * kinds use values the public enum never produces, so reading the first
 * int of any entry in a mixed nodeset classifies it unambiguously
 * (issue #477). Do not renumber into 0..5. */
typedef enum {
    LEPTRIS_NODE_ELEMENT = 0,     /* == public LEPTRIS_NODE_TYPE_ELEMENT */
    LEPTRIS_NODE_ATTRIBUTE = 6,   /* == public reserved LEPTRIS_NODE_TYPE_ATTRIBUTE */
    LEPTRIS_NODE_NAMESPACE = 7,
    LEPTRIS_NODE_TEXT = 8         /* synthetic text() result node */
} LeptrisNodeType;

/* Document-level nodes (issue #580): real pool comment/PI nodes
 * chained with the root element as the document node's children —
 * [prolog..., root, epilog...] in document order (libxml2 model).
 * Every document-level consumer (serializer, c14n, the #526 flat
 * accessors, XSLT numbering, the XPath document-node axes) walks
 * this single chain; the separate side-list store is gone. */

/* Document structure */
/* Mutation-block geometry (rounds 18/21/22). Shared by the carvers
 * (element_modify.c) and the per-thread recycle (mut_recycle.c),
 * whose byte accounting must match the carve mallocs exactly. */
#define MUT_ELEM_BLOCK_COUNT 1024
#define MUT_NAME_BLOCK_BYTES 4096
#define MUT_ATTR_BLOCK_COUNT 128

/* Contiguous block of mutation elements (round 18). Chained via
 * next; freed with the document. Elements are carved from [base,
 * base+count). */
struct leptris_mut_elem_block {
    struct leptris_mut_elem_block* next;
    /* Raw storage for N contiguous leptris_element structs; typed
     * as bytes to avoid an incomplete-type dependency. */
    char bytes[];
};

/* Round 21 twin: chained blocks for mutation-created element NAME
 * storage. Names are short (element names, not content); carved
 * bump-style, freed with the document. */
struct leptris_mut_name_block {
    struct leptris_mut_name_block* next;
    char bytes[];
};

/* Round 22: chained blocks for mutation-created ATTRIBUTE structs.
 * Contiguous 40-byte stride keeps sequentially-created attrs of one
 * element adjacent — their cp16 `next` edges stay in-range instead
 * of hitting the compact-overflow path (the round-18 element-block
 * win, applied to attrs). */
struct leptris_mut_attr_block {
    struct leptris_mut_attr_block* next;
    char bytes[];
};

struct LeptrisDiag;

/* #1124 source-offset side table entry (open addressing,
 * Fibonacci hash — elem_pos.c). */
struct leptris_elem_pos_entry {
    struct leptris_element* elem;
    uint32_t start_tag_end;
    uint32_t element_end;
};


struct leptris_document {
    struct leptris_element* root;             /* Root element (legacy API) */

    /* Recover-class parse diagnostics (#1200): the DOM parse's
     * parity surface with the SAX lane's recover errors. Pool-free
     * list (leptris_diag_* owns it); released in document_free. */
    struct LeptrisDiag* parse_diags;
    int parse_diag_count;
    int parse_diag_cap;

    /* EXSLT-style extension pack enabled via leptris_exslt_enable
     * (TODO.concurrency/06). */
    int exslt_enabled;
    /* Active XSLT transform state (TODO.transform 04/05): while a
     * transform runs on this document, leptris_xpath_build_custom_
     * registry registers the XSLT function bridge (current/key/
     * format-number/generate-id/system-property/document + EXSLT
     * node-set/regexp/date) with this pointer as the handlers'
     * user_data. Set only for the transform's duration (save/
     * restore in xslt_transform); NULL otherwise. Concurrent
     * transforms of the SAME document are not supported — one
     * document per mutating thread, per the README model. */
    void* xslt_state;
    /* Schematron validation state (lane 16.5): while a schema
     * validation runs on this document, leptris_xpath_build_
     * custom_registry registers key() with the schema's xsl:key
     * declarations as backing. Same save/restore discipline as
     * xslt_state — set for the validate call only, with registry
     * invalidation on both sides. */
    void* sch_state;
    char* encoding;                 /* UTF-8 assumed, but store if specified */
    /* #2278: the document's URI — the resolved path for
     * leptris_parse_file, the caller's URL for the in-memory setter
     * (leptris_document_set_uri), NULL for a string parse. The root
     * of every fn:base-uri()/fn:document-uri() answer and the
     * standalone engine's static base URI (dom/leptris_node_base_uri,
     * xpath/functions_ext31.c). Document-owned (LEPTRIS_FREE). */
    char* doc_uri;
    /* Issue #580: the document node's child chain (see the comment
     * above) — LeptrisNodeRef comment/PI nodes + the root element. */
    void* doc_children_head;
    void* doc_children_tail;
    size_t ref_count;               /* Reference counting for memory management */
    void* new_dom_root;             /* New DOM tree root (LeptrisElement) for serialization */
    /* Lazy XPath document node (LEPTRIS_NODE_TYPE_DOCUMENT
     * singleton — dom/document_node.h). XSLT's initial context and
     * "/" pattern matching run on it. */
    void* document_node;
    /* Constructed-node anchors (#691): documents holding snapshot
     * copies / analyze-string result trees, released with THIS
     * document so borrowed nodes live exactly as long as the
     * source tree (the ctx owned_docs chain dies at public-eval
     * return and cannot serve plain leptris_xpath_eval results).
     * Absorbed documents (#1548) ride the SAME chain: a doomed
     * scratch doc's pool is released with the absorbing document,
     * letting the splice adoption gate move nodes by reference. */
    struct leptris_document** anchored_docs;
    size_t n_anchored_docs;
    size_t cap_anchored_docs;
    /* #1548 absorb-adoption: set by leptris_document_absorb on the
     * SOURCE. absorbed_by owns this document's lifetime (it is in
     * absorbed_by->anchored_docs); cross-document splice adoption
     * into absorbed_by moves nodes by reference instead of
     * copying. absorbed_handle counts outstanding CALLER handles:
     * the caller's leptris_document_free releases only the handle
     * (the anchor frees the memory later). */
    struct leptris_document* absorbed_by;
    int absorbed_handle;
    /* #1557: the absorber died while this handle was outstanding —
     * the anchor deferred the pool release to THIS holder's free,
     * so leptris_document_free must run the full release (not the
     * handle-only early return). */
    int absorbed_deferred;
    /* XML Declaration support */
    char* xml_version;              /* "1.0", "1.1", etc. or NULL if not present */
    int standalone;                 /* -1=not set, 0=no, 1=yes */
    int decl_encoding_verbatim;     /* #1094: set_encoding declared the
                                     * body's encoding; never re-spell it */
    int had_declaration;            /* 1 if input had <?xml?>, 0 otherwise */
    /* #2459: a PARSED declaration's encoding / xml_version are carved
     * from the document's own pool (no strdup+free pair per parse).
     * Bit 0 = encoding pool-owned, bit 1 = xml_version pool-owned;
     * every replacement installs a heap copy and clears its bit. The
     * release goes through leptris_doc_release_{encoding,version}. */
    int meta_pool_owned;
    /* 1 if ANY namespace declaration exists anywhere in the
     * document (parse or mutation). XPath 1.0 §2.3: an unprefixed
     * name test matches only no-namespace elements; when this is 0
     * every element is no-namespace and the hot name-match paths
     * skip the namespace check entirely (issue #525). */
    int has_namespaces;
    int has_bom;                    /* 1 if UTF-8 BOM was present, 0 otherwise */
    /* Issue #541 mem-cache: the last successful serialization. */
    unsigned ser_version;          /* bump on any mutation */
    char* ser_cache;
    size_t ser_cache_len;
    unsigned ser_cache_version;
    int ser_cache_text;
    int ser_cache_omit;
    int ser_cache_indent;
    /* DOCTYPE support */
    void* doctype;                  /* LeptrisDoctypeNode* or NULL */
    void* dtd;                      /* LeptrisDTD* - Parsed DTD declarations */
    /* Memory pool for fast DOM node allocation */
    LeptrisMemoryPool* pool;         /* Pool allocator (owns all DOM nodes) */
    /* Per-document allocator hooks (TODO 74) — set BEFORE parsing to
     * override the thread-default globals.  NULL = use defaults. */
    leptris_allocation_function  alloc_hook;
    leptris_deallocation_function dealloc_hook;
    /* Compact pointer support */
    void* page_base;                /* Base pointer for compact pointer decoding */
    struct leptris_compact_overflow_entry* overflow_entries; /* Per-document overflow entry list head */
    /* In-place parsing support (zero-copy optimization) */
    char* xml_buffer;               /* Owned writable XML buffer (NULL if not in-place) */
    size_t xml_buffer_len;       /* Length of xml_buffer */
    int xml_buffer_needs_free;   /* 1 if xml_buffer needs free(), 0 if stack/const */
    /* #1125 scratch design: the parser NUL-terminates in place on
     * this copy; every borrowed string view points into it. Always
     * document-owned: either released with len + 1 + 64 at
     * leptris_document_free, or — lane-18 round 8 — carved from the
     * parse arena (parse_scratch_pool_owned = 1) so pool destroy
     * reclaims it. xml_buffer stays byte-identical to the input by
     * construction. */
    char* parse_scratch;
    int parse_scratch_pool_owned;   /* 1 = arena-carved, no release */
    /* Extra allocation past len+1: the parser's owns-copy over-
     * allocates 64 zeroed bytes for slack-backed probe windows. The
     * release path must hand the retention free-list the TRUE size
     * or later best-fit reuses under-advertise the block. */
    unsigned xml_buffer_slack;
    /* Lazy line resolution (issue #223 follow-up): parse-created
     * nodes store byteOffset+1 in base.line; leptris_node_line builds
     * this newline-offset table ONCE per document (memchr hop over
     * xml_buffer) and resolves queries via binary search, caching
     * the result in the node with the high bit set. NULL = not yet
     * built. Freed with the document. */
    /* #1285 slice 3b: binding_wrapper left the node base (#262's
     * FFI cache was never adopted — zero callers in leptris-ruby/py
     * — and its stale-pointer bug class, #421, is structural). The
     * public get/set API now serves from this lazily-allocated
     * open-addressed map, keyed by node pointer; it dies with the
     * document so entries can never outlive their nodes. NULL until
     * the first set — documents that never wrap pay nothing. */
    struct leptris_wrapper_entry* wrapper_map;
    size_t wrapper_count, wrapper_cap;
    int html_mode;   /* #1309: HTML-parsed / create_html documents
                          serialize with the §16.2 HTML method by
                          default (libxml2/Nokogiri behavior). */
    uint32_t* line_breaks;
    /* #1285 slice 3a: parser-recorded source offsets (#1124) moved
     * OUT of the element struct — open-addressed insert-only table
     * keyed by element pointer, cold consumers only (diagnostics).
     * Frees in leptris_document_free. */
    struct leptris_elem_pos_entry* elem_pos;
    size_t elem_pos_count, elem_pos_cap;
    /* Lane-18 round 10: the side table is an append-only JOURNAL
     * (pool-carved, zeroed never — the 384-byte inline table and its
     * per-document memset are gone). Parse appends at element open
     * and updates by slot at close (O(1), no hash, no lookup).
     * Lookups scan linearly; a pool-carved open-addressed index is
     * built lazily when a large journal is first probed. Both die
     * with the pool. */
    struct leptris_elem_pos_entry* elem_pos_index;
    size_t elem_pos_index_cap;      /* 0 = index not built */
    size_t elem_pos_index_count;    /* journal count at build time */
    size_t line_break_count;
    /* Attribute index DIRECTORY (mutation path, #2274): open-addressed
     * element -> that element's own attr table (struct
     * leptris_attr_table, keyed by name hash). Built lazily on the
     * first set/remove_attribute that crosses the walk threshold;
     * each element gets its table on first touch (one O(N) chain walk
     * amortized per element). Safe with raw pointers because nodes are
     * arena-backed and unlink-never-frees — entries outlive any
     * detach. remove_attribute tombstones the TABLE slot. The
     * directory, its slots and every table are POOL-CARVED (#1124
     * journal pattern): the pool destroy reclaims them and
     * document_free only clears this pointer. NULL = unused
     * (never-mutated documents pay nothing). */
    struct leptris_attr_index* attr_index;
    /* Per-document element-name intern table (#2132 phase 2; SSOT
     * dom/name_intern.h). Built lazily on the first
     * element_create/set_name — the table and its slot arrays are
     * POOL-CARVED (#1124 journal pattern), so parse-only documents
     * never allocate anything and doc-cycles pay no heap traffic.
     * document_free clears the pointer via
     * leptris_name_intern_doc_release; the pool destroy reclaims the
     * storage. */
    struct leptris_name_intern* name_intern;
    /* Mutation attr-tail cache (the 195a child-tail twin): elements
     * carry no last-attribute edge (64-byte layout law), so appends
     * would otherwise walk the list — O(N^2) for programmatic attr
     * builds. Sequential set_attribute on one element is O(1). */
    struct leptris_element* mut_attr_elem;
    struct leptris_attribute* mut_attr_tail;
    /* Mutation element bump block (round 18): leptris_element_create
     * was allocating each mutation element via the pool extension
     * path — a separate malloc per element, scattered across heap
     * regions. Parent edges (root→child) crossed regions → every
     * edge hit the compact-overflow table; sibling edges (cp16)
     * missed when mallocs weren't adjacent. Measured: 33× behind
     * pugixml on sequential append.
     *
     * This bump block keeps mutation elements CONTIGUOUS: sibling
     * edges stay in cp16 range, parent edges in int32 range, zero
     * overflow-table hits. Grows geometrically; blocks are chained
     * and freed with the document. */
    struct leptris_mut_elem_block* mut_elem_blocks;
    struct leptris_element* mut_elem_cursor;
    struct leptris_element* mut_elem_end;
    /* #2461 create-freshness certificate: the element this document's
     * leptris_element_create returned LAST (NULL until the first
     * create; zeroed by construction, and leptris_document_copy
     * callocs a fresh struct so a copy never inherits the source's
     * stamp). Stamped at every create return point — INCLUDING the
     * pool-fallback ones — and by nothing else.
     *
     * It is a SAME-DOCUMENT proof only: a pointer equality against
     * this per-document slot can hold only for an element THIS
     * document created, so the #1528 foreign-node adoption check is
     * answered in one load instead of the mut-block extent compare
     * (two loads of fields the create call had just stored, plus the
     * range arithmetic — the create-then-append row paid ~2 ns for
     * it). It says nothing about the element's current edges: the
     * childless and parentless probes in leptris_element_append_child
     * stay load-bearing, because a certified element may since have
     * gained a child (the #1636 cycle guard) or a parent (the #2132
     * move contract, SameDocAppendOfAttachedChildMoves Case B). */
    struct leptris_element* mut_last_created;
    /* Per-doc chain of this document's root-doc-map entries (#1038
     * sweep successor): register pushes, document_free walks THIS
     * list instead of sweeping all 256 TLS buckets — the sweep was
     * ~42% of small-document parse+free cost. Void-typed to avoid a
     * header cycle; root_doc_map.c owns the layout. */
    void* map_entries;
    /* Mutation name bump block (round 21): element_create's name
     * copy went through leptris_pool_strdup → arena_alloc (call
     * chain + strlen + slack checks, ~9ns for a 2-byte name).
     * Carving from a per-doc contiguous block is a bump + memcpy +
     * NUL. Freed with the document. */
    struct leptris_mut_name_block* mut_name_blocks;
    char* mut_name_cursor;
    char* mut_name_end;
    /* Mutation attr bump block (round 22). */
    struct leptris_mut_attr_block* mut_attr_blocks;
    struct leptris_attribute* mut_attr_cursor;
    struct leptris_attribute* mut_attr_end;
    /* Definition follows this struct (needed by document_free). */

    /* Document-scoped state (TODO 27/38 phase 2).
     *
     * Previously these were process-global (or __thread).  Moving
     * them to the document lets two documents in the same thread
     * have different settings — important for libraries that mix
     * trusted and untrusted XML.
     *
     * `strict_mode` defaults to the value of g_leptris_strict_mode
     * at document creation; callers can override via
     * leptris_document_set_strict().
     *
     * `alloc_hook` / `dealloc_hook` default to the thread-local
     * hooks; per-document overrides are TODO 38 phase 3. */
    int strict_mode;

    /* Element index (TODO 132) — lazily-built flat array + per-name
     * buckets for O(1) descendant queries. Built on SECOND axis
     * query (TODO 190): building costs two tree walks + per-name
     * bucket allocations, which a single-query document never
     * recovers — the first query walks directly and only repeat
     * queries pay for the index. NULL until then. */
    struct leptris_element_index* element_index;
    unsigned axis_query_count;  /* axis queries seen at axis_mutation_version
                                 * without an index (reset on mutation) */
    unsigned axis_mutation_version; /* mutation_version of the current
                                     * axis_query_count run; a mismatch
                                     * restarts the build threshold so a
                                     * mutate+query loop never rebuilds
                                     * the whole index per query */
/* The subtree index amortizes only when a document takes MORE axis
 * queries than the build costs (~2 whole-tree walks, TODO 190
 * profile). Parse-then-query-once-or-thrice workloads (serialbench's
 * exact shape) never recover the build — the threshold keeps them on
 * the walk path; long-lived documents build at the fourth and
 * amortize from there. (#1842 Track C-tail.) */
#define LEPTRIS_ELEMENT_INDEX_MIN_QUERIES 8u

    /* Document-order rank table (issue #485) — one preorder walk
     * assigns every node an integer rank used to sort merged
     * nodesets into document order. Cached here so repeated queries
     * don't rewalk the tree; rebuilt when mutation_version moves.
     * Bumped by leptris_element_index_invalidate, which every DOM
     * mutation path already calls. */
    void* doc_order_index;
    unsigned mutation_version;

    /* Mutation tail caches (TODO 195): the public API's append /
     * set-attribute walk to the tail because elements carry no
     * last-child edge (64 B layout law, TODO 155). Sequential
     * mutation — the dominant programmatic-build pattern — appends
     * to the SAME parent, so a cached tail makes the common case
     * O(1). Result-tree construction INTERLEAVES parents (XSLT
     * appends <b> to <out>, then <t>/<a> to <b>, then the next
     * <b>...), and a one-entry cache thrashed exactly there: every
     * other top-level append rewalked the child chain (#682 —
     * ~2M sibling hops on a 2000-book transform). A direct-mapped
     * array keyed by the element address keeps interleaved parents
     * O(1) too. Entries are verified via the child's parent
     * back-pointer; stale entries fall back to the walk. */
    struct leptris_mut_tail {
        struct leptris_element* parent;
        struct leptris_node* child;
    /* 64 slots: HTML parses alternate a persistent parent (body)
     * with a fresh child-parent every element pair — at 8 slots the
     * body entry was evicted ~1/8 pairs and each miss walked the
     * whole child chain (O(n^2) on element/entity-heavy pages). */
    } mut_tail[64];
    /* #2459: mut_tail is NOT zeroed at construction (1 KB of the
     * 1.6 KB construction memset — a parsed document never mutates).
     * The slots are garbage until the first mutation reads or writes
     * them; leptris_doc_mut_tail_init zeroes them once. Lives after
     * the array so leptris_doc_storage_zero's tail memset covers it. */
    int mut_tail_inited;

    /* FlatDoc + lazy-promote removed — direct_parse builds the
     * LeptrisElement tree eagerly. Retained as an always-zero field
     * so leptris_document_ensure_promoted (a public-facing no-op
     * chokepoint) can stay in the API without ABI churn. */
    int _unused_post_flat_removal;

    /* TODO 117: adopted child documents from xi:include parse="xml".
     * The included doc's pool is owned by this document -- the
     * included nodes were MOVED (not copied) into our tree, so they
     * live in the included doc's pool.  `child_docs` / `child_docs_tail`
     * are the head/tail of OUR adopted-children list (single-linked
     * via `next_adopted` on each child so we can append in O(1) without
     * needing a "next" pointer on the parent).  Typically very short
     * (a handful of xi:include directives). */
    struct leptris_document* child_docs;
    struct leptris_document* child_docs_tail;  /* Append in O(1). */
    struct leptris_document* next_adopted;    /* Singly-linked sibling. */

    /* Custom XPath function registrations (TODO 148 Phase 5).
     * Each entry stores a (name, fn, user_data) triple; the
     * evaluator merges them with the standard XPath 1.0 library
     * when building the per-context function registry. Standard
     * functions win name collisions. */
    struct leptris_custom_xpath_fn* custom_xpath_fns;

    /* Set when this doc struct was allocated from the document's
     * own pool. leptris_document_free must skip the LEPTRIS_FREE(doc)
     * call in that case — the pool destroy reclaims it. Heap-
     * allocated docs (leptris_document_copy, leptris_parse_fragment)
     * leave this 0 and get freed via LEPTRIS_FREE. TODO 154. */
    int doc_pool_allocated;

    /* Cached merged function registry (TODO.transform perf): built
     * once from custom_xpath_fns + exslt_enabled + xslt_state, then
     * REUSED by every evaluation context on this document. A
     * transform builds ~45 registrations per expression otherwise.
     * Invalidate (free + NULL) whenever any of the three inputs
     * changes; document_free releases it. Evaluation contexts mark
     * it borrowed so their cleanup leaves it alive. */
    void* cached_fn_registry;

    /* Snapshot of this document's last failing parse message
     * (TODO.concurrency/01; thread-safe alternative to the
     * thread-local channel). LAST FIELD BY DESIGN (lane-18 round
     * 17c): construction zeroes sizeof(*doc) - 256 and NULs this
     * buffer's first byte — every writer NUL-terminates (strncpy
     * with explicit bound), the only reader gates on [0], so the
     * 256 bytes of dead zeroing leave the parse hot path. */
    char last_error_message[256];
};

/* Attribute index for the mutation path — two open-addressed levels
 * under one discipline (see doc->attr_index). Defined here so the
 * document reaches the directory head; all logic lives in
 * dom/element_modify.c. Everything below is POOL-CARVED: the pool
 * destroy reclaims it, there is no free path of its own. */

/* A per-ELEMENT table: name-hash -> attribute, keyed without the
 * element pointer (the table already belongs to one). Open addressing
 * over PACKED 8-byte slot words — high 32 bits the key, low 32 bits an
 * index+1 into the dense value array — so a probe and the insert that
 * follows it touch ONE cache line (the split key/value arrays of the
 * first cut touched two: the random value store cost as much as the
 * probe). Key encoding: 0 = EMPTY (a probe stops), 1 = TOMBSTONE (a
 * probe continues; remove_attribute writes it), anything else the live
 * key (attr_index_key, which never yields 0/1 — see attr_tbl_key).
 * Values live in insertion order in a dense array appended
 * sequentially and sized cap/2 with the slots (the 50% load gate
 * bounds live+dead entries below that), so growth is one carve. */
struct leptris_attr_table {
    uint64_t* slots;                 /* NULL: poisoned (an insert could not
                                        land; rebuilt from the chain on the
                                        element's next touch) */
    struct leptris_attribute** vals; /* dense; entry k is vals[k] */
    size_t cap;                      /* power of two */
    size_t used;                     /* live + tombstones */
    size_t nvals;                    /* dense entries in use (incl. dead) */
};

/* The per-DOCUMENT directory: element -> table. One record per indexed
 * element, so it stays a few KB and cache-resident; records are
 * permanent for the document's life (no tombstones). */
struct leptris_attr_dir_entry {
    struct leptris_element* elem;     /* NULL: empty slot */
    struct leptris_attr_table* tbl;
};

struct leptris_attr_index {
    struct leptris_attr_dir_entry* slots;
    size_t cap;   /* power of two */
    size_t used;
    /* #2255 set-attr: the element whose table the last call served.
     * Registration is permanent per element, so the same element
     * back-to-back — the programmatic-builder shape, and the whole
     * set-attr bench row — skips the directory probe entirely.
     * Single-threaded by the document-ownership contract. */
    struct leptris_element* memo_elem;
    struct leptris_attr_table* memo_tbl;
};

/* Per-document element-name intern table (#2132 phase 2). Struct and
 * logic live in dom/name_intern.h/.c; document_free clears the
 * pointer (pool destroy reclaims the pool-carved storage). */
struct leptris_name_intern;
void leptris_name_intern_doc_release(struct leptris_document* doc);

/* Parse options structure */
typedef struct {
    int strict;                  /* Strict mode (1=enabled, 0=disabled) */
    int preserve_whitespace;     /* Preserve whitespace (1=enabled, 0=disabled) */
    int track_positions;         /* Track positions (1=enabled, 0=disabled) */
    int max_depth;               /* Maximum element nesting depth (0 = default 256) */
} leptris_parse_options;

/* Internal parse function - implemented in parse_simple.c or parser_new.c */
extern struct leptris_document* leptris_parse(const char* xml, size_t len);

/* TODO 139 Phase D: trigger lazy promote if the doc has a parsed
 * FlatDoc that hasn't been built into the compact-pointer tree yet.
 * Safe to call multiple times. Internal helper. */
extern void leptris_document_ensure_promoted(struct leptris_document* doc);

/* Get current strict parsing mode */
extern LEPTRIS_API int leptris_get_strict_mode(void);

/* Thread-local parse defaults, defined in core.c: the strict-mode
 * default read at document creation and the custom element-depth
 * gate read by the parser. */
extern LEPTRIS_THREAD_LOCAL int g_leptris_strict_mode;
extern LEPTRIS_THREAD_LOCAL int g_leptris_max_depth;
/* #2386: per-call entity-expansion budget (LeptrisParseOptions.
 * max_entity_expansion), scoped by leptris_parse_string_ex. 0 =
 * engine default. */
extern LEPTRIS_THREAD_LOCAL size_t g_leptris_max_entity_expansion;

/* Quasi-internal document constructor used by the HTML tree
 * builder (content-derived arena span sizing, #1218). */
struct leptris_document* leptris_document_create_with_arena_size(
    size_t arena_size);

/* Declaration metadata ownership (#2459). A parsed declaration carves
 * encoding / xml_version from the document's pool; the setters and the
 * encoding wrappers install heap copies. Every release of either field
 * goes through these two — a plain LEPTRIS_FREE would free pool storage.
 * Defined in core.c. */
void leptris_doc_release_encoding(struct leptris_document* doc);
void leptris_doc_release_version(struct leptris_document* doc);

/* Construction zeroing (#2459): everything except the mutation-tail
 * cache (lazy — leptris_doc_mut_tail_init) and the error buffer's
 * body ([0]-only contract). Defined in core.c; every document
 * constructor goes through it. */
void leptris_doc_storage_zero(struct leptris_document* doc);
/* Zero the mutation-tail cache on a document's first mutation use.
 * Defined in dom/element.c. */
void leptris_doc_mut_tail_init(struct leptris_document* doc);

/* Namespace structure - Matches ext/leptris/leptris.h _namespace */
struct leptris_namespace {
    char* prefix;                /* Namespace prefix (NULL = default namespace) */
    char* uri;                   /* Namespace URI (required) */
    struct leptris_namespace* next; /* Linked list for multiple declarations */
};

/* Document-order rank cache teardown (issue #485). Defined in
 * xpath/evaluator_path.c. */
void leptris_doc_order_index_free(void* table);

/* Copy the thread-local error message into the document's snapshot
 * slot. error.c; called by the public parse entry points on
 * failure (TODO.concurrency/01). */
void leptris_doc_snapshot_error(struct leptris_document* doc);

/* Thread-local position of the most recent parse error (issue #510).
 * Set by the parse fail path next to leptris_set_error. */
void leptris_set_error_position(int line, int column);

/* TODO.concurrency/08: per-thread cache drains, called by the public
 * leptris_thread_cleanup from each worker thread before it exits. */
void leptris_xpath_drain_thread_caches(void);
void leptris_root_doc_drain_thread_caches(void);
/* #2604: release the XPath expression-cache TLS memo's entry pin. */
void xpath_ast_cache_tls_drain(void);

/* ============================================================================
 * XPath Node Type System
 * ============================================================================ */

/* #2486: LeptrisAttributeNode.borrow_flags bits — the string points
 * into the source document (parse-built views are NUL-terminated,
 * document-lifetime; inline values live in the attr's own slot) rather
 * than a private heap copy. Borrowed strings are READ-ONLY and must
 * NOT outlive the document: synth_node_destroy skips freeing them, and
 * xpath_result_publish materializes owned copies before a result
 * leaves the engine. Zero = every string is heap-owned — the original
 * behavior, and what every clone/deep-copy site (memset-zeroed) gets. */
#define LEPTRIS_ATTR_STR_BORROWED_NAME  0x01u
#define LEPTRIS_ATTR_STR_BORROWED_VALUE 0x02u
#define LEPTRIS_ATTR_STR_BORROWED_NS    0x04u

/* Attribute node structure - dedicated type for attribute nodes in XPath */
typedef struct leptris_attribute_node {
    uint8_t node_type;    /* Always LEPTRIS_NODE_ATTRIBUTE */
    uint8_t borrow_flags; /* #2486: document-borrowed string bits */
    char* name;                  /* Attribute name */
    char* value;                 /* Attribute value */
    char* namespace_uri;         /* Namespace URI (can be NULL) */
    struct leptris_element* owner;           /* Owner element */
} LeptrisAttributeNode;

/* Namespace node structure - dedicated type for namespace nodes in XPath */
typedef struct leptris_namespace_node {
    uint8_t node_type;      /* Always LEPTRIS_NODE_NAMESPACE */
    char* prefix;                  /* Namespace prefix (NULL = default) */
    char* uri;                     /* Namespace URI (required) */
    struct leptris_element* owner;           /* Owner element */
} LeptrisNamespaceNode;

/* Text node structure - for XPath text() function results (virtual text nodes) */
typedef struct xpath_text_node {
    uint8_t node_type;      /* Always LEPTRIS_NODE_TEXT */
    /* #2460: share count for xpath_synth_text nodes. A refcounted
     * member can be handed to another nodeset (xpath_nodeset_deep_copy
     * shares it instead of cloning) and only parks when the last
     * holder disposes it. 0 = unshared legacy node (dispose parks as
     * before) — every creator that does not set it keeps the old
     * behaviour, so the refcount is purely additive. Sits in the
     * padding after node_type: struct size stays 24 bytes. */
    uint32_t refs;
    char* content;                 /* Text content */
    struct leptris_element* owner;           /* Parent element */
} XPathTextNode;

/* Disposed-synthetic parking (hardening C1, nightly 44085294402): the
 * XPath-side heap nodes (LeptrisAttributeNode / LeptrisNamespaceNode
 * / XPathTextNode) are SHARED by value across nodesets, sequences and
 * variable bindings — no single set owns them exclusively, so a
 * dispose by one holder must not free the struct (or its payload)
 * out from under the others. xpath_nodeset_dispose_node therefore
 * PARKS: the type byte moves to the sentinel below and the struct
 * joins a thread-local graveyard (drained by
 * leptris_xpath_drain_thread_caches at thread exit). Late readers see
 * a defined dead node and defined-dead content instead of freed
 * memory — the same contract as the XPATH_RESULT_CACHED result
 * parking. */
#define LEPTRIS_NODE_XPATH_PARKED ((LeptrisNodeType)127)

/* XPath node union - type-safe wrapper for all XPath node types */
typedef union xpath_node {
    LeptrisNodeType type;           /* First field for type checking */
    struct {
        LeptrisNodeType node_type;
        struct leptris_element* element;
    } as_element;
    LeptrisAttributeNode* as_attribute;
} XPathNode;

/* Type checking macros */
#define XPATH_NODE_TYPE(node) (*(uint8_t*)(node))
#define IS_ELEMENT_NODE(node) ((node) && XPATH_NODE_TYPE(node) == LEPTRIS_NODE_ELEMENT)
#define IS_ATTRIBUTE_NODE(node) ((node) && XPATH_NODE_TYPE(node) == LEPTRIS_NODE_ATTRIBUTE)
#define IS_TEXT_NODE(node) ((node) && XPATH_NODE_TYPE(node) == LEPTRIS_NODE_TEXT)

/* ============================================================================
 * XPath Internal Structures
 * ============================================================================ */

/* XPath token - Matches ext/leptris/xpath.h Token */
typedef struct xpath_token {
    int type;                    /* XPathTokenType */
    const char* value;           /* Token value (points into input, not owned) */
    size_t value_len;
    int line;
    int column;
} XPathToken;

/* XPath lexer - Matches ext/leptris/xpath.h Lexer */
typedef struct xpath_lexer {
    const char* input;           /* Input string (not owned) */
    const char* pos;             /* Current position */
    const char* end;             /* End of input */
    int line;
    int column;
    XPathToken current;
    char error_msg[256];
} XPathLexer;

/* XPath AST node types - From ext/leptris/xpath.h */
typedef enum {
    XPATH_AST_PATH_EXPR,
    XPATH_AST_ABSOLUTE_PATH,
    XPATH_AST_RELATIVE_PATH,
    XPATH_AST_STEP,
    XPATH_AST_AXIS_SPECIFIER,
    XPATH_AST_NODE_TEST,
    XPATH_AST_PREDICATE,
    XPATH_AST_FUNCTION_CALL,
    XPATH_AST_ARGUMENT,
    XPATH_AST_NUMBER,
    XPATH_AST_STRING,
    XPATH_AST_VARIABLE_REFERENCE,
    XPATH_AST_OPERATOR,
    XPATH_AST_NODE_TEST_NAME,
    XPATH_AST_NODE_TEST_TYPE,
    XPATH_AST_NODE_TEST_PI,
    XPATH_AST_NODE_TEST_ALL,
    XPATH_AST_NODE_TEST_ALL_IN_NS
} XPathASTType;

/* XPath axis types (forward decl of the canonical enum — full
 * definition lives below; here so XPathASTNode can reference it
 * for the axis_id perf optimization in TODO 113 Phase 1). */
typedef enum {
    XPATH_AXIS_ANCESTOR,
    XPATH_AXIS_ANCESTOR_OR_SELF,
    XPATH_AXIS_ATTRIBUTE,
    XPATH_AXIS_CHILD,
    XPATH_AXIS_DESCENDANT,
    XPATH_AXIS_DESCENDANT_OR_SELF,
    XPATH_AXIS_FOLLOWING,
    XPATH_AXIS_FOLLOWING_SIBLING,
    XPATH_AXIS_NAMESPACE,
    XPATH_AXIS_PARENT,
    XPATH_AXIS_PRECEDING,
    XPATH_AXIS_PRECEDING_SIBLING,
    XPATH_AXIS_SELF,
    /* XPath 4.0 axes (the four *-or-self axes). */
    XPATH_AXIS_PRECEDING_OR_SELF,
    XPATH_AXIS_PRECEDING_SIBLING_OR_SELF,
    XPATH_AXIS_FOLLOWING_OR_SELF,
    XPATH_AXIS_FOLLOWING_SIBLING_OR_SELF
} XPathAxisType;

/* XPath AST node - Matches ext/leptris/xpath.h _xpath_ast_node */
typedef struct xpath_ast_node {
    XPathASTType type;
    char* value;                 /* String value (owned by node) */
    double number_value;         /* Number value */
    struct xpath_ast_node** children;
    size_t child_count;
    size_t child_capacity;

    /* Namespace support for node tests (v0.8.0) */
    char* prefix;                /* Namespace prefix (NULL if no prefix) */
    char* local_name;            /* Local name part (NULL if not applicable) */

    /* Exact lexical of an xs:decimal number literal (XPath 4.0
     * transitivity: decimal literals compare exactly against
     * double/float operands). NULL for other literals. */
    char* number_lex;

    /* Axis enum (TODO 113 Phase 1): populated on XPATH_AST_STEP nodes
     * to skip the strcmp dispatch chain in apply_axis. Defaults to
     * XPATH_AXIS_CHILD (the default axis per XPath spec). */
    XPathAxisType axis_id;

    /* #1842 Track C: lazily cached 16-bit FNV-1a of local_name
     * (leptris_name_hash_compute) — matches_node_test pre-filters
     * candidates on elem->name_hash before the strcmp. local_hash_set
     * guards the lazy init (0 until first use). */
    uint16_t local_hash;
    uint8_t local_hash_set;

    /* hardening C1 finding 6: OWNED by the FN-carrier adoption registry
     * (xpath_ast_cache_adopt) — a closure body whose carrier can
     * outlive the enclosing compiled expression. ast_node_free
     * returns immediately on adopted subtrees; the registry holds
     * them for the process lifetime (bounded by the distinct closure
     * bodies the process synthesizes). */
    uint8_t adopted;
} XPathASTNode;

/* XPath parser - Matches ext/leptris/xpath.h _xpath_parser */
typedef struct xpath_parser {
    XPathLexer* lexer;
    XPathToken* tokens;          /* Token array for lookahead */
    size_t token_count;
    size_t token_pos;
    char error_msg[256];
    int depth;                   /* Expression nesting fence — the
                                  * parse_* chain recurses per '(' '['
                                  * '!' and dies on the C stack past
                                  * the fence (hardening C1, nightly
                                  * 44278536885 family). */
} XPathParser;

/* XPath nodeset - Holds typed node pointers (elements or attributes).
 *
 * TODO 113 Phase 2 perf: small-buffer optimization. The first 16
 * entries live inline in the struct so the common case (small query
 * result) avoids the second heap allocation entirely. Larger
 * nodesets spill to a separately-allocated array. */
#define XPATH_NODESET_INLINE_CAPACITY 16

/* #2475: refcounted item-array block for copy-on-write nodesets.
 *
 * A sequence binding is immutable in the XSLT 3.0 model, so a copy
 * (xpath_nodeset_deep_copy, the variable lookup, the scratch-varset
 * publish) SHARES the source's heap item array instead of copying it
 * — O(1) instead of O(count) per copy. The block carries the refcount
 * and owns the array; each owning set also keeps its count/capacity
 * fields (readers never touch the block). The first mutating
 * xpath_nodeset_add (or in-place filter/sort) calls
 * xpath_nodeset_unshare: with other holders alive it copies the array
 * into a private one (and adds one ownership reference per owned
 * synthetic-text member), else it just drops the block wrapper.
 *
 * Tail claim (`used`): an append-only sequence (an xsl:iterate's
 * carried param) concatenates its next item onto a shared block
 * WITHOUT copying the prefix. `used` is the highest index ever
 * written; a holder whose count == used may write slot `used` (and
 * advance `used`) while every other holder keeps its smaller count
 * and never observes the slot — so `($labels, $label)` appends in
 * place, and a capacity doubling copies the prefix once per doubling
 * (amortized O(1) per append). A conflicting append (count != used)
 * falls back to unshare.
 *
 * Ownership invariant: a shared block is ONE holder of the owned
 * synthetic-text members in slots [0, used) — refs counts the sets,
 * and member refs are NOT bumped per sharing set. The last block
 * holder disposes [0, used). A set that leaves the block (unshare)
 * bumps each owned synthetic member in its own [0, count) because it
 * becomes an independent holder; a block grow bumps the prefix for
 * the new block. Sets that own attributes or namespaces are never
 * array-shared (those kinds are cloned by deep_copy — they have no
 * member refcount). All holders of a block carry the block's
 * owns_synthetic_text flag (flag mutations detach first). */
typedef struct xpath_nodeset_share {
    uint32_t refs;               /* owning XPathNodeSets sharing items */
    uint32_t used;               /* highest valid index + 1 */
    size_t capacity;             /* allocated slots in items[] */
    int owns_synthetic_text;     /* block-level ownership kind */
    void** items;                /* the shared heap array */
} XPathNodeSetShare;

typedef struct xpath_nodeset {
    void** nodes;                /* Typed node pointers; points to
                                  * inline_data for small nodesets,
                                  * otherwise heap-allocated. */
    size_t count;
    size_t capacity;
    int owns_attributes;         /* If true, free attribute nodes on nodeset_free */
    int owns_namespaces;         /* If true, free namespace nodes on nodeset_free */
    int owns_synthetic_text;     /* If true, free synthetic XPathTextNode
                                  * entries on nodeset_free (EXSLT
                                  * str:tokenize/split results) */
    /* XSLT 3.0 item sequence (for/range/sequence results): members are
     * one-item synthetic text nodes, and string-value consumers join
     * them with spaces instead of taking the first member. */
    int is_sequence;
    /* #2475: non-NULL when `nodes` is a refcounted shared array (the
     * block points back at it). NULL for a set-owned array (inline or
     * heap). See XPathNodeSetShare above. */
    XPathNodeSetShare* share;
    void* inline_data[XPATH_NODESET_INLINE_CAPACITY];
} XPathNodeSet;

/* XPath result types - MUST match public enum in ext/leptris/xpath.h!
 * Order matters: NODESET=0, BOOLEAN=1, NUMBER=2, STRING=3 */
typedef enum {
    XPATH_RESULT_NODESET,
    XPATH_RESULT_BOOLEAN,
    XPATH_RESULT_NUMBER,
    XPATH_RESULT_STRING,
    /* Internal-only sentinel: a result parked on the thread-local
     * free-list. The public enum never uses this value. Guards the
     * free-list against a double xpath_result_free — a cached entry
     * previously looked like a live NODESET (type 0), and freeing
     * it again would have treated the free-list next-pointer as a
     * nodeset and corrupted the list. */
    XPATH_RESULT_CACHED = 127
} XPathResultType;

/* XPath result value union */
typedef union {
    int boolean_value;
    double number_value;
    char* string_value;          /* Owned by result */
    XPathNodeSet* nodeset_value; /* Owned by result */
} XPathResultValue;

/* XPath result - Matches ext/leptris/xpath.h _xpath_result */
struct leptris_xpath_result {
    XPathResultType type;
    XPathResultValue value;
    /* xs:integer fidelity: a NUMBER that came from an int64
     * lexical form keeps the exact value here so stringification
     * prints decimal, not double scientific. result_new MUST
     * clear it — results recycle through a thread-local
     * free-list. */
    int is_int;
    long long int_value;
    /* Typed-atom tag (QT3 slice): interned type name ("xs:date",
     * "xs:float", ...) when the atom came from a typed constructor,
     * NULL for the untyped/string class. NOT owned — static
     * literals only. Cleared in result_new (free-list recycle). */
    const char* atomic_type;
    /* XQuery number spelling: set on NUMBER results that escape an
     * XQuery evaluation, so result_string renders the shortest
     * round-trip E form instead of the libxml2-parity XPath
     * spelling. Cleared in result_new (free-list recycle). */
    int xq_spelling;
    /* Canonical comparison lexical: set by the xs:decimal ctor — the
     * double carrier cannot hold 30 significant digits, so
     * eq-based functions (distinct-values, index-of, deep-equal)
     * key on the canonical form instead (decimal-lex slice) — and by
     * the xs:QName / resolve-QName constructors, which store the
     * resolved "{uri}local" expanded name here while string_value
     * keeps the lexical QName (the F&O string value). OWNED — freed
     * in result_free, cleared in result_new (recycle). */
    char* decimal_lex;
    /* The synthetic members a result handed to a caller frees —
     * set by xpath_result_publish when the nodeset also carries
     * document nodes. The nodeset's per-kind flags locate owned
     * members by reading each member's type byte, which is a
     * use-after-free once the document died under the result
     * (leptris-ruby#702). NULL for internal results and for results
     * made only of synthetic nodes: those keep the flags and never
     * read a document node. Cleared in result_new (recycle). */
    void** owned_nodes;
    size_t owned_count;
};

/* Thread-local XPath free-list block (evaluator.c). All per-thread
 * caches live in ONE object so a cached pointer (XPathContext.tls)
 * reaches every field with a plain load — no tlv_get_addr thunk per
 * alloc/free call (#2486: the thunks were 14% of the predicate
 * scorecard row). */
typedef struct xpath_tls_block {
    XPathNodeSet* nodeset_head;
    size_t nodeset_count;
    struct leptris_xpath_result* result_head;
    size_t result_count;
    void* park_ring;             /* ParkedSynth[cap] ring, lazy */
    size_t park_head;
    size_t park_count;
} XPathTlsBlock;

/* This thread's XPath TLS block (evaluator.c). Resolve once per
 * context / cold entry; hot loops thread the pointer through. */
XPathTlsBlock* xpath_tls_block(void);

/* Namespace mapping for XPath context (v0.8.0) */
typedef struct xpath_namespace_mapping {
    char* prefix;                /* Namespace prefix (NULL = default namespace) */
    char* uri;                   /* Namespace URI (required) */
} XPathNamespaceMapping;

/* #181: one materialized ctor doc per (AST occurrence, content). */
typedef struct xpath_ctor_cache_entry {
    void* ast;                   /* ELEMENT_CTOR AST occurrence */
    char* key;                   /* strdup of the serialized ctor form */
    struct leptris_document* doc; /* borrowed — owned_docs owns it */
    void* root;                  /* materialized root node */
} XPathCtorCacheEntry;

/* XPath context - Matches ext/leptris/xpath.h _xpath_context */
typedef struct xpath_context {
    struct leptris_document* document;
    struct leptris_element* context_node;
    size_t context_position;     /* 1-based position in context nodeset */
    size_t context_size;         /* Total size of context nodeset */
    void* function_registry;     /* Opaque function registry */
    char error_msg[256];

    /* Current node in predicate evaluation (can be attribute or element) */
    void* current_predicate_node;  /* The actual node being filtered (for name() in predicates) */

    /* Namespace support (v0.8.0)
     *
     * Lazy init (TODO 125): namespaces are NOT collected at context
     * creation. Collection runs on the first call to
     * xpath_context_resolve_prefix, gated by namespaces_collected.
     * Most XPath expressions never touch a namespace prefix, so
     * skipping the document walk saves 4-8 µs per eval on
     * medium and large docs. */
    XPathNamespaceMapping* namespace_mappings;
    size_t namespace_count;
    size_t namespace_capacity;
    int namespaces_collected;

    /* Variable support (v1.0.1) */
    void* variable_set;          /* LeptrisXPathVariableSet - for $var references */

    /* External namespace bindings (v1.2.0): expression prefix -> URI,
     * overriding literal prefix comparison in name tests when the
     * test prefix is bound here (XPointer xmlns() is the driver). */
    struct leptris_xpath_ns_map* ns_set;

    /* Error context support (v1.0.0) */
    const char* input;           /* Original XPath expression for error context */
    size_t input_len;            /* Length of input expression */

    /* Optimization flags */
    int to_boolean;              /* Only checking existence */
    int max_results;             /* Stop after N results (0 = unlimited) */
    int enable_early_exit;       /* Master switch for early termination */

    /* #2486: this thread's free-list block, resolved once at context
     * init — hot alloc/free paths read through this pointer instead
     * of a tlv_get_addr thunk per access. A context lives on the
     * thread that initialized it (the engine's threading contract);
     * a context carried across threads must be re-initialized. */
    XPathTlsBlock* tls;

    /* TODO 148 Phase 5: per-call user_data for custom XPath fns.
     * Set by the dispatch (evaluate_function_call_impl) before
     * invoking the handler; restored after so recursion works.
     * Standard handlers ignore the slot. */
    void* current_fn_user_data;

    /* Dynamic error code (XQuery try/catch, TODO 12): the last
     * error's QName local part (e.g. "FODC0002"); empty when the
     * failing path had no code. Named catches match it. */
    char error_code[32];

    /* The registry came from the document's cached_fn_registry —
     * context cleanup must NOT free it (the document owns it). */
    int registry_borrowed;

    /* Documents loaded by fn:doc() during this evaluation —
     * context-lifetime anchors (TODO.xslt-full/11): the returned
     * nodeset borrows the root element, so the owning document must
     * outlive the result. Cleanup frees them. */
    struct leptris_document** owned_docs;
    size_t n_owned_docs;
    size_t cap_owned_docs;
    /* #181 memo: ONE materialized ctor document per (AST
     * occurrence, serialized content). Re-references of one
     * binding (arg re-evaluation re-runs the ctor with identical
     * content) reuse the cached node — allocation stays bounded by
     * distinct occurrences, never by reference count (the 200GB
     * recursion bomb). Loop-dependent ctors (`for $v in ... return
     * <n>{$v}</n>`) serialize differently per iteration and stay
     * distinct nodes. Docs stay owned by owned_docs; the cache
     * only maps (ast, content) -> root. */
    struct xpath_ctor_cache_entry* ctor_cache;
    size_t n_ctor_cache, cap_ctor_cache;

    /* XQuery `declare default element namespace` — unprefixed name
     * tests match elements in THIS namespace, and unprefixed
     * constructed elements carry it. Borrowed (query-owned). */
    const char* xquery_default_ns;

    /* Atomic results render with the XQuery number spelling
     * (Saxon/QT3: integral plain to 1e18, fractions plain to
     * 1e-18, INF/-INF) instead of the libxml2-parity XPath 1.0
     * printer. Set by the XQuery eval entry. */
    int xquery_spelling;

    /* XPath/XQuery 4.0 evaluation mode (LEPTRIS_XQUERY_XPATH40):
     * value comparisons are transitive — a double/float operand is
     * converted to a decimal without loss of precision (§3.4,
     * §4.11.1), so 3.1 = 3.1e0 is false. Off by default: the 3.1
     * promotion rules stay for the XQuery 3.1 / QT3 lanes. */
    int xpath40;

    /* F&O 14.5-14.7 stability: current-date/-time/-dateTime return
     * the same instant for the whole evaluation. First caller
     * stamps it; the CURRENT_FN trio reads the cache (K2-Codepoint
     * Equal-1 compares two current-time() renders in one query —
     * a clock re-read straddling a second boundary flaked CI). */
    int now_cached;
    long now_sec;   /* time_t as long (keeps the header self-contained) */

    /* Injected evaluation clock (leptris_xpath_eval_with_options):
     * when clock_injected is set the current-* functions and
     * fn:implicit-timezone read these instead of the system clock. */
    int clock_injected;
    long long clock_sec;   /* Unix seconds UTC */
    int clock_tz_min;      /* tz offset from UTC in minutes */
    int clock_has_tz;      /* 1 = clock_tz_min applies */

    /* XSD 1.1 §3.13.4.1/§3.16.4 assertion data model (#2154):
     * comments and processing instructions are NOT part of the tree
     * assertions see — matches_node_test drops them for the whole
     * evaluation (assert023: empty(.//comment()) over commented
     * content is true). Set by the XSD assert/assertion evaluator. */
    int assert_data_model;

    /* Schema-aware XSLT (#2685): per-transform pointer → assessed XSD
     * type name map (xslt/xslt_types.c), resolved from the document's
     * active transform state by xpath_context_init. NULL outside a
     * schema-aware transform — every hook is gated on it, so
     * untyped/host parses see zero change. */
    const void* doc_types;

    /* XQuery `declare decimal-format` definitions (#2612): the
     * resolved format list (LeptrisXpDecimalFormat*) owned by the
     * XQuery evaluation; NULL when the query declares none. Borrowed
     * by fn:format-number. */
    const void* xquery_decimal_formats;

    /* XQuery `declare base-uri` — the query's static base URI
     * (#2183): fn:doc resolves a relative URI against it (the XSD
     * assertion lane anchors the schema document's directory).
     * Borrowed (query-owned). */
    const char* xquery_base_uri;

    /* XQuery `declare default collation` — the query's default
     * collation URI (XPath 4.0 §2.1 / F&O 4.0, #2612): the F&O 4.0
     * collation-aware functions use it when no explicit collation
     * argument is given. Borrowed (query-owned). */
    const char* xquery_default_collation;

    /* XSD 1.1 §3.13.4.1 cl. 1.3 subtree scoping (#2183): when set,
     * the eval runs in the assert lane — the data model contains
     * only this element and its subtree, so '/' and '//' select
     * NOTHING. Borrowed; set only by the ROOTED eval flag. */
    LeptrisElement xquery_assert_root;

    /* XSD 1.1 §3.12.4 CTA {test} data model (#2277): the context
     * element IS the root node of the data model ("the root node of
     * the instance is necessarily constructed from E"; its [parent]
     * has no value), so fn:root answers the context element, not the
     * document node of the scratch document carrying the copy. Set
     * only by the CONTEXT_IS_ROOT eval flag. */
    int xquery_context_is_root;

    /* XPath 4.0 context value (PR #368): a sequence-capable context
     * value set by the pipeline operator `->` and focus functions
     * `fn { … }`. Borrowed XPathNodeSet*; NULL in the classic
     * single-item model (then ctx->context_node is the context item).
     * When set, `.` (and a relative path's starting step) reads its
     * members instead of ctx->context_node. */
    void* context_value;

    /* Declared-function call depth: the closure thunk increments it
     * around the body evaluation; past the implementation limit the
     * call fails with XPDY0130 instead of overflowing the C stack
     * (runaway recursion). Zeroed by xpath_context_init. */
    int xquery_fn_depth;
} XPathContext;

/* XPath operator types - From ext/leptris/xpath.h */
typedef enum {
    XPATH_OP_OR,
    XPATH_OP_AND,
    XPATH_OP_EQUAL,
    XPATH_OP_NOT_EQUAL,
    XPATH_OP_LESS,
    XPATH_OP_LESS_EQUAL,
    XPATH_OP_GREATER,
    XPATH_OP_GREATER_EQUAL,
    XPATH_OP_PLUS,
    XPATH_OP_MINUS,
    XPATH_OP_MULTIPLY,
    XPATH_OP_DIV,
    XPATH_OP_MOD,
    XPATH_OP_IDIV,   /* XPath 2.0 integer division, truncating */
    XPATH_OP_UNION,
    XPATH_OP_NEGATION,
    /* XSLT 3.0 expression extensions (XPath 2.0+ forms), carried on
     * operator nodes: XPATH_OP_IF has 3 children (cond, then,
     * else); XPATH_OP_FOR has 2 children (bindings AST + return
     * expr) with ->value naming the loop variables in order;
     * XPATH_OP_RANGE has 2 children (from, to). */
    XPATH_OP_IF,
    XPATH_OP_FOR,
    XPATH_OP_RANGE,
    /* XPath 3.1 `let $x := E1, $y := E2 ... return B`: children
     * [0..n-1] are the binding value exprs, [n] is the body;
     * ->value carries the variable names space-joined, in order.
     * Each binding sees the earlier ones; inner lets shadow. */
    XPATH_OP_LET,
    /* XPath 3.0 `L ! R` (simple map): R evaluates once per item of
     * L with the context item/position/size set to that item's
     * slot; results concatenate in order. Arrow `=>` reuses the
     * function-call node (left side prepended as the first
     * argument). */
    XPATH_OP_MAP,
    /* XPath 3.0 `A || B`: string() both sides, concatenate. */
    XPATH_OP_CONCAT,
    /* XPath 3.1 `switch (E) { case T1 return R1 ... default return
     * RD }`: children = [operand, test1, res1, test2, res2, ...,
     * default]; the first eq-match wins (empty default = no
     * children pair). */
    XPATH_OP_SWITCH,
    /* Parenthesized item sequence `('a','b',expr)`: N children, one
     * per member — evaluates to the sequence (synthetic-text
     * nodeset). */
    XPATH_OP_SEQUENCE,
    /* 2.0 type operators (TODO.xslt-full/06): one child + the
     * SequenceType carried as node->value ("xs:integer", "node()+").
     * TREAT passes the operand through (value-level v1). */
    XPATH_OP_INSTANCE_OF,
    XPATH_OP_CASTABLE,
    XPATH_OP_CAST,
    XPATH_OP_TREAT,
    /* 3.1 map constructor `map { k: v, ... }`: children alternate
     * key/value; the value is a synthetic encoded map node. */
    XPATH_OP_MAP_CONSTRUCTOR,
    /* 3.1 square array constructor `[ a, b, ... ]`: one child per
     * member; the value rides the map representation with
     * positional keys "1".."n". */
    XPATH_OP_ARRAY_CONSTRUCTOR,
    /* 3.1 postfix lookup `V?k` / `V?2`: child[0] + the key in
     * node->value (array indices ARE the positional keys). */
    XPATH_OP_LOOKUP,
    /* 3.0 function items (07). INLINE_FN: value = params joined by
     * ' ', children[0] = body; the value is a closure node. FN_REF:
     * value = "name#arity". DYN_CALL: children[0] = callee,
     * children[1..] = args. */
    XPATH_OP_INLINE_FN,
    XPATH_OP_FN_REF,
    /* XPath 4.0 QName literal `#QName` (value = the lexical QName:
     * `local`, `prefix:local` or `Q{uri}local`); zero children. */
    XPATH_OP_QNAME_LITERAL,
    XPATH_OP_DYN_CALL,
    /* XQuery 1.0 constructors (TODO.xslt-full/11; value-level —
     * the result is the serialized XML string). ELEMENT_CTOR:
     * value = element name, children = ATTRIBUTE_CTOR nodes first,
     * then content expressions. ATTRIBUTE_CTOR: value = attr name,
     * children[0] = value expression. TEXT_CTOR: children[0] =
     * content expression (content escaping applies). */
    XPATH_OP_ELEMENT_CTOR,
    XPATH_OP_ATTRIBUTE_CTOR,
    XPATH_OP_TEXT_CTOR,
    /* document { content } — serializes its content with no
     * wrapper (Saxon). XPATH_OP_TRY: value = catch name-tests
     * joined by '\x01' ("*" catches all), children[0] = try body,
     * children[1..] = catch bodies in order. */
    XPATH_OP_DOCUMENT_CTOR,
    /* processing-instruction NAME { content } and
     * comment { content } — the string-level ctor model serializes
     * to the XML markup form (QT3 cbcl-deep-equal-002..004). */
    XPATH_OP_PI_CTOR,
    XPATH_OP_COMMENT_CTOR,
    XPATH_OP_TRY,
    /* XQuery 3.0 typeswitch: value = case SequenceTypes joined
     * by '\x01' (a trailing empty entry = the default arm),
     * children = [operand, ret1, ret2, ..., defaultRet]. */
    XPATH_OP_TYPESWITCH,
    /* XPath 2.0 node comparisons (#684 ledger): operands evaluate
     * to nodesets; the comparison applies to the FIRST node of
     * each — an empty operand makes the result false. IS is
     * identity; NODE_BEFORE/AFTER are document order. */
    XPATH_OP_IS,
    XPATH_OP_NODE_BEFORE,
    XPATH_OP_NODE_AFTER,
    /* XPath 2.0 set operations (#684): identity-based nodeset
     * algebra, result in document order. */
    XPATH_OP_INTERSECT,
    XPATH_OP_EXCEPT,
    /* XPath 2.0 quantified expressions (#684): children = binding
     * nodes then the test. Each binding is an XPATH_OP_BINDING
     * operator (value = variable name, children[0] = domain);
     * SOME is true when any tuple satisfies, EVERY when all do
     * (vacuously true on an empty domain). */
    XPATH_OP_SOME,
    XPATH_OP_EVERY,
    XPATH_OP_BINDING,
    /* XQuery 3.0 computed array constructor `array { E }` (#692):
     * members are the ITEMS of E (the [..] square form's members
     * are its comma-separated expressions). */
    XPATH_OP_ARRAY_OF,
    /* ---- XPath 4.0 (QT4CG drafts) ---- */
    /* `A otherwise B`: the value of A unless it is the empty
     * sequence, in which case the value of B. Short-circuit: B is
     * not evaluated when A is non-empty. Precedence: tighter than
     * every comparison, looser than `||`. */
    XPATH_OP_OTHERWISE,
    /* XPath 4.0 `A but with B` (record put, §4.15.4): A must be a
     * record (fn:dateTime-record); B a map whose keys are declared
     * fields. The result is a new record with B's coerced entries
     * replacing A's. Precedence: tighter than `otherwise`/`=>`,
     * looser than `treat as`/`instance of`. */
    XPATH_OP_BUT_WITH,
    /* String template `lit {expr} lit`: children are the fixed-part
     * literal nodes (XPATH_AST_STRING, already unescaped) and the
     * variable-part expression nodes. A variable part expands as
     * its atomized items cast to string and joined with single
     * spaces; an empty sequence expands to the zero-length string. */
    XPATH_OP_STRING_TEMPLATE,
    /* 4.0 GNode comparisons: `is-not` (identity negation) and the
     * union forms `precedes-or-is` / `follows-or-is`. The keyword
     * synonyms `precedes` / `follows` of `<<` / `>>` reuse
     * XPATH_OP_NODE_BEFORE / XPATH_OP_NODE_AFTER. All 4.0 GNode
     * comparisons return the empty sequence when either operand is
     * the empty sequence. */
    XPATH_OP_IS_NOT,
    XPATH_OP_PRECEDES_OR_IS,
    XPATH_OP_FOLLOWS_OR_IS,
    /* 4.0 pipeline operator `E1 -> E2`: E1's result sequence becomes
     * the context value for evaluating E2 in a fixed focus (context
     * position 1, size 1). children[0] = E1, children[1] = E2. */
    XPATH_OP_PIPELINE,
    /* 4.0 method call `E =?> name(args)` (MethodCall): children[0] =
     * receiver expression, children[1..] = arguments; ->value holds
     * the method name (an NCName). Each map item of the receiver is
     * looked up under `name`; the value must be a function item of
     * arity 1+nargs, invoked as f($map, args...). */
    XPATH_OP_METHOD_CALL,
    /* 4.0 ternary conditional `A ?? B !! C` (XPath 4.0 / XQuery 4.0):
     * children[0] = condition (evaluated for its effective boolean
     * value), children[1] = true-branch, children[2] = false-branch.
     * Lazy: only the selected branch is evaluated. */
    XPATH_OP_TERNARY,
    /* XQuery 3.0 `for $v in D group by $k := K, ... return R`
     * (nested/parenthesized FLWOR — the top-level XQuery clause path
     * lives in xquery.c). ->value = loop binding header (FOR encoding)
     * followed by "\x07groupvar" segments; children [0] = domain,
     * [1] = return expr, [2..2+ng-1] = grouping key exprs, and an
     * optional trailing where expr when present. */
    XPATH_OP_GROUP
} XPathOperatorType;

/* XPathAxisType defined above (near XPathASTType) so it's in scope
 * for the XPathASTNode.axis_id field. */

/* ============================================================================
 * Memory Management Macros
 * ============================================================================ */

/* Forward declarations for memory allocation hooks */
void* leptris_alloc_hook(size_t size);
void leptris_free_hook(void* ptr);
int leptris_custom_allocator_active(void);

/* Use standard C memory functions instead of Ruby macros */
#define LEPTRIS_ALLOC(type) \
    ((type*)malloc(sizeof(type)))

#define LEPTRIS_ALLOC_N(type, n) \
    ((type*)malloc(sizeof(type) * (n)))

#define LEPTRIS_REALLOC_N(ptr, type, n) \
    ((type*)realloc((ptr), sizeof(type) * (n)))

#define LEPTRIS_FREE(ptr) \
    do { if (ptr) { free(ptr); ptr = NULL; } } while(0)

/* Array growth helper - double capacity when full */
#define LEPTRIS_GROW_ARRAY(ptr, capacity) \
    do { \
        size_t new_cap = (capacity) == 0 ? 4 : (capacity) * 2; \
        (ptr) = realloc((ptr), new_cap * sizeof(*(ptr))); \
        (capacity) = new_cap; \
    } while(0)

/* ============================================================================
 * Generic Memory Allocation
 * ============================================================================ */

/* Generic malloc wrapper */
static inline void* leptris_malloc(size_t size) {
    return malloc(size);
}

/* Generic realloc wrapper */
static inline void* leptris_realloc(void* ptr, size_t size) {
    return realloc(ptr, size);
}

/* Generic free wrapper */
static inline void leptris_free(void* ptr) {
    free(ptr);
}

/* ============================================================================
 * String Helpers
 * ============================================================================ */

/* NULL-safe string duplication */
static inline char* leptris_strdup(const char* str) {
    if (!str) return NULL;
    size_t len = strlen(str);
    char* dup = (char*)malloc(len + 1);
    if (dup) {
        memcpy(dup, str, len + 1);
    }
    return dup;
}

/* NULL-safe string length */
static inline size_t leptris_strlen(const char* str) {
    return str ? strlen(str) : 0;
}

/* NULL-safe string comparison */
static inline int leptris_strcmp(const char* s1, const char* s2) {
    if (s1 == s2) return 0;
    if (!s1) return -1;
    if (!s2) return 1;
    return strcmp(s1, s2);
}

/* ============================================================================
 * Internal Error Functions (from error.c)
 * ============================================================================ */

/* Set error with basic message */
LEPTRIS_LOCAL void leptris_set_error(leptris_error_code code, const char* message);

/* Set error with line/column position */
void leptris_set_parse_error_position(int line, int column);

/* leptris#2293: set a parse error located by BYTE OFFSET — the
 * fail-label shape for entry lanes with no DParser: "XML parse error
 * at byte N: <reason>" plus the 1-based line/column of that byte.
 * buf may be NULL (the empty input); off is clamped to len for the
 * line/column count. */
void leptris_set_parse_error_at(const char* buf, size_t len, size_t off,
                                const char* reason);

/* leptris#2293: the encoding entries' detect stage — a NUL byte in an
 * 8-bit document (no wide-encoding signature in its first two bytes)
 * is named at its offset; returns 1 with the channel set when found. */
int leptris_set_parse_error_nul(const char* buf, size_t len);

/* leptris#2293: a conversion failure names the encoding it attempted. */
void leptris_set_parse_error_convert(const char* buf, size_t len,
                                     const char* encoding);

/* leptris#2607: strict XML 1.0 well-formedness + Namespaces in XML 1.0
 * pre-validation (LEPTRIS_PARSE_STRICT_WF). utf8_input is 0 when the
 * document declares a non-UTF-8 encoding: the byte-level character and
 * Name checks are relaxed for it while the structural / namespace rules
 * still apply. Returns 1 when the document passes (or the pass defers
 * to the parser for malformed structure), 0 after writing the error
 * channel via leptris_set_parse_error_at. */
int leptris_strict_wf_validate(const char* xml, size_t len, int utf8_input);

/* Set error with full context (message, input, position, snippet) */
void leptris_set_error_with_context(
    leptris_error_code code,
    const char* message,
    const char* input,
    size_t byte_offset,
    int line,
    int column
);

/* Extract context snippet from input around error position */
void leptris_extract_context_snippet(
    const char* input,
    size_t offset,
    int error_line,
    char* out_buffer,
    size_t buffer_size
);

/* ---- xslt/xslt_types.c — schema-aware type annotations (#2685) ---- */

/* The type-annotation map of the transform currently running on `doc`
 * (doc->xslt_state), or NULL when none is active / schema-aware. */
const void* leptris_doc_type_map(struct leptris_document* doc);

/* Assessed XSD type name for a node pointer in a type map, or NULL. */
const char* xslt_type_map_lookup(const void* map, const void* node);

/* #2685 S4: assessed XSD type name for an attribute of `owner` (owner
 * element pointer + attribute local name), or NULL. */
const char* xslt_type_map_lookup_attr(const void* map, const void* owner,
                                      const char* local);

/* #2784: schema-aware typed kind tests element(name, T) /
 * attribute(name, T) — does the assessed type derive from the tested
 * type QName (base_local in base_uri)? */
int xslt_type_map_type_matches(const void* map, const char* assessed,
                               const char* base_local,
                               const char* base_uri);

/* #2685 S5: substitution-group-aware schema-element() support — 1 when
 * (local, uri) is the declaration (decl_local, decl_uri) or one of its
 * substitution-group members in the stylesheet's imported schemas. */
int xslt_schema_element_substitutes(const void* map, const char* local,
                                    const char* uri, const char* decl_local,
                                    const char* decl_uri);

/* xpath/evaluator_operators.c — the \x03 typed-atom mark for a builtin
 * XSD type name ("xs:integer" → 'N', "xs:date" → 'E', …), 0 when the
 * type has no mark (xs:string family). */
char xpath_atomic_mark_for_type(const char* type);

#endif /* LEPTRIS_INTERNAL_H */