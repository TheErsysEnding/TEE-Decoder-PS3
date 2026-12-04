/* TEE HEVC SPU Test - spu_pixel: inverse transforms and the residual's addition with vectors (8.6.2 - 8.6.4, 8.6.7;
   included by main.c). Bit for bit hevc_tr.c: every sum is an exact integer; the first stage's results are clipped to
   16 bits after (e + 64) >> 7, the second stage's are (e + 2048) >> 12 (which fits 16 bits).

   Coefficients d and residuals r are int16 rows of n (16-byte aligned, register image: PX_HST for scalar stores).
   d is zero in every column x >= nzw and every row y >= nzh.
     n = 4    the block in word lanes (4 columns / rows a vector), the butterflies of the 4-point DCT, the DST as its
              matrix; two transposes
     n = 8    columns: 8 at a time, output row y = sum_j M[j][y] * d_j (mpyhha: even columns, mpya: odd ones, the
              matrix entry splatted); rows: output x' = sum_x g[y][x] * M[x][x'] (the matrix row as the vector, g
              splatted)
     n >= 16  both stages as the columns of 8: one level of the even / odd butterfly (transMatrix's rows of even j
              are symmetric, those of odd j antisymmetric): E[i] and O[i] for i < n / 2, out[i] = E + O,
              out[n - 1 - i] = E - O - half the multiplies; each stage writes its result transposed (8 x 8 blocks),
              so the second stage reads the first's rows as its columns */
#ifndef PX_TR_H
#define PX_TR_H

