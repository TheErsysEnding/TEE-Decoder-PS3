/* TEE HEVC building block - made by hevc/baustein/make_baustein.sh from hevc/common/hevc_mv.c; do not edit here: change the
   project's file and run the script again. */
/* TEE HEVC - motion vector derivation (ITU-T H.265 8.5.3.2): merging candidates (8.5.3.2.2 - 8.5.3.2.5), motion
 * vector prediction (8.5.3.2.6, 8.5.3.2.7), temporal candidates (8.5.3.2.8, 8.5.3.2.9), and the 16x16 motion a
 * decoded picture keeps for the temporal candidates of later pictures.
 *
 * Integer arithmetic and fixed-size data only: the SPU entropy program ports this file. Signed ">>" is an arithmetic
 * shift as the spec defines it (clang, gcc and spu-gcc shift signed values arithmetically); "/" truncates toward
 * zero in C99 as in the spec.
 *
 * Bit-exact target: ffmpeg, which matches HM. Where the text leaves a detail to the reader, or a case can only come
 * from a broken stream, this file does what both reference decoders do (marked "HM / ffmpeg:" below):
 *   - 8.5.3.2.7: a spatial candidate whose reference is the target picture itself is not scaled (HM and ffmpeg skip
 *     the scaling for equal POC distances). This changes results: for equal distances |t| >= 72 distScaleFactor is
 *     255 or 257, not 256. Only the B candidate re-derived when isScaledFlagLX is 0 can meet this case.
 *   - "the same reference picture" (8.5.3.2.4, 8.5.3.2.7) is compared by POC (reference pictures of a slice have
 *     distinct POCs), and "the same motion vectors and reference indices" (8.5.3.2.3) by the lists in use only.
 *   - 8x4 / 4x8 (8.5.3.2.2 step 10): besides refIdxL1 = -1 and predFlagL1 = 0, mvL1 is reset to 0 as in HM.
 *   - broken streams only: a POC distance of 0 to a candidate's reference (spatial: td = 1; temporal: no scaling).
 *
 * Contract with the parser (hevc_ctu.c): the motion of every prediction unit is written to the motion map (all 4x4
 * blocks it covers) before the next prediction unit of the same coding unit is derived; the f4 map has
 * HEVC_F4_DECODED (and HEVC_F4_INTRA for intra) on every block of every coding unit parsed before the current one.
 * The current coding unit itself may be marked before or after its prediction units (6.4.2 sameCb needs neither).
 *
 * Neighbour information (availability, motion, f4, the collocated picture's 16x16 motion) is read only through
 * hevc_nb.h: with the picture maps of hevc_mvctx (the Mac model), or with the SPU program's window (HEVC_NB_WINDOW,
 * where the hevc_mvctx fields sps, pps, avail, ctb_slice_addr, maps and col_pic are not used). */
#include "hevc_mv.h"

#include <string.h>

#include "hevc_nb.h"

/* the neighbour maps of a derivation */
#ifdef HEVC_NB_WINDOW
#define MV_NB(c, nb) const hevc_nb *const nb = &hevc_nbw
#else
#define MV_NB(c, nb) hevc_nb nb##_pic; const hevc_nb *const nb = mv_nb_pic(&nb##_pic, (c))

/* the picture maps of hevc_mvctx as hevc_nb (read only here) */
static const hevc_nb *mv_nb_pic(hevc_nb *nb, const hevc_mvctx *c)
{
	memset(nb, 0, sizeof(*nb));
	nb->pic_w = c->sps->pic_w;
	nb->pic_h = c->sps->pic_h;
	nb->log2_ctb = c->sps->log2_ctb;
	nb->pic_w_ctb = c->sps->pic_w_ctb;
	nb->pml = c->pps->log2_parallel_merge_level;
	nb->se = c->se;
	nb->avail = c->avail;
	nb->ctb_slice_addr = (uint32_t *)(uintptr_t)c->ctb_slice_addr;
	nb->maps = (hevc_picmaps *)(uintptr_t)c->maps;
	nb->w4 = c->maps ? c->maps->w4 : 0;
	nb->col_pic = c->col_pic;
	return nb;
}
#endif

/* one candidate: mvLXN, refIdxLXN, predFlagLXN (an unused list has mv 0 and refIdx -1) */
typedef struct {
	int16_t mv[2][2];
	int8_t ref_idx[2];
	uint8_t pred;                            /* bit 0 predFlagL0, bit 1 predFlagL1 */
} mv_cand;

/* the prediction block the candidates are derived for, with its coding block (6.4.2 needs both) */
typedef struct {
	int x_cb, y_cb, n_cb_s;                  /* (xCb, yCb), nCbS */
	int x, y, w, h;                          /* (xPb, yPb), nPbW, nPbH */
	int part_idx;
} mv_pb;

static inline int clip3(int lo, int hi, int v)
{
	return v < lo ? lo : v > hi ? hi : v;
}

/* reference lists of the current slice; the index is masked so that a broken motion field cannot read outside */
static inline int ref_poc(const hevc_slice_ent *se, int l, int r)
{
	return se->ref_poc[l][r & (HEVC_MAX_REFS - 1)];
}

static inline int ref_lt(const hevc_slice_ent *se, int l, int r)
{
	return se->ref_lt[l][r & (HEVC_MAX_REFS - 1)] != 0;
}

/* ---- motion vector scaling (8.5.3.2.7 spatial, 8.5.3.2.9 temporal) ----------------------------------------------- */

/* distScaleFactor: td = Clip3(-128, 127, POC distance of the candidate's reference), tb = Clip3(-128, 127, POC
   distance of the target reference), tx = (16384 + (Abs(td) >> 1)) / td, Clip3(-4096, 4095, (tb * tx + 32) >> 6).
   The callers never pass td == 0. */
#ifdef HEVC_SPU
/* the SPU divides in software: tx for td = -128 .. 127 (index td + 128), made once (hevc_mv_tables) */
static int16_t mv_tx[256];
#ifdef HEVC_NB_WINDOW
static void mvw_tables(void);
#endif

static void hevc_mv_tables(void)
{
	for (int td = -128; td < 128; td++)
		mv_tx[td + 128] = (int16_t)(td ? (16384 + ((td < 0 ? -td : td) >> 1)) / td : 0);
#ifdef HEVC_NB_WINDOW
	mvw_tables();
#endif
}
#define MV_TX(td) mv_tx[(td) + 128]
#else
#define MV_TX(td) ((td) ? (16384 + (((td) < 0 ? -(td) : (td)) >> 1)) / (td) : 0)
#endif

static int mv_dist_scale(int poc_diff_cand, int poc_diff_target)
{
	const int td = clip3(-128, 127, poc_diff_cand);
	const int tb = clip3(-128, 127, poc_diff_target);
	const int tx = MV_TX(td);

	return clip3(-4096, 4095, (tb * tx + 32) >> 6);
}

/* Clip3(-32768, 32767, Sign(p) * ((Abs(p) + 127) >> 8)) with p = distScaleFactor * mv. For p < 0 the spec's
   -((-p + 127) >> 8) equals (p + 128) >> 8 (floor), so no Sign / Abs is needed: (p + 127 + (p < 0)) >> 8. */
static int16_t mv_scale_comp(int dsf, int v)
{
	const int p = dsf * v;                   /* |p| <= 4096 * 32768 = 2^27 */

	return (int16_t)clip3(-32768, 32767, (p + 127 + (p < 0)) >> 8);
}

/* the scaled motion vector for a candidate whose reference is poc_diff_cand POCs away, for a target reference
   poc_diff_target POCs away. Equal distances keep the vector: 8.5.3.2.9 says so for the temporal candidate; for the
   spatial candidates of 8.5.3.2.7 this is HM / ffmpeg (HM xGetDistScaleFactor returns 4096 for equal distances,
   ffmpeg dist_scale compares the two POCs), see the top of the file. */
static void mv_scale(int16_t dst[2], const int16_t src[2], int poc_diff_cand, int poc_diff_target)
{
	if (poc_diff_cand == poc_diff_target) {
		dst[0] = src[0];
		dst[1] = src[1];
	} else {
		const int dsf = mv_dist_scale(poc_diff_cand, poc_diff_target);

		dst[0] = mv_scale_comp(dsf, src[0]);
		dst[1] = mv_scale_comp(dsf, src[1]);
	}
}

/* ---- neighbouring prediction blocks (6.4.2) -------------------------------------------------------------------- */
#ifndef HEVC_NB_WINDOW
static inline int in_cb(const mv_pb *p, int xn, int yn)
{
	return p->x_cb <= xn && p->y_cb <= yn && p->x_cb + p->n_cb_s > xn && p->y_cb + p->n_cb_s > yn;
}

/* 6.4.2 for the location (xn, yn) next to the prediction block p, including its last step (a neighbour with
   CuPredMode MODE_INTRA is not available): the motion of the prediction block covering (xn, yn), or NULL. */
static const hevc_mvf *nb_motion(const hevc_nb *nb, const mv_pb *p, int xn, int yn)
{
	const hevc_mvf *m;
	unsigned f;

	if (!hevc_nb_avail_pb(nb, p->x_cb, p->y_cb, p->n_cb_s, p->x, p->y, p->w, p->h, p->part_idx, xn, yn))
		return NULL;
	f = hevc_nb_f4(nb, xn, yn);
	if (f & HEVC_F4_INTRA)
		return NULL;
	/* another coding unit: 6.4.1 has established that it precedes the current one; the maps must agree. An
	   earlier prediction unit of the current coding unit (sameCb) needs no mark. */
	if (!(f & HEVC_F4_DECODED) && !in_cb(p, xn, yn))
		return NULL;
	/* an available inter block always has motion; no motion stored means the maps are not filled in yet */
	m = hevc_nb_mvf(nb, xn, yn);
	if (!(m->pred & 3))
		return NULL;
	return m;
}
#endif /* the window build: mvw_nb */

/* ---- temporal candidates (8.5.3.2.8, 8.5.3.2.9) ---------------------------------------------------------------- */

