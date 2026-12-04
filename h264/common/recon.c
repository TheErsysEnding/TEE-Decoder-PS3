/* H.264 picture reconstruction - see recon.h.

   Every macroblock goes through two stages, so the SPU can fetch the next macroblock's reference
   blocks by DMA while it computes the current one:
     A  record walk, motion vectors (prediction, P_Skip, spatial/temporal direct) or intra modes, the
        motion compensation plan and its fetch requests
     B  wait for the fetches, motion compensation, residual, intra prediction, store, deblocking
        strength, motion field
   The Mac runs A and B back to back. Neighbour state lives in a ring of mb_w + 2 macroblocks.

   Built two ways:
     plain           (Mac) pictures in memory; fetches copy the clamped region, store writes the picture
     RECON_CUSTOM_IO (SPU) the includer defines io_* (DMA) and may replace the kernels (SIMD) */
#include "recon.h"
#include "recon_kernels.h"
#include "cabac_slice.h"
#include "h264_hdr.h"

#include <string.h>

#ifndef RECON_CUSTOM_IO
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#endif

/* C kernels the SPU program replaces with its SIMD ones */
#define RECON_UNUSED __attribute__((unused))

/* complete unrolling for the SPU (its GCC at -O2 unrolls nothing and leaves arrays in memory) */
#ifdef __SPU__
#define RECON_STR_(x) #x
#define RECON_UNROLL(n) _Pragma(RECON_STR_(GCC unroll n))
#else
#define RECON_UNROLL(n)
#endif

/* ---- per-macroblock state kept for neighbours and the deblocking ------------------------------------ */

enum { MK_SKIP = 1, MK_INTRA = 2, MK_PCM = 4, MK_I16 = 8, MK_INXN = 16, MK_T8 = 32 };

typedef struct {
	int16_t mv[2][16][2];           /* first: a row of 4 blocks is one quadword (SIMD) */
	int16_t refid[2][16];           /* picture id per 4x4 and list, -1 = unused (the deblocking compares these) */
	int8_t ref[2][16];              /* ref_idx per 4x4 (raster), -1 = list unused */
	int8_t ipred[16];               /* intra NxN prediction modes per 4x4 (raster), -1 for other MBs */
	uint8_t kind;
	int8_t qp;                      /* QP_Y; I_PCM 0 (what the deblocking uses) */
	uint16_t nz;                    /* 4x4 blocks with coefficients, raster bit y*4+x (8x8 transform: per 8x8) */
} __attribute__((aligned(16))) mbinfo;

/* the residual blocks of a record */
typedef struct {
	const int16_t *luma4[16], *luma8[4], *cdc[2], *cac[2][4], *lumadc, *pcm, *mvd;
} __attribute__((aligned(16))) blocks;

static inline void clear_blocks(blocks *b)
{
#ifdef __SPU__
	vec_uint4 *q = (vec_uint4 *)(void *)b;
	int k;

	RECON_UNROLL(9)
	for (k = 0; k < (int)(sizeof(*b) / 16); k++)
		q[k] = spu_splats(0u);
#else
	memset(b, 0, sizeof(*b));
#endif
}

/* one region of a reference picture the motion compensation needs */
typedef struct {
	int16_t x0, y0;                 /* top-left, picture coordinates (luma: 2 left of / above the block) */
	uint8_t w, h, list, comp;       /* comp 0 luma, 1 Cb, 2 Cr */
	int8_t ref;
	uint8_t pad;
	const uint8_t *data;            /* filled by io_fetch_wait */
	int stride;
} fetch;

/* the reference region a fetch needs (plain build: kept for io_fetch_issue; the SPU builds its DMA list
   here instead) */
#ifndef RECON_FETCH_ADD
#define RECON_FETCH_ADD(c, w, f, comp_, list_, ref_, x0_, y0_, w_, h_) \
	do {                                                               \
		(f)->comp = (uint8_t)(comp_);                                  \
		(f)->list = (uint8_t)(list_);                                  \
		(f)->ref = (int8_t)(ref_);                                     \
		(f)->x0 = (int16_t)(x0_);                                      \
		(f)->y0 = (int16_t)(y0_);                                      \
		(f)->w = (uint8_t)(w_);                                        \
		(f)->h = (uint8_t)(h_);                                        \
	} while (0)
#endif

/* a rectangle of the macroblock with one motion (4x4 units) */
typedef struct {
	uint8_t x, y, w, h;
	int8_t ref[2];
	int16_t mv[2][2];
	int16_t f[2];                   /* index of its luma fetch per list (Cb, Cr follow), -1 = list unused */
} part;

#define MAX_PARTS   16
#define MAX_FETCH   (MAX_PARTS * 2 * 3)

typedef struct {
	const int16_t *rec;
	blocks b;
	int addr, error;
	int nparts, nfetch;
	int io_n, io_used;              /* the includer's fetch list state (RECON_FETCH_ADD) */
	part parts[MAX_PARTS];
	fetch fetches[MAX_FETCH];
	void *io;                       /* the includer's per-MB data (DMA buffers) */
} mbwork;

/* the macroblock buffers: sample (0, 0) at byte 16 of row 1, so every row of the macroblock is 16-byte
   aligned (SIMD); the neighbours sit at x = -1 (byte 15) and y = -1 (row 0) */
#define LY_STRIDE 48
#define TDSF_COPY 0x7FFF
#define LC_STRIDE 32

/* the SPU program keeps its part times in 32 bits (one picture is far below 2^32 decrementer ticks) */
#ifndef RECON_TIME_T
#define RECON_TIME_T uint64_t
#define RECON_TICK_T uint64_t
#endif

typedef struct rctx {
	const recon_params *p;
	recon_pic *out;
	recon_dbk *dbk;
	mbinfo *ring;                   /* ring_n entries, a power of two >= mb_w + 2 */
	int ring_n;
	int W, H, mb_x, mb_y, addr;
	int availL, availT, availTR, availTL;
	RECON_TIME_T *times;
	int error;
	/* the macroblock being built, with its neighbours: luma [1 + y][1 + x] for x -1..23, y -1..15 */
	uint8_t ly[17][LY_STRIDE] __attribute__((aligned(16)));
	uint8_t lu[9][LC_STRIDE] __attribute__((aligned(16)));
	uint8_t lv[9][LC_STRIDE] __attribute__((aligned(16)));
	/* implicit bi-prediction weights per (refIdxL0, refIdxL1) */
	int8_t iw0[RECON_MAX_REFS][RECON_MAX_REFS];
	int16_t refid[2][RECON_MAX_REFS];   /* ref list index -> picture id */
	int16_t tdsf[RECON_MAX_REFS];   /* temporal direct: DistScaleFactor per refIdxL0, TDSF_COPY: the colocated mv as is */
	void *io;                       /* the includer's per-picture state */
} rctx;

#define LY(c, x, y)   ((c)->ly[(y) + 1][(x) + 16])
#define LC(buf, x, y) ((buf)[(y) + 1][(x) + 16])          /* buf: c->lu or c->lv */
#define MBI(c, a)     (&(c)->ring[(a) & ((c)->ring_n - 1)])     /* ring_n: a power of two >= mb_w + 2 */

/* the includer's input/output (RECON_CUSTOM_IO); defaults below */
static void io_load_neighbours(rctx *c);
static void io_store_mb(rctx *c);
static void io_fetch_issue(rctx *c, mbwork *w);
static void io_fetch_wait(rctx *c, mbwork *w);
static void io_mb_done(rctx *c);
#ifdef RECON_IO_FETCH_ADD
static void io_fetch_add(rctx *c, mbwork *w, fetch *f, int comp, int list, int ref, int x0, int y0, int fw, int fh);
#endif
#ifdef RECON_IO_FETCH_PART
static void io_fetch_part(rctx *c, mbwork *w, fetch *f, int list, int ref, int lx, int ly, int mx, int my, int pw, int ph);
#endif

#ifndef RECON_TIMER
#if defined(__PPU__) || defined(__powerpc64__)
static inline uint64_t now_ticks(void)
{
	uint64_t t;

	__asm__ volatile("mftb %0" : "=r"(t));
	return t;
}
#else
static uint64_t now_ticks(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}
#endif
#define RECON_TIMER() now_ticks()
#define RECON_ELAPSED(t0, t1) ((t1) - (t0))
#endif
/* TEE Decoder: time spent waiting for other SPEs inside a timed part (subtracted from it) */
#ifndef RECON_WAITED
#define RECON_WAITED() 0
#endif
#define TSTART() RECON_TICK_T t0_ = RECON_TIMER()
#define TSTOP(part) (c->times[part] += RECON_ELAPSED(t0_, RECON_TIMER()))

/* kernels the SPU may replace with SIMD versions */
#ifndef RK_MC_LUMA
#define RK_MC_LUMA    rk_mc_luma
#define RK_MC_CHROMA  rk_mc_chroma
#define RK_IDCT4_ADD  rk_idct4_add
#define RK_IDCT8_ADD  rk_idct8_add
#define RK_EDGE_LUMA  rk_edge_luma
#define RK_EDGE_CHROMA rk_edge_chroma
#define RK_PRED_COPY  rk_pred_copy
#define RK_PRED_AVG   rk_pred_avg
#define RK_PRED_BI    rk_pred_bi
#define RK_PRED_UNI   rk_pred_uni
#define RK_RESID4     rk_resid4
#define RK_RESID8     rk_resid8
#define RK_INTRA4     intra4x4
#define RK_INTRA8     intra8x8
#define RK_INTRA16    intra16x16
#define RK_INTRA_CHROMA intra_chroma
#endif

/* ---- motion vector prediction (8.4.1.3) -------------------------------------------------------------- */

/* luma4x4BlkIdx of a raster 4x4 position in a macroblock */
static inline int blk_idx(int x, int y)
{
	return 4 * (2 * (y >> 1) + (x >> 1)) + 2 * (y & 1) + (x & 1);
}

/* neighbour 4x4 block (x, y) relative to the current macroblock, x in -1..4, y in -1..3; first: the
   luma4x4BlkIdx of the current partition's first block (later blocks of this MB are not available).
   Returns 0 when not available (outside the picture, or not decoded yet). */
static int nb(const rctx *c, int x, int y, int first, const mbinfo **mi, int *bi)
{
	int w = c->p->mb_w;

	if (y < 0) {
		if (x < 0) {
			if (!c->availTL)
				return 0;
			*mi = MBI(c, c->addr - w - 1);
			*bi = 15;
		} else if (x >= 4) {
			if (!c->availTR)
				return 0;
			*mi = MBI(c, c->addr - w + 1);
			*bi = 12;
		} else {
			if (!c->availT)
				return 0;
			*mi = MBI(c, c->addr - w);
			*bi = 12 + x;
		}
		return 1;
	}
	if (x < 0) {
		if (!c->availL)
			return 0;
		*mi = MBI(c, c->addr - 1);
		*bi = y * 4 + 3;
		return 1;
	}
	if (x >= 4 || blk_idx(x, y) >= first)
		return 0;
	*mi = MBI(c, c->addr);
	*bi = y * 4 + x;
	return 1;
}

static inline int median3(int a, int b, int c)
{
	int mx = a > b ? a : b, mn = a < b ? a : b;

	return c > mx ? mx : c < mn ? mn : c;
}

/* neighbour A/B/C (C falls back to D) of a partition: refs (-2 = not available, -1 = list unused) and mvs */
/* one neighbour block's motion: ref -2 when not available, -1 when the list is unused */
static inline void nb_take(const mbinfo *mi, int bi, int list, int *ref, int *mv)
{
	int r = mi->ref[list][bi];

	*ref = r;
	mv[0] = r < 0 ? 0 : mi->mv[list][bi][0];
	mv[1] = r < 0 ? 0 : mi->mv[list][bi][1];
}

