/* inkling            open the app
 * inkling version
 * inkling flash      one full refresh of whatever the screen holds
 * inkling ask <provider> <model> <question...>      ask from the command line
 * inkling models <provider>                         list a provider's models
 * inkling key <provider> <key> [address]            store a key (tests, scripts)
 * inkling snapshot <dir>, inkling script <file> <dir>     draw the screens / run a scripted session, for tests */
#include "ai.h"
#include "common.h"
#include "gfx.h"

#include <fcntl.h>
#include <poll.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

int ui_script(const char *file, const char *outdir);

static int cmd_ask(int argc, char **argv)
{
    if (argc < 5) { fprintf(stderr, "usage: inkling ask <provider> <model> <question>\n"); return 2; }
    settings_load();
    accounts_load();
    providers_refresh();
    Chat *c = chat_new();
    COPY(c->provider, argv[2]);
    COPY(c->model, argv[3]);
    if (getenv("INKLING_WEB")) c->web = 1;
    if (getenv("INKLING_THINK")) c->think = atoi(getenv("INKLING_THINK"));
    Buf q = { 0 };
    for (int i = 4; i < argc; i++) buf_addf(&q, "%s%s", i > 4 ? " " : "", argv[i]);
    chat_add(c, R_USER, q.s);
    int fds[2];
    if (pipe(fds)) return 1;
    fcntl(fds[0], F_SETFL, O_NONBLOCK);
    Gen g;
    gen_init(&g, fds[1]);
    char err[300];
    if (ai_start(&g, c, c->n, getenv("INKLING_TITLE") ? AI_TITLE : AI_CHAT, err, sizeof err)) { fprintf(stderr, "%s\n", err); return 1; }
    size_t shown = 0, tshown = 0;
    int done = 0, rc = 0;
    while (!done) {
        struct pollfd p = { fds[0], POLLIN, 0 };
        poll(&p, 1, 500);
        char sink[64];
        while (read(fds[0], sink, sizeof sink) > 0) {}
        pthread_mutex_lock(&g.mu);
        if (g.think.n > tshown) { fprintf(stderr, "%s", g.think.s + tshown); tshown = g.think.n; }
        if (g.text.n > shown) {
            if (tshown && !shown) fprintf(stderr, "\n---\n");
            fwrite(g.text.s + shown, 1, g.text.n - shown, stdout);
            fflush(stdout);
            shown = g.text.n;
        }
        done = g.done;
        if (done) {
            printf("\n");
            for (int i = 0; i < g.nsrc; i++) fprintf(stderr, "[%d] %s %s\n", i + 1, g.src[i].url, g.src[i].title);
            fprintf(stderr, "tokens in %d out %d, thought %.1f s%s%s\n", g.in_tok, g.out_tok, g.think_ms / 1000, g.model[0] ? ", model " : "", g.model);
            if (g.stop_note[0]) fprintf(stderr, "note: %s\n", g.stop_note);
            if (g.err[0]) { fprintf(stderr, "error: %s\n", g.err); rc = 1; }
        }
        pthread_mutex_unlock(&g.mu);
    }
    gen_collect(&g);
    return rc;
}

static int cmd_models(int argc, char **argv)
{
    if (argc < 3) return 2;
    settings_load();
    accounts_load();
    providers_refresh();
    const Provider *p = provider_find(argv[2]);
    if (!p) { fprintf(stderr, "no such provider\n"); return 1; }
    ModelList ml;
    char err[400];
    if (ai_fetch_models(p, &ml, NULL, err, sizeof err)) { fprintf(stderr, "%s\n", err); return 1; }
    for (int i = 0; i < ml.n; i++) printf("%s\t%s\n", ml.id[i], ml.name[i]);
    return 0;
}

static int cmd_key(int argc, char **argv)
{
    if (argc < 4) return 2;
    settings_load();
    accounts_load();
    providers_refresh();
    if (!provider_find(argv[2])) { fprintf(stderr, "no such provider\n"); return 1; }
    Account *a = account_make(argv[2]);
    COPY(a->key, argv[3]);
    if (argc > 4) COPY(a->base, argv[4]);
    accounts_save();
    return 0;
}

int main(int argc, char **argv)
{
    const char *mode = argc > 1 ? argv[1] : "ui";
    if (!strcmp(mode, "version")) { printf("Inkling %s\n", INK_VERSION); return 0; }
    if (!strcmp(mode, "flash")) {
        if (screen_open()) return 1;
        screen_flash();
        screen_close();
        return 0;
    }
    mkdir_p(DATA_DIR);
    if (!strcmp(mode, "ask")) return cmd_ask(argc, argv);
    if (!strcmp(mode, "models")) return cmd_models(argc, argv);
    if (!strcmp(mode, "key")) return cmd_key(argc, argv);
    if (!strcmp(mode, "snapshot") && argc > 2) return ui_snapshot(argv[2]);
    if (!strcmp(mode, "script") && argc > 3) return ui_script(argv[2], argv[3]);
    if (!strcmp(mode, "ui")) return ui_main();
    fprintf(stderr, "usage: inkling [ui|version|flash|ask|models|key]\n");
    return 2;
}
