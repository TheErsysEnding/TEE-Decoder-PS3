/* test_plat_mac.c - gate G1 of leaf 1.5: the Mac platform (src/plat/mac/plat_mac.c) does what mp_plat.h and plat_mac.h
   say. Linked with plat_mac.c alone (no other part of the player); run by "make -C player/tests/plat check", which also
   builds it against planted faults of plat_mac.c that it must catch.
     threads and mutexes: four priorities, a counter under a mutex, a large stack;
     condition variables: a time limit (real time, also on the virtual clock), a limit of 0, a signal, no limit, a
       broadcast;
     files and folders on a temporary tree: whole-file save / load (a buffer too small, absent, the ".tmp" left by a
       replacement cut short), open / seek / read / tell / size at and beyond the end, a sparse file beyond 4 GB,
       folders (no "." / "..", sizes, dates, folders, a UTF-8 name, a 255-byte name, the limit);
     volumes: MP_SIM_VOLUMES with long paths, a missing folder, the three kinds, labels, sizes, the core's names
       (/dev_usb000 ...) mapped by every file function, the default list, a wrong kind refused;
     the script and the virtual clock: every event at its time and in order, delivered at the first frame at or after
       it, press / hold / down / up, the stick with its dead zone, a screenshot exactly once (also two at once, a name
       with blanks), overlay, quit, end (and nothing after it), the clock after n frames exact, mp_sleep_us of the UI
       thread and of another thread, the wall clock, the enter button's two settings, the time limit, wrong scripts
       refused with their line, the log file's start and end lines;
     the real clock (MP_SIM_REALTIME=1): it follows real time, frames are paced at 59.94 Hz.
   Prints "test_plat_mac: all <n> checks passed" (exit 0) or the failed checks (exit 1); the gate's verdict is
   check_mac.sh's. argv[1]: a scratch folder. */
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "mp_plat.h"
#include "plat_mac.h"

static int fails, checks;
static char scratch[1024];

#define CHECK(cond, ...)                                                                    \
	do {                                                                                    \
		checks++;                                                                           \
		if (!(cond)) {                                                                      \
			fails++;                                                                        \
			fprintf(stderr, "FAIL line %d: ", __LINE__);                                    \
			fprintf(stderr, __VA_ARGS__);                                                   \
			fputc('\n', stderr);                                                            \
		}                                                                                   \
	} while (0)

static int64_t real_now_us(void)
{
	return (int64_t)(clock_gettime_nsec_np(CLOCK_UPTIME_RAW) / 1000);
}

static void path_in(char *out, size_t len, const char *name)
{
	snprintf(out, len, "%s/%s", scratch, name);
}

static void write_file(const char *path, const void *data, size_t size)
{
	FILE *f = fopen(path, "wb");

	if (!f || fwrite(data, 1, size, f) != size) {
		fprintf(stderr, "cannot write %s\n", path);
		exit(2);
	}
	fclose(f);
}

static void unset_env(void)
{
	static const char *const names[] = { "MP_SIM_SCRIPT", "MP_SIM_SHOT_DIR", "MP_SIM_VOLUMES", "MP_SIM_DATA",
	                                     "MP_SIM_REALTIME", "MP_SIM_ENTER", "MP_SIM_CLOCK", "MP_SIM_LIMIT_S",
	                                     "MP_SIM_LOG" };
	size_t i;

	for (i = 0; i < sizeof(names) / sizeof(names[0]); i++)
		unsetenv(names[i]);
}

/* ---- threads and mutexes ----------------------------------------------------------------------------------------- */

static mp_mutex *count_lock;
static volatile long counter;

static void count_fn(void *arg)
{
	int i;

	(void)arg;
	for (i = 0; i < 100000; i++) {
		mp_mutex_lock(count_lock);
		counter = counter + 1;
		mp_mutex_unlock(count_lock);
	}
}

static volatile unsigned stack_sum;

