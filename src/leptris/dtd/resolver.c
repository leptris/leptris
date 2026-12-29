/**
 * @file dtd/resolver.c
 * @brief DTD Entity Resolver
 *
 * Expands entity references in text content using DTD declarations.
 * Nested entities expand recursively with cycle detection, and the
 * whole walk is BOUNDED (leptris#2281, the "billion laughs" guard):
 * every byte written and every general-entity reference resolved
 * charges the DTD's per-parse budget, so a document requesting
 * unbounded expansion fails the parse with a named limit instead of
 * running for as long as the expansion takes.
 *
 * The budget lives on the DTD (LeptrisEntityLimits, model.h) so every
 * text node and attribute value of one parse shares it — a thousand
 * modestly-over-budget nodes are the same attack as one huge one.
 * Thresholds are libxml2's non-XML_PARSE_HUGE defaults; the parser
 * arms them per parse through leptris_dtd_entity_limits_configure.
 */

#include "model.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <stdint.h>   /* SIZE_MAX */
#include <stdarg.h>

/* Predefined XML entities (built-in) */
typedef struct {
    const char* name;
    const char* value;
} PredefinedEntity;

static const PredefinedEntity predefined_entities[] = {
    {"lt", "<"},
    {"gt", ">"},
    {"amp", "&"},
    {"apos", "'"},
    {"quot", "\""},
    {NULL, NULL}
};

/* ---- limits -------------------------------------------------------------- */

void leptris_dtd_entity_limits_configure(LeptrisDTD* dtd,
                                         size_t input_len,
                                         int allow_huge,
                                         size_t max_entity_expansion) {
    if (!dtd) return;
    LeptrisEntityLimits* l = &dtd->limits;

    l->consumed = input_len;
    l->huge = allow_huge ? 1 : 0;
    l->caller_budget = 0;
    l->max_depth = allow_huge ? LEPTRIS_ENTITY_MAX_DEPTH_HUGE
                              : LEPTRIS_ENTITY_MAX_DEPTH;
    if (allow_huge) {
        /* The opt-in lifts every size limit; only the (raised) nesting
         * cap stays, as XML_PARSE_HUGE does in libxml2. */
        l->max_text_length = SIZE_MAX;
        l->allowed_expansion = SIZE_MAX;
    } else if (max_entity_expansion > 0) {
        /* #2386: the caller's total expanded-bytes cap replaces the
         * default max(1 MB, 5 x input) budget. */
        l->max_text_length = LEPTRIS_ENTITY_MAX_TEXT_LENGTH;
        l->allowed_expansion = max_entity_expansion;
        l->caller_budget = 1;
    } else {
        l->max_text_length = LEPTRIS_ENTITY_MAX_TEXT_LENGTH;
        /* max(ALLOWED_EXPANSION, amplification x consumed), saturating. */
        size_t budget = LEPTRIS_ENTITY_ALLOWED_EXPANSION;
        if (input_len <= SIZE_MAX / LEPTRIS_ENTITY_MAX_AMPLIFICATION) {
            size_t scaled = input_len * LEPTRIS_ENTITY_MAX_AMPLIFICATION;
            if (scaled > budget) budget = scaled;
        } else {
            budget = SIZE_MAX;
        }
        l->allowed_expansion = budget;
    }
    l->expanded_bytes = 0;
    l->expansions = 0;
    l->breached = LEPTRIS_ENTITY_LIMIT_NONE;
    l->message[0] = '\0';
}

int leptris_dtd_entity_limit_hit(const LeptrisDTD* dtd) {
    return dtd && dtd->limits.breached != LEPTRIS_ENTITY_LIMIT_NONE;
}

const char* leptris_dtd_entity_limit_message(const LeptrisDTD* dtd) {
    return leptris_dtd_entity_limit_hit(dtd) ? dtd->limits.message : NULL;
}

/* Record a breach — sticky for the parse. The message names the limit
 * and the flag that lifts it; the parse error prefixes the position. */
static void limits_breach(LeptrisEntityLimits* l,
                          LeptrisEntityLimitKind kind,
                          const char* fmt, ...) {
    va_list ap;
    if (l->breached != LEPTRIS_ENTITY_LIMIT_NONE) return;  /* first wins */
    l->breached = kind;
    va_start(ap, fmt);
    vsnprintf(l->message, sizeof(l->message), fmt, ap);
    va_end(ap);
    l->message[sizeof(l->message) - 1] = '\0';
}

