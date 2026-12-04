/* SIMD intra prediction (intra4x4 / intra8x8 / intra16x16 / intra_chroma of common/recon.c, same bytes).
   4x4 and 8x8: the edge samples (8x8: after the reference filter) form one array E; its 3-tap and 2-tap
   filtered versions F3, F2 hold every sample a directional mode can produce, so a mode is one shuffle per
   16 output bytes (tables from tools/gen_simd_intra.py). The byte filters use avgb only:
   (a + 2b + c + 2) >> 2 = avg(b, ~avg(~a, ~c)), the inner term being floor((a + c) / 2).
   Included by main.c after recon.c and simd.h. */
#ifndef SIMD_INTRA_H
#define SIMD_INTRA_H

#include "simd_intra_tab.h"

SI vu8 notb(vu8 a)
{
	return spu_nor(a, a);
}

/* (a + 2b + c + 2) >> 2 per byte */
SI vu8 tap3b(vu8 a, vu8 b, vu8 c)
{
	return spu_avg(b, notb(spu_avg(notb(a), notb(c))));
}

static const vu8 PICK2 = { 0, 16, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 };

/* byte o of two quadwords as bytes 0, 1 */
SI vu8 pick2(vu8 a, vu8 b, int o)
{
	return spu_shuffle(a, b, (vu8)spu_add((vu16)PICK2, spu_splats((unsigned short)(o * 0x0101))));
}

static const vu8 JOIN2 = { 0, 1, 16, 17, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 };
static const vu8 JOIN4 = { 0, 1, 2, 3, 16, 17, 18, 19, 0, 0, 0, 0, 0, 0, 0, 0 };
static const vu8 MASK4AT[4] = {
	{ 255, 255, 255, 255, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 }, { 0, 0, 0, 0, 255, 255, 255, 255, 0, 0, 0, 0, 0, 0, 0, 0 },
	{ 0, 0, 0, 0, 0, 0, 0, 0, 255, 255, 255, 255, 0, 0, 0, 0 }, { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 255, 255, 255, 255 },
};
static const vu8 MASK8AT[2] = {
	{ 255, 255, 255, 255, 255, 255, 255, 255, 0, 0, 0, 0, 0, 0, 0, 0 },
	{ 0, 0, 0, 0, 0, 0, 0, 0, 255, 255, 255, 255, 255, 255, 255, 255 },
};

/* ---- 4x4 ------------------------------------------------------------------------------------------- */

static void simd_intra4x4(rctx *c, int bx, int by, int mode, int topright)
{
	static const vu8 E_TR = { 19, 19, 18, 17, 16, 0, 1, 2, 3, 4, 5, 6, 7, 8, 8, 8 };
	static const vu8 E_NOTR = { 19, 19, 18, 17, 16, 0, 1, 2, 3, 4, 4, 4, 4, 4, 4, 4 };
	static const vu8 P_V = { 6, 7, 8, 9, 6, 7, 8, 9, 6, 7, 8, 9, 6, 7, 8, 9 };
	static const vu8 P_H = { 4, 4, 4, 4, 3, 3, 3, 3, 2, 2, 2, 2, 1, 1, 1, 1 };
	static const vu8 P_DCSUM = { 6, 7, 8, 9, 1, 2, 3, 4, 0, 0, 0, 0, 0, 0, 0, 0 };
	vu8 *ly = (vu8 *)(void *)c->ly;
	const int kq = (15 + bx) >> 4, o = (15 + bx) & 15;
	const vu8 *top = ly + 3 * by + kq;
	vu8 T = spu_shuffle(top[0], top[1], pat_u8(o));       /* tl, t0..t7 */
	vu8 lv = spu_shuffle(pick2(ly[3 * (by + 1) + kq], ly[3 * (by + 2) + kq], o), pick2(ly[3 * (by + 3) + kq], ly[3 * (by + 4) + kq], o), JOIN2);
	vu8 E = spu_shuffle(T, lv, topright ? E_TR : E_NOTR), pred;
	int y;

	if (mode == 0) {
		pred = spu_shuffle(E, E, P_V);
	} else if (mode == 1) {
		pred = spu_shuffle(E, E, P_H);
	} else if (mode == 2) {
		int availT = by > 0 || c->availT, availL = bx > 0 || c->availL, v;
		vu8 x = spu_shuffle(E, E, P_DCSUM);
		vu16 s = (vu16)spu_sumb(x, x);
		int st = spu_extract(s, 1), sl = spu_extract(s, 3);

		if (availT && availL)
			v = (st + sl + 4) >> 3;
		else if (availL)
			v = (sl + 2) >> 2;
		else if (availT)
			v = (st + 2) >> 2;
		else
			v = 128;
		pred = spu_splats((unsigned char)v);
	} else {
		vu8 em = spu_rlqwbyte(E, 15), ep = spu_rlqwbyte(E, 1);     /* E[i - 1], E[i + 1] */

		pred = spu_shuffle(tap3b(em, E, ep), spu_avg(E, ep), I4_PAT[mode - 3]);
	}
	for (y = 0; y < 4; y++) {
		vu8 *q = ly + 3 * (by + y + 1) + 1;

		*q = spu_sel(*q, spu_rlqwbyte(pred, 4 * y - bx), MASK4AT[bx >> 2]);
	}
}

