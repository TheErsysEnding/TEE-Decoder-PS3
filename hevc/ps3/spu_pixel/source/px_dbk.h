/* TEE HEVC SPU Test - spu_pixel: deblocking (8.7.2.5) with vectors (included by main.c), bit for bit px_dbk_luma /
   px_dbk_chroma of px_kern.h (hevc_dbk.c's luma_segment / chroma_segment).

   Eight lines a turn, one halfword lane each: two luma edge segments of 4 lines (lanes 0-3, 4-7) or 8 chroma lines.
     vertical edges   the 8 rows' bytes p3 .. q3 (16-byte loads around the edge, any alignment) transposed by shuffles
                      into the halfword vectors P3 .. Q3 (lane = row), filtered, transposed back and merged into the
                      rows' quadwords
     horizontal edges the rows p3 .. q3 of 8 columns (half an aligned quadword) unpacked, filtered, packed back
   The decisions of a segment (8.7.2.5.3: d from its lines 0 and 3, dSam, dEp, dEq) are computed for every lane and
   taken from lanes 0 and 3 (4 and 7) by shuffles; the strong and the normal filter are both computed and selected,
   no branch. A segment with tC = 0 is left as it is by both filters (the normal one filters no line: |delta| < 0;
   the strong one clips every sample to p +- 0), so "not filtered" (bS 0, a chroma bS below 2, a segment outside the
   region) is tC 0. The no-filter flags (pcm / transquant bypass: nDp = nDq = 0, p0' = p0, q0' = q0) are lane masks.
   Every sum of the filters fits a halfword (at most 8 * 255 + 4, delta at most 9 * 255 + 3 * 255 + 8).

   beta and tC per segment come from vectors of 16 (bytes): qPL = (QpQ + QpP + 1) >> 1 = avgb, the Table 8-12
   indices clipped as bytes with a bias (no byte add on the SPU: halfword adds of bytes whose sums stay below 256),
   the tables looked up by shuffles (64 entries: two 32-byte shuffles and a select); QpC of the chroma edges by
   Table 8-10 the same way. */
#ifndef PX_DBK_H
#define PX_DBK_H

/* Table 8-12: beta' (Q 0 .. 51) and tC' (Q 0 .. 53), padded to 64 */
static const qb dbk_beta_t[4] = {
	{ 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 },
	{ 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 20, 22, 24 },
	{ 26, 28, 30, 32, 34, 36, 38, 40, 42, 44, 46, 48, 50, 52, 54, 56 },
	{ 58, 60, 62, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64 }
};
static const qb dbk_tc_t[4] = {
	{ 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 },
	{ 0, 0, 1, 1, 1, 1, 1, 1, 1, 1, 1, 2, 2, 2, 2, 3 },
	{ 3, 3, 3, 4, 4, 4, 5, 5, 6, 6, 7, 8, 9, 10, 11, 13 },
	{ 14, 16, 18, 20, 22, 24, 24, 24, 24, 24, 24, 24, 24, 24, 24, 24 }
};
/* Table 8-10: QpC + 12 by qPi + 12 for qPi + 12 = 32 .. 95 (below 32: the same value) */
static const qb dbk_qpc_t[4] = {
	{ 32, 33, 34, 35, 36, 37, 38, 39, 40, 41, 41, 42, 43, 44, 45, 45 },
	{ 46, 46, 47, 47, 48, 48, 49, 49, 50, 51, 52, 53, 54, 55, 56, 57 },
	{ 58, 59, 60, 61, 62, 63, 64, 65, 66, 67, 68, 69, 70, 71, 72, 73 },
	{ 74, 75, 76, 77, 78, 79, 80, 81, 82, 83, 84, 85, 86, 87, 88, 89 }
};


/* bytes clipped to [lo, hi] (unsigned) */
static inline qb dbk_clampb(qb v, unsigned char lo, unsigned char hi)
{
	const qb l = spu_splats(lo), h = spu_splats(hi);

	v = spu_sel(v, l, spu_cmpgt(l, v));
	return spu_sel(v, h, spu_cmpgt(v, h));
}

