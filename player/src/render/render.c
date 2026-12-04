/* render.c - TEE Media Player PS3: the renderer's portable core (mp_render.h): the draw list.

   Every call becomes one or more quads (rinternal.h, rshade.h) in the backend's vertex memory: positions in display
   pixels (the canvas of 1920 x 1080 units scaled to the display), the attributes the fragment programs need, the
   colours premultiplied with the current opacity in. Consecutive quads that share a program, a texture, a picture
   and a clip form a batch; mp_r_end hands the list to the backend.

   Geometry: a shape's quad covers every pixel whose coverage can be above 0 (its rectangle grown by half the edge's
   width, out to whole pixels) and is clipped to the clip in whole pixels (a pixel belongs to a rectangle when its
   centre does). A large filled shape is split along whole pixels into its inside, where the coverage is exactly 1
   (drawn by the cheap FILL program), and four strips around it (SHAPE): every pixel is drawn once, by a program that
   computes the same value for it, so the split leaves no seam; a stroke's empty inside is not drawn at all.

   Nothing here allocates: the batches and pictures are static arrays, the vertices the backend's. */
#include <math.h>
#include <string.h>

#include "../core/mp_plat.h"
#include "rinternal.h"

#define STACK 16
#define SPLIT_MIN_AREA 4096                   /* pixels a shape's inside must have to be drawn apart */
#define INNER_MARGIN 0.25f                    /* display pixels between the inside and where the coverage drops */

static struct {
	int ok;
	int dw, dh;                           /* display pixels */
	double hz;
	float sx, sy, s;                      /* display pixels per canvas unit: x, y, and for lengths (radii, edges) */
	/* the frame being built */
	mp_rvtx *vtx;                         /* NULL outside mp_r_begin .. mp_r_end */
	int nquads, nbatches, nvideo, dropped;
	uint32_t clear;
	int64_t frame, t_begin;
	/* state */
	mp_rirect clip;                       /* the current clip (display pixels) */
	mp_rirect clip_stack[STACK];
	int clip_depth, clip_lost;            /* pushes stored / pushes beyond the stack (ignored, popped silently) */
	float op;
	float op_stack[STACK];
	int op_depth, op_lost;
	int sdf_warned;
	mp_rstats st;
} R;

static mp_rbatch batches[MP_RB_MAX_BATCHES];
static mp_video_planes pictures[MP_RB_MAX_VIDEO];
static mp_tex textures[MP_RB_MAX_TEX];

/* ---- life -------------------------------------------------------------------------------------------------------- */
int mp_render_init(void)
{
	int w = 0, h = 0;
	double hz = 0.0;

	if (R.ok)
		return 0;
	memset(&R, 0, sizeof(R));
	memset(textures, 0, sizeof(textures));
	if (mp_rb_init(&w, &h, &hz) != 0 || w <= 0 || h <= 0)
		return -1;
	R.dw = w;
	R.dh = h;
	R.hz = hz > 0.0 ? hz : 60000.0 / 1001.0;
	R.sx = (float)w / (float)MP_CANVAS_W;
	R.sy = (float)h / (float)MP_CANVAS_H;
	R.s = R.sx < R.sy ? R.sx : R.sy;
	R.op = 1.0f;
	R.clip.x1 = w;
	R.clip.y1 = h;
	R.ok = 1;
	return 0;
}

void mp_render_shutdown(void)
{
	int i;

	if (!R.ok)
		return;
	for (i = 0; i < MP_RB_MAX_TEX; i++)
		if (textures[i].state == 1)
			mp_rb_tex_free(textures[i].be);
	memset(textures, 0, sizeof(textures));
	mp_rb_shutdown();
	R.ok = 0;
	R.vtx = NULL;
}

void mp_render_display_size(int *w, int *h)
{
	if (w)
		*w = R.dw;
	if (h)
		*h = R.dh;
}

double mp_r_refresh_hz(void)
{
	return R.hz;
}

void mp_r_scale(float *sx, float *sy)
{
	if (sx)
		*sx = R.ok ? R.sx : 1.0f;
	if (sy)
		*sy = R.ok ? R.sy : 1.0f;
}

