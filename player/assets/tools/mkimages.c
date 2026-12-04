/* mkimages.c - TEE Media Player PS3 asset tool (Mac): the package's XMB images in the player's design system
   (player/docs/ARCHITECTURE.md): ICON0.PNG (320 x 176, the icon) and PIC1.PNG (1920 x 1080, the background).

     mkimages <fonts_dir> <out_dir>

   A deep navy vertical gradient (#070B14 -> #0E1526) with soft teal (#2DD4BF) and violet (#7C6CFF) glows, the play
   glyph (a rounded triangle) in the accent gradient, "TEE" and "Media Player" set in Lato with FreeType (the fonts of
   player/assets/fonts). Everything is blended "source over" in sRGB like the console's renderer (only the accent
   gradient's colours are mixed in linear light); an ordered dither of one step keeps the dark gradients free of bands.
   All original work of this project; the same bytes on every run. */
#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_OUTLINE_H

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "common.h"

typedef struct { float r, g, b; } rgb;

typedef struct {
	int w, h;
	rgb *px;                  /* sRGB-encoded, 0 .. 1 */
	double scale;             /* design units (the 1920 x 1080 canvas) -> pixels */
} image;

static FT_Library lib;
static const char *fonts_dir;

static double srgb_to_lin(double c)
{
	return c <= 0.04045 ? c / 12.92 : pow((c + 0.055) / 1.055, 2.4);
}

static double lin_to_srgb(double c)
{
	c = c < 0 ? 0 : c > 1 ? 1 : c;
	return c <= 0.0031308 ? c * 12.92 : 1.055 * pow(c, 1 / 2.4) - 0.055;
}

static rgb hex(unsigned v)
{
	rgb c = { ((v >> 16) & 255) / 255.0f, ((v >> 8) & 255) / 255.0f, (v & 255) / 255.0f };
	return c;
}

static double clamp01(double v)
{
	return v < 0 ? 0 : v > 1 ? 1 : v;
}

static double smoothstep(double a, double b, double x)
{
	double t = clamp01((x - a) / (b - a));
	return t * t * (3 - 2 * t);
}

/* ---- background ------------------------------------------------------------------------------------------------- */

typedef struct {
	double x, y, r;           /* design units */
	unsigned color;
	double strength;
} glow;

/* the vertical gradient, and the glows blended over it like the player's soft circles: "source over" in sRGB with
   the glow's opacity times a smooth falloff from its centre to its radius */
static void background(image *im, const glow *gl, int ngl)
{
	rgb top = hex(0x070B14), bot = hex(0x0E1526);
	rgb gc[8];
	for (int i = 0; i < ngl && i < 8; i++)
		gc[i] = hex(gl[i].color);
	for (int y = 0; y < im->h; y++) {
		double t = (y + 0.5) / im->h;
		rgb base = { (float)(top.r + (bot.r - top.r) * t), (float)(top.g + (bot.g - top.g) * t),
		             (float)(top.b + (bot.b - top.b) * t) };
		for (int x = 0; x < im->w; x++) {
			rgb c = base;
			double ux = (x + 0.5) / im->scale, uy = (y + 0.5) / im->scale;
			for (int i = 0; i < ngl && i < 8; i++) {
				double d = hypot(ux - gl[i].x, uy - gl[i].y) / gl[i].r;
				if (d >= 1)
					continue;
				double f = 1 - smoothstep(0, 1, d);
				double a = gl[i].strength * f * f * (1.5 - 0.5 * f);
				c.r = (float)(c.r * (1 - a) + gc[i].r * a);
				c.g = (float)(c.g * (1 - a) + gc[i].g * a);
				c.b = (float)(c.b * (1 - a) + gc[i].b * a);
			}
			im->px[(size_t)y * im->w + x] = c;
		}
	}
}

static void blend(image *im, int x, int y, rgb c, double a)
{
	if (x < 0 || y < 0 || x >= im->w || y >= im->h || a <= 0)
		return;
	a = clamp01(a);
	rgb *p = &im->px[(size_t)y * im->w + x];
	p->r = (float)(p->r * (1 - a) + c.r * a);
	p->g = (float)(p->g * (1 - a) + c.g * a);
	p->b = (float)(p->b * (1 - a) + c.b * a);
}

