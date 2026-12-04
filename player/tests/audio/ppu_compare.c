/* ppu_compare.c - the RPCS3 test program's decode on the PPU (big-endian, ppu-gcc) against the Mac's decode of the
   same packets (ppu_set.h): the same decoder code built by two compilers for two CPUs, so only floating-point
   rounding may differ (operation order, fused multiply-adds). Criteria, per stream: the same rate, channels, frames
   and skipped frames as the Mac (from the PPU's log line), and the samples within the 16-bit accuracy limits of MPEG
   audio conformance testing (RMS of the difference <= 2^-15 / sqrt(12) of full scale, every sample within 2^-14) - for
   Opus as well.
   Leaf 2.5 (ppu_play.h): the MP3, FLAC and Ogg Vorbis files the PPU read with the demuxer and played through mp_adec
   into the audio port - its PLAY line: no underrun of the device, no block the stream could not fill while sound was
   to come, no broken packet, the same frames, rate and channels as the Mac's decode of the same file (the demuxer
   and mp_adec here); the samples: FLAC equal (its integers to float: no rounding to differ), MP3 and Vorbis within the
   16-bit conformance limits; the decode time a second of sound shown (RPCS3's PPU, not the console's).
   Usage: ppu_compare <media folder> <the PPU's output folder> <the PPU's log>; last line "PPU DECODE OK" or
   "PPU DECODE FAILED". */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../../src/audio/audio_int.h"
#include "../../src/core/mp_demux.h"
#include "media.h"
#include "plat_stub.h"
#include "ppu_set.h"
#include "ppu_play.h"

#define CONF_RMS (1.0 / 32768.0 / 3.4641016151377544)
#define CONF_MAX (1.0 / 16384.0)

static int log_value_of(const char *log, const char *what, const char *name, const char *key, long *v)
{
	char want[64], *p, *line;

	snprintf(want, sizeof(want), "%s name=%s ", what, name);
	line = strstr(log, want);
	if (!line)
		return -1;
	p = strstr(line, key);
	if (!p || (strchr(line, '\n') && p > strchr(line, '\n')))
		return -1;
	*v = strtol(p + strlen(key), NULL, 10);
	return 0;
}

static int log_value(const char *log, const char *name, const char *key, long *v)
{
	return log_value_of(log, "DECODE", name, key, v);
}

/* the Mac's decode of a whole file through the demuxer and mp_adec (every packet of the sound track the player takes,
   every frame they give - as the PPU wrote them); NULL */
static float *mac_file(const char *path, long *frames, int *rate, int *ch, int *bad)
{
	static float buf[MP_ADEC_MAX_FRAMES * 2];
	char err[160];
	mp_demux *dm = mp_demux_open(path, err, sizeof(err));
	mp_adec *d = NULL;
	mp_packet p;
	float *all = NULL;
	long cap = 1 << 20;
	int a = dm ? mp_demux_best(dm, MP_TRACK_AUDIO) : -1;

	*frames = 0;
	*bad = 0;
	if (a >= 0) {
		const mp_track *t = mp_demux_track(dm, a);

		for (int i = 0; i < mp_demux_ntracks(dm); i++)
			mp_demux_enable(dm, i, i == a);
		d = mp_adec_open(t->codec, t->extradata, t->extradata_len, t->sample_rate, t->channels);
	}
	if (d) {
		*rate = mp_adec_rate(d);
		*ch = mp_adec_channels(d);
		all = malloc((size_t)cap * (size_t)*ch * sizeof(float));
		while (all && mp_demux_read(dm, &p) == 1) {
			int n;

			if (p.track != a)
				continue;
			n = mp_adec_decode(d, p.data, p.size, buf, MP_ADEC_MAX_FRAMES);
			if (n < 0) {
				(*bad)++;
				continue;
			}
			while (*frames + n > cap) {
				cap *= 2;
				all = realloc(all, (size_t)cap * (size_t)*ch * sizeof(float));
			}
			memcpy(all + (size_t)*frames * (size_t)*ch, buf, (size_t)n * (size_t)*ch * sizeof(float));
			*frames += n;
		}
		mp_adec_close(d);
	}
	mp_demux_close(dm);
	return all;
}

