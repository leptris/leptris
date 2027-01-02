/* lib/src/xpath/compiler.c — XPath AST → bytecode (TODO 120)
 *
 * Walks the AST and emits bytecode + populates the constant pool.
 *
 * Phase F design: every AST node compiles to a sequence of opcodes.
 *   - XPATH_AST_NUMBER / STRING  → BC_LITERAL_*
 *   - XPATH_AST_ABSOLUTE_PATH    → BC_PATH_ABSOLUTE + step sequence
 *   - XPATH_AST_RELATIVE_PATH / PATH_EXPR → BC_PATH_RELATIVE + steps
 *   - XPATH_AST_STEP (bare)      → BC_PATH_RELATIVE + BC_AXIS_STEP
 *   - XPATH_AST_OPERATOR         → operands then BC_BINARY_OP
 *   - XPATH_AST_FUNCTION_CALL    → BC_FUNC_CALL (const-pool refs AST)
 *   - everything else            → BC_FALLBACK_EVAL (const-pool refs AST)
 *
 * The VM handles each opcode inline (vm.c). Fallback preserves
 * completeness — any AST node we don't specifically compile still
 * evaluates correctly via evaluate_expr.
 *
 * Open/closed: adding a new inline handler = add a case here + add
 * a case to the VM switch. No existing case changes.
 */
#include "bytecode.h"
#include "evaluator_internal.h"
#include "../leptris_internal.h"
#include <string.h>
#include <math.h>

typedef struct {
    LeptrisXPathBytecode* bc;
    int error;
} CompilerState;

static int reserve_code(CompilerState* st, size_t extra) {
    if (st->bc->code_len + extra <= st->bc->code_cap) return 0;
    size_t new_cap = st->bc->code_cap ? st->bc->code_cap : 64;
    while (new_cap < st->bc->code_len + extra) new_cap *= 2;
    unsigned char* grown = (unsigned char*)realloc(st->bc->code, new_cap);
    if (!grown) { st->error = 1; return -1; }
    st->bc->code = grown;
    st->bc->code_cap = new_cap;
    return 0;
}

static int reserve_constants(CompilerState* st, size_t extra) {
    if (st->bc->const_count + extra <= st->bc->const_cap) return 0;
    size_t new_cap = st->bc->const_cap ? st->bc->const_cap : 16;
    while (new_cap < st->bc->const_count + extra) new_cap *= 2;
    XPathConstant* grown = (XPathConstant*)realloc(st->bc->constants,
                                                    new_cap * sizeof(XPathConstant));
    if (!grown) { st->error = 1; return -1; }
    st->bc->constants = grown;
    st->bc->const_cap = new_cap;
    return 0;
}

static void emit_op(CompilerState* st, XPathOpcode op) {
    if (reserve_code(st, 1) == 0) {
        st->bc->code[st->bc->code_len++] = (unsigned char)op;
    }
}

static void emit_op_u8(CompilerState* st, XPathOpcode op, uint8_t operand) {
    if (reserve_code(st, 2) == 0) {
        st->bc->code[st->bc->code_len++] = (unsigned char)op;
        st->bc->code[st->bc->code_len++] = operand;
    }
}

static void emit_op_u16(CompilerState* st, XPathOpcode op, uint16_t operand) {
    if (reserve_code(st, 3) == 0) {
        st->bc->code[st->bc->code_len++] = (unsigned char)op;
        st->bc->code[st->bc->code_len++] = (operand >> 8) & 0xFF;
        st->bc->code[st->bc->code_len++] = operand & 0xFF;
    }
}

static uint16_t add_const_number(CompilerState* st, double n) {
    if (reserve_constants(st, 1) < 0) return 0xFFFF;
    if (st->bc->const_count >= 0xFFFE) { st->error = 1; return 0xFFFF; }
    uint16_t idx = (uint16_t)st->bc->const_count++;
    st->bc->constants[idx].type = XPATH_CONST_NUMBER;
    st->bc->constants[idx].v.number = n;
    return idx;
}

static uint16_t add_const_string(CompilerState* st, const char* s) {
    if (reserve_constants(st, 1) < 0) return 0xFFFF;
    if (st->bc->const_count >= 0xFFFE) { st->error = 1; return 0xFFFF; }
    uint16_t idx = (uint16_t)st->bc->const_count++;
    char* copy = s ? strdup(s) : strdup("");
    if (!copy) { st->error = 1; return 0xFFFF; }
    st->bc->constants[idx].type = XPATH_CONST_STRING;
    st->bc->constants[idx].v.string = copy;
    return idx;
}

static uint16_t add_const_ast(CompilerState* st, XPathASTNode* ast) {
    if (reserve_constants(st, 1) < 0) return 0xFFFF;
    if (st->bc->const_count >= 0xFFFE) { st->error = 1; return 0xFFFF; }
    uint16_t idx = (uint16_t)st->bc->const_count++;
    st->bc->constants[idx].type = XPATH_CONST_AST_NODE;
    st->bc->constants[idx].v.ast = ast;
    return idx;
}

/* Forward decl for recursive compilation. */
static void compile_node(CompilerState* st, XPathASTNode* node);

/* Try to lower a function call to an inline VM opcode (TODO 130).
 * Returns 1 if emitted, 0 if the function isn't in the inline set
 * or has unexpected arg count (caller falls back to BC_FUNC_CALL).
 *
 * For each inlinable function, emits the arg bytecode (via
 * compile_node) followed by the specialized opcode. The VM evals
 * the arg using all the existing axis / predicate optimizations,
 * then applies the function inline.
 *
 * Functions that take an optional arg (string, name, etc.) get the
 * context node as default when no arg is supplied. We approximate
 * this by emitting BC_PATH_RELATIVE (which pushes [context_node])
 * as the implicit arg. */
/* TODO.remaining/07: compile-time folding of pure string functions
 * whose arguments are all literals. concat() and substring() become
 * a single string literal; contains() becomes true()/false(). Any
 * non-literal argument (position(), variables, node tests) keeps
 * the normal runtime path. Evaluated once at compile time instead
 * of on every execution of the cached bytecode. */
static int try_fold_constant_function(CompilerState* st, XPathASTNode* node) {
    if (!node || node->type != XPATH_AST_FUNCTION_CALL || !node->value) return 0;
    const char* name = node->value;
    size_t nargs = node->child_count;
    if (nargs < 2) return 0;

    for (size_t i = 0; i < nargs; i++) {
        XPathASTNode* a = node->children[i];
        /* Finding 6 (the fold crasher, xslt_astcache_uaf_fold.bin):
         * NUMBER literals carry NULL value — the number rides
         * number_value — and every fold below strlens ->value, so a
         * numeric argument crashed strlen(NULL). The fold is a
         * STRING-literal optimization; numbers go the generic path. */
        if (!a || a->type != XPATH_AST_STRING || !a->value) {
            return 0;
        }
    }

    if (strcmp(name, "concat") == 0) {
        size_t total = 1;
        for (size_t i = 0; i < nargs; i++) {
            total += strlen(node->children[i]->value);
        }
        char* out = (char*)malloc(total);
        if (!out) return 0;
        out[0] = '\0';
        char* w = out;
        for (size_t i = 0; i < nargs; i++) {
            size_t l = strlen(node->children[i]->value);
            memcpy(w, node->children[i]->value, l);
            w += l;
        }
        *w = '\0';
        emit_op_u16(st, XPATH_BC_LITERAL_STRING, add_const_string(st, out));
        free(out);
        return 1;
    }

    if (strcmp(name, "contains") == 0 && nargs == 2) {
        const char* hay = node->children[0]->value;
        const char* needle = node->children[1]->value;
        /* UTF-8 is self-synchronizing: a byte-level strstr cannot
         * match across character boundaries. */
        int found = strstr(hay, needle) != NULL;
        emit_op(st, found ? XPATH_BC_FUNC_TRUE : XPATH_BC_FUNC_FALSE);
        return 1;
    }

    if (strcmp(name, "substring") == 0 && (nargs == 2 || nargs == 3)) {
        const char* src = node->children[0]->value;
        /* XPath 1.0: positions are rounded (IEEE), 1-based, in
         * CHARACTERS not bytes; the result is every char at position
         * p with round(start) <= p < round(start) + round(len). */
        double start_d = node->children[1]->number_value;
        double len_d = (nargs == 3) ? node->children[2]->number_value : 1e18;
        if (isnan(start_d) || isnan(len_d)) {
            emit_op_u16(st, XPATH_BC_LITERAL_STRING, add_const_string(st, ""));
            return 1;
        }
        double lo = llround(start_d);
        double hi = lo + llround(len_d);
        size_t cap = strlen(src) + 1;
        char* out = (char*)malloc(cap);
        if (!out) return 0;
        char* w = out;
        double pos = 1.0;
        const unsigned char* r = (const unsigned char*)src;
        while (*r) {
            size_t char_len = 1;
            if (*r >= 0xF0) char_len = 4;
            else if (*r >= 0xE0) char_len = 3;
            else if (*r >= 0xC0) char_len = 2;
            if (pos >= lo && pos < hi) {
                memcpy(w, r, char_len);
                w += char_len;
            }
            r += char_len;
            pos += 1.0;
        }
        *w = '\0';
        emit_op_u16(st, XPATH_BC_LITERAL_STRING, add_const_string(st, out));
        free(out);
        return 1;
    }

    return 0;
}

