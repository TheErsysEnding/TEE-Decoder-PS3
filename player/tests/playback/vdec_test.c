/* vdec_test.c - leaf 1.6, gate G2: a test medium's video through the decoder adapter of mp_video.h (src/playback/
   vdec*.c) on the Mac - for HEVC that is TEE HEVC with its Mac platform (the SPU programs as worker processes) - and
   every picture that comes out compared with ffmpeg's (refs.sh: framemd5 of the yuv420p pictures in output order).

     vdec_test MEDIUM REFS [N] [--piece BYTES] [--negative md5|packet] [--refuse STEPS]
       N           the pictures compared (default 60; fewer when the stream has fewer: then the end of stream - every
                   picture handed out, then -1 - is checked too)
       --piece B   Annex B access units larger than B bytes are fed in pieces of B (the adapter's piece path)
       --refuse S  (V0.0.2) the decoder's set-up refuses the first S steps of its plan (vdec_test_refuse: as if their
                   memory were not there) - the next step, fewer picture buffers, must decode the same pictures
       --negative  a planted fault the test must catch: md5 - the reference MD5 of picture 5 changed; packet - a byte
                   in the middle of the 4th video packet flipped before it is fed (the picture differs or the
                   decoder stops on it); prints "NEGATIVE OK" when caught

   The packets come from the player's demuxer, fed as the player feeds them (a full input: the pictures taken, then
   again a millisecond later); up to 3 pictures are held at a time and given back oldest first, as the player does.
   Checked: picture i in output order has ffmpeg's MD5 i and ffmpeg's pts i (MP4 / MKV: within 0.5 ms; Annex B: the
   demuxer's places), the planes' rows are where the strides say (the MD5 reads them so). Then a seek: the decoder
   flushed with no picture held, the demuxer back at 0, mp_vdec_skip_before(0) - the first 10 pictures again equal.
   The last line: "VDECTEST <name> OK: ..." or "VDECTEST <name> FAIL: ..." (exit 1). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "md5.h"
#include "mp_demux.h"
#include "mp_plat.h"
#include "mp_render.h"
#include "mp_video.h"
#include "playback_int.h"

/* (the engine's player.c is linked in: the renderer calls it refers to) */
int mp_r_register_memory(void *base, uint32_t size)
{
	(void)base;
	(void)size;
	return 0;
}

void mp_r_unregister_memory(int id)
{
	(void)id;
}

typedef struct {
	int64_t pts;
	char md5[33];
} vref;

static vref refs[20000];
static int nrefs, annexb, partial;

static int load_refs(const char *dir, const char *name)
{
	char path[2048], line[256];
	FILE *f;

	snprintf(path, sizeof(path), "%s/%s.vref", dir, name);
	if (!(f = fopen(path, "r")))
		return -1;
	while (fgets(line, sizeof(line), f) && nrefs < 20000) {
		long long a;
		char m[64];

		if (!strncmp(line, "#annexb", 7))
			annexb = 1;
		if (!strncmp(line, "#partial", 8))
			partial = 1;
		if (line[0] == '#' || sscanf(line, "%lld %63s", &a, m) != 2 || strlen(m) != 32)
			continue;
		refs[nrefs].pts = a;
		memcpy(refs[nrefs].md5, m, 33);
		nrefs++;
	}
	fclose(f);
	return nrefs > 0 ? 0 : -1;
}

static void md5_of(const mp_video_planes *pl, char hex[33])
{
	hevc_md5 m;
	uint8_t d[16];
	int y, k;
	const int cw = (pl->width + 1) / 2, ch = (pl->height + 1) / 2;

	hevc_md5_init(&m);
	for (y = 0; y < pl->height; y++)
		hevc_md5_update(&m, pl->y + (size_t)y * (size_t)pl->stride_y, (size_t)pl->width);
	for (y = 0; y < ch; y++)
		hevc_md5_update(&m, pl->u + (size_t)y * (size_t)pl->stride_c, (size_t)cw);
	for (y = 0; y < ch; y++)
		hevc_md5_update(&m, pl->v + (size_t)y * (size_t)pl->stride_c, (size_t)cw);
	hevc_md5_final(&m, d);
	for (k = 0; k < 16; k++)
		snprintf(hex + 2 * k, 3, "%02x", d[k]);
}

static mp_vdec *D;
static mp_vframe held[3];
static int nheld, got, equal, bad_pts, want, first_bad = -1, ended, whole;
static char first_bad_txt[256];

static void give_back_oldest(void)
{
	if (!nheld)
		return;
	mp_vdec_release(D, &held[0]);
	memmove(held, held + 1, sizeof(held[0]) * (size_t)(nheld - 1));
	nheld--;
}

