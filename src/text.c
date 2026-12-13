/* Text: HarfBuzz shaping, FreeType glyphs through Cairo, and font fallback.
 *
 * Every font is shaped once at a fixed size and scaled, so one hb_font per
 * face lasts the whole run and widths can be remembered per word. A character
 * the asked-for font lacks comes from the next font that has it: Inter, the
 * monospace, Bengali, then whatever fonts the device itself carries. */
#include "gfx.h"
#include "common.h"

#include <cairo-ft.h>
#include <ft2build.h>
#include FT_FREETYPE_H
#include <hb.h>
#include <hb-ft.h>

#include <dirent.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#define F_MAX 120
#define SHAPE_PX 1024.0

static const char *font_files[F_COUNT] = {
    "Inter-Regular.ttf", "Inter-Medium.ttf", "Inter-SemiBold.ttf", "Inter-Bold.ttf",
    "JetBrainsMono-Regular.ttf", "JetBrainsMono-Bold.ttf", "NotoSansBengali-Regular.ttf", "NotoEmoji-Regular.ttf",
};
static FT_Library ftlib;
static FT_Face shape_faces[F_MAX];
static hb_font_t *hb_fonts[F_MAX];
static cairo_font_face_t *draw_faces[F_MAX];
static int nfonts = F_COUNT;
static char font_dir_[512];

static int load_face(int i, const char *path)
{
    FT_Face a, b;
    int e;
    if ((e = FT_New_Face(ftlib, path, 0, &a))) { logmsg("font %s: FreeType error 0x%x", path, e); return -1; }
    if ((e = FT_New_Face(ftlib, path, 0, &b))) { logmsg("font %s: FreeType error 0x%x (second face)", path, e); FT_Done_Face(a); return -1; }
    if ((e = FT_Set_Char_Size(a, 0, (FT_F26Dot6)(SHAPE_PX * 64), 72, 72))) { logmsg("font %s: size error 0x%x", path, e); FT_Done_Face(a); FT_Done_Face(b); return -1; }
    shape_faces[i] = a;
    hb_fonts[i] = hb_ft_font_create(a, NULL);
    draw_faces[i] = cairo_ft_font_face_create_for_ft_face(b, 0);
    return 0;
}

int fonts_load(const char *dir)
{
    if (FT_Init_FreeType(&ftlib)) return -1;
    snprintf(font_dir_, sizeof font_dir_, "%s", dir);
    for (int i = 0; i < F_COUNT; i++) {
        char path[640];
        snprintf(path, sizeof path, "%s/%s", dir, font_files[i]);
        if (!load_face(i, path)) continue;
        logmsg("cannot load font %s", path);
        if (i < F_MONO) return -1;
        if (i >= F_BN) continue;                         /* a script we then can't draw */
        int alt = i == F_MONO_BOLD ? F_MONO : F_INTER;   /* go without: the nearest face stands in */
        shape_faces[i] = shape_faces[alt];
        hb_fonts[i] = hb_fonts[alt];
        draw_faces[i] = draw_faces[alt];
    }
    return 0;
}

/* ---- fonts the device has, tried when ours lack a character ---- */

typedef struct { char *path; long size; } Cand;
static Cand cands[64];
static int ncands, cands_next, scanned;

static void scan_dir(const char *dir, int depth)
{
    DIR *d = opendir(dir);
    if (!d) return;
    struct dirent *e;
    while ((e = readdir(d)) && ncands < (int)ARRAY_LEN(cands)) {
        if (e->d_name[0] == '.') continue;
        char p[1024];
        snprintf(p, sizeof p, "%s/%s", dir, e->d_name);
        struct stat sb;
        if (stat(p, &sb)) continue;
        if (S_ISDIR(sb.st_mode)) { if (depth < 2) scan_dir(p, depth + 1); continue; }
        const char *x = strrchr(e->d_name, '.');
        if (!x || (strcasecmp(x, ".ttf") && strcasecmp(x, ".otf") && strcasecmp(x, ".ttc"))) continue;
        cands[ncands++] = (Cand){ xstrdup(p), (long)sb.st_size };
    }
    closedir(d);
}

static int cand_cmp(const void *a, const void *b)
{
    long x = ((const Cand *)a)->size, y = ((const Cand *)b)->size;
    return x < y ? 1 : x > y ? -1 : 0;   /* the biggest files cover the most */
}

