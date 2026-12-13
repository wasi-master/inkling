#include "store.h"
#include "cJSON.h"

#include <dirent.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

Settings S;
Account *accounts;
int naccounts;

static cJSON *load_json(const char *path)
{
    char *txt;
    if (read_file(path, &txt, NULL)) return NULL;
    cJSON *j = cJSON_Parse(txt);
    free(txt);
    return j;
}

static int save_json(const char *path, cJSON *j, int pretty)
{
    char *txt = pretty ? cJSON_Print(j) : cJSON_PrintUnformatted(j);
    if (!txt) return -1;
    char tmp[1200];
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    FILE *f = fopen(tmp, "wb");
    int rc = -1;
    if (f) {
        fputs(txt, f);
        rc = commit_file(f, tmp, path);
    }
    free(txt);
    return rc;
}

static const char *jstr(const cJSON *o, const char *k, const char *dflt)
{
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(o, k);
    return cJSON_IsString(v) && v->valuestring ? v->valuestring : dflt;
}
static double jnum(const cJSON *o, const char *k, double dflt)
{
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(o, k);
    return cJSON_IsNumber(v) ? v->valuedouble : cJSON_IsBool(v) ? cJSON_IsTrue(v) : dflt;
}

/* ---- settings ---- */

const char *const sect_names[SEC_COUNT] = { "Reading", "Look", "Answers", "Typing", "Screen and power" };
static const char *const n_onoff[] = { "Off", "On" };
static const char *const n_size[] = { "1", "2", "3", "4", "5", "6", "7", "8" };
static const char *const n_line[] = { "Tight", "Normal", "Roomy" };
static const char *const n_margin[] = { "Narrow", "Normal", "Wide" };
static const char *const n_code[] = { "Small", "Normal", "Large" };
static const char *const n_bubble[] = { "Shaded", "Outlined", "Plain" };
static const char *const n_think[] = { "Off", "Light", "Medium", "Deep" };
static const char *const n_fold[] = { "Folded", "Open" };
static const char *const n_title[] = { "By hand", "Automatic" };
static const char *const n_temp[] = { "Provider's choice", "Exact (0)", "Low (0.3)", "Medium (0.7)", "High (1.0)" };
static const char *const n_max[] = { "Provider's choice", "Short (1,000)", "Medium (4,000)", "Long (16,000)" };
static const char *const n_enter[] = { "New line", "Sends" };
static const char *const n_layout[] = { "QWERTY", "AZERTY", "QWERTZ" };
static const char *const n_stream[] = { "Often", "Normally", "Rarely", "At the end" };
static const char *const n_flash[] = { "Never", "Every 4 pages", "Every 8 pages", "Every 16 pages" };
static const char *const n_idle[] = { "5 minutes", "10 minutes", "20 minutes", "1 hour", "Never" };
static const char *const n_power[] = { "Closes and sleeps", "Only closes" };
#define O(key, label, sect, field, dflt, names) { key, label, sect, &S.field, dflt, (int)ARRAY_LEN(names), names }
const Opt opts[] = {
    O("text_size", "Text size", SEC_READING, text_size, 3, n_size),
    O("line", "Line spacing", SEC_READING, line, 1, n_line),
    O("margins", "Margins", SEC_READING, margins, 1, n_margin),
    O("justify", "Straight right edge", SEC_READING, justify, 0, n_onoff),
    O("code_size", "Code size", SEC_READING, code_size, 1, n_code),
    O("code_shade", "Shade code", SEC_READING, code_shade, 1, n_onoff),
    O("dark", "Dark mode", SEC_LOOK, dark, 0, n_onoff),
    O("bubble", "Your messages", SEC_LOOK, bubble, 0, n_bubble),
    O("show_model", "Model name over answers", SEC_LOOK, show_model, 1, n_onoff),
    O("status_bar", "Clock and battery", SEC_LOOK, status_bar, 1, n_onoff),
    O("suggestions", "Ideas on an empty page", SEC_LOOK, suggestions, 1, n_onoff),
    O("think", "Thinking", SEC_ANSWERS, think, 2, n_think),
    O("show_think", "The thinking is shown", SEC_ANSWERS, show_think, 0, n_fold),
    O("web", "Web search in new chats", SEC_ANSWERS, web, 0, n_onoff),
    O("eink_hint", "Fit answers to this screen", SEC_ANSWERS, eink_hint, 1, n_onoff),
    O("auto_title", "Naming conversations", SEC_ANSWERS, auto_title, 1, n_title),
    O("temperature", "Creativity", SEC_ANSWERS, temperature, 0, n_temp),
    O("max_tokens", "Longest answer", SEC_ANSWERS, max_tokens, 0, n_max),
    O("enter_sends", "Enter key", SEC_TYPING, enter_sends, 0, n_enter),
    O("auto_caps", "Capital after a full stop", SEC_TYPING, auto_caps, 1, n_onoff),
    O("key_flash", "Keys flash when pressed", SEC_TYPING, key_flash, 1, n_onoff),
    O("layout", "Layout", SEC_TYPING, layout, 0, n_layout),
    O("stream_rate", "While writing, redraw", SEC_SCREEN, stream_rate, 1, n_stream),
    O("flash_every", "Full refresh", SEC_SCREEN, flash_every, 2, n_flash),
    O("idle_close", "Close when left alone", SEC_SCREEN, idle_close, 2, n_idle),
    O("power_key", "Power button", SEC_SCREEN, power_key, 0, n_power),
};
#undef O
const int nopts = (int)ARRAY_LEN(opts);

