/* TEE HEVC building block - made by hevc/baustein/make_baustein.sh from hevc/common/hevc_dbk.c; do not edit here: change the
   project's file and run the script again. */
/* TEE HEVC - deblocking of a reconstructed picture (8.7.2.5), pixel side.
 *
 * Input is the BS of every 4-sample luma edge segment on the 8x8 grid (hevc_filter_info.bs_v / bs_h, from the CTU
 * records; 0 also for every edge the slice / picture rules exclude), QpY per 4x4 block, the no-filter flag per 4x4
 * block (pcm with pcm_loop_filter_disabled_flag, cu_transquant_bypass_flag) and the slice of each CTB.
 *
 * Order (8.7.2.1): all vertical edges of the picture first, then all horizontal edges on the vertically filtered
 * samples. Within one direction the edges do not interact: a luma edge reads 4 and changes at most 3 samples on each
 * side and luma edges are 8 apart; a chroma edge reads 2 and changes 1 sample per side on an 8-sample chroma grid.
 * So the order of the edges inside one direction, and the order of the three planes, does not matter.
 *
 * Luma (8.7.2.5.3, 8.7.2.5.4, 8.7.2.5.6, 8.7.2.5.7): one decision per 4-line segment from its lines 0 and 3, then
 * strong or normal filtering line by line. qPL = (QpQ + QpP + 1) >> 1 from the CUs of q0,0 and p0,0, beta' and tC'
 * from Table 8-12 with the slice_beta_offset_div2 / slice_tc_offset_div2 of the slice containing q0,0.
 * Chroma (4:2:0, 8.7.2.5.5, 8.7.2.5.8): edges on the 8x8 chroma grid (every second luma edge) whose luma BS
 * (taken at the luma position of chroma line 0 of the 4-line chroma segment) is 2; QpC from Table 8-10 with
 * qPi = ((QpQ + QpP + 1) >> 1) + cQpPicOffset (pps_cb_qp_offset / pps_cr_qp_offset, the slice offsets are not used),
 * tC' with Q = Clip3(0, 53, QpC + 2 + (slice_tc_offset_div2 << 1)).
 * No-filter samples: nDp / nDq = 0 (luma) and p0' = p0 / q0' = q0 (chroma) for the side whose CU has the flag.
 *
 * 8-bit only (version 1): beta = beta', tC = tC', Clip1 = [0, 255]. Integer arithmetic, no allocation; right shifts
 * of negative values are arithmetic (the spec's ">>", and what clang / gcc / spu-gcc do). */
#include "hevc_filter.h"

#include <stddef.h>

/* Table 8-12: beta' for Q = 0..51 and tC' for Q = 0..53 */
static const uint8_t beta_tab[52] = {
	0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 20, 22, 24,
	26, 28, 30, 32, 34, 36, 38, 40, 42, 44, 46, 48, 50, 52, 54, 56, 58, 60, 62, 64
};
static const uint8_t tc_tab[54] = {
	0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 1, 1, 1, 1, 1, 2, 2, 2, 2, 3,
	3, 3, 3, 4, 4, 4, 5, 5, 6, 6, 7, 8, 9, 10, 11, 13, 14, 16, 18, 20, 22, 24
};

static inline int iabs(int v)
{
	return v < 0 ? -v : v;
}

static inline int clip3(int lo, int hi, int v)
{
	return v < lo ? lo : v > hi ? hi : v;
}

static inline uint8_t clip1(int v)
{
	return (uint8_t)(v < 0 ? 0 : v > 255 ? 255 : v);
}

/* Table 8-10 (ChromaArrayType 1): QpC as a function of qPi */
static inline int chroma_qp(int qpi)
{
	static const uint8_t tab[14] = { 29, 30, 31, 32, 33, 33, 34, 34, 35, 35, 36, 36, 37, 37 };   /* qPi 30..43 */

	if (qpi < 30)
		return qpi;
	if (qpi > 43)
		return qpi - 6;
	return tab[qpi - 30];
}