static int try_compile_inline_function(CompilerState* st, XPathASTNode* node) {
    if (!node || node->type != XPATH_AST_FUNCTION_CALL) return 0;
    const char* name = node->value;
    if (!name) return 0;
    size_t nargs = node->child_count;

    /* Helper: emit bytecode for arg i. */
    #define EMIT_ARG(i) do { \
        if ((i) < nargs && node->children[(i)]) { \
            compile_node(st, node->children[(i)]); \
        } else { \
            /* Implicit context-node arg for optional-arg functions. */ \
            emit_op(st, XPATH_BC_PATH_RELATIVE); \
        } \
    } while (0)

    XPathOpcode op = XPATH_BC_NOP;

    /* No-arg functions. */
    if (strcmp(name, "true") == 0 && nargs == 0) {
        emit_op(st, XPATH_BC_FUNC_TRUE);
        return 1;
    }
    if (strcmp(name, "false") == 0 && nargs == 0) {
        emit_op(st, XPATH_BC_FUNC_FALSE);
        return 1;
    }
    if (strcmp(name, "position") == 0 && nargs == 0) {
        emit_op(st, XPATH_BC_FUNC_POSITION);
        return 1;
    }
    if (strcmp(name, "last") == 0 && nargs == 0) {
        emit_op(st, XPATH_BC_FUNC_LAST);
        return 1;
    }

    /* Required-1-arg functions. */
    if (strcmp(name, "count") == 0 && nargs == 1) {
        EMIT_ARG(0);
        emit_op(st, XPATH_BC_FUNC_COUNT);
        return 1;
    }
    if (strcmp(name, "sum") == 0 && nargs == 1) {
        EMIT_ARG(0);
        emit_op(st, XPATH_BC_FUNC_SUM);
        return 1;
    }
    if (strcmp(name, "not") == 0 && nargs == 1) {
        EMIT_ARG(0);
        emit_op(st, XPATH_BC_FUNC_NOT);
        return 1;
    }

    /* Optional-1-arg functions. */
    if (strcmp(name, "string") == 0 && nargs <= 1) {
        if (nargs == 0) emit_op(st, XPATH_BC_PATH_RELATIVE);
        else EMIT_ARG(0);
        emit_op(st, XPATH_BC_FUNC_STRING);
        return 1;
    }
    if (strcmp(name, "number") == 0 && nargs <= 1) {
        if (nargs == 0) emit_op(st, XPATH_BC_PATH_RELATIVE);
        else EMIT_ARG(0);
        emit_op(st, XPATH_BC_FUNC_NUMBER);
        return 1;
    }
    if (strcmp(name, "boolean") == 0 && nargs == 1) {
        EMIT_ARG(0);
        emit_op(st, XPATH_BC_FUNC_BOOLEAN);
        return 1;
    }
    /* name / local-name / namespace-uri: keep on BC_FUNC_CALL for now.
     * The QName construction (prefix + ":" + local) requires more
     * plumbing than the inline handler saves. TODO future. */

    #undef EMIT_ARG
    (void)op;
    return 0;
}

/* Forward decl for recursive compilation. */
static void compile_node(CompilerState* st, XPathASTNode* node);

/* Heuristic: does this AST type potentially produce a nodeset at
 * eval time? Used by the compiler to decide whether a comparison
 * can be lowered to BC_BINARY_OP (correct only for scalar operands)
 * or must fall back to evaluate_expr (which implements XPath's
 * any-pair nodeset-comparison semantics).
 *
 * Conservative: err on the side of "yes". False positives only
 * cost a micro-optimization; false negatives would be a real bug. */
static int ast_may_produce_nodeset(const XPathASTNode* node) {
    if (!node) return 1;
    switch (node->type) {
        case XPATH_AST_ABSOLUTE_PATH:
        case XPATH_AST_RELATIVE_PATH:
        case XPATH_AST_PATH_EXPR:
        case XPATH_AST_STEP:
        case XPATH_AST_VARIABLE_REFERENCE:
            return 1;
        case XPATH_AST_FUNCTION_CALL: {
            /* #2572: the numeric-returning 1.0 functions never produce
             * a nodeset — comparisons over them (position() < 0,
             * count(...) = 0) lower to BC_BINARY_OP instead of a
             * whole-expression AST fallback. Only number-typed
             * results are listed: their comparison coercion (numeric
             * vs scalar) is identical on the VM and interpreter paths;
             * string/boolean-returning functions keep the fallback so
             * the equality quirks stay unchanged. */
            const char* fn = node->value;
            if (fn) {
                size_t na = node->child_count;
                if (((strcmp(fn, "position") == 0 ||
                      strcmp(fn, "last") == 0) && na == 0) ||
                    ((strcmp(fn, "count") == 0 ||
                      strcmp(fn, "string-length") == 0 ||
                      strcmp(fn, "sum") == 0 ||
                      strcmp(fn, "number") == 0) && na == 1) ||
                    ((strcmp(fn, "floor") == 0 ||
                      strcmp(fn, "ceiling") == 0 ||
                      strcmp(fn, "round") == 0) && na == 1))
                    return 0;
            }
            return 1;
        }
        case XPATH_AST_OPERATOR:
            /* UNION produces a nodeset; arithmetic/comparison do not. */
            if ((XPathOperatorType)node->number_value == XPATH_OP_UNION)
                return 1;
            return 0;
        default:
            return 0;
    }
}

/* Is this operator a comparison? */
static int op_is_comparison(XPathOperatorType op) {
    return op == XPATH_OP_EQUAL || op == XPATH_OP_NOT_EQUAL ||
           op == XPATH_OP_LESS || op == XPATH_OP_LESS_EQUAL ||
           op == XPATH_OP_GREATER || op == XPATH_OP_GREATER_EQUAL;
}

/* #1842 Track C lever 2: is this union branch a bare `//name`?
 * ABSOLUTE_PATH whose whole body is descendant-or-self::node() (or
 * ::*) followed by ONE unprefixed child-name step, no predicates,
 * no further steps. On match, *out is the branch name. Mirrors the
 * first-step unwrapping in compile_absolute_path. */
static int union_branch_plain_name(XPathASTNode* ast, const char** out) {
    *out = NULL;
    if (!ast || ast->type != XPATH_AST_ABSOLUTE_PATH) return 0;

    XPathASTNode* steps[2] = {NULL, NULL};
    size_t step_count = 0;
    if (ast->child_count >= 1 &&
        ast->children[0]->type == XPATH_AST_RELATIVE_PATH) {
        const XPathASTNode* rp = ast->children[0];
        if (rp->child_count >= 1) steps[0] = rp->children[0];
        if (rp->child_count >= 2) steps[1] = rp->children[1];
        step_count = rp->child_count;
    } else {
        if (ast->child_count >= 1) steps[0] = ast->children[0];
        if (ast->child_count >= 2) {
            /* The second child may be a STEP directly or a
             * RELATIVE_PATH wrapping the remaining steps (the same
             * duality compile_absolute_path unwraps). */
            if (ast->children[1]->type == XPATH_AST_RELATIVE_PATH) {
                if (ast->children[1]->child_count >= 1)
                    steps[1] = ast->children[1]->children[0];
                step_count = 1 + ast->children[1]->child_count;
            } else {
                steps[1] = ast->children[1];
                step_count = ast->child_count;
            }
        }
        step_count = ast->child_count >= 2 ? step_count : ast->child_count;
    }
    if (step_count != 2 || !steps[0] || !steps[1]) return 0;
    if (steps[0]->type != XPATH_AST_STEP || steps[1]->type != XPATH_AST_STEP)
        return 0;

    /* descendant-or-self::node() or descendant-or-self::* */
    if (steps[0]->axis_id != XPATH_AXIS_DESCENDANT_OR_SELF ||
        steps[0]->child_count != 1)
        return 0;
    const XPathASTNode* ds = steps[0]->children[0];
    int ds_node = (ds && ds->type == XPATH_AST_NODE_TEST_TYPE && ds->value &&
                   strcmp(ds->value, "node") == 0);
    int ds_wild = (ds && ds->type == XPATH_AST_NODE_TEST_ALL && !ds->prefix &&
                   !ds->local_name);
    if (!ds_node && !ds_wild) return 0;

    /* child::name — unprefixed, no predicates */
    if (steps[1]->axis_id != XPATH_AXIS_CHILD ||
        steps[1]->child_count != 1)
        return 0;
    const XPathASTNode* ct = steps[1]->children[0];
    if (!ct || ct->type != XPATH_AST_NODE_TEST_NAME || !ct->value ||
        strchr(ct->value, ':'))
        return 0;

    *out = ct->value;
    return 1;
}

/* Try to lower a STEP AST to a specialized axis opcode (TODO 126).
 * Returns 1 if emitted, 0 if the shape doesn't match a fast path
 * and the caller should fall back to BC_AXIS_STEP.
 *
 * Match criteria:
 *   - axis is one of CHILD, ATTRIBUTE, SELF, PARENT
 *   - first child (node test) is NODE_TEST_NAME with no namespace
 *     prefix, OR NODE_TEST_ALL
 *   - no predicate children (child_count == 1)
 *
 * Name tests with a `:` (namespace prefix) require XPath's
 * namespace-aware matching semantics, which the inline handler
 * doesn't implement. Wildcards with namespace prefix same. */
static int try_compile_specialized_axis(CompilerState* st, XPathASTNode* step);

/* Classify a predicate AST into a "simple" shape that the VM can
 * apply inline (TODO 128). Returns PRED_KIND_NONE if the predicate
 * is too complex; out-params carry the matched values.
 *
 * Recognized shapes:
 *   - [@attr]            → PRED_KIND_ATTR_EXISTS
 *       The predicate is a bare attribute-axis STEP or a PATH_EXPR
 *       wrapping one, with a single name test.
 *   - [not(@attr)]       → PRED_KIND_ATTR_NOT_EXISTS
 *       not() of a bare attribute-axis STEP.
 *   - [@attr = 'lit']    → PRED_KIND_ATTR_EQ_STRING
 *       Operator EQUAL with @attr on the left and a string literal
 *       on the right.
 *   - [N]                → PRED_KIND_POSITION
 *       Predicate is a numeric literal.
 *   - [child::n OP num]  → PRED_KIND_CHILD_NUM_CMP (TODO 159)
 *       Predicate compares a child element's text content (parsed
 *       as a number) against a numeric literal. OP ∈ {EQ, NEQ,
 *       LT, LTE, GT, GTE}.
 *   - [@attr OP num]     → PRED_KIND_ATTR_NUM_CMP (#2486)
 *       Predicate compares an attribute's value (parsed as a
 *       number) against a numeric literal. OP ∈ {LT, LTE, GT,
 *       GTE} — equality stays generic (its nodeset arm compares
 *       STRINGS, not numbers). Replaces the synthetic attribute
 *       node + result wrapper the generic evaluator built per node. */