static void stack_fn(void *arg)
{
	volatile unsigned char big[700 * 1024];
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
	int k;

	count_lock = mp_mutex_new();
	counter = 0;
	for (k = 0; k < 4; k++)
		t[k] = mp_thread_start(count_fn, NULL, k, 0, "test_count");
	for (k = 0; k < 4; k++) {
		CHECK(t[k] != NULL, "thread %d did not start", k);
		mp_thread_join(t[k]);
	}
	CHECK(counter == 400000, "the counter under the mutex is %ld, not 400000", counter);
	mp_mutex_free(count_lock);
	for (i = 0; i < 700 * 1024; i += 4093)
		want += (unsigned char)(i * 13 + 1);
	t[0] = mp_thread_start(stack_fn, NULL, MP_PRIO_READER, 1024 * 1024, "test_stack");
	CHECK(t[0] != NULL, "the thread with a 1 MB stack did not start");
	mp_thread_join(t[0]);
	CHECK(stack_sum == want, "the large stack's sum is %u, not %u", stack_sum, want);
	CHECK(mp_thread_start(NULL, NULL, 0, 0, "x") == NULL, "a thread without a function started");
}

/* ---- condition variables ----------------------------------------------------------------------------------------- */

static mp_mutex *cm;
static mp_cond *cc;
static volatile int flag, ready, woken, go;

static void signal_fn(void *arg)
{
	(void)arg;
	usleep(30000);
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
		mp_cond_wait(cc, cm, -1);
	woken++;
	mp_mutex_unlock(cm);
}

