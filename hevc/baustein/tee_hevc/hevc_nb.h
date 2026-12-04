/* TEE HEVC building block - made by hevc/baustein/make_baustein.sh from hevc/common/hevc_nb.h; do not edit here: change the
   project's file and run the script again. */
/* TEE HEVC - the entropy side's neighbour information: ONE interface for the parser (hevc_ctu.c), the motion
 * derivation (hevc_mv.c) and the BS derivation (hevc_bs.c), with two backends chosen at compile time.
 *
 *   picture maps (default: the Mac model, hevcdec, the PPU build)
 *       whole-picture arrays: hevc_picmaps (motion, f4 flags, QpY per 4x4 block, the CTBs' slice table index),
 *       ctb_slice_addr and MinTbAddrZs of hevc_avail (6.4.1), and the parser's own maps (CtDepth and cu_skip_flag per
 *       minimum coding block, IntraPredModeY per 4x4 block, SAO per CTB). Byte for byte the maps of hevc_ctu.h.
 *
 *   window maps (HEVC_NB_WINDOW: the SPU entropy program and its Mac simulation; needs HEVC_SPU's intrinsics)
 *       only what an SPU holds: the current CTB's 4x4 data framed by the left CTB's right 4x4 column and the bottom
 *       4x4 row of the CTB row above (with the entries above left and above right), line buffers of that bottom row
 *       for every 4x4 column of the picture (motion, f4, CtDepth, cu_skip_flag), the SAO parameters of the left CTB
 *       and of the CTB row above, the collocated picture's 16x16 motion around the current CTB (the program DMAs
 *       it in) and the right column of the CTB decoded last (the boundary state of hevc_ejob.h). Availability
 *       without MinTbAddrZs: inside the current CTB by the z-order of the minimum TB coordinates (bit interleaving),
 *       outside it by CTB address (decoded = an earlier address) and slice membership (independent slices only: a
 *       decoded CTB is in the current slice iff its address >= SliceAddrRs, as bits of lt_in per CTB); one tile.
 *       Quadword code throughout (fixed numbers of row stores, no inner loops). Intra blocks leave their motion
 *       entries as they were (every reader of motion tests f4's HEVC_F4_INTRA first), and the SPU parser writes a
 *       coding unit's CtDepth, cu_skip_flag, QpY and an inter CU's IntraPredModeY (DC) at its end in one pass
 *       (hevc_nbw_cu_maps): no clause reads them for the coding unit itself.
 *
 * Positions are luma sample positions in the picture. A reader may be asked only for what the clauses read: the
 * current CTB, the left column (x = x_ctb - 1) and the row above (y = y_ctb - 1, x = x_ctb - 1 .. x_ctb + CtbSizeY) -
 * motion and f4 there, CtDepth and cu_skip_flag left and above, IntraPredModeY left (B is never taken from the CTB row
 * above, 8.4.2), QpY inside the current CTB only (8.6.1 takes qPY_A / qPY_B from the current CTB) - and where the
 * clause has an availability test, only after it said "available". Writers take rectangles inside the current CTB
 * (sizes multiples of 4).
 *
 * The CTB protocol (parser): hevc_nb_ctb_begin (with the CTB's address, column and row - the SPU divides in software,
 * the parser counts them) before a CTB's syntax, hevc_nb_ctb_end after its BS; the window backend moves the frame
 * there (left column from the CTB before, row above from the line buffers) and updates the line buffers. */
#ifndef HEVC_NB_H
#define HEVC_NB_H

#include <string.h>

#include "hevc.h"
#include "hevc_avail.h"

/* z-order of 4-bit coordinates: bit i of v moves to bit 2i */
static inline __attribute__((unused)) unsigned hevc_nb_spread4(unsigned v)
{
	v &= 15;
	v = (v | v << 2) & 0x33;
	return (v | v << 1) & 0x55;
}

#ifndef HEVC_NB_WINDOW
/* ==== picture maps ============================================================================================== */
typedef struct {
	/* the SPS's geometry */
	int pic_w, pic_h, log2_ctb, pic_w_ctb, w4;
	int log2_min_cb, w_cb;                   /* the parser's minimum CB maps */
	int pml;                                 /* Log2ParMrgLevel */
	/* the current slice and CTB */
	uint32_t slice_addr;                     /* SliceAddrRs */
	int ctb_addr, x_ctb, y_ctb;
	const hevc_slice_ent *se;                /* the current slice's table entry */
	/* the maps */
	const hevc_avail *avail;
	uint32_t *ctb_slice_addr;                /* SliceAddrRs per decoded CTB, HEVC_NO_SLICE before */
	hevc_picmaps *maps;
	uint8_t *ct_depth, *skip;                /* [h_cb * w_cb] (the parser's) */
	uint8_t *ipm;                            /* [h4 * w4] IntraPredModeY (the parser's) */
	hevc_sao_ctb *sao;                       /* [pic_size_ctb] (the parser's) */
	const hevc_pic *col_pic;                 /* the collocated picture, NULL without TMVP */
} hevc_nb;

/* 6.4.1 for a left (x - 1, y) or above (x, y - 1) neighbour of a block of the current CTB at a position that
   precedes it in z-scan order: inside the current CTB it is available; else when it lies in the picture and in a
   decoded CTB of the current slice */
static inline int hevc_nb_avail_lt(const hevc_nb *nb, int xn, int yn)
{
	if (xn < 0 || yn < 0)
		return 0;
	if (xn >= nb->x_ctb && yn >= nb->y_ctb)
		return 1;
	return nb->ctb_slice_addr[(yn >> nb->log2_ctb) * nb->pic_w_ctb + (xn >> nb->log2_ctb)] == nb->slice_addr;
}

/* 6.4.1 (z-scan order availability) of (xn, yn) for the current block at (xc, yc) */
static inline int hevc_nb_avail_zs(const hevc_nb *nb, int xc, int yc, int xn, int yn)
{
	return hevc_avail_zs(nb->avail, nb->ctb_slice_addr, xc, yc, xn, yn);
}

/* 6.4.2 (prediction block availability, without the MODE_INTRA test) */
static inline int hevc_nb_avail_pb(const hevc_nb *nb, int x_cb, int y_cb, int n_cb_s, int x_pb, int y_pb, int n_pb_w,
                                   int n_pb_h, int part_idx, int xn, int yn)
{
	return hevc_avail_pb(nb->avail, nb->ctb_slice_addr, x_cb, y_cb, n_cb_s, x_pb, y_pb, n_pb_w, n_pb_h, part_idx, xn,
	                     yn);
}

static inline size_t hevc_nb_i4(const hevc_nb *nb, int x, int y)
{
	return (size_t)(y >> 2) * (size_t)nb->w4 + (size_t)(x >> 2);
}

static inline unsigned hevc_nb_f4(const hevc_nb *nb, int x, int y)
{
	return nb->maps->f4[hevc_nb_i4(nb, x, y)];
}

static inline const hevc_mvf *hevc_nb_mvf(const hevc_nb *nb, int x, int y)
{
	return &nb->maps->mvf[hevc_nb_i4(nb, x, y)];
}

