/* encoding/wrapper.c — encoding-aware parse wrappers.
 *
 * Extracted from leptris.c as phase 1 of the file-split roadmap
 * (TODO 42/54/73).  Self-contained: depends only on the parser entry
 * point, the UTF-16 detector, and (optionally) iconv.  No private
 * state from leptris.c.
 *
 * Memory ownership (see TODO 25 / 33):
 *   - Intermediate UTF-16 / iconv conversion buffers are calloc'd
 *     here and freed here — `leptris_parse` makes its own pool copy.
 *   - The `detected_encoding` string returned by iconv is malloc'd
 *     by the iconv glue and freed here after copying into the doc.
 */

#include "../../include/leptris.h"
#include "../leptris_internal.h"
#include "utf16.h"

#include <stdlib.h>
#include <string.h>

#include "encoding.h"   /* parse_declaration (declaration parsing is
                          * iconv-free; auto_convert stays iconv-only) */

/* Local alias for the macro defined in leptris_internal.h.  Kept local
 * so this file can be moved without dragging the macro definition. */
#define WRAPPER_FREE(ptr) do { if (ptr) { free(ptr); (ptr) = NULL; } } while (0)

char* leptris_encoding_parse_declaration(const char* xml, size_t len) {
    if (!xml || len < 20) {  /* Minimum: <?xml encoding=""?> */
        return NULL;
    }

    /* Check for <?xml prefix */
    if (strncmp(xml, "<?xml", 5) != 0) {
        return NULL;
    }
    /* Only `<?xml` followed by XML S begins an XML declaration
     * (XML 1.0 §2.8); `<?xml-stylesheet ...?>` and `<?xmlfoo ...?>`
     * are processing instructions whose data may mention `encoding`
     * (#2537). */
    if (len <= 5 || !(xml[5] == ' ' || xml[5] == '\t' || xml[5] == '\r' ||
                      xml[5] == '\n')) {
        return NULL;
    }

    /* The encoding token must sit INSIDE the XML declaration — bound
     * the search at the declaration's `?>` (#2537: the unbounded scan
     * found an element attribute named encoding, and the auto-convert
     * declaration rewrite then clobbered that attribute). */
    const char* limit = xml + len;
    const char* decl_end = NULL;
    for (const char* p = xml + 5; p + 1 < limit; p++) {
        if (p[0] == '?' && p[1] == '>') {
            decl_end = p;
            break;
        }
    }
    if (!decl_end) {
        return NULL;
    }
    const char* encoding_start = NULL;
    for (const char* p = xml; p + 8 <= decl_end; p++) {
        if (memcmp(p, "encoding", 8) == 0) {
            encoding_start = p;
            break;
        }
    }
    if (!encoding_start) {
        return NULL;
    }

    /* Skip "encoding" and XML S whitespace */
    encoding_start += 8;
    while (encoding_start < decl_end &&
           (*encoding_start == ' ' || *encoding_start == '\t' ||
            *encoding_start == '\r' || *encoding_start == '\n')) {
        encoding_start++;
    }

    /* Expect '=' */
    if (encoding_start >= decl_end || *encoding_start != '=') {
        return NULL;
    }
    encoding_start++;

    /* Skip whitespace after '=' */
    while (encoding_start < decl_end &&
           (*encoding_start == ' ' || *encoding_start == '\t' ||
            *encoding_start == '\r' || *encoding_start == '\n')) {
        encoding_start++;
    }

    /* Expect quote (single or double) */
    if (encoding_start >= decl_end) {
        return NULL;
    }
    char quote = *encoding_start;
    if (quote != '"' && quote != '\'') {
        return NULL;
    }
    encoding_start++;

    /* Find closing quote */
    const char* encoding_end = encoding_start;
    while (encoding_end < decl_end && *encoding_end != quote) {
        encoding_end++;
    }

    if (encoding_end >= decl_end) {
        return NULL;
    }

    /* Extract encoding name */
    size_t encoding_len = encoding_end - encoding_start;
    if (encoding_len == 0 || encoding_len > 64) {
        return NULL;
    }

    char* encoding_name = malloc(encoding_len + 1);
    if (!encoding_name) {
        return NULL;
    }

    memcpy(encoding_name, encoding_start, encoding_len);
    encoding_name[encoding_len] = '\0';

    return encoding_name;
}