/* A, B, C (or D) of the whole macroblock (16x16 partitions, P_Skip, spatial direct) */
static void neighbours16(const rctx *c, int list, int ref[3], int mv[3][2])
{
	int w = c->p->mb_w;

	if (c->availL)
		nb_take(MBI(c, c->addr - 1), 3, list, &ref[0], mv[0]);
	else
		ref[0] = -2, mv[0][0] = mv[0][1] = 0;
	if (c->availT)
		nb_take(MBI(c, c->addr - w), 12, list, &ref[1], mv[1]);
	else
		ref[1] = -2, mv[1][0] = mv[1][1] = 0;
	if (c->availTR)
		nb_take(MBI(c, c->addr - w + 1), 12, list, &ref[2], mv[2]);
	else if (c->availTL)
		nb_take(MBI(c, c->addr - w - 1), 15, list, &ref[2], mv[2]);
	else
		ref[2] = -2, mv[2][0] = mv[2][1] = 0;
}

static void neighbours(const rctx *c, int list, int x, int y, int w, int first, int ref[3], int mv[3][2])
{
	static const int dx[3] = { -1, 0, 0 }, dy[3] = { 0, -1, -1 };
	int n;

	if (x == 0 && y == 0 && w == 4) {
		neighbours16(c, list, ref, mv);
		return;
	}
	for (n = 0; n < 3; n++) {
		const mbinfo *mi;
		int bi, ok, nx = x + dx[n], ny = y + dy[n];

		if (n == 2)
			nx = x + w;
		ok = nb(c, nx, ny, first, &mi, &bi);
		if (n == 2 && !ok)
			ok = nb(c, x - 1, y - 1, first, &mi, &bi);      /* C not available: D */
		if (!ok) {
			ref[n] = -2;
			mv[n][0] = mv[n][1] = 0;
		} else if (mi->ref[list][bi] < 0) {
			ref[n] = -1;
			mv[n][0] = mv[n][1] = 0;
		} else {
			ref[n] = mi->ref[list][bi];
			mv[n][0] = mi->mv[list][bi][0];
			mv[n][1] = mi->mv[list][bi][1];
		}
	}
}

/* shape: 0 general, 1 16x8 upper, 2 16x8 lower, 3 8x16 left, 4 8x16 right; from the neighbours A B C */
static void pred_from(const int r[3], const int mv[3][2], int ref, int shape, int *mx, int *my)
{
	int match;

	if (shape == 1 && r[1] == ref) { *mx = mv[1][0]; *my = mv[1][1]; return; }
	if (shape == 2 && r[0] == ref) { *mx = mv[0][0]; *my = mv[0][1]; return; }
	if (shape == 3 && r[0] == ref) { *mx = mv[0][0]; *my = mv[0][1]; return; }
	if (shape == 4 && r[2] == ref) { *mx = mv[2][0]; *my = mv[2][1]; return; }
	match = (r[0] == ref) + (r[1] == ref) + (r[2] == ref);
	if (match == 1) {
		int k = r[0] == ref ? 0 : r[1] == ref ? 1 : 2;

		*mx = mv[k][0];
		*my = mv[k][1];
	} else if (match == 0 && r[1] == -2 && r[2] == -2 && r[0] != -2) {
		*mx = mv[0][0];
		*my = mv[0][1];
	} else {
		*mx = median3(mv[0][0], mv[1][0], mv[2][0]);
		*my = median3(mv[0][1], mv[1][1], mv[2][1]);
	}
}

/* (TEE Decoder 1.2.1) selects instead of branches: on the SPU a mispredicted branch costs about 18 cycles, a selb
   2, and spu-gcc turns few ternaries into selb (none with a load in them) */
#define RMASK(cond) (0u - (unsigned)(cond))                  /* ~0 if cond, else 0 */
static inline __attribute__((always_inline)) int rsel(unsigned m, int a, int b)    /* m ? a : b */
{
#ifdef __SPU__
	int r;

	__asm__("selb %0,%1,%2,%3" : "=r"(r) : "r"(b), "r"(a), "r"(m));
	return r;
#else
	return (int)(((unsigned)a & m) | ((unsigned)b & ~m));
#endif
}

static inline __attribute__((always_inline)) int rmin(int a, int b)
{
	return rsel(RMASK(a < b), a, b);
}

static inline __attribute__((always_inline)) int rmax(int a, int b)
{
	return rsel(RMASK(a > b), a, b);
}

static inline __attribute__((always_inline)) int rmed3(int a, int b, int c)
{
	return rmax(rmin(a, b), rmin(rmax(a, b), c));
}

/* the whole macroblock's neighbours A, B, C (D when C is missing) for one list, read without calls or branches:
   the ring entries exist even for missing neighbours, their values are dropped by selects. ref -2 = not
   available, -1 = list unused (or intra), mvs 0 for both - the same as neighbours16. */
static inline __attribute__((always_inline)) void nbr16(const rctx *c, int list, int r[3], int x[3], int y[3])
{
	const int w = c->p->mb_w, tr = c->availTR;
	const mbinfo *ma = MBI(c, c->addr - 1), *mb = MBI(c, c->addr - w), *mc = MBI(c, c->addr - w - 1 + 2 * tr);
	const int bc = 15 - 3 * tr;
	const int ra = rsel(RMASK(c->availL), ma->ref[list][3], -2), rb = rsel(RMASK(c->availT), mb->ref[list][12], -2);
	const int rc = rsel(RMASK(tr | c->availTL), mc->ref[list][bc], -2);

	r[0] = ra;
	r[1] = rb;
	r[2] = rc;
	x[0] = rsel(RMASK(ra >= 0), ma->mv[list][3][0], 0);
	y[0] = rsel(RMASK(ra >= 0), ma->mv[list][3][1], 0);
	x[1] = rsel(RMASK(rb >= 0), mb->mv[list][12][0], 0);
	y[1] = rsel(RMASK(rb >= 0), mb->mv[list][12][1], 0);
	x[2] = rsel(RMASK(rc >= 0), mc->mv[list][bc][0], 0);
	y[2] = rsel(RMASK(rc >= 0), mc->mv[list][bc][1], 0);
}

/* pred_from for shape 0 (the general rule) with selects: exactly one neighbour with ref -> its mv; only A
   available -> A's; else the median */
static inline __attribute__((always_inline)) void pred16(const int r[3], const int x[3], const int y[3], int ref, int *mx, int *my)
{
	const unsigned ea = RMASK(r[0] == ref), eb = RMASK(r[1] == ref), ec = RMASK(r[2] == ref);
	const unsigned one = RMASK((ea & 1) + (eb & 1) + (ec & 1) == 1);
	const unsigned only_a = ~(ea | eb | ec) & RMASK(r[1] == -2) & RMASK(r[2] == -2) & ~RMASK(r[0] == -2);

	*mx = rsel(one, rsel(ea, x[0], rsel(eb, x[1], x[2])), rsel(only_a, x[0], rmed3(x[0], x[1], x[2])));
	*my = rsel(one, rsel(ea, y[0], rsel(eb, y[1], y[2])), rsel(only_a, y[0], rmed3(y[0], y[1], y[2])));
}

static void pred_mv(const rctx *c, int list, int ref, int x, int y, int w, int shape, int *mx, int *my)
{
	int r[3], mv[3][2];

	if ((x | y) == 0 && w == 4 && shape == 0) {   /* 16x16: the fast path */
		int nx[3], ny[3];

		nbr16(c, list, r, nx, ny);
		pred16(r, nx, ny, ref, mx, my);
		return;
	}
	neighbours(c, list, x, y, w, blk_idx(x, y), r, mv);
	pred_from(r, mv, ref, shape, mx, my);
}

#ifdef __SPU__
/* the motion of a w x h rectangle of 4x4 blocks: a row of blocks is a quadword of mvs (words), half a
   quadword of picture ids, a word of ref_idx */
static void set_motion(rctx *c, int list, int x, int y, int w, int h, int ref, int mx, int my)
{
	mbinfo *m = MBI(c, c->addr);
	/* the rectangle's blocks, bit 15 - k for block k: a row's bits times one bit per covered row */
	const unsigned rowbits = ((1u << w) - 1) << (4 - x - w), rows = (0x1111u >> (4 * (4 - h))) << (4 * (4 - y - h));
	const unsigned bits = (rowbits * 0x1111u) & ((rows << 4) - rows);     /* constant multiplies: shifts */
	vec_int4 mvv = spu_splats((int)(ref >= 0 ? ((unsigned)mx << 16) | ((unsigned)my & 0xFFFF) : 0));
	vec_int4 *mvq = (vec_int4 *)(void *)m->mv[list];
	vec_short8 *idq = (vec_short8 *)(void *)m->refid[list], idv = spu_splats((short)(ref >= 0 ? c->refid[list][ref] : -1));
	vec_char16 *rq = (vec_char16 *)(void *)m->ref[list];

	mvq[0] = spu_sel(mvq[0], mvv, spu_maskw(bits >> 12));     /* a row of mvs is a quadword (words) */
	mvq[1] = spu_sel(mvq[1], mvv, spu_maskw(bits >> 8));
	mvq[2] = spu_sel(mvq[2], mvv, spu_maskw(bits >> 4));
	mvq[3] = spu_sel(mvq[3], mvv, spu_maskw(bits));
	idq[0] = spu_sel(idq[0], idv, spu_maskh(bits >> 8));
	idq[1] = spu_sel(idq[1], idv, spu_maskh(bits));
	*rq = spu_sel(*rq, spu_splats((signed char)ref), spu_maskb(bits));
}
#else
static void set_motion(rctx *c, int list, int x, int y, int w, int h, int ref, int mx, int my)
{
	mbinfo *m = MBI(c, c->addr);
	int i, j, id = ref >= 0 ? c->refid[list][ref] : -1;

	for (j = y; j < y + h; j++)
		for (i = x; i < x + w; i++) {
			m->ref[list][j * 4 + i] = (int8_t)ref;
			m->mv[list][j * 4 + i][0] = (int16_t)(ref >= 0 ? mx : 0);
			m->mv[list][j * 4 + i][1] = (int16_t)(ref >= 0 ? my : 0);
			m->refid[list][j * 4 + i] = (int16_t)id;
		}
}
#endif

/* no motion yet: ref_idx and ids -1, mvs 0 */
static void clear_motion(mbinfo *m)
{
#ifdef __SPU__
	vec_int4 *q = (vec_int4 *)(void *)m->mv;
	int k;

	RECON_UNROLL(8)
	for (k = 0; k < 8; k++)
		q[k] = spu_splats(0);
	RECON_UNROLL(6)
	for (k = 8; k < 14; k++)                /* refid[2][16], ref[2][16]: 6 quadwords */
		q[k] = spu_splats(-1);
#else
	memset(m->ref, -1, sizeof(m->ref));
	memset(m->mv, 0, sizeof(m->mv));
	memset(m->refid, -1, sizeof(m->refid));
#endif
}

static void pskip_mv(rctx *c, int *mx, int *my)
{
	int r[3], x[3], y[3];

	unsigned zero;
	int px, py;

	nbr16(c, 0, r, x, y);
	zero = RMASK(r[0] == -2) | RMASK(r[1] == -2) | (RMASK(r[0] == 0) & RMASK((x[0] | y[0]) == 0)) |
	       (RMASK(r[1] == 0) & RMASK((x[1] | y[1]) == 0));
	pred16(r, x, y, 0, &px, &py);
	*mx = rsel(zero, 0, px);
	*my = rsel(zero, 0, py);
}

static inline int min_positive(int a, int b)
{
	return (a >= 0 && b >= 0) ? (a < b ? a : b) : (a > b ? a : b);
}

/* the colocated motion field of RefPicList1[0] for this macroblock (4 blocks); the SPU program
   supplies it from its DMA buffer */
#ifndef RECON_COL
#define RECON_COL(c) (&(c)->p->ref[1][0]->col[(c)->addr * 4])
#endif

