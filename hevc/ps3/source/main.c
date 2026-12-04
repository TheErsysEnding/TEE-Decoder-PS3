/* TEE HEVC SPU Test - the PS3 app of TEE's HEVC decoder project (stage 1: the entropy side on one SPE; stage 2: the
   pixel side on one more; stage 3: the building block tee_hevc on all SPEs).

   One run per start, on a thread of its own:
     - the module test (th_test.c: every stream through tee_hevc, a timed and an exact pass) when the flag file MODULE
       exists and SELFTEST does not (its flags: th_test.h),
     - the stage-2 flow (stage2.c: entropy on SPE 0, pixels on SPE 1, every output picture's MD5 against the reference)
       when the flag file STAGE2 exists and SELFTEST does not,
     - the stage-1 flow (stage1.c: the entropy side on one SPE) when the flag file STAGE1 exists and neither SELFTEST
       nor STAGE2 does,
           int stage1_run(const char *dir, const volatile int *cancel);   (stage2_run alike)
       dir is the folder with the streams and flag files, *cancel turns 1 when the run is to stop early (START, the
       system's exit request); it returns RUN_OK, RUN_CHECKS_FAILED, RUN_INCOMPLETE or RUN_CANCELLED (log.h) and
       leaves the SPEs stopped (its flags: stage1.h, stage2.h);
     - otherwise the self-test (selftest.c; SELFTEST_TERM adds its terminate tests).
     The Makefile compiles every .c file in source/; stage1.h and stage2.h, when there, are included here, so a
     different declaration does not compile.
   The working folder is /dev_hdd0/tmp/teehevc: the logs hevc-YYYYMMDD-HHMMSS.log, and in streams/ the streams and
   the flag files (files without a dot in their name). On RPCS3, which empties /dev_hdd0/tmp at boot, the streams
   and flags lie in /dev_hdd0/game/TEEHEVC01/USRDIR/streams (used when the first folder does not exist); the log
   still goes to /dev_hdd0/tmp/teehevc.
   The log's last line is always "TEEHEVC RUN END: <OK|CHECKS FAILED|INCOMPLETE|CANCELLED> (version <v>)". After it
   the app ends by itself when the flag AUTOQUIT exists (RPCS3), otherwise it waits for the system's exit request
   (on the console tools/ps3_cycle.sh sends it through webMAN, only after the run end line) or X on a pad. START
   cancels a run. No graphics: the screen stays black; this thread keeps the system's callbacks going. */
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include <ppu-types.h>
#include <io/pad.h>
#include <sys/file.h>
#include <sysutil/sysutil.h>

#include "log.h"
#include "selftest.h"
#include "thp_plat.h"

#ifdef __has_include
#if __has_include("stage1.h")
#include "stage1.h"
#endif
#if __has_include("stage2.h")
#include "stage2.h"
#endif
#if __has_include("th_test.h")
#include "th_test.h"
#endif
#endif

/* the stage-1 and stage-2 flows: NULL while stage1.c / stage2.c are not linked */
int stage1_run(const char *dir, const volatile int *cancel) __attribute__((weak));
int stage2_run(const char *dir, const volatile int *cancel) __attribute__((weak));
int module_run(const char *dir, const volatile int *cancel) __attribute__((weak));

#define STREAMS_CONSOLE   TEEHEVC_DIR "/streams"
#define STREAMS_RPCS3     "/dev_hdd0/game/TEEHEVC01/USRDIR/streams"
#define PADS              7
#define WORKER_STACK      (512 * 1024)
#define AUTOQUIT_US       1000000      /* AUTOQUIT: how long after the run end line the app ends */
#define EXIT_WAIT_US      15000000     /* the system's exit request: how long the run may take to stop */

static volatile int exit_requested, cancel, worker_done;
static int outcome = RUN_INCOMPLETE, run_self, run_two, run_module;
static const char *dir = STREAMS_CONSOLE;

static void on_sysutil(u64 status, u64 param, void *user)
{
	(void)param;
	(void)user;
	if (status == SYSUTIL_EXIT_GAME)
		exit_requested = 1;
}

static void plat_log(const char *line)
{
	log_line("%s", line);
}

static int pressed(int *cross, int *start)
{
	padInfo info;
	padData data;
	int i;

	*cross = *start = 0;
	if (ioPadGetInfo(&info) != 0)
		return 0;
	for (i = 0; i < PADS; i++) {
		if (!info.status[i] || ioPadGetData(i, &data) != 0)
			continue;
		*cross |= data.BTN_CROSS;
		*start |= data.BTN_START;
	}
	return *cross || *start;
}

static int is_dir(const char *path)
{
	sysFSStat st;

	return sysLv2FsStat(path, &st) == 0 && (st.st_mode & 0170000) == 0040000;
}

