/* The screen: a paged conversation, a message box with its keyboard, and the
 * lists around them (conversations, models, providers, settings).
 *
 * E-ink rules kept throughout: pages, never scrolling; black on white with a
 * few grays; nothing moves by itself except the answer being written, which
 * refreshes a couple of times a second without flashing. */
#include "ai.h"
#include "common.h"
#include "doc.h"
#include "gfx.h"
#include "input.h"
#include "net.h"
#include "qr.h"
#include "store.h"
#include "web.h"
#include "cJSON.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <poll.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

static int padx_ = 64, sb_ = 0;
#define PADX padx_
#define CW (W - 2 * PADX)
#define SB sb_                 /* the clock and battery strip, when shown */
#define TOPH (132 + SB)
#define BOTH 150

static const Style T_TITLE = { F_INTER_SEMI, 44, -0.01, 0, 0 };
static const Style T_ROW = { F_INTER_MED, 34, 0, 0, 0 };
static const Style T_SUB = { F_INTER, 26, 0, 0, 0 };
static const Style T_VAL = { F_INTER, 30, 0, 0, 0 };
static const Style T_BTN = { F_INTER_SEMI, 30, 0, 0, 0 };
static const Style T_CAP = { F_INTER_SEMI, 22, 0.1, 0, 0 };
static const Style T_SMALL = { F_INTER, 24, 0, 0, 0 };

/* ===================================================================== */
/* Views, actions, hits                                                    */
/* ===================================================================== */

enum View { V_CHAT, V_COMPOSE, V_HOME, V_MODELS, V_MODEL_LIST, V_PROVIDERS, V_PROVIDER, V_SETTINGS, V_SETUP, V_INPUT,
            V_ATTACH, V_CLIPS, V_LINK, V_SECTION, V_FONTS, V_STYLES };
typedef struct { int v, page, arg; } Screen;
static Screen stack[16];
static int sp_;
#define TOP stack[sp_]

#define ACTIONS(X) \
    X(NONE) X(BACK) X(HOME) X(NEW) X(COMPOSE) X(SEND) X(STOP) X(PREV) X(NEXT) X(MODELS) X(KEY) X(KB_ALT) X(CARET) \
    X(THINK) X(WEB) X(ATTACH) X(ATT_REMOVE) X(MSG) X(THINK_SHOW) X(LINK) X(SOURCE) X(RETRY) X(MORE) X(SHEET) X(SHEET_CLOSE) \
    X(CHAT_OPEN) X(CHAT_MENU) X(CHAT_OPTS) X(SETTINGS) X(PROVIDERS) X(PROVIDER) X(SETUP) X(QUIT) X(SET_ROW) X(PROV_ROW) \
    X(MODELS_PROV) X(MODEL_PICK) X(MODEL_FAV) X(FAV_PICK) X(MODEL_TYPE) X(MODEL_REFRESH) X(MODEL_FIND) X(SUGGEST) \
    X(FILE_PICK) X(CLIPS) X(CLIP_PICK) X(WIFI_ON) X(INPUT_SHOW) X(STYLE) X(SECTION) X(FONT_PICK) X(STYLE_PICK) X(STYLE_NEW) X(SET_PAGE)
#define X(n) A_##n,
enum Act { ACTIONS(X) A_COUNT };
#undef X
#define X(n) #n,
static const char *const act_names[] = { ACTIONS(X) };
#undef X

typedef struct { Rect r; int act, arg, fb; const char *s; } Hit;
static Hit hits[240];
static int nhits;

static Hit *hit(double x, double y, double w, double h, int act, int arg, int fb)
{
    if (nhits >= (int)ARRAY_LEN(hits)) return &hits[nhits - 1];
    hits[nhits] = (Hit){ { (int)x, (int)y, (int)w, (int)h }, act, arg, fb, NULL };
    return &hits[nhits++];
}

static Hit *hit_at(int x, int y)
{
    for (int i = nhits - 1; i >= 0; i--) {
        Rect r = hits[i].r;
        if (x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h) return &hits[i];
    }
    return NULL;
}

/* ===================================================================== */
/* State                                                                   */
/* ===================================================================== */

static Chat *C;                 /* the conversation on screen */
static Gen G, GT;               /* the answer being written; a title being made */
static char title_for_[24];     /* which conversation GT is naming */
static int wake_r = -1, wake_w = -1;
static int quit_, quit_code_;
static int dirty_;
static enum Present dirty_kind_;
static char toast_[200];
static double toast_until_;
static double last_input_;

static void redraw(enum Present k)
{
    /* the strongest refresh asked for wins */
    static const int rank[] = { [P_FAST] = 0, [P_UPDATE] = 1, [P_NAV] = 2, [P_FLASH] = 3 };
    if (!dirty_ || rank[k] > rank[dirty_kind_]) dirty_kind_ = k;
    dirty_ = 1;
}

