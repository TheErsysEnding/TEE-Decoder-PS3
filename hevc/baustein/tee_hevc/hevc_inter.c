/* TEE HEVC building block - made by hevc/baustein/make_baustein.sh from hevc/common/hevc_inter.c; do not edit here: change the
   project's file and run the script again. */
/* TEE HEVC - inter prediction samples (ITU-T H.265 8.5.3.3) for HEVC Main: 8-bit samples, 4:2:0.
 *
 * hevc_inter_pu() makes the prediction samples of one prediction block (8.5.3.3.1):
 *   8.5.3.3.3  fractional sample interpolation, for each list X with predFlagLX: predSamplesLX of luma (nPbW x nPbH,
 *              8-tap filter, 8.5.3.3.3.2) and of Cb and Cr (nPbW / 2 x nPbH / 2, 4-tap filter, 8.5.3.3.3.3) at the
 *              clauses' intermediate precision (a full-sample position gives sample << 6), from the reference picture
 *              of that list (8.5.3.3.3.1 gives the full-sample and fractional positions)
 *   8.5.3.3.4  weighted sample prediction of each colour component: default (8.5.3.3.4.2) or, when the slice has
 *              weightedPredFlag set (se->wp), explicit (8.5.3.3.4.3); the final 8-bit samples go into dst
 *
 * Reference samples outside the reference picture: the clauses clip every reference coordinate to the picture
 * (xAi = Clip3( 0, pic_width_in_luma_samples - 1, xIntL + i - 3 ), the same for y and, with the size of the chroma
 * plane, for xBi / yBi), which equals extending the picture with copies of its edge samples. fetch() copies the
 * reference samples a block needs, the filter margins included, into a local array at those clipped coordinates;
 * the filters then read that array only. (On the SPU the copy is the DMA of the reference area.)
 *
 * Value ranges at 8 bits (interpolation shift1 = 0): the first (horizontal) stage of the two-stage case gives
 * -6120 .. 22440 for luma and -2550 .. 18870 for chroma and is kept in 16 bits. predSamplesLX reach -16830 .. 33150
 * for luma (both fractions 2 on a 0 / 255 pattern that matches the tap signs), which does not fit 16 bits, so they
 * are kept in 32 bits (a 16-bit port can store predSample - 8192 instead, as HM does).
 *
 * Integer arithmetic only, fixed-size buffers on the stack (a prediction block is at most 64x64 because CtbSizeY
 * <= 64), no allocation. ">>" of a negative value is relied on to be the arithmetic shift of 5.7 (floor), as clang,
 * gcc and spu-gcc implement it; "<<" of a value that may be negative is written as a multiplication (C leaves it
 * undefined), and "& 3" / "& 7" of a negative vector component works on its two's complement form as in 5.7. */
#include "hevc_inter.h"

#include <stddef.h>

#define MAX_PB      64                                         /* nPbW, nPbH <= 64 */
#define BIT_DEPTH   8                                          /* BitDepthY = BitDepthC = 8 (Main) */
#define PIXEL_MAX   ((1 << BIT_DEPTH) - 1)

/* 8.5.3.3.3.2 / 8.5.3.3.3.3 (one set for luma and chroma because BitDepthY = BitDepthC) */
#define IP_SHIFT1   (BIT_DEPTH - 8 < 4 ? BIT_DEPTH - 8 : 4)     /* shift1 = Min( 4, BitDepth - 8 ) = 0 */
#define IP_SHIFT2   6                                          /* shift2 = 6 */
#define IP_SHIFT3   (14 - BIT_DEPTH > 2 ? 14 - BIT_DEPTH : 2)   /* shift3 = Max( 2, 14 - BitDepth ) = 6 */

/* 8.5.3.3.4.2 / 8.5.3.3.4.3 */
#define WP_SHIFT1   (14 - BIT_DEPTH)                           /* shift1 = 14 - bitDepth = 6 */
#define WP_SHIFT2   (15 - BIT_DEPTH)                           /* shift2 = 15 - bitDepth = 7 */
#if WP_SHIFT1 < 1
#error "offset1 = 1 << ( shift1 - 1 ) needs shift1 >= 1 (bit depths below 14)"
#endif

