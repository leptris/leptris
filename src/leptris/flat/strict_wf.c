/* flat/strict_wf.c — strict XML 1.0/1.1 well-formedness + Namespaces in
 * XML 1.0/1.1 pre-validation (leptris#2607).
 *
 * Gated by LEPTRIS_PARSE_STRICT_WF and run at the very top of
 * direct_parse_flags, before every parse lane (bounded, interleaved,
 * recover), so no lane can soften the verdict. The parser proper
 * already enforces most of XML 1.0 well-formedness; this pass closes
 * the gaps the strict contract names:
 *
 *   - XML 1.0 §2.2 Char: C0 controls other than TAB/LF/CR, surrogates,
 *     U+FFFE/U+FFFF, out-of-range code points, invalid UTF-8;
 *   - XML 1.1 §2.2 Char when the XML declaration says version="1.1":
 *     literal restricted characters (#x1–#x8, #xB, #xC, #xE–#x1F,
 *     #x7F–#x84, #x86–#x9F) are rejected, while character references
 *     to them (&#x1; …) are accepted (and references to #x0,
 *     surrogates, #xFFFE/#xFFFF and > #x10FFFF stay illegal);
 *   - XML 1.0 §2.3 Name / Namespaces in XML §3 QName / NCName lexical
 *     rules — a leading, trailing or repeated ':' is not a QName;
 *   - Namespaces in XML 1.0 §2/§3: unbound element / attribute
 *     prefixes; reservation of the xml / xmlns prefix and namespace
 *     names (xmlns:xmlns forbidden, xml only bound to its own namespace,
 *     xmlns NS never bound, xmlns:p="" forbidden under XML 1.0, default
 *     xmlns never the xml / xmlns NS, prefix xmlns never on an element);
 *   - Namespaces in XML 1.1 §3 (version="1.1"): xmlns:p="" is a prefix
 *     UNDECLARATION — it shadows any outer binding so p is unbound on
 *     the declaring element and its subtree (using p there is an
 *     unbound-prefix error); XML 1.1 namespace names are IRIs, which
 *     accepts the same characters as bare URIs, so no extra check;
 *   - Namespaces in XML §6.3: duplicate expanded-name attributes (two
 *     attributes resolving to the same namespace URI + local name under
 *     different prefixes);
 *   - XML 1.0 §4.1: character references whose target is not a legal
 *     Char, and entity references to an undeclared entity when neither
 *     an external subset nor a parameter entity can supply it.
 *
 * Namespace declaration values are attributed-value-normalized
 * (XML 1.0 §3.3.3: CRLF/CR line ends → one space, literal #x9/#xA/#xD
 * → #x20, character references and predefined/internal general entity
 * references expanded; under XML 1.1 §2.11 literal NEL U+0085 and LS
 * U+2028 are line ends too and normalize to #xA → #x20) before every
 * reserved-URI comparison and before the expanded-name duplicate test,
 * so xmlns:p="urn:x" and xmlns:q="&#117;rn:x" bind the same namespace
 * and collide as duplicates.
 *
 * Structural corners the pass does not model (unterminated comment /
 * PI / CDATA / DOCTYPE, mismatched tags, malformed references) STOP the
 * pass and defer to the parser proper, whose diagnostics win. The pass
 * only ever reports the violations listed above.
 *
 * Slice-3 scope (leptris#2607): XML 1.1 prefix undeclaration and XML 1.1
 * NEL/LS line-end normalization in namespace/attribute values. XML 1.1
 * line-end normalization in document text, IRI character tables and
 * DTD/entity semantics stay with the parser proper and the DTD
 * subsystem. */
#include "../leptris_internal.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SWF_XML_NS   "http://www.w3.org/XML/1998/namespace"
#define SWF_XMLNS_NS "http://www.w3.org/2000/xmlns/"
#define SWF_NONE ((size_t)-1)

typedef struct {
    size_t off;
    size_t len;
} SwfSpan;

/* Internal-subset general entity: name span + literal replacement text
 * span (has_val == 0 for an entity whose value is not a plain literal,
 * e.g. SYSTEM/PUBLIC or an entity whose value carries markup). */
typedef struct {
    SwfSpan name;
    SwfSpan val;
    int has_val;
} SwfEnt;

typedef struct {
    const char* pfx;
    size_t pfx_len; /* 0 = default namespace binding */
    const char* uri;
    size_t uri_len;
} SwfBind;

typedef struct {
    size_t name_off;
    size_t name_len;
    size_t val_off;
    size_t val_len;
    int is_ns; /* xmlns / xmlns:* declaration */
    const char* uri; /* resolved namespace URI; NULL = no namespace */
    size_t uri_len;
    const char* local;
    size_t local_len;
} SwfAttr;

typedef struct {
    const char* s;
    size_t len;
    int utf8;
    int xml11; /* XML declaration says version="1.1" */
    /* open element names (stack of spans into s) */
    SwfSpan* elems;
    size_t elem_n;
    size_t elem_cap;
    /* namespace bindings, flat; frame_start marks each element's slice */
    SwfBind* binds;
    size_t bind_n;
    size_t bind_cap;
    size_t* frames;
    size_t frame_n;
    size_t frame_cap;
    /* per-element attribute scratch */
    SwfAttr* attrs;
    size_t attr_n;
    size_t attr_cap;
    /* duplicate-expanded-name hash table (index+1, 0 = empty) */
    size_t* ht;
    size_t ht_cap;
    /* general entities declared in the internal subset */
    SwfEnt* ents;
    size_t ent_n;
    size_t ent_cap;
    /* owned buffers for normalized attribute values (freed on ctx free) */
    char** bufs;
    size_t buf_n;
    size_t buf_cap;
    int has_external_subset;
    int lenient_entities; /* parameter entity present: declarations opaque */
} SwfCtx;

/* ---------------------------------------------------------------------- */
/* Allocation                                                              */
/* ---------------------------------------------------------------------- */

static int swf_grow(void** p, size_t* cap, size_t need, size_t elem) {
    if (need <= *cap) return 1;
    size_t ncap = *cap ? *cap : 16;
    while (ncap < need && ncap <= (size_t)-1 / 2) ncap *= 2;
    if (ncap < need) ncap = need;
    if (ncap > (size_t)-1 / elem) return 0;
    void* np = realloc(*p, ncap * elem);
    if (!np) return 0;
    *p = np;
    *cap = ncap;
    return 1;
}

