/* SIMD deblocking of one macroblock (same bytes as deblock_mb in common/recon.c with rk_edge_luma /
   rk_edge_chroma): 16 lines of an edge at once. Horizontal edges work on rows directly; the vertical
   edges of the luma work on the transposed macroblock (plus the 4 columns left of it), the chroma ones on
   the 16 lines of Cb and Cr gathered and transposed together. Included by main.c after simd.h.

   Everything stays in registers (version 1.3; the first console run showed why): the loops over lines
   and edges are unrolled, because a loop over a vector array costs a store and a load per element on the
   SPU and exposes every latency of the in-order pipeline; the filters take and return their lines by
   value (the SPU ABI passes both in registers); and the edge parameters (alpha, beta, tc0 of the left,
   top and inner edges of luma, Cb and Cr) come from one set of shuffle lookups per macroblock instead of
   scalar table reads per edge. */
#ifndef SIMD_DEBLOCK_H
#define SIMD_DEBLOCK_H

static const vu8 MERGEH = { 0, 16, 1, 17, 2, 18, 3, 19, 4, 20, 5, 21, 6, 22, 7, 23 };
static const vu8 MERGEL = { 8, 24, 9, 25, 10, 26, 11, 27, 12, 28, 13, 29, 14, 30, 15, 31 };
/* bytes 0..7 / 8..15 zero-extended to halfwords */
static const vu8 UNPK0 = { 0x80, 0, 0x80, 1, 0x80, 2, 0x80, 3, 0x80, 4, 0x80, 5, 0x80, 6, 0x80, 7 };
static const vu8 UNPK1 = { 0x80, 8, 0x80, 9, 0x80, 10, 0x80, 11, 0x80, 12, 0x80, 13, 0x80, 14, 0x80, 15 };
/* mask bytes 0..7 / 8..15 widened to halfwords (0xFF -> 0xFFFF) */
static const vu8 MASK0 = { 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7 };
static const vu8 MASK1 = { 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13, 14, 14, 15, 15 };
static const vu8 FIRST8 = { 0, 1, 2, 3, 4, 5, 6, 7, 16, 17, 18, 19, 20, 21, 22, 23 };
static const vu8 LOW8 = { 255, 255, 255, 255, 255, 255, 255, 255, 0, 0, 0, 0, 0, 0, 0, 0 };   /* bytes 0..7 */
static const vu8 IOTA = { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15 };
static const vu8 GATHER4 = { 0, 1, 2, 3, 16, 17, 18, 19, 0, 1, 2, 3, 16, 17, 18, 19 };
static const vu8 COLUMN4 = { 0, 4, 8, 12, 16, 20, 24, 28, 0, 4, 8, 12, 16, 20, 24, 28 };

/* one round of the transposes: byte merges of v[i] with v[i + n/2] (unrolled: the arrays stay in registers) */
#define MERGE_ROUND(v, t, n)                                       \
	do {                                                           \
		int i_;                                                    \
		_Pragma("GCC unroll 16")                                   \
		for (i_ = 0; i_ < (n) / 2; i_++) {                         \
			t[2 * i_] = spu_shuffle(v[i_], v[i_ + (n) / 2], MERGEH);     \
			t[2 * i_ + 1] = spu_shuffle(v[i_], v[i_ + (n) / 2], MERGEL); \
		}                                                          \
		_Pragma("GCC unroll 16")                                   \
		for (i_ = 0; i_ < (n); i_++)                               \
			v[i_] = t[i_];                                         \
	} while (0)

/* 16 x 16 bytes: v[r] byte c -> v[c] byte r (4 rounds rotate the 8 index bits by 4) */
SI void transpose16(vu8 *v)
{
	vu8 t[16];

	MERGE_ROUND(v, t, 16);
	MERGE_ROUND(v, t, 16);
	MERGE_ROUND(v, t, 16);
	MERGE_ROUND(v, t, 16);
}

SI vs16 clip3h(vs16 lo, vs16 hi, vs16 v)
{
	v = spu_sel(v, hi, spu_cmpgt(v, hi));
	return spu_sel(v, lo, spu_cmpgt(lo, v));
}

SI int any_set(vu8 m)
{
	return spu_extract(spu_gather(m), 0) != 0;
}

typedef struct {
	vu8 p2, p1, p0, q0, q1, q2;
} lumaout;

typedef struct {
	vu8 p0, q0;
} chromaout;

