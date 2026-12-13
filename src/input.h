/* Touch and power button, straight from evdev (grabbed while Inkling is open). */
#ifndef INK_INPUT_H
#define INK_INPUT_H

#include <poll.h>

enum { IN_DOWN = 1, IN_MOVE, IN_UP, IN_POWER };
typedef struct { int type, x, y; } InputEvent;

int  input_open(int screen_w, int screen_h);
int  input_pollfds(struct pollfd *fds, int max);   /* fills fds, returns count */
int  input_read(InputEvent *ev, int max);          /* non-blocking; returns events read */
/* While typing, a second finger landing ends the first one's press instead of
 * being ignored, so overlapping taps all count. */
void input_rollover(int on);
void input_close(void);
int  input_grabbed(void);     /* 0 when another program holds the touch screen */

#endif
