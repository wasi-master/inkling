/* Providers and the four ways of talking to them:
 *   - OpenAI chat completions, which nearly everyone else copies
 *   - OpenAI responses (OpenAI itself: reasoning summaries, web search)
 *   - Anthropic messages
 *   - Google Gemini generateContent
 * A request is built at up to three levels of ambition. If a provider turns
 * the full one down as malformed (an older model, a stricter clone), the next
 * plainer one is tried, and the level that worked is remembered per model. */
#include "ai.h"
#include "net.h"
#include "cJSON.h"

#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <unistd.h>

const char *const proto_names[PROTO_COUNT] = { "OpenAI-compatible", "Anthropic-compatible", "Gemini-compatible", "OpenAI Responses" };

/* ===================================================================== */
/* The providers                                                           */
/* ===================================================================== */

typedef struct { const char *id, *name, *base, *keys_url, *models; int proto, flags; } Builtin;

static const Builtin builtins[] = {
    { "anthropic", "Anthropic", "https://api.anthropic.com/v1", "platform.claude.com", NULL, PROTO_ANTHROPIC, PF_WEB },
    { "openai", "OpenAI", "https://api.openai.com/v1", "platform.openai.com/api-keys", NULL, PROTO_RESPONSES, PF_WEB },
    { "google", "Google Gemini", "https://generativelanguage.googleapis.com/v1beta", "aistudio.google.com/apikey", NULL, PROTO_GEMINI, PF_WEB },
    { "openrouter", "OpenRouter", "https://openrouter.ai/api/v1", "openrouter.ai/keys", NULL, PROTO_OPENAI, PF_WEB },
    { "xai", "xAI Grok", "https://api.x.ai/v1", "console.x.ai", NULL, PROTO_OPENAI, 0 },
    { "mistral", "Mistral", "https://api.mistral.ai/v1", "console.mistral.ai", NULL, PROTO_OPENAI, 0 },
    { "deepseek", "DeepSeek", "https://api.deepseek.com/v1", "platform.deepseek.com", NULL, PROTO_OPENAI, 0 },
    { "groq", "Groq", "https://api.groq.com/openai/v1", "console.groq.com/keys", NULL, PROTO_OPENAI, 0 },
    { "perplexity", "Perplexity", "https://api.perplexity.ai", "perplexity.ai/settings/api",
      "sonar\nsonar-pro\nsonar-reasoning-pro\nsonar-deep-research", PROTO_OPENAI, PF_NO_LIST | PF_WEB_ALWAYS },
    { "cerebras", "Cerebras", "https://api.cerebras.ai/v1", "cloud.cerebras.ai", NULL, PROTO_OPENAI, 0 },
    { "together", "Together AI", "https://api.together.xyz/v1", "api.together.ai", NULL, PROTO_OPENAI, 0 },
    { "fireworks", "Fireworks AI", "https://api.fireworks.ai/inference/v1", "fireworks.ai", NULL, PROTO_OPENAI, 0 },
    { "cohere", "Cohere", "https://api.cohere.ai/compatibility/v1", "dashboard.cohere.com", NULL, PROTO_OPENAI, 0 },
    { "huggingface", "Hugging Face", "https://router.huggingface.co/v1", "huggingface.co/settings/tokens", NULL, PROTO_OPENAI, 0 },
    { "nvidia", "NVIDIA NIM", "https://integrate.api.nvidia.com/v1", "build.nvidia.com", NULL, PROTO_OPENAI, 0 },
    { "sambanova", "SambaNova", "https://api.sambanova.ai/v1", "cloud.sambanova.ai", NULL, PROTO_OPENAI, 0 },
    { "hyperbolic", "Hyperbolic", "https://api.hyperbolic.xyz/v1", "app.hyperbolic.ai", NULL, PROTO_OPENAI, 0 },
    { "deepinfra", "DeepInfra", "https://api.deepinfra.com/v1/openai", "deepinfra.com", NULL, PROTO_OPENAI, 0 },
    { "novita", "Novita AI", "https://api.novita.ai/openai/v1", "novita.ai", NULL, PROTO_OPENAI, 0 },
    { "nebius", "Nebius", "https://api.tokenfactory.nebius.com/v1", "tokenfactory.nebius.com", NULL, PROTO_OPENAI, 0 },
    { "moonshot", "Moonshot Kimi", "https://api.moonshot.ai/v1", "platform.moonshot.ai", NULL, PROTO_OPENAI, 0 },
    { "zai", "Z.ai (Zhipu GLM)", "https://api.z.ai/api/paas/v4", "z.ai", NULL, PROTO_OPENAI, 0 },
    { "dashscope", "Alibaba Qwen", "https://dashscope-intl.aliyuncs.com/compatible-mode/v1", "alibabacloud.com Model Studio", NULL, PROTO_OPENAI, 0 },
    { "minimax", "MiniMax", "https://api.minimax.io/v1", "minimax.io", NULL, PROTO_OPENAI, 0 },
    { "siliconflow", "SiliconFlow", "https://api.siliconflow.com/v1", "siliconflow.com", NULL, PROTO_OPENAI, 0 },
    { "github", "GitHub Models", "https://models.github.ai/inference", "github.com/settings/tokens", NULL, PROTO_OPENAI, PF_NO_LIST },
    { "vercel", "Vercel AI Gateway", "https://ai-gateway.vercel.sh/v1", "vercel.com/ai-gateway", NULL, PROTO_OPENAI, 0 },
    { "venice", "Venice", "https://api.venice.ai/api/v1", "venice.ai", NULL, PROTO_OPENAI, 0 },
    { "chutes", "Chutes", "https://llm.chutes.ai/v1", "chutes.ai", NULL, PROTO_OPENAI, 0 },
    { "featherless", "Featherless", "https://api.featherless.ai/v1", "featherless.ai", NULL, PROTO_OPENAI, 0 },
    { "ollama-cloud", "Ollama Cloud", "https://ollama.com/v1", "ollama.com/settings/keys", NULL, PROTO_OPENAI, 0 },
    { "azure", "Azure OpenAI", "", "https://NAME.openai.azure.com/openai/v1", NULL, PROTO_OPENAI, PF_NEEDS_BASE | PF_NO_LIST },
    { "cloudflare", "Cloudflare Workers AI", "", "https://api.cloudflare.com/client/v4/accounts/ID/ai/v1", NULL, PROTO_OPENAI, PF_NEEDS_BASE | PF_NO_LIST },
    { "ollama", "Ollama (your computer)", "", "http://192.168.0.10:11434/v1", NULL, PROTO_OPENAI, PF_LOCAL },
    { "lmstudio", "LM Studio (your computer)", "", "http://192.168.0.10:1234/v1", NULL, PROTO_OPENAI, PF_LOCAL },
    { "llamacpp", "llama.cpp server", "", "http://192.168.0.10:8080/v1", NULL, PROTO_OPENAI, PF_LOCAL },
    { "jan", "Jan", "", "http://192.168.0.10:1337/v1", NULL, PROTO_OPENAI, PF_LOCAL },
    { "litellm", "LiteLLM / Open WebUI / vLLM", "", "http://192.168.0.10:4000/v1", NULL, PROTO_OPENAI, PF_LOCAL },
};

static Provider *provs;
static int nprovs;

