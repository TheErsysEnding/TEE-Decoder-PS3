/* TEE HEVC building block - made by hevc/baustein/make_baustein.sh from hevc/common/hevc_recon.c; do not edit here: change the
   project's file and run the script again. */
/* TEE HEVC - pixel side: the record stream of a picture (hevc_rec.h) -> the picture before the in-loop filters, and
 * the side information of the loop filters (hevc_filter_info). See hevc_recon.h.
 *
 * Decoding order (8.4.1, 8.4.4.1, 8.5.1, 8.6): CTBs in raster order (no tiles), coding units in z-order inside the
 * CTB. Intra coding unit: for each transform unit in decoding order, the luma transform block is predicted
 * (8.4.4.2, IntraPredModeY of the prediction block that contains it) and reconstructed (8.6.2, 8.6.7), then the
 * chroma blocks of that transform unit (log2TrafoSize > 2: at (x0 / 2, y0 / 2), size log2TrafoSize - 1; for
 * log2TrafoSize == 2 the 4x4 chroma blocks of the parent 8x8 node after the luma of its 4th transform unit,
 * blkIdx 3) with IntraPredModeC. Each colour component predicts only from its own reconstructed samples, so this
 * interleaving equals the component-after-component order in which 8.4.1 describes it. Inter coding unit: the
 * prediction of every prediction unit (8.5.3.3, hevc_inter_pu), then the residual of every transform unit on top.
 * Skipped coding unit: the prediction only. PCM (8.4.1): the samples of the record, pcm_sample << (BitDepth -
 * PcmBitDepth) as the entropy side wrote them. cu_transquant_bypass_flag: the residual is TransCoeffLevel itself
 * (8.6.2).
 *
 * Strict: every CTU, CU, TU and coefficient record is checked against the format and the SPS / PPS / slice
 * (marker, counts, positions inside the CTB, coding units covering the CTB's part of the picture exactly in
 * z-order, transform units tiling their coding unit exactly in z-order, value ranges, no bytes left over). Any
 * violation returns HEVC_E_STATE with the first failure's text. */
#include "hevc_recon.h"

#include <stdlib.h>
#include <string.h>

#include "hevc_inter.h"
#include "hevc_intra.h"
#include "hevc_rec.h"
#include "hevc_tr.h"

typedef struct {
	const hevc_recon_ctx *rc;
	const hevc_sps *sps;
	const hevc_pps *pps;
	hevc_filter_info *fi;
	hevc_pic *cur;
	hevc_err *err;
	hevc_recr r;
	hevc_intra_ctx ic;                       /* neighbour state for intra prediction */
	uint8_t *m4;                             /* [h4 * w4] HEVC_M4_* of the current picture */
	uint32_t *ctb_slice_addr;                /* [pic_size_ctb] SliceAddrRs per decoded CTB (hevc_avail_zs) */
	int w4, h4;
	/* the current CTB */
	int ctb_addr, x_ctb, y_ctb, slice;
	const hevc_slice_ent *se;
	/* the current coding unit (x_cu, y_cu inside the CTB) */
	int x_cu, y_cu, log2_cb, pred, part, bypass, pcm, qp, qp_c[2];
	uint8_t mode_y[4], mode_c;
	/* one transform block */
	int16_t coef[32 * 32];
	int16_t res[32 * 32];
} rctx;

#define FAIL(c, ...) hevc_fail((c)->err, HEVC_E_STATE, __VA_ARGS__)

/* z-order index of a block from its coordinates in blocks (bit interleave, x in the even bits) */
static unsigned zorder(unsigned x, unsigned y)
{
	unsigned z = 0;

	for (int i = 0; i < 4; i++)
		z |= ((x >> i) & 1u) << (2 * i) | ((y >> i) & 1u) << (2 * i + 1);
	return z;
}

/* bytes left in the record stream (0 once a read went past its end) */
static size_t bytes_left(const hevc_recr *r)
{
	return !r->underflow && r->pos < r->size ? r->size - r->pos : 0;
}

/* flags of the 4x4 blocks of a luma area of the current picture */
static void set_m4(rctx *c, int x, int y, int w, int h, uint8_t set)
{
	for (int y4 = y >> 2; y4 < (y + h) >> 2; y4++)
		for (int x4 = x >> 2; x4 < (x + w) >> 2; x4++)
			c->m4[(size_t)y4 * c->w4 + x4] |= set;
}

/* ---- coefficient blocks and residuals (8.6.2) ---------------------------------------------------------------- */

/* one coefficient block of the record into c->coef: scaled (8.6.3) with factors m (NULL: 16) and qP, or for
   cu_transquant_bypass the levels themselves. nzw / nzh: columns / rows that can hold a nonzero value. */
static int read_coeffs(rctx *c, int cidx, int log2n, const uint8_t *m, int qp, int *nzw, int *nzh)
{
	hevc_recr *r = &c->r;
	const int n = 1 << log2n, sbw = n >> 2;
	const int n_sb = (int)hevc_recr_u8(r);
	uint64_t seen = 0;
	int max_x = 0, max_y = 0, count = 0;

	memset(c->coef, 0, sizeof(c->coef[0]) * (size_t)n * (size_t)n);
	if (n_sb < 1 || n_sb > sbw * sbw)
		return FAIL(c, "recon: CTB %d CU (%d,%d) cIdx %d %dx%d block: %d coded sub-blocks", c->ctb_addr,
		            c->x_ctb + c->x_cu, c->y_ctb + c->y_cu, cidx, n, n, n_sb);
	for (int i = 0; i < n_sb; i++) {
		const unsigned pos = hevc_recr_u8(r), mask = hevc_recr_u16(r);
		const int xs = (int)(pos & 7), ys = (int)((pos >> 3) & 7);
		const uint64_t bit = (uint64_t)1 << (ys * 8 + xs);

		if ((pos & 0xC0) || xs >= sbw || ys >= sbw || (seen & bit))
			return FAIL(c, "recon: CTB %d cIdx %d %dx%d block: sub-block position 0x%02x invalid or repeated",
			            c->ctb_addr, cidx, n, n, pos);
		seen |= bit;
		for (int b = 0; b < 16; b++) {
			int level, xc, yc;

			if (!(mask & (1u << b)))
				continue;
			level = hevc_recr_s16(r);
			if (level == 0)
				return FAIL(c, "recon: CTB %d cIdx %d %dx%d block: zero level marked significant", c->ctb_addr,
				            cidx, n, n);
			xc = xs * 4 + (b & 3);
			yc = ys * 4 + (b >> 2);
			c->coef[yc * n + xc] = (int16_t)(c->bypass ? level : hevc_tr_scale(level, m ? m[yc * n + xc] : 16, qp, log2n));
			if (xc > max_x)
				max_x = xc;
			if (yc > max_y)
				max_y = yc;
			count++;
		}
	}
	if (r->underflow)
		return FAIL(c, "recon: CTB %d: record ends inside a coefficient block", c->ctb_addr);
	if (count == 0)
		return FAIL(c, "recon: CTB %d cIdx %d %dx%d block: coded block flag set without a coefficient", c->ctb_addr,
		            cidx, n, n);
	*nzw = max_x + 1;
	*nzh = max_y + 1;
	return HEVC_OK;
}

