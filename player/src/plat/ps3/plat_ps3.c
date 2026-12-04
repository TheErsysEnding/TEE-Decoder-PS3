/* plat_ps3.c - TEE Media Player PS3: mp_plat.h on the PS3 with PSL1GHT (leaf 1.5); plat_ps3.h has what the other
   files of src/plat/ps3 use besides.

   - time: sysGetSystemTime (microseconds since the console's boot); the wall clock from sysGetCurrentTime (UTC) with
     the system's time zone and summer time;
   - threads: lv2 PPU threads, joinable, MP_PRIO_* mapped to lv2 priorities (plat_ps3.h); mutexes and condition
     variables are lv2's (sys_mutex with priority order, sys_cond with a time limit). An lv2 condition variable belongs
     to one mutex from its creation: mp_cond makes it at its first wait, with that wait's mutex;
   - files: the lv2 file system calls (64-bit offsets, files above 4 GB on the HDD; FAT32 sticks end at 4 GB - 1),
     unbuffered - the callers read in large pieces; directories with stat for size and date;
   - volumes: /dev_usb000 - /dev_usb007 when they can be opened, then /dev_hdd0; their sizes come from a thread of
     low priority (a FAT32 disk's free space can take seconds to count), so the first look may say 0 (unknown);
   - the pad: every connected pad merged (a key is down while any pad holds it), cross or circle confirms as the
     system's setting says, the left stick with a round dead zone; all keys up while the system has the pad (the PS
     button menu) - so that no key stays down in the UI;
   - the system's callbacks: the exit request (mp_quit_requested) and the PS button menu (mp_overlay_active), run by
     sysUtilCheckCallback inside mp_input_poll / mp_plat_poll;
   - the log: /dev_hdd0/tmp/teemp/log.txt (one write per line; the start before's as log-prev.txt) and the TTY;
   - tests: screenshots and AUTOQUIT by flag files (plat_ps3.h). */
#include "mp_plat.h"
#include "plat_ps3.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <ppu-lv2.h>
#include <ppu-types.h>
#include <io/pad.h>
#include <lv2/sysfs.h>
#include <lv2/systime.h>
#include <sys/cond.h>
#include <sys/file.h>
#include <sys/memory.h>
#include <sys/mutex.h>
#include <sys/systime.h>
#include <sys/thread.h>
#include <sysmodule/sysmodule.h>
#include <sysutil/sysutil.h>

#define LV2_ETIMEDOUT     0x8001000Bu
#define MODE_FMT          0170000
#define MODE_DIR          0040000
#define PATH_MAX_LEN      1088            /* a folder's path (< 1024) + "/" + a name (< 256) */
#define LOG_PATH          MP_PS3_WORK_DIR "/log.txt"
#define LOG_PREV_PATH     MP_PS3_WORK_DIR "/log-prev.txt"
#define FLAGS_DIR         MP_PS3_WORK_DIR "/flags"
#define DEFAULT_DATA_DIR  "/dev_hdd0/game/" MP_PS3_TITLE_ID "/USRDIR"
#define THREAD_STACK_DEF  (256 * 1024)
#define THREAD_STACK_MIN  (64 * 1024)
#define COMPLAIN_MAX      8               /* the same complaint: only the first ones are logged */
#define PADS              7
#define DEAD_ZONE         0.24f           /* the left stick: a round dead zone, a fraction of the full deflection */
#define EVENTS            256
#define MAX_VOLS          9
#define USB_PORTS         8
#define SIZE_REFRESH_US   120000000       /* the volumes' sizes are asked again after 2 minutes */

/* ---- time ------------------------------------------------------------------------------------------------------ */

static int64_t start_us;                 /* mp_time_us at mp_ps3_init */
static int tz_offset_s;                  /* local time = UTC + this (the system's time zone and summer time) */

int64_t mp_time_us(void)
{
	return (int64_t)sysGetSystemTime();
}

void mp_sleep_us(int64_t us)
{
	if (us <= 0) {
		sysThreadYield();
		return;
	}
	while (us > 0) {
		const u32 part = us > 1000000000 ? 1000000000u : (u32)us;

		sysUsleep(part);
		us -= part;
	}
}

static int64_t local_seconds(void)       /* seconds since 1970 in the local time zone, 0 if the clock fails */
{
	u64 sec = 0, nsec = 0;

	if (sysGetCurrentTime(&sec, &nsec) != 0)
		return 0;
	return (int64_t)sec + tz_offset_s;
}

int mp_clock_local(int *hour, int *minute)
{
	int64_t t = local_seconds();

	if (t <= 0)
		return -1;
	t %= 86400;
	if (hour)
		*hour = (int)(t / 3600);
	if (minute)
		*minute = (int)(t / 60 % 60);
	return 0;
}

/* ---- the log ----------------------------------------------------------------------------------------------------- */

static s32 log_fd = -1;
static sys_mutex_t log_lock;
static int log_lock_ok, log_ended;
static int64_t log_last_us;              /* when the last line was written */
static volatile int64_t log_held_since;  /* (the watch: when the log's lock was taken, 0 while free) */

/* the log file only - no TTY: on the console nothing drains it (TEE's test apps never write there), and the player
   stood still for good after about 24 KB of TTY output since the console's start (2 Dec 2026, 22:17) - with the log's
   lock held, every thread that logs then waits */
static void log_write(const char *s, size_t len)
{
	u64 w = 0;

	if (log_fd >= 0)
		sysLv2FsWrite(log_fd, s, len, &w);
}

/* V0.0.2: the lines go through a ring that a writer thread of its own empties into the file every LOG_EVERY_US - no
   thread that logs waits for the disk (on the console a write can take tens of milliseconds, and the UI thread's
   frames are 16.7 ms); a full ring drops lines and says how many. Before the writer runs and after it stopped, lines
   are written at once. */
#define LOG_RING     (128 * 1024)
#define LOG_EVERY_US 50000
static char log_ring[LOG_RING];
static int log_head, log_used, log_dropped;  /* (under log_lock) */
static volatile int log_async;

static int log_format(char *line, int cap, const char *fmt, va_list ap)
{
	const int64_t up = start_us ? mp_time_us() - start_us : 0;
	const int64_t t = local_seconds();
	int n;

	n = snprintf(line, (size_t)cap, "%02d:%02d:%02d +%5d.%03d  ", (int)(t / 3600 % 24), (int)(t / 60 % 60),
	             (int)(t % 60), (int)(up / 1000000), (int)(up / 1000 % 1000));
	if (n < 0)
		n = 0;
	vsnprintf(line + n, (size_t)(cap - n - 1), fmt, ap);
	n = (int)strlen(line);
	line[n++] = '\n';
	return n;
}

/* (under log_lock) a line into the ring, or counted as dropped */
static void ring_put(const char *line, int n)
{
	int at, first;

	if (n > LOG_RING - log_used) {
		log_dropped++;
		return;
	}
	at = (log_head + log_used) % LOG_RING;
	first = n < LOG_RING - at ? n : LOG_RING - at;
	memcpy(log_ring + at, line, (size_t)first);
	memcpy(log_ring, line + first, (size_t)(n - first));
	log_used += n;
}

