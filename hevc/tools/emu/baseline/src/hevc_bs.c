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

#ifdef HEVC_SPU
#define BS_INLINE static inline __attribute__((always_inline))
#define BS_NOINLINE static __attribute__((noinline))
#else
#define BS_INLINE static inline
#define BS_NOINLINE static
#endif

/* 8.7.2.4, the motion conditions (neither side intra, no coefficient rule applied): the luma prediction blocks
   containing p0 and q0. Reference pictures are compared as pictures (DPB slots), not as list / index pairs (NOTE 1:
   "without regard to whether a prediction is formed using an index into reference picture list 0 or 1"). */
BS_NOINLINE int bs_motion(const hevc_mvf *p, const hevc_mvf *q)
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
BS_INLINE int bs_segment(const hevc_nb *nb, int xq, int yq, int xp, int yp, unsigned tu, unsigned pu)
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

void hevc_bs_ctb(const hevc_sps *sps, const hevc_pps *pps, const hevc_picmaps *maps, int ctb_addr_rs, uint8_t *bs)
{
#ifdef HEVC_NB_WINDOW
	const hevc_nb *const nb = &hevc_nbw;
	const int log2 = nb->log2_ctb, size = 1 << log2, pic_w = nb->pic_w, pic_h = nb->pic_h, w_ctb = nb->pic_w_ctb;
	const hevc_slice_ent *const se = nb->se;
#else
	hevc_nb nbp;
	const hevc_nb *const nb = &nbp;
	const int log2 = sps->log2_ctb, size = 1 << log2, pic_w = sps->pic_w, pic_h = sps->pic_h, w_ctb = sps->pic_w_ctb;
	const hevc_slice_ent *se;
#endif
	const int nseg = size >> 2;                          /* 4-sample segments along one edge of the CTB */
#ifdef HEVC_NB_WINDOW
	const int xc = nb->x_ctb, yc = nb->y_ctb;            /* (the window's CTB: no division on the SPU) */
#else
	const int xc = (ctb_addr_rs % w_ctb) << log2, yc = (ctb_addr_rs / w_ctb) << log2;
#endif
	const int xe = xc + size < pic_w ? xc + size : pic_w;   /* end of the CTB inside the picture */
	const int ye = yc + size < pic_h ? yc + size : pic_h;
	int left_ok, top_ok;

	(void)pps;                                           /* no tiles in version 1: loop_filter_across_tiles unused */
	memset(bs, 0, hevc_rec_bs_bytes(log2));
#ifdef HEVC_NB_WINDOW
	(void)sps;
	(void)maps;
#else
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
#endif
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