/* Saturating add. */
static size_t sat_add(size_t a, size_t b) {
    return (b > SIZE_MAX - a) ? SIZE_MAX : a + b;
}

/* Is `pending` more bytes (on top of what this parse already wrote and
 * the fixed cost of every reference it already resolved) over the
 * amplification budget? The charge models libxml2's sizeentcopy:
 * serialized output plus XML_ENT_FIXED_COST per reference, bounded by
 * max(ALLOWED_EXPANSION, maxAmpl x consumed). */
static int limits_over_budget(const LeptrisEntityLimits* l, size_t pending) {
    if (l->allowed_expansion == SIZE_MAX) return 0;
    size_t charged = sat_add(l->expanded_bytes, pending);
    if (l->expansions > (SIZE_MAX - charged) / LEPTRIS_ENTITY_FIXED_COST) {
        return 1;
    }
    charged += l->expansions * LEPTRIS_ENTITY_FIXED_COST;
    return charged > l->allowed_expansion;
}

/* ---- expansion state ----------------------------------------------------- */

/* One expansion (one text node / attribute value): the entity-name
 * stack for cycle detection and the growable output buffer. */
typedef struct {
    const char** stack;      /* DTD-owned names of the entities being expanded */
    size_t depth;            /* Current nesting depth */
    size_t capacity;         /* Stack capacity */
    LeptrisEntityLimits* limits;  /* NULL = predefined entities only (no DTD) */
    char* out;               /* Growable output buffer */
    size_t out_len;          /* Bytes written */
    size_t out_cap;          /* Allocated bytes (>= out_len + 1 on success) */
    unsigned flags;          /* LEPTRIS_ENTITY_EXPAND_* context (#2544) */
    const char* offending_entity; /* attr WFC: entity whose replacement text has '<' */
    int cycle;               /* 1 when a circular reference was hit */
} EntityExpansionState;

/**
 * Initialize expansion state. `hint` pre-sizes the output buffer.
 * Returns 0 on allocation failure.
 */
static int expansion_state_init(EntityExpansionState* st,
                                LeptrisEntityLimits* limits,
                                size_t hint) {
    memset(st, 0, sizeof(*st));
    st->limits = limits;
    st->capacity = 16;
    st->stack = (const char**)malloc(st->capacity * sizeof(const char*));
    if (!st->stack) return 0;
    st->out_cap = (hint > SIZE_MAX - 32) ? SIZE_MAX : hint + 32;
    st->out = (char*)malloc(st->out_cap);
    if (!st->out) {
        free(st->stack);
        st->stack = NULL;
        return 0;
    }
    return 1;
}

/**
 * Release expansion state (the caller keeps nothing: the result
 * buffer is handed out separately by leptris_dtd_expand_entities).
 */
static void expansion_state_release(EntityExpansionState* st) {
    free(st->stack);
    free(st->out);
    st->stack = NULL;
    st->out = NULL;
}

/**
 * Check if entity is already in expansion stack (circular reference)
 */
static int expansion_state_contains(const EntityExpansionState* st,
                                    const char* name, size_t name_len) {
    for (size_t i = 0; i < st->depth; i++) {
        if (strncmp(st->stack[i], name, name_len) == 0 &&
            st->stack[i][name_len] == '\0') {
            return 1;
        }
    }
    return 0;
}

/**
 * Push entity onto expansion stack. Returns 0 on allocation failure.
 */
static int expansion_state_push(EntityExpansionState* st, const char* name) {
    if (st->depth >= st->capacity) {
        size_t new_capacity = st->capacity * 2;
        const char** new_stack = (const char**)realloc(st->stack,
                                                       new_capacity * sizeof(const char*));
        if (!new_stack) return 0;
        st->stack = new_stack;
        st->capacity = new_capacity;
    }
    st->stack[st->depth++] = name;
    return 1;
}

static void expansion_state_pop(EntityExpansionState* st) {
    if (st->depth > 0) st->depth--;
}

/**
 * Lookup predefined entity by (name, length) — no copy needed
 */
