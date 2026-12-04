/* TEE HEVC - Mac stand-in (hevc/mac/spu_entropy_sim.c): the SPU program's answer. Every DMA of a job must be complete
   when the program answers (thp_plat.h): the stand-in checks that none is in flight (spu_mfcio.h). */
#ifndef SPU_STUB_EVENT_H
#define SPU_STUB_EVENT_H
#include <stdint.h>
void stub_answer(uint32_t port, uint32_t data0, uint32_t data1);
#define spu_thread_throw_event(port, d0, d1) stub_answer((uint32_t)(port), (uint32_t)(d0), (uint32_t)(d1))
#endif
