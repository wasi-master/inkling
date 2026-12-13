/* The AI providers: who they are, how to ask them, and the answer as it streams. */
#ifndef INK_AI_H
#define INK_AI_H

#include "store.h"
#include <pthread.h>

enum { PROTO_OPENAI, PROTO_ANTHROPIC, PROTO_GEMINI, PROTO_RESPONSES, PROTO_COUNT };
extern const char *const proto_names[PROTO_COUNT];

enum {
    PF_LOCAL = 1,       /* runs on your own computer: needs an address, a key is optional */
    PF_NEEDS_BASE = 2,  /* the address has a part only you know */
    PF_NO_LIST = 4,     /* has no list of models to fetch */
    PF_WEB = 8,         /* can search the web when asked */
    PF_WEB_ALWAYS = 16, /* always searches */
    PF_CUSTOM = 32,
};

typedef struct {
    char id[40], name[80], base[300];
    const char *keys_url;   /* where a key comes from */
    const char *models;     /* names to offer when there is no list, one per line */
    int proto, flags;
} Provider;

void            providers_refresh(void);          /* after accounts change */
int             providers_count(void);
const Provider *provider_at(int i);
const Provider *provider_find(const char *id);
int             provider_ready(const Provider *p);            /* has what it needs to be asked */
void            provider_base(const Provider *p, char *out, size_t cap);
int             provider_can_web(const Provider *p);

/* One answer being written. The worker fills it under mu and pokes wake_fd. */
typedef struct {
    pthread_mutex_t mu;
    pthread_t th;
    int running;            /* a worker is alive */
    int done;               /* it finished; the UI hasn't collected yet */
    volatile int cancel;
    Buf text, think;
    Source *src;
    int nsrc;
    Source *found;          /* search results nobody cited */
    int nfound;
    int in_tok, out_tok;
    int stage;              /* 0 waiting, 1 thinking, 2 writing */
    char note[120];         /* "Searching the web" */
    char err[600];
    char stop_note[120];    /* ended early, and why */
    char model[160];        /* the model that answered, when the provider says */
    double t0, t_think, think_ms;
    int wake_fd;
    int serial;             /* bumped with every change */
    void *job;
} Gen;

enum { AI_CHAT, AI_TITLE };
void gen_init(Gen *g, int wake_fd);
/* Asks with messages [0, upto) of c. 0 when started; -1 with err filled. */
int  ai_start(Gen *g, const Chat *c, int upto, int mode, char *err, int cap);
void ai_cancel(Gen *g);
void gen_collect(Gen *g);   /* joins a finished worker */

/* Asks the provider which models it has. Blocking: call from a worker. 0 on success. */
int  ai_fetch_models(const Provider *p, ModelList *out, volatile int *cancel, char *err, int cap);

#endif
