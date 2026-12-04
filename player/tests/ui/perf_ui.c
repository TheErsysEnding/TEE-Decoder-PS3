/* perf_ui.c - G3 of leaf 1.7: what building a frame's draw list costs the UI, screen by screen. The simulator's
   platform (plat_mac.c: the virtual clock, the script) and renderer (render_soft.c, which rasterizes only for a
   screenshot - none here), the UI and its test double of the player, and this main instead of the simulator's: the
   app's loop of src/app/app_main.c (input, update, draw, mp_r_end) with the draw - ui_frame_draw, every call into
   the renderer's core that builds the list - timed on the Mac's real clock (CLOCK_MONOTONIC_RAW). The renderer's
   counters give each frame's quads and whether any was dropped. The start screen lasts 1.6 s: it is started again
   until it has had its 600 frames (ui_nav_replace), then the app goes on to home.

   V0.0.2 (leaf 2.4): the gallery is measured tab by tab - "gallery-videos", "gallery-music", "gallery-pictures" and
   "gallery-500" for a folder of 500 or more items (the fixture's "Viele Clips") -, home with the music's mini bar as
   "home-music" (perf_key). Leaf 2.7: "gallery-500-pictures" for a folder of 500 or more pictures (their thumbnails),
   the picture viewer as "viewer" (fitted) and "viewer-zoom" (zoomed: its state names the view's place); at the end
   a line of the pictures' figures (ui_pics_get_stats, mp_image_guard_hits):
     PICS <thumbnail textures at once, most> <of> <viewer textures at once, most> <their KB> <both, most>
          <thumbnails made> <from the cache> <failed> <viewer decodes> <the longest frame's texture making, us>
          <decodes tried on the UI thread>

   Output, one line a screen ("<name>+" for the frames of a screen change): PERF <screen> <frames> <median us>
   <p95 us> <max us> <max quads> <dropped quads> and, for the RSX's fill work, the megapixels each fragment program
   shades in the screen's 300th frame (FILL SHAPE RGBA A8 SDF YUV, at 1920 x 1080); tests/ui/perf.mjs judges them.
   Run with the script scripts/perf.txt and FAKE_PLAYER_STATIC=1 (the test double makes its one picture once: its
   cost is no draw list's). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "mp_audio.h"
#include "mp_image_more.h"
#include "mp_library.h"
#include "mp_plat.h"
#include "mp_render.h"
#include "plat_mac.h"
#include "rinternal.h"
#include "ui.h"

#define MAXS   24
#define MAXF   8192
#define START_FRAMES 600

typedef struct {
	char name[48];
	int n, max_quads, dropped;
	long fill[MP_PROG_COUNT];             /* the pixels each program shades in the screen's 300th frame (the RSX's
	                                         fill work: the soft renderer counts what the fragment programs would run on) */
	double us[MAXF];
} stat_t;

static stat_t st[MAXS];
static int nst;

static double real_us(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC_RAW, &ts);
	return (double)ts.tv_sec * 1e6 + (double)ts.tv_nsec / 1e3;
}

static stat_t *stat_of(const char *name)
{
	int i;

	for (i = 0; i < nst; i++)
		if (!strcmp(st[i].name, name))
			return &st[i];
	if (nst == MAXS)
		return NULL;
	snprintf(st[nst].name, sizeof(st[nst].name), "%s", name);
	return &st[nst++];
}

/* the key a frame's time is counted under: the screen's name, the gallery's tab (or its folder of 500 items), home
   with the mini bar of the music, the viewer fitted or zoomed */
static void perf_key(char *key, size_t len)
{
	static const char *const kn[MP_LIB_KINDS] = { "videos", "music", "pictures" };
	const char *name = ui_screen_name();
	const int busy = ui_nav_busy();

	if (!busy && !strcmp(name, "gallery")) {
		char rel[8], focus[8];
		int kind = MP_LIB_VIDEO;
		const int n = scr_gallery_peek(&kind, rel, (int)sizeof(rel), focus, (int)sizeof(focus));

		if (n >= 500)
			snprintf(key, len, "gallery-500%s", kind == MP_LIB_PICTURES ? "-pictures" : "");
		else
			snprintf(key, len, "gallery-%s", kind >= 0 && kind < MP_LIB_KINDS ? kn[kind] : "?");
	} else if (!busy && !strcmp(name, "viewer")) {
		char st[256] = "";
		const ui_screen *t = ui_nav_top();

		if (t && t->state)
			t->state(st, (int)sizeof(st));
		snprintf(key, len, "viewer%s", strstr(st, "% at ") ? "-zoom" : "");
	} else if (!busy && !strcmp(name, "home") && ui_music_active())
		snprintf(key, len, "home-music");
	else
		snprintf(key, len, "%s%s", name, busy ? "+" : "");
}

