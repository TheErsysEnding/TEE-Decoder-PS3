/* The VP9 test on the console - see test.h. SPU thread setup as in TEE CABAC SPU Test.

   Per stream (all frames, hidden ones too, in decode order - every frame needs the probabilities of the one before):
     decode  (stage 5, always) the whole decoder on 6 SPEs: the entropy stage on SPUs 0 and 1 (half the tile columns
             each), the pixel stage (its own program, spu_pixel) on SPUs 2..5, a frame each, up to 4 frames at once
             (a frame's windows wait for the rows of its references that are not final yet). Twice: a check run with
             one pixel SPU (the records against the Mac's, every shown picture's MD5 against ffmpeg's from
             <stream>.framemd5) and a timing run with all four (no checks on the PPU: wall clock; every frame's pixel
             checksum against the check run's, which catches what four SPUs at once would get wrong)
   With a file ENTROPY in the stream folder also the entropy runs of stage 3:
     A  1 SPE, records sent, every frame's records hashed against the Mac's
     B  1 SPE, records not sent (what sending them costs)
     C  2 SPEs, half the tile columns each, counts swapped per frame, records checked as in A
     D  the PPU, the first frames, the same C code without the SPU's hooks, checked as in A
   With a file SOUND the sound test (1.1) runs first. limit.txt: decode only the first N frames of every stream.
   Timing is the SPU decrementer from taking a job to its answer. */
#include "test.h"

#include <malloc.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <ppu-asm.h>
#include <ppu-lv2.h>
#include <ppu-types.h>
#include <lv2/sysfs.h>
#include <lv2/systime.h>
#include <sys/event_queue.h>
#include <sys/file.h>
#include <sys/spu.h>
#include <sys/systime.h>
#include <sys/thread.h>

#include "audio_test.h"
#include "tv9_test.h"
#include "log.h"
#include "md5.h"
#include "screen.h"
#include "spu_bin.h"
#include "spu_pixel_bin.h"
#include "vp9_dec.h"
#include "vp9_job.h"
#include "vp9_bench.h"
#include "vp9_bench_expected.h"
#include "vp9_pix_job.h"
#include "rsx_mc.h"
#include "tv9_plat.h"

#define TEST_VERSION  "4.28"
#define STREAM_DIR    TEE_LOG_DIR "/streams"

static uint64_t ppu_wait_us, ppu_w0;           /* run_pipe: the PPU's time waiting for SPU answers */
static int ppu_rc;
static const char *run_end = "ABORTED";     /* the log's last line, TEEVP9 RUN END: OK / CHECKS FAILED / INCOMPLETE / CANCELLED */
#define STREAM_DIR2   "/dev_hdd0/game/TEEVP9SP1/USRDIR/streams"   /* RPCS3 empties /dev_hdd0/tmp at boot */
#define MAX_STREAMS   16
#define MAX_SPUS      6              /* at most: all 6 for the sound test's memory load (never more: 6 is the limit) */
#define VP9_SPUS      2              /* the entropy runs use the first two */
#define PIX_SPU       2              /* the pixel stage's first SPU (the spu_pixel program): SPUs 2..5 */
#define NPIX          4              /* pixel SPUs: 2 entropy + 4 pixel = 6, the limit */
#define NFB           11             /* frame buffers: the references (3-4 in these streams), 4 being decoded, shown ones
                                        (a run may use fewer: pipe_st.nfb) */