#ifndef HEVC_NB_WINDOW
/* NoBackwardPredFlag (8.5.3.2.9): 1 when DiffPicOrderCnt(aPic, CurrPic) <= 0 for every picture aPic in RefPicList0
   and RefPicList1 of the current slice (a P slice has no RefPicList1) */
static int no_backward_pred(const hevc_mvctx *c)
{
	const hevc_slice_ent *se = c->se;
	const int lists = se->type == HEVC_SLICE_B ? 2 : 1;

	for (int l = 0; l < lists; l++)
		for (int i = 0; i < se->num_ref[l] && i < HEVC_MAX_REFS; i++)
			if (se->ref_poc[l][i] > c->cur_poc)
				return 0;
	return 1;
}

/* 8.5.3.2.9: mvLXCol for the collocated prediction block colPb (its stored 16x16 motion cb), target list X with
   reference index ref_idx. Returns availableFlagLXCol; mv is written only when 1. */
static int col_mv(const hevc_mvctx *c, const hevc_colmv *cb, int X, int ref_idx, int16_t mv[2])
{
	const hevc_slice_ent *se = c->se;
	const unsigned fl = cb->flags;
	int lc;                                  /* listCol */
	int col_lt, cur_lt, col_diff, cur_diff;

	if (!(fl & (HEVC_COL_L0 | HEVC_COL_L1)))  /* colPb coded in an intra prediction mode (or not coded) */
		return 0;
	if (!(fl & HEVC_COL_L0))
		lc = 1;
	else if (!(fl & HEVC_COL_L1))
		lc = 0;
	else if (no_backward_pred(c))
		lc = X;
	else                                     /* LN with N = collocated_from_l0_flag (inferred 1 in P slices) */
		lc = se->type == HEVC_SLICE_B ? se->collocated_from_l0 != 0 : 1;
	/* LongTermRefPic(currPic, currPb, refIdxLX, LX) != LongTermRefPic(ColPic, colPb, refIdxCol, listCol) */
	col_lt = (fl & (lc ? HEVC_COL_LT1 : HEVC_COL_LT0)) != 0;
	cur_lt = ref_lt(se, X, ref_idx);
	if (col_lt != cur_lt)
		return 0;
	col_diff = cb->poc_diff[lc];             /* colPocDiff = DiffPicOrderCnt(ColPic, refPicListCol[refIdxCol]) */
	cur_diff = c->cur_poc - ref_poc(se, X, ref_idx);   /* currPocDiff = DiffPicOrderCnt(currPic, RefPicListX[..]) */
	if (cur_lt || col_diff == 0) {
		/* long-term: mvCol unchanged. colPocDiff 0 cannot occur in a valid stream (HM / ffmpeg: no scaling). */
		mv[0] = cb->mv[lc][0];
		mv[1] = cb->mv[lc][1];
	} else {
		mv_scale(mv, cb->mv[lc], col_diff, cur_diff);   /* unchanged when colPocDiff == currPocDiff */
	}
	return 1;
}

/* 8.5.3.2.8: the temporal luma motion vector prediction for the prediction block (x, y, w, h), list X, reference
   index ref_idx. Returns availableFlagLXCol; mv is 0 when unavailable. */
static int tmvp(const hevc_mvctx *c, const hevc_nb *nb, int x, int y, int w, int h, int X, int ref_idx,
                int16_t mv[2])
{
	const int log2_ctb = nb->log2_ctb;

	mv[0] = mv[1] = 0;
	if (!c->se->temporal_mvp || !hevc_nb_col_on(nb))
		return 0;
	/* 1. bottom right: only when (xColBr, yColBr) is inside the picture and in the CTB row of the prediction block
	   (yPb >> CtbLog2SizeY == yColBr >> CtbLog2SizeY), at ((xColBr >> 4) << 4, (yColBr >> 4) << 4) */
	{
		const int xb = x + w, yb = y + h;

		if ((y >> log2_ctb) == (yb >> log2_ctb) && yb < nb->pic_h && xb < nb->pic_w &&
		    col_mv(c, hevc_nb_col(nb, xb, yb), X, ref_idx, mv))
			return 1;
	}
	/* 2. centre, when the bottom right one is not available */
	{
		const int xc = x + (w >> 1), yc = y + (h >> 1);

		return col_mv(c, hevc_nb_col(nb, xc, yc), X, ref_idx, mv);
	}
}
#endif /* the window build: mvw_tmvp */

/* ---- merge mode (8.5.3.2.2 - 8.5.3.2.5) ------------------------------------------------------------------------ */

#ifndef HEVC_NB_WINDOW
/* 8.5.3.2.3 "the prediction units covering the two locations have the same motion vectors and the same reference
   indices". HM / ffmpeg: the same lists in use and, for each, the same motion vector and reference index (HM
   hasEqualMotion, ffmpeg compare_mv_ref_idx); an unused list is not compared. */
static int same_motion(const hevc_mvf *a, const hevc_mvf *b)
{
	const unsigned pred = a->pred & 3;

	if (pred != (b->pred & 3u))
		return 0;
	for (int l = 0; l < 2; l++)
		if ((pred >> l & 1) &&
		    (a->ref_idx[l] != b->ref_idx[l] || a->mv[l][0] != b->mv[l][0] || a->mv[l][1] != b->mv[l][1]))
			return 0;
	return 1;
}

static void cand_from_mvf(mv_cand *d, const hevc_mvf *s)
{
	d->pred = s->pred & 3;
	for (int l = 0; l < 2; l++) {
		const int used = d->pred >> l & 1;

		d->mv[l][0] = used ? s->mv[l][0] : 0;
		d->mv[l][1] = used ? s->mv[l][1] : 0;
		d->ref_idx[l] = used ? s->ref_idx[l] : -1;
	}
}

/* xPb >> Log2ParMrgLevel == xNb >> Log2ParMrgLevel and the same for y: the neighbour lies in the merge estimation
   region of the prediction block and is not available (8.5.3.2.3). Only called for neighbours in the picture. */
static inline int same_mer(const mv_pb *p, int xn, int yn, int log2_pml)
{
	return (p->x >> log2_pml) == (xn >> log2_pml) && (p->y >> log2_pml) == (yn >> log2_pml);
}

#endif /* the window build: mvw_cand, mvw_same */

/* Table 8-6: l0CandIdx and l1CandIdx for combIdx 0..11 */
static const uint8_t comb_l0[12] = { 0, 1, 0, 2, 1, 2, 0, 3, 1, 3, 2, 3 };
static const uint8_t comb_l1[12] = { 1, 0, 2, 0, 2, 1, 3, 0, 3, 1, 3, 2 };

#ifndef HEVC_NB_WINDOW

/* mergeCandList[0 .. need - 1] of the prediction block p (already modified for singleMCLFlag). The full list has
   MaxNumMergeCand entries; its first `need` entries do not depend on the later ones, so the derivation stops as
   soon as they are known (the temporal candidate is not looked up when the spatial ones are enough). */
