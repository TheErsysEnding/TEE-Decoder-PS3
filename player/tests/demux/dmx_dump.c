/* dmx_dump.c - the demuxer's view of a file, as lines the oracles (check_*.mjs, fuzz_demux.mjs) compare:
     dmx_dump info FILE                 the container and every track
     dmx_dump packets FILE [all]        every packet of the default tracks (all: of every track), in reading order
     dmx_dump seek FILE [all] T1 ...    per target (us): mp_demux_seek, the first 8 packets of the video track, the
                                        first packet of each other enabled track (all: every track enabled)
     dmx_dump probe FILE                mp_demux_probe, with the file calls / bytes it needed
     dmx_dump switch FILE [N]           the video track alone for N packets, then every track: the first of each
     dmx_dump fuzz FILE                 open, read, seeks, probe, close on a broken file: never crash or leak
   Lines: "key value" or "word k=v k=v ..."; times in us, "N" when unknown; data as CRC-32 (zlib's, as ffprobe's
   -show_data_hash CRC32); the tags (mp_demux_tag) and the probe's title / artist / album as "tag_<key> <text>" and
   "probe_<field> <text>" lines, the text as it is to the line's end. Exit 0 when the calls ran (errors of the file are
   printed, not failures), 2 on usage, 3 on a leak (the allocation count after close is not zero).
   DMX_ADTS_SCAN=<bytes> lowers how far an ADTS seek scans before it jumps (the jump's test with small files).
   DMX_ALLOC_FAIL=<n>: the demuxer's n-th allocation (dmx_alloc / dmx_realloc, counted from 1) and every later one
   fail - out of memory from there on (fuzz_demux.mjs: it must end in an error, never in a hang, a crash or a leak);
   "allocs <count>" after fuzz's result line says how many there were. */
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "mp_demux.h"
#include "mp_audio.h"

extern int64_t plat_file_reads, plat_file_bytes, plat_file_seeks;
extern int64_t dmx_adts_scan_max;

static const char *tag_keys[5] = { "TITLE", "ARTIST", "ALBUM", "DATE", "TRACKNUMBER" };

/* ---- allocation count (the demuxer is built with DMX_ALLOC_HOOK) ----------------------------------------------- */
static int64_t live_allocs, alloc_calls, alloc_fail_at = -1;

/* 1 when this allocation must fail (DMX_ALLOC_FAIL) */
static int alloc_fails(void)
{
	if (alloc_fail_at < 0) {
		const char *e = getenv("DMX_ALLOC_FAIL");

		alloc_fail_at = e ? strtoll(e, NULL, 10) : 0;
	}
	return ++alloc_calls >= alloc_fail_at && alloc_fail_at > 0;
}

void *dmx_test_alloc(size_t n)
{
	void *p;

	if (alloc_fails())
		return NULL;
	p = malloc(n ? n : 1);

	if (p)
		live_allocs++;
	return p;
}

void *dmx_test_realloc(void *p, size_t n)
{
	void *q;

	if (alloc_fails())
		return NULL;
	q = realloc(p, n ? n : 1);

	if (q && !p)
		live_allocs++;
	return q;
}

void dmx_test_free(void *p)
{
	if (p) {
		live_allocs--;
		free(p);
	}
}

/* ---- CRC-32 (IEEE, reflected: zlib's) ------------------------------------------------------------------------ */
static uint32_t crc_table[256];

static uint32_t crc32(const uint8_t *p, int64_t n)
{
	uint32_t c = 0xFFFFFFFFu;

	if (!crc_table[1])
		for (uint32_t i = 0; i < 256; i++) {
			uint32_t v = i;

			for (int k = 0; k < 8; k++)
				v = v & 1 ? 0xEDB88320u ^ (v >> 1) : v >> 1;
			crc_table[i] = v;
		}
	for (int64_t i = 0; i < n; i++)
		c = crc_table[(c ^ p[i]) & 0xFF] ^ (c >> 8);
	return c ^ 0xFFFFFFFFu;
}

static void ts(char *buf, size_t n, int64_t v)
{
	if (v == INT64_MIN)
		snprintf(buf, n, "N");
	else
		snprintf(buf, n, "%" PRId64, v);
}