/* transMatrix as halfwords (the rows the stages read as vectors): px_tab.h's px_mat in the register image */
#define H(v) PX_HST(v)
static const int16_t tr_m16[32][32] __attribute__((aligned(16))) = {
	{ H(64), H(64), H(64), H(64), H(64), H(64), H(64), H(64), H(64), H(64), H(64), H(64), H(64), H(64), H(64), H(64),
	  H(64), H(64), H(64), H(64), H(64), H(64), H(64), H(64), H(64), H(64), H(64), H(64), H(64), H(64), H(64), H(64) },
	{ H(90), H(90), H(88), H(85), H(82), H(78), H(73), H(67), H(61), H(54), H(46), H(38), H(31), H(22), H(13), H(4),
	  H(-4), H(-13), H(-22), H(-31), H(-38), H(-46), H(-54), H(-61), H(-67), H(-73), H(-78), H(-82), H(-85), H(-88), H(-90), H(-90) },
	{ H(90), H(87), H(80), H(70), H(57), H(43), H(25), H(9), H(-9), H(-25), H(-43), H(-57), H(-70), H(-80), H(-87), H(-90),
	  H(-90), H(-87), H(-80), H(-70), H(-57), H(-43), H(-25), H(-9), H(9), H(25), H(43), H(57), H(70), H(80), H(87), H(90) },
	{ H(90), H(82), H(67), H(46), H(22), H(-4), H(-31), H(-54), H(-73), H(-85), H(-90), H(-88), H(-78), H(-61), H(-38), H(-13),
	  H(13), H(38), H(61), H(78), H(88), H(90), H(85), H(73), H(54), H(31), H(4), H(-22), H(-46), H(-67), H(-82), H(-90) },
	{ H(89), H(75), H(50), H(18), H(-18), H(-50), H(-75), H(-89), H(-89), H(-75), H(-50), H(-18), H(18), H(50), H(75), H(89),
	  H(89), H(75), H(50), H(18), H(-18), H(-50), H(-75), H(-89), H(-89), H(-75), H(-50), H(-18), H(18), H(50), H(75), H(89) },
	{ H(88), H(67), H(31), H(-13), H(-54), H(-82), H(-90), H(-78), H(-46), H(-4), H(38), H(73), H(90), H(85), H(61), H(22),
	  H(-22), H(-61), H(-85), H(-90), H(-73), H(-38), H(4), H(46), H(78), H(90), H(82), H(54), H(13), H(-31), H(-67), H(-88) },
	{ H(87), H(57), H(9), H(-43), H(-80), H(-90), H(-70), H(-25), H(25), H(70), H(90), H(80), H(43), H(-9), H(-57), H(-87),
	  H(-87), H(-57), H(-9), H(43), H(80), H(90), H(70), H(25), H(-25), H(-70), H(-90), H(-80), H(-43), H(9), H(57), H(87) },
	{ H(85), H(46), H(-13), H(-67), H(-90), H(-73), H(-22), H(38), H(82), H(88), H(54), H(-4), H(-61), H(-90), H(-78), H(-31),
	  H(31), H(78), H(90), H(61), H(4), H(-54), H(-88), H(-82), H(-38), H(22), H(73), H(90), H(67), H(13), H(-46), H(-85) },
	{ H(83), H(36), H(-36), H(-83), H(-83), H(-36), H(36), H(83), H(83), H(36), H(-36), H(-83), H(-83), H(-36), H(36), H(83),
	  H(83), H(36), H(-36), H(-83), H(-83), H(-36), H(36), H(83), H(83), H(36), H(-36), H(-83), H(-83), H(-36), H(36), H(83) },
	{ H(82), H(22), H(-54), H(-90), H(-61), H(13), H(78), H(85), H(31), H(-46), H(-90), H(-67), H(4), H(73), H(88), H(38),
	  H(-38), H(-88), H(-73), H(-4), H(67), H(90), H(46), H(-31), H(-85), H(-78), H(-13), H(61), H(90), H(54), H(-22), H(-82) },
	{ H(80), H(9), H(-70), H(-87), H(-25), H(57), H(90), H(43), H(-43), H(-90), H(-57), H(25), H(87), H(70), H(-9), H(-80),
	  H(-80), H(-9), H(70), H(87), H(25), H(-57), H(-90), H(-43), H(43), H(90), H(57), H(-25), H(-87), H(-70), H(9), H(80) },
	{ H(78), H(-4), H(-82), H(-73), H(13), H(85), H(67), H(-22), H(-88), H(-61), H(31), H(90), H(54), H(-38), H(-90), H(-46),
	  H(46), H(90), H(38), H(-54), H(-90), H(-31), H(61), H(88), H(22), H(-67), H(-85), H(-13), H(73), H(82), H(4), H(-78) },
	{ H(75), H(-18), H(-89), H(-50), H(50), H(89), H(18), H(-75), H(-75), H(18), H(89), H(50), H(-50), H(-89), H(-18), H(75),
	  H(75), H(-18), H(-89), H(-50), H(50), H(89), H(18), H(-75), H(-75), H(18), H(89), H(50), H(-50), H(-89), H(-18), H(75) },
	{ H(73), H(-31), H(-90), H(-22), H(78), H(67), H(-38), H(-90), H(-13), H(82), H(61), H(-46), H(-88), H(-4), H(85), H(54),
	  H(-54), H(-85), H(4), H(88), H(46), H(-61), H(-82), H(13), H(90), H(38), H(-67), H(-78), H(22), H(90), H(31), H(-73) },
	{ H(70), H(-43), H(-87), H(9), H(90), H(25), H(-80), H(-57), H(57), H(80), H(-25), H(-90), H(-9), H(87), H(43), H(-70),
	  H(-70), H(43), H(87), H(-9), H(-90), H(-25), H(80), H(57), H(-57), H(-80), H(25), H(90), H(9), H(-87), H(-43), H(70) },
	{ H(67), H(-54), H(-78), H(38), H(85), H(-22), H(-90), H(4), H(90), H(13), H(-88), H(-31), H(82), H(46), H(-73), H(-61),
	  H(61), H(73), H(-46), H(-82), H(31), H(88), H(-13), H(-90), H(-4), H(90), H(22), H(-85), H(-38), H(78), H(54), H(-67) },
	{ H(64), H(-64), H(-64), H(64), H(64), H(-64), H(-64), H(64), H(64), H(-64), H(-64), H(64), H(64), H(-64), H(-64), H(64),
	  H(64), H(-64), H(-64), H(64), H(64), H(-64), H(-64), H(64), H(64), H(-64), H(-64), H(64), H(64), H(-64), H(-64), H(64) },
	{ H(61), H(-73), H(-46), H(82), H(31), H(-88), H(-13), H(90), H(-4), H(-90), H(22), H(85), H(-38), H(-78), H(54), H(67),
	  H(-67), H(-54), H(78), H(38), H(-85), H(-22), H(90), H(4), H(-90), H(13), H(88), H(-31), H(-82), H(46), H(73), H(-61) },
	{ H(57), H(-80), H(-25), H(90), H(-9), H(-87), H(43), H(70), H(-70), H(-43), H(87), H(9), H(-90), H(25), H(80), H(-57),
	  H(-57), H(80), H(25), H(-90), H(9), H(87), H(-43), H(-70), H(70), H(43), H(-87), H(-9), H(90), H(-25), H(-80), H(57) },
	{ H(54), H(-85), H(-4), H(88), H(-46), H(-61), H(82), H(13), H(-90), H(38), H(67), H(-78), H(-22), H(90), H(-31), H(-73),
	  H(73), H(31), H(-90), H(22), H(78), H(-67), H(-38), H(90), H(-13), H(-82), H(61), H(46), H(-88), H(4), H(85), H(-54) },
	{ H(50), H(-89), H(18), H(75), H(-75), H(-18), H(89), H(-50), H(-50), H(89), H(-18), H(-75), H(75), H(18), H(-89), H(50),
	  H(50), H(-89), H(18), H(75), H(-75), H(-18), H(89), H(-50), H(-50), H(89), H(-18), H(-75), H(75), H(18), H(-89), H(50) },
	{ H(46), H(-90), H(38), H(54), H(-90), H(31), H(61), H(-88), H(22), H(67), H(-85), H(13), H(73), H(-82), H(4), H(78),
	  H(-78), H(-4), H(82), H(-73), H(-13), H(85), H(-67), H(-22), H(88), H(-61), H(-31), H(90), H(-54), H(-38), H(90), H(-46) },
	{ H(43), H(-90), H(57), H(25), H(-87), H(70), H(9), H(-80), H(80), H(-9), H(-70), H(87), H(-25), H(-57), H(90), H(-43),
	  H(-43), H(90), H(-57), H(-25), H(87), H(-70), H(-9), H(80), H(-80), H(9), H(70), H(-87), H(25), H(57), H(-90), H(43) },
	{ H(38), H(-88), H(73), H(-4), H(-67), H(90), H(-46), H(-31), H(85), H(-78), H(13), H(61), H(-90), H(54), H(22), H(-82),
	  H(82), H(-22), H(-54), H(90), H(-61), H(-13), H(78), H(-85), H(31), H(46), H(-90), H(67), H(4), H(-73), H(88), H(-38) },
	{ H(36), H(-83), H(83), H(-36), H(-36), H(83), H(-83), H(36), H(36), H(-83), H(83), H(-36), H(-36), H(83), H(-83), H(36),
	  H(36), H(-83), H(83), H(-36), H(-36), H(83), H(-83), H(36), H(36), H(-83), H(83), H(-36), H(-36), H(83), H(-83), H(36) },
	{ H(31), H(-78), H(90), H(-61), H(4), H(54), H(-88), H(82), H(-38), H(-22), H(73), H(-90), H(67), H(-13), H(-46), H(85),
	  H(-85), H(46), H(13), H(-67), H(90), H(-73), H(22), H(38), H(-82), H(88), H(-54), H(-4), H(61), H(-90), H(78), H(-31) },
	{ H(25), H(-70), H(90), H(-80), H(43), H(9), H(-57), H(87), H(-87), H(57), H(-9), H(-43), H(80), H(-90), H(70), H(-25),
	  H(-25), H(70), H(-90), H(80), H(-43), H(-9), H(57), H(-87), H(87), H(-57), H(9), H(43), H(-80), H(90), H(-70), H(25) },
	{ H(22), H(-61), H(85), H(-90), H(73), H(-38), H(-4), H(46), H(-78), H(90), H(-82), H(54), H(-13), H(-31), H(67), H(-88),
	  H(88), H(-67), H(31), H(13), H(-54), H(82), H(-90), H(78), H(-46), H(4), H(38), H(-73), H(90), H(-85), H(61), H(-22) },
	{ H(18), H(-50), H(75), H(-89), H(89), H(-75), H(50), H(-18), H(-18), H(50), H(-75), H(89), H(-89), H(75), H(-50), H(18),
	  H(18), H(-50), H(75), H(-89), H(89), H(-75), H(50), H(-18), H(-18), H(50), H(-75), H(89), H(-89), H(75), H(-50), H(18) },
	{ H(13), H(-38), H(61), H(-78), H(88), H(-90), H(85), H(-73), H(54), H(-31), H(4), H(22), H(-46), H(67), H(-82), H(90),
	  H(-90), H(82), H(-67), H(46), H(-22), H(-4), H(31), H(-54), H(73), H(-85), H(90), H(-88), H(78), H(-61), H(38), H(-13) },
	{ H(9), H(-25), H(43), H(-57), H(70), H(-80), H(87), H(-90), H(90), H(-87), H(80), H(-70), H(57), H(-43), H(25), H(-9),
	  H(-9), H(25), H(-43), H(57), H(-70), H(80), H(-87), H(90), H(-90), H(87), H(-80), H(70), H(-57), H(43), H(-25), H(9) },
	{ H(4), H(-13), H(22), H(-31), H(38), H(-46), H(54), H(-61), H(67), H(-73), H(78), H(-82), H(85), H(-88), H(90), H(-90),
	  H(90), H(-90), H(88), H(-85), H(82), H(-78), H(73), H(-67), H(61), H(-54), H(46), H(-38), H(31), H(-22), H(13), H(-4) }
};
#undef H

