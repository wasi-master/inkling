/* The lists around the conversation: conversations, models, providers,
 * settings, attachments, and the QR screens. Included by ui.c. */

/* ---- a paged list of rows of differing heights ---- */
typedef struct { int kind, idx; float h; } LRow;
static LRow lrows_[400];
static int nl_, lpage_[64], list_pages_ = 1;

static void lr_reset(void) { nl_ = 0; }
static void lr_add(int kind, int idx, float h)
{
    if (nl_ < (int)ARRAY_LEN(lrows_)) lrows_[nl_++] = (LRow){ kind, idx, h };
}

/* Splits the rows into pages between top and the bottom bar; returns the first row of this page. */
static int lr_page(double top, int *end)
{
    double room = H - top - BOTH - 4, used = 0;
    int np = 0;
    lpage_[np++] = 0;
    for (int i = 0; i < nl_; i++) {
        if (used + lrows_[i].h > room && used > 0 && np < (int)ARRAY_LEN(lpage_) - 1) { lpage_[np++] = i; used = 0; }
        used += lrows_[i].h;
    }
    lpage_[np] = nl_;
    list_pages_ = np;
    TOP.page = CLAMP(TOP.page, 0, np - 1);
    *end = lpage_[TOP.page + 1];
    return lpage_[TOP.page];
}

static void bottom_bar(cairo_t *cr)
{
    hline(cr, 0, H - BOTH, W, 0xdd);
    pager(cr, TOP.page, list_pages_, H - BOTH + 72);
    draw_toast(cr, H - BOTH - 16);
}

static void draw_qr(cairo_t *cr, const char *s, double cx, double y, double size)
{
    unsigned char m[QR_MAX * QR_MAX];
    int n = qr_make(s, m);
    if (!n) {
        gray(cr, 0x55);
        text(cr, &T_SUB, cx, y + size / 2, CENTER, CW, "Too long for a code. Type the address instead.");
        return;
    }
    double q = floor(size / (n + 4)), x0 = cx - q * n / 2;
    gray(cr, 0xff);
    cairo_rectangle(cr, x0 - 2 * q, y, q * (n + 4), q * (n + 4));
    cairo_fill(cr);
    cairo_set_source_rgb(cr, 0, 0, 0);       /* a code is black on white whatever the theme */
    for (int r = 0; r < n; r++)
        for (int c = 0; c < n; c++)
            if (m[r * n + c]) cairo_rectangle(cr, x0 + c * q, y + (r + 2) * q, q, q);
    cairo_fill(cr);
}

/* ===================================================================== */
/* Conversations                                                           */
/* ===================================================================== */

static ChatInfo *list_chats_;
static int nlist_chats_, list_dirty_ = 1;

static void draw_home(cairo_t *cr)
{
    if (list_dirty_) {
        free(list_chats_);
        if (C && C->n) chat_save(C);
        nlist_chats_ = chats_list(&list_chats_);
        list_dirty_ = 0;
    }
    topbar(cr, "Conversations", 1);
    lr_reset();
    lr_add(0, 0, 118);
    for (int i = 0; i < nlist_chats_; i++) lr_add(1, i, 122);
    int end, i = lr_page(TOPH, &end);
    double y = TOPH;
    for (; i < end; i++) {
        LRow *r = &lrows_[i];
        if (r->kind == 0) row(cr, y, r->h, ic_plus, "New conversation", NULL, NULL, 0, A_NEW, 0);
        else {
            ChatInfo *ci = &list_chats_[r->idx];
            char when[60], sub[300];
            fmt_when(ci->updated, when, sizeof when);
            snprintf(sub, sizeof sub, "%s  ·  %s", when, short_model(ci->model));
            row(cr, y, r->h, ci->pinned ? ic_pin : ic_chat, ci->title[0] ? ci->title : "Conversation", sub,
                !strcmp(ci->id, C->id) ? "Open" : NULL, 0, A_CHAT_OPEN, r->idx);
        }
        y += r->h;
    }
    if (!nlist_chats_) {
        gray(cr, 0x55);
        text(cr, &T_VAL, W / 2.0, y + 160, CENTER, CW, "Nothing here yet. Hold a conversation to rename or delete it.");
    }
    bottom_bar(cr);
    double x = PADX, by = H - BOTH + 30;
    static const struct { const char *label; IconFn ic; int act; } b[] = {
        { "Settings", ic_gear, A_SETTINGS }, { "Providers", ic_key, A_PROVIDERS }, { "Close", ic_power, A_QUIT } };
    Style st = { F_INTER_MED, 27, 0, 0, 0 };
    for (size_t k = 0; k < ARRAY_LEN(b); k++) {
        double w = text_w(&st, b[k].label) + 100;
        gray(cr, 0);
        pill(cr, x, by, w, 84, 0);
        b[k].ic(cr, (Icon){ x + 44, by + 42, 36 });
        text(cr, &st, x + 72, by + 52, LEFT, 0, b[k].label);
        hit(x, by - 20, w, 124, b[k].act, 0, 1);
        x += w + 16;
    }
}

