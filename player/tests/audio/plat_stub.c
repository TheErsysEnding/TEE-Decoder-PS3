/* plat_stub.c - the sound tests' own stand-in for mp_plat.h on the Mac (the real one, src/plat/mac/plat_mac.c, is
   leaf 1.5's): time, threads, mutexes, conds, the log. The time is the real monotonic clock, or - after
   stub_time_manual(1) - a clock the test sets itself (stub_time_set / stub_time_add), so that a test can play a
   device's blocks at exact times. */
#include <errno.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include "../../src/core/mp_plat.h"
#include "plat_stub.h"

static int manual;
static int64_t manual_now;

void stub_time_manual(int on)
{
	manual = on;
}

void stub_time_set(int64_t us)
{
	__atomic_store_n(&manual_now, us, __ATOMIC_SEQ_CST);
}

void stub_time_add(int64_t us)
{
	__atomic_add_fetch(&manual_now, us, __ATOMIC_SEQ_CST);
}

int64_t mp_time_us(void)
{
	struct timespec ts;

	if (manual)
		return __atomic_load_n(&manual_now, __ATOMIC_SEQ_CST);
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (int64_t)ts.tv_sec * 1000000 + ts.tv_nsec / 1000;
}

void mp_sleep_us(int64_t us)
{
	struct timespec ts;

	if (us <= 0)
		return;
	ts.tv_sec = us / 1000000;
	ts.tv_nsec = (long)(us % 1000000) * 1000;
	nanosleep(&ts, NULL);
}

struct mp_thread {
	pthread_t t;
	void (*fn)(void *);
	void *arg;
};

static void *thread_main(void *p)
{
	mp_thread *t = p;

	t->fn(t->arg);
	return NULL;
}

mp_thread *mp_thread_start(void (*fn)(void *arg), void *arg, int prio, size_t stack, const char *name)
{
	mp_thread *t = calloc(1, sizeof(*t));
	pthread_attr_t at;

	(void)prio;
	(void)name;
	if (!t)
		return NULL;
	t->fn = fn;
	t->arg = arg;
	pthread_attr_init(&at);
	if (stack)
		pthread_attr_setstacksize(&at, stack < 65536 ? 65536 : stack);
	if (pthread_create(&t->t, &at, thread_main, t) != 0) {
		pthread_attr_destroy(&at);
		free(t);
		return NULL;
	}
	pthread_attr_destroy(&at);
	return t;
}

void mp_thread_join(mp_thread *t)
{
	if (!t)
		return;
	pthread_join(t->t, NULL);
	free(t);
}

struct mp_mutex {
	pthread_mutex_t m;
};

mp_mutex *mp_mutex_new(void)
{
	mp_mutex *m = calloc(1, sizeof(*m));

	if (m && pthread_mutex_init(&m->m, NULL) != 0) {
		free(m);
		return NULL;
	}
	return m;
}

void mp_mutex_lock(mp_mutex *m)
{
	pthread_mutex_lock(&m->m);
}

void mp_mutex_unlock(mp_mutex *m)
{
	pthread_mutex_unlock(&m->m);
}

void mp_mutex_free(mp_mutex *m)
{
	if (!m)
		return;
	pthread_mutex_destroy(&m->m);
	free(m);
}

struct mp_cond {
	pthread_cond_t c;
};

mp_cond *mp_cond_new(void)
{
	mp_cond *c = calloc(1, sizeof(*c));

	if (c && pthread_cond_init(&c->c, NULL) != 0) {
		free(c);
		return NULL;
	}
	return c;
}

int mp_cond_wait(mp_cond *c, mp_mutex *m, int64_t timeout_us)
{
	struct timespec ts;

	if (timeout_us < 0)
		return pthread_cond_wait(&c->c, &m->m) == 0 ? 0 : 1;
	clock_gettime(CLOCK_REALTIME, &ts);
	ts.tv_sec += timeout_us / 1000000;
	ts.tv_nsec += (long)(timeout_us % 1000000) * 1000;
	if (ts.tv_nsec >= 1000000000) {
		ts.tv_sec++;
		ts.tv_nsec -= 1000000000;
	}
	return pthread_cond_timedwait(&c->c, &m->m, &ts) == ETIMEDOUT ? 1 : 0;
}

void mp_cond_signal(mp_cond *c)
{
	pthread_cond_signal(&c->c);
}

void mp_cond_broadcast(mp_cond *c)
{
	pthread_cond_broadcast(&c->c);
}

void mp_cond_free(mp_cond *c)
{
	if (!c)
		return;
	pthread_cond_destroy(&c->c);
	free(c);
}

int stub_log_quiet;

void mp_log(const char *fmt, ...)
{
	va_list ap;

	if (stub_log_quiet)
		return;
	va_start(ap, fmt);
	fputs("[log] ", stderr);
	vfprintf(stderr, fmt, ap);
	fputc('\n', stderr);
	va_end(ap);
}