/* text fields: spaces and control characters as '_' (one token) */
static void token(char *dst, size_t n, const char *s)
{
	size_t k = 0;

	for (; s[k] && k + 1 < n; k++)
		dst[k] = (unsigned char)s[k] <= ' ' ? '_' : s[k];
	dst[k] = 0;
	if (!k && n > 1) {
		dst[0] = '-';
		dst[1] = 0;
	}
}

static void print_info(mp_demux *d)
{
	char a[160];

	printf("format %s\n", mp_demux_format(d));
	printf("duration %" PRId64 "\n", mp_demux_duration_us(d));
	token(a, sizeof(a), mp_demux_title(d));
	printf("title %s\n", a);
	for (int k = 0; k < 5; k++)
		printf("tag_%s %s\n", tag_keys[k], mp_demux_tag(d, tag_keys[k]));
	printf("can_seek %d\n", mp_demux_can_seek(d));
	printf("ntracks %d\n", mp_demux_ntracks(d));
	printf("best_video %d\nbest_audio %d\n", mp_demux_best(d, MP_TRACK_VIDEO), mp_demux_best(d, MP_TRACK_AUDIO));
	for (int i = 0; i < mp_demux_ntracks(d); i++) {
		const mp_track *t = mp_demux_track(d, i);
		char name[64], lang[16], title[200];

		token(name, sizeof(name), t->codec_name);
		token(lang, sizeof(lang), t->language);
		token(title, sizeof(title), t->title);
		printf("track %d type=%d codec=%d name=%s profile=%d w=%d h=%d fps=%d/%d nal=%d rate=%d ch=%d extra=%d:%08x "
		       "delay=%" PRId64 " lang=%s default=%d title=%s\n", t->index, t->type, t->codec, name, t->profile,
		       t->width, t->height, t->fps_num, t->fps_den, t->nal_length_size, t->sample_rate, t->channels,
		       t->extradata_len, t->extradata ? crc32(t->extradata, t->extradata_len) : 0, t->codec_delay_us, lang,
		       t->is_default, title);
	}
}

static void print_packet(const mp_packet *p)
{
	char a[32], b[32];

	ts(a, sizeof(a), p->pts_us);
	ts(b, sizeof(b), p->dts_us);
	printf("pkt %d %s %s %" PRId64 " %d %d %" PRId64 " %08x\n", p->track, a, b, p->duration_us, p->key, p->size, p->pos,
	       crc32(p->data, p->size));
}

static int cmd_packets(const char *path, int all)
{
	char err[160];
	mp_demux *d = mp_demux_open(path, err, sizeof(err));
	mp_packet p;
	int r;
	int64_t n = 0;

	if (!d) {
		printf("error %s\n", err);
		return 0;
	}
	print_info(d);
	if (all)
		for (int i = 0; i < mp_demux_ntracks(d); i++)
			mp_demux_enable(d, i, 1);
	while ((r = mp_demux_read(d, &p)) == 1) {
		print_packet(&p);
		n++;
	}
	printf("end %d packets=%" PRId64 " %s\n", r, n, r < 0 ? mp_demux_error(d) : "");
	printf("io reads=%" PRId64 " bytes=%" PRId64 " seeks=%" PRId64 "\n", plat_file_reads, plat_file_bytes,
	       plat_file_seeks);
	mp_demux_close(d);
	return 0;
}

/* per target: the seek's result, the first 8 packets of the video track ("vid") and the first packet of every
   other track ("first"); `all` enables every track first */
