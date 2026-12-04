/* img_sys_ps3.c - img_sys.h on the PS3: lv2's file system calls (sysLv2FsStat, sysLv2FsUnlink) and the PPU thread's
   id (sysThreadGetId, liblv2). sysFSStat is a packed structure of integers - read field by field, never as floating
   point. */
#include <lv2/thread.h>
#include <sys/file.h>

#include "img_sys.h"

#define MODE_FMT 0170000
#define MODE_REG 0100000

int img_sys_stat(const char *path, int64_t *size, int64_t *mtime)
{
	sysFSStat st;

	if (!path || !path[0] || sysLv2FsStat(path, &st) != 0 || (st.st_mode & MODE_FMT) != MODE_REG)
		return -1;
	if (size)
		*size = (int64_t)st.st_size;
	if (mtime)
		*mtime = st.st_mtime > 0 ? (int64_t)st.st_mtime : 0;
	return 0;
}

int img_sys_remove(const char *path)
{
	if (!path || !path[0])
		return -1;
	return sysLv2FsUnlink(path) == 0 ? 0 : -1;
}

uint64_t img_sys_thread(void)
{
	sys_ppu_thread_t id = 0;

	if (sysThreadGetId(&id) != 0)
		return 0;
	return (uint64_t)id;
}

int64_t img_sys_pace_start(void)
{
	return 0;
}

void img_sys_pace(const char *path, int64_t start)
{
	(void)path;
	(void)start;
}