/* luma, 16 lines: bs and tc0 per line, alpha / beta per line (8.7.2.3 / 8.7.2.4) */
static lumaout filter_luma16(vu8 P3, vu8 P2, vu8 P1, vu8 P0, vu8 Q0, vu8 Q1, vu8 Q2, vu8 Q3, vu8 bs, vu8 tc0, vu8 alpha,
                             vu8 beta, vu8 alpha4)
{
	const vu8 zero = spu_splats((unsigned char)0);
	vu8 ad = spu_absd(P0, Q0);
	vu8 m = spu_and(spu_and(spu_cmpgt(bs, zero), spu_cmpgt(alpha, ad)),
	                spu_and(spu_cmpgt(beta, spu_absd(P1, P0)), spu_cmpgt(beta, spu_absd(Q1, Q0))));
	vu8 ap, aq, avg, b4, np0[2], nq0[2], np1[2], nq1[2], sp0[2], sp1[2], sp2[2], sq0[2], sq1[2], sq2[2];
	vu8 rp0, rq0, rp1, rq1, rp2, rq2;
	lumaout o;
	int hf, strong;

	o.p2 = P2;
	o.p1 = P1;
	o.p0 = P0;
	o.q0 = Q0;
	o.q1 = Q1;
	o.q2 = Q2;
	if (!any_set(m))
		return o;
	ap = spu_cmpgt(beta, spu_absd(P2, P0));
	aq = spu_cmpgt(beta, spu_absd(Q2, Q0));
	avg = spu_avg(P0, Q0);
	b4 = spu_cmpeq(bs, (unsigned char)4);
	strong = any_set(spu_and(b4, m));
	_Pragma("GCC unroll 2")
	for (hf = 0; hf < 2; hf++) {
		const vu8 U = hf ? UNPK1 : UNPK0, M = hf ? MASK1 : MASK0;
		vs16 p0 = (vs16)spu_shuffle(P0, P0, U), q0 = (vs16)spu_shuffle(Q0, Q0, U);
		vs16 p1 = (vs16)spu_shuffle(P1, P1, U), q1 = (vs16)spu_shuffle(Q1, Q1, U);
		vs16 p2 = (vs16)spu_shuffle(P2, P2, U), q2 = (vs16)spu_shuffle(Q2, Q2, U);
		vs16 t0 = (vs16)spu_shuffle(tc0, tc0, U), av = (vs16)spu_shuffle(avg, avg, U);
		vs16 tc = spu_sub(spu_sub(t0, (vs16)spu_shuffle(ap, ap, M)), (vs16)spu_shuffle(aq, aq, M));
		vs16 nt0 = spu_sub((vs16)spu_splats((short)0), t0);
		vs16 d = spu_rlmaska(spu_add(spu_add(spu_sl(spu_sub(q0, p0), 2), spu_sub(p1, q1)), 4), -3);

		d = clip3h(spu_sub((vs16)spu_splats((short)0), tc), tc, d);
		np0[hf] = (vu8)clip255(spu_add(p0, d));
		nq0[hf] = (vu8)clip255(spu_sub(q0, d));
		np1[hf] = (vu8)spu_add(p1, clip3h(nt0, t0, spu_rlmaska(spu_sub(spu_add(p2, av), spu_sl(p1, 1)), -1)));
		nq1[hf] = (vu8)spu_add(q1, clip3h(nt0, t0, spu_rlmaska(spu_sub(spu_add(q2, av), spu_sl(q1, 1)), -1)));
		if (strong) {
			vs16 p3 = (vs16)spu_shuffle(P3, P3, U), q3 = (vs16)spu_shuffle(Q3, Q3, U);
			vs16 a = spu_add(p0, q0), tp = spu_add(p1, a), tq = spu_add(q1, a);

			sp1[hf] = (vu8)spu_rlmask(spu_add(spu_add(p2, tp), 2), -2);
			sp0[hf] = (vu8)spu_rlmask(spu_add(spu_add(spu_sl(tp, 1), p2), spu_add(q1, 4)), -3);
			sp2[hf] = (vu8)spu_rlmask(spu_add(spu_add(spu_sl(p3, 1), spu_add(p2, spu_sl(p2, 1))), spu_add(tp, 4)), -3);
			sq1[hf] = (vu8)spu_rlmask(spu_add(spu_add(q2, tq), 2), -2);
			sq0[hf] = (vu8)spu_rlmask(spu_add(spu_add(spu_sl(tq, 1), q2), spu_add(p1, 4)), -3);
			sq2[hf] = (vu8)spu_rlmask(spu_add(spu_add(spu_sl(q3, 1), spu_add(q2, spu_sl(q2, 1))), spu_add(tq, 4)), -3);
			/* the weak p0 / q0 of bS 4 go where the strong ones do not apply */
			sp0[hf] = (vu8)spu_sel((vs16)sp0[hf], spu_rlmask(spu_add(spu_add(spu_sl(p1, 1), p0), spu_add(q1, 2)), -2),
			                       spu_cmpeq((vs16)spu_shuffle(spu_and(ap, spu_cmpgt(alpha4, ad)), zero, M), 0));
			sq0[hf] = (vu8)spu_sel((vs16)sq0[hf], spu_rlmask(spu_add(spu_add(spu_sl(q1, 1), q0), spu_add(p1, 2)), -2),
			                       spu_cmpeq((vs16)spu_shuffle(spu_and(aq, spu_cmpgt(alpha4, ad)), zero, M), 0));
		}
	}
	rp0 = spu_shuffle(np0[0], np0[1], PACK16);
	rq0 = spu_shuffle(nq0[0], nq0[1], PACK16);
	rp1 = spu_sel(P1, spu_shuffle(np1[0], np1[1], PACK16), ap);
	rq1 = spu_sel(Q1, spu_shuffle(nq1[0], nq1[1], PACK16), aq);
	rp2 = P2;
	rq2 = Q2;
	if (strong) {
		vu8 sp = spu_and(ap, spu_cmpgt(alpha4, ad)), sq = spu_and(aq, spu_cmpgt(alpha4, ad));

		rp0 = spu_sel(rp0, spu_shuffle(sp0[0], sp0[1], PACK16), b4);
		rq0 = spu_sel(rq0, spu_shuffle(sq0[0], sq0[1], PACK16), b4);
		rp1 = spu_sel(rp1, spu_sel(P1, spu_shuffle(sp1[0], sp1[1], PACK16), sp), b4);
		rq1 = spu_sel(rq1, spu_sel(Q1, spu_shuffle(sq1[0], sq1[1], PACK16), sq), b4);
		rp2 = spu_sel(P2, spu_shuffle(sp2[0], sp2[1], PACK16), spu_and(b4, sp));
		rq2 = spu_sel(Q2, spu_shuffle(sq2[0], sq2[1], PACK16), spu_and(b4, sq));
	}
	o.p2 = spu_sel(P2, rp2, m);
	o.p1 = spu_sel(P1, rp1, m);
	o.p0 = spu_sel(P0, rp0, m);
	o.q0 = spu_sel(Q0, rq0, m);
	o.q1 = spu_sel(Q1, rq1, m);
	o.q2 = spu_sel(Q2, rq2, m);
	return o;
}

