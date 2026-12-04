/* The pixel math of the H.264 reconstruction, plain C (the reference; the SPU program has SIMD
   versions that must give the same bytes). Clause numbers refer to ITU-T H.264 (8-bit 4:2:0). */
#ifndef RECON_KERNELS_H
#define RECON_KERNELS_H

#include <stdint.h>

#include "recon_tables.h"

static inline int rk_clip1(int x)
{
	return x < 0 ? 0 : x > 255 ? 255 : x;
}

static inline int rk_clip3(int lo, int hi, int x)
{
	return x < lo ? lo : x > hi ? hi : x;
}

static inline int rk_abs(int x)
{
	return x < 0 ? -x : x;
}

/* ---- dequantisation (8.5.12.1, flat scaling lists) and inverse transforms (8.5.12.2, 8.5.13.2) ---- */

/* 4x4 block, coefficients in scan order -> raster d[16]; start = 1 for AC blocks (d[0] is filled by
   the caller from the DC transform) */
static inline void rk_dequant4(int32_t d[16], const int16_t *scan, int qp, int start)
{
	int i, qd = qp / 6, qm = qp % 6;

	for (i = start; i < 16; i++) {
		int r = zigzag4[i], x = r & 3, y = r >> 2;
		int cls = ((x & 1) == 0 && (y & 1) == 0) ? 0 : ((x & 1) && (y & 1)) ? 1 : 2;

		d[r] = (scan[i] * dq4_v[qm][cls]) << qd;
	}
}

static inline int rk_class8(int x, int y)
{
	if ((x & 3) == 0 && (y & 3) == 0)
		return 0;
	if ((x & 1) && (y & 1))
		return 1;
	if ((x & 3) == 2 && (y & 3) == 2)
		return 2;
	if (((x & 3) == 0 && (y & 1)) || ((x & 1) && (y & 3) == 0))
		return 3;
	if (((x & 3) == 0 && (y & 3) == 2) || ((x & 3) == 2 && (y & 3) == 0))
		return 4;
	return 5;
}

/* 8x8: LevelScale8x8 = 16 * normAdjust8x8 */
static inline void rk_dequant8(int32_t d[64], const int16_t *scan, int qp)
{
	int i, qd = qp / 6, qm = qp % 6;

	for (i = 0; i < 64; i++) {
		int r = zigzag8[i];
		int32_t c = scan[i] * 16 * dq8_v[qm][rk_class8(r & 7, r >> 3)];

		if (qp >= 36)
			d[r] = (c << (qd - 6 + 0)) ;   /* (c << qd) >> 6 with qd >= 6: exact */
		else
			d[r] = (c + (1 << (5 - qd))) >> (6 - qd);
	}
}

/* Intra16x16 luma DC (8.5.10): scan -> 4x4, Hadamard, scaling; dc[i] = DC of the 4x4 block at raster i */
static inline void rk_luma_dc(int32_t dc[16], const int16_t *scan, int qp)
{
	int32_t c[16], f[16], t[16];
	int i, k, qd = qp / 6, ls = 16 * dq4_v[qp % 6][0];

	for (i = 0; i < 16; i++)
		c[zigzag4[i]] = scan[i];
	for (i = 0; i < 4; i++) {        /* rows */
		int32_t a = c[i * 4], b = c[i * 4 + 1], cc = c[i * 4 + 2], d = c[i * 4 + 3];

		t[i * 4 + 0] = a + b + cc + d;
		t[i * 4 + 1] = a + b - cc - d;
		t[i * 4 + 2] = a - b - cc + d;
		t[i * 4 + 3] = a - b + cc - d;
	}
	for (k = 0; k < 4; k++) {        /* columns */
		int32_t a = t[k], b = t[4 + k], cc = t[8 + k], d = t[12 + k];

		f[k] = a + b + cc + d;
		f[4 + k] = a + b - cc - d;
		f[8 + k] = a - b - cc + d;
		f[12 + k] = a - b + cc - d;
	}
	for (i = 0; i < 16; i++) {
		if (qp >= 36)
			dc[i] = (f[i] * ls) << (qd - 6);
		else
			dc[i] = (f[i] * ls + (1 << (5 - qd))) >> (6 - qd);
	}
}