const Opt *opt_find(const char *key)
{
    for (int i = 0; i < nopts; i++)
        if (!strcmp(opts[i].key, key)) return &opts[i];
    return NULL;
}

const Persona *persona_find(const char *name)
{
    for (int i = 0; i < S.npersonas; i++)
        if (!strcmp(S.personas[i].name, name ? name : "")) return &S.personas[i];
    return NULL;
}

void persona_set(const char *name, const char *text)
{
    if (!name || !*name) return;
    Persona *p = (Persona *)persona_find(name);
    if (!p) {
        if (S.npersonas >= 24) return;
        S.personas = xrealloc(S.personas, sizeof(Persona) * (size_t)(S.npersonas + 1));
        p = &S.personas[S.npersonas++];
        COPY(p->name, name);
        p->text = NULL;
    }
    free(p->text);
    p->text = xstrdup(text ? text : "");
}

void persona_remove(const char *name)
{
    Persona *p = (Persona *)persona_find(name);
    if (!p || S.npersonas <= 1) return;
    free(p->text);
    int i = (int)(p - S.personas);
    memmove(S.personas + i, S.personas + i + 1, sizeof(Persona) * (size_t)(S.npersonas - i - 1));
    S.npersonas--;
    if (!persona_find(S.persona)) COPY(S.persona, S.personas[0].name);
}

void suggest_set(int i, const char *label, const char *prompt)
{
    if (i < 0 || i > S.nsug || i >= 6) return;
    if (!label || !*label) {
        if (i >= S.nsug) return;
        free(S.sug[i].prompt);
        memmove(S.sug + i, S.sug + i + 1, sizeof(Suggest) * (size_t)(S.nsug - i - 1));
        S.nsug--;
        return;
    }
    if (i == S.nsug) {
        S.sug = xrealloc(S.sug, sizeof(Suggest) * (size_t)(S.nsug + 1));
        S.sug[S.nsug++].prompt = NULL;
    }
    COPY(S.sug[i].label, label);
    free(S.sug[i].prompt);
    S.sug[i].prompt = xstrdup(prompt ? prompt : "");
}