/* 8.7.2.5.6: dSam of one line; l points at q0 of the line, xs steps across the edge */
static inline int luma_dsam(const uint8_t *l, ptrdiff_t xs, int dpq, int beta, int tc)
{
	const int p0 = l[-xs], p3 = l[-4 * xs], q0 = l[0], q3 = l[3 * xs];

	return dpq < (beta >> 2) && iabs(p3 - p0) + iabs(q0 - q3) < (beta >> 3) && iabs(p0 - q0) < ((5 * tc + 1) >> 1);
}

/* one luma edge segment of 4 lines: 8.7.2.5.3 (dE, dEp, dEq) and 8.7.2.5.4 / 8.7.2.5.7 (filtering).
   q points at q0 of line 0; xs steps across the edge (p_i at -(i + 1) * xs, q_i at i * xs), ls to the next line.
   no_p / no_q: nDp / nDq forced to 0 (8.7.2.5.7, pcm / transquant bypass). */
static void luma_segment(uint8_t *q, ptrdiff_t xs, ptrdiff_t ls, int beta, int tc, int no_p, int no_q)
{
	const uint8_t *l3 = q + 3 * ls;
	const int dp0 = iabs(q[-3 * xs] - 2 * q[-2 * xs] + q[-xs]), dq0 = iabs(q[2 * xs] - 2 * q[xs] + q[0]);
	const int dp3 = iabs(l3[-3 * xs] - 2 * l3[-2 * xs] + l3[-xs]), dq3 = iabs(l3[2 * xs] - 2 * l3[xs] + l3[0]);
	const int dpq0 = dp0 + dq0, dpq3 = dp3 + dq3;
	const int side = (beta + (beta >> 1)) >> 3;
	int strong, dep, deq;

	if (dpq0 + dpq3 >= beta)
		return;                                          /* d >= beta: dE = 0, the segment is not filtered */
	strong = luma_dsam(q, xs, 2 * dpq0, beta, tc) && luma_dsam(l3, xs, 2 * dpq3, beta, tc);   /* dE = 2 */
	dep = dp0 + dp3 < side;                              /* dEp */
	deq = dq0 + dq3 < side;                              /* dEq */
	for (int k = 0; k < 4; k++, q += ls) {
		const int p0 = q[-xs], p1 = q[-2 * xs], p2 = q[-3 * xs], q0 = q[0], q1 = q[xs], q2 = q[2 * xs];

		if (strong) {
			const int p3 = q[-4 * xs], q3 = q[3 * xs], tc2 = 2 * tc;

			if (!no_p) {
				q[-xs] = (uint8_t)clip3(p0 - tc2, p0 + tc2, (p2 + 2 * p1 + 2 * p0 + 2 * q0 + q1 + 4) >> 3);
				q[-2 * xs] = (uint8_t)clip3(p1 - tc2, p1 + tc2, (p2 + p1 + p0 + q0 + 2) >> 2);
				q[-3 * xs] = (uint8_t)clip3(p2 - tc2, p2 + tc2, (2 * p3 + 3 * p2 + p1 + p0 + q0 + 4) >> 3);
			}
			if (!no_q) {
				q[0] = (uint8_t)clip3(q0 - tc2, q0 + tc2, (p1 + 2 * p0 + 2 * q0 + 2 * q1 + q2 + 4) >> 3);
				q[xs] = (uint8_t)clip3(q1 - tc2, q1 + tc2, (p0 + q0 + q1 + q2 + 2) >> 2);
				q[2 * xs] = (uint8_t)clip3(q2 - tc2, q2 + tc2, (p0 + q0 + q1 + 3 * q2 + 2 * q3 + 4) >> 3);
			}
		} else {
			int delta = (9 * (q0 - p0) - 3 * (q1 - p1) + 8) >> 4;

			if (iabs(delta) >= tc * 10)
				continue;                                /* nDp = nDq = 0 for this line */
			delta = clip3(-tc, tc, delta);
			if (!no_p) {
				q[-xs] = clip1(p0 + delta);
				if (dep)
					q[-2 * xs] = clip1(p1 + clip3(-(tc >> 1), tc >> 1, (((p2 + p0 + 1) >> 1) - p1 + delta) >> 1));
			}
			if (!no_q) {
				q[0] = clip1(q0 - delta);
				if (deq)
					q[xs] = clip1(q1 + clip3(-(tc >> 1), tc >> 1, (((q2 + q0 + 1) >> 1) - q1 - delta) >> 1));
			}
		}
	}
}

