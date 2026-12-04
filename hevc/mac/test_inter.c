/* TEE HEVC - unit test of the inter prediction samples (hevc_inter.c, leaf 1.2.5).
 *
 * hevc_inter_pu() is compared with a plain transcription of ITU-T H.265 8.5.3.3.3 (fractional sample interpolation)
 * and 8.5.3.3.4 (weighted sample prediction) that computes every prediction sample on its own, as the clauses write
 * it: its own copies of Tables 8-11 and 8-12, every reference coordinate clipped tap by tap (xAi = Clip3( 0, picW - 1,
 * xIntL + i - 3 ), ...), the two-stage case with its eight (chroma: four) temp[ n ] evaluated again for each sample,
 * predSamplesLX as plain int, ">>" as floor( x / 2^y ) and "<<" as x * 2^y (5.7). It shares no code with
 * hevc_inter.c.
 *
 *   tables   every row of the test's tables sums to 64 and mirrors its counterpart (fL[ 4 - p ], fC[ 8 - p ])
 *   known    hand-computed samples (the arithmetic is in the comments): constant pictures under default and explicit
 *            weights, single-sample impulses (tap alignment of luma and chroma, horizontal and vertical), and the
 *            two-stage luma extreme (predSampleLX 33150 and -16830, outside 16 bits) under uni and bi prediction,
 *            and a used list without a reference picture (the 8.3.3.2 generated picture, every sample 128)
 *   guards   calls outside the contract (no used list, sizes outside 1..64, blocks not inside dst) write nothing
 *   sweep    every block size w x h with w, h in 4 8 12 16 24 32 48 64 (the AMP sizes 4 / 12 / 24 / 48 included);
 *            for each: L0, L1, bi, bi with the same reference picture twice; default and explicit weighted
 *            prediction; all 64 pairs ( mv[ 0 ] & 7, mv[ 1 ] & 7 ) (every chroma 1/8 pair, every luma 1/4 pair four
 *            times), L1 cycling through all 64 as well; random reference pictures of even and odd sizes (also
 *            smaller than the block) with random, 0 / 255, filter-extreme, smooth, constant and near-0 / near-255
 *            content and random row padding; vectors near the picture, on and across its edges and far outside up
 *            to the int16 limits (negative fractions included); random weights (the legal -127..255 and plain
 *            -128..127), offsets -128..127 and denominators 0..7 for all 16 reference indices of both lists, unused
 *            entries filled too, also when the slice has no explicit weights; a used list without a reference picture
 *            now and then (predicts from the 8.3.3.2 generated picture). All bytes of the three destination planes,
 *            row padding included, are compared, so writes outside the prediction block are found too.
 *   big      the largest picture of version 1 (HEVC_MAX_W x HEVC_MAX_H): blocks at its corners, edges and inside
 *
 * Prints "INTER TESTS PASS" only when every comparison holds. Usage: test_inter [seed]. Test code only: the planes
 * are allocated at their exact size with malloc, so a build with -fsanitize=address finds any read outside a
 * plane. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "hevc_inter.h"

/* ==== the clauses, transcribed ==================================================================================== */

/* 5.8 */
static int Clip3(int x, int y, int z)
{
	return z < x ? x : z > y ? y : z;
}

static int Min(int x, int y)
{
	return x < y ? x : y;
}

static int Max(int x, int y)
{
	return x > y ? x : y;
}

/* 5.7: x >> y, arithmetic right shift of a two's complement integer: floor( x / 2^y ) */
static int SHR(int x, int y)
{
	const int d = 1 << y;

	return x >= 0 ? x / d : -((-x + d - 1) / d);
}

/* 5.7: x << y = x * 2^y */
static int SHL(int x, int y)
{
	return x * (1 << y);
}

/* Table 8-11: luma interpolation filter coefficients fL[ p ][ i ] (p = xFracL or yFracL; row 0 not used) */
static const int fL[4][8] = {
	{ 0, 0, 0, 0, 0, 0, 0, 0 },
	{ -1, 4, -10, 58, 17, -5, 1, 0 },
	{ -1, 4, -11, 40, 40, -11, 4, -1 },
	{ 0, 1, -5, 17, 58, -10, 4, -1 },
};

/* Table 8-12: chroma interpolation filter coefficients fC[ p ][ i ] (p = xFracC or yFracC; row 0 not used) */
static const int fC[8][4] = {
	{ 0, 0, 0, 0 },
	{ -2, 58, 10, -2 },
	{ -4, 54, 16, -2 },
	{ -6, 46, 28, -4 },
	{ -4, 36, 36, -4 },
	{ -4, 28, 46, -6 },
	{ -2, 16, 54, -4 },
	{ -2, 10, 58, -2 },
};

static const int BitDepthY = 8, BitDepthC = 8, SubWidthC = 2, SubHeightC = 2;   /* Main, 4:2:0 */

/* sample array refPicLX[ x ][ y ] of colour component cIdx */
static int S(const hevc_pic *pic, int cIdx, int x, int y)
{
	return pic->plane[cIdx][(size_t)y * (size_t)pic->stride[cIdx] + (size_t)x];
}

/* 8.5.3.3.3.2 luma sample interpolation process: predSampleLXL for the full-sample location ( xIntL, yIntL ) and
   the fractional offset ( xFracL, yFracL ) in refPicLXL */
static int luma_sample(const hevc_pic *refPicLXL, int xIntL, int yIntL, int xFracL, int yFracL)
{
	const int shift1 = Min(4, BitDepthY - 8), shift2 = 6, shift3 = Max(2, 14 - BitDepthY);
	const int pic_width_in_luma_samples = refPicLXL->w, pic_height_in_luma_samples = refPicLXL->h;
	int xA[8], yA[8], predSampleLXL;

	for (int i = 0; i < 8; i++) {
		xA[i] = Clip3(0, pic_width_in_luma_samples - 1, xIntL + i - 3);
		yA[i] = Clip3(0, pic_height_in_luma_samples - 1, yIntL + i - 3);
	}
	if (xFracL == 0 && yFracL == 0) {
		predSampleLXL = SHL(S(refPicLXL, 0, xA[3], yA[3]), shift3);
	} else if (xFracL != 0 && yFracL == 0) {
		int sum = 0;

		for (int i = 0; i < 8; i++)
			sum += fL[xFracL][i] * S(refPicLXL, 0, xA[i], yA[3]);
		predSampleLXL = SHR(sum, shift1);
	} else if (xFracL == 0 && yFracL != 0) {
		int sum = 0;

		for (int i = 0; i < 8; i++)
			sum += fL[yFracL][i] * S(refPicLXL, 0, xA[3], yA[i]);
		predSampleLXL = SHR(sum, shift1);
	} else {
		int temp[8], sum = 0;

		for (int n = 0; n < 8; n++) {
			int t = 0;

			for (int i = 0; i < 8; i++)
				t += fL[xFracL][i] * S(refPicLXL, 0, xA[i], yA[n]);
			temp[n] = SHR(t, shift1);
		}
		for (int i = 0; i < 8; i++)
			sum += fL[yFracL][i] * temp[i];
		predSampleLXL = SHR(sum, shift2);
	}
	return predSampleLXL;
}

