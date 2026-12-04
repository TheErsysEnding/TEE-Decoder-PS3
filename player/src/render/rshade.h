/* rshade.h - TEE Media Player PS3: the renderer's per-pixel arithmetic, written down ONCE.

   Both backends follow this file: the Mac's software rasterizer (src/plat/mac/render_soft.c) calls these functions
   for every pixel, and the RSX's fragment programs (player/ps3/shaders, one .fpasm each) are the same steps
   instruction by instruction (each program names the function it follows; tests/render/rsxsim.c runs the assembled
   programs and compares them with these functions). Change a formula here and in its program together.

   The draw list is made of quads, axis-aligned in display pixels, four vertices each (mp_rvtx). The vertex program
   passes five four-float attributes (TEX0 .. TEX4) to the fragment program; the rasterizer interpolates them
   linearly over the quad, and every attribute the core writes is an affine function of the position (or constant),
   so the interpolated value at a pixel's centre (i + 0.5, j + 0.5) is exact on both backends. What the attributes
   hold depends on the program (MP_PROG_*):

     FILL   t0 = (-, -, g, -)          g: the gradient's parameter (0 at the rectangle's top, 1 at its bottom)
            t3 = top colour, t4 = bottom colour (premultiplied, the opacity multiplied in)
     SHAPE  t0 = (px, py, g, -)        p: the pixel's position relative to the rounded rectangle's centre
            t1 = (hx, hy, r, iw)       half size, corner radius (<= min(hx, hy)), 1 / the edge's width
            t2 = (e0, e1, e2, s)       a triangle's three edge distances (> 0 outside), the stroke's width
            t3, t4 as FILL
     RGBA   t0 = (u, v, -, -)          texel coordinates (unnormalised: 0 .. width); t3 = tint (premultiplied)
     A8     t0 = (u, v, -, -)          t3 = tint
     SDF    t0 = (u, v, -, -)          t1 = (k, b, -, -): coverage ramp sat(texel * k + b); t3 = tint
     YUV    t0 = (uy, vy, uc, vc)      luma and chroma texel coordinates; t1 / t2 / t4 = the R / G / B rows
            (coefficients of Y, U, V and 1, texels 0 .. 1), t3 = (o, o, o, o) the opacity

   Colours leave the programs premultiplied; blending is "source over": dst = src + dst * (1 - src.a).

   Coverage: a signed distance d in display pixels (< 0 inside) becomes coverage over an edge of width W (1 display
   pixel for antialiasing, or the soft edge) as  t = sat(0.5 - d / W),  coverage = t * t * (3 - 2 t)  (a smoothstep:
   half coverage on the edge, symmetric, so two abutting edges add up to 1).

   Unused parts: a rounded rectangle's triangle edges are -RS_BIG (never the maximum), a triangle's rectangle is
   RS_BIG large (its distance is about -RS_BIG), a fill's stroke is RS_BIG (the ring is the whole shape). */
#ifndef RSHADE_H
#define RSHADE_H

#include <math.h>
#include <stdint.h>

#define RS_BIG 100000.0f
#define RS_TINY 1e-12f          /* RSQ's argument is never 0 (rsq(0) = inf, 0 * inf = NaN) */

/* the vertex the backends draw: 22 floats, 88 bytes (attribute offsets 0, 8, 24, 40, 56, 72) */
typedef struct {
	float x, y;                           /* ATTR0: display pixels, origin top left */
	float t0[4], t1[4], t2[4], t3[4], t4[4];   /* ATTR8 .. ATTR12 -> TEX0 .. TEX4 */
} mp_rvtx;

/* ---- the instructions' arithmetic ------------------------------------------------------------------------------- */
static inline float rs_sat(float v)                   /* _SAT */
{
	return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v);
}

static inline float rs_max(float a, float b)          /* MAX */
{
	return a > b ? a : b;
}

static inline float rs_min(float a, float b)          /* MIN */
{
	return a < b ? a : b;
}

static inline float rs_rsq(float v)                   /* RSQ: 1 / sqrt(|v|) */
{
	return 1.0f / sqrtf(fabsf(v));
}

/* ---- coverage --------------------------------------------------------------------------------------------------- */
/* t * t * (3 - 2 t) for t in 0 .. 1:  MADR a, t, -2, 3;  MULR b, t, t;  MULR c, a, b */
static inline float rs_smooth(float t)
{
	const float a = t * -2.0f + 3.0f, b = t * t;

	return a * b;
}

/* the coverage of distance d (display pixels, < 0 inside) over an edge of width 1 / iw:  MADR_SAT t, -d, iw, 0.5 */
static inline float rs_cover(float d, float iw)
{
	return rs_smooth(rs_sat(-d * iw + 0.5f));
}

/* ---- distances -------------------------------------------------------------------------------------------------- */
/* a rounded rectangle centred at 0: half size (hx, hy), corner radius r (0 <= r <= min(hx, hy)); exact everywhere:
   q = |p| - h + r;  d = length(max(q, 0)) + min(max(q.x, q.y), 0) - r */
