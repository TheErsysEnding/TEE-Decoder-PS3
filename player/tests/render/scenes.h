/* scenes.h - the renderer tests' scenes: lists of drawing operations, drawn through the public API (mp_render.h,
   mp_font.h) by the Mac test (mac_test.c, which also evaluates every operation independently as its oracle) and by
   the PS3 test program (ps3/ps3_test.c) - the same frames on both, for the RPCS3 comparison. */
#ifndef SCENES_H
#define SCENES_H

#include <stdint.h>

#include "mp_font.h"
#include "mp_render.h"

enum {
	OP_RECT,          /* r, a = radius, c0 top, c1 bottom */
	OP_SOFT,          /* r, a = radius, b = soft, c0 */
	OP_STROKE,        /* r, a = radius, b = stroke, c0 */
	OP_CIRCLE,        /* x[0], y[0] centre, a = radius, b = soft, c0 */
	OP_TRI,           /* x[0..2], y[0..2], c0 */
	OP_IMAGE,         /* r, tex, u0 v0 u1 v1, c0 tint */
	OP_SDF,           /* r, tex, u0 v0 u1 v1, c0 tint, ppu, weight */
	OP_VIDEO,         /* r, video */
	OP_PUSH_CLIP,     /* r */
	OP_POP_CLIP,
	OP_PUSH_OPACITY,  /* a */
	OP_POP_OPACITY,
	OP_TEXT,          /* font, size, x[0] y[0] (baseline), c0, text */
	OP_TEXT_IN,       /* font, size, r, align, c0, text */
	OP_TEXT_TRACKED   /* font, size, b = tracking, x[0] y[0], c0, text */
};

typedef struct {
	int op;
	mp_rect r;
	float a, b;
	float x[3], y[3];
	uint32_t c0, c1;
	int tex, video;
	float u0, v0, u1, v1, ppu, weight;
	int font, align;
	float size;
	const char *text;
} sop;

enum { SC_SHAPES = 0, SC_CLIP, SC_IMAGES, SC_VIDEO, SC_TEXT, SC_UI, SC_COUNT };

/* the scenes' textures and pictures: made once after mp_render_init (and mp_font_init); 0 on success */
int scene_setup(void);
void scene_teardown(void);
const char *scene_name(int s);
uint32_t scene_clear(int s);
const sop *scene_ops(int s, int *n);
/* draws a scene's operations (between mp_r_begin and mp_r_end) */
void scene_draw(int s);
void scene_draw_ops(const sop *ops, int n);

/* the data the oracle samples */
enum { TX_RGBA = 0, TX_A8, TX_SDF, TX_COUNT };
void scene_texture(int k, int *w, int *h, int *format, const uint8_t **pixels);
const mp_video_planes *scene_picture(int k);
#define SCENE_PICTURES 5

/* the picture memory the scenes' pictures 0 .. 3 lie in (the PS3 test registers it; picture 4 lies elsewhere and is
   copied by the backend) */
void scene_picture_memory(void **base, uint32_t *size);

#endif