/* chroma DC 4:2:0 (8.5.11): c0..c3 in raster order of the 2x2 */
static inline void rk_chroma_dc(int32_t dc[4], const int16_t *c, int qpc)
{
	int32_t f0 = c[0] + c[1] + c[2] + c[3], f1 = c[0] - c[1] + c[2] - c[3];
	int32_t f2 = c[0] + c[1] - c[2] - c[3], f3 = c[0] - c[1] - c[2] + c[3];
	int ls = 16 * dq4_v[qpc % 6][0], qd = qpc / 6;

	dc[0] = ((f0 * ls) << qd) >> 5;
	dc[1] = ((f1 * ls) << qd) >> 5;
	dc[2] = ((f2 * ls) << qd) >> 5;
	dc[3] = ((f3 * ls) << qd) >> 5;
}

/* 4x4 inverse transform of d (raster), added to dst */
static inline void rk_idct4_add(uint8_t *dst, int stride, const int32_t d[16])
{
	int32_t t[16];
	int i;

	for (i = 0; i < 4; i++) {
		const int32_t *s = d + i * 4;
		int32_t e0 = s[0] + s[2], e1 = s[0] - s[2], e2 = (s[1] >> 1) - s[3], e3 = s[1] + (s[3] >> 1);

		t[i * 4 + 0] = e0 + e3;
		t[i * 4 + 1] = e1 + e2;
		t[i * 4 + 2] = e1 - e2;
		t[i * 4 + 3] = e0 - e3;
	}
	for (i = 0; i < 4; i++) {
		int32_t g0 = t[i], g1 = t[4 + i], g2 = t[8 + i], g3 = t[12 + i];
		int32_t e0 = g0 + g2, e1 = g0 - g2, e2 = (g1 >> 1) - g3, e3 = g1 + (g3 >> 1);
		int32_t h[4] = { e0 + e3, e1 + e2, e1 - e2, e0 - e3 };
		int k;

		for (k = 0; k < 4; k++)
			dst[k * stride + i] = (uint8_t)rk_clip1(dst[k * stride + i] + ((h[k] + 32) >> 6));
	}
}

static inline void rk_idct8_1d(int32_t *o, const int32_t *s, int step)
{
	int32_t d0 = s[0], d1 = s[step], d2 = s[2 * step], d3 = s[3 * step], d4 = s[4 * step], d5 = s[5 * step];
	int32_t d6 = s[6 * step], d7 = s[7 * step];
	int32_t e0 = d0 + d4, e1 = -d3 + d5 - d7 - (d7 >> 1), e2 = d0 - d4, e3 = d1 + d7 - d3 - (d3 >> 1);
	int32_t e4 = (d2 >> 1) - d6, e5 = -d1 + d7 + d5 + (d5 >> 1), e6 = d2 + (d6 >> 1), e7 = d3 + d5 + d1 + (d1 >> 1);
	int32_t f0 = e0 + e6, f1 = e1 + (e7 >> 2), f2 = e2 + e4, f3 = e3 + (e5 >> 2);
	int32_t f4 = e2 - e4, f5 = (e3 >> 2) - e5, f6 = e0 - e6, f7 = e7 - (e1 >> 2);

	o[0] = f0 + f7;
	o[step] = f2 + f5;
	o[2 * step] = f4 + f3;
	o[3 * step] = f6 + f1;
	o[4 * step] = f6 - f1;
	o[5 * step] = f4 - f3;
	o[6 * step] = f2 - f5;
	o[7 * step] = f0 - f7;
}