/* ===================================================================== */
/* Models                                                                  */
/* ===================================================================== */

static void draw_models(cairo_t *cr)
{
    topbar(cr, "Choose a model", 1);
    lr_reset();
    if (S.nfav) lr_add(0, 0, 76);
    for (int i = 0; i < S.nfav; i++) lr_add(1, i, 112);
    int ready = 0;
    for (int i = 0; i < providers_count(); i++) ready += provider_ready(provider_at(i));
    if (ready) lr_add(0, 1, 76);
    for (int i = 0; i < providers_count(); i++)
        if (provider_ready(provider_at(i))) lr_add(2, i, 112);
    lr_add(3, 0, 112);
    int end, i = lr_page(TOPH, &end);
    double y = TOPH;
    for (; i < end; i++) {
        LRow *r = &lrows_[i];
        if (r->kind == 0) caption(cr, y + 54, r->idx ? "YOUR PROVIDERS" : "FAVOURITES");
        else if (r->kind == 1) {
            const char *tab = strchr(S.fav[r->idx], '\t');
            char prov[40];
            snprintf(prov, sizeof prov, "%.*s", tab ? (int)(tab - S.fav[r->idx]) : 0, S.fav[r->idx]);
            const Provider *p = provider_find(prov);
            int cur = tab && !strcmp(prov, C->provider) && !strcmp(tab + 1, C->model);
            row(cr, y, r->h, ic_star, tab ? tab + 1 : "", p ? p->name : prov, cur ? "In use" : NULL, 0,
                p && provider_ready(p) ? A_FAV_PICK : A_NONE, r->idx);
        } else if (r->kind == 2) {
            const Provider *p = provider_at(r->idx);
            row(cr, y, r->h, NULL, p->name, !strcmp(p->id, C->provider) ? short_model(C->model) : NULL, NULL, 1, A_MODELS_PROV, r->idx);
        } else row(cr, y, r->h, ic_plus, ready ? "Add another provider" : "Add a provider", "Anthropic, OpenAI, Google, OpenRouter, your own server and more", NULL, 1, A_PROVIDERS, 0);
        y += r->h;
    }
    bottom_bar(cr);
}

static void draw_model_list(cairo_t *cr)
{
    const Provider *p = provider_find(models_for_);
    topbar(cr, p ? p->name : "Models", 1);
    if (p && !(p->flags & PF_NO_LIST)) icon_btn(cr, ic_refresh, W - PADX - 24, SB + 68, 48, A_MODEL_REFRESH, 0);
    double y = TOPH;
    char find[120];
    snprintf(find, sizeof find, model_filter_[0] ? "Showing: %s" : "Find", model_filter_);
    row(cr, y, 104, ic_search, find, NULL, NULL, 0, A_MODEL_FIND, 0);
    y += 104;
    row(cr, y, 104, ic_pencil, "Type a model's name", NULL, NULL, 0, A_MODEL_TYPE, 0);
    y += 104;
    lr_reset();
    for (int i = 0; i < nmodel_rows_; i++) lr_add(0, model_rows_[i], models_.name[model_rows_[i]][0] ? 116 : 100);
    int end, i = lr_page(y, &end);
    for (; i < end; i++) {
        int mi = lrows_[i].idx;
        double h = lrows_[i].h;
        int fav = fav_find(models_for_, models_.id[mi]) >= 0;
        int cur = !strcmp(models_for_, C->provider) && !strcmp(models_.id[mi], C->model);
        gray(cr, 0);
        Style ms = { cur ? F_INTER_SEMI : F_INTER_MED, 31, 0, 0, 0 };
        double tx = PADX, tw = CW - 130;
        if (cur) { ic_check(cr, (Icon){ PADX + 20, y + h / 2, 40 }); tx += 56; tw -= 56; }
        if (models_.name[mi][0]) {
            text(cr, &ms, tx, y + h / 2 - 6, LEFT, tw, models_.name[mi]);
            gray(cr, 0x55);
            text(cr, &T_SUB, tx, y + h / 2 + 32, LEFT, tw, models_.id[mi]);
        } else text(cr, &ms, tx, y + h / 2 + 11, LEFT, tw, models_.id[mi]);
        hit(0, y, W - 150, h, A_MODEL_PICK, mi, 1);
        gray(cr, fav ? 0 : 0x99);
        ic_star(cr, (Icon){ W - PADX - 30, y + h / 2, 42 });
        if (fav) { cairo_new_path(cr); gray(cr, 0); cairo_arc(cr, W - PADX - 30, y + h / 2 + 1, 7, 0, 2 * M_PI); cairo_fill(cr); }
        hit(W - 150, y, 150, h, A_MODEL_FAV, mi, 1);
        hline(cr, PADX, y + h - 2, CW, 0xdd);
        y += h;
    }
    if (!nmodel_rows_) {
        gray(cr, 0x55);
        const char *msg = fetch_.running ? "Getting the list" : model_filter_[0] ? "No model by that name." : fetch_.err[0] ? fetch_.err
                        : p && (p->flags & PF_NO_LIST) ? "This provider has no list. Type the model's name." : "No models yet. Tap the arrows at the top to fetch them.";
        text_wrap(cr, &T_VAL, PADX, y + 90, CW, 44, 4, LEFT, msg);
    }
    bottom_bar(cr);
    if (fetch_.running && nmodel_rows_) { gray(cr, 0x55); text(cr, &T_SUB, PADX, H - BOTH + 82, LEFT, CW / 2.0, "Getting the list"); }
    else if (models_.fetched) {
        char when[60], s[100];
        fmt_when(models_.fetched, when, sizeof when);
        snprintf(s, sizeof s, "%d models  ·  %s", models_.n, when);
        gray(cr, 0x55);
        text(cr, &T_SUB, PADX, H - BOTH + 82, LEFT, CW / 2.0, s);
    }
}

