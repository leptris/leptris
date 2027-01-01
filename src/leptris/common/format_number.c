/* format_number.c — JDK1.1 decimal-format pattern core (SSOT,
 * moved verbatim from xslt/xslt_functions.c; the XSLT layer keeps
 * only the xsl:decimal-format lookup and passes a spec).
 *
 * #2612: the F&O 4.0 decimal-format properties extend the classic
 * single-character grammar — custom digit/zero-digit/pattern
 * separator, percent / per-mille / exponent renditions and
 * "marker:rendition" multi-character separators, plus strict
 * picture validation for XPath's FODF1310. Every extension is opt-in
 * through the LeptrisNumFormatSpec fields (NULL/0 keeps the XSLT 1.0
 * behavior byte-for-byte). */
#include "format_number.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static char* fn_strdup_(const char* s) {
    size_t n = strlen(s) + 1;
    char* p = (char*)malloc(n);
    if (p) memcpy(p, s, n);
    return p;
}

/* ---- small dynamic string ---- */

typedef struct {
    char* p;
    size_t len, cap;
} FStr;

static void fs_put(FStr* b, const char* s, size_t n) {
    if (!n) return;
    if (b->len + n + 1 > b->cap) {
        size_t nc = b->cap ? b->cap * 2 : 32;
        while (nc < b->len + n + 1) nc *= 2;
        char* g = (char*)realloc(b->p, nc);
        if (!g) return;
        b->p = g;
        b->cap = nc;
    }
    memcpy(b->p + b->len, s, n);
    b->len += n;
    b->p[b->len] = 0;
}

static void fs_ch(FStr* b, char c) { fs_put(b, &c, 1); }

static char* fs_take(FStr* b) {
    if (!b->p) {
        b->p = (char*)calloc(1, 1);
        if (!b->p) return NULL;
    }
    return b->p;
}

/* ---- resolved format context (spec fields + legacy fallbacks) ---- */

typedef struct {
    const char* dec_out;
    const char* grp_out;
    const char* dec_mark;
    const char* grp_mark;
    const char* pct_out;
    const char* pm_out;
    const char* pct_mark;
    const char* pm_mark;
    const char* exp_out;    /* NULL => exponents disabled */
    const char* exp_mark;
    const char* nan;
    const char* inf;
    char zero;
    char digit;
    char minus;
    char psep;
    int strict;
} FmtCtx;

static void fmt_ctx_init(FmtCtx* c, const LeptrisNumFormatSpec* f) {
    static const char PM_UTF8[] = "\xE2\x80\xB0"; /* U+2030 ‰ */
    memset(c, 0, sizeof(*c));
    c->dec_out = f->decimal_sep ? f->decimal_sep : ".";
    c->grp_out = f->grouping_sep ? f->grouping_sep : ",";
    c->dec_mark = f->decimal_marker ? f->decimal_marker : c->dec_out;
    c->grp_mark = f->grouping_marker ? f->grouping_marker : c->grp_out;
    c->pct_out = f->percent ? f->percent : "%";
    c->pm_out = f->per_mille ? f->per_mille : PM_UTF8;
    c->pct_mark = f->percent_marker ? f->percent_marker : "%";
    c->pm_mark = f->per_mille_marker ? f->per_mille_marker : PM_UTF8;
    c->exp_out = f->exponent_sep;
    c->exp_mark = f->exponent_marker ? f->exponent_marker : f->exponent_sep;
    c->nan = f->nan ? f->nan : "NaN";
    c->inf = f->infinity ? f->infinity : "Infinity";
    c->zero = f->zero_digit ? f->zero_digit : '0';
    c->digit = f->digit ? f->digit : '#';
    c->minus = f->minus_sign ? f->minus_sign : '-';
    c->psep = f->pattern_sep ? f->pattern_sep : ';';
    c->strict = f->strict;
}

/* ---- pattern representation ---- */

typedef struct {
    char* prefix;
    size_t prefix_len;
    char* suffix;
    size_t suffix_len;
    int min_int, max_int;
    int min_frac, max_frac;
    int has_decimal;
    int has_grouping;
    int group_size;   /* digit slots after the LAST grouping separator */
    int multiplier;   /* 1, 100, 1000 */
    int has_exp;
    int min_exp, max_exp;
} PatternInfo;

