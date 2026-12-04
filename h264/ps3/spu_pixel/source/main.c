/* TEE Decoder, pixel SPE: the H.264 reconstruction of one picture per job (common/recon.c with the SIMD
   kernels of TEE Pixel SPU Test 1.4), for several SPEs that decode different pictures at the same time.

   Per job (a picture), macroblock row by macroblock row:
     pass 1   the row's macroblocks in order: stage A of MB n+1 (record, motion vectors, DMA list for its
              reference blocks) before stage B of MB n (motion compensation, residual, intra, store,
              strengths). Records come from the CABAC stage's ring in main memory; pixels leave in groups
              of 8 macroblocks by DMA list.
     row end  the row's deblocking at once (in place in main memory, in chunks of DB_CHUNK macroblocks
              with one / two macroblocks of overlap on the left), for a reference picture the left and
              right borders of the lines that just became final (and the top / bottom border), then the
              picture's progress word: luma lines [0, P) are final (pixel_job.h).
   Before a reference block is fetched, the SPE waits until that reference picture's progress covers every
   line the block needs (6-tap margin included, clamped into the border like the fetch itself); a B
   picture waits the same way for the colocated motion field of RefPicList1[0] row by row. The waiting is
   timed apart (RT_REFWAIT) and left out of the other parts.

   Protocol as TEE CABAC SPU Test: a job address in the inbound mailbox, the answer as a thrown event,
   0 ends the program. */
#include <spu_intrinsics.h>
#include <spu_mfcio.h>
#include <sys/spu_event.h>
#include <sys/spu_thread.h>

#include <string.h>

#include "cabac_slice.h"
#include "pixel_job.h"
#include "recon.h"

#define TAG_JOB     0
#define TAG_REC     1               /* +0..3 */
#define TAG_FETCH   5               /* +0..1 */
#define TAG_OUT     7               /* +0..1 */
#define TAG_CD      9               /* +0..1: motion field out */
#define TAG_CIN     11              /* +0..1: colocated motion field in */
#define TAG_BORDER  13
#define TAG_PROG    15
#define TAG_DBG     16              /* +0..1: a deblocking buffer's gets */
#define TAG_DBP     18              /* +0..1: its puts */

#define RECON_CUSTOM_IO 1
#define RECON_TIMER()          spu_read_decrementer()
#define RECON_ELAPSED(t0, t1)  ((uint32_t)((uint32_t)(t0) - (uint32_t)(t1)))
#define RECON_TIME_T           uint32_t        /* per picture far below 2^32 ticks: 32-bit sums are cheaper */
#define RECON_TICK_T           uint32_t

static uint32_t waited;             /* decrementer ticks spent waiting for other SPEs (RECON_WAITED) */
#define RECON_WAITED()         waited

struct rctx;
static const recon_col *col_in_mb(struct rctx *c);
static recon_col *col_out_mb(struct rctx *c);
static recon_dbk dbk_row[CABAC_MAX_MB_W] __attribute__((aligned(16)));     /* the current row's strengths */
#ifdef __SPU__
#define RECON_IO_FETCH_PART 1
#define RECON_FETCH_PART(c, w, f, list, ref, lx, ly, mx, my, pw, ph) io_fetch_part(c, w, f, list, ref, lx, ly, mx, my, pw, ph)
#endif
#define RECON_COL(c)      col_in_mb(c)
#define RECON_COL_OUT(c)  col_out_mb(c)
#define RECON_DBK_OUT(c)  (&dbk_row[(c)->mb_x])

#include "recon_kernels.h"
#ifdef __SPU__
/* the SIMD kernels of TEE Pixel SPU Test 1.4 (each gives the bytes of its C reference in recon_kernels.h) */
#include "simd.h"
#include "simd_idct.h"
#define RK_MC_LUMA     simd_mc_luma
#define RK_MC_CHROMA   simd_mc_chroma
#define RK_PRED_COPY   simd_pred_copy
#define RK_PRED_AVG    simd_pred_avg
#define RK_PRED_BI     simd_pred_bi
#define RK_PRED_UNI    simd_pred_uni
#define RK_RESID4      simd_resid4
#define RK_RESID8      simd_resid8
#define RK_IDCT4_ADD   rk_idct4_add
#define RK_IDCT8_ADD   rk_idct8_add
#define RK_EDGE_LUMA   rk_edge_luma
#define RK_EDGE_CHROMA rk_edge_chroma
static void simd_intra4x4(struct rctx *c, int bx, int by, int mode, int topright);
static void simd_intra8x8(struct rctx *c, int bx, int by, int mode, int topright);
static void simd_intra16x16(struct rctx *c, int mode);
static void simd_intra_chroma(struct rctx *c, uint8_t buf[9][32], int mode);
static void simd_compute_bs(struct rctx *c, recon_dbk *d);
static void simd_store_col(struct rctx *c, recon_col *dst);
#define RK_INTRA4      simd_intra4x4
#define RK_INTRA8      simd_intra8x8
#define RK_INTRA16     simd_intra16x16
#define RK_INTRA_CHROMA simd_intra_chroma
#define RECON_BS_HOOK(c, col, dbk)  \
	do {                            \
		simd_store_col(c, col);     \
		simd_compute_bs(c, dbk);    \
	} while (0)
#endif

#include "recon.c"

#ifdef __SPU__
#include "simd_deblock.h"
#include "simd_bs.h"
#include "simd_intra.h"
#define DEBLOCK_MB simd_deblock_mb
#else
#define DEBLOCK_MB deblock_mb               /* the Mac simulation: the plain C kernels */
#define simd_idct_init()
#endif

static pix_job job __attribute__((aligned(128)));
static pix_result result __attribute__((aligned(128)));
static recon_params prm;
static recon_pic refpics[2][PIX_MAX_REFS];
static rctx ctx;
static mbwork work[2];
static mbinfo ring[128] __attribute__((aligned(16)));      /* ring_n 128: mb_w up to 126 */
static RECON_TIME_T times[RT_PARTS];
static uint32_t refprog[2][PIX_MAX_REFS];                   /* the references' progress as last read */
static uint32_t progline[4] __attribute__((aligned(16)));

#ifndef SPU_SPIN
#define SPU_SPIN() do { uint32_t s_ = spu_read_decrementer(); while (s_ - spu_read_decrementer() < 80) ; } while (0)  /* ~1 us */
#endif

static void wait_tags(uint32_t mask)
{
	mfc_write_tag_mask(mask);
	spu_mfcstat(MFC_TAG_UPDATE_ALL);
}

/* ---- the buffers ------------------------------------------------------------------------------------------ */

#define RCHUNK      4096
#define RSLOTS      4
#define FSET_DATA   14336
#define FSET_ELEMS  512
#define LINE_PAD    32
#define DB_CHUNK    24                              /* macroblocks per deblocking chunk */
#define DB_LY       ((DB_CHUNK + 1) * 16)           /* a luma line of a chunk: one macroblock of overlap on the left */
#define DB_LC       ((DB_CHUNK + 2) * 8)            /* a chroma line: two (the quadword before the chunk) */