/* ===================================================================== */
/* Providers                                                               */
/* ===================================================================== */

static char prov_id_[40];
static int *prov_order_, nprov_order_;

static void providers_sort(void)
{
    free(prov_order_);
    nprov_order_ = providers_count();
    prov_order_ = xmalloc(sizeof(int) * (size_t)(nprov_order_ + 1));
    int k = 0;
    for (int pass = 0; pass < 2; pass++)
        for (int i = 0; i < nprov_order_; i++)
            if (provider_ready(provider_at(i)) == !pass) prov_order_[k++] = i;
}

static void draw_providers(cairo_t *cr)
{
    if (nprov_order_ != providers_count()) providers_sort();
    topbar(cr, "Providers", 1);
    lr_reset();
    lr_add(0, 0, 124);
    for (int i = 0; i < nprov_order_; i++) lr_add(1, prov_order_[i], 104);
    int end, i = lr_page(TOPH, &end);
    double y = TOPH;
    for (; i < end; i++) {
        LRow *r = &lrows_[i];
        if (r->kind == 0) row(cr, y, r->h, ic_phone, "Set up from your phone", "Paste keys instead of typing them here", NULL, 1, A_SETUP, 0);
        else {
            const Provider *p = provider_at(r->idx);
            int ok = provider_ready(p);
            row(cr, y, r->h, ok ? ic_check : NULL, p->name, NULL, ok ? "Ready" : p->flags & (PF_LOCAL | PF_NEEDS_BASE) ? "Needs an address" : NULL, 1, A_PROVIDER, r->idx);
        }
        y += r->h;
    }
    bottom_bar(cr);
}

static void mask_key(const char *k, char *out, size_t n)
{
    size_t l = strlen(k);
    if (!l) snprintf(out, n, "Not set");
    else if (l < 8) snprintf(out, n, "Set");
    else snprintf(out, n, "\xe2\x80\xa2\xe2\x80\xa2\xe2\x80\xa2\xe2\x80\xa2 %s", k + l - 4);
}

static void draw_provider(cairo_t *cr)
{
    const Provider *p = provider_find(prov_id_);
    if (!p) { topbar(cr, "Provider", 1); return; }
    const Account *a = account_get(p->id);
    topbar(cr, p->name, 1);
    double y = TOPH, h = 108;
    char key[60], base[320], n[40] = "";
    mask_key(a ? a->key : "", key, sizeof key);
    provider_base(p, base, sizeof base);
    row(cr, y, h, ic_key, "Key", p->flags & PF_LOCAL ? "Only if your server asks for one" : NULL, key, 1, A_PROV_ROW, 0);
    y += h;
    row(cr, y, h, ic_globe, "Address", NULL, base[0] ? base : "Not set", 1, A_PROV_ROW, 1);
    y += h;
    if (provider_ready(p)) {
        ModelList ml;
        models_cache_load(p->id, &ml);
        if (ml.n) snprintf(n, sizeof n, "%d", ml.n);
        models_free(&ml);
        row(cr, y, h, ic_list, "Models", NULL, n, 1, A_PROV_ROW, 2);
        y += h;
        if (!(p->flags & PF_NO_LIST)) {
            row(cr, y, h, ic_refresh, fetch_.running ? "Checking" : "Check that it works", NULL, NULL, 0, fetch_.running ? A_NONE : A_PROV_ROW, 3);
            y += h;
        }
    }
    row(cr, y, h, ic_sliders, "Extra request fields", "For those who know this provider's API", a && a->extra[0] ? "Set" : "None", 1, A_PROV_ROW, 4);
    y += h;
    if (a) { row(cr, y, h, ic_trash, p->flags & PF_CUSTOM ? "Remove this provider" : "Forget the key and address", NULL, NULL, 0, A_PROV_ROW, 5); y += h; }
    gray(cr, 0x55);
    char info[400];
    if (p->flags & (PF_LOCAL | PF_NEEDS_BASE)) snprintf(info, sizeof info, "It speaks %s. The address looks like %s", proto_names[p->proto], p->keys_url && p->keys_url[0] ? p->keys_url : "https://example.com/v1");
    else snprintf(info, sizeof info, "It speaks %s. Keys come from %s", proto_names[p->proto], p->keys_url);
    text_wrap(cr, &T_SUB, PADX, y + 64, CW, 40, 3, LEFT, info);
    draw_toast(cr, H - 60);
}

