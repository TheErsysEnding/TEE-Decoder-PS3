/* spu_pixel_sim - TEE VP9 SPU Test: the pixel SPU program (ps3/spu_pixel/source/main.c) built for the Mac with stand-in
   headers (mac/spu_stub: DMA and DMA lists as memcpy with the MFC's rules checked). The records come from the Mac
   parser; frame buffers, reference slots and jobs are set up as the PPU does (ps3/source/test.c, run_decode). Every shown
   picture's MD5 against ffmpeg's. All "main memory" lies in one arena inside one 4 GB window, as a DMA list element
   carries only the low word of an address.

   With RSX=1 in the environment the inter blocks with one reference are predicted as the RSX does it
   (results/RSX-Einbau-Plan-2026-11-10.md): per superblock row common/vp9_rsxmc.c builds the rectangles from the
   records and its C copy of the RSX's passes fills the prediction surface (through the middle surface, which is
   overwritten with a pattern before every row: a read of another row's data would show); the pixel SPU program then
   runs with PIXJ_RSX_PRED. Checked on the way: no rectangle reads reference rows beyond what the row announces
   (need_y / need_c: the PPU waits for them before it lets the RSX draw the row).

   Built with -DTVP9_MAC_SIMD=1 and -Ispu_stub/simd before -Ispu_stub (mac-pixel.mjs --kerne simd), the program runs its
   real SIMD kernels (ps3/spu_pixel/source/simd_*.h) on stand-ins that hold every vector as the SPU's big-endian register
   bytes (mac/spu_stub/simd/spu_intrinsics.h); without, libvpx's C functions (common/vp9_refdsp.c) are its kernels.

   spu_pixel_sim stream.ivf stream.framemd5 [max_frames] */
#define main spu_pixel_main
#include "../ps3/spu_pixel/source/main.c"
#undef main

#include <stdio.h>
#include <stdlib.h>
#include <sys/mman.h>

#include "md5.h"
#include "vp9_ivf.h"
#include "../common/vp9_rsxmc.h"

/* a row's rectangles read no reference row beyond need_y / need_c; returns the number that do */
static int need_check(const rsxmc_lists *L, const rsxmc_geom *g)
{
	int p, k, kind, bad = 0;
	uint32_t i;

	for (p = 0; p < 3; p++)
		for (k = 0; k < 3; k++)
			for (kind = 0; kind < 3; kind++) {
				const int l = kind == 0 ? RSXMC_L_MID(p, k) : kind == 1 ? RSXMC_L_H(p, k) : RSXMC_L_V(p, k);
				const int b = p ? g->border_c : g->border_y, need = p ? L->need_c[k] : L->need_y[k];

				for (i = 0; i < L->n[l]; i++) {
					const rsxmc_rect *r = &L->r[l][i];
					const int end = r->y1 - 1 + r->dy + (kind == 2 ? 4 : 0) + 1 - b;   /* texture row -> plane row */

					bad += end > need;
				}
			}
	return bad;
}

uint32_t stub_decrementer;
uint64_t stub_dma_bytes_in, stub_dma_bytes_out, stub_dmas;

static uint8_t *arena;
static size_t arena_used, arena_cap;

static void *amalloc(size_t n)
{
	void *p;

	arena_used = (arena_used + 127) & ~(size_t)127;
	if (arena_used + n > arena_cap) {
		fprintf(stderr, "arena full\n");
		exit(1);
	}
	p = arena + arena_used;
	arena_used += n;
	return p;
}

typedef struct {
	pix_frame pf;
	int refs;
} fbuf;

/* Parser output is tile-major; pass1 consumes superblock rows across tiles.
   Collect contiguous row spans, then prepend that tile's header to every span,
   matching the PPU's rows_order without depending on its hardware job structs. */
