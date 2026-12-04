/* img_sys.h - TEE Media Player PS3, the picture module: the system calls it needs that mp_plat.h does not have yet
   (proposed to the driver as mp_stat / mp_remove / mp_thread_id in mp_plat.h). The thumbnail cache needs a picture's
   size and time (mp_listdir would list its whole folder for one file) and has to remove old cache files; the
   decodes' memory shares (img_mem.c) find a decode by its thread. Two implementations, as the build picks them:
   img_sys_ps3.c (lv2) and img_sys_mac.c (POSIX, through the simulator's paths). */
#ifndef IMG_SYS_H
#define IMG_SYS_H
#include <stdint.h>

/* 0 when path is a file, with its size in bytes and its modification time (seconds since 1970); < 0 else */
int img_sys_stat(const char *path, int64_t *size, int64_t *mtime);
/* removes the file; 0 when it is gone */
int img_sys_remove(const char *path);
/* the calling thread's id (never 0 when known; 0 when the system cannot say) */
uint64_t img_sys_thread(void);
/* the tests' slow decode, the Mac simulator only: with TEE_IMAGE_DELAY="<ms>:<part of a path>" in the environment a
   decode (mp_image_load, _region - a thumbnail made, not one from the cache) of a path with that part in it lasts at
   least <ms>: the console's pace on the Mac, so that a test sees the viewer's loading state on the screen and can
   stop a decode while it runs. The wait ends at once when the module is held. img_sys_pace_start at the decode's
   start, img_sys_pace at its end; on the PS3 both do nothing. */
int64_t img_sys_pace_start(void);
void img_sys_pace(const char *path, int64_t start);

#endif
