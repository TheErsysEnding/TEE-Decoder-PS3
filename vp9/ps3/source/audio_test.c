/* The sound test - see audio_test.h. TEE's question (7 Nov 2026): can the PPU take over the sound with one or two
   threads, so that all 6 SPEs are free for the picture? TEE Vanced plays YouTube's AAC (itag 140) today with
   cellAdec, which takes one SPE.

   Each file (53 s of TEE-Karts intro v2) is decoded five ways, always on a thread of its own:
     quiet      1 PPU thread, nothing else running
     ppu busy   1 PPU thread while the PPU's other hardware thread computes without a break
     6 spe dma  1 PPU thread while all 6 SPEs stream memory as fast as they can (a picture decoder's worst case)
     both       ppu busy and 6 spe dma together
     2 threads  two decoders at once, one per PPU hardware thread
   Reported: decode time per second of audio (its share of one PPU thread) and the slowest frame. The decoded samples'
   energy is checked against ffmpeg's decode of the same file on the Mac (refs/<name>.aref). */
#include "audio_test.h"

#include <malloc.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <ppu-asm.h>
#include <ppu-types.h>
#include <sys/thread.h>

#include <neaacdec.h>
#include <opus.h>

#include "log.h"
#include "screen.h"
#include "tee_opus.h"

enum { CODEC_AAC, CODEC_OPUS, CODEC_TOPUS };   /* TOPUS (3.73): Opus through the building block tee_opus */
enum { V_QUIET, V_PPU_BUSY, V_SPE_DMA, V_BOTH, V_TWO, VARIANTS };
static const char *const variant_name[VARIANTS] = { "quiet", "ppu busy", "6 spe dma", "both", "2 threads" };

typedef struct {
	int codec;
	const uint8_t *data;
	size_t size;
	/* results */
	double ms_total, ms_max, sumsq, audio_s;
	uint64_t samples;                       /* per channel, after Opus's pre-skip */
	int frames, error;
	uint32_t stack_used;                    /* (CODEC_TOPUS) the deepest the thread's stack went, in bytes */
	volatile int done;
} dec_job;

static double tb_mhz;

/* ---- the decoders ------------------------------------------------------------------------------------- */

static void decode_aac(dec_job *j)
{
	NeAACDecHandle h = NeAACDecOpen();
	NeAACDecConfigurationPtr cfg;
	unsigned long rate = 0;
	unsigned char ch = 0;
	long skip;
	size_t pos;

	if (!h) {
		j->error = 1;
		return;
	}
	cfg = NeAACDecGetCurrentConfiguration(h);
	cfg->outputFormat = FAAD_FMT_FLOAT;
	cfg->defObjectType = LC;
	NeAACDecSetConfiguration(h, cfg);
	skip = NeAACDecInit(h, (unsigned char *)j->data, (unsigned long)j->size, &rate, &ch);
	if (skip < 0 || !rate || !ch) {
		j->error = 2;
		NeAACDecClose(h);
		return;
	}
	for (pos = (size_t)skip; pos < j->size;) {
		NeAACDecFrameInfo fi;
		const uint64_t t0 = __gettime();
		const float *pcm = NeAACDecDecode(h, &fi, (unsigned char *)j->data + pos, (unsigned long)(j->size - pos));
		const double ms = (double)(__gettime() - t0) / tb_mhz / 1000.0;

		if (fi.error || !fi.bytesconsumed) {
			if (pos + 7 < j->size)              /* a broken frame before the end */
				j->error = 3;
			break;
		}
		pos += fi.bytesconsumed;
		j->ms_total += ms;
		if (ms > j->ms_max)
			j->ms_max = ms;
		j->frames++;
		if (pcm && fi.channels) {
			for (unsigned long i = 0; i < fi.samples; i++)
				j->sumsq += (double)pcm[i] * pcm[i];
			j->samples += fi.samples / fi.channels;
		}
	}
	j->audio_s = rate ? (double)j->samples / rate : 0;
	NeAACDecClose(h);
}

