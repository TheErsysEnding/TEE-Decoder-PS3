/* text.c - TEE Media Player PS3: text (mp_font.h) over the renderer.

   The faces are the SDF atlases of assets/gen (mp_fonts[]); mp_font_init makes one SDF8 texture each (faces that
   share their data share the texture). A line of UTF-8 is laid out glyph by glyph in base pixels scaled by
   size / base_size: the pen moves by each glyph's advance plus the kerning between it and the glyph before (26.6
   fixed point, summed exactly, scaled once). Every glyph with ink is one mp_r_sdf quad: its atlas cell (the spread
   around the outline included) at the pen, with px_per_unit = the display pixels one SDF step covers at this size
   (spread / 127 base pixels a step), so that the edge is antialiased over one display pixel at every size. The
   baseline is put on a whole display pixel (crisper horizontal strokes); x stays where the layout puts it.

   Code points: malformed UTF-8 (a stray continuation byte, a cut sequence, an overlong form, a surrogate, beyond
   U+10FFFF) counts as one U+FFFD per bad byte; a code point the face has no glyph for draws U+FFFD's box (or '?' if
   a face had no box); control characters (below U+0020, U+007F) take no room. */
#include <math.h>
#include <stddef.h>
#include <string.h>

#include "../core/mp_font.h"
#include "../core/mp_plat.h"
#include "rinternal.h"

#define ELLIPSIS 0x2026u
#define REPLACEMENT 0xFFFDu

static mp_tex *atlas[MP_FONT_COUNT];
static int owner[MP_FONT_COUNT];              /* 1: this face made the texture (several faces may share data) */

int mp_font_init(void)
{
	int i, j, rc = 0;

	for (i = 0; i < MP_FONT_COUNT; i++) {
		const mp_font_data *f = mp_fonts[i];

		if (atlas[i] && atlas[i]->state == 1)
			continue;                             /* (made already; a texture of a renderer since shut down is not) */
		atlas[i] = NULL;
		if (!f || !f->atlas || f->atlas_w <= 0 || f->atlas_h <= 0 || f->base_size <= 0 || !f->glyphs ||
		    f->nglyphs <= 0) {
			mp_log("text: face %d has no usable data", i);
			rc = -1;
			continue;
		}
		for (j = 0; j < i; j++)
			if (mp_fonts[j] == f && atlas[j] && atlas[j]->state == 1)
				break;
		if (j < i) {
			atlas[i] = atlas[j];
			owner[i] = 0;
			continue;
		}
		atlas[i] = mp_tex_create(f->atlas_w, f->atlas_h, MP_TEX_SDF8, f->atlas);
		owner[i] = 1;
		if (!atlas[i]) {
			mp_log("text: the atlas of %s (%d x %d) could not be made", f->name ? f->name : "?", f->atlas_w,
			       f->atlas_h);
			rc = -1;
		}
	}
	return rc;
}

void mp_font_shutdown(void)
{
	int i;

	for (i = 0; i < MP_FONT_COUNT; i++) {
		if (atlas[i] && owner[i])
			mp_tex_free(atlas[i]);
		atlas[i] = NULL;
		owner[i] = 0;
	}
}

/* ---- UTF-8, glyphs, kerning ----------------------------------------------------------------------------------- */
/* the code point at s[*i] (*i moves past it); malformed input: U+FFFD for its first byte */
static uint32_t utf8_next(const unsigned char *s, size_t *i)
{
	const unsigned c = s[*i];
	uint32_t cp;
	int n, k;

	if (c < 0x80u) {
		(*i)++;
		return c;
	}
	n = c >= 0xC2u && c <= 0xDFu ? 1 : (c >= 0xE0u && c <= 0xEFu ? 2 : (c >= 0xF0u && c <= 0xF4u ? 3 : 0));
	if (!n) {
		(*i)++;
		return REPLACEMENT;
	}
	cp = c & (0x3Fu >> n);
	for (k = 1; k <= n; k++) {
		const unsigned d = s[*i + (size_t)k];         /* (a NUL stops the loop: it is no continuation byte) */

		if ((d & 0xC0u) != 0x80u) {
			(*i)++;
			return REPLACEMENT;
		}
		cp = cp << 6 | (d & 0x3Fu);
	}
	if ((n == 2 && (cp < 0x800u || (cp >= 0xD800u && cp <= 0xDFFFu))) || (n == 3 && (cp < 0x10000u || cp > 0x10FFFFu))) {
		(*i)++;
		return REPLACEMENT;
	}
	*i += (size_t)n + 1;
	return cp;
}