/* halfword i of v in all 8 lanes */
static const qb tr_splat[8] = {
	{ 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1 }, { 2, 3, 2, 3, 2, 3, 2, 3, 2, 3, 2, 3, 2, 3, 2, 3 },
	{ 4, 5, 4, 5, 4, 5, 4, 5, 4, 5, 4, 5, 4, 5, 4, 5 }, { 6, 7, 6, 7, 6, 7, 6, 7, 6, 7, 6, 7, 6, 7, 6, 7 },
	{ 8, 9, 8, 9, 8, 9, 8, 9, 8, 9, 8, 9, 8, 9, 8, 9 }, { 10, 11, 10, 11, 10, 11, 10, 11, 10, 11, 10, 11, 10, 11, 10, 11 },
	{ 12, 13, 12, 13, 12, 13, 12, 13, 12, 13, 12, 13, 12, 13, 12, 13 },
	{ 14, 15, 14, 15, 14, 15, 14, 15, 14, 15, 14, 15, 14, 15, 14, 15 }
};
/* the halfwords of a vector in reverse order */
static const qb tr_rev = { 14, 15, 12, 13, 10, 11, 8, 9, 6, 7, 4, 5, 2, 3, 0, 1 };

static inline qh tr_spl(qh v, int i)
{
	return (qh)spu_shuffle((qb)v, (qb)v, tr_splat[i]);
}

/* words clipped to 16 bits after (v + 64) >> 7 */
static inline qw tr_s1(qw v)
{
	const qw lo = spu_splats(-32768), hi = spu_splats(32767);

	v = spu_rlmaska(spu_add(v, spu_splats(64)), -7);
	v = spu_sel(v, hi, spu_cmpgt(v, hi));
	return spu_sel(v, lo, spu_cmpgt(lo, v));
}

static inline qw tr_s2(qw v)
{
	return spu_rlmaska(spu_add(v, spu_splats(2048)), -12);
}

/* tr_s1 / tr_s2 with the rounding (64 / 2048) already in the sums (the accumulators start at it) */
static inline qw tr_s1r(qw v)
{
	const qw lo = spu_splats(-32768), hi = spu_splats(32767);

	v = spu_rlmaska(v, -7);
	v = spu_sel(v, hi, spu_cmpgt(v, hi));
	return spu_sel(v, lo, spu_cmpgt(lo, v));
}

static inline qw tr_s2r(qw v)
{
	return spu_rlmaska(v, -12);
}

/* the low halfwords of the even-column words e and the odd-column ones o, interleaved */
static inline qh tr_pk(qw e, qw o)
{
	return (qh)spu_shuffle((qb)e, (qb)o, mc_pk);
}

/* ---- 4x4 ------------------------------------------------------------------------------------------------------- */
/* the 4 halfwords at h (8-byte aligned) as words */
static const qb tr_w4lo = { 0x80, 0x80, 0, 1, 0x80, 0x80, 2, 3, 0x80, 0x80, 4, 5, 0x80, 0x80, 6, 7 };
static const qb tr_w4hi = { 0x80, 0x80, 8, 9, 0x80, 0x80, 10, 11, 0x80, 0x80, 12, 13, 0x80, 0x80, 14, 15 };

/* the transpose of 4 x 4 words */
static inline void tr_t4(qw *a, qw *b, qw *c, qw *d)
{
	static const qb p0 = { 0, 1, 2, 3, 16, 17, 18, 19, 4, 5, 6, 7, 20, 21, 22, 23 };
	static const qb p1 = { 8, 9, 10, 11, 24, 25, 26, 27, 12, 13, 14, 15, 28, 29, 30, 31 };
	static const qb q0 = { 0, 1, 2, 3, 4, 5, 6, 7, 16, 17, 18, 19, 20, 21, 22, 23 };
	static const qb q1 = { 8, 9, 10, 11, 12, 13, 14, 15, 24, 25, 26, 27, 28, 29, 30, 31 };
	const qw ab0 = (qw)spu_shuffle((qb)*a, (qb)*b, p0), ab1 = (qw)spu_shuffle((qb)*a, (qb)*b, p1);
	const qw cd0 = (qw)spu_shuffle((qb)*c, (qb)*d, p0), cd1 = (qw)spu_shuffle((qb)*c, (qb)*d, p1);

	*a = (qw)spu_shuffle((qb)ab0, (qb)cd0, q0);
	*b = (qw)spu_shuffle((qb)ab0, (qb)cd0, q1);
	*c = (qw)spu_shuffle((qb)ab1, (qb)cd1, q0);
	*d = (qw)spu_shuffle((qb)ab1, (qb)cd1, q1);
}

/* words times a constant: the low halfwords' signed product (the words hold 16-bit values) */
static inline qw tr_mul(qw v, int k)
{
	return spu_madd((qh)v, spu_splats((short)k), spu_splats(0));
}

static inline qw tr_mac(qw v, int k, qw acc)
{
	return spu_madd((qh)v, spu_splats((short)k), acc);
}

/* the 4-point DCT of the four vectors (one column / row per lane; 16-bit values in the words) */
static inline void tr_dct4(qw *x0, qw *x1, qw *x2, qw *x3)
{
	/* (x0 + x2 has 17 bits: the factor 64 in words) */
	const qw e0 = spu_sl(spu_add(*x0, *x2), 6), e1 = spu_sl(spu_sub(*x0, *x2), 6);
	const qw o0 = tr_mac(*x1, 83, tr_mul(*x3, 36)), o1 = tr_mac(*x1, 36, tr_mul(*x3, -83));

	*x0 = spu_add(e0, o0);
	*x1 = spu_add(e1, o1);
	*x2 = spu_sub(e1, o1);
	*x3 = spu_sub(e0, o0);
}