static const char* lookup_predefined_entity_n(const char* name, size_t name_len) {
    for (size_t i = 0; predefined_entities[i].name != NULL; i++) {
        if (strlen(predefined_entities[i].name) == name_len &&
            memcmp(predefined_entities[i].name, name, name_len) == 0) {
            return predefined_entities[i].value;
        }
    }
    return NULL;
}

/* Grow the output buffer so it holds at least `need` bytes. Returns 0
 * on allocation failure. Geometric growth; `need` is already bounded
 * by the limits when they are armed. */
static int ex_grow(EntityExpansionState* st, size_t need) {
    if (need <= st->out_cap) return 1;
    size_t new_cap = st->out_cap;
    while (new_cap < need) {
        if (new_cap > SIZE_MAX / 2) {
            new_cap = need;
            break;
        }
        new_cap *= 2;
    }
    char* grown = (char*)realloc(st->out, new_cap);
    if (!grown) return 0;
    st->out = grown;
    st->out_cap = new_cap;
    return 1;
}

/**
 * Append `n` literal bytes, charging the per-node size limit and the
 * per-parse amplification budget. Returns 0 on a breach (recorded on
 * the limits) or allocation failure.
 */
static int ex_put(EntityExpansionState* st, const char* src, size_t n) {
    if (n == 0) return 1;
    if (st->out_len > SIZE_MAX - n) return 0;
    size_t need = st->out_len + n;
    LeptrisEntityLimits* l = st->limits;
    if (l) {
        if (need > l->max_text_length) {
            limits_breach(l, LEPTRIS_ENTITY_LIMIT_TEXT_LENGTH,
                          "entity expansion limit exceeded: text node of "
                          "%zu bytes exceeds the %zu-byte maximum "
                          "(LEPTRIS_PARSE_ALLOW_HUGE_EXPANSION lifts it)",
                          need, l->max_text_length);
            return 0;
        }
        if (limits_over_budget(l, need)) {
            limits_breach(l, LEPTRIS_ENTITY_LIMIT_AMPLIFICATION,
                          "entity expansion limit exceeded: amplification of "
                          "%zu bytes from a %zu-byte input exceeds the "
                          "%zu-byte budget (%s; "
                          "LEPTRIS_PARSE_ALLOW_HUGE_EXPANSION lifts it)",
                          sat_add(l->expanded_bytes, need) +
                              l->expansions * LEPTRIS_ENTITY_FIXED_COST,
                          l->consumed, l->allowed_expansion,
                          l->caller_budget
                              ? "configured by max_entity_expansion"
                              : "5x the input, at least 1000000");
            return 0;
        }
    }
    if (!ex_grow(st, need)) return 0;
    memcpy(st->out + st->out_len, src, n);
    st->out_len = need;
    return 1;
}

/**
 * Append one Unicode scalar value as UTF-8 (numeric character
 * reference decoding, #2514). Returns 0 on a limit breach or
 * allocation failure.
 */
static int ex_put_codepoint(EntityExpansionState* st, unsigned long cp) {
    /* #2544: §3.3.3 — a whitespace character in an entity's replacement
     * text becomes a space inside an attribute value (libxml2). */
    if (st->depth > 0 &&
        (st->flags & LEPTRIS_ENTITY_EXPAND_ATTR_NORMWS) &&
        (cp == 0x9ul || cp == 0xAul || cp == 0xDul)) {
        return ex_put(st, " ", 1);
    }
    char buf[4];
    size_t n;
    if (cp <= 0x7Ful) {
        buf[0] = (char)cp;
        n = 1;
    } else if (cp <= 0x7FFul) {
        buf[0] = (char)(0xC0u | (cp >> 6));
        buf[1] = (char)(0x80u | (cp & 0x3Fu));
        n = 2;
    } else if (cp <= 0xFFFFul) {
        buf[0] = (char)(0xE0u | (cp >> 12));
        buf[1] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
        buf[2] = (char)(0x80u | (cp & 0x3Fu));
        n = 3;
    } else {
        buf[0] = (char)(0xF0u | (cp >> 18));
        buf[1] = (char)(0x80u | ((cp >> 12) & 0x3Fu));
        buf[2] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
        buf[3] = (char)(0x80u | (cp & 0x3Fu));
        n = 4;
    }
    return ex_put(st, buf, n);
}

