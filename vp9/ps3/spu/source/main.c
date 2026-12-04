/* SPU side of TEE VP9 SPU Test: VP9's entropy stage - the parse stage of common/vp9_parse.c - on one SPE.

   Started once per SPU and kept running: every word in its inbound mailbox is the address of a vp9_job (one frame);
   the SPU parses it, sends the records to main memory, puts a vp9_result and answers with an event. An address of 0
   ends it. The parser state (probabilities, the four frame contexts, references, above contexts) stays in the local
   store from frame to frame; JOB_RESET starts a stream.

   Local store use:
     - bitstream: a ring of 4 x 4 KB filled by DMA up to 3 chunks ahead of the read position. Reads only go forward;
       a jump (to this SPU's first tile) asks from there on.
     - records: two buffers of 4 KB plus room for one block's largest piece (a 32x32 transform block's coefficients);
       once the write position passes 4 KB the buffer's whole quadwords leave by DMA, the rest (under 16 bytes) moves
       to the other buffer, which fills meanwhile.
     - vectors: per superblock the previous frame's 64 (fetched one superblock ahead) and this frame's (sent after it),
       two buffers each, in a superblock-major layout in main memory (1 KB per superblock, a quadword per 8x8).
     - two SPUs on a frame: each parses its half of the tile columns, they swap their counts through main memory, and
       both adapt the probabilities identically. */
#include <spu_intrinsics.h>
#include <spu_mfcio.h>
#include <sys/spu_event.h>
#include <sys/spu_thread.h>
#include <string.h>

#include "vp9_job.h"

#define VP9_SPU          1
#define VP9_MAX_MI_COLS  320                /* 2560 pixels */
#include "vp9_dec.h"

#define TAG_JOB    0
#define TAG_RING   1                        /* +0..3: one per ring slot */
#define TAG_OUT    5                        /* +0..1: one per record buffer */
#define TAG_MVIN   7                        /* +0..1 */
#define TAG_MVOUT  9                        /* +0..1 */
#define TAG_XCHG   11
#define TAG_ROWS   12
#define CHUNK      4096
#define NSLOT      4
#define OUT_HALF   4096
#define OUT_SLACK  4224                     /* a 32x32 transform block's data (4100 bytes), a block head with vectors */
#define XCHG_TIMEOUT_TICKS (79800u * 200)   /* 200 ms */

static vp9_job job;
static vp9_result result;
static vp9_parser P;
static uint8_t ring[CHUNK * NSLOT] __attribute__((aligned(128)));
static uint8_t obuf[2][OUT_HALF + OUT_SLACK] __attribute__((aligned(128)));
static vp9_mvref mvin[2][64] __attribute__((aligned(128)));
static vp9_mvref mvout[2][64] __attribute__((aligned(128)));
/* the other SPU's counts (the exchange at a frame's end) lie in the bitstream ring: the frame's bytes are read by then.
   13 KB of local store that 3.51 and before kept for them alone - the program has no room to spare */
#define other_counts (*(vp9_counts *)ring)
_Static_assert(sizeof(vp9_counts) <= CHUNK * NSLOT && sizeof(vp9_counts) % 16 == 0, "the counts fit the ring");
static uint32_t flagbuf[64] __attribute__((aligned(128)));
static uint32_t rowbuf[VP9_ROWOFF_TILE / 4] __attribute__((aligned(128)));   /* the tile's superblock rows: where they start */

static void wait_tags(uint32_t mask)
{
	mfc_write_tag_mask(mask);
	spu_mfcstat(MFC_TAG_UPDATE_ALL);
}

/* ---- the frame's bytes: the DMA ring ----------------------------------------------------------------------- */

static uint64_t src_ea;
static uint32_t src_size;                   /* bytes at src_ea, a multiple of 16 */
static uint32_t src_lo, src_hi;             /* [lo, hi): bytes that have arrived in the ring */
static uint32_t src_next;                   /* the next chunk to ask for */

static void src_start(uint64_t ea, uint32_t size)
{
	wait_tags(15u << TAG_RING);
	src_ea = ea;
	src_size = size;
	src_lo = src_hi = 0;
	src_next = 0;
}