/* the DST of the four vectors: out[i] = sum_j dst[j][i] * in[j] */
static inline void tr_dst4(qw *x0, qw *x1, qw *x2, qw *x3)
{
	const qw a = *x0, b = *x1, c = *x2, d = *x3;

	*x0 = tr_mac(a, 29, tr_mac(b, 74, tr_mac(c, 84, tr_mul(d, 55))));
	*x1 = tr_mac(a, 55, tr_mac(b, 74, tr_mac(c, -29, tr_mul(d, -84))));
	*x2 = tr_mac(a, 74, tr_mac(c, -74, tr_mul(d, 74)));
	*x3 = tr_mac(a, 84, tr_mac(b, -74, tr_mac(c, 55, tr_mul(d, -29))));
}

/* the 4x4 block's residual rows 0-1 (*r01) and 2-3 (*r23) from its coefficients' rows 0-1 (d01) and 2-3 (d23), in
   registers: the DST (dst) or the DCT */
static inline __attribute__((always_inline)) void tr_4x4r(qh d01, qh d23, int dst, qh *r01, qh *r23)
{
	/* rows of d as words: row j lane x = d[j][x] */
	qw a = (qw)spu_shuffle((qb)d01, (qb)d01, tr_w4lo), b = (qw)spu_shuffle((qb)d01, (qb)d01, tr_w4hi);
	qw c = (qw)spu_shuffle((qb)d23, (qb)d23, tr_w4lo), e = (qw)spu_shuffle((qb)d23, (qb)d23, tr_w4hi);

	a = spu_extend((qh)a);
	b = spu_extend((qh)b);
	c = spu_extend((qh)c);
	e = spu_extend((qh)e);
	if (dst)
		tr_dst4(&a, &b, &c, &e);
	else
		tr_dct4(&a, &b, &c, &e);
	a = tr_s1(a);
	b = tr_s1(b);
	c = tr_s1(c);
	e = tr_s1(e);
	tr_t4(&a, &b, &c, &e);
	if (dst)
		tr_dst4(&a, &b, &c, &e);
	else
		tr_dct4(&a, &b, &c, &e);
	tr_t4(&a, &b, &c, &e);
	a = tr_s2(a);
	b = tr_s2(b);
	c = tr_s2(c);
	e = tr_s2(e);
	{
		static const qb p = { 2, 3, 6, 7, 10, 11, 14, 15, 18, 19, 22, 23, 26, 27, 30, 31 };

		*r01 = (qh)spu_shuffle((qb)a, (qb)b, p);
		*r23 = (qh)spu_shuffle((qb)c, (qb)e, p);
	}
}

static void tr_4x4(int16_t *r, const int16_t *d, int dst)
{
	const qh d01 = *(const qh *)d, d23 = *(const qh *)(d + 8);
	/* rows of d as words: row j lane x = d[j][x] */
	qw a = (qw)spu_shuffle((qb)d01, (qb)d01, tr_w4lo), b = (qw)spu_shuffle((qb)d01, (qb)d01, tr_w4hi);
	qw c = (qw)spu_shuffle((qb)d23, (qb)d23, tr_w4lo), e = (qw)spu_shuffle((qb)d23, (qb)d23, tr_w4hi);

	/* (signed: the halfwords' sign into the words' high halves) */
	a = spu_extend((qh)a);
	b = spu_extend((qh)b);
	c = spu_extend((qh)c);
	e = spu_extend((qh)e);
	/* the columns: lane x of output row y */
	if (dst)
		tr_dst4(&a, &b, &c, &e);
	else
		tr_dct4(&a, &b, &c, &e);
	a = tr_s1(a);
	b = tr_s1(b);
	c = tr_s1(c);
	e = tr_s1(e);
	/* the rows: transposed, the same, transposed back */
	tr_t4(&a, &b, &c, &e);
	if (dst)
		tr_dst4(&a, &b, &c, &e);
	else
		tr_dct4(&a, &b, &c, &e);
	tr_t4(&a, &b, &c, &e);
	a = tr_s2(a);
	b = tr_s2(b);
	c = tr_s2(c);
	e = tr_s2(e);
	{
		static const qb p = { 2, 3, 6, 7, 10, 11, 14, 15, 18, 19, 22, 23, 26, 27, 30, 31 };

		*(qh *)r = (qh)spu_shuffle((qb)a, (qb)b, p);
		*(qh *)(r + 8) = (qh)spu_shuffle((qb)c, (qb)e, p);
	}
}

/* ---- 8x8, 16x16, 32x32 ------------------------------------------------------------------------------------------- */
static int16_t tr_g[32 * 32] __attribute__((aligned(16)));

/* the columns of an 8x8 block: g[y][x] = s1(sum_j M8[j][y] d[j][x]) for the first K rows of d (the rest zero),
   unrolled (K = 2, 4, 8: the zero rows a block of records has are whole sub-blocks) */
#define TR_COL8(K)                                                                                                    \
static void tr_col8_##K(int16_t *g, const int16_t *d)                                                                 \
{                                                                                                                     \
	qw ae[8], ao[8];                                                                                                  \
                                                                                                                      \
	_Pragma("GCC unroll 8")                                                                                           \
	for (int y = 0; y < 8; y++)                                                                                       \
		ae[y] = ao[y] = spu_splats(64);   /* (the first stage's rounding) */                                     \
	_Pragma("GCC unroll 8")                                                                                           \
	for (int j = 0; j < K; j++) {                                                                                     \
		const qh dj = *(const qh *)(d + 8 * j), m = *(const qh *)tr_m16[4 * j];                                       \
                                                                                                                      \
		_Pragma("GCC unroll 8")                                                                                       \
		for (int y = 0; y < 8; y++) {                                                                                 \
			const qh k = tr_spl(m, y);                                                                                \
                                                                                                                      \
			ae[y] = spu_mhhadd(dj, k, ae[y]);                                                                         \
			ao[y] = spu_madd(dj, k, ao[y]);                                                                           \
		}                                                                                                             \
	}                                                                                                                 \
	_Pragma("GCC unroll 8")                                                                                           \
	for (int y = 0; y < 8; y++)                                                                                       \
		*(qh *)(g + 8 * y) = tr_pk(tr_s1r(ae[y]), tr_s1r(ao[y]));                                                     \
}