/* ---- 8x8 ------------------------------------------------------------------------------------------- */

/* the 3-tap of a 32-byte array (lo, hi) at every index; index 0 and 31 see their own neighbour twice */
SI void tap3_32(vu8 lo, vu8 hi, vu8 *olo, vu8 *ohi)
{
	static const vu8 PM0 = { 0, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14 };
	static const vu8 PM1 = { 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30 };
	static const vu8 PP0 = { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16 };
	static const vu8 PP1 = { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 15 };

	*olo = tap3b(spu_shuffle(lo, lo, PM0), lo, spu_shuffle(lo, hi, PP0));
	*ohi = tap3b(spu_shuffle(lo, hi, PM1), hi, spu_shuffle(hi, hi, PP1));
}

static void simd_intra8x8(rctx *c, int bx, int by, int mode, int topright)
{
	static const vu8 R0P = { 7, 7, 6, 5, 4, 3, 2, 1, 0, 16, 17, 18, 19, 20, 21, 22 };
	static const vu8 R1P_TR = { 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 16, 16, 16, 16, 16, 16 };
	static const vu8 R1P_NOTR = { 7, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8 };
	static const vu8 PADLO = { 1, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15 };
	static const vu8 PADHI = { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 9, 9, 9, 9, 9, 9 };
	static const vu8 P_V = { 10, 11, 12, 13, 14, 15, 16, 17, 10, 11, 12, 13, 14, 15, 16, 17 };
	static const vu8 P_DCT = { 10, 11, 12, 13, 14, 15, 16, 17, 1, 2, 3, 4, 5, 6, 7, 8 };
	vu8 *ly = (vu8 *)(void *)c->ly;
	const int availT = by > 0 || c->availT, availL = bx > 0 || c->availL;
	const int availTL = (by > 0 && bx > 0) || (by == 0 && bx > 0 && c->availT) || (bx == 0 && by > 0 && c->availL) ||
	                    (bx == 0 && by == 0 && c->availTL);
	const int kq = (15 + bx) >> 4, o = (15 + bx) & 15;
	const vu8 *top = ly + 3 * by + kq;
	const vu8 po = pat_u8(o);
	vu8 tlo = spu_shuffle(top[0], top[1], po), thi = spu_shuffle(top[1], top[2], po);   /* tl t0..t14 | t15 */
	vu8 l01 = pick2(ly[3 * (by + 1) + kq], ly[3 * (by + 2) + kq], o), l23 = pick2(ly[3 * (by + 3) + kq], ly[3 * (by + 4) + kq], o);
	vu8 l45 = pick2(ly[3 * (by + 5) + kq], ly[3 * (by + 6) + kq], o), l67 = pick2(ly[3 * (by + 7) + kq], ly[3 * (by + 8) + kq], o);
	vu8 lv = spu_shuffle(spu_shuffle(l01, l23, JOIN2), spu_shuffle(l45, l67, JOIN2), JOIN4);  /* l0..l7 */
	vu8 r0 = spu_shuffle(lv, tlo, R0P), r1 = spu_shuffle(tlo, thi, topright ? R1P_TR : R1P_NOTR);
	vu8 e0, e1, f3lo, f3hi, f2lo, f2hi, q[4];
	int k;

	/* the reference sample filter (8.3.2.2.1): the 3-tap everywhere, then the corner cases */
	tap3_32(r0, r1, &e0, &e1);
	{
		int l0 = spu_extract(r0, 8), l1 = spu_extract(r0, 7), tl = spu_extract(r0, 9), t0 = spu_extract(r0, 10), t1 = spu_extract(r0, 11);

		if (!availTL) {
			e0 = spu_insert((unsigned char)((3 * l0 + l1 + 2) >> 2), e0, 8);
			e0 = spu_insert((unsigned char)((3 * t0 + t1 + 2) >> 2), e0, 10);
		} else if (!availT && availL) {
			e0 = spu_insert((unsigned char)((3 * tl + l0 + 2) >> 2), e0, 9);
		} else if (availT && !availL) {
			e0 = spu_insert((unsigned char)((3 * tl + t0 + 2) >> 2), e0, 9);
		} else if (!availT && !availL) {
			e0 = spu_insert((unsigned char)tl, e0, 9);
		}
	}
	e0 = spu_shuffle(e0, e0, PADLO);        /* E[0] = l7' */
	e1 = spu_shuffle(e1, e1, PADHI);        /* E[26..31] = t15' */

	if (mode == 0) {
		q[0] = q[1] = q[2] = q[3] = spu_shuffle(e0, e1, P_V);
	} else if (mode == 1) {
		for (k = 0; k < 4; k++)
			q[k] = spu_shuffle(e0, e0, (vu8)spu_sel(spu_splats((unsigned char)(8 - 2 * k)), spu_splats((unsigned char)(7 - 2 * k)), MASK8AT[1]));
	} else if (mode == 2) {
		vu8 x = spu_shuffle(e0, e1, P_DCT);
		vu16 s = (vu16)spu_sumb(x, x);
		int st = spu_extract(s, 1) + spu_extract(s, 3), sl = spu_extract(s, 5) + spu_extract(s, 7), v;

		if (availT && availL)
			v = (st + sl + 8) >> 4;
		else if (availL)
			v = (sl + 4) >> 3;
		else if (availT)
			v = (st + 4) >> 3;
		else
			v = 128;
		q[0] = q[1] = q[2] = q[3] = spu_splats((unsigned char)v);
	} else {
		static const vu8 PP0 = { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16 };
		static const vu8 PP1 = { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 15 };

		tap3_32(e0, e1, &f3lo, &f3hi);
		f2lo = spu_avg(e0, spu_shuffle(e0, e1, PP0));
		f2hi = spu_avg(e1, spu_shuffle(e1, e1, PP1));
		for (k = 0; k < 4; k++) {
			const vu8 P = I8_PAT[mode - 3][k];

			q[k] = spu_sel(spu_shuffle(f3lo, f3hi, P), spu_shuffle(f2lo, f2hi, P), I8_MASK[mode - 3][k]);
		}
	}
	for (k = 0; k < 4; k++) {
		vu8 *a = ly + 3 * (by + 2 * k + 1) + 1, *b = ly + 3 * (by + 2 * k + 2) + 1;

		*a = spu_sel(*a, spu_rlqwbyte(q[k], -bx), MASK8AT[bx >> 3]);
		*b = spu_sel(*b, spu_rlqwbyte(q[k], 8 - bx), MASK8AT[bx >> 3]);
	}
}