void mp_log(const char *fmt, ...)
{
	char line[1024];
	va_list ap;
	int n;

	va_start(ap, fmt);
	n = log_format(line, (int)sizeof(line), fmt, ap);
	va_end(ap);
	if (log_lock_ok)
		sysMutexLock(log_lock, 0);
	log_held_since = mp_time_us();
	if (!log_ended) {
		if (log_async)
			ring_put(line, n);
		else
			log_write(line, (size_t)n);
		log_last_us = mp_time_us();
	}
	log_held_since = 0;
	if (log_lock_ok)
		sysMutexUnlock(log_lock);
}

/* (under log_lock) takes up to cap bytes out of the ring into buf; returns how many */
static int ring_take(char *buf, int cap)
{
	int n = log_used < cap ? log_used : cap, first;

	first = n < LOG_RING - log_head ? n : LOG_RING - log_head;
	memcpy(buf, log_ring + log_head, (size_t)first);
	memcpy(buf + first, log_ring, (size_t)(n - first));
	log_head = (log_head + n) % LOG_RING;
	log_used -= n;
	return n;
}

static void complain(int *count, const char *what, s32 rc)
{
	if (++*count <= COMPLAIN_MAX)
		mp_log("plat: %s failed (0x%08x)%s", what, (unsigned)rc, *count == COMPLAIN_MAX ? " - not logged again" : "");
}

/* ---- threads ----------------------------------------------------------------------------------------------------- */

struct mp_thread {
	sys_ppu_thread_t id;
	void (*fn)(void *arg);
	void *arg;
	char name[28];                       /* lv2's limit is 27 characters */
};

int mp_ps3_prio(int mp_prio)
{
	switch (mp_prio) {
	case MP_PRIO_AUDIO:
		return MP_PS3_PRIO_AUDIO;
	case MP_PRIO_UI:
		return MP_PS3_PRIO_UI;
	case MP_PRIO_READER:
		return MP_PS3_PRIO_READER;
	default:
		return MP_PS3_PRIO_LOW;
	}
}

static void thread_entry(void *a)
{
	mp_thread *t = a;

	t->fn(t->arg);
	sysThreadExit(0);
}

mp_thread *mp_thread_start(void (*fn)(void *arg), void *arg, int prio, size_t stack, const char *name)
{
	mp_thread *t;
	u64 size;
	s32 rc;

	if (!fn || !(t = calloc(1, sizeof(*t))))
		return NULL;
	t->fn = fn;
	t->arg = arg;
	snprintf(t->name, sizeof(t->name), "%s", name && name[0] ? name : "mp_thread");
	size = stack ? (u64)stack : THREAD_STACK_DEF;
	if (size < THREAD_STACK_MIN)
		size = THREAD_STACK_MIN;
	size = (size + 0x3FFF) & ~(u64)0x3FFF;
	rc = sysThreadCreate(&t->id, thread_entry, t, mp_ps3_prio(prio), size, THREAD_JOINABLE, t->name);
	if (rc != 0) {
		mp_log("plat: thread %s (priority %d, %u KB stack) did not start (0x%08x)", t->name, mp_ps3_prio(prio),
		       (unsigned)(size >> 10), (unsigned)rc);
		free(t);
		return NULL;
	}
	return t;
}

void mp_thread_join(mp_thread *t)
{
	u64 ret = 0;

	if (!t)
		return;
	sysThreadJoin(t->id, &ret);
	free(t);
}

/* ---- the log's writer (V0.0.2: see LOG_RING) ------------------------------------------------------------------- */
static mp_thread *log_th;
static volatile int log_quit;

/* the ring into the file (the writer thread, and the finish once it stopped) */
static void log_drain(void)
{
	static char chunk[32 * 1024];
	char note[96];
	int n, dropped, k;

	for (;;) {
		if (log_lock_ok)
			sysMutexLock(log_lock, 0);
		n = ring_take(chunk, (int)sizeof(chunk));
		dropped = log_dropped;
		log_dropped = 0;
		if (log_lock_ok)
			sysMutexUnlock(log_lock);
		if (n > 0)
			log_write(chunk, (size_t)n);
		if (dropped) {
			k = snprintf(note, sizeof(note), "(plat: %d log lines dropped - the ring was full)\n", dropped);
			log_write(note, (size_t)k);
		}
		if (n < (int)sizeof(chunk))
			break;
	}
}

static void log_writer(void *arg)
{
	(void)arg;
	while (!log_quit) {
		mp_sleep_us(LOG_EVERY_US);
		log_drain();
	}
	log_drain();
}

static void log_writer_start(void)
{
	log_th = mp_thread_start(log_writer, NULL, MP_PRIO_READER, 64 * 1024, "log");
	if (!log_th)
		return;
	if (log_lock_ok)
		sysMutexLock(log_lock, 0);
	log_async = 1;
	if (log_lock_ok)
		sysMutexUnlock(log_lock);
}

static void log_writer_stop(void)
{
	if (!log_th)
		return;
	log_quit = 1;
	mp_thread_join(log_th);
	log_th = NULL;
	if (log_lock_ok)
		sysMutexLock(log_lock, 0);
	log_async = 0;                       /* (lines from now on straight to the file) */
	if (log_lock_ok)
		sysMutexUnlock(log_lock);
	log_drain();
}

/* ---- mutexes and condition variables ----------------------------------------------------------------------------- */

struct mp_mutex {
	sys_mutex_t id;
};

struct mp_cond {
	sys_cond_t id;
	sys_mutex_t bound;                   /* the mutex the lv2 object belongs to */
	int created;                         /* (atomic) 1 once id is made */
};

static int mutex_errors, cond_errors;

mp_mutex *mp_mutex_new(void)
{
	sys_mutex_attr_t attr;
	mp_mutex *m = calloc(1, sizeof(*m));
	s32 rc;

	if (!m)
		return NULL;
	memset(&attr, 0, sizeof(attr));
	/* priority inheritance (the driver, 2 Dec): the audio thread (priority 200) shares short locks with the UI and the
	   reader; a holder of lower priority runs at the waiter's priority until it lets go - no inversion */
	attr.attr_protocol = SYS_MUTEX_PROTOCOL_PRIO_INHERIT;
	attr.attr_recursive = SYS_MUTEX_ATTR_NOT_RECURSIVE;
	attr.attr_pshared = SYS_MUTEX_ATTR_NOT_PSHARED;
	attr.attr_adaptive = SYS_MUTEX_ATTR_NOT_ADAPTIVE;
	memcpy(attr.name, "mp_mtx", 7);
	if ((rc = sysMutexCreate(&m->id, &attr)) != 0) {
		complain(&mutex_errors, "sysMutexCreate", rc);
		free(m);
		return NULL;
	}
	return m;
}

void mp_mutex_lock(mp_mutex *m)
{
	const s32 rc = sysMutexLock(m->id, 0);

	if (rc != 0)
		complain(&mutex_errors, "sysMutexLock", rc);
}