/* spatial direct (8.4.1.2.2) for the 8x8 blocks in mask (bit b8) */
static void direct_spatial(rctx *c, int mask)
{
	const recon_params *p = c->p;
	int ref[2], mvp[2][2], list, b8, zero = 0, r[2][3], mv[2][3][2];
	const recon_col *colmb = RECON_COL(c);
	int col_long = p->ref[1][0]->long_term;

	for (list = 0; list < 2; list++) {
		neighbours(c, list, 0, 0, 4, 0, r[list], mv[list]);
		ref[list] = min_positive(r[list][0] < 0 ? -1 : r[list][0],
		                         min_positive(r[list][1] < 0 ? -1 : r[list][1], r[list][2] < 0 ? -1 : r[list][2]));
	}
	if (ref[0] < 0 && ref[1] < 0) {
		ref[0] = ref[1] = 0;
		zero = 1;
	}
	for (list = 0; list < 2; list++) {
		mvp[list][0] = mvp[list][1] = 0;
		if (!zero && ref[list] >= 0)
			pred_from(r[list], (const int (*)[2])mv[list], ref[list], 0, &mvp[list][0], &mvp[list][1]);
	}
	if (mask == 15) {
		/* colZeroFlag per 8x8 block only matters for a list with ref 0 and a non-zero mvp: when no such list
		   exists, or the four flags agree, the whole macroblock gets one motion per list */
		int cz = 0, need = 0;

		if (!col_long)
			for (b8 = 0; b8 < 4; b8++) {
				const recon_col *cb = &colmb[b8];
				int l = cb->ref[0] >= 0 ? 0 : 1;

				if (cb->ref[l] == 0 && cb->mv[l][0] >= -1 && cb->mv[l][0] <= 1 && cb->mv[l][1] >= -1 && cb->mv[l][1] <= 1)
					cz |= 1 << b8;
			}
		for (list = 0; list < 2; list++)
			if (!zero && ref[list] == 0 && (mvp[list][0] | mvp[list][1]))
				need = 1;
		if (!need || cz == 0 || cz == 15) {
			for (list = 0; list < 2; list++) {
				if (ref[list] < 0)
					set_motion(c, list, 0, 0, 4, 4, -1, 0, 0);
				else if (zero || (ref[list] == 0 && (cz & 1)))
					set_motion(c, list, 0, 0, 4, 4, ref[list], 0, 0);
				else
					set_motion(c, list, 0, 0, 4, 4, ref[list], mvp[list][0], mvp[list][1]);
			}
			return;
		}
	}
	for (b8 = 0; b8 < 4; b8++) {
		const recon_col *cb = &colmb[b8];
		int colzero = 0, x = (b8 & 1) * 2, y = (b8 >> 1) * 2;

		if (!(mask & (1 << b8)))
			continue;
		if (!col_long) {
			int l = cb->ref[0] >= 0 ? 0 : 1;

			if (cb->ref[l] == 0 && cb->mv[l][0] >= -1 && cb->mv[l][0] <= 1 && cb->mv[l][1] >= -1 && cb->mv[l][1] <= 1)
				colzero = 1;
		}
		for (list = 0; list < 2; list++) {
			if (ref[list] < 0)
				set_motion(c, list, x, y, 2, 2, -1, 0, 0);
			else if (zero || (ref[list] == 0 && colzero))
				set_motion(c, list, x, y, 2, 2, ref[list], 0, 0);
			else
				set_motion(c, list, x, y, 2, 2, ref[list], mvp[list][0], mvp[list][1]);
		}
	}
}

/* (TEE Decoder 1.2.1) spatial direct for the whole macroblock (B_Skip, B_Direct_16x16), the common case:
   neighbours read once per list without calls, the references as an unsigned minimum (negatives become
   0xFFFFFFFF), the prediction with selects, colZeroFlag of the four colocated blocks without branches. When a
   list with ref 0 has a non-zero prediction and the colocated blocks disagree, the motion differs per 8x8 block:
   direct_spatial does that (rare). */
static void direct16(rctx *c)
{
	const recon_params *p = c->p;
	const recon_col *colmb = RECON_COL(c);
	int r[2][3], x[2][3], y[2][3], ref[2], mvx[2], mvy[2], list, cz = 0, b8;
	unsigned zero, need;

	for (list = 0; list < 2; list++) {
		unsigned v0, v1, v2, u;

		nbr16(c, list, r[list], x[list], y[list]);
		v0 = (unsigned)(r[list][0] | (r[list][0] >> 31));       /* -2, -1 -> 0xFFFFFFFF */
		v1 = (unsigned)(r[list][1] | (r[list][1] >> 31));
		v2 = (unsigned)(r[list][2] | (r[list][2] >> 31));
		u = (unsigned)rsel(RMASK(v0 < v1), (int)v0, (int)v1);
		u = (unsigned)rsel(RMASK(u < v2), (int)u, (int)v2);
		ref[list] = (int)u;                                      /* MinPositive of the three, or -1 */
	}
	zero = RMASK(ref[0] < 0) & RMASK(ref[1] < 0);                /* no reference: both lists ref 0, mv 0 */
	for (list = 0; list < 2; list++) {
		int px, py;

		ref[list] = rsel(zero, 0, ref[list]);
		pred16(r[list], x[list], y[list], ref[list], &px, &py);
		mvx[list] = rsel(~zero & RMASK(ref[list] >= 0), px, 0);
		mvy[list] = rsel(~zero & RMASK(ref[list] >= 0), py, 0);
	}
	if (!p->ref[1][0]->long_term)
		for (b8 = 0; b8 < 4; b8++) {
			const recon_col *cb = &colmb[b8];
			const unsigned l0 = RMASK(cb->ref[0] >= 0);
			const int rl = rsel(l0, cb->ref[0], cb->ref[1]), cx = rsel(l0, cb->mv[0][0], cb->mv[1][0]);
			const int cy = rsel(l0, cb->mv[0][1], cb->mv[1][1]);

			cz |= (int)((rl == 0) & ((unsigned)(cx + 1) <= 2u) & ((unsigned)(cy + 1) <= 2u)) << b8;
		}
	need = ~zero & ((RMASK(ref[0] == 0) & RMASK((mvx[0] | mvy[0]) != 0)) | (RMASK(ref[1] == 0) & RMASK((mvx[1] | mvy[1]) != 0)));
	if (need && cz != 0 && cz != 15) {
		direct_spatial(c, 15);
		return;
	}
	for (list = 0; list < 2; list++) {
		/* ref < 0: list unused; ref 0 with the colocated block still: mv 0; else the prediction */
		const unsigned still = RMASK(ref[list] == 0) & RMASK(cz & 1);

		set_motion(c, list, 0, 0, 4, 4, ref[list], rsel(still, 0, mvx[list]), rsel(still, 0, mvy[list]));
	}
}

/* temporal direct (8.4.1.2.3, direct_8x8_inference) for the 8x8 blocks in mask */
static void direct_temporal(rctx *c, int mask)
{
	const recon_params *p = c->p;
	const recon_col *colmb = RECON_COL(c);
	int b8;

	for (b8 = 0; b8 < 4; b8++) {
		const recon_col *cb = &colmb[b8];
		int l = cb->ref[0] >= 0 ? 0 : 1, mvx = 0, mvy = 0, ref0 = 0, i, x = (b8 & 1) * 2, y = (b8 >> 1) * 2;
		int m0x, m0y;

		if (!(mask & (1 << b8)))
			continue;
		if (cb->ref[l] >= 0) {
			mvx = cb->mv[l][0];
			mvy = cb->mv[l][1];
			ref0 = -1;
			for (i = 0; i < p->num_ref[0]; i++)
				if (c->refid[0][i] == cb->refid[l]) {
					ref0 = i;
					break;
				}
			if (ref0 < 0) {
				c->error = RECON_ERR_TEMPORAL;
				return;
			}
		}
		if (c->tdsf[ref0] == TDSF_COPY) {
			m0x = mvx;
			m0y = mvy;
		} else {
			m0x = (c->tdsf[ref0] * mvx + 128) >> 8;
			m0y = (c->tdsf[ref0] * mvy + 128) >> 8;
		}
		set_motion(c, 0, x, y, 2, 2, ref0, m0x, m0y);
		set_motion(c, 1, x, y, 2, 2, 0, m0x - mvx, m0y - mvy);
	}
}

/* ---- intra prediction (8.3) ------------------------------------------------------------------------- */

/* 4x4 block at (bx, by) in pixels within the MB; neighbours from the MB buffer */
RECON_UNUSED static void intra4x4(rctx *c, int bx, int by, int mode, int topright)
{
	int pt[9], pl[4], x, y, k;             /* pt[0] = p[-1,-1], pt[1..8] = p[0..7,-1]; pl[y] = p[-1,y] */
	int availT = by > 0 || c->availT, availL = bx > 0 || c->availL;

	pt[0] = LY(c, bx - 1, by - 1);
	for (k = 0; k < 4; k++) {
		pt[1 + k] = LY(c, bx + k, by - 1);
		pl[k] = LY(c, bx - 1, by + k);
	}
	for (k = 0; k < 4; k++)                 /* top-right not available: p[3, -1] repeated */
		pt[5 + k] = topright ? LY(c, bx + 4 + k, by - 1) : pt[4];
#define P(X, Y) ((Y) < 0 ? pt[(X) + 1] : pl[Y])
	for (y = 0; y < 4; y++)
		for (x = 0; x < 4; x++) {
			int v;

			switch (mode) {
			case 0: v = pt[1 + x]; break;
			case 1: v = pl[y]; break;
			case 2:
				if (availT && availL)
					v = (pt[1] + pt[2] + pt[3] + pt[4] + pl[0] + pl[1] + pl[2] + pl[3] + 4) >> 3;
				else if (availL)
					v = (pl[0] + pl[1] + pl[2] + pl[3] + 2) >> 2;
				else if (availT)
					v = (pt[1] + pt[2] + pt[3] + pt[4] + 2) >> 2;
				else
					v = 128;
				break;
			case 3:
				if (x == 3 && y == 3)
					v = (pt[7] + 3 * pt[8] + 2) >> 2;
				else
					v = (pt[1 + x + y] + 2 * pt[2 + x + y] + pt[3 + x + y] + 2) >> 2;
				break;
			case 4:
				if (x > y)
					v = (P(x - y - 2, -1) + 2 * P(x - y - 1, -1) + P(x - y, -1) + 2) >> 2;
				else if (x < y)
					v = (P(-1, y - x - 2) + 2 * P(-1, y - x - 1) + P(-1, y - x) + 2) >> 2;
				else
					v = (P(0, -1) + 2 * pt[0] + pl[0] + 2) >> 2;
				break;
			case 5: {
				int z = 2 * x - y;

				if (z >= 0 && (z & 1) == 0)
					v = (P(x - (y >> 1) - 1, -1) + P(x - (y >> 1), -1) + 1) >> 1;
				else if (z >= 0)
					v = (P(x - (y >> 1) - 2, -1) + 2 * P(x - (y >> 1) - 1, -1) + P(x - (y >> 1), -1) + 2) >> 2;
				else if (z == -1)
					v = (pl[0] + 2 * pt[0] + pt[1] + 2) >> 2;
				else
					v = (P(-1, y - 1) + 2 * P(-1, y - 2) + P(-1, y - 3) + 2) >> 2;
				break;
			}
			case 6: {
				int z = 2 * y - x;

				if (z >= 0 && (z & 1) == 0)
					v = (P(-1, y - (x >> 1) - 1) + P(-1, y - (x >> 1)) + 1) >> 1;
				else if (z >= 0)
					v = (P(-1, y - (x >> 1) - 2) + 2 * P(-1, y - (x >> 1) - 1) + P(-1, y - (x >> 1)) + 2) >> 2;
				else if (z == -1)
					v = (pl[0] + 2 * pt[0] + pt[1] + 2) >> 2;
				else
					v = (P(x - 1, -1) + 2 * P(x - 2, -1) + P(x - 3, -1) + 2) >> 2;
				break;
			}
			case 7:
				if ((y & 1) == 0)
					v = (pt[1 + x + (y >> 1)] + pt[2 + x + (y >> 1)] + 1) >> 1;
				else
					v = (pt[1 + x + (y >> 1)] + 2 * pt[2 + x + (y >> 1)] + pt[3 + x + (y >> 1)] + 2) >> 2;
				break;
			default: {
				int z = x + 2 * y;

				if (z < 5 && (z & 1) == 0)
					v = (pl[y + (x >> 1)] + pl[y + (x >> 1) + 1] + 1) >> 1;
				else if (z < 5)
					v = (pl[y + (x >> 1)] + 2 * pl[y + (x >> 1) + 1] + pl[y + (x >> 1) + 2] + 2) >> 2;
				else if (z == 5)
					v = (pl[2] + 3 * pl[3] + 2) >> 2;
				else
					v = pl[3];
				break;
			}
			}
			LY(c, bx + x, by + y) = (uint8_t)v;
		}
#undef P
}

