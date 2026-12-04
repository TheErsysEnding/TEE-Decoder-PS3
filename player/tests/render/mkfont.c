/* mkfont.c - the renderer tests' own SDF fonts (leaf 1.1 makes the player's; these only test the text layer, in the
   same format: player/src/core/mp_font.h).

   mkfont <out.c> <Lato-Regular.ttf> <SourceCodePro-Regular.ttf>
   writes a C file with mp_fonts[]: REGULAR = Lato Regular (ASCII, Latin-1, the punctuation of mp_font.h's set, a
   U+FFFD box drawn here), LIGHT and BOLD the same data (one texture: the text layer shares it), MONO = Source Code
   Pro (ASCII + U+FFFD). Base size 64 pixels an em, spread 8 pixels. FreeType's SDF renderer (inside > 128, 128 steps
   a spread) is mapped to mp_font.h's 127 steps a spread: v = 128 + (v_ft - 128) * 127 / 128. Glyph advances are
   FreeType's unhinted (linear) ones, kerning its unfitted pairs, both 26.6. Deterministic output. */
#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_MODULE_H

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define BASE 64
#define SPREAD 8
#define ATLAS_W 1024
#define PAD 1                                 /* texels between cells (all 0: far outside) */

typedef struct {
	uint32_t cp;
	int w, h, left, top, adv64;
	uint8_t *px;                          /* w * h */
	int x, y;
} gl;

typedef struct {
	const char *name, *id;
	gl g[400];
	int n;
	int asc, desc, gap;
	int aw, ah;
	uint8_t *atlas;
	struct { uint32_t l, r; int adj; } k[20000];
	int nk;
} font;

static FT_Library lib;

static void die(const char *m, const char *a)
{
	fprintf(stderr, "mkfont: %s %s\n", m, a ? a : "");
	exit(1);
}

static uint8_t remap(uint8_t v)
{
	const int d = (int)v - 128;
	int r = 128 + (int)lround((double)d * 127.0 / 128.0);

	return (uint8_t)(r < 0 ? 0 : r > 255 ? 255 : r);
}

/* the U+FFFD box: a rectangle outline 0.55 x 0.70 em, stroke 0.06 em, on the baseline; exact distances */
static void box_glyph(gl *g)
{
	const double bw = 0.55 * BASE, bh = 0.70 * BASE, st = 0.06 * BASE;
	int x, y;

	g->cp = 0xFFFD;
	g->w = (int)ceil(bw) + 2 * SPREAD;
	g->h = (int)ceil(bh) + 2 * SPREAD;
	g->left = (int)lround(0.06 * BASE) - SPREAD;
	g->top = (int)ceil(bh) + SPREAD;
	g->adv64 = (int)lround((bw + 0.12 * BASE) * 64.0);
	g->px = malloc((size_t)g->w * (size_t)g->h);
	for (y = 0; y < g->h; y++)
		for (x = 0; x < g->w; x++) {
			/* the texel centre relative to the box centre */
			const double px = x + 0.5 - (SPREAD + bw / 2), py = y + 0.5 - (SPREAD + bh / 2);
			const double qx = fabs(px) - bw / 2, qy = fabs(py) - bh / 2;
			const double out = hypot(qx > 0 ? qx : 0, qy > 0 ? qy : 0) + fmin(fmax(qx, qy), 0.0);
			const double ring = fmax(out, -out - st);           /* < 0 inside the stroke */
			int v = 128 + (int)lround(-ring * 127.0 / SPREAD);

			g->px[y * g->w + x] = (uint8_t)(v < 0 ? 0 : v > 255 ? 255 : v);
		}
}

