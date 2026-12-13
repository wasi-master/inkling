#include "net.h"
#include "common.h"

#include <curl/curl.h>

#include <arpa/inet.h>
#include <dlfcn.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* ---- libcurl, loaded on demand ---- */

static CURL *(*c_init)(void);
static CURLcode (*c_setopt)(CURL *, CURLoption, ...);
static CURLcode (*c_perform)(CURL *);
static void (*c_cleanup)(CURL *);
static CURLcode (*c_getinfo)(CURL *, CURLINFO, ...);
static const char *(*c_strerror)(CURLcode);
static struct curl_slist *(*c_slist_append)(struct curl_slist *, const char *);
static void (*c_slist_free)(struct curl_slist *);
static CURLcode (*c_global_init)(long);

static int curl_load(void)
{
    static int state = 0;   /* 0 untried, 1 ready, -1 missing */
    if (state) return state > 0 ? 0 : -1;
    static const char *names[] = { "libcurl.so.4", "libcurl.so", "/usr/lib/libcurl.4.dylib", "libcurl.dylib" };
    void *h = NULL;
    for (size_t i = 0; i < ARRAY_LEN(names) && !h; i++) h = dlopen(names[i], RTLD_NOW);
    if (!h) { logmsg("net: no libcurl (%s)", dlerror()); state = -1; return -1; }
#define SYM(v, n) if (!(*(void **)&v = dlsym(h, n))) { logmsg("net: libcurl lacks %s", n); state = -1; return -1; }
    SYM(c_init, "curl_easy_init");
    SYM(c_setopt, "curl_easy_setopt");
    SYM(c_perform, "curl_easy_perform");
    SYM(c_cleanup, "curl_easy_cleanup");
    SYM(c_getinfo, "curl_easy_getinfo");
    SYM(c_strerror, "curl_easy_strerror");
    SYM(c_slist_append, "curl_slist_append");
    SYM(c_slist_free, "curl_slist_free_all");
    SYM(c_global_init, "curl_global_init");
#undef SYM
    c_global_init(CURL_GLOBAL_DEFAULT);
    state = 1;
    return 0;
}

/* ---- Wi-Fi ---- */

int net_up(void)
{
#ifdef INK_HOST
    if (!access(DATA_DIR "/net-off", F_OK)) return 0;   /* for tests */
#endif
    struct ifaddrs *ifa, *i;
    if (getifaddrs(&ifa)) return 1;   /* can't tell: let the request find out */
    int up = 0;
    for (i = ifa; i && !up; i = i->ifa_next) {
        if (!i->ifa_addr || (i->ifa_flags & IFF_LOOPBACK) || !(i->ifa_flags & IFF_UP) || !(i->ifa_flags & IFF_RUNNING)) continue;
        if (i->ifa_addr->sa_family == AF_INET)
            up = (ntohl(((struct sockaddr_in *)i->ifa_addr)->sin_addr.s_addr) >> 16) != 0xa9fe;   /* 169.254: no address yet */
    }
    freeifaddrs(ifa);
    return up;
}

int net_wanted(void)
{
#ifdef INK_HOST
    return access(DATA_DIR "/net-off", F_OK) != 0;
#else
    char b[32] = "";
    if (run_cmd("lipc-get-prop com.lab126.cmd wirelessEnable 2>/dev/null", b, sizeof b) < 0) return 1;
    return b[0] != '0';
#endif
}

void net_turn_on(void)
{
#ifdef INK_HOST
    unlink(DATA_DIR "/net-off");
#else
    if (system("lipc-set-prop com.lab126.cmd wirelessEnable 1 2>/dev/null")) logmsg("couldn't turn Wi-Fi on");
#endif
}

int net_local_ip(char *out, size_t cap)
{
    struct ifaddrs *ifa, *i;
    out[0] = 0;
    if (getifaddrs(&ifa)) return -1;
    for (int pass = 0; pass < 2 && !out[0]; pass++)
        for (i = ifa; i; i = i->ifa_next) {
            if (!i->ifa_addr || i->ifa_addr->sa_family != AF_INET || (i->ifa_flags & IFF_LOOPBACK) || !(i->ifa_flags & IFF_UP)) continue;
            if (pass == 0 && strcmp(i->ifa_name, "wlan0")) continue;
            inet_ntop(AF_INET, &((struct sockaddr_in *)i->ifa_addr)->sin_addr, out, (socklen_t)cap);
            if (strncmp(out, "169.254", 7)) break;
            out[0] = 0;
        }
    freeifaddrs(ifa);
    return out[0] ? 0 : -1;
}

static int is_loopback(const char *url)
{
    return strstr(url, "://127.0.0.1") || strstr(url, "://localhost") || strstr(url, "://[::1]");
}

/* ---- requests ---- */

typedef struct {
    CURL *c;
    Buf buf;
    NetData on_data;
    void *ud;
    volatile int *cancel;
    long status;
} Sink;

static size_t on_body(char *p, size_t sz, size_t nm, void *ud)
{
    Sink *s = ud;
    size_t n = sz * nm;
    if (s->cancel && *s->cancel) return 0;
    if (!s->status) c_getinfo(s->c, CURLINFO_RESPONSE_CODE, &s->status);
    if (s->on_data) return s->on_data(p, n, s->status, s->ud) == n ? n : 0;
    if (s->buf.n + n > (32u << 20)) return 0;
    buf_add(&s->buf, p, n);
    return n;
}

