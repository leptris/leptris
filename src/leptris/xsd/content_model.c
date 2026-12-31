/* xsd/content_model.c — #1075 slice 3: content-model evaluation.
 *
 * The compiled model tree lowers into a Thompson NFA (epsilon +
 * symbol transitions, occurrence bounds via counting copies and a
 * loop for unbounded) and the child sequence is consumed by
 * simulating the live state set — linear in children x states, no
 * backtracking blowup on nested choices.
 *
 * Namespace filters (xs:any/@namespace): "##any" (default),
 * "##other" (not the target namespace, not unqualified),
 * "##targetNamespace", "##local", or a space-separated URI list.
 */
#include <stdlib.h>
#include <string.h>

#include "xsd_internal.h"

/* validate.c-facing global lookup (compile.c): an unqualified
 * particle may leniently admit a namespaced child only when no
 * global declaration in the child's namespace could type it
 * (elemZ020 vs the OOXML-style wp.xsd corpus). */
extern const struct xsd_element_decl* xsd_find_element_child_ns(
    struct leptris_xsd_schema* s, const char* name, const char* uri);

typedef struct {
    int from;
    int symbol;      /* -1 = epsilon; else a particle transition */
    XsdCm* particle; /* symbol owner (element ref or wildcard) */
    int to;
} CmTrans;

typedef struct {
    CmTrans* trans;
    size_t count, cap;
    int state_count; /* explicit: state ids are NOT transition ids */
    int start, accept;
    struct leptris_xsd_schema* s; /* group-ref resolution */
    int depth;                    /* cyclic-group guard */
    int overflow; /* #1894: crossed XSD_CM_NFA_MAX — abort the build */
    int no_oc;    /* #2151: particle-only build (open-content loops
                     suppressed — the greedy-attribution trace) */
    /* #2604: per-state transition adjacency, built once after the
     * automaton is frozen (nfa_index). eps_off[st]..eps_off[st+1]
     * index eps_to[] (epsilon transitions leaving st, storing the
     * target state); sym_off/sym_to likewise hold indices into
     * trans[] for the symbol transitions leaving st. The simulation
     * then visits only the outgoing edges of the live states instead
     * of scanning every transition per live state. */
    int* eps_off;
    int* eps_to;
    int* sym_off;
    int* sym_to;
} CmNfa;

/* leptris#1894: a counted particle multiplies the expanded NFA (finite
 * maxOccurs copies the subtree per copy), so nested large bounds grow
 * the automaton exponentially and a huge finite bound walks the copy
 * loop until the process dies (jetsam/OOM, no diagnostic). Crossing
 * this bound aborts the build; xsd_content_valid reports -2 and the
 * callers surface a loud structured row. Generous: legitimate suite
 * content models stay orders of magnitude below it. */
#define XSD_CM_NFA_MAX 1000000

static int nfa_state(CmNfa* n) {
    if (n->overflow) return 0;
    if (n->state_count >= XSD_CM_NFA_MAX) {
        n->overflow = 1;
        return 0;
    }
    return n->state_count++;
}

static void nfa_trans(CmNfa* n, int from, int symbol, XsdCm* particle,
                      int to) {
    if (n->overflow) return;
    if (n->count >= XSD_CM_NFA_MAX) {
        n->overflow = 1;
        return;
    }
    if (n->count == n->cap) {
        size_t cap = n->cap ? n->cap * 2 : 16;
        CmTrans* grown = (CmTrans*)realloc(n->trans, cap * sizeof(*grown));
        if (!grown) return; /* OOM: walk treats the NFA as non-matching */
        n->trans = grown;
        n->cap = cap;
    }
    n->trans[n->count].from = from;
    n->trans[n->count].symbol = symbol;
    n->trans[n->count].particle = particle;
    n->trans[n->count].to = to;
    n->count++;
}

/* #2604: build the per-state outgoing-edge adjacency once the
 * automaton is frozen. Failure leaves the adjacency NULL and the
 * simulation falls back to the whole-transition scan. */
static void nfa_index(CmNfa* n) {
    if (!n || n->overflow || n->eps_off) return;
    int states = n->state_count;
    if (states <= 0) return;
    int* eps_off = (int*)calloc((size_t)states + 1, sizeof(int));
    int* sym_off = (int*)calloc((size_t)states + 1, sizeof(int));
    if (!eps_off || !sym_off) {
        free(eps_off);
        free(sym_off);
        return;
    }
    for (size_t t = 0; t < n->count; t++) {
        int f = n->trans[t].from;
        if (f < 0 || f >= states) continue;
        if (n->trans[t].symbol == -1) eps_off[f + 1]++;
        else sym_off[f + 1]++;
    }
    for (int i = 0; i < states; i++) {
        eps_off[i + 1] += eps_off[i];
        sym_off[i + 1] += sym_off[i];
    }
    size_t ne = (size_t)eps_off[states];
    size_t ns = (size_t)sym_off[states];
    int* eps_to = ne ? (int*)malloc(ne * sizeof(int)) : NULL;
    int* sym_to = ns ? (int*)malloc(ns * sizeof(int)) : NULL;
    int* ecur = ne ? (int*)calloc((size_t)states, sizeof(int)) : NULL;
    int* scur = ns ? (int*)calloc((size_t)states, sizeof(int)) : NULL;
    if ((ne && (!eps_to || !ecur)) || (ns && (!sym_to || !scur))) {
        free(eps_off); free(sym_off); free(eps_to); free(sym_to);
        free(ecur); free(scur);
        return;
    }
    for (size_t t = 0; t < n->count; t++) {
        int f = n->trans[t].from;
        if (f < 0 || f >= states) continue;
        if (n->trans[t].symbol == -1)
            eps_to[eps_off[f] + ecur[f]++] = n->trans[t].to;
        else
            sym_to[sym_off[f] + scur[f]++] = (int)t;
    }
    free(ecur);
    free(scur);
    n->eps_off = eps_off;
    n->eps_to = eps_to;
    n->sym_off = sym_off;
    n->sym_to = sym_to;
}

static void cm_build(CmNfa* n, XsdCm* node, int from, int to);
static void cm_build_occurrence(CmNfa* n, XsdCm* node,
                               int from, int to);