void providers_refresh(void)
{
    free(provs);
    int ncustom = 0;
    for (int i = 0; i < naccounts; i++) ncustom += accounts[i].custom != 0;
    provs = xcalloc(ARRAY_LEN(builtins) + (size_t)ncustom + 1, sizeof *provs);
    nprovs = 0;
    for (size_t i = 0; i < ARRAY_LEN(builtins); i++) {
        Provider *p = &provs[nprovs++];
        const Builtin *b = &builtins[i];
        COPY(p->id, b->id);
        COPY(p->name, b->name);
        COPY(p->base, b->base);
        p->keys_url = b->keys_url;
        p->models = b->models;
        p->proto = b->proto;
        p->flags = b->flags;
    }
    for (int i = 0; i < naccounts; i++) {
        const Account *a = &accounts[i];
        if (!a->custom) continue;
        Provider *p = &provs[nprovs++];
        COPY(p->id, a->id);
        COPY(p->name, a->name[0] ? a->name : "Custom");
        p->proto = CLAMP(a->proto, 0, PROTO_COUNT - 1);
        p->flags = PF_CUSTOM | PF_NEEDS_BASE | (p->proto != PROTO_OPENAI ? PF_WEB : 0);
        p->keys_url = "";
    }
}

int providers_count(void) { if (!provs) providers_refresh(); return nprovs; }
const Provider *provider_at(int i) { return i >= 0 && i < providers_count() ? &provs[i] : NULL; }

const Provider *provider_find(const char *id)
{
    for (int i = 0; i < providers_count(); i++)
        if (!strcmp(provs[i].id, id)) return &provs[i];
    return NULL;
}

void provider_base(const Provider *p, char *out, size_t cap)
{
    const Account *a = account_get(p->id);
    snprintf(out, cap, "%s", a && a->base[0] ? a->base : p->base);
    size_t n = strlen(out);
    while (n && (out[n - 1] == '/' || out[n - 1] == ' ')) out[--n] = 0;
}

int provider_ready(const Provider *p)
{
    const Account *a = account_get(p->id);
    if (!a) return 0;
    if (p->flags & (PF_LOCAL | PF_CUSTOM)) return a->base[0] != 0;
    if (p->flags & PF_NEEDS_BASE) return a->base[0] && a->key[0];
    return a->key[0] != 0;
}

int provider_can_web(const Provider *p) { return p && (p->flags & (PF_WEB | PF_WEB_ALWAYS)) != 0; }

/* ===================================================================== */
/* The level that worked, per model                                        */
/* ===================================================================== */

#define LEVELS DATA_DIR "/levels.tsv"
static struct { char key[220]; int level; } *lv;
static int nlv, lv_loaded;
static pthread_mutex_t lv_mu = PTHREAD_MUTEX_INITIALIZER;

static void lv_load(void)
{
    lv_loaded = 1;
    FILE *f = fopen(LEVELS, "rb");
    if (!f) return;
    char line[300];
    while (fgets(line, sizeof line, f)) {
        char *t = strchr(line, '\t');
        if (!t) continue;
        *t = 0;
        lv = xrealloc(lv, sizeof *lv * (size_t)(nlv + 1));
        COPY(lv[nlv].key, line);
        lv[nlv++].level = atoi(t + 1);
    }
    fclose(f);
}

static int lv_get(const char *key)
{
    int r = 0;
    pthread_mutex_lock(&lv_mu);
    if (!lv_loaded) lv_load();
    for (int i = 0; i < nlv; i++)
        if (!strcmp(lv[i].key, key)) r = lv[i].level;
    pthread_mutex_unlock(&lv_mu);
    return r;
}

static void lv_set(const char *key, int level)
{
    pthread_mutex_lock(&lv_mu);
    if (!lv_loaded) lv_load();
    int at = -1;
    for (int i = 0; i < nlv; i++)
        if (!strcmp(lv[i].key, key)) at = i;
    if (at < 0) {
        lv = xrealloc(lv, sizeof *lv * (size_t)(nlv + 1));
        at = nlv++;
        COPY(lv[at].key, key);
    }
    lv[at].level = level;
    FILE *f = fopen(LEVELS ".tmp", "wb");
    if (f) {
        for (int i = 0; i < nlv; i++) fprintf(f, "%s\t%d\n", lv[i].key, lv[i].level);
        commit_file(f, LEVELS ".tmp", LEVELS);
    }
    pthread_mutex_unlock(&lv_mu);
}

/* ===================================================================== */
/* Building the request                                                    */
/* ===================================================================== */

#define MAX_LEVELS 3
#define MAX_HDR 6

typedef struct {
    Gen *g;
    int proto, mode, nlevels, level0, web;
    char provider[40], model[160], lkey[220], url[900];
    char *body[MAX_LEVELS];
    char *hdr[MAX_LEVELS][MAX_HDR];
    /* while reading the answer */
    Buf line, raw, tag;
    int got, in_think, sse;
    int cites[8], ncites;
} Job;

static const char *jstr(const cJSON *o, const char *k, const char *dflt)
{
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(o, k);
    return cJSON_IsString(v) && v->valuestring ? v->valuestring : dflt;
}
static const cJSON *jobj(const cJSON *o, const char *k) { return cJSON_GetObjectItemCaseSensitive(o, k); }
static int jint(const cJSON *o, const char *k)
{
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(o, k);
    return cJSON_IsNumber(v) ? (int)v->valuedouble : 0;
}

typedef struct { char *text; char *b64[4]; char mime[4][24]; int nimg; } Parts;

static void parts_free(Parts *p)
{
    free(p->text);
    for (int i = 0; i < p->nimg; i++) free(p->b64[i]);
}

static const char *image_mime(const char *path)
{
    const char *x = strrchr(path, '.');
    if (!x) return NULL;
    if (!strcasecmp(x, ".png")) return "image/png";
    if (!strcasecmp(x, ".jpg") || !strcasecmp(x, ".jpeg")) return "image/jpeg";
    if (!strcasecmp(x, ".gif")) return "image/gif";
    if (!strcasecmp(x, ".webp")) return "image/webp";
    return NULL;
}

/* A message as the provider gets it: its text, the text files attached to it
 * written out in front, and its pictures. */
static void msg_parts(const Msg *m, Parts *out)
{
    memset(out, 0, sizeof *out);
    Buf b = { 0 };
    for (const char *p = m->attach; p && *p;) {
        size_t n = strcspn(p, "\n");
        char path[800];
        snprintf(path, sizeof path, "%.*s", (int)n, p);
        p += n + (p[n] == '\n');
        if (!path[0]) continue;
        const char *mime = image_mime(path);
        char *data;
        size_t len;
        if (read_file(path, &data, &len)) {
            buf_addf(&b, "[The attached file %s is no longer on the Kindle.]\n\n", path_base(path));
            continue;
        }
        if (mime && out->nimg < 4) {
            COPY(out->mime[out->nimg], mime);
            out->b64[out->nimg++] = b64_encode((const unsigned char *)data, len);
        } else if (!mime) {
            buf_addf(&b, "<attachment name=\"%s\">\n", path_base(path));
            buf_add(&b, data, len);
            buf_adds(&b, "\n</attachment>\n\n");
        }
        free(data);
    }
    buf_adds(&b, m->text ? m->text : "");
    out->text = b.s ? b.s : xstrdup("");
}

static char *system_text(const Chat *c)
{
    Buf b = { 0 };
    if (S.instructions && S.instructions[0]) buf_addf(&b, "%s\n\n", S.instructions);
    const Persona *ps = persona_find(c->persona);
    if (ps && ps->text && ps->text[0]) buf_addf(&b, "%s\n\n", ps->text);
    if (S.eink_hint)
        buf_adds(&b, "The reader is on a Kindle: a 6-inch black-and-white e-ink screen that shows Markdown, tables, code and "
                     "simple LaTeX maths. Don't use emoji. Keep tables to a few narrow columns and code lines short.\n\n");
    time_t t = time(NULL);
    struct tm tm;
    localtime_r(&t, &tm);
    char d[40];
    strftime(d, sizeof d, "%A, %e %B %Y", &tm);
    buf_addf(&b, "Today is %s.", d);
    return b.s;
}

