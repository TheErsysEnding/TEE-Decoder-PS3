/* SIMD deblocking strengths and motion field (compute_bs / store_col of common/recon.c, same bytes).
   One edge (4 segments) is one word vector: the motion of the 4 block pairs is compared at once, the
   vertical edges on the transposed 4x4 block grid. Included by main.c after recon.c. */
#ifndef SIMD_BS_H
#define SIMD_BS_H

static const uint8_t rev4[16] = { 0, 8, 4, 12, 2, 10, 6, 14, 1, 9, 5, 13, 3, 11, 7, 15 };

/* 4 bits, bit k = block k of a row or column -> word k all ones if set */
SI vu32 bits_w(unsigned b)
{
	return spu_maskw(rev4[b & 15]);
}

/* the 4 bits of column x of a raster 16-bit block mask */
SI unsigned col_bits(unsigned nz, int x)
{
	return ((nz >> x) & 1) | ((nz >> (x + 3)) & 2) | ((nz >> (x + 6)) & 4) | ((nz >> (x + 9)) & 8);
}

/* refid rows (int16, rows 0-1 in quadword 0, rows 2-3 in quadword 1) as words */
static const vu8 REFW[2] = {
	{ 0x80, 0x80, 0, 1, 0x80, 0x80, 2, 3, 0x80, 0x80, 4, 5, 0x80, 0x80, 6, 7 },
	{ 0x80, 0x80, 8, 9, 0x80, 0x80, 10, 11, 0x80, 0x80, 12, 13, 0x80, 0x80, 14, 15 },
};
/* refid column x from (quadword 0, quadword 1) as words */
static const vu8 REFC[4] = {
	{ 0x80, 0x80, 0, 1, 0x80, 0x80, 8, 9, 0x80, 0x80, 16, 17, 0x80, 0x80, 24, 25 },
	{ 0x80, 0x80, 2, 3, 0x80, 0x80, 10, 11, 0x80, 0x80, 18, 19, 0x80, 0x80, 26, 27 },
	{ 0x80, 0x80, 4, 5, 0x80, 0x80, 12, 13, 0x80, 0x80, 20, 21, 0x80, 0x80, 28, 29 },
	{ 0x80, 0x80, 6, 7, 0x80, 0x80, 14, 15, 0x80, 0x80, 22, 23, 0x80, 0x80, 30, 31 },
};
static const vu8 WORD3 = { 12, 13, 14, 15, 28, 29, 30, 31, 12, 13, 14, 15, 28, 29, 30, 31 };
static const vu8 PACKB = { 3, 7, 11, 15, 19, 23, 27, 31, 3, 7, 11, 15, 19, 23, 27, 31 };
static const vu8 FIRST4 = { 255, 255, 255, 255, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 };

/* words where the motion vectors (x, y halfwords) differ by 4 or more in x or y */
SI vu32 mvd_w(vs16 a, vs16 b)
{
	vs16 d = spu_sub(a, b);
	vu16 m = spu_or(spu_cmpgt(d, 3), spu_cmpgt(spu_splats((short)-3), d));

	return spu_cmpgt((vu32)m, 0);
}

/* bS of 4 block pairs that are neither intra nor at a skipped edge (mv_differ, coefficients -> 2) */
SI vu32 bs_pairs(vs16 pm0, vs16 pm1, vs16 qm0, vs16 qm1, vu32 a0, vu32 a1, vu32 b0, vu32 b1, vu32 nz)
{
	const vu32 none = spu_splats(0xFFFFu);
	vu32 n0 = spu_cmpeq(a0, none), n1 = spu_cmpeq(a1, none);
	vu32 v = spu_or(spu_nand(spu_cmpeq(a0, b0), spu_cmpeq(a1, b1)),
	                spu_or(spu_andc(mvd_w(pm0, qm0), n0), spu_andc(mvd_w(pm1, qm1), n1)));
	vu32 r = spu_or(spu_nand(spu_cmpeq(a0, b1), spu_cmpeq(a1, b0)),
	                spu_or(spu_andc(mvd_w(pm0, qm1), n0), spu_andc(mvd_w(pm1, qm0), n1)));

	return spu_sel(spu_and(spu_and(v, r), spu_splats(1u)), spu_splats(2u), nz);
}

