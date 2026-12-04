/* ui_gfx.c - TEE Media Player PS3: the UI's drawing layer over mp_render.h / mp_font.h.

   Every function takes canvas units and adds the offset of the screen being drawn (ui_f.tx / ty: the slide of a
   screen change), so that a screen draws in its own coordinates and the navigation moves it as a whole.

   Textures made at the start (ui_gfx_init): the icon atlas of mp_assets.h; the UI's own glyphs - the pad's symbols
   (cross, circle, triangle, square) and chevrons - as a signed-distance atlas computed here from their geometry (the
   same format as the icons: 128 = the edge, spread 8 texels, so they stay sharp at any size and take any colour); and
   the accent gradient teal -> violet as a 256 x 2 RGBA strip, which mp_r_image stretches into a smooth horizontal
   gradient in one quad (the renderer's own gradients run top to bottom). */
#include <math.h>
#include <string.h>

#include "ui.h"

ui_frame_t ui_f;

const ui_type ui_types[UI_TY_COUNT] = {
	{ MP_FONT_LIGHT, 72.0f, 0.0f },       /* display */
	{ MP_FONT_LIGHT, 56.0f, 0.0f },       /* title */
	{ MP_FONT_REGULAR, 40.0f, 0.0f },     /* heading */
	{ MP_FONT_REGULAR, 32.0f, 0.0f },     /* body */
	{ MP_FONT_REGULAR, 26.0f, 0.0f },     /* caption */
	{ MP_FONT_BOLD, 22.0f, 1.5f },        /* badge */
	{ MP_FONT_MONO, 24.0f, 0.0f },        /* numbers */
	{ MP_FONT_MONO, 20.0f, 0.0f },        /* the statistics panel */
};

static struct {
	mp_tex *icons, *glyphs, *accent, *glow;
	float cap[MP_FONT_COUNT];             /* the capitals' height an em */
	int64_t last;
} G;

#define GCELL   64                        /* the glyph atlas: cells of 64 texels, spread 8 */
#define GSPREAD 8.0f
#define ACC_W   256
#define GLOW_N  256                       /* the glow's texture: a soft disc to its edges */

/* ---- colours ----------------------------------------------------------------------------------------------------- */
uint32_t ui_alpha(uint32_t c, float a)
{
	const float v = (float)(c & 255u) * ui_clampf(a, 0.0f, 1.0f);

	return (c & 0xFFFFFF00u) | (uint32_t)(v + 0.5f);
}

uint32_t ui_mix(uint32_t a, uint32_t b, float t)
{
	uint32_t out = 0;
	int s;

	t = ui_clampf(t, 0.0f, 1.0f);
	for (s = 24; s >= 0; s -= 8) {
		const float x = (float)(a >> s & 255u), y = (float)(b >> s & 255u);

		out |= (uint32_t)(x + (y - x) * t + 0.5f) << s;
	}
	return out;
}

uint32_t ui_accent_at(float t)
{
	return ui_mix(UI_TEAL, UI_VIOLET, t);
}

static mp_rect R(float x, float y, float w, float h);

/* ---- the glyph atlas ------------------------------------------------------------------------------------------- */
static float seg_dist(float px, float py, float ax, float ay, float bx, float by)
{
	const float pax = px - ax, pay = py - ay, bax = bx - ax, bay = by - ay;
	const float h = ui_clampf((pax * bax + pay * bay) / (bax * bax + bay * bay), 0.0f, 1.0f);
	const float dx = pax - bax * h, dy = pay - bay * h;

	return sqrtf(dx * dx + dy * dy);
}