static void src_fetch(uint32_t c)
{
	const uint32_t off = c * CHUNK, slot = c % NSLOT;
	uint32_t n = src_size - off;

	if (n > CHUNK)
		n = CHUNK;
	wait_tags(1u << (TAG_RING + slot));     /* the slot's last DMA (done long ago, normally) */
	mfc_get(ring + slot * CHUNK, src_ea + off, n, TAG_RING + slot, 0, 0);
}

/* pos is not among the bytes that have arrived: its chunk, and up to 3 after it on their way */
static __attribute__((noinline)) void src_need(uint32_t pos)
{
	const uint32_t c = pos / CHUNK, t0 = spu_read_decrementer();

	if (c >= src_next || c + NSLOT <= src_next)
		src_next = c;                       /* a jump: ask from c on */
	while (src_next < c + NSLOT && src_next * CHUNK < src_size)
		src_fetch(src_next++);
	wait_tags(1u << (TAG_RING + c % NSLOT));
	src_lo = c * CHUNK;
	src_hi = src_lo + CHUNK < src_size ? src_lo + CHUNK : src_size;
	result.ticks_wait_in += t0 - spu_read_decrementer();
}

static inline uint32_t src_byte(uint32_t pos)
{
	if (__builtin_expect(pos - src_lo >= src_hi - src_lo, 0))
		src_need(pos);
	return ring[pos & (CHUNK * NSLOT - 1)];
}

static __attribute__((noinline)) uint32_t src_be32_slow(uint32_t pos)
{
	return src_byte(pos) << 24 | src_byte(pos + 1) << 16 | src_byte(pos + 2) << 8 | src_byte(pos + 3);
}

/* 4 bytes at pos, big-endian (the bool decoder's refill). On the SPU from the two quadwords at and after pos, whether
   the bytes lie in one or across two (entropie-5): 3.67 tried the two quadwords for the positions across and gave it
   up for the local store (2.9 KB more, inlined at some 130 places); since then those positions - 3 of 16, 18.7 % of
   the refills - called src_be32_slow, with up to 26 registers stored and loaded around the call at each place (Elden
   in the SPU emulator: about 0.9 M cycles a frame of 51). The non-recursive superblock walk gave the room back. Only
   bytes that have not arrived (a chunk's end) go to src_be32_slow now. The Mac (no __SPU__, mac/spu_sim) reads the
   bytes one by one. */
static inline uint32_t src_be32(uint32_t pos)
{
	const uint32_t i = pos & (CHUNK * NSLOT - 1);

	if (__builtin_expect(pos - src_lo < src_hi - src_lo && pos + 4 <= src_hi, 1)) {
#ifdef __SPU__
		const vec_uchar16 q0 = *(const vec_uchar16 *)(ring + (i & ~15u));
		const vec_uchar16 q1 = *(const vec_uchar16 *)(ring + ((i + 16) & (CHUNK * NSLOT - 16)));
		const int k = (int)(i & 15);

		return spu_extract((vec_uint4)spu_or(spu_slqwbyte(q0, k), spu_rlmaskqwbyte(q1, k - 16)), 0);
#else
		return (uint32_t)ring[i] << 24 | (uint32_t)ring[(i + 1) & (CHUNK * NSLOT - 1)] << 16 |
		       (uint32_t)ring[(i + 2) & (CHUNK * NSLOT - 1)] << 8 | ring[(i + 3) & (CHUNK * NSLOT - 1)];
#endif
	}
	return src_be32_slow(pos);
}

/* ---- records: two buffers, sent alternately ---------------------------------------------------------------- */

static uint64_t out_ea;
static uint32_t out_cap, out_sent;
static int out_send, out_full, ocur;
static uint8_t *out_half_end;

static void out_start(void)
{
	ocur = 0;
	out_sent = 0;
	out_full = 0;
	P.ow = obuf[0];
	out_half_end = obuf[0] + OUT_HALF;
}

static void out_put(uint8_t *buf, uint32_t bytes, int tag)
{
	if (bytes && out_send) {
		if (out_sent + bytes <= out_cap)
			mfc_put(buf, out_ea + out_sent, bytes, tag, 0, 0);
		else
			out_full = 1;
	}
	out_sent += bytes;
}

