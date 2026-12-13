/* For tests: render the screens to pictures, and drive the real UI from a
 * script. On the desktop the pictures are PNGs of the canvas; on the Kindle
 * each one is first shown on the panel, then saved as a PGM of it. */
#ifdef INK_HOST
#define SNAP_EXT "png"
#else
#define SNAP_EXT "pgm"
#endif

static const char *out_dir_;

static void snap(const char *name)
{
    char p[800];
    dirty_ = 0;
    double t0 = now_ms();
    draw();
    double t1 = now_ms();
    gfx_present(P_FLASH);
    logmsg("snap %s: draw %.0f ms, flash %.0f ms", name, t1 - t0, now_ms() - t1);
    snprintf(p, sizeof p, "%s/%s." SNAP_EXT, out_dir_, name);
    gfx_snapshot(p);
#ifndef INK_HOST
    usleep(1200 * 1000);        /* long enough to see it on the device */
#endif
}

static int host_open(void)
{
    boot();
    if (screen_open()) return 1;
    const char *fd = getenv("INKLING_FONTS");
    char own[600];
    snprintf(own, sizeof own, "%s/fonts", app_dir());
#ifdef INK_HOST
    COPY(own, "assets/fonts");
#else
    log_open(DATA_DIR "/ui.log");
#endif
    if (fonts_load(fd ? fd : own)) { fprintf(stderr, "fonts missing\n"); return 1; }
    apply_settings();
    return 0;
}

static const char demo_md_[] =
    "Short answer: **air scatters blue light far more than red**, so blue reaches your eyes from every direction.\n\n"
    "## How it works\n\n"
    "1. Sunlight is a mix of all colours.\n"
    "2. Air molecules are much smaller than the light's wavelength, so they scatter it unevenly. This is *Rayleigh scattering*, "
    "and it goes as $I \\propto \\frac{1}{\\lambda^4}$.\n"
    "3. Blue light (about 450 nm) scatters roughly $5.5\\times$ more than red (700 nm) [1].\n\n"
    "| Colour | Wavelength | Scattering |\n|:--|:-:|--:|\n| Violet | 400 nm | 9.4 |\n| Blue | 450 nm | 5.5 |\n| Red | 700 nm | 1.0 |\n\n"
    "> At sunset the light crosses far more air, so the blue is scattered away before it reaches you.\n\n"
    "```python\ndef scattering(nm: float) -> float:\n    \"\"\"Relative to red light.\"\"\"\n    return (700 / nm) ** 4  # inverse fourth power\n```\n\n"
    "Violet scatters even more, but the sun gives off less of it and our eyes are less sensitive to it [2]. \xF0\x9F\x8C\x85\n";

static void demo_chat(void)
{
    chat_open(chat_new());
    free(C->title);
    C->title = xstrdup("Why the sky is blue");
    C->titled = 1;
    COPY(C->provider, "anthropic");
    COPY(C->model, "claude-opus-5-5");
    chat_add(C, R_USER, "Why is the sky blue? Keep it short, but show me the maths and a bit of code.");
    Msg *m = chat_add(C, R_ASSISTANT, demo_md_);
    m->model = xstrdup("claude-opus-5-5");
    m->thinking = xstrdup("The user wants a short answer with maths and code. Lead with the one-line answer, then Rayleigh scattering "
                          "and its inverse fourth power law, a small table, and a tiny function. Mention violet briefly.");
    m->think_secs = 6;
    m->in_tok = 412;
    m->out_tok = 1280;
    m->secs = 14;
    msg_add_source(m, "https://spaceplace.nasa.gov/blue-sky/en/", "Why Is the Sky Blue?");
    msg_add_source(m, "https://en.wikipedia.org/wiki/Rayleigh_scattering", "Rayleigh scattering");
}

