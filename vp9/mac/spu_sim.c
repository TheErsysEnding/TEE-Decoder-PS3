/* spu_sim - TEE VP9 SPU Test: the entropy SPU program (ps3/spu/source/main.c with common/vp9_parse.c) built for the Mac
   with stand-in headers (mac/spu_stub: DMA as memcpy with the MFC's rules checked, the intrinsics). Every frame of a
   stream goes through the SPU program's run_job() with its jobs set up as the PPU does (ps3/source/tee_vp9.c: out_cap,
   mv_bytes, the exchange, the row offsets; ps3/source/test.c run_frames): by default on two SPEs - two processes on
   shared main memory (records, vectors, the count exchange, the tile column counter, the row offsets), each with its
   own local store, taking the tile columns as they get free (tile_claim) and swapping their counts (xchg_counts) as
   on the console. Each frame's answers are checked:
     - every SPE's status, and the header fields both SPEs read for themselves;
     - the records, walked in the record format of common/vp9_dec.h tile by tile: every tile once, a tile's records
       back to back from its tile record to its end record (whose counts must be the tile's), blocks inside the tile in
       superblock order, transform data within their bounds, zero padding, and the row offsets the pixel stage takes
       (rowoff_ea: where each superblock row of a tile starts);
     - then hashed in raster tile order (test.c's records_hash) and compared with the reference line, the format of
       vp9parse -r: index, type, show, size, bytes, hash, blocks, transform blocks, coefficients.
   The walk also turns the halves of every word that the SPU program wrote as a word lane (put_quad: tile, block,
   vector and end quadwords): a vector store keeps the Mac's byte order, the SPU writes the high half first.

   Not simulated: time (the decrementer counts 7 a read), DMA timing (every DMA is done when issued), the mailbox
   and event loop of the SPU program's main(), the local store's size.

   spu_sim [-p 1|2] [-n max_frames] [-c out_cap] [-v] stream.ivf stream.ref   (also: spu_sim stream.ivf stream.ref [max_frames])
     -p  SPEs on a frame (2: tee_vp9.c's default and the test app's EFAST run C; 1: the test app's run A)
     -c  bytes of records an SPE may write per frame (default: tee_vp9.c's cfg_caps for the stream's size, 4.5 MB up to
         2560 x 1472, else 5 MB; the test app's run A has 6 MB)

   The last line: "SIMRESULT stream=.. parts=.. frames=.. ref_frames=.. differ=.. first_bad=.. ..."; exit status 0 only
   when every frame agrees and the stream has as many frames as the reference. */
#define main spu_program_main
#include "../ps3/spu/source/main.c"
#undef main

#include <errno.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>

#include "vp9_ivf.h"

uint32_t stub_decrementer;
uint64_t stub_dma_bytes_in, stub_dma_bytes_out, stub_dmas;

/* vp9_superframe (not in the SPU build) */
static int superframe(const uint8_t *data, size_t size, const uint8_t **frames, size_t *sizes, int max)
{
	if (size > 0) {
		const uint8_t marker = data[size - 1];

		if ((marker & 0xe0) == 0xc0) {
			const int n = (marker & 7) + 1, mag = ((marker >> 3) & 3) + 1;
			const size_t index_sz = 2 + (size_t)mag * (size_t)n;

			if (size >= index_sz && data[size - index_sz] == marker && n <= max) {
				const uint8_t *x = data + size - index_sz + 1;
				size_t off = 0;

				for (int i = 0; i < n; i++) {
					size_t this_sz = 0;

					for (int j = 0; j < mag; j++)
						this_sz |= (size_t)*x++ << (j * 8);
					frames[i] = data + off;
					sizes[i] = this_sz;
					off += this_sz;
				}
				return n;
			}
		}
	}
	frames[0] = data;
	sizes[0] = size;
	return 1;
}

/* ---- the reference ------------------------------------------------------------------------------------------ */

typedef struct {
	unsigned idx, type, show, bytes, hash, blocks, txb, coefs;
	unsigned long size;
} ref_line;

/* 1 a line, 0 the end, -1 a line that is not one */
static int ref_next(FILE *rf, ref_line *r)
{
	char line[256];

	do {
		if (!fgets(line, sizeof(line), rf))
			return 0;
	} while (line[0] == '#' || line[0] == '\n');
	if (sscanf(line, "%u %u %u %lu %u %x %u %u %u", &r->idx, &r->type, &r->show, &r->size, &r->bytes, &r->hash, &r->blocks, &r->txb,
	           &r->coefs) != 9)
		return -1;
	return 1;
}