static void merge_list(const hevc_mvctx *c, const hevc_nb *nb, const mv_pb *p, int need, mv_cand *list)
{
	const hevc_slice_ent *se = c->se;
	const int is_b = se->type == HEVC_SLICE_B;
	const int max = clip3(1, 5, se->max_num_merge_cand);    /* MaxNumMergeCand */
	const int pml = nb->pml;                              /* Log2ParMrgLevel */
	const hevc_mvf *a1, *b1, *b0, *a0, *b2;               /* the motion where availableN is TRUE, else NULL */
	int n = 0;

	/* 8.5.3.2.3 spatial candidates; availableN includes the merge estimation region and partIdx 1 exclusions, and
	   the pruning compares with availableN (not availableFlagN) of the earlier candidate */
	{
		const int xn = p->x - 1, yn = p->y + p->h - 1;   /* A1 */

		a1 = nb_motion(nb, p, xn, yn);
		/* the second PU of PART_Nx2N, nLx2N, nRx2N (the only partIdx 1 blocks with nPbH == nCbS > nPbW) */
		if (a1 && (same_mer(p, xn, yn, pml) || (p->part_idx == 1 && p->h == p->n_cb_s && p->w < p->n_cb_s)))
			a1 = NULL;
		if (a1) {
			cand_from_mvf(&list[n], a1);
			if (++n == need)
				return;
		}
	}
	{
		const int xn = p->x + p->w - 1, yn = p->y - 1;   /* B1 */

		b1 = nb_motion(nb, p, xn, yn);
		/* the second PU of PART_2NxN, 2NxnU, 2NxnD (the only partIdx 1 blocks with nPbW == nCbS > nPbH) */
		if (b1 && (same_mer(p, xn, yn, pml) || (p->part_idx == 1 && p->w == p->n_cb_s && p->h < p->n_cb_s)))
			b1 = NULL;
		if (b1 && !(a1 && same_motion(a1, b1))) {
			cand_from_mvf(&list[n], b1);
			if (++n == need)
				return;
		}
	}
	{
		const int xn = p->x + p->w, yn = p->y - 1;       /* B0 */

		b0 = nb_motion(nb, p, xn, yn);
		if (b0 && same_mer(p, xn, yn, pml))
			b0 = NULL;
		if (b0 && !(b1 && same_motion(b1, b0))) {
			cand_from_mvf(&list[n], b0);
			if (++n == need)
				return;
		}
	}
	{
		const int xn = p->x - 1, yn = p->y + p->h;       /* A0 */

		a0 = nb_motion(nb, p, xn, yn);
		if (a0 && same_mer(p, xn, yn, pml))
			a0 = NULL;
		if (a0 && !(a1 && same_motion(a1, a0))) {
			cand_from_mvf(&list[n], a0);
			if (++n == need)
				return;
		}
	}
	{
		const int xn = p->x - 1, yn = p->y - 1;          /* B2, only while A0 + A1 + B0 + B1 < 4 */

		b2 = nb_motion(nb, p, xn, yn);
		if (b2 && same_mer(p, xn, yn, pml))
			b2 = NULL;
		if (b2 && !(a1 && same_motion(a1, b2)) && !(b1 && same_motion(b1, b2)) && n != 4) {
			cand_from_mvf(&list[n], b2);
			if (++n == need)
				return;
		}
	}

	/* 8.5.3.2.2 steps 2 - 4: the temporal candidate, refIdxLXCol = 0, L1 in B slices only */
	{
		int16_t mv0[2] = { 0, 0 }, mv1[2] = { 0, 0 };
		const int f0 = tmvp(c, nb, p->x, p->y, p->w, p->h, 0, 0, mv0);
		const int f1 = is_b ? tmvp(c, nb, p->x, p->y, p->w, p->h, 1, 0, mv1) : 0;

		if (f0 || f1) {
			mv_cand *d = &list[n];

			d->pred = (uint8_t)(f0 | f1 << 1);
			d->mv[0][0] = f0 ? mv0[0] : 0;
			d->mv[0][1] = f0 ? mv0[1] : 0;
			d->mv[1][0] = f1 ? mv1[0] : 0;
			d->mv[1][1] = f1 ? mv1[1] : 0;
			d->ref_idx[0] = f0 ? 0 : -1;
			d->ref_idx[1] = f1 ? 0 : -1;
			if (++n == need)
				return;
		}
	}

	/* 8.5.3.2.4 combined bi-predictive candidates: B slices, 1 < numOrigMergeCand < MaxNumMergeCand */
	{
		const int n_orig = n;

		if (is_b && n_orig > 1 && n_orig < max) {
			for (int ci = 0; ci < n_orig * (n_orig - 1) && n < max; ci++) {
				const mv_cand *l0 = &list[comb_l0[ci]], *l1 = &list[comb_l1[ci]];

				/* predFlagL0 of l0Cand, predFlagL1 of l1Cand, and a different picture or motion vector */
				if ((l0->pred & 1) && (l1->pred & 2) &&
				    (ref_poc(se, 0, l0->ref_idx[0]) != ref_poc(se, 1, l1->ref_idx[1]) ||
				     l0->mv[0][0] != l1->mv[1][0] || l0->mv[0][1] != l1->mv[1][1])) {
					mv_cand *d = &list[n];

					d->pred = 3;
					d->mv[0][0] = l0->mv[0][0];
					d->mv[0][1] = l0->mv[0][1];
					d->mv[1][0] = l1->mv[1][0];
					d->mv[1][1] = l1->mv[1][1];
					d->ref_idx[0] = l0->ref_idx[0];
					d->ref_idx[1] = l1->ref_idx[1];
					if (++n == need)
						return;
				}
			}
		}
	}

	/* 8.5.3.2.5 zero candidates: refIdx zeroIdx while zeroIdx < numRefIdx, then 0 */
	{
		const int num_ref_idx = is_b ? (se->num_ref[0] < se->num_ref[1] ? se->num_ref[0] : se->num_ref[1])
		                             : se->num_ref[0];

		for (int zi = 0; n < max; zi++) {
			mv_cand *d = &list[n];
			const int r = zi < num_ref_idx ? zi : 0;

			memset(d->mv, 0, sizeof(d->mv));
			d->pred = is_b ? 3 : 1;
			d->ref_idx[0] = (int8_t)r;
			d->ref_idx[1] = (int8_t)(is_b ? r : -1);
			if (++n == need)
				return;
		}
	}
}

int hevc_mv_merge(const hevc_mvctx *c, int x_cb, int y_cb, int n_cb_s, int x_pb, int y_pb, int n_pb_w, int n_pb_h,
                  int part_idx, int merge_idx, hevc_mvf *out)
{
	const hevc_slice_ent *se = c->se;
	const int max = clip3(1, 5, se->max_num_merge_cand);
	mv_pb p = { x_cb, y_cb, n_cb_s, x_pb, y_pb, n_pb_w, n_pb_h, part_idx };
	mv_cand list[5];
	mv_cand *m;
	MV_NB(c, nb);

	merge_idx = clip3(0, max - 1, merge_idx);   /* the parser reads merge_idx with cMax = MaxNumMergeCand - 1 */
	/* 8.5.3.2.2 singleMCLFlag: Log2ParMrgLevel > 2 and nCbS == 8 -> every PU of the coding unit uses the merge
	   candidate list of its 2Nx2N prediction unit */
	if (nb->pml > 2 && n_cb_s == 8) {
		p.x = x_cb;
		p.y = y_cb;
		p.w = p.h = n_cb_s;
		p.part_idx = 0;
	}
	merge_list(c, nb, &p, merge_idx + 1, list);
	m = &list[merge_idx];
	/* 8.5.3.2.2 step 10: nOrigPbW + nOrigPbH == 12 (8x4, 4x8) -> no bi-prediction (and mvL1 = 0 as in HM) */
	if (m->pred == 3 && n_pb_w + n_pb_h == 12) {
		m->pred = 1;
		m->ref_idx[1] = -1;
		m->mv[1][0] = m->mv[1][1] = 0;
	}
	memset(out, 0, sizeof(*out));
	out->pred = m->pred;
	for (int l = 0; l < 2; l++) {
		out->mv[l][0] = m->mv[l][0];
		out->mv[l][1] = m->mv[l][1];
		out->ref_idx[l] = m->ref_idx[l];
		out->ref_slot[l] = (int8_t)((m->pred >> l & 1) ? se->ref_slot[l][m->ref_idx[l] & (HEVC_MAX_REFS - 1)] : -1);
	}
	return 0;
}
#endif /* the window build's hevc_mv_merge: below */

/* ---- motion vector prediction (8.5.3.2.6, 8.5.3.2.7) ---------------------------------------------------------- */

#ifndef HEVC_NB_WINDOW
/* 8.5.3.2.7 steps 6 (A) and 3 (B): the neighbour's LX, else its LY motion vector, when it refers to the target
   picture itself (HM / ffmpeg: compared by POC; the reference pictures of a slice have distinct POCs, so a picture
   that is in the list twice, or in both lists, matches under any of its indices) */
static int pick_same(const hevc_slice_ent *se, const hevc_mvf *m, int X, int target_poc, int16_t mv[2])
{
	for (int k = 0; k < 2; k++) {
		const int l = X ^ k;

		if ((m->pred >> l & 1) && ref_poc(se, l, m->ref_idx[l]) == target_poc) {
			mv[0] = m->mv[l][0];
			mv[1] = m->mv[l][1];
			return 1;
		}
	}
	return 0;
}

/* 8.5.3.2.7 steps 7 (A) and 5 (B): the neighbour's LX, else its LY motion vector, when its reference has the
   target's long-term status; scaled by the POC distances when both are short-term */
static int pick_scaled(const hevc_mvctx *c, const hevc_mvf *m, int X, int target_lt, int target_diff,
                       int16_t mv[2])
{
	const hevc_slice_ent *se = c->se;

	for (int k = 0; k < 2; k++) {
		const int l = X ^ k;

		if ((m->pred >> l & 1) && ref_lt(se, l, m->ref_idx[l]) == target_lt) {
			if (target_lt) {
				mv[0] = m->mv[l][0];
				mv[1] = m->mv[l][1];
			} else {
				int td = c->cur_poc - ref_poc(se, l, m->ref_idx[l]);   /* DiffPicOrderCnt(currPic, refPicListA[..]) */

				if (td == 0)                 /* not in a valid stream; HM / ffmpeg: td = 1 */
					td = 1;
				mv_scale(mv, m->mv[l], td, target_diff);
			}
			return 1;
		}
	}
	return 0;
}
#endif /* the window build: mvw_pick */

#ifndef HEVC_NB_WINDOW
int hevc_mv_amvp(const hevc_mvctx *c, int x_cb, int y_cb, int n_cb_s, int x_pb, int y_pb, int n_pb_w, int n_pb_h,
                 int part_idx, int list, int ref_idx, int mvp_flag, int16_t mvp[2])
{
	const hevc_slice_ent *se = c->se;
	const int X = list & 1;
	const int target_poc = ref_poc(se, X, ref_idx);
	const int target_lt = ref_lt(se, X, ref_idx);
	const int target_diff = c->cur_poc - target_poc;         /* DiffPicOrderCnt(currPic, RefPicListX[refIdxLX]) */
	const mv_pb p = { x_cb, y_cb, n_cb_s, x_pb, y_pb, n_pb_w, n_pb_h, part_idx };
	const hevc_mvf *nb_a[2], *nb_b[3];
	int16_t mva[2] = { 0, 0 }, mvb[2] = { 0, 0 }, cand[2][2] = { { 0, 0 }, { 0, 0 } };
	int fa = 0, fb = 0, is_scaled, n = 0;
	MV_NB(c, nb);

	/* 8.5.3.2.7, A: A0 (xPb - 1, yPb + nPbH), then A1 one sample above it */
	nb_a[0] = nb_motion(nb, &p, x_pb - 1, y_pb + n_pb_h);
	nb_a[1] = nb_motion(nb, &p, x_pb - 1, y_pb + n_pb_h - 1);
	is_scaled = nb_a[0] || nb_a[1];                          /* isScaledFlagLX */
	for (int k = 0; k < 2 && !fa; k++)
		fa = nb_a[k] && pick_same(se, nb_a[k], X, target_poc, mva);
	for (int k = 0; k < 2 && !fa; k++)
		fa = nb_a[k] && pick_scaled(c, nb_a[k], X, target_lt, target_diff, mva);

	/* 8.5.3.2.7, B: B0 (xPb + nPbW, yPb - 1), B1 (xPb + nPbW - 1, yPb - 1), B2 (xPb - 1, yPb - 1) */
	nb_b[0] = nb_motion(nb, &p, x_pb + n_pb_w, y_pb - 1);
	nb_b[1] = nb_motion(nb, &p, x_pb + n_pb_w - 1, y_pb - 1);
	nb_b[2] = nb_motion(nb, &p, x_pb - 1, y_pb - 1);
	for (int k = 0; k < 3 && !fb; k++)
		fb = nb_b[k] && pick_same(se, nb_b[k], X, target_poc, mvb);
	if (!is_scaled) {
		/* step 4: no A neighbour at all -> the unscaled B becomes A; step 5: B again, now with scaling */
		if (fb) {
			fa = 1;
			mva[0] = mvb[0];
			mva[1] = mvb[1];
		}
		fb = 0;
		for (int k = 0; k < 3 && !fb; k++)
			fb = nb_b[k] && pick_scaled(c, nb_b[k], X, target_lt, target_diff, mvb);
	}

	/* 8.5.3.2.6: mvpListLX = A, B (unless equal to A), Col while fewer than two (availableFlagLXCol is 0 when A and
	   B are both available and differ), zero vectors up to two */
	if (fa) {
		cand[n][0] = mva[0];
		cand[n][1] = mva[1];
		n++;
	}
	if (fb && !(fa && mva[0] == mvb[0] && mva[1] == mvb[1])) {
		cand[n][0] = mvb[0];
		cand[n][1] = mvb[1];
		n++;
	}
	mvp_flag &= 1;
	/* the temporal candidate decides the result only when it lands at index mvp_lX_flag */
	if (n < 2 && mvp_flag == n) {
		int16_t mvc[2];

		if (tmvp(c, nb, x_pb, y_pb, n_pb_w, n_pb_h, X, ref_idx, mvc)) {
			cand[n][0] = mvc[0];
			cand[n][1] = mvc[1];
		}
	}
	mvp[0] = cand[mvp_flag][0];
	mvp[1] = cand[mvp_flag][1];
	return 0;
}
#endif /* the window build's hevc_mv_amvp: below */