typedef struct {
	uint8_t y[16][128];
	uint8_t u[8][64];
	uint8_t v[8][64];
} outgroup;                         /* 8 macroblocks of pixels: 3 KB */

static struct {
	uint8_t rring[RSLOTS * RCHUNK];
	uint8_t fdata[2][FSET_DATA];
	mfc_list_element_t flist[2][FSET_ELEMS];
	outgroup og[2];
	mfc_list_element_t olist[2][32];
	uint8_t lineY[2][LINE_PAD + 2048 + LINE_PAD];
	uint8_t lineU[2][LINE_PAD + 1024 + LINE_PAD];
	uint8_t lineV[2][LINE_PAD + 1024 + LINE_PAD];
} p1 __attribute__((aligned(128)));

/* row end: two deblocking chunks (one filtered while the next comes in and the last goes out), or the
   border's edge quadwords / its replicated row */
typedef struct {
	uint8_t y[20 * DB_LY];
	uint8_t u[10 * DB_LC + 16];             /* + 16: the chroma filter reads (and writes back unchanged) the */
	uint8_t v[10 * DB_LC + 16];             /* quadword after its 8 columns, past the last line too */
	mfc_list_element_t ly[20], lu[10], lv[10];
} dbbuf;

static union {
	dbbuf db[2];
	uint8_t edge[64][64];
	uint8_t row[2048 + 2 * 64];
} rb __attribute__((aligned(128)));

static int16_t recbuf[2][512] __attribute__((aligned(128)));
#ifndef __SPU__
static uint8_t leftY[16], leftU[8], leftV[8];
#endif
static recon_col colgrp[2][8][4] __attribute__((aligned(128)));
static recon_col colin[2][8][4] __attribute__((aligned(128)));
static int cin_group[2];
static uint32_t fetch_bytes, fetch_rows;

/* ---- waiting for other SPEs: the references' progress -------------------------------------------------- */

/* until reference (list, idx) has its luma lines [0, need) final; the time goes to RT_REFWAIT */
static void wait_ref(int list, int idx, uint32_t need)
{
	uint32_t ea = job.ref[list][idx].prog, t0, v;

	if (refprog[list][idx] >= need)
		return;
	if (!ea) {                          /* a picture that was complete before this job started */
		refprog[list][idx] = PIX_PROG_DONE;
		return;
	}
	t0 = spu_read_decrementer();
	for (;;) {
		mfc_get(progline, ea, 16, TAG_PROG, 0, 0);
		wait_tags(1u << TAG_PROG);
		v = progline[0];
		if (v >= need)
			break;
		result.ref_polls++;
		SPU_SPIN();
	}
	refprog[list][idx] = v;
	t0 -= spu_read_decrementer();
	times[RT_REFWAIT] += t0;
	waited += t0;
}

/* the progress a macroblock row of a reference must have before its colocated motion field is read */
static inline uint32_t row_need(int row)
{
	return (uint32_t)(16 * row + PIX_PROG_ROW0);
}

/* ---- records: a ring of 4 KB chunks, read in order, from the CABAC stage's ring in main memory ---------- */

static uint32_t rec_size, rec_next_chunk, rec_ready;    /* chunks below rec_ready have landed */

static void rec_fetch(uint32_t ch)
{
	uint32_t off = ch * RCHUNK, n, p, first;
	uint8_t *ls = p1.rring + (ch % RSLOTS) * RCHUNK;

	if (off >= rec_size)
		return;
	n = rec_size - off;
	if (n > RCHUNK)
		n = RCHUNK;
	p = (job.rec_off + off) & (job.rec_ring - 1);
	first = job.rec_ring - p;
	if (first >= n) {
		mfc_get(ls, job.rec_ea + p, n, TAG_REC + ch % RSLOTS, 0, 0);
	} else {                            /* the chunk wraps around the ring's end */
		mfc_get(ls, job.rec_ea + p, first, TAG_REC + ch % RSLOTS, 0, 0);
		mfc_get(ls + first, job.rec_ea, n - first, TAG_REC + ch % RSLOTS, 0, 0);
	}
}

static void rec_start(void)
{
	uint32_t ch;

	rec_size = job.rec_bytes;
	for (ch = 0; ch < RSLOTS; ch++)
		rec_fetch(ch);
	rec_next_chunk = RSLOTS;
	rec_ready = 0;
}

/* bytes [pos, pos + n) of the stream into dst (all 16-byte multiples, dst quadword aligned): quadword copies,
   and a chunk's DMA tag is waited for once, when the chunk is first used (chunks are used in order) */
static void rec_copy(void *dst, uint32_t pos, uint32_t n)
{
	vec_uchar16 *d = dst;

	while (n) {
		uint32_t ch = pos / RCHUNK, in = pos % RCHUNK, take = RCHUNK - in, k;
		const vec_uchar16 *s = (const vec_uchar16 *)(const void *)(p1.rring + (ch % RSLOTS) * RCHUNK + in);

		if (take > n)
			take = n;
		if (ch >= rec_ready) {
			wait_tags(1u << (TAG_REC + ch % RSLOTS));
			rec_ready = ch + 1;
		}
		_Pragma("GCC unroll 4")
		for (k = 0; k < take / 16; k++)
			d[k] = s[k];
		d += take / 16;
		pos += take;
		n -= take;
		if (pos % RCHUNK == 0) {            /* chunk ch is done: its slot takes chunk ch + RSLOTS */
			while (rec_next_chunk <= ch + RSLOTS) {
				rec_fetch(rec_next_chunk);
				rec_next_chunk++;
			}
		}
	}
}

static uint32_t rec_pos;

static int rec_load(int16_t *dst)
{
	uint32_t len;

	if (rec_pos + MBH_SIZE * 2 > rec_size)
		return -1;
	rec_copy(dst, rec_pos, MBH_SIZE * 2);
	len = (uint16_t)dst[MBH_LEN] * 2u;
	if (len < MBH_SIZE * 2 || len > sizeof(recbuf[0]) || (len & 15) || rec_pos + len > rec_size)
		return -1;
	if (len > MBH_SIZE * 2)
		rec_copy(dst + MBH_SIZE, rec_pos + MBH_SIZE * 2, len - MBH_SIZE * 2);
	rec_pos += len;
	return 0;
}

/* ---- the colocated motion field (B pictures), in groups of 8 macroblocks --------------------------- */

static void cin_issue(int g)
{
	wait_tags(1u << (TAG_CIN + (g & 1)));   /* an unused prefetch may still be landing in this buffer */
	mfc_get(colin[g & 1], job.col_in + (uint32_t)g * 8 * 4 * sizeof(recon_col), sizeof(colin[0]), TAG_CIN + (g & 1), 0, 0);
	cin_group[g & 1] = g;
}