static const char *effort_name(int think) { return think <= 1 ? "low" : think == 2 ? "medium" : "high"; }

/* What the title request says, built from the first exchange. */
static char *title_prompt(const Chat *c, int upto)
{
    Buf b = { 0 };
    buf_adds(&b, "Give this conversation a short title: at most six words, in the language it is written in, "
                 "with no quotation marks and no full stop. Reply with the title and nothing else.\n\n<conversation>\n");
    int users = 0, bots = 0;
    for (int i = 0; i < upto && i < c->n; i++) {
        const Msg *m = &c->msg[i];
        if (!m->text || !m->text[0]) continue;
        if (m->role == R_USER ? users++ : bots++) continue;   /* the first of each is enough for a name */
        size_t n = strlen(m->text), cut = MIN(n, (size_t)1500);
        while (cut < n && ((unsigned char)m->text[cut] & 0xC0) == 0x80) cut--;
        buf_addf(&b, "%s: ", m->role == R_USER ? "User" : "Assistant");
        buf_add(&b, m->text, cut);
        buf_adds(&b, cut < n ? " [...]\n\n" : "\n\n");
    }
    buf_adds(&b, "</conversation>");
    return b.s;
}

typedef struct { int role; Parts p; } Turn;

static int turns_build(const Chat *c, int upto, int mode, Turn **out)
{
    Turn *t = xcalloc((size_t)upto + 1, sizeof *t);
    int n = 0;
    if (mode == AI_TITLE) {
        t[0].role = R_USER;
        t[0].p.text = title_prompt(c, upto);
        *out = t;
        return 1;
    }
    for (int i = 0; i < upto && i < c->n; i++) {
        const Msg *m = &c->msg[i];
        if (m->role == R_ASSISTANT && (!m->text || !m->text[0])) continue;
        t[n].role = m->role;
        msg_parts(m, &t[n].p);
        n++;
    }
    *out = t;
    return n;
}

static void add_hdr(Job *j, int level, const char *fmt, const char *val)
{
    for (int i = 0; i < MAX_HDR - 1; i++)
        if (!j->hdr[level][i]) {
            size_t n = strlen(fmt) + strlen(val) + 1;
            j->hdr[level][i] = xmalloc(n);
            snprintf(j->hdr[level][i], n, fmt, val);
            return;
        }
}

static cJSON *text_part(const char *type, const char *text)
{
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "type", type);
    cJSON_AddStringToObject(o, "text", text);
    return o;
}

static char *data_url(const Parts *p, int k)
{
    size_t n = strlen(p->b64[k]) + 64;
    char *u = xmalloc(n);
    snprintf(u, n, "data:%s;base64,%s", p->mime[k], p->b64[k]);
    return u;
}

static const double temps_[] = { -1, 0, 0.3, 0.7, 1.0 };
static const int maxtok_[] = { 0, 1000, 4000, 16000 };

/* The user's own request fields for this provider, laid over ours. */
static void add_extra(const Job *j, cJSON *r, int level)
{
    const Account *a = account_get(j->provider);
    if (!a || !a->extra[0] || level == j->nlevels - 1 || j->mode != AI_CHAT) return;
    cJSON *x = cJSON_Parse(a->extra);
    if (cJSON_IsObject(x))
        for (cJSON *it = x->child, *next; it; it = next) {
            next = it->next;
            cJSON_DetachItemViaPointer(x, it);
            cJSON_DeleteItemFromObjectCaseSensitive(r, it->string);
            cJSON_AddItemToObject(r, it->string, it);
        }
    cJSON_Delete(x);
}

static char *body_openai(const Job *j, const Turn *t, int nt, const char *sys, int think, int level)
{
    cJSON *r = cJSON_CreateObject(), *msgs;
    cJSON_AddStringToObject(r, "model", j->model);
    cJSON_AddBoolToObject(r, "stream", 1);
    msgs = cJSON_AddArrayToObject(r, "messages");
    if (sys && *sys && j->mode == AI_CHAT) {
        cJSON *m = cJSON_CreateObject();
        cJSON_AddStringToObject(m, "role", "system");
        cJSON_AddStringToObject(m, "content", sys);
        cJSON_AddItemToArray(msgs, m);
    }
    for (int i = 0; i < nt; i++) {
        cJSON *m = cJSON_CreateObject();
        cJSON_AddStringToObject(m, "role", t[i].role == R_USER ? "user" : "assistant");
        if (t[i].p.nimg) {
            cJSON *arr = cJSON_AddArrayToObject(m, "content");
            cJSON_AddItemToArray(arr, text_part("text", t[i].p.text));
            for (int k = 0; k < t[i].p.nimg; k++) {
                cJSON *im = cJSON_CreateObject(), *u = cJSON_CreateObject();
                char *url = data_url(&t[i].p, k);
                cJSON_AddStringToObject(im, "type", "image_url");
                cJSON_AddStringToObject(u, "url", url);
                cJSON_AddItemToObject(im, "image_url", u);
                cJSON_AddItemToArray(arr, im);
                free(url);
            }
        } else cJSON_AddStringToObject(m, "content", t[i].p.text);
        cJSON_AddItemToArray(msgs, m);
    }
    if (level == 0) {
        cJSON *so = cJSON_AddObjectToObject(r, "stream_options");
        cJSON_AddBoolToObject(so, "include_usage", 1);
        int router = !strcmp(j->provider, "openrouter");
        if (think > 0 && j->mode == AI_CHAT) {
            if (router) cJSON_AddStringToObject(cJSON_AddObjectToObject(r, "reasoning"), "effort", effort_name(think));
            else cJSON_AddStringToObject(r, "reasoning_effort", effort_name(think));
        }
        if (j->web && router) {
            cJSON *pl = cJSON_AddArrayToObject(r, "plugins"), *w = cJSON_CreateObject();
            cJSON_AddStringToObject(w, "id", "web");
            cJSON_AddItemToArray(pl, w);
        }
        if (j->mode == AI_CHAT && S.temperature) cJSON_AddNumberToObject(r, "temperature", temps_[S.temperature]);
        if (j->mode == AI_CHAT && S.max_tokens) cJSON_AddNumberToObject(r, "max_tokens", maxtok_[S.max_tokens]);
    }
    add_extra(j, r, level);
    char *s = cJSON_PrintUnformatted(r);
    cJSON_Delete(r);
    return s;
}

static char *body_responses(const Job *j, const Turn *t, int nt, const char *sys, int think, int level)
{
    cJSON *r = cJSON_CreateObject(), *in;
    cJSON_AddStringToObject(r, "model", j->model);
    cJSON_AddBoolToObject(r, "stream", 1);
    cJSON_AddBoolToObject(r, "store", 0);
    if (sys && *sys && j->mode == AI_CHAT) cJSON_AddStringToObject(r, "instructions", sys);
    in = cJSON_AddArrayToObject(r, "input");
    for (int i = 0; i < nt; i++) {
        cJSON *m = cJSON_CreateObject(), *arr;
        int user = t[i].role == R_USER;
        cJSON_AddStringToObject(m, "role", user ? "user" : "assistant");
        arr = cJSON_AddArrayToObject(m, "content");
        cJSON_AddItemToArray(arr, text_part(user ? "input_text" : "output_text", t[i].p.text));
        for (int k = 0; user && k < t[i].p.nimg; k++) {
            cJSON *im = cJSON_CreateObject();
            char *url = data_url(&t[i].p, k);
            cJSON_AddStringToObject(im, "type", "input_image");
            cJSON_AddStringToObject(im, "image_url", url);
            cJSON_AddItemToArray(arr, im);
            free(url);
        }
        cJSON_AddItemToArray(in, m);
    }
    if (level == 0 && think > 0 && j->mode == AI_CHAT) {
        cJSON *re = cJSON_AddObjectToObject(r, "reasoning");
        cJSON_AddStringToObject(re, "effort", effort_name(think));
        cJSON_AddStringToObject(re, "summary", "auto");
    }
    if (j->web) {
        cJSON *tl = cJSON_AddArrayToObject(r, "tools"), *w = cJSON_CreateObject();
        cJSON_AddStringToObject(w, "type", "web_search");
        cJSON_AddItemToArray(tl, w);
    }
    if (level == 0 && j->mode == AI_CHAT && S.max_tokens) cJSON_AddNumberToObject(r, "max_output_tokens", maxtok_[S.max_tokens]);
    add_extra(j, r, level);
    char *s = cJSON_PrintUnformatted(r);
    cJSON_Delete(r);
    return s;
}