static inline unsigned hevc_nb_qp(const hevc_nb *nb, int x, int y)
{
	return nb->maps->qp4[hevc_nb_i4(nb, x, y)];
}

static inline unsigned hevc_nb_ipm(const hevc_nb *nb, int x, int y)
{
	return nb->ipm[hevc_nb_i4(nb, x, y)];
}

static inline unsigned hevc_nb_ct_depth(const hevc_nb *nb, int x, int y)
{
	return nb->ct_depth[(size_t)(y >> nb->log2_min_cb) * (size_t)nb->w_cb + (size_t)(x >> nb->log2_min_cb)];
}

static inline unsigned hevc_nb_skip(const hevc_nb *nb, int x, int y)
{
	return nb->skip[(size_t)(y >> nb->log2_min_cb) * (size_t)nb->w_cb + (size_t)(x >> nb->log2_min_cb)];
}

/* f4 |= all on every 4x4 block of the rectangle, | left on its left column, | top on its top row */
static inline void hevc_nb_f4_or(hevc_nb *nb, int x, int y, int w, int h, unsigned all, unsigned left, unsigned top)
{
	const int w4 = nb->w4, bw = w >> 2, bh = h >> 2;
	uint8_t *p = nb->maps->f4 + hevc_nb_i4(nb, x, y);

	for (int j = 0; j < bh; j++, p += w4)
		for (int i = 0; i < bw; i++)
			p[i] |= (uint8_t)(all | (i == 0 ? left : 0) | (j == 0 ? top : 0));
}

static inline void hevc_nb_map4(const hevc_nb *nb, uint8_t *map, int x, int y, int w, int h, unsigned v)
{
	uint8_t *p = map + hevc_nb_i4(nb, x, y);

	for (int j = 0; j < h >> 2; j++, p += nb->w4)
		memset(p, (int)v, (size_t)(w >> 2));
}

static inline void hevc_nb_set_mvf(hevc_nb *nb, int x, int y, int w, int h, const hevc_mvf *mv)
{
	hevc_mvf *p = nb->maps->mvf + hevc_nb_i4(nb, x, y);

	for (int j = 0; j < h >> 2; j++, p += nb->w4)
		for (int i = 0; i < w >> 2; i++)
			p[i] = *mv;
}

static inline void hevc_nb_set_ipm(hevc_nb *nb, int x, int y, int w, int h, unsigned mode)
{
	hevc_nb_map4(nb, nb->ipm, x, y, w, h, mode);
}

static inline void hevc_nb_set_qp(hevc_nb *nb, int x, int y, int w, int h, unsigned qp)
{
	hevc_nb_map4(nb, nb->maps->qp4, x, y, w, h, qp);
}

/* CtDepth and cu_skip_flag of a coding unit */
static inline void hevc_nb_set_cu(hevc_nb *nb, int x, int y, int log2, unsigned depth, unsigned skip)
{
	const int l = nb->log2_min_cb, n = 1 << (log2 - l);
	uint8_t *pd = nb->ct_depth + (size_t)(y >> l) * (size_t)nb->w_cb + (size_t)(x >> l);
	uint8_t *ps = nb->skip + (pd - nb->ct_depth);

	for (int j = 0; j < n; j++, pd += nb->w_cb, ps += nb->w_cb) {
		memset(pd, (int)depth, (size_t)n);
		memset(ps, (int)skip, (size_t)n);
	}
}

/* SAO parameters of the left CTB / the CTB above (sao_merge_left_flag / sao_merge_up_flag), and of the current CTB
   for the CTBs after it */
static inline const hevc_sao_ctb *hevc_nb_sao_left(const hevc_nb *nb)
{
	return &nb->sao[nb->ctb_addr - 1];
}

static inline const hevc_sao_ctb *hevc_nb_sao_up(const hevc_nb *nb)
{
	return &nb->sao[nb->ctb_addr - nb->pic_w_ctb];
}

static inline void hevc_nb_sao_put(hevc_nb *nb, const hevc_sao_ctb *o)
{
	nb->sao[nb->ctb_addr] = *o;
}

/* a CTB starts (address ctb_addr = cy * PicWidthInCtbsY + cx): its position, and the picture maps' marks (CTB
   decoded, its slice). -1 when it was decoded before. */
static inline int hevc_nb_ctb_begin(hevc_nb *nb, int ctb_addr, int cx, int cy, int slice_idx)
{
	nb->ctb_addr = ctb_addr;
	nb->x_ctb = cx << nb->log2_ctb;
	nb->y_ctb = cy << nb->log2_ctb;
	if (nb->ctb_slice_addr[ctb_addr] != HEVC_NO_SLICE)
		return -1;
	nb->ctb_slice_addr[ctb_addr] = nb->slice_addr;
	nb->maps->ctb_slice[ctb_addr] = (int16_t)slice_idx;
	return 0;
}

static inline void hevc_nb_ctb_end(hevc_nb *nb)
{
	(void)nb;
}

/* TMVP: the collocated picture's 16x16 motion is there, and the block covering (x, y) */
static inline int hevc_nb_col_on(const hevc_nb *nb)
{
	return nb->col_pic && nb->col_pic->col;
}

static inline const hevc_colmv *hevc_nb_col(const hevc_nb *nb, int x, int y)
{
	return &nb->col_pic->col[(size_t)(y >> 4) * (size_t)nb->col_pic->col_w + (size_t)(x >> 4)];
}

/* BS: may in-loop filtering cross the boundary between the current CTB and the decoded CTB nb_addr on its left /
   above? (the boundary is the left / upper boundary of the current slice when nb_addr lies in another slice) */
static inline int hevc_nb_lf_cross(const hevc_nb *nb, int nb_addr)
{
	const int ni = nb->maps->ctb_slice[nb_addr];

	if (ni < 0)
		return 0;                            /* not decoded: nothing to filter against */
	if (nb->maps->slices[ni].slice_addr_rs == nb->se->slice_addr_rs)
		return 1;                            /* same slice (slice segments of one slice) */
	return nb->se->lf_across_slices != 0;
}

#else /* HEVC_NB_WINDOW */
/* ==== window maps =============================================================================================== */
#ifndef HEVC_SPU
#error "the window backend runs with the SPU program's intrinsics (HEVC_SPU)"
#endif
#include <spu_intrinsics.h>

#include "spe_simd.h"                        /* (hevc/ps3/spu_entropy: quadword helpers, the same on the Mac) */

#define HEVC_NBW_N      16                   /* 4x4 columns (rows) of the largest CTB */
#define HEVC_NBW_MS     (HEVC_NBW_N + 2)     /* motion window row: columns -1 .. N */
#define HEVC_NBW_BS     48                   /* byte map row: column -1 at byte 15, 0 .. 15 at 16 .. 31, 16 at 32 */
#define HEVC_NBW_ROWS   (HEVC_NBW_N + 1)     /* rows -1 .. N - 1 */
#define HEVC_NBW_LINE   (HEVC_MAX_W / 4 + 32)   /* line buffer columns: the picture, the CTB beyond, a margin */
#define HEVC_NBW_SAO    (HEVC_MAX_W / 16)    /* CTB columns at CTB 16 */
#define HEVC_NBW_COLW   (HEVC_NBW_N / 4 + 1) /* TMVP: 16x16 columns of the CTB and the one to its right */
#define HEVC_NBW_COLH   (HEVC_NBW_N / 4)     /* and its 16x16 rows */
#define HEVC_NBW_COLO   (HEVC_NBW_N / 4)     /* TMVP out (the CTB's own 16x16 blocks): entries per row */
#define HEVC_NBW_F4PAD  3                    /* spare f4 / ipm rows below the window (fixed row counts of 4) */
enum { HEVC_NBW_CTD = 0, HEVC_NBW_SKIP = 1, HEVC_NBW_IPM = 2, HEVC_NBW_QP = 3 };   /* cu_rows / cu_cols */