/* groups never span rows (mb_w is a multiple of 8): a group is read only once RefPicList1[0] has finished
   its row; the next group is prefetched only when that is already known */
static const recon_col *col_in_mb(struct rctx *c)
{
	int g = c->addr >> 3, a1 = (g + 1) * 8, r1;
	uint32_t t0;

	if (cin_group[g & 1] != g) {
		wait_ref(1, 0, row_need(c->mb_y));
		cin_issue(g);
		times[RT_N_COLWAIT]++;              /* fetched now, not ahead */
	}
	t0 = spu_read_decrementer();
	wait_tags(1u << (TAG_CIN + (g & 1)));
	t0 -= spu_read_decrementer();
	times[RT_COLWAIT] += t0;
	r1 = c->mb_y + (a1 >= (c->mb_y + 1) * job.mb_w);
	if (a1 < job.mb_w * job.mb_h && cin_group[(g + 1) & 1] != g + 1 && refprog[1][0] >= row_need(r1))
		cin_issue(g + 1);
	return colin[g & 1][c->addr & 7];
}

static recon_col *col_out_mb(struct rctx *c)
{
	int g = c->addr / 8;

	if (c->addr % 8 == 0)
		wait_tags(1u << (TAG_CD + (g & 1)));
	return colgrp[g & 1][c->addr % 8];
}

/* ---- reference blocks: one DMA list per macroblock -------------------------------------------------- */

/* the luma lines [0, need) of the reference a fetch of rows y0 .. y0 + fh - 1 (luma) and cy0 .. cy0 + chh - 1
   (chroma) needs: chroma line c is final once 2 c + 1 < P; at least 1 (the top border comes with row 0) */
static inline uint32_t fetch_need(int y0, int fh, int cy0, int chh)
{
	int a = y0 + fh, b = 2 * (cy0 + chh) - 1, n = a > b ? a : b;

	return (uint32_t)(n > 1 ? n : 1);
}

#ifdef __SPU__
/* one reference region into the macroblock's DMA list (add_part calls it): the origin clamped into the
   bordered picture, whole quadwords per row, the list elements two at a time */
/* 16 x 16 -> 32 bit products as one mpy / mpyu (for int operands GCC emits the five-instruction 32-bit product) */
static inline int mul16s(int a, int b)
{
	return spu_extract(spu_mulo((vec_short8)spu_promote(a, 0), (vec_short8)spu_promote(b, 0)), 0);
}

static inline unsigned mul16u(unsigned a, unsigned b)
{
	return spu_extract(spu_mulo((vec_ushort8)spu_promote(a, 0), (vec_ushort8)spu_promote(b, 0)), 0);
}

/* rows of one region as list elements (size, ea) from element n on; returns the new n. The elements are
   word pairs, two per quadword: an odd n takes one element alone first, then pairs follow; an odd count
   writes one spare element, which the next region overwrites (or nobody transfers). */
static inline int emit_rows(uint32_t *L, int n, uint32_t size, uint32_t ea, uint32_t stride, int rows)
{
	if (n & 1) {
		L[2 * n] = size;
		L[2 * n + 1] = ea;
		ea += stride;
		n++;
		rows--;
	}
	{
		vec_uint4 v = { size, ea, size, ea + stride }, step = { 0, 2 * stride, 0, 2 * stride };

		_Pragma("GCC unroll 4")
		for (; rows > 0; rows -= 2, n += 2) {
			*(vec_uint4 *)(void *)&L[2 * n] = v;
			v = spu_add(v, step);
		}
		n += rows;                      /* rows is 0 or -1 here */
	}
	return n;
}

/* the three regions of one part and list into the macroblock's DMA list: luma from 2 left of / above the
   block, (4 pw + 5) x (4 ph + 5); Cb and Cr (2 pw + 1) x (2 ph + 1), the same place in both planes. Each is
   clamped into the picture's border and fetched as whole quadwords per row - once the reference has those
   rows. Positions, strides and sizes fit 16 bits (strides 2048 / 1024 at 1080p), so every multiply is one
   mpy instead of the SPU's five-instruction 32-bit product. */
static void io_fetch_part(rctx *c, mbwork *w, fetch *f, int list, int ref, int lx, int ly, int mx, int my, int pw, int ph)
{
	const int set = w == &work[0] ? 0 : 1;
	const recon_pic *r = c->p->ref[list][ref];
	const int fw = pw * 4 + 5, fh = ph * 4 + 5, cw = pw * 2 + 1, chh = ph * 2 + 1;
	/* clamped with selects (rk_clip3's branches mispredict) */
	const int x0 = rmin(rmax(lx + (mx >> 2) - 2, -RECON_BORDER), c->W + RECON_BORDER - fw);
	const int y0 = rmin(rmax(ly + (my >> 2) - 2, -RECON_BORDER), c->H + RECON_BORDER - fh);
	const int cx0 = rmin(rmax((lx >> 1) + (mx >> 3), -RECON_BORDER / 2), c->W / 2 + RECON_BORDER / 2 - cw);
	const int cy0 = rmin(rmax((ly >> 1) + (my >> 3), -RECON_BORDER / 2), c->H / 2 + RECON_BORDER / 2 - chh);
	const uint32_t need = fetch_need(y0, fh, cy0, chh);
	const int sy = r->stride_y, sc = r->stride_c;
	const uint32_t size = ((uint32_t)(x0 & 15) + (uint32_t)fw + 15) & ~15u;
	const uint32_t csize = ((uint32_t)(cx0 & 15) + (uint32_t)cw + 15) & ~15u;
	const uint32_t ybytes = mul16u(size, (unsigned)fh), cbytes = mul16u(csize, (unsigned)chh);
	const uint32_t ea = (uint32_t)(uintptr_t)r->y + (uint32_t)mul16s(y0, sy) + (uint32_t)(x0 & ~15);
	const uint32_t coff = (uint32_t)mul16s(cy0, sc) + (uint32_t)(cx0 & ~15);
	uint32_t *L = (uint32_t *)(void *)p1.flist[set];
	uint8_t *d = p1.fdata[set] + w->io_used;
	int n = w->io_n;

	if ((uint32_t)w->io_used + ybytes + 2 * cbytes > FSET_DATA || n + fh + 2 * chh + 3 > FSET_ELEMS) {
		c->error = 4;                   /* more than a fetch set holds */
		return;
	}
	if (refprog[list][ref] < need)                  /* the call only when the reference may still be behind */
		wait_ref(list, ref, need);
	f[0].data = d + (x0 & 15);
	f[0].stride = (int)size;
	f[1].data = d + ybytes + (cx0 & 15);
	f[1].stride = (int)csize;
	f[2].data = d + ybytes + cbytes + (cx0 & 15);
	f[2].stride = (int)csize;
	w->io_used += (int)(ybytes + 2 * cbytes);
	n = emit_rows(L, n, size, ea, (uint32_t)sy, fh);
	n = emit_rows(L, n, csize, (uint32_t)(uintptr_t)r->u + coff, (uint32_t)sc, chh);
	n = emit_rows(L, n, csize, (uint32_t)(uintptr_t)r->v + coff, (uint32_t)sc, chh);
	w->io_n = n;
}