static void load_face(font *f, const char *path, const uint32_t *cps, int ncp)
{
	FT_Face face;
	int i, j;

	if (FT_New_Face(lib, path, 0, &face))
		die("cannot open", path);
	if (FT_Set_Pixel_Sizes(face, 0, BASE))
		die("cannot size", path);
	f->asc = (int)lround(face->size->metrics.ascender / 64.0);
	f->desc = (int)lround(-face->size->metrics.descender / 64.0);
	f->gap = (int)lround(face->size->metrics.height / 64.0) - f->asc - f->desc;
	if (f->gap < 0)
		f->gap = 0;
	for (i = 0; i < ncp; i++) {
		const FT_UInt idx = FT_Get_Char_Index(face, cps[i]);
		FT_GlyphSlot s = face->glyph;
		gl *g = &f->g[f->n];
		int x, y;

		if (!idx)
			continue;
		if (FT_Load_Glyph(face, idx, FT_LOAD_DEFAULT | FT_LOAD_NO_HINTING))
			die("cannot load a glyph of", path);
		g->cp = cps[i];
		g->adv64 = (int)lround(s->linearHoriAdvance / 1024.0);   /* 16.16 -> 26.6 */
		if (s->outline.n_contours > 0) {
			if (FT_Render_Glyph(s, FT_RENDER_MODE_SDF))
				die("cannot render a glyph of", path);
			g->w = (int)s->bitmap.width;
			g->h = (int)s->bitmap.rows;
			g->left = s->bitmap_left;
			g->top = s->bitmap_top;
			g->px = malloc((size_t)g->w * (size_t)g->h + 1);
			for (y = 0; y < g->h; y++)
				for (x = 0; x < g->w; x++)
					g->px[y * g->w + x] = remap(s->bitmap.buffer[y * s->bitmap.pitch + x]);
		} else {                                       /* (a space: no ink, no cell) */
			g->w = g->h = 0;
			g->left = g->top = 0;
			g->px = NULL;
		}
		f->n++;
	}
	box_glyph(&f->g[f->n++]);
	/* kerning: every pair of the set the face has */
	if (FT_HAS_KERNING(face))
		for (i = 0; i < f->n; i++)
			for (j = 0; j < f->n; j++) {
				FT_Vector k;
				FT_UInt a = FT_Get_Char_Index(face, f->g[i].cp), b = FT_Get_Char_Index(face, f->g[j].cp);

				if (!a || !b || FT_Get_Kerning(face, a, b, FT_KERNING_UNFITTED, &k) || !k.x)
					continue;
				if (f->nk >= (int)(sizeof(f->k) / sizeof(f->k[0])))
					die("too many kerning pairs in", path);
				f->k[f->nk].l = f->g[i].cp;
				f->k[f->nk].r = f->g[j].cp;
				f->k[f->nk].adj = (int)k.x;
				f->nk++;
			}
	FT_Done_Face(face);
}

static int by_cp(const void *a, const void *b)
{
	const gl *x = a, *y = b;

	return x->cp < y->cp ? -1 : x->cp > y->cp;
}

static int by_pair(const void *a, const void *b)
{
	const uint32_t *x = a, *y = b;

	return x[0] != y[0] ? (x[0] < y[0] ? -1 : 1) : (x[1] < y[1] ? -1 : x[1] > y[1]);
}

/* shelves, tallest first (order by height, then code point: deterministic) */
static int by_height(const void *a, const void *b)
{
	const gl *const *x = a, *const *y = b;

	if ((*x)->h != (*y)->h)
		return (*y)->h - (*x)->h;
	return (*x)->cp < (*y)->cp ? -1 : 1;
}

static void pack(font *f)
{
	gl *order[400];
	int i, x = PAD, y = PAD, shelf = 0;

	for (i = 0; i < f->n; i++)
		order[i] = &f->g[i];
	qsort(order, (size_t)f->n, sizeof(order[0]), by_height);
	for (i = 0; i < f->n; i++) {
		gl *g = order[i];

		if (!g->w)
			continue;
		if (x + g->w + PAD > ATLAS_W) {
			x = PAD;
			y += shelf + PAD;
			shelf = 0;
		}
		g->x = x;
		g->y = y;
		x += g->w + PAD;
		if (g->h > shelf)
			shelf = g->h;
	}
	f->aw = ATLAS_W;
	f->ah = (y + shelf + PAD + 3) & ~3;
	f->atlas = calloc((size_t)f->aw * (size_t)f->ah, 1);
	for (i = 0; i < f->n; i++) {
		const gl *g = &f->g[i];
		int r;

		for (r = 0; r < g->h; r++)
			memcpy(f->atlas + (size_t)(g->y + r) * (size_t)f->aw + (size_t)g->x, g->px + (size_t)r * (size_t)g->w,
			       (size_t)g->w);
	}
	qsort(f->g, (size_t)f->n, sizeof(gl), by_cp);
	qsort(f->k, (size_t)f->nk, sizeof(f->k[0]), by_pair);
}