static int cmd_seek(const char *path, int all, int argc, char **argv)
{
	char err[160];
	mp_demux *d = mp_demux_open(path, err, sizeof(err));
	int vt = -1, ntr;

	if (!d) {
		printf("error %s\n", err);
		return 0;
	}
	print_info(d);
	ntr = mp_demux_ntracks(d) < 64 ? mp_demux_ntracks(d) : 64;
	if (all)
		for (int i = 0; i < ntr; i++)
			mp_demux_enable(d, i, 1);
	vt = all ? -1 : mp_demux_best(d, MP_TRACK_VIDEO);
	for (int i = 0; i < ntr && vt < 0; i++)
		if (mp_demux_track(d, i)->type == MP_TRACK_VIDEO && (all || i == mp_demux_best(d, MP_TRACK_VIDEO)))
			vt = i;
	if (vt < 0 && all && ntr > 0)
		vt = 0;                                 /* (no video: the seek lands on the first track) */
	for (int i = 0; i < argc; i++) {
		int64_t target = strtoll(argv[i], NULL, 10);
		int r = mp_demux_seek(d, target), seen[64] = { 0 }, nv = 0, others = 0;
		mp_packet p;

		printf("seek %" PRId64 " r=%d\n", target, r);
		if (r < 0) {
			printf("seekerr %s\n", mp_demux_error(d));
			continue;
		}
		for (int n = 0; n < 4000 && mp_demux_read(d, &p) == 1; n++) {
			if (p.track == vt && nv < 8) {
				printf("vid ");
				print_packet(&p);
				nv++;
			} else if (p.track != vt && p.track >= 0 && p.track < 64 && !seen[p.track]) {
				seen[p.track] = 1;
				others++;
				printf("first ");
				print_packet(&p);
			}
			if ((vt < 0 || nv >= 8) && others >= (all ? ntr - (vt >= 0) : (mp_demux_best(d, MP_TRACK_AUDIO) >= 0)))
				break;
		}
	}
	mp_demux_close(d);
	return 0;
}

static int cmd_probe(const char *path)
{
	mp_probe_info pi;
	int64_t r0 = plat_file_reads, b0 = plat_file_bytes;
	int r = mp_demux_probe(path, &pi);
	char f[40], v[40], a[40], why[200];

	token(f, sizeof(f), pi.format);
	token(v, sizeof(v), pi.vcodec);
	token(a, sizeof(a), pi.acodec);
	token(why, sizeof(why), pi.reason);
	printf("probe r=%d format=%s vcodec=%s acodec=%s w=%d h=%d fps=%d/%d duration=%" PRId64 " playable=%d reason=%s "
	       "has_video=%d arate=%d ach=%d\n", r, f, v, a, pi.width, pi.height, pi.fps_num, pi.fps_den, pi.duration_us,
	       pi.playable, why, pi.has_video, pi.audio_rate, pi.audio_channels);
	printf("probe_title %s\nprobe_artist %s\nprobe_album %s\n", pi.title, pi.artist, pi.album);
	printf("probe_io reads=%" PRId64 " bytes=%" PRId64 "\n", plat_file_reads - r0, plat_file_bytes - b0);
	return 0;
}

/* the reader's every path once on a (broken) file: read, seek to the start, the middle, near the end and beyond,
   read on after each, probe; the data of every packet is touched (it must be readable memory) */
static void touch(const mp_packet *p)
{
	volatile uint8_t x = 0;

	for (int k = 0; k < p->size; k += 4096)
		x ^= p->data[k];
	if (p->size > 0)
		x ^= p->data[p->size - 1];
	(void)x;
}

static int cmd_fuzz(const char *path)
{
	char err[160];
	mp_demux *d = mp_demux_open(path, err, sizeof(err));
	mp_packet p;
	int r = 0, n = 0;
	mp_probe_info pi;

	if (d) {
		int64_t dur = mp_demux_duration_us(d);
		const int64_t tg[5] = { 0, dur > 0 ? dur / 2 : 4000000, dur > 0 ? dur - dur / 10 : 9000000,
		                        dur > 0 ? dur + 1000000 : 60000000, -1000000 };
		const int rd[5] = { 30, 30, 300, 30, 30 };

		for (int i = 0; i < mp_demux_ntracks(d); i++) {
			const mp_track *t = mp_demux_track(d, i);

			if (t->extradata_len > 0)
				(void)*(volatile const uint8_t *)&t->extradata[t->extradata_len - 1];
			mp_demux_enable(d, i, 1);
		}
		for (int k = 0; k < 5; k++)          /* (the tags: readable strings) */
			if (strlen(mp_demux_tag(d, tag_keys[k])) > 127)
				return 4;
		while (n < 300 && (r = mp_demux_read(d, &p)) == 1) {
			touch(&p);
			n++;
		}
		for (int s = 0; s < 5; s++)
			if (mp_demux_seek(d, tg[s]) == 0)
				for (int k = 0; k < rd[s] && mp_demux_read(d, &p) == 1; k++)
					touch(&p);
		mp_demux_close(d);
	}
	mp_demux_probe(path, &pi);
	printf("fuzz open=%d packets=%d last=%d leak=%" PRId64 "\n", d != NULL, n, r, live_allocs);
	printf("allocs %" PRId64 "\n", alloc_calls);
	return live_allocs ? 3 : 0;
}