static void io_fetch_issue(rctx *c, mbwork *w)
{
	int set = w == &work[0] ? 0 : 1;

	(void)c;
	if (w->io_n)
		mfc_getl(p1.fdata[set], 0, p1.flist[set], (uint32_t)w->io_n * sizeof(mfc_list_element_t), TAG_FETCH + set, 0, 0);
	fetch_bytes += (uint32_t)w->io_used;
	fetch_rows += (uint32_t)w->io_n;
}
#else
/* the Mac simulation: the fetches of a macroblock as plain list elements, after the same progress waits */
static void io_fetch_issue(rctx *c, mbwork *w)
{
	int set = w == &work[0] ? 0 : 1, k, n = 0;
	uint32_t used = 0;
	const int W = c->W, H = c->H;

	for (k = 0; k < w->nfetch; k += 3) {     /* luma, Cb, Cr of one part and list: one wait */
		fetch *f = &w->fetches[k];
		int y0 = rk_clip3(-RECON_BORDER, H + RECON_BORDER - f[0].h, f[0].y0);
		int cy0 = rk_clip3(-RECON_BORDER / 2, H / 2 + RECON_BORDER / 2 - f[1].h, f[1].y0);

		wait_ref(f[0].list, f[0].ref, fetch_need(y0, f[0].h, cy0, f[1].h));
	}
	for (k = 0; k < w->nfetch; k++) {
		fetch *f = &w->fetches[k];
		const recon_pic *r = c->p->ref[f->list][f->ref];
		int cw = f->comp ? W / 2 : W, ch = f->comp ? H / 2 : H, bd = f->comp ? RECON_BORDER / 2 : RECON_BORDER;
		int x0 = rk_clip3(-bd, cw + bd - f->w, f->x0), y0 = rk_clip3(-bd, ch + bd - f->h, f->y0);
		uint32_t base = (uint32_t)(uintptr_t)(f->comp == 0 ? r->y : f->comp == 1 ? r->u : r->v);
		uint32_t stride = f->comp ? (uint32_t)r->stride_c : (uint32_t)r->stride_y;
		uint32_t size = (((uint32_t)x0 & 15) + f->w + 15) & ~15u, ea = base + (uint32_t)y0 * stride + (uint32_t)(x0 & ~15);
		int rows = f->h;

		if (used + size * f->h > FSET_DATA || n + f->h + 1 > FSET_ELEMS) {
			c->error = 4;               /* more than a fetch set holds */
			return;
		}
		f->data = p1.fdata[set] + used + (x0 & 15);
		f->stride = (int)size;
		used += size * f->h;
		for (; rows > 0; rows--, n++, ea += stride) {
			mfc_list_element_t *e = &p1.flist[set][n];

			e->notify = 0;
			e->reserved = 0;
			e->size = size;
			e->eal = ea;
		}
	}
	if (n)
		mfc_getl(p1.fdata[set], 0, p1.flist[set], n * sizeof(mfc_list_element_t), TAG_FETCH + set, 0, 0);
	fetch_bytes += used;
	fetch_rows += (uint32_t)n;
}
#endif

static void io_fetch_wait(rctx *c, mbwork *w)
{
	(void)c;
	wait_tags(1u << (TAG_FETCH + (w == &work[0] ? 0 : 1)));
}

/* ---- neighbours and output ---------------------------------------------------------------------------- */

#ifdef __SPU__
/* the macroblock buffers by quadwords: luma rows are 3 quadwords (x -16..-1, 0..15, 16..31), chroma rows 2
   (x -16..-1, 0..7 + spare); the previous macroblock's rows stay for the left neighbours */
static vec_uchar16 prevY[16], prevU[8], prevV[8];

/* the quadword holding p[0..7] with them at bytes 0..7 (p any 8-byte aligned address) */
static inline vec_uchar16 load8(const uint8_t *p)
{
	return spu_rlqwbyte(*(const vec_uchar16 *)((uintptr_t)p & ~(uintptr_t)15), (int)((uintptr_t)p & 15));
}

/* the quadword with p[-1] at byte 15 */
static inline vec_uchar16 load_before(const uint8_t *p)
{
	return spu_rlqwbyte(*(const vec_uchar16 *)((uintptr_t)(p - 1) & ~(uintptr_t)15), (int)(((uintptr_t)(p - 1) & 15) + 1));
}

/* store bytes 0..7 of v at the 8-byte aligned p */
static inline void store8(uint8_t *p, vec_uchar16 v)
{
	static const vec_uchar16 lo8 = { 255, 255, 255, 255, 255, 255, 255, 255, 0, 0, 0, 0, 0, 0, 0, 0 };
	vec_uchar16 *q = (vec_uchar16 *)((uintptr_t)p & ~(uintptr_t)15);
	int o = (int)((uintptr_t)p & 15);

	*q = spu_sel(*q, spu_rlqwbyte(v, 16 - o), spu_rlqwbyte(lo8, 16 - o));
}

static void io_load_neighbours(rctx *c)
{
	int px = c->mb_x * 16, y;
	const uint8_t *py = p1.lineY[(c->mb_y + 1) & 1] + LINE_PAD, *pu = p1.lineU[(c->mb_y + 1) & 1] + LINE_PAD;
	const uint8_t *pv = p1.lineV[(c->mb_y + 1) & 1] + LINE_PAD;
	vec_uchar16 *ly = (vec_uchar16 *)(void *)c->ly, *lu = (vec_uchar16 *)(void *)c->lu, *lv = (vec_uchar16 *)(void *)c->lv;
	const vec_uchar16 zero = spu_splats((unsigned char)0);

	ly[0] = c->availTL ? *(const vec_uchar16 *)(py + px - 16) : zero;     /* byte 15: x -1 */
	lu[0] = c->availTL ? load_before(pu + px / 2) : zero;
	lv[0] = c->availTL ? load_before(pv + px / 2) : zero;
	if (c->availT) {
		vec_uchar16 top = *(const vec_uchar16 *)(py + px);

		ly[1] = top;
		ly[2] = c->availTR ? *(const vec_uchar16 *)(py + px + 16) : spu_splats(spu_extract(top, 15));
		lu[1] = load8(pu + px / 2);
		lv[1] = load8(pv + px / 2);
	} else {
		ly[1] = ly[2] = lu[1] = lv[1] = zero;
	}
	{
		const vec_uchar16 lm = (vec_uchar16)spu_splats(c->availL ? -1 : 0);     /* the left column, or zeros */

		_Pragma("GCC unroll 16")
		for (y = 0; y < 16; y++)
			ly[3 * (y + 1)] = spu_and(prevY[y], lm);
		_Pragma("GCC unroll 8")
		for (y = 0; y < 8; y++) {
			lu[2 * (y + 1)] = spu_and(prevU[y], lm);
			lv[2 * (y + 1)] = spu_and(prevV[y], lm);
		}
	}
}

