/* TEE HEVC - the SPU pixel program (hevc/ps3/spu_pixel/source/main.c) built for the Mac with the stand-in SPU headers
 * of this folder (simd/ first: the vector kernels' register-image intrinsics), as one translation unit of its own,
 * and the stand-ins' state: the DMAs in flight, the main memory regions, the answer. hevc/mac/spu_pixel_sim.c calls
 * px_sim_job for every job, as the program's mailbox loop would. */
#define main px_program_main
#include "../../ps3/spu_pixel/source/main.c"
#undef main

#include <stdio.h>
#include <stdlib.h>

#include "px_program.h"

uint32_t stub_decrementer = 0xFFFFFFFFu;
int stub_poison_gets = 1;                    /* a read of a get's bytes before its wait shows */
uint64_t stub_dma_bytes_in, stub_dma_bytes_out, stub_dmas;
stub_dma stub_pending[STUB_MAX_PENDING];
int stub_npending;
uint32_t stub_tag_mask;

#define STUB_MAX_REGIONS 96
static struct {
	uint64_t lo, hi;
} regions[STUB_MAX_REGIONS];
static int nregions;
static uint32_t answer_port, answer_d0, answer_d1;
static int answered;

void stub_region_clear(void)
{
	nregions = 0;
}

void stub_region_add(const void *p, size_t size)
{
	if (!p || !size)
		return;
	if (nregions >= STUB_MAX_REGIONS) {
		fprintf(stderr, "SPU STUB: too many main memory regions\n");
		abort();
	}
	regions[nregions].lo = (uint64_t)(uintptr_t)p;
	regions[nregions].hi = (uint64_t)(uintptr_t)p + size;
	nregions++;
}

int stub_region_ok(uint64_t ea, uint32_t size)
{
	for (int i = 0; i < nregions; i++)
		if (ea >= regions[i].lo && ea + size <= regions[i].hi)
			return 1;
	return 0;
}

void stub_answer(uint32_t port, uint32_t data0, uint32_t data1)
{
	if (stub_npending) {
		fprintf(stderr, "SPU STUB: the program answers with %d DMAs in flight (first: tag %u, %u bytes)\n",
		        stub_npending, stub_pending[0].tag, stub_pending[0].size);
		abort();
	}
	answer_port = port;
	answer_d0 = data0;
	answer_d1 = data1;
	answered = 1;
}

static int started;

uint32_t px_sim_job(uint64_t ea, uint32_t *data1)
{
	if (!started) {
		/* main()'s start: the decrementer written */
		spu_write_decrementer(0xFFFFFFFFu);
		t_done = spu_read_decrementer();
		started = 1;
	}
	answered = 0;
	spe_take_job(ea, spu_read_decrementer());
	if (!answered || answer_port != THP_EVENT_PORT) {
		fprintf(stderr, "SPU STUB: the program did not answer on port %u\n", THP_EVENT_PORT);
		abort();
	}
	if (data1)
		*data1 = answer_d1;
	return answer_d0;
}

void px_sim_dma_stats(uint64_t *in, uint64_t *out, uint64_t *n)
{
	*in = stub_dma_bytes_in;
	*out = stub_dma_bytes_out;
	*n = stub_dmas;
}

size_t px_sim_ls_bytes(void)
{
	return sizeof(job) + sizeof(res) + sizeof(rring) + sizeof(slc) + sizeof(pint) + sizeof(scal) + sizeof(win_y) +
	       sizeof(win_c) + sizeof(fm_qp) * 4 + sizeof(hist) + sizeof(cin) + sizeof(cout) + sizeof(out_y) +
	       sizeof(out_c) + sizeof(out_list) + sizeof(arena) + sizeof(boxes) + sizeof(pq) + sizeof(bat) + sizeof(pwq) +
	       sizeof(pwm) + sizeof(pbq) + sizeof(pbe) + sizeof(pb_slot) + sizeof(coef) + sizeof(resid) + sizeof(pred) + sizeof(prog_out) + sizeof(prog_in);
}

