/* SIMD residual blocks: dequantisation (flat scaling lists), the 4x4 / 8x8 inverse transforms and the add
   to the prediction - the bytes of rk_resid4 / rk_resid8 (common/recon_kernels.h). Everything runs in
   32-bit lanes like the reference, so no intermediate can overflow differently. The zigzag scan lands
   directly in the transposed layout (one register per column), which makes the first (row) pass of the
   transform element-wise; one transpose sits between the passes. The rounding (+32) rides on the DC
   coefficient: the DC reaches every output with weight 1 in both passes. Included by main.c. */
#ifndef SIMD_IDCT_H
#define SIMD_IDCT_H

#include "simd_zz.h"

static vs16 dq4_scale[6][4];         /* [qp % 6][column]: word y = normAdjust4x4 of (column, y) */
static vs16 dq8_scale[6][16];        /* [qp % 6][2 column + half]: word w = 16 * normAdjust8x8 of (column, 4 half + w) */
static uint8_t qp_div6[52], qp_mod6[52];

static void simd_idct_init(void)
{
	int m, k, y, q;

	for (q = 0; q < 52; q++) {
		qp_div6[q] = (uint8_t)(q / 6);
		qp_mod6[q] = (uint8_t)(q % 6);
	}
	for (m = 0; m < 6; m++) {
		for (k = 0; k < 4; k++) {
			vs16 v = spu_splats((short)0);

			for (y = 0; y < 4; y++) {
				int cls = ((k & 1) == 0 && (y & 1) == 0) ? 0 : ((k & 1) && (y & 1)) ? 1 : 2;

				v = spu_insert((short)dq4_v[m][cls], v, 2 * y + 1);
			}
			dq4_scale[m][k] = v;
		}
		for (k = 0; k < 16; k++) {
			vs16 v = spu_splats((short)0);

			for (y = 0; y < 4; y++)
				v = spu_insert((short)(16 * dq8_v[m][rk_class8(k >> 1, 4 * (k & 1) + y)]), v, 2 * y + 1);
			dq8_scale[m][k] = v;
		}
	}
}

static const vu8 TR_A = { 0, 1, 2, 3, 16, 17, 18, 19, 4, 5, 6, 7, 20, 21, 22, 23 };
static const vu8 TR_B = { 8, 9, 10, 11, 24, 25, 26, 27, 12, 13, 14, 15, 28, 29, 30, 31 };
static const vu8 TR_LO = { 0, 1, 2, 3, 4, 5, 6, 7, 16, 17, 18, 19, 20, 21, 22, 23 };
static const vu8 TR_HI = { 8, 9, 10, 11, 12, 13, 14, 15, 24, 25, 26, 27, 28, 29, 30, 31 };

/* 4x4 words: a[i] word j -> o[j] word i */
SI void transpose4w(vs32 a0, vs32 a1, vs32 a2, vs32 a3, vs32 *o0, vs32 *o1, vs32 *o2, vs32 *o3)
{
	vu8 t0 = spu_shuffle((vu8)a0, (vu8)a1, TR_A), t1 = spu_shuffle((vu8)a0, (vu8)a1, TR_B);
	vu8 t2 = spu_shuffle((vu8)a2, (vu8)a3, TR_A), t3 = spu_shuffle((vu8)a2, (vu8)a3, TR_B);

	*o0 = (vs32)spu_shuffle(t0, t2, TR_LO);
	*o1 = (vs32)spu_shuffle(t0, t2, TR_HI);
	*o2 = (vs32)spu_shuffle(t1, t3, TR_LO);
	*o3 = (vs32)spu_shuffle(t1, t3, TR_HI);
}

SI vs32 sra1(vs32 v)
{
	return spu_rlmaska(v, -1);
}

SI vs32 sra2(vs32 v)
{
	return spu_rlmaska(v, -2);
}

/* the 4-point inverse transform (8.5.12.2) on four registers, element-wise */
SI void idct4_1d(vs32 *a, vs32 *b, vs32 *c, vs32 *d)
{
	vs32 e0 = spu_add(*a, *c), e1 = spu_sub(*a, *c), e2 = spu_sub(sra1(*b), *d), e3 = spu_add(*b, sra1(*d));

	*a = spu_add(e0, e3);
	*b = spu_add(e1, e2);
	*c = spu_sub(e1, e2);
	*d = spu_sub(e0, e3);
}

