/* rinternal.h - TEE Media Player PS3: the renderer's inside (not an interface of the player; only src/render/ and
   the two backends include it).

   The portable core (render.c) turns the mp_r_* calls of a frame into a draw list: quads of mp_rvtx (rshade.h) in
   the vertex memory the backend hands out, cut into batches that share a program, a texture and a clip. At mp_r_end
   the backend draws the list:
     src/plat/mac/render_soft.c  every pixel in float with rshade.h's functions, PNG screenshots;
     src/plat/ps3/render_rsx.c   the RSX: the vertices in main memory mapped for it, the programs of player/ps3/shaders.
   Each backend implements the mp_rb_* functions below. */
#ifndef RINTERNAL_H
#define RINTERNAL_H

#include <stdint.h>

#include "../core/mp_render.h"
#include "rshade.h"

#define MP_RB_MAX_QUADS   4096                /* a frame's quads (each a vertex region of 4 x 88 bytes) */
#define MP_RB_MAX_BATCHES 1024
#define MP_RB_MAX_VIDEO   8                   /* video pictures a frame */
#define MP_RB_MAX_TEX     256                 /* textures alive at once */
#define MP_RB_MAX_MEM     8                   /* registered memory blocks */

enum { MP_PROG_FILL = 0, MP_PROG_SHAPE, MP_PROG_RGBA, MP_PROG_A8, MP_PROG_SDF, MP_PROG_YUV, MP_PROG_COUNT };

/* a texture: the core's part (size and format for the texel coordinates) and the backend's */
struct mp_tex {
	int w, h, format;                     /* MP_TEX_* */
	int state;                            /* 0 free, 1 alive, 2 freed (the slot waits until no frame can use it) */
	int64_t freed_frame;
	void *be;                             /* the backend's (mp_rb_tex_create) */
};

typedef struct {
	int x0, y0, x1, y1;                   /* display pixels, x1 / y1 exclusive */
} mp_rirect;

typedef struct {
	int prog;                             /* MP_PROG_* */
	const mp_tex *tex;                    /* RGBA / A8 / SDF */
	int video;                            /* YUV: index into the frame's pictures */
	mp_rirect clip;                       /* the scissor (the quads are clipped to it already) */
	int first, count;                     /* quads */
} mp_rbatch;

typedef struct {
	const mp_rvtx *vtx;                   /* nquads * 4 vertices */
	int nquads;
	const mp_rbatch *batch;
	int nbatches;
	const mp_video_planes *video;         /* the pictures the YUV batches draw */
	int nvideo;
	uint32_t clear;                       /* 0xRRGGBBAA (alpha ignored: the display is opaque) */
	int64_t frame;                        /* 0, 1, 2 ... */
} mp_rframe;

/* ---- what a backend implements ---------------------------------------------------------------------------------- */
/* the display at its mode: pixels and refresh rate; 0 on success */
int      mp_rb_init(int *w, int *h, double *hz);
void     mp_rb_shutdown(void);
/* waits until a buffer is free; returns the frame's vertex memory (MP_RB_MAX_QUADS * 4 vertices) */
mp_rvtx *mp_rb_begin(int64_t frame);
/* draws the frame and hands it to the display; returns the time (mp_time_us) the previous frame went on screen */
int64_t  mp_rb_end(const mp_rframe *f);
/* the pixels as mp_tex_create got them (RGBA8 not premultiplied: the backend premultiplies with rs_premul8) */
void    *mp_rb_tex_create(int w, int h, int format, const void *pixels);
/* the texture is no longer drawn by frames to come (the backend keeps it until the frames in flight are done) */
void     mp_rb_tex_free(void *be);
int      mp_rb_register_memory(void *base, uint32_t size);
void     mp_rb_unregister_memory(int id);
int      mp_rb_screenshot(const char *path);

/* ---- the core's counters (tests, the statistics overlay) -------------------------------------------------------- */
typedef struct {
	int64_t frames;
	int quads, batches;                   /* the last frame's */
	int dropped;                          /* quads / batches / pictures not drawn in the last frame (list full) */
	int64_t dropped_total;
	int64_t build_us;                     /* the last frame's time from mp_r_begin's return to mp_r_end's call */
} mp_rstats;
void mp_r_stats(mp_rstats *s);

/* the display's scale (display pixels per canvas unit, x and y) */
void mp_r_scale(float *sx, float *sy);

/* ---- the PS3 backend's own (tests; render_rsx.c) ---------------------------------------------------------------- */
/* 1: every quad its own draw command (the same state, vertices and programs - only the batches are cut). For the
   RPCS3 comparison: RPCS3 blends quads that overlap within ONE draw against the frame as it was before that draw (the
   RSX blends them in order); 0 (the default): a draw a batch */
void mp_rsx_draw_each_quad(int on);

/* ---- the Mac backend's own (tests and the simulator; render_soft.c) --------------------------------------------- */
/* the display size before mp_render_init (default 1920 x 1080, or the environment's MP_SIM_DISPLAY, e.g. 1280x720) */
void mp_soft_set_display(int w, int h);
/* the last finished frame, float RGBA premultiplied (alpha 1), w x h, rasterized now if not yet */
const float *mp_soft_frame(int *w, int *h);
/* the pixels each program shaded in that frame (what the RSX's fragment programs would run on) */
void mp_soft_fill(long px[MP_PROG_COUNT]);

#endif
