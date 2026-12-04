/* assets_link.c - the text layer linked with the player's own fonts (player/assets/gen, leaf 1.1) instead of the
   tests' fonts: mp_font_init must make every face's atlas, every face must measure and draw a line of the character
   set mp_font.h promises without the U+FFFD box, and out/mac/assets-text.png shows them (16 - 120 pixels) for a look.
   Prints "ASSETS LINK OK" (exit 0) or what failed (exit 1). */
#include <stdio.h>
#include <string.h>

#include "mp_font.h"
#include "mp_plat.h"
#include "mp_render.h"
#include "rinternal.h"

static int boxes(int font, const char *s)
{
	/* the glyphs of s the face does not have (each would draw U+FFFD's box) */
	const mp_font_data *f = mp_fonts[font];
	const unsigned char *p = (const unsigned char *)s;
	int n = 0;

	while (*p) {
		uint32_t c = *p++;
		int i, more = c < 0x80 ? 0 : c < 0xE0 ? 1 : c < 0xF0 ? 2 : 3, found = 0;

		if (more) {
			c &= 0x3Fu >> more;
			while (more-- && *p)
				c = c << 6 | (*p++ & 0x3Fu);
		}
		for (i = 0; i < f->nglyphs; i++)
			if (f->glyphs[i].cp == c)
				found = 1;
		n += !found;
	}
	return n;
}

int main(void)
{
	static const char *const names[MP_FONT_COUNT] = { "Regular", "Light", "Bold", "Mono" };
	static const float sizes[6] = { 16, 24, 32, 48, 72, 120 };
	const char *line = "TEE Media Player \xC3\x84\xC3\x96\xC3\x9C \xC3\xA4\xC3\xB6\xC3\xBC\xC3\x9F 0123456789 "
	                   "\xE2\x80\x93 \xE2\x80\xA6 \xE2\x82\xAC \xE2\x86\x90 \xE2\x96\xB6 \xC2\xB7";
	int font, k, bad = 0;
	float y = 10;

	mp_soft_set_display(1920, 1080);
	if (mp_render_init() != 0 || mp_font_init() != 0) {
		printf("ASSETS LINK FAILED: mp_render_init / mp_font_init\n");
		return 1;
	}
	mp_r_begin(0x070B14FFu);
	for (font = 0; font < MP_FONT_COUNT; font++) {
		const int missing = boxes(font, line);
		const float w = mp_text_width(font, 32, line);

		printf("assets: %s (%s, base %d px, spread %d, atlas %d x %d, %d glyphs, %d kerning pairs): width %.1f, %d glyphs "
		       "missing\n", names[font], mp_fonts[font]->name, mp_fonts[font]->base_size, mp_fonts[font]->spread,
		       mp_fonts[font]->atlas_w, mp_fonts[font]->atlas_h, mp_fonts[font]->nglyphs, mp_fonts[font]->nkern, (double)w,
		       missing);
		if (!(w > 0) || missing)
			bad++;
		for (k = 0; k < 6 && font < 2; k++) {
			y += mp_text_ascent(font, sizes[k]);
			mp_text_draw(font, sizes[k], 40, y, 0xF4F7FBFFu, line);
			y += mp_text_line_height(font, sizes[k]) - mp_text_ascent(font, sizes[k]);
		}
		if (font >= 2) {
			y += mp_text_ascent(font, 32);
			mp_text_draw(font, 32, 40, y, 0xA9B4C8FFu, line);
			y += mp_text_line_height(font, 32) - mp_text_ascent(font, 32);
		}
	}
	mp_r_end();
	if (mp_r_screenshot("out/mac/assets-text.png") != 0)
		bad++;
	mp_font_shutdown();
	mp_render_shutdown();
	if (bad) {
		printf("ASSETS LINK FAILED: %d faces without a width or with missing glyphs\n", bad);
		return 1;
	}
	printf("ASSETS LINK OK (out/mac/assets-text.png)\n");
	return 0;
}
