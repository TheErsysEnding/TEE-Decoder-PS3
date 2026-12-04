/* Mac stand-in for the MFC (after TEE CABAC SPU Test's): DMA is memcpy on host pointers, with the MFC's rules checked
   (16-byte alignment on both sides, sizes a multiple of 16, at most 16 KB, tags 0..31; the atomic commands: 128 bytes,
   128-byte aligned). For mac/spu_sim, mac/spu_pixel_sim, mac/test_chroma_plan.

   Every DMA is done when it is issued - there is no DMA timing: a missing tag wait, a buffer reused before its DMA is
   done, does not show here.

   mac/spu_sim runs the two entropy SPEs of a frame as two processes on shared memory: then stub_sh points into that
   memory (the atomic commands' lock and reservation generation), every DMA is a memory barrier (stub_fence), and a DMA
   read of [stub_spin_lo, stub_spin_hi) - the
   exchange's flags, which an SPE polls while it waits for the other - sleeps a little first, so that a waiting
   process gives up its core (and the SPU program's 200 ms timeout, counted in decrementer reads, stays far away). */
#ifndef SPU_STUB_MFCIO_H
#define SPU_STUB_MFCIO_H

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define MFC_TAG_UPDATE_ALL 2
#define MFC_PUTLLC_STATUS  0x00000001
#define MFC_PUTLLUC_STATUS 0x00000002
#define MFC_GETLLAR_STATUS 0x00000004

extern uint32_t stub_decrementer;
extern uint64_t stub_dma_bytes_in, stub_dma_bytes_out, stub_dmas;

/* the atomic commands' state: a lock and a generation that every putllc that succeeds counts up (in shared memory when
   two processes are two SPEs) */
struct stub_shared {
	volatile uint32_t lock;
	volatile uint32_t gen;
};
static struct stub_shared stub_sh_local __attribute__((unused));
static struct stub_shared *stub_sh __attribute__((unused)) = &stub_sh_local;
static uint64_t stub_spin_lo __attribute__((unused)), stub_spin_hi __attribute__((unused));
static int stub_fence __attribute__((unused));                  /* two processes: every DMA a full memory barrier */
static uint64_t stub_res_ea __attribute__((unused));            /* this SPE's reservation (getllar) */
static uint32_t stub_res_gen __attribute__((unused));
static int stub_res_valid __attribute__((unused));
static uint32_t stub_atomic_status __attribute__((unused));

static inline void stub_dma_check(const void *ls, uint64_t ea, uint32_t size, uint32_t tag)
{
	if (((uintptr_t)ls & 15) || (ea & 15) || (size & 15) || size == 0 || size > 16384 || tag > 31) {
		fprintf(stderr, "DMA rule broken: ls %p ea 0x%llx size %u tag %u\n", ls, (unsigned long long)ea, size, tag);
		abort();
	}
	stub_dmas++;
}

static inline void mfc_get(volatile void *ls, uint64_t ea, uint32_t size, uint32_t tag, uint32_t tid, uint32_t rid)
{
	(void)tid;
	(void)rid;
	stub_dma_check((const void *)ls, ea, size, tag);
	if (ea >= stub_spin_lo && ea < stub_spin_hi) {
		const struct timespec ts = { 0, 20000 };

		nanosleep(&ts, NULL);
	}
	if (stub_fence)
		__atomic_thread_fence(__ATOMIC_SEQ_CST);  /* (another process's stores first: an SPE's counts, then its flag) */
	memcpy((void *)ls, (const void *)(uintptr_t)ea, size);
	if (stub_fence)
		__atomic_thread_fence(__ATOMIC_SEQ_CST);
	stub_dma_bytes_in += size;
}

static inline void mfc_put(volatile void *ls, uint64_t ea, uint32_t size, uint32_t tag, uint32_t tid, uint32_t rid)
{
	(void)tid;
	(void)rid;
	stub_dma_check((const void *)ls, ea, size, tag);
	if (stub_fence)
		__atomic_thread_fence(__ATOMIC_SEQ_CST);
	memcpy((void *)(uintptr_t)ea, (const void *)ls, size);
	if (stub_fence)
		__atomic_thread_fence(__ATOMIC_SEQ_CST);
	stub_dma_bytes_out += size;
}

#define mfc_putf mfc_put                    /* (fenced: the stand-in's DMAs are done in order anyway) */