void mp_mutex_unlock(mp_mutex *m)
{
	const s32 rc = sysMutexUnlock(m->id);

	if (rc != 0)
		complain(&mutex_errors, "sysMutexUnlock", rc);
}

void mp_mutex_free(mp_mutex *m)
{
	s32 rc;

	if (!m)
		return;
	if ((rc = sysMutexDestroy(m->id)) != 0)  /* (EBUSY while a condition variable still belongs to it) */
		complain(&mutex_errors, "sysMutexDestroy", rc);
	free(m);
}

mp_cond *mp_cond_new(void)
{
	return calloc(1, sizeof(mp_cond));
}

/* with m held: the lv2 object of c, made for m at the first wait; -1 if c belongs to another mutex */
static int cond_bind(mp_cond *c, mp_mutex *m)
{
	sys_cond_attr_t attr;
	s32 rc;

	if (__atomic_load_n(&c->created, __ATOMIC_ACQUIRE))
		return c->bound == m->id ? 0 : -1;
	memset(&attr, 0, sizeof(attr));
	attr.attr_pshared = SYS_COND_ATTR_PSHARED;        /* (0x200: PSL1GHT's name for lv2's "not shared") */
	memcpy(attr.name, "mp_cond", 8);
	if ((rc = sysCondCreate(&c->id, m->id, &attr)) != 0) {
		complain(&cond_errors, "sysCondCreate", rc);
		return -1;
	}
	c->bound = m->id;
	__atomic_store_n(&c->created, 1, __ATOMIC_RELEASE);
	return 0;
}

int mp_cond_wait(mp_cond *c, mp_mutex *m, int64_t timeout_us)
{
	s32 rc;

	if (timeout_us == 0)
		return 1;
	if (cond_bind(c, m) != 0) {
		/* no lv2 object (another mutex than at the first wait, or none could be made): a short sleep, reported
		   as a wake-up (the caller looks at its condition again) */
		complain(&cond_errors, "mp_cond_wait (a condition variable used with a second mutex)", 0);
		mp_mutex_unlock(m);
		mp_sleep_us(timeout_us > 0 && timeout_us < 1000 ? timeout_us : 1000);
		mp_mutex_lock(m);
		return timeout_us > 0 && timeout_us <= 1000 ? 1 : 0;
	}
	rc = sysCondWait(c->id, timeout_us < 0 ? 0 : (u64)timeout_us);   /* (lv2: 0 = no time limit) */
	if (rc == 0)
		return 0;
	if ((u32)rc == LV2_ETIMEDOUT)
		return 1;
	complain(&cond_errors, "sysCondWait", rc);
	return 0;
}

void mp_cond_signal(mp_cond *c)
{
	if (__atomic_load_n(&c->created, __ATOMIC_ACQUIRE))   /* (none made yet: nobody waits) */
		sysCondSignal(c->id);
}

void mp_cond_broadcast(mp_cond *c)
{
	if (__atomic_load_n(&c->created, __ATOMIC_ACQUIRE))
		sysCondBroadcast(c->id);
}

void mp_cond_free(mp_cond *c)
{
	s32 rc;

	if (!c)
		return;
	if (c->created && (rc = sysCondDestroy(c->id)) != 0)
		complain(&cond_errors, "sysCondDestroy", rc);
	free(c);
}

/* ---- files ------------------------------------------------------------------------------------------------------- */

struct mp_file {
	s32 fd;
	int64_t pos, size;
};

mp_file *mp_fopen(const char *path)
{
	sysFSStat st;
	mp_file *f;
	s32 fd;

	if (!path || !path[0] || sysLv2FsOpen(path, SYS_O_RDONLY, &fd, 0, NULL, 0) != 0)
		return NULL;
	if (sysLv2FsFStat(fd, &st) != 0 || (st.st_mode & MODE_FMT) == MODE_DIR || !(f = malloc(sizeof(*f)))) {
		sysLv2FsClose(fd);
		return NULL;
	}
	f->fd = fd;
	f->pos = 0;
	f->size = (int64_t)st.st_size;
	return f;
}

int64_t mp_fread(mp_file *f, void *buf, int64_t n)
{
	int64_t total = 0;
	u64 got;

	if (!f || !buf || n < 0)
		return -1;
	while (total < n) {
		got = 0;
		if (sysLv2FsRead(f->fd, (char *)buf + total, (u64)(n - total), &got) != 0)
			return total > 0 ? total : -1;
		if (got == 0)
			break;                       /* the end */
		total += (int64_t)got;
		f->pos += (int64_t)got;
	}
	return total;
}

int mp_fseek(mp_file *f, int64_t offset)
{
	u64 pos = 0;

	if (!f || offset < 0 || sysLv2FsLSeek64(f->fd, (u64)offset, 0 /* SEEK_SET */, &pos) != 0)
		return -1;
	f->pos = (int64_t)pos;
	return 0;
}

int64_t mp_ftell(const mp_file *f)
{
	return f ? f->pos : -1;
}

int64_t mp_fsize(const mp_file *f)
{
	return f ? f->size : -1;
}

void mp_fclose(mp_file *f)
{
	if (!f)
		return;
	sysLv2FsClose(f->fd);
	free(f);
}

static int64_t load_one(const char *path, void *buf, int64_t max)
{
	mp_file *f = mp_fopen(path);
	int64_t n, size;

	if (!f)
		return -1;
	size = f->size;
	if (size > max) {                    /* (not the whole file: nothing) */
		mp_fclose(f);
		return -3;
	}
	n = mp_fread(f, buf, size);
	mp_fclose(f);
	return n == size ? n : -2;
}

/* the whole file into buf (at most max bytes): its size; -1 absent, -2 a read error, -3 larger than max. A file
   whose replacement was cut short (mp_save_file: only "<path>.tmp" there) is read from that. */
int64_t mp_load_file(const char *path, void *buf, int64_t max)
{
	char tmp[PATH_MAX_LEN];
	int64_t n;

	if (!path || !buf || max < 0)
		return -1;
	n = load_one(path, buf, max);
	if (n == -1 && snprintf(tmp, sizeof(tmp), "%s.tmp", path) < (int)sizeof(tmp))
		n = load_one(tmp, buf, max);
	return n;
}

/* written to "<path>.tmp" first, then put in the old one's place */
int mp_save_file(const char *path, const void *buf, int64_t size)
{
	char tmp[PATH_MAX_LEN];
	u64 w = 0;
	s32 fd;
	int ok;

	if (!path || (!buf && size > 0) || size < 0 || snprintf(tmp, sizeof(tmp), "%s.tmp", path) >= (int)sizeof(tmp))
		return -1;
	if (sysLv2FsOpen(tmp, SYS_O_WRONLY | SYS_O_CREAT | SYS_O_TRUNC, &fd, 0666, NULL, 0) != 0)
		return -1;
	ok = size == 0 || (sysLv2FsWrite(fd, buf, (u64)size, &w) == 0 && w == (u64)size);
	ok = sysLv2FsFsync(fd) == 0 && ok;
	sysLv2FsClose(fd);
	if (!ok)
		return -1;
	if (sysLv2FsRename(tmp, path) == 0)
		return 0;
	sysLv2FsUnlink(path);                /* (lv2 does not rename onto an existing file) */
	return sysLv2FsRename(tmp, path) == 0 ? 0 : -1;
}