/* takes what is there (up to `want`); returns -1 at the end, -2 on failure */
static int take(int base)
{
	for (;;) {
		mp_vframe f;
		int r;

		if (got >= want && !whole)
			return 0;                    /* (a prefix: the rest stays in the decoder) */
		if (nheld == 3)
			give_back_oldest();
		r = mp_vdec_get(D, &f);
		if (r == 0)
			return 0;
		if (r < 0)
			return r;
		{
			char hex[33];
			const int i = got - base;
			const int64_t rp = i < nrefs ? refs[i].pts : 0;

			md5_of(&f.planes, hex);
			if (i < nrefs && !strcmp(hex, refs[i].md5))
				equal++;
			else if (first_bad < 0) {
				first_bad = i;
				snprintf(first_bad_txt, sizeof(first_bad_txt), "picture %d (pts %.6f s): %s, ffmpeg %s", i,
				         (double)f.pts_us / 1e6, hex, i < nrefs ? refs[i].md5 : "none");
			}
			if (i < nrefs && (f.pts_us > rp + 500 || f.pts_us < rp - 500)) {
				if (!bad_pts++)
					printf("  pts of picture %d: %lld us, the reference %lld us\n", i, (long long)f.pts_us,
					       (long long)rp);
			}
		}
		held[nheld++] = f;
		got++;
	}
}

static void sleep_ms(void)
{
	struct timespec ts = { 0, 1000000 };

	nanosleep(&ts, NULL);
}

/* feeds from the demuxer until `n` pictures came out (or the end); 0, or -1 on a failure */
static int run(mp_demux *dm, int vi, int n, int base, int corrupt)
{
	mp_packet pk;
	int vpk = 0, r, waits = 0;

	want = base + n;
	whole = n >= nrefs && !partial;       /* (the whole stream: to its end, then -1; a broken medium: a prefix) */
	for (;;) {
		r = mp_demux_read(dm, &pk);
		if (r <= 0)
			break;
		if (pk.track != vi)
			continue;
		if (corrupt && vpk == 3 && pk.size > 100)
			((uint8_t *)pk.data)[pk.size / 2] ^= 0x55;   /* (the demuxer's buffer: valid until the next read) */
		vpk++;
		while ((r = mp_vdec_feed(D, &pk)) == 1) {
			if (take(base) < -1)
				return -1;
			if (got >= want && !whole)
				return 0;                /* (enough: the decoder is full of pictures not wanted) */
			if (nheld == 3)
				give_back_oldest();
			sleep_ms();
			if (++waits > 120000)
				return -1;               /* (2 minutes without room: stuck) */
		}
		if (r < 0)
			return -1;
		if (take(base) < -1)
			return -1;
		if (got >= want && !whole)
			return 0;                    /* (a prefix of the stream: no end of stream) */
	}
	mp_vdec_end_of_stream(D);
	for (waits = 0; waits < 120000; waits++) {
		if (got >= want && !whole)
			return 0;
		r = take(base);
		if (r == -1) {
			ended = 1;
			break;
		}
		if (r < -1)
			return -1;
		if (nheld)
			give_back_oldest();
		sleep_ms();
	}
	return 0;
}

