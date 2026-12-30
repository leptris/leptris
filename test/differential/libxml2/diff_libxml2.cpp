// test/differential/libxml2/diff_libxml2.cpp
//
// Differential oracle harness: libleptris vs libxml2 (#2537).
//
// For every input (the deterministic seed corpus plus seeded
// mutations) the harness compares four surfaces:
//
//   1. strict parse verdict      — well-formed vs error
//   2. recover-mode tree shape   — normalized DOM dump of the
//                                  XML_PARSE_RECOVER best-effort tree
//   3. XPath 1.0 result sets     — a fixed query set (plus prefixed
//                                  queries for the document's in-scope
//                                  namespace bindings), node identity +
//                                  string value, scalar values
//   4. C14N 1.0 output           — canonical bytes
//
// Normalizations (stated, not hidden — see README.md):
//   * libxml2 parses with XML_PARSE_NOENT (entity references are
//     expanded, matching leptris' eager expansion) and an external
//     entity loader that refuses every external fetch (NONET +
//     deny-all; no file/network access from mutated inputs).
//   * Tree dumps sort namespace declarations and attributes; adjacent
//     text nodes are merged (libxml2 can split a run at entity
//     boundaries); CDATA stays distinct; the XML declaration and
//     DOCTYPE are not tree shape; document-level comments/PIs are.
//   * XPath and C14N run only when BOTH engines accept the input
//     strictly (the well-formed contract); recover-mode inputs are
//     compared on tree shape only.
//
// Every mismatch is triaged against the dispositions file
// (dispositions.tsv): a rule pins either one input (sha256) or a
// whole class (libxml2 error code, input feature). Unexplained
// mismatches fail the run.
//
// Usage:
//   leptris_diff_libxml2 [--corpus DIR]... [--file FILE]...
//       [--seed N] [--mutants N] [--time SECONDS]
//       [--dispositions FILE] [--report-dir DIR]
//       [--max-input BYTES] [--max-failures N] [--verbose]
//       [--full-dumps]

#include "leptris.h"

#include <libxml/c14n.h>
#include <libxml/parser.h>
#include <libxml/tree.h>
#include <libxml/xpath.h>
#include <libxml/xpathInternals.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <set>
#include <string>
#include <vector>

#ifdef _WIN32
#include <direct.h>
#include <io.h>
#else
#include <dirent.h>
#include <sys/stat.h>
#include <sys/types.h>
#endif

/* ==========================================================================
 * Small utilities
 * ========================================================================== */

static std::string esc(const char* s, size_t n) {
    std::string o;
    o.reserve(n);
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)s[i];
        switch (c) {
            case '\\': o += "\\\\"; break;
            case '\n': o += "\\n"; break;
            case '\r': o += "\\r"; break;
            case '\t': o += "\\t"; break;
            case '"': o += "\\\""; break;
            default:
                if (c < 0x20 || c == 0x7f) {
                    char b[8];
                    snprintf(b, sizeof b, "\\x%02x", c);
                    o += b;
                } else {
                    o += (char)c;
                }
        }
    }
    return o;
}
static std::string esc(const std::string& s) { return esc(s.data(), s.size()); }
static std::string esc(const char* s) { return s ? esc(s, strlen(s)) : std::string("(null)"); }

static std::string truncate_str(const std::string& s, size_t max) {
    if (s.size() <= max) return s;
    return s.substr(0, max) + "...[" + std::to_string(s.size()) + " bytes]";
}

/* ---- SHA-256 (input identity for dispositions / repro names) ---- */
struct Sha256 {
    uint32_t h[8];
    uint64_t len;
    unsigned char buf[64];
    size_t buf_len;

    Sha256() { reset(); }
    void reset() {
        h[0] = 0x6a09e667; h[1] = 0xbb67ae85; h[2] = 0x3c6ef372;
        h[3] = 0xa54ff53a; h[4] = 0x510e527f; h[5] = 0x9b05688c;
        h[6] = 0x1f83d9ab; h[7] = 0x5be0cd19;
        len = 0; buf_len = 0;
    }
    static uint32_t rotr(uint32_t x, int n) {
        return (x >> n) | (x << (32 - n));
    }
    void block(const unsigned char* p) {
        static const uint32_t k[64] = {
            0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,
            0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
            0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,
            0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
            0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,
            0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
            0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,
            0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2};
        uint32_t w[64];
        for (int i = 0; i < 16; i++)
            w[i] = ((uint32_t)p[i*4] << 24) | ((uint32_t)p[i*4+1] << 16) |
                   ((uint32_t)p[i*4+2] << 8) | (uint32_t)p[i*4+3];
        for (int i = 16; i < 64; i++) {
            uint32_t s0 = rotr(w[i-15],7) ^ rotr(w[i-15],18) ^ (w[i-15] >> 3);
            uint32_t s1 = rotr(w[i-2],17) ^ rotr(w[i-2],19) ^ (w[i-2] >> 10);
            w[i] = w[i-16] + s0 + w[i-7] + s1;
        }
        uint32_t a=h[0],b=h[1],c=h[2],d=h[3],e=h[4],f=h[5],g=h[6],hh=h[7];
        for (int i = 0; i < 64; i++) {
            uint32_t S1 = rotr(e,6) ^ rotr(e,11) ^ rotr(e,25);
            uint32_t ch = (e & f) ^ (~e & g);
            uint32_t t1 = hh + S1 + ch + k[i] + w[i];
            uint32_t S0 = rotr(a,2) ^ rotr(a,13) ^ rotr(a,22);
            uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
            uint32_t t2 = S0 + maj;
            hh = g; g = f; f = e; e = d + t1;
            d = c; c = b; b = a; a = t1 + t2;
        }
        h[0]+=a; h[1]+=b; h[2]+=c; h[3]+=d;
        h[4]+=e; h[5]+=f; h[6]+=g; h[7]+=hh;
    }
    void update(const unsigned char* p, size_t n) {
        len += n;
        while (n > 0) {
            size_t take = 64 - buf_len;
            if (take > n) take = n;
            memcpy(buf + buf_len, p, take);
            buf_len += take; p += take; n -= take;
            if (buf_len == 64) { block(buf); buf_len = 0; }
        }
    }
    std::string hex() {
        unsigned char pad[72];
        size_t pad_len = (buf_len < 56) ? (56 - buf_len) : (120 - buf_len);
        memset(pad, 0, pad_len);
        pad[0] = 0x80;
        uint64_t bits = len * 8;
        unsigned char lenb[8];
        for (int i = 0; i < 8; i++) lenb[i] = (unsigned char)(bits >> (56 - i*8));
        update(pad, pad_len);
        update(lenb, 8);
        char out[65];
        for (int i = 0; i < 8; i++)
            snprintf(out + i*8, 9, "%08x", h[i]);
        out[64] = '\0';
        return std::string(out);
    }
};
static std::string sha256_hex(const std::string& s) {
    Sha256 h;
    h.update((const unsigned char*)s.data(), s.size());
    return h.hex();
}

struct Rng {
    uint64_t s;
    explicit Rng(uint64_t seed) : s(seed ? seed : 0x9E3779B97F4A7C15ull) {}
    uint64_t next() {
        uint64_t z = (s += 0x9E3779B97F4A7C15ull);
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
        z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
        return z ^ (z >> 31);
    }
    size_t below(size_t n) { return n ? (size_t)(next() % n) : 0; }
    unsigned char byte() { return (unsigned char)(next() >> 24); }
};
static uint64_t mix64(uint64_t x) {
    x += 0x9E3779B97F4A7C15ull;
    x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ull;
    x = (x ^ (x >> 27)) * 0x94D049BB133111EBull;
    return x ^ (x >> 31);
}

static bool read_file(const std::string& path, std::string* out) {
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return false;
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return false; }
    long sz = ftell(f);
    if (sz < 0) { fclose(f); return false; }
    if (fseek(f, 0, SEEK_SET) != 0) { fclose(f); return false; }
    out->resize((size_t)sz);
    size_t rd = sz > 0 ? fread(&(*out)[0], 1, (size_t)sz, f) : 0;
    out->resize(rd);
    fclose(f);
    return true;
}

static bool write_file(const std::string& path, const std::string& data) {
    FILE* f = fopen(path.c_str(), "wb");
    if (!f) return false;
    if (!data.empty()) fwrite(data.data(), 1, data.size(), f);
    fclose(f);
    return true;
}

static bool is_regular_file(const std::string& path) {
#ifdef _WIN32
    return true;
#else
    struct stat st;
    return stat(path.c_str(), &st) == 0 && S_ISREG(st.st_mode);
#endif
}

static void mkdir_p(const std::string& dir) {
    if (dir.empty()) return;
    std::string cur;
    for (size_t i = 0; i < dir.size(); i++) {
        cur += dir[i];
        if (dir[i] == '/' || i + 1 == dir.size()) {
            if (cur.size() > 1)
#ifdef _WIN32
                _mkdir(cur.c_str());
#else
                mkdir(cur.c_str(), 0755);
#endif
        }
    }
}

static void list_dir_recursive(const std::string& dir, std::vector<std::string>* out) {
#ifdef _WIN32
    (void)dir; (void)out;
#else
    DIR* d = opendir(dir.c_str());
    if (!d) return;
    std::vector<std::string> names;
    while (struct dirent* e = readdir(d)) {
        if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0) continue;
        names.push_back(e->d_name);
    }
    closedir(d);
    std::sort(names.begin(), names.end());
    for (const std::string& n : names) {
        std::string p = dir + "/" + n;
        if (is_regular_file(p)) {
            out->push_back(p);
        } else {
            list_dir_recursive(p, out);
        }
    }
