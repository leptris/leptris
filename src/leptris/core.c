/* core.c — library entry points: version + memory management.
 *
 * Extracted from leptris.c as phase 2 of the file-split roadmap
 * (TODO 42 phase 2).  These functions have no dependencies on the
 * parser or DOM — they're pure library-level entry points.
 *
 * Phase 1 (encoding/wrapper.c) extracted the encoding-aware parse
 * wrapper.  Phase 3+ will extract document lifecycle, navigation,
 * and finalization into their own files.
 */

#include "../../include/leptris.h"
#include "../leptris_internal.h"
#include "common/port.h"
#include "memory/arena.h"
#include "dom/compact.h"

/* Library version.  Single source of truth; CMakeLists.txt should
 * keep this in sync with project(leptris VERSION ...). */
/* Single source: the CMake project version (leptris_VERSION_*)
 * reaches here via target_compile_definitions in src/CMakeLists.txt.
 * Fallback keeps hand-built compilers honest. */
#ifndef LEPTRIS_VERSION
#define LEPTRIS_VERSION "1.10.42"
#endif
#ifndef LEPTRIS_VERSION_MAJOR
#define LEPTRIS_VERSION_MAJOR 1
#endif
#ifndef LEPTRIS_VERSION_MINOR
#define LEPTRIS_VERSION_MINOR 10
#endif
#ifndef LEPTRIS_VERSION_PATCH
#define LEPTRIS_VERSION_PATCH 42
#endif

/* Thread-local allocator hooks (TODO 27/74).
 *
 * When non-NULL, these override the system malloc/free for all
 * leptris-side allocations.  Per-document overrides live on the
 * LeptrisDocument struct (alloc_hook / dealloc_hook fields). */
LEPTRIS_THREAD_LOCAL leptris_allocation_function  g_leptris_alloc_function   = NULL;
LEPTRIS_THREAD_LOCAL leptris_deallocation_function g_leptris_dealloc_function = NULL;

/* #2604 tiny-doc fixed row: every distinct __thread symbol costs a
 * tlv_get_addr thunk per access on macOS, and the custom-allocator
 * probe is polled on every small-arena take/give and pool destroy.
 * "Some thread ever installed a hook" is a process-wide atomic flag:
 * when it is 0 (every normal process and benchmark) the probe answers
 * from a plain load with no TLS access at all; the hook is installed
 * only by tests and custom-allocator hosts. */
static int g_leptris_allocator_ever_override = 0;
#if defined(_MSC_VER)
#include <intrin.h>
static int alloc_override_ever_load(void) {
    return (int)_InterlockedCompareExchange(
        (volatile long*)&g_leptris_allocator_ever_override, 0, 0);
}
static void alloc_override_ever_store(void) {
    _InterlockedExchange((volatile long*)&g_leptris_allocator_ever_override, 1);
}
#else
static int alloc_override_ever_load(void) {
    return __atomic_load_n(&g_leptris_allocator_ever_override,
                           __ATOMIC_ACQUIRE);
}
static void alloc_override_ever_store(void) {
    __atomic_store_n(&g_leptris_allocator_ever_override, 1, __ATOMIC_RELEASE);
}
#endif

/* The alloc/free hooks that the rest of the library calls.  These
 * are the public face of the thread-local overrides.  Defined here
 * so they have access to the globals. */
void* leptris_alloc_hook(size_t size) {
    return g_leptris_alloc_function ? g_leptris_alloc_function(size) : malloc(size);
}

void leptris_free_hook(void* ptr) {
    if (g_leptris_dealloc_function) g_leptris_dealloc_function(ptr);
    else free(ptr);
}

/* Nonzero when a thread-local allocator override is installed.
 * The pool recycler must stand down so custom-allocator accounting
 * and failure injection keep seeing every malloc/free pair. */
int leptris_custom_allocator_active(void) {
    if (!alloc_override_ever_load()) return 0;
    return (g_leptris_alloc_function || g_leptris_dealloc_function) ? 1 : 0;
}