static void input_start(int kind, const char *title, const char *hint, const char *value, int secret, size_t cap)
{
    in_.kind = kind;
    in_.secret = secret;
    in_.show = 0;
    COPY(in_.title, title);
    COPY(in_.hint, hint);
    COPY(in_.buf, value ? value : "");
    push_view(V_INPUT, 0);
    kb_open(in_.buf, MIN(cap, sizeof in_.buf), 0);
}

static void provider_tap(int rowi)
{
    const Provider *p = provider_find(prov_id_);
    if (!p) return;
    const Account *a = account_get(p->id);
    char base[320];
    provider_base(p, base, sizeof base);
    switch (rowi) {
    case 0: input_start(IN_KEY, "Key", "Type or paste the key", "", 1, 390); break;
    case 1: input_start(IN_BASE, "Address", p->keys_url && (p->flags & (PF_LOCAL | PF_NEEDS_BASE)) ? p->keys_url : "https://", base, 0, 290); break;
    case 2: models_show(p->id); push_view(V_MODEL_LIST, 0); break;
    case 3: fetch_start(p->id); break;
    case 4: input_start(IN_EXTRA, "Extra request fields", "{\"top_p\": 0.9}", a ? a->extra : "", 0, 590); break;
    case 5:
        account_remove(p->id);
        accounts_save();
        providers_refresh();
        providers_sort();
        pop_view();
        break;
    }
}

static void input_done(void)
{
    char *v = in_.buf;
    str_trim(v);
    switch (in_.kind) {
    case IN_KEY: case IN_BASE: case IN_EXTRA: {
        const Provider *p = provider_find(prov_id_);
        if (!p) break;
        if (in_.kind == IN_EXTRA && v[0]) {
            cJSON *x = cJSON_Parse(v);
            int ok = cJSON_IsObject(x);
            cJSON_Delete(x);
            if (!ok) { toast("That isn't a JSON object"); return; }
        }
        Account *a = account_make(p->id);
        if (in_.kind == IN_KEY) { if (v[0]) COPY(a->key, v); }
        else if (in_.kind == IN_EXTRA) COPY(a->extra, v);
        else COPY(a->base, !strcmp(v, p->base) ? "" : v);
        accounts_save();
        providers_refresh();
        providers_sort();
        pop_view();
        p = provider_find(prov_id_);
        if (in_.kind != IN_EXTRA && p && provider_ready(p) && !(p->flags & PF_NO_LIST)) { models_for_[0] = 0; fetch_start(p->id); }
        return;
    }
    case IN_RENAME: {
        Chat *c = !strcmp(in_.id, C->id) ? C : chat_load(in_.id);
        if (c && v[0]) {
            free(c->title);
            c->title = xstrdup(v);
            c->titled = 1;
            chat_save(c);
        }
        if (c && c != C) chat_free(c);
        list_dirty_ = 1;
        break;
    }
    case IN_MODEL:
        if (v[0]) { pick_model(models_for_, v); return; }
        break;
    case IN_FIND:
        COPY(model_filter_, v);
        models_filter();
        pop_view();
        TOP.page = 0;
        return;
    case IN_STYLE_NAME:
        if (v[0]) {
            if (!persona_find(v)) persona_set(v, "");
            settings_save();
            pop_view();
            COPY(style_edit_name_, v);
            snprintf(compose_, sizeof compose_, "%s", persona_find(v)->text);
            compose_mode_ = CM_STYLE;
            compose_open();
            return;
        }
        break;
    }
    pop_view();
}

/* ===================================================================== */
/* Settings                                                                */
/* ===================================================================== */

