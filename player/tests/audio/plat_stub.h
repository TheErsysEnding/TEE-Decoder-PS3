/* plat_stub.h - the sound tests' helpers around their mp_plat stand-in (plat_stub.c) and simulated device
   (dev_stub.c) */
#ifndef PLAT_STUB_H
#define PLAT_STUB_H
#include <stdint.h>
#include "../../src/core/mp_audio.h"

void stub_time_manual(int on);           /* 1: mp_time_us returns the test's clock */
void stub_time_set(int64_t us);
void stub_time_add(int64_t us);
extern int stub_log_quiet;               /* 1: mp_log prints nothing */

/* the simulated device (dev_stub.c): mp_audio_device_open only keeps the fill; the test plays blocks itself */
extern mp_audio_fill_fn stub_dev_fill;
extern void *stub_dev_user;
extern int stub_dev_fail;                /* 1: mp_audio_device_open fails */
void stub_dev_play(float *out, int frames, int64_t play_time_us);   /* one block through the mixer */

#endif