typedef enum {
    PRED_KIND_NONE,
    PRED_KIND_ATTR_EXISTS,
    PRED_KIND_ATTR_NOT_EXISTS,
    PRED_KIND_ATTR_EQ_STRING,
    PRED_KIND_ATTR_EQ_VAR,
    PRED_KIND_POSITION,
    PRED_KIND_CHILD_NUM_CMP,
    PRED_KIND_ATTR_NUM_CMP
} PredKind;

static const char* pred_attr_name(XPathASTNode* pred) {
    /* pred may be a STEP or a PATH_EXPR wrapping a STEP. */
    XPathASTNode* step = pred;
    if (step->type == XPATH_AST_PATH_EXPR && step->child_count == 1) {
        step = step->children[0];
    }
    if (!step || step->type != XPATH_AST_STEP) return NULL;
    if (step->axis_id != XPATH_AXIS_ATTRIBUTE) return NULL;
    if (step->child_count != 1) return NULL;  /* predicate on the attr step */
    XPathASTNode* test = step->children[0];
    if (!test || test->type != XPATH_AST_NODE_TEST_NAME) return NULL;
    if (!test->value || strchr(test->value, ':')) return NULL;  /* no prefix */
    return test->value;
}

/* Like pred_attr_name but for a CHILD axis step (`child::n` or bare `n`).
 * Returns the unqualified child name, or NULL if not a child::name step.
 * Used by the [child::n OP num] fused predicate (TODO 159). */
static const char* pred_child_step_name(XPathASTNode* pred) {
    XPathASTNode* step = pred;
    if (step->type == XPATH_AST_PATH_EXPR && step->child_count == 1) {
        step = step->children[0];
    }
    if (!step || step->type != XPATH_AST_STEP) return NULL;
    if (step->axis_id != XPATH_AXIS_CHILD) return NULL;
    if (step->child_count != 1) return NULL;
    XPathASTNode* test = step->children[0];
    if (!test || test->type != XPATH_AST_NODE_TEST_NAME) return NULL;
    if (!test->value || strchr(test->value, ':')) return NULL;
    return test->value;
}

/* Match `number(child::n)` — XPath function wrapping a bare child step.
 * The function semantics (convert string-typed node-set to number) are
 * equivalent to reading the child's text content and parsing via strtod,
 * which is exactly what the BC_PRED_CHILD_NUM_CMP handler does. So we
 * can treat `[number(child::n) OP num]` the same as `[child::n OP num]`
 * and lower it to the same opcode. TODO 159 Phase D2. */
static const char* pred_number_child_step_name(XPathASTNode* pred) {
    if (!pred || pred->type != XPATH_AST_FUNCTION_CALL) return NULL;
    if (!pred->value || strcmp(pred->value, "number") != 0) return NULL;
    if (pred->child_count != 1) return NULL;
    return pred_child_step_name(pred->children[0]);
}

static PredKind classify_predicate(XPathASTNode* pred,
                                     const char** out_attr_name,
                                     const char** out_attr_value,
                                     long* out_position,
                                     const char** out_var_name) {
    if (!pred) return PRED_KIND_NONE;
    *out_attr_name = NULL;
    *out_attr_value = NULL;
    *out_position = 0;
    if (out_var_name) *out_var_name = NULL;   /* callers pass NULL */

    /* [N] — numeric literal. */
    if (pred->type == XPATH_AST_NUMBER) {
        double v = pred->number_value;
        if (v >= 1.0 && v == (double)(long)v) {
            *out_position = (long)v;
            return PRED_KIND_POSITION;
        }
        return PRED_KIND_NONE;
    }

    /* [@attr] — bare attribute step. */
    if (pred->type == XPATH_AST_STEP || pred->type == XPATH_AST_PATH_EXPR) {
        const char* attr = pred_attr_name(pred);
        if (attr) {
            *out_attr_name = attr;
            return PRED_KIND_ATTR_EXISTS;
        }
    }

    /* [not(@attr)] — negated bare attribute step. */
    if (pred->type == XPATH_AST_FUNCTION_CALL && pred->value &&
        strcmp(pred->value, "not") == 0 && pred->child_count == 1) {
        const char* attr = pred_attr_name(pred->children[0]);
        if (attr) {
            *out_attr_name = attr;
            return PRED_KIND_ATTR_NOT_EXISTS;
        }
    }

    /* [@attr = 'literal'] — operator EQUAL with @attr left, string right. */
    if (pred->type == XPATH_AST_OPERATOR &&
        (XPathOperatorType)pred->number_value == XPATH_OP_EQUAL &&
        pred->child_count == 2) {
        const char* attr = pred_attr_name(pred->children[0]);
        XPathASTNode* rhs = pred->children[1];
        if (attr && rhs && rhs->type == XPATH_AST_STRING && rhs->value) {
            *out_attr_name = attr;
            *out_attr_value = rhs->value;
            return PRED_KIND_ATTR_EQ_STRING;
        }
        /* [@attr = $var] and [$var = @attr] (issue #565): the RHS
         * resolves at RUN time through the evaluation context's
         * variable set — the fused opcode reads it once per query. */
        if (rhs && rhs->type == XPATH_AST_VARIABLE_REFERENCE &&
            rhs->value && attr) {
            *out_attr_name = attr;
            if (out_var_name) *out_var_name = rhs->value;
            return PRED_KIND_ATTR_EQ_VAR;
        }
        /* reversed order [$var = @attr] — guard the node kind before
         * navigating: pred_attr_name reads step fields. */
        XPathASTNode* rhs2 = pred->children[1];
        if (rhs2 && (rhs2->type == XPATH_AST_STEP ||
                     rhs2->type == XPATH_AST_PATH_EXPR)) {
            const char* attr_r = pred_attr_name(rhs2);
            XPathASTNode* lhs = pred->children[0];
            if (attr_r && lhs &&
                lhs->type == XPATH_AST_VARIABLE_REFERENCE &&
                lhs->value) {
                *out_attr_name = attr_r;
                if (out_var_name) *out_var_name = lhs->value;
                return PRED_KIND_ATTR_EQ_VAR;
            }
        }
    }

    /* [child::n OP num] or [number(child::n) OP num] — comparison
     * with a child element's text content on the LHS and a numeric
     * literal on the right. TODO 159 Phase D + D2.
     *
     * number() is semantically equivalent to reading text and strtod'ing
     * it, which is exactly what the BC_PRED_CHILD_NUM_CMP handler does.
     * Operator + RHS number are read directly from the predicate AST in
     * the emit pass. */
    if (pred->type == XPATH_AST_OPERATOR && pred->child_count == 2) {
        XPathOperatorType op = (XPathOperatorType)pred->number_value;
        if (op == XPATH_OP_EQUAL || op == XPATH_OP_NOT_EQUAL ||
            op == XPATH_OP_LESS || op == XPATH_OP_LESS_EQUAL ||
            op == XPATH_OP_GREATER || op == XPATH_OP_GREATER_EQUAL) {
            XPathASTNode* lhs = pred->children[0];
            XPathASTNode* rhs = pred->children[1];
            if (rhs && rhs->type == XPATH_AST_NUMBER &&
                op != XPATH_OP_EQUAL && op != XPATH_OP_NOT_EQUAL) {
                /* [@attr OP num] — fused attribute numeric compare
                 * (#2486). Relational operators ONLY: the generic
                 * nodeset-vs-number equality arm compares STRINGS
                 * (string() of the literal), which a numeric compare
                 * would not reproduce ("05" = 5). */
                const char* attr = pred_attr_name(lhs);
                if (attr) {
                    *out_attr_name = attr;
                    return PRED_KIND_ATTR_NUM_CMP;
                }
            }
            const char* child_name = pred_child_step_name(lhs);
            if (!child_name) child_name = pred_number_child_step_name(lhs);
            if (child_name && rhs && rhs->type == XPATH_AST_NUMBER) {
                *out_attr_name = child_name;  /* reused as child name */
                return PRED_KIND_CHILD_NUM_CMP;
            }
        }
    }

    return PRED_KIND_NONE;
}

/* #2486: emit the fused attribute-numeric-comparison predicate into
 * the code stream: u8 operator, u16 attr-name const index, f64 RHS. */
static void emit_pred_attr_num_cmp(CompilerState* st,
                                   XPathASTNode* pred_ast,
                                   const char* attr) {
    XPathOperatorType op = (XPathOperatorType)pred_ast->number_value;
    double rhs = pred_ast->children[1]->number_value;
    uint16_t name_idx = add_const_string(st, attr);
    if (reserve_code(st, 12) == 0) {
        st->bc->code[st->bc->code_len++] =
            (unsigned char)XPATH_BC_PRED_ATTR_NUM_CMP;
        st->bc->code[st->bc->code_len++] = (unsigned char)op;
        st->bc->code[st->bc->code_len++] = (name_idx >> 8) & 0xFF;
        st->bc->code[st->bc->code_len++] = name_idx & 0xFF;
        memcpy(&st->bc->code[st->bc->code_len], &rhs, sizeof(double));
        st->bc->code_len += sizeof(double);
    }
}

/* Try to compile a STEP with its predicates specialized (TODO 128).
 * Emits a specialized axis opcode (if the axis shape matches) followed
 * by one specialized predicate opcode per simple predicate. Falls
 * back to BC_AXIS_STEP if the axis shape doesn't match or any
 * predicate is non-simple.
 *
 * Returns 1 if emitted, 0 on fallback. */