/* filter taps: luma i = 0..7 at xIntL + i - 3, chroma i = 0..3 at xIntC + i - 1 (the same in y) */
#define L_TAPS      8
#define C_TAPS      4
#define BLK         (MAX_PB + L_TAPS - 1)                      /* row stride of the fetched reference block */

/* Table 8-11: luma interpolation filter coefficients fL[ p ][ i ] for the quarter-sample positions p = 1..3 */
static const int8_t f_l[4][L_TAPS] = {
	{ 0, 0, 0, 0, 0, 0, 0, 0 },                                /* p = 0: full-sample position, no filter */
	{ -1, 4, -10, 58, 17, -5, 1, 0 },
	{ -1, 4, -11, 40, 40, -11, 4, -1 },
	{ 0, 1, -5, 17, 58, -10, 4, -1 },
};

/* Table 8-12: chroma interpolation filter coefficients fC[ p ][ i ] for the eighth-sample positions p = 1..7 */
static const int8_t f_c[8][C_TAPS] = {
	{ 0, 0, 0, 0 },                                            /* p = 0: full-sample position, no filter */
	{ -2, 58, 10, -2 },
	{ -4, 54, 16, -2 },
	{ -6, 46, 28, -4 },
	{ -4, 36, 36, -4 },
	{ -4, 28, 46, -6 },
	{ -2, 16, 54, -4 },
	{ -2, 10, 58, -2 },
};

/* explicit weights of one colour component (8.5.3.3.4.3) */
typedef struct {
	int log2wd;                                                /* log2WD */
	int w[2];                                                  /* w0, w1 */
	int o[2];                                                  /* o0, o1 (already << ( BitDepth - 8 )) */
} wp_t;

static inline int clip3(int x, int y, int z)                   /* Clip3( x, y, z ) (5.8) */
{
	return z < x ? x : z > y ? y : z;
}

static inline uint8_t clip_pixel(int v)                        /* Clip3( 0, ( 1 << bitDepth ) - 1, v ) */
{
	return (uint8_t)(v < 0 ? 0 : v > PIXEL_MAX ? PIXEL_MAX : v);
}

/* blk[ r * BLK + c ] = plane[ Clip3( 0, ph - 1, y0 + r ) ][ Clip3( 0, pw - 1, x0 + c ) ] for r < h, c < w: the
   reference samples at the clipped coordinates of the clauses (xAi / yAi for luma, xBi / yBi for chroma). The plane
   is pw x ph samples (pw, ph >= 1) with row stride `stride`. */
static void fetch(const uint8_t *plane, int stride, int pw, int ph, int x0, int y0, int w, int h, uint8_t *blk)
{
	int cx[BLK];

	for (int c = 0; c < w; c++)
		cx[c] = clip3(0, pw - 1, x0 + c);
	for (int r = 0; r < h; r++) {
		const uint8_t *row = plane + (ptrdiff_t)clip3(0, ph - 1, y0 + r) * stride;

		for (int c = 0; c < w; c++)
			blk[r * BLK + c] = row[cx[c]];
	}
}

/* The four cases of 8.5.3.3.3.2 (luma: taps = 8, fL, the full-sample position is xA3 / yA3) and 8.5.3.3.3.3
   (chroma: taps = 4, fC, xB1 / yB1) for every sample of a w x h block, in the clauses' order. blk: the reference
   samples of the block from taps / 2 - 1 samples before it to taps / 2 samples after it in both directions (fetch),
   so that tap i of block sample ( x, y ) is column x + i / row y + i of blk. fx, fy: the coefficients of xFrac and
   yFrac, NULL for a fraction of 0. pred[ y * w + x ] = predSampleLX of block sample ( x, y ). */