static inline float rs_rrect(float px, float py, float hx, float hy, float r)
{
	const float qx = (fabsf(px) - hx) + r, qy = (fabsf(py) - hy) + r;   /* ADDR q, |p|, -h;  ADDR q, q, r */
	const float mx = rs_max(qx, 0.0f), my = rs_max(qy, 0.0f);           /* MAXR m, q, 0 */
	const float l2 = mx * mx + my * my;                                 /* DP2R */
	const float rq = rs_rsq(rs_max(l2, RS_TINY));                       /* MAXR, RSQR */
	const float in = rs_min(rs_max(qx, qy), 0.0f);                      /* MAXR, MINR */

	return (l2 * rq + in) - r;                                          /* MADR, ADDR */
}

/* a triangle's distance (approximate outside its corners): the largest of its edges' signed distances */
static inline float rs_tri(float e0, float e1, float e2)
{
	return rs_max(rs_max(e0, e1), e2);
}

/* the ring of width s inside the edge of a shape with distance d (s = RS_BIG: the shape itself) */
static inline float rs_ring(float d, float s)
{
	return rs_max(d, -d - s);                                           /* ADDR x, -d, -s;  MAXR */
}

/* ---- the programs ----------------------------------------------------------------------------------------------- */
/* the vertical gradient: top + (bottom - top) * sat(g)   (FILL and SHAPE share these instructions:
   MOVR_SAT k, g;  ADDR c, bottom, -top;  MADR c, c, k, top) */
static inline void rs_gradient(const float top[4], const float bot[4], float g, float out[4])
{
	const float k = rs_sat(g);
	int i;

	for (i = 0; i < 4; i++)
		out[i] = (bot[i] - top[i]) * k + top[i];
}

/* FILL (fill.fpasm): the gradient alone - the inside of a large shape where the coverage is exactly 1 */
static inline void rs_prog_fill(const mp_rvtx *v, float out[4])
{
	rs_gradient(v->t3, v->t4, v->t0[2], out);
}

/* SHAPE (shape.fpasm): rounded rectangle or triangle, gradient, soft edge, stroke */
static inline void rs_prog_shape(const mp_rvtx *v, float out[4])
{
	float d = rs_rrect(v->t0[0], v->t0[1], v->t1[0], v->t1[1], v->t1[2]);
	float cov, col[4];
	int i;

	d = rs_max(d, rs_tri(v->t2[0], v->t2[1], v->t2[2]));
	d = rs_ring(d, v->t2[3]);
	cov = rs_cover(d, v->t1[3]);
	rs_gradient(v->t3, v->t4, v->t0[2], col);
	for (i = 0; i < 4; i++)
		out[i] = col[i] * cov;
}

/* RGBA (rgba.fpasm): a premultiplied texel times the tint */
static inline void rs_prog_rgba(const mp_rvtx *v, const float texel[4], float out[4])
{
	int i;

	for (i = 0; i < 4; i++)
		out[i] = texel[i] * v->t3[i];
}

/* A8 (a8.fpasm): the tint times the texel's value */
static inline void rs_prog_a8(const mp_rvtx *v, float texel, float out[4])
{
	int i;

	for (i = 0; i < 4; i++)
		out[i] = v->t3[i] * texel;
}

/* SDF (sdf.fpasm): a signed-distance texel (128 / 255 = the edge) -> coverage -> tint */
static inline void rs_prog_sdf(const mp_rvtx *v, float texel, float out[4])
{
	const float cov = rs_smooth(rs_sat(texel * v->t1[0] + v->t1[1]));
	int i;

	for (i = 0; i < 4; i++)
		out[i] = v->t3[i] * cov;
}

/* YUV (yuv.fpasm): three texels -> RGB by the rows' dot products with (y, u, v, 1), clamped, times the opacity */
static inline void rs_prog_yuv(const mp_rvtx *v, float y, float u, float w, float out[4])
{
	const float r = rs_sat(y * v->t1[0] + u * v->t1[1] + w * v->t1[2] + v->t1[3]);
	const float g = rs_sat(y * v->t2[0] + u * v->t2[1] + w * v->t2[2] + v->t2[3]);
	const float b = rs_sat(y * v->t4[0] + u * v->t4[1] + w * v->t4[2] + v->t4[3]);

	out[0] = r * v->t3[0];
	out[1] = g * v->t3[1];
	out[2] = b * v->t3[2];
	out[3] = v->t3[3];
}

/* ---- shared helpers of the backends ----------------------------------------------------------------------------- */
/* a colour channel premultiplied by alpha, 8 bits, rounded: what both backends store for an RGBA8 texture */
static inline uint8_t rs_premul8(uint8_t c, uint8_t a)
{
	return (uint8_t)(((unsigned)c * a + 127u) / 255u);
}

/* source over, premultiplied */
static inline void rs_blend(float dst[4], const float src[4])
{
	const float k = 1.0f - src[3];

	dst[0] = src[0] + dst[0] * k;
	dst[1] = src[1] + dst[1] * k;
	dst[2] = src[2] + dst[2] * k;
	dst[3] = src[3] + dst[3] * k;
}

#endif