static void swf_ctx_free(SwfCtx* c) {
    free(c->elems);
    free(c->binds);
    free(c->frames);
    free(c->attrs);
    free(c->ht);
    free(c->ents);
    for (size_t i = 0; i < c->buf_n; i++) free(c->bufs[i]);
    free(c->bufs);
}

/* Arena for decoded/normalized attribute values; lives until ctx free. */
static char* swf_arena_alloc(SwfCtx* c, size_t n) {
    char* p = (char*)malloc(n ? n : 1);
    if (!p) return NULL;
    if (!swf_grow((void**)&c->bufs, &c->buf_cap, c->buf_n + 1,
                  sizeof(char*))) {
        free(p);
        return NULL;
    }
    c->bufs[c->buf_n++] = p;
    return p;
}

static int swf_err(SwfCtx* c, size_t off, const char* msg) {
    leptris_set_parse_error_at(c->s, c->len, off, msg);
    return 0;
}

/* ---------------------------------------------------------------------- */
/* Byte / span helpers                                                     */
/* ---------------------------------------------------------------------- */

static int swf_is_ws(char c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r';
}

static int swf_span_eq(const char* a, size_t alen, const char* b,
                       size_t blen) {
    return alen == blen && (alen == 0 || memcmp(a, b, alen) == 0);
}

static int swf_span_is(const char* a, size_t alen, const char* lit) {
    size_t ll = strlen(lit);
    return alen == ll && memcmp(a, lit, ll) == 0;
}

static size_t swf_find_seq(const char* s, size_t len, size_t from,
                           const char* seq, size_t slen) {
    if (from > len || slen == 0 || len - from < slen) return SWF_NONE;
    while (from + slen <= len) {
        const char* hit = memchr(s + from, seq[0], len - from - (slen - 1));
        if (!hit) return SWF_NONE;
        size_t pos = (size_t)(hit - s);
        if (memcmp(s + pos, seq, slen) == 0) return pos;
        from = pos + 1;
    }
    return SWF_NONE;
}

/* ---------------------------------------------------------------------- */
/* Unicode: UTF-8 decoding, XML 1.0 Char, NameStartChar / NameChar         */
/* ---------------------------------------------------------------------- */

static int swf_decode_utf8(const unsigned char* p, size_t n, uint32_t* out) {
    if (n == 0) return 0;
    unsigned char c = p[0];
    if (c < 0x80) {
        *out = c;
        return 1;
    }
    int len;
    uint32_t cp;
    if ((c & 0xE0) == 0xC0) {
        len = 2;
        cp = c & 0x1Fu;
    } else if ((c & 0xF0) == 0xE0) {
        len = 3;
        cp = c & 0x0Fu;
    } else if ((c & 0xF8) == 0xF0) {
        len = 4;
        cp = c & 0x07u;
    } else {
        return 0;
    }
    if (n < (size_t)len) return 0;
    for (int i = 1; i < len; i++) {
        unsigned char t = p[i];
        if ((t & 0xC0) != 0x80) return 0;
        cp = (cp << 6) | (uint32_t)(t & 0x3Fu);
    }
    if (len == 2 && cp < 0x80) return 0;
    if (len == 3 && cp < 0x800) return 0;
    if (len == 4 && cp < 0x10000) return 0;
    if (cp > 0x10FFFF) return 0;
    if (cp >= 0xD800 && cp <= 0xDFFF) return 0;
    *out = cp;
    return len;
}

static int swf_encode_utf8(uint32_t cp, unsigned char* out) {
    if (cp > 0x10FFFFu || (cp >= 0xD800u && cp <= 0xDFFFu)) return 0;
    if (cp < 0x80u) {
        out[0] = (unsigned char)cp;
        return 1;
    }
    if (cp < 0x800u) {
        out[0] = (unsigned char)(0xC0u | (cp >> 6));
        out[1] = (unsigned char)(0x80u | (cp & 0x3Fu));
        return 2;
    }
    if (cp < 0x10000u) {
        out[0] = (unsigned char)(0xE0u | (cp >> 12));
        out[1] = (unsigned char)(0x80u | ((cp >> 6) & 0x3Fu));
        out[2] = (unsigned char)(0x80u | (cp & 0x3Fu));
        return 3;
    }
    out[0] = (unsigned char)(0xF0u | (cp >> 18));
    out[1] = (unsigned char)(0x80u | ((cp >> 12) & 0x3Fu));
    out[2] = (unsigned char)(0x80u | ((cp >> 6) & 0x3Fu));
    out[3] = (unsigned char)(0x80u | (cp & 0x3Fu));
    return 4;
}

/* XML 1.0 (Fifth Edition) §2.2 Char */
static int swf_is_xml_char(uint32_t cp) {
    return cp == 0x9u || cp == 0xAu || cp == 0xDu ||
           (cp >= 0x20u && cp <= 0xD7FFu) ||
           (cp >= 0xE000u && cp <= 0xFFFDu) ||
           (cp >= 0x10000u && cp <= 0x10FFFFu);
}

/* XML 1.1 §2.2 Char: [#x1-#xD7FF] | [#xE000-#xFFFD] | [#x10000-#x10FFFF] */
static int swf_is_xml11_char(uint32_t cp) {
    return (cp >= 0x1u && cp <= 0xD7FFu) ||
           (cp >= 0xE000u && cp <= 0xFFFDu) ||
           (cp >= 0x10000u && cp <= 0x10FFFFu);
}

/* XML 1.1 §2.2 RestrictedChar: [#x1-#x8] | [#xB] | [#xC] | [#xE-#x1F]
 * | [#x7F-#x84] | [#x86-#x9F] — may appear only as character references. */
static int swf_is_xml11_restricted(uint32_t cp) {
    return (cp >= 0x1u && cp <= 0x8u) || cp == 0xBu || cp == 0xCu ||
           (cp >= 0xEu && cp <= 0x1Fu) || (cp >= 0x7Fu && cp <= 0x84u) ||
           (cp >= 0x86u && cp <= 0x9Fu);
}