static void pi_free(PatternInfo* p) {
    if (!p) return;
    free(p->prefix);
    free(p->suffix);
    memset(p, 0, sizeof(*p));
}

static int tok_at(const char* p, const char* end, const char* tok) {
    if (!tok || !*tok) return 0;
    size_t l = strlen(tok);
    if ((size_t)(end - p) < l) return 0;
    return memcmp(p, tok, l) == 0;
}

static unsigned utf8_next(const char* p, const char* end, size_t* adv) {
    unsigned char c = (unsigned char)*p;
    if (c < 0x80) {
        *adv = 1;
        return c;
    }
    int n = (c >> 5) == 0x6 ? 2 : (c >> 4) == 0xE ? 3
          : (c >> 3) == 0x1E ? 4 : 1;
    if (p + n > end) {
        *adv = 1;
        return c;
    }
    unsigned cp = c & (n == 2 ? 0x1F : n == 3 ? 0x0F : 0x07);
    for (int i = 1; i < n; i++)
        cp = (cp << 6) | ((unsigned char)p[i] & 0x3F);
    *adv = (size_t)n;
    return cp;
}

/* Mandatory-digit placeholder: in strict F&O mode any character of
 * the zero-digit's digit family (the 10 consecutive Nd code points
 * starting at the zero digit); in the classic lane only literal '0'
 * (preserving the XSLT 1.0 grammar). */
static int is_mandatory_cp(unsigned cp, const FmtCtx* f) {
    if (f->strict) {
        unsigned z = (unsigned char)f->zero;
        return cp >= z && cp <= z + 9;
    }
    return cp == '0';
}

static int is_optional_cp(unsigned cp, const FmtCtx* f) {
    return cp == (unsigned char)f->digit;
}