static float tri_dist(float px, float py, const float *v)   /* signed, exact (Inigo Quilez's formula) */
{
	const float e0x = v[2] - v[0], e0y = v[3] - v[1], e1x = v[4] - v[2], e1y = v[5] - v[3];
	const float e2x = v[0] - v[4], e2y = v[1] - v[5];
	const float v0x = px - v[0], v0y = py - v[1], v1x = px - v[2], v1y = py - v[3], v2x = px - v[4], v2y = py - v[5];
	const float h0 = ui_clampf((v0x * e0x + v0y * e0y) / (e0x * e0x + e0y * e0y), 0.0f, 1.0f);
	const float h1 = ui_clampf((v1x * e1x + v1y * e1y) / (e1x * e1x + e1y * e1y), 0.0f, 1.0f);
	const float h2 = ui_clampf((v2x * e2x + v2y * e2y) / (e2x * e2x + e2y * e2y), 0.0f, 1.0f);
	const float q0x = v0x - e0x * h0, q0y = v0y - e0y * h0, q1x = v1x - e1x * h1, q1y = v1y - e1y * h1;
	const float q2x = v2x - e2x * h2, q2y = v2y - e2y * h2;
	const float s = e0x * e2y - e0y * e2x > 0.0f ? 1.0f : -1.0f;
	float dd = q0x * q0x + q0y * q0y, sg = s * (v0x * e0y - v0y * e0x), t;

	t = q1x * q1x + q1y * q1y;
	if (t < dd)
		dd = t;
	t = s * (v1x * e1y - v1y * e1x);
	if (t < sg)
		sg = t;
	t = q2x * q2x + q2y * q2y;
	if (t < dd)
		dd = t;
	t = s * (v2x * e2y - v2y * e2x);
	if (t < sg)
		sg = t;
	return sg > 0.0f ? -sqrtf(dd) : sqrtf(dd);
}

/* the signed distance (texels, < 0 inside) of glyph g at (x, y) of its 64-texel cell */
static float glyph_dist(int g, float x, float y)
{
	const float lw = 2.6f;                /* half the line width of the pad's symbols */
	const float cx = 32.0f, cy = 32.0f;

	switch (g) {
	case UI_G_CROSS: {
		const float a = seg_dist(x, y, 20.5f, 20.5f, 43.5f, 43.5f), b = seg_dist(x, y, 43.5f, 20.5f, 20.5f, 43.5f);

		return (a < b ? a : b) - lw;
	}
	case UI_G_CIRCLE: {
		const float r = sqrtf((x - cx) * (x - cx) + (y - cy) * (y - cy));

		return fabsf(r - 13.5f) - lw;
	}
	case UI_G_TRIANGLE: {
		static const float v[6] = { 32.0f, 17.0f, 46.0f, 41.5f, 18.0f, 41.5f };

		return fabsf(tri_dist(x, y, v) + 0.0f) - lw;
	}
	case UI_G_SQUARE: {
		const float qx = fabsf(x - cx) - 11.0f, qy = fabsf(y - cy) - 11.0f, rr = 1.5f;
		const float mx = qx + rr > 0.0f ? qx + rr : 0.0f, my = qy + rr > 0.0f ? qy + rr : 0.0f;
		const float in = (qx + rr > qy + rr ? qx + rr : qy + rr) < 0.0f ? (qx > qy ? qx : qy) + rr : 0.0f;
		const float d = sqrtf(mx * mx + my * my) + in - rr;

		return fabsf(d) - lw;
	}
	default: {
		/* chevrons: two arms meeting at a point; drawn pointing right, turned for the others */
		float u = x, v = y, a, b;

		if (g == UI_G_CHEV_L)
			u = 64.0f - x;
		else if (g == UI_G_CHEV_D) {
			u = y;
			v = x;
		} else if (g == UI_G_CHEV_U) {
			u = 64.0f - y;
			v = x;
		}
		a = seg_dist(u, v, 25.0f, 16.0f, 39.0f, 32.0f);
		b = seg_dist(u, v, 39.0f, 32.0f, 25.0f, 48.0f);
		return (a < b ? a : b) - 3.2f;
	}
	}
}

static mp_tex *make_glyphs(void)
{
	static uint8_t px[UI_G_COUNT * GCELL * GCELL];
	const int w = UI_G_COUNT * GCELL;
	int g, x, y;

	for (g = 0; g < UI_G_COUNT; g++)
		for (y = 0; y < GCELL; y++)
			for (x = 0; x < GCELL; x++) {
				const float d = glyph_dist(g, (float)x + 0.5f, (float)y + 0.5f);
				const float v = 128.0f - d * (127.0f / GSPREAD);

				px[y * w + g * GCELL + x] = (uint8_t)ui_clampf(v + 0.5f, 0.0f, 255.0f);
			}
	return mp_tex_create(w, GCELL, MP_TEX_SDF8, px);
}

