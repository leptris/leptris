/* xslt/xslt_pattern.c — XSLT 1.0 match patterns (TODO.transform 01).
 *
 * §5.2: a node matches a pattern when one of its alternatives
 * SELECTS it. Correct evaluation walks the ANCESTOR LADDER: the
 * alternative is evaluated with each ancestor as context, and the
 * node must appear in the result (this is what "b/c" matching a c
 * under b means — the suffix is tested at every level).
 *
 * SSOT: alternatives are ordinary compiled XPath expressions; the
 * matcher adds only the contains-the-node test. Documented v1 edge:
 * a RELATIVE single-name pattern matching the ROOT element is
 * special-cased (the evaluator's context is the root element, not a
 * document node, so child::name cannot select the root itself). */
#include "xslt_internal.h"
#include "../dom/element.h"   /* LeptrisAttributeNode */
#include "../dom/edges.h"     /* O(1) parent / next-sibling edges (#2414) */
#include <stdio.h>

/* ============================================================
 * Compiled step ladder (pattern-compiler fast path)
 *
 * A child-axis alternative like book[title] or a/b/c costs O(sib-
 * lings) per candidate on the general ladder: each ancestor rung
 * evaluates the expression as a downward XPath and membership-
 * scans the result. The compiled ladder inverts the question —
 * the LAST step is tested against the candidate directly (one
 * predicate eval on its own subtree) and the earlier steps are
 * name/kind checks walking UP the parent chain. O(depth).
 * ============================================================ */

static void pat_step_free(XsltPatStep* s) {
    if (!s) return;
    if (s->name) free(s->name);
    if (s->prefix) free(s->prefix);
    if (s->preds) {
        for (int i = 0; i < s->n_preds; i++)
            leptris_xpath_compiled_free(s->preds[i]);
        free(s->preds);
        s->preds = NULL;
        s->n_preds = 0;
    }
}

void xslt_pattern_steps_free(XsltPattern* p) {
    if (!p || !p->steps) return;
    for (int i = 0; i < p->n_steps; i++) pat_step_free(&p->steps[i]);
    free(p->steps);
    p->steps = NULL;
    p->n_steps = 0;
    p->steps_valid = 0;
}