/* XML 1.0 §2.3 NameStartChar (without ':') */
static int swf_is_name_start(uint32_t c) {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '_' ||
           (c >= 0xC0u && c <= 0xD6u) || (c >= 0xD8u && c <= 0xF6u) ||
           (c >= 0xF8u && c <= 0x2FFu) || (c >= 0x370u && c <= 0x37Du) ||
           (c >= 0x37Fu && c <= 0x1FFFu) || (c >= 0x200Cu && c <= 0x200Du) ||
           (c >= 0x2070u && c <= 0x218Fu) || (c >= 0x2C00u && c <= 0x2FEFu) ||
           (c >= 0x3001u && c <= 0xD7FFu) || (c >= 0xF900u && c <= 0xFDCFu) ||
           (c >= 0xFDF0u && c <= 0xFFFDu) ||
           (c >= 0x10000u && c <= 0xEFFFFu);
}

/* XML 1.0 §2.3 NameChar (without ':') */
static int swf_is_name_char(uint32_t c) {
    return swf_is_name_start(c) || (c >= '0' && c <= '9') || c == '-' ||
           c == '.' || c == 0xB7u || (c >= 0x300u && c <= 0x36Fu) ||
           (c >= 0x203Fu && c <= 0x2040u);
}

/* NCName: non-empty, NameStartChar NameChar*, no ':'.
 * utf8 == 0 (declared non-UTF-8 encoding): high bytes pass as name
 * bytes — the declared encoding owns their interpretation. */
static int swf_ncname_ok(const char* s, size_t len, int utf8) {
    if (len == 0) return 0;
    size_t i = 0;
    int first = 1;
    while (i < len) {
        unsigned char b = (unsigned char)s[i];
        if (b < 0x80) {
            uint32_t cp = b;
            if (cp == ':') return 0;
            if (first ? !swf_is_name_start(cp) : !swf_is_name_char(cp))
                return 0;
            i++;
        } else if (!utf8) {
            i++;
        } else {
            uint32_t cp;
            int n = swf_decode_utf8((const unsigned char*)s + i, len - i, &cp);
            if (n == 0) return 0;
            if (first ? !swf_is_name_start(cp) : !swf_is_name_char(cp))
                return 0;
            i += (size_t)n;
        }
        first = 0;
    }
    return 1;
}

/* QName: NCName | NCName ':' NCName — at most one colon, neither side
 * empty. */
static int swf_qname_ok(const char* s, size_t len, int utf8) {
    const char* colon = NULL;
    for (size_t i = 0; i < len; i++)
        if (s[i] == ':') {
            colon = s + i;
            break;
        }
    if (!colon) return swf_ncname_ok(s, len, utf8);
    size_t pre = (size_t)(colon - s);
    const char* rest = colon + 1;
    size_t restlen = len - pre - 1;
    for (size_t i = 0; i < restlen; i++)
        if (rest[i] == ':') return 0;
    return swf_ncname_ok(s, pre, utf8) && swf_ncname_ok(rest, restlen, utf8);
}

static int swf_digit(char ch, int hex) {
    if (ch >= '0' && ch <= '9') return ch - '0';
    if (hex) {
        if (ch >= 'a' && ch <= 'f') return ch - 'a' + 10;
        if (ch >= 'A' && ch <= 'F') return ch - 'A' + 10;
    }
    return -1;
}

/* ---------------------------------------------------------------------- */
/* Attribute-value normalization (XML 1.0 §3.3.3)                          */
/* ---------------------------------------------------------------------- */

typedef struct {
    char* p;
    size_t n;
    size_t cap;
} SwfBuf;

static int swf_buf_reserve(SwfBuf* b, size_t need) {
    if (need <= b->cap) return 1;
    size_t ncap = b->cap ? b->cap : 32;
    while (ncap < need && ncap <= (size_t)-1 / 2) ncap *= 2;
    if (ncap < need) ncap = need;
    char* np = (char*)realloc(b->p, ncap);
    if (!np) return 0;
    b->p = np;
    b->cap = ncap;
    return 1;
}

static int swf_buf_put(SwfBuf* b, const char* s, size_t n) {
    if (!swf_buf_reserve(b, b->n + n)) return 0;
    if (n) memcpy(b->p + b->n, s, n);
    b->n += n;
    return 1;
}

static int swf_buf_putc(SwfBuf* b, char ch) {
    if (!swf_buf_reserve(b, b->n + 1)) return 0;
    b->p[b->n++] = ch;
    return 1;
}

/* Normalize an attribute (or namespace declaration) value into out:
 *   - literal CRLF / CR / LF / TAB / SP → one SP (#x20);
 *   - character references → the referenced code point (UTF-8), NOT
 *     whitespace-normalized (§3.3.3: &#x9; survives as TAB);
 *   - predefined entity references → their character;
 *   - internal-subset general entities with a literal value → their
 *     normalized replacement text (recursive, depth-capped);
 *   - anything else (opaque entity, syntax already checked upstream) is
 *     copied through verbatim.
 * Returns 1, or 0 on allocation failure (or a malformed reference the
 * upstream scan would already have reported). */