/* 8.5.3.3.3.3 chroma sample interpolation process: predSampleLXC for ( xIntC, yIntC ), ( xFracC, yFracC ) in the
   chroma array cIdx (1 Cb, 2 Cr) of the reference picture */
static int chroma_sample(const hevc_pic *refPicLX, int cIdx, int xIntC, int yIntC, int xFracC, int yFracC)
{
	const int shift1 = Min(4, BitDepthC - 8), shift2 = 6, shift3 = Max(2, 14 - BitDepthC);
	const int pic_width_in_luma_samples = refPicLX->w, pic_height_in_luma_samples = refPicLX->h;
	int xB[4], yB[4], predSampleLXC;

	for (int i = 0; i < 4; i++) {
		xB[i] = Clip3(0, pic_width_in_luma_samples / SubWidthC - 1, xIntC + i - 1);
		yB[i] = Clip3(0, pic_height_in_luma_samples / SubHeightC - 1, yIntC + i - 1);
	}
	if (xFracC == 0 && yFracC == 0) {
		predSampleLXC = SHL(S(refPicLX, cIdx, xB[1], yB[1]), shift3);
	} else if (xFracC != 0 && yFracC == 0) {
		int sum = 0;

		for (int i = 0; i < 4; i++)
			sum += fC[xFracC][i] * S(refPicLX, cIdx, xB[i], yB[1]);
		predSampleLXC = SHR(sum, shift1);
	} else if (xFracC == 0 && yFracC != 0) {
		int sum = 0;

		for (int i = 0; i < 4; i++)
			sum += fC[yFracC][i] * S(refPicLX, cIdx, xB[1], yB[i]);
		predSampleLXC = SHR(sum, shift1);
	} else {
		int temp[4], sum = 0;

		for (int n = 0; n < 4; n++) {
			int t = 0;

			for (int i = 0; i < 4; i++)
				t += fC[xFracC][i] * S(refPicLX, cIdx, xB[i], yB[n]);
			temp[n] = SHR(t, shift1);
		}
		for (int i = 0; i < 4; i++)
			sum += fC[yFracC][i] * temp[i];
		predSampleLXC = SHR(sum, shift2);
	}
	return predSampleLXC;
}

/* 8.5.3.3.4 weighted sample prediction process: predSamples[ x ][ y ] of colour component cIdx from
   predSamplesL0[ x ][ y ] = p0 and predSamplesL1[ x ][ y ] = p1 */
static int weighted_sample(const hevc_slice_ent *se, int cIdx, int predFlagL0, int predFlagL1, int refIdxL0,
                           int refIdxL1, int p0, int p1)
{
	const int bitDepth = cIdx == 0 ? BitDepthY : BitDepthC;
	const int weightedPredFlag = se->wp;       /* weighted_pred_flag (P) / weighted_bipred_flag (B) */

	if (weightedPredFlag == 0) {
		/* 8.5.3.3.4.2 default weighted sample prediction process */
		const int shift1 = 14 - bitDepth, shift2 = 15 - bitDepth;
		const int offset1 = SHL(1, shift1 - 1), offset2 = SHL(1, shift2 - 1);

		if (predFlagL0 == 1 && predFlagL1 == 0)
			return Clip3(0, (1 << bitDepth) - 1, SHR(p0 + offset1, shift1));
		if (predFlagL0 == 0 && predFlagL1 == 1)
			return Clip3(0, (1 << bitDepth) - 1, SHR(p1 + offset1, shift1));
		return Clip3(0, (1 << bitDepth) - 1, SHR(p0 + p1 + offset2, shift2));
	} else {
		/* 8.5.3.3.4.3 explicit weighted sample prediction process */
		const int shift1 = 14 - bitDepth;
		int log2WD, w0 = 0, w1 = 0, o0 = 0, o1 = 0;

		if (cIdx == 0) {
			log2WD = se->luma_log2_wd + shift1;
			if (predFlagL0) {
				w0 = se->luma_w[0][refIdxL0];                                    /* LumaWeightL0[ refIdxL0 ] */
				o0 = SHL(se->luma_o[0][refIdxL0], BitDepthY - 8);                /* luma_offset_l0[ refIdxL0 ] */
			}
			if (predFlagL1) {
				w1 = se->luma_w[1][refIdxL1];
				o1 = SHL(se->luma_o[1][refIdxL1], BitDepthY - 8);
			}
		} else {
			log2WD = se->chroma_log2_wd + shift1;
			if (predFlagL0) {
				w0 = se->chroma_w[0][refIdxL0][cIdx - 1];                        /* ChromaWeightL0[ ][ cIdx - 1 ] */
				o0 = SHL(se->chroma_o[0][refIdxL0][cIdx - 1], BitDepthC - 8);    /* ChromaOffsetL0[ ][ cIdx - 1 ] */
			}
			if (predFlagL1) {
				w1 = se->chroma_w[1][refIdxL1][cIdx - 1];
				o1 = SHL(se->chroma_o[1][refIdxL1][cIdx - 1], BitDepthC - 8);
			}
		}
		if (predFlagL0 == 1 && predFlagL1 == 0) {
			if (log2WD >= 1)
				return Clip3(0, (1 << bitDepth) - 1, SHR(p0 * w0 + SHL(1, log2WD - 1), log2WD) + o0);
			return Clip3(0, (1 << bitDepth) - 1, p0 * w0 + o0);
		}
		if (predFlagL0 == 0 && predFlagL1 == 1) {
			if (log2WD >= 1)
				return Clip3(0, (1 << bitDepth) - 1, SHR(p1 * w1 + SHL(1, log2WD - 1), log2WD) + o1);
			return Clip3(0, (1 << bitDepth) - 1, p1 * w1 + o1);
		}
		return Clip3(0, (1 << bitDepth) - 1, SHR(p0 * w0 + p1 * w1 + SHL(o0 + o1 + 1, log2WD), log2WD + 1));
	}
}

/* 8.5.3.3.1 for one prediction block, sample by sample, into pic: for each sample the predSamplesLX of the lists
   with predFlagLX (8.5.3.3.3), then 8.5.3.3.4 */