static int ncname_char(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
           (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.';
}

/* Does a compiled predicate reference any variable? Stops at the
 * first hit. */
static int pat_pred_var_visit(void* ud, const char* name) {
    (void)name;
    *(int*)ud = 1;
    return 1;
}

static int pat_pred_has_var(LeptrisXPathCompiled c) {
    int hit = 0;
    xpath_compiled_walk_vars(c, pat_pred_var_visit, &hit);
    return hit;
}

/* Parse one step at *pp (advancing past it). Returns 0 on a shape
 * the fast path does not model — the caller falls back to the
 * general ladder. Whitespace between tokens is tolerated. */
static int parse_pat_step(const char** pp, const char* end,
                          XsltPatStep* s) {
    const char* p = *pp;
    memset(s, 0, sizeof(*s));
    while (p < end && (*p == ' ' || *p == '\t')) p++;
    if (p >= end) return 0;
    if (*p == '@') { s->is_attr = 1; p++; }
    if (p < end && *p == '*') {
        p++;
    /* Node-type tests FIRST: "node(" also starts with an NCName, so
     * the name branch below would swallow the keyword and then fail
     * on its '(' — leaving steps_valid=0 and sending every match of
     * node()/text()/comment()/processing-instruction() into the
     * ancestor ladder (O(width) per node: the identity transform's
     * @*|node() went quadratic). The bare names "node"/"text" still
     * parse as name tests: the keyword check requires the '('. */
    } else if (p + 5 <= end && strncmp(p, "node(", 5) == 0) {
        s->kind = 1; p += 5;
    } else if (p + 5 <= end && strncmp(p, "text(", 5) == 0) {
        s->kind = 2; p += 5;
    } else if (p + 8 <= end && strncmp(p, "comment(", 8) == 0) {
        s->kind = 3; p += 8;
    } else if (p + 23 <= end &&
               strncmp(p, "processing-instruction(", 23) == 0) {
        s->kind = 4; p += 23;
    } else if (p < end && ncname_char(*p) && *p != '-') {
        const char* st = p;
        while (p < end && ncname_char(*p)) p++;
        size_t n = (size_t)(p - st);
        if (p < end && *p == ':') {
            /* Qualified name test prefix:local or prefix:*. Prefixed
             * ATTRIBUTE tests stay on the general ladder. */
            const char* ls;
            size_t ln;
            if (s->is_attr) return 0;
            p++;                      /* past ':' */
            ls = p;
            if (p < end && *p == '*') {
                p++;
            } else if (p < end && ncname_char(*p) && *p != '-') {
                while (p < end && ncname_char(*p)) p++;
            } else {
                return 0;
            }
            ln = (size_t)(p - ls);
            s->prefix = (char*)malloc(n + 1);
            if (!s->prefix) return 0;
            memcpy(s->prefix, st, n);
            s->prefix[n] = 0;
            s->name = (char*)malloc(ln + 1);
            if (!s->name) { free(s->prefix); s->prefix = NULL; return 0; }
            memcpy(s->name, ls, ln);
            s->name[ln] = 0;
        } else {
            s->name = (char*)malloc(n + 1);
            if (!s->name) return 0;
            memcpy(s->name, st, n);
            s->name[n] = 0;
        }
    } else {
        return 0;
    }
    while (p < end && (*p == ' ' || *p == '\t')) p++;
    if (s->kind) {
        if (p >= end || *p != ')') { pat_step_free(s); return 0; }
        p++;
    }
    /* Optional [pred]... — one or more, each balanced to its close. */
    while (p < end && *p == '[') {
        int depth = 0;
        const char* st = p;
        const char* body;
        size_t blen;
        char* dup;
        LeptrisXPathCompiled c;
        while (p < end) {
            if (*p == '[') depth++;
            else if (*p == ']') { depth--; if (!depth) break; }
            p++;
        }
        if (p >= end || depth) { pat_step_free(s); return 0; }
        if (s->n_preds >= 8) { pat_step_free(s); return 0; }
        /* A predicate is evaluated at the step's own matched node
         * (any step: earlier-step predicates are checked at the
         * ancestor that step resolves to). */
        body = st + 1;
        blen = (size_t)(p - body);
        while (blen && (body[0] == ' ')) { body++; blen--; }
        while (blen && body[blen-1] == ' ') blen--;
        /* Pattern predicates are positional over the node-list being
         * PROCESSED (§11.5) — position()/last() here do not mean
         * the singleton context the fast path evaluates in. Any
         * mention disqualifies the fast path for this pattern. */
        for (size_t k = 0; k + 8 <= blen; k++) {
            if (strncmp(body + k, "position(", 9) == 0 ||
                strncmp(body + k, "last(", 5) == 0) {
                pat_step_free(s);
                return 0;
            }
        }
        dup = (char*)malloc(blen + 1);
        if (!dup) { pat_step_free(s); return 0; }
        memcpy(dup, body, blen);
        dup[blen] = 0;
        c = leptris_xpath_compile(dup);
        free(dup);
        if (!c) { pat_step_free(s); return 0; }
        if (!s->preds_have_vars && pat_pred_has_var(c))
            s->preds_have_vars = 1;
        {
            LeptrisXPathCompiled* np = (LeptrisXPathCompiled*)
                realloc(s->preds,
                        (size_t)(s->n_preds + 1) * sizeof(*np));
            if (!np) {
                leptris_xpath_compiled_free(c);
                pat_step_free(s);
                return 0;
            }
            s->preds = np;
            s->preds[s->n_preds++] = c;
        }
        p++;   /* past ']' */
        while (p < end && (*p == ' ' || *p == '\t')) p++;
    }
    while (p < end && (*p == ' ' || *p == '\t')) p++;
    *pp = p;
    return 1;
}

void xslt_pattern_compile_steps(XsltPattern* p, const char* src) {
    if (!p || !src) return;
    const char* q = src;
    while (*q == ' ') q++;
    if (!*q) return;
    p->steps_absolute = (*q == '/');
    if (p->steps_absolute) q++;
    /* "//" never compiles to the ladder. */
    if (*q == '/') return;

    XsltPatStep steps_buf[32];
    int n = 0;
    int next_desc = 0;
    const char* end = src + strlen(src);
    while (q < end) {
        if (n >= 32) goto fail;
        if (!parse_pat_step(&q, end, &steps_buf[n])) goto fail;
        steps_buf[n].desc_sep = next_desc;
        n++;
        if (q >= end) break;
        if (*q != '/') goto fail;   /* trailing junk */
        q++;
        if (q >= end) goto fail;    /* trailing '/' */
        next_desc = 0;
        if (*q == '/') {            /* '//' — descendant-or-self step */
            next_desc = 1;
            q++;
            if (q >= end) goto fail;
        }
    }
    if (n == 0) return;
    /* A '//' step can match any ancestor including the DOCUMENT
     * node (node() does), which the ladder's parent-chain walk never
     * visits — leave that shape to the general ladder. */
    {
        int has_desc = 0;
        for (int i = 1; i < n; i++)
            if (steps_buf[i].desc_sep) has_desc = 1;
        if (has_desc) {
            for (int i = 0; i < n; i++)
                if (steps_buf[i].kind == 1) goto fail;
        }
    }
    p->steps = (XsltPatStep*)calloc((size_t)n, sizeof(XsltPatStep));
    if (!p->steps) goto fail;
    memcpy(p->steps, steps_buf, (size_t)n * sizeof(XsltPatStep));
    p->n_steps = n;
    p->steps_valid = 1;
    return;
fail:
    for (int i = 0; i < n; i++) pat_step_free(&steps_buf[i]);
    p->steps_valid = 0;
}

/* Node-test match of one ladder step against a node: 1 match, 0 no
 * match, -1 undetermined (the general ladder decides). Prefixed
 * tests resolve through the template's ns set (XPath 1.0 §2.3); an
 * unprefixed name test matches ONLY no-namespace elements. */
static int step_nodetest_at(const XsltPatStep* s, LeptrisNodeRef n,
                            LeptrisXPathNsSet ns) {
    if (!n) return 0;
    int ty = leptris_node_get_type(n);
    if (s->is_attr) {
        if (ty != LEPTRIS_NODE_TYPE_ATTRIBUTE) return 0;
        if (!s->name) return 1;
        LeptrisAttributeNode* a = (LeptrisAttributeNode*)n;
        return a->name && strcmp(a->name, s->name) == 0;
    }
    switch (s->kind) {
        case 0: {   /* name test (name NULL = *) — elements only */
            LeptrisElement e;
            const char* nn;
            const char* uri;
            if (ty != LEPTRIS_NODE_TYPE_ELEMENT) return 0;
            if (!s->name) return 1;
            e = (LeptrisElement)n;
            nn = leptris_element_get_name(e);
            if (s->prefix) {
                const char* want = ns
                    ? leptris_xpath_ns_lookup(
                          (const struct leptris_xpath_ns_map*)ns,
                          s->prefix, strlen(s->prefix))
                    : NULL;
                if (!want) return -1;   /* unbound: general ladder */
                uri = leptris_element_get_namespace_uri(e);
                if (!uri || strcmp(uri, want) != 0) return 0;
                if (s->name[0] == '*' && s->name[1] == 0) return 1;
                return nn && strcmp(nn, s->name) == 0;
            }
            if (!nn || strcmp(nn, s->name) != 0) return 0;
            uri = leptris_element_get_namespace_uri(e);
            return (!uri || !uri[0]) ? 1 : 0;
        }
        case 1: return 1;   /* node() */
        case 2: return ty == LEPTRIS_NODE_TYPE_TEXT ||
                       ty == LEPTRIS_NODE_TYPE_CDATA;
        case 3: return ty == LEPTRIS_NODE_TYPE_COMMENT;
        case 4: return ty == LEPTRIS_NODE_TYPE_PI;
        default: return 0;
    }
}

/* Whether n is at position `num` among its siblings matching the
 * step's node test (XPath §2.4: a numeric predicate compares against
 * the context position). ONE forward walk of the parent's child chain
 * from the first child — next-sibling edges are O(1), while the
 * public previous_sibling() re-walks the chain from the top on every
 * call — and the walk STOPS the moment the count reaches `num` (the
 * predicate holds iff that child is n; passing n below `num` is a
 * miss). A [1] pattern therefore tests the FIRST child, never the
 * parent's width: the 7c9b6f74 early-exit walk still called
 * previous_sibling() per candidate, which is O(siblings) per call —
 * the transform stayed quadratic in the sibling count (leptris#2414). */
static int step_position_matches(const XsltPatStep* s, LeptrisNodeRef n,
                                 LeptrisXPathNsSet ns, double num) {
    if (!(num >= 1.0)) return 0; /* [0], a negative, NaN: no position matches */
    LeptrisElement parent = leptris_node_parent_inline(n);
    if (!parent) return num == 1.0; /* parentless: position 1 */
    int seen_n = 0;
    unsigned long pos = 0;
    for (LeptrisNodeRef c = (LeptrisNodeRef)leptris_elem_first_child(parent);
         c; c = (LeptrisNodeRef)leptris_tree_node_next_sibling(c)) {
        if (step_nodetest_at(s, c, ns) == 1) {
            pos++;
            if ((double)pos == num) return c == n;
        }
        if (c == n) {
            seen_n = 1;
            break; /* n's position is < num */
        }
    }
    return !seen_n && num == 1.0; /* n not in the chain: the old pos=1 */
}

/* One ladder step against one node: node test + predicate. 1 match,
 * 0 no match, -1 undetermined (the general ladder decides). */
static int step_matches_at(const XsltPatStep* s, LeptrisNodeRef n,
                           LeptrisDocument doc, LeptrisXPathNsSet ns,
                           XsltPatternEvalFn hook, void* ud) {
    int nt = step_nodetest_at(s, n, ns);
    if (nt != 1) return nt;
    for (int pi = 0; pi < s->n_preds; pi++) {
        LeptrisXPathCompiled pred = s->preds[pi];
        struct leptris_xpath_result* r;
        if (s->preds_have_vars) {
            if (!hook) return -1;   /* no variable route here */
            /* Variables resolve through the exec hook (template
             * dispatch / key / group patterns): the plain route has
             * no variable frame and unbound $var fails the match. */
            r = hook(ud, pred, doc, (LeptrisElement)n);
        } else {
            /* #2486: the pattern predicate result is consumed
             * (boolean test) and freed right here — the unpublished
             * eval skips the publish pass (owned-member listing) the
             * public entry pays. The ns route keeps its published
             * entry. */
            r = ns ? leptris_xpath_compiled_eval_ns(pred, doc,
                                                    (LeptrisElement)n, ns)
                   : leptris_xpath_compiled_eval_plain(pred, doc,
                                                       (LeptrisElement)n);
        }
        int m;
        if (!r) return 0;
        if (r->type == XPATH_RESULT_NUMBER) {
            double num;
            if (s->is_attr || pi != 0) {
                /* attribute order — or a position over the node-set
                 * a preceding predicate filters: general ladder */
                leptris_xpath_result_free(r);
                return -1;
            }
            /* A numeric predicate is true iff the context position
             * equals the number (§2.4). */
            num = leptris_xpath_result_number(r);
            leptris_xpath_result_free(r);
            if (!step_position_matches(s, n, ns, num)) return 0;
            continue;
        }
        m = xpath_to_boolean(r) ? 1 : 0;
        leptris_xpath_result_free(r);
        if (!m) return 0;
    }
    return 1;
}

/* Ancestor step of the ladder: n matched step i, verifies the
 * earlier steps. '/' requires the parent to match step i-1; '//'
 * accepts ANY ancestor. Returns 1 match, 0 no match, -1
 * undetermined. */
static int pat_ladder_up(const XsltPattern* p, int i, LeptrisNodeRef n,
                         LeptrisDocument doc, LeptrisXPathNsSet ns,
                         int* budget, XsltPatternEvalFn hook, void* ud) {
    if (*budget <= 0) return -1;   /* pathological '//' chain: ladder */
    (*budget)--;
    if (i == 0) {
        if (!p->steps_absolute) return 1;
        {
            LeptrisNodeRef up = (LeptrisNodeRef)leptris_node_parent(n);
            if (!up &&
                leptris_node_get_type(n) == LEPTRIS_NODE_TYPE_ATTRIBUTE)
                up = (LeptrisNodeRef)((LeptrisAttributeNode*)n)->owner;
            if (!up) {
                /* The tree root's parent is the document node —
                 * resolved lazily like the general ladder's final
                 * rung. */
                up = (LeptrisNodeRef)leptris_document_get_node(
                    (struct leptris_document*)doc);
            }
            if (!up ||
                leptris_node_get_type(up) != LEPTRIS_NODE_TYPE_DOCUMENT)
                return 0;
        }
        return 1;
    }
    {
        const XsltPatStep* prev = &p->steps[i - 1];
        int desc = p->steps[i].desc_sep;
        LeptrisNodeRef up = (LeptrisNodeRef)leptris_node_parent(n);
        if (!up && leptris_node_get_type(n) == LEPTRIS_NODE_TYPE_ATTRIBUTE)
            up = (LeptrisNodeRef)((LeptrisAttributeNode*)n)->owner;
        if (!up) {
            if (desc) return 0;      /* no ancestor left to match */
            return -1;   /* detached/doc-level: the general ladder */
        }
        if (!desc) {
            int m;
            if (leptris_node_get_type(up) == LEPTRIS_NODE_TYPE_DOCUMENT)
                /* The document rung (doc-children patterns) belongs
                 * to the general matcher. */
                return -1;
            m = step_matches_at(prev, up, doc, ns, hook, ud);
            if (m != 1) return m;
            return pat_ladder_up(p, i - 1, up, doc, ns,
                                 budget, hook, ud);
        }
        /* '//': any strict ancestor may serve as the step. */
        for (LeptrisNodeRef a = up; a;
             a = (LeptrisNodeRef)leptris_node_parent(a)) {
            int m;
            if (leptris_node_get_type(a) == LEPTRIS_NODE_TYPE_DOCUMENT)
                break;
            m = step_matches_at(prev, a, doc, ns, hook, ud);
            if (m == -1) return -1;
            if (m == 1) {
                int r = pat_ladder_up(p, i - 1, a, doc, ns,
                                      budget, hook, ud);
                if (r != 0) return r;   /* 1, or -1 undetermined */
            }
        }
        return 0;
    }
}

/* Fast-path answer for one alternative: 1 match, 0 no match,
 * -1 undetermined (fall back to the general ladder). */
static int steps_fast_match(const XsltPattern* p, LeptrisElement node,
                            LeptrisDocument doc, LeptrisXPathNsSet ns,
                            XsltPatternEvalFn hook, void* ud) {
    int m;
    int budget = 4096;
    if (!p->steps_valid || p->n_steps == 0) return -1;
    m = step_matches_at(&p->steps[p->n_steps - 1], (LeptrisNodeRef)node,
                        doc, ns, hook, ud);
    if (m != 1) return m;
    return pat_ladder_up(p, p->n_steps - 1, (LeptrisNodeRef)node, doc, ns,
                         &budget, hook, ud);
}


/* Node identity for pattern membership. The attribute/namespace
 * axes mint FRESH synthetic nodes on every evaluation — pointer
 * equality never holds for them. Attributes are value-objects:
 * identity is (owner, name). */
static int same_node(LeptrisNodeRef a, LeptrisNodeRef b) {
    if (a == b) return 1;
    if (!a || !b) return 0;
    if (leptris_node_get_type(a) != LEPTRIS_NODE_TYPE_ATTRIBUTE ||
        leptris_node_get_type(b) != LEPTRIS_NODE_TYPE_ATTRIBUTE)
        return 0;
    LeptrisAttributeNode* aa = (LeptrisAttributeNode*)a;
    LeptrisAttributeNode* ab = (LeptrisAttributeNode*)b;
    return aa->owner == ab->owner &&
           aa->name && ab->name && strcmp(aa->name, ab->name) == 0;
}

static int nodeset_contains(LeptrisXPathResult r, LeptrisElement node) {
    size_t n = leptris_xpath_result_count(r);
    for (size_t i = 0; i < n; i++) {
        if (same_node(leptris_xpath_result_get_node(r, i),
                      (LeptrisNodeRef)node))
            return 1;
    }
    return 0;
}

/* Does this alternative select `node` when evaluated from `ctx`?
 * `hook` (when set) replaces the eval route wholesale — the caller
 * owns namespace AND variable resolution then. */
static int selects_from(LeptrisXPathCompiled expr, LeptrisDocument doc,
                        LeptrisElement ctx, LeptrisElement node,
                        LeptrisXPathNsSet ns,
                        XsltPatternEvalFn hook, void* ud) {
    struct leptris_xpath_result* r;
    if (hook) {
        r = hook(ud, expr, doc, ctx);
    } else {
        r = ns ? leptris_xpath_compiled_eval_ns(expr, doc, ctx, ns)
               : leptris_xpath_compiled_eval(expr, doc, ctx);
    }
    if (!r) return 0;
    int hit = nodeset_contains(r, node);
    leptris_xpath_result_free(r);
    return hit;
}

/* "/" (the root pattern) matches ONLY the document node. */
static int alt_is_root_pattern(const XsltPattern* alt) {
    const char* e = leptris_xpath_compiled_text(alt->expr);
    if (!e) return 0;
    while (*e == ' ' || *e == '\t' || *e == '\n' || *e == '\r') e++;
    if (*e != '/') return 0;
    e++;
    while (*e == ' ' || *e == '\t' || *e == '\n' || *e == '\r') e++;
    return *e == 0;
}

int xslt_pattern_matches_ex(const XsltPattern* p, LeptrisElement node,
                            LeptrisDocument doc, LeptrisXPathNsSet ns,
                            XsltPatternEvalFn hook, void* ud) {
    if (!p || !node || !doc) return 0;

    /* A pattern matches within the tree the NODE lives in. The
     * caller passes the source document; for foreign nodes —
     * document() results, RTF fragments via exsl:node-set — the
     * source's root and document rung select nothing, so templates
     * silently never matched fragment roots (bug-65). Derive the
     * node's own document when it differs. */
    {
        int nty = leptris_node_get_type((LeptrisNodeRef)node);
        if (nty != LEPTRIS_NODE_TYPE_DOCUMENT) {
            struct leptris_document* own = NULL;
            LeptrisNodeRef top = (LeptrisNodeRef)node;
            if (nty == LEPTRIS_NODE_ATTRIBUTE)
                top = (LeptrisNodeRef)((LeptrisAttributeNode*)node)->owner;
            if (top) {
                for (;;) {
                    LeptrisElement up = leptris_node_parent(top);
                    if (!up) break;
                    top = (LeptrisNodeRef)up;
                }
                if (leptris_node_get_type(top) ==
                    LEPTRIS_NODE_TYPE_DOCUMENT)
                    own = ((LeptrisDocumentNode*)top)->doc;
            }
            /* Doc-level nodes are parentless by design (#580) and
             * result-tree elements link no doc back-pointer through
             * the climb — elements resolve their owner document.
             * The climb stops at the tree ROOT element (its parent
             * is NULL, not the document node), so first compare
             * against the caller's own root — one O(1) field read
             * versus leptris_element_get_document's full climb +
             * root-map probe, which profiled as 56% of a dispatch
             * transform (one resolution per pattern evaluation). */
            if (!own && nty == LEPTRIS_NODE_ELEMENT) {
                if (top == (LeptrisNodeRef)leptris_document_root(doc))
                    own = (struct leptris_document*)doc;
                else
                    own = (struct leptris_document*)
                        leptris_element_get_document(node);
            }
            if (own && own != (struct leptris_document*)doc)
                doc = (LeptrisDocument)own;
        }
    }

    LeptrisElement root = leptris_document_root(doc);
    int node_is_doc = leptris_node_get_type((LeptrisNodeRef)node) ==
                      LEPTRIS_NODE_TYPE_DOCUMENT;

    for (const XsltPattern* alt = p; alt; alt = alt->next) {
        if (alt_is_root_pattern(alt)) {
            if (node_is_doc) return 1;
            continue;   /* "/" never matches any other node */
        }
        if (node_is_doc) continue;   /* nothing else matches the root */

        /* Root-element special case: a single bare NAME (or *)
         * matches the root element by name — retained for documents
         * without a document node in play. */
        if (node == root && alt->expr_name_only) {
            const char* n = leptris_element_get_name(node);
            if ((alt->expr_name[0] == '*' && alt->expr_name[1] == 0) ||
                (n && strcmp(n, alt->expr_name) == 0)) {
                return 1;
            }
        }

        /* Compiled ladder first: one predicate eval plus a parent
         * walk, no downward scans. -1 = shape it does not model
         * (or an undetermined edge) — the general ladder decides. */
        int fm = steps_fast_match(alt, node, doc, ns, hook, ud);
        if (fm == 1) return 1;
        if (fm == 0) continue;

        /* Ancestor ladder: each ancestor as the evaluation context,
         * with the DOCUMENT node as the final rung so child-axis
         * patterns (node(), NAME, *) reach the root element. */
        for (LeptrisElement ctx = node; ctx; ) {
            if (selects_from(alt->expr, doc, ctx, node, ns, hook, ud))
                return 1;
            LeptrisElement up = leptris_node_parent((LeptrisNodeRef)ctx);
            if (!up &&
                leptris_node_get_type((LeptrisNodeRef)ctx) ==
                    LEPTRIS_NODE_TYPE_ATTRIBUTE) {
                /* Attributes hang off their owner, not the child
                 * chain — @-pattern rungs evaluate from the owner
                 * (this hop fires at the node's own rung too: an
                 * attribute's parent IS its owner). */
                up = ((LeptrisAttributeNode*)ctx)->owner;
            }
            if (!up) {
                LeptrisElement dnode = (LeptrisElement)
                    leptris_document_get_node(
                        (struct leptris_document*)doc);
                if (ctx != root) {
                    /* Detached subtree — or a document-level node
                     * (prolog/epilog comment/PI, parentless by
                     * design since #580). Offer the document rung:
                     * child-axis patterns (node(),
                     * processing-instruction()) must still match
                     * these from the document's child axis. */
                    if (dnode && dnode != (LeptrisElement)node &&
                        selects_from(alt->expr, doc, dnode, node,
                                     ns, hook, ud))
                        return 1;
                    break;
                }
                /* root's parent = the document node (final rung) */
                if (!dnode || dnode == (LeptrisElement)node) break;
                if (selects_from(alt->expr, doc, dnode, node,
                                 ns, hook, ud))
                    return 1;
                break;
            }
            ctx = up;
        }
    }
    return 0;
}

int xslt_pattern_matches(const XsltPattern* p, LeptrisElement node,
                         LeptrisDocument doc, LeptrisXPathNsSet ns) {
    return xslt_pattern_matches_ex(p, node, doc, ns, NULL, NULL);
}
