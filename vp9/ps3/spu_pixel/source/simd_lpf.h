/* TEE VP9 SPU Test, pixel SPU: libvpx's loop filter with SIMD, a whole superblock plane at a time (included by main.c:
   on the SPU, and in the Mac model with TVP9_MAC_SIMD). Replaces vp9_filter_block_plane_ss00 / ss11 with their edge
   filters (vpx_lpf_*), bit for bit.

   Vertical edges: the plane (rows 0..63, columns -16..63) is transposed once (16x16 blocks, 4 stages of 16 shuffles),
   so its columns become rows; every vertical edge is then a run of 16 lanes = 16 pixel rows = two 8x8 block rows, each
   half with its own filter (none / 4 / 8 / 16) and level; transposed back at the end. Horizontal edges: 16 lanes = two
   8x8 block columns of a row. libvpx's order is kept where it matters: per pixel row (column), edges left to right
   (top to bottom), the 4x4 inner edge after its block edge. libvpx's quirk is kept too: a 16-filter pair (two block rows
   of a vertical edge, two neighbouring columns of a horizontal one) uses the first block's level for both.

   The filter arithmetic: masks on bytes, filter4 in 16-bit halfwords with libvpx's clamps (the pixels 0..255: the 0x80
   of libvpx's signed values drops out of the differences), filter8 / filter16 as running sums in halfwords. Lanes that a filter does not take keep their bytes. Needs simd_mc.h (qb, qh, mc_lo,
   mc_hi). */

static qb lf_ib0, lf_ib1, lf_ih0, lf_ih1, lf_iw0, lf_iw1;   /* the transpose: interleave bytes / halfwords / words */
static qb lf_pk_lo, lf_pk_hi;           /* two halfword vectors (even lanes, odd lanes) -> their low / high bytes */
static qb lf_half[4];                   /* lanes: none, 0..7, 8..15, all */
#if !PIX_CDEC
enum { lf_c = 0 };                      /* (the production variant, the test variant without TVP9_PIX_C_DECODE: no C loop
                                           filter in the decode) */
#else
static int lf_c;                        /* this job: libvpx's C loop filter */
#endif

static void lf_init(void)
{
	int i;

	for (i = 0; i < 16; i++) {
		((uint8_t *)&lf_ib0)[i] = (uint8_t)((i & 1) ? 16 + (i >> 1) : i >> 1);
		((uint8_t *)&lf_ib1)[i] = (uint8_t)((i & 1) ? 24 + (i >> 1) : 8 + (i >> 1));
		((uint8_t *)&lf_ih0)[i] = (uint8_t)(((i & 3) < 2 ? 0 : 16) + 2 * (i >> 2) + (i & 1));
		((uint8_t *)&lf_ih1)[i] = (uint8_t)(((i & 3) < 2 ? 0 : 16) + 8 + 2 * (i >> 2) + (i & 1));
		((uint8_t *)&lf_iw0)[i] = (uint8_t)(((i & 7) < 4 ? 0 : 16) + 4 * (i >> 3) + (i & 3));
		((uint8_t *)&lf_iw1)[i] = (uint8_t)(((i & 7) < 4 ? 0 : 16) + 8 + 4 * (i >> 3) + (i & 3));
		((uint8_t *)&lf_pk_lo)[i] = (uint8_t)(((i & 1) ? 16 : 0) + (i & ~1) + 1);
		((uint8_t *)&lf_pk_hi)[i] = (uint8_t)(((i & 1) ? 16 : 0) + (i & ~1));
		((uint8_t *)&lf_half[0])[i] = 0;
		((uint8_t *)&lf_half[1])[i] = (uint8_t)(i < 8 ? 0xFF : 0);
		((uint8_t *)&lf_half[2])[i] = (uint8_t)(i < 8 ? 0 : 0xFF);
		((uint8_t *)&lf_half[3])[i] = 0xFF;
	}
}

/* a 16x16 byte block, all in registers: the 16 rows at src (stride ss) go out as 16 columns at dst (stride ds) */
static inline __attribute__((always_inline)) void lf_tblock_p(const uint8_t *src, int ss, uint8_t *dst, int ds, const qb ib0,
                                                              const qb ib1, const qb ih0, const qb ih1, const qb iw0, const qb iw1,
                                                              const qb id0, const qb id1)
{
	const uint8_t *s1 = src + ss, *s2 = s1 + ss, *s3 = s2 + ss, *s4 = s3 + ss, *s5 = s4 + ss, *s6 = s5 + ss, *s7 = s6 + ss;
	const uint8_t *s8 = s7 + ss, *s9 = s8 + ss, *s10 = s9 + ss, *s11 = s10 + ss, *s12 = s11 + ss, *s13 = s12 + ss, *s14 = s13 + ss;
	const uint8_t *s15 = s14 + ss;
	const qb m0 = *(const qb *)src, m1 = *(const qb *)s1, m2 = *(const qb *)s2, m3 = *(const qb *)s3, m4 = *(const qb *)s4;
	const qb m5 = *(const qb *)s5, m6 = *(const qb *)s6, m7 = *(const qb *)s7, m8 = *(const qb *)s8, m9 = *(const qb *)s9;
	const qb m10 = *(const qb *)s10, m11 = *(const qb *)s11, m12 = *(const qb *)s12, m13 = *(const qb *)s13;
	const qb m14 = *(const qb *)s14, m15 = *(const qb *)s15;
	const qb a0 = spu_shuffle(m0, m1, ib0), a8 = spu_shuffle(m0, m1, ib1), a1 = spu_shuffle(m2, m3, ib0), a9 = spu_shuffle(m2, m3, ib1);
	const qb a2 = spu_shuffle(m4, m5, ib0), a10 = spu_shuffle(m4, m5, ib1), a3 = spu_shuffle(m6, m7, ib0), a11 = spu_shuffle(m6, m7, ib1);
	const qb a4 = spu_shuffle(m8, m9, ib0), a12 = spu_shuffle(m8, m9, ib1), a5 = spu_shuffle(m10, m11, ib0);
	const qb a13 = spu_shuffle(m10, m11, ib1), a6 = spu_shuffle(m12, m13, ib0), a14 = spu_shuffle(m12, m13, ib1);
	const qb a7 = spu_shuffle(m14, m15, ib0), a15 = spu_shuffle(m14, m15, ib1);
	const qb b0 = spu_shuffle(a0, a1, ih0), b4 = spu_shuffle(a0, a1, ih1), b8 = spu_shuffle(a8, a9, ih0), b12 = spu_shuffle(a8, a9, ih1);
	const qb b1 = spu_shuffle(a2, a3, ih0), b5 = spu_shuffle(a2, a3, ih1), b9 = spu_shuffle(a10, a11, ih0);
	const qb b13 = spu_shuffle(a10, a11, ih1), b2 = spu_shuffle(a4, a5, ih0), b6 = spu_shuffle(a4, a5, ih1);
	const qb b10 = spu_shuffle(a12, a13, ih0), b14 = spu_shuffle(a12, a13, ih1), b3 = spu_shuffle(a6, a7, ih0);
	const qb b7 = spu_shuffle(a6, a7, ih1), b11 = spu_shuffle(a14, a15, ih0), b15 = spu_shuffle(a14, a15, ih1);
	const qb c0 = spu_shuffle(b0, b1, iw0), c1 = spu_shuffle(b0, b1, iw1), c2 = spu_shuffle(b2, b3, iw0), c3 = spu_shuffle(b2, b3, iw1);
	const qb c4 = spu_shuffle(b4, b5, iw0), c5 = spu_shuffle(b4, b5, iw1), c6 = spu_shuffle(b6, b7, iw0), c7 = spu_shuffle(b6, b7, iw1);
	const qb c8 = spu_shuffle(b8, b9, iw0), c9 = spu_shuffle(b8, b9, iw1), c10 = spu_shuffle(b10, b11, iw0);
	const qb c11 = spu_shuffle(b10, b11, iw1), c12 = spu_shuffle(b12, b13, iw0), c13 = spu_shuffle(b12, b13, iw1);
	const qb c14 = spu_shuffle(b14, b15, iw0), c15 = spu_shuffle(b14, b15, iw1);
	uint8_t *d1 = dst + ds, *d2 = d1 + ds, *d3 = d2 + ds, *d4 = d3 + ds, *d5 = d4 + ds, *d6 = d5 + ds, *d7 = d6 + ds, *d8 = d7 + ds;
	uint8_t *d9 = d8 + ds, *d10 = d9 + ds, *d11 = d10 + ds, *d12 = d11 + ds, *d13 = d12 + ds, *d14 = d13 + ds, *d15 = d14 + ds;

	*(qb *)dst = spu_shuffle(c0, c2, id0);
	*(qb *)d1 = spu_shuffle(c0, c2, id1);
	*(qb *)d2 = spu_shuffle(c1, c3, id0);
	*(qb *)d3 = spu_shuffle(c1, c3, id1);
	*(qb *)d4 = spu_shuffle(c4, c6, id0);
	*(qb *)d5 = spu_shuffle(c4, c6, id1);
	*(qb *)d6 = spu_shuffle(c5, c7, id0);
	*(qb *)d7 = spu_shuffle(c5, c7, id1);
	*(qb *)d8 = spu_shuffle(c8, c10, id0);
	*(qb *)d9 = spu_shuffle(c8, c10, id1);
	*(qb *)d10 = spu_shuffle(c9, c11, id0);
	*(qb *)d11 = spu_shuffle(c9, c11, id1);
	*(qb *)d12 = spu_shuffle(c12, c14, id0);
	*(qb *)d13 = spu_shuffle(c12, c14, id1);
	*(qb *)d14 = spu_shuffle(c13, c15, id0);
	*(qb *)d15 = spu_shuffle(c13, c15, id1);
}