static void test_conds(const char *what)
{
	mp_thread *t[3];
	int64_t t0, dt, v0;
	int r, k;

	cm = mp_mutex_new();
	cc = mp_cond_new();
	mp_mutex_lock(cm);
	v0 = mp_time_us();
	t0 = real_now_us();
	r = mp_cond_wait(cc, cm, 50000);
	dt = real_now_us() - t0;
	mp_mutex_unlock(cm);
	CHECK(r == 1 && dt >= 45000 && dt < 1000000, "%s: a 50 ms limit gave %d after %lld us", what, r, (long long)dt);
	if (mp_sim_virtual())
		CHECK(mp_time_us() == v0, "%s: the virtual clock moved during a wait (%lld us)", what, (long long)(mp_time_us() - v0));

	mp_mutex_lock(cm);
	t0 = real_now_us();
	r = mp_cond_wait(cc, cm, 0);
	dt = real_now_us() - t0;
	mp_mutex_unlock(cm);
	CHECK(r == 1 && dt < 20000, "%s: a limit of 0 gave %d after %lld us", what, r, (long long)dt);

	flag = 0;
	t[0] = mp_thread_start(signal_fn, NULL, MP_PRIO_READER, 0, "test_signal");
	mp_mutex_lock(cm);
	t0 = real_now_us();
	r = 0;
	while (!flag && r == 0)
		r = mp_cond_wait(cc, cm, 2000000);
	dt = real_now_us() - t0;
	mp_mutex_unlock(cm);
	mp_thread_join(t[0]);
	CHECK(flag && r == 0 && dt >= 25000 && dt < 1000000, "%s: the signal: flag %d, %d after %lld us", what, flag, r,
	      (long long)dt);

	flag = 0;
	t[0] = mp_thread_start(signal_fn, NULL, MP_PRIO_LOW, 0, "test_signal2");
	mp_mutex_lock(cm);
	r = 1;
	while (!flag)
		r = mp_cond_wait(cc, cm, -1);
	mp_mutex_unlock(cm);
	mp_thread_join(t[0]);
	CHECK(flag && r == 0, "%s: a wait without a limit gave %d", what, r);

	ready = woken = go = 0;
	for (k = 0; k < 3; k++)
		t[k] = mp_thread_start(bcast_fn, NULL, MP_PRIO_READER, 0, "test_bcast");
	for (k = 0; k < 1000 && ready < 3; k++)
		usleep(1000);
	usleep(20000);
	mp_mutex_lock(cm);
	go = 1;
	mp_cond_broadcast(cc);
	mp_mutex_unlock(cm);
	for (k = 0; k < 3; k++)
		mp_thread_join(t[k]);
	CHECK(ready == 3 && woken == 3, "%s: broadcast: %d waiting, %d woken", what, ready, woken);
	mp_cond_free(cc);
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
	char d[1100], p[1400], name255[256];
	static const char marker[] = "TEEMP 4.5 GiB ok";   /* (16 bytes and the 0) */
	mp_dirent e[16];
	mp_file *f;
	struct stat st;
	int64_t n, i;
	int fd, k, ok, sa = 0, sb = 0, ssub = 0, su = 0, s255 = 0, dots = 0;

	path_in(d, sizeof(d), "files");
	mkdir(d, 0755);
	for (i = 0; i < (int64_t)sizeof(buf); i++)
		buf[i] = pat(i);
	snprintf(p, sizeof(p), "%s/a.bin", d);
	CHECK(mp_save_file(p, buf, sizeof(buf)) == 0, "save 1 MB");
	n = mp_load_file(p, got, sizeof(got));
	CHECK(n == (int64_t)sizeof(buf) && !memcmp(buf, got, sizeof(buf)), "load 1 MB: %lld", (long long)n);
	CHECK(mp_load_file(p, got, 1000) == -3, "a buffer too small is not -3");
	snprintf(p, sizeof(p), "%s/none.bin", d);
	CHECK(mp_load_file(p, got, 1000) == -1, "an absent file is not -1");
	snprintf(p, sizeof(p), "%s/a.bin", d);
	CHECK(mp_save_file(p, "0123456789", 10) == 0 && mp_load_file(p, got, sizeof(got)) == 10 && !memcmp(got, "0123456789", 10),
	      "the replacement by 10 bytes");
	snprintf(p, sizeof(p), "%s/a.bin.tmp", d);
	CHECK(stat(p, &st) != 0, "a .tmp file is left after a save");
	snprintf(p, sizeof(p), "%s/cut.cfg.tmp", d);
	write_file(p, "only-tmp", 8);
	snprintf(p, sizeof(p), "%s/cut.cfg", d);
	CHECK(mp_load_file(p, got, 100) == 8 && !memcmp(got, "only-tmp", 8), "the .tmp of a replacement cut short not read");

	snprintf(p, sizeof(p), "%s/b.bin", d);
	CHECK(mp_save_file(p, buf, 300000) == 0, "save b.bin");
	f = mp_fopen(p);
	CHECK(f && mp_fsize(f) == 300000 && mp_ftell(f) == 0, "open b.bin");
	if (f) {
		ok = mp_fseek(f, 123457) == 0 && mp_ftell(f) == 123457;
		n = mp_fread(f, got, 1000);
		CHECK(ok && n == 1000 && !memcmp(got, buf + 123457, 1000) && mp_ftell(f) == 124457, "seek + read at 123457: %lld",
		      (long long)n);
		ok = mp_fseek(f, 299990) == 0;
		n = mp_fread(f, got, 100);
		k = (int)mp_fread(f, got, 100);
		CHECK(ok && n == 10 && k == 0 && mp_ftell(f) == 300000, "the end: %lld then %d", (long long)n, k);
		CHECK(mp_fseek(f, 400000) == 0 && mp_fread(f, got, 10) == 0, "beyond the end");
		CHECK(mp_fseek(f, -1) < 0, "a negative offset was taken");
		mp_fclose(f);
	}
	CHECK(mp_fopen(d) == NULL, "a folder opened as a file");
	snprintf(p, sizeof(p), "%s/none.bin", d);
	CHECK(mp_fopen(p) == NULL, "an absent file opened");

	/* a sparse file beyond 4 GB */
	snprintf(p, sizeof(p), "%s/big.bin", d);
	fd = open(p, O_WRONLY | O_CREAT | O_TRUNC, 0644);
	ok = fd >= 0 && ftruncate(fd, 4831838208LL + 16) == 0 && pwrite(fd, marker, 16, 4831838208LL) == 16;
	if (fd >= 0)
		close(fd);
	f = ok ? mp_fopen(p) : NULL;
	CHECK(f && mp_fsize(f) == 4831838208LL + 16, "the sparse file's size");
	if (f) {
		CHECK(mp_fseek(f, 4831838208LL) == 0 && mp_fread(f, got, 32) == 16 && !memcmp(got, marker, 16), "the marker at 4.5 GiB");
		CHECK(mp_fseek(f, 4294967296LL + 3) == 0 && mp_fread(f, got, 4) == 4 && !got[0] && !got[3], "zeros at 4 GiB");
		mp_fclose(f);
	}
	unlink(p);

	/* folders */
	snprintf(p, sizeof(p), "%s/sub", d);
	mkdir(p, 0755);
	snprintf(p, sizeof(p), "%s/\xc3\x9c" "bung \xc3\xa4.txt", d);
	write_file(p, "x", 1);
	memset(name255, 'n', 255);
	name255[255] = 0;
	memcpy(name255 + 251, ".txt", 4);
	snprintf(p, sizeof(p), "%s/%s", d, name255);
	write_file(p, "yy", 2);
	snprintf(p, sizeof(p), "%s/cut.cfg.tmp", d);
	unlink(p);
	n = mp_listdir(d, e, 16);
	for (k = 0; k < n; k++) {
		dots += !strcmp(e[k].name, ".") || !strcmp(e[k].name, "..");
		snprintf(p, sizeof(p), "%s/%s", d, e[k].name);
		if (!strcmp(e[k].name, "a.bin"))
			sa = !e[k].is_dir && e[k].size == 10 && stat(p, &st) == 0 && e[k].mtime == (int64_t)st.st_mtime;
		if (!strcmp(e[k].name, "b.bin"))
			sb = !e[k].is_dir && e[k].size == 300000;
		if (!strcmp(e[k].name, "sub"))
			ssub = e[k].is_dir && e[k].size == 0;
		if (!strcmp(e[k].name, "\xc3\x9c" "bung \xc3\xa4.txt"))
			su = !e[k].is_dir && e[k].size == 1;
		if (!strcmp(e[k].name, name255))
			s255 = e[k].size == 2;
	}
	CHECK(n == 5 && !dots && sa && sb && ssub && su && s255, "listdir: %lld entries (a %d b %d sub %d utf8 %d 255 %d dots %d)",
	      (long long)n, sa, sb, ssub, su, s255, dots);
	CHECK(mp_listdir(d, e, 2) == 2, "listdir's limit");
	snprintf(p, sizeof(p), "%s/none", d);
	CHECK(mp_listdir(p, e, 16) < 0, "an absent folder listed");
}

