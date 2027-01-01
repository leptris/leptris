/* libleptris - Serialization Operations
 * Copyright (c) 2024, Ribose Inc.
 * All rights reserved.
 *
 * This file contains document and element serialization operations.
 */

#ifndef LEPTRIS_DOM_SERIALIZE_H
#define LEPTRIS_DOM_SERIALIZE_H

#include "../types.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Export macro for Windows DLL support */
#ifndef LEPTRIS_API
#  ifdef LEPTRIS_FOR_BINDGEN
#    define LEPTRIS_API
#  elif defined(_WIN32)
#    ifdef LEPTRIS_BUILD_SHARED
#      define LEPTRIS_API __declspec(dllexport)
#    elif defined(LEPTRIS_BUILDING_DLL)
       /* Mirrors leptris.h (issue #278): CMake defines
        * LEPTRIS_BUILDING_DLL on the objects that build the DLL. */
#      define LEPTRIS_API __declspec(dllexport)
#    elif defined(LEPTRIS_USE_SHARED)
#      define LEPTRIS_API __declspec(dllimport)
#    else
#      define LEPTRIS_API
#    endif
#  else
     /* Mirrors leptris.h (GCC LTO externalization, #1204). */
#    if defined(__GNUC__) && !defined(__clang__)
#      define LEPTRIS_API __attribute__((visibility("default"), used, \
                                            externally_visible))
#    else
#      define LEPTRIS_API __attribute__((visibility("default"), used))
#    endif
#  endif
#endif

/* ============================================================================
 * Serialization Operations
 * ============================================================================ */

/**
 * Serialize document to XML string
 *
 * @param doc Document to serialize
 * @param options Serialization options (NULL for defaults: compact, no declaration)
 * @return XML string or NULL on error (caller must free with leptris_free_string)
 *
 * Example (compact):
 *   char* xml = leptris_document_serialize(doc, NULL);
 *   printf("%s\n", xml);
 *   leptris_free_string(xml);
 *
 * Example (pretty-print with declaration):
 *   LeptrisSerializeOptions opts = { .indent = 2, .xml_declaration = 1, .encoding = "UTF-8" };
 *   char* xml = leptris_document_serialize(doc, &opts);
 *   printf("%s\n", xml);
 *   leptris_free_string(xml);
 *
 * Memory: Caller must free returned string with leptris_free_string()
 */
LEPTRIS_API char* leptris_document_serialize(LeptrisDocument doc,
                                             const LeptrisSerializeOptions* options);

/**
 * Serialize element subtree to XML string
 *
 * @param elem Element to serialize
 * @param options Serialization options (NULL for defaults)
 * @return XML string or NULL on error (caller must free with leptris_free_string)
 *
 * Memory: Caller must free returned string with leptris_free_string()
 */
LEPTRIS_API char* leptris_element_serialize(LeptrisElement elem,
                                            const LeptrisSerializeOptions* options);

/**
 * Save document to file
 *
 * @param doc Document to save
 * @param filepath Path to output file
 * @param options Serialization options (NULL for defaults: compact, no declaration)
 * @return LEPTRIS_OK on success, error code on failure
 *
 * Thread safety: Thread-safe (multiple threads can save different files)
 *
 * Example:
 *   LeptrisStatus status = leptris_document_save_file(doc, "output.xml", NULL);
 *   if (status != LEPTRIS_OK) {
 *     printf("Failed to save: %d\n", status);
 *   }
 */
LEPTRIS_API LeptrisStatus leptris_document_save_file(LeptrisDocument doc,
                                                  const char* filepath,
                                                  const LeptrisSerializeOptions* options);

/* ============================================================================
 * Canonical XML (C14N) Operations
 * ============================================================================ */

/**
 * Canonicalize document to C14N format
 *
 * C14N generates a canonical form of an XML document for:
 * - Digital signatures
 * - Cryptographic hashing
 * - Semantic XML comparison
 *
 * Key C14N rules applied:
 * 1. UTF-8 encoding
 * 2. Normalized line endings (\n)
 * 3. Lexicographic attribute ordering
 * 4. Namespace declaration ordering
 * 5. Empty element normalization (&lt;tag&gt;&lt;/tag&gt; not &lt;tag/&gt;)
 * 6. Entity/character reference expansion
 * 7. Attribute value quoting with double quotes
 *
 * @param doc Document to canonicalize
 * @param version C14N version (LEPTRIS_C14N_1_0 or LEPTRIS_C14N_1_1)
 * @param flags Reserved for future use (pass 0)
 * @return Canonicalized XML string (caller must free with leptris_free_string())
 *
 * Memory: Caller must free returned string with leptris_free_string()
 */