#endif
}

/* ==========================================================================
 * libxml2 parse wrapper (quiet, guarded, error-class capture)
 * ========================================================================== */

struct LxErrEntry {
    int level;
    int domain;
    int code;
    int line;
    int col;
    std::string message;
};
static std::vector<LxErrEntry> g_lx_errs;

static void lx_structured_error(void* /*user*/, const xmlError* e) {
    if (!e) return;
    if (g_lx_errs.size() >= 16) return;
    LxErrEntry x;
    x.level = e->level;
    x.domain = e->domain;
    x.code = e->code;
    x.line = e->line;
    x.col = e->int2;
    if (e->message) {
        x.message = e->message;
        while (!x.message.empty() &&
               (x.message.back() == '\n' || x.message.back() == '\r'))
            x.message.pop_back();
    }
    g_lx_errs.push_back(x);
}
static void lx_generic_error(void* /*ctx*/, const char* /*msg*/, ...) {}

/* Refuse every external entity / DTD fetch: mutated inputs must never
 * touch the filesystem or network. libxml2 then treats the external
 * reference as unresolvable (a parse error / empty), deterministically. */
static xmlParserInputPtr lx_deny_loader(const char* /*URL*/,
                                        const char* /*ID*/,
                                        xmlParserCtxtPtr /*ctxt*/) {
    return NULL;
}

/* Input features that identify accepted divergence classes which have
 * no libxml2 error code to key on. */
static bool feature_dtd_entity_markup(const std::string& in) {
    /* An internal entity declaration whose replacement text can carry
     * markup: raw '<' in the value, or a character reference to '<'
     * (leptris expands the replacement text as content since #2544;
     * libxml2 with XML_PARSE_NOENT re-parses it too, keeping a mirror
     * subtree under the DTD node — see lx_dtd_mirror_elements). */
    size_t pos = 0;
    while ((pos = in.find("<!ENTITY", pos)) != std::string::npos) {
        size_t i = pos + 8;
        while (i < in.size() && (unsigned char)in[i] <= ' ') i++;
        while (i < in.size() && (unsigned char)in[i] > ' ' && in[i] != '"' &&
               in[i] != '\'' && in[i] != '>')
            i++;
        while (i < in.size() && (unsigned char)in[i] <= ' ') i++;
        if (i < in.size() && (in[i] == '"' || in[i] == '\'')) {
            char q = in[i++];
            size_t start = i;
            while (i < in.size() && in[i] != q) i++;
            std::string val = in.substr(start, i - start);
            if (val.find('<') != std::string::npos) return true;
            if (val.find("&#60;") != std::string::npos ||
                val.find("&#x3c;") != std::string::npos ||
                val.find("&#x3C;") != std::string::npos ||
                val.find("&#X3c;") != std::string::npos ||
                val.find("&#X3C;") != std::string::npos ||
                val.find("&lt;") != std::string::npos)
                return true;
        }
        pos = i + 1;
    }
    return false;
}

/* libxml2 reports a DTD / DOCTYPE syntax error: the first fatal/error
 * position falls inside a <!DOCTYPE ...> declaration span (including
 * its internal subset). Used to class strict mismatches where leptris
 * does not validate the internal subset yet (follow-up issue). */
static size_t offset_of_line_col(const std::string& in, int line, int col) {
    size_t off = 0;
    for (int l = 1; l < line && off < in.size(); l++) {
        size_t nl = in.find('\n', off);
        if (nl == std::string::npos) return in.size();
        off = nl + 1;
    }
    if (col > 0) off += (size_t)(col - 1);
    return off > in.size() ? in.size() : off;
}

static bool offset_in_doctype(const std::string& in, size_t off) {
    size_t p = 0;
    while ((p = in.find("<!DOCTYPE", p)) != std::string::npos) {
        size_t e = p + 9;
        char quote = 0;
        int depth = 0;
        while (e < in.size()) {
            char c = in[e];
            if (quote) {
                if (c == quote) quote = 0;
            } else if (c == '"' || c == '\'') {
                quote = c;
            } else if (c == '[') {
                depth++;
            } else if (c == ']') {
                if (depth > 0) depth--;
            } else if (c == '>' && depth == 0) {
                e++;
                break;
            }
            e++;
        }
        if (e >= in.size()) return off >= p;   /* unterminated DOCTYPE */
        if (off >= p && off < e) return true;
        p = e;
    }
    return false;
}

static bool feature_dtd_syntax(const std::string& in) {
    for (const LxErrEntry& e : g_lx_errs) {
        if (e.level != XML_ERR_FATAL && e.level != XML_ERR_ERROR) continue;
        size_t off = offset_of_line_col(in, e.line, e.col);
        if (offset_in_doctype(in, off)) return true;
    }
    return false;
}

static bool feature_doctype_missing_s(const std::string& in) {
    /* `<!DOCTYPEcr ...>`: libxml2 accepts the missing S after DOCTYPE
     * (lenient); XML 1.0 §2.8 requires S, and leptris rejects it. */
    size_t p = 0;
    while ((p = in.find("<!DOCTYPE", p)) != std::string::npos) {
        size_t q = p + 9;
        if (q < in.size() && in[q] != '>' && (unsigned char)in[q] > ' ')
            return true;
        p = q;
    }
    return false;
}

struct ParseInfo {
    bool ok = false;
    std::vector<std::string> class_keys;
    std::string first_error;   /* libxml2 message, or leptris status text */
};

static void lx_collect_classes(ParseInfo* info) {
    std::set<std::string> seen;
    for (const LxErrEntry& e : g_lx_errs) {
        if (e.level != XML_ERR_FATAL && e.level != XML_ERR_ERROR) continue;
        const char* lvl = (e.level == XML_ERR_FATAL) ? "libxml2-fatal"
                                                    : "libxml2-error";
        std::string key = std::string(lvl) + ":" + std::to_string(e.domain) +
                          ":" + std::to_string(e.code);
        if (seen.insert(key).second) {
            info->class_keys.push_back(key);
            if (info->first_error.empty() && !e.message.empty())
                info->first_error = e.message;
        }
    }
}

static xmlDocPtr lx_parse(const std::string& in, bool recover, ParseInfo* info,
                          const std::string& input_sha) {
    (void)input_sha;
    g_lx_errs.clear();
    int opts = XML_PARSE_NONET | XML_PARSE_NOENT;
    if (recover) opts |= XML_PARSE_RECOVER;
    xmlDocPtr d = xmlReadMemory(in.data(), (int)in.size(), "in.xml", NULL, opts);
    info->ok = (d != NULL);
    lx_collect_classes(info);
    if (feature_dtd_syntax(in))
        info->class_keys.push_back("feature:dtd-syntax");
    if (feature_doctype_missing_s(in))
        info->class_keys.push_back("feature:doctype-missing-s");
    if (info->ok && feature_dtd_entity_markup(in))
        info->class_keys.push_back("feature:dtd-entity-markup");
    return d;
}

/* libxml2 with XML_PARSE_NOENT duplicates the parsed markup of an
 * internal entity's replacement text under the document's DTD node
 * (XML_DTD_NODE > XML_ENTITY_DECL > element children). Its XPath
 * `preceding` axis walks that mirror subtree while child/descendant
 * axes (name and wildcard descent) do not, so preceding counts exceed
 * the spec tree by the mirror element count. Returns the number of
 * mirror element
 * nodes under DTD entity declarations (0 for a normal document). */
static size_t lx_dtd_mirror_elements_walk(xmlNodePtr n) {
    size_t c = 0;
    for (; n; n = n->next) {
        if (n->type == XML_ELEMENT_NODE) c++;
        c += lx_dtd_mirror_elements_walk(n->children);
    }
    return c;
}
static size_t lx_dtd_mirror_elements(xmlDocPtr doc) {
    if (!doc) return 0;
    size_t c = 0;
    for (xmlNodePtr n = doc->children; n; n = n->next) {
        if (n->type != XML_DTD_NODE) continue;
        for (xmlNodePtr e = n->children; e; e = e->next) {
            if (e->type == XML_ENTITY_DECL)
                c += lx_dtd_mirror_elements_walk(e->children);
        }
    }
    return c;
}

static LeptrisDocument lp_parse(const std::string& in, bool recover,
                                LeptrisStatus* st) {
    /* The canonical public entry does encoding detection/conversion
     * (leptris_parse_string). A strictly-valid document has the same
     * tree in recover mode, so it serves both stages; a strict failure
     * in recover mode takes the #547 options contract (structural
     * recovery via LEPTRIS_PARSE_RECOVER, with an empty rootless
     * document returned when the input is unrecoverable). */
    LeptrisDocument doc = leptris_parse_string(in.data(), in.size(), st);
    if (doc || !recover) return doc;
    LeptrisParseOptions opts;
    memset(&opts, 0, sizeof(opts));
    opts.strict_mode = -1;   /* keep the thread default */
    opts.recover = 1;
    return leptris_parse_string_ex(in.data(), in.size(), &opts, st);
}