/* ---- volumes ----------------------------------------------------------------------------------------------------- */

static void test_volumes(void)
{
	char deep[1100], usb[1200], hdd[1200], other[1200], env[4096], p[1400], home[1200], oldhome[1024];
	unsigned char got[16];
	mp_volume v[8];
	mp_dirent e[8];
	const char *h = getenv("HOME");
	mp_file *f;
	int n, k, found = 0;

	/* paths far longer than mp_volume.path's 64 bytes */
	path_in(deep, sizeof(deep), "volumes/a-rather-long-folder-name-for-the-volumes/and-one-more-level-of-it");
	snprintf(p, sizeof(p), "mkdir -p '%s'", deep);
	if (system(p) != 0)
		exit(2);
	snprintf(usb, sizeof(usb), "%s/usbA", deep);
	snprintf(hdd, sizeof(hdd), "%s/hddX", deep);
	snprintf(other, sizeof(other), "%s/other", deep);
	mkdir(usb, 0755);
	mkdir(hdd, 0755);
	mkdir(other, 0755);
	snprintf(p, sizeof(p), "%s/movie.webm", usb);
	write_file(p, "WEBM", 4);
	snprintf(p, sizeof(p), "%s0", usb);  /* (a sibling "usbA0": /dev_usb0000/... must not reach it) */
	mkdir(p, 0755);
	snprintf(p, sizeof(p), "%s0/movie.webm", usb);
	write_file(p, "NOPE", 4);
	snprintf(p, sizeof(p), "%s/f.txt", hdd);
	write_file(p, "hdd!", 4);
	unset_env();
	snprintf(env, sizeof(env), "%s=Stick:usb; %s/missing=Gone:usb ;%s=:hdd;%s=Mine:other", usb, deep, hdd, other);
	setenv("MP_SIM_VOLUMES", env, 1);
	path_in(p, sizeof(p), "data/sim");
	setenv("MP_SIM_DATA", p, 1);
	CHECK(mp_sim_init(0, NULL) == 0, "init with four volumes");
	n = mp_volumes(v, 8);
	CHECK(n == 3, "%d volumes, not 3 (the missing folder left out)", n);
	if (n == 3) {
		CHECK(!strcmp(v[0].path, "/dev_usb000") && !strcmp(v[0].label, "Stick") && v[0].kind == MP_VOL_USB, "volume 0: %s %s %d",
		      v[0].path, v[0].label, v[0].kind);
		CHECK(!strcmp(v[1].path, "/dev_hdd0") && !strcmp(v[1].label, "Interne Festplatte") && v[1].kind == MP_VOL_HDD,
		      "volume 1: %s %s %d", v[1].path, v[1].label, v[1].kind);
		CHECK(!strcmp(v[2].path, "/dev_sim0") && !strcmp(v[2].label, "Mine") && v[2].kind == MP_VOL_OTHER, "volume 2: %s %s %d",
		      v[2].path, v[2].label, v[2].kind);
		for (k = 0; k < 3; k++)
			CHECK(v[k].total_bytes > 0 && v[k].free_bytes > 0 && v[k].free_bytes <= v[k].total_bytes, "volume %d's sizes", k);
	}
	CHECK(mp_volumes(v, 1) == 1 && mp_volumes(v, 0) == 0, "mp_volumes' limit");
	n = mp_listdir("/dev_usb000", e, 8);
	for (k = 0; k < n; k++)
		found |= !strcmp(e[k].name, "movie.webm") && e[k].size == 4;
	CHECK(n == 1 && found, "/dev_usb000 listed: %d entries", n);
	f = mp_fopen("/dev_hdd0/f.txt");
	CHECK(f && mp_fread(f, got, 16) == 4 && !memcmp(got, "hdd!", 4), "/dev_hdd0/f.txt read");
	mp_fclose(f);
	CHECK(mp_save_file("/dev_usb000/new.cfg", "cfg", 3) == 0, "save onto /dev_usb000");
	snprintf(p, sizeof(p), "%s/new.cfg", usb);
	CHECK(access(p, R_OK) == 0, "the save onto /dev_usb000 is not in the volume's folder");
	CHECK(mp_load_file("/dev_usb000/new.cfg", got, 16) == 3, "load from /dev_usb000");
	CHECK(mp_fopen("/dev_usb0000/movie.webm") == NULL && mp_listdir("/dev_usb001", e, 8) < 0, "a name that is no volume mapped");
	path_in(p, sizeof(p), "data/sim");
	CHECK(!strcmp(mp_data_dir(), p) && access(p, W_OK) == 0, "the data folder %s (made: %d)", mp_data_dir(), access(p, W_OK) == 0);
	mp_sim_finish("OK", 0);

	unset_env();
	setenv("MP_SIM_VOLUMES", "/tmp=Odd:floppy", 1);
	CHECK(mp_sim_init(0, NULL) < 0, "a volume of the kind floppy was taken");
	mp_sim_finish("FAILED", 2);

	/* the default: ~/Library/Caches/tee-player-media as USB 1 (HOME moved to the scratch folder) */
	unset_env();
	snprintf(oldhome, sizeof(oldhome), "%s", h ? h : "");
	path_in(home, sizeof(home), "home");
	snprintf(p, sizeof(p), "mkdir -p '%s/Library/Caches/tee-player-media'", home);
	if (system(p) != 0)
		exit(2);
	setenv("HOME", home, 1);
	CHECK(mp_sim_init(0, NULL) == 0, "init with the default volume");
	n = mp_volumes(v, 8);
	CHECK(n == 1 && !strcmp(v[0].path, "/dev_usb000") && !strcmp(v[0].label, "USB 1"), "the default volume: %d", n);
	snprintf(p, sizeof(p), "%s/Library/Caches/tee-player-sim", home);
	CHECK(!strcmp(mp_data_dir(), p), "the default data folder %s", mp_data_dir());
	mp_sim_finish("OK", 0);
	setenv("HOME", oldhome, 1);
}

