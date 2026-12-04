/* plat_mac.h - TEE Media Player PS3, the Mac simulator: what plat_mac.c (leaf 1.5) offers the other files of
   src/plat/mac (main.c, render_soft.c, audio_out.c) and the tests, beyond mp_plat.h. Internal: the portable code never
   includes it.

   The environment of a run (read by mp_sim_init):
     MP_SIM_SCRIPT=file     the input script (below); without it no key is pressed
     MP_SIM_SHOT_DIR=dir    where the script's relative screenshot names go (default: the current folder)
     MP_SIM_VOLUMES=list    the volumes: "/path=USB 1:usb;/path2=Interne Festplatte:hdd" (kind usb, hdd or other; the
                            label may be left out - "/path=:hdd" - and so may "=label:kind" - a usb volume "USB <n>").
                            The core sees them under the console's names - usb volumes as
                            /dev_usb000, /dev_usb001 ..., the hdd as /dev_hdd0, others as /dev_sim0 ... - and every
                            file function maps those paths to the Mac folders (mp_sim_host_path). Paths that are not
                            under such a name are the Mac's own. A folder that is not there is left out. Default:
                            ~/Library/Caches/tee-player-media as "USB 1" when that folder exists
     MP_SIM_DATA=dir        mp_data_dir (default ~/Library/Caches/tee-player-sim, made when missing)
     MP_SIM_REALTIME=1      the real clock instead of the virtual one
     MP_SIM_ENTER=circle    the script's "circle" confirms and "cross" goes back (default: cross confirms)
     MP_SIM_CLOCK=HH:MM     the wall clock (mp_clock_local) at the start, on the virtual clock (default 20:15)
     MP_SIM_LIMIT_S=n       the app is asked to end (mp_quit_requested) after n seconds of its clock (default 600)
     MP_SIM_LOG=file        the log also into this file (it always goes to stderr)

   The virtual clock starts at MP_SIM_CLOCK_BASE_US and advances only by frames (mp_sim_frame_done: one refresh
   period of 1001 / 60000 s, kept exact as frames x 1001000000 / 60000 us) and by mp_sleep_us of the UI thread (the
   thread that called mp_sim_init - the one that runs mp_main); every other thread's mp_sleep_us sleeps in real time
   and leaves the clock alone. mp_cond_wait's time limits are real time. So a script's events, screenshots and the
   UI's animations come out the same in every run, whatever the Mac's speed.

   The script: one command a line, "#" starts a comment; times in milliseconds of the app's clock from its start:
     wait MS            the script's time moves on by MS
     press KEY          the key down now and up 50 ms later; the script's time moves on by the 50 ms
     hold KEY MS        the key down now and up MS later; the script's time moves on by MS
     down KEY / up KEY  one edge now (the time does not move)
     stick X Y          the left stick (-1 .. 1 each, y down; the dead zone applies as on the pad), now
     shot NAME          a screenshot (mp_test_shot_request) of the first frame finished at or after now; NAME relative
                        to MP_SIM_SHOT_DIR unless absolute
     overlay on|off     mp_overlay_active, as the PS button menu
     quit               mp_quit_requested, as the system's exit request
     end                mp_test_script_done turns 1 (once every screenshot before it has been taken); the rest of the
                        file is not read
   KEY: up down left right ok back options extra play select l1 r1 l2 r2 l3 r3, or the pad's names cross circle
   (by MP_SIM_ENTER) triangle (options) square (extra) start (play). An event's time_us is its time in the script;
   mp_input_poll hands it out at the first call at or after that time.

   The renderer's hook: render_soft.c calls mp_sim_frame_done() once at the end of every mp_r_end, when the frame is
   finished. It advances the virtual clock by one refresh period (on the real clock it waits for the next period
   instead, so that the simulator shows 59.94 frames a second) and returns the time (mp_time_us) at which the frame
   goes on screen. */
#ifndef PLAT_MAC_H
#define PLAT_MAC_H
#include <stddef.h>
#include <stdint.h>
#include "../../core/mp_plat.h"

#define MP_SIM_VERSION        MP_APP_VERSION
#define MP_SIM_REFRESH_NUM    60000       /* 59.94 Hz: 60000 / 1001 frames a second */
#define MP_SIM_REFRESH_DEN    1001
#define MP_SIM_CLOCK_BASE_US  1000000     /* mp_time_us at the start (on both clocks) */

/* reads the environment; 0 on success, < 0 when the script or the volume list is wrong (the reason on stderr).
   Again after mp_sim_finish: a new run (the tests). */
int     mp_sim_init(int argc, char **argv);
/* the log's last line "TEEMP RUN END: <word> (version 0.0.1, mp_main <rc>, quit <why>)"; frees the run's state */
void    mp_sim_finish(const char *word, int main_rc);
/* the renderer, at the end of every mp_r_end: see above; returns the time the finished frame goes on screen */
int64_t mp_sim_frame_done(void);
int64_t mp_sim_frames(void);              /* frames finished so far */
int     mp_sim_virtual(void);             /* 1 on the virtual clock */
/* the Mac's path of a path of the core (/dev_usb000/... -> the volume's folder); other paths as they are. NULL when
   it does not fit into len. */
const char *mp_sim_host_path(const char *path, char *buf, size_t len);

#endif