/* chroma, 16 lines (8 of Cb, 8 of Cr): new p0 and q0 */
static chromaout filter_chroma16(vu8 P1, vu8 P0, vu8 Q0, vu8 Q1, vu8 bs, vu8 tc0, vu8 alpha, vu8 beta)
{
	const vu8 zero = spu_splats((unsigned char)0);
	vu8 m = spu_and(spu_and(spu_cmpgt(bs, zero), spu_cmpgt(alpha, spu_absd(P0, Q0))),
	                spu_and(spu_cmpgt(beta, spu_absd(P1, P0)), spu_cmpgt(beta, spu_absd(Q1, Q0))));
	vu8 b4, np0[2], nq0[2];
	chromaout o;
	int hf;

	o.p0 = P0;
	o.q0 = Q0;
	if (!any_set(m))
		return o;
	b4 = spu_cmpeq(bs, (unsigned char)4);
	_Pragma("GCC unroll 2")
	for (hf = 0; hf < 2; hf++) {
		const vu8 U = hf ? UNPK1 : UNPK0, M = hf ? MASK1 : MASK0;
		vs16 p0 = (vs16)spu_shuffle(P0, P0, U), q0 = (vs16)spu_shuffle(Q0, Q0, U);
		vs16 p1 = (vs16)spu_shuffle(P1, P1, U), q1 = (vs16)spu_shuffle(Q1, Q1, U);
		vs16 tc = spu_add((vs16)spu_shuffle(tc0, tc0, U), 1);
		vs16 d = spu_rlmaska(spu_add(spu_add(spu_sl(spu_sub(q0, p0), 2), spu_sub(p1, q1)), 4), -3);
		vu16 s4 = (vu16)spu_shuffle(b4, b4, M);

		d = clip3h(spu_sub((vs16)spu_splats((short)0), tc), tc, d);
		np0[hf] = (vu8)spu_sel(clip255(spu_add(p0, d)), spu_rlmask(spu_add(spu_add(spu_sl(p1, 1), p0), spu_add(q1, 2)), -2), s4);
		nq0[hf] = (vu8)spu_sel(clip255(spu_sub(q0, d)), spu_rlmask(spu_add(spu_add(spu_sl(q1, 1), q0), spu_add(p1, 2)), -2), s4);
	}
	o.p0 = spu_sel(P0, spu_shuffle(np0[0], np0[1], PACK16), m);
	o.q0 = spu_sel(Q0, spu_shuffle(nq0[0], nq0[1], PACK16), m);
	return o;
}