/* #2279 wave 3: the iconv-free UTF-8-declaration verdict for the public
 * entry's direct-lane gate (leptris_parse_string). Returns 1 only when
 * the document's FIRST `encoding` token — the one
 * leptris_encoding_parse_declaration would find, searched here inside the
 * leading declaration and tokenized by the same rules — is a quoted value
 * spelled exactly `UTF-8` or `utf-8`: the two spellings
 * leptris_encoding_auto_convert copies VERBATIM (no iconv, no declaration
 * rewrite). For that class the auto-convert detour is a malloc plus a
 * full-buffer memcpy plus the standalone census pass, where the direct
 * lane's fused copy-census does the same work in the scratch copy's own
 * pass (the serialbench users row paid ~6% of its parse on the detour).
 *
 * Every other verdict keeps the slow path bit-for-bit: a declaration
 * without the token, another spelling (`UTF8`, `Utf-8` — iconv aliases
 * the slow path rewrites to `UTF-8`), another encoding, a token that only
 * tokenizes outside the declaration (the slow path's unbounded search is
 * its own quirk, preserved), or a `<?xml` not at offset 0 (parse_declaration
 * declines those, so the slow path runs the heuristic detector there).
 * The scan is bounded by the declaration's `?>` (and 256 bytes) and never
 * reads past `len`. */
int leptris_encoding_declaration_is_utf8(const char* xml, size_t len) {
    if (!xml || len < 20) {  /* parse_declaration's own floor */
        return 0;
    }
    /* #2604: the canonical declaration every serializer emits — one
     * memcmp instead of the declaration-extent loop plus the
     * encoding-token scan below (called on every public parse entry
     * ride of the direct lane). Exact literal: valid by construction
     * and byte-identical to what the scans below answer 1 for. */
    if (len >= 38 &&
        memcmp(xml, "<?xml version=\"1.0\" encoding=\"", 30) == 0 &&
        (memcmp(xml + 30, "UTF-8\"?>", 8) == 0 ||
         memcmp(xml + 30, "utf-8\"?>", 8) == 0))
        return 1;
    if (memcmp(xml, "<?xml", 5) != 0) {
        return 0;
    }
    /* XML declaration boundary (#2537): `<?xml-stylesheet` / an
     * `<?xmlfoo` PI is not a declaration even if its data carries an
     * `encoding=` token. */
    if (len <= 5 || !(xml[5] == ' ' || xml[5] == '\t' || xml[5] == '\r' ||
                      xml[5] == '\n')) {
        return 0;
    }
    /* Declaration extent: [5, decl_end). parse_declaration searches the
     * whole buffer for the first token; a token inside the declaration is
     * always that first one, so bounding here is purely the cheap path.
     * An unterminated declaration (no `?>` inside the window) declines:
     * the slow path owns every malformed shape. */
    size_t limit = len < 256 ? len : 256;
    size_t decl_end = limit;
    for (size_t i = 5; i + 1 < limit; i++) {
        if (xml[i] == '?' && xml[i + 1] == '>') {
            decl_end = i;
            break;
        }
    }
    if (decl_end >= limit) {
        return 0;
    }
    const char* tok = NULL;
    for (size_t i = 5; i + 8 <= decl_end; i++) {
        if (memcmp(xml + i, "encoding", 8) == 0) {
            tok = xml + i;
            break;
        }
    }
    if (!tok) {
        return 0;
    }
    size_t q = (size_t)(tok - xml) + 8;
    while (q < len && (xml[q] == ' ' || xml[q] == '\t')) q++;
    if (q >= len || xml[q] != '=') {
        return 0;
    }
    q++;
    while (q < len && (xml[q] == ' ' || xml[q] == '\t')) q++;
    if (q >= len) {
        return 0;
    }
    char quote = xml[q];
    if (quote != '"' && quote != '\'') {
        return 0;
    }
    q++;
    size_t vstart = q;
    while (q < len && xml[q] != quote) q++;
    if (q >= len) {
        return 0;
    }
    size_t vlen = q - vstart;
    if (vlen != 5) {
        return 0;
    }
    return memcmp(xml + vstart, "UTF-8", 5) == 0 ||
           memcmp(xml + vstart, "utf-8", 5) == 0;
}