/* ---- Version API ---- */

LEPTRIS_API const char* leptris_version(void) {
    return LEPTRIS_VERSION;
}

LEPTRIS_API void leptris_version_components(int* major, int* minor, int* patch) {
    if (major) *major = LEPTRIS_VERSION_MAJOR;
    if (minor) *minor = LEPTRIS_VERSION_MINOR;
    if (patch) *patch = LEPTRIS_VERSION_PATCH;
}

/* leptris#1905: the capability descriptor. Unconditional faces are
 * always compiled into this library; the build-conditional bits
 * follow the same macros the build system defines for the sources
 * — the descriptor cannot drift from the binary it ships in. */
LEPTRIS_API LeptrisCapabilities leptris_capabilities(void) {
    LeptrisCapabilities c;
    c.caps = LEPTRIS_CAP_PARSE | LEPTRIS_CAP_DOM | LEPTRIS_CAP_XPATH |
             LEPTRIS_CAP_XQUERY | LEPTRIS_CAP_DTD | LEPTRIS_CAP_SAX |
             LEPTRIS_CAP_HTML | LEPTRIS_CAP_XINCLUDE | LEPTRIS_CAP_DIFF |
             LEPTRIS_CAP_DIGEST | LEPTRIS_CAP_XSD | LEPTRIS_CAP_XSD_SET |
             LEPTRIS_CAP_RELAXNG | LEPTRIS_CAP_SCHEMATRON |
             LEPTRIS_CAP_XSLT | LEPTRIS_CAP_DESCRIPTOR |
             LEPTRIS_CAP_NS_SNAPSHOT_BULK | LEPTRIS_CAP_CHILDREN_BATCH |
             LEPTRIS_CAP_NAME_COMPARE | LEPTRIS_CAP_VERSION |
             LEPTRIS_CAP_ENTITY_REF_NODES | LEPTRIS_CAP_BATCH_BUILD |
             LEPTRIS_CAP_XSLT_STREAMING | LEPTRIS_CAP_XSLT_SCHEMA_AWARE;
#if defined(LEPTRIS_HAS_DUCET)
    c.caps |= LEPTRIS_CAP_COLLATION_DUCET;
#endif
#if defined(LEPTRIS_HAS_UTF8PROC)
    c.caps |= LEPTRIS_CAP_UNICODE_UTF8PROC;
#endif
#if defined(LEPTRIS_HAS_ICONV)
    c.caps |= LEPTRIS_CAP_ENCODING_ICONV;
#endif
#if defined(LEPTRIS_HAS_AVX2_BUILD)
    c.caps |= LEPTRIS_CAP_SIMD_AVX2;
#endif
    c.descriptor_version = LEPTRIS_CAPS_DESCRIPTOR_VERSION;
    return c;
}

LEPTRIS_API void leptris_thread_cleanup(void) {
    leptris_xpath_drain_thread_caches();
    leptris_root_doc_drain_thread_caches();
    leptris_pool_drain_recycler();
    leptris_arena_retain_drain();
}

/* ---- Memory management API ---- */

LEPTRIS_API void leptris_set_memory_management_functions(
    leptris_allocation_function alloc_function,
    leptris_deallocation_function dealloc_function) {
    g_leptris_alloc_function   = alloc_function;
    g_leptris_dealloc_function = dealloc_function;
    if (alloc_function || dealloc_function) alloc_override_ever_store();
}

LEPTRIS_API leptris_allocation_function leptris_get_memory_allocation_function(void) {
    return g_leptris_alloc_function;
}

LEPTRIS_API leptris_deallocation_function leptris_get_memory_deallocation_function(void) {
    return g_leptris_dealloc_function;
}

/* #1219: engine-heap buffer for FFI callers whose buffers the
 * engine later frees (DTD PE loaders). The hook pair keeps the
 * custom-allocator configuration symmetric. */
