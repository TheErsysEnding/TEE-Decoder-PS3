/* mac_test.c - G1: the renderer on the Mac (src/render/render.c, src/plat/mac/render_soft.c) checked against an
   independent oracle.

   mac_test <Lato-Regular.ttf>

   The scenes (scenes.c) are drawn at 1920 x 1080 and 1280 x 720; every frame is written to out/mac/<scene>-<w>x<h>.png.
   1. Shapes, clips, opacity, images, SDF and video (scenes shapes, clip, images, video): this file evaluates EVERY
      pixel of the frame from the scene's operations on its own - double precision, the exact geometry (the rounded
      rectangle's true distance, a triangle's edges, a circle's), the documented coverage (smoothstep of
      0.5 - distance / edge width), straight bilinear sampling of the texture bytes, the standard YUV equations
      (Y = Kr R + Kg G + Kb B) - with no code of the renderer, and compares it with the rendered float frame: shapes
      within 0.6 / 255, textures and video within 1 / 255 per channel. Named probes (inside, outside, the edge's half
      coverage, gradients, soft edges, strokes, triangles, clip, opacity, YUV) are printed with what the oracle and
      the frame say.
   2. Text (scene text): each line at 16 - 120 pixels is compared with FreeType's own rendering of the same outlines at
      the same pen positions (FT_RENDER_MODE_NORMAL, exact area coverage): the mean difference on the ink, the ink's
      total and its centroid.
   3. Negative controls: frames drawn with a planted fault (a radius, a gradient, a soft edge, a stroke, a triangle's
      corner, a clip, an opacity, an image's texel coordinates, an SDF weight, a picture's colour matrix, text moved by
      half a pixel or 4 % larger) must each FAIL the same oracle.
   4. The draw list's cost: 1000 quads built (Mac time; the PPU's: the PS3 test program's log).
   Prints "RENDER MAC OK" when everything holds (exit 0), else "RENDER MAC FAILED: n" (exit 1). */
#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_OUTLINE_H

#include <math.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "mp_font.h"
#include "mp_plat.h"
#include "mp_render.h"
#include "rinternal.h"
#include "scenes.h"

static int checks, failures;

static void check(int ok, const char *fmt, ...)
{
	va_list ap;

	checks++;
	if (!ok)
		failures++;
	printf(ok ? "  ok    " : "  FAIL  ");
	va_start(ap, fmt);
	vprintf(fmt, ap);
	va_end(ap);
	printf("\n");
}

/* ==== the oracle ================================================================================================ */
typedef struct {
	int W, H;
	double sx, sy, s;
} disp;

enum { K_SHAPE, K_TRI, K_IMAGE, K_SDF, K_VIDEO, K_TEXT };

typedef struct {
	int kind;
	double x0, y0, x1, y1;                /* the clip in effect: a pixel counts when x0 <= centre < x1 */
	double bx0, by0, bx1, by1;            /* where the op can colour (beyond: nothing) */
	/* shapes */
	double cx, cy, hx, hy, r, we, stroke, gy0, gh, top[4], bot[4];
	double tx[3], ty[3], nx[3], ny[3], nc[3];
	/* textured quads */
	double qx0, qy0, qx1, qy1, u0, v0, u1, v1, tint[4], ppu, weight, op;
	int tex, video;
} cop;

static double clampd(double v, double lo, double hi)
{
	return v < lo ? lo : (v > hi ? hi : v);
}

/* the coverage of the distance d over an edge of width w: smoothstep(sat(0.5 - d / w)) */
static double cover(double d, double w)
{
	const double t = clampd(0.5 - d / w, 0.0, 1.0);

	return t * t * (3.0 - 2.0 * t);
}

/* the true distance to a rounded rectangle centred at 0 (negative inside) */
static double rrect_distance(double px, double py, double hx, double hy, double r)
{
	const double ax = fabs(px), ay = fabs(py), ix = hx - r, iy = hy - r;

	if (ax > ix && ay > iy)                           /* the corner: the arc's circle */
		return hypot(ax - ix, ay - iy) - r;
	if (ax > ix || ay > iy) {                         /* beside a straight side */
		if (ax - hx > ay - hy)
			return ax - hx;
		return ay - hy;
	}
	/* inside the inner box: the nearest side or corner */
	return fmax(ax - hx, ay - hy);
}

static void premul(uint32_t c, double op, double out[4])
{
	const double a = (double)(c & 255u) / 255.0 * op;

	out[0] = (double)(c >> 24) / 255.0 * a;
	out[1] = (double)(c >> 16 & 255u) / 255.0 * a;
	out[2] = (double)(c >> 8 & 255u) / 255.0 * a;
	out[3] = a;
}