static void scan_fallbacks(void)
{
    scanned = 1;
    char own[640];
    snprintf(own, sizeof own, "%s/fallback", font_dir_);
    scan_dir(own, 0);
    int mine = ncands;
#ifdef INK_HOST
    static const char *const sys[] = { "/System/Library/Fonts/Supplemental/Arial Unicode.ttf", "/System/Library/Fonts/Apple Symbols.ttf" };
    for (size_t i = 0; i < ARRAY_LEN(sys); i++) {
        struct stat sb;
        if (!stat(sys[i], &sb)) cands[ncands++] = (Cand){ xstrdup(sys[i]), (long)sb.st_size };
    }
#else
    scan_dir("/usr/java/lib/fonts", 0);
    scan_dir("/usr/share/fonts", 0);
    scan_dir("/mnt/us/fonts", 0);
#endif
    qsort(cands + mine, (size_t)(ncands - mine), sizeof cands[0], cand_cmp);   /* ours stay first */
}

static int has_glyph(int f, uint32_t cp) { return shape_faces[f] && FT_Get_Char_Index(shape_faces[f], cp) != 0; }

/* The font to draw cp with when `primary` was asked for; -1 if nothing has it. */
static int font_for(int primary, uint32_t cp)
{
    static struct { uint32_t cp; int16_t primary, font; } memo[1024];
    if ((cp < 0x180 && primary < F_BN) || (cp < 0x80 && primary >= F_COUNT)) return primary;
    if (cp >= 0x1F000 && has_glyph(F_EMOJI, cp)) return F_EMOJI;
    unsigned slot = (cp * 2654435761u + (unsigned)primary * 40503u) >> 22;
    if (memo[slot].cp == cp && memo[slot].primary == primary && cp) return memo[slot].font;
    int f = -1;
    static const int chain[] = { F_INTER, F_MONO, F_BN, F_EMOJI };
    if (has_glyph(primary, cp)) f = primary;
    for (size_t i = 0; f < 0 && i < ARRAY_LEN(chain); i++)
        if (has_glyph(chain[i], cp)) f = chain[i];
    for (int i = F_COUNT; f < 0 && i < nfonts; i++)
        if (has_glyph(i, cp)) f = i;
    if (f < 0) {
        if (!scanned) scan_fallbacks();
        while (f < 0 && cands_next < ncands && nfonts < F_MAX) {
            if (!load_face(nfonts, cands[cands_next++].path)) {
                logmsg("fallback font %s", cands[cands_next - 1].path);
                if (has_glyph(nfonts, cp)) f = nfonts;
                nfonts++;
            }
        }
    }
    memo[slot].cp = cp; memo[slot].primary = (int16_t)primary; memo[slot].font = (int16_t)f;
    return f;
}

static int is_emoji(uint32_t cp)
{
    return (cp >= 0x1F000 && cp <= 0x1FAFF) || (cp >= 0x2600 && cp <= 0x27BF) || (cp >= 0x2B00 && cp <= 0x2BFF) ||
           cp == 0x20E3 || (cp >= 0xE0020 && cp <= 0xE007F) || (cp >= 0x2300 && cp <= 0x23FF);
}

static uint32_t utf8_next(const char *s, int len, int *i)
{
    unsigned char c = (unsigned char)s[*i];
    int n = c < 0x80 ? 1 : (c & 0xE0) == 0xC0 ? 2 : (c & 0xF0) == 0xE0 ? 3 : (c & 0xF8) == 0xF0 ? 4 : 1;
    if (*i + n > len) n = 1;
    uint32_t cp = n == 1 ? c : c & (0xFF >> (n + 1));
    for (int k = 1; k < n; k++) {
        unsigned char d = (unsigned char)s[*i + k];
        if ((d & 0xC0) != 0x80) { n = k; cp = 0xFFFD; break; }
        cp = cp << 6 | (d & 0x3F);
    }
    *i += n;
    return cp;
}

/* ---- reading fonts: families found on the Kindle ---- */

typedef struct { char name[80]; char *file[4]; int slot[4]; } Family;   /* regular, bold, italic, bold italic */
static Family *fams;
static int nfams, fams_scanned;
static const char **fam_names;
static int read_font[4] = { F_INTER, F_INTER_SEMI, -1, -1 };
static void wcache_flush(void);