/* ---- 16x16 ----------------------------------------------------------------------------------------- */

static const vu8 SPLAT15 = { 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15 };

/* 16 left neighbours (byte 15 of quadword 0 of rows 1..16) as one vector */
static vu8 left16(const vu8 *ly)
{
	vu8 p[8], r[4], s[2];
	int k;

	for (k = 0; k < 8; k++)
		p[k] = pick2(ly[3 * (2 * k + 1)], ly[3 * (2 * k + 2)], 15);
	for (k = 0; k < 4; k++)
		r[k] = spu_shuffle(p[2 * k], p[2 * k + 1], JOIN2);
	s[0] = spu_shuffle(r[0], r[1], JOIN4);
	s[1] = spu_shuffle(r[2], r[3], JOIN4);
	return spu_shuffle(s[0], s[1], FIRST8);
}

SI int sum16(vu8 v)
{
	vu16 s = (vu16)spu_sumb(v, v);

	return spu_extract(s, 1) + spu_extract(s, 3) + spu_extract(s, 5) + spu_extract(s, 7);
}

/* plane prediction rows: clip1((base[x] + c * (y - yc) + 16) >> 5), base[x] = a + b * (x - xc) */
static void plane_rows(vu8 *dst, int stride_q, int rows, int a, int b, int cc, int xc, int yc, vu8 keep)
{
	static const vs16 IOTA0 = { 0, 1, 2, 3, 4, 5, 6, 7 }, IOTA1 = { 8, 9, 10, 11, 12, 13, 14, 15 };
	static const vu8 PICKLO = { 2, 3, 18, 19, 6, 7, 22, 23, 10, 11, 26, 27, 14, 15, 30, 31 };
	const vs16 bb = spu_splats((short)b);
	vs16 v0, v1, step = spu_splats((short)cc);
	int y;

	/* b * x per lane through the halfword multiplies (even lanes high, odd lanes low) */
	v0 = (vs16)spu_shuffle((vu8)spu_mule(IOTA0, bb), (vu8)spu_mulo(IOTA0, bb), PICKLO);
	v1 = (vs16)spu_shuffle((vu8)spu_mule(IOTA1, bb), (vu8)spu_mulo(IOTA1, bb), PICKLO);
	{
		vs16 start = spu_splats((short)(a - b * xc - cc * yc + 16));

		v0 = spu_add(v0, start);
		v1 = spu_add(v1, start);
	}
	for (y = 0; y < rows; y++) {
		dst[y * stride_q] = spu_sel(pack16(clip255(spu_rlmaska(v0, -5)), clip255(spu_rlmaska(v1, -5))), dst[y * stride_q], keep);
		v0 = spu_add(v0, step);
		v1 = spu_add(v1, step);
	}
}