static void spec_pu(hevc_pic *pic, int xPb, int yPb, int nPbW, int nPbH, const int predFlag[2], const int16_t mv[2][2],
                    const hevc_pic *const refPicLX[2], const int refIdx[2], const hevc_slice_ent *se)
{
	for (int yL = 0; yL < nPbH; yL++)
		for (int xL = 0; xL < nPbW; xL++) {
			int predSamplesLX[2] = { 0, 0 };

			for (int X = 0; X < 2; X++) {
				if (!predFlag[X])
					continue;
				/* 8.5.3.3.3.1 */
				const int xIntL = xPb + SHR(mv[X][0], 2) + xL, yIntL = yPb + SHR(mv[X][1], 2) + yL;
				const int xFracL = mv[X][0] & 3, yFracL = mv[X][1] & 3;

				predSamplesLX[X] = luma_sample(refPicLX[X], xIntL, yIntL, xFracL, yFracL);
			}
			pic->plane[0][(size_t)(yPb + yL) * (size_t)pic->stride[0] + (size_t)(xPb + xL)] = (uint8_t)
				weighted_sample(se, 0, predFlag[0], predFlag[1], refIdx[0], refIdx[1], predSamplesLX[0], predSamplesLX[1]);
		}
	for (int cIdx = 1; cIdx < 3; cIdx++)
		for (int yC = 0; yC < nPbH / SubHeightC; yC++)
			for (int xC = 0; xC < nPbW / SubWidthC; xC++) {
				int predSamplesLX[2] = { 0, 0 };

				for (int X = 0; X < 2; X++) {
					if (!predFlag[X])
						continue;
					/* 8.5.3.2.10: mvCLX[ 0 ] = mvLX[ 0 ] * 2 / SubWidthC, mvCLX[ 1 ] = mvLX[ 1 ] * 2 / SubHeightC */
					const int mvCLX0 = mv[X][0] * 2 / SubWidthC, mvCLX1 = mv[X][1] * 2 / SubHeightC;
					/* 8.5.3.3.3.1 */
					const int xIntC = xPb / SubWidthC + SHR(mvCLX0, 3) + xC;
					const int yIntC = yPb / SubHeightC + SHR(mvCLX1, 3) + yC;
					const int xFracC = mvCLX0 & 7, yFracC = mvCLX1 & 7;

					predSamplesLX[X] = chroma_sample(refPicLX[X], cIdx, xIntC, yIntC, xFracC, yFracC);
				}
				pic->plane[cIdx][(size_t)(yPb / SubHeightC + yC) * (size_t)pic->stride[cIdx] +
				                 (size_t)(xPb / SubWidthC + xC)] = (uint8_t)
					weighted_sample(se, cIdx, predFlag[0], predFlag[1], refIdx[0], refIdx[1], predSamplesLX[0],
					                predSamplesLX[1]);
			}
}

/* ==== test pictures =============================================================================================== */

static uint64_t rng_state = 0x9E3779B97F4A7C15ull;

static uint32_t rnd(void)                      /* xorshift64* */
{
	rng_state ^= rng_state >> 12;
	rng_state ^= rng_state << 25;
	rng_state ^= rng_state >> 27;
	return (uint32_t)((rng_state * 0x2545F4914F6CDD1Dull) >> 32);
}

static int rnd_in(int lo, int hi)              /* uniform in lo .. hi */
{
	return lo + (int)(rnd() % (uint32_t)(hi - lo + 1));
}

static int plane_w(const hevc_pic *p, int c)
{
	return c ? p->w / SubWidthC : p->w;
}

static int plane_h(const hevc_pic *p, int c)
{
	return c ? p->h / SubHeightC : p->h;
}

static size_t plane_bytes(const hevc_pic *p, int c)   /* exactly up to the last sample of the last row */
{
	return (size_t)p->stride[c] * (size_t)(plane_h(p, c) - 1) + (size_t)plane_w(p, c);
}

/* a picture of w x h luma samples (w, h >= 2), each plane with `pad` extra bytes per row (-1: random), all bytes
   random */
static void pic_new(hevc_pic *p, int w, int h, int pad)
{
	memset(p, 0, sizeof(*p));
	p->w = w;
	p->h = h;
	for (int c = 0; c < 3; c++) {
		p->stride[c] = plane_w(p, c) + (pad >= 0 ? pad : rnd() % 3 == 0 ? 0 : rnd_in(1, 40));
		p->plane[c] = malloc(plane_bytes(p, c));
		if (!p->plane[c]) {
			printf("INTER TESTS FAIL: out of memory\n");
			exit(1);
		}
		for (size_t i = 0; i < plane_bytes(p, c); i++)
			p->plane[c][i] = (uint8_t)rnd();
	}
}

static void pic_clone(hevc_pic *d, const hevc_pic *s)
{
	*d = *s;
	for (int c = 0; c < 3; c++) {
		d->plane[c] = malloc(plane_bytes(s, c));
		if (!d->plane[c]) {
			printf("INTER TESTS FAIL: out of memory\n");
			exit(1);
		}
		memcpy(d->plane[c], s->plane[c], plane_bytes(s, c));
	}
}

static void pic_free(hevc_pic *p)
{
	for (int c = 0; c < 3; c++)
		free(p->plane[c]);
	memset(p, 0, sizeof(*p));
}

static void put(hevc_pic *p, int c, int x, int y, int v)
{
	p->plane[c][(size_t)y * (size_t)p->stride[c] + (size_t)x] = (uint8_t)v;
}

static int get(const hevc_pic *p, int c, int x, int y)
{
	return p->plane[c][(size_t)y * (size_t)p->stride[c] + (size_t)x];
}

/* tap signs: fL[ 1..3 ] are positive at the taps 1, 3, 4, 6 (and <= 0 elsewhere), fC[ 1..7 ] at the taps 1, 2 */
static int luma_tap_positive(int i)
{
	return i == 1 || i == 3 || i == 4 || i == 6;
}

static int chroma_tap_positive(int i)
{
	return i == 1 || i == 2;
}

enum { FILL_RANDOM, FILL_BINARY, FILL_EXTREME, FILL_SMOOTH, FILL_CONST, FILL_NEAR_EDGES, FILL_KINDS };

/* the samples of plane c (the row padding keeps its random bytes) */
static void fill_plane(hevc_pic *p, int c, int kind)
{
	const int phx = rnd_in(0, 7), phy = rnd_in(0, 7), inv = (int)(rnd() & 1), v = rnd_in(0, 255);
	const int gx = rnd_in(-12, 12), gy = rnd_in(-12, 12), g0 = rnd_in(0, 255);

	for (int y = 0; y < plane_h(p, c); y++)
		for (int x = 0; x < plane_w(p, c); x++) {
			int s;

			switch (kind) {
			case FILL_RANDOM:
				s = (int)(rnd() & 255);
				break;
			case FILL_BINARY:
				s = rnd() & 1 ? 255 : 0;
				break;
			case FILL_EXTREME:
				/* 255 where the tap signs of the column and of the row agree: the largest two-stage sums of every
				   fractional position at one alignment in eight (luma) or four (chroma), the smallest when inverted */
				if (c == 0)
					s = ((luma_tap_positive((x + phx) & 7) == luma_tap_positive((y + phy) & 7)) ^ inv) ? 255 : 0;
				else
					s = ((chroma_tap_positive((x + phx) & 3) == chroma_tap_positive((y + phy) & 3)) ^ inv) ? 255 : 0;
				break;
			case FILL_SMOOTH:
				s = Clip3(0, 255, g0 + (gx * x + gy * y) / 4 + rnd_in(-3, 3));
				break;
			case FILL_CONST:
				s = v;
				break;
			default:
				s = rnd() & 1 ? rnd_in(0, 3) : rnd_in(252, 255);
				break;
			}
			put(p, c, x, y, s);
		}
}