/* t[idx] of a 64-entry table (idx 0 .. 63) */
static inline qb dbk_lut64(const qb *t, qb idx)
{
	const qb lo = spu_shuffle(t[0], t[1], idx), hi = spu_shuffle(t[2], t[3], idx);

	return spu_sel(lo, hi, spu_cmpgt(idx, spu_splats((unsigned char)31)));
}

/* beta, tC (0: the segment is not filtered) and the no-filter flags (bit 0 the q side's block, bit 1 the p side's) of
   16 luma edge segments: qq / qp the QpY of their Q / P blocks, bs their BS, fq / fp the HEVC_PFL_* of the blocks; bo /
   to slice_beta_offset_div2 / slice_tc_offset_div2 of the slice of q0,0 (8.7.2.5.3) */
static inline void dbk_par16(qb qq, qb qp, qb bs, qb fq, qb fp, int bo, int to, qb *beta, qb *tc, qb *fl)
{
	const qb k1 = spu_splats((unsigned char)1);
	const qb qpl = spu_avg(qq, qp);
	/* beta: Q = Clip3(0, 51, qPL + 2 bo) as Q + 12 */
	qb b = dbk_clampb(DBK_ADDB(qpl, 2 * bo + 12), 12, 63);
	/* tC: Q = Clip3(0, 53, qPL + 2 (bS - 1) + 2 to) as Q + 14 */
	qb t = DBK_ADDB((qb)spu_add((qhu)qpl, spu_add((qhu)bs, (qhu)bs)), 2 * to + 12);

	b = DBK_SUBB(b, 12);
	t = DBK_SUBB(dbk_clampb(t, 14, 67), 14);
	*beta = dbk_lut64(dbk_beta_t, b);
	*tc = spu_andc(dbk_lut64(dbk_tc_t, t), spu_cmpeq(bs, spu_splats((unsigned char)0)));
	*fl = spu_or(spu_and(fq, k1), (qb)spu_sl((qhu)spu_and(fp, k1), 1));
}

/* tC of 16 chroma edge segments (0 where the luma BS is not 2): qpl = qPL of their luma blocks, cqp cQpPicOffset
   (8.7.2.5.5) */
static inline qb dbk_tcc16(qb qpl, qb bs, int cqp, int to)
{
	/* qPi + 12; QpC + 12 by Table 8-10 */
	const qb b = DBK_ADDB(qpl, cqp + 12);
	const qb lo = spu_shuffle(dbk_qpc_t[0], dbk_qpc_t[1], b), hi = spu_shuffle(dbk_qpc_t[2], dbk_qpc_t[3], b);
	const qb c = spu_sel(b, spu_sel(lo, hi, spu_cmpgt(b, spu_splats((unsigned char)63))),
	                     spu_cmpgt(b, spu_splats((unsigned char)31)));
	/* Q = Clip3(0, 53, QpC + 2 + 2 to) as Q + 22 */
	const qb t = DBK_SUBB(dbk_clampb(DBK_ADDB(c, 2 * to + 12), 22, 75), 22);

	return spu_and(dbk_lut64(dbk_tc_t, t), spu_cmpeq(bs, spu_splats((unsigned char)2)));
}

/* ---- the filters on 8 lanes ----------------------------------------------------------------------------------- */
static const qb dbk_ln0 = { 0, 1, 0, 1, 0, 1, 0, 1, 8, 9, 8, 9, 8, 9, 8, 9 };          /* lane 0 / 4 of a segment */
static const qb dbk_ln3 = { 6, 7, 6, 7, 6, 7, 6, 7, 14, 15, 14, 15, 14, 15, 14, 15 };  /* lane 3 / 7 */

static inline qh dbk_abs(qh x)
{
	const qh s = spu_rlmaska(x, -15);

	return spu_sub(spu_xor(x, s), s);
}