static void simd_intra16x16(rctx *c, int mode)
{
	vu8 *ly = (vu8 *)(void *)c->ly;
	int y;

	if (mode == 0) {
		vu8 t = ly[1];

		for (y = 0; y < 16; y++)
			ly[3 * (y + 1) + 1] = t;
	} else if (mode == 1) {
		for (y = 0; y < 16; y++)
			ly[3 * (y + 1) + 1] = spu_shuffle(ly[3 * (y + 1)], ly[3 * (y + 1)], SPLAT15);
	} else if (mode == 2) {
		int v;
		vu8 d;

		if (c->availT && c->availL)
			v = (sum16(ly[1]) + sum16(left16(ly)) + 16) >> 5;
		else if (c->availL)
			v = (sum16(left16(ly)) + 8) >> 4;
		else if (c->availT)
			v = (sum16(ly[1]) + 8) >> 4;
		else
			v = 128;
		d = spu_splats((unsigned char)v);
		for (y = 0; y < 16; y++)
			ly[3 * (y + 1) + 1] = d;
	} else {
		const uint8_t *b8 = c->ly[0] + 16;    /* p[x, -1] at b8[x], p[-1, -1] at b8[-1] */
		vu8 l = left16(ly);
		int H = 0, V = 0, k, a, b, cc;

		for (k = 0; k < 8; k++) {
			int lp = k == 7 ? b8[-1] : spu_extract(l, 6 - k);

			H += (k + 1) * (b8[8 + k] - b8[6 - k]);
			V += (k + 1) * (spu_extract(l, 8 + k) - lp);
		}
		a = 16 * (spu_extract(l, 15) + b8[15]);
		b = (5 * H + 32) >> 6;
		cc = (5 * V + 32) >> 6;
		plane_rows(ly + 3 + 1, 3, 16, a, b, cc, 7, 7, spu_splats((unsigned char)0));
	}
}