static uint32_t be32(const uint8_t *p)
{
	return (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3];
}

static void decode_opus(dec_job *j)
{
	const uint8_t *p = j->data, *end = j->data + j->size;
	uint32_t channels, preskip, count, skip_left;
	OpusDecoder *d;
	float *pcm;
	int err = 0;

	if (j->size < 16 || memcmp(p, "OPK1", 4)) {
		j->error = 1;
		return;
	}
	channels = be32(p + 4);
	preskip = be32(p + 8);
	count = be32(p + 12);
	p += 16;
	d = opus_decoder_create(48000, (int)channels, &err);
	pcm = malloc(5760 * 2 * sizeof(float));
	if (!d || err != OPUS_OK || !pcm || channels < 1 || channels > 2) {
		j->error = 2;
		free(pcm);
		if (d)
			opus_decoder_destroy(d);
		return;
	}
	skip_left = preskip;
	for (uint32_t k = 0; k < count && p + 4 <= end; k++) {
		const uint32_t len = be32(p);
		uint64_t t0;
		double ms;
		int n;

		p += 4;
		if (len > (uint32_t)(end - p)) {
			j->error = 3;
			break;
		}
		t0 = __gettime();
		n = opus_decode_float(d, p, (opus_int32)len, pcm, 5760, 0);
		ms = (double)(__gettime() - t0) / tb_mhz / 1000.0;
		p += len;
		if (n < 0) {
			j->error = 4;
			break;
		}
		j->ms_total += ms;
		if (ms > j->ms_max)
			j->ms_max = ms;
		j->frames++;
		{
			const uint32_t s0 = skip_left < (uint32_t)n ? skip_left : (uint32_t)n;

			for (uint32_t i = s0 * channels; i < (uint32_t)n * channels; i++)
				j->sumsq += (double)pcm[i] * pcm[i];
			j->samples += (uint32_t)n - s0;
			skip_left -= s0;
		}
	}
	j->audio_s = (double)j->samples / 48000.0;
	free(pcm);
	opus_decoder_destroy(d);
}

/* (3.73) the same Opus stream through the building block: an "OPK2" file - the stream's OpusHead as a WebM track's
   CodecPrivate holds it, then the packets (tools/ogg_to_opk.py --head). Besides the time: how much stack the calls take */
static void decode_topus(dec_job *j)
{
	const uint8_t *p = j->data, *end = j->data + j->size, *head;
	sys_ppu_thread_stack_t st = { NULL, 0 };
	uint8_t *lo = NULL, *hi = NULL;
	uint32_t head_len, count;
	char err[160];
	float *pcm;
	topus *d;

	if (j->size < 16 || memcmp(p, "OPK2", 4) || (head_len = be32(p + 4)) > j->size - 12) {
		j->error = 1;
		return;
	}
	head = p + 8;
	count = be32(head + head_len);
	p = head + head_len + 4;
	d = topus_open(head, head_len, err, sizeof(err));
	pcm = malloc(TOPUS_MAX_FRAMES * 2 * sizeof(float));
	if (!d || !pcm) {
		j->error = 2;
		free(pcm);
		topus_close(d);
		return;
	}
	/* the stack below this function painted, to see how deep the decoder goes */
	if (sysThreadGetStackInformation(&st) == 0 && st.addr && st.size > 8192) {
		lo = (uint8_t *)st.addr + 1024;
		hi = (uint8_t *)__builtin_frame_address(0) - 2048;
		if (hi > lo)
			memset(lo, 0xA5, (size_t)(hi - lo));
		else
			lo = hi = NULL;
	}
	for (uint32_t k = 0; k < count && p + 4 <= end; k++) {
		const uint32_t len = be32(p);
		uint64_t t0;
		double ms;
		int n;

		p += 4;
		if (len > (uint32_t)(end - p)) {
			j->error = 3;
			break;
		}
		t0 = __gettime();
		n = topus_decode(d, p, len, pcm);
		ms = (double)(__gettime() - t0) / tb_mhz / 1000.0;
		p += len;
		if (n < 0) {
			j->error = 4;
			break;
		}
		j->ms_total += ms;
		if (ms > j->ms_max)
			j->ms_max = ms;
		j->frames++;
		for (int i = 0; i < 2 * n; i++)
			j->sumsq += (double)pcm[i] * pcm[i];
		j->samples += (uint32_t)n;
	}
	if (lo) {
		const uint8_t *q = lo;

		while (q < hi && *q == 0xA5)
			q++;
		j->stack_used = (uint32_t)((uint8_t *)st.addr + st.size - q);
	}
	j->audio_s = (double)j->samples / 48000.0;
	free(pcm);
	topus_close(d);
}