static int try_compile_specialized_axis(CompilerState* st, XPathASTNode* step) {
    if (!step || step->type != XPATH_AST_STEP) return 0;

    XPathASTNode* test = (step->child_count >= 1) ? step->children[0] : NULL;
    if (!test) return 0;

    int has_name = (test->type == XPATH_AST_NODE_TEST_NAME);
    /* prefix:* is namespace-scoped, not a plain wildcard — the
     * matcher (literal or URI-bound) must see it, so no fusion. */
    int has_wild = (test->type == XPATH_AST_NODE_TEST_ALL && !test->prefix &&
                    !test->local_name);
    if (!has_name && !has_wild) return 0;
    /* Prefixed name tests fuse too (issue #564): the VM matcher is
     * namespace-aware — it resolves the test prefix through the
     * evaluation context's bindings exactly as the interpreter's
     * matches_node_test does. */
    if (has_name && !test->value) return 0;

    /* Fused per-context positional step (issue #645):
     * child::NAME[k] with a literal k. The step's position on a
     * forward axis is per input context BY DEFINITION, so the VM
     * counts matching children and stops at k — no intermediate
     * nodeset, no predicate frame. Position predicates on other
     * axis shapes still fall back below. */
    if (step->axis_id == XPATH_AXIS_CHILD && has_name && !test->prefix &&
        step->child_count == 2) {
        const char *fa, *fv;
        long fp;
        if (classify_predicate(step->children[1], &fa, &fv, &fp, NULL) ==
                PRED_KIND_POSITION &&
            fp >= 1 && fp <= 0xFFFF) {
            uint16_t name_idx = add_const_string(st, test->value);
            uint16_t pos = (uint16_t)fp;
            if (reserve_code(st, 5) == 0) {
                st->bc->code[st->bc->code_len++] =
                    (unsigned char)XPATH_BC_AXIS_CHILD_NAME_POS;
                st->bc->code[st->bc->code_len++] = (name_idx >> 8) & 0xFF;
                st->bc->code[st->bc->code_len++] = name_idx & 0xFF;
                st->bc->code[st->bc->code_len++] = (pos >> 8) & 0xFF;
                st->bc->code[st->bc->code_len++] = pos & 0xFF;
            }
            return 1;
        }
    }

    /* Predicates: child_count==1 means no predicates. >1 means
     * there are predicates; check each is simple.
     *
     * IMPORTANT: position predicates ([N]) are context-sensitive.
     * The semantics are "position within the current step's
     * candidate set, per input context". The BC_PRED_POSITION
     * opcode implements "position within the global result",
     * which is only correct when the input is a single root
     * (absolute-path fusion). For relative paths and most
     * specialized axes, the input may be multi-context, so we
     * must NOT inline position predicates there. Fall back to
     * BC_AXIS_STEP + apply_predicates which handles per-context
     * position correctly. */
    size_t pred_count = step->child_count - 1;
    if (pred_count > 0) {
        for (size_t i = 0; i < pred_count; i++) {
            XPathASTNode* pred = step->children[1 + i];
            const char *a, *v;
            long p;
            PredKind kind = classify_predicate(pred, &a, &v, &p, NULL);
            if (kind == PRED_KIND_NONE) {
                return 0;  /* non-simple predicate — fall back */
            }
            if (kind == PRED_KIND_POSITION) {
                return 0;  /* position is per-context — fall back */
            }
            /* Var-bound attr predicates fuse ONLY in the absolute
             * `//name[@attr=$var]` fold (its handler resolves the
             * variable). Here there is no fused var opcode — bail
             * BEFORE any emission (a mid-loop return 0 would leave
             * the axis opcode already emitted in the stream). */
            if (kind == PRED_KIND_ATTR_EQ_VAR) {
                return 0;
            }
        }
    }

    XPathAxisType axis = step->axis_id;
    XPathOpcode op_name, op_wild;

    switch (axis) {
        case XPATH_AXIS_CHILD:      op_name = XPATH_BC_AXIS_CHILD_NAME;      op_wild = XPATH_BC_AXIS_CHILD_WILD;      break;
        case XPATH_AXIS_ATTRIBUTE:  op_name = XPATH_BC_AXIS_ATTRIBUTE_NAME;  op_wild = XPATH_BC_AXIS_ATTRIBUTE_WILD;  break;
        case XPATH_AXIS_SELF:       op_name = XPATH_BC_AXIS_SELF_NAME;       op_wild = XPATH_BC_AXIS_SELF_WILD;       break;
        case XPATH_AXIS_PARENT:     op_name = XPATH_BC_AXIS_PARENT_NAME;     op_wild = XPATH_BC_AXIS_PARENT_WILD;     break;
        case XPATH_AXIS_DESCENDANT:
            op_name = XPATH_BC_AXIS_DESCENDANT_NAME;
            op_wild = XPATH_BC_AXIS_DESCENDANT_WILD;
            break;
        case XPATH_AXIS_DESCENDANT_OR_SELF:
            op_name = XPATH_BC_AXIS_DESCENDANT_OR_SELF_NAME;
            op_wild = XPATH_BC_AXIS_DESCENDANT_OR_SELF_WILD;
            break;
        default:
            return 0;  /* ancestor / following / etc. stay on BC_AXIS_STEP */
    }

    /* Fused axis+predicate fast path (TODO 134). For descendant::*
     * and descendant-or-self::* with a single attribute predicate,
     * emit one opcode that the VM can serve directly from the
     * attribute index when input is the document root. */
    if ((axis == XPATH_AXIS_DESCENDANT || axis == XPATH_AXIS_DESCENDANT_OR_SELF) &&
        has_wild && pred_count == 1) {
        const char *a, *v;
        long p;
        PredKind kind = classify_predicate(step->children[1], &a, &v, &p, NULL);
        XPathOpcode exists_op, eq_op;
        if (axis == XPATH_AXIS_DESCENDANT) {
            exists_op = XPATH_BC_AXIS_DESCENDANT_WILD_PRED_ATTR_EXISTS;
            eq_op = XPATH_BC_AXIS_DESCENDANT_WILD_PRED_ATTR_EQ_STRING;
        } else {
            exists_op = XPATH_BC_AXIS_DESCENDANT_OR_SELF_WILD_PRED_ATTR_EXISTS;
            eq_op = XPATH_BC_AXIS_DESCENDANT_OR_SELF_WILD_PRED_ATTR_EQ_STRING;
        }
        if (kind == PRED_KIND_ATTR_EXISTS) {
            emit_op_u16(st, exists_op, add_const_string(st, a));
            return 1;
        }
        if (kind == PRED_KIND_ATTR_EQ_STRING) {
            uint16_t name_idx = add_const_string(st, a);
            uint16_t value_idx = add_const_string(st, v);
            if (reserve_code(st, 5) == 0) {
                st->bc->code[st->bc->code_len++] = (unsigned char)eq_op;
                st->bc->code[st->bc->code_len++] = (name_idx >> 8) & 0xFF;
                st->bc->code[st->bc->code_len++] = name_idx & 0xFF;
                st->bc->code[st->bc->code_len++] = (value_idx >> 8) & 0xFF;
                st->bc->code[st->bc->code_len++] = value_idx & 0xFF;
            }
            return 1;
        }
    }

    /* Emit the axis opcode. */
    if (has_wild) {
        emit_op(st, op_wild);
    } else {
        emit_op_u16(st, op_name, add_const_string(st, test->value));
    }

    /* Emit one predicate opcode per simple predicate. The VM applies
     * them in order, which matches XPath semantics for chained
     * predicates ([@a][@b] = has-attr-a AND has-attr-b). */
    for (size_t i = 0; i < pred_count; i++) {
        XPathASTNode* pred = step->children[1 + i];
        const char *a, *v;
        long p;
        PredKind kind = classify_predicate(pred, &a, &v, &p, NULL);

        switch (kind) {
            case PRED_KIND_ATTR_EXISTS:
                emit_op_u16(st, XPATH_BC_PRED_ATTR_EXISTS,
                            add_const_string(st, a));
                break;
            case PRED_KIND_ATTR_NOT_EXISTS:
                emit_op_u16(st, XPATH_BC_PRED_ATTR_NOT_EXISTS,
                            add_const_string(st, a));
                break;
            case PRED_KIND_ATTR_EQ_STRING: {
                uint16_t name_idx = add_const_string(st, a);
                uint16_t value_idx = add_const_string(st, v);
                /* Encode the pair as two consecutive u16 operands
                 * in the instruction stream. */
                if (reserve_code(st, 5) == 0) {
                    st->bc->code[st->bc->code_len++] = (unsigned char)XPATH_BC_PRED_ATTR_EQ_STRING;
                    st->bc->code[st->bc->code_len++] = (name_idx >> 8) & 0xFF;
                    st->bc->code[st->bc->code_len++] = name_idx & 0xFF;
                    st->bc->code[st->bc->code_len++] = (value_idx >> 8) & 0xFF;
                    st->bc->code[st->bc->code_len++] = value_idx & 0xFF;
                }
                break;
            }
            case PRED_KIND_POSITION:
                /* XPath positions are 1-based; cap at 255 to fit in u8.
                 * Larger positions are rare; fall back to BC_AXIS_STEP
                 * would require re-issuing the axis — not worth it. */
                if (p >= 1 && p <= 255) {
                    emit_op_u8(st, XPATH_BC_PRED_POSITION, (uint8_t)p);
                } else {
                    /* Predicates were classified as simple but we
                     * can't encode this one. Bail — restart with
                     * BC_AXIS_STEP. This branch is unreachable in
                     * practice (classify gates to >= 1). */
                    return 0;
                }
                break;
            case PRED_KIND_CHILD_NUM_CMP: {
                /* Inline: u8 op, u16 child-name idx, f64 RHS.
                 * Op and RHS number are read directly from the
                 * predicate AST. */
                XPathOperatorType op = (XPathOperatorType)pred->number_value;
                double rhs = pred->children[1]->number_value;
                uint16_t name_idx = add_const_string(st, a);
                if (reserve_code(st, 12) == 0) {
                    st->bc->code[st->bc->code_len++] = (unsigned char)XPATH_BC_PRED_CHILD_NUM_CMP;
                    st->bc->code[st->bc->code_len++] = (unsigned char)op;
                    st->bc->code[st->bc->code_len++] = (name_idx >> 8) & 0xFF;
                    st->bc->code[st->bc->code_len++] = name_idx & 0xFF;
                    memcpy(&st->bc->code[st->bc->code_len], &rhs, sizeof(double));
                    st->bc->code_len += sizeof(double);
                }
                break;
            }
            case PRED_KIND_ATTR_NUM_CMP:
                emit_pred_attr_num_cmp(st, pred, a);
                break;
            default:
                return 0;  /* unreachable due to gating above */
        }
    }

    return 1;
}