/* ---- shared main memory ----------------------------------------------------------------------------------------- */

typedef struct {
	struct stub_shared sh;                  /* the atomic commands' lock and generation (spu_mfcio.h) */
	vp9_job jobs[2];
	vp9_result results[2];
	uint64_t dma_in[2], dma_out[2], dmas[2];
	uint32_t adapted[2];                    /* frames this SPE adapted with counts (backward adaptation) */
} sim_ctl;

static sim_ctl *ctl;
static uint8_t *data_mem, *out_mem[2], *mv_mem[2], *xchg_mem;
static uint32_t *rowoff_mem;
static uint32_t out_cap, mv_bytes;

/* an SPE: a process with the SPU program's statics (its local store) of its own; takes frame numbers from cmd_fd,
   runs the job ctl->jobs[part] as main() does it, answers on ans_fd */
static void spe_process(int part, int cmd_fd, int ans_fd)
{
	int32_t f;

	spu_write_decrementer(0xFFFFFFFFu);     /* (main() does so first) */
	while (read(cmd_fd, &f, sizeof(f)) == (ssize_t)sizeof(f) && f >= 0) {
		__atomic_thread_fence(__ATOMIC_SEQ_CST);
		memcpy(&job, &ctl->jobs[part], sizeof(job));
		memset(&result, 0, sizeof(result));
		run_job();
		result.seq = job.seq;
		memcpy(&ctl->results[part], &result, sizeof(result));
		ctl->adapted[part] += result.status == RES_OK && result.out_bytes && P.count_enabled;
		ctl->dma_in[part] = stub_dma_bytes_in;
		ctl->dma_out[part] = stub_dma_bytes_out;
		ctl->dmas[part] = stub_dmas;
		__atomic_thread_fence(__ATOMIC_SEQ_CST);
		if (write(ans_fd, &f, sizeof(f)) != (ssize_t)sizeof(f))
			break;
	}
	_exit(0);
}

/* ---- the record walk ------------------------------------------------------------------------------------------- */

static const uint8_t sim_n8w[BLOCK_SIZES] = { 1, 1, 1, 1, 1, 2, 2, 2, 4, 4, 4, 8, 8 };
static const uint8_t sim_n8h[BLOCK_SIZES] = { 1, 1, 1, 1, 2, 1, 2, 4, 2, 4, 8, 4, 8 };
static const uint8_t sim_max_tx[BLOCK_SIZES] = { 0, 0, 0, 1, 1, 1, 2, 2, 2, 3, 3, 3, 3 };
static const uint8_t sim_uv_bsize[BLOCK_SIZES] = { BLOCK_INVALID, BLOCK_INVALID, BLOCK_INVALID, BLOCK_4X4, BLOCK_4X8, BLOCK_8X4,
                                                   BLOCK_8X8, BLOCK_8X16, BLOCK_16X8, BLOCK_16X16, BLOCK_16X32, BLOCK_32X16,
                                                   BLOCK_32X32 };

/* a quadword the SPU program stored as four word lanes: each word's halves into the record stream's order */
static void turn_quad(uint8_t *q)
{
	uint16_t *w = (uint16_t *)q;

	for (int i = 0; i < 8; i += 2) {
		const uint16_t t = w[i];

		w[i] = w[i + 1];
		w[i + 1] = t;
	}
}

typedef struct {
	uint32_t blocks, txb, coefs;
	int c0, c1, r0, r1;
} tile_walk;

#define WALK_FAIL(...) do { snprintf(msg, msglen, __VA_ARGS__); return -1; } while (0)