/* per line: the bS (or tc0) of its 4-line segment; luma lines 0..15 */
static const vu8 SEG_LUMA = { 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3 };
/* chroma lines 0..7 of Cb then of Cr: 2 lines per segment */
static const vu8 SEG_CHROMA = { 0, 0, 1, 1, 2, 2, 3, 3, 0, 0, 1, 1, 2, 2, 3, 3 };

/* 16 lines x 4 bytes (at byte b of each line's quadword l[i]) -> 4 vectors of 16 lines */
SI void gather16x4(const vu8 *l, int b, vu8 *c)
{
	const vu8 P = (vu8)spu_add((vu16)GATHER4, spu_splats((unsigned short)(b * 0x0101)));
	vu8 y[4];
	int k, j;

	_Pragma("GCC unroll 4")
	for (k = 0; k < 4; k++)
		y[k] = spu_shuffle(spu_shuffle(l[4 * k], l[4 * k + 1], P), spu_shuffle(l[4 * k + 2], l[4 * k + 3], P), FIRST8);
	_Pragma("GCC unroll 4")
	for (j = 0; j < 4; j++) {
		const vu8 Q = (vu8)spu_add((vu16)COLUMN4, spu_splats((unsigned short)(j * 0x0101)));

		c[j] = spu_shuffle(spu_shuffle(y[0], y[1], Q), spu_shuffle(y[2], y[3], Q), FIRST8);
	}
}

/* the inverse: the 4 column vectors back into bytes b..b+3 (b a multiple of 4) of the 16 line quadwords */
SI void scatter16x4(vu8 *l, int b, const vu8 *c)
{
	static const vu8 Q = { 0, 16, 0, 0, 1, 17, 0, 0, 2, 18, 0, 0, 3, 19, 0, 0 };
	static const vu8 R = { 0, 1, 16, 17, 4, 5, 20, 21, 8, 9, 24, 25, 12, 13, 28, 29 };
	static const vu8 REP = { 0, 1, 2, 3, 0, 1, 2, 3, 0, 1, 2, 3, 0, 1, 2, 3 };
	static const vu8 M4 = { 255, 255, 255, 255, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 };
	const vu8 mask = spu_rlqwbyte(M4, 16 - b);
	vu8 y[4];
	int k, i;

	/* y[k]: lines 4k..4k+3, their 4 bytes each in a row */
	_Pragma("GCC unroll 4")
	for (k = 0; k < 4; k++) {
		vu8 q = (vu8)spu_add((vu16)Q, spu_splats((unsigned short)(4 * k * 0x0101)));

		y[k] = spu_shuffle(spu_shuffle(c[0], c[1], q), spu_shuffle(c[2], c[3], q), R);
	}
	_Pragma("GCC unroll 16")
	for (i = 0; i < 16; i++) {
		vu8 rep = spu_shuffle(y[i >> 2], y[i >> 2], (vu8)spu_add((vu16)REP, spu_splats((unsigned short)((i & 3) * 4 * 0x0101))));

		l[i] = spu_sel(l[i], spu_rlqwbyte(rep, 16 - b), mask);
	}
}

/* ---- the edge parameters ------------------------------------------------------------------------------
   By average QP (indexA / indexB = clip3(0, 51, qPav + offset), 8.7.2.2): alpha, alpha / 4 + 2, beta and the
   three tc0, and the chroma QP of both components by luma QP. 64 entries each, so that a pair of shuffles
   looks up 16 lanes at once; rebuilt whenever the offsets change (once per picture in pass 2). */
static struct {
	vu8 alpha[4], alpha4[4], beta[4], tc0[3][4], cqp[2][4];
	int aoff, boff, coff0, coff1, valid;
} dtab;