/* the rows of an 8x8 block: r[y][x'] = s2(sum_x g[y][x] M8[x][x']) for the first K columns of g, two rows a turn
   (four multiply chains) */
#define TR_ROW8(K)                                                                                                    \
static void tr_row8_##K(int16_t *r, const int16_t *g)                                                                 \
{                                                                                                                     \
	qh m[K];                                                                                                          \
                                                                                                                      \
	_Pragma("GCC unroll 8")                                                                                           \
	for (int x = 0; x < K; x++)                                                                                       \
		m[x] = *(const qh *)tr_m16[4 * x];                                                                            \
	for (int y = 0; y < 8; y += 2) {                                                                                  \
		const qh g0 = *(const qh *)(g + 8 * y), g1 = *(const qh *)(g + 8 * y + 8);                                    \
		qw ae0 = spu_splats(2048), ao0 = ae0, ae1 = ae0, ao1 = ae0;   /* (the second stage's rounding) */          \
                                                                                                                      \
		_Pragma("GCC unroll 8")                                                                                       \
		for (int x = 0; x < K; x++) {                                                                                 \
			const qh k0 = tr_spl(g0, x), k1 = tr_spl(g1, x);                                                          \
                                                                                                                      \
			ae0 = spu_mhhadd(m[x], k0, ae0);                                                                          \
			ao0 = spu_madd(m[x], k0, ao0);                                                                            \
			ae1 = spu_mhhadd(m[x], k1, ae1);                                                                          \
			ao1 = spu_madd(m[x], k1, ao1);                                                                            \
		}                                                                                                             \
		*(qh *)(r + 8 * y) = tr_pk(tr_s2r(ae0), tr_s2r(ao0));                                                         \
		*(qh *)(r + 8 * y + 8) = tr_pk(tr_s2r(ae1), tr_s2r(ao1));                                                     \
	}                                                                                                                 \
}

TR_COL8(4)
TR_COL8(8)
TR_ROW8(4)
TR_ROW8(8)

/* the transpose of 8 x 8 halfwords (v[i] lane k -> v[k] lane i): three rounds of merges */
static inline void tr_t8(qh *v)
{
	static const qb mh = { 0, 1, 16, 17, 2, 3, 18, 19, 4, 5, 20, 21, 6, 7, 22, 23 };
	static const qb ml = { 8, 9, 24, 25, 10, 11, 26, 27, 12, 13, 28, 29, 14, 15, 30, 31 };
	const qb a0 = (qb)v[0], a1 = (qb)v[1], a2 = (qb)v[2], a3 = (qb)v[3];
	const qb a4 = (qb)v[4], a5 = (qb)v[5], a6 = (qb)v[6], a7 = (qb)v[7];
	const qb b0 = spu_shuffle(a0, a4, mh), b1 = spu_shuffle(a0, a4, ml), b2 = spu_shuffle(a1, a5, mh);
	const qb b3 = spu_shuffle(a1, a5, ml), b4 = spu_shuffle(a2, a6, mh), b5 = spu_shuffle(a2, a6, ml);
	const qb b6 = spu_shuffle(a3, a7, mh), b7 = spu_shuffle(a3, a7, ml);
	const qb c0 = spu_shuffle(b0, b4, mh), c1 = spu_shuffle(b0, b4, ml), c2 = spu_shuffle(b1, b5, mh);
	const qb c3 = spu_shuffle(b1, b5, ml), c4 = spu_shuffle(b2, b6, mh), c5 = spu_shuffle(b2, b6, ml);
	const qb c6 = spu_shuffle(b3, b7, mh), c7 = spu_shuffle(b3, b7, ml);

	v[0] = (qh)spu_shuffle(c0, c4, mh);
	v[1] = (qh)spu_shuffle(c0, c4, ml);
	v[2] = (qh)spu_shuffle(c1, c5, mh);
	v[3] = (qh)spu_shuffle(c1, c5, ml);
	v[4] = (qh)spu_shuffle(c2, c6, mh);
	v[5] = (qh)spu_shuffle(c2, c6, ml);
	v[6] = (qh)spu_shuffle(c3, c7, mh);
	v[7] = (qh)spu_shuffle(c3, c7, ml);
}

/* one stage of a block of n = 16 / 32, both stages alike: out = the transpose of S(sum_j M[j][y] in[j][x]) - the
   input's columns 8 at a time (ncols of them), its rows j < nrows (the rest zero; a multiple of 4), with the partial
   butterflies of HM's partialButterflyInverse16 / 32 (transMatrix's rows of even j are symmetric, those of odd j
   antisymmetric, at every level): the odd rows give O[y] (y < n / 2), the rows 2 mod 4 EO[y] (y < n / 4), the rows 4
   mod 8 EEO, (32: the rows 8 mod 16 EEEO,) the rows 0 mod n / 4 the last level; then E, EE, .. by sums and
   differences and out[y] = E[y] + O[y], out[n - 1 - y] = E[y] - O[y] - every sum exact, the stage's rounding in the
   last level's accumulators (every output takes it once). Each accumulator a pair of word vectors: the even columns
   (mpyhha) and the odd ones (mpya), the matrix entries splatted against the 8 columns; the outputs of 8 y as 8
   vectors of the 8 columns, transposed (tr_t8) into the rows x of out. The first stage (S = tr_s1) from d writes g^T;
   the second (tr_s2) from g^T writes r. */
/* row j of in (columns x0 .. x0 + 7: d) times tr_m16[j * step][0 .. ny) into ae (even columns) and ao (odd ones) */
#define TR_ROW(N, D, J, NY, AE, AO)                                                                                   \
	do {                                                                                                              \
		const int16_t *m_ = tr_m16[(J) * (32 / (N))];                                                                 \
                                                                                                                      \
		_Pragma("GCC unroll 2")                                                                                       \
		for (int y8 = 0; y8 < (NY); y8 += 8) {                                                                        \
			const qh mm = *(const qh *)(m_ + y8);                                                                     \
                                                                                                                      \
			_Pragma("GCC unroll 8")                                                                                   \
			for (int y = 0; y < ((NY) < 8 ? (NY) : 8); y++) {                                                         \
				const qh k = tr_spl(mm, y);                                                                           \
                                                                                                                      \
				AE[y8 + y] = spu_mhhadd(D, k, AE[y8 + y]);                                                            \
				AO[y8 + y] = spu_madd(D, k, AO[y8 + y]);                                                              \
			}                                                                                                         \
		}                                                                                                             \
	} while (0)