static inline __attribute__((always_inline)) void lf_tblock(const uint8_t *src, int ss, uint8_t *dst, int ds)
{
	lf_tblock_p(src, ss, dst, ds, lf_ib0, lf_ib1, lf_ih0, lf_ih1, lf_iw0, lf_iw1, mc_lo, mc_hi);
}

/* (pixel-4k60) bytes as halfwords 0..255 by shuffles (the odd pipe; the even pipe's rothmi / andi were its busiest
   work in filter8 / filter16): the even bytes (lanes 0, 2, .. 14), the odd ones */
static const vec_uchar16 lf_ze = { 0x80, 0, 0x80, 2, 0x80, 4, 0x80, 6, 0x80, 8, 0x80, 10, 0x80, 12, 0x80, 14 };
static const vec_uchar16 lf_zo = { 0x80, 1, 0x80, 3, 0x80, 5, 0x80, 7, 0x80, 9, 0x80, 11, 0x80, 13, 0x80, 15 };
#define LF_UE(x) ((qh)spu_shuffle((qb)(x), (qb)(x), lf_ze))                   /* the even bytes, 0..255 */
#define LF_UO(x) ((qh)spu_shuffle((qb)(x), (qb)(x), lf_zo))                   /* the odd bytes, 0..255 */

static inline __attribute__((always_inline)) int lf_any(qb m)
{
	return spu_extract(spu_gather(m), 0) != 0;
}

/* bytes >> 1 */
static inline __attribute__((always_inline)) qb lf_shr1(qb a)
{
	return spu_and((qb)spu_rlmask((vec_ushort8)a, -1), spu_splats((unsigned char)0x7F));
}

/* halfwords 0..255 -> bytes */
static inline __attribute__((always_inline)) qb lf_pack_u(qh e, qh o)
{
	return spu_shuffle((qb)e, (qb)o, lf_pk_lo);
}

/* (pixel-4k60) halfwords e (the even lanes), o (the odd ones) -> 16 bytes: their low bytes v, high bytes g */
static inline __attribute__((always_inline)) qb lf_lo8(qh e, qh o)
{
	return spu_shuffle((qb)e, (qb)o, lf_pk_lo);
}

static inline __attribute__((always_inline)) qb lf_hi8(qh e, qh o)
{
	return spu_shuffle((qb)e, (qb)o, lf_pk_hi);
}

/* signed halfwords in -256..511 -> clipped to 0..255 as bytes: v where g is 0, 255 where g > 0, 0 where g < 0 (as
   itx_px) */
static inline __attribute__((always_inline)) qb lf_clip(qh e, qh o)
{
	const qb zero = spu_splats((unsigned char)0), v = lf_lo8(e, o), g = lf_hi8(e, o);

	return spu_sel(spu_cmpgt((vec_char16)g, (vec_char16)zero), v, spu_cmpeq(g, zero));
}

/* a byte mask (0x00 / 0xFF) as the halfword masks of its even bytes and of its odd ones (shuffles) */
static const vec_uchar16 lf_me = { 0, 0, 2, 2, 4, 4, 6, 6, 8, 8, 10, 10, 12, 12, 14, 14 };
static const vec_uchar16 lf_mo = { 1, 1, 3, 3, 5, 5, 7, 7, 9, 9, 11, 11, 13, 13, 15, 15 };

/* libvpx's filter4 on 8 lanes, the pixels p1..q1 as halfwords 0..255 (libvpx's ps1 - qs1 is p1 - q1: the 0x80 drops
   out of the differences), hev and msk halfword masks; the results unclipped (lf_clip clips them). (pixel-4k60)
   filter1 = clamp(b + 4) >> 3 and filter2 = clamp(b + 3) >> 3 with b = clamp(..) & mask are those of b clamped to
   -128..123 without their own clamps (b of 124..127 gives 15 for both, as 123 does): one clamp less */
static inline __attribute__((always_inline)) void lf_f4h(qh p1, qh p0, qh q0, qh q1, qh hev, qh msk, qh *op1, qh *op0, qh *oq0,
                                                         qh *oq1)
{
	const qh c127 = spu_splats((short)127), c123 = spu_splats((short)123), cm128 = spu_splats((short)-128);
	const qh t = spu_sub(q0, p0);
	qh a = spu_sub(p1, q1), s, f1, f2, c;

	a = spu_sel(a, c127, spu_cmpgt(a, c127));
	a = spu_and(spu_sel(a, cm128, spu_cmpgt(cm128, a)), hev);
	s = spu_add(a, spu_add(spu_add(t, t), t));
	s = spu_sel(s, c123, spu_cmpgt(s, c123));
	s = spu_and(spu_sel(s, cm128, spu_cmpgt(cm128, s)), msk);
	f1 = spu_rlmaska(spu_add(s, (short)4), -3);
	f2 = spu_rlmaska(spu_add(s, (short)3), -3);
	c = spu_andc(spu_rlmaska(spu_add(f1, (short)1), -1), hev);
	*oq0 = spu_sub(q0, f1);
	*op0 = spu_add(p0, f2);
	*oq1 = spu_sub(q1, c);
	*op1 = spu_add(p1, c);
}

/* libvpx's filter4 on 16 lanes (vpx_dsp/loopfilter.c's filter4, bit for bit). (pixel-4k60) The pixels, hev and the
   mask go into halfwords by shuffles (the odd pipe; before: rotmahi / xsbh and the 0x80 flips on the even pipe), the
   results out by lf_clip (3 instructions for 16 lanes, before 5 with the 0x80 flip): about 64 instructions on the even
   pipe instead of 100 */
static inline __attribute__((always_inline)) void lf_f4(qb p1, qb p0, qb q0, qb q1, qb hev, qb mask, qb *op1, qb *op0, qb *oq0, qb *oq1)
{
	const qb ze = lf_ze, zo = lf_zo, me = lf_me, mo = lf_mo;
	qh e1, e0, e2, e3, o1, o0, o2, o3;

	lf_f4h((qh)spu_shuffle(p1, p1, ze), (qh)spu_shuffle(p0, p0, ze), (qh)spu_shuffle(q0, q0, ze), (qh)spu_shuffle(q1, q1, ze),
	       (qh)spu_shuffle(hev, hev, me), (qh)spu_shuffle(mask, mask, me), &e1, &e0, &e2, &e3);
	lf_f4h((qh)spu_shuffle(p1, p1, zo), (qh)spu_shuffle(p0, p0, zo), (qh)spu_shuffle(q0, q0, zo), (qh)spu_shuffle(q1, q1, zo),
	       (qh)spu_shuffle(hev, hev, mo), (qh)spu_shuffle(mask, mask, mo), &o1, &o0, &o2, &o3);
	*op1 = lf_clip(e1, o1);
	*op0 = lf_clip(e0, o0);
	*oq0 = lf_clip(e2, o2);
	*oq1 = lf_clip(e3, o3);
}

/* libvpx's filter8 (the flat case) on 8 lanes: o = op2, op1, op0, oq0, oq1, oq2 */
static inline __attribute__((always_inline)) void lf_f8h(qh p3, qh p2, qh p1, qh p0, qh q0, qh q1, qh q2, qh q3, qh *o)
{
	qh s = spu_add(spu_add(spu_add(p3, p3), spu_add(p3, p2)), spu_add(spu_add(p2, p1), spu_add(p0, q0)));

	s = spu_add(s, (short)4);
	o[0] = spu_rlmaska(s, -3);
	s = spu_add(s, spu_sub(spu_add(p1, q1), spu_add(p3, p2)));
	o[1] = spu_rlmaska(s, -3);
	s = spu_add(s, spu_sub(spu_add(p0, q2), spu_add(p3, p1)));
	o[2] = spu_rlmaska(s, -3);
	s = spu_add(s, spu_sub(spu_add(q0, q3), spu_add(p3, p0)));
	o[3] = spu_rlmaska(s, -3);
	s = spu_add(s, spu_sub(spu_add(q1, q3), spu_add(p2, q0)));
	o[4] = spu_rlmaska(s, -3);
	s = spu_add(s, spu_sub(spu_add(q2, q3), spu_add(p1, q1)));
	o[5] = spu_rlmaska(s, -3);
}

