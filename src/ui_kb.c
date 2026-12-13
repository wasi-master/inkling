/* The on-screen keyboard, the text it edits, and the two screens built on it:
 * the message box (many lines) and the single field (a key, an address, a
 * name). Included by ui.c.
 *
 * Keys: a number row, letters in the chosen layout, shift (twice for
 * capitals), a symbols layer. Holding a letter offers its accents; holding
 * delete keeps deleting, then takes whole words. */

#define KB_KH  100
#define KB_GAP 12
#define KB_TOP (H - 40 - 5 * (KB_KH + KB_GAP) + KB_GAP)

enum { KC_SHIFT = 1, KC_SYM = 3, KC_DEL = 8, KC_ENTER = 13 };   /* A_KEY's arg; the rest are characters */

static char *kb_buf_;
static size_t kb_cap_, kb_cur_, kb_len_;
static int kb_multi_, kb_shift, kb_sym, kb_drawn_, kb_auto_;
static double kb_shift_at_;
static char kb_alt_[48];
static Rect kb_alt_key_;

static void input_done(void);
static void compose_send(void);

/* ---- the text ---- */

static void kb_autocap(void)
{
    if (!S.auto_caps || !kb_multi_ || kb_shift == 2) return;
    int want = 0;
    if (!kb_cur_) want = 1;
    else if (kb_buf_[kb_cur_ - 1] == '\n') want = 1;
    else if (kb_cur_ >= 2 && kb_buf_[kb_cur_ - 1] == ' ' && strchr(".!?", kb_buf_[kb_cur_ - 2])) want = 1;
    if (want) { kb_shift = 1; kb_auto_ = 1; }
    else if (kb_auto_) { kb_shift = 0; kb_auto_ = 0; }
}

static void kb_open(char *buf, size_t cap, int multi)
{
    kb_buf_ = buf;
    kb_cap_ = cap;
    kb_len_ = kb_cur_ = strlen(buf);
    kb_multi_ = multi;
    kb_shift = kb_sym = kb_auto_ = 0;
    kb_alt_[0] = 0;
    kb_autocap();
}

static int kb_insert(const char *s)
{
    size_t n = strlen(s);
    if (!kb_buf_ || kb_len_ + n + 1 >= kb_cap_) return 0;
    memmove(kb_buf_ + kb_cur_ + n, kb_buf_ + kb_cur_, kb_len_ - kb_cur_ + 1);
    memcpy(kb_buf_ + kb_cur_, s, n);
    kb_cur_ += n;
    kb_len_ += n;
    return 1;
}

static int kb_delete(int word)
{
    if (!kb_buf_ || !kb_cur_) return 0;
    char *t = kb_buf_;
    size_t to = (size_t)utf8_prev(t, (int)kb_cur_);
    if (word) {
        while (to && t[to] == ' ') to = (size_t)utf8_prev(t, (int)to);
        while (to && t[to - 1] != ' ' && t[to - 1] != '\n') to = (size_t)utf8_prev(t, (int)to);
    }
    memmove(t + to, t + kb_cur_, kb_len_ - kb_cur_ + 1);
    kb_len_ -= kb_cur_ - to;
    kb_cur_ = to;
    kb_autocap();
    return 1;
}

/* ---- many lines: the message box ---- */

typedef struct { int start, len; } ALine;
static struct { double x, y, w, lh; Style st; ALine ln[800]; int n, first, rows, on; } area_;