static void draw_settings(cairo_t *cr)
{
    topbar(cr, "Settings", 1);
    double y = TOPH, h = 112;
    static const IconFn icons[SEC_COUNT] = { ic_text_size, ic_contrast, ic_spark, ic_pencil, ic_power };
    static const char *const subs[SEC_COUNT] = {
        "Font, size, spacing, margins, code", "Dark mode, your messages, what is shown", "Thinking, web search, styles, instructions",
        "Layout, Enter key, capitals", "Refreshing, closing by itself, the power button" };
    for (int i = 0; i < SEC_COUNT; i++, y += h) row(cr, y, h, icons[i], sect_names[i], subs[i], NULL, 1, A_SECTION, i);
    row(cr, y, h, ic_key, "Providers", NULL, NULL, 1, A_PROVIDERS, 0);
    y += h;
    row(cr, y, h, ic_phone, "Change all of this from a phone", "Settings, styles and ideas too", NULL, 1, A_SETUP, 0);
    y += h;
    row(cr, y, h, ic_refresh, "Refresh the screen", NULL, NULL, 0, A_SET_ROW, 101);
    y += h;
    row(cr, y, h, ic_info, "Inkling", NULL, INK_VERSION, 0, A_NONE, 0);
    draw_toast(cr, H - 60);
}

static void draw_section(cairo_t *cr)
{
    int sect = TOP.arg;
    topbar(cr, sect_names[sect], 1);
    lr_reset();
    if (sect == SEC_READING) lr_add(1, 0, 108);
    if (sect == SEC_ANSWERS) { lr_add(1, 1, 108); lr_add(1, 2, 108); }
    for (int i = 0; i < nopts; i++)
        if (opts[i].sect == sect) lr_add(0, i, 108);
    int end, i = lr_page(TOPH, &end);
    double y = TOPH;
    for (; i < end; i++) {
        LRow *r = &lrows_[i];
        if (r->kind == 1 && r->idx == 0) row(cr, y, r->h, NULL, "Font", NULL, S.font[0] ? S.font : "Inter", 1, A_SET_PAGE, V_FONTS);
        else if (r->kind == 1 && r->idx == 1) row(cr, y, r->h, NULL, "Styles", "Ways of answering you can switch between", S.persona, 1, A_SET_PAGE, V_STYLES);
        else if (r->kind == 1) row(cr, y, r->h, NULL, "Instructions", "Sent with every conversation", S.instructions && S.instructions[0] ? "Written" : "None", 1, A_SET_ROW, 100);
        else {
            const Opt *o = &opts[r->idx];
            char val[80];
            if (!strcmp(o->key, "text_size")) snprintf(val, sizeof val, "%d of %d", *o->val + 1, o->n);
            else snprintf(val, sizeof val, "%s", o->names[*o->val]);
            row(cr, y, r->h, NULL, o->label, NULL, val, 0, A_SET_ROW, r->idx);
        }
        y += r->h;
    }
    if (sect == SEC_READING && TOP.page == list_pages_ - 1 && y + 330 < H - BOTH) {
        /* what the choices above look like */
        static Doc d;
        static const float lines[] = { 1.36f, 1.5f, 1.68f };
        DocStyle ds = { .size = body_size(), .line = lines[S.line % 3], .justify = S.justify };
        caption(cr, y + 70, "HOW IT READS");
        doc_layout(&d, "Paper is patient. **Bold**, *italic* and `code` look like this, and a longer sentence shows how the lines "
                       "break and how much air there is between them.", (float)CW, &ds);
        double yy = y + 96;
        for (int k = 0; k < d.nrows && yy + d.rows[k].h < H - BOTH; k++) { doc_draw_row(cr, &d, k, PADX, yy, NULL); yy += d.rows[k].h; }
    }
    bottom_bar(cr);
}

static void settings_tap(int arg)
{
    if (arg == 100) {
        snprintf(compose_, sizeof compose_, "%s", S.instructions ? S.instructions : "");
        compose_mode_ = CM_INSTRUCTIONS;
        compose_open();
        return;
    }
    if (arg == 101) { redraw(P_FLASH); return; }
    if (arg < 0 || arg >= nopts) return;
    const Opt *o = &opts[arg];
    *o->val = (*o->val + 1) % o->n;
    settings_save();
    apply_settings();
    redraw(o->sect == SEC_READING || !strcmp(o->key, "dark") || !strcmp(o->key, "status_bar") ? P_NAV : P_UPDATE);
}

static void draw_fonts(cairo_t *cr)
{
    const char *const *names;
    int n = fonts_families(&names);
    topbar(cr, "Font", 1);
    lr_reset();
    for (int i = 0; i < n; i++) lr_add(0, i, 100);
    int end, i = lr_page(TOPH, &end);
    double y = TOPH;
    for (; i < end; i++, y += 100) {
        int cur = !strcasecmp(names[lrows_[i].idx], S.font[0] ? S.font : "Inter");
        row(cr, y, 100, cur ? ic_check : NULL, names[lrows_[i].idx], NULL, lrows_[i].idx == 0 ? "Built in" : NULL, 0, A_FONT_PICK, lrows_[i].idx);
    }
    bottom_bar(cr);
    gray(cr, 0x55);
    text(cr, &T_SUB, PADX, H - BOTH + 82, LEFT, CW - 320, n > 1 ? "Fonts in the Kindle's fonts folder show up here." : "Put fonts in the Kindle's fonts folder to see them here.");
}

