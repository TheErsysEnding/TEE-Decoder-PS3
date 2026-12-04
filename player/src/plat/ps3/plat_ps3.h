/* plat_ps3.h - TEE Media Player PS3: what the PS3 platform (plat_ps3.c, leaf 1.5) offers the other files of
   src/plat/ps3 (main.c, render_rsx.c, audio_out.c) beyond mp_plat.h. Internal: the portable code never includes it.

   The system's callbacks (sysUtilCheckCallback) run inside mp_input_poll, which the UI calls once a frame - also while
   the XMB is drawn over the app (mp_overlay_active). Platform code that blocks the UI thread for long (more than about
   100 ms: a wait for the RSX, a long load) calls mp_plat_poll() now and then, so that the PS button menu and the
   system's exit request are answered. Event slot 0 of sysUtilRegisterCallback is the platform's; slots 1 - 3 are free.

   The working folder /dev_hdd0/tmp/teemp: log.txt (this start's log, one line at a time, also on the TTY; the start
   before's is log-prev.txt), the screenshots shot-<nnnn>.bmp, media/ (test media of
   tools/console/ps3_upload_media.sh) and flags/ (files switched by tools/console/ps3_flags.sh, read once at the start;
   on RPCS3, which empties /dev_hdd0/tmp at boot, the folder <mp_data_dir()>/flags is used when the first one is not
   there):
     SHOTS      screenshots: the file's content N (1 - 3600) takes one every N seconds; empty or 0: only on L3 + R3
                pressed together (always available while the flag is there)
     AUTOQUIT   the app ends by itself N seconds after its start (the file's content, 1 - 86400; empty: 60), as if
                the system had asked it to (mp_quit_requested)
   While the UI polls (mp_input_poll) the log grows at least once a minute ("plat: alive - <n> input polls a second").
   The log's last line is "TEEMP RUN END: <OK|ERROR|FAILED> (version 0.0.1, mp_main <rc>, quit <why>)", written by
   main.c after everything has been shut down: tools/console/ps3_cycle.sh waits for it. */
#ifndef PLAT_PS3_H
#define PLAT_PS3_H
#include <stdint.h>
#include "../../core/mp_plat.h"

#define MP_PS3_VERSION    MP_APP_VERSION
#define MP_PS3_TITLE      "TEE Media Player PS3 V" MP_APP_VERSION
#define MP_PS3_TITLE_ID   "TEEM00001"
#define MP_PS3_WORK_DIR   "/dev_hdd0/tmp/teemp"

/* lv2 priorities of the MP_PRIO_* classes (lower numbers run first; the decoders' own PPU threads run at 1000) */
#define MP_PS3_PRIO_AUDIO   200          /* highest: the audio output */
#define MP_PS3_PRIO_UI      500          /* high: the main thread (input, UI, draw list, flip) - SYS_PROCESS_PARAM */
#define MP_PS3_PRIO_READER  1000         /* normal: reader, audio decoder */
#define MP_PS3_PRIO_LOW     1600         /* low: the browser's probe, the volume sizes */
#define MP_PS3_MAIN_STACK   (1024 * 1024)   /* the main (UI) thread's stack */

int  mp_ps3_prio(int mp_prio);           /* MP_PRIO_* -> the lv2 priority above */

/* main.c: before mp_render_init (the log, the system modules, the callbacks, the pad, the flags); 0 on success - on
   failure the app still runs (without a log, say) */
int  mp_ps3_init(int argc, char **argv);
/* main.c: after mp_render_shutdown - the pad, the callbacks, the modules this app loaded, then the log's end line
   (word: "OK", "ERROR", "FAILED") and the log closed */
void mp_ps3_finish(const char *word, int main_rc);

/* the system's callbacks and the timers (AUTOQUIT); cheap, any thread (a second caller meanwhile returns at once) */
void mp_plat_poll(void);

/* 1 when cross confirms (MP_KEY_OK), 0 when circle does - the system setting, read at the start */
int  mp_ps3_enter_is_cross(void);

#endif