int main(int argc, char **argv)
{
	const char *media, *name;
	char err[256];
	mp_demux *dm;
	const mp_track *t;
	int n = 60, negative = 0, vi, i, w, h, rc = 0, seek_equal = 0, ended_first = 0;

	if (argc < 3) {
		fprintf(stderr, "usage: vdec_test MEDIUM REFS [N] [--piece BYTES] [--negative md5|packet] [--refuse STEPS]\n");
		return 2;
	}
	media = argv[1];
	name = strrchr(media, '/') ? strrchr(media, '/') + 1 : media;
	for (i = 3; i < argc; i++) {
		if (!strcmp(argv[i], "--negative") && i + 1 < argc)
			negative = !strcmp(argv[++i], "md5") ? 1 : 2;
		else if (!strcmp(argv[i], "--piece") && i + 1 < argc)
			vdec_hevc_test_piece = atoi(argv[++i]);
		else if (!strcmp(argv[i], "--refuse") && i + 1 < argc)
			vdec_test_refuse = atoi(argv[++i]);
		else
			n = atoi(argv[i]);
	}
	if (load_refs(argv[2], name) != 0) {
		printf("VDECTEST %s FAIL: no reference (refs.sh)\n", name);
		return 1;
	}
	dm = mp_demux_open(media, err, (int)sizeof(err));
	if (!dm || (vi = mp_demux_best(dm, MP_TRACK_VIDEO)) < 0) {
		printf("VDECTEST %s FAIL: the demuxer: %s\n", name, dm ? "no video track" : err);
		return 1;
	}
	t = mp_demux_track(dm, vi);
	if (annexb) {                         /* Annex B: the demuxer's pts are the places i x 1e6 x den / num, rounded */
		const int64_t num = t->fps_num > 0 ? t->fps_num : 30000, den = t->fps_num > 0 ? t->fps_den : 1001;

		for (i = 0; i < nrefs; i++)
			refs[i].pts = ((int64_t)i * 1000000 * den * 2 + num) / (2 * num);
	}
	vdec_max_size(t, &w, &h);
	D = mp_vdec_open(t, w, h, err, (int)sizeof(err));
	if (!D) {
		printf("VDECTEST %s FAIL: mp_vdec_open: %s\n", name, err);
		return 1;
	}
	if (n > nrefs)
		n = nrefs;
	if (negative == 1 && nrefs > 5)
		refs[5].md5[7] = refs[5].md5[7] == '0' ? '1' : '0';
	if (run(dm, vi, n, 0, negative == 2) != 0) {
		const char *e = mp_vdec_error(D);

		if (!negative) {
			printf("VDECTEST %s FAIL: the decoder: %s (after %d pictures)\n", name, e ? e : "stuck", got);
			rc = 1;
		}
	}
	if (!rc && got < n && !ended && !negative) {
		printf("VDECTEST %s FAIL: %d of %d pictures came out\n", name, got, n);
		rc = 1;
	}
	if (!rc && !negative && whole && !ended) {
		printf("VDECTEST %s FAIL: the end of stream did not end (every picture out, no -1)\n", name);
		rc = 1;
	}
	ended_first = ended;
	/* the seek: no picture held, the decoder flushed, the demuxer at 0 */
	if (!rc && !negative && mp_demux_can_seek(dm)) {
		const int base = got, eq0 = equal;

		while (nheld)
			give_back_oldest();
		if (mp_vdec_flush(D) != 0 || mp_demux_seek(dm, 0) != 0) {
			printf("VDECTEST %s FAIL: flush / seek to 0: %s\n", name, mp_vdec_error(D) ? mp_vdec_error(D) : "-");
			rc = 1;
		} else {
			mp_vdec_skip_before(D, 0);
			ended = 0;
			first_bad = -1;
			if (run(dm, vi, n < 10 ? n : 10, base, 0) != 0 || got - base < (n < 10 ? n : 10)) {
				printf("VDECTEST %s FAIL: after the seek %d pictures came out\n", name, got - base);
				rc = 1;
			}
			seek_equal = equal - eq0;
		}
	}
	while (nheld)
		give_back_oldest();
	if (vdec_held(D) != 0) {
		printf("VDECTEST %s FAIL: %d pictures still held by the count\n", name, vdec_held(D));
		rc = 1;
	}
	{
		char line[200];

		mp_vdec_stats_line(D, line, (int)sizeof(line));
		printf("  %s\n", line);
	}
	mp_vdec_close(D);
	mp_demux_close(dm);
	if (negative) {
		if (equal == got && got >= n && !bad_pts) {
			printf("VDECTEST %s FAIL: the planted fault went unnoticed (%d of %d equal)\n", name, equal, got);
			return 1;
		}
		printf("VDECTEST %s NEGATIVE OK: %s: %d of %d pictures equal%s%s\n", name,
		       negative == 1 ? "the reference MD5 of picture 5 changed" : "a flipped byte in the 4th packet", equal,
		       got, first_bad >= 0 ? " - first different: " : "", first_bad >= 0 ? first_bad_txt : "");
		return 0;
	}
	if (!rc && (equal != got || bad_pts)) {
		printf("VDECTEST %s FAIL: %d of %d pictures equal, %d pts off%s%s\n", name, equal, got, bad_pts,
		       first_bad >= 0 ? " - first different: " : "", first_bad >= 0 ? first_bad_txt : "");
		rc = 1;
	}
	if (!rc && vdec_test_refuse != 0) {
		printf("VDECTEST %s FAIL: %d set-up steps to refuse were left (the plan has fewer)\n", name, vdec_test_refuse);
		rc = 1;
	}
	if (!rc)
		printf("VDECTEST %s OK: %d pictures equal to ffmpeg's in output order (pts too)%s, after a seek to 0: %d of "
		       "%d again%s\n", name, got - seek_equal, ended_first ? ", then the end of stream" : "", seek_equal,
		       seek_equal, vdec_hevc_test_piece ? " (Annex B fed in pieces)" : "");
	return rc;
}