static int on_progress(void *ud, curl_off_t a, curl_off_t b, curl_off_t c, curl_off_t d)
{
    (void)a; (void)b; (void)c; (void)d;
    Sink *s = ud;
    return s->cancel && *s->cancel;
}

static long request(const char *url, const char *const *headers, const char *body, Sink *sink, int timeout,
                    char *err, int cap)
{
    err[0] = 0;
    if (curl_load()) { snprintf(err, (size_t)cap, "libcurl is missing"); return -1; }
    if (!is_loopback(url) && !net_up()) {
        snprintf(err, (size_t)cap, "%s", net_wanted() ? "Wi-Fi isn't connected" : "Wi-Fi is off");
        return -1;
    }
    CURL *c = c_init();
    if (!c) { snprintf(err, (size_t)cap, "Out of memory"); return -1; }
    sink->c = c;
    struct curl_slist *hl = NULL;
    for (int i = 0; headers && headers[i]; i++) hl = c_slist_append(hl, headers[i]);
    if (body) hl = c_slist_append(hl, "Content-Type: application/json");
    char cerr[CURL_ERROR_SIZE] = "";
    c_setopt(c, CURLOPT_URL, url);
    c_setopt(c, CURLOPT_PROTOCOLS, (long)(CURLPROTO_HTTP | CURLPROTO_HTTPS));
    c_setopt(c, CURLOPT_HTTPHEADER, hl);
    c_setopt(c, CURLOPT_USERAGENT, "Inkling/" INK_VERSION);
    c_setopt(c, CURLOPT_FOLLOWLOCATION, 1L);
    c_setopt(c, CURLOPT_MAXREDIRS, 5L);
    c_setopt(c, CURLOPT_NOSIGNAL, 1L);
    c_setopt(c, CURLOPT_CONNECTTIMEOUT, 15L);
    if (timeout) c_setopt(c, CURLOPT_TIMEOUT, (long)timeout);
    c_setopt(c, CURLOPT_LOW_SPEED_LIMIT, 1L);      /* a model may think in silence for minutes */
    c_setopt(c, CURLOPT_LOW_SPEED_TIME, 600L);
    c_setopt(c, CURLOPT_ACCEPT_ENCODING, "");
    c_setopt(c, CURLOPT_ERRORBUFFER, cerr);
    c_setopt(c, CURLOPT_WRITEFUNCTION, on_body);
    c_setopt(c, CURLOPT_WRITEDATA, sink);
    c_setopt(c, CURLOPT_XFERINFOFUNCTION, on_progress);
    c_setopt(c, CURLOPT_XFERINFODATA, sink);
    c_setopt(c, CURLOPT_NOPROGRESS, 0L);
    if (body) { c_setopt(c, CURLOPT_POST, 1L); c_setopt(c, CURLOPT_POSTFIELDS, body); }
    CURLcode rc = c_perform(c);
    long status = -1;
    if (rc == CURLE_OK) c_getinfo(c, CURLINFO_RESPONSE_CODE, &status);
    else if (sink->cancel && *sink->cancel) snprintf(err, (size_t)cap, "Stopped");
    else if (!is_loopback(url) && !net_up()) snprintf(err, (size_t)cap, "Wi-Fi dropped out");
    else if (rc == CURLE_COULDNT_RESOLVE_HOST) snprintf(err, (size_t)cap, "Address not found");
    else if (rc == CURLE_COULDNT_CONNECT) snprintf(err, (size_t)cap, "No answer from the server");
    else if (rc == CURLE_OPERATION_TIMEDOUT) snprintf(err, (size_t)cap, "The server took too long");
    else if (rc == CURLE_PEER_FAILED_VERIFICATION || rc == CURLE_SSL_CONNECT_ERROR || rc == CURLE_SSL_CACERT)
        snprintf(err, (size_t)cap, "Bad https certificate");
    else if (rc == CURLE_RECV_ERROR || rc == CURLE_SEND_ERROR || rc == CURLE_PARTIAL_FILE || rc == CURLE_GOT_NOTHING)
        snprintf(err, (size_t)cap, "The connection was cut off");
    else snprintf(err, (size_t)cap, "%s", cerr[0] ? cerr : c_strerror(rc));
    if (rc != CURLE_OK) logmsg("net: %.*s: %s", (int)strcspn(url, "?"), url, cerr[0] ? cerr : c_strerror(rc));
    c_slist_free(hl);
    c_cleanup(c);
    return status;
}

long net_fetch(const char *url, const char *const *headers, const char *body, char **out, size_t *len,
               int timeout, volatile int *cancel, char *err, int cap)
{
    Sink s = { .cancel = cancel };
    long st = request(url, headers, body, &s, timeout ? timeout : 60, err, cap);
    if (out) *out = s.buf.s ? s.buf.s : xstrdup("");
    else buf_free(&s.buf);
    if (len) *len = s.buf.n;
    return st;
}

long net_stream(const char *url, const char *const *headers, const char *body, NetData on_data, void *ud,
                volatile int *cancel, char *err, int cap)
{
    Sink s = { .on_data = on_data, .ud = ud, .cancel = cancel };
    return request(url, headers, body, &s, 0, err, cap);
}