static __attribute__((noinline)) void out_switch(void)
{
	uint8_t *buf = obuf[ocur];
	const uint32_t n = (uint32_t)(P.ow - buf), full = n & ~15u;
	const int other = ocur ^ 1;
	const uint32_t t0 = spu_read_decrementer();

	out_put(buf, full, TAG_OUT + ocur);
	wait_tags(1u << (TAG_OUT + other));     /* the other buffer's last DMA */
	result.ticks_wait_out += t0 - spu_read_decrementer();
	*(vec_uchar16 *)obuf[other] = *(const vec_uchar16 *)(buf + full);  /* the rest, under 16 bytes */
	P.ow = obuf[other] + (n - full);
	ocur = other;
	out_half_end = obuf[ocur] + OUT_HALF;
}

/* the frame's last records (they end on a quadword) */
static void out_finish(void)
{
	out_put(obuf[ocur], (uint32_t)(P.ow - obuf[ocur]), TAG_OUT + ocur);
	wait_tags(3u << TAG_OUT);
}

/* ---- vectors per superblock -------------------------------------------------------------------------------- */

static int mv_cur;                          /* job.mv_ea[mv_cur] takes this frame's vectors, the other holds the last */
static int sb_cols;
static int pf_r = -1, pf_c = -1, pf_buf;    /* the superblock fetched ahead, into mvin[pf_buf] */
static int mvout_cur;

static uint64_t mv_sb_ea(uint64_t base, int r, int c)
{
	return base + (uint64_t)((r >> 3) * sb_cols + (c >> 3)) * VP9_MV_SB_BYTES;
}

static void mv_start(void)
{
	pf_r = pf_c = -1;
	mvout_cur = 0;
	P.sb_prev = mvin[0];
	P.sb_cur = mvout[0];
}

/* the superblock (r, c) of a tile [col0, col1) x [.., row1) starts: its previous-frame vectors, the next ones' fetch */
static void sb_begin_io(int r, int c, int col0, int col1, int row1)
{
	uint32_t t0;
	int buf, nr, nc;

	if (!P.h.use_prev_frame_mvs)
		return;
	t0 = spu_read_decrementer();
	if (pf_r == r && pf_c == c) {
		buf = pf_buf;
	} else {
		buf = pf_buf ^ 1;
		wait_tags(1u << (TAG_MVIN + buf));
		mfc_get(mvin[buf], mv_sb_ea(job.mv_ea[mv_cur ^ 1], r, c), VP9_MV_SB_BYTES, TAG_MVIN + buf, 0, 0);
	}
	wait_tags(1u << (TAG_MVIN + buf));
	P.sb_prev = mvin[buf];
	nr = r;
	nc = c + 8;
	if (nc >= col1) {
		nc = col0;
		nr = r + 8;
	}
	if (nr < row1) {
		pf_buf = buf ^ 1;
		wait_tags(1u << (TAG_MVIN + pf_buf));
		mfc_get(mvin[pf_buf], mv_sb_ea(job.mv_ea[mv_cur ^ 1], nr, nc), VP9_MV_SB_BYTES, TAG_MVIN + pf_buf, 0, 0);
		pf_r = nr;
		pf_c = nc;
	} else {
		pf_r = pf_c = -1;
	}
	result.ticks_wait_mv += t0 - spu_read_decrementer();
}

/* the superblock is done: in inter frames its vectors go out for the next frame */
static void sb_end_io(int r, int c)
{
	uint32_t t0;

	if (P.h.frame_type == KEY_FRAME || P.h.intra_only)
		return;
	t0 = spu_read_decrementer();
	mfc_put(mvout[mvout_cur], mv_sb_ea(job.mv_ea[mv_cur], r, c), VP9_MV_SB_BYTES, TAG_MVOUT + mvout_cur, 0, 0);
	mvout_cur ^= 1;
	wait_tags(1u << (TAG_MVOUT + mvout_cur));
	P.sb_cur = mvout[mvout_cur];
	result.ticks_wait_mv += t0 - spu_read_decrementer();
}

/* ---- where every superblock row of a tile starts in the records (job.rowoff_ea): the pixel stage takes the records
   superblock row by row, every row tile by tile, so that a frame's rows become final from the top ---------------- */

static int row_tile = -1;                   /* the tile whose rows rowbuf holds; -1: none */