LEPTRIS_API char* leptris_alloc_buffer(size_t len) {
    if (len == 0) return NULL;
    return (char*)leptris_alloc_hook(len);
}

LEPTRIS_API LeptrisStatus leptris_document_set_allocators(
    LeptrisDocument doc,
    leptris_allocation_function alloc,
    leptris_deallocation_function dealloc) {
    if (!doc) return LEPTRIS_ERROR_NULL_ARG;
    doc->alloc_hook   = alloc;
    doc->dealloc_hook = dealloc;
    return LEPTRIS_OK;
}

/* ---- Parser configuration (TODO 38/62) ---- */

/* Thread-local defaults for strict mode and max depth.
 * Documents inherit these at creation; callers can override per-document. */
LEPTRIS_THREAD_LOCAL int g_leptris_strict_mode = 0;
LEPTRIS_THREAD_LOCAL int g_leptris_max_depth   = 0;
LEPTRIS_THREAD_LOCAL size_t g_leptris_max_entity_expansion = 0;

/* Internal accessor — called from parser_new.c to read the thread-default. */
int leptris_get_max_depth_default(void) {
    return g_leptris_max_depth;
}

LEPTRIS_API void leptris_set_max_depth(int max_depth) {
    g_leptris_max_depth = max_depth;
}

LEPTRIS_API int leptris_get_max_depth(void) {
    return g_leptris_max_depth > 0 ? g_leptris_max_depth : 256;
}

LEPTRIS_API void leptris_set_strict_mode(int strict) {
    g_leptris_strict_mode = (strict != 0);
}

LEPTRIS_API int leptris_get_strict_mode(void) {
    return g_leptris_strict_mode;
}

LEPTRIS_API LeptrisStatus leptris_document_set_strict(LeptrisDocument doc, int strict) {
    if (!doc) return LEPTRIS_ERROR_NULL_ARG;
    doc->strict_mode = (strict != 0);
    return LEPTRIS_OK;
}

LEPTRIS_API int leptris_document_get_strict(LeptrisDocument doc) {
    return doc ? doc->strict_mode : g_leptris_strict_mode;
}

LEPTRIS_API void leptris_explicit_cleanup(void) {
    leptris_compact_cleanup();
}

LEPTRIS_API const char* leptris_document_encoding(struct leptris_document* doc) {
    return doc ? doc->encoding : NULL;
}

/* ---- #1094: XML declaration surface (read + mutate) ----
 * The declaration serializes in document position when present
 * (had_declaration); the setters create that presence. */

LEPTRIS_API const char* leptris_document_version(struct leptris_document* doc) {
    return doc ? doc->xml_version : NULL;
}

LEPTRIS_API int leptris_document_standalone(struct leptris_document* doc) {
    return doc ? doc->standalone : -1;
}

/* #2459: declaration metadata ownership. A parsed declaration's
 * encoding / xml_version are carved from the document's pool (bit 0 =
 * encoding, bit 1 = xml_version in doc->meta_pool_owned); the setters
 * and the encoding wrappers install heap copies. Every release goes
 * through these two — a plain free would free pool storage. */
void leptris_doc_release_encoding(struct leptris_document* doc) {
    if (!doc) return;
    if (doc->encoding) {
        if (!(doc->meta_pool_owned & 1)) leptris_free(doc->encoding);
        doc->encoding = NULL;
    }
    doc->meta_pool_owned &= ~1;
}

void leptris_doc_release_version(struct leptris_document* doc) {
    if (!doc) return;
    if (doc->xml_version) {
        if (!(doc->meta_pool_owned & 2)) leptris_free(doc->xml_version);
        doc->xml_version = NULL;
    }
    doc->meta_pool_owned &= ~2;
}