/* the scene's operations in display pixels, with the clip and opacity each one is drawn under */
static int compile(const disp *D, const sop *ops, int n, cop *out)
{
	double clip[17][4], opst[17], cl[4] = { 0, 0, 0, 0 }, op = 1.0;
	int depth = 0, lost = 0, odepth = 0, olost = 0, i, k, m = 0;

	cl[2] = D->W;
	cl[3] = D->H;
	for (i = 0; i < n; i++) {
		const sop *o = &ops[i];
		cop *c = &out[m];

		memset(c, 0, sizeof(*c));
		c->x0 = cl[0];
		c->y0 = cl[1];
		c->x1 = cl[2];
		c->y1 = cl[3];
		c->op = op;
		switch (o->op) {
		case OP_PUSH_CLIP:
			if (depth >= 16) {
				lost++;
				break;
			}
			memcpy(clip[depth++], cl, sizeof(cl));
			if (!(o->r.w > 0) || !(o->r.h > 0)) {
				cl[2] = cl[0];
				cl[3] = cl[1];
			} else {
				cl[0] = fmax(cl[0], o->r.x * D->sx);
				cl[1] = fmax(cl[1], o->r.y * D->sy);
				cl[2] = fmin(cl[2], (o->r.x + o->r.w) * D->sx);
				cl[3] = fmin(cl[3], (o->r.y + o->r.h) * D->sy);
			}
			break;
		case OP_POP_CLIP:
			if (lost)
				lost--;
			else if (depth)
				memcpy(cl, clip[--depth], sizeof(cl));
			break;
		case OP_PUSH_OPACITY:
			if (odepth >= 16) {
				olost++;
				break;
			}
			opst[odepth++] = op;
			op *= clampd(o->a, 0.0, 1.0);
			break;
		case OP_POP_OPACITY:
			if (olost)
				olost--;
			else if (odepth)
				op = opst[--odepth];
			break;
		case OP_RECT:
		case OP_SOFT:
		case OP_STROKE:
		case OP_CIRCLE: {
			mp_rect r = o->r;
			double soft = o->op == OP_SOFT || o->op == OP_CIRCLE ? o->b : 0.0;

			if (o->op == OP_CIRCLE) {
				r.x = o->x[0] - o->a;
				r.y = o->y[0] - o->a;
				r.w = r.h = 2.0f * o->a;
			}
			if (!(r.w > 0) || !(r.h > 0))
				break;
			c->kind = K_SHAPE;
			c->hx = r.w * 0.5 * D->sx;
			c->hy = r.h * 0.5 * D->sy;
			c->cx = r.x * D->sx + c->hx;
			c->cy = r.y * D->sy + c->hy;
			c->r = fmin(fmax(o->a * D->s, 0.0), fmin(c->hx, c->hy));
			c->we = fmax(soft * D->s, 1.0);
			c->stroke = o->op == OP_STROKE ? o->b * D->s : INFINITY;
			c->gy0 = r.y * D->sy;
			c->gh = r.h * D->sy;
			premul(o->c0, op, c->top);
			premul(o->op == OP_RECT ? o->c1 : o->c0, op, c->bot);
			c->bx0 = c->cx - c->hx - c->we / 2;
			c->bx1 = c->cx + c->hx + c->we / 2;
			c->by0 = c->cy - c->hy - c->we / 2;
			c->by1 = c->cy + c->hy + c->we / 2;
			m++;
			break;
		}
		case OP_TRI: {
			double gx = 0, gy = 0;

			c->kind = K_TRI;
			for (k = 0; k < 3; k++) {
				c->tx[k] = o->x[k] * D->sx;
				c->ty[k] = o->y[k] * D->sy;
				gx += c->tx[k] / 3;
				gy += c->ty[k] / 3;
			}
			for (k = 0; k < 3; k++) {
				const int j = (k + 1) % 3;
				const double dx = c->tx[j] - c->tx[k], dy = c->ty[j] - c->ty[k], l = hypot(dx, dy);

				c->nx[k] = dy / l;
				c->ny[k] = -dx / l;
				if (c->nx[k] * (gx - c->tx[k]) + c->ny[k] * (gy - c->ty[k]) > 0) {
					c->nx[k] = -c->nx[k];
					c->ny[k] = -c->ny[k];
				}
				c->nc[k] = -(c->nx[k] * c->tx[k] + c->ny[k] * c->ty[k]);
			}
			premul(o->c0, op, c->top);
			c->bx0 = fmin(fmin(c->tx[0], c->tx[1]), c->tx[2]) - 3;
			c->bx1 = fmax(fmax(c->tx[0], c->tx[1]), c->tx[2]) + 3;
			c->by0 = fmin(fmin(c->ty[0], c->ty[1]), c->ty[2]) - 3;
			c->by1 = fmax(fmax(c->ty[0], c->ty[1]), c->ty[2]) + 3;
			m++;
			break;
		}
		case OP_IMAGE:
		case OP_SDF:
		case OP_VIDEO: {
			int w = 0, h = 0, f = 0;
			const uint8_t *px;

			c->kind = o->op == OP_IMAGE ? K_IMAGE : (o->op == OP_SDF ? K_SDF : K_VIDEO);
			c->qx0 = c->bx0 = o->r.x * D->sx;
			c->qy0 = c->by0 = o->r.y * D->sy;
			c->qx1 = c->bx1 = (o->r.x + o->r.w) * D->sx;
			c->qy1 = c->by1 = (o->r.y + o->r.h) * D->sy;
			c->tex = o->tex;
			c->video = o->video;
			if (o->op != OP_VIDEO) {
				scene_texture(o->tex, &w, &h, &f, &px);
				c->u0 = o->u0 * w;
				c->v0 = o->v0 * h;
				c->u1 = o->u1 * w;
				c->v1 = o->v1 * h;
				premul(o->c0, op, c->tint);
			} else {
				const mp_video_planes *p = scene_picture(o->video);

				c->u0 = c->v0 = 0;
				c->u1 = p->width;
				c->v1 = p->height;
			}
			c->ppu = o->ppu * D->s;
			c->weight = o->weight;
			m++;
			break;
		}
		default:                                      /* text: the oracle does not draw it */
			c->kind = K_TEXT;
			c->bx0 = c->by0 = -1e9;
			c->bx1 = c->by1 = 1e9;
			m++;
			break;
		}
	}
	return m;
}

/* bilinear at texel coordinates (u, v) of bytes (one channel, `stride` apart, rows `pitch`), clamped to the edge */
static double bilinear(const uint8_t *p, int stride, int pitch, int w, int h, double u, double v, int premul_alpha)
{
	const double x = u - 0.5, y = v - 0.5, fx0 = floor(x), fy0 = floor(y), fx = x - fx0, fy = y - fy0;
	int xs[2], ys[2], i, j;
	double s = 0;

	xs[0] = (int)clampd(fx0, 0, w - 1);
	xs[1] = (int)clampd(fx0 + 1, 0, w - 1);
	ys[0] = (int)clampd(fy0, 0, h - 1);
	ys[1] = (int)clampd(fy0 + 1, 0, h - 1);
	for (j = 0; j < 2; j++)
		for (i = 0; i < 2; i++) {
			const uint8_t *q = p + (size_t)ys[j] * (size_t)pitch + (size_t)xs[i] * (size_t)stride;
			double v8 = q[0];

			if (premul_alpha >= 0)                    /* an RGBA8 channel stored premultiplied (rounded) */
				v8 = (double)(((unsigned)q[0] * q[premul_alpha] + 127u) / 255u);
			s += v8 * (i ? fx : 1 - fx) * (j ? fy : 1 - fy);
		}
	return s / 255.0;
}

/* the standard equations: Y' = Kr R + Kg G + Kb B, Pb = (B - Y') / (2 (1 - Kb)), Pr = (R - Y') / (2 (1 - Kr)) */
static void yuv_to_rgb(double y8, double u8, double v8, int bt601, int full, double rgb[3])
{
	const double kr = bt601 ? 0.299 : 0.2126, kb = bt601 ? 0.114 : 0.0722, kg = 1 - kr - kb;
	const double y = full ? y8 / 255.0 : (y8 - 16.0) / 219.0;
	const double pb = full ? (u8 - 128.0) / 255.0 : (u8 - 128.0) / 224.0;
	const double pr = full ? (v8 - 128.0) / 255.0 : (v8 - 128.0) / 224.0;
	const double r = y + 2 * (1 - kr) * pr, b = y + 2 * (1 - kb) * pb, g = (y - kr * r - kb * b) / kg;

	rgb[0] = clampd(r, 0, 1);
	rgb[1] = clampd(g, 0, 1);
	rgb[2] = clampd(b, 0, 1);
}