static inline void interp(const uint8_t *blk, const int taps, const int8_t *fx, const int8_t *fy, int w, int h,
                          int32_t *pred)
{
	const int c = taps / 2 - 1;                                /* tap of the full-sample position (3 or 1) */

	if (!fx && !fy) {
		/* xFrac == 0 and yFrac == 0: predSampleLX = refPicLX[ xA3 ][ yA3 ] << shift3 */
		for (int y = 0; y < h; y++)
			for (int x = 0; x < w; x++)
				pred[y * w + x] = blk[(y + c) * BLK + x + c] << IP_SHIFT3;
	} else if (!fy) {
		/* xFrac != 0, yFrac == 0: predSampleLX = ( sum_i f[ xFrac ][ i ] * refPicLX[ xAi ][ yA3 ] ) >> shift1 */
		for (int y = 0; y < h; y++)
			for (int x = 0; x < w; x++) {
				const uint8_t *s = blk + (y + c) * BLK + x;
				int sum = 0;

				for (int i = 0; i < taps; i++)
					sum += fx[i] * s[i];
				pred[y * w + x] = sum >> IP_SHIFT1;
			}
	} else if (!fx) {
		/* xFrac == 0, yFrac != 0: predSampleLX = ( sum_i f[ yFrac ][ i ] * refPicLX[ xA3 ][ yAi ] ) >> shift1 */
		for (int y = 0; y < h; y++)
			for (int x = 0; x < w; x++) {
				const uint8_t *s = blk + y * BLK + x + c;
				int sum = 0;

				for (int i = 0; i < taps; i++)
					sum += fy[i] * s[i * BLK];
				pred[y * w + x] = sum >> IP_SHIFT1;
			}
	} else {
		/* xFrac != 0, yFrac != 0: temp[ n ] = ( sum_i f[ xFrac ][ i ] * refPicLX[ xAi ][ yAn ] ) >> shift1 for
		   n = 0 .. taps - 1, predSampleLX = ( sum_i f[ yFrac ][ i ] * temp[ i ] ) >> shift2. Row r of tmp holds
		   the horizontal stage of reference row r of blk, which is temp[ n ] of the block rows y = r - n. */
		int16_t tmp[BLK * MAX_PB];

		for (int r = 0; r < h + taps - 1; r++)
			for (int x = 0; x < w; x++) {
				const uint8_t *s = blk + r * BLK + x;
				int sum = 0;

				for (int i = 0; i < taps; i++)
					sum += fx[i] * s[i];
				tmp[r * w + x] = (int16_t)(sum >> IP_SHIFT1);  /* fits: -6120 .. 22440 at 8 bits */
			}
		for (int y = 0; y < h; y++)
			for (int x = 0; x < w; x++) {
				const int16_t *t = tmp + y * w + x;
				int sum = 0;

				for (int i = 0; i < taps; i++)
					sum += fy[i] * t[i * w];
				pred[y * w + x] = sum >> IP_SHIFT2;
			}
	}
}

/* 8.5.3.3.4: the final prediction samples of one colour component of the block into dst (row stride ds).
   pred_flags: bit 0 predFlagL0, bit 1 predFlagL1; p[ X ]: predSamplesLX (w x h, row-major); wp: the explicit
   weights (8.5.3.3.4.3), NULL for the default weighted sample prediction (8.5.3.3.4.2). */