int ui_snapshot(const char *outdir)
{
    out_dir_ = outdir;
    mkdir_p(outdir);
    if (host_open()) return 1;
    if (!account_get("anthropic")) { COPY(account_make("anthropic")->key, "sk-ant-demo-000000004f2a"); }
    if (!account_get("openrouter")) { COPY(account_make("openrouter")->key, "sk-or-demo-00000000ab12"); }
    if (!account_get("ollama")) { COPY(account_make("ollama")->base, "http://192.168.0.20:11434/v1"); }
    providers_refresh();
    COPY(S.provider, "anthropic");
    COPY(S.model, "claude-opus-5-5");
    if (fav_find("anthropic", "claude-opus-5-5") < 0) {
        S.fav = xrealloc(S.fav, sizeof(char *) * (size_t)(S.nfav + 2));
        S.fav[S.nfav++] = xstrdup("anthropic\tclaude-opus-5-5");
        S.fav[S.nfav++] = xstrdup("openrouter\tgoogle/gemini-3-pro");
    }
    chat_open(chat_new());
    snap("01-empty");
    demo_chat();
    follow_ = 0;
    chat_page_ = 0;
    snap("02-chat");
    chat_page_ = 1;
    snap("03-chat-page2");
    chat_page_ = 0;
    C->msg[1].show_think = 1;
    mv_[1].laid = 0;
    snap("04-thinking");
    C->msg[1].show_think = 0;
    mv_[1].laid = 0;
    msg_sheet(1);
    snap("05-message-menu");
    sheet_.open = 0;
    snprintf(compose_, sizeof compose_, "And why are sunsets red? Explain it the same way, with the numbers.");
    compose_mode_ = CM_MESSAGE;
    compose_open();
    snap("06-compose");
    pop_view();
    compose_[0] = 0;
    push_view(V_HOME, 0);
    list_dirty_ = 1;
    snap("07-conversations");
    pop_view();
    push_view(V_MODELS, 0);
    snap("08-models");
    models_free(&models_);
    COPY(models_for_, "anthropic");
    static const char *ids[] = { "claude-fable-5-2", "claude-opus-5-5", "claude-sonnet-5-5", "claude-haiku-5-5", "claude-opus-5", "claude-sonnet-5" };
    static const char *names[] = { "Claude Fable 5.2", "Claude Opus 5.5", "Claude Sonnet 5.5", "Claude Haiku 5.5", "Claude Opus 5", "Claude Sonnet 5" };
    models_.id = xcalloc(8, sizeof(char *));
    models_.name = xcalloc(8, sizeof(char *));
    for (int i = 0; i < 6; i++) { models_.id[i] = xstrdup(ids[i]); models_.name[i] = xstrdup(names[i]); }
    models_.n = 6;
    models_.fetched = (long)time(NULL);
    models_filter();
    push_view(V_MODEL_LIST, 0);
    snap("09-model-list");
    pop_view();
    pop_view();
    providers_sort();
    push_view(V_PROVIDERS, 0);
    snap("10-providers");
    COPY(prov_id_, "anthropic");
    push_view(V_PROVIDER, 0);
    snap("11-provider");
    provider_tap(0);
    snprintf(in_.buf, sizeof in_.buf, "sk-ant-api03-example");
    kb_open(in_.buf, 390, 0);
    snap("12-key");
    pop_view();
    pop_view();
    pop_view();
    push_view(V_SETTINGS, 0);
    snap("13-settings");
    push_view(V_SECTION, SEC_READING);
    snap("14-reading");
    push_view(V_FONTS, 0);
    snap("15-fonts");
    pop_view();
    pop_view();
    push_view(V_SECTION, SEC_ANSWERS);
    snap("16-answers");
    push_view(V_STYLES, 0);
    snap("17-styles");
    pop_view();
    pop_view();
    pop_view();
    if (!web_start(wake_w)) {
        push_view(V_SETUP, 0);
        snap("18-setup");
        web_stop();
        pop_view();
    }
    COPY(link_url_, "https://en.wikipedia.org/wiki/Rayleigh_scattering");
    push_view(V_LINK, 0);
    snap("19-link");
    pop_view();
    S.dark = 1;
    snap("20-dark");
    S.dark = 0;
    return 0;
}

/* ---- scripted runs: the real loop, with a file for fingers ---- */

static void settle(double ms)
{
    double end = now_ms() + ms;
    do {
        struct pollfd p = { wake_r, POLLIN, 0 };
        poll(&p, 1, 50);
        char sink[64];
        while (read(wake_r, sink, sizeof sink) > 0) {}
        pump();
        fetch_pump();
        web_pump();
    } while (now_ms() < end);
    dirty_ = 0;
    draw();
}

