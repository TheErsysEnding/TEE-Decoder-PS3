/* mkpreview.c - TEE Media Player PS3 asset tool (Mac): the assets' preview sheet, built from the generated data
   itself (compiled with the C files of assets/gen through mp_font.h / mp_assets.h) the way the player draws it:

     mkpreview <ICON0.PNG> <PIC1.PNG> <out.png>

   - the assets in use at the design system's sizes (home cards, a list, chips, the statistics numbers, a toast);
   - text at 16 / 20 / 24 / 32 / 40 / 56 / 72 / 120 px from each SDF atlas, every glyph of each face, kerning on:
     bilinear samples of the atlas, coverage = smoothstep over one display pixel around the edge (128) as the
     fragment program does, blended "source over" in sRGB like the RSX;
   - every icon at 48 and 96 px (and in the accent colour) - mp_assets.h's in one row, V0.0.2's beyond it
     (mp_icons_more.h) in a second;
   - ICON0 at its size and a PIC1 thumbnail;
   - each sound's waveform (left teal, right violet) and its peak envelope, with length and peak measured here. */
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "common.h"
/* mp_assets.h's first comment holds a slash followed by an asterisk (the path of the generated files), which
   -Wcomment (part of -Wall) reports; until the header words it otherwise, its include is wrapped (clang and GCC
   both honour this pragma) */
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wcomment"
#include "mp_assets.h"
#pragma GCC diagnostic pop
#include "mp_font.h"
#include "mp_icons_more.h"

typedef struct { float r, g, b; } rgb;

static int W, H;
static rgb *px;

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

static void blend(int x, int y, rgb c, double a)
{
	if (x < 0 || y < 0 || x >= W || y >= H || a <= 0)
		return;
	a = clamp01(a);
	rgb *p = &px[(size_t)y * W + x];
	p->r = (float)(p->r * (1 - a) + c.r * a);
	p->g = (float)(p->g * (1 - a) + c.g * a);
	p->b = (float)(p->b * (1 - a) + c.b * a);
}

/* the design system's colours */
static rgb C_TEXT, C_SECOND, C_MUTED, C_TEAL, C_VIOLET, C_SURFACE;

/* a rounded rectangle, optionally soft (shadow), filled with c at opacity a */
static void rrect(double x, double y, double w, double h, double r, double soft, rgb c, double a)
{
	int x0 = (int)floor(x - soft), x1 = (int)ceil(x + w + soft), y0 = (int)floor(y - soft), y1 = (int)ceil(y + h + soft);
	for (int py = y0; py <= y1; py++)
		for (int pxx = x0; pxx <= x1; pxx++) {
			double qx = fabs(pxx + 0.5 - (x + w / 2)) - (w / 2 - r), qy = fabs(py + 0.5 - (y + h / 2)) - (h / 2 - r);
			double d = hypot(fmax(qx, 0), fmax(qy, 0)) + fmin(fmax(qx, qy), 0) - r;
			double cov = soft > 0 ? 1 - smoothstep(-soft / 2, soft / 2, d) : clamp01(0.5 - d);
			blend(pxx, py, c, a * cov);
		}
}

static void rrect_stroke(double x, double y, double w, double h, double r, double s, rgb c, double a)
{
	for (int py = (int)floor(y); py <= (int)ceil(y + h); py++)
		for (int pxx = (int)floor(x); pxx <= (int)ceil(x + w); pxx++) {
			double qx = fabs(pxx + 0.5 - (x + w / 2)) - (w / 2 - r), qy = fabs(py + 0.5 - (y + h / 2)) - (h / 2 - r);
			double d = hypot(fmax(qx, 0), fmax(qy, 0)) + fmin(fmax(qx, qy), 0) - r;
			double cov = clamp01(0.5 - d) * clamp01(0.5 + d + s);
			blend(pxx, py, c, a * cov);
		}
}

/* a card in the design system's surface style: shadow, surface #151E33 at 78 %, a 2-unit inner line of white at 6 % */
static void card(double x, double y, double w, double h)
{
	rrect(x, y + 16, w, h, 28, 48, hex(0x000000), 0.45);
	rrect(x, y, w, h, 28, 0, C_SURFACE, 0.78);
	rrect_stroke(x, y, w, h, 28, 2, hex(0xFFFFFF), 0.06);
}

/* the accent gradient (teal -> violet) at t = 0 .. 1 */
static rgb accent(double t)
{
	t = clamp01(t);
	rgb c = { (float)(C_TEAL.r + (C_VIOLET.r - C_TEAL.r) * t), (float)(C_TEAL.g + (C_VIOLET.g - C_TEAL.g) * t),
	          (float)(C_TEAL.b + (C_VIOLET.b - C_TEAL.b) * t) };
	return c;
}

