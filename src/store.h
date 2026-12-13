/* What Inkling keeps: settings, provider keys, model lists and conversations. */
#ifndef INK_STORE_H
#define INK_STORE_H

#include "common.h"

enum { R_USER, R_ASSISTANT };

typedef struct { char *url, *title; } Source;

typedef struct {
    int role;
    char *text;          /* markdown */
    char *thinking;      /* the model's reasoning, as far as it shows it */
    char *provider, *model;   /* who answered */
    char *attach;        /* user: file paths, one per line */
    char *error;         /* assistant: why it stopped, if it failed */
    Source *src;
    int nsrc;
    int in_tok, out_tok, stopped;
    double secs, think_secs;
    int show_think;      /* not saved */
} Msg;

typedef struct {
    char id[24];
    char *title;
    long created, updated;
    int pinned, titled;
    char provider[40], model[160];
    int think;           /* 0 off, 1 low, 2 medium, 3 high */
    int web;
    char persona[60];    /* the style it is answered in */
    Msg *msg;
    int n, cap;
} Chat;

typedef struct {
    char id[24];
    char title[160];
    char model[160];
    long updated;
    int pinned, nmsg;
} ChatInfo;

typedef struct { char name[60]; char *text; } Persona;
typedef struct { char label[60]; char *prompt; } Suggest;

typedef struct {
    char provider[40], model[160];   /* for new conversations */
    /* every int below is in the opts table: one place says its name, its choices and its default */
    int text_size, line, margins, justify, code_size, code_shade;
    int dark, bubble, show_model, status_bar, suggestions;
    int think, show_think, web, eink_hint, auto_title, temperature, max_tokens;
    int enter_sends, auto_caps, key_flash, layout;
    int stream_rate, flash_every, idle_close, power_key;
    char font[80];                   /* reading font family; "" for the built-in */
    char *instructions;              /* sent with every conversation */
    char persona[60];                /* the style new conversations start in */
    Persona *personas;
    int npersonas;
    Suggest *sug;
    int nsug;
    char last_chat[24];
    char **fav;                      /* "provider\tmodel" */
    int nfav;
} Settings;

extern Settings S;

/* A setting with a fixed set of choices. */
enum { SEC_READING, SEC_LOOK, SEC_ANSWERS, SEC_TYPING, SEC_SCREEN, SEC_COUNT };
extern const char *const sect_names[SEC_COUNT];
typedef struct { const char *key, *label; int sect; int *val; int dflt, n; const char *const *names; } Opt;
extern const Opt opts[];
extern const int nopts;
const Opt *opt_find(const char *key);

void settings_load(void);
void settings_save(void);
int  fav_find(const char *provider, const char *model);
void fav_toggle(const char *provider, const char *model);
const Persona *persona_find(const char *name);
void persona_set(const char *name, const char *text);    /* adds or changes */
void persona_remove(const char *name);
void suggest_set(int i, const char *label, const char *prompt);   /* i == nsug adds; empty label removes */

/* ---- providers the user has set up ---- */
typedef struct {
    char id[40];
    char key[400];
    char base[300];       /* address override, or the address of a provider that has none built in */
    char name[80];        /* custom providers */
    char extra[800];      /* JSON fields added to every request, for those who know the provider's API */
    int proto;            /* custom providers */
    int custom;
} Account;

extern Account *accounts;
extern int naccounts;

void     accounts_load(void);
void     accounts_save(void);
Account *account_get(const char *id);           /* NULL if never set up */
Account *account_make(const char *id);          /* finds or adds */
void     account_remove(const char *id);

/* ---- model lists, remembered per provider ---- */
typedef struct { char **id, **name; int n; long fetched; } ModelList;
void models_cache_load(const char *provider, ModelList *out);
void models_cache_save(const char *provider, const ModelList *ml);
void models_free(ModelList *ml);

/* ---- conversations ---- */
Chat *chat_new(void);
Chat *chat_load(const char *id);
int   chat_save(Chat *c);                       /* also updates the list */
void  chat_free(Chat *c);
void  chat_delete(const char *id);
Msg  *chat_add(Chat *c, int role, const char *text);
void  chat_truncate(Chat *c, int n);            /* drops messages n.. */
void  msg_clear(Msg *m);
void  msg_add_source(Msg *m, const char *url, const char *title);
int   chats_list(ChatInfo **out);               /* newest first, pinned on top; free(*out) */
char *chat_export(const Chat *c, char *err, int cap);   /* writes a text file to the library; returns its path (malloc'd) */

#endif
