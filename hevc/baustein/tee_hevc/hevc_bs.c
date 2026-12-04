/* TEE HEVC building block - made by hevc/baustein/make_baustein.sh from hevc/common/hevc_bs.c; do not edit here: change the
   project's file and run the script again. */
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
/* ---- the SPU program's BS: the whole CTB in quadwords, a branch only where the motion rule has work ---------------
   1. Every segment gets a 2-bit code from the f4 flags of its q and p blocks: 5 bits of each byte lane (bsw_index)
      look it up in a table with shufb (BSW_CODE: 0 no edge, 2 intra, 1 coefficients, 3 the motion rule decides). A
      transform block edge inside one prediction block without coefficients is 0 at once: a q block without this
      direction's HEVC_F4_PU_* flag lies in its p neighbour's prediction block, whose 4x4 blocks hold its motion, and
      the rule finds equal motion 0.
   2. The codes go into hevc_rec.h's map of CTB 64 (one word per edge; CTB 32 / 16 at the end, bsw_out): the vertical
      edges from the f4 rows as they are (the p side by one shufb per row: columns -1 .. 14), two rows in the even and
      odd lanes of a quadword; the codes of four rows (the first two from a table shifted by 4) pack into the map's
      bytes with one halfword shift (bsw_pack) and four shufb put every edge's bytes in place. The horizontal edges
      pack four columns the same way. Segments outside the picture have q blocks with no flags (code 0).
   3. Code 3 (bsw_motion_pass, only when there is one): along an edge the blocks of both sides stay those of the
      segment before as long as neither side has a prediction block edge across the edge (HEVC_F4_PU_T for a vertical
      edge, PU_L for a horizontal one; the same map of these "starts"), so the rule (bsw_rule: one quadword pass for a
      pair of blocks, no branch) runs once for each run of code 3 segments, for its last segment, and a carry spreads
      the value up through the run.
   The values of the Mac model's segment by segment code above. */
#define BSW_INLINE static inline __attribute__((always_inline))

#ifdef __SPU__
/* the register shifted right / left by n = 1 .. 7 bits, zeros in (rotqmbii, shlqbii) */
BSW_INLINE spe_u8 bsw_shrb(spe_u8 v, int n) { return spu_rlmaskqw(v, -n); }
BSW_INLINE spe_u8 bsw_shlb(spe_u8 v, int n) { return spu_slqw(v, n); }
/* signed halfwords a > b (cgth) */
BSW_INLINE spe_u16 bsw_cgt16s(spe_u16 a, spe_u16 b) { return (spe_u16)spu_cmpgt((vec_short8)a, (vec_short8)b); }
/* the low bit of every word: bit 3 - i for word i (gb) */
BSW_INLINE uint32_t bsw_gather32(spe_u32 v) { return spu_extract(spu_gather(v), 0); }
/* a motion entry: the register's bytes */
BSW_INLINE spe_u8 bsw_mv8(const hevc_mvf *m) { return *(const spe_u8 *)(const void *)m; }
/* x rotated left by n & 31 bits (rot) */
BSW_INLINE uint32_t bsw_rotl(uint32_t x, uint32_t n) { return spu_extract(spu_rl(spu_promote(x, 0), (int)n), 0); }
#else
static inline spe_u8 bsw_shrb(spe_u8 v, int n)
{
	spe_u8 r;

	for (int i = 0; i < 16; i++)                     /* (byte 0 the register's most significant) */
		r[i] = (unsigned char)((v[i] >> n) | (i > 0 ? v[i - 1] << (8 - n) : 0));
	return r;
}

static inline spe_u8 bsw_shlb(spe_u8 v, int n)
{
	spe_u8 r;

	for (int i = 0; i < 16; i++)
		r[i] = (unsigned char)((v[i] << n) | (i < 15 ? v[i + 1] >> (8 - n) : 0));
	return r;
}

static inline spe_u16 bsw_cgt16s(spe_u16 a, spe_u16 b)
{
	spe_u16 r;

	for (int i = 0; i < 8; i++)
		r[i] = (int16_t)a[i] > (int16_t)b[i] ? 0xFFFF : 0;
	return r;
}

static inline uint32_t bsw_gather32(spe_u32 v)
{
	uint32_t m = 0;

	for (int i = 0; i < 4; i++)
		m = m << 1 | (v[i] & 1);
	return m;
}

static inline uint32_t bsw_rotl(uint32_t x, uint32_t n)
{
	return n & 31 ? x << (n & 31) | x >> (32 - (n & 31)) : x;
}