/* ==========================================================================
 * Tree-shape dump (recover mode)
 *
 * Format (one node construct per line, unambiguous):
 *   E(<qname>|<uri>) NS(<prefix>=<uri>)... A(<qname>|<uri>="<value>")...
 *   T"<text>"            (adjacent TEXT nodes merged)
 *   C"<cdata>"  M"<comment>"  P<target>="<data>"
 *   &<entity>;
 *   /E
 * Namespace declarations and attributes are sorted; URI is "" when
 * absent. Document-level children are included; DOCTYPE and the XML
 * declaration are not tree shape.
 * ========================================================================== */

static std::string lx_qname(xmlNodePtr n) {
    std::string q;
    if (n->ns && n->ns->prefix) { q += (const char*)n->ns->prefix; q += ":"; }
    if (n->name) q += (const char*)n->name;
    return q;
}
static std::string lx_uri(xmlNodePtr n) {
    return (n->ns && n->ns->href) ? std::string((const char*)n->ns->href)
                                  : std::string();
}
static std::string lx_attr_qname(xmlAttrPtr a) {
    std::string q;
    if (a->ns && a->ns->prefix) { q += (const char*)a->ns->prefix; q += ":"; }
    if (a->name) q += (const char*)a->name;
    return q;
}
static std::string lx_attr_uri(xmlAttrPtr a) {
    return (a->ns && a->ns->href) ? std::string((const char*)a->ns->href)
                                  : std::string();
}

static void lx_dump_node(xmlNodePtr n, std::string& out);
static void lx_dump_children(xmlNodePtr first, std::string& out) {
    std::string pending_text;
    auto flush_text = [&]() {
        if (!pending_text.empty()) {
            out += "T\"" + esc(pending_text) + "\"\n";
            pending_text.clear();
        }
    };
    for (xmlNodePtr n = first; n; n = n->next) {
        switch (n->type) {
            case XML_TEXT_NODE:
                pending_text += (const char*)(n->content ? n->content
                                                         : (const xmlChar*)"");
                break;
            case XML_CDATA_SECTION_NODE:
                flush_text();
                out += "C\"" +
                       esc((const char*)(n->content ? n->content
                                                    : (const xmlChar*)"")) +
                       "\"\n";
                break;
            case XML_ELEMENT_NODE:
                flush_text();
                lx_dump_node(n, out);
                break;
            case XML_COMMENT_NODE:
                flush_text();
                out += "M\"" +
                       esc((const char*)(n->content ? n->content
                                                    : (const xmlChar*)"")) +
                       "\"\n";
                break;
            case XML_PI_NODE:
                flush_text();
                out += "P" +
                       std::string((const char*)(n->name ? n->name
                                                         : (const xmlChar*)"")) +
                       "=\"" +
                       esc((const char*)(n->content ? n->content
                                                    : (const xmlChar*)"")) +
                       "\"\n";
                break;
            case XML_ENTITY_REF_NODE:
                flush_text();
                out += "&" +
                       std::string((const char*)(n->name ? n->name
                                                         : (const xmlChar*)"")) +
                       ";\n";
                break;
            case XML_DTD_NODE:
            case XML_DOCUMENT_TYPE_NODE:
            case XML_ENTITY_DECL:
                break;
            default:
                flush_text();
                out += "?type=" + std::to_string((int)n->type) + "\n";
                break;
        }
    }
    flush_text();
}

static void lx_dump_node(xmlNodePtr n, std::string& out) {
    out += "E(" + esc(lx_qname(n)) + "|" + esc(lx_uri(n)) + ")";
    std::vector<std::pair<std::string, std::string>> ns;
    for (xmlNsPtr d = n->nsDef; d; d = d->next) {
        ns.push_back({d->prefix ? std::string((const char*)d->prefix)
                                : std::string(),
                      d->href ? std::string((const char*)d->href)
                              : std::string()});
    }
    std::sort(ns.begin(), ns.end());
    for (auto& p : ns)
        out += " NS(" + esc(p.first) + "=" + esc(p.second) + ")";
    std::vector<std::string> attrs;
    for (xmlAttrPtr a = n->properties; a; a = a->next) {
        xmlChar* v = xmlNodeGetContent((xmlNodePtr)a);
        std::string val = v ? std::string((const char*)v) : std::string();
        if (v) xmlFree(v);
        attrs.push_back("A(" + esc(lx_attr_qname(a)) + "|" +
                        esc(lx_attr_uri(a)) + "=\"" + esc(val) + "\")");
    }
    std::sort(attrs.begin(), attrs.end());
    for (auto& s : attrs) out += " " + s;
    out += "\n";
    lx_dump_children(n->children, out);
    out += "/E\n";
}

static std::string lx_tree_dump(xmlDocPtr doc) {
    std::string out;
    if (!doc) return out;   /* no tree */
    lx_dump_children(doc->children, out);
    return out;
}

/* ---- leptris dump ---- */

static std::string lp_qname(LeptrisElement e) {
    const char* local = NULL, *pfx = NULL, *uri = NULL;
    leptris_element_expanded_name(e, &local, &pfx, &uri);
    std::string q;
    if (pfx && *pfx) { q += pfx; q += ":"; }
    q += local ? local : "";
    return q;
}
static std::string lp_uri(LeptrisElement e) {
    const char* local = NULL, *pfx = NULL, *uri = NULL;
    leptris_element_expanded_name(e, &local, &pfx, &uri);
    return uri ? uri : "";
}

static void lp_dump_node(LeptrisNodeRef c, std::string& out);
static void lp_dump_children(LeptrisNodeRef first, std::string& out) {
    std::string pending_text;
    auto flush_text = [&]() {
        if (!pending_text.empty()) {
            out += "T\"" + esc(pending_text) + "\"\n";
            pending_text.clear();
        }
    };
    for (LeptrisNodeRef c = first; c; c = leptris_node_next_sibling(c)) {
        int t = leptris_node_get_type(c);
        switch (t) {
            case LEPTRIS_NODE_TYPE_TEXT: {
                const char* s = leptris_text_node_get_content(c);
                pending_text += s ? s : "";
                break;
            }
            case LEPTRIS_NODE_TYPE_CDATA:
                flush_text();
                out += "C\"" + esc(leptris_cdata_node_get_content(c)) + "\"\n";
                break;
            case LEPTRIS_NODE_TYPE_ELEMENT:
                flush_text();
                lp_dump_node(c, out);
                break;
            case LEPTRIS_NODE_TYPE_COMMENT:
                flush_text();
                out += "M\"" + esc(leptris_comment_node_get_content(c)) +
                       "\"\n";
                break;
            case LEPTRIS_NODE_TYPE_PI:
                flush_text();
                out += "P" + esc(leptris_pi_node_get_target(c)) + "=\"" +
                       esc(leptris_pi_node_get_data(c)) + "\"\n";
                break;
            case LEPTRIS_NODE_TYPE_ENTITY_REF: {
                flush_text();
                const char* nm = leptris_entity_ref_node_name(c);
                out += "&" + std::string(nm ? nm : "") + ";\n";
                break;
            }
            case LEPTRIS_NODE_TYPE_DOCTYPE:
                break;
            default:
                flush_text();
                out += "?type=" + std::to_string(t) + "\n";
                break;
        }
    }
    flush_text();
}

static void lp_dump_node(LeptrisNodeRef c, std::string& out) {
    LeptrisElement e = leptris_node_as_element(c);
    out += "E(" + esc(lp_qname(e)) + "|" + esc(lp_uri(e)) + ")";
    size_t ns_count = leptris_element_namespace_count(e);
    std::vector<std::pair<std::string, std::string>> ns;
    for (size_t i = 0; i < ns_count; i++) {
        const char* p = leptris_element_namespace_decl_prefix(e, i);
        const char* u = leptris_element_namespace_decl_uri(e, i);
        ns.push_back({p ? std::string(p) : std::string(),
                      u ? std::string(u) : std::string()});
    }
    std::sort(ns.begin(), ns.end());
    for (auto& p : ns)
        out += " NS(" + esc(p.first) + "=" + esc(p.second) + ")";
    std::vector<std::string> attrs;
    for (LeptrisAttribute a = leptris_element_first_attribute(e); a;
         a = leptris_attribute_next(a)) {
        const char* an = leptris_attribute_get_name(a);
        const char* av = leptris_attribute_get_value(e, a);
        const char* au = leptris_attribute_namespace_uri(a);
        attrs.push_back("A(" + esc(an) + "|" + esc(au ? au : "") + "=\"" +
                        esc(av) + "\")");
    }
    std::sort(attrs.begin(), attrs.end());
    for (auto& s : attrs) out += " " + s;
    out += "\n";
    lp_dump_children(leptris_node_first_child(c), out);
    out += "/E\n";
}

static std::string lp_tree_dump(LeptrisDocument doc) {
    std::string out;
    if (!doc) return out;   /* no tree */
    LeptrisNodeRef dn = leptris_document_node(doc);
    if (!dn) return out;
    lp_dump_children(leptris_node_first_child(dn), out);
    return out;
}

/* Does the document node carry a direct TEXT child (top-level
 * whitespace after a prolog comment, #580/bug-195)? libxml2 omits
 * Misc whitespace outside the root, so XPath / string-value and
 * //node() counts diverge on these documents. */
static bool lp_has_doc_level_text(LeptrisDocument doc) {
    if (!doc) return false;
    LeptrisNodeRef dn = leptris_document_node(doc);
    if (!dn) return false;
    for (LeptrisNodeRef c = leptris_node_first_child(dn); c;
         c = leptris_node_next_sibling(c)) {
        if (leptris_node_get_type(c) == LEPTRIS_NODE_TYPE_TEXT) return true;
    }
    return false;
}