/* chain the group children: first reads `from`, last writes `to`.
 * xs:all is evaluated in sequence order for now (its order-free
 * semantics arrive with slice 4's all-semantics pass). */
/* XSD 1.1 open content: a wildcard self-loop at a junction lets
 * any-namespace elements (per the wildcard's grammar) consume a
 * child without advancing the model. */
static void oc_loop(CmNfa* n, XsdCm* node, int state) {
    if (!node->open_any || !node->oc_mode || n->no_oc) return;
    nfa_trans(n, state, 0, node->open_any, state);
}

static void cm_build_children(CmNfa* n, XsdCm* node, int from, int to) {
    XsdCm* c = node->first_child;
    if (!c) {
        /* an empty model still carries open content (§3.4.2.3.3
         * cl. 6.2 synthesizes the empty sequence particle and the
         * wildcard — open010's suffix self-loops must survive) */
        if (node->open_any && node->oc_mode == 2)
            oc_loop(n, node, from);
        nfa_trans(n, from, -1, NULL, to);
        if (node->open_any && node->oc_mode)
            oc_loop(n, node, to);
        return;
    }
    int interleave =
        (node->open_any && node->oc_mode == 2) ? 1 : 0;
    int cursor = from;
    if (interleave) oc_loop(n, node, cursor);
    while (c->next) {
        int mid = nfa_state(n);
        cm_build_occurrence(n, c, cursor, mid);
        cursor = mid;
        if (interleave) oc_loop(n, node, cursor);
        c = c->next;
    }
    cm_build_occurrence(n, c, cursor, to);
    /* suffix (and interleave) wildcards may follow the sequence */
    if (node->open_any && node->oc_mode)
        oc_loop(n, node, to);
}

static void cm_build(CmNfa* n, XsdCm* node, int from, int to) {
    switch (node->kind) {
        case XSD_CM_ELEMENT:
        case XSD_CM_ANY:
            nfa_trans(n, from, 0, node, to);
            return;
        case XSD_CM_SEQ:
        case XSD_CM_ALL:
            cm_build_children(n, node, from, to);
            return;
        case XSD_CM_GROUP_REF: {
            XsdGroupDef* g =
                n->s ? xsd_find_group(n->s, node->name) : NULL;
            if (!g || !g->model || n->depth > 64) {
                /* unresolved (or cyclic) ref: splice nothing */
                nfa_trans(n, from, -1, NULL, to);
                return;
            }
            n->depth++;
            cm_build(n, g->model, from, to);
            n->depth--;
            return;
        }
        case XSD_CM_CHOICE: {
            XsdCm* c = node->first_child;
            if (!c) {
                if (node->open_any && node->oc_mode == 2)
                    oc_loop(n, node, from);
                /* XSD 1.1: an empty choice with minOccurs >= 1
                 * matches no content at all (complex022); the
                 * optional path of a minOccurs="0" particle is the
                 * occurrence builder's epsilon. */
                if (node->min == 0 || node->open_any)
                    nfa_trans(n, from, -1, NULL, to);
                if (node->open_any && node->oc_mode)
                    oc_loop(n, node, to);
                return;
            }
            /* open content rides a choice's junctions: interleave
             * absorbs before and after any branch (ibm S3_4_1 v02's
             * choice models), suffix only trails */
            if (node->open_any && node->oc_mode == 2)
                oc_loop(n, node, from);
            for (; c; c = c->next) cm_build_occurrence(n, c, from, to);
            if (node->open_any && node->oc_mode)
                oc_loop(n, node, to);
            return;
        }
    }
}

/* occurrence bounds: min copies, then (max-min) optionals, or an
 * epsilon self-loop region for unbounded. */
static void cm_build_occurrence(CmNfa* n, XsdCm* node, int from, int to) {
    if (n->overflow) return;
    for (int i = 0; i < node->min; i++) {
        if (n->overflow) return;
        int mid = nfa_state(n);
        cm_build(n, node, from, mid);
        from = mid;
    }
    if (node->max < 0) {
        int loop = nfa_state(n);
        nfa_trans(n, from, -1, NULL, loop);
        cm_build(n, node, loop, loop);
        nfa_trans(n, loop, -1, NULL, to);
        return;
    }
    for (int i = node->min; i < node->max; i++) {
        if (n->overflow) return;
        nfa_trans(n, from, -1, NULL, to);
        int mid = nfa_state(n);
        cm_build(n, node, from, mid);
        from = mid;
    }
    nfa_trans(n, from, -1, NULL, to);
}

/* ---- #1894 analytic product bound (pre-build rejection) ----------- */

/* Saturating upper bound on the states+transitions one subtree
 * expands, honoring the same occurrence lowering cm_build_occurrence
 * performs: finite max copies the subtree max times; unbounded lowers
 * to ONE loop region (min + 1 copies). Groups follow like cm_build
 * (depth-capped; unresolved/cyclic refs count as 1 — the expansion
 * cap remains the backstop for anything the walk cannot see). Returns
 * nonzero when the bound crosses XSD_CM_NFA_MAX. */
static int cm_bound_over(struct leptris_xsd_schema* s,
                         const XsdCm* node, size_t* bound, int depth) {
    if (!node || depth > 64) return 0;
    size_t sub;
    switch (node->kind) {
        case XSD_CM_ELEMENT:
        case XSD_CM_ANY:
            sub = 1;
            break;
        case XSD_CM_GROUP_REF: {
            XsdGroupDef* g = s ? xsd_find_group(s, node->name) : NULL;
            if (!g || !g->model ||
                cm_bound_over(s, g->model, &sub, depth + 1))
                sub = 1;
            break;
        }
        case XSD_CM_SEQ:
        case XSD_CM_ALL:
        case XSD_CM_CHOICE: {
            sub = 0;
            for (const XsdCm* c = node->first_child; c; c = c->next) {
                size_t cb = 0;
                if (cm_bound_over(s, c, &cb, depth + 1)) return 1;
                if (sub > XSD_CM_NFA_MAX) return 1;
                sub += cb;
            }
            break;
        }
        default:
            sub = 1;
            break;
    }
    /* occurrence multiplier: copies of the subtree */
    size_t copies;
    if (node->max < 0)
        copies = (size_t)(node->min > 0 ? node->min : 0) + 1;
    else
        copies = (size_t)(node->max > 0 ? node->max : 0);
    if (copies == 0) {
        *bound = 0;
        return 0;
    }
    if (sub != 0 && copies > XSD_CM_NFA_MAX / sub) return 1;
    *bound = sub * copies + 1;
    return *bound > XSD_CM_NFA_MAX;
}