void settings_load(void)
{
    mkdir_p(DATA_DIR "/chats");
    mkdir_p(DATA_DIR "/models");
    cJSON *j = load_json(DATA_DIR "/settings.json");
    COPY(S.provider, jstr(j, "provider", ""));
    COPY(S.model, jstr(j, "model", ""));
    for (int i = 0; i < nopts; i++) *opts[i].val = CLAMP((int)jnum(j, opts[i].key, opts[i].dflt), 0, opts[i].n - 1);
    COPY(S.font, jstr(j, "font", ""));
    free(S.instructions);
    S.instructions = xstrdup(jstr(j, "instructions", ""));
    COPY(S.last_chat, jstr(j, "last_chat", ""));
    for (int i = 0; i < S.nfav; i++) free(S.fav[i]);
    free(S.fav);
    S.fav = NULL;
    S.nfav = 0;
    const cJSON *f, *fa = cJSON_GetObjectItemCaseSensitive(j, "favourites");
    cJSON_ArrayForEach(f, fa) {
        if (!cJSON_IsString(f)) continue;
        S.fav = xrealloc(S.fav, sizeof(char *) * (size_t)(S.nfav + 1));
        S.fav[S.nfav++] = xstrdup(f->valuestring);
    }
    for (int i = 0; i < S.npersonas; i++) free(S.personas[i].text);
    S.npersonas = 0;
    cJSON_ArrayForEach(f, cJSON_GetObjectItemCaseSensitive(j, "styles")) persona_set(jstr(f, "name", ""), jstr(f, "text", ""));
    if (!S.npersonas) {
        persona_set("Plain", "");
        persona_set("Brief", "Answer in as few words as the question allows. No preamble, no recap.");
        persona_set("Tutor", "Teach. Build up from what I likely know, one step at a time, with a small example. End with one question that checks I followed.");
        persona_set("Editor", "Act as a careful editor. Fix what is wrong, keep my voice, and say briefly what you changed and why.");
    }
    COPY(S.persona, jstr(j, "style", S.personas[0].name));
    if (!persona_find(S.persona)) COPY(S.persona, S.personas[0].name);
    while (S.nsug) suggest_set(0, "", "");
    cJSON_ArrayForEach(f, cJSON_GetObjectItemCaseSensitive(j, "ideas")) suggest_set(S.nsug, jstr(f, "label", ""), jstr(f, "prompt", ""));
    if (!S.nsug && !cJSON_GetObjectItemCaseSensitive(j, "ideas")) {
        suggest_set(0, "Explain something", "Explain this to me simply, then in more depth: ");
        suggest_set(1, "Talk about a book", "I'm reading a book and want to talk about it. The book is ");
        suggest_set(2, "Help me write", "Help me write this clearly: ");
        suggest_set(3, "Translate", "Translate this into English and explain any idioms: ");
    }
    cJSON_Delete(j);
}

void settings_save(void)
{
    cJSON *j = cJSON_CreateObject();
    cJSON_AddStringToObject(j, "provider", S.provider);
    cJSON_AddStringToObject(j, "model", S.model);
    for (int i = 0; i < nopts; i++) cJSON_AddNumberToObject(j, opts[i].key, *opts[i].val);
    cJSON_AddStringToObject(j, "font", S.font);
    cJSON_AddStringToObject(j, "instructions", S.instructions ? S.instructions : "");
    cJSON_AddStringToObject(j, "style", S.persona);
    cJSON_AddStringToObject(j, "last_chat", S.last_chat);
    cJSON *fa = cJSON_AddArrayToObject(j, "favourites");
    for (int i = 0; i < S.nfav; i++) cJSON_AddItemToArray(fa, cJSON_CreateString(S.fav[i]));
    cJSON *pa = cJSON_AddArrayToObject(j, "styles");
    for (int i = 0; i < S.npersonas; i++) {
        cJSON *o = cJSON_CreateObject();
        cJSON_AddStringToObject(o, "name", S.personas[i].name);
        cJSON_AddStringToObject(o, "text", S.personas[i].text);
        cJSON_AddItemToArray(pa, o);
    }
    cJSON *sa = cJSON_AddArrayToObject(j, "ideas");
    for (int i = 0; i < S.nsug; i++) {
        cJSON *o = cJSON_CreateObject();
        cJSON_AddStringToObject(o, "label", S.sug[i].label);
        cJSON_AddStringToObject(o, "prompt", S.sug[i].prompt);
        cJSON_AddItemToArray(sa, o);
    }
    save_json(DATA_DIR "/settings.json", j, 1);
    cJSON_Delete(j);
}

