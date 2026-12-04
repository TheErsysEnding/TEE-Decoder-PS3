/* Mac stand-in for the MFC (mac/tdec_sim only): effective addresses are 32-bit offsets into one shared
   arena at stub_mem_base (every simulated SPE is a process of its own on the same mapping); DMA is memcpy
   with the MFC's rules checked (16-byte alignment on both sides, sizes a multiple of 16 up to 16 KB, list
   elements likewise). A full memory barrier before every transfer and at every tag wait gives the ordering
   the decoder relies on (data put and waited for, then the progress word; progress read, then data). The
   mailbox and the events are pipes (mac/plat_sim.c); the decrementer counts down at the PS3's timebase rate
   from the Mac's clock. STUB_JITTER (environment) adds random sleeps to DMA, to shake the SPEs' timing. */
#ifndef SPU_STUB_MFCIO_H
#define SPU_STUB_MFCIO_H

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sched.h>

#define MFC_TAG_UPDATE_ALL 2

typedef struct mfc_list_element {
	uint64_t notify : 1;
	uint64_t reserved : 16;
	uint64_t size : 15;
	uint64_t eal : 32;
} mfc_list_element_t;

extern uint8_t *stub_mem_base;
extern uint64_t stub_mem_size;
extern uint64_t stub_dma_in, stub_dma_out;
extern int stub_jitter;
uint32_t stub_read_mbox(void);
void stub_throw_event(uint32_t port, uint32_t data0, uint32_t data1);

static inline void stub_fence(void)
{
	__atomic_thread_fence(__ATOMIC_SEQ_CST);
}

static inline void stub_maybe_sleep(void)
{
	if (stub_jitter && (rand() % 64) == 0)
		usleep((useconds_t)(rand() % 200));
}

static inline void stub_check(const void *ls, uint64_t ea, uint32_t size)
{
	if (((uintptr_t)ls & 15) || (ea & 15) || (size & 15) || size == 0 || size > 16384 || ea + size > stub_mem_size || ea < 4096) {
		fprintf(stderr, "DMA rule broken: ls %p ea 0x%llx size %u\n", ls, (unsigned long long)ea, size);
		abort();
	}
}

static inline void mfc_get(volatile void *ls, uint64_t ea, uint32_t size, uint32_t tag, uint32_t tid, uint32_t rid)
{
	(void)tag; (void)tid; (void)rid;
	stub_check((const void *)ls, ea, size);
	stub_maybe_sleep();
	stub_fence();
	memcpy((void *)ls, stub_mem_base + ea, size);
	stub_fence();
	stub_dma_in += size;
}

static inline void mfc_put(volatile void *ls, uint64_t ea, uint32_t size, uint32_t tag, uint32_t tid, uint32_t rid)
{
	(void)tag; (void)tid; (void)rid;
	stub_check((const void *)ls, ea, size);
	stub_maybe_sleep();
	stub_fence();
	memcpy(stub_mem_base + ea, (const void *)ls, size);
	stub_fence();
	stub_dma_out += size;
}

static inline void stub_list(volatile void *ls, uint64_t eah, const mfc_list_element_t *l, uint32_t size, int put)
{
	uint8_t *p = (uint8_t *)ls;
	uint32_t i;

	if (((uintptr_t)l & 7) || (size & 7) || size == 0 || size > 2048 * 8) {
		fprintf(stderr, "DMA list rule broken: list %p size %u\n", (const void *)l, size);
		abort();
	}
	stub_maybe_sleep();
	stub_fence();
	for (i = 0; i < size / 8; i++) {
		uint64_t ea = (eah << 32) | l[i].eal;
		uint32_t n = (uint32_t)l[i].size;

		stub_check(p, ea, n);
		if (put) {
			memcpy(stub_mem_base + ea, p, n);
			stub_dma_out += n;
		} else {
			memcpy(p, stub_mem_base + ea, n);
			stub_dma_in += n;
		}
		p += n;
	}
	stub_fence();
}

#define mfc_getl(ls, ea, l, size, tag, tid, rid) stub_list((ls), (ea), (l), (size), 0)
#define mfc_putl(ls, ea, l, size, tag, tid, rid) stub_list((ls), (ea), (l), (size), 1)

static inline void mfc_write_tag_mask(uint32_t m) { (void)m; }
static inline uint32_t spu_mfcstat(uint32_t t) { (void)t; stub_fence(); return 0; }
static inline uint32_t spu_read_decrementer(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return 0xFFFFFFFFu - (uint32_t)(((uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec) * 798ull / 10000ull);
}
static inline void spu_write_decrementer(uint32_t v) { (void)v; }
static inline uint32_t spu_read_in_mbox(void) { return stub_read_mbox(); }

/* waiting for another SPE: let the other processes run */
#define SPU_SPIN() usleep(5)

#endif