/* the SAO parameters of a CTB as the window keeps them: hevc_sao_ctb's bytes in two quadwords */
typedef union {
	hevc_sao_ctb s;
	spe_u8 q[2];
} hevc_nbw_sao;

typedef struct {
	/* the window (rows -1 .. N - 1 of 4x4 blocks; row -1 is the CTB row above's bottom row) */
	hevc_mvf mvf[HEVC_NBW_ROWS * HEVC_NBW_MS];
	uint8_t f4[(HEVC_NBW_ROWS + HEVC_NBW_F4PAD) * HEVC_NBW_BS];
	uint8_t ctd[HEVC_NBW_ROWS * HEVC_NBW_BS];        /* CtDepth */
	uint8_t skip[HEVC_NBW_ROWS * HEVC_NBW_BS];       /* cu_skip_flag */
	uint8_t ipm[(HEVC_NBW_ROWS + HEVC_NBW_F4PAD) * HEVC_NBW_BS];   /* IntraPredModeY (row -1 unused; spare rows: the
	                                                                  SPU parser's fixed row counts) */
	uint8_t qp[HEVC_NBW_ROWS * HEVC_NBW_BS];         /* QpY (current CTB only) */
	/* line buffers: the bottom 4x4 row of the CTB row above for every 4x4 column (entry x + 1 for column x) */
	hevc_mvf lmvf[HEVC_NBW_LINE];
	uint8_t lf4[HEVC_NBW_LINE], lctd[HEVC_NBW_LINE], lskip[HEVC_NBW_LINE];
	/* the right 4x4 column of the CTB decoded last (motion, f4), for a slice segment that starts after it */
	hevc_mvf rmvf[HEVC_NBW_N];
	uint8_t rf4[HEVC_NBW_N];
	/* the SPU parser's coding unit neighbours (hevc_ctu.c, ctu_tree_spu; kept in registers during a CTB, here between
	   CTBs): byte i of cu_rows[m] holds the value m (HEVC_NBW_CTD CtDepth, _SKIP cu_skip_flag, _IPM IntraPredModeY
	   - INTRA_DC for inter and PCM coding units -, _QP QpY) of the coding unit that last covered 4x4 row i of the
	   CTB, byte i of cu_cols[m] that of the one that last covered 4x4 column i. Z-order decodes every row from left
	   to right and every column from top to bottom, so when a coding unit starts, row y's byte is the coding unit
	   left of it (the left CTB's right column at the CTB's left edge) and column x's byte the one above it (the CTB
	   row above's bottom row at the CTB's top edge, from the line buffers lctd / lskip). Neighbours that are not
	   available read as CtDepth 0, cu_skip_flag 0 and INTRA_DC - the values every reader then takes - and IntraPredModeY
	   is INTRA_DC above the CTB (8.4.2 never takes B from the CTB row above): the readers test nothing. QpY is read
	   inside the CTB only (8.6.1). */
	spe_u8 cu_rows[4], cu_cols[4];
	/* SAO of the left CTB and of the CTB above, per CTB column (32 bytes each: the SPU parser copies them as two
	   quadwords) */
	hevc_nbw_sao sao_left;
	hevc_nbw_sao sao_line[HEVC_NBW_SAO];
	/* TMVP: the collocated picture's 16x16 motion, [row][column] relative to the current CTB (the program's) */
	const hevc_colmv *col;
	int col_on;
	/* geometry */
	int pic_w, pic_h, log2_ctb, ctb_size, n, pic_w_ctb, log2_min_tb, pml;
	/* the current slice and CTB */
	uint32_t slice_addr;
	int ctb_addr, x_ctb, y_ctb, x4c, y4c, cx;  /* cx: CTB column */
	unsigned lt_in;                          /* hevc_nb_avail_lt by position class (bit 0 inside the CTB, 1 the
	                                            left CTB, 2 the one above, 3 above left, 6 above right) */
	int prev_addr;                           /* the CTB in the window before (-1: none) */
	const hevc_slice_ent *se;
} hevc_nb;

/* the one window of the SPU program */
static hevc_nb hevc_nbw __attribute__((aligned(128), unused));

/* (the quadword code needs every map, every motion entry and the line buffers on quadwords) */
_Static_assert(offsetof(hevc_nb, mvf) % 16 == 0 && offsetof(hevc_nb, f4) % 16 == 0 && offsetof(hevc_nb, ctd) % 16 == 0 &&
               offsetof(hevc_nb, skip) % 16 == 0 && offsetof(hevc_nb, ipm) % 16 == 0 && offsetof(hevc_nb, qp) % 16 == 0 &&
               offsetof(hevc_nb, lmvf) % 16 == 0 && offsetof(hevc_nb, lf4) % 16 == 0 &&
               offsetof(hevc_nb, lctd) % 16 == 0 && offsetof(hevc_nb, lskip) % 16 == 0 &&
               offsetof(hevc_nb, rmvf) % 16 == 0 && offsetof(hevc_nb, cu_rows) % 16 == 0 &&
               sizeof(hevc_mvf) == 16 && HEVC_NBW_BS % 16 == 0, "hevc_nb: quadword layout");

static inline int hevc_nbw_bi(const hevc_nb *nb, int x, int y)    /* byte maps */
{
	return ((y >> 2) - nb->y4c + 1) * HEVC_NBW_BS + 16 + (x >> 2) - nb->x4c;
}

static inline int hevc_nbw_mi(const hevc_nb *nb, int x, int y)    /* motion */
{
	return ((y >> 2) - nb->y4c + 1) * HEVC_NBW_MS + 1 + (x >> 2) - nb->x4c;
}

/* the left, above or above-left CTB: decoded; in the slice iff not before SliceAddrRs (precomputed per CTB by
   hevc_nb_ctb_begin; outside the picture the CTB's flags are 0) */
static inline int hevc_nb_avail_lt(const hevc_nb *nb, int xn, int yn)
{
	const unsigned l = xn < nb->x_ctb, u = yn < nb->y_ctb, r = xn >= nb->x_ctb + nb->ctb_size;

	return (int)(nb->lt_in >> (l | u << 1 | (r & u) << 2)) & 1;
}

/* z-order within the CTB of the minimum TB at (x, y) */
static inline unsigned hevc_nbw_z(const hevc_nb *nb, int x, int y)
{
	const int m = nb->ctb_size - 1;

	return hevc_nb_spread4((unsigned)((x & m) >> nb->log2_min_tb)) |
	       hevc_nb_spread4((unsigned)((y & m) >> nb->log2_min_tb)) << 1;
}