/* 8.6.2 + 8.6.7: the residual of a coded transform block of component cidx at (x, y) (component samples) added to
   the prediction in the picture */
static int residual(rctx *c, int cidx, int x, int y, int log2n, int ts)
{
	const int intra = c->pred == HEVC_PRED_INTRA;
	const int qp = cidx ? c->qp_c[cidx - 1] : c->qp;          /* Qp'Y = QpY + QpBdOffsetY (0), Qp'Cb, Qp'Cr */
	const uint8_t *m = c->bypass ? NULL : hevc_tr_factors(c->sps, c->pps, log2n, cidx, intra, ts);
	uint8_t *dst = c->cur->plane[cidx] + (ptrdiff_t)y * c->cur->stride[cidx] + x;
	int nzw = 0, nzh = 0;
	const int rv = read_coeffs(c, cidx, log2n, m, qp, &nzw, &nzh);

	if (rv)
		return rv;
	if (c->bypass) {
		/* r = TransCoeffLevel */
		hevc_tr_add(dst, c->cur->stride[cidx], c->coef, log2n);
		return HEVC_OK;
	}
	if (ts)
		hevc_tr_tskip4(c->res, c->coef);
	else if (intra && cidx == 0 && log2n == 2)
		hevc_tr_idst4(c->res, c->coef);                       /* trType 1 */
	else
		hevc_tr_idct(c->res, c->coef, log2n, nzw, nzh);
	hevc_tr_add(dst, c->cur->stride[cidx], c->res, log2n);
	return HEVC_OK;
}

/* intra prediction of one transform block (component sample position) */
static int intra_tb(rctx *c, int cidx, int x, int y, int log2n, int mode)
{
	if (hevc_intra_tb(&c->ic, c->cur->plane[cidx], c->cur->stride[cidx], cidx, x, y, log2n, mode))
		return FAIL(c, "recon: CTB %d: intra block cIdx %d at (%d,%d) has a neighbour that z-scan order calls "
		            "available but is not reconstructed (records out of decoding order)", c->ctb_addr, cidx, x, y);
	return HEVC_OK;
}

/* ---- transform tree ------------------------------------------------------------------------------------------ */
static int read_tus(rctx *c)
{
	hevc_recr *r = &c->r;
	const hevc_sps *sps = c->sps;
	const int intra = c->pred == HEVC_PRED_INTRA;
	const int cb = 1 << c->log2_cb;
	const unsigned total = (unsigned)(cb >> 2) * (unsigned)(cb >> 2);
	const unsigned n_tu = hevc_recr_u16(r);
	unsigned run = 0;

	if (r->underflow || n_tu < 1 || n_tu > total)
		return FAIL(c, "recon: CTB %d CU (%d,%d) %dx%d: %u transform units", c->ctb_addr, c->x_ctb + c->x_cu,
		            c->y_ctb + c->y_cu, cb, cb, n_tu);
	for (unsigned t = 0; t < n_tu; t++) {
		const unsigned pos = hevc_recr_u8(r), fl = hevc_recr_u8(r);
		const int x0 = (int)(pos >> 4) * 4, y0 = (int)(pos & 15) * 4;   /* inside the CTB */
		const int log2 = (int)(fl >> 6) + 2, size = 1 << log2;
		const int cbf[3] = { (int)(fl >> 5) & 1, (int)(fl >> 4) & 1, (int)(fl >> 3) & 1 };
		const int ts[3] = { (int)(fl >> 2) & 1, (int)(fl >> 1) & 1, (int)fl & 1 };
		const int xa = c->x_ctb + x0, ya = c->y_ctb + y0;      /* in the picture */
		const int blk3 = log2 == 2 && (x0 & 4) && (y0 & 4);    /* 4th 4x4 of an 8x8 node */
		const int chroma = log2 > 2 || blk3;
		const int log2c = log2 > 2 ? log2 - 1 : 2;
		int rv;

		if (r->underflow)
			return FAIL(c, "recon: CTB %d: record ends inside a transform unit", c->ctb_addr);
		/* a leaf of the transform tree: MinTbLog2SizeY <= log2TrafoSize <= Min(MaxTbLog2SizeY, log2CbSize), aligned,
		   inside the coding unit, next in z-order (so the leaves tile the coding unit exactly, in decoding order) */
		if (log2 < sps->log2_min_tb || log2 > sps->log2_max_tb || log2 > c->log2_cb || (x0 & (size - 1)) ||
		    (y0 & (size - 1)) || x0 < c->x_cu || y0 < c->y_cu || x0 + size > c->x_cu + cb ||
		    y0 + size > c->y_cu + cb ||
		    zorder((unsigned)(x0 - c->x_cu) >> 2, (unsigned)(y0 - c->y_cu) >> 2) != run)
			return FAIL(c, "recon: CTB %d CU (%d,%d) %dx%d: transform unit %u at (%d,%d) size %d out of place",
			            c->ctb_addr, c->x_ctb + c->x_cu, c->y_ctb + c->y_cu, cb, cb, t, xa, ya, size);
		/* intra NxN: IntraSplitFlag forces the split, so each transform block lies inside one prediction block */
		if (intra && c->part == HEVC_PART_NxN && log2 >= c->log2_cb)
			return FAIL(c, "recon: CTB %d: transform unit %dx%d spans the NxN prediction blocks", c->ctb_addr, size,
			            size);
		/* chroma of a 4x4 split only in blkIdx 3; transform_skip_flag only for 4x4 blocks with a coded block,
		   transform_skip_enabled_flag and no cu_transquant_bypass (log2MaxTransformSkipSize = 2 in version 1) */
		for (int ci = 0; ci < 3; ci++) {
			const int bl = ci ? log2c : log2;

			if (ci && !chroma && (cbf[ci] || ts[ci]))
				return FAIL(c, "recon: CTB %d: chroma bits in 4x4 transform unit at (%d,%d) other than blkIdx 3",
				            c->ctb_addr, xa, ya);
			if (ts[ci] && (!cbf[ci] || !c->pps->transform_skip || bl != 2 || c->bypass))
				return FAIL(c, "recon: CTB %d: transform skip flag of cIdx %d at (%d,%d) not allowed", c->ctb_addr,
				            ci, xa, ya);
		}
		/* luma */
		if (intra) {
			int mode = c->mode_y[0];

			if (c->part == HEVC_PART_NxN)
				mode = c->mode_y[(x0 - c->x_cu >= cb / 2) + 2 * (y0 - c->y_cu >= cb / 2)];
			if ((rv = intra_tb(c, 0, xa, ya, log2, mode)))
				return rv;
		}
		if (cbf[0] && (rv = residual(c, 0, xa, ya, log2, ts[0])))
			return rv;
		/* chroma (4:2:0) */
		if (chroma) {
			const int xc = (log2 > 2 ? xa : xa - 4) >> 1, yc = (log2 > 2 ? ya : ya - 4) >> 1;

			for (int ci = 1; ci <= 2; ci++) {
				if (intra && (rv = intra_tb(c, ci, xc, yc, log2c, c->mode_c)))
					return rv;
				if (cbf[ci] && (rv = residual(c, ci, xc, yc, log2c, ts[ci])))
					return rv;
			}
		}
		set_m4(c, xa, ya, size, size, HEVC_M4_DECODED);
		run += (unsigned)(size >> 2) * (unsigned)(size >> 2);
	}
	if (run != total)
		return FAIL(c, "recon: CTB %d CU (%d,%d) %dx%d: transform units cover %u of %u 4x4 blocks", c->ctb_addr,
		            c->x_ctb + c->x_cu, c->y_ctb + c->y_cu, cb, cb, run, total);
	return HEVC_OK;
}

