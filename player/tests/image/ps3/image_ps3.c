/* image_ps3.c - leaf 2.6, gate G4: the PS3 test program (mp_main) of the picture module (src/image), run in RPCS3 by
   tests/image/rpcs3_image.sh, built by player/ps3/Makefile from the platform (src/plat/ps3: main.c, plat_ps3.c), the
   module, img_md5.c and this file - no renderer, no sound (the stand-ins below). Integer code only.

   The script puts mkimages.sh's pictures into /dev_hdd0/TEE_mediaplayer/bilder/imgtest (not /dev_hdd0/tmp: RPCS3
   empties it at its boot) and takes away the thumbnail cache (<mp_data_dir()>/thumbs) before the boot. The program
     1. checks its MD5 against the RFC's test values (MD5SELF);
     2. reads every picture's header (INFO lines) and decodes every job of img_jobs.h - the same list as img_test's md5
        mode on the Mac - writing one JOB line each (outcome, size, the MD5 of the RGBA, the reason): the script
        compares them with the Mac's, line for line; a MEM line each with the time, the module's peak (its own
        accounting, img_mem_stats), its estimate (img_need_bytes) and, for the big ones, what lv2 says the process
        took (sys_memory_get_user_memory_size before the decode and its lowest during it, read every millisecond by a
        thread of its own);
     3. times the 12-megapixel photo: three decodes into 1920 x 1080, two into 256 x 256 (TIME lines);
     4. makes thumbnails (mp_image_thumb, 256): made, then served from the cache with the same pixels (THUMB lines);
     5. runs three threads at once under a budget for two (the decodes' shares found by sysThreadGetId): every
        result the same, the peak within the budget (SHARES);
     6. checks that the module holds nothing afterwards (LEAK).
   Every line goes to the log and to <mp_data_dir()>/imgtest.txt (written at the end: the log's ring may drop lines
   when it is full). A failed check logs "IMGPS3 FAULT <what>"; the end: "IMGPS3 DONE checks=<n> failed=<n>" (mp_main
   returns 0 only when none failed). */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <ppu-lv2.h>
#include <ppu-types.h>

#include "img_int.h"
#include "img_jobs.h"
#include "img_md5.h"
#include "mp_audio.h"
#include "mp_image.h"
#include "mp_plat.h"
#include "mp_render.h"

#define PICS       "/dev_hdd0/TEE_mediaplayer/bilder/imgtest"
#define OUT_CAP    (512 * 1024)
#define PHOTO      "photo_12mp.jpg"

/* ---- no renderer, no sound: what main.c calls ----------------------------------------------------------------------- */
int mp_render_init(void)
{
	return 0;
}

void mp_render_shutdown(void)
{
}

void mp_render_display_size(int *w, int *h)
{
	if (w)
		*w = 1920;
	if (h)
		*h = 1080;
}

double mp_r_refresh_hz(void)
{
	return 60000.0 / 1001.0;
}

int mp_audio_init(void)
{
	return 0;
}

void mp_audio_shutdown(void)
{
}

/* ---- the lines -------------------------------------------------------------------------------------------------- */
static char *out_buf;
static int out_len, n_checks, n_failed;

