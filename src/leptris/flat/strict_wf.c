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
 * PI / CDATA / DOCTYPE, mismatched tags, other malformed references)
 * STOP the pass and defer to the parser proper, whose diagnostics win.
 * The pass only ever reports the violations listed above.
 *
 * Slice-3 scope (leptris#2607): XML 1.1 prefix undeclaration and XML 1.1
 * NEL/LS line-end normalization in namespace/attribute values.
 *
 * Slice-4 scope (leptris#2607): DTD/entity well-formedness constraints
 * (XML 1.0 §2.8, §3.1, §4.1, §4.2.2, §4.5, §4.6):
 *
 *   - WFC: Entity Declared (§4.1): with standalone="yes" an entity
 *     reference must be declared in the internal subset even when an
 *     external subset is named; an ATTLIST default value must not
 *     reference a general entity declared only later (or undeclared in
 *     a self-contained document); entity values in a self-contained
 *     internal subset may not reference undeclared entities; a
 *     parameter entity reference must name a parameter entity declared
 *     earlier (when no external subset can supply it);
 *   - WFC: Parsed Entity (§4.1): an entity reference (content,
 *     attribute value, ATTLIST default, entity value, directly or
 *     indirectly through replacement text) must not name an unparsed
 *     (NDATA) entity;
 *   - WFC: No External Entity References (§3.1): attribute values
 *     (start tags and ATTLIST defaults) must not contain direct or
 *     indirect entity references to external entities;
 *   - WFC: No < in Attribute Values (§3.1): the replacement text of an
 *     entity referred to directly or indirectly in an attribute value
 *     must not contain '<' (character references in the entity value
 *     are decoded first: `&#60;` yields `<`, while `&#38;#60;` yields
 *     the five characters `&#60;`, which are allowed);
 *   - WFC: No Recursion (§4.1): direct/indirect recursive general
 *     entities (declaration-time graph, including references formed by
 *     character references in entity values) are rejected;
 *   - §4.6 Predefined Entities: redeclaring amp/lt/gt/apos/quot must
 *     use the prescribed replacement text (lt/amp a character
 *     reference to the character; gt/apos/quot the character or a
 *     character reference to it);
 *   - §2.8 doctypedecl placement: at most one DOCTYPE, before the root
 *     element.
 *
 * Slice-5 scope (leptris#2607): entity replacement text and DTD literals:
 *
 *   - internal general entities referenced in content are validated as
 *     content in the namespace scope of the reference point (outer
 *     bindings inherited, declarations inside the replacement scoped to
 *     it, nested entities expanded recursively, character-reference-
 *     composed markup included): QName lexical rules, unbound prefixes,
 *     reserved xml/xmlns declarations, XML 1.1 prefix undeclaration, and
 *     duplicate expanded-name attributes all apply; unused entity
 *     declarations are not validated;
 *   - WFC: Legal Character (§4.1) for character references formed in
 *     decoded replacement text (used in content or attribute values) and
 *     in EntityValue / ATTLIST default literals (general, parameter, and
 *     duplicate declarations); malformed references and non-Name entity
 *     references in replacement text are rejected; an uppercase `X`
 *     hexadecimal prefix is rejected in every reference context; XML 1.1
 *     restricted characters remain legal character-reference targets,
 *     including inside DTD literals (the parser's DTD syntax reference
 *     checks now honor version="1.1");
 *   - namespace declaration attribute-value normalization follows
 *     §3.3.3 recursively through decoded entity replacement text
 *     (nested and character-reference-composed entity references,
 *     literal vs reference whitespace, XML 1.1 literal NEL/LS vs
 *     character references to them);
 *   - WFC: No External Entity References and No < in Attribute Values
 *     also apply to attribute values in replacement markup.
 *
 * Validity constraints stay with the DTD validator and are NOT
 * enforced here: root element type matching the DOCTYPE name, NDATA
 * notation declaration, NOTATION attribute value membership.
 *
 * External-subset/PE expansion and XML 1.1 line-end normalization in
 * document text and DTD literals stay with the parser proper and the
 * DTD subsystem. */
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

/* Internal-subset general/parameter entity declaration: name span,
 * literal value span (has_val == 1 for an EntityValue literal; 0 for
 * SYSTEM/PUBLIC or external entities), NDATA flag (unparsed), and the
 * declaration sequence number used for ordering rules. */
typedef struct {
    SwfSpan name;
    SwfSpan val;
    size_t decl_off; /* offset of the declared name (error anchor) */
    size_t seq;
    int has_val;
    int is_external;
    int is_unparsed;
    int is_pe;
    int rep_lt; /* derived: decoded replacement text contains '<' */
    int rep_ready;
} SwfEnt;

/* An ATTLIST default AttValue, in declaration order. */
typedef struct {
    SwfSpan val;
    size_t seq;
} SwfDefVal;

/* A parameter-entity reference in the internal subset. */
typedef struct {
    SwfSpan name;
    size_t off;
    size_t seq;
} SwfPeRef;

/* Attribution callback for references found in a literal/replacement
 * text. Returns 1 to continue, 0 to stop after setting the error. */
typedef struct SwfCtx SwfCtx;
typedef int (*SwfRefCb)(SwfCtx* c, const char* name, size_t nlen,
                        size_t off, void* ud);

typedef struct {
    const char* pfx;
    size_t pfx_len; /* 0 = default namespace binding */
    const char* uri;
    size_t uri_len;
} SwfBind;

/* Decoded internal-entity replacement text (cache; freed on ctx free). */
typedef struct {
    char* text;
    size_t len;
    size_t* offs; /* decoded byte index -> source document offset */
    int ready;
} SwfDec;

/* Open-element span on the scanner stack. The name bytes live in the
 * scan buffer that opened the element (the document or a cached decoded
 * entity replacement buffer), both alive until ctx free. */
typedef struct {
    const char* p;
    size_t len;
} SwfElem;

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

struct SwfCtx {
    const char* s;
    size_t len;
    /* Current scan buffer: the document itself, or a decoded internal
     * entity replacement text while validating entity content. cur_map
     * maps current-buffer byte offsets back to document source offsets
     * (NULL when cur == s). */
    const char* cur;
    size_t curlen;
    const size_t* cur_map;
    int in_entity;
    size_t entity_elem_base;
    size_t ent_scan_depth;
    size_t ent_scan_work;
    size_t ent_scan_budget;
    int utf8;
    int xml11; /* XML declaration says version="1.1" */
    int standalone_yes; /* XML declaration says standalone="yes" */
    /* open element names (stack of spans into the current scan buffer) */
    SwfElem* elems;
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
    /* general/parameter entities declared in the internal subset */
    SwfEnt* ents;
    size_t ent_n;
    size_t ent_cap;
    /* ordered ATTLIST defaults and parameter-entity references */
    SwfDefVal* defvals;
    size_t defval_n;
    size_t defval_cap;
    SwfPeRef* perefs;
    size_t peref_n;
    size_t peref_cap;
    size_t decl_seq;
    /* scratch visited map for entity graph walks */
    unsigned char* ent_vis;
    size_t ent_vis_cap;
    /* owned buffers for normalized attribute values (freed on ctx free) */
    char** bufs;
    size_t buf_n;
    size_t buf_cap;
    int has_external_subset;
    int lenient_entities; /* PE reference present: declarations opaque */
    int has_doctype;
    int root_started;
    /* decoded replacement-text cache indexed by entity declaration */
    SwfDec* decs;
    size_t dec_cap;
};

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
    free(c->defvals);
    free(c->perefs);
    free(c->ent_vis);
    for (size_t i = 0; i < c->buf_n; i++) free(c->bufs[i]);
    free(c->bufs);
    for (size_t i = 0; i < c->dec_cap; i++) {
        if (c->decs[i].ready) {
            free(c->decs[i].text);
            free(c->decs[i].offs);
        }
    }
    free(c->decs);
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

static size_t swf_src_off(const SwfCtx* c, size_t off) {
    if (!c->cur_map) return off;
    if (off < c->curlen) return c->cur_map[off];
    return c->curlen ? c->cur_map[c->curlen - 1] : 0;
}

/* Error at an offset into the current scan buffer. */
static int swf_err_cur(SwfCtx* c, size_t off, const char* msg) {
    return swf_err(c, swf_src_off(c, off), msg);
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

/* Entity table helpers (defined below). */
static size_t swf_ent_find(SwfCtx* c, const char* name, size_t nlen,
                           int is_pe);
static const char* swf_ent_decoded(SwfCtx* c, size_t idx, size_t* out_len,
                                   size_t** out_offs);

#define SWF_NORM_MAX 1000000u
#define SWF_NORM_MAX_DEPTH 40

/* Normalize an attribute (or namespace declaration) value into out:
 *   - literal CRLF / CR / LF / TAB / SP → one SP (#x20);
 *   - literal NEL / LS → one SP under XML 1.1 §2.11 (depth 0 only: in
 *     decoded replacement text literal line ends were already turned
 *     into LF, so NEL/LS bytes came from character references and stay);
 *   - character references → the referenced code point (UTF-8), NOT
 *     whitespace-normalized (§3.3.3: &#x9; survives as TAB);
 *   - predefined entity references → their character;
 *   - internal-subset general entities with a literal value → their
 *     decoded replacement text normalized recursively (§3.3.3 step 3:
 *     "for an entity reference, recursively apply step 3 to the
 *     replacement text"); character references formed in that text are
 *     recognized at depth > 0;
 *   - anything else (opaque entity, syntax already checked upstream) is
 *     copied through verbatim.
 * Returns 1, or 0 on allocation failure / malformed reference / size
 * cap (the caller defers to the parser). */
static int swf_norm_into(SwfCtx* c, SwfBuf* out, const char* v, size_t vl,
                         int depth) {
    size_t i = 0;
    while (i < vl) {
        if (out->n > SWF_NORM_MAX) return 0;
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
        if (depth == 0 && c->xml11 && (unsigned char)ch == 0xC2 &&
            i + 1 < vl && (unsigned char)v[i + 1] == 0x85) {
            if (!swf_buf_putc(out, ' ')) return 0;
            i += 2;
            continue;
        }
        if (depth == 0 && c->xml11 && (unsigned char)ch == 0xE2 &&
            i + 2 < vl && (unsigned char)v[i + 1] == 0x80 &&
            (unsigned char)v[i + 2] == 0xA8) {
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
        if (depth < SWF_NORM_MAX_DEPTH) {
            size_t idx = swf_ent_find(c, nm, nl, 0);
            if (idx != SWF_NONE) {
                SwfEnt* e = &c->ents[idx];
                if (e->has_val && !e->is_external && !e->is_unparsed) {
                    size_t dlen = 0;
                    const char* dec = swf_ent_decoded(c, idx, &dlen, NULL);
                    if (!dec) return 0;
                    if (!swf_norm_into(c, out, dec, dlen, depth + 1)) return 0;
                    expanded = 1;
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
/* Entity table helpers                                                    */
/* ---------------------------------------------------------------------- */

static int swf_is_predef(const char* s, size_t len) {
    return swf_span_is(s, len, "amp") || swf_span_is(s, len, "lt") ||
           swf_span_is(s, len, "gt") || swf_span_is(s, len, "apos") ||
           swf_span_is(s, len, "quot");
}

/* First declaration of `name` (general or parameter) — XML 1.0 §4.2:
 * the first declaration encountered is binding. */
static size_t swf_ent_find(SwfCtx* c, const char* name, size_t nlen,
                           int is_pe) {
    for (size_t k = 0; k < c->ent_n; k++) {
        SwfEnt* e = &c->ents[k];
        if (e->is_pe != is_pe) continue;
        if (swf_span_eq(name, nlen, c->s + e->name.off, e->name.len))
            return k;
    }
    return SWF_NONE;
}

static int swf_ent_effective(SwfCtx* c, size_t idx) {
    SwfEnt* e = &c->ents[idx];
    return swf_ent_find(c, c->s + e->name.off, e->name.len, e->is_pe) ==
           idx;
}

/* True when the document's internal subset must be self-sufficient for
 * entity declarations (XML 1.0 §4.1 WFC: Entity Declared): no external
 * subset or PE references, or standalone="yes". PE references keep the
 * declarations opaque regardless (the pass cannot expand PEs). */
static int swf_strict_unknown(SwfCtx* c) {
    return !c->lenient_entities &&
           (!c->has_external_subset || c->standalone_yes);
}

/* Parse a CharRef at v[pos] == '&', v[pos+1] == '#'. Returns 1 with *cp
 * (0xFFFFFFFF on overflow) and *next past ';'; 0 when malformed. */
static int swf_parse_charref(const char* v, size_t vl, size_t pos,
                             uint32_t* cp, size_t* next) {
    size_t i = pos + 2;
    int hex = i < vl && v[i] == 'x';
    if (hex) i++;
    size_t ds = i;
    uint32_t val = 0;
    int overflow = 0;
    while (i < vl && v[i] != ';') {
        int d = swf_digit(v[i], hex);
        if (d < 0) return 0;
        if (val > 0x10FFFFu) {
            overflow = 1;
        } else {
            val = val * (hex ? 16u : 10u) + (uint32_t)d;
            if (val > 0x10FFFFu) overflow = 1;
        }
        i++;
    }
    if (i >= vl || i == ds) return 0;
    *cp = overflow ? 0xFFFFFFFFu : val;
    *next = i + 1;
    return 1;
}

/* True when t[0..tl) is exactly a character reference to `want`. */
static int swf_is_charref_to(const char* t, size_t tl, uint32_t want) {
    uint32_t cp;
    size_t nxt;
    if (tl < 4 || t[0] != '&' || t[1] != '#') return 0;
    if (!swf_parse_charref(t, tl, 0, &cp, &nxt)) return 0;
    return nxt == tl && cp == want;
}

/* Build the decoded replacement text of an internal entity (XML 1.0
 * §4.5): character references are replaced by the referenced character
 * and general entity references are bypassed (left as `&name;`). The
 * parallel offs array maps each decoded byte to its source offset so a
 * reference composed by a character reference (`&#38;foo;` -> `&foo;`)
 * anchors at the `&` of its origin. */
static int swf_rep_decode(SwfCtx* c, const SwfEnt* e, SwfBuf* out,
                          size_t** offs_out) {
    const char* v = c->s + e->val.off;
    size_t vl = e->val.len;
    size_t* offs = NULL;
    size_t offs_cap = 0;
    size_t i = 0;
    while (i < vl) {
        size_t src = e->val.off + i;
        if (v[i] == '&' && i + 1 < vl && v[i + 1] == '#') {
            uint32_t cp;
            size_t nxt;
            if (swf_parse_charref(v, vl, i, &cp, &nxt)) {
                unsigned char enc[4];
                int n = swf_encode_utf8(cp, enc);
                if (n > 0) {
                    for (int k = 0; k < n; k++) {
                        if (!swf_buf_putc(out, (char)enc[k])) goto oom;
                        if (!swf_grow((void**)&offs, &offs_cap, out->n,
                                      sizeof(size_t)))
                            goto oom;
                        offs[out->n - 1] = src;
                    }
                    i = nxt;
                    continue;
                }
            }
        }
        /* XML 1.1 §2.11: literal NEL/LS in the entity value are line
         * ends normalized to LF on input. Character references to them
         * are not line ends and were decoded by the branch above. */
        if (c->xml11 && c->utf8 && (unsigned char)v[i] == 0xC2 &&
            i + 1 < vl && (unsigned char)v[i + 1] == 0x85) {
            if (!swf_buf_putc(out, '\n')) goto oom;
            if (!swf_grow((void**)&offs, &offs_cap, out->n, sizeof(size_t)))
                goto oom;
            offs[out->n - 1] = src;
            i += 2;
            continue;
        }
        if (c->xml11 && c->utf8 && (unsigned char)v[i] == 0xE2 &&
            i + 2 < vl && (unsigned char)v[i + 1] == 0x80 &&
            (unsigned char)v[i + 2] == 0xA8) {
            if (!swf_buf_putc(out, '\n')) goto oom;
            if (!swf_grow((void**)&offs, &offs_cap, out->n, sizeof(size_t)))
                goto oom;
            offs[out->n - 1] = src;
            i += 3;
            continue;
        }
        if (!swf_buf_putc(out, v[i])) goto oom;
        if (!swf_grow((void**)&offs, &offs_cap, out->n, sizeof(size_t)))
            goto oom;
        offs[out->n - 1] = src;
        i++;
    }
    *offs_out = offs;
    return 1;
oom:
    free(offs);
    return 0;
}

/* Lazily decode entity idx's replacement text and cache it (offs maps
 * each decoded byte back to its source offset in the document). Returns
 * the cached text, or NULL on allocation failure. */
static const char* swf_ent_decoded(SwfCtx* c, size_t idx, size_t* out_len,
                                   size_t** out_offs) {
    if (idx >= c->dec_cap) {
        size_t ncap = c->dec_cap ? c->dec_cap : 16;
        while (ncap <= idx && ncap <= (size_t)-1 / 2) ncap *= 2;
        if (ncap <= idx) ncap = idx + 1;
        if (ncap > (size_t)-1 / sizeof(SwfDec)) return NULL;
        SwfDec* nd = (SwfDec*)realloc(c->decs, ncap * sizeof(SwfDec));
        if (!nd) return NULL;
        memset(nd + c->dec_cap, 0, (ncap - c->dec_cap) * sizeof(SwfDec));
        c->decs = nd;
        c->dec_cap = ncap;
    }
    SwfDec* d = &c->decs[idx];
    if (!d->ready) {
        SwfBuf b;
        memset(&b, 0, sizeof b);
        size_t* offs = NULL;
        if (!swf_rep_decode(c, &c->ents[idx], &b, &offs)) {
            free(b.p);
            free(offs);
            return NULL;
        }
        char* text = b.p;
        if (!text) {
            text = (char*)malloc(1);
            if (!text) {
                free(offs);
                return NULL;
            }
            text[0] = '\0';
        }
        d->text = text;
        d->len = b.n;
        d->offs = offs;
        d->ready = 1;
    }
    if (out_len) *out_len = d->len;
    if (out_offs) *out_offs = d->offs;
    return d->text;
}

/* Call cb for every EntityRef token in a raw literal (char references
 * and malformed references skipped). `base` is the source offset of
 * v[0]. Returns the callback's verdict. */
static int swf_raw_refs(const char* v, size_t vl, size_t base,
                        SwfRefCb cb, SwfCtx* c, void* ud) {
    size_t i = 0;
    while (i < vl) {
        if (v[i] != '&') {
            i++;
            continue;
        }
        if (i + 1 < vl && v[i + 1] == '#') {
            uint32_t cp;
            size_t nxt;
            if (swf_parse_charref(v, vl, i, &cp, &nxt)) {
                i = nxt;
                continue;
            }
            i++;
            continue;
        }
        size_t ns = i + 1;
        size_t j = ns;
        while (j < vl) {
            unsigned char b = (unsigned char)v[j];
            if (b == ';') break;
            if (b <= 0x20 || b == '<' || b == '&' || b == '>' || b == '=' ||
                b == '/' || b == '"' || b == '\'')
                break;
            j++;
        }
        if (j < vl && v[j] == ';' && j > ns) {
            int r = cb(c, v + ns, j - ns, base + i, ud);
            if (r <= 0) return r;
            i = j + 1;
            continue;
        }
        i++;
    }
    return 1;
}

/* Call cb for every EntityRef token in a decoded replacement text.
 * Character references in the replacement text stay character data
 * (their result is never re-scanned as a reference or markup). */
static int swf_rep_refs(SwfCtx* c, const char* t, size_t tl,
                        const size_t* offs, SwfRefCb cb, void* ud) {
    size_t i = 0;
    while (i < tl) {
        if (t[i] != '&') {
            i++;
            continue;
        }
        size_t j = i + 1;
        if (j < tl && t[j] == '#') {
            j++;
            if (j < tl && t[j] == 'x') j++;
            while (j < tl && t[j] != ';') j++;
            if (j < tl) j++;
            i = j;
            continue;
        }
        size_t ns = j;
        while (j < tl && t[j] != ';' && t[j] != '&' && t[j] != '<') j++;
        if (j < tl && t[j] == ';' && j > ns) {
            size_t off = offs ? offs[i] : 0;
            int r = cb(c, t + ns, j - ns, off, ud);
            if (r <= 0) return r;
            i = j + 1;
            continue;
        }
        i++;
    }
    return 1;
}

/* Cached `<` test over an internal entity's decoded replacement text. */
static int swf_ent_rep_lt(SwfCtx* c, size_t idx) {
    SwfEnt* e = &c->ents[idx];
    if (e->rep_ready) return e->rep_lt;
    e->rep_lt = 0;
    if (!e->has_val) {
        e->rep_ready = 1;
        return 0;
    }
    SwfBuf b;
    memset(&b, 0, sizeof b);
    size_t* offs = NULL;
    if (swf_rep_decode(c, e, &b, &offs)) {
        for (size_t i = 0; i < b.n; i++)
            if (b.p[i] == '<') {
                e->rep_lt = 1;
                break;
            }
    }
    free(b.p);
    free(offs);
    e->rep_ready = 1;
    return e->rep_lt;
}

/* ---------------------------------------------------------------------- */
/* Attribute/content entity-reference walks                                */
/* ---------------------------------------------------------------------- */

typedef struct {
    SwfCtx* c;
    int attr;
    int depth;
    unsigned char* vis;
} SwfWalk;

static int swf_walk_ref(SwfWalk* w, const char* name, size_t nlen,
                        size_t off);

/* Validate the references in t[0..tl) — an entity's decoded replacement
 * text — against the walk's context (leptris#2607 slice 5). Character
 * references must be well-formed and target a legal Char for the
 * document's XML version; entity references must be well-formed Names,
 * and each is followed through swf_walk_ref. offs[i] maps decoded byte i
 * to its document source offset. */
static int swf_walk_decoded(SwfCtx* c, const char* t, size_t tl,
                            const size_t* offs, SwfWalk* w) {
    size_t i = 0;
    while (i < tl) {
        if (t[i] != '&') {
            i++;
            continue;
        }
        size_t src = offs ? offs[i] : 0;
        if (i + 1 < tl && t[i + 1] == '#') {
            if (i + 2 < tl && t[i + 2] == 'X') {
                swf_err(c, src,
                        "malformed character reference: hexadecimal prefix "
                        "must be lowercase 'x'");
                return 0;
            }
            uint32_t cp;
            size_t nxt;
            if (!swf_parse_charref(t, tl, i, &cp, &nxt)) {
                swf_err(c, src, "malformed character reference");
                return 0;
            }
            int overflow = cp == 0xFFFFFFFFu;
            if (overflow ||
                !(c->xml11 ? swf_is_xml11_char(cp) : swf_is_xml_char(cp))) {
                char msg[96];
                if (overflow)
                    snprintf(msg, sizeof msg,
                             "character reference to an out-of-range code "
                             "point");
                else
                    snprintf(msg, sizeof msg,
                             "character reference to an illegal XML character "
                             "U+%04X",
                             (unsigned)cp);
                swf_err(c, src, msg);
                return 0;
            }
            i = nxt;
            continue;
        }
        size_t ns = i + 1;
        size_t j = ns;
        int first = 1;
        while (j < tl) {
            unsigned char b = (unsigned char)t[j];
            if (b == ';') break;
            if (b < 0x80) {
                int ok = first ? (swf_is_name_start((uint32_t)b) || b == ':')
                               : (swf_is_name_char((uint32_t)b) || b == ':');
                if (!ok) break;
                j++;
            } else if (!c->utf8) {
                j++;
            } else {
                uint32_t cp;
                int n = swf_decode_utf8((const unsigned char*)t + j, tl - j,
                                        &cp);
                if (n == 0) break;
                int ok = first ? swf_is_name_start(cp)
                               : swf_is_name_char(cp);
                if (!ok) break;
                j += (size_t)n;
            }
            first = 0;
        }
        if (j >= tl || t[j] != ';' || j == ns) {
            swf_err(c, src, "malformed entity reference");
            return 0;
        }
        const char* nm = t + ns;
        size_t nl = j - ns;
        if (!swf_is_predef(nm, nl)) {
            int r = swf_walk_ref(w, nm, nl, src);
            if (r <= 0) return r;
        }
        i = j + 1;
    }
    return 1;
}

/* Validate a reference to `name` at source offset `off` in the walk's
 * context. Checks WFC Parsed Entity, No External Entity References and
 * No < in Attribute Values on the entity, then recurses into internal
 * replacement text for nested references. Returns 1 ok, 0 error set. */
static int swf_walk_ref(SwfWalk* w, const char* name, size_t nlen,
                        size_t off) {
    SwfCtx* c = w->c;
    if (swf_is_predef(name, nlen)) return 1;
    size_t idx = swf_ent_find(c, name, nlen, 0);
    if (idx == SWF_NONE) {
        if (!swf_strict_unknown(c)) return 1;
        char msg[128];
        snprintf(msg, sizeof msg,
                 "entity reference to undeclared entity '%.*s'",
                 (int)(nlen > 48 ? 48 : nlen), name);
        return swf_err(c, off, msg);
    }
    SwfEnt* e = &c->ents[idx];
    if (e->is_unparsed) {
        char msg[128];
        snprintf(msg, sizeof msg,
                 "entity reference to unparsed entity '%.*s'",
                 (int)(nlen > 48 ? 48 : nlen), name);
        return swf_err(c, off, msg);
    }
    if (e->is_external) {
        if (!w->attr) return 1;
        char msg[160];
        snprintf(msg, sizeof msg,
                 "attribute value references external entity '%.*s'",
                 (int)(nlen > 48 ? 48 : nlen), name);
        return swf_err(c, off, msg);
    }
    if (!e->has_val) return 1;
    if (w->attr && swf_ent_rep_lt(c, idx)) {
        char msg[192];
        snprintf(msg, sizeof msg,
                 "entity '%.*s' referenced in an attribute value must not "
                 "contain '<'",
                 (int)(nlen > 48 ? 48 : nlen), name);
        return swf_err(c, off, msg);
    }
    if (w->vis) {
        if (w->vis[idx]) return 1;
        w->vis[idx] = 1;
    }
    if (w->depth > 256) return 1;
    SwfBuf b;
    memset(&b, 0, sizeof b);
    size_t* offs = NULL;
    if (!swf_rep_decode(c, e, &b, &offs)) {
        free(b.p);
        return 1;
    }
    w->depth++;
    int r = swf_walk_decoded(c, b.p, b.n, offs, w);
    w->depth--;
    free(b.p);
    free(offs);
    return r;
}

/* Walk the entity named by the reference at `off` in the requested
 * context (attribute value vs content). Returns 1 ok, 0 error set. */
static int swf_walk_top(SwfCtx* c, const char* name, size_t nlen, size_t off,
                        int attr) {
    SwfWalk w;
    memset(&w, 0, sizeof w);
    w.c = c;
    w.attr = attr;
    if (c->ent_n) {
        if (c->ent_vis_cap < c->ent_n) {
            unsigned char* nv =
                (unsigned char*)realloc(c->ent_vis, c->ent_n);
            if (nv) {
                c->ent_vis = nv;
                c->ent_vis_cap = c->ent_n;
            }
        }
        if (c->ent_vis && c->ent_vis_cap >= c->ent_n) {
            memset(c->ent_vis, 0, c->ent_n);
            w.vis = c->ent_vis;
        }
    }
    return swf_walk_ref(&w, name, nlen, off);
}

/* ---------------------------------------------------------------------- */
/* References: XML 1.0 §4.1 CharRef / EntityRef targets                    */
/* ---------------------------------------------------------------------- */

/* Check the reference starting at s[off] == '&'. Returns 1 and sets
 * *next past ';', 0 when malformed (defer to parser), -1 when invalid
 * (error channel set). `in_attr` selects the attribute-value WFCs
 * (No External Entity References, No < in Attribute Values). When
 * ent_out is non-NULL it receives the general-entity index resolved by
 * a general entity reference, or SWF_NONE for character references,
 * predefined entities, and unknown/opaque references. */
static int swf_ref_check(SwfCtx* c, size_t off, int in_attr, size_t* next,
                         size_t* ent_out) {
    const char* s = c->cur;
    size_t len = c->curlen;
    if (ent_out) *ent_out = SWF_NONE;
    size_t i = off + 1;
    if (i >= len) return 0;
    if (s[i] == '#') {
        i++;
        if (i < len && s[i] == 'X') {
            swf_err_cur(c, off,
                        "malformed character reference: hexadecimal prefix "
                        "must be lowercase 'x'");
            return -1;
        }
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
            swf_err_cur(c, off, msg);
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
    if (swf_is_predef(nm, nlen)) {
        *next = i;
        return 1;
    }
    size_t idx = swf_ent_find(c, nm, nlen, 0);
    if (idx == SWF_NONE) {
        if (!swf_strict_unknown(c)) {
            *next = i;
            return 1;
        }
        char msg[128];
        snprintf(msg, sizeof msg,
                 "entity reference to undeclared entity '%.*s'",
                 (int)(nlen > 48 ? 48 : nlen), nm);
        swf_err_cur(c, off, msg);
        return -1;
    }
    if (!swf_walk_top(c, nm, nlen, swf_src_off(c, off), in_attr))
        return -1;
    if (ent_out) *ent_out = idx;
    *next = i;
    return 1;
}

/* ---------------------------------------------------------------------- */
/* DOCTYPE: extent + internal-subset declarations                          */
/* ---------------------------------------------------------------------- */

/* Scan a quoted literal at s[i] ('"' or "'"). Returns 1 with the inner
 * span and *next past the closing quote; 0 when unterminated. */
static int swf_scan_quoted(const char* s, size_t len, size_t i,
                           size_t* start, size_t* vlen, size_t* next) {
    if (i >= len || (s[i] != '"' && s[i] != '\'')) return 0;
    char q = s[i++];
    size_t v0 = i;
    while (i < len && s[i] != q) i++;
    if (i >= len) return 0;
    *start = v0;
    *vlen = i - v0;
    *next = i + 1;
    return 1;
}

static int swf_dtd_record_default(SwfCtx* c, size_t vs, size_t vl) {
    if (!swf_grow((void**)&c->defvals, &c->defval_cap, c->defval_n + 1,
                  sizeof(SwfDefVal)))
        return 0;
    SwfDefVal* d = &c->defvals[c->defval_n++];
    d->val.off = vs;
    d->val.len = vl;
    d->seq = c->decl_seq++;
    return 1;
}

/* GEDecl | PEDecl (XML 1.0 §4.2 [70]-[74], [76]). Records the entity
 * (including duplicates, in declaration order; lookup keeps the first
 * declaration binding) and leaves *pos past '>'. Returns 0 to defer to
 * the parser proper on syntax this scanner does not model. */
static int swf_dtd_entity_decl(SwfCtx* c, size_t* pos) {
    const char* s = c->s;
    size_t len = c->len;
    size_t i = *pos + 8; /* past "<!ENTITY" */
    if (i >= len || !swf_is_ws(s[i])) return 0;
    while (i < len && swf_is_ws(s[i])) i++;
    int is_pe = 0;
    if (i < len && s[i] == '%') {
        is_pe = 1;
        i++;
        if (i >= len || !swf_is_ws(s[i])) return 0;
        while (i < len && swf_is_ws(s[i])) i++;
    }
    size_t ns = i;
    while (i < len) {
        unsigned char b = (unsigned char)s[i];
        if (b <= 0x20 || b == '>' || b == '<' || b == '%' || b == '"' ||
            b == '\'' || b == '[' || b == ']' || b == '&')
            break;
        i++;
    }
    if (i == ns) return 0;
    size_t nlen = i - ns;
    if (i >= len || !swf_is_ws(s[i])) return 0;
    while (i < len && swf_is_ws(s[i])) i++;
    if (i >= len) return 0;
    int has_val = 0, is_external = 0, is_unparsed = 0;
    size_t vs = 0, vl = 0;
    if (s[i] == '"' || s[i] == '\'') {
        if (!swf_scan_quoted(s, len, i, &vs, &vl, &i)) return 0;
        has_val = 1;
    } else if (i + 6 < len && memcmp(s + i, "SYSTEM", 6) == 0 &&
               swf_is_ws(s[i + 6])) {
        is_external = 1;
        i += 6;
        while (i < len && swf_is_ws(s[i])) i++;
        size_t ds, dl;
        if (!swf_scan_quoted(s, len, i, &ds, &dl, &i)) return 0;
    } else if (i + 6 < len && memcmp(s + i, "PUBLIC", 6) == 0 &&
               swf_is_ws(s[i + 6])) {
        is_external = 1;
        i += 6;
        while (i < len && swf_is_ws(s[i])) i++;
        size_t ds, dl;
        if (!swf_scan_quoted(s, len, i, &ds, &dl, &i)) return 0;
        if (i >= len || !swf_is_ws(s[i])) return 0;
        while (i < len && swf_is_ws(s[i])) i++;
        if (!swf_scan_quoted(s, len, i, &ds, &dl, &i)) return 0;
    } else {
        return 0;
    }
    /* NDataDecl: S 'NDATA' S Name — external general entities only. */
    {
        size_t q = i;
        while (q < len && swf_is_ws(s[q])) q++;
        if (is_external && q > i && q + 5 < len &&
            memcmp(s + q, "NDATA", 5) == 0 && swf_is_ws(s[q + 5])) {
            is_unparsed = 1;
            i = q + 5;
            while (i < len && swf_is_ws(s[i])) i++;
            size_t ns2 = i;
            while (i < len) {
                unsigned char b = (unsigned char)s[i];
                if (b <= 0x20 || b == '>' || b == '<' || b == '"' ||
                    b == '\'' || b == '[' || b == ']')
                    break;
                i++;
            }
            if (i == ns2) return 0;
        } else {
            i = q;
        }
    }
    while (i < len && swf_is_ws(s[i])) i++;
    if (i >= len || s[i] != '>') return 0;
    i++;
    if (!swf_grow((void**)&c->ents, &c->ent_cap, c->ent_n + 1,
                  sizeof(SwfEnt)))
        return 0;
    SwfEnt* e = &c->ents[c->ent_n++];
    memset(e, 0, sizeof *e);
    e->name.off = ns;
    e->name.len = nlen;
    e->val.off = vs;
    e->val.len = vl;
    e->decl_off = ns;
    e->seq = c->decl_seq++;
    e->has_val = has_val;
    e->is_external = is_external;
    e->is_unparsed = is_unparsed;
    e->is_pe = is_pe;
    *pos = i;
    return 1;
}

/* AttlistDecl (XML 1.0 §3.3 [52]-[60]): records every default AttValue
 * (including #FIXED) in declaration order. Other declaration parts are
 * skipped; malformed shapes defer to the parser proper. */
static int swf_dtd_attlist_decl(SwfCtx* c, size_t* pos) {
    const char* s = c->s;
    size_t len = c->len;
    size_t i = *pos + 9; /* past "<!ATTLIST" */
    if (i >= len || !swf_is_ws(s[i])) return 0;
    while (i < len && swf_is_ws(s[i])) i++;
    size_t ns = i;
    while (i < len) {
        unsigned char b = (unsigned char)s[i];
        if (b <= 0x20 || b == '>' || b == '<' || b == '"' || b == '\'' ||
            b == '[' || b == ']' || b == '%' || b == '&')
            break;
        i++;
    }
    if (i == ns) return 0;
    for (;;) {
        int had_ws = 0;
        while (i < len && swf_is_ws(s[i])) {
            i++;
            had_ws = 1;
        }
        if (i >= len) return 0;
        if (s[i] == '>') {
            i++;
            break;
        }
        if (!had_ws) return 0;
        /* attribute name */
        size_t an = i;
        while (i < len) {
            unsigned char b = (unsigned char)s[i];
            if (b <= 0x20 || b == '>' || b == '<' || b == '"' ||
                b == '\'' || b == '%' || b == '&' || b == '(' || b == ')')
                break;
            i++;
        }
        if (i == an) return 0;
        if (i >= len || !swf_is_ws(s[i])) return 0;
        while (i < len && swf_is_ws(s[i])) i++;
        /* AttType */
        if (i < len && s[i] == '(') {
            i++;
            while (i < len && s[i] != ')') i++;
            if (i >= len) return 0;
            i++;
        } else if (i + 8 < len && memcmp(s + i, "NOTATION", 8) == 0 &&
                   swf_is_ws(s[i + 8])) {
            i += 8;
            while (i < len && swf_is_ws(s[i])) i++;
            if (i >= len || s[i] != '(') return 0;
            i++;
            while (i < len && s[i] != ')') i++;
            if (i >= len) return 0;
            i++;
        } else {
            static const char* const types[] = {
                "CDATA", "IDREFS", "IDREF", "ID",
                "ENTITIES", "ENTITY", "NMTOKENS", "NMTOKEN"};
            int matched = 0;
            for (size_t t = 0; t < sizeof(types) / sizeof(types[0]); t++) {
                size_t tl = strlen(types[t]);
                if (i + tl <= len && memcmp(s + i, types[t], tl) == 0 &&
                    (i + tl == len || swf_is_ws(s[i + tl]) ||
                     s[i + tl] == '>')) {
                    i += tl;
                    matched = 1;
                    break;
                }
            }
            if (!matched) return 0;
        }
        if (i >= len || !swf_is_ws(s[i])) return 0;
        while (i < len && swf_is_ws(s[i])) i++;
        /* DefaultDecl */
        if (i < len && s[i] == '#') {
            if (i + 9 <= len && memcmp(s + i, "#REQUIRED", 9) == 0) {
                i += 9;
            } else if (i + 8 <= len && memcmp(s + i, "#IMPLIED", 8) == 0) {
                i += 8;
            } else if (i + 6 <= len && memcmp(s + i, "#FIXED", 6) == 0) {
                i += 6;
                if (i >= len || !swf_is_ws(s[i])) return 0;
                while (i < len && swf_is_ws(s[i])) i++;
                size_t vs, vl, nxt;
                if (!swf_scan_quoted(s, len, i, &vs, &vl, &nxt)) return 0;
                if (!swf_dtd_record_default(c, vs, vl)) return 0;
                i = nxt;
            } else {
                return 0;
            }
        } else if (i < len && (s[i] == '"' || s[i] == '\'')) {
            size_t vs, vl, nxt;
            if (!swf_scan_quoted(s, len, i, &vs, &vl, &nxt)) return 0;
            if (!swf_dtd_record_default(c, vs, vl)) return 0;
            i = nxt;
        } else {
            return 0;
        }
    }
    *pos = i;
    return 1;
}

/* Skip a markup declaration (<!ELEMENT ...>, <!NOTATION ...>) up to
 * its '>' outside quoted literals. */
static int swf_dtd_skip_decl(const char* s, size_t len, size_t* pos) {
    size_t i = *pos + 1;
    while (i < len) {
        if (s[i] == '"' || s[i] == '\'') {
            char q = s[i++];
            while (i < len && s[i] != q) i++;
            if (i >= len) return 0;
            i++;
            continue;
        }
        if (s[i] == '>') {
            *pos = i + 1;
            return 1;
        }
        if (s[i] == '<') return 0;
        i++;
    }
    return 0;
}

/* Predefined entity targets (XML 1.0 §4.6). need_charref = 1 when the
 * replacement text must be a character reference (lt, amp); otherwise
 * the single character or a character reference is allowed. */
static int swf_predef_target(const char* n, size_t nl, uint32_t* want,
                             int* need_charref) {
    if (swf_span_is(n, nl, "amp")) {
        *want = '&';
        *need_charref = 1;
        return 1;
    }
    if (swf_span_is(n, nl, "lt")) {
        *want = '<';
        *need_charref = 1;
        return 1;
    }
    if (swf_span_is(n, nl, "gt")) {
        *want = '>';
        *need_charref = 0;
        return 1;
    }
    if (swf_span_is(n, nl, "apos")) {
        *want = '\'';
        *need_charref = 0;
        return 1;
    }
    if (swf_span_is(n, nl, "quot")) {
        *want = '"';
        *need_charref = 0;
        return 1;
    }
    return 0;
}

static int swf_check_predef_decl(SwfCtx* c, size_t idx) {
    SwfEnt* e = &c->ents[idx];
    uint32_t want;
    int need_ref;
    if (!swf_predef_target(c->s + e->name.off, e->name.len, &want,
                           &need_ref))
        return 1;
    int ok = 0;
    if (e->has_val) {
        SwfBuf b;
        memset(&b, 0, sizeof b);
        size_t* offs = NULL;
        if (swf_rep_decode(c, e, &b, &offs)) {
            if (need_ref) {
                ok = swf_is_charref_to(b.p, b.n, want);
            } else if (b.n == 1 && (unsigned char)b.p[0] == (unsigned char)want) {
                ok = 1;
            } else {
                ok = swf_is_charref_to(b.p, b.n, want);
            }
        }
        free(b.p);
        free(offs);
    }
    if (ok) return 1;
    char msg[192];
    if (need_ref) {
        snprintf(msg, sizeof msg,
                 "predefined entity '%.*s' can only be declared as a "
                 "character reference to '%c'",
                 (int)e->name.len, c->s + e->name.off, (char)want);
    } else {
        snprintf(msg, sizeof msg,
                 "predefined entity '%.*s' can only be declared as its "
                 "character or a character reference to it",
                 (int)e->name.len, c->s + e->name.off);
    }
    swf_err(c, e->decl_off, msg);
    return 0;
}

/* Declaration-time recursion detection over effective internal general
 * entities (WFC: No Recursion, XML 1.0 §4.1). */
typedef struct {
    SwfCtx* c;
    unsigned char* color; /* 0 unvisited, 1 on stack, 2 done */
    int depth;
} SwfCycle;

static int swf_cycle_visit(SwfCycle* cy, size_t idx);

static int swf_cycle_cb(SwfCtx* c, const char* name, size_t nlen,
                        size_t off, void* ud) {
    SwfCycle* cy = (SwfCycle*)ud;
    if (swf_is_predef(name, nlen)) return 1;
    size_t j = swf_ent_find(c, name, nlen, 0);
    if (j == SWF_NONE) return 1;
    SwfEnt* ej = &c->ents[j];
    if (ej->is_pe || ej->is_external || ej->is_unparsed || !ej->has_val)
        return 1;
    if (cy->color[j] == 1) {
        char msg[192];
        snprintf(msg, sizeof msg,
                 "entity '%.*s' contains a recursive reference to itself",
                 (int)(nlen > 48 ? 48 : nlen), name);
        swf_err(c, off, msg);
        return 0;
    }
    if (cy->color[j] == 2) return 1;
    if (cy->depth > 256) return 1;
    return swf_cycle_visit(cy, j);
}

static int swf_cycle_visit(SwfCycle* cy, size_t idx) {
    SwfCtx* c = cy->c;
    SwfEnt* e = &c->ents[idx];
    cy->color[idx] = 1;
    cy->depth++;
    SwfBuf b;
    memset(&b, 0, sizeof b);
    size_t* offs = NULL;
    int r = 1;
    if (swf_rep_decode(c, e, &b, &offs))
        r = swf_rep_refs(c, b.p, b.n, offs, swf_cycle_cb, cy);
    free(b.p);
    free(offs);
    cy->depth--;
    cy->color[idx] = 2;
    return r;
}

static int swf_check_cycles(SwfCtx* c) {
    if (c->ent_n == 0) return 1;
    unsigned char* color = (unsigned char*)calloc(c->ent_n, 1);
    if (!color) return 1;
    SwfCycle cy;
    cy.c = c;
    cy.color = color;
    cy.depth = 0;
    int ok = 1;
    for (size_t k = 0; k < c->ent_n && ok; k++) {
        SwfEnt* e = &c->ents[k];
        if (e->is_pe || !e->has_val || e->is_external || e->is_unparsed)
            continue;
        if (!swf_ent_effective(c, k)) continue;
        if (color[k] != 0) continue;
        ok = swf_cycle_visit(&cy, k);
    }
    free(color);
    return ok;
}

static int swf_entval_ref_cb(SwfCtx* c, const char* name, size_t nlen,
                             size_t off, void* ud) {
    (void)ud;
    if (swf_is_predef(name, nlen)) return 1;
    size_t j = swf_ent_find(c, name, nlen, 0);
    if (j == SWF_NONE) {
        if (!swf_strict_unknown(c)) return 1;
        char msg[128];
        snprintf(msg, sizeof msg,
                 "entity reference to undeclared entity '%.*s'",
                 (int)(nlen > 48 ? 48 : nlen), name);
        swf_err(c, off, msg);
        return 0;
    }
    if (c->ents[j].is_unparsed) {
        char msg[128];
        snprintf(msg, sizeof msg,
                 "entity reference to unparsed entity '%.*s'",
                 (int)(nlen > 48 ? 48 : nlen), name);
        swf_err(c, off, msg);
        return 0;
    }
    return 1;
}

typedef struct {
    SwfCtx* c;
    size_t def_seq;
} SwfDefUd;

static int swf_def_ref_cb(SwfCtx* c, const char* name, size_t nlen,
                          size_t off, void* ud) {
    SwfDefUd* d = (SwfDefUd*)ud;
    if (swf_is_predef(name, nlen)) return 1;
    size_t j = swf_ent_find(c, name, nlen, 0);
    if (j == SWF_NONE) {
        if (!swf_strict_unknown(c)) return 1;
        char msg[128];
        snprintf(msg, sizeof msg,
                 "entity reference to undeclared entity '%.*s'",
                 (int)(nlen > 48 ? 48 : nlen), name);
        swf_err(c, off, msg);
        return 0;
    }
    SwfEnt* e = &c->ents[j];
    if (e->seq > d->def_seq && swf_strict_unknown(c)) {
        char msg[192];
        snprintf(msg, sizeof msg,
                 "entity '%.*s' must be declared before it is referenced in "
                 "an attribute default value",
                 (int)(nlen > 48 ? 48 : nlen), name);
        swf_err(c, off, msg);
        return 0;
    }
    return swf_walk_top(c, name, nlen, off, 1);
}

/* WFC: Legal Character (XML 1.0 §4.1): a character reference in an
 * EntityValue or an ATTLIST default AttValue must be well-formed and
 * target a legal Char for the document's XML version (restricted XML 1.1
 * characters are legal reference targets). Malformed entity references
 * and other DTD grammar stay with the parser proper. */
static int swf_dtd_literal_refs(SwfCtx* c, const char* v, size_t vl,
                                size_t base) {
    size_t i = 0;
    while (i < vl) {
        if (v[i] != '&') {
            i++;
            continue;
        }
        if (i + 1 < vl && v[i + 1] == '#') {
            if (i + 2 < vl && v[i + 2] == 'X') {
                swf_err(c, base + i,
                        "malformed character reference: hexadecimal prefix "
                        "must be lowercase 'x'");
                return 0;
            }
            size_t j = i + 2;
            int hex = j < vl && v[j] == 'x';
            if (hex) j++;
            size_t ds = j;
            uint32_t val = 0;
            int overflow = 0;
            while (j < vl && v[j] != ';') {
                int d = swf_digit(v[j], hex);
                if (d < 0) {
                    swf_err(c, base + i, "malformed character reference");
                    return 0;
                }
                if (val > 0x10FFFFu) {
                    overflow = 1;
                } else {
                    val = val * (hex ? 16u : 10u) + (uint32_t)d;
                    if (val > 0x10FFFFu) overflow = 1;
                }
                j++;
            }
            if (j >= vl || j == ds) {
                swf_err(c, base + i, "malformed character reference");
                return 0;
            }
            j++;
            if (overflow ||
                !(c->xml11 ? swf_is_xml11_char(val) : swf_is_xml_char(val))) {
                char msg[96];
                if (overflow)
                    snprintf(msg, sizeof msg,
                             "character reference to an out-of-range code "
                             "point");
                else
                    snprintf(msg, sizeof msg,
                             "character reference to an illegal XML character "
                             "U+%04X",
                             (unsigned)val);
                swf_err(c, base + i, msg);
                return 0;
            }
            i = j;
            continue;
        }
        /* EntityRef token: skip to its ';' when present, else advance one
         * byte (malformed entity references are the parser's diagnostic). */
        size_t j = i + 1;
        while (j < vl && v[j] != ';' && v[j] != '&' && v[j] != '<') j++;
        if (j < vl && v[j] == ';' && j > i + 1)
            i = j + 1;
        else
            i++;
    }
    return 1;
}

/* Validate the collected internal-subset declarations once the whole
 * DOCTYPE has been scanned (entity values may forward-reference). */
static int swf_dtd_finalize(SwfCtx* c) {
    c->lenient_entities = c->peref_n > 0 ? 1 : 0;

    /* WFC: Legal Character on EntityValue and ATTLIST default literals. */
    for (size_t k = 0; k < c->ent_n; k++) {
        SwfEnt* e = &c->ents[k];
        if (!e->has_val) continue;
        if (!swf_dtd_literal_refs(c, c->s + e->val.off, e->val.len,
                                  e->val.off))
            return 0;
    }
    for (size_t k = 0; k < c->defval_n; k++) {
        SwfDefVal* d = &c->defvals[k];
        if (!swf_dtd_literal_refs(c, c->s + d->val.off, d->val.len,
                                  d->val.off))
            return 0;
    }

    /* Parameter entity references: declaration must precede use when
     * the external subset cannot supply the declaration. */
    for (size_t k = 0; k < c->peref_n; k++) {
        SwfPeRef* pr = &c->perefs[k];
        const char* nm = c->s + pr->name.off;
        size_t nl = pr->name.len;
        size_t idx = swf_ent_find(c, nm, nl, 1);
        if (idx != SWF_NONE && c->ents[idx].seq < pr->seq) continue;
        if (c->has_external_subset && !c->standalone_yes) continue;
        char msg[192];
        if (idx != SWF_NONE)
            snprintf(msg, sizeof msg,
                     "parameter entity '%.*s' must be declared before it is "
                     "referenced",
                     (int)(nl > 48 ? 48 : nl), nm);
        else
            snprintf(msg, sizeof msg,
                     "reference to undeclared parameter entity '%.*s'",
                     (int)(nl > 48 ? 48 : nl), nm);
        swf_err(c, pr->off, msg);
        return 0;
    }

    /* §4.6 predefined entity redeclarations. */
    for (size_t k = 0; k < c->ent_n; k++) {
        SwfEnt* e = &c->ents[k];
        if (e->is_pe || !swf_ent_effective(c, k)) continue;
        uint32_t want;
        int need_ref;
        if (!swf_predef_target(c->s + e->name.off, e->name.len, &want,
                               &need_ref))
            continue;
        if (!swf_check_predef_decl(c, k)) return 0;
    }

    /* WFC: No Recursion over the declaration graph. */
    if (!swf_check_cycles(c)) return 0;

    /* Entity value references: declared/unparsed checks on the raw
     * EntityRef tokens of effective general entity declarations. */
    for (size_t k = 0; k < c->ent_n; k++) {
        SwfEnt* e = &c->ents[k];
        if (e->is_pe || !e->has_val || !swf_ent_effective(c, k)) continue;
        const char* v = c->s + e->val.off;
        if (!swf_raw_refs(v, e->val.len, e->val.off, swf_entval_ref_cb, c,
                          NULL))
            return 0;
    }

    /* ATTLIST default values: ordering + attribute-value WFCs. */
    for (size_t k = 0; k < c->defval_n; k++) {
        SwfDefVal* d = &c->defvals[k];
        SwfDefUd ud;
        ud.c = c;
        ud.def_seq = d->seq;
        const char* v = c->s + d->val.off;
        if (!swf_raw_refs(v, d->val.len, d->val.off, swf_def_ref_cb, c, &ud))
            return 0;
    }
    return 1;
}

/* Scan `<!DOCTYPE ...>` (XML 1.0 §2.8 [28]): extent, external ID, and
 * internal-subset declarations. Returns 1 with *next past '>', 0 to
 * defer to the parser proper (malformed syntax), -1 after setting the
 * error channel (a DTD/entity WFC violation). */
static int swf_doctype_scan(SwfCtx* c, size_t off, size_t* next) {
    const char* s = c->s;
    size_t len = c->len;
    size_t i = off + 9; /* past "<!DOCTYPE" */
    if (i >= len || !swf_is_ws(s[i])) return 0;
    while (i < len && swf_is_ws(s[i])) i++;
    /* Name */
    size_t ns = i;
    while (i < len) {
        unsigned char b = (unsigned char)s[i];
        if (b <= 0x20 || b == '[' || b == '>' || b == '<' || b == '"' ||
            b == '\'' || b == '&' || b == '%')
            break;
        i++;
    }
    if (i == ns) return 0;
    /* Optional ExternalID */
    {
        size_t q = i;
        while (q < len && swf_is_ws(s[q])) q++;
        if (q + 6 <= len &&
            (memcmp(s + q, "SYSTEM", 6) == 0 ||
             memcmp(s + q, "PUBLIC", 6) == 0)) {
            if (q == i || q + 6 >= len || !swf_is_ws(s[q + 6])) return 0;
            int pub = memcmp(s + q, "PUBLIC", 6) == 0;
            c->has_external_subset = 1;
            i = q + 6;
            while (i < len && swf_is_ws(s[i])) i++;
            size_t vs, vl;
            if (!swf_scan_quoted(s, len, i, &vs, &vl, &i)) return 0;
            if (pub) {
                if (i >= len || !swf_is_ws(s[i])) return 0;
                while (i < len && swf_is_ws(s[i])) i++;
                if (!swf_scan_quoted(s, len, i, &vs, &vl, &i)) return 0;
            }
        } else {
            i = q;
        }
    }
    while (i < len && swf_is_ws(s[i])) i++;
    if (i < len && s[i] == '[') {
        i++;
        for (;;) {
            while (i < len && swf_is_ws(s[i])) i++;
            if (i >= len) return 0;
            if (s[i] == ']') {
                i++;
                break;
            }
            if (s[i] == '%') {
                size_t ps = i;
                size_t j = i + 1;
                size_t ns2 = j;
                while (j < len) {
                    unsigned char b = (unsigned char)s[j];
                    if (b <= 0x20 || b == ';' || b == '>' || b == '<' ||
                        b == '%' || b == '&' || b == '"' || b == '\'' ||
                        b == '[' || b == ']')
                        break;
                    j++;
                }
                if (j == ns2 || j >= len || s[j] != ';') return 0;
                if (!swf_grow((void**)&c->perefs, &c->peref_cap,
                              c->peref_n + 1, sizeof(SwfPeRef)))
                    return 0;
                SwfPeRef* pr = &c->perefs[c->peref_n++];
                pr->name.off = ns2;
                pr->name.len = j - ns2;
                pr->off = ps;
                pr->seq = c->decl_seq++;
                i = j + 1;
                continue;
            }
            if (s[i] != '<') return 0;
            if (i + 4 <= len && memcmp(s + i, "<!--", 4) == 0) {
                size_t end = swf_find_seq(s, len, i + 4, "-->", 3);
                if (end == SWF_NONE) return 0;
                i = end + 3;
                continue;
            }
            if (i + 2 <= len && s[i + 1] == '?') {
                size_t end = swf_find_seq(s, len, i + 2, "?>", 2);
                if (end == SWF_NONE) return 0;
                i = end + 2;
                continue;
            }
            if (i + 8 <= len && memcmp(s + i, "<!ENTITY", 8) == 0 &&
                (i + 8 == len || swf_is_ws(s[i + 8]) || s[i + 8] == '%')) {
                size_t p = i;
                if (!swf_dtd_entity_decl(c, &p)) return 0;
                i = p;
                continue;
            }
            if (i + 9 <= len && memcmp(s + i, "<!ATTLIST", 9) == 0 &&
                (i + 9 == len || swf_is_ws(s[i + 9]))) {
                size_t p = i;
                if (!swf_dtd_attlist_decl(c, &p)) return 0;
                i = p;
                continue;
            }
            if ((i + 9 <= len && memcmp(s + i, "<!ELEMENT", 9) == 0) ||
                (i + 10 <= len && memcmp(s + i, "<!NOTATION", 10) == 0)) {
                size_t p = i;
                if (!swf_dtd_skip_decl(s, len, &p)) return 0;
                i = p;
                continue;
            }
            return 0; /* unknown markup declaration: defer to parser */
        }
    }
    while (i < len && swf_is_ws(s[i])) i++;
    if (i >= len || s[i] != '>') return 0;
    i++;
    if (!swf_dtd_finalize(c)) return -1;
    *next = i;
    return 1;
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
    const char* s = c->cur;
    size_t len = c->curlen;
    size_t i = lt + 1;
    size_t ename_off = i;
    while (i < len && !swf_is_ws(s[i]) && s[i] != '/' && s[i] != '>') i++;
    size_t ename_len = i - ename_off;
    if (ename_len == 0) return 0;
    if (!swf_qname_ok(s + ename_off, ename_len, c->utf8)) {
        char msg[160];
        snprintf(msg, sizeof msg, "element name '%.*s' is not a valid QName",
                 (int)(ename_len > 64 ? 64 : ename_len), s + ename_off);
        swf_err_cur(c, ename_off, msg);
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
            swf_err_cur(c, an, msg);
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
                int r = swf_ref_check(c, i, 1, &nxt, NULL);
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
                swf_err_cur(c, a->name_off,
                        "the default namespace cannot be the XML namespace "
                        "URI");
                return -1;
            }
            if (swf_span_is(nv, nl, SWF_XMLNS_NS)) {
                swf_err_cur(c, a->name_off,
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
                swf_err_cur(c, a->name_off, "the xmlns prefix cannot be declared");
                return -1;
            }
            if (swf_span_is(pn, pl, "xml")) {
                if (!swf_span_is(nv, nl, SWF_XML_NS)) {
                    swf_err_cur(c, a->name_off,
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
                        swf_err_cur(c, a->name_off,
                                "a namespace prefix cannot be bound to the "
                                "empty URI");
                        return -1;
                    }
                }
                if (swf_span_is(nv, nl, SWF_XML_NS)) {
                    swf_err_cur(c, a->name_off,
                            "the XML namespace URI can only be bound to the "
                            "xml prefix");
                    return -1;
                }
                if (swf_span_is(nv, nl, SWF_XMLNS_NS)) {
                    swf_err_cur(c, a->name_off,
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
                swf_err_cur(c, a->name_off,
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
                    swf_err_cur(c, a->name_off, msg);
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
                    swf_err_cur(c, a->name_off, msg);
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
                swf_err_cur(c, ename_off,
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
                    swf_err_cur(c, ename_off, msg);
                    return -1;
                }
            }
        }
    }

    if (!swf_grow((void**)&c->elems, &c->elem_cap, c->elem_n + 1,
                  sizeof(SwfElem)))
        return 0;
    c->elems[c->elem_n].p = s + ename_off;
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

static int swf_scan(SwfCtx* c);

/* Validate internal entity idx's decoded replacement text as content in
 * the current namespace scope (leptris#2607 slice 5). Namespace
 * declarations pushed inside the replacement text are scoped to it and
 * discarded on return; the outer scope is inherited. Recursion and work
 * are bounded; once over budget the pass defers to the parser. Returns
 * 1 (valid / deferred), 0 (error set). */
static int swf_scan_entity_content(SwfCtx* c, size_t idx) {
    SwfEnt* e = &c->ents[idx];
    if (!e->has_val || e->is_external || e->is_unparsed) return 1;
    size_t plen = 0;
    size_t* poffs = NULL;
    const char* dec = swf_ent_decoded(c, idx, &plen, &poffs);
    if (!dec) return 1; /* allocation failure: defer to parser */
    /* Text-only replacement chunks have no markup or references to scan. */
    if (!memchr(dec, '<', plen) && !memchr(dec, '&', plen)) return 1;
    if (c->ent_scan_depth >= 64) return 1;
    if (c->ent_scan_work > c->ent_scan_budget) return 1;
    if (plen + 1 > c->ent_scan_budget - c->ent_scan_work) return 1;
    c->ent_scan_work += plen + 1;
    const char* sv_cur = c->cur;
    size_t sv_len = c->curlen;
    const size_t* sv_map = c->cur_map;
    int sv_in_entity = c->in_entity;
    size_t sv_base = c->entity_elem_base;
    size_t sv_bind = c->bind_n;
    size_t sv_frame = c->frame_n;
    size_t sv_elem = c->elem_n;
    int sv_root = c->root_started;
    c->cur = dec;
    c->curlen = plen;
    c->cur_map = poffs;
    c->in_entity = 1;
    c->entity_elem_base = sv_elem;
    c->ent_scan_depth++;
    int r = swf_scan(c);
    c->ent_scan_depth--;
    c->in_entity = sv_in_entity;
    c->entity_elem_base = sv_base;
    c->cur = sv_cur;
    c->curlen = sv_len;
    c->cur_map = sv_map;
    c->elem_n = sv_elem;
    c->frame_n = sv_frame;
    c->bind_n = sv_bind;
    c->root_started = sv_root;
    return r;
}

/* Returns 1 (valid / deferred to the parser), 0 (invalid, error set). */
static int swf_scan(SwfCtx* c) {
    const char* s = c->cur;
    size_t len = c->curlen;
    size_t i = 0;
    while (i < len) {
        if (s[i] != '<') {
            if (s[i] == '&') {
                size_t nxt;
                size_t eidx = SWF_NONE;
                int r = swf_ref_check(c, i, 0, &nxt, &eidx);
                if (r < 0) return 0;
                if (r == 0) return 1;
                if (eidx != SWF_NONE) {
                    SwfEnt* e = &c->ents[eidx];
                    if (e->has_val && !e->is_external && !e->is_unparsed &&
                        !swf_scan_entity_content(c, eidx))
                        return 0;
                }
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
                if (c->in_entity) return 1;
                /* XML 1.0 §2.8: at most one doctypedecl, before the root
                 * element. */
                if (c->has_doctype) {
                    swf_err_cur(c, i,
                            "multiple DOCTYPE declarations are not allowed");
                    return 0;
                }
                if (c->root_started) {
                    swf_err_cur(c, i,
                            "DOCTYPE declaration must precede the root "
                            "element");
                    return 0;
                }
                size_t nxt;
                int r = swf_doctype_scan(c, i, &nxt);
                if (r < 0) return 0;
                if (r == 0) return 1;
                c->has_doctype = 1;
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
            /* An entity replacement chunk may not close markup opened
             * outside it: defer to the parser's balance check. */
            if (c->in_entity && c->elem_n <= c->entity_elem_base) return 1;
            size_t j = i + 2;
            size_t ns = j;
            while (j < len && !swf_is_ws(s[j]) && s[j] != '>') j++;
            if (j == ns || c->elem_n == 0) return 1;
            SwfElem top = c->elems[c->elem_n - 1];
            if (!swf_span_eq(s + ns, j - ns, top.p, top.len)) return 1;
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
            if (!c->in_entity) c->root_started = 1;
            i = nxt;
        }
    }
    return 1;
}

/* Returns 1 when the XML declaration's VersionInfo is exactly "1.1",
 * and reports standalone="yes" via *standalone_yes. The declaration must
 * open the document (after an optional UTF-8 BOM); malformed
 * declarations fall through to the parser proper's diagnostic and are
 * judged by the XML 1.0 rules here. */
static int swf_doc_probe(const char* s, size_t len, int* standalone_yes) {
    *standalone_yes = 0;
    size_t i = 0;
    if (len >= 3 && (unsigned char)s[0] == 0xEF &&
        (unsigned char)s[1] == 0xBB && (unsigned char)s[2] == 0xBF)
        i = 3;
    if (len - i < 8 || memcmp(s + i, "<?xml", 5) != 0) return 0;
    if (!swf_is_ws(s[i + 5])) return 0;
    size_t end = swf_find_seq(s, len, i + 5, "?>", 2);
    if (end == SWF_NONE || end - i > 512) return 0;
    size_t j = i + 5;
    int is11 = 0;
    while (j < end) {
        while (j < end && swf_is_ws(s[j])) j++;
        if (j >= end) break;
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
        if (nl == 0) return 0;
        if (nl == 7 && memcmp(s + ns, "version", 7) == 0)
            is11 = vl == 3 && memcmp(s + vs, "1.1", 3) == 0;
        else if (nl == 10 && memcmp(s + ns, "standalone", 10) == 0)
            *standalone_yes = vl == 3 && memcmp(s + vs, "yes", 3) == 0;
    }
    return is11;
}

int leptris_strict_wf_validate(const char* xml, size_t len, int utf8_input) {
    if (!xml || len == 0) return 1;
    SwfCtx c;
    memset(&c, 0, sizeof c);
    c.s = xml;
    c.len = len;
    c.cur = xml;
    c.curlen = len;
    c.cur_map = NULL;
    c.ent_scan_budget = 1000000u;
    if (len <= ((size_t)-1 - c.ent_scan_budget) / 5 &&
        len * 5 > c.ent_scan_budget)
        c.ent_scan_budget = len * 5;
    c.utf8 = utf8_input;
    c.xml11 = swf_doc_probe(xml, len, &c.standalone_yes);
    if (!swf_check_chars(xml, len, utf8_input, c.xml11)) {
        swf_ctx_free(&c);
        return 0;
    }
    int ok = swf_scan(&c);
    swf_ctx_free(&c);
    return ok;
}