static void io_store_mb(rctx *c)
{
	int g = c->addr / 8, slot = c->addr % 8, y, px = c->mb_x * 16;
	outgroup *o = &p1.og[g & 1];
	const vec_uchar16 *ly = (const vec_uchar16 *)(const void *)c->ly, *lu = (const vec_uchar16 *)(const void *)c->lu;
	const vec_uchar16 *lv = (const vec_uchar16 *)(const void *)c->lv;

	if (slot == 0)
		wait_tags(1u << (TAG_OUT + (g & 1)));
	_Pragma("GCC unroll 16")
	for (y = 0; y < 16; y++) {
		vec_uchar16 v = ly[3 * (y + 1) + 1];

		*(vec_uchar16 *)&o->y[y][slot * 16] = v;
		prevY[y] = v;                   /* byte 15: the next macroblock's left neighbour */
	}
	_Pragma("GCC unroll 8")
	for (y = 0; y < 8; y++) {
		vec_uchar16 u = lu[2 * (y + 1) + 1], v = lv[2 * (y + 1) + 1];

		store8(&o->u[y][slot * 8], u);
		store8(&o->v[y][slot * 8], v);
		prevU[y] = spu_rlqwbyte(u, 8);  /* x 7 to byte 15 */
		prevV[y] = spu_rlqwbyte(v, 8);
	}
	*(vec_uchar16 *)(p1.lineY[c->mb_y & 1] + LINE_PAD + px) = ly[3 * 16 + 1];
	store8(p1.lineU[c->mb_y & 1] + LINE_PAD + px / 2, lu[2 * 8 + 1]);
	store8(p1.lineV[c->mb_y & 1] + LINE_PAD + px / 2, lv[2 * 8 + 1]);
	if (slot == 7) {                    /* the group out: 16 luma rows of 128 bytes, 8 + 8 chroma rows of 64 */
		mfc_list_element_t *l = p1.olist[g & 1];
		uint32_t x0 = (uint32_t)(c->mb_x - 7) * 16, yb = (uint32_t)c->mb_y * 16;

		for (y = 0; y < 16; y++) {
			l[y].notify = 0;
			l[y].reserved = 0;
			l[y].size = 128;
			l[y].eal = job.out_y + (yb + (uint32_t)y) * job.stride_y + x0;
		}
		for (y = 0; y < 8; y++) {
			l[16 + y].notify = l[24 + y].notify = 0;
			l[16 + y].reserved = l[24 + y].reserved = 0;
			l[16 + y].size = l[24 + y].size = 64;
			l[16 + y].eal = job.out_u + (yb / 2 + (uint32_t)y) * job.stride_c + x0 / 2;
			l[24 + y].eal = job.out_v + (yb / 2 + (uint32_t)y) * job.stride_c + x0 / 2;
		}
		mfc_putl(o, 0, l, 32 * sizeof(mfc_list_element_t), TAG_OUT + (g & 1), 0, 0);
	}
}
#else
static void io_load_neighbours(rctx *c)
{
	int px = c->mb_x * 16, x, y;
	const uint8_t *py = p1.lineY[(c->mb_y + 1) & 1] + LINE_PAD, *pu = p1.lineU[(c->mb_y + 1) & 1] + LINE_PAD;
	const uint8_t *pv = p1.lineV[(c->mb_y + 1) & 1] + LINE_PAD;

	memset(c->ly, 0, sizeof(c->ly));
	memset(c->lu, 0, sizeof(c->lu));
	memset(c->lv, 0, sizeof(c->lv));
	if (c->availT) {
		memcpy(&LY(c, 0, -1), py + px, 16);
		memcpy(&LC(c->lu, 0, -1), pu + px / 2, 8);
		memcpy(&LC(c->lv, 0, -1), pv + px / 2, 8);
		if (c->availTR)
			memcpy(&LY(c, 16, -1), py + px + 16, 8);
		else
			for (x = 16; x < 24; x++)
				LY(c, x, -1) = LY(c, 15, -1);
	}
	if (c->availL) {
		for (y = 0; y < 16; y++)
			LY(c, -1, y) = leftY[y];
		for (y = 0; y < 8; y++) {
			LC(c->lu, -1, y) = leftU[y];
			LC(c->lv, -1, y) = leftV[y];
		}
	}
	if (c->availTL) {
		LY(c, -1, -1) = py[px - 1];
		LC(c->lu, -1, -1) = pu[px / 2 - 1];
		LC(c->lv, -1, -1) = pv[px / 2 - 1];
	}
}

static void io_store_mb(rctx *c)
{
	int g = c->addr / 8, slot = c->addr % 8, y, px = c->mb_x * 16;
	outgroup *o = &p1.og[g & 1];
	uint8_t *ly = p1.lineY[c->mb_y & 1] + LINE_PAD, *lu = p1.lineU[c->mb_y & 1] + LINE_PAD;
	uint8_t *lv = p1.lineV[c->mb_y & 1] + LINE_PAD;

	if (slot == 0)
		wait_tags(1u << (TAG_OUT + (g & 1)));
	for (y = 0; y < 16; y++)
		memcpy(&o->y[y][slot * 16], &LY(c, 0, y), 16);
	for (y = 0; y < 8; y++) {
		memcpy(&o->u[y][slot * 8], &LC(c->lu, 0, y), 8);
		memcpy(&o->v[y][slot * 8], &LC(c->lv, 0, y), 8);
	}
	memcpy(ly + px, &LY(c, 0, 15), 16);
	memcpy(lu + px / 2, &LC(c->lu, 0, 7), 8);
	memcpy(lv + px / 2, &LC(c->lv, 0, 7), 8);
	for (y = 0; y < 16; y++)
		leftY[y] = LY(c, 15, y);
	for (y = 0; y < 8; y++) {
		leftU[y] = LC(c->lu, 7, y);
		leftV[y] = LC(c->lv, 7, y);
	}
	if (slot == 7) {                    /* the group out: 16 luma rows of 128 bytes, 8 + 8 chroma rows of 64 */
		mfc_list_element_t *l = p1.olist[g & 1];
		uint32_t x0 = (uint32_t)(c->mb_x - 7) * 16, yb = (uint32_t)c->mb_y * 16;

		for (y = 0; y < 16; y++) {
			l[y].notify = 0;
			l[y].reserved = 0;
			l[y].size = 128;
			l[y].eal = job.out_y + (yb + (uint32_t)y) * job.stride_y + x0;
		}
		for (y = 0; y < 8; y++) {
			l[16 + y].notify = l[24 + y].notify = 0;
			l[16 + y].reserved = l[24 + y].reserved = 0;
			l[16 + y].size = l[24 + y].size = 64;
			l[16 + y].eal = job.out_u + (yb / 2 + (uint32_t)y) * job.stride_c + x0 / 2;
			l[24 + y].eal = job.out_v + (yb / 2 + (uint32_t)y) * job.stride_c + x0 / 2;
		}
		mfc_putl(o, 0, l, 32 * sizeof(mfc_list_element_t), TAG_OUT + (g & 1), 0, 0);
	}
}
#endif