/* the records [a, b) of one tile in rec (an SPE's output): checked and turned in place; rowoff: the tile's row offsets */
static int walk_tile(uint8_t *rec, uint32_t a, uint32_t b, int mi_cols, int mi_rows, const uint32_t *rowoff, tile_walk *tw,
                     char *msg, size_t msglen)
{
	uint32_t p = a;
	uint64_t rows_seen = 0;
	long last_sb = -1;
	const uint16_t *w;
	int nrows, R;

	memset(tw, 0, sizeof(*tw));
	if ((a & 15) || (b & 15) || b < a + 32)
		WALK_FAIL("tile records [%u, %u): not whole quadwords or shorter than a tile and an end record", a, b);
	turn_quad(rec + p);
	w = (const uint16_t *)(rec + p);
	if (w[0] != VP9_REC_TILE_HI || w[1] != VP9_REC_TILE_LO)
		WALK_FAIL("at %u: no tile record (%04x %04x)", p, w[0], w[1]);
	tw->c0 = (int16_t)w[2];
	tw->c1 = (int16_t)w[3];
	tw->r0 = (int16_t)w[4];
	tw->r1 = (int16_t)w[5];
	if (tw->c0 < 0 || tw->c0 >= tw->c1 || tw->c1 > mi_cols || tw->r0 < 0 || tw->r0 >= tw->r1 || tw->r1 > mi_rows || (tw->r0 & 7) ||
	    (tw->c0 & 7) || w[6] || w[7])
		WALK_FAIL("at %u: tile record with columns [%d, %d) rows [%d, %d) in a frame of %d x %d 8x8s (pad %04x %04x)", p, tw->c0,
		          tw->c1, tw->r0, tw->r1, mi_cols, mi_rows, w[6], w[7]);
	nrows = (tw->r1 - tw->r0 + 7) >> 3;
	if (nrows > VP9_ROWOFF_TILE / 4)
		WALK_FAIL("tile with %d superblock rows: more than the row offsets hold", nrows);
	p += 16;
	for (;;) {
		int mi_row, mi_col, bsize, flags, tx, plane;
		long sb;

		if (p + 16 > b)
			WALK_FAIL("at %u: the tile's records end without an end record", p);
		turn_quad(rec + p);
		w = (const uint16_t *)(rec + p);
		if (w[0] == VP9_REC_END && w[1] == VP9_REC_END) {
			const uint32_t eb = (uint32_t)w[2] << 16 | w[3], et = (uint32_t)w[4] << 16 | w[5], ec = (uint32_t)w[6] << 16 | w[7];

			if (eb != tw->blocks || et != tw->txb || ec != tw->coefs)
				WALK_FAIL("at %u: end record counts blocks %u, transform blocks %u, coefficients %u; the records hold %u, %u, %u", p,
				          eb, et, ec, tw->blocks, tw->txb, tw->coefs);
			p += 16;
			if (p != b)
				WALK_FAIL("at %u: %u bytes after the end record before the tile's end", p, b - p);
			break;
		}
		mi_row = w[0];
		mi_col = w[1];
		bsize = w[2] >> 8;
		flags = w[2] & 0xFF;
		tx = w[3] >> 8;
		if (bsize >= BLOCK_SIZES || (flags & ~(VP9_RB_COEFS | VP9_RB_INTER | VP9_RB_COMPOUND)) || tx > sim_max_tx[bsize] ||
		    ((flags & VP9_RB_COMPOUND) && !(flags & VP9_RB_INTER)))
			WALK_FAIL("at %u: block record (%d, %d): size %d, flags %#x, transform size %d - not a block", p, mi_row, mi_col, bsize,
			          flags, tx);
		if (mi_row < tw->r0 || mi_row >= tw->r1 || mi_col < tw->c0 || mi_col >= tw->c1)
			WALK_FAIL("at %u: block (%d, %d) outside the tile's columns [%d, %d) rows [%d, %d)", p, mi_row, mi_col, tw->c0, tw->c1,
			          tw->r0, tw->r1);
		sb = (long)(mi_row >> 3) * 4096 + (mi_col >> 3);
		if (sb < last_sb)
			WALK_FAIL("at %u: block (%d, %d) after a later superblock", p, mi_row, mi_col);
		last_sb = sb;
		if (mi_col == tw->c0 && (mi_row & 7) == 0) {          /* a superblock row's first record */
			R = (mi_row - tw->r0) >> 3;
			if (rowoff && rowoff[mi_row >> 3] != p)
				WALK_FAIL("superblock row %d (8x8 row %d): row offset %u, its first record is at %u", mi_row >> 3, mi_row,
				          rowoff[mi_row >> 3], p);
			rows_seen |= 1ull << R;
		}
		p += 16;
		if (flags & VP9_RB_INTER) {
			const int compound = (flags & VP9_RB_COMPOUND) != 0, nq = bsize < BLOCK_8X8 ? 1 + compound : compound;

			for (int q = 0; q < nq; q++, p += 16) {
				if (p + 16 > b)
					WALK_FAIL("at %u: block (%d, %d)'s vectors beyond the tile's end", p, mi_row, mi_col);
				turn_quad(rec + p);
			}
		}
		if (flags & VP9_RB_COEFS) {
			const int bw = sim_n8w[bsize], bh = sim_n8h[bsize];
			const int to_right = ((mi_cols - bw - mi_col) * 8) * 8, to_bottom = ((mi_rows - bh - mi_row) * 8) * 8;

			for (plane = 0; plane < 3; plane++) {
				const int ss = plane ? 1 : 0;
				const int txs = plane ? (bsize < BLOCK_8X8 ? TX_4X4 : MIN(tx, sim_max_tx[sim_uv_bsize[bsize]])) : tx;
				const int n4_w = (bw << 1) >> ss, n4_h = (bh << 1) >> ss, step = 1 << txs, max_eob = 16 << (txs << 1);
				const int max_w = n4_w + (to_right >= 0 ? 0 : to_right >> (5 + ss));
				const int max_h = n4_h + (to_bottom >= 0 ? 0 : to_bottom >> (5 + ss));

				for (int row = 0; row < max_h; row += step)
					for (int col = 0; col < max_w; col += step) {
						uint32_t eob, nnz;

						if (p + 2 > b)
							WALK_FAIL("at %u: block (%d, %d)'s transform data beyond the tile's end", p, mi_row, mi_col);
						eob = *(const uint16_t *)(rec + p);
						if (eob > (uint32_t)max_eob)
							WALK_FAIL("at %u: block (%d, %d) plane %d: eob %u of a transform block of %d", p, mi_row, mi_col, plane, eob,
							          max_eob);
						tw->txb++;
						if (!eob) {
							p += 2;
							continue;
						}
						if (p + 4 > b)
							WALK_FAIL("at %u: block (%d, %d)'s transform data beyond the tile's end", p, mi_row, mi_col);
						nnz = *(const uint16_t *)(rec + p + 2);
						if (nnz > eob || p + 4 + 4 * nnz > b)
							WALK_FAIL("at %u: block (%d, %d) plane %d: %u coefficients with eob %u", p, mi_row, mi_col, plane, nnz, eob);
						for (uint32_t k = 0; k < nnz; k++)
							if (*(const uint16_t *)(rec + p + 4 + 4 * k) >= (uint32_t)max_eob)
								WALK_FAIL("at %u: block (%d, %d) plane %d: coefficient position %u", p + 4 + 4 * k, mi_row, mi_col,
								          plane, *(const uint16_t *)(rec + p + 4 + 4 * k));
						tw->coefs += nnz;
						p += 4 + 4 * nnz;
					}
			}
			for (; p & 15; p++)
				if (rec[p])
					WALK_FAIL("at %u: block (%d, %d): padding not zero", p, mi_row, mi_col);
		}
		tw->blocks++;
	}
	if (rowoff && rows_seen != (nrows == 64 ? ~0ull : (1ull << nrows) - 1))
		WALK_FAIL("tile rows [%d, %d): superblock rows without their first record at the tile's first column", tw->r0, tw->r1);
	return 0;
}