/* Classify a recover-mode tree divergence for dispositions. Recover
 * semantics are implementation heuristics (XML 1.0 does not define
 * them), so each class names the kind of heuristic difference:
 *   leptris-empty        #547 empty-document fallback (still-fatal)
 *   libxml2-empty        libxml2 produced no tree, leptris recovered one
 *   libxml2-keeps-text   libxml2 kept malformed markup as text
 *   leptris-keeps-text   leptris kept text libxml2 dropped
 *   text-content-diff    both kept text, different bytes (entity/refs)
 *   element-line-diff    element/attribute/namespace line differs
 *   structure-diff       any other structural difference
 */
static void first_diff_lines(const std::string& a, const std::string& b,
                             std::string* la, std::string* lb) {
    size_t ia = 0, ib = 0;
    while (true) {
        size_t ea = a.find('\n', ia);
        size_t eb = b.find('\n', ib);
        std::string sa = (ea == std::string::npos) ? a.substr(ia)
                                                   : a.substr(ia, ea - ia);
        std::string sb = (eb == std::string::npos) ? b.substr(ib)
                                                   : b.substr(ib, eb - ib);
        if (sa != sb || ea == std::string::npos || eb == std::string::npos) {
            *la = sa;
            *lb = sb;
            return;
        }
        ia = ea + 1;
        ib = eb + 1;
    }
}

static std::string classify_recover_diff(const std::string& ld,
                                         const std::string& pd) {
    if (ld.empty() && !pd.empty()) return "recover:libxml2-empty";
    if (!ld.empty() && pd.empty()) return "recover:leptris-empty";
    std::string a, b;
    first_diff_lines(ld, pd, &a, &b);
    bool a_text = a.compare(0, 2, "T\"") == 0;
    bool b_text = b.compare(0, 2, "T\"") == 0;
    if (a_text && b_text) return "recover:text-content-diff";
    if (a_text) return "recover:libxml2-keeps-text";
    if (b_text) return "recover:leptris-keeps-text";
    if (a.compare(0, 2, "E(") == 0 && b.compare(0, 2, "E(") == 0)
        return "recover:element-line-diff";
    if (a.compare(0, 1, "P") == 0 || b.compare(0, 1, "P") == 0)
        return "recover:pi-content-diff";
    if (a.compare(0, 2, "/E") == 0 || b.compare(0, 2, "/E") == 0)
        return "recover:nesting-diff";
    bool a_m = a.compare(0, 2, "M\"") == 0;
    bool b_m = b.compare(0, 2, "M\"") == 0;
    bool a_c = a.compare(0, 2, "C\"") == 0;
    bool b_c = b.compare(0, 2, "C\"") == 0;
    if ((a_m && !b_m) || (b_m && !a_m) || (a_c && !b_c) || (b_c && !a_c))
        return "recover:document-structure-diff";
    if (a.empty() || b.empty())
        return "recover:document-structure-diff";
    return "recover:structure-diff";
}

/* First differing line between two dumps — compact triage summary. */
static std::string dump_diff_summary(const std::string& a, const std::string& b) {
    size_t ia = 0, ib = 0, la = 1, lb = 1;
    while (true) {
        size_t ea = a.find('\n', ia);
        size_t eb = b.find('\n', ib);
        std::string sa = (ea == std::string::npos) ? a.substr(ia)
                                                   : a.substr(ia, ea - ia);
        std::string sb = (eb == std::string::npos) ? b.substr(ib)
                                                   : b.substr(ib, eb - ib);
        if (sa != sb || ea == std::string::npos || eb == std::string::npos) {
            if (sa != sb) {
                return "line " + std::to_string(la) +
                       ": libxml2=[" + truncate_str(sa, 240) +
                       "] leptris=[" + truncate_str(sb, 240) + "]";
            }
            break;
        }
        if (ea == std::string::npos || eb == std::string::npos) break;
        ia = ea + 1; ib = eb + 1; la++; lb++;
    }
    return "dumps differ in length";
}

/* ==========================================================================
 * XPath comparison
 * ========================================================================== */

static const char* const kQueries[] = {
    "/", "/*", "//*", "//node()",
    "count(//*)", "count(//node())", "count(//@*)", "count(//text())",
    "count(//comment())", "count(//processing-instruction())",
    "//text()", "//comment()", "//processing-instruction()", "//@*",
    "string(/*)", "string(/)", "name(/*)", "local-name(/*)",
    "namespace-uri(/*)",
    "count(//*[@id])", "//*[@id]", "//*[@id='1']", "//*[@id!='1']",
    "//*[1]", "//*[2]", "//*[last()]", "//*[position()=2]",
    "//*[position()=last()]", "//*[@id][1]", "//*[@id][last()]",
    "//* | //@*", "//*[@*]", "//*[not(*)]", "//*[text()]",
    "//*[contains(., 'a')]", "count(//*[contains(., 'a')])",
    "//a", "//b", "//item", "//leaf", "//node", "//r",
    "//a[1]", "//a[last()]", "//a[position()=2]", "//item[1]",
    "count(//a/following-sibling::*)", "count(//a/preceding-sibling::*)",
    "count(//*[ancestor::*])", "count(//*[descendant::*])",
    "count(//a/ancestor::*)", "count(//a/descendant::*)",
    "count(//a/following::*)", "count(//a/preceding::*)",
    "sum(//@n)", "sum(//*)", "number(//@n)", "number(//*)",
    "boolean(//*)", "boolean(//nope)",
    "//*/@*", "string(//*)", "string(//@id)", "string(//text())",
    "normalize-space(string(/*))", "string-length(string(/*))",
    "concat(name(/*), '-', count(//*))",
    "substring('12345', 2, 3)", "substring-before('a:b', ':')",
    "substring-after('a:b', ':')", "translate('abc', 'abc', 'ABC')",
    "contains('abc', 'b')", "starts-with('abc', 'a')",
    "1 + 2 * 3", "1 div 3", "10 mod 3", "-5 + 2",
    "floor(1.5) + ceiling(1.2) + round(2.5)",
    "true() and not(false())", "1 = 1", "1 != 2", "'a' < 'b'",
    "//*[string-length(@id) > 0]", "//*[starts-with(name(), 'a')]",
    "//a[1]/following-sibling::*", "count(//*[@id and @kind])",
    "//*[@id]/@id", "//@id", "//a/@*", "//@*[.='1']",
    "count(//*[local-name()='item'])", "//*[local-name()='leaf']",
    "count(//*[parent::*])", "count(//*[self::*])",
};

struct NsBinding {
    std::string prefix;
    std::string uri;
};

/* Collect the document's non-empty prefixed namespace declarations
 * (document order, first binding per prefix wins). Used identically
 * on both engines as the XPath host namespace context. */
static void lp_collect_bindings_rec(LeptrisNodeRef n,
                                    std::vector<NsBinding>* out,
                                    std::set<std::string>* seen) {
    for (LeptrisNodeRef c = n; c; c = leptris_node_next_sibling(c)) {
        if (leptris_node_get_type(c) != LEPTRIS_NODE_TYPE_ELEMENT) continue;
        LeptrisElement e = leptris_node_as_element(c);
        size_t count = leptris_element_namespace_count(e);
        for (size_t i = 0; i < count; i++) {
            const char* p = leptris_element_namespace_decl_prefix(e, i);
            const char* u = leptris_element_namespace_decl_uri(e, i);
            if (!p || !*p || !u || !*u) continue;
            if (strcmp(p, "xml") == 0) continue;
            if (seen->insert(p).second)
                out->push_back({p, u});
        }
        lp_collect_bindings_rec(leptris_node_first_child(c), out, seen);
    }
}
static std::vector<NsBinding> lp_collect_bindings(LeptrisDocument doc) {
    std::vector<NsBinding> out;
    std::set<std::string> seen;
    if (!doc) return out;
    LeptrisNodeRef dn = leptris_document_node(doc);
    if (dn) lp_collect_bindings_rec(leptris_node_first_child(dn), &out, &seen);
    return out;
}

struct XResult {
    bool ok = false;
    std::string type;                  /* nodeset|boolean|number|string|other */
    std::vector<std::string> nodes;    /* path=escaped-value */
    double number = 0.0;
    std::string scalar;                /* boolean/string rendering */
    std::string string_conv;           /* nodeset string conversion */
};

static bool num_equal(double a, double b) {
    if (std::isnan(a) && std::isnan(b)) return true;
    return a == b;
}

static std::string fmt_num(double d) {
    char b[64];
    if (std::isnan(d)) return "NaN";
    if (std::isinf(d)) return d > 0 ? "Inf" : "-Inf";
    snprintf(b, sizeof b, "%.17g", d);
    return b;
}

/* ---- per-document node index (path identity) ---- */

typedef std::map<const void*, std::string> NodeIndex;