/* ---- the kernel test: the program's kernels against the Mac model's functions on random data -------------------- */
#include "hevc_inter.h"
#include "hevc_intra.h"
#include "hevc_tr.h"

static uint32_t kt_rng;

static uint32_t kt_rand(void)
{
	kt_rng = kt_rng * 1664525u + 1013904223u;
	return kt_rng >> 8;
}

static int kt_bad;

static void kt_fail(const char *what, int a, int b, int c)
{
	if (kt_bad++ < 12)
		fprintf(stderr, "KERNEL %s differs (%d %d %d)\n", what, a, b, c);
}

/* a sample pattern that reaches the filters' extremes: random, 0 / 255 stripes, constant */
static uint8_t kt_sample(int kind, int x, int y)
{
	switch (kind) {
	case 0: return (uint8_t)kt_rand();
	case 1: return (uint8_t)(((x ^ y) & 1) ? 255 : 0);
	case 2: return (uint8_t)((x & 2) ? 255 : 0);
	case 3: return (uint8_t)(((y >> 1) & 1) ? 0 : 255);
	default: return (uint8_t)(kind * 37);
	}
}

/* inter prediction: px_mc + px_wpred against hevc_inter_pu on a small reference picture */
static void kt_inter(int rounds)
{
	enum { RW = 160, RH = 144 };
	static uint8_t rmem[2][RW * RH * 3 / 2], dmem[RW * RH * 3 / 2];
	static uint8_t win[3][(64 + 8) * 96 + 64] __attribute__((aligned(16)));
	static uint8_t out[3][64 * 96 + 64] __attribute__((aligned(16)));
	static int16_t kpred[2][PX_PS * 64] __attribute__((aligned(16)));
	hevc_pic ref[2], dst;
	static const int sz[8] = { 4, 8, 12, 16, 24, 32, 48, 64 };

	for (int i = 0; i < 2; i++) {
		ref[i].w = RW;
		ref[i].h = RH;
		ref[i].stride[0] = RW;
		ref[i].stride[1] = ref[i].stride[2] = RW / 2;
		ref[i].plane[0] = rmem[i];
		ref[i].plane[1] = rmem[i] + RW * RH;
		ref[i].plane[2] = rmem[i] + RW * RH * 5 / 4;
	}
	dst = ref[0];
	dst.plane[0] = dmem;
	dst.plane[1] = dmem + RW * RH;
	dst.plane[2] = dmem + RW * RH * 5 / 4;
	for (int it = 0; it < rounds; it++) {
		const int kind = (int)(kt_rand() % 6);
		const int w = sz[kt_rand() % 8], h = sz[kt_rand() % 8];
		const int dir = 1 + (int)(kt_rand() % 3);
		hevc_slice_ent se;
		int16_t mv[2][2];
		const hevc_pic *rp[2] = { &ref[0], &ref[1] };
		int ri[2] = { 0, 0 };
		px_wp wp[3];

		if (it % 64 == 0)
			for (int i = 0; i < 2; i++)
				for (int c = 0; c < 3; c++) {
					const int pw = c ? RW / 2 : RW, ph = c ? RH / 2 : RH;

					for (int y = 0; y < ph; y++)
						for (int x = 0; x < pw; x++)
							ref[i].plane[c][y * pw + x] = kt_sample((kind + i + c) % 6, x, y);
				}
		memset(&se, 0, sizeof(se));
		se.type = HEVC_SLICE_B;
		se.wp = (uint8_t)(kt_rand() % 3 == 0);
		se.luma_log2_wd = (uint8_t)(kt_rand() % 8);
		se.chroma_log2_wd = (uint8_t)(kt_rand() % 8);
		for (int l = 0; l < 2; l++) {
			/* the variables of 7.4.7.3: weights (1 << denom) + delta, delta -128 .. 127; offsets -128 .. 127 */
			se.luma_w[l][0] = (int16_t)((1 << se.luma_log2_wd) + (int)(kt_rand() % 256) - 128);
			se.luma_o[l][0] = (int16_t)((int)(kt_rand() % 256) - 128);
			for (int c = 0; c < 2; c++) {
				se.chroma_w[l][0][c] = (int16_t)((1 << se.chroma_log2_wd) + (int)(kt_rand() % 256) - 128);
				se.chroma_o[l][0][c] = (int16_t)((int)(kt_rand() % 512) - 256);
			}
			mv[l][0] = (int16_t)((int)(kt_rand() % (4 * (RW - w - 16))) - 0 + 4 * 6 - 4 * 6);
			mv[l][1] = (int16_t)((int)(kt_rand() % (4 * (RH - h - 16))));
		}
		if (dir == 3 && w + h == 12)
			continue;
		/* the Mac model: the prediction unit at (0, 0) of dst, the motion as an offset into the reference
		   (8 samples in, so that no reference sample lies outside) */
		{
			int16_t m2[2][2];

			for (int l = 0; l < 2; l++) {
				m2[l][0] = (int16_t)(mv[l][0] + 32);
				m2[l][1] = (int16_t)(mv[l][1] + 32);
			}
			memset(dmem, 0, sizeof(dmem));
			hevc_inter_pu(&dst, 0, 0, w, h, dir, (const int16_t (*)[2])m2, rp, ri, &se);
			for (int l = 0; l < 2; l++) {
				mv[l][0] = m2[l][0];
				mv[l][1] = m2[l][1];
			}
		}
		/* the kernels: each list's window as a box would hold it, then the weights */
		for (int c = 0; c < 3; c++) {
			const int sub = c ? 1 : 0, bw = w >> sub, bh = h >> sub, taps = c ? 4 : 8, hm = taps / 2 - 1;
			const int pw = c ? RW / 2 : RW;
			int k = 0;

			for (int l = 0; l < 2; l++) {
				int xi, yi, fx, fy;

				if (!(dir & (1 << l)))
					continue;
				if (c) {
					xi = (mv[l][0] >> 3);
					yi = (mv[l][1] >> 3);
					fx = mv[l][0] & 7;
					fy = mv[l][1] & 7;
				} else {
					xi = mv[l][0] >> 2;
					yi = mv[l][1] >> 2;
					fx = mv[l][0] & 3;
					fy = mv[l][1] & 3;
				}
				{
					const int x0w = fx ? xi - hm : xi, y0w = fy ? yi - hm : yi;
					const int ww = bw + (fx ? taps - 1 : 0), hh = bh + (fy ? taps - 1 : 0);
					const int off = (int)(kt_rand() % 16);        /* (any alignment of the window in its row) */

					for (int y = 0; y < hh; y++)
						for (int x = 0; x < ww; x++)
							win[k][off + y * 96 + x] = ref[l].plane[c][(y0w + y) * pw + x0w + x];
					/* (in strips, as the program predicts) */
					for (int sy = 0; sy < bh; sy += STRIP >> sub) {
						const int sh = bh - sy < STRIP >> sub ? bh - sy : STRIP >> sub;

						px_mc(win[k] + off + sy * 96, 96, bw, sh, fx, fy, taps, pred[k]);
						memcpy(kpred[k] + sy * PX_PS, pred[k], sizeof(int16_t) * PX_PS * (size_t)sh);
					}
				}
				k++;
			}
			wp[c].mode = (se.wp ? 2 : 0) + (dir == 3);
			wp[c].log2wd = (c ? se.chroma_log2_wd : se.luma_log2_wd) + 6;
			{
				const int l0 = dir == 2 ? 1 : 0;

				wp[c].w0 = c ? se.chroma_w[dir == 3 ? 0 : l0][0][c - 1] : se.luma_w[dir == 3 ? 0 : l0][0];
				wp[c].o0 = c ? se.chroma_o[dir == 3 ? 0 : l0][0][c - 1] : se.luma_o[dir == 3 ? 0 : l0][0];
				wp[c].w1 = c ? se.chroma_w[1][0][c - 1] : se.luma_w[1][0];
				wp[c].o1 = c ? se.chroma_o[1][0][c - 1] : se.luma_o[1][0];
			}
			memset(out[c], 0x77, sizeof(out[c]));
			px_wpred(out[c] + 16, 96, kpred[0], kpred[1], bw, bh, &wp[c]);
			for (int y = 0; y < bh; y++)
				for (int x = 0; x < bw; x++)
					if (out[c][16 + y * 96 + x] != dst.plane[c][y * pw + x]) {
						kt_fail(c ? "inter chroma" : "inter luma", w, h, dir * 100 + wp[c].mode);
						y = bh;
						break;
					}
		}
	}
}