static mp_tex *make_accent(void)
{
	static uint8_t px[ACC_W * 2 * 4];
	int x, y;

	for (y = 0; y < 2; y++)
		for (x = 0; x < ACC_W; x++) {
			const uint32_t c = ui_accent_at((float)x / (float)(ACC_W - 1));
			uint8_t *p = &px[(y * ACC_W + x) * 4];

			p[0] = (uint8_t)(c >> 24);
			p[1] = (uint8_t)(c >> 16);
			p[2] = (uint8_t)(c >> 8);
			p[3] = 255;
		}
	return mp_tex_create(ACC_W, 2, MP_TEX_RGBA8, px);
}

/* the background's glow as an A8 texture: a disc of radius UI_GLOW_RADIUS whose edge falls off over UI_GLOW_SOFT (the
   renderer's own soft edge: smoothstep of 0.5 - d / soft), the texture spanning radius + soft / 2 each way. Drawn
   with mp_r_image it costs the RSX a texture read a pixel instead of the shape program's distance arithmetic - the
   two glows cover the whole screen. */
static mp_tex *make_glow(void)
{
	static uint8_t px[GLOW_N * GLOW_N];
	const float ext = UI_GLOW_RADIUS + UI_GLOW_SOFT * 0.5f, k = 2.0f * ext / (float)GLOW_N;
	int x, y;

	for (y = 0; y < GLOW_N; y++)
		for (x = 0; x < GLOW_N; x++) {
			const float dx = ((float)x + 0.5f) * k - ext, dy = ((float)y + 0.5f) * k - ext;
			const float d = sqrtf(dx * dx + dy * dy) - UI_GLOW_RADIUS;
			const float t = ui_clampf(0.5f - d / UI_GLOW_SOFT, 0.0f, 1.0f);

			px[y * GLOW_N + x] = (uint8_t)(t * t * (3.0f - 2.0f * t) * 255.0f + 0.5f);
		}
	return mp_tex_create(GLOW_N, GLOW_N, MP_TEX_A8, px);
}

void ui_glow(float cx, float cy, uint32_t c)
{
	const float ext = UI_GLOW_RADIUS + UI_GLOW_SOFT * 0.5f;

	if (G.glow)
		mp_r_image(R(cx - ext, cy - ext, 2.0f * ext, 2.0f * ext), G.glow, 0.0f, 0.0f, 1.0f, 1.0f, c);
	else
		ui_circle(cx, cy, UI_GLOW_RADIUS, UI_GLOW_SOFT, c);
}

static float cap_of(const mp_font_data *f)
{
	int i;

	if (!f || f->base_size <= 0)
		return 0.72f;
	for (i = 0; i < f->nglyphs; i++)
		if (f->glyphs[i].cp == 'H')
			return (float)(f->glyphs[i].top - f->spread) / (float)f->base_size;
	return 0.72f;
}

int ui_gfx_init(void)
{
	int i, rc = 0;

	memset(&G, 0, sizeof(G));
	for (i = 0; i < MP_FONT_COUNT; i++)
		G.cap[i] = cap_of(mp_fonts[i]);
	if (mp_icons.atlas && mp_icons.atlas_w > 0)
		G.icons = mp_tex_create(mp_icons.atlas_w, mp_icons.atlas_h, MP_TEX_SDF8, mp_icons.atlas);
	G.glyphs = make_glyphs();
	G.accent = make_accent();
	G.glow = make_glow();
	if (!G.icons || !G.glyphs || !G.accent) {
		mp_log("ui: textures missing (icons %s, glyphs %s, accent %s)", G.icons ? "ok" : "no",
		       G.glyphs ? "ok" : "no", G.accent ? "ok" : "no");
		rc = -1;
	}
	ui_gfx_frame(mp_time_us());
	return rc;
}

void ui_gfx_shutdown(void)
{
	mp_tex_free(G.icons);
	mp_tex_free(G.glyphs);
	mp_tex_free(G.accent);
	mp_tex_free(G.glow);
	G.icons = G.glyphs = G.accent = G.glow = NULL;
}