/* Models that take a server-side fallback when a safety classifier declines. */
static int anthropic_has_fallback(const char *model)
{
    static const char *const pre[] = { "claude-fable-5-2", "claude-fable-5-1", "claude-opus-5", "claude-sonnet-5-5" };
    for (size_t i = 0; i < ARRAY_LEN(pre); i++)
        if (!strncmp(model, pre[i], strlen(pre[i]))) return 1;
    return 0;
}

/* Level 0: adaptive thinking with a readable summary, effort, the current
 * web search tool, and the fallback. Level 1: the same without the fallback.
 * Level 2: the plain request any model and any clone accepts. */
static char *body_anthropic(const Job *j, const Turn *t, int nt, const char *sys, int think, int level)
{
    cJSON *r = cJSON_CreateObject(), *msgs;
    cJSON_AddStringToObject(r, "model", j->model);
    /* the Messages API takes no sampling settings any more, so Creativity isn't sent here */
    cJSON_AddNumberToObject(r, "max_tokens", j->mode == AI_TITLE ? 2048 : S.max_tokens ? maxtok_[S.max_tokens] : level < 2 ? 64000 : 8192);
    cJSON_AddBoolToObject(r, "stream", 1);
    if (sys && *sys && j->mode == AI_CHAT) cJSON_AddStringToObject(r, "system", sys);
    msgs = cJSON_AddArrayToObject(r, "messages");
    for (int i = 0; i < nt; i++) {
        cJSON *m = cJSON_CreateObject(), *arr;
        cJSON_AddStringToObject(m, "role", t[i].role == R_USER ? "user" : "assistant");
        arr = cJSON_AddArrayToObject(m, "content");
        for (int k = 0; k < t[i].p.nimg; k++) {
            cJSON *im = cJSON_CreateObject(), *src = cJSON_CreateObject();
            cJSON_AddStringToObject(im, "type", "image");
            cJSON_AddStringToObject(src, "type", "base64");
            cJSON_AddStringToObject(src, "media_type", t[i].p.mime[k]);
            cJSON_AddStringToObject(src, "data", t[i].p.b64[k]);
            cJSON_AddItemToObject(im, "source", src);
            cJSON_AddItemToArray(arr, im);
        }
        cJSON_AddItemToArray(arr, text_part("text", t[i].p.text));
        cJSON_AddItemToArray(msgs, m);
    }
    if (level < 2) {
        int title = j->mode == AI_TITLE;
        if (think > 0 && !title) {
            cJSON *th = cJSON_AddObjectToObject(r, "thinking");
            cJSON_AddStringToObject(th, "type", "adaptive");
            cJSON_AddStringToObject(th, "display", "summarized");
        }
        cJSON_AddStringToObject(cJSON_AddObjectToObject(r, "output_config"), "effort", title || think <= 0 ? "low" : effort_name(think));
        if (level == 0 && anthropic_has_fallback(j->model)) cJSON_AddStringToObject(r, "fallbacks", "default");
    }
    if (j->web) {
        cJSON *tl = cJSON_AddArrayToObject(r, "tools"), *w = cJSON_CreateObject();
        cJSON_AddStringToObject(w, "type", level < 2 ? "web_search_20260318" : "web_search_20250305");
        cJSON_AddStringToObject(w, "name", "web_search");
        cJSON_AddNumberToObject(w, "max_uses", 5);
        cJSON_AddItemToArray(tl, w);
    }
    add_extra(j, r, level);
    char *s = cJSON_PrintUnformatted(r);
    cJSON_Delete(r);
    return s;
}

/* Level 0: thoughts shown, with a thinking level. Level 1: thoughts shown. Level 2: plain. */
static char *body_gemini(const Job *j, const Turn *t, int nt, const char *sys, int think, int level)
{
    cJSON *r = cJSON_CreateObject(), *contents = cJSON_AddArrayToObject(r, "contents");
    for (int i = 0; i < nt; i++) {
        cJSON *m = cJSON_CreateObject(), *parts, *tp = cJSON_CreateObject();
        cJSON_AddStringToObject(m, "role", t[i].role == R_USER ? "user" : "model");
        parts = cJSON_AddArrayToObject(m, "parts");
        for (int k = 0; k < t[i].p.nimg; k++) {
            cJSON *p = cJSON_CreateObject(), *d = cJSON_CreateObject();
            cJSON_AddStringToObject(d, "mimeType", t[i].p.mime[k]);
            cJSON_AddStringToObject(d, "data", t[i].p.b64[k]);
            cJSON_AddItemToObject(p, "inlineData", d);
            cJSON_AddItemToArray(parts, p);
        }
        cJSON_AddStringToObject(tp, "text", t[i].p.text);
        cJSON_AddItemToArray(parts, tp);
        cJSON_AddItemToArray(contents, m);
    }
    if (sys && *sys && j->mode == AI_CHAT) {
        cJSON *si = cJSON_AddObjectToObject(r, "systemInstruction"), *parts = cJSON_AddArrayToObject(si, "parts"), *tp = cJSON_CreateObject();
        cJSON_AddStringToObject(tp, "text", sys);
        cJSON_AddItemToArray(parts, tp);
    }
    if (level < 2 && think > 0 && j->mode == AI_CHAT) {
        cJSON *tc = cJSON_AddObjectToObject(cJSON_AddObjectToObject(r, "generationConfig"), "thinkingConfig");
        cJSON_AddBoolToObject(tc, "includeThoughts", 1);
        if (level == 0 && think != 2) cJSON_AddStringToObject(tc, "thinkingLevel", think == 1 ? "low" : "high");
    }
    if (j->web) {
        cJSON *tl = cJSON_AddArrayToObject(r, "tools"), *w = cJSON_CreateObject();
        cJSON_AddObjectToObject(w, "google_search");
        cJSON_AddItemToArray(tl, w);
    }
    if (level < 2 && j->mode == AI_CHAT && (S.temperature || S.max_tokens)) {
        cJSON *gc = cJSON_GetObjectItemCaseSensitive(r, "generationConfig");
        if (!gc) gc = cJSON_AddObjectToObject(r, "generationConfig");
        if (S.temperature) cJSON_AddNumberToObject(gc, "temperature", temps_[S.temperature]);
        if (S.max_tokens) cJSON_AddNumberToObject(gc, "maxOutputTokens", maxtok_[S.max_tokens]);
    }
    add_extra(j, r, level);
    char *s = cJSON_PrintUnformatted(r);
    cJSON_Delete(r);
    return s;
}

static void job_free(Job *j)
{
    if (!j) return;
    for (int l = 0; l < MAX_LEVELS; l++) {
        free(j->body[l]);
        for (int i = 0; i < MAX_HDR; i++) free(j->hdr[l][i]);
    }
    buf_free(&j->line);
    buf_free(&j->raw);
    buf_free(&j->tag);
    free(j);
}

/* ===================================================================== */
/* Reading the answer                                                      */
/* ===================================================================== */

