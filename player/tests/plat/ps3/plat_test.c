/* plat_test.c - leaf 1.5's platform test on the PS3 side (run in RPCS3 by tests/plat/rpcs3_plat.sh): mp_main of a
   program made of the platform as the player has it (src/plat/ps3/plat_ps3.c and main.c: the log, the modules, the
   callbacks, the pad, the flags, the volumes' thread, the end line), this file and stubs/stubs_min.c (no display, no
   sound). It checks what mp_plat.h promises - the clock, threads of every priority, mutexes, condition variables with
   and without a time limit, files (a sparse one beyond 4 GB: 64-bit offsets), folders, the volume list with its sizes,
   the input calls, the log from several threads - and logs one line a check:
       PLATTEST <name>: ok <details>        or        PLATTEST <name>: FAIL <details>
   then "PLATTEST DONE checks=<n> failed=<m>"; it returns 0 only when none failed, and main.c writes the end line.
   Its files: /dev_hdd0/tmp/teemp/plattest (the 4.5 GB sparse file is removed at the end; RPCS3 empties /dev_hdd0/tmp at
   every boot). */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <ppu-types.h>
#include <sys/file.h>

#include "mp_plat.h"
#include "plat_ps3.h"

#define DIR_T          "/dev_hdd0/tmp/teemp/plattest"
#define BIG_OFFSET     4831838208ull     /* 4.5 GiB */
#define LOG_THREADS    4
#define LOG_LINES      50

static int checks, failed;

static void check(const char *name, int ok, const char *fmt, ...) __attribute__((format(printf, 3, 4)));

static void check(const char *name, int ok, const char *fmt, ...)
{
	char msg[512];
	va_list ap;

	va_start(ap, fmt);
	vsnprintf(msg, sizeof(msg), fmt, ap);
	va_end(ap);
	checks++;
	if (!ok)
		failed++;
	mp_log("PLATTEST %s: %s %s", name, ok ? "ok" : "FAIL", msg);
}

/* ---- threads and the mutex --------------------------------------------------------------------------------------- */

static mp_mutex *count_lock;
static volatile int counter;

static void count_fn(void *arg)
{
	int i;

	(void)arg;
	for (i = 0; i < 20000; i++) {
		mp_mutex_lock(count_lock);
		counter = counter + 1;
		mp_mutex_unlock(count_lock);
	}
}

static volatile unsigned stack_sum;

static void stack_fn(void *arg)
{
	volatile unsigned char big[300 * 1024];
	unsigned s = 0;
	size_t i;

	(void)arg;
	for (i = 0; i < sizeof(big); i++)
		big[i] = (unsigned char)(i * 13 + 1);
	for (i = 0; i < sizeof(big); i += 4093)
		s += big[i];
	stack_sum = s;
}

static void test_threads(void)
{
	mp_thread *t[4];
	unsigned want = 0;
	size_t i;
	int k, started = 0;

	count_lock = mp_mutex_new();
	counter = 0;
	for (k = 0; k < 4; k++)
		started += (t[k] = mp_thread_start(count_fn, NULL, k, 0, "plattest_count")) != NULL;
	for (k = 0; k < 4; k++)
		mp_thread_join(t[k]);
	check("threads", started == 4 && counter == 80000, "%d threads of the priorities 0 - 3 (lv2 %d %d %d %d), counter %d of 80000",
	      started, mp_ps3_prio(0), mp_ps3_prio(1), mp_ps3_prio(2), mp_ps3_prio(3), counter);
	mp_mutex_free(count_lock);

	for (i = 0; i < 300 * 1024; i += 4093)
		want += (unsigned char)(i * 13 + 1);
	stack_sum = 0;
	t[0] = mp_thread_start(stack_fn, NULL, MP_PRIO_READER, 512 * 1024, "plattest_stack");
	mp_thread_join(t[0]);
	check("thread_stack", t[0] != NULL && stack_sum == want, "a 512 KB stack with 300 KB on it: sum %u (want %u)", stack_sum, want);
}

/* ---- condition variables ----------------------------------------------------------------------------------------- */

static mp_mutex *cm;
static mp_cond *cc, *cb;
static volatile int flag, ready, woken, go;

static void signal_fn(void *arg)
{
	(void)arg;
	mp_sleep_us(50000);
	mp_mutex_lock(cm);
	flag = 1;
	mp_cond_signal(cc);
	mp_mutex_unlock(cm);
}

static void bcast_fn(void *arg)
{
	(void)arg;
	mp_mutex_lock(cm);
	ready++;
	while (!go)
		mp_cond_wait(cb, cm, -1);
	woken++;
	mp_mutex_unlock(cm);
}