#ifdef HEVC_NB_WINDOW
/* ==== the window build of merge and AMVP ============================================================================
   The derivations above (the Mac model's, the oracle) with the window's geometry for the five spatial neighbours of a
   prediction block. 6.4.2 with 6.4.1 for a neighbour at window column / row (4x4 units in the CTB; -1 is the left
   column / the row above, N the column right of the CTB / the row below it):
     - inside the coding block (sameCb): available, but for NxN partIdx 1 the block below left (A0, the third PU),
     - inside the CTB, in another coding block: the blocks left (A1), above (B1) and above left (B2) of the
       prediction block always precede it in z-scan order (they lie in the aligned blocks of the coding block's size
       left of / above / above left of it, and z-scan order is monotonic in x and in y), above right (B0) and below
       left (A0) by MinTbAddrZs (hevc_nbw_z's values, from a table),
     - in another CTB: the CTBs left, above, above left and above right by lt_in (decoded and in the slice); the
       CTBs right of and below the current one are decoded later; the picture's right (B0) and bottom (A0) edge,
   then, as nb_motion: not intra, decoded (or sameCb) and with motion. No call, no z-scan spreading per neighbour,
   branches only where the derivations themselves branch. Candidates are quadwords: hevc_mvf's 16 bytes in memory
   order (the same on both machines), unused lists normalised (mv 0, refIdx -1, cand_from_mvf), so that "the same
   motion vectors and reference indices" (same_motion) is one compare of bytes 0 .. 9 and 12. */
_Static_assert(offsetof(hevc_mvf, mv) == 0 && offsetof(hevc_mvf, ref_idx) == 8 && offsetof(hevc_mvf, ref_slot) == 10 &&
               offsetof(hevc_mvf, pred) == 12 && sizeof(hevc_mvf) == 16, "hevc_mvf: the window build's byte layout");

#define MVW_INLINE static inline __attribute__((always_inline))

/* MinTbAddrZs inside the CTB: mvw_zt[y << 4 | x] = spread4(x) | spread4(y) << 1 (hevc_nbw_z of the min TB at x, y) */
static uint8_t mvw_zt[256] __attribute__((aligned(16)));

static void mvw_tables(void)
{
	for (unsigned i = 0; i < 256; i++)
		mvw_zt[i] = (uint8_t)(hevc_nb_spread4(i & 15) | hevc_nb_spread4(i >> 4) << 1);
}

MVW_INLINE unsigned mvw_z(const hevc_nb *nb, int col, int row)
{
	const int s = nb->log2_min_tb - 2;                   /* 4x4 units -> min TB units */

	return mvw_zt[((row >> s) & 15) << 4 | ((col >> s) & 15)];
}

/* the 16 bytes at a quadword address as a quadword (memory order on both machines), a motion entry's; and back */
MVW_INLINE spe_u8 mvw_q16(const void *p)
{
#ifdef __SPU__
	return *(const spe_u8 *)p;
#else
	spe_u8 v;

	memcpy(&v, p, sizeof(v));
	return v;
#endif
}

MVW_INLINE spe_u8 mvw_q(const hevc_mvf *m)
{
	return mvw_q16(m);
}

MVW_INLINE void mvw_store16(void *p, spe_u8 v)
{
#ifdef __SPU__
	*(spe_u8 *)p = v;                                   /* (quadword aligned: the parser's entry, colout) */
#else
	memcpy(p, &v, sizeof(v));
#endif
}

MVW_INLINE void mvw_store(hevc_mvf *m, spe_u8 v)
{
	mvw_store16(m, v);
}

/* the prediction block a derivation works on (merge: after singleMCLFlag), in samples and in 4x4 units in the CTB */
typedef struct {
	int x, y, w, h, part_idx;
	int px, py, pw, ph;
	int cx, cy, cn;                                      /* its coding block */
	int x_cb, y_cb, n_cb_s;
} mvw_pb;

MVW_INLINE void mvw_pb_set(mvw_pb *q, const hevc_nb *nb, int x_cb, int y_cb, int n_cb_s, int x, int y, int w, int h,
                           int part_idx)
{
	q->x = x;
	q->y = y;
	q->w = w;
	q->h = h;
	q->part_idx = part_idx;
	q->px = (x >> 2) - nb->x4c;
	q->py = (y >> 2) - nb->y4c;
	q->pw = w >> 2;
	q->ph = h >> 2;
	q->cx = (x_cb >> 2) - nb->x4c;
	q->cy = (y_cb >> 2) - nb->y4c;
	q->cn = n_cb_s >> 2;
	q->x_cb = x_cb;
	q->y_cb = y_cb;
	q->n_cb_s = n_cb_s;
}

/* branch-free min / max / select of ints (GCC branches on clip3's nested ?:) */
MVW_INLINE int mvw_min(int a, int b)
{
	const int d = a - b;

	return b + (d & (d >> 31));
}

MVW_INLINE int mvw_max(int a, int b)
{
	const int d = a - b;

	return a - (d & (d >> 31));
}

MVW_INLINE int mvw_sel(int a, int b, int c)                /* c ? b : a (c 0 or 1) */
{
	return a ^ ((a ^ b) & -c);
}

MVW_INLINE const hevc_mvf *mvw_psel(const hevc_mvf *a, const hevc_mvf *b, int c)   /* c ? b : a */
{
	return (const hevc_mvf *)((uintptr_t)a ^ (((uintptr_t)a ^ (uintptr_t)b) & (0u - (uintptr_t)c)));
}

MVW_INLINE const hevc_mvf *mvw_pselm(const hevc_mvf *a, const hevc_mvf *b, uint32_t m)   /* m (0 / ~0) ? b : a */
{
	return (const hevc_mvf *)((uintptr_t)a ^ (((uintptr_t)a ^ (uintptr_t)b) & (uintptr_t)(intptr_t)(int32_t)m));
}

enum { MVW_A0, MVW_A1, MVW_B0, MVW_B1, MVW_B2 };

/* neighbour k (a constant) of q by its position (6.4.1 / 6.4.2 without the maps): 1 when it may be available, its
   window row index (row + 1, kept inside the window) and column, and sameCb */
MVW_INLINE int mvw_pos(const hevc_nb *nb, const mvw_pb *q, int k, int *ri_, int *col_, int *same_)
{
	const int n = nb->n;
	const unsigned lt = nb->lt_in;
	int col, row, ok, same;

	if (k == MVW_A1) {                                   /* (xPb - 1, yPb + nPbH - 1) */
		col = q->px - 1;
		row = q->py + q->ph - 1;
		same = q->px > q->cx;
		ok = (int)(lt >> (col < 0)) & 1;                 /* inside the CTB: always */
	} else if (k == MVW_B1) {                            /* (xPb + nPbW - 1, yPb - 1) */
		col = q->px + q->pw - 1;
		row = q->py - 1;
		same = q->py > q->cy;
		ok = (int)(lt >> ((row < 0) << 1)) & 1;
	} else if (k == MVW_B2) {                            /* (xPb - 1, yPb - 1) */
		col = q->px - 1;
		row = q->py - 1;
		same = (q->px > q->cx) & (q->py > q->cy);
		ok = (int)(lt >> ((col < 0) | (row < 0) << 1)) & 1;
	} else if (k == MVW_B0) {                            /* (xPb + nPbW, yPb - 1) */
		/* the CTB above / above right; the CTB to the right; sameCb; z-scan order (the table read in range) */
		int up, right, zle;

		col = q->px + q->pw;
		row = q->py - 1;
		up = row < 0;
		right = col >= n;
		zle = mvw_z(nb, col & 15, row & 15) <= mvw_z(nb, q->px, q->py);
		same = (q->py > q->cy) & (col < q->cx + q->cn);
		ok = mvw_sel(mvw_sel(same | zle, 0, right), (int)(lt >> (2 | right << 2)) & 1, up);
		ok &= q->x + q->w < nb->pic_w;
	} else {                                             /* A0: (xPb - 1, yPb + nPbH) */
		/* the CTB row below; the left CTB; sameCb (but NxN partIdx 1); z-scan order */
		int below, left, zle, rule;

		col = q->px - 1;
		row = q->py + q->ph;
		below = row >= n;
		left = col < 0;
		zle = mvw_z(nb, col & 15, row & 15) <= mvw_z(nb, q->px, q->py);
		/* NxN partIdx 1 (6.4.2: not the third PU; made here, where A0 alone needs it) */
		rule = ((q->w << 1) == q->n_cb_s) & ((q->h << 1) == q->n_cb_s) & (q->part_idx == 1) &
		       (q->y_cb + q->h <= q->y + q->h) & (q->x_cb + q->w > q->x - 1);
		same = (q->px > q->cx) & (row < q->cy + q->cn);
		ok = mvw_sel(mvw_sel(mvw_sel(zle, !rule, same), (int)(lt >> 1) & 1, left), 0, below);
		ok &= q->y + q->h < nb->pic_h;
		row = mvw_sel(row, n - 1, below);                /* (read inside the window, not used) */
	}
	*ri_ = row + 1;
	*col_ = col;
	*same_ = same;
	return ok;
}

