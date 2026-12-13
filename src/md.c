/* Markdown to rows. Handles what models actually write: headings, emphasis,
 * lists (nested, numbered, tasks), quotes, fenced code with light
 * highlighting, tables, rules, links, and LaTeX maths set as plain text with
 * raised and lowered parts. Everything is measured here once; drawing a page
 * later is only placing glyphs. */
#include "doc.h"

#include <ctype.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

enum { A_BOLD = 1, A_ITAL = 2, A_CODE = 4, A_STRIKE = 8, A_SUP = 16, A_SUB = 32, A_BRK = 64, A_UP = 128 };
#define QSTEP 30.0f

typedef struct { uint32_t off, len; uint16_t attr; int16_t link; } Span;
typedef struct { const char *s; int n; } Ln;
typedef struct { float x, w; } Box;

typedef struct {
    float x, w, size, lh;
    int gray, bold, align, keep, justify;
} Para;

typedef struct {
    Doc *d;
    const DocStyle *ds;
    Buf tb;                 /* the text of the spans being built */
    Span *sp;
    int nsp, csp, brk_next;
    int quote;
    float qx;
    char mk[16];            /* a list marker waiting for its first line */
    int mk_live, mk_box;
    float mk_x;
    int cell, cell_line;    /* laying out a table cell into the last row */
    float cell_y0;
    float gap_next;         /* overrides the next gap, when >= 0 */
    int ldepth;             /* lists inside lists */
} Ctx;

/* ===================================================================== */
/* Rows and segments                                                       */
/* ===================================================================== */

static Row *row_add(Ctx *c, int kind, float h)
{
    Doc *d = c->d;
    if (d->nrows == d->crows) {
        d->crows = d->crows ? d->crows * 2 : 32;
        d->rows = xrealloc(d->rows, sizeof(Row) * (size_t)d->crows);
    }
    Row *r = &d->rows[d->nrows++];
    memset(r, 0, sizeof *r);
    r->kind = (uint8_t)kind;
    r->h = h;
    r->quote = (uint8_t)c->quote;
    r->qx = c->qx;
    r->seg0 = d->nsegs;
    return r;
}

static void seg_add(Ctx *c, float x, float y, const Style *st, int gray, int flags, int link, const char *s, int len, float w)
{
    Doc *d = c->d;
    if (d->nsegs == d->csegs) {
        d->csegs = d->csegs ? d->csegs * 2 : 64;
        d->segs = xrealloc(d->segs, sizeof(Seg) * (size_t)d->csegs);
    }
    if (len > 65000) len = 65000;
    Seg *g = &d->segs[d->nsegs++];
    g->x = x; g->y = y; g->w = w;
    g->size = (float)st->size;
    g->font = (uint8_t)st->font;
    g->gray = (uint8_t)gray;
    g->flags = (uint8_t)(flags | (st->slant ? SG_SLANT : 0));
    g->link = (int16_t)link;
    g->off = (uint32_t)d->arena.n;
    g->len = (uint16_t)len;
    buf_add(&d->arena, s, (size_t)len);
    d->rows[d->nrows - 1].nseg++;
}

static void gap(Ctx *c, float h)
{
    Doc *d = c->d;
    if (c->gap_next >= 0) { h = c->gap_next; c->gap_next = -1; }
    if (!d->nrows || c->cell) return;
    Row *last = &d->rows[d->nrows - 1];
    if (last->kind == RK_GAP) { if (h > last->h) last->h = h; return; }
    row_add(c, RK_GAP, h);
}

static int link_add(Ctx *c, const char *url, size_t n)
{
    Doc *d = c->d;
    if (d->nlinks >= 500) return 0;
    d->links = xrealloc(d->links, sizeof(char *) * (size_t)(d->nlinks + 1));
    char *u = xmalloc(n + 1);
    memcpy(u, url, n);
    u[n] = 0;
    str_trim(u);
    d->links[d->nlinks++] = u;
    return d->nlinks;
}

/* ===================================================================== */
/* Spans and line breaking                                                 */
/* ===================================================================== */

static void push(Ctx *c, const char *s, size_t n, int attr, int link)
{
    if (!n) return;
    if (c->brk_next) attr |= A_BRK;
    Span *last = c->nsp ? &c->sp[c->nsp - 1] : NULL;
    int merge = last && !c->brk_next && (last->attr & ~A_BRK) == (attr & ~A_BRK) && last->link == link &&
                last->off + last->len == c->tb.n;
    uint32_t off = (uint32_t)c->tb.n;
    if (attr & A_CODE) buf_add(&c->tb, s, n);
    else {
        /* runs of spaces and line ends become one space */
        for (size_t i = 0; i < n; i++) {
            char ch = s[i] == '\n' || s[i] == '\t' || s[i] == '\r' ? ' ' : s[i];
            if (ch == ' ' && c->tb.n > off && c->tb.s[c->tb.n - 1] == ' ') continue;
            buf_add(&c->tb, &ch, 1);
        }
    }
    uint32_t len = (uint32_t)c->tb.n - off;
    if (!len) return;
    if (merge) { last->len += len; return; }
    if (c->nsp == c->csp) {
        c->csp = c->csp ? c->csp * 2 : 32;
        c->sp = xrealloc(c->sp, sizeof(Span) * (size_t)c->csp);
    }
    c->sp[c->nsp++] = (Span){ off, len, (uint16_t)attr, (int16_t)link };
    c->brk_next = 0;
}

static void pushs(Ctx *c, const char *s, int attr, int link) { push(c, s, strlen(s), attr, link); }

static void style_of(const Para *pa, const Span *sp, Style *st, float *rise, int *flags)
{
    int a = sp->attr;
    memset(st, 0, sizeof *st);
    st->size = pa->size;
    *rise = 0;
    *flags = 0;
    if (a & A_CODE) {
        st->font = (a & A_BOLD) || pa->bold ? F_MONO_BOLD : F_MONO;
        st->size *= 0.9;
        *flags |= SG_CHIP;
    } else fonts_reading((a & A_BOLD) || pa->bold, a & A_ITAL, &st->font, &st->slant);
    if (a & (A_SUP | A_SUB)) {
        st->size *= 0.68;
        *rise = a & A_SUP ? -0.36f * pa->size : 0.17f * pa->size;
    }
    if (a & A_STRIKE) *flags |= SG_STRIKE;
    if (sp->link) *flags |= SG_UNDER;
}

typedef struct { int sp; uint32_t off, len; float x, w; } LAtom;

static void emit_line_x(Ctx *c, const Para *pa, const LAtom *la, int n, float linew, int full)
{
    float shift = pa->align == CENTER ? (pa->w - linew) / 2 : pa->align == RIGHT ? pa->w - linew : 0;
    if (shift < 0) shift = 0;
    /* a full line of a justified paragraph: the slack goes into the gaps between words */
    int gaps = 0;
    float slack = pa->w - linew;
    if (full && pa->justify && pa->align == LEFT && !c->cell && n > 1 && slack > 0 && slack < pa->w * 0.22f)
        for (int i = 1; i < n; i++) gaps += la[i].x > la[i - 1].x + la[i - 1].w + 0.5f;
    float per = gaps ? slack / (float)gaps : 0, add = 0;
    float y0 = 0;
    if (c->cell) y0 = c->cell_y0 + (float)c->cell_line++ * pa->lh;
    else {
        Row *r = row_add(c, RK_TEXT, pa->lh);
        if (pa->keep) r->flags |= RF_KEEP;
    }
    float base = y0 + pa->lh / 2 + pa->size * 0.34f;
    if (c->mk_live && !c->cell) {
        Style ms = { F_INTER, pa->size, 0, 1, 0 };
        if (c->mk_box) {
            float bw = pa->size * 0.8f;
            seg_add(c, c->mk_x - bw, base, &ms, pa->gray, c->mk_box == 2 ? SG_BOX1 : SG_BOX0, 0, " ", 1, bw);
        } else {
            float mw = (float)text_wn(&ms, c->mk, -1);
            seg_add(c, c->mk_x - mw, base, &ms, pa->gray ? pa->gray : 0x33, 0, 0, c->mk, (int)strlen(c->mk), mw);
        }
        c->mk_live = 0;
    }
    for (int i = 0; i < n; i++) {
        int s = i;
        if (gaps && i && la[i].x > la[i - 1].x + la[i - 1].w + 0.5f) add += per;
        while (!gaps && i + 1 < n && la[i + 1].sp == la[s].sp && la[i + 1].off == la[i].off + la[i].len + 1) i++;
        const Span *sp = &c->sp[la[s].sp];
        Style st;
        float rise;
        int fl;
        style_of(pa, sp, &st, &rise, &fl);
        int len = (int)(la[i].off + la[i].len - la[s].off);
        seg_add(c, pa->x + shift + add + la[s].x, base + rise, &st, pa->gray, fl, sp->link, c->tb.s + la[s].off, len,
                la[i].x + la[i].w - la[s].x);
    }
}