/* scaling and transforms against hevc_tr.c */
static void kt_transform(int rounds)
{
	static int16_t d[32 * 32], r1[32 * 32], r2[32 * 32] __attribute__((aligned(16)));
	static int16_t dbe[32 * 32] __attribute__((aligned(16)));

	for (int it = 0; it < rounds; it++) {
		const int log2n = 2 + (int)(kt_rand() % 4), n = 1 << log2n;
		const int dense = (int)(kt_rand() % 4);
		const int nzw = 1 + (int)(kt_rand() % n), nzh = 1 + (int)(kt_rand() % n);

		memset(d, 0, sizeof(d));
		for (int y = 0; y < nzh; y++)
			for (int x = 0; x < nzw; x++)
				if (dense == 0 || kt_rand() % 4 == 0) {
					int v = (int)(kt_rand() % 65536) - 32768;

					if (dense == 2)
						v = kt_rand() & 1 ? 32767 : -32768;
					else if (dense == 3)
						v >>= 8;
					d[y * n + x] = (int16_t)v;
				}
		d[(nzh - 1) * n + nzw - 1] = (int16_t)(1 + (int)(kt_rand() % 1000));
		/* (the program's int16 arrays hold the SPU's byte order: PX_HST / PX_HLD) */
		for (int i = 0; i < n * n; i++)
			dbe[i] = PX_HST(d[i]);
		hevc_tr_idct(r1, d, log2n, nzw, nzh);
		px_idct(r2, dbe, log2n, nzw, nzh);
		for (int i = 0; i < n * n; i++)
			if (r1[i] != PX_HLD(r2[i])) {
				kt_fail("idct", n, nzw, nzh);
				break;
			}
		if (log2n == 2) {
			hevc_tr_idst4(r1, d);
			px_idst(r2, dbe);
			for (int i = 0; i < 16; i++)
				if (r1[i] != PX_HLD(r2[i])) {
					kt_fail("idst4", 4, 0, 0);
					break;
				}
			hevc_tr_tskip4(r1, d);
			px_tskip(r2, dbe);
			for (int i = 0; i < 16; i++)
				if (r1[i] != PX_HLD(r2[i])) {
					kt_fail("tskip4", 4, 0, 0);
					break;
				}
		}
		/* the residual on samples (at a multiple of the block's size from a 16-aligned column, as in the windows) */
		{
			static uint8_t s1[40 * 48], s2[40 * 48] __attribute__((aligned(16)));
			const int nn = n < 16 ? n : 16, off = (int)(kt_rand() % (unsigned)(32 / nn)) * nn;

			for (int i = 0; i < 40 * 48; i++)
				s1[i] = s2[i] = kt_sample((int)(kt_rand() % 5), i, i >> 5);
			hevc_tr_add(s1 + off, 48, r1, log2n);
			for (int i = 0; i < n * n; i++)
				dbe[i] = PX_HST(r1[i]);
			px_add(s2 + off, 48, dbe, log2n);
			if (memcmp(s1, s2, sizeof(s1)))
				kt_fail("add", n, off, 0);
			/* a constant residual (DC-only blocks): px_add_dc against px_add */
			{
				const int rc = (int)(kt_rand() % 601) - 300;

				for (int i = 0; i < n * n; i++)
					dbe[i] = PX_HST(rc);
				memcpy(s1, s2, sizeof(s1));
				px_add(s1 + off, 48, dbe, log2n);
				px_add_dc(s2 + off, 48, rc, log2n);
				if (memcmp(s1, s2, sizeof(s1)))
					kt_fail("add_dc", n, off, rc);
			}
		}
		{
			const int level = (int)(kt_rand() % 65536) - 32768, m = 1 + (int)(kt_rand() % 255), qp = (int)(kt_rand() % 52);

			if (px_dequant(level, m, qp, log2n) != hevc_tr_scale(level, m, qp, log2n))
				kt_fail("dequant", level, m, qp * 10 + log2n);
		}
	}
}