static int cmp_d(const void *a, const void *b)
{
	const double x = *(const double *)a, y = *(const double *)b;

	return x < y ? -1 : x > y;
}

int main(int argc, char **argv)
{
	int i, start_frames = 0;
	ui_pics_stats ps;

	if (mp_sim_init(argc, argv) != 0) {
		mp_sim_finish("FAILED", 2);
		return 2;
	}
	if (mp_render_init() != 0) {
		mp_sim_finish("FAILED", 1);
		return 1;
	}
	mp_audio_init();
	mp_library_start();                   /* (as mp_main) */
	ui_init();
	while (!ui_should_quit()) {
		char key[64];
		mp_rstats rs;
		double t0, t1;
		stat_t *s;

		ui_frame_input();
		ui_frame_update();
		if (!strcmp(ui_screen_name(), "home") && start_frames < START_FRAMES && !ui_nav_busy())
			ui_nav_replace(&scr_start, "perf_ui: the start screen again");
		perf_key(key, sizeof(key));
		mp_r_begin(ui_frame_clear());
		t0 = real_us();
		ui_frame_draw();
		t1 = real_us();
		ui_frame_end(mp_r_end());
		mp_r_stats(&rs);
		{
			/* 2 ms of real time a frame, outside the timing: the UI's worker (folders, probes) works in real time and
			   must keep up with the virtual clock as it would with the console's 16.7 ms frames */
			const struct timespec pause = { 0, 2000000 };

			nanosleep(&pause, NULL);
		}
		if (!strcmp(key, "start"))
			start_frames++;
		if ((s = stat_of(key)) != NULL) {
			if (s->n == 300) {
				int w, h;

				mp_soft_frame(&w, &h);    /* (rasterizes the frame just ended - outside the timing) */
				mp_soft_fill(s->fill);
			}
			if (s->n < MAXF)
				s->us[s->n++] = t1 - t0;
			if (rs.quads > s->max_quads)
				s->max_quads = rs.quads;
			s->dropped += rs.dropped;
		}
	}
	ui_pics_get_stats(&ps);               /* (before the shutdown frees the pictures) */
	ui_shutdown();
	mp_library_stop();
	mp_audio_shutdown();
	mp_render_shutdown();
	mp_sim_finish("OK", 0);
	for (i = 0; i < nst; i++) {
		stat_t *s = &st[i];

		qsort(s->us, (size_t)s->n, sizeof(double), cmp_d);
		printf("PERF %s %d %.1f %.1f %.1f %d %d %.2f %.2f %.2f %.2f %.2f %.2f\n", s->name, s->n,
		       s->n ? s->us[s->n / 2] : 0.0, s->n ? s->us[(s->n * 95) / 100] : 0.0, s->n ? s->us[s->n - 1] : 0.0,
		       s->max_quads, s->dropped, s->fill[MP_PROG_FILL] / 1e6, s->fill[MP_PROG_SHAPE] / 1e6,
		       s->fill[MP_PROG_RGBA] / 1e6, s->fill[MP_PROG_A8] / 1e6, s->fill[MP_PROG_SDF] / 1e6,
		       s->fill[MP_PROG_YUV] / 1e6);
	}
	printf("PICS %d %d %d %lld %d %d %d %d %d %d %d\n", ps.thumb_tex_max, ps.thumb_tex_cap, ps.view_tex_max,
	       (long long)(ps.view_bytes_max / 1024), ps.tex_max, ps.thumbs_made, ps.thumbs_cached, ps.thumbs_failed,
	       ps.view_decodes, ps.upload_us_max, mp_image_guard_hits());
	return 0;
}
