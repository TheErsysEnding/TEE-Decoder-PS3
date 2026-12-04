/* Mac stand-in for the MFC: DMA is memcpy on host pointers, with the MFC's rules checked (16-byte
   alignment on both sides, sizes a multiple of 16, at most 16 KB). Only for mac/spu_sim. */
#ifndef SPU_STUB_MFCIO_H
#define SPU_STUB_MFCIO_H

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MFC_TAG_UPDATE_ALL 2

extern uint32_t stub_decrementer;
extern uint64_t stub_dma_bytes_in, stub_dma_bytes_out;

static inline void stub_dma_check(const void *ls, uint64_t ea, uint32_t size, uint32_t tag)
{
	if (((uintptr_t)ls & 15) || (ea & 15) || (size & 15) || size == 0 || size > 16384 || tag > 31) {
		fprintf(stderr, "DMA rule broken: ls %p ea 0x%llx size %u tag %u\n", ls, (unsigned long long)ea, size, tag);
		abort();
	}
}

static inline void mfc_get(volatile void *ls, uint64_t ea, uint32_t size, uint32_t tag, uint32_t tid, uint32_t rid)
{
	(void)tid;
	(void)rid;
	stub_dma_check((const void *)ls, ea, size, tag);
	memcpy((void *)ls, (const void *)(uintptr_t)ea, size);
	stub_dma_bytes_in += size;
}

static inline void mfc_put(volatile void *ls, uint64_t ea, uint32_t size, uint32_t tag, uint32_t tid, uint32_t rid)
{
	(void)tid;
	(void)rid;
	stub_dma_check((const void *)ls, ea, size, tag);
	memcpy((void *)(uintptr_t)ea, (const void *)ls, size);
	stub_dma_bytes_out += size;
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