static void deb_tables(const recon_params *p)
{
	uint8_t *al = (uint8_t *)dtab.alpha, *a4 = (uint8_t *)dtab.alpha4, *be = (uint8_t *)dtab.beta;
	uint8_t *t0 = (uint8_t *)dtab.tc0[0], *t1 = (uint8_t *)dtab.tc0[1], *t2 = (uint8_t *)dtab.tc0[2];
	uint8_t *c0 = (uint8_t *)dtab.cqp[0], *c1 = (uint8_t *)dtab.cqp[1];
	int q;

	for (q = 0; q < 64; q++) {
		int qq = q < 52 ? q : 51, ia = rk_clip3(0, 51, qq + p->alpha_offset), ib = rk_clip3(0, 51, qq + p->beta_offset);

		al[q] = deb_alpha[ia];
		a4[q] = (uint8_t)((deb_alpha[ia] >> 2) + 2);
		be[q] = deb_beta[ib];
		t0[q] = deb_tc0[ia][0];
		t1[q] = deb_tc0[ia][1];
		t2[q] = deb_tc0[ia][2];
		c0[q] = chroma_qp_tab[rk_clip3(0, 51, qq + p->cqp_offset[0])];
		c1[q] = chroma_qp_tab[rk_clip3(0, 51, qq + p->cqp_offset[1])];
	}
	dtab.aoff = p->alpha_offset;
	dtab.boff = p->beta_offset;
	dtab.coff0 = p->cqp_offset[0];
	dtab.coff1 = p->cqp_offset[1];
	dtab.valid = 1;
}

/* 16 lanes of a 64-entry table (lanes with indices 64 and up give some value, never used) */
SI vu8 lut64(const vu8 *t, vu8 i)
{
	return spu_sel(spu_shuffle(t[0], t[1], i), spu_shuffle(t[2], t[3], i), spu_cmpgt(i, spu_splats((unsigned char)31)));
}

/* lanes of the parameter vectors: the edge kinds inner, left, top of luma, then of Cb, then of Cr */
enum { KI, KL, KT };
#define KCB(k) (3 + (k))
#define KCR(k) (6 + (k))

static const vu8 DB_IDXA = { 0, 1, 2, 16, 17, 18, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128 };
static const vu8 DB_IDXB = { 0, 1, 2, 3, 4, 5, 16, 17, 18, 128, 128, 128, 128, 128, 128, 128 };
/* a luma kind's tc0 table: bytes 1..3 tc0 for bS 1..3, bytes 0 and 4 zero (bS 0 and 4); t0 / t1 first, then t2 */
static const vu8 DB_TA[3] = {
	{ 128, 0, 16, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128 },
	{ 128, 1, 17, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128 },
	{ 128, 2, 18, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128 },
};
static const vu8 DB_TB[3] = {
	{ 0, 1, 2, 16, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128 },
	{ 0, 1, 2, 17, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128 },
	{ 0, 1, 2, 18, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128 },
};
/* a chroma kind's: Cb at bytes 0..4, Cr at bytes 8..12 */
static const vu8 DB_CTA[3] = {
	{ 128, 3, 19, 128, 128, 128, 128, 128, 128, 6, 22, 128, 128, 128, 128, 128 },
	{ 128, 4, 20, 128, 128, 128, 128, 128, 128, 7, 23, 128, 128, 128, 128, 128 },
	{ 128, 5, 21, 128, 128, 128, 128, 128, 128, 8, 24, 128, 128, 128, 128, 128 },
};
static const vu8 DB_CTB[3] = {
	{ 0, 1, 2, 19, 128, 128, 128, 128, 8, 9, 10, 22, 128, 128, 128, 128 },
	{ 0, 1, 2, 20, 128, 128, 128, 128, 8, 9, 10, 23, 128, 128, 128, 128 },
	{ 0, 1, 2, 21, 128, 128, 128, 128, 8, 9, 10, 24, 128, 128, 128, 128 },
};
/* alpha / beta of a chroma kind: Cb lanes 0..7, Cr lanes 8..15 */
static const vu8 DB_CSPL[3] = {
	{ 3, 3, 3, 3, 3, 3, 3, 3, 6, 6, 6, 6, 6, 6, 6, 6 },
	{ 4, 4, 4, 4, 4, 4, 4, 4, 7, 7, 7, 7, 7, 7, 7, 7 },
	{ 5, 5, 5, 5, 5, 5, 5, 5, 8, 8, 8, 8, 8, 8, 8, 8 },
};
/* chroma tc0 per line: the Cr lines index the Cr half of the kind's table */
static const vu8 DB_CR8 = { 0, 0, 0, 0, 0, 0, 0, 0, 8, 8, 8, 8, 8, 8, 8, 8 };