SI vu8 pack_edges(vu32 e0, vu32 e1, vu32 e2, vu32 e3)
{
	return spu_shuffle(spu_shuffle((vu8)e0, (vu8)e1, PACKB), spu_shuffle((vu8)e2, (vu8)e3, PACKB), FIRST8);
}

static void simd_compute_bs(rctx *c, recon_dbk *d)
{
	const mbinfo *q = MBI(c, c->addr);
	const mbinfo *pl = c->availL ? MBI(c, c->addr - 1) : q, *pt = c->availT ? MBI(c, c->addr - c->p->mb_w) : q;
	const vs16 *qm0 = (const vs16 *)q->mv[0], *qm1 = (const vs16 *)q->mv[1];
	const vu8 *qr0 = (const vu8 *)q->refid[0], *qr1 = (const vu8 *)q->refid[1];
	const int t8 = (q->kind & MK_T8) != 0;
	vu32 ed[4];
	int e;

	d->qp = q->qp;
	d->qp_left = c->availL ? pl->qp : 0;
	d->qp_top = c->availT ? pt->qp : 0;
	if (q->kind & MK_INTRA) {               /* internal edges 3, macroblock edges 4 where there is a neighbour */
		static const vu8 T8EDGES = { 0, 0, 0, 0, 255, 255, 255, 255, 0, 0, 0, 0, 255, 255, 255, 255 };
		vu8 in = spu_splats((unsigned char)3);

		if (t8)                             /* no edges inside the 8x8 transform blocks */
			in = spu_andc(in, T8EDGES);
		*(vu8 *)d->bs[0] = spu_sel(in, spu_splats((unsigned char)(c->availL ? 4 : 0)), FIRST4);
		*(vu8 *)d->bs[1] = spu_sel(in, spu_splats((unsigned char)(c->availT ? 4 : 0)), FIRST4);
		return;
	}

	/* horizontal edges: edge e between block rows e - 1 and e (row 3 of the macroblock above for e 0) */
	_Pragma("GCC unroll 4")
	for (e = 0; e < 4; e++) {
		const mbinfo *p = e ? q : pt;
		int pr = e ? e - 1 : 3;
		const vu8 *pr0 = (const vu8 *)p->refid[0], *pr1 = (const vu8 *)p->refid[1];
		vu32 nz = spu_or(bits_w((unsigned)q->nz >> (4 * e)), bits_w((unsigned)p->nz >> (4 * pr)));

		ed[e] = bs_pairs(((const vs16 *)p->mv[0])[pr], ((const vs16 *)p->mv[1])[pr], qm0[e], qm1[e],
		                 (vu32)spu_shuffle(pr0[pr >> 1], pr0[pr >> 1], REFW[pr & 1]),
		                 (vu32)spu_shuffle(pr1[pr >> 1], pr1[pr >> 1], REFW[pr & 1]),
		                 (vu32)spu_shuffle(qr0[e >> 1], qr0[e >> 1], REFW[e & 1]),
		                 (vu32)spu_shuffle(qr1[e >> 1], qr1[e >> 1], REFW[e & 1]), nz);
	}
	if (!c->availT)
		ed[0] = spu_splats(0u);
	else if (pt->kind & MK_INTRA)
		ed[0] = spu_splats(4u);
	if (t8)
		ed[1] = ed[3] = spu_splats(0u);
	*(vu8 *)d->bs[1] = pack_edges(ed[0], ed[1], ed[2], ed[3]);

	/* vertical edges: edge e between block columns e - 1 and e (column 3 of the left macroblock for e 0) */
	{
		vs32 t0[4], t1[4];
		vs16 lm0, lm1;
		const vs16 *l0 = (const vs16 *)pl->mv[0], *l1 = (const vs16 *)pl->mv[1];
		const vu8 *lr0 = (const vu8 *)pl->refid[0], *lr1 = (const vu8 *)pl->refid[1];

		transpose4w((vs32)qm0[0], (vs32)qm0[1], (vs32)qm0[2], (vs32)qm0[3], &t0[0], &t0[1], &t0[2], &t0[3]);
		transpose4w((vs32)qm1[0], (vs32)qm1[1], (vs32)qm1[2], (vs32)qm1[3], &t1[0], &t1[1], &t1[2], &t1[3]);
		lm0 = (vs16)spu_shuffle(spu_shuffle((vu8)l0[0], (vu8)l0[1], WORD3), spu_shuffle((vu8)l0[2], (vu8)l0[3], WORD3), FIRST8);
		lm1 = (vs16)spu_shuffle(spu_shuffle((vu8)l1[0], (vu8)l1[1], WORD3), spu_shuffle((vu8)l1[2], (vu8)l1[3], WORD3), FIRST8);
		_Pragma("GCC unroll 4")
		for (e = 0; e < 4; e++) {
			vu32 a0, a1, nzp;
			vs16 pm0, pm1;

			if (e == 0) {
				pm0 = lm0;
				pm1 = lm1;
				a0 = (vu32)spu_shuffle(lr0[0], lr0[1], REFC[3]);
				a1 = (vu32)spu_shuffle(lr1[0], lr1[1], REFC[3]);
				nzp = bits_w(col_bits(pl->nz, 3));
			} else {
				pm0 = (vs16)t0[e - 1];
				pm1 = (vs16)t1[e - 1];
				a0 = (vu32)spu_shuffle(qr0[0], qr0[1], REFC[e - 1]);
				a1 = (vu32)spu_shuffle(qr1[0], qr1[1], REFC[e - 1]);
				nzp = bits_w(col_bits(q->nz, e - 1));
			}
			ed[e] = bs_pairs(pm0, pm1, (vs16)t0[e], (vs16)t1[e], a0, a1, (vu32)spu_shuffle(qr0[0], qr0[1], REFC[e]),
			                 (vu32)spu_shuffle(qr1[0], qr1[1], REFC[e]), spu_or(nzp, bits_w(col_bits(q->nz, e))));
		}
	}
	if (!c->availL)
		ed[0] = spu_splats(0u);
	else if (pl->kind & MK_INTRA)
		ed[0] = spu_splats(4u);
	if (t8)
		ed[1] = ed[3] = spu_splats(0u);
	*(vu8 *)d->bs[0] = pack_edges(ed[0], ed[1], ed[2], ed[3]);
}

