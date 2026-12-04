/* audio_out.c (PS3) - TEE Media Player PS3, the sound device (mp_audio.h) on PSL1GHT's libaudio (the system's
   cellAudio): one port of 2 channels, float, 8 blocks of 256 frames (5.33 ms each); the port's notify event queue
   wakes a thread of high priority each time the port moves to the next block, and the thread keeps the LEAD blocks
   after the one playing filled (the mixer's fill), zeroing blocks already played (so that a thread that falls behind
   is heard as silence, not as old sound).

   Play times. A block's time is when the port begins to read it: the time of the block being read (the port's own
   time stamp - audioGetPortTimestamp for the tag audioGetPortBlockTag gives that block - else the event's arrival)
   plus 5333.33 us for every block after it. The observations go through a filter that follows the port's period
   exactly and corrects its phase by an eighth of each error (jitter of the event's arrival averages out; a jump of
   more than 4 ms - the thread was held up, the port restarted - starts it anew). The port's times are the system
   time (sysGetSystemTime); they are moved onto mp_time_us's scale by the offset between the two clocks, measured
   when the device opens. What the system adds after the port (its own mixing, HDMI) is not known to the app: about
   a block, OUT_LATENCY_US - to be measured on the console.

   Close: the thread ends, then port stop, the queue's removal, port close, queue destroy, audioQuit (and the audio
   module unloaded if this file loaded it). */
#include <stdio.h>
#include <string.h>
#include <audio/audio.h>
#include <sys/event_queue.h>
#include <sys/systime.h>
#include <sys/thread.h>
#include <lv2/systime.h>
#include <sysmodule/sysmodule.h>
#include "../../core/mp_audio.h"
#include "../../core/mp_plat.h"

extern volatile int64_t mp_ps3_audio_beat;   /* (plat_ps3.c's watch: the audio thread's last turn) */
#include "../../audio/audio_int.h"

/* in PSL1GHT's libaudio (cellAudioGetPortTimestamp, cellAudioGetPortBlockTag) but not in its audio.h */
extern s32 audioGetPortTimestamp(u32 portNum, u64 tag, u64 *stamp);
extern s32 audioGetPortBlockTag(u32 portNum, u64 blockNo, u64 *tag);

#define BLOCK           AUDIO_BLOCK_SAMPLES                /* 256 */
#define BLOCK_FLOATS    (2 * BLOCK)
#define LEAD            4                                  /* blocks filled ahead: 21.3 ms */
#define PERIOD_US       (1000000.0 * BLOCK / MP_AUDIO_RATE) /* 5333.33 */
#define OUT_LATENCY_US  5333                               /* the system's part after the port, assumed */
#define THREAD_PRIO     200                                /* above the app's other threads (1000 and up) */
#define THREAD_STACK    (64 * 1024)
#define EVENT_WAIT_US   20000
#define LV2_ETIMEDOUT   0x8001000Bu

enum { HAVE_MODULE = 1, HAVE_LIB = 2, HAVE_PORT = 4, HAVE_QUEUE = 8, HAVE_NOTIFY = 16, HAVE_START = 32, HAVE_THREAD = 64 };

static struct {
	int have;
	volatile int quit;
	u32 port;
	audioPortConfig cfg;
	sys_event_queue_t queue;
	sys_ipc_key_t key;
	sys_ppu_thread_t thread;
	mp_audio_fill_fn fill;
	void *user;
	int64_t clock_offset;                /* mp_time_us() - sysGetSystemTime() */
	/* the filter of block times */
	int pll_on;
	int64_t pll_block;                   /* the block count its time refers to */
	double pll_time;                     /* when block pll_block began (mp_time_us scale) */
	/* counters */
	int64_t blocks_seen;                 /* blocks the port has begun since start (unwrapped read index) */
	mp_audio_dev_stats st;
} P;

static int64_t sys_to_mp(int64_t sys_us)
{
	return sys_us + P.clock_offset;
}