static void fam_scan_dir(const char *dir, int depth)
{
    DIR *d = opendir(dir);
    if (!d) return;
    struct dirent *e;
    while ((e = readdir(d))) {
        if (e->d_name[0] == '.') continue;
        char p[1024];
        snprintf(p, sizeof p, "%s/%s", dir, e->d_name);
        struct stat sb;
        if (stat(p, &sb)) continue;
        if (S_ISDIR(sb.st_mode)) { if (depth < 2) fam_scan_dir(p, depth + 1); continue; }
        const char *x = strrchr(e->d_name, '.');
        if (!x || (strcasecmp(x, ".ttf") && strcasecmp(x, ".otf"))) continue;
        FT_Face f;
        if (FT_New_Face(ftlib, p, 0, &f)) continue;
        const char *fam = f->family_name, *sty = f->style_name ? f->style_name : "";
        int bold = (f->style_flags & FT_STYLE_FLAG_BOLD) != 0, ital = (f->style_flags & FT_STYLE_FLAG_ITALIC) != 0;
        /* only the four everyday styles, with Latin letters, are a reading font */
        int plain = !strcasecmp(sty, "Regular") || !strcasecmp(sty, "Bold") || !strcasecmp(sty, "Italic") || !strcasecmp(sty, "Bold Italic") ||
                    !strcasecmp(sty, "Roman") || !strcasecmp(sty, "Book") || !strcasecmp(sty, "Oblique") || !strcasecmp(sty, "Bold Oblique") || !*sty;
        if (fam && *fam && plain && FT_Get_Char_Index(f, 'a') && FT_Get_Char_Index(f, 'Q') && strcasecmp(fam, "Inter")) {
            int k = -1;
            for (int i = 0; i < nfams; i++)
                if (!strcasecmp(fams[i].name, fam)) k = i;
            if (k < 0 && nfams < 60) {
                fams = xrealloc(fams, sizeof(Family) * (size_t)(nfams + 1));
                k = nfams++;
                memset(&fams[k], 0, sizeof fams[k]);
                snprintf(fams[k].name, sizeof fams[k].name, "%s", fam);
            }
            int which = bold * 1 + ital * 2;
            if (k >= 0 && !fams[k].file[which]) fams[k].file[which] = xstrdup(p);
        }
        FT_Done_Face(f);
    }
    closedir(d);
}

static int fam_cmp(const void *a, const void *b) { return strcasecmp(((const Family *)a)->name, ((const Family *)b)->name); }

static void fam_scan(void)
{
    fams_scanned = 1;
    char own[640];
    snprintf(own, sizeof own, "%s/reading", font_dir_);
    fam_scan_dir(own, 0);
#ifdef INK_HOST
    fam_scan_dir("/System/Library/Fonts/Supplemental", 2);
#else
    fam_scan_dir("/usr/java/lib/fonts", 0);
    fam_scan_dir("/usr/share/fonts", 0);
    fam_scan_dir("/mnt/us/fonts", 0);
#endif
    int k = 0;
    for (int i = 0; i < nfams; i++)
        if (fams[i].file[0]) fams[k++] = fams[i];      /* a family needs its regular */
    nfams = k;
    if (nfams) qsort(fams, (size_t)nfams, sizeof *fams, fam_cmp);
    fam_names = xcalloc((size_t)nfams + 2, sizeof(char *));
    fam_names[0] = "Inter";
    for (int i = 0; i < nfams; i++) fam_names[i + 1] = fams[i].name;
}

int fonts_families(const char *const **names)
{
    if (!fams_scanned) fam_scan();
    *names = fam_names;
    return nfams + 1;
}

void fonts_set_reading(const char *family)
{
    int want[4] = { F_INTER, F_INTER_SEMI, -1, -1 };
    if (family && *family && strcasecmp(family, "Inter")) {
        if (!fams_scanned) fam_scan();
        for (int i = 0; i < nfams; i++) {
            if (strcasecmp(fams[i].name, family)) continue;
            for (int w = 0; w < 4; w++) {
                if (!fams[i].file[w]) { fams[i].slot[w] = -1; continue; }
                if (!fams[i].slot[w]) {     /* loaded once and kept: Cairo may still hold the face */
                    if (nfonts < F_MAX && !load_face(nfonts, fams[i].file[w])) fams[i].slot[w] = nfonts++;
                    else fams[i].slot[w] = -1;
                }
            }
            if (fams[i].slot[0] > 0) {
                want[0] = fams[i].slot[0];
                want[1] = fams[i].slot[1] > 0 ? fams[i].slot[1] : fams[i].slot[0];
                want[2] = fams[i].slot[2] > 0 ? fams[i].slot[2] : -1;
                want[3] = fams[i].slot[3] > 0 ? fams[i].slot[3] : -1;
            }
        }
    }
    memcpy(read_font, want, sizeof want);
    wcache_flush();
}