static void say(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void say(const char *fmt, ...)
{
	char line[1024];
	va_list ap;
	int n;

	va_start(ap, fmt);
	n = vsnprintf(line, sizeof(line), fmt, ap);
	va_end(ap);
	if (n < 0)
		return;
	if (n >= (int)sizeof(line))
		n = (int)sizeof(line) - 1;
	mp_log("IMGPS3 %s", line);
	if (out_buf && out_len + n + 2 < OUT_CAP) {
		memcpy(out_buf + out_len, line, (size_t)n);
		out_len += n;
		out_buf[out_len++] = '\n';
	}
}

static void check(int ok, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void check(int ok, const char *fmt, ...)
{
	char what[512];
	va_list ap;

	n_checks++;
	if (ok)
		return;
	n_failed++;
	va_start(ap, fmt);
	vsnprintf(what, sizeof(what), fmt, ap);
	va_end(ap);
	say("FAULT %s", what);
}

/* ---- lv2: the process's free user memory ---------------------------------------------------------------------- */
LV2_SYSCALL lv2_user_memory(uint32_t *info)
{
	lv2syscall1(352, (u64)(uintptr_t)info);
	return_to_user_prog(s32);
}

static int64_t lv2_free(void)
{
	uint32_t info[2] __attribute__((aligned(8))) = { 0, 0 };   /* total, available */

	if (lv2_user_memory(info) != 0)
		return -1;
	return (int64_t)info[1];
}

/* a thread reading it every millisecond while a decode runs: the lowest */
static int samp_run, samp_ready;
static int64_t samp_min;

static void sampler(void *arg)
{
	(void)arg;
	while (__atomic_load_n(&samp_run, __ATOMIC_ACQUIRE)) {
		const int64_t f = lv2_free();

		if (f >= 0 && (samp_min < 0 || f < samp_min))
			samp_min = f;
		__atomic_store_n(&samp_ready, 1, __ATOMIC_RELEASE);
		mp_sleep_us(1000);
	}
}

/* ---- one decode ------------------------------------------------------------------------------------------------- */
static void path_of(char *out, size_t n, const char *name)
{
	snprintf(out, n, "%s/%s", PICS, name);
}

/* the estimate as mp_image_load works it out (-1: none) */
static int64_t need_of(const char *path, int bw, int bh)
{
	img_reader rd;
	img_hdr h;
	char why[160];
	int64_t need = -1;

	if (img_rd_open(&rd, path, IMG_INFO_BLOCK) != 0)
		return -1;
	if (img_probe(&rd, &h, why, (int)sizeof(why)) == 0) {
		const int ow = h.orient >= 5 ? h.h : h.w, oh = h.orient >= 5 ? h.w : h.h;
		int tw, th;

		img_fit(ow, oh, bw, bh, &tw, &th);
		need = img_need_bytes(&h, h.orient >= 5 ? th : tw, h.orient >= 5 ? tw : th);
	}
	img_rd_close(&rd);
	return need;
}

static void run_job(const img_job *j)
{
	const int bw = j->bw ? j->bw : IMG_MAX_SIDE, bh = j->bh ? j->bh : IMG_MAX_SIDE;
	char path[300], err[160], md5[33];
	mp_thread *st = NULL;
	mp_image img;
	int64_t live0, peak, need, t0, t1, before = -1;
	int rc;

	path_of(path, sizeof(path), j->name);
	need = need_of(path, bw, bh);
	if (j->kind == 1) {
		samp_min = -1;
		__atomic_store_n(&samp_ready, 0, __ATOMIC_RELAXED);
		__atomic_store_n(&samp_run, 1, __ATOMIC_RELEASE);
		st = mp_thread_start(sampler, NULL, MP_PRIO_UI, 64 * 1024, "imgsamp");
		while (st && !__atomic_load_n(&samp_ready, __ATOMIC_ACQUIRE))
			mp_sleep_us(500);
		before = lv2_free();
	}
	img_mem_stats(&live0, NULL, NULL);
	img_mem_peak_reset();
	t0 = mp_time_us();
	rc = mp_image_load(path, bw, bh, &img, err, (int)sizeof(err));
	t1 = mp_time_us();
	img_mem_stats(NULL, &peak, NULL);
	if (st) {
		__atomic_store_n(&samp_run, 0, __ATOMIC_RELEASE);
		mp_thread_join(st);
	}
	if (rc == 0)
		img_md5_hex(img.rgba, (size_t)img.width * img.height * 4, md5);
	else
		snprintf(md5, sizeof(md5), "-");
	say("JOB %s box=%dx%d rc=%d size=%dx%d src=%dx%d fmt=%s md5=%s why=%s", j->name, j->bw, j->bh, rc, img.width,
	    img.height, img.src_width, img.src_height, img.format[0] ? img.format : "-", md5, rc ? err : "-");
	say("MEM %s box=%dx%d ms=%lld peak=%lld need=%lld lv2=%lld px=%lld", j->name, j->bw, j->bh,
	    (long long)((t1 - t0) / 1000), (long long)(peak - live0), (long long)need,
	    (long long)(before >= 0 && samp_min >= 0 ? before - samp_min : -1),
	    (long long)img.src_width * img.src_height);
	if (j->kind == 2)
		check(rc != 0 && err[0], "%s: decoded, the list says refused", j->name);
	if (j->kind != 2 && strncmp(j->name, "corrupt", 7) && strncmp(j->name, "trunc", 5))
		check(rc == 0, "%s @%dx%d: refused (%s)", j->name, j->bw, j->bh, err);
	if (rc == 0 && need >= 0)
		check(peak - live0 <= need, "%s @%dx%d: peak %lld above the estimate %lld", j->name, j->bw, j->bh,
		      (long long)(peak - live0), (long long)need);
	mp_image_free(&img);
}

/* ---- the MD5 against RFC 1321's values ---------------------------------------------------------------------------- */
static void md5_self(void)
{
	static const char *in[3] = { "", "abc", "12345678901234567890123456789012345678901234567890123456789012345678901234567890" };
	static const char *want[3] = { "d41d8cd98f00b204e9800998ecf8427e", "900150983cd24fb0d6963f7d28e17f72",
	                               "57edf4a22be3c955ac49da2e2107b67a" };
	char got[33];
	int i, ok = 1;

	for (i = 0; i < 3; i++) {
		img_md5_hex((const uint8_t *)in[i], strlen(in[i]), got);
		if (strcmp(got, want[i]))
			ok = 0;
	}
	check(ok, "MD5 differs from RFC 1321's test values");
	say("MD5SELF %s", ok ? "ok" : "WRONG");
}

/* ---- the headers ------------------------------------------------------------------------------------------------- */
static void infos(void)
{
	int i, k;

	for (i = 0; i < IMG_JOBS; i++) {
		char path[300], fmt[16];
		int w = 0, h = 0, rc;

		for (k = 0; k < i; k++)
			if (!strcmp(img_jobs[k].name, img_jobs[i].name))
				break;
		if (k < i)
			continue;                    /* (once a picture) */
		path_of(path, sizeof(path), img_jobs[i].name);
		rc = mp_image_info(path, &w, &h, fmt, (int)sizeof(fmt));
		say("INFO %s rc=%d size=%dx%d fmt=%s", img_jobs[i].name, rc, w, h, fmt[0] ? fmt : "-");
	}
}

/* ---- the 12-megapixel photo's times ---------------------------------------------------------------------------------- */
static void photo_times(void)
{
	static const int boxes[5][2] = { { 1920, 1080 }, { 1920, 1080 }, { 1920, 1080 }, { 256, 256 }, { 256, 256 } };
	char path[300], err[160];
	int i;

	path_of(path, sizeof(path), PHOTO);
	for (i = 0; i < 5; i++) {
		mp_image img;
		int64_t t0 = mp_time_us(), t1;
		int rc = mp_image_load(path, boxes[i][0], boxes[i][1], &img, err, (int)sizeof(err));

		t1 = mp_time_us();
		check(rc == 0, "%s into %dx%d: %s", PHOTO, boxes[i][0], boxes[i][1], err);
		say("TIME %s box=%dx%d run=%d ms=%lld size=%dx%d", PHOTO, boxes[i][0], boxes[i][1], i + 1,
		    (long long)((t1 - t0) / 1000), img.width, img.height);
		mp_image_free(&img);
	}
}

/* ---- thumbnails ------------------------------------------------------------------------------------------------- */
static int same(const mp_image *a, const mp_image *b)
{
	return a->width == b->width && a->height == b->height && a->rgba && b->rgba &&
	       !memcmp(a->rgba, b->rgba, (size_t)a->width * a->height * 4);
}

static void thumbs(void)
{
	static const char *names[4] = { "png_rgba_640x480.png", "jpeg420_1920x1080.jpg", "exif_o6_II.jpg", PHOTO };
	int i, hits0, made0, hits1, made1, rem;

	img_thumb_stats(&hits0, &made0, &rem);
	for (i = 0; i < 4; i++) {
		char path[300], file[1200], md5[33];
		mp_image a, b;
		int64_t t0, t1, t2;
		int ra, rb, sz = 0;

		path_of(path, sizeof(path), names[i]);
		t0 = mp_time_us();
		ra = mp_image_thumb(path, 256, &a);
		t1 = mp_time_us();
		rb = mp_image_thumb(path, 256, &b);
		t2 = mp_time_us();
		img_thumb_file(path, 256, file, (int)sizeof(file));
		{
			mp_file *f = mp_fopen(file);

			if (f) {
				sz = (int)mp_fsize(f);
				mp_fclose(f);
			}
		}
		check(ra == 0 && rb == 0 && same(&a, &b), "thumbnail of %s: %d %d, the cached one %s", names[i], ra, rb,
		      ra == 0 && rb == 0 ? "differs" : "missing");
		check(sz > 0, "thumbnail of %s: no cache file %s", names[i], file);
		if (ra == 0)
			img_md5_hex(a.rgba, (size_t)a.width * a.height * 4, md5);
		else
			snprintf(md5, sizeof(md5), "-");
		say("THUMB %s size=%dx%d made_ms=%lld cached_ms=%lld file=%d md5=%s", names[i], a.width, a.height,
		    (long long)((t1 - t0) / 1000), (long long)((t2 - t1) / 1000), sz, md5);
		mp_image_free(&a);
		mp_image_free(&b);
	}
	img_thumb_stats(&hits1, &made1, &rem);
	check(made1 - made0 == 4 && hits1 - hits0 == 4, "thumbnails: %d made, %d from the cache (want 4, 4)",
	      made1 - made0, hits1 - hits0);
}

/* ---- three threads at once under a budget for two ------------------------------------------------------------- */
typedef struct {
	char path[300];
	mp_image ref;
	int bad;
} share_job;

static void share_worker(void *arg)
{
	share_job *j = (share_job *)arg;
	char err[160];
	mp_image a;
	int k;

	for (k = 0; k < 3; k++) {
		if (mp_image_load(j->path, 256, 256, &a, err, (int)sizeof(err)) != 0 || !same(&a, &j->ref))
			__atomic_add_fetch(&j->bad, 1, __ATOMIC_RELAXED);
		mp_image_free(&a);
	}
}

static void shares(void)
{
	share_job job;
	mp_thread *th[3];
	char err[160];
	int64_t need, live0, peak, budget;
	int i, rc;

	memset(&job, 0, sizeof(job));
	path_of(job.path, sizeof(job.path), "jpeg420_1920x1080.jpg");
	rc = mp_image_load(job.path, 256, 256, &job.ref, err, (int)sizeof(err));
	need = need_of(job.path, 256, 256);
	check(rc == 0 && need > 0, "shares: the picture does not decode (%s)", err);
	if (rc != 0 || need <= 0)
		return;
	budget = need * 2 + need / 2;
	img_set_budget(budget);
	img_mem_stats(&live0, NULL, NULL);
	img_mem_peak_reset();
	for (i = 0; i < 3; i++)
		th[i] = mp_thread_start(share_worker, &job, MP_PRIO_LOW, 256 * 1024, "imgshare");
	for (i = 0; i < 3; i++)
		if (th[i])
			mp_thread_join(th[i]);
		else
			job.bad += 3;
	img_mem_stats(NULL, &peak, NULL);
	img_set_budget(0);
	check(job.bad == 0, "shares: %d of 9 decodes on three threads wrong or refused", job.bad);
	check(peak - live0 <= budget + 3 * img_mem_footprint(IMG_READ_BLOCK) + (1 << 20), "shares: %lld bytes at once, the "
	      "budget %lld", (long long)(peak - live0), (long long)budget);
	say("SHARES threads=3 decodes=9 bad=%d need=%lld budget=%lld peak=%lld", job.bad, (long long)need,
	    (long long)budget, (long long)(peak - live0));
	mp_image_free(&job.ref);
}

/* ---- main ------------------------------------------------------------------------------------------------------- */
int mp_main(int argc, char **argv)
{
	char file[400];
	int64_t live, t0 = mp_time_us();
	int i;

	(void)argc;
	(void)argv;
	out_buf = (char *)malloc(OUT_CAP);
	say("START pics=%s data=%s jobs=%d max_pixels=%lld budget=%lld lv2_free=%lld", PICS, mp_data_dir(), IMG_JOBS,
	    (long long)IMG_JOBS_MAX_PIXELS, (long long)img_budget(), (long long)lv2_free());
	img_set_max_pixels(IMG_JOBS_MAX_PIXELS);
	md5_self();
	infos();
	for (i = 0; i < IMG_JOBS; i++)
		run_job(&img_jobs[i]);
	photo_times();
	thumbs();
	shares();
	img_mem_stats(&live, NULL, NULL);
	check(live == 0, "the module still holds %lld bytes", (long long)live);
	say("LEAK live=%lld lv2_free=%lld", (long long)live, (long long)lv2_free());
	say("DONE checks=%d failed=%d seconds=%lld", n_checks, n_failed, (long long)((mp_time_us() - t0) / 1000000));
	snprintf(file, sizeof(file), "%s/imgtest.txt", mp_data_dir());
	if (out_buf && mp_save_file(file, out_buf, out_len) != 0)
		mp_log("IMGPS3 could not write %s", file);
	free(out_buf);
	out_buf = NULL;
	return n_failed ? 1 : 0;
}