/* ---- the play glyph: a rounded triangle in the accent gradient ------------------------------------------------------- */

static double d_seg(double px, double py, double ax, double ay, double bx, double by)
{
	double ux = bx - ax, uy = by - ay, vx = px - ax, vy = py - ay;
	double h = clamp01((vx * ux + vy * uy) / (ux * ux + uy * uy));
	return hypot(vx - ux * h, vy - uy * h);
}

/* the signed distance to the triangle (x0,y0) (x0,y1) (x2,(y0+y1)/2) - pointing right - with corners rounded to r */
static double sd_play(double px, double py, double x0, double y0, double y1, double x2, double r)
{
	double v[6] = { x0, y0, x0, y1, x2, (y0 + y1) / 2 };
	/* shrink by r (the corners move along their bisectors), then grow by r */
	double s[6];
	double cx = (v[0] + v[2] + v[4]) / 3, cy = (v[1] + v[3] + v[5]) / 3;
	for (int i = 0; i < 3; i++) {
		int p = (i + 2) % 3, q = (i + 1) % 3;
		double e1x = v[2 * i] - v[2 * p], e1y = v[2 * i + 1] - v[2 * p + 1];
		double e2x = v[2 * q] - v[2 * i], e2y = v[2 * q + 1] - v[2 * i + 1];
		double l1 = hypot(e1x, e1y), l2 = hypot(e2x, e2y);
		double n1x = -e1y / l1, n1y = e1x / l1, n2x = -e2y / l2, n2y = e2x / l2;
		/* point the normals inwards */
		if ((cx - v[2 * i]) * n1x + (cy - v[2 * i + 1]) * n1y < 0)
			n1x = -n1x, n1y = -n1y;
		if ((cx - v[2 * i]) * n2x + (cy - v[2 * i + 1]) * n2y < 0)
			n2x = -n2x, n2y = -n2y;
		double bx = n1x + n2x, by = n1y + n2y, bl = hypot(bx, by);
		double c = (n1x * bx + n1y * by) / bl;
		s[2 * i] = v[2 * i] + bx / bl * r / c;
		s[2 * i + 1] = v[2 * i + 1] + by / bl * r / c;
	}
	double d = fmin(d_seg(px, py, s[0], s[1], s[2], s[3]),
	                fmin(d_seg(px, py, s[2], s[3], s[4], s[5]), d_seg(px, py, s[4], s[5], s[0], s[1])));
	int inside = 1;
	for (int i = 0; i < 3; i++) {
		int j = (i + 1) % 3;
		double cr = (s[2 * j] - s[2 * i]) * (py - s[2 * i + 1]) - (s[2 * j + 1] - s[2 * i + 1]) * (px - s[2 * i]);
		double cc = (s[2 * j] - s[2 * i]) * (cy - s[2 * i + 1]) - (s[2 * j + 1] - s[2 * i + 1]) * (cx - s[2 * i]);
		if ((cr > 0) != (cc > 0))
			inside = 0;
	}
	return (inside ? -d : d) - r;
}

/* the accent gradient: teal -> violet along the direction (dx, dy), t = 0 .. 1 */
static rgb accent(double t)
{
	rgb a = hex(0x2DD4BF), b = hex(0x7C6CFF);
	t = clamp01(t);
	/* mixed in linear light so the middle does not go muddy */
	rgb c = {
		(float)lin_to_srgb(srgb_to_lin(a.r) * (1 - t) + srgb_to_lin(b.r) * t),
		(float)lin_to_srgb(srgb_to_lin(a.g) * (1 - t) + srgb_to_lin(b.g) * t),
		(float)lin_to_srgb(srgb_to_lin(a.b) * (1 - t) + srgb_to_lin(b.b) * t) };
	return c;
}