static void wake(Gen *g)
{
    g->serial++;
    if (g->wake_fd >= 0 && write(g->wake_fd, "g", 1) < 0) {}
}

static void emit_text(Job *j, const char *s, size_t n)
{
    if (!n) return;
    Gen *g = j->g;
    pthread_mutex_lock(&g->mu);
    if (g->stage == 1 && g->t_think && !g->think_ms) g->think_ms = now_ms() - g->t_think;
    /* an answer doesn't begin with blank lines */
    while (!g->text.n && n && (*s == '\n' || *s == '\r')) { s++; n--; }
    if (n) {
        buf_add(&g->text, s, n);
        g->stage = 2;
        g->note[0] = 0;
    }
    j->got = 1;
    wake(g);
    pthread_mutex_unlock(&g->mu);
}

static void emit_think(Job *j, const char *s, size_t n)
{
    if (!n) return;
    Gen *g = j->g;
    pthread_mutex_lock(&g->mu);
    if (!g->t_think) g->t_think = now_ms();
    buf_add(&g->think, s, n);
    if (g->stage < 2) g->stage = 1;
    j->got = 1;
    wake(g);
    pthread_mutex_unlock(&g->mu);
}

static void set_stage(Job *j, int stage, const char *note)
{
    Gen *g = j->g;
    pthread_mutex_lock(&g->mu);
    if (stage == 1 && !g->t_think) g->t_think = now_ms();
    if (stage > g->stage || stage == 1) g->stage = MAX(g->stage, stage);
    if (note) COPY(g->note, note);
    wake(g);
    pthread_mutex_unlock(&g->mu);
}

static void set_err(Job *j, const char *msg)
{
    Gen *g = j->g;
    pthread_mutex_lock(&g->mu);
    if (!g->err[0]) COPY(g->err, msg && *msg ? msg : "The provider reported a problem");
    pthread_mutex_unlock(&g->mu);
}

static void set_stop(Job *j, const char *msg)
{
    Gen *g = j->g;
    pthread_mutex_lock(&g->mu);
    COPY(g->stop_note, msg);
    pthread_mutex_unlock(&g->mu);
}

static void set_usage(Job *j, int in, int out)
{
    Gen *g = j->g;
    pthread_mutex_lock(&g->mu);
    if (in > 0) g->in_tok = in;
    if (out > 0) g->out_tok = out;
    pthread_mutex_unlock(&g->mu);
}

static int source_add(Source **v, int *n, const char *url, const char *title)
{
    if (!url || !*url) return 0;
    for (int i = 0; i < *n; i++)
        if (!strcmp((*v)[i].url, url)) return i + 1;
    if (*n >= 40) return 0;
    *v = xrealloc(*v, sizeof(Source) * (size_t)(*n + 1));
    (*v)[*n].url = xstrdup(url);
    (*v)[*n].title = xstrdup(title ? title : "");
    return ++*n;
}

static int add_source(Job *j, const char *url, const char *title, int cited)
{
    Gen *g = j->g;
    pthread_mutex_lock(&g->mu);
    int k = cited ? source_add(&g->src, &g->nsrc, url, title) : source_add(&g->found, &g->nfound, url, title);
    pthread_mutex_unlock(&g->mu);
    return k;
}

/* Some models write their reasoning into the answer between <think> tags. */
static void feed_content(Job *j, const char *s, size_t n)
{
    if (!j->in_think && !j->tag.n && !memchr(s, '<', n)) { emit_text(j, s, n); return; }
    buf_add(&j->tag, s, n);
    for (;;) {
        const char *tag = j->in_think ? "</think>" : "<think>";
        size_t tl = strlen(tag);
        char *hit = strstr(j->tag.s, tag);
        if (hit) {
            size_t before = (size_t)(hit - j->tag.s);
            if (j->in_think) emit_think(j, j->tag.s, before);
            else emit_text(j, j->tag.s, before);
            j->in_think = !j->in_think;
            size_t rest = j->tag.n - before - tl;
            memmove(j->tag.s, hit + tl, rest + 1);
            j->tag.n = rest;
            continue;
        }
        /* keep back only an ending that could still grow into the tag */
        size_t keep = 0;
        for (size_t k = MIN(tl - 1, j->tag.n); k > 0; k--)
            if (!strncmp(j->tag.s + j->tag.n - k, tag, k)) { keep = k; break; }
        size_t out = j->tag.n - keep;
        if (j->in_think) emit_think(j, j->tag.s, out);
        else emit_text(j, j->tag.s, out);
        memmove(j->tag.s, j->tag.s + out, keep + 1);
        j->tag.n = keep;
        break;
    }
}

static void error_from(Job *j, const cJSON *e)
{
    if (cJSON_IsString(e)) { set_err(j, e->valuestring); return; }
    set_err(j, jstr(e, "message", jstr(e, "code", "")));
}

static void on_openai(Job *j, const cJSON *ev)
{
    const cJSON *e = jobj(ev, "error");
    if (e && !cJSON_IsNull(e)) { error_from(j, e); return; }
    const cJSON *ch = cJSON_GetArrayItem(jobj(ev, "choices"), 0);
    const cJSON *d = jobj(ch, "delta");
    if (!d) d = jobj(ch, "message");
    const char *r = jstr(d, "reasoning_content", jstr(d, "reasoning", NULL));
    if (r && *r) emit_think(j, r, strlen(r));
    const char *c = jstr(d, "content", NULL);
    if (c && *c) feed_content(j, c, strlen(c));
    const cJSON *an;
    cJSON_ArrayForEach(an, jobj(d, "annotations")) {
        const cJSON *u = jobj(an, "url_citation");
        if (u) add_source(j, jstr(u, "url", ""), jstr(u, "title", ""), 1);
    }
    const char *fr = jstr(ch, "finish_reason", "");
    if (!strcmp(fr, "length")) set_stop(j, "It reached the length limit");
    else if (!strcmp(fr, "content_filter")) set_stop(j, "The provider's filter cut it short");
    const cJSON *u = jobj(ev, "usage");
    if (cJSON_IsObject(u)) set_usage(j, jint(u, "prompt_tokens"), jint(u, "completion_tokens"));
    const cJSON *ct;
    cJSON_ArrayForEach(ct, jobj(ev, "search_results")) add_source(j, jstr(ct, "url", ""), jstr(ct, "title", ""), 1);
    cJSON_ArrayForEach(ct, jobj(ev, "citations"))
        if (cJSON_IsString(ct)) add_source(j, ct->valuestring, "", 1);
}

static void on_responses(Job *j, const cJSON *ev)
{
    const char *t = jstr(ev, "type", "");
    if (!strcmp(t, "response.output_text.delta")) {
        const char *d = jstr(ev, "delta", "");
        emit_text(j, d, strlen(d));
    } else if (!strcmp(t, "response.reasoning_summary_text.delta")) {
        const char *d = jstr(ev, "delta", "");
        emit_think(j, d, strlen(d));
    } else if (!strcmp(t, "response.reasoning_summary_part.added")) {
        if (j->g->think.n) emit_think(j, "\n\n", 2);
    } else if (!strcmp(t, "response.output_text.annotation.added")) {
        const cJSON *a = jobj(ev, "annotation");
        if (!strcmp(jstr(a, "type", ""), "url_citation")) add_source(j, jstr(a, "url", ""), jstr(a, "title", ""), 1);
    } else if (!strncmp(t, "response.web_search_call.", 25)) {
        set_stage(j, 0, strcmp(t + 25, "completed") ? "Searching the web" : "");
    } else if (!strcmp(t, "response.output_item.added")) {
        if (!strcmp(jstr(jobj(ev, "item"), "type", ""), "reasoning")) set_stage(j, 1, NULL);
    } else if (!strcmp(t, "response.completed") || !strcmp(t, "response.incomplete") || !strcmp(t, "response.failed")) {
        const cJSON *r = jobj(ev, "response"), *u = jobj(r, "usage");
        set_usage(j, jint(u, "input_tokens"), jint(u, "output_tokens"));
        if (!strcmp(t, "response.failed")) error_from(j, jobj(r, "error"));
        else if (!strcmp(t, "response.incomplete")) {
            const char *why = jstr(jobj(r, "incomplete_details"), "reason", "");
            set_stop(j, !strcmp(why, "max_output_tokens") ? "It reached the length limit" : "The provider cut it short");
        }
    } else if (!strcmp(t, "error")) {
        const cJSON *e = jobj(ev, "error");
        if (e) error_from(j, e); else set_err(j, jstr(ev, "message", ""));
    }
}