static void rows_flush(void)
{
	if (row_tile >= 0 && row_tile < VP9_RES_TILES && job.rowoff_ea && out_send) {
		mfc_put(rowbuf, job.rowoff_ea + (uint64_t)row_tile * VP9_ROWOFF_TILE, VP9_ROWOFF_TILE, TAG_ROWS, 0, 0);
		wait_tags(1u << TAG_ROWS);          /* once a tile: rowbuf is free again */
	}
	row_tile = -1;
}

/* the superblock (r, c) of a tile [col0, col1) starts; at col0 a superblock row does */
static void sb_begin_hook(int r, int c, int col0, int col1, int row1)
{
	if (c == col0 && (r >> 3) < VP9_ROWOFF_TILE / 4)
		rowbuf[r >> 3] = out_sent + (uint32_t)(P.ow - obuf[ocur]);
	sb_begin_io(r, c, col0, col1, row1);
}

static void tile_begin_io(int tr, int tc)
{
	rows_flush();
	row_tile = tr * (1 << P.h.log2_tile_cols) + tc;
	if (result.ntiles < VP9_RES_TILES) {
		result.tile_idx[result.ntiles] = (uint16_t)(tr * (1 << P.h.log2_tile_cols) + tc);
		result.tile_off[result.ntiles] = out_sent + (uint32_t)(P.ow - obuf[ocur]);
	}
	result.ntiles++;
}

/* ---- the parser, with these hooks ------------------------------------------------------------------------ */

#define VP9_SRC_BYTE(s, pos)                     src_byte(pos)
#define SRC_PARAM
#define SRC_PASS(b)
#define SRC_AT(pos)                              src_byte(pos)
#define SRC_BE32(b, pos)                         src_be32(pos)
#define VP9_OUT_ROOM(p, n)                       do { if ((p)->ow >= out_half_end) out_switch(); } while (0)
#define VP9_OUT_ROOM_AT(p, w, n)                 do { if ((w) >= out_half_end) { (p)->ow = (w); out_switch(); (w) = (p)->ow; } } while (0)
#define VP9_TILE_BEGIN(p, tr, tc)                tile_begin_io(tr, tc)
#define VP9_SB_BEGIN(p, r, c, col0, col1, row1)  sb_begin_hook(r, c, col0, col1, row1)
#define VP9_SB_END(p, r, c)                      sb_end_io(r, c)
#define VP9_PREV_MV(p, r, c)                     (&(p)->sb_prev[((r) & 7) * 8 + ((c) & 7)])
#define VP9_CUR_MV(p, r, c)                      (&(p)->sb_cur[((r) & 7) * 8 + ((c) & 7)])
#define VP9_SWAP_MVS(p)                          (mv_cur ^= 1)
#define VP9_NOINLINE                             __attribute__((noinline))
/* the blocks' time split into mode info, transform data and the rest (result.ticks_modes, _tokens, _rest): four
   decrementer reads and three sums in memory a block - about 0.7 % of Elden's entropy time in the SPU emulator
   (entropie-5). Only in the measurement builds now (-DVP9_BLOCK_TICKS, VP9_DIAG, VP9_COEF_TICKS); without, those three
   are 0 (EFAST's "partitions and DMA" is then the tiles' whole time) and vp9_parse.c's VP9_TICKS() is 0 */
#if defined(VP9_BLOCK_TICKS) || defined(VP9_DIAG) || defined(VP9_COEF_TICKS)
#define VP9_TICKS()                              spu_read_decrementer()
#endif

#include "vp9_tables.c"
#ifdef VP9_PB_BUILD
#include "vp9_parse_pb.c"                   /* vp9_parse.c with measured branch probabilities (tools/pb_profile.sh) */
#else
#include "vp9_parse.c"
#endif
/* the micro benchmark of 3.2x (synthetic kernels of the old coefficient loop): only with -DVP9_MICRO - it keeps 9 KB
   of tables in the local store that the reader no longer uses */
#ifdef VP9_MICRO
#define VP9_BENCH_NOW() spu_read_decrementer()
#include "vp9_microbench.h"
static vp9_bench_result micro_result;