/* ---- a frame's answers against the reference ------------------------------------------------------------------- */

static int verbose, nprinted;

/* the parse errors' names (vp9_dec.h's enum; the SPU build has no vp9_error_text) */
static const char *err_name(uint32_t e)
{
	static const char *const n[] = { "ok", "MARKER", "PROFILE", "SYNC", "SRGB", "REF_EMPTY", "REF_SIZE", "NO_COMPRESSED", "TOO_WIDE",
	                                 "HEADERS_LONG", "CONTEXT", "CH_MARKER", "CH_OVERREAD", "TILE_SIZE", "TILE_MARKER", "CORRUPT",
	                                 "RECORDS_FULL", "COEF_RANGE", "TILE_OVERREAD", "EXISTING_EMPTY", "SEGMENTATION", "NO_MEMORY" };
	_Static_assert(sizeof(n) / sizeof(n[0]) == VP9_E_COUNT, "the names of vp9_dec.h's errors");
	return e < VP9_E_COUNT ? n[e] : "?";
}

static const char *status_name(uint32_t s)
{
	return s == RES_OK ? "OK" : s == RES_BAD_JOB ? "BAD_JOB" : s == RES_OUT_FULL ? "OUT_FULL" : s == RES_PARSE_ERROR ? "PARSE_ERROR"
	       : s == RES_XCHG_TIMEOUT ? "XCHG_TIMEOUT" : "?";
}