static inline spe_u8 bsw_mv8(const hevc_mvf *m)
{
	spe_u8 r;

	for (int l = 0; l < 2; l++)
		for (int c = 0; c < 2; c++) {
			r[4 * l + 2 * c] = (unsigned char)((uint16_t)m->mv[l][c] >> 8);   /* (big-endian) */
			r[4 * l + 2 * c + 1] = (unsigned char)(uint16_t)m->mv[l][c];
		}
	r[8] = (unsigned char)m->ref_idx[0];
	r[9] = (unsigned char)m->ref_idx[1];
	r[10] = (unsigned char)m->ref_slot[0];
	r[11] = (unsigned char)m->ref_slot[1];
	r[12] = m->pred;
	r[13] = m->pad[0];
	r[14] = m->pad[1];
	r[15] = m->pad[2];
	return r;
}
#endif
/* the words shifted (the bits that cross a byte are never the ones used) */
BSW_INLINE spe_u8 bsw_shrw(spe_u8 v, int n) { return spe_u8_of32(spe_u32_of8(v) >> n); }

/* the code of index i: bit 0 intra on a side, 1 coefficients on a side, 2 the q block's transform edge flag, 3
   coefficients on one side only, 4 its prediction edge flag (bs_segment's order of the rules) */
#define BSW_CODE(i) (!((((i) >> 2) | ((i) >> 4)) & 1) ? 0 : ((i) & 1) ? 2 : \
                     ((((i) >> 3) | ((i) >> 2 & (i) >> 1)) & 1) ? 1 : ((i) >> 4 & 1) ? 3 : 0)
#define BSW_CODE4(i) (BSW_CODE(i) << 4)
#define BSW_TAB(m, b) ((spe_u8){ m((b) + 0), m((b) + 1), m((b) + 2), m((b) + 3), m((b) + 4), m((b) + 5), \
                                  m((b) + 6), m((b) + 7), m((b) + 8), m((b) + 9), m((b) + 10), m((b) + 11), \
                                  m((b) + 12), m((b) + 13), m((b) + 14), m((b) + 15) })
#define BSW_TL   BSW_TAB(BSW_CODE, 0)          /* (index 0 .. 15) */
#define BSW_TH   BSW_TAB(BSW_CODE, 16)         /* (16 .. 31) */
#define BSW_T4L  BSW_TAB(BSW_CODE4, 0)
#define BSW_T4H  BSW_TAB(BSW_CODE4, 16)

/* the 5-bit index of every lane from the f4 flags of its q and p blocks; k = 2 for a vertical edge (TU_L, PU_L), 3
   for a horizontal one (TU_T, PU_T) */
BSW_INLINE spe_u8 bsw_index(spe_u8 q, spe_u8 p, int k)
{
	const spe_u8 a = spe_sel8(bsw_shrw(q | p, 1), bsw_shrb(q, k), spe_splat8(0x14));   /* (one shift each pipe) */

	return spe_sel8(a, bsw_shlb(q ^ p, 1), spe_splat8(0x08)) & spe_splat8(0x1F);
}

/* two quadwords of lane pairs, the first's values shifted by 4: in the low byte of every halfword the first's two
   values and the second's, the first value in bits 7..6 */
BSW_INLINE spe_u8 bsw_pack(spe_u8 a, spe_u8 b)
{
	const spe_u16 u = spe_u16_of8(a | b);

	return spe_u8_of16(u | u >> 6);
}

/* the motion rule (bs_motion) for the blocks p and q, from their entries' register bytes: its value (1 or 0) in bit
   31 - i of the result, the other bits 0 (m: that bit, or 0 for no result). The four pairs of one vector of each side
   (lists 0/0, 1/1, 0/1, 1/0) as the words of one quadword - the same reference picture and both components less than
   4 apart (exact: the 17-bit difference) - and then by the prediction flags the pairs that decide. */