static void run_micro(void)
{
 if(job.out_cap < sizeof(micro_result)) { result.status=RES_BAD_JOB; return; }
 /* All source bytes are resident: any input DMA wait would invalidate this probe. */
 src_lo=0;src_hi=4096;src_size=4096;src_next=1;
 bench_run(&P,ring,obuf[0],job.pad1,&micro_result);
 mfc_put(&micro_result,job.out_ea,sizeof(micro_result),TAG_OUT,0,0);
 wait_tags(1u<<TAG_OUT);
 result.out_bytes=sizeof(micro_result);
 result.status=result.ticks_wait_in ? RES_BAD_JOB : RES_OK;
}
#else
static void run_micro(void)
{
	result.status = RES_BAD_JOB;
}
#endif

/* ---- two SPUs on a frame: the counts ----------------------------------------------------------------------- */

/* The two SPUs leave a frame together: each says that it is done with the frame's tile columns and waits for the
   other. With counts: they swap what they counted on the way (backward adaptation). Without (a stream with
   frame_parallel_decoding_mode or error_resilient_mode, as YouTube's): only the meeting. It is needed all the same -
   the next frame reads this frame's motion vectors, which both SPUs write, and tile_claim's counter is one per frame.
   3.42 and before skipped it without counts: one SPU then began the next frame while the other still took columns
   of this one, tile_claim's counter was set back and a column was parsed twice (VP9_E_TILE_OVERREAD) */
static int xchg_counts(int counts)
{
	const uint32_t me = job.part, other = me ^ 1, half = (job.fseq & 1) * 2 * VP9_XCHG_STRIDE;
	const uint64_t flags = job.xchg_ea + 4 * VP9_XCHG_STRIDE;
	const uint32_t t0 = spu_read_decrementer();
	uint32_t *a = (uint32_t *)&P.counts;
	const uint32_t *b = (const uint32_t *)&other_counts;
	uint32_t i;

	if (counts)
		mfc_put(&P.counts, job.xchg_ea + half + me * VP9_XCHG_STRIDE, sizeof(vp9_counts), TAG_XCHG, 0, 0);
	flagbuf[0] = job.fseq;
	mfc_putf(flagbuf, flags + me * 128, 16, TAG_XCHG, 0, 0);       /* fenced: after the counts */
	wait_tags(1u << TAG_XCHG);
	for (;;) {
		mfc_get(flagbuf + 32, flags + other * 128, 16, TAG_XCHG, 0, 0);
		wait_tags(1u << TAG_XCHG);
		if ((int32_t)(flagbuf[32] - job.fseq) >= 0)
			break;
		if (t0 - spu_read_decrementer() > XCHG_TIMEOUT_TICKS)
			return -1;
	}
	if (counts) {
		wait_tags(15u << TAG_RING);         /* (no chunk fetched ahead may land in the ring after this) */
		src_lo = src_hi = 0;                /* ... and what the ring held is gone */
		mfc_get(&other_counts, job.xchg_ea + half + other * VP9_XCHG_STRIDE, sizeof(vp9_counts), TAG_XCHG, 0, 0);
		wait_tags(1u << TAG_XCHG);
		for (i = 0; i < sizeof(vp9_counts) / 4; i++)
			a[i] += b[i];
	}
	result.ticks_xchg = t0 - spu_read_decrementer();
	return 0;
}

/* ---- JOB_STRESS: memory traffic for the sound test ----------------------------------------------------- */

/* reads and writes data_size bytes at data_ea in 4 KB pieces, 8 in flight (the ring and the record buffers), until the
   word at xchg_ea is not 0 (checked every 256 KB) */
static void run_stress(void)
{
	uint8_t *buf[8] = { ring, ring + 4096, ring + 8192, ring + 12288, obuf[0], obuf[0] + 4096, obuf[1], obuf[1] + 4096 };
	const uint32_t chunks = job.data_size / 4096;
	uint32_t n = 0, k;
	uint64_t moved = 0;

	if (chunks < 8) {
		result.status = RES_BAD_JOB;
		return;
	}
	for (;;) {
		for (k = 0; k < 8; k++) {
			const uint64_t ea = job.data_ea + (uint64_t)((n + k) % chunks) * 4096;

			wait_tags(1u << (16 + k));
			if ((n / 8) & 1)
				mfc_put(buf[k], ea, 4096, 16 + k, 0, 0);
			else
				mfc_get(buf[k], ea, 4096, 16 + k, 0, 0);
		}
		n += 8;
		moved += 8 * 4096;
		if ((n & 63) == 0) {
			mfc_get(flagbuf, job.xchg_ea, 16, TAG_XCHG, 0, 0);
			wait_tags(1u << TAG_XCHG);
			if (flagbuf[0])
				break;
		}
	}
	wait_tags(0xFFu << 16);
	result.stress_mb = (uint32_t)(moved >> 20);
	result.status = RES_OK;
}