/* a rounded rectangle's outline (s wide, inside) or fill (s = 0), in the accent gradient from left to right */
static void rrect_accent(double x, double y, double w, double h, double r, double s, double soft, double a)
{
	int x0 = (int)floor(x - soft), x1 = (int)ceil(x + w + soft), y0 = (int)floor(y - soft), y1 = (int)ceil(y + h + soft);
	for (int py = y0; py <= y1; py++)
		for (int pxx = x0; pxx <= x1; pxx++) {
			double qx = fabs(pxx + 0.5 - (x + w / 2)) - (w / 2 - r), qy = fabs(py + 0.5 - (y + h / 2)) - (h / 2 - r);
			double d = hypot(fmax(qx, 0), fmax(qy, 0)) + fmin(fmax(qx, qy), 0) - r;
			double cov = soft > 0 ? 1 - smoothstep(-soft / 2, soft / 2, d) : clamp01(0.5 - d);
			if (s > 0)
				cov *= clamp01(0.5 + d + s);
			blend(pxx, py, accent((pxx + 0.5 - x) / w), a * cov);
		}
}

/* ---- SDF sampling ----------------------------------------------------------------------------------------------- */

/* a bilinear sample of an SDF8 texture at texel coordinates (u, v) (texel centres at + 0.5), clamped to the cell */
static double sample(const uint8_t *tex, int tw, int cx, int cy, int cw, int ch, double u, double v)
{
	u -= 0.5, v -= 0.5;
	int iu = (int)floor(u), iv = (int)floor(v);
	double fu = u - iu, fv = v - iv;
	double s = 0;
	for (int j = 0; j < 2; j++)
		for (int i = 0; i < 2; i++) {
			int x = iu + i, y = iv + j;
			double t = 0;
			if (x >= 0 && y >= 0 && x < cw && y < ch)
				t = tex[(size_t)(cy + y) * tw + cx + x];
			s += t * (i ? fu : 1 - fu) * (j ? fv : 1 - fv);
		}
	return s;
}

/* draws an SDF cell (cx, cy, cw, ch texels) into the rectangle (x, y, w, h); `scale` = display px per texel */
static void sdf_quad(const uint8_t *tex, int tw, int cx, int cy, int cw, int ch, double spread, double x, double y,
                     double scale, rgb c, double a)
{
	int x0 = (int)floor(x), x1 = (int)ceil(x + cw * scale), y0 = (int)floor(y), y1 = (int)ceil(y + ch * scale);
	for (int py = y0; py < y1; py++)
		for (int pxx = x0; pxx < x1; pxx++) {
			double u = (pxx + 0.5 - x) / scale, v = (py + 0.5 - y) / scale;
			if (u < 0 || v < 0 || u > cw || v > ch)
				continue;
			double val = sample(tex, tw, cx, cy, cw, ch, u, v);
			double d = (val - 128.0) * spread / 127.0 * scale;      /* display px, > 0 inside */
			double cov = smoothstep(-0.5, 0.5, d);
			blend(pxx, py, c, a * cov);
		}
}

/* ---- text ------------------------------------------------------------------------------------------------------- */

static uint32_t utf8_next(const char **ps)
{
	const unsigned char *s = (const unsigned char *)*ps;
	uint32_t c = s[0];
	int n = 0;
	if (c < 0x80)
		n = 0;
	else if ((c & 0xE0) == 0xC0)
		c &= 0x1F, n = 1;
	else if ((c & 0xF0) == 0xE0)
		c &= 0x0F, n = 2;
	else if ((c & 0xF8) == 0xF0)
		c &= 0x07, n = 3;
	else
		c = 0xFFFD;
	for (int i = 1; i <= n; i++) {
		if ((s[i] & 0xC0) != 0x80) {
			*ps = (const char *)s + i;
			return 0xFFFD;
		}
		c = c << 6 | (s[i] & 0x3F);
	}
	*ps = (const char *)s + 1 + n;
	return c;
}

static const mp_glyph *glyph(const mp_font_data *f, uint32_t cp)
{
	int lo = 0, hi = f->nglyphs - 1;
	while (lo <= hi) {
		int m = (lo + hi) / 2;
		if (f->glyphs[m].cp == cp)
			return &f->glyphs[m];
		if (f->glyphs[m].cp < cp)
			lo = m + 1;
		else
			hi = m - 1;
	}
	return cp == 0xFFFD ? NULL : glyph(f, 0xFFFD);
}