static void dec_thread(void *arg)
{
	dec_job *j = arg;

	if (j->codec == CODEC_AAC)
		decode_aac(j);
	else if (j->codec == CODEC_TOPUS)
		decode_topus(j);
	else
		decode_opus(j);
	j->done = 1;
	sysThreadExit(0);
}

/* ---- the load on the PPU's other hardware thread ------------------------------------------------------- */

static volatile int spin_stop;
static volatile uint64_t spin_sink;

static void spin_thread(void *arg)
{
	uint32_t *mem = malloc(256 * 1024);
	uint64_t h = 0x9E3779B97F4A7C15ull;
	double x = 1.0;

	(void)arg;
	if (mem)
		memset(mem, 0x5A, 256 * 1024);
	while (!spin_stop) {
		for (int i = 0; i < 4096; i++) {   /* integer, float and memory work, as a demuxer or a UI would do */
			h = (h ^ (mem ? mem[(h >> 7) & 65535] : (uint32_t)i)) * 0x100000001B3ull;
			x = x * 1.0000001 + 0.25;
			if (mem)
				mem[i & 65535] += (uint32_t)h;
		}
	}
	spin_sink = h + (uint64_t)x;
	free(mem);
	sysThreadExit(0);
}

/* ---- the variants -------------------------------------------------------------------------------------- */

static int run_decoders(int codec, const uint8_t *data, size_t size, int n, dec_job *jobs)
{
	sys_ppu_thread_t th[2];
	u64 ret;

	for (int k = 0; k < n; k++) {
		memset(&jobs[k], 0, sizeof(jobs[k]));
		jobs[k].codec = codec;
		jobs[k].data = data;
		jobs[k].size = size;
	}
	for (int k = 0; k < n; k++)
		if (sysThreadCreate(&th[k], dec_thread, &jobs[k], 1000, 0x40000, THREAD_JOINABLE, "teeaudio") != 0)
			return -1;
	for (int k = 0; k < n; k++)
		sysThreadJoin(th[k], &ret);
	return 0;
}

static uint8_t *read_all(const char *path, size_t *size)
{
	FILE *f = fopen(path, "rb");
	uint8_t *buf = NULL;
	long n;

	if (!f)
		return NULL;
	fseek(f, 0, SEEK_END);
	n = ftell(f);
	fseek(f, 0, SEEK_SET);
	if (n > 0 && (buf = malloc((size_t)n + 16)) != NULL && fread(buf, 1, (size_t)n, f) != (size_t)n) {
		free(buf);
		buf = NULL;
	}
	fclose(f);
	if (buf)
		*size = (size_t)n;
	return buf;
}