static void area_wrap(void)
{
    const char *t = kb_buf_;
    int n = 0, i = 0, len = (int)kb_len_;
    while (i <= len && n < (int)ARRAY_LEN(area_.ln)) {
        int e = i;
        while (e < len && t[e] != '\n') e++;
        if (e == i) { area_.ln[n++] = (ALine){ i, 0 }; i = e + 1; continue; }
        while (i < e && n < (int)ARRAY_LEN(area_.ln)) {
            /* as many words as fit; a word wider than the line is cut */
            int best = -1, k = i;
            while (k <= e) {
                if (k == e || t[k] == ' ') {
                    if (text_wn(&area_.st, t + i, k - i) <= area_.w) best = k;
                    else break;
                }
                k++;
            }
            if (best < 0) {
                best = i;
                for (k = i; k < e;) {
                    int nx = k + 1;
                    while (nx < e && ((unsigned char)t[nx] & 0xC0) == 0x80) nx++;
                    if (text_wn(&area_.st, t + i, nx - i) > area_.w) break;
                    best = k = nx;
                }
                if (best == i) best = MIN(i + 1, e);
            }
            int take = best;
            while (take < e && t[take] == ' ') take++;      /* spaces at the break stay with the line above */
            area_.ln[n++] = (ALine){ i, take - i };
            i = take;
        }
        i = e + 1;
    }
    if (!n) area_.ln[n++] = (ALine){ 0, 0 };
    area_.n = n;
}

static int area_caret_line(void)
{
    for (int i = area_.n - 1; i >= 0; i--)
        if ((int)kb_cur_ >= area_.ln[i].start) return i;
    return 0;
}

static void draw_area(cairo_t *cr, double x, double y, double w, double h, const char *hint)
{
    area_.st = (Style){ F_INTER, 36, 0, 0, 0 };
    area_.lh = 54;
    area_.x = x;
    area_.y = y;
    area_.w = w;
    area_.rows = MAX(1, (int)(h / area_.lh));
    area_.on = 1;
    area_wrap();
    int cl = area_caret_line();
    if (cl < area_.first) area_.first = cl;
    if (cl >= area_.first + area_.rows) area_.first = cl - area_.rows + 1;
    area_.first = CLAMP(area_.first, 0, MAX(0, area_.n - area_.rows));
    if (!kb_len_ && hint) {
        gray(cr, 0x99);
        text(cr, &area_.st, x, y + 40, LEFT, w, hint);
    }
    gray(cr, 0);
    for (int i = area_.first; i < area_.n && i < area_.first + area_.rows; i++) {
        double ly = y + (i - area_.first) * area_.lh + 40;
        ALine *l = &area_.ln[i];
        if (l->len) text_n(cr, &area_.st, x, ly, kb_buf_ + l->start, l->len);
        if (i == cl) {
            double cx = text_wn(&area_.st, kb_buf_ + l->start, (int)kb_cur_ - l->start);
            cairo_rectangle(cr, x + cx + 1, ly - 36, 4, 48);
            cairo_fill(cr);
        }
    }
    if (area_.n > area_.rows) {      /* how far down the text we are */
        double th = h * area_.rows / area_.n, ty = y + (h - th) * area_.first / MAX(1, area_.n - area_.rows);
        gray(cr, 0xbb);
        cairo_rectangle(cr, x + w + 18, ty, 5, th);
        cairo_fill(cr);
    }
    hit(0, y - 20, W, h + 30, A_CARET, 0, 0);
}

/* ---- one line: the field ---- */

static struct { Style st; double x, scroll; int dots, on; } kbf_;

static double kb_prefix_w(size_t n)
{
    char b[1300];
    size_t o = 0;
    for (size_t i = 0; i < n && o + 4 < sizeof b; i++) {
        if (!kbf_.dots) b[o++] = kb_buf_[i];
        else if (((unsigned char)kb_buf_[i] & 0xc0) != 0x80) { memcpy(b + o, "\xe2\x80\xa2", 3); o += 3; }
    }
    b[o] = 0;
    return o ? text_wn(&kbf_.st, b, (int)o) : 0;
}