static void io_mb_done(rctx *c)
{
	int g = c->addr / 8;

	if (c->addr % 8 == 7) {
		uint32_t first = (uint32_t)(c->addr - 7);

		mfc_put(colgrp[g & 1], job.col_out + first * 4 * sizeof(recon_col), sizeof(colgrp[0]), TAG_CD + (g & 1), 0, 0);
	}
}

/* ---- row end: deblocking, borders, progress ---------------------------------------------------------- */

static void list_rows(mfc_list_element_t *l, uint32_t ea, uint32_t stride, int rows, uint32_t size)
{
	int r;

	for (r = 0; r < rows; r++) {
		l[r].notify = 0;
		l[r].reserved = 0;
		l[r].size = size;
		l[r].eal = ea + (uint32_t)r * stride;
	}
}

/* the gets of the deblocking chunk of row r at macroblock x0 (n macroblocks) into buffer b: the 4 luma / 2
   chroma lines above and the row's 16 / 8, one luma / two chroma macroblocks of overlap on the left */
static void db_get(int b, int r, int x0, int n)
{
	dbbuf *d = &rb.db[b];
	const int lo = r ? 4 : 0, clo = r ? 2 : 0, ny = 16 + lo, ncy = 8 + clo;
	const uint32_t y0 = (uint32_t)(16 * r - lo), cy0 = (uint32_t)(8 * r - clo);
	const uint32_t ys = (uint32_t)(n + 1) * 16, cs = (uint32_t)(n + 2) * 8;    /* the chunk's line strides */
	const uint32_t ex = (uint32_t)(x0 * 16 - 16), cx = (uint32_t)(x0 * 8 - 16);

	list_rows(d->ly, job.out_y + y0 * job.stride_y + ex, job.stride_y, ny, ys);
	list_rows(d->lu, job.out_u + cy0 * job.stride_c + cx, job.stride_c, ncy, cs);
	list_rows(d->lv, job.out_v + cy0 * job.stride_c + cx, job.stride_c, ncy, cs);
	mfc_getl(d->y, 0, d->ly, (uint32_t)ny * sizeof(mfc_list_element_t), TAG_DBG + b, 0, 0);
	mfc_getl(d->u, 0, d->lu, (uint32_t)ncy * sizeof(mfc_list_element_t), TAG_DBG + b, 0, 0);
	mfc_getl(d->v, 0, d->lv, (uint32_t)ncy * sizeof(mfc_list_element_t), TAG_DBG + b, 0, 0);
}

/* macroblock row r deblocked in place: chunks of DB_CHUNK macroblocks, each with the 4 luma / 2 chroma lines
   above (the top edge reads 4 and changes 3 / reads 2 and changes 1) and one luma / two chroma macroblocks on
   its left (the left edge changes 3 / 1 of their columns). Two buffers: while chunk k is filtered, chunk k + 1
   comes in and chunk k - 1 goes out. Chunk k + 1's overlap is taken from chunk k's buffer after the filter
   (what memory holds there may be older), and chunk k's put is only issued once chunk k - 1's has landed, so
   the overlap's final bytes are the ones written last. Nothing written here is published yet (the lines
   above are 16 r - 3 and later, the progress says 16 r - 3 at most). */
static void deblock_row(int r)
{
	rctx *c = &ctx;
	const int W = job.mb_w, lo = r ? 4 : 0, clo = r ? 2 : 0, ny = 16 + lo, ncy = 8 + clo, x_lo = lo ? 1 : 0, c_lo = clo ? 1 : 0;
	const int nchunks = (W + DB_CHUNK - 1) / DB_CHUNK;
	int ck, k, j, pn = 0;

	{
		TSTART();
		db_get(0, r, 0, W < DB_CHUNK ? W : DB_CHUNK);
		TSTOP(RT_ROWDMA);
	}
	for (ck = 0; ck < nchunks; ck++) {
		const int b = ck & 1, x0 = ck * DB_CHUNK, n = W - x0 < DB_CHUNK ? W - x0 : DB_CHUNK;
		const uint32_t ys = (uint32_t)(n + 1) * 16, cs = (uint32_t)(n + 2) * 8;
		dbbuf *d = &rb.db[b], *pd = &rb.db[b ^ 1];

		{
			TSTART();
			wait_tags(1u << (TAG_DBG + b));
			if (ck) {
				/* the overlap: the previous chunk's last luma macroblock / last two chroma macroblocks, filtered */
				const uint32_t pys = (uint32_t)(pn + 1) * 16, pcs = (uint32_t)(pn + 2) * 8;

				for (j = 0; j < ny; j++)
					*(vec_uchar16 *)(void *)(d->y + j * ys) = *(const vec_uchar16 *)(const void *)(pd->y + j * pys + pys - 16);
				for (j = 0; j < ncy; j++) {
					*(vec_uchar16 *)(void *)(d->u + j * cs) = *(const vec_uchar16 *)(const void *)(pd->u + j * pcs + pcs - 16);
					*(vec_uchar16 *)(void *)(d->v + j * cs) = *(const vec_uchar16 *)(const void *)(pd->v + j * pcs + pcs - 16);
				}
				wait_tags(1u << (TAG_DBP + (b ^ 1)));      /* the previous chunk is out: its buffer is free */
			}
			if (ck + 1 < nchunks)
				db_get(b ^ 1, r, x0 + DB_CHUNK, W - x0 - DB_CHUNK < DB_CHUNK ? W - x0 - DB_CHUNK : DB_CHUNK);
			TSTOP(RT_ROWDMA);
		}
		{
			TSTART();
			for (k = 0; k < n; k++)
				DEBLOCK_MB(&prm, &dbk_row[x0 + k], d->y + lo * ys + (k + 1) * 16, (int)ys, d->u + clo * cs + (k + 2) * 8,
				           d->v + clo * cs + (k + 2) * 8, (int)cs);
			TSTOP(RT_DEBLOCK);
		}
		{
			TSTART();
			mfc_putl(d->y + x_lo * ys, 0, d->ly + x_lo, (uint32_t)(ny - x_lo) * sizeof(mfc_list_element_t), TAG_DBP + b, 0, 0);
			mfc_putl(d->u + c_lo * cs, 0, d->lu + c_lo, (uint32_t)(ncy - c_lo) * sizeof(mfc_list_element_t), TAG_DBP + b, 0, 0);
			mfc_putl(d->v + c_lo * cs, 0, d->lv + c_lo, (uint32_t)(ncy - c_lo) * sizeof(mfc_list_element_t), TAG_DBP + b, 0, 0);
			TSTOP(RT_ROWDMA);
		}
		pn = n;
	}
	{
		TSTART();
		wait_tags(3u << TAG_DBP);                   /* everything is out before the borders and the progress */
		TSTOP(RT_ROWDMA);
	}
}