/* ---- namespace filter (xs:any/@namespace) ------------------------ */

/* XSD 1.1 notQName hit test (moxml#460): ##defined matches a name
 * the schema declares globally; prefix-less literals match
 * no-namespace names; prefixed QNames are not resolved here. */
static int cm_not_qname_hits(const char* tokens,
                             struct leptris_xsd_schema* s,
                             const char* local, const char* uri) {
    const char* p = tokens;
    while (*p) {
        while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r')
            p++;
        const char* start = p;
        while (*p && *p != ' ' && *p != '\t' && *p != '\n' &&
               *p != '\r')
            p++;
        size_t len = (size_t)(p - start);
        if (len == 0) break;
        if (len == 9 && strncmp(start, "##defined", 9) == 0) {
            if (xsd_element_name_defined(s, local, uri)) return 1;
            continue;
        }
        /* #2151: a PREFIX-RESOLVED token ("{uri}local") — the open
         * content capture resolved the prefix against the declaring
         * element's in-scope bindings (s3_4_1ii04). */
        if (start[0] == '{') {
            const char* close = memchr(start, '}', len);
            if (close) {
                size_t ulen = (size_t)(close - start - 1);
                size_t llen = len - ulen - 2;
                if (uri && strlen(uri) == ulen &&
                    strncmp(start + 1, uri, ulen) == 0 &&
                    strlen(local) == llen &&
                    strncmp(close + 1, local, llen) == 0)
                    return 1;
            }
            continue;
        }
        if (memchr(start, ':', len)) continue; /* prefixed: deferred */
        if (uri == NULL && strlen(local) == len &&
            strncmp(local, start, len) == 0)
            return 1;
    }
    return 0;
}

static int any_ns_matches(XsdCm* any, const char* uri,
                          const char* target_ns) {
    const char* f = any->any_ns ? any->any_ns : "##any";
    if (strcmp(f, "##any") == 0) return 1;
    if (strcmp(f, "##local") == 0) return uri == NULL;
    /* #2184: a schema without a targetNamespace has {target
     * namespace} = absent — ##targetNamespace then names the
     * ABSENT namespace, so unqualified children match (all006).
     * The qualified reading is untouched: the declaring unit's tns
     * still admits its own qualified children (t1735 — the
     * imported-unit shape regressed when the branch was replaced
     * instead of extended). */
    if (strcmp(f, "##targetNamespace") == 0) {
        if (uri == NULL) return !target_ns || !target_ns[0];
        return target_ns && strcmp(uri, target_ns) == 0;
    }
    if (strcmp(f, "##other") == 0)
        return uri != NULL &&
               !(target_ns && strcmp(uri, target_ns) == 0);
    /* whitespace-separated URI list (+##local): the attribute value
     * may span lines (pretty-printed schemas indent the continuation),
     * so token separators are all XML whitespace, not just spaces. */
    const char* p = f;
    while (*p) {
        while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') p++;
        const char* start = p;
        while (*p && *p != ' ' && *p != '\t' && *p != '\n' && *p != '\r') p++;
        size_t len = (size_t)(p - start);
        if (len == 0) break;
        if (strncmp(start, "##local", len) == 0 && len == 7) {
            if (uri == NULL) return 1;
            continue;
        }
        if (strncmp(start, "##targetNamespace", len) == 0 && len == 17) {
            /* #2184: no targetNamespace → the absent namespace */
            if (uri == NULL && (!target_ns || !target_ns[0])) return 1;
            if (target_ns && uri && strcmp(uri, target_ns) == 0) return 1;
            continue;
        }
        if (strncmp(start, "##other", len) == 0 && len == 7) {
            if (uri != NULL &&
                !(target_ns && strcmp(uri, target_ns) == 0))
                return 1;
            continue;
        }
        if (uri && strlen(uri) == len && strncmp(start, uri, len) == 0)
            return 1;
    }
    return 0;
}

/* #2151: the @notNamespace exclusion (open047) — a hit excludes the
 * name regardless of the positive filter. ##targetNamespace resolves
 * against the wildcard's declaring unit tns. */
static int cm_not_ns_hits(XsdCm* any, const char* uri,
                          const char* target_ns) {
    if (!any->not_ns) return 0;
    const char* p = any->not_ns;
    while (*p) {
        while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') p++;
        const char* start = p;
        while (*p && *p != ' ' && *p != '\t' && *p != '\n' && *p != '\r') p++;
        size_t len = (size_t)(p - start);
        if (len == 0) break;
        if (strncmp(start, "##local", len) == 0 && len == 7) {
            if (uri == NULL) return 1;
            continue;
        }
        if (strncmp(start, "##targetNamespace", len) == 0 && len == 17) {
            /* #2184: no targetNamespace → the absent namespace */
            if (uri == NULL && (!target_ns || !target_ns[0])) return 1;
            if (target_ns && uri && strcmp(uri, target_ns) == 0)
                return 1;
            continue;
        }
        if (uri && strlen(uri) == len && strncmp(start, uri, len) == 0)
            return 1;
    }
    return 0;
}

/* The open-content wildcard's admission for one child (positive
 * filter + notNamespace + notQName). #2184 (§3.10.4.1): the
 * XML Schema namespace and the xsi namespace are RESERVED — a
 * wildcard's namespace set never admits them, so an instance that
 * smuggles schema-namespace elements past a lax wildcard fails
 * (s3_4_6ii03's default-xmlns trick). */
#define XSD_RESERVED_NS 2
static const char* const k_xsd_reserved_ns[XSD_RESERVED_NS] = {
    "http://www.w3.org/2001/XMLSchema",
    "http://www.w3.org/2001/XMLSchema-instance"};