static void emit_line(Ctx *c, const Para *pa, const LAtom *la, int n, float linew) { emit_line_x(c, pa, la, n, linew, 0); }

static uint32_t cp_end(const char *t, uint32_t i, uint32_t len)
{
    i++;
    while (i < len && ((unsigned char)t[i] & 0xC0) == 0x80) i++;
    return i;
}

/* Breaks the spans built so far into lines of pa->w and emits them. */
static void wrap(Ctx *c, const Para *pa)
{
    LAtom la[256];
    int n = 0, brk_at = 0, pending_space = 0, prev_cjk = 0;
    float x = 0;
    for (int si = 0; si < c->nsp; si++) {
        const Span *sp = &c->sp[si];
        Style st;
        float rise;
        int fl;
        style_of(pa, sp, &st, &rise, &fl);
        if (sp->attr & A_BRK) {
            emit_line(c, pa, la, n, x);
            n = 0; x = 0; brk_at = 0; pending_space = 0;
        }
        const char *t = c->tb.s + sp->off;
        uint32_t len = sp->len, i = 0;
        float spw = (float)text_wn(&st, " ", 1);
        while (i < len) {
            if (t[i] == ' ') { pending_space = 1; i++; continue; }
            uint32_t j = i;
            int cjk = 0;
            while (j < len && t[j] != ' ') {
                unsigned char ch = (unsigned char)t[j];
                if (ch >= 0xE3 && ch <= 0xED) {      /* CJK, kana, hangul: any character may end a line */
                    if (j > i) break;
                    j = MIN(j + 3, len);
                    cjk = 1;
                    break;
                }
                j++;
            }
            float w = (float)text_wn(&st, t + i, (int)(j - i));
            int can_break = pending_space || n == 0 || prev_cjk || cjk;
            float sw = pending_space && n ? spw : 0;
            if (x + sw + w > pa->w + 0.5f && n > 0) {
                if (can_break) {
                    emit_line_x(c, pa, la, n, x, 1);
                    n = 0; x = 0; sw = 0; brk_at = 0;
                } else if (brk_at > 0) {             /* the word began earlier on this line: take all of it down */
                    emit_line_x(c, pa, la, brk_at, la[brk_at - 1].x + la[brk_at - 1].w, 1);
                    float dx = la[brk_at].x;
                    memmove(la, la + brk_at, sizeof *la * (size_t)(n - brk_at));
                    n -= brk_at;
                    for (int k = 0; k < n; k++) la[k].x -= dx;
                    x -= dx;
                    brk_at = 0;
                }
            } else if (can_break) brk_at = n;
            if (can_break && n == 0) brk_at = 0;
            /* a word wider than the line is cut where it stops fitting */
            while (x + sw + w > pa->w + 0.5f && cp_end(t, i, j) < j) {
                float room = pa->w - x - sw;
                uint32_t best = i, k = i;
                while (k < j) {
                    uint32_t e = cp_end(t, k, j);
                    if (text_wn(&st, t + i, (int)(e - i)) > room) break;
                    best = k = e;
                }
                if (best == i) {
                    if (n) { emit_line(c, pa, la, n, x); n = 0; x = 0; sw = 0; brk_at = 0; continue; }
                    best = cp_end(t, i, j);
                }
                float pw = (float)text_wn(&st, t + i, (int)(best - i));
                la[n++] = (LAtom){ si, sp->off + i, best - i, x + sw, pw };
                emit_line(c, pa, la, n, x + sw + pw);
                n = 0; x = 0; sw = 0; brk_at = 0;
                i = best;
                w = (float)text_wn(&st, t + i, (int)(j - i));
            }
            if (n >= (int)ARRAY_LEN(la) - 1) { emit_line(c, pa, la, n, x); n = 0; x = 0; sw = 0; brk_at = 0; }
            la[n++] = (LAtom){ si, sp->off + i, j - i, x + sw, w };
            x += sw + w;
            pending_space = 0;
            prev_cjk = cjk;
            i = j;
        }
    }
    if (n) emit_line(c, pa, la, n, x);
    c->nsp = 0;
    c->tb.n = 0;
    c->brk_next = 0;
}

/* Widths of the spans built so far: all on one line, and the widest word. */
static void measure(Ctx *c, const Para *pa, float *natural, float *word)
{
    float nat = 0, mw = 0;
    for (int si = 0; si < c->nsp; si++) {
        const Span *sp = &c->sp[si];
        Style st;
        float rise;
        int fl;
        style_of(pa, sp, &st, &rise, &fl);
        const char *t = c->tb.s + sp->off;
        nat += (float)text_wn(&st, t, (int)sp->len);
        for (uint32_t i = 0; i < sp->len;) {
            while (i < sp->len && t[i] == ' ') i++;
            uint32_t j = i;
            while (j < sp->len && t[j] != ' ') j++;
            if (j > i) mw = MAX(mw, (float)text_wn(&st, t + i, (int)(j - i)));
            i = j;
        }
    }
    *natural = nat;
    *word = mw;
}

/* ===================================================================== */
/* Maths, as text                                                          */
/* ===================================================================== */

static const struct { const char *name, *out; } tex_syms[] = {
    { "alpha", "α" }, { "beta", "β" }, { "gamma", "γ" }, { "delta", "δ" }, { "epsilon", "ε" }, { "varepsilon", "ε" },
    { "zeta", "ζ" }, { "eta", "η" }, { "theta", "θ" }, { "vartheta", "ϑ" }, { "iota", "ι" }, { "kappa", "κ" },
    { "lambda", "λ" }, { "mu", "μ" }, { "nu", "ν" }, { "xi", "ξ" }, { "pi", "π" }, { "rho", "ρ" }, { "sigma", "σ" },
    { "tau", "τ" }, { "upsilon", "υ" }, { "phi", "φ" }, { "varphi", "φ" }, { "chi", "χ" }, { "psi", "ψ" }, { "omega", "ω" },
    { "Gamma", "Γ" }, { "Delta", "Δ" }, { "Theta", "Θ" }, { "Lambda", "Λ" }, { "Xi", "Ξ" }, { "Pi", "Π" }, { "Sigma", "Σ" },
    { "Phi", "Φ" }, { "Psi", "Ψ" }, { "Omega", "Ω" },
    { "times", " × " }, { "cdot", " · " }, { "div", " ÷ " }, { "pm", " ± " }, { "mp", " ∓ " }, { "ast", " * " },
    { "leq", " ≤ " }, { "le", " ≤ " }, { "geq", " ≥ " }, { "ge", " ≥ " }, { "neq", " ≠ " }, { "ne", " ≠ " },
    { "approx", " ≈ " }, { "equiv", " ≡ " }, { "sim", " ~ " }, { "simeq", " ≃ " }, { "cong", " ≅ " }, { "propto", " ∝ " },
    { "ll", " ≪ " }, { "gg", " ≫ " }, { "to", " → " }, { "rightarrow", " → " }, { "leftarrow", " ← " },
    { "Rightarrow", " ⇒ " }, { "Leftarrow", " ⇐ " }, { "leftrightarrow", " ↔ " }, { "Leftrightarrow", " ⇔ " },
    { "implies", " ⇒ " }, { "iff", " ⇔ " }, { "mapsto", " ↦ " }, { "longrightarrow", " → " }, { "uparrow", "↑" }, { "downarrow", "↓" },
    { "infty", "∞" }, { "partial", "∂" }, { "nabla", "∇" }, { "sum", "∑" }, { "prod", "∏" }, { "int", "∫" }, { "iint", "∫∫" },
    { "oint", "∮" }, { "in", " ∈ " }, { "notin", " ∉ " }, { "subset", " ⊂ " }, { "subseteq", " ⊆ " }, { "supset", " ⊃ " },
    { "cup", " ∪ " }, { "cap", " ∩ " }, { "emptyset", "∅" }, { "varnothing", "∅" }, { "forall", "∀" }, { "exists", "∃" },
    { "neg", "¬" }, { "lnot", "¬" }, { "land", " ∧ " }, { "wedge", " ∧ " }, { "lor", " ∨ " }, { "vee", " ∨ " },
    { "oplus", " ⊕ " }, { "otimes", " ⊗ " }, { "circ", " ∘ " }, { "bullet", " • " }, { "star", " ⋆ " }, { "dagger", "†" },
    { "ldots", "…" }, { "dots", "…" }, { "cdots", "⋯" }, { "vdots", "⋮" }, { "ddots", "⋱" },
    { "langle", "⟨" }, { "rangle", "⟩" }, { "lfloor", "⌊" }, { "rfloor", "⌋" }, { "lceil", "⌈" }, { "rceil", "⌉" },
    { "lVert", "‖" }, { "rVert", "‖" }, { "Vert", "‖" }, { "vert", "|" }, { "mid", " | " }, { "parallel", " ∥ " }, { "perp", " ⊥ " },
    { "angle", "∠" }, { "degree", "°" }, { "prime", "′" }, { "hbar", "ℏ" }, { "ell", "ℓ" }, { "Re", "ℜ" }, { "Im", "ℑ" },
    { "aleph", "ℵ" }, { "therefore", "∴" }, { "because", "∵" }, { "top", "⊤" }, { "bot", "⊥" }, { "setminus", " ∖ " },
    { "lbrace", "{" }, { "rbrace", "}" }, { "backslash", "\\" }, { "quad", "  " }, { "qquad", "    " },
    { "sin", "sin" }, { "cos", "cos" }, { "tan", "tan" }, { "cot", "cot" }, { "sec", "sec" }, { "csc", "csc" },
    { "arcsin", "arcsin" }, { "arccos", "arccos" }, { "arctan", "arctan" }, { "sinh", "sinh" }, { "cosh", "cosh" }, { "tanh", "tanh" },
    { "log", "log" }, { "ln", "ln" }, { "exp", "exp" }, { "lim", "lim" }, { "max", "max" }, { "min", "min" }, { "sup", "sup" },
    { "inf", "inf" }, { "det", "det" }, { "dim", "dim" }, { "gcd", "gcd" }, { "arg", "arg" }, { "deg", "deg" }, { "ker", "ker" },
    { "mod", " mod " }, { "bmod", " mod " }, { "pmod", " mod " }, { "Pr", "Pr" },
};

