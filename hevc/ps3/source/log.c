/* TEE HEVC SPU Test - the log (log.h). After TEE VP9 SPU Test's log.c, with the run end line as a guarded last
   line. */
#include "log.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <ppu-types.h>
#include <lv2/systime.h>
#include <sys/file.h>
#include <sys/mutex.h>
#include <sys/systime.h>
#include <sysutil/sysutil.h>

static FILE *file;
static sys_mutex_t lock;
static int have_lock, ended;
static uint64_t start_us;
static int offset_s;                    /* local time = UTC + this */
static char path[96];

/* the console's clock is UTC; the time zone and summer time come from its settings */
static time_t local_now(void)
{
	u64 sec = 0, nsec = 0;

	sysGetCurrentTime(&sec, &nsec);
	return (time_t)sec + offset_s;
}

void log_clock(char *buf, int len)
{
	time_t t = local_now();
	struct tm tm;

	gmtime_r(&t, &tm);
	snprintf(buf, (size_t)len, "%02d:%02d:%02d", tm.tm_hour, tm.tm_min, tm.tm_sec);
}

static void make_path(void)
{
	time_t t = local_now();
	struct tm tm;

	gmtime_r(&t, &tm);
	snprintf(path, sizeof(path), TEEHEVC_DIR "/hevc-%04d%02d%02d-%02d%02d%02d.log", tm.tm_year + 1900, tm.tm_mon + 1,
	         tm.tm_mday, tm.tm_hour, tm.tm_min, tm.tm_sec);
}

int log_open(void)
{
	sys_mutex_attr_t attr;
	sysFSStat st;
	s32 zone = 0, summer = 0;
	int tries;

	if (file)
		return 0;
	if (sysUtilGetSystemParamInt(SYSUTIL_SYSTEMPARAM_ID_TIMEZONE, &zone) == 0)
		offset_s = zone * 60;
	if (sysUtilGetSystemParamInt(SYSUTIL_SYSTEMPARAM_ID_SUMMERTIME, &summer) == 0 && summer)
		offset_s += 3600;

	memset(&attr, 0, sizeof(attr));
	attr.attr_protocol = SYS_MUTEX_PROTOCOL_FIFO;
	attr.attr_recursive = SYS_MUTEX_ATTR_NOT_RECURSIVE;
	attr.attr_pshared = SYS_MUTEX_ATTR_NOT_PSHARED;
	attr.attr_adaptive = SYS_MUTEX_ATTR_NOT_ADAPTIVE;
	memcpy(attr.name, "teehevc", 8);    /* 7 letters and the 0: the field holds 8 bytes */
	if (!have_lock && sysMutexCreate(&lock, &attr) != 0)
		return -1;
	have_lock = 1;

	sysLv2FsMkdir(TEEHEVC_DIR, 0777);    /* fails harmlessly when it is there already */
	/* a new name for every start: two starts within one second would share a name - wait for the next second
	   (no suffix: the scripts take the newest log by its name) */
	make_path();
	for (tries = 0; tries < 3 && sysLv2FsStat(path, &st) == 0; tries++) {
		usleep(1100000);
		make_path();
	}
	file = fopen(path, "w");
	start_us = (uint64_t)sysGetSystemTime();
	if (!file)
		path[0] = 0;
	return file ? 0 : -1;
}

void log_close(void)
{
	if (!file)
		return;
	sysMutexLock(lock, 0);
	fclose(file);
	file = NULL;
	sysMutexUnlock(lock);
}

static void write_line(const char *fmt, va_list ap)
{
	char clock[16];
	const uint64_t up = (uint64_t)sysGetSystemTime() - start_us;

	log_clock(clock, sizeof(clock));
	fprintf(file, "%s  +%02u:%02u:%02u  ", clock, (unsigned)(up / 3600000000ULL), (unsigned)(up / 60000000ULL % 60),
	        (unsigned)(up / 1000000ULL % 60));
	vfprintf(file, fmt, ap);
	fputc('\n', file);
	fflush(file);
}

void log_line(const char *fmt, ...)
{
	va_list ap;

	if (!file)
		return;
	sysMutexLock(lock, 0);
	if (file && !ended) {
		va_start(ap, fmt);
		write_line(fmt, ap);
		va_end(ap);
	}
	sysMutexUnlock(lock);
}

const char *log_run_word(int outcome)
{
	switch (outcome) {
	case RUN_OK:
		return "OK";
	case RUN_CHECKS_FAILED:
		return "CHECKS FAILED";
	case RUN_CANCELLED:
		return "CANCELLED";
	default:
		return "INCOMPLETE";
	}
}

static void end_line(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

static void end_line(const char *fmt, ...)
{
	va_list ap;

	va_start(ap, fmt);
	write_line(fmt, ap);
	va_end(ap);
}

void log_run_end(int outcome)
{
	if (!file)
		return;
	sysMutexLock(lock, 0);
	if (file && !ended) {
		end_line("TEEHEVC RUN END: %s (version %s)", log_run_word(outcome), TEEHEVC_VERSION);
		ended = 1;
	}
	sysMutexUnlock(lock);
}

const char *log_path(void)
{
	return path;
}