int audio_test(const char *dir, int first_line, const audio_spu_load *load, double timebase_mhz)
{
	static const struct {
		const char *file, *ref, *label;
		int codec;
	} files[3] = { { "karts_aac128.aac", "karts_aac128.aref", "AAC-LC 128k 44.1 kHz (itag 140)", CODEC_AAC },
	               { "karts_opus160.opk", "karts_opus160.aref", "Opus 160k 48 kHz (itag 251)", CODEC_OPUS },
	               { "karts_opus160.opk2", "karts_opus160_tee.aref", "Opus 160k through tee_opus", CODEC_TOPUS } };
	int line = first_line, tested = 0, bad = 0;

	tb_mhz = timebase_mhz;
	screen_line(line++, COL_HEAD, "%-34s %10s %10s %10s %10s %10s  %s", "sound on the PPU: ms per s of audio", variant_name[0],
	            variant_name[1], variant_name[2], variant_name[3], variant_name[4], "check");
	for (int fi = 0; fi < 3; fi++) {
		char path[160];
		size_t size = 0, rsize = 0;
		uint8_t *data, *ref;
		double ref_samples = 0, ref_sumsq = 0, per_s[VARIANTS] = { 0 }, max_ms[VARIANTS] = { 0 };
		int ok = 1;

		snprintf(path, sizeof(path), "%s/%s", dir, files[fi].file);
		data = read_all(path, &size);
		if (!data) {
			log_line("sound: %s not found", path);
			continue;
		}
		snprintf(path, sizeof(path), "%s/%s", dir, files[fi].ref);
		ref = read_all(path, &rsize);
		if (ref) {
			ref[rsize] = 0;                     /* read_all leaves 16 bytes of room */
			if (sscanf((char *)ref, "%lf %lf", &ref_samples, &ref_sumsq) != 2)
				ref_samples = 0;
			free(ref);
		}
		for (int v = 0; v < VARIANTS; v++) {
			dec_job jobs[2];
			sys_ppu_thread_t spin = 0;
			u64 ret;
			const int n = v == V_TWO ? 2 : 1;
			double ms = 0, mx = 0;

			screen_line(1, COL_TEXT, "Sound: %s, %s ...", files[fi].label, variant_name[v]);
			if (v == V_PPU_BUSY || v == V_BOTH) {
				spin_stop = 0;
				sysThreadCreate(&spin, spin_thread, NULL, 1000, 0x10000, THREAD_JOINABLE, "teespin");
			}
			if ((v == V_SPE_DMA || v == V_BOTH) && load && load->start)
				load->start();
			usleep(50000);                      /* the load is up */
			if (run_decoders(files[fi].codec, data, size, n, jobs) != 0) {
				log_line("sound: the decoder thread did not start");
				ok = 0;
			}
			if ((v == V_SPE_DMA || v == V_BOTH) && load && load->stop)
				load->stop();
			if (spin) {
				spin_stop = 1;
				sysThreadJoin(spin, &ret);
			}
			for (int k = 0; k < n; k++) {
				const dec_job *j = &jobs[k];
				const double rel = ref_sumsq > 0 ? fabs(j->sumsq - ref_sumsq) / ref_sumsq : 1;
				const double srel = ref_samples > 0 ? fabs((double)j->samples - ref_samples) / ref_samples : 1;
				/* (the building block against its own output on the Mac: every frame there, the energy to 5 digits) */
				const int good = !j->error && j->audio_s > 0 &&
				                 (files[fi].codec == CODEC_TOPUS ? rel < 1e-5 && srel == 0 : rel < 0.005 && srel < 0.002);

				if (j->audio_s > 0 && j->ms_total / j->audio_s > ms)
					ms = j->ms_total / j->audio_s;
				if (j->ms_max > mx)
					mx = j->ms_max;
				log_line("sound %s, %s, decoder %d: %d frames, %.2f s of audio in %.1f ms = %.2f ms per s (%.2f%% of one PPU "
				         "thread), slowest frame %.3f ms; samples %llu (Mac %.0f), energy %.3f (Mac %.3f)%s",
				         files[fi].label, variant_name[v], k + 1, j->frames, j->audio_s, j->ms_total,
				         j->audio_s > 0 ? j->ms_total / j->audio_s : 0, j->audio_s > 0 ? j->ms_total / j->audio_s / 10.0 : 0,
				         j->ms_max, (unsigned long long)j->samples, ref_samples, j->sumsq, ref_sumsq,
				         good ? "" : j->error ? "  <== DECODER ERROR" : "  <== DIFFERS FROM THE MAC");
				if (files[fi].codec == CODEC_TOPUS)
					log_line("sound %s, %s, decoder %d: the thread's stack went %u bytes deep", files[fi].label, variant_name[v],
					         k + 1, (unsigned)j->stack_used);
				if (!good)
					ok = 0;
			}
			per_s[v] = ms;
			max_ms[v] = mx;
		}
		screen_line(line++, ok ? COL_TEXT : COL_BAD, "%-34s %10.1f %10.1f %10.1f %10.1f %10.1f  %s", files[fi].label, per_s[0], per_s[1],
		            per_s[2], per_s[3], per_s[4], ok ? "ok" : "DIFFERS");
		log_line("sound %s: ms per s of audio %.2f quiet, %.2f ppu busy, %.2f 6 spe dma, %.2f both, %.2f per decoder with 2 "
		         "threads; slowest frame %.3f / %.3f / %.3f / %.3f / %.3f ms%s",
		         files[fi].label, per_s[0], per_s[1], per_s[2], per_s[3], per_s[4], max_ms[0], max_ms[1], max_ms[2], max_ms[3],
		         max_ms[4], ok ? "" : "  <== CHECK");
		tested++;
		bad += !ok;
		free(data);
	}
	return tested ? bad : -1;
}