static void test_conds(void)
{
	mp_thread *t[3];
	int64_t t0, dt;
	int r, k;

	cm = mp_mutex_new();
	cc = mp_cond_new();
	cb = mp_cond_new();

	mp_mutex_lock(cm);
	t0 = mp_time_us();
	r = mp_cond_wait(cc, cm, 100000);
	dt = mp_time_us() - t0;
	mp_mutex_unlock(cm);
	check("cond_timeout", r == 1 && dt >= 95000 && dt < 1000000, "a 100 ms limit: %d after %lld us", r, (long long)dt);

	mp_mutex_lock(cm);
	t0 = mp_time_us();
	r = mp_cond_wait(cc, cm, 0);
	dt = mp_time_us() - t0;
	mp_mutex_unlock(cm);
	check("cond_zero", r == 1 && dt < 20000, "a limit of 0: %d after %lld us", r, (long long)dt);

	flag = 0;
	t[0] = mp_thread_start(signal_fn, NULL, MP_PRIO_READER, 0, "plattest_signal");
	mp_mutex_lock(cm);
	t0 = mp_time_us();
	r = 0;
	while (!flag && r == 0)
		r = mp_cond_wait(cc, cm, 5000000);
	dt = mp_time_us() - t0;
	mp_mutex_unlock(cm);
	mp_thread_join(t[0]);
	check("cond_signal", flag && r == 0 && dt >= 40000 && dt < 2000000, "signalled after %lld us (wait %d)", (long long)dt, r);

	flag = 0;
	t[0] = mp_thread_start(signal_fn, NULL, MP_PRIO_LOW, 0, "plattest_signal2");
	mp_mutex_lock(cm);
	while (!flag)
		r = mp_cond_wait(cc, cm, -1);
	mp_mutex_unlock(cm);
	mp_thread_join(t[0]);
	check("cond_nolimit", flag && r == 0, "a wait without a limit came back with %d", r);

	ready = woken = go = 0;
	for (k = 0; k < 3; k++)
		t[k] = mp_thread_start(bcast_fn, NULL, MP_PRIO_READER, 0, "plattest_bcast");
	for (k = 0; k < 500 && ready < 3; k++)
		mp_sleep_us(2000);
	mp_sleep_us(20000);                  /* (they are in the wait by now) */
	mp_mutex_lock(cm);
	go = 1;
	mp_cond_broadcast(cb);
	mp_mutex_unlock(cm);
	for (k = 0; k < 3; k++)
		mp_thread_join(t[k]);
	check("cond_broadcast", ready == 3 && woken == 3, "%d waiting, %d woken", ready, woken);

	mp_cond_free(cc);
	mp_cond_free(cb);
	mp_mutex_free(cm);
}

/* ---- files and folders ------------------------------------------------------------------------------------------- */

static unsigned char pat(int64_t i)
{
	return (unsigned char)((i * 7 + (i >> 9) * 3 + 11) & 0xFF);
}