void ui_gfx_frame(int64_t now)
{
	int w = 0, h = 0;

	ui_f.dt = G.last ? ui_clampf((float)(now - G.last) * 1e-6f, 0.0f, 0.1f) : 0.0f;
	G.last = now;
	ui_f.now = now;
	mp_render_display_size(&w, &h);
	if (w <= 0 || h <= 0) {
		w = 1920;
		h = 1080;
	}
	ui_f.disp_w = w;
	ui_f.disp_h = h;
	ui_f.px = (float)w / UI_W < (float)h / UI_H ? (float)w / UI_W : (float)h / UI_H;
	ui_f.tx = ui_f.ty = 0.0f;
}

/* ---- shapes ------------------------------------------------------------------------------------------------------ */
static mp_rect R(float x, float y, float w, float h)
{
	mp_rect r;

	r.x = x + ui_f.tx;
	r.y = y + ui_f.ty;
	r.w = w;
	r.h = h;
	return r;
}

void ui_fill(float x, float y, float w, float h, float r, uint32_t c)
{
	mp_r_rect(R(x, y, w, h), r, c, c);
}

void ui_fill_v(float x, float y, float w, float h, float r, uint32_t top, uint32_t bottom)
{
	mp_r_rect(R(x, y, w, h), r, top, bottom);
}

void ui_soft(float x, float y, float w, float h, float r, float soft, uint32_t c)
{
	mp_r_rect_soft(R(x, y, w, h), r, soft, c);
}

void ui_stroke(float x, float y, float w, float h, float r, float stroke, uint32_t c)
{
	mp_r_rect_stroke(R(x, y, w, h), r, stroke, c);
}

void ui_circle(float cx, float cy, float r, float soft, uint32_t c)
{
	mp_r_circle(cx + ui_f.tx, cy + ui_f.ty, r, soft, c);
}

void ui_triangle(float x0, float y0, float x1, float y1, float x2, float y2, uint32_t c)
{
	mp_r_triangle(x0 + ui_f.tx, y0 + ui_f.ty, x1 + ui_f.tx, y1 + ui_f.ty, x2 + ui_f.tx, y2 + ui_f.ty, c);
}

void ui_accent_h(float x, float y, float w, float h, float u0, float u1, float alpha)
{
	const float k = (float)(ACC_W - 1) / (float)ACC_W, o = 0.5f / (float)ACC_W;

	if (!G.accent || !(w > 0.0f) || !(h > 0.0f))
		return;
	u0 = ui_clampf(u0, 0.0f, 1.0f);
	u1 = ui_clampf(u1, 0.0f, 1.0f);
	mp_r_image(R(x, y, w, h), G.accent, o + u0 * k, 0.25f, o + u1 * k, 0.75f, ui_alpha(0xFFFFFFFFu, alpha));
}

void ui_accent_pill(float x, float y, float w, float h, float u0, float u1, float alpha)
{
	const float r = h * 0.5f;
	float a, b;

	if (!(w > 0.0f) || !(h > 0.0f))
		return;
	if (w <= h) {                         /* too short for a middle: one circle of the start's colour */
		ui_fill(x, y, w, h, r, ui_alpha(ui_accent_at(u0), alpha));
		return;
	}
	/* the round ends in their colours, the middle as the gradient strip (overlapping the ends by half a unit) */
	a = u0 + (u1 - u0) * (r / w);
	b = u1 - (u1 - u0) * (r / w);
	ui_fill(x, y, h, h, r, ui_alpha(ui_accent_at(u0), alpha));
	ui_fill(x + w - h, y, h, h, r, ui_alpha(ui_accent_at(u1), alpha));
	ui_accent_h(x + r - 0.5f, y, w - 2.0f * r + 1.0f, h, a, b, alpha);
}

void ui_video(float x, float y, float w, float h, const mp_video_planes *p)
{
	if (p && w > 0.0f && h > 0.0f)
		mp_r_video(R(x, y, w, h), p);
}

void ui_image(const mp_tex *t, float x, float y, float w, float h, float u0, float v0, float u1, float v1, uint32_t tint)
{
	if (t && w > 0.0f && h > 0.0f)
		mp_r_image(R(x, y, w, h), t, u0, v0, u1, v1, tint);
}