static void lx_index_children(xmlNodePtr first, const std::string& ppath,
                              NodeIndex* idx) {
    std::map<std::string, size_t> elem_counts;
    size_t text_count = 0, comment_count = 0, pi_count = 0;
    for (xmlNodePtr n = first; n; n = n->next) {
        switch (n->type) {
            case XML_ELEMENT_NODE: {
                std::string q = lx_qname(n);
                size_t i = ++elem_counts[q];
                std::string p = ppath + "/" + q + "[" + std::to_string(i) + "]";
                (*idx)[(const void*)n] = p;
                lx_index_children(n->children, p, idx);
                break;
            }
            case XML_TEXT_NODE:
            case XML_CDATA_SECTION_NODE: {
                size_t i = ++text_count;
                (*idx)[(const void*)n] =
                    ppath + "/text()[" + std::to_string(i) + "]";
                break;
            }
            case XML_COMMENT_NODE: {
                size_t i = ++comment_count;
                (*idx)[(const void*)n] =
                    ppath + "/comment()[" + std::to_string(i) + "]";
                break;
            }
            case XML_PI_NODE: {
                size_t i = ++pi_count;
                (*idx)[(const void*)n] =
                    ppath + "/processing-instruction()[" + std::to_string(i) +
                    "]";
                break;
            }
            default:
                break;
        }
    }
}
static void lx_index_doc(xmlDocPtr doc, NodeIndex* idx) {
    if (!doc) return;
    (*idx)[(const void*)doc] = "/";
    lx_index_children(doc->children, "", idx);
}

static void lp_index_children(LeptrisNodeRef first, const std::string& ppath,
                              NodeIndex* idx) {
    std::map<std::string, size_t> elem_counts;
    size_t text_count = 0, comment_count = 0, pi_count = 0;
    for (LeptrisNodeRef c = first; c; c = leptris_node_next_sibling(c)) {
        int t = leptris_node_get_type(c);
        switch (t) {
            case LEPTRIS_NODE_TYPE_ELEMENT: {
                std::string q = lp_qname(leptris_node_as_element(c));
                size_t i = ++elem_counts[q];
                std::string p = ppath + "/" + q + "[" + std::to_string(i) + "]";
                (*idx)[(const void*)c] = p;
                lp_index_children(leptris_node_first_child(c), p, idx);
                break;
            }
            case LEPTRIS_NODE_TYPE_TEXT:
            case LEPTRIS_NODE_TYPE_CDATA: {
                size_t i = ++text_count;
                (*idx)[(const void*)c] =
                    ppath + "/text()[" + std::to_string(i) + "]";
                break;
            }
            case LEPTRIS_NODE_TYPE_COMMENT: {
                size_t i = ++comment_count;
                (*idx)[(const void*)c] =
                    ppath + "/comment()[" + std::to_string(i) + "]";
                break;
            }
            case LEPTRIS_NODE_TYPE_PI: {
                size_t i = ++pi_count;
                (*idx)[(const void*)c] =
                    ppath + "/processing-instruction()[" + std::to_string(i) +
                    "]";
                break;
            }
            default:
                break;
        }
    }
}
static void lp_index_doc(LeptrisDocument doc, NodeIndex* idx) {
    if (!doc) return;
    LeptrisNodeRef dn = leptris_document_node(doc);
    if (!dn) return;
    (*idx)[(const void*)dn] = "/";
    lp_index_children(leptris_node_first_child(dn), "", idx);
}

/* ---- node string values (XPath string-value) ---- */

static std::string lx_string_value(xmlNodePtr n) {
    if (!n) return "";
    if (n->type == XML_DOCUMENT_NODE || n->type == XML_HTML_DOCUMENT_NODE) {
        std::string out;
        for (xmlNodePtr c = n->children; c; c = c->next) {
            if (c->type == XML_COMMENT_NODE || c->type == XML_PI_NODE ||
                c->type == XML_DTD_NODE || c->type == XML_ENTITY_DECL)
                continue;
            out += lx_string_value(c);
        }
        return out;
    }
    xmlChar* s = xmlNodeGetContent(n);
    std::string r = s ? std::string((const char*)s) : std::string();
    if (s) xmlFree(s);
    return r;
}

static std::string lp_string_value(LeptrisNodeRef n) {
    if (!n) return "";
    int t = leptris_node_get_type(n);
    if (t == LEPTRIS_NODE_TYPE_ELEMENT)
        return leptris_element_text(leptris_node_as_element(n));
    if (t == LEPTRIS_NODE_TYPE_TEXT || t == LEPTRIS_NODE_TYPE_CDATA) {
        const char* s = leptris_text_node_get_content(n);
        return s ? s : "";
    }
    if (t == LEPTRIS_NODE_TYPE_COMMENT) {
        const char* s = leptris_comment_node_get_content(n);
        return s ? s : "";
    }
    if (t == LEPTRIS_NODE_TYPE_PI) {
        const char* s = leptris_pi_node_get_data(n);
        return s ? s : "";
    }
    if (t == LEPTRIS_NODE_TYPE_DOCUMENT) {
        std::string out;
        for (LeptrisNodeRef c = leptris_node_first_child(n); c;
             c = leptris_node_next_sibling(c)) {
            int ct = leptris_node_get_type(c);
            if (ct == LEPTRIS_NODE_TYPE_COMMENT ||
                ct == LEPTRIS_NODE_TYPE_PI ||
                ct == LEPTRIS_NODE_TYPE_DOCTYPE)
                continue;
            out += lp_string_value(c);
        }
        return out;
    }
    return "";
}

/* ---- XPath sessions ---- */

struct LxXPath {
    xmlXPathContextPtr ctx = NULL;
    explicit LxXPath(xmlDocPtr doc, const std::vector<NsBinding>& bindings) {
        ctx = xmlXPathNewContext(doc);
        if (!ctx) return;
        for (const NsBinding& b : bindings)
            xmlXPathRegisterNs(ctx, (const xmlChar*)b.prefix.c_str(),
                               (const xmlChar*)b.uri.c_str());
    }
    ~LxXPath() { if (ctx) xmlXPathFreeContext(ctx); }
    XResult eval(const char* expr) {
        XResult r;
        if (!ctx) return r;
        xmlXPathObjectPtr o = xmlXPathEvalExpression((const xmlChar*)expr, ctx);
        if (!o) return r;
        r.ok = true;
        switch (o->type) {
            case XPATH_NODESET: {
                r.type = "nodeset";
                xmlNodeSetPtr ns = o->nodesetval;
                if (ns) {
                    for (int i = 0; i < ns->nodeNr; i++) {
                        xmlNodePtr n = ns->nodeTab[i];
                        r.nodes.push_back(
                            lx_result_node_identity(n, m_idx) + "=" +
                            esc(lx_string_value(n)));
                    }
                }
                xmlChar* s = xmlXPathCastToString(o);
                r.string_conv = s ? std::string((const char*)s) : std::string();
                if (s) xmlFree(s);
                break;
            }
            case XPATH_BOOLEAN:
                r.type = "boolean";
                r.number = o->boolval ? 1.0 : 0.0;
                r.scalar = o->boolval ? "true" : "false";
                break;
            case XPATH_NUMBER:
                r.type = "number";
                r.number = o->floatval;
                r.scalar = fmt_num(o->floatval);
                break;
            case XPATH_STRING:
                r.type = "string";
                r.scalar = o->stringval
                               ? std::string((const char*)o->stringval)
                               : std::string();
                break;
            default:
                r.type = "other(" + std::to_string((int)o->type) + ")";
                break;
        }
        xmlXPathFreeObject(o);
        return r;
    }
    NodeIndex m_idx;
    std::map<const void*, std::string> m_attr_owner; /* unused; kept simple */

    static std::string attr_qname(xmlAttrPtr a) { return lx_attr_qname(a); }

    std::string lx_result_node_identity(xmlNodePtr n, const NodeIndex& idx) {
        if (!n) return "?";
        if (n->type == XML_ATTRIBUTE_NODE) {
            auto it = idx.find((const void*)n->parent);
            std::string op = (it != idx.end()) ? it->second : std::string("?");
            return op + "/@" + lx_attr_qname((xmlAttrPtr)n);
        }
        auto it = idx.find((const void*)n);
        if (it != idx.end()) return it->second;
        return "?unknown-node-type=" + std::to_string((int)n->type);
    }
};