static void emit(FILE *o, const font *f)
{
	size_t i, n = (size_t)f->aw * (size_t)f->ah;
	int j;

	fprintf(o, "static const uint8_t atlas_%s[%zu] = {\n", f->id, n);
	for (i = 0; i < n; i++)
		fprintf(o, "%u,%s", f->atlas[i], i % 32 == 31 ? "\n" : "");
	fprintf(o, "};\n\nstatic const mp_glyph glyphs_%s[%d] = {\n", f->id, f->n);
	for (j = 0; j < f->n; j++) {
		const gl *g = &f->g[j];

		fprintf(o, "\t{ 0x%04X, %d, %d, %d, %d, %d, %d, %d },\n", (unsigned)g->cp, g->w ? g->x : 0, g->w ? g->y : 0,
		        g->w, g->h, g->left, g->top, g->adv64);
	}
	fprintf(o, "};\n\n");
	if (f->nk) {
		fprintf(o, "static const mp_kern kern_%s[%d] = {\n", f->id, f->nk);
		for (j = 0; j < f->nk; j++)
			fprintf(o, "\t{ 0x%04X, 0x%04X, %d },\n", (unsigned)f->k[j].l, (unsigned)f->k[j].r, f->k[j].adj);
		fprintf(o, "};\n\n");
	}
	fprintf(o, "static const mp_font_data font_%s = { \"%s\", %d, %d, %d, %d, %d, %d, %d, atlas_%s, %d, glyphs_%s, %d, %s%s };\n\n",
	        f->id, f->name, BASE, SPREAD, f->asc, f->desc, f->gap, f->aw, f->ah, f->id, f->n, f->id, f->nk,
	        f->nk ? "kern_" : "NULL", f->nk ? f->id : "");
}

static font regular, mono;

int main(int argc, char **argv)
{
	uint32_t cps[400];
	static const uint32_t extra[] = { 0x2013, 0x2014, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2026, 0x20AC, 0x2190,
	                                  0x2191, 0x2192, 0x2193, 0x25B6, 0x25C0 };
	int n = 0, i;
	FT_Int spread = SPREAD;
	FILE *o;

	if (argc != 4)
		die("usage: mkfont out.c Lato-Regular.ttf SourceCodePro-Regular.ttf", NULL);
	if (FT_Init_FreeType(&lib))
		die("no FreeType", NULL);
	FT_Property_Set(lib, "sdf", "spread", &spread);
	FT_Property_Set(lib, "bsdf", "spread", &spread);
	for (i = 0x20; i <= 0x7E; i++)
		cps[n++] = (uint32_t)i;
	for (i = 0xA0; i <= 0xFF; i++)
		cps[n++] = (uint32_t)i;
	for (i = 0; i < (int)(sizeof(extra) / sizeof(extra[0])); i++)
		cps[n++] = extra[i];
	regular.name = "Lato Regular (render test)";
	regular.id = "regular";
	load_face(&regular, argv[2], cps, n);
	mono.name = "Source Code Pro Regular (render test)";
	mono.id = "mono";
	load_face(&mono, argv[3], cps, 0x7F - 0x20);
	pack(&regular);
	pack(&mono);
	o = fopen(argv[1], "w");
	if (!o)
		die("cannot write", argv[1]);
	fprintf(o, "/* made by player/tests/render/mkfont.c from Lato Regular and Source Code Pro Regular (SIL OFL 1.1): the\n"
	           "   renderer tests' fonts - not the player's (assets/gen) */\n#include <stddef.h>\n#include <stdint.h>\n"
	           "#include \"mp_font.h\"\n\n");
	emit(o, &regular);
	emit(o, &mono);
	fprintf(o, "const mp_font_data *const mp_fonts[MP_FONT_COUNT] = { &font_regular, &font_regular, &font_regular, "
	           "&font_mono };\n");
	if (fclose(o))
		die("cannot write", argv[1]);
	printf("mkfont: regular %d glyphs %d kerning pairs atlas %dx%d; mono %d glyphs atlas %dx%d\n", regular.n, regular.nk,
	       regular.aw, regular.ah, mono.n, mono.aw, mono.ah);
	return 0;
}