void mp_r_stats(mp_rstats *s)
{
	if (s)
		*s = R.st;
}

/* ---- a frame ----------------------------------------------------------------------------------------------------- */
void mp_r_begin(uint32_t clear_rgba)
{
	if (!R.ok)
		return;
	if (R.clip_depth || R.clip_lost || R.op_depth || R.op_lost)
		mp_log("render: frame %lld left %d clip(s) and %d opacity value(s) pushed - reset", (long long)R.frame - 1,
		       R.clip_depth + R.clip_lost, R.op_depth + R.op_lost);
	R.vtx = mp_rb_begin(R.frame);
	R.nquads = R.nbatches = R.nvideo = R.dropped = 0;
	R.clear = clear_rgba;
	R.clip.x0 = R.clip.y0 = 0;
	R.clip.x1 = R.dw;
	R.clip.y1 = R.dh;
	R.clip_depth = R.clip_lost = R.op_depth = R.op_lost = 0;
	R.op = 1.0f;
	R.t_begin = mp_time_us();
}

int64_t mp_r_end(void)
{
	mp_rframe f;
	int64_t t;

	if (!R.ok || !R.vtx)
		return mp_time_us();
	R.st.build_us = mp_time_us() - R.t_begin;
	f.vtx = R.vtx;
	f.nquads = R.nquads;
	f.batch = batches;
	f.nbatches = R.nbatches;
	f.video = pictures;
	f.nvideo = R.nvideo;
	f.clear = R.clear;
	f.frame = R.frame;
	t = mp_rb_end(&f);
	R.vtx = NULL;
	R.st.frames = ++R.frame;
	R.st.quads = R.nquads;
	R.st.batches = R.nbatches;
	R.st.dropped = R.dropped;
	R.st.dropped_total += R.dropped;
	if (R.dropped && (R.st.dropped_total == R.dropped || R.frame % 600 == 0))
		mp_log("render: the draw list was full - %d quads / pictures not drawn in frame %lld (%lld so far)", R.dropped,
		       (long long)R.frame - 1, (long long)R.st.dropped_total);
	return t;
}

/* ---- state ------------------------------------------------------------------------------------------------------- */
/* the first pixel whose centre is at or after v (display pixels); kept within +-1e6 (also NaN: no float -> int
   conversion out of range) */
static int first_pixel(float v)
{
	if (!(v > -1e6f))
		v = -1e6f;
	if (!(v < 1e6f))
		v = 1e6f;
	return (int)ceilf(v - 0.5f);
}

/* the pixels whose centres lie in r (canvas units) */
static mp_rirect to_pixels(mp_rect r)
{
	mp_rirect p;

	p.x0 = first_pixel(r.x * R.sx);
	p.y0 = first_pixel(r.y * R.sy);
	p.x1 = first_pixel((r.x + r.w) * R.sx);
	p.y1 = first_pixel((r.y + r.h) * R.sy);
	return p;
}

void mp_r_push_clip(mp_rect r)
{
	mp_rirect p;

	if (!R.ok)
		return;
	if (R.clip_depth >= STACK) {
		R.clip_lost++;
		return;
	}
	R.clip_stack[R.clip_depth++] = R.clip;
	if (!(r.w > 0.0f) || !(r.h > 0.0f)) {             /* (also NaN) */
		R.clip.x1 = R.clip.x0;
		R.clip.y1 = R.clip.y0;
		return;
	}
	p = to_pixels(r);
	if (p.x0 > R.clip.x0)
		R.clip.x0 = p.x0;
	if (p.y0 > R.clip.y0)
		R.clip.y0 = p.y0;
	if (p.x1 < R.clip.x1)
		R.clip.x1 = p.x1;
	if (p.y1 < R.clip.y1)
		R.clip.y1 = p.y1;
	if (R.clip.x1 < R.clip.x0)
		R.clip.x1 = R.clip.x0;
	if (R.clip.y1 < R.clip.y0)
		R.clip.y1 = R.clip.y0;
}