/* the 8-point inverse transform (8.5.13.2) on eight registers, element-wise */
SI void idct8_1d(vs32 *v)
{
	vs32 d0 = v[0], d1 = v[1], d2 = v[2], d3 = v[3], d4 = v[4], d5 = v[5], d6 = v[6], d7 = v[7];
	vs32 e0 = spu_add(d0, d4), e2 = spu_sub(d0, d4);
	vs32 e1 = spu_sub(spu_sub(spu_sub(d5, d3), d7), sra1(d7));
	vs32 e3 = spu_sub(spu_sub(spu_add(d1, d7), d3), sra1(d3));
	vs32 e4 = spu_sub(sra1(d2), d6), e6 = spu_add(d2, sra1(d6));
	vs32 e5 = spu_add(spu_add(spu_sub(d7, d1), d5), sra1(d5));
	vs32 e7 = spu_add(spu_add(spu_add(d3, d5), d1), sra1(d1));
	vs32 f0 = spu_add(e0, e6), f1 = spu_add(e1, sra2(e7)), f2 = spu_add(e2, e4), f3 = spu_add(e3, sra2(e5));
	vs32 f4 = spu_sub(e2, e4), f5 = spu_sub(sra2(e3), e5), f6 = spu_sub(e0, e6), f7 = spu_sub(e7, sra2(e1));

	v[0] = spu_add(f0, f7);
	v[1] = spu_add(f2, f5);
	v[2] = spu_add(f4, f3);
	v[3] = spu_add(f6, f1);
	v[4] = spu_sub(f6, f1);
	v[5] = spu_sub(f4, f3);
	v[6] = spu_sub(f2, f5);
	v[7] = spu_sub(f0, f7);
}

/* clip words to 0..255 */
SI vs32 clip255w(vs32 v)
{
	v = spu_sel(v, spu_splats(255), spu_cmpgt(v, 255));
	return spu_and(v, (vs32)spu_cmpgt(v, -1));
}

/* per destination offset within the quadword (0, 4, 8, 12): 4 bytes -> words, and the words' low bytes
   back into those 4 bytes */
static const vu8 RES_UNP4[4] = {
	{ 0x80, 0x80, 0x80, 0, 0x80, 0x80, 0x80, 1, 0x80, 0x80, 0x80, 2, 0x80, 0x80, 0x80, 3 },
	{ 0x80, 0x80, 0x80, 4, 0x80, 0x80, 0x80, 5, 0x80, 0x80, 0x80, 6, 0x80, 0x80, 0x80, 7 },
	{ 0x80, 0x80, 0x80, 8, 0x80, 0x80, 0x80, 9, 0x80, 0x80, 0x80, 10, 0x80, 0x80, 0x80, 11 },
	{ 0x80, 0x80, 0x80, 12, 0x80, 0x80, 0x80, 13, 0x80, 0x80, 0x80, 14, 0x80, 0x80, 0x80, 15 },
};
static const vu8 RES_MRG4[4] = {
	{ 19, 23, 27, 31, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15 },
	{ 0, 1, 2, 3, 19, 23, 27, 31, 8, 9, 10, 11, 12, 13, 14, 15 },
	{ 0, 1, 2, 3, 4, 5, 6, 7, 19, 23, 27, 31, 12, 13, 14, 15 },
	{ 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 19, 23, 27, 31 },
};

SI void add_row4(uint8_t *row, vs32 r)
{
	vu8 *q = (vu8 *)((uintptr_t)row & ~(uintptr_t)15);
	int k = (int)(((uintptr_t)row & 15) >> 2);
	vs32 v = clip255w(spu_add((vs32)spu_shuffle(*q, *q, RES_UNP4[k]), r));

	*q = spu_shuffle(*q, (vu8)v, RES_MRG4[k]);
}

/* rk_resid4: scan (16-byte aligned) may be NULL (DC only) */
static void simd_resid4(uint8_t *dst, int stride, const int16_t *scan, int qp, int has_dc, int32_t dc)
{
	static const vs32 r32 = { 32, 0, 0, 0 };
	vs32 c0, c1, c2, c3, r0, r1, r2, r3;

	if (!scan) {                            /* DC only: every output is (dc + 32) >> 6 */
		vs32 r = spu_splats((dc + 32) >> 6);

		add_row4(dst, r);
		add_row4(dst + stride, r);
		add_row4(dst + 2 * stride, r);
		add_row4(dst + 3 * stride, r);
		return;
	}
	{
		const vu8 *s = (const vu8 *)scan;
		const int qd = qp_div6[qp], qm = qp_mod6[qp];
		vu8 col[4];

		zz4_cols(s[0], s[1], col);
		c0 = spu_sl(spu_mulo((vs16)col[0], dq4_scale[qm][0]), qd);
		c1 = spu_sl(spu_mulo((vs16)col[1], dq4_scale[qm][1]), qd);
		c2 = spu_sl(spu_mulo((vs16)col[2], dq4_scale[qm][2]), qd);
		c3 = spu_sl(spu_mulo((vs16)col[3], dq4_scale[qm][3]), qd);
	}
	if (has_dc)
		c0 = spu_insert(dc, c0, 0);
	c0 = spu_add(c0, r32);
	idct4_1d(&c0, &c1, &c2, &c3);           /* rows (the registers are columns) */
	transpose4w(c0, c1, c2, c3, &r0, &r1, &r2, &r3);
	idct4_1d(&r0, &r1, &r2, &r3);           /* columns */
	add_row4(dst, spu_rlmaska(r0, -6));
	add_row4(dst + stride, spu_rlmaska(r1, -6));
	add_row4(dst + 2 * stride, spu_rlmaska(r2, -6));
	add_row4(dst + 3 * stride, spu_rlmaska(r3, -6));
}

