/* TEE HEVC - boundary filtering strength of the luma edges of one CTB (8.7.2.2 - 8.7.2.4), entropy side.
 *
 * The spec derives, per coding unit, the array edgeFlags (8.7.2.2 transform block edges, 8.7.2.3 prediction block
 * edges, both limited by filterEdgeFlag of 8.7.2) and then bS on the 8x8 luma grid (8.7.2.4). The parser has already
 * folded the block structure into the per-4x4 flags of hevc_picmaps (HEVC_F4_TU_L / TU_T: the block's left / top edge
 * is a transform block edge, HEVC_F4_PU_L / PU_T: a prediction or coding block edge), so here every 4-sample segment
 * of the grid looks only at the two 4x4 blocks that hold p0 and q0:
 *   edgeFlags   TU or PU flag of the q-side block, cleared at the picture edge, at the left / top edge of a slice
 *               whose slice_loop_filter_across_slices_enabled_flag is 0 (the q side's slice: the edge is the left /
 *               upper boundary of that slice), and everywhere in a CTB whose slice has
 *               slice_deblocking_filter_disabled_flag 1 (the CU is not processed, its left / top edges included)
 *   bS          8.7.2.4: 2 intra, 1 transform block edge with coefficients on a side, 1 by the motion rules, else 0
 * One CTB belongs to one slice segment, so the slice rules are rules of the CTB's left and top edge only.
 *
 * Integer arithmetic, no allocation. The maps are read through hevc_nb.h only: the picture maps given as `maps`
 * (the Mac model), or the SPU program's window (HEVC_NB_WINDOW: `maps` is not used, the CTB is the window's current
 * one; the p side of the CTB's left / top edge is the window's left column / row above). */
#include "hevc_bs.h"

#include <string.h>

#include "hevc_nb.h"
#include "hevc_rec.h"

/* |a - b| >= 4 in either component (quarter luma samples), 8.7.2.4 */
static inline int mv_far(const int16_t a[2], const int16_t b[2])
{
	const int dx = a[0] - b[0], dy = a[1] - b[1];

	return dx >= 4 || dx <= -4 || dy >= 4 || dy <= -4;
}

#ifndef HEVC_NB_WINDOW
/* ---- the picture maps (the Mac model): segment by segment ------------------------------------------------------ */
/* 8.7.2.4, the motion conditions (neither side intra, no coefficient rule applied): the luma prediction blocks
   containing p0 and q0. Reference pictures are compared as pictures (DPB slots), not as list / index pairs (NOTE 1:
   "without regard to whether a prediction is formed using an index into reference picture list 0 or 1"). */
static int bs_motion(const hevc_mvf *p, const hevc_mvf *q)
{
	const int np = (p->pred & 1) + ((p->pred >> 1) & 1);   /* number of motion vectors (NOTE 2) */
	const int nq = (q->pred & 1) + ((q->pred >> 1) & 1);

	if (np != nq)
		return 1;                                        /* different number of motion vectors */
	if (np == 1) {
		const int lp = (p->pred & 1) ? 0 : 1, lq = (q->pred & 1) ? 0 : 1;

		if (p->ref_slot[lp] != q->ref_slot[lq])
			return 1;                                    /* different reference pictures */
		return mv_far(p->mv[lp], q->mv[lq]);             /* one motion vector on each side */
	}
	if (np == 2) {
		const int p0 = p->ref_slot[0], p1 = p->ref_slot[1], q0 = q->ref_slot[0], q1 = q->ref_slot[1];

		if (p0 != p1) {
			/* two different reference pictures for p0: q0 must use the same two, in either list order */
			if (p0 == q0 && p1 == q1)
				return mv_far(p->mv[0], q->mv[0]) || mv_far(p->mv[1], q->mv[1]);
			if (p0 == q1 && p1 == q0)
				return mv_far(p->mv[0], q->mv[1]) || mv_far(p->mv[1], q->mv[0]);
			return 1;
		}
		/* both vectors of p0 point into one picture: q0 must use that picture twice as well */
		if (q0 != q1 || q0 != p0)
			return 1;
		return (mv_far(p->mv[0], q->mv[0]) || mv_far(p->mv[1], q->mv[1])) &&
		       (mv_far(p->mv[0], q->mv[1]) || mv_far(p->mv[1], q->mv[0]));
	}
	return 0;                                            /* no motion on either side (not an inter block) */
}