struct LpXPath {
    LeptrisDocument doc;
    LeptrisXPathNsSet ns = NULL;
    NodeIndex idx;
    explicit LpXPath(LeptrisDocument d, const std::vector<NsBinding>& bindings)
        : doc(d) {
        lp_index_doc(doc, &idx);
        if (!bindings.empty()) {
            std::vector<const char*> flat;
            for (const NsBinding& b : bindings) {
                flat.push_back(b.prefix.c_str());
                flat.push_back(b.uri.c_str());
            }
            ns = leptris_xpath_ns_set_new_from_pairs(flat.data(), bindings.size());
        }
    }
    ~LpXPath() { if (ns) leptris_xpath_ns_set_free(ns); }
    XResult eval(const char* expr) {
        XResult r;
        LeptrisXPathResult res;
        if (ns)
            res = leptris_xpath_eval_ns(doc, NULL, expr, ns);
        else
            res = leptris_xpath_eval_versioned(doc, NULL, expr,
                                               LEPTRIS_XPATH_10, NULL);
        if (!res) return r;
        r.ok = true;
        LeptrisXPathResultType t = leptris_xpath_result_type(res);
        if (t == LEPTRIS_XPATH_NODESET) {
            r.type = "nodeset";
            size_t n = leptris_xpath_result_count(res);
            for (size_t i = 0; i < n; i++) {
                LeptrisXPathNodeKind k = leptris_xpath_result_node_kind(res, i);
                if (k == LEPTRIS_XPATH_NODE_ATTRIBUTE) {
                    LeptrisElement owner =
                        leptris_xpath_result_node_owner(res, i);
                    const char* nm = leptris_xpath_result_node_name(res, i);
                    const char* v =
                        leptris_xpath_result_node_value(res, i);
                    std::string p = "/?";
                    if (owner) {
                        auto it = idx.find(
                            (const void*)leptris_element_as_node(owner));
                        if (it != idx.end()) p = it->second;
                    }
                    p += "/@" + std::string(nm ? nm : "");
                    r.nodes.push_back(p + "=" + esc(v ? v : ""));
                } else {
                    LeptrisNodeRef node =
                        leptris_xpath_result_get_node(res, i);
                    std::string p = "?";
                    if (node) {
                        auto it = idx.find((const void*)node);
                        if (it != idx.end()) p = it->second;
                        else
                            p = "?unknown-node-type=" +
                                std::to_string(leptris_node_get_type(node));
                    }
                    r.nodes.push_back(
                        p + "=" + esc(lp_string_value(node)));
                }
            }
            char* s = leptris_xpath_result_string(res);
            r.string_conv = s ? std::string(s) : std::string();
            if (s) leptris_free_string(s);
        } else if (t == LEPTRIS_XPATH_BOOLEAN) {
            r.type = "boolean";
            int b = leptris_xpath_result_boolean(res);
            r.number = b ? 1.0 : 0.0;
            r.scalar = b ? "true" : "false";
        } else if (t == LEPTRIS_XPATH_NUMBER) {
            r.type = "number";
            r.number = leptris_xpath_result_number(res);
            r.scalar = fmt_num(r.number);
        } else if (t == LEPTRIS_XPATH_STRING) {
            r.type = "string";
            char* s = leptris_xpath_result_string(res);
            r.scalar = s ? std::string(s) : std::string();
            if (s) leptris_free_string(s);
        } else {
            r.type = "other";
        }
        leptris_xpath_result_free(res);
        return r;
    }
};

/* Returns "" when the results agree, else a short divergence summary. */
static std::string compare_xresults(const XResult& a, const XResult& b) {
    if (a.ok != b.ok)
        return std::string("eval: libxml2=") + (a.ok ? "ok" : "error") +
               " leptris=" + (b.ok ? "ok" : "error");
    if (!a.ok) return "";
    if (a.type != b.type)
        return "type: libxml2=" + a.type + " leptris=" + b.type;
    if (a.type == "nodeset") {
        if (a.nodes != b.nodes) {
            size_t m = std::min(a.nodes.size(), b.nodes.size());
            for (size_t i = 0; i < m; i++) {
                if (a.nodes[i] != b.nodes[i])
                    return "nodes differ at " + std::to_string(i) +
                           ": libxml2=[" + truncate_str(a.nodes[i], 200) +
                           "] leptris=[" + truncate_str(b.nodes[i], 200) +
                           "] (counts " + std::to_string(a.nodes.size()) +
                           " vs " + std::to_string(b.nodes.size()) + ")";
            }
            return "node count: libxml2=" + std::to_string(a.nodes.size()) +
                   " leptris=" + std::to_string(b.nodes.size());
        }
        if (a.string_conv != b.string_conv)
            return "string-value: libxml2=[" + truncate_str(a.string_conv, 200) +
                   "] leptris=[" + truncate_str(b.string_conv, 200) + "]";
        return "";
    }
    if (a.type == "boolean") {
        if (a.scalar != b.scalar)
            return "boolean: libxml2=" + a.scalar + " leptris=" + b.scalar;
        return "";
    }
    if (a.type == "number") {
        if (!num_equal(a.number, b.number))
            return "number: libxml2=" + a.scalar + " leptris=" + b.scalar;
        return "";
    }
    if (a.type == "string") {
        if (a.scalar != b.scalar)
            return "string: libxml2=[" + truncate_str(a.scalar, 200) +
                   "] leptris=[" + truncate_str(b.scalar, 200) + "]";
        return "";
    }
    return "";
}

/* ==========================================================================
 * C14N
 * ========================================================================== */

static std::string lx_c14n(xmlDocPtr doc, bool* ok) {
    *ok = false;
    if (!doc) return "<null>";
    xmlChar* out = NULL;
    int rc = xmlC14NDocDumpMemory(doc, NULL, XML_C14N_1_0, NULL, 0, &out);
    if (rc < 0 || !out) {
        if (out) xmlFree(out);
        return "<libxml2-c14n-error>";
    }
    std::string r((const char*)out, (size_t)rc);
    xmlFree(out);
    *ok = true;
    return r;
}
static std::string lp_c14n(LeptrisDocument doc) {
    if (!doc) return "<null>";
    char* out = leptris_c14n_canonicalize_ex(
        doc, LEPTRIS_C14N_1_0, LEPTRIS_C14N_MODE_CANONICAL, NULL, 0);
    std::string r = out ? std::string(out) : std::string("<leptris-c14n-error>");
    if (out) leptris_free_string(out);
    return r;
}

/* ==========================================================================
 * Dispositions
 * ========================================================================== */

struct Rule {
    std::string stage;
    std::string key;        /* sha256:<hex> | any | class key */
    std::string detail;     /* "*" or stage detail (xpath expr, etc.) */
    std::string disposition;
    std::string reason;
    size_t hits = 0;
};

static std::vector<Rule> g_rules;

struct Mismatch {
    std::string stage;
    std::string detail;
    std::vector<std::string> class_keys;
    std::string summary;
};

static Rule* match_rule(const Mismatch& m, const std::string& sha) {
    for (Rule& r : g_rules) {
        if (r.stage != m.stage) continue;
        bool key_ok = false;
        if (r.key == "any") key_ok = true;
        else if (r.key.rfind("sha256:", 0) == 0)
            key_ok = (r.key == "sha256:" + sha);
        else {
            for (const std::string& k : m.class_keys)
                if (k == r.key) { key_ok = true; break; }
        }
        if (!key_ok) continue;
        if (r.detail != "*" && r.detail != m.detail) continue;
        return &r;
    }
    return NULL;
}

static bool load_dispositions(const std::string& path, std::string* err) {
    std::string data;
    if (!read_file(path, &data)) {
        *err = "cannot read dispositions file: " + path;
        return false;
    }
    size_t line_no = 0;
    size_t pos = 0;
    while (pos <= data.size()) {
        size_t eol = data.find('\n', pos);
        std::string line = (eol == std::string::npos)
                               ? data.substr(pos)
                               : data.substr(pos, eol - pos);
        if (!line.empty() && line.back() == '\r') line.pop_back();
        pos = (eol == std::string::npos) ? data.size() + 1 : eol + 1;
        line_no++;
        if (line.empty() || line[0] == '#') continue;
        std::vector<std::string> cols;
        size_t s = 0;
        while (true) {
            size_t t = line.find('\t', s);
            if (t == std::string::npos) {
                cols.push_back(line.substr(s));
                break;
            }
            cols.push_back(line.substr(s, t - s));
            s = t + 1;
        }
        if (cols.size() != 5) {
            *err = "dispositions line " + std::to_string(line_no) +
                   ": expected 5 tab-separated columns, got " +
                   std::to_string(cols.size());
            return false;
        }
        Rule r;
        r.stage = cols[0];
        r.key = cols[1];
        r.detail = cols[2];
        r.disposition = cols[3];
        r.reason = cols[4];
        if (r.stage != "strict" && r.stage != "recover" &&
            r.stage != "xpath" && r.stage != "c14n") {
            *err = "dispositions line " + std::to_string(line_no) +
                   ": unknown stage '" + r.stage + "'";
            return false;
        }
        g_rules.push_back(r);
    }
    return true;
}

/* ==========================================================================
 * Mutation engine
 * ========================================================================== */

static const char* const kTokens[] = {
    "<", ">", "&", "\"", "'", "/", "?", "!", "[", "]", "-", ":", "=", " ",
    "\n", "\t",
    "<a>", "</a>", "<a/>", "<a b='1'>", "</b>", "<![CDATA[", "]]>", "<!--",
    "-->", "<?pi ", "?>", "<?xml version='1.0'?>", "&amp;", "&lt;", "&foo;",
    "&#65;", "&#x41;", "<!DOCTYPE r [<!ENTITY e 'v'>]>", "<!ENTITY e 'v'>",
    "<!ELEMENT r ANY>", "xmlns:p='urn:x'", "xmlns:p=\"\"", "xmlns='urn:d'",
    "<p:a>", "</p:a>", "<!ATTLIST r a CDATA 'd'>", "<r>", "</r>", "text",
    "&e;", "<!DOCTYPE r>", "<?xml ", "-->", "--", "&#0;", "<![CDATA["
};
static const size_t kTokenCount = sizeof(kTokens) / sizeof(kTokens[0]);

static const char kByteAlphabet[] =
    "<>&\"'/?![]-:= \n\tabcxyzABC0129&;.#_";

