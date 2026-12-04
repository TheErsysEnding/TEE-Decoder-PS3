/* mixer.c - TEE Media Player PS3: the mixer (mp_audio.h). The device's thread calls mp_mixer_fill_ for every block:
   the stream's frames (astream.c) plus up to eight UI sounds (mp_assets.h), each part with its volume, then a soft
   limiter, into the device's 48 kHz stereo float.

   The audio thread never waits for another thread's work and never allocates: sounds are started through a ring of
   commands (producers serialised by a lock of their own; the audio thread reads it lock-free), the volumes are single
   floats, and the one lock it shares - the current stream - is held by others only to attach or detach a stream.

   Volumes change over one block (a linear ramp: no zipper noise). A sound started while eight play takes the voice of
   the oldest, which fades out over that block. The limiter is stereo-linked and works on the block it is given (its
   look-ahead is the block itself, no added delay): a block whose peak stays at or below CEILING passes untouched
   (so one UI sound at volume 1 is bit-exact - their peaks are at most -1 dBFS); above it, a gain curve that falls
   at most 1 / 48 per frame towards each peak (about 1 ms before it, within the block) and recovers with a 60 ms time
   constant keeps every sample at or below CEILING; a last guard holds -1 .. 1 (NaN and infinities become 0). */
#include <math.h>
#include <string.h>
#include "audio_int.h"
/* (mp_assets.h has a slash-star inside its first comment: -Wcomment, an error with -Werror - reported to the driver) */
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wcomment"
#include "../core/mp_assets.h"
#pragma GCC diagnostic pop
#include "../core/mp_plat.h"

#define NVOICE    8
#define NCMD      64                    /* a power of two */
#define CEILING   0.97f                 /* -0.26 dBFS */
#define ATTACK    (1.0f / 48.0f)        /* the largest gain step a frame towards a peak */

typedef struct {
	const int16_t *pcm;                 /* NULL: free */
	int frames, pos;
	uint32_t serial;                    /* start order: the smallest is the oldest */
} voice;

static struct {
	int running;
	mp_mutex *cmd_lock;                 /* producers of commands */
	mp_mutex *stream_lock;              /* `stream` */
	uint32_t cmd_head;                  /* written by producers (cmd_lock), read by the audio thread */
	uint32_t cmd_tail;                  /* written by the audio thread */
	int cmd[NCMD];
	/* the audio thread's */
	voice v[NVOICE], fading[NVOICE];
	uint32_t serial;
	float ui_cur, st_cur;
	float lim_atten;                    /* the limiter's attenuation: 1 - its gain */
	float release;                      /* the attenuation's decay a frame: exp(-1 / (0.06 s x 48 kHz)) */
	float acc[2 * MP_MIX_BLOCK];
	float gcurve[MP_MIX_BLOCK];
	mp_astream *stream;
	mp_mixer_stats st;
} G;

/* the volumes asked for (any thread, any time - also before mp_audio_init, which does not reset them) */
static float ui_vol = 1.0f, st_vol = 1.0f;

static float load_f(const float *p)
{
	float v;

	__atomic_load(p, &v, __ATOMIC_RELAXED);
	return v;
}

static void store_f(float *p, float v)
{
	__atomic_store(p, &v, __ATOMIC_RELAXED);
}

/* ---- the UI's side ---------------------------------------------------------------------------------------------- */

void mp_sound_play(int id)
{
	uint32_t head, tail;

	if (!G.running || id < 0 || id >= MP_SND_COUNT || !mp_sounds[id].pcm || mp_sounds[id].frames <= 0)
		return;
	mp_mutex_lock(G.cmd_lock);
	head = G.cmd_head;
	tail = __atomic_load_n(&G.cmd_tail, __ATOMIC_ACQUIRE);
	if (head - tail < NCMD) {
		G.cmd[head % NCMD] = id;
		__atomic_store_n(&G.cmd_head, head + 1, __ATOMIC_RELEASE);
	} else
		__atomic_add_fetch(&G.st.commands_lost, 1, __ATOMIC_RELAXED);
	mp_mutex_unlock(G.cmd_lock);
}

static float clamp01(float v)
{
	return v != v ? 0.0f : v < 0.0f ? 0.0f : v > 1.0f ? 1.0f : v;
}

void mp_sound_volume(float v)
{
	store_f(&ui_vol, clamp01(v));
}

void mp_stream_volume(float v)
{
	store_f(&st_vol, clamp01(v));
}