/* ---- (3.58) the sound beside the picture decoder -------------------------------------------------------- */

typedef struct {
	int codec;
	const uint8_t *data;
	size_t size;
	volatile int stop;
	audio_bg_stats st;
	sys_ppu_thread_t th;
	int running;
} bg_job;

static bg_job bg[2];
static uint8_t *bg_data[2];
static size_t bg_size[2];

/* until the time `due` (timebase ticks) */
static void bg_wait(uint64_t due)
{
	const uint64_t now = __gettime();

	if (now < due)
		usleep((useconds_t)((double)(due - now) / tb_mhz));
}

static void bg_note(bg_job *j, uint64_t due, uint64_t t0, uint64_t t1, double audio_s)
{
	const double ms = (double)(t1 - t0) / tb_mhz / 1000.0, late = (double)(int64_t)(t1 - due) / tb_mhz / 1000.0;

	j->st.frames++;
	j->st.audio_s += audio_s;
	j->st.ms_total += ms;
	if (ms > j->st.ms_max)
		j->st.ms_max = ms;
	j->st.late_sum += late;
	if (late > j->st.late_max)
		j->st.late_max = late;
	j->st.late2 += late > 2;
	j->st.late5 += late > 5;
	j->st.late20 += late > 20;
	j->st.late100 += late > 100;
}

static void bg_aac(bg_job *j)
{
	while (!j->stop && !j->st.error) {
		NeAACDecHandle h = NeAACDecOpen();
		NeAACDecConfigurationPtr cfg;
		unsigned long rate = 0;
		unsigned char ch = 0;
		uint64_t start;
		double at = 0;                          /* seconds of audio before the next frame */
		long skip;
		size_t pos;

		if (!h) {
			j->st.error = 1;
			return;
		}
		cfg = NeAACDecGetCurrentConfiguration(h);
		cfg->outputFormat = FAAD_FMT_FLOAT;
		cfg->defObjectType = LC;
		NeAACDecSetConfiguration(h, cfg);
		skip = NeAACDecInit(h, (unsigned char *)j->data, (unsigned long)j->size, &rate, &ch);
		if (skip < 0 || !rate || !ch) {
			j->st.error = 2;
			NeAACDecClose(h);
			return;
		}
		start = __gettime();
		for (pos = (size_t)skip; pos < j->size && !j->stop;) {
			const uint64_t due = start + (uint64_t)(at * 1e6 * tb_mhz);
			NeAACDecFrameInfo fi;
			uint64_t t0, t1;
			double s;

			bg_wait(due);
			t0 = __gettime();
			(void)NeAACDecDecode(h, &fi, (unsigned char *)j->data + pos, (unsigned long)(j->size - pos));
			t1 = __gettime();
			if (fi.error || !fi.bytesconsumed) {
				if (pos + 7 < j->size)          /* a broken frame before the end */
					j->st.error = 3;
				break;
			}
			pos += fi.bytesconsumed;
			s = fi.channels ? (double)(fi.samples / fi.channels) / (double)rate : 1024.0 / (double)rate;
			if (s <= 0)
				s = 1024.0 / (double)rate;      /* (the first frame gives no samples) */
			bg_note(j, due, t0, t1, s);
			at += s;
		}
		NeAACDecClose(h);
		j->st.loops++;
	}
}