/* the outputs y0 .. y0 + 7 and n - 8 - y0 .. n - 1 - y0 from E and O, transposed into out */
#define TR_OUT8(N, S)                                                                                                 \
	_Pragma("GCC unroll 2")                                                                                           \
	for (int y0 = 0; y0 < (N) / 2; y0 += 8) {                                                                         \
		qh t[8], u[8];                                                                                                \
                                                                                                                      \
		_Pragma("GCC unroll 8")                                                                                       \
		for (int y = 0; y < 8; y++) {                                                                                 \
			t[y] = tr_pk(S(spu_add(ee[y0 + y], oe[y0 + y])), S(spu_add(eo[y0 + y], oo[y0 + y])));                    \
			u[7 - y] = tr_pk(S(spu_sub(ee[y0 + y], oe[y0 + y])), S(spu_sub(eo[y0 + y], oo[y0 + y])));                 \
		}                                                                                                             \
		tr_t8(t);                                                                                                     \
		tr_t8(u);                                                                                                     \
		_Pragma("GCC unroll 8")                                                                                       \
		for (int i = 0; i < 8; i++) {                                                                                 \
			*(qh *)(out + (N) * (x0 + i) + y0) = t[i];                                                                \
			*(qh *)(out + (N) * (x0 + i) + (N) - 8 - y0) = u[i];                                                      \
		}                                                                                                             \
	}

/* a level of the butterfly: lo[k] = a[k] + b[k], lo[m - 1 - k] = a[k] - b[k] (k < m / 2), both column halves */
#define TR_BFLY(M, LE, LO, AE, AO, BE, BO)                                                                            \
	_Pragma("GCC unroll 8")                                                                                           \
	for (int k = 0; k < (M) / 2; k++) {                                                                               \
		LE[k] = spu_add(AE[k], BE[k]);                                                                                \
		LO[k] = spu_add(AO[k], BO[k]);                                                                                \
		LE[(M) - 1 - k] = spu_sub(AE[k], BE[k]);                                                                      \
		LO[(M) - 1 - k] = spu_sub(AO[k], BO[k]);                                                                      \
	}

/* The rows four a turn (nrows is a multiple of 4): j0 + 1, j0 + 3 into O, j0 + 2 into EO, j0 into the level its j0
   belongs to - every level's accumulation made with row j0's data masked to 0 but in its own (no branch). */
static void tr_pass32(int16_t *out, const int16_t *in, int ncols, int nrows, int second)
{
	const qw rnd = spu_splats(second ? 2048 : 64), z = spu_splats(0);

	for (int x0 = 0; x0 < ncols; x0 += 8) {
		qw oe[16], oo[16], eoe[8], eoo[8], eeoe[4], eeoo[4], e3oe[2], e3oo[2], e4e[2], e4o[2];
		qw eee[4], eeo[4], e2e[8], e2o[8], ee[16], eo[16];

		_Pragma("GCC unroll 16")
		for (int y = 0; y < 16; y++)
			oe[y] = oo[y] = z;
		_Pragma("GCC unroll 8")
		for (int y = 0; y < 8; y++)
			eoe[y] = eoo[y] = z;
		_Pragma("GCC unroll 4")
		for (int y = 0; y < 4; y++)
			eeoe[y] = eeoo[y] = z;
		e3oe[0] = e3oe[1] = e3oo[0] = e3oo[1] = z;
		e4e[0] = e4e[1] = e4o[0] = e4o[1] = rnd;       /* (the stage's rounding) */
		for (int j0 = 0; j0 < nrows; j0 += 4) {
			const int16_t *r = in + 32 * j0 + x0;
			const qh d0 = *(const qh *)r, d1 = *(const qh *)(r + 32), d2 = *(const qh *)(r + 64);
			const qh d3 = *(const qh *)(r + 96);
			/* (row j0: EEO when j0 % 8 == 4, EEEO when j0 % 16 == 8, EEEE when j0 % 16 == 0) */
			const qh m4 = spu_splats((short)-((j0 & 4) != 0)), m8 = spu_splats((short)-((j0 & 12) == 8));
			const qh m0 = spu_splats((short)-((j0 & 12) == 0));
			const qh da = spu_and(d0, m4), db = spu_and(d0, m8), dc = spu_and(d0, m0);

			TR_ROW(32, d1, j0 + 1, 16, oe, oo);
			TR_ROW(32, d3, j0 + 3, 16, oe, oo);
			TR_ROW(32, d2, j0 + 2, 8, eoe, eoo);
			TR_ROW(32, da, j0, 4, eeoe, eeoo);
			TR_ROW(32, db, j0, 2, e3oe, e3oo);
			TR_ROW(32, dc, j0, 2, e4e, e4o);
		}
		TR_BFLY(4, eee, eeo, e4e, e4o, e3oe, e3oo)     /* EEE = EEEE +- EEEO */
		TR_BFLY(8, e2e, e2o, eee, eeo, eeoe, eeoo)     /* EE = EEE +- EEO */
		TR_BFLY(16, ee, eo, e2e, e2o, eoe, eoo)        /* E = EE +- EO */
		if (second) {
			TR_OUT8(32, tr_s2r)
		} else {
			TR_OUT8(32, tr_s1r)
		}
	}
}