/* 8.7.2.4 for one segment: (xq, yq), (xp, yp) = luma positions in the 4x4 blocks of q0 and p0; tu / pu = the
   q-side flags of this direction (inline: most segments are no edge, one load and a test) */
static inline int bs_segment(const hevc_nb *nb, int xq, int yq, int xp, int yp, unsigned tu, unsigned pu)
{
	const unsigned fq = hevc_nb_f4(nb, xq, yq), fp = hevc_nb_f4(nb, xp, yp);

	if (!(fq & (tu | pu)))
		return 0;                                        /* edgeFlags 0: neither transform nor prediction edge */
	if ((fq | fp) & HEVC_F4_INTRA)
		return 2;
	/* "the block edge is also a transform block edge and p0 or q0 is in a luma transform block with non-zero
	   coefficients". Two blocks whose transform blocks differ in having coefficients cannot be one transform
	   block, so such an edge is a transform block edge even when the q side carries only the coding block flag
	   (a CU without transform tree next to a coded one); with complete TU flags this adds nothing. */
	if ((fq & tu) && ((fq | fp) & HEVC_F4_CBF))
		return 1;
	if ((fq ^ fp) & HEVC_F4_CBF)
		return 1;
	return bs_motion(hevc_nb_mvf(nb, xp, yp), hevc_nb_mvf(nb, xq, yq));
}

static inline void put2(uint8_t *bs, int n, int v)
{
	bs[n >> 2] |= (uint8_t)(v << (6 - 2 * (n & 3)));
}

#else /* HEVC_NB_WINDOW */
/* ---- the SPU program's BS: 16 segments of an edge at a time ---------------------------------------------------------
   The window's f4 map holds the CTB's rows (with the row above and the left column): a horizontal edge row is one
   quadword of q-side flags and the quadword of the row above it; for the vertical edges the rows are transposed
   first (16 x 16 bytes, columns -1 .. 14), so that an edge column is a quadword as well. Per edge one vector pass
   gives the BS of all its segments (2 intra, 1 transform edge with coefficients or coefficients on one side only,
   else the motion rule); only the segments the motion rule decides go one by one. Then the 2-bit values are packed
   as hevc_rec.h orders them. The same values as the scalar code below (the Mac model's). */
#define BSW_INLINE static inline __attribute__((always_inline))

/* bs_motion inline (a call costs more than most of its tests) */
BSW_INLINE int bsw_motion(const hevc_mvf *p, const hevc_mvf *q)
{
	const int np = (p->pred & 1) + ((p->pred >> 1) & 1);
	const int nq = (q->pred & 1) + ((q->pred >> 1) & 1);

	if (np != nq)
		return 1;
	if (np == 1) {
		const int lp = (p->pred & 1) ? 0 : 1, lq = (q->pred & 1) ? 0 : 1;

		if (p->ref_slot[lp] != q->ref_slot[lq])
			return 1;
		return mv_far(p->mv[lp], q->mv[lq]);
	}
	if (np == 2) {
		const int p0 = p->ref_slot[0], p1 = p->ref_slot[1], q0 = q->ref_slot[0], q1 = q->ref_slot[1];

		if (p0 != p1) {
			if (p0 == q0 && p1 == q1)
				return mv_far(p->mv[0], q->mv[0]) || mv_far(p->mv[1], q->mv[1]);
			if (p0 == q1 && p1 == q0)
				return mv_far(p->mv[0], q->mv[1]) || mv_far(p->mv[1], q->mv[0]);
			return 1;
		}
		if (q0 != q1 || q0 != p0)
			return 1;
		return (mv_far(p->mv[0], q->mv[0]) || mv_far(p->mv[1], q->mv[1])) &&
		       (mv_far(p->mv[0], q->mv[1]) || mv_far(p->mv[1], q->mv[0]));
	}
	return 0;
}