static void kb_field(cairo_t *cr, const Style *st, double x, double base, double w, int dots, const char *hint)
{
    kbf_.st = *st;
    kbf_.x = x;
    kbf_.dots = dots;
    kbf_.on = 1;
    double total = kb_prefix_w(kb_len_), cx = kb_prefix_w(kb_cur_), room = w - 16;
    kbf_.scroll = total <= room ? 0 : CLAMP(cx - room * (kb_cur_ == kb_len_ ? 1 : 0.6), 0, total - room);
    if (!kb_len_) {
        gray(cr, 0x99);
        text(cr, st, x, base, LEFT, w, hint);
    } else {
        char b[1300];
        size_t o = 0;
        for (size_t i = 0; i < kb_len_ && o + 4 < sizeof b; i++) {
            if (!dots) b[o++] = kb_buf_[i];
            else if (((unsigned char)kb_buf_[i] & 0xc0) != 0x80) { memcpy(b + o, "\xe2\x80\xa2", 3); o += 3; }
        }
        b[o] = 0;
        cairo_save(cr);
        cairo_rectangle(cr, x - 4, base - st->size * 1.3, w + 8, st->size * 2);
        cairo_clip(cr);
        gray(cr, 0);
        text(cr, st, x - kbf_.scroll, base, LEFT, 0, b);
        cairo_restore(cr);
    }
    gray(cr, 0);
    cairo_rectangle(cr, x + cx - kbf_.scroll + 2, base - st->size * 1.02, 4, st->size * 1.28);
    cairo_fill(cr);
    hit(0, base - 90, W, 150, A_CARET, 0, 0);
}

/* A tap in the text: the caret goes to the nearest gap between characters. */
static void kb_caret_to(int px, int py)
{
    if (!kb_buf_) return;
    size_t a = 0, b = kb_len_, best = 0;
    double want, bd = 1e9;
    if (TOP.v == V_COMPOSE && area_.on) {
        int li = CLAMP(area_.first + (int)((py - area_.y) / area_.lh), 0, area_.n - 1);
        a = (size_t)area_.ln[li].start;
        b = a + (size_t)area_.ln[li].len;
        while (b > a && kb_buf_[b - 1] == ' ' && b < kb_len_) b--;
        want = px - area_.x;
        best = a;
        for (size_t i = a; i <= b; i++) {
            if (i < kb_len_ && ((unsigned char)kb_buf_[i] & 0xc0) == 0x80) continue;
            double d = fabs(text_wn(&area_.st, kb_buf_ + a, (int)(i - a)) - want);
            if (d < bd) { bd = d; best = i; }
        }
    } else if (kbf_.on) {
        want = px - kbf_.x + kbf_.scroll;
        for (size_t i = 0; i <= kb_len_; i++) {
            if (((unsigned char)kb_buf_[i] & 0xc0) == 0x80) continue;
            double d = fabs(kb_prefix_w(i) - want);
            if (d < bd) { bd = d; best = i; }
        }
    } else return;
    kb_cur_ = best;
    kb_autocap();
}

/* ---- the keys ---- */

static const char *const kb_layouts[3][3] = {
    { "qwertyuiop", "asdfghjkl", "zxcvbnm" },
    { "azertyuiop", "qsdfghjklm", "wxcvbn" },
    { "qwertzuiop", "asdfghjkl", "yxcvbnm" },
};
static const char *const kb_symbols[3] = { "@#$%&*-+=/", "()[]{}<>|", "!?\":;_~\\^" };

static const char *kb_alts(int c)
{
    switch (c) {
    case 'a': return "àáâäãåæ";
    case 'c': return "çćč";
    case 'd': return "ðď";
    case 'e': return "èéêëę";
    case 'g': return "ğ";
    case 'i': return "ìíîï";
    case 'l': return "ł";
    case 'n': return "ñńň";
    case 'o': return "òóôöõøœ";
    case 'r': return "ř";
    case 's': return "ßśšş";
    case 't': return "þť";
    case 'u': return "ùúûüů";
    case 'y': return "ýÿ";
    case 'z': return "źżž";
    case '.': return "?!:;-…";
    case ',': return "'\";:-";
    case '\'': return "\"’“”`";
    case '$': return "€£¥৳";
    case '?': return "¿";
    case '!': return "¡";
    case '-': return "–—_";
    case '0': return "°";
    case '1': return "¹½";
    case '2': return "²";
    case '3': return "³";
    }
    return NULL;
}