int fav_find(const char *provider, const char *model)
{
    char k[220];
    snprintf(k, sizeof k, "%s\t%s", provider, model);
    for (int i = 0; i < S.nfav; i++)
        if (!strcmp(S.fav[i], k)) return i;
    return -1;
}

void fav_toggle(const char *provider, const char *model)
{
    int i = fav_find(provider, model);
    if (i >= 0) {
        free(S.fav[i]);
        memmove(S.fav + i, S.fav + i + 1, sizeof(char *) * (size_t)(S.nfav - i - 1));
        S.nfav--;
    } else {
        char k[220];
        snprintf(k, sizeof k, "%s\t%s", provider, model);
        S.fav = xrealloc(S.fav, sizeof(char *) * (size_t)(S.nfav + 1));
        S.fav[S.nfav++] = xstrdup(k);
    }
    settings_save();
}

/* ---- accounts ---- */

static const char *keys_path(void)
{
    static char p[600];
    if (p[0]) return p;
    /* Off the USB drive when we can; beside the rest when that place can't be written. */
    if (!mkdir_p(KEYS_DIR) && !access(KEYS_DIR, W_OK)) snprintf(p, sizeof p, "%s/keys.json", KEYS_DIR);
    else snprintf(p, sizeof p, "%s/keys.json", DATA_DIR);
    return p;
}

void accounts_load(void)
{
    free(accounts);
    accounts = NULL;
    naccounts = 0;
    cJSON *j = load_json(keys_path());
    const cJSON *a;
    cJSON_ArrayForEach(a, cJSON_GetObjectItemCaseSensitive(j, "accounts")) {
        Account *ac = account_make(jstr(a, "id", ""));
        if (!ac) continue;
        COPY(ac->key, jstr(a, "key", ""));
        COPY(ac->base, jstr(a, "base", ""));
        COPY(ac->name, jstr(a, "name", ""));
        COPY(ac->extra, jstr(a, "extra", ""));
        ac->proto = (int)jnum(a, "proto", 0);
        ac->custom = (int)jnum(a, "custom", 0);
    }
    cJSON_Delete(j);
}

void accounts_save(void)
{
    cJSON *j = cJSON_CreateObject(), *arr = cJSON_AddArrayToObject(j, "accounts");
    for (int i = 0; i < naccounts; i++) {
        Account *ac = &accounts[i];
        cJSON *a = cJSON_CreateObject();
        cJSON_AddStringToObject(a, "id", ac->id);
        cJSON_AddStringToObject(a, "key", ac->key);
        cJSON_AddStringToObject(a, "base", ac->base);
        if (ac->extra[0]) cJSON_AddStringToObject(a, "extra", ac->extra);
        if (ac->custom) {
            cJSON_AddStringToObject(a, "name", ac->name);
            cJSON_AddNumberToObject(a, "proto", ac->proto);
            cJSON_AddNumberToObject(a, "custom", 1);
        }
        cJSON_AddItemToArray(arr, a);
    }
    save_json(keys_path(), j, 1);
    chmod(keys_path(), 0600);
    cJSON_Delete(j);
}

Account *account_get(const char *id)
{
    for (int i = 0; i < naccounts; i++)
        if (!strcmp(accounts[i].id, id)) return &accounts[i];
    return NULL;
}

Account *account_make(const char *id)
{
    if (!id || !*id) return NULL;
    Account *a = account_get(id);
    if (a) return a;
    accounts = xrealloc(accounts, sizeof(Account) * (size_t)(naccounts + 1));
    a = &accounts[naccounts++];
    memset(a, 0, sizeof *a);
    COPY(a->id, id);
    return a;
}