/* Emit bytecode for a sequence of STEP nodes that appear as children
 * of a path expression. Each step becomes one BC_AXIS_STEP that
 * consumes the previous step's nodeset and produces the next.
 *
 * Children of RELATIVE_PATH / ABSOLUTE_PATH may be either bare STEP
 * nodes or a RELATIVE_PATH container holding STEP children — the
 * parser uses both shapes. Walk either uniformly. */
static void compile_step_sequence(CompilerState* st, XPathASTNode** children,
                                   size_t child_count) {
    for (size_t i = 0; i < child_count; i++) {
        XPathASTNode* child = children[i];
        if (!child) continue;

        if (child->type == XPATH_AST_STEP) {
            /* Relative double-slash fusion (TODO 192): the parser
             * expands `a//b` to [descendant-or-self::node()][child::b].
             * Without predicates those two steps are exactly
             * `descendant::b` — a matching element's parent is the
             * context or one of its descendants — so lower them to
             * one axis opcode. The VM then serves it from the
             * element-index subtree intervals in O(hits) instead of
             * walking each context subtree. Predicate-free only:
             * position predicates are per-parent in the expanded
             * form but document-wide in the fused form. */
            if (i + 1 < child_count &&
                children[i + 1] &&
                children[i + 1]->type == XPATH_AST_STEP &&
                child->axis_id == XPATH_AXIS_DESCENDANT_OR_SELF &&
                child->child_count == 1) {
                XPathASTNode* dstest = child->children[0];
                int ds_ok = (dstest &&
                             ((dstest->type == XPATH_AST_NODE_TEST_ALL &&
                               !dstest->prefix && !dstest->local_name) ||
                              (dstest->type == XPATH_AST_NODE_TEST_TYPE &&
                               dstest->value &&
                               strcmp(dstest->value, "node") == 0)));
                XPathASTNode* next = children[i + 1];
                if (ds_ok && next->axis_id == XPATH_AXIS_CHILD &&
                    next->child_count >= 1) {
                    XPathASTNode* ctest = next->children[0];
                    int c_name = (ctest &&
                                  ctest->type == XPATH_AST_NODE_TEST_NAME &&
                                  ctest->value);
                    /* prefix:* is namespace-scoped, not a plain
                     * wildcard — the matcher (literal or URI-bound)
                     * must see it, so no fusion (leptris-ruby #368). */
                    int c_wild = (ctest &&
                                  ctest->type == XPATH_AST_NODE_TEST_ALL &&
                                  !ctest->prefix && !ctest->local_name);
                    /* Attribute and child-num-cmp predicates are
                     * per-element (context-independent), so they apply
                     * identically before or after the fusion — the same
                     * allowed set as the absolute fold. Position
                     * predicates stay expanded: per-parent in the
                     * expanded form, global in the fused one. */
                    size_t cpred = next->child_count - 1;
                    int preds_ok = 1;
                    for (size_t pi = 0; pi < cpred; pi++) {
                        const char *a, *v;
                        long p;
                        PredKind pk = classify_predicate(
                            next->children[1 + pi], &a, &v, &p, NULL);
                        if (pk != PRED_KIND_ATTR_EXISTS &&
                            pk != PRED_KIND_ATTR_NOT_EXISTS &&
                            pk != PRED_KIND_ATTR_EQ_STRING &&
                            pk != PRED_KIND_CHILD_NUM_CMP &&
                            pk != PRED_KIND_ATTR_NUM_CMP) {
                            preds_ok = 0;
                            break;
                        }
                    }
                    if ((c_name || c_wild) && preds_ok) {
                        /* Single attr-equals predicate on a name test:
                         * one fused opcode whose VM handler windows the
                         * attr-VALUE bucket by subtree interval (TODO
                         * 192c) — no per-element attribute walks. */
                        if (cpred == 1 && c_name) {
                            const char *fa, *fv;
                            long fp;
                            const char* fvn2 = NULL;
                            PredKind fk = classify_predicate(next->children[1],
                                                             &fa, &fv, &fp, &fvn2);
                            /* 0xFFFF value operand marks attr-EXISTS. */
                            if ((fk == PRED_KIND_ATTR_EQ_STRING && fa && fv) ||
                                (fk == PRED_KIND_ATTR_EXISTS && fa)) {
                                uint16_t n1 = add_const_string(st, ctest->value);
                                uint16_t n2 = add_const_string(st, fa);
                                uint16_t n3 = (fk == PRED_KIND_ATTR_EQ_STRING)
                                    ? add_const_string(st, fv) : 0xFFFF;
                                if (reserve_code(st, 7) == 0) {
                                    st->bc->code[st->bc->code_len++] =
                                        (unsigned char)XPATH_BC_AXIS_DESCENDANT_NAME_ATTREQ;
                                    st->bc->code[st->bc->code_len++] = (n1 >> 8) & 0xFF;
                                    st->bc->code[st->bc->code_len++] = n1 & 0xFF;
                                    st->bc->code[st->bc->code_len++] = (n2 >> 8) & 0xFF;
                                    st->bc->code[st->bc->code_len++] = n2 & 0xFF;
                                    st->bc->code[st->bc->code_len++] = (n3 >> 8) & 0xFF;
                                    st->bc->code[st->bc->code_len++] = n3 & 0xFF;
                                }
                                i++;  /* consume the child step too */
                                continue;
                            }
                        }
                        if (c_wild) {
                            emit_op(st, XPATH_BC_AXIS_DESCENDANT_WILD);
                        } else {
                            emit_op_u16(st, XPATH_BC_AXIS_DESCENDANT_NAME,
                                        add_const_string(st, ctest->value));
                        }
                        for (size_t pi = 0; pi < cpred; pi++) {
                            const char *a, *v;
                            long p;
                            XPathASTNode* pred_ast = next->children[1 + pi];
                            PredKind k = classify_predicate(pred_ast, &a, &v, &p, NULL);
                            if (k == PRED_KIND_ATTR_EXISTS) {
                                emit_op_u16(st, XPATH_BC_PRED_ATTR_EXISTS,
                                            add_const_string(st, a));
                            } else if (k == PRED_KIND_ATTR_NOT_EXISTS) {
                                emit_op_u16(st, XPATH_BC_PRED_ATTR_NOT_EXISTS,
                                            add_const_string(st, a));
                            } else if (k == PRED_KIND_ATTR_EQ_STRING) {
                                uint16_t n = add_const_string(st, a);
                                uint16_t v2 = add_const_string(st, v);
                                if (reserve_code(st, 5) == 0) {
                                    st->bc->code[st->bc->code_len++] = (unsigned char)XPATH_BC_PRED_ATTR_EQ_STRING;
                                    st->bc->code[st->bc->code_len++] = (n >> 8) & 0xFF;
                                    st->bc->code[st->bc->code_len++] = n & 0xFF;
                                    st->bc->code[st->bc->code_len++] = (v2 >> 8) & 0xFF;
                                    st->bc->code[st->bc->code_len++] = v2 & 0xFF;
                                }
                            } else if (k == PRED_KIND_CHILD_NUM_CMP) {
                                XPathOperatorType op = (XPathOperatorType)pred_ast->number_value;
                                double rhs = pred_ast->children[1]->number_value;
                                uint16_t name_idx = add_const_string(st, a);
                                if (reserve_code(st, 12) == 0) {
                                    st->bc->code[st->bc->code_len++] = (unsigned char)XPATH_BC_PRED_CHILD_NUM_CMP;
                                    st->bc->code[st->bc->code_len++] = (unsigned char)op;
                                    st->bc->code[st->bc->code_len++] = (name_idx >> 8) & 0xFF;
                                    st->bc->code[st->bc->code_len++] = name_idx & 0xFF;
                                    memcpy(&st->bc->code[st->bc->code_len], &rhs, sizeof(double));
                                    st->bc->code_len += sizeof(double);
                                }
                            } else if (k == PRED_KIND_ATTR_NUM_CMP) {
                                emit_pred_attr_num_cmp(st, pred_ast, a);
                            }
                        }
                        i++;  /* consume the child step too */
                        continue;
                    }
                }
            }
            if (!try_compile_specialized_axis(st, child)) {
                emit_op_u16(st, XPATH_BC_AXIS_STEP, add_const_ast(st, child));
            }
        } else if (child->type == XPATH_AST_RELATIVE_PATH) {
            compile_step_sequence(st, child->children, child->child_count);
        } else {
            /* Unexpected shape under a path — fall back to AST eval
             * so correctness is preserved. */
            emit_op_u16(st, XPATH_BC_FALLBACK_EVAL, add_const_ast(st, child));
        }
    }
}

/* Forward decl. */
static int try_compile_specialized_axis(CompilerState* st, XPathASTNode* step);

/* Try to compile an ABSOLUTE_PATH root step into a specialized
 * absolute-root opcode (TODO 129). Returns 1 if emitted, 0 on
 * fallback.
 *
 * Match: step is the first child of an ABSOLUTE_PATH, axis is
 * CHILD / DESCENDANT / DESCENDANT_OR_SELF, test is a name (no colon)
 * or wildcard, no predicates. The compiler emits:
 *   - BC_ABSOLUTE_ROOT_MATCH_NAME / WILD          for root-level name
 *   - BC_ABSOLUTE_DESCENDANT_NAME / WILD          for descendant axis
 *   - BC_ABSOLUTE_DESCENDANT_OR_SELF_NAME / WILD  for double-slash
 *     descendant-or-self axis
 *
 * For shapes we don't match (predicate on first step, namespace
 * prefix, multi-axis), caller falls back to BC_FALLBACK_EVAL on
 * the whole ABSOLUTE_PATH. */
