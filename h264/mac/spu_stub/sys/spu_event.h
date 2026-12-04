/* Mac stand-in (mac/tdec_sim only): the event goes to the simulation's answer pipe */
#include <stdint.h>
void stub_throw_event(uint32_t port, uint32_t data0, uint32_t data1);
static inline int spu_thread_throw_event(unsigned p, unsigned a, unsigned b) { stub_throw_event(p, a, b); return 0; }