static void tr_pass16(int16_t *out, const int16_t *in, int ncols, int nrows, int second)
{
	const qw rnd = spu_splats(second ? 2048 : 64), z = spu_splats(0);

	for (int x0 = 0; x0 < ncols; x0 += 8) {
		qw oe[8], oo[8], eoe[4], eoo[4], e2oe[2], e2oo[2], e3e[2], e3o[2];
		qw e2e[4], e2o[4], ee[8], eo[8];

		_Pragma("GCC unroll 8")
		for (int y = 0; y < 8; y++)
			oe[y] = oo[y] = z;
		_Pragma("GCC unroll 4")
		for (int y = 0; y < 4; y++)
			eoe[y] = eoo[y] = z;
		e2oe[0] = e2oe[1] = e2oo[0] = e2oo[1] = z;
		e3e[0] = e3e[1] = e3o[0] = e3o[1] = rnd;       /* (the stage's rounding) */
		for (int j0 = 0; j0 < nrows; j0 += 4) {
			const int16_t *r = in + 16 * j0 + x0;
			const qh d0 = *(const qh *)r, d1 = *(const qh *)(r + 16), d2 = *(const qh *)(r + 32);
			const qh d3 = *(const qh *)(r + 48);
			/* (row j0: EEO when j0 % 8 == 4, EEE when j0 % 8 == 0) */
			const qh m4 = spu_splats((short)-((j0 & 4) != 0));
			const qh da = spu_and(d0, m4), dc = spu_andc(d0, m4);

			TR_ROW(16, d1, j0 + 1, 8, oe, oo);
			TR_ROW(16, d3, j0 + 3, 8, oe, oo);
			TR_ROW(16, d2, j0 + 2, 4, eoe, eoo);
			TR_ROW(16, da, j0, 2, e2oe, e2oo);
			TR_ROW(16, dc, j0, 2, e3e, e3o);
		}
		TR_BFLY(4, e2e, e2o, e3e, e3o, e2oe, e2oo)     /* EE = EEE +- EEO */
		TR_BFLY(8, ee, eo, e2e, e2o, eoe, eoo)         /* E = EE +- EO */
		if (second) {
			TR_OUT8(16, tr_s2r)
		} else {
			TR_OUT8(16, tr_s1r)
		}
	}
}

/* r (n x n residuals) from d: hevc_tr_idct */
static void px_idct(int16_t *r, const int16_t *d, int log2n, int nzw, int nzh)
{
	switch (log2n) {
	case 2:
		tr_4x4(r, d, 0);
		break;
	case 3:
		/* (nzw, nzh: multiples of 4, the records' sub-blocks) */
		if (nzh <= 4)
			tr_col8_4(tr_g, d);
		else
			tr_col8_8(tr_g, d);
		if (nzw <= 4)
			tr_row8_4(r, tr_g);
		else
			tr_row8_8(r, tr_g);
		break;
	case 4:
		/* (the first stage writes g^T's rows x < nzw rounded up to 8; the second reads its rows x < nzw) */
		tr_pass16(tr_g, d, nzw, nzh, 0);
		tr_pass16(r, tr_g, 16, nzw, 1);
		break;
	default:
		tr_pass32(tr_g, d, nzw, nzh, 0);
		tr_pass32(r, tr_g, 32, nzw, 1);
		break;
	}
}

/* the 4x4 DST: hevc_tr_idst4 */
static void px_idst(int16_t *r, const int16_t *d)
{
	tr_4x4(r, d, 1);
}

/* transform skip (4x4): r = ((d << 7) + 2048) >> 12 = (d + 16) >> 5 */
static void px_tskip(int16_t *r, const int16_t *d)
{
	const qh k16 = spu_splats((short)16);

	/* (d + 16 may pass 32767: in words) */
	for (int i = 0; i < 2; i++) {
		const qh v = ((const qh *)d)[i];
		const qw e = spu_rlmaska(spu_mhhadd(v, spu_splats((short)1), spu_splats(16)), -5);
		const qw o = spu_rlmaska(spu_madd(v, spu_splats((short)1), spu_splats(16)), -5);

		((qh *)r)[i] = tr_pk(e, o);
	}
	(void)k16;
}

/* 8.6.7: dst = Clip1(dst + r), an n x n block in a window (rows of n residuals). The window's rows are 16-aligned and
   a block lies at a multiple of its size from a 16-aligned column, so a row of n <= 16 samples is in one quadword
   (4x4: at byte 0, 4, 8 or 12; 8x8: 0 or 8) and rows of 16 and 32 are aligned: every row loaded and stored as its
   quadwords, the samples unpacked to halfwords, the residual added, clipped (below 0: 0, above 255: low byte 0xFF)
   and packed back into their bytes. 4x4: two rows a vector. */
static const qb pa_u4 = { 0x80, 0, 0x80, 1, 0x80, 2, 0x80, 3, 0x80, 16, 0x80, 17, 0x80, 18, 0x80, 19 };
static const qb pa_m4[4][2] = {
	{ { 17, 19, 21, 23, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15 }, { 25, 27, 29, 31, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15 } },
	{ { 0, 1, 2, 3, 17, 19, 21, 23, 8, 9, 10, 11, 12, 13, 14, 15 }, { 0, 1, 2, 3, 25, 27, 29, 31, 8, 9, 10, 11, 12, 13, 14, 15 } },
	{ { 0, 1, 2, 3, 4, 5, 6, 7, 17, 19, 21, 23, 12, 13, 14, 15 }, { 0, 1, 2, 3, 4, 5, 6, 7, 25, 27, 29, 31, 12, 13, 14, 15 } },
	{ { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 17, 19, 21, 23 }, { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 25, 27, 29, 31 } }
};
static const qb pa_m8[2] = {
	{ 17, 19, 21, 23, 25, 27, 29, 31, 8, 9, 10, 11, 12, 13, 14, 15 },
	{ 0, 1, 2, 3, 4, 5, 6, 7, 17, 19, 21, 23, 25, 27, 29, 31 }
};

static inline qh pa_clip(qh v)
{
	v = spu_andc(v, spu_rlmaska(v, -15));
	return spu_or(v, (qh)spu_cmpgt(v, spu_splats((short)255)));
}