/* ---- chroma ---------------------------------------------------------------------------------------- */

/* chroma rows: bytes 0..7 of qword 1 (x 8..15 stay as they are) */
#define CROW(lc, y, v) ((lc)[2 * ((y) + 1) + 1] = spu_sel((lc)[2 * ((y) + 1) + 1], (v), MASK8AT[0]))

static void simd_intra_chroma(rctx *c, uint8_t buf[9][LC_STRIDE], int mode)
{
	vu8 *lc = (vu8 *)(void *)buf;
	int y;

	if (mode == 1) {                        /* horizontal */
		for (y = 0; y < 8; y++)
			CROW(lc, y, spu_shuffle(lc[2 * (y + 1)], lc[2 * (y + 1)], SPLAT15));
		return;
	}
	if (mode == 2) {                        /* vertical */
		for (y = 0; y < 8; y++)
			CROW(lc, y, lc[1]);
		return;
	}
	{
		/* the 8 left neighbours, bytes 0..7 */
		vu8 p0 = pick2(lc[2], lc[4], 15), p1 = pick2(lc[6], lc[8], 15), p2 = pick2(lc[10], lc[12], 15), p3 = pick2(lc[14], lc[16], 15);
		vu8 l = spu_shuffle(spu_shuffle(p0, p1, JOIN2), spu_shuffle(p2, p3, JOIN2), JOIN4);

		if (mode == 0) {                    /* DC per 4x4 (8.3.4.1-3) */
			vu16 st = (vu16)spu_sumb(lc[1], lc[1]), sl = (vu16)spu_sumb(l, l);
			int t0 = spu_extract(st, 1), t1 = spu_extract(st, 3), s0 = spu_extract(sl, 1), s1 = spu_extract(sl, 3);
			int aT = c->availT, aL = c->availL, v[4];
			vu8 top, bot;

			v[0] = aT && aL ? (t0 + s0 + 4) >> 3 : aL ? (s0 + 2) >> 2 : aT ? (t0 + 2) >> 2 : 128;
			v[1] = aT ? (t1 + 2) >> 2 : aL ? (s0 + 2) >> 2 : 128;
			v[2] = aL ? (s1 + 2) >> 2 : aT ? (t0 + 2) >> 2 : 128;
			v[3] = aT && aL ? (t1 + s1 + 4) >> 3 : aL ? (s1 + 2) >> 2 : aT ? (t1 + 2) >> 2 : 128;
			top = spu_sel(spu_splats((unsigned char)v[0]), spu_splats((unsigned char)v[1]), MASK4AT[1]);
			bot = spu_sel(spu_splats((unsigned char)v[2]), spu_splats((unsigned char)v[3]), MASK4AT[1]);
			for (y = 0; y < 8; y++)
				CROW(lc, y, y < 4 ? top : bot);
		} else {                            /* plane (8.3.4.4) */
			const uint8_t *b8 = buf[0] + 16;
			int H = 0, V = 0, k, a, b, cc;

			for (k = 0; k < 4; k++) {
				int lp = k == 3 ? b8[-1] : spu_extract(l, 2 - k);

				H += (k + 1) * (b8[4 + k] - b8[2 - k]);
				V += (k + 1) * (spu_extract(l, 4 + k) - lp);
			}
			a = 16 * (spu_extract(l, 7) + b8[7]);
			b = (34 * H + 32) >> 6;
			cc = (34 * V + 32) >> 6;
			plane_rows(lc + 2 + 1, 2, 8, a, b, cc, 3, 3, MASK8AT[1]);
		}
	}
}

#endif