/* Clip1: 0 .. 255 */
static inline qh dbk_clip1(qh x)
{
	const qh k255 = spu_splats((short)255);

	x = spu_andc(x, spu_rlmaska(x, -15));
	return spu_sel(x, k255, spu_cmpgt(x, k255));
}

/* x clipped to [-t, t] (t >= 0; nt = -t) */
static inline qh dbk_clipt(qh x, qh t, qh nt)
{
	x = spu_sel(x, t, spu_cmpgt(x, t));
	return spu_sel(x, nt, spu_cmpgt(nt, x));
}

/* any lane of a mask set */
static inline int dbk_anyh(qhu m)
{
	return spu_extract(spu_gather((qb)m), 0) != 0;
}

/* the luma filter of two segments: v[0 .. 7] = P3 .. Q3 (a lane a line), v[1 .. 6] filtered; beta, tc per lane (the
   segment's), nop / noq: all ones where the p / q side keeps its samples. 0 when no segment is filtered (d >= beta in
   both, or tC 0: v unchanged), else 1. (The strong filter's samples only when a segment takes it.) */
static inline __attribute__((always_inline)) int dbk_luma8(qh *v, qh beta, qh tc, qhu nop, qhu noq)
{
	const qh p3 = v[0], p2 = v[1], p1 = v[2], p0 = v[3], q0 = v[4], q1 = v[5], q2 = v[6], q3 = v[7];
	const qh z = spu_splats((short)0);
	/* 8.7.2.5.3: dp, dq of each line; d, dSam, dEp, dEq of each segment from its lines 0 and 3 */
	const qh dp = dbk_abs(spu_sub(spu_add(p2, p0), spu_sl(p1, 1)));
	const qh dq = dbk_abs(spu_sub(spu_add(q2, q0), spu_sl(q1, 1)));
	const qh dpq = spu_add(dp, dq);
	const qhu on = spu_and(spu_cmpgt(beta, spu_add(spu_shuffle(dpq, dpq, dbk_ln0), spu_shuffle(dpq, dpq, dbk_ln3))),
	                       spu_cmpgt(tc, z));

	if (__builtin_expect(!dbk_anyh(on), 0))
		return 0;
	{
		const qh t5 = spu_rlmaska(spu_add(spu_add(spu_sl(tc, 2), tc), spu_splats((short)1)), -1);
		const qhu s1 = spu_cmpgt(spu_rlmaska(beta, -2), spu_sl(dpq, 1));
		const qhu s2 = spu_cmpgt(spu_rlmaska(beta, -3), spu_add(dbk_abs(spu_sub(p3, p0)), dbk_abs(spu_sub(q0, q3))));
		const qhu s3 = spu_cmpgt(t5, dbk_abs(spu_sub(p0, q0)));
		const qhu ds = spu_and(spu_and(s1, s2), s3);
		const qhu strong = spu_and(on, spu_and(spu_shuffle(ds, ds, dbk_ln0), spu_shuffle(ds, ds, dbk_ln3)));
		const qh side = spu_rlmaska(spu_add(beta, spu_rlmaska(beta, -1)), -3);
		const qhu dep = spu_cmpgt(side, spu_add(spu_shuffle(dp, dp, dbk_ln0), spu_shuffle(dp, dp, dbk_ln3)));
		const qhu deq = spu_cmpgt(side, spu_add(spu_shuffle(dq, dq, dbk_ln0), spu_shuffle(dq, dq, dbk_ln3)));
		/* 8.7.2.5.7, normal: delta, the lines with |delta| < 10 tC */
		const qh a = spu_sub(q0, p0), b = spu_sub(q1, p1);
		const qh tc10 = spu_add(spu_sl(tc, 3), spu_sl(tc, 1)), ntc = spu_sub(z, tc);
		const qh th = spu_rlmaska(tc, -1), nth = spu_sub(z, th);
		qh delta = spu_rlmaska(spu_add(spu_sub(spu_add(spu_sl(a, 3), a), spu_add(spu_sl(b, 1), b)), spu_splats((short)8)), -4);
		const qhu lok = spu_and(spu_cmpgt(tc10, delta), spu_cmpgt(delta, spu_sub(z, tc10)));
		const qhu nm = spu_andc(spu_and(on, lok), strong);
		qh np0, nq0, np1, nq1;

		delta = dbk_clipt(delta, tc, ntc);
		np0 = dbk_clip1(spu_add(p0, delta));
		nq0 = dbk_clip1(spu_sub(q0, delta));
		np1 = dbk_clip1(spu_add(p1, dbk_clipt(spu_rlmaska(spu_add(spu_sub((qh)spu_avg((qb)p2, (qb)p0), p1), delta), -1), th,
		                                       nth)));
		nq1 = dbk_clip1(spu_add(q1, dbk_clipt(spu_rlmaska(spu_sub(spu_sub((qh)spu_avg((qb)q2, (qb)q0), q1), delta), -1), th,
		                                       nth)));
		if (__builtin_expect(dbk_anyh(strong), 0)) {
			/* strong (every sample p +- 2 tC; averages of samples: no Clip1) */
			const qh t2 = spu_sl(tc, 1), nt2 = spu_sub(z, t2);
			const qh k2 = spu_splats((short)2), k4 = spu_splats((short)4);
			const qh s = spu_add(spu_add(p1, p0), q0), t = spu_add(spu_add(p0, q0), q1);
			const qh sp0 = spu_rlmaska(spu_add(spu_add(spu_add(p2, spu_sl(s, 1)), q1), k4), -3);
			const qh sp1 = spu_rlmaska(spu_add(spu_add(p2, s), k2), -2);
			const qh sp2 = spu_rlmaska(spu_add(spu_add(spu_add(spu_sl(p3, 1), spu_add(p2, spu_sl(p2, 1))), s), k4), -3);
			const qh sq0 = spu_rlmaska(spu_add(spu_add(spu_add(q2, spu_sl(t, 1)), p1), k4), -3);
			const qh sq1 = spu_rlmaska(spu_add(spu_add(q2, t), k2), -2);
			const qh sq2 = spu_rlmaska(spu_add(spu_add(spu_add(spu_sl(q3, 1), spu_add(q2, spu_sl(q2, 1))), t), k4), -3);

			np0 = spu_sel(np0, spu_add(p0, dbk_clipt(spu_sub(sp0, p0), t2, nt2)), strong);
			np1 = spu_sel(np1, spu_add(p1, dbk_clipt(spu_sub(sp1, p1), t2, nt2)), strong);
			nq0 = spu_sel(nq0, spu_add(q0, dbk_clipt(spu_sub(sq0, q0), t2, nt2)), strong);
			nq1 = spu_sel(nq1, spu_add(q1, dbk_clipt(spu_sub(sq1, q1), t2, nt2)), strong);
			v[1] = spu_sel(p2, spu_add(p2, dbk_clipt(spu_sub(sp2, p2), t2, nt2)), spu_andc(strong, nop));
			v[6] = spu_sel(q2, spu_add(q2, dbk_clipt(spu_sub(sq2, q2), t2, nt2)), spu_andc(strong, noq));
		}
		{
			const qhu pm = spu_andc(spu_or(strong, nm), nop), qm = spu_andc(spu_or(strong, nm), noq);

			v[2] = spu_sel(p1, np1, spu_andc(spu_or(strong, spu_and(nm, dep)), nop));
			v[3] = spu_sel(p0, np0, pm);
			v[4] = spu_sel(q0, nq0, qm);
			v[5] = spu_sel(q1, nq1, spu_andc(spu_or(strong, spu_and(nm, deq)), noq));
		}
	}
	return 1;
}