/* 8.6.7 with every residual r (a DC-only block): as px_add */
static void px_add_dc(uint8_t *dst, int ds, int r, int log2n)
{
	const unsigned o = (unsigned)((uintptr_t)dst & 15);
	qb *q = (qb *)((uintptr_t)dst & ~(uintptr_t)15);
	const int qs = ds >> 4, n = 1 << log2n;
	const qh rv = spu_splats((short)r);

	if (log2n == 2) {
		const qb u = (qb)spu_add((qhu)pa_u4, spu_splats((unsigned short)o));
		const qb m0 = pa_m4[o >> 2][0], m1 = pa_m4[o >> 2][1];
		const qb a0 = q[0], a1 = q[qs], a2 = q[2 * qs], a3 = q[3 * qs];
		const qh v0 = pa_clip(spu_add((qh)spu_shuffle(a0, a1, u), rv));
		const qh v1 = pa_clip(spu_add((qh)spu_shuffle(a2, a3, u), rv));

		q[0] = spu_shuffle(a0, (qb)v0, m0);
		q[qs] = spu_shuffle(a1, (qb)v0, m1);
		q[2 * qs] = spu_shuffle(a2, (qb)v1, m0);
		q[3 * qs] = spu_shuffle(a3, (qb)v1, m1);
	} else if (log2n == 3) {
		const qb u = o ? px_hi8 : px_lo8, m = pa_m8[o >> 3];

		_Pragma("GCC unroll 4")
		for (int y = 0; y < 8; y += 2) {
			const qb a0 = q[y * qs], a1 = q[(y + 1) * qs];

			q[y * qs] = spu_shuffle(a0, (qb)pa_clip(spu_add((qh)spu_shuffle(a0, a0, u), rv)), m);
			q[(y + 1) * qs] = spu_shuffle(a1, (qb)pa_clip(spu_add((qh)spu_shuffle(a1, a1, u), rv)), m);
		}
	} else {
		/* (16 or 32 samples a row: two quadwords a turn - two rows of 16 or a row of 32 - loaded before the stores,
		   the rows' pointers stepped) */
		const int two = n == 16, st = two ? 2 * qs : qs, o1 = two ? qs : 1;

		for (int y = 0; y < n; y += 1 + two, q += st) {
			const qb a = q[0], b = q[o1];

			q[0] = px_pack_clip(spu_add((qh)spu_shuffle(a, a, px_lo8), rv), spu_add((qh)spu_shuffle(a, a, px_hi8), rv));
			q[o1] = px_pack_clip(spu_add((qh)spu_shuffle(b, b, px_lo8), rv), spu_add((qh)spu_shuffle(b, b, px_hi8), rv));
		}
	}
}

static inline __attribute__((always_inline)) void px_add(uint8_t *dst, int ds, const int16_t *r, int log2n)
{
	const unsigned o = (unsigned)((uintptr_t)dst & 15);
	qb *q = (qb *)((uintptr_t)dst & ~(uintptr_t)15);
	const int qs = ds >> 4;                  /* (quadwords a row) */
	const qh *rr = (const qh *)r;

	if (log2n == 2) {
		const qb u = (qb)spu_add((qhu)pa_u4, spu_splats((unsigned short)o));
		const qb m0 = pa_m4[o >> 2][0], m1 = pa_m4[o >> 2][1];
		const qb a0 = q[0], a1 = q[qs], a2 = q[2 * qs], a3 = q[3 * qs];
		const qh v0 = pa_clip(spu_add((qh)spu_shuffle(a0, a1, u), rr[0]));
		const qh v1 = pa_clip(spu_add((qh)spu_shuffle(a2, a3, u), rr[1]));

		q[0] = spu_shuffle(a0, (qb)v0, m0);
		q[qs] = spu_shuffle(a1, (qb)v0, m1);
		q[2 * qs] = spu_shuffle(a2, (qb)v1, m0);
		q[3 * qs] = spu_shuffle(a3, (qb)v1, m1);
	} else if (log2n == 3) {
		const qb u = o ? px_hi8 : px_lo8, m = pa_m8[o >> 3];

		_Pragma("GCC unroll 4")
		for (int y = 0; y < 8; y += 2) {
			const qb a0 = q[y * qs], a1 = q[(y + 1) * qs];
			const qh v0 = pa_clip(spu_add((qh)spu_shuffle(a0, a0, u), rr[y]));
			const qh v1 = pa_clip(spu_add((qh)spu_shuffle(a1, a1, u), rr[y + 1]));

			q[y * qs] = spu_shuffle(a0, (qb)v0, m);
			q[(y + 1) * qs] = spu_shuffle(a1, (qb)v1, m);
		}
	} else if (log2n == 4) {
		/* (16 samples a row: four rows a turn; the next turn's quadwords loaded before the turn's stores - a store
		   of bytes may alias anything for the compiler, which would keep the turns apart otherwise - the last turn's
		   "next" its own again; the rows' pointers stepped, no multiply) */
		const int q2 = 2 * qs;
		qb a0 = q[0], a1 = q[qs], a2 = q[q2], a3 = q[q2 + qs];
		qh r0 = rr[0], r1 = rr[1], r2 = rr[2], r3 = rr[3], r4 = rr[4], r5 = rr[5], r6 = rr[6], r7 = rr[7];

#define PA_ROW(a, x, y) px_pack_clip(spu_add((qh)spu_shuffle(a, a, px_lo8), x), spu_add((qh)spu_shuffle(a, a, px_hi8), y))
		for (int y = 0; y < 16; y += 4) {
			const qb v0 = PA_ROW(a0, r0, r1), v1 = PA_ROW(a1, r2, r3), v2 = PA_ROW(a2, r4, r5), v3 = PA_ROW(a3, r6, r7);
			qb *const qc = q;
			const int nx = -(y + 4 < 16);

			q += 2 * q2 & nx;
			rr += 8 & nx;
			a0 = q[0]; a1 = q[qs]; a2 = q[q2]; a3 = q[q2 + qs];
			r0 = rr[0]; r1 = rr[1]; r2 = rr[2]; r3 = rr[3]; r4 = rr[4]; r5 = rr[5]; r6 = rr[6]; r7 = rr[7];
			qc[0] = v0;
			qc[qs] = v1;
			qc[q2] = v2;
			qc[q2 + qs] = v3;
		}
	} else {
		/* (32 samples a row: two rows a turn, as 16) */
		qb a0 = q[0], a1 = q[1], a2 = q[qs], a3 = q[qs + 1];
		qh r0 = rr[0], r1 = rr[1], r2 = rr[2], r3 = rr[3], r4 = rr[4], r5 = rr[5], r6 = rr[6], r7 = rr[7];

		for (int y = 0; y < 32; y += 2) {
			const qb v0 = PA_ROW(a0, r0, r1), v1 = PA_ROW(a1, r2, r3), v2 = PA_ROW(a2, r4, r5), v3 = PA_ROW(a3, r6, r7);
			qb *const qc = q;
			const int nx = -(y + 2 < 32);

			q += 2 * qs & nx;
			rr += 8 & nx;
			a0 = q[0]; a1 = q[1]; a2 = q[qs]; a3 = q[qs + 1];
			r0 = rr[0]; r1 = rr[1]; r2 = rr[2]; r3 = rr[3]; r4 = rr[4]; r5 = rr[5]; r6 = rr[6]; r7 = rr[7];
			qc[0] = v0;
			qc[1] = v1;
			qc[qs] = v2;
			qc[qs + 1] = v3;
		}
#undef PA_ROW
	}
}

#endif