static int kern(const mp_font_data *f, uint32_t l, uint32_t r)
{
	int lo = 0, hi = f->nkern - 1;
	while (lo <= hi) {
		int m = (lo + hi) / 2;
		const mp_kern *k = &f->kern[m];
		if (k->left == l && k->right == r)
			return k->adjust;
		if (k->left < l || (k->left == l && k->right < r))
			lo = m + 1;
		else
			hi = m - 1;
	}
	return 0;
}

static double text_width(int font, double size, double track, const char *s)
{
	const mp_font_data *f = mp_fonts[font];
	double sc = size / f->base_size, x = 0;
	uint32_t prev = 0;
	while (*s) {
		uint32_t cp = utf8_next(&s);
		const mp_glyph *g = glyph(f, cp);
		if (prev)
			x += kern(f, prev, cp) / 64.0 * sc;
		x += g->advance / 64.0 * sc + (*s ? track : 0);
		prev = cp;
	}
	return x;
}

static double text(int font, double size, double track, double x, double y, rgb c, double a, const char *s)
{
	const mp_font_data *f = mp_fonts[font];
	double sc = size / f->base_size;
	uint32_t prev = 0;
	while (*s) {
		uint32_t cp = utf8_next(&s);
		const mp_glyph *g = glyph(f, cp);
		if (prev)
			x += kern(f, prev, cp) / 64.0 * sc;
		if (g->w && g->h)
			sdf_quad(f->atlas, f->atlas_w, g->x, g->y, g->w, g->h, f->spread, x + g->left * sc, y - g->top * sc, sc,
			         c, a);
		x += g->advance / 64.0 * sc + track;
		prev = cp;
	}
	return x;
}

/* an icon drawn `size` units wide (its whole cell; the art is the middle 20 / 24 of it) */
static void icon(int id, double x, double y, double size, rgb c, double a)
{
	sdf_quad(mp_icons.atlas, mp_icons.atlas_w, mp_icons.pos[id].x, mp_icons.pos[id].y, mp_icons.cell, mp_icons.cell,
	         mp_icons.spread, x, y, size / mp_icons.cell, c, a);
}

/* ---- images ------------------------------------------------------------------------------------------------------ */

/* an RGBA image scaled into (x, y, w, h) with a box filter */
static void picture(const uint8_t *img, int iw, int ih, double x, double y, double w, double h, double radius)
{
	double sx = iw / w, sy = ih / h;
	for (int py = (int)floor(y); py < (int)ceil(y + h); py++)
		for (int pxx = (int)floor(x); pxx < (int)ceil(x + w); pxx++) {
			double u0 = (pxx - x) * sx, v0 = (py - y) * sy;
			double r = 0, g = 0, b = 0, n = 0;
			for (int v = (int)floor(v0); v < (int)ceil(v0 + sy); v++)
				for (int u = (int)floor(u0); u < (int)ceil(u0 + sx); u++) {
					if (u < 0 || v < 0 || u >= iw || v >= ih)
						continue;
					const uint8_t *p = img + ((size_t)v * iw + u) * 4;
					r += p[0], g += p[1], b += p[2], n += 1;
				}
			if (!n)
				continue;
			/* rounded corners */
			double qx = fabs(pxx + 0.5 - (x + w / 2)) - (w / 2 - radius), qy = fabs(py + 0.5 - (y + h / 2)) - (h / 2 - radius);
			double d = hypot(fmax(qx, 0), fmax(qy, 0)) + fmin(fmax(qx, qy), 0) - radius;
			rgb c = { (float)(r / n / 255), (float)(g / n / 255), (float)(b / n / 255) };
			blend(pxx, py, c, clamp01(0.5 - d));
		}
}

/* ---- the sheet ----------------------------------------------------------------------------------------------------- */

static const char *face_label[MP_FONT_COUNT] = { "MP_FONT_REGULAR", "MP_FONT_LIGHT", "MP_FONT_BOLD", "MP_FONT_MONO" };
static const char *icon_name[MP_ICON_ALL_COUNT] = {
	"USB", "HDD", "FOLDER", "FILE_VIDEO", "FILE_AUDIO", "FILE_OTHER", "SETTINGS", "INFO", "PLAY", "PAUSE", "BACK",
	"FORWARD", "REWIND", "SOUND_ON", "SOUND_OFF", "CHECK", "WARNING", "HOME", "CHIP",
	"GALLERY", "MUSIC", "PICTURE", "SHUFFLE", "REPEAT", "REPEAT_ONE", "PREV", "NEXT" };

/* an icon's cell (mp_assets.h's or mp_icons_more.h's) */
static void icon_cell(int id, int *x, int *y)
{
	if (id < MP_ICON_COUNT) {
		*x = mp_icons.pos[id].x;
		*y = mp_icons.pos[id].y;
	} else {
		*x = mp_icons_more[id - MP_ICON_COUNT].x;
		*y = mp_icons_more[id - MP_ICON_COUNT].y;
	}
}