LEPTRIS_API char* leptris_c14n_canonicalize(LeptrisDocument doc,
                                          int version,
                                          int flags);

/* ============================================================================
 * Streaming / Incremental XML Writer (leptris-rs#215)
 * ============================================================================
 *
 * An append-only serialization sink: a host that builds XML from its
 * own model (moxml, LutaML, …) writes the document in one pass as a
 * stream of events — open/close tags, namespace declarations,
 * attributes, text, CDATA, comments, PIs, raw fragments — without
 * materializing a DOM or an intermediate string. Bytes are buffered
 * (64 KiB) and handed to the caller's sink callback in chunks.
 *
 * Output is byte-identical to leptris_document_serialize /
 * leptris_element_serialize (the XML method) for the same settings:
 * the writer reuses the DOM serializer's escaping, indentation,
 * empty-element, declaration, DOCTYPE and line-ending rules. Like the
 * DOM serializer it is a lexical emitter — namespace declarations are
 * written exactly as passed to leptris_xml_writer_ns_decl, in call
 * order, with no namespace fixup or inheritance (a caller mirroring a
 * DOM tree passes the same declaration list the element carries,
 * including any xmlns="" reset).
 *
 * Pretty-printing (indent > 0) follows the DOM serializer's #534
 * layout: an element whose content is text is written inline; an
 * element whose children are elements/comments/PIs is laid out one
 * child per indented line; a mixed-content element (non-whitespace
 * text or CDATA) keeps all of its children inline through its whole
 * subtree and its whitespace-only text is preserved. The DOM
 * serializer decides "mixed" from the complete child list, so pass
 * LEPTRIS_XML_WRITER_MIXED on leptris_xml_writer_start_element_flags
 * for an element whose content is mixed but does not START with text
 * (e.g. <p><b>x</b> tail</p>). Without the flag the writer discovers
 * mixed content when the first non-whitespace text runs; text that
 * arrives after formatted child elements cannot retroactively re-lay
 * them out (their already-emitted indentation is kept, the element's
 * own close tag is still laid out from its first decision). Compact
 * output (indent == 0) is unaffected: mixed content has no layout
 * there.
 *
 * Errors: every fallible entry returns a LeptrisStatus. A sink short
 * write (the callback returning fewer bytes than given) aborts with
 * LEPTRIS_ERROR_IO, an allocation failure with LEPTRIS_ERROR_MEMORY.
 * The first error is sticky: subsequent calls return it without
 * emitting more bytes. errbuf (optional) receives a short diagnostic.
 *
 * Thread safety: not thread-safe — one writer per thread, like the
 * document builder APIs.
 */

/* Sink callback: receives the next chunk of output bytes. Return the
 * number of bytes consumed; a short return (or 0) aborts the writer
 * with LEPTRIS_ERROR_IO. Same shape as LeptrisXsltSinkWrite. */
typedef size_t (*LeptrisXmlWriterSinkWrite)(void* user_data,
                                            const char* data, size_t len);

/* Element flag: the element's content is mixed (non-whitespace text
 * or CDATA). Only meaningful with indent > 0 — declares the DOM
 * serializer's mixed-content layout up front instead of discovering
 * it at the first text run. */
#define LEPTRIS_XML_WRITER_MIXED 1u

/* Options for leptris_xml_writer_new. Zero-initialize then set the
 * fields you need (zero fields mean the compact, no-declaration
 * default). `struct_size` must be sizeof(LeptrisXmlWriterOptions) as
 * compiled by the caller (trailing-additive ABI, dom/build.h style). */
typedef struct LeptrisXmlWriterOptions {
    size_t struct_size;          /* sizeof(LeptrisXmlWriterOptions) */
    int indent;                  /* 0 = compact; >0 = pretty-print with N
                                  * spaces per level */
    int xml_declaration;         /* 1 = start_document emits the
                                  * <?xml ...?> declaration */
    const char* encoding;        /* declaration encoding name ("UTF-8");
                                  * NULL/"" = omit the attribute */
    const char* xml_version;     /* declaration version; NULL = "1.0" */
    int standalone;              /* 0 = omit (default); 1 = "yes";
                                  * 2 = "no" */
    const char* indent_unit;     /* one copy per depth level replacing the
                                  * indent spaces (leptris#633); NULL =
                                  * indent spaces; indent > 0 required */
    int expand_empty;            /* 1 = <a></a> for empty elements;
                                  * 0 = <a/> */
    const char* line_ending;     /* formatter line ending; NULL/"" =
                                  * "\n"; e.g. "\r\n" */
    int bom;                     /* 1 = start_document emits a UTF-8 BOM
                                  * (EF BB BF) */
    LeptrisXmlWriterSinkWrite write; /* sink callback (required) */
    void* user_data;             /* passed through to write unchanged */
} LeptrisXmlWriterOptions;

