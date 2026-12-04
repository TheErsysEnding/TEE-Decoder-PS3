/* test_maxsize.c - "Bild zu groß" names the largest size allowed (V0.0.2, TEE 3 Dec: "darunter soll direkt stehen
   wie groß es maximal sein darf"; the driver's check for node-2).

   The picture module refuses a picture the viewer cannot show (more than 16384 pixels a side, more than 64 megapixels,
   or a decode into the display that needs more than its budget - which depends on the kind: JPEG's sampling and
   progressive scan, PNG's colour, depth and interlacing) with "Bild zu groß (W x H; höchstens MW x MH)": MW x MH is
   the largest picture of the same kind and aspect that shows (img_max_shown). Checked here:
     1. the real test pictures beyond the limits (a 9000 x 9000 JPEG, an 8000 x 8000 JPEG 4:4:4 and progressive, a
        6000 x 4000 PNG, JPEGs of 16000 and 20000 pixels a side): mp_image_info_why's reason names a largest size, it
        has the picture's aspect (within a pixel's rounding), a header of that size shows (img_shown_ok) and one a
        pixel wider does not - the size named is exact, not only safe;
     2. the pictures within the limits: their own size is their largest (img_max_shown), no "höchstens" in a reason;
     3. 4000 random headers of every kind (JPEG 1 / 3 / 4 components with random sampling, baseline / progressive;
        PNG of every colour type, 8 / 16 bits, interlaced or not; GIF; BMP of 1 / 3 / 4 channels; EXIF-turned),
        refused or not: the same two properties - the size named shows, a pixel wider does not;
     4. the 9000 x 9000 JPEG's reason exactly "Bild zu groß (9000 x 9000; höchstens 8000 x 8000)".
   Prints "MAXSIZE MAC OK (...)" last, else "MAXSIZE MAC FAILED: <why>" (exit 1). */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "mp_image.h"
#include "mp_plat.h"
#include "img_int.h"
#include "plat_mac.h"
#include "mp_image_more.h"

static int failed, checks;

static void check(int ok, const char *what, const char *detail)
{
	checks++;
	if (!ok) {
		failed++;
		if (failed <= 30)
			printf("  FAIL %s: %s\n", what, detail);
	}
}

/* the header at w x h (stored), its kind kept */
static img_hdr at(const img_hdr *h, int w, int hh)
{
	img_hdr t = *h;

	t.w = w;
	t.h = hh;
	return t;
}

/* the size named for h is exact: it shows, one a pixel wider (its height by the aspect) does not - unless it is h's
   own size (nothing wider of it exists to try) */
static void exact(const img_hdr *h, const char *what)
{
	int mw, mh, sw, sh, w1, h1;
	char d[256];
	img_hdr t;

	img_max_shown(h, &mw, &mh);
	if (mw < 1 || mh < 1) {
		snprintf(d, sizeof(d), "%d x %d: nothing of its kind shows (%d x %d)", h->w, h->h, mw, mh);
		check(0, what, d);
		return;
	}
	sw = h->orient >= 5 ? mh : mw;        /* (stored) */
	sh = h->orient >= 5 ? mw : mh;
	t = at(h, sw, sh);
	snprintf(d, sizeof(d), "%d x %d (kind %d): the largest named %d x %d does not show", h->w, h->h, h->fmt, mw, mh);
	check(img_shown_ok(&t), what, d);
	/* the aspect: within the rounding of one pixel of the height */
	snprintf(d, sizeof(d), "%d x %d: the largest %d x %d is not of its aspect", h->w, h->h, sw, sh);
	check(llabs((int64_t)sh * h->w - (int64_t)sw * h->h) <= h->w, what, d);
	if (sw >= h->w)
		return;                           /* (its own size: shown) */
	w1 = sw + 1;
	h1 = (int)(((int64_t)w1 * h->h + h->w / 2) / h->w);
	if (h1 < 1)
		h1 = 1;
	t = at(h, w1, h1);
	snprintf(d, sizeof(d), "%d x %d: one pixel wider than the largest named (%d x %d) shows too - not the largest",
	         h->w, h->h, w1, h1);
	check(!img_shown_ok(&t), what, d);
}