static const char *tex_sym(const char *name, size_t n)
{
    for (size_t i = 0; i < ARRAY_LEN(tex_syms); i++)
        if (strlen(tex_syms[i].name) == n && !memcmp(tex_syms[i].name, name, n)) return tex_syms[i].out;
    return NULL;
}

/* The group at s[*i]: {...} or one token. Returns its content. */
static Ln tex_group(const char *s, size_t n, size_t *i)
{
    while (*i < n && s[*i] == ' ') (*i)++;
    if (*i >= n) return (Ln){ s + n, 0 };
    if (s[*i] == '{') {
        size_t a = ++*i;
        int depth = 1;
        while (*i < n && depth) {
            if (s[*i] == '\\' && *i + 1 < n) { *i += 2; continue; }
            if (s[*i] == '{') depth++;
            else if (s[*i] == '}') depth--;
            (*i)++;
        }
        return (Ln){ s + a, (int)(*i - a - (depth ? 0 : 1)) };
    }
    size_t a = *i;
    if (s[*i] == '\\') {
        (*i)++;
        if (*i < n && isalpha((unsigned char)s[*i])) while (*i < n && isalpha((unsigned char)s[*i])) (*i)++;
        else if (*i < n) (*i)++;
    } else *i = cp_end(s, (uint32_t)*i, (uint32_t)n);
    return (Ln){ s + a, (int)(*i - a) };
}

static int tex_simple(Ln g)   /* one term: needs no brackets around it */
{
    if (g.n <= 2) return 1;
    for (int i = 0; i < g.n; i++) {
        if (strchr(" +-=<>,/", g.s[i])) return 0;
        if (g.s[i] == '\\' && (!strncmp(g.s + i, "\\frac", 5) || !strncmp(g.s + i, "\\cdot", 5) || !strncmp(g.s + i, "\\times", 6) || !strncmp(g.s + i, "\\pm", 3))) return 0;
    }
    return 1;
}

static void tex_emit(Ctx *c, const char *s, size_t n, int attr, int link)
{
    size_t i = 0;
    int script = attr & (A_SUP | A_SUB);
    while (i < n) {
        unsigned char ch = (unsigned char)s[i];
        if (ch == '\\') {
            size_t a = ++i;
            if (i >= n) break;
            if (!isalpha((unsigned char)s[i])) {
                char one = s[i++];
                if (one == '\\') c->brk_next = 1;
                else if (strchr(",;: !", one)) { if (one != '!') pushs(c, " ", attr, link); }
                else push(c, &one, 1, attr, link);
                continue;
            }
            while (i < n && isalpha((unsigned char)s[i])) i++;
            size_t ln = i - a;
            const char *nm = s + a;
#define IS(x) (ln == strlen(x) && !memcmp(nm, x, ln))
            const char *sym = tex_sym(nm, ln);
            if (sym) {
                if (script) { while (*sym == ' ') sym++; size_t l = strlen(sym); while (l && sym[l - 1] == ' ') l--; push(c, sym, l, attr, link); }
                else pushs(c, sym, attr, link);
            } else if (IS("frac") || IS("dfrac") || IS("tfrac") || IS("binom")) {
                Ln p = tex_group(s, n, &i), q = tex_group(s, n, &i);
                int sp = tex_simple(p), sq = tex_simple(q), binom = IS("binom");
                if (binom || !sp) pushs(c, "(", attr, link);
                tex_emit(c, p.s, (size_t)p.n, attr, link);
                if (!binom && !sp) pushs(c, ")", attr, link);
                pushs(c, binom ? " choose " : "/", attr, link);
                if (!binom && !sq) pushs(c, "(", attr, link);
                tex_emit(c, q.s, (size_t)q.n, attr, link);
                if (binom || !sq) pushs(c, ")", attr, link);
            } else if (IS("sqrt")) {
                while (i < n && s[i] == ' ') i++;
                if (i < n && s[i] == '[') {
                    size_t e = i;
                    while (e < n && s[e] != ']') e++;
                    tex_emit(c, s + i + 1, e - i - 1, attr | A_SUP, link);
                    i = e < n ? e + 1 : n;
                }
                Ln g = tex_group(s, n, &i);
                pushs(c, tex_simple(g) ? "√" : "√(", attr, link);
                tex_emit(c, g.s, (size_t)g.n, attr, link);
                if (!tex_simple(g)) pushs(c, ")", attr, link);
            } else if (IS("text") || IS("mathrm") || IS("textrm") || IS("operatorname") || IS("mathsf") || IS("texttt") || IS("mbox")) {
                Ln g = tex_group(s, n, &i);
                push(c, g.s, (size_t)g.n, attr | A_UP, link);
            } else if (IS("mathbf") || IS("textbf") || IS("boldsymbol") || IS("bm")) {
                Ln g = tex_group(s, n, &i);
                tex_emit(c, g.s, (size_t)g.n, attr | A_BOLD | A_UP, link);
            } else if (IS("mathit") || IS("textit") || IS("emph") || IS("mathcal") || IS("mathscr") || IS("mathfrak")) {
                Ln g = tex_group(s, n, &i);
                tex_emit(c, g.s, (size_t)g.n, attr, link);
            } else if (IS("mathbb")) {
                Ln g = tex_group(s, n, &i);
                static const char *const bb[][2] = { { "R", "ℝ" }, { "N", "ℕ" }, { "Z", "ℤ" }, { "Q", "ℚ" }, { "C", "ℂ" }, { "P", "ℙ" }, { "E", "𝔼" }, { "H", "ℍ" } };
                const char *o = NULL;
                for (size_t k = 0; k < ARRAY_LEN(bb); k++)
                    if (g.n == 1 && g.s[0] == bb[k][0][0]) o = bb[k][1];
                if (o) pushs(c, o, attr, link);
                else push(c, g.s, (size_t)g.n, attr | A_BOLD | A_UP, link);
            } else if (IS("hat") || IS("widehat") || IS("bar") || IS("overline") || IS("vec") || IS("tilde") || IS("widetilde") || IS("dot") || IS("ddot")) {
                Ln g = tex_group(s, n, &i);
                const char *mark = IS("hat") || IS("widehat") ? "\xCC\x82" : IS("bar") || IS("overline") ? "\xCC\x84"
                                 : IS("vec") ? "\xE2\x83\x97" : IS("dot") ? "\xCC\x87" : IS("ddot") ? "\xCC\x88" : "\xCC\x83";
                tex_emit(c, g.s, (size_t)g.n, attr, link);
                pushs(c, mark, attr, link);
            } else if (IS("left") || IS("right") || IS("big") || IS("Big") || IS("bigg") || IS("Bigg") || IS("bigl") || IS("bigr") ||
                       IS("Bigl") || IS("Bigr")) {
                if (i < n && s[i] == '.') i++;
            } else if (IS("begin") || IS("end")) {
                tex_group(s, n, &i);
            } else if (IS("displaystyle") || IS("textstyle") || IS("limits") || IS("nolimits") || IS("scriptstyle") || IS("rm") ||
                       IS("it") || IS("bf") || IS("nonumber") || IS("notag") || IS("hline") || IS("label") || IS("tag")) {
                if (IS("label") || IS("tag")) tex_group(s, n, &i);
            } else {
                push(c, nm - 1, ln + 1, attr | A_UP, link);
            }
#undef IS
        } else if (ch == '^' || ch == '_') {
            i++;
            Ln g = tex_group(s, n, &i);
            tex_emit(c, g.s, (size_t)g.n, (attr & ~(A_SUP | A_SUB)) | (ch == '^' ? A_SUP : A_SUB), link);
        } else if (ch == '{') {
            Ln g = tex_group(s, n, &i);
            tex_emit(c, g.s, (size_t)g.n, attr, link);
        } else if (ch == '}' || ch == '\n' || ch == '\r' || ch == '\t') {
            i++;
        } else if (ch == '&') {
            pushs(c, script ? " " : "   ", attr, link);
            i++;
        } else if (ch == '~') {
            pushs(c, " ", attr, link);
            i++;
        } else if (ch == ' ') {
            i++;
        } else if (isalpha(ch)) {
            size_t a = i;
            while (i < n && isalpha((unsigned char)s[i])) i++;
            push(c, s + a, i - a, attr & A_UP ? attr : attr | A_ITAL, link);
        } else if (strchr("=<>+", ch) && !script) {
            char b[4] = { ' ', (char)ch, ' ', 0 };
            pushs(c, b, attr, link);
            i++;
        } else if (ch == '-') {
            int binary = !script && c->tb.n && !strchr("(=<>+-,{[ ", c->tb.s[c->tb.n - 1]);
            pushs(c, binary ? " − " : "−", attr, link);
            i++;
        } else {
            size_t e = cp_end(s, (uint32_t)i, (uint32_t)n);
            push(c, s + i, e - i, attr, link);
            i = e;
        }
    }
}