static void kb_upper(char *s)
{
    unsigned char *u = (unsigned char *)s;
    if (u[0] >= 'a' && u[0] <= 'z') u[0] -= 32;
    else if (u[0] == 0xc3 && u[1] >= 0xa0 && u[1] != 0xbf && u[1] != 0xb7) u[1] -= 32;
    else if (u[0] == 0xc3 && u[1] == 0xbf) { u[0] = 0xc5; u[1] = 0xb8; }
    else if (u[0] == 0xc4 || u[0] == 0xc5) {
        unsigned cp = (u[0] & 0x1fu) << 6 | (u[1] & 0x3fu);
        int odd_cap = (cp >= 0x139 && cp <= 0x148) || (cp >= 0x179 && cp <= 0x17e);
        if (odd_cap ? !(cp & 1) : cp & 1) cp--;
        u[0] = (unsigned char)(0xc0 | cp >> 6);
        u[1] = (unsigned char)(0x80 | (cp & 0x3f));
    }
}

static size_t kb_char(const char *s, char *out)
{
    size_t n = 1;
    while (((unsigned char)s[n] & 0xc0) == 0x80) n++;
    memcpy(out, s, n);
    out[n] = 0;
    return n;
}

static void kb_key(cairo_t *cr, double x, double y, double w, int filled)
{
    gray(cr, 0);
    cairo_set_line_width(cr, 2);
    rrect(cr, x + 5, y, w - 10, KB_KH, 14);
    if (filled) cairo_fill(cr); else cairo_stroke(cr);
    gray(cr, filled ? 0xff : 0);
}

/* Keys at the ends of a row take taps out to the edge of the screen. */
static void kb_hit(double x, double y, double w, int code)
{
    double x1 = x + w, kx = 20, kw = (W - 2 * kx) / 10.0;
    if (x < kx + kw * 0.6) x = 0;
    if (x1 > W - kx - kw * 0.6) x1 = W;
    hit(x, y - KB_GAP / 2.0, x1 - x, KB_KH + KB_GAP, A_KEY, code, S.key_flash);
}

static void kb_chars(cairo_t *cr, const char *row, double x, double y, double kw)
{
    static const Style st = { F_INTER, 46, 0, 0, 0 };
    for (int c = 0; row[c]; c++, x += kw) {
        char s[4] = { row[c], 0 };
        if (kb_shift) kb_upper(s);
        kb_key(cr, x, y, kw, 0);
        text(cr, &st, x + kw / 2, y + KB_KH / 2.0 + 16, CENTER, 0, s);
        kb_hit(x, y, kw, (unsigned char)row[c]);
    }
}

static void kb_alt_draw(cairo_t *cr)
{
    static const Style st = { F_INTER, 50, 0, 0, 0 };
    int n = 0;
    for (const char *p = kb_alt_; *p; p++) n += ((unsigned char)*p & 0xc0) != 0x80;
    double ow = 112, w = n * ow, h = KB_KH + 12;
    double x = CLAMP(kb_alt_key_.x + kb_alt_key_.w / 2.0 - ow / 2, 20, W - 20 - w), y = kb_alt_key_.y - h + 2;
    gray(cr, 0xff);
    rrect(cr, x - 6, y - 6, w + 12, h + 12, 20);
    cairo_fill(cr);
    gray(cr, 0);
    rrect(cr, x, y, w, h, 16);
    cairo_fill(cr);
    gray(cr, 0xff);
    int at = 0;
    for (const char *p = kb_alt_; *p; at += 1) {
        char s[8];
        int off = (int)(p - kb_alt_);
        p += kb_char(p, s);
        text(cr, &st, x + (at + 0.5) * ow, y + h / 2 + 17, CENTER, 0, s);
        hit(x + at * ow, y - 20, ow, h + 20, A_KB_ALT, off, 1);
    }
}

