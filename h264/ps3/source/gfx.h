/* TEE Decoder display: two buffers at the TV's resolution, flipped at the vertical blank.
     text mode   the PPU draws (screen.c): status and results
     video mode  the RSX draws a decoded picture straight from its planes in main memory: three 8-bit
                 textures (Y, Cb, Cr), the colour conversion in a fragment program (BT.709, limited
                 range), no SPE involved
   From TEE Pixel SPU Test's gfx.c (display set-up, flip wait with timeout, the command buffer rewind that
   keeps libgcm's callback from hanging the PPU). */
#ifndef GFX_H
#define GFX_H

#include <stdint.h>

#include "tee_decoder.h"

int  gfx_init(void);
void gfx_shutdown(void);
int  gfx_width(void);
int  gfx_height(void);

/* text mode: waits until the last flip has happened; then gfx_buffer() may be drawn and shown */
void gfx_begin_frame(void);
uint32_t *gfx_buffer(void);
int  gfx_pitch(void);
void gfx_end_frame(void);

/* video mode */
int  gfx_map(void *base, uint32_t size);       /* main memory the pictures live in (1 MB aligned, whole MB) */
void gfx_video_begin(void);                    /* before a run's first picture: the shared state */
/* draws a decoded picture (straight from the decoder's picture buffers, which gfx_map mapped) into the back
   buffer and flips at the next vertical blank; returns a ticket for gfx_drawn() - the picture may be
   released once that is drawn */
uint32_t gfx_show(const tdec_picture *pic);
int  gfx_drawn(uint32_t ticket);               /* the RSX has read the picture of that draw */
int  gfx_flip_pending(void);                   /* a flip is queued that has not happened yet */
void gfx_idle(void);                           /* waits until the RSX is done with everything */
void gfx_rewind(void);                         /* the command buffer back to its start (the RSX idle) */
uint32_t gfx_rewinds(void);
uint64_t gfx_vblank(void);                     /* the vertical blank counter */
/* the picture on screen (after its flip) into a PPM file, every step-th pixel (a test aid: slow on the
   console, the PPU reads video memory at a few MB/s) */
int  gfx_snapshot(const char *path, int step);

#endif