/* 8x8 block (8.3.2) with the reference sample filter */
RECON_UNUSED static void intra8x8(rctx *c, int bx, int by, int mode, int topright)
{
	int t[17], l[8], pf_t[17], pf_l[8], x, y, k, tl, ptl;   /* t[0] = p[-1,-1], t[1..16] = p[0..15,-1] */
	int availT = by > 0 || c->availT, availL = bx > 0 || c->availL;
	int availTL = (by > 0 && bx > 0) || (by == 0 && bx > 0 && c->availT) || (bx == 0 && by > 0 && c->availL) ||
	              (bx == 0 && by == 0 && c->availTL);

	t[0] = LY(c, bx - 1, by - 1);
	for (k = 0; k < 8; k++) {
		t[1 + k] = LY(c, bx + k, by - 1);
		l[k] = LY(c, bx - 1, by + k);
	}
	for (k = 8; k < 16; k++)
		t[1 + k] = topright ? LY(c, bx + k, by - 1) : t[8];
	tl = t[0];
	if (availT) {
		pf_t[1] = availTL ? (tl + 2 * t[1] + t[2] + 2) >> 2 : (3 * t[1] + t[2] + 2) >> 2;
		for (k = 2; k < 16; k++)
			pf_t[k] = (t[k - 1] + 2 * t[k] + t[k + 1] + 2) >> 2;
		pf_t[16] = (t[15] + 3 * t[16] + 2) >> 2;
	}
	if (availTL) {
		if (!availT && availL)
			ptl = (3 * tl + l[0] + 2) >> 2;
		else if (availT && !availL)
			ptl = (3 * tl + t[1] + 2) >> 2;
		else if (availT && availL)
			ptl = (t[1] + 2 * tl + l[0] + 2) >> 2;
		else
			ptl = tl;
		pf_t[0] = ptl;
	}
	if (availL) {
		pf_l[0] = availTL ? (tl + 2 * l[0] + l[1] + 2) >> 2 : (3 * l[0] + l[1] + 2) >> 2;
		for (k = 1; k < 7; k++)
			pf_l[k] = (l[k - 1] + 2 * l[k] + l[k + 1] + 2) >> 2;
		pf_l[7] = (l[6] + 3 * l[7] + 2) >> 2;
	}
#define T(X) pf_t[(X) + 1]
#define L(Y) pf_l[Y]
#define PP(X, Y) ((Y) < 0 ? T(X) : L(Y))
	for (y = 0; y < 8; y++)
		for (x = 0; x < 8; x++) {
			int v;

			switch (mode) {
			case 0: v = T(x); break;
			case 1: v = L(y); break;
			case 2:
				if (availT && availL) {
					v = 8;
					for (k = 0; k < 8; k++)
						v += T(k) + L(k);
					v >>= 4;
				} else if (availL) {
					v = 4;
					for (k = 0; k < 8; k++)
						v += L(k);
					v >>= 3;
				} else if (availT) {
					v = 4;
					for (k = 0; k < 8; k++)
						v += T(k);
					v >>= 3;
				} else {
					v = 128;
				}
				break;
			case 3:
				if (x == 7 && y == 7)
					v = (T(14) + 3 * T(15) + 2) >> 2;
				else
					v = (T(x + y) + 2 * T(x + y + 1) + T(x + y + 2) + 2) >> 2;
				break;
			case 4:
				if (x > y)
					v = (PP(x - y - 2, -1) + 2 * PP(x - y - 1, -1) + PP(x - y, -1) + 2) >> 2;
				else if (x < y)
					v = (PP(-1, y - x - 2) + 2 * PP(-1, y - x - 1) + PP(-1, y - x) + 2) >> 2;
				else
					v = (T(0) + 2 * T(-1) + L(0) + 2) >> 2;
				break;
			case 5: {
				int z = 2 * x - y;

				if (z >= 0 && (z & 1) == 0)
					v = (PP(x - (y >> 1) - 1, -1) + PP(x - (y >> 1), -1) + 1) >> 1;
				else if (z >= 0)
					v = (PP(x - (y >> 1) - 2, -1) + 2 * PP(x - (y >> 1) - 1, -1) + PP(x - (y >> 1), -1) + 2) >> 2;
				else if (z == -1)
					v = (L(0) + 2 * T(-1) + T(0) + 2) >> 2;
				else
					v = (PP(-1, y - 2 * x - 1) + 2 * PP(-1, y - 2 * x - 2) + PP(-1, y - 2 * x - 3) + 2) >> 2;
				break;
			}
			case 6: {
				int z = 2 * y - x;

				if (z >= 0 && (z & 1) == 0)
					v = (PP(-1, y - (x >> 1) - 1) + PP(-1, y - (x >> 1)) + 1) >> 1;
				else if (z >= 0)
					v = (PP(-1, y - (x >> 1) - 2) + 2 * PP(-1, y - (x >> 1) - 1) + PP(-1, y - (x >> 1)) + 2) >> 2;
				else if (z == -1)
					v = (L(0) + 2 * T(-1) + T(0) + 2) >> 2;
				else
					v = (PP(x - 2 * y - 1, -1) + 2 * PP(x - 2 * y - 2, -1) + PP(x - 2 * y - 3, -1) + 2) >> 2;
				break;
			}
			case 7:
				if ((y & 1) == 0)
					v = (T(x + (y >> 1)) + T(x + (y >> 1) + 1) + 1) >> 1;
				else
					v = (T(x + (y >> 1)) + 2 * T(x + (y >> 1) + 1) + T(x + (y >> 1) + 2) + 2) >> 2;
				break;
			default: {
				int z = x + 2 * y;

				if (z < 13 && (z & 1) == 0)
					v = (L(y + (x >> 1)) + L(y + (x >> 1) + 1) + 1) >> 1;
				else if (z < 13)
					v = (L(y + (x >> 1)) + 2 * L(y + (x >> 1) + 1) + L(y + (x >> 1) + 2) + 2) >> 2;
				else if (z == 13)
					v = (L(6) + 3 * L(7) + 2) >> 2;
				else
					v = L(7);
				break;
			}
			}
			LY(c, bx + x, by + y) = (uint8_t)v;
		}
#undef T
#undef L
#undef PP
}

RECON_UNUSED static void intra16x16(rctx *c, int mode)
{
	int x, y, k, v = 0;

	switch (mode) {
	case 0:
		for (y = 0; y < 16; y++)
			for (x = 0; x < 16; x++)
				LY(c, x, y) = LY(c, x, -1);
		break;
	case 1:
		for (y = 0; y < 16; y++)
			for (x = 0; x < 16; x++)
				LY(c, x, y) = LY(c, -1, y);
		break;
	case 2:
		if (c->availT && c->availL) {
			for (k = 0; k < 16; k++)
				v += LY(c, k, -1) + LY(c, -1, k);
			v = (v + 16) >> 5;
		} else if (c->availL) {
			for (k = 0; k < 16; k++)
				v += LY(c, -1, k);
			v = (v + 8) >> 4;
		} else if (c->availT) {
			for (k = 0; k < 16; k++)
				v += LY(c, k, -1);
			v = (v + 8) >> 4;
		} else {
			v = 128;
		}
		for (y = 0; y < 16; y++)
			for (x = 0; x < 16; x++)
				LY(c, x, y) = (uint8_t)v;
		break;
	default: {
		int H = 0, V = 0, a, b, cc;

		for (k = 0; k < 8; k++) {
			H += (k + 1) * (LY(c, 8 + k, -1) - LY(c, 6 - k, -1));
			V += (k + 1) * (LY(c, -1, 8 + k) - LY(c, -1, 6 - k));
		}
		a = 16 * (LY(c, -1, 15) + LY(c, 15, -1));
		b = (5 * H + 32) >> 6;
		cc = (5 * V + 32) >> 6;
		for (y = 0; y < 16; y++)
			for (x = 0; x < 16; x++)
				LY(c, x, y) = (uint8_t)rk_clip1((a + b * (x - 7) + cc * (y - 7) + 16) >> 5);
		break;
	}
	}
}

RECON_UNUSED static void intra_chroma(rctx *c, uint8_t buf[9][LC_STRIDE], int mode)
{
#define CB(x, y) LC(buf, x, y)
	int x, y, k;

	switch (mode) {
	case 0: {                        /* DC per 4x4 */
		int b;

		for (b = 0; b < 4; b++) {
			int xo = (b & 1) * 4, yo = (b >> 1) * 4, st = 0, sl = 0, v;

			for (k = 0; k < 4; k++) {
				st += CB(xo + k, -1);
				sl += CB(-1, yo + k);
			}
			if ((xo == 0 && yo == 0) || (xo == 4 && yo == 4)) {
				if (c->availT && c->availL)
					v = (st + sl + 4) >> 3;
				else if (c->availL)
					v = (sl + 2) >> 2;
				else if (c->availT)
					v = (st + 2) >> 2;
				else
					v = 128;
			} else if (xo == 4 && yo == 0) {
				if (c->availT)
					v = (st + 2) >> 2;
				else if (c->availL)
					v = (sl + 2) >> 2;
				else
					v = 128;
			} else {
				if (c->availL)
					v = (sl + 2) >> 2;
				else if (c->availT)
					v = (st + 2) >> 2;
				else
					v = 128;
			}
			for (y = 0; y < 4; y++)
				for (x = 0; x < 4; x++)
					CB(xo + x, yo + y) = (uint8_t)v;
		}
		break;
	}
	case 1:
		for (y = 0; y < 8; y++)
			for (x = 0; x < 8; x++)
				CB(x, y) = CB(-1, y);
		break;
	case 2:
		for (y = 0; y < 8; y++)
			for (x = 0; x < 8; x++)
				CB(x, y) = CB(x, -1);
		break;
	default: {
		int H = 0, V = 0, a, b, cc;

		for (k = 0; k < 4; k++) {
			H += (k + 1) * (CB(4 + k, -1) - CB(2 - k, -1));
			V += (k + 1) * (CB(-1, 4 + k) - CB(-1, 2 - k));
		}
		a = 16 * (CB(-1, 7) + CB(7, -1));
		b = (34 * H + 32) >> 6;
		cc = (34 * V + 32) >> 6;
		for (y = 0; y < 8; y++)
			for (x = 0; x < 8; x++)
				CB(x, y) = (uint8_t)rk_clip1((a + b * (x - 3) + cc * (y - 3) + 16) >> 5);
		break;
	}
	}
#undef CB
}