/* ---- prediction units of inter coding units ------------------------------------------------------------------ */
static int read_pus(rctx *c)
{
	hevc_recr *r = &c->r;
	const hevc_slice_ent *se = c->se;
	const int s = 1 << c->log2_cb, h = s >> 1, q = s >> 2;
	int pu[4][4], np = 0;                                     /* x, y, w, h inside the coding unit */

#define PU(px, py, pw, ph) (pu[np][0] = (px), pu[np][1] = (py), pu[np][2] = (pw), pu[np][3] = (ph), np++)
	switch (c->part) {                                    /* 7.4.9.5, Table 7-10 */
	case HEVC_PART_2Nx2N: PU(0, 0, s, s); break;
	case HEVC_PART_2NxN:  PU(0, 0, s, h); PU(0, h, s, h); break;
	case HEVC_PART_Nx2N:  PU(0, 0, h, s); PU(h, 0, h, s); break;
	case HEVC_PART_NxN:   PU(0, 0, h, h); PU(h, 0, h, h); PU(0, h, h, h); PU(h, h, h, h); break;
	case HEVC_PART_2NxnU: PU(0, 0, s, q); PU(0, q, s, s - q); break;
	case HEVC_PART_2NxnD: PU(0, 0, s, s - q); PU(0, s - q, s, q); break;
	case HEVC_PART_nLx2N: PU(0, 0, q, s); PU(q, 0, s - q, s); break;
	default:              PU(0, 0, s - q, s); PU(s - q, 0, q, s); break;   /* nRx2N */
	}
#undef PU
	for (int i = 0; i < np; i++) {
		const int dir = (int)hevc_recr_u8(r), ri = (int)hevc_recr_u8(r);
		const int xp = c->x_ctb + c->x_cu + pu[i][0], yp = c->y_ctb + c->y_cu + pu[i][1];
		const int wp = pu[i][2], hp = pu[i][3];
		int16_t mv[2][2] = { { 0, 0 }, { 0, 0 } };
		const hevc_pic *ref[2] = { NULL, NULL };
		int ref_idx[2] = { ri >> 4, ri & 15 };

		/* inter_pred_idc: PRED_L1 / PRED_BI only in B slices, no bi-prediction for 8x4 / 4x8 (8.5.3.2.2) */
		if (dir < 1 || dir > 3 || ((dir & 2) && se->type != HEVC_SLICE_B) || (dir == 3 && wp + hp == 12))
			return FAIL(c, "recon: CTB %d: prediction unit at (%d,%d) %dx%d with direction %d", c->ctb_addr, xp, yp,
			            wp, hp, dir);
		for (int l = 0; l < 2; l++) {
			int slot;

			if (!(dir & (1 << l))) {
				if (ref_idx[l] != 0)
					return FAIL(c, "recon: CTB %d: reference index of an unused list", c->ctb_addr);
				continue;
			}
			if (ref_idx[l] >= se->num_ref[l])
				return FAIL(c, "recon: CTB %d: prediction unit at (%d,%d): refIdxL%d %d of %d", c->ctb_addr, xp, yp,
				            l, ref_idx[l], se->num_ref[l]);
			slot = se->ref_slot[l][ref_idx[l]];
			if (slot < 0 || slot >= HEVC_MAX_DPB || !c->rc->dpb || !c->rc->dpb[slot] || c->rc->dpb[slot] == c->cur ||
			    c->rc->dpb[slot]->w != c->cur->w || c->rc->dpb[slot]->h != c->cur->h)
				return FAIL(c, "recon: CTB %d: prediction unit at (%d,%d): RefPicList%d[%d] (slot %d) is no usable "
				            "reference picture", c->ctb_addr, xp, yp, l, ref_idx[l], slot);
			ref[l] = c->rc->dpb[slot];
			mv[l][0] = (int16_t)hevc_recr_s16(r);
			mv[l][1] = (int16_t)hevc_recr_s16(r);
		}
		if (r->underflow)
			return FAIL(c, "recon: CTB %d: record ends inside a prediction unit", c->ctb_addr);
		hevc_inter_pu(c->cur, xp, yp, wp, hp, dir, (const int16_t (*)[2])mv, ref, ref_idx, se);
	}
	return HEVC_OK;
}

/* ---- coding units --------------------------------------------------------------------------------------------- */
/* 8.4.1, pcm_flag 1: SL[xCb + i][yCb + j] = pcm_sample_luma[nCbS * j + i] << (BitDepthY - PcmBitDepthY), chroma
   alike (Cb, then Cr); the record holds the shifted values, so their low bits must be zero */