static int swf_norm_into(SwfCtx* c, SwfBuf* out, const char* v, size_t vl,
                         int depth) {
    size_t i = 0;
    while (i < vl) {
        unsigned char ch = (unsigned char)v[i];
        if (ch == '\r') {
            i += (i + 1 < vl && v[i + 1] == '\n') ? 2 : 1;
            if (!swf_buf_putc(out, ' ')) return 0;
            continue;
        }
        if (ch == '\n' || ch == '\t' || ch == ' ') {
            if (!swf_buf_putc(out, ' ')) return 0;
            i++;
            continue;
        }
        /* XML 1.1 §2.11: literal NEL (U+0085, C2 85) and LS (U+2028,
         * E2 80 A8) are line ends → #xA before parsing → SP in §3.3.3
         * attribute-value normalization. Character references to them
         * are not line ends and survive as their code point. */
        if (c->xml11 && (unsigned char)ch == 0xC2 && i + 1 < vl &&
            (unsigned char)v[i + 1] == 0x85) {
            if (!swf_buf_putc(out, ' ')) return 0;
            i += 2;
            continue;
        }
        if (c->xml11 && (unsigned char)ch == 0xE2 && i + 2 < vl &&
            (unsigned char)v[i + 1] == 0x80 && (unsigned char)v[i + 2] == 0xA8) {
            if (!swf_buf_putc(out, ' ')) return 0;
            i += 3;
            continue;
        }
        if (ch != '&') {
            if (!swf_buf_putc(out, (char)ch)) return 0;
            i++;
            continue;
        }
        size_t j = i + 1;
        if (j < vl && v[j] == '#') {
            j++;
            int hex = j < vl && v[j] == 'x';
            if (hex) j++;
            uint32_t cp = 0;
            while (j < vl && v[j] != ';') {
                int d = swf_digit(v[j], hex);
                if (d < 0) return 0;
                if (cp <= 0x10FFFFu) cp = cp * (hex ? 16u : 10u) + (uint32_t)d;
                j++;
            }
            if (j >= vl) return 0;
            j++;
            unsigned char enc[4];
            int n = swf_encode_utf8(cp, enc);
            if (n <= 0) return 0;
            if (!swf_buf_put(out, (const char*)enc, (size_t)n)) return 0;
            i = j;
            continue;
        }
        size_t ns = j;
        while (j < vl && v[j] != ';') j++;
        if (j >= vl || j == ns) return 0;
        const char* nm = v + ns;
        size_t nl = j - ns;
        char rep = 0;
        int predefined = 1;
        if (swf_span_is(nm, nl, "amp")) rep = '&';
        else if (swf_span_is(nm, nl, "lt")) rep = '<';
        else if (swf_span_is(nm, nl, "gt")) rep = '>';
        else if (swf_span_is(nm, nl, "quot")) rep = '"';
        else if (swf_span_is(nm, nl, "apos")) rep = '\'';
        else predefined = 0;
        if (predefined) {
            if (!swf_buf_putc(out, rep)) return 0;
            i = j + 1;
            continue;
        }
        int expanded = 0;
        if (depth < 4) {
            for (size_t k = 0; k < c->ent_n; k++) {
                SwfEnt* e = &c->ents[k];
                if (!e->has_val) continue;
                if (swf_span_eq(nm, nl, c->s + e->name.off, e->name.len)) {
                    if (!swf_norm_into(c, out, c->s + e->val.off, e->val.len,
                                       depth + 1))
                        return 0;
                    expanded = 1;
                    break;
                }
            }
        }
        if (!expanded) {
            if (!swf_buf_put(out, v + i, j + 1 - i)) return 0;
        }
        i = j + 1;
    }
    return 1;
}

/* Attribute-value-normalize v[0..vl) and return the bytes. Fast path:
 * nothing to normalize → the original span (zero copy). Otherwise the
 * arena owns the normalized copy until ctx free. NULL on OOM. */
static const char* swf_norm_value(SwfCtx* c, const char* v, size_t vl,
                                  size_t* out_len) {
    int needs = 0;
    for (size_t i = 0; i < vl; i++) {
        char ch = v[i];
        if (ch == '&' || ch == '\r' || ch == '\n' || ch == '\t') {
            needs = 1;
            break;
        }
        /* XML 1.1 line ends NEL / LS normalize to SP (§2.11 + §3.3.3). */
        if (c->xml11 &&
            (((unsigned char)ch == 0xC2 && i + 1 < vl &&
              (unsigned char)v[i + 1] == 0x85) ||
             ((unsigned char)ch == 0xE2 && i + 2 < vl &&
              (unsigned char)v[i + 1] == 0x80 &&
              (unsigned char)v[i + 2] == 0xA8))) {
            needs = 1;
            break;
        }
    }
    if (!needs) {
        *out_len = vl;
        return v;
    }
    SwfBuf b;
    memset(&b, 0, sizeof b);
    if (!swf_norm_into(c, &b, v, vl, 0)) {
        free(b.p);
        return NULL;
    }
    char* owned = swf_arena_alloc(c, b.n ? b.n : 1);
    if (!owned) {
        free(b.p);
        return NULL;
    }
    if (b.n) memcpy(owned, b.p, b.n);
    *out_len = b.n;
    free(b.p);
    return owned;
}

/* ---------------------------------------------------------------------- */
/* §2.2 character pass over the whole input                                */
/* ---------------------------------------------------------------------- */

static int swf_check_chars(const char* xml, size_t len, int utf8, int xml11) {
    size_t i = 0;
    char msg[128];
    while (i < len) {
        unsigned char b = (unsigned char)xml[i];
        if (b < 0x80) {
            if (b < 0x20 && b != 0x09 && b != 0x0A && b != 0x0D) {
                if (xml11 && b != 0) {
                    snprintf(msg, sizeof msg,
                             "restricted XML 1.1 character U+%04X must be a "
                             "character reference",
                             (unsigned)b);
                } else {
                    snprintf(msg, sizeof msg, "invalid XML character U+%04X",
                             (unsigned)b);
                }
                leptris_set_parse_error_at(xml, len, i, msg);
                return 0;
            }
            /* U+007F DEL is a restricted character in XML 1.1. */
            if (xml11 && swf_is_xml11_restricted((uint32_t)b)) {
                snprintf(msg, sizeof msg,
                         "restricted XML 1.1 character U+%04X must be a "
                         "character reference",
                         (unsigned)b);
                leptris_set_parse_error_at(xml, len, i, msg);
                return 0;
            }
            i++;
            continue;
        }
        if (!utf8) {
            i++;
            continue;
        }
        uint32_t cp;
        int n = swf_decode_utf8((const unsigned char*)xml + i, len - i, &cp);
        if (n == 0) {
            leptris_set_parse_error_at(xml, len, i,
                                       "invalid UTF-8 byte sequence");
            return 0;
        }
        if (!(xml11 ? swf_is_xml11_char(cp) : swf_is_xml_char(cp))) {
            snprintf(msg, sizeof msg, "invalid XML character U+%04X",
                     (unsigned)cp);
            leptris_set_parse_error_at(xml, len, i, msg);
            return 0;
        }
        if (xml11 && swf_is_xml11_restricted(cp)) {
            snprintf(msg, sizeof msg,
                     "restricted XML 1.1 character U+%04X must be a "
                     "character reference",
                     (unsigned)cp);
            leptris_set_parse_error_at(xml, len, i, msg);
            return 0;
        }
        i += (size_t)n;
    }
    return 1;
}

/* ---------------------------------------------------------------------- */
/* References: XML 1.0 §4.1 CharRef / EntityRef targets                    */
/* ---------------------------------------------------------------------- */

/* Check the reference starting at s[off] == '&'. Returns 1 and sets
 * *next past ';', 0 when malformed (defer to parser), -1 when invalid
 * (error channel set). */