/* the chroma filter of 8 lines (8.7.2.5.8): v[2 .. 5] = P1 P0 Q0 Q1, v[3], v[4] filtered */
static inline __attribute__((always_inline)) void dbk_chroma8(qh *v, qh tc, qhu nop, qhu noq)
{
	const qh p1 = v[2], p0 = v[3], q0 = v[4], q1 = v[5];
	const qh ntc = spu_sub(spu_splats((short)0), tc);
	const qh d = dbk_clipt(spu_rlmaska(spu_add(spu_sub(spu_add(spu_sl(spu_sub(q0, p0), 2), p1), q1), spu_splats((short)4)),
	                                   -3), tc, ntc);

	v[3] = spu_sel(dbk_clip1(spu_add(p0, d)), p0, nop);
	v[4] = spu_sel(dbk_clip1(spu_sub(q0, d)), q0, noq);
}

/* ---- vertical edges: 8 rows transposed ------------------------------------------------------------------------- */
/* stage 1: bytes 0..7 of two rows interleaved; stage 2: halfwords of two such; stage 3: words, unpacked */
static const qb dbk_t1 = { 0, 16, 1, 17, 2, 18, 3, 19, 4, 20, 5, 21, 6, 22, 7, 23 };
static const qb dbk_t2a = { 0, 1, 16, 17, 2, 3, 18, 19, 4, 5, 20, 21, 6, 7, 22, 23 };
static const qb dbk_t2b = { 8, 9, 24, 25, 10, 11, 26, 27, 12, 13, 28, 29, 14, 15, 30, 31 };
static const qb dbk_t3[4] = {
	{ 0x80, 0, 0x80, 1, 0x80, 2, 0x80, 3, 0x80, 16, 0x80, 17, 0x80, 18, 0x80, 19 },
	{ 0x80, 4, 0x80, 5, 0x80, 6, 0x80, 7, 0x80, 20, 0x80, 21, 0x80, 22, 0x80, 23 },
	{ 0x80, 8, 0x80, 9, 0x80, 10, 0x80, 11, 0x80, 24, 0x80, 25, 0x80, 26, 0x80, 27 },
	{ 0x80, 12, 0x80, 13, 0x80, 14, 0x80, 15, 0x80, 28, 0x80, 29, 0x80, 30, 0x80, 31 }
};
/* back: rows 0-3 / 4-7 of (p2 p1 | p0 q0) as 4 bytes a row, (q1 | q2) as 2 bytes a row, then row r's 6 bytes at bytes
   1 .. 6 */