/* Intra4x4PredMode / Intra8x8PredMode prediction (8.3.1.1 / 8.3.2.1) for the 4x4 block (x, y) */
static int pred_mode(const rctx *c, int x, int y)
{
	const mbinfo *cur = MBI(c, c->addr);
	int a, b;

	if (x > 0)
		a = cur->ipred[y * 4 + x - 1];
	else if (!c->availL)
		return 2;
	else
		a = MBI(c, c->addr - 1)->ipred[y * 4 + 3];
	if (y > 0)
		b = cur->ipred[(y - 1) * 4 + x];
	else if (!c->availT)
		return 2;
	else
		b = MBI(c, c->addr - c->p->mb_w)->ipred[12 + x];
	if (a < 0)
		a = 2;
	if (b < 0)
		b = 2;
	return a < b ? a : b;
}

/* ---- the deblocking strength (8.7.2.1), stored per MB for pass 2 ------------------------------------- */

RECON_UNUSED static int mv_differ(const mbinfo *p, int pb, const mbinfo *q, int qb)
{
	int v, a0 = p->refid[0][pb], a1 = p->refid[1][pb], b0 = q->refid[0][qb], b1 = q->refid[1][qb];

#define MVD(m1, i1, l1, m2, i2, l2) (rk_abs((m1)->mv[l1][i1][0] - (m2)->mv[l2][i2][0]) >= 4 || rk_abs((m1)->mv[l1][i1][1] - (m2)->mv[l2][i2][1]) >= 4)
	v = a0 != b0;
	if (!v && a0 != -1)
		v = MVD(p, pb, 0, q, qb, 0);
	if (!v)
		v = a1 != b1 || (a1 != -1 && MVD(p, pb, 1, q, qb, 1));
	if (v) {
		if (a0 != b1 || a1 != b0)
			return 1;
		return (a0 != -1 && MVD(p, pb, 0, q, qb, 1)) || (a1 != -1 && MVD(p, pb, 1, q, qb, 0));
	}
	return 0;
#undef MVD
}

RECON_UNUSED static void compute_bs(rctx *c, recon_dbk *d)
{
	const mbinfo *q = MBI(c, c->addr);
	int dir, e, s;

	for (dir = 0; dir < 2; dir++)
		for (e = 0; e < 4; e++)
			for (s = 0; s < 4; s++) {
				const mbinfo *p;
				int qb = dir ? e * 4 + s : s * 4 + e, pb, bs;

				if (e == 0) {
					if (dir ? !c->availT : !c->availL) {
						d->bs[dir][e][s] = 0;
						continue;
					}
					p = dir ? MBI(c, c->addr - c->p->mb_w) : MBI(c, c->addr - 1);
					pb = dir ? 12 + s : s * 4 + 3;
				} else {
					if ((q->kind & MK_T8) && (e & 1)) {
						d->bs[dir][e][s] = 0;
						continue;
					}
					p = q;
					pb = dir ? (e - 1) * 4 + s : s * 4 + e - 1;
				}
				if ((p->kind | q->kind) & MK_INTRA)
					bs = e == 0 ? 4 : 3;
				else if (((p->nz >> pb) & 1) || ((q->nz >> qb) & 1))
					bs = 2;
				else
					bs = mv_differ(p, pb, q, qb);
				d->bs[dir][e][s] = (uint8_t)bs;
			}
	d->qp = q->qp;
	d->qp_left = c->availL ? MBI(c, c->addr - 1)->qp : 0;
	d->qp_top = c->availT ? MBI(c, c->addr - c->p->mb_w)->qp : 0;
	if (c->p->disable_deblock == 1)
		memset(d->bs, 0, sizeof(d->bs));
}

/* ---- pass 2: deblocking one macroblock in place (y/u/v point at its top-left sample) ------------------ */

RECON_UNUSED static void deblock_mb(const recon_params *p, const recon_dbk *d, uint8_t *y, int ys, uint8_t *u, uint8_t *v, int cs)
{
	int dir, e, comp;

	for (dir = 0; dir < 2; dir++)
		for (e = 0; e < 4; e++) {
			int qpp = e ? d->qp : (dir ? d->qp_top : d->qp_left), qpav = (qpp + d->qp + 1) >> 1;
			int ia = rk_clip3(0, 51, qpav + p->alpha_offset), ib = rk_clip3(0, 51, qpav + p->beta_offset);
			const uint8_t *bs = d->bs[dir][e];

			if (!(bs[0] | bs[1] | bs[2] | bs[3]))
				continue;
			if (dir == 0)
				RK_EDGE_LUMA(y + e * 4, 1, ys, bs, deb_alpha[ia], deb_beta[ib], deb_tc0[ia]);
			else
				RK_EDGE_LUMA(y + e * 4 * ys, ys, 1, bs, deb_alpha[ia], deb_beta[ib], deb_tc0[ia]);
		}
	for (comp = 0; comp < 2; comp++) {
		uint8_t *plane = comp ? v : u;
		int off = p->cqp_offset[comp];

		for (dir = 0; dir < 2; dir++)
			for (e = 0; e < 2; e++) {
				int qq = chroma_qp_tab[rk_clip3(0, 51, d->qp + off)];
				int qpp = e ? qq : chroma_qp_tab[rk_clip3(0, 51, (dir ? d->qp_top : d->qp_left) + off)];
				int qpav = (qpp + qq + 1) >> 1;
				int ia = rk_clip3(0, 51, qpav + p->alpha_offset), ib = rk_clip3(0, 51, qpav + p->beta_offset);
				const uint8_t *bs = d->bs[dir][e * 2];

				if (!(bs[0] | bs[1] | bs[2] | bs[3]))
					continue;
				if (dir == 0)
					RK_EDGE_CHROMA(plane + e * 4, 1, cs, bs, deb_alpha[ia], deb_beta[ib], deb_tc0[ia]);
				else
					RK_EDGE_CHROMA(plane + e * 4 * cs, cs, 1, bs, deb_alpha[ia], deb_beta[ib], deb_tc0[ia]);
			}
	}
}

/* ---- stage A: record, motion, plan ------------------------------------------------------------------- */

static int walk_record(const int16_t *h, blocks *b)
{
	const int16_t *w = h + MBH_SIZE;
	int type = h[MBH_TYPE], cbp = h[MBH_CBP], t8 = h[MBH_FLAGS] & MBF_OUT_T8;
	uint16_t cl = (uint16_t)h[MBH_CBF_LUMA], cc = (uint16_t)h[MBH_CBF_CHROMA];
	int b8, i, k;

	clear_blocks(b);
	if (type == MBT_SKIP)
		return 0;
	if (h[MBH_FLAGS] & MBF_OUT_PCM) {
		b->pcm = w;
		return 0;
	}
	if (type < 100) {
		b->mvd = w;
		w += (2 * h[MBH_NMVD] + 7) & ~7;
	}
	if (type >= 101 && type <= 124 && (cc & 1)) {
		b->lumadc = w;
		w += 16;
	}
	for (b8 = 0; b8 < 4; b8++) {
		if (!((cbp >> b8) & 1))
			continue;
		if (t8) {
			b->luma8[b8] = w;
			w += 64;
			continue;
		}
		RECON_UNROLL(4)
		for (i = 0; i < 4; i++) {
			int x = (b8 & 1) * 2 + (i & 1), y = (b8 >> 1) * 2 + (i >> 1), on = (cl >> (y * 4 + x)) & 1;

			b->luma4[b8 * 4 + i] = on ? w : NULL;
			w += on << 4;
		}
	}
	if (cbp >> 4)
		for (k = 0; k < 2; k++)
			if ((cc >> (1 + k)) & 1) {
				b->cdc[k] = w;
				w += 8;
			}
	if ((cbp >> 4) == 2)
		for (k = 0; k < 2; k++)
			for (i = 0; i < 4; i++)
				if ((cc >> (3 + k * 4 + i)) & 1) {
					b->cac[k][i] = w;
					w += 16;
				}
	return (int)(w - h) == h[MBH_LEN] ? 0 : -1;
}

/* B macroblock types 0..21: partition shape (0 16x16, 1 16x8, 2 8x16) and lists per partition */
static const uint8_t b_shape[22] = { 0, 0, 0, 0, 1, 2, 1, 2, 1, 2, 1, 2, 1, 2, 1, 2, 1, 2, 1, 2, 1, 2 };
static const uint8_t b_pred[22][2] = {
	{ 0, 0 }, { 1, 0 }, { 2, 0 }, { 3, 0 }, { 1, 1 }, { 1, 1 }, { 2, 2 }, { 2, 2 }, { 1, 2 }, { 1, 2 },
	{ 2, 1 }, { 2, 1 }, { 1, 3 }, { 1, 3 }, { 2, 3 }, { 2, 3 }, { 3, 1 }, { 3, 1 }, { 3, 2 }, { 3, 2 },
	{ 3, 3 }, { 3, 3 }
};
static const uint8_t bsub_pred[13] = { 0, 1, 2, 3, 1, 1, 2, 2, 3, 3, 1, 2, 3 };
static const uint8_t bsub_shape[13] = { 0, 0, 0, 0, 1, 2, 1, 2, 1, 2, 3, 3, 3 };
static const uint8_t shape_n[4] = { 1, 2, 2, 4 };
static const uint8_t sub_part[4][4][4] = {
	{ { 0, 0, 2, 2 } },
	{ { 0, 0, 2, 1 }, { 0, 1, 2, 1 } },
	{ { 0, 0, 1, 2 }, { 1, 0, 1, 2 } },
	{ { 0, 0, 1, 1 }, { 1, 0, 1, 1 }, { 0, 1, 1, 1 }, { 1, 1, 1, 1 } },
};

static void derive_motion_kind(rctx *c, const int16_t *h, const blocks *b, int *kind);

/* derive_motion_kind, timed by macroblock kind (RT_M_* / RT_N_*; the waits for other SPEs left out) */
static void derive_motion(rctx *c, const int16_t *h, const blocks *b)
{
	RECON_TIME_T w0 = RECON_WAITED();
	RECON_TICK_T t0 = RECON_TIMER();
	int kind = 0;

	derive_motion_kind(c, h, b, &kind);
	c->times[RT_M_PSKIP + kind] += RECON_ELAPSED(t0, RECON_TIMER()) - (RECON_TIME_T)(RECON_WAITED() - w0);
	c->times[RT_N_PSKIP + kind] += 1;
}