/* libvpx's filter16 (the flat2 case) on 8 lanes, in registers: o = op6..op0, oq0..oq6 */
static inline __attribute__((always_inline)) void lf_f16h(qh p7, qh p6, qh p5, qh p4, qh p3, qh p2, qh p1, qh p0, qh q0, qh q1,
                                                          qh q2, qh q3, qh q4, qh q5, qh q6, qh q7, qh *o)
{
	qh s = spu_add(spu_sub(spu_sl(p7, 3), p7), spu_add(p6, p6));

	s = spu_add(s, spu_add(spu_add(p5, p4), spu_add(p3, p2)));
	s = spu_add(s, spu_add(spu_add(p1, p0), spu_add(q0, (short)8)));
	o[0] = spu_rlmaska(s, -4);
	s = spu_add(s, spu_sub(spu_add(p5, q1), spu_add(p7, p6)));
	o[1] = spu_rlmaska(s, -4);
	s = spu_add(s, spu_sub(spu_add(p4, q2), spu_add(p7, p5)));
	o[2] = spu_rlmaska(s, -4);
	s = spu_add(s, spu_sub(spu_add(p3, q3), spu_add(p7, p4)));
	o[3] = spu_rlmaska(s, -4);
	s = spu_add(s, spu_sub(spu_add(p2, q4), spu_add(p7, p3)));
	o[4] = spu_rlmaska(s, -4);
	s = spu_add(s, spu_sub(spu_add(p1, q5), spu_add(p7, p2)));
	o[5] = spu_rlmaska(s, -4);
	s = spu_add(s, spu_sub(spu_add(p0, q6), spu_add(p7, p1)));
	o[6] = spu_rlmaska(s, -4);
	s = spu_add(s, spu_sub(spu_add(q0, q7), spu_add(p7, p0)));
	o[7] = spu_rlmaska(s, -4);
	s = spu_add(s, spu_sub(spu_add(q1, q7), spu_add(p6, q0)));
	o[8] = spu_rlmaska(s, -4);
	s = spu_add(s, spu_sub(spu_add(q2, q7), spu_add(p5, q1)));
	o[9] = spu_rlmaska(s, -4);
	s = spu_add(s, spu_sub(spu_add(q3, q7), spu_add(p4, q2)));
	o[10] = spu_rlmaska(s, -4);
	s = spu_add(s, spu_sub(spu_add(q4, q7), spu_add(p3, q3)));
	o[11] = spu_rlmaska(s, -4);
	s = spu_add(s, spu_sub(spu_add(q5, q7), spu_add(p2, q4)));
	o[12] = spu_rlmaska(s, -4);
	s = spu_add(s, spu_sub(spu_add(q6, q7), spu_add(p1, q5)));
	o[13] = spu_rlmaska(s, -4);
}

/* one edge, 16 lanes: v[0..7] = p3..q3, for the 16 filter also v[-4..-1] = p7..p4, v[8..11] = q4..q7; filtered in place.
   active: lanes with a filter; k8: lanes whose filter is the 8 or 16 one; k16: the 16 one. The masks come first, then
   only the filters some lane takes: a lane takes filter16 (flat2, flat, mask), else filter8 (flat, mask), else filter4
   (mask), as libvpx's filter16 / filter8 decide. Returns 0 when nothing changed, else 1 | 2 (filter4 ran) | 4 (filter8)
   | 8 (filter16) */
static inline __attribute__((always_inline)) int lf_core(qb *v, int kind, qb blim, qb lim, qb thr, qb active, qb k8, qb k16)
{
	const qb p3 = v[0], p2 = v[1], p1 = v[2], p0 = v[3], q0 = v[4], q1 = v[5], q2 = v[6], q3 = v[7];
	const qb one = spu_splats((unsigned char)1), zero = spu_splats((unsigned char)0);
	const qb ap1 = spu_absd(p1, p0), aq1 = spu_absd(q1, q0);
	qb n, mask, m4, flat = zero, r1 = p1, r0 = p0, s0 = q0, s1 = q1, t2p = p2, t2q = q2;
	int paths = 1;

	n = spu_or(spu_cmpgt(spu_absd(p3, p2), lim), spu_cmpgt(spu_absd(p2, p1), lim));
	n = spu_or(n, spu_or(spu_cmpgt(ap1, lim), spu_cmpgt(aq1, lim)));
	n = spu_or(n, spu_or(spu_cmpgt(spu_absd(q2, q1), lim), spu_cmpgt(spu_absd(q3, q2), lim)));
	{
		/* |p0 - q0| * 2 + |p1 - q1| / 2 > blimit in bytes: b > blimit, or |p0 - q0| > (blimit - b) / 2 */
		const qb b = lf_shr1(spu_absd(p1, q1));

		n = spu_or(n, spu_or(spu_cmpgt(b, blim), spu_cmpgt(spu_absd(p0, q0), lf_shr1(spu_absd(blim, b)))));
	}
	mask = spu_andc(active, n);
	if (!lf_any(mask))
		return 0;
	m4 = mask;
	if (kind != 4) {
		/* (pixel-4k60) some of the differences > 1 exactly when their or is > 1 (a difference of 2 or more has a bit
		   above bit 0): one compare instead of six */
		const qb fn = spu_cmpgt(spu_or(spu_or(ap1, aq1), spu_or(spu_or(spu_absd(p2, p0), spu_absd(q2, q0)),
		                                                      spu_or(spu_absd(p3, p0), spu_absd(q3, q0)))), one);

		flat = spu_andc(spu_and(mask, k8), fn);   /* lanes taking filter8 or filter16 */
		m4 = spu_andc(mask, flat);
	}
	if (kind == 4 || lf_any(m4)) {
		/* filter4 with mask m4: the lanes outside it come out unchanged */
		lf_f4(p1, p0, q0, q1, spu_or(spu_cmpgt(ap1, thr), spu_cmpgt(aq1, thr)), m4, &r1, &r0, &s0, &s1);
		paths |= 2;
	}
	/* (lf-potenzial) one test for filter8 and filter16, after filter4 (whose lanes m4 = mask - flat do not need it):
	   their lanes are flat's (m8 | m16 == flat); kind, a constant, drops the tests a size cannot pass */
	if (kind != 4 && lf_any(flat)) {
		const qh e3 = LF_UE(p3), e2 = LF_UE(p2), e1 = LF_UE(p1), e0 = LF_UE(p0), f0 = LF_UE(q0), f1 = LF_UE(q1), f2 = LF_UE(q2);
		const qh f3 = LF_UE(q3), o3 = LF_UO(p3), o2 = LF_UO(p2), o1 = LF_UO(p1), o0 = LF_UO(p0), g0 = LF_UO(q0), g1 = LF_UO(q1);
		const qh g2 = LF_UO(q2), g3 = LF_UO(q3);
		qb m8 = flat, m16 = zero;

		if (kind == 16) {
			const qb p4 = v[-1], p5 = v[-2], p6 = v[-3], p7 = v[-4], q4 = v[8], q5 = v[9], q6 = v[10], q7 = v[11];
			const qb fn2 = spu_cmpgt(spu_or(spu_or(spu_or(spu_absd(p4, p0), spu_absd(q4, q0)), spu_or(spu_absd(p5, p0), spu_absd(q5, q0))),
			                                spu_or(spu_or(spu_absd(p6, p0), spu_absd(q6, q0)), spu_or(spu_absd(p7, p0), spu_absd(q7, q0)))),
			                         one);   /* (pixel-4k60: as fn) */

			m16 = spu_andc(spu_and(flat, k16), fn2);
			m8 = spu_andc(flat, m16);
		}
		if (kind == 8 || lf_any(m8)) {
			qh e[6], o[6];

			lf_f8h(e3, e2, e1, e0, f0, f1, f2, f3, e);
			lf_f8h(o3, o2, o1, o0, g0, g1, g2, g3, o);
			t2p = spu_sel(t2p, lf_pack_u(e[0], o[0]), m8);
			r1 = spu_sel(r1, lf_pack_u(e[1], o[1]), m8);
			r0 = spu_sel(r0, lf_pack_u(e[2], o[2]), m8);
			s0 = spu_sel(s0, lf_pack_u(e[3], o[3]), m8);
			s1 = spu_sel(s1, lf_pack_u(e[4], o[4]), m8);
			t2q = spu_sel(t2q, lf_pack_u(e[5], o[5]), m8);
			paths |= 4;
		}
		if (kind == 16 && lf_any(m16)) {
			const qb p4 = v[-1], p5 = v[-2], p6 = v[-3], p7 = v[-4], q4 = v[8], q5 = v[9], q6 = v[10], q7 = v[11];
			qh ge[14], go[14];

			lf_f16h(LF_UE(p7), LF_UE(p6), LF_UE(p5), LF_UE(p4), e3, e2, e1, e0, f0, f1, f2, f3, LF_UE(q4), LF_UE(q5), LF_UE(q6),
			        LF_UE(q7), ge);
			lf_f16h(LF_UO(p7), LF_UO(p6), LF_UO(p5), LF_UO(p4), o3, o2, o1, o0, g0, g1, g2, g3, LF_UO(q4), LF_UO(q5), LF_UO(q6),
			        LF_UO(q7), go);
			v[-3] = spu_sel(p6, lf_pack_u(ge[0], go[0]), m16);
			v[-2] = spu_sel(p5, lf_pack_u(ge[1], go[1]), m16);
			v[-1] = spu_sel(p4, lf_pack_u(ge[2], go[2]), m16);
			v[0] = spu_sel(p3, lf_pack_u(ge[3], go[3]), m16);
			t2p = spu_sel(t2p, lf_pack_u(ge[4], go[4]), m16);
			r1 = spu_sel(r1, lf_pack_u(ge[5], go[5]), m16);
			r0 = spu_sel(r0, lf_pack_u(ge[6], go[6]), m16);
			s0 = spu_sel(s0, lf_pack_u(ge[7], go[7]), m16);
			s1 = spu_sel(s1, lf_pack_u(ge[8], go[8]), m16);
			t2q = spu_sel(t2q, lf_pack_u(ge[9], go[9]), m16);
			v[7] = spu_sel(q3, lf_pack_u(ge[10], go[10]), m16);
			v[8] = spu_sel(q4, lf_pack_u(ge[11], go[11]), m16);
			v[9] = spu_sel(q5, lf_pack_u(ge[12], go[12]), m16);
			v[10] = spu_sel(q6, lf_pack_u(ge[13], go[13]), m16);
			paths |= 8;
		}
	}
	v[1] = t2p;
	v[2] = r1;
	v[3] = r0;
	v[4] = s0;
	v[5] = s1;
	v[6] = t2q;
	return paths;
}