static int oc_wildcard_admits(struct leptris_xsd_schema* s, XsdCm* w,
                              const char* uri, const char* names_c,
                              const char* tns) {
    if (uri)
        for (int i = 0; i < XSD_RESERVED_NS; i++)
            if (strcmp(uri, k_xsd_reserved_ns[i]) == 0) return 0;
    if (!any_ns_matches(w, uri, w->any_unit_tns ? w->any_unit_tns
                                                : tns))
        return 0;
    if (cm_not_ns_hits(w, uri,
                       w->any_unit_tns ? w->any_unit_tns : tns))
        return 0;
    if (w->not_qname &&
        cm_not_qname_hits(w->not_qname, s, names_c, uri))
        return 0;
    return 1;
}

/* ---- simulation --------------------------------------------------- */

typedef struct {
    int* states;
    size_t count, cap;
    /* #2604: small automata (the common case — a content model's live
     * state set is a handful of ints) ride this inline buffer instead
     * of a malloc/realloc/free per child step; `owns` marks the heap
     * fallback once the set outgrows it. Zero-initialised by the
     * callers' memset (states = NULL, owns = 0). */
    int small[32];
    int owns;
} StateSet;

static void ss_add(StateSet* ss, int st) {
    for (size_t i = 0; i < ss->count; i++)
        if (ss->states[i] == st) return;
    if (!ss->states) {
        ss->states = ss->small;
        ss->cap = sizeof(ss->small) / sizeof(ss->small[0]);
        ss->owns = 0;
    } else if (ss->count == ss->cap) {
        size_t cap = ss->cap * 2;
        if (!ss->owns) {
            int* grown = (int*)malloc(cap * sizeof(int));
            if (!grown) return;
            memcpy(grown, ss->small, ss->count * sizeof(int));
            ss->states = grown;
            ss->cap = cap;
            ss->owns = 1;
        } else {
            int* grown = (int*)realloc(ss->states, cap * sizeof(int));
            if (!grown) return;
            ss->states = grown;
            ss->cap = cap;
        }
    }
    ss->states[ss->count++] = st;
}

static void ss_free(StateSet* ss) {
    if (ss->owns) free(ss->states);
    ss->states = NULL;
    ss->count = 0;
    ss->cap = 0;
    ss->owns = 0;
}

/* Move `src` into `dst` (a struct copy is wrong when states points
 * into src's inline buffer — the pointer would dangle once src goes
 * out of scope). dst must already be empty/freed. */
static void ss_move(StateSet* dst, StateSet* src) {
    if (!src->states) {
        dst->states = NULL;
        dst->count = 0;
        dst->cap = 0;
        dst->owns = 0;
        return;
    }
    if (!src->owns) {
        memcpy(dst->small, src->small, src->count * sizeof(int));
        dst->states = dst->small;
        dst->count = src->count;
        dst->cap = sizeof(dst->small) / sizeof(dst->small[0]);
        dst->owns = 0;
    } else {
        dst->states = src->states;
        dst->count = src->count;
        dst->cap = src->cap;
        dst->owns = 1;
    }
    src->states = NULL;
    src->count = 0;
    src->cap = 0;
    src->owns = 0;
}

static void ss_close(StateSet* ss, CmNfa* n) {
    /* fixpoint over epsilon edges — #2604: via the per-state epsilon
     * adjacency when the automaton carries it (nfa_index), so the
     * closure visits only the epsilon edges leaving live states
     * instead of rescanning every transition. */
    if (n->eps_off) {
        size_t i = 0;
        while (i < ss->count) {
            int st = ss->states[i];
            if (st >= 0 && st < n->state_count) {
                int e = n->eps_off[st];
                int ee = n->eps_off[st + 1];
                for (; e < ee; e++) ss_add(ss, n->eps_to[e]);
            }
            i++;
        }
        return;
    }
    size_t i = 0;
    while (i < ss->count) {
        int st = ss->states[i];
        for (size_t t = 0; t < n->count; t++)
            if (n->trans[t].from == st && n->trans[t].symbol == -1)
                ss_add(ss, n->trans[t].to);
        i++;
    }
}

/* #2604: iterate the symbol transitions leaving state `st`; returns
 * the index into n->trans, or -1 when done. `*it` is the caller's
 * cursor (start 0). Uses the per-state adjacency when built
 * (nfa_index); falls back to the whole-transition scan otherwise. */
static int nfa_next_sym(CmNfa* n, int st, size_t* it) {
    if (n->sym_off) {
        if (st < 0 || st >= n->state_count) return -1;
        int base = n->sym_off[st];
        int end = n->sym_off[st + 1];
        if ((int)*it >= end - base) return -1;
        int res = n->sym_to[base + (int)(*it)];
        (*it)++;
        return res;
    }
    while (*it < n->count) {
        size_t t = (*it)++;
        if (n->trans[t].from == st && n->trans[t].symbol != -1)
            return (int)t;
    }
    return -1;
}

/* #2184: flatten the all's particle list — group references whose
 * group is an xs:all group splice their particles in (1.1 lifted
 * the elements-only restriction on xs:all's children); depth guards
 * the cyclic-ref case. Returns the particle count, or -1 when a
 * referenced group is missing, non-all, or the list overflows. */
#define XSD_ALL_PARTICLES_MAX 512

static long all_flatten_particles(struct leptris_xsd_schema* s,
                                  XsdCm* head, XsdCm** out, long* n,
                                  int depth) {
    for (XsdCm* p = head; p; p = p->next) {
        if (*n >= XSD_ALL_PARTICLES_MAX) return -1;
        if (p->kind == XSD_CM_GROUP_REF) {
            /* resolved at match time so forward references need no
             * capture order; a missing or non-all group leaves the
             * schema's own constraint check to reject it */
            if (depth > 32 || !s) return -1;
            XsdGroupDef* g = xsd_find_group(s, p->name);
            if (!g || !g->model || g->model->kind != XSD_CM_ALL)
                return -1;
            if (all_flatten_particles(s, g->model->first_child, out,
                                      n, depth + 1) < 0)
                return -1;
            continue;
        }
        out[(*n)++] = p;
    }
    return *n;
}