static int swf_ref_check(SwfCtx* c, size_t off, size_t* next) {
    const char* s = c->s;
    size_t len = c->len;
    size_t i = off + 1;
    if (i >= len) return 0;
    if (s[i] == '#') {
        i++;
        int hex = 0;
        if (i < len && s[i] == 'x') {
            hex = 1;
            i++;
        }
        size_t ds = i;
        uint32_t v = 0;
        int overflow = 0;
        while (i < len && s[i] != ';') {
            int d = swf_digit(s[i], hex);
            if (d < 0) return 0;
            if (v > 0x10FFFFu) {
                overflow = 1;
            } else {
                v = v * (hex ? 16u : 10u) + (uint32_t)d;
                if (v > 0x10FFFFu) overflow = 1;
            }
            i++;
        }
        if (i >= len || i == ds) return 0;
        i++;
        if (overflow ||
            !(c->xml11 ? swf_is_xml11_char(v) : swf_is_xml_char(v))) {
            char msg[96];
            if (overflow)
                snprintf(msg, sizeof msg,
                         "character reference to an out-of-range code point");
            else
                snprintf(msg, sizeof msg,
                         "character reference to an illegal XML character "
                         "U+%04X",
                         (unsigned)v);
            swf_err(c, off, msg);
            return -1;
        }
        *next = i;
        return 1;
    }
    /* EntityRef: Name ';' */
    size_t ns = i;
    while (i < len && s[i] != ';') {
        unsigned char b = (unsigned char)s[i];
        if (b <= 0x20 || b == '<' || b == '&' || b == '>' || b == '=' ||
            b == '/' || b == '"' || b == '\'')
            return 0;
        i++;
    }
    if (i >= len || i == ns) return 0;
    size_t nlen = i - ns;
    i++;
    const char* nm = s + ns;
    if (swf_span_is(nm, nlen, "amp") || swf_span_is(nm, nlen, "lt") ||
        swf_span_is(nm, nlen, "gt") || swf_span_is(nm, nlen, "quot") ||
        swf_span_is(nm, nlen, "apos")) {
        *next = i;
        return 1;
    }
    if (c->has_external_subset || c->lenient_entities) {
        *next = i;
        return 1;
    }
    for (size_t k = 0; k < c->ent_n; k++) {
        if (swf_span_eq(nm, nlen, s + c->ents[k].name.off,
                        c->ents[k].name.len)) {
            *next = i;
            return 1;
        }
    }
    {
        char msg[128];
        snprintf(msg, sizeof msg,
                 "entity reference to undeclared entity '%.*s'",
                 (int)(nlen > 48 ? 48 : nlen), nm);
        swf_err(c, off, msg);
        return -1;
    }
}

/* ---------------------------------------------------------------------- */
/* DOCTYPE: extent + declared general entity names                         */
/* ---------------------------------------------------------------------- */

static int swf_doctype_scan(SwfCtx* c, size_t off, size_t* next) {
    const char* s = c->s;
    size_t len = c->len;
    size_t i = off + 9; /* past "<!DOCTYPE" */
    int in_subset = 0;
    while (i < len) {
        char ch = s[i];
        if (ch == '"' || ch == '\'') {
            char q = ch;
            i++;
            while (i < len && s[i] != q) i++;
            if (i >= len) return 0;
            i++;
            continue;
        }
        if (ch == '<' && i + 4 <= len && memcmp(s + i, "<!--", 4) == 0) {
            i += 4;
            while (i + 3 <= len && memcmp(s + i, "-->", 3) != 0) i++;
            if (i + 3 > len) return 0;
            i += 3;
            continue;
        }
        if (ch == '<' && i + 2 <= len && s[i + 1] == '?') {
            i += 2;
            while (i + 2 <= len &&
                   !(s[i] == '?' && s[i + 1] == '>'))
                i++;
            if (i + 2 > len) return 0;
            i += 2;
            continue;
        }
        if (!in_subset) {
            if (ch == '[') {
                in_subset = 1;
                i++;
                continue;
            }
            if (ch == '>') {
                *next = i + 1;
                return 1;
            }
            if (i + 6 <= len &&
                (memcmp(s + i, "SYSTEM", 6) == 0 ||
                 memcmp(s + i, "PUBLIC", 6) == 0) &&
                (i == off + 9 || swf_is_ws(s[i - 1])) &&
                (i + 6 == len || swf_is_ws(s[i + 6]) || s[i + 6] == '"' ||
                 s[i + 6] == '\'')) {
                c->has_external_subset = 1;
                i += 6;
                continue;
            }
            i++;
            continue;
        }
        /* Inside the internal subset. */
        if (ch == ']') {
            in_subset = 0;
            i++;
            continue;
        }
        if (ch == '%') {
            /* Parameter entity reference/declaration: the internal subset
             * is no longer statically enumerable. */
            c->lenient_entities = 1;
            i++;
            continue;
        }
        if (ch == '<' && i + 8 <= len && memcmp(s + i, "<!ENTITY", 8) == 0 &&
            (i + 8 == len || swf_is_ws(s[i + 8]) || s[i + 8] == '%')) {
            size_t j = i + 8;
            while (j < len && swf_is_ws(s[j])) j++;
            if (j < len && s[j] == '%') {
                c->lenient_entities = 1;
                i = j + 1;
                continue;
            }
            size_t ns = j;
            while (j < len && !swf_is_ws(s[j]) && s[j] != '>') j++;
            if (j > ns) {
                /* Literal replacement text (EntityValue in quotes) when
                 * the declaration has one; SYSTEM/PUBLIC entities keep
                 * has_val = 0 and are not expanded by normalization. */
                size_t vs = 0, vl = 0;
                int has_val = 0;
                size_t k = j;
                while (k < len && swf_is_ws(s[k])) k++;
                if (k < len && (s[k] == '"' || s[k] == '\'')) {
                    char q = s[k++];
                    size_t v0 = k;
                    while (k < len && s[k] != q) k++;
                    if (k < len) {
                        vs = v0;
                        vl = k - v0;
                        has_val = 1;
                    }
                }
                if (!swf_grow((void**)&c->ents, &c->ent_cap, c->ent_n + 1,
                              sizeof(SwfEnt)))
                    return 0;
                c->ents[c->ent_n].name.off = ns;
                c->ents[c->ent_n].name.len = j - ns;
                c->ents[c->ent_n].val.off = vs;
                c->ents[c->ent_n].val.len = vl;
                c->ents[c->ent_n].has_val = has_val;
                c->ent_n++;
            }
            i = j;
            continue;
        }
        i++;
    }
    return 0;
}