static void report(int frame, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void report(int frame, const char *fmt, ...)
{
	va_list ap;

	if (!verbose && nprinted >= 12)
		return;
	nprinted++;
	printf("frame %d: ", frame);
	va_start(ap, fmt);
	vprintf(fmt, ap);
	va_end(ap);
	printf("\n");
}

/* 0: the frame agrees */
static int check_frame(int f, int parts, const ref_line *ref)
{
	const vp9_result *r0 = &ctl->results[0];
	struct {
		int part;
		uint32_t a, b;
	} seg[VP9_RES_TILES];
	int have[VP9_RES_TILES] = { 0 }, bad = 0, ntiles = 0, mi_cols, mi_rows, type;
	uint32_t h = VP9_HASH_INIT, bytes = 0, blocks = 0, txb = 0, coefs = 0;
	long area = 0;
	char msg[256];

	mi_cols = ((int)r0->width + 7) >> 3;
	mi_rows = ((int)r0->height + 7) >> 3;
	for (int k = 0; k < parts; k++) {
		const vp9_result *r = &ctl->results[k];
		uint32_t pb = 0, pblocks = 0, ptxb = 0, pcoefs = 0;

		if (r->status != RES_OK) {
			report(f, "SPE %d: status %u %s (parse error %u VP9_E_%s: %u, %u)", k, r->status, status_name(r->status), r->error,
			       err_name(r->error), r->error_a, r->error_b);
			bad = 1;
			continue;
		}
		if (k > 0) {                        /* the headers: each SPE parses them for itself */
#define SAME(x) if (r->x != r0->x) { report(f, "SPE %d's " #x " %d, SPE 0's %d", k, (int)r->x, (int)r0->x); bad = 1; }
			SAME(frame_type) SAME(show_frame) SAME(show_existing) SAME(intra_only) SAME(width) SAME(height) SAME(lf_level)
			SAME(lf_sharpness) SAME(lf_delta_enabled) SAME(lossless) SAME(refresh_frame_flags) SAME(existing_idx)
			SAME(lf_ref_deltas[0]) SAME(lf_ref_deltas[1]) SAME(lf_ref_deltas[2]) SAME(lf_ref_deltas[3])
			SAME(lf_mode_deltas[0]) SAME(lf_mode_deltas[1]) SAME(ref_frame_idx[0]) SAME(ref_frame_idx[1]) SAME(ref_frame_idx[2])
#undef SAME
		}
		if (r->ntiles > VP9_RES_TILES || r->out_bytes > out_cap) {
			report(f, "SPE %d: %u tiles, %u bytes of records", k, r->ntiles, r->out_bytes);
			bad = 1;
			continue;
		}
		for (uint32_t i = 0; i < r->ntiles; i++) {
			const uint32_t idx = r->tile_idx[i], a = r->tile_off[i], b = i + 1 < r->ntiles ? r->tile_off[i + 1] : r->out_bytes;
			tile_walk tw;

			if (idx >= VP9_RES_TILES || have[idx] || a != pb || b < a) {
				report(f, "SPE %d: its tile %u (raster %u) at [%u, %u)%s", k, i, idx, a, b,
				       idx < VP9_RES_TILES && have[idx] ? " - a tile parsed twice" : " - not after the one before");
				bad = 1;
				break;
			}
			if (walk_tile(out_mem[k], a, b, mi_cols, mi_rows, rowoff_mem + idx * (VP9_ROWOFF_TILE / 4), &tw, msg, sizeof(msg))) {
				report(f, "SPE %d, tile %u: %s", k, idx, msg);
				bad = 1;
				break;
			}
			have[idx] = 1;
			seg[idx].part = k;
			seg[idx].a = a;
			seg[idx].b = b;
			ntiles++;
			area += (long)(tw.c1 - tw.c0) * (tw.r1 - tw.r0);
			pb = b;
			pblocks += tw.blocks;
			ptxb += tw.txb;
			pcoefs += tw.coefs;
		}
		if (!bad && (pb != r->out_bytes || pblocks != r->blocks || (r->out_bytes && (ptxb != r->tx_blocks || pcoefs != r->coefs)))) {
			report(f, "SPE %d: answer says %u bytes, %u blocks, %u transform blocks, %u coefficients; its records hold %u, %u, %u, %u",
			       k, r->out_bytes, r->blocks, r->tx_blocks, r->coefs, pb, pblocks, ptxb, pcoefs);
			bad = 1;
		}
		blocks += pblocks;
		txb += ptxb;
		coefs += pcoefs;
	}
	if (bad)
		return 1;
	for (int i = 0; i < ntiles; i++)
		if (!have[i]) {
			report(f, "tile %d missing (%d tiles)", i, ntiles);
			return 1;
		}
	if (ntiles && area != (long)mi_cols * mi_rows) {
		report(f, "the tiles cover %ld 8x8s of %d x %d", area, mi_cols, mi_rows);
		return 1;
	}
	for (int i = 0; i < ntiles; i++) {
		h = vp9_records_hash(h, out_mem[seg[i].part] + seg[i].a, seg[i].b - seg[i].a);
		bytes += seg[i].b - seg[i].a;
	}
	type = r0->show_existing ? 3 : r0->frame_type == KEY_FRAME ? 0 : r0->intra_only ? 2 : 1;
	if (!ref) {
		report(f, "the reference has no line for it");
		return 1;
	}
	if (ref->idx != (unsigned)f || bytes != ref->bytes || h != ref->hash || (unsigned)type != ref->type || r0->show_frame != ref->show ||
	    (bytes && (blocks != ref->blocks || txb != ref->txb || coefs != ref->coefs))) {
		report(f, "records %u bytes hash %08x blocks %u tx %u coefs %u type %d show %u; reference (line %u) %u bytes hash %08x blocks %u tx %u "
		          "coefs %u type %u show %u",
		       bytes, h, blocks, txb, coefs, type, r0->show_frame, ref->idx, ref->bytes, ref->hash, ref->blocks, ref->txb, ref->coefs, ref->type,
		       ref->show);
		return 1;
	}
	return 0;
}

/* ---- main -------------------------------------------------------------------------------------------------------- */

static void *carve(uint8_t **at, size_t n)
{
	void *p = *at;

	*at += (n + 127) & ~(size_t)127;
	return p;
}

int main(int argc, char **argv)
{
	ivf_file f;
	FILE *rf;
	int parts = 2, maxf = 0, a, nfr = 0, cap_arg = 0, bad = 0, first_bad = -1, ref_frames = 0, ref_end = 0, count_ok = 1, child_lost = 0;
	const char *ivf = NULL, *refp = NULL;
	const uint8_t **fp = NULL;
	size_t *fs = NULL, max_size = 0, total;
	int nframes = 0, cap = 0;
	pid_t pid[2] = { 0, 0 };
	int cmd[2][2], ans[2][2];
	uint8_t *mem, *at;
	struct timespec t0, t1;
	uint32_t fseq = 0, seq = 0;
	uint64_t din = 0, dout = 0, dmas = 0;
	uint32_t tiles[2] = { 0, 0 };

	for (a = 1; a < argc; a++) {
		if (!strcmp(argv[a], "-p") && a + 1 < argc)
			parts = atoi(argv[++a]);
		else if (!strcmp(argv[a], "-n") && a + 1 < argc)
			maxf = atoi(argv[++a]);
		else if (!strcmp(argv[a], "-c") && a + 1 < argc)
			cap_arg = atoi(argv[++a]);
		else if (!strcmp(argv[a], "-v"))
			verbose = 1;
		else if (!ivf)
			ivf = argv[a];
		else if (!refp)
			refp = argv[a];
		else
			maxf = atoi(argv[a]);
	}
	if (!ivf || !refp || parts < 1 || parts > 2 || maxf < 0 || cap_arg < 0) {
		fprintf(stderr, "usage: spu_sim [-p 1|2] [-n max_frames] [-c out_cap] [-v] stream.ivf stream.ref\n");
		return 2;
	}
	if (ivf_open(&f, ivf) != 0) {
		fprintf(stderr, "%s: not an IVF VP9 file\n", ivf);
		return 2;
	}
	if (!(rf = fopen(refp, "r"))) {
		fprintf(stderr, "%s: no reference\n", refp);
		return 2;
	}
	/* the frames, decode order */
	for (int i = 0; i < f.count; i++) {
		const uint8_t *p8[8];
		size_t s8[8];
		const int n = superframe(f.pkt[i], f.pkt_size[i], p8, s8, 8);

		for (int k = 0; k < n; k++) {
			if (nframes == cap) {
				cap = cap ? 2 * cap : 1024;
				fp = realloc(fp, sizeof(*fp) * (size_t)cap);
				fs = realloc(fs, sizeof(*fs) * (size_t)cap);
				if (!fp || !fs)
					return 2;
			}
			if (p8[k] + s8[k] > f.pkt[i] + f.pkt_size[i]) {
				fprintf(stderr, "%s: packet %d: a superframe index beyond the packet\n", ivf, i);
				return 2;
			}
			fp[nframes] = p8[k];
			fs[nframes++] = s8[k];
			if (s8[k] > max_size)
				max_size = s8[k];
		}
	}
	/* the buffers as tee_vp9.c's cfg_caps makes them for the stream's size */
	{
		const uint32_t sbc = (uint32_t)(f.width + 63) / 64, sbr = (uint32_t)(f.height + 63) / 64;

		out_cap = sbc * sbr > 40u * 23u ? 5u << 20 : 9u << 19;
		mv_bytes = (sbc * sbr > 40u * 40u ? sbc * sbr : 40u * 40u) * VP9_MV_SB_BYTES;
		if (cap_arg)
			out_cap = (uint32_t)cap_arg;
	}
	total = ((sizeof(sim_ctl) + 127) & ~(size_t)127) + ((max_size + 256) & ~(size_t)127) + 2 * (size_t)out_cap + 2 * (size_t)mv_bytes +
	        VP9_XCHG_BYTES + 128 + VP9_ROWOFF_BYTES + 4096;
	mem = mmap(NULL, total, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANON, -1, 0);
	if (mem == MAP_FAILED) {
		fprintf(stderr, "no shared memory (%zu bytes): %s\n", total, strerror(errno));
		return 2;
	}
	at = mem;
	ctl = carve(&at, sizeof(sim_ctl));
	data_mem = carve(&at, max_size + 128);
	out_mem[0] = carve(&at, out_cap);
	out_mem[1] = carve(&at, out_cap);
	mv_mem[0] = carve(&at, mv_bytes);
	mv_mem[1] = carve(&at, mv_bytes);
	xchg_mem = carve(&at, VP9_XCHG_BYTES);
	rowoff_mem = carve(&at, VP9_ROWOFF_BYTES);
	memset(mem, 0, total);                  /* (tee_vp9.c clears the exchange) */
	stub_sh = &ctl->sh;
	stub_fence = parts > 1;
	stub_spin_lo = (uint64_t)(uintptr_t)(xchg_mem + 4 * VP9_XCHG_STRIDE);       /* the two SPEs' flags */
	stub_spin_hi = stub_spin_lo + 256;
	signal(SIGPIPE, SIG_IGN);
	fflush(stdout);
	for (int k = 0; k < parts; k++) {
		if (pipe(cmd[k]) || pipe(ans[k]))
			return 2;
		pid[k] = fork();
		if (pid[k] < 0)
			return 2;
		if (pid[k] == 0) {
			/* the parent's ends of every pipe so far (an earlier SPE's ends of its own the parent has closed already:
			   their numbers may be this SPE's now) */
			for (int j = 0; j <= k; j++) {
				close(cmd[j][1]);
				close(ans[j][0]);
			}
			spe_process(k, cmd[k][0], ans[k][1]);
		}
		close(cmd[k][0]);
		close(ans[k][1]);
	}
	clock_gettime(CLOCK_MONOTONIC, &t0);
	for (int i = 0; i < nframes && (!maxf || nfr < maxf); i++) {
		ref_line rl;
		int rr = ref_end ? 0 : ref_next(rf, &rl);
		const uint32_t padded = ((uint32_t)fs[i] + 15) & ~15u;

		if (rr < 0) {
			printf("reference line after frame %d: not a reference line\n", nfr - 1);
			ref_end = 1;
			count_ok = 0;
			rr = 0;
		} else if (rr == 0) {
			ref_end = 1;
			count_ok = 0;
		} else {
			ref_frames++;
		}
		memcpy(data_mem, fp[i], fs[i]);
		memset(data_mem + fs[i], 0, padded - fs[i] + 64);
		memset(rowoff_mem, 0xFF, VP9_ROWOFF_BYTES);
		fseq++;
		for (int k = 0; k < parts; k++) {
			vp9_job *j = &ctl->jobs[k];

			memset(j, 0, sizeof(*j));
			j->seq = ++seq;
			j->flags = nfr == 0 ? JOB_RESET : 0;
			j->frame_size = (uint32_t)fs[i];
			j->data_size = padded;
			j->data_ea = (uint64_t)(uintptr_t)data_mem;
			j->out_ea = (uint64_t)(uintptr_t)out_mem[k];
			j->out_cap = out_cap;
			j->part = (uint32_t)k;
			j->parts = (uint32_t)parts;
			j->fseq = fseq;
			j->mv_ea[0] = (uint64_t)(uintptr_t)mv_mem[0];
			j->mv_ea[1] = (uint64_t)(uintptr_t)mv_mem[1];
			j->xchg_ea = (uint64_t)(uintptr_t)xchg_mem;
			j->result_ea = (uint64_t)(uintptr_t)&ctl->results[k];
			j->mv_bytes = mv_bytes;
			j->rowoff_ea = (uint64_t)(uintptr_t)rowoff_mem;
		}
		__atomic_thread_fence(__ATOMIC_SEQ_CST);
		for (int k = 0; k < parts; k++) {
			const int32_t fn = nfr;

			if (write(cmd[k][1], &fn, sizeof(fn)) != (ssize_t)sizeof(fn))
				child_lost = 1;
		}
		for (int k = 0; k < parts; k++) {
			int32_t x;

			if (read(ans[k][0], &x, sizeof(x)) != (ssize_t)sizeof(x))
				child_lost = 1;
		}
		if (child_lost) {
			report(nfr, "an SPE process ended (see above)");
			bad++;
			if (first_bad < 0)
				first_bad = nfr;
			nfr++;
			break;
		}
		__atomic_thread_fence(__ATOMIC_SEQ_CST);
		for (int k = 0; k < parts; k++)
			tiles[k] += ctl->results[k].ntiles;
		if (check_frame(nfr, parts, rr ? &rl : NULL)) {
			bad++;
			if (first_bad < 0)
				first_bad = nfr;
		}
		nfr++;
	}
	clock_gettime(CLOCK_MONOTONIC, &t1);
	if (!maxf && !ref_end) {                /* the whole stream: the reference has no more frames */
		ref_line rl;
		int rr;

		while ((rr = ref_next(rf, &rl)) != 0) {
			ref_frames++;
			count_ok = 0;
			if (rr < 0)
				break;
		}
	}
	if (!count_ok)
		printf("frame count: the stream has %d frames, the reference %d%s\n", nfr, ref_frames, maxf ? " (with -n)" : "");
	for (int k = 0; k < parts; k++) {
		int st = 0;
		const int32_t end = -1;

		if (write(cmd[k][1], &end, sizeof(end)) != (ssize_t)sizeof(end) && !child_lost)
			child_lost = 1;
		close(cmd[k][1]);
		if (waitpid(pid[k], &st, 0) == pid[k] && !(WIFEXITED(st) && WEXITSTATUS(st) == 0)) {
			printf("SPE %d's process: %s %d\n", k, WIFSIGNALED(st) ? "signal" : "exit status",
			       WIFSIGNALED(st) ? WTERMSIG(st) : WEXITSTATUS(st));
			child_lost = 1;
		}
		din += ctl->dma_in[k];
		dout += ctl->dma_out[k];
		dmas += ctl->dmas[k];
	}
	{
		const double s = (double)(t1.tv_sec - t0.tv_sec) + (t1.tv_nsec - t0.tv_nsec) / 1e9;
		const int ok = !bad && count_ok && !child_lost;

		printf("%s: %d frames through the SPU program (%d SPE%s simulated), %d differ from the reference; DMA in %.1f MB, out %.1f MB, "
		       "%llu DMAs; %.2f s, %.1f frames/s\n",
		       ivf, nfr, parts, parts > 1 ? "s" : "", bad, din / 1e6, dout / 1e6, (unsigned long long)dmas, s, s > 0 ? nfr / s : 0);
		printf("SIMRESULT stream=%s parts=%d frames=%d ref_frames=%d differ=%d first_bad=%d count_ok=%d spe_ok=%d tiles=%u,%u "
		       "adapted=%u,%u out_cap=%u seconds=%.2f %s\n",
		       ivf, parts, nfr, ref_frames, bad, first_bad, count_ok, !child_lost, tiles[0], tiles[1], ctl->adapted[0], ctl->adapted[1],
		       out_cap, s, ok ? "OK" : "FAIL");
		return ok ? 0 : 1;
	}
}