static inline int hevc_nb_avail_zs(const hevc_nb *nb, int xc, int yc, int xn, int yn)
{
	int dx, dy;

	if (xn < 0 || yn < 0 || xn >= nb->pic_w || yn >= nb->pic_h)
		return 0;
	dx = (xn >> nb->log2_ctb) - (nb->x_ctb >> nb->log2_ctb);
	dy = (yn >> nb->log2_ctb) - (nb->y_ctb >> nb->log2_ctb);
	if (dx | dy) {
		/* another CTB: decoded when its address is lower (raster = decoding order, one tile), in the slice when
		   not before SliceAddrRs */
		const int cn = nb->ctb_addr + dy * nb->pic_w_ctb + dx;

		return cn < nb->ctb_addr && cn >= (int)nb->slice_addr;
	}
	(void)xc;
	(void)yc;
	return hevc_nbw_z(nb, xn, yn) <= hevc_nbw_z(nb, xc, yc);
}

static inline int hevc_nb_avail_pb(const hevc_nb *nb, int x_cb, int y_cb, int n_cb_s, int x_pb, int y_pb, int n_pb_w,
                                   int n_pb_h, int part_idx, int xn, int yn)
{
	const int same_cb = x_cb <= xn && y_cb <= yn && x_cb + n_cb_s > xn && y_cb + n_cb_s > yn;

	if (!same_cb)
		return hevc_nb_avail_zs(nb, x_pb, y_pb, xn, yn);
	/* the second PU of an NxN split must not use the third (not decoded yet) */
	if ((n_pb_w << 1) == n_cb_s && (n_pb_h << 1) == n_cb_s && part_idx == 1 && y_cb + n_pb_h <= yn &&
	    x_cb + n_pb_w > xn)
		return 0;
	return 1;
}

static inline unsigned hevc_nb_f4(const hevc_nb *nb, int x, int y)
{
	return nb->f4[hevc_nbw_bi(nb, x, y)];
}

static inline const hevc_mvf *hevc_nb_mvf(const hevc_nb *nb, int x, int y)
{
	return &nb->mvf[hevc_nbw_mi(nb, x, y)];
}

static inline unsigned hevc_nb_qp(const hevc_nb *nb, int x, int y)
{
	return nb->qp[hevc_nbw_bi(nb, x, y)];
}

#ifdef HEVC_NBW_CU_IPM
/* (the SPU parser) IntraPredModeY of the current intra coding unit's prediction blocks and their grid: word 0 the
   coding unit's x, word 1 its y, word 2 log2 of a prediction block's size, word 3 the blocks' modes in z-order from
   its top byte. What hevc_nb_ipm returns for a position inside that coding unit: the parser's one reader,
   residual_coding's scanIdx, reads its own transform block's position only, which lies inside the coding unit being
   parsed - the ipm map is not kept. (A named static, written whole: no store through a pointer, which GCC would take
   for one into anything.) */
static spe_u32 hevc_nbw_cu_ipm __attribute__((unused));

static inline unsigned hevc_nb_ipm(const hevc_nb *nb, int x, int y)
{
	const spe_u32 t = hevc_nbw_cu_ipm;
	const uint32_t l = spe_word_at(t, 8);
	/* (a position outside the coding unit - an inter coding unit's, whose mode no one takes - reads any of the 4) */
	const uint32_t i = ((((uint32_t)y - spe_word_at(t, 4)) >> l) << 1 | (((uint32_t)x - spe_word0(t)) >> l)) & 3;

	(void)nb;
	return (spe_word_at(t, 12) >> (24 - 8 * i)) & 0xFF;
}
#else
static inline unsigned hevc_nb_ipm(const hevc_nb *nb, int x, int y)
{
	return nb->ipm[hevc_nbw_bi(nb, x, y)];
}
#endif

static inline unsigned hevc_nb_ct_depth(const hevc_nb *nb, int x, int y)
{
	return nb->ctd[hevc_nbw_bi(nb, x, y)];
}

static inline unsigned hevc_nb_skip(const hevc_nb *nb, int x, int y)
{
	return nb->skip[hevc_nbw_bi(nb, x, y)];
}

/* the byte mask of the 4x4 columns [x4, x4 + w4) of a byte map row's quadword (columns 0 .. 15) */
static inline vec_uchar16 hevc_nbw_cols(int x4, int w4)
{
	/* (all ones shifted left by 16 - w4 bytes, then right by x4: two byte shifts, no mask arithmetic and fsmb) */
	return spe_shrq(spe_shlq(spe_splat8(0xFF), 16 - w4), x4);
}

/* a byte map rectangle inside the current CTB: one quadword per row */
static inline void hevc_nbw_fill(const hevc_nb *nb, uint8_t *map, int x, int y, int w, int h, unsigned v)
{
	const int x4 = (x >> 2) - nb->x4c;
	const vec_uchar16 m = hevc_nbw_cols(x4, w >> 2), vv = spu_splats((unsigned char)v);
	vec_uchar16 *q = (vec_uchar16 *)(map + ((y >> 2) - nb->y4c + 1) * HEVC_NBW_BS + 16);

	for (int j = 0; j < h >> 2; j++, q += HEVC_NBW_BS / 16)
		*q = spu_sel(*q, vv, m);
}

/* f4 |= all on the 4x4 blocks [x4, x4 + w4) x [y4, y4 + h4) of the CTB (4x4 positions in it), | left on the first
   column, | top on the first row. Up to 4 rows without a branch: the rows past the rectangle get 0 (the map has
   HEVC_NBW_F4PAD spare rows below the window); taller rectangles row by row. */
static inline __attribute__((always_inline)) void hevc_nbw_f4_or4(hevc_nb *nb, int x4, int y4, int w4, int h4, unsigned all,
                                                                  unsigned left, unsigned top)
{
	const spe_u8 m = hevc_nbw_cols(x4, w4), m1 = hevc_nbw_cols(x4, 1);
	const spe_u8 rest = (m & spe_splat8(all)) | (m1 & spe_splat8(left));
	spe_u8 *const q = (spe_u8 *)(void *)(nb->f4 + ((y4 + 1) << 5) + ((y4 + 1) << 4) + 16);

	q[0] |= rest | (m & spe_splat8(top));
	if (__builtin_expect(h4 <= 4, 1)) {
		/* (the rows inside the rectangle: word compares, no fsmb) */
		const spe_u32 vh = spe_splat32((uint32_t)h4);

		q[3] |= rest & spe_u8_of32(spe_cgt32u(vh, spe_splat32(1)));
		q[6] |= rest & spe_u8_of32(spe_cgt32u(vh, spe_splat32(2)));
		q[9] |= rest & spe_u8_of32(spe_cgt32u(vh, spe_splat32(3)));
	} else {
		for (int j = 1; j < h4; j++)
			q[3 * j] |= rest;
	}
}

static inline void hevc_nb_f4_or(hevc_nb *nb, int x, int y, int w, int h, unsigned all, unsigned left, unsigned top)
{
	hevc_nbw_f4_or4(nb, (x >> 2) - nb->x4c, (y >> 2) - nb->y4c, w >> 2, h >> 2, all, left, top);
}