static void toast(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void toast(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(toast_, sizeof toast_, fmt, ap);
    va_end(ap);
    toast_until_ = now_ms() + 5000;
    redraw(P_UPDATE);
}

static void push_view(int v, int arg)
{
    if (sp_ + 1 < (int)ARRAY_LEN(stack)) stack[++sp_] = (Screen){ v, 0, arg };
    redraw(P_NAV);
}

static void pop_view(void)
{
    if (sp_ > 0) sp_--;
    redraw(P_NAV);
}

/* ---- sheet: a short menu over the current screen ---- */
typedef struct { char label[64]; int id; IconFn icon; } SheetItem;
static struct { int open, n, kind, arg; char title[120], sub[160]; SheetItem it[8]; } sheet_;
enum { SH_MSG, SH_CHAT, SH_CHATLIST, SH_CONFIRM, SH_STYLE, SH_STYLE_EDIT };

static void sheet_open(int kind, int arg, const char *title, const char *sub)
{
    memset(&sheet_, 0, sizeof sheet_);
    sheet_.open = 1;
    sheet_.kind = kind;
    sheet_.arg = arg;
    COPY(sheet_.title, title ? title : "");
    COPY(sheet_.sub, sub ? sub : "");
    redraw(P_UPDATE);
}

static void sheet_add(const char *label, int id, IconFn icon)
{
    if (sheet_.n >= (int)ARRAY_LEN(sheet_.it)) return;
    COPY(sheet_.it[sheet_.n].label, label);
    sheet_.it[sheet_.n].id = id;
    sheet_.it[sheet_.n++].icon = icon;
}

/* ---- the message being written ---- */
static char compose_[24000];
enum { CM_MESSAGE, CM_EDIT, CM_INSTRUCTIONS, CM_STYLE };
static int compose_mode_, compose_edit_;
static char att_[4][700];
static int natt_;

/* ---- one line of text being typed (a key, an address, a name) ---- */
enum { IN_KEY, IN_BASE, IN_RENAME, IN_MODEL, IN_FIND, IN_NAME, IN_STYLE_NAME, IN_EXTRA };
static struct { int kind, secret, show; char title[80], hint[120], buf[600], id[40]; } in_;

/* ===================================================================== */
/* Small drawing helpers                                                   */
/* ===================================================================== */

static void hline(cairo_t *cr, double x, double y, double w, int g)
{
    gray(cr, g);
    cairo_rectangle(cr, x, y, w, 2);
    cairo_fill(cr);
}

static void icon_btn(cairo_t *cr, IconFn fn, double cx, double cy, double px, int act, int arg)
{
    gray(cr, 0);
    fn(cr, (Icon){ cx, cy, px });
    hit(cx - 56, cy - 56, 112, 112, act, arg, 1);
}

static void topbar(cairo_t *cr, const char *title, int back)
{
    gray(cr, 0);
    if (back) icon_btn(cr, ic_arrow_left, PADX + 22, SB + 70, 52, A_BACK, 0);
    text(cr, &T_TITLE, PADX + (back ? 84 : 0), SB + 86, LEFT, CW - 100, title);
    hline(cr, 0, TOPH - 2, W, 0xdd);
}

static void pill_btn(cairo_t *cr, double x, double y, double w, double h, const char *label, int filled, int act, int arg)
{
    gray(cr, 0);
    pill(cr, x, y, w, h, filled);
    gray(cr, filled ? 0xff : 0);
    text(cr, &T_BTN, x + w / 2, y + h / 2 + 11, CENTER, w - 30, label);
    hit(x, y - 10, w, h + 20, act, arg, 1);
}

/* A list row: title, a line under it, a value at the right. */
static void row(cairo_t *cr, double y, double h, IconFn icon, const char *title, const char *sub, const char *value,
                int chevron, int act, int arg)
{
    double x = PADX, right = W - PADX;
    gray(cr, 0);
    if (icon) { icon(cr, (Icon){ x + 26, y + h / 2, 46 }); x += 78; }
    if (chevron) { gray(cr, 0x66); ic_chevron_right(cr, (Icon){ right - 14, y + h / 2, 40 }); right -= 44; }
    double vw = 0;
    if (value && *value) {
        gray(cr, 0x44);
        vw = text(cr, &T_VAL, right, y + h / 2 + 11, RIGHT, CW * 0.5, value) + 24;
    }
    gray(cr, 0);
    if (sub && *sub) {
        text(cr, &T_ROW, x, y + h / 2 - 6, LEFT, right - x - vw, title);
        gray(cr, 0x55);
        text(cr, &T_SUB, x, y + h / 2 + 32, LEFT, right - x - vw, sub);
    } else text(cr, &T_ROW, x, y + h / 2 + 12, LEFT, right - x - vw, title);
    hline(cr, PADX, y + h - 2, CW, 0xdd);
    if (act != A_NONE) hit(0, y, W, h, act, arg, 1);
}

static void caption(cairo_t *cr, double y, const char *s)
{
    gray(cr, 0x55);
    text(cr, &T_CAP, PADX, y, LEFT, CW, s);
}

/* "‹ 2 / 5 ›" at the bottom right. */
static void pager(cairo_t *cr, int page, int npages, double cy)
{
    if (npages <= 1) return;
    char s[32];
    snprintf(s, sizeof s, "%d / %d", page + 1, npages);
    Style st = { F_INTER_MED, 28, 0, 1, 0 };
    double right = W - PADX, cw = 96, tw = text_w(&st, s) + 28;
    gray(cr, page + 1 < npages ? 0 : 0xbb);
    ic_chevron_right(cr, (Icon){ right - cw / 2 + 10, cy, 48 });
    if (page + 1 < npages) hit(right - cw - 10, cy - 64, cw + 10 + PADX, 128, A_NEXT, 0, 1);
    gray(cr, 0x33);
    text(cr, &st, right - cw - tw / 2, cy + 10, CENTER, 0, s);
    gray(cr, page > 0 ? 0 : 0xbb);
    ic_chevron_left(cr, (Icon){ right - cw - tw - cw / 2 + 10, cy, 48 });
    if (page > 0) hit(right - cw - tw - cw, cy - 64, cw + 10, 128, A_PREV, 0, 1);
}

static void draw_toast(cairo_t *cr, double y)
{
    if (!toast_[0]) return;
    Style st = { F_INTER_MED, 26, 0, 0, 0 };
    double w = MIN(text_w(&st, toast_) + 60, CW);
    gray(cr, 0);
    rrect(cr, (W - w) / 2, y - 58, w, 58, 29);
    cairo_fill(cr);
    gray(cr, 0xff);
    text(cr, &st, W / 2.0, y - 20, CENTER, w - 40, toast_);
}

static void fmt_when(long t, char *out, size_t n)
{
    time_t now = time(NULL), tt = (time_t)t;
    struct tm a, b;
    localtime_r(&now, &a);
    localtime_r(&tt, &b);
    if (a.tm_year == b.tm_year && a.tm_yday == b.tm_yday) strftime(out, n, "Today, %H:%M", &b);
    else if (now - tt < 2 * 86400 && (a.tm_yday - b.tm_yday == 1 || (a.tm_yday == 0 && b.tm_mon == 11))) snprintf(out, n, "Yesterday");
    else if (a.tm_year == b.tm_year) strftime(out, n, "%e %B", &b);
    else strftime(out, n, "%e %b %Y", &b);
    str_trim(out);
}

static void fmt_count(int v, char *out, size_t n)
{
    if (v >= 1000) snprintf(out, n, "%d,%03d", v / 1000, v % 1000);
    else snprintf(out, n, "%d", v);
}

/* ===================================================================== */
/* The conversation, laid out                                              */
/* ===================================================================== */

typedef struct { Doc doc, think, aux; int laid; float bw; } MV;
static MV *mv_;
static int mv_cap_;

enum { VR_GAP, VR_BUB_TOP, VR_BUB_BOT, VR_UDOC, VR_ATTACH, VR_HEAD, VR_THINKBAR, VR_THINKDOC, VR_DOC, VR_SRC_TITLE, VR_SRC,
       VR_AUX, VR_STATUS, VR_ACTIONS };
typedef struct { int16_t msg, idx; uint8_t kind, keep, ustart; float h, eh; } VRow;
static VRow *vr_;
static int nvr_, vr_cap_;
static int *pages_, npages_, pages_cap_;
static int chat_page_, follow_;
#define BPAD 30
#define BPADV 20

static float body_size(void)
{
    static const float sz[] = { 26, 29, 32, 35, 38, 42, 47, 53 };
    return sz[CLAMP(S.text_size, 0, 7)];
}
static float page_h(void) { return (float)(H - TOPH - BOTH - 28); }

static void mv_free(MV *v)
{
    doc_free(&v->doc);
    doc_free(&v->think);
    doc_free(&v->aux);
    v->laid = 0;
}

static void mv_reset(void)
{
    for (int i = 0; i < mv_cap_; i++) mv_free(&mv_[i]);
}

static void mv_fit(void)
{
    if (C->n > mv_cap_) {
        int nc = MAX(C->n + 16, mv_cap_ * 2);
        mv_ = xrealloc(mv_, sizeof(MV) * (size_t)nc);
        memset(mv_ + mv_cap_, 0, sizeof(MV) * (size_t)(nc - mv_cap_));
        mv_cap_ = nc;
    }
    for (int i = C->n; i < mv_cap_; i++)
        if (mv_[i].laid) mv_free(&mv_[i]);
}

static int generating(void) { return G.running && !G.done; }

static void msg_layout(int i)
{
    Msg *m = &C->msg[i];
    MV *v = &mv_[i];
    int live = generating() && i == C->n - 1;
    float size = body_size();
    static const float lines[] = { 1.36f, 1.5f, 1.68f }, codes[] = { 0.68f, 0.78f, 0.88f };
    DocStyle base = { .size = size, .line = lines[S.line % 3], .justify = S.justify, .code = codes[S.code_size % 3], .code_plain = !S.code_shade };
    if (m->role == R_USER) {
        DocStyle ds = base;
        ds.plain = 1;
        ds.justify = 0;
        doc_layout(&v->doc, m->text, (float)CW * 0.84f - 2 * BPAD, &ds);
        v->bw = 0;
        for (int r = 0; r < v->doc.nrows; r++) v->bw = MAX(v->bw, doc_row_right(&v->doc, r));
        v->bw = MAX(v->bw, 40);
    } else {
        DocStyle ds = base;
        ds.streaming = live;
        doc_layout(&v->doc, m->text, (float)CW, &ds);
        if (m->thinking && m->show_think) {
            DocStyle ts = ds;
            ts.size = roundf(size * 0.86f);
            ts.gray = 0x55;
            ts.justify = 0;
            doc_layout(&v->think, m->thinking, (float)CW - 40, &ts);
        } else doc_free(&v->think);
        if (m->error) {
            DocStyle as = { .size = roundf(size * 0.86f), .gray = m->stopped ? 0x55 : 0x11, .plain = 1 };
            doc_layout(&v->aux, m->error, (float)CW - 70, &as);
        } else doc_free(&v->aux);
    }
    v->laid = 1;
}

static void vr_add(int msg, int kind, int idx, float h, int keep)
{
    if (nvr_ == vr_cap_) {
        vr_cap_ = vr_cap_ ? vr_cap_ * 2 : 256;
        vr_ = xrealloc(vr_, sizeof(VRow) * (size_t)vr_cap_);
    }
    vr_[nvr_++] = (VRow){ (int16_t)msg, (int16_t)idx, (uint8_t)kind, (uint8_t)keep, 0, h, h };
}

static int att_count(const char *a)
{
    int n = 0;
    for (const char *p = a; p && *p; p += strcspn(p, "\n"), p += *p == '\n') n++;
    return n;
}

static void chat_build(void)
{
    mv_fit();
    nvr_ = 0;
    for (int i = 0; i < C->n; i++) {
        Msg *m = &C->msg[i];
        MV *v = &mv_[i];
        if (!v->laid) msg_layout(i);
        if (i) {
            vr_add(i, VR_GAP, 0, 46, 0);
            if (m->role == R_USER) vr_[nvr_ - 1].ustart = 1;
        }
        if (m->role == R_USER) {
            vr_add(i, VR_BUB_TOP, 0, BPADV, 1);
            for (int r = 0; r < v->doc.nrows; r++) vr_add(i, VR_UDOC, r, v->doc.rows[r].h, 0);
            vr_add(i, VR_BUB_BOT, 0, BPADV, 0);
            for (int k = 0; k < att_count(m->attach); k++) vr_add(i, VR_ATTACH, k, 46, 0);
            continue;
        }
        int live = generating() && i == C->n - 1;
        if (S.show_model) vr_add(i, VR_HEAD, 0, 60, 1);
        if (m->thinking && m->thinking[0]) {
            vr_add(i, VR_THINKBAR, 0, 56, m->show_think || v->doc.nrows > 0);
            if (m->show_think) {
                for (int r = 0; r < v->think.nrows; r++) vr_add(i, VR_THINKDOC, r, v->think.rows[r].h, 0);
                vr_add(i, VR_GAP, 0, 22, 0);
            }
        }
        for (int r = 0; r < v->doc.nrows; r++) vr_add(i, VR_DOC, r, v->doc.rows[r].h, v->doc.rows[r].flags & RF_KEEP ? 1 : 0);
        if (m->nsrc) {
            vr_add(i, VR_GAP, 0, 26, 0);
            vr_add(i, VR_SRC_TITLE, 0, 46, 1);
            for (int k = 0; k < m->nsrc; k++) vr_add(i, VR_SRC, k, 52, 0);
        }
        if (v->aux.nrows) {
            vr_add(i, VR_GAP, 0, 20, 0);
            for (int r = 0; r < v->aux.nrows; r++) vr_add(i, VR_AUX, r, v->aux.rows[r].h, 0);
        }
        if (live) vr_add(i, VR_STATUS, 0, 64, 0);
        else if (i == C->n - 1) vr_add(i, VR_ACTIONS, 0, 96, 0);
    }
    /* pages */
    float ph = page_h(), used = 0;
    npages_ = 0;
    for (int i = 0; i < nvr_; i++) {
        if (npages_ + 2 > pages_cap_) {
            pages_cap_ = pages_cap_ ? pages_cap_ * 2 : 32;
            pages_ = xrealloc(pages_, sizeof(int) * (size_t)pages_cap_);
        }
        if (!i) pages_[npages_++] = 0;
        float need = vr_[i].h;
        for (int k = i; k + 1 < nvr_ && vr_[k].keep; k++) need += vr_[k + 1].h;
        if (vr_[i].kind == VR_GAP && i + 1 < nvr_) {      /* a gap goes with what follows it */
            need += vr_[i + 1].h;
            for (int k = i + 1; k + 1 < nvr_ && vr_[k].keep; k++) need += vr_[k + 1].h;
        }
        int brk = used > 0 && (used + need > ph || (vr_[i].ustart && used > ph * 0.6f));
        if (brk) { pages_[npages_++] = i; used = 0; }
        vr_[i].eh = used == 0 && vr_[i].kind == VR_GAP ? 0 : vr_[i].h;
        used += vr_[i].eh;
    }
    if (!npages_) { if (!pages_) pages_ = xmalloc(sizeof(int) * 4), pages_cap_ = 4; pages_[npages_++] = 0; }
    pages_[npages_] = nvr_;
    if (follow_) chat_page_ = npages_ - 1;
    chat_page_ = CLAMP(chat_page_, 0, npages_ - 1);
}

static void chat_dirty_all(void)
{
    for (int i = 0; i < mv_cap_; i++) mv_[i].laid = 0;
}

/* ===================================================================== */
/* Asking                                                                  */
/* ===================================================================== */

static void set_str(char **dst, const char *s)
{
    free(*dst);
    *dst = s && *s ? xstrdup(s) : NULL;
}

static void chat_open(Chat *c)
{
    if (C && C != c) { chat_save(C); chat_free(C); }
    C = c;
    mv_reset();
    follow_ = 1;
    chat_page_ = 1 << 20;
    COPY(S.last_chat, c->n ? c->id : "");
    for (int i = 0; i < c->n; i++) c->msg[i].show_think = 0;
    natt_ = 0;
}

static void stop_generation(int wait)
{
    if (!G.running) return;
    ai_cancel(&G);
    if (!wait) return;
    gen_collect(&G);
    G.done = 0;
}

static void answer_start(void)
{
    char err[300];
    Msg *m = chat_add(C, R_ASSISTANT, "");
    set_str(&m->provider, C->provider);
    set_str(&m->model, C->model);
    m->show_think = S.show_think;
    if (ai_start(&G, C, C->n - 1, AI_CHAT, err, sizeof err)) set_str(&m->error, err);
    C->updated = (long)time(NULL);
    follow_ = 1;
    chat_save(C);
    COPY(S.last_chat, C->id);
    settings_save();
    redraw(P_NAV);
}

static int model_chosen(void)
{
    const Provider *p = provider_find(C->provider);
    return p && provider_ready(p) && C->model[0];
}

static void send_message(const char *text_in)
{
    char *t = xstrdup(text_in);
    str_trim(t);
    if (!t[0] && !natt_) { free(t); return; }
    if (generating()) { free(t); toast("Still writing the last answer"); return; }
    if (G.running) { gen_collect(&G); G.done = 0; }
    Msg *m = chat_add(C, R_USER, t);
    if (natt_) {
        Buf b = { 0 };
        for (int i = 0; i < natt_; i++) buf_addf(&b, "%s%s", i ? "\n" : "", att_[i]);
        m->attach = b.s;
        natt_ = 0;
    }
    if (!C->title[0]) {
        /* until the model names it, a conversation is called by how it began */
        char first[90];
        snprintf(first, sizeof first, "%.80s", t[0] ? t : "Attachment");
        for (char *q = first; *q; q++)
            if (*q == '\n') *q = ' ';
        size_t l = strlen(first);
        while (l && ((unsigned char)first[l - 1] & 0xC0) == 0x80) first[--l] = 0;
        if (strlen(t) > l && l) { first[l - 1] = 0; }
        free(C->title);
        C->title = xstrdup(first);
    }
    free(t);
    answer_start();
}

static void title_clean(char *s)
{
    char *nl = strchr(s, '\n');
    if (nl) *nl = 0;
    str_trim(s);
    size_t l = strlen(s);
    while (l && strchr("\"'`*#. ", s[l - 1])) s[--l] = 0;
    size_t a = 0;
    while (s[a] && strchr("\"'`*# ", s[a])) a++;
    if (!strncasecmp(s + a, "Title:", 6)) a += 6;
    while (s[a] == ' ') a++;
    memmove(s, s + a, strlen(s + a) + 1);
    if (strlen(s) > 90) {
        size_t cut = 90;
        while (cut && ((unsigned char)s[cut] & 0xC0) == 0x80) cut--;
        s[cut] = 0;
    }
}

/* Takes what the workers have produced so far. */
static void pump(void)
{
    if (G.running && C && C->n && C->msg[C->n - 1].role == R_ASSISTANT) {
        static int seen = -1;
        Msg *m = &C->msg[C->n - 1];
        pthread_mutex_lock(&G.mu);
        int changed = G.serial != seen, done = G.done;
        seen = G.serial;
        if (changed || done) {
            set_str(&m->text, G.text.s);
            if (!m->text) m->text = xstrdup("");
            set_str(&m->thinking, G.think.s);
        }
        if (done) {
            m->in_tok = G.in_tok;
            m->out_tok = G.out_tok;
            m->secs = (now_ms() - G.t0) / 1000.0;
            m->think_secs = G.think_ms / 1000.0;
            for (int i = 0; i < G.nsrc; i++) msg_add_source(m, G.src[i].url, G.src[i].title);
            if (G.model[0] && strcmp(G.model, C->model)) set_str(&m->model, G.model);
            if (G.err[0]) { set_str(&m->error, G.err); m->stopped = 0; }
            else if (G.stop_note[0]) { set_str(&m->error, G.stop_note); m->stopped = 1; }
        }
        pthread_mutex_unlock(&G.mu);
        if (changed || done) mv_[C->n - 1].laid = 0;
        if (done) {
            gen_collect(&G);
            G.done = 0;
            C->updated = (long)time(NULL);
            chat_save(C);
            if (TOP.v == V_CHAT) screen_mark_dirty((Rect){ 0, TOPH, W, H - TOPH });   /* a clean page to end on */
            redraw(P_NAV);
            int answered = m->text && m->text[0];
            if (answered && !C->titled && S.auto_title && !GT.running) {
                char err[200];
                if (!ai_start(&GT, C, C->n, AI_TITLE, err, sizeof err)) COPY(title_for_, C->id);
            }
        } else if (changed && S.stream_rate != 3) redraw(P_UPDATE);
    }
    if (GT.running) {
        pthread_mutex_lock(&GT.mu);
        int done = GT.done;
        char *t = done && GT.text.s && !GT.err[0] ? xstrdup(GT.text.s) : NULL;
        pthread_mutex_unlock(&GT.mu);
        if (done) {
            gen_collect(&GT);
            GT.done = 0;
            if (t) title_clean(t);
            if (t && t[0]) {
                Chat *c = C && !strcmp(C->id, title_for_) ? C : chat_load(title_for_);
                if (c) {
                    free(c->title);
                    c->title = xstrdup(t);
                    c->titled = 1;
                    chat_save(c);
                    if (c != C) chat_free(c);
                    else redraw(P_UPDATE);
                }
            }
            free(t);
        }
    }
}

/* ---- the list of models, fetched in the background ---- */
static struct {
    pthread_t th;
    int running, done, ok;
    volatile int cancel;
    char provider[40], err[400];
    ModelList got;
} fetch_;
static ModelList models_;          /* of the provider being looked at */
static char models_for_[40], model_filter_[80];
static int *model_rows_, nmodel_rows_;

static void *fetch_main(void *arg)
{
    (void)arg;
    const Provider *p = provider_find(fetch_.provider);
    fetch_.ok = p && !ai_fetch_models(p, &fetch_.got, &fetch_.cancel, fetch_.err, sizeof fetch_.err);
    fetch_.done = 1;
    if (write(wake_w, "m", 1) < 0) {}
    return NULL;
}

static void fetch_start(const char *provider)
{
    if (fetch_.running) return;
    COPY(fetch_.provider, provider);
    fetch_.done = fetch_.ok = 0;
    fetch_.cancel = 0;
    fetch_.err[0] = 0;
    fetch_.running = !pthread_create(&fetch_.th, NULL, fetch_main, NULL);
    redraw(P_UPDATE);
}

static void models_filter(void)
{
    free(model_rows_);
    model_rows_ = xmalloc(sizeof(int) * (size_t)(models_.n + 1));
    nmodel_rows_ = 0;
    char f[100], id[300];
    str_fold(model_filter_, f, sizeof f);
    /* starred ones first */
    for (int pass = 0; pass < 2; pass++)
        for (int i = 0; i < models_.n; i++) {
            int fav = fav_find(models_for_, models_.id[i]) >= 0;
            if (fav != !pass) continue;
            snprintf(id, sizeof id, "%s %s", models_.id[i], models_.name[i] ? models_.name[i] : "");
            char folded[320];
            str_fold(id, folded, sizeof folded);
            if (f[0] && !strstr(folded, f)) continue;
            model_rows_[nmodel_rows_++] = i;
        }
}

static void models_show(const char *provider)
{
    if (strcmp(models_for_, provider)) {
        models_free(&models_);
        models_cache_load(provider, &models_);
        COPY(models_for_, provider);
        model_filter_[0] = 0;
        const Provider *p = provider_find(provider);
        if (!models_.n && p && p->models) {          /* no list to fetch: the names we know of */
            int n = 1;
            for (const char *q = p->models; *q; q++) n += *q == '\n';
            models_.id = xcalloc((size_t)n + 1, sizeof(char *));
            models_.name = xcalloc((size_t)n + 1, sizeof(char *));
            for (const char *q = p->models; *q;) {
                size_t l = strcspn(q, "\n");
                models_.id[models_.n] = xmalloc(l + 1);
                memcpy(models_.id[models_.n], q, l);
                models_.id[models_.n][l] = 0;
                models_.name[models_.n++] = xstrdup("");
                q += l + (q[l] == '\n');
            }
        }
        if (!models_.n && p && !(p->flags & PF_NO_LIST) && provider_ready(p)) fetch_start(provider);
    }
    models_filter();
}

static void fetch_pump(void)
{
    if (!fetch_.running || !fetch_.done) return;
    pthread_join(fetch_.th, NULL);
    fetch_.running = 0;
    if (fetch_.ok) {
        models_cache_save(fetch_.provider, &fetch_.got);
        if (!strcmp(models_for_, fetch_.provider)) {
            models_free(&models_);
            models_ = fetch_.got;
            memset(&fetch_.got, 0, sizeof fetch_.got);
            models_filter();
        } else models_free(&fetch_.got);
        if (TOP.v == V_PROVIDER) toast("It works: %d models", models_.n);
    } else if (TOP.v == V_PROVIDER || TOP.v == V_MODEL_LIST) toast("%s", fetch_.err);
    redraw(P_NAV);
}

static void pick_model(const char *provider, const char *model)
{
    COPY(C->provider, provider);
    COPY(C->model, model);
    COPY(S.provider, provider);
    COPY(S.model, model);
    const Provider *p = provider_find(provider);
    if (!provider_can_web(p)) C->web = 0;
    settings_save();
    if (C->n) chat_save(C);
    while (sp_ > 0 && (TOP.v == V_MODELS || TOP.v == V_MODEL_LIST || TOP.v == V_INPUT || TOP.v == V_PROVIDERS || TOP.v == V_PROVIDER)) sp_--;
    redraw(P_NAV);
}

static const char *short_model(const char *m)
{
    const char *s = strrchr(m, '/');
    return s && s[1] ? s + 1 : m;
}

static void apply_settings(void);
static void style_sheet(void);

#include "ui_kb.c"
#include "ui_pages.c"

/* ===================================================================== */
/* The conversation view                                                   */
/* ===================================================================== */

static void link_hit(double x, double y, double w, double h, const char *url)
{
    Hit *ht = hit(x - 6, y, w + 12, h, A_LINK, 0, 1);
    ht->s = url;
}

static void bubble(cairo_t *cr, double x, double y, double w, double h, int top, int bot)
{
    double R = BPADV;            /* the corners fit inside the top and bottom rows */
    if (S.bubble == 2) {         /* plain: only a bar down the right side */
        gray(cr, 0);
        cairo_rectangle(cr, x + w - 5, y, 5, h);
        cairo_fill(cr);
        return;
    }
    cairo_save(cr);
    cairo_rectangle(cr, x, y, w, h);
    cairo_clip(cr);
    if (S.bubble == 1) {
        gray(cr, 0);
        cairo_set_line_width(cr, 2.5);
        rrect(cr, x + 1.5, y + 1.5 - (top ? 0 : 2 * R), w - 3, h - 3 + (top ? 0 : 2 * R) + (bot ? 0 : 2 * R), R);
        cairo_stroke(cr);
    } else {
        gray(cr, 0xee);
        rrect(cr, x, y - (top ? 0 : 2 * R), w, h + (top ? 0 : 2 * R) + (bot ? 0 : 2 * R), R);
        cairo_fill(cr);
    }
    cairo_restore(cr);
}

static void draw_vrow(cairo_t *cr, const VRow *r, double y)
{
    Msg *m = &C->msg[r->msg];
    MV *v = &mv_[r->msg];
    switch (r->kind) {
    case VR_BUB_TOP: case VR_BUB_BOT: case VR_UDOC: {
        double bw = v->bw + 2 * BPAD, bx = W - PADX - bw;
        bubble(cr, bx, y, bw, r->eh, r->kind == VR_BUB_TOP, r->kind == VR_BUB_BOT);
        hit(bx, y, bw, r->eh, A_MSG, r->msg, 0);
        if (r->kind == VR_UDOC) doc_draw_row(cr, &v->doc, r->idx, bx + BPAD, y, NULL);
        break;
    }
    case VR_ATTACH: {
        const char *p = m->attach;
        for (int k = 0; k < r->idx && p; k++) { p = strchr(p, '\n'); if (p) p++; }
        char name[200];
        snprintf(name, sizeof name, "%.*s", p ? (int)strcspn(p, "\n") : 0, p ? p : "");
        gray(cr, 0x44);
        double w = text(cr, &T_SMALL, W - PADX - 8, y + 34, RIGHT, CW * 0.7, path_base(name));
        ic_clip(cr, (Icon){ W - PADX - w - 34, y + 26, 30 });
        break;
    }
    case VR_HEAD: {
        Style st = { F_INTER_SEMI, 24, 0.02, 0, 0 };
        gray(cr, 0);
        ic_spark(cr, (Icon){ PADX + 16, y + 30, 34 });
        gray(cr, 0x33);
        text(cr, &st, PADX + 46, y + 39, LEFT, CW - 60, short_model(m->model ? m->model : C->model));
        hit(0, y, W, r->eh, A_MSG, r->msg, 0);
        break;
    }
    case VR_THINKBAR: {
        char s[80];
        int live = generating() && r->msg == C->n - 1 && !(m->text && m->text[0]);
        if (live) snprintf(s, sizeof s, "Thinking");
        else if (m->think_secs >= 1) snprintf(s, sizeof s, "Thought for %d s", (int)(m->think_secs + 0.5));
        else snprintf(s, sizeof s, "Thought it through");
        Style st = { F_INTER, 26, 0, 0, 0 };
        gray(cr, 0x44);
        ic_bulb(cr, (Icon){ PADX + 16, y + 26, 32 });
        double w = text(cr, &st, PADX + 46, y + 36, LEFT, 0, s);
        (m->show_think ? ic_chevron_down : ic_chevron_right)(cr, (Icon){ PADX + 46 + w + 22, y + 27, 30 });
        hit(0, y - 4, W, r->eh + 8, A_THINK_SHOW, r->msg, 1)->r.w = (int)(PADX + 46 + w + 60);
        break;
    }
    case VR_THINKDOC:
        gray(cr, 0xbb);
        cairo_rectangle(cr, PADX + 12, y, 4, r->eh);
        cairo_fill(cr);
        doc_draw_row(cr, &v->think, r->idx, PADX + 40, y, NULL);
        break;
    case VR_DOC:
        hit(0, y, W, r->eh, A_MSG, r->msg, 0);
        doc_draw_row(cr, &v->doc, r->idx, PADX, y, link_hit);
        break;
    case VR_SRC_TITLE:
        caption(cr, y + 32, "SOURCES");
        break;
    case VR_SRC: {
        const Source *s = &m->src[r->idx];
        char num[8], host[120] = "", line[400];
        snprintf(num, sizeof num, "%d", r->idx + 1);
        const char *h = strstr(s->url, "://");
        h = h ? h + 3 : s->url;
        if (!strncmp(h, "www.", 4)) h += 4;
        snprintf(host, sizeof host, "%.*s", (int)MIN(strcspn(h, "/?#"), sizeof host - 1), h);
        if (s->title[0] && strcmp(s->title, host)) snprintf(line, sizeof line, "%s  ·  %s", s->title, host);
        else snprintf(line, sizeof line, "%s", host);
        Style ns = { F_INTER_SEMI, 24, 0, 1, 0 };
        gray(cr, 0x44);
        text(cr, &ns, PADX + 18, y + 35, CENTER, 0, num);
        gray(cr, 0);
        Style ls = { F_INTER, 27, 0, 0, 0 };
        text(cr, &ls, PADX + 50, y + 36, LEFT, CW - 60, line);
        hline(cr, PADX + 50, y + r->eh - 2, CW - 50, 0xdd);
        hit(0, y, W, r->eh, A_SOURCE, r->msg << 8 | r->idx, 1);
        break;
    }
    case VR_AUX:
        if (!m->stopped) {
            gray(cr, 0);
            cairo_rectangle(cr, PADX, y, 6, r->eh);
            cairo_fill(cr);
        }
        doc_draw_row(cr, &v->aux, r->idx, PADX + (m->stopped ? 0 : 30), y, NULL);
        break;
    case VR_STATUS: {
        char s[160];
        pthread_mutex_lock(&G.mu);
        int stage = G.stage;
        double secs = (now_ms() - G.t0) / 1000.0;
        if (G.note[0]) snprintf(s, sizeof s, "%s", G.note);
        else if (stage == 0) snprintf(s, sizeof s, secs > 4 ? "Waiting for %s" : "Asking %s", short_model(C->model));
        else if (stage == 1) snprintf(s, sizeof s, "Thinking");
        else if (S.stream_rate == 3) snprintf(s, sizeof s, "Writing");
        else s[0] = 0;
        pthread_mutex_unlock(&G.mu);
        if (!s[0]) break;
        Style st = { F_INTER, 27, 0, 0, 1 };
        gray(cr, 0x55);
        text(cr, &st, PADX, y + 40, LEFT, CW, s);
        break;
    }
    case VR_ACTIONS: {
        double bx = PADX, by = y + 22, bh = 62;
        Style st = { F_INTER_MED, 26, 0, 0, 0 };
        static const struct { const char *label; IconFn ic; int act; } b[] = { { "Retry", ic_refresh, A_RETRY }, { "More", ic_more, A_MORE } };
        for (size_t k = 0; k < ARRAY_LEN(b); k++) {
            double w = text_w(&st, b[k].label) + 92;
            gray(cr, 0x99);
            rrect(cr, bx + 1, by + 1, w - 2, bh - 2, bh / 2 - 1);
            cairo_set_line_width(cr, 2);
            cairo_stroke(cr);
            gray(cr, 0x22);
            b[k].ic(cr, (Icon){ bx + 36, by + bh / 2, 30 });
            text(cr, &st, bx + 60, by + bh / 2 + 9, LEFT, 0, b[k].label);
            hit(bx, by - 14, w, bh + 28, b[k].act, r->msg, 1);
            bx += w + 18;
        }
        break;
    }
    }
}

static void draw_empty(cairo_t *cr)
{
    Style big = { F_INTER_SEMI, 58, -0.015, 0, 0 }, sub = { F_INTER, 30, 0, 0, 0 };
    double y = TOPH + 230;
    gray(cr, 0);
    ic_spark(cr, (Icon){ W / 2.0, y - 130, 76 });
    text(cr, &big, W / 2.0, y, CENTER, CW, "What's on your mind?");
    if (!model_chosen()) {
        int any = 0;
        for (int i = 0; i < providers_count(); i++) any |= provider_ready(provider_at(i));
        gray(cr, 0x44);
        text_wrap(cr, &sub, W / 2.0, y + 90, CW - 160, 46, 3, CENTER,
                  any ? "Pick a model to start." : "Inkling talks to the AI service of your choice. Add one to start: it takes a key from that service.");
        if (any) pill_btn(cr, W / 2.0 - 220, y + 200, 440, 96, "Pick a model", 1, A_MODELS, 0);
        else {
            pill_btn(cr, W / 2.0 - 300, y + 280, 600, 96, "Set up from your phone", 1, A_SETUP, 0);
            pill_btn(cr, W / 2.0 - 300, y + 400, 600, 96, "Set up on the Kindle", 0, A_PROVIDERS, 0);
        }
        return;
    }
    y += 130;
    if (!S.suggestions || !S.nsug) return;
    hline(cr, PADX + 120, y, CW - 240, 0xdd);
    for (int i = 0; i < S.nsug; i++, y += 104) {
        gray(cr, 0x22);
        text(cr, &T_ROW, PADX + 150, y + 64, LEFT, CW - 360, S.sug[i].label);
        gray(cr, 0x77);
        ic_chevron_right(cr, (Icon){ W - PADX - 150, y + 52, 38 });
        hline(cr, PADX + 120, y + 102, CW - 240, 0xdd);
        hit(PADX + 100, y, CW - 200, 104, A_SUGGEST, i, 1);
    }
}

static void draw_chat(cairo_t *cr)
{
    chat_build();
    /* top: conversations, title and model, new, options */
    icon_btn(cr, ic_list, PADX + 24, SB + 68, 52, A_HOME, 0);
    icon_btn(cr, ic_more, W - PADX - 24, SB + 68, 52, A_CHAT_OPTS, 0);
    icon_btn(cr, ic_plus, W - PADX - 136, SB + 68, 50, A_NEW, 0);
    double tx = PADX + 96, tw = W - PADX - 200 - tx;
    Style ts = { F_INTER_SEMI, 36, -0.01, 0, 0 }, ms = { F_INTER, 25, 0, 0, 0 };
    gray(cr, 0);
    text(cr, &ts, tx, SB + 60, LEFT, tw, C->title[0] ? C->title : "New conversation");
    gray(cr, 0x44);
    const Provider *p = provider_find(C->provider);
    char sub[260];
    if (model_chosen()) snprintf(sub, sizeof sub, "%s  ·  %s", short_model(C->model), p->name);
    else snprintf(sub, sizeof sub, "No model yet");
    double mw = text(cr, &ms, tx, SB + 102, LEFT, tw - 40, sub);
    ic_chevron_down(cr, (Icon){ tx + mw + 20, SB + 94, 26 });
    hit(tx - 10, SB, tw + 10, TOPH - SB, A_MODELS, 0, 1);
    hline(cr, 0, TOPH - 2, W, 0xdd);

    if (!C->n) draw_empty(cr);
    else {
        double y = TOPH + 14;
        for (int i = pages_[chat_page_]; i < pages_[chat_page_ + 1]; i++) {
            draw_vrow(cr, &vr_[i], y);
            y += vr_[i].eh;
        }
    }

    /* bottom: the message box, or Stop while an answer is being written */
    double by = H - BOTH + 24, bh = 96, right = W - PADX;
    hline(cr, 0, H - BOTH, W, 0xdd);
    double pw = npages_ > 1 && C->n ? 300 : 0;
    if (generating()) {
        Style st = { F_INTER, 30, 0, 0, 0 };
        gray(cr, 0x55);
        text(cr, &st, PADX + 10, by + bh / 2 + 10, LEFT, CW - 300 - pw, "Writing the answer");
        gray(cr, 0);
        pill(cr, right - pw - 210, by, 210, bh, 1);
        gray(cr, 0xff);
        ic_stop(cr, (Icon){ right - pw - 150, by + bh / 2, 40 });
        text(cr, &T_BTN, right - pw - 118, by + bh / 2 + 11, LEFT, 0, "Stop");
        hit(right - pw - 230, by - 20, 250, bh + 40, A_STOP, 0, 1);
    } else {
        double w = CW - pw;
        gray(cr, 0);
        pill(cr, PADX, by, w, bh, 0);
        gray(cr, 0x66);
        Style st = { F_INTER, 32, 0, 0, 0 };
        text(cr, &st, PADX + 44, by + bh / 2 + 11, LEFT, w - 160, compose_[0] && compose_mode_ == CM_MESSAGE ? compose_ : "Ask anything");
        gray(cr, 0);
        ic_pencil(cr, (Icon){ PADX + w - 56, by + bh / 2, 42 });
        hit(PADX, by - 24, w, bh + 48, A_COMPOSE, 0, 1);
    }
    if (pw) pager(cr, chat_page_, npages_, by + bh / 2);
    draw_toast(cr, H - BOTH - 16);
}

/* ===================================================================== */
/* Sheets                                                                  */
/* ===================================================================== */

static void draw_sheet(cairo_t *cr)
{
    double rh = 104, head = sheet_.title[0] ? (sheet_.sub[0] ? 150 : 110) : 30;
    double h = head + sheet_.n * rh + 130, y = H - h;
    gray(cr, 0xff);
    cairo_rectangle(cr, 0, y - 6, W, h + 6);
    cairo_fill(cr);
    gray(cr, 0);
    cairo_rectangle(cr, 0, y - 6, W, 4);
    cairo_fill(cr);
    hit(0, 0, W, H, A_SHEET_CLOSE, 0, 0);
    if (sheet_.title[0]) {
        Style ts = { F_INTER_SEMI, 32, 0, 0, 0 };
        gray(cr, 0);
        text(cr, &ts, PADX, y + 66, LEFT, CW, sheet_.title);
        if (sheet_.sub[0]) { gray(cr, 0x55); text(cr, &T_SUB, PADX, y + 110, LEFT, CW, sheet_.sub); }
        hline(cr, PADX, y + head - 2, CW, 0xdd);
    }
    y += head;
    for (int i = 0; i < sheet_.n; i++, y += rh) row(cr, y, rh, sheet_.it[i].icon, sheet_.it[i].label, NULL, NULL, 0, A_SHEET, i);
    pill_btn(cr, W / 2.0 - 160, y + 22, 320, 84, "Close", 0, A_SHEET_CLOSE, 0);
}

/* ===================================================================== */
/* One frame                                                               */
/* ===================================================================== */

static void status_strip(cairo_t *cr)
{
    if (!SB) return;
    Style st = { F_INTER_MED, 22, 0, 1, 0 };
    char clock[16], batt[24] = "";
    time_t t = time(NULL);
    struct tm tm;
    localtime_r(&t, &tm);
    strftime(clock, sizeof clock, "%H:%M", &tm);
#ifdef INK_HOST
    COPY(batt, "86%");
#else
    char cap[16] = "";
    if (!run_cmd("cat /sys/class/power_supply/*/capacity 2>/dev/null | head -1", cap, sizeof cap) && cap[0]) snprintf(batt, sizeof batt, "%s%%", cap);
#endif
    gray(cr, 0x44);
    text(cr, &st, PADX, 34, LEFT, 0, clock);
    text(cr, &st, W - PADX, 34, RIGHT, 0, batt);
    if (!net_up()) text(cr, &st, W / 2.0, 34, CENTER, 0, net_wanted() ? "Wi-Fi isn't connected" : "Wi-Fi is off");
}

/* Settings that change how things are laid out or drawn, put into effect. */
static void apply_settings(void)
{
    static const int pad[] = { 36, 64, 104 }, fl[] = { 0, 4, 8, 16 };
    padx_ = pad[S.margins % 3];
    sb_ = S.status_bar ? 40 : 0;
    gfx_set_flash_every(fl[S.flash_every & 3]);
    fonts_set_reading(S.font);
    chat_dirty_all();
}

static void draw(void)
{
    cairo_t *cr = gfx_cr();
    gfx_set_theme(S.dark);
    gray(cr, 0xff);
    cairo_paint(cr);
    nhits = 0;
    status_strip(cr);
    kb_drawn_ = 0;
    if (toast_[0] && now_ms() > toast_until_) toast_[0] = 0;
    switch (TOP.v) {
    case V_CHAT: draw_chat(cr); break;
    case V_COMPOSE: draw_compose(cr); break;
    case V_HOME: draw_home(cr); break;
    case V_MODELS: draw_models(cr); break;
    case V_MODEL_LIST: draw_model_list(cr); break;
    case V_PROVIDERS: draw_providers(cr); break;
    case V_PROVIDER: draw_provider(cr); break;
    case V_SETTINGS: draw_settings(cr); break;
    case V_SETUP: draw_setup(cr); break;
    case V_INPUT: draw_input(cr); break;
    case V_ATTACH: draw_attach(cr); break;
    case V_CLIPS: draw_clips(cr); break;
    case V_LINK: draw_link(cr); break;
    case V_SECTION: draw_section(cr); break;
    case V_FONTS: draw_fonts(cr); break;
    case V_STYLES: draw_styles(cr); break;
    }
    if (sheet_.open) draw_sheet(cr);
    input_rollover(kb_drawn_);
}

/* ===================================================================== */
/* Actions                                                                 */
/* ===================================================================== */

static int page_count(void)
{
    switch (TOP.v) {
    case V_CHAT: return npages_;
    default: return list_pages_;
    }
}

static void flip(int d)
{
    if (TOP.v == V_CHAT) {
        int np = chat_page_ + d;
        if (np < 0 || np >= npages_) return;
        chat_page_ = np;
        follow_ = np == npages_ - 1;
    } else {
        int np = TOP.page + d;
        if (np < 0 || np >= page_count()) return;
        TOP.page = np;
    }
    redraw(P_NAV);
}

static void msg_sheet(int i)
{
    Msg *m = &C->msg[i];
    char sub[200] = "";
    if (m->role == R_ASSISTANT) {
        char a[24], b[24];
        size_t o = (size_t)snprintf(sub, sizeof sub, "%s", m->model ? m->model : "");
        if (m->in_tok || m->out_tok) {
            fmt_count(m->in_tok, a, sizeof a);
            fmt_count(m->out_tok, b, sizeof b);
            o += (size_t)snprintf(sub + o, sizeof sub - o, "  ·  %s in, %s out", a, b);
        }
        if (m->secs >= 1 && o < sizeof sub) snprintf(sub + o, sizeof sub - o, "  ·  %d s", (int)(m->secs + 0.5));
        sheet_open(SH_MSG, i, "This answer", sub);
        if (!generating()) sheet_add("Ask again", 1, ic_refresh);
        if (m->thinking) sheet_add(m->show_think ? "Hide the thinking" : "Read the thinking", 2, ic_bulb);
        if (!generating()) sheet_add("Delete from here on", 4, ic_trash);
    } else {
        sheet_open(SH_MSG, i, "Your message", NULL);
        if (!generating()) sheet_add("Edit and ask again", 3, ic_pencil);
        sheet_add("Copy into a new message", 5, ic_doc);
        if (!generating()) sheet_add("Delete from here on", 4, ic_trash);
    }
}

static void retry_from(int assistant_idx)
{
    if (generating()) return;
    if (G.running) { gen_collect(&G); G.done = 0; }
    int i = assistant_idx;
    while (i > 0 && C->msg[i].role != R_USER) i--;
    if (C->msg[i].role != R_USER) return;
    chat_truncate(C, i + 1);
    mv_fit();
    answer_start();
}

static void chat_new_now(void)
{
    stop_generation(1);
    chat_open(chat_new());
    while (sp_ > 0) sp_--;
    compose_[0] = 0;
    compose_mode_ = CM_MESSAGE;
    redraw(P_NAV);
}

static void style_sheet(void)
{
    sheet_open(SH_STYLE, 0, "Answer in which style?", "Styles are yours to write: Settings, Answers.");
    for (int i = 0; i < S.npersonas && i < 8; i++) sheet_add(S.personas[i].name, i, !strcmp(S.personas[i].name, C->persona) ? ic_check : ic_doc);
}

static void sheet_pick(int idx)
{
    int id = sheet_.it[idx].id, kind = sheet_.kind, arg = sheet_.arg;
    sheet_.open = 0;
    redraw(P_NAV);
    if (kind == SH_MSG) {
        Msg *m = arg < C->n ? &C->msg[arg] : NULL;
        if (!m) return;
        if (id == 1) retry_from(arg);
        else if (id == 2) { m->show_think = !m->show_think; mv_[arg].laid = 0; follow_ = 0; }
        else if (id == 3 || id == 5) {
            snprintf(compose_, sizeof compose_, "%s", m->text);
            compose_mode_ = id == 3 ? CM_EDIT : CM_MESSAGE;
            compose_edit_ = arg;
            compose_open();
        } else if (id == 4) {
            stop_generation(1);
            chat_truncate(C, arg);
            mv_fit();
            C->updated = (long)time(NULL);
            if (C->n) chat_save(C);
            else { chat_delete(C->id); S.last_chat[0] = 0; settings_save(); }
            follow_ = 1;
        }
    } else if (kind == SH_CHAT || kind == SH_CHATLIST) {
        Chat *c = kind == SH_CHAT ? C : chat_load(list_chats_[arg].id);
        if (!c) return;
        if (id == 1) {
            in_.kind = IN_RENAME;
            in_.secret = 0;
            COPY(in_.title, "Name this conversation");
            COPY(in_.hint, "Name");
            COPY(in_.buf, c->title);
            COPY(in_.id, c->id);
            push_view(V_INPUT, 0);
            kb_open(in_.buf, 120, 0);
        } else if (id == 2) {
            c->pinned = !c->pinned;
            chat_save(c);
            toast(c->pinned ? "Pinned to the top" : "Unpinned");
        } else if (id == 3) {
            char err[200];
            char *path = chat_export(c, err, sizeof err);
            if (path) toast("Saved to your library, in Inkling");
            else toast("%s", err);
            free(path);
        } else if (id == 4) {
            sheet_open(SH_CONFIRM, kind == SH_CHAT ? -1 : arg, "Delete this conversation?", c->title);
            sheet_add("Delete it", 1, ic_trash);
        } else if (id == 5) {
            c->think = (c->think + 1) % 4;
            if (c->n) chat_save(c);
            static const char *const nm[] = { "Thinking is off", "Thinking lightly", "Thinking: medium", "Thinking deeply" };
            toast("%s", nm[c->think]);
        } else if (id == 6) {
            c->web = !c->web;
            if (c->n) chat_save(c);
            toast(c->web ? "It may search the web" : "Web search is off");
        } else if (id == 7) style_sheet();
        if (c != C) chat_free(c);
        list_dirty_ = 1;
    } else if (kind == SH_STYLE) {
        if (id < S.npersonas) {
            COPY(C->persona, S.personas[id].name);
            if (C->n) chat_save(C);
            toast("Style: %s", C->persona);
        }
    } else if (kind == SH_STYLE_EDIT) {
        style_edit_pick(id, arg);
    } else if (kind == SH_CONFIRM && id == 1) {
        if (arg < 0 || !strcmp(list_chats_[arg].id, C->id)) {
            char id2[24];
            COPY(id2, C->id);
            stop_generation(1);
            chat_truncate(C, 0);
            chat_delete(id2);
            chat_open(chat_new());
            S.last_chat[0] = 0;
            settings_save();
            if (arg < 0) while (sp_ > 0) sp_--;
        } else chat_delete(list_chats_[arg].id);
        list_dirty_ = 1;
    }
}

static void act(const Hit *h)
{
    int arg = h->arg;
    if (sheet_.open && h->act != A_SHEET) {
        sheet_.open = 0;
        redraw(P_NAV);
        return;
    }
    switch (h->act) {
    case A_BACK:
        if (TOP.v == V_SETUP) web_stop();
        if (TOP.v == V_COMPOSE && compose_mode_ != CM_MESSAGE) { compose_[0] = 0; compose_mode_ = CM_MESSAGE; }
        pop_view();
        break;
    case A_HOME: list_dirty_ = 1; push_view(V_HOME, 0); break;
    case A_NEW: chat_new_now(); break;
    case A_COMPOSE:
        if (!model_chosen()) { push_view(V_MODELS, 0); toast("Pick a model first"); break; }
        compose_mode_ = CM_MESSAGE;
        compose_open();
        break;
    case A_SUGGEST:
        if (!model_chosen()) { push_view(V_MODELS, 0); break; }
        if (arg >= S.nsug) break;
        snprintf(compose_, sizeof compose_, "%s", S.sug[arg].prompt);
        compose_mode_ = CM_MESSAGE;
        compose_open();
        break;
    case A_SEND: compose_send(); break;
    case A_STOP: stop_generation(0); toast("Stopping"); break;
    case A_PREV: flip(-1); break;
    case A_NEXT: flip(1); break;
    case A_MODELS: push_view(V_MODELS, 0); break;
    case A_KEY: redraw(kb_press(arg)); break;
    case A_KB_ALT: redraw(kb_alt_pick(arg)); break;
    case A_CARET: break;   /* handled where the finger landed */
    case A_STYLE: style_sheet(); break;
    case A_THINK: C->think = (C->think + 1) % 4; if (C->n) chat_save(C); redraw(P_UPDATE); break;
    case A_WEB: C->web = !C->web; if (C->n) chat_save(C); redraw(P_UPDATE); break;
    case A_ATTACH: attach_scan(); push_view(V_ATTACH, 0); break;
    case A_ATT_REMOVE:
        if (arg < natt_) { memmove(att_ + arg, att_ + arg + 1, sizeof att_[0] * (size_t)(natt_ - arg - 1)); natt_--; }
        redraw(P_UPDATE);
        break;
    case A_MSG: break;      /* a tap on a message does nothing: holding it opens its menu */
    case A_THINK_SHOW:
        C->msg[arg].show_think = !C->msg[arg].show_think;
        mv_[arg].laid = 0;
        follow_ = 0;
        redraw(P_NAV);
        break;
    case A_LINK:
        if (h->s) { COPY(link_url_, h->s); push_view(V_LINK, 0); }
        break;
    case A_SOURCE: {
        int mi = arg >> 8, k = arg & 0xff;
        if (mi < C->n && k < C->msg[mi].nsrc) { COPY(link_url_, C->msg[mi].src[k].url); push_view(V_LINK, 0); }
        break;
    }
    case A_RETRY: retry_from(arg); break;
    case A_MORE: msg_sheet(arg); break;
    case A_SHEET: sheet_pick(arg); break;
    case A_SHEET_CLOSE: sheet_.open = 0; redraw(P_NAV); break;
    case A_CHAT_OPTS: {
        static const char *const tn[] = { "Thinking: off", "Thinking: light", "Thinking: medium", "Thinking: deep" };
        sheet_open(SH_CHAT, 0, C->title[0] ? C->title : "New conversation", NULL);
        sheet_add(tn[C->think & 3], 5, ic_bulb);
        { char st[90]; snprintf(st, sizeof st, "Style: %s", C->persona[0] ? C->persona : "Plain"); sheet_add(st, 7, ic_doc); }
        if (provider_can_web(provider_find(C->provider)))
            sheet_add(C->web ? "Web search: on" : "Web search: off", 6, ic_globe);
        if (C->n) {
            sheet_add("Rename", 1, ic_pencil);
            sheet_add(C->pinned ? "Unpin" : "Pin to the top", 2, ic_pin);
            sheet_add("Save to my library", 3, ic_download);
            sheet_add("Delete", 4, ic_trash);
        }
        break;
    }
    case A_CHAT_OPEN: {
        if (arg >= nlist_chats_) break;
        if (strcmp(list_chats_[arg].id, C->id)) {
            Chat *c = chat_load(list_chats_[arg].id);
            if (!c) { toast("That conversation couldn't be opened"); list_dirty_ = 1; break; }
            stop_generation(1);
            chat_open(c);
            settings_save();
        }
        while (sp_ > 0) sp_--;
        redraw(P_NAV);
        break;
    }
    case A_CHAT_MENU:
        if (arg >= nlist_chats_) break;
        sheet_open(SH_CHATLIST, arg, list_chats_[arg].title[0] ? list_chats_[arg].title : "Conversation", NULL);
        sheet_add("Rename", 1, ic_pencil);
        sheet_add(list_chats_[arg].pinned ? "Unpin" : "Pin to the top", 2, ic_pin);
        sheet_add("Save to my library", 3, ic_download);
        sheet_add("Delete", 4, ic_trash);
        break;
    case A_SETTINGS: push_view(V_SETTINGS, 0); break;
    case A_PROVIDERS: providers_sort(); push_view(V_PROVIDERS, 0); break;
    case A_PROVIDER: COPY(prov_id_, provider_at(arg)->id); push_view(V_PROVIDER, 0); break;
    case A_SETUP:
        if (web_start(wake_w)) { toast("Couldn't start the setup page"); break; }
        push_view(V_SETUP, 0);
        break;
    case A_QUIT: quit_ = 1; break;
    case A_SET_ROW: settings_tap(arg); break;
    case A_SECTION: push_view(V_SECTION, arg); break;
    case A_SET_PAGE: push_view(arg, 0); break;
    case A_FONT_PICK: font_pick(arg); break;
    case A_STYLE_PICK: style_tap(arg); break;
    case A_STYLE_NEW: style_new(); break;
    case A_PROV_ROW: provider_tap(arg); break;
    case A_MODELS_PROV: models_show(provider_at(arg)->id); push_view(V_MODEL_LIST, 0); break;
    case A_MODEL_PICK: if (arg < models_.n) pick_model(models_for_, models_.id[arg]); break;
    case A_MODEL_FAV: if (arg < models_.n) { fav_toggle(models_for_, models_.id[arg]); redraw(P_UPDATE); } break;
    case A_FAV_PICK:
        if (arg < S.nfav) {
            char prov[40];
            const char *tab = strchr(S.fav[arg], '\t');
            if (!tab) break;
            snprintf(prov, sizeof prov, "%.*s", (int)(tab - S.fav[arg]), S.fav[arg]);
            char model[160];
            COPY(model, tab + 1);
            pick_model(prov, model);
        }
        break;
    case A_MODEL_TYPE: case A_MODEL_FIND:
        in_.kind = h->act == A_MODEL_TYPE ? IN_MODEL : IN_FIND;
        in_.secret = 0;
        COPY(in_.title, h->act == A_MODEL_TYPE ? "Type the model's name" : "Find a model");
        COPY(in_.hint, h->act == A_MODEL_TYPE ? "Exactly as the provider writes it" : "Part of its name");
        COPY(in_.buf, h->act == A_MODEL_FIND ? model_filter_ : "");
        push_view(V_INPUT, 0);
        kb_open(in_.buf, 150, 0);
        break;
    case A_MODEL_REFRESH: fetch_start(models_for_); break;
    case A_FILE_PICK: attach_pick(arg); break;
    case A_CLIPS: clips_scan(); push_view(V_CLIPS, 0); break;
    case A_CLIP_PICK: clip_pick(arg); break;
    case A_WIFI_ON: net_turn_on(); toast("Turning Wi-Fi on"); break;
    case A_INPUT_SHOW: in_.show = !in_.show; redraw(P_UPDATE); break;
    default: break;
    }
}

static void act_long(const Hit *h)
{
    if (sheet_.open) return;
    if (h->act == A_MSG) msg_sheet(h->arg);
    else if (h->act == A_CHAT_OPEN) { Hit q = *h; q.act = A_CHAT_MENU; act(&q); }
    else if (h->act == A_KEY && kb_hold(h)) redraw(P_FAST);
}

/* ===================================================================== */
/* Touch                                                                   */
/* ===================================================================== */

static struct { int down, x0, y0, x, y, moved, fired, has; Hit h; double t0, rep; } touch_;

static void touch_down(int x, int y)
{
    touch_ = (typeof(touch_)){ .down = 1, .x0 = x, .y0 = y, .x = x, .y = y, .t0 = now_ms() };
    Hit *h = hit_at(x, y);
    if (!h) return;
    touch_.h = *h;
    touch_.has = 1;
    if (h->act == A_CARET) { kb_caret_to(x, y); redraw(P_FAST); return; }
    if (h->fb) {
        Rect r = h->r;
        if (h->act == A_KEY || h->act == A_KB_ALT) r = (Rect){ r.x + 6, r.y + 8, r.w - 12, r.h - 16 };
        else if (r.w > W - 20) r = (Rect){ PADX / 2, r.y + 4, W - PADX, r.h - 8 };
        screen_feedback(r);
    }
}

static void touch_up(int x, int y)
{
    if (!touch_.down) return;
    touch_.down = 0;
    int dx = x - touch_.x0, dy = y - touch_.y0;
    double dt = now_ms() - touch_.t0;
    int typing = touch_.has && (touch_.h.act == A_KEY || touch_.h.act == A_KB_ALT);
    if (!typing && !touch_.fired && dt < 900 && (abs(dx) > 150 || abs(dy) > 150)) {
        if (sheet_.open) { sheet_.open = 0; redraw(P_NAV); return; }
        /* pages turn like a book's: leftwards or upwards for the next one */
        int horizontal = abs(dx) > abs(dy);
        int d = horizontal ? (dx < 0 ? 1 : -1) : (dy < 0 ? 1 : -1);
        if (horizontal && d < 0 && touch_.x0 < 90 && sp_ > 0) { Hit b = { .act = A_BACK }; act(&b); }
        else if (!kb_drawn_) flip(d);
        redraw(P_NAV);
        return;
    }
    if (touch_.fired) { redraw(P_UPDATE); return; }
    if (touch_.has && abs(dx) < (typing ? 130 : 60) && abs(dy) < (typing ? 130 : 60)) act(&touch_.h);
    redraw(typing ? P_FAST : P_UPDATE);
}

static void touch_tick(void)
{
    if (!touch_.down || !touch_.has) return;
    double held = now_ms() - touch_.t0;
    int still = abs(touch_.x - touch_.x0) < 40 && abs(touch_.y - touch_.y0) < 40;
    if (!still) return;
    if (touch_.h.act == A_KEY && touch_.h.arg == KC_DEL) {
        if (held > 450 && now_ms() - touch_.rep > 110) {
            touch_.rep = now_ms();
            touch_.fired = 1;
            kb_delete(held > 2200);
            redraw(P_FAST);
        }
        return;
    }
    if (!touch_.fired && held > 520) {
        touch_.fired = 1;
        act_long(&touch_.h);
        redraw(P_UPDATE);
    }
}

/* ===================================================================== */
/* Running                                                                 */
/* ===================================================================== */

static void web_pump(void)
{
    int ch = web_apply();
    if (ch & 4) {
        char *p = web_take_prompt();
        if (p) {
            snprintf(compose_, sizeof compose_, "%s", p);
            free(p);
            compose_mode_ = CM_MESSAGE;
            web_stop();
            while (sp_ > 0) sp_--;
            compose_open();
            toast("From your phone");
        }
    }
    if (ch & 1) {
        providers_sort();
        /* a first provider and no model yet: go and pick one when the setup screen closes */
    }
    if (ch & 2) apply_settings();
    if (ch) redraw(P_UPDATE);
}

static void boot(void)
{
    mkdir_p(DATA_DIR);
    settings_load();
    accounts_load();
    providers_refresh();
    int fds[2];
    if (pipe(fds)) { fds[0] = fds[1] = -1; }
    wake_r = fds[0];
    wake_w = fds[1];
    if (wake_r >= 0) { fcntl(wake_r, F_SETFL, O_NONBLOCK); fcntl(wake_w, F_SETFL, O_NONBLOCK); }
    gen_init(&G, wake_w);
    gen_init(&GT, wake_w);
    Chat *c = S.last_chat[0] ? chat_load(S.last_chat) : NULL;
    chat_open(c ? c : chat_new());
    stack[0] = (Screen){ V_CHAT, 0, 0 };
    sp_ = 0;
}

int ui_main(void)
{
    log_open(DATA_DIR "/ui.log");
    boot();
    if (screen_open()) return 1;
    char fdir[600];
    snprintf(fdir, sizeof fdir, "%s/fonts", app_dir());
    if (fonts_load(fdir)) { logmsg("fonts missing in %s", fdir); return 1; }
    apply_settings();
    if (input_open(W, H)) logmsg("no touch screen found");
    else if (!input_grabbed()) {
        /* another app is open and has the touch screen: drawing over it would only strand the reader */
        logmsg("the touch screen is held by another program; closing");
        input_close();
        screen_close();
        return 4;
    }
    logmsg("Inkling %s started", INK_VERSION);
    last_input_ = now_ms();
    redraw(P_FLASH);
    double last_stream = 0;
    while (!quit_) {
        if (dirty_) {
            /* while an answer streams in, the page is redrawn at a pace e-ink can keep */
            int streaming = generating() && dirty_kind_ == P_UPDATE && TOP.v == V_CHAT && !touch_.down;
            static const double pace[] = { 280, 480, 1100, 1500 };
            if (!streaming || now_ms() - last_stream > pace[S.stream_rate & 3]) {
                enum Present k = dirty_kind_;
                dirty_ = 0;
                draw();
                gfx_present(k);
                last_stream = now_ms();
            }
        }
        struct pollfd fds[6];
        int n = input_pollfds(fds, 4);
        if (wake_r >= 0) fds[n++] = (struct pollfd){ wake_r, POLLIN, 0 };
        int timeout = touch_.down ? 40 : dirty_ ? 120 : generating() ? 1000 : toast_[0] ? 1000 : 30000;
        poll(fds, (nfds_t)n, timeout);
        InputEvent ev[32];
        int ne = input_read(ev, 32);
        for (int i = 0; i < ne; i++) {
            last_input_ = now_ms();
            switch (ev[i].type) {
            case IN_DOWN: touch_down(ev[i].x, ev[i].y); break;
            case IN_MOVE: touch_.x = ev[i].x; touch_.y = ev[i].y; break;
            case IN_UP: touch_up(ev[i].x, ev[i].y); break;
            case IN_POWER: quit_ = 1; quit_code_ = S.power_key ? 0 : 3; break;
            }
        }
        touch_tick();
        char sink[64];
        while (wake_r >= 0 && read(wake_r, sink, sizeof sink) > 0) {}
        pump();
        fetch_pump();
        web_pump();
        if (generating() && TOP.v == V_CHAT && G.stage < 2) redraw(P_UPDATE);   /* the seconds tick while it thinks */
        if (toast_[0] && now_ms() > toast_until_) redraw(P_UPDATE);
        if (generating() || TOP.v == V_SETUP) last_input_ = now_ms();
        static const int idle_min[] = { 5, 10, 20, 60, 0 };
        int im = idle_min[S.idle_close % 5];
        if (im && now_ms() - last_input_ > im * 60000.0) quit_ = 1;    /* left open: give the battery back */
    }
    stop_generation(1);
    if (GT.running) { ai_cancel(&GT); gen_collect(&GT); }
    web_stop();
    if (C && C->n) chat_save(C);
    settings_save();
    input_close();
    screen_close();
    logmsg("Inkling closed (%d)", quit_code_);
    return quit_code_;
}

#include "ui_host.c"