static int read_pcm(rctx *c)
{
	hevc_recr *r = &c->r;
	const int s = 1 << c->log2_cb;

	if (bytes_left(r) < (size_t)s * s * 3 / 2)
		return FAIL(c, "recon: CTB %d: record ends inside PCM samples", c->ctb_addr);
	for (int ci = 0; ci < 3; ci++) {
		const int n = ci ? s >> 1 : s;
		const int x = (c->x_ctb + c->x_cu) >> (ci ? 1 : 0), y = (c->y_ctb + c->y_cu) >> (ci ? 1 : 0);
		const int pcm_depth = ci ? c->sps->pcm_bit_depth_c : c->sps->pcm_bit_depth;
		/* PcmBitDepth 1 .. BitDepth (7.4.3.2.1): these low bits are zero in every shifted sample */
		const unsigned low = pcm_depth >= 1 && pcm_depth <= 8 ? (1u << (8 - pcm_depth)) - 1 : 0xFFu;
		unsigned bits = 0;

		for (int j = 0; j < n; j++) {
			const uint8_t *src = r->buf + r->pos;

			for (int i = 0; i < n; i++)
				bits |= src[i];
			memcpy(c->cur->plane[ci] + (ptrdiff_t)(y + j) * c->cur->stride[ci] + x, src, (size_t)n);
			r->pos += (size_t)n;
		}
		if (bits & low)
			return FAIL(c, "recon: CTB %d: PCM sample of cIdx %d not a multiple of 1 << (8 - %d)", c->ctb_addr, ci,
			            pcm_depth);
	}
	return HEVC_OK;
}

static int read_cu(rctx *c, unsigned *z_end, unsigned *units)
{
	hevc_recr *r = &c->r;
	const hevc_sps *sps = c->sps;
	const hevc_pps *pps = c->pps;
	hevc_filter_info *fi = c->fi;
	const unsigned b0 = hevc_recr_u8(r), b1 = hevc_recr_u8(r);
	const int qp = (int)hevc_recr_u8(r);
	const int tree = (int)(b0 & 1);
	int size, xa, ya, nofilt, rv;
	unsigned z;

	c->pred = (int)(b0 >> 6);
	c->part = (int)((b0 >> 3) & 7);
	c->bypass = (int)((b0 >> 2) & 1);
	c->pcm = (int)((b0 >> 1) & 1);
	c->x_cu = (int)(b1 >> 5) * 8;
	c->y_cu = (int)((b1 >> 2) & 7) * 8;
	c->log2_cb = (int)(b1 & 3) + 3;
	c->qp = qp;
	size = 1 << c->log2_cb;
	xa = c->x_ctb + c->x_cu;
	ya = c->y_ctb + c->y_cu;
	if (r->underflow)
		return FAIL(c, "recon: CTB %d: record ends inside a coding unit header", c->ctb_addr);
	/* a leaf of the coding quadtree: MinCbLog2SizeY <= log2CbSize <= CtbLog2SizeY, aligned, inside the CTB and the
	   picture, after the previous coding unit in z-order */
	z = zorder((unsigned)c->x_cu >> 3, (unsigned)c->y_cu >> 3);
	if (c->log2_cb < sps->log2_min_cb || c->log2_cb > sps->log2_ctb || (c->x_cu & (size - 1)) ||
	    (c->y_cu & (size - 1)) || c->x_cu + size > sps->ctb_size || c->y_cu + size > sps->ctb_size ||
	    xa + size > sps->pic_w || ya + size > sps->pic_h || z < *z_end)
		return FAIL(c, "recon: CTB %d: coding unit at (%d,%d) size %d out of place", c->ctb_addr, xa, ya, size);
	*z_end = z + (unsigned)(size >> 3) * (unsigned)(size >> 3);
	*units += (unsigned)(size >> 3) * (unsigned)(size >> 3);
	/* syntax constraints the reconstruction depends on (7.3.8.5, 7.4.9.5) */
	if (c->pred > HEVC_PRED_SKIP || qp > 51 || (c->bypass && !pps->transquant_bypass) ||
	    (c->pred != HEVC_PRED_INTRA && c->se->type == HEVC_SLICE_I))
		return FAIL(c, "recon: CTB %d: coding unit at (%d,%d): pred %d qp %d bypass %d in slice type %d",
		            c->ctb_addr, xa, ya, c->pred, qp, c->bypass, c->se->type);
	if (c->pcm && (c->pred != HEVC_PRED_INTRA || c->part != HEVC_PART_2Nx2N || !sps->pcm ||
	               c->log2_cb < sps->log2_min_pcm || c->log2_cb > sps->log2_max_pcm || tree))
		return FAIL(c, "recon: CTB %d: PCM coding unit at (%d,%d) size %d not allowed", c->ctb_addr, xa, ya, size);
	if (c->pred == HEVC_PRED_INTRA && !c->pcm &&
	    (!tree || (c->part != HEVC_PART_2Nx2N && c->part != HEVC_PART_NxN) ||
	     (c->part == HEVC_PART_NxN && (c->log2_cb != sps->log2_min_cb || c->log2_cb <= sps->log2_min_tb))))
		return FAIL(c, "recon: CTB %d: intra coding unit at (%d,%d) size %d part %d tree %d", c->ctb_addr, xa, ya,
		            size, c->part, tree);
	if (c->pred == HEVC_PRED_INTER &&
	    ((c->part == HEVC_PART_NxN && (c->log2_cb != sps->log2_min_cb || c->log2_cb == 3)) ||
	     (c->part >= HEVC_PART_2NxnU && (!sps->amp || c->log2_cb == sps->log2_min_cb))))
		return FAIL(c, "recon: CTB %d: inter coding unit at (%d,%d) size %d part %d", c->ctb_addr, xa, ya, size,
		            c->part);
	if (c->pred == HEVC_PRED_SKIP && (c->part != HEVC_PART_2Nx2N || tree || c->pcm))
		return FAIL(c, "recon: CTB %d: skipped coding unit at (%d,%d) part %d tree %d", c->ctb_addr, xa, ya, c->part,
		            tree);
	c->qp_c[0] = hevc_tr_chroma_qp(qp, c->se->cb_qp_offset);
	c->qp_c[1] = hevc_tr_chroma_qp(qp, c->se->cr_qp_offset);

	/* filter info and the intra map of the coding unit's 4x4 blocks */
	nofilt = c->bypass || (c->pcm && sps->pcm_loop_filter_disabled);
	for (int y4 = ya >> 2; y4 < (ya + size) >> 2; y4++)
		for (int x4 = xa >> 2; x4 < (xa + size) >> 2; x4++) {
			const size_t i = (size_t)y4 * c->w4 + x4;

			fi->qp4[i] = (uint8_t)qp;
			fi->nofilt4[i] = (uint8_t)nofilt;
			c->m4[i] = c->pred == HEVC_PRED_INTRA ? HEVC_M4_INTRA : 0;
		}

	if (c->pcm) {
		if ((rv = read_pcm(c)))
			return rv;
	} else if (c->pred == HEVC_PRED_INTRA) {
		const int n = c->part == HEVC_PART_NxN ? 4 : 1;

		for (int i = 0; i < n; i++)
			c->mode_y[i] = (uint8_t)hevc_recr_u8(r);
		c->mode_c = (uint8_t)hevc_recr_u8(r);
		for (int i = 0; i < n; i++)
			if (c->mode_y[i] > 34)
				return FAIL(c, "recon: CTB %d: IntraPredModeY %d", c->ctb_addr, c->mode_y[i]);
		if (c->mode_c > 34 || r->underflow)
			return FAIL(c, "recon: CTB %d: IntraPredModeC %d", c->ctb_addr, c->mode_c);
		if ((rv = read_tus(c)))
			return rv;
	} else {
		if ((rv = read_pus(c)))
			return rv;
		if (tree && (rv = read_tus(c)))
			return rv;
	}
	set_m4(c, xa, ya, size, size, HEVC_M4_DECODED);
	return HEVC_OK;
}