static void derive_motion_kind(rctx *c, const int16_t *h, const blocks *b, int *kind)
{
	const recon_params *p = c->p;
	mbinfo *m = MBI(c, c->addr);
	int type = h[MBH_TYPE], b8, list, k;
	const int16_t *mvd = b->mvd;

	clear_motion(m);
	if (type == MBT_SKIP && p->slice_type == SLICE_P) {
		int mx, my;

		pskip_mv(c, &mx, &my);
		set_motion(c, 0, 0, 0, 4, 4, 0, mx, my);
	} else if (p->slice_type == SLICE_B && (type == MBT_SKIP || type == 0)) {   /* B_Skip, B_Direct_16x16 */
		*kind = 1;
		if (p->direct_spatial)
			direct16(c);
		else
			direct_temporal(c, 15);
	} else if ((p->slice_type == SLICE_P && type == 3) || type == 22) {
		int sub[4], pred[4], shape[4], dmask = 0;

		*kind = 3;
		for (b8 = 0; b8 < 4; b8++) {
			sub[b8] = h[MBH_SUB0 + b8];
			pred[b8] = p->slice_type == SLICE_P ? 1 : bsub_pred[sub[b8]];
			shape[b8] = p->slice_type == SLICE_P ? sub[b8] : bsub_shape[sub[b8]];
			if (!pred[b8])
				dmask |= 1 << b8;
		}
		if (dmask) {
			if (p->direct_spatial)
				direct_spatial(c, dmask);
			else
				direct_temporal(c, dmask);
			if (c->error)
				return;
		}
		/* refs first (they are all known), then the mvs list by list in parse order */
		for (list = 0; list < 2; list++)
			for (b8 = 0; b8 < 4; b8++)
				if ((pred[b8] >> list) & 1) {
					int r = (uint8_t)(h[MBH_REF0 + b8] >> (8 * list));

					set_motion(c, list, (b8 & 1) * 2, (b8 >> 1) * 2, 2, 2, r, 0, 0);
				} else if (pred[b8]) {
					set_motion(c, list, (b8 & 1) * 2, (b8 >> 1) * 2, 2, 2, -1, 0, 0);
				}
		for (list = 0; list < 2; list++)
			for (b8 = 0; b8 < 4; b8++) {
				int sh = shape[b8];

				if (!((pred[b8] >> list) & 1))
					continue;
				for (k = 0; k < shape_n[sh]; k++) {
					const uint8_t *q = sub_part[sh][k];
					int x = (b8 & 1) * 2 + q[0], y = (b8 >> 1) * 2 + q[1], mx, my;
					int r = m->ref[list][y * 4 + x];

					pred_mv(c, list, r, x, y, q[2], 0, &mx, &my);
					mx += *mvd++;
					my += *mvd++;
					set_motion(c, list, x, y, q[2], q[3], r, mx, my);
				}
			}
	} else {
		int shape = p->slice_type == SLICE_P ? type : b_shape[type], np = shape ? 2 : 1;
		int pr[2];

		*kind = 2;
		pr[0] = p->slice_type == SLICE_P ? 1 : b_pred[type][0];
		pr[1] = p->slice_type == SLICE_P ? 1 : b_pred[type][1];
		for (list = 0; list < 2; list++)
			for (k = 0; k < np; k++) {
				int x = shape == 2 ? k * 2 : 0, y = shape == 1 ? k * 2 : 0;
				int w = shape == 2 ? 2 : 4, hh = shape == 1 ? 2 : 4, mx, my, r;
				int first8 = shape == 2 ? k : 2 * k;

				if (!((pr[k] >> list) & 1)) {
					set_motion(c, list, x, y, w, hh, -1, 0, 0);
					continue;
				}
				r = (uint8_t)(h[MBH_REF0 + first8] >> (8 * list));
				pred_mv(c, list, r, x, y, w, shape == 0 ? 0 : shape == 1 ? 1 + k : 3 + k, &mx, &my);
				mx += *mvd++;
				my += *mvd++;
				set_motion(c, list, x, y, w, hh, r, mx, my);
			}
	}
	/* the references must exist (picture_setup checked the lists themselves) */
#ifdef __SPU__
	{
		vec_char16 r0 = *(const vec_char16 *)(const void *)m->ref[0], r1 = *(const vec_char16 *)(const void *)m->ref[1];
		vec_uchar16 bad = spu_or(spu_cmpgt(r0, spu_splats((signed char)(p->num_ref[0] - 1))),
		                         spu_cmpgt(r1, spu_splats((signed char)(p->num_ref[1] - 1))));

		if (spu_extract(spu_gather(bad), 0))
			c->error = RECON_ERR_REF;
	}
	(void)k;
#else
	for (list = 0; list < 2; list++)
		for (k = 0; k < 16; k++)
			if (m->ref[list][k] >= 0 && (m->ref[list][k] >= p->num_ref[list] || !p->ref[list][m->ref[list][k]]))
				c->error = RECON_ERR_REF;
#endif
}

/* equal motion of two 4x4 blocks */
static inline int same_motion(const mbinfo *m, int a, int b)
{
	return m->ref[0][a] == m->ref[0][b] && m->ref[1][a] == m->ref[1][b] && m->mv[0][a][0] == m->mv[0][b][0] &&
	       m->mv[0][a][1] == m->mv[0][b][1] && m->mv[1][a][0] == m->mv[1][b][0] && m->mv[1][a][1] == m->mv[1][b][1];
}

static int rect_uniform(const mbinfo *m, int x, int y, int w, int h)
{
	int i, j, a = y * 4 + x;

	for (j = y; j < y + h; j++)
		for (i = x; i < x + w; i++)
			if (!same_motion(m, a, j * 4 + i))
				return 0;
	return 1;
}

static void add_part(rctx *c, mbwork *w, int x, int y, int pw, int ph)
{
	const mbinfo *m = MBI(c, c->addr);
	part *pt = &w->parts[w->nparts++];
	int list, bi = y * 4 + x;

	const int lx = c->mb_x * 16 + x * 4, ly = c->mb_y * 16 + y * 4;

	pt->x = (uint8_t)x;
	pt->y = (uint8_t)y;
	pt->w = (uint8_t)pw;
	pt->h = (uint8_t)ph;
	for (list = 0; list < 2; list++) {
		const int ref = m->ref[list][bi], mx = m->mv[list][bi][0], my = m->mv[list][bi][1];

		pt->ref[list] = (int8_t)ref;
		pt->mv[list][0] = (int16_t)mx;
		pt->mv[list][1] = (int16_t)my;
		pt->f[list] = -1;
		if (ref < 0)
			continue;
		pt->f[list] = (int16_t)w->nfetch;
#ifdef RECON_FETCH_PART
		RECON_FETCH_PART(c, w, &w->fetches[w->nfetch], list, ref, lx, ly, mx, my, pw, ph);
#else
		RECON_FETCH_ADD(c, w, &w->fetches[w->nfetch], 0, list, ref, lx + (mx >> 2) - 2, ly + (my >> 2) - 2, pw * 4 + 5, ph * 4 + 5);
		RECON_FETCH_ADD(c, w, &w->fetches[w->nfetch + 1], 1, list, ref, lx / 2 + (mx >> 3), ly / 2 + (my >> 3), pw * 2 + 1, ph * 2 + 1);
		RECON_FETCH_ADD(c, w, &w->fetches[w->nfetch + 2], 2, list, ref, lx / 2 + (mx >> 3), ly / 2 + (my >> 3), pw * 2 + 1, ph * 2 + 1);
#endif
		w->nfetch += 3;
	}
}

#ifdef __SPU__
/* the blocks with the motion of block a (both lists' ref_idx and mv), bit 15 - k for block k */
static unsigned eq_mask(const mbinfo *m, int a)
{
	static const vec_uchar16 splatw[4] = {
		{ 0, 1, 2, 3, 0, 1, 2, 3, 0, 1, 2, 3, 0, 1, 2, 3 }, { 4, 5, 6, 7, 4, 5, 6, 7, 4, 5, 6, 7, 4, 5, 6, 7 },
		{ 8, 9, 10, 11, 8, 9, 10, 11, 8, 9, 10, 11, 8, 9, 10, 11 }, { 12, 13, 14, 15, 12, 13, 14, 15, 12, 13, 14, 15, 12, 13, 14, 15 },
	};
	const vec_uint4 *v0 = (const vec_uint4 *)(const void *)m->mv[0], *v1 = (const vec_uint4 *)(const void *)m->mv[1];
	vec_uint4 s0 = spu_shuffle(v0[a >> 2], v0[a >> 2], splatw[a & 3]), s1 = spu_shuffle(v1[a >> 2], v1[a >> 2], splatw[a & 3]);
	vec_uchar16 r0 = *(const vec_uchar16 *)(const void *)m->ref[0], r1 = *(const vec_uchar16 *)(const void *)m->ref[1];
	vec_uchar16 req = spu_and(spu_cmpeq(r0, spu_splats(spu_extract(r0, a))), spu_cmpeq(r1, spu_splats(spu_extract(r1, a))));
	unsigned mv = 0;
	int r;

	for (r = 0; r < 4; r++)
		mv = mv << 4 | spu_extract(spu_gather(spu_and(spu_cmpeq(v0[r], s0), spu_cmpeq(v1[r], s1))), 0);
	return mv & spu_extract(spu_gather(req), 0);
}

/* bit mask (bit 15 - k for block k) of the w x h rectangle at (x, y) */
static inline unsigned rect_bits(int x, int y, int w, int h)
{
	unsigned row = (((1u << w) - 1) << (4 - x - w)) & 15, m = 0;
	int j;

	for (j = y; j < y + h; j++)
		m |= row << (4 * (3 - j));
	return m;
}
#endif

/* the motion compensation plan: rectangles of equal motion, as large as the MB's structure allows */
static void plan_mc(rctx *c, mbwork *w)
{
	const mbinfo *m = MBI(c, c->addr);
	int b8, j;

	w->nparts = w->nfetch = 0;
	w->io_n = w->io_used = 0;
#ifdef __SPU__
	{
		unsigned e0 = eq_mask(m, 0);

		if (e0 == 0xFFFF) {
			add_part(c, w, 0, 0, 4, 4);
			return;
		}
		if ((e0 & 0xFF00) == 0xFF00 && (eq_mask(m, 8) & 0x00FF) == 0x00FF) {
			add_part(c, w, 0, 0, 4, 2);
			add_part(c, w, 0, 2, 4, 2);
			return;
		}
		if ((e0 & 0xCCCC) == 0xCCCC && (eq_mask(m, 2) & 0x3333) == 0x3333) {
			add_part(c, w, 0, 0, 2, 4);
			add_part(c, w, 2, 0, 2, 4);
			return;
		}
		for (b8 = 0; b8 < 4; b8++) {
			int x = (b8 & 1) * 2, y = (b8 >> 1) * 2;
			unsigned q = rect_bits(x, y, 2, 2);

			if ((eq_mask(m, y * 4 + x) & q) == q)
				add_part(c, w, x, y, 2, 2);
			else if (rect_uniform(m, x, y, 2, 1) && rect_uniform(m, x, y + 1, 2, 1)) {
				add_part(c, w, x, y, 2, 1);
				add_part(c, w, x, y + 1, 2, 1);
			} else if (rect_uniform(m, x, y, 1, 2) && rect_uniform(m, x + 1, y, 1, 2)) {
				add_part(c, w, x, y, 1, 2);
				add_part(c, w, x + 1, y, 1, 2);
			} else {
				for (j = 0; j < 4; j++)
					add_part(c, w, x + (j & 1), y + (j >> 1), 1, 1);
			}
		}
		return;
	}
#endif
	if (rect_uniform(m, 0, 0, 4, 4)) {
		add_part(c, w, 0, 0, 4, 4);
	} else if (rect_uniform(m, 0, 0, 4, 2) && rect_uniform(m, 0, 2, 4, 2)) {
		add_part(c, w, 0, 0, 4, 2);
		add_part(c, w, 0, 2, 4, 2);
	} else if (rect_uniform(m, 0, 0, 2, 4) && rect_uniform(m, 2, 0, 2, 4)) {
		add_part(c, w, 0, 0, 2, 4);
		add_part(c, w, 2, 0, 2, 4);
	} else {
		for (b8 = 0; b8 < 4; b8++) {
			int x = (b8 & 1) * 2, y = (b8 >> 1) * 2;

			if (rect_uniform(m, x, y, 2, 2)) {
				add_part(c, w, x, y, 2, 2);
			} else if (rect_uniform(m, x, y, 2, 1) && rect_uniform(m, x, y + 1, 2, 1)) {
				add_part(c, w, x, y, 2, 1);
				add_part(c, w, x, y + 1, 2, 1);
			} else if (rect_uniform(m, x, y, 1, 2) && rect_uniform(m, x + 1, y, 1, 2)) {
				add_part(c, w, x, y, 1, 2);
				add_part(c, w, x + 1, y, 1, 2);
			} else {
				for (j = 0; j < 4; j++)
					add_part(c, w, x + (j & 1), y + (j >> 1), 1, 1);
			}
		}
	}
}