static const mp_glyph *lookup(const mp_font_data *f, uint32_t cp)
{
	int lo = 0, hi = f->nglyphs - 1;

	while (lo <= hi) {
		const int mid = lo + (hi - lo) / 2;
		const uint32_t c = f->glyphs[mid].cp;

		if (c == cp)
			return &f->glyphs[mid];
		if (c < cp)
			lo = mid + 1;
		else
			hi = mid - 1;
	}
	return NULL;
}

/* the glyph drawn for cp: its own, else U+FFFD's box, else '?'; NULL for a control character (no room) */
static const mp_glyph *glyph(const mp_font_data *f, uint32_t cp)
{
	const mp_glyph *g;

	if (cp < 0x20u || cp == 0x7Fu)
		return NULL;
	if ((g = lookup(f, cp)) != NULL)
		return g;
	if ((g = lookup(f, REPLACEMENT)) != NULL)
		return g;
	return lookup(f, '?');
}

/* the kerning between two glyphs, base pixels x 64 */
static int kerning(const mp_font_data *f, uint32_t left, uint32_t right)
{
	int lo = 0, hi = f->nkern - 1;

	if (!f->kern)
		return 0;
	while (lo <= hi) {
		const int mid = lo + (hi - lo) / 2;
		const mp_kern *k = &f->kern[mid];

		if (k->left == left && k->right == right)
			return k->adjust;
		if (k->left < left || (k->left == left && k->right < right))
			lo = mid + 1;
		else
			hi = mid - 1;
	}
	return 0;
}

static const mp_font_data *face(int font)
{
	return font >= 0 && font < MP_FONT_COUNT && mp_fonts[font] && mp_fonts[font]->glyphs && mp_fonts[font]->base_size > 0
	           ? mp_fonts[font]
	           : NULL;
}

/* ---- measuring ------------------------------------------------------------------------------------------------ */
/* the pen's advance over the first `len` bytes of s, base pixels x 64, with the kerning; *last: the last glyph's code
   point (0 if none) */
static long advance64(const mp_font_data *f, const unsigned char *s, size_t len, uint32_t *last)
{
	size_t i = 0;
	uint32_t prev = 0;
	long sum = 0;

	while (i < len && s[i]) {
		const mp_glyph *g = glyph(f, utf8_next(s, &i));

		if (!g)
			continue;
		if (prev)
			sum += kerning(f, prev, g->cp);
		sum += g->advance;
		prev = g->cp;
	}
	if (last)
		*last = prev;
	return sum;
}

float mp_text_width(int font, float size, const char *utf8)
{
	const mp_font_data *f = face(font);

	if (!f || !utf8 || !(size > 0.0f))
		return 0.0f;
	return (float)advance64(f, (const unsigned char *)utf8, (size_t)-1, NULL) / 64.0f * (size / (float)f->base_size);
}

float mp_text_ascent(int font, float size)
{
	const mp_font_data *f = face(font);

	return f && size > 0.0f ? (float)f->ascent * size / (float)f->base_size : 0.0f;
}

float mp_text_line_height(int font, float size)
{
	const mp_font_data *f = face(font);

	return f && size > 0.0f ? (float)(f->ascent + f->descent + f->line_gap) * size / (float)f->base_size : 0.0f;
}

/* ---- drawing -------------------------------------------------------------------------------------------------- */
typedef struct {
	const mp_font_data *f;
	const mp_tex *t;
	float k;                              /* canvas units per base pixel */
	float ppu;                            /* display pixels per SDF step */
	float base;                           /* the baseline (canvas units, on a whole display pixel) */
	uint32_t rgba;
} pen_t;

static int pen_init(pen_t *p, int font, float size, float y, uint32_t rgba)
{
	float sx, sy;

	p->f = face(font);
	if (!p->f || !(size > 0.0f) || !atlas[font])
		return -1;
	mp_r_scale(&sx, &sy);
	p->t = atlas[font];
	p->k = size / (float)p->f->base_size;
	p->ppu = (float)p->f->spread / 127.0f * p->k * (sx < sy ? sx : sy);
	p->base = floorf(y * sy + 0.5f) / sy;
	p->rgba = rgba;
	return 0;
}

static void draw_glyph(const pen_t *p, const mp_glyph *g, float x)
{
	const mp_font_data *f = p->f;
	mp_rect r;

	if (!g->w || !g->h || g->cp == ' ' || g->cp == 0xA0u)
		return;
	r.x = x + (float)g->left * p->k;
	r.y = p->base - (float)g->top * p->k;
	r.w = (float)g->w * p->k;
	r.h = (float)g->h * p->k;
	mp_r_sdf(r, p->t, (float)g->x / (float)f->atlas_w, (float)g->y / (float)f->atlas_h,
	         (float)(g->x + g->w) / (float)f->atlas_w, (float)(g->y + g->h) / (float)f->atlas_h, p->rgba, p->ppu, 0.0f);
}

