/* main.c - TEE Media Player PS3 V0.0.1 on the PS3 (PSL1GHT; leaf 1.5): the platform (plat_ps3.c: the log, the system
   modules, the callbacks, the pad, the flags), the renderer (mp_render_init: the display at its current mode), the
   sound (mp_audio_init: the mixer and the audio port), then the app's loop mp_main on this thread - the UI thread, at
   the priority MP_PS3_PRIO_UI with a 1 MB stack. mp_main returns when the user quits or the system asks the app to
   end (mp_quit_requested); by then it has stopped playback (the decoders' SPEs) - the shutdown then goes the other
   way round: sound, renderer (the RSX's last work done), platform. The log's last line comes after all of that, so a
   tool that waits for it never ends the app while the RSX or the SPEs work.

   Without a renderer the app cannot show anything: it ends at once (end line FAILED). Without sound it runs
   silently. */
#include <sys/process.h>

#include "mp_audio.h"
#include "mp_plat.h"
#include "mp_render.h"
#include "plat_ps3.h"

SYS_PROCESS_PARAM(MP_PS3_PRIO_UI, MP_PS3_MAIN_STACK);

int main(int argc, char **argv)
{
	const char *word = "FAILED";
	int rc = 1, video = 0, sound = 0;

	mp_ps3_init(argc, argv);
	if (mp_render_init() == 0)
		video = 1;
	else
		mp_log("main: mp_render_init failed - the app ends");
	if (video) {
		int w = 0, h = 0;

		mp_render_display_size(&w, &h);
		mp_log("main: display %d x %d at %.2f Hz", w, h, mp_r_refresh_hz());
		if (mp_audio_init() == 0)
			sound = 1;
		else
			mp_log("main: mp_audio_init failed - the app runs without sound");
		mp_plat_poll();
		rc = mp_main(argc, argv);
		word = rc == 0 ? "OK" : "ERROR";
		mp_log("main: mp_main returned %d%s", rc, mp_quit_requested() ? " (the app was asked to end)" : "");
	}
	if (sound)
		mp_audio_shutdown();
	if (video)
		mp_render_shutdown();
	mp_ps3_finish(word, rc);
	return rc;
}