/* ---- the script and the virtual clock ---------------------------------------------------------------------------- */

typedef struct {
	int key, down;
	int64_t t;                           /* from the clock's start, us */
} want_ev;

static int64_t frame_time(int64_t k)     /* the clock after k frames, from its start */
{
	return k * 1001000000LL / 60000;
}

static void sleep_fn(void *arg)          /* another thread's mp_sleep_us */
{
	(void)arg;
	mp_sleep_us(20000);
}

static void write_script(const char *name, const char *text, char *path, size_t len)
{
	path_in(path, len, name);
	write_file(path, text, strlen(text));
}

static void test_script(void)
{
	static const want_ev want[] = {
		{ MP_KEY_DOWN, 1, 500000 }, { MP_KEY_DOWN, 0, 550000 },
		{ MP_KEY_RIGHT, 1, 550000 }, { MP_KEY_RIGHT, 0, 1350000 },
		{ MP_KEY_OK, 1, 1350000 }, { MP_KEY_OK, 0, 1450000 },
		{ MP_KEY_OK, 1, 1570000 }, { MP_KEY_OK, 0, 1620000 },          /* cross */
		{ MP_KEY_BACK, 1, 1620000 }, { MP_KEY_BACK, 0, 1670000 },      /* circle */
		{ MP_KEY_OPTIONS, 1, 1670000 }, { MP_KEY_OPTIONS, 0, 1720000 },/* triangle */
	};
	const int nwant = (int)(sizeof(want) / sizeof(want[0]));
	char script[1200], shots[1200], logp[1200], line[512], path[2048], last[512];
	mp_input_event ev[64];
	int64_t prev = 0, now, t_shot = -1, t_quit = -1, t_done = -1, t_ovon = -1, t_ovoff = -1, t_stick = -1;
	int got = 0, order_ok = 1, time_ok = 1, late_ok = 1, nshots = 0, k, frame;
	float x, y;
	FILE *lf;

	write_script("s1.txt",
	             "# the test script\n"
	             "wait 500\n"
	             "press down\n"
	             "hold right 800\n"
	             "down ok\n"
	             "wait 100\n"
	             "up ok   # the edge alone\n"
	             "stick 0.1 0.1\n"
	             "wait 20\n"
	             "stick 1 0\n"
	             "shot home.png\n"
	             "overlay on\n"
	             "wait 100\n"
	             "overlay off\n"
	             "press cross\n"
	             "press circle\n"
	             "press triangle\n"
	             "quit\n"
	             "wait 50\n"
	             "end\n"
	             "press up\n", script, sizeof(script));
	path_in(shots, sizeof(shots), "shots");
	path_in(logp, sizeof(logp), "s1.log");
	unset_env();
	setenv("MP_SIM_SCRIPT", script, 1);
	setenv("MP_SIM_SHOT_DIR", shots, 1);
	setenv("MP_SIM_CLOCK", "23:59", 1);
	setenv("MP_SIM_LOG", logp, 1);
	CHECK(mp_sim_init(0, NULL) == 0, "init with the script");
	CHECK(mp_sim_virtual() && mp_time_us() == MP_SIM_CLOCK_BASE_US, "the virtual clock does not start at its base");
	for (frame = 1; frame <= 200 && t_done < 0; frame++) {
		const int64_t t = mp_sim_frame_done() - MP_SIM_CLOCK_BASE_US;
		int n;

		now = mp_time_us() - MP_SIM_CLOCK_BASE_US;
		if (t != frame_time(frame) || now != t) {
			CHECK(0, "frame %d: the clock is %lld / %lld, not %lld", frame, (long long)t, (long long)now,
			      (long long)frame_time(frame));
			break;
		}
		n = mp_input_poll(ev, 64);
		for (k = 0; k < n; k++, got++) {
			const int64_t et = ev[k].time_us - MP_SIM_CLOCK_BASE_US;

			if (got >= nwant || ev[k].key != want[got].key || ev[k].down != want[got].down)
				order_ok = 0;
			else if (et != want[got].t)
				time_ok = 0;
			if (!(et <= now && et > prev))           /* handed out at the first frame at or after its time */
				late_ok = 0;
		}
		mp_input_stick(&x, &y);
		if (now < 1470000)
			CHECK(x == 0.f && y == 0.f, "the stick inside its dead zone is %.3f %.3f at %lld", (double)x, (double)y, (long long)now);
		else if (t_stick < 0) {
			t_stick = now;
			CHECK(fabsf(x - 1.f) < 1e-6f && y == 0.f, "the stick (1, 0) is %.3f %.3f", (double)x, (double)y);
		}
		while (mp_test_shot_request(path, sizeof(path))) {
			nshots++;
			if (t_shot < 0)
				t_shot = now;
			snprintf(line, sizeof(line), "%s/home.png", shots);
			CHECK(!strcmp(path, line), "the shot's path %s", path);
		}
		if (mp_overlay_active() && t_ovon < 0)
			t_ovon = now;
		if (!mp_overlay_active() && t_ovon >= 0 && t_ovoff < 0)
			t_ovoff = now;
		if (mp_quit_requested() && t_quit < 0)
			t_quit = now;
		if (mp_test_script_done())
			t_done = now;
		prev = now;
	}
	CHECK(got == nwant && order_ok, "%d events of %d, in order %d", got, nwant, order_ok);
	CHECK(time_ok, "an event's time is not its time in the script");
	CHECK(late_ok, "an event came out before its time or a frame late");
	CHECK(nshots == 1 && t_shot == frame_time((1470000LL * 60000 + 1001000000 - 1) / 1001000000), "the shot: %d at %lld", nshots,
	      (long long)t_shot);
	CHECK(t_ovon >= 1470000 && t_ovon < 1470000 + 16684 && t_ovoff >= 1570000 && t_ovoff < 1570000 + 16684,
	      "the overlay: on at %lld, off at %lld", (long long)t_ovon, (long long)t_ovoff);
	CHECK(t_quit >= 1720000 && t_quit < 1720000 + 16684, "quit at %lld", (long long)t_quit);
	CHECK(t_done >= 1770000 && t_done < 1770000 + 16684, "the script's end at %lld", (long long)t_done);
	{
		int h = -1, m = -1;

		CHECK(mp_clock_local(&h, &m) == 0 && h == 23 && m == 59, "the wall clock %02d:%02d, not 23:59", h, m);
		for (k = 0; k < 3600; k++)               /* 3600 frames: 60.06 s on */
			mp_sim_frame_done();
		CHECK(mp_clock_local(&h, &m) == 0 && h == 0 && m == 0, "the wall clock a minute later %02d:%02d, not 00:00", h, m);
	}
	CHECK(mp_input_poll(ev, 64) == 0, "an event after the script's end (the line after \"end\" was read)");
	{
		const int64_t t0 = mp_time_us();
		mp_thread *t;

		mp_sleep_us(10000);
		CHECK(mp_time_us() - t0 == 10000, "mp_sleep_us(10000) of the UI thread moved the clock by %lld", (long long)(mp_time_us() - t0));
		t = mp_thread_start(sleep_fn, NULL, MP_PRIO_READER, 0, "test_sleep");
		mp_thread_join(t);
		CHECK(mp_time_us() - t0 == 10000, "another thread's mp_sleep_us moved the clock (%lld)", (long long)(mp_time_us() - t0));
	}
	mp_sim_finish("OK", 0);
	lf = fopen(logp, "r");
	last[0] = 0;
	k = 0;
	if (lf) {
		while (fgets(line, sizeof(line), lf)) {
			k |= strstr(line, "(Mac simulator) start:") != NULL;
			snprintf(last, sizeof(last), "%s", line);
		}
		fclose(lf);
	}
	CHECK(k && strstr(last, "] TEEMP RUN END: OK (version 0.0.2, mp_main 0, quit script)\n") != NULL,
	      "the log file: start line %d, last line %s", k, last);
}