/* the motion field of the 8x8 corners (blocks 0, 3, 12, 15) for the next B picture's direct modes */
static void simd_store_col(rctx *c, recon_col *dst)
{
	static const vu8 PICK[4][3] = {
		/* mv[0] and mv[1] of the corner (word 0 or 3 of its row); ref bytes; refid halfwords */
		{ { 0, 1, 2, 3, 16, 17, 18, 19 }, { 0, 16 }, { 0, 1, 16, 17 } },
		{ { 12, 13, 14, 15, 28, 29, 30, 31 }, { 3, 19 }, { 6, 7, 22, 23 } },
		{ { 0, 1, 2, 3, 16, 17, 18, 19 }, { 12, 28 }, { 8, 9, 24, 25 } },
		{ { 12, 13, 14, 15, 28, 29, 30, 31 }, { 15, 31 }, { 14, 15, 30, 31 } },
	};
	static const vu8 JOIN1 = { 0, 1, 2, 3, 4, 5, 6, 7, 16, 17, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80 };
	static const vu8 JOIN2 = { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 16, 17, 18, 19, 0x80, 0x80 };
	const mbinfo *m = MBI(c, c->addr);
	const vu8 *mv0 = (const vu8 *)m->mv[0], *mv1 = (const vu8 *)m->mv[1];
	const vu8 ref0 = *(const vu8 *)m->ref[0], ref1 = *(const vu8 *)m->ref[1];
	const vu8 *id0 = (const vu8 *)m->refid[0], *id1 = (const vu8 *)m->refid[1];
	int b8;

	_Pragma("GCC unroll 4")
	for (b8 = 0; b8 < 4; b8++) {
		int row = b8 < 2 ? 0 : 3, half = b8 < 2 ? 0 : 1;
		vu8 a = spu_shuffle(mv0[row], mv1[row], PICK[b8][0]);
		vu8 r = spu_shuffle(ref0, ref1, PICK[b8][1]);
		vu8 id = spu_shuffle(id0[half], id1[half], PICK[b8][2]);

		((vu8 *)dst)[b8] = spu_shuffle(spu_shuffle(a, r, JOIN1), id, JOIN2);
	}
}

#endif