static void fill_pic(hevc_pic *p)
{
	for (int c = 0; c < 3; c++)
		fill_plane(p, c, rnd_in(0, FILL_KINDS - 1));
}

/* ==== checks ====================================================================================================== */

static long failures;
static long cases, samples;

/* compare every byte of the three planes of the module's picture with the transcription's */
static int same_pic(const hevc_pic *got, const hevc_pic *want, const char *what)
{
	for (int c = 0; c < 3; c++) {
		if (memcmp(got->plane[c], want->plane[c], plane_bytes(want, c)) == 0)
			continue;
		for (size_t i = 0; i < plane_bytes(want, c); i++)
			if (got->plane[c][i] != want->plane[c][i]) {
				if (failures < 20)
					printf("  FAIL %s: plane %d x %d y %d: hevc_inter_pu %d, clauses %d\n", what, c,
					       (int)(i % (size_t)want->stride[c]), (int)(i / (size_t)want->stride[c]), got->plane[c][i],
					       want->plane[c][i]);
				failures++;
				return 0;
			}
	}
	return 1;
}

static void expect(const hevc_pic *p, int c, int x, int y, int want, const char *what)
{
	const int got = get(p, c, x, y);

	if (got != want) {
		if (failures < 20)
			printf("  FAIL known answer %s: plane %d x %d y %d: %d, hand-computed %d\n", what, c, x, y, got, want);
		failures++;
	}
}

static void check_tables(void)
{
	for (int p = 1; p < 4; p++) {
		int sum = 0;

		for (int i = 0; i < 8; i++) {
			sum += fL[p][i];
			if (fL[p][i] != fL[4 - p][7 - i] || (fL[p][i] > 0) != luma_tap_positive(i)) {
				printf("  FAIL table fL[ %d ][ %d ]\n", p, i);
				failures++;
			}
		}
		if (sum != 64) {
			printf("  FAIL table fL[ %d ] sums to %d\n", p, sum);
			failures++;
		}
	}
	for (int p = 1; p < 8; p++) {
		int sum = 0;

		for (int i = 0; i < 4; i++) {
			sum += fC[p][i];
			if (fC[p][i] != fC[8 - p][3 - i] || (fC[p][i] > 0) != chroma_tap_positive(i)) {
				printf("  FAIL table fC[ %d ][ %d ]\n", p, i);
				failures++;
			}
		}
		if (sum != 64) {
			printf("  FAIL table fC[ %d ] sums to %d\n", p, sum);
			failures++;
		}
	}
}

/* one prediction block through hevc_inter_pu (into got) and through the transcription (into want); want and got
   are equal before. ref_mod: the references hevc_inter_pu gets (a used list may be NULL), ref_spec: the ones the
   transcription gets. */
static void run_pu(hevc_pic *got, hevc_pic *want, int x_pb, int y_pb, int w, int h, int dir, const int16_t mv[2][2],
                   const hevc_pic *const ref_mod[2], const hevc_pic *const ref_spec[2], const int ref_idx[2],
                   const hevc_slice_ent *se)
{
	const int pred_flag[2] = { dir & 1, dir >> 1 & 1 };

	hevc_inter_pu(got, x_pb, y_pb, w, h, dir, mv, ref_mod, ref_idx, se);
	spec_pu(want, x_pb, y_pb, w, h, pred_flag, mv, ref_spec, ref_idx, se);
	cases++;
	samples += (long)w * h * 3 / 2;
}

/* after a reported difference the expected picture follows the module's again, so that a defect is reported once */
static void resync(hevc_pic *want, const hevc_pic *got)
{
	for (int c = 0; c < 3; c++)
		memcpy(want->plane[c], got->plane[c], plane_bytes(got, c));
}

/* a hand-computed sample, checked in the module's output and in the transcription's */
static void expect2(const hevc_pic *got, const hevc_pic *want, int c, int x, int y, int v, const char *what)
{
	expect(got, c, x, y, v, what);
	expect(want, c, x, y, v, what);
}

static void set_plane(hevc_pic *p, int c, int v)
{
	for (int y = 0; y < plane_h(p, c); y++)
		for (int x = 0; x < plane_w(p, c); x++)
			put(p, c, x, y, v);
}