static inline void rk_idct8_add(uint8_t *dst, int stride, const int32_t d[64])
{
	int32_t t[64], m[64];
	int i, k;

	for (i = 0; i < 8; i++)
		rk_idct8_1d(t + i * 8, d + i * 8, 1);
	for (i = 0; i < 8; i++)
		rk_idct8_1d(m + i, t + i, 8);
	for (k = 0; k < 8; k++)
		for (i = 0; i < 8; i++)
			dst[k * stride + i] = (uint8_t)rk_clip1(dst[k * stride + i] + ((m[k * 8 + i] + 32) >> 6));
}

/* a residual 4x4 block from its scan-order levels (scan NULL: DC only), added to dst; has_dc: d[0] = dc
   (Intra16x16 and chroma AC blocks) */
static inline void rk_resid4(uint8_t *dst, int stride, const int16_t *scan, int qp, int has_dc, int32_t dc)
{
	int32_t d[16];
	int i;

	for (i = 0; i < 16; i++)
		d[i] = 0;
	if (scan)
		rk_dequant4(d, scan, qp, has_dc ? 1 : 0);
	if (has_dc)
		d[0] = dc;
	rk_idct4_add(dst, stride, d);
}

static inline void rk_resid8(uint8_t *dst, int stride, const int16_t *scan, int qp)
{
	int32_t d[64];

	rk_dequant8(d, scan, qp);
	rk_idct8_add(dst, stride, d);
}

/* ---- motion compensation on a fetched region (8.4.2.2) ------------------------------------------------- */

static inline int rk_tap6(int a, int b, int c, int d, int e, int f)
{
	return a - 5 * b + 20 * c + 20 * d - 5 * e + f;
}

/* luma w x h at fraction (fx, fy); src: the region's top-left = 2 left of / above the block's integer
   position, (w + 5) x (h + 5) samples */
static inline void rk_mc_luma(uint8_t *dst, int ds, const uint8_t *src, int ss, int w, int h, int fx, int fy)
{
	int x, y;

#define S(X, Y) src[((Y) + 2) * ss + (X) + 2]
#define B1(X, Y) rk_tap6(S((X) - 2, Y), S((X) - 1, Y), S(X, Y), S((X) + 1, Y), S((X) + 2, Y), S((X) + 3, Y))
#define H1(X, Y) rk_tap6(S(X, (Y) - 2), S(X, (Y) - 1), S(X, Y), S(X, (Y) + 1), S(X, (Y) + 2), S(X, (Y) + 3))
	for (y = 0; y < h; y++)
		for (x = 0; x < w; x++) {
			int G = S(x, y), v, b, hh, j, m, s;

			if (fx == 0 && fy == 0) {
				dst[y * ds + x] = (uint8_t)G;
				continue;
			}
			b = rk_clip1((B1(x, y) + 16) >> 5);
			hh = rk_clip1((H1(x, y) + 16) >> 5);
			if (fy == 0)
				v = fx == 1 ? (G + b + 1) >> 1 : fx == 2 ? b : (S(x + 1, y) + b + 1) >> 1;
			else if (fx == 0)
				v = fy == 1 ? (G + hh + 1) >> 1 : fy == 2 ? hh : (S(x, y + 1) + hh + 1) >> 1;
			else {
				int j1 = rk_tap6(B1(x, y - 2), B1(x, y - 1), B1(x, y), B1(x, y + 1), B1(x, y + 2), B1(x, y + 3));

				j = rk_clip1((j1 + 512) >> 10);
				m = rk_clip1((H1(x + 1, y) + 16) >> 5);
				s = rk_clip1((B1(x, y + 1) + 16) >> 5);
				switch (fx * 4 + fy) {
				case 1 * 4 + 1: v = (b + hh + 1) >> 1; break;
				case 3 * 4 + 1: v = (b + m + 1) >> 1; break;
				case 1 * 4 + 3: v = (hh + s + 1) >> 1; break;
				case 3 * 4 + 3: v = (m + s + 1) >> 1; break;
				case 2 * 4 + 1: v = (b + j + 1) >> 1; break;
				case 2 * 4 + 3: v = (j + s + 1) >> 1; break;
				case 1 * 4 + 2: v = (hh + j + 1) >> 1; break;
				case 3 * 4 + 2: v = (j + m + 1) >> 1; break;
				default: v = j; break;
				}
			}
			dst[y * ds + x] = (uint8_t)v;
		}
#undef S
#undef B1
#undef H1
}

