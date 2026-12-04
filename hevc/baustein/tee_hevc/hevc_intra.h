/* TEE HEVC building block - made by hevc/baustein/make_baustein.sh from hevc/common/hevc_intra.h; do not edit here: change the
   project's file and run the script again. */
/* TEE HEVC - pixel side: intra sample prediction of one transform block (8.4.4.2): the neighbouring samples and
 * their availability (8.4.4.2.1 with 6.4.1 and constrained_intra_pred), the substitution of unavailable samples
 * (8.4.4.2.2), the filtering of the neighbouring samples incl. strong intra smoothing (8.4.4.2.3), and the
 * prediction modes INTRA_PLANAR (8.4.4.2.4), INTRA_DC (8.4.4.2.5, with its edge filters) and INTRA_ANGULAR2 ..
 * INTRA_ANGULAR34 (8.4.4.2.6, with the boundary filters of modes 10 and 26).
 * Version 1: 8-bit samples, 4:2:0 (chroma neighbours are never filtered, no chroma edge filters),
 * disableIntraBoundaryFilter = 0 (no implicit RDPCM). Owner: leaf "recon". Integer arithmetic only, no allocation. */
#ifndef HEVC_INTRA_H
#define HEVC_INTRA_H

#include "hevc.h"
#include "hevc_avail.h"

#define HEVC_INTRA_PLANAR 0
#define HEVC_INTRA_DC     1
#define HEVC_INTRA_HOR    10                 /* INTRA_ANGULAR10 */
#define HEVC_INTRA_VER    26                 /* INTRA_ANGULAR26 */

/* what the pixel side keeps per 4x4 luma block of the current picture (picture-wide map, row-major, w4 per row) */
#define HEVC_M4_DECODED   0x01               /* reconstructed (prediction and residual) */
#define HEVC_M4_INTRA     0x02               /* CuPredMode == MODE_INTRA */

/* the neighbouring samples p[x][y] (8.4.4.2.1) of an nTbS x nTbS block, nTbS = 1 << log2n (4 .. 32), and their
   marks: left[1 + y] = p[-1][y], top[1 + x] = p[x][-1] for x, y = -1 .. 2 * nTbS - 1, so left[0] and top[0] both
   hold p[-1][-1] (likewise avl[0] = avt[0]); avl / avt: 1 = "available for intra prediction" */
typedef struct {
	uint8_t left[65], top[65];
	uint8_t avl[65], avt[65];
} hevc_intra_ref;

/* the state of the current picture that the availability of neighbouring samples depends on */
typedef struct {
	const hevc_avail *avail;                 /* 6.4.1: MinTbAddrZs, picture size */
	const uint32_t *ctb_slice_addr;          /* [pic_size_ctb] SliceAddrRs of each decoded CTB, else HEVC_NO_SLICE */
	const uint8_t *m4;                       /* [h4 * w4] HEVC_M4_* per 4x4 luma block */
	int w4;                                  /* pic_w / 4 */
	int constrained_intra_pred;              /* constrained_intra_pred_flag */
	int strong_intra_smoothing;              /* strong_intra_smoothing_enabled_flag */
} hevc_intra_ctx;

/* 8.4.4.2.1: the neighbouring samples of the block of component cidx at (x, y) (in that component's samples;
   for chroma xTbY = 2 * x), read from plane; each marked by 6.4.1 (z-scan order, slice, picture) and, with
   constrained_intra_pred, by CuPredMode of the neighbour. Returns 0, or HEVC_E_STATE when 6.4.1 calls a neighbour
   available that is not reconstructed yet (records out of decoding order). */
int hevc_intra_neighbours(const hevc_intra_ctx *c, const uint8_t *plane, int stride, int cidx, int x, int y,
                          int log2n, hevc_intra_ref *p);
/* 8.4.4.2.2: substitution of the samples marked unavailable */
void hevc_intra_substitute(hevc_intra_ref *p, int log2n);
/* 8.4.4.2.3: filtering of the neighbouring samples (filterFlag by mode and size, biIntFlag strong smoothing); in
   4:2:0 only for luma (cidx 0) */
void hevc_intra_filter(hevc_intra_ref *p, int log2n, int mode, int cidx, int strong_intra_smoothing);
/* 8.4.4.2.4 - 8.4.4.2.6: predSamples[x][y] into dst[y * stride + x] from the (substituted, filtered) samples */
void hevc_intra_predict(uint8_t *dst, int stride, const hevc_intra_ref *p, int log2n, int mode, int cidx);
/* the whole of 8.4.4.2 for one transform block: neighbours, substitution, filtering, prediction into plane at
   (x, y). Returns 0 or HEVC_E_STATE as hevc_intra_neighbours. */
int hevc_intra_tb(const hevc_intra_ctx *c, uint8_t *plane, int stride, int cidx, int x, int y, int log2n, int mode);

#endif
