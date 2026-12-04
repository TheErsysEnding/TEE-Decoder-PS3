/* test_reclaim.c - the picture module and the memory the player keeps (V0.0.2, the driver's check for node-2).

   On the PS3 the player keeps its picture block after a video for the next one (vdec.c: up to 146 MB at VP9 1440p),
   and the decoders' own memory stays the heap's - so a picture opened after a video found no pages for its decode
   (a 12 MP JPEG needs 24 MB, a progressive one 59 MB, an 8000 x 8000 JPEG 100 MB). The module now asks the app to give
   back what it keeps (mp_image_on_low_memory; the app hands it mp_player_give_back_memory) and tries once more.

   The Mac's mp_big_alloc holds to MP_SIM_BIG_MB (plat_mac.c) as the console holds to its memory; a block of KEPT_MB
   taken through mp_big_alloc stands for the player's picture block. The cases:
     1. without a hook: the photo's decode fails (the negative control: the limit bites), the kept block stays;
     2. with a hook that gives the kept block back: the decode works, the hook ran, the block is gone, and the pixels
        are those of the same decode without a limit (a hash of every byte);
     3. a hook that gives nothing back: the decode fails cleanly - the hook ran, a bounded number of times (once for
        each block that found no memory, never in a loop);
     4. a thumbnail (mp_image_thumb: decoded, then saved in the cache) after a new kept block, with the hook: made;
     5. the hook set back to NULL: a decode under the limit with nothing kept works, and with a kept block it fails
        again (the hook is really gone);
     6. nothing of the module's memory is left (img_mem_stats).
   Prints "RECLAIM MAC OK (...)" last, else "RECLAIM MAC FAILED: <why>" (exit 1). */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "mp_image.h"
#include "mp_plat.h"
#include "img_int.h"
#include "plat_mac.h"

#define KEPT_MB  90
#define LIMIT_MB 100

static void *kept;                        /* the stand-in for the player's picture block */
static int hook_calls;

static void give_back(void)
{
	hook_calls++;
	if (kept) {
		mp_big_free(kept);
		kept = NULL;
	}
}

static void give_nothing(void)
{
	hook_calls++;
}

static int failed;

static void fail(const char *what)
{
	printf("  FAIL %s\n", what);
	failed++;
}

static uint64_t hash(const mp_image *im)
{
	uint64_t h = 1469598103934665603ull;
	size_t i, n = (size_t)im->width * (size_t)im->height * 4u;

	for (i = 0; i < n; i++)
		h = (h ^ im->rgba[i]) * 1099511628211ull;
	return h ^ ((uint64_t)im->width << 32) ^ (uint64_t)im->height;
}

static int keep_block(void)
{
	kept = mp_big_alloc((size_t)KEPT_MB << 20);
	return kept != NULL;
}