/* ---- a superblock plane ---------------------------------------------------------------------------------------- */

typedef struct {
	uint32_t edges, f4, f8, f16, ticks_tr;    /* edge runs filtered, how many ran filter4 / 8 / 16; transposing */
} lf_stats;

/* ---- the edge runs of a direction listed first, then filtered in one loop with the filter inlined per size - the rows
   stay in registers (a size known when compiling unrolls them) and no call per run. (Version 1, a call per run, is gone
   for room: versions/simd_lpf-3.5-with-v1.h; version 3, two runs at a time, was slower on real superblocks:
   versions/simd_lpf-3.5-with-v3.h.)

   Version 4 (leaf 2.3.2, M3.2) lists them without a branch that depends on the masks; the runs and their order are
   version 2's. Candidates: vertical edges (in the transposed plane) by block column c, pass (0: the block edge at 8c,
   1: the 4x4 inner edge at 8c + 4), group g (block rows 2g and 2g + 1: the run's two halves of 8 lanes); horizontal
   edges by block row r, pass (0: the edge at 8r, 1: at 8r + 4), group g (block columns 2g, 2g + 1). A run's word
   k = ka | kb << 8 | la << 16 | lb << 24: the filter of its halves (0, 4, 8, 16) and their levels.
   - The masks become one byte per 8x8 position: its filter as libvpx's priority 16 > 8 > 4 picks it, 0 in block rows
     the frame does not have (libvpx's loops stop there; version 2 broke off); column-major for the vertical edges,
     row-major for the horizontal ones. The levels likewise.
   - libvpx's level rules: a vertical 16-filter pair takes its first row's level (vpx_lpf_vertical_16_dual with lfi0);
     a horizontal one its first column's where filter_selectively_horiz's walk pairs the two (lf_pairs).
   - One shuffle makes the words of four candidates (chroma: two), and each candidate is stored at the list's end, which
     moves on only when the candidate filters (ka | kb != 0).
   A list entry: word 0 the offset of the run's first row (the row after the edge) from the list's origin - the
   transposed plane, or the plane -, word 1 its k. The chroma planes share their lists: their masks and levels are one. */

static vec_uint4 lf_runs[65] __attribute__((aligned(16)));   /* offset, k (at most 64 runs a direction and plane; the 65th:
                                                                lf_do_runs reads the entry after the last) */
static int lf_new;                          /* this job: version 2 (the only one left; version 4 lists its runs) */

/* (M3.2) the production variant has the fast shape - the lists unrolled, every transpose with its strides known when
   compiling -, the test variant (the self-test's room) the same steps as loops and one transpose for all planes */
#if TVP9_PIX_PRODUCTION
#define LF_FAST 1
#define LF_LIST_ATTR static inline __attribute__((always_inline))
#else
#define LF_FAST 0
#define LF_LIST_ATTR static __attribute__((noinline))
#endif

/* one run with filter size kind (a constant) at base (the row after the edge): its list entry d (word 1: lb, la, kb,
   ka) - half a (lanes 0..7) with filter ka (0, 4, 8, 16) at level la, half b with kb, lb */
static inline __attribute__((always_inline)) int lf_run_k(uint8_t *base, const int *o, const int kind, vec_uint4 d, int la, int lb)
{
	static const vec_uchar16 kab = { 7, 7, 7, 7, 7, 7, 7, 7, 6, 6, 6, 6, 6, 6, 6, 6 };   /* ka in lanes 0..7, kb in 8..15 */
	const loop_filter_thresh *ta = &lfc.lf_info.lfthr[la], *tb = &lfc.lf_info.lfthr[lb];
	const qb hi = lf_half[2], k = spu_shuffle((qb)d, (qb)d, kab);
	const int n = kind == 16 ? 8 : 4, lo = kind == 16 ? -7 : kind == 8 ? -3 : -2;
	qb m[16], *v = m + 4;
	int i, paths;

#pragma GCC unroll 16
	for (i = -n; i < n; i++)
		v[4 + i] = *(const qb *)(base + o[8 + i]);   /* (lf-potenzial: o[8 + i] = i * stride, each its own register) */
	paths = lf_core(v, kind, spu_sel(*(const qb *)ta->mblim, *(const qb *)tb->mblim, hi),
	                spu_sel(*(const qb *)ta->lim, *(const qb *)tb->lim, hi), spu_sel(*(const qb *)ta->hev_thr, *(const qb *)tb->hev_thr, hi),
	                spu_cmpgt(k, spu_splats((unsigned char)0)), spu_cmpgt(k, spu_splats((unsigned char)7)),
	                spu_cmpgt(k, spu_splats((unsigned char)15)));
	if (paths) {
#pragma GCC unroll 16
		for (i = lo; i < -lo; i++)
			*(qb *)(base + o[8 + i]) = v[4 + i];
	}
	return paths;
}

/* the first n runs of a list, in order: rows at org + offset, stride apart; returns how many ran filter4 | filter8 << 8 |
   filter16 << 16 */
static __attribute__((noinline)) uint32_t lf_do_runs(const vec_uint4 *list, int n, uint8_t *org, int stride)
{
	uint32_t c4 = 0, c8 = 0, c16 = 0;
	vec_uint4 dn = list[0];
	int i, o[16];

	/* (lf-potenzial) the rows' offsets once a call, opaque: a row's address is then base + o[i] (lqx / stqx), not the
	   chain base + stride + stride ... the compiler made of i * stride (an add a row, one after the other) */
#pragma GCC unroll 16
	for (i = 0; i < 16; i++) {
		o[i] = (i - 8) * stride;
		__asm__("" : "+r"(o[i]));
	}
	for (i = 0; i < n; i++) {
		const vec_uint4 d = dn;
		uint8_t *base = org + (int)spu_extract(d, 0);
		const uint32_t k = spu_extract(d, 1);
		const int ka = (int)(k & 31), kb = (int)((k >> 8) & 31), la = (int)((k >> 16) & 255), lb = (int)(k >> 24);
		int paths;

		dn = list[i + 1];                   /* (lf-potenzial: the next entry early; list[n] is read, not used) */
		/* (pixel-4k60) size 16 the expected way: in 4K most runs have a 16 half (London 43: 81 %, Costa Rica 4K 80 to 83 %,
		   forest 65 and Elden 60: 49 %), and the hint toward size 8 / 4 cost every one of them 18 cycles */
		if (__builtin_expect(((ka | kb) & 16) != 0, 1))
			paths = lf_run_k(base, o, 16, d, la, lb);
#if LF_FAST
		else if (__builtin_expect(((ka | kb) & 8) != 0, 1))   /* (lf-potenzial: size 8 falls through, as before) */
			paths = lf_run_k(base, o, 8, d, la, lb);
		else
			paths = lf_run_k(base, o, 4, d, la, lb);
#else
		else                                /* (the test variant, for room: a run of 4 filters as one of size 8 - the same
		                                       bytes: its mask reads p3..q3 either way, no lane takes filter8, the rows
		                                       p2, q2 go back unchanged) */
			paths = lf_run_k(base, o, 8, d, la, lb);
#endif
		c4 += (uint32_t)(paths >> 1) & 1;
		c8 += (uint32_t)(paths >> 2) & 1;
		c16 += (uint32_t)(paths >> 3) & 1;
	}
	return c4 | c8 << 8 | c16 << 16;
}

/* a list entry built one by one (the self-test's bench) */
static inline __attribute__((always_inline)) vec_uint4 lf_run_put(int off, int ka, int kb, int la, int lb)
{
	return spu_insert((uint32_t)(ka | kb << 8 | la << 16 | lb << 24), spu_promote((uint32_t)off, 0), 1);
}