BSW_INLINE uint32_t bsw_rule(spe_u8 p, spe_u8 q, uint32_t i, uint32_t m)
{
	const spe_u16 a = spe_u16_of8(spe_shuf(p, p, (spe_u8){ 0, 1, 2, 3, 4, 5, 6, 7, 0, 1, 2, 3, 4, 5, 6, 7 }));
	const spe_u16 b = spe_u16_of8(spe_shuf(q, q, (spe_u8){ 0, 1, 2, 3, 4, 5, 6, 7, 4, 5, 6, 7, 0, 1, 2, 3 }));
	const spe_u16 d = spe_sel16(b - a, a - b, bsw_cgt16s(a, b));   /* |a - b| (17 bits of difference, unsigned) */
	const spe_u32 near = spe_ceq32(spe_u32_of16(spe_cgt16u(d, spe_splat16(3))), spe_splat32(0));
	const spe_u8 rp = spe_shuf(p, p, (spe_u8){ 10, 10, 10, 10, 11, 11, 11, 11, 10, 10, 10, 10, 11, 11, 11, 11 });
	const spe_u8 rq = spe_shuf(q, q, (spe_u8){ 10, 10, 10, 10, 11, 11, 11, 11, 11, 11, 11, 11, 10, 10, 10, 10 });
	const spe_u32 same = spe_ceq32(spe_u32_of8(rp), spe_u32_of8(rq));   /* ref_slot */
	const uint32_t g = bsw_gather32(near & same);   /* bit 3: lists 0/0, 2: 1/1, 1: 0/1, 0: 1/0 */
	/* BS by (pred p, pred q): bit g of entry 4 * (pred p & 3) + (pred q & 3), its high byte in th, its low byte in
	   tl (two vectors each: 0/0 and 1/1 or 0/1 and 1/0; one each: that pair; none: 0; different numbers: 1) */
	const spe_u8 tl = { 0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x33, 0xFF, 0xFF, 0x55, 0x0F, 0xFF, 0xFF, 0xFF, 0xFF,
	                    0x77 };
	const spe_u8 th = { 0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0x00, 0x33, 0xFF, 0xFF, 0x55, 0x0F, 0xFF, 0xFF, 0xFF, 0xFF,
	                    0x07 };
	const spe_u8 pq = spe_shuf(p, q, (spe_u8){ 12, 28, 12, 28, 12, 28, 12, 28, 12, 28, 12, 28, 12, 28, 12, 28 }) &
	                  spe_splat8(3);                 /* pred: halfwords p << 8 | q */
	const spe_u8 x = pq | bsw_shrb(pq, 6);           /* low bytes: the entry */
	const spe_u8 i2 = spe_shuf(x, x, spe_splat8(1)) |
	                  (spe_u8){ 16, 0, 16, 0, 16, 0, 16, 0, 16, 0, 16, 0, 16, 0, 16, 0 };
	const uint32_t t = spe_word0(spe_u32_of8(spe_shuf(tl, th, i2)));   /* the entry in both halfwords */

	return bsw_rotl(t, 31 - i - g) & m;             /* bit g of the entry to bit 31 - i */
}

/* the patterns of the passes */
#define BSW_CUT  ((spe_u8){ 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30 })   /* columns -1 .. 14 */
#define BSW_EV   ((spe_u8){ 0, 16, 2, 18, 4, 20, 6, 22, 8, 24, 10, 26, 12, 28, 14, 30 })   /* even lanes of two rows */
#define BSW_HA   ((spe_u8){ 0, 1, 4, 5, 8, 9, 12, 13, 16, 17, 20, 21, 24, 25, 28, 29 })   /* lanes 4k, 4k + 1 of two */
#define BSW_HB   ((spe_u8){ 2, 3, 6, 7, 10, 11, 14, 15, 18, 19, 22, 23, 26, 27, 30, 31 })
#define BSW_ODD  ((spe_u8){ 1, 17, 3, 19, 5, 21, 7, 23, 9, 25, 11, 27, 13, 29, 15, 31 })
#define BSW_V0   ((spe_u8){ 0, 1, 16, 17, 2, 3, 18, 19, 4, 5, 20, 21, 6, 7, 22, 23 })
#define BSW_V1   ((spe_u8){ 8, 9, 24, 25, 10, 11, 26, 27, 12, 13, 28, 29, 14, 15, 30, 31 })
#define BSW_H    ((spe_u8){ 1, 3, 5, 7, 9, 11, 13, 15, 17, 19, 21, 23, 25, 27, 29, 31 })

/* the vertical edges' values of CTB rows 4k .. 4k + 3 (f = 0: the codes, 1: the starts of motion runs, PU_T on a
   side) in the low byte of halfword e (edge e) */