/* a motion entry as one quadword (the SPU program's callers keep theirs quadword aligned; the Mac's tests may not) */
static inline __attribute__((always_inline)) spe_u32 hevc_nbw_mvq(const hevc_mvf *mv)
{
#ifdef __SPU__
	return *(const spe_u32 *)(const void *)mv;
#else
	spe_u32 q;

	memcpy(&q, mv, sizeof(q));
	return q;
#endif
}

/* (every motion entry of the window is a quadword of its own: one store each). A row takes a fixed number of stores
   (16, 8 or 4) at byte offsets that stop at the rectangle's last column - a column stored twice gets the same value -
   so that the rows need no inner loop (whose exit would be a mispredicted branch per row) */
#define HEVC_NBW_ST(k) (*(spe_u32 *)(void *)(p + ((k) < last ? (k) : last) * 16) = m)
static inline void hevc_nb_set_mvf(hevc_nb *nb, int x, int y, int w, int h, const hevc_mvf *mv)
{
	char *p = (char *)(void *)(nb->mvf + hevc_nbw_mi(nb, x, y));
	const spe_u32 m = hevc_nbw_mvq(mv);
	const int last = (w >> 2) - 1, h4 = h >> 2;

	if (last >= 8) {
		for (int j = 0; j < h4; j++, p += HEVC_NBW_MS * 16) {
			HEVC_NBW_ST(0), HEVC_NBW_ST(1), HEVC_NBW_ST(2), HEVC_NBW_ST(3), HEVC_NBW_ST(4), HEVC_NBW_ST(5);
			HEVC_NBW_ST(6), HEVC_NBW_ST(7), HEVC_NBW_ST(8), HEVC_NBW_ST(9), HEVC_NBW_ST(10), HEVC_NBW_ST(11);
			HEVC_NBW_ST(12), HEVC_NBW_ST(13), HEVC_NBW_ST(14), HEVC_NBW_ST(15);
		}
	} else if (last >= 4) {
		for (int j = 0; j < h4; j++, p += HEVC_NBW_MS * 16) {
			HEVC_NBW_ST(0), HEVC_NBW_ST(1), HEVC_NBW_ST(2), HEVC_NBW_ST(3), HEVC_NBW_ST(4), HEVC_NBW_ST(5);
			HEVC_NBW_ST(6), HEVC_NBW_ST(7);
		}
	} else {
		for (int j = 0; j < h4; j++, p += HEVC_NBW_MS * 16) {
			HEVC_NBW_ST(0), HEVC_NBW_ST(1), HEVC_NBW_ST(2), HEVC_NBW_ST(3);
		}
	}
}
#undef HEVC_NBW_ST

static inline void hevc_nb_set_ipm(hevc_nb *nb, int x, int y, int w, int h, unsigned mode)
{
	hevc_nbw_fill(nb, nb->ipm, x, y, w, h, mode);
}

static inline void hevc_nb_set_qp(hevc_nb *nb, int x, int y, int w, int h, unsigned qp)
{
	hevc_nbw_fill(nb, nb->qp, x, y, w, h, qp);
}

static inline void hevc_nb_set_cu(hevc_nb *nb, int x, int y, int log2, unsigned depth, unsigned skip)
{
	hevc_nbw_fill(nb, nb->ctd, x, y, 1 << log2, 1 << log2, depth);
	hevc_nbw_fill(nb, nb->skip, x, y, 1 << log2, 1 << log2, skip);
}

/* the SPU parser's maps of a coding unit at its end, in one pass: CtDepth, cu_skip_flag, QpY and (ipm >= 0)
   IntraPredModeY. A fixed number of rows (16, 8 or 4; the rows after the CU's last row repeat it), no inner loop. */
#define HEVC_NBW_CU(k) do { const int r_ = (k) < last ? (k) : last; \
	spe_u8 *const a_ = (spe_u8 *)(void *)(nb->ctd + r_ * HEVC_NBW_BS); \
	spe_u8 *const b_ = (spe_u8 *)(void *)(nb->skip + r_ * HEVC_NBW_BS); \
	spe_u8 *const c_ = (spe_u8 *)(void *)(nb->qp + r_ * HEVC_NBW_BS); \
	spe_u8 *const d_ = (spe_u8 *)(void *)(nb->ipm + r_ * HEVC_NBW_BS); \
	a_[o] = spe_sel8(a_[o], vd, m); b_[o] = spe_sel8(b_[o], vs, m); c_[o] = spe_sel8(c_[o], vq, m); \
	d_[o] = spe_sel8(d_[o], vi, mi); } while (0)
static inline void hevc_nbw_cu_maps(hevc_nb *nb, int x, int y, int log2, unsigned depth, unsigned skip, unsigned qp,
                                    int ipm)
{
	const int x4 = (x >> 2) - nb->x4c, last = (1 << (log2 - 2)) - 1;
	const int o = (((y >> 2) - nb->y4c + 1) * HEVC_NBW_BS + 16) >> 4;   /* the rectangle's first row, quadwords */
	const spe_u8 m = hevc_nbw_cols(x4, last + 1), mi = ipm >= 0 ? m : spe_splat8(0);
	const spe_u8 vd = spe_splat8(depth), vs = spe_splat8(skip), vq = spe_splat8(qp), vi = spe_splat8((unsigned)ipm);

	if (last >= 8) {
		HEVC_NBW_CU(0); HEVC_NBW_CU(1); HEVC_NBW_CU(2); HEVC_NBW_CU(3); HEVC_NBW_CU(4); HEVC_NBW_CU(5);
		HEVC_NBW_CU(6); HEVC_NBW_CU(7); HEVC_NBW_CU(8); HEVC_NBW_CU(9); HEVC_NBW_CU(10); HEVC_NBW_CU(11);
		HEVC_NBW_CU(12); HEVC_NBW_CU(13); HEVC_NBW_CU(14); HEVC_NBW_CU(15);
	} else if (last >= 4) {
		HEVC_NBW_CU(0); HEVC_NBW_CU(1); HEVC_NBW_CU(2); HEVC_NBW_CU(3); HEVC_NBW_CU(4); HEVC_NBW_CU(5);
		HEVC_NBW_CU(6); HEVC_NBW_CU(7);
	} else {
		HEVC_NBW_CU(0); HEVC_NBW_CU(1); HEVC_NBW_CU(2); HEVC_NBW_CU(3);
	}
}
#undef HEVC_NBW_CU

static inline const hevc_sao_ctb *hevc_nb_sao_left(const hevc_nb *nb)
{
	return &nb->sao_left.s;
}

static inline const hevc_sao_ctb *hevc_nb_sao_up(const hevc_nb *nb)
{
	return &nb->sao_line[nb->cx].s;
}

static inline void hevc_nb_sao_put(hevc_nb *nb, const hevc_sao_ctb *o)
{
	nb->sao_left.s = *o;
	nb->sao_line[nb->cx].s = *o;
}

/* the same with hevc_sao_ctb's bytes in two quadwords (the SPU parser) */
static inline void hevc_nbw_sao_putq(hevc_nb *nb, spe_u8 q0, spe_u8 q1)
{
	hevc_nbw_sao *const l = &nb->sao_line[nb->cx];

	nb->sao_left.q[0] = q0;
	nb->sao_left.q[1] = q1;
	l->q[0] = q0;
	l->q[1] = q1;
}