static int try_compile_absolute_root_step(CompilerState* st, XPathASTNode* step) {
    if (!step || step->type != XPATH_AST_STEP) return 0;
    if (step->child_count != 1) return 0;  /* has predicates */

    XPathASTNode* test = step->children[0];
    if (!test) return 0;

    int has_name = (test->type == XPATH_AST_NODE_TEST_NAME);
    /* prefix:* is namespace-scoped, not a plain wildcard — the
     * matcher (literal or URI-bound) must see it, so no fusion. */
    int has_wild = (test->type == XPATH_AST_NODE_TEST_ALL && !test->prefix &&
                    !test->local_name);
    if (!has_name && !has_wild) return 0;
    /* Prefixed names fuse too (issue #564): the VM's name matcher
     * resolves the test prefix through the evaluation context's ns
     * bindings — identical semantics to the interpreter. */
    if (has_name && !test->value) return 0;

    XPathAxisType axis = step->axis_id;
    XPathOpcode op_name, op_wild;

    switch (axis) {
        case XPATH_AXIS_CHILD:
            op_name = XPATH_BC_ABSOLUTE_ROOT_MATCH_NAME;
            op_wild = XPATH_BC_ABSOLUTE_ROOT_MATCH_WILD;
            break;
        case XPATH_AXIS_DESCENDANT:
            op_name = XPATH_BC_ABSOLUTE_DESCENDANT_NAME;
            op_wild = XPATH_BC_ABSOLUTE_DESCENDANT_WILD;
            break;
        case XPATH_AXIS_DESCENDANT_OR_SELF:
            op_name = XPATH_BC_ABSOLUTE_DESCENDANT_OR_SELF_NAME;
            op_wild = XPATH_BC_ABSOLUTE_DESCENDANT_OR_SELF_WILD;
            break;
        default:
            return 0;
    }

    if (has_wild) {
        emit_op(st, op_wild);
    } else {
        emit_op_u16(st, op_name, add_const_string(st, test->value));
    }
    return 1;
}

/* Compile an absolute path. Try to specialize the first step + emit
 * subsequent steps via the regular try_compile_specialized_axis.
 * Falls back to BC_FALLBACK_EVAL on the whole path if the first
 * step doesn't match a specialization shape. */