static long all_flatten_resolve(struct leptris_xsd_schema* s, XsdCm* all,
                                XsdCm** out, long* n) {
    return all_flatten_particles(s, all->first_child, out, n, 0);
}

/* #2184: claim one particle's instance matches from the unclaimed
 * pool and count them against the particle's occurrence window.
 * Weak wildcards (§3.8.6): element particles claim first — a
 * wildcard particle absorbs only the children no element particle
 * matched, whichever order the schema wrote them in. Returns the
 * claimed count, or -1 when the particle's window is violated. */
static long all_claim_particle(XsdCm* p, struct leptris_xsd_schema* s,
                               const char* target_ns,
                               const char* const* names,
                               const char* const* ns_uris, size_t count,
                               unsigned char* claimed) {
    if (p->kind == XSD_CM_ANY) {
        long hits = 0;
        for (size_t i = 0; i < count; i++) {
            if (claimed[i]) continue;
            const char* uri = ns_uris ? ns_uris[i] : NULL;
            if (!oc_wildcard_admits(s, p, uri, names[i],
                                    p->any_unit_tns ? p->any_unit_tns
                                                    : target_ns))
                continue;
            claimed[i] = 1;
            hits++;
        }
        if (hits < p->min) return -1;
        if (p->max >= 0 && hits > p->max) return -1;
        return hits;
    }
    if (p->kind != XSD_CM_ELEMENT || !p->name) return 0;
    long hits = 0;
    for (size_t i = 0; i < count; i++) {
        if (claimed[i]) continue;
        if (p->max >= 0 && hits >= p->max) break;
        const char* uri = ns_uris ? ns_uris[i] : NULL;
        int child_qualified = uri && uri[0];
        int ns_ok = p->ns ? (!child_qualified || strcmp(uri, p->ns) == 0)
                          : !child_qualified;
        int named = strcmp(p->name, names[i]) == 0;
        const char* mns = NULL;
        if (!named && s) {
            /* #2184: substitution-group members count toward the
             * head's window (all002's <C/> under ref="c") */
            const XsdElementDecl* m =
                xsd_substitute_member_ns(s, names[i], uri, p->name,
                                         p->ns);
            if (m) {
                named = 1;
                mns = m->ns;
            }
        }
        if (named && mns) {
            /* a substituting member matches in ITS OWN namespace */
            ns_ok = child_qualified ? (mns[0] && strcmp(uri, mns) == 0)
                                    : !mns[0];
        }
        if (!named || !ns_ok) continue;
        claimed[i] = 1;
        hits++;
    }
    if (hits < p->min) return -1;
    if (p->max >= 0 && hits > p->max) return -1;
    return hits;
}

/* XSD xs:all at the model root: order-free, each particle within
 * its own occurrence window — a counting check over the particle
 * list (1.0: xs:all at the model root, each child a particle,
 * maxOccurs <= 1; 1.1 relaxes the windows, admits wildcard and
 * group-ref children, and substitution-group members count toward
 * their head's window). */
static int all_root_valid(struct leptris_xsd_schema* s, XsdCm* all,
                          const char* target_ns,
                          const char* const* names,
                          const char* const* ns_uris, size_t count) {
    /* the whole all is ABSENT (moxml#466, mgAa003/mgD013): with
     * minOccurs="0" an empty instance validates even when the
     * particles carry min=1 — their bounds apply only when the all
     * is present */
    if (count == 0 && all->min == 0) return 1;
    XsdCm* particles[XSD_ALL_PARTICLES_MAX];
    long n = 0;
    if (all_flatten_resolve(s, all, particles, &n) < 0) return 0;
    unsigned char stack_claimed[256];
    unsigned char* claimed = stack_claimed;
    if (count > sizeof(stack_claimed)) {
        claimed = (unsigned char*)calloc(count, 1);
        if (!claimed) return 0;
    } else {
        memset(claimed, 0, count);
    }
    int ok = 1;
    /* pass 1: element particles claim their matches */
    for (long i = 0; i < n && ok; i++) {
        XsdCm* p = particles[i];
        if (p->kind != XSD_CM_ELEMENT) continue;
        if (all_claim_particle(p, s, target_ns, names, ns_uris, count,
                               claimed) < 0)
            ok = 0;
    }
    /* pass 2: wildcards absorb what no element particle claimed */
    for (long i = 0; i < n && ok; i++) {
        XsdCm* p = particles[i];
        if (p->kind == XSD_CM_ELEMENT) continue;
        if (all_claim_particle(p, s, target_ns, names, ns_uris, count,
                               claimed) < 0)
            ok = 0;
    }
    /* every instance child must belong to a particle */
    for (size_t i = 0; i < count && ok; i++)
        if (!claimed[i]) ok = 0;
    if (claimed != stack_claimed) free(claimed);
    return ok;
}

/* ---- xs:all with open content (XSD 1.1 §3.4.4.3) ------------------ */

/* Suffix over an all: S = S1 + S2 where S1 is valid against the all
 * and every S2 element matches the wildcard (open009 — the boundary
 * is a prefix split). */
static int all_oc_suffix(XsdCm* all, XsdCm* w,
                         struct leptris_xsd_schema* s,
                         const char* target_ns,
                         const char* const* names,
                         const char* const* ns_uris, size_t count) {
    /* the all is order-free, but S1 must be a PREFIX: try every
     * split (instances are small; cap the quadratic walk) */
    if (count > 512) return 0;
    for (size_t k = 0; k <= count; k++) {
        if (!all_root_valid(s, all, target_ns, names, ns_uris,
                             k))
            continue;
        int ok = 1;
        for (size_t i = k; i < count && ok; i++) {
            const char* uri = ns_uris ? ns_uris[i] : NULL;
            if (!oc_wildcard_admits(s, w, uri, names[i], target_ns))
                ok = 0;
        }
        if (ok) return 1;
    }
    return 0;
}

/* Interleave over an all: S ∈ S1 × S2 — some subset goes to the
 * wildcard and the REST (order-free) satisfies the all (open008).
 * Subset enumeration with a size cap. */
