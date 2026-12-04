/* TEE Decoder, CABAC SPE (from TEE CABAC SPU Test): every word in its inbound mailbox is the address of a
   cabac_job - one picture's slice data -; the SPU parses it with the shared CABAC parser
   (common/cabac_slice.c, fast engine with SPU intrinsics), writes the parsed macroblocks (int16 records)
   into the records ring in main memory, from which the pixel SPEs read them, puts a cabac_result and
   answers with an event. An address of 0 ends it.

   Local store use:
     - bitstream: a ring of 4 x 4 KB, filled by DMA; on entering chunk c the SPU asks for chunk c+2 into
       the slot of chunk c-2, so one chunk behind stays (I_PCM steps back a few bytes) and two ahead
       are on their way
     - output: two 16 KB buffers, one filling while the other one's DMA runs; a buffer that reaches the
       records ring's end goes out in two pieces
     - contexts: one quadword each (no read-modify-write), the slice state, the tables */
#include <spu_intrinsics.h>
#include <spu_mfcio.h>
#include <sys/spu_event.h>
#include <sys/spu_thread.h>

#include "cabac_job.h"

#define TAG_JOB     0
#define TAG_RING    1          /* +0..3: one per ring slot */
#define TAG_OUT     5          /* +0..1: one per output buffer */
#define CHUNK       4096
#define NSLOT       4
#define RING_BYTES  (CHUNK * NSLOT)
#define OUT_VALUES  8192       /* 16 KB: the largest single DMA */

static cabac_job job;
static cabac_result result;
static uint8_t ring[RING_BYTES] __attribute__((aligned(128)));
static int16_t outbuf[2][OUT_VALUES] __attribute__((aligned(128)));

static uint64_t src_ea;
static uint32_t src_size, src_entered;
static uint32_t ticks_wait_in, ticks_wait_out;

static void wait_tags(uint32_t mask)
{
	mfc_write_tag_mask(mask);
	spu_mfcstat(MFC_TAG_UPDATE_ALL);
}

static void fetch(uint32_t c)
{
	uint32_t off = c * CHUNK, n;

	if (off >= src_size)
		return;
	n = src_size - off;
	if (n > CHUNK)
		n = CHUNK;
	mfc_get(ring + (c % NSLOT) * CHUNK, src_ea + off, n, TAG_RING + c % NSLOT, 0, 0);
}

static void src_start(uint64_t ea, uint32_t size)
{
	uint32_t c;

	src_ea = ea;
	src_size = size;
	src_entered = 0;
	for (c = 0; c < NSLOT - 1; c++)
		fetch(c);
}

/* the read position just reached the start of chunk c */
static __attribute__((noinline)) void src_enter(uint32_t c)
{
	uint32_t t0 = spu_read_decrementer();

	if (c > src_entered) {
		src_entered = c;
		fetch(c + NSLOT - 2);
	}
	wait_tags(1u << (TAG_RING + c % NSLOT));
	ticks_wait_in += t0 - spu_read_decrementer();
}

/* 16 bits at an even position: never across a quadword */
static inline uint32_t ring16(uint32_t pos)
{
	uint32_t i;
	vec_uint4 q;

	if (__builtin_expect((pos & (CHUNK - 1)) == 0, 0))
		src_enter(pos / CHUNK);
	i = pos & (RING_BYTES - 1);
	q = *(const vec_uint4 *)(ring + (i & ~15u));
	return spu_extract(spu_rlqwbyte(q, (int)(i & 15)), 0) >> 16;
}

static inline uint32_t ring8(uint32_t pos)
{
	uint32_t i;
	vec_uint4 q;

	if (__builtin_expect((pos & (CHUNK - 1)) == 0, 0))
		src_enter(pos / CHUNK);
	i = pos & (RING_BYTES - 1);
	q = *(const vec_uint4 *)(ring + (i & ~15u));
	return spu_extract(spu_rlqwbyte(q, (int)(i & 15)), 0) >> 24;
}