/* a slice segment starts (before its first CTB) */
static inline void hevc_nbw_slice(hevc_nb *nb, int pic_w, int pic_h, int log2_ctb, int pic_w_ctb, int log2_min_tb,
                                  int pml, uint32_t slice_addr, const hevc_slice_ent *se)
{
	nb->pic_w = pic_w;
	nb->pic_h = pic_h;
	nb->log2_ctb = log2_ctb;
	nb->ctb_size = 1 << log2_ctb;
	nb->n = 1 << (log2_ctb - 2);
	nb->pic_w_ctb = pic_w_ctb;
	nb->log2_min_tb = log2_min_tb;
	nb->pml = pml;
	nb->slice_addr = slice_addr;
	nb->se = se;
	nb->prev_addr = -1;
}

/* a CTB starts: the left column from the CTB before it (or from the right column a slice segment before left), the
   row above from the line buffers, the CTB's f4 flags cleared (the parser ORs them in). Every other entry of the
   CTB is written by its coding units before anything reads it. */
/* the window's quadword rows (every row of a byte map is 3 quadwords: column -1 in byte 15 of the first, columns
   0 .. 15 the second, column 16 byte 0 of the third; every motion entry one quadword) */
#define HEVC_NBW_Q(map, row, k) (((spe_u8 *)(void *)(map))[(row) * (HEVC_NBW_BS / 16) + (k)])
#define HEVC_NBW_MQ(nb, i)      (((spe_u32 *)(void *)(nb)->mvf)[i])
#define HEVC_NBW_LQ(nb, i)      (((spe_u32 *)(void *)(nb)->lmvf)[i])

/* byte 15 of every row r of map (rows 0 .. n: -1 .. n - 1) from byte 15 + n (column n - 1 to column -1) */
static inline __attribute__((always_inline)) void hevc_nbw_left(uint8_t *map, int n, spe_u8 pat)
{
	for (int r = 0; r <= n; r++)
		HEVC_NBW_Q(map, r, 0) = spe_shuf(HEVC_NBW_Q(map, r, 0), HEVC_NBW_Q(map, r, 1), pat);
}

/* row -1 of a byte map from its line buffer: columns 0 .. 16 from entries l .. l + 16, column -1 from entry l - 1
   when corner is set */
static inline __attribute__((always_inline)) void hevc_nbw_above(uint8_t *map, const uint8_t *line, int l, int corner)
{
	const spe_u8 a = spe_load_u(line + l), c = spe_load_u(line + l + 1);   /* (the line buffers have slack) */

	HEVC_NBW_Q(map, 0, 1) = a;
	HEVC_NBW_Q(map, 0, 2) = spe_sel8(HEVC_NBW_Q(map, 0, 2), spe_rotq(c, 15), spe_bytes(0, 1));
	if (corner)
		map[15] = line[l - 1];
}

static inline int hevc_nb_ctb_begin(hevc_nb *nb, int ctb_addr, int cx, int cy, int slice_idx)
{
	const int n = nb->n;
	const spe_u8 zero = spe_splat8(0);

	(void)slice_idx;
	if (cx > 0 && nb->prev_addr == ctb_addr - 1) {
		/* the left CTB is the window's: its right column becomes the left column, the entry above its right
		   column the entry above left (byte 15 of each row's first quadword from byte n - 1 of its second) */
		const spe_u8 pat = spe_sel8((spe_u8){ 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15 },
		                            spe_splat8(0x10 + n - 1), spe_bytes(15, 1));

		for (int j = 0; j <= n; j++)
			HEVC_NBW_MQ(nb, j * HEVC_NBW_MS) = HEVC_NBW_MQ(nb, j * HEVC_NBW_MS + n);
		hevc_nbw_left(nb->f4, n, pat);
		hevc_nbw_left(nb->ctd, n, pat);
		hevc_nbw_left(nb->skip, n, pat);
		hevc_nbw_left(nb->ipm, n, pat);
	} else if (cx > 0) {
		/* the first CTB of a slice segment after another one: only the boundary strength looks across the slice
		   boundary - motion and f4 of the last CTB's right column (the other maps are unavailable there) */
		for (int j = 0; j < n; j++) {
			nb->mvf[(j + 1) * HEVC_NBW_MS] = nb->rmvf[j];
			nb->f4[(j + 1) * HEVC_NBW_BS + 15] = nb->rf4[j];
		}
	}
	nb->ctb_addr = ctb_addr;
	nb->cx = cx;
	nb->x4c = cx * n;
	nb->y4c = cy * n;
	nb->x_ctb = nb->x4c << 2;
	nb->y_ctb = nb->y4c << 2;
	{
		const int sa = (int)nb->slice_addr, up = ctb_addr - nb->pic_w_ctb;

		nb->lt_in = 1u | (unsigned)(cx > 0 && ctb_addr - 1 >= sa) << 1 | (unsigned)(cy > 0 && up >= sa) << 2 |
		            (unsigned)(cx > 0 && cy > 0 && up - 1 >= sa) << 3 | (unsigned)(cy > 0 && up + 1 >= sa) << 6;
	}
	if (cy > 0) {
		/* row -1, columns 0 .. 15 (N .. 15 unused for smaller CTBs; column N above right) and 16 */
		const int l = nb->x4c + 1;           /* line buffer entry of column x4c */
		const int corner = cx == 0 || nb->prev_addr != ctb_addr - 1;   /* (the left CTB was not in this window) */

		for (int i = 0; i <= n; i++)
			HEVC_NBW_MQ(nb, 1 + i) = HEVC_NBW_LQ(nb, l + i);
		if (corner)
			HEVC_NBW_MQ(nb, 0) = HEVC_NBW_LQ(nb, l - 1);
		hevc_nbw_above(nb->f4, nb->lf4, l, corner);
		hevc_nbw_above(nb->ctd, nb->lctd, l, corner);
		hevc_nbw_above(nb->skip, nb->lskip, l, corner);
	}
	for (int j = 1; j <= n; j++)
		HEVC_NBW_Q(nb->f4, j, 1) = zero;
	return 0;
}

/* a CTB is done: its bottom row into the line buffers */
static inline void hevc_nb_ctb_end(hevc_nb *nb)
{
	const int n = nb->n, l = nb->x4c + 1;

	for (int i = 0; i < n; i++)
		HEVC_NBW_LQ(nb, l + i) = HEVC_NBW_MQ(nb, n * HEVC_NBW_MS + 1 + i);
	spe_store_u(nb->lf4 + l, HEVC_NBW_Q(nb->f4, n, 1), n);
	spe_store_u(nb->lctd + l, HEVC_NBW_Q(nb->ctd, n, 1), n);
	spe_store_u(nb->lskip + l, HEVC_NBW_Q(nb->skip, n, 1), n);
	nb->prev_addr = nb->ctb_addr;
}

/* The SPU parser's CTB start and end (hevc_ctu.c): hevc_nb_ctb_begin / _end for the motion and f4 maps (the same
   values), without the byte maps ctd / skip / ipm / qp, whose neighbours the SPU parser takes from cu_rows / cu_cols
   instead; fixed numbers of rows (those of the largest CTB: what lies past a smaller CTB is not read), no loops with
   an exit to mispredict. */