static void draw_keys(cairo_t *cr, const char *enter_label, int enter_icon)
{
    double kx = 20, kw = (W - 2 * kx) / 10.0, y = KB_TOP, dy = KB_KH + KB_GAP;
    kb_drawn_ = 1;
    gray(cr, 0xff);
    cairo_rectangle(cr, 0, y - 14, W, H - y + 14);
    cairo_fill(cr);
    hline(cr, 0, y - 16, W, 0xdd);
    kb_chars(cr, "1234567890", kx, y, kw);
    y += dy;
    const char *const *rows = kb_sym ? kb_symbols : kb_layouts[S.layout % 3];
    double l0 = (double)strlen(rows[0]), l1 = (double)strlen(rows[1]), l2 = (double)strlen(rows[2]);
    kb_chars(cr, rows[0], kx + (10 - l0) * kw / 2, y, kw);
    y += dy;
    kb_chars(cr, rows[1], kx + (10 - l1) * kw / 2, y, kw);
    y += dy;
    if (kb_sym) kb_chars(cr, rows[2], kx, y, kw * 8.5 / l2);
    else {
        kb_key(cr, kx, y, kw * 1.5, kb_shift != 0);
        ic_shift(cr, (Icon){ kx + kw * 0.75, y + KB_KH / 2.0, 52 }, kb_shift == 2);
        kb_hit(kx, y, kw * 1.5, KC_SHIFT);
        kb_chars(cr, rows[2], kx + kw * 1.5, y, kw * 7 / l2);
    }
    kb_key(cr, kx + kw * 8.5, y, kw * 1.5, 0);
    ic_backspace(cr, (Icon){ kx + kw * 9.25, y + KB_KH / 2.0, 54 });
    kb_hit(kx + kw * 8.5, y, kw * 1.5, KC_DEL);
    y += dy;

    const char *left = kb_sym ? "'`" : in_.kind == IN_BASE && TOP.v == V_INPUT ? ":/" : ",", *right = kb_sym ? ",." : ".";
    double x = kx, nl = (double)strlen(left), nr = (double)strlen(right);
    kb_key(cr, x, y, kw * 1.5, 0);
    text(cr, &T_BTN, x + kw * 0.75, y + KB_KH / 2.0 + 11, CENTER, 0, kb_sym ? "abc" : "#+=");
    kb_hit(x, y, kw * 1.5, KC_SYM);
    x += kw * 1.5;
    kb_chars(cr, left, x, y, kw);
    x += kw * nl;
    double sw = kw * (6 - nl - nr);
    kb_key(cr, x, y, sw, 0);
    gray(cr, 0x66);
    text(cr, &T_BTN, x + sw / 2, y + KB_KH / 2.0 + 11, CENTER, 0, "space");
    kb_hit(x, y, sw, ' ');
    x += sw;
    kb_chars(cr, right, x, y, kw);
    x += kw * nr;
    kb_key(cr, x, y, kw * 2.5, !enter_icon);
    if (enter_icon) ic_newline(cr, (Icon){ x + kw * 1.25, y + KB_KH / 2.0, 54 });
    else text(cr, &T_BTN, x + kw * 1.25, y + KB_KH / 2.0 + 11, CENTER, 0, enter_label);
    kb_hit(x, y, kw * 2.5, KC_ENTER);
    if (kb_alt_[0]) kb_alt_draw(cr);
}

/* ---- typing ---- */

static void kb_type(const char *s)
{
    if (!kb_insert(s)) return;
    if (kb_shift == 1) kb_shift = 0;
    kb_auto_ = 0;
    kb_autocap();
}

static enum Present kb_press(int code)
{
    kb_alt_[0] = 0;
    switch (code) {
    case KC_SHIFT:
        kb_shift = kb_shift == 1 && !kb_auto_ && now_ms() - kb_shift_at_ < 700 ? 2 : !kb_shift;
        kb_auto_ = 0;
        kb_shift_at_ = now_ms();
        return P_FAST;
    case KC_SYM: kb_sym = !kb_sym; return P_FAST;
    case KC_DEL: kb_delete(0); return P_FAST;
    case KC_ENTER:
        if (TOP.v == V_INPUT) { input_done(); return P_NAV; }
        if (S.enter_sends && (compose_mode_ == CM_MESSAGE || compose_mode_ == CM_EDIT)) { compose_send(); return P_NAV; }
        kb_type("\n");
        return P_FAST;
    }
    char s[4] = { (char)code, 0 };
    if (kb_shift) kb_upper(s);
    kb_type(s);
    return P_FAST;
}