/* ---- CTU records ---------------------------------------------------------------------------------------------- */
static int read_sao(rctx *c, hevc_sao_ctb *sao)
{
	hevc_recr *r = &c->r;
	const hevc_slice_ent *se = c->se;

	memset(sao, 0, sizeof(*sao));
	for (int ci = 0; ci < 3; ci++) {
		const int type = (int)hevc_recr_u8(r), param = (int)hevc_recr_u8(r);
		const int on = c->sps->sao && (ci ? se->sao_chroma : se->sao_luma);
		int8_t off[4];
		int bad = type > 2 || (type && !on) || (type == 0 && param) || (type == 1 && param > 31) ||
		          (type == 2 && param > 3) ||
		          (ci == 2 && (type != sao->type[1] || (type == 2 && param != sao->eo_class[1])));

		for (int i = 0; i < 4; i++) {
			off[i] = (int8_t)hevc_recr_u8(r);
			/* |SaoOffsetVal| <= (1 << (Min(bitDepth, 10) - 5)) - 1; edge offsets: 1, 2 >= 0, 3, 4 <= 0 (7.4.9.3.2) */
			if (off[i] > 7 || off[i] < -7 || (type == 0 && off[i]) || (type == 2 && (i < 2 ? off[i] < 0 : off[i] > 0)))
				bad = 1;
		}
		if (bad)
			return FAIL(c, "recon: CTB %d: SAO of cIdx %d invalid (type %d param %d offsets %d %d %d %d)",
			            c->ctb_addr, ci, type, param, off[0], off[1], off[2], off[3]);
		sao->type[ci] = (uint8_t)type;
		if (type == 1)
			sao->band_pos[ci] = (uint8_t)param;
		else if (type == 2)
			sao->eo_class[ci] = (uint8_t)param;
		memcpy(sao->offset[ci], off, 4);
	}
	return HEVC_OK;
}

/* the BS map of the CTB into fi->bs_v / bs_h (the CTB's own left and top edges included) */
static int read_bs(rctx *c)
{
	hevc_recr *r = &c->r;
	const hevc_sps *sps = c->sps;
	hevc_filter_info *fi = c->fi;
	const int s = sps->ctb_size;
	const size_t nbytes = hevc_rec_bs_bytes(sps->log2_ctb);
	const uint8_t *bs;
	int idx = 0;

	if (bytes_left(r) < nbytes)
		return FAIL(c, "recon: CTB %d: record ends inside the BS map", c->ctb_addr);
	bs = r->buf + r->pos;
	r->pos += nbytes;
	for (int dir = 0; dir < 2; dir++)                         /* 0: vertical edges, 1: horizontal edges */
		for (int e = 0; e < s / 8; e++)
			for (int j = 0; j < s / 4; j++, idx++) {
				const int v = (bs[idx >> 2] >> (6 - 2 * (idx & 3))) & 3;
				const int x = c->x_ctb + (dir ? 4 * j : 8 * e), y = c->y_ctb + (dir ? 8 * e : 4 * j);
				const int inside = x < sps->pic_w && y < sps->pic_h;

				/* BS 0 .. 2 (8.7.2.4); 0 outside the picture, on the picture edge and with deblocking off */
				if (v == 3 || (v && (!inside || (dir ? y : x) == 0 || c->se->deblocking_disabled)))
					return FAIL(c, "recon: CTB %d: BS %d of the %s edge segment at (%d,%d)", c->ctb_addr, v,
					            dir ? "horizontal" : "vertical", x, y);
				if (!inside)
					continue;
				if (dir)
					fi->bs_h[(size_t)(y >> 3) * fi->w4 + (x >> 2)] = (uint8_t)v;
				else
					fi->bs_v[(size_t)(y >> 2) * fi->w8 + (x >> 3)] = (uint8_t)v;
			}
	return HEVC_OK;
}

