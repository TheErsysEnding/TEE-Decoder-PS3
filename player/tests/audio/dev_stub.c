/* dev_stub.c - a simulated sound device for the stream and mixer tests: it keeps the fill that mp_audio_init hands
   it and plays nothing by itself - the test calls stub_dev_play with the play time it wants for each block. */
#include <string.h>
#include "../../src/audio/audio_int.h"
#include "plat_stub.h"

mp_audio_fill_fn stub_dev_fill;
void *stub_dev_user;
int stub_dev_fail;
static int64_t blocks;

int mp_audio_device_open(mp_audio_fill_fn fill, void *user)
{
	if (stub_dev_fail)
		return -1;
	stub_dev_fill = fill;
	stub_dev_user = user;
	blocks = 0;
	return 0;
}

void mp_audio_device_close(void)
{
	stub_dev_fill = NULL;
	stub_dev_user = NULL;
}

int mp_audio_device_latency_us(void)
{
	return 0;
}

void mp_audio_device_stats(mp_audio_dev_stats *st)
{
	memset(st, 0, sizeof(*st));
	st->blocks = blocks;
	st->block_frames = MP_MIX_BLOCK;
}

void stub_dev_play(float *out, int frames, int64_t play_time_us)
{
	if (stub_dev_fill) {
		stub_dev_fill(out, frames, play_time_us, stub_dev_user);
		blocks++;
	}
}