/* ---------------------------------------------------------------------- */
/* Namespace binding stack                                                 */
/* ---------------------------------------------------------------------- */

static int swf_push_bind(SwfCtx* c, const char* pfx, size_t pfx_len,
                         const char* uri, size_t uri_len) {
    if (!swf_grow((void**)&c->binds, &c->bind_cap, c->bind_n + 1,
                  sizeof(SwfBind)))
        return 0;
    SwfBind* b = &c->binds[c->bind_n++];
    b->pfx = pfx;
    b->pfx_len = pfx_len;
    b->uri = uri;
    b->uri_len = uri_len;
    return 1;
}

static SwfBind* swf_bind_find(SwfCtx* c, const char* pfx, size_t plen) {
    for (size_t k = c->bind_n; k-- > 0;) {
        SwfBind* b = &c->binds[k];
        if (b->pfx_len == plen &&
            (plen == 0 || memcmp(b->pfx, pfx, plen) == 0))
            return b;
    }
    return NULL;
}

static void swf_pop_frame(SwfCtx* c) {
    if (c->frame_n == 0) return;
    size_t start = c->frames[--c->frame_n];
    if (c->bind_n > start) c->bind_n = start;
}

/* ---------------------------------------------------------------------- */
/* Expanded-name hashing                                                   */
/* ---------------------------------------------------------------------- */

static unsigned long long swf_hash(const char* uri, size_t ulen,
                                   const char* local, size_t llen) {
    unsigned long long h = 1469598103934665603ULL;
    for (size_t i = 0; i < ulen; i++) {
        h ^= (unsigned char)uri[i];
        h *= 1099511628211ULL;
    }
    h ^= 0xFFu;
    h *= 1099511628211ULL;
    for (size_t i = 0; i < llen; i++) {
        h ^= (unsigned char)local[i];
        h *= 1099511628211ULL;
    }
    return h;
}

static int swf_uri_eq(const SwfAttr* a, const SwfAttr* b) {
    if (a->uri_len != b->uri_len) return 0;
    if (a->uri_len == 0) return 1;
    return memcmp(a->uri, b->uri, a->uri_len) == 0;
}

/* ---------------------------------------------------------------------- */
/* Start tag: QName checks, namespace declarations, prefix resolution,     */
/* duplicate expanded-name attributes                                      */
/* ---------------------------------------------------------------------- */

/* Returns 1 with *next past '>', 0 when deferring to the parser, -1
 * after setting the error channel. */