LEPTRIS_API LeptrisDocument leptris_parse_string_with_encoding(
    const char* xml, size_t length, LeptrisStatus* status) {

    if (status) *status = LEPTRIS_OK;

    /* leptris#2293: NULL or zero-length input owes the channel its
     * cause like every other entry — on the iconv build this one
     * returned LEPTRIS_ERROR_PARSE with nothing recorded (the
     * auto-convert refuses an empty input). */
    if (!xml || length == 0) {
        if (status) *status = LEPTRIS_ERROR_PARSE;
        leptris_set_parse_error_at(NULL, 0, 0, "input is empty");
        return NULL;
    }

    const unsigned char* data = (const unsigned char*)xml;
    utf16_bom_t bom = utf16_detect_bom(data, length);

    /* ---- UTF-16 with BOM ---- */
    if (bom == UTF16_BOM_LE || bom == UTF16_BOM_BE) {
        utf16_encoding_t enc = (bom == UTF16_BOM_LE) ? UTF16_LE : UTF16_BE;

        size_t utf8_size = utf16_to_utf8_size(data, length, enc);
        char* utf8_buffer = (char*)malloc(utf8_size);
        if (!utf8_buffer) {
            if (status) *status = LEPTRIS_ERROR_MEMORY;
            return NULL;
        }

        size_t utf8_len = utf16_to_utf8(data, length, utf8_buffer, utf8_size, enc);
        utf8_buffer[utf8_len] = '\0';

        struct leptris_document* doc = leptris_parse(utf8_buffer, utf8_len);

        /* leptris_parse() heap-copies its input into doc->xml_buffer;
         * our intermediate is now redundant. */
        WRAPPER_FREE(utf8_buffer);

        if (doc) {
            leptris_doc_release_encoding(doc);
            doc->encoding = leptris_strdup((enc == UTF16_LE) ? "UTF-16LE" : "UTF-16BE");
        }

        if (!doc && status) *status = LEPTRIS_ERROR_PARSE;
        return doc;
    }

    /* ---- UTF-16 without BOM (heuristic) ---- */
    utf16_encoding_t detected = utf16_detect_encoding(data, length);
    if (detected == UTF16_LE || detected == UTF16_BE) {
        size_t utf8_size = utf16_to_utf8_size(data, length, detected);
        char* utf8_buffer = (char*)malloc(utf8_size);
        if (!utf8_buffer) {
            if (status) *status = LEPTRIS_ERROR_MEMORY;
            return NULL;
        }

        size_t utf8_len = utf16_to_utf8(data, length, utf8_buffer, utf8_size, detected);
        utf8_buffer[utf8_len] = '\0';

        struct leptris_document* doc = leptris_parse(utf8_buffer, utf8_len);
        WRAPPER_FREE(utf8_buffer);

        if (doc) {
            leptris_doc_release_encoding(doc);
            doc->encoding = leptris_strdup((detected == UTF16_LE) ? "UTF-16LE" : "UTF-16BE");
        }

        if (!doc && status) *status = LEPTRIS_ERROR_PARSE;
        return doc;
    }

    /* leptris#2293: the detect stage — the same gate as
     * leptris_parse_string. Everything past this point is an 8-bit
     * document (converted, or parsed as UTF-8 without iconv) and #x0 is
     * never an XML Char (§2.2): the NUL byte is named HERE, before any
     * conversion, so the diagnostic is the same on every platform and
     * iconv build (the CLI's `parse` command reads its input through
     * this entry). */
    if (leptris_set_parse_error_nul(xml, length)) {
        if (status) *status = LEPTRIS_ERROR_PARSE;
        return NULL;
    }

#ifdef LEPTRIS_HAS_ICONV
    /* ---- iconv path: ISO-8859, Shift-JIS, EBCDIC, etc. ---- */
    size_t utf8_len = 0;
    char* detected_encoding = NULL;
    char* utf8_xml = leptris_encoding_auto_convert(
        xml, length, &utf8_len, &detected_encoding);

    if (!utf8_xml) {
        if (status) *status = LEPTRIS_ERROR_PARSE;
        leptris_set_parse_error_convert(xml, length, detected_encoding);
        if (detected_encoding) free(detected_encoding);
        return NULL;
    }

    struct leptris_document* doc = leptris_parse(utf8_xml, utf8_len);

    if (doc && detected_encoding) {
        leptris_doc_release_encoding(doc);
        doc->encoding = leptris_strdup(detected_encoding);
    }

    /* leptris_parse already copied utf8_xml into doc->xml_buffer. */
    if (utf8_xml != xml) free(utf8_xml);
    if (detected_encoding) free(detected_encoding);

    if (!doc && status) *status = LEPTRIS_ERROR_PARSE;
    return doc;
#else
    /* No iconv. Issue #613: a declared Latin-1 input still owes the
     * caller UTF-8 content — every binding decodes text as UTF-8, so
     * silently passing the raw latin-1 bytes through trades a parse
     * error for a UnicodeDecodeError on first .text. Latin-1 is
     * computable without iconv (each byte maps to U+00xx); other
     * single-byte encodings keep the assume-UTF-8 fallback, where
     * invalid sequences surface as parse errors. */
    {
        char* declared = leptris_encoding_parse_declaration(xml, length);
        int latin1 = 0;
        if (declared) {
            if (strcmp(declared, "ISO-8859-1") == 0 ||
                strcmp(declared, "iso-8859-1") == 0 ||
                strcmp(declared, "ISO8859-1") == 0 ||
                strcmp(declared, "LATIN1") == 0 ||
                strcmp(declared, "latin1") == 0 ||
                strcmp(declared, "LATIN-1") == 0 ||
                strcmp(declared, "latin-1") == 0)
                latin1 = 1;
        }
        if (latin1) {
            size_t cap = length * 2 + 1;
            char* utf8 = (char*)malloc(cap);
            if (!utf8) {
                free(declared);
                if (status) *status = LEPTRIS_ERROR_MEMORY;
                return NULL;
            }
            size_t w = 0;
            for (size_t i = 0; i < length; i++) {
                unsigned char c = (unsigned char)xml[i];
                if (c < 0x80) {
                    utf8[w++] = (char)c;
                } else {
                    utf8[w++] = (char)(0xC0 | (c >> 6));
                    utf8[w++] = (char)(0x80 | (c & 0x3F));
                }
            }
            utf8[w] = '\0';
            struct leptris_document* doc = leptris_parse(utf8, w);
            free(utf8);
            if (doc) {
                leptris_doc_release_encoding(doc);
                doc->encoding = leptris_strdup("ISO-8859-1");
            } else if (status) {
                *status = LEPTRIS_ERROR_PARSE;
            }
            free(declared);
            return doc;
        }
        free(declared);
    }
    /* No iconv — assume input is UTF-8 and let the parser validate. */
    return leptris_parse_string(xml, length, status);
#endif
}