BSW_INLINE spe_u8 bsw_vrows(const hevc_nb *nb, int k, int f)
{
	const spe_u8 *const r = &HEVC_NBW_Q(nb->f4, 4 * k + 1, 0);   /* (window row 4k + 1: CTB row 4k) */
	const spe_u8 x0 = r[1], x1 = r[4], x2 = r[7], x3 = r[10];
	const spe_u8 p0 = spe_shuf(r[0], x0, BSW_CUT), p1 = spe_shuf(r[3], x1, BSW_CUT);
	const spe_u8 p2 = spe_shuf(r[6], x2, BSW_CUT), p3 = spe_shuf(r[9], x3, BSW_CUT);

	if (f) {
		const spe_u8 sa = spe_shuf(x0 | p0, x1 | p1, BSW_EV), sb = spe_shuf(x2 | p2, x3 | p3, BSW_EV);

		return bsw_pack(bsw_shrb(sa, 3) & spe_splat8(0x10), bsw_shrw(sb, 7) & spe_splat8(0x01));
	} else {
		const spe_u8 qa = spe_shuf(x0, x1, BSW_EV), pa = spe_shuf(p0, p1, BSW_EV);
		const spe_u8 qb = spe_shuf(x2, x3, BSW_EV), pb = spe_shuf(p2, p3, BSW_EV);

		return bsw_pack(spe_shuf(BSW_T4L, BSW_T4H, bsw_index(qa, pa, 2)),
		                spe_shuf(BSW_TL, BSW_TH, bsw_index(qb, pb, 2)));
	}
}

/* the horizontal edges 2j and 2j + 1: in the low byte of halfword m columns 4m .. 4m + 3 of edge 2j, of halfword 4 + m
   those of edge 2j + 1 (f: the starts, PU_L on a side) */
BSW_INLINE spe_u8 bsw_hrows(const hevc_nb *nb, int j, int f)
{
	const spe_u8 *const r = &HEVC_NBW_Q(nb->f4, 4 * j, 1);       /* (window row 4j: CTB row 4j - 1) */
	const spe_u8 p0 = r[0], q0 = r[3], p1 = r[6], q1 = r[9];

	if (f) {
		const spe_u8 s0 = q0 | p0, s1 = q1 | p1;

		return bsw_pack(bsw_shrb(spe_shuf(s0, s1, BSW_HA), 2) & spe_splat8(0x10),
		                bsw_shrw(spe_shuf(s0, s1, BSW_HB), 6) & spe_splat8(0x01));
	} else {
		const spe_u8 i0 = bsw_index(q0, p0, 3), i1 = bsw_index(q1, p1, 3);

		return bsw_pack(spe_shuf(BSW_T4L, BSW_T4H, spe_shuf(i0, i1, BSW_HA)),
		                spe_shuf(BSW_TL, BSW_TH, spe_shuf(i0, i1, BSW_HB)));
	}
}

/* the CTB's values (f: codes or starts) as hevc_rec.h orders the BS map of CTB 64: the vertical edges 0 .. 3 & k0,
   4 .. 7 & k1, the horizontal ones 0 .. 3 & k2, 4 .. 7 & k1 (each edge a word) */
BSW_INLINE void bsw_map(const hevc_nb *nb, int f, spe_u8 k0, spe_u8 k1, spe_u8 k2, spe_u8 *o)
{
	const spe_u8 y0 = bsw_vrows(nb, 0, f), y1 = bsw_vrows(nb, 1, f);
	const spe_u8 y2 = bsw_vrows(nb, 2, f), y3 = bsw_vrows(nb, 3, f);
	const spe_u8 s01 = spe_shuf(y0, y1, BSW_ODD), s23 = spe_shuf(y2, y3, BSW_ODD);
	const spe_u8 h01 = spe_shuf(bsw_hrows(nb, 0, f), bsw_hrows(nb, 1, f), BSW_H);
	const spe_u8 h23 = spe_shuf(bsw_hrows(nb, 2, f), bsw_hrows(nb, 3, f), BSW_H);

	/* (stores last: o may alias the window for the compiler) */
	o[0] = spe_shuf(s01, s23, BSW_V0) & k0;
	o[1] = spe_shuf(s01, s23, BSW_V1) & k1;
	o[2] = h01 & k2;
	o[3] = h23 & k1;
}

/* CTB 32 / 16 (n: the CTB's 4x4 columns): the map in hevc_rec.h's order of the CTB (from CTB 64's layout, where it has
   edges 0 .. n / 2 - 1 and segments 0 .. n - 1 of them) */