/* hand-computed answers (the arithmetic is in the comments) */
static void known_answers(void)
{
	hevc_pic r0, r1, got, want;
	hevc_slice_ent se;
	int16_t mv[2][2];
	const int ri[2] = { 2, 5 };
	const hevc_pic *refs[2];

	pic_new(&got, 32, 32, 0);
	pic_clone(&want, &got);

	/* --- constant reference Y 200, Cb 60, Cr 250: every predSampleLX is v << 6 = 12800, 3840, 16000 at every
	   fractional position (each filter sums to 64); 16x8 block at ( 8, 8 ), chroma 8x4 at ( 4, 4 ) --- */
	pic_new(&r0, 32, 32, 3);
	set_plane(&r0, 0, 200);
	set_plane(&r0, 1, 60);
	set_plane(&r0, 2, 250);
	refs[0] = refs[1] = &r0;
	memset(&se, 0, sizeof(se));
	se.luma_log2_wd = 2;
	se.chroma_log2_wd = 3;
	se.luma_w[0][2] = 3, se.luma_o[0][2] = 10;
	se.luma_w[1][5] = 5, se.luma_o[1][5] = -20;
	se.chroma_w[0][2][0] = 9, se.chroma_o[0][2][0] = -7, se.chroma_w[0][2][1] = 1, se.chroma_o[0][2][1] = 100;
	se.chroma_w[1][5][0] = -3, se.chroma_o[1][5][0] = 4, se.chroma_w[1][5][1] = 1, se.chroma_o[1][5][1] = 100;
	for (int frac = 0; frac < 64; frac++) {
		mv[0][0] = (int16_t)(frac & 7), mv[0][1] = (int16_t)(-(frac >> 3));
		mv[1][0] = (int16_t)(-(frac >> 3) - 64), mv[1][1] = (int16_t)((frac & 7) + 40);
		/* default, uni and bi: ( 12800 + 32 ) >> 6 = 200, ( 12800 + 12800 + 64 ) >> 7 = 200; Cb and Cr alike */
		se.wp = 0;
		for (int dir = 1; dir <= 3; dir++) {
			run_pu(&got, &want, 8, 8, 16, 8, dir, mv, refs, refs, ri, &se);
			expect2(&got, &want, 0, 8 + 15, 8 + 7, 200, "constant, default, Y");
			expect2(&got, &want, 1, 4, 4, 60, "constant, default, Cb");
			expect2(&got, &want, 2, 4 + 7, 4 + 3, 250, "constant, default, Cr");
		}
		se.wp = 1;
		/* explicit L0, log2WD = 2 + 6 (Y) and 3 + 6 (chroma): Y ( ( 12800 * 3 + 128 ) >> 8 ) + 10 = 150 + 10 = 160;
		   Cb ( ( 3840 * 9 + 256 ) >> 9 ) - 7 = 68 - 7 = 61; Cr ( ( 16000 * 1 + 256 ) >> 9 ) + 100 = 31 + 100 = 131 */
		run_pu(&got, &want, 8, 8, 16, 8, 1, mv, refs, refs, ri, &se);
		expect2(&got, &want, 0, 9, 9, 160, "constant, explicit L0, Y");
		expect2(&got, &want, 1, 5, 5, 61, "constant, explicit L0, Cb");
		expect2(&got, &want, 2, 6, 6, 131, "constant, explicit L0, Cr");
		/* explicit bi: Y ( 12800 * 3 + 12800 * 5 + ( ( 10 - 20 + 1 ) << 8 ) ) >> 9 = 100096 >> 9 = 195;
		   Cb ( 3840 * 9 + 3840 * -3 + ( ( -7 + 4 + 1 ) << 9 ) ) >> 10 = 22016 >> 10 = 21;
		   Cr ( 16000 + 16000 + ( ( 100 + 100 + 1 ) << 9 ) ) >> 10 = 134912 >> 10 = 131 */
		run_pu(&got, &want, 8, 8, 16, 8, 3, mv, refs, refs, ri, &se);
		expect2(&got, &want, 0, 12, 10, 195, "constant, explicit bi, Y");
		expect2(&got, &want, 1, 7, 4, 21, "constant, explicit bi, Cb");
		expect2(&got, &want, 2, 4, 7, 131, "constant, explicit bi, Cr");
		/* explicit L1 with negative weights: Y w1 -5, o1 0, denominator 0 (log2WD 6): ( ( 12800 * -5 + 32 ) >> 6 ) + 0 =
		   -63968 >> 6 = -1000 -> 0; Cb ( ( 3840 * -3 + 256 ) >> 9 ) + 4 = -22 + 4 -> 0 */
		se.luma_log2_wd = 0;
		se.luma_w[1][5] = -5, se.luma_o[1][5] = 0;
		run_pu(&got, &want, 8, 8, 16, 8, 2, mv, refs, refs, ri, &se);
		expect2(&got, &want, 0, 8, 8, 0, "constant, explicit L1, negative weight, Y");
		expect2(&got, &want, 1, 4, 4, 0, "constant, explicit L1, negative weight, Cb");
		se.luma_log2_wd = 2;
		se.luma_w[1][5] = 5, se.luma_o[1][5] = -20;
	}
	/* a used list without a reference picture predicts from the picture 8.3.3.2 generates (every sample 128), whose
	   predSampleLX is 128 << 6 = 8192 everywhere; 8x8 block at ( 0, 16 ), chroma 4x4 at ( 0, 8 ), default:
	   bi with the constant reference Y ( 8192 + 12800 + 64 ) >> 7 = 164, Cb ( 8192 + 3840 + 64 ) >> 7 = 94,
	   Cr ( 8192 + 16000 + 64 ) >> 7 = 189; L0 alone ( 8192 + 32 ) >> 6 = 128 */
	{
		hevc_pic gray;
		const hevc_pic *mod[2] = { NULL, &r0 }, *spec[2] = { &gray, &r0 };

		pic_new(&gray, 8, 8, 0);
		for (int c = 0; c < 3; c++)
			set_plane(&gray, c, 128);
		se.wp = 0;
		run_pu(&got, &want, 0, 16, 8, 8, 3, mv, mod, spec, ri, &se);
		expect2(&got, &want, 0, 3, 20, 164, "missing L0 reference, bi, Y");
		expect2(&got, &want, 1, 1, 9, 94, "missing L0 reference, bi, Cb");
		expect2(&got, &want, 2, 2, 10, 189, "missing L0 reference, bi, Cr");
		run_pu(&got, &want, 0, 16, 8, 8, 1, mv, mod, spec, ri, &se);
		expect2(&got, &want, 0, 0, 16, 128, "missing L0 reference, L0, Y");
		expect2(&got, &want, 1, 0, 8, 128, "missing L0 reference, L0, Cb");
		expect2(&got, &want, 2, 3, 11, 128, "missing L0 reference, L0, Cr");
		pic_free(&gray);
	}
	if (!same_pic(&got, &want, "known answers, constant reference"))
		resync(&want, &got);
	pic_free(&r0);

	/* --- luma impulse: Y A[ 16 ][ 10 ] = 255, all else 0; 8x8 block at ( 12, 8 ), default L0 ---
	   mv ( 1, 0 ): xIntL = 12 + xL, xFracL = 1, the impulse is tap i = 7 - xL of row yL = 2: ( fL[ 1 ][ i ] * 255 +
	   32 ) >> 6 clipped for xL = 0..7: 0, ( 255 + 32 ) >> 6 = 4, -1243 >> 6 -> 0, 4367 >> 6 = 68, 14822 >> 6 = 231,
	   -2518 >> 6 -> 0, 1052 >> 6 = 16, -223 >> 6 -> 0
	   mv ( 0, 1 ): the impulse is tap i = 5 - yL of column xL = 4: yL = 0..7 -> 0, 68, 231, 0, 16, 0, 0, 0
	   mv ( -11, 0 ): -11 >> 2 = -3 and -11 & 3 = 1, so xIntL = 9 + xL and the impulse is tap i = 10 - xL: the row of
	   mv ( 1, 0 ) three samples further right */
	{
		static const int row[8] = { 0, 4, 0, 68, 231, 0, 16, 0 };
		static const int col[8] = { 0, 68, 231, 0, 16, 0, 0, 0 };

		pic_new(&r0, 32, 32, 0);
		for (int c = 0; c < 3; c++)
			set_plane(&r0, c, 0);
		put(&r0, 0, 16, 10, 255);
		refs[0] = refs[1] = &r0;
		memset(&se, 0, sizeof(se));
		mv[1][0] = mv[1][1] = 0;
		mv[0][0] = 1, mv[0][1] = 0;
		run_pu(&got, &want, 12, 8, 8, 8, 1, mv, refs, refs, ri, &se);
		for (int y = 0; y < 8; y++)
			for (int x = 0; x < 8; x++)
				expect2(&got, &want, 0, 12 + x, 8 + y, y == 2 ? row[x] : 0, "luma impulse, mv (1,0)");
		mv[0][0] = 0, mv[0][1] = 1;
		run_pu(&got, &want, 12, 8, 8, 8, 1, mv, refs, refs, ri, &se);
		for (int y = 0; y < 8; y++)
			for (int x = 0; x < 8; x++)
				expect2(&got, &want, 0, 12 + x, 8 + y, x == 4 ? col[y] : 0, "luma impulse, mv (0,1)");
		mv[0][0] = -11, mv[0][1] = 0;
		run_pu(&got, &want, 12, 8, 8, 8, 1, mv, refs, refs, ri, &se);
		for (int y = 0; y < 8; y++)
			for (int x = 0; x < 8; x++)
				expect2(&got, &want, 0, 12 + x, 8 + y, y == 2 && x >= 3 ? row[x - 3] : 0, "luma impulse, mv (-11,0)");
		pic_free(&r0);
	}

	/* --- chroma impulse: Cb B[ 6 ][ 5 ] = 255, all else 0; 8x8 block at ( 8, 8 ) -> chroma 4x4 at ( 4, 4 ), default
	   L0 ---
	   mv ( 3, 0 ): xFracC = 3, xIntC = 4 + xC, the impulse is tap i = 3 - xC of row yC = 1: ( fC[ 3 ][ i ] * 255 +
	   32 ) >> 6 clipped for xC = 0..3: -988 >> 6 -> 0, 7172 >> 6 = 112, 11762 >> 6 = 183, -1498 >> 6 -> 0
	   mv ( 0, 3 ): yFracC = 3, the impulse is tap i = 2 - yC of column xC = 2: yC = 0..3 -> 112, 183, 0, 0
	   mv ( -13, 0 ): -13 >> 3 = -2 and -13 & 7 = 3, so xIntC = 2 + xC: the row of mv ( 3, 0 ) two samples further
	   right; Cr stays 0 throughout */
	{
		static const int row[4] = { 0, 112, 183, 0 };
		static const int col[4] = { 112, 183, 0, 0 };

		pic_new(&r0, 32, 32, 5);
		for (int c = 0; c < 3; c++)
			set_plane(&r0, c, 0);
		put(&r0, 1, 6, 5, 255);
		refs[0] = refs[1] = &r0;
		memset(&se, 0, sizeof(se));
		mv[1][0] = mv[1][1] = 0;
		mv[0][0] = 3, mv[0][1] = 0;
		run_pu(&got, &want, 8, 8, 8, 8, 1, mv, refs, refs, ri, &se);
		for (int y = 0; y < 4; y++)
			for (int x = 0; x < 4; x++) {
				expect2(&got, &want, 1, 4 + x, 4 + y, y == 1 ? row[x] : 0, "chroma impulse, mv (3,0), Cb");
				expect2(&got, &want, 2, 4 + x, 4 + y, 0, "chroma impulse, mv (3,0), Cr");
			}
		mv[0][0] = 0, mv[0][1] = 3;
		run_pu(&got, &want, 8, 8, 8, 8, 1, mv, refs, refs, ri, &se);
		for (int y = 0; y < 4; y++)
			for (int x = 0; x < 4; x++)
				expect2(&got, &want, 1, 4 + x, 4 + y, x == 2 ? col[y] : 0, "chroma impulse, mv (0,3), Cb");
		mv[0][0] = -13, mv[0][1] = 0;
		run_pu(&got, &want, 8, 8, 8, 8, 1, mv, refs, refs, ri, &se);
		for (int y = 0; y < 4; y++)
			for (int x = 0; x < 4; x++)
				expect2(&got, &want, 1, 4 + x, 4 + y, y == 1 && x >= 2 ? row[x - 2] : 0, "chroma impulse, mv (-13,0), Cb");
		pic_free(&r0);
	}

	/* --- two-stage luma extreme: 8x8 block at ( 8, 8 ), mv ( 2, 2 ) in both lists; the taps of sample ( 0, 0 ) are
	   x, y = 5..12, tap i = x - 5. r0 is 255 where the tap signs of the column and of the row agree: each tap row
	   gives 88 * 255 = 22440 (rows of positive taps) or -24 * 255 = -6120, the second stage ( 88 * 22440 + 24 * 6120 )
	   >> 6 = 2121600 >> 6 = 33150. r1 is the inverse: ( -88 * 6120 - 24 * 22440 ) >> 6 = -1077120 >> 6 = -16830.
	   L0 r0, default: ( 33150 + 32 ) >> 6 = 518 -> 255.  L1 r1, default: ( -16830 + 32 ) >> 6 = -263 -> 0.
	   bi, default: ( 33150 - 16830 + 64 ) >> 7 = 16384 >> 7 = 128 (a 16-bit predSampleL0 would give 0 when wrapped,
	   125 when saturated).  L0, explicit w0 1, o0 0, denominator 7 (log2WD 13): ( ( 33150 + 4096 ) >> 13 ) + 0 = 4
	   (0 when wrapped).  bi, explicit w0 2, w1 3, o0 = o1 = 0, denominator 1 (log2WD 7): ( 66300 - 50490 + 128 ) >> 8
	   = 62 --- */
	pic_new(&r0, 32, 32, 1);
	pic_new(&r1, 32, 32, 2);
	for (int c = 0; c < 3; c++) {
		set_plane(&r0, c, 0);
		set_plane(&r1, c, 0);
	}
	for (int y = 0; y < 32; y++)
		for (int x = 0; x < 32; x++) {
			const int agree = luma_tap_positive((x - 5) & 7) == luma_tap_positive((y - 5) & 7);

			put(&r0, 0, x, y, agree ? 255 : 0);
			put(&r1, 0, x, y, agree ? 0 : 255);
		}
	refs[0] = &r0, refs[1] = &r1;
	memset(&se, 0, sizeof(se));
	mv[0][0] = mv[0][1] = mv[1][0] = mv[1][1] = 2;
	run_pu(&got, &want, 8, 8, 8, 8, 1, mv, refs, refs, ri, &se);
	expect2(&got, &want, 0, 8, 8, 255, "two-stage extreme, L0, default");
	run_pu(&got, &want, 8, 8, 8, 8, 2, mv, refs, refs, ri, &se);
	expect2(&got, &want, 0, 8, 8, 0, "two-stage extreme, L1, default");
	run_pu(&got, &want, 8, 8, 8, 8, 3, mv, refs, refs, ri, &se);
	expect2(&got, &want, 0, 8, 8, 128, "two-stage extreme, bi, default");
	se.wp = 1;
	se.luma_log2_wd = 7;
	se.luma_w[0][2] = 1, se.luma_o[0][2] = 0;
	run_pu(&got, &want, 8, 8, 8, 8, 1, mv, refs, refs, ri, &se);
	expect2(&got, &want, 0, 8, 8, 4, "two-stage extreme, L0, explicit");
	se.luma_log2_wd = 1;
	se.luma_w[0][2] = 2, se.luma_w[1][5] = 3;
	run_pu(&got, &want, 8, 8, 8, 8, 3, mv, refs, refs, ri, &se);
	expect2(&got, &want, 0, 8, 8, 62, "two-stage extreme, bi, explicit");
	if (!same_pic(&got, &want, "known answers, impulses and extremes"))
		resync(&want, &got);
	pic_free(&r0);
	pic_free(&r1);
	pic_free(&got);
	pic_free(&want);
}