void ui_clip_push(float x, float y, float w, float h)
{
	mp_r_push_clip(R(x, y, w, h));
}

void ui_clip_pop(void)
{
	mp_r_pop_clip();
}

void ui_alpha_push(float a)
{
	mp_r_push_opacity(a);
}

void ui_alpha_pop(void)
{
	mp_r_pop_opacity();
}

/* ---- text -------------------------------------------------------------------------------------------------------- */
static int glyphs_in(const char *s)       /* code points (the tracking is added after each) */
{
	int n = 0;

	for (; s && *s; s++)
		if (((unsigned char)*s & 0xC0u) != 0x80u && (unsigned char)*s >= 0x20u)
			n++;
	return n;
}

float ui_text_w_sized(int font, float size, float tracking, const char *s)
{
	if (!s || !*s)
		return 0.0f;
	return mp_text_width(font, size, s) + tracking * (float)glyphs_in(s);
}

float ui_text_w(int ty, const char *s)
{
	const ui_type *t = &ui_types[ty];

	return ui_text_w_sized(t->font, t->size, t->tracking, s);
}

float ui_text_sized(int font, float size, float tracking, float x, float baseline, uint32_t c, const char *s)
{
	if (!s || !*s || !(c & 255u))
		return x + ui_text_w_sized(font, size, tracking, s);
	if (tracking != 0.0f)
		return mp_text_draw_tracked(font, size, tracking, x + ui_f.tx, baseline + ui_f.ty, c, s) - ui_f.tx;
	return mp_text_draw(font, size, x + ui_f.tx, baseline + ui_f.ty, c, s) - ui_f.tx;
}

float ui_text(int ty, float x, float baseline, uint32_t c, const char *s)
{
	const ui_type *t = &ui_types[ty];

	return ui_text_sized(t->font, t->size, t->tracking, x, baseline, c, s);
}

float ui_cap(int font, float size)
{
	return font >= 0 && font < MP_FONT_COUNT ? G.cap[font] * size : 0.72f * size;
}

float ui_text_mid_sized(int font, float size, float tracking, float x, float cy, float maxw, int align, uint32_t c,
                        const char *s)
{
	const mp_font_data *f = font >= 0 && font < MP_FONT_COUNT ? mp_fonts[font] : NULL;
	const float base = cy + ui_cap(font, size) * 0.5f;
	float w;

	if (!s || !*s || !f)
		return 0.0f;
	w = ui_text_w_sized(font, size, tracking, s);
	if (maxw > 0.0f && w > maxw && tracking == 0.0f) {
		/* too long: the text layer cuts it with an ellipsis in a box whose line box puts the baseline at base */
		const float k = size / (float)f->base_size;
		mp_rect r;

		r.h = (float)(f->ascent + f->descent) * k;
		r.y = base - (float)f->ascent * k + ui_f.ty;
		r.w = maxw;
		r.x = (align == MP_ALIGN_CENTER ? x - maxw * 0.5f : align == MP_ALIGN_RIGHT ? x - maxw : x) + ui_f.tx;
		if (c & 255u)
			mp_text_draw_in(font, size, r, align, c, s);
		return maxw;
	}
	if (align == MP_ALIGN_CENTER)
		x -= w * 0.5f;
	else if (align == MP_ALIGN_RIGHT)
		x -= w;
	ui_text_sized(font, size, tracking, x, base, c, s);
	return w;
}

float ui_text_mid(int ty, float x, float cy, float maxw, int align, uint32_t c, const char *s)
{
	const ui_type *t = &ui_types[ty];

	return ui_text_mid_sized(t->font, t->size, t->tracking, x, cy, maxw, align, c, s);
}

/* the UTF-8 sequence length at s (1 for a stray byte) */
static int u8len(const char *s)
{
	const unsigned char c = (unsigned char)*s;
	int n = c < 0x80u ? 1 : c >= 0xF0u ? 4 : c >= 0xE0u ? 3 : c >= 0xC0u ? 2 : 1, i;

	for (i = 1; i < n; i++)
		if (((unsigned char)s[i] & 0xC0u) != 0x80u)
			return 1;
	return n;
}