static char data_dir[160] = DEFAULT_DATA_DIR;

static int is_dir(const char *path);

int mp_mkdir(const char *path)
{
	if (!path || !path[0])
		return -1;
	if (is_dir(path))
		return 0;
	return sysLv2FsMkdir(path, 0777) == 0 || is_dir(path) ? 0 : -1;
}

const char *mp_library_root(void)
{
	return "/dev_hdd0/TEE_mediaplayer";
}

const char *mp_data_dir(void)
{
	return data_dir;
}

static int join_path(char *out, size_t len, const char *dir, const char *name)
{
	const size_t d = strlen(dir);
	const int n = snprintf(out, len, "%s%s%s", dir, d && dir[d - 1] == '/' ? "" : "/", name);

	return n >= 0 && (size_t)n < len ? 0 : -1;
}

int mp_listdir(const char *path, mp_dirent *out, int max)
{
	char full[PATH_MAX_LEN];
	sysFSDirent e;
	sysFSStat st;
	u64 nread = 0;
	s32 fd;
	int n = 0;

	if (!path || !out || max < 0 || sysLv2FsOpenDir(path, &fd) != 0)
		return -1;
	while (n < max && sysLv2FsReadDir(fd, &e, &nread) == 0 && nread > 0) {
		mp_dirent *d = &out[n];
		size_t len;

		e.d_name[sizeof(e.d_name) - 1] = 0;
		len = strlen(e.d_name);
		if (len == 0 || len >= MP_NAME_MAX || !strcmp(e.d_name, ".") || !strcmp(e.d_name, ".."))
			continue;
		memcpy(d->name, e.d_name, len + 1);
		d->is_dir = e.d_type == 1;      /* (lv2: 1 a folder, 2 a file, 3 a link) */
		d->size = 0;
		d->mtime = 0;
		if (join_path(full, sizeof(full), path, e.d_name) == 0 && sysLv2FsStat(full, &st) == 0) {
			d->is_dir = (st.st_mode & MODE_FMT) == MODE_DIR;
			d->size = d->is_dir ? 0 : (int64_t)st.st_size;
			d->mtime = st.st_mtime > 0 ? (int64_t)st.st_mtime : 0;
		}
		n++;
	}
	sysLv2FsCloseDir(fd);
	return n;
}

static int is_dir(const char *path)
{
	sysFSStat st;

	return sysLv2FsStat(path, &st) == 0 && (st.st_mode & MODE_FMT) == MODE_DIR;
}

/* ---- volumes ----------------------------------------------------------------------------------------------------- */

LV2_SYSCALL fs_disk_free(const char *path, u64 *total, u64 *avail)   /* lv2's sys_fs_disk_free (840) */
{
	lv2syscall3(840, (u64)(uintptr_t)path, (u64)(uintptr_t)total, (u64)(uintptr_t)avail);
	return_to_user_prog(s32);
}

typedef struct {
	char path[64];
	int64_t total, free;
	int64_t asked_us;                    /* when the sizes were last asked for (0: never) */
	int known, want;
} vol_size;

static vol_size sizes[MAX_VOLS];
static int nsizes;
static mp_mutex *vol_lock;
static mp_cond *vol_cond;
static mp_thread *vol_thread;
static volatile int vol_stop, vol_done;

static void vol_query(const char *path, int64_t *total, int64_t *avail)
{
	u32 bs = 0;
	u64 blocks = 0, t = 0, a = 0;

	*total = *avail = 0;
	if (sysFsGetFreeSize(path, &bs, &blocks) == 0 && bs > 0)
		*avail = (int64_t)bs * (int64_t)blocks;
	if (fs_disk_free(path, &t, &a) == 0) {
		*total = (int64_t)t;
		if (*avail == 0)
			*avail = (int64_t)a;
	}
}

static void vol_sizer(void *arg)
{
	(void)arg;
	mp_mutex_lock(vol_lock);
	while (!vol_stop) {
		char path[64];
		int64_t total, avail, t0;
		int i, k = -1;

		for (i = 0; i < nsizes; i++)
			if (sizes[i].want) {
				k = i;
				break;
			}
		if (k < 0) {
			mp_cond_wait(vol_cond, vol_lock, 5000000);
			continue;
		}
		memcpy(path, sizes[k].path, sizeof(path));
		sizes[k].want = 0;
		mp_mutex_unlock(vol_lock);
		t0 = mp_time_us();
		vol_query(path, &total, &avail);
		mp_log("plat: %s: %lld MB, %lld MB free (asked in %lld ms)", path, (long long)(total >> 20),
		       (long long)(avail >> 20), (long long)((mp_time_us() - t0) / 1000));
		mp_mutex_lock(vol_lock);
		for (i = 0; i < nsizes; i++)
			if (!strcmp(sizes[i].path, path)) {
				sizes[i].total = total;
				sizes[i].free = avail;
				sizes[i].known = 1;
			}
	}
	vol_done = 1;
	mp_mutex_unlock(vol_lock);
}

static int dir_readable(const char *path)
{
	s32 fd;

	if (sysLv2FsOpenDir(path, &fd) != 0)
		return 0;
	sysLv2FsCloseDir(fd);
	return 1;
}

int mp_volumes(mp_volume *out, int max)
{
	char paths[MAX_VOLS][64];
	int kinds[MAX_VOLS];
	int n = 0, i, k, usb = 0, wake = 0;
	const int64_t now = mp_time_us();

	for (i = 0; i < USB_PORTS; i++) {
		snprintf(paths[n], sizeof(paths[n]), "/dev_usb%03d", i);
		if (dir_readable(paths[n]))
			kinds[n++] = MP_VOL_USB;
	}
	snprintf(paths[n], sizeof(paths[n]), "/dev_hdd0");
	if (dir_readable(paths[n]))
		kinds[n++] = MP_VOL_HDD;

	if (vol_lock)
		mp_mutex_lock(vol_lock);
	/* the size cache follows the volumes there are: new ones are asked for, gone ones dropped */
	for (i = 0, k = 0; i < nsizes; i++) {
		int keep = 0, j;

		for (j = 0; j < n; j++)
			keep |= !strcmp(sizes[i].path, paths[j]);
		if (keep)
			sizes[k++] = sizes[i];
	}
	nsizes = k;
	for (i = 0; i < n && i < max; i++) {
		mp_volume *v = &out[i];
		vol_size *s = NULL;

		for (k = 0; k < nsizes; k++)
			if (!strcmp(sizes[k].path, paths[i]))
				s = &sizes[k];
		if (!s && nsizes < MAX_VOLS) {
			s = &sizes[nsizes++];
			memset(s, 0, sizeof(*s));
			memcpy(s->path, paths[i], sizeof(s->path));
		}
		if (s && vol_lock && !s->want && (!s->asked_us || now - s->asked_us > SIZE_REFRESH_US)) {
			s->want = 1;
			s->asked_us = now;
			wake = 1;
		}
		memset(v, 0, sizeof(*v));
		memcpy(v->path, paths[i], sizeof(v->path));
		v->kind = kinds[i];
		if (kinds[i] == MP_VOL_USB)
			snprintf(v->label, sizeof(v->label), "USB %d", ++usb);
		else
			snprintf(v->label, sizeof(v->label), "Interne Festplatte");
		if (s && s->known) {
			v->total_bytes = s->total;
			v->free_bytes = s->free;
		}
	}
	if (wake)
		mp_cond_signal(vol_cond);
	if (vol_lock)
		mp_mutex_unlock(vol_lock);
	return i;
}