static void weighted(uint8_t *dst, int ds, int w, int h, int pred_flags, const int32_t *const p[2], const wp_t *wp)
{
	if (!wp) {
		/* 8.5.3.3.4.2: shift1 = 14 - bitDepth, shift2 = 15 - bitDepth, offset1 = 1 << ( shift1 - 1 ),
		   offset2 = 1 << ( shift2 - 1 ) */
		const int shift1 = WP_SHIFT1, shift2 = WP_SHIFT2;
		const int offset1 = 1 << (shift1 - 1), offset2 = 1 << (shift2 - 1);

		if (pred_flags == 3) {
			/* Clip3( 0, ( 1 << bitDepth ) - 1, ( predSamplesL0 + predSamplesL1 + offset2 ) >> shift2 ) */
			for (int y = 0; y < h; y++)
				for (int x = 0; x < w; x++)
					dst[(ptrdiff_t)y * ds + x] = clip_pixel((p[0][y * w + x] + p[1][y * w + x] + offset2) >> shift2);
		} else {
			/* Clip3( 0, ( 1 << bitDepth ) - 1, ( predSamplesLX + offset1 ) >> shift1 ), X the list used */
			const int32_t *q = p[pred_flags == 1 ? 0 : 1];

			for (int y = 0; y < h; y++)
				for (int x = 0; x < w; x++)
					dst[(ptrdiff_t)y * ds + x] = clip_pixel((q[y * w + x] + offset1) >> shift1);
		}
	} else if (pred_flags == 3) {
		/* 8.5.3.3.4.3 bi: Clip3( 0, ( 1 << bitDepth ) - 1, ( predSamplesL0 * w0 + predSamplesL1 * w1 +
		   ( ( o0 + o1 + 1 ) << log2WD ) ) >> ( log2WD + 1 ) ) */
		const int log2wd = wp->log2wd, w0 = wp->w[0], w1 = wp->w[1];
		const int round = (wp->o[0] + wp->o[1] + 1) * (1 << log2wd);

		for (int y = 0; y < h; y++)
			for (int x = 0; x < w; x++)
				dst[(ptrdiff_t)y * ds + x] =
					clip_pixel((p[0][y * w + x] * w0 + p[1][y * w + x] * w1 + round) >> (log2wd + 1));
	} else {
		/* 8.5.3.3.4.3 uni, X the list used */
		const int lx = pred_flags == 1 ? 0 : 1;
		const int32_t *q = p[lx];
		const int log2wd = wp->log2wd, wx = wp->w[lx], ox = wp->o[lx];

		if (log2wd >= 1) {
			/* Clip3( 0, ( 1 << bitDepth ) - 1, ( ( predSamplesLX * wX + 2^( log2WD - 1 ) ) >> log2WD ) + oX ) */
			const int round = 1 << (log2wd - 1);

			for (int y = 0; y < h; y++)
				for (int x = 0; x < w; x++)
					dst[(ptrdiff_t)y * ds + x] = clip_pixel(((q[y * w + x] * wx + round) >> log2wd) + ox);
		} else {
			/* Clip3( 0, ( 1 << bitDepth ) - 1, predSamplesLX * wX + oX ); log2WD = denominator + 14 - bitDepth,
			   so this case needs a bit depth of 14 or more and is never taken at 8 bits */
			for (int y = 0; y < h; y++)
				for (int x = 0; x < w; x++)
					dst[(ptrdiff_t)y * ds + x] = clip_pixel(q[y * w + x] * wx + ox);
		}
	}
}

/* Contract in hevc_inter.h. Beyond it: a used list whose ref is NULL ("no reference picture") predicts from the
   picture that 8.3.3.2 generates for a missing reference (every sample 1 << ( BitDepth - 1 )); a call without a used
   list, with a block size outside 1..64 or with a block not inside dst writes nothing. The weights (se->luma_w /
   luma_o / chroma_w / chroma_o) are taken as the variables of 7.4.7.3: LumaWeightLX[ i ], luma_offset_lX[ i ],
   ChromaWeightLX[ i ][ j ] and ChromaOffsetLX[ i ][ j ] (the derived offset, not delta_chroma_offset_lX), with absent
   weights at their default values; se->luma_log2_wd / chroma_log2_wd are luma_log2_weight_denom /
   ChromaLog2WeightDenom (0..7). Reference pictures are at least 2x2 luma samples (HEVC: at least 8x8). */