/* chroma w x h at fraction (fx, fy) in eighths; src: the block's integer position, (w + 1) x (h + 1) */
static inline void rk_mc_chroma(uint8_t *dst, int ds, const uint8_t *src, int ss, int w, int h, int fx, int fy)
{
	int x, y, a = (8 - fx) * (8 - fy), b = fx * (8 - fy), c = (8 - fx) * fy, d = fx * fy;

	for (y = 0; y < h; y++)
		for (x = 0; x < w; x++)
			dst[y * ds + x] = (uint8_t)((a * src[y * ss + x] + b * src[y * ss + x + 1] + c * src[(y + 1) * ss + x] +
			                             d * src[(y + 1) * ss + x + 1] + 32) >> 6);
}

/* ---- weighted sample prediction (8.4.2.3): the final w x h prediction from one or two predictions a, b
   (stride ss) into dst (stride ds) ---------------------------------------------------------------------- */

static inline void rk_pred_copy(uint8_t *dst, int ds, const uint8_t *a, int ss, int w, int h)
{
	int x, y;

	for (y = 0; y < h; y++)
		for (x = 0; x < w; x++)
			dst[y * ds + x] = a[y * ss + x];
}

static inline void rk_pred_avg(uint8_t *dst, int ds, const uint8_t *a, const uint8_t *b, int ss, int w, int h)
{
	int x, y;

	for (y = 0; y < h; y++)
		for (x = 0; x < w; x++)
			dst[y * ds + x] = (uint8_t)((a[y * ss + x] + b[y * ss + x] + 1) >> 1);
}

/* explicit and implicit (logwd 5, o 0) bi-prediction */
static inline void rk_pred_bi(uint8_t *dst, int ds, const uint8_t *a, const uint8_t *b, int ss, int w, int h, int w0, int w1,
                              int logwd, int o)
{
	int x, y;

	for (y = 0; y < h; y++)
		for (x = 0; x < w; x++)
			dst[y * ds + x] = (uint8_t)rk_clip1(((a[y * ss + x] * w0 + b[y * ss + x] * w1 + (1 << logwd)) >> (logwd + 1)) + o);
}

/* explicit uni-prediction */
static inline void rk_pred_uni(uint8_t *dst, int ds, const uint8_t *a, int ss, int w, int h, int wt, int logwd, int o)
{
	int x, y;

	for (y = 0; y < h; y++)
		for (x = 0; x < w; x++) {
			int v = a[y * ss + x];

			dst[y * ds + x] = (uint8_t)(logwd >= 1 ? rk_clip1(((v * wt + (1 << (logwd - 1))) >> logwd) + o) : rk_clip1(v * wt + o));
		}
}

/* ---- deblocking filters (8.7.2.3 / 8.7.2.4) on one line of samples across an edge ------------------- */