static void vol_start(void)
{
	vol_lock = mp_mutex_new();
	vol_cond = mp_cond_new();
	if (vol_lock && vol_cond)
		vol_thread = mp_thread_start(vol_sizer, NULL, MP_PRIO_LOW, 64 * 1024, "mp_volsize");
	if (!vol_thread) {
		mp_log("plat: no thread for the volumes' sizes (they stay unknown)");
		mp_cond_free(vol_cond);
		mp_mutex_free(vol_lock);
		vol_cond = NULL;
		vol_lock = NULL;
	}
}

static void vol_end(void)
{
	int i;

	if (!vol_thread)
		return;
	mp_mutex_lock(vol_lock);
	vol_stop = 1;
	mp_cond_signal(vol_cond);
	mp_mutex_unlock(vol_lock);
	for (i = 0; i < 200 && !vol_done; i++)   /* (a slow size query is not waited for longer than 2 s) */
		mp_sleep_us(10000);
	if (!vol_done) {
		mp_log("plat: the volumes' size query still runs - not waited for");
		return;                          /* (the process' end takes the thread) */
	}
	mp_thread_join(vol_thread);
	vol_thread = NULL;
	mp_cond_free(vol_cond);
	mp_mutex_free(vol_lock);
}

/* ---- the system: callbacks, flags --------------------------------------------------------------------------------- */

static volatile int quit_flag, menu_open, drawing;
static const char *quit_why = "none";
static int64_t autoquit_at;
static int enter_cross = 1;
static int polling;                      /* (atomic) mp_plat_poll runs */

static void on_sysutil(u64 status, u64 param, void *user)
{
	(void)param;
	(void)user;
	switch (status) {
	case SYSUTIL_EXIT_GAME:
		if (!quit_flag) {
			quit_why = "system";
			quit_flag = 1;
			mp_log("plat: the system asks the app to end");
		}
		break;
	case SYSUTIL_MENU_OPEN:
		menu_open = 1;
		mp_log("plat: the PS button menu opened");
		break;
	case SYSUTIL_MENU_CLOSE:
		menu_open = 0;
		mp_log("plat: the PS button menu closed");
		break;
	case SYSUTIL_DRAW_BEGIN:
		drawing = 1;
		break;
	case SYSUTIL_DRAW_END:
		drawing = 0;
		break;
	default:
		break;
	}
}

void mp_plat_poll(void)
{
	if (__atomic_exchange_n(&polling, 1, __ATOMIC_ACQUIRE))
		return;                          /* another thread is in it */
	sysUtilCheckCallback();
	__atomic_store_n(&polling, 0, __ATOMIC_RELEASE);
}

int mp_quit_requested(void)
{
	if (!quit_flag && autoquit_at && mp_time_us() >= autoquit_at) {
		quit_why = "autoquit";
		quit_flag = 1;
		mp_log("plat: AUTOQUIT: the time is up - the app ends as if the system had asked");
	}
	return quit_flag;
}

int mp_overlay_active(void)
{
	return menu_open;
}

int mp_ps3_enter_is_cross(void)
{
	return enter_cross;
}

static char flags_dir[200];

/* 1 when the flag file is there; its content (up to len - 1 bytes, white space cut off at the end) in buf */
static int flag_get(const char *name, char *buf, int len)
{
	char path[256];
	int64_t n;

	buf[0] = 0;
	if (!flags_dir[0] || join_path(path, sizeof(path), flags_dir, name) != 0)
		return 0;
	n = mp_load_file(path, buf, len - 1);
	if (n == -1)
		return 0;
	if (n < 0)
		n = 0;
	buf[n] = 0;
	while (n > 0 && (buf[n - 1] == '\n' || buf[n - 1] == '\r' || buf[n - 1] == ' ' || buf[n - 1] == '\t'))
		buf[--n] = 0;
	return 1;
}

static int flag_number(const char *s, int lo, int hi, int def)
{
	char *end;
	long v;

	if (!s[0])
		return def;
	v = strtol(s, &end, 10);
	return *end || v < lo || v > hi ? def : (int)v;
}

/* ---- screenshots (flag SHOTS) -------------------------------------------------------------------------------------- */

static int shots_on, shot_next_n;
static int64_t shot_period_us, shot_next_us;
static volatile int shot_combo, shot_now;

/* the next shot's number: after the shots already there, so that nothing of an earlier start is overwritten */
static void shot_numbering(void)
{
	mp_dirent *e;
	int n, i;

	shot_next_n = 1;
	if ((e = malloc(sizeof(*e) * 512)) != NULL) {
		n = mp_listdir(MP_PS3_WORK_DIR, e, 512);
		for (i = 0; i < n; i++) {
			int k;

			if (sscanf(e[i].name, "shot-%d.bmp", &k) == 1 && k >= shot_next_n)
				shot_next_n = k + 1;
		}
		free(e);
	}
}

void mp_test_shot_now(void)
{
	shot_now = 1;
}

int mp_test_shot_request(char *path, int len)
{
	const int64_t now = mp_time_us();
	int due;

	if (!path || len < 1 || (!shots_on && !shot_now))
		return 0;
	due = shot_now || shot_combo || (shots_on && shot_period_us && now >= shot_next_us);
	if (!due)
		return 0;
	shot_now = shot_combo = 0;
	if (shots_on && shot_period_us && now >= shot_next_us)
		shot_next_us = now + shot_period_us;
	if (shot_next_n < 1)
		shot_numbering();
	snprintf(path, (size_t)len, MP_PS3_WORK_DIR "/shot-%04d.bmp", shot_next_n++);
	mp_log("shot: %s", path);
	return 1;
}

int mp_test_script_done(void)
{
	return 0;
}

void *mp_big_alloc(size_t bytes)
{
	const size_t mb = (size_t)1 << 20;
	sys_mem_addr_t a = 0;
	s32 rc;

	bytes = (bytes + mb - 1) & ~(mb - 1);
	if (!bytes)
		return NULL;
	rc = sysMemoryAllocate(bytes, SYS_MEMORY_PAGE_SIZE_1M, &a);
	if (rc != 0 || !a) {
		mp_log("plat: sys_memory_allocate of %u MB: 0x%08x", (unsigned)(bytes >> 20), (unsigned)rc);
		return NULL;
	}
	return (void *)(uintptr_t)a;
}