static void font_pick(int i)
{
    const char *const *names;
    int n = fonts_families(&names);
    if (i < 0 || i >= n) return;
    COPY(S.font, i ? names[i] : "");
    settings_save();
    apply_settings();
    pop_view();
}

static void draw_styles(cairo_t *cr)
{
    topbar(cr, "Styles", 1);
    lr_reset();
    for (int i = 0; i < S.npersonas; i++) lr_add(0, i, 116);
    lr_add(1, 0, 116);
    int end, i = lr_page(TOPH, &end);
    double y = TOPH;
    for (; i < end; i++, y += 116) {
        if (lrows_[i].kind == 1) { row(cr, y, 116, ic_plus, "New style", NULL, NULL, 0, A_STYLE_NEW, 0); continue; }
        const Persona *p = &S.personas[lrows_[i].idx];
        char sub[100];
        snprintf(sub, sizeof sub, "%.90s", p->text[0] ? p->text : "No instructions of its own");
        for (char *q = sub; *q; q++) if (*q == '\n') *q = ' ';
        row(cr, y, 116, !strcmp(p->name, S.persona) ? ic_check : NULL, p->name, sub, !strcmp(p->name, S.persona) ? "New chats" : NULL, 0, A_STYLE_PICK, lrows_[i].idx);
    }
    bottom_bar(cr);
}

static void style_tap(int i)
{
    if (i >= S.npersonas) return;
    sheet_open(SH_STYLE_EDIT, i, S.personas[i].name, NULL);
    sheet_add("Use for new conversations", 1, ic_check);
    sheet_add("Edit", 2, ic_pencil);
    if (S.npersonas > 1) sheet_add("Delete", 3, ic_trash);
}

static void style_edit_pick(int id, int i)
{
    if (i >= S.npersonas) return;
    if (id == 1) COPY(S.persona, S.personas[i].name);
    else if (id == 2) {
        COPY(style_edit_name_, S.personas[i].name);
        snprintf(compose_, sizeof compose_, "%s", S.personas[i].text);
        compose_mode_ = CM_STYLE;
        compose_open();
        return;
    } else if (id == 3) persona_remove(S.personas[i].name);
    settings_save();
}

static void style_new(void)
{
    if (S.npersonas >= 24) { toast("That is the most styles it keeps"); return; }
    input_start(IN_STYLE_NAME, "Name the style", "For example: Brief", "", 0, 50);
}

/* ===================================================================== */
/* Setup from a phone; links                                               */
/* ===================================================================== */

static char link_url_[1200];

static void draw_setup(cairo_t *cr)
{
    WebStatus ws;
    web_status(&ws);
    topbar(cr, "Set up from your phone", 1);
    double y = TOPH + 50;
    Style big = { F_INTER_SEMI, 40, 0, 1, 0 }, code = { F_MONO_BOLD, 76, 0.08, 0, 0 };
    if (!ws.ip[0] || !net_up()) {
        gray(cr, 0x33);
        text_wrap(cr, &T_VAL, PADX, y + 60, CW, 46, 4, LEFT, "The Kindle needs Wi-Fi for this, and your phone has to be on the same network.");
        if (!net_wanted()) pill_btn(cr, PADX, y + 220, 400, 92, "Turn Wi-Fi on", 1, A_WIFI_ON, 0);
        return;
    }
    char url[160], full[200];
    snprintf(url, sizeof url, "http://%s:%d", ws.ip, ws.port);
    snprintf(full, sizeof full, "%s/#%s", url, ws.code);
    gray(cr, 0x33);
    text_wrap(cr, &T_VAL, PADX, y + 20, CW, 46, 3, LEFT, "Point your phone's camera at this, or type the address into any browser on the same Wi-Fi.");
    draw_qr(cr, full, W / 2.0, y + 150, 620);
    y += 150 + 660;
    gray(cr, 0);
    text(cr, &big, W / 2.0, y, CENTER, CW, url);
    gray(cr, 0x55);
    text(cr, &T_CAP, W / 2.0, y + 80, CENTER, CW, "CODE");
    gray(cr, 0);
    text(cr, &code, W / 2.0, y + 164, CENTER, CW, ws.code);
    int ready = 0;
    for (int i = 0; i < providers_count(); i++) ready += provider_ready(provider_at(i));
    char st[160];
    if (ws.locked) snprintf(st, sizeof st, "Too many wrong codes. Go back and open this again.");
    else if (ready) snprintf(st, sizeof st, "%d provider%s ready. Go back when you're done.", ready, ready == 1 ? "" : "s");
    else snprintf(st, sizeof st, "Keys are sent over your Wi-Fi to this Kindle only.");
    gray(cr, 0x44);
    text(cr, &T_SUB, W / 2.0, y + 250, CENTER, CW, st);
    draw_toast(cr, H - 60);
}