/* lines [ya, yb) of a plane: the left / right border (b = 64 luma, 32 chroma) filled with the line's first /
   last sample, 16 lines at a time */
static void border_lines(uint32_t base, uint32_t stride, int w, int b, int ya, int yb)
{
	uint8_t (*e)[64] = rb.edge;
	uint8_t (*el)[16] = (uint8_t (*)[16])(void *)rb.edge[0];      /* left edge quadwords, packed */
	uint8_t (*er)[16] = (uint8_t (*)[16])(void *)rb.edge[16];     /* right edge quadwords, packed */
	mfc_list_element_t *l = (mfc_list_element_t *)(void *)rb.edge[20];   /* 64 elements: rb.edge[20..27] */
	int y0, k;

	for (y0 = ya; y0 < yb; y0 += 16) {
		int n = yb - y0 < 16 ? yb - y0 : 16;

		for (k = 0; k < n; k++) {
			l[k].notify = l[16 + k].notify = 0;
			l[k].reserved = l[16 + k].reserved = 0;
			l[k].size = l[16 + k].size = 16;
			l[k].eal = base + (uint32_t)(y0 + k) * stride;
			l[16 + k].eal = base + (uint32_t)(y0 + k) * stride + (uint32_t)w - 16;
		}
		mfc_getl(el[0], 0, l, (uint32_t)n * sizeof(*l), TAG_BORDER, 0, 0);
		mfc_getl(er[0], 0, l + 16, (uint32_t)n * sizeof(*l), TAG_BORDER, 0, 0);
		wait_tags(1u << TAG_BORDER);
		for (k = 0; k < n; k++) {
			vec_uchar16 lv = spu_splats(el[k][0]), rv = spu_splats(er[k][15]);
			vec_uchar16 *dl = (vec_uchar16 *)(void *)e[32 + k], *dr = (vec_uchar16 *)(void *)e[48 + k];
			int q;

			for (q = 0; q < 4; q++) {
				dl[q] = lv;
				dr[q] = rv;
			}
		}
		if (b == 64) {
			for (k = 0; k < n; k++) {
				l[32 + k].notify = l[48 + k].notify = 0;
				l[32 + k].reserved = l[48 + k].reserved = 0;
				l[32 + k].size = l[48 + k].size = 64;
				l[32 + k].eal = base + (uint32_t)(y0 + k) * stride - 64;
				l[48 + k].eal = base + (uint32_t)(y0 + k) * stride + (uint32_t)w;
			}
			mfc_putl(e[32], 0, l + 32, (uint32_t)n * sizeof(*l), TAG_BORDER, 0, 0);
			mfc_putl(e[48], 0, l + 48, (uint32_t)n * sizeof(*l), TAG_BORDER, 0, 0);
		} else {                        /* 32-byte borders: one put per line from a 64-byte slot */
			for (k = 0; k < n; k++) {
				mfc_put(e[32 + k], base + (uint32_t)(y0 + k) * stride - (uint32_t)b, (uint32_t)b, TAG_BORDER, 0, 0);
				mfc_put(e[48 + k], base + (uint32_t)(y0 + k) * stride + (uint32_t)w, (uint32_t)b, TAG_BORDER, 0, 0);
			}
		}
		wait_tags(1u << TAG_BORDER);
	}
}

/* the top (dir < 0) or bottom border: line y with its left / right borders, repeated b times */
static void border_rows(uint32_t base, uint32_t stride, int w, int b, int y, int dir)
{
	uint32_t rowlen = (uint32_t)(w + 2 * b), src = base + (uint32_t)y * stride - (uint32_t)b;
	int r;

	mfc_get(rb.row, src, rowlen, TAG_BORDER, 0, 0);
	wait_tags(1u << TAG_BORDER);
	for (r = 1; r <= b; r++) {
		mfc_put(rb.row, src + (uint32_t)(dir * r) * stride, rowlen, TAG_BORDER, 0, 0);
		if ((r & 7) == 0)
			wait_tags(1u << TAG_BORDER);
	}
	wait_tags(1u << TAG_BORDER);
}

static void row_end(int r)
{
	rctx *c = &ctx;
	const int last = r == job.mb_h - 1, W = job.mb_w * 16, H = job.mb_h * 16;
	uint32_t t0 = spu_read_decrementer();

	{
		TSTART();
		wait_tags((3u << TAG_OUT) | (3u << TAG_CD));    /* the row's pixels and motion field are out */
		TSTOP(RT_ROWDMA);
	}
	if (job.flags & PIX_DEBLOCK)
		deblock_row(r);
	if (job.flags & PIX_BORDERS) {
		/* the lines this row made final: luma up to 16 r + 12 (row r + 1's top edge still changes the three
		   below), chroma up to 8 r + 6; the last row finishes everything */
		const int ya = r ? 16 * r - 3 : 0, yb = last ? H : 16 * r + 13, ca = r ? 8 * r - 1 : 0, cb = last ? H / 2 : 8 * r + 7;

		TSTART();
		border_lines(job.out_y, job.stride_y, W, RECON_BORDER, ya, yb);
		border_lines(job.out_u, job.stride_c, W / 2, RECON_BORDER / 2, ca, cb);
		border_lines(job.out_v, job.stride_c, W / 2, RECON_BORDER / 2, ca, cb);
		if (r == 0) {
			border_rows(job.out_y, job.stride_y, W, RECON_BORDER, 0, -1);
			border_rows(job.out_u, job.stride_c, W / 2, RECON_BORDER / 2, 0, -1);
			border_rows(job.out_v, job.stride_c, W / 2, RECON_BORDER / 2, 0, -1);
		}
		if (last) {
			border_rows(job.out_y, job.stride_y, W, RECON_BORDER, H - 1, 1);
			border_rows(job.out_u, job.stride_c, W / 2, RECON_BORDER / 2, H / 2 - 1, 1);
			border_rows(job.out_v, job.stride_c, W / 2, RECON_BORDER / 2, H / 2 - 1, 1);
		}
		TSTOP(RT_BORDER);
	}
	if (job.flags & PIX_PROGRESS) {
		TSTART();
		progline[0] = last ? PIX_PROG_DONE : row_need(r);
		mfc_put(progline, job.prog_ea, 16, TAG_PROG, 0, 0);    /* everything above has landed (all waited for) */
		wait_tags(1u << TAG_PROG);
		TSTOP(RT_ROWDMA);
	}
	result.ticks_rows += t0 - spu_read_decrementer();
}

/* ---- pass 1 --------------------------------------------------------------------------------------------- */