int main(int argc, char **argv)
{
	const char *photo = argc > 1 ? argv[1] : NULL;
	char err[160], buf[64];
	mp_image ref, im;
	uint64_t want;
	int64_t live, peak, fails;
	int r;

	if (!photo) {
		printf("usage: test_reclaim <a 12 MP JPEG>\nRECLAIM MAC FAILED: no picture\n");
		return 1;
	}
	/* the simulator's environment: MP_SIM_DATA - the thumbnail cache of case 4 in a folder of the test's own */
	if (mp_sim_init(argc, argv) != 0) {
		printf("RECLAIM MAC FAILED: mp_sim_init\n");
		return 1;
	}
	/* the pixels without a limit (MP_SIM_BIG_MB is read at every call: set after this decode) */
	memset(&ref, 0, sizeof(ref));
	if (mp_image_load(photo, 1920, 1080, &ref, err, (int)sizeof(err)) != 0) {
		printf("RECLAIM MAC FAILED: the reference decode: %s\n", err);
		return 1;
	}
	want = hash(&ref);
	printf("reference: %d x %d (of %d x %d %s)\n", ref.width, ref.height, ref.src_width, ref.src_height, ref.format);
	mp_image_free(&ref);
	snprintf(buf, sizeof(buf), "%d", LIMIT_MB);
	setenv("MP_SIM_BIG_MB", buf, 1);

	/* 1. no hook: the limit bites */
	if (!keep_block())
		fail("1: the kept block of 90 MB could not be taken under the limit of 100 MB");
	memset(&im, 0, sizeof(im));
	r = mp_image_load(photo, 1920, 1080, &im, err, (int)sizeof(err));
	printf("1. no hook, %d MB kept of %d: %s\n", KEPT_MB, LIMIT_MB, r == 0 ? "decoded" : err);
	if (r == 0) {
		fail("1: decoded although only 10 MB were left - the limit does not bite, the test would prove nothing");
		mp_image_free(&im);
	}
	if (!kept)
		fail("1: the kept block went away without a hook");

	/* 2. the hook gives the block back */
	mp_image_on_low_memory(give_back);
	hook_calls = 0;
	memset(&im, 0, sizeof(im));
	r = mp_image_load(photo, 1920, 1080, &im, err, (int)sizeof(err));
	printf("2. hook giving back: %s, hook called %d time(s), kept block %s\n", r == 0 ? "decoded" : err, hook_calls,
	       kept ? "still there" : "given back");
	if (r != 0)
		fail("2: the decode failed with the hook");
	else if (hash(&im) != want)
		fail("2: the pixels differ from the decode without a limit");
	if (hook_calls < 1)
		fail("2: the hook was not called");
	if (kept)
		fail("2: the kept block is still there");
	if (r == 0)
		mp_image_free(&im);

	/* 3. a hook that gives nothing back: fails cleanly, bounded calls */
	if (!keep_block())
		fail("3: the kept block could not be taken again");
	mp_image_on_low_memory(give_nothing);
	hook_calls = 0;
	memset(&im, 0, sizeof(im));
	r = mp_image_load(photo, 1920, 1080, &im, err, (int)sizeof(err));
	printf("3. hook giving nothing: %s, hook called %d time(s)\n", r == 0 ? "decoded" : err, hook_calls);
	if (r == 0) {
		fail("3: decoded although nothing was given back");
		mp_image_free(&im);
	}
	if (hook_calls < 1 || hook_calls > 64)
		fail("3: the hook was called 0 or more than 64 times (a loop?)");

	/* 4. a thumbnail with the hook giving back */
	mp_image_on_low_memory(give_back);
	hook_calls = 0;
	memset(&im, 0, sizeof(im));
	r = mp_image_thumb(photo, 256, &im);
	printf("4. thumbnail with the hook: %s (%d x %d), hook called %d time(s), kept block %s\n",
	       r == 0 ? "made" : "failed", im.width, im.height, hook_calls, kept ? "still there" : "given back");
	if (r != 0)
		fail("4: the thumbnail failed with the hook");
	else
		mp_image_free(&im);
	if (hook_calls < 1 || kept)
		fail("4: the hook did not give the block back for the thumbnail");

	/* 5. the hook gone again */
	mp_image_on_low_memory(NULL);
	hook_calls = 0;
	memset(&im, 0, sizeof(im));
	r = mp_image_load(photo, 1920, 1080, &im, err, (int)sizeof(err));
	printf("5a. no hook, nothing kept: %s\n", r == 0 ? "decoded" : err);
	if (r != 0)
		fail("5a: a decode under the limit with nothing kept failed");
	else
		mp_image_free(&im);
	if (!keep_block())
		fail("5b: the kept block could not be taken again");
	memset(&im, 0, sizeof(im));
	r = mp_image_load(photo, 1920, 1080, &im, err, (int)sizeof(err));
	printf("5b. no hook, %d MB kept: %s, hook called %d time(s)\n", KEPT_MB, r == 0 ? "decoded" : err, hook_calls);
	if (r == 0) {
		fail("5b: decoded with the block kept and no hook");
		mp_image_free(&im);
	}
	if (hook_calls)
		fail("5b: the hook was called after it was set back to NULL");
	give_back();

	/* 6. nothing of the module's memory left */
	img_mem_stats(&live, &peak, &fails);
	printf("6. the module's memory: %lld bytes held, peak %lld MB, %lld allocations failed\n", (long long)live,
	       (long long)(peak >> 20), (long long)fails);
	if (live != 0)
		fail("6: the module still holds memory");
	if (fails < 3)
		fail("6: fewer failed allocations than the three failing cases made");
	if (failed) {
		printf("RECLAIM MAC FAILED: %d check(s)\n", failed);
		return 1;
	}
	printf("RECLAIM MAC OK (a 12 MP JPEG after %d MB kept of %d: fails without the hook, decodes the same pixels with "
	       "it; a hook that gives nothing: a clean failure; a thumbnail; the hook removed)\n", KEPT_MB, LIMIT_MB);
	return 0;
}
