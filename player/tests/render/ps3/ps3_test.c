/* ps3_test.c - the renderer's PS3 test program (PSL1GHT): draws the test scenes of tests/render/scenes.c through
   src/plat/ps3/render_rsx.c and saves each frame as read back from the display buffer, for the comparison with the
   Mac's (rpcs3_scene.sh). Also times the draw list: 1000 quads built (PPU time, the frame not drawn by the PPU) and
   the flip intervals of 120 frames of the design scene.

   Output in /dev_hdd0/tmp/teemp/render: <scene>-<w>x<h>.bmp and log.txt, whose last line is
   "RENDER RUN END: OK" (or FAILED: why). It ends by itself after the scenes (about 5 s) - it waits for the RSX to be
   idle first (TEE's rule: no app end while the RSX works).

   The few mp_plat.h functions the renderer needs are here (the player's are src/plat/ps3/plat_ps3.c, leaf 1.5's):
   mp_time_us (the system time) and mp_log (the log file and the TTY). */
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include <ppu-types.h>
#include <lv2/systime.h>
#include <sys/file.h>
#include <sys/thread.h>

#include "mp_font.h"
#include "mp_plat.h"
#include "mp_render.h"
#include "rinternal.h"
#include "scenes.h"

#define DIR "/dev_hdd0/tmp/teemp/render"

static FILE *logfile;

int64_t mp_time_us(void)
{
	return (int64_t)sysGetSystemTime();
}

void mp_log(const char *fmt, ...)
{
	char line[512];
	va_list ap;

	va_start(ap, fmt);
	vsnprintf(line, sizeof(line), fmt, ap);
	va_end(ap);
	printf("%s\n", line);
	if (logfile) {
		fprintf(logfile, "%s\n", line);
		fflush(logfile);
	}
}

/* 1000 quads of the kinds a screen has: text-like SDF quads, rounded cards, plain rectangles, soft shadows */
static void thousand(void)
{
	int i;

	for (i = 0; i < 1000; i++) {
		const float x = (float)(i % 40) * 46.0f, y = (float)(i / 40) * 40.0f;
		mp_rect r = { x, y, 40.0f, 32.0f };

		switch (i % 4) {
		case 0:
		case 1: {
			mp_rect g = { x, y, 20.0f, 28.0f };

			mp_text_draw(MP_FONT_REGULAR, 28.0f, g.x, g.y + 24.0f, 0xF4F7FBFFu, "a");
			break;
		}
		case 2: mp_r_rect(r, 8.0f, 0x151E33FFu, 0x1B2540FFu); break;
		default: mp_r_rect_soft(r, 8.0f, 6.0f, 0x00000060u); break;
		}
	}
}

int main(void)
{
	char path[160];
	void *base;
	uint32_t size;
	int w = 0, h = 0, s, k, id, failed = 0;
	int64_t t0, best = 1 << 30, sum = 0, last, gap_min = 1 << 30, gap_max = 0;

	sysLv2FsMkdir("/dev_hdd0/tmp", 0777);
	sysLv2FsMkdir("/dev_hdd0/tmp/teemp", 0777);
	sysLv2FsMkdir(DIR, 0777);
	logfile = fopen(DIR "/log.txt", "w");
	mp_log("TEE Media Player renderer test (render_rsx.c)");
	if (mp_render_init() != 0) {
		mp_log("RENDER RUN END: FAILED (mp_render_init)");
		return 1;
	}
	mp_render_display_size(&w, &h);
	mp_log("display %d x %d, %.3f Hz", w, h, mp_r_refresh_hz());
	if (mp_font_init() != 0 || scene_setup() != 0) {
		mp_log("RENDER RUN END: FAILED (fonts or scene textures)");
		mp_render_shutdown();
		return 1;
	}
	scene_picture_memory(&base, &size);
	id = mp_r_register_memory(base, size);
	mp_log("picture block %p (%u KB) registered: id %d", base, (unsigned)(size / 1024), id);
	if (id < 0)
		failed = 1;
	/* every scene twice: drawn a batch a draw (as the player draws) -> <scene>-<w>x<h>-batched.bmp, and a quad a draw
	   -> <scene>-<w>x<h>.bmp (RPCS3 blends quads overlapping within one draw out of order; on the console the two must
	   be the same). Each time two frames, the second saved. */
	for (s = 0; s < 2 * SC_COUNT; s++) {
		const int scene = s % SC_COUNT, each = s >= SC_COUNT;
		mp_rstats st;

		mp_rsx_draw_each_quad(each);
		for (k = 0; k < 2; k++) {
			mp_r_begin(scene_clear(scene));
			scene_draw(scene);
			mp_r_end();
		}
		mp_r_stats(&st);
		snprintf(path, sizeof(path), DIR "/%s-%dx%d%s.bmp", scene_name(scene), w, h, each ? "" : "-batched");
		if (mp_r_screenshot(path) != 0) {
			mp_log("scene %s: the screenshot %s could not be written", scene_name(scene), path);
			failed = 1;
		} else
			mp_log("scene %s: %d quads in %d batches (%d dropped)%s -> %s", scene_name(scene), st.quads, st.batches,
			       st.dropped, each ? ", a draw a quad" : "", path);
		if (st.dropped)
			failed = 1;
	}
	mp_rsx_draw_each_quad(0);
	/* the draw list's cost on the PPU: 1000 quads */
	for (k = 0; k < 20; k++) {
		int64_t d;

		mp_r_begin(0x0B1020FFu);
		t0 = mp_time_us();
		thousand();
		d = mp_time_us() - t0;
		mp_r_end();
		if (d < best)
			best = d;
		sum += d;
	}
	mp_log("PERF build 1000 quads: best %lld us, mean %lld us (20 frames)", (long long)best, (long long)(sum / 20));
	/* the flips: 120 frames of the design scene */
	last = 0;
	for (k = 0; k < 120; k++) {
		int64_t t;

		mp_r_begin(scene_clear(SC_UI));
		scene_draw(SC_UI);
		t = mp_r_end();
		if (k >= 2 && last) {
			if (t - last < gap_min)
				gap_min = t - last;
			if (t - last > gap_max)
				gap_max = t - last;
		}
		last = t;
	}
	mp_log("PERF flips of the design scene: interval %lld .. %lld us (one refresh: %.0f us)", (long long)gap_min,
	       (long long)gap_max, 1e6 / mp_r_refresh_hz());
	scene_teardown();
	mp_font_shutdown();
	mp_r_unregister_memory(id);
	mp_render_shutdown();
	mp_log("RENDER RUN END: %s", failed ? "FAILED (see above)" : "OK");
	if (logfile)
		fclose(logfile);
	return failed;
}