/**
 * Emit a literal run of an entity's replacement text (#2544).
 *
 * The document entity's own text reaches this walk already
 * end-of-line-normalized by the parser (§2.11), so only a run from
 * inside an entity value (`depth > 0`) is normalized here — matching
 * libxml2, which normalizes replacement text when it is parsed as
 * content:
 *   - attribute context (LEPTRIS_ENTITY_EXPAND_ATTR_NORMWS): literal
 *     tab/LF/CR become one space each (CRLF one space), §3.3.3;
 *   - content context: CRLF and lone CR collapse to LF, §2.11.
 * Characters produced by character references are never passed here
 * (except through ex_put_codepoint's attribute rule), so a document's
 * own `&#13;` keeps its CR.
 */
static int ex_put_entity_literal(EntityExpansionState* st,
                                 const char* src, size_t n) {
    if (st->depth == 0 || n == 0) return ex_put(st, src, n);
    const int attr = (st->flags & LEPTRIS_ENTITY_EXPAND_ATTR_NORMWS) != 0;
    size_t i = 0;
    while (i < n) {
        char c = src[i];
        if (c == '\r' || c == '\n' || (attr && c == '\t')) {
            if (!ex_put(st, attr ? " " : "\n", 1)) return 0;
            if (c == '\r' && i + 1 < n && src[i + 1] == '\n') i++;
        } else {
            if (!ex_put(st, &c, 1)) return 0;
        }
        i++;
    }
    return 1;
}

/**
 * Charge one general-entity reference: the fixed cost (which is the
 * reference-count bound — see LeptrisEntityLimits) against the
 * budget, and the nesting depth. Returns 0 on a breach (recorded).
 */
static int ex_charge_reference(EntityExpansionState* st) {
    LeptrisEntityLimits* l = st->limits;
    if (!l) return 1;
    l->expansions++;
    if (st->depth >= l->max_depth) {
        limits_breach(l, LEPTRIS_ENTITY_LIMIT_DEPTH,
                      "entity expansion limit exceeded: nesting depth %zu "
                      "exceeds the maximum of %zu "
                      "(LEPTRIS_PARSE_ALLOW_HUGE_EXPANSION raises it to %u)",
                      st->depth + 1, l->max_depth,
                      (unsigned)LEPTRIS_ENTITY_MAX_DEPTH_HUGE);
        return 0;
    }
    if (limits_over_budget(l, st->out_len)) {
        limits_breach(l, LEPTRIS_ENTITY_LIMIT_AMPLIFICATION,
                      "entity expansion limit exceeded: amplification of "
                      "%zu bytes from a %zu-byte input exceeds the "
                      "%zu-byte budget (%s; "
                      "LEPTRIS_PARSE_ALLOW_HUGE_EXPANSION lifts it)",
                      sat_add(l->expanded_bytes, st->out_len) +
                          l->expansions * LEPTRIS_ENTITY_FIXED_COST,
                      l->consumed, l->allowed_expansion,
                      l->caller_budget
                          ? "configured by max_entity_expansion"
                          : "5x the input, at least 1000000");
        return 0;
    }
    return 1;
}

/**
 * Expand `value` (a NUL-terminated text or entity value) into the
 * output buffer.
 *
 * Single pass: the output is written once, so the walk's cost is
 * linear in what it produces and the limits bound what it produces —
 * the previous two-pass design (size every nested expansion, then
 * expand it again) re-walked each nesting level twice more and had no
 * bound at all (#2281). Literal runs copy in bulk.
 *
 * Returns 1 on success, 0 on failure — a limit breach (recorded on
 * the limits), a circular reference, or allocation failure.
 */