/* the input's details: the enter button, the limit of a poll, two shots at once, a name with blanks, the time limit */
static void test_script_more(void)
{
	char script[1200], shots[1200], path[2048], want1[1400], want2[1400];
	mp_input_event ev[4];
	int k, n, got = 0;

	write_script("s2.txt", "press cross\npress circle\nshot one.png\nshot /tmp/two shot.png\nend\n", script, sizeof(script));
	path_in(shots, sizeof(shots), "shots2");
	unset_env();
	setenv("MP_SIM_SCRIPT", script, 1);
	setenv("MP_SIM_SHOT_DIR", shots, 1);
	setenv("MP_SIM_ENTER", "circle", 1);
	CHECK(mp_sim_init(0, NULL) == 0, "init (circle confirms)");
	for (k = 0; k < 10; k++)
		mp_sim_frame_done();
	n = mp_input_poll(ev, 2);
	CHECK(n == 2 && ev[0].key == MP_KEY_BACK && ev[0].down && ev[1].key == MP_KEY_BACK && !ev[1].down,
	      "circle confirms: cross is not BACK (%d events)", n);
	n = mp_input_poll(ev, 4);
	CHECK(n == 2 && ev[0].key == MP_KEY_OK && ev[0].down && ev[1].key == MP_KEY_OK && !ev[1].down,
	      "circle confirms: circle is not OK (%d events)", n);
	snprintf(want1, sizeof(want1), "%s/one.png", shots);
	snprintf(want2, sizeof(want2), "/tmp/two shot.png");
	CHECK(!mp_test_script_done(), "the script ended before its shots were taken");
	CHECK(mp_test_shot_request(path, sizeof(path)) == 1 && !strcmp(path, want1), "the first of two shots: %s", path);
	CHECK(!mp_test_script_done(), "the script ended before its second shot was taken");
	CHECK(mp_test_shot_request(path, sizeof(path)) == 1 && !strcmp(path, want2), "the second shot (a name with a blank): %s", path);
	got = mp_test_shot_request(path, sizeof(path));
	CHECK(got == 0 && mp_test_script_done(), "a third shot (%d) or the script not ended", got);
	mp_sim_finish("OK", 0);

	unset_env();
	setenv("MP_SIM_LIMIT_S", "1", 1);
	CHECK(mp_sim_init(0, NULL) == 0, "init with a limit of 1 s");
	for (k = 1; k <= 61 && !mp_quit_requested(); k++)
		mp_sim_frame_done();
	CHECK(k == 61, "the limit of 1 s came after %d frames, not 60", k);
	mp_sim_finish("OK", 0);
}