/* what op c adds at the pixel centre (X, Y): premultiplied; 0 when nothing; -1: text (unknown) */
static int contribution(const cop *c, double X, double Y, double out[4], double *coverage)
{
	int k;

	if (c->kind == K_TEXT)
		return -1;
	if (!(X >= c->x0 && X < c->x1 && Y >= c->y0 && Y < c->y1) || X < c->bx0 || X > c->bx1 || Y < c->by0 || Y > c->by1)
		return 0;
	switch (c->kind) {
	case K_SHAPE: {
		double d = rrect_distance(X - c->cx, Y - c->cy, c->hx, c->hy, c->r), cov, g;

		if (isfinite(c->stroke))
			d = fmax(d, -d - c->stroke);
		cov = cover(d, c->we);
		g = clampd((Y - c->gy0) / c->gh, 0, 1);
		for (k = 0; k < 4; k++)
			out[k] = (c->top[k] + (c->bot[k] - c->top[k]) * g) * cov;
		*coverage = cov;
		return 1;
	}
	case K_TRI: {
		double d = -1e30, cov;

		for (k = 0; k < 3; k++)
			d = fmax(d, c->nx[k] * X + c->ny[k] * Y + c->nc[k]);
		cov = cover(d, 1.0);
		for (k = 0; k < 4; k++)
			out[k] = c->top[k] * cov;
		*coverage = cov;
		return 1;
	}
	default: {
		/* textured quads: the pixels whose centres are inside, no edge antialiasing */
		double u, v;

		if (!(X >= c->qx0 && X < c->qx1 && Y >= c->qy0 && Y < c->qy1))
			return 0;
		u = c->u0 + (X - c->qx0) / (c->qx1 - c->qx0) * (c->u1 - c->u0);
		v = c->v0 + (Y - c->qy0) / (c->qy1 - c->qy0) * (c->v1 - c->v0);
		*coverage = 1;
		if (c->kind == K_VIDEO) {
			const mp_video_planes *p = scene_picture(c->video);
			const int cw = (p->width + 1) / 2, ch = (p->height + 1) / 2;
			double rgb[3];

			yuv_to_rgb(255.0 * bilinear(p->y, 1, p->stride_y, p->width, p->height, u, v, -1),
			           255.0 * bilinear(p->u, 1, p->stride_c, cw, ch, u / 2, v / 2, -1),
			           255.0 * bilinear(p->v, 1, p->stride_c, cw, ch, u / 2, v / 2, -1), p->bt601, p->full_range, rgb);
			for (k = 0; k < 3; k++)
				out[k] = rgb[k] * c->op;
			out[3] = c->op;
			return 1;
		} else {
			int w, h, f;
			const uint8_t *px;

			scene_texture(c->tex, &w, &h, &f, &px);
			if (c->kind == K_SDF) {
				const double t = bilinear(px, 1, w, w, h, u, v, -1);
				const double cov = cover(-((t * 255.0 - 128.0 + c->weight) * c->ppu), 1.0);

				for (k = 0; k < 4; k++)
					out[k] = c->tint[k] * cov;
				*coverage = cov;
			} else if (f == MP_TEX_RGBA8) {
				for (k = 0; k < 4; k++)
					out[k] = bilinear(px + k, 4, 4 * w, w, h, u, v, k < 3 ? 3 - k : -1) * c->tint[k];
			} else {
				const double a = bilinear(px, 1, w, w, h, u, v, -1);

				for (k = 0; k < 4; k++)
					out[k] = c->tint[k] * a;
				*coverage = a;
			}
			return 1;
		}
	}
	}
}

/* the oracle's colour of pixel (i, j) after all ops; -1 when a text op could touch it */
static int oracle(const cop *ops, int n, uint32_t clear, int i, int j, double out[4], int focus, double *focus_cov)
{
	const double X = i + 0.5, Y = j + 0.5;
	int k, c;

	out[0] = (double)(clear >> 24) / 255.0;
	out[1] = (double)(clear >> 16 & 255u) / 255.0;
	out[2] = (double)(clear >> 8 & 255u) / 255.0;
	out[3] = 1.0;
	if (focus_cov)
		*focus_cov = 0;
	for (k = 0; k < n; k++) {
		double src[4], cov = 0;
		const int r = contribution(&ops[k], X, Y, src, &cov);

		if (r < 0)
			return -1;
		if (r == 0)
			continue;
		if (k == focus && focus_cov)
			*focus_cov = cov;
		for (c = 0; c < 4; c++)
			out[c] = src[c] + out[c] * (1.0 - src[3]);
	}
	return 0;
}

/* ==== rendering and comparing ================================================================================== */
static disp D;

static void render_ops(uint32_t clear, const sop *ops, int n)
{
	mp_r_begin(clear);
	scene_draw_ops(ops, n);
	mp_r_end();
}

static const float *frame(void)
{
	int w, h;

	return mp_soft_frame(&w, &h);
}

/* every pixel against the oracle: the largest difference, the pixels beyond tol; prints the worst */
static double compare_frame(const char *what, const sop *ops, int n, uint32_t clear, double tol, long *beyond,
                            int verbose)
{
	static cop cops[256];
	const float *fb = frame();
	const int m = compile(&D, ops, n, cops);
	double worst = 0;
	int wi = 0, wj = 0, i, j, c;

	*beyond = 0;
	for (j = 0; j < D.H; j++)
		for (i = 0; i < D.W; i++) {
			double want[4];
			const float *got = fb + 4 * ((size_t)j * (size_t)D.W + (size_t)i);

			if (oracle(cops, m, clear, i, j, want, -1, NULL) != 0)
				continue;
			for (c = 0; c < 3; c++) {
				const double e = fabs((double)got[c] - want[c]);

				if (e > tol)
					(*beyond)++;
				if (e > worst) {
					worst = e;
					wi = i;
					wj = j;
				}
			}
		}
	if (verbose) {
		double want[4];
		const float *got = fb + 4 * ((size_t)wj * (size_t)D.W + (size_t)wi);

		oracle(cops, m, clear, wi, wj, want, -1, NULL);
		printf("        %s %dx%d: worst |frame - oracle| %.5f (%.2f / 255) at (%d, %d): frame (%.4f %.4f %.4f) oracle "
		       "(%.4f %.4f %.4f); %ld channel values beyond %.2f / 255\n", what, D.W, D.H, worst, worst * 255, wi, wj,
		       (double)got[0], (double)got[1], (double)got[2], want[0], want[1], want[2], *beyond, tol * 255);
	}
	return worst;
}

static void write_png(const char *name)
{
	char path[256];

	snprintf(path, sizeof(path), "out/mac/%s-%dx%d.png", name, D.W, D.H);
	check(mp_r_screenshot(path) == 0, "%s written", path);
}

/* a named probe (1080p only): the oracle's coverage of op `focus` there must be `want_cov` (when >= 0), the frame
   must match the oracle */