/* the play glyph with its top left corner at (x, y) and height h (design units), a soft accent halo behind it */
static void play_glyph(image *im, double x, double y, double h, double halo)
{
	double w = h * 0.88, r = h * 0.12, s = im->scale;
	double x0 = x * s, y0 = y * s, y1 = (y + h) * s, x2 = (x + w) * s, rr = r * s;
	double cx = (x0 + x2) / 2 - 0.05 * (x2 - x0), cy = (y0 + y1) / 2;
	int bx0 = (int)floor(x0 - h * s), bx1 = (int)ceil(x2 + h * s), by0 = (int)floor(y0 - h * s), by1 = (int)ceil(y1 + h * s);
	for (int py = by0; py <= by1; py++)
		for (int px = bx0; px <= bx1; px++) {
			double fx = px + 0.5, fy = py + 0.5;
			/* the halo: a wide, faint glow in the gradient's colours */
			if (halo > 0) {
				double d = hypot(fx - cx, fy - cy) / (h * s * 0.95);
				if (d < 1) {
					double a = halo * pow(1 - smoothstep(0, 1, d), 2.0);
					blend(im, px, py, accent(clamp01((fx - x0 + fy - y0) / ((x2 - x0) + (y1 - y0)))), a);
				}
			}
			double d = sd_play(fx, fy, x0, y0, y1, x2, rr);
			double cov = clamp01(0.5 - d);
			if (cov <= 0)
				continue;
			/* the gradient runs from the top left (teal) to the bottom right (violet) */
			double t = ((fx - x0) * 0.55 + (fy - y0) * 0.45) / ((x2 - x0) * 0.55 + (y1 - y0) * 0.45);
			blend(im, px, py, accent(t), cov);
		}
}

/* a thin ring (circle outline) of width w around (cx, cy), radius r, in colour c at opacity a; towards the angle
   `fade_at` (radians, 0 = right, y down) it fades to 15 % of that, for a light, open look */
static void ring(image *im, double cx, double cy, double r, double w, rgb c, double a, double fade_at)
{
	double s = im->scale;
	cx *= s, cy *= s, r *= s, w *= s;
	int x0 = (int)floor(cx - r - w - 2), x1 = (int)ceil(cx + r + w + 2);
	int y0 = (int)floor(cy - r - w - 2), y1 = (int)ceil(cy + r + w + 2);
	for (int y = y0; y <= y1; y++)
		for (int x = x0; x <= x1; x++) {
			double dx = x + 0.5 - cx, dy = y + 0.5 - cy;
			double d = fabs(hypot(dx, dy) - r) - w / 2;
			double cov = clamp01(0.5 - d);
			if (cov <= 0)
				continue;
			double f = 0.5 + 0.5 * cos(atan2(dy, dx) - fade_at);   /* 1 at fade_at, 0 opposite */
			blend(im, x, y, c, a * cov * (1 - 0.85 * f));
		}
}

/* a horizontal bar with round ends in the accent gradient (left teal, right violet) */
static void accent_bar(image *im, double x, double y, double w, double h)
{
	double s = im->scale;
	x *= s, y *= s, w *= s, h *= s;
	double r = h / 2;
	for (int py = (int)floor(y - 1); py <= (int)ceil(y + h + 1); py++)
		for (int px = (int)floor(x - 1); px <= (int)ceil(x + w + 1); px++) {
			double fx = px + 0.5, fy = py + 0.5;
			double qx = fabs(fx - (x + w / 2)) - (w / 2 - r), qy = fabs(fy - (y + h / 2));
			double d = (qx > 0 ? hypot(qx, qy) : qy) - r;
			double cov = clamp01(0.5 - d);
			if (cov > 0)
				blend(im, px, py, accent((fx - x) / w), cov);
		}
}

/* ---- text ------------------------------------------------------------------------------------------------------- */

typedef struct {
	FT_Face face;
	double emb_x, emb_y;      /* emboldening (FT_Outline_EmboldenXY), em fractions: the player's MP_FONT_BOLD look */
} font;

static void font_open(font *f, const char *file, double emb_x, double emb_y)
{
	char path[1024];
	snprintf(path, sizeof path, "%s/%s", fonts_dir, file);
	if (FT_New_Face(lib, path, 0, &f->face))
		die("cannot open %s", path);
	f->emb_x = emb_x;
	f->emb_y = emb_y;
}