void fonts_reading(int bold, int italic, int *font, int *slant)
{
    int f = read_font[(bold != 0) + (italic != 0) * 2];
    *slant = 0;
    if (f < 0) { f = read_font[bold != 0]; *slant = 1; }   /* no italic in the family: lean the upright */
    *font = f;
}

/* ---- shaping ---- */

#define MAXSUB 6
typedef struct { int font; cairo_glyph_t *g; unsigned n; } Sub;
typedef struct { Sub sub[MAXSUB]; int nsub; double width; } Run;

static void run_free(Run *r)
{
    for (int i = 0; i < r->nsub; i++) free(r->sub[i].g);
    r->nsub = 0;
}

static void shape_sub(Run *run, const Style *st, int font, const char *s, int len, double *pen)
{
    if (len <= 0 || run->nsub >= MAXSUB) return;
    hb_buffer_t *buf = hb_buffer_create();
    hb_buffer_add_utf8(buf, s, len, 0, len);
    hb_buffer_guess_segment_properties(buf);
    hb_feature_t feats[2];
    unsigned nf = 0;
    hb_feature_from_string("kern", -1, &feats[nf++]);
    if (st->tabular) hb_feature_from_string("tnum", -1, &feats[nf++]);
    hb_shape(hb_fonts[font], buf, feats, nf);
    unsigned n;
    hb_glyph_info_t *info = hb_buffer_get_glyph_infos(buf, &n);
    hb_glyph_position_t *pos = hb_buffer_get_glyph_positions(buf, &n);
    Sub *sub = &run->sub[run->nsub++];
    sub->font = font;
    sub->n = n;
    sub->g = xmalloc(sizeof(cairo_glyph_t) * (n ? n : 1));
    double k = st->size / SHAPE_PX / 64.0, track = st->tracking * st->size;
    for (unsigned i = 0; i < n; i++) {
        sub->g[i].index = info[i].codepoint;
        sub->g[i].x = *pen + pos[i].x_offset * k;
        sub->g[i].y = -pos[i].y_offset * k;
        *pen += pos[i].x_advance * k + track;
    }
    hb_buffer_destroy(buf);
}

static Run shape(const Style *st, const char *s, int len)
{
    Run run = { .nsub = 0 };
    if (len < 0) len = (int)strlen(s);
    double pen = 0;
    int plain = 1;
    for (int i = 0; i < len; i++)
        if ((unsigned char)s[i] >= 0x80) { plain = 0; break; }
    if (plain && st->font != F_BN && st->font != F_EMOJI) {
        shape_sub(&run, st, st->font, s, len, &pen);
    } else {
        /* split where the font has to change; emoji nothing can draw are left out */
        char *tmp = xmalloc((size_t)len + 1);
        int o = 0, start = 0, cur = -1, i = 0;
        while (i < len) {
            int at = i;
            uint32_t cp = utf8_next(s, len, &i);
            int f;
            if (cp == 0xFE0F && cur != F_EMOJI) continue;
            if (cp <= 0x20 || cp == 0x200C || cp == 0x200D || (cp >= 0x300 && cp <= 0x36F)) f = cur < 0 ? st->font : cur;
            else {
                f = font_for(st->font, cp);
                if (f < 0) { if (is_emoji(cp)) continue; f = st->font; }
            }
            if (f != cur && cur >= 0 && run.nsub < MAXSUB - 1) {
                shape_sub(&run, st, cur, tmp + start, o - start, &pen);
                start = o;
            }
            if (cur < 0 || run.nsub < MAXSUB - 1 || f == cur) cur = f;
            memcpy(tmp + o, s + at, (size_t)(i - at));
            o += i - at;
        }
        if (cur >= 0) shape_sub(&run, st, cur, tmp + start, o - start, &pen);
        free(tmp);
    }
    run.width = pen - (pen > 0 ? st->tracking * st->size : 0);
    return run;
}

