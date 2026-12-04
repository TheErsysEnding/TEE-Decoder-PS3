/* stubs_min.c - leaf 1.5's smallest test stand-ins: the renderer's and the sound's life (mp_render_init ...
   mp_audio_shutdown), what the platform's main calls besides mp_main. For the RPCS3 platform test
   (tests/plat/rpcs3_plat.sh), which links only the platform (plat_ps3.c, main.c), its own mp_main (ps3/plat_test.c)
   and this file: no display, no sound - the platform alone. Weak, as stubs_weak.c. */
#include "mp_audio.h"
#include "mp_plat.h"
#include "mp_render.h"

#define W __attribute__((weak))

W int mp_render_init(void) { mp_log("stub: mp_render_init"); return 0; }
W void mp_render_shutdown(void) { mp_log("stub: mp_render_shutdown"); }
W void mp_render_display_size(int *w, int *h) { if (w) *w = MP_CANVAS_W; if (h) *h = MP_CANVAS_H; }
W double mp_r_refresh_hz(void) { return 60000.0 / 1001.0; }
W int mp_audio_init(void) { mp_log("stub: mp_audio_init"); return 0; }
W void mp_audio_shutdown(void) { mp_log("stub: mp_audio_shutdown"); }