static void test_files(void)
{
	static unsigned char buf[1 << 20], got[(1 << 20) + 16];
	static const char marker[] = "TEEMP 4.5 GiB ok";   /* (16 bytes and the 0) */
	mp_dirent e[8];
	mp_file *f;
	int64_t n, i;
	u64 w = 0, pos = 0;
	s32 fd;
	int ok, k, seen_a = 0, seen_b = 0, seen_sub = 0, seen_u = 0, dots = 0;

	sysLv2FsMkdir("/dev_hdd0/tmp/teemp", 0777);
	sysLv2FsMkdir(DIR_T, 0777);
	sysLv2FsMkdir(DIR_T "/sub", 0777);
	for (i = 0; i < (int64_t)sizeof(buf); i++)
		buf[i] = pat(i);

	ok = mp_save_file(DIR_T "/a.bin", buf, sizeof(buf)) == 0;
	n = mp_load_file(DIR_T "/a.bin", got, sizeof(got));
	check("file_save_load", ok && n == (int64_t)sizeof(buf) && !memcmp(buf, got, sizeof(buf)), "1 MB written and read back: %lld bytes",
	      (long long)n);
	check("file_load_small", mp_load_file(DIR_T "/a.bin", got, 1000) == -3, "a buffer too small: -3");
	check("file_load_absent", mp_load_file(DIR_T "/none.bin", got, 1000) == -1, "an absent file: -1");
	ok = mp_save_file(DIR_T "/a.bin", "0123456789", 10) == 0;
	n = mp_load_file(DIR_T "/a.bin", got, sizeof(got));
	check("file_replace", ok && n == 10 && !memcmp(got, "0123456789", 10), "replaced by 10 bytes: %lld", (long long)n);

	ok = mp_save_file(DIR_T "/b.bin", buf, 300000) == 0;
	f = mp_fopen(DIR_T "/b.bin");
	check("file_open", ok && f && mp_fsize(f) == 300000 && mp_ftell(f) == 0, "300000 bytes: size %lld",
	      (long long)(f ? mp_fsize(f) : -1));
	if (f) {
		ok = mp_fseek(f, 123457) == 0 && mp_ftell(f) == 123457;
		n = mp_fread(f, got, 1000);
		check("file_seek_read", ok && n == 1000 && !memcmp(got, buf + 123457, 1000) && mp_ftell(f) == 124457,
		      "1000 bytes at 123457: %lld, then at %lld", (long long)n, (long long)mp_ftell(f));
		ok = mp_fseek(f, 299990) == 0;
		n = mp_fread(f, got, 100);
		k = (int)mp_fread(f, got + 100, 100);
		check("file_end", ok && n == 10 && k == 0, "100 asked 10 before the end: %lld, then %d", (long long)n, k);
		ok = mp_fseek(f, 400000) == 0;
		n = mp_fread(f, got, 10);
		check("file_beyond", ok && n == 0 && mp_fseek(f, -1) < 0, "beyond the end: %lld; a negative offset refused", (long long)n);
		mp_fclose(f);
	}
	check("file_open_dir", mp_fopen(DIR_T) == NULL && mp_fopen(DIR_T "/none.bin") == NULL, "a folder, an absent file: NULL");

	/* a sparse file beyond 4 GB (lv2's calls make it; the platform reads it) */
	ok = sysLv2FsOpen(DIR_T "/big.bin", SYS_O_WRONLY | SYS_O_CREAT | SYS_O_TRUNC, &fd, 0666, NULL, 0) == 0;
	if (ok) {
		ok = sysLv2FsFtruncate(fd, BIG_OFFSET + 16) == 0 && sysLv2FsLSeek64(fd, BIG_OFFSET, 0, &pos) == 0 &&
		     sysLv2FsWrite(fd, marker, 16, &w) == 0 && w == 16;
		sysLv2FsClose(fd);
	}
	f = ok ? mp_fopen(DIR_T "/big.bin") : NULL;
	if (f) {
		int zeros;

		n = mp_fsize(f);
		ok = mp_fseek(f, (int64_t)BIG_OFFSET) == 0 && mp_fread(f, got, 32) == 16 && !memcmp(got, marker, 16) &&
		     mp_ftell(f) == (int64_t)BIG_OFFSET + 16;
		zeros = mp_fseek(f, 4294967296ll + 3) == 0 && mp_fread(f, got, 4) == 4 && !got[0] && !got[1] && !got[2] && !got[3];
		check("file_4gb", n == (int64_t)BIG_OFFSET + 16 && ok && zeros, "size %lld, the marker at 4.5 GiB %s, zeros at 4 GiB %s",
		      (long long)n, ok ? "read" : "NOT read", zeros ? "read" : "NOT read");
		mp_fclose(f);
	} else
		check("file_4gb", 0, "the sparse file could not be made or opened");
	sysLv2FsUnlink(DIR_T "/big.bin");

	ok = mp_save_file(DIR_T "/\xc3\x9c" "bung \xc3\xa4.txt", "x", 1) == 0;   /* "Übung ä.txt" */
	n = mp_listdir(DIR_T, e, 8);
	for (k = 0; k < n; k++) {
		dots += !strcmp(e[k].name, ".") || !strcmp(e[k].name, "..");
		if (!strcmp(e[k].name, "a.bin"))
			seen_a = !e[k].is_dir && e[k].size == 10 && e[k].mtime > 1500000000;
		if (!strcmp(e[k].name, "b.bin"))
			seen_b = !e[k].is_dir && e[k].size == 300000;
		if (!strcmp(e[k].name, "sub"))
			seen_sub = e[k].is_dir;
		if (!strcmp(e[k].name, "\xc3\x9c" "bung \xc3\xa4.txt"))
			seen_u = !e[k].is_dir && e[k].size == 1;
	}
	check("listdir", ok && n == 4 && !dots && seen_a && seen_b && seen_sub && seen_u,
	      "%lld entries (a.bin %d, b.bin %d, sub/ %d, the UTF-8 name %d, dots %d)", (long long)n, seen_a, seen_b, seen_sub,
	      seen_u, dots);
	check("listdir_max", mp_listdir(DIR_T, e, 2) == 2 && mp_listdir(DIR_T "/none", e, 8) < 0, "max 2: 2; an absent folder: < 0");
	check("data_dir", !strncmp(mp_data_dir(), "/dev_hdd0/game/", 15), "%s", mp_data_dir());
}

/* ---- volumes ----------------------------------------------------------------------------------------------------- */