void mp_big_free(void *p)
{
	s32 rc;

	if (!p)
		return;
	rc = sysMemoryFree((sys_mem_addr_t)(uintptr_t)p);
	if (rc != 0)
		mp_log("plat: sys_memory_free of %p: 0x%08x", p, (unsigned)rc);
}

const char *mp_test_playlist(void)
{
	static int checked;
	static const char *list;
	char v[32];

	if (!checked) {
		static char path[200];

		checked = 1;
		if (flag_get("PLAY", v, sizeof(v))) {
			/* next to the flags: the work folder's, or the data folder's (RPCS3 empties /dev_hdd0/tmp at its boot) */
			if (!strcmp(flags_dir, FLAGS_DIR))
				snprintf(path, sizeof(path), "%s", MP_PS3_WORK_DIR "/playlist.txt");
			else
				snprintf(path, sizeof(path), "%s/playlist.txt", data_dir);
			list = path;
			mp_log("plat: flag PLAY: the UI plays the test playlist %s", list);
		}
	}
	return list;
}

static void shots_setup(void)
{
	char v[32];

	if (!flag_get("SHOTS", v, sizeof(v)))
		return;
	shots_on = 1;
	shot_period_us = (int64_t)flag_number(v, 0, 3600, 0) * 1000000;
	shot_next_us = mp_time_us() + shot_period_us;
	shot_numbering();
	mp_log("plat: flag SHOTS: %s%d s, L3 + R3; the next one is shot-%04d.bmp",
	       shot_period_us ? "every " : "periodic off (", (int)(shot_period_us / 1000000), shot_next_n);
}

/* ---- the pad ----------------------------------------------------------------------------------------------------- */

static int pad_ok;
static uint32_t port_keys[PADS];         /* the keys each port holds (bits 1 << MP_KEY_*) */
static float port_x[PADS], port_y[PADS];
static uint32_t held;                    /* the keys the UI was told are down */
static float stick_x, stick_y;
static mp_input_event events[EVENTS];
static int ev_head, ev_count, ev_dropped;

static void ev_push(int key, int down, int64_t t)
{
	if (ev_count == EVENTS) {
		if (++ev_dropped <= COMPLAIN_MAX)
			mp_log("plat: input events dropped (nobody reads them)");
		return;
	}
	events[(ev_head + ev_count) % EVENTS] = (mp_input_event){ key, down, t };
	ev_count++;
}

static float stick_axis(unsigned v)      /* 0 .. 255 (128 the centre) -> -1 .. 1 */
{
	float f = ((float)v - 127.5f) / 127.5f;

	return f < -1.f ? -1.f : f > 1.f ? 1.f : f;
}

/* a round dead zone; outside it the deflection is scaled to start at 0 */
static void dead_zone(float *x, float *y)
{
	const float m2 = *x * *x + *y * *y;
	float m, k;

	if (m2 <= DEAD_ZONE * DEAD_ZONE) {
		*x = *y = 0.f;
		return;
	}
	m = __builtin_sqrtf(m2);
	k = (m > 1.f ? 1.f : m) - DEAD_ZONE;
	k = k / (1.f - DEAD_ZONE) / m;
	*x *= k;
	*y *= k;
	*x = *x < -1.f ? -1.f : *x > 1.f ? 1.f : *x;
	*y = *y < -1.f ? -1.f : *y > 1.f ? 1.f : *y;
}

static uint32_t pad_keys(const padData *d)
{
	uint32_t k = 0;

#define KEY(cond, key) if (cond) k |= 1u << (key)
	KEY(d->BTN_UP, MP_KEY_UP);
	KEY(d->BTN_DOWN, MP_KEY_DOWN);
	KEY(d->BTN_LEFT, MP_KEY_LEFT);
	KEY(d->BTN_RIGHT, MP_KEY_RIGHT);
	KEY(d->BTN_CROSS, enter_cross ? MP_KEY_OK : MP_KEY_BACK);
	KEY(d->BTN_CIRCLE, enter_cross ? MP_KEY_BACK : MP_KEY_OK);
	KEY(d->BTN_TRIANGLE, MP_KEY_OPTIONS);
	KEY(d->BTN_SQUARE, MP_KEY_EXTRA);
	KEY(d->BTN_START, MP_KEY_PLAY);
	KEY(d->BTN_SELECT, MP_KEY_SELECT);
	KEY(d->BTN_L1, MP_KEY_L1);
	KEY(d->BTN_R1, MP_KEY_R1);
	KEY(d->BTN_L2, MP_KEY_L2);
	KEY(d->BTN_R2, MP_KEY_R2);
	KEY(d->BTN_L3, MP_KEY_L3);
	KEY(d->BTN_R3, MP_KEY_R3);
#undef KEY
	return k;
}

static void pad_update(void)
{
	const uint32_t combo = 1u << MP_KEY_L3 | 1u << MP_KEY_R3;
	const int64_t now = mp_time_us();
	padInfo info;
	uint32_t keys = 0, change;
	float best = 0.f;
	int i, k, system_has_pad;

	if (!pad_ok)
		return;
	if (ioPadGetInfo(&info) != 0)
		memset(&info, 0, sizeof(info));
	system_has_pad = (info.info & 1) || menu_open;   /* (bit 0: the system intercepts the pads) */
	for (i = 0; i < PADS; i++) {
		padData d;

		if (!(info.status[i] & 1) || system_has_pad) {
			/* not connected, or the system has it: its keys are up for the UI, and what it held is forgotten (a key
			   let go meanwhile would never be reported) */
			port_keys[i] = 0;
			port_x[i] = port_y[i] = 0.f;
			continue;
		}
		if (ioPadGetData(i, &d) == 0 && d.len > 0) {   /* (len 0: nothing changed since the last look) */
			port_keys[i] = d.len >= 4 ? pad_keys(&d) : 0;
			/* the left stick: button[6] and [7], when the pad sends them (len counts 16-bit words; a pad without
			   sticks - a BD remote - sends fewer) */
			port_x[i] = d.len >= 8 ? stick_axis(d.ANA_L_H) : 0.f;
			port_y[i] = d.len >= 8 ? stick_axis(d.ANA_L_V) : 0.f;   /* (up < 0, as the canvas' y) */
		}
		keys |= port_keys[i];
		if (port_x[i] * port_x[i] + port_y[i] * port_y[i] > best) {
			best = port_x[i] * port_x[i] + port_y[i] * port_y[i];
			stick_x = port_x[i];
			stick_y = port_y[i];
		}
	}
	if (best == 0.f)
		stick_x = stick_y = 0.f;
	dead_zone(&stick_x, &stick_y);
	if ((keys & combo) == combo && (held & combo) != combo && shots_on)
		shot_combo = 1;
	/* releases first, then presses */
	change = keys ^ held;
	for (k = 0; k < MP_KEY_COUNT; k++)
		if ((change >> k & 1) && !(keys >> k & 1))
			ev_push(k, 0, now);
	for (k = 0; k < MP_KEY_COUNT; k++)
		if ((change >> k & 1) && (keys >> k & 1))
			ev_push(k, 1, now);
	held = keys;
}