/* when the block being read (absolute count `n`) began, on mp_time_us's scale */
static double block_start(int64_t n, u32 cur, int64_t event_time)
{
	double obs = (double)event_time, err;
	u64 tag = 0, stamp = 0;

	if (audioGetPortBlockTag(P.port, cur, &tag) == 0 && audioGetPortTimestamp(P.port, tag, &stamp) == 0 &&
	    (int64_t)stamp > 0) {
		const double t = (double)sys_to_mp((int64_t)stamp);

		/* plausible: at most a period after the event, at most two periods before it */
		if (t <= obs + PERIOD_US && t >= obs - 2 * PERIOD_US)
			obs = t;
		else
			P.st.timestamp_fallbacks++;
	} else
		P.st.timestamp_fallbacks++;
	if (!P.pll_on) {
		P.pll_on = 1;
		P.pll_block = n;
		P.pll_time = obs;
		return obs;
	}
	err = obs - (P.pll_time + (double)(n - P.pll_block) * PERIOD_US);
	if (err > 4000.0 || err < -4000.0) {
		P.pll_block = n;
		P.pll_time = obs;
		return obs;
	}
	P.pll_time += err / 8.0;
	return P.pll_time + (double)(n - P.pll_block) * PERIOD_US;
}

static void audio_thread(void *arg)
{
	const u32 nb = (u32)P.cfg.numBlocks;
	volatile u64 *read_index = (volatile u64 *)(u64)P.cfg.readIndex;
	float *base = (float *)(u64)P.cfg.audioDataStart;
	const u32 cur0 = (u32)(*read_index % nb);   /* absolute block 0 */
	u32 last = cur0;
	int64_t seen = 0;                    /* the absolute number of the block being read */
	int64_t next = 1;                    /* the next block to fill */
	int64_t last_wake = mp_time_us();

	(void)arg;
	{
		/* the blocks after the one the port reads now, before its first event */
		const double t0 = block_start(0, cur0, last_wake);

		while (next <= LEAD) {
			P.fill(base + (size_t)((cur0 + (u64)next) % nb) * BLOCK_FLOATS, BLOCK,
			       (int64_t)(t0 + (double)next * PERIOD_US) + OUT_LATENCY_US, P.user);
			P.st.blocks++;
			next++;
		}
	}
	while (!P.quit) {
		sys_event_t ev;
		const s32 r = sysEventQueueReceive(P.queue, &ev, EVENT_WAIT_US);
		const int64_t now = mp_time_us();

		mp_ps3_audio_beat = now;
		u32 cur, moved;
		double t_cur;

		if (r != 0 && (u32)r != LV2_ETIMEDOUT) {
			sysUsleep(1000);             /* (a broken queue: do not spin) */
			continue;
		}
		cur = (u32)(*read_index % nb);
		moved = (cur + nb - last) % nb;
		/* blocks played since the last look: silence in them, in case the port comes round before the filler */
		for (; last != cur; last = (last + 1) % nb)
			memset(base + (size_t)last * BLOCK_FLOATS, 0, BLOCK_FLOATS * sizeof(float));
		if (now - last_wake > (int64_t)((nb - 1) * PERIOD_US)) {
			/* held up for (almost) a round of the port: the count may have lost rounds - start again */
			P.st.underruns++;
			P.pll_on = 0;
			seen += moved;
			next = seen + 1;
		} else
			seen += moved;
		last_wake = now;
		if (moved == 0 && r != 0)
			continue;                    /* (a time-out with the port standing) */
		P.blocks_seen = seen;
		t_cur = block_start(seen, cur, now);
		if (now - (int64_t)t_cur > P.st.late_us_max)
			P.st.late_us_max = now - (int64_t)t_cur;
		if (next <= seen) {              /* the port reached a block that was not filled in time */
			P.st.underruns++;
			next = seen + 1;
		}
		while (next <= seen + LEAD) {
			P.fill(base + (size_t)((cur0 + (u64)next) % nb) * BLOCK_FLOATS, BLOCK,
			       (int64_t)(t_cur + (double)(next - seen) * PERIOD_US) + OUT_LATENCY_US, P.user);
			P.st.blocks++;
			next++;
		}
	}
	sysThreadExit(0);
}