static int swf_scan_start_tag(SwfCtx* c, size_t lt, size_t* next) {
    const char* s = c->s;
    size_t len = c->len;
    size_t i = lt + 1;
    size_t ename_off = i;
    while (i < len && !swf_is_ws(s[i]) && s[i] != '/' && s[i] != '>') i++;
    size_t ename_len = i - ename_off;
    if (ename_len == 0) return 0;
    if (!swf_qname_ok(s + ename_off, ename_len, c->utf8)) {
        char msg[160];
        snprintf(msg, sizeof msg, "element name '%.*s' is not a valid QName",
                 (int)(ename_len > 64 ? 64 : ename_len), s + ename_off);
        swf_err(c, ename_off, msg);
        return -1;
    }

    c->attr_n = 0;
    int self_close = 0;
    for (;;) {
        while (i < len && swf_is_ws(s[i])) i++;
        if (i >= len) return 0;
        if (s[i] == '>') {
            i++;
            break;
        }
        if (s[i] == '/' && i + 1 < len && s[i + 1] == '>') {
            i += 2;
            self_close = 1;
            break;
        }
        if (s[i] == '/') return 0;
        size_t an = i;
        while (i < len && !swf_is_ws(s[i]) && s[i] != '=' && s[i] != '>' &&
               s[i] != '/')
            i++;
        size_t alen = i - an;
        if (alen == 0) return 0;
        if (!swf_qname_ok(s + an, alen, c->utf8)) {
            char msg[160];
            snprintf(msg, sizeof msg,
                     "attribute name '%.*s' is not a valid QName",
                     (int)(alen > 64 ? 64 : alen), s + an);
            swf_err(c, an, msg);
            return -1;
        }
        while (i < len && swf_is_ws(s[i])) i++;
        if (i >= len || s[i] != '=') return 0;
        i++;
        while (i < len && swf_is_ws(s[i])) i++;
        if (i >= len || (s[i] != '"' && s[i] != '\'')) return 0;
        char q = s[i++];
        size_t vs = i;
        int badlt = 0;
        while (i < len && s[i] != q) {
            if (s[i] == '&') {
                size_t nxt;
                int r = swf_ref_check(c, i, &nxt);
                if (r < 0) return -1;
                if (r == 0) return 0;
                i = nxt;
                continue;
            }
            if (s[i] == '<') badlt = 1;
            i++;
        }
        if (i >= len) return 0;
        size_t vlen = i - vs;
        i++;
        if (badlt) return 0; /* literal '<' in a value: parser reports */
        if (!swf_grow((void**)&c->attrs, &c->attr_cap, c->attr_n + 1,
                      sizeof(SwfAttr)))
            return 0;
        SwfAttr* a = &c->attrs[c->attr_n++];
        memset(a, 0, sizeof *a);
        a->name_off = an;
        a->name_len = alen;
        a->val_off = vs;
        a->val_len = vlen;
    }

    /* Open the element's namespace frame before processing its own
     * declarations (a declaration applies to the element carrying it). */
    if (!swf_grow((void**)&c->frames, &c->frame_cap, c->frame_n + 1,
                  sizeof(size_t)))
        return 0;
    c->frames[c->frame_n++] = c->bind_n;

    /* Pass 1: namespace declarations. Values are attribute-value-
     * normalized (character references, predefined/internal entities,
     * literal whitespace) before every reserved-URI test and before the
     * binding is recorded, so xmlns:p="urn:x" and xmlns:q="&#117;rn:x"
     * bind the same namespace. */
    for (size_t k = 0; k < c->attr_n; k++) {
        SwfAttr* a = &c->attrs[k];
        const char* an = s + a->name_off;
        size_t alen = a->name_len;
        const char* v = s + a->val_off;
        size_t vl = a->val_len;
        if (swf_span_is(an, alen, "xmlns")) {
            a->is_ns = 1;
            size_t nl = 0;
            const char* nv = swf_norm_value(c, v, vl, &nl);
            if (!nv) return 0;
            if (swf_span_is(nv, nl, SWF_XML_NS)) {
                swf_err(c, a->name_off,
                        "the default namespace cannot be the XML namespace "
                        "URI");
                return -1;
            }
            if (swf_span_is(nv, nl, SWF_XMLNS_NS)) {
                swf_err(c, a->name_off,
                        "the default namespace cannot be the xmlns namespace "
                        "URI");
                return -1;
            }
            if (!swf_push_bind(c, an, 0, nv, nl)) return 0;
            continue;
        }
        if (alen > 6 && memcmp(an, "xmlns:", 6) == 0) {
            const char* pn = an + 6;
            size_t pl = alen - 6;
            a->is_ns = 1;
            size_t nl = 0;
            const char* nv = swf_norm_value(c, v, vl, &nl);
            if (!nv) return 0;
            if (swf_span_is(pn, pl, "xmlns")) {
                swf_err(c, a->name_off, "the xmlns prefix cannot be declared");
                return -1;
            }
            if (swf_span_is(pn, pl, "xml")) {
                if (!swf_span_is(nv, nl, SWF_XML_NS)) {
                    swf_err(c, a->name_off,
                            "the xml prefix can only be bound to the XML "
                            "namespace URI");
                    return -1;
                }
            } else {
                if (nl == 0) {
                    /* Namespaces in XML 1.1 §3: xmlns:p="" undeclares the
                     * prefix for the subtree carrying the declaration
                     * (shadowing any outer binding, so a QName using p
                     * here or below is an unbound-prefix error). Under
                     * XML 1.0 an empty value for a prefixed declaration
                     * is forbidden. */
                    if (!c->xml11) {
                        swf_err(c, a->name_off,
                                "a namespace prefix cannot be bound to the "
                                "empty URI");
                        return -1;
                    }
                }
                if (swf_span_is(nv, nl, SWF_XML_NS)) {
                    swf_err(c, a->name_off,
                            "the XML namespace URI can only be bound to the "
                            "xml prefix");
                    return -1;
                }
                if (swf_span_is(nv, nl, SWF_XMLNS_NS)) {
                    swf_err(c, a->name_off,
                            "the xmlns namespace URI cannot be bound");
                    return -1;
                }
            }
            if (!swf_push_bind(c, pn, pl, nv, nl)) return 0;
        }
    }

    /* Pass 2: resolve attribute expanded names against the scope. */
    size_t nreal = 0;
    for (size_t k = 0; k < c->attr_n; k++) {
        SwfAttr* a = &c->attrs[k];
        if (a->is_ns) continue;
        const char* an = s + a->name_off;
        size_t alen = a->name_len;
        const char* colon = NULL;
        for (size_t j = 0; j < alen; j++)
            if (an[j] == ':') {
                colon = an + j;
                break;
            }
        if (colon) {
            size_t pl = (size_t)(colon - an);
            if (swf_span_is(an, pl, "xmlns")) {
                swf_err(c, a->name_off,
                        "the xmlns prefix cannot be used as an attribute "
                        "prefix");
                return -1;
            }
            if (swf_span_is(an, pl, "xml")) {
                a->uri = SWF_XML_NS;
                a->uri_len = sizeof(SWF_XML_NS) - 1;
            } else {
                SwfBind* b = swf_bind_find(c, an, pl);
                /* An empty binding is an XML 1.1 prefix undeclaration
                 * (xmlns:p=""): the prefix is unbound, not bound to "". */
                if (!b || b->uri_len == 0) {
                    char msg[128];
                    snprintf(msg, sizeof msg,
                             "unbound namespace prefix '%.*s' on attribute",
                             (int)(pl > 48 ? 48 : pl), an);
                    swf_err(c, a->name_off, msg);
                    return -1;
                }
                a->uri = b->uri;
                a->uri_len = b->uri_len;
            }
            a->local = colon + 1;
            a->local_len = alen - pl - 1;
        } else {
            /* Unprefixed attributes carry no namespace (default xmlns
             * does not apply to attributes). */
            a->uri = NULL;
            a->uri_len = 0;
            a->local = an;
            a->local_len = alen;
        }
        nreal++;
    }

    /* Pass 3: duplicate expanded-name attributes (Namespaces §6.3). */
    if (nreal > 1) {
        size_t cap = 16;
        while (cap < nreal * 2 && cap <= (size_t)-1 / 2) cap *= 2;
        if (cap > c->ht_cap) {
            free(c->ht);
            c->ht = (size_t*)calloc(cap, sizeof(size_t));
            if (!c->ht) {
                c->ht_cap = 0;
                return 0;
            }
            c->ht_cap = cap;
        } else {
            memset(c->ht, 0, cap * sizeof(size_t));
        }
        for (size_t k = 0; k < c->attr_n; k++) {
            SwfAttr* a = &c->attrs[k];
            if (a->is_ns) continue;
            unsigned long long h =
                swf_hash(a->uri, a->uri_len, a->local, a->local_len);
            size_t slot = (size_t)h & (cap - 1);
            for (;;) {
                size_t e = c->ht[slot];
                if (e == 0) {
                    c->ht[slot] = k + 1;
                    break;
                }
                SwfAttr* b = &c->attrs[e - 1];
                if (swf_uri_eq(a, b) && a->local_len == b->local_len &&
                    swf_span_eq(a->local, a->local_len, b->local,
                                b->local_len)) {
                    char msg[192];
                    snprintf(msg, sizeof msg,
                             "duplicate attribute: expanded name collides "
                             "with '%.*s'",
                             (int)(b->name_len > 48 ? 48 : b->name_len),
                             s + b->name_off);
                    swf_err(c, a->name_off, msg);
                    return -1;
                }
                slot = (slot + 1) & (cap - 1);
            }
        }
    }

    /* Element prefix: xmlns is reserved, every other prefix must be
     * bound (xml is implicitly bound to the XML namespace). */
    {
        const char* en = s + ename_off;
        const char* colon = NULL;
        for (size_t j = 0; j < ename_len; j++)
            if (en[j] == ':') {
                colon = en + j;
                break;
            }
        if (colon) {
            size_t pl = (size_t)(colon - en);
            if (swf_span_is(en, pl, "xmlns")) {
                swf_err(c, ename_off,
                        "the xmlns prefix cannot be used on an element");
                return -1;
            }
            if (!swf_span_is(en, pl, "xml")) {
                SwfBind* b = swf_bind_find(c, en, pl);
                /* Empty binding = XML 1.1 prefix undeclaration: unbound. */
                if (!b || b->uri_len == 0) {
                    char msg[128];
                    snprintf(msg, sizeof msg,
                             "unbound namespace prefix '%.*s' on element",
                             (int)(pl > 48 ? 48 : pl), en);
                    swf_err(c, ename_off, msg);
                    return -1;
                }
            }
        }
    }

    if (!swf_grow((void**)&c->elems, &c->elem_cap, c->elem_n + 1,
                  sizeof(SwfSpan)))
        return 0;
    c->elems[c->elem_n].off = ename_off;
    c->elems[c->elem_n].len = ename_len;
    c->elem_n++;
    if (self_close) {
        c->elem_n--;
        swf_pop_frame(c);
    }
    *next = i;
    return 1;
}