/* the width of s[0 .. n) */
static float width_n(const ui_type *t, const char *s, int n, char *tmp, int tmplen)
{
	if (n >= tmplen)
		n = tmplen - 1;
	memcpy(tmp, s, (size_t)n);
	tmp[n] = 0;
	return ui_text_w_sized(t->font, t->size, t->tracking, tmp);
}

/* the longest start of s[0 .. n) of whole code points that fits maxw (at least one code point) */
static int fit_prefix(const ui_type *t, const char *s, int n, float maxw, char *tmp, int tmplen)
{
	int lo = u8len(s), hi = n;

	if (lo >= n)
		return n;
	while (lo < hi) {                     /* the answer lies in [lo, hi] */
		int mid = lo + (hi - lo + 1) / 2;

		while (mid > lo && ((unsigned char)s[mid] & 0xC0u) == 0x80u)
			mid--;                        /* (a code point's start) */
		if (mid <= lo) {
			int up = lo + u8len(s + lo);

			if (up > hi || width_n(t, s, up, tmp, tmplen) > maxw)
				break;
			lo = up;
			continue;
		}
		if (width_n(t, s, mid, tmp, tmplen) <= maxw)
			lo = mid;
		else
			hi = mid - 1;
	}
	return lo;
}

/* the line breaks of a text at a width: worked out once and kept (the same paragraphs are drawn every frame, and
   measuring them is most of their cost); 48 layouts, the least recently used goes */
#define WRAP_LINES 8
#define WRAP_CACHE 48
enum { WL_TEXT = 0, WL_REST, WL_EMPTY };  /* a line; the rest of the text cut with an ellipsis; an empty line */
typedef struct {
	uint32_t hash, used;
	int len, ty, maxlines, n;
	float maxw;
	uint16_t start[WRAP_LINES], count[WRAP_LINES];
	uint8_t kind[WRAP_LINES];
} wrap_t;

static wrap_t wrap_cache[WRAP_CACHE];
static uint32_t wrap_stamp;

static void wrap_layout(wrap_t *w, int ty, float maxw, int maxlines, const char *text)
{
	const ui_type *t = &ui_types[ty];
	const char *s = text;
	char tmp[512];

	w->n = 0;
	while (*s && w->n < maxlines) {
		int len = 0, next;

		while (*s == ' ')
			s++;
		if (!*s)
			break;
		if (*s == '\n') {                 /* an empty line */
			w->start[w->n] = (uint16_t)(s - text);
			w->count[w->n] = 0;
			w->kind[w->n++] = WL_EMPTY;
			s++;
			continue;
		}
		/* whole words while they fit; a word longer than a line is cut where it must */
		for (;;) {
			const char *e = s + len;
			int cand;

			while (*e == ' ')
				e++;
			while (*e && *e != ' ' && *e != '\n')
				e++;
			cand = (int)(e - s);
			if (cand >= (int)sizeof(tmp) - 1)
				cand = (int)sizeof(tmp) - 2;
			if (width_n(t, s, cand, tmp, (int)sizeof(tmp)) <= maxw) {
				len = cand;
				if (!*e || *e == '\n' || len >= (int)sizeof(tmp) - 2)
					break;
				continue;
			}
			if (len == 0)
				len = fit_prefix(t, s, cand, maxw, tmp, (int)sizeof(tmp));
			break;
		}
		if (len <= 0)
			break;
		next = len;
		while (s[next] == ' ')
			next++;
		w->start[w->n] = (uint16_t)(s - text);
		if (w->n + 1 == maxlines && s[next] && s[next] != '\n') {
			/* the last line allowed and text left: the rest, cut with an ellipsis when it is drawn */
			int k = 0;

			while (s[k] && s[k] != '\n' && k < (int)sizeof(tmp) - 1)
				k++;
			w->count[w->n] = (uint16_t)k;
			w->kind[w->n++] = WL_REST;
			break;
		}
		w->count[w->n] = (uint16_t)len;
		w->kind[w->n++] = WL_TEXT;
		s += next;
		if (*s == '\n')
			s++;
	}
}