/* one chroma edge segment of 4 lines (8.7.2.5.8 per line); no_p / no_q per line */
static void chroma_segment(uint8_t *q, ptrdiff_t xs, ptrdiff_t ls, int tc, const uint8_t no_p[4],
                           const uint8_t no_q[4])
{
	for (int k = 0; k < 4; k++, q += ls) {
		const int p0 = q[-xs], p1 = q[-2 * xs], q0 = q[0], q1 = q[xs];
		const int delta = clip3(-tc, tc, (((q0 - p0) * 4) + p1 - q1 + 4) >> 3);

		if (!no_p[k])
			q[-xs] = clip1(p0 + delta);
		if (!no_q[k])
			q[0] = clip1(q0 - delta);
	}
}

/* the slice containing luma sample (x, y), NULL when its CTB has not been decoded */
static inline const hevc_slice_ent *slice_at(const hevc_filter_info *fi, const hevc_sps *sps,
                                             const hevc_slice_ent *slices, int x, int y)
{
	const int si = fi->ctb_slice[(y >> sps->log2_ctb) * sps->pic_w_ctb + (x >> sps->log2_ctb)];

	return si < 0 ? NULL : &slices[si];
}

/* tC of a chroma segment: QpY of the CUs of q0,0 / p0,0 (4x4 blocks bq / bp) */
static inline int chroma_tc(const hevc_filter_info *fi, int bq, int bp, int cqp_offset, const hevc_slice_ent *se)
{
	const int qpc = chroma_qp(((fi->qp4[bq] + fi->qp4[bp] + 1) >> 1) + cqp_offset);

	return tc_tab[clip3(0, 53, qpc + 2 + 2 * se->tc_offset_div2)];
}

/* luma segment parameters: beta and tC from qPL, bS and the q0,0 slice's offsets (8.7.2.5.3) */
static inline void luma_params(const hevc_filter_info *fi, int bq, int bp, int bs, const hevc_slice_ent *se,
                               int *beta, int *tc)
{
	const int qpl = (fi->qp4[bq] + fi->qp4[bp] + 1) >> 1;

	*beta = beta_tab[clip3(0, 51, qpl + 2 * se->beta_offset_div2)];
	*tc = tc_tab[clip3(0, 53, qpl + 2 * (bs - 1) + 2 * se->tc_offset_div2)];
}

