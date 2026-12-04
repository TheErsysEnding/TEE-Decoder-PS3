/* th_worker - one SPE of the Mac run of TEE HEVC's building block (leaf 1.5.1): hevc/mac/th_plat_mac.c starts it for
 * thp_spe_start. Built once per SPU program, as spu_entropy_sim / spu_pixel_sim build the programs:
 *   th_worker_entropy = this file (-DTHW_ENTROPY) + hevc/mac/spu_stub/spe_program.c (the entropy program)
 *   th_worker_pixel   = this file (-DTHW_PIXEL)   + hevc/mac/spu_stub/px_program.c  (the pixel program)
 *
 *   th_worker_<name> BASE SIZE SPE DELAY_US SEED      (file descriptors 3: the shared memory, 4: the mailbox, 5: the
 *                                                      answers - th_plat_mac.c's)
 *
 * The shared memory goes to BASE (the same address as in the PPU process: effective addresses are host pointers) and
 * is the one main memory region the program may reach (the stand-in MFC refuses DMA elsewhere). Every 32-bit word of
 * the mailbox is a job's address, its low half (the high half is BASE's); the program's job function runs it, as the
 * SPU's mailbox loop would, and its answer goes back as two words (data0, data1). The word 0 ends the worker: it
 * answers { 0xFFFFFFFF, jobs } and exits with 0. A mailbox that ends (the PPU process is gone) ends it with 1.
 *
 * DMA latency and random delays: the stand-in MFC calls stub_get_hook after every get. A progress line (128 bytes)
 * polled again from the same address waits a little more each time (yield, then 2 .. 64 us): a wait for rows that
 * another SPE makes then costs no CPU, and the pixel program's spin limit of its progress waits lasts long enough for
 * the Mac's slower SPEs. With DELAY_US > 0 every job starts after a random wait of up to DELAY_US and one get in 256
 * waits up to DELAY_US / 4, from the seeded generator: other interleavings of the SPEs on every run with another seed.
 * (leaf 1.5.2) The programs' decrementer runs on the clock here (1 GHz, spu_mfcio.h: stub_decrementer_ns), as the
 * PPU side's timebase on the Mac: their tick counts are nanoseconds. */
#include <errno.h>
#include <sched.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

#if defined(THW_PIXEL)
#include "spu_stub/px_program.h"
#define SIM_JOB px_sim_job
#define PROGRAM "spu_pixel"
#elif defined(THW_ENTROPY)
#include "spu_stub/spe_program.h"
#define SIM_JOB spe_sim_job
#define PROGRAM "spu_entropy"
#else
#error "th_worker.c: -DTHW_PIXEL or -DTHW_ENTROPY"
#endif

extern void (*stub_get_hook)(uint64_t ea, const void *ls, uint32_t size);
extern int stub_decrementer_ns;

static uint32_t rng;
static int delay_us, spe;
static uint64_t poll_ea;
static int poll_n;

static uint32_t next_rand(void)
{
	rng ^= rng << 13;
	rng ^= rng >> 17;
	rng ^= rng << 5;
	return rng;
}

static void sleep_us(int us)
{
	struct timespec t;

	if (us <= 0)
		return;
	t.tv_sec = us / 1000000;
	t.tv_nsec = (long)(us % 1000000) * 1000;
	nanosleep(&t, NULL);
}

static void get_hook(uint64_t ea, const void *ls, uint32_t size)
{
	(void)ls;
	if (size == 128 && ea == poll_ea) {
		/* a progress line polled again: the next poll a little later */
		if (poll_n < 16)
			poll_n++;
		if (poll_n <= 2)
			sched_yield();
		else
			sleep_us(poll_n < 8 ? 1 << (poll_n - 2) : 64);
	} else {
		poll_ea = size == 128 ? ea : 0;
		poll_n = 0;
	}
	if (delay_us > 0 && (next_rand() & 255) == 0)
		sleep_us((int)(next_rand() % (uint32_t)(delay_us / 4 + 1)));
}

static int write_all(int fd, const void *p, size_t n)
{
	const uint8_t *b = p;

	while (n) {
		const ssize_t w = write(fd, b, n);

		if (w < 0 && errno == EINTR)
			continue;
		if (w <= 0)
			return -1;
		b += w;
		n -= (size_t)w;
	}
	return 0;
}

int main(int argc, char **argv)
{
	uint64_t base, size;
	uint32_t jobs = 0;
	void *p;

	if (argc != 6) {
		fprintf(stderr, "usage: th_worker_* BASE SIZE SPE DELAY_US SEED (started by th_plat_mac.c)\n");
		return 2;
	}
	base = strtoull(argv[1], NULL, 16);
	size = strtoull(argv[2], NULL, 16);
	spe = atoi(argv[3]);
	delay_us = atoi(argv[4]);
	rng = (uint32_t)strtoul(argv[5], NULL, 10) | 1u;
	/* the shared memory at the PPU process's address (the range must be free here: a fresh process) */
	p = mmap((void *)(uintptr_t)base, (size_t)size, PROT_READ | PROT_WRITE, MAP_SHARED, 3, 0);
	if (p != (void *)(uintptr_t)base) {
		if (p != MAP_FAILED)
			munmap(p, (size_t)size);
		p = mmap((void *)(uintptr_t)base, (size_t)size, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_FIXED, 3, 0);
		if (p != (void *)(uintptr_t)base) {
			fprintf(stderr, "th_worker %s SPE %d: the shared memory does not map at 0x%llx: %s\n", PROGRAM, spe,
			        (unsigned long long)base, strerror(errno));
			return 1;
		}
	}
	close(3);
	stub_region_clear();
	stub_region_add(p, (size_t)size);
	stub_get_hook = get_hook;
	stub_decrementer_ns = 1;                 /* (leaf 1.5.2: the programs' ticks are nanoseconds, spu_mfcio.h) */
	for (;;) {
		uint32_t word, ans[2];
		ssize_t n;
		size_t got = 0;

		while (got < 4) {
			n = read(4, (uint8_t *)&word + got, 4 - got);
			if (n < 0 && errno == EINTR)
				continue;
			if (n <= 0)
				return 1;                        /* (the PPU process is gone) */
			got += (size_t)n;
		}
		if (word == 0)
			break;
		if (delay_us > 0)
			sleep_us((int)(next_rand() % (uint32_t)(delay_us + 1)));
		jobs++;
		ans[0] = SIM_JOB((base & 0xFFFFFFFF00000000ull) | word, &ans[1]);
		if (write_all(5, ans, sizeof(ans)) != 0)
			return 1;
	}
	{
		const uint32_t end[2] = { 0xFFFFFFFFu, jobs };

		write_all(5, end, sizeof(end));
	}
	return 0;
}