static int all_oc_interleave(XsdCm* all, XsdCm* w,
                             struct leptris_xsd_schema* s,
                             const char* target_ns,
                             const char* const* names,
                             const char* const* ns_uris, size_t count) {
    if (count > 24) return 0;
    /* taken bit i: element i goes to the wildcard */
    unsigned long long mask = 0;
    unsigned long long limit = 1ULL << count;
    for (; mask < limit; mask++) {
        const char* rn[24];
        const char* ru[24];
        size_t m = 0;
        int ok = 1;
        for (size_t i = 0; i < count && ok; i++) {
            const char* uri = ns_uris ? ns_uris[i] : NULL;
            if ((mask >> i) & 1ULL) {
                if (!oc_wildcard_admits(s, w, uri, names[i],
                                        target_ns))
                    ok = 0;
            } else {
                rn[m] = names[i];
                ru[m] = uri;
                m++;
            }
        }
        if (!ok || m > 24) continue;
        if (all_root_valid(s, all, target_ns, rn, ru, m)) return 1;
    }
    return 0;
}

/* ---- #2256: the per-model automaton cache -------------------------- *
 *
 * The Thompson build (occurrence expansion + the interleave
 * self-loops) is a pure function of the model tree, which is frozen
 * once the compile-side folds have run. The cache hangs off the
 * model root (XsdCm.nfa_cache), so every occurrence of the position
 * and every validate run reuses one automaton instead of rebuilding
 * it per element. The trace build (no_oc) is built lazily — only
 * models carrying an open content ever need it. The cache frees
 * with the schema (xsd_cm_nfa_dispose from the XsdCm free walk). */
typedef struct {
    CmNfa n;        /* the main build, oc loops applied */
    CmNfa p;        /* the no_oc trace build (lazy) */
    int p_valid;    /* p holds a usable build */
    int bound_fail; /* the analytic bound crossed XSD_CM_NFA_MAX:
                     * every call reports -2 (the #1894 posture) */
} XsdCmNfaCache;

void xsd_cm_nfa_dispose(void* cache) {
    XsdCmNfaCache* c = (XsdCmNfaCache*)cache;
    if (!c) return;
    free(c->n.trans);
    free(c->n.eps_off);
    free(c->n.eps_to);
    free(c->n.sym_off);
    free(c->n.sym_to);
    free(c->p.trans);
    free(c->p.eps_off);
    free(c->p.eps_to);
    free(c->p.sym_off);
    free(c->p.sym_to);
    free(c);
}

/* The (cached) automaton for one model root. */
static XsdCmNfaCache* cm_nfa_cache(struct leptris_xsd_schema* s,
                                   XsdCm* model) {
    if (model->nfa_cache) return (XsdCmNfaCache*)model->nfa_cache;
    XsdCmNfaCache* c = (XsdCmNfaCache*)calloc(1, sizeof(*c));
    if (!c) return NULL;
    /* #1894: bound the expansion analytically BEFORE building — a
     * pathological occurrence product (nested finite maxOccurs)
     * rejects in microseconds instead of growing the automaton until
     * the process dies. The verdict is stable: cache the flag. */
    {
        size_t bound = 0;
        if (cm_bound_over(s, model, &bound, 0)) {
            c->bound_fail = 1;
            model->nfa_cache = c;
            return c;
        }
    }
    CmNfa* n = &c->n;
    n->s = s;
    n->start = nfa_state(n);
    n->accept = nfa_state(n);
    cm_build_occurrence(n, model, n->start, n->accept);
    if (n->overflow) {
        c->bound_fail = 1;
        model->nfa_cache = c;
        return c;
    }
    /* XSD 1.1 interleave open content (§3.4.4.3 cl. 3): S is an
     * interleave of the model-valid subsequence and the wildcard
     * span — after an absorbed span the model must RESUME wherever
     * it was, so every state with an outgoing symbol transition
     * carries a wildcard self-loop (the junction loops in
     * cm_build_children alone cannot re-enter a half-consumed
     * particle group: a/x1/b against (a+, b?) must accept). */
    if (model->open_any && model->oc_mode == 2) {
        size_t base = n->count;
        for (size_t i = 0; i < base; i++)
            if (n->trans[i].symbol >= 0)
                oc_loop(n, model, n->trans[i].from);
        if (n->overflow) {
            c->bound_fail = 1;
            model->nfa_cache = c;
            return c;
        }
    }
    nfa_index(n);
    model->nfa_cache = c;
    return c;
}

/* The trace build for the open-content attribution: particle-only
 * (no_oc), lazily built on the first traced occurrence. */
static CmNfa* cm_nfa_trace(struct leptris_xsd_schema* s, XsdCm* model,
                           XsdCmNfaCache* c) {
    if (c->p_valid) return &c->p;
    memset(&c->p, 0, sizeof(c->p));
    c->p.s = s;
    c->p.no_oc = 1;
    c->p.start = nfa_state(&c->p);
    c->p.accept = nfa_state(&c->p);
    cm_build_occurrence(&c->p, model, c->p.start, c->p.accept);
    if (c->p.overflow) {
        c->bound_fail = 1;
        return NULL;
    }
    nfa_index(&c->p);
    c->p_valid = 1;
    return &c->p;
}