/* the 16 bytes at p (any alignment; the quadword after p's is read too: the line buffers have slack), without a branch */
static inline __attribute__((always_inline)) spe_u8 hevc_nbw_load_u(const uint8_t *p)
{
	const uintptr_t a = (uintptr_t)p;
	const spe_u8 *const q = (const spe_u8 *)(const void *)(a & ~(uintptr_t)15);
	const int o = (int)(a & 15);

	/* (the first quadword shifted left by o bytes, the second right by 16 - o: nothing of it for o = 0) */
	return spe_shlq(q[0], o) | spe_shrq(q[1], 16 - o);
}

static inline int hevc_nbw_ctb_begin_spu(hevc_nb *nb, int ctb_addr, int cx, int cy)
{
	/* (& rather than &&: GCC makes a branch of every && in a value) */
	const int n = nb->n, log2_ctb = nb->log2_ctb, l2 = log2_ctb - 2, left = (cx > 0) & (nb->prev_addr == ctb_addr - 1);
	const int sa = (int)nb->slice_addr, up = ctb_addr - nb->pic_w_ctb, x4c = cx << l2, l = x4c + 1;
	const unsigned lt_in = 1u | (unsigned)((cx > 0) & (ctb_addr - 1 >= sa)) << 1 | (unsigned)((cy > 0) & (up >= sa)) << 2 |
	                       (unsigned)((cx > 0) & (cy > 0) & (up - 1 >= sa)) << 3 |
	                       (unsigned)((cy > 0) & (up + 1 >= sa)) << 6;
	const spe_u8 zero = spe_splat8(0);
	spe_u32 *const mq = (spe_u32 *)(void *)nb->mvf;
	const spe_u32 *const lq = (const spe_u32 *)(const void *)nb->lmvf + l;
	spe_u8 *const fq = (spe_u8 *)(void *)nb->f4;

	/* the left column from the window's column n - 1 (motion; f4 column -1, byte 15 of a row's first quadword: the
	   rest of that quadword is read by no one) and row -1 from the line buffers (motion columns 0 .. 16, f4 columns
	   -1 .. 16), without a branch: where the left CTB was not the window's, or in the picture's first CTB row, they
	   take values no one reads (availability, the slice's boundary state below). All loads first, then the stores
	   (as far as GCC knows a store could hit what a later load reads). The left column's row -1 (the above-left
	   entry) is the left CTB's row -1 column n - 1 - read before row -1 is replaced - or the line buffers'. */
	{
		spe_u32 m[17], a[17];
		spe_u8 f[17];
		const spe_u32 ca = lq[-1];
		const spe_u8 fa = hevc_nbw_load_u(nb->lf4 + l), fb = hevc_nbw_load_u(nb->lf4 + l - 1);
		const spe_u8 fc = hevc_nbw_load_u(nb->lf4 + l + 1);
		const spe_u32 lm = spe_maskw(0u - (uint32_t)left);
		const spe_u8 lb = spe_u8_of32(lm);

#define HEVC_NBW_LD(j) (m[j] = mq[(j) * HEVC_NBW_MS + n], f[j] = spe_rotq(HEVC_NBW_Q(fq, j, 1), n), a[j] = lq[j])
		HEVC_NBW_LD(0), HEVC_NBW_LD(1), HEVC_NBW_LD(2), HEVC_NBW_LD(3), HEVC_NBW_LD(4), HEVC_NBW_LD(5);
		HEVC_NBW_LD(6), HEVC_NBW_LD(7), HEVC_NBW_LD(8), HEVC_NBW_LD(9), HEVC_NBW_LD(10), HEVC_NBW_LD(11);
		HEVC_NBW_LD(12), HEVC_NBW_LD(13), HEVC_NBW_LD(14), HEVC_NBW_LD(15), HEVC_NBW_LD(16);
#undef HEVC_NBW_LD
		{
			const spe_u8 q2 = HEVC_NBW_Q(fq, 0, 2);

			/* row -1: columns 0 .. 15, column 16 (byte 0 of the third quadword), column -1 */
			HEVC_NBW_Q(fq, 0, 1) = fa;
			HEVC_NBW_Q(fq, 0, 2) = spe_sel8(q2, spe_rotq(fc, 15), spe_bytes(0, 1));
			HEVC_NBW_Q(fq, 0, 0) = spe_sel8(spe_rotq(fb, 1), f[0], lb);
			mq[0] = spe_sel32(ca, m[0], lm);
		}
#define HEVC_NBW_ST(j) (mq[(j) * HEVC_NBW_MS] = m[j], HEVC_NBW_Q(fq, j, 0) = f[j], mq[1 + (j)] = a[j])
		HEVC_NBW_ST(1), HEVC_NBW_ST(2), HEVC_NBW_ST(3), HEVC_NBW_ST(4), HEVC_NBW_ST(5), HEVC_NBW_ST(6);
		HEVC_NBW_ST(7), HEVC_NBW_ST(8), HEVC_NBW_ST(9), HEVC_NBW_ST(10), HEVC_NBW_ST(11), HEVC_NBW_ST(12);
		HEVC_NBW_ST(13), HEVC_NBW_ST(14), HEVC_NBW_ST(15), HEVC_NBW_ST(16);
#undef HEVC_NBW_ST
		mq[1] = a[0];
	}
	if (__builtin_expect((!left) & (cx > 0), 0)) {
		/* the first CTB of a slice segment after another one: motion and f4 of the last CTB's right column (only
		   the boundary strength looks across the slice boundary) */
		for (int j = 0; j < n; j++) {
			nb->mvf[(j + 1) * HEVC_NBW_MS] = nb->rmvf[j];
			nb->f4[(j + 1) * HEVC_NBW_BS + 15] = nb->rf4[j];
		}
	}
	nb->ctb_addr = ctb_addr;
	nb->cx = cx;
	nb->x4c = x4c;
	nb->y4c = cy << l2;
	nb->x_ctb = cx << log2_ctb;
	nb->y_ctb = cy << log2_ctb;
	nb->lt_in = lt_in;
#define HEVC_NBW_Z(j) (HEVC_NBW_Q(fq, j, 1) = zero)
	HEVC_NBW_Z(1), HEVC_NBW_Z(2), HEVC_NBW_Z(3), HEVC_NBW_Z(4), HEVC_NBW_Z(5), HEVC_NBW_Z(6), HEVC_NBW_Z(7);
	HEVC_NBW_Z(8), HEVC_NBW_Z(9), HEVC_NBW_Z(10), HEVC_NBW_Z(11), HEVC_NBW_Z(12), HEVC_NBW_Z(13), HEVC_NBW_Z(14);
	HEVC_NBW_Z(15), HEVC_NBW_Z(16);
#undef HEVC_NBW_Z
	/* the coding unit neighbours: left from the CTB before (the window's last CTB whenever the left CTB is in the
	   slice), above from the line buffers; the neutral values where the CTB is not available */
	{
		const spe_u8 nl = spe_maskb(0u - (uint32_t)!(lt_in & 2)), na = spe_maskb(0u - (uint32_t)!(lt_in & 4));
		const spe_u8 ctd = hevc_nbw_load_u(nb->lctd + l), skp = hevc_nbw_load_u(nb->lskip + l), dc = spe_splat8(1);   /* INTRA_DC */

		nb->cu_rows[HEVC_NBW_CTD] = spe_sel8(nb->cu_rows[HEVC_NBW_CTD], zero, nl);
		nb->cu_rows[HEVC_NBW_SKIP] = spe_sel8(nb->cu_rows[HEVC_NBW_SKIP], zero, nl);
		nb->cu_rows[HEVC_NBW_IPM] = spe_sel8(nb->cu_rows[HEVC_NBW_IPM], dc, nl);
		nb->cu_cols[HEVC_NBW_CTD] = spe_sel8(ctd, zero, na);
		nb->cu_cols[HEVC_NBW_SKIP] = spe_sel8(skp, zero, na);
		nb->cu_cols[HEVC_NBW_IPM] = dc;
	}
	return 0;
}