static const wrap_t *wrap_get(int ty, float maxw, int maxlines, const char *s)
{
	const size_t n = strlen(s);
	uint32_t h = 2166136261u;
	wrap_t *w = &wrap_cache[0];
	size_t i;
	int k;

	for (i = 0; i < n; i++)
		h = (h ^ (unsigned char)s[i]) * 16777619u;
	if (maxlines > WRAP_LINES)
		maxlines = WRAP_LINES;
	for (k = 0; k < WRAP_CACHE; k++) {
		wrap_t *c = &wrap_cache[k];

		if (c->used && c->hash == h && c->len == (int)n && c->ty == ty && c->maxw == maxw && c->maxlines == maxlines) {
			c->used = ++wrap_stamp;
			return c;
		}
		if (c->used < w->used)
			w = c;
	}
	w->hash = h;
	w->len = (int)n;
	w->ty = ty;
	w->maxw = maxw;
	w->maxlines = maxlines;
	w->used = ++wrap_stamp;
	if (n < 65535)
		wrap_layout(w, ty, maxw, maxlines, s);
	else
		w->n = 0;
	return w;
}

int ui_text_wrap(int ty, float x, float baseline, float maxw, float lh, int maxlines, uint32_t c, const char *s,
                 int draw)
{
	const ui_type *t = &ui_types[ty];
	const wrap_t *w;
	char line[512];
	int i;

	if (!s || !*s || maxlines <= 0)
		return 0;
	w = wrap_get(ty, maxw, maxlines, s);
	for (i = 0; draw && i < w->n; i++, baseline += lh) {
		const int k = w->count[i] < (int)sizeof(line) ? w->count[i] : (int)sizeof(line) - 1;

		if (w->kind[i] == WL_EMPTY)
			continue;
		memcpy(line, s + w->start[i], (size_t)k);
		line[k] = 0;
		if (w->kind[i] == WL_REST)
			ui_text_mid(ty, x, baseline - ui_cap(t->font, t->size) * 0.5f, maxw, MP_ALIGN_LEFT, c, line);
		else
			ui_text(ty, x, baseline, c, line);
	}
	return w->n;
}

/* ---- icons and glyphs ------------------------------------------------------------------------------------------- */
void ui_icon(int id, float x, float y, float size, uint32_t c)
{
	const mp_icon_data *d = &mp_icons;
	mp_rect r;
	float u0, v0, u1, v1;

	int cx, cy;

	if (!G.icons || id < 0 || id >= MP_ICON_ALL_COUNT || !(size > 0.0f) || !(c & 255u))
		return;
	/* (V0.0.2's icons beyond mp_assets.h: their cells in the same atlas, mp_icons_more.h) */
	cx = id < MP_ICON_COUNT ? d->pos[id].x : mp_icons_more[id - MP_ICON_COUNT].x;
	cy = id < MP_ICON_COUNT ? d->pos[id].y : mp_icons_more[id - MP_ICON_COUNT].y;
	u0 = (float)cx / (float)d->atlas_w;
	v0 = (float)cy / (float)d->atlas_h;
	u1 = (float)(cx + d->cell) / (float)d->atlas_w;
	v1 = (float)(cy + d->cell) / (float)d->atlas_h;
	r = R(x, y, size, size);
	mp_r_sdf(r, G.icons, u0, v0, u1, v1, c, size / (float)d->cell * ui_f.px * (float)d->spread / 127.0f, 0.0f);
}

void ui_icon_mid(int id, float cx, float cy, float size, uint32_t c)
{
	ui_icon(id, cx - size * 0.5f, cy - size * 0.5f, size, c);
}

void ui_glyph(int g, float cx, float cy, float size, uint32_t c)
{
	const float w = (float)(UI_G_COUNT * GCELL);
	mp_rect r;

	if (!G.glyphs || g < 0 || g >= UI_G_COUNT || !(size > 0.0f) || !(c & 255u))
		return;
	r = R(cx - size * 0.5f, cy - size * 0.5f, size, size);
	mp_r_sdf(r, G.glyphs, (float)(g * GCELL) / w, 0.0f, (float)((g + 1) * GCELL) / w, 1.0f, c,
	         size / (float)GCELL * ui_f.px * GSPREAD / 127.0f, 0.0f);
}