static int flag(const char *name)
{
	char path[160];
	sysFSStat st;

	snprintf(path, sizeof(path), "%s/%s", dir, name);
	return sysLv2FsStat(path, &st) == 0;
}

/* the flag files (no dot in the name) for the log */
static void log_flags(void)
{
	sysFSDirent e;
	char names[512];
	u64 n = 0;
	s32 fd;
	int len = 0, others = 0;

	names[0] = 0;
	if (sysLv2FsOpenDir(dir, &fd) != 0) {
		log_line("folder %s: not there (no streams, no flags)", dir);
		return;
	}
	while (sysLv2FsReadDir(fd, &e, &n) == 0 && n > 0) {
		if (!strcmp(e.d_name, ".") || !strcmp(e.d_name, ".."))
			continue;
		if (strchr(e.d_name, '.') || len > (int)sizeof(names) - 64)
			others++;
		else
			len += snprintf(names + len, sizeof(names) - (size_t)len, " %s", e.d_name);
	}
	sysLv2FsCloseDir(fd);
	log_line("folder %s: flags:%s; %d other files", dir, len ? names : " none", others);
}

static void worker(void *arg)
{
	(void)arg;
	if (run_self)
		outcome = selftest_run(dir, &cancel);
	else if (run_module)
		outcome = module_run(dir, &cancel);
	else if (run_two)
		outcome = stage2_run(dir, &cancel);
	else
		outcome = stage1_run(dir, &cancel);
	thp_shutdown();                      /* (the SPEs are stopped by then: this only makes sure) */
	thp_sync();
	worker_done = 1;
}

int main(int argc, char **argv)
{
	void *thread;
	uint64_t ended_at = 0, exit_at = 0;
	uint32_t tot = 0, av = 0;
	int cross, start, quit = 0, ended = 0, autoquit;

	(void)argc;
	(void)argv;
	log_open();
	log_line("TEE HEVC SPU Test %s (built %s %s)", TEEHEVC_VERSION, __DATE__, __TIME__);
	thp_set_log(plat_log);
	ioPadInit(PADS);
	sysUtilRegisterCallback(SYSUTIL_EVENT_SLOT0, on_sysutil, NULL);
	if (thp_mem_info(&tot, &av) == 0)
		log_line("user memory %.1f MB, %.1f MB free", tot / 1048576.0, av / 1048576.0);
	if (!is_dir(STREAMS_CONSOLE) && is_dir(STREAMS_RPCS3))
		dir = STREAMS_RPCS3;
	log_flags();
	autoquit = flag("AUTOQUIT");
	run_module = !flag("SELFTEST") && flag("MODULE") && module_run;
	run_two = !run_module && !flag("SELFTEST") && flag("STAGE2") && stage2_run;
	run_self = !run_module && !run_two && (flag("SELFTEST") || !flag("STAGE1") || !stage1_run);
	log_line("run: %s%s", run_module ? "the module test (flag MODULE)" : run_two ? "stage 2 (flag STAGE2)" :
	         run_self ? (flag("SELFTEST") ? "the self-test (flag SELFTEST)" :
	                     flag("STAGE2") ? "the self-test (flag STAGE2, but no stage-2 flow in this build)" :
	                     !stage1_run ? "the self-test (no stage-1 flow in this build)" : "the self-test (no flag STAGE1)") :
	         "stage 1 (flag STAGE1)", autoquit ? "; AUTOQUIT: the app ends by itself afterwards" : "");
	thread = thp_thread_start(worker, NULL, 1000, WORKER_STACK, "teehevc_run");
	if (!thread) {
		log_line("the run's thread did not start");
		worker_done = 1;
	}
	while (!quit) {
		sysUtilCheckCallback();
		if (exit_requested && !exit_at) {
			exit_at = thp_time_us();
			if (!ended) {
				cancel = 1;
				log_line("the system asks the app to end: cancelling the run");
			}
		}
		if (pressed(&cross, &start)) {
			if (start && !ended && !cancel) {
				cancel = 1;
				log_line("START: cancelling the run");
			}
			if (cross && ended)
				quit = 1;
		}
		if (!ended && worker_done) {
			thp_thread_join(thread);
			log_run_end(outcome);
			ended = 1;
			ended_at = thp_time_us();
		}
		if (!ended && exit_at && thp_time_us() - exit_at > EXIT_WAIT_US) {
			/* the system ends the app soon anyway; the run's thread may still be in a step */
			log_line("the run did not stop within %d s of the exit request", EXIT_WAIT_US / 1000000);
			log_run_end(RUN_INCOMPLETE);
			ended = 1;
		}
		if (ended && (exit_at || (autoquit && thp_time_us() - ended_at >= AUTOQUIT_US)))
			quit = 1;
		if (!quit)
			thp_sleep_us(20000);
	}
	ioPadEnd();
	log_close();
	return 0;
}