/* calls outside the contract write nothing: no used list, block sizes outside 1..64, blocks not inside dst */
static void guards(void)
{
	static const int bad[][5] = {              /* x_pb, y_pb, n_pb_w, n_pb_h, dir */
		{ 0, 0, 8, 8, 0 }, { 0, 0, 0, 8, 1 }, { 0, 0, 8, 0, 2 }, { 0, 0, 65, 8, 3 }, { 0, 0, 8, 68, 1 },
		{ -4, 0, 8, 8, 1 }, { 0, -4, 8, 8, 3 }, { 28, 0, 8, 8, 1 }, { 0, 32, 4, 4, 2 }, { 64, 64, 64, 64, 3 },
	};
	hevc_pic r, got, want;
	hevc_slice_ent se;
	const int16_t mv[2][2] = { { 5, -3 }, { -7, 2 } };
	const int ri[2] = { 0, 0 };
	const hevc_pic *refs[2];

	pic_new(&r, 32, 32, 0);
	fill_pic(&r);
	pic_new(&got, 32, 32, 4);
	pic_clone(&want, &got);
	refs[0] = refs[1] = &r;
	memset(&se, 0, sizeof(se));
	for (size_t k = 0; k < sizeof(bad) / sizeof(bad[0]); k++) {
		char what[80];

		hevc_inter_pu(&got, bad[k][0], bad[k][1], bad[k][2], bad[k][3], bad[k][4], mv, refs, ri, &se);
		snprintf(what, sizeof(what), "call outside the contract (%d,%d) %dx%d dir %d writes nothing", bad[k][0],
		         bad[k][1], bad[k][2], bad[k][3], bad[k][4]);
		same_pic(&got, &want, what);
		cases++;
	}
	pic_free(&r);
	pic_free(&got);
	pic_free(&want);
}