/* one edge: q / p the f4 flags of the 16 segments' q and p blocks, tu / pu this direction's edge flags, lanes the
   segments inside the picture. The BS values (0 .. 2) of the segments the flags decide, and in *need (bit 15 - i for
   segment i) those left to the motion rule. */
BSW_INLINE spe_u8 bsw_edge(spe_u8 q, spe_u8 p, unsigned tu, unsigned pu, spe_u8 lanes, uint32_t *need)
{
	const spe_u8 z = spe_splat8(0), one = spe_splat8(1);
	const spe_u8 edge = spe_cgt8u(q & spe_splat8(tu | pu), z) & lanes;       /* edgeFlags */
	const spe_u8 intra = spe_cgt8u((q | p) & spe_splat8(HEVC_F4_INTRA), z);
	const spe_u8 tub = q & spe_splat8(tu);
	/* a transform block edge with coefficients on a side, or coefficients on one side only (see bs_segment) */
	const spe_u8 coef = spe_cgt8u((spe_cgt8u(tub, z) & (q | p) & spe_splat8(HEVC_F4_CBF)) |
	                              ((q ^ p) & spe_splat8(HEVC_F4_CBF)), z);

	*need = spe_gather8(edge & ~intra & ~coef);
	return spe_sel8(coef & one, spe_splat8(2), intra) & edge;
}

/* the 2-bit values of segments 0 .. 15 packed, first value in bits 7..6 of the first byte: in the word's bytes 0..3 */
BSW_INLINE spe_u8 bsw_pack(spe_u8 v)
{
	const spe_u32 w = spe_u32_of8(v);
	const spe_u8 b = spe_u8_of32((w >> 18) | (w >> 12) | (w >> 6) | w);   /* byte 3 of every word: its 4 values */

	return spe_shuf(b, b, (spe_u8){ 3, 7, 11, 15, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80 });
}

/* in[r] byte c to out[c] byte r: four rounds of interleaving rows i and i + 8 */
BSW_INLINE void bsw_transpose(spe_u8 *v)
{
	const spe_u8 hi = { 0x00, 0x10, 0x01, 0x11, 0x02, 0x12, 0x03, 0x13, 0x04, 0x14, 0x05, 0x15, 0x06, 0x16, 0x07, 0x17 };
	const spe_u8 lo = { 0x08, 0x18, 0x09, 0x19, 0x0A, 0x1A, 0x0B, 0x1B, 0x0C, 0x1C, 0x0D, 0x1D, 0x0E, 0x1E, 0x0F, 0x1F };

	for (int k = 0; k < 4; k++) {
		spe_u8 t[16];

		for (int i = 0; i < 8; i++) {
			t[2 * i] = spe_shuf(v[i], v[i + 8], hi);
			t[2 * i + 1] = spe_shuf(v[i], v[i + 8], lo);
		}
		for (int i = 0; i < 16; i++)
			v[i] = t[i];
	}
}

/* the motion rule for the segments in need: bit 15 - i set when segment i has BS 1. Along an edge the blocks on both
   sides are mostly those of the segment before (prediction blocks of 8 samples and more): their quadwords equal, the
   answer is the same. */
BSW_INLINE uint32_t bsw_motion_bits(uint32_t need, const hevc_mvf *p0, const hevc_mvf *q0, int step)
{
	uint32_t r = 0, last = 0;
	spe_u32 lp = spe_splat32(0), lq = spe_splat32(0);
	int have = 0;

	while (need) {
		const int i = __builtin_clz(need) - 16;
		const hevc_mvf *p = p0 + i * step, *q = q0 + i * step;
		const spe_u32 pv = hevc_nbw_mvq(p), qv = hevc_nbw_mvq(q);

		need &= ~(0x8000u >> i);
		if (!have || spe_gather8(spe_ceq8(spe_u8_of32(pv), spe_u8_of32(lp)) & spe_ceq8(spe_u8_of32(qv), spe_u8_of32(lq))) != 0xFFFFu) {
			last = (uint32_t)bsw_motion(p, q);
			lp = pv;
			lq = qv;
			have = 1;
		}
		r |= (0x8000u >> i) & (0u - last);
	}
	return r;
}