/* A_UP only steers tex_emit: spans don't keep it. */
static void tex_inline(Ctx *c, const char *s, size_t n, int attr, int link)
{
    int from = c->nsp;
    tex_emit(c, s, n, attr & ~A_ITAL, link);
    for (int i = from; i < c->nsp; i++) c->sp[i].attr &= (uint16_t)~A_UP;
}

/* ===================================================================== */
/* Inline Markdown                                                         */
/* ===================================================================== */

static const char *find_run(const char *s, const char *end, char ch, int k)
{
    for (const char *p = s; p + k <= end; p++) {
        if (*p == '\\') { p++; continue; }
        if (*p != ch) continue;
        int r = 0;
        while (p + r < end && p[r] == ch) r++;
        if (r >= k && p > s && !isspace((unsigned char)p[-1])) return p;
        p += r - 1;
    }
    return NULL;
}

static int entity(const char *s, size_t n, char *out, size_t *used)
{
    static const struct { const char *e, *o; } ents[] = {
        { "&amp;", "&" }, { "&lt;", "<" }, { "&gt;", ">" }, { "&quot;", "\"" }, { "&apos;", "'" }, { "&nbsp;", " " },
        { "&mdash;", "—" }, { "&ndash;", "–" }, { "&hellip;", "…" }, { "&copy;", "©" }, { "&times;", "×" }, { "&rarr;", "→" },
    };
    for (size_t i = 0; i < ARRAY_LEN(ents); i++) {
        size_t l = strlen(ents[i].e);
        if (n >= l && !memcmp(s, ents[i].e, l)) { strcpy(out, ents[i].o); *used = l; return 1; }
    }
    if (n > 3 && s[1] == '#') {
        char *e;
        long cp = s[2] == 'x' || s[2] == 'X' ? strtol(s + 3, &e, 16) : strtol(s + 2, &e, 10);
        if (*e == ';' && cp > 0 && cp < 0x110000 && e - s < 10) {
            int o = 0;
            if (cp < 0x80) out[o++] = (char)cp;
            else if (cp < 0x800) { out[o++] = (char)(0xC0 | cp >> 6); out[o++] = (char)(0x80 | (cp & 63)); }
            else if (cp < 0x10000) { out[o++] = (char)(0xE0 | cp >> 12); out[o++] = (char)(0x80 | ((cp >> 6) & 63)); out[o++] = (char)(0x80 | (cp & 63)); }
            else { out[o++] = (char)(0xF0 | cp >> 18); out[o++] = (char)(0x80 | ((cp >> 12) & 63)); out[o++] = (char)(0x80 | ((cp >> 6) & 63)); out[o++] = (char)(0x80 | (cp & 63)); }
            out[o] = 0;
            *used = (size_t)(e - s) + 1;
            return 1;
        }
    }
    return 0;
}

static void inline_parse(Ctx *c, const char *s, size_t n, int attr, int link)
{
    size_t i = 0;
    const char *end = s + n;
    int streaming = c->ds->streaming;
    while (i < n) {
        size_t j = i;
        while (j < n && !strchr("\\`*_~[<!$&h\n", s[j])) j++;
        if (j > i) { push(c, s + i, j - i, attr, link); i = j; continue; }
        char ch = s[i];
        char prev = i ? s[i - 1] : ' ';
        switch (ch) {
        case '\\':
            if (i + 1 < n && s[i + 1] == '(') {
                const char *e = strstr(s + i + 2, "\\)");
                if (e && e < end) { tex_inline(c, s + i + 2, (size_t)(e - s) - i - 2, attr, link); i = (size_t)(e - s) + 2; break; }
            }
            if (i + 1 < n && s[i + 1] == '\n') { c->brk_next = 1; i += 2; break; }
            if (i + 1 < n && ispunct((unsigned char)s[i + 1])) { push(c, s + i + 1, 1, attr, link); i += 2; break; }
            push(c, "\\", 1, attr, link);
            i++;
            break;
        case '`': {
            int k = 0;
            while (i + (size_t)k < n && s[i + (size_t)k] == '`') k++;
            const char *p = s + i + k, *close = NULL;
            while (p < end) {
                const char *q = memchr(p, '`', (size_t)(end - p));
                if (!q) break;
                int r = 0;
                while (q + r < end && q[r] == '`') r++;
                if (r == k) { close = q; break; }
                p = q + r;
            }
            if (!close && streaming) close = end;
            if (!close) { push(c, s + i, (size_t)k, attr, link); i += (size_t)k; break; }
            const char *a = s + i + k, *b = close;
            if (b - a > 2 && *a == ' ' && b[-1] == ' ') { a++; b--; }
            /* a code span is one piece of text; its line ends are spaces */
            char *tmp = xmalloc((size_t)(b - a) + 1);
            for (const char *q = a; q < b; q++) tmp[q - a] = *q == '\n' ? ' ' : *q;
            push(c, tmp, (size_t)(b - a), attr | A_CODE, link);
            pushs(c, "", attr, link);
            free(tmp);
            i = (size_t)(close - s) + (close < end ? (size_t)k : 0);
            break;
        }
        case '*': case '_': {
            int k = 0;
            while (i + (size_t)k < n && s[i + (size_t)k] == ch) k++;
            char next = i + (size_t)k < n ? s[i + (size_t)k] : ' ';
            if (k > 3 || (ch == '_' && isalnum((unsigned char)prev) && isalnum((unsigned char)next))) {
                push(c, s + i, (size_t)k, attr, link);
                i += (size_t)k;
                break;
            }
            int bit = k == 1 ? A_ITAL : k == 2 ? A_BOLD : A_BOLD | A_ITAL;
            int can_open = !isspace((unsigned char)next), can_close = !isspace((unsigned char)prev);
            if (can_close && (attr & bit) == bit) attr &= ~bit;
            else if (can_open && !(attr & bit) && (streaming || find_run(s + i + k, end, ch, k))) attr |= bit;
            else if (can_close && k == 3 && (attr & (A_BOLD | A_ITAL))) attr &= ~(A_BOLD | A_ITAL);
            else push(c, s + i, (size_t)k, attr, link);
            i += (size_t)k;
            break;
        }
        case '~':
            if (i + 1 < n && s[i + 1] == '~') {
                if (attr & A_STRIKE) attr &= ~A_STRIKE;
                else if (streaming || find_run(s + i + 2, end, '~', 2)) attr |= A_STRIKE;
                else push(c, "~~", 2, attr, link);
                i += 2;
            } else { push(c, "~", 1, attr, link); i++; }
            break;
        case '!':
        case '[': {
            size_t a = i + (ch == '!');
            if (a >= n || s[a] != '[') { push(c, s + i, 1, attr, link); i++; break; }
            int depth = 0;
            size_t b = a;
            for (; b < n; b++) {
                if (s[b] == '\\') { b++; continue; }
                if (s[b] == '[') depth++;
                else if (s[b] == ']' && !--depth) break;
            }
            if (b >= n || b + 1 >= n || s[b + 1] != '(') { push(c, s + i, 1, attr, link); i++; break; }
            size_t u = b + 2, e = u;
            for (depth = 1; e < n; e++) {
                if (s[e] == '(') depth++;
                else if (s[e] == ')' && !--depth) break;
            }
            if (e >= n) { push(c, s + i, 1, attr, link); i++; break; }
            size_t ue = u;
            while (ue < e && s[ue] != ' ' && s[ue] != '"') ue++;   /* a title after the address is dropped */
            int li = link_add(c, s + u, ue - u);
            if (ch == '!') {
                pushs(c, "[picture: ", attr, li);
                push(c, s + a + 1, b - a - 1, attr, li);
                pushs(c, "]", attr, li);
            } else inline_parse(c, s + a + 1, b - a - 1, attr, li);
            pushs(c, "", attr, link);
            i = e + 1;
            break;
        }
        case '<': {
            const char *gt = memchr(s + i, '>', n - i);
            size_t tl = gt ? (size_t)(gt - (s + i)) + 1 : 0;
            if (tl > 8 && (!strncmp(s + i + 1, "http://", 7) || !strncmp(s + i + 1, "https://", 8)) && !memchr(s + i, ' ', tl)) {
                int li = link_add(c, s + i + 1, tl - 2);
                push(c, s + i + 1, tl - 2, attr, li);
                i += tl;
                break;
            }
            static const struct { const char *tag; int on, bit; } tags[] = {
                { "<br>", 2, 0 }, { "<br/>", 2, 0 }, { "<br />", 2, 0 },
                { "<sub>", 1, A_SUB }, { "</sub>", 0, A_SUB }, { "<sup>", 1, A_SUP }, { "</sup>", 0, A_SUP },
                { "<b>", 1, A_BOLD }, { "</b>", 0, A_BOLD }, { "<strong>", 1, A_BOLD }, { "</strong>", 0, A_BOLD },
                { "<i>", 1, A_ITAL }, { "</i>", 0, A_ITAL }, { "<em>", 1, A_ITAL }, { "</em>", 0, A_ITAL },
                { "<code>", 1, A_CODE }, { "</code>", 0, A_CODE }, { "<kbd>", 1, A_CODE }, { "</kbd>", 0, A_CODE },
                { "<s>", 1, A_STRIKE }, { "</s>", 0, A_STRIKE }, { "<del>", 1, A_STRIKE }, { "</del>", 0, A_STRIKE },
                { "<u>", 1, 0 }, { "</u>", 0, 0 }, { "<mark>", 1, A_BOLD }, { "</mark>", 0, A_BOLD },
            };
            int done = 0;
            for (size_t k = 0; k < ARRAY_LEN(tags) && !done; k++) {
                size_t l = strlen(tags[k].tag);
                if (n - i < l || strncasecmp(s + i, tags[k].tag, l)) continue;
                if (tags[k].on == 2) c->brk_next = 1;
                else if (tags[k].on) attr |= tags[k].bit;
                else attr &= ~tags[k].bit;
                i += l;
                done = 1;
            }
            if (!done) { push(c, "<", 1, attr, link); i++; }
            break;
        }
        case '$': {
            if (i + 1 < n && s[i + 1] == '$') {
                const char *e = strstr(s + i + 2, "$$");
                if (e && e < end) { tex_inline(c, s + i + 2, (size_t)(e - s) - i - 2, attr, link); i = (size_t)(e - s) + 2; break; }
            }
            const char *e = NULL;
            if (i + 1 < n && !isspace((unsigned char)s[i + 1]) && !isdigit((unsigned char)prev))
                for (const char *p = s + i + 1; p < end && *p != '\n' && p - (s + i) < 300; p++) {
                    if (*p == '\\') { p++; continue; }
                    if (*p == '$') { if (!isspace((unsigned char)p[-1]) && (p + 1 >= end || !isdigit((unsigned char)p[1]))) e = p; break; }
                }
            if (e && e > s + i + 1) { tex_inline(c, s + i + 1, (size_t)(e - s) - i - 1, attr, link); i = (size_t)(e - s) + 1; }
            else { push(c, "$", 1, attr, link); i++; }
            break;
        }
        case '&': {
            char out[8];
            size_t used;
            if (entity(s + i, n - i, out, &used)) { pushs(c, out, attr, link); i += used; }
            else { push(c, "&", 1, attr, link); i++; }
            break;
        }
        case 'h':
            if (!link && !isalnum((unsigned char)prev) && n - i > 10 && (!strncmp(s + i, "http://", 7) || !strncmp(s + i, "https://", 8))) {
                size_t e = i;
                while (e < n && !isspace((unsigned char)s[e]) && !strchr("<>\"`|", s[e]) && (unsigned char)s[e] < 0x80) e++;
                while (e > i && strchr(".,;:!?'*_)]}", s[e - 1])) {
                    if (s[e - 1] == ')' && memchr(s + i, '(', e - i)) break;
                    e--;
                }
                int li = link_add(c, s + i, e - i);
                push(c, s + i, e - i, attr, li);
                pushs(c, "", attr, link);
                i = e;
            } else { push(c, "h", 1, attr, link); i++; }
            break;
        case '\n':
            if (i >= 2 && s[i - 1] == ' ' && s[i - 2] == ' ') c->brk_next = 1;
            else push(c, " ", 1, attr, link);
            i++;
            break;
        }
    }
}

