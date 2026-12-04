/* hevc_smoke.c - leaf 1.5: TEE HEVC's building block inside the Mac simulator's build (player/mac/Makefile: the block
   with its Mac platform th_plat_mac.c, the SPE workers beside the program). mp_main of a program made of the Mac
   platform (plat_mac.c, main.c), stubs/stubs_min.c and this file - run by tests/plat/hevc_mac.sh. It decodes the Annex
   B stream $HEVC_SMOKE_STREAM through tee_hevc (the default split: 1 entropy + 5 pixel SPEs as worker processes), fed
   in 64 KB pieces read with mp_fread, and compares every picture (packed I420, MD5) with $HEVC_SMOKE_REF (ffmpeg's
   framemd5): "HEVC SMOKE pictures=<n> equal=<m> want=<k>"; returns 0 when every picture of the reference came out
   equal. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "md5.h"
#include "mp_plat.h"
#include "tee_hevc.h"

#define MAX_REF 4096

static char ref[MAX_REF][33];
static int nref;

static void hlog(const char *line)
{
	mp_log("tee_hevc: %s", line);
}

static int load_ref(const char *path)
{
	static char text[1 << 20];
	int64_t n = mp_load_file(path, text, sizeof(text) - 1);
	char *line, *save = NULL;

	if (n < 0)
		return -1;
	text[n] = 0;
	for (line = strtok_r(text, "\n", &save); line && nref < MAX_REF; line = strtok_r(NULL, "\n", &save)) {
		const char *h = strrchr(line, ',');

		if (line[0] == '#' || !h)
			continue;
		h++;
		while (*h == ' ')
			h++;
		if (strlen(h) >= 32) {
			memcpy(ref[nref], h, 32);
			ref[nref++][32] = 0;
		}
	}
	return nref;
}

static int pictures, equal;
static uint8_t *i420;

/* one picture out of the decoder: packed, given back, its MD5 against the reference */
static void check_picture(thevc *d, const thevc_picture *pic)
{
	const size_t cw = (size_t)(pic->width + 1) / 2, ch = (size_t)(pic->height + 1) / 2;
	const size_t size = (size_t)pic->width * (size_t)pic->height + 2 * cw * ch;
	uint8_t dg[16], *p;
	char hex[33];
	hevc_md5 m;
	int k;

	if (!(p = realloc(i420, size))) {
		thevc_release_picture(d, pic);
		pictures++;
		return;
	}
	i420 = p;
	thevc_copy_i420(pic, i420);
	thevc_release_picture(d, pic);
	hevc_md5_init(&m);
	hevc_md5_update(&m, i420, size);
	hevc_md5_final(&m, dg);
	for (k = 0; k < 16; k++)
		snprintf(hex + 2 * k, 3, "%02x", dg[k]);
	if (pictures < nref && !strcmp(hex, ref[pictures]))
		equal++;
	else
		mp_log("HEVC SMOKE picture %d: %s, reference %s", pictures, hex, pictures < nref ? ref[pictures] : "none");
	pictures++;
}

static void take(thevc *d)
{
	thevc_picture pic;

	while (thevc_get_picture(d, &pic) == 1)
		check_picture(d, &pic);
}

int mp_main(int argc, char **argv)
{
	const char *stream = getenv("HEVC_SMOKE_STREAM"), *rp = getenv("HEVC_SMOKE_REF");
	static uint8_t buf[64 * 1024];
	thevc_config c;
	char err[256];
	thevc *d;
	mp_file *f;
	int64_t n;
	int r, waits = 0;

	(void)argc;
	(void)argv;
	if (!stream || !rp || load_ref(rp) <= 0 || !(f = mp_fopen(stream))) {
		mp_log("HEVC SMOKE: no stream / reference (HEVC_SMOKE_STREAM, HEVC_SMOKE_REF)");
		return 2;
	}
	thevc_default(&c);
	c.log = hlog;
	if (!(d = thevc_open(&c, err, sizeof(err)))) {
		mp_log("HEVC SMOKE: thevc_open: %s", err);
		mp_fclose(f);
		return 1;
	}
	while ((n = mp_fread(f, buf, sizeof(buf))) > 0) {
		while ((r = thevc_feed(d, buf, (size_t)n, 0)) == 0) {
			take(d);
			mp_sleep_us(1000);
			if (++waits > 600000)
				break;                   /* (10 minutes: the decoder is stuck) */
		}
		if (r < 0) {
			mp_log("HEVC SMOKE: thevc_feed refused (%s)", thevc_error(d) ? thevc_error(d) : "?");
			break;
		}
		take(d);
	}
	mp_fclose(f);
	thevc_end_of_stream(d);
	for (waits = 0; waits < 600000; waits++) {
		thevc_picture pic;

		r = thevc_get_picture(d, &pic);
		if (r < 0)
			break;
		if (r == 1) {
			check_picture(d, &pic);
		} else
			mp_sleep_us(1000);
	}
	if (thevc_error(d))
		mp_log("HEVC SMOKE: the decoder says: %s", thevc_error(d));
	thevc_close(d);
	free(i420);
	mp_log("HEVC SMOKE pictures=%d equal=%d want=%d", pictures, equal, nref);
	return pictures == nref && equal == nref ? 0 : 1;
}