/* ---- streams ---------------------------------------------------------------------------------------------------- */

int mp_mixer_running_(void)
{
	return G.running;
}

int mp_mixer_attach_(mp_astream *s)
{
	int r = -1;

	if (!G.running)
		return -1;
	mp_mutex_lock(G.stream_lock);
	if (!G.stream) {
		G.stream = s;
		r = 0;
	}
	mp_mutex_unlock(G.stream_lock);
	return r;
}

void mp_mixer_detach_(mp_astream *s)
{
	if (!G.stream_lock)
		return;
	mp_mutex_lock(G.stream_lock);
	if (G.stream == s)
		G.stream = NULL;
	mp_mutex_unlock(G.stream_lock);
}

/* ---- the audio thread ------------------------------------------------------------------------------------------- */

static void start_sound(int id)
{
	const mp_sound_data *d = &mp_sounds[id];
	int i, pick = -1;

	for (i = 0; i < NVOICE; i++)
		if (!G.v[i].pcm) {
			pick = i;
			break;
		}
	if (pick < 0) {                     /* eight play: the oldest makes room and fades out over this block */
		pick = 0;
		for (i = 1; i < NVOICE; i++)
			if ((int32_t)(G.v[i].serial - G.v[pick].serial) < 0)
				pick = i;
		for (i = 0; i < NVOICE; i++)
			if (!G.fading[i].pcm) {
				G.fading[i] = G.v[pick];
				break;
			}
		G.st.sounds_stolen++;
	}
	G.v[pick].pcm = d->pcm;
	G.v[pick].frames = d->frames;
	G.v[pick].pos = 0;
	G.v[pick].serial = G.serial++;
	G.st.sounds_started++;
}

static void take_commands(void)
{
	const uint32_t head = __atomic_load_n(&G.cmd_head, __ATOMIC_ACQUIRE);
	uint32_t tail = G.cmd_tail;

	while (tail != head) {
		start_sound(G.cmd[tail % NCMD]);
		tail++;
	}
	__atomic_store_n(&G.cmd_tail, tail, __ATOMIC_RELEASE);
}

/* one voice into acc: n frames, gain g0 -> g1 over the block of `frames`, fade: 0 none, -1 out over n */
static void mix_voice(voice *v, int frames, float g0, float g1, int fade)
{
	const int16_t *src = v->pcm + 2 * (size_t)v->pos;
	int n = v->frames - v->pos, i;

	if (n > frames)
		n = frames;
	if (!fade && g0 == g1) {
		const float k = g0 / 32768.0f;  /* (g0 = 1: exactly 2^-15, so the sum is exact) */

		for (i = 0; i < n; i++) {
			G.acc[2 * i] += (float)src[2 * i] * k;
			G.acc[2 * i + 1] += (float)src[2 * i + 1] * k;
		}
	} else {
		for (i = 0; i < n; i++) {
			float g = (g0 + (g1 - g0) * ((float)i / frames)) / 32768.0f;

			if (fade)
				g *= (float)(n - 1 - i) / n;
			G.acc[2 * i] += (float)src[2 * i] * g;
			G.acc[2 * i + 1] += (float)src[2 * i + 1] * g;
		}
	}
	v->pos += n;
	if (v->pos >= v->frames || fade)
		v->pcm = NULL;
}

static void limit(float *out, int n)
{
	float peak = 0.0f, d;
	int i;

	for (i = 0; i < n; i++) {
		float a = G.acc[2 * i], b = G.acc[2 * i + 1];

		if (!(a > -1e30f && a < 1e30f))  /* NaN, infinity: a decoder gone wrong must not reach the speaker */
			G.acc[2 * i] = a = 0.0f;
		if (!(b > -1e30f && b < 1e30f))
			G.acc[2 * i + 1] = b = 0.0f;
		a = fabsf(a);
		b = fabsf(b);
		if (b > a)
			a = b;
		G.gcurve[i] = a;
		if (a > peak)
			peak = a;
	}
	if (G.lim_atten == 0.0f && peak <= CEILING) {
		memcpy(out, G.acc, (size_t)n * 2 * sizeof(float));
		return;
	}
	/* the gain each frame needs, then backwards: fall towards each peak at most ATTACK a frame */
	for (i = 0; i < n; i++)
		G.gcurve[i] = G.gcurve[i] > CEILING ? CEILING / G.gcurve[i] : 1.0f;
	for (i = n - 2; i >= 0; i--)
		if (G.gcurve[i] > G.gcurve[i + 1] + ATTACK)
			G.gcurve[i] = G.gcurve[i + 1] + ATTACK;
	/* forwards: recover slowly, never above what a frame needs. The state is the attenuation d = 1 - gain, which
	   decays by a factor a frame (as 1 - g it would stall in float: the step falls below half an ulp near 1) and
	   is 0 again - gain exactly 1 - once below 1e-6 */
	d = G.lim_atten;
	for (i = 0; i < n; i++) {
		float x, y, g;

		d *= G.release;
		if (d < 1.0f - G.gcurve[i])
			d = 1.0f - G.gcurve[i];
		g = 1.0f - d;
		x = G.acc[2 * i] * g;
		y = G.acc[2 * i + 1] * g;
		out[2 * i] = x > 1.0f ? 1.0f : x < -1.0f ? -1.0f : x;
		out[2 * i + 1] = y > 1.0f ? 1.0f : y < -1.0f ? -1.0f : y;
	}
	if (d < 1e-6f)
		d = 0.0f;
	if (d > 0.0f || peak > CEILING)
		G.st.limited_blocks++;
	if (1.0f - d < G.st.min_gain)
		G.st.min_gain = 1.0f - d;
	G.lim_atten = d;
}