typedef struct {
	vu8 al, be, a4, tct;            /* alpha, beta, alpha / 4 + 2 per lane; the tc0 table by bS */
} dkind;

SI dkind luma_kind(vu8 al, vu8 be, vu8 a4, vu8 t0, vu8 t1, vu8 t2, int k)
{
	const vu8 s = spu_splats((unsigned char)k);
	dkind r;

	r.al = spu_shuffle(al, al, s);
	r.be = spu_shuffle(be, be, s);
	r.a4 = spu_shuffle(a4, a4, s);
	r.tct = spu_shuffle(spu_shuffle(t0, t1, DB_TA[k]), t2, DB_TB[k]);
	return r;
}

SI dkind chroma_kind(vu8 al, vu8 be, vu8 t0, vu8 t1, vu8 t2, int k)
{
	dkind r;

	r.al = spu_shuffle(al, al, DB_CSPL[k]);
	r.be = spu_shuffle(be, be, DB_CSPL[k]);
	r.a4 = r.al;
	r.tct = spu_shuffle(spu_shuffle(t0, t1, DB_CTA[k]), t2, DB_CTB[k]);
	return r;
}

SI lumaout luma_edge(const vu8 *l, vu8 bs4, const dkind *k)
{
	vu8 bsl = spu_shuffle(bs4, bs4, SEG_LUMA);

	return filter_luma16(l[0], l[1], l[2], l[3], l[4], l[5], l[6], l[7], bsl, spu_shuffle(k->tct, k->tct, bsl), k->al, k->be,
	                     k->a4);
}

SI chromaout chroma_edge(vu8 p1, vu8 p0, vu8 q0, vu8 q1, vu8 bs4, const dkind *k)
{
	vu8 bsl = spu_shuffle(bs4, bs4, SEG_CHROMA);

	return filter_chroma16(p1, p0, q0, q1, bsl, spu_shuffle(k->tct, k->tct, spu_or(bsl, DB_CR8)), k->al, k->be);
}