void mp_r_pop_clip(void)
{
	if (R.clip_lost) {
		R.clip_lost--;
		return;
	}
	if (R.clip_depth > 0)
		R.clip = R.clip_stack[--R.clip_depth];
}

void mp_r_push_opacity(float a)
{
	if (!R.ok)
		return;
	if (R.op_depth >= STACK) {
		R.op_lost++;
		return;
	}
	R.op_stack[R.op_depth++] = R.op;
	if (!(a > 0.0f))
		a = 0.0f;                                     /* (also NaN) */
	if (a > 1.0f)
		a = 1.0f;
	R.op *= a;
}

void mp_r_pop_opacity(void)
{
	if (R.op_lost) {
		R.op_lost--;
		return;
	}
	if (R.op_depth > 0)
		R.op = R.op_stack[--R.op_depth];
}

/* ---- the list ---------------------------------------------------------------------------------------------------- */
/* the next quad's 4 vertices in the batch of (prog, tex, picture); NULL when the list is full */
static mp_rvtx *quad(int prog, const mp_tex *tex, int video)
{
	mp_rbatch *b = R.nbatches ? &batches[R.nbatches - 1] : NULL;

	if (R.nquads >= MP_RB_MAX_QUADS) {
		R.dropped++;
		return NULL;
	}
	if (!b || b->prog != prog || b->tex != tex || b->video != video || b->clip.x0 != R.clip.x0 ||
	    b->clip.y0 != R.clip.y0 || b->clip.x1 != R.clip.x1 || b->clip.y1 != R.clip.y1) {
		if (R.nbatches >= MP_RB_MAX_BATCHES) {
			R.dropped++;
			return NULL;
		}
		b = &batches[R.nbatches++];
		b->prog = prog;
		b->tex = tex;
		b->video = video;
		b->clip = R.clip;
		b->first = R.nquads;
		b->count = 0;
	}
	b->count++;
	return &R.vtx[4 * R.nquads++];
}

/* the corners in drawing order: (x0, y0) (x1, y0) (x1, y1) (x0, y1) */
static const int corner_x[4] = { 0, 1, 1, 0 }, corner_y[4] = { 0, 0, 1, 1 };

/* 0xRRGGBBAA -> premultiplied float with the current opacity; 0 when it is invisible */
static int colour(uint32_t c, float out[4])
{
	const float a = (float)(c & 255u) / 255.0f * R.op;

	out[0] = (float)(c >> 24) / 255.0f * a;
	out[1] = (float)(c >> 16 & 255u) / 255.0f * a;
	out[2] = (float)(c >> 8 & 255u) / 255.0f * a;
	out[3] = a;
	return a > 0.0f;
}

/* ---- shapes ------------------------------------------------------------------------------------------------------ */
typedef struct {
	float cx, cy, hx, hy, r, iw, s;       /* display pixels: centre, half size, corner radius, 1 / edge width, stroke */
	float gy0, ginv;                      /* the gradient: g = (y - gy0) * ginv */
	float e[3][3];                        /* a triangle's edges: e = a x + b y + c (> 0 outside) */
	float top[4], bot[4];
} shape;

static void shape_quad(const shape *sh, int prog, int x0, int y0, int x1, int y1)
{
	mp_rvtx *q;
	float fx[2], fy[2];                               /* (each int -> float once: on the PPU a trip through memory) */
	int k;

	if (x0 >= x1 || y0 >= y1 || !(q = quad(prog, NULL, -1)))
		return;
	fx[0] = (float)x0;
	fx[1] = (float)x1;
	fy[0] = (float)y0;
	fy[1] = (float)y1;
	for (k = 0; k < 4; k++) {
		mp_rvtx *v = &q[k];
		const float x = fx[corner_x[k]], y = fy[corner_y[k]];

		v->x = x;
		v->y = y;
		v->t0[0] = x - sh->cx;
		v->t0[1] = y - sh->cy;
		v->t0[2] = (y - sh->gy0) * sh->ginv;
		v->t0[3] = 0.0f;
		v->t1[0] = sh->hx;
		v->t1[1] = sh->hy;
		v->t1[2] = sh->r;
		v->t1[3] = sh->iw;
		v->t2[0] = sh->e[0][0] * x + sh->e[0][1] * y + sh->e[0][2];
		v->t2[1] = sh->e[1][0] * x + sh->e[1][1] * y + sh->e[1][2];
		v->t2[2] = sh->e[2][0] * x + sh->e[2][1] * y + sh->e[2][2];
		v->t2[3] = sh->s;
		memcpy(v->t3, sh->top, sizeof(v->t3));
		memcpy(v->t4, sh->bot, sizeof(v->t4));
	}
}