/* the width of a line in pixels at size px with letter-spacing `track` px */
static double text_width(font *f, double px, double track, const char *s)
{
	FT_Set_Char_Size(f->face, 0, (FT_F26Dot6)lround(px * 64), 72, 72);
	double x = 0;
	FT_UInt prev = 0;
	for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
		FT_UInt gi = FT_Get_Char_Index(f->face, *p);
		if (prev) {
			FT_Vector k;
			FT_Get_Kerning(f->face, prev, gi, FT_KERNING_UNFITTED, &k);
			x += k.x / 64.0;
		}
		FT_Load_Glyph(f->face, gi, FT_LOAD_NO_HINTING);
		x += f->face->glyph->linearHoriAdvance / 65536.0 + f->emb_x * px + (p[1] ? track : 0);
		prev = gi;
	}
	return x;
}

/* draws a line with its baseline at (x, y) pixels in colour c at opacity alpha; returns the x after it */
static double text_draw(image *im, font *f, double px, double track, double x, double y, rgb c, double alpha,
                        const char *s)
{
	FT_Set_Char_Size(f->face, 0, (FT_F26Dot6)lround(px * 64), 72, 72);
	FT_UInt prev = 0;
	for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
		FT_UInt gi = FT_Get_Char_Index(f->face, *p);
		if (prev) {
			FT_Vector k;
			FT_Get_Kerning(f->face, prev, gi, FT_KERNING_UNFITTED, &k);
			x += k.x / 64.0;
		}
		if (FT_Load_Glyph(f->face, gi, FT_LOAD_NO_HINTING))
			die("glyph");
		FT_GlyphSlot g = f->face->glyph;
		double adv = g->linearHoriAdvance / 65536.0;
		if (f->emb_x > 0 || f->emb_y > 0)
			FT_Outline_EmboldenXY(&g->outline, (FT_Pos)lround(f->emb_x * px * 64), (FT_Pos)lround(f->emb_y * px * 64));
		/* the fractional pen position goes into the outline */
		double ix = floor(x), fx = x - ix, iy = floor(y), fy = y - iy;
		FT_Outline_Translate(&g->outline, (FT_Pos)lround(fx * 64), (FT_Pos)lround(-fy * 64));
		if (FT_Render_Glyph(g, FT_RENDER_MODE_NORMAL))
			die("render");
		FT_Bitmap *b = &g->bitmap;
		for (unsigned r = 0; r < b->rows; r++)
			for (unsigned q = 0; q < b->width; q++) {
				double a = b->buffer[r * b->pitch + q] / 255.0;
				blend(im, (int)ix + g->bitmap_left + (int)q, (int)iy - g->bitmap_top + (int)r, c, a * alpha);
			}
		x += adv + f->emb_x * px + track;
		prev = gi;
	}
	return x;
}

/* ---- output ----------------------------------------------------------------------------------------------------- */

/* the 8 x 8 Bayer matrix: an ordered dither of one step keeps the dark gradients free of bands and, unlike noise, still
   compresses well */
static const uint8_t bayer8[8][8] = {
	{ 0, 32, 8, 40, 2, 34, 10, 42 },   { 48, 16, 56, 24, 50, 18, 58, 26 },
	{ 12, 44, 4, 36, 14, 46, 6, 38 },  { 60, 28, 52, 20, 62, 30, 54, 22 },
	{ 3, 35, 11, 43, 1, 33, 9, 41 },   { 51, 19, 59, 27, 49, 17, 57, 25 },
	{ 15, 47, 7, 39, 13, 45, 5, 37 },  { 63, 31, 55, 23, 61, 29, 53, 21 },
};

static void save(const image *im, const char *path)
{
	uint8_t *out = xmalloc((size_t)im->w * im->h * 3);
	for (int y = 0; y < im->h; y++)
		for (int x = 0; x < im->w; x++) {
			const rgb *p = &im->px[(size_t)y * im->w + x];
			float c[3] = { p->r, p->g, p->b };
			for (int k = 0; k < 3; k++) {
				/* each channel's pattern shifted, so the dither does not tint */
				double d = (bayer8[(y + 3 * k) & 7][(x + 5 * k) & 7] + 0.5) / 64.0 - 0.5;
				double v = floor(c[k] * 255.0 + d + 0.5);
				out[((size_t)y * im->w + x) * 3 + k] = (uint8_t)(v < 0 ? 0 : v > 255 ? 255 : v);
			}
		}
	png_write(path, out, im->w, im->h, 3);
	free(out);
}