static void probe(const char *scene, const char *name, const sop *ops, int n, uint32_t clear, int focus, int i, int j,
                  double want_cov, double tol)
{
	static cop cops[256];
	const int m = compile(&D, ops, n, cops);
	const float *got = frame() + 4 * ((size_t)j * (size_t)D.W + (size_t)i);
	double want[4], cov = 0, e = 0;
	int c, k, idx = -1;

	/* the compiled index of source op `focus` (clip / opacity ops are not compiled) */
	for (k = 0, c = 0; k <= focus && k < n; k++)
		if (ops[k].op != OP_PUSH_CLIP && ops[k].op != OP_POP_CLIP && ops[k].op != OP_PUSH_OPACITY &&
		    ops[k].op != OP_POP_OPACITY)
			idx = c++;
	oracle(cops, m, clear, i, j, want, idx, &cov);
	for (c = 0; c < 3; c++)
		e = fmax(e, fabs((double)got[c] - want[c]));
	check(e <= tol && (want_cov < 0 || fabs(cov - want_cov) < 1e-9),
	      "%s/%-24s (%4d,%4d) coverage %.4f%s frame (%.4f %.4f %.4f) oracle (%.4f %.4f %.4f)", scene, name, i, j, cov,
	      want_cov >= 0 ? (fabs(cov - want_cov) < 1e-9 ? " (as designed)" : " (NOT as designed)") : "", (double)got[0],
	      (double)got[1], (double)got[2], want[0], want[1], want[2]);
}

static const double TOL_SHAPE = 0.6 / 255.0, TOL_TEX = 1.0 / 255.0;

static void probes_1080(int scene)
{
	int n;
	const sop *o = scene_ops(scene, &n);

	printf("      named probes:\n");
	if (scene != SC_SHAPES)
		goto clip;
	probe("shapes", "rect inside", o, n, scene_clear(SC_SHAPES), 1, 200, 150, 1.0, TOL_SHAPE);
	probe("shapes", "rect crisp edge (in)", o, n, scene_clear(SC_SHAPES), 1, 100, 150, 1.0, TOL_SHAPE);
	probe("shapes", "rect outside", o, n, scene_clear(SC_SHAPES), 1, 99, 150, 0.0, TOL_SHAPE);
	probe("shapes", "edge half coverage L", o, n, scene_clear(SC_SHAPES), 2, 330, 150, 0.5, TOL_SHAPE);
	probe("shapes", "edge half coverage R", o, n, scene_clear(SC_SHAPES), 2, 429, 150, 0.5, TOL_SHAPE);
	probe("shapes", "edge half coverage B", o, n, scene_clear(SC_SHAPES), 2, 380, 200, 0.5, TOL_SHAPE);
	probe("shapes", "gradient top", o, n, scene_clear(SC_SHAPES), 3, 560, 100, -1, TOL_SHAPE);
	probe("shapes", "gradient middle", o, n, scene_clear(SC_SHAPES), 3, 560, 249, -1, TOL_SHAPE);
	probe("shapes", "gradient bottom", o, n, scene_clear(SC_SHAPES), 3, 560, 399, -1, TOL_SHAPE);
	probe("shapes", "radius 40 corner arc", o, n, scene_clear(SC_SHAPES), 4, 711, 111, -1, TOL_SHAPE);
	probe("shapes", "radius 40 corner out", o, n, scene_clear(SC_SHAPES), 4, 702, 102, 0.0, TOL_SHAPE);
	probe("shapes", "pill gradient side", o, n, scene_clear(SC_SHAPES), 5, 1040, 200, -1, TOL_SHAPE);
	probe("shapes", "stroke ring", o, n, scene_clear(SC_SHAPES), 6, 1381, 200, 1.0, TOL_SHAPE);
	probe("shapes", "stroke inner edge half", o, n, scene_clear(SC_SHAPES), 6, 1383, 200, 0.5, TOL_SHAPE);
	probe("shapes", "stroke hole", o, n, scene_clear(SC_SHAPES), 6, 1530, 200, 0.0, TOL_SHAPE);
	probe("shapes", "soft shadow ramp", o, n, scene_clear(SC_SHAPES), 8, 90, 550, -1, TOL_SHAPE);
	probe("shapes", "soft shadow far", o, n, scene_clear(SC_SHAPES), 8, 70, 550, 0.0, TOL_SHAPE);
	probe("shapes", "circle 45 deg edge", o, n, scene_clear(SC_SHAPES), 10, 656, 493, -1, TOL_SHAPE);
	probe("shapes", "soft circle middle", o, n, scene_clear(SC_SHAPES), 11, 850, 550, -1, TOL_SHAPE);
	probe("shapes", "triangle inside", o, n, scene_clear(SC_SHAPES), 13, 1200, 550, 1.0, TOL_SHAPE);
	probe("shapes", "triangle slanted edge", o, n, scene_clear(SC_SHAPES), 13, 1250, 500, -1, TOL_SHAPE);
	probe("shapes", "triangle outside", o, n, scene_clear(SC_SHAPES), 13, 1149, 550, 0.0, TOL_SHAPE);
	probe("shapes", "panel inside (FILL)", o, n, scene_clear(SC_SHAPES), 16, 500, 870, 1.0, TOL_SHAPE);
	probe("shapes", "panel corner (SHAPE)", o, n, scene_clear(SC_SHAPES), 16, 86, 726, -1, TOL_SHAPE);
	probe("shapes", "glow off screen", o, n, scene_clear(SC_SHAPES), 18, 1900, 600, -1, TOL_SHAPE);
	return;
clip:
	if (scene != SC_CLIP)
		goto images;
	probe("clip", "inside clip", o, n, scene_clear(SC_CLIP), 2, 150, 150, 1.0, TOL_SHAPE);
	probe("clip", "clipped away", o, n, scene_clear(SC_CLIP), 2, 99, 150, 0.0, TOL_SHAPE);
	probe("clip", "fractional clip in", o, n, scene_clear(SC_CLIP), 6, 700, 101, 1.0, TOL_SHAPE);
	probe("clip", "fractional clip out", o, n, scene_clear(SC_CLIP), 6, 699, 101, 0.0, TOL_SHAPE);
	probe("clip", "nested clip", o, n, scene_clear(SC_CLIP), 8, 850, 200, 1.0, TOL_SHAPE);
	probe("clip", "opacity 0.5", o, n, scene_clear(SC_CLIP), 12, 250, 600, 1.0, TOL_SHAPE);
	probe("clip", "opacity 0.25 nested", o, n, scene_clear(SC_CLIP), 14, 600, 600, 1.0, TOL_SHAPE);
	probe("clip", "opacity clamped at 1", o, n, scene_clear(SC_CLIP), 16, 950, 600, 1.0, TOL_SHAPE);
	probe("clip", "image clipped + 0.7", o, n, scene_clear(SC_CLIP), 22, 1300, 600, 1.0, TOL_TEX);
	probe("clip", "empty clip", o, n, scene_clear(SC_CLIP), 26, 1400, 200, 0.0, TOL_SHAPE);
	probe("clip", "opacity 0 invisible", o, n, scene_clear(SC_CLIP), 31, 1760, 360, -1, TOL_SHAPE);
	return;
images:
	if (scene != SC_IMAGES)
		goto video;
	probe("images", "rgba texel inside", o, n, scene_clear(SC_IMAGES), 1, 116, 116, 1.0, TOL_TEX);
	probe("images", "rgba bilinear seam", o, n, scene_clear(SC_IMAGES), 1, 132, 116, 1.0, TOL_TEX);
	probe("images", "rgba half alpha", o, n, scene_clear(SC_IMAGES), 1, 300, 150, 1.0, TOL_TEX);
	probe("images", "rgba tinted part", o, n, scene_clear(SC_IMAGES), 3, 600, 150, 1.0, TOL_TEX);
	probe("images", "a8 ramp", o, n, scene_clear(SC_IMAGES), 4, 900, 200, -1, TOL_TEX);
	probe("images", "sdf 1:1 inside", o, n, scene_clear(SC_IMAGES), 6, 132, 482, 1.0, TOL_TEX);
	probe("images", "sdf 4x edge", o, n, scene_clear(SC_IMAGES), 7, 298, 578, -1, TOL_TEX);
	probe("images", "sdf weight +24", o, n, scene_clear(SC_IMAGES), 8, 592, 578, -1, TOL_TEX);
	probe("images", "sdf soft edge", o, n, scene_clear(SC_IMAGES), 9, 898, 578, -1, TOL_TEX);
	return;
video:
	probe("video", "BT.709 video red", o, n, scene_clear(SC_VIDEO), 0, 200, 200, 1.0, TOL_TEX);
	probe("video", "BT.709 video green", o, n, scene_clear(SC_VIDEO), 0, 800, 200, 1.0, TOL_TEX);
	probe("video", "BT.601 video blue", o, n, scene_clear(SC_VIDEO), 1, 1100, 450, 1.0, TOL_TEX);
	probe("video", "BT.709 full range", o, n, scene_clear(SC_VIDEO), 2, 800, 950, 1.0, TOL_TEX);
	probe("video", "block seam (bilinear)", o, n, scene_clear(SC_VIDEO), 0, 500, 300, 1.0, TOL_TEX);
	probe("video", "gradient scaled", o, n, scene_clear(SC_VIDEO), 3, 1200, 700, 1.0, TOL_TEX);
	probe("video", "copied picture 0.6", o, n, scene_clear(SC_VIDEO), 5, 1500, 650, 1.0, TOL_TEX);
}