/* the RMS and largest difference of n big-endian floats (the PPU's) against the Mac's */
static void compare(const uint8_t *ppu, const float *mac, long n, double *rms, double *worst)
{
	double sum = 0;
	long i;

	*worst = 0;
	for (i = 0; i < n; i++) {
		const uint32_t v = (uint32_t)ppu[4 * i] << 24 | (uint32_t)ppu[4 * i + 1] << 16 |
		                   (uint32_t)ppu[4 * i + 2] << 8 | ppu[4 * i + 3];
		float x;
		double e;

		memcpy(&x, &v, 4);
		e = fabs((double)x - mac[i]);
		if (e != e)
			e = 1e9;
		sum += e * e;
		if (e > *worst)
			*worst = e;
	}
	*rms = n > 0 ? sqrt(sum / n) : 1e9;
}

int main(int argc, char **argv)
{
	static float buf[MP_ADEC_MAX_FRAMES * 2];
	char *log;
	long loglen;
	int s, fails = 0;

	if (argc != 4)
		return 2;
	stub_log_quiet = 1;
	log = (char *)file_load(argv[3], &loglen);
	if (!log) {
		printf("PPU DECODE FAILED: no log %s\n", argv[3]);
		return 1;
	}
	log[loglen] = 0;
	for (s = 0; s < PPU_SET_N; s++) {
		char path[1024];
		media m;
		mp_adec *d;
		float *mac;
		uint8_t *ppu;
		long ppulen, frames = 0, n_ppu, lf = -1, lr = -1, lc = -1, ls = -1;
		double worst, rms;
		int k, ch, skipped = 0, ok;

		snprintf(path, sizeof(path), "%s/%s", argv[1], ppu_set[s].file);
		if (media_load(path, &m) != 0) {
			printf("  FAIL %s: media not read\n", ppu_set[s].name);
			fails++;
			continue;
		}
		d = mp_adec_open(m.codec, m.adts ? NULL : m.extra, m.adts ? 0 : m.extra_len, m.rate, m.channels);
		ch = mp_adec_channels(d);
		mac = malloc((size_t)ppu_set[s].packets * MP_ADEC_MAX_FRAMES * 2 * sizeof(float));
		for (k = 0; k < ppu_set[s].packets; k++) {
			const int n = mp_adec_decode(d, m.pkt[k], m.len[k], buf, MP_ADEC_MAX_FRAMES);

			if (k == 0)
				skipped = mp_adec_skipped(d);
			if (n > 0) {
				memcpy(mac + frames * ch, buf, (size_t)n * ch * sizeof(float));
				frames += n;
			}
		}
		snprintf(path, sizeof(path), "%s/%s.f32", argv[2], ppu_set[s].name);
		ppu = file_load(path, &ppulen);
		n_ppu = ppu ? ppulen / 4 : -1;
		log_value(log, ppu_set[s].name, "frames=", &lf);
		log_value(log, ppu_set[s].name, "rate=", &lr);
		log_value(log, ppu_set[s].name, "ch=", &lc);
		log_value(log, ppu_set[s].name, "skipped=", &ls);
		rms = worst = 1e9;
		if (ppu && n_ppu == frames * ch) {
			compare(ppu, mac, n_ppu, &rms, &worst);
			/* (negative control, on the first stream: the same comparison on the PPU's data with one sample moved by
			    2^-13 must exceed the limits) */
			if (s == 0 && n_ppu > 100) {
				uint8_t *bad = malloc((size_t)ppulen);
				double r2, w2;
				float x;
				uint32_t v;

				memcpy(bad, ppu, (size_t)ppulen);
				v = (uint32_t)bad[400] << 24 | (uint32_t)bad[401] << 16 | (uint32_t)bad[402] << 8 | bad[403];
				memcpy(&x, &v, 4);
				x += 1.0f / 8192.0f;
				memcpy(&v, &x, 4);
				bad[400] = (uint8_t)(v >> 24);
				bad[401] = (uint8_t)(v >> 16);
				bad[402] = (uint8_t)(v >> 8);
				bad[403] = (uint8_t)v;
				compare(bad, mac, n_ppu, &r2, &w2);
				printf("  %s negative control: one of the PPU's samples moved by 2^-13: max %.2e (must exceed %.2e)\n",
				       w2 > CONF_MAX ? "ok  " : "FAIL", w2, CONF_MAX);
				fails += !(w2 > CONF_MAX);
				free(bad);
			}
		}
		ok = ppu && n_ppu == frames * ch && lf == frames && lr == mp_adec_rate(d) && lc == ch && ls == skipped &&
		     rms <= CONF_RMS && worst <= CONF_MAX;
		printf("  %s %-9s %d packets: PPU %ld frames %ld Hz %ld ch skipped %ld, Mac %ld frames %d Hz %d ch skipped %d; "
		       "difference RMS %.2e (limit %.2e), max %.2e (limit %.2e)\n", ok ? "ok  " : "FAIL", ppu_set[s].name,
		       ppu_set[s].packets, lf, lr, lc, ls, frames, mp_adec_rate(d), ch, skipped, rms, CONF_RMS, worst, CONF_MAX);
		fails += !ok;
		free(ppu);
		free(mac);
		mp_adec_close(d);
		media_free(&m);
	}
	/* leaf 2.5: the files played through the port */
	for (s = 0; s < PPU_PLAY_N; s++) {
		char path[1024];
		long frames, lf = -1, lr = -1, lc = -1, lb = -1, lu = -1, lst = -1, lps = -1, n_ppu, ppulen;
		int rate = 0, ch = 0, bad = 0, ok;
		double rms = 1e9, worst = 1e9;
		float *mac;
		uint8_t *ppu;

		snprintf(path, sizeof(path), "%s/%s", argv[1], ppu_play[s].file);
		mac = mac_file(path, &frames, &rate, &ch, &bad);
		snprintf(path, sizeof(path), "%s/%s.f32", argv[2], ppu_play[s].name);
		ppu = file_load(path, &ppulen);
		n_ppu = ppu ? ppulen / 4 : -1;
		log_value_of(log, "PLAY", ppu_play[s].name, "frames=", &lf);
		log_value_of(log, "PLAY", ppu_play[s].name, "rate=", &lr);
		log_value_of(log, "PLAY", ppu_play[s].name, "ch=", &lc);
		log_value_of(log, "PLAY", ppu_play[s].name, "bad=", &lb);
		log_value_of(log, "PLAY", ppu_play[s].name, "underruns=", &lu);
		log_value_of(log, "PLAY", ppu_play[s].name, "starved=", &lst);
		log_value_of(log, "PLAY", ppu_play[s].name, "decode_us_per_s=", &lps);
		if (mac && ppu && n_ppu == frames * ch) {
			compare(ppu, mac, n_ppu, &rms, &worst);
			if (ppu_play[s].exact && n_ppu > 1000) {
				/* (negative control: one of the PPU's samples changed by a float step must fail the exact check) */
				uint8_t keep = ppu[4 * 999 + 3];
				double r2, w2;

				ppu[4 * 999 + 3] ^= 1;
				compare(ppu, mac, n_ppu, &r2, &w2);
				ppu[4 * 999 + 3] = keep;
				printf("  %s %s negative control: one sample a float step off: max %.2e (must not be 0)\n",
				       w2 > 0 ? "ok  " : "FAIL", ppu_play[s].name, w2);
				fails += !(w2 > 0);
			}
		}
		ok = mac && ppu && n_ppu == frames * ch && lf == frames && lr == rate && lc == ch && lb == 0 && bad == 0 &&
		     lu == 0 && lst == 0 && (ppu_play[s].exact ? worst == 0 : rms <= CONF_RMS && worst <= CONF_MAX);
		printf("  %s %-11s %s through the port: PPU %ld frames %ld Hz %ld ch, %ld broken, %ld underruns, %ld blocks "
		       "starved; Mac %ld frames %d Hz %d ch; difference RMS %.2e, max %.2e (%s); PPU decode %.1f ms a second of "
		       "sound (%.2f %% of a PPU thread, RPCS3)\n", ok ? "ok  " : "FAIL", ppu_play[s].name, ppu_play[s].file, lf,
		       lr, lc, lb, lu, lst, frames, rate, ch, rms, worst,
		       ppu_play[s].exact ? "must be 0" : "16-bit conformance limits", lps / 1000.0, lps / 10000.0);
		fails += !ok;
		free(ppu);
		free(mac);
	}
	free(log);
	printf("%s\n", fails ? "PPU DECODE FAILED" : "PPU DECODE OK");
	return fails ? 1 : 0;
}