/* switching tracks on while reading: only the video track for N packets, then every track; prints the last video
   packet before and the first packet of each track after */
static int cmd_switch(const char *path, int n)
{
	char err[160];
	mp_demux *d = mp_demux_open(path, err, sizeof(err));
	mp_packet p;
	int v, seen[64] = { 0 }, ntr;

	if (!d) {
		printf("error %s\n", err);
		return 0;
	}
	v = mp_demux_best(d, MP_TRACK_VIDEO);
	ntr = mp_demux_ntracks(d) < 64 ? mp_demux_ntracks(d) : 64;
	for (int i = 0; i < ntr; i++)
		mp_demux_enable(d, i, i == v);
	for (int k = 0; k < n && mp_demux_read(d, &p) == 1; k++)
		if (k == n - 1) {
			printf("before ");
			print_packet(&p);
		}
	for (int i = 0; i < ntr; i++)
		mp_demux_enable(d, i, 1);
	for (int k = 0, left = ntr; k < 4000 && left > 0 && mp_demux_read(d, &p) == 1; k++)
		if (p.track >= 0 && p.track < 64 && !seen[p.track]) {
			seen[p.track] = 1;
			left--;
			printf("after ");
			print_packet(&p);
		}
	mp_demux_close(d);
	return 0;
}

/* the fuzz oracle's negative controls: DMX_PLANT=overflow|leak|hang|ubsan plants the fault it must catch */
static void plant(void)
{
	const char *e = getenv("DMX_PLANT");

	if (!e)
		return;
	if (!strcmp(e, "overflow")) {
		volatile char *x = malloc(8);

		x[8 + (getenv("DMX_PLANT_X") != NULL)] = 1;
		free((void *)x);
	} else if (!strcmp(e, "leak")) {
		(void)dmx_test_alloc(16);
	} else if (!strcmp(e, "hang")) {
		for (volatile int k = 1; k;)
			;
	} else if (!strcmp(e, "ubsan")) {
		volatile int y = INT32_MAX;

		y = y + (int)strlen(e);
		printf("%d\n", y);
	}
}

int main(int argc, char **argv)
{
	int r;

	plant();
	if (getenv("DMX_ADTS_SCAN"))
		dmx_adts_scan_max = strtoll(getenv("DMX_ADTS_SCAN"), NULL, 10);

	if (argc < 3) {
		fprintf(stderr, "usage: dmx_dump info|packets|seek|probe|fuzz FILE [...]\n");
		return 2;
	}
	if (!strcmp(argv[1], "info")) {
		char err[160];
		mp_demux *d = mp_demux_open(argv[2], err, sizeof(err));

		if (!d)
			printf("error %s\n", err);
		else {
			print_info(d);
			mp_demux_close(d);
		}
		r = 0;
	} else if (!strcmp(argv[1], "packets")) {
		r = cmd_packets(argv[2], argc > 3 && !strcmp(argv[3], "all"));
	} else if (!strcmp(argv[1], "seek")) {
		int all = argc > 3 && !strcmp(argv[3], "all");

		r = cmd_seek(argv[2], all, argc - 3 - all, argv + 3 + all);
	} else if (!strcmp(argv[1], "probe")) {
		r = cmd_probe(argv[2]);
	} else if (!strcmp(argv[1], "switch")) {
		r = cmd_switch(argv[2], argc > 3 ? atoi(argv[3]) : 300);
	} else if (!strcmp(argv[1], "fuzz")) {
		r = cmd_fuzz(argv[2]);
	} else {
		fprintf(stderr, "dmx_dump: unknown command %s\n", argv[1]);
		return 2;
	}
	if (!r && live_allocs) {
		printf("leak %" PRId64 "\n", live_allocs);
		r = 3;
	}
	return r;
}