#define NREC          7              /* records in superblock-row order: the pixel jobs running and ready (pipe_st.ntask) */
#define REC_CAP       (5u << 20)     /* one frame's records (the largest key frame of these streams: 4.6 MB) */
#define STRESS_BYTES  (4u << 20)     /* per SPU, streamed in and out during the sound test */
#define SPU_PRIO      100
#define DEPTH         3              /* frames queued per entropy SPU, at most (pipe_st.depth) */
#define OUT_CAP       out_cap        /* per SPU and slot: one frame's records (the largest key frame: 4.6 MB); with RSX
                                        4.5 MB (the hard clips' largest frame: 5.1 MB over both SPUs; memory is short) */
#define MV_BYTES      mv_bytes       /* the vector buffers: 40 x 40 superblocks, more for a larger stream (list_streams) */
#define WAIT_US       3000000        /* no frame takes this long: an SPU that does not answer is lost */
#define PIX_WAIT_US   10000000       /* a pixel job may wait for its references' rows too */
#define WAIT_US_RPCS3 300000000      /* RPCS3 first translates the SPU program, which takes a while */
#define PPU_FRAMES    120            /* the PPU parses the first frames */
#define PPU_CAP       (8u << 20)
#define MD5_PICS      60             /* the check run's MD5s: the first pictures (the PPU takes ~0.1 s a picture); the
                                        checksums cover every frame */

typedef struct {
	uint8_t *data;                   /* the frame, 128-aligned, zero padded to a multiple of 16 */
	uint32_t size, padded;
	int has_ref, ref_type, ref_show;
	uint32_t ref_bytes, ref_hash, ref_blocks;
	uint32_t ticks, ticks_noout, ticks2[2];
	uint32_t wait_in, wait_out, wait_mv, t_headers, t_tiles, t_finish, xchg2[2];
	uint32_t out_bytes, blocks, tx_blocks, coefs;
	int type, show, ok, ok_noout, ok2;
	float ppu_ms;
	/* stage 4 */
	int decoded, md5_ok;
	uint32_t dec_e, p_total, p_pass[3], p_inter, p_intra, p_resid, p_wref, p_wrec, p_wio, p_lfm, p_blocks, p_windows, p_slow, p_pref, p_lf;
	uint32_t p_lfe, p_lf4, p_lf8, p_lf16, p_lftr, p_plan, p_coef, p_next, p_pairs, p_full, p_issue;
	uint32_t p_head, p_txw, p_mask, p_sbb, p_row, p_txl;
	uint32_t p_wrsx, p_pred, p_rsxb;         /* PIXJ_RSX_PRED: waiting for the RSX's rows, fetching predictions; blocks */   /* PIX_DETAIL_TIMERS: pass 1 split further (see pix_result) */
	/* stage 5: the pipeline on 6 SPEs (the timing run's numbers) */
	uint32_t m_csum[4];              /* the check run's pixel checksum */
	uint32_t m_crow[PIX_CSUM_ROWS], m_ccol[PIX_CSUM_COLS];   /* ... its parts per superblock row and column */
	uint64_t m_hash;                 /* ... and a hash over the finished frame's visible pixels in memory */
	int m_csum_ok, m_spu, m_fb;      /* the timing run's checksum is the check run's; the pixel SPU; the frame buffer */
	uint32_t m_e1, m_e2, m_wprog;    /* entropy ticks of the two SPUs; pixel ticks waiting for reference rows */
	uint32_t m_et[2][6];             /* per entropy SPU: tiles, count swap, adaptation; in the blocks: modes, tokens, rest */
	uint32_t m_ew[2][3];             /* entropy DMA waits: input, output records, motion vectors */
	uint32_t m_alone;                /* pixel ticks in the check run (one pixel SPU, nothing else decoding pixels) */
	double m_e_end, m_p_start, m_p_end;   /* ms after the run's start: entropy answered, pixel job sent, answered */
	int m_split, m_spu2;             /* split over two pixel SPUs (reconstruction, filter); the filtering one */
	uint32_t m_b_total, m_b_wait;    /* the filtering job's ticks, and those it waited for the reconstruction */
	double m_b_start;                /* ms after the run's start: the filtering job sent */
	uint32_t p_lfwait;               /* pass 2's DMA waits */
	int m_tiles;                     /* split by tile columns over two pixel SPUs (left half on m_spu, right on m_spu2) */
	int m_seam;                      /* ... at this superblock column */
	uint32_t m_na, m_nb;             /* ... the halves' records, bytes */
	uint32_t m_whalf;                /* a split frame's jobs: ticks waiting for each other */
} frame;

static sysSpuImage image, pix_image;
static sys_spu_group_t groups[MAX_SPUS];
static sys_spu_thread_t threads[MAX_SPUS];
static sys_event_queue_t queue;
static int started, hung;
static int micro_bad, micro_ready;
static vp9_job micro_job;
static vp9_result micro_status;
static vp9_bench_result micro_output;
static uint32_t micro_ticks[2][VP9_BENCH_CASES][VP9_BENCH_REPEATS];
static const char *micro_names[VP9_BENCH_CASES] = {
 "Schleife + Eingabe", "Bit: variable Chance", "Bit: gleiche Chance",
 "Kontext + Tabelle 4x4", "Kontext + Tabelle 8x8", "Kontext + Tabelle 16x16",
 "Kontext + Tabelle 32x32", "Zaehler: zwei Updates"
};
static vp9_job jobs[MAX_SPUS][DEPTH];
static vp9_result results[MAX_SPUS][DEPTH];
static uint8_t *outmem[MAX_SPUS][DEPTH];
static uint8_t *stress_mem[MAX_SPUS];
static uint32_t *stress_flag;
static vp9_job stress_jobs[MAX_SPUS];
static vp9_result stress_results[MAX_SPUS];
static int stress_running;
static uint64_t stress_t0;
static uint8_t *mvmem[2], *xchgmem;
static double tb_mhz;
static uint32_t seq, fseq;
static volatile int done_flag, cancel_flag, autoquit_flag;
static int nomem_flag;                   /* a stream found no memory for its frame buffers: the run ends there (3.73: the
                                            next stream ran with what was left and stood still in its check run) */
static int frame_limit, sound_bad, entropy_runs, sound_run, dump_run, nstart = PIX_SPU + NPIX;
/* what the application can still allocate (lv2's count; the heap's own free blocks are not in it) */
static unsigned user_memory_left(void)
{
	struct {
		u32 total, avail;
	} mem = { 0, 0 };

	lv2syscall1(352, (u64)(uintptr_t)&mem);
	return (unsigned)mem.avail;
}

/* (3.76) for the module test's log */
unsigned tv9_user_memory_left(void)
{
	return user_memory_left();
}

/* the decoder's platform layer logs here (rsx_mc.c's lines, outside the building block's own runs) */
static void plat_log(const char *line)
{
	log_line("%s", line);
}

static int modul_run;                    /* a file MODUL: the streams through the building block tee_vp9, nothing else */
static int show_run;                     /* a file SHOW: ... with the pictures shown by the RSX, timing and check passes */
static int soundbg_run, soundbg_late;    /* a file SOUNDBG; frames of sound done more than 100 ms after their time */
/* a file EFAST: per stream only the entropy stage on its two SPEs - every frame's records against the Mac's, and the
   stage's times (a quick measurement for work on the parser: 20 s a stream, no pixel stage) */
static int efast;
/* a file EPPU (with EFAST): then also the same frames through the parser on the PPU, alone and with a second PPU thread
   busy beside it - could the PPU take a share of the entropy work (TEE, 28 Nov 2026)? */
static int eppu;
static double eacc[2][6];                /* run C, per SPU: ticks of tiles, count swap, adaptation, modes, tokens, rest */
static int rsx_flag;                     /* a file RSX in the stream folder: inter prediction by the RSX in the first tile
                                            check run and the first timing run (rsx_mc.c) */
static int rsx_ok;                       /* ... and rsx_mc is set up for the current frame size */
static int rsx_run;                      /* ... and this run uses it */
static int rsx_hunt;                     /* a file RSXHUNT<n>: only the 1080p streams, no tile check runs, and n timing runs with
                                            the RSX (compact vertices), by turns with and without the row flush, the pixel SPUs
                                            reading every row's first two superblocks twice (PIXJ_RSX_REREAD) */
static uint32_t rsx_sizes_run;           /* ... the block sizes the RSX predicts in this run (0: all; rsx_mc_sizes) */
/* rsx_auto_run (3.48): how much of a frame's inter prediction the RSX gets is found by trying. The levels are ordered
   by the RSX's load; what counts is the pixel SPUs' time for a frame (both jobs, their waits for the RSX's rows
   included): the frames a second follow it while the pixel SPUs are the pipeline's slowest part. (3.46 / 3.47 held the
   SPUs' wait for the rows in a band; with the blocks of two references that left the RSX overloaded: no level below
   helped.) */
static int rsx_auto_run;
#define RSX_LEVELS  7
#define RSX_EPOCH   12                   /* frames a level is measured over */
static const struct {
	uint32_t sizes, sizes2;              /* block sizes with one reference / with two (rsxmc_geom.sizes, sizes2) */
	int two;
} rsx_lv[RSX_LEVELS] = {
	{ 0, 0, 0 },                         /* 0: nothing - the frame runs without the RSX */
	{ 0x1E00, 0, 0 },                    /* 1: one reference, from 32x32 on */
	{ 0x1FC0, 0, 0 },                    /* 2: ... from 16x16 on */
	{ 0x1FFF, 0, 0 },                    /* 3: ... all sizes */
	{ 0x1FFF, 0x1E00, 1 },               /* 4: and two references from 32x32 on */
	{ 0x1FFF, 0x1FC0, 1 },               /* 5: ... from 16x16 on */
	{ 0x1FFF, 0x1FFF, 1 } };             /* 6: everything */
static int rsx_two_run;                  /* this run: the RSX module is set up for blocks with two references */
static int rsx_strips_run;               /* this run: the prediction surface in cells of 192 x 32 (rsx_mc_strips, PIXJ_RSX_STRIPS) */
_Static_assert(PIX_STRIP_W == RSXMC_STRIP_W && PIX_STRIP_H == RSXMC_STRIP_H,
               "the pixel SPU's and the rectangle builder's cells are the same");
static int rsx_best, rsx_level;          /* the level held; the level new frames get (the held one, or a neighbour on trial) */
static int rsx_lv_max;
static double rsx_ep_ms, rsx_best_ms;    /* this epoch's sum of SPU ms; the held level's last epoch (ms a frame) */
static int rsx_ep_n, rsx_epoch, rsx_next_try[2], rsx_backoff[2], rsx_dir_last, rsx_moves;   /* [0] down, [1] up */
static uint32_t rsx_level_n[RSX_LEVELS]; /* frames of this run at each level */

static int rsx_phase, rsx_trial;         /* 0 the held level; 1 the level rsx_trial on trial; 2 the held level again, then
                                            the verdict */
static double rsx_ms_a, rsx_ms_b;        /* the held level's epoch before the trial; the trial's */

/* RSX_EPOCH frames of the level in use are done: their mean is ms a frame. A neighbour level is tried between two
   epochs of the held level (3.54; 3.48 - 3.53 compared it with the epoch before only, and a scene that got easier
   during the trial looked like a gain: the level then wandered, 53 % of blizzard's frames ran below its best one).
   It is taken when its epoch was at least 1.5 % faster than the better of the two around it, and the same direction
   is tried again next; one that was not makes its direction wait twice as long as before (2, 4, .. 32 epochs) */
static void rsx_epoch_end(double ms)
{
	rsx_epoch++;
	if (rsx_phase == 1) {
		rsx_ms_b = ms;
		rsx_level = rsx_best;
		rsx_phase = 2;
		return;
	}
	if (rsx_phase == 2) {
		const int d = rsx_trial > rsx_best;
		const double a = rsx_ms_a < ms ? rsx_ms_a : ms;

		rsx_phase = 0;
		if (rsx_ms_b < a * 0.985) {
			rsx_best = rsx_level = rsx_trial;
			rsx_best_ms = rsx_ms_b;
			rsx_backoff[d] = 2;
			rsx_next_try[d] = rsx_epoch + 1;
			if (rsx_next_try[!d] < rsx_epoch + 4)
				rsx_next_try[!d] = rsx_epoch + 4;
			rsx_dir_last = !d;              /* (d is asked first again) */
			rsx_moves++;
			return;                         /* (the next epoch is the new level's) */
		}
		rsx_backoff[d] = rsx_backoff[d] >= 16 ? 32 : rsx_backoff[d] * 2;
		rsx_next_try[d] = rsx_epoch + rsx_backoff[d];
	}
	rsx_best_ms = rsx_ms_a = ms;            /* (an epoch of the held level) */
	for (int i = 0; i < 2; i++) {
		const int d = rsx_dir_last ^ 1 ^ i, l = rsx_best + (d ? 1 : -1);

		if (l >= 0 && l <= rsx_lv_max && rsx_next_try[d] <= rsx_epoch) {
			rsx_trial = rsx_level = l;
			rsx_phase = 1;
			rsx_dir_last = d;
			return;
		}
	}
}
static int rsx_marker_run;               /* ... the pixel SPUs wait for the RSX's markers in main memory, not for its labels */
static int rsx_reread_run;               /* ... this run sets PIXJ_RSX_REREAD */
static int rsx_check_run;                /* ... with PIXJ_RSX_CHECK (the pixel SPUs read every superblock's predictions twice) */
static uint32_t rsx_chk_n, rsx_chk_bad;  /* ... the run's counts */
static uint64_t rsx_cmp_blocks, rsx_cmp_bad, rsx_cmp_bytes;
static uint32_t out_cap = 6u << 20;
static uint32_t mv_bytes = 40 * 40 * VP9_MV_SB_BYTES;   /* (3.76) MV_BYTES */
static uint32_t pix_flags;              /* added to every pixel job: PIXJ_C_MC / PIXJ_C_LPF (self-test, or files C_MC / C_LPF) */
static int lf_old_file;                  /* a file LF_OLD: (no effect since version 2 is the only SIMD loop filter left) */
static int lf_ver;                       /* the loop filter version the self-test picked (0: libvpx's C) */
static double split_ms = 8.0;            /* a file SPLIT<n>: the rule splits a big frame when the last one's loop filter and
                                            borders took at least n ms */
static const char *stream_dir = STREAM_DIR;

int test_done(void)
{
	return done_flag;
}

int test_autoquit(void)
{
	return autoquit_flag;
}

void test_cancel(void)
{
	cancel_flag = 1;
}

/* ---- SPUs --------------------------------------------------------------------------------------------- */

static int spus_start(void)
{
	sys_event_queue_attr_t qattr = { SYS_EVENT_QUEUE_FIFO, SYS_EVENT_QUEUE_PPU, "teevp9" };
	sysSpuThreadAttribute tattr = { "teevp9", 6 + 1, SPU_THREAD_ATTR_NONE };
	sysSpuThreadArgument arg = { 0, 0, 0, 0 };
	s32 rc;

	tb_mhz = (double)sysGetTimebaseFrequency() / 1e6;
	rc = sysSpuInitialize(nstart, 0);
	log_line("sysSpuInitialize(%d, 0) = 0x%08x", nstart, (unsigned)rc);
	if (sysSpuImageImport(&image, spu_bin, 0) != 0 || sysSpuImageImport(&pix_image, spu_pixel_bin, 0) != 0)
		return -1;
	if (sysEventQueueCreate(&queue, &qattr, SYS_EVENT_QUEUE_KEY_LOCAL, 32) != 0)
		return -1;
	mvmem[0] = memalign(128, MV_BYTES);
	mvmem[1] = memalign(128, MV_BYTES);
	xchgmem = memalign(128, VP9_XCHG_BYTES);
	if (!mvmem[0] || !mvmem[1] || !xchgmem)
		return -1;
	memset(xchgmem, 0, VP9_XCHG_BYTES);
	/* one group per SPU: the system can stop one now and then without stopping the others */
	for (int k = 0; k < nstart; k++) {
		char name[16];
		sysSpuThreadGroupAttribute gattr;

		snprintf(name, sizeof(name), "teevp9g%d", k);
		gattr.nsize = strlen(name) + 1;
		gattr.name = name;
		gattr.type = 0;
		memset(&gattr.option, 0, sizeof(gattr.option));
		rc = sysSpuThreadGroupCreate(&groups[k], 1, SPU_PRIO, &gattr);
		if (rc == 0)
			rc = sysSpuThreadInitialize(&threads[k], groups[k], 0, k >= PIX_SPU ? &pix_image : &image, &tattr, &arg);
		if (rc == 0)
			rc = sysSpuThreadConnectEvent(threads[k], queue, SPU_THREAD_EVENT_USER, k >= PIX_SPU ? PIX_EVENT_PORT : VP9_EVENT_PORT);
		if (rc == 0)
			rc = sysSpuThreadGroupStart(groups[k]);
		if (rc != 0) {
			log_line("SPU %d did not start: 0x%08x", k, (unsigned)rc);
			break;
		}
		if (k < VP9_SPUS) {
			for (int s = 0; s < DEPTH; s++)
				outmem[k][s] = memalign(128, OUT_CAP);
			if (!outmem[k][0] || !outmem[k][DEPTH - 1])
				break;
		}
		started++;
	}
	log_line("%d SPU threads running (one group each, priority %d), timebase %.3f MHz", started, SPU_PRIO, tb_mhz);
	return started > 0 ? 0 : -1;
}

static void spus_stop(void)
{
	u32 cause, status;

	for (int k = 0; k < started; k++) {
		if (hung)
			sysSpuThreadGroupTerminate(groups[k], 0);
		else
			sysSpuThreadWriteMb(threads[k], 0);
	}
	for (int k = 0; k < started; k++) {
		sysSpuThreadGroupJoin(groups[k], &cause, &status);
		sysSpuThreadDisconnectEvent(threads[k], SPU_THREAD_EVENT_USER, k >= PIX_SPU ? PIX_EVENT_PORT : VP9_EVENT_PORT);
		sysSpuThreadGroupDestroy(groups[k]);
		for (int s = 0; s < DEPTH && k < VP9_SPUS; s++)
			free(outmem[k][s]);
	}
	if (started) {
		sysEventQueueDestroy(queue, 0);
		sysSpuImageClose(&image);
		sysSpuImageClose(&pix_image);
	}
	started = 0;
}

/* the sound test's load: every started SPU streams STRESS_BYTES in and out until stress_stop() */
static void stress_start(void)
{
	if (!stress_flag) {
		stress_flag = memalign(128, 128);
		for (int k = 0; k < MAX_SPUS; k++)
			stress_mem[k] = memalign(128, STRESS_BYTES);
		if (!stress_flag)
			return;
	}
	stress_flag[0] = 0;
	__asm__ volatile("sync" ::: "memory");
	stress_running = 0;
	stress_t0 = sysGetSystemTime();
	for (int k = 0; k < started; k++) {
		vp9_job *j = &stress_jobs[k];

		if (!stress_mem[k] || k >= PIX_SPU)
			continue;                    /* the pixel SPUs run another program */
		memset(j, 0, sizeof(*j));
		j->seq = ++seq;
		j->flags = JOB_STRESS;
		j->data_size = STRESS_BYTES;
		j->data_ea = (uint64_t)(uintptr_t)stress_mem[k];
		j->parts = 1;
		j->xchg_ea = (uint64_t)(uintptr_t)stress_flag;
		j->result_ea = (uint64_t)(uintptr_t)&stress_results[k];
		__asm__ volatile("sync" ::: "memory");
		if (sysSpuThreadWriteMb(threads[k], (u32)(uintptr_t)j) == 0)
			stress_running++;
	}
}

static void stress_stop(void)
{
	sys_event_t ev;
	uint32_t mb = 0;
	double s;

	if (!stress_flag || !stress_running)
		return;
	stress_flag[0] = 1;
	__asm__ volatile("sync" ::: "memory");
	for (int k = 0; k < stress_running; k++)
		if (sysEventQueueReceive(queue, &ev, autoquit_flag ? WAIT_US_RPCS3 : WAIT_US) != 0) {
			log_line("sound test: an SPU of the memory load did not answer");
			hung = 1;
			break;
		}
	__asm__ volatile("sync" ::: "memory");
	s = (sysGetSystemTime() - stress_t0) / 1e6;
	for (int k = 0; k < started; k++)
		mb += stress_results[k].stress_mb;
	log_line("sound test: %d SPEs streamed %.1f GB/s in all (%u MB in %.2f s)", stress_running, s > 0 ? mb / 1024.0 / s : 0,
	         (unsigned)mb, s);
	stress_running = 0;
}

/* the records of frame f's answers (one per part), hashed in tile order */
static uint32_t records_hash(int nspu, int slot, uint32_t *bytes)
{
	uint32_t h = VP9_HASH_INIT, total = 0;

	if (nspu == 1) {
		*bytes = results[0][slot].out_bytes;
		return vp9_records_hash(h, outmem[0][slot], results[0][slot].out_bytes);
	}
	for (uint32_t t = 0; t < 64; t++) {
		int found = 0;

		for (int k = 0; k < nspu && !found; k++) {
			const vp9_result *r = &results[k][slot];
			const uint32_t n = r->ntiles < VP9_RES_TILES ? r->ntiles : VP9_RES_TILES;

			for (uint32_t i = 0; i < n; i++)
				if (r->tile_idx[i] == t) {
					const uint32_t a = r->tile_off[i], b = i + 1 < n ? r->tile_off[i + 1] : r->out_bytes;

					h = vp9_records_hash(h, outmem[k][slot] + a, b - a);
					total += b - a;
					found = 1;
					break;
				}
		}
	}
	*bytes = total;
	return h;
}

/* frames [0, n) on nspu SPUs (1: whole frames on SPU 0; 2: half the tile columns each), DEPTH frames in flight per
   SPU. Fills in the frames' ticks for the run (run 'A', 'B' or 'C'). Returns the wall time in microseconds, -1 if an
   SPU stopped answering. */
static int64_t run_frames(frame *fr, int n, int nspu, int run, int *bad)
{
	int next = 0, done = 0, ans[MAX_SPUS] = { 0 }, got[DEPTH] = { 0 };
	const uint32_t flags = run == 'B' ? JOB_NO_OUTPUT : 0;
	sys_event_t ev;
	uint64_t t0;

	*bad = 0;
	while (sysEventQueueReceive(queue, &ev, 1) == 0)
		;
	t0 = sysGetSystemTime();
	while (done < n && !cancel_flag) {
		while (next < n && next - done < DEPTH) {
			const int slot = next % DEPTH;

			fseq++;
			for (int k = 0; k < nspu; k++) {
				vp9_job *j = &jobs[k][slot];

				memset(j, 0, sizeof(*j));
				j->seq = ++seq;
				j->flags = flags | (next == 0 ? JOB_RESET : 0);
				j->frame_size = fr[next].size;
				j->data_size = fr[next].padded;
				j->data_ea = (uint64_t)(uintptr_t)fr[next].data;
				j->out_ea = (uint64_t)(uintptr_t)outmem[k][slot];
				j->out_cap = OUT_CAP;
				j->part = (uint32_t)k;
				j->parts = (uint32_t)nspu;
				j->fseq = fseq;
				j->mv_ea[0] = (uint64_t)(uintptr_t)mvmem[0];
				j->mv_ea[1] = (uint64_t)(uintptr_t)mvmem[1];
				j->xchg_ea = (uint64_t)(uintptr_t)xchgmem;
				j->result_ea = (uint64_t)(uintptr_t)&results[k][slot];
				j->mv_bytes = MV_BYTES;
			}
			__asm__ volatile("sync" ::: "memory");
			for (int k = 0; k < nspu; k++)
				if (sysSpuThreadWriteMb(threads[k], (u32)(uintptr_t)&jobs[k][slot]) != 0) {
					log_line("mailbox of SPU %d refused a job", k);
					hung = 1;
					return -1;
				}
			next++;
		}
		if (sysEventQueueReceive(queue, &ev, autoquit_flag ? WAIT_US_RPCS3 : WAIT_US) != 0) {
			log_line("an SPU did not answer in time (frame %d, run %c)", done, run);
			hung = 1;
			return -1;
		}
		{
			int k;

			for (k = 0; k < nspu && threads[k] != (sys_spu_thread_t)ev.data_1; k++)
				;
			if (k == nspu || ans[k] >= next || ((ev.data_2 & 0xFFFFFF) >> 8) != (jobs[k][ans[k] % DEPTH].seq & 0xFFFF)) {
				log_line("unexpected answer 0x%llx from SPU thread 0x%llx", (unsigned long long)ev.data_2, (unsigned long long)ev.data_1);
				hung = 1;
				return -1;
			}
			got[ans[k] % DEPTH]++;
			ans[k]++;
		}
		/* the frames all SPUs have answered, in order */
		while (done < n && got[done % DEPTH] == nspu) {
			const int slot = done % DEPTH;
			frame *f = &fr[done];
			int ok = 1;

			__asm__ volatile("sync" ::: "memory");
			got[slot] = 0;
			for (int k = 0; k < nspu; k++) {
				const vp9_result *r = &results[k][slot];

				if (r->status != RES_OK) {
					ok = 0;
					if (*bad < 5)
						log_line("  run %c frame %d SPU %d: status %u, parse error %u (%u, %u)", run, done, k, (unsigned)r->status,
						         (unsigned)r->error, (unsigned)r->error_a, (unsigned)r->error_b);
				}
			}
			if (run == 'A' || run == 'C') {
				uint32_t bytes, h = records_hash(nspu, slot, &bytes);

				if (f->has_ref && (h != f->ref_hash || bytes != f->ref_bytes)) {
					if (ok && *bad < 5)
						log_line("  run %c frame %d: records %u bytes hash %08x, the Mac's %u bytes %08x", run, done, (unsigned)bytes,
						         (unsigned)h, (unsigned)f->ref_bytes, (unsigned)f->ref_hash);
					ok = 0;
				}
			}
			if (run == 'A') {
				const vp9_result *r = &results[0][slot];

				f->ticks = r->ticks_total;
				f->wait_in = r->ticks_wait_in;
				f->wait_out = r->ticks_wait_out;
				f->wait_mv = r->ticks_wait_mv;
				f->t_headers = r->ticks_headers;
				f->t_tiles = r->ticks_tiles;
				f->t_finish = r->ticks_finish;
				f->out_bytes = r->out_bytes;
				f->blocks = r->blocks;
				f->tx_blocks = r->tx_blocks;
				f->coefs = r->coefs;
				f->type = r->show_existing ? 3 : r->frame_type == 0 ? 0 : r->intra_only ? 2 : 1;
				f->show = (int)r->show_frame;
				f->ok = ok;
			} else if (run == 'B') {
				f->ticks_noout = results[0][slot].ticks_total;
				f->ok_noout = ok;
			} else {
				for (int k = 0; k < nspu; k++) {
					const vp9_result *q = &results[k][slot];

					f->ticks2[k] = q->ticks_total;
					f->xchg2[k] = q->ticks_xchg;
					eacc[k][0] += q->ticks_tiles;
					eacc[k][1] += q->ticks_xchg;
					eacc[k][2] += q->ticks_finish;
					eacc[k][3] += q->ticks_modes;
					eacc[k][4] += q->ticks_tokens;
					eacc[k][5] += q->ticks_rest;
				}
				f->ok2 = ok;
			}
			if (!ok)
				(*bad)++;
			done++;
		}
	}
	return (int64_t)(sysGetSystemTime() - t0);
}

/* ---- streams ------------------------------------------------------------------------------------------ */

static uint8_t *read_file(const char *path, size_t *size)
{
	FILE *f = fopen(path, "rb");
	uint8_t *buf;
	long n;

	if (!f)
		return NULL;
	fseek(f, 0, SEEK_END);
	n = ftell(f);
	fseek(f, 0, SEEK_SET);
	buf = n > 0 ? malloc((size_t)n + 64) : NULL;
	if (buf && fread(buf, 1, (size_t)n, f) != (size_t)n) {
		free(buf);
		buf = NULL;
	}
	fclose(f);
	if (buf) {
		memset(buf + n, 0, 64);
		*size = (size_t)n;
	}
	return buf;
}

static int cmp_name(const void *a, const void *b)
{
	return strcmp((const char *)a, (const char *)b);
}

static int list_streams(char names[][64])
{
	s32 fd;
	sysFSDirent e;
	u64 n;
	int count = 0;
	char marker[160];
	FILE *flag;
	int hard_only, only_yt;
	snprintf(marker, sizeof(marker), "%s/HARD_ONLY", stream_dir);
	flag = fopen(marker, "rb");
	hard_only = flag != NULL;
	if (flag) fclose(flag);
	if (hard_only) log_line("HARD_ONLY: selecting only hard_*.ivf; other files stay untouched");
	/* a file ONLY_YT: only the streams with _yt_ in their name (the samples of real YouTube videos, kept as
	   sonder_hard_yt_*.ivf so that the usual runs do not take them) */
	snprintf(marker, sizeof(marker), "%s/ONLY_YT", stream_dir);
	flag = fopen(marker, "rb");
	only_yt = flag != NULL;
	if (flag) fclose(flag);
	if (only_yt) log_line("ONLY_YT: selecting only *_yt_*.ivf; other files stay untouched");
	/* (3.74) a file PICK_<text>: only the streams with <text> in their name; (3.78) several such files: those with
	   any of them */
	char pick[8][48];                        /* (3.80) up to 8 PICK_ files */
	int npick = 0;
	if (sysLv2FsOpenDir(stream_dir, &fd) == 0) {
		while (sysLv2FsReadDir(fd, &e, &n) == 0 && n > 0)
			if (!strncmp(e.d_name, "PICK_", 5) && strlen(e.d_name) < 5 + sizeof(pick[0]) && npick < 8)
				snprintf(pick[npick++], sizeof(pick[0]), "%.47s", e.d_name + 5);
		sysLv2FsCloseDir(fd);
	}
	for (int k = 0; k < npick; k++)
		log_line("PICK_%s: selecting only the streams with \"%s\" in their name%s", pick[k], pick[k], npick > 1 ? " (or another PICK_)" : "");

	if (sysLv2FsOpenDir(stream_dir, &fd) != 0)
		return 0;
	while (count < MAX_STREAMS && sysLv2FsReadDir(fd, &e, &n) == 0 && n > 0) {
		int len = (int)strlen(e.d_name), picked = npick == 0;

		for (int k = 0; k < npick; k++)
			picked |= strstr(e.d_name, pick[k]) != NULL;
		if (len > 4 && len < 60 && !strcmp(e.d_name + len - 4, ".ivf") && picked &&
		    (only_yt ? strstr(e.d_name, "_yt_") != NULL : !hard_only || !strncmp(e.d_name, "hard_", 5))) {
			uint8_t hd[16];
			FILE *sf;

			snprintf(names[count++], 64, "%s", e.d_name);
			/* (3.76) a stream with more than 40 x 40 superblocks (4K) needs larger vector buffers */
			snprintf(marker, sizeof(marker), "%s/%s", stream_dir, e.d_name);
			if ((sf = fopen(marker, "rb")) != NULL) {
				if (fread(hd, 1, 16, sf) == 16) {
					const uint32_t sbs = (uint32_t)(((hd[12] | hd[13] << 8) + 63) / 64) * (uint32_t)(((hd[14] | hd[15] << 8) + 63) / 64);

					if (sbs * VP9_MV_SB_BYTES > mv_bytes)
						mv_bytes = sbs * VP9_MV_SB_BYTES;
				}
				fclose(sf);
			}
		}
		if (!strcmp(e.d_name, "AUTOQUIT"))
			autoquit_flag = 1;
		if (!strncmp(e.d_name, "LIMIT", 5))
			frame_limit = atoi(e.d_name + 5);   /* a file LIMIT<n>: only the first n frames (RPCS3 runs) */
		if (!strcmp(e.d_name, "ENTROPY"))
			entropy_runs = 1;
		if (!strcmp(e.d_name, "EFAST"))
			efast = 1;
		if (!strcmp(e.d_name, "EPPU"))
			eppu = 1;
		if (!strcmp(e.d_name, "RSX")) {
			rsx_flag = 1;
			out_cap = 9u << 19;
		}
		if (!strncmp(e.d_name, "RSXHUNT", 7)) {
			rsx_hunt = atoi(e.d_name + 7);
			if (rsx_hunt < 2 || rsx_hunt > 30)
				rsx_hunt = 16;
		}
		if (!strcmp(e.d_name, "SOUND"))
			sound_run = 1;
		if (!strcmp(e.d_name, "MODUL"))
			modul_run |= 1;                  /* (3.59) only the building block's test (tv9_test.c) */
		if (!strcmp(e.d_name, "NORSX"))
			tv9_test_norsx = 1;              /* (3.76) ... without its passes with the RSX */
		if (!strcmp(e.d_name, "VANCED"))
			tv9_test_vanced = 1;             /* (3.92) ... its timing and pace passes with TEE Vanced's set-ups */
		if (!strcmp(e.d_name, "ONLYRSX"))
			tv9_test_onlyrsx = 1;            /* (3.76) ... only its passes with the RSX */
		if (!strcmp(e.d_name, "NOSTRIPS"))
			tv9_test_nostrips = 1;           /* (3.76) ... with the frame-shaped prediction surface */
		if (!strcmp(e.d_name, "MODULQ"))
			modul_run |= 2;                  /* ... with one timing pass instead of four */
		if (!strcmp(e.d_name, "SHOW")) {
			modul_run |= 2;                  /* (3.70) ... its pictures drawn onto the screen by the RSX (vshow.c) */
			show_run |= 1;
		}
		if (!strcmp(e.d_name, "SKIPTEST")) {
			modul_run |= 2;                  /* (3.78) ... tvp9_skip_before, and every stream at its own pace (tv9_test.c) */
			show_run |= 8;
		}
		if (!strcmp(e.d_name, "SKIPSHOW")) {
			modul_run |= 2;                  /* (3.79) ... the same with the pictures on the screen (vshow.c) */
			show_run |= 16;
		}
		if (!strcmp(e.d_name, "SWITCH")) {
			modul_run |= 2;                  /* (3.75) ... a key frame of another size without a flush (tv9_test.c) */
			show_run |= 4;
		}
		if (!strcmp(e.d_name, "RSXFAIL")) {
			modul_run |= 2;                  /* (3.72) ... its RSX part made to fail in the middle of a stream */
			show_run |= 2;
		}
		if (!strcmp(e.d_name, "SOUNDBG"))
			soundbg_run = 1;                 /* (3.58) the sound decoders beside every timing run (audio_bg_start) */
		if (!strcmp(e.d_name, "DUMP"))
			dump_run = 1;
#if PIX_DIAG
		if (!strcmp(e.d_name, "DIAG_OUT2"))
			pix_flags |= PIXJ_DIAG_OUT2;     /* a measurement: every superblock written out twice */
		if (!strcmp(e.d_name, "DIAG_LF2"))
			pix_flags |= PIXJ_DIAG_LF2;      /* ... every loop filter window fetched twice */
#endif
		if (!strcmp(e.d_name, "C_MC"))
			pix_flags |= PIXJ_C_MC;          /* libvpx's C convolution on the pixel SPU (a comparison) */
		if (!strcmp(e.d_name, "C_LPF"))
			pix_flags |= PIXJ_C_LPF;         /* libvpx's C loop filter */
		if (!strcmp(e.d_name, "C_TX"))
			pix_flags |= PIXJ_C_TX;          /* libvpx's C inverse transforms */
		if (!strcmp(e.d_name, "C_IP"))
			pix_flags |= PIXJ_C_IP;          /* libvpx's C intra predictors */
		if (!strncmp(e.d_name, "SPLIT", 5) && e.d_name[5] >= '0' && e.d_name[5] <= '9')
			split_ms = atof(e.d_name + 5);
		if (!strcmp(e.d_name, "LF_OLD"))
			lf_old_file = 1;                 /* the loop filter's version 1 even if version 2 is faster */
	}
	sysLv2FsCloseDir(fd);
	qsort(names, (size_t)count, 64, cmp_name);
	if (rsx_flag) {                          /* the biggest stream first: the later ones' data fit its hole in the heap (with
	                                            the RSX's 1 MB aligned blocks the heap has little room to spare) */
		u64 size[MAX_STREAMS];

		for (int i = 0; i < count; i++) {
			char path[192];
			sysFSStat st;

			snprintf(path, sizeof(path), "%s/%s", stream_dir, names[i]);
			size[i] = sysLv2FsStat(path, &st) == 0 ? (u64)st.st_size : 0;
		}
		for (int i = 1; i < count; i++)
			for (int j = i; j > 0 && size[j] > size[j - 1]; j--) {
				char t[64];
				const u64 z = size[j];

				memcpy(t, names[j], 64);
				memcpy(names[j], names[j - 1], 64);
				memcpy(names[j - 1], t, 64);
				size[j] = size[j - 1];
				size[j - 1] = z;
			}
		log_line("RSX: the streams biggest first");
	}
	return count;
}

static uint32_t le32(const uint8_t *p)
{
	return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24;
}

typedef struct {
	char name[64];
	int nframes, shown, keys, ok, bad_a, bad_b, bad_c, ppu_frames, ppu_bad;
	double fps, mbit, ms_mean, ms_shown, ms_hidden, ms_key, ms_max, ms_noout, ms_two, ms_two_max, wall_two_s, ppu_ms;
	double pics_one, pics_two;
	/* stage 4 */
	int dec_frames, dec_shown, md5_ok, md5_bad, md5_checked, dec_bad, slow;
	double e_ms, p_ms, p_max, p_key, p_other, p_pics, p_pass[3], p_inter, p_intra, p_resid, p_wref, p_wrec, p_wio, p_lfm, dec_pics;
	/* stage 5: the timing run */
	int m_frames, m_shown, m_csum_ok, m_csum_bad;
	double m_wall_ms, m_fps, m_pics, m_fps_steady, m_pics_steady, m_wprog, m_e_busy, m_p_busy, m_alone;
	double m_rt[5];                  /* realtime factor of the timing runs (see run_stream's runs[]) */
	int md5t_ok, md5t_bad, md5t_checked, tcsum_bad;   /* the tile check run: MD5s against ffmpeg's, checksums differing */
	int m_splits;                    /* frames split over two pixel SPUs in the last timing run */
} stream_result;

static stream_result res[MAX_STREAMS];
static int nres;

static void show_micro_table(int line)
{
 if(line+7>=SCREEN_LINES)return;
 screen_line(line++,COL_HEAD,"WARUM GIBT ES ZUSAETZLICHE RECHENTESTS?");
 screen_line(line++,COL_TEXT,"Wir suchen Ansaetze, um den Decoder schneller zu machen:");
 screen_line(line++,COL_TEXT,"Bits lesen, passende Tabellenwerte finden und Statistikzaehler aktualisieren.");
 screen_line(line++,COL_TEXT,"Dazu wiederholen die SPUs immer dieselben kleinen Aufgaben. So lassen sich");
 screen_line(line++,COL_TEXT,"spaetere Code-Aenderungen vergleichen. Ob das Video schneller wird, zeigt die Tabelle oben.");
 if(micro_bad)
  screen_line(line++,COL_BAD,"Zusatztests: PRUEFUNG FEHLGESCHLAGEN. Details stehen im Protokoll.");
 else if(micro_ready)
  screen_line(line++,COL_GOOD,"Zusatztests: 96/96 Pruefwerte OK. Einzelzeiten stehen fuer die Auswertung im Protokoll.");
 else
  screen_line(line++,COL_DIM,"Zusatztests laufen vor den Videos. Das sind kurze Rechenaufgaben, keine weiteren Videoclips.");
}

static void show_table_decode(int line)
{
 screen_clear_from(line);
 screen_line(line++,COL_HEAD,"VIDEO-TEST: volle Clips, 2 Entropie-SPUs + 4 Pixel-SPUs; fps = sichtbare Bilder pro Sekunde");
 screen_line(line++,COL_HEAD,"%-20s %5s %7s %9s %9s %8s %-13s %s","Video","Ziel","Mbit/s","Lauf1 fps","Lauf2 fps","Tempo x","Bildvergleich","Frames OK");
 for(int i=0;i<nres;i++) {
  stream_result *r=&res[i];
  const int bad=r->md5_bad+r->dec_bad+r->m_csum_bad+r->md5t_bad+r->tcsum_bad || r->md5_ok<r->md5_checked || r->md5t_ok<r->md5t_checked;
  char md5[24];snprintf(md5,sizeof(md5),"%d/%d+%d/%d",r->md5_ok,r->md5_checked,r->md5t_ok,r->md5t_checked);
  screen_line(line++,bad?COL_BAD:COL_TEXT,"%-20.20s %5.0f %7.2f %9.2f %9.2f %8.2f %-13s %d/%d",r->name,r->fps,r->mbit,
   r->m_rt[0]*r->fps,r->m_rt[1]*r->fps,r->m_rt[1],md5,r->m_csum_ok,r->m_frames);
 }
 screen_line(line++,COL_DIM,"fps nach Anlaufphase; Tempo = Lauf2 / Ziel. 1,00x = Echtzeit. Kein kompletter Player-Test.");
 screen_line(line++,COL_DIM,"MD5: erste 60 sichtbare Bilder je Prueflauf. Interne Frame-Pruefsummen: ganzer Clip.");
 show_micro_table(line+1);
}

static void show_table(int line)
{
	if (!entropy_runs) {
		show_table_decode(line);
		return;
	}
	screen_line(line++, COL_HEAD, "%-20s %6s %8s %8s %8s %8s %8s %8s %7s  %s", "stream", "Mbit/s", "1SPE ms", "pics/s", "key ms",
	            "max ms", "2SPE ms", "pics/s", "PPU ms", "check");
	for (int i = 0; i < nres; i++) {
		stream_result *r = &res[i];
		const int bad = r->bad_a + r->bad_b + r->bad_c + r->ppu_bad;

		screen_line(line++, bad ? COL_BAD : COL_TEXT, "%-20.20s %6.1f %8.2f %8.1f %8.2f %8.2f %8.2f %8.1f %7.1f  %s", r->name, r->mbit,
		            r->ms_mean, r->pics_one, r->ms_key, r->ms_max, r->ms_two, r->pics_two, r->ppu_ms, bad ? "DIFFERS" : "ok");
	}
}

/* ---- stage 5: the whole decoder on 6 SPEs ----------------------------------------------------------------- */

typedef struct {
	uint8_t *mem;
	pix_frame pf;
	int refs;                        /* reference slots holding it */
	int writing, readers, disp;      /* a pixel job decoding it; running ones reading it; shown pictures still to check */
} fbuf;

/* a pixel job, from its frame's entropy answer to its own */
typedef struct {
	pix_job job;                     /* read by the pixel SPU when it starts (split: the reconstruction) */
	pix_job job2;                    /* split: the loop filter and the borders, a superblock row behind */
	int frame, fb, refs[3], used;
	int split, left, big;            /* two jobs by passes; the jobs still to answer; a big frame (alt-ref, key, intra-only) */
	int tiles;                       /* two jobs by tile columns (job: the left half, job2: the right) */
	uint32_t na, nb, oa;             /* ... their records' bytes; where the right half's start in the records buffer */
	int seam;                        /* ... the right half's first superblock column */
	uint32_t csum[4];                /* the parts' checksums, summed */
	uint32_t crow[PIX_CSUM_ROWS], ccol[PIX_CSUM_COLS];   /* ... per superblock row and column */
	int rsx_want, rsx_slot;          /* the RSX predicts its inter blocks; its slot there (-1: none yet, the jobs wait) */
	uint32_t rsx_sizes;              /* ... the block sizes it takes in this frame (0: all) */
	uint32_t rsx_sizes2;             /* ... of the blocks with two references (0: as rsx_sizes) */
	int rsx_two;                     /* ... blocks with two references too */
	int rsx_level;                   /* ... the level it was given (rsx_auto_run; -1: none) */
	int rsx_cmp_bad;                 /* PIXJ_RSX_CHECK: its jobs found blocks where the RSX's bytes differed from their own */
	struct {                         /* ... its records for the rectangle builder: one or two parts, walked row by row */
		const uint8_t *rec[2];
		uint32_t bytes[2], pos[2];
		int parts, mi_rows, mi_cols;
	} rr;
} ptask;

static fbuf fbs[NFB];
static int fb_w, fb_h, fb_aw, fb_ah, fb_sy, fb_sc;
static pix_job pjob;                     /* the self-test's */
static pix_result pres;
static ptask tasks[NREC] __attribute__((aligned(128)));
static pix_result mres[NPIX] __attribute__((aligned(128)));
static uint8_t *recbuf[NREC], *lfmpix[NREC], *progmem;   /* per task: records, masks; per frame buffer: progress */
/* (3.57) the superblock store (PIXJ_SBSTORE): a frame's pixel jobs put a reconstructed superblock there in one piece
   and their loop filter takes it from there; the frame gets the filtered pixels only. A ring of STORE_ROWS superblock
   rows, up to 40 superblocks (2560 pixels) wide: 1.35 MB. It lies at the end of the task's records buffer, which only
   a key frame's records fill that far (the hard clips leave 3.6 MB of user memory: no room for buffers of its own);
   a frame whose records reach into it goes without and writes into the frame as before */
#define STORE_ROWS    4
#define STORE_COLS    40
#define STORE_BYTES   ((uint32_t)STORE_ROWS * STORE_COLS * PIX_STORE_SB)
_Static_assert(STORE_BYTES % 128 == 0 && STORE_BYTES < REC_CAP / 2, "the superblock store in a records buffer's end");
static int sbstore_run;                  /* this run's frames get a store */
static uint32_t sbstore_n, sbstore_none; /* ... frames that got one; whose records left no room for it */
static uint32_t *rowoffmem[DEPTH];

static size_t fb_bytes;                  /* each frame buffer's allocation: 1 MB aligned, a multiple of 1 MB (the RSX maps them) */
static size_t fb_cap;                    /* with RSX: the bytes each frame buffer holds; allocated once, for 2560 x 1440 at
                                            least, and kept for every stream (1 MB aligned blocks found later fragment) */
static uint8_t *fb_all;                  /* ... all of them in one block (1 MB aligned), allocated before the first stream */
static size_t fb_all_bytes;

/* with RSX: the frame buffers' block for up to 2560 x 1440 and the RSX's prediction planes, before any stream is loaded
   (later the heap is cut up by the streams' data, and the 1 MB aligned blocks the RSX maps are not found any more) */
static void fb_prealloc(void)
{
	const size_t big = (size_t)(2560 + 2 * PIX_BORDER_Y) * (size_t)(1472 + 2 * PIX_BORDER_Y) +
	                   2 * (size_t)(1280 + 2 * PIX_BORDER_C) * (size_t)(736 + 2 * PIX_BORDER_C);

	fb_cap = (big + 127) & ~(size_t)127;
	fb_all_bytes = (fb_cap * NFB + 0xFFFFF) & ~(size_t)0xFFFFF;
	fb_all = memalign(1024 * 1024, fb_all_bytes);
	if (!fb_all || rsx_mc_prealloc(2560, 1472) != 0) {
		log_line("RSX: no memory for the frame buffers' block (%u bytes) or the prediction planes - RSX off",
		         (unsigned)fb_all_bytes);
		free(fb_all);
		fb_all = NULL;
		fb_cap = 0;
		rsx_flag = 0;
		return;
	}
	for (int k = 0; k < NFB; k++)
		fbs[k].mem = fb_all + fb_cap * (size_t)k;
	log_line("RSX: frame buffers %d x %u bytes in one block of %u bytes at %p", NFB, (unsigned)fb_cap, (unsigned)fb_all_bytes,
	         fb_all);
}

static void fb_release(void)
{
	if (rsx_ok)
		rsx_mc_release();
	rsx_ok = 0;
	for (int k = 0; k < NFB && !fb_cap; k++) {   /* (with RSX the buffers stay for the next stream) */
		free(fbs[k].mem);
		fbs[k].mem = NULL;
	}
	for (int k = 0; k < NREC; k++) {
		free(lfmpix[k]);
		lfmpix[k] = NULL;
	}
	fb_w = fb_h = 0;
}

static int fb_alloc(int w, int h)
{
	size_t ysize, csize;

	if (!progmem) {
		progmem = memalign(128, NFB * 256);
		for (int k = 0; k < NREC; k++)
			recbuf[k] = memalign(128, REC_CAP);
		for (int k = 0; k < DEPTH; k++)
			rowoffmem[k] = memalign(128, VP9_ROWOFF_BYTES);
		if (!progmem || !recbuf[NREC - 1] || !rowoffmem[DEPTH - 1])
			return -1;
	}
	if (fbs[0].mem && w == fb_w && h == fb_h)
		return 0;
	fb_release();
	if (fb_cap) {                           /* the block is too small for this stream: no RSX for it */
		const size_t need = (size_t)(((w + 63) & ~63) + 2 * PIX_BORDER_Y) * (size_t)(((h + 63) & ~63) + 2 * PIX_BORDER_Y) * 3 / 2;

		if (need > fb_cap) {
			log_line("RSX: frames of %d x %d do not fit the frame buffers' block", w, h);
			return -1;
		}
	}
	fb_w = w;
	fb_h = h;
	fb_aw = (w + 63) & ~63;
	fb_ah = (h + 63) & ~63;
	fb_sy = fb_aw + 2 * PIX_BORDER_Y;
	fb_sc = fb_aw / 2 + 2 * PIX_BORDER_C;
	ysize = (size_t)fb_sy * (size_t)(fb_ah + 2 * PIX_BORDER_Y);
	csize = (size_t)fb_sc * (size_t)(fb_ah / 2 + 2 * PIX_BORDER_C);
	if (fb_all) {
		fb_bytes = fb_cap;
	} else {
		fb_bytes = ysize + 2 * csize;
	}
	for (int k = 0; k < NFB; k++) {
		uint8_t *m = fb_all ? fbs[k].mem : memalign(128, fb_bytes);

		if (!m)
			return -1;
		memset(m, 0, fb_bytes);
		fbs[k].mem = m;
		fbs[k].pf.y = (uint64_t)(uintptr_t)(m + (size_t)PIX_BORDER_Y * (size_t)fb_sy + PIX_BORDER_Y);
		fbs[k].pf.u = (uint64_t)(uintptr_t)(m + ysize + (size_t)PIX_BORDER_C * (size_t)fb_sc + PIX_BORDER_C);
		fbs[k].pf.v = fbs[k].pf.u + csize;
		fbs[k].refs = 0;
	}
	for (int k = 0; k < NREC; k++) {
		lfmpix[k] = memalign(128, (size_t)(fb_aw / 64) * (size_t)(fb_ah / 64) * PIX_LFM_BYTES + 256);
		if (!lfmpix[k])
			return -1;
	}
	if (fb_all) {
		void *list[1] = { fb_all };

		rsx_ok = rsx_mc_init(list, 1, fb_all_bytes, fb_aw, fb_ah) == 0;
	}
	log_line("frame buffers ready: %u bytes of user memory left", user_memory_left());
	return 0;
}

/* a frame buffer's progress: its final rows (read by the frames that reference it); and, split, its reconstructed ones */
static pix_prog *prog_of(int fb)
{
	return (pix_prog *)(progmem + (size_t)fb * 256);
}

static pix_prog *recp_of(int fb)
{
	return (pix_prog *)(progmem + (size_t)fb * 256 + 128);
}

/* split by tile columns: the right half's loop filter progress (the left half's is recp_of) */
static pix_prog *halfp_of(int fb)
{
	return (pix_prog *)(progmem + (size_t)fb * 256 + 144);
}

static void picture_md5(const fbuf *b, char hex[33])
{
	md5_ctx c;
	const uint8_t *y = (const uint8_t *)(uintptr_t)b->pf.y, *u = (const uint8_t *)(uintptr_t)b->pf.u;
	const uint8_t *v = (const uint8_t *)(uintptr_t)b->pf.v;

	md5_init(&c);
	for (int r = 0; r < fb_h; r++)
		md5_update(&c, y + (size_t)r * (size_t)fb_sy, (size_t)fb_w);
	for (int r = 0; r < (fb_h + 1) / 2; r++)
		md5_update(&c, u + (size_t)r * (size_t)fb_sc, (size_t)(fb_w + 1) / 2);
	for (int r = 0; r < (fb_h + 1) / 2; r++)
		md5_update(&c, v + (size_t)r * (size_t)fb_sc, (size_t)(fb_w + 1) / 2);
	md5_final(&c, hex);
}

/* one job to SPU k and its answer; 0 fine */
static int send_wait(int k, void *job, uint32_t seqno)
{
	sys_event_t ev;

	__asm__ volatile("sync" ::: "memory");
	if (sysSpuThreadWriteMb(threads[k], (u32)(uintptr_t)job) != 0) {
		log_line("mailbox of SPU %d refused a job", k);
		hung = 1;
		return -1;
	}
	if (sysEventQueueReceive(queue, &ev, autoquit_flag ? WAIT_US_RPCS3 : k == PIX_SPU ? PIX_WAIT_US : WAIT_US) != 0) {
		log_line("SPU %d did not answer in time", k);
		hung = 1;
		return -1;
	}
	if ((sys_spu_thread_t)ev.data_1 != threads[k] || ((ev.data_2 & 0xFFFFFF) >> 8) != (seqno & 0xFFFF)) {
		log_line("unexpected answer 0x%llx from SPU thread 0x%llx", (unsigned long long)ev.data_2, (unsigned long long)ev.data_1);
		hung = 1;
		return -1;
	}
	__asm__ volatile("sync" ::: "memory");
	return 0;
}

/* Local-store diagnostic: one warm-up, five measured repetitions per entropy SPU.
   Run sequentially with the other workers idle. Check native reference hashes. */
static __attribute__((unused)) void entropy_microtest(void)
{
 show_table(3);
 log_line("micro: synthetic local-store kernels; %u operations/case; seed %08x; 1 warm-up + %d repeats per SPU; NOT video fps or additive shares",VP9_BENCH_OPS,VP9_BENCH_SEED,VP9_BENCH_REPEATS);
 for(int spu=0;spu<2;spu++)for(int rep=-1;rep<VP9_BENCH_REPEATS;rep++) {
  if(cancel_flag || hung)return;
  screen_line(1,COL_TEXT,"Rechentest fuer spaetere Optimierungen: SPU %d, %s %d/%d ...",spu,rep<0?"Aufwaermen":"Messung",rep<0?1:rep+1,rep<0?1:VP9_BENCH_REPEATS);
  memset(&micro_job,0,sizeof(micro_job));memset(&micro_output,0,sizeof(micro_output));memset(&micro_status,0,sizeof(micro_status));
  micro_job.seq=++seq;micro_job.flags=JOB_MICRO;micro_job.parts=1;
  micro_job.out_ea=(uint64_t)(uintptr_t)&micro_output;micro_job.out_cap=sizeof(micro_output);
  micro_job.result_ea=(uint64_t)(uintptr_t)&micro_status;micro_job.pad1=(unsigned)(rep+1+spu*3)%VP9_BENCH_CASES;
  if(send_wait(spu,&micro_job,micro_job.seq)!=0){micro_bad++;return;}
  if(micro_status.status!=RES_OK || micro_status.out_bytes!=sizeof(micro_output) || micro_output.operations!=VP9_BENCH_OPS || micro_output.seed!=VP9_BENCH_SEED) {
   log_line("micro FAILED: SPU %d rep %d status %u bytes %u ops %u seed %08x",spu,rep,(unsigned)micro_status.status,(unsigned)micro_status.out_bytes,(unsigned)micro_output.operations,(unsigned)micro_output.seed);
   micro_bad++;return;
  }
  for(int k=0;k<VP9_BENCH_CASES;k++) {
   if(micro_output.checksum[k]!=vp9_bench_expected[k] || !micro_output.ticks[k]) {
    log_line("micro FAILED: SPU %d rep %d case %d checksum %08x expected %08x ticks %u",spu,rep,k,(unsigned)micro_output.checksum[k],(unsigned)vp9_bench_expected[k],(unsigned)micro_output.ticks[k]);
    micro_bad++;return;
   }
   if(rep>=0) {
    micro_ticks[spu][k][rep]=micro_output.ticks[k];
    log_line("micro raw: spu %d repeat %d case %d ops %u ticks %u ns_per_op %.4f checksum %08x",spu,rep+1,k,VP9_BENCH_OPS,(unsigned)micro_output.ticks[k],micro_output.ticks[k]*1000.0/(tb_mhz*VP9_BENCH_OPS),(unsigned)micro_output.checksum[k]);
   }
  }
 }
 if(cancel_flag || hung)return;
 for(int spu=0;spu<2;spu++)for(int k=0;k<VP9_BENCH_CASES;k++) {
  uint32_t *v=micro_ticks[spu][k];
  for(int i=1;i<VP9_BENCH_REPEATS;i++)for(int j=i;j>0 && v[j]<v[j-1];j--){uint32_t t=v[j];v[j]=v[j-1];v[j-1]=t;}
  double scale=1000.0/(tb_mhz*VP9_BENCH_OPS);
  log_line("micro summary: spu %d case %d name %s min_ns %.4f median_ns %.4f max_ns %.4f",spu,k,micro_names[k],v[0]*scale,v[2]*scale,v[4]*scale);
 }
 micro_ready=1;
 log_line("micro done: 96/96 checksums equal to native reference, 0 differences; 80 measured cases plus 16 warm-up cases");
 show_table(3);
}

/* the pixel SPU's self-test: its SIMD kernels against libvpx's C ones on generated input; a kernel that differs is
   not used (the decode runs with the C one, so its pictures still count) */
static void pix_selftest(void)
{
	const double ms = tb_mhz * 1000.0;

	memset(&pjob, 0, sizeof(pjob));
	pjob.seq = ++seq;
	pjob.flags = PIXJ_SELFTEST;
	pjob.result_ea = (uint64_t)(uintptr_t)&pres;
	if (send_wait(PIX_SPU, &pjob, pjob.seq) != 0)
		return;
	log_line("pixel SPU self-test: convolution %u cases, %u differ from libvpx's C (SIMD %.2f ms, C %.2f ms = %.1fx); "
	         "loop filter %u superblocks, %u differ (SIMD %.2f ms, C %.2f ms = %.1fx); inverse transforms %u blocks, %u differ "
	         "(SIMD %.2f ms, C %.2f ms = %.1fx)",
	         (unsigned)pres.st_conv, (unsigned)pres.st_conv_bad, pres.st_ticks[0] / ms, pres.st_ticks[1] / ms,
	         pres.st_ticks[0] ? (double)pres.st_ticks[1] / pres.st_ticks[0] : 0.0, (unsigned)pres.st_lpf, (unsigned)pres.st_lpf_bad,
	         pres.st_ticks[2] / ms, pres.st_ticks[3] / ms, pres.st_ticks[2] ? (double)pres.st_ticks[3] / pres.st_ticks[2] : 0.0,
	         (unsigned)pres.st_itx, (unsigned)pres.st_itx_bad, pres.st_ticks_itx[0] / ms, pres.st_ticks_itx[1] / ms,
	         pres.st_ticks_itx[0] ? (double)pres.st_ticks_itx[1] / pres.st_ticks_itx[0] : 0.0);
	{
		const double cyc = 3200.0 / tb_mhz / PIX_ST_BENCH;   /* SPU cycles (3.2 GHz) per run */

		log_line("loop filter version 2, SPU cycles per 16-lane edge run: no filter %.0f, filter4 %.0f, filter8 %.0f, filter16 %.0f, "
		         "filter4+16 %.0f; 16x16 transpose %.0f", pres.st_bench[0] * cyc, pres.st_bench[1] * cyc, pres.st_bench[2] * cyc,
		         pres.st_bench[3] * cyc, pres.st_bench[4] * cyc, pres.st_bench[5] * cyc);
	}
	log_line("pixel SPU self-test: intra prediction %u cases, %u differ from libvpx's C (SIMD %.2f ms, C %.2f ms = %.1fx)",
	         (unsigned)pres.st_ip, (unsigned)pres.st_ip_bad, pres.st_ticks_ip[0] / ms, pres.st_ticks_ip[1] / ms,
	         pres.st_ticks_ip[0] ? (double)pres.st_ticks_ip[1] / pres.st_ticks_ip[0] : 0.0);
	log_line("pixel SPU self-test: loop filter masks block by block, %u superblocks, %u differ from libvpx's vp9_setup_mask "
	         "(%.2f ms against %.2f ms = %.1fx)", (unsigned)pres.st_lfm, (unsigned)pres.st_lfm_bad, pres.st_ticks_lfm[0] / ms,
	         pres.st_ticks_lfm[1] / ms, pres.st_ticks_lfm[0] ? (double)pres.st_ticks_lfm[1] / pres.st_ticks_lfm[0] : 0.0);
	if (pres.st_lfm_bad || !pres.st_lfm) {
		pix_flags |= PIXJ_C_LFM;
		log_line("  -> the decode builds the loop filter masks with libvpx's vp9_setup_mask");
	}
	if (pres.st_first[0])
		log_line("  first difference: kind %u (1 convolution, 2 loop filter, 3 transform, 4 intra, 5 masks), parameters 0x%08x, where 0x%08x",
		         (unsigned)pres.st_first[0], (unsigned)pres.st_first[1], (unsigned)pres.st_first[2]);
	if (pres.st_conv_bad || !pres.st_conv) {
		pix_flags |= PIXJ_C_MC;
		log_line("  -> the decode uses libvpx's C convolution");
	}
	{
		/* the fastest exact version (LF_OLD: not version 3); none exact: libvpx's C */
		uint32_t best_t = 0xFFFFFFFFu;

		lf_ver = 0;                      /* (versions 1 and 3 are gone: the summary's SIMD figures are version 2's) */
		if (pres.st_lpf && !pres.st_lpf_bad2)
			lf_ver = 2, best_t = pres.st_ticks_lf2;
		(void)best_t;
		if (!lf_ver) {
			pix_flags |= PIXJ_C_LPF;
			log_line("  -> the decode uses libvpx's C loop filter");
		}
	}
	if (pres.st_itx_bad || !pres.st_itx) {
		pix_flags |= PIXJ_C_TX;
		log_line("  -> the decode uses libvpx's C inverse transforms");
	}
	if (pres.st_ip_bad || !pres.st_ip) {
		pix_flags |= PIXJ_C_IP;
		log_line("  -> the decode uses libvpx's C intra predictors");
	}
	if (lf_ver == 2)
		pix_flags |= PIXJ_LF_NEW;
	if (lf_ver)
		log_line("  -> the decode uses the loop filter's version %d", lf_ver);
	if (pix_flags & (PIXJ_DIAG_OUT2 | PIXJ_DIAG_LF2))
		log_line("MEASUREMENT, the times are not the decoder's: the pixel SPUs%s%s (files DIAG_OUT2 / DIAG_LF2)",
		         pix_flags & PIXJ_DIAG_OUT2 ? " write every superblock out twice" : "",
		         pix_flags & PIXJ_DIAG_LF2 ? " fetch every loop filter window twice" : "");
	if (pix_flags & (PIXJ_C_MC | PIXJ_C_LPF | PIXJ_C_TX | PIXJ_C_IP))
		log_line("pixel jobs with%s%s%s%s", pix_flags & PIXJ_C_MC ? " C convolution" : "", pix_flags & PIXJ_C_LPF ? " C loop filter" : "",
		         pix_flags & PIXJ_C_TX ? " C transforms" : "", pix_flags & PIXJ_C_IP ? " C intra prediction" : "");
	/* (leaf 2.1.3 revision 4) the pixel SPU program names the C decode paths it has in the self-test's answer
	   (pix_result.pad2: PIXJ_C_* flags). The test variant has none unless built with TVP9_PIX_C_DECODE=1; a job asking
	   for a missing one ends PIX_BAD_JOB (never other pixels than asked for) */
	const uint32_t c_missing = pix_flags & (PIXJ_C_MC | PIXJ_C_LPF | PIXJ_C_TX | PIXJ_C_IP | PIXJ_C_LFM) & ~pres.pad2;
	if (c_missing)
		log_line("PIXEL SPU: NO C FALLBACK for%s%s%s%s%s (a self-test difference or a file C_*): this pixel SPU program was "
		         "built without TVP9_PIX_C_DECODE - every pixel job ends PIX_BAD_JOB (status 1), no pictures; build ps3/spu_pixel "
		         "with -DTVP9_PIX_C_DECODE=1 to decode with libvpx's C", c_missing & PIXJ_C_MC ? " convolution" : "",
		         c_missing & PIXJ_C_LPF ? " loop filter" : "", c_missing & PIXJ_C_TX ? " transforms" : "",
		         c_missing & PIXJ_C_IP ? " intra prediction" : "", c_missing & PIXJ_C_LFM ? " loop filter masks" : "");
	screen_line(2, pres.st_conv_bad || pres.st_lpf_bad || pres.st_itx_bad || pres.st_ip_bad ? COL_BAD : COL_GOOD,
	            "Self-test: convolution %s (%.0fx C), loop filter %s (%.1fx C), transforms %s (%.1fx C), intra %s (%.1fx C)%s",
	            pres.st_conv_bad ? "DIFFERS" : "ok", pres.st_ticks[0] ? (double)pres.st_ticks[1] / pres.st_ticks[0] : 0.0,
	            pres.st_lpf_bad ? "DIFFERS" : "ok", pres.st_ticks[2] ? (double)pres.st_ticks[3] / pres.st_ticks[2] : 0.0,
	            pres.st_itx_bad ? "DIFFER" : "ok", pres.st_ticks_itx[0] ? (double)pres.st_ticks_itx[1] / pres.st_ticks_itx[0] : 0.0,
	            pres.st_ip_bad ? "DIFFERS" : "ok", pres.st_ticks_ip[0] ? (double)pres.st_ticks_ip[1] / pres.st_ticks_ip[0] : 0.0,
	            c_missing ? " - NO C FALLBACK" : pix_flags & (PIXJ_C_MC | PIXJ_C_LPF | PIXJ_C_TX | PIXJ_C_IP) ? " - C in use" : "");
}

/* entropy slot s's records (both SPUs' parts) superblock row by superblock row, as the pixel SPU takes them: every
   row's part of each tile (tile raster order) after a copy of the tile's record; side 0 / 1: only the tiles left of /
   from superblock column seam on (-1: all); returns the bytes, 0 when they do not add up or do not fit. *seam_out
   (when not NULL): the superblock column of the middle tile column's start, 0 with fewer than two tile columns */
static uint32_t rows_order(int s, int sb_rows, uint8_t *dst, uint32_t cap, int seam, int side, int *seam_out, int *seam_bal)
{
	struct {
		const uint8_t *mem;
		uint32_t start, end;
		int r0, r1, c0;
	} t[VP9_RES_TILES];
	int starts[VP9_RES_TILES], nst = 0;
	uint32_t cbytes[VP9_RES_TILES];
	uint32_t n = 0;

	memset(t, 0, sizeof(t));
	for (int k = 0; k < VP9_SPUS; k++) {
		const vp9_result *er = &results[k][s];

		if (er->ntiles > VP9_RES_TILES)
			return 0;
		for (uint32_t i = 0; i < er->ntiles; i++) {
			const int idx = er->tile_idx[i];
			const uint32_t start = er->tile_off[i], end = i + 1 < er->ntiles ? er->tile_off[i + 1] : er->out_bytes;
			const uint32_t *tr = (const uint32_t *)(outmem[k][s] + start);

			if (idx >= VP9_RES_TILES || t[idx].mem || ((start | end) & 15) || end < start + 32 || end > OUT_CAP ||
			    tr[0] != ((uint32_t)VP9_REC_TILE_HI << 16 | VP9_REC_TILE_LO))
				return 0;
			t[idx].mem = outmem[k][s];
			t[idx].start = start;
			t[idx].end = end;
			t[idx].r0 = (int)(tr[2] >> 16) >> 3;
			t[idx].r1 = ((int)(tr[2] & 0xFFFF) + 7) >> 3;
			t[idx].c0 = (int)(tr[1] >> 16) >> 3;
		}
	}
	if (seam_out) {                      /* the tile columns' starts, ascending: the middle one */
		for (int idx = 0; idx < VP9_RES_TILES; idx++) {
			int k;

			if (!t[idx].mem)
				continue;
			for (k = 0; k < nst && starts[k] != t[idx].c0; k++)
				;
			if (k == nst)
				starts[nst++] = t[idx].c0;
		}
		for (int a = 1; a < nst; a++)
			for (int b = a; b > 0 && starts[b - 1] > starts[b]; b--) {
				const int x = starts[b];

				starts[b] = starts[b - 1];
				starts[b - 1] = x;
			}
		*seam_out = nst >= 2 ? starts[nst / 2] : 0;
		/* the tile column start that splits the records' bytes most evenly */
		if (seam_bal) {
			uint32_t total = 0, best = 0xFFFFFFFFu;

			for (int k = 0; k < nst; k++)
				cbytes[k] = 0;
			for (int idx = 0; idx < VP9_RES_TILES; idx++)
				for (int k = 0; t[idx].mem && k < nst; k++)
					if (starts[k] == t[idx].c0)
						cbytes[k] += t[idx].end - t[idx].start, total += t[idx].end - t[idx].start;
			*seam_bal = *seam_out;
			for (int k = 1, left = (int)cbytes[0]; k < nst; left += (int)cbytes[k], k++) {
				const uint32_t d = (uint32_t)abs(2 * left - (int)total);

				if (d < best)
					best = d, *seam_bal = starts[k];
			}
		}
	}
	for (int r = 0; r < sb_rows; r++)
		for (int idx = 0; idx < VP9_RES_TILES; idx++) {
			const uint32_t *ro = rowoffmem[s] + idx * (VP9_ROWOFF_TILE / 4);
			uint32_t a, b;

			if (!t[idx].mem || r < t[idx].r0 || r >= t[idx].r1 || (side == 0 && t[idx].c0 >= seam) || (side == 1 && t[idx].c0 < seam))
				continue;
			a = ro[r];
			b = r + 1 < t[idx].r1 ? ro[r + 1] : t[idx].end;
			if (a < t[idx].start + 16 || b > t[idx].end || a > b || ((a | b) & 15) || n + 16 + (b - a) > cap)
				return 0;
			memcpy(dst + n, t[idx].mem + t[idx].start, 16);
			memcpy(dst + n + 16, t[idx].mem + a, b - a);
			n += 16 + (b - a);
		}
	return n;
}

/* the pipeline's state for one run */
typedef struct {
	frame *fr;
	int nfr, check, nmd5, npix, split;  /* check: 1 the check run (1 pixel SPU), 2 the tile check run (MD5s, checksums
	                                       compared); split: 0 never; 1 big frames into passes by the rule (split_ms); 2 big
	                                       frames by tile columns; 3 every frame by tile columns */
	double wrow[2][PIX_WAIT_ROWS];   /* split frames: ms waiting for the other half per superblock row, left / right half */
	int bal, lazy;                   /* (lazy 1: PIXJ_HALF_LAZY, 2: PIXJ_LF_LAG2, 3: PIXJ_LF_LAG2 for the right half only)
	                                    tile split: the seam where the halves' records are even (else the middle tile
	                                    column); PIXJ_HALF_LAZY */
	int depth, ntask, nfb;           /* frames the entropy SPUs run ahead, records buffers, frame buffers used */
	double big_lf;                   /* the last big frame's loop filter and borders, ms; -1: none yet */
	char (*md5s)[33];
	stream_result *r;
	int slotfb[8];
	int e_next, e_done, e_ans[VP9_SPUS], e_got[DEPTH];
	int q[2 * NREC], qn;             /* pixel jobs ready, in decode order: task * 2 + part (a split task's parts in order) */
	int run[NPIX];                   /* the job each pixel SPU runs (task * 2 + part), -1: none */
	int *dfb, *dframe, ndisp, ddone; /* the shown pictures: their frame buffers and frames, how many checked */
	int pdone, bad;
	uint64_t t0;
} pipe_st;

static double pipe_ms(const pipe_st *ps)
{
	return (double)(sysGetSystemTime() - ps->t0) / 1000.0;
}

/* frame i's entropy answers (both SPUs): its records into superblock-row order and a pixel job, or a shown picture of
   a reference slot. 1 done, 0 not yet (no free frame buffer or records buffer), -1 an error */
static int take_frame(pipe_st *ps, int i)
{
	const int s = i % DEPTH, sbr = (fb_ah + 63) / 64;
	const vp9_result *er = &results[0][s];
	frame *f = &ps->fr[i];
	int fb, t, refs[3], intra;
	uint32_t n;

	for (int k = 0; k < VP9_SPUS; k++)
		if (results[k][s].status != RES_OK) {
			log_line("  frame %d: entropy SPU %d status %u, error %u (%u, %u)", i, k, (unsigned)results[k][s].status,
			         (unsigned)results[k][s].error, (unsigned)results[k][s].error_a, (unsigned)results[k][s].error_b);
			return -1;
		}
	if (ps->check == 1 && f->has_ref) {
		uint32_t bytes, h = records_hash(VP9_SPUS, s, &bytes);

		if (h != f->ref_hash || bytes != f->ref_bytes) {
			if (ps->r->dec_bad++ < 5)
				log_line("  frame %d: records %u bytes hash %08x, the Mac's %u bytes %08x", i, (unsigned)bytes, (unsigned)h,
				         (unsigned)f->ref_bytes, (unsigned)f->ref_hash);
		}
	}
	f->m_e1 = results[0][s].ticks_total;
	f->m_e2 = results[1][s].ticks_total;
	for (int k = 0; k < VP9_SPUS; k++) {
		const vp9_result *e = &results[k][s];

		f->m_et[k][0] = e->ticks_tiles;
		f->m_et[k][1] = e->ticks_xchg;
		f->m_et[k][2] = e->ticks_finish;
		f->m_et[k][3] = e->ticks_modes;
		f->m_et[k][4] = e->ticks_tokens;
		f->m_et[k][5] = e->ticks_rest;
		f->m_ew[k][0] = e->ticks_wait_in;
		f->m_ew[k][1] = e->ticks_wait_out;
		f->m_ew[k][2] = e->ticks_wait_mv;
	}
	f->dec_e = f->m_e1 > f->m_e2 ? f->m_e1 : f->m_e2;
	f->m_e_end = pipe_ms(ps);
	f->show = er->show_frame || er->show_existing;
	f->type = er->show_existing ? 3 : er->frame_type == KEY_FRAME ? 0 : er->intra_only ? 2 : 1;
	if (er->show_existing) {
		fb = ps->slotfb[er->existing_idx];
		if (fb < 0) {
			log_line("  frame %d: shows the empty reference slot %u", i, (unsigned)er->existing_idx);
			return -1;
		}
		fbs[fb].disp++;
		ps->dfb[ps->ndisp] = fb;
		ps->dframe[ps->ndisp++] = i;
		return 1;
	}
	if ((int)er->width != fb_w || (int)er->height != fb_h) {
		log_line("  frame %d: %ux%u, the frame buffers are %dx%d", i, (unsigned)er->width, (unsigned)er->height, fb_w, fb_h);
		return -1;
	}
	for (fb = 0; fb < ps->nfb && (fbs[fb].refs || fbs[fb].writing || fbs[fb].readers || fbs[fb].disp); fb++)
		;
	for (t = 0; t < ps->ntask && tasks[t].used; t++)
		;
	if (fb == ps->nfb || t == ps->ntask)
		return 0;
	intra = er->frame_type == KEY_FRAME || er->intra_only;
	for (int k = 0; k < 3; k++) {
		refs[k] = intra ? -1 : ps->slotfb[er->ref_frame_idx[k]];
		if (!intra && refs[k] < 0) {
			log_line("  frame %d: reference slot %u is empty", i, (unsigned)er->ref_frame_idx[k]);
			return -1;
		}
	}
	{
		const int big = intra || !er->show_frame;
		int seam = 0;

		int seam_bal = 0;

		n = rows_order(s, sbr, recbuf[t], REC_CAP, 0, -1, &seam, &seam_bal);
		if (ps->bal)
			seam = seam_bal;
		/* split by tile columns: the left half's records first, the right half's after them (the same bytes in all) */
		tasks[t].tiles = n && ps->npix >= 2 && seam > 0 && (ps->split == 3 || (ps->split == 2 && big));
		if (tasks[t].tiles) {
			const uint32_t na = rows_order(s, sbr, recbuf[t], REC_CAP, seam, 0, NULL, NULL);
			const uint32_t oa = (na + 127) & ~127u;
			const uint32_t nb = oa < REC_CAP ? rows_order(s, sbr, recbuf[t] + oa, REC_CAP - oa, seam, 1, NULL, NULL) : 0;

			if (!na || !nb || na + nb != n) {
				log_line("  frame %d: its records do not split at superblock column %d (%u + %u of %u bytes)", i, seam, (unsigned)na,
				         (unsigned)nb, (unsigned)n);
				return -1;
			}
			tasks[t].na = na;
			tasks[t].nb = nb;
			tasks[t].oa = oa;
			tasks[t].seam = seam;
		}
	}
	if (!n) {
		log_line("  frame %d: its records do not go into superblock-row order (%u + %u bytes)", i, (unsigned)results[0][s].out_bytes,
		         (unsigned)results[1][s].out_bytes);
		return -1;
	}
	{
		ptask *tk = &tasks[t];
		pix_job *j = &tk->job;
		pix_prog *pp = prog_of(fb);

		memset(j, 0, sizeof(*j));
		j->flags = (er->refresh_frame_flags ? PIXJ_BORDERS : 0) | pix_flags;
		j->width = er->width;
		j->height = er->height;
		j->aw = (uint32_t)fb_aw;
		j->ah = (uint32_t)fb_ah;
		j->stride_y = (uint32_t)fb_sy;
		j->stride_c = (uint32_t)fb_sc;
		j->intra_frame = (uint32_t)intra;
		j->lossless = er->lossless;
		j->lf_level = er->lf_level;
		j->lf_sharpness = er->lf_sharpness;
		j->lf_delta_enabled = er->lf_delta_enabled;
		for (int k = 0; k < 4; k++)
			j->lf_ref_deltas[k] = er->lf_ref_deltas[k];
		j->lf_mode_deltas[0] = er->lf_mode_deltas[0];
		j->lf_mode_deltas[1] = er->lf_mode_deltas[1];
		j->records_bytes = n;
		j->records_ea = (uint64_t)(uintptr_t)recbuf[t];
		if (sbstore_run) {                  /* (set before the halves' jobs are copied from this one) */
			const uint32_t used = tk->tiles ? tk->oa + tk->nb : n;

			if (fb_aw <= STORE_COLS * 64 && used + 256 <= REC_CAP - STORE_BYTES) {
				j->flags |= PIXJ_SBSTORE;
				j->store_ea = (uint64_t)(uintptr_t)(recbuf[t] + REC_CAP - STORE_BYTES);
				j->store_rows = STORE_ROWS;
				sbstore_n++;
			} else
				sbstore_none++;
		}
		j->cur = fbs[fb].pf;
		j->prog_ea = (uint64_t)(uintptr_t)pp;
		for (int k = 0; k < 3; k++) {
			j->ref[k] = fbs[intra ? fb : refs[k]].pf;
			j->ref_prog_ea[k] = intra ? 0 : (uint64_t)(uintptr_t)prog_of(refs[k]);
			tk->refs[k] = refs[k];
			if (refs[k] >= 0)
				fbs[refs[k]].readers++;
		}
		tk->frame = i;
		tk->fb = fb;
		f->m_fb = fb;
		tk->used = 1;
		tk->rsx_slot = -1;
		tk->rsx_cmp_bad = 0;
		tk->rsx_want = rsx_run && !intra;
		tk->rsx_level = -1;
		tk->rr.mi_rows = ((int)er->height + 7) >> 3;
		tk->rr.mi_cols = ((int)er->width + 7) >> 3;
		tk->rr.parts = 1;
		tk->rr.rec[0] = recbuf[t];
		tk->rr.bytes[0] = n;
		tk->rr.pos[0] = tk->rr.pos[1] = 0;
		pp->rows = 0;                    /* nothing of this buffer's new frame is final yet */
		pp->lim_y = pp->lim_c = PIX_LIM_NONE;
		fbs[fb].writing = 1;
		memset(tk->csum, 0, sizeof(tk->csum));
		memset(tk->crow, 0, sizeof(tk->crow));
		memset(tk->ccol, 0, sizeof(tk->ccol));
		/* the big frames (alt-ref: not shown; key, intra-only) on two pixel SPUs: the frames after them wait for
		   their rows */
		tk->big = intra || !er->show_frame;
		tk->split = ps->split == 1 && ps->npix >= 2 && tk->big && (ps->big_lf < 0 || ps->big_lf >= split_ms);
		tk->left = 1 + (tk->split || tk->tiles);
		f->m_split = tk->split;
		f->m_tiles = tk->tiles;
		f->m_seam = tk->tiles ? tk->seam : 0;
		f->m_na = tk->tiles ? tk->na : 0;
		f->m_nb = tk->tiles ? tk->nb : 0;
		/* the stats the jobs add up (a split frame's two jobs both add theirs) */
		f->p_pass[0] = f->p_pass[1] = f->p_pass[2] = 0;
		f->p_inter = f->p_intra = f->p_resid = f->p_wref = f->p_wrec = f->p_wio = f->p_lfm = 0;
		f->p_coef = f->p_next = 0;
		f->p_plan = f->p_head = f->p_txw = f->p_mask = f->p_sbb = f->p_row = f->p_txl = 0;
		f->p_wrsx = f->p_pred = f->p_rsxb = 0;
		f->p_blocks = f->p_windows = f->p_slow = f->p_pref = f->p_lf = f->p_lfe = f->p_lf4 = f->p_lf8 = f->p_lf16 = 0;
		f->p_lftr = f->p_lfwait = f->m_wprog = f->m_whalf = 0;
		f->m_b_total = 0;
		ps->q[ps->qn++] = t * 2;
		if (tk->tiles) {
			pix_prog *lp = recp_of(fb), *rp = halfp_of(fb);

			lp->rows = rp->rows = 0;
			lp->lim_y = lp->lim_c = rp->lim_y = rp->lim_c = 0;
			tk->job2 = *j;
			j->flags |= PIXJ_HALF_A | (ps->lazy == 1 ? PIXJ_HALF_LAZY : ps->lazy == 2 ? PIXJ_LF_LAG2 : 0);   /* (3: left 1 row) */
			j->records_bytes = tk->na;
			j->rec_ea = (uint64_t)(uintptr_t)lp;
			j->peer_ea = (uint64_t)(uintptr_t)rp;
			j->seam = (uint32_t)tk->seam;
			j->prog_ea = 0;              /* the right half's: it goes last in every row */
			tk->job2.flags |= PIXJ_HALF_B | (ps->lazy == 1 ? PIXJ_HALF_LAZY : ps->lazy >= 2 ? PIXJ_LF_LAG2 : 0);   /* (3: right 2) */
			tk->job2.records_ea = j->records_ea + tk->oa;
			tk->job2.records_bytes = tk->nb;
			tk->job2.rec_ea = (uint64_t)(uintptr_t)rp;
			tk->job2.peer_ea = (uint64_t)(uintptr_t)lp;
			tk->job2.seam = (uint32_t)tk->seam;
			ps->q[ps->qn++] = t * 2 + 1;
			tk->rr.parts = 2;
			tk->rr.bytes[0] = tk->na;
			tk->rr.rec[1] = recbuf[t] + tk->oa;
			tk->rr.bytes[1] = tk->nb;
		}
		if (tk->split) {
			tk->rsx_want = 0;            /* (a frame split by passes: not with the RSX) */
			pix_prog *rp = recp_of(fb);

			rp->rows = 0;
			rp->lim_y = rp->lim_c = 0;
			tk->job2 = *j;
			j->flags |= PIXJ_PART_REC;
			j->rec_ea = (uint64_t)(uintptr_t)rp;
			j->prog_ea = 0;              /* the filtering job's */
			tk->job2.flags |= PIXJ_PART_LF;
			tk->job2.rec_ea = j->rec_ea;
			for (int k = 0; k < 3; k++)
				tk->job2.ref_prog_ea[k] = 0;
			ps->q[ps->qn++] = t * 2 + 1;
		}
		j->lfm_ea = tk->job2.lfm_ea = (uint64_t)(uintptr_t)lfmpix[t];   /* one buffer for both parts */
	}
	for (int k = 0; k < 8; k++)
		if (er->refresh_frame_flags & (1 << k)) {
			if (ps->slotfb[k] >= 0)
				fbs[ps->slotfb[k]].refs--;
			ps->slotfb[k] = fb;
			fbs[fb].refs++;
		}
	if (er->show_frame) {
		fbs[fb].disp++;
		ps->dfb[ps->ndisp] = fb;
		ps->dframe[ps->ndisp++] = i;
	}
	return 1;
}

/* the shown pictures whose frames are done, in order: their MD5 (check run) */
static void pipe_show(pipe_st *ps)
{
	while (ps->ddone < ps->ndisp && !fbs[ps->dfb[ps->ddone]].writing) {
		const int fb = ps->dfb[ps->ddone], shown = ps->ddone;
		frame *f = &ps->fr[ps->dframe[shown]];
		stream_result *r = ps->r;

		if (ps->check && shown < MD5_PICS) {
			char hex[33];
			int *ok = ps->check == 2 ? &r->md5t_ok : &r->md5_ok, *bad = ps->check == 2 ? &r->md5t_bad : &r->md5_bad;

			*(ps->check == 2 ? &r->md5t_checked : &r->md5_checked) += 1;
			picture_md5(&fbs[fb], hex);
			if (dump_run && shown == 0 && ps->check == 1) {   /* the first picture as raw I420, for a look on the Mac */
				char dp[160];
				FILE *df;

				snprintf(dp, sizeof(dp), "%s/dump_%s.yuv", TEE_LOG_DIR, r->name);
				df = fopen(dp, "wb");
				for (int y = 0; df && y < fb_h; y++)
					fwrite((const uint8_t *)(uintptr_t)fbs[fb].pf.y + (size_t)y * (size_t)fb_sy, 1, (size_t)fb_w, df);
				for (int y = 0; df && y < (fb_h + 1) / 2; y++)
					fwrite((const uint8_t *)(uintptr_t)fbs[fb].pf.u + (size_t)y * (size_t)fb_sc, 1, (size_t)(fb_w + 1) / 2, df);
				for (int y = 0; df && y < (fb_h + 1) / 2; y++)
					fwrite((const uint8_t *)(uintptr_t)fbs[fb].pf.v + (size_t)y * (size_t)fb_sc, 1, (size_t)(fb_w + 1) / 2, df);
				if (df)
					fclose(df);
			}
			f->md5_ok = shown < ps->nmd5 && !strcmp(hex, ps->md5s[shown]);
			if (f->md5_ok)
				(*ok)++;
			else if ((*bad)++ < 5)
				log_line("  picture %d (frame %d%s): md5 %s, ffmpeg %s", shown, ps->dframe[shown], ps->check == 2 ? ", tile check" : "", hex,
				         shown < ps->nmd5 ? ps->md5s[shown] : "-");
		}
		fbs[fb].disp--;
		ps->ddone++;
	}
}

/* pixel SPU p answered: its frame is done */
static int rsx_verified;                 /* frames checked by rsx_verify in this run */
static void rsx_verify(ptask *tk);

/* a hash over frame buffer fb's visible pixels as they are in memory now */
static uint64_t frame_hash(int fb)
{
	uint64_t h0 = 0x9E3779B97F4A7C15ull, h1 = 0xC2B2AE3D27D4EB4Full;

	for (int p = 0; p < 3; p++) {
		const uint8_t *base = (const uint8_t *)(uintptr_t)(p == 0 ? fbs[fb].pf.y : p == 1 ? fbs[fb].pf.u : fbs[fb].pf.v);
		const int w = p ? (fb_w + 1) / 2 : fb_w, h = p ? (fb_h + 1) / 2 : fb_h;
		const size_t st = (size_t)(p ? fb_sc : fb_sy);

		for (int y = 0; y < h; y++) {
			const uint8_t *q = base + (size_t)y * st;
			int x = 0;

			for (; x + 16 <= w; x += 16) {
				uint64_t a, b;

				memcpy(&a, q + x, 8);
				memcpy(&b, q + x + 8, 8);
				h0 = (h0 ^ a) * 0x100000001B3ull;
				h1 = (h1 ^ b) * 0x9FB21C651E98DF25ull;
			}
			for (; x < w; x++)
				h0 = (h0 ^ q[x]) * 0x100000001B3ull;
		}
	}
	return h0 ^ (h1 << 1 | h1 >> 63);
}

static uint32_t pix_stack_min = 0xFFFFFFFFu;   /* the least local store a pixel SPU's stack left unused (all jobs) */
static int bad_logged, bad_dumped;       /* frames reported by csum_where in this run; frames dumped since the app's start */

/* a frame whose checksum is not the check run's: in which superblock rows and columns its stores differed, whether the
   finished frame in memory is the check run's all the same, the RSX's row flags, and (the first two whose memory
   differs) the frame as raw I420 for a look on the Mac */
static void csum_where(pipe_st *ps, ptask *tk, const frame *f)
{
	char rows[160], cols[240], flags[2 * PIX_CSUM_ROWS + 4];
	const int sb_rows = (fb_h + 63) / 64;
	uint64_t h;
	int nr = 0, nc = 0, o;

	if (bad_logged++ >= 8)
		return;
	rows[0] = cols[0] = 0;
	o = 0;
	for (int k = 0; k < PIX_CSUM_ROWS; k++)
		if (f->m_crow[k] != tk->crow[k]) {
			nr++;
			o += snprintf(rows + o, sizeof(rows) - (size_t)o, " %d", k);
		}
	o = 0;
	for (int k = 0; k < PIX_CSUM_COLS; k++)
		if (f->m_ccol[k] != tk->ccol[k]) {
			nc++;
			o += snprintf(cols + o, sizeof(cols) - (size_t)o, " %d", k);
		}
	h = frame_hash(tk->fb);
	o = 0;
	flags[0] = 0;
	if (tk->rsx_slot >= 0)
		for (int k = 0; k < sb_rows && k < PIX_CSUM_ROWS; k++)
			o += snprintf(flags + o, sizeof(flags) - (size_t)o, "%x", (unsigned)rsx_mc_row_flags(tk->rsx_slot, k) & 15u);
	log_line("  frame %d (%s, seam %d, frame buffer %d): its stores differ from the check run's in %d superblock rows (%s ) and %d "
	         "columns (%s ); the finished frame in memory %s the check run's; RSX row flags %s (1 command buffer started over, 2 "
	         "vertex ring full, 4 two passes, 8 label within 100 us)", tk->frame, tk->tiles ? "split" : "whole", tk->seam, tk->fb,
	         nr, rows, nc, cols, h == f->m_hash ? "EQUALS" : "DIFFERS from", tk->rsx_slot >= 0 ? flags : "-");
	if (h != f->m_hash && bad_dumped < 2 && !rsx_hunt) {
		char dp[200];
		FILE *df;

		snprintf(dp, sizeof(dp), "%s/bad_%s_f%d_n%d.yuv", TEE_LOG_DIR, ps->r->name, tk->frame, bad_dumped);
		df = fopen(dp, "wb");
		for (int y = 0; df && y < fb_h; y++)
			fwrite((const uint8_t *)(uintptr_t)fbs[tk->fb].pf.y + (size_t)y * (size_t)fb_sy, 1, (size_t)fb_w, df);
		for (int y = 0; df && y < (fb_h + 1) / 2; y++)
			fwrite((const uint8_t *)(uintptr_t)fbs[tk->fb].pf.u + (size_t)y * (size_t)fb_sc, 1, (size_t)(fb_w + 1) / 2, df);
		for (int y = 0; df && y < (fb_h + 1) / 2; y++)
			fwrite((const uint8_t *)(uintptr_t)fbs[tk->fb].pf.v + (size_t)y * (size_t)fb_sc, 1, (size_t)(fb_w + 1) / 2, df);
		if (df) {
			fclose(df);
			bad_dumped++;
			log_line("  frame %d written to %s", tk->frame, dp);
		}
	}
}

static int pixel_done(pipe_st *ps, int p, uint32_t ans)
{
	const int e = ps->run[p], t = e >> 1, part = e & 1;
	const pix_result *pr = &mres[p];
	ptask *tk;
	frame *f;

	if (e < 0 || ((ans & 0xFFFFFF) >> 8) != ((part ? tasks[t].job2.seq : tasks[t].job.seq) & 0xFFFF)) {
		log_line("unexpected answer 0x%x from pixel SPU %d", (unsigned)ans, p);
		return -1;
	}
	tk = &tasks[t];
	f = &ps->fr[tk->frame];
	__asm__ volatile("sync" ::: "memory");
	ps->run[p] = -1;
	if (part == 0)                       /* the whole frame, its reconstruction, or its left half */
		f->p_total = pr->ticks_total;
	else {                               /* the filtering job, or the right half */
		f->m_b_total = pr->ticks_total;
		f->m_b_wait = pr->ticks_wait_half;
	}
	/* the counters add up: a job that did not do a part has zeros there */
	f->p_pass[0] += pr->ticks_pass1;
	f->p_pass[1] += pr->ticks_pass2;
	f->p_pass[2] += pr->ticks_pass3;
	f->p_inter += pr->ticks_inter;
	f->p_intra += pr->ticks_intra;
	f->p_resid += pr->ticks_resid;
	f->p_wref += pr->ticks_wait_ref;
	f->p_wrec += pr->ticks_wait_rec;
	f->p_wio += pr->ticks_wait_io;
	f->p_lfm += pr->ticks_lfmask;
	f->p_blocks += pr->blocks;
	f->p_windows += pr->ref_windows;
	f->p_slow += pr->slow_windows;
	f->p_pref += pr->prefetched;
	f->m_wprog += pr->ticks_wait_prog;
	f->m_whalf += pr->ticks_wait_half;
	if (tk->tiles)
		for (int k = 0; k < PIX_WAIT_ROWS; k++)
			ps->wrow[part][k] += pr->wait_rows[k] / tb_mhz / 1000.0;
	f->p_lf += pr->ticks_lf;
	f->p_lfe += pr->lf_edges;
	f->p_lf4 += pr->lf_f4;
	f->p_lf8 += pr->lf_f8;
	f->p_lf16 += pr->lf_f16;
	f->p_lftr += pr->ticks_lf_tr;
	f->p_coef += pr->ticks_coef;            /* pass 1: finding where a block's transform data end */
	f->p_next += pr->ticks_next;            /* pass 1: the next block's head, its windows planned and asked for */
	f->p_plan += pr->ticks_plan;
	f->p_head += pr->ticks_head;
	f->p_txw += pr->ticks_txwalk;
	f->p_mask += pr->ticks_mask;
	f->p_sbb += pr->ticks_sbbegin;
	f->p_row += pr->ticks_rowdone;
	f->p_txl += pr->ticks_txloop;
	rsx_cmp_blocks += pr->rsx_cmp_blocks;
	rsx_cmp_bytes += pr->rsx_cmp_bytes;
	if (pr->rsx_cmp_bad) {
		tk->rsx_cmp_bad = 1;
		if (rsx_cmp_bad < 12)
			log_line("  frame %d part %d: the RSX's bytes differed from the SPU's own prediction in %u of %u blocks (%u bytes); the "
			         "first: block at mi %u,%u (size index %u), plane %u pixel %u,%u: RSX %u, SPU %u; its superblock was fetched "
			         "%.1f us after this SPU %s the row's label; read again at once it was %s; row flags 0x%x", tk->frame, part + 1,
			         (unsigned)pr->rsx_cmp_bad, (unsigned)pr->rsx_cmp_blocks, (unsigned)pr->rsx_cmp_bytes,
			         (unsigned)(pr->rsx_cmp_first >> 16), (unsigned)(pr->rsx_cmp_first & 0xFFFF), (unsigned)(pr->rsx_cmp_vals >> 16),
			         (unsigned)(pr->rsx_cmp_at >> 28), (unsigned)(pr->rsx_cmp_at & 0x3FFF), (unsigned)((pr->rsx_cmp_at >> 14) & 0x3FFF),
			         (unsigned)((pr->rsx_cmp_vals >> 8) & 255), (unsigned)(pr->rsx_cmp_vals & 255), pr->rsx_cmp_age / tb_mhz,
			         pr->rsx_cmp_waited ? "had waited for" : "found", pr->rsx_cmp_again ? "DIFFERENT (the pixels came later)" :
			         "the same", tk->rsx_slot >= 0 ? (unsigned)rsx_mc_row_flags(tk->rsx_slot, (int)(pr->rsx_cmp_first >> 19)) : 0u);
		rsx_cmp_bad += pr->rsx_cmp_bad;
	}
	rsx_chk_n += pr->rsx_chk_n;
	if (pr->rsx_chk_bad && rsx_chk_bad++ < 12)
		log_line("  frame %d part %d: %u of %u superblocks' predictions changed between their fetch and their end; the first at "
		         "row %u column %u, fetched %.1f us after this SPU %s the row's label", tk->frame, part + 1,
		         (unsigned)pr->rsx_chk_bad, (unsigned)pr->rsx_chk_n, (unsigned)(pr->rsx_chk_first >> 16),
		         (unsigned)(pr->rsx_chk_first & 0xFFFF), pr->rsx_chk_age / tb_mhz, pr->rsx_chk_waited ? "had waited for" : "found");
	f->p_wrsx += pr->ticks_wait_rsx;
	f->p_pred += pr->ticks_pred;
	f->p_rsxb += pr->rsx_blocks;
	f->p_lfwait += pr->ticks_lf_wait;
	for (int k = 0; k < 4; k++)
		tk->csum[k] += pr->csum[k];      /* the parts' bytes: lane by lane, as one job sums them */
	if (pr->stack_free < pix_stack_min)
		pix_stack_min = pr->stack_free;
	for (int k = 0; k < PIX_CSUM_ROWS; k++)
		tk->crow[k] += pr->csum_row[k];
	for (int k = 0; k < PIX_CSUM_COLS; k++)
		tk->ccol[k] += pr->csum_col[k];
	if (pr->status != PIX_OK) {
		log_line("  frame %d: pixel SPU %d status %u (part %d of %d)", tk->frame, p, (unsigned)pr->status, part + 1,
		         1 + (tk->split || tk->tiles));
		ps->bad = 1;
	}
	if (--tk->left > 0)
		return 0;                        /* the other part still runs */
	if (tk->big)
		ps->big_lf = (f->p_pass[1] + f->p_pass[2]) / tb_mhz / 1000.0;
	f->m_p_end = pipe_ms(ps);
	f->decoded = 1;
	if (ps->check == 1) {
		memcpy(f->m_csum, tk->csum, sizeof(f->m_csum));
		memcpy(f->m_crow, tk->crow, sizeof(f->m_crow));
		memcpy(f->m_ccol, tk->ccol, sizeof(f->m_ccol));
		f->m_hash = frame_hash(tk->fb);
		f->m_alone = f->p_total;
	} else {
		f->m_csum_ok = !memcmp(f->m_csum, tk->csum, sizeof(f->m_csum));
		if (ps->check == 2 && !f->m_csum_ok && ps->r->tcsum_bad++ < 5)
			log_line("  frame %d (tile check, %s): checksum differs from the check run's", tk->frame, tk->tiles ? "split" : "whole");
		if (!f->m_csum_ok)
			csum_where(ps, tk, f);
	}
	fbs[tk->fb].writing = 0;
	for (int k = 0; k < 3; k++)
		if (tk->refs[k] >= 0)
			fbs[tk->refs[k]].readers--;
	if (tk->rsx_slot >= 0 && ps->check != 1 && (!f->m_csum_ok || tk->rsx_cmp_bad) && rsx_verified < 3) {
		rsx_verified++;
		rsx_verify(tk);
	}
	if (rsx_auto_run && tk->rsx_level >= 0 && tk->rsx_level == rsx_level) {
		/* (frames given another level before the last change are not counted) */
		rsx_ep_ms += (f->p_total + (tk->split || tk->tiles ? f->m_b_total : 0)) / tb_mhz / 1000.0;
		if (++rsx_ep_n >= RSX_EPOCH) {
			const double ms = rsx_ep_ms / rsx_ep_n;

			rsx_ep_ms = 0;
			rsx_ep_n = 0;
			rsx_epoch_end(ms);
		}
	}
	if (tk->rsx_slot >= 0)
		rsx_mc_end(tk->rsx_slot);
	tk->rsx_slot = -1;
	tk->used = 0;
	ps->pdone++;
	return 0;
}

/* a task's records, superblock row sb_row, as rectangles for the RSX (rsx_mc's worker thread calls it row by row) */
static void rec_rowfn(void *user, int sb_row, rsxmc_lists *L)
{
	ptask *tk = user;
	rsxmc_geom g = *rsx_mc_geom();

	g.sizes = tk->rsx_sizes;
	g.sizes2 = tk->rsx_sizes2;
	g.compound = tk->rsx_two;
	for (int i = 0; i < tk->rr.parts; i++)
		tk->rr.pos[i] = rsxmc_build_row(L, &g, tk->rr.rec[i], tk->rr.bytes[i], tk->rr.pos[i], tk->rr.mi_rows, tk->rr.mi_cols,
		                                sb_row);
}

/* a frame of an RSX run whose checksum differs: its prediction surface (still in its slot) against the C model fed
   the same records and references - is the surface wrong, or did the pixel SPUs read it too early? (About a second
   on the PPU.) */
static void rsx_verify(ptask *tk)
{
	rsxmc_geom gv = *rsx_mc_geom();
	const rsxmc_geom *g = &gv;
	const uint8_t *surf = rsx_mc_surface(tk->rsx_slot);
	uint8_t *mid = malloc((size_t)g->aw * (RSXMC_MID_H + RSXMC_STORE_H)), *store = mid ? mid + (size_t)g->aw * RSXMC_MID_H : NULL;
	rsxmc_tex tex[3][3];
	rsxmc_lists L;
	uint32_t pos[2] = { 0, 0 }, total = 0;
	int rows_bad = 0;

	gv.sizes = tk->rsx_sizes;
	gv.sizes2 = tk->rsx_sizes2;
	gv.compound = tk->rsx_two;
	if (!mid)
		return;
	memset(&L, 0, sizeof(L));
	for (int k = 0; k < 3; k++)
		for (int p = 0; p < 3; p++) {
			const int b = p ? PIX_BORDER_C : PIX_BORDER_Y, st = p ? (int)tk->job.stride_c : (int)tk->job.stride_y;
			const uint64_t vis = p == 0 ? tk->job.ref[k].y : p == 1 ? tk->job.ref[k].u : tk->job.ref[k].v;

			tex[k][p].p = (const uint8_t *)(uintptr_t)(vis - (uint64_t)b * (uint64_t)st - (uint64_t)b);
			tex[k][p].w = tex[k][p].pitch = st;
			tex[k][p].h = (p ? g->ah / 2 : g->ah) + 2 * b;
		}
	for (uintptr_t a = (uintptr_t)surf & ~(uintptr_t)127;
	     a < (uintptr_t)surf + (g->strips ? RSXMC_STRIP_BYTES(g) : (size_t)g->aw * (size_t)g->ah * 3 / 2); a += 128)
		__asm__ volatile("dcbf 0,%0" : : "r"(a) : "memory");   /* (the RSX wrote it: nothing of it from the PPU's cache) */
	__asm__ volatile("sync" ::: "memory");
	for (int row = 0; row < (tk->rr.mi_rows + 7) >> 3; row++) {
		rsxmc_diff d;
		uint32_t n;

		rsxmc_reset(&L);
		for (int i = 0; i < tk->rr.parts; i++)
			pos[i] = rsxmc_build_row(&L, g, tk->rr.rec[i], tk->rr.bytes[i], pos[i], tk->rr.mi_rows, tk->rr.mi_cols, row);
		n = rsxmc_compare(&L, g, tex, surf, g->strips ? RSXMC_STRIP_PITCH(g) : g->aw, mid, g->aw, store, g->aw, &d);
		total += n;
		if (n && rows_bad++ < 4)
			log_line("    row %d: %u bytes in %u of %u rectangles differ; the first: list %d rectangle %u (%d,%d-%d,%d source %+d,%+d "
			         "kernel %d/%d) at %d,%d: RSX %d, C %d; the row reads reference rows up to y %d %d %d, c %d %d %d", row,
			         (unsigned)n, (unsigned)d.rects_bad, (unsigned)L.rects, d.list, (unsigned)d.index, d.rect.x0, d.rect.y0, d.rect.x1,
			         d.rect.y1, d.rect.dx, d.rect.dy, d.rect.set, d.rect.pos, d.x, d.y, d.got, d.want, (int)L.need_y[0],
			         (int)L.need_y[1], (int)L.need_y[2], (int)L.need_c[0], (int)L.need_c[1], (int)L.need_c[2]);
	}
	log_line("  frame %d: its RSX prediction surface against the C model: %u bytes differ in %d rows%s", tk->frame, (unsigned)total,
	         rows_bad, total ? "" : " (the surface is right: the pixel SPUs read something else, or a reference differed)");
	rsxmc_free(&L);
	free(mid);
}

/* the tasks that want the RSX and have no slot there yet, in decode order: a slot each while there are free ones (their
   jobs are not started before). Returns whether anything changed */
static int rsx_assign(void)
{
	int moved = 0;

	for (;;) {
		ptask *tk = NULL;
		rsx_mc_desc d;
		pix_frame pred;
		uint32_t pitch, base;
		uint64_t lab;
		int slot;

		for (int t = 0; t < NREC; t++)
			if (tasks[t].used && tasks[t].rsx_want && tasks[t].rsx_slot < 0 && (!tk || tasks[t].frame < tk->frame))
				tk = &tasks[t];
		if (!tk)
			break;
		if (rsx_mc_failed()) {              /* no more rows from the RSX: this frame on the SPUs alone */
			tk->rsx_want = 0;
			moved = 1;
			continue;
		}
		memset(&d, 0, sizeof(d));
		for (int k = 0; k < 3; k++) {
			d.ref[k] = tk->job.ref[k];
			d.prog[k] = (const pix_prog *)(uintptr_t)tk->job.ref_prog_ea[k];
		}
		d.stride_y = tk->job.stride_y;
		d.stride_c = tk->job.stride_c;
		d.sb_rows = (tk->rr.mi_rows + 7) >> 3;
		d.order = tk->frame;
		d.fn = rec_rowfn;
		d.user = tk;
		{                                   /* (before the slot is taken: its rows are built from then on) */
			const int level = rsx_auto_run ? rsx_level : -1;

			if (level == 0) {               /* this frame without the RSX */
				tk->rsx_want = 0;
				tk->rsx_level = 0;
				rsx_level_n[0]++;
				moved = 1;
				continue;
			}
			tk->rsx_sizes = level < 0 ? rsx_sizes_run : rsx_lv[level].sizes;
			tk->rsx_sizes2 = level < 0 ? 0 : rsx_lv[level].sizes2;
			tk->rsx_two = level < 0 ? rsx_two_run : rsx_lv[level].two && rsx_two_run;
			slot = rsx_mc_begin(&d, &pred, &pitch, &lab, &base);
			if (slot < 0)
				break;
			tk->rsx_level = level;
			if (level >= 0)
				rsx_level_n[level]++;
		}
		tk->rsx_slot = slot;
		for (int part = 0; part < 1 + tk->tiles; part++) {
			pix_job *j = part ? &tk->job2 : &tk->job;

			j->flags |= PIXJ_RSX_PRED | (rsx_check_run ? PIXJ_RSX_CHECK : 0) | (rsx_reread_run ? PIXJ_RSX_REREAD : 0) |
			            (tk->rsx_two ? PIXJ_RSX_COMPOUND : 0) | (rsx_mc_geom()->strips ? PIXJ_RSX_STRIPS : 0);
			j->pred = pred;
			j->pred_pitch_y = j->pred_pitch_c = pitch;
			j->pred_lab_ea = lab;
			j->pred_lab_base = base;
			j->rsx_sizes = (tk->rsx_sizes & 0x1FFF) | (tk->rsx_two ? (tk->rsx_sizes2 & 0x1FFF) << 16 : 0);
			if (rsx_marker_run) {
				j->flags |= PIXJ_RSX_MARKER;
				rsx_mc_marker(slot, &j->pred_lab_ea, &j->pred_lab_base);
			}
		}
		moved = 1;
	}
	return moved;
}

/* the whole decoder on 6 SPEs: entropy frames run ahead (DEPTH per SPU), pixel jobs go to the free pixel SPUs in decode
   order (the references' frames run already or are done, so a job's waits always end), npix of them. check 1: the
   records against the Mac's, every shown picture's MD5, the checksums kept; check 0: no checks on the PPU, the
   checksums compared. Returns the wall time in ms, -1 when an SPU stopped answering */
static double run_pipe(frame *fr, int nfr, char (*md5s)[33], int nmd5, stream_result *r, int check, int npix, int split, int bal,
                       int lazy, int depth, int ntask, int nfb)
{
	pipe_st ps;
	sys_event_t ev;
	double wall;

	memset(&ps, 0, sizeof(ps));
	ps.fr = fr;
	ps.nfr = nfr;
	ps.check = check;
	ps.npix = npix;
	ps.split = split;
	ps.bal = bal;
	ps.lazy = lazy;
	ps.depth = depth;
	ps.ntask = ntask;
	ps.nfb = nfb;
	ps.big_lf = -1;
	ps.md5s = md5s;
	ps.nmd5 = nmd5;
	ps.r = r;
	ps.dfb = malloc(sizeof(int) * (size_t)nfr);
	ps.dframe = malloc(sizeof(int) * (size_t)nfr);
	if (!ps.dfb || !ps.dframe) {
		free(ps.dfb);
		free(ps.dframe);
		log_line("%s: ERROR: cannot allocate pipeline frame queues (%d frames)", r->name, nfr);
		return -1;
	}
	for (int k = 0; k < 8; k++)
		ps.slotfb[k] = -1;
	for (int k = 0; k < NFB; k++)
		fbs[k].refs = fbs[k].writing = fbs[k].readers = fbs[k].disp = 0;
	for (int k = 0; k < NREC; k++)
		tasks[k].used = 0;
	for (int p = 0; p < NPIX; p++)
		ps.run[p] = -1;
	while (sysEventQueueReceive(queue, &ev, 1) == 0)
		;
	rsx_verified = 0;
	sbstore_n = sbstore_none = 0;
	rsx_lv_max = rsx_two_run ? RSX_LEVELS - 1 : 3;
	rsx_best = rsx_level = 3;
	rsx_ep_ms = rsx_best_ms = 0;
	rsx_ep_n = rsx_epoch = rsx_moves = 0;
	rsx_next_try[0] = rsx_next_try[1] = 1;
	rsx_backoff[0] = rsx_backoff[1] = 2;
	rsx_phase = 0;
	rsx_dir_last = 0;                    /* (the first trial: a level up) */
	memset(rsx_level_n, 0, sizeof(rsx_level_n));
	bad_logged = 0;
	rsx_chk_n = rsx_chk_bad = 0;
	rsx_cmp_blocks = rsx_cmp_bad = rsx_cmp_bytes = 0;
	if (rsx_run && rsx_mc_start() != 0) {
		log_line("%s: the RSX prediction did not start - this run on the SPUs alone", r->name);
		rsx_run = 0;
	}
	ps.t0 = sysGetSystemTime();
	for (;;) {
		int busy = 0, e_wait = 0, moved;

		/* everything that can go on without an answer, until nothing can */
		do {
			moved = 0;
			/* entropy: DEPTH frames ahead per SPU, half the tile columns each */
			while (!ps.bad && !cancel_flag && ps.e_next < nfr && ps.e_next - ps.e_done < ps.depth) {
				const int slot = ps.e_next % DEPTH;

				fseq++;
				for (int k = 0; k < VP9_SPUS; k++) {
					vp9_job *j = &jobs[k][slot];

					memset(j, 0, sizeof(*j));
					j->seq = ++seq;
					j->flags = ps.e_next == 0 ? JOB_RESET : 0;
					j->frame_size = fr[ps.e_next].size;
					j->data_size = fr[ps.e_next].padded;
					j->data_ea = (uint64_t)(uintptr_t)fr[ps.e_next].data;
					j->out_ea = (uint64_t)(uintptr_t)outmem[k][slot];
					j->out_cap = OUT_CAP;
					j->part = (uint32_t)k;
					j->parts = VP9_SPUS;
					j->fseq = fseq;
					j->mv_ea[0] = (uint64_t)(uintptr_t)mvmem[0];
					j->mv_ea[1] = (uint64_t)(uintptr_t)mvmem[1];
					j->xchg_ea = (uint64_t)(uintptr_t)xchgmem;
					j->result_ea = (uint64_t)(uintptr_t)&results[k][slot];
					j->mv_bytes = MV_BYTES;
					j->rowoff_ea = (uint64_t)(uintptr_t)rowoffmem[slot];
				}
				__asm__ volatile("sync" ::: "memory");
				for (int k = 0; k < VP9_SPUS; k++)
					if (sysSpuThreadWriteMb(threads[k], (u32)(uintptr_t)&jobs[k][slot]) != 0) {
						log_line("mailbox of SPU %d refused a job", k);
						hung = 1;
						goto out;
					}
				ps.e_next++;
				moved = 1;
			}
			/* the shown pictures whose frames are done (frees their buffers) */
			{
				const int d = ps.ddone;

				pipe_show(&ps);
				moved |= ps.ddone != d;
			}
			/* the frames both entropy SPUs have answered, in order */
			while (!ps.bad && ps.e_done < ps.e_next && ps.e_got[ps.e_done % DEPTH] == VP9_SPUS) {
				const int rc = take_frame(&ps, ps.e_done);

				if (rc < 0) {
					ps.bad = 1;
					r->dec_bad++;
					break;
				}
				if (rc == 0)
					break;                   /* a frame buffer or a records buffer frees up with a pixel job */
				ps.e_got[ps.e_done % DEPTH] = 0;
				ps.e_done++;
				moved = 1;
			}
			if (rsx_run)
				moved |= rsx_assign();
			/* pixel jobs to the free pixel SPUs, in decode order */
			for (int p = 0; p < ps.npix && ps.qn > 0; p++)
				if (ps.run[p] < 0) {
					const int e = ps.q[0];
					ptask *tk = &tasks[e >> 1];
					pix_job *j = (e & 1) ? &tk->job2 : &tk->job;

					if (tk->rsx_want && tk->rsx_slot < 0)
						break;                   /* its slot at the RSX comes with another frame's end */
					memmove(ps.q, ps.q + 1, sizeof(int) * (size_t)(--ps.qn));
					j->seq = ++seq;
					j->result_ea = (uint64_t)(uintptr_t)&mres[p];
					if (e & 1) {
						fr[tk->frame].m_spu2 = p;
						fr[tk->frame].m_b_start = pipe_ms(&ps);
					} else {
						fr[tk->frame].m_spu = p;
						fr[tk->frame].m_p_start = pipe_ms(&ps);
					}
					__asm__ volatile("sync" ::: "memory");
					if (sysSpuThreadWriteMb(threads[PIX_SPU + p], (u32)(uintptr_t)j) != 0) {
						log_line("mailbox of pixel SPU %d refused a job", p);
						hung = 1;
						goto out;
					}
					ps.run[p] = e;
					moved = 1;
				}
		} while (moved);
		for (int p = 0; p < NPIX; p++)
			busy += ps.run[p] >= 0;
		for (int k = 0; k < VP9_SPUS; k++)
			e_wait |= ps.e_ans[k] < ps.e_next;
		if (!busy && !e_wait && ps.qn == 0) {
			if (ps.bad || cancel_flag || (ps.e_done == nfr && ps.ddone == ps.ndisp))
				break;
			log_line("the pipeline stands still: entropy %d/%d frames taken, %d pictures of %d checked", ps.e_done, nfr, ps.ddone,
			         ps.ndisp);
			ps.bad = 1;
			r->dec_bad++;
			break;
		}
		ppu_w0 = sysGetSystemTime();
		ppu_rc = sysEventQueueReceive(queue, &ev, autoquit_flag ? WAIT_US_RPCS3 : PIX_WAIT_US);
		ppu_wait_us += sysGetSystemTime() - ppu_w0;  /* the PPU's idle time: waiting for an SPU's answer */
		if (ppu_rc != 0) {
			log_line("an SPU did not answer in time (entropy %d/%d frames, pixels %d done)", ps.e_done, ps.e_next, ps.pdone);
			hung = 1;
			goto out;
		}
		{
			int k;

			for (k = 0; k < PIX_SPU + NPIX && threads[k] != (sys_spu_thread_t)ev.data_1; k++)
				;
			if (k < VP9_SPUS) {
				const int slot = ps.e_ans[k] % DEPTH;

				if (ps.e_ans[k] >= ps.e_next || ((ev.data_2 & 0xFFFFFF) >> 8) != (jobs[k][slot].seq & 0xFFFF)) {
					log_line("unexpected answer 0x%llx from entropy SPU %d", (unsigned long long)ev.data_2, k);
					hung = 1;
					goto out;
				}
				__asm__ volatile("sync" ::: "memory");
				ps.e_got[slot]++;
				ps.e_ans[k]++;
			} else if (k >= PIX_SPU && k < PIX_SPU + NPIX) {
				if (pixel_done(&ps, k - PIX_SPU, (uint32_t)ev.data_2) != 0) {
					hung = 1;
					goto out;
				}
			} else {
				log_line("an answer from an unknown SPU thread 0x%llx", (unsigned long long)ev.data_1);
				hung = 1;
				goto out;
			}
		}
	}
	wall = pipe_ms(&ps);
	if (sbstore_run)
		log_line("%s: superblock store (%d rows, in the records buffer's end): %u frames had one, %u had records too large for it",
		         r->name, STORE_ROWS, (unsigned)sbstore_n, (unsigned)sbstore_none);
	if (rsx_run) {
		rsx_mc_stop();
		rsx_mc_report(r->name);
		if (rsx_mc_failed())
			ps.bad = 1;
		if (rsx_auto_run)
			log_line("%s: the RSX's share chosen by trying (%d epochs of %d frames, %d changes; held at the end: level %d, %.2f ms "
			         "of SPU time a frame): frames without the RSX %u; one reference from 32x32 on %u, from 16x16 on %u, all "
			         "sizes %u; and two references from 32x32 on %u, from 16x16 on %u, all %u", r->name, rsx_epoch, RSX_EPOCH,
			         rsx_moves, rsx_best, rsx_best_ms, (unsigned)rsx_level_n[0], (unsigned)rsx_level_n[1], (unsigned)rsx_level_n[2],
			         (unsigned)rsx_level_n[3], (unsigned)rsx_level_n[4], (unsigned)rsx_level_n[5], (unsigned)rsx_level_n[6]);
		if (rsx_reread_run)
			log_line("%s: re-read check: %u superblocks (every row's first two of each half) read again at their row's end, in %u "
			         "jobs some had changed", r->name, (unsigned)rsx_chk_n, (unsigned)rsx_chk_bad);
		if (rsx_check_run)
			log_line("%s: prediction check: %llu blocks compared with the SPUs' own predictions, %llu differed (%llu bytes); %u "
			         "superblocks read twice, in %u jobs some changed in between", r->name, (unsigned long long)rsx_cmp_blocks,
			         (unsigned long long)rsx_cmp_bad, (unsigned long long)rsx_cmp_bytes, (unsigned)rsx_chk_n, (unsigned)rsx_chk_bad);
	}
	log_line("ppu: waited for SPU answers %.1f of %.1f ms (PPU busy %.1f %%)", ppu_wait_us / 1000.0, wall,
	         wall > 0 ? 100.0 * (1.0 - ppu_wait_us / 1000.0 / wall) : 0.0);
	ppu_wait_us = 0;
	if (!check && nfr > 0) {                 /* where in the frame the split halves wait for each other */
		char buf[640];
		int n = 0;

		for (int k = 0; k < PIX_WAIT_ROWS && n < (int)sizeof(buf) - 24; k++)
			n += snprintf(buf + n, sizeof(buf) - (size_t)n, " %d:%.2f/%.2f", k, ps.wrow[0][k] / nfr, ps.wrow[1][k] / nfr);
		log_line("%s: seam waits per superblock row (ms per coded frame, left/right half):%s", r->name, buf);
	}
	free(ps.dfb);
	free(ps.dframe);
	if (check == 1) {
		r->dec_frames = ps.e_done;
		r->dec_shown = ps.ndisp;
	}
	if (ps.bad || cancel_flag || ps.e_done != nfr || ps.ddone != ps.ndisp) {
		log_line("%s: ERROR: incomplete pipeline: entropy %d/%d, pixels %d/%d, shown %d/%d%s", r->name,
		         ps.e_done, nfr, ps.pdone, nfr, ps.ddone, ps.ndisp, cancel_flag ? " (cancelled)" : "");
		return -1;
	}
	return wall;
out:
	if (rsx_run) {
		rsx_mc_stop();
		rsx_mc_report(r->name);
	}
	free(ps.dfb);
	free(ps.dframe);
	return -1;
}

/* Return one bounded IVF packet; EOF only at a complete packet boundary. */
/* the packets read since ivf_packets was set to 0, and the first and the last one's time stamps: the stream's real
   picture rate (an IVF made from a WebM carries a time base of 1/1000 s in its header, not the picture rate) */
static int ivf_packets;
static uint64_t ivf_pts0, ivf_pts1;

static int read_ivf_packet(FILE *input, long file_size, uint8_t **packet, size_t *capacity, size_t *size)
{
	uint8_t h[12];
	long pos = ftell(input);
	size_t n;
	if (pos == file_size) return 0;
	if (pos < 0 || pos > file_size || file_size - pos < 12 || fread(h, 1, 12, input) != 12) {
		log_line("IVF ERROR: truncated packet header at %ld", pos); return -1;
	}
	n = le32(h);
	ivf_pts1 = (uint64_t)le32(h + 4) | (uint64_t)le32(h + 8) << 32;
	if (!ivf_packets++)
		ivf_pts0 = ivf_pts1;
	if (!n || n > (size_t)(file_size - pos - 12) || n > UINT32_MAX - 256u) {
		log_line("IVF ERROR: invalid/truncated packet at %ld (%u bytes)", pos, (unsigned)n); return -1;
	}
	if (n > *capacity) {
		uint8_t *tmp = realloc(*packet, n);
		if (!tmp) {
			log_line("IVF ERROR: cannot allocate packet buffer (%u bytes)", (unsigned)n); return -1;
		}
		*packet = tmp;
		*capacity = n;
	}
	if (fread(*packet, 1, n, input) != n) {
		log_line("IVF ERROR: packet read failed at %ld", pos); return -1;
	}
	/* Validate the index before vp9_superframe forms pointers from its sizes. */
	{
		const uint8_t marker = (*packet)[n - 1];
		if ((marker & 0xe0) == 0xc0) {
			const int count = (marker & 7) + 1, mag = ((marker >> 3) & 3) + 1;
			const size_t index = 2 + (size_t)count * (size_t)mag;
			if (n >= index && (*packet)[n - index] == marker) {
				const uint8_t *p = *packet + n - index + 1;
				size_t remaining = n - index;
				for (int i = 0; i < count; i++) {
					size_t bytes = 0;
					for (int j = 0; j < mag; j++) bytes |= (size_t)*p++ << (j * 8);
					if (!bytes || bytes > remaining) {
						log_line("IVF ERROR: invalid superframe index at %ld", pos); return -1;
					}
					remaining -= bytes;
				}
			}
		}
	}
	*size = n;
	return 1;
}

/* EPPU: a second PPU thread busy all the while beside the parser - integer work in its cache, standing in for an app's
   own thread (the player's display, sound and network) */
static volatile int eppu_stop;
static volatile uint32_t eppu_sink;

static void eppu_busy(void *arg)
{
	uint32_t a = 1, b = 2;

	(void)arg;
	while (!eppu_stop) {
		for (int i = 0; i < 4096; i++) {
			a = a * 1664525u + 1013904223u;
			b ^= a >> 7;
		}
		eppu_sink = b;
	}
}

/* EPPU: the stream's frames through the parser on the PPU, in decode order, in this thread - the C code of the SPU
   program without its SPU paths, as run D does it - every frame's records against the Mac's. busy: with eppu_busy on
   a second PPU thread meanwhile */
static void eppu_run(const char *name, frame *fr, int nfr, int busy)
{
	uint8_t *rec = memalign(128, PPU_CAP);
	vp9_parser *pp = calloc(1, sizeof(vp9_parser));
	void *th = NULL;
	double sum = 0, mx = 0;
	int done = 0, bad = 0, nref = 0;
	uint64_t w0, w1;

	if (!rec || !pp) {
		log_line("%s: EPPU: no memory for the PPU run", name);
		goto out;
	}
	if (busy) {
		eppu_stop = 0;
		th = tv9p_thread_start(eppu_busy, NULL, 1000, "eppu_busy");
		if (!th) {
			log_line("%s: EPPU: the second PPU thread did not start", name);
			goto out;
		}
		usleep(20000);
	}
	vp9_parser_init(pp);
	w0 = __gettime();
	for (int i = 0; i < nfr && !cancel_flag; i++) {
		char err[120];
		const uint64_t t0 = __gettime();
		const long n = vp9_parse_frame(pp, fr[i].data, fr[i].size, rec, PPU_CAP, err, sizeof(err));
		const double ms = (double)(__gettime() - t0) / tb_mhz / 1000.0;

		done++;
		sum += ms;
		if (ms > mx)
			mx = ms;
		if (n < 0) {
			log_line("  %s: EPPU frame %d: %s", name, i, err);
			bad++;
			break;
		}
		if (fr[i].has_ref) {
			nref++;
			if ((uint32_t)n != fr[i].ref_bytes || vp9_records_hash(VP9_HASH_INIT, rec, (size_t)n) != fr[i].ref_hash) {
				if (bad++ < 3)
					log_line("  %s: EPPU frame %d: records differ from the Mac's", name, i);
			}
		}
	}
	w1 = __gettime();
	vp9_parser_free(pp);
	log_line("%s: EPPU %d frames on one PPU thread%s in %.2f s = %.3f ms a frame (max %.3f); records: %d of %d frames "
	         "differ from the Mac's%s", name, done, busy ? ", a second one busy beside it" : " (the second one idle)",
	         (double)(w1 - w0) / tb_mhz / 1e6, done ? sum / done : 0.0, mx, bad, nref, bad ? "  <== DIFFERS" : "");
out:
	if (th) {
		eppu_stop = 1;
		tv9p_thread_join(th);
	}
	free(pp);
	free(rec);
}

static uint32_t le32_ivf_w, le32_ivf_h;

static int run_stream(const char *name, stream_result *r)
{
	char path[160];
	uint8_t *packet = NULL, *arena = NULL, *refs = NULL, *ppu_rec = NULL;
	FILE *input = NULL;
	size_t packet_cap = 0, arena_used = 0, arena_cap = 0;
	frame *fr = NULL;
	int nfr = 0, rc = -1, nref = 0, rate = 0, scale = 0;
	uint64_t total_bytes = 0;
	uint8_t header[32];
	long file_size, data_start;

	memset(r, 0, sizeof(*r));
	snprintf(r->name, sizeof(r->name), "%.*s", (int)strlen(name) - 4, name);
	snprintf(path, sizeof(path), "%s/%s", stream_dir, name);
	/* The preceding stream has drained its SPU jobs. Do not retain its image buffers while loading the next one. */
	fb_release();
	log_line("%s: loading IVF packet by packet (limit %d)", name, frame_limit);
	input = fopen(path, "rb");
	if (!input || fseek(input, 0, SEEK_END) || (file_size = ftell(input)) < 32 ||
	    fseek(input, 0, SEEK_SET) || fread(header, 1, 32, input) != 32 ||
	    memcmp(header, "DKIF", 4) || memcmp(header + 8, "VP90", 4)) {
		log_line("%s: ERROR: cannot read IVF VP9 header", name);
		goto out;
	}
	data_start = header[6] | header[7] << 8;
	if (data_start < 32 || data_start > file_size) {
		log_line("%s: ERROR: invalid IVF header size", name);
		goto out;
	}
	rate = (int)le32(header + 16);
	scale = (int)le32(header + 20);
	le32_ivf_w = (uint32_t)(header[12] | header[13] << 8);
	le32_ivf_h = (uint32_t)(header[14] | header[15] << 8);
	/* First count aligned frames; then read directly into the DMA arena. Only one packet is duplicated,
	   never the entire IVF. Disk reads stay outside the measured decoder runs. */
	for (int pass = 0; pass < 2; pass++) {
		int count = 0;

		ivf_packets = 0;
		if (fseek(input, data_start, SEEK_SET)) {
			log_line("%s: ERROR: IVF seek failed", name);
			goto out;
		}
		while (!frame_limit || count < frame_limit) {
			const uint8_t *fp[8];
			size_t fs[8], psz;
			int nf, status = read_ivf_packet(input, file_size, &packet, &packet_cap, &psz);
			if (status < 0) goto out;
			if (!status) break;
			nf = vp9_superframe(packet, psz, fp, fs, 8);
			for (int k = 0; k < nf && (!frame_limit || count < frame_limit); k++, count++) {
				const size_t padded = (fs[k] + 15) & ~(size_t)15;
				const size_t slot = (padded + 127) & ~(size_t)127;
				if (!pass) {
					if (count == INT_MAX || slot > SIZE_MAX - arena_cap - 128) {
						log_line("%s: ERROR: IVF too large", name); goto out;
					}
					arena_cap += slot;
				} else {
					if (count >= nfr || slot > arena_cap - arena_used) {
						log_line("%s: ERROR: IVF changed between loading passes", name); goto out;
					}
					fr[count].data = arena + arena_used;
					fr[count].size = (uint32_t)fs[k];
					fr[count].padded = (uint32_t)padded;
					memcpy(fr[count].data, fp[k], fs[k]);
					memset(fr[count].data + fs[k], 0, slot - fs[k]);
					arena_used += slot;
					total_bytes += fs[k];
				}
			}
		}
		if (!pass) {
			nfr = count;
			if (!nfr || (size_t)nfr > SIZE_MAX / sizeof(frame)) {
				log_line("%s: ERROR: invalid frame count %d", name, nfr); goto out;
			}
			fr = calloc((size_t)nfr, sizeof(frame));
			arena = memalign(128, arena_cap + 128);
			if (!fr || !arena) {
				log_line("%s: ERROR: cannot allocate %u bytes of frame data and %u bytes of metadata", name,
				         (unsigned)(arena_cap + 128), (unsigned)((size_t)nfr * sizeof(frame))); goto out;
			}
			memset(arena + arena_cap, 0, 128);
		} else if (count != nfr) {
			log_line("%s: ERROR: IVF frame count changed during loading", name); goto out;
		}
	}
	fclose(input);
	input = NULL;
	free(packet);
	packet = NULL;
	log_line("%s: loaded %d coded frames, arena %u bytes, largest packet buffer %u bytes", name,
	         nfr, (unsigned)arena_cap, (unsigned)packet_cap);

	r->nframes = nfr;

	/* the Mac's reference */
	snprintf(path, sizeof(path), "%s/%.*s.ref", stream_dir, (int)strlen(name) - 4, name);
	{
		size_t rsize;

		refs = read_file(path, &rsize);
		if (refs) {
			char *line = (char *)refs, *nl;

			refs[rsize] = 0;
			for (; line && *line; line = nl ? nl + 1 : NULL) {
				int idx, type, show;
				unsigned long fsize;
				unsigned bytes, hash, blocks, txb, coefs;

				nl = strchr(line, '\n');
				if (*line == '#')
					continue;
				if (sscanf(line, "%d %d %d %lu %u %x %u %u %u", &idx, &type, &show, &fsize, &bytes, &hash, &blocks, &txb, &coefs) == 9 &&
				    idx >= 0 && idx < nfr && fsize == fr[idx].size) {
					frame *f = &fr[idx];

					f->has_ref = 1;
					f->ref_type = type;
					f->ref_show = show;
					f->ref_bytes = bytes;
					f->ref_hash = hash;
					f->ref_blocks = blocks;
					nref++;
				}
			}
		}
	}
	for (int i = 0; i < nfr; i++)
		r->shown += fr[i].has_ref ? fr[i].ref_show : 0;
	r->fps = scale ? (double)rate / scale : 0;
	if (scale && ivf_packets > 1 && ivf_pts1 > ivf_pts0)   /* pictures over the time between the first and the last */
		r->fps = (double)(ivf_packets - 1) * rate / ((double)(ivf_pts1 - ivf_pts0) * scale);
	r->mbit = r->shown && r->fps ? total_bytes * 8.0 / (r->shown / r->fps) / 1e6 : 0;
	log_line("%s: %d coded frames loaded, %d with a Mac reference; source %.2f fps; bitrate follows after the check run", name, nfr, nref, r->fps);

	if (efast) {
		int64_t us;

		memset(eacc, 0, sizeof(eacc));
		screen_line(1, COL_TEXT, "%s: only the entropy stage, 2 SPEs, every frame against the Mac ...", r->name);
		us = run_frames(fr, nfr, 2, 'C', &r->bad_c);
		if (us < 0)
			goto out;
		for (int k = 0; k < 2; k++) {
			double m[6];

			for (int q = 0; q < 6; q++)
				m[q] = eacc[k][q] / tb_mhz / 1000.0 / nfr;
			log_line("%s: EFAST entropy SPU %d per frame: tiles %.3f ms (blocks: modes %.3f, tokens %.3f, the rest %.3f; partitions "
			         "and DMA %.3f), count swap %.3f, adaptation %.3f", r->name, k, m[0], m[3], m[4], m[5], m[0] - m[3] - m[4] - m[5],
			         m[1], m[2]);
		}
		log_line("%s: EFAST %d frames on 2 SPEs in %.2f s = %.1f frames/s (%.3f ms a frame); records: %d of %d frames differ from "
		         "the Mac's%s", r->name, nfr, us / 1e6, nfr / (us / 1e6), us / 1e3 / nfr, r->bad_c, nref,
		         r->bad_c ? "  <== DIFFERS" : "");
		if (eppu && !cancel_flag) {
			screen_line(1, COL_TEXT, "%s: the same frames through the parser on the PPU ...", r->name);
			eppu_run(r->name, fr, nfr, 0);
			if (!cancel_flag)
				eppu_run(r->name, fr, nfr, 1);
		}
		rc = 0;
		goto out;
	}
	if (!entropy_runs)
		goto decode;
	/* A: 1 SPU, records sent and checked */
	screen_line(1, COL_TEXT, "%s: 1 SPE, every frame checked against the Mac ...", r->name);
	if (run_frames(fr, nfr, 1, 'A', &r->bad_a) < 0)
		goto out;
	/* B: 1 SPU without sending the records */
	screen_line(1, COL_TEXT, "%s: 1 SPE without sending the records ...", r->name);
	if (!cancel_flag && run_frames(fr, nfr, 1, 'B', &r->bad_b) < 0)
		goto out;
	/* C: 2 SPUs, half the tile columns each */
	if (started >= 2 && !cancel_flag) {
		int64_t us;

		screen_line(1, COL_TEXT, "%s: 2 SPEs, half the tile columns each ...", r->name);
		us = run_frames(fr, nfr, 2, 'C', &r->bad_c);
		if (us < 0)
			goto out;
		r->wall_two_s = us / 1e6;
	}
	/* D: the PPU, the first frames (the screen is left alone meanwhile) */
	screen_line(1, COL_TEXT, "%s: PPU, the first %d frames ...", r->name, PPU_FRAMES);
	usleep(100000);
	ppu_rec = memalign(128, PPU_CAP);
	if (ppu_rec) {
		vp9_parser *pp = calloc(1, sizeof(vp9_parser));
		double sum = 0;

		if (pp) {
			vp9_parser_init(pp);
			for (int i = 0; i < nfr && i < PPU_FRAMES && !cancel_flag; i++) {
				char err[120];
				uint64_t t0 = __gettime(), t1;
				long n = vp9_parse_frame(pp, fr[i].data, fr[i].size, ppu_rec, PPU_CAP, err, sizeof(err));

				t1 = __gettime();
				fr[i].ppu_ms = (float)((double)(t1 - t0) / tb_mhz / 1000.0);
				sum += fr[i].ppu_ms;
				r->ppu_frames++;
				if (n < 0 || (fr[i].has_ref && ((uint32_t)n != fr[i].ref_bytes ||
				                                 vp9_records_hash(VP9_HASH_INIT, ppu_rec, (size_t)n) != fr[i].ref_hash))) {
					if (r->ppu_bad++ < 3)
						log_line("  PPU frame %d: %s", i, n < 0 ? err : "records differ from the Mac's");
					if (n < 0)
						break;
				}
			}
			vp9_parser_free(pp);
			free(pp);
		}
		r->ppu_ms = r->ppu_frames ? sum / r->ppu_frames : 0;
	}

	/* the numbers */
	{
		double sum = 0, sum_shown = 0, sum_hidden = 0, sum_key = 0, sum_noout = 0, sum_two = 0, mx = 0, mx2 = 0;
		double w_in = 0, w_out = 0, w_mv = 0, t_hdr = 0, t_tiles = 0, t_fin = 0, xchg = 0, bytes = 0;
		int n_shown = 0, n_hidden = 0;

		for (int i = 0; i < nfr; i++) {
			frame *f = &fr[i];
			const double ms = f->ticks / tb_mhz / 1000.0;
			const double two = (f->ticks2[0] > f->ticks2[1] ? f->ticks2[0] : f->ticks2[1]) / tb_mhz / 1000.0;

			sum += ms;
			sum_noout += f->ticks_noout / tb_mhz / 1000.0;
			sum_two += two;
			if (ms > mx)
				mx = ms;
			if (two > mx2)
				mx2 = two;
			if (f->type == 0)
				sum_key += ms, r->keys++;
			if (f->show)
				sum_shown += ms, n_shown++;
			else
				sum_hidden += ms, n_hidden++;
			w_in += f->wait_in;
			w_out += f->wait_out;
			w_mv += f->wait_mv;
			t_hdr += f->t_headers;
			t_tiles += f->t_tiles;
			t_fin += f->t_finish;
			xchg += f->xchg2[0] + f->xchg2[1];
			bytes += f->out_bytes;
			if (f->ok)
				r->ok++;
		}
		r->ms_mean = sum / nfr;
		r->ms_shown = n_shown ? sum_shown / n_shown : 0;
		r->ms_hidden = n_hidden ? sum_hidden / n_hidden : 0;
		r->ms_key = r->keys ? sum_key / r->keys : 0;
		r->ms_max = mx;
		r->ms_noout = sum_noout / nfr;
		r->ms_two = sum_two / nfr;
		r->ms_two_max = mx2;
		/* pictures per second: shown pictures over the time for all frames (hidden ones are needed too) */
		r->pics_one = sum > 0 ? n_shown / (sum / 1000.0) : 0;
		r->pics_two = sum_two > 0 ? n_shown / (sum_two / 1000.0) : 0;
		log_line("%s: 1 SPE %.3f ms/frame mean (shown %.3f, hidden %.3f, key %.3f, max %.3f) = %.1f pictures/s; without sending "
		         "%.3f ms; 2 SPEs %.3f ms/frame (max %.3f, wall %.2f s) = %.1f pictures/s; PPU %.2f ms (first %d frames)",
		         r->name, r->ms_mean, r->ms_shown, r->ms_hidden, r->ms_key, r->ms_max, r->pics_one, r->ms_noout, r->ms_two,
		         r->ms_two_max, r->wall_two_s, r->pics_two, r->ppu_ms, r->ppu_frames);
		log_line("%s: per frame: headers %.3f ms, tiles %.3f ms, adaptation %.3f ms; DMA waits: bitstream %.4f, records %.4f, "
		         "vectors %.4f ms; 2 SPEs: count swap %.3f ms per SPU; records %.0f KB per frame",
		         r->name, t_hdr / nfr / tb_mhz / 1000.0, t_tiles / nfr / tb_mhz / 1000.0, t_fin / nfr / tb_mhz / 1000.0,
		         w_in / nfr / tb_mhz / 1000.0, w_out / nfr / tb_mhz / 1000.0, w_mv / nfr / tb_mhz / 1000.0,
		         xchg / 2 / nfr / tb_mhz / 1000.0, bytes / nfr / 1024.0);
		log_line("%s: checks: 1 SPE %d/%d frames equal to the Mac, without sending %d bad, 2 SPEs %d bad, PPU %d bad%s", r->name,
		         r->ok, nfr, r->bad_b, r->bad_c, r->ppu_bad, r->bad_a + r->bad_b + r->bad_c + r->ppu_bad ? "  <== DIFFERS" : "");
	}
	/* every frame, for the analysis on the Mac */
	for (int i = 0; i < nfr; i++) {
		frame *f = &fr[i];

		log_line("frame %s %d t%d s%d size %u ticks %u noout %u two %u %u xchg %u %u hdr %u tiles %u fin %u win %u wout %u wmv %u "
		         "bytes %u blocks %u txb %u coefs %u ppu %.3f ok %d%d%d",
		         r->name, i, f->type, f->show, (unsigned)f->size, (unsigned)f->ticks, (unsigned)f->ticks_noout, (unsigned)f->ticks2[0],
		         (unsigned)f->ticks2[1], (unsigned)f->xchg2[0], (unsigned)f->xchg2[1], (unsigned)f->t_headers, (unsigned)f->t_tiles,
		         (unsigned)f->t_finish, (unsigned)f->wait_in, (unsigned)f->wait_out, (unsigned)f->wait_mv, (unsigned)f->out_bytes,
		         (unsigned)f->blocks, (unsigned)f->tx_blocks, (unsigned)f->coefs, f->ppu_ms, f->ok, f->ok_noout, f->ok2);
	}
decode:
	/* stage 4: the whole decoder, every shown picture against ffmpeg */
	{
		char (*md5s)[33] = NULL, *text;
		size_t tsize = 0;
		int nmd5 = 0;

		snprintf(path, sizeof(path), "%s/%.*s.framemd5", stream_dir, (int)strlen(name) - 4, name);
		text = (char *)read_file(path, &tsize);
		if (text) {
			char *line = text, *nl;

			text[tsize] = 0;
			md5s = malloc(sizeof(*md5s) * (size_t)(nfr + 8));
			for (; md5s && line && *line; line = nl ? nl + 1 : NULL) {
				char *comma;

				nl = strchr(line, '\n');
				if (nl)
					*nl = 0;
				comma = strrchr(line, ',');
				if (*line == '#' || !comma || nmd5 >= nfr + 8)
					continue;
				while (*++comma == ' ')
					;
				snprintf(md5s[nmd5++], 33, "%.32s", comma);
			}
			free(text);
		}
		if (!nmd5) {
			log_line("%s: ERROR: no usable frame MD5 references (missing file or allocation failure): %s", name, path);
			free(md5s);
			goto out;
		}
		if (fb_alloc((int)le32_ivf_w, (int)le32_ivf_h) != 0) {
			log_line("%s: no memory for the frame buffers (%u bytes of user memory left) - the run ends here", name,
			         user_memory_left());
			nomem_flag = 1;
			free(md5s);
			goto out;
		}
		/* the check run, then the timing run */
		screen_line(1, COL_TEXT, "%s: check run, 1 pixel SPE (records, MD5 of every picture) ...", r->name);
		{
			const double wall_check = run_pipe(fr, nfr, md5s, nmd5, r, 1, 1, 0, 0, 0, 2, 5, 11);
			double wall;

			if (wall_check < 0 || hung) {
				free(md5s);
				goto out;
			}
			/* Visible-picture count is now known even when no optional .ref file exists. */
			r->mbit = r->dec_shown > 0 && r->fps > 0 ? total_bytes * 8.0 * r->fps / (r->dec_shown * 1e6) : 0;
			log_line("%s: decoded %d visible pictures; video payload bitrate %.3f Mbit/s", r->name, r->dec_shown, r->mbit);
			log_line("%s: check run (entropy on 2 SPEs, pixels on 1): %d frames, %d pictures shown, the first %d checked: %d equal to "
			         "ffmpeg, %d differ; records: %d frames differ from the Mac's%s (%.2f s with the checks)",
			         r->name, r->dec_frames, r->dec_shown, r->md5_checked, r->md5_ok, r->md5_bad, r->dec_bad,
			         r->md5_bad + r->dec_bad || r->md5_ok < r->md5_checked ? "  <== DIFFERS" : "", wall_check / 1000.0);
			if (cancel_flag || r->dec_bad) {
				free(md5s);
				goto done_decode;
			}
			/* the tile check run: every frame split by tile columns (balanced seam, lazy filter), the first pictures' MD5s
			   against ffmpeg's and every frame's checksum against the check run's */
			if (!rsx_hunt) {
			screen_line(1, COL_TEXT, "%s: tile check run, 6 SPEs, every frame split by tile columns (MD5s) ...", r->name);
			sbstore_run = 1;                  /* (3.57: with the superblock store; the check run before is without) */
			wall = run_pipe(fr, nfr, md5s, nmd5, r, 2, NPIX, 3, 1, 1, 2, 5, 11);
			sbstore_run = 0;
			if (wall < 0 || hung) {
				free(md5s);
				goto out;
			}
			log_line("%s: tile check run (every frame split by tile columns, balanced seam, lazy filter): the first %d pictures: %d "
			         "equal to ffmpeg, %d differ; checksums: %d frames differ from the check run's%s", r->name, r->md5t_checked,
			         r->md5t_ok, r->md5t_bad, r->tcsum_bad, r->md5t_bad + r->tcsum_bad || r->md5t_ok < r->md5t_checked ? "  <== DIFFERS" : "");
			}
			/* the same with the RSX predicting, superblock row by superblock row: first with compact vertices and the pixel
			   SPUs comparing every block with their own prediction (which makes them slow: they read long after the RSX
			   has written); then with float vertices (the PPU slower, the pixel SPUs waiting for the RSX's rows and reading
			   the moment they are told to: the runs 3.40 - 3.42d had their read errors in) and the SPUs reading every row's
			   first two superblocks a second time */
			for (int rp = 0; rp < 2 && rsx_ok && !rsx_hunt; rp++) {
				const int c0 = r->md5t_checked, o0 = r->md5t_ok, b0 = r->md5t_bad, t0 = r->tcsum_bad;

				screen_line(1, COL_TEXT, "%s: tile check run with the RSX predicting, %s (MD5s) ...", r->name,
				            rp ? "read twice" : "every block compared");
				rsx_run = 1;
				rsx_check_run = rp == 0;
				rsx_reread_run = rp == 1;
				rsx_mc_compact(rp == 0);
				/* (3.49: both with the surface in cells of 192 x 32, the fragment program W3T, and the RSX not waiting for
				   its back end between a row's passes; the blocks with two references are the pixel SPUs' in this layout) */
				rsx_mc_compound(0);
				rsx_two_run = 0;
				rsx_mc_short(2);
				rsx_mc_strips(1);
				rsx_strips_run = 1;
				rsx_mc_sync(0);
				rsx_mc_row_flush(0);
				rsx_mc_row_marker(1);
				rsx_marker_run = 1;
				rsx_mc_sizes(0);
				rsx_sizes_run = 0;
				rsx_auto_run = rp == 1;         /* (the second run with the sizes chosen frame by frame) */
				sbstore_run = 1;
				wall = run_pipe(fr, nfr, md5s, nmd5, r, 2, NPIX, 3, 1, 1, 2, 5, 11);
				sbstore_run = 0;
				rsx_run = rsx_check_run = rsx_reread_run = rsx_marker_run = rsx_auto_run = 0;
				rsx_mc_compound(0);
				rsx_two_run = 0;
				rsx_mc_short(0);
				rsx_mc_strips(0);
				rsx_strips_run = 0;
				rsx_mc_sync(1);
				if (wall < 0 || hung) {
					free(md5s);
					goto out;
				}
				log_line("%s: tile check run with the RSX predicting row by row (%s): the first %d pictures: %d equal to ffmpeg, %d "
				         "differ; checksums: %d frames differ from the check run's%s", r->name,
				         rp ? "float vertices, cells 192x32, W3T, no wait, superblocks read twice" :
				         "compact vertices, cells 192x32, W3T, no wait, every block compared", r->md5t_checked - c0,
				         r->md5t_ok - o0, r->md5t_bad - b0, r->tcsum_bad - t0,
				         r->md5t_bad - b0 + r->tcsum_bad - t0 || r->md5t_ok - o0 < r->md5t_checked - c0 ? "  <== DIFFERS" : "");
			}
			/* the timing runs: with a file RSX the first one with the RSX predicting, the second on the SPUs alone */
			/* (rsx: 0 the SPUs alone, 1 the RSX predicts with float vertices, 2 with compact vertices; flush: the row labels
			   after a target switch; reread: PIXJ_RSX_REREAD) */
			struct { int split, bal, lazy, depth, ntask, nfb, rsx, flush, reread, two, prog, strips, nosync, store; uint32_t sizes; char how[112], tag[8]; } runs[32];
			int nruns = 0;

			memset(runs, 0, sizeof(runs));
			for (int i = 0; i < (!rsx_ok ? 2 : rsx_hunt ? 1 + rsx_hunt : 4); i++) {
				runs[i].split = 3;
				runs[i].bal = 1;
				runs[i].depth = 3;
				runs[i].ntask = 7;
				runs[i].nfb = 11;
				snprintf(runs[i].tag, sizeof(runs[i].tag), "d%d", i + 1);
				if (rsx_hunt && rsx_ok) {
					/* the SPUs alone, then the hunt with float vertices (the PPU is slower with them, so the pixel SPUs wait
					   at the labels and read right after them: the read errors of 3.40 / 3.41 came in such runs): by turns
					   the tile check run's queues and lazy filter, and the timing runs'; each without and with the flush */
					const int v = (i - 1) & 3;

					/* (3.42f: all with float vertices and the pixel SPUs waiting for the marker; by turns the lazy filter with
					   queues 2/5/11, where 3.42c - 3.42e had a read error in every second run that waited for the label, and
					   the timing runs' queues; the re-read check in all. `flush` is the marker here) */
					runs[i].rsx = i ? 1 : 0;
					runs[i].flush = i > 0;
					runs[i].reread = i > 0;
					if (i && v < 2 && !(v & 1)) {
						runs[i].lazy = 1;
						runs[i].depth = 2;
						runs[i].ntask = 5;
					}
					if (i && v >= 2 && !(v & 1)) {
						runs[i].lazy = 1;
						runs[i].depth = 2;
						runs[i].ntask = 5;
					}
					if (i)
						snprintf(runs[i].how, sizeof(runs[i].how), TEST_VERSION " hunt run %d (RSX rows, float vertices, %s, SPUs wait for "
						         "the %s)", i, runs[i].lazy ? "lazy filter, queues 2/5/11" : "queues 3/7/11", runs[i].flush ? "MARKER" : "label");
					else
						snprintf(runs[i].how, sizeof(runs[i].how), TEST_VERSION " hunt run 0 (SPUs alone)");
				} else {
					/* (3.49: all RSX runs with W3T, one reference, the share chosen by trying. Run 1: the surface in cells of
					   192 x 32 and no wait of the RSX for its back end; run 3: frame-shaped, no wait; run 4: frame-shaped
					   with the wait, which is 3.48) */
					/* (3.57: runs 1 and 2 with the superblock store, 3 and 4 without - the decoder of 3.55. Runs 1 and 3 with
					   the RSX: cells of 192 x 32, W3T, no wait; runs 2 and 4 the SPUs alone) */
					runs[i].rsx = !rsx_ok || (i & 1) ? 0 : 2;
					runs[i].flush = 1;
					runs[i].sizes = 1;
					runs[i].two = 0;
					runs[i].prog = 1;
					runs[i].strips = 1;
					runs[i].nosync = 1;
					runs[i].store = rsx_ok ? i < 2 : i == 0;
					snprintf(runs[i].how, sizeof(runs[i].how), TEST_VERSION " E3 run %d (%s%s), all tiled (queues 3 / 7 / 11)", i + 1,
					         runs[i].rsx == 0 ? "SPUs alone" : "RSX", runs[i].store ? " + store" : "");
				}
				nruns++;
			}
			for (int sp = 0; sp < nruns; sp++) {
				const char *how = runs[sp].how;

				rsx_run = runs[sp].rsx && rsx_ok;
				rsx_reread_run = rsx_run && runs[sp].reread;
				rsx_mc_compact(runs[sp].rsx == 2);
				rsx_mc_compound(rsx_run && runs[sp].two);
				rsx_two_run = rsx_run && runs[sp].two && !runs[sp].strips;
				rsx_mc_short(rsx_run && runs[sp].prog ? 2 : 0);
				rsx_mc_strips(rsx_run && runs[sp].strips);
				rsx_strips_run = rsx_run && runs[sp].strips;
				rsx_mc_sync(!(rsx_run && runs[sp].nosync));
				rsx_mc_row_flush(0);
				rsx_mc_row_marker(runs[sp].flush || rsx_hunt);   /* (rsx_mc_start makes the markers void, whatever was before) */
				rsx_auto_run = rsx_run && runs[sp].sizes == 1;
				rsx_mc_sizes(0);
				rsx_sizes_run = runs[sp].sizes == 1 ? 0 : runs[sp].sizes;
				rsx_marker_run = rsx_run && runs[sp].flush;
				screen_line(1, COL_TEXT, "%s: timing run, 6 SPEs, %s ...", r->name, how);
				sbstore_run = runs[sp].store;
				{
					/* (3.58, a file SOUNDBG) AAC and Opus decoded at a player's pace on two PPU threads beside the run: runs 1
					   and 2 at the priority of the app's own threads, runs 3 and 4 ahead of them */
					const int sprio = sp < 2 ? 1000 : 500;
					const int snd = soundbg_run && audio_bg_start(stream_dir, sprio, tb_mhz) == 0;

					wall = run_pipe(fr, nfr, md5s, nmd5, r, 0, NPIX, runs[sp].split, runs[sp].bal, runs[sp].lazy, runs[sp].depth,
					                runs[sp].ntask, runs[sp].nfb);
					if (snd) {
						audio_bg_stats st[2];

						audio_bg_stop(st);
						for (int k = 0; k < 2; k++) {
							log_line("%s: sound beside run %d (%s, thread priority %d - the app's threads have 1000): %d frames, %.1f s "
							         "of audio, the file %d times through; decoder %.2f ms per s of audio (%.2f%% of a PPU thread), "
							         "slowest frame %.2f ms; a frame's samples at most %.2f ms after its time (mean %.2f), %d frames "
							         "over 2 ms, %d over 5, %d over 20, %d over 100%s", r->name, sp + 1, k ? "Opus 160k" : "AAC 128k",
							         sprio, st[k].frames, st[k].audio_s, st[k].loops, st[k].audio_s > 0 ? st[k].ms_total / st[k].audio_s : 0,
							         st[k].audio_s > 0 ? st[k].ms_total / st[k].audio_s / 10.0 : 0, st[k].ms_max, st[k].late_max,
							         st[k].frames ? st[k].late_sum / st[k].frames : 0, st[k].late2, st[k].late5, st[k].late20,
							         st[k].late100, st[k].error ? "  <== DECODER ERROR" : "");
							soundbg_late += st[k].late100;
						}
					} else if (soundbg_run)
						log_line("%s: SOUNDBG: no sound files in %s", r->name, stream_dir);
				}
				sbstore_run = 0;
				rsx_run = rsx_reread_run = rsx_marker_run = rsx_auto_run = 0;   /* (the next stream's check runs are the SPUs') */
				rsx_mc_compound(0);
				rsx_two_run = 0;
				rsx_mc_short(0);
				rsx_mc_strips(0);
				rsx_strips_run = 0;
				rsx_mc_sync(1);
				if (wall < 0 || hung) {
					free(md5s);
					goto out;
				}
				r->m_csum_ok = 0;                /* (the differing ones add up over both runs) */
				r->slow = 0;
				{
					double e = 0, p = 0, mx = 0, key = 0, other = 0, pass[3] = { 0 }, inter = 0, intra = 0, resid = 0, wref = 0, wrec = 0,
					       wio = 0, lfm = 0, wprog = 0, e_busy = 0, p_busy = 0, t10 = 0, t_last = 0, alone = 0, b_ms = 0, b_wait = 0;
					int nd = 0, nk = 0, no = 0, n10 = 0, shown10 = 0, nsplit = 0;
					const int first = nfr > 20 ? 10 : 0;   /* the steady state: from the frame after this one */

					for (int i = 0; i < nfr; i++) {
						frame *f = &fr[i];
						const double ms = f->p_total / tb_mhz / 1000.0;

						e += f->dec_e / tb_mhz / 1000.0;
						e_busy += (f->m_e1 + f->m_e2) / tb_mhz / 1000.0;
						if (i > first) {
							n10++;
							shown10 += f->show;
						}
						if (!f->decoded)
							continue;
						if (f->m_p_end > t_last)
							t_last = f->m_p_end;
						if (i <= first && f->m_p_end > t10)
							t10 = f->m_p_end;         /* frames finish out of order: the last of the first ones */
						nd++;
						p += ms;
						p_busy += ms;
						if (f->m_split || f->m_tiles) {   /* a second job's SPU was taken too */
							nsplit++;
							b_ms += f->m_b_total / tb_mhz / 1000.0;
							b_wait += f->m_whalf / tb_mhz / 1000.0;
							p_busy += f->m_b_total / tb_mhz / 1000.0;
						}
						if (ms > mx)
							mx = ms;
						if ((f->has_ref ? f->ref_type : f->type) == 0)
							key += ms, nk++;
						else
							other += ms, no++;
						for (int k = 0; k < 3; k++)
							pass[k] += f->p_pass[k];
						inter += f->p_inter;
						intra += f->p_intra;
						resid += f->p_resid;
						wref += f->p_wref;
						wrec += f->p_wrec;
						wio += f->p_wio;
						lfm += f->p_lfm;
						wprog += f->m_wprog;
						alone += f->m_alone / tb_mhz / 1000.0;
						r->slow += (int)f->p_slow;
						if (f->m_csum_ok)
							r->m_csum_ok++;
						else
							r->m_csum_bad++;
					}
					r->m_frames = nd;
					r->m_splits = nsplit;
					if (sp < 5)
						r->m_rt[sp] = r->fps > 0 && t_last > t10 ? shown10 / ((t_last - t10) / 1000.0) / r->fps : 0;
					r->m_alone = nd ? alone / nd : 0;
					r->m_shown = r->dec_shown;
					r->m_wall_ms = wall;
					r->m_fps = wall > 0 ? nfr / (wall / 1000.0) : 0;
					r->m_pics = wall > 0 ? r->dec_shown / (wall / 1000.0) : 0;
					/* steady: frames after `first` over the time from its frame's end to the last one's (shown ones alike) */
					r->m_fps_steady = t_last > t10 ? n10 / ((t_last - t10) / 1000.0) : 0;
					r->m_pics_steady = t_last > t10 ? shown10 / ((t_last - t10) / 1000.0) : 0;
					r->m_e_busy = wall > 0 ? e_busy / (VP9_SPUS * wall) : 0;
					r->m_p_busy = wall > 0 ? p_busy / (NPIX * wall) : 0;
					if (nd) {
						const double d = nd * tb_mhz * 1000.0;

						r->e_ms = e / nfr;
						r->p_ms = p / nd;
						r->p_max = mx;
						r->p_key = nk ? key / nk : 0;
						r->p_other = no ? other / no : 0;
						for (int k = 0; k < 3; k++)
							r->p_pass[k] = pass[k] / d;
						r->p_inter = inter / d;
						r->p_intra = intra / d;
						r->p_resid = resid / d;
						r->p_wref = wref / d;
						r->p_wrec = wrec / d;
						r->p_wio = wio / d;
						r->p_lfm = lfm / d;
						r->m_wprog = wprog / d;
					}
					log_line("%s: timing run on 6 SPEs, %s: %d frames (%d pictures) in %.1f ms = %.1f frames/s, %.1f pictures/s; from frame %d on "
					         "%.1f frames/s, %.1f pictures/s = %.2fx realtime (%.0f fps stream); checksums: %d of %d frames equal to the check "
					         "run%s",
					         r->name, how, nfr, r->dec_shown, wall, r->m_fps, r->m_pics, first + 1, r->m_fps_steady, r->m_pics_steady,
					         r->fps > 0 ? r->m_pics_steady / r->fps : 0.0, r->fps, r->m_csum_ok, nd, r->m_csum_bad ? "  <== DIFFERS" : "");
					if (nsplit)
						log_line("%s: %d frames split: the second job (%s) %.2f ms on its SPU; the two waited %.2f ms for each other",
						         r->name, nsplit, "the right half", b_ms / nsplit, b_wait / nsplit);
					log_line("%s: per frame: entropy %.2f ms (2 SPEs, the slower one), pixels %.2f ms on its SPE (alone in the check run "
					         "%.2f; key %.2f, other frames %.2f, max %.2f): blocks %.2f (inter %.2f, intra %.2f, residual %.2f, waits: references %.2f, reference rows %.2f, "
					         "records %.2f, io %.2f, masks %.2f), loop filter %.2f, borders %.2f ms; busy: entropy SPEs %.0f %%, pixel SPEs "
					         "%.0f %%; %d clamped reference windows",
					         r->name, r->e_ms, r->p_ms, r->m_alone, r->p_key, r->p_other, r->p_max, r->p_pass[0], r->p_inter, r->p_intra, r->p_resid,
					         r->p_wref, r->m_wprog, r->p_wrec, r->p_wio, r->p_lfm, r->p_pass[1], r->p_pass[2], 100 * r->m_e_busy,
					         100 * r->m_p_busy, r->slow);
					{
						/* the entropy per SPU and frame: the tiles (blocks: modes, tokens, the rest; partitions and DMA), the count
						   swap (with the wait for the other SPU), the adaptation */
						double et[2][6] = { { 0 } };

						for (int i = 0; i < nfr; i++)
							for (int k = 0; k < 2; k++)
								for (int q = 0; q < 6; q++)
									et[k][q] += fr[i].m_et[k][q] / tb_mhz / 1000.0 / nfr;
						for (int k = 0; k < 2; k++)
							log_line("%s: entropy SPU %d per frame: tiles %.2f ms (blocks: modes %.2f, tokens %.2f, the rest %.2f; partitions and "
							         "DMA %.2f), count swap %.2f, adaptation %.2f", r->name, k, et[k][0], et[k][3], et[k][4], et[k][5],
							         et[k][0] - et[k][3] - et[k][4] - et[k][5], et[k][1], et[k][2]);
					}
					for (int i = 0; i < nfr && (!rsx_hunt || sp < 2); i++) {   /* (a hunt's many runs: the first two only) */
						frame *f = &fr[i];

						log_line("%s %s %d t%d s%d size %u e1 %u e2 %u spu %d fb %d alone %u p %u p1 %u p2 %u p3 %u inter %u intra %u resid %u wref %u "
						         "wprog %u wrec %u wio %u lfm %u blocks %u win %u pf %u lf %u lftr %u eend %.2f pstart %.2f pend %.2f md5 %d "
						         "csum %d split %d spu2 %d btotal %u bwait %u bstart %.2f lfe %u lf4 %u lf8 %u lf16 %u lfwait %u tiles %d whalf %u "
						         "seam %d na %u nb %u et %u %u ex %u %u ef %u %u em %u %u etk %u %u er %u %u ein %u %u eout %u %u emv %u %u pcoef %u pnext %u phead %u pplan %u ptxw %u pmask %u psbb %u prow %u ptxl %u "
						         "wrsx %u ppred %u rsxb %u",
						         runs[sp].tag, r->name, i, f->type, f->show, (unsigned)f->size, (unsigned)f->m_e1, (unsigned)f->m_e2, f->m_spu, f->m_fb,
						         (unsigned)f->m_alone, (unsigned)f->p_total, (unsigned)f->p_pass[0], (unsigned)f->p_pass[1], (unsigned)f->p_pass[2],
						         (unsigned)f->p_inter, (unsigned)f->p_intra, (unsigned)f->p_resid, (unsigned)f->p_wref, (unsigned)f->m_wprog,
						         (unsigned)f->p_wrec, (unsigned)f->p_wio, (unsigned)f->p_lfm, (unsigned)f->p_blocks, (unsigned)f->p_windows,
						         (unsigned)f->p_pref, (unsigned)f->p_lf, (unsigned)f->p_lftr, f->m_e_end, f->m_p_start, f->m_p_end,
						         f->md5_ok, f->m_csum_ok, f->m_split, f->m_split || f->m_tiles ? f->m_spu2 : -1, (unsigned)f->m_b_total, (unsigned)f->m_b_wait,
						         f->m_b_start, (unsigned)f->p_lfe, (unsigned)f->p_lf4, (unsigned)f->p_lf8, (unsigned)f->p_lf16,
						         (unsigned)f->p_lfwait, f->m_tiles, (unsigned)f->m_whalf, f->m_seam, (unsigned)f->m_na, (unsigned)f->m_nb,
						         (unsigned)f->m_et[0][0], (unsigned)f->m_et[1][0], (unsigned)f->m_et[0][1], (unsigned)f->m_et[1][1],
						         (unsigned)f->m_et[0][2], (unsigned)f->m_et[1][2], (unsigned)f->m_et[0][3], (unsigned)f->m_et[1][3],
						         (unsigned)f->m_et[0][4], (unsigned)f->m_et[1][4], (unsigned)f->m_et[0][5], (unsigned)f->m_et[1][5],
						         (unsigned)f->m_ew[0][0], (unsigned)f->m_ew[1][0], (unsigned)f->m_ew[0][1], (unsigned)f->m_ew[1][1],
						         (unsigned)f->m_ew[0][2], (unsigned)f->m_ew[1][2], (unsigned)f->p_coef, (unsigned)f->p_next, (unsigned)f->p_head,
						         (unsigned)f->p_plan, (unsigned)f->p_txw, (unsigned)f->p_mask, (unsigned)f->p_sbb, (unsigned)f->p_row, (unsigned)f->p_txl,
						         (unsigned)f->p_wrsx, (unsigned)f->p_pred, (unsigned)f->p_rsxb);
					}
				}
			}
			free(md5s);
		}
	done_decode:;
	}
	rc = cancel_flag || hung ? -1 : 0;
out:
	if (input) fclose(input);
	free(packet);
	free(ppu_rec);
	free(refs);
	free(arena);
	free(fr);
	return rc;
}

void test_thread(void *arg)
{
	char names[MAX_STREAMS][64];
	int n, attempted = 0, failed = 0;

	(void)arg;
	screen_line(0, COL_HEAD, "TEE VP9 SPU Test %s - VP9 1440p on 6 SPEs: entropy on SPEs 0-1, pixels on SPEs 2-5", TEST_VERSION);
	log_line("TEE VP9 SPU Test %s", TEST_VERSION);
	tv9p_set_log(plat_log);              /* (3.71) rsx_mc.c logs through the decoder's platform layer */
#ifdef RSX_EMIT_CHECK
	rsx_mc_emit_selftest();               /* (the comparing build: rsx_emit.h against librsx) */
#endif
	n = list_streams(names);
	if (n == 0) {
		stream_dir = STREAM_DIR2;
		n = list_streams(names);
	}
	if (modul_run && n > 0) {            /* (before anything of the test's own is allocated or started) */
		const int bad = tv9_test_all(stream_dir, names, n, modul_run >= 2, show_run);

		run_end = bad == 0 ? "OK" : "CHECKS FAILED";
		goto done;
	}
	if (rsx_flag)
		fb_prealloc();
	if (n == 0) {
		screen_line(1, COL_BAD, "No streams in %s", STREAM_DIR);
		log_line("no streams in %s or %s", STREAM_DIR, STREAM_DIR2);
		goto done;
	}
	{
		char lpath[160];
		size_t lsize = 0;
		char *ltext;

		snprintf(lpath, sizeof(lpath), "%s/limit.txt", stream_dir);
		ltext = (char *)read_file(lpath, &lsize);
		if (ltext) {
			ltext[lsize] = 0;
			frame_limit = atoi(ltext);
			free(ltext);
		}
	}
	if (sound_run)
		nstart = MAX_SPUS;
	log_line("%d streams in %s%s, frame limit %d%s%s", n, stream_dir, autoquit_flag ? " (AUTOQUIT: the app ends by itself)" : "",
	         frame_limit, entropy_runs ? ", entropy runs" : "", sound_run ? ", sound test" : "");
	if (spus_start() != 0) {
		screen_line(1, COL_BAD, "The SPUs did not start (see the log)");
		goto done;
	}
#ifdef VP9_MICRO                            /* the SPU program has the kernels only when built with -DVP9_MICRO */
	entropy_microtest();
#endif
	if(!hung && !cancel_flag)pix_selftest();
	if (sound_run) {
		const audio_spu_load load = { stress_start, stress_stop };
		const int r = started == MAX_SPUS ? audio_test(stream_dir, 12, &load, tb_mhz) : -2;

		if (r == -2)
			log_line("sound test skipped: only %d SPUs started", started);
		else if (r < 0)
			log_line("sound test: no sound files in %s", stream_dir);
		else
			sound_bad = r;
	}
	for (int i = 0; i < n && !cancel_flag && !hung && !nomem_flag; i++) {
		if (rsx_hunt && !strstr(names[i], "1080"))
			continue;                        /* (a hunt: the stream where the RSX path's read errors were most frequent) */
		screen_line(1, COL_TEXT, "Loading %s (%d/%d) ...", names[i], i + 1, n);
		attempted++;
		if (run_stream(names[i], &res[nres]) == 0)
			nres++;
		else {
			failed++;
			log_line("FAILED: %s (not counted as a passed stream)", names[i]);
		}
		show_table(3);
	}
	{
		int bad = 0;

		bad = sound_bad + micro_bad;
		for (int i = 0; i < nres; i++)
			bad += res[i].bad_a + res[i].bad_b + res[i].bad_c + res[i].ppu_bad + res[i].md5_bad + res[i].dec_bad + res[i].m_csum_bad +
			       (res[i].md5_ok < res[i].md5_checked) + res[i].md5t_bad + res[i].tcsum_bad + (res[i].md5t_ok < res[i].md5t_checked);
		if (hung || cancel_flag || failed || attempted != n)
			screen_line(1, COL_BAD, "INCOMPLETE: %d/%d streams finished, %d failed, %d not run. See log. Press X to quit.",
			            nres, n, failed, n - attempted);
		else
			screen_line(1, bad ? COL_BAD : COL_GOOD, "Done: %d/%d streams, %s. Press X to quit.",
			            nres, n, bad ? "CHECKS FAILED" : "all configured checks passed");
		log_line("done: %d/%d streams completed, %d failed, %d not run, %d differences%s%s", nres, n, failed, n - attempted,
		         bad, hung ? ", an SPU hung" : "", cancel_flag ? ", cancelled" : nomem_flag ? ", out of memory" : "");
		run_end = cancel_flag ? "CANCELLED" : hung ? "INCOMPLETE (an SPU hung)" : nomem_flag ? "INCOMPLETE (out of memory)" :
		          (failed || attempted != n) ? "INCOMPLETE" :
		          bad ? "CHECKS FAILED" : "OK";
	}
	spus_stop();
	for (int k = 0; k < MAX_SPUS; k++)
		free(stress_mem[k]);
	free(stress_flag);
	free(mvmem[0]);
	free(mvmem[1]);
	free(xchgmem);
done:
	if (pix_stack_min != 0xFFFFFFFFu)
		log_line("pixel SPUs: %u bytes of local store between the program and the deepest stack use", (unsigned)pix_stack_min);
	log_line("TEEVP9 RUN END: %s (version %s)", run_end, TEST_VERSION);   /* always the last line: remote runs wait for it */
	done_flag = 1;
	sysThreadExit(0);
}
