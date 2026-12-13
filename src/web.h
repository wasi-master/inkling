/* The setup page a phone or computer opens while the Kindle shows its QR code:
 * paste API keys, add providers, write instructions, send a long prompt. */
#ifndef INK_WEB_H
#define INK_WEB_H

typedef struct {
    int running, port, bad_codes, locked;
    char ip[64], code[8];
} WebStatus;

int   web_start(int wake_fd);        /* 0 on success */
void  web_stop(void);
void  web_status(WebStatus *out);
/* What arrived since the last call, applied on the caller's thread.
 * Returns bits: 1 providers changed, 2 settings changed, 4 a prompt arrived. */
int   web_apply(void);
char *web_take_prompt(void);         /* malloc'd, or NULL */

#endif