static void test_volumes(void)
{
	mp_volume v[16];
	int n, k, hdd = -1, usb = 0, waited = 0, labels = 1;

	n = mp_volumes(v, 16);
	for (k = 0; k < n; k++) {
		mp_log("PLATTEST volume %d: %s \"%s\" kind %d, %lld / %lld bytes", k, v[k].path, v[k].label, v[k].kind,
		       (long long)v[k].free_bytes, (long long)v[k].total_bytes);
		if (!strcmp(v[k].path, "/dev_hdd0"))
			hdd = k;
		if (v[k].kind == MP_VOL_USB) {
			char want[16];

			snprintf(want, sizeof(want), "USB %d", ++usb);
			labels &= !strncmp(v[k].path, "/dev_usb", 8) && !strcmp(v[k].label, want);
		}
	}
	check("volumes", n >= 1 && hdd == n - 1 && v[hdd].kind == MP_VOL_HDD && !strcmp(v[hdd].label, "Interne Festplatte") && labels,
	      "%d volumes (%d USB), /dev_hdd0 last", n, usb);
	/* the sizes come from the platform's thread: they appear within a few seconds */
	while (hdd >= 0 && waited < 15000 && !(v[hdd].total_bytes > 0 && v[hdd].free_bytes > 0)) {
		mp_sleep_us(100000);
		waited += 100;
		n = mp_volumes(v, 16);
		hdd = n - 1;
	}
	check("volume_sizes", hdd >= 0 && v[hdd].total_bytes > 0 && v[hdd].free_bytes > 0 && v[hdd].free_bytes <= v[hdd].total_bytes,
	      "/dev_hdd0: %lld MB free of %lld MB after %d ms", hdd >= 0 ? (long long)(v[hdd].free_bytes >> 20) : -1LL,
	      hdd >= 0 ? (long long)(v[hdd].total_bytes >> 20) : -1LL, waited);
	check("volumes_max", mp_volumes(v, 0) == 0 && mp_volumes(v, 1) == 1, "max 0: 0, max 1: 1");
}

/* ---- input, life, tests ------------------------------------------------------------------------------------------ */

static void test_input(void)
{
	mp_input_event ev[16];
	float x = 9.f, y = 9.f;
	int n, k, ok = 1;

	for (k = 0; k < 10; k++) {
		n = mp_input_poll(ev, 16);
		ok &= n >= 0 && n <= 16;
		mp_sleep_us(16000);
	}
	mp_input_stick(&x, &y);
	check("input", ok && x >= -1.f && x <= 1.f && y >= -1.f && y <= 1.f, "10 polls, the stick %.2f %.2f", (double)x, (double)y);
	mp_log("PLATTEST enter %s", mp_ps3_enter_is_cross() ? "cross" : "circle");
	check("life", !mp_quit_requested() && !mp_overlay_active() && !mp_test_script_done(), "no quit request, no overlay, no script");
	{
		char p[128];

		check("shots_off", mp_test_shot_request(p, sizeof(p)) == 0, "no SHOTS flag: no screenshot asked for");
	}
	{
		int h = -1, m = -1;

		check("clock_local", mp_clock_local(&h, &m) == 0 && h >= 0 && h < 24 && m >= 0 && m < 60, "%02d:%02d", h, m);
	}
}

static void test_time(void)
{
	int64_t t0, prev, now, dt;
	int k, mono = 1;

	prev = mp_time_us();
	for (k = 0; k < 10000; k++) {
		now = mp_time_us();
		mono &= now >= prev;
		prev = now;
	}
	t0 = mp_time_us();
	mp_sleep_us(100000);
	dt = mp_time_us() - t0;
	check("time", mono && dt >= 95000 && dt < 500000, "monotonic over 10000 reads; a 100 ms sleep took %lld us", (long long)dt);
}

static void log_fn(void *arg)
{
	const int t = (int)(intptr_t)arg;
	int j;

	for (j = 0; j < LOG_LINES; j++)
		mp_log("PLATTEST logline t=%d n=%d", t, j);
}

static void test_log(void)
{
	mp_thread *t[LOG_THREADS];
	char longline[3000];
	int k;

	for (k = 0; k < LOG_THREADS; k++)
		t[k] = mp_thread_start(log_fn, (void *)(intptr_t)k, k, 0, "plattest_log");
	for (k = 0; k < LOG_THREADS; k++)
		mp_thread_join(t[k]);
	memset(longline, 'x', sizeof(longline) - 1);
	longline[sizeof(longline) - 1] = 0;
	mp_log("PLATTEST longline %s", longline);
	check("log", 1, "%d threads x %d lines and a line of 3000 characters logged (rpcs3_plat.sh counts them)", LOG_THREADS,
	      LOG_LINES);
}

int mp_main(int argc, char **argv)
{
	(void)argc;
	(void)argv;
	mp_log("PLATTEST start");
	test_time();
	test_threads();
	test_conds();
	test_files();
	test_volumes();
	test_input();
	test_log();
	mp_plat_poll();
	mp_log("PLATTEST DONE checks=%d failed=%d", checks, failed);
	return failed ? 1 : 0;
}
