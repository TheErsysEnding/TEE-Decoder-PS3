/* TEE HEVC - Mac stand-in for the MFC (after TEE VP9 SPU Test's mac/spu_stub, adapted for hevc/mac/spu_entropy_sim.c and
 * hevc/mac/spu_pixel_sim.c).
 *
 * Effective addresses are host pointers. Every DMA is checked against the MFC's rules: local store and main memory
 * address 16-byte aligned (or naturally aligned 1, 2, 4, 8 bytes with equal low four bits), size a multiple of 16 or
 * 1 / 2 / 4 / 8, at most 16 KB, tag 0 .. 31; and the main memory range must lie inside a region the simulation
 * registered (stub_region_add: the job, the slice data, the record buffer, the TMVP arrays, the boundary state, the
 * result) - a DMA past the end of a buffer stops the simulation.
 *
 * Unlike VP9's stand-in, a DMA is not done when it is issued but when the program waits for its tag (the latest
 * moment the MFC may finish it): a get's data arrive only then, a put's data are taken at the issue and written then.
 * Between issue and wait the local store bytes of the DMA must not change (the program must not touch a buffer
 * whose DMA is in flight); the stand-in compares them at the wait and stops on a change. A program that reads a
 * get's buffer before waiting reads what was there before - the records then differ from the Mac model's - or, with
 * stub_poison_gets set (the pixel program's simulation), 0xCD bytes the get put there at its issue: a read too early
 * then shows in the samples. At the answer (spu_event.h) no DMA may be in flight.
 *
 * DMA lists (mfc_getl / mfc_putl, the pixel program's): the list lies 8-byte aligned in the local store, at most 2048
 * elements, none with the stall-and-notify bit; every element is a DMA of its own by the rules above (the programs keep
 * to whole quadwords in lists: an element's size must be a multiple of 16), the local store address of an element is
 * the previous one's plus its size. An element's effective address is the command's high word with the element's low
 * word; with host pointers of 64 bits the command's EA must be the start of the buffer the elements point into (the
 * element's address then is the one above it, below 4 GB more) - the PS3's addresses have 32 bits. The list's bytes
 * must not change before its tag wait either.
 *
 * (leaf 1.5.1) Several programs at once, as the worker processes of hevc/mac/th_plat_mac.c (one shared main memory):
 * every DMA's copy at its wait is followed by a full memory fence, so that what a program puts before a progress line
 * is in main memory before the line, and what it gets after reading a line is read after it - the order the MFC's tag
 * waits give on the PS3. stub_get_hook (NULL but in the workers, th_worker.c) is called after every get's copy: the
 * workers model the DMA latency of a polled progress line there (and add seeded random delays).
 *
 * (leaf 1.5.2) The decrementer: by default it goes down by 7 at every read (the simulations' numbers stay the same from
 * run to run); with stub_decrementer_ns set (the workers of th_worker.c) it runs at 1 GHz on the monotonic clock, as
 * the PPU side's timebase on the Mac (thp_tick_mhz 1000) - so that the programs' tick counts are times there: the
 * decoder's split follows real loads, and the entropy program's time limit on its progress waits is one. */
#ifndef SPU_STUB_MFCIO_H
#define SPU_STUB_MFCIO_H

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define MFC_TAG_UPDATE_ALL 2

extern uint32_t stub_decrementer;
extern int stub_poison_gets;                 /* a get fills its local store bytes with 0xCD at the issue */
extern uint64_t stub_dma_bytes_in, stub_dma_bytes_out, stub_dmas;

/* main memory regions the program may reach */
void stub_region_add(const void *p, size_t size);
void stub_region_clear(void);
int stub_region_ok(uint64_t ea, uint32_t size);

/* DMAs in flight (list elements count one each) */
#define STUB_MAX_PENDING 32768
typedef struct {
	int put;
	uint8_t *ls;
	uint64_t ea;
	uint32_t size, tag;
	uint8_t *snap;                           /* the local store bytes at the issue */
} stub_dma;
extern stub_dma stub_pending[STUB_MAX_PENDING];
extern int stub_npending;
extern uint32_t stub_tag_mask;