static int clamp_int(int v, int lo, int hi)
{
	return v < lo ? lo : (v > hi ? hi : v);
}

/* the shape's quad: every pixel whose centre lies in (L, T) - (Rr, B) (float display pixels), clipped. With
   in_hx > 0 the pixels whose centres lie within in_hx / in_hy of the centre are the inside: drawn by FILL (fill = 1)
   or left out (fill = 0, a stroke's hole), the rest by SHAPE. */
static void emit_shape(const shape *sh, float L, float T, float Rr, float B, float in_hx, float in_hy, int fill)
{
	int x0, y0, x1, y1;

	/* (to whole pixels within one pixel of the clip first: no float -> int conversion out of range) */
	L = fmaxf(L, (float)R.clip.x0 - 1.0f);
	T = fmaxf(T, (float)R.clip.y0 - 1.0f);
	Rr = fminf(Rr, (float)R.clip.x1 + 1.0f);
	B = fminf(B, (float)R.clip.y1 + 1.0f);
	if (!(Rr > L) || !(B > T))
		return;
	x0 = (int)floorf(L);
	y0 = (int)floorf(T);
	x1 = (int)ceilf(Rr);
	y1 = (int)ceilf(B);
	x0 = clamp_int(x0, R.clip.x0, R.clip.x1);
	x1 = clamp_int(x1, R.clip.x0, R.clip.x1);
	y0 = clamp_int(y0, R.clip.y0, R.clip.y1);
	y1 = clamp_int(y1, R.clip.y0, R.clip.y1);
	if (x0 >= x1 || y0 >= y1)
		return;
	if (in_hx > 1.0f && in_hy > 1.0f && in_hx < RS_BIG && in_hy < RS_BIG) {
		/* pixels i with i + 0.5 in [c - in, c + in] */
		int ix0 = (int)ceilf(sh->cx - in_hx - 0.5f), ix1 = (int)floorf(sh->cx + in_hx - 0.5f) + 1;
		int iy0 = (int)ceilf(sh->cy - in_hy - 0.5f), iy1 = (int)floorf(sh->cy + in_hy - 0.5f) + 1;

		ix0 = clamp_int(ix0, x0, x1);
		ix1 = clamp_int(ix1, x0, x1);
		iy0 = clamp_int(iy0, y0, y1);
		iy1 = clamp_int(iy1, y0, y1);
		if (ix1 > ix0 && iy1 > iy0 && (ix1 - ix0) * (iy1 - iy0) >= SPLIT_MIN_AREA) {
			if (fill)
				shape_quad(sh, MP_PROG_FILL, ix0, iy0, ix1, iy1);
			shape_quad(sh, MP_PROG_SHAPE, x0, y0, x1, iy0);
			shape_quad(sh, MP_PROG_SHAPE, x0, iy0, ix0, iy1);
			shape_quad(sh, MP_PROG_SHAPE, ix1, iy0, x1, iy1);
			shape_quad(sh, MP_PROG_SHAPE, x0, iy1, x1, y1);
			return;
		}
	}
	shape_quad(sh, MP_PROG_SHAPE, x0, y0, x1, y1);
}

static void unused_edges(shape *sh)
{
	int i;

	for (i = 0; i < 3; i++) {
		sh->e[i][0] = sh->e[i][1] = 0.0f;
		sh->e[i][2] = -RS_BIG;
	}
}

