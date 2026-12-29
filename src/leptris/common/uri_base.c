/* common/uri_base.c — RFC 3986 base-URI algebra (#2278). See the
 * header for the contract. The merge is the XInclude implementation
 * (TODO.assemble 03) lifted to its own module so the XPath function
 * library resolves against the same algebra; behavior is unchanged
 * for every caller that already rode it. */

#include "uri_base.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>

#ifdef _WIN32
#include <direct.h>
#elif !defined(__wasm32__)
#include <unistd.h>
#endif

int leptris_uri_is_absolute(const char* s) {
    if (!s) return 0;
    for (const char* p = s; *p; p++) {
        if (*p == ':') return p != s;
        if (*p == '/' || *p == '?' || *p == '#') return 0;
    }
    return 0;
}

void leptris_uri_dir_of(char* out, size_t out_size, const char* uri) {
    if (!out || out_size == 0) return;
    out[0] = 0;
    if (!uri) return;
    const char* slash = strrchr(uri, '/');
    if (!slash) return;
    if (slash == uri) {
        /* the root directory: "/x" lives in "/" */
        if (out_size > 1) {
            out[0] = '/';
            out[1] = 0;
        }
        return;
    }
    size_t bl = (size_t)(slash - uri);
    if (bl >= out_size) bl = out_size - 1;
    memcpy(out, uri, bl);
    out[bl] = 0;
}

/* Rebuild the path segment by segment, dropping "." segments and
 * popping ".." against the last emitted one (RFC 3986 §5.2.4 for the
 * path-only form — no query/fragment here). */
static void remove_dot_segments(char* path) {
    char tmp[8192];
    size_t tl = strlen(path);
    if (tl >= sizeof(tmp)) return; /* oversized: leave as-is */
    memcpy(tmp, path, tl + 1);

    char* out = path;
    size_t out_len = 0;
    const char* r = tmp;
    int absolute = (*r == '/');
    if (absolute) r++;

    while (*r) {
        const char* seg = r;
        while (*r && *r != '/') r++;
        size_t sl = (size_t)(r - seg);
        int had_slash = (*r == '/');
        if (had_slash) r++;

        if (sl == 1 && seg[0] == '.') continue;
        if (sl == 2 && seg[0] == '.' && seg[1] == '.') {
            if (out_len > 0) {
                while (out_len > 0 && out[out_len - 1] != '/') out_len--;
                if (out_len > 0) out_len--; /* the separator itself */
            }
            out[out_len] = 0;
            continue;
        }
        if (out_len == 0) {
            if (absolute) out[out_len++] = '/';
        } else if (out[out_len - 1] != '/') {
            out[out_len++] = '/';
        }
        memcpy(out + out_len, seg, sl);
        out_len += sl;
        out[out_len] = 0;
    }
    if (tl > 0 && tmp[tl - 1] == '/' &&
        !(out_len > 0 && out[out_len - 1] == '/')) {
        if (out_len == 0) {
            if (absolute) out[out_len++] = '/';
        } else if (out[out_len - 1] != '/') {
            out[out_len++] = '/';
        }
        out[out_len] = 0;
    }
}

int leptris_uri_merge(const char* base, const char* ref, char* out,
                      size_t out_size) {
    if (!out || out_size == 0) return 1;
    if (!ref || !ref[0]) {
        snprintf(out, out_size, "%s", base ? base : "");
        return 0;
    }
    if (!base || !base[0] || leptris_uri_is_absolute(ref)) {
        snprintf(out, out_size, "%s", ref);
        return 0;
    }
    /* Filesystem-absolute reference: used as-is (the processor's
     * base is a plain directory prefix, not a URI with authority). */
    if (ref[0] == '/') {
        snprintf(out, out_size, "%s", ref);
        return 0;
    }
    if (strncmp(ref, "//", 2) == 0) {
        /* scheme-relative: reuse the base's scheme */
        const char* colon = strchr(base, ':');
        if (colon) {
            int n = snprintf(out, out_size, "%.*s:%s",
                             (int)(colon - base), base, ref);
            return (n < 0 || (size_t)n >= out_size);
        }
        snprintf(out, out_size, "%s", ref);
        return 0;
    }
    /* The directory merge runs on the base's PATH only: a scheme
     * and authority ("http://host", "C:") stay outside it so the
     * dot-segment rebuild never folds the authority's "//" (the
     * xinclude-era merge collapsed "http://h/d" + "x" into
     * "http:/h/d/x"). Query/fragment are stripped first. */
    const char* bpath = base;
    size_t plen = 0;
    const char* colon = strchr(base, ':');
    if (colon && leptris_uri_is_absolute(base)) {
        const char* p = colon + 1;
        if (p[0] == '/' && p[1] == '/') {
            const char* ps = strchr(p + 2, '/');
            if (ps) {
                plen = (size_t)(ps - base);
                bpath = ps;
            } else {
                /* Authority with an EMPTY path ("http://host"): RFC
                 * 3986 §5.3 merges the reference under "/" — not
                 * concatenated onto the host. */
                plen = (size_t)(p + strlen(p) - base);
                bpath = "/";
            }
        } else {
            plen = (size_t)(p - base);
            bpath = p;
        }
    }
    char base_path[4096];
    snprintf(base_path, sizeof(base_path), "%s", bpath);
    char* cut = strpbrk(base_path, "?#");
    if (cut) *cut = 0;
    char dir[4096];
    leptris_uri_dir_of(dir, sizeof(dir), base_path);
    size_t dl = strlen(dir);
    char joined[8192];
    if (dl == 0)
        snprintf(joined, sizeof(joined), "%s", ref);
    else if (dir[dl - 1] == '/')
        snprintf(joined, sizeof(joined), "%s%s", dir, ref);
    else
        snprintf(joined, sizeof(joined), "%s/%s", dir, ref);
    remove_dot_segments(joined);
    int n = snprintf(out, out_size, "%.*s%s", (int)plen, base, joined);
    return (n < 0 || (size_t)n >= out_size);
}