/* ---------------------------------------------------------------------- */
/* Document scan                                                           */
/* ---------------------------------------------------------------------- */

/* Returns 1 (valid / deferred to the parser), 0 (invalid, error set). */
static int swf_scan(SwfCtx* c) {
    const char* s = c->s;
    size_t len = c->len;
    size_t i = 0;
    while (i < len) {
        if (s[i] != '<') {
            if (s[i] == '&') {
                size_t nxt;
                int r = swf_ref_check(c, i, &nxt);
                if (r < 0) return 0;
                if (r == 0) return 1;
                i = nxt;
                continue;
            }
            i++;
            continue;
        }
        if (i + 1 >= len) return 1;
        char c1 = s[i + 1];
        if (c1 == '!') {
            if (i + 4 <= len && memcmp(s + i, "<!--", 4) == 0) {
                size_t end = swf_find_seq(s, len, i + 4, "-->", 3);
                if (end == SWF_NONE) return 1;
                i = end + 3;
                continue;
            }
            if (i + 9 <= len && memcmp(s + i, "<![CDATA[", 9) == 0) {
                size_t end = swf_find_seq(s, len, i + 9, "]]>", 3);
                if (end == SWF_NONE) return 1;
                i = end + 3;
                continue;
            }
            if (i + 9 <= len && memcmp(s + i, "<!DOCTYPE", 9) == 0) {
                size_t nxt;
                int r = swf_doctype_scan(c, i, &nxt);
                if (r < 0) return 0;
                if (r == 0) return 1;
                i = nxt;
                continue;
            }
            return 1; /* other markup declaration: parser reports */
        }
        if (c1 == '?') {
            size_t end = swf_find_seq(s, len, i + 2, "?>", 2);
            if (end == SWF_NONE) return 1;
            i = end + 2;
            continue;
        }
        if (c1 == '/') {
            size_t j = i + 2;
            size_t ns = j;
            while (j < len && !swf_is_ws(s[j]) && s[j] != '>') j++;
            if (j == ns || c->elem_n == 0) return 1;
            SwfSpan top = c->elems[c->elem_n - 1];
            if (!swf_span_eq(s + ns, j - ns, s + top.off, top.len)) return 1;
            c->elem_n--;
            swf_pop_frame(c);
            while (j < len && s[j] != '>') j++;
            if (j >= len) return 1;
            i = j + 1;
            continue;
        }
        if (swf_is_ws(c1) || c1 == '>' || c1 == '=') return 1;
        {
            size_t nxt;
            int r = swf_scan_start_tag(c, i, &nxt);
            if (r < 0) return 0;
            if (r == 0) return 1;
            i = nxt;
        }
    }
    return 1;
}

/* XML 1.1 when the XML declaration's VersionInfo is exactly "1.1".
 * The declaration must open the document (after an optional UTF-8 BOM);
 * malformed declarations fall through to the parser proper's diagnostic
 * and are judged by the XML 1.0 rules here. */
static int swf_doc_is_xml11(const char* s, size_t len) {
    size_t i = 0;
    if (len >= 3 && (unsigned char)s[0] == 0xEF &&
        (unsigned char)s[1] == 0xBB && (unsigned char)s[2] == 0xBF)
        i = 3;
    if (len - i < 8 || memcmp(s + i, "<?xml", 5) != 0) return 0;
    if (!swf_is_ws(s[i + 5])) return 0;
    size_t end = swf_find_seq(s, len, i + 5, "?>", 2);
    if (end == SWF_NONE || end - i > 512) return 0;
    size_t j = i + 5;
    while (j < end) {
        while (j < end && swf_is_ws(s[j])) j++;
        size_t ns = j;
        while (j < end && ((s[j] >= 'a' && s[j] <= 'z') ||
                           (s[j] >= 'A' && s[j] <= 'Z')))
            j++;
        size_t nl = j - ns;
        while (j < end && swf_is_ws(s[j])) j++;
        if (j >= end || s[j] != '=') return 0;
        j++;
        while (j < end && swf_is_ws(s[j])) j++;
        if (j >= end || (s[j] != '"' && s[j] != '\'')) return 0;
        char q = s[j++];
        size_t vs = j;
        while (j < end && s[j] != q) j++;
        if (j >= end) return 0;
        size_t vl = j - vs;
        j++;
        if (nl == 7 && memcmp(s + ns, "version", 7) == 0)
            return vl == 3 && memcmp(s + vs, "1.1", 3) == 0;
        if (nl == 0) return 0;
    }
    return 0;
}

int leptris_strict_wf_validate(const char* xml, size_t len, int utf8_input) {
    if (!xml || len == 0) return 1;
    SwfCtx c;
    memset(&c, 0, sizeof c);
    c.s = xml;
    c.len = len;
    c.utf8 = utf8_input;
    c.xml11 = swf_doc_is_xml11(xml, len);
    if (!swf_check_chars(xml, len, utf8_input, c.xml11)) {
        swf_ctx_free(&c);
        return 0;
    }
    int ok = swf_scan(&c);
    swf_ctx_free(&c);
    return ok;
}