static void parse_one(const char* s, const char* end, PatternInfo* pi,
                      const FmtCtx* f, int* bad) {
    memset(pi, 0, sizeof(*pi));
    pi->multiplier = 1;
    FStr pre = {0}, suf = {0};
    int phase = 0; /* 0 prefix, 1 int, 2 frac, 3 exponent, 4 suffix */
    int int_mand = 0, frac_opt = 0, exp_mand = 0;
    int pct_seen = 0, pm_seen = 0;
    const char* p = s;
    while (p < end) {
        /* Exponent marker: only after digits started, and only when
         * the marker is followed by a digit placeholder (an 'e' in a
         * suffix stays literal). */
        if ((phase == 1 || phase == 2) && !pi->has_exp && f->exp_mark &&
            tok_at(p, end, f->exp_mark)) {
            const char* q = p + strlen(f->exp_mark);
            size_t da = 1;
            unsigned dcp = q < end ? utf8_next(q, end, &da) : 0;
            if (q < end &&
                (is_mandatory_cp(dcp, f) || is_optional_cp(dcp, f))) {
                pi->has_exp = 1;
                phase = 3;
                p = q;
                continue;
            }
        }
        /* Decimal separator (checked before grouping: when both
         * properties are the same string the decimal reading wins —
         * libxslt bug-205). */
        if (tok_at(p, end, f->dec_mark)) {
            size_t ml = strlen(f->dec_mark);
            if (phase == 0 || phase == 1) {
                pi->has_decimal = 1;
                phase = 2;
                p += ml;
                continue;
            }
            if (f->strict && bad) *bad = 1;
            if (phase == 2) {
                phase = 4;
                fs_put(&suf, f->dec_out, strlen(f->dec_out));
            } else {
                fs_put(&suf, f->dec_mark, ml);
            }
            p += ml;
            continue;
        }
        /* Grouping separator. */
        if (tok_at(p, end, f->grp_mark)) {
            size_t ml = strlen(f->grp_mark);
            if (phase == 1) {
                pi->has_grouping = 1;
                pi->group_size = 0;
                p += ml;
                continue;
            }
            if (phase == 0) {
                if (f->strict && bad) *bad = 1;
                fs_put(&pre, f->grp_mark, ml);
                p += ml;
                continue;
            }
            if (f->strict && bad) *bad = 1;
            if (phase != 4) phase = 4;
            fs_put(&suf, f->grp_mark, ml);
            p += ml;
            continue;
        }
        /* Percent / per-mille markers: multiply and emit the
         * property's rendition in prefix or suffix position. */
        if (tok_at(p, end, f->pct_mark)) {
            if (pct_seen || pm_seen) {
                if (f->strict && bad) *bad = 1;
            }
            pct_seen = 1;
            pi->multiplier = 100;
            if (phase == 0) {
                fs_put(&pre, f->pct_out, strlen(f->pct_out));
            } else if (phase == 4) {
                fs_put(&suf, f->pct_out, strlen(f->pct_out));
            } else {
                phase = 4;
                fs_put(&suf, f->pct_out, strlen(f->pct_out));
            }
            p += strlen(f->pct_mark);
            continue;
        }
        if (tok_at(p, end, f->pm_mark)) {
            if (pct_seen || pm_seen) {
                if (f->strict && bad) *bad = 1;
            }
            pm_seen = 1;
            pi->multiplier = 1000;
            if (phase == 0) {
                fs_put(&pre, f->pm_out, strlen(f->pm_out));
            } else if (phase == 4) {
                fs_put(&suf, f->pm_out, strlen(f->pm_out));
            } else {
                phase = 4;
                fs_put(&suf, f->pm_out, strlen(f->pm_out));
            }
            p += strlen(f->pm_mark);
            continue;
        }
        /* Digit placeholders. */
        {
            size_t adv = 1;
            unsigned cp = utf8_next(p, end, &adv);
            int mand = is_mandatory_cp(cp, f);
            int opt = !mand && is_optional_cp(cp, f);
            if (mand || opt) {
                if (phase == 0) phase = 1;
                if (phase == 1) {
                    if (mand) {
                        pi->min_int++;
                        pi->max_int++;
                        int_mand = 1;
                    } else {
                        if (f->strict && int_mand && bad) *bad = 1;
                        pi->max_int++;
                    }
                    if (pi->has_grouping) pi->group_size++;
                    p += adv;
                    continue;
                }
                if (phase == 2) {
                    if (mand) {
                        if (f->strict && frac_opt && bad) *bad = 1;
                        pi->min_frac++;
                        pi->max_frac++;
                    } else {
                        frac_opt = 1;
                        pi->max_frac++;
                    }
                    p += adv;
                    continue;
                }
                if (phase == 3) {
                    if (mand) {
                        exp_mand = 1;
                        pi->min_exp++;
                        pi->max_exp++;
                    } else {
                        if (f->strict && exp_mand && bad) *bad = 1;
                        pi->max_exp++;
                    }
                    p += adv;
                    continue;
                }
                /* digit placeholder in the suffix (e.g. `000.$$0`
                 * with default digit '#': the trailing '0' inside
                 * what became the suffix) is an invalid picture. */
                if (f->strict && bad) *bad = 1;
                fs_put(&suf, p, adv);
                p += adv;
                continue;
            }
            /* Ordinary character. */
            if (phase == 0) {
                fs_put(&pre, p, adv);
            } else {
                if (phase != 4) phase = 4;
                fs_put(&suf, p, adv);
            }
            p += adv;
        }
    }
    if (f->strict && bad) {
        if (pi->max_int + pi->max_frac == 0) *bad = 1;
        if (phase == 3 && pi->max_exp == 0) *bad = 1;
        if (pi->has_grouping && pi->group_size == 0) *bad = 1;
        if (pi->has_exp && pi->min_exp == 0 && pi->max_exp == 0) *bad = 1;
    }
    pi->prefix = fs_take(&pre);
    pi->prefix_len = pre.len;
    pi->suffix = fs_take(&suf);
    pi->suffix_len = suf.len;
    if (!pi->prefix) { pi->prefix = fn_strdup_(""); pi->prefix_len = 0; }
    if (!pi->suffix) { pi->suffix = fn_strdup_(""); pi->suffix_len = 0; }
}