/* ---- two SPUs on a frame: the tile columns ------------------------------------------------------------------- */

static uint32_t claimbuf[32] __attribute__((aligned(128)));

/* the next tile column number for this SPU: a counter both SPUs share, per frame (fseq), in the 128 bytes after the
   exchange's flags; the reservation (getllar / putllc) makes the increment atomic */
static __attribute__((noinline)) int tile_claim(void)
{
	const uint64_t ea = job.xchg_ea + 4 * VP9_XCHG_STRIDE + 256;
	uint32_t k;

	do {
		mfc_getllar(claimbuf, ea, 0, 0);
		(void)mfc_read_atomic_status();
		__asm__ __volatile__("" ::: "memory");
		if (claimbuf[0] != job.fseq) {      /* this frame's first claim */
			claimbuf[0] = job.fseq;
			claimbuf[1] = 0;
		}
		k = claimbuf[1]++;
		__asm__ __volatile__("" ::: "memory");
		mfc_putllc(claimbuf, ea, 0, 0);
	} while (mfc_read_atomic_status() & MFC_PUTLLC_STATUS);   /* the other SPU came between: again */
	return (int)k;
}

/* ---- a job ------------------------------------------------------------------------------------------------- */

static void run_job(void)
{
	uint32_t t0, t1;
	int r, xchg_ok = 1;

	if (job.flags & JOB_RESET) {
		vp9_parser_init(&P);
		mv_cur = 0;
	}
	src_start(job.data_ea, job.data_size);
	out_ea = job.out_ea;
	out_cap = job.out_cap;
	out_send = !(job.flags & JOB_NO_OUTPUT);
	out_start();
	mv_start();
	t0 = spu_read_decrementer();
	r = parse_headers(&P, job.frame_size);
	t1 = spu_read_decrementer();
	result.ticks_headers = t0 - t1;
	if (r == 0) {
		const vp9_header *h = &P.h;
		const int tc = 1 << h->log2_tile_cols;

		sb_cols = h->sb64_cols;
		if ((uint32_t)(h->sb64_rows * h->sb64_cols) * VP9_MV_SB_BYTES > job.mv_bytes) {
			r = fail(&P, VP9_E_NO_MEMORY, h->sb64_rows, h->sb64_cols);
		} else {
			if (job.parts == 2 && tc << h->log2_tile_rows <= VP9_RES_TILES) {
				r = parse_tiles(&P, job.frame_size, 0, 0, tile_claim);   /* the columns as the two SPUs get free */
			} else {
				const int split = job.parts == 2 ? tile_split_col(&P, job.frame_size) : tc;

				r = parse_tiles(&P, job.frame_size, job.part ? split : 0, job.part ? tc : split, NULL);
			}
			rows_flush();
			wait_tags(3u << TAG_MVOUT | 3u << TAG_MVIN);
		}
		t0 = spu_read_decrementer();
		result.ticks_tiles = t1 - t0;
		if (job.parts == 2)
			xchg_ok = xchg_counts(P.count_enabled) == 0;   /* also after an error: the other SPU waits for this one */
		t1 = spu_read_decrementer();
		if (r == 0 && xchg_ok)
			finish_frame(&P);
		result.ticks_finish = t1 - spu_read_decrementer();
	}
	out_finish();
	wait_tags(15u << TAG_RING);
	result.out_bytes = out_sent;
	result.blocks = P.blocks;
	result.tx_blocks = P.tx_blocks;
	result.coefs = P.coefs;
	result.ticks_modes = P.tk_modes;
	result.ticks_tokens = P.tk_tokens;
	result.ticks_rest = P.tk_rest;
	result.frame_type = (uint32_t)P.h.frame_type;
	result.show_frame = (uint32_t)P.h.show_frame;
	result.show_existing = (uint32_t)P.h.show_existing_frame;
	result.intra_only = (uint32_t)P.h.intra_only;
	result.width = (uint32_t)P.h.width;
	result.height = (uint32_t)P.h.height;
	result.slack_max = (uint32_t)P.tile_slack_bits_max;
	{
		const vp9_header *h = &P.h;
		int k;

		result.lf_level = (uint8_t)h->lf_level;
		result.lf_sharpness = (uint8_t)h->lf_sharpness;
		result.lf_delta_enabled = (uint8_t)h->lf_delta_enabled;
		result.lossless = (uint8_t)h->lossless;
		for (k = 0; k < 4; k++)
			result.lf_ref_deltas[k] = (int8_t)h->lf_ref_deltas[k];
		result.lf_mode_deltas[0] = (int8_t)h->lf_mode_deltas[0];
		result.lf_mode_deltas[1] = (int8_t)h->lf_mode_deltas[1];
		for (k = 0; k < 3; k++)
			result.ref_frame_idx[k] = (uint8_t)h->ref_frame_idx[k];
		result.refresh_frame_flags = (uint8_t)h->refresh_frame_flags;
		result.existing_idx = (uint8_t)h->existing_idx;
	}
	result.error = (uint32_t)P.error;
	result.error_a = (uint32_t)P.error_a;
	result.error_b = (uint32_t)P.error_b;
	result.status = r < 0 ? RES_PARSE_ERROR : !xchg_ok ? RES_XCHG_TIMEOUT : out_full ? RES_OUT_FULL : RES_OK;
}