static const qb dbk_b1a = { 0, 8, 16, 24, 1, 9, 17, 25, 2, 10, 18, 26, 3, 11, 19, 27 };
static const qb dbk_b1b = { 4, 12, 20, 28, 5, 13, 21, 29, 6, 14, 22, 30, 7, 15, 23, 31 };
static const qb dbk_b2 = { 0, 8, 1, 9, 2, 10, 3, 11, 4, 12, 5, 13, 6, 14, 7, 15 };
static const qb dbk_b3[8] = {
#define DBK_B3(r) { 0x80, 4 * ((r) & 3), 4 * ((r) & 3) + 1, 4 * ((r) & 3) + 2, 4 * ((r) & 3) + 3, 16 + 2 * (r), 17 + 2 * (r), \
                    0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80 }
	DBK_B3(0), DBK_B3(1), DBK_B3(2), DBK_B3(3), DBK_B3(4), DBK_B3(5), DBK_B3(6), DBK_B3(7)
#undef DBK_B3
};

/* the merge patterns of a row's 6 bytes (bytes 1 .. 6 of the second operand) into its two quadwords, for the p3 sample
   at byte o of the first (4: odd edges, 12: even ones), and the rotation that brings p3 .. q3 to bytes 0 .. 7 */
typedef struct {
	qb rot, lo, hi;
} dbk_vpat;

