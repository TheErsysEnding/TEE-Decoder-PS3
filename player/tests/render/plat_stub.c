/* plat_stub.c - the few mp_plat.h functions the renderer uses, for its Mac tests (the player's own Mac platform is
   src/plat/mac/plat_mac.c, leaf 1.5's): a monotonic clock and the log on stderr. */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <time.h>

#include "mp_plat.h"

int64_t mp_time_us(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (int64_t)ts.tv_sec * 1000000 + ts.tv_nsec / 1000;
}

void mp_log(const char *fmt, ...)
{
	va_list ap;

	va_start(ap, fmt);
	fputs("[log] ", stderr);
	vfprintf(stderr, fmt, ap);
	fputc('\n', stderr);
	va_end(ap);
}