/* the first n bytes (1 .. 16) of v to p (any alignment), the bytes around them kept: two quadwords without a branch
   (the line buffers have room past the picture) */
static inline __attribute__((always_inline)) void hevc_nbw_store_u(uint8_t *p, spe_u8 v, int n)
{
	const uintptr_t a = (uintptr_t)p;
	spe_u8 *const q = (spe_u8 *)(void *)(a & ~(uintptr_t)15);
	const int o = (int)(a & 15);
	const spe_u8 r = spe_rotq(v, 16 - o);                     /* byte i of v at byte (i + o) mod 16 */
	/* (bytes 0 .. n - 1 shifted right by o bytes for the first quadword, left by 16 - o for the second) */
	const spe_u8 b = spe_shlq(spe_splat8(0xFF), 16 - n);

	q[0] = spe_sel8(q[0], r, spe_shrq(b, o));
	q[1] = spe_sel8(q[1], r, spe_shlq(b, 16 - o));
}

/* a CTB is done (the SPU parser): its bottom row into the line buffers (motion, f4; CtDepth and cu_skip_flag from
   cu_cols) - n entries only: the next CTB's are the row above's still */
static inline void hevc_nbw_ctb_end_spu(hevc_nb *nb)
{
	const int n = nb->n, l = nb->x4c + 1;

	if (__builtin_expect(n == HEVC_NBW_N, 1)) {
		/* (all loads first, then the stores: as far as GCC knows a store could hit a later load's quadword, and
		   each pair would wait for its load) */
		spe_u32 b[HEVC_NBW_N];

#define HEVC_NBW_B(i) (b[i] = HEVC_NBW_MQ(nb, HEVC_NBW_N * HEVC_NBW_MS + 1 + (i)))
		HEVC_NBW_B(0), HEVC_NBW_B(1), HEVC_NBW_B(2), HEVC_NBW_B(3), HEVC_NBW_B(4), HEVC_NBW_B(5), HEVC_NBW_B(6);
		HEVC_NBW_B(7), HEVC_NBW_B(8), HEVC_NBW_B(9), HEVC_NBW_B(10), HEVC_NBW_B(11), HEVC_NBW_B(12);
		HEVC_NBW_B(13), HEVC_NBW_B(14), HEVC_NBW_B(15);
#undef HEVC_NBW_B
#define HEVC_NBW_B(i) (HEVC_NBW_LQ(nb, l + (i)) = b[i])
		HEVC_NBW_B(0), HEVC_NBW_B(1), HEVC_NBW_B(2), HEVC_NBW_B(3), HEVC_NBW_B(4), HEVC_NBW_B(5), HEVC_NBW_B(6);
		HEVC_NBW_B(7), HEVC_NBW_B(8), HEVC_NBW_B(9), HEVC_NBW_B(10), HEVC_NBW_B(11), HEVC_NBW_B(12);
		HEVC_NBW_B(13), HEVC_NBW_B(14), HEVC_NBW_B(15);
#undef HEVC_NBW_B
	} else {
		for (int i = 0; i < n; i++)
			HEVC_NBW_LQ(nb, l + i) = HEVC_NBW_MQ(nb, n * HEVC_NBW_MS + 1 + i);
	}
	{
		/* hevc_nbw_store_u on the three line buffers, their six quadwords loaded first (as above) */
		const uintptr_t a0 = (uintptr_t)(nb->lf4 + l), a1 = (uintptr_t)(nb->lctd + l), a2 = (uintptr_t)(nb->lskip + l);
		spe_u8 *const q0 = (spe_u8 *)(void *)(a0 & ~(uintptr_t)15), *const q1 = (spe_u8 *)(void *)(a1 & ~(uintptr_t)15);
		spe_u8 *const q2 = (spe_u8 *)(void *)(a2 & ~(uintptr_t)15);
		const int o0 = (int)(a0 & 15), o1 = (int)(a1 & 15), o2 = (int)(a2 & 15);
		const spe_u8 x0 = q0[0], y0 = q0[1], x1 = q1[0], y1 = q1[1], x2 = q2[0], y2 = q2[1];
		const spe_u8 r0 = spe_rotq(HEVC_NBW_Q(nb->f4, n, 1), 16 - o0), r1 = spe_rotq(nb->cu_cols[HEVC_NBW_CTD], 16 - o1);
		const spe_u8 r2 = spe_rotq(nb->cu_cols[HEVC_NBW_SKIP], 16 - o2), b = spe_shlq(spe_splat8(0xFF), 16 - n);

		q0[0] = spe_sel8(x0, r0, spe_shrq(b, o0));
		q0[1] = spe_sel8(y0, r0, spe_shlq(b, 16 - o0));
		q1[0] = spe_sel8(x1, r1, spe_shrq(b, o1));
		q1[1] = spe_sel8(y1, r1, spe_shlq(b, 16 - o1));
		q2[0] = spe_sel8(x2, r2, spe_shrq(b, o2));
		q2[1] = spe_sel8(y2, r2, spe_shlq(b, 16 - o2));
	}
	nb->prev_addr = nb->ctb_addr;
}

/* the right column of the CTB in the window (the boundary state's), after its last CTB */
static inline void hevc_nbw_keep_right(hevc_nb *nb)
{
	for (int j = 0; j < nb->n; j++) {
		nb->rmvf[j] = nb->mvf[(j + 1) * HEVC_NBW_MS + nb->n];
		nb->rf4[j] = nb->f4[(j + 1) * HEVC_NBW_BS + 15 + nb->n];
	}
}

static inline int hevc_nb_col_on(const hevc_nb *nb)
{
	return nb->col_on;
}

static inline const hevc_colmv *hevc_nb_col(const hevc_nb *nb, int x, int y)
{
	return &nb->col[((y >> 4) - (nb->y_ctb >> 4)) * HEVC_NBW_COLW + (x >> 4) - (nb->x_ctb >> 4)];
}

static inline int hevc_nb_lf_cross(const hevc_nb *nb, int nb_addr)
{
	return nb_addr >= (int)nb->slice_addr || nb->se->lf_across_slices;
}

#endif /* HEVC_NB_WINDOW */

#endif