BSW_INLINE void bsw_out(int n, spe_u8 *o)
{
	const spe_u8 p16 = { 0, 4, 16, 20, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80 };
	const spe_u8 p32 = { 0, 1, 4, 5, 8, 9, 12, 13, 16, 17, 20, 21, 24, 25, 28, 29 };
	const spe_u8 c = spe_shuf(o[0], o[2], spe_sel8(p16, p32, spe_u8_of32(spe_splat32(0u - (uint32_t)(n == 8)))));

	o[0] = spe_sel8(c, o[0], spe_u8_of32(spe_splat32(0u - (uint32_t)(n == 16))));
}

/* the words of the map (edge w, w < 8 vertical; 16: none): with i = 1 + 2 s the clz of segment s's bit, the q block's
   motion entry at byte b + k * i of the window's motion, the p block's d bytes before; { b, k, d, 0 } */
#define BSW_WP(w) { (w) < 8 ? 160 + 32 * (w) : 576 * (w) - 4312, (w) < 8 ? 144 : 8, (w) < 8 ? 16 : 288, 0 }
static const uint32_t bsw_wp[17][4] __attribute__((aligned(16))) = {
	BSW_WP(0), BSW_WP(1), BSW_WP(2), BSW_WP(3), BSW_WP(4), BSW_WP(5), BSW_WP(6), BSW_WP(7), BSW_WP(8), BSW_WP(9),
	BSW_WP(10), BSW_WP(11), BSW_WP(12), BSW_WP(13), BSW_WP(14), BSW_WP(15), BSW_WP(15)
};

/* code 3 of the map o[0 .. 3] (CTB 64's layout, in place): the motion rule, once per run of segments (see above), its
   value filling the run. A run starts where a side has a prediction block edge across the edge (the starts' map), at
   an edge's first segment and after a segment of another code; the rule runs for its last segment. */
static void __attribute__((noinline)) bsw_motion_pass(const hevc_nb *nb, spe_u8 *o)
{
	const spe_u32 lo = spe_splat32(0x55555555u), z = spe_splat32(0);
	const char *const mv = (const char *)(const void *)nb->mvf;
	const int n = nb->n;
	spe_u8 st[4];
	uint32_t ev[20] __attribute__((aligned(16))), rw[20] __attribute__((aligned(16)));
	uint32_t e;

	bsw_map(nb, 1, spe_splat8(0xFF), spe_splat8(0xFF), spe_splat8(0xFF), st);
#define BSW_MV(a) bsw_mv8((const hevc_mvf *)(const void *)(a))
	/* per quadword: m code 3, v the runs' last segments (the next segment starts a run or is no motion segment), p
	   the others */
#define BSW_RUNS(k) \
	const spe_u32 c##k = spe_u32_of8(o[k]), m##k = c##k & c##k >> 1 & lo; \
	const spe_u32 v##k = m##k & ~((m##k & ~spe_u32_of8(st[k])) << 2), p##k = m##k & ~v##k; \
	((spe_u32 *)(void *)ev)[k] = v##k; \
	((spe_u32 *)(void *)rw)[k] = z
	BSW_RUNS(0);
	BSW_RUNS(1);
	BSW_RUNS(2);
	BSW_RUNS(3);
#undef BSW_RUNS
	((spe_u32 *)(void *)ev)[4] = z;
	e = bsw_gather32(~spe_ceq32(v0, z)) << 12 | bsw_gather32(~spe_ceq32(v1, z)) << 8 |
	    bsw_gather32(~spe_ceq32(v2, z)) << 4 | bsw_gather32(~spe_ceq32(v3, z));
	while (e) {
		/* two words with runs (y = 16 when there is no second) */
		const uint32_t wx = (uint32_t)__builtin_clz(e) - 16, e1 = e & ~(0x8000u >> wx);
		const uint32_t wy = spe_sel(16, (uint32_t)__builtin_clz(e1 | 1) - 16, 0u - (uint32_t)(e1 != 0));
		const spe_u32 px = ((const spe_u32 *)(const void *)bsw_wp)[wx];
		const spe_u32 py = ((const spe_u32 *)(const void *)bsw_wp)[wy];
		const char *const bx = mv + spe_word0(px), *const by = mv + spe_word0(py);
		const uint32_t kx = spe_word_at(px, 4), ky = spe_word_at(py, 4), dx = spe_word_at(px, 8);
		const uint32_t dy = spe_word_at(py, 8);
		uint32_t mx = ev[wx], my = ev[wy], rx = 0, ry = 0;

		e = e1 & ~(0x8000u >> wy);
		do {                                         /* two runs of each */
			/* (b: the lowest bit of the runs left, 0 for none - then i = 31, segment 15) */
			const uint32_t b0 = mx & (0u - mx), mx1 = mx ^ b0, i0 = (uint32_t)__builtin_clz(b0 | 1);
			const uint32_t b1 = mx1 & (0u - mx1), i1 = (uint32_t)__builtin_clz(b1 | 1);
			const uint32_t b2 = my & (0u - my), my1 = my ^ b2, i2 = (uint32_t)__builtin_clz(b2 | 1);
			const uint32_t b3 = my1 & (0u - my1), i3 = (uint32_t)__builtin_clz(b3 | 1);
			const char *const q0 = bx + spe_mulu16(i0, kx), *const q1 = bx + spe_mulu16(i1, kx);
			const char *const q2 = by + spe_mulu16(i2, ky), *const q3 = by + spe_mulu16(i3, ky);

			mx = mx1 ^ b1;
			my = my1 ^ b3;
			rx |= bsw_rule(BSW_MV(q0 - dx), BSW_MV(q0), i0, b0) |
			      bsw_rule(BSW_MV(q1 - dx), BSW_MV(q1), i1, b1);
			ry |= bsw_rule(BSW_MV(q2 - dy), BSW_MV(q2), i2, b2) |
			      bsw_rule(BSW_MV(q3 - dy), BSW_MV(q3), i3, b3);
		} while (__builtin_expect((mx | my) != 0, 0));
		rw[wx] = rx;
		rw[wy] = ry;
	}
	/* the runs' values to their other segments: a carry from the last segment runs up through the others (both bits
	   of every field), then 3 -> the rule's 0 or 1 */
#define BSW_FILL(k) do { \
		const spe_u32 r = ((const spe_u32 *)(const void *)rw)[k], c = p##k | p##k << 1; \
		const spe_u32 f = r | (c & ~(c + (r << 2)) & lo); \
		o[k] = spe_u8_of32(c##k ^ (m##k << 1 | (m##k & ~f))); \
	} while (0)
	BSW_FILL(0);
	BSW_FILL(1);
	BSW_FILL(2);
	BSW_FILL(3);
#undef BSW_FILL
#undef BSW_MV
	bsw_out(n, o);
}