/* nb_motion for neighbour k (a constant) of q: its motion entry in the window, or none (NULL). Not intra,
   and decoded or in the coding block: (f4 & 3 | sameCb) == 1; with motion. */
MVW_INLINE const hevc_mvf *mvw_nb(const hevc_nb *nb, const mvw_pb *q, int k, const hevc_mvf *none)
{
	int ri, col, same;
	const int ok = mvw_pos(nb, q, k, &ri, &col, &same);
	const unsigned f = nb->f4[ri * HEVC_NBW_BS + 16 + col];
	const hevc_mvf *m = &nb->mvf[ri * HEVC_NBW_MS + 1 + col];
	const uint32_t okm = (0u - (uint32_t)ok) & (0u - (uint32_t)(((f & 3) | (unsigned)same) == 1)) &
	                     (0u - (uint32_t)((m->pred & 3) != 0));

	return mvw_pselm(none, m, okm);
}

/* cand_from_mvf: pred & 3, the unused lists' mv 0 and refIdx -1, bytes 10, 11, 13 .. 15 zero: the bytes kept (L0: mv
   bytes 0 .. 3 and refIdx byte 8, L1: 4 .. 7 and 9; pred byte 12 masked to its two bits) */
MVW_INLINE spe_u8 mvw_cand(const hevc_mvf *m)
{
	const spe_u8 def = { 0, 0, 0, 0, 0, 0, 0, 0, 0xFF, 0xFF, 0, 0, 0, 0, 0, 0 };
	const spe_u8 q = mvw_q(m);
	/* mvw_keep[m->pred & 3] from the pred byte splatted: the lanes of the lists in use (bits 1, 2), byte 12 its two
	   bits */
	const spe_u8 u = spe_cgt8u(spe_shuf(q, q, spe_splat8(12)) &
	                           (spe_u8){ 1, 1, 1, 1, 2, 2, 2, 2, 1, 2, 0, 0, 0, 0, 0, 0 }, spe_splat8(0));
	const spe_u8 k = u | (spe_u8){ 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 3, 0, 0, 0 };

	return spe_sel8(def, q, k) & (k | def);
}

/* same_motion of two normalised candidates: bytes 0 .. 9 (mv, refIdx) and 12 (pred) equal */
MVW_INLINE int mvw_same(spe_u8 a, spe_u8 b)
{
	return (spe_gather8(spe_ceq8(a, b)) & 0xFFC8u) == 0xFFC8u;
}

/* a candidate from its fields (temporal, combined, zero) */
MVW_INLINE spe_u8 mvw_make(int mv0x, int mv0y, int mv1x, int mv1y, int r0, int r1, unsigned pred)
{
	hevc_mvf t __attribute__((aligned(16)));

	memset(&t, 0, sizeof(t));
	t.mv[0][0] = (int16_t)mv0x;
	t.mv[0][1] = (int16_t)mv0y;
	t.mv[1][0] = (int16_t)mv1x;
	t.mv[1][1] = (int16_t)mv1y;
	t.ref_idx[0] = (int8_t)r0;
	t.ref_idx[1] = (int8_t)r1;
	t.pred = (uint8_t)pred;
	return mvw_q(&t);
}

/* per slice (hevc_mv_colmv_slice): the reference POCs of both lists as quadwords, their long-term marks and their DPB
   slots as bytes (AMVP's picks, merge's slots) */
static spe_u32 mvw_pocq[2][4] __attribute__((aligned(16)));
static spe_u8 mvw_ltq[2] __attribute__((aligned(16)));
static spe_u8 mvw_slotq[2] __attribute__((aligned(16)));

/* per slice (hevc_mv_colmv_slice): MaxNumMergeCand, clip3(1, 5, max_num_merge_cand) */
static int mvw_mmax;

/* TMVP (8.5.3.2.8, 8.5.3.2.9) as tmvp / col_mv above, with the slice's NoBackwardPredFlag (hevc_mv_colmv_slice) and
   the target's long-term mark and POC distance taken once for both collocated blocks */
static int mvw_nobwd;

MVW_INLINE int mvw_col_mv(const hevc_slice_ent *se, const hevc_colmv *cb, int X, int cur_lt, int cur_diff,
                          int16_t mv[2])
{
	const unsigned fl = cb->flags;
	/* listCol (as selects, no branches): L1 without L0, L0 without L1; with both X when NoBackwardPredFlag, else LN
	   with N = collocated_from_l0_flag (inferred 1 in P slices) */
	const int u0 = (fl & HEVC_COL_L0) != 0, u1 = (fl & HEVC_COL_L1) != 0;
	const int ln = mvw_sel(1, se->collocated_from_l0 != 0, se->type == HEVC_SLICE_B);
	const int lc = mvw_sel(1, mvw_sel(0, mvw_sel(ln, X, mvw_nobwd != 0), u1), u0);
	/* colPb coded in an intra prediction mode (or not coded); LongTermRefPic(currPic, currPb, refIdxLX, LX) !=
	   LongTermRefPic(ColPic, colPb, refIdxCol, listCol) */
	const int lt = (fl & (unsigned)mvw_sel(HEVC_COL_LT0, HEVC_COL_LT1, lc)) != 0;

	if (__builtin_expect(!(u0 | u1) | (lt != cur_lt), 0))
		return 0;
	{
		const int col_diff = cb->poc_diff[lc];           /* colPocDiff */

		if (cur_lt || col_diff == 0) {
			mv[0] = cb->mv[lc][0];
			mv[1] = cb->mv[lc][1];
		} else {
			mv_scale(mv, cb->mv[lc], col_diff, cur_diff);
		}
	}
	return 1;
}

static int mvw_tmvp(const hevc_mvctx *c, const hevc_nb *nb, int x, int y, int w, int h, int X, int ref_idx,
                    int16_t mv[2])
{
	const hevc_slice_ent *se = c->se;

	mv[0] = mv[1] = 0;
	if (!se->temporal_mvp || !nb->col_on)
		return 0;
	{
		const int cur_lt = ref_lt(se, X, ref_idx);
		const int cur_diff = c->cur_poc - ref_poc(se, X, ref_idx);   /* currPocDiff */
		const int xb = x + w, yb = y + h;

		/* 1. bottom right, inside the picture and in the CTB row of the prediction block; 2. centre */
		if (((y >> nb->log2_ctb) == (yb >> nb->log2_ctb)) & (yb < nb->pic_h) & (xb < nb->pic_w) &&
		    mvw_col_mv(se, hevc_nb_col(nb, xb, yb), X, cur_lt, cur_diff, mv))
			return 1;
		return mvw_col_mv(se, hevc_nb_col(nb, x + (w >> 1), y + (h >> 1)), X, cur_lt, cur_diff, mv);
	}
}

#define MVW_MER(xn, yn) (((q.x >> pml) == ((xn) >> pml)) & ((q.y >> pml) == ((yn) >> pml)))   /* (no branches) */

/* 8.5.3.2.2 step 10 and the output for the chosen candidate m (list[merge_idx]): nOrigPbW + nOrigPbH == 12 (8x4, 4x8,
   small) -> no bi-prediction (refIdxL1 -1, mvL1 0, pred 1, as in HM); the reference pictures' DPB slots in bytes 10,
   11: RefPicList0 / 1 [refIdx & 15] from the slice's tables, whose entry 15 is -1 (hevc_mv_colmv_slice) - a list not
   in use has refIdx -1, a list in use an index below 15 (num_ref_idx_active <= 15); bytes 13 .. 15 zero (memset in
   the Mac model) */
MVW_INLINE void mvw_merge_out(spe_u8 m, int small, hevc_mvf *out)
{
	const spe_u8 b3 = spe_ceq8(m, spe_splat8(3));       /* (byte 12: pred 3) */
	const spe_u8 m2 = spe_sel8(m, (spe_u8){ 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xFF, 0, 0, 1, 0, 0, 0 },
	                           spe_shuf(b3, b3, spe_splat8(12)) & spe_maskb(0x0F48u & (0u - (uint32_t)small)));
	const spe_u8 ix = (spe_shuf(m2, m2, (spe_u8){ 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 8, 9,
	                                              0x80, 0x80, 0x80, 0x80 }) & spe_splat8(15)) |
	                  (spe_u8){ 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x10, 0, 0, 0, 0 };

	mvw_store(out, spe_sel8(m2, spe_shuf(mvw_slotq[0], mvw_slotq[1], ix), spe_maskb(0x0030u)));
}

/* hevc_mv_merge's rare part, out of line: after the n spatial candidates of list (n < need), the temporal candidate
   (8.5.3.2.2 steps 2 - 4: refIdxLXCol 0, L1 in B slices only), the combined bi-predictive ones (8.5.3.2.4: B slices,
   1 < numOrigMergeCand < MaxNumMergeCand) and the zero ones (8.5.3.2.5: refIdx zeroIdx while zeroIdx < numRefIdx,
   then 0); the output as hevc_mv_merge's. (The spatial part, which ends most derivations, so calls nothing before its
   end and keeps no register across a call.) */
