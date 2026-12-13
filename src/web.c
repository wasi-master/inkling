#include "web.h"
#include "ai.h"
#include "net.h"
#include "cJSON.h"
#include "setup_page.h"

#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

#define PORT 8377
#define MAX_BODY (512 * 1024)

static pthread_t th_;
static pthread_mutex_t mu_ = PTHREAD_MUTEX_INITIALIZER;   /* guards the status, the queue, and reads of the accounts */
static int sock_ = -1, wake_ = -1, running_, bad_, locked_;
static volatile int stop_;
static char code_[8], ip_[64];
static cJSON *queue_;          /* requests waiting for the UI thread, an array */
static char *prompt_;

static void firewall(int open)
{
#ifndef INK_HOST
    char cmd[240];
    if (open)
        snprintf(cmd, sizeof cmd, "iptables -C INPUT -p tcp --dport %d -j ACCEPT 2>/dev/null || "
                                  "iptables -I INPUT -p tcp --dport %d -j ACCEPT 2>/dev/null", PORT, PORT);
    else snprintf(cmd, sizeof cmd, "iptables -D INPUT -p tcp --dport %d -j ACCEPT 2>/dev/null", PORT);
    if (system(cmd)) {}
#else
    (void)open;
#endif
}

static void reply(int fd, int status, const char *ctype, const char *body, size_t len)
{
    char head[300];
    int n = snprintf(head, sizeof head,
                     "HTTP/1.1 %d %s\r\nContent-Type: %s\r\nContent-Length: %zu\r\nCache-Control: no-store\r\n"
                     "X-Content-Type-Options: nosniff\r\nConnection: close\r\n\r\n",
                     status, status == 200 ? "OK" : status == 403 ? "Forbidden" : status == 404 ? "Not Found" : "Bad Request", ctype, len);
    if (write(fd, head, (size_t)n) < 0) return;
    for (size_t o = 0; o < len;) {
        ssize_t w = write(fd, body + o, len - o);
        if (w <= 0) break;
        o += (size_t)w;
    }
}

static void reply_json(int fd, int status, cJSON *j)
{
    char *s = cJSON_PrintUnformatted(j);
    reply(fd, status, "application/json", s, strlen(s));
    free(s);
    cJSON_Delete(j);
}

static void reply_msg(int fd, int status, const char *msg)
{
    cJSON *j = cJSON_CreateObject();
    cJSON_AddBoolToObject(j, "ok", status == 200);
    if (msg) cJSON_AddStringToObject(j, "message", msg);
    reply_json(fd, status, j);
}