int xsd_content_valid(struct leptris_xsd_schema* s, XsdCm* model,
                      const char* target_ns, const char* const* names,
                      const char* const* ns_uris, size_t count,
                      int* oc_from, unsigned char* oc_attr,
                      unsigned char* wc_attr, XsdCm** hit_particle) {
    if (!model) return -1;
    /* #2184: the weak-wildcard attribution trace — wc_attr[c] is 1
     * when child c advanced ONLY through wildcard transitions (the
     * same-name element particles could not take it). Zero for
     * particle-governed children; untouched when the caller passes
     * NULL. The xs:all counting walk has its own attribution (the
     * weak-wildcard precedence there) and leaves the trace unset. */
    if (wc_attr && count) memset(wc_attr, 0, count);
    if (model->kind == XSD_CM_ALL && model->first_child) {
        /* #2151: an open content over an xs:all model — the all's
         * counting walk takes the wildcards into account */
        if (model->open_any && model->oc_mode) {
            return model->oc_mode == 2
                       ? all_oc_interleave(model, model->open_any, s,
                                           target_ns, names, ns_uris,
                                           count)
                       : all_oc_suffix(model, model->open_any, s,
                                       target_ns, names, ns_uris,
                                       count);
        }
        return all_root_valid(s, model, target_ns, names, ns_uris,
                              count);
    }
    /* #2256: the compiled automaton lives with the model — built
     * once per schema position, reused by every occurrence and every
     * validate run (libxml2 compiles the content automaton into the
     * schema; the walk below is read-only on it). The build is a
     * pure function of the model tree, which is frozen after the
     * compile-side folds. */
    XsdCmNfaCache* c = cm_nfa_cache(s, model);
    if (!c) return 0; /* OOM: non-matching, the build-fail posture */
    if (c->bound_fail) return -2;
    CmNfa* n = &c->n;
    /* the #1894 analytic bound and the #2151 interleave self-loops
     * are part of the cached build (cm_nfa_cache); the run below is
     * read-only on the automaton. */

    /* #2151: the attribution trace (§3.4.4.3 cl. 2.3/3.3). Children
     * attributed to the open content type by the wildcard's
     * processContents instead of the name-matched particle; children
     * governed by a particle keep facing their declared type
     * (open025.n1: the mis-typed integer is caught). The per-child
     * verdict lands in oc_attr (1 = wildcard-attributed, 0 =
     * governed); oc_from keeps the first wildcard-attributed index
     * (or -1) for the reporting path. */
    if (oc_from || oc_attr) {
        if (oc_from) *oc_from = -1;
        if (oc_attr && count) memset(oc_attr, 0, count);
        if (model->open_any && model->oc_mode) {
            CmNfa* p = cm_nfa_trace(s, model, c);
            if (!p) return -2;
            StateSet plive;
            memset(&plive, 0, sizeof(plive));
            ss_add(&plive, p->start);
            ss_close(&plive, p);
            int died = -1;
            for (size_t ci = 0; ci < count; ci++) {
                StateSet next;
                memset(&next, 0, sizeof(next));
                const char* uri = ns_uris ? ns_uris[ci] : NULL;
                /* greedy particle-first (§3.4.4.3 cl. 3.3): when a
                 * model particle can match the child, the child is
                 * the particle's instance — the wildcard span may
                 * not claim it (open025.n1's mis-typed second <i>). */
                int hit_any = 0;
                for (size_t i = 0; i < plive.count; i++) {
                    size_t it = 0;
                    int ti;
                    while ((ti = nfa_next_sym(p, plive.states[i], &it)) >= 0) {
                        CmTrans* tr = &p->trans[ti];
                        XsdCm* q = tr->particle;
                        int hit = 0;
                        if (q->kind == XSD_CM_ELEMENT) {
                            const char* pns = q->ns;
                            int named =
                                (strcmp(q->name, names[ci]) == 0);
                            if (!named && s) {
                                const XsdElementDecl* m =
                                    xsd_substitute_member_ns(
                                        s, names[ci], uri, q->name,
                                        q->ns);
                                if (m) {
                                    named = 1;
                                    if (m->ns) pns = m->ns;
                                }
                            }
                            int child_ns = uri && uri[0];
                            /* #2151: mirror the main run's gate —
                             * the lenient no-global fallback narrows
                             * when the model carries open content */
                            int oc_open =
                                model->open_any && model->oc_mode;
                            int pns_ok =
                                pns ? (!child_ns ||
                                       (uri && strcmp(uri, pns) == 0))
                                    : (!child_ns ||
                                       (s && !oc_open &&
                                        !xsd_find_element_child_ns(
                                            s, names[ci], uri)));
                            hit = named && pns_ok;
                        } else if (q->kind == XSD_CM_ANY) {
                            if (any_ns_matches(q, uri,
                                               q->any_unit_tns
                                                   ? q->any_unit_tns
                                                   : target_ns) &&
                                !cm_not_ns_hits(q, uri,
                                                q->any_unit_tns
                                                    ? q->any_unit_tns
                                                    : target_ns) &&
                                !(q->not_qname &&
                                  cm_not_qname_hits(q->not_qname, s,
                                                    names[ci], uri)))
                                hit = 1;
                        }
                        if (hit) {
                            ss_add(&next, tr->to);
                            hit_any = 1;
                        }
                    }
                }
                if (hit_any) {
                    ss_free(&plive);
                    ss_move(&plive, &next);
                    ss_close(&plive, p);
                    continue;
                }
                ss_free(&next);
                /* no particle matches: the interleave wildcard may
                 * absorb the child in place (the walk stays); suffix
                 * mode ends the model's participation here — the old
                 * prefix-cut law (children from the divergence ride
                 * the wildcard) applies. */
                if (model->oc_mode == 2 &&
                    oc_wildcard_admits(s, model->open_any, uri,
                                       names[ci],
                                       model->open_any->any_unit_tns
                                           ? model->open_any->any_unit_tns
                                           : target_ns)) {
                    if (oc_attr) oc_attr[ci] = 1;
                    if (oc_from && *oc_from < 0) *oc_from = (int)ci;
                    continue;
                }
                died = (int)ci;
                break;
            }
            if (died < 0) {
                int paccept = 0;
                for (size_t i = 0; i < plive.count; i++)
                    if (plive.states[i] == p->accept) paccept = 1;
                if (!paccept) died = (int)count;
            }
            if (died >= 0 && model->oc_mode == 1) {
                /* suffix: extras trail — everything from the
                 * divergence on is the wildcard's (open047.v3's
                 * second <b> in a suffix shape) */
                if (oc_from) *oc_from = died;
                if (oc_attr && count)
                    for (size_t i = (died > 0 ? (size_t)died : 0);
                         i < count; i++)
                        oc_attr[i] = 1;
            }
            /* interleave with a dead walk: the content is invalid —
             * the walk's own attribution stands (the absorbed prefix
             * stays attributed, the killer child is governed). */
            ss_free(&plive);
        }
    }

    StateSet live;
    memset(&live, 0, sizeof(live));
    ss_add(&live, n->start);
    ss_close(&live, n);

    /* #2221: the per-child particle trace — WHICH particle consumed
     * each child (XSD 1.0 §3.9.3: assessment binds the instance
     * element to the particle it matched, so a same-named LOCAL
     * particle governs only its own slot and a wildcard-absorbed
     * child faces the wildcard's processContents). Element-first:
     * when several live branches could take the child, the element
     * particle wins the attribution (greedy particle-first, the same
     * law the open-content trace rides — §3.4.4.3 cl. 3.3); UPA-valid
     * models are deterministic, so the corner only exists for
     * UPA-violating schemas where any reading is acceptable. Borrowed
     * pointers (model-owned); entries may stay NULL when the walk
     * dies mid-sequence — the caller gates on a full (accepted)
     * walk. */
    for (size_t c = 0; c < count; c++) {
        StateSet next;
        memset(&next, 0, sizeof(next));
        const char* uri = ns_uris ? ns_uris[c] : NULL;
        int particle_hit = 0;
        int wc_hit = 0;
        XsdCm* elem_hit = NULL;
        XsdCm* wild_hit = NULL;
        for (size_t i = 0; i < live.count; i++) {
            size_t it = 0;
            int ti;
            while ((ti = nfa_next_sym(n, live.states[i], &it)) >= 0) {
                CmTrans* tr = &n->trans[ti];
                XsdCm* p = tr->particle;
                if (p->kind == XSD_CM_ELEMENT) {
                    /* elemZ020: the ns gate is asymmetric — a
                     * qualified particle matches its own ns but
                     * leniently admits a no-ns child (the pinned
                     * #1871 corpus posture); an unqualified
                     * particle (ns NULL) is strict: no-ns children
                     * only. A substitute hit rides the MEMBER's
                     * own ns (cross-ns groups, #1881 sets). */
                    const char* pns = p->ns;
                    int named = (strcmp(p->name, names[c]) == 0);
                    int direct = named;
                    if (!named && n->s) {
                        const XsdElementDecl* m =
                            xsd_substitute_member_ns(n->s, names[c],
                                                     uri, p->name,
                                                     p->ns);
                        if (m) {
                            named = 1;
                            if (m->ns) pns = m->ns;
                        }
                    }
                    int child_ns = uri && uri[0];
                    /* #2151: the lenient no-global fallback narrows
                     * when the model carries an open content
                     * wildcard — the wildcard's namespace set is the
                     * openness boundary, and the particle's leniency
                     * would silently widen past it (open047.n1: the
                     * unqualified <b> must not swallow the
                     * disallowed.com <b> the union excludes). */
                    int oc_open = model->open_any && model->oc_mode;
                    int pns_ok;
                    if (pns) {
                        if (p->ns_explicit) {
                            /* #2184 (target001/s3_2_3ii04-ii05): the
                             * ns came from the declaration's OWN
                             * @targetNamespace — the declaration's
                             * {target namespace} IS the particle's
                             * match set, no elemZ020 leniency: a
                             * no-ns child misses */
                            pns_ok = child_ns && uri &&
                                     strcmp(uri, pns) == 0;
                        } else {
                            /* elemZ020: the ns gate is asymmetric —
                             * a qualified particle matches its own
                             * ns but leniently admits a no-ns child
                             * (the pinned #1871 corpus posture). */
                            pns_ok = !child_ns ||
                                     (uri && strcmp(uri, pns) == 0);
                        }
                    } else {
                        pns_ok = !child_ns ||
                                 (n->s && !oc_open &&
                                  !xsd_find_element_child_ns(
                                      n->s, names[c], uri));
                    }
                    if (named && pns_ok) {
                        ss_add(&next, tr->to);
                        particle_hit = 1;
                        /* the trace binds the DECLARATION the child
                         * matched: a substitute hit rides the member's
                         * own global declaration (elemZ020), so only
                         * direct-name matches carry the head particle
                         * here — substitute hits stay untraced and the
                         * typing walk resolves the member decl. */
                        if (direct && !elem_hit) elem_hit = p;
                    }
                } else if (p->kind == XSD_CM_ANY) {
                    /* #1735: ##targetNamespace/##other are relative
                     * to the DECLARING unit's tns */
                    if (!any_ns_matches(p, uri,
                                        p->any_unit_tns
                                            ? p->any_unit_tns
                                            : target_ns))
                        continue;
                    /* #2151: the @notNamespace exclusion */
                    if (cm_not_ns_hits(p, uri,
                                       p->any_unit_tns
                                           ? p->any_unit_tns
                                           : target_ns))
                        continue;
                    /* XSD 1.1 notQName (moxml#460): a hit on the
                     * negative list excludes the name regardless of
                     * the positive filter. ##defined resolves against
                     * the schema's global element declarations;
                     * prefix-less literals compare no-namespace
                     * names; prefixed QNames are deferred (they need
                     * instance-side prefix resolution). */
                    if (p->not_qname &&
                        cm_not_qname_hits(p->not_qname, n->s,
                                          names[c], uri))
                        continue;
                    ss_add(&next, tr->to);
                    wc_hit = 1;
                    if (!wild_hit) wild_hit = p;
                }
            }
        }
        /* #2184: the greedy attribution — the element particle wins
         * when ANY live state could take the child (§3.4.4.3's
         * particle-first law); only a child no particle could take
         * rides the wildcard. */
        if (wc_attr) wc_attr[c] = (!particle_hit && wc_hit) ? 1 : 0;
        /* #2221: the per-child particle trace — element-first: the
         * DIRECT-name element particle outranks the wildcard slot;
         * substitute-only hits stay untraced (both NULL) and the
         * typing walk resolves the member declaration. */
        if (hit_particle)
            hit_particle[c] = elem_hit ? elem_hit : wild_hit;
        ss_free(&live);
        ss_move(&live, &next);
        ss_close(&live, n);
        if (live.count == 0) return 0;
    }

    int accept = 0;
    for (size_t i = 0; i < live.count; i++)
        if (live.states[i] == n->accept) accept = 1;
    ss_free(&live);
    return accept;
}