void leptris_doc_storage_zero(struct leptris_document* doc) {
    /* Lane-18 round 17c: the 256-byte error buffer is the struct's
     * LAST field and is never bulk-zeroed — writers NUL-terminate,
     * the reader gates on [0]; one byte buys back 255. */
    memset(doc, 0, offsetof(struct leptris_document, mut_tail));
    char* after = (char*)doc->mut_tail + sizeof(doc->mut_tail);
    memset(after, 0, (char*)doc->last_error_message - after);
    doc->last_error_message[0] = '\0';
}

LEPTRIS_API LeptrisStatus leptris_document_set_version(
    struct leptris_document* doc, const char* version) {
    if (!doc) return LEPTRIS_ERROR_NULL_ARG;
    if (!version || !*version) return LEPTRIS_ERROR_INVALID_ARG;
    char* copy = leptris_strdup(version);
    if (!copy) return LEPTRIS_ERROR_MEMORY;
    leptris_doc_release_version(doc);
    doc->xml_version = copy;
    doc->had_declaration = 1;
    return LEPTRIS_OK;
}

LEPTRIS_API LeptrisStatus leptris_document_set_encoding(
    struct leptris_document* doc, const char* encoding) {
    if (!doc) return LEPTRIS_ERROR_NULL_ARG;
    if (!encoding || !*encoding) return LEPTRIS_ERROR_INVALID_ARG;
    char* copy = leptris_strdup(encoding);
    if (!copy) return LEPTRIS_ERROR_MEMORY;
    leptris_doc_release_encoding(doc);
    doc->encoding = copy;
    doc->had_declaration = 1;
    doc->decl_encoding_verbatim = 1;
    return LEPTRIS_OK;
}

LEPTRIS_API LeptrisStatus leptris_document_set_standalone(
    struct leptris_document* doc, int standalone) {
    if (!doc) return LEPTRIS_ERROR_NULL_ARG;
    doc->standalone = standalone ? 1 : 0;
    doc->had_declaration = 1;
    return LEPTRIS_OK;
}

/* ---- #2278: the document URI ------------------------------------------
 * leptris_parse_file stamps the resolved path; an in-memory parse
 * carries none until the caller supplies one (the xmlReadMemory url
 * / Nokogiri Document.parse(string, url) shape). The string is the
 * root of every base-uri()/document-uri() answer — see
 * common/uri_base.c and dom/leptris_node_base_uri. */
LEPTRIS_API const char* leptris_document_uri(LeptrisDocument doc) {
    return doc ? doc->doc_uri : NULL;
}

/* document_free releases doc_uri with LEPTRIS_FREE (malloc), so the
 * setter malloc-copies and releases any prior value. NULL or an
 * empty string CLEARS the URI (the document goes back to
 * URI-less, as a string parse starts). */
LEPTRIS_API LeptrisStatus leptris_document_set_uri(
    LeptrisDocument doc, const char* uri) {
    if (!doc) return LEPTRIS_ERROR_NULL_ARG;
    if (!uri || !*uri) {
        if (doc->doc_uri) {
            leptris_free(doc->doc_uri);
            doc->doc_uri = NULL;
        }
        return LEPTRIS_OK;
    }
    char* copy = leptris_strdup(uri);
    if (!copy) return LEPTRIS_ERROR_MEMORY;
    if (doc->doc_uri) leptris_free(doc->doc_uri);
    doc->doc_uri = copy;
    return LEPTRIS_OK;
}

/* #1229: the remove-half — back to as-if-the-input-had-none. The
 * declaration strings are released through the ownership helpers
 * (document_free checks for NULL), and the standalone marker returns
 * to unset. */
LEPTRIS_API LeptrisStatus leptris_document_clear_declaration(
    struct leptris_document* doc) {
    if (!doc) return LEPTRIS_ERROR_NULL_ARG;
    leptris_doc_release_version(doc);
    leptris_doc_release_encoding(doc);
    doc->standalone = -1;
    doc->decl_encoding_verbatim = 0;
    doc->had_declaration = 0;
    return LEPTRIS_OK;
}