/* the half size of the axis-aligned rectangle (around the centre) inside the rounded rectangle (hx, hy, r) shrunk by
   `by`, less INNER_MARGIN; <= 0: none */
static void inner_box(float hx, float hy, float r, float by, float *ix, float *iy)
{
	const float ri = r - by > 0.0f ? r - by : 0.0f;
	const float c = ri * (1.0f - 0.70710678f);       /* the corner arc's 45-degree point */

	*ix = hx - by - c - INNER_MARGIN;
	*iy = hy - by - c - INNER_MARGIN;
}

#define SOFT_MAX 4096.0f                      /* canvas units: a soft edge beyond that is no edge any more */

static void rrect(mp_rect r, float radius, float soft, float stroke, uint32_t top, uint32_t bottom)
{
	shape sh;
	float w, ix = 0.0f, iy = 0.0f;
	int vis;

	if (!R.vtx || !(r.w > 0.0f) || !(r.h > 0.0f) || !(fabsf(soft) < RS_BIG) || !(fabsf(stroke) < RS_BIG))
		return;                                       /* (also a soft edge or stroke not finite) */
	if (soft > SOFT_MAX)
		soft = SOFT_MAX;
	vis = colour(top, sh.top);
	vis |= colour(bottom, sh.bot);
	if (!vis)
		return;
	sh.hx = r.w * 0.5f * R.sx;
	sh.hy = r.h * 0.5f * R.sy;
	sh.cx = r.x * R.sx + sh.hx;
	sh.cy = r.y * R.sy + sh.hy;
	if (!(fabsf(sh.cx) < RS_BIG && fabsf(sh.cy) < RS_BIG && sh.hx < RS_BIG && sh.hy < RS_BIG))
		return;                                       /* (out of all reason, or not finite) */
	sh.r = radius * R.s;
	if (!(sh.r > 0.0f))
		sh.r = 0.0f;
	if (sh.r > sh.hx)
		sh.r = sh.hx;
	if (sh.r > sh.hy)
		sh.r = sh.hy;
	w = soft * R.s;
	if (!(w > 1.0f))
		w = 1.0f;                                     /* antialiased over one display pixel at least */
	sh.iw = 1.0f / w;
	sh.s = stroke > 0.0f ? stroke * R.s : RS_BIG;
	sh.gy0 = r.y * R.sy;
	sh.ginv = 1.0f / (r.h * R.sy);
	unused_edges(&sh);
	if (stroke > 0.0f)
		inner_box(sh.hx, sh.hy, sh.r, sh.s + 0.5f * w, &ix, &iy);   /* coverage 0 inside */
	else
		inner_box(sh.hx, sh.hy, sh.r, 0.5f * w, &ix, &iy);          /* coverage 1 inside */
	emit_shape(&sh, sh.cx - sh.hx - 0.5f * w, sh.cy - sh.hy - 0.5f * w, sh.cx + sh.hx + 0.5f * w,
	           sh.cy + sh.hy + 0.5f * w, ix, iy, !(stroke > 0.0f));
}

void mp_r_rect(mp_rect r, float radius, uint32_t top, uint32_t bottom)
{
	rrect(r, radius, 0.0f, 0.0f, top, bottom);
}

void mp_r_rect_soft(mp_rect r, float radius, float soft, uint32_t rgba)
{
	rrect(r, radius, soft, 0.0f, rgba, rgba);
}

void mp_r_rect_stroke(mp_rect r, float radius, float stroke, uint32_t rgba)
{
	if (stroke > 0.0f)
		rrect(r, radius, 0.0f, stroke, rgba, rgba);
}

void mp_r_circle(float cx, float cy, float radius, float soft, uint32_t rgba)
{
	mp_rect r;

	r.x = cx - radius;
	r.y = cy - radius;
	r.w = r.h = 2.0f * radius;
	rrect(r, radius, soft, 0.0f, rgba, rgba);
}