/* intra prediction against hevc_intra.c: substitution (the program's per unit, ip_subst: random units, one run,
   none, all; and px_ip_substitute's per sample), filtering (px_ip_filter_v), every mode and size */
static void kt_intra(int rounds)
{
	static uint8_t a[64 * 64], b[64 * 96] __attribute__((aligned(16)));

	for (int it = 0; it < rounds; it++) {
		const int log2n = 2 + (int)(kt_rand() % 4), n2 = 2 << log2n;
		const int mode = (int)(kt_rand() % 35), cidx = kt_rand() % 3 == 0 ? 1 : 0;
		const int kind = (int)(kt_rand() % 6), strong = (int)(kt_rand() & 1);
		const int u = cidx ? 2 : 4, nq = n2 / u, per_unit = kt_rand() % 4 != 0;
		uint8_t ul[17] = { 0 }, ut[17] = { 0 };
		int corner = 0;
		hevc_intra_ref p;
		px_iref q;

		if (cidx && log2n == 5)
			continue;
		for (int i = 0; i <= n2; i++) {
			p.left[i] = kt_sample(kind, i, 3);
			p.top[i] = kt_sample(kind, 5, i);
			p.avl[i] = (uint8_t)(kt_rand() % 8 != 0);
			p.avt[i] = (uint8_t)(kt_rand() % 8 != 0);
			if (kind == 5 && i > 3)
				p.left[i] = p.top[i] = (uint8_t)(p.left[0] + (i & 3));   /* (smooth: strong smoothing) */
		}
		if (kt_rand() % 10 == 0)
			for (int i = 0; i <= n2; i++)
				p.avl[i] = p.avt[i] = 0;
		p.avt[0] = p.avl[0];
		p.top[0] = p.left[0];                    /* (one corner sample, as the program reads it) */
		if (per_unit) {
			/* the units in the process's order: i < nq left unit nq - 1 - i, nq the corner, then top unit i - nq - 1 */
			const int shape = (int)(kt_rand() % 4), ns = 2 * nq + 1;
			int f = (int)(kt_rand() % (unsigned)ns), l = (int)(kt_rand() % (unsigned)ns);

			if (f > l) {
				const int t = f;

				f = l;
				l = t;
			}
			for (int i = 0; i < ns; i++) {
				const int av = shape == 0 ? kt_rand() % 3 != 0 : shape == 1 ? f <= i && i <= l : shape == 2 ? 0 : 1;

				if (i < nq)
					ul[nq - 1 - i] = (uint8_t)av;
				else if (i == nq)
					corner = av;
				else
					ut[i - nq - 1] = (uint8_t)av;
			}
			p.avl[0] = p.avt[0] = (uint8_t)corner;
			for (int k = 0; k < nq; k++)
				for (int j = 0; j < u; j++) {
					p.avl[1 + k * u + j] = ul[k];
					p.avt[1 + k * u + j] = ut[k];
				}
		}
		memset(&q, 0, sizeof(q));
		memcpy(q.left, p.left, (size_t)n2 + 1);
		memcpy(q.top, p.top, (size_t)n2 + 1);
		memcpy(q.avl, p.avl, (size_t)n2 + 1);
		memcpy(q.avt, p.avt, (size_t)n2 + 1);
		hevc_intra_substitute(&p, log2n);
		hevc_intra_filter(&p, log2n, mode, cidx, strong);
		hevc_intra_predict(a, 64, &p, log2n, mode, cidx);
		if (per_unit) {
			uint32_t ml = 0, mt = 0;

			for (int k = 0; k < nq; k++) {
				ml |= (uint32_t)ul[k] << k;
				mt |= (uint32_t)ut[k] << k;
			}
			ip_subst(&q, ml, mt, corner, u, nq, log2n);
		} else
			px_ip_substitute(&q, log2n);
		if (cidx == 0)
			px_ip_filter_v(&q, log2n, mode, strong);
		{
			/* (the program's blocks: at a multiple of their size from a 16-aligned column of a window) */
			const int nn = 1 << log2n, step = nn < 16 ? nn : 16, off = (int)(kt_rand() % (unsigned)(32 / step)) * step;

			memset(b, 0x3C, sizeof(b));
			px_ip_pred(b + off, 96, &q, log2n, mode, cidx);
			for (int y = 0; y < nn; y++)
				if (memcmp(a + y * 64, b + off + y * 96, (size_t)nn)) {
					kt_fail("intra", nn, mode, cidx * 10 + per_unit);
					break;
				}
			for (int y = 0; y < nn; y++)
				for (int x = 0; x < 96; x++)
					if ((x < off || x >= off + nn) && b[y * 96 + x] != 0x3C) {
						kt_fail("intra (outside)", nn, mode, x);
						y = nn;
						break;
					}
		}
	}
}