static uint32_t sim_rows_order(uint8_t *src, uint32_t bytes, uint8_t *dst, uint32_t cap,
                               int rows, int cols)
{
	struct span { uint32_t head, start, end; int row; } *spans = NULL;
	size_t count = 0, capacity = 0;
	uint32_t pos = 0, head = 0, used = 0;
	int tile = 0, last_row = -1;
	const uint64_t din = stub_dma_bytes_in, dout = stub_dma_bytes_out, dmas = stub_dmas;

	mi_rows = rows;
	mi_cols = cols;
	rec_start((uint64_t)(uintptr_t)src, bytes);
	while (pos + 16 <= bytes) {
		const rhead hd = rec_q16(pos);
		const uint32_t r = RH(hd, 0), c = RH(hd, 1), tf = RH(hd, 2);
		if (r == VP9_REC_TILE_HI && c == VP9_REC_TILE_LO) {
			if (tile) goto bad;
			head = pos; tile = 1; last_row = -1; pos += 16;
			continue;
		}
		if (r == VP9_REC_END && c == VP9_REC_END) {
			if (!tile || last_row < 0) goto bad;
			spans[count - 1].end = pos + 16;
			tile = 0; pos += 16;
			continue;
		}
		if (!tile || r >= (uint32_t)rows || c >= (uint32_t)cols || (tf >> 8) >= BLOCK_SIZES) goto bad;
		const int row = (int)(r >> 3);
		if (row != last_row) {
			if (row < last_row) goto bad;
			if (count == capacity) {
				capacity = capacity ? capacity * 2 : 128;
				void *p = realloc(spans, capacity * sizeof(*spans));
				if (!p) goto bad;
				spans = p;
			}
			spans[count++] = (struct span){ head, pos, pos, row };
			last_row = row;
		}
		rec_q q;
		const uint32_t coef = rec_read(pos, hd, &q);
		const uint32_t end = tf & VP9_RB_COEFS ? coef_end(coef, tf >> 8, (RH(hd, 3) >> 8) & 3, r, c)
		                                      : (coef + 15) & ~15u;
		if (end <= pos || end > bytes) goto bad;
		spans[count - 1].end = end;
		pos = end;
	}
	if (pos != bytes || tile) goto bad;
	for (int row = 0; row < (rows + 7) / 8; row++)
		for (size_t i = 0; i < count; i++) {
			if (spans[i].row != row) continue;
			const uint32_t n = spans[i].end - spans[i].start;
			if (used > cap || cap - used < 16 || n > cap - used - 16) goto bad;
			memcpy(dst + used, src + spans[i].head, 16);
			memcpy(dst + used + 16, src + spans[i].start, n);
			used += n + 16;
		}
	free(spans);
	/* The preprocessing is on the host, not part of the simulated pixel DMA. */
	stub_dma_bytes_in = din; stub_dma_bytes_out = dout; stub_dmas = dmas;
	return used;
bad:
	free(spans);
	return 0;
}

