/* img_sys_mac.c - img_sys.h on the Mac simulator: stat / unlink of the Mac's path of a path of the core (the
   simulator's volumes /dev_usb000 ... map to Mac folders: mp_sim_host_path, as every file function of plat_mac.c);
   the thread's id from pthread_self; the tests' slow decode (TEE_IMAGE_DELAY) on the Mac's real clock - the
   simulator's own clock may be virtual, a decode's thread is not. */
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "img_int.h"
#include "img_sys.h"
#include "plat_mac.h"

#define HOST_PATH 2048

int img_sys_stat(const char *path, int64_t *size, int64_t *mtime)
{
	char host[HOST_PATH];
	struct stat st;

	if (!path || !path[0] || !mp_sim_host_path(path, host, sizeof(host)) || stat(host, &st) != 0 ||
	    !S_ISREG(st.st_mode))
		return -1;
	if (size)
		*size = (int64_t)st.st_size;
	if (mtime)
		*mtime = (int64_t)st.st_mtime;
	return 0;
}

int img_sys_remove(const char *path)
{
	char host[HOST_PATH];

	if (!path || !path[0] || !mp_sim_host_path(path, host, sizeof(host)))
		return -1;
	return unlink(host) == 0 ? 0 : -1;
}

uint64_t img_sys_thread(void)
{
	return (uint64_t)(uintptr_t)pthread_self();
}

static int64_t real_us(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (int64_t)ts.tv_sec * 1000000 + ts.tv_nsec / 1000;
}

int64_t img_sys_pace_start(void)
{
	return real_us();
}

static int delay_ms;                      /* TEE_IMAGE_DELAY, read once */
static char delay_part[256];

static void delay_read(void)
{
	const char *e = getenv("TEE_IMAGE_DELAY"), *c = e ? strchr(e, ':') : NULL;

	if (e && c && c[1] && atoi(e) > 0) {
		snprintf(delay_part, sizeof(delay_part), "%s", c + 1);
		delay_ms = atoi(e);
	}
}

void img_sys_pace(const char *path, int64_t start)
{
	static pthread_once_t once = PTHREAD_ONCE_INIT;
	const struct timespec nap = { 0, 5000000 };

	pthread_once(&once, delay_read);
	if (!path || delay_ms <= 0 || !strstr(path, delay_part))
		return;
	while (!img_held() && real_us() - start < (int64_t)delay_ms * 1000)
		nanosleep(&nap, NULL);
}