static int header_of(const char *path, img_hdr *h, char *err, int errlen)
{
	img_reader r;
	int rc;

	if (img_rd_open(&r, path, IMG_READ_BLOCK) != 0) {
		snprintf(err, (size_t)errlen, "cannot open");
		return -1;
	}
	rc = img_probe(&r, h, err, errlen);
	img_rd_close(&r);
	return rc;
}

static uint32_t seed = 12345u;
static uint32_t rnd(void)
{
	seed ^= seed << 13;
	seed ^= seed >> 17;
	seed ^= seed << 5;
	return seed;
}

int main(int argc, char **argv)
{
	static const char *const big[] = { "jpeg420_9000x9000.jpg", "jpeg444_8000x8000.jpg", "jpegprog420_8000x8000.jpg",
	                                   "chart_6000x4000.png", "big16000.jpg", "huge20000.jpg" };
	static const char *const fine[] = { "photo_12mp.jpg", "photo_12mp_o6.jpg", "jpeg420_8000x8000.jpg",
	                                     "png_rgba_4000x3000.png", "bmp24_1920x1080.bmp", "gif_anim_320x240.gif" };
	const char *dir = argc > 1 ? argv[1] : NULL;
	char path[1024], err[256], fmt[16], d[400];
	int i, w, h, rc, named = 0, refused_random = 0;

	if (!dir) {
		printf("usage: test_maxsize <the test pictures' folder>\nMAXSIZE MAC FAILED: no folder\n");
		return 1;
	}
	if (mp_sim_init(argc, argv) != 0) {
		printf("MAXSIZE MAC FAILED: mp_sim_init\n");
		return 1;
	}
	/* 1. the real pictures beyond the limits */
	for (i = 0; i < (int)(sizeof(big) / sizeof(big[0])); i++) {
		img_hdr hd;
		int mw = 0, mh = 0;
		const char *p;

		snprintf(path, sizeof(path), "%s/%s", dir, big[i]);
		rc = mp_image_info_why(path, &w, &h, fmt, (int)sizeof(fmt), err, (int)sizeof(err));
		p = strstr(err, "; höchstens ");
		printf("%-28s %s %d x %d: rc %d \"%s\"\n", big[i], fmt, w, h, rc, err);
		snprintf(d, sizeof(d), "rc %d, \"%s\"", rc, err);
		check(rc != 0 && !strncmp(err, "Bild zu groß (", strlen("Bild zu groß (")), big[i], d);
		check(p && sscanf(p + strlen("; höchstens "), "%d x %d", &mw, &mh) == 2 && mw > 0 && mh > 0, big[i], d);
		if (p)
			named++;
		if (header_of(path, &hd, err, (int)sizeof(err)) == 0) {
			int xw, xh;

			img_max_shown(&hd, &xw, &xh);
			snprintf(d, sizeof(d), "the reason names %d x %d, img_max_shown %d x %d", mw, mh, xw, xh);
			check(xw == mw && xh == mh, big[i], d);
			exact(&hd, big[i]);
		} else {
			/* (refused by the probe itself - more than stb_image takes: the reason was made from a header of the
			   most bytes a pixel; the size named must show for any picture of that format) */
			printf("  (the probe refused it: \"%s\")\n", err);
			check(mw <= 16384 && mh <= 16384 && (int64_t)mw * mh <= MP_IMAGE_MAX_PIXELS, big[i],
			      "the size named from the probe is beyond the sides' or the pixels' limit");
		}
	}
	/* 2. within the limits */
	for (i = 0; i < (int)(sizeof(fine) / sizeof(fine[0])); i++) {
		img_hdr hd;
		int xw, xh;

		snprintf(path, sizeof(path), "%s/%s", dir, fine[i]);
		rc = mp_image_info_why(path, &w, &h, fmt, (int)sizeof(fmt), err, (int)sizeof(err));
		snprintf(d, sizeof(d), "rc %d, \"%s\"", rc, err);
		check(rc == 0 && !strstr(err, "höchstens"), fine[i], d);
		if (header_of(path, &hd, err, (int)sizeof(err)) == 0) {
			img_max_shown(&hd, &xw, &xh);
			snprintf(d, sizeof(d), "%d x %d shows, but its largest is %d x %d", w, h, xw, xh);
			check(xw == w && xh == h, fine[i], d);
		} else
			check(0, fine[i], "no header");
	}
	/* 3. random headers of every kind */
	for (i = 0; i < 4000; i++) {
		img_hdr hd;
		int k;

		memset(&hd, 0, sizeof(hd));
		hd.fmt = (int)(rnd() % 4u);       /* (IMG_JPEG ... : the module's own numbers, see below) */
		switch (hd.fmt) {
		case 0:
			hd.fmt = IMG_JPEG;
			hd.name = "JPEG";
			hd.ncomp = (int[]){ 1, 3, 4 }[rnd() % 3u];
			hd.comp = hd.ncomp >= 3 ? 3 : 1;
			hd.progressive = (int)(rnd() & 1u);
			for (k = 0; k < hd.ncomp; k++) {
				hd.hs[k] = k == 0 ? 1 + (int)(rnd() % 2u) : 1;
				hd.vs[k] = k == 0 ? 1 + (int)(rnd() % 2u) : 1;
			}
			hd.depth = 8;
			hd.orient = 1 + (int)(rnd() % 8u);
			break;
		case 1: {
			static const int colours[5] = { 0, 2, 3, 4, 6 }, comps[7] = { 1, 0, 3, 3, 2, 0, 4 };

			hd.fmt = IMG_PNG;
			hd.name = "PNG";
			hd.color = colours[rnd() % 5u];
			hd.depth = hd.color == 3 ? 8 : (rnd() & 1u) ? 16 : 8;
			hd.is16 = hd.depth == 16;
			hd.interlace = (int)(rnd() & 1u);
			hd.comp = comps[hd.color];
			hd.orient = 1;
			break;
		}
		case 2:
			hd.fmt = IMG_GIF;
			hd.name = "GIF";
			hd.comp = 4;
			hd.orient = 1;
			break;
		default:
			hd.fmt = IMG_BMP;
			hd.name = "BMP";
			hd.comp = (int[]){ 1, 3, 4 }[rnd() % 3u];
			hd.orient = 1;
			break;
		}
		hd.w = 16 + (int)(rnd() % 24000u);
		hd.h = 16 + (int)(rnd() % 24000u);
		if (!img_shown_ok(&hd))
			refused_random++;
		exact(&hd, "random header");
	}
	/* 4. the reason TEE sees for the 9000 x 9000 JPEG */
	snprintf(path, sizeof(path), "%s/jpeg420_9000x9000.jpg", dir);
	mp_image_info_why(path, &w, &h, fmt, (int)sizeof(fmt), err, (int)sizeof(err));
	snprintf(d, sizeof(d), "\"%s\"", err);
	check(!strcmp(err, "Bild zu groß (9000 x 9000; höchstens 8000 x 8000)"), "the 9000 x 9000 JPEG's reason", d);

	if (failed) {
		printf("MAXSIZE MAC FAILED: %d of %d checks\n", failed, checks);
		return 1;
	}
	printf("MAXSIZE MAC OK (%d checks: %d pictures beyond the limits name their largest size, exact to the pixel; "
	       "%d within show at their own; 4000 random headers of every kind, %d of them refused)\n", checks, named,
	       (int)(sizeof(fine) / sizeof(fine[0])), refused_random);
	return 0;
}