static int read_ctu(rctx *c, int k)
{
	hevc_recr *r = &c->r;
	const hevc_sps *sps = c->sps;
	const hevc_recon_ctx *rc = c->rc;
	unsigned marker, slice, addr, n_cu, reserved, z_end = 0, units = 0;
	int rv, need;

	c->ctb_addr = k;
	if (bytes_left(r) < HEVC_REC_CTU_HDR)
		return FAIL(c, "recon: CTU record %d of %d missing or truncated", k, sps->pic_size_ctb);
	marker = hevc_recr_u8(r);
	slice = hevc_recr_u8(r);
	addr = hevc_recr_u16(r);
	n_cu = hevc_recr_u8(r);
	reserved = hevc_recr_u8(r);
	if (marker != HEVC_REC_CTU || addr != (unsigned)k || reserved)
		return FAIL(c, "recon: CTU record %d: marker 0x%02x, ctb_addr_rs %u, reserved %u", k, marker, addr,
		            reserved);
	if ((int)slice >= rc->nslices || (int)slice < c->slice)
		return FAIL(c, "recon: CTB %d: slice index %u (of %d, previous %d)", k, slice, rc->nslices, c->slice);
	c->slice = (int)slice;
	c->se = &rc->slices[slice];
	if ((uint32_t)k < c->se->segment_addr || (uint32_t)k - c->se->segment_addr >= c->se->num_ctb ||
	    c->se->slice_addr_rs > c->se->segment_addr)
		return FAIL(c, "recon: CTB %d outside slice segment %u (CTBs %u + %u, SliceAddrRs %u)", k, slice,
		            c->se->segment_addr, c->se->num_ctb, c->se->slice_addr_rs);
	if (n_cu < 1 || n_cu > (unsigned)(sps->ctb_size / 8) * (unsigned)(sps->ctb_size / 8))
		return FAIL(c, "recon: CTB %d: %u coding units", k, n_cu);
	if ((rv = read_sao(c, &c->fi->sao[k])))
		return rv;
	c->ctb_slice_addr[k] = c->se->slice_addr_rs;
	c->fi->ctb_slice[k] = (int16_t)slice;
	c->x_ctb = (k % sps->pic_w_ctb) << sps->log2_ctb;
	c->y_ctb = (k / sps->pic_w_ctb) << sps->log2_ctb;
	for (unsigned i = 0; i < n_cu; i++)
		if ((rv = read_cu(c, &z_end, &units)))
			return rv;
	{
		const int w = sps->pic_w - c->x_ctb < sps->ctb_size ? sps->pic_w - c->x_ctb : sps->ctb_size;
		const int h = sps->pic_h - c->y_ctb < sps->ctb_size ? sps->pic_h - c->y_ctb : sps->ctb_size;

		need = (w >> 3) * (h >> 3);
	}
	if (units != (unsigned)need)
		return FAIL(c, "recon: CTB %d: coding units cover %u of %d 8x8 blocks", k, units, need);
	return read_bs(c);
}

int hevc_recon_picture(const hevc_recon_ctx *rc, const uint8_t *rec, size_t size, hevc_err *err)
{
	rctx *c;
	const hevc_sps *sps;
	hevc_filter_info *fi;
	int rv = HEVC_OK;

	if (!rc || !rc->sps || !rc->pps || !rc->avail || !rc->slices || rc->nslices < 1 || !rc->cur || !rc->fi || !rec)
		return hevc_fail(err, HEVC_E_STATE, "recon: incomplete context");
	sps = rc->sps;
	fi = rc->fi;
	if (sps->chroma_format_idc != 1 || sps->bit_depth != 8 || sps->bit_depth_c != 8)
		return hevc_fail(err, HEVC_E_UNSUPPORTED, "recon: chroma format %d, bit depth %d / %d (version 1: 4:2:0, 8 bit)",
		                 sps->chroma_format_idc, sps->bit_depth, sps->bit_depth_c);
	if ((sps->pic_w & 7) || (sps->pic_h & 7) || sps->log2_ctb < 4 || sps->log2_ctb > 6 || sps->log2_min_cb < 3 ||
	    sps->log2_min_tb < 2 || sps->log2_max_tb > 5 || sps->ctb_size != 1 << sps->log2_ctb ||
	    sps->pic_w_ctb != (sps->pic_w + sps->ctb_size - 1) >> sps->log2_ctb ||
	    sps->pic_h_ctb != (sps->pic_h + sps->ctb_size - 1) >> sps->log2_ctb ||
	    sps->pic_size_ctb != sps->pic_w_ctb * sps->pic_h_ctb)
		return hevc_fail(err, HEVC_E_STATE, "recon: SPS geometry %dx%d CTB %d", sps->pic_w, sps->pic_h, sps->ctb_size);
	if (rc->cur->w != sps->pic_w || rc->cur->h != sps->pic_h || !rc->cur->plane[0] || !rc->cur->plane[1] ||
	    !rc->cur->plane[2] || rc->avail->pic_w != sps->pic_w || rc->avail->pic_h != sps->pic_h ||
	    rc->avail->log2_ctb != sps->log2_ctb || rc->avail->log2_min_tb != sps->log2_min_tb)
		return hevc_fail(err, HEVC_E_STATE, "recon: picture %dx%d / availability %dx%d do not match the SPS %dx%d",
		                 rc->cur->w, rc->cur->h, rc->avail->pic_w, rc->avail->pic_h, sps->pic_w, sps->pic_h);
	if (fi->w4 != sps->pic_w >> 2 || fi->h4 != sps->pic_h >> 2 || fi->w8 != sps->pic_w >> 3 ||
	    fi->h8 != sps->pic_h >> 3 || !fi->bs_v || !fi->bs_h || !fi->qp4 || !fi->nofilt4 || !fi->ctb_slice || !fi->sao)
		return hevc_fail(err, HEVC_E_STATE, "recon: filter info %dx%d / %dx%d does not match the picture %dx%d",
		                 fi->w4, fi->h4, fi->w8, fi->h8, sps->pic_w, sps->pic_h);

	c = calloc(1, sizeof(*c));
	if (!c)
		return hevc_fail(err, HEVC_E_MEMORY, "recon: context");
	c->rc = rc;
	c->sps = sps;
	c->pps = rc->pps;
	c->fi = fi;
	c->cur = rc->cur;
	c->err = err;
	c->w4 = sps->pic_w >> 2;
	c->h4 = sps->pic_h >> 2;
	c->slice = 0;
	c->m4 = calloc((size_t)c->w4 * (size_t)c->h4, 1);
	c->ctb_slice_addr = malloc(sizeof(uint32_t) * (size_t)sps->pic_size_ctb);
	if (!c->m4 || !c->ctb_slice_addr) {
		rv = hevc_fail(err, HEVC_E_MEMORY, "recon: picture maps");
		goto out;
	}
	for (int i = 0; i < sps->pic_size_ctb; i++)
		c->ctb_slice_addr[i] = HEVC_NO_SLICE;
	c->ic.avail = rc->avail;
	c->ic.ctb_slice_addr = c->ctb_slice_addr;
	c->ic.m4 = c->m4;
	c->ic.w4 = c->w4;
	c->ic.constrained_intra_pred = rc->pps->constrained_intra_pred;
	c->ic.strong_intra_smoothing = sps->strong_intra_smoothing;
	hevc_recr_init(&c->r, rec, size);

	for (int k = 0; k < sps->pic_size_ctb && rv == HEVC_OK; k++)
		rv = read_ctu(c, k);
	if (rv == HEVC_OK && (c->r.underflow || c->r.pos != size))
		rv = FAIL(c, "recon: %zu bytes of records, %zu used", size, c->r.pos);
out:
	free(c->m4);
	free(c->ctb_slice_addr);
	free(c);
	return rv;
}

