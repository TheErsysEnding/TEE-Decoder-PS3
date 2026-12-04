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

typedef struct {
	/* the window (rows -1 .. N - 1 of 4x4 blocks; row -1 is the CTB row above's bottom row) */
	hevc_mvf mvf[HEVC_NBW_ROWS * HEVC_NBW_MS];
	uint8_t f4[HEVC_NBW_ROWS * HEVC_NBW_BS];
	uint8_t ctd[HEVC_NBW_ROWS * HEVC_NBW_BS];        /* CtDepth */
	uint8_t skip[HEVC_NBW_ROWS * HEVC_NBW_BS];       /* cu_skip_flag */
	uint8_t ipm[HEVC_NBW_ROWS * HEVC_NBW_BS];        /* IntraPredModeY (row -1 unused) */
	uint8_t qp[HEVC_NBW_ROWS * HEVC_NBW_BS];         /* QpY (current CTB only) */
	/* line buffers: the bottom 4x4 row of the CTB row above for every 4x4 column (entry x + 1 for column x) */
	hevc_mvf lmvf[HEVC_NBW_LINE];
	uint8_t lf4[HEVC_NBW_LINE], lctd[HEVC_NBW_LINE], lskip[HEVC_NBW_LINE];
	/* the right 4x4 column of the CTB decoded last (motion, f4), for a slice segment that starts after it */
	hevc_mvf rmvf[HEVC_NBW_N];
	uint8_t rf4[HEVC_NBW_N];
	/* SAO of the left CTB and of the CTB above, per CTB column */
	hevc_sao_ctb sao_left;
	hevc_sao_ctb sao_line[HEVC_NBW_SAO];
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
               offsetof(hevc_nb, rmvf) % 16 == 0 && sizeof(hevc_mvf) == 16 && HEVC_NBW_BS % 16 == 0,
               "hevc_nb: quadword layout");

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

static inline unsigned hevc_nb_ipm(const hevc_nb *nb, int x, int y)
{
	return nb->ipm[hevc_nbw_bi(nb, x, y)];
}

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
	return spu_maskb((unsigned short)(((0xFFFFu << (16 - w4)) & 0xFFFFu) >> x4));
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

static inline void hevc_nb_f4_or(hevc_nb *nb, int x, int y, int w, int h, unsigned all, unsigned left, unsigned top)
{
	const int x4 = (x >> 2) - nb->x4c;
	const vec_uchar16 m = hevc_nbw_cols(x4, w >> 2), m1 = hevc_nbw_cols(x4, 1);
	const vec_uchar16 rest = spu_or(spu_and(m, spu_splats((unsigned char)all)),
	                                spu_and(m1, spu_splats((unsigned char)left)));
	const vec_uchar16 first = spu_or(rest, spu_and(m, spu_splats((unsigned char)top)));
	vec_uchar16 *q = (vec_uchar16 *)(nb->f4 + ((y >> 2) - nb->y4c + 1) * HEVC_NBW_BS + 16);

	*q = spu_or(*q, first);
	for (int j = 1; j < h >> 2; j++) {
		q += HEVC_NBW_BS / 16;
		*q = spu_or(*q, rest);
	}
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
	return &nb->sao_left;
}

static inline const hevc_sao_ctb *hevc_nb_sao_up(const hevc_nb *nb)
{
	return &nb->sao_line[nb->cx];
}

static inline void hevc_nb_sao_put(hevc_nb *nb, const hevc_sao_ctb *o)
{
	nb->sao_left = *o;
	nb->sao_line[nb->cx] = *o;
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