void account_remove(const char *id)
{
    Account *a = account_get(id);
    if (!a) return;
    int i = (int)(a - accounts);
    memmove(accounts + i, accounts + i + 1, sizeof(Account) * (size_t)(naccounts - i - 1));
    naccounts--;
}

/* ---- model lists ---- */

void models_free(ModelList *ml)
{
    for (int i = 0; i < ml->n; i++) { free(ml->id[i]); free(ml->name[i]); }
    free(ml->id);
    free(ml->name);
    memset(ml, 0, sizeof *ml);
}

void models_cache_load(const char *provider, ModelList *out)
{
    memset(out, 0, sizeof *out);
    char p[600];
    snprintf(p, sizeof p, DATA_DIR "/models/%s.json", provider);
    cJSON *j = load_json(p);
    if (!j) return;
    out->fetched = (long)jnum(j, "fetched", 0);
    const cJSON *m, *arr = cJSON_GetObjectItemCaseSensitive(j, "models");
    int n = cJSON_GetArraySize(arr);
    out->id = xcalloc((size_t)n + 1, sizeof(char *));
    out->name = xcalloc((size_t)n + 1, sizeof(char *));
    cJSON_ArrayForEach(m, arr) {
        const char *id = jstr(m, "id", "");
        if (!*id) continue;
        out->id[out->n] = xstrdup(id);
        out->name[out->n++] = xstrdup(jstr(m, "name", ""));
    }
    cJSON_Delete(j);
}

void models_cache_save(const char *provider, const ModelList *ml)
{
    char p[600];
    snprintf(p, sizeof p, DATA_DIR "/models/%s.json", provider);
    cJSON *j = cJSON_CreateObject(), *arr;
    cJSON_AddNumberToObject(j, "fetched", (double)ml->fetched);
    arr = cJSON_AddArrayToObject(j, "models");
    for (int i = 0; i < ml->n; i++) {
        cJSON *m = cJSON_CreateObject();
        cJSON_AddStringToObject(m, "id", ml->id[i]);
        if (ml->name[i] && ml->name[i][0]) cJSON_AddStringToObject(m, "name", ml->name[i]);
        cJSON_AddItemToArray(arr, m);
    }
    save_json(p, j, 0);
    cJSON_Delete(j);
}

/* ---- conversations ---- */

static void set(char **dst, const char *s)
{
    free(*dst);
    *dst = s && *s ? xstrdup(s) : NULL;
}

void msg_clear(Msg *m)
{
    free(m->text); free(m->thinking); free(m->provider); free(m->model); free(m->attach); free(m->error);
    for (int i = 0; i < m->nsrc; i++) { free(m->src[i].url); free(m->src[i].title); }
    free(m->src);
    memset(m, 0, sizeof *m);
}

void msg_add_source(Msg *m, const char *url, const char *title)
{
    if (!url || !*url) return;
    for (int i = 0; i < m->nsrc; i++)
        if (!strcmp(m->src[i].url, url)) return;
    if (m->nsrc >= 40) return;
    m->src = xrealloc(m->src, sizeof(Source) * (size_t)(m->nsrc + 1));
    m->src[m->nsrc].url = xstrdup(url);
    m->src[m->nsrc++].title = xstrdup(title ? title : "");
}

Chat *chat_new(void)
{
    Chat *c = xcalloc(1, sizeof *c);
    static unsigned seq;
    c->created = c->updated = (long)time(NULL);
    snprintf(c->id, sizeof c->id, "%lx%02x", c->created, seq++ & 0xff);
    c->title = xstrdup("");
    COPY(c->provider, S.provider);
    COPY(c->model, S.model);
    c->think = S.think;
    c->web = S.web;
    COPY(c->persona, S.persona);
    return c;
}

