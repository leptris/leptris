/* common/uri_base.h — RFC 3986 base-URI algebra (#2278).
 *
 * ONE implementation of the URI merge every base-URI consumer
 * needs: XInclude's xml:base chase (xinclude.c), fn:base-uri()'s
 * xml:base ladder, and fn:doc()'s relative-reference resolution
 * against the static base URI (functions_ext31.c). Before this
 * module the merge lived as statics inside xinclude.c and the
 * function library had nothing to resolve against at all.
 *
 * Plain-path form throughout: the engine's href consumers
 * (fn:doc, document(), xi:include, xs:include/import) all hand
 * filesystem paths to fopen(), so a document URI is the resolved
 * path, never a file: URL — introducing the scheme here would
 * break every one of those concatenating consumers. */
#ifndef LEPTRIS_COMMON_URI_BASE_H
#define LEPTRIS_COMMON_URI_BASE_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Does s carry a URI scheme (RFC 3986: ALPHA *( ALPHA / DIGIT /
 * "+" / "-" / "." ) ":")? A ':' past a '/', '?' or '#' is a path
 * character, not a scheme separator. */
int leptris_uri_is_absolute(const char* s);

/* The directory prefix of uri — everything before the last '/';
 * "" when the URI carries none. */
void leptris_uri_dir_of(char* out, size_t out_size, const char* uri);

/* RFC 3986 §5.2: merge ref over base. An absolute ref replaces the
 * base; a root-relative ref ("/x") is used as-is (the processor's
 * bases are plain paths without an authority component); otherwise
 * the reference rides the base's path directory with its
 * dot-segments removed (§5.2.4). An empty ref answers the base
 * itself. Returns 0, or non-zero when the result does not fit. */
int leptris_uri_merge(const char* base, const char* ref, char* out,
                      size_t out_size);

/* Lexical path normalization (no filesystem probe): separators
 * folded to '/', "." segments dropped, ".." popped against the
 * preceding segment (a pop past the root is dropped — the root is
 * the floor). A Windows drive prefix ("C:") and a UNC leading "//"
 * are preserved. */
void leptris_uri_normalize_path(const char* in, char* out,
                                size_t out_size);

/* A filesystem path as the DOCUMENT URI: absolute (a relative path
 * rides the current working directory) and lexically normalized.
 * No symlink resolution and no existence probe — the URI is the
 * name the document was loaded under. Returns 0, or non-zero when
 * the working-directory join does not fit (a result longer than
 * out_size is truncated to fit). */
int leptris_uri_from_path(const char* path, char* out, size_t out_size);

#ifdef __cplusplus
}
#endif

#endif /* LEPTRIS_COMMON_URI_BASE_H */