static void draw_link(cairo_t *cr)
{
    topbar(cr, "Open on your phone", 1);
    double y = TOPH + 70;
    gray(cr, 0x33);
    text(cr, &T_VAL, PADX, y, LEFT, CW, "The Kindle can't open links. Your phone's camera can:");
    draw_qr(cr, link_url_, W / 2.0, y + 60, 640);
    Doc d = { 0 };
    DocStyle ds = { .size = 28, .gray = 0x33, .plain = 1 };
    doc_layout(&d, link_url_, (float)CW, &ds);
    double yy = y + 60 + 700;
    for (int k = 0; k < d.nrows && k < 8; k++) { doc_draw_row(cr, &d, k, PADX, yy, NULL); yy += d.rows[k].h; }
    doc_free(&d);
}

/* ===================================================================== */
/* Attachments                                                             */
/* ===================================================================== */

typedef struct { char path[700]; long mtime, size; int image; } FileEnt;
static FileEnt *files_;
static int nfiles_;

static void scan_files(const char *dir)
{
    DIR *d = opendir(dir);
    if (!d) return;
    struct dirent *e;
    while ((e = readdir(d)) && nfiles_ < 300) {
        const char *x = strrchr(e->d_name, '.');
        if (!x || e->d_name[0] == '.') continue;
        int image = !strcasecmp(x, ".png") || !strcasecmp(x, ".jpg") || !strcasecmp(x, ".jpeg") || !strcasecmp(x, ".gif") || !strcasecmp(x, ".webp");
        int textf = !strcasecmp(x, ".txt") || !strcasecmp(x, ".md") || !strcasecmp(x, ".csv") || !strcasecmp(x, ".json");
        if (!image && !textf) continue;
        if (!strcmp(e->d_name, "My Clippings.txt")) continue;
        FileEnt f;
        snprintf(f.path, sizeof f.path, "%s/%s", dir, e->d_name);
        struct stat sb;
        if (stat(f.path, &sb) || !S_ISREG(sb.st_mode)) continue;
        f.mtime = (long)sb.st_mtime;
        f.size = (long)sb.st_size;
        f.image = image;
        files_ = xrealloc(files_, sizeof(FileEnt) * (size_t)(nfiles_ + 1));
        files_[nfiles_++] = f;
    }
    closedir(d);
}

static int file_cmp(const void *a, const void *b)
{
    long x = ((const FileEnt *)a)->mtime, y = ((const FileEnt *)b)->mtime;
    return x < y ? 1 : x > y ? -1 : 0;
}

static void attach_scan(void)
{
    nfiles_ = 0;
#ifdef INK_HOST
    scan_files(DATA_DIR "/files");
#else
    scan_files("/mnt/us");
    scan_files("/mnt/us/screenshots");
    scan_files("/mnt/us/koreader/screenshots");
    scan_files("/mnt/us/documents");
    scan_files(EXPORT_DIR);
#endif
    if (nfiles_) qsort(files_, (size_t)nfiles_, sizeof *files_, file_cmp);
}

static void attach_add(const char *path)
{
    if (natt_ >= (int)ARRAY_LEN(att_)) { toast("Four files at most"); return; }
    COPY(att_[natt_], path);
    natt_++;
}

static void attach_pick(int i)
{
    if (i < 0 || i >= nfiles_) return;
    FileEnt *f = &files_[i];
    /* sent whole or not at all: a cut-off file would mislead the model */
    if (f->image && f->size > 4 * 1024 * 1024) { toast("That picture is over 4 MB, too big to send"); return; }
    if (!f->image && f->size > 400 * 1024) { toast("That file is over 400 KB, too long to send whole"); return; }
    attach_add(f->path);
    pop_view();
}

static void draw_attach(cairo_t *cr)
{
    topbar(cr, "Attach", 1);
    lr_reset();
    lr_add(0, 0, 118);
    for (int i = 0; i < nfiles_; i++) lr_add(1, i, 108);
    int end, i = lr_page(TOPH, &end);
    double y = TOPH;
    for (; i < end; i++) {
        LRow *r = &lrows_[i];
        if (r->kind == 0) row(cr, y, r->h, ic_bookmark, "Highlights from a book", "What you marked while reading", NULL, 1, A_CLIPS, 0);
        else {
            FileEnt *f = &files_[r->idx];
            char when[60], sub[120];
            fmt_when(f->mtime, when, sizeof when);
            snprintf(sub, sizeof sub, "%s  ·  %ld KB", when, (f->size + 1023) / 1024);
            row(cr, y, r->h, f->image ? ic_image : ic_doc, path_base(f->path), sub, NULL, 0, A_FILE_PICK, r->idx);
        }
        y += r->h;
    }
    if (!nfiles_) {
        gray(cr, 0x55);
        text_wrap(cr, &T_VAL, PADX, y + 80, CW, 44, 3, LEFT, "No screenshots or text files found. Pictures and .txt files in the Kindle's documents folder show up here.");
    }
    bottom_bar(cr);
}