Msg *chat_add(Chat *c, int role, const char *text)
{
    if (c->n == c->cap) {
        c->cap = c->cap ? c->cap * 2 : 8;
        c->msg = xrealloc(c->msg, sizeof(Msg) * (size_t)c->cap);
    }
    Msg *m = &c->msg[c->n++];
    memset(m, 0, sizeof *m);
    m->role = role;
    m->text = xstrdup(text ? text : "");
    return m;
}

void chat_truncate(Chat *c, int n)
{
    while (c->n > n) msg_clear(&c->msg[--c->n]);
}

void chat_free(Chat *c)
{
    if (!c) return;
    chat_truncate(c, 0);
    free(c->msg);
    free(c->title);
    free(c);
}

static void chat_path(const char *id, char *out, size_t cap) { snprintf(out, cap, DATA_DIR "/chats/%s.json", id); }

Chat *chat_load(const char *id)
{
    char p[600];
    if (!id || !*id || strchr(id, '/')) return NULL;
    chat_path(id, p, sizeof p);
    cJSON *j = load_json(p);
    if (!j) return NULL;
    Chat *c = xcalloc(1, sizeof *c);
    COPY(c->id, id);
    c->title = xstrdup(jstr(j, "title", ""));
    c->created = (long)jnum(j, "created", 0);
    c->updated = (long)jnum(j, "updated", 0);
    c->pinned = (int)jnum(j, "pinned", 0);
    c->titled = (int)jnum(j, "titled", 0);
    COPY(c->provider, jstr(j, "provider", ""));
    COPY(c->model, jstr(j, "model", ""));
    c->think = (int)jnum(j, "think", 0);
    c->web = (int)jnum(j, "web", 0);
    COPY(c->persona, jstr(j, "style", ""));
    const cJSON *m;
    cJSON_ArrayForEach(m, cJSON_GetObjectItemCaseSensitive(j, "messages")) {
        Msg *x = chat_add(c, !strcmp(jstr(m, "role", "user"), "assistant") ? R_ASSISTANT : R_USER, jstr(m, "text", ""));
        set(&x->thinking, jstr(m, "thinking", NULL));
        set(&x->provider, jstr(m, "provider", NULL));
        set(&x->model, jstr(m, "model", NULL));
        set(&x->attach, jstr(m, "attach", NULL));
        set(&x->error, jstr(m, "error", NULL));
        x->in_tok = (int)jnum(m, "in", 0);
        x->out_tok = (int)jnum(m, "out", 0);
        x->stopped = (int)jnum(m, "stopped", 0);
        x->secs = jnum(m, "secs", 0);
        x->think_secs = jnum(m, "think_secs", 0);
        const cJSON *s;
        cJSON_ArrayForEach(s, cJSON_GetObjectItemCaseSensitive(m, "sources")) msg_add_source(x, jstr(s, "url", ""), jstr(s, "title", ""));
    }
    cJSON_Delete(j);
    return c;
}

/* The list is one line per conversation, so opening it reads one small file. */
#define INDEX DATA_DIR "/chats/index.tsv"

static void tsv_clean(char *s)
{
    for (; *s; s++)
        if (*s == '\t' || *s == '\n' || *s == '\r') *s = ' ';
}

static int info_cmp(const void *a, const void *b)
{
    const ChatInfo *x = a, *y = b;
    if (x->pinned != y->pinned) return y->pinned - x->pinned;
    return x->updated < y->updated ? 1 : x->updated > y->updated ? -1 : 0;
}