/* the column gather and the copies of the intra neighbours (ip_column, ip_copya: into a 16-aligned array, whole
   quadwords; ip_copy) on random windows */
static void kt_column(int rounds)
{
	static uint8_t win[96 * 80] __attribute__((aligned(16)));
	uint8_t d[96] __attribute__((aligned(16))), e[96] __attribute__((aligned(16)));

	for (int it = 0; it < rounds; it++) {
		const int ds = (kt_rand() & 1) ? 80 : 96, x = 1 + (int)(kt_rand() % 40), rows = 1 + (int)(kt_rand() % 64);
		const int r16 = (rows + 15) & ~15;

		for (int i = 0; i < (int)sizeof(win); i++)
			win[i] = (uint8_t)kt_rand();
		memset(d, 0xA5, sizeof(d));
		memset(e, 0xA5, sizeof(e));
		ip_column(d + 16, win + x, ds, rows);
		for (int k = 0; k < rows; k++)
			e[16 + k] = win[x + k * ds];
		if (memcmp(d, e, 16 + rows) || memcmp(d + 16 + r16, e + 16 + r16, sizeof(d) - 16 - (size_t)r16))
			kt_fail("column", ds, x, rows);
		memset(d, 0xA5, sizeof(d));
		memset(e, 0xA5, sizeof(e));
		ip_copya(d + 16, win + x + ds, rows);
		memcpy(e + 16, win + x + ds, (size_t)rows);
		if (memcmp(d, e, 16 + rows) || memcmp(d + 16 + r16, e + 16 + r16, sizeof(d) - 16 - (size_t)r16))
			kt_fail("copya", ds, x, rows);
		memset(d, 0x5A, sizeof(d));
		memset(e, 0x5A, sizeof(e));
		ip_copy(d + 1 + (x & 7), win + x, rows);
		memcpy(e + 1 + (x & 7), win + x, (size_t)rows);
		if (memcmp(d, e, sizeof(d)))
			kt_fail("copy", ds, x, rows);
	}
}