static const dbk_vpat dbk_vp[2] = {
	{ { 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19 },
	  { 0, 1, 2, 3, 4, 17, 18, 19, 20, 21, 22, 11, 12, 13, 14, 15 },
	  { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15 } },
	{ { 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27 },
	  { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 17, 18, 19 },
	  { 20, 21, 22, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15 } }
};

/* rows r .. r + 7 (stride ws: a multiple of 16) of the vertical edge whose p3 sample of the first row is at b:
   v[0 .. 7] = P3 .. Q3; q[2 r], q[2 r + 1]: each row's two quadwords */
static inline __attribute__((always_inline)) void dbk_vload(const uint8_t *b, int ws, const dbk_vpat *pt, qh *v, qb *q)
{
	const qb *row = (const qb *)((uintptr_t)b & ~(uintptr_t)15);
	qb x[8], s[4], w[4];

	_Pragma("GCC unroll 8")
	for (int r = 0; r < 8; r++) {
		q[2 * r] = row[r * (ws >> 4)];
		q[2 * r + 1] = row[r * (ws >> 4) + 1];
		x[r] = spu_shuffle(q[2 * r], q[2 * r + 1], pt->rot);
	}
	_Pragma("GCC unroll 4")
	for (int k = 0; k < 4; k++)
		s[k] = spu_shuffle(x[2 * k], x[2 * k + 1], dbk_t1);
	w[0] = spu_shuffle(s[0], s[1], dbk_t2a);
	w[1] = spu_shuffle(s[0], s[1], dbk_t2b);
	w[2] = spu_shuffle(s[2], s[3], dbk_t2a);
	w[3] = spu_shuffle(s[2], s[3], dbk_t2b);
	_Pragma("GCC unroll 4")
	for (int k = 0; k < 4; k++) {
		v[k] = (qh)spu_shuffle(w[0], w[2], dbk_t3[k]);
		v[4 + k] = (qh)spu_shuffle(w[1], w[3], dbk_t3[k]);
	}
}

/* v[1 .. 6] (P2 .. Q2, samples 0 .. 255) back into the rows loaded by dbk_vload */
static inline __attribute__((always_inline)) void dbk_vstore(uint8_t *b, int ws, const dbk_vpat *pt, const qh *v, const qb *q)
{
	qb *row = (qb *)((uintptr_t)b & ~(uintptr_t)15);
	const qb z0 = spu_shuffle((qb)v[1], (qb)v[2], px_pack8), z1 = spu_shuffle((qb)v[3], (qb)v[4], px_pack8);
	const qb z2 = spu_shuffle((qb)v[5], (qb)v[6], px_pack8);
	const qb h0 = spu_shuffle(z0, z1, dbk_b1a), h1 = spu_shuffle(z0, z1, dbk_b1b), k = spu_shuffle(z2, z2, dbk_b2);

	_Pragma("GCC unroll 8")
	for (int r = 0; r < 8; r++) {
		const qb g = spu_shuffle(r < 4 ? h0 : h1, k, dbk_b3[r]);

		row[r * (ws >> 4)] = spu_shuffle(q[2 * r], g, pt->lo);
		row[r * (ws >> 4) + 1] = spu_shuffle(q[2 * r + 1], g, pt->hi);
	}
}

/* ---- horizontal edges: 8 columns (half an aligned quadword) of the rows p3 .. q3 -------------------------------- */
static const qb dbk_mlo = { 17, 19, 21, 23, 25, 27, 29, 31, 8, 9, 10, 11, 12, 13, 14, 15 };
static const qb dbk_mhi = { 0, 1, 2, 3, 4, 5, 6, 7, 17, 19, 21, 23, 25, 27, 29, 31 };

/* rows (stride ws) from the p3 row's 8 columns at b (8-aligned): v[0 .. 7] = P3 .. Q3 (a lane a column) */
static inline __attribute__((always_inline)) void dbk_hload(const uint8_t *b, int ws, int rows, qh *v, qb *q)
{
	const qb *row = (const qb *)((uintptr_t)b & ~(uintptr_t)15);
	const qb un = ((uintptr_t)b & 8) ? px_hi8 : px_lo8;

	_Pragma("GCC unroll 8")
	for (int r = 0; r < rows; r++) {
		q[r] = row[r * (ws >> 4)];
		v[r] = (qh)spu_shuffle(q[r], q[r], un);
	}
}