/* ===================================================================== */
/* Blocks                                                                  */
/* ===================================================================== */

static int ln_indent(Ln l)
{
    int k = 0;
    for (int i = 0; i < l.n; i++) {
        if (l.s[i] == ' ') k++;
        else if (l.s[i] == '\t') k += 4;
        else break;
    }
    return k;
}

static Ln ln_skip(Ln l)   /* without leading blanks */
{
    while (l.n && (*l.s == ' ' || *l.s == '\t')) { l.s++; l.n--; }
    return l;
}

static Ln ln_trim(Ln l)
{
    l = ln_skip(l);
    while (l.n && isspace((unsigned char)l.s[l.n - 1])) l.n--;
    return l;
}

static int ln_blank(Ln l) { return ln_trim(l).n == 0; }

static int fence(Ln l, char *fc, Ln *info)
{
    if (ln_indent(l) > 3) return 0;
    l = ln_skip(l);
    if (l.n < 3 || (l.s[0] != '`' && l.s[0] != '~')) return 0;
    int k = 0;
    while (k < l.n && l.s[k] == l.s[0]) k++;
    if (k < 3) return 0;
    Ln rest = ln_trim((Ln){ l.s + k, l.n - k });
    if (l.s[0] == '`' && memchr(rest.s, '`', (size_t)rest.n)) return 0;
    if (fc) *fc = l.s[0];
    if (info) *info = rest;
    return k;
}

static int is_hr(Ln l)
{
    l = ln_trim(l);
    if (l.n < 3 || !strchr("-*_", l.s[0])) return 0;
    int k = 0;
    for (int i = 0; i < l.n; i++) {
        if (l.s[i] == l.s[0]) k++;
        else if (l.s[i] != ' ') return 0;
    }
    return k >= 3;
}

static int heading(Ln l, Ln *text)
{
    if (ln_indent(l) > 3) return 0;
    l = ln_skip(l);
    int k = 0;
    while (k < l.n && l.s[k] == '#') k++;
    if (!k || k > 6 || (k < l.n && l.s[k] != ' ')) return 0;
    Ln t = ln_trim((Ln){ l.s + k, l.n - k });
    while (t.n && t.s[t.n - 1] == '#') t.n--;
    *text = ln_trim(t);
    return k;
}

typedef struct { int indent, content, ordered, task; char mark[12]; } Item;

static int list_item(Ln l, Item *it)
{
    int ind = ln_indent(l);
    Ln t = ln_skip(l);
    int k = 0;
    memset(it, 0, sizeof *it);
    if (t.n >= 2 && strchr("-*+", t.s[0]) && (t.s[1] == ' ' || t.s[1] == '\t')) k = 1;
    else if (t.n == 1 && strchr("-*+", t.s[0])) k = 1;
    else {
        while (k < t.n && k < 9 && isdigit((unsigned char)t.s[k])) k++;
        if (!k || k >= t.n || (t.s[k] != '.' && t.s[k] != ')') || (k + 1 < t.n && t.s[k + 1] != ' ')) return 0;
        snprintf(it->mark, sizeof it->mark, "%.*s.", k, t.s);
        k++;
        it->ordered = 1;
    }
    int sp = 0;
    while (k + sp < t.n && t.s[k + sp] == ' ' && sp < 4) sp++;
    if (k + sp >= t.n) sp = 1;
    it->indent = ind;
    it->content = (int)(t.s - l.s) + k + sp;
    Ln rest = { t.s + k + sp, t.n - k - sp };
    if (!it->ordered && rest.n >= 3 && rest.s[0] == '[' && rest.s[2] == ']' && strchr(" xX", rest.s[1]) && (rest.n == 3 || rest.s[3] == ' ')) {
        it->task = rest.s[1] == ' ' ? 1 : 2;
        it->content += rest.n == 3 ? 3 : 4;
    }
    if (it->content > l.n) it->content = l.n;
    return 1;
}

static int table_sep(Ln l)
{
    l = ln_trim(l);
    int dashes = 0, pipes = 0;
    for (int i = 0; i < l.n; i++) {
        if (l.s[i] == '-') dashes++;
        else if (l.s[i] == '|') pipes++;
        else if (l.s[i] != ':' && l.s[i] != ' ') return 0;
    }
    return dashes >= 1 && (pipes >= 1 || dashes >= 3) && memchr(l.s, '-', (size_t)l.n) != NULL && pipes >= 1;
}

static int math_open(Ln l)
{
    l = ln_trim(l);
    return l.n >= 2 && ((l.s[0] == '$' && l.s[1] == '$') || (l.s[0] == '\\' && l.s[1] == '['));
}

static void blocks(Ctx *c, Ln *ln, int n, Box b);

