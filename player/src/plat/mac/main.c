/* main.c - TEE Media Player PS3, the Mac simulator mp_sim (leaf 1.5): the platform (plat_mac.c: the environment, the
   clock, the script, the volumes - plat_mac.h), the renderer (mp_render_init: render_soft.c, frames to PNG files on
   request), the sound (mp_audio_init: audio_out.c's 48 kHz clock), then the app's loop mp_main on this thread - the
   UI thread, whose mp_sleep_us moves the virtual clock. mp_main returns when the user (the script) quits, the script
   ends (mp_test_script_done) or the app is asked to end (mp_quit_requested: the script's "quit", SIGINT / SIGTERM,
   MP_SIM_LIMIT_S); the shutdown goes the other way round and the log's last line is "TEEMP RUN END: ...".

   Exit code: mp_main's (0 = OK); 2 when the environment is wrong (script, volume list); 1 without a renderer. */
#include "mp_audio.h"
#include "mp_plat.h"
#include "mp_render.h"
#include "plat_mac.h"

int main(int argc, char **argv)
{
	const char *word = "FAILED";
	int rc = 1, video = 0, sound = 0;

	if (mp_sim_init(argc, argv) != 0) {
		mp_sim_finish("FAILED", 2);
		return 2;
	}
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
		rc = mp_main(argc, argv);
		word = rc == 0 ? "OK" : "ERROR";
		mp_log("main: mp_main returned %d (%d frames)%s", rc, (int)mp_sim_frames(),
		       mp_quit_requested() ? ", the app was asked to end" : mp_test_script_done() ? ", the script ended" : "");
	}
	if (sound)
		mp_audio_shutdown();
	if (video)
		mp_render_shutdown();
	mp_sim_finish(word, rc);
	return rc;
}