/* sizeof(LeptrisXmlWriterOptions) as compiled by the engine — bindings
 * use it to detect a stride mismatch at load. */
LEPTRIS_API size_t leptris_xml_writer_options_struct_size(void);

/**
 * Create a streaming XML writer.
 *
 * @param options Writer options (required; write callback required)
 * @param out Receives the new writer on success (NULL on failure)
 * @param errbuf Optional error message buffer (may be NULL)
 * @param errcap Capacity of errbuf in bytes
 * @return LEPTRIS_OK, LEPTRIS_ERROR_NULL_ARG (options / write / out
 *         NULL), LEPTRIS_ERROR_INVALID_ARG (struct_size too small,
 *         negative indent, standalone outside 0..2, empty
 *         xml_version), or LEPTRIS_ERROR_MEMORY.
 *
 * Memory: free with leptris_xml_writer_free.
 */
LEPTRIS_API LeptrisStatus leptris_xml_writer_new(
    const LeptrisXmlWriterOptions* options, LeptrisXmlWriter* out,
    char* errbuf, size_t errcap);

/**
 * Free a streaming XML writer.
 *
 * Flushes any buffered bytes to the sink (best effort — call
 * leptris_xml_writer_flush first to observe a sink error), then frees
 * the writer and its frame state. Does not close open elements.
 * NULL is a no-op.
 */
LEPTRIS_API void leptris_xml_writer_free(LeptrisXmlWriter writer);

/**
 * Start the document: emit the UTF-8 BOM (when bom is set) and the
 * XML declaration (when xml_declaration is set), followed by a line
 * ending when indent > 0. Call once, before any other output.
 */
LEPTRIS_API LeptrisStatus leptris_xml_writer_start_document(
    LeptrisXmlWriter writer, char* errbuf, size_t errcap);

/**
 * Emit the XML declaration alone: <?xml version="…" [encoding="…"]
 * [standalone="yes|no"]?>, followed by a line ending when indent > 0.
 * Same bytes start_document writes; for callers that already emitted
 * a BOM or want explicit control. Allowed only at the top level.
 */
LEPTRIS_API LeptrisStatus leptris_xml_writer_declaration(
    LeptrisXmlWriter writer, char* errbuf, size_t errcap);

/**
 * Emit a DOCTYPE declaration: <!DOCTYPE name [PUBLIC "…" ["…"] |
 * SYSTEM "…"] [ [internal subset] ]>, with the internal subset laid
 * out one declaration per line like serialize_doctype_internal, and a
 * trailing line ending when indent > 0. Top level only.
 *
 * @param name DOCTYPE root name (required)
 * @param public_id PUBLIC identifier, or NULL
 * @param system_id SYSTEM identifier, or NULL
 * @param internal_subset Internal subset text (trimmed and laid out
 *        by the writer), or NULL
 */
LEPTRIS_API LeptrisStatus leptris_xml_writer_doctype(
    LeptrisXmlWriter writer, const char* name, const char* public_id,
    const char* system_id, const char* internal_subset,
    char* errbuf, size_t errcap);

/**
 * Begin an element: emits the lead indent (pretty mode), '<' and the
 * qualified name (prefix ":" local when prefix is non-NULL/non-empty).
 * The rest of the start tag stays pending until the next call:
 * leptris_xml_writer_ns_decl / leptris_xml_writer_attribute may only
 * be called while the start tag is pending. A start tag with no
 * content collapses to <name/> (or <name></name> with expand_empty)
 * on leptris_xml_writer_end_element.
 *
 * @param prefix Namespace prefix, or NULL/"" for an unprefixed name
 * @param local Local name (required, non-empty)
 */
LEPTRIS_API LeptrisStatus leptris_xml_writer_start_element(
    LeptrisXmlWriter writer, const char* prefix, const char* local,
    char* errbuf, size_t errcap);

/**
 * leptris_xml_writer_start_element with flags: LEPTRIS_XML_WRITER_MIXED
 * declares the element's content mixed up front (see the section
 * comment). flags must be 0 or LEPTRIS_XML_WRITER_MIXED.
 */