void hevc_deblock(hevc_pic *pic, const hevc_filter_info *fi, const hevc_sps *sps, const hevc_pps *pps,
                  const hevc_slice_ent *slices)
{
	const int w4 = fi->w4, h4 = fi->h4, w8 = fi->w8, h8 = fi->h8;
	const int cw = sps->pic_w >> 1, ch = sps->pic_h >> 1;    /* 4:2:0 chroma planes */
	const int cqp_offset[3] = { 0, pps->cb_qp_offset, pps->cr_qp_offset };   /* cQpPicOffset */
	const ptrdiff_t ys = pic->stride[0];
	uint8_t *const py = pic->plane[0];
	const uint8_t *const nf = fi->nofilt4;

	/* ---- vertical edges: luma (x = 8, 16, ..; the picture's left edge x = 0 is never filtered) ---- */
	for (int y4 = 0; y4 < h4; y4++)
		for (int x8 = 1; x8 < w8; x8++) {
			const int bs = fi->bs_v[y4 * w8 + x8], x = x8 << 3, y = y4 << 2;
			const int bq = y4 * w4 + (x >> 2), bp = bq - 1;
			const hevc_slice_ent *se;
			int beta, tc;

			if (!bs || !(se = slice_at(fi, sps, slices, x, y)))
				continue;
			luma_params(fi, bq, bp, bs, se, &beta, &tc);
			luma_segment(py + y * ys + x, 1, ys, beta, tc, nf[bp], nf[bq]);
		}
	/* chroma: edges at chroma x = 8, 16, .. (luma x = 16, 32, ..), segments of 4 chroma rows; the BS of a segment
	   is the luma BS at the luma position of its first row (luma rows 2 * yc .. 2 * yc + 3) */
	for (int c = 1; c <= 2; c++) {
		const ptrdiff_t cs = pic->stride[c];
		uint8_t *const pc = pic->plane[c];

		for (int yc = 0; yc < ch; yc += 4)
			for (int xc = 8; xc < cw; xc += 8) {
				const int x = xc << 1, y = yc << 1;
				const int bq = (y >> 2) * w4 + (x >> 2), bp = bq - 1;
				const hevc_slice_ent *se;
				uint8_t no_p[4], no_q[4];

				if (fi->bs_v[(y >> 2) * w8 + (x >> 3)] != 2 || !(se = slice_at(fi, sps, slices, x, y)))
					continue;
				for (int k = 0; k < 4; k++) {    /* chroma row yc + k lies in luma row 2 * (yc + k) */
					const int b = ((y + 2 * k) >> 2) * w4 + (x >> 2);

					no_p[k] = nf[b - 1];
					no_q[k] = nf[b];
				}
				chroma_segment(pc + yc * cs + xc, 1, cs, chroma_tc(fi, bq, bp, cqp_offset[c], se), no_p, no_q);
			}
	}

	/* ---- horizontal edges: luma (y = 8, 16, ..) ---- */
	for (int y8 = 1; y8 < h8; y8++)
		for (int x4 = 0; x4 < w4; x4++) {
			const int bs = fi->bs_h[y8 * w4 + x4], x = x4 << 2, y = y8 << 3;
			const int bq = (y >> 2) * w4 + x4, bp = bq - w4;
			const hevc_slice_ent *se;
			int beta, tc;

			if (!bs || !(se = slice_at(fi, sps, slices, x, y)))
				continue;
			luma_params(fi, bq, bp, bs, se, &beta, &tc);
			luma_segment(py + y * ys + x, ys, 1, beta, tc, nf[bp], nf[bq]);
		}
	/* chroma: edges at chroma y = 8, 16, .., segments of 4 chroma columns */
	for (int c = 1; c <= 2; c++) {
		const ptrdiff_t cs = pic->stride[c];
		uint8_t *const pc = pic->plane[c];

		for (int yc = 8; yc < ch; yc += 8)
			for (int xc = 0; xc < cw; xc += 4) {
				const int x = xc << 1, y = yc << 1;
				const int bq = (y >> 2) * w4 + (x >> 2), bp = bq - w4;
				const hevc_slice_ent *se;
				uint8_t no_p[4], no_q[4];

				if (fi->bs_h[(y >> 3) * w4 + (x >> 2)] != 2 || !(se = slice_at(fi, sps, slices, x, y)))
					continue;
				for (int k = 0; k < 4; k++) {    /* chroma column xc + k lies in luma column 2 * (xc + k) */
					const int b = (y >> 2) * w4 + ((x + 2 * k) >> 2);

					no_p[k] = nf[b - w4];
					no_q[k] = nf[b];
				}
				chroma_segment(pc + yc * cs + xc, cs, 1, chroma_tc(fi, bq, bp, cqp_offset[c], se), no_p, no_q);
			}
	}
}