/* the patterns of version 4 (bytes; a word pattern written as its big-endian bytes) */
#define LF_W(x) (unsigned char)((x) >> 24), (unsigned char)((x) >> 16), (unsigned char)((x) >> 8), (unsigned char)(x)
#define LF_B8(x) x, x, x, x, x, x, x, x
#define LF_REV8(o) (o) + 7, (o) + 6, (o) + 5, (o) + 4, (o) + 3, (o) + 2, (o) + 1, (o)
static const vec_uchar16 lf_g4 = { LF_W(0), LF_W(16), LF_W(32), LF_W(48) };   /* a group's offset in its row */
static const vec_uchar16 lf_bits = { 1, 2, 4, 8, 16, 32, 64, 128, 1, 2, 4, 8, 16, 32, 64, 128 };
static const vec_uchar16 lf_bitsc[4] = { { LF_B8(1), LF_B8(2) }, { LF_B8(4), LF_B8(8) }, { LF_B8(16), LF_B8(32) },
                                         { LF_B8(64), LF_B8(128) } };   /* columns 2j, 2j + 1 of eight rows */
static const vec_uchar16 lf_repc[2] = { { LF_REV8(0), LF_REV8(0) }, { LF_REV8(8), LF_REV8(8) } };   /* a 64-bit mask at byte
                                         0 / 8: its rows 0..7 (bytes 7..0) twice */
static const vec_uchar16 lf_repr[2][4] = {   /* ... its rows 2q, 2q + 1, each eight times */
	{ { LF_B8(7), LF_B8(6) }, { LF_B8(5), LF_B8(4) }, { LF_B8(3), LF_B8(2) }, { LF_B8(1), LF_B8(0) } },
	{ { LF_B8(15), LF_B8(14) }, { LF_B8(13), LF_B8(12) }, { LF_B8(11), LF_B8(10) }, { LF_B8(9), LF_B8(8) } } };
static const vec_uchar16 lf_vrow = { 0, 0, 2, 2, 4, 4, 6, 6, 0, 0, 2, 2, 4, 4, 6, 6 };   /* column-major: the group's row */
static const vec_uchar16 lf_rowq[4] = { { LF_B8(0), LF_B8(1) }, { LF_B8(2), LF_B8(3) }, { LF_B8(4), LF_B8(5) },
                                        { LF_B8(6), LF_B8(7) } };   /* row-major: the row */
static const vec_uchar16 lf_row0 = { LF_B8(255), LF_B8(0) };
static const vec_uchar16 lf_odd = { 0, 255, 0, 255, 0, 255, 0, 255, 0, 255, 0, 255, 0, 255, 0, 255 };
static const vec_uchar16 lf_lvsh = { 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25 };   /* lfl_y at 90 */
/* the levels' 8x8 transpose: rows 0..3 (two quadwords) as columns 0..3 / 4..7 of four rows, then two of those as
   columns 2j, 2j + 1 of eight rows */
static const vec_uchar16 lf_ta[2] = {
	{ 0, 8, 16, 24, 1, 9, 17, 25, 2, 10, 18, 26, 3, 11, 19, 27 }, { 4, 12, 20, 28, 5, 13, 21, 29, 6, 14, 22, 30, 7, 15, 23, 31 } };
static const vec_uchar16 lf_tb[2] = {
	{ 0, 1, 2, 3, 16, 17, 18, 19, 4, 5, 6, 7, 20, 21, 22, 23 }, { 8, 9, 10, 11, 24, 25, 26, 27, 12, 13, 14, 15, 28, 29, 30, 31 } };
/* four candidates' k words from (levels, filters): positions 8h + 2g (a), + 1 (b); chroma: 4i + 2g, two candidates */
#define LF_PK(b, g) (b) + 2 * (g) + 1, (b) + 2 * (g), 16 + (b) + 2 * (g) + 1, 16 + (b) + 2 * (g)
static const vec_uchar16 lf_pk[2] = { { LF_PK(0, 0), LF_PK(0, 1), LF_PK(0, 2), LF_PK(0, 3) },
                                      { LF_PK(8, 0), LF_PK(8, 1), LF_PK(8, 2), LF_PK(8, 3) } };
static const vec_uchar16 lf_pkc[4] = { { LF_PK(0, 0), LF_PK(0, 1), LF_PK(0, 0), LF_PK(0, 1) },
                                       { LF_PK(4, 0), LF_PK(4, 1), LF_PK(4, 0), LF_PK(4, 1) },
                                       { LF_PK(8, 0), LF_PK(8, 1), LF_PK(8, 0), LF_PK(8, 1) },
                                       { LF_PK(12, 0), LF_PK(12, 1), LF_PK(12, 0), LF_PK(12, 1) } };
/* a list entry from (offsets, k words): word g of each */
#define LF_PD(g) 4 * (g), 4 * (g) + 1, 4 * (g) + 2, 4 * (g) + 3, 16 + 4 * (g), 17 + 4 * (g), 18 + 4 * (g), 19 + 4 * (g)
static const vec_uchar16 lf_pd[4] = { { LF_PD(0), LF_PD(0) }, { LF_PD(1), LF_PD(1) }, { LF_PD(2), LF_PD(2) }, { LF_PD(3), LF_PD(3) } };
/* the above masks for the walk: lanes 0, 1 luma (rows 7..4, 3..0), lane 2 chroma (rows 3..0, a nibble each) */
static const vec_uchar16 lf_aw[3] = { { 0, 1, 2, 3, 4, 5, 6, 7, 128, 128, 16, 17, 128, 128, 128, 128 },
                                      { 8, 9, 10, 11, 12, 13, 14, 15, 128, 128, 18, 19, 128, 128, 128, 128 },
                                      { 0, 1, 2, 3, 4, 5, 6, 7, 128, 128, 20, 21, 128, 128, 128, 128 } };
static const vec_uchar16 lf_lastc = { LF_W(0x7F7F7F7Fu), LF_W(0x7F7F7F7Fu), LF_W(0x7777u), LF_W(0) };   /* not a row's last column */
static const vec_uchar16 lf_evenc = { LF_W(0x55555555u), LF_W(0x55555555u), LF_W(0x5555u), LF_W(0) };   /* even columns */
static const vec_uchar16 lf_oddc = { LF_W(0xAAAAAAAAu), LF_W(0xAAAAAAAAu), LF_W(0xAAAAu), LF_W(0) };    /* odd columns */
/* chroma (4x4 positions, 16-bit masks: rows 0, 1 in the low byte, 2, 3 in the high one): */
static const vec_uchar16 lf_bitscc = { 1, 16, 1, 16, 2, 32, 2, 32, 4, 64, 4, 64, 8, 128, 8, 128 };   /* column-major */
static const vec_uchar16 lf_vrowc = { 0, 0, 4, 4, 0, 0, 4, 4, 0, 0, 4, 4, 0, 0, 4, 4 };   /* column-major: the group's mi row */
static const vec_uchar16 lf_rowc = { 0, 0, 0, 0, 2, 2, 2, 2, 4, 4, 4, 4, 6, 6, 6, 6 };    /* row-major: the row's mi row */
static const vec_uchar16 lf_row0c = { 255, 255, 255, 255, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 };
static const vec_uchar16 lf_tc = { 0, 4, 8, 12, 1, 5, 9, 13, 2, 6, 10, 14, 3, 7, 11, 15 };   /* the 4x4 transpose */
static const vec_uchar16 lf_lvuv[2] = { { 0, 2, 4, 6, 16, 18, 20, 22, 128, 128, 128, 128, 128, 128, 128, 128 },
                                        { 128, 128, 128, 128, 128, 128, 128, 128, 0, 2, 4, 6, 16, 18, 20, 22 } };   /* libvpx's lfl_uv */
#undef LF_W
#undef LF_B8
#undef LF_REV8
#undef LF_PK
#undef LF_PD

/* filter bytes: 16 where n16 is 0 (its bit is set), else 8 where n8 is 0, else 4 where n4 is 0, else 0 */
static inline __attribute__((always_inline)) qb lf_kinds(qb n16, qb n8, qb n4)
{
	const qb z = spu_splats((unsigned char)0);

	return spu_sel(spu_splats((unsigned char)16), spu_sel(spu_splats((unsigned char)8), spu_sel(spu_splats((unsigned char)4), z, n4), n8), n16);
}

/* 0xFF where a byte of r has none of the bits of b */
static inline __attribute__((always_inline)) qb lf_clear(qb r, qb b)
{
	return spu_cmpeq(spu_and(r, b), spu_splats((unsigned char)0));
}

/* n (2 or 4) candidates (offsets off, k words kw) to the list's end p; p moves on past those that filter */
static inline __attribute__((always_inline)) vec_uint4 *lf_put(vec_uint4 *p, vec_uint4 off, vec_uint4 kw, const int n)
{
	const vec_uint4 inc = spu_andc(spu_splats(16u), spu_cmpeq(spu_and(kw, 0xFFFFu), spu_splats(0u)));
	int g;

	for (g = 0; g < n; g++) {
		*p = spu_shuffle(off, kw, lf_pd[g]);
		p = (vec_uint4 *)((uint8_t *)p + spu_extract(inc, g));
	}
	return p;
}