#define ALIVE_US 60000000                /* a log line at least once a minute while the UI polls */

int mp_input_poll(mp_input_event *ev, int max)
{
	static int64_t alive_since;
	static unsigned polls;
	const int64_t now = mp_time_us();
	int n = 0;

	/* a heartbeat: tools/console/ps3_cycle.sh takes a log that stops growing for a hang - while the UI runs (it polls
	   once a frame) the log grows at least once a minute, with the polls a second (about the frame rate) */
	polls++;
	if (!alive_since)
		alive_since = now;
	if (now - log_last_us >= ALIVE_US && now - alive_since > 0) {
		const unsigned tenths = (unsigned)((int64_t)polls * 10000000 / (now - alive_since));

		mp_log("plat: alive - %u.%u input polls a second%s", tenths / 10, tenths % 10, mp_overlay_active() ? ", PS menu open" : "");
		polls = 0;
		alive_since = now;
	}
	mp_plat_poll();
	pad_update();
	while (n < max && ev_count > 0) {
		ev[n++] = events[ev_head];
		ev_head = (ev_head + 1) % EVENTS;
		ev_count--;
	}
	return n;
}

void mp_input_stick(float *x, float *y)
{
	if (x)
		*x = stick_x;
	if (y)
		*y = stick_y;
}

/* ---- the start and the end --------------------------------------------------------------------------------------- */

static const struct {
	sysModuleId id;
	const char *name;
} modules[] = {
	{ SYSMODULE_FS, "fs" }, { SYSMODULE_IO, "io" }, { SYSMODULE_SYSUTIL, "sysutil" },
	{ SYSMODULE_GCM_SYS, "gcm_sys" }, { SYSMODULE_AUDIO, "audio" },
};
#define NMODULES ((int)(sizeof(modules) / sizeof(modules[0])))
static int module_loaded[NMODULES];      /* 1: loaded by this app (unloaded at the end) */
static int callback_ok;

typedef struct {
	u32 total, avail;                    /* lv2's sys_memory_info_t */
} mem_info;

LV2_SYSCALL mem_user_size(mem_info *mi)  /* sys_memory_get_user_memory_size (352) */
{
	lv2syscall1(352, (u64)(uintptr_t)mi);
	return_to_user_prog(s32);
}

static void data_dir_from(int argc, char **argv)
{
	/* the folder of the running EBOOT.BIN when it is this app's own USRDIR; in another app's slot (a test app's, for
	   the console tests) the work folder instead - nothing of the player's is ever written into another app's
	   folder */
	const char *p = argc > 0 && argv && argv[0] ? argv[0] : "";
	const char *u = strstr(p, "/USRDIR/");

	if (!strncmp(p, "/dev_hdd0/game/", 15) && u && (size_t)(u - p) + 7 < sizeof(data_dir)) {
		if (!strncmp(p + 15, MP_PS3_TITLE_ID "/", strlen(MP_PS3_TITLE_ID) + 1)) {
			memcpy(data_dir, p, (size_t)(u - p) + 7);
			data_dir[(u - p) + 7] = 0;
		} else
			snprintf(data_dir, sizeof(data_dir), "%s", MP_PS3_WORK_DIR);
	}
}

static void flags_setup(void)
{
	char v[32], list[512];
	mp_dirent *e;
	int n, i, len = 0;

	if (is_dir(FLAGS_DIR))
		snprintf(flags_dir, sizeof(flags_dir), "%s", FLAGS_DIR);
	else if (join_path(flags_dir, sizeof(flags_dir), data_dir, "flags") != 0 || !is_dir(flags_dir))
		flags_dir[0] = 0;
	if (!flags_dir[0]) {
		mp_log("plat: no flags folder (%s, %s/flags)", FLAGS_DIR, data_dir);
		return;
	}
	list[0] = 0;
	if ((e = malloc(sizeof(*e) * 64)) != NULL) {
		n = mp_listdir(flags_dir, e, 64);
		for (i = 0; i < n && len < (int)sizeof(list) - 64; i++)
			if (!e[i].is_dir)
				len += snprintf(list + len, sizeof(list) - (size_t)len, " %s", e[i].name);
		free(e);
	}
	mp_log("plat: flags in %s:%s", flags_dir, len ? list : " none");
	shots_setup();
	if (flag_get("AUTOQUIT", v, sizeof(v))) {
		const int s = flag_number(v, 1, 86400, 60);

		autoquit_at = start_us + (int64_t)s * 1000000;
		mp_log("plat: flag AUTOQUIT: the app ends by itself after %d s", s);
	}
	/* a console test run (the flag PLAY among the work folder's flags - the console scripts' runs, started in a test
	   app's slot as /app_home/..., which says nothing of whose slot it is): its data - the settings, the thumbnails,
	   library.seen - in the work folder, never the installed player's (3 Dec: a run would otherwise change TEE's
	   own settings once the player is installed) */
	if (!strcmp(flags_dir, FLAGS_DIR) && flag_get("PLAY", v, sizeof(v))) {
		snprintf(data_dir, sizeof(data_dir), "%s", MP_PS3_WORK_DIR "/data");
		sysLv2FsMkdir(data_dir, 0777);   /* (fails harmlessly when it is there) */
		mp_log("plat: flag PLAY: a test run - its data in %s, not the installed player's", data_dir);
	}
}

/* ---- the watch on the UI thread (mp_watch) ------------------------------------------------------------------------- */
#define WATCH_US 3000000
static const char *volatile watch_stage = "the start";
static volatile int64_t watch_t;
static volatile int watch_quit;
static mp_thread *watch_th;
volatile int64_t mp_ps3_audio_beat;      /* (audio_out.c: the audio thread's last turn) */

void mp_watch(const char *stage)
{
	watch_stage = stage;
	watch_t = mp_time_us();
}

/* the watch's own file, beside the log and without its lock (should the log itself be what stands) */
static void watch_note(const char *line)
{
	static s32 fd = -1;
	static int tried;
	u64 w = 0;

	if (!tried) {
		tried = 1;
		if (sysLv2FsOpen(MP_PS3_WORK_DIR "/watch.txt", SYS_O_WRONLY | SYS_O_CREAT | SYS_O_TRUNC, &fd, 0666, NULL, 0) != 0)
			fd = -1;
	}
	if (fd >= 0) {
		sysLv2FsWrite(fd, line, strlen(line), &w);
		sysLv2FsFsync(fd);
	}
}