static __attribute__((noinline)) int mvw_merge_tail(const hevc_mvctx *c, int x, int y, int w, int h, spe_u8 *list,
                                                    int n, int need, int max, int small, hevc_mvf *out)
{
	const hevc_nb *const nb = &hevc_nbw;
	const hevc_slice_ent *se = c->se;
	const int is_b = se->type == HEVC_SLICE_B;
	spe_u8 m;

	{
		int16_t mv0[2] = { 0, 0 }, mv1[2] = { 0, 0 };
		const int f0 = mvw_tmvp(c, nb, x, y, w, h, 0, 0, mv0);
		const int f1 = is_b ? mvw_tmvp(c, nb, x, y, w, h, 1, 0, mv1) : 0;

		if (f0 || f1) {
			m = list[n++] = mvw_make(f0 ? mv0[0] : 0, f0 ? mv0[1] : 0, f1 ? mv1[0] : 0, f1 ? mv1[1] : 0, f0 ? 0 : -1,
			                         f1 ? 0 : -1, (unsigned)(f0 | f1 << 1));
			if (n == need)
				goto done;
		}
	}
	{
		const int n_orig = n;

		if (is_b && n_orig > 1 && n_orig < max) {
			for (int ci = 0; ci < n_orig * (n_orig - 1) && n < max; ci++) {
				const spe_u8 l0 = list[comb_l0[ci]], l1 = list[comb_l1[ci]];
				const int r0 = (int8_t)spe_byte(l0, 8), r1 = (int8_t)spe_byte(l1, 9);

				/* predFlagL0 of l0Cand, predFlagL1 of l1Cand, and a different picture or motion vector (l0's
				   bytes 0 .. 3 against l1's bytes 4 .. 7) */
				if ((spe_byte(l0, 12) & 1) && (spe_byte(l1, 12) & 2) &&
				    (ref_poc(se, 0, r0) != ref_poc(se, 1, r1) ||
				     (spe_gather8(spe_ceq8(l0, spe_rotq(l1, 4))) & 0xF000u) != 0xF000u)) {
					/* mvL0 / refIdxL0 of l0Cand, mvL1 / refIdxL1 of l1Cand, pred 3 */
					m = list[n++] = spe_sel8(spe_sel8(l1, l0, spe_maskb(0xF080u)), spe_splat8(3), spe_maskb(0x0008u));
					if (n == need)
						goto done;
				}
			}
		}
	}
	{
		const int num_ref_idx = is_b ? (se->num_ref[0] < se->num_ref[1] ? se->num_ref[0] : se->num_ref[1])
		                             : se->num_ref[0];

		for (int zi = 0;; zi++) {             /* (need <= max: the list reaches need) */
			const int r = zi < num_ref_idx ? zi : 0;

			m = list[n++] = mvw_make(0, 0, 0, 0, r, is_b ? r : -1, is_b ? 3u : 1u);
			if (n >= need)
				break;
		}
	}
done:
	mvw_merge_out(m, small, out);
	return 0;
}

int hevc_mv_merge(const hevc_mvctx *c, int x_cb, int y_cb, int n_cb_s, int x_pb, int y_pb, int n_pb_w, int n_pb_h,
                  int part_idx, int merge_idx, hevc_mvf *out)
{
	const hevc_nb *const nb = &hevc_nbw;
	/* MaxNumMergeCand (the slice's, clip3(1, 5, ..)), the list's first need entries (merge_idx + 1, at most max) */
	const int max = mvw_mmax, need = mvw_sel(max, merge_idx + 1, (unsigned)merge_idx < (unsigned)max);
	const int pml = nb->pml, small = n_pb_w + n_pb_h == 12;
	const spe_u8 zero = spe_splat8(0);
	spe_u8 list[5], ca1 = zero, cb1 = zero, m;
	const hevc_mvf *a1, *b1, *e;
	mvw_pb q;
	int n = 0;

	/* 8.5.3.2.2 singleMCLFlag: Log2ParMrgLevel > 2 and nCbS == 8 -> the merge candidate list of the 2Nx2N PU (pml is
	   the PPS's: the branch goes the same way through a picture but for 8x8 CUs) */
	if (__builtin_expect((pml > 2) & (n_cb_s == 8), 0)) {
		x_pb = x_cb;
		y_pb = y_cb;
		n_pb_w = n_pb_h = n_cb_s;
		part_idx = 0;
	}
	mvw_pb_set(&q, nb, x_cb, y_cb, n_cb_s, x_pb, y_pb, n_pb_w, n_pb_h, part_idx);
	/* 8.5.3.2.3 spatial candidates (see merge_list); m: the last one put in the list */
	a1 = mvw_nb(nb, &q, MVW_A1, NULL);
	a1 = mvw_psel(a1, NULL, MVW_MER(q.x - 1, q.y + q.h - 1) | ((q.part_idx == 1) & (q.h == n_cb_s) & (q.w < n_cb_s)));
	if (__builtin_expect(a1 != NULL, 1)) {
		list[n++] = m = ca1 = mvw_cand(a1);
		if (n == need)
			goto done;
	}
	b1 = mvw_nb(nb, &q, MVW_B1, NULL);
	b1 = mvw_psel(b1, NULL, MVW_MER(q.x + q.w - 1, q.y - 1) | ((q.part_idx == 1) & (q.w == n_cb_s) & (q.h < n_cb_s)));
	if (b1) {
		cb1 = mvw_cand(b1);
		if (!(a1 && mvw_same(ca1, cb1))) {
			list[n++] = m = cb1;
			if (n == need)
				goto done;
		}
	}
	e = mvw_psel(mvw_nb(nb, &q, MVW_B0, NULL), NULL, MVW_MER(q.x + q.w, q.y - 1));
	if (e) {
		const spe_u8 cb0 = mvw_cand(e);

		if (!(b1 && mvw_same(cb1, cb0))) {
			list[n++] = m = cb0;
			if (n == need)
				goto done;
		}
	}
	e = mvw_psel(mvw_nb(nb, &q, MVW_A0, NULL), NULL, MVW_MER(q.x - 1, q.y + q.h));
	if (e) {
		const spe_u8 ca0 = mvw_cand(e);

		if (!(a1 && mvw_same(ca1, ca0))) {
			list[n++] = m = ca0;
			if (n == need)
				goto done;
		}
	}
	e = mvw_psel(mvw_nb(nb, &q, MVW_B2, NULL), NULL, MVW_MER(q.x - 1, q.y - 1));
	if (e) {
		const spe_u8 cb2 = mvw_cand(e);

		if (!(a1 && mvw_same(ca1, cb2)) && !(b1 && mvw_same(cb1, cb2)) && n != 4) {
			list[n++] = m = cb2;
			if (n == need)
				goto done;
		}
	}
	return mvw_merge_tail(c, q.x, q.y, q.w, q.h, list, n, need, max, small, out);
done:
	mvw_merge_out(m, small, out);
	return 0;
}
#undef MVW_MER

/* AMVP's picks (pick_same, pick_scaled: 8.5.3.2.7 steps 6, 7 / 3, 5) for the five neighbours at once, one byte lane
   each (A0, A1, B0, B1, B2): its refIdx of each list indexes a byte table of the list's reference pictures - all ones
   where the POC is the target's (pick_same) / where the long-term mark is the target's (pick_scaled) - one shufb per
   list and table; then the first lane of A / of B that picks (tables: mvw_pocq, mvw_ltq). */

/* byte r all ones where RefPicListl[r] has POC tp (splatted) */
MVW_INLINE spe_u8 mvw_pocmatch(int l, spe_u32 tp)
{
	const spe_u8 pk = { 0, 4, 8, 12, 16, 20, 24, 28, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80 };
	const spe_u8 lo = spe_shuf(spe_u8_of32(spe_ceq32(mvw_pocq[l][0], tp)), spe_u8_of32(spe_ceq32(mvw_pocq[l][1], tp)), pk);
	const spe_u8 hi = spe_shuf(spe_u8_of32(spe_ceq32(mvw_pocq[l][2], tp)), spe_u8_of32(spe_ceq32(mvw_pocq[l][3], tp)), pk);

	return spe_shuf(lo, hi, (spe_u8){ 0, 1, 2, 3, 4, 5, 6, 7, 16, 17, 18, 19, 20, 21, 22, 23 });
}

/* the vector of list l of the motion entry's bytes qm (mv[l][0], mv[l][1]: bytes 4 l .. 4 l + 3) as a word, mv[l][0] in
   its high half */
MVW_INLINE uint32_t mvw_mvw(spe_u8 qm, int l)
{
#ifdef __SPU__
	return spe_word_at(spe_u32_of8(qm), 4 * l);
#else
	return (spe_byte(qm, 4 * l) | spe_byte(qm, 4 * l + 1) << 8) << 16 | (spe_byte(qm, 4 * l + 2) | spe_byte(qm, 4 * l + 3) << 8);
#endif
}

/* the word w (mv[0] << 16 | mv[1] & 0xFFFF) scaled as pick_scaled does: mv_scale with the candidate reference's POC
   distance (DiffPicOrderCnt(currPic, refPicListA[..]); 0, not in a valid stream, as 1: HM / ffmpeg) */
MVW_INLINE uint32_t mvw_scalew(const hevc_mvctx *c, uint32_t w, int l, int r, int target_diff)
{
	int16_t src[2], dst[2];
	int td = c->cur_poc - ref_poc(c->se, l, r);

	if (td == 0)
		td = 1;
	src[0] = (int16_t)(w >> 16);
	src[1] = (int16_t)w;
	if (td == target_diff) {
		dst[0] = src[0];
		dst[1] = src[1];
	} else {
		const int dsf = mv_dist_scale(td, target_diff);

		dst[0] = mv_scale_comp(dsf, src[0]);
		dst[1] = mv_scale_comp(dsf, src[1]);
	}
	return (uint32_t)(uint16_t)dst[0] << 16 | (uint16_t)dst[1];
}

/* the five neighbours of the last AMVP call's prediction block (q0 .. q4, cbits in word 0 of [6]) and its position
   (xPb << 16 | yPb, ~0: none; hevc_mv_colmv_slice clears it per slice segment): the second list of a bi-predicted
   block takes them again. (A prediction block's position is its alone in a picture, its L1 call follows its L0 call
   with no motion stored between: a list 1 call at the last call's position is that block's.) */
static spe_u8 mvw_aq[7] __attribute__((aligned(16)));   /* ([5]: zero, the lane of none; [6]: cbits) */
static uint32_t mvw_akey = ~0u;