#ifdef _WIN32
/* '\' is a path separator on Windows and folds to '/'; on POSIX it
 * is an ordinary name character and stays. */
static int is_sep(char c) { return c == '/' || c == '\\'; }
#else
static int is_sep(char c) { return c == '/'; }
#endif

void leptris_uri_normalize_path(const char* in, char* out,
                                size_t out_size) {
    if (!out || out_size == 0) return;
    out[0] = 0;
    if (!in) return;
    const char* r = in;
    size_t o = 0;
    /* The root prefix: a Windows drive root ("C:/"), a UNC lead
     * ("//") or a plain "/". Pops never cut into it. */
    size_t prefix_len = 0;
#ifdef _WIN32
    if (isalpha((unsigned char)r[0]) && r[1] == ':') {
        if (o + 2 < out_size) {
            out[o++] = r[0];
            out[o++] = ':';
        }
        r += 2;
        if (!is_sep(r[0])) {
            /* Drive-relative ("C:foo") or bare ("C:"): the drive's
             * own working directory is not knowable portably — the
             * name as given, separators folded. */
            for (; *r && o + 1 < out_size; r++)
                out[o++] = is_sep(*r) ? '/' : *r;
            out[o] = 0;
            return;
        }
        if (o + 1 < out_size) out[o++] = '/';
        prefix_len = o;
    } else
#endif
    if (is_sep(r[0]) && is_sep(r[1]) && r[2] && !is_sep(r[2])) {
        /* UNC: "//server/share" keeps its double lead */
        if (o + 2 < out_size) {
            out[o++] = '/';
            out[o++] = '/';
        }
        r += 2;
        prefix_len = o;
    } else if (is_sep(r[0])) {
        if (o + 1 < out_size) out[o++] = '/';
        r += 1;
        prefix_len = o;
    }
    /* Segments push onto out; ".." truncates back to the previous
     * separator (never past the prefix), "." drops out. */
    while (*r) {
        while (is_sep(*r)) r++;
        if (!*r) break;
        const char* start = r;
        while (*r && !is_sep(*r)) r++;
        size_t sl = (size_t)(r - start);
        if (sl == 1 && start[0] == '.') continue;
        if (sl == 2 && start[0] == '.' && start[1] == '.') {
            /* pop the last emitted segment: past any trailing
             * separator (so consecutive pops keep going), back to
             * the separator before it — never into the prefix */
            size_t p = o;
            while (p > prefix_len && out[p - 1] == '/') p--;
            while (p > prefix_len && out[p - 1] != '/') p--;
            o = p;
            /* the popped segment's separator goes with it; the
             * root prefix keeps its own */
            if (o > prefix_len && out[o - 1] == '/') o--;
            continue;
        }
        if (o > 0 && out[o - 1] != '/') {
            if (o + 1 >= out_size) break;
            out[o++] = '/';
        }
        if (o + sl >= out_size) break;
        memcpy(out + o, start, sl);
        o += sl;
    }
    if (o == 0 && out_size > 1) out[o++] = '.';
    out[o] = 0;
}

#ifdef _WIN32
static int current_dir(char* buf, size_t size) {
    return _getcwd(buf, (int)size) != NULL;
}
#elif defined(__wasm32__)
static int current_dir(char* buf, size_t size) {
    (void)buf;
    (void)size;
    return 0;
}
#else
static int current_dir(char* buf, size_t size) {
    return getcwd(buf, size) != NULL;
}
#endif

int leptris_uri_from_path(const char* path, char* out, size_t out_size) {
    if (!out || out_size == 0) return 1;
    out[0] = 0;
    if (!path || !*path) return 0;
#ifdef _WIN32
    int abs = is_sep(path[0]) ||
              (isalpha((unsigned char)path[0]) && path[1] == ':' &&
               is_sep(path[2]));
#else
    int abs = path[0] == '/';
#endif
    if (abs) {
        leptris_uri_normalize_path(path, out, out_size);
        return 0;
    }
    char cwd[4096];
    if (!current_dir(cwd, sizeof(cwd))) {
        /* no working directory to ride: the path as given */
        leptris_uri_normalize_path(path, out, out_size);
        return 0;
    }
    char joined[8192];
    int n = snprintf(joined, sizeof(joined), "%s/%s", cwd, path);
    if (n < 0 || (size_t)n >= sizeof(joined)) return 1;
    leptris_uri_normalize_path(joined, out, out_size);
    return 0;
}