/* p[-k] = p_(k-1), p[k] = q_k along the line; step: distance between consecutive samples across the edge */
static inline void rk_filter_luma(uint8_t *s, int step, int bs, int alpha, int beta, int tc0)
{
	int p0 = s[-step], p1 = s[-2 * step], p2 = s[-3 * step], q0 = s[0], q1 = s[step], q2 = s[2 * step];

	if (!(rk_abs(p0 - q0) < alpha && rk_abs(p1 - p0) < beta && rk_abs(q1 - q0) < beta))
		return;
	if (bs < 4) {
		int ap = rk_abs(p2 - p0), aq = rk_abs(q2 - q0);
		int tc = tc0 + (ap < beta) + (aq < beta);
		int delta = rk_clip3(-tc, tc, (((q0 - p0) << 2) + (p1 - q1) + 4) >> 3);

		s[-step] = (uint8_t)rk_clip1(p0 + delta);
		s[0] = (uint8_t)rk_clip1(q0 - delta);
		if (ap < beta)
			s[-2 * step] = (uint8_t)(p1 + rk_clip3(-tc0, tc0, (p2 + ((p0 + q0 + 1) >> 1) - (p1 << 1)) >> 1));
		if (aq < beta)
			s[step] = (uint8_t)(q1 + rk_clip3(-tc0, tc0, (q2 + ((p0 + q0 + 1) >> 1) - (q1 << 1)) >> 1));
	} else {
		int p3 = s[-4 * step], q3 = s[3 * step];
		int ap = rk_abs(p2 - p0), aq = rk_abs(q2 - q0);
		int strong = rk_abs(p0 - q0) < ((alpha >> 2) + 2);

		if (ap < beta && strong) {
			s[-step] = (uint8_t)((p2 + 2 * p1 + 2 * p0 + 2 * q0 + q1 + 4) >> 3);
			s[-2 * step] = (uint8_t)((p2 + p1 + p0 + q0 + 2) >> 2);
			s[-3 * step] = (uint8_t)((2 * p3 + 3 * p2 + p1 + p0 + q0 + 4) >> 3);
		} else {
			s[-step] = (uint8_t)((2 * p1 + p0 + q1 + 2) >> 2);
		}
		if (aq < beta && strong) {
			s[0] = (uint8_t)((p1 + 2 * p0 + 2 * q0 + 2 * q1 + q2 + 4) >> 3);
			s[step] = (uint8_t)((p0 + q0 + q1 + q2 + 2) >> 2);
			s[2 * step] = (uint8_t)((2 * q3 + 3 * q2 + q1 + q0 + p0 + 4) >> 3);
		} else {
			s[0] = (uint8_t)((2 * q1 + q0 + p1 + 2) >> 2);
		}
	}
}

static inline void rk_filter_chroma(uint8_t *s, int step, int bs, int alpha, int beta, int tc0)
{
	int p0 = s[-step], p1 = s[-2 * step], q0 = s[0], q1 = s[step];

	if (!(rk_abs(p0 - q0) < alpha && rk_abs(p1 - p0) < beta && rk_abs(q1 - q0) < beta))
		return;
	if (bs < 4) {
		int tc = tc0 + 1;
		int delta = rk_clip3(-tc, tc, (((q0 - p0) << 2) + (p1 - q1) + 4) >> 3);

		s[-step] = (uint8_t)rk_clip1(p0 + delta);
		s[0] = (uint8_t)rk_clip1(q0 - delta);
	} else {
		s[-step] = (uint8_t)((2 * p1 + p0 + q1 + 2) >> 2);
		s[0] = (uint8_t)((2 * q1 + q0 + p1 + 2) >> 2);
	}
}

/* a whole edge: 16 luma lines (bs per 4) or 8 chroma lines (bs per 2); s at q0 of the first line, step
   across the edge, along between lines; tc0row = deb_tc0[indexA] */
static inline void rk_edge_luma(uint8_t *s, int step, int along, const uint8_t *bs, int alpha, int beta, const uint8_t *tc0row)
{
	int k;

	for (k = 0; k < 16; k++) {
		int b = bs[k >> 2];

		if (b)
			rk_filter_luma(s + k * along, step, b, alpha, beta, b < 4 ? tc0row[b - 1] : 0);
	}
}

static inline void rk_edge_chroma(uint8_t *s, int step, int along, const uint8_t *bs, int alpha, int beta, const uint8_t *tc0row)
{
	int k;

	for (k = 0; k < 8; k++) {
		int b = bs[k >> 1];

		if (b)
			rk_filter_chroma(s + k * along, step, b, alpha, beta, b < 4 ? tc0row[b - 1] : 0);
	}
}

#endif