/* AMVP's temporal candidate (8.5.3.2.6: Col when fewer than two spatial candidates, else zero), out of line: the rest
   of hevc_mv_amvp calls nothing */
static __attribute__((noinline)) int mvw_amvp_col(const hevc_mvctx *c, int x, int y, int w, int h, int X, int ref_idx,
                                                  int16_t mvp[2])
{
	int16_t mvc[2];

	(void)mvw_tmvp(c, &hevc_nbw, x, y, w, h, X, ref_idx, mvc);   /* (0, 0 when not available) */
	mvp[0] = mvc[0];
	mvp[1] = mvc[1];
	return 0;
}

int hevc_mv_amvp(const hevc_mvctx *c, int x_cb, int y_cb, int n_cb_s, int x_pb, int y_pb, int n_pb_w, int n_pb_h,
                 int part_idx, int list, int ref_idx, int mvp_flag, int16_t mvp[2])
{
	const hevc_nb *const nb = &hevc_nbw;
	const hevc_slice_ent *se = c->se;
	const int X = list & 1, Y = X ^ 1;
	const int target_poc = ref_poc(se, X, ref_idx);
	const int target_lt = ref_lt(se, X, ref_idx);
	const int target_diff = c->cur_poc - target_poc;         /* DiffPicOrderCnt(currPic, RefPicListX[refIdxLX]) */
	int fa, fb, n, ka, la, kb, lb, sca, scb;
	uint32_t wa = 0, wb = 0;
	spe_u8 q0, q1, q2, q3, q4;
	uint32_t cbits;
	mvw_pb q;

	const uint32_t key = (uint32_t)x_pb << 16 | (uint32_t)y_pb;

	if (__builtin_expect((key == mvw_akey) & X, 0)) {
		/* the second list of a bi-predicted block: the neighbours as its first call found them */
		q0 = mvw_aq[0];
		q1 = mvw_aq[1];
		q2 = mvw_aq[2];
		q3 = mvw_aq[3];
		q4 = mvw_aq[4];
		cbits = spe_word0(spe_u32_of8(mvw_aq[6]));
	} else {
		mvw_pb_set(&q, nb, x_cb, y_cb, n_cb_s, x_pb, y_pb, n_pb_w, n_pb_h, part_idx);
		/* 8.5.3.2.7, A: A0 (xPb - 1, yPb + nPbH), then A1 one sample above it; B: B0 (xPb + nPbW, yPb - 1), B1
		   (xPb + nPbW - 1, yPb - 1), B2 (xPb - 1, yPb - 1): lanes 0 .. 4. Their motion entries and their position
		   and f4 tests (as mvw_nb); bit 15 - k of cbits: neighbour k passed them */
#define MVW_LANE(k, kind, qk) do { \
			int ri_, col_, same_; \
			const int ok_ = mvw_pos(nb, &q, (kind), &ri_, &col_, &same_); \
			const unsigned f_ = nb->f4[ri_ * HEVC_NBW_BS + 16 + col_]; \
			qk = mvw_q(&nb->mvf[ri_ * HEVC_NBW_MS + 1 + col_]); \
			cbits |= (uint32_t)(ok_ & (((f_ & 3) | (unsigned)same_) == 1)) << (15 - (k)); \
		} while (0)
		cbits = 0;
		MVW_LANE(0, MVW_A0, q0);
		MVW_LANE(1, MVW_A1, q1);
		MVW_LANE(2, MVW_B0, q2);
		MVW_LANE(3, MVW_B1, q3);
		MVW_LANE(4, MVW_B2, q4);
#undef MVW_LANE
		mvw_aq[0] = q0;
		mvw_aq[1] = q1;
		mvw_aq[2] = q2;
		mvw_aq[3] = q3;
		mvw_aq[4] = q4;
		mvw_aq[6] = spe_u8_of32(spe_promote32(cbits));
		mvw_akey = key;
	}
	{
		const spe_u8 zero = spe_splat8(0), m15 = spe_splat8(15);
		spe_u8 u, r0, r1, pr, av, rx, ry, ux, uy, ltx, lty, sx, sy, lx, ly;
		uint32_t gs, gsx, gl, glx, sa, ca, sb, cb;
		int is_scaled;

		/* refIdxL0 (byte 8), refIdxL1 (9), pred (12) of the five: lanes 0 .. 4 */
		{
			const spe_u8 p2 = { 8, 24, 9, 25, 12, 28, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80 };
			const spe_u8 p4 = { 0, 1, 16, 17, 2, 3, 18, 19, 4, 5, 20, 21, 0x80, 0x80, 0x80, 0x80 };

			u = spe_shuf(spe_shuf(q0, q1, p2), spe_shuf(q2, q3, p2), p4);
		}
		r0 = spe_shuf(u, q4, (spe_u8){ 0, 1, 2, 3, 0x18, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80 });
		r1 = spe_shuf(u, q4, (spe_u8){ 4, 5, 6, 7, 0x19, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80 });
		pr = spe_shuf(u, q4, (spe_u8){ 8, 9, 10, 11, 0x1C, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80 });
		/* available: the tests above and motion (pred & 3) */
		av = spe_maskb(cbits) & spe_cgt8u(pr & spe_splat8(3), zero);
		is_scaled = (spe_gather8(av) & 0xC000u) != 0;    /* isScaledFlagLX: A0 or A1 available */
		rx = spe_sel8(r0, r1, spe_splat8(0u - (unsigned)X)) & m15;
		ry = spe_sel8(r1, r0, spe_splat8(0u - (unsigned)X)) & m15;
		ux = spe_cgt8u(pr & spe_splat8(1u << X), zero) & av;
		uy = spe_cgt8u(pr & spe_splat8(1u << Y), zero) & av;
		/* pick_same: the reference's POC is the target's; pick_scaled: its long-term mark is */
		{
			const spe_u32 tp = spe_splat32((uint32_t)target_poc);
			const spe_u8 smx = mvw_pocmatch(X, tp), smy = mvw_pocmatch(Y, tp);

			sx = spe_shuf(smx, smx, rx) & ux;
			sy = spe_shuf(smy, smy, ry) & uy;
		}
		ltx = mvw_ltq[X] ^ spe_splat8(target_lt ? 0u : 0xFFu);
		lty = mvw_ltq[Y] ^ spe_splat8(target_lt ? 0u : 0xFFu);
		lx = spe_shuf(ltx, ltx, rx) & ux;
		ly = spe_shuf(lty, lty, ry) & uy;
		gs = spe_gather8(sx | sy);                       /* bit 15 - k: lane k picks (LX or LY) */
		gsx = spe_gather8(sx);                           /* bit 15 - k: lane k picks LX */
		gl = spe_gather8(lx | ly);
		glx = spe_gather8(lx);
		/* A: the first of A0, A1 with an unscaled vector, else the first with a scaled one (bits 15, 14) */
		sa = gs & 0xC000u;
		ca = gl & 0xC000u;
		ka = (int)__builtin_clz((sa ? sa : ca) | 0x400u) - 16;
		la = mvw_sel(Y, X, (int)(((sa ? gsx : glx) << ka >> 15) & 1));
		fa = (sa | ca) != 0;
		sca = !sa & !target_lt;
		/* B: the first of B0, B1, B2 (bits 13 .. 11) */
		sb = gs & 0x3800u;
		cb = gl & 0x3800u;
		kb = (int)__builtin_clz(sb | 0x400u) - 16;
		lb = mvw_sel(Y, X, (int)((gsx << kb >> 15) & 1));
		fb = sb != 0;
		scb = 0;
		if (__builtin_expect(!is_scaled, 0)) {
			/* step 4: no A neighbour at all -> the unscaled B becomes A; step 5: B again, now with scaling */
			fa = fb;
			ka = kb;
			la = lb;
			sca = 0;
			kb = (int)__builtin_clz(cb | 0x400u) - 16;
			lb = mvw_sel(Y, X, (int)((glx << kb >> 15) & 1));
			fb = cb != 0;
			scb = !target_lt;
		}
		/* the vectors as words (lane 5: zero, when not found), scaled where pick_scaled found them */
		{
			/* (lane 5: mvw_aq[5], zero) */
			const spe_u8 qa = mvw_aq[ka], qb = mvw_aq[kb];

			wa = mvw_mvw(qa, la);
			wb = mvw_mvw(qb, lb);
			if (__builtin_expect(fa & sca, 0))
				wa = mvw_scalew(c, wa, la, (int8_t)spe_byte(qa, 8 + la), target_diff);
			if (__builtin_expect(fb & scb, 0))
				wb = mvw_scalew(c, wb, lb, (int8_t)spe_byte(qb, 8 + lb), target_diff);
		}
	}

	/* 8.5.3.2.6: mvpListLX = A, B (unless equal to A), Col while fewer than two, zero vectors up to two: index
	   mvp_lX_flag is a spatial candidate below n (index 0: A, else B; index 1: B), the temporal one (or zero) at n
	   (mvw_amvp_col, derived only then), zero above */
	{
		const int f = mvp_flag & 1, same = fa & (wa == wb);
		uint32_t w;

		n = fa + (fb & !same);
		if (__builtin_expect(f == n, 0))
			return mvw_amvp_col(c, x_pb, y_pb, n_pb_w, n_pb_h, X, ref_idx, mvp);
		w = (uint32_t)mvw_sel(0, mvw_sel(mvw_sel((int)wb, (int)wa, fa), (int)wb, f), f < n);
		mvp[0] = (int16_t)(w >> 16);
		mvp[1] = (int16_t)w;
	}
	return 0;
}
#endif /* HEVC_NB_WINDOW */

/* ---- the motion a picture keeps for TMVP ----------------------------------------------------------------------- */

static inline int16_t sat16(int v)
{
	return (int16_t)clip3(-32768, 32767, v);
}

#ifndef HEVC_NB_WINDOW
/* the TMVP motion of one 16x16 block from the motion m and the f4 flags of its top-left 4x4 block (8.5.3.2.8: that
   block stands for the whole 16x16 block), with the reference POCs and long-term marks of its slice se */