/* rows r0 .. r1 - 1 of v back into their quadwords */
static inline __attribute__((always_inline)) void dbk_hstore(uint8_t *b, int ws, int r0, int r1, const qh *v, const qb *q)
{
	qb *row = (qb *)((uintptr_t)b & ~(uintptr_t)15);
	const qb m = ((uintptr_t)b & 8) ? dbk_mhi : dbk_mlo;

	_Pragma("GCC unroll 8")
	for (int r = r0; r < r1; r++)
		row[r * (ws >> 4)] = spu_shuffle(q[r], (qb)v[r], m);
}

/* ---- the per-lane parameters of 8 lanes from vectors of 16 segments ------------------------------------------- */
/* halfword lanes 0-3: byte c of x, lanes 4-7: byte c of y (shuffle(x, y, .)) - two segments from two rows */
static inline qb dbk_patv(int c)
{
	const qb base = { 0x80, 0, 0x80, 0, 0x80, 0, 0x80, 0, 0x80, 16, 0x80, 16, 0x80, 16, 0x80, 16 };

	return (qb)spu_add((qhu)base, spu_splats((unsigned short)c));
}

/* halfword lanes 0-3: byte 16 + c of x:y, lanes 4-7: byte 17 + c (c >= -16) - two segments from one row of 32 */
static inline qb dbk_path(int c)
{
	const qb base = { 0x80, 16, 0x80, 16, 0x80, 16, 0x80, 16, 0x80, 17, 0x80, 17, 0x80, 17, 0x80, 17 };

	return (qb)spu_add((qhu)base, spu_splats((unsigned short)c));
}

/* halfword lanes 2k, 2k + 1: byte 16 + c + k of x:y, k = 0 .. 3 (chroma lines: their luma 4x4 blocks) */
static inline qb dbk_path4(int c)
{
	const qb base = { 0x80, 16, 0x80, 16, 0x80, 17, 0x80, 17, 0x80, 18, 0x80, 18, 0x80, 19, 0x80, 19 };

	return (qb)spu_add((qhu)base, spu_splats((unsigned short)c));
}

/* halfword lanes 0-3: byte 16 + c of x:y, lanes 4-7: byte 18 + c (chroma columns: their segments' luma 4x4 columns) */
static inline qb dbk_patc(int c)
{
	const qb base = { 0x80, 16, 0x80, 16, 0x80, 16, 0x80, 16, 0x80, 18, 0x80, 18, 0x80, 18, 0x80, 18 };

	return (qb)spu_add((qhu)base, spu_splats((unsigned short)c));
}

/* chroma lines' flags from four 4x4 rows: lanes 0, 1 byte c of x, lanes 2, 3 byte c of y (4a; lanes 4-7 0), and the
   same into lanes 4, 5 / 6, 7 (4b) */
static inline qb dbk_pat4a(int c)
{
	const qb base = { 0x80, 0, 0x80, 0, 0x80, 16, 0x80, 16, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80 };

	return (qb)spu_add((qhu)base, spu_splats((unsigned short)c));
}

static inline qb dbk_pat4b(int c)
{
	const qb base = { 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0, 0x80, 0, 0x80, 16, 0x80, 16 };

	return (qb)spu_add((qhu)base, spu_splats((unsigned short)c));
}

static const qb dbk_hi8 = { 0, 0, 0, 0, 0, 0, 0, 0, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF };

/* any lane of a byte vector not 0 */
static inline int dbk_any(qb v)
{
	return spu_extract(spu_gather(spu_cmpgt(v, spu_splats((unsigned char)0))), 0) != 0;
}

#endif