/* ==== text against FreeType =================================================================================== */
static FT_Library ftlib;
static FT_Face ftface;

static uint32_t utf8(const unsigned char *s, size_t *i)
{
	uint32_t c = s[*i];
	int n = c < 0x80 ? 0 : c < 0xE0 ? 1 : c < 0xF0 ? 2 : 3, k;

	(*i)++;
	if (!n)
		return c;
	c &= 0x3Fu >> n;
	for (k = 0; k < n; k++)
		c = c << 6 | (s[(*i)++] & 0x3Fu);
	return c;
}

static const mp_glyph *find_glyph(const mp_font_data *f, uint32_t cp)
{
	int i;

	for (i = 0; i < f->nglyphs; i++)
		if (f->glyphs[i].cp == cp)
			return &f->glyphs[i];
	return NULL;
}

static int find_kern(const mp_font_data *f, uint32_t l, uint32_t r)
{
	int i;

	for (i = 0; i < f->nkern; i++)
		if (f->kern[i].left == l && f->kern[i].right == r)
			return f->kern[i].adjust;
	return 0;
}

typedef struct {
	double mad, ink, cx, cy;              /* mean |difference| on the ink, ink ratio, the frame's shift x / y (pixels) */
	long pixels;
} textcmp;

/* the line of op o drawn by FreeType at the text layer's pen positions, against the frame */
static void compare_text(const sop *o, float dx, textcmp *r)
{
	const mp_font_data *f = mp_fonts[o->font];
	const double k = o->size / f->base_size;
	const double base_y = floor(o->y[0] * D.sy + 0.5);
	static float ref[1080 * 1920];
	const float *fb = frame();
	int64_t pen64 = 0;
	uint32_t prev = 0;
	size_t i = 0;
	int x0 = D.W, x1 = 0, y0 = D.H, y1 = 0, x, y;
	double sr = 0, sf = 0, sad = 0, gxx = 0, gxy = 0, gyy = 0, bx = 0, by = 0, det;

	memset(ref, 0, sizeof(ref));
	FT_Set_Char_Size(ftface, 0, (FT_F26Dot6)lround(o->size * D.s * 64.0), 72, 72);
	while (o->text[i]) {
		const uint32_t cp = utf8((const unsigned char *)o->text, &i);
		const mp_glyph *g = find_glyph(f, cp);
		double X;
		int bx, by, gx, gy;
		FT_GlyphSlot s = ftface->glyph;

		if (!g)
			continue;
		if (prev)
			pen64 += find_kern(f, prev, cp);
		prev = cp;
		X = (o->x[0] + dx + (double)pen64 / 64.0 * k) * D.sx;
		pen64 += g->advance;
		if (cp == ' ' || !g->w)
			continue;
		if (FT_Load_Char(ftface, cp, FT_LOAD_NO_HINTING))
			continue;
		FT_Outline_Translate(&s->outline, (FT_Pos)lround((X - floor(X)) * 64.0), 0);
		if (FT_Render_Glyph(s, FT_RENDER_MODE_NORMAL))
			continue;
		bx = (int)floor(X) + s->bitmap_left;
		by = (int)base_y - s->bitmap_top;
		for (gy = 0; gy < (int)s->bitmap.rows; gy++)
			for (gx = 0; gx < (int)s->bitmap.width; gx++) {
				const int px = bx + gx, py = by + gy;
				float *d;

				if (px < 0 || py < 0 || px >= D.W || py >= D.H)
					continue;
				d = &ref[py * D.W + px];
				*d += s->bitmap.buffer[gy * s->bitmap.pitch + gx] / 255.0f;
				if (*d > 1.0f)
					*d = 1.0f;
				if (px < x0)
					x0 = px;
				if (px > x1)
					x1 = px;
				if (py < y0)
					y0 = py;
				if (py > y1)
					y1 = py;
			}
	}
	x0 = x0 - 3 < 0 ? 0 : x0 - 3;
	y0 = y0 - 3 < 0 ? 0 : y0 - 3;
	x1 = x1 + 3 >= D.W ? D.W - 1 : x1 + 3;
	y1 = y1 + 3 >= D.H ? D.H - 1 : y1 + 3;
	r->pixels = 0;
	for (y = y0 + 1; y < y1; y++)
		for (x = x0 + 1; x < x1; x++) {
			const double a = fb[4 * ((size_t)y * (size_t)D.W + (size_t)x)], b = ref[y * D.W + x];
			/* the reference's gradient: the frame a = b(x - d) ~ b - d . grad b gives the shift d by least squares */
			const double gx = (ref[y * D.W + x + 1] - ref[y * D.W + x - 1]) * 0.5;
			const double gy = (ref[(y + 1) * D.W + x] - ref[(y - 1) * D.W + x]) * 0.5;

			sr += a;
			sf += b;
			gxx += gx * gx;
			gxy += gx * gy;
			gyy += gy * gy;
			bx -= (a - b) * gx;
			by -= (a - b) * gy;
			if (a > 0.02 || b > 0.02) {
				sad += fabs(a - b);
				r->pixels++;
			}
		}
	det = gxx * gyy - gxy * gxy;
	r->mad = r->pixels ? sad / (double)r->pixels : 1;
	r->ink = sf > 0 ? sr / sf : 0;
	r->cx = det > 0 ? (gyy * bx - gxy * by) / det : 99;
	r->cy = det > 0 ? (gxx * by - gxy * bx) / det : 99;
}