static void on_anthropic(Job *j, const cJSON *ev)
{
    const char *t = jstr(ev, "type", "");
    Gen *g = j->g;
    if (!strcmp(t, "content_block_delta")) {
        const cJSON *d = jobj(ev, "delta");
        const char *dt = jstr(d, "type", "");
        if (!strcmp(dt, "text_delta")) {
            const char *s = jstr(d, "text", "");
            emit_text(j, s, strlen(s));
        } else if (!strcmp(dt, "thinking_delta")) {
            const char *s = jstr(d, "thinking", "");
            emit_think(j, s, strlen(s));
        } else if (!strcmp(dt, "citations_delta")) {
            const cJSON *c = jobj(d, "citation");
            int k = add_source(j, jstr(c, "url", ""), jstr(c, "title", ""), 1);
            int seen = 0;
            for (int i = 0; i < j->ncites; i++) seen |= j->cites[i] == k;
            if (k && !seen && j->ncites < (int)ARRAY_LEN(j->cites)) j->cites[j->ncites++] = k;
        }
    } else if (!strcmp(t, "content_block_start")) {
        const cJSON *cb = jobj(ev, "content_block");
        const char *ct = jstr(cb, "type", "");
        j->ncites = 0;
        if (!strcmp(ct, "thinking")) set_stage(j, 1, NULL);
        else if (!strcmp(ct, "server_tool_use")) set_stage(j, 0, !strcmp(jstr(cb, "name", ""), "web_search") ? "Searching the web" : "Working");
        else if (!strcmp(ct, "web_search_tool_result")) {
            const cJSON *r;
            cJSON_ArrayForEach(r, jobj(cb, "content")) add_source(j, jstr(r, "url", ""), jstr(r, "title", ""), 0);
            set_stage(j, 0, "Reading the results");
        } else if (!strcmp(ct, "text")) {
            if (g->text.n && g->text.s[g->text.n - 1] != '\n' && g->think.n && g->stage == 1) emit_text(j, "\n\n", 2);
        }
    } else if (!strcmp(t, "content_block_stop")) {
        if (j->ncites) {
            char m[80];
            size_t o = 0;
            for (int i = 0; i < j->ncites; i++) o += (size_t)snprintf(m + o, sizeof m - o, "[%d]", j->cites[i]);
            /* the marks go straight after the words they support, before any space or line end */
            pthread_mutex_lock(&g->mu);
            size_t ws = 0;
            while (ws < g->text.n && strchr(" \n", g->text.s[g->text.n - 1 - ws])) ws++;
            char *tail = xstrdup(g->text.s + g->text.n - ws);
            g->text.n -= ws;
            if (g->text.n) buf_adds(&g->text, " ");
            buf_add(&g->text, m, o);
            buf_adds(&g->text, tail);
            free(tail);
            wake(g);
            pthread_mutex_unlock(&g->mu);
            j->ncites = 0;
        }
    } else if (!strcmp(t, "message_start")) {
        const cJSON *m = jobj(ev, "message");
        set_usage(j, jint(jobj(m, "usage"), "input_tokens"), 0);
        pthread_mutex_lock(&g->mu);
        COPY(g->model, jstr(m, "model", ""));
        pthread_mutex_unlock(&g->mu);
    } else if (!strcmp(t, "message_delta")) {
        const cJSON *u = jobj(ev, "usage");
        set_usage(j, jint(u, "input_tokens"), jint(u, "output_tokens"));
        const char *sr = jstr(jobj(ev, "delta"), "stop_reason", "");
        if (!strcmp(sr, "max_tokens")) set_stop(j, "It reached the length limit");
        else if (!strcmp(sr, "refusal")) set_stop(j, "The model declined to go on");
        else if (!strcmp(sr, "pause_turn")) set_stop(j, "It paused mid-task. Ask it to continue");
        else if (!strcmp(sr, "model_context_window_exceeded")) set_stop(j, "The conversation is too long for this model");
    } else if (!strcmp(t, "error")) {
        error_from(j, jobj(ev, "error"));
    }
}

static void on_gemini(Job *j, const cJSON *ev)
{
    const cJSON *e = jobj(ev, "error");
    if (e) { error_from(j, e); return; }
    const cJSON *cand = cJSON_GetArrayItem(jobj(ev, "candidates"), 0), *p;
    cJSON_ArrayForEach(p, jobj(jobj(cand, "content"), "parts")) {
        const char *s = jstr(p, "text", NULL);
        if (!s || !*s) continue;
        if (cJSON_IsTrue(jobj(p, "thought"))) emit_think(j, s, strlen(s));
        else emit_text(j, s, strlen(s));
    }
    const cJSON *gc;
    cJSON_ArrayForEach(gc, jobj(jobj(cand, "groundingMetadata"), "groundingChunks")) {
        const cJSON *w = jobj(gc, "web");
        add_source(j, jstr(w, "uri", ""), jstr(w, "title", ""), 1);
    }
    const char *fr = jstr(cand, "finishReason", "");
    if (!strcmp(fr, "MAX_TOKENS")) set_stop(j, "It reached the length limit");
    else if (*fr && strcmp(fr, "STOP") && strcmp(fr, "FINISH_REASON_UNSPECIFIED")) {
        char m[120];
        snprintf(m, sizeof m, "The provider stopped it (%s)", fr);
        set_stop(j, m);
    }
    const char *br = jstr(jobj(ev, "promptFeedback"), "blockReason", "");
    if (*br) {
        char m[120];
        snprintf(m, sizeof m, "The provider blocked the request (%s)", br);
        set_err(j, m);
    }
    const cJSON *u = jobj(ev, "usageMetadata");
    if (u) set_usage(j, jint(u, "promptTokenCount"), jint(u, "candidatesTokenCount") + jint(u, "thoughtsTokenCount"));
}

static void on_event(Job *j, const cJSON *ev)
{
    switch (j->proto) {
    case PROTO_ANTHROPIC: on_anthropic(j, ev); break;
    case PROTO_GEMINI: on_gemini(j, ev); break;
    case PROTO_RESPONSES: on_responses(j, ev); break;
    default: on_openai(j, ev);
    }
}

/* An answer that came whole, from a server that doesn't stream. */
static void on_whole(Job *j, const cJSON *r)
{
    if (j->proto == PROTO_ANTHROPIC) {
        const cJSON *b;
        if (jobj(r, "error")) { error_from(j, jobj(r, "error")); return; }
        cJSON_ArrayForEach(b, jobj(r, "content")) {
            const char *s = jstr(b, "text", NULL);
            if (s) emit_text(j, s, strlen(s));
        }
        set_usage(j, jint(jobj(r, "usage"), "input_tokens"), jint(jobj(r, "usage"), "output_tokens"));
    } else if (j->proto == PROTO_RESPONSES) {
        const cJSON *it, *c;
        if (jobj(r, "error") && !cJSON_IsNull(jobj(r, "error"))) { error_from(j, jobj(r, "error")); return; }
        cJSON_ArrayForEach(it, jobj(r, "output"))
            cJSON_ArrayForEach(c, jobj(it, "content")) {
                const char *s = jstr(c, "text", NULL);
                if (s) emit_text(j, s, strlen(s));
            }
    } else if (cJSON_IsArray(r)) {
        const cJSON *it;
        cJSON_ArrayForEach(it, r) on_event(j, it);
    } else on_event(j, r);
}