static std::string mutate_once(const std::string& in, Rng* rng,
                               size_t max_input) {
    std::string s = in;
    if (s.empty()) {
        s = "<r/>";
        return s;
    }
    int op = (int)rng->below(8);
    switch (op) {
        case 0: { /* replace byte with a random byte */
            size_t pos = rng->below(s.size());
            s[pos] = kByteAlphabet[rng->below(sizeof(kByteAlphabet) - 1)];
            break;
        }
        case 1: { /* insert a token */
            const char* tok = kTokens[rng->below(kTokenCount)];
            size_t pos = rng->below(s.size() + 1);
            s.insert(pos, tok);
            break;
        }
        case 2: { /* delete a range */
            size_t pos = rng->below(s.size());
            size_t n = 1 + rng->below(16);
            if (pos + n > s.size()) n = s.size() - pos;
            s.erase(pos, n);
            break;
        }
        case 3: { /* duplicate a range */
            size_t pos = rng->below(s.size());
            size_t n = 1 + rng->below(32);
            if (pos + n > s.size()) n = s.size() - pos;
            std::string chunk = s.substr(pos, n);
            size_t insert_at = rng->below(s.size() + 1);
            s.insert(insert_at, chunk);
            break;
        }
        case 4: { /* truncate */
            if (s.size() > 1) s.resize(1 + rng->below(s.size() - 1));
            break;
        }
        case 5: { /* replace a range with a token */
            size_t pos = rng->below(s.size());
            size_t n = 1 + rng->below(24);
            if (pos + n > s.size()) n = s.size() - pos;
            s.replace(pos, n, kTokens[rng->below(kTokenCount)]);
            break;
        }
        case 6: { /* byte insert from the alphabet */
            size_t pos = rng->below(s.size() + 1);
            s.insert(pos, 1, kByteAlphabet[rng->below(sizeof(kByteAlphabet) - 1)]);
            break;
        }
        default: { /* swap two bytes */
            if (s.size() >= 2) {
                size_t a = rng->below(s.size());
                size_t b = rng->below(s.size());
                std::swap(s[a], s[b]);
            }
            break;
        }
    }
    if (s.size() > max_input) s.resize(max_input);
    return s;
}

static std::string make_mutant(const std::string& base, uint64_t seed,
                               size_t doc_index, size_t mutant_index,
                               size_t max_input) {
    Rng rng(mix64(seed) ^ mix64(doc_index * 0x9E3779B97F4A7C15ull + 1) ^
            mix64(mutant_index * 0xD1B54A32D192ED03ull + 7));
    std::string s = base;
    int n = 1 + (int)rng.below(4);
    for (int i = 0; i < n; i++) s = mutate_once(s, &rng, max_input);
    return s;
}

/* ==========================================================================
 * Driver
 * ========================================================================== */

struct Config {
    std::vector<std::string> corpora;
    std::vector<std::string> files;
    std::string dispositions;
    std::string report_dir;
    uint64_t seed = 1;
    size_t mutants = 0;
    size_t max_input = 262144;
    size_t max_failures = 50;
    double time_seconds = 0.0;
    bool verbose = false;
    bool full_dumps = false;
};

struct StageStats {
    size_t checked = 0;
    size_t mismatch = 0;
    size_t accepted = 0;
    size_t unexplained = 0;
};

static StageStats g_stage_strict, g_stage_recover, g_stage_xpath, g_stage_c14n;
static size_t g_xpath_evals = 0;
static size_t g_cases = 0;
static size_t g_failures_reported = 0;
static std::vector<std::string> g_report_lines;

static bool report_mismatch(const Config& cfg, const std::string& input,
                            const std::string& sha, const Mismatch& m) {
    Rule* r = match_rule(m, sha);
    if (r) {
        r->hits++;
        return false;
    }
    g_failures_reported++;
    std::string head = "UNEXPLAINED [" + m.stage + "] sha256=" + sha +
                       " detail=" + m.detail + "\n  " + m.summary + "\n";
    if (!m.class_keys.empty()) {
        head += "  classes:";
        for (const std::string& k : m.class_keys) head += " " + k;
        head += "\n";
    }
    if (g_failures_reported <= cfg.max_failures) {
        fputs(head.c_str(), stdout);
        fputs("  input: ", stdout);
        std::string e = esc(truncate_str(input, 400));
        fputs(e.c_str(), stdout);
        fputs("\n", stdout);
    }
    g_report_lines.push_back(head + "  input-bytes=" +
                             std::to_string(input.size()) + "\n");
    if (!cfg.report_dir.empty()) {
        mkdir_p(cfg.report_dir);
        write_file(cfg.report_dir + "/" + sha + ".xml", input);
        g_report_lines.push_back("  repro: " + cfg.report_dir + "/" + sha +
                                 ".xml\n");
    }
    return true;
}

static void check_case(const Config& cfg, const std::string& label,
                       const std::string& input) {
    g_cases++;
    std::string sha = sha256_hex(input);

    ParseInfo lxs_info, lxr_info;
    xmlDocPtr lxs = lx_parse(input, false, &lxs_info, sha);
    xmlDocPtr lxr = lx_parse(input, true, &lxr_info, sha);
    LeptrisStatus lst = LEPTRIS_OK, lstr = LEPTRIS_OK;
    LeptrisDocument lps = lp_parse(input, false, &lst);
    LeptrisDocument lpr = lp_parse(input, true, &lstr);
    bool lp_ok = (lps != NULL);

    /* 1. Strict parse verdict. */
    g_stage_strict.checked++;
    {
        bool lx_ok = (lxs != NULL);
        if (lx_ok != lp_ok) {
            g_stage_strict.mismatch++;
            Mismatch m;
            m.stage = "strict";
            m.detail = std::string("libxml2=") + (lx_ok ? "OK" : "ERR") +
                       ",leptris=" + (lp_ok ? "OK" : "ERR");
            m.class_keys = lxs_info.class_keys;
            if (!lx_ok && lxs_info.first_error.empty() &&
                !g_lx_errs.empty())
                m.class_keys.push_back("libxml2-any");
            if (lx_ok && !lp_ok) m.class_keys.push_back("leptris-reject");
            m.summary = m.detail + "; libxml2-first: " +
                        (lxs_info.first_error.empty()
                             ? std::string("(none)")
                             : lxs_info.first_error);
            if (report_mismatch(cfg, input, sha, m))
                g_stage_strict.unexplained++;
            else
                g_stage_strict.accepted++;
        }
    }

    /* 2. Recover-mode tree shape (every input; the recover contract
     * always yields a tree, empty when unrecoverable). A NULL recover
     * doc on the libxml2 side and a rootless empty document on the
     * leptris side both mean "no tree" and dump identically (empty). */
    {
        g_stage_recover.checked++;
        std::string ld = lx_tree_dump(lxr);
        std::string pd = lp_tree_dump(lpr);
        if (ld != pd) {
            g_stage_recover.mismatch++;
            Mismatch m;
            m.stage = "recover";
            m.detail = "tree-shape";
            m.class_keys = lxs_info.class_keys;
            for (const std::string& k : lxr_info.class_keys)
                m.class_keys.push_back(k);
            /* Recover-tree class names the kind of heuristic
             * divergence (empty-doc fallback vs partial tree vs text). */
            m.class_keys.push_back(classify_recover_diff(ld, pd));
            /* Also recover-parse errors identify the heuristic. */
            if (cfg.full_dumps)
                m.summary = "libxml2-dump=[" + esc(ld) +
                            "] leptris-dump=[" + esc(pd) + "]";
            else
                m.summary = dump_diff_summary(ld, pd);
            if (report_mismatch(cfg, input, sha, m))
                g_stage_recover.unexplained++;
            else
                g_stage_recover.accepted++;
        }
    }

    /* 3 + 4. XPath and C14N on the well-formed contract: only when
     * BOTH engines accepted the input strictly. */
    if (lxs && lps) {
        std::vector<NsBinding> bindings = lp_collect_bindings(lps);

        g_stage_c14n.checked++;
        {
            bool lx_c14n_ok = false;
            std::string lc = lx_c14n(lxs, &lx_c14n_ok);
            std::string pc = lp_c14n(lps);
            if (lc != pc) {
                g_stage_c14n.mismatch++;
                Mismatch m;
                m.stage = "c14n";
                m.detail = "canonical";
                m.class_keys = lxs_info.class_keys;
                m.summary = "libxml2=[" + truncate_str(esc(lc), 400) +
                            "] leptris=[" + truncate_str(esc(pc), 400) + "]";
                if (!lx_c14n_ok) m.class_keys.push_back("libxml2-c14n-error");
                if (report_mismatch(cfg, input, sha, m))
                    g_stage_c14n.unexplained++;
                else
                    g_stage_c14n.accepted++;
            }
        }

        LxXPath lxx(lxs, bindings);
        lx_index_doc(lxs, &lxx.m_idx);
        LpXPath lpx(lps, bindings);

        std::vector<std::string> queries;
        for (const char* q : kQueries) queries.push_back(q);
        size_t nbind = std::min<size_t>(bindings.size(), 4);
        for (size_t i = 0; i < nbind; i++) {
            const std::string& p = bindings[i].prefix;
            queries.push_back("//" + p + ":*");
            queries.push_back("count(//" + p + ":*)");
            queries.push_back("//" + p + ":item");
            queries.push_back("//@" + p + ":*");
        }

        for (const std::string& q : queries) {
            g_stage_xpath.checked++;
            g_xpath_evals++;
            XResult a = lxx.eval(q.c_str());
            XResult b = lpx.eval(q.c_str());
            std::string diff = compare_xresults(a, b);
            if (diff.empty()) continue;
            g_stage_xpath.mismatch++;
            Mismatch m;
            m.stage = "xpath";
            m.detail = q;
            m.class_keys = lxs_info.class_keys;
            if (a.type == "number" && b.type == "number" &&
                a.number == 0.0 && std::isnan(b.number) &&
                (std::signbit(a.number) ||
                 ((q == "sum(//*)" || q == "number(//*)") &&
                  input.find('-') != std::string::npos)))
                m.class_keys.push_back(
                    "libxml2-quirk:negative-zero-number");
            if (a.type == "number" && b.type == "number" &&
                q.find("preceding::") != std::string::npos) {
                size_t mirror = lx_dtd_mirror_elements(lxs);
                if (mirror > 0 &&
                    num_equal(a.number, b.number + (double)mirror))
                    m.class_keys.push_back(
                        "libxml2-quirk:noent-entity-preceding");
            }
            if (lp_has_doc_level_text(lps))
                m.class_keys.push_back("feature:leptris-doc-level-text");
            m.summary = diff;
            if (report_mismatch(cfg, input, sha, m))
                g_stage_xpath.unexplained++;
            else
                g_stage_xpath.accepted++;
        }
    }

    if (cfg.verbose) {
        printf("case %zu [%s] sha=%s strict=%s%s recover=%s\n", g_cases,
               label.c_str(), sha.substr(0, 12).c_str(),
               lxs ? "OK" : "ERR", lp_ok ? "" : " ",
               (lxr || lpr) ? "checked" : "skipped");
        fflush(stdout);
    }

    if (lps) leptris_document_free(lps);
    if (lpr) leptris_document_free(lpr);
    if (lxs) xmlFreeDoc(lxs);
    if (lxr) xmlFreeDoc(lxr);
}