static void stage_a(rctx *c, mbwork *w)
{
	const int16_t *h = w->rec;
	mbinfo *m = MBI(c, c->addr);
	int type = h[MBH_TYPE], t8 = h[MBH_FLAGS] & MBF_OUT_T8, k;

	RECON_TICK_T t0_ = RECON_TIMER();

	w->addr = c->addr;
	w->nparts = w->nfetch = 0;
	w->io_n = w->io_used = 0;
	if (h[MBH_ADDR] != c->addr || walk_record(h, &w->b) != 0) {
		c->error = RECON_ERR_RECORD;
		return;
	}
#ifdef __SPU__
	*(vec_char16 *)(void *)m->ipred = spu_splats((signed char)-1);
	if (!(h[MBH_FLAGS] & MBF_OUT_PCM) && type < 100) {
		/* inter: kind, qp, nz are the first 4 bytes of the last quadword (the rest is padding) */
		unsigned kind = (type == MBT_SKIP ? MK_SKIP : 0) | (t8 ? MK_T8 : 0);

		*(vec_uint4 *)(void *)&m->kind = spu_promote(kind << 24 | (unsigned)(uint8_t)h[MBH_QP] << 16 | (uint16_t)h[MBH_CBF_LUMA], 0);
		TSTOP(RT_A_WALK);
		goto inter;
	}
#else
	memset(m->ipred, -1, sizeof(m->ipred));
#endif
	m->kind = 0;
	m->qp = (int8_t)h[MBH_QP];
	m->nz = (uint16_t)h[MBH_CBF_LUMA];
	if (h[MBH_FLAGS] & MBF_OUT_PCM) {
		m->kind = MK_INTRA | MK_PCM;
		m->qp = 0;
		m->nz = 0xFFFF;
	} else if (type >= 100) {
		int it = type - 100;

		m->kind = MK_INTRA;
		if (it == 0) {                  /* I_NxN: the prediction modes (they only need the neighbours' modes) */
			m->kind |= MK_INXN | (t8 ? MK_T8 : 0);
			for (k = 0; k < (t8 ? 4 : 16); k++) {
				int raw = (h[MBH_IPRED0 + (k >> 2)] >> ((k & 3) * 4)) & 15;
				int x = t8 ? (k & 1) * 2 : (k >> 2 & 1) * 2 + (k & 1), y = t8 ? (k >> 1) * 2 : (k >> 3) * 2 + (k >> 1 & 1);
				int pm = pred_mode(c, x, y), mode = raw == 8 ? pm : raw < pm ? raw : raw + 1;

				if (t8)
					m->ipred[y * 4 + x] = m->ipred[y * 4 + x + 1] = m->ipred[(y + 1) * 4 + x] =
						m->ipred[(y + 1) * 4 + x + 1] = (int8_t)mode;
				else
					m->ipred[y * 4 + x] = (int8_t)mode;
			}
		} else {
			m->kind |= MK_I16;
			m->nz = 0xFFFF;
		}
	} else {
		if (type == MBT_SKIP)
			m->kind = MK_SKIP;
		if (t8)
			m->kind |= MK_T8;
	}
	if (m->kind & MK_INTRA) {
		clear_motion(m);
		TSTOP(RT_A_WALK);
		return;
	}
	TSTOP(RT_A_WALK);
#ifdef __SPU__
inter:
#endif
	{
		RECON_TIME_T w0_ = RECON_WAITED();
		TSTART();
		derive_motion(c, h, &w->b);
		TSTOP(RT_A_MOTION);
		c->times[RT_A_MOTION] -= (RECON_TIME_T)(RECON_WAITED() - w0_);   /* waits for the colocated field */
	}
	if (c->error)
		return;
	{
		RECON_TIME_T w0_ = RECON_WAITED();
		TSTART();
		plan_mc(c, w);
		TSTOP(RT_A_PLAN);
		c->times[RT_A_PLAN] -= (RECON_TIME_T)(RECON_WAITED() - w0_);     /* waits for reference rows */
	}
	{
		TSTART();
		io_fetch_issue(c, w);
		TSTOP(RT_A_FETCH);
	}
}

/* ---- stage B: pixels ---------------------------------------------------------------------------------- */

static void mc_exec(rctx *c, mbwork *w)
{
	const recon_params *p = c->p;
	int k, comp;
	uint8_t pl[2][16 * 16] __attribute__((aligned(16)));
	uint8_t pc[2][2][8 * 16] __attribute__((aligned(16)));    /* chroma rows 16 bytes apart (SIMD) */

	for (k = 0; k < w->nparts; k++) {
		const part *pt = &w->parts[k];
		int list, W4 = pt->w * 4, H4 = pt->h * 4, use0 = pt->ref[0] >= 0, use1 = pt->ref[1] >= 0;

		for (list = 0; list < 2; list++) {
			const fetch *f;

			if (pt->ref[list] < 0)
				continue;
			f = &w->fetches[pt->f[list]];
			RK_MC_LUMA(pl[list], 16, f[0].data, f[0].stride, W4, H4, pt->mv[list][0] & 3, pt->mv[list][1] & 3);
			RK_MC_CHROMA(pc[list][0], 16, f[1].data, f[1].stride, W4 / 2, H4 / 2, pt->mv[list][0] & 7, pt->mv[list][1] & 7);
			RK_MC_CHROMA(pc[list][1], 16, f[2].data, f[2].stride, W4 / 2, H4 / 2, pt->mv[list][0] & 7, pt->mv[list][1] & 7);
		}
		/* weighted sample prediction (8.4.2.3); default weights take the plain paths (same bytes) */
		for (comp = 0; comp < 3; comp++) {
			int bw = comp ? W4 / 2 : W4, bh = comp ? H4 / 2 : H4, r0 = pt->ref[0], r1 = pt->ref[1];
			const uint8_t *a = comp ? pc[0][comp - 1] : pl[0], *b = comp ? pc[1][comp - 1] : pl[1];
			uint8_t *dst = comp == 0 ? &LY(c, pt->x * 4, pt->y * 4) : comp == 1 ? &LC(c->lu, pt->x * 2, pt->y * 2) : &LC(c->lv, pt->x * 2, pt->y * 2);
			int ds = comp ? LC_STRIDE : LY_STRIDE;

			if (use0 && use1) {
				int w0 = 32, w1 = 32, logwd = 5, o = 0;

				if (p->wp_mode == 2) {
					w0 = c->iw0[r0][r1];
					w1 = 64 - w0;
				} else if (p->wp_mode == 1) {
					logwd = comp ? p->chroma_log2 : p->luma_log2;
					w0 = comp ? p->cw[0][r0][comp - 1] : p->lw[0][r0];
					w1 = comp ? p->cw[1][r1][comp - 1] : p->lw[1][r1];
					o = ((comp ? p->co[0][r0][comp - 1] : p->lo[0][r0]) + (comp ? p->co[1][r1][comp - 1] : p->lo[1][r1]) + 1) >> 1;
				}
				if (w0 == w1 && w0 == (1 << logwd) && o == 0)
					RK_PRED_AVG(dst, ds, a, b, 16, bw, bh);
				else
					RK_PRED_BI(dst, ds, a, b, 16, bw, bh, w0, w1, logwd, o);
			} else {
				int l = use0 ? 0 : 1, rr = l ? r1 : r0;
				const uint8_t *s = l ? b : a;

				if (p->wp_mode == 1) {
					int logwd = comp ? p->chroma_log2 : p->luma_log2;
					int wt = comp ? p->cw[l][rr][comp - 1] : p->lw[l][rr], o = comp ? p->co[l][rr][comp - 1] : p->lo[l][rr];

					if (wt == (1 << logwd) && o == 0)
						RK_PRED_COPY(dst, ds, s, 16, bw, bh);
					else
						RK_PRED_UNI(dst, ds, s, 16, bw, bh, wt, logwd, o);
				} else {
					RK_PRED_COPY(dst, ds, s, 16, bw, bh);
				}
			}
		}
	}
}

/* the residual of a 4x4 luma block at raster (x, y) of the MB buffer */
static void add_luma4(rctx *c, const blocks *b, int bi, int x, int y, int qp, const int32_t *dc)
{
	int32_t dcv = dc ? dc[y * 4 + x] : 0;

	if (!b->luma4[bi] && !dcv)
		return;
	RK_RESID4(&LY(c, x * 4, y * 4), LY_STRIDE, b->luma4[bi], qp, dc != NULL, dcv);
}

static void chroma_residual(rctx *c, const blocks *b, int qp)
{
	int comp, i;

	for (comp = 0; comp < 2; comp++) {
		int qpc = chroma_qp_tab[rk_clip3(0, 51, qp + c->p->cqp_offset[comp])];
		int32_t dc[4] = { 0, 0, 0, 0 };
		uint8_t (*buf)[LC_STRIDE] = comp ? c->lv : c->lu;

		if (b->cdc[comp])
			rk_chroma_dc(dc, b->cdc[comp], qpc);
		for (i = 0; i < 4; i++)
			if (b->cac[comp][i] || dc[i])
				RK_RESID4(&LC(buf, (i & 1) * 4, (i >> 1) * 4), LC_STRIDE, b->cac[comp][i], qpc, 1, dc[i]);
	}
}

RECON_UNUSED static void store_col(rctx *c, recon_col *dst)
{
	const mbinfo *m = MBI(c, c->addr);
	static const uint8_t corner[4] = { 0, 3, 12, 15 };
	int b8, l;

	for (b8 = 0; b8 < 4; b8++) {
		recon_col *cb = &dst[b8];

		for (l = 0; l < 2; l++) {
			cb->ref[l] = m->ref[l][corner[b8]];
			cb->mv[l][0] = m->mv[l][corner[b8]][0];
			cb->mv[l][1] = m->mv[l][corner[b8]][1];
			cb->refid[l] = m->refid[l][corner[b8]];
		}
	}
}

#ifndef RECON_COL_OUT
#define RECON_COL_OUT(c) (&(c)->out->col[(c)->addr * 4])
#define RECON_DBK_OUT(c) (&(c)->dbk[(c)->addr])
#endif
#ifndef RECON_BS_HOOK
#define RECON_BS_HOOK(c, col, dbk)  \
	do {                            \
		store_col(c, col);          \
		compute_bs(c, dbk);         \
	} while (0)
#endif