void mp_r_triangle(float x0, float y0, float x1, float y1, float x2, float y2, uint32_t rgba)
{
	float px[3], py[3], nx[3], ny[3], L = 1e30f, T = 1e30f, Rr = -1e30f, B = -1e30f, area, gx, gy;
	shape sh;
	int i;

	if (!R.vtx || !colour(rgba, sh.top))
		return;
	memcpy(sh.bot, sh.top, sizeof(sh.bot));
	px[0] = x0 * R.sx;
	py[0] = y0 * R.sy;
	px[1] = x1 * R.sx;
	py[1] = y1 * R.sy;
	px[2] = x2 * R.sx;
	py[2] = y2 * R.sy;
	for (i = 0; i < 3; i++)
		if (!(fabsf(px[i]) < RS_BIG && fabsf(py[i]) < RS_BIG))
			return;                                   /* (out of all reason, or not finite) */
	area = (px[1] - px[0]) * (py[2] - py[0]) - (py[1] - py[0]) * (px[2] - px[0]);
	if (!(fabsf(area) > 1e-3f))
		return;
	gx = (px[0] + px[1] + px[2]) / 3.0f;
	gy = (py[0] + py[1] + py[2]) / 3.0f;
	/* the edges' outward normals: the distance of the centroid must come out negative */
	for (i = 0; i < 3; i++) {
		const int j = (i + 1) % 3;
		const float dx = px[j] - px[i], dy = py[j] - py[i], len = sqrtf(dx * dx + dy * dy);

		nx[i] = dy / len;
		ny[i] = -dx / len;
		if (nx[i] * (gx - px[i]) + ny[i] * (gy - py[i]) > 0.0f) {
			nx[i] = -nx[i];
			ny[i] = -ny[i];
		}
		sh.e[i][0] = nx[i];
		sh.e[i][1] = ny[i];
		sh.e[i][2] = -(nx[i] * px[i] + ny[i] * py[i]);
	}
	/* the quad: the triangle grown by half a pixel along its edges (its corners move out along the mitre) */
	for (i = 0; i < 3; i++) {
		const int a = (i + 2) % 3, b = i;             /* the edges that meet at corner i */
		const float k = 1.0f + nx[a] * nx[b] + ny[a] * ny[b];
		float mx = 0.0f, my = 0.0f, ml, ox, oy;

		if (k > 1e-4f) {                              /* the mitre: both edges' lines moved out by half a pixel */
			mx = (nx[a] + nx[b]) * (0.5f / k);
			my = (ny[a] + ny[b]) * (0.5f / k);
		}
		ml = sqrtf(mx * mx + my * my);
		if (ml > 2.0f) {                              /* a very sharp corner: its spike ends 2 pixels out */
			mx *= 2.0f / ml;
			my *= 2.0f / ml;
		}
		ox = px[i] + mx;
		oy = py[i] + my;
		L = fminf(L, fminf(ox, px[i] - 0.5f));
		Rr = fmaxf(Rr, fmaxf(ox, px[i] + 0.5f));
		T = fminf(T, fminf(oy, py[i] - 0.5f));
		B = fmaxf(B, fmaxf(oy, py[i] + 0.5f));
	}
	sh.cx = sh.cy = 0.0f;
	sh.hx = sh.hy = RS_BIG;                           /* (the rounded rectangle's distance is about -RS_BIG) */
	sh.r = 0.0f;
	sh.iw = 1.0f;
	sh.s = RS_BIG;
	sh.gy0 = 0.0f;
	sh.ginv = 0.0f;
	emit_shape(&sh, L, T, Rr, B, 0.0f, 0.0f, 1);
}

/* ---- textures ---------------------------------------------------------------------------------------------------- */
mp_tex *mp_tex_create(int w, int h, int format, const void *pixels)
{
	int i;

	if (!R.ok || w <= 0 || h <= 0 || w > 4096 || h > 4096 || !pixels ||
	    (format != MP_TEX_RGBA8 && format != MP_TEX_A8 && format != MP_TEX_SDF8))
		return NULL;
	for (i = 0; i < MP_RB_MAX_TEX; i++) {
		mp_tex *t = &textures[i];

		/* a freed slot is taken again once no frame in flight can still name it */
		if (t->state == 0 || (t->state == 2 && t->freed_frame + 3 <= R.frame)) {
			void *be = mp_rb_tex_create(w, h, format, pixels);

			if (!be)
				return NULL;
			t->w = w;
			t->h = h;
			t->format = format;
			t->state = 1;
			t->be = be;
			return t;
		}
	}
	mp_log("render: no texture slot left (%d alive)", MP_RB_MAX_TEX);
	return NULL;
}