#define MARGIN 64
#define SHEET_W 2000

static const int sizes[8] = { 16, 20, 24, 32, 40, 56, 72, 120 };

static const char *sample_for(int font, int size)
{
	if (font == MP_FONT_MONO) {
		if (size <= 24)
			return "VP9 2560x1440 59.94 fps  dec 61.2 fps  drop 0  A/V +12 ms  SPE 6/6  ▶ ◀ ←→↑↓ € © ±½ 0O 1lI";
		if (size <= 40)
			return "00:42:17 / 01:58:03  ▶  4K60  +12 ms  → 96 %";
		if (size <= 72)
			return "01:58:03 → 4K60";
		return "0123 4K";
	}
	if (size <= 24)
		return "Wiedergabe · Einstellungen · Überspringen — Größe 4,7 GB → “Zurück” ← ↑ ↓ ▶ ◀ • “Ölçü” ÀÉÎÕÜ äöüß Łódź "
		       "Čeština Ťažký ďalej ľúbiť Đorđe Ħamrun ĳsje Ŋoavi ſ € © 0123456789";
	if (size <= 40)
		return "Wiedergabe → Einstellungen · Über “Ölçü” AVAWAY Tý Łódź Šđ €";
	if (size <= 72)
		return "Media Player · Größe Ŧ ĦŊ";
	return "TEE Media Ägé";
}