static int index_rebuild(ChatInfo **out)
{
    DIR *d = opendir(DATA_DIR "/chats");
    ChatInfo *v = NULL;
    int n = 0;
    struct dirent *e;
    while (d && (e = readdir(d))) {
        size_t l = strlen(e->d_name);
        if (l < 6 || l > 28 || strcmp(e->d_name + l - 5, ".json")) continue;
        char id[24];
        snprintf(id, sizeof id, "%.*s", (int)(l - 5), e->d_name);
        Chat *c = chat_load(id);
        if (!c) continue;
        v = xrealloc(v, sizeof(ChatInfo) * (size_t)(n + 1));
        ChatInfo *ci = &v[n++];
        memset(ci, 0, sizeof *ci);
        COPY(ci->id, c->id);
        COPY(ci->title, c->title);
        COPY(ci->model, c->model);
        ci->updated = c->updated;
        ci->pinned = c->pinned;
        ci->nmsg = c->n;
        chat_free(c);
    }
    if (d) closedir(d);
    *out = v;
    return n;
}

static void index_write(ChatInfo *v, int n)
{
    FILE *f = fopen(INDEX ".tmp", "wb");
    if (!f) return;
    for (int i = 0; i < n; i++) {
        tsv_clean(v[i].title);
        tsv_clean(v[i].model);
        fprintf(f, "%s\t%ld\t%d\t%d\t%s\t%s\n", v[i].id, v[i].updated, v[i].pinned, v[i].nmsg, v[i].model, v[i].title);
    }
    commit_file(f, INDEX ".tmp", INDEX);
}

int chats_list(ChatInfo **out)
{
    ChatInfo *v = NULL;
    int n = 0;
    FILE *f = fopen(INDEX, "rb");
    if (!f) {
        n = index_rebuild(&v);
        index_write(v, n);
    } else {
        char line[700];
        while (fgets(line, sizeof line, f)) {
            ChatInfo ci;
            memset(&ci, 0, sizeof ci);
            char *p = line, *fld[6];
            int k = 0;
            for (; k < 6; k++) {
                fld[k] = p;
                char *t = k < 5 ? strchr(p, '\t') : NULL;
                if (!t) { k++; break; }
                *t = 0;
                p = t + 1;
            }
            if (k < 6) continue;
            fld[5][strcspn(fld[5], "\r\n")] = 0;
            COPY(ci.id, fld[0]);
            ci.updated = atol(fld[1]);
            ci.pinned = atoi(fld[2]);
            ci.nmsg = atoi(fld[3]);
            COPY(ci.model, fld[4]);
            COPY(ci.title, fld[5]);
            v = xrealloc(v, sizeof(ChatInfo) * (size_t)(n + 1));
            v[n++] = ci;
        }
        fclose(f);
    }
    if (n) qsort(v, (size_t)n, sizeof *v, info_cmp);
    *out = v;
    return n;
}

static void index_update(const Chat *c, int remove_it, const char *id)
{
    ChatInfo *v;
    int n = chats_list(&v), at = -1;
    for (int i = 0; i < n; i++)
        if (!strcmp(v[i].id, id)) at = i;
    if (remove_it) {
        if (at >= 0) { memmove(v + at, v + at + 1, sizeof *v * (size_t)(n - at - 1)); n--; }
    } else {
        if (at < 0) {
            v = xrealloc(v, sizeof *v * (size_t)(n + 1));
            at = n++;
            memset(&v[at], 0, sizeof v[at]);
            COPY(v[at].id, id);
        }
        COPY(v[at].title, c->title);
        COPY(v[at].model, c->model);
        v[at].updated = c->updated;
        v[at].pinned = c->pinned;
        v[at].nmsg = c->n;
    }
    index_write(v, n);
    free(v);
}