static void usage(FILE* out) {
    fprintf(out,
        "usage: leptris_diff_libxml2 [options]\n"
        "  --corpus DIR       add a seed-corpus directory (repeatable)\n"
        "  --file FILE        add a single seed file (repeatable)\n"
        "  --seed N           PRNG seed for mutations (default 1)\n"
        "  --mutants N        mutants per seed input (default 0)\n"
        "  --time SECONDS     stop starting new cases after N seconds (0=off)\n"
        "  --max-input BYTES  skip/limit inputs above this size (default 262144)\n"
        "  --dispositions F   dispositions TSV (default: bundled)\n"
        "  --report-dir DIR   write repro inputs + mismatch report here\n"
        "  --max-failures N   print at most N unexplained mismatches (default 50)\n"
        "  --verbose          log each case\n"
        "  --full-dumps       print full recover tree dumps in diagnostics\n"
        "  --help             this message\n");
}

int main(int argc, char** argv) {
    Config cfg;
    cfg.dispositions = LEPTRIS_DIFF_LIBXML2_DEFAULT_DISPOSITIONS;
    bool saw_input = false;
    for (int i = 1; i < argc; i++) {
        std::string a = argv[i];
        auto need = [&](const char* name) -> const char* {
            if (i + 1 >= argc) {
                fprintf(stderr, "error: %s needs a value\n", name);
                exit(2);
            }
            return argv[++i];
        };
        if (a == "--corpus") { cfg.corpora.push_back(need("--corpus")); saw_input = true; }
        else if (a == "--file") { cfg.files.push_back(need("--file")); saw_input = true; }
        else if (a == "--seed") { cfg.seed = strtoull(need("--seed"), NULL, 10); }
        else if (a == "--mutants") { cfg.mutants = (size_t)strtoull(need("--mutants"), NULL, 10); }
        else if (a == "--time") { cfg.time_seconds = strtod(need("--time"), NULL); }
        else if (a == "--max-input") { cfg.max_input = (size_t)strtoull(need("--max-input"), NULL, 10); }
        else if (a == "--dispositions") { cfg.dispositions = need("--dispositions"); }
        else if (a == "--report-dir") { cfg.report_dir = need("--report-dir"); }
        else if (a == "--max-failures") { cfg.max_failures = (size_t)strtoull(need("--max-failures"), NULL, 10); }
        else if (a == "--verbose") { cfg.verbose = true; }
        else if (a == "--full-dumps") { cfg.full_dumps = true; }
        else if (a == "--help" || a == "-h") { usage(stdout); return 0; }
        else {
            fprintf(stderr, "error: unknown argument %s\n", argv[i]);
            usage(stderr);
            return 2;
        }
    }

    if (!saw_input) {
        cfg.corpora.push_back(LEPTRIS_DIFF_LIBXML2_DEFAULT_CORPUS);
    }

    std::string derr;
    if (!load_dispositions(cfg.dispositions, &derr)) {
        fprintf(stderr, "error: %s\n", derr.c_str());
        return 2;
    }

    /* Gather seed inputs in a deterministic order. */
    std::vector<std::string> paths;
    for (const std::string& dir : cfg.corpora) list_dir_recursive(dir, &paths);
    for (const std::string& f : cfg.files) paths.push_back(f);
    std::sort(paths.begin(), paths.end());
    paths.erase(std::unique(paths.begin(), paths.end()), paths.end());

    std::vector<std::pair<std::string, std::string>> seeds; /* label, bytes */
    for (const std::string& p : paths) {
        std::string data;
        if (!read_file(p, &data)) continue;
        if (data.size() > cfg.max_input) continue;
        seeds.push_back({p, data});
    }
    if (seeds.empty()) {
        fprintf(stderr, "error: no seed inputs found\n");
        return 2;
    }

    xmlInitParser();
    /* libxml2 2.12+ declares xmlStructuredErrorFunc with a const xmlError*;
     * older releases use xmlErrorPtr (non-const). The ABI is identical, so
     * cast the handler to the header's spelling. */
    xmlSetStructuredErrorFunc(
        NULL, reinterpret_cast<xmlStructuredErrorFunc>(lx_structured_error));
    xmlSetGenericErrorFunc(NULL, lx_generic_error);
    xmlSetExternalEntityLoader(lx_deny_loader);

    auto t0 = std::chrono::steady_clock::now();
    bool stopped_by_time = false;
    size_t cases_start = g_cases;
    for (size_t i = 0; i < seeds.size(); i++) {
        if (cfg.time_seconds > 0.0 && g_cases > cases_start) {
            double el = std::chrono::duration<double>(
                            std::chrono::steady_clock::now() - t0)
                            .count();
            if (el >= cfg.time_seconds) { stopped_by_time = true; break; }
        }
        check_case(cfg, seeds[i].first, seeds[i].second);
        for (size_t j = 0; j < cfg.mutants; j++) {
            if (cfg.time_seconds > 0.0) {
                double el = std::chrono::duration<double>(
                                std::chrono::steady_clock::now() - t0)
                                .count();
                if (el >= cfg.time_seconds) { stopped_by_time = true; break; }
            }
            std::string mut =
                make_mutant(seeds[i].second, cfg.seed, i, j, cfg.max_input);
            check_case(cfg, seeds[i].first + "#mut" + std::to_string(j), mut);
        }
        if (stopped_by_time) break;
    }

    /* Summary */
    size_t total_unexplained = g_stage_strict.unexplained +
                               g_stage_recover.unexplained +
                               g_stage_xpath.unexplained +
                               g_stage_c14n.unexplained;
    printf("leptris_diff_libxml2: seed=%llu seeds=%zu mutants_per_seed=%zu "
           "cases=%zu%s\n",
           (unsigned long long)cfg.seed, seeds.size(), cfg.mutants, g_cases,
           stopped_by_time ? " (time budget reached)" : "");
    printf("  strict : checked=%zu mismatch=%zu accepted=%zu unexplained=%zu\n",
           g_stage_strict.checked, g_stage_strict.mismatch,
           g_stage_strict.accepted, g_stage_strict.unexplained);
    printf("  recover: checked=%zu mismatch=%zu accepted=%zu unexplained=%zu\n",
           g_stage_recover.checked, g_stage_recover.mismatch,
           g_stage_recover.accepted, g_stage_recover.unexplained);
    printf("  xpath  : evals=%zu mismatch=%zu accepted=%zu unexplained=%zu\n",
           g_xpath_evals, g_stage_xpath.mismatch, g_stage_xpath.accepted,
           g_stage_xpath.unexplained);
    printf("  c14n   : checked=%zu mismatch=%zu accepted=%zu unexplained=%zu\n",
           g_stage_c14n.checked, g_stage_c14n.mismatch,
           g_stage_c14n.accepted, g_stage_c14n.unexplained);
    size_t rule_hits = 0;
    for (const Rule& r : g_rules) rule_hits += r.hits;
    printf("  dispositions applied: %zu (rules with hits: ", rule_hits);
    bool first = true;
    for (const Rule& r : g_rules) {
        if (!r.hits) continue;
        if (!first) printf(", ");
        first = false;
        printf("%s/%s=%zu", r.stage.c_str(), r.key.c_str(), r.hits);
    }
    printf(")\n");

    if (!cfg.report_dir.empty() && !g_report_lines.empty()) {
        mkdir_p(cfg.report_dir);
        std::string txt;
        for (const std::string& l : g_report_lines) txt += l;
        write_file(cfg.report_dir + "/mismatches.txt", txt);
    }

    printf("RESULT: %s\n", total_unexplained == 0 ? "PASS" : "FAIL");
    if (total_unexplained > cfg.max_failures) {
        printf("  (%zu unexplained mismatches total; printed first %zu)\n",
               total_unexplained, cfg.max_failures);
    }

    xmlCleanupParser();
    return total_unexplained == 0 ? 0 : 1;
}