#define CABAC_SRC_16(e)   ({ uint32_t w_ = ring16((e)->pos); (e)->pos += 2; w_; })
#define CABAC_SRC_BYTE(e) ({ uint32_t b_ = ring8((e)->pos); (e)->pos += 1; b_; })

#ifdef CABAC_V0
#include "../v0/cabac_slice_v0.c"   /* the frozen parser: the console benchmark's baseline */
#else
#include "cabac_slice.c"
#endif

/* ---- output: two buffers, sent alternately ------------------------------------------------------- */

static uint64_t out_ea;
static uint32_t out_off, out_cap, out_cur, out_full, out_send, out_start, out_ring;

/* bytes from buf to ring offset (out_start + out_off), in two pieces where the ring ends */
static void out_put(int16_t *buf, uint32_t bytes, uint32_t tag)
{
	uint32_t p = (out_start + out_off) & (out_ring - 1), first = out_ring - p;

	if (first >= bytes) {
		mfc_put(buf, out_ea + p, bytes, tag, 0, 0);
	} else {
		mfc_put(buf, out_ea + p, first, tag, 0, 0);
		mfc_put((uint8_t *)buf + first, out_ea, bytes - first, tag, 0, 0);
	}
}

static void out_flush(cabac_out *o)
{
	int16_t *buf = outbuf[out_cur];
	uint32_t bytes = (uint32_t)((uint8_t *)o->wp - (uint8_t *)buf), t0;

	if (bytes) {
		if (out_send) {
			if (!out_full && out_off + bytes <= out_cap)
				out_put(buf, bytes, TAG_OUT + out_cur);
			else
				out_full = 1;
		}
		out_off += bytes;
		out_cur ^= 1;
		t0 = spu_read_decrementer();
		wait_tags(1u << (TAG_OUT + out_cur));   /* the other buffer's last DMA */
		ticks_wait_out += t0 - spu_read_decrementer();
	}
	o->wp = outbuf[out_cur];
	o->end = outbuf[out_cur] + OUT_VALUES;
}

static void run_job(void)
{
	cabac_out out;

	ticks_wait_in = ticks_wait_out = 0;
	src_start(job.data_ea, job.data_size);
	out_ea = job.out_ea;
	out_cap = job.out_cap;
	out_start = job.out_off;
	out_ring = job.out_ring;
	out_off = 0;
	out_cur = 0;
	out_full = 0;
	out_send = !(job.flags & JOB_NO_OUTPUT);
	out.wp = outbuf[0];
	out.end = outbuf[0] + OUT_VALUES;
	out.flush = out_flush;
	out.user = 0;
	cabac_parse_slice_fast(&job.prm, 0, &out, &result.st);
	wait_tags((3u << TAG_OUT) | (15u << TAG_RING));   /* everything sent, no fetch still running */
	result.out_bytes = out_off;
	result.status = out_full ? RES_OUT_FULL : RES_OK;
	result.ticks_wait_in = ticks_wait_in;
	result.ticks_wait_out = ticks_wait_out;
}

int main(uint64_t arg1, uint64_t arg2, uint64_t arg3, uint64_t arg4)
{
	uint32_t done, answer = 0;

	(void)arg1;
	(void)arg2;
	(void)arg3;
	(void)arg4;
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
		if (job.data_ea % 128 || job.out_ea % 128 || job.data_size % 16 || job.data_size == 0 || job.out_off % 128 ||
		    job.out_ring < 16384 || (job.out_ring & (job.out_ring - 1)) || job.out_cap > job.out_ring) {
			result.status = RES_BAD_JOB;
			result.out_bytes = 0;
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
		spu_thread_throw_event(CABAC_EVENT_PORT, CABAC_ANSWER(job.seq, result.status), result.out_bytes);
		done = spu_read_decrementer();
		answer = end - done;
	}
	spu_thread_exit(0);
	return 0;
}