static void stage_b(rctx *c, mbwork *w)
{
	const int16_t *h = w->rec;
	const blocks *b = &w->b;
	const mbinfo *m = MBI(c, c->addr);
	int type = h[MBH_TYPE], qp = h[MBH_QP], cbp = h[MBH_CBP], t8 = h[MBH_FLAGS] & MBF_OUT_T8, i, k;

	{
		TSTART();
		io_load_neighbours(c);
		TSTOP(RT_STORE);
	}
	if (m->kind & MK_PCM) {
		for (i = 0; i < 256; i++)
			LY(c, i & 15, i >> 4) = (uint8_t)b->pcm[i];
		for (i = 0; i < 64; i++) {
			LC(c->lu, i & 7, i >> 3) = (uint8_t)b->pcm[256 + i];
			LC(c->lv, i & 7, i >> 3) = (uint8_t)b->pcm[320 + i];
		}
	} else if (m->kind & MK_INTRA) {
		TSTART();
		if (m->kind & MK_INXN) {
			for (k = 0; k < (t8 ? 4 : 16); k++) {
				int x = t8 ? (k & 1) * 2 : (k >> 2 & 1) * 2 + (k & 1), y = t8 ? (k >> 1) * 2 : (k >> 3) * 2 + (k >> 1 & 1);
				int mode = m->ipred[y * 4 + x];

				if (t8) {
					int tr = k == 0 ? c->availT : k == 1 ? c->availTR : k == 2 ? 1 : 0;

					RK_INTRA8(c, x * 4, y * 4, mode, tr);
					if (b->luma8[k])
						RK_RESID8(&LY(c, x * 4, y * 4), LY_STRIDE, b->luma8[k], qp);
				} else {
					static const int8_t tr4[16] = { 1, 1, 1, 0, 1, 1, 1, 0, 1, 1, 1, 0, 1, 0, 1, 0 };
					int tr = tr4[k];

					if (y == 0 && (k == 0 || k == 1 || k == 4))
						tr = c->availT;
					if (k == 5)
						tr = c->availTR;
					RK_INTRA4(c, x * 4, y * 4, mode, tr);
					add_luma4(c, b, k, x, y, qp, NULL);
				}
			}
		} else {                        /* I_16x16 */
			int32_t dc[16];

			RK_INTRA16(c, (type - 101) & 3);
			memset(dc, 0, sizeof(dc));
			if (b->lumadc)
				rk_luma_dc(dc, b->lumadc, qp);
			for (k = 0; k < 16; k++) {
				int x = (k >> 2 & 1) * 2 + (k & 1), y = (k >> 3) * 2 + (k >> 1 & 1);

				add_luma4(c, b, k, x, y, qp, dc);
			}
		}
		RK_INTRA_CHROMA(c, c->lu, h[MBH_CPRED]);
		RK_INTRA_CHROMA(c, c->lv, h[MBH_CPRED]);
		chroma_residual(c, b, qp);
		TSTOP(RT_INTRA);
	} else {
		{
			TSTART();
			io_fetch_wait(c, w);
			TSTOP(RT_DMAWAIT);
		}
		{
			TSTART();
			mc_exec(c, w);
			TSTOP(RT_MC);
		}
		{
			TSTART();
			for (k = 0; k < 4; k++) {
				int x = (k & 1) * 2, y = (k >> 1) * 2;

				if (!((cbp >> k) & 1))
					continue;
				if (t8) {
					RK_RESID8(&LY(c, x * 4, y * 4), LY_STRIDE, b->luma8[k], qp);
				} else {
					for (i = 0; i < 4; i++)
						add_luma4(c, b, k * 4 + i, x + (i & 1), y + (i >> 1), qp, NULL);
				}
			}
			chroma_residual(c, b, qp);
			TSTOP(RT_RESID);
		}
	}
	{
		TSTART();
		io_store_mb(c);
		TSTOP(RT_STORE);
	}
	{
		TSTART();
		RECON_BS_HOOK(c, RECON_COL_OUT(c), RECON_DBK_OUT(c));
		TSTOP(RT_BS);
	}
	io_mb_done(c);
}

/* the SPU has no divide: neighbouring addresses step the position */
static void set_position(rctx *c, int addr)
{
	int d = addr - c->addr, w = c->p->mb_w;

	if (d >= -2 && d <= 2) {                /* pass 1 alternates n + 1 (stage A) and n (stage B) */
		for (; d > 0; d--)
			if (++c->mb_x == w) {
				c->mb_x = 0;
				c->mb_y++;
			}
		for (; d < 0; d++)
			if (--c->mb_x < 0) {
				c->mb_x = w - 1;
				c->mb_y--;
			}
	} else {
		c->mb_x = addr % w;
		c->mb_y = addr / w;
	}
	c->addr = addr;
	c->availL = c->mb_x > 0;
	c->availT = c->mb_y > 0;
	c->availTR = c->mb_y > 0 && c->mb_x < c->p->mb_w - 1;
	c->availTL = c->mb_y > 0 && c->mb_x > 0;
}

/* per picture: implicit weights (8.4.2.3.1) and the picture ids of the list entries */
static void picture_setup(rctx *c)
{
	const recon_params *p = c->p;
	int i, j, l;

	for (l = 0; l < 2; l++)
		for (i = 0; i < RECON_MAX_REFS; i++) {
			c->refid[l][i] = (int16_t)(i < p->num_ref[l] && p->ref[l][i] ? p->ref[l][i]->id : -1);
			if (i < p->num_ref[l] && !p->ref[l][i])
				c->error = RECON_ERR_REF;
		}
	/* temporal direct (8.4.1.2.3): DistScaleFactor per refIdxL0, once per picture */
	for (i = 0; i < RECON_MAX_REFS; i++) {
		const recon_pic *pic0 = i < p->num_ref[0] ? p->ref[0][i] : 0, *col = p->num_ref[1] ? p->ref[1][0] : 0;

		c->tdsf[i] = TDSF_COPY;
		if (pic0 && col && !pic0->long_term && col->poc != pic0->poc) {
			int tb = rk_clip3(-128, 127, p->cur_poc - pic0->poc), td = rk_clip3(-128, 127, col->poc - pic0->poc);
			int tx = (16384 + rk_abs(td / 2)) / td;

			c->tdsf[i] = (int16_t)rk_clip3(-1024, 1023, (tb * tx + 32) >> 6);
		}
	}
	if (p->wp_mode == 2)
		for (i = 0; i < p->num_ref[0]; i++)
			for (j = 0; j < p->num_ref[1]; j++) {
				const recon_pic *r0 = p->ref[0][i], *r1 = p->ref[1][j];
				int w0 = 32;

				if (r0 && r1 && !r0->long_term && !r1->long_term && r1->poc != r0->poc) {
					int tb = rk_clip3(-128, 127, p->cur_poc - r0->poc), td = rk_clip3(-128, 127, r1->poc - r0->poc);
					int tx = (16384 + rk_abs(td / 2)) / td;
					int dsf = rk_clip3(-1024, 1023, (tb * tx + 32) >> 6);

					if ((dsf >> 2) >= -64 && (dsf >> 2) <= 128)
						w0 = 64 - (dsf >> 2);
				}
				c->iw0[i][j] = (int8_t)w0;
			}
}

/* ---- the plain build: pictures in memory --------------------------------------------------------------- */

#ifndef RECON_CUSTOM_IO

static void io_load_neighbours(rctx *c)
{
	recon_pic *o = c->out;
	int x, y, px = c->mb_x * 16, py = c->mb_y * 16;

	memset(c->ly, 0, sizeof(c->ly));
	memset(c->lu, 0, sizeof(c->lu));
	memset(c->lv, 0, sizeof(c->lv));
	if (c->availT) {
		for (x = 0; x < 16; x++)
			LY(c, x, -1) = o->y[(py - 1) * o->stride_y + px + x];
		for (x = 0; x < 8; x++) {
			LC(c->lu, x, -1) = o->u[(py / 2 - 1) * o->stride_c + px / 2 + x];
			LC(c->lv, x, -1) = o->v[(py / 2 - 1) * o->stride_c + px / 2 + x];
		}
		for (x = 16; x < 24; x++)
			LY(c, x, -1) = c->availTR ? o->y[(py - 1) * o->stride_y + px + x] : LY(c, 15, -1);
	}
	if (c->availL) {
		for (y = 0; y < 16; y++)
			LY(c, -1, y) = o->y[(py + y) * o->stride_y + px - 1];
		for (y = 0; y < 8; y++) {
			LC(c->lu, -1, y) = o->u[(py / 2 + y) * o->stride_c + px / 2 - 1];
			LC(c->lv, -1, y) = o->v[(py / 2 + y) * o->stride_c + px / 2 - 1];
		}
	}
	if (c->availTL) {
		LY(c, -1, -1) = o->y[(py - 1) * o->stride_y + px - 1];
		LC(c->lu, -1, -1) = o->u[(py / 2 - 1) * o->stride_c + px / 2 - 1];
		LC(c->lv, -1, -1) = o->v[(py / 2 - 1) * o->stride_c + px / 2 - 1];
	}
}

static void io_store_mb(rctx *c)
{
	recon_pic *o = c->out;
	int y, px = c->mb_x * 16, py = c->mb_y * 16;

	for (y = 0; y < 16; y++)
		memcpy(o->y + (py + y) * o->stride_y + px, &LY(c, 0, y), 16);
	for (y = 0; y < 8; y++) {
		memcpy(o->u + (py / 2 + y) * o->stride_c + px / 2, &LC(c->lu, 0, y), 8);
		memcpy(o->v + (py / 2 + y) * o->stride_c + px / 2, &LC(c->lv, 0, y), 8);
	}
}

static void io_fetch_issue(rctx *c, mbwork *w)
{
	(void)c;
	(void)w;
}

/* the regions, copied with the picture's edges repeated (8.4.2.2.1: samples outside are clamped) */
static void io_fetch_wait(rctx *c, mbwork *w)
{
	static uint8_t buf[MAX_FETCH][24 * 24];
	int k;

	for (k = 0; k < w->nfetch; k++) {
		fetch *f = &w->fetches[k];
		const recon_pic *r = c->p->ref[f->list][f->ref];
		const uint8_t *pl = f->comp == 0 ? r->y : f->comp == 1 ? r->u : r->v;
		int st = f->comp ? r->stride_c : r->stride_y, pw = f->comp ? c->W / 2 : c->W, ph = f->comp ? c->H / 2 : c->H;
		int x, y;

		for (y = 0; y < f->h; y++)
			for (x = 0; x < f->w; x++)
				buf[k][y * 24 + x] = pl[rk_clip3(0, ph - 1, f->y0 + y) * st + rk_clip3(0, pw - 1, f->x0 + x)];
		f->data = buf[k];
		f->stride = 24;
	}
}

static void io_mb_done(rctx *c)
{
	(void)c;
}

int recon_picture(const recon_params *p, const int16_t *rec, size_t nvalues, recon_pic *out, recon_dbk *dbk,
                  int deblock, uint64_t *times)
{
	static rctx ctx;
	static mbwork work;
	rctx *c = &ctx;
	size_t at = 0;
	int total = p->mb_w * p->mb_h, i;
	uint64_t dummy[RT_PARTS];

	memset(c, 0, offsetof(rctx, ly));
	c->p = p;
	c->out = out;
	c->dbk = dbk;
	c->times = times ? times : dummy;
	c->W = p->mb_w * 16;
	c->H = p->mb_h * 16;
	for (c->ring_n = 1; c->ring_n < p->mb_w + 2; c->ring_n <<= 1)
		;
	c->ring = calloc((size_t)c->ring_n, sizeof(mbinfo));
	if (!c->ring)
		return RECON_ERR_RECORD;
	picture_setup(c);
	for (i = 0; i < total && !c->error; i++) {
		if (at >= nvalues) {
			c->error = RECON_ERR_RECORD;
			break;
		}
		set_position(c, i);
		work.rec = rec + at;
		{
			TSTART();
			stage_a(c, &work);
			TSTOP(RT_MV);
		}
		if (c->error)
			break;
		stage_b(c, &work);
		at += (size_t)(uint16_t)rec[at + MBH_LEN];
	}
	if (!c->error && deblock) {
		TSTART();
		for (i = 0; i < total; i++) {
			int mx = i % p->mb_w, my = i / p->mb_w;

			deblock_mb(p, &dbk[i], out->y + my * 16 * out->stride_y + mx * 16, out->stride_y,
			           out->u + my * 8 * out->stride_c + mx * 8, out->v + my * 8 * out->stride_c + mx * 8, out->stride_c);
		}
		TSTOP(RT_DEBLOCK);
	}
	free(c->ring);
	return c->error;
}

void recon_extend_borders(recon_pic *pic, int width, int height)
{
	int comp;

	for (comp = 0; comp < 3; comp++) {
		uint8_t *pl = comp == 0 ? pic->y : comp == 1 ? pic->u : pic->v;
		int st = comp ? pic->stride_c : pic->stride_y, w = comp ? width / 2 : width, hgt = comp ? height / 2 : height;
		int b = comp ? RECON_BORDER / 2 : RECON_BORDER, y;

		for (y = 0; y < hgt; y++) {
			memset(pl + y * st - b, pl[y * st], (size_t)b);
			memset(pl + y * st + w, pl[y * st + w - 1], (size_t)b);
		}
		for (y = 1; y <= b; y++) {
			memcpy(pl - y * st - b, pl - b, (size_t)(w + 2 * b));
			memcpy(pl + (hgt - 1 + y) * st - b, pl + (hgt - 1) * st - b, (size_t)(w + 2 * b));
		}
	}
}

#endif /* !RECON_CUSTOM_IO */