/* A key held down. 1 when it opened its accents. */
static int kb_hold(const Hit *h)
{
    const char *a = h->act == A_KEY ? kb_alts(h->arg) : NULL;
    if (!a) return 0;
    size_t o = 0;
    while (*a && o + 5 < sizeof kb_alt_) {
        char s[8];
        a += kb_char(a, s);
        if (kb_shift && strcmp(s, "ß")) kb_upper(s);
        memcpy(kb_alt_ + o, s, strlen(s));
        o += strlen(s);
    }
    kb_alt_[o] = 0;
    kb_alt_key_ = h->r;
    return 1;
}

static enum Present kb_alt_pick(int off)
{
    char s[8];
    if (off >= (int)strlen(kb_alt_)) return P_FAST;
    kb_char(kb_alt_ + off, s);
    kb_alt_[0] = 0;
    kb_type(s);
    return P_FAST;
}

/* ===================================================================== */
/* The message box                                                         */
/* ===================================================================== */

static char style_edit_name_[60];

static void compose_open(void)
{
    push_view(V_COMPOSE, 0);
    kb_open(compose_, sizeof compose_, 1);
    area_.first = 0;
}

static void compose_send(void)
{
    char *t = xstrdup(compose_);
    switch (compose_mode_) {
    case CM_INSTRUCTIONS:
        str_trim(t);
        free(S.instructions);
        S.instructions = xstrdup(t);
        settings_save();
        toast("Saved");
        break;
    case CM_STYLE:
        str_trim(t);
        persona_set(style_edit_name_, t);
        settings_save();
        toast("Saved");
        break;
    case CM_EDIT:
        stop_generation(1);
        if (compose_edit_ < C->n) chat_truncate(C, compose_edit_);
        mv_fit();
        /* fall through */
    default: {
        char *probe = xstrdup(t);
        str_trim(probe);
        int empty = !probe[0] && !natt_;
        free(probe);
        if (empty) { free(t); return; }
        compose_[0] = 0;
        compose_mode_ = CM_MESSAGE;
        while (sp_ > 0 && TOP.v != V_CHAT) sp_--;
        send_message(t);
        free(t);
        return;
    }
    }
    free(t);
    compose_[0] = 0;
    compose_mode_ = CM_MESSAGE;
    pop_view();
}

static double chip(cairo_t *cr, double x, double y, IconFn ic, const char *label, int on, int act, int arg)
{
    Style st = { F_INTER_MED, 26, 0, 0, 0 };
    double h = 66, w = text_w(&st, label) + (ic ? 86 : 48);
    gray(cr, on ? 0 : 0x99);
    if (on) { rrect(cr, x, y, w, h, h / 2); cairo_fill(cr); }
    else { rrect(cr, x + 1, y + 1, w - 2, h - 2, h / 2 - 1); cairo_set_line_width(cr, 2); cairo_stroke(cr); }
    gray(cr, on ? 0xff : 0x11);
    if (ic) ic(cr, (Icon){ x + 36, y + h / 2, 30 });
    text(cr, &st, x + (ic ? 60 : 24), y + h / 2 + 9, LEFT, 0, label);
    hit(x - 6, y - 14, w + 12, h + 28, act, arg, 1);
    return w + 14;
}