int ui_script(const char *file, const char *outdir)
{
    out_dir_ = outdir;
    mkdir_p(outdir);
    if (host_open()) return 1;
    FILE *f = fopen(file, "r");
    if (!f) { fprintf(stderr, "cannot read %s\n", file); return 1; }
    char line[4000];
    int rc = 0, lineno = 0;
    draw();
    while (fgets(line, sizeof line, f)) {
        lineno++;
        line[strcspn(line, "\r\n")] = 0;
        char *arg = strchr(line, ' ');
        if (arg) *arg++ = 0; else arg = "";
        if (!line[0] || line[0] == '#') continue;
        if (!strcmp(line, "act")) {
            char name[40] = "";
            int want = -1, found = 0;
            sscanf(arg, "%39s %d", name, &want);
            draw();
            for (int i = nhits - 1; i >= 0 && !found; i--)
                if (!strcmp(act_names[hits[i].act], name) && (want < 0 || hits[i].arg == want)) {
                    Hit h = hits[i];
                    act(&h);
                    found = 1;
                }
            if (!found) { fprintf(stderr, "%s:%d: no %s %d on screen (view %d)\n", file, lineno, name, want, TOP.v); rc = 1; }
        } else if (!strcmp(line, "hold")) {
            char name[40] = "";
            int want = -1;
            sscanf(arg, "%39s %d", name, &want);
            draw();
            for (int i = nhits - 1; i >= 0; i--)
                if (!strcmp(act_names[hits[i].act], name) && (want < 0 || hits[i].arg == want)) { Hit h = hits[i]; act_long(&h); break; }
        } else if (!strcmp(line, "type")) {
            for (const char *p = arg; *p;) {
                char s[8];
                if (p[0] == '\\' && p[1] == 'n') { kb_type("\n"); p += 2; continue; }
                p += kb_char(p, s);
                kb_type(s);
            }
        } else if (!strcmp(line, "wait")) settle(atof(arg));
        else if (!strcmp(line, "waitgen")) {
            double end = now_ms() + (atof(arg) > 0 ? atof(arg) : 120000);
            settle(200);
            while ((generating() || G.running || GT.running || fetch_.running) && now_ms() < end) settle(100);
            if (generating()) { fprintf(stderr, "%s:%d: still writing\n", file, lineno); rc = 1; }
        } else if (!strcmp(line, "webcode")) {
            WebStatus ws;
            web_status(&ws);
            FILE *cf = fopen(arg, "w");
            if (cf) { fprintf(cf, "%s", ws.code); fclose(cf); }
        } else if (!strcmp(line, "setfont")) {
            COPY(S.font, arg);
            apply_settings();
        } else if (!strcmp(line, "set")) {
            char key[40] = "";
            int v = 0;
            sscanf(arg, "%39s %d", key, &v);
            const Opt *o = opt_find(key);
            if (o) { *o->val = CLAMP(v, 0, o->n - 1); apply_settings(); }
        } else if (!strcmp(line, "snap")) snap(arg);
        else if (!strcmp(line, "page")) flip(atoi(arg));
        else if (!strcmp(line, "expect")) {
            /* the last answer must contain this */
            const char *t = C->n ? C->msg[C->n - 1].text : "";
            if (!strstr(t ? t : "", arg)) { fprintf(stderr, "%s:%d: answer lacks \"%s\": %.200s | error: %s\n", file, lineno, arg, t ? t : "", C->n && C->msg[C->n - 1].error ? C->msg[C->n - 1].error : "-"); rc = 1; }
        } else if (!strcmp(line, "print")) {
            for (int i = 0; i < C->n; i++) {
                Msg *m = &C->msg[i];
                printf("[%s%s%s] %s\n", m->role == R_USER ? "you" : "ai", m->model ? " " : "", m->model ? m->model : "", m->text);
                if (m->thinking) printf("  (thinking: %.80s)\n", m->thinking);
                for (int k = 0; k < m->nsrc; k++) printf("  [%d] %s\n", k + 1, m->src[k].url);
                if (m->error) printf("  (%s: %s)\n", m->stopped ? "note" : "error", m->error);
            }
            printf("title: %s\n", C->title);
        } else { fprintf(stderr, "%s:%d: unknown command %s\n", file, lineno, line); rc = 1; }
        draw();
    }
    fclose(f);
    stop_generation(1);
    if (GT.running) { ai_cancel(&GT); gen_collect(&GT); }
    web_stop();
    if (C && C->n) chat_save(C);
    settings_save();
    return rc;
}
