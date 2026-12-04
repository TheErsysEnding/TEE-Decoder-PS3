/* mp_plat.h - TEE Media Player PS3: what the player needs from the system. Two implementations: the PS3 (PSL1GHT,
   src/plat/ps3/) and the Mac (src/plat/mac/: the simulator that renders frames to PNG files and reads a script of
   key presses). The core (src/core/, src/ui/, src/demux/, src/audio/, src/playback/) uses only this header for the
   system - no lv2, no POSIX, no SDK name outside src/plat/.
   Conventions of all mp_ headers: UTF-8 strings, times in microseconds (int64_t), sizes in bytes, 0 = success and a
   negative value = failure unless a function says otherwise, colours 0xRRGGBBAA (not premultiplied). */
#ifndef MP_PLAT_H
#define MP_PLAT_H
#include <stddef.h>
#include <stdint.h>

/* the app's version, the one place it is written: the UI (ui.h UI_VERSION), the log's start and end lines on both
   platforms, the XMB title (player/ps3/Makefile reads it from this line); PARAM.SFO's APP_VER (ps3/pkg/sfo.xml) goes
   with it - 0.0.2 is 00.02 (player/tests/plat/ps3_build.sh compares them) */
#define MP_APP_VERSION "0.0.2"

/* ---- time ------------------------------------------------------------------------------------------------------ */
int64_t mp_time_us(void);                 /* monotonic, from some start */
void    mp_sleep_us(int64_t us);
/* the local wall clock for the home screen (hours 0 - 23, minutes); 0 on success */
int     mp_clock_local(int *hour, int *minute);

/* ---- threads --------------------------------------------------------------------------------------------------- */
typedef struct mp_thread mp_thread;
typedef struct mp_mutex mp_mutex;
typedef struct mp_cond mp_cond;
/* prio: MP_PRIO_* (mapped to the system's: on the PS3 lower numbers run first) */
enum { MP_PRIO_UI = 0, MP_PRIO_AUDIO = 1, MP_PRIO_READER = 2, MP_PRIO_LOW = 3 };
mp_thread *mp_thread_start(void (*fn)(void *arg), void *arg, int prio, size_t stack, const char *name);
void       mp_thread_join(mp_thread *t);              /* waits for fn to return, frees t */
mp_mutex  *mp_mutex_new(void);
void       mp_mutex_lock(mp_mutex *m);
void       mp_mutex_unlock(mp_mutex *m);
void       mp_mutex_free(mp_mutex *m);
mp_cond   *mp_cond_new(void);                         /* one cond, one mutex: use it with the same mutex every
                                                         time and free it before that mutex (the PS3 binds them) */
/* with m held; returns 0 when signalled, 1 on the time limit (timeout_us < 0: no limit) */
int        mp_cond_wait(mp_cond *c, mp_mutex *m, int64_t timeout_us);
void       mp_cond_signal(mp_cond *c);
void       mp_cond_broadcast(mp_cond *c);
void       mp_cond_free(mp_cond *c);

/* ---- files ----------------------------------------------------------------------------------------------------- */
typedef struct mp_file mp_file;
mp_file *mp_fopen(const char *path);                  /* read only; NULL if it cannot be opened */
int64_t  mp_fread(mp_file *f, void *buf, int64_t n);  /* bytes read (0 at the end), < 0 error */
int      mp_fseek(mp_file *f, int64_t offset);        /* from the start */
int64_t  mp_ftell(const mp_file *f);
int64_t  mp_fsize(const mp_file *f);
void     mp_fclose(mp_file *f);
/* small files of the app's own (settings): whole-file read / write; read returns the size, -1 if absent, -2 on a read
   error, -3 if the file is larger than max */
int64_t  mp_load_file(const char *path, void *buf, int64_t max);
int      mp_save_file(const char *path, const void *buf, int64_t size);
const char *mp_data_dir(void);            /* where the app keeps its settings (PS3: the game's USRDIR) */
/* makes a directory (its parent must exist); 0 when made or there already, < 0 else */
int  mp_mkdir(const char *path);
/* the media library's root (src/library, mp_library.h): the PS3 /dev_hdd0/TEE_mediaplayer; the Mac the folder
   MP_SIM_LIBRARY names, else <MP_SIM_DATA or the current folder>/TEE_mediaplayer */
const char *mp_library_root(void);
/* a large block of its own pages (the decoders' picture memory): 1 MB aligned, rounded up to whole MB; on the PS3
   straight from lv2 (sys_memory_allocate with 1 MB pages) outside the heap, so that freeing it gives the memory back
   to the system at once (the heap never does - a larger block after a smaller one would need both); NULL if there
   is not that much. mp_big_free(NULL) does nothing. */
void *mp_big_alloc(size_t bytes);
void  mp_big_free(void *p);

#define MP_NAME_MAX 256
typedef struct {
	char name[MP_NAME_MAX];               /* the entry's name (UTF-8), not the path */
	int is_dir;
	int64_t size;                         /* bytes (files) */
	int64_t mtime;                        /* seconds since 1970, 0 if unknown */
} mp_dirent;
/* the entries of a directory (no "." / ".."), unsorted; returns how many were stored (<= max), < 0 if the directory
   cannot be read */