void mp_tex_free(mp_tex *t)
{
	if (!t || t < textures || t >= textures + MP_RB_MAX_TEX || t->state != 1)
		return;
	mp_rb_tex_free(t->be);                            /* (the backend keeps it while frames in flight use it) */
	t->state = 2;
	t->freed_frame = R.frame;
}

/* a textured quad: r (canvas units) shows the texels (u0, v0) - (u1, v1) (texel coordinates); t1 the program's */
static void tex_quad(int prog, const mp_tex *t, int video, mp_rect r, float u0, float v0, float u1, float v1,
                     const float t1[4], const float t2[4], const float t3[4], const float t4[4], int chroma)
{
	const float X0 = r.x * R.sx, Y0 = r.y * R.sy, X1 = (r.x + r.w) * R.sx, Y1 = (r.y + r.h) * R.sy;
	float x0 = X0, y0 = Y0, x1 = X1, y1 = Y1, du, dv;
	mp_rvtx *q;
	int k;

	if (!(X1 > X0) || !(Y1 > Y0) || !(fabsf(X0) < RS_BIG && fabsf(X1) < RS_BIG) ||
	    !(fabsf(Y0) < RS_BIG && fabsf(Y1) < RS_BIG) || !(fabsf(u0) < RS_BIG && fabsf(u1) < RS_BIG) ||
	    !(fabsf(v0) < RS_BIG && fabsf(v1) < RS_BIG))
		return;                                       /* (empty, out of all reason, or not finite) */
	if (x0 < (float)R.clip.x0)
		x0 = (float)R.clip.x0;
	if (y0 < (float)R.clip.y0)
		y0 = (float)R.clip.y0;
	if (x1 > (float)R.clip.x1)
		x1 = (float)R.clip.x1;
	if (y1 > (float)R.clip.y1)
		y1 = (float)R.clip.y1;
	if (!(x1 > x0) || !(y1 > y0) || !(q = quad(prog, t, video)))
		return;
	du = (u1 - u0) / (X1 - X0);
	dv = (v1 - v0) / (Y1 - Y0);
	for (k = 0; k < 4; k++) {
		mp_rvtx *v = &q[k];
		const float x = corner_x[k] ? x1 : x0, y = corner_y[k] ? y1 : y0;

		v->x = x;
		v->y = y;
		v->t0[0] = u0 + (x - X0) * du;
		v->t0[1] = v0 + (y - Y0) * dv;
		v->t0[2] = chroma ? v->t0[0] * 0.5f : 0.0f;
		v->t0[3] = chroma ? v->t0[1] * 0.5f : 0.0f;
		memcpy(v->t1, t1, sizeof(v->t1));
		memcpy(v->t2, t2, sizeof(v->t2));
		memcpy(v->t3, t3, sizeof(v->t3));
		memcpy(v->t4, t4, sizeof(v->t4));
	}
}

static const float zero4[4] = { 0.0f, 0.0f, 0.0f, 0.0f };

static int tex_ok(const mp_tex *t)
{
	return t && t >= textures && t < textures + MP_RB_MAX_TEX && t->state == 1;
}

void mp_r_image(mp_rect r, const mp_tex *t, float u0, float v0, float u1, float v1, uint32_t tint)
{
	float c[4];

	if (!R.vtx || !tex_ok(t) || !colour(tint, c))
		return;
	tex_quad(t->format == MP_TEX_RGBA8 ? MP_PROG_RGBA : MP_PROG_A8, t, -1, r, u0 * (float)t->w, v0 * (float)t->h,
	         u1 * (float)t->w, v1 * (float)t->h, zero4, zero4, c, zero4, 0);
}