/* Returns 1 when an explicit negative subpattern was present. */
static int parse_pattern(const char* s, size_t len, PatternInfo* pos,
                         PatternInfo* neg, const FmtCtx* f, int* bad) {
    const char* end = s + len;
    const char* split = NULL;
    int depth = 0;
    for (const char* p = s; p < end; p++) {
        if (*p == '[') depth++;
        else if (*p == ']' && depth > 0) depth--;
        else if (*p == f->psep && depth == 0) {
            split = p;
            break;
        }
    }
    parse_one(s, split ? split : end, pos, f, bad);
    if (split) {
        if (f->strict && memchr(split + 1, f->psep,
                                (size_t)(end - (split + 1))))
            *bad = 1;
        parse_one(split + 1, end, neg, f, bad);
        return 1;
    }
    return 0;
}

/* Format av per the parsed pattern WITHOUT prefix/suffix; returns an
 * OWNED string. Separators are full UTF-8 strings. */
static char* format_plain(const PatternInfo* p, double av,
                          const FmtCtx* f) {
    int prec = p->max_frac;
    if (prec < 0) prec = 0;
    if (prec > 100) prec = 100;
    char body[512];
    if (prec > 0) snprintf(body, sizeof(body), "%.*f", prec, av);
    else snprintf(body, sizeof(body), "%.0f", av);

    char intpart[512] = "", fracpart[256] = "";
    const char* dot = strchr(body, '.');
    if (dot) {
        size_t il = (size_t)(dot - body);
        if (il >= sizeof(intpart)) il = sizeof(intpart) - 1;
        memcpy(intpart, body, il);
        intpart[il] = 0;
        snprintf(fracpart, sizeof(fracpart), "%s", dot + 1);
    } else {
        snprintf(intpart, sizeof(intpart), "%s", body);
    }
    char zero_digit = f->zero;
    /* Right-pad frac with zeros up to min_frac, then truncate to
     * max_frac. */
    {
        size_t fl = strlen(fracpart);
        if ((int)fl < p->min_frac) {
            for (; (int)fl < p->min_frac && fl + 1 < sizeof(fracpart);
                 fl++)
                fracpart[fl] = zero_digit;
            fracpart[fl] = 0;
        }
        if ((int)fl > p->max_frac) fracpart[p->max_frac] = 0;
        while (fl > 0 && (int)fl > p->min_frac &&
               fracpart[fl - 1] == zero_digit)
            fracpart[--fl] = 0;
    }
    /* Left-pad int with zeros to min_int. */
    if ((int)strlen(intpart) < p->min_int) {
        char tmp[512];
        size_t t = 0;
        for (int i = 0;
             i < p->min_int - (int)strlen(intpart) && t < sizeof(tmp) - 1;
             i++)
            tmp[t++] = zero_digit;
        snprintf(tmp + t, sizeof(tmp) - t, "%s", intpart);
        snprintf(intpart, sizeof(intpart), "%s", tmp);
    }
    /* Insert the grouping separator every group_size digits from the
     * right. */
    int gsz = p->group_size > 0 ? p->group_size : 3;
    size_t gsl = strlen(f->grp_out);
    if (p->has_grouping) {
        size_t gl = strlen(intpart);
        char rev[512];
        size_t ri = 0, cnt = 0;
        for (size_t i = gl; i-- > 0 && ri + gsl < sizeof(rev); ) {
            rev[ri++] = intpart[i];
            if (++cnt % (size_t)gsz == 0 && i > 0 &&
                ri + gsl < sizeof(rev)) {
                for (size_t k = gsl; k-- > 0; )
                    rev[ri++] = f->grp_out[k];
            }
        }
        for (size_t i = 0; i < ri && i + 1 < sizeof(intpart); i++)
            intpart[i] = rev[ri - 1 - i];
        intpart[ri < sizeof(intpart) ? ri : sizeof(intpart) - 1] = 0;
    }
    FStr out = {0};
    fs_put(&out, intpart, strlen(intpart));
    size_t dsl = strlen(f->dec_out);
    if (p->has_decimal && fracpart[0]) {
        fs_put(&out, f->dec_out, dsl);
        fs_put(&out, fracpart, strlen(fracpart));
    }
    return fs_take(&out);
}

/* Full number body including an exponent part when the picture has
 * one. */