/* the window's CTB: bs (quadword aligned) gets hevc_rec_bs_bytes(log2_ctb) bytes */
static void bsw_ctb(uint8_t *bs)
{
	const hevc_nb *const nb = &hevc_nbw;
	const int n = nb->n, nh = n >> 1, w = n >> 2;          /* 4x4 blocks per side, edges per direction, bytes each */
	const int xc = nb->x_ctb, yc = nb->y_ctb;
	const int nc = ((xc + (n << 2) < nb->pic_w ? xc + (n << 2) : nb->pic_w) - xc) >> 2;   /* columns in the picture */
	const int nr = ((yc + (n << 2) < nb->pic_h ? yc + (n << 2) : nb->pic_h) - yc) >> 2;   /* rows */
	const spe_u8 cols = spe_bytes(0, nc), rows = spe_bytes(0, nr);
	spe_u8 out[4] = { spe_splat8(0), spe_splat8(0), spe_splat8(0), spe_splat8(0) };
	spe_u8 t[16];

	if (!nb->se->deblocking_disabled) {
		const int left_ok = xc > 0 && hevc_nb_lf_cross(nb, nb->ctb_addr - 1);
		const int top_ok = yc > 0 && hevc_nb_lf_cross(nb, nb->ctb_addr - nb->pic_w_ctb);
		const spe_u8 cut = { 0x0F, 0x10, 0x11, 0x12, 0x13, 0x14, 0x15, 0x16, 0x17, 0x18, 0x19, 0x1A, 0x1B, 0x1C, 0x1D, 0x1E };

		/* vertical edges: the rows' columns -1 .. 14 transposed, edge e between columns 2e - 1 and 2e */
		for (int r = 0; r < 16; r++)
			t[r] = spe_shuf(HEVC_NBW_Q(nb->f4, r + 1, 0), HEVC_NBW_Q(nb->f4, r + 1, 1), cut);
		bsw_transpose(t);
		for (int e = left_ok ? 0 : 1; e < nh && 2 * e < nc; e++) {
			uint32_t need;
			spe_u8 v = bsw_edge(t[2 * e + 1], t[2 * e], HEVC_F4_TU_L, HEVC_F4_PU_L, rows, &need);

			if (need) {
				const hevc_mvf *q = &nb->mvf[HEVC_NBW_MS + 1 + 2 * e];   /* row 0, column 2e */

				v |= spe_maskb(bsw_motion_bits(need, q - 1, q, HEVC_NBW_MS)) & spe_splat8(1);
			}
			{
				const int off = e * w;

				out[off >> 4] = spe_sel8(out[off >> 4], spe_rotq(bsw_pack(v), (16 - (off & 15)) & 15),
				                         spe_bytes(off & 15, w));
			}
		}
		/* horizontal edges: edge e between rows 2e - 1 and 2e */
		for (int e = top_ok ? 0 : 1; e < nh && 2 * e < nr; e++) {
			uint32_t need;
			spe_u8 v = bsw_edge(HEVC_NBW_Q(nb->f4, 2 * e + 1, 1), HEVC_NBW_Q(nb->f4, 2 * e, 1), HEVC_F4_TU_T,
			                    HEVC_F4_PU_T, cols, &need);

			if (need) {
				const hevc_mvf *q = &nb->mvf[(2 * e + 1) * HEVC_NBW_MS + 1];   /* row 2e, column 0 */

				v |= spe_maskb(bsw_motion_bits(need, q - HEVC_NBW_MS, q, 1)) & spe_splat8(1);
			}
			{
				const int off = (nh + e) * w;

				out[off >> 4] = spe_sel8(out[off >> 4], spe_rotq(bsw_pack(v), (16 - (off & 15)) & 15),
				                         spe_bytes(off & 15, w));
			}
		}
	}
	for (int k = 0; k < (w * n + 15) >> 4; k++)
		((spe_u8 *)(void *)bs)[k] = out[k];
}

