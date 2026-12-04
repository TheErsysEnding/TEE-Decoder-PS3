/* mp_font.h - TEE Media Player PS3: text. The fonts are signed-distance-field (SDF) glyph atlases made on the Mac
   by assets/tools/mkfont (FreeType's SDF renderer) from Lato (SIL Open Font License 1.1, see docs/CREDITS.md) and
   compiled into the program as C data (assets/gen/mp_font_*.c). One atlas a face; any size is drawn from it.

   The atlas: 8 bits a texel, 128 = the glyph's edge, larger = inside, one step = spread / 127 base pixels (FreeType's
   SDF renderer makes 128 steps a spread: 0.8 % off, harmless). Glyph
   metrics are in base pixels (the size the atlas was rendered at, base_size, the em in pixels); a text of size s
   scales them by s / base_size. */
#ifndef MP_FONT_H
#define MP_FONT_H
#include <stdint.h>
#include "mp_render.h"

typedef struct {
	uint32_t cp;                          /* Unicode code point */
	uint16_t x, y, w, h;                  /* the glyph's cell in the atlas, texels (includes the spread on all sides) */
	int16_t  left, top;                   /* the cell's top left relative to the pen on the baseline, base pixels
	                                         (y up: top > 0 above the baseline) */
	uint16_t advance;                     /* pen advance, base pixels x 64 (26.6 fixed point) */
} mp_glyph;

typedef struct {
	uint32_t left, right;                 /* code points */
	int16_t  adjust;                      /* added to the advance, base pixels x 64 */
} mp_kern;

typedef struct {
	const char *name;                     /* e.g. "Lato Regular" */
	int base_size;                        /* pixels an em at which the atlas was made */
	int spread;                           /* the SDF's reach, base pixels each side of the edge */
	int ascent, descent, line_gap;        /* base pixels (descent > 0 below the baseline) */
	int atlas_w, atlas_h;
	const uint8_t *atlas;                 /* atlas_w x atlas_h texels */
	int nglyphs;                          /* sorted by cp */
	const mp_glyph *glyphs;
	int nkern;                            /* sorted by (left, right) */
	const mp_kern *kern;
} mp_font_data;

/* the faces compiled in (assets/gen): */
enum {
	MP_FONT_REGULAR = 0,                  /* Lato Regular */
	MP_FONT_LIGHT,                        /* Lato Light: large titles */
	MP_FONT_BOLD,                         /* Lato Regular, emboldened by mkfont (FreeType outline emboldening) */
	MP_FONT_MONO,                         /* Source Code Pro Regular: numbers in the statistics overlay */
	MP_FONT_COUNT
};
extern const mp_font_data *const mp_fonts[MP_FONT_COUNT];

/* the character set every face has: U+0020 - U+007E, U+00A0 - U+017F (German, the other Latin-1 / Latin
   Extended-A letters), and U+2013 U+2014 U+2018 U+2019 U+201C U+201D U+2022 U+2026 U+20AC U+2190 - U+2193 U+25B6
   U+25C0 U+00B7; a code point without a glyph draws U+FFFD's box (also in the atlas) */

/* ---- text (src/render/text.c, over mp_render) ------------------------------------------------------------------ */
int   mp_font_init(void);                 /* makes the atlases' textures; 0 on success */
void  mp_font_shutdown(void);
/* the width of a line of text at `size` pixels an em (canvas units), with kerning */
float mp_text_width(int font, float size, const char *utf8);
float mp_text_ascent(int font, float size);
float mp_text_line_height(int font, float size);   /* ascent + descent + line gap */
/* draws one line with its baseline at y; returns the x after the text */
float mp_text_draw(int font, float size, float x, float y, uint32_t rgba, const char *utf8);
enum { MP_ALIGN_LEFT = 0, MP_ALIGN_CENTER = 1, MP_ALIGN_RIGHT = 2 };
/* one line inside r (vertically centred on r), aligned; ends with U+2026 when it does not fit */
void  mp_text_draw_in(int font, float size, mp_rect r, int align, uint32_t rgba, const char *utf8);
/* the same as mp_text_draw with a letter-spacing of `tracking` units added after every glyph (titles) */
float mp_text_draw_tracked(int font, float size, float tracking, float x, float y, uint32_t rgba, const char *utf8);

#endif