int mp_listdir(const char *path, mp_dirent *out, int max);

typedef struct {
	char path[64];                        /* e.g. "/dev_usb000", "/dev_hdd0" */
	char label[64];                       /* e.g. "USB 1", "Interne Festplatte" (the UI may translate by kind) */
	int kind;                             /* MP_VOL_USB, MP_VOL_HDD, MP_VOL_OTHER */
	int64_t total_bytes, free_bytes;      /* 0 if unknown */
} mp_volume;
enum { MP_VOL_USB = 0, MP_VOL_HDD = 1, MP_VOL_OTHER = 2 };
int mp_volumes(mp_volume *out, int max);  /* the mounted volumes a user may browse, in a stable order; the sizes may be 0
                                             at first (a slow stick is measured in the background) - call it again
                                             about once a second */

/* ---- input ----------------------------------------------------------------------------------------------------- */
/* Logical keys. MP_KEY_OK / MP_KEY_BACK follow the console's own assignment (cross or circle to confirm); the
   platform maps the pad to them. Auto-repeat of held direction keys is the core's (mp_input_repeat in src/ui). */
enum {
	MP_KEY_UP = 0, MP_KEY_DOWN, MP_KEY_LEFT, MP_KEY_RIGHT,
	MP_KEY_OK, MP_KEY_BACK, MP_KEY_OPTIONS /* triangle */, MP_KEY_EXTRA /* square */,
	MP_KEY_PLAY /* start */, MP_KEY_SELECT,
	MP_KEY_L1, MP_KEY_R1, MP_KEY_L2, MP_KEY_R2, MP_KEY_L3, MP_KEY_R3,
	MP_KEY_COUNT
};
typedef struct {
	int key;                              /* MP_KEY_* */
	int down;                             /* 1 pressed, 0 released */
	int64_t time_us;                      /* when (mp_time_us) */
} mp_input_event;
/* the events since the last call, oldest first; returns how many (<= max) */
int  mp_input_poll(mp_input_event *ev, int max);
/* 1 when the console confirms with cross (and goes back with circle), 0 the other way round - for the hints' symbols */
int  mp_input_enter_cross(void);
/* the left stick as -1 .. 1 per axis after a round dead zone (0, 0 when centred or absent); y > 0 is down. The stick
   makes no key events. */
void mp_input_stick(float *x, float *y);

/* ---- the app's life -------------------------------------------------------------------------------------------- */
/* 1 once the system asks the app to end (PS button -> Quit Game); the app then stops playback and returns from
   mp_main within a few seconds */
int  mp_quit_requested(void);
/* 1 while the XMB is drawn over the app (the PS button menu): the UI may pause animations */
int  mp_overlay_active(void);
/* log lines (the PS3: /dev_hdd0/tmp/teemp/log.txt and the TTY; the Mac: stderr) */
void mp_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
/* the UI thread's stage (a string that lives as long as the app: a literal) for the platform's watch: on the PS3 a
   low-priority thread logs "watch: ..." - where the UI thread stands and when the sound thread last ran - once the UI
   thread has not marked a stage for 3 s (and every 10 s while it stands); it only logs, it never ends anything.
   The Mac: nothing. */
void mp_watch(const char *stage);

/* the core's entry point, called by the platform's main after mp_render_init and mp_audio_init (see mp_render.h /
   mp_audio.h); returns when the user quits or mp_quit_requested() */
int mp_main(int argc, char **argv);

/* ---- tests ----------------------------------------------------------------------------------------------------- */
/* The Mac simulator's script (and the PS3 when the flag file /dev_hdd0/tmp/teemp/flags/SHOTS exists) can ask for a
   screenshot of the frame just finished: the app calls this after every mp_r_end; 1 = take one now into `path` (the
   app then calls mp_r_screenshot(path)), 0 = not now. */
int  mp_test_shot_request(char *path, int len);
/* 1 when the simulator's script has ended (the app then quits as if the user had left); the PS3: always 0 */
int  mp_test_script_done(void);
/* asks for a screenshot of the coming frame whatever the flags or the script say: the next mp_test_shot_request
   returns 1 with the platform's next name (the PS3: /dev_hdd0/tmp/teemp/shot-<n>.bmp after the shots already there;
   the Mac: MP_SIM_SHOT_DIR/test-<n>.png) */
void mp_test_shot_now(void);
/* the test playlist the UI plays entry by entry through its screens (src/ui/ui_test.c has the file's format) - the
   PS3: /dev_hdd0/tmp/teemp/playlist.txt when the flag file PLAY exists; the Mac: the file MP_SIM_PLAYLIST names -
   else NULL (no test: the app as the user sees it) */
const char *mp_test_playlist(void);
/* The Mac simulator runs on a virtual clock unless MP_SIM_REALTIME=1: mp_time_us advances by one refresh period in
   every mp_r_end and by the time asked in mp_sleep_us, so that a script's screenshots come out the same every run.
   Threads that wait on real work (decoders, files) use the real clock through mp_cond_wait's time limit. */

#endif
