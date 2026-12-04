/* main.c - TEE Media Player PS3: the sound part's test program on the PS3 / in RPCS3 (tests/audio/rpcs3_audio.sh).
   10 s through the real audio port (src/plat/ps3/audio_out.c) and the mixer: a 44.1 kHz stream (440 Hz left, 660 Hz
   right, resampled to 48 kHz on the PPU) written by a thread of its own, the UI sounds one every 1.2 s on top. Every
   50 ms it notes mp_time_us and the stream's clock, every second a line with the device's counters; at the end the
   clock's rate (a least-squares line through the notes), the blocks filled and the underruns. Then it decodes the
   embedded test packets (embed.h: Opus and AAC, as in ../ppu_set.h) on the PPU - big-endian - and writes their PCM
   to /dev_hdd0/tmp/teempaudio/<name>.f32 for the Mac to compare.
   Leaf 2.5: an MP3, a FLAC and an Ogg Vorbis file (../ppu_play.h, copied to /dev_hdd0/teempaudio_in) read with
   the demuxer and decoded by mp_adec on the PPU, written into the stream (the audio port) as the player's sound thread
   does - about 300 ms queued ahead, the decode in real time -, each its own stream: per file a PLAY line with the
   decode time a second of sound (the PPU's, as RPCS3 runs it), the device's underruns and the stream's starved blocks
   while it played, and the decoded PCM in <name>.f32. The log: the TTY and /dev_hdd0/tmp/teempaudio/audio.log; it
   ends by itself with "AUDIO RUN END: OK". */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/process.h>
#include "../../../src/audio/audio_int.h"
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wcomment"
#include "../../../src/core/mp_assets.h"
#pragma GCC diagnostic pop
#include "../../../src/core/mp_plat.h"
#include "../../../src/core/mp_demux.h"
#include "../test_sounds.h"
#include "../ppu_play.h"
#include "embed.h"
#include "plat_ps3_stub.h"

SYS_PROCESS_PARAM(1001, 0x100000);

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif
#define DIR      "/dev_hdd0/tmp/teempaudio"
#define RUN_US   10000000
#define RATE_IN  44100
#define CHUNK    2048
#define NPTS     400

static volatile int writer_quit;
static mp_astream *g_s;

/* keeps about 300 ms of the tone queued; its time stamps follow the frames written */
static void writer(void *arg)
{
	static float buf[2 * CHUNK];
	int64_t n0 = 0;
	int k;

	(void)arg;
	while (!writer_quit) {
		if (mp_astream_queued_us(g_s) < 300000 && mp_astream_room(g_s) >= CHUNK) {
			for (k = 0; k < CHUNK; k++) {
				const double t = (double)(n0 + k) / RATE_IN;

				buf[2 * k] = (float)(0.25 * sin(2 * M_PI * 440.0 * t));
				buf[2 * k + 1] = (float)(0.25 * sin(2 * M_PI * 660.0 * t));
			}
			n0 += mp_astream_write(g_s, buf, CHUNK, n0 * 1000000 / RATE_IN);
		} else
			mp_sleep_us(5000);
	}
}

static void decode_embedded(void)
{
	static float out[MP_ADEC_MAX_FRAMES * 2];
	int s, k;

	for (s = 0; s < emb_nstreams; s++) {
		const emb_stream *e = &emb_streams[s];
		mp_adec *d = mp_adec_open(e->codec, e->adts ? NULL : e->extra, e->adts ? 0 : e->extra_len, e->rate,
		                          e->channels);
		const unsigned char *p = e->data;
		long frames = 0;
		int bad = 0, skipped_first = -1;
		char path[128];
		FILE *f;
		int64_t t0, t1;

		if (!d) {
			mp_log("DECODE name=%s FAILED (not opened)", e->name);
			continue;
		}
		snprintf(path, sizeof(path), DIR "/%s.f32", e->name);
		f = fopen(path, "wb");
		t0 = mp_time_us();
		for (k = 0; k < e->n; k++) {
			const int n = mp_adec_decode(d, p, e->lens[k], out, MP_ADEC_MAX_FRAMES);

			if (k == 0)
				skipped_first = mp_adec_skipped(d);
			p += e->lens[k];
			if (n < 0) {
				bad++;
				continue;
			}
			if (f && n > 0)
				fwrite(out, sizeof(float), (size_t)n * mp_adec_channels(d), f);   /* (the PPU's byte order) */
			frames += n;
		}
		t1 = mp_time_us();
		if (f)
			fclose(f);
		mp_log("DECODE name=%s packets=%d frames=%ld rate=%d ch=%d skipped=%d bad=%d us=%lld", e->name, e->n, frames,
		       mp_adec_rate(d), mp_adec_channels(d), skipped_first, bad, (long long)(t1 - t0));
		mp_adec_close(d);
	}
}