/* ---- (leaf 1.5.1) the CTB rows of a picture's records (hevc_px.h) -------------------------------------------------
   The walk follows hevc_rec.h's layout: per CTU the header (24 bytes), n_cu CU records, the BS map; per CU three bytes,
   then the intra modes (1 or 4 + 1), the PCM samples (CbSize^2 * 3 / 2) or the prediction units (2 bytes + 4 per list
   used), then, when a transform tree follows, u16 n_tu and the TU records: two bytes and one coefficient block per set
   cbf (u8 n_sb, then per sub-block u8 position, u16 mask and two bytes per set bit). Only counts and masks are read. */
static const uint8_t rw_npu[8] = { 1, 2, 2, 4, 2, 2, 2, 2 };   /* prediction units by part_mode (Table 7-10) */

int hevc_rec_row_offsets(const uint8_t *rec, size_t size, int log2_ctb, int pic_w_ctb, int pic_h_ctb, uint32_t *off,
                         hevc_err *err)
{
	const size_t bs_bytes = hevc_rec_bs_bytes(log2_ctb);
	const unsigned max_cu = 1u << (2 * (log2_ctb - 3));
	size_t p = 0;
	int k = 0;

/* (p <= size always holds: every step is checked before it is taken) */
#define RW_NEED(n) do { if (size - p < (size_t)(n)) goto short_rec; } while (0)
	if (log2_ctb < 4 || log2_ctb > 6 || pic_w_ctb < 1 || pic_h_ctb < 1 || size > 0xFFFFFFF0u)
		return hevc_fail(err, HEVC_E_STATE, "record rows: geometry CTB %d, %d x %d CTBs", 1 << log2_ctb, pic_w_ctb,
		                 pic_h_ctb);
	for (int r = 0; r < pic_h_ctb; r++)
		for (int c = 0; c < pic_w_ctb; c++, k++) {
			unsigned n_cu;

			if (c == 0)
				off[r] = (uint32_t)p;
			if (size - p < HEVC_REC_CTU_HDR || rec[p] != HEVC_REC_CTU || ((unsigned)rec[p + 2] << 8 | rec[p + 3]) !=
			    (unsigned)(k & 0xFFFF))
				return hevc_fail(err, HEVC_E_STATE, "record rows: CTU record %d missing at byte %zu of %zu", k, p, size);
			n_cu = rec[p + 4];
			if (n_cu < 1 || n_cu > max_cu)
				return hevc_fail(err, HEVC_E_STATE, "record rows: CTB %d with %u coding units", k, n_cu);
			p += HEVC_REC_CTU_HDR;
			for (unsigned i = 0; i < n_cu; i++) {
				unsigned b0, b1, pred, part;

				RW_NEED(3);
				b0 = rec[p];
				b1 = rec[p + 1];
				p += 3;
				pred = b0 >> 6;
				part = (b0 >> 3) & 7;
				if (b0 & 2) {                        /* PCM: the samples, no transform tree */
					const size_t s = (size_t)8 << (b1 & 3);

					RW_NEED(s * s * 3 / 2);
					p += s * s * 3 / 2;
					continue;
				}
				if (pred == HEVC_PRED_INTRA) {
					RW_NEED((part == HEVC_PART_NxN ? 4u : 1u) + 1u);
					p += (part == HEVC_PART_NxN ? 4u : 1u) + 1u;
				} else
					for (unsigned u = 0; u < (pred == HEVC_PRED_SKIP ? 1u : rw_npu[part]); u++) {
						unsigned n;

						RW_NEED(2);
						n = 2 + 4 * ((rec[p] & 1u) + ((rec[p] >> 1) & 1u));
						RW_NEED(n);
						p += n;
					}
				if (b0 & 1) {                        /* a transform tree */
					unsigned n_tu;

					RW_NEED(2);
					n_tu = (unsigned)rec[p] << 8 | rec[p + 1];
					p += 2;
					for (unsigned t = 0; t < n_tu; t++) {
						unsigned fl;

						RW_NEED(2);
						fl = rec[p + 1];
						p += 2;
						for (int ci = 0; ci < 3; ci++) {
							unsigned n_sb;

							if (!((fl >> (5 - ci)) & 1))
								continue;
							RW_NEED(1);
							n_sb = rec[p++];
							for (unsigned b = 0; b < n_sb; b++) {
								size_t n;

								RW_NEED(3);
								n = 3 + 2 * (size_t)__builtin_popcount((unsigned)rec[p + 1] << 8 | rec[p + 2]);
								RW_NEED(n);
								p += n;
							}
						}
					}
				}
			}
			RW_NEED(bs_bytes);
			p += bs_bytes;
		}
#undef RW_NEED
	if (p != size)
		return hevc_fail(err, HEVC_E_STATE, "record rows: %zu bytes of records, the CTUs end at %zu", size, p);
	off[pic_h_ctb] = (uint32_t)size;
	return HEVC_OK;
short_rec:
	return hevc_fail(err, HEVC_E_STATE, "record rows: the records end inside CTB %d (%zu bytes)", k, size);
}

/* ---- the PPU side of the SPU pixel program's job (hevc_pjob.h) ------------------------------------------------- */
#include "hevc_pjob.h"