static cJSON *state_json(void)
{
    cJSON *j = cJSON_CreateObject(), *arr = cJSON_AddArrayToObject(j, "providers");
    cJSON_AddStringToObject(j, "version", INK_VERSION);
    for (int i = 0; i < providers_count(); i++) {
        const Provider *p = provider_at(i);
        const Account *a = account_get(p->id);
        cJSON *o = cJSON_CreateObject();
        cJSON_AddStringToObject(o, "id", p->id);
        cJSON_AddStringToObject(o, "name", p->name);
        cJSON_AddStringToObject(o, "kind", proto_names[p->proto]);
        cJSON_AddStringToObject(o, "hint", p->keys_url ? p->keys_url : "");
        cJSON_AddStringToObject(o, "base", a && a->base[0] ? a->base : "");
        cJSON_AddStringToObject(o, "default_base", p->base);
        cJSON_AddBoolToObject(o, "has_key", a && a->key[0]);
        cJSON_AddBoolToObject(o, "ready", provider_ready(p));
        cJSON_AddBoolToObject(o, "local", (p->flags & PF_LOCAL) != 0);
        cJSON_AddBoolToObject(o, "needs_base", (p->flags & (PF_NEEDS_BASE | PF_LOCAL)) != 0);
        cJSON_AddBoolToObject(o, "custom", (p->flags & PF_CUSTOM) != 0);
        cJSON_AddStringToObject(o, "extra", a ? a->extra : "");
        cJSON_AddItemToArray(arr, o);
    }
    cJSON_AddStringToObject(j, "instructions", S.instructions ? S.instructions : "");
    cJSON *oa = cJSON_AddArrayToObject(j, "options");
    for (int i = 0; i < nopts; i++) {
        cJSON *o = cJSON_CreateObject(), *na = cJSON_AddArrayToObject(o, "names");
        cJSON_AddStringToObject(o, "key", opts[i].key);
        cJSON_AddStringToObject(o, "label", opts[i].label);
        cJSON_AddStringToObject(o, "section", sect_names[opts[i].sect]);
        cJSON_AddNumberToObject(o, "value", *opts[i].val);
        for (int k = 0; k < opts[i].n; k++) cJSON_AddItemToArray(na, cJSON_CreateString(opts[i].names[k]));
        cJSON_AddItemToArray(oa, o);
    }
    cJSON *sa = cJSON_AddArrayToObject(j, "styles");
    for (int i = 0; i < S.npersonas; i++) {
        cJSON *o = cJSON_CreateObject();
        cJSON_AddStringToObject(o, "name", S.personas[i].name);
        cJSON_AddStringToObject(o, "text", S.personas[i].text);
        cJSON_AddItemToArray(sa, o);
    }
    cJSON_AddStringToObject(j, "style", S.persona);
    cJSON *ia = cJSON_AddArrayToObject(j, "ideas");
    for (int i = 0; i < S.nsug; i++) {
        cJSON *o = cJSON_CreateObject();
        cJSON_AddStringToObject(o, "label", S.sug[i].label);
        cJSON_AddStringToObject(o, "prompt", S.sug[i].prompt);
        cJSON_AddItemToArray(ia, o);
    }
    return j;
}

static void handle(int fd)
{
    struct timeval tv = { 8, 0 };
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
    Buf rq = { 0 };
    char tmp[8192];
    size_t head_end = 0, clen = 0;
    while (rq.n < MAX_BODY + 16384) {
        ssize_t r = read(fd, tmp, sizeof tmp);
        if (r <= 0) break;
        buf_add(&rq, tmp, (size_t)r);
        if (!head_end) {
            char *e = strstr(rq.s, "\r\n\r\n");
            if (!e) continue;
            head_end = (size_t)(e - rq.s) + 4;
            char *cl = strcasestr(rq.s, "\r\nContent-Length:");
            if (cl && cl < e) clen = (size_t)atol(cl + 17);
            if (clen > MAX_BODY) { reply_msg(fd, 400, "That is too long."); buf_free(&rq); return; }
        }
        if (head_end && rq.n >= head_end + clen) break;
    }
    if (!head_end || rq.n < head_end + clen) { buf_free(&rq); return; }
    char method[8] = "", path[200] = "";
    sscanf(rq.s, "%7s %199s", method, path);
    char *q = strchr(path, '?');
    if (q) *q = 0;

    if (!strcmp(method, "GET") && (!strcmp(path, "/") || !strcmp(path, "/index.html"))) {
        reply(fd, 200, "text/html; charset=utf-8", (const char *)setup_html, setup_html_len);
        buf_free(&rq);
        return;
    }
    if (strncmp(path, "/api/", 5)) { reply_msg(fd, 404, "Not found."); buf_free(&rq); return; }

    /* everything else needs the code the Kindle shows */
    char given[16] = "";
    char *xc = strcasestr(rq.s, "\r\nX-Code:");
    if (xc && xc < rq.s + head_end) sscanf(xc + 9, " %15[0-9]", given);
    pthread_mutex_lock(&mu_);
    int ok = !locked_ && !strcmp(given, code_);
    if (!ok && !locked_ && ++bad_ >= 8) locked_ = 1;
    int locked = locked_;
    pthread_mutex_unlock(&mu_);
    if (!ok) {
        if (wake_ >= 0 && write(wake_, "w", 1) < 0) {}
        reply_msg(fd, 403, locked ? "Too many wrong codes. Reopen the setup screen on the Kindle." : "Wrong code.");
        buf_free(&rq);
        return;
    }
    if (!strcmp(method, "GET") && !strcmp(path, "/api/state")) {
        pthread_mutex_lock(&mu_);
        cJSON *j = state_json();
        pthread_mutex_unlock(&mu_);
        reply_json(fd, 200, j);
    } else if (!strcmp(method, "POST")) {
        cJSON *body = cJSON_Parse(rq.s + head_end);
        if (!cJSON_IsObject(body)) { cJSON_Delete(body); reply_msg(fd, 400, "Couldn't read that."); buf_free(&rq); return; }
        cJSON_AddStringToObject(body, "_op", path + 5);
        pthread_mutex_lock(&mu_);
        if (!queue_) queue_ = cJSON_CreateArray();
        cJSON_AddItemToArray(queue_, body);
        pthread_mutex_unlock(&mu_);
        if (wake_ >= 0 && write(wake_, "w", 1) < 0) {}
        reply_msg(fd, 200, NULL);
    } else reply_msg(fd, 404, "Not found.");
    buf_free(&rq);
}