static void para_style(const Ctx *c, Box b, Para *pa)
{
    memset(pa, 0, sizeof *pa);
    pa->x = b.x;
    pa->w = b.w;
    pa->size = c->ds->size;
    pa->lh = roundf(pa->size * (c->ds->line > 0 ? c->ds->line : 1.5f));
    pa->gray = c->ds->gray;
}

/* ---- code ---- */

static int is_kw(const char *s, int n)
{
    static const char *const kw =
        " if else elif for while do return def class import from function const let var fn pub use struct enum impl match "
        "switch case break continue try catch except finally raise throw throws new static void int char float double bool "
        "boolean long short unsigned signed true false null None True False nil func package type interface async await yield "
        "lambda with as in not and or is then fi done esac export local default typedef sizeof namespace template public "
        "private protected extends implements override virtual final abstract trait where mut ref self this super val when "
        "foreach end begin module defer go select chan map range goto extern inline string echo "
        "SELECT FROM WHERE INSERT INTO VALUES UPDATE SET DELETE CREATE TABLE JOIN LEFT RIGHT INNER OUTER ON GROUP BY ORDER "
        "HAVING LIMIT AND OR NOT NULL AS DISTINCT UNION ";
    char pat[40];
    if (n < 2 || n > 30) return 0;
    snprintf(pat, sizeof pat, " %.*s ", n, s);
    return strstr(kw, pat) != NULL;
}

/* at[i]: 0 plain, 1 comment, 2 string, 3 keyword */
static void hl_line(const char *s, int n, uint8_t *at, int *in_block, int hash_c, int slash_c, int dash_c)
{
    int i = 0;
    memset(at, 0, (size_t)n);
    if (*in_block) {
        const char *e = n >= 2 ? strstr(s, "*/") : NULL;
        int stop = e && e < s + n ? (int)(e - s) + 2 : n;
        memset(at, 1, (size_t)stop);
        if (stop == n && !(e && e < s + n)) return;
        *in_block = 0;
        i = stop;
    }
    while (i < n) {
        unsigned char ch = (unsigned char)s[i];
        int sol = i == 0 || isspace((unsigned char)s[i - 1]);
        if ((slash_c && ch == '/' && i + 1 < n && s[i + 1] == '/' && (i == 0 || s[i - 1] != ':')) || (hash_c && ch == '#' && sol) ||
            (dash_c && ch == '-' && i + 1 < n && s[i + 1] == '-' && sol)) {
            memset(at + i, 1, (size_t)(n - i));
            return;
        }
        if (slash_c && ch == '/' && i + 1 < n && s[i + 1] == '*') {
            int j = i + 2;
            while (j + 1 < n && !(s[j] == '*' && s[j + 1] == '/')) j++;
            if (j + 1 >= n) { memset(at + i, 1, (size_t)(n - i)); *in_block = 1; return; }
            memset(at + i, 1, (size_t)(j + 2 - i));
            i = j + 2;
            continue;
        }
        if (ch == '"' || ch == '\'' || ch == '`') {
            int j = i + 1;
            while (j < n && s[j] != (char)ch) { if (s[j] == '\\') j++; j++; }
            if (j >= n) { if (ch == '\'') { i++; continue; } j = n - 1; }   /* a lone apostrophe isn't a string */
            memset(at + i, 2, (size_t)(j + 1 - i));
            i = j + 1;
            continue;
        }
        if (isalpha(ch) || ch == '_') {
            int j = i;
            while (j < n && (isalnum((unsigned char)s[j]) || s[j] == '_')) j++;
            if (is_kw(s + i, j - i) && (i == 0 || s[i - 1] != '.')) memset(at + i, 3, (size_t)(j - i));
            i = j;
            continue;
        }
        i++;
    }
}

static int lang_in(Ln lang, const char *set)
{
    char pat[40];
    if (!lang.n || lang.n > 30) return 0;
    snprintf(pat, sizeof pat, " %.*s ", lang.n, lang.s);
    for (char *p = pat; *p; p++) *p = (char)tolower((unsigned char)*p);
    return strstr(set, pat) != NULL;
}

static void code_block(Ctx *c, Box b, Ln *ln, int n, Ln lang)
{
    Style mono = { F_MONO, roundf(c->ds->size * (c->ds->code > 0 ? c->ds->code : 0.78f)), 0, 0, 0 };
    float lh = roundf((float)mono.size * 1.45f), padx = 24, pady = 18;
    float cw = (float)text_wn(&mono, "M", 1);
    int cols = MAX(8, (int)((b.w - 2 * padx) / cw));
    while (lang.n && !isalnum((unsigned char)lang.s[0])) { lang.s++; lang.n--; }
    for (int i = 0; i < lang.n; i++)
        if (isspace((unsigned char)lang.s[i]) || lang.s[i] == '{' || lang.s[i] == ',') { lang.n = i; break; }
    int plain = c->ds->code_plain || !lang.n || lang_in(lang, " text txt plain plaintext output console log markdown md csv ");
    int hash_c = lang_in(lang, " python py sh bash zsh shell ruby rb yaml yml toml r perl makefile dockerfile conf ini nginx elixir ");
    int dash_c = lang_in(lang, " sql lua haskell hs ada ");
    int slash_c = !hash_c && !dash_c && !lang_in(lang, " html xml css json ");
    if (c->mk_live) {    /* a list item that starts with code: the marker gets a line of its own */
        Para pa;
        para_style(c, b, &pa);
        emit_line(c, &pa, NULL, 0, 0);
    }
    gap(c, c->ds->size * 0.5f);
    int first = c->d->nrows, in_block = 0;
    char *exp = NULL;
    uint8_t *at = NULL;
    size_t cap = 0;
    for (int li = 0; li < MAX(n, 1); li++) {
        Ln l = li < n ? ln[li] : (Ln){ "", 0 };
        while (l.n && (l.s[l.n - 1] == '\r' || l.s[l.n - 1] == '\n')) l.n--;
        if ((size_t)l.n * 4 + 8 > cap) {
            cap = (size_t)l.n * 4 + 64;
            exp = xrealloc(exp, cap);
            at = xrealloc(at, cap);
        }
        int m = 0, col = 0;
        for (int i = 0; i < l.n; i++) {
            if (l.s[i] == '\t') { do { exp[m++] = ' '; col++; } while (col % 4); }
            else { exp[m++] = l.s[i]; if (((unsigned char)l.s[i] & 0xC0) != 0x80) col++; }
        }
        exp[m] = 0;
        if (plain) memset(at, 0, (size_t)m + 1);
        else hl_line(exp, m, at, &in_block, hash_c, slash_c, dash_c);
        int pos = 0;
        do {
            /* up to cols characters, ending at a space when one is near */
            int e = pos, k = 0, last_sp = -1;
            while (e < m && k < cols) {
                if (exp[e] == ' ' && k > cols * 2 / 3) last_sp = e;
                e = (int)cp_end(exp, (uint32_t)e, (uint32_t)m);
                k++;
            }
            if (e < m && last_sp > pos) e = last_sp + 1;
            Row *r = row_add(c, RK_CODE, lh);
            r->x0 = b.x;
            r->x1 = b.x + b.w;
            if (c->d->nrows - 1 == first && lang.n) {    /* the language, small, in the corner */
                Style ls = { F_INTER_SEMI, 21, 0.08, 0, 0 };
                char up[32];
                snprintf(up, sizeof up, "%.*s", MIN(lang.n, 24), lang.s);
                for (char *q = up; *q; q++) *q = (char)toupper((unsigned char)*q);
                float lw = (float)text_w(&ls, up);
                seg_add(c, b.x + b.w - padx - lw, -14, &ls, 0x66, 0, 0, up, (int)strlen(up), lw);
            }
            float x = b.x + padx, base = lh / 2 + (float)mono.size * 0.34f;
            for (int i = pos; i < e;) {
                int j = i;
                while (j < e && at[j] == at[i]) j++;
                int chars = 0;
                for (int q = i; q < j; q++) chars += ((unsigned char)exp[q] & 0xC0) != 0x80;
                Style st = mono;
                st.font = at[i] == 3 ? F_MONO_BOLD : F_MONO;
                st.slant = at[i] == 1;
                seg_add(c, x, base, &st, at[i] == 1 ? 0x66 : at[i] == 2 ? 0x44 : 0, 0, 0, exp + i, j - i, (float)chars * cw);
                x += (float)chars * cw;
                i = j;
            }
            pos = e;
        } while (pos < m);
    }
    free(exp);
    free(at);
    Doc *d = c->d;
    Row *fr = &d->rows[first], *lr = &d->rows[d->nrows - 1];
    float top = pady + (lang.n ? 30 : 0);
    fr->flags |= RF_FIRST;
    fr->h += top;
    for (int i = 0; i < fr->nseg; i++) d->segs[fr->seg0 + i].y += top;
    lr->flags |= RF_LAST;
    lr->h += pady;
    c->gap_next = c->ds->size * 0.5f;
}

/* ---- tables ---- */