int main(int argc, char **argv)
{
	if (argc != 4)
		die("usage: mkpreview <ICON0.PNG> <PIC1.PNG> <out.png>");
	C_TEXT = hex(0xF4F7FB), C_SECOND = hex(0xA9B4C8), C_MUTED = hex(0x6B7790), C_TEAL = hex(0x2DD4BF);
	C_VIOLET = hex(0x7C6CFF), C_SURFACE = hex(0x151E33);
	int iw0, ih0, iw1, ih1;
	uint8_t *icon0 = png_read_rgba(argv[1], &iw0, &ih0), *pic1 = png_read_rgba(argv[2], &iw1, &ih1);
	if (!icon0 || !pic1)
		die("cannot read the app images");

	/* the height: header, the faces (sizes + every glyph), icons, images, sounds */
	int face_h[MP_FONT_COUNT], glyph_rows[MP_FONT_COUNT];
	const int gcell = 54, gcols = (SHEET_W - 2 * MARGIN - 80) / gcell;
	int use_h = 600;
	int total = 200 + use_h + 48;
	for (int f = 0; f < MP_FONT_COUNT; f++) {
		int h = 110;
		for (int i = 0; i < 8; i++)
			h += (int)(sizes[i] * 1.32) + 10;
		glyph_rows[f] = (mp_fonts[f]->nglyphs + gcols - 1) / gcols;
		h += 30 + glyph_rows[f] * (gcell + 6) + 40;
		face_h[f] = h;
		total += h + 48;
	}
	const int icon_row_h = 96 + 30 + 48 + 34 + 96 + 40;
	int icons_h = 110 + 2 * icon_row_h + 20;
	int images_h = 110 + 360 + 60;
	int sounds_h = 110 + MP_SND_COUNT * 150 + 30;
	total += icons_h + 48 + images_h + 48 + sounds_h + 48;
	W = SHEET_W;
	H = total;
	px = xcalloc((size_t)W * H, sizeof(rgb));

	/* the canvas: the design's background gradient and two glows */
	rgb top = hex(0x070B14), bot = hex(0x0E1526);
	for (int y = 0; y < H; y++) {
		double t = (double)y / H;
		rgb c = { (float)(top.r + (bot.r - top.r) * t), (float)(top.g + (bot.g - top.g) * t),
		          (float)(top.b + (bot.b - top.b) * t) };
		for (int x = 0; x < W; x++)
			px[(size_t)y * W + x] = c;
	}
	rrect(W - 700, -500, 1400, 1400, 700, 800, C_TEAL, 0.18);
	rrect(-600, H * 0.45, 1300, 1300, 650, 800, C_VIOLET, 0.16);

	double y = 70;
	text(MP_FONT_LIGHT, 72, 0, MARGIN, y + 62, C_TEXT, 1, "TEE Media Player PS3");
	text(MP_FONT_REGULAR, 26, 0, MARGIN + 4, y + 108, C_SECOND, 1,
	     "Assets preview \xC2\xB7 fonts, icons, sounds, app images \xC2\xB7 made by player/assets/tools, drawn from the "
	     "generated data as the player draws it");
	y = 200;

	char buf[512];
	/* in use: the assets at the design system's sizes, the way the screens use them */
	card(MARGIN, y, W - 2 * MARGIN, use_h);
	{
		double x0 = MARGIN + 40, yy = y + 58;
		text(MP_FONT_REGULAR, 36, 0, x0, yy, C_TEXT, 1, "In use");
		text(MP_FONT_MONO, 20, 0, x0, yy + 36, C_MUTED, 1,
		     "title 56 Light \xC2\xB7 heading 40 \xC2\xB7 body 32 \xC2\xB7 caption 26 \xC2\xB7 badge 22 Bold +1.5 \xC2\xB7 "
		     "numbers Source Code Pro 24 \xC2\xB7 icons 96 / 48");
		double top = yy + 86;
		text(MP_FONT_LIGHT, 56, 0, x0, top + 46, C_TEXT, 1, "Medien");
		top += 84;
		/* two home cards: the first focused (scale 1.06, accent outline and glow) */
		double cw = 290, ch = 280, cx = x0 + 10, gap = 40;
		{
			double sw = cw * 1.06, sh = ch * 1.06, sx = cx - (sw - cw) / 2, sy = top - (sh - ch) / 2;
			rrect(sx, sy + 16, sw, sh, 28, 48, hex(0x000000), 0.45);
			rrect_accent(sx - 6, sy - 6, sw + 12, sh + 12, 34, 0, 24, 0.5);
			rrect(sx, sy, sw, sh, 28, 0, hex(0x1B2640), 1);
			rrect_accent(sx, sy, sw, sh, 28, 4, 0, 1);
			icon(MP_ICON_USB, sx + 26, sy + 26, 96 * 1.06, C_TEXT, 1);
			text(MP_FONT_REGULAR, 40 * 1.06, 0, sx + 32, sy + sh - 78, C_TEXT, 1, "USB 1");
			text(MP_FONT_REGULAR, 26 * 1.06, 0, sx + 32, sy + sh - 36, C_SECOND, 1, "12,4 GB frei");
		}
		{
			double sx = cx + cw + gap, sy = top;
			rrect(sx, sy + 16, cw, ch, 28, 48, hex(0x000000), 0.45);
			rrect(sx, sy, cw, ch, 28, 0, C_SURFACE, 0.78);
			rrect_stroke(sx, sy, cw, ch, 28, 2, hex(0xFFFFFF), 0.06);
			icon(MP_ICON_HDD, sx + 26, sy + 26, 96, C_SECOND, 1);
			text(MP_FONT_REGULAR, 40, 0, sx + 32, sy + ch - 74, C_SECOND, 1, "Festplatte");
			text(MP_FONT_REGULAR, 26, 0, sx + 32, sy + ch - 34, C_MUTED, 1, "231 GB frei");
		}
		/* a list: the focused row tinted, with the 6-unit accent bar */
		double lx = cx + 2 * cw + gap + 70, lw = 660;
		{
			double ry = top;
			rrect_accent(lx, ry, lw, 88, 20, 0, 0, 0.16);
			rrect_accent(lx, ry + 14, 6, 60, 3, 0, 0, 1);
			icon(MP_ICON_FILE_VIDEO, lx + 26, ry + 20, 48, C_TEXT, 1);
			text(MP_FONT_REGULAR, 32, 0, lx + 92, ry + 56, C_TEXT, 1, "Elden Ring 1440p60.webm");
			double tw = text_width(MP_FONT_REGULAR, 26, 0, "1,2 GB");
			text(MP_FONT_REGULAR, 26, 0, lx + lw - 28 - tw, ry + 54, C_SECOND, 1, "1,2 GB");
			ry += 96;
			icon(MP_ICON_FOLDER, lx + 26, ry + 20, 48, C_SECOND, 1);
			text(MP_FONT_REGULAR, 32, 0, lx + 92, ry + 56, C_SECOND, 1, "Filme");
			tw = text_width(MP_FONT_REGULAR, 26, 0, "24 Dateien");
			text(MP_FONT_REGULAR, 26, 0, lx + lw - 28 - tw, ry + 54, C_MUTED, 1, "24 Dateien");
			ry += 96;
			icon(MP_ICON_FILE_AUDIO, lx + 26, ry + 20, 48, C_SECOND, 1);
			text(MP_FONT_REGULAR, 32, 0, lx + 92, ry + 56, C_SECOND, 1, "Konzert (Opus).mkv");
			tw = text_width(MP_FONT_REGULAR, 26, 0, "48 min");
			text(MP_FONT_REGULAR, 26, 0, lx + lw - 28 - tw, ry + 54, C_MUTED, 1, "48 min");
		}
		/* chips, the statistics overlay's numbers, a toast */
		{
			double rx = lx + lw + 50, ry = top;
			const char *chips[4] = { "VP9", "2560 \xC3\x97 1440", "60 FPS", "OPUS" };
			double chx = rx;
			for (int i = 0; i < 4; i++) {
				double tw = text_width(MP_FONT_BOLD, 22, 1.5, chips[i]);
				if (chx + tw + 36 > W - MARGIN - 30) {
					chx = rx;
					ry += 52;
				}
				rrect(chx, ry, tw + 36, 42, 21, 0, hex(0xFFFFFF), 0.08);
				text(MP_FONT_BOLD, 22, 1.5, chx + 18, ry + 29, C_TEXT, 1, chips[i]);
				chx += tw + 36 + 12;
			}
			ry += 66;
			rrect(rx, ry, W - MARGIN - 40 - rx, 112, 16, 0, hex(0x000000), 0.35);
			text(MP_FONT_MONO, 24, 0, rx + 20, ry + 38, C_TEXT, 1, "dec  61.2 fps  drop 0");
			text(MP_FONT_MONO, 24, 0, rx + 20, ry + 74, C_SECOND, 1, "A/V +12 ms  SPE 6/6");
			ry += 132;
			rrect(rx, ry, W - MARGIN - 40 - rx, 64, 20, 0, hex(0x151E33), 0.95);
			icon(MP_ICON_WARNING, rx + 12, ry + 8, 48, hex(0xFBBF24), 1);
			text(MP_FONT_REGULAR, 26, 0, rx + 70, ry + 42, C_TEXT, 1, "AV1 noch nicht");
		}
		y += use_h + 48;
	}
	for (int f = 0; f < MP_FONT_COUNT; f++) {
		const mp_font_data *fd = mp_fonts[f];
		card(MARGIN, y, W - 2 * MARGIN, face_h[f]);
		double x0 = MARGIN + 40, yy = y + 58;
		text(MP_FONT_REGULAR, 36, 0, x0, yy, C_TEXT, 1, fd->name);
		snprintf(buf, sizeof buf, "%s \xC2\xB7 base %d px \xC2\xB7 spread %d \xC2\xB7 atlas %d \xC3\x97 %d \xC2\xB7 "
		         "%d glyphs \xC2\xB7 %d kerning pairs \xC2\xB7 ascent %d descent %d gap %d",
		         face_label[f], fd->base_size, fd->spread, fd->atlas_w, fd->atlas_h, fd->nglyphs, fd->nkern,
		         fd->ascent, fd->descent, fd->line_gap);
		text(MP_FONT_MONO, 20, 0, x0, yy + 36, C_MUTED, 1, buf);
		yy += 70;
		for (int i = 0; i < 8; i++) {
			int s = sizes[i];
			yy += s * 1.32 + 10;
			snprintf(buf, sizeof buf, "%d", s);
			text(MP_FONT_MONO, 18, 0, x0, yy - s * 0.18, C_MUTED, 1, buf);
			/* clip to the card */
			const char *str = sample_for(f, s);
			double tx = x0 + 70;
			const char *p = str;
			uint32_t prev = 0;
			double sc = (double)s / fd->base_size;
			while (*p) {
				uint32_t cp = utf8_next(&p);
				const mp_glyph *g = glyph(fd, cp);
				if (prev)
					tx += kern(fd, prev, cp) / 64.0 * sc;
				if (tx + g->advance / 64.0 * sc > W - MARGIN - 40)
					break;
				if (g->w && g->h)
					sdf_quad(fd->atlas, fd->atlas_w, g->x, g->y, g->w, g->h, fd->spread, tx + g->left * sc,
					         yy - g->top * sc, sc, C_TEXT, 1);
				tx += g->advance / 64.0 * sc;
				prev = cp;
			}
		}
		/* every glyph of the face */
		yy += 30;
		text(MP_FONT_MONO, 18, 0, x0, yy + 4, C_MUTED, 1, "every glyph at 36 px:");
		yy += 14;
		for (int i = 0; i < fd->nglyphs; i++) {
			const mp_glyph *g = &fd->glyphs[i];
			int col = i % gcols, row = i / gcols;
			double cx = x0 + col * gcell, cy = yy + row * (gcell + 6);
			rrect(cx + 2, cy + 2, gcell - 4, gcell + 2, 6, 0, hex(0xFFFFFF), 0.035);
			double sc = 36.0 / fd->base_size;
			double gx = cx + gcell / 2.0 - g->advance / 64.0 * sc / 2, base = cy + gcell * 0.72;
			if (g->w && g->h)
				sdf_quad(fd->atlas, fd->atlas_w, g->x, g->y, g->w, g->h, fd->spread, gx + g->left * sc,
				         base - g->top * sc, sc, C_TEXT, 1);
		}
		y += face_h[f] + 48;
	}

	/* icons */
	card(MARGIN, y, W - 2 * MARGIN, icons_h);
	{
		double x0 = MARGIN + 40, yy = y + 58;
		snprintf(buf, sizeof buf, "atlas %d \xC3\x97 %d \xC2\xB7 cell %d \xC2\xB7 spread %d \xC2\xB7 at 96 and 48 px, "
		         "white and accent", mp_icons.atlas_w, mp_icons.atlas_h, mp_icons.cell, mp_icons.spread);
		text(MP_FONT_REGULAR, 36, 0, x0, yy, C_TEXT, 1, "Icons");
		text(MP_FONT_MONO, 20, 0, x0, yy + 36, C_MUTED, 1, buf);
		yy += 70;
		double step = (W - 2 * MARGIN - 80) / (double)MP_ICON_COUNT;
		for (int i = 0; i < MP_ICON_ALL_COUNT; i++) {
			const int row = i < MP_ICON_COUNT ? 0 : 1, col = row ? i - MP_ICON_COUNT : i;
			double cx = x0 + col * step, ry = yy + row * icon_row_h;
			double sc96 = 96.0 / mp_icons.cell, sc48 = 48.0 / mp_icons.cell;
			int ix, iy;
			icon_cell(i, &ix, &iy);
			sdf_quad(mp_icons.atlas, mp_icons.atlas_w, ix, iy, mp_icons.cell, mp_icons.cell, mp_icons.spread, cx, ry,
			         sc96, C_TEXT, 1);
			double tw = text_width(MP_FONT_MONO, 12, 0, icon_name[i]);
			text(MP_FONT_MONO, 12, 0, cx + 48 - tw / 2, ry + 96 + 22, C_MUTED, 1, icon_name[i]);
			sdf_quad(mp_icons.atlas, mp_icons.atlas_w, ix, iy, mp_icons.cell, mp_icons.cell, mp_icons.spread, cx + 24,
			         ry + 96 + 34, sc48, C_TEXT, 1);
			rgb ac = i % 2 ? C_VIOLET : C_TEAL;
			sdf_quad(mp_icons.atlas, mp_icons.atlas_w, ix, iy, mp_icons.cell, mp_icons.cell, mp_icons.spread, cx,
			         ry + 96 + 34 + 48 + 34, sc96, ac, 1);
		}
		y += icons_h + 48;
	}

	/* app images */
	card(MARGIN, y, W - 2 * MARGIN, images_h);
	{
		double x0 = MARGIN + 40, yy = y + 58;
		text(MP_FONT_REGULAR, 36, 0, x0, yy, C_TEXT, 1, "App images");
		snprintf(buf, sizeof buf, "ICON0.PNG %d \xC3\x97 %d (1:1) \xC2\xB7 PIC1.PNG %d \xC3\x97 %d (1:3)", iw0, ih0,
		         iw1, ih1);
		text(MP_FONT_MONO, 20, 0, x0, yy + 36, C_MUTED, 1, buf);
		yy += 74;
		picture(icon0, iw0, ih0, x0, yy, iw0, ih0, 0);
		picture(pic1, iw1, ih1, x0 + iw0 + 60, yy, iw1 / 3.0, ih1 / 3.0, 12);
		picture(icon0, iw0, ih0, x0 + iw0 + 60 + iw1 / 3.0 + 60, yy, iw0 * 0.5, ih0 * 0.5, 0);
		text(MP_FONT_MONO, 14, 0, x0 + iw0 + 60 + iw1 / 3.0 + 60, yy + ih0 * 0.5 + 24, C_MUTED, 1, "ICON0 at 50 %");
		y += images_h + 48;
	}

	/* sounds */
	card(MARGIN, y, W - 2 * MARGIN, sounds_h);
	{
		double x0 = MARGIN + 40, yy = y + 58;
		text(MP_FONT_REGULAR, 36, 0, x0, yy, C_TEXT, 1, "UI sounds");
		text(MP_FONT_MONO, 20, 0, x0, yy + 36, C_MUTED, 1,
		     "48 kHz stereo \xC2\xB7 left teal, right violet, peak envelope white \xC2\xB7 time axis 0 .. the sound's "
		     "length");
		yy += 70;
		for (int s = 0; s < MP_SND_COUNT; s++) {
			const mp_sound_data *sd = &mp_sounds[s];
			int peak = 0;
			for (int i = 0; i < sd->frames * 2; i++)
				if (abs(sd->pcm[i]) > peak)
					peak = abs(sd->pcm[i]);
			double ms = sd->frames * 1000.0 / 48000.0;
			double pdb = peak ? 20 * log10(peak / 32767.0) : -120;
			text(MP_FONT_REGULAR, 26, 0, x0, yy + 50, C_TEXT, 1, sd->name);
			snprintf(buf, sizeof buf, "%.0f ms", ms);
			text(MP_FONT_MONO, 18, 0, x0, yy + 80, C_SECOND, 1, buf);
			snprintf(buf, sizeof buf, "peak %.1f dBFS", pdb);
			text(MP_FONT_MONO, 18, 0, x0, yy + 104, C_SECOND, 1, buf);
			snprintf(buf, sizeof buf, "first %d/%d last %d/%d", sd->pcm[0], sd->pcm[1], sd->pcm[sd->frames * 2 - 2],
			         sd->pcm[sd->frames * 2 - 1]);
			text(MP_FONT_MONO, 14, 0, x0, yy + 126, C_MUTED, 1, buf);
			double wx = x0 + 300, ww = W - 2 * MARGIN - 80 - 300, wh = 130, mid = yy + 8 + wh / 2;
			rrect(wx, yy + 8, ww, wh, 12, 0, hex(0x000000), 0.25);
			for (int i = 0; i < (int)ww; i++)
				blend((int)(wx + i), (int)mid, C_MUTED, 0.35);
			int cols = (int)ww;
			/* the peak envelope: the largest |sample| of either channel within 1 ms of each frame */
			double *fenv = xcalloc((size_t)sd->frames, sizeof(double)), *env = xcalloc((size_t)cols, sizeof(double));
			for (int i = 0; i < sd->frames; i++) {
				double m = 0;
				for (int k = i - 48; k <= i + 48; k++)
					if (k >= 0 && k < sd->frames)
						m = fmax(m, fmax(abs(sd->pcm[k * 2]), abs(sd->pcm[k * 2 + 1])) / 32767.0);
				fenv[i] = m;
			}
			for (int c = 0; c < cols; c++) {
				int a = (int)((long)c * sd->frames / cols), b = (int)((long)(c + 1) * sd->frames / cols);
				if (b <= a)
					b = a + 1;
				for (int i = a; i < b && i < sd->frames; i++)
					env[c] = fmax(env[c], fenv[i]);
				for (int ch = 0; ch < 2; ch++) {
					int mn = 0, mx = 0;
					for (int i = a; i < b && i < sd->frames; i++) {
						int v = sd->pcm[i * 2 + ch];
						if (v < mn)
							mn = v;
						if (v > mx)
							mx = v;
					}
					double ya = mid - mx / 32767.0 * (wh / 2 - 6), yb = mid - mn / 32767.0 * (wh / 2 - 6);
					for (int py = (int)floor(ya); py <= (int)ceil(yb); py++)
						blend((int)(wx + c), py, ch ? C_VIOLET : C_TEAL, 0.5);
				}
			}
			/* the envelope as a line above and below the axis */
			double prev_hi = mid, prev_lo = mid;
			for (int c = 0; c < cols; c++) {
				double hi = mid - env[c] * (wh / 2 - 6), lo = mid + env[c] * (wh / 2 - 6);
				for (int pass = 0; pass < 2; pass++) {
					double ya = pass ? prev_lo : prev_hi, yb = pass ? lo : hi;
					if (ya > yb) {
						double t = ya;
						ya = yb, yb = t;
					}
					for (int py = (int)floor(ya); py <= (int)ceil(yb); py++)
						blend((int)(wx + c), py, C_TEXT, 0.85);
				}
				prev_hi = hi, prev_lo = lo;
			}
			free(fenv);
			free(env);
			/* ticks: every 10 ms (short sounds) or 100 ms */
			double tick = ms > 500 ? 100 : 10;
			for (double t = 0; t <= ms + 0.01; t += tick) {
				double tx = wx + t / ms * (ww - 1);
				for (int py = (int)(yy + 8 + wh); py < (int)(yy + 8 + wh + 8); py++)
					blend((int)tx, py, C_MUTED, 0.8);
			}
			yy += 150;
		}
	}

	uint8_t *out = xmalloc((size_t)W * H * 3);
	for (size_t i = 0; i < (size_t)W * H; i++) {
		out[i * 3 + 0] = (uint8_t)lround(clamp01(px[i].r) * 255);
		out[i * 3 + 1] = (uint8_t)lround(clamp01(px[i].g) * 255);
		out[i * 3 + 2] = (uint8_t)lround(clamp01(px[i].b) * 255);
	}
	png_write(argv[3], out, W, H, 3);
	printf("preview.png %d x %d\n", W, H);
	free(out);
	free(px);
	free(icon0);
	free(pic1);
	return 0;
}