static int expand_into(EntityExpansionState* st, LeptrisDTD* dtd,
                       const char* value) {
    const char* p = value;
    const char* run = p;   /* start of the pending literal run */

    while (*p) {
        if (*p == '&' && p[1] == '#') {
            /* #2514: numeric character reference (&#65; / &#x42;).
             * These used to stay byte-exact "for the downstream
             * decoder", but no downstream decoder runs: a document
             * with a DOCTYPE kept "&#38;" literal in text, attribute
             * values and namespace URIs. Decode here in a single
             * pass (the produced character is never re-scanned). */
            const char* q = p + 2;
            int hex = (*q == 'x' || *q == 'X');
            if (hex) q++;
            const char* digits = q;
            unsigned long cp = 0;
            while (*q) {
                char c = *q;
                unsigned v;
                if (c >= '0' && c <= '9') {
                    v = (unsigned)(c - '0');
                } else if (hex && c >= 'a' && c <= 'f') {
                    v = (unsigned)(c - 'a' + 10);
                } else if (hex && c >= 'A' && c <= 'F') {
                    v = (unsigned)(c - 'A' + 10);
                } else {
                    break;
                }
                cp = cp <= 0x10FFFFul ? cp * (hex ? 16ul : 10ul) + v
                                      : 0x110000ul;
                q++;
            }
            if (q > digits && *q == ';' && cp > 0 && cp <= 0x10FFFFul) {
                if (p > run &&
                    !ex_put_entity_literal(st, run, (size_t)(p - run)))
                    return 0;
                if (!ex_put_codepoint(st, cp)) return 0;
                p = q + 1;
                run = p;
                continue;
            }
            /* Malformed character reference: leave byte-exact (the
             * strict-lane validation reports it upstream). */
        }
        if (*p == '&' && p[1] != '#') {
            /* Entity reference (numeric refs handled above) */
            const char* end = strchr(p, ';');
            if (end) {
                /* Flush the literal run ahead of the reference. */
                if (p > run &&
                    !ex_put_entity_literal(st, run, (size_t)(p - run)))
                    return 0;

                const char* name = p + 1;
                size_t name_len = (size_t)(end - name);

                /* Predefined: constant-size, never counted, never nested. */
                const char* predefined = lookup_predefined_entity_n(name, name_len);
                if (predefined) {
                    if (!ex_put(st, predefined, strlen(predefined))) return 0;
                } else {
                    DTDEntityDecl* entity = dtd
                        ? ttdtd_lookup_entity_n(dtd, name, name_len) : NULL;
                    if (entity && entity->type == DTD_ENTITY_INTERNAL &&
                        entity->value) {
                        /* #2544: WFC: No < in Attribute Values — the
                         * replacement text of any entity referred to
                         * directly or indirectly in an attribute value
                         * must not contain a literal '<'. `value` is
                         * the replacement text after declaration-time
                         * character-reference expansion, so `&#60;`
                         * is caught too. */
                        if ((st->flags & LEPTRIS_ENTITY_EXPAND_ATTR_WFC) &&
                            strchr(entity->value, '<') != NULL) {
                            st->offending_entity = entity->name;
                            return 0;
                        }
                        /* Circular reference: fails the expansion (NULL),
                         * not a limit breach — the pre-#2281 behavior. */
                        if (expansion_state_contains(st, name, name_len)) {
                            st->cycle = 1;
                            return 0;
                        }
                        if (!ex_charge_reference(st)) return 0;
                        if (!expansion_state_push(st, entity->name)) return 0;
                        int ok = expand_into(st, dtd, entity->value);
                        expansion_state_pop(st);
                        if (!ok) return 0;
                    } else {
                        /* Unknown entity - keep the reference byte-exact */
                        if (!ex_put(st, p, (size_t)(end - p + 1))) return 0;
                    }
                }
                p = end + 1;
                run = p;
                continue;
            }
        }
        p++;
    }

    /* Tail run. */
    if (p > run &&
        !ex_put_entity_literal(st, run, (size_t)(p - run)))
        return 0;
    return 1;
}

/* ---- public (internal) entry -------------------------------------------- */

/**
 * Expand entities in text content
 *
 * @param dtd DTD container (can be NULL for predefined entities only)
 * @param text NUL-terminated text content with entity references
 * @param len Length of text content
 * @param result_len Output: length of expanded text (can be NULL)
 * @return Expanded text, or NULL on a limit breach (see
 *         leptris_dtd_entity_limit_hit), a circular reference, or
 *         allocation failure (caller must free)
 *
 * Example:
 *   Input:  "Hello &world;!"
 *   DTD:    <!ENTITY world "Earth">
 *   Output: "Hello Earth!"
 */
