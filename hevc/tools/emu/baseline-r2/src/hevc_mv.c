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

static void hevc_mv_tables(void)
{
	for (int td = -128; td < 128; td++)
		mv_tx[td + 128] = (int16_t)(td ? (16384 + ((td < 0 ? -td : td) >> 1)) / td : 0);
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

/* ---- temporal candidates (8.5.3.2.8, 8.5.3.2.9) ---------------------------------------------------------------- */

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

/* ---- merge mode (8.5.3.2.2 - 8.5.3.2.5) ------------------------------------------------------------------------ */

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

/* Table 8-6: l0CandIdx and l1CandIdx for combIdx 0..11 */
static const uint8_t comb_l0[12] = { 0, 1, 0, 2, 1, 2, 0, 3, 1, 3, 2, 3 };
static const uint8_t comb_l1[12] = { 1, 0, 2, 0, 2, 1, 3, 0, 3, 1, 3, 2 };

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

/* ---- motion vector prediction (8.5.3.2.6, 8.5.3.2.7) ---------------------------------------------------------- */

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
}

static void hevc_mv_colmv_ctb(const hevc_nb *nb, int cur_poc, int col_w, int col_h, hevc_colmv *out)
{
	const int nc = hevc_mv_colmv_cols(nb, col_w), nr = hevc_mv_colmv_rows(nb, col_h);
	const spe_u32 zero = spe_splat32(0);

	(void)cur_poc;                           /* (in colw_tab) */
	for (int r = 0; r < nr; r++)
		for (int c = 0; c < nc; c++) {
			/* the block's top-left 4x4 block: row 4 r, column 4 c of the window */
			const hevc_mvf *m = &nb->mvf[(4 * r + 1) * HEVC_NBW_MS + 1 + 4 * c];
			const unsigned f = nb->f4[(4 * r + 1) * HEVC_NBW_BS + 16 + 4 * c];
			const uint32_t ok = 0u - (uint32_t)((f & (HEVC_F4_DECODED | HEVC_F4_INTRA)) == HEVC_F4_DECODED);
			const uint32_t r0 = (uint8_t)m->ref_idx[0], r1 = (uint8_t)m->ref_idx[1], pred = m->pred;
			const uint32_t u0 = ok & (0u - (uint32_t)((pred & 1) && r0 < HEVC_MAX_REFS));
			const uint32_t u1 = ok & (0u - (uint32_t)((pred & 2) && r1 < HEVC_MAX_REFS));
			const spe_u32 mv = spe_sel32(zero, hevc_nbw_mvq(m), spe_maskw((u0 & 8) | (u1 & 4)));
			const spe_u32 t0 = spe_sel32(zero, colw_tab[0][r0 & (HEVC_MAX_REFS - 1)], spe_splat32(u0));
			const spe_u32 t1 = spe_sel32(zero, colw_tab[1][r1 & (HEVC_MAX_REFS - 1)], spe_splat32(u1));

			*(spe_u32 *)(void *)&out[r * HEVC_NBW_COLO + c] = mv | t0 | t1;
		}
}
#endif