static void compile_absolute_path(CompilerState* st, XPathASTNode* node) {
    /* The first child may be a STEP directly or wrapped in
     * RELATIVE_PATH. Handle both. */
    if (node->child_count == 0) {
        /* `/` alone selects the ROOT (document) node (XPath 1.0 §2)
         * — not the root element: result identity and child::* from
         * it depend on the document node type (#2537). */
        emit_op(st, XPATH_BC_ABSOLUTE_DOCUMENT_NODE);
        return;
    }

    XPathASTNode* first = node->children[0];
    XPathASTNode* first_step = NULL;
    XPathASTNode* second_step = NULL;
    XPathASTNode** rest = NULL;
    size_t rest_count = 0;

    if (first->type == XPATH_AST_RELATIVE_PATH) {
        if (first->child_count >= 1) first_step = first->children[0];
        if (first->child_count >= 2) second_step = first->children[1];
        if (first->child_count > 2) {
            rest = &first->children[2];
            rest_count = first->child_count - 2;
        }
    } else if (first->type == XPATH_AST_STEP) {
        first_step = first;
        /* The second child of ABSOLUTE_PATH may be a STEP directly
         * or a RELATIVE_PATH wrapping steps. Handle both. */
        if (node->child_count >= 2) {
            XPathASTNode* second = node->children[1];
            if (second->type == XPATH_AST_STEP) {
                second_step = second;
                if (node->child_count > 2) {
                    rest = &node->children[2];
                    rest_count = node->child_count - 2;
                }
            } else if (second->type == XPATH_AST_RELATIVE_PATH) {
                if (second->child_count >= 1) second_step = second->children[0];
                if (second->child_count > 1) {
                    rest = &second->children[1];
                    rest_count = second->child_count - 1;
                }
            }
        }
    } else {
        emit_op_u16(st, XPATH_BC_FALLBACK_EVAL, add_const_ast(st, node));
        return;
    }

    /* Fusion: `//foo` parses to `/descendant-or-self::node()/child::foo`.
     * Detect this two-step shape and lower it to a single
     * BC_ABSOLUTE_DESCENDANT_OR_SELF_NAME / WILD opcode that walks
     * the subtree once. Same for double-slash wildcard.
     *
     * Match: first step is descendant-or-self axis with wildcard or
     * node() test (no predicates), second step is child axis with
     * name (no colon) or wildcard test (no predicates). */
    if (first_step && second_step &&
        first_step->type == XPATH_AST_STEP &&
        first_step->axis_id == XPATH_AXIS_DESCENDANT_OR_SELF &&
        first_step->child_count == 1) {
        XPathASTNode* dstest = first_step->children[0];
        /* descendant-or-self::node()  OR  descendant-or-self::* */
        int ds_is_wild = (dstest && dstest->type == XPATH_AST_NODE_TEST_ALL &&
                          !dstest->prefix && !dstest->local_name);
        int ds_is_node = (dstest && dstest->type == XPATH_AST_NODE_TEST_TYPE &&
                          dstest->value && strcmp(dstest->value, "node") == 0);
        if (ds_is_wild || ds_is_node) {
            if (second_step->type == XPATH_AST_STEP &&
                second_step->axis_id == XPATH_AXIS_CHILD &&
                second_step->child_count >= 1) {
                XPathASTNode* ctest = second_step->children[0];
                /* Prefixed names fold too (issue #564): the VM's
                 * absolute-name handler resolves the test prefix
                 * through the context's ns bindings (local-name
                 * bucket + URI verification). */
                int c_has_name = (ctest && ctest->type == XPATH_AST_NODE_TEST_NAME &&
                                  ctest->value);
                int c_has_wild = (ctest && ctest->type == XPATH_AST_NODE_TEST_ALL &&
                                  !ctest->prefix && !ctest->local_name);
                int c_has_type = (ctest && ctest->type == XPATH_AST_NODE_TEST_TYPE &&
                                  ctest->value &&
                                  (strcmp(ctest->value, "node") == 0 ||
                                   strcmp(ctest->value, "text") == 0 ||
                                   strcmp(ctest->value, "comment") == 0 ||
                                   strcmp(ctest->value,
                                          "processing-instruction") == 0));

                /* `//text()` & friends (issue #485): a type node test
                 * folds to one pre-order walk that emits matches in
                 * document order directly. Predicates stay on the
                 * generic path — the fused form below filters after
                 * the walk, which reorders position predicates. */
                if (c_has_type && second_step->child_count == 1) {
                    uint16_t t = add_const_string(st, ctest->value);
                    uint16_t pi = ctest->local_name
                        ? add_const_string(st, ctest->local_name) : 0xFFFF;
                    emit_op_u16(st, XPATH_BC_ABSOLUTE_DESCENDANT_TYPE, t);
                    if (reserve_code(st, 2) == 0) {
                        st->bc->code[st->bc->code_len++] = (pi >> 8) & 0xFF;
                        st->bc->code[st->bc->code_len++] = pi & 0xFF;
                    }
                    for (size_t i = 0; i < rest_count; i++) {
                        XPathASTNode* s = rest[i];
                        if (s && s->type == XPATH_AST_STEP) {
                            if (!try_compile_specialized_axis(st, s)) {
                                emit_op_u16(st, XPATH_BC_AXIS_STEP, add_const_ast(st, s));
                            }
                        }
                    }
                    return;
                }

                if (c_has_name || c_has_wild) {
                    /* Check predicates on the child step. Position
                     * predicates are context-sensitive even in the
                     * fused absolute-path case (`//title[1]` means
                     * first-title-per-book, not first-title-globally),
                     * so only allow attribute predicates here. */
                    size_t cpred = second_step->child_count - 1;
                    int preds_ok = 1;
                    for (size_t i = 0; i < cpred; i++) {
                        const char *a, *v;
                        long p;
                        PredKind pk = classify_predicate(
                            second_step->children[1 + i], &a, &v, &p, NULL);
                        if (pk != PRED_KIND_ATTR_EXISTS &&
                            pk != PRED_KIND_ATTR_NOT_EXISTS &&
                            pk != PRED_KIND_ATTR_EQ_STRING &&
                            pk != PRED_KIND_CHILD_NUM_CMP &&
                            pk != PRED_KIND_ATTR_NUM_CMP) {
                            /* ATTR_EQ_VAR is accepted below ONLY in
                             * the single-pred named fused emission —
                             * anything else would fall through to the
                             * generic pred loop, which silently
                             * drops it. */
                            if (pk != PRED_KIND_ATTR_EQ_VAR ||
                                cpred != 1 || !c_has_name) {
                                preds_ok = 0;
                                break;
                            }
                        }
                    }

                    if (preds_ok) {
                        /* Single attr-equals predicate on a name test:
                         * one self-contained opcode whose VM handler
                         * scans the attr-VALUE bucket directly (TODO
                         * 192d) — no name-bucket materialization, no
                         * per-element attribute walks. */
                        if (cpred == 1 && c_has_name) {
                            const char *fa, *fv;
                            long fp;
                            const char* fvn = NULL;
                            PredKind fk = classify_predicate(second_step->children[1],
                                                             &fa, &fv, &fp, &fvn);
                            /* `//name[@attr=$var]` (issue #565): the VM
                             * handler resolves the variable at RUN time
                             * (string() of its value) and scans the
                             * attr-value bucket — same index path as the
                             * literal form, one var read per query. */
                            if (fk == PRED_KIND_ATTR_EQ_VAR && fa && fvn) {
                                uint16_t n1 = add_const_string(st, ctest->value);
                                uint16_t n2 = add_const_string(st, fa);
                                uint16_t n3 = add_const_string(st, fvn);
                                if (reserve_code(st, 7) == 0) {
                                    st->bc->code[st->bc->code_len++] =
                                        (unsigned char)XPATH_BC_ABSOLUTE_DESCENDANT_NAME_ATTREQ_VAR;
                                    st->bc->code[st->bc->code_len++] = (n1 >> 8) & 0xFF;
                                    st->bc->code[st->bc->code_len++] = n1 & 0xFF;
                                    st->bc->code[st->bc->code_len++] = (n2 >> 8) & 0xFF;
                                    st->bc->code[st->bc->code_len++] = n2 & 0xFF;
                                    st->bc->code[st->bc->code_len++] = (n3 >> 8) & 0xFF;
                                    st->bc->code[st->bc->code_len++] = n3 & 0xFF;
                                }
                                return;
                            }
                            /* 0xFFFF value operand marks attr-EXISTS. */
                            if ((fk == PRED_KIND_ATTR_EQ_STRING && fa && fv) ||
                                (fk == PRED_KIND_ATTR_EXISTS && fa)) {
                                uint16_t n1 = add_const_string(st, ctest->value);
                                uint16_t n2 = add_const_string(st, fa);
                                uint16_t n3 = (fk == PRED_KIND_ATTR_EQ_STRING)
                                    ? add_const_string(st, fv) : 0xFFFF;
                                if (reserve_code(st, 7) == 0) {
                                    st->bc->code[st->bc->code_len++] =
                                        (unsigned char)XPATH_BC_ABSOLUTE_DESCENDANT_NAME_ATTREQ;
                                    st->bc->code[st->bc->code_len++] = (n1 >> 8) & 0xFF;
                                    st->bc->code[st->bc->code_len++] = n1 & 0xFF;
                                    st->bc->code[st->bc->code_len++] = (n2 >> 8) & 0xFF;
                                    st->bc->code[st->bc->code_len++] = n2 & 0xFF;
                                    st->bc->code[st->bc->code_len++] = (n3 >> 8) & 0xFF;
                                    st->bc->code[st->bc->code_len++] = n3 & 0xFF;
                                }
                                /* Then any remaining steps. */
                                for (size_t i = 0; i < rest_count; i++) {
                                    XPathASTNode* s = rest[i];
                                    if (s && s->type == XPATH_AST_STEP) {
                                        if (!try_compile_specialized_axis(st, s)) {
                                            emit_op_u16(st, XPATH_BC_AXIS_STEP,
                                                        add_const_ast(st, s));
                                        }
                                    }
                                }
                                return;
                            }
                        }
                        /* Emit the fused opcode. */
                        if (c_has_wild) {
                            emit_op(st, XPATH_BC_ABSOLUTE_DESCENDANT_OR_SELF_WILD);
                        } else {
                            emit_op_u16(st, XPATH_BC_ABSOLUTE_DESCENDANT_OR_SELF_NAME,
                                        add_const_string(st, ctest->value));
                        }
                        /* Emit predicate opcodes. Only attr predicates
                         * and child-num-cmp predicates are eligible
                         * (see preds_ok check above). */
                        for (size_t i = 0; i < cpred; i++) {
                            const char *a, *v;
                            long p;
                            XPathASTNode* pred_ast = second_step->children[1 + i];
                            PredKind k = classify_predicate(pred_ast, &a, &v, &p, NULL);
                            if (k == PRED_KIND_ATTR_EXISTS) {
                                emit_op_u16(st, XPATH_BC_PRED_ATTR_EXISTS,
                                            add_const_string(st, a));
                            } else if (k == PRED_KIND_ATTR_NOT_EXISTS) {
                                emit_op_u16(st, XPATH_BC_PRED_ATTR_NOT_EXISTS,
                                            add_const_string(st, a));
                            } else if (k == PRED_KIND_ATTR_EQ_STRING) {
                                uint16_t n = add_const_string(st, a);
                                uint16_t v2 = add_const_string(st, v);
                                if (reserve_code(st, 5) == 0) {
                                    st->bc->code[st->bc->code_len++] = (unsigned char)XPATH_BC_PRED_ATTR_EQ_STRING;
                                    st->bc->code[st->bc->code_len++] = (n >> 8) & 0xFF;
                                    st->bc->code[st->bc->code_len++] = n & 0xFF;
                                    st->bc->code[st->bc->code_len++] = (v2 >> 8) & 0xFF;
                                    st->bc->code[st->bc->code_len++] = v2 & 0xFF;
                                }
                            } else if (k == PRED_KIND_CHILD_NUM_CMP) {
                                XPathOperatorType op = (XPathOperatorType)pred_ast->number_value;
                                double rhs = pred_ast->children[1]->number_value;
                                uint16_t name_idx = add_const_string(st, a);
                                if (reserve_code(st, 12) == 0) {
                                    st->bc->code[st->bc->code_len++] = (unsigned char)XPATH_BC_PRED_CHILD_NUM_CMP;
                                    st->bc->code[st->bc->code_len++] = (unsigned char)op;
                                    st->bc->code[st->bc->code_len++] = (name_idx >> 8) & 0xFF;
                                    st->bc->code[st->bc->code_len++] = name_idx & 0xFF;
                                    memcpy(&st->bc->code[st->bc->code_len], &rhs, sizeof(double));
                                    st->bc->code_len += sizeof(double);
                                }
                            } else if (k == PRED_KIND_ATTR_NUM_CMP) {
                                emit_pred_attr_num_cmp(st, pred_ast, a);
                            }
                            /* PRED_KIND_POSITION is excluded by preds_ok. */
                        }
                        /* Then any remaining steps. */
                        for (size_t i = 0; i < rest_count; i++) {
                            XPathASTNode* s = rest[i];
                            if (s && s->type == XPATH_AST_STEP) {
                                if (!try_compile_specialized_axis(st, s)) {
                                    emit_op_u16(st, XPATH_BC_AXIS_STEP, add_const_ast(st, s));
                                }
                            }
                        }
                        return;
                    }
                }
            }
        }
    }

    /* `//step[pred]` whose predicate kept the absolute fusion off
     * (position predicates are per-parent, #645): compile the
     * EXPANDED form with specialized opcodes — all elements as
     * contexts, then the per-context specialized child step —
     * instead of wholesale BC_FALLBACK_EVAL (the interpreter route
     * that made //name[k] the slowest scalar shape). Text/comment
     * contexts cannot yield child::NAME matches, and the doc-node
     * context's contribution (the root element when named NAME) is
     * covered by including the root in the context set. */
    if (first_step && first_step->type == XPATH_AST_STEP &&
        first_step->axis_id == XPATH_AXIS_DESCENDANT_OR_SELF &&
        first_step->child_count == 1) {
        XPathASTNode* dstest = first_step->children[0];
        int ds_ok2 = (dstest &&
                      ((dstest->type == XPATH_AST_NODE_TEST_ALL &&
                        !dstest->prefix && !dstest->local_name) ||
                       (dstest->type == XPATH_AST_NODE_TEST_TYPE &&
                        dstest->value &&
                        strcmp(dstest->value, "node") == 0)));
        /* A double-slash + star sequence parses as a BARE
         * descendant-or-self::* step (no second child step): all
         * elements including the root — the existing fused opcode
         * serves it exactly. */
        if (ds_ok2 && dstest->type == XPATH_AST_NODE_TEST_ALL &&
            !dstest->local_name && !second_step && rest_count == 0) {
            emit_op(st, XPATH_BC_ABSOLUTE_DESCENDANT_OR_SELF_WILD);
            return;
        }
        if (ds_ok2 && second_step && second_step->type == XPATH_AST_STEP &&
            second_step->child_count >= 1) {
            /* Context set: a NAME-tested child step can only match
             * from element or document contexts, and the single
             * document context's contribution (the root element)
             * is covered by including the root — so all ELEMENTS
             * suffice (the cheaper set). Wild/type-tested steps
             * (//node()[1], //text()[1]) need text/comment contexts
             * too — the exact all-nodes expansion. */
            XPathASTNode* ctest2 = second_step->children[0];
            int name_tested =
                (ctest2 && ctest2->type == XPATH_AST_NODE_TEST_NAME);
            emit_op(st, name_tested
                           ? XPATH_BC_ABSOLUTE_ELEMENTS_AND_DOC
                           : XPATH_BC_ABSOLUTE_DOS_ALL_NODES);
            if (!try_compile_specialized_axis(st, second_step)) {
                emit_op_u16(st, XPATH_BC_AXIS_STEP,
                            add_const_ast(st, second_step));
            }
            for (size_t i = 0; i < rest_count; i++) {
                XPathASTNode* s = rest[i];
                if (s && s->type == XPATH_AST_STEP) {
                    if (!try_compile_specialized_axis(st, s)) {
                        emit_op_u16(st, XPATH_BC_AXIS_STEP,
                                    add_const_ast(st, s));
                    }
                }
            }
            return;
        }
    }

    if (!try_compile_absolute_root_step(st, first_step)) {
        emit_op_u16(st, XPATH_BC_FALLBACK_EVAL, add_const_ast(st, node));
        return;
    }

    /* Subsequent steps use the regular specialized-axis lowering. */
    if (second_step) {
        if (second_step->type == XPATH_AST_STEP) {
            if (!try_compile_specialized_axis(st, second_step)) {
                emit_op_u16(st, XPATH_BC_AXIS_STEP, add_const_ast(st, second_step));
            }
        }
    }
    for (size_t i = 0; i < rest_count; i++) {
        XPathASTNode* step = rest[i];
        if (!step) continue;
        if (step->type == XPATH_AST_STEP) {
            if (!try_compile_specialized_axis(st, step)) {
                emit_op_u16(st, XPATH_BC_AXIS_STEP, add_const_ast(st, step));
            }
        } else if (step->type == XPATH_AST_RELATIVE_PATH) {
            emit_op_u16(st, XPATH_BC_FALLBACK_EVAL, add_const_ast(st, step));
        }
    }
}