static void *serve(void *arg)
{
    (void)arg;
    while (!stop_) {
        fd_set rf;
        FD_ZERO(&rf);
        FD_SET(sock_, &rf);
        struct timeval tv = { 0, 300000 };
        if (select(sock_ + 1, &rf, NULL, NULL, &tv) <= 0) continue;
        int fd = accept(sock_, NULL, NULL);
        if (fd < 0) continue;
        handle(fd);
        shutdown(fd, SHUT_RDWR);
        close(fd);
    }
    return NULL;
}

int web_start(int wake_fd)
{
    if (running_) return 0;
    wake_ = wake_fd;
    sock_ = socket(AF_INET, SOCK_STREAM, 0);
    if (sock_ < 0) return -1;
    int one = 1;
    setsockopt(sock_, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    struct sockaddr_in sa = { .sin_family = AF_INET, .sin_port = htons(PORT), .sin_addr.s_addr = htonl(INADDR_ANY) };
    if (bind(sock_, (struct sockaddr *)&sa, sizeof sa) || listen(sock_, 8)) {
        logmsg("web: cannot listen on %d: %s", PORT, strerror(errno));
        close(sock_);
        sock_ = -1;
        return -1;
    }
    unsigned r = 0;
    FILE *f = fopen("/dev/urandom", "rb");
    if (!f || fread(&r, sizeof r, 1, f) != 1) r = (unsigned)time(NULL) ^ (unsigned)getpid() * 2654435761u;
    if (f) fclose(f);
    pthread_mutex_lock(&mu_);
    snprintf(code_, sizeof code_, "%06u", r % 1000000u);
    net_local_ip(ip_, sizeof ip_);
    bad_ = locked_ = 0;
    pthread_mutex_unlock(&mu_);
    firewall(1);
    stop_ = 0;
    if (pthread_create(&th_, NULL, serve, NULL)) { close(sock_); sock_ = -1; firewall(0); return -1; }
    running_ = 1;
    return 0;
}

void web_stop(void)
{
    if (!running_) return;
    stop_ = 1;
    pthread_join(th_, NULL);
    close(sock_);
    sock_ = -1;
    running_ = 0;
    firewall(0);
}

void web_status(WebStatus *out)
{
    pthread_mutex_lock(&mu_);
    out->running = running_;
    out->port = PORT;
    out->bad_codes = bad_;
    out->locked = locked_;
    COPY(out->ip, ip_);
    COPY(out->code, code_);
    pthread_mutex_unlock(&mu_);
}

static const char *js(const cJSON *o, const char *k)
{
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(o, k);
    return cJSON_IsString(v) ? v->valuestring : NULL;
}

int web_apply(void)
{
    pthread_mutex_lock(&mu_);
    cJSON *q = queue_;
    queue_ = NULL;
    int changed = 0;
    const cJSON *b;
    cJSON_ArrayForEach(b, q) {
        const char *op = js(b, "_op");
        if (!op) continue;
        if (!strcmp(op, "account")) {
            const char *id = js(b, "id"), *key = js(b, "key"), *base = js(b, "base");
            if (!id || !provider_find(id)) continue;
            if (cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(b, "remove"))) account_remove(id);
            else {
                Account *a = account_make(id);
                if (key && *key) { COPY(a->key, key); str_trim(a->key); }
                if (base) { COPY(a->base, base); str_trim(a->base); }
                const char *extra = js(b, "extra");
                if (extra) {
                    cJSON *x = cJSON_Parse(extra);
                    if (!extra[0] || cJSON_IsObject(x)) { COPY(a->extra, extra); str_trim(a->extra); }
                    cJSON_Delete(x);
                }
            }
            changed |= 1;
        } else if (!strcmp(op, "custom")) {
            const char *name = js(b, "name"), *base = js(b, "base"), *key = js(b, "key");
            const cJSON *pr = cJSON_GetObjectItemCaseSensitive(b, "proto");
            if (!base || !*base) continue;
            char id[40];
            for (int n = 1;; n++) {
                snprintf(id, sizeof id, "custom-%d", n);
                if (!account_get(id)) break;
            }
            Account *a = account_make(id);
            a->custom = 1;
            a->proto = cJSON_IsNumber(pr) ? CLAMP((int)pr->valuedouble, 0, PROTO_COUNT - 1) : 0;
            COPY(a->name, name && *name ? name : "Custom");
            COPY(a->base, base);
            COPY(a->key, key ? key : "");
            str_trim(a->base);
            str_trim(a->key);
            changed |= 1;
        } else if (!strcmp(op, "settings")) {
            const char *ins = js(b, "instructions"), *st = js(b, "style");
            if (ins) {
                free(S.instructions);
                S.instructions = xstrdup(ins);
            }
            if (st && persona_find(st)) COPY(S.persona, st);
            const cJSON *o;
            cJSON_ArrayForEach(o, cJSON_GetObjectItemCaseSensitive(b, "options")) {
                const Opt *op = o->string ? opt_find(o->string) : NULL;
                if (op && cJSON_IsNumber(o)) *op->val = CLAMP((int)o->valuedouble, 0, op->n - 1);
            }
            changed |= 2;
        } else if (!strcmp(op, "style")) {
            const char *name = js(b, "name"), *txt = js(b, "text");
            if (!name || !*name) continue;
            if (cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(b, "remove"))) persona_remove(name);
            else persona_set(name, txt ? txt : "");
            changed |= 2;
        } else if (!strcmp(op, "ideas")) {
            const cJSON *o, *arr = cJSON_GetObjectItemCaseSensitive(b, "ideas");
            if (!cJSON_IsArray(arr)) continue;
            while (S.nsug) suggest_set(0, "", "");
            cJSON_ArrayForEach(o, arr) {
                const char *l = js(o, "label"), *pr = js(o, "prompt");
                if (l && *l) suggest_set(S.nsug, l, pr ? pr : "");
            }
            changed |= 2;
        } else if (!strcmp(op, "prompt")) {
            const char *t = js(b, "text");
            if (t && *t) {
                free(prompt_);
                prompt_ = xstrdup(t);
                changed |= 4;
            }
        }
    }
    if (changed & 1) { accounts_save(); providers_refresh(); }
    if (changed & 2) settings_save();
    pthread_mutex_unlock(&mu_);
    cJSON_Delete(q);
    return changed;
}

char *web_take_prompt(void)
{
    char *p = prompt_;
    prompt_ = NULL;
    return p;
}