static void fill_block(float *out, int n, int64_t play_time_us)
{
	const float ui1 = load_f(&ui_vol), st1 = load_f(&st_vol);
	int i, active = 0;

	take_commands();
	memset(G.acc, 0, (size_t)n * 2 * sizeof(float));
	mp_mutex_lock(G.stream_lock);
	if (G.stream)
		mp_astream_mix_(G.stream, G.acc, n, play_time_us, G.st_cur, st1);
	mp_mutex_unlock(G.stream_lock);
	G.st_cur = st1;
	for (i = 0; i < NVOICE; i++) {
		if (G.fading[i].pcm)
			mix_voice(&G.fading[i], n, G.ui_cur, ui1, -1);
		if (G.v[i].pcm) {
			mix_voice(&G.v[i], n, G.ui_cur, ui1, 0);
			active += G.v[i].pcm != NULL;
		}
	}
	G.ui_cur = ui1;
	limit(out, n);
	G.st.blocks++;
	G.st.voices_active = active;
}

void mp_mixer_fill_(float *out, int frames, int64_t play_time_us, void *user)
{
	int64_t done = 0;

	(void)user;
	while (frames > 0) {
		const int n = frames < MP_MIX_BLOCK ? frames : MP_MIX_BLOCK;

		fill_block(out, n, play_time_us + done * 1000000 / MP_AUDIO_RATE);
		out += 2 * n;
		frames -= n;
		done += n;
	}
}

void mp_mixer_stats_get(mp_mixer_stats *st)
{
	if (!st)
		return;
	*st = G.st;
	st->commands_lost = __atomic_load_n(&G.st.commands_lost, __ATOMIC_RELAXED);
}

/* ---- init / shutdown -------------------------------------------------------------------------------------------- */

int mp_audio_init(void)
{
	if (G.running)
		return 0;
	memset(&G, 0, sizeof(G));
	G.cmd_lock = mp_mutex_new();
	G.stream_lock = mp_mutex_new();
	if (!G.cmd_lock || !G.stream_lock) {
		if (G.cmd_lock)
			mp_mutex_free(G.cmd_lock);
		if (G.stream_lock)
			mp_mutex_free(G.stream_lock);
		memset(&G, 0, sizeof(G));
		mp_log("audio: no memory for the mixer");
		return -1;
	}
	G.ui_cur = load_f(&ui_vol);
	G.st_cur = load_f(&st_vol);
	G.lim_atten = 0.0f;
	G.release = expf(-1.0f / (0.06f * MP_AUDIO_RATE));
	G.st.min_gain = 1.0f;
	if (mp_audio_device_open(mp_mixer_fill_, NULL) != 0) {
		mp_log("audio: the sound device did not open: the app runs without sound");
		mp_mutex_free(G.cmd_lock);
		mp_mutex_free(G.stream_lock);
		memset(&G, 0, sizeof(G));
		return -1;
	}
	G.running = 1;
	return 0;
}

void mp_audio_shutdown(void)
{
	if (!G.running)
		return;
	G.running = 0;                      /* (no new streams or sounds) */
	mp_audio_device_close();            /* the audio thread has ended after this */
	mp_mutex_free(G.cmd_lock);
	mp_mutex_free(G.stream_lock);
	memset(&G, 0, sizeof(G));
}