/* draws the first `len` bytes of s from x on, `tracking` units after every glyph; *prev: the glyph before (for the
   kerning), updated; returns the pen's x after the text */
static float draw_run(const pen_t *p, const unsigned char *s, size_t len, float x, float tracking, uint32_t *prev)
{
	const float x0 = x;
	size_t i = 0;
	long adv = 0;                                     /* base pixels x 64 since x0 */
	int n = 0;

	while (i < len && s[i]) {
		const mp_glyph *g = glyph(p->f, utf8_next(s, &i));

		if (!g)
			continue;
		if (*prev)
			adv += kerning(p->f, *prev, g->cp);
		draw_glyph(p, g, x0 + (float)adv / 64.0f * p->k + (float)n * tracking);
		adv += g->advance;
		n++;
		*prev = g->cp;
	}
	return x0 + (float)adv / 64.0f * p->k + (float)n * tracking;
}

float mp_text_draw(int font, float size, float x, float y, uint32_t rgba, const char *utf8)
{
	pen_t p;
	uint32_t prev = 0;

	if (!utf8 || pen_init(&p, font, size, y, rgba) != 0)
		return x;
	return draw_run(&p, (const unsigned char *)utf8, (size_t)-1, x, 0.0f, &prev);
}

float mp_text_draw_tracked(int font, float size, float tracking, float x, float y, uint32_t rgba, const char *utf8)
{
	pen_t p;
	uint32_t prev = 0;

	if (!utf8 || pen_init(&p, font, size, y, rgba) != 0)
		return x;
	return draw_run(&p, (const unsigned char *)utf8, (size_t)-1, x, tracking, &prev);
}

void mp_text_draw_in(int font, float size, mp_rect r, int align, uint32_t rgba, const char *utf8)
{
	const unsigned char *s = (const unsigned char *)utf8;
	const mp_font_data *f = face(font);
	const mp_glyph *ell;
	pen_t p;
	float k, w, x;
	size_t cut = 0, i = 0;
	uint32_t prev = 0;

	if (!s || !f || !(size > 0.0f) || !(r.w > 0.0f))
		return;
	k = size / (float)f->base_size;
	/* the line box (ascent + descent) centred in r */
	if (pen_init(&p, font, size, r.y + (r.h - (float)(f->ascent + f->descent) * k) * 0.5f + (float)f->ascent * k, rgba))
		return;
	w = (float)advance64(f, s, (size_t)-1, NULL) / 64.0f * k;
	if (w <= r.w * 1.0001f) {
		x = align == MP_ALIGN_CENTER ? r.x + (r.w - w) * 0.5f : (align == MP_ALIGN_RIGHT ? r.x + r.w - w : r.x);
		draw_run(&p, s, (size_t)-1, x, 0.0f, &prev);
		return;
	}
	/* too long: the longest start of whole code points that fits with the ellipsis after it (trailing spaces off) */
	ell = glyph(f, ELLIPSIS);
	if (!ell)
		return;
	{
		long a = 0;                                   /* the advance of s[0 .. i) */
		uint32_t pv = 0;

		while (s[i]) {
			size_t j = i;
			const mp_glyph *g = glyph(f, utf8_next(s, &j));
			long an = a;
			uint32_t pn = pv;

			if (g) {
				if (pv)
					an += kerning(f, pv, g->cp);
				an += g->advance;
				pn = g->cp;
			}
			if ((float)(an + (pn ? kerning(f, pn, ell->cp) : 0) + ell->advance) / 64.0f * k > r.w)
				break;
			i = j;
			a = an;
			pv = pn;
			if (g && g->cp != ' ' && g->cp != 0xA0u)
				cut = j;
		}
	}
	{
		uint32_t last = 0;
		long a = advance64(f, s, cut, &last);

		if (last)
			a += kerning(f, last, ell->cp);
		w = (float)(a + ell->advance) / 64.0f * k;
		if (w > r.w * 1.0001f)
			return;                                   /* not even the ellipsis fits */
	}
	x = align == MP_ALIGN_CENTER ? r.x + (r.w - w) * 0.5f : (align == MP_ALIGN_RIGHT ? r.x + r.w - w : r.x);
	{
		static const unsigned char ell_utf8[4] = { 0xE2, 0x80, 0xA6, 0 };   /* U+2026 */

		x = draw_run(&p, s, cut, x, 0.0f, &prev);
		draw_run(&p, ell_utf8, 3, x, 0.0f, &prev);
	}
}