/* 8 bytes at offset 0 or 8 of the quadword <-> two word vectors */
static const vu8 RES_UNP8[2][2] = {
	{ { 0x80, 0x80, 0x80, 0, 0x80, 0x80, 0x80, 1, 0x80, 0x80, 0x80, 2, 0x80, 0x80, 0x80, 3 },
	  { 0x80, 0x80, 0x80, 4, 0x80, 0x80, 0x80, 5, 0x80, 0x80, 0x80, 6, 0x80, 0x80, 0x80, 7 } },
	{ { 0x80, 0x80, 0x80, 8, 0x80, 0x80, 0x80, 9, 0x80, 0x80, 0x80, 10, 0x80, 0x80, 0x80, 11 },
	  { 0x80, 0x80, 0x80, 12, 0x80, 0x80, 0x80, 13, 0x80, 0x80, 0x80, 14, 0x80, 0x80, 0x80, 15 } },
};
static const vu8 RES_PACK8 = { 3, 7, 11, 15, 19, 23, 27, 31, 3, 7, 11, 15, 19, 23, 27, 31 };
static const vu8 RES_MRG8[2] = {
	{ 16, 17, 18, 19, 20, 21, 22, 23, 8, 9, 10, 11, 12, 13, 14, 15 },
	{ 0, 1, 2, 3, 4, 5, 6, 7, 16, 17, 18, 19, 20, 21, 22, 23 },
};

/* rk_resid8: scan 16-byte aligned, 64 levels */
static void simd_resid8(uint8_t *dst, int stride, const int16_t *scan, int qp)
{
	static const vs32 r32 = { 32, 0, 0, 0 };
	const int qd = qp_div6[qp], qm = qp_mod6[qp];
	vu8 col[16];
	vs32 c[16], r[16], v[8];
	int t, h, k, g;

	zz8_cols((const vu8 *)scan, col);
	if (qd >= 6) {
		_Pragma("GCC unroll 16")
		for (t = 0; t < 16; t++)
			c[t] = spu_sl(spu_mulo((vs16)col[t], dq8_scale[qm][t]), qd - 6);
	} else {
		const vs32 rnd = spu_splats(1 << (5 - qd));

		_Pragma("GCC unroll 16")
		for (t = 0; t < 16; t++)
			c[t] = spu_rlmaska(spu_add(spu_mulo((vs16)col[t], dq8_scale[qm][t]), rnd), qd - 6);
	}
	c[0] = spu_add(c[0], r32);
	_Pragma("GCC unroll 2")
	for (h = 0; h < 2; h++) {               /* rows: element-wise over the column registers */
		_Pragma("GCC unroll 8")
		for (k = 0; k < 8; k++)
			v[k] = c[2 * k + h];
		idct8_1d(v);
		_Pragma("GCC unroll 8")
		for (k = 0; k < 8; k++)
			c[2 * k + h] = v[k];
	}
	/* columns -> rows: r[2 y + g] = row y, columns 4g..4g+3 */
	_Pragma("GCC unroll 2")
	for (h = 0; h < 2; h++)
		_Pragma("GCC unroll 2")
		for (g = 0; g < 2; g++)
			transpose4w(c[2 * (4 * g) + h], c[2 * (4 * g + 1) + h], c[2 * (4 * g + 2) + h], c[2 * (4 * g + 3) + h],
			            &r[2 * (4 * h) + g], &r[2 * (4 * h + 1) + g], &r[2 * (4 * h + 2) + g], &r[2 * (4 * h + 3) + g]);
	_Pragma("GCC unroll 2")
	for (g = 0; g < 2; g++) {               /* columns: element-wise over the row registers */
		_Pragma("GCC unroll 8")
		for (k = 0; k < 8; k++)
			v[k] = r[2 * k + g];
		idct8_1d(v);
		_Pragma("GCC unroll 8")
		for (k = 0; k < 8; k++)
			r[2 * k + g] = v[k];
	}
	{
		int half = (int)(((uintptr_t)dst & 15) >> 3);

		_Pragma("GCC unroll 8")
		for (k = 0; k < 8; k++) {
			vu8 *q = (vu8 *)((uintptr_t)(dst + k * stride) & ~(uintptr_t)15);
			vs32 a = clip255w(spu_add((vs32)spu_shuffle(*q, *q, RES_UNP8[half][0]), spu_rlmaska(r[2 * k], -6)));
			vs32 b = clip255w(spu_add((vs32)spu_shuffle(*q, *q, RES_UNP8[half][1]), spu_rlmaska(r[2 * k + 1], -6)));

			*q = spu_shuffle(*q, spu_shuffle((vu8)a, (vu8)b, RES_PACK8), RES_MRG8[half]);
		}
	}
}

#endif