static void image_new(image *im, int w, int h, double scale)
{
	im->w = w;
	im->h = h;
	im->scale = scale;
	im->px = xcalloc((size_t)w * h, sizeof(rgb));
}

int main(int argc, char **argv)
{
	if (argc != 3)
		die("usage: mkimages <fonts_dir> <out_dir>");
	fonts_dir = argv[1];
	if (FT_Init_FreeType(&lib))
		die("FT_Init_FreeType");
	font light, regular, bold;
	font_open(&light, "Lato-Light.ttf", 0, 0);
	font_open(&regular, "Lato-Regular.ttf", 0, 0);
	font_open(&bold, "Lato-Regular.ttf", 0.022, 0.016);
	rgb text = hex(0xF4F7FB), secondary = hex(0xA9B4C8);
	char path[1024];

	/* ---- PIC1: 1920 x 1080 ---- */
	{
		image im;
		image_new(&im, 1920, 1080, 1.0);
		glow gl[] = {
			{ 1500, 160, 1000, 0x2DD4BF, 0.20 },
			{ 300, 1000, 1100, 0x7C6CFF, 0.22 },
			{ 1480, 820, 700, 0x7C6CFF, 0.10 },
		};
		background(&im, gl, 3);
		/* the lockup, bottom right: the play glyph in its orbit, "TEE", "Media Player" and an accent line */
		double gx = 1176, gy = 724, gh = 176;
		double ocx = gx + gh * 0.40, ocy = gy + gh / 2;
		ring(&im, ocx, ocy, 250, 2.0, text, 0.075, -2.3);
		ring(&im, ocx, ocy, 410, 2.0, text, 0.045, -2.3);
		ring(&im, ocx, ocy, 600, 2.0, text, 0.028, -2.3);
		play_glyph(&im, gx, gy, gh, 0.16);
		double tx = gx + gh * 0.88 + 58;
		text_draw(&im, &bold, 156, 10, tx - 4, gy + 118, text, 1.0, "TEE");
		text_draw(&im, &light, 66, 1.5, tx, gy + 186, secondary, 1.0, "Media Player");
		accent_bar(&im, tx + 2, gy + 222, 150, 6);
		snprintf(path, sizeof path, "%s/PIC1.PNG", argv[2]);
		save(&im, path);
		free(im.px);
	}

	/* ---- ICON0: 320 x 176 ---- */
	{
		image im;
		image_new(&im, 320, 176, 1.0);
		glow gl[] = {
			{ 40, 0, 260, 0x2DD4BF, 0.26 },
			{ 300, 176, 280, 0x7C6CFF, 0.30 },
		};
		background(&im, gl, 2);
		/* the lockup centred: the play glyph, a gap, the text block */
		double gh = 80, gap = 22;
		/* the subtitle in Regular: the XMB also shows the icon smaller, where Light gets too thin */
		double tw = fmax(text_width(&bold, 64, 4, "TEE"), text_width(&regular, 26, 0.3, "Media Player"));
		double gx = floor((320 - (gh * 0.88 + gap + tw)) / 2), gy = (176 - gh) / 2;
		play_glyph(&im, gx, gy, gh, 0.20);
		double tx = gx + gh * 0.88 + gap;
		text_draw(&im, &bold, 64, 4, tx - 2, 96, text, 1.0, "TEE");
		text_draw(&im, &regular, 26, 0.3, tx, 130, secondary, 1.0, "Media Player");
		snprintf(path, sizeof path, "%s/ICON0.PNG", argv[2]);
		save(&im, path);
		free(im.px);
	}
	FT_Done_Face(light.face);
	FT_Done_Face(regular.face);
	FT_Done_Face(bold.face);
	FT_Done_FreeType(lib);
	printf("ICON0.PNG 320 x 176, PIC1.PNG 1920 x 1080\n");
	return 0;
}
