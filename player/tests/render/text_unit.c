/* text_unit.c - the text layer (src/render/text.c) on its own: linked with a recording stand-in of the renderer (every
   mp_r_sdf call kept) and the tests' fonts, its layout is checked against the font data read here independently:
   advances, kerning, the glyph cells and their place, UTF-8 (malformed input, missing glyphs -> U+FFFD), control
   characters, the ellipsis, alignment, vertical centring, tracking, baseline snapping at 720p, px_per_unit.
   Prints "TEXT UNIT OK" (exit 0) or the failures (exit 1). */
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "mp_font.h"
#include "mp_plat.h"
#include "rinternal.h"

/* ---- the stand-in renderer ---------------------------------------------------------------------------------- */
typedef struct {
	mp_rect r;
	const mp_tex *t;
	float u0, v0, u1, v1, ppu, weight;
	uint32_t tint;
} rec;

static rec recs[4096];
static int nrec;
static float fsx = 1.0f, fsy = 1.0f;
static struct mp_tex texs[8];
static int ntex;

mp_tex *mp_tex_create(int w, int h, int format, const void *pixels)
{
	(void)pixels;
	if (ntex >= 8)
		return NULL;
	texs[ntex].w = w;
	texs[ntex].h = h;
	texs[ntex].format = format;
	texs[ntex].state = 1;
	return &texs[ntex++];
}

void mp_tex_free(mp_tex *t)
{
	if (t)
		t->state = 2;
}

void mp_r_sdf(mp_rect r, const mp_tex *t, float u0, float v0, float u1, float v1, uint32_t tint, float px_per_unit,
              float weight)
{
	if (nrec < 4096) {
		rec *q = &recs[nrec++];

		q->r = r;
		q->t = t;
		q->u0 = u0;
		q->v0 = v0;
		q->u1 = u1;
		q->v1 = v1;
		q->tint = tint;
		q->ppu = px_per_unit;
		q->weight = weight;
	}
}

void mp_r_scale(float *sx, float *sy)
{
	*sx = fsx;
	*sy = fsy;
}

int64_t mp_time_us(void)
{
	return 0;
}

void mp_log(const char *fmt, ...)
{
	va_list ap;

	va_start(ap, fmt);
	printf("[log] ");
	vprintf(fmt, ap);
	printf("\n");
	va_end(ap);
}

/* ---- the font data, read here --------------------------------------------------------------------------------- */
static int fails, checks;

static void check(int ok, const char *fmt, ...)
{
	va_list ap;

	checks++;
	if (ok)
		return;
	fails++;
	printf("FAIL: ");
	va_start(ap, fmt);
	vprintf(fmt, ap);
	va_end(ap);
	printf("\n");
}

static const mp_glyph *G(int font, uint32_t cp)
{
	const mp_font_data *f = mp_fonts[font];
	int i;

	for (i = 0; i < f->nglyphs; i++)
		if (f->glyphs[i].cp == cp)
			return &f->glyphs[i];
	return NULL;
}

static int K(int font, uint32_t l, uint32_t r)
{
	const mp_font_data *f = mp_fonts[font];
	int i;

	for (i = 0; i < f->nkern; i++)
		if (f->kern[i].left == l && f->kern[i].right == r)
			return f->kern[i].adjust;
	return 0;
}

/* the advance of a list of code points (base pixels x 64) with kerning */
static long adv64(int font, const uint32_t *cp, int n)
{
	long a = 0;
	int i;

	for (i = 0; i < n; i++) {
		if (i)
			a += K(font, cp[i - 1], cp[i]);
		a += G(font, cp[i])->advance;
	}
	return a;
}

static int near(double a, double b, double eps)
{
	return fabs(a - b) <= eps;
}

/* the glyph cell recs[i] shows must be cp's, at pen x (canvas units), baseline base */
static void check_quad(int i, int font, uint32_t cp, double x, double base, double k, const char *what)
{
	const mp_font_data *f = mp_fonts[font];
	const mp_glyph *g = G(font, cp);
	const rec *q = &recs[i];

	check(i < nrec, "%s: quad %d missing", what, i);
	if (i >= nrec || !g)
		return;
	check(near(q->r.x, x + g->left * k, 1e-3) && near(q->r.y, base - g->top * k, 1e-3) && near(q->r.w, g->w * k, 1e-3) &&
	          near(q->r.h, g->h * k, 1e-3),
	      "%s: quad %d of U+%04X at (%.3f %.3f %.3f %.3f), want (%.3f %.3f %.3f %.3f)", what, i, (unsigned)cp,
	      (double)q->r.x, (double)q->r.y, (double)q->r.w, (double)q->r.h, x + g->left * k, base - g->top * k, g->w * k,
	      g->h * k);
	check(near(q->u0, (double)g->x / f->atlas_w, 1e-6) && near(q->v0, (double)g->y / f->atlas_h, 1e-6) &&
	          near(q->u1, (double)(g->x + g->w) / f->atlas_w, 1e-6) && near(q->v1, (double)(g->y + g->h) / f->atlas_h, 1e-6),
	      "%s: quad %d shows another atlas cell than U+%04X's", what, i, (unsigned)cp);
}