static void test_script_errors(void)
{
	static const char *const bad[] = {
		"jump 5\n", "wait -5\n", "wait\n", "wait 5 6\n", "press nokey\n", "press\n", "hold up\n", "hold up x\n",
		"stick 2 0\n", "stick 0.5\n", "overlay maybe\n", "shot\n", "end now\n", "down\n", "quit 3\n",
		"wait 100\nwait 200\npress ok\nhold left 50 50\n",
	};
	char script[1200];
	size_t i;

	for (i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
		write_script("bad.txt", bad[i], script, sizeof(script));
		unset_env();
		setenv("MP_SIM_SCRIPT", script, 1);
		CHECK(mp_sim_init(0, NULL) < 0, "the wrong script \"%.*s\" was taken", (int)strcspn(bad[i], "\n"), bad[i]);
		mp_sim_finish("FAILED", 2);
	}
	unset_env();
	setenv("MP_SIM_SCRIPT", "/nonexistent/script.txt", 1);
	CHECK(mp_sim_init(0, NULL) < 0, "an absent script was taken");
	mp_sim_finish("FAILED", 2);
}

/* ---- the real clock ---------------------------------------------------------------------------------------------- */

static void test_realtime(void)
{
	char script[1200];
	mp_input_event ev[4];
	int64_t t0, r0, dt, rdt;
	int k, n = 0;

	write_script("s3.txt", "wait 100\npress ok\n", script, sizeof(script));
	unset_env();
	setenv("MP_SIM_REALTIME", "1", 1);
	setenv("MP_SIM_SCRIPT", script, 1);
	CHECK(mp_sim_init(0, NULL) == 0 && !mp_sim_virtual(), "init on the real clock");
	t0 = mp_time_us();
	r0 = real_now_us();
	usleep(50000);
	dt = mp_time_us() - t0;
	rdt = real_now_us() - r0;
	CHECK(llabs((long long)(dt - rdt)) < 5000, "the real clock moved %lld us in %lld us", (long long)dt, (long long)rdt);
	mp_sim_frame_done();                     /* (the first frame starts the pacing) */
	r0 = real_now_us();
	for (k = 0; k < 20; k++) {
		mp_sim_frame_done();
		n += mp_input_poll(ev, 4);
	}
	rdt = real_now_us() - r0;
	CHECK(rdt > 290000 && rdt < 450000, "20 frames took %lld us, not about 333667", (long long)rdt);
	CHECK(n >= 1 && mp_time_us() - MP_SIM_CLOCK_BASE_US >= 100000, "the script's press at 100 ms on the real clock: %d events", n);
	mp_sim_finish("OK", 0);
}

int main(int argc, char **argv)
{
	if (argc < 2) {
		fprintf(stderr, "usage: test_plat_mac SCRATCH-FOLDER\n");
		return 2;
	}
	snprintf(scratch, sizeof(scratch), "%s", argv[1]);
	mkdir(scratch, 0755);

	unset_env();
	test_threads();                          /* (without mp_sim_init: the real clock) */
	test_conds("real clock");
	test_files();
	CHECK(mp_sim_init(0, NULL) == 0, "init with nothing set");
	test_conds("virtual clock");
	mp_sim_finish("OK", 0);
	test_volumes();
	test_script();
	test_script_more();
	test_script_errors();
	test_realtime();
	if (fails) {
		printf("test_plat_mac: %d of %d checks failed\n", fails, checks);
		return 1;
	}
	printf("test_plat_mac: all %d checks passed\n", checks);
	return 0;
}