/* a random vector component whose low three bits are `low3` (the 1/8 chroma fraction; the luma fraction is
   low3 & 3), for a block at pos (size n) in a reference of size `size`: the block lands anywhere in the picture, on
   one of its edges, across them, far outside, or the vector is at the int16 limits */
static int16_t rnd_mv(int low3, int pos, int n, int size)
{
	int q;                                     /* the vector >> 3, in chroma samples (two luma samples) */

	switch (rnd_in(0, 7)) {
	case 0: case 1: case 2:                    /* from just outside the left / top edge to just outside the other */
		q = rnd_in((-pos - n - 12) / 2, (size - pos + 12) / 2);
		break;
	case 3: case 4:                            /* on the left / top or the right / bottom edge */
		q = ((rnd() & 1 ? rnd_in(-n - 8, 8) : rnd_in(size - n - 8, size + 8)) - pos) / 2;
		break;
	case 5:
		q = rnd_in((-pos - n - 300) / 2, (size - pos + 300) / 2);
		break;
	case 6:
		q = rnd_in(-4096, 4095);
		break;
	default:
		q = rnd() & 1 ? -4096 : 4095;          /* -32768 + low3 .. 32760 + low3 */
		break;
	}
	q = Clip3(-4096, 4095, q);
	return (int16_t)(q * 8 + low3);
}

/* LumaWeightLX / ChromaWeightLX: ( 1 << denominator ) + delta with delta -128..127 (7.4.7.3), so -127..255 over
   all denominators; also plain -128..127 regardless of the denominator */
static int rnd_weight(int log2_wd)
{
	switch (rnd_in(0, 7)) {
	case 0:
		return 1 << log2_wd;                   /* weight flag 0 */
	case 1:
		return (1 << log2_wd) + (rnd() & 1 ? -128 : 127);
	case 2:
		return rnd_in(-128, 127);
	default:
		return (1 << log2_wd) + rnd_in(-128, 127);
	}
}

static int rnd_offset(void)                    /* -128..127 */
{
	switch (rnd_in(0, 7)) {
	case 0:
		return 0;
	case 1:
		return rnd() & 1 ? -128 : 127;
	default:
		return rnd_in(-128, 127);
	}
}

static void rnd_weights(hevc_slice_ent *se, int wp)
{
	se->wp = (uint8_t)wp;
	se->luma_log2_wd = (uint8_t)rnd_in(0, 7);
	se->chroma_log2_wd = (uint8_t)rnd_in(0, 7);
	for (int x = 0; x < 2; x++)
		for (int i = 0; i < HEVC_MAX_REFS; i++) {
			se->luma_w[x][i] = (int16_t)rnd_weight(se->luma_log2_wd);
			se->luma_o[x][i] = (int16_t)rnd_offset();
			for (int j = 0; j < 2; j++) {
				se->chroma_w[x][i][j] = (int16_t)rnd_weight(se->chroma_log2_wd);
				se->chroma_o[x][i][j] = (int16_t)rnd_offset();
			}
		}
}

