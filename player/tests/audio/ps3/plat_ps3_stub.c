/* plat_ps3_stub.c - the sound test program's own stand-in for the part of mp_plat.h the sound code uses, on lv2 (the
   player's real one, src/plat/ps3/plat_ps3.c, is leaf 1.5's): time, sleep, threads, mutexes, the log (the TTY and
   /dev_hdd0/tmp/teempaudio/audio.log), and since leaf 2.5 the file functions the demuxer reads with (stdio on lv2's
   file system). */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/mutex.h>
#include <sys/systime.h>
#include <sys/thread.h>
#include <lv2/systime.h>
#include "../../../src/core/mp_plat.h"
#include "plat_ps3_stub.h"

static FILE *logf;

/* audio_out.c writes the audio thread's last turn here for the real platform's watch (plat_ps3.c) */
volatile int64_t mp_ps3_audio_beat;

void stub_log_open(const char *dir, const char *path)
{
	sysLv2FsMkdir(dir, 0777);            /* (fails harmlessly when it is there) */
	logf = fopen(path, "w");
}

void stub_log_close(void)
{
	if (logf)
		fclose(logf);
	logf = NULL;
}

int64_t mp_time_us(void)
{
	return (int64_t)sysGetSystemTime();
}

void mp_sleep_us(int64_t us)
{
	while (us > 0) {
		const int64_t part = us > 1000000 ? 1000000 : us;

		sysUsleep((u32)part);
		us -= part;
	}
}

struct mp_thread {
	sys_ppu_thread_t id;
	void (*fn)(void *);
	void *arg;
};

static void thread_entry(void *p)
{
	mp_thread *t = p;

	t->fn(t->arg);
	sysThreadExit(0);
}

mp_thread *mp_thread_start(void (*fn)(void *arg), void *arg, int prio, size_t stack, const char *name)
{
	/* MP_PRIO_UI 0, AUDIO 1, READER 2, LOW 3 -> lv2 (lower runs first) */
	static const s32 lv2prio[4] = { 1000, 900, 1100, 1500 };
	mp_thread *t = calloc(1, sizeof(*t));

	if (!t)
		return NULL;
	t->fn = fn;
	t->arg = arg;
	if (sysThreadCreate(&t->id, thread_entry, t, lv2prio[prio >= 0 && prio < 4 ? prio : 3],
	                    stack ? stack : 64 * 1024, THREAD_JOINABLE, (char *)(name ? name : "mp")) != 0) {
		free(t);
		return NULL;
	}
	return t;
}

void mp_thread_join(mp_thread *t)
{
	u64 rv;

	if (!t)
		return;
	sysThreadJoin(t->id, &rv);
	free(t);
}

struct mp_mutex {
	sys_mutex_t m;
};

mp_mutex *mp_mutex_new(void)
{
	mp_mutex *m = calloc(1, sizeof(*m));
	sys_mutex_attr_t a;

	if (!m)
		return NULL;
	memset(&a, 0, sizeof(a));
	a.attr_protocol = SYS_MUTEX_PROTOCOL_PRIO_INHERIT;   /* (the audio thread must not wait behind a low thread) */
	a.attr_recursive = SYS_MUTEX_ATTR_NOT_RECURSIVE;
	a.attr_pshared = SYS_MUTEX_ATTR_NOT_PSHARED;
	a.attr_adaptive = SYS_MUTEX_ATTR_NOT_ADAPTIVE;
	strcpy(a.name, "mpaud");
	if (sysMutexCreate(&m->m, &a) != 0) {
		free(m);
		return NULL;
	}
	return m;
}

void mp_mutex_lock(mp_mutex *m)
{
	sysMutexLock(m->m, 0);
}

void mp_mutex_unlock(mp_mutex *m)
{
	sysMutexUnlock(m->m);
}

void mp_mutex_free(mp_mutex *m)
{
	if (!m)
		return;
	sysMutexDestroy(m->m);
	free(m);
}

void mp_log(const char *fmt, ...)
{
	char line[512];
	va_list ap;

	va_start(ap, fmt);
	vsnprintf(line, sizeof(line), fmt, ap);
	va_end(ap);
	printf("%s\n", line);
	if (logf) {
		fprintf(logf, "%s\n", line);
		fflush(logf);
	}
}

/* ---- files (the demuxer's): stdio ---------------------------------------------------------------------------- */
struct mp_file {
	FILE *f;
	int64_t size, pos;
};

mp_file *mp_fopen(const char *path)
{
	mp_file *f = calloc(1, sizeof(*f));

	if (!f)
		return NULL;
	f->f = fopen(path, "rb");
	if (!f->f || fseek(f->f, 0, SEEK_END) != 0) {
		if (f->f)
			fclose(f->f);
		free(f);
		return NULL;
	}
	f->size = (int64_t)ftell(f->f);
	if (f->size < 0 || fseek(f->f, 0, SEEK_SET) != 0) {
		fclose(f->f);
		free(f);
		return NULL;
	}
	return f;
}

int64_t mp_fread(mp_file *f, void *buf, int64_t n)
{
	size_t r;

	if (n <= 0)
		return 0;
	r = fread(buf, 1, (size_t)n, f->f);
	if (r == 0 && ferror(f->f))
		return -1;
	f->pos += (int64_t)r;
	return (int64_t)r;
}

int mp_fseek(mp_file *f, int64_t offset)
{
	if (offset < 0 || fseek(f->f, (long)offset, SEEK_SET) != 0)
		return -1;
	f->pos = offset;
	return 0;
}

int64_t mp_ftell(const mp_file *f)
{
	return f->pos;
}

int64_t mp_fsize(const mp_file *f)
{
	return f->size;
}

void mp_fclose(mp_file *f)
{
	if (!f)
		return;
	fclose(f->f);
	free(f);
}