static char* format_body(const PatternInfo* p, double av,
                         const FmtCtx* f) {
    if (!p->has_exp) return format_plain(p, av, f);
    int digits_before = p->max_int > 0 ? p->max_int : 1;
    int E = 0;
    double v = av;
    if (v > 0) {
        E = (int)floor(log10(v)) - (digits_before - 1);
        v = v / pow(10.0, (double)E);
        double hi = pow(10.0, (double)digits_before);
        double lo = pow(10.0, (double)(digits_before - 1));
        if (v >= hi) {
            v /= 10.0;
            E++;
        } else if (v > 0 && v < lo) {
            v *= 10.0;
            E--;
        }
    }
    char* mant = format_plain(p, v, f);
    if (!mant) return NULL;
    int absE = E < 0 ? -E : E;
    char ebuf[32];
    snprintf(ebuf, sizeof(ebuf), "%d", absE);
    size_t elen = strlen(ebuf);
    int min_exp = p->min_exp > 0 ? p->min_exp : 1;
    FStr ex = {0};
    if (E < 0) fs_ch(&ex, '-');
    for (int i = (int)elen; i < min_exp; i++) fs_ch(&ex, f->zero);
    fs_put(&ex, ebuf, elen);
    const char* exs = fs_take(&ex);
    FStr out = {0};
    fs_put(&out, mant, strlen(mant));
    fs_put(&out, f->exp_out, strlen(f->exp_out));
    fs_put(&out, exs ? exs : "", exs ? strlen(exs) : 0);
    free(mant);
    free(ex.p);
    return fs_take(&out);
}

const LeptrisNumFormatSpec* leptris_format_number_default(void) {
    static const LeptrisNumFormatSpec d = {
        ".", ",", "NaN", "Infinity", '0', '-',
        NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, 0, 0, 0
    };
    return &d;
}

char* leptris_format_number_core(double value, const char* pattern,
                                 const LeptrisNumFormatSpec* spec) {
    FmtCtx f;
    fmt_ctx_init(&f, spec ? spec : leptris_format_number_default());
    if (!pattern || !*pattern) pattern = "0";
    if (value != value) return fn_strdup_(f.nan);
    int neg = (value < 0);
    if (value >= HUGE_VAL || value <= -HUGE_VAL) {
        if (neg) {
            size_t il = strlen(f.inf);
            char* s = (char*)malloc(il + 2);
            if (s) {
                s[0] = f.minus;
                memcpy(s + 1, f.inf, il + 1);
            }
            return s;
        }
        return fn_strdup_(f.inf);
    }
    PatternInfo pos, negp;
    memset(&pos, 0, sizeof(pos));
    memset(&negp, 0, sizeof(negp));
    int bad = 0;
    int has_neg = parse_pattern(pattern, strlen(pattern), &pos, &negp, &f,
                                &bad);
    if (bad && f.strict) {
        pi_free(&pos);
        if (has_neg) pi_free(&negp);
        return NULL;
    }
    PatternInfo* use = (neg && has_neg) ? &negp : &pos;
    char* owned_prefix = NULL;
    const char* prefix = use->prefix;
    size_t prefix_len = use->prefix_len;
    if (neg && !has_neg) {
        owned_prefix = (char*)malloc(prefix_len + 2);
        if (owned_prefix) {
            if (prefix_len) memcpy(owned_prefix, prefix, prefix_len);
            owned_prefix[prefix_len] = f.minus;
            owned_prefix[prefix_len + 1] = 0;
            prefix = owned_prefix;
            prefix_len++;
        }
    }
    double av = neg ? -value : value;
    if (use->multiplier != 1) av *= use->multiplier;
    char* body = format_body(use, av, &f);
    if (!body) {
        free(owned_prefix);
        pi_free(&pos);
        if (has_neg) pi_free(&negp);
        return NULL;
    }
    size_t bl = strlen(body);
    char* out = (char*)malloc(prefix_len + bl + use->suffix_len + 1);
    if (out) {
        size_t o = 0;
        if (prefix_len) {
            memcpy(out, prefix, prefix_len);
            o = prefix_len;
        }
        memcpy(out + o, body, bl);
        o += bl;
        if (use->suffix_len) {
            memcpy(out + o, use->suffix, use->suffix_len);
            o += use->suffix_len;
        }
        out[o] = 0;
    }
    free(body);
    free(owned_prefix);
    pi_free(&pos);
    if (has_neg) pi_free(&negp);
    return out;
}