static void sweep(void)
{
	static const int sizes[8] = { 4, 8, 12, 16, 24, 32, 48, 64 };
	static const char *const mode_name[4] = { "L0", "L1", "bi", "bi, one picture twice" };
	hevc_pic gray;                             /* the picture 8.3.3.2 generates for a missing reference */

	pic_new(&gray, 16, 16, 0);
	for (int c = 0; c < 3; c++)
		for (int y = 0; y < plane_h(&gray, c); y++)
			for (int x = 0; x < plane_w(&gray, c); x++)
				put(&gray, c, x, y, 1 << (BitDepthY - 1));

	for (int si = 0; si < 64; si++)
		for (int mode = 0; mode < 4; mode++) {
			const int w = sizes[si & 7], h = sizes[si >> 3];
			/* the current picture: the block fits, even and odd sizes */
			const int pw = w + 4 * rnd_in(0, 12) + (rnd() & 1 ? rnd_in(0, 7) : 0);
			const int ph = h + 4 * rnd_in(0, 12) + (rnd() & 1 ? rnd_in(0, 7) : 0);
			hevc_pic r[2], got, want;

			pic_new(&got, pw, ph, -1);
			pic_clone(&want, &got);
			for (int k = 0; k < 2; k++) {
				/* a reference of the current picture's size (as in a stream), or of any size from 2x2 up */
				if (rnd() % 4)
					pic_new(&r[k], pw, ph, -1);
				else
					pic_new(&r[k], rnd_in(2, 150), rnd_in(2, 150), -1);
				fill_pic(&r[k]);
			}
			for (int wp = 0; wp < 2; wp++)
				for (int frac = 0; frac < 64; frac++) {
					const int x_pb = 4 * rnd_in(0, (pw - w) / 4), y_pb = 4 * rnd_in(0, (ph - h) / 4);
					const int dir = mode == 0 ? 1 : mode == 1 ? 2 : 3;
					const int frac1 = (frac * 5 + 3) & 63;   /* L1 runs through all 64 pairs too */
					const hevc_pic *ref_spec[2], *ref_mod[2];
					int16_t mv[2][2];
					int ref_idx[2];
					hevc_slice_ent se;
					char what[160];

					memset(&se, 0, sizeof(se));
					rnd_weights(&se, wp);  /* the default case gets weights too; it must ignore them */
					ref_spec[0] = &r[0];
					ref_spec[1] = mode == 3 ? &r[0] : &r[1];
					mv[0][0] = rnd_mv(frac & 7, x_pb, w, ref_spec[0]->w);
					mv[0][1] = rnd_mv(frac >> 3, y_pb, h, ref_spec[0]->h);
					mv[1][0] = rnd_mv(frac1 & 7, x_pb, w, ref_spec[1]->w);
					mv[1][1] = rnd_mv(frac1 >> 3, y_pb, h, ref_spec[1]->h);
					ref_idx[0] = rnd_in(0, HEVC_MAX_REFS - 1);
					ref_idx[1] = rnd_in(0, HEVC_MAX_REFS - 1);
					if (mode == 3 && rnd() & 1)
						mv[1][0] = mv[0][0], mv[1][1] = mv[0][1];
					if (mode == 3 && rnd() & 1)
						ref_idx[1] = ref_idx[0];
					/* the unused list: garbage that must not matter */
					if (!(dir & 1)) {
						ref_spec[0] = rnd() & 1 ? NULL : &r[1];
						ref_idx[0] = rnd() & 1 ? -1 : rnd_in(-50, 50);
					}
					if (!(dir & 2)) {
						ref_spec[1] = rnd() & 1 ? NULL : &r[1];
						ref_idx[1] = rnd() & 1 ? -1 : rnd_in(-50, 50);
					}
					ref_mod[0] = ref_spec[0], ref_mod[1] = ref_spec[1];
					/* now and then a used list without a reference picture */
					for (int k = 0; k < 2; k++)
						if ((dir >> k & 1) && rnd() % 48 == 0) {
							ref_mod[k] = NULL;
							ref_spec[k] = &gray;
						}
					run_pu(&got, &want, x_pb, y_pb, w, h, dir, mv, ref_mod, ref_spec, ref_idx, &se);
					snprintf(what, sizeof(what),
					         "%dx%d at (%d,%d) %s %s, mv L0 (%d,%d) L1 (%d,%d), refIdx %d %d, ref %dx%d / %dx%d%s",
					         w, h, x_pb, y_pb, mode_name[mode], wp ? "explicit" : "default", mv[0][0], mv[0][1],
					         mv[1][0], mv[1][1], ref_idx[0], ref_idx[1], r[0].w, r[0].h, r[1].w, r[1].h,
					         (ref_mod[0] != ref_spec[0] || ref_mod[1] != ref_spec[1]) ? ", missing reference" : "");
					if (!same_pic(&got, &want, what))
						resync(&want, &got);
				}
			pic_free(&r[0]);
			pic_free(&r[1]);
			pic_free(&got);
			pic_free(&want);
		}
	pic_free(&gray);
}

/* the largest picture of version 1 (HEVC_MAX_W x HEVC_MAX_H): blocks at its corners, edges and inside, vectors near,
   across the edges and far outside, uni and bi, default and explicit */
static void big_picture(void)
{
	static const int sizes[8] = { 4, 8, 12, 16, 24, 32, 48, 64 };
	hevc_pic r[2], got, want;

	pic_new(&got, HEVC_MAX_W, HEVC_MAX_H, 0);
	pic_clone(&want, &got);
	for (int k = 0; k < 2; k++) {
		pic_new(&r[k], HEVC_MAX_W, HEVC_MAX_H, rnd_in(0, 64));
		fill_pic(&r[k]);
	}
	for (int n = 0; n < 192; n++) {
		const int w = sizes[rnd_in(0, 7)], h = sizes[rnd_in(0, 7)], dir = rnd_in(1, 3);
		const int x_pb = rnd() & 1 ? (rnd() & 1 ? 0 : HEVC_MAX_W - w) : 4 * rnd_in(0, (HEVC_MAX_W - w) / 4);
		const int y_pb = rnd() & 1 ? (rnd() & 1 ? 0 : HEVC_MAX_H - h) : 4 * rnd_in(0, (HEVC_MAX_H - h) / 4);
		const hevc_pic *refs[2] = { dir & 1 ? &r[0] : NULL, dir & 2 ? &r[1] : NULL };
		int16_t mv[2][2];
		const int ref_idx[2] = { rnd_in(0, HEVC_MAX_REFS - 1), rnd_in(0, HEVC_MAX_REFS - 1) };
		hevc_slice_ent se;
		char what[120];

		memset(&se, 0, sizeof(se));
		rnd_weights(&se, (int)(rnd() & 1));
		for (int k = 0; k < 2; k++) {
			mv[k][0] = rnd_mv(rnd_in(0, 7), x_pb, w, HEVC_MAX_W);
			mv[k][1] = rnd_mv(rnd_in(0, 7), y_pb, h, HEVC_MAX_H);
		}
		run_pu(&got, &want, x_pb, y_pb, w, h, dir, mv, refs, refs, ref_idx, &se);
		snprintf(what, sizeof(what), "%dx%d picture: %dx%d at (%d,%d) dir %d %s, mv L0 (%d,%d) L1 (%d,%d)", HEVC_MAX_W,
		         HEVC_MAX_H, w, h, x_pb, y_pb, dir, se.wp ? "explicit" : "default", mv[0][0], mv[0][1], mv[1][0],
		         mv[1][1]);
		if (!same_pic(&got, &want, what))
			resync(&want, &got);
	}
	pic_free(&r[0]);
	pic_free(&r[1]);
	pic_free(&got);
	pic_free(&want);
}

int main(int argc, char **argv)
{
	const unsigned long long seed = argc > 1 ? strtoull(argv[1], NULL, 0) : 20261129ull;
	long before;

	rng_state = seed * 0x9E3779B97F4A7C15ull + 1;
	printf("test_inter: seed %llu\n", seed);

	before = failures;
	check_tables();
	printf("tables: %s\n", failures == before ? "ok" : "FAILED");

	before = failures;
	known_answers();
	printf("known answers: %s (%ld blocks)\n", failures == before ? "ok" : "FAILED", cases);

	before = failures;
	guards();
	printf("calls outside the contract: %s\n", failures == before ? "ok" : "FAILED");

	before = failures;
	{
		const long c0 = cases, s0 = samples;

		sweep();
		printf("sweep: %s (%ld blocks, %ld samples compared with the clauses)\n", failures == before ? "ok" : "FAILED",
		       cases - c0, samples - s0);
	}

	before = failures;
	big_picture();
	printf("%dx%d picture: %s\n", HEVC_MAX_W, HEVC_MAX_H, failures == before ? "ok" : "FAILED");
	if (failures) {
		printf("INTER TESTS FAIL (%ld failures)\n", failures);
		return 1;
	}
	printf("INTER TESTS PASS\n");
	return 0;
}