/* crt1 does not clear .bss and the local store holds what ran before (RPCS3 starts with zeros, the console does not):
   clear it, and the unused stack below this frame, before anything relies on zeros */
#ifdef __SPU__
extern char __bss_start[], _end[];

static __attribute__((noinline)) void clear_local_store(void)
{
	char *top = (char *)__builtin_frame_address(0) - 4096;

	memset(__bss_start, 0, (size_t)(_end - __bss_start));
	if (top > _end)
		memset(_end, 0, (size_t)(top - _end));
}
#else
static void clear_local_store(void)         /* the Mac simulations: statics start as zeros there */
{
}
#endif

int main(uint64_t arg1, uint64_t arg2, uint64_t arg3, uint64_t arg4)
{
	uint32_t done, answer = 0;

	(void)arg1;
	(void)arg2;
	(void)arg3;
	(void)arg4;
	clear_local_store();
	/* on the console the decrementer only runs once written (TEE PS3 Live, 2026-11-04) */
	spu_write_decrementer(0xFFFFFFFFu);
	done = spu_read_decrementer();
	for (;;) {
		uint32_t ea = spu_read_in_mbox(), start, end;

		if (ea == 0)
			break;
		start = spu_read_decrementer();
		mfc_get(&job, ea, sizeof(job), TAG_JOB, 0, 0);
		wait_tags(1u << TAG_JOB);
		memset(&result, 0, sizeof(result));
		if (job.data_ea % 128 || job.out_ea % 128 || job.data_size % 16 || job.data_size < job.frame_size ||
		    job.mv_ea[0] % 128 || job.mv_ea[1] % 128 || job.parts < 1 || job.parts > 2 || job.part >= job.parts) {
			result.status = RES_BAD_JOB;
		} else if (job.flags & JOB_MICRO) {
			run_micro();
		} else if (job.flags & JOB_STRESS) {
			run_stress();
		} else {
			run_job();
		}
		end = spu_read_decrementer();
		result.ticks_total = start - end;          /* the decrementer counts down */
		result.ticks_idle = done - start;
		result.ticks_answer = answer;
		result.seq = job.seq;
		mfc_put(&result, job.result_ea, sizeof(result), TAG_JOB, 0, 0);
		wait_tags(1u << TAG_JOB);
		/* thrown, not sent: send_event would wait for lv2's reply in the inbound mailbox */
		spu_thread_throw_event(VP9_EVENT_PORT, VP9_ANSWER(job.seq, result.status), result.out_bytes);
		done = spu_read_decrementer();
		answer = end - done;
	}
	spu_thread_exit(0);
	return 0;
}