char* leptris_dtd_expand_entities_ex(LeptrisDTD* dtd,
                                     const char* text,
                                     size_t len,
                                     size_t* result_len,
                                     unsigned flags,
                                     const char** offending_entity,
                                     int* cycle) {
    if (offending_entity) *offending_entity = NULL;
    if (cycle) *cycle = 0;
    if (!text || len == 0) return NULL;

    LeptrisEntityLimits* limits = dtd ? &dtd->limits : NULL;
    /* A breached parse stays breached: nothing expands any more. */
    if (limits && limits->breached != LEPTRIS_ENTITY_LIMIT_NONE) return NULL;

    EntityExpansionState st;
    if (!expansion_state_init(&st, limits, len)) return NULL;
    st.flags = flags;

    int ok = expand_into(&st, dtd, text);
    if (!ok) {
        if (offending_entity) *offending_entity = st.offending_entity;
        if (cycle) *cycle = st.cycle;
    }

    char* result = NULL;
    if (ok && ex_grow(&st, st.out_len + 1)) {
        st.out[st.out_len] = '\0';
        /* Book the node's output against the parse budget (every
         * byte and reference was already checked against it during
         * the walk). */
        if (limits) limits->expanded_bytes += st.out_len;
        result = st.out;
        st.out = NULL;   /* ownership passes to the caller */
        if (result_len) *result_len = st.out_len;
    }

    expansion_state_release(&st);
    return result;
}

char* leptris_dtd_expand_entities(LeptrisDTD* dtd,
                                  const char* text,
                                  size_t len,
                                  size_t* result_len) {
    return leptris_dtd_expand_entities_ex(dtd, text, len, result_len,
                                          0u, NULL, NULL);
}

int leptris_dtd_limits_charge_frame(LeptrisDTD* dtd,
                                    size_t depth, size_t bytes) {
    if (!dtd) return 1;
    LeptrisEntityLimits* l = &dtd->limits;
    if (l->breached != LEPTRIS_ENTITY_LIMIT_NONE) return 0;
    l->expansions++;
    if (depth >= l->max_depth) {
        limits_breach(l, LEPTRIS_ENTITY_LIMIT_DEPTH,
                      "entity expansion limit exceeded: nesting depth %zu "
                      "exceeds the maximum of %zu "
                      "(LEPTRIS_PARSE_ALLOW_HUGE_EXPANSION raises it to %u)",
                      depth + 1, l->max_depth,
                      (unsigned)LEPTRIS_ENTITY_MAX_DEPTH_HUGE);
        return 0;
    }
    if (limits_over_budget(l, bytes)) {
        limits_breach(l, LEPTRIS_ENTITY_LIMIT_AMPLIFICATION,
                      "entity expansion limit exceeded: amplification of "
                      "%zu bytes from a %zu-byte input exceeds the "
                      "%zu-byte budget (%s; "
                      "LEPTRIS_PARSE_ALLOW_HUGE_EXPANSION lifts it)",
                      sat_add(sat_add(l->expanded_bytes, bytes),
                              l->expansions * LEPTRIS_ENTITY_FIXED_COST),
                      l->consumed, l->allowed_expansion,
                      l->caller_budget
                          ? "configured by max_entity_expansion"
                          : "5x the input, at least 1000000");
        return 0;
    }
    l->expanded_bytes = sat_add(l->expanded_bytes, bytes);
    return 1;
}

/**
 * Lookup entity by name (two-tier: predefined → custom)
 *
 * @param dtd DTD container (can be NULL for predefined only)
 * @param name Entity name to lookup
 * @return Entity value (predefined or custom), or NULL if not found
 *
 * Note: Returns pointer to internal storage - do not free
 */
const char* leptris_dtd_lookup_entity(const LeptrisDTD* dtd, const char* name) {
    if (!name) return NULL;

    /* First check predefined entities */
    const char* value = lookup_predefined_entity_n(name, strlen(name));
    if (value) return value;

    /* Then check custom entities */
    if (dtd) {
        DTDEntityDecl* entity = ttdtd_lookup_entity(dtd, name);
        if (entity && entity->type == DTD_ENTITY_INTERNAL) {
            return entity->value;
        }
    }

    return NULL;
}
