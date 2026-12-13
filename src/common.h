/* Inkling: an AI chat app for jailbroken Kindles. Shared declarations. */
#ifndef INK_COMMON_H
#define INK_COMMON_H

#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#define INK_VERSION "0.1.0"

/* Where things live on the device. */
#ifndef DATA_DIR
#define DATA_DIR  "/mnt/us/.inkling"        /* hidden: the Kindle indexer skips it */
#endif
#ifndef KEYS_DIR
#define KEYS_DIR  "/var/local/inkling"      /* API keys: not on the USB drive */
#endif
#ifndef EXPORT_DIR
#define EXPORT_DIR "/mnt/us/documents/Inkling"
#endif

/* util.c */
double now_ms(void);
void   logmsg(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
void   log_open(const char *path);
int    mkdir_p(const char *path);
const char *app_dir(void);   /* install dir: parent of bin/ */
uint32_t fnv1a(const char *s);
char  *xstrdup(const char *s);
void  *xmalloc(size_t n);
void  *xcalloc(size_t n, size_t m);
void  *xrealloc(void *p, size_t n);
int    str_casecmp_natural(const char *a, const char *b);
void   str_trim(char *s);
const char *path_base(const char *p);
char  *path_dir(const char *p);                /* malloc'd */
int    read_file(const char *path, char **out, size_t *len);
int    commit_file(FILE *f, const char *tmp, const char *dst);
int    run_cmd(const char *cmd, char *out, size_t outlen); /* popen, first line of stdout */
int    run_cmd_all(const char *cmd, char *out, size_t outlen);
int    utf8_prev(const char *s, int i);   /* index of the codepoint before byte i */
void   str_fold(const char *in, char *out, size_t cap); /* lowercase, accents dropped */
void   fmt_duration(char *out, size_t n, double seconds);

/* A string that grows. */
typedef struct { char *s; size_t n, cap; } Buf;
void buf_add(Buf *b, const char *p, size_t n);
void buf_adds(Buf *b, const char *s);
void buf_addf(Buf *b, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
void buf_free(Buf *b);
char *b64_encode(const unsigned char *p, size_t n);   /* malloc'd */

#define ARRAY_LEN(a) (sizeof(a) / sizeof((a)[0]))
#define MIN(a, b) ((a) < (b) ? (a) : (b))
#define MAX(a, b) ((a) > (b) ? (a) : (b))
#define CLAMP(v, lo, hi) ((v) < (lo) ? (lo) : (v) > (hi) ? (hi) : (v))
#define COPY(dst, src) snprintf(dst, sizeof dst, "%s", src)

int ui_main(void);
int ui_snapshot(const char *outdir);        /* host build: render the screens to PNG */

#endif
