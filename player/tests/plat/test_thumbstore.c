/* test_thumbstore.c - the viewer's placeholder without a decode of its own (V0.0.2, the driver's check for node-2).

   On the console a 12 MP photo's thumbnail cost the PPU almost what its fitted picture cost (1.8 s against 2.1 s), and
   the viewer made both for a picture whose thumbnail was not cached yet. Now the viewer takes the placeholder from the
   cache only (mp_image_thumb_cached) and makes the thumbnail from the fitted picture it decoded anyway
   (mp_image_thumb_store) - the gallery's card finds it in the cache then. Checked, in a data folder of its own:
     1. thumb_cached on a picture never seen: 0 (not there), nothing decoded (the module's memory peak stays below a
        megabyte - a 12 MP decode takes 24 MB) and quickly;
     2. thumb_store from the fitted picture (mp_image_load into 1920 x 1080): 0 (made); thumb_cached then: 1, the size
        mp_image_thumb gives, and pixels close to mp_image_thumb's own (made from the file, in another data folder):
        PSNR at least 35 dB; mp_image_thumb itself then serves it from the cache (1);
     3. thumb_store again: 1 (there already); from a picture smaller than the thumbnail: < 0; with the module held
        (a video plays): < 0 and nothing written;
     4. the turned photo (EXIF 6): the stored thumbnail upright, the size of mp_image_thumb's;
     5. nothing of the module's memory left.
   Prints "THUMBSTORE MAC OK (...)" last, else "THUMBSTORE MAC FAILED: <why>" (exit 1). */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "mp_image.h"
#include "mp_plat.h"
#include "img_int.h"
#include "plat_mac.h"
#include "mp_image_more.h"

#define S 352                             /* a thumbnail's size as the gallery asks for a 4:3 photo */

static int failed, checks;

static void check(int ok, const char *what)
{
	checks++;
	if (!ok) {
		failed++;
		printf("  FAIL %s\n", what);
	}
}

static double psnr(const mp_image *a, const mp_image *b)
{
	double se = 0.0;
	size_t i, n;

	if (a->width != b->width || a->height != b->height)
		return 0.0;
	n = (size_t)a->width * (size_t)a->height * 4u;
	for (i = 0; i < n; i++) {
		const double d = (double)a->rgba[i] - (double)b->rgba[i];

		se += d * d;
	}
	return se == 0.0 ? 99.0 : 10.0 * log10(255.0 * 255.0 / (se / (double)n));
}

/* mp_image_thumb's own thumbnail, made in a data folder of its own (MP_SIM_DATA is read by mp_sim_init only: the
   folder is set through the cache file's name instead - a second process would be cleaner; here: the cache entry
   of the first is removed before) */
static int direct_thumb(const char *path, mp_image *out)
{
	char file[1200];

	if (img_thumb_file(path, S, file, (int)sizeof(file)) == 0)
		remove(file);
	return mp_image_thumb_why(path, S, out, NULL, 0);
}