static void setup_params(void)
{
	int l, i;

	memset(&prm, 0, sizeof(prm));
	prm.slice_type = job.slice_type;
	prm.mb_w = job.mb_w;
	prm.mb_h = job.mb_h;
	prm.num_ref[0] = job.num_ref[0];
	prm.num_ref[1] = job.num_ref[1];
	prm.cur_poc = job.cur_poc;
	prm.direct_spatial = job.direct_spatial;
	prm.direct_8x8_inference = 1;
	prm.wp_mode = job.wp_mode;
	prm.luma_log2 = job.luma_log2;
	prm.chroma_log2 = job.chroma_log2;
	prm.cqp_offset[0] = job.cqp_offset[0];
	prm.cqp_offset[1] = job.cqp_offset[1];
	prm.disable_deblock = job.disable_deblock;
	prm.alpha_offset = job.alpha_offset;
	prm.beta_offset = job.beta_offset;
	for (l = 0; l < 2; l++)
		for (i = 0; i < PIX_MAX_REFS; i++) {
			recon_pic *r = &refpics[l][i];

			r->y = (uint8_t *)(uintptr_t)job.ref[l][i].y;     /* effective addresses, never dereferenced */
			r->u = (uint8_t *)(uintptr_t)job.ref[l][i].u;
			r->v = (uint8_t *)(uintptr_t)job.ref[l][i].v;
			r->stride_y = (int)job.stride_y;
			r->stride_c = (int)job.stride_c;
			r->poc = job.ref[l][i].poc;
			r->long_term = job.ref[l][i].long_term;
			r->id = job.ref[l][i].id;
			r->col = 0;
			prm.ref[l][i] = i < job.num_ref[l] ? r : 0;
			prm.lw[l][i] = job.lw[l][i];
			prm.lo[l][i] = job.lo[l][i];
			prm.cw[l][i][0] = job.cw[l][i][0];
			prm.cw[l][i][1] = job.cw[l][i][1];
			prm.co[l][i][0] = job.co[l][i][0];
			prm.co[l][i][1] = job.co[l][i][1];
			/* without frame threading every reference is complete */
			refprog[l][i] = (job.flags & PIX_WAITREFS) && job.ref[l][i].prog ? 0 : PIX_PROG_DONE;
		}
}

static int pass1(void)
{
	rctx *c = &ctx;
	int total = job.mb_w * job.mb_h, n, x = 0;

	memset(c, 0, offsetof(rctx, ly));
	c->p = &prm;
	c->times = times;
	c->W = job.mb_w * 16;
	c->H = job.mb_h * 16;
	c->ring = ring;
	for (c->ring_n = 1; c->ring_n < job.mb_w + 2; c->ring_n <<= 1)     /* 128 for 1080p (MBI masks) */
		;
	picture_setup(c);
	rec_pos = 0;
	rec_start();
	cin_group[0] = cin_group[1] = -1;
	{
		TSTART();
		if (rec_load(recbuf[0]) != 0)
			return RECON_ERR_RECORD;
		TSTOP(RT_OTHER);
	}
	work[0].rec = recbuf[0];
	set_position(c, 0);
	{
		uint32_t w0 = waited;
		TSTART();
		stage_a(c, &work[0]);
		TSTOP(RT_MV);
		times[RT_MV] -= waited - w0;
	}
	for (n = 0; n < total && !c->error; n++) {
		if (n + 1 < total) {
			mbwork *w = &work[(n + 1) & 1];

			{
				TSTART();
				if (rec_load(recbuf[(n + 1) & 1]) != 0) {
					c->error = RECON_ERR_RECORD;
					break;
				}
				TSTOP(RT_OTHER);
			}
			w->rec = recbuf[(n + 1) & 1];
			set_position(c, n + 1);
			{
				uint32_t w0 = waited;
				TSTART();
				stage_a(c, w);
				TSTOP(RT_MV);
				times[RT_MV] -= waited - w0;
			}
			if (c->error)
				break;
		}
		set_position(c, n);
		stage_b(c, &work[n & 1]);
		if (++x == job.mb_w) {          /* the row is complete */
			x = 0;
			row_end(c->mb_y);
		}
	}
	wait_tags((3u << TAG_OUT) | (3u << TAG_CD) | (3u << TAG_FETCH) | (15u << TAG_REC) | (3u << TAG_CIN) |
	          (3u << TAG_DBG) | (3u << TAG_DBP) | (1u << TAG_BORDER) | (1u << TAG_PROG));
	result.mbs = (uint32_t)n;
	return c->error;
}

/* ---- the job loop ------------------------------------------------------------------------------------------ */

static void run_job(void)
{
	uint32_t t0;
	int k, err;

	memset(times, 0, sizeof(times));
	fetch_bytes = fetch_rows = 0;
	waited = 0;
	t0 = spu_read_decrementer();
	result.status = PIX_OK;
	result.error = 0;
	result.mbs = 0;
	result.ticks_rows = 0;
	result.ref_polls = 0;
	if (job.mb_w < 8 || job.mb_w > CABAC_MAX_MB_W - 2 || job.mb_w % 8 || job.mb_h < 2 || job.mb_w * 16 > 1920 ||
	    job.num_ref[0] > PIX_MAX_REFS || job.num_ref[1] > PIX_MAX_REFS || (job.rec_ea & 127) || (job.rec_off & 127) ||
	    (job.rec_bytes & 15) || job.rec_ring < RCHUNK || (job.rec_ring & (job.rec_ring - 1)) || job.rec_bytes > job.rec_ring ||
	    (job.slice_type == SLICE_B && !job.col_in)) {
		result.status = PIX_BAD_JOB;
		return;
	}
	setup_params();
	err = pass1();
	if (err) {
		result.status = err == 4 ? PIX_FETCH_FULL : PIX_RECON;
		result.error = (uint32_t)err;
	}
	result.ticks_total = t0 - spu_read_decrementer();
	for (k = 0; k < RT_PARTS && k < PIX_PARTS; k++)
		result.parts[k] = (uint32_t)times[k];
	for (k = 0; k < PIX_APROF; k++)
		result.aprof[k] = (uint32_t)times[RT_M_PSKIP + k];
	result.fetch_bytes = fetch_bytes;
	result.fetch_rows = fetch_rows;
}

int main(uint64_t arg1, uint64_t arg2, uint64_t arg3, uint64_t arg4)
{
	(void)arg1;
	(void)arg2;
	(void)arg3;
	(void)arg4;
	/* on the console the decrementer only runs once written (TEE PS3 Live, 2026-11-04) */
	spu_write_decrementer(0xFFFFFFFFu);
	simd_idct_init();
	for (;;) {
		uint32_t ea = spu_read_in_mbox();

		if (ea == 0)
			break;
		mfc_get(&job, ea, sizeof(job), TAG_JOB, 0, 0);
		wait_tags(1u << TAG_JOB);
		run_job();
		result.seq = job.seq;
		mfc_put(&result, job.result_ea, sizeof(result), TAG_JOB, 0, 0);
		wait_tags(1u << TAG_JOB);
		spu_thread_throw_event(PIX_EVENT_PORT, PIX_ANSWER(job.seq, result.status), result.mbs);
	}
	spu_thread_exit(0);
	return 0;
}