int chat_save(Chat *c)
{
    if (!c->n) return 0;   /* nothing said yet: nothing to keep */
    cJSON *j = cJSON_CreateObject();
    cJSON_AddStringToObject(j, "title", c->title);
    cJSON_AddNumberToObject(j, "created", (double)c->created);
    cJSON_AddNumberToObject(j, "updated", (double)c->updated);
    cJSON_AddNumberToObject(j, "pinned", c->pinned);
    cJSON_AddNumberToObject(j, "titled", c->titled);
    cJSON_AddStringToObject(j, "provider", c->provider);
    cJSON_AddStringToObject(j, "model", c->model);
    cJSON_AddNumberToObject(j, "think", c->think);
    cJSON_AddNumberToObject(j, "web", c->web);
    cJSON_AddStringToObject(j, "style", c->persona);
    cJSON *arr = cJSON_AddArrayToObject(j, "messages");
    for (int i = 0; i < c->n; i++) {
        const Msg *m = &c->msg[i];
        cJSON *o = cJSON_CreateObject();
        cJSON_AddStringToObject(o, "role", m->role == R_ASSISTANT ? "assistant" : "user");
        cJSON_AddStringToObject(o, "text", m->text ? m->text : "");
        if (m->thinking) cJSON_AddStringToObject(o, "thinking", m->thinking);
        if (m->provider) cJSON_AddStringToObject(o, "provider", m->provider);
        if (m->model) cJSON_AddStringToObject(o, "model", m->model);
        if (m->attach) cJSON_AddStringToObject(o, "attach", m->attach);
        if (m->error) cJSON_AddStringToObject(o, "error", m->error);
        if (m->in_tok) cJSON_AddNumberToObject(o, "in", m->in_tok);
        if (m->out_tok) cJSON_AddNumberToObject(o, "out", m->out_tok);
        if (m->stopped) cJSON_AddNumberToObject(o, "stopped", 1);
        if (m->secs > 0) cJSON_AddNumberToObject(o, "secs", m->secs);
        if (m->think_secs > 0) cJSON_AddNumberToObject(o, "think_secs", m->think_secs);
        if (m->nsrc) {
            cJSON *sa = cJSON_AddArrayToObject(o, "sources");
            for (int k = 0; k < m->nsrc; k++) {
                cJSON *s = cJSON_CreateObject();
                cJSON_AddStringToObject(s, "url", m->src[k].url);
                cJSON_AddStringToObject(s, "title", m->src[k].title);
                cJSON_AddItemToArray(sa, s);
            }
        }
        cJSON_AddItemToArray(arr, o);
    }
    char p[600];
    chat_path(c->id, p, sizeof p);
    int rc = save_json(p, j, 0);
    cJSON_Delete(j);
    if (!rc) index_update(c, 0, c->id);
    return rc;
}

void chat_delete(const char *id)
{
    char p[600];
    chat_path(id, p, sizeof p);
    unlink(p);
    index_update(NULL, 1, id);
}

/* A plain text copy in documents/, so the conversation reads like a book. */
char *chat_export(const Chat *c, char *err, int cap)
{
    if (mkdir_p(EXPORT_DIR)) { snprintf(err, (size_t)cap, "Couldn't write to the Kindle's storage"); return NULL; }
    char name[120], path[800];
    size_t o = 0;
    for (const char *s = c->title[0] ? c->title : "Conversation"; *s && o + 1 < 80; s++)
        name[o++] = strchr("/\\:*?\"<>|\t\n", *s) ? ' ' : *s;
    name[o] = 0;
    str_trim(name);
    snprintf(path, sizeof path, "%s/%s.txt", EXPORT_DIR, name[0] ? name : "Conversation");
    FILE *f = fopen(path, "wb");
    if (!f) { snprintf(err, (size_t)cap, "Couldn't write to the Kindle's storage"); return NULL; }
    fprintf(f, "%s\n\n", c->title[0] ? c->title : "Conversation");
    for (int i = 0; i < c->n; i++) {
        const Msg *m = &c->msg[i];
        fprintf(f, "%s\n\n%s\n\n", m->role == R_USER ? "YOU" : m->model ? m->model : "ASSISTANT", m->text ? m->text : "");
        for (int k = 0; k < m->nsrc; k++) fprintf(f, "[%d] %s\n", k + 1, m->src[k].url);
        if (m->nsrc) fputc('\n', f);
    }
    if (ferror(f) | fclose(f)) { snprintf(err, (size_t)cap, "The Kindle's storage is full"); unlink(path); return NULL; }
    return xstrdup(path);
}