static void release(void)
{
	u64 rv;

	if (P.have & HAVE_THREAD) {
		P.quit = 1;
		sysThreadJoin(P.thread, &rv);
	}
	if (P.have & HAVE_START)
		audioPortStop(P.port);
	if (P.have & HAVE_NOTIFY)
		audioRemoveNotifyEventQueue(P.key);
	if (P.have & HAVE_PORT)
		audioPortClose(P.port);
	if (P.have & HAVE_QUEUE)
		sysEventQueueDestroy(P.queue, 0);
	if (P.have & HAVE_LIB)
		audioQuit();
	if (P.have & HAVE_MODULE)
		sysModuleUnload(SYSMODULE_AUDIO);
	P.have = 0;
}

static int fail(const char *what, s32 ret)
{
	mp_log("audio: %s failed (0x%08x): no sound", what, (unsigned)ret);
	release();
	return -1;
}

int mp_audio_device_open(mp_audio_fill_fn fill, void *user)
{
	audioPortParam param;
	s32 ret;
	int i;

	if (P.have || !fill)
		return -1;
	memset(&P, 0, sizeof(P));
	P.fill = fill;
	P.user = user;
	P.st.lead_blocks = LEAD;
	P.st.block_frames = BLOCK;
	if (sysModuleIsLoaded(SYSMODULE_AUDIO) != SYSMODULE_LOADED) {
		if (sysModuleLoad(SYSMODULE_AUDIO) == 0)
			P.have |= HAVE_MODULE;
		else
			mp_log("audio: the audio module did not load; trying anyway");
	}
	if ((ret = audioInit()) != 0)
		return fail("audioInit", ret);
	P.have |= HAVE_LIB;
	memset(&param, 0, sizeof(param));
	param.numChannels = AUDIO_PORT_2CH;
	param.numBlocks = AUDIO_BLOCK_8;
	param.attrib = AUDIO_PORT_INITLEVEL;
	param.level = 1.0f;
	if ((ret = audioPortOpen(&param, &P.port)) != 0)
		return fail("audioPortOpen", ret);
	P.have |= HAVE_PORT;
	if ((ret = audioGetPortConfig(P.port, &P.cfg)) != 0)
		return fail("audioGetPortConfig", ret);
	if (P.cfg.channelCount != 2 || P.cfg.numBlocks < LEAD + 2 || !P.cfg.readIndex || !P.cfg.audioDataStart)
		return fail("the port's configuration", 0);
	/* silence first: the port would play what the memory held */
	memset((void *)(u64)P.cfg.audioDataStart, 0, (size_t)P.cfg.numBlocks * BLOCK_FLOATS * sizeof(float));
	if ((ret = audioCreateNotifyEventQueue(&P.queue, &P.key)) != 0)
		return fail("audioCreateNotifyEventQueue", ret);
	P.have |= HAVE_QUEUE;
	if ((ret = audioSetNotifyEventQueue(P.key)) != 0)
		return fail("audioSetNotifyEventQueue", ret);
	P.have |= HAVE_NOTIFY;
	sysEventQueueDrain(P.queue);
	/* the two clocks' offset: the smallest of a few back-to-back readings */
	for (i = 0; i < 5; i++) {
		const int64_t a = mp_time_us(), s = sysGetSystemTime(), b = mp_time_us(), off = (a + b) / 2 - s;

		if (i == 0 || (b - a < 50 && off < P.clock_offset + 1000 && off > P.clock_offset - 1000))
			P.clock_offset = off;
	}
	if ((ret = audioPortStart(P.port)) != 0)
		return fail("audioPortStart", ret);
	P.have |= HAVE_START;
	if ((ret = sysThreadCreate(&P.thread, audio_thread, NULL, THREAD_PRIO, THREAD_STACK, THREAD_JOINABLE,
	                           (char *)"mp_audio")) != 0)
		return fail("sysThreadCreate", ret);
	P.have |= HAVE_THREAD;
	mp_log("audio: port %u, %u blocks of %d frames, %d filled ahead (%.1f ms)", (unsigned)P.port,
	       (unsigned)P.cfg.numBlocks, BLOCK, LEAD, LEAD * PERIOD_US / 1000.0);
	return 0;
}

void mp_audio_device_close(void)
{
	if (P.have)
		release();
}

int mp_audio_device_latency_us(void)
{
	return (int)(LEAD * PERIOD_US) + OUT_LATENCY_US;
}

void mp_audio_device_stats(mp_audio_dev_stats *st)
{
	if (st)
		*st = P.st;
}