int main(void)
{
	const int R = MP_FONT_REGULAR;
	const mp_font_data *f = mp_fonts[R];
	const double k32 = 32.0 / f->base_size;
	int i;

	check(mp_font_init() == 0, "mp_font_init");
	check(ntex == 2, "one texture a distinct face (%d made; the test fonts share one for three faces)", ntex);

	/* advances and kerning */
	{
		const uint32_t av[2] = { 'A', 'V' };
		const double want = adv64(R, av, 2) / 64.0 * k32;
		double x;

		check(K(R, 'A', 'V') != 0, "the test font has a kerning pair A V");
		check(near(mp_text_width(R, 32, "AV"), want, 1e-4), "width of AV %.4f, want %.4f", (double)mp_text_width(R, 32, "AV"),
		      want);
		nrec = 0;
		x = mp_text_draw(R, 32, 100.25f, 200, 0xFFFFFFFFu, "AV");
		check(near(x, 100.25 + want, 1e-4), "mp_text_draw returns x after the text (%.4f, want %.4f)", x, 100.25 + want);
		check(nrec == 2, "AV: two quads (%d)", nrec);
		check_quad(0, R, 'A', 100.25, 200, k32, "AV");
		check_quad(1, R, 'V', 100.25 + (G(R, 'A')->advance + K(R, 'A', 'V')) / 64.0 * k32, 200, k32, "AV");
		check(near(recs[0].ppu, f->spread / 127.0 * k32, 1e-6), "px_per_unit %.6f, want spread / 127 * k = %.6f",
		      (double)recs[0].ppu, f->spread / 127.0 * k32);
		check(recs[0].weight == 0.0f && recs[0].tint == 0xFFFFFFFFu, "weight 0, the tint as given");
	}
	/* a space: no quad, its advance; control characters: nothing */
	{
		const uint32_t s[3] = { 'a', ' ', 'b' };

		nrec = 0;
		mp_text_draw(R, 32, 0, 100, 0xFFFFFFFFu, "a \x01\x1F\x7F" "b");
		check(nrec == 2, "\"a b\" with control characters: two quads (%d)", nrec);
		check(near(mp_text_width(R, 32, "a \x01\x1F\x7F" "b"), adv64(R, s, 3) / 64.0 * k32, 1e-4),
		      "control characters take no room");
	}
	/* UTF-8: what each malformed sequence becomes (U+FFFD a bad byte) */
	{
		static const struct {
			const char *s;
			int boxes, quads;
		} u[] = {
			{ "\xC3\xA4", 0, 1 },               /* a-umlaut */
			{ "\x80", 1, 1 },                   /* a stray continuation byte */
			{ "a\xC3", 1, 2 },                  /* cut at the end */
			{ "\xC0\xAF", 2, 2 },               /* overlong '/' */
			{ "\xE0\x80\x80", 3, 3 },           /* overlong NUL */
			{ "\xED\xA0\x80", 3, 3 },           /* a surrogate */
			{ "\xF4\x90\x80\x80", 4, 4 },       /* beyond U+10FFFF */
			{ "\xF0\x9F\x98\x80", 1, 1 },       /* U+1F600: valid, not in the face */
			{ "\xE4\xB8\xAD", 1, 1 },           /* U+4E2D: valid, not in the face */
			{ "\xC3(", 1, 2 },                  /* a lead byte then ASCII */
		};
		const mp_glyph *box = G(R, 0xFFFD);
		size_t t;

		check(box != NULL, "the test font has U+FFFD");
		for (t = 0; t < sizeof(u) / sizeof(u[0]); t++) {
			int boxes = 0;

			nrec = 0;
			mp_text_draw(R, 32, 0, 100, 0xFFFFFFFFu, u[t].s);
			for (i = 0; i < nrec; i++)
				if (box && near(recs[i].u0, (double)box->x / f->atlas_w, 1e-6) && near(recs[i].v0, (double)box->y / f->atlas_h, 1e-6))
					boxes++;
			check(nrec == u[t].quads && boxes == u[t].boxes, "UTF-8 case %d: %d quads %d boxes, want %d / %d", (int)t, nrec,
			      boxes, u[t].quads, u[t].boxes);
		}
		check_quad(0, R, 0xFFFD, 0, 100, k32, "U+4E2D draws the box");
	}
	/* metrics */
	check(near(mp_text_ascent(R, 32), f->ascent * k32, 1e-4), "mp_text_ascent");
	check(near(mp_text_line_height(R, 32), (f->ascent + f->descent + f->line_gap) * k32, 1e-4), "mp_text_line_height");
	check(mp_text_width(R, 32, "") == 0.0f && mp_text_width(R, 32, NULL) == 0.0f && mp_text_width(R, 0, "a") == 0.0f &&
	          mp_text_width(-1, 32, "a") == 0.0f && mp_text_width(MP_FONT_COUNT, 32, "a") == 0.0f,
	      "empty / NULL / size 0 / a bad face: width 0");
	/* alignment and vertical centring in a box */
	{
		const mp_rect box = { 300, 400, 500, 80 };
		const double w = mp_text_width(R, 32, "Zentriert");
		const double base = floor((box.y + (box.h - (f->ascent + f->descent) * k32) / 2 + f->ascent * k32) + 0.5);
		int a;

		for (a = 0; a < 3; a++) {
			const double x = a == MP_ALIGN_LEFT ? box.x : (a == MP_ALIGN_CENTER ? box.x + (box.w - w) / 2 : box.x + box.w - w);

			nrec = 0;
			mp_text_draw_in(R, 32, box, a, 0xFFFFFFFFu, "Zentriert");
			check(nrec == 9, "draw_in align %d: 9 quads (%d)", a, nrec);
			check_quad(0, R, 'Z', x, base, k32, a == 0 ? "align left" : (a == 1 ? "align centre" : "align right"));
		}
	}
	/* the ellipsis: the longest start that fits with U+2026, no space before it */
	{
		const char *s = "Ein sehr langer Dateiname der nicht passt";
		const mp_rect box = { 0, 0, 330, 60 };
		const mp_glyph *ell = G(R, 0x2026);
		uint32_t cps[64];
		int n = 0, fit = 0, cut;
		long a;

		for (i = 0; s[i]; i++)
			cps[n++] = (unsigned char)s[i];
		/* the most code points whose advance + kerning + the ellipsis fits */
		for (cut = 1; cut <= n; cut++) {
			a = adv64(R, cps, cut) + K(R, cps[cut - 1], 0x2026) + ell->advance;
			if (a / 64.0 * k32 > box.w)
				break;
			fit = cut;
		}
		while (fit > 0 && cps[fit - 1] == ' ')
			fit--;
		nrec = 0;
		mp_text_draw_in(R, 32, box, MP_ALIGN_LEFT, 0xFFFFFFFFu, s);
		{
			int ink = 0;

			for (i = 0; i < fit; i++)
				ink += cps[i] != ' ';
			check(nrec == ink + 1, "ellipsis: %d quads, want %d glyphs + the ellipsis", nrec, ink);
		}
		if (nrec) {
			const double x_ell = (adv64(R, cps, fit) + K(R, cps[fit - 1], 0x2026)) / 64.0 * k32;
			const double base = floor((box.y + (box.h - (f->ascent + f->descent) * k32) / 2 + f->ascent * k32) + 0.5);

			check_quad(nrec - 1, R, 0x2026, x_ell, base, k32, "the ellipsis last");
			check((adv64(R, cps, fit) + K(R, cps[fit - 1], 0x2026) + ell->advance) / 64.0 * k32 <= box.w,
			      "the shortened text fits");
		}
		nrec = 0;
		mp_text_draw_in(R, 32, (mp_rect){ 0, 0, 5, 60 }, MP_ALIGN_LEFT, 0xFFFFFFFFu, s);
		check(nrec == 0, "a box narrower than the ellipsis: nothing drawn (%d)", nrec);
		nrec = 0;
		mp_text_draw_in(R, 32, (mp_rect){ 0, 0, (float)(ell->advance / 64.0 * k32) + 0.01f, 60 }, MP_ALIGN_LEFT,
		                0xFFFFFFFFu, s);
		check(nrec == 1, "a box as wide as the ellipsis: the ellipsis alone (%d)", nrec);
	}
	/* tracking: after every glyph */
	{
		const uint32_t cps[5] = { 'B', 'A', 'D', 'G', 'E' };
		double x;

		nrec = 0;
		x = mp_text_draw_tracked(R, 22, 1.5f, 10, 50, 0xFFFFFFFFu, "BADGE");
		check(near(x, 10 + adv64(R, cps, 5) / 64.0 * (22.0 / f->base_size) + 5 * 1.5, 1e-3), "tracked: the pen after the text");
		check_quad(3, R, 'G', 10 + adv64(R, cps, 3) / 64.0 * (22.0 / f->base_size) + 3 * 1.5, 50, 22.0 / f->base_size,
		           "tracked G");
	}
	/* 720p: the baseline on a whole display pixel, px_per_unit with the scale */
	{
		fsx = fsy = 2.0f / 3.0f;
		nrec = 0;
		mp_text_draw(R, 32, 100, 200.4f, 0xFFFFFFFFu, "H");
		check_quad(0, R, 'H', 100, floor(200.4 * 2.0 / 3.0 + 0.5) * 1.5, k32, "720p baseline snapped");
		check(near(recs[0].ppu, f->spread / 127.0 * k32 * 2.0 / 3.0, 1e-6), "720p px_per_unit");
		fsx = fsy = 1.0f;
	}
	mp_font_shutdown();
	check(texs[0].state == 2 && texs[1].state == 2, "mp_font_shutdown frees the textures once each");
	if (fails) {
		printf("TEXT UNIT FAILED: %d of %d checks\n", fails, checks);
		return 1;
	}
	printf("text_unit: %d checks passed\nTEXT UNIT OK\n", checks);
	return 0;
}