LEPTRIS_API LeptrisStatus leptris_xml_writer_start_element_flags(
    LeptrisXmlWriter writer, const char* prefix, const char* local,
    unsigned flags, char* errbuf, size_t errcap);

/**
 * Write a complete empty element (<name/> or <name></name> per
 * expand_empty) with the current position's indentation and line
 * ending. Equivalent to start_element + end_element with no content.
 */
LEPTRIS_API LeptrisStatus leptris_xml_writer_empty_element(
    LeptrisXmlWriter writer, const char* prefix, const char* local,
    char* errbuf, size_t errcap);

/**
 * Declare a namespace on the element whose start tag is pending:
 * emits ` xmlns="uri"` (prefix NULL/"") or ` xmlns:prefix="uri"` when
 * the start tag is closed. Declarations are emitted in call order,
 * before the element's attributes, whatever order the two are called
 * in. The URI is escaped like the DOM serializer's namespace list
 * (& < > " escaped, apostrophe raw).
 */
LEPTRIS_API LeptrisStatus leptris_xml_writer_ns_decl(
    LeptrisXmlWriter writer, const char* prefix, const char* uri,
    char* errbuf, size_t errcap);

/**
 * Add an attribute to the element whose start tag is pending: emits
 * ` name="value"`. `name` is the qualified name as written ("id",
 * "xml:lang", "xlink:href"); `value` may be NULL for "". Values are
 * escaped like ser_emit_attr_value (& < > " \t \n \r escaped,
 * apostrophe raw).
 */
LEPTRIS_API LeptrisStatus leptris_xml_writer_attribute(
    LeptrisXmlWriter writer, const char* name, const char* value,
    char* errbuf, size_t errcap);

/**
 * Write character data: & < > escaped as entities, literal CR as
 * &#13;, every other byte (UTF-8 included) raw. A zero-length call is
 * a no-op. Mixed into the element's content like any text node.
 *
 * @param text Text bytes (UTF-8; need not be NUL-terminated)
 * @param len Byte length of text
 */
LEPTRIS_API LeptrisStatus leptris_xml_writer_text(
    LeptrisXmlWriter writer, const char* text, size_t len,
    char* errbuf, size_t errcap);

/**
 * Write a CDATA section node: <![CDATA[data]]>, splitting "]]>" into
 * "]]]]><![CDATA[>" exactly like serialize_cdata_internal. Counts as
 * CDATA content for the mixed-content layout.
 */
LEPTRIS_API LeptrisStatus leptris_xml_writer_cdata(
    LeptrisXmlWriter writer, const char* data, size_t len,
    char* errbuf, size_t errcap);

/**
 * Write a comment node: <!--data--> (content not escaped, like the
 * DOM serializer; the caller must not pass "--" inside data). Under a
 * non-mixed pretty parent the comment sits on its own indented line.
 */
LEPTRIS_API LeptrisStatus leptris_xml_writer_comment(
    LeptrisXmlWriter writer, const char* data, size_t len,
    char* errbuf, size_t errcap);

/**
 * Write a processing instruction: <?target data?> (or <?target?> when
 * data is NULL/""). Under a non-mixed pretty parent the PI sits on
 * its own indented line.
 *
 * @param target PI target (required, non-empty)
 * @param data PI data, or NULL/"" for none
 */
LEPTRIS_API LeptrisStatus leptris_xml_writer_pi(
    LeptrisXmlWriter writer, const char* target, const char* data,
    char* errbuf, size_t errcap);

/**
 * Write a raw fragment: bytes appended verbatim with no escaping (the
 * serializer's disable-output-escaping / raw-text lane). Counts as
 * text content for the mixed-content layout.
 */
LEPTRIS_API LeptrisStatus leptris_xml_writer_raw(
    LeptrisXmlWriter writer, const char* data, size_t len,
    char* errbuf, size_t errcap);

/**
 * End the current element: emits </name> (or the collapsed empty /
 * text-only form) with the DOM serializer's indentation and trailing
 * line-ending rules. Returns LEPTRIS_ERROR_INVALID_ARG when no
 * element is open.
 */
LEPTRIS_API LeptrisStatus leptris_xml_writer_end_element(
    LeptrisXmlWriter writer, char* errbuf, size_t errcap);

/**
 * Flush buffered bytes to the sink. Returns the sticky error (if any)
 * or the sink failure as LEPTRIS_ERROR_IO.
 */
LEPTRIS_API LeptrisStatus leptris_xml_writer_flush(
    LeptrisXmlWriter writer, char* errbuf, size_t errcap);

#ifdef __cplusplus
}
#endif

#endif /* LEPTRIS_DOM_SERIALIZE_H */