/* deblocking: px_dbk.h's vectors (vertical edges through the transposes, horizontal ones) against px_kern.h's scalar
   segments (hevc_dbk.c's), two luma segments or 8 chroma lines a turn on random, smooth and edge-like samples with
   random beta, tC (0 too) and no-filter flags */
static void kt_deblock(int rounds)
{
	static uint8_t a[16 * 48] __attribute__((aligned(16))), b[16 * 48] __attribute__((aligned(16)));

	for (int it = 0; it < rounds; it++) {
		const int kind = (int)(kt_rand() % 4), vert = (int)(kt_rand() & 1), chroma = kt_rand() % 3 == 0;
		const int e = (int)(kt_rand() % 2);      /* (the edge's column parity: p3 at byte 12 / 4 of its quadword) */
		const int xe = vert ? 16 + 8 * e : 8, ye = vert ? 0 : 4;
		int beta[2], tc[2], np[2], nq[2];

		for (int i = 0; i < (int)sizeof(a); i++) {
			const int x = i % 48, y = i / 48, base = (int)(kt_rand() % 256);

			a[i] = (uint8_t)(kind == 0 ? kt_rand() : kind == 1 ? (base & 3) + 100 + ((vert ? x >= xe : y >= ye + 4) ? 20 : 0)
			                 : kind == 2 ? 120 + x / 4 + y / 4 : (x + y) & 1 ? 250 : 5);
		}
		memcpy(b, a, sizeof(a));
		for (int k = 0; k < 2; k++) {
			beta[k] = px_beta_tab[kt_rand() % 52];
			tc[k] = kt_rand() % 5 == 0 ? 0 : px_tc_tab[kt_rand() % 54];
			np[k] = kt_rand() % 6 == 0;
			nq[k] = kt_rand() % 6 == 0;
		}
		/* the scalar segments */
		for (int k = 0; k < 2; k++) {
			if (chroma) {
				for (int l = 0; l < 4; l++) {
					uint8_t *q = vert ? a + (4 * k + l) * 48 + xe : a + (ye + 4) * 48 + xe + 4 * k + l;

					if (tc[k])
						px_dbk_chroma(q, vert ? 1 : 48, tc[k], np[k], nq[k]);
				}
			} else {
				uint8_t *q = vert ? a + 4 * k * 48 + xe : a + (ye + 4) * 48 + xe + 4 * k;

				if (tc[k])
					px_dbk_luma(q, vert ? 1 : 48, vert ? 48 : 1, beta[k], tc[k], np[k], nq[k]);
			}
		}
		/* the vectors */
		{
			qh v[8], bt, tv;
			qhu nop, noq;
			qb qv[16];
			short bb[8] __attribute__((aligned(16))), tt[8] __attribute__((aligned(16)));
			short pp[8] __attribute__((aligned(16))), qq[8] __attribute__((aligned(16)));

			for (int l = 0; l < 8; l++) {
				bb[l] = PX_HST(beta[l >> 2]);
				tt[l] = PX_HST(tc[l >> 2]);
				pp[l] = PX_HST(np[l >> 2] ? -1 : 0);
				qq[l] = PX_HST(nq[l >> 2] ? -1 : 0);
			}
			bt = *(const qh *)bb;
			tv = *(const qh *)tt;
			nop = *(const qhu *)pp;
			noq = *(const qhu *)qq;
			if (vert) {
				uint8_t *p3 = b + xe - 4;
				const dbk_vpat *pt = &dbk_vp[e ^ 1];

				dbk_vload(p3, 48, pt, v, qv);
				if (chroma)
					dbk_chroma8(v, tv, nop, noq);
				else
					dbk_luma8(v, bt, tv, nop, noq);
				dbk_vstore(p3, 48, pt, v, qv);
			} else if (chroma) {
				uint8_t *p1 = b + (ye + 2) * 48 + xe;

				dbk_hload(p1, 48, 4, v + 2, qv + 2);
				dbk_chroma8(v, tv, nop, noq);
				dbk_hstore(p1, 48, 1, 3, v + 2, qv + 2);
			} else {
				uint8_t *p3 = b + ye * 48 + xe;

				dbk_hload(p3, 48, 8, v, qv);
				dbk_luma8(v, bt, tv, nop, noq);
				dbk_hstore(p3, 48, 1, 7, v, qv);
			}
		}
		if (memcmp(a, b, sizeof(a)))
			kt_fail(chroma ? "deblock chroma" : "deblock luma", vert, kind, e);
	}
}

int px_sim_kernel_test(uint32_t seed, int rounds)
{
	kt_rng = seed;
	kt_bad = 0;
	kt_inter(rounds);
	kt_transform(rounds * 4);
	kt_intra(rounds * 4);
	kt_column(rounds);
	kt_deblock(rounds * 4);
	return kt_bad;
}