static void sse_line(Job *j, char *line, size_t n)
{
    while (n && (line[n - 1] == '\r' || line[n - 1] == ' ')) line[--n] = 0;
    if (strncmp(line, "data:", 5)) return;
    char *p = line + 5;
    while (*p == ' ') p++;
    if (!*p || !strcmp(p, "[DONE]")) return;
    cJSON *ev = cJSON_Parse(p);
    if (!ev) return;
    on_event(j, ev);
    cJSON_Delete(ev);
}

static size_t on_data(const char *p, size_t n, long status, void *ud)
{
    Job *j = ud;
    if (status >= 400 || j->sse < 0) {
        if (j->raw.n < (8u << 20)) buf_add(&j->raw, p, n);
        return n;
    }
    if (!j->sse) {
        /* the first bytes say whether this is a stream of events or one JSON answer */
        size_t i = 0;
        while (i < n && (p[i] == ' ' || p[i] == '\n' || p[i] == '\r')) i++;
        if (i == n) return n;
        if (p[i] == '{' || p[i] == '[') { j->sse = -1; buf_add(&j->raw, p, n); return n; }
        j->sse = 1;
    }
    size_t start = 0;
    for (size_t i = 0; i < n; i++) {
        if (p[i] != '\n') continue;
        buf_add(&j->line, p + start, i - start);
        if (j->line.n) sse_line(j, j->line.s, j->line.n);
        j->line.n = 0;
        if (j->line.s) j->line.s[0] = 0;
        start = i + 1;
    }
    if (start < n) buf_add(&j->line, p + start, n - start);
    return n;
}

/* What the provider said went wrong, in plain words. */
static void http_error(long st, const char *raw, const char *provider, char *out, size_t cap)
{
    char said[280] = "";
    cJSON *r = cJSON_Parse(raw ? raw : "");
    const cJSON *o = cJSON_IsArray(r) ? cJSON_GetArrayItem(r, 0) : r, *e = jobj(o, "error");
    const char *m = cJSON_IsString(e) ? e->valuestring : jstr(e, "message", jstr(o, "message", jstr(o, "detail", "")));
    snprintf(said, sizeof said, "%s", m);
    for (char *q = said; *q; q++)
        if (*q == '\n' || *q == '\r') *q = ' ';
    if (strlen(said) > 240) strcpy(said + 236, "...");
    cJSON_Delete(r);
    const Provider *p = provider_find(provider);
    const char *who = p ? p->name : "The provider";
    const char *lead = st == 401 || st == 403 ? "refused the key" : st == 404 ? "doesn't know this model or address"
                     : st == 429 ? "says you've hit a limit" : st == 402 ? "says the account is out of credit"
                     : st >= 500 ? "has a problem right now" : "turned the request down";
    if (said[0]) snprintf(out, cap, "%s %s (error %ld): %s", who, lead, st, said);
    else snprintf(out, cap, "%s %s (error %ld).", who, lead, st);
}

static void *worker(void *arg)
{
    Job *j = arg;
    Gen *g = j->g;
    char err[300] = "";
    for (int level = j->level0; level < j->nlevels; level++) {
        j->line.n = j->raw.n = j->tag.n = 0;
        j->sse = j->in_think = j->ncites = 0;
        long st = net_stream(j->url, (const char *const *)j->hdr[level], j->body[level], on_data, j, &g->cancel, err, sizeof err);
        if (g->cancel) break;
        if (st < 0) { set_err(j, err); break; }
        if (st >= 400) {
            int retry = (st == 400 || st == 422) && !j->got && level + 1 < j->nlevels &&
                        !(j->raw.s && (strcasestr(j->raw.s, "api key") || strcasestr(j->raw.s, "api_key")));
            if (retry) { logmsg("ai: %s refused level %d (%ld), trying plainer", j->lkey, level, st); continue; }
            char msg[600];
            http_error(st, j->raw.s, j->provider, msg, sizeof msg);
            logmsg("ai: %s: %ld %.300s", j->lkey, st, j->raw.s ? j->raw.s : "");
            set_err(j, msg);
            break;
        }
        if (j->line.n) sse_line(j, j->line.s, j->line.n);
        if (j->sse < 0 && j->raw.s) {
            cJSON *r = cJSON_Parse(j->raw.s);
            if (r) on_whole(j, r);
            else set_err(j, "The server's answer couldn't be read");
            cJSON_Delete(r);
        }
        if (j->tag.n) {
            if (j->in_think) emit_think(j, j->tag.s, j->tag.n);
            else emit_text(j, j->tag.s, j->tag.n);
        }
        if (level != lv_get(j->lkey) && j->got) lv_set(j->lkey, level);
        break;
    }
    pthread_mutex_lock(&g->mu);
    if (g->cancel) COPY(g->stop_note, "Stopped");
    if (g->t_think && !g->think_ms) g->think_ms = now_ms() - g->t_think;
    if (!g->nsrc && g->nfound) {       /* nothing cited: offer what it read */
        g->src = g->found;
        g->nsrc = MIN(g->nfound, 8);
        for (int i = g->nsrc; i < g->nfound; i++) { free(g->found[i].url); free(g->found[i].title); }
        g->found = NULL;
        g->nfound = 0;
    }
    if (!g->err[0] && !g->text.n && !g->cancel)
        COPY(g->err, g->stop_note[0] ? g->stop_note : "The model sent back nothing");
    g->done = 1;
    wake(g);
    pthread_mutex_unlock(&g->mu);
    return NULL;
}

/* ===================================================================== */
/* Starting, stopping                                                      */
/* ===================================================================== */

void gen_init(Gen *g, int wake_fd)
{
    memset(g, 0, sizeof *g);
    pthread_mutex_init(&g->mu, NULL);
    g->wake_fd = wake_fd;
}

static void gen_reset(Gen *g)
{
    buf_free(&g->text);
    buf_free(&g->think);
    for (int i = 0; i < g->nsrc; i++) { free(g->src[i].url); free(g->src[i].title); }
    for (int i = 0; i < g->nfound; i++) { free(g->found[i].url); free(g->found[i].title); }
    free(g->src);
    free(g->found);
    g->src = g->found = NULL;
    g->nsrc = g->nfound = g->in_tok = g->out_tok = g->stage = g->done = 0;
    g->cancel = 0;
    g->note[0] = g->err[0] = g->stop_note[0] = g->model[0] = 0;
    g->t_think = g->think_ms = 0;
}

void gen_collect(Gen *g)
{
    if (!g->running) return;
    pthread_join(g->th, NULL);
    job_free(g->job);
    g->job = NULL;
    g->running = 0;
}

void ai_cancel(Gen *g)
{
    if (g->running) g->cancel = 1;
}