int main(int argc, char **argv)
{
	const size_t reserve = 6ull << 30;
	uint8_t *raw;
	ivf_file f;
	char (*md5s)[33] = NULL, line[256], err[200];
	int nmd5 = 0, maxf = argc > 3 ? atoi(argv[3]) : 0, nfr = 0, shown = 0, equal = 0, slotfb[8], i, k;
	FILE *mf;
	vp9_parser *p;
	uint8_t *records, *ordered, *lfm, *sbstore = NULL;
	const int store_rows = getenv("STOREROWS") ? atoi(getenv("STOREROWS")) : 8;   /* NOSTORE=1: without PIXJ_SBSTORE */
	uint8_t *pred = NULL, *mid = NULL, *store = NULL, *pred3[3] = { NULL, NULL, NULL };
	uint64_t rsx_compound_rsx = 0;
	int rsx_nframes = 0;
	const int rsx = getenv("RSX") != NULL;
	rsxmc_lists rl;
	uint64_t rsx_rects = 0, rsx_inter = 0, rsx_compound = 0, rsx_spu_blocks = 0, rsx_rows = 0;
	uint64_t pf_blocks = 0, pf_windows = 0;   /* blocks whose reference windows were asked for ahead; windows in all */
	uint64_t rec_sum = 0;
	uint32_t rec_max = 0;                     /* the largest frame's records */
	uint32_t rsx_row_max = 0;
	uint64_t rsx_cmp_n = 0, rsx_cmp_bad = 0;
	int rsx_need_bad = 0;
	fbuf fbs[10];
	int aw, ah, sy, sc;
	size_t ysize, csize;

	if (argc < 3 || ivf_open(&f, argv[1]) != 0 || !(mf = fopen(argv[2], "r"))) {
		fprintf(stderr, "usage: spu_pixel_sim stream.ivf stream.framemd5 [max_frames]\n");
		return 2;
	}
	md5s = malloc(sizeof(*md5s) * 100000);
	while (fgets(line, sizeof(line), mf)) {
		char *h = strrchr(line, ',');

		if (line[0] == '#' || !h)
			continue;
		sscanf(h + 1, " %32s", md5s[nmd5++]);
	}
	fclose(mf);
	raw = mmap(NULL, reserve, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
	if (raw == MAP_FAILED)
		return 1;
	arena = (uint8_t *)(((uintptr_t)raw + (4ull << 30) - 1) & ~((4ull << 30) - 1));
	arena_cap = 1ull << 30;
	p = calloc(1, sizeof(vp9_parser));
	vp9_parser_init(p);
#if PIX_SIMD
	mc_init();                              /* (the SIMD kernels' tables: what the SPU program's main() sets up first) */
	lf_init();
	itx_init();
	ip_init();
#endif
	records = amalloc(64u << 20);
	ordered = amalloc(64u << 20);
	aw = (f.width + 63) & ~63;
	ah = (f.height + 63) & ~63;
	sy = aw + 2 * PIX_BORDER_Y;
	sc = aw / 2 + 2 * PIX_BORDER_C;
	ysize = (size_t)sy * (size_t)(ah + 2 * PIX_BORDER_Y);
	csize = (size_t)sc * (size_t)(ah / 2 + 2 * PIX_BORDER_C);
	for (k = 0; k < 10; k++) {
		uint8_t *m = amalloc(ysize + 2 * csize);

		fbs[k].pf.y = (uint64_t)(uintptr_t)(m + (size_t)PIX_BORDER_Y * (size_t)sy + PIX_BORDER_Y);
		fbs[k].pf.u = (uint64_t)(uintptr_t)(m + ysize + (size_t)PIX_BORDER_C * (size_t)sc + PIX_BORDER_C);
		fbs[k].pf.v = fbs[k].pf.u + csize;
		fbs[k].refs = 0;
	}
	lfm = amalloc((size_t)(aw / 64) * (size_t)(ah / 64) * PIX_LFM_BYTES + 256);
	if (!getenv("NOSTORE"))
		sbstore = amalloc((size_t)store_rows * (size_t)(aw / 64) * PIX_STORE_SB);
	memset(&rl, 0, sizeof(rl));
	if (rsx) {                              /* the prediction surface aw x 1.5 ah, the middle surface aw x RSXMC_MID_H */
		for (k = 0; k < 3; k++) {            /* three surfaces by turns: the PS3's slots */
			/* (room for either shape: frame-shaped, or cells of 192 x 32 - 24 KB more at 1440p) */
			pred3[k] = amalloc((size_t)aw * (size_t)(ah + ah / 2) + 65536);
			memset(pred3[k], 0, (size_t)aw * (size_t)(ah + ah / 2) + 65536);
		}
		pred = pred3[0];
		mid = amalloc((size_t)aw * RSXMC_MID_H);
		store = amalloc((size_t)aw * RSXMC_STORE_H);
	}
	for (k = 0; k < 8; k++)
		slotfb[k] = -1;
	for (i = 0; i < f.count && (!maxf || nfr < maxf); i++) {
		const uint8_t *fp[8];
		size_t fs[8];
		const int n = vp9_superframe(f.pkt[i], f.pkt_size[i], fp, fs, 8);

		for (k = 0; k < n && (!maxf || nfr < maxf); k++) {
			const vp9_header *h = &p->h;
			const long bytes = vp9_parse_frame(p, fp[k], fs[k], records, 64u << 20, err, sizeof(err));
			int out = -1, fb, s, rr;

			if (bytes < 0) {
				fprintf(stderr, "frame %d: parse: %s\n", nfr, err);
				return 1;
			}
			if (h->show_existing_frame) {
				out = slotfb[h->existing_idx];
			} else {
				const int intra = h->frame_type == KEY_FRAME || h->intra_only;

				for (fb = 0; fb < 10 && fbs[fb].refs; fb++)
					;
				memset(&job, 0, sizeof(job));
				memset(&result, 0, sizeof(result));
				job.flags = (h->refresh_frame_flags ? PIXJ_BORDERS : 0) | (getenv("NOLF") ? PIXJ_NO_LF : 0) |
				            (getenv("DIAGX") ? PIXJ_DIAG_OUT2 | PIXJ_DIAG_LF2 : 0);   /* DIAGX=1: the measurement switches (same output) */
				job.width = (uint32_t)h->width;
				job.height = (uint32_t)h->height;
				job.aw = (uint32_t)aw;
				job.ah = (uint32_t)ah;
				job.stride_y = (uint32_t)sy;
				job.stride_c = (uint32_t)sc;
				job.intra_frame = (uint32_t)intra;
				job.lossless = (uint32_t)h->lossless;
				job.lf_level = (uint32_t)h->lf_level;
				job.lf_sharpness = (uint32_t)h->lf_sharpness;
				job.lf_delta_enabled = (uint32_t)h->lf_delta_enabled;
				for (rr = 0; rr < 4; rr++)
					job.lf_ref_deltas[rr] = h->lf_ref_deltas[rr];
				job.lf_mode_deltas[0] = h->lf_mode_deltas[0];
				job.lf_mode_deltas[1] = h->lf_mode_deltas[1];
				job.records_bytes = sim_rows_order(records, (uint32_t)bytes, ordered, 64u << 20, h->mi_rows, h->mi_cols);
				if (job.records_bytes > rec_max)
					rec_max = job.records_bytes;
				rec_sum += job.records_bytes;
				if (!job.records_bytes) {
					fprintf(stderr, "frame %d: cannot order records by superblock row\n", nfr);
					return 1;
				}
				job.records_ea = (uint64_t)(uintptr_t)ordered;
				if (rsx && !intra) {
					/* RSXSIZES=<hex mask>: the block sizes the RSX predicts (bit = size index), the SPU the other blocks;
					   RSXCOMP=1: also the blocks with two references */
					const rsxmc_geom g = { aw, ah, PIX_BORDER_Y, PIX_BORDER_C,
					                       getenv("RSXSIZES") ? (uint32_t)strtoul(getenv("RSXSIZES"), NULL, 16) : 0,
					                       getenv("RSXCOMP") != NULL,
					                       getenv("RSXSIZES2") ? (uint32_t)strtoul(getenv("RSXSIZES2"), NULL, 16) : 0, 0,
					                       getenv("STRIPS") ? RSXMC_STRIP_H : 0 };   /* STRIPS=1: the surface in cells of 192 x 32 */

					pred = pred3[rsx_nframes++ % 3];
					rsxmc_tex tex[3][3];
					uint32_t pos = 0;
					int plane, rf, row;

					for (rf = 0; rf < 3; rf++)
						for (plane = 0; plane < 3; plane++) {
							const int ri = slotfb[h->ref_frame_idx[rf]], bd = plane ? PIX_BORDER_C : PIX_BORDER_Y, st = plane ? sc : sy;
							const uint64_t e = plane == 0 ? fbs[ri].pf.y : plane == 1 ? fbs[ri].pf.u : fbs[ri].pf.v;

							tex[rf][plane].p = (const uint8_t *)(uintptr_t)(e - (uint64_t)bd * (uint64_t)st - (uint64_t)bd);
							tex[rf][plane].w = st;
							tex[rf][plane].h = (plane ? ah / 2 : ah) + 2 * bd;
							tex[rf][plane].pitch = st;
						}
					for (row = 0; row < (h->mi_rows + 7) / 8; row++) {
						extern int rsxmc_dbg_row, rsxmc_dbg_cols;   /* RSXDBG=frame:row:cols: that row's blocks, columns 0..cols */
						int df = -1, dr = -1, dc = 0;

						if (getenv("RSXDBG"))
							sscanf(getenv("RSXDBG"), "%d:%d:%d", &df, &dr, &dc);
						rsxmc_dbg_row = df == nfr ? dr : -1;
						rsxmc_dbg_cols = dc;
						if (df == nfr && row == dr)
							printf("frame %d: refs (frame buffers) %d %d %d, row %d:\n", nfr, slotfb[h->ref_frame_idx[0]],
							       slotfb[h->ref_frame_idx[1]], slotfb[h->ref_frame_idx[2]], row);
						rsxmc_reset(&rl);
						pos = rsxmc_build_row(&rl, &g, ordered, job.records_bytes, pos, h->mi_rows, h->mi_cols, row);
						if (rl.failed) {
							fprintf(stderr, "frame %d row %d: the RSX rectangles could not be built\n", nfr, row);
							return 1;
						}
						rsx_need_bad += need_check(&rl, &g);
						memset(mid, 0xA5, (size_t)aw * RSXMC_MID_H);
						memset(store, 0x5A, (size_t)aw * RSXMC_STORE_H);   /* (nothing of another row's is read) */
						rsxmc_emulate(&rl, &g, tex, pred, g.strips ? RSXMC_STRIP_PITCH(&g) : aw, mid, aw, store, aw);
						rsx_compound_rsx += rl.compound_rsx;
						rsx_rects += rl.rects;
						rsx_inter += rl.inter;
						rsx_compound += rl.compound;
						rsx_rows++;
						if (rl.rects > rsx_row_max)
							rsx_row_max = rl.rects;
					}
					if (pos != job.records_bytes) {
						fprintf(stderr, "frame %d: %u of %u record bytes walked row by row\n", nfr, pos, job.records_bytes);
						return 1;
					}
					job.flags |= PIXJ_RSX_PRED | (getenv("RSXCHK") ? PIXJ_RSX_CHECK : 0) | (g.compound && !g.strips ? PIXJ_RSX_COMPOUND : 0) |
					             (g.strips ? PIXJ_RSX_STRIPS : 0);
					job.pred.y = (uint64_t)(uintptr_t)pred;
					job.pred.u = job.pred.y + (uint64_t)aw * (uint64_t)ah;
					job.pred.v = job.pred.u + (uint64_t)aw / 2;
					job.pred_pitch_y = g.strips ? RSXMC_STRIP_PITCH(&g) : (uint32_t)aw;
					job.pred_pitch_c = (uint32_t)aw;
					job.pred_lab_ea = 0;
					job.rsx_sizes = g.sizes | g.sizes2 << 16;
				}
				job.lfm_ea = (uint64_t)(uintptr_t)lfm;
				if (sbstore) {
					job.flags |= PIXJ_SBSTORE;
					job.store_ea = (uint64_t)(uintptr_t)sbstore;
					job.store_rows = (uint32_t)store_rows;
				}
				job.cur = fbs[fb].pf;
				for (rr = 0; rr < 3; rr++) {
					s = intra ? fb : slotfb[h->ref_frame_idx[rr]];
					job.ref[rr] = fbs[s].pf;
				}
				run_job();
				if (getenv("DUMPN") && getenv("DUMP") && nfr == atoi(getenv("DUMPN"))) {   /* coded frame DUMPN as raw I420 */
					const uint8_t *dy = (const uint8_t *)(uintptr_t)fbs[fb].pf.y, *du = (const uint8_t *)(uintptr_t)fbs[fb].pf.u;
					const uint8_t *dv = (const uint8_t *)(uintptr_t)fbs[fb].pf.v;
					FILE *df = fopen(getenv("DUMP"), "wb");
					int r;

					for (r = 0; df && r < f.height; r++)
						fwrite(dy + (size_t)r * (size_t)sy, 1, (size_t)f.width, df);
					for (r = 0; df && r < (f.height + 1) / 2; r++)
						fwrite(du + (size_t)r * (size_t)sc, 1, (size_t)(f.width + 1) / 2, df);
					for (r = 0; df && r < (f.height + 1) / 2; r++)
						fwrite(dv + (size_t)r * (size_t)sc, 1, (size_t)(f.width + 1) / 2, df);
					if (df)
						fclose(df);
				}
				rsx_spu_blocks += result.rsx_blocks;
				pf_blocks += result.prefetched;
				pf_windows += result.ref_windows;
				rsx_cmp_n += result.rsx_cmp_blocks;
				rsx_cmp_bad += result.rsx_cmp_bad + result.rsx_chk_bad;
				if (result.status != PIX_OK) {
					fprintf(stderr, "frame %d: pixel status %u\n", nfr, result.status);
					return 1;
				}
				for (rr = 0; rr < 8; rr++)
					if (h->refresh_frame_flags & (1 << rr)) {
						if (slotfb[rr] >= 0)
							fbs[slotfb[rr]].refs--;
						slotfb[rr] = fb;
						fbs[fb].refs++;
					}
				if (h->show_frame)
					out = fb;
			}
			if (out >= 0) {
				md5_ctx c;
				char hex[33];
				const uint8_t *y = (const uint8_t *)(uintptr_t)fbs[out].pf.y, *u = (const uint8_t *)(uintptr_t)fbs[out].pf.u;
				const uint8_t *v = (const uint8_t *)(uintptr_t)fbs[out].pf.v;
				int r;

				md5_init(&c);
				for (r = 0; r < f.height; r++)
					md5_update(&c, y + (size_t)r * (size_t)sy, (size_t)f.width);
				for (r = 0; r < (f.height + 1) / 2; r++)
					md5_update(&c, u + (size_t)r * (size_t)sc, (size_t)(f.width + 1) / 2);
				for (r = 0; r < (f.height + 1) / 2; r++)
					md5_update(&c, v + (size_t)r * (size_t)sc, (size_t)(f.width + 1) / 2);
				md5_final(&c, hex);
				if (getenv("DUMP") && !getenv("DUMPN") && shown == 0) {
					FILE *df = fopen(getenv("DUMP"), "wb");
					for (r = 0; r < f.height; r++) fwrite(y + (size_t)r * (size_t)sy, 1, (size_t)f.width, df);
					for (r = 0; r < (f.height + 1) / 2; r++) fwrite(u + (size_t)r * (size_t)sc, 1, (size_t)(f.width + 1) / 2, df);
					for (r = 0; r < (f.height + 1) / 2; r++) fwrite(v + (size_t)r * (size_t)sc, 1, (size_t)(f.width + 1) / 2, df);
					fclose(df);
				}
				if (shown < nmd5 && !strcmp(hex, md5s[shown]))
					equal++;
				else if (shown - equal < 5)
					printf("picture %d (frame %d): md5 %s, ffmpeg %s\n", shown, nfr, hex, shown < nmd5 ? md5s[shown] : "-");
				shown++;
			}
			nfr++;
		}
	}
	printf("records: %.0f KB a frame, the largest frame %u bytes\n", nfr ? rec_sum / 1024.0 / nfr : 0.0, (unsigned)rec_max);
	if (getenv("PFSTAT"))
		printf("windows asked for ahead: %llu blocks, %llu windows in all\n", (unsigned long long)pf_blocks, (unsigned long long)pf_windows);
	printf("%s: %d frames through the pixel SPU program (simulated), %d pictures shown: %d equal to ffmpeg, %d differ; "
	       "DMA in %.1f MB, out %.1f MB, %llu DMAs\n", argv[1], nfr, shown, equal, shown - equal, stub_dma_bytes_in / 1e6,
	       stub_dma_bytes_out / 1e6, (unsigned long long)stub_dmas);
	if (rsx) {
		printf("RSX path: %llu compound blocks predicted by the RSX; ", (unsigned long long)rsx_compound_rsx);
		printf("%llu inter blocks, %llu of them compound (predicted by the SPU), %llu rectangles in %llu rows (most in "
		       "one row: %u); the pixel SPU took %llu blocks' predictions from the RSX surface; %d rectangles read beyond the "
		       "rows their row announces\n", (unsigned long long)rsx_inter, (unsigned long long)rsx_compound,
		       (unsigned long long)rsx_rects, (unsigned long long)rsx_rows, rsx_row_max, (unsigned long long)rsx_spu_blocks,
		       rsx_need_bad);
	}
	if (rsx && getenv("RSXSTAT")) {
		extern unsigned long long rsxmc_stat[13][3];
		static const char *const nm[13] = { "4x4", "4x8", "8x4", "8x8", "8x16", "16x8", "16x16", "16x32", "32x16", "32x32", "32x64",
		                                    "64x32", "64x64" };
		static const int px[13] = { 64, 64, 64, 64, 128, 128, 256, 512, 512, 1024, 2048, 2048, 4096 };   /* (below 8x8: the 8x8) */
		unsigned long long tb = 0, tr = 0, tp = 0, tc = 0, tcp = 0;
		int i;

		for (i = 0; i < 13; i++) {
			tb += rsxmc_stat[i][0];
			tr += rsxmc_stat[i][1];
			tp += rsxmc_stat[i][0] * (unsigned long long)px[i];
			tc += rsxmc_stat[i][2];
			tcp += rsxmc_stat[i][2] * (unsigned long long)px[i];
		}
		printf("block sizes (one reference): blocks, share of blocks, rectangles, share of rectangles, share of pixels | two references: blocks, share of their pixels\n");
		for (i = 0; i < 13; i++)
			printf("  %-6s %9llu %5.1f %%  %10llu %5.1f %%  %5.1f %%  | %8llu %5.1f %%\n", nm[i], rsxmc_stat[i][0],
			       100.0 * rsxmc_stat[i][0] / (tb ? tb : 1), rsxmc_stat[i][1], 100.0 * rsxmc_stat[i][1] / (tr ? tr : 1),
			       100.0 * rsxmc_stat[i][0] * px[i] / (tp ? tp : 1), rsxmc_stat[i][2], 100.0 * rsxmc_stat[i][2] * px[i] / (tcp ? tcp : 1));
		printf("  two references: %.1f %% of the inter blocks, %.1f %% of the inter pixels\n", 100.0 * tc / (tb + tc ? tb + tc : 1),
		       100.0 * tcp / (tp + tcp ? tp + tcp : 1));
		{
			extern unsigned long long rsxmc_pass[3][3][2];
			static const char *const cn[3] = { "one reference", "two: the first", "two: the second" };
			static const char *const tn[3] = { "copy", "one pass", "two passes" };
			unsigned long long n = 0, px = 0;
			int c, t;

			for (c = 0; c < 3; c++)
				for (t = 0; t < 3; t++) {
					n += rsxmc_pass[c][t][0];
					px += rsxmc_pass[c][t][1];
				}
			printf("the RSX's predictions by kind (all planes): predictions, share; pixels drawn, share\n");
			for (c = 0; c < 3; c++)
				for (t = 0; t < 3; t++)
					printf("  %-16s %-10s %9llu %5.1f %%  %11llu %5.1f %%\n", cn[c], tn[t], rsxmc_pass[c][t][0],
					       100.0 * rsxmc_pass[c][t][0] / (n ? n : 1), rsxmc_pass[c][t][1], 100.0 * rsxmc_pass[c][t][1] / (px ? px : 1));
			printf("  pixels drawn a frame: %.2f million (a 1440p frame has 5.53 million)\n", px / 1e6 / (nfr ? nfr : 1));
		}
	}
	if (rsx && getenv("RSXCHK"))
		printf("RSX check mode: %llu blocks compared with the SPU program's own predictions, %llu differ or changed\n",
		       (unsigned long long)rsx_cmp_n, (unsigned long long)rsx_cmp_bad);
	if (!maxf && shown != nmd5) {
		fprintf(stderr, "reference count differs: %d pictures, %d MD5s\n", shown, nmd5);
		return 1;
	}
	return shown > 0 && shown == equal && !rsx_need_bad ? 0 : 1;
}