/* libvpx's filter_selectively_horiz walks a row of horizontal edges and pairs two 16-filter columns (the second takes
   the first's level) where it starts at the first: per row, columns c, c + 1 with the same filter start a pair step
   (16 over 8 over 4), and the walk takes the first of every run of such starts, the third, ... Returns, for the lanes of
   lf_aw (luma rows 7..4 / 3..0, chroma rows 3..0), the second columns of the 16-filter pairs it makes */
static inline __attribute__((always_inline)) vec_uint4 lf_pairs(const qb *mq)
{
	const vec_uint4 a4 = (vec_uint4)spu_shuffle(mq[2], mq[5], lf_aw[0]), a8 = (vec_uint4)spu_shuffle(mq[2], mq[5], lf_aw[1]);
	const vec_uint4 a16 = (vec_uint4)spu_shuffle(mq[3], mq[5], lf_aw[2]);
	const vec_uint4 last = (vec_uint4)lf_lastc, even = (vec_uint4)lf_evenc, odd = (vec_uint4)lf_oddc;
	const vec_uint4 t16 = spu_and(a16, spu_rlmask(a16, -1));
	const vec_uint4 t8 = spu_andc(spu_and(a8, spu_rlmask(a8, -1)), a16);
	const vec_uint4 t4 = spu_andc(spu_andc(spu_and(a4, spu_rlmask(a4, -1)), a16), a8);
	const vec_uint4 p = spu_and(spu_or(spu_or(t16, t8), t4), last);           /* pair steps */
	const vec_uint4 st = spu_andc(p, spu_sl(p, 1));                             /* the first of each run of them */
	const vec_uint4 re = spu_andc(p, spu_add(p, spu_and(st, even)));            /* the runs that start on an even column */
	const vec_uint4 s = spu_or(spu_and(re, even), spu_andc(spu_and(p, odd), re));   /* the steps the walk takes */

	return spu_sl(spu_and(s, t16), 1);
}

/* the runs of a direction to the list's end p: candidates (i, pass, g) for block column / row i = 0..7, the words of
   (i, 0, g) from levels l0, filters k0 (i >> 1: two columns / rows a quadword), of (i, 1, g) from l1, k1; their first
   rows at off + i * step (+ pstep for pass 1) + 16 g */
LF_LIST_ATTR vec_uint4 *lf_list_y(vec_uint4 *p, const qb *l0, const qb *k0, const qb *l1, const qb *k1, uint32_t off, uint32_t step,
                                   uint32_t pstep)
{
	vec_uint4 o = spu_add((vec_uint4)lf_g4, spu_splats(off));
	const vec_uint4 s = spu_splats(step), ps = spu_splats(pstep);
	int i;

#if LF_FAST
#pragma GCC unroll 8
#else
#pragma GCC unroll 2
#endif
	for (i = 0; i < 8; i++) {
		p = lf_put(p, o, (vec_uint4)spu_shuffle(l0[i >> 1], k0[i >> 1], lf_pk[i & 1]), 4);
		p = lf_put(p, spu_add(o, ps), (vec_uint4)spu_shuffle(l1[i >> 1], k1[i >> 1], lf_pk[i & 1]), 4);
		o = spu_add(o, s);
	}
	return p;
}

/* ... a chroma plane's: i = 0..3, groups g = 0, 1, all words from one quadword each */
LF_LIST_ATTR vec_uint4 *lf_list_c(vec_uint4 *p, qb l0, qb k0, qb l1, qb k1, uint32_t off, uint32_t step, uint32_t pstep)
{
	vec_uint4 o = spu_add((vec_uint4)lf_g4, spu_splats(off));
	const vec_uint4 s = spu_splats(step), ps = spu_splats(pstep);
	int i;

#if LF_FAST
#pragma GCC unroll 4
#else
#pragma GCC unroll 1
#endif
	for (i = 0; i < 4; i++) {
		p = lf_put(p, o, (vec_uint4)spu_shuffle(l0, k0, lf_pkc[i]), 2);
		p = lf_put(p, spu_add(o, ps), (vec_uint4)spu_shuffle(l1, k1, lf_pkc[i]), 2);
		o = spu_add(o, s);
	}
	return p;
}

/* a plane's ng x nb blocks of 16 x 16 (block rows of the plane at w, stride ws, columns from -16) transposed into tt
   (stride 64: the block at tt + 16 cb * 64 + 16 rb), or back (back 1). One loop: a nested one cost a mispredicted
   branch at every inner loop's end */
static inline __attribute__((always_inline)) void lf_transpose_k(uint8_t *w, int ws, uint8_t *tt, int ng, int nb, int back, lf_stats *st)
{
	const uint32_t t0 = spu_read_decrementer();
	const int dw = 16 * ws - 16 * nb, dt = 16 - 16 * 64 * nb;
	uint8_t *pw = w - 16, *pt = tt;
	int b, cb = 0;

	for (b = 0; b < ng * nb; b++) {
		const int last = -(cb == nb - 1);   /* (0 or -1) */

		if (back)
			lf_tblock(pt, 64, pw, ws);
		else
			lf_tblock(pw, ws, pt, 64);
		pw += 16 + (last & dw);
		pt += 16 * 64 + (last & dt);
		cb = (cb + 1) & ~last;
	}
	st->ticks_tr += t0 - spu_read_decrementer();
}
#if PIX_LF_TR
/* (leaf 3.6, M8) lf_transpose_k for the blocks of a list only - the 16x16 blocks the vertical edge runs read (lf_tread_y,
   lf_tread_c, lf_tlist). A block no run reads is neither transposed nor transposed back: no run writes it, the window
   keeps its bytes (3.1: 20 % of the luma blocks, 9 % of chroma's). The loop has no branch but its end (a branch per
   block around the transpose cost its pipelining: 124 instead of 105 cycles a block on a dense superblock) */
static vec_uint4 lf_tl[20];                 /* the list: a block's offsets from w - 16 << 16 | in tt, word 0 */

static inline __attribute__((always_inline)) void lf_transpose_m(uint8_t *w, int ws, uint8_t *tt, int n, int back, lf_stats *st)
{
	const uint32_t t0 = spu_read_decrementer();
	uint8_t *const pw0 = w - 16;
	/* (lf-potenzial) the patterns once, as values: a pattern read in the loop came again after every store (back) */
	const qb ib0 = lf_ib0, ib1 = lf_ib1, ih0 = lf_ih0, ih1 = lf_ih1, iw0 = lf_iw0, iw1 = lf_iw1, id0 = mc_lo, id1 = mc_hi;
	int j;

	for (j = 0; j < n; j++) {
		const uint32_t e = spu_extract(lf_tl[j], 0);
		uint8_t *const pw = pw0 + (e >> 16), *const pt = tt + (e & 0xFFFF);

		if (back)
			lf_tblock_p(pt, 64, pw, ws, ib0, ib1, ih0, ih1, iw0, iw1, id0, id1);
		else
			lf_tblock_p(pw, ws, pt, 64, ib0, ib1, ih0, ih1, iw0, iw1, id0, id1);
	}
	st->ticks_tr += t0 - spu_read_decrementer();
}

/* the blocks of m into lf_tl, straight-line: block b (bit b of m; block column cb = b / ng, block row rb = ng - 1 -
   b % ng: lf_tread_y's and lf_tread_c's order) at the list's end, which moves on when the block is in m; returns how
   many. (The block at tt + 16 cb * 64 + 16 rb holds window columns 16 cb - 16.. of rows 16 rb..) */
static inline __attribute__((always_inline)) int lf_tlist(uint32_t m, const int ws, const int ng, const int nb)
{
	int b, n = 0;

#pragma GCC unroll 20
	for (b = 0; b < ng * nb; b++) {
		const int cb = b / ng, rb = ng - 1 - b % ng;

		lf_tl[n] = spu_promote((uint32_t)((16 * cb + 16 * rb * ws) << 16 | (16 * 64 * cb + 16 * rb)), 0);
		n += (int)((m >> b) & 1);
	}
	return n;
}

/* the groups (16 lanes: 8x8 rows 2g, 2g + 1) of a quadword of candidate filter bytes k, byte 2g + h of each column
   (luma: bytes 8c'..8c' + 7 column c', chroma: 4c..4c + 3 column c), that filter: bit 14 - 2i of the result for byte
   pair i = 0..7 (gather: byte 0 to bit 15) */
static inline __attribute__((always_inline)) uint32_t lf_tgroups(qb k)
{
	const uint32_t x = spu_extract(spu_gather(spu_cmpgt(k, spu_splats((unsigned char)0))), 0);

	return (x | x >> 1) & 0x5555;
}

/* which 16x16 blocks of the transposed plane the vertical runs read. A run (column c, pass, group g) reads its rows
   o - n .. o + n - 1 (o = 16 + 8c + 4 pass, n 8 or 4) in lanes 16g..: the pass-0 run of an even column c = 2j blocks j
   and j + 1 (rows 8 + 16j.. or 12 + 16j..), of an odd one block j + 1, a pass-1 run (inner edge) of c = 2j or 2j + 1
   block j + 1 - whatever its filter size. So block j + 1 of group g is read when the pass-0 runs of columns 2j, 2j + 1,
   2j + 2 or the pass-1 runs of 2j, 2j + 1 filter there, block 0 when column 0's pass-0 run does. A run filters when one
   of its halves does (lf_put). r_j below: block column j, group g at bit 6 - 2g; LF_TC4 makes it bits 3 - g */
