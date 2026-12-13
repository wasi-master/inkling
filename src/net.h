/* HTTP over the Kindle's own libcurl, loaded at run time. */
#ifndef INK_NET_H
#define INK_NET_H

#include <stddef.h>

int  net_up(void);        /* is there a network? asked before every request */
int  net_wanted(void);    /* Wi-Fi switched on, connected or not */
void net_turn_on(void);

/* GET, or POST when body is set (JSON). *out gets the body (malloc'd,
 * NUL-terminated) whatever the status. Returns the HTTP status, or -1 with
 * err filled. */
long net_fetch(const char *url, const char *const *headers, const char *body, char **out, size_t *len,
               int timeout, volatile int *cancel, char *err, int cap);

/* POSTs body and hands the answer to on_data as it arrives, with the HTTP
 * status. on_data returns n to go on. Returns the status, or -1 with err. */
typedef size_t (*NetData)(const char *p, size_t n, long status, void *ud);
long net_stream(const char *url, const char *const *headers, const char *body, NetData on_data, void *ud,
                volatile int *cancel, char *err, int cap);

int  net_local_ip(char *out, size_t cap);   /* this device's address on the Wi-Fi; 0 on success */

#endif