static void simd_deblock_mb(const recon_params *p, const recon_dbk *d, uint8_t *y, int ys, uint8_t *u, uint8_t *v, int cs)
{
	const vu8 zero = spu_splats((unsigned char)0);
	const vu8 bs0 = *(const vu8 *)d->bs[0], bs1 = *(const vu8 *)d->bs[1];   /* bs[dir][e][s] at byte e * 4 + s */
	const unsigned ev = spu_extract(spu_gather(spu_cmpgt((vu32)bs0, 0)), 0);    /* edge e with some bS > 0: bit 3 - e */
	const unsigned eh = spu_extract(spu_gather(spu_cmpgt((vu32)bs1, 0)), 0);
	unsigned g, von, hon, cvon, chon;
	dkind kI, kL, kT, cI, cL, cT;
	int e, i;

	if (!(ev | eh))
		return;
	if (!dtab.valid || dtab.aoff != p->alpha_offset || dtab.boff != p->beta_offset || dtab.coff0 != p->cqp_offset[0] ||
	    dtab.coff1 != p->cqp_offset[1])
		deb_tables(p);
	{
		/* qp, qp_left, qp_top in bytes 0..2; qPav = (qPp + qPq + 1) >> 1 is avgb (lane 0: the inner edges) */
		const vu8 dq = *(const vu8 *)&d->qp, s0 = spu_splats((unsigned char)0);
		const vu8 c0 = lut64(dtab.cqp[0], dq), c1 = lut64(dtab.cqp[1], dq);
		const vu8 av = spu_avg(dq, spu_shuffle(dq, dq, s0));
		const vu8 a0 = spu_avg(c0, spu_shuffle(c0, c0, s0)), a1 = spu_avg(c1, spu_shuffle(c1, c1, s0));
		const vu8 idx = spu_shuffle(spu_shuffle(av, a0, DB_IDXA), a1, DB_IDXB);
		const vu8 al = lut64(dtab.alpha, idx), be = lut64(dtab.beta, idx), a4 = lut64(dtab.alpha4, idx);
		const vu8 t0 = lut64(dtab.tc0[0], idx), t1 = lut64(dtab.tc0[1], idx), t2 = lut64(dtab.tc0[2], idx);

		/* the kinds whose alpha and beta are both > 0 (lane k: bit 15 - k) */
		g = spu_extract(spu_gather(spu_and(spu_cmpgt(al, zero), spu_cmpgt(be, zero))), 0);
		kI = luma_kind(al, be, a4, t0, t1, t2, KI);
		kL = luma_kind(al, be, a4, t0, t1, t2, KL);
		kT = luma_kind(al, be, a4, t0, t1, t2, KT);
		cI = chroma_kind(al, be, t0, t1, t2, KI);
		cL = chroma_kind(al, be, t0, t1, t2, KL);
		cT = chroma_kind(al, be, t0, t1, t2, KT);
	}
#define KON(lane) ((g >> (15 - (lane))) & 1)
	von = ev & ((KON(KL) << 3) | (KON(KI) * 7));
	hon = eh & ((KON(KT) << 3) | (KON(KI) * 7));
	/* chroma edge 0 / 1 = luma edge 0 / 2 (bits 3 / 1), on for Cb or Cr */
	cvon = ev & (((KON(KCB(KL)) | KON(KCR(KL))) << 3) | ((KON(KCB(KI)) | KON(KCR(KI))) << 1));
	chon = eh & (((KON(KCB(KT)) | KON(KCR(KT))) << 3) | ((KON(KCB(KI)) | KON(KCR(KI))) << 1));
#undef KON

	/* luma, vertical edges: on the transposed macroblock */
	if (von) {
		vu8 c[16], cl[4], w[8];
		lumaout o;

		_Pragma("GCC unroll 16")
		for (i = 0; i < 16; i++)
			c[i] = *(const vu8 *)(y + i * ys);
		transpose16(c);
		if (von & 8) {                  /* the left edge: the 4 columns left of the macroblock */
			vu8 l[16];

			_Pragma("GCC unroll 16")
			for (i = 0; i < 16; i++)
				l[i] = *(const vu8 *)(y + i * ys - 16);
			gather16x4(l, 12, cl);
			w[0] = cl[0], w[1] = cl[1], w[2] = cl[2], w[3] = cl[3];
			w[4] = c[0], w[5] = c[1], w[6] = c[2], w[7] = c[3];
			o = luma_edge(w, bs0, &kL);
			cl[1] = o.p2, cl[2] = o.p1, cl[3] = o.p0, c[0] = o.q0, c[1] = o.q1, c[2] = o.q2;
		}
		_Pragma("GCC unroll 3")
		for (e = 1; e < 4; e++) {
			if (!(von & (8 >> e)))
				continue;
			_Pragma("GCC unroll 8")
			for (i = 0; i < 8; i++)
				w[i] = c[4 * e - 4 + i];
			o = luma_edge(w, spu_rlqwbyte(bs0, 4 * e), &kI);
			c[4 * e - 3] = o.p2, c[4 * e - 2] = o.p1, c[4 * e - 1] = o.p0;
			c[4 * e] = o.q0, c[4 * e + 1] = o.q1, c[4 * e + 2] = o.q2;
		}
		transpose16(c);
		_Pragma("GCC unroll 16")
		for (i = 0; i < 16; i++)
			*(vu8 *)(y + i * ys) = c[i];
		if (von & 8) {
			vu8 l[16];

			_Pragma("GCC unroll 16")
			for (i = 0; i < 16; i++)
				l[i] = *(const vu8 *)(y + i * ys - 16);
			scatter16x4(l, 12, cl);
			_Pragma("GCC unroll 16")
			for (i = 0; i < 16; i++)
				*(vu8 *)(y + i * ys - 16) = l[i];
		}
	}

	/* luma, horizontal edges: rows -4..15 (the rows above only for the top edge) */
	if (hon) {
		vu8 r[20];
		lumaout o;

		if (hon & 8) {
			_Pragma("GCC unroll 4")
			for (i = 0; i < 4; i++)
				r[i] = *(const vu8 *)(y + (i - 4) * ys);
		}
		_Pragma("GCC unroll 16")
		for (i = 4; i < 20; i++)
			r[i] = *(const vu8 *)(y + (i - 4) * ys);
		_Pragma("GCC unroll 4")
		for (e = 0; e < 4; e++) {
			if (!(hon & (8 >> e)))
				continue;
			o = luma_edge(r + 4 * e, spu_rlqwbyte(bs1, 4 * e), e ? &kI : &kT);
			r[4 * e + 1] = o.p2, r[4 * e + 2] = o.p1, r[4 * e + 3] = o.p0;
			r[4 * e + 4] = o.q0, r[4 * e + 5] = o.q1, r[4 * e + 6] = o.q2;
		}
		if (hon & 8) {
			_Pragma("GCC unroll 3")
			for (i = 1; i < 4; i++)
				*(vu8 *)(y + (i - 4) * ys) = r[i];
		}
		_Pragma("GCC unroll 15")
		for (i = 4; i < 19; i++)
			*(vu8 *)(y + (i - 4) * ys) = r[i];
	}

	/* chroma: Cb lines in lanes 0..7, Cr lines in lanes 8..15 */
	{
		const int off = (int)((uintptr_t)u & 15);

		/* vertical edges (chroma columns 0 and 4): 16 lines x 8 columns (-2..5) */
		if (cvon) {
			const int s = (off - 2) & 15, k0 = off >= 2 ? 0 : -1;   /* s: where a line's first byte sits in q[0] */
			const vu8 P = pat_u8(s);
			vu8 x[8], t[8];
			chromaout o;

			_Pragma("GCC unroll 8")
			for (i = 0; i < 8; i++) {           /* x[i]: lines 2i and 2i + 1 (Cb rows 0..7, then Cr rows 0..7) */
				const uint8_t *r0 = i < 4 ? u + 2 * i * cs : v + (2 * i - 8) * cs;
				const vu8 *qa = (const vu8 *)(r0 - off) + k0, *qb = (const vu8 *)(r0 + cs - off) + k0;

				x[i] = spu_shuffle(spu_shuffle(qa[0], qa[1], P), spu_shuffle(qb[0], qb[1], P), FIRST8);
			}
			/* 16 x 8 transpose: 4 rounds (7 index bits rotated by 4) */
			MERGE_ROUND(x, t, 8);
			MERGE_ROUND(x, t, 8);
			MERGE_ROUND(x, t, 8);
			MERGE_ROUND(x, t, 8);
			if (cvon & 8) {
				o = chroma_edge(x[0], x[1], x[2], x[3], bs0, &cL);
				x[1] = o.p0, x[2] = o.q0;
			}
			if (cvon & 2) {
				o = chroma_edge(x[4], x[5], x[6], x[7], spu_rlqwbyte(bs0, 8), &cI);
				x[5] = o.p0, x[6] = o.q0;
			}
			/* back: 3 more rounds complete the rotation, then lines (odd lines in bytes 8..15) */
			MERGE_ROUND(x, t, 8);
			MERGE_ROUND(x, t, 8);
			MERGE_ROUND(x, t, 8);
			{
				/* bytes s..s+7 (mod 16): those from s up in q[0], the wrapped ones in q[1] */
				const vu8 m0 = spu_rlqwbyte(LOW8, 16 - s), lt = spu_cmpgt(spu_splats((unsigned char)s), IOTA);
				const vu8 ma = spu_andc(m0, lt), mb = spu_and(m0, lt);

				_Pragma("GCC unroll 16")
				for (i = 0; i < 16; i++) {
					uint8_t *row = i < 8 ? u + i * cs : v + (i - 8) * cs;
					vu8 *q = (vu8 *)(row - off) + k0;
					vu8 sh = spu_rlqwbyte(x[i >> 1], ((i & 1) ? 24 : 16) - s);

					q[0] = spu_sel(q[0], sh, ma);
					q[1] = spu_sel(q[1], sh, mb);
				}
			}
		}

		/* horizontal edges (chroma rows 0 and 4): rows p1 p0 q0 q1 of Cb and Cr side by side */
		if (chon) {
			const vu8 Pm = (vu8)spu_add((vu16)FIRST8, spu_splats((unsigned short)(off * 0x0101)));
			const vu8 mk = spu_rlqwbyte(LOW8, 16 - off);

			_Pragma("GCC unroll 2")
			for (e = 0; e < 2; e++) {
				vu8 r4[4];
				chromaout o;
				int k;

				if (!(chon & (8 >> (2 * e))))
					continue;
				_Pragma("GCC unroll 4")
				for (k = 0; k < 4; k++) {
					int r = 4 * e - 2 + k;

					r4[k] = spu_shuffle(*(const vu8 *)(u + r * cs - off), *(const vu8 *)(v + r * cs - off), Pm);
				}
				o = chroma_edge(r4[0], r4[1], r4[2], r4[3], spu_rlqwbyte(bs1, 8 * e), e ? &cI : &cT);
				r4[1] = o.p0, r4[2] = o.q0;
				_Pragma("GCC unroll 2")
				for (k = 1; k < 3; k++) {
					int r = 4 * e - 2 + k;
					vu8 *qu = (vu8 *)(u + r * cs - off), *qv = (vu8 *)(v + r * cs - off);

					*qu = spu_sel(*qu, spu_rlqwbyte(r4[k], 16 - off), mk);
					*qv = spu_sel(*qv, spu_rlqwbyte(r4[k], 8 - off), mk);
				}
			}
		}
	}
}

#endif