static void draw_run(cairo_t *cr, const Style *st, Run *run, double x, double y)
{
    for (int k = 0; k < run->nsub; k++) {
        Sub *sub = &run->sub[k];
        if (!sub->n) continue;
        for (unsigned i = 0; i < sub->n; i++) { sub->g[i].x += x; sub->g[i].y += y; }
        cairo_set_font_face(cr, draw_faces[sub->font]);
        if (st->slant) {
            cairo_matrix_t m;
            cairo_matrix_init(&m, st->size, 0, -0.2 * st->size, st->size, 0, 0);
            cairo_set_font_matrix(cr, &m);
        } else cairo_set_font_size(cr, st->size);
        cairo_show_glyphs(cr, sub->g, (int)sub->n);
    }
}

/* ---- widths, remembered ---- */

#define WCACHE 16384
static struct { uint64_t key; float w; } wcache[WCACHE];
static void wcache_flush(void) { memset(wcache, 0, sizeof wcache); }

double text_wn(const Style *st, const char *s, int len)
{
    if (len < 0) len = (int)strlen(s);
    if (!len) return 0;
    int cache = len <= 64 && st->tracking == 0;
    uint64_t h = 1469598103934665603ull;
    unsigned slot = 0;
    if (cache) {
        h = (h ^ (unsigned)(st->font * 2 + (st->tabular != 0))) * 1099511628211ull;
        h = (h ^ 0x9e) * 1099511628211ull;
        for (int i = 0; i < len; i++) h = (h ^ (unsigned char)s[i]) * 1099511628211ull;
        if (!h) h = 1;
        slot = (unsigned)(h >> 20) & (WCACHE - 1);
        if (wcache[slot].key == h) return wcache[slot].w * st->size;
    }
    Run r = shape(st, s, len);
    double w = r.width;
    run_free(&r);
    if (cache) { wcache[slot].key = h; wcache[slot].w = (float)(w / st->size); }
    return w;
}

double text_w(const Style *st, const char *s) { return text_wn(st, s ? s : "", -1); }

double text_n(cairo_t *cr, const Style *st, double x, double y, const char *s, int len)
{
    Run r = shape(st, s, len);
    draw_run(cr, st, &r, x, y);
    double w = r.width;
    run_free(&r);
    return w;
}

double text(cairo_t *cr, const Style *st, double x, double y, enum Align a, double maxw, const char *s)
{
    if (!s) s = "";
    Run r = shape(st, s, -1);
    if (maxw > 0 && r.width > maxw) {
        /* Cut back codepoint by codepoint until "text…" fits. */
        int len = (int)strlen(s);
        char *tmp = xmalloc((size_t)len + 4);
        while (len > 0) {
            len = utf8_prev(s, len);
            while (len > 0 && s[len - 1] == ' ') len--;
            memcpy(tmp, s, (size_t)len);
            memcpy(tmp + len, "\xe2\x80\xa6", 4);
            run_free(&r);
            r = shape(st, tmp, -1);
            if (r.width <= maxw) break;
        }
        free(tmp);
    }
    if (a == CENTER) x -= r.width / 2;
    else if (a == RIGHT) x -= r.width;
    draw_run(cr, st, &r, x, y);
    double w = r.width;
    run_free(&r);
    return w;
}

int text_wrap(cairo_t *cr, const Style *st, double x, double y, double maxw, double lh,
              int maxlines, enum Align a, const char *s)
{
    int lines = 0;
    const char *p = s;
    while (*p && lines < maxlines) {
        while (*p == ' ') p++;
        if (*p == '\n') { p++; if (lines) { lines++; } continue; }
        int best = 0, i = 0, len = (int)strcspn(p, "\n");
        while (i <= len) {
            if (p[i] == ' ' || i == len) {
                double w = text_wn(st, p, i);
                if (w <= maxw || best == 0) best = i;
                if (w > maxw) break;
            }
            if (i == len) break;
            i++;
        }
        if (best == 0) best = len;
        char *line = xmalloc((size_t)best + 1);
        memcpy(line, p, (size_t)best);
        line[best] = 0;
        int last = (lines == maxlines - 1) && p[best];
        if (cr) text(cr, st, x, y + lines * lh, a, maxw, last ? p : line);
        free(line);
        p += best;
        if (*p == '\n') p++;
        lines++;
    }
    return lines;
}