static void compile_node(CompilerState* st, XPathASTNode* node) {
    if (!node || st->error) return;

    switch (node->type) {
        case XPATH_AST_NUMBER:
            emit_op_u16(st, XPATH_BC_LITERAL_NUMBER,
                        add_const_number(st, node->number_value));
            break;

        case XPATH_AST_STRING:
            emit_op_u16(st, XPATH_BC_LITERAL_STRING,
                        add_const_string(st, node->value));
            break;

        case XPATH_AST_ABSOLUTE_PATH:
            /* Try to specialize the first step (TODO 129); fall back
             * to BC_FALLBACK_EVAL if the shape doesn't match. */
            compile_absolute_path(st, node);
            break;

        case XPATH_AST_RELATIVE_PATH:
            /* Push context node, then walk each step. */
            emit_op(st, XPATH_BC_PATH_RELATIVE);
            compile_step_sequence(st, node->children, node->child_count);
            break;

        case XPATH_AST_PATH_EXPR: {
            /* Filter-expression head (issue #565): $var/step,
             * fn()/step, (...)/step — the head's nodeset IS the path
             * input (evaluator_path.c's PATH_EXPR branch). Compiling
             * these as PATH_RELATIVE silently dropped the head and
             * seeded the steps from the context node instead —
             * $first/.. | $last/.. then unioned context-derived nodes
             * (libxslt bug-76). */
            XPathASTNode* head =
                node->child_count >= 1 ? node->children[0] : NULL;
            if (head && head->type != XPATH_AST_STEP &&
                head->type != XPATH_AST_RELATIVE_PATH) {
                compile_node(st, head);
                compile_step_sequence(st, node->children + 1,
                                      node->child_count - 1);
            } else {
                emit_op(st, XPATH_BC_PATH_RELATIVE);
                compile_step_sequence(st, node->children, node->child_count);
            }
            break;
        }

        case XPATH_AST_STEP:
            /* Bare step (e.g. `@id`, `.`, `..`) — evaluate as a
             * one-step relative path from the context node. */
            emit_op(st, XPATH_BC_PATH_RELATIVE);
            if (!try_compile_specialized_axis(st, node)) {
                emit_op_u16(st, XPATH_BC_AXIS_STEP, add_const_ast(st, node));
            }
            break;

        case XPATH_AST_OPERATOR: {
            XPathOperatorType op = (XPathOperatorType)node->number_value;

            /* XSLT 3.0 expression extensions (XPath 2.0+ forms):
             * lazy semantics need the AST interpreter — fall back
             * wholesale. Correctness first; VM opcodes later. */
            if (op == XPATH_OP_IF || op == XPATH_OP_FOR ||
                op == XPATH_OP_RANGE || op == XPATH_OP_SEQUENCE ||
                op == XPATH_OP_LET || op == XPATH_OP_MAP ||
                op == XPATH_OP_CONCAT || op == XPATH_OP_SWITCH ||
                op == XPATH_OP_INSTANCE_OF || op == XPATH_OP_CASTABLE ||
                op == XPATH_OP_CAST || op == XPATH_OP_TREAT ||
                op == XPATH_OP_MAP_CONSTRUCTOR ||
                op == XPATH_OP_ARRAY_CONSTRUCTOR ||
                op == XPATH_OP_LOOKUP ||
                op == XPATH_OP_INLINE_FN || op == XPATH_OP_FN_REF ||
                op == XPATH_OP_QNAME_LITERAL ||
                op == XPATH_OP_DYN_CALL ||
                op == XPATH_OP_ELEMENT_CTOR ||
                op == XPATH_OP_ATTRIBUTE_CTOR ||
                op == XPATH_OP_TEXT_CTOR ||
                op == XPATH_OP_DOCUMENT_CTOR ||
                op == XPATH_OP_TRY ||
                op == XPATH_OP_TYPESWITCH ||
                /* XPath 2.0 ledger ops (#684): binding loops and
                 * nodeset algebra — AST interpreter. */
                op == XPATH_OP_SOME || op == XPATH_OP_EVERY ||
                op == XPATH_OP_BINDING ||
                op == XPATH_OP_ARRAY_OF ||
                op == XPATH_OP_IS || op == XPATH_OP_NODE_BEFORE ||
                op == XPATH_OP_NODE_AFTER ||
                op == XPATH_OP_INTERSECT || op == XPATH_OP_EXCEPT ||
                /* XPath 4.0 (QT4CG): otherwise is lazy (short-circuit),
                 * string templates build a string from N parts, and the
                 * 4.0 GNode comparisons answer the empty sequence on an
                 * empty operand — AST interpreter. */
                op == XPATH_OP_OTHERWISE ||
                /* 4.0 `but with`: record coercion/merge — AST
                 * interpreter. */
                op == XPATH_OP_BUT_WITH ||
                op == XPATH_OP_STRING_TEMPLATE ||
                op == XPATH_OP_IS_NOT ||
                op == XPATH_OP_PRECEDES_OR_IS ||
                op == XPATH_OP_FOLLOWS_OR_IS ||
                /* 4.0 pipeline `->`: rebinds the context value for
                 * the RHS — AST interpreter. */
                op == XPATH_OP_PIPELINE ||
                /* 4.0 method call `=?>`: dynamic per-map dispatch —
                 * AST interpreter. */
                op == XPATH_OP_METHOD_CALL ||
                /* 4.0 ternary conditional `?? !!`: lazy branches —
                 * AST interpreter. */
                op == XPATH_OP_TERNARY ||
                /* XQuery 3.0 nested group-by FLWOR: AST interpreter. */
                op == XPATH_OP_GROUP) {
                emit_op_u16(st, XPATH_BC_FALLBACK_EVAL,
                            add_const_ast(st, node));
                break;
            }

            /* #1842 Track C lever 2: `//a | //b` with both branches
             * bare plain-name descendant shapes lowers to ONE opcode
             * whose handler merges the doc-ordered runs directly —
             * the generic path concatenates then doc-order-sorts per
             * eval. Wildcards, prefixed names, predicates, and deep
             * branches stay generic. */
            if (op == XPATH_OP_UNION && node->child_count == 2) {
                const char* ua = NULL;
                const char* ub = NULL;
                if (union_branch_plain_name(node->children[0], &ua) &&
                    union_branch_plain_name(node->children[1], &ub)) {
                    emit_op_u16(st, XPATH_BC_ABSOLUTE_UNION_NAMES,
                                add_const_string(st, ua));
                    if (reserve_code(st, 2) == 0) {
                        uint16_t v = add_const_string(st, ub);
                        st->bc->code[st->bc->code_len++] = (v >> 8) & 0xFF;
                        st->bc->code[st->bc->code_len++] = v & 0xFF;
                    }
                    break;
                }
            }

            /* Comparison operators with a nodeset operand require
             * XPath's any-pair semantics, which the inline VM handler
             * does not implement. Fall back to evaluate_expr so the
             * result is correct; the cost is one AST eval per
             * comparison, which is the existing baseline. */
            if (op_is_comparison(op)) {
                int lhs_is_ns = (node->child_count >= 1 &&
                                 ast_may_produce_nodeset(node->children[0]));
                int rhs_is_ns = (node->child_count >= 2 &&
                                 ast_may_produce_nodeset(node->children[1]));
                if (lhs_is_ns || rhs_is_ns) {
                    emit_op_u16(st, XPATH_BC_FALLBACK_EVAL,
                                add_const_ast(st, node));
                    break;
                }
            }

            /* Unary negation: one operand. */
            if (op == XPATH_OP_NEGATION) {
                if (node->child_count >= 1) {
                    compile_node(st, node->children[0]);
                }
                emit_op_u8(st, XPATH_BC_BINARY_OP, (uint8_t)op);
                break;
            }

            /* Binary: left then right then op. */
            if (node->child_count >= 1) {
                compile_node(st, node->children[0]);
            }
            if (node->child_count >= 2) {
                compile_node(st, node->children[1]);
            }
            emit_op_u8(st, XPATH_BC_BINARY_OP, (uint8_t)op);
            break;
        }

        case XPATH_AST_FUNCTION_CALL:
            /* TODO.remaining/07: all-literal string functions fold
             * to constants before anything else. */
            if (try_fold_constant_function(st, node)) {
                break;
            }
            /* Try to emit an inline function opcode (TODO 130).
             * Falls back to BC_FUNC_CALL if the function isn't in
             * the inline set or has unexpected arg count. */
            if (!try_compile_inline_function(st, node)) {
                /* The handler signature takes AST args, so we don't
                 * pre-evaluate them on the stack. Stash the FUNC_CALL
                 * AST in the constant pool; the VM calls
                 * evaluate_function_call(ctx, ast_fc) directly,
                 * skipping the evaluate_expr AST-type switch. */
                emit_op_u16(st, XPATH_BC_FUNC_CALL, add_const_ast(st, node));
            }
            break;

        default:
            /* Variable refs, uncommon node tests, anything else:
             * punt to evaluate_expr. Correctness preserved. */
            emit_op_u16(st, XPATH_BC_FALLBACK_EVAL, add_const_ast(st, node));
            break;
    }
}

LeptrisXPathBytecode* leptris_xpath_compile_ast(XPathASTNode* ast) {
    if (!ast) return NULL;
    LeptrisXPathBytecode* bc = (LeptrisXPathBytecode*)calloc(1, sizeof(*bc));
    if (!bc) return NULL;
    CompilerState st = { .bc = bc, .error = 0 };
    compile_node(&st, ast);
    emit_op(&st, XPATH_BC_RETURN);
    if (st.error) {
        leptris_xpath_bytecode_free(bc);
        return NULL;
    }
    return bc;
}

void leptris_xpath_bytecode_free(LeptrisXPathBytecode* bc) {
    if (!bc) return;
    free(bc->code);
    for (size_t i = 0; i < bc->const_count; i++) {
        if (bc->constants[i].type == XPATH_CONST_STRING) {
            free(bc->constants[i].v.string);
        }
    }
    free(bc->constants);
    free(bc);
}