static void bg_opus(bg_job *j)
{
	float *pcm = malloc(5760 * 2 * sizeof(float));

	if (!pcm || j->size < 16 || memcmp(j->data, "OPK1", 4)) {
		j->st.error = 1;
		free(pcm);
		return;
	}
	while (!j->stop && !j->st.error) {
		const uint8_t *p = j->data + 16, *end = j->data + j->size;
		const uint32_t channels = be32(j->data + 4), count = be32(j->data + 12);
		OpusDecoder *d;
		uint64_t start;
		double at = 0;
		int err = 0;

		if (channels < 1 || channels > 2) {
			j->st.error = 2;
			break;
		}
		d = opus_decoder_create(48000, (int)channels, &err);
		if (!d || err != OPUS_OK) {
			j->st.error = 2;
			break;
		}
		start = __gettime();
		for (uint32_t k = 0; k < count && p + 4 <= end && !j->stop; k++) {
			const uint64_t due = start + (uint64_t)(at * 1e6 * tb_mhz);
			const uint32_t len = be32(p);
			uint64_t t0, t1;
			int n;

			p += 4;
			if (len > (uint32_t)(end - p)) {
				j->st.error = 3;
				break;
			}
			bg_wait(due);
			t0 = __gettime();
			n = opus_decode_float(d, p, (opus_int32)len, pcm, 5760, 0);
			t1 = __gettime();
			p += len;
			if (n < 0) {
				j->st.error = 4;
				break;
			}
			bg_note(j, due, t0, t1, (double)n / 48000.0);
			at += (double)n / 48000.0;
		}
		opus_decoder_destroy(d);
		j->st.loops++;
	}
	free(pcm);
}

static void bg_thread(void *arg)
{
	bg_job *j = arg;

	if (j->codec == CODEC_AAC)
		bg_aac(j);
	else
		bg_opus(j);
	sysThreadExit(0);
}

int audio_bg_start(const char *dir, int prio, double timebase_mhz)
{
	static const char *const files[2] = { "karts_aac128.aac", "karts_opus160.opk" };

	tb_mhz = timebase_mhz;
	for (int k = 0; k < 2; k++) {
		char path[160];

		if (!bg_data[k]) {
			snprintf(path, sizeof(path), "%s/%s", dir, files[k]);
			bg_data[k] = read_all(path, &bg_size[k]);
		}
		if (!bg_data[k])
			return -1;
	}
	for (int k = 0; k < 2; k++) {
		memset(&bg[k], 0, sizeof(bg[k]));
		bg[k].codec = k ? CODEC_OPUS : CODEC_AAC;
		bg[k].data = bg_data[k];
		bg[k].size = bg_size[k];
		bg[k].running = sysThreadCreate(&bg[k].th, bg_thread, &bg[k], prio, 0x40000, THREAD_JOINABLE, "teeaudbg") == 0;
		if (!bg[k].running)
			bg[k].st.error = 9;
	}
	return 0;
}

void audio_bg_stop(audio_bg_stats st[2])
{
	u64 ret;

	for (int k = 0; k < 2; k++)
		bg[k].stop = 1;
	for (int k = 0; k < 2; k++) {
		if (bg[k].running)
			sysThreadJoin(bg[k].th, &ret);
		bg[k].running = 0;
		st[k] = bg[k].st;
	}
}