/* the limits a line must keep: the SDF's edge is a smoothstep over one display pixel where FreeType's is the exact
   area, and its corners are rounded by the SDF's resolution - both small and centred; misplacement and size are not */
static double text_mad_max(float size_px)
{
	/* the edge pixels' share of the ink falls as 1 / size: 0.6 / size covers the smoothstep-versus-area difference on
	   the edges, 0.02 the SDF's rounder corners */
	return 0.02 + 0.6 / size_px;
}

static int text_ok(const textcmp *r, float size_px)
{
	return r->mad <= text_mad_max(size_px) && fabs(r->ink - 1.0) <= 0.03 && fabs(r->cx) <= 0.05 && fabs(r->cy) <= 0.05;
}

static void text_checks(int negative)
{
	int n, i;
	const sop *o = scene_ops(SC_TEXT, &n);
	static sop changed[64];

	for (i = 0; i < n && i < 6; i++) {             /* the six Lato lines of 16 - 120 */
		textcmp r;

		if (!negative) {
			compare_text(&o[i], 0.0f, &r);
			check(text_ok(&r, o[i].size * (float)D.s),
			      "text %3.0f px at %dx%d (%5.1f display px): mean |SDF - FreeType| on the ink %.4f (<= %.4f), ink ratio "
			      "%.4f, shift (%+.3f, %+.3f) px, %ld pixels", (double)o[i].size, D.W, D.H, o[i].size * D.s, r.mad,
			      text_mad_max(o[i].size * (float)D.s), r.ink, r.cx, r.cy, r.pixels);
		} else {
			/* planted: the line half a pixel to the right, and 4 % larger - each must fail */
			memcpy(changed, o, sizeof(sop) * (size_t)n);
			changed[i].x[0] += 0.5f / (float)D.sx;
			render_ops(scene_clear(SC_TEXT), changed, n);
			compare_text(&o[i], 0.0f, &r);
			check(!text_ok(&r, o[i].size * (float)D.s), "planted: text %3.0f px moved by 0.5 px is caught (shift %+.3f)",
			      (double)o[i].size, r.cx);
			memcpy(changed, o, sizeof(sop) * (size_t)n);
			changed[i].size *= 1.04f;
			render_ops(scene_clear(SC_TEXT), changed, n);
			compare_text(&o[i], 0.0f, &r);
			check(!text_ok(&r, o[i].size * (float)D.s), "planted: text %3.0f px drawn 4 %% larger is caught (ink %.3f)",
			      (double)o[i].size, r.ink);
		}
	}
}

/* ==== negative controls ======================================================================================== */
enum { F_RADIUS, F_SWAP, F_SOFT, F_STROKE, F_CORNER, F_CLIP, F_OPACITY, F_TEXEL, F_WEIGHT, F_MATRIX };

typedef struct {
	int scene, op, kind;
	const char *what;
} fault;

static void plant(sop *o, const fault *f)
{
	sop *x = &o[f->op];
	uint32_t t;

	switch (f->kind) {
	case F_RADIUS: x->a += x->op == OP_CIRCLE ? 0.5f : 1.0f; break;
	case F_SWAP: t = x->c0; x->c0 = x->c1; x->c1 = t; break;
	case F_SOFT: x->b *= 1.1f; break;
	case F_STROKE: x->b += 0.5f; break;
	case F_CORNER: x->x[1] += 0.5f; break;
	case F_CLIP: x->r.x += 1.0f; break;
	case F_OPACITY: x->a *= 1.04f; break;
	case F_TEXEL: x->u0 += 0.25f / 64.0f; x->u1 += 0.25f / 64.0f; break;
	case F_WEIGHT: x->weight += 2.0f; break;
	default: x->video = x->video == 0 ? 1 : 0; break;   /* F_MATRIX: BT.709 shown as BT.601 */
	}
}

static void negative_controls(void)
{
	static const fault faults[] = {
		{ SC_SHAPES, 4, F_RADIUS, "radius 40 -> 41" },
		{ SC_SHAPES, 3, F_SWAP, "gradient top / bottom swapped" },
		{ SC_SHAPES, 11, F_SOFT, "soft edge 120 -> 132" },
		{ SC_SHAPES, 6, F_STROKE, "stroke 3.5 -> 4" },
		{ SC_SHAPES, 14, F_CORNER, "triangle corner moved 0.5" },
		{ SC_SHAPES, 10, F_RADIUS, "circle radius 80 -> 80.5" },
		{ SC_CLIP, 5, F_CLIP, "clip moved 1 unit" },
		{ SC_CLIP, 13, F_OPACITY, "opacity 0.5 -> 0.52" },
		{ SC_IMAGES, 1, F_TEXEL, "texel coordinates moved 1/4 texel" },
		{ SC_IMAGES, 8, F_WEIGHT, "SDF weight 24 -> 26" },
		{ SC_VIDEO, 0, F_MATRIX, "BT.709 drawn as BT.601" },
	};
	static sop changed[64];
	size_t i;

	printf("negative controls (planted faults the oracle must catch, 1080p):\n");
	for (i = 0; i < sizeof(faults) / sizeof(faults[0]); i++) {
		int n;
		const sop *o = scene_ops(faults[i].scene, &n);
		long beyond;
		double worst;
		const double tol = faults[i].scene == SC_IMAGES || faults[i].scene == SC_VIDEO ? TOL_TEX : TOL_SHAPE;

		memcpy(changed, o, sizeof(sop) * (size_t)n);
		plant(changed, &faults[i]);
		render_ops(scene_clear(faults[i].scene), changed, n);
		worst = compare_frame(scene_name(faults[i].scene), o, n, scene_clear(faults[i].scene), tol, &beyond, 0);
		check(beyond > 0, "planted: %-34s caught: %ld values beyond, worst %.2f / 255", faults[i].what, beyond,
		      worst * 255);
	}
}

/* ==== the draw list's cost ===================================================================================== */
static void perf(void)
{
	int64_t best = 1 << 30;
	int k, i;

	for (k = 0; k < 50; k++) {
		int64_t t0, d;

		mp_r_begin(0x0B1020FFu);
		t0 = mp_time_us();
		for (i = 0; i < 1000; i++) {
			const float x = (float)(i % 40) * 46.0f, y = (float)(i / 40) * 40.0f;
			mp_rect r = { x, y, 40.0f, 32.0f };

			switch (i % 4) {
			case 0:
			case 1: mp_text_draw(MP_FONT_REGULAR, 28.0f, x, y + 24.0f, 0xF4F7FBFFu, "a"); break;
			case 2: mp_r_rect(r, 8.0f, 0x151E33FFu, 0x1B2540FFu); break;
			default: mp_r_rect_soft(r, 8.0f, 6.0f, 0x00000060u); break;
			}
		}
		d = mp_time_us() - t0;
		mp_r_end();
		if (d < best)
			best = d;
	}
	{
		mp_rstats st;

		mp_r_stats(&st);
		check(st.quads == 1000 && st.dropped == 0 && best < 300,
		      "1000 quads built in %lld us (best of 50, Mac; %d quads, %d batches; the PPU's: the PS3 program's log)",
		      (long long)best, st.quads, st.batches);
	}
}