/* (leaf 1.5.1) after a get's data arrived in the local store (see the top); a weak definition, so that every program's
   build has it whether or not a worker sets it */
__attribute__((weak)) void (*stub_get_hook)(uint64_t ea, const void *ls, uint32_t size) = 0;

static inline void stub_fail(const char *what, const void *ls, uint64_t ea, uint32_t size, uint32_t tag)
{
	fprintf(stderr, "SPU STUB: %s (ls %p ea 0x%llx size %u tag %u)\n", what, ls, (unsigned long long)ea, size, tag);
	abort();
}

static inline void stub_dma_issue(int put, volatile void *ls, uint64_t ea, uint32_t size, uint32_t tag)
{
	const uintptr_t l = (uintptr_t)ls;
	stub_dma *d;

	if (tag > 31)
		stub_fail("tag out of range", (const void *)ls, ea, size, tag);
	if (size == 0 || size > 16384)
		stub_fail("size 0 or above 16 KB", (const void *)ls, ea, size, tag);
	if (size < 16) {
		if ((size != 1 && size != 2 && size != 4 && size != 8) || (l & (size - 1)) || ((l ^ ea) & 15))
			stub_fail("small DMA not naturally aligned", (const void *)ls, ea, size, tag);
	} else if ((l & 15) || (ea & 15) || (size & 15)) {
		stub_fail("DMA not 16-byte aligned / not whole quadwords", (const void *)ls, ea, size, tag);
	}
	if (!stub_region_ok(ea, size))
		stub_fail("DMA outside the registered main memory", (const void *)ls, ea, size, tag);
	if (stub_npending >= STUB_MAX_PENDING)
		stub_fail("too many DMAs in flight (no tag wait?)", (const void *)ls, ea, size, tag);
	d = &stub_pending[stub_npending++];
	d->put = put;
	d->ls = (uint8_t *)l;
	d->ea = ea;
	d->size = size;
	d->tag = tag;
	d->snap = malloc(size);
	if (!d->snap)
		stub_fail("out of memory", (const void *)ls, ea, size, tag);
	if (!put && stub_poison_gets)
		memset((void *)l, 0xCD, size);
	memcpy(d->snap, (const void *)l, size);
	stub_dmas++;
}

static inline void mfc_get(volatile void *ls, uint64_t ea, uint32_t size, uint32_t tag, uint32_t tid, uint32_t rid)
{
	(void)tid;
	(void)rid;
	stub_dma_issue(0, ls, ea, size, tag);
}

static inline void mfc_put(volatile void *ls, uint64_t ea, uint32_t size, uint32_t tag, uint32_t tid, uint32_t rid)
{
	(void)tid;
	(void)rid;
	stub_dma_issue(1, ls, ea, size, tag);
}

static inline void mfc_write_tag_mask(uint32_t m)
{
	stub_tag_mask = m;
}

/* the DMAs of the tags in the mask complete, in the order they were issued */
static inline uint32_t spu_mfcstat(uint32_t t)
{
	int k = 0;

	(void)t;
	for (int i = 0; i < stub_npending; i++) {
		stub_dma *d = &stub_pending[i];

		if (!(stub_tag_mask >> d->tag & 1)) {
			stub_pending[k++] = *d;
			continue;
		}
		if (memcmp(d->snap, d->ls, d->size))
			stub_fail(d->put == 2 ? "DMA list changed before its tag wait" :
			          d->put ? "local store of a put changed before its tag wait" :
			                   "local store of a get written before its tag wait", d->ls, d->ea, d->size, d->tag);
		if (d->put == 2) {
			/* (a list: nothing to move) */
		} else if (d->put) {
			__atomic_thread_fence(__ATOMIC_SEQ_CST);
			memcpy((void *)(uintptr_t)d->ea, d->snap, d->size);
			__atomic_thread_fence(__ATOMIC_SEQ_CST);
			stub_dma_bytes_out += d->size;
		} else {
			__atomic_thread_fence(__ATOMIC_SEQ_CST);
			memcpy(d->ls, (const void *)(uintptr_t)d->ea, d->size);
			__atomic_thread_fence(__ATOMIC_SEQ_CST);
			stub_dma_bytes_in += d->size;
			if (stub_get_hook)
				stub_get_hook(d->ea, d->ls, d->size);
		}
		free(d->snap);
	}
	stub_npending = k;
	return 0;
}