static int split_cells(Ln l, Ln *out, int max)
{
    l = ln_trim(l);
    if (l.n && l.s[0] == '|') { l.s++; l.n--; }
    if (l.n && l.s[l.n - 1] == '|' && (l.n < 2 || l.s[l.n - 2] != '\\')) l.n--;
    int k = 0, a = 0, tick = 0;
    for (int i = 0; i <= l.n; i++) {
        if (i < l.n && l.s[i] == '`') tick = !tick;
        if (i < l.n && l.s[i] == '\\') { i++; continue; }
        if (i == l.n || (l.s[i] == '|' && !tick)) {
            if (k < max) out[k++] = ln_trim((Ln){ l.s + a, i - a });
            a = i + 1;
        }
    }
    return k;
}

#define MAXCOL 12
static void table(Ctx *c, Box b, Ln *ln, int n)
{
    Ln head[MAXCOL], sep[MAXCOL], cell[MAXCOL];
    int nc = split_cells(ln[0], head, MAXCOL), ns = split_cells(ln[1], sep, MAXCOL);
    if (nc < 1) return;
    int align[MAXCOL] = { 0 };
    for (int k = 0; k < nc && k < ns; k++) {
        int l = sep[k].n && sep[k].s[0] == ':', r = sep[k].n && sep[k].s[sep[k].n - 1] == ':';
        align[k] = l && r ? CENTER : r ? RIGHT : LEFT;
    }
    Para pa;
    para_style(c, b, &pa);
    float colgap = nc > 4 ? 22 : 30, padv = 13;
    pa.size = roundf(pa.size * (nc > 4 ? 0.78f : 0.86f));
    pa.lh = roundf(pa.size * 1.42f);
    float nat[MAXCOL] = { 0 }, minw[MAXCOL] = { 0 }, w[MAXCOL];
    for (int r = 0; r < n; r++) {
        if (r == 1) continue;
        int k = split_cells(ln[r], cell, MAXCOL);
        for (int q = 0; q < nc && q < k; q++) {
            float a, m;
            pa.bold = r == 0;
            inline_parse(c, cell[q].s, (size_t)cell[q].n, 0, 0);
            measure(c, &pa, &a, &m);
            c->nsp = 0;
            c->tb.n = 0;
            nat[q] = MAX(nat[q], a + 2);
            minw[q] = MAX(minw[q], m + 2);
        }
    }
    float avail = b.w - colgap * (float)(nc - 1), sn = 0, sm = 0;
    for (int q = 0; q < nc; q++) {
        minw[q] = MIN(minw[q], avail * 0.4f);
        nat[q] = MAX(nat[q], minw[q]);
        sn += nat[q];
        sm += minw[q];
    }
    for (int q = 0; q < nc; q++) {
        if (sn <= avail) w[q] = nat[q];
        else if (sm >= avail) w[q] = avail * minw[q] / sm;
        else w[q] = minw[q] + (nat[q] - minw[q]) * (avail - sm) / (sn - sm);
    }
    float total = colgap * (float)(nc - 1);
    for (int q = 0; q < nc; q++) total += w[q];
    gap(c, c->ds->size * 0.6f);
    for (int r = 0; r < n; r++) {
        if (r == 1) continue;
        int k = split_cells(ln[r], cell, MAXCOL);
        Row *row = row_add(c, RK_TROW, 0);
        int ri = c->d->nrows - 1, maxl = 1;
        float x = b.x;
        c->cell = 1;
        c->cell_y0 = padv;
        for (int q = 0; q < nc; q++) {
            if (q < k) {
                Para cp = pa;
                cp.x = x;
                cp.w = w[q];
                cp.align = align[q];
                cp.bold = r == 0;
                c->cell_line = 0;
                inline_parse(c, cell[q].s, (size_t)cell[q].n, 0, 0);
                wrap(c, &cp);
                maxl = MAX(maxl, c->cell_line);
            }
            x += w[q] + colgap;
        }
        c->cell = 0;
        row = &c->d->rows[ri];
        row->h = (float)maxl * pa.lh + 2 * padv;
        row->x0 = b.x;
        row->x1 = b.x + total;
        row->flags |= r == 0 ? RF_RULE_INK | RF_KEEP : r < n - 1 ? RF_RULE_LIGHT : 0;
    }
    c->gap_next = c->ds->size * 0.7f;
}

/* ---- everything else ---- */

static int starts_block(Ln l, int in_para)
{
    Ln t;
    Item it;
    if (fence(l, NULL, NULL) || heading(l, &t) || is_hr(l) || math_open(l)) return 1;
    if (ln_indent(l) <= 3 && ln_skip(l).n && ln_skip(l).s[0] == '>') return 1;
    if (list_item(l, &it)) return !in_para || !it.ordered || !strcmp(it.mark, "1.");
    return 0;
}

static void blocks(Ctx *c, Ln *ln, int n, Box b)
{
    float size = c->ds->size;
    int i = 0;
    while (i < n) {
        Ln l = ln[i], t;
        char fc;
        Ln info;
        int k;
        Item it;
        if (ln_blank(l)) { i++; continue; }
        if ((k = fence(l, &fc, &info))) {
            int j = i + 1;
            for (; j < n; j++) {
                char fc2;
                Ln info2;
                int k2 = fence(ln[j], &fc2, &info2);
                if (k2 >= k && fc2 == fc && !info2.n) break;
            }
            int ind = ln_indent(l);
            for (int q = i + 1; q < j; q++) {       /* code inside a list item sits indented: take that off */
                int cut = MIN(ind, ln_indent(ln[q]));
                ln[q].s += cut;
                ln[q].n -= cut;
            }
            code_block(c, b, ln + i + 1, j - i - 1, info);
            i = j + 1;
        } else if (math_open(l)) {
            Ln first = ln_trim(l);
            const char *close = first.s[0] == '$' ? "$$" : "\\]";
            Buf m = { 0 };
            int j = i;
            Ln cur = { first.s + 2, first.n - 2 };
            for (;;) {
                const char *e = NULL;
                for (int q = 0; q + 1 < cur.n; q++)
                    if (cur.s[q] == close[0] && cur.s[q + 1] == close[1]) { e = cur.s + q; break; }
                if (e) { buf_add(&m, cur.s, (size_t)(e - cur.s)); break; }
                buf_add(&m, cur.s, (size_t)cur.n);
                buf_adds(&m, " ");
                if (++j >= n) break;
                cur = ln[j];
            }
            Para pa;
            para_style(c, b, &pa);
            pa.align = CENTER;
            pa.size = roundf(size * 1.06f);
            pa.lh = roundf(pa.size * 1.7f);
            gap(c, size * 0.3f);
            tex_inline(c, m.s ? m.s : "", m.n, 0, 0);
            wrap(c, &pa);
            c->gap_next = size * 0.3f;
            buf_free(&m);
            i = j + 1;
        } else if ((k = heading(l, &t))) {
            Para pa;
            para_style(c, b, &pa);
            static const float mul[] = { 1.42f, 1.24f, 1.1f, 1.0f, 1.0f, 1.0f };
            pa.size = roundf(size * mul[k - 1]);
            pa.bold = 1;
            pa.lh = roundf(pa.size * 1.28f);
            pa.keep = 1;
            gap(c, size * (k <= 2 ? 1.0f : 0.8f));
            inline_parse(c, t.s, (size_t)t.n, 0, 0);
            wrap(c, &pa);
            c->gap_next = size * 0.3f;
            i++;
        } else if (is_hr(l)) {
            gap(c, size * 0.4f);
            Row *r = row_add(c, RK_RULE, roundf(size * 0.9f));
            r->x0 = b.x;
            r->x1 = b.x + b.w;
            i++;
        } else if (ln_indent(l) <= 3 && ln_skip(l).s[0] == '>') {
            int j = i;
            while (j < n && !ln_blank(ln[j]) && (ln_skip(ln[j]).s[0] == '>' || !starts_block(ln[j], 1))) j++;
            for (int q = i; q < j; q++) {
                Ln s = ln_skip(ln[q]);
                if (s.n && s.s[0] == '>') { s.s++; s.n--; if (s.n && s.s[0] == ' ') { s.s++; s.n--; } }
                ln[q] = s;
            }
            gap(c, size * 0.62f);
            float oqx = c->qx;
            if (!c->quote) c->qx = b.x;
            c->quote++;
            c->gap_next = 0;
            blocks(c, ln + i, j - i, (Box){ b.x + QSTEP, b.w - QSTEP });
            c->quote--;
            c->qx = oqx;
            c->gap_next = -1;
            i = j;
        } else if (list_item(l, &it)) {
            int base = it.indent, loose = 0;
            float step = roundf(size * (it.ordered ? 1.55f : 1.2f));
            gap(c, size * 0.5f);
            int firstitem = 1;
            while (i < n) {
                Item cur;
                if (ln_blank(ln[i])) {
                    /* a blank line stays in the list only if the list goes on after it */
                    int q = i;
                    while (q < n && ln_blank(ln[q])) q++;
                    Item nx;
                    if (q < n && list_item(ln[q], &nx) && nx.indent >= base && nx.indent < it.content && nx.ordered == it.ordered) { loose = 1; i = q; continue; }
                    break;
                }
                if (!list_item(ln[i], &cur) || cur.indent < base || cur.indent >= it.content || cur.ordered != it.ordered) break;
                int j = i + 1;
                while (j < n) {
                    if (ln_blank(ln[j])) {
                        int q = j;
                        while (q < n && ln_blank(ln[q])) q++;
                        if (q < n && ln_indent(ln[q]) >= cur.content) { j = q; continue; }
                        break;
                    }
                    Item nx;
                    int ind = ln_indent(ln[j]);
                    if (list_item(ln[j], &nx) && nx.indent < cur.content) break;
                    if (ind <= base && starts_block(ln[j], 1)) break;
                    j++;
                }
                ln[i].s += cur.content;
                ln[i].n -= cur.content;
                for (int q = i + 1; q < j; q++) {
                    int cut = 0, w = 0;
                    while (cut < ln[q].n && w < cur.content && (ln[q].s[cut] == ' ' || ln[q].s[cut] == '\t')) { w += ln[q].s[cut] == '\t' ? 4 : 1; cut++; }
                    ln[q].s += cut;
                    ln[q].n -= cut;
                }
                if (cur.ordered) COPY(c->mk, cur.mark);
                else COPY(c->mk, c->ldepth % 2 ? "–" : "•");
                c->mk_box = cur.task;
                c->mk_live = 1;
                c->mk_x = b.x + step - roundf(size * 0.38f);
                if (!firstitem) c->gap_next = size * (loose ? 0.5f : 0.2f);
                else c->gap_next = -1;
                c->ldepth++;
                blocks(c, ln + i, j - i, (Box){ b.x + step, b.w - step });
                c->ldepth--;
                c->mk_live = 0;
                firstitem = 0;
                i = j;
            }
            c->gap_next = size * 0.5f;
        } else if (i + 1 < n && memchr(l.s, '|', (size_t)l.n) && table_sep(ln[i + 1])) {
            int j = i + 2;
            while (j < n && !ln_blank(ln[j]) && memchr(ln[j].s, '|', (size_t)ln[j].n)) j++;
            table(c, b, ln + i, j - i);
            i = j;
        } else {
            int j = i + 1;
            while (j < n && !ln_blank(ln[j]) && !starts_block(ln[j], 1) &&
                   !(j + 1 < n && memchr(ln[j].s, '|', (size_t)ln[j].n) && table_sep(ln[j + 1]))) j++;
            Para pa;
            para_style(c, b, &pa);
            pa.justify = c->ds->justify;
            gap(c, size * 0.62f);
            Ln a = ln_skip(ln[i]);
            const char *e = ln[j - 1].s + ln[j - 1].n;
            inline_parse(c, a.s, (size_t)(e - a.s), 0, 0);
            if (!c->nsp && c->mk_live) emit_line(c, &pa, NULL, 0, 0);
            wrap(c, &pa);
            i = j;
        }
    }
}