/* ==== garbage in =============================================================================================== */
/* calls with NaN / infinite / huge / negative arguments, NULL pointers, malformed UTF-8, overflowing stacks. Nothing
   may crash: this runs under AddressSanitizer and UndefinedBehaviorSanitizer (out/mac_test_san --garbage), every
   report fatal. Geometry that is not there (a NaN or infinite position or size, a negative size, a non-finite soft
   edge or stroke, an unusable texture or picture) must draw nothing: the frame comes out bit for bit as without it.
   Parameters that are clamped (a radius beyond the half size, an opacity above 1, a tracking that throws the later
   glyphs away, a clip beyond the screen) may draw, but the frame must stay sound: every value finite and in 0 .. 1. */
static const mp_rect bad_rects[] = { { NAN, 0, 10, 10 }, { 0, NAN, 10, 10 }, { 0, 0, NAN, 10 }, { 0, 0, 10, NAN },
                                     { INFINITY, 0, 10, 10 }, { 0, 0, 10, -INFINITY }, { -INFINITY, 0, INFINITY, 10 },
                                     { 0, 0, -5, 10 }, { 0, 0, 10, -5 }, { 1e30f, 1e30f, 1e30f, 1e30f },
                                     { -1e30f, -1e30f, 1e30f, 1e30f }, { 0, 0, 0, 0 } };
static const float bad_vals[] = { NAN, INFINITY, -INFINITY, 1e30f, -1e30f };

static void garbage_nothing(void)
{
	const mp_rect good = { 100, 100, 200, 100 };
	const mp_video_planes *pic = scene_picture(0);
	mp_video_planes vp;
	int i, k;

	for (i = 0; i < (int)(sizeof(bad_rects) / sizeof(bad_rects[0])); i++) {
		const mp_rect b = bad_rects[i];

		mp_r_rect(b, 8, 0xFF0000FFu, 0x00FF00FFu);
		mp_r_rect_soft(b, 8, 20, 0xFF0000FFu);
		mp_r_rect_stroke(b, 8, 3, 0xFF0000FFu);
		mp_r_image(b, NULL, 0, 0, 1, 1, 0xFFFFFFFFu);
		mp_r_video(b, pic);
		mp_text_draw_in(MP_FONT_REGULAR, 32, b, MP_ALIGN_CENTER, 0xFFFFFFFFu, "Garbage \x80\xC3");
	}
	for (k = 0; k < (int)(sizeof(bad_vals) / sizeof(bad_vals[0])); k++) {
		const float v = bad_vals[k];

		if (!(fabsf(v) < 1e6f)) {                  /* (positions and sizes) */
			mp_r_circle(v, 100, 50, 0, 0xFF0000FFu);
			mp_r_circle(100, v, 50, 0, 0xFF0000FFu);
			mp_r_triangle(v, 0, 100, 0, 50, 80, 0xFF0000FFu);
			mp_r_triangle(0, 0, 100, 0, 50, v, 0xFF0000FFu);
			mp_text_draw(MP_FONT_REGULAR, v, 100, 100, 0xFFFFFFFFu, "x");
			mp_text_draw(MP_FONT_REGULAR, 32, v, 100, 0xFFFFFFFFu, "x");
			mp_text_draw(MP_FONT_REGULAR, 32, 100, v, 0xFFFFFFFFu, "x");
			mp_r_video((mp_rect){ v, 0, 100, 100 }, pic);
		}
		if (v != v || isinf(v)) {                  /* (soft edges and strokes not finite) */
			mp_r_rect_soft(good, 8, v, 0xFF0000FFu);
			mp_r_rect_stroke(good, 8, v, 0xFF0000FFu);
			mp_r_circle(100, 100, 50, v, 0xFF0000FFu);
			mp_r_sdf(good, NULL, 0, 0, 1, 1, 0xFFFFFFFFu, v, 0);
		}
	}
	mp_r_triangle(0, 0, 100, 0, 200, 0, 0xFF0000FFu);                 /* on one line */
	mp_r_circle(100, 100, -10, 0, 0xFF0000FFu);
	mp_text_draw(-1, 32, 100, 100, 0xFFFFFFFFu, "x");
	mp_text_draw(MP_FONT_COUNT, 32, 100, 100, 0xFFFFFFFFu, "x");
	mp_text_draw(MP_FONT_REGULAR, 32, 100, 100, 0xFFFFFFFFu, NULL);
	mp_text_draw(MP_FONT_REGULAR, -3, 100, 100, 0xFFFFFFFFu, "x");
	mp_text_draw(MP_FONT_REGULAR, 32, 100, 100, 0xFFFFFF00u, "x");    /* (transparent) */
	/* stacks beyond 16 entries, pops without pushes, an empty clip, opacity 0 */
	for (i = 0; i < 20; i++) {
		mp_r_push_clip((mp_rect){ 0, 0, 0, 0 });
		mp_r_push_opacity(0.0f);
	}
	mp_r_rect((mp_rect){ 0, 0, 1920, 1080 }, 0, 0xFF0000FFu, 0xFF0000FFu);
	for (i = 0; i < 20; i++) {
		mp_r_pop_clip();
		mp_r_pop_opacity();
	}
	for (i = 0; i < 5; i++) {
		mp_r_push_clip(bad_rects[i]);              /* (a clip of NaN / no extent) */
		mp_r_rect((mp_rect){ 0, 0, 1920, 1080 }, 0, 0xFF0000FFu, 0xFF0000FFu);
		mp_r_pop_clip();
	}
	mp_r_push_opacity(NAN);
	mp_r_rect((mp_rect){ 0, 0, 1920, 1080 }, 0, 0xFF0000FFu, 0xFF0000FFu);
	mp_r_pop_opacity();
	/* pictures that cannot be drawn, textures that cannot be made */
	mp_r_video((mp_rect){ 0, 0, 100, 100 }, NULL);
	memset(&vp, 0, sizeof(vp));
	mp_r_video((mp_rect){ 0, 0, 100, 100 }, &vp);
	vp = *pic;
	vp.stride_y = vp.width - 1;
	mp_r_video((mp_rect){ 0, 0, 100, 100 }, &vp);
	vp = *pic;
	vp.width = 100000;
	mp_r_video((mp_rect){ 0, 0, 100, 100 }, &vp);
	(void)mp_tex_create(-1, 10, MP_TEX_A8, "x");
	(void)mp_tex_create(10, 10, 77, "x");
	(void)mp_tex_create(10, 10, MP_TEX_A8, NULL);
	mp_tex_free(NULL);
	(void)mp_text_width(MP_FONT_REGULAR, NAN, "abc");
}