static void colmv_block(hevc_colmv *o, const hevc_mvf *m, unsigned f4, const hevc_slice_ent *se, int cur_poc)
{
	unsigned fl = 0;

	memset(o, 0, sizeof(*o));
	if (!(f4 & HEVC_F4_DECODED) || (f4 & HEVC_F4_INTRA) || !(m->pred & 3) || !se)
		return;                              /* intra or not decoded: flags 0 */
	for (int l = 0; l < 2; l++) {
		const int r = m->ref_idx[l];

		if (!(m->pred >> l & 1) || r < 0 || r >= HEVC_MAX_REFS)
			continue;
		o->mv[l][0] = m->mv[l][0];
		o->mv[l][1] = m->mv[l][1];
		/* DiffPicOrderCnt(this picture, RefPicListX[refIdx]) of the block's slice; a valid stream keeps it within
		   -2^15 .. 2^15 - 1 (8.3.1) */
		o->poc_diff[l] = sat16(cur_poc - se->ref_poc[l][r]);
		fl |= (l ? HEVC_COL_L1 : HEVC_COL_L0) | (se->ref_lt[l][r] ? (l ? HEVC_COL_LT1 : HEVC_COL_LT0) : 0u);
	}
	o->flags = (uint8_t)fl;
}

void hevc_mv_colmv_build(const hevc_picmaps *maps, int log2_ctb, int pic_w_ctb, int cur_poc, hevc_colmv *col,
                         int col_w, int col_h)
{
	for (int by = 0; by < col_h; by++)
		for (int bx = 0; bx < col_w; bx++) {
			hevc_colmv *o = &col[(size_t)by * (size_t)col_w + (size_t)bx];
			const int x4 = bx << 2, y4 = by << 2;
			size_t i;
			int si;

			if (x4 >= maps->w4 || y4 >= maps->h4) {
				memset(o, 0, sizeof(*o));
				continue;
			}
			i = (size_t)y4 * (size_t)maps->w4 + (size_t)x4;
			si = maps->ctb_slice[(size_t)((by << 4) >> log2_ctb) * (size_t)pic_w_ctb + (size_t)((bx << 4) >> log2_ctb)];
			colmv_block(o, &maps->mvf[i], maps->f4[i], si < 0 ? NULL : &maps->slices[si], cur_poc);
		}
}
#else
/* the window backend: after a CTB, the TMVP motion of its 16x16 blocks inside the picture (as hevc_mv_colmv_build
   gives it) into out[row * HEVC_NBW_COLO + column]; returns the columns per row (rows: hevc_mv_colmv_rows) */
static int hevc_mv_colmv_cols(const hevc_nb *nb, int col_w)
{
	const int c0 = nb->x_ctb >> 4, c = nb->ctb_size >> 4;

	return c0 + c <= col_w ? c : col_w - c0;
}

static int hevc_mv_colmv_rows(const hevc_nb *nb, int col_h)
{
	const int r0 = nb->y_ctb >> 4, r = nb->ctb_size >> 4;

	return r0 + r <= col_h ? r : col_h - r0;
}

/* colmv_block's values without its branches: per slice segment the bytes 8 .. 15 of hevc_colmv that list l with
   reference index r gives (poc_diff[l] in the struct's own byte order, its flags), so that a block is its motion's
   first 8 bytes masked by the lists in use, or-ed with one table entry per list in use */
static spe_u32 colw_tab[2][HEVC_MAX_REFS] __attribute__((aligned(16)));

static void hevc_mv_colmv_slice(const hevc_nb *nb, int cur_poc)
{
	for (int l = 0; l < 2; l++)
		for (int r = 0; r < HEVC_MAX_REFS; r++) {
			hevc_colmv o;

			memset(&o, 0, sizeof(o));
			o.poc_diff[l] = sat16(cur_poc - nb->se->ref_poc[l][r]);
			o.flags = (uint8_t)((l ? HEVC_COL_L1 : HEVC_COL_L0) | (nb->se->ref_lt[l][r] ? (l ? HEVC_COL_LT1 : HEVC_COL_LT0) : 0));
			memcpy(&colw_tab[l][r], &o, sizeof(o));
		}
	mvw_mmax = mvw_min(mvw_max(nb->se->max_num_merge_cand, 1), 5);
	mvw_akey = ~0u;                                      /* (AMVP: no neighbours kept from another segment) */
	/* NoBackwardPredFlag (no_backward_pred) */
	mvw_nobwd = 1;
	for (int l = 0; l < (nb->se->type == HEVC_SLICE_B ? 2 : 1); l++)
		for (int i = 0; i < nb->se->num_ref[l] && i < HEVC_MAX_REFS; i++)
			if (nb->se->ref_poc[l][i] > cur_poc)
				mvw_nobwd = 0;
	/* (the window build of AMVP: the slice's reference POCs and long-term marks) */
	for (int l = 0; l < 2; l++) {
		for (int r = 0; r < HEVC_MAX_REFS; r += 4)
			mvw_pocq[l][r >> 2] = (spe_u32){ (uint32_t)nb->se->ref_poc[l][r], (uint32_t)nb->se->ref_poc[l][r + 1],
			                                 (uint32_t)nb->se->ref_poc[l][r + 2], (uint32_t)nb->se->ref_poc[l][r + 3] };
		for (int r = 0; r < HEVC_MAX_REFS; r++) {
			mvw_ltq[l][r] = nb->se->ref_lt[l][r] ? 0xFF : 0;
			mvw_slotq[l][r] = (uint8_t)nb->se->ref_slot[l][r];
		}
		mvw_slotq[l][HEVC_MAX_REFS - 1] = 0xFF;          /* (no list in use reaches index 15: merge's -1) */
	}
}

/* After a CTB: per row of 16x16 blocks, the four blocks at once: their top-left 4x4 blocks' refIdxL0 / L1 and pred
   (bytes 8, 9, 12 of the motion entries) and f4 flags in byte lanes, the lists in use as byte masks (lane k: L0 of
   block k, lane 4 + k: its L1), then per block its motion's bytes of the lists in use or-ed with their table entries. */
/* block c of the row: bytes 0 .. 3 of its entry when L0 is in use, 4 .. 7 when L1 is, and the lists' table entries */
/* (the four blocks' values first, then their stores: a store could hit a later table load as far as GCC knows) */
#define COLMV_BLOCK(c, qc, v) do { \
	const uint32_t r0_ = spe_byte(g, (c)) & (HEVC_MAX_REFS - 1), r1_ = spe_byte(g, 4 + (c)) & (HEVC_MAX_REFS - 1); \
	const spe_u8 mm_ = spe_shuf(u, u, (spe_u8){ (c), (c), (c), (c), 4 + (c), 4 + (c), 4 + (c), 4 + (c), \
	                                            0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80 }); \
	const spe_u8 m0_ = spe_shuf(u, u, spe_splat8((c))), m1_ = spe_shuf(u, u, spe_splat8(4 + (c))); \
	(v) = ((qc) & mm_) | (mvw_q16(&colw_tab[0][r0_]) & m0_) | (mvw_q16(&colw_tab[1][r1_]) & m1_); \
	} while (0)

static void hevc_mv_colmv_ctb(const hevc_nb *nb, int cur_poc, int col_w, int col_h, hevc_colmv *out)
{
	const int nc = hevc_mv_colmv_cols(nb, col_w), nr = hevc_mv_colmv_rows(nb, col_h);

	(void)cur_poc;                           /* (in colw_tab) */
	for (int r = 0; r < nr; r++) {
		/* window row 4 r: f4 of columns 0 .. 15, the blocks' top-left entries at columns 0, 4, 8, 12 */
		const spe_u8 fr = mvw_q16(nb->f4 + (4 * r + 1) * HEVC_NBW_BS + 16);
		const hevc_mvf *m = &nb->mvf[(4 * r + 1) * HEVC_NBW_MS + 1];
		const spe_u8 q0 = mvw_q(m), q1 = mvw_q(m + 4), q2 = mvw_q(m + 8), q3 = mvw_q(m + 12);
		const spe_u8 p2 = { 8, 24, 9, 25, 12, 28, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80 };
		/* lanes 0 .. 3 refIdxL0 of the blocks, 4 .. 7 refIdxL1, 8 .. 11 pred */
		const spe_u8 g = spe_shuf(spe_shuf(q0, q1, p2), spe_shuf(q2, q3, p2),
		                          (spe_u8){ 0, 1, 16, 17, 2, 3, 18, 19, 4, 5, 20, 21, 0x80, 0x80, 0x80, 0x80 });
		const spe_u8 pr = spe_shuf(g, g, (spe_u8){ 8, 9, 10, 11, 8, 9, 10, 11, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80 });
		const spe_u8 f = spe_shuf(fr, fr, (spe_u8){ 0, 4, 8, 12, 0, 4, 8, 12, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80 });
		const spe_u8 bit = { 1, 1, 1, 1, 2, 2, 2, 2, 0, 0, 0, 0, 0, 0, 0, 0 };
		/* decoded, not intra; the list in use; its refIdx below HEVC_MAX_REFS */
		const spe_u8 u = spe_ceq8(f & spe_splat8(HEVC_F4_DECODED | HEVC_F4_INTRA), spe_splat8(HEVC_F4_DECODED)) &
		                 spe_cgt8u(pr & bit, spe_splat8(0)) & spe_cgt8u(spe_splat8(HEVC_MAX_REFS), g);
		uint8_t *o = (uint8_t *)(void *)&out[r * HEVC_NBW_COLO];
		spe_u8 v0, v1, v2, v3;

		COLMV_BLOCK(0, q0, v0);
		COLMV_BLOCK(1, q1, v1);
		COLMV_BLOCK(2, q2, v2);
		COLMV_BLOCK(3, q3, v3);
		mvw_store16(o, v0);
		if (nc > 1) {
			mvw_store16(o + 16, v1);
			if (nc > 2) {
				mvw_store16(o + 32, v2);
				if (nc > 3)
					mvw_store16(o + 48, v3);
			}
		}
	}
}
#undef COLMV_BLOCK
#endif
