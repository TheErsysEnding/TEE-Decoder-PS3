/* vshow.h : the decoder's pictures on the screen, drawn by the RSX while it predicts (a test, see vshow.c). All calls
   from the thread that fetches and releases the decoder's pictures; the drawing is done by a thread of vshow's own. */
#ifndef VSHOW_H
#define VSHOW_H

#include <stddef.h>

#include "tee_vp9.h"

/* showing starts: the decoder's picture block (tvp9_picture_memory). redraw: the picture on the screen is drawn again
   at every vertical blank until the next one comes (and kept that long). 0, or -1 when it could not be set up */
int vshow_begin(void *picture_base, size_t picture_bytes, int redraw);
/* a picture the caller has fetched: 1 it is kept here (vshow_poll or vshow_drain gives it back), 0 it is not shown (two
   are waiting already) - the caller releases it */
int vshow_offer(const tvp9_picture *pic);
/* 0: vshow_offer would say no now (two pictures are waiting) - a player that shows every picture fetches no more */
int vshow_room(void);
/* call often. 1: *done is a picture the RSX is through with - release it now */
int vshow_poll(tvp9_picture *done);
/* (3.79) the same, and *flip_us: the system time (us) of the flip that put it onto the screen, 0 when it was not shown */
int vshow_poll_at(tvp9_picture *done, int64_t *flip_us);
/* the end: call until it says 0, releasing *done after every 1; then nothing is shown or held any more */
int vshow_drain(tvp9_picture *done);
/* (3.79) the same with the flip's time, as vshow_poll_at */
int vshow_drain_at(tvp9_picture *done, int64_t *flip_us);
/* the counts into the log, the status screen is the display's again */
void vshow_end(const char *name);

#endif
