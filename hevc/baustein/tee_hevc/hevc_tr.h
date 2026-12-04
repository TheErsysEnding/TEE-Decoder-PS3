/* TEE HEVC building block - made by hevc/baustein/make_baustein.sh from hevc/common/hevc_tr.h; do not edit here: change the
   project's file and run the script again. */
/* TEE HEVC - pixel side: scaling and transformation of one transform block (8.6.1 chroma QP mapping, 8.6.2 -
 * 8.6.4) and the picture construction prior to in-loop filtering (8.6.7). Dequantisation with flat or scaling-list
 * factors, inverse DCT 4 / 8 / 16 / 32 and DST 4x4 (partial butterflies, exactly equal to the matrix products of
 * 8.6.4.2), transform skip, transquant bypass. Version 1: 8-bit samples, 4:2:0, no RExt tools (no extended
 * precision, no rotation / RDPCM / cross-component prediction, transform skip for 4x4 blocks only).
 * Owner: leaf "recon". Integer arithmetic only, no allocation (meant for the SPU pixel program). */
#ifndef HEVC_TR_H
#define HEVC_TR_H

#include "hevc.h"

#define HEVC_TR_BITDEPTH 8                   /* BitDepthY = BitDepthC in version 1 */
#define HEVC_TR_COEFF_MIN (-32768)           /* CoeffMinY / CoeffMinC = -(1 << 15) */
#define HEVC_TR_COEFF_MAX 32767              /* CoeffMaxY / CoeffMaxC = (1 << 15) - 1 */

/* transMatrix of 8.6.4.2 for nTbS = 32, as hevc_tr_mat32[j][i]: coefficient (row of the forward transform) j,
   sample i. The matrix of an n-point transform is hevc_tr_mat32[j * (32 / n)][i], i, j < n. */
extern const int8_t hevc_tr_mat32[32][32];
/* transMatrix of 8.6.4.2 for trType 1 (DST, intra luma 4x4), same layout */
extern const int8_t hevc_tr_dst4[4][4];

/* Table 8-10 (ChromaArrayType 1): QpC as a function of qPi */
int hevc_tr_qpc_table(int qpi);

/* 8.6.1: Qp'Cb (offset = pps_cb_qp_offset + slice_cb_qp_offset) or Qp'Cr of a coding unit with luma QpY:
   qPi = Clip3(-QpBdOffsetC, 57, QpY + offset), qPC by Table 8-10, Qp'C = qPC + QpBdOffsetC (0 for 8 bit) */
int hevc_tr_chroma_qp(int qpy, int offset);

/* 8.6.3: the scaling factor array m[x][y] of a transform block (row-major, y * nTbS + x), or NULL when m = 16:
   scaling_list_enabled_flag 0, or transform skip with nTbS > 4. Otherwise ScalingFactor[sizeId][matrixId] of the
   PPS (pps_scaling_list_data_present_flag) or else of the SPS, sizeId = log2n - 2, matrixId = 3 * !intra + cidx
   (Table 7-4). */
const uint8_t *hevc_tr_factors(const hevc_sps *sps, const hevc_pps *pps, int log2n, int cidx, int intra, int ts);

/* 8.6.3: one scaled transform coefficient
   d = Clip3(coeffMin, coeffMax, ((level * m * levelScale[qP % 6] << (qP / 6)) + (1 << (bdShift - 1))) >> bdShift)
   with bdShift = BitDepth + Log2(nTbS) - 5; level is TransCoeffLevel (-32768 .. 32767), qP 0 .. 51. */
int hevc_tr_scale(int level, int m, int qp, int log2n);

/* 8.6.4.2 (trType 0) followed by steps 3 - 4 of 8.6.2: the residual r of an nTbS x nTbS block of scaled
   coefficients d, both row-major (index y * nTbS + x, x horizontal), nTbS = 1 << log2n (4 .. 32): the columns
   are transformed first, then g = Clip3(coeffMin, coeffMax, (e + 64) >> 7), then the rows, then
   r = (r + (1 << (bdShift - 1))) >> bdShift with bdShift = 20 - BitDepth. nzw / nzh: d is zero in every column
   x >= nzw and every row y >= nzh (1 .. nTbS; pass nTbS when unknown). r may not alias d. */
void hevc_tr_idct(int16_t *r, const int16_t *d, int log2n, int nzw, int nzh);
/* the same for trType 1: the 4x4 DST of intra luma 4x4 blocks */
void hevc_tr_idst4(int16_t *r, const int16_t *d);
/* 8.6.2 with transform_skip_flag 1 (4x4, version 1): r = ((d << 7) + (1 << (bdShift - 1))) >> bdShift */
void hevc_tr_tskip4(int16_t *r, const int16_t *d);
/* 8.6.7: recSamples = Clip1(predSamples + resSamples) for an nTbS x nTbS block (r row-major) */
void hevc_tr_add(uint8_t *dst, int stride, const int16_t *r, int log2n);

#endif
