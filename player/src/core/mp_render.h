/* mp_render.h - TEE Media Player PS3: the 2D renderer. The UI draws every frame from scratch into a draw list; the
   backend turns it into pixels: src/plat/ps3/render_rsx.c (the RSX: vertex / fragment programs, textures in main
   memory mapped for the RSX, the decoder's pictures sampled where they lie) and src/plat/mac/render_soft.c (a float
   software rasterizer with the same arithmetic as the fragment programs, writing PNG files for tests).

   Coordinates: a virtual canvas of 1920 x 1080 units, origin top left, y down, whatever the TV's mode; the backend
   scales to the display (1080p: 1 unit = 1 pixel; 720p: 2/3). Colours 0xRRGGBBAA, not premultiplied; blending is
   "source over" with the alpha of the colour times the shape's coverage times the current opacity (mp_r_opacity).

   Shapes are signed-distance shapes evaluated per pixel, antialiased over one pixel of the display:
     rounded rectangle (radius 0 = sharp, radius = min(w, h) / 2 = pill / circle), with a vertical two-colour gradient,
     optional edge softness (soft > 0: a blurred edge for shadows and glows, the shape's coverage falling from 1 to 0
     over soft units centred on the edge), optional outline (stroke > 0: only a ring of that width inside the edge).
   Text is drawn with mp_font.h (signed-distance glyph atlases) through mp_r_glyph.
   The order of calls is the painting order. Every renderer call (drawing, textures, mp_r_register_memory) comes from
   the drawing thread. */
#ifndef MP_RENDER_H
#define MP_RENDER_H
#include <stdint.h>

#define MP_CANVAS_W 1920
#define MP_CANVAS_H 1080

typedef struct { float x, y, w, h; } mp_rect;

/* ---- life (called by the platform's main) ---------------------------------------------------------------------- */
int  mp_render_init(void);                /* the display at its current mode; 0 on success */
void mp_render_shutdown(void);
void mp_render_display_size(int *w, int *h);   /* the display's pixels (e.g. 1920 x 1080 or 1280 x 720) */

/* ---- a frame --------------------------------------------------------------------------------------------------- */
/* waits until a buffer is free (the display shows at most one frame a vertical blank), clears to rgba */
void mp_r_begin(uint32_t clear_rgba);
/* hands the frame to the display at the next vertical blank; returns the time (mp_time_us) the previous frame went
   on screen, for the player's frame pacing */
int64_t mp_r_end(void);
double mp_r_refresh_hz(void);             /* the display's refresh rate (59.94 or 50) */

/* ---- state (a stack of 16 entries each) ------------------------------------------------------------------------ */
void mp_r_push_clip(mp_rect r);           /* intersected with the current clip; drawing outside is discarded */
void mp_r_pop_clip(void);
void mp_r_push_opacity(float a);          /* multiplied into the current opacity (0 .. 1) */
void mp_r_pop_opacity(void);

/* ---- shapes ---------------------------------------------------------------------------------------------------- */
/* a rounded rectangle filled with a vertical gradient from top to bottom (top == bottom: one colour) */
void mp_r_rect(mp_rect r, float radius, uint32_t top, uint32_t bottom);
/* as mp_r_rect with a soft edge of `soft` units (a shadow: draw it offset and larger, under the card) */
void mp_r_rect_soft(mp_rect r, float radius, float soft, uint32_t rgba);
/* the outline of a rounded rectangle: a ring `stroke` units wide inside r */
void mp_r_rect_stroke(mp_rect r, float radius, float stroke, uint32_t rgba);
/* a circle (centre, radius), optionally soft (glows) */
void mp_r_circle(float cx, float cy, float radius, float soft, uint32_t rgba);
/* a triangle (antialiased edges), for play / arrow symbols */
void mp_r_triangle(float x0, float y0, float x1, float y1, float x2, float y2, uint32_t rgba);

/* ---- textures -------------------------------------------------------------------------------------------------- */
enum { MP_TEX_RGBA8 = 0, MP_TEX_A8 = 1, MP_TEX_SDF8 = 2 };
typedef struct mp_tex mp_tex;
/* the pixels are copied (RGBA8: 4 bytes a pixel R, G, B, A not premultiplied; A8 / SDF8: 1 byte); rows tightly
   packed. MP_TEX_SDF8: a signed-distance field, 128 = the edge, larger = inside (see mp_font.h for the spread) */
mp_tex *mp_tex_create(int w, int h, int format, const void *pixels);
void    mp_tex_free(mp_tex *t);
/* a textured rectangle: the texture's part (u0, v0) - (u1, v1) in 0 .. 1, times tint (white = as it is). A8 draws the
   tint with the texture's alpha. Bilinear filtering. */
void mp_r_image(mp_rect r, const mp_tex *t, float u0, float v0, float u1, float v1, uint32_t tint);
/* a signed-distance glyph or icon: the SDF8 texture's part and the tint; px_per_unit = the display pixels one SDF
   step covers at this size (a step is spread / 127 texels of the font and icon atlases; the edge is antialiased over
   one display pixel); weight > 0 thickens the shape by that many SDF steps (0 = as drawn). For icons:
   px_per_unit = drawn units / atlas cell x (display width / 1920) x spread / 127. */
void mp_r_sdf(mp_rect r, const mp_tex *t, float u0, float v0, float u1, float v1, uint32_t tint, float px_per_unit,
              float weight);

/* ---- video ----------------------------------------------------------------------------------------------------- */
/* a decoded picture (8-bit 4:2:0 planes, BT.709 video range) scaled into r with bilinear filtering. The planes must
   lie in a memory block registered with mp_r_register_memory (the decoder's picture memory) or be copied by the
   backend; the picture must stay unchanged until the frame that drew it is on screen (mp_r_end of the next frame). */
typedef struct {
	const uint8_t *y, *u, *v;
	int stride_y, stride_c;
	int width, height;                    /* luma size; chroma (w + 1) / 2 x (h + 1) / 2 */
	int full_range;                       /* 0: video range (16 - 235), 1: full range */
	int bt601;                            /* 0: BT.709 coefficients, 1: BT.601 (SD) */
} mp_video_planes;
/* a block of main memory whose pictures the backend may read directly (the RSX maps it once); returns an id >= 0,
   or < 0 if it cannot be mapped (then mp_r_video copies) */
int  mp_r_register_memory(void *base, uint32_t size);
void mp_r_unregister_memory(int id);
void mp_r_video(mp_rect r, const mp_video_planes *p);

/* ---- tests ----------------------------------------------------------------------------------------------------- */
/* the last finished frame as RGBA8 (display pixels) written to a PNG file (the Mac backend) or a BMP file (the PS3:
   read back from the display buffer, for the console tests: /dev_hdd0/tmp/teemp/shot-<n>.bmp). 0 on success. */
int mp_r_screenshot(const char *path);

#endif