static void watch_main(void *arg)
{
	int64_t told = 0;
	char msg[256], line[288];

	(void)arg;
	while (!watch_quit) {
		const int64_t now = mp_time_us(), t = watch_t, a = mp_ps3_audio_beat, lh = log_held_since;

		msg[0] = 0;
		if (t && now - t >= WATCH_US) {
			if (!told || now - told >= 10000000) {
				snprintf(msg, sizeof(msg), "watch: the UI thread has stood for %.1f s at \"%s\"; the sound thread's "
				         "last turn %.2f s ago; the log's lock %s%.1f%s", (double)(now - t) / 1e6, watch_stage,
				         a ? (double)(now - a) / 1e6 : -1.0, lh ? "held for " : "free", lh ? (double)(now - lh) / 1e6 : 0.0,
				         lh ? " s" : "");
				told = now;
			}
		} else if (told) {
			snprintf(msg, sizeof(msg), "watch: the UI thread goes on (\"%s\")", watch_stage);
			told = 0;
		}
		if (msg[0]) {
			snprintf(line, sizeof(line), "+%.3f %s\n", (double)(now - start_us) / 1e6, msg);
			watch_note(line);                /* (first: the log's lock may be what stands) */
			if (!lh || now - lh < 1000000)
				mp_log("%s", msg);
		}
		mp_sleep_us(500000);
	}
}

int mp_ps3_init(int argc, char **argv)
{
	sys_mutex_attr_t attr;
	s32 zone = 0, summer = 0, v = 1, rc;
	mem_info mi = { 0, 0 };
	char loaded[160];
	int i, len = 0, ok = 0;

	start_us = mp_time_us();
	if (sysUtilGetSystemParamInt(SYSUTIL_SYSTEMPARAM_ID_TIMEZONE, &zone) == 0)
		tz_offset_s = zone * 60;
	if (sysUtilGetSystemParamInt(SYSUTIL_SYSTEMPARAM_ID_SUMMERTIME, &summer) == 0 && summer)
		tz_offset_s += 3600;

	memset(&attr, 0, sizeof(attr));
	attr.attr_protocol = SYS_MUTEX_PROTOCOL_PRIO;
	attr.attr_recursive = SYS_MUTEX_ATTR_NOT_RECURSIVE;
	attr.attr_pshared = SYS_MUTEX_ATTR_NOT_PSHARED;
	attr.attr_adaptive = SYS_MUTEX_ATTR_NOT_ADAPTIVE;
	memcpy(attr.name, "mp_log", 7);
	log_lock_ok = sysMutexCreate(&log_lock, &attr) == 0;
	sysLv2FsMkdir(MP_PS3_WORK_DIR, 0777);  /* (fails harmlessly when it is there) */
	/* the start before keeps its log as log-prev.txt (a crash's last lines survive the next start) */
	sysLv2FsUnlink(LOG_PREV_PATH);
	sysLv2FsRename(LOG_PATH, LOG_PREV_PATH);
	if (sysLv2FsOpen(LOG_PATH, SYS_O_WRONLY | SYS_O_CREAT | SYS_O_TRUNC, &log_fd, 0666, NULL, 0) != 0)
		log_fd = -1;
	else
		ok = 1;
	{
		const int64_t t = local_seconds();

		mp_log("%s start: run %lld-%lld (%s, built %s %s), local time %02d:%02d:%02d, UTC%+d min", MP_PS3_TITLE,
		       (long long)t, (long long)(start_us % 1000000000), MP_PS3_TITLE_ID, __DATE__, __TIME__,
		       (int)(t / 3600 % 24), (int)(t / 60 % 60), (int)(t % 60), tz_offset_s / 60);
	}
	log_writer_start();
	mp_log("plat: program %s", argc > 0 && argv && argv[0] ? argv[0] : "(no argv[0])");
	if (mem_user_size(&mi) == 0)
		mp_log("plat: user memory %u MB, %u MB free", mi.total >> 20, mi.avail >> 20);

	loaded[0] = 0;
	for (i = 0; i < NMODULES; i++) {
		if (sysModuleIsLoaded(modules[i].id) == SYSMODULE_LOADED)
			continue;
		rc = sysModuleLoad(modules[i].id);
		module_loaded[i] = rc == 0;
		len += snprintf(loaded + len, sizeof(loaded) - (size_t)len, " %s%s", modules[i].name, rc == 0 ? "" : "(failed)");
	}
	mp_log("plat: system modules loaded:%s", len ? loaded : " none (all there already)");

	rc = sysUtilRegisterCallback(SYSUTIL_EVENT_SLOT0, on_sysutil, NULL);
	callback_ok = rc == 0;
	if (!callback_ok)
		mp_log("plat: sysUtilRegisterCallback failed (0x%08x) - no exit request, no menu events", (unsigned)rc);
	if (sysUtilGetSystemParamInt(SYSUTIL_SYSTEMPARAM_ID_ENTER_BUTTON_ASSIGN, &v) == 0)
		enter_cross = v != 0;
	rc = ioPadInit(PADS);
	pad_ok = rc == 0;
	mp_log("plat: pad %s; %s confirms, %s goes back", pad_ok ? "ready" : "init failed", enter_cross ? "cross" : "circle",
	       enter_cross ? "circle" : "cross");

	data_dir_from(argc, argv);
	mp_log("plat: data folder %s (started as %s)", data_dir, argc > 0 && argv && argv[0] ? argv[0] : "?");
	flags_setup();
	vol_start();
	mp_watch("the start");
	watch_th = mp_thread_start(watch_main, NULL, MP_PRIO_LOW, 64 * 1024, "watch");
	return ok ? 0 : -1;
}

void mp_ps3_finish(const char *word, int main_rc)
{
	int i;

	if (watch_th) {
		watch_quit = 1;
		mp_thread_join(watch_th);
		watch_th = NULL;
	}
	log_writer_stop();                   /* (the ring into the file before the end line) */
	vol_end();
	if (pad_ok)
		ioPadEnd();
	pad_ok = 0;
	if (callback_ok)
		sysUtilUnregisterCallback(SYSUTIL_EVENT_SLOT0);
	callback_ok = 0;
	for (i = NMODULES - 1; i >= 0; i--)
		if (module_loaded[i]) {
			sysModuleUnload(modules[i].id);
			module_loaded[i] = 0;
		}
	if (log_lock_ok)
		sysMutexLock(log_lock, 0);
	if (!log_ended) {
		char line[160];
		const int64_t up = mp_time_us() - start_us;
		const int64_t t = local_seconds();
		const int n = snprintf(line, sizeof(line), "%02d:%02d:%02d +%5d.%03d  TEEMP RUN END: %s (version %s, mp_main %d, quit %s)\n",
		                       (int)(t / 3600 % 24), (int)(t / 60 % 60), (int)(t % 60), (int)(up / 1000000),
		                       (int)(up / 1000 % 1000), word ? word : "OK", MP_PS3_VERSION, main_rc, quit_why);

		log_write(line, (size_t)(n > 0 && n < (int)sizeof(line) ? n : (int)strlen(line)));
		log_ended = 1;
	}
	if (log_fd >= 0) {
		sysLv2FsFsync(log_fd);
		sysLv2FsClose(log_fd);
		log_fd = -1;
	}
	if (log_lock_ok)
		sysMutexUnlock(log_lock);
}

/* mp_plat.h (the driver, 2 Dec): the hints' symbols follow the system's assignment */
int mp_input_enter_cross(void)
{
	return mp_ps3_enter_is_cross();
}