int hevc_pjob_prepare(hevc_pjob *j, const hevc_pixel_job *pj, const hevc_pjob_mem *m, hevc_err *err)
{
	const hevc_sps *sps = pj->sps;
	const hevc_pps *pps = pj->pps;
	const hevc_pic *cur = pj->cur;

	if (sps->chroma_format_idc != 1 || sps->bit_depth != 8 || sps->bit_depth_c != 8)
		return hevc_fail(err, HEVC_E_UNSUPPORTED, "pixel job: chroma format %d, bit depth %d / %d",
		                 sps->chroma_format_idc, sps->bit_depth, sps->bit_depth_c);
	if (sps->log2_ctb < 4 || sps->log2_ctb > 6 || sps->pic_w > HEVC_MAX_W || sps->pic_h > HEVC_MAX_H ||
	    (sps->pic_w & 7) || (sps->pic_h & 7) || sps->pic_w < 8 || sps->pic_h < 8)
		return hevc_fail(err, HEVC_E_UNSUPPORTED, "pixel job: picture %dx%d with CTB %d", sps->pic_w, sps->pic_h,
		                 sps->ctb_size);
	if (pj->nslices < 1 || pj->nslices > HEVC_MAX_SLICES || pj->rec_size > 0xFFFFFFF0u || !m->ea ||
	    cur->w != sps->pic_w || cur->h != sps->pic_h)
		return hevc_fail(err, HEVC_E_STATE, "pixel job: %d slices, %zu record bytes, picture %dx%d", pj->nslices,
		                 pj->rec_size, cur->w, cur->h);
	memset(j, 0, sizeof(*j));
	j->magic = HEVC_PJOB_MAGIC;
	j->version = HEVC_PJOB_VERSION;
	j->seq = m->seq;
	j->flags = m->flags;
	j->pic_w = (uint16_t)sps->pic_w;
	j->pic_h = (uint16_t)sps->pic_h;
	j->pic_w_ctb = (uint16_t)sps->pic_w_ctb;
	j->pic_h_ctb = (uint16_t)sps->pic_h_ctb;
	j->log2_ctb = (uint8_t)sps->log2_ctb;
	j->log2_min_cb = (uint8_t)sps->log2_min_cb;
	j->log2_min_tb = (uint8_t)sps->log2_min_tb;
	j->log2_max_tb = (uint8_t)sps->log2_max_tb;
	j->pcm = (uint8_t)sps->pcm;
	j->pcm_bit_depth = (uint8_t)sps->pcm_bit_depth;
	j->pcm_bit_depth_c = (uint8_t)sps->pcm_bit_depth_c;
	j->pcm_loop_filter_disabled = (uint8_t)sps->pcm_loop_filter_disabled;
	j->log2_min_pcm = (uint8_t)sps->log2_min_pcm;
	j->log2_max_pcm = (uint8_t)sps->log2_max_pcm;
	j->amp = (uint8_t)sps->amp;
	j->transform_skip = (uint8_t)pps->transform_skip;
	j->transquant_bypass = (uint8_t)pps->transquant_bypass;
	j->constrained_intra_pred = (uint8_t)pps->constrained_intra_pred;
	j->strong_intra_smoothing = (uint8_t)sps->strong_intra_smoothing;
	j->sao = (uint8_t)sps->sao;
	j->scaling = (uint8_t)sps->scaling_list_enabled;
	j->pps_cb_qp_offset = (int8_t)pps->cb_qp_offset;
	j->pps_cr_qp_offset = (int8_t)pps->cr_qp_offset;
	j->row0 = 0;
	j->row1 = (uint16_t)sps->pic_h_ctb;
	j->nslices = (uint32_t)pj->nslices;
	j->pic_seq = m->pic_seq;
	j->rec_ea = m->rec_ea;
	j->rec_off = 0;
	j->rec_size = (uint32_t)pj->rec_size;
	j->rec_dma = (uint32_t)((pj->rec_size + 15) & ~(size_t)15);
	j->slices_ea = m->slices_ea;
	j->inter_ea = m->inter_ea;
	j->carry_ea = m->carry_ea;
	j->result_ea = m->result_ea;
	j->cur_prog_ea = m->cur_prog_ea;
	j->above_prog_ea = 0;
	if (j->scaling) {
		if (!m->scaling)
			return hevc_fail(err, HEVC_E_STATE, "pixel job: no room for the scaling factors");
		*m->scaling = pps->scaling_list_present ? pps->scaling : sps->scaling;
		j->scaling_ea = m->scaling_ea;
	}
	for (int i = 0; i < pj->nslices; i++) {
		const hevc_slice_ent *se = &pj->slices[i];
		hevc_pslice *ps = &m->slices[i];
		hevc_pinter *pi = &m->inter[i];

		memset(ps, 0, sizeof(*ps));
		ps->slice_addr_rs = se->slice_addr_rs;
		ps->type = se->type;
		ps->sao = (uint8_t)((sps->sao && se->sao_luma ? 1 : 0) | (sps->sao && se->sao_chroma ? 2 : 0));
		ps->lf_across = se->lf_across_slices;
		ps->beta_offset_div2 = se->beta_offset_div2;
		ps->tc_offset_div2 = se->tc_offset_div2;
		ps->cb_qp_offset = se->cb_qp_offset;
		ps->cr_qp_offset = se->cr_qp_offset;
		memset(pi, 0, sizeof(*pi));
		pi->num_ref[0] = se->num_ref[0];
		pi->num_ref[1] = se->num_ref[1];
		pi->wp = se->wp;
		pi->luma_log2_wd = se->luma_log2_wd;
		pi->chroma_log2_wd = se->chroma_log2_wd;
		memcpy(pi->ref_slot, se->ref_slot, sizeof(pi->ref_slot));
		memcpy(pi->luma_w, se->luma_w, sizeof(pi->luma_w));
		memcpy(pi->luma_o, se->luma_o, sizeof(pi->luma_o));
		memcpy(pi->chroma_w, se->chroma_w, sizeof(pi->chroma_w));
		memcpy(pi->chroma_o, se->chroma_o, sizeof(pi->chroma_o));
	}
	for (int c = 0; c < 3; c++) {
		j->cur[c].ea = m->ea(cur->plane[c]);
		j->cur[c].stride = (uint32_t)cur->stride[c];
	}
	for (int s = 0; s < HEVC_MAX_DPB; s++) {
		const hevc_pic *r = pj->dpb ? pj->dpb[s] : NULL;

		if (!r || r == cur || r->w != cur->w || r->h != cur->h || !r->plane[0])
			continue;
		for (int c = 0; c < 3; c++) {
			j->ref[s].plane[c].ea = m->ea(r->plane[c]);
			j->ref[s].plane[c].stride = (uint32_t)r->stride[c];
		}
	}
	return HEVC_OK;
}

int hevc_pjob_finish(const hevc_pres *r, const hevc_pjob *j, hevc_err *err)
{
	if (r->magic != HEVC_PRES_MAGIC || r->seq != j->seq)
		return hevc_fail(err, HEVC_E_STATE, "pixel job %u: no result (magic %08x, seq %u)", j->seq, r->magic, r->seq);
	if (r->status != HEVC_PRES_OK) {
		char msg[sizeof(r->msg) + 1];

		memcpy(msg, r->msg, sizeof(r->msg));
		msg[sizeof(r->msg)] = 0;
		return hevc_fail(err, r->code ? r->code : HEVC_E_STATE, "SPU pixel program: status %u: %s", r->status, msg);
	}
	return HEVC_OK;
}