/* DMA lists */
typedef struct mfc_list_element {
	uint64_t notify : 1;
	uint64_t reserved : 16;
	uint64_t size : 15;
	uint64_t eal : 32;
} mfc_list_element_t;

static inline void stub_dma_list(int put, volatile void *ls, uint64_t ea, const volatile void *list, uint32_t bytes,
                                 uint32_t tag)
{
	const mfc_list_element_t *l = (const mfc_list_element_t *)(uintptr_t)list;
	uint8_t *p = (uint8_t *)(uintptr_t)ls;
	stub_dma *d;

	if (((uintptr_t)list & 7) || (bytes & 7) || bytes == 0 || bytes > 2048 * 8)
		stub_fail("DMA list not 8-byte aligned, empty or longer than 2048 elements", (const void *)ls, ea, bytes, tag);
	for (uint32_t k = 0; k < bytes / 8; k++) {
		uint64_t e = (ea & 0xFFFFFFFF00000000ull) | (uint64_t)l[k].eal;
		const uint32_t n = (uint32_t)l[k].size;

		if (l[k].notify)
			stub_fail("DMA list element with stall-and-notify", p, e, n, tag);
		if (n == 0 || (n & 15))
			stub_fail("DMA list element not of whole quadwords", p, e, n, tag);
		if (e < ea)
			e += 1ull << 32;                             /* (a buffer across a 4 GB boundary of the host) */
		stub_dma_issue(put, p, e, n, tag);
		p += n;
	}
	/* the list itself must stay as it is until the wait: a pseudo DMA that only compares */
	if (stub_npending >= STUB_MAX_PENDING)
		stub_fail("too many DMAs in flight (no tag wait?)", (const void *)ls, ea, bytes, tag);
	d = &stub_pending[stub_npending++];
	d->put = 2;
	d->ls = (uint8_t *)(uintptr_t)list;
	d->ea = 0;
	d->size = bytes;
	d->tag = tag;
	d->snap = malloc(bytes);
	if (!d->snap)
		stub_fail("out of memory", (const void *)ls, ea, bytes, tag);
	memcpy(d->snap, (const void *)(uintptr_t)list, bytes);
}
#define mfc_getl(ls, ea, list, bytes, tag, tid, rid) stub_dma_list(0, (ls), (ea), (list), (bytes), (tag))
#define mfc_putl(ls, ea, list, bytes, tag, tid, rid) stub_dma_list(1, (ls), (ea), (list), (bytes), (tag))

/* (leaf 1.5.2) a weak definition as stub_get_hook's: 0 everywhere but in the workers */
__attribute__((weak)) int stub_decrementer_ns = 0;

static inline uint32_t spu_read_decrementer(void)
{
	if (stub_decrementer_ns)
		return stub_decrementer - (uint32_t)clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
	return stub_decrementer -= 7;
}

static inline void spu_write_decrementer(uint32_t v)
{
	stub_decrementer = stub_decrementer_ns ? v + (uint32_t)clock_gettime_nsec_np(CLOCK_UPTIME_RAW) : v;
}

/* (the simulation calls the program's job function itself; main's mailbox loop is the SPU's alone) */
static inline uint32_t spu_read_in_mbox(void)
{
	return 0;
}

#endif
