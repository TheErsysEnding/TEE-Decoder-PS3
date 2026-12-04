/* TEE VP9 SPU Test - how fast can one SPE (or two) run VP9's entropy stage at 1440p (headers, the boolean-coded
   tiles into records, the probability adaptation)? A feasibility test for an own VP9 decoder; no pixels yet.

   The test thread (test.c) runs every stream from /dev_hdd0/tmp/teevp9/streams through the SPUs and logs to
   /dev_hdd0/tmp/teevp9/vp9-*.log; this thread keeps the screen, the pad and the system messages going. X quits once
   the test is done; START stops it early. */
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include <ppu-types.h>
#include <io/pad.h>
#include <sys/systime.h>
#include <sys/thread.h>
#include <lv2/systime.h>
#include <sysutil/sysutil.h>

#include "gfx.h"
#include "log.h"
#include "screen.h"
#include "test.h"

#define PADS 7

static volatile int exit_requested;

static void on_sysutil(u64 status, u64 param, void *user)
{
	(void)param;
	(void)user;
	if (status == SYSUTIL_EXIT_GAME)
		exit_requested = 1;
}

static int pressed(int *cross, int *start)
{
	padInfo info;
	padData data;

	*cross = *start = 0;
	if (ioPadGetInfo(&info) != 0)
		return 0;
	for (int i = 0; i < PADS; i++) {
		if (!info.status[i] || ioPadGetData(i, &data) != 0)
			continue;
		*cross |= data.BTN_CROSS;
		*start |= data.BTN_START;
	}
	return *cross || *start;
}

int main(int argc, char **argv)
{
	sys_ppu_thread_t thread;
	u64 ret;
	int cross, start, quit = 0;
	u64 done_at = 0;

	(void)argc;
	(void)argv;
	log_open();
	ioPadInit(PADS);
	sysUtilRegisterCallback(SYSUTIL_EVENT_SLOT0, on_sysutil, NULL);
	if (gfx_init() != 0) {
		log_line("gfx_init failed");
		log_close();
		return 1;
	}
	screen_init();
	log_line("display %dx%d", gfx_width(), gfx_height());
	screen_line(1, COL_TEXT, "Starting ...");
	if (sysThreadCreate(&thread, test_thread, NULL, 1000, 0x10000, THREAD_JOINABLE, "teevp9") != 0) {
		log_line("the test thread did not start");
		gfx_shutdown();
		log_close();
		return 1;
	}
	while (!exit_requested && !quit) {
		sysUtilCheckCallback();
		if (test_done() && test_autoquit()) {
			if (!done_at)
				done_at = sysGetSystemTime();
			else if (sysGetSystemTime() - done_at > 3000000)
				quit = 1;
		}
		if (pressed(&cross, &start)) {
			if (start && !test_done()) {
				test_cancel();
				screen_line(1, COL_BAD, "Stopping after the current step ...");
			}
			if (cross && test_done())
				quit = 1;
		}
		screen_frame();
	}
	test_cancel();
	while (!test_done()) {
		sysUtilCheckCallback();
		screen_frame();
	}
	sysThreadJoin(thread, &ret);
	gfx_shutdown();
	log_line("bye");
	log_close();
	return 0;
}