int ai_start(Gen *g, const Chat *c, int upto, int mode, char *err, int cap)
{
    if (g->running) { snprintf(err, (size_t)cap, "Still busy with the last answer"); return -1; }
    const Provider *p = provider_find(c->provider);
    if (!p || !c->model[0]) { snprintf(err, (size_t)cap, "Pick a model first"); return -1; }
    if (!provider_ready(p)) { snprintf(err, (size_t)cap, "%s isn't set up yet", p->name); return -1; }
    const Account *a = account_get(p->id);
    char base[320];
    provider_base(p, base, sizeof base);

    Job *j = xcalloc(1, sizeof *j);
    j->g = g;
    j->proto = p->proto;
    j->mode = mode;
    j->web = mode == AI_CHAT && c->web && (p->flags & PF_WEB);
    COPY(j->provider, p->id);
    COPY(j->model, c->model);
    snprintf(j->lkey, sizeof j->lkey, "%s|%s", p->id, c->model);
    j->nlevels = p->proto == PROTO_ANTHROPIC || p->proto == PROTO_GEMINI ? 3 : 2;
    j->level0 = MIN(lv_get(j->lkey), j->nlevels - 1);

    char *sys = system_text(c);
    Turn *t;
    int nt = turns_build(c, upto, mode, &t);
    int think = mode == AI_TITLE ? 0 : c->think;
    for (int l = 0; l < j->nlevels; l++) {
        switch (p->proto) {
        case PROTO_ANTHROPIC:
            j->body[l] = body_anthropic(j, t, nt, sys, think, l);
            add_hdr(j, l, "x-api-key: %s", a->key);
            add_hdr(j, l, "anthropic-version: %s", l < 2 ? "2026-10-21" : "2023-06-01");
            if (l == 0 && anthropic_has_fallback(j->model)) add_hdr(j, l, "anthropic-beta: %s", "server-side-fallback-2026-07-01");
            break;
        case PROTO_GEMINI:
            j->body[l] = body_gemini(j, t, nt, sys, think, l);
            add_hdr(j, l, "x-goog-api-key: %s", a->key);
            break;
        case PROTO_RESPONSES:
            j->body[l] = body_responses(j, t, nt, sys, think, l);
            if (a->key[0]) add_hdr(j, l, "Authorization: Bearer %s", a->key);
            break;
        default:
            j->body[l] = body_openai(j, t, nt, sys, think, l);
            if (a->key[0]) add_hdr(j, l, "Authorization: Bearer %s", a->key);
            if (a->key[0] && !strcmp(p->id, "azure")) add_hdr(j, l, "api-key: %s", a->key);
            if (!strcmp(p->id, "openrouter")) add_hdr(j, l, "X-Title: %s", "Inkling");
        }
    }
    for (int i = 0; i < nt; i++) parts_free(&t[i].p);
    free(t);
    free(sys);
    switch (p->proto) {
    case PROTO_ANTHROPIC: snprintf(j->url, sizeof j->url, "%s/messages", base); break;
    case PROTO_GEMINI: {
        const char *m = !strncmp(c->model, "models/", 7) ? c->model + 7 : c->model;
        snprintf(j->url, sizeof j->url, "%s/models/%s:streamGenerateContent?alt=sse", base, m);
        break;
    }
    case PROTO_RESPONSES: snprintf(j->url, sizeof j->url, "%s/responses", base); break;
    default: snprintf(j->url, sizeof j->url, "%s/chat/completions", base);
    }

    gen_reset(g);
    g->t0 = now_ms();
    g->job = j;
    g->running = 1;
    if (pthread_create(&g->th, NULL, worker, j)) {
        g->running = 0;
        g->job = NULL;
        job_free(j);
        snprintf(err, (size_t)cap, "Couldn't start");
        return -1;
    }
    return 0;
}

/* ===================================================================== */
/* Which models a provider has                                             */
/* ===================================================================== */

static int not_chat(const char *id)
{
    static const char *const no[] = { "embed", "whisper", "tts", "dall-e", "moderation", "rerank", "transcribe", "realtime",
                                      "sora", "imagen", "veo-", "stable-diffusion", "flux", "-audio", "gpt-image", "babbage", "davinci",
                                      "aqa", "lyria", "speech", "guard" };
    for (size_t i = 0; i < ARRAY_LEN(no); i++)
        if (strcasestr(id, no[i])) return 1;
    return 0;
}

typedef struct { char *id, *name; double created; } MRow;

static int mrow_cmp(const void *a, const void *b)
{
    const MRow *x = a, *y = b;
    if (x->created != y->created) return x->created < y->created ? 1 : -1;   /* newest first */
    return strcasecmp(x->id, y->id);
}

int ai_fetch_models(const Provider *p, ModelList *out, volatile int *cancel, char *err, int cap)
{
    memset(out, 0, sizeof *out);
    const Account *a = account_get(p->id);
    char base[320], url[500], h1[460] = "", h2[60] = "";
    const char *hdr[4] = { 0 };
    int nh = 0;
    provider_base(p, base, sizeof base);
    if (!base[0]) { snprintf(err, (size_t)cap, "Add the address first"); return -1; }
    const char *key = a ? a->key : "";
    switch (p->proto) {
    case PROTO_ANTHROPIC:
        snprintf(url, sizeof url, "%s/models?limit=1000", base);
        snprintf(h1, sizeof h1, "x-api-key: %s", key);
        snprintf(h2, sizeof h2, "anthropic-version: 2023-06-01");
        hdr[nh++] = h1; hdr[nh++] = h2;
        break;
    case PROTO_GEMINI:
        snprintf(url, sizeof url, "%s/models?pageSize=1000", base);
        snprintf(h1, sizeof h1, "x-goog-api-key: %s", key);
        hdr[nh++] = h1;
        break;
    default:
        snprintf(url, sizeof url, "%s/models", base);
        if (key[0]) { snprintf(h1, sizeof h1, "Authorization: Bearer %s", key); hdr[nh++] = h1; }
    }
    char *body = NULL;
    long st = net_fetch(url, hdr, NULL, &body, NULL, 30, cancel, err, cap);
    if (st < 0) { free(body); return -1; }
    if (st >= 400) {
        http_error(st, body, p->id, err, (size_t)cap);
        free(body);
        return -1;
    }
    cJSON *r = cJSON_Parse(body);
    free(body);
    const cJSON *arr = cJSON_IsArray(r) ? r : jobj(r, "data");
    if (!cJSON_IsArray(arr)) arr = jobj(r, "models");
    if (!cJSON_IsArray(arr)) { cJSON_Delete(r); snprintf(err, (size_t)cap, "The list of models couldn't be read"); return -1; }
    int n = cJSON_GetArraySize(arr), k = 0;
    MRow *rows = xcalloc((size_t)n + 1, sizeof *rows);
    const cJSON *m;
    cJSON_ArrayForEach(m, arr) {
        const char *id = cJSON_IsString(m) ? m->valuestring : jstr(m, "id", jstr(m, "name", ""));
        if (!strncmp(id, "models/", 7)) id += 7;
        if (!*id || not_chat(id)) continue;
        if (p->proto == PROTO_GEMINI) {
            int gen = 0;
            const cJSON *sm;
            cJSON_ArrayForEach(sm, jobj(m, "supportedGenerationMethods"))
                if (cJSON_IsString(sm) && !strcmp(sm->valuestring, "generateContent")) gen = 1;
            if (!gen) continue;
        }
        const char *name = jstr(m, "display_name", jstr(m, "displayName", ""));
        const char *ca = jstr(m, "created_at", "");
        const cJSON *cr = jobj(m, "created");
        rows[k].id = xstrdup(id);
        rows[k].name = xstrdup(name);
        rows[k].created = cJSON_IsNumber(cr) ? cr->valuedouble : *ca ? (double)(atoi(ca) * 10000 + atoi(ca + 5) * 100 + atoi(ca + 8)) : 0;
        k++;
    }
    cJSON_Delete(r);
    qsort(rows, (size_t)k, sizeof *rows, mrow_cmp);
    out->id = xcalloc((size_t)k + 1, sizeof(char *));
    out->name = xcalloc((size_t)k + 1, sizeof(char *));
    for (int i = 0; i < k; i++) { out->id[i] = rows[i].id; out->name[i] = rows[i].name; }
    out->n = k;
    out->fetched = (long)time(NULL);
    free(rows);
    return 0;
}