/* DMA lists: each element moves size bytes between the next local store bytes and (ea's high word | eal) */
typedef struct mfc_list_element {
	uint64_t notify : 1;
	uint64_t reserved : 16;
	uint64_t size : 15;
	uint64_t eal : 32;
} mfc_list_element_t;

static inline void stub_dma_list(int put, volatile void *ls, uint64_t ea, const mfc_list_element_t *list, uint32_t bytes, uint32_t tag)
{
	uint8_t *l = (uint8_t *)ls;

	if (((uintptr_t)list & 7) || (bytes & 7) || bytes == 0) {
		fprintf(stderr, "DMA list rule broken: list %p bytes %u\n", (const void *)list, bytes);
		abort();
	}
	for (uint32_t k = 0; k < bytes / 8; k++) {
		const uint64_t e = (ea & 0xFFFFFFFF00000000ull) | list[k].eal;
		const uint32_t n = (uint32_t)list[k].size;

		if (put)
			mfc_put(l, e, n, tag, 0, 0);
		else
			mfc_get(l, e, n, tag, 0, 0);
		l += (n + 15) & ~15u;
	}
}
#define mfc_getl(ls, ea, list, bytes, tag, tid, rid) stub_dma_list(0, (ls), (ea), (list), (bytes), (tag))
#define mfc_putl(ls, ea, list, bytes, tag, tid, rid) stub_dma_list(1, (ls), (ea), (list), (bytes), (tag))
#define mfc_getlf mfc_getl                  /* (fenced: the stand-in's DMAs are done in order anyway) */
#define mfc_getf  mfc_get

/* ---- the atomic commands: a reservation on a 128-byte line ------------------------------------------------------
   getllar loads the line and reserves it; putllc stores it only if no putllc of another SPE stored a line since
   (then MFC_PUTLLC_STATUS: the reservation was lost). The real MFC also loses it to any other write into the line -
   the SPU program writes its line (the tile column counter, tile_claim) only with putllc. */
static inline void stub_atomic_check(const void *ls, uint64_t ea)
{
	if (((uintptr_t)ls & 127) || (ea & 127)) {
		fprintf(stderr, "atomic DMA rule broken: ls %p ea 0x%llx (128-byte alignment)\n", ls, (unsigned long long)ea);
		abort();
	}
	stub_dmas++;
}

static inline void stub_lock(void)
{
	while (__atomic_exchange_n(&stub_sh->lock, 1u, __ATOMIC_ACQUIRE))
		;
}

static inline void stub_unlock(void)
{
	__atomic_store_n(&stub_sh->lock, 0u, __ATOMIC_RELEASE);
}

static inline void mfc_getllar(volatile void *ls, uint64_t ea, uint32_t tid, uint32_t rid)
{
	(void)tid;
	(void)rid;
	stub_atomic_check((const void *)ls, ea);
	stub_lock();
	memcpy((void *)ls, (const void *)(uintptr_t)ea, 128);
	stub_res_ea = ea;
	stub_res_gen = stub_sh->gen;
	stub_res_valid = 1;
	stub_unlock();
	stub_dma_bytes_in += 128;
	stub_atomic_status = MFC_GETLLAR_STATUS;
}

static inline void mfc_putllc(volatile void *ls, uint64_t ea, uint32_t tid, uint32_t rid)
{
	(void)tid;
	(void)rid;
	stub_atomic_check((const void *)ls, ea);
	stub_lock();
	if (stub_res_valid && stub_res_ea == ea && stub_res_gen == stub_sh->gen) {
		memcpy((void *)(uintptr_t)ea, (const void *)ls, 128);
		stub_sh->gen++;
		stub_atomic_status = 0;
		stub_dma_bytes_out += 128;
	} else {
		stub_atomic_status = MFC_PUTLLC_STATUS;
	}
	stub_res_valid = 0;
	stub_unlock();
}

static inline uint32_t mfc_read_atomic_status(void)
{
	return stub_atomic_status;
}

static inline void mfc_write_tag_mask(uint32_t m)
{
	(void)m;
}

static inline uint32_t spu_mfcstat(uint32_t t)
{
	(void)t;
	return 0;
}

static inline uint32_t spu_read_decrementer(void)
{
	return stub_decrementer -= 7;
}

static inline void spu_write_decrementer(uint32_t v)
{
	stub_decrementer = v;
}

static inline uint32_t spu_read_in_mbox(void)
{
	return 0;
}

#endif
