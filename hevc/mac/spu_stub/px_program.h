/* TEE HEVC - the SPU pixel program on the Mac (px_program.c): what hevc/mac/spu_pixel_sim.c calls */
#ifndef PX_PROGRAM_H
#define PX_PROGRAM_H

#include <stddef.h>
#include <stdint.h>

/* one job at ea (a hevc_pjob, as the mailbox would carry its address): the answer word (THP_ANSWER), *data1 the
   answer's second word (ticks_total) */
uint32_t px_sim_job(uint64_t ea, uint32_t *data1);
/* the main memory the program may reach by DMA during the next job (anything else stops the simulation) */
void stub_region_clear(void);
void stub_region_add(const void *p, size_t size);
/* DMA statistics so far */
void px_sim_dma_stats(uint64_t *in, uint64_t *out, uint64_t *n);
/* the program's static buffers and tables (bytes) */
size_t px_sim_ls_bytes(void);
/* the kernel test (spu_pixel_sim -kernels): the program's kernels against the Mac model's functions on random data;
   0 when all are equal, else the number of differences (the first ones described on stderr) */
int px_sim_kernel_test(uint32_t seed, int rounds);

#endif