#define LF_TC4(x) ((((((x) | (x) >> 1) & 0x33) | ((((x) | (x) >> 1) & 0x33) >> 2)) & 0x0F))
static inline __attribute__((always_inline)) uint32_t lf_tread_y(const qb *kv, const qb *iv)
{
	/* columns 2j at bits 14 - 2g, 2j + 1 at 6 - 2g */
	const uint32_t p0 = lf_tgroups(kv[0]), p1 = lf_tgroups(kv[1]), p2 = lf_tgroups(kv[2]), p3 = lf_tgroups(kv[3]);
	const uint32_t q0 = p0 | lf_tgroups(iv[0]), q1 = p1 | lf_tgroups(iv[1]), q2 = p2 | lf_tgroups(iv[2]), q3 = p3 | lf_tgroups(iv[3]);
	const uint32_t r0 = p0 >> 8, r1 = q0 | q0 >> 8 | p1 >> 8, r2 = q1 | q1 >> 8 | p2 >> 8, r3 = q2 | q2 >> 8 | p3 >> 8;
	const uint32_t r4 = q3 | q3 >> 8;

	return LF_TC4(r0 & 0x55) | LF_TC4(r1 & 0x55) << 4 | LF_TC4(r2 & 0x55) << 8 | LF_TC4(r3 & 0x55) << 12 | LF_TC4(r4 & 0x55) << 16;
}
#undef LF_TC4

/* ... chroma: columns c = 0..3, bytes 4c + 2g + h (lf_pkc), groups g = 0, 1; block columns 0..2 (-16.., 0.., 16..);
   bit 2j + 1 - g */
static inline __attribute__((always_inline)) uint32_t lf_tread_c(qb kv, qb iv)
{
	const uint32_t p = lf_tgroups(kv), q = p | lf_tgroups(iv);   /* (c, g) at bit 14 - 4c - 2g */
	const uint32_t r0 = p >> 8, r1 = q >> 8 | q >> 4 | p, r2 = q | q << 4;   /* block column j: group g at bit 6 - 2g */

	return (r0 >> 4 & 1) | (r0 >> 5 & 2) | (r1 >> 2 & 4) | (r1 >> 3 & 8) | (r2 & 16) | (r2 >> 1 & 32);
}
#endif
#if LF_FAST
#define lf_transpose lf_transpose_k        /* (inlined where the plane, so the strides, are known) */
#else
static __attribute__((noinline)) void lf_transpose(uint8_t *w, int ws, uint8_t *tt, int ng, int nb, int back, lf_stats *st)
{
	const uint32_t t0 = spu_read_decrementer();
	const int ss = back ? 64 : ws, ds = back ? ws : 64, dw = 16 * ws - 16 * nb, dt = 16 - 16 * 64 * nb;
	uint8_t *pw = w - 16, *pt = tt;
	int b, cb = 0;

	for (b = 0; b < ng * nb; b++) {
		const int last = -(cb == nb - 1);

		lf_tblock(back ? pt : pw, ss, back ? pw : pt, ds);   /* (one copy: the strides from registers) */
		pw += 16 + (last & dw);
		pt += 16 * 64 + (last & dt);
		cb = (cb + 1) & ~last;
	}
	st->ticks_tr += t0 - spu_read_decrementer();
}
#endif

/* a luma superblock's levels, row-major (rows 2q, 2q + 1 in lr[q]; lfl_y at byte 90 of the mask) */
static inline __attribute__((always_inline)) void lf_levels_y(const qb *mq, qb *lr)
{
	int i;

	for (i = 0; i < 4; i++)
		lr[i] = spu_shuffle(mq[5 + i], mq[6 + i], lf_lvsh);
}

/* the vertical runs of a luma superblock to lf_runs (returns how many; mi_rows: the frame's block rows from the
   superblock's, at most 9). left_y (4 / 8 / 16) at bytes 0 / 8 of quadword 0 and byte 0 of quadword 1, int_4x4_y at
   quadword 4; the groups past the frame's rows filter nothing; a 16-filter pair takes its first row's level */
static __attribute__((noinline)) uint32_t lf_runs_v_y(const qb *mq, qb nr)
{
	const qb z = spu_splats((unsigned char)0), k4 = spu_splats((unsigned char)4), k16 = spu_splats((unsigned char)16);
	const qb r4 = spu_shuffle(mq[0], mq[0], lf_repc[0]), r8 = spu_shuffle(mq[0], mq[0], lf_repc[1]);
	const qb r16 = spu_shuffle(mq[1], mq[1], lf_repc[0]), ri = spu_shuffle(mq[4], mq[4], lf_repc[0]);
	const qb rv = spu_cmpgt(nr, lf_vrow);
	qb lr[4], t[4], lc[4], lcv[4], kv[4], iv[4];
	int i;

	lf_levels_y(mq, lr);                    /* column-major: an 8x8 transpose */
	t[0] = spu_shuffle(lr[0], lr[1], lf_ta[0]);
	t[1] = spu_shuffle(lr[0], lr[1], lf_ta[1]);
	t[2] = spu_shuffle(lr[2], lr[3], lf_ta[0]);
	t[3] = spu_shuffle(lr[2], lr[3], lf_ta[1]);
	lc[0] = spu_shuffle(t[0], t[2], lf_tb[0]);
	lc[1] = spu_shuffle(t[0], t[2], lf_tb[1]);
	lc[2] = spu_shuffle(t[1], t[3], lf_tb[0]);
	lc[3] = spu_shuffle(t[1], t[3], lf_tb[1]);
	for (i = 0; i < 4; i++) {
		const qb b = lf_bitsc[i];
		qb e16;

		kv[i] = spu_and(lf_kinds(lf_clear(r16, b), lf_clear(r8, b), lf_clear(r4, b)), rv);
		iv[i] = spu_and(spu_sel(k4, z, lf_clear(ri, b)), rv);
		e16 = spu_cmpeq(kv[i], k16);
		lcv[i] = spu_sel(lc[i], spu_rlmaskqwbyte(lc[i], -1), spu_and(spu_and(e16, spu_rlmaskqwbyte(e16, -1)), lf_odd));
	}
#if PIX_LF_TR
	return (uint32_t)(lf_list_y(lf_runs, lcv, kv, lc, iv, 16 * 64, 8 * 64, 4 * 64) - lf_runs) | lf_tread_y(kv, iv) << 8;   /* (M8) */
#else
	return (uint32_t)(lf_list_y(lf_runs, lcv, kv, lc, iv, 16 * 64, 8 * 64, 4 * 64) - lf_runs);
#endif
}

/* ... the horizontal runs (above_y at quadwords 2, 3): the frame's first row has none, the rows past its last none at
   all; the inner ones keep their own levels */
static __attribute__((noinline)) uint32_t lf_runs_h_y(const qb *mq, qb nr, int top_row)
{
	const int ws = 80;
	const qb z = spu_splats((unsigned char)0), k4 = spu_splats((unsigned char)4);
	const vec_uint4 q2 = lf_pairs(mq);
	qb lr[4], lh[4], kh[4], ih[4];
	int i;

	lf_levels_y(mq, lr);
	for (i = 0; i < 4; i++) {
		const qb rv = spu_cmpgt(nr, lf_rowq[i]);
		const qb a4 = spu_shuffle(mq[2], mq[2], lf_repr[0][i]), a8 = spu_shuffle(mq[2], mq[2], lf_repr[1][i]);
		const qb a16 = spu_shuffle(mq[3], mq[3], lf_repr[0][i]), ai = spu_shuffle(mq[4], mq[4], lf_repr[0][i]);
		const qb pair = spu_cmpgt(spu_and(spu_shuffle((qb)q2, (qb)q2, lf_repr[0][i]), lf_bits), z);

		kh[i] = spu_and(lf_kinds(lf_clear(a16, lf_bits), lf_clear(a8, lf_bits), lf_clear(a4, lf_bits)), rv);
		ih[i] = spu_and(spu_sel(k4, z, lf_clear(ai, lf_bits)), rv);
		lh[i] = spu_sel(lr[i], spu_rlmaskqwbyte(lr[i], -1), pair);
	}
	kh[0] = spu_andc(kh[0], spu_and(lf_row0, spu_splats((unsigned char)(top_row ? 255 : 0))));
	return (uint32_t)(lf_list_y(lf_runs, lh, kh, lr, ih, 0, 8 * ws, 4 * ws) - lf_runs);
}

/* the loop filter of a luma superblock (64x64) in its window: w = row 0, column 0 (16-aligned), stride LYS (80),
   columns -16.. and rows -8.. present; masks as vp9_lf_mask (in the local store, 16-aligned); tt: room for the
   transposed plane (80 x 64 bytes) */
