/* Display: two buffers at the TV's resolution, drawn by the PPU and flipped every frame.
   Stripped down from TEE SPE Bench's gfx.c (display setup, flip wait with timeout, and the command
   buffer rewind that keeps libgcm's callback from hanging the PPU). */
#ifndef GFX_H
#define GFX_H

#include <stddef.h>
#include <stdint.h>

int  gfx_init(void);
void gfx_shutdown(void);
int  gfx_width(void);
int  gfx_height(void);

/* waits until the last flip has happened: from then on gfx_buffer() may be drawn */
void gfx_begin_frame(void);
/* the buffer to draw (not on screen), pitch in pixels */
uint32_t *gfx_buffer(void);
int gfx_pitch(void);
/* shows it at the next vertical blank */
void gfx_end_frame(void);

/* the RSX's other user (rsx_mc.c, the test thread): one command buffer for both. Whoever writes commands holds the
   lock (screen_frame from gfx_begin_frame to gfx_end_frame, rsx_mc while it writes and flushes). */
struct _gcmCtxData;
struct _gcmCtxData *gfx_context(void);
void gfx_lock(void);
void gfx_unlock(void);
/* with the lock held: the command buffer starts again at its beginning once half of it is used (it never wraps) */
void gfx_cb_check(void);
/* with the lock held: the next commands from the buffer's beginning, once the RSX has read up to here; -1 when it
   did not within timeout_us (nothing reset) */
int gfx_cb_restart(int timeout_us);
/* the bytes left before the command buffer's end */
int gfx_cb_room(void);
/* quiet: screen_frame leaves the RSX alone (a flip makes the RSX wait for the vertical blank: its other work would
   stand still behind it) */
void gfx_quiet(int on);
int gfx_is_quiet(void);
/* the main memory mapped for the RSX behind the command buffer: free for the RSX's other user */
void *gfx_host_free(size_t *bytes);

/* (3.70) frames the RSX draws itself (vshow.c), shown without the RSX waiting for the flip - gfx_end_frame's wait is a
   barrier in the command stream: every command behind it stands still until the vertical blank.
   The buffer that is not on the screen, as a render target: its offset in RSX memory and its pitch in bytes */
void gfx_back_buffer(uint32_t *offset, uint32_t *pitch);
/* with the lock held: the back buffer goes onto the screen at the next vertical blank after the RSX has got here;
   flushes. Until gfx_flip_done() says 1 the other buffer is still shown: nothing may be drawn into either */
void gfx_flip_nowait(void);
int gfx_flip_done(void);
/* the RSX's state between its two users: one that has changed programs, textures or the target for itself calls
   gfx_state_touch() (with the lock held); the other sets all of its own again when gfx_state_gen() has moved */
void gfx_state_touch(void);
unsigned gfx_state_gen(void);

#endif