void mp_r_sdf(mp_rect r, const mp_tex *t, float u0, float v0, float u1, float v1, uint32_t tint, float px_per_unit,
              float weight)
{
	float c[4], k[4];

	if (!R.vtx || !tex_ok(t) || !colour(tint, c))
		return;
	if (!(px_per_unit > 0.0f)) {
		if (!R.sdf_warned++)
			mp_log("render: mp_r_sdf with px_per_unit %g - nothing drawn (display pixels per SDF step, > 0)",
			       (double)px_per_unit);
		return;
	}
	/* steps from the edge: texel * 255 - 128 + weight; display pixels: steps * px_per_unit; coverage ramp
	   sat(0.5 + pixels) = sat(texel * k + b) */
	k[0] = 255.0f * px_per_unit;
	k[1] = (weight - 128.0f) * px_per_unit + 0.5f;
	k[2] = k[3] = 0.0f;
	tex_quad(MP_PROG_SDF, t, -1, r, u0 * (float)t->w, v0 * (float)t->h, u1 * (float)t->w, v1 * (float)t->h, k,
	         zero4, c, zero4, 0);
}

/* ---- video ------------------------------------------------------------------------------------------------------- */
int mp_r_register_memory(void *base, uint32_t size)
{
	if (!R.ok || !base || !size)
		return -1;
	return mp_rb_register_memory(base, size);
}

void mp_r_unregister_memory(int id)
{
	if (R.ok && id >= 0)
		mp_rb_unregister_memory(id);
}

/* the rows of the YUV -> RGB matrix for texels 0 .. 1: R / G / B = row . (y, u, v, 1) */
static void yuv_rows(int bt601, int full, float r[4], float g[4], float b[4])
{
	const double kr = bt601 ? 0.299 : 0.2126, kb = bt601 ? 0.114 : 0.0722, kg = 1.0 - kr - kb;
	const double ys = full ? 1.0 : 255.0 / 219.0, yo = full ? 0.0 : -16.0 / 219.0;
	const double cs = full ? 1.0 : 255.0 / 224.0, co = full ? -128.0 / 255.0 : -128.0 / 224.0;
	const double rv = 2.0 * (1.0 - kr), bu = 2.0 * (1.0 - kb), gu = bu * kb / kg, gv = rv * kr / kg;

	r[0] = (float)ys;
	r[1] = 0.0f;
	r[2] = (float)(rv * cs);
	r[3] = (float)(yo + rv * co);
	g[0] = (float)ys;
	g[1] = (float)(-gu * cs);
	g[2] = (float)(-gv * cs);
	g[3] = (float)(yo - (gu + gv) * co);
	b[0] = (float)ys;
	b[1] = (float)(bu * cs);
	b[2] = 0.0f;
	b[3] = (float)(yo + bu * co);
}

void mp_r_video(mp_rect r, const mp_video_planes *p)
{
	float rr[4], gg[4], bb[4], op[4];
	int before;

	if (!R.vtx || !p || !p->y || !p->u || !p->v || p->width <= 0 || p->height <= 0 || p->width > 4096 ||
	    p->height > 4096 || p->stride_y < p->width || p->stride_c < (p->width + 1) / 2 || !(R.op > 0.0f))
		return;
	if (R.nvideo >= MP_RB_MAX_VIDEO) {
		R.dropped++;
		return;
	}
	yuv_rows(p->bt601, p->full_range, rr, gg, bb);
	op[0] = op[1] = op[2] = op[3] = R.op;
	pictures[R.nvideo] = *p;
	before = R.nquads;
	tex_quad(MP_PROG_YUV, NULL, R.nvideo, r, 0.0f, 0.0f, (float)p->width, (float)p->height, rr, gg, op, bb, 1);
	if (R.nquads > before)
		R.nvideo++;
}

/* ---- tests ------------------------------------------------------------------------------------------------------- */
int mp_r_screenshot(const char *path)
{
	if (!R.ok || !path)
		return -1;
	return mp_rb_screenshot(path);
}