void hevc_bs_ctb(const hevc_sps *sps, const hevc_pps *pps, const hevc_picmaps *maps, int ctb_addr_rs, uint8_t *bs)
{
	/* the window's CTB (sps, pps, maps, ctb_addr_rs unused); bs quadword aligned */
	(void)sps;
	(void)pps;
	(void)maps;
	(void)ctb_addr_rs;
	bsw_ctb(bs);
}
#endif /* HEVC_NB_WINDOW */

#ifndef HEVC_NB_WINDOW
void hevc_bs_ctb(const hevc_sps *sps, const hevc_pps *pps, const hevc_picmaps *maps, int ctb_addr_rs, uint8_t *bs)
{
	hevc_nb nbp;
	const hevc_nb *const nb = &nbp;
	const int log2 = sps->log2_ctb, size = 1 << log2, pic_w = sps->pic_w, pic_h = sps->pic_h, w_ctb = sps->pic_w_ctb;
	const hevc_slice_ent *se;
	const int nseg = size >> 2;                          /* 4-sample segments along one edge of the CTB */
	const int xc = (ctb_addr_rs % w_ctb) << log2, yc = (ctb_addr_rs / w_ctb) << log2;
	const int xe = xc + size < pic_w ? xc + size : pic_w;   /* end of the CTB inside the picture */
	const int ye = yc + size < pic_h ? yc + size : pic_h;
	int left_ok, top_ok;

	(void)pps;                                           /* no tiles in version 1: loop_filter_across_tiles unused */
	memset(bs, 0, hevc_rec_bs_bytes(log2));
	{
		const int si = maps->ctb_slice[ctb_addr_rs];

		if (si < 0)
			return;
		se = &maps->slices[si];
		memset(&nbp, 0, sizeof(nbp));
		nbp.pic_w = pic_w;
		nbp.pic_h = pic_h;
		nbp.log2_ctb = log2;
		nbp.pic_w_ctb = w_ctb;
		nbp.w4 = maps->w4;
		nbp.maps = (hevc_picmaps *)(uintptr_t)maps;      /* (read only here) */
		nbp.se = se;
		nbp.ctb_addr = ctb_addr_rs;
		nbp.x_ctb = xc;
		nbp.y_ctb = yc;
	}
	if (se->deblocking_disabled)
		return;                                          /* 8.7.2: CUs of this slice are not deblocked at all */
	/* filterEdgeFlag of the CUs on the CTB's left / top edge (8.7.2): 0 at the picture edge and at the left / upper
	   boundary of a slice with slice_loop_filter_across_slices_enabled_flag 0 (no tiles in version 1) */
	left_ok = xc > 0 && hevc_nb_lf_cross(nb, ctb_addr_rs - 1);
	top_ok = yc > 0 && hevc_nb_lf_cross(nb, ctb_addr_rs - w_ctb);

	/* vertical edges: for each edge column x = 0, 8, .. its segments of 4 rows from the top */
	for (int e = 0; e < size >> 3; e++) {
		const int x = xc + (e << 3);

		if (x >= xe || (e == 0 && !left_ok))
			continue;
		for (int s = 0; s < nseg; s++) {
			const int y = yc + (s << 2);

			if (y >= ye)
				break;
			put2(bs, e * nseg + s, bs_segment(nb, x, y, x - 4, y, HEVC_F4_TU_L, HEVC_F4_PU_L));
		}
	}
	/* horizontal edges: for each edge row y = 0, 8, .. its segments of 4 columns from the left */
	for (int e = 0; e < size >> 3; e++) {
		const int y = yc + (e << 3);
		const int base = ((size >> 3) + e) * nseg;

		if (y >= ye || (e == 0 && !top_ok))
			continue;
		for (int s = 0; s < nseg; s++) {
			const int x = xc + (s << 2);

			if (x >= xe)
				break;
			put2(bs, base + s, bs_segment(nb, x, y, x, y - 4, HEVC_F4_TU_T, HEVC_F4_PU_T));
		}
	}
}
#endif