void hevc_inter_pu(hevc_pic *dst, int x_pb, int y_pb, int n_pb_w, int n_pb_h, int dir, const int16_t mv[2][2],
                   const hevc_pic *const ref[2], const int ref_idx[2], const hevc_slice_ent *se)
{
	const int pred_flags = dir & 3;                            /* bit 0 predFlagL0, bit 1 predFlagL1 */
	const int explicit_wp = se && se->wp;                      /* weightedPredFlag (8.5.3.3.4.1) */
	int32_t pred[2][MAX_PB * MAX_PB];                          /* predSamplesL0 / L1 of one colour component */
	uint8_t blk[BLK * BLK];                                    /* reference samples of a block with filter margins */

	if (pred_flags == 0 || n_pb_w < 1 || n_pb_w > MAX_PB || n_pb_h < 1 || n_pb_h > MAX_PB || x_pb < 0 || y_pb < 0 ||
	    x_pb + n_pb_w > dst->w || y_pb + n_pb_h > dst->h)
		return;
	for (int c_idx = 0; c_idx < 3; c_idx++) {
		const int sub = c_idx > 0;                             /* 4:2:0: SubWidthC = SubHeightC = 2 */
		const int w = n_pb_w >> sub, h = n_pb_h >> sub;
		const int32_t *const p[2] = { pred[0], pred[1] };
		wp_t wp = { 0, { 0, 0 }, { 0, 0 } };

		for (int lx = 0; lx < 2; lx++) {
			const hevc_pic *r = ref[lx];

			if (!(pred_flags >> lx & 1))
				continue;
			if (!r) {
				/* every filter's coefficients sum to 64, so each fractional position of the generated picture gives
				   ( 1 << ( BitDepth - 1 ) ) << shift3 */
				for (int i = 0; i < w * h; i++)
					pred[lx][i] = (1 << (BIT_DEPTH - 1)) << IP_SHIFT3;
				continue;
			}
			if (c_idx == 0) {
				/* 8.5.3.3.3.1: xIntL = xPb + ( mvLX[ 0 ] >> 2 ) + xL, xFracL = mvLX[ 0 ] & 3, the same in y;
				   8.5.3.3.3.2 clips to pic_width_in_luma_samples x pic_height_in_luma_samples of the reference */
				const int x_int = x_pb + (mv[lx][0] >> 2), y_int = y_pb + (mv[lx][1] >> 2);
				const int x_frac = mv[lx][0] & 3, y_frac = mv[lx][1] & 3;

				fetch(r->plane[0], r->stride[0], r->w, r->h, x_int - (L_TAPS / 2 - 1), y_int - (L_TAPS / 2 - 1),
				      w + L_TAPS - 1, h + L_TAPS - 1, blk);
				interp(blk, L_TAPS, x_frac ? f_l[x_frac] : NULL, y_frac ? f_l[y_frac] : NULL, w, h, pred[lx]);
			} else {
				/* 8.5.3.2.10: mvCLX = mvLX in 4:2:0 (units of 1/8 chroma sample); 8.5.3.3.3.1: xIntC = ( xPb /
				   SubWidthC ) + ( mvCLX[ 0 ] >> 3 ) + xC, xFracC = mvCLX[ 0 ] & 7, the same in y; 8.5.3.3.3.3 clips
				   to the chroma plane, pic_width_in_luma_samples / SubWidthC x pic_height_in_luma_samples /
				   SubHeightC */
				const int x_int = x_pb / 2 + (mv[lx][0] >> 3), y_int = y_pb / 2 + (mv[lx][1] >> 3);
				const int x_frac = mv[lx][0] & 7, y_frac = mv[lx][1] & 7;

				fetch(r->plane[c_idx], r->stride[c_idx], r->w / 2, r->h / 2, x_int - (C_TAPS / 2 - 1),
				      y_int - (C_TAPS / 2 - 1), w + C_TAPS - 1, h + C_TAPS - 1, blk);
				interp(blk, C_TAPS, x_frac ? f_c[x_frac] : NULL, y_frac ? f_c[y_frac] : NULL, w, h, pred[lx]);
			}
		}
		if (explicit_wp) {
			/* 8.5.3.3.4.3: log2WD = luma_log2_weight_denom + shift1 (chroma: ChromaLog2WeightDenom + shift1),
			   wX = LumaWeightLX[ refIdxLX ] (ChromaWeightLX[ refIdxLX ][ cIdx - 1 ]),
			   oX = luma_offset_lX[ refIdxLX ] << ( BitDepthY - 8 ) (ChromaOffsetLX[ refIdxLX ][ cIdx - 1 ] <<
			   ( BitDepthC - 8 )) */
			wp.log2wd = (c_idx == 0 ? se->luma_log2_wd : se->chroma_log2_wd) + WP_SHIFT1;
			for (int lx = 0; lx < 2; lx++) {
				int ri;

				if (!(pred_flags >> lx & 1))
					continue;
				ri = ref_idx[lx] >= 0 && ref_idx[lx] < HEVC_MAX_REFS ? ref_idx[lx] : 0;   /* 0..15 from the records */
				if (c_idx == 0) {
					wp.w[lx] = se->luma_w[lx][ri];
					wp.o[lx] = se->luma_o[lx][ri] * (1 << (BIT_DEPTH - 8));
				} else {
					wp.w[lx] = se->chroma_w[lx][ri][c_idx - 1];
					wp.o[lx] = se->chroma_o[lx][ri][c_idx - 1] * (1 << (BIT_DEPTH - 8));
				}
			}
		}
		/* the block of this component in dst: luma at ( xPb, yPb ), chroma at ( xPb / SubWidthC, yPb / SubHeightC ) */
		weighted(dst->plane[c_idx] + (ptrdiff_t)(y_pb >> sub) * dst->stride[c_idx] + (x_pb >> sub),
		         dst->stride[c_idx], w, h, pred_flags, p, explicit_wp ? &wp : NULL);
	}
}