/* the files of ppu_play.h through the demuxer and mp_adec into the port, one after the other (see the top) */
static void play_files(void)
{
	static float pcm[MP_ADEC_MAX_FRAMES * 2];
	int s;

	for (s = 0; s < PPU_PLAY_N; s++) {
		char path[160], err[160];
		mp_demux *dm;
		mp_adec *d = NULL;
		mp_astream *as = NULL;
		mp_audio_dev_stats d0, d1;
		mp_astream_stats st;
		mp_packet p;
		float *all = NULL;
		long cap = 0, frames = 0, starved = -1;
		int64_t t, dec_us = 0, dmx_us = 0, pts = 0, wait_t0;
		int a, rate = 0, ch = 0, packets = 0, bad = 0, pend = 0, off = 0, eof = 0;
		FILE *f;

		snprintf(path, sizeof(path), "/dev_hdd0/teempaudio_in/%s", ppu_play[s].file);
		t = mp_time_us();
		dm = mp_demux_open(path, err, sizeof(err));
		dmx_us += mp_time_us() - t;
		a = dm ? mp_demux_best(dm, MP_TRACK_AUDIO) : -1;
		if (a >= 0) {
			const mp_track *tr = mp_demux_track(dm, a);

			for (int i = 0; i < mp_demux_ntracks(dm); i++)
				mp_demux_enable(dm, i, i == a);
			d = mp_adec_open(tr->codec, tr->extradata, tr->extradata_len, tr->sample_rate, tr->channels);
		}
		if (d) {
			rate = mp_adec_rate(d);
			ch = mp_adec_channels(d);
			as = mp_astream_open(rate, ch);
		}
		if (!as) {
			mp_log("PLAY name=%s FAILED (%s)", ppu_play[s].name, !dm ? err : a < 0 ? "no sound track" :
			       !d ? "mp_adec_open refused it" : "no stream");
			mp_adec_close(d);
			mp_demux_close(dm);
			continue;
		}
		mp_audio_device_stats(&d0);
		for (;;) {
			/* the frames decoded last into the stream while there is room and less than 300 ms queued */
			if (pend > 0) {
				int taken;

				if (mp_astream_queued_us(as) >= 300000 || mp_astream_room(as) <= 0) {
					mp_sleep_us(2000);
					continue;
				}
				taken = mp_astream_write(as, pcm + (size_t)off * (size_t)ch, pend, pts);
				pts += (int64_t)taken * 1000000 / rate;
				off += taken;
				pend -= taken;
				continue;
			}
			if (eof)
				break;
			t = mp_time_us();
			if (mp_demux_read(dm, &p) != 1) {
				dmx_us += mp_time_us() - t;
				eof = 1;
				continue;
			}
			dmx_us += mp_time_us() - t;
			if (p.track != a)
				continue;
			packets++;
			t = mp_time_us();
			pend = mp_adec_decode(d, p.data, p.size, pcm, MP_ADEC_MAX_FRAMES);
			dec_us += mp_time_us() - t;
			off = 0;
			if (pend < 0) {
				bad++;
				pend = 0;
				continue;
			}
			if (frames + pend > cap) {
				float *na;

				cap = cap ? cap * 2 : 1 << 20;
				while (frames + pend > cap)
					cap *= 2;
				na = realloc(all, (size_t)cap * (size_t)ch * sizeof(float));
				if (!na) {
					bad++;
					pend = 0;
					continue;
				}
				all = na;
			}
			memcpy(all + (size_t)frames * (size_t)ch, pcm, (size_t)pend * (size_t)ch * sizeof(float));
			frames += pend;
		}
		/* the blocks the stream could not fill while there was sound to come (its end not counted), then the rest
		   played out */
		mp_astream_stats_get(as, &st);
		starved = (long)st.starved_blocks;
		wait_t0 = mp_time_us();
		while (mp_astream_queued_us(as) > 0 && mp_time_us() - wait_t0 < 2000000)
			mp_sleep_us(10000);
		mp_audio_device_stats(&d1);
		mp_astream_close(as);
		mp_adec_close(d);
		mp_demux_close(dm);
		snprintf(path, sizeof(path), DIR "/%s.f32", ppu_play[s].name);
		f = fopen(path, "wb");
		if (f) {
			fwrite(all, sizeof(float), (size_t)frames * (size_t)ch, f);   /* (the PPU's byte order) */
			fclose(f);
		}
		free(all);
		mp_log("PLAY name=%s file=%s rate=%d ch=%d packets=%d frames=%ld sound_ms=%ld decode_us=%lld demux_us=%lld "
		       "decode_us_per_s=%lld underruns=%lld starved=%ld bad=%d", ppu_play[s].name, ppu_play[s].file, rate, ch,
		       packets, frames, rate ? (long)(frames * 1000 / rate) : 0, (long long)dec_us, (long long)dmx_us,
		       frames > 0 ? (long long)(dec_us * rate / frames) : -1LL, (long long)(d1.underruns - d0.underruns), starved,
		       bad);
	}
}