/* ---- highlights, from My Clippings.txt ---- */
typedef struct { char title[200]; int count; } ClipBook;
static ClipBook *clips_;
static int nclips_;
#ifdef INK_HOST
#define CLIPPINGS DATA_DIR "/My Clippings.txt"
#else
#define CLIPPINGS "/mnt/us/documents/My Clippings.txt"
#endif

/* Calls fn for each entry: its title line and its text. */
static void clips_each(void (*fn)(const char *title, const char *body, void *ud), void *ud)
{
    char *txt;
    if (read_file(CLIPPINGS, &txt, NULL)) return;
    char *p = txt;
    if (!strncmp(p, "\xEF\xBB\xBF", 3)) p += 3;
    while (*p) {
        char *end = strstr(p, "==========");
        if (end) *end = 0;
        char *title = p, *nl = strchr(p, '\n');
        if (nl) {
            *nl = 0;
            char *meta = nl + 1, *nl2 = strchr(meta, '\n');
            if (nl2) {
                char *body = nl2 + 1;
                if (!strncmp(title, "\xEF\xBB\xBF", 3)) title += 3;
                str_trim(title);
                str_trim(body);
                if (title[0] && body[0] && !strstr(meta, "Bookmark")) fn(title, body, ud);
            }
        }
        if (!end) break;
        p = end + 10;
        while (*p == '\r' || *p == '\n') p++;
    }
    free(txt);
}

static void clip_count(const char *title, const char *body, void *ud)
{
    (void)body; (void)ud;
    for (int i = 0; i < nclips_; i++)
        if (!strcmp(clips_[i].title, title)) {
            /* the book marked last comes first */
            ClipBook b = clips_[i];
            b.count++;
            memmove(clips_ + 1, clips_, sizeof *clips_ * (size_t)i);
            clips_[0] = b;
            return;
        }
    if (nclips_ >= 300) return;
    clips_ = xrealloc(clips_, sizeof *clips_ * (size_t)(nclips_ + 1));
    memmove(clips_ + 1, clips_, sizeof *clips_ * (size_t)nclips_);
    memset(&clips_[0], 0, sizeof clips_[0]);
    COPY(clips_[0].title, title);
    clips_[0].count = 1;
    nclips_++;
}

static void clips_scan(void)
{
    nclips_ = 0;
    clips_each(clip_count, NULL);
}

typedef struct { const char *title; Buf out; } ClipTake;
static void clip_take(const char *title, const char *body, void *ud)
{
    ClipTake *t = ud;
    if (!strcmp(title, t->title)) buf_addf(&t->out, "- %s\n\n", body);
}

static void clip_pick(int i)
{
    if (i < 0 || i >= nclips_) return;
    ClipTake t = { clips_[i].title, { 0 } };
    buf_addf(&t.out, "My highlights from %s\n\n", clips_[i].title);
    clips_each(clip_take, &t);
    if (t.out.n > 400 * 1024) { toast("Those highlights are too long to send whole"); buf_free(&t.out); return; }
    char path[700], name[80];
    size_t o = 0;
    for (const char *s = clips_[i].title; *s && o < 60; s++) name[o++] = isalnum((unsigned char)*s) || (unsigned char)*s >= 0x80 ? *s : ' ';
    name[o] = 0;
    str_trim(name);
    mkdir_p(DATA_DIR "/attach");
    snprintf(path, sizeof path, DATA_DIR "/attach/Highlights - %s.txt", name[0] ? name : "book");
    FILE *f = fopen(path, "wb");
    if (!f) { toast("Couldn't write to the Kindle's storage"); buf_free(&t.out); return; }
    fwrite(t.out.s, 1, t.out.n, f);
    fclose(f);
    buf_free(&t.out);
    attach_add(path);
    while (sp_ > 0 && (TOP.v == V_CLIPS || TOP.v == V_ATTACH)) sp_--;
    redraw(P_NAV);
}

static void draw_clips(cairo_t *cr)
{
    topbar(cr, "Highlights", 1);
    lr_reset();
    for (int i = 0; i < nclips_; i++) lr_add(0, i, 112);
    int end, i = lr_page(TOPH, &end);
    double y = TOPH;
    for (; i < end; i++, y += 112) {
        ClipBook *b = &clips_[lrows_[i].idx];
        char n[40];
        snprintf(n, sizeof n, "%d", b->count);
        row(cr, y, 112, ic_bookmark, b->title, NULL, n, 0, A_CLIP_PICK, lrows_[i].idx);
    }
    if (!nclips_) {
        gray(cr, 0x55);
        text_wrap(cr, &T_VAL, PADX, y + 80, CW, 44, 3, LEFT, "No highlights yet. Mark a passage in a book and it will be listed here.");
    }
    bottom_bar(cr);
}