/* the window's CTB: bs (quadword aligned, 64 bytes) gets hevc_rec_bs_bytes(log2_ctb) bytes */
static void bsw_ctb(uint8_t *bs)
{
	const hevc_nb *const nb = &hevc_nbw;
	spe_u8 *const o = (spe_u8 *)(void *)bs;
	const int n = nb->n, across = nb->se->lf_across_slices != 0;
	/* filterEdgeFlag of the left / top edge: hevc_nb_lf_cross of the left CTB / the CTB above (no branches) */
	const uint32_t lm = (uint32_t)(nb->x_ctb > 0) &
	                    ((uint32_t)(nb->ctb_addr - 1 >= (int)nb->slice_addr) | (uint32_t)across);
	const uint32_t tm = (uint32_t)(nb->y_ctb > 0) &
	                    ((uint32_t)(nb->ctb_addr - nb->pic_w_ctb >= (int)nb->slice_addr) | (uint32_t)across);
	/* the segments of the CTB (CTB 32 / 16: edges 0 .. n / 2 - 1, segments 0 .. n - 1), none with deblocking off */
	const uint32_t on = 0u - (uint32_t)(nb->se->deblocking_disabled == 0);
	const spe_u32 ks = spe_sel32(spe_sel32((spe_u32){ 0xFF000000u, 0xFF000000u, 0, 0 }, spe_splat32(0xFFFF0000u),
	                                       spe_splat32(0u - (uint32_t)(n == 8))),
	                             spe_splat32(~0u), spe_splat32(0u - (uint32_t)(n == 16))) & spe_splat32(on);
	const spe_u8 k = spe_u8_of32(ks), k1 = spe_u8_of32(spe_splat32(on & (0u - (uint32_t)(n == 16))));
	spe_u8 m;

	bsw_map(nb, 0, k & spe_maskb(0x0FFF | (0xF000 & (0 - lm))), k1, k & spe_maskb(0x0FFF | (0xF000 & (0 - tm))), o);
	m = (o[0] & bsw_shrw(o[0], 1)) | (o[1] & bsw_shrw(o[1], 1)) | (o[2] & bsw_shrw(o[2], 1)) |
	    (o[3] & bsw_shrw(o[3], 1));
	if (spe_gather8(spe_cgt8u(m & spe_splat8(0x55), spe_splat8(0)))) {   /* code 3 somewhere */
		bsw_motion_pass(nb, o);
		return;
	}
	bsw_out(n, o);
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