int main(void)
{
	static int64_t tn[NPTS], tc[NPTS];
	mp_audio_dev_stats ds;
	mp_mixer_stats ms;
	mp_astream_stats as;
	mp_thread *w;
	int64_t t0, now, next_sound, next_log;
	int np = 0, snd = 0, i, m = 0;
	double sx = 0, sy = 0, sxx = 0, sxy = 0, slope = 0, icpt = 0, maxdev = 0;

	stub_log_open(DIR, DIR "/audio.log");
	mp_log("AUDIO START: the sound part's test program (mixer, stream at %d Hz, UI sounds, port, PPU decoders)",
	       RATE_IN);
	test_sounds_make();
	if (mp_audio_init() != 0) {
		mp_log("AUDIO RESULT FAILED: mp_audio_init");
		mp_log("AUDIO RUN END: FAILED");
		stub_log_close();
		return 1;
	}
	mp_log("AUDIO device latency %d us", mp_audio_device_latency_us());
	g_s = mp_astream_open(RATE_IN, 2);
	w = g_s ? mp_thread_start(writer, NULL, MP_PRIO_READER, 64 * 1024, "awriter") : NULL;
	if (!w) {
		mp_log("AUDIO RESULT FAILED: no stream or writer");
		mp_audio_shutdown();
		mp_log("AUDIO RUN END: FAILED");
		stub_log_close();
		return 1;
	}
	t0 = mp_time_us();
	next_sound = t0 + 500000;
	next_log = t0 + 1000000;
	for (now = t0; now - t0 < RUN_US; ) {
		int64_t c;

		mp_sleep_us(50000);
		now = mp_time_us();
		c = mp_astream_clock_us(g_s, now);
		if (np < NPTS) {
			tn[np] = now;
			tc[np] = c;
			np++;
		}
		if (now >= next_sound) {
			mp_sound_play(snd++ % MP_SND_COUNT);
			next_sound += 1200000;
		}
		if (now >= next_log) {
			mp_audio_device_stats(&ds);
			mp_log("AUDIO t=%.1f blocks=%lld underruns=%lld clock=%lld queued=%lld late_max=%lld fallbacks=%lld",
			       (now - t0) / 1e6, (long long)ds.blocks, (long long)ds.underruns, (long long)c,
			       (long long)mp_astream_queued_us(g_s), (long long)ds.late_us_max, (long long)ds.timestamp_fallbacks);
			next_log += 1000000;
		}
	}
	writer_quit = 1;
	mp_thread_join(w);
	/* the clock's rate: a line through (now, clock) where the clock runs (from 1 s on: past the start) */
	for (i = 0; i < np; i++)
		if (tc[i] >= 0 && tn[i] - t0 >= 1000000) {
			const double x = (tn[i] - t0) / 1e6, y = tc[i] / 1e6;

			sx += x;
			sy += y;
			sxx += x * x;
			sxy += x * y;
			m++;
		}
	if (m > 10) {
		slope = (m * sxy - sx * sy) / (m * sxx - sx * sx);
		icpt = (sy - slope * sx) / m;
		for (i = 0; i < np; i++)
			if (tc[i] >= 0 && tn[i] - t0 >= 1000000) {
				const double d = fabs(tc[i] / 1e6 - (icpt + slope * (tn[i] - t0) / 1e6)) * 1e6;
				if (d > maxdev)
					maxdev = d;
			}
	}
	mp_audio_device_stats(&ds);
	mp_mixer_stats_get(&ms);
	mp_astream_stats_get(g_s, &as);
	mp_log("AUDIO RESULT blocks=%lld underruns=%lld slope=%.6f maxdev_us=%.0f points=%d late_max_us=%lld "
	       "ts_fallbacks=%lld sounds=%lld lost=%lld limited=%lld starved=%lld frames_out=%lld frames_in=%lld",
	       (long long)ds.blocks, (long long)ds.underruns, slope, maxdev, m, (long long)ds.late_us_max,
	       (long long)ds.timestamp_fallbacks, (long long)ms.sounds_started, (long long)ms.commands_lost,
	       (long long)ms.limited_blocks, (long long)as.starved_blocks, (long long)as.frames_out, (long long)as.frames_in);
	mp_astream_close(g_s);
	play_files();
	mp_audio_shutdown();
	decode_embedded();
	mp_log("AUDIO RUN END: OK");
	stub_log_close();
	return 0;
}
