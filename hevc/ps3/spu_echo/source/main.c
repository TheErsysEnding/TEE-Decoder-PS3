/* TEE HEVC SPU Test - spu_echo, the self-test's SPU program (source/selftest.c), and the model of the app's SPU
   programs: it keeps the protocol of thp_plat.h.

   Started once per SPE and kept running: every word in its inbound mailbox is the address of an echo_job
   (echo_job.h); it fetches the job by DMA, does it, puts an echo_result and answers with a thrown event
   (THP_ANSWER(seq, status), its ticks for the job). The word 0 ends it: spu_thread_exit(the number of jobs taken).
     ECHO_OP_COPY  the job's data in by DMA, word i -> echo_word(word, key, i), the copy out by DMA
     ECHO_OP_SPIN  spins until its decrementer has run spin_ticks (the self-test's clock and parallelism checks)
   The decrementer counts down at the timebase's rate; times are start - end. */
#include <spu_intrinsics.h>
#include <spu_mfcio.h>
#include <sys/spu_event.h>
#include <sys/spu_thread.h>
#include <string.h>

#include "echo_job.h"
#include "thp_plat.h"

#define TAG_JOB    0                    /* the job and the result */
#define TAG_DATA   1                    /* the job's data */
#define DMA_MAX    16384                /* the most one DMA command moves */

static echo_job job;
static echo_result result;
static uint8_t buf[ECHO_MAX_BYTES] __attribute__((aligned(128)));

static void wait_tags(uint32_t mask)
{
	mfc_write_tag_mask(mask);
	spu_mfcstat(MFC_TAG_UPDATE_ALL);
}

static uint32_t dec_since(uint32_t t0)
{
	return t0 - spu_read_decrementer();
}

/* size bytes (a multiple of 16) between buf and ea, in commands of at most 16 KB; waits for all of them */
static void dma_data(int get, uint64_t ea, uint32_t size)
{
	uint32_t off, n;

	for (off = 0; off < size; off += n) {
		n = size - off < DMA_MAX ? size - off : DMA_MAX;
		if (get)
			mfc_get(buf + off, ea + off, n, TAG_DATA, 0, 0);
		else
			mfc_put(buf + off, ea + off, n, TAG_DATA, 0, 0);
	}
	wait_tags(1u << TAG_DATA);
}

static uint32_t hsum(vec_uint4 v)
{
	return spu_extract(v, 0) + spu_extract(v, 1) + spu_extract(v, 2) + spu_extract(v, 3);
}

/* the copy's transform in place: quadword q holds the words 4q .. 4q + 3 */
static void transform(uint32_t size, uint32_t key)
{
	vec_uint4 *q = (vec_uint4 *)buf;
	const vec_uint4 vkey = spu_splats(key);
	const vec_uint4 step = spu_splats(4u * ECHO_K);
	vec_uint4 idx = (vec_uint4){ 0u, ECHO_K, 2u * ECHO_K, 3u * ECHO_K };
	vec_uint4 sin = spu_splats(0u), sout = spu_splats(0u);
	uint32_t i;

	for (i = 0; i < size / 16; i++) {
		const vec_uint4 v = q[i];
		const vec_uint4 o = spu_add(spu_xor(v, vkey), idx);

		sin = spu_add(sin, v);
		sout = spu_add(sout, o);
		q[i] = o;
		idx = spu_add(idx, step);
	}
	result.sum_in = hsum(sin);
	result.sum_out = hsum(sout);
}

static int job_ok(void)
{
	if (job.magic != ECHO_JOB_MAGIC)
		return 0;
	if (job.op == ECHO_OP_SPIN)
		return 1;
	return job.op == ECHO_OP_COPY && job.size >= 16 && job.size <= ECHO_MAX_BYTES && job.size % 16 == 0 &&
	       job.in_ea % 128 == 0 && job.out_ea % 128 == 0 && job.in_ea != 0 && job.out_ea != 0;
}

/* crt1 does not clear .bss, and on the console the local store holds what ran before (RPCS3 starts with zeros):
   clear it before anything relies on zeros (as TEE VP9's SPU programs do) */
extern char __bss_start[], _end[];

static __attribute__((noinline)) void clear_bss(void)
{
	memset(__bss_start, 0, (size_t)(_end - __bss_start));
}

int main(uint64_t arg1, uint64_t arg2, uint64_t arg3, uint64_t arg4)
{
	uint32_t jobs = 0, idle_from;

	(void)arg2;
	(void)arg3;
	(void)arg4;
	clear_bss();
	/* on the console the decrementer only runs once written (TEE PS3 Live, 2026-11-04) */
	spu_write_decrementer(0xFFFFFFFFu);
	idle_from = spu_read_decrementer();
	for (;;) {
		const uint32_t ea = spu_read_in_mbox();
		uint32_t t0, t, status;

		if (ea == 0)
			break;                      /* the stop word */
		t0 = spu_read_decrementer();
		jobs++;
		if (ea % 16 != 0) {             /* a DMA from there would stop the SPU with an alignment exception */
			spu_thread_throw_event(THP_EVENT_PORT, THP_ANSWER(0, ECHO_BAD_ADDR), 0);
			idle_from = spu_read_decrementer();
			continue;
		}
		mfc_get(&job, ea, sizeof(job), TAG_JOB, 0, 0);
		wait_tags(1u << TAG_JOB);
		if (job.result_ea % 16 != 0 || job.result_ea == 0) {
			spu_thread_throw_event(THP_EVENT_PORT, THP_ANSWER(job.seq, ECHO_BAD_ADDR), 0);
			idle_from = spu_read_decrementer();
			continue;
		}
		memset(&result, 0, sizeof(result));
		result.ticks_idle = idle_from - t0;
		status = ECHO_OK;
		if (!job_ok()) {
			status = ECHO_BAD_JOB;
		} else if (job.op == ECHO_OP_COPY) {
			t = spu_read_decrementer();
			dma_data(1, job.in_ea, job.size);
			result.ticks_in = dec_since(t);
			t = spu_read_decrementer();
			transform(job.size, job.key);
			result.ticks_work = dec_since(t);
			t = spu_read_decrementer();
			dma_data(0, job.out_ea, job.size);
			result.ticks_out = dec_since(t);
		} else {
			t = spu_read_decrementer();
			while (dec_since(t) < job.spin_ticks)
				;
			result.ticks_work = dec_since(t);
		}
		result.magic = ECHO_RESULT_MAGIC;
		result.seq = job.seq;
		result.op = job.op;
		result.status = status;
		result.size = job.size;
		result.arg = (uint32_t)arg1;
		result.jobs = jobs;
		result.ticks_total = dec_since(t0);
		mfc_put(&result, job.result_ea, sizeof(result), TAG_JOB, 0, 0);
		wait_tags(1u << TAG_JOB);       /* the data and the result are in memory before the answer */
		/* thrown, not sent: send_event would wait for lv2's reply in the inbound mailbox */
		spu_thread_throw_event(THP_EVENT_PORT, THP_ANSWER(job.seq, status), result.ticks_total);
		idle_from = spu_read_decrementer();
	}
	spu_thread_exit((int)jobs);
	return 0;
}