static __attribute__((noinline)) void lf_sb_luma(uint8_t *w, const vp9_lf_mask *lfm, int mi_row, uint8_t *tt, lf_stats *st)
{
	const int ws = 80, rows = lfc.mi_rows - mi_row;   /* (rows: the frame's block rows from here, at least 1) */
	const qb nr = spu_splats((unsigned char)(rows > 9 ? 9 : rows));
	uint32_t paths, n;

	/* vertical edges: transposed, tt row x + 16 holds column x (x = -16..63) of rows 0..63 */
#if PIX_LF_TR
	/* (M8) the runs first (from the masks alone), then only the blocks they read */
	{
		const uint32_t nm = lf_runs_v_y((const qb *)lfm, nr);

		const int nt = lf_tlist(nm >> 8, 80, 4, 5);

		n = nm & 255;
		lf_transpose_m(w, ws, tt, nt, 0, st);
		paths = lf_do_runs(lf_runs, (int)n, tt, 64);
		lf_transpose_m(w, ws, tt, nt, 1, st);
	}
#else
	lf_transpose(w, ws, tt, 4, 5, 0, st);
	n = lf_runs_v_y((const qb *)lfm, nr);
	paths = lf_do_runs(lf_runs, (int)n, tt, 64);
#endif
	st->edges += n;
	st->f4 += paths & 255;
	st->f8 += (paths >> 8) & 255;
	st->f16 += (paths >> 16) & 255;
#if !PIX_LF_TR
	lf_transpose(w, ws, tt, 4, 5, 1, st);
#endif
	/* horizontal edges, block row by block row */
	n = lf_runs_h_y((const qb *)lfm, nr, mi_row == 0);
	paths = lf_do_runs(lf_runs, (int)n, w, ws);
	st->edges += n;
	st->f4 += paths & 255;
	st->f8 += (paths >> 8) & 255;
	st->f16 += (paths >> 16) & 255;
}

/* the vertical and the horizontal runs of the chroma planes, one after the other to lf_runs (returns how many of each:
   vertical | horizontal << 16). left_uv at bytes 8 / 10 / 12 of quadword 4, above_uv at bytes 0 / 2 / 4 of quadword 5,
   int_4x4_uv at its byte 8; the levels are luma's of the even rows and columns (libvpx's lfl_uv) */
static __attribute__((noinline)) uint32_t lf_runs_c(const qb *mq, int rows, int top_row)
{
	const int ws = 48, rc9 = rows > 9 ? 9 : rows;   /* (9: past the superblock's rows) */
	static const vec_uchar16 rc[3] = { { 9, 9, 8, 8, 9, 9, 8, 8, 9, 9, 8, 8, 9, 9, 8, 8 },   /* left_uv[0..2] column-major */
	                                   { 11, 11, 10, 10, 11, 11, 10, 10, 11, 11, 10, 10, 11, 11, 10, 10 },
	                                   { 13, 13, 12, 12, 13, 13, 12, 12, 13, 13, 12, 12, 13, 13, 12, 12 } };   /* (rc[0]: int_4x4_uv too) */
	static const vec_uchar16 rr[4] = { { 1, 1, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0, 0, 0, 0, 0 },   /* above_uv[0..2] row-major */
	                                   { 3, 3, 3, 3, 3, 3, 3, 3, 2, 2, 2, 2, 2, 2, 2, 2 },
	                                   { 5, 5, 5, 5, 5, 5, 5, 5, 4, 4, 4, 4, 4, 4, 4, 4 },
	                                   { 9, 9, 9, 9, 9, 9, 9, 9, 8, 8, 8, 8, 8, 8, 8, 8 } };   /* (int_4x4_uv) */
	static const vec_uchar16 rq = { 11, 11, 11, 11, 11, 11, 11, 11, 10, 10, 10, 10, 10, 10, 10, 10 };   /* lf_pairs' lane 2 */
	const qb z = spu_splats((unsigned char)0), k4 = spu_splats((unsigned char)4), k16 = spu_splats((unsigned char)16);
	const qb nr = spu_splats((unsigned char)rc9);
	const qb lr = spu_or(spu_shuffle(spu_shuffle(mq[5], mq[6], lf_lvsh), spu_shuffle(mq[6], mq[7], lf_lvsh), lf_lvuv[0]),
	                     spu_shuffle(spu_shuffle(mq[7], mq[8], lf_lvsh), spu_shuffle(mq[8], mq[9], lf_lvsh), lf_lvuv[1]));
	const qb lc = spu_shuffle(lr, lr, lf_tc);
	qb kv, iv, lcv, kh, ih, lh;
	vec_uint4 *hl;

	{
		const qb rv = spu_cmpgt(nr, lf_vrowc);
		qb e16;

		kv = spu_and(lf_kinds(lf_clear(spu_shuffle(mq[4], mq[4], rc[2]), lf_bitscc), lf_clear(spu_shuffle(mq[4], mq[4], rc[1]), lf_bitscc),
		                      lf_clear(spu_shuffle(mq[4], mq[4], rc[0]), lf_bitscc)), rv);
		iv = spu_and(spu_sel(k4, z, lf_clear(spu_shuffle(mq[5], mq[5], rc[0]), lf_bitscc)), rv);
		e16 = spu_cmpeq(kv, k16);
		lcv = spu_sel(lc, spu_rlmaskqwbyte(lc, -1), spu_and(spu_and(e16, spu_rlmaskqwbyte(e16, -1)), lf_odd));
	}
	{
		const vec_uint4 q2 = lf_pairs(mq);
		const qb rv = spu_cmpgt(nr, lf_rowc);
		const qb top = spu_and(lf_row0c, spu_splats((unsigned char)(top_row ? 255 : 0)));
		const qb last = spu_cmpeq(lf_rowc, spu_splats((unsigned char)(rc9 - 1)));   /* libvpx: no inner edges on the
		                                                                                frame's last row */
		const qb pair = spu_cmpgt(spu_and(spu_shuffle((qb)q2, (qb)q2, rq), lf_bits), z);

		kh = spu_andc(spu_and(lf_kinds(lf_clear(spu_shuffle(mq[5], mq[5], rr[2]), lf_bits), lf_clear(spu_shuffle(mq[5], mq[5], rr[1]), lf_bits),
		                               lf_clear(spu_shuffle(mq[5], mq[5], rr[0]), lf_bits)), rv), top);
		ih = spu_andc(spu_and(spu_sel(k4, z, lf_clear(spu_shuffle(mq[5], mq[5], rr[3]), lf_bits)), rv), last);
		lh = spu_sel(lr, spu_rlmaskqwbyte(lr, -1), pair);
	}
	hl = lf_list_c(lf_runs, lcv, kv, lc, iv, 16 * 64, 8 * 64, 4 * 64);
#if PIX_LF_TR
	return (uint32_t)(hl - lf_runs) | lf_tread_c(kv, iv) << 8 | (uint32_t)(lf_list_c(hl, lh, kh, lr, ih, 0, 8 * ws, 4 * ws) - hl) << 16;   /* (M8) */
#else
	return (uint32_t)(hl - lf_runs) | (uint32_t)(lf_list_c(hl, lh, kh, lr, ih, 0, 8 * ws, 4 * ws) - hl) << 16;
#endif
}

/* the loop filter of the two chroma planes (32x32) of a superblock, u then v, each as libvpx does it (vertical edges,
   then horizontal), in their windows (stride LCS, 48); their lists are one */
static __attribute__((noinline)) void lf_sb_chroma(uint8_t *u, uint8_t *v, const vp9_lf_mask *lfm, int mi_row, uint8_t *tt, lf_stats *st)
{
	const int ws = 48;
#if PIX_LF_TR
	const uint32_t nn = lf_runs_c((const qb *)lfm, lfc.mi_rows - mi_row, mi_row == 0), nv = nn & 0xFF, nh = nn >> 16;
	const int nt = lf_tlist((nn >> 8) & 0x3F, 48, 2, 3);   /* (M8: the blocks the vertical runs read, U's and V's alike) */
#else
	const uint32_t nn = lf_runs_c((const qb *)lfm, lfc.mi_rows - mi_row, mi_row == 0), nv = nn & 0xFFFF, nh = nn >> 16;
#endif
	uint32_t paths;
	int pl;

	for (pl = 0; pl < 2; pl++) {
		uint8_t *const w = pl ? v : u;

#if PIX_LF_TR
		lf_transpose_m(w, ws, tt, nt, 0, st);
#else
		lf_transpose(w, ws, tt, 2, 3, 0, st);
#endif
		paths = lf_do_runs(lf_runs, (int)nv, tt, 64);
		st->f4 += paths & 255;
		st->f8 += (paths >> 8) & 255;
		st->f16 += (paths >> 16) & 255;
#if PIX_LF_TR
		lf_transpose_m(w, ws, tt, nt, 1, st);
#else
		lf_transpose(w, ws, tt, 2, 3, 1, st);
#endif
		paths = lf_do_runs(lf_runs + nv, (int)nh, w, ws);
		st->edges += nv + nh;
		st->f4 += paths & 255;
		st->f8 += (paths >> 8) & 255;
		st->f16 += (paths >> 16) & 255;
	}
}