static void one(const char *path, const char *what)
{
	mp_image t, fit, d, small;
	int64_t live, peak, fails, t0;
	char err[160], line[256];
	int rc;

	/* 1. not there: 0, nothing decoded */
	img_mem_peak_reset();
	t0 = mp_time_us();
	memset(&t, 0, sizeof(t));
	rc = mp_image_thumb_cached(path, S, &t, err, (int)sizeof(err));
	img_mem_stats(&live, &peak, &fails);
	snprintf(line, sizeof(line), "%s: thumb_cached before any: rc %d (0 wanted), peak %lld KB, %lld us", what, rc,
	         (long long)(peak >> 10), (long long)(mp_time_us() - t0));
	printf("%s\n", line);
	check(rc == 0 && peak < (1 << 20), line);
	if (rc > 0)
		mp_image_free(&t);
	/* 2. the fitted picture makes it */
	memset(&fit, 0, sizeof(fit));
	rc = mp_image_load(path, 1920, 1080, &fit, err, (int)sizeof(err));
	check(rc == 0, "the fitted picture decodes");
	if (rc != 0)
		return;
	rc = mp_image_thumb_store(path, S, &fit);
	snprintf(line, sizeof(line), "%s: thumb_store from the fitted %d x %d: rc %d (0 wanted)", what, fit.width,
	         fit.height, rc);
	printf("%s\n", line);
	check(rc == 0, line);
	memset(&t, 0, sizeof(t));
	rc = mp_image_thumb_cached(path, S, &t, err, (int)sizeof(err));
	check(rc == 1, "thumb_cached after the store: 1");
	/* against mp_image_thumb's own, made from the file */
	memset(&d, 0, sizeof(d));
	{
		mp_image keep = t;                /* (direct_thumb removes the cache file the store wrote) */

		rc = direct_thumb(path, &d);
		snprintf(line, sizeof(line), "%s: stored %d x %d (of %d x %d %s), mp_image_thumb's %d x %d: PSNR %.1f dB", what,
		         keep.width, keep.height, keep.src_width, keep.src_height, keep.format, d.width, d.height,
		         psnr(&keep, &d));
		printf("%s\n", line);
		check(rc == 0 && keep.width == d.width && keep.height == d.height && keep.src_width == d.src_width &&
		      keep.src_height == d.src_height && !strcmp(keep.format, d.format) && psnr(&keep, &d) >= 35.0, line);
		mp_image_free(&keep);
		mp_image_free(&d);
	}
	/* the store again (the direct one is in the cache now): 1; mp_image_thumb from the cache: 1 */
	rc = mp_image_thumb_store(path, S, &fit);
	check(rc == 1, "thumb_store when the cache has it: 1");
	memset(&d, 0, sizeof(d));
	rc = mp_image_thumb_why(path, S, &d, NULL, 0);
	check(rc == 1, "mp_image_thumb then from the cache: 1");
	if (rc >= 0)
		mp_image_free(&d);
	/* 3. a picture smaller than the thumbnail: refused; held: refused, nothing written */
	small = fit;
	small.width = 100;
	small.height = 75;
	{
		char file[1200];

		if (img_thumb_file(path, S, file, (int)sizeof(file)) == 0)
			remove(file);
		check(mp_image_thumb_store(path, S, &small) < 0, "thumb_store from a picture smaller than the thumbnail: < 0");
		mp_image_hold(1);
		check(mp_image_thumb_store(path, S, &fit) < 0, "thumb_store while held: < 0");
		mp_image_hold(0);
		memset(&t, 0, sizeof(t));
		rc = mp_image_thumb_cached(path, S, &t, err, (int)sizeof(err));
		check(rc == 0, "nothing written by the refused stores");
		if (rc > 0)
			mp_image_free(&t);
	}
	mp_image_free(&fit);
}

int main(int argc, char **argv)
{
	const char *dir = argc > 1 ? argv[1] : NULL;
	char p1[1024], p2[1024];
	int64_t live, peak, fails;

	if (!dir) {
		printf("usage: test_thumbstore <the test pictures' folder>\nTHUMBSTORE MAC FAILED: no folder\n");
		return 1;
	}
	if (mp_sim_init(argc, argv) != 0) {
		printf("THUMBSTORE MAC FAILED: mp_sim_init\n");
		return 1;
	}
	snprintf(p1, sizeof(p1), "%s/photo_12mp.jpg", dir);
	snprintf(p2, sizeof(p2), "%s/photo_12mp_o6.jpg", dir);
	one(p1, "12 MP photo");
	one(p2, "12 MP photo, EXIF 6");
	img_mem_stats(&live, &peak, &fails);
	check(live == 0, "nothing of the module's memory left");
	if (failed) {
		printf("THUMBSTORE MAC FAILED: %d of %d checks\n", failed, checks);
		return 1;
	}
	printf("THUMBSTORE MAC OK (%d checks: the placeholder from the cache only - nothing decoded when it is not there; "
	       "the thumbnail made from the fitted picture as mp_image_thumb makes it, upright, PSNR >= 35 dB; refused when "
	       "held or too small)\n", checks);
	return 0;
}