static int split_lines(const char *src, Ln **out)
{
    int n = 0, cap = 64;
    Ln *v = xmalloc(sizeof(Ln) * (size_t)cap);
    const char *p = src;
    while (*p) {
        const char *e = strchr(p, '\n');
        size_t len = e ? (size_t)(e - p) : strlen(p);
        if (n == cap) { cap *= 2; v = xrealloc(v, sizeof(Ln) * (size_t)cap); }
        v[n++] = (Ln){ p, (int)len };
        p += len + (e ? 1 : 0);
    }
    *out = v;
    return n;
}

void doc_free(Doc *d)
{
    free(d->rows);
    free(d->segs);
    buf_free(&d->arena);
    for (int i = 0; i < d->nlinks; i++) free(d->links[i]);
    free(d->links);
    memset(d, 0, sizeof *d);
}

void doc_layout(Doc *d, const char *src, float width, const DocStyle *ds)
{
    doc_free(d);
    Ctx c = { .d = d, .ds = ds, .gap_next = -1 };
    Ln *ln;
    int n = split_lines(src ? src : "", &ln);
    Box b = { 0, width };
    if (ds->plain) {
        Para pa;
        para_style(&c, b, &pa);
        for (int i = 0; i < n; i++) {
            if (ln_blank(ln[i])) { gap(&c, ds->size * 0.6f); continue; }
            /* what someone typed: shown as typed, leading spaces and all */
            int lead = 0;
            while (lead < ln[i].n && ln[i].s[lead] == ' ') lead++;
            Para p2 = pa;
            float ind = MIN((float)lead * ds->size * 0.28f, width * 0.4f);
            p2.x += ind;
            p2.w -= ind;
            push(&c, ln[i].s + lead, (size_t)(ln[i].n - lead), 0, 0);
            wrap(&c, &p2);
        }
    } else blocks(&c, ln, n, b);
    /* a gap at the very end holds nothing apart */
    while (d->nrows && d->rows[d->nrows - 1].kind == RK_GAP) d->nrows--;
    free(ln);
    free(c.sp);
    buf_free(&c.tb);
}

float doc_row_right(const Doc *d, int row)
{
    const Row *r = &d->rows[row];
    float m = r->kind == RK_CODE || r->kind == RK_TROW || r->kind == RK_RULE ? r->x1 : 0;
    for (int i = 0; i < r->nseg; i++) m = MAX(m, d->segs[r->seg0 + i].x + d->segs[r->seg0 + i].w);
    return m;
}

void doc_draw_row(cairo_t *cr, const Doc *d, int ri, double x, double y, LinkHit hit)
{
    const Row *r = &d->rows[ri];
    for (int q = 0; q < r->quote; q++) {
        gray(cr, 0x99);
        cairo_rectangle(cr, x + r->qx + q * QSTEP, y, 5, r->h);
        cairo_fill(cr);
    }
    if (r->kind == RK_CODE) {
        double R = 16, top = r->flags & RF_FIRST ? 0 : 2 * R, bot = r->flags & RF_LAST ? 0 : 2 * R;
        cairo_save(cr);
        cairo_rectangle(cr, x + r->x0, y, r->x1 - r->x0, r->h);
        cairo_clip(cr);
        gray(cr, 0xee);
        rrect(cr, x + r->x0, y - top, r->x1 - r->x0, r->h + top + bot, R);
        cairo_fill(cr);
        cairo_restore(cr);
    } else if (r->kind == RK_RULE) {
        gray(cr, 0xbb);
        cairo_rectangle(cr, x + r->x0, y + floor(r->h / 2), r->x1 - r->x0, 2);
        cairo_fill(cr);
    } else if (r->kind == RK_TROW && (r->flags & (RF_RULE_INK | RF_RULE_LIGHT))) {
        gray(cr, r->flags & RF_RULE_INK ? 0 : 0xcc);
        cairo_rectangle(cr, x + r->x0, y + r->h - 2, r->x1 - r->x0, r->flags & RF_RULE_INK ? 3 : 2);
        cairo_fill(cr);
    }
    for (int i = 0; i < r->nseg; i++) {
        const Seg *g = &d->segs[r->seg0 + i];
        double gx = x + g->x, gy = y + g->y;
        if (g->flags & (SG_BOX0 | SG_BOX1)) {
            double s = g->size * 0.62, bx = gx, by = gy - s * 0.95;
            gray(cr, g->gray);
            cairo_set_line_width(cr, 2.5);
            rrect(cr, bx + 1.5, by, s, s, 5);
            cairo_stroke(cr);
            if (g->flags & SG_BOX1) {
                cairo_set_line_width(cr, 3.5);
                cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
                cairo_move_to(cr, bx + 1.5 + s * 0.22, by + s * 0.52);
                cairo_line_to(cr, bx + 1.5 + s * 0.43, by + s * 0.74);
                cairo_line_to(cr, bx + 1.5 + s * 0.8, by + s * 0.27);
                cairo_stroke(cr);
            }
            continue;
        }
        Style st = { g->font, g->size, 0, 0, g->flags & SG_SLANT ? 1 : 0 };
        if (g->font == F_INTER_SEMI && g->size == 21) st.tracking = 0.08;
        if (g->flags & SG_CHIP) {
            gray(cr, 0xee);
            rrect(cr, gx - 5, gy - g->size * 1.02, g->w + 10, g->size * 1.4, 8);
            cairo_fill(cr);
        }
        gray(cr, g->gray);
        text_n(cr, &st, gx, gy, d->arena.s + g->off, g->len);
        if (g->flags & SG_UNDER) {
            cairo_rectangle(cr, gx, gy + 5, g->w, 2);
            cairo_fill(cr);
        }
        if (g->flags & SG_STRIKE) {
            cairo_rectangle(cr, gx, gy - g->size * 0.3, g->w, 2);
            cairo_fill(cr);
        }
        if (g->link && hit && g->link <= d->nlinks) hit(gx, y, g->w, r->h, d->links[g->link - 1]);
    }
}