static void draw_compose(cairo_t *cr)
{
    int msg = compose_mode_ == CM_MESSAGE || compose_mode_ == CM_EDIT;
    char title[100];
    if (compose_mode_ == CM_STYLE) snprintf(title, sizeof title, "Style: %s", style_edit_name_);
    else snprintf(title, sizeof title, "%s", compose_mode_ == CM_EDIT ? "Edit message" : compose_mode_ == CM_INSTRUCTIONS ? "Instructions" : "Message");
    topbar(cr, title, 1);
    pill_btn(cr, W - PADX - 220, SB + 26, 220, 84, msg ? "Send" : "Save", 1, A_SEND, 0);

    double top = TOPH + 24, bottom = KB_TOP - 30;
    if (msg) {
        /* what goes with the message: files, thinking, the web, the style */
        double y = bottom - 66, x = PADX;
        static const char *const tn[] = { "Thinking off", "Thinking: light", "Thinking: medium", "Thinking: deep" };
        char st[90];
        x += chip(cr, x, y, ic_clip, natt_ ? "Add another" : "Attach", 0, A_ATTACH, 0);
        x += chip(cr, x, y, ic_bulb, tn[C->think & 3], C->think > 0, A_THINK, 0);
        if (provider_can_web(provider_find(C->provider))) x += chip(cr, x, y, ic_globe, "Web", C->web, A_WEB, 0);
        snprintf(st, sizeof st, "%s", C->persona[0] ? C->persona : "Plain");
        if (x + text_w(&T_SUB, st) + 100 < W - PADX) chip(cr, x, y, ic_doc, st, 0, A_STYLE, 0);
        bottom = y - 22;
        for (int i = natt_ - 1; i >= 0; i--) {
            bottom -= 58;
            gray(cr, 0x33);
            ic_clip(cr, (Icon){ PADX + 18, bottom + 28, 30 });
            text(cr, &T_SUB, PADX + 48, bottom + 38, LEFT, CW - 160, path_base(att_[i]));
            gray(cr, 0);
            ic_close(cr, (Icon){ W - PADX - 28, bottom + 28, 34 });
            hit(W - PADX - 90, bottom, 90 + PADX, 58, A_ATT_REMOVE, i, 1);
        }
        if (natt_) bottom -= 10;
    }
    const char *hint = compose_mode_ == CM_INSTRUCTIONS ? "How should answers be written? This goes with every conversation."
                     : compose_mode_ == CM_STYLE ? "Describe this style: how the answers should sound." : "Ask anything";
    draw_area(cr, PADX, top, CW - 30, bottom - top, hint);
    draw_keys(cr, "Send", !(S.enter_sends && msg));
    draw_toast(cr, KB_TOP - 30);
}

/* ===================================================================== */
/* One field                                                               */
/* ===================================================================== */

static void draw_input(cairo_t *cr)
{
    topbar(cr, in_.title, 1);
    double y = TOPH + 90, h = 110;
    static const Style fs = { F_INTER, 38, 0, 0, 0 };
    gray(cr, 0);
    cairo_set_line_width(cr, 2.5);
    rrect(cr, PADX, y, CW, h, 18);
    cairo_stroke(cr);
    int dots = in_.secret && !in_.show;
    double fw = CW - 60 - (in_.secret ? 150 : 0);
    kb_field(cr, &fs, PADX + 30, y + h / 2 + 13, fw, dots, in_.hint);
    if (in_.secret) {
        gray(cr, 0x33);
        text(cr, &T_BTN, W - PADX - 30, y + h / 2 + 11, RIGHT, 0, in_.show ? "Hide" : "Show");
        hit(W - PADX - 170, y, 170 + PADX, h, A_INPUT_SHOW, 0, 1);
    }
    gray(cr, 0x55);
    if (in_.kind == IN_KEY) text_wrap(cr, &T_SUB, PADX, y + h + 60, CW, 40, 3, LEFT, "Typing a long key here is slow. Setup from a phone is quicker: Providers, then Set up from your phone.");
    else if (in_.kind == IN_BASE) text_wrap(cr, &T_SUB, PADX, y + h + 60, CW, 40, 3, LEFT, in_.hint);
    else if (in_.kind == IN_EXTRA) text_wrap(cr, &T_SUB, PADX, y + h + 60, CW, 40, 3, LEFT, "JSON added to every request to this provider, for example {\"top_p\": 0.9}. Leave empty if unsure.");
    draw_keys(cr, "Done", 0);
    draw_toast(cr, KB_TOP - 30);
}