static void garbage_clamped(void)
{
	const mp_rect good = { 100, 100, 200, 100 };
	int i, k;

	for (k = 0; k < (int)(sizeof(bad_vals) / sizeof(bad_vals[0])); k++) {
		const float v = bad_vals[k];

		mp_r_rect(good, v, 0xFF0000FFu, 0xFF0000FFu);
		mp_r_rect_soft(good, 8, fabsf(v) < RS_BIG ? v : 1e4f, 0xFF00007Fu);
		mp_r_rect_stroke(good, v, 2, 0xFF0000FFu);
		mp_r_circle(100, 100, 50, fabsf(v) < RS_BIG ? v : 5e3f, 0xFF00007Fu);
		mp_text_draw_tracked(MP_FONT_REGULAR, 32, v, 100, 100, 0xFFFFFFFFu, "xyz");
		mp_r_push_opacity(v);
		mp_r_rect((mp_rect){ 0, 0, 10, 10 }, 0, 0xFF0000FFu, 0xFF0000FFu);
		mp_r_pop_opacity();
	}
	for (i = 5; i < (int)(sizeof(bad_rects) / sizeof(bad_rects[0])); i++) {
		mp_r_push_clip(bad_rects[i]);
		mp_r_rect((mp_rect){ 0, 0, 1920, 1080 }, 0, 0x00FF0040u, 0x00FF0040u);
		mp_r_pop_clip();
	}
	mp_r_triangle(0, 0, 1e30f, 0, 50, 1e30f, 0xFF0000FFu);
	mp_r_triangle(0, 0, 4000, 1, 0, 2, 0xFF0000FFu);                   /* a needle */
}

static void garbage_check(void)
{
	static float clean[1920 * 1080 * 4];
	const size_t n4 = 4 * (size_t)D.W * (size_t)D.H;
	int n;
	const sop *o = scene_ops(SC_SHAPES, &n);
	const float *f;
	size_t i;
	long bad = 0;

	render_ops(scene_clear(SC_SHAPES), o, n);
	memcpy(clean, frame(), sizeof(float) * n4);
	mp_r_begin(scene_clear(SC_SHAPES));
	garbage_nothing();
	scene_draw_ops(o, n);
	garbage_nothing();
	mp_r_end();
	f = frame();
	check(memcmp(clean, f, sizeof(float) * n4) == 0,
	      "garbage in, nothing out (NaN / infinite / 1e30 / negative geometry, NULL, bad UTF-8, empty clips, stacks "
	      "overflowed): the frame bit for bit unchanged");
	mp_r_begin(scene_clear(SC_SHAPES));
	garbage_clamped();
	scene_draw_ops(o, n);
	garbage_clamped();
	mp_r_end();
	f = frame();
	for (i = 0; i < n4; i++)
		bad += !(f[i] >= 0.0f && f[i] <= 1.0f + 1e-6f);
	check(bad == 0, "clamped parameters (radius / opacity / tracking / clip beyond reason): the frame sound, %ld values "
	      "not finite or out of 0 .. 1", bad);
}

/* ==== main ===================================================================================================== */
static int setup(int w, int h)
{
	mp_soft_set_display(w, h);
	if (mp_render_init() != 0 || mp_font_init() != 0 || scene_setup() != 0)
		return -1;
	D.W = w;
	D.H = h;
	D.sx = w / 1920.0;
	D.sy = h / 1080.0;
	D.s = fmin(D.sx, D.sy);
	return 0;
}

static void teardown(void)
{
	scene_teardown();
	mp_font_shutdown();
	mp_render_shutdown();
}

int main(int argc, char **argv)
{
	static const int sizes[2][2] = { { 1920, 1080 }, { 1280, 720 } };
	int z, s;

	if (argc == 2 && !strcmp(argv[1], "--garbage")) {
		if (setup(1920, 1080) != 0)
			return 1;
		garbage_check();
		teardown();
		printf(failures ? "GARBAGE FAILED\n" : "garbage in: ok\n");
		return failures ? 1 : 0;
	}
	if (argc != 2 || FT_Init_FreeType(&ftlib) || FT_New_Face(ftlib, argv[1], 0, &ftface)) {
		fprintf(stderr, "usage: mac_test Lato-Regular.ttf | --garbage\n");
		return 2;
	}
	for (z = 0; z < 2; z++) {
		if (setup(sizes[z][0], sizes[z][1]) != 0) {
			printf("RENDER MAC FAILED: no renderer at %dx%d\n", sizes[z][0], sizes[z][1]);
			return 1;
		}
		printf("== %d x %d\n", D.W, D.H);
		for (s = 0; s < SC_COUNT; s++) {
			int n;
			const sop *o = scene_ops(s, &n);

			render_ops(scene_clear(s), o, n);
			write_png(scene_name(s));
			if (s == SC_SHAPES || s == SC_CLIP || s == SC_IMAGES || s == SC_VIDEO) {
				long beyond;
				const double tol = s == SC_IMAGES || s == SC_VIDEO ? TOL_TEX : TOL_SHAPE;
				const double worst = compare_frame(scene_name(s), o, n, scene_clear(s), tol, &beyond, 1);

				check(beyond == 0, "%s %dx%d: every pixel as the oracle (worst %.3f / 255, tolerance %.1f / 255)",
				      scene_name(s), D.W, D.H, worst * 255, tol * 255);
				if (z == 0)
					probes_1080(s);
			}
			if (s == SC_UI || s == SC_SHAPES) {
				/* information: the fragment work of the frame (instructions: the programs' lengths, rsxsim's count) */
				static const char *const pn[MP_PROG_COUNT] = { "FILL", "SHAPE", "RGBA", "A8", "SDF", "YUV" };
				static const int len[MP_PROG_COUNT] = { 4, 26, 2, 2, 7, 9 };
				long px[MP_PROG_COUNT];
				double work = 0;
				int p;

				mp_soft_fill(px);
				printf("        fill of %s %dx%d:", scene_name(s), D.W, D.H);
				for (p = 0; p < MP_PROG_COUNT; p++) {
					if (px[p])
						printf(" %s %.2f Mpx", pn[p], px[p] / 1e6);
					work += (double)px[p] * len[p];
				}
				printf(" = %.1f M fragment instructions (%.1f screens of SHAPE)\n", work / 1e6,
				       work / (26.0 * D.W * D.H));
			}
			if (s == SC_TEXT) {
				text_checks(0);
				if (z == 0)
					text_checks(1);
			}
		}
		if (z == 0) {
			negative_controls();
			perf();
		}
		teardown();
	}
	if (failures) {
		printf("RENDER MAC FAILED: %d of %d checks\n", failures, checks);
		return 1;
	}
	printf("%d checks passed\nRENDER MAC OK\n", checks);
	return 0;
}
