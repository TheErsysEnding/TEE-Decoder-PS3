/* app_main.c - TEE Media Player PS3: mp_main, the app's loop (mp_plat.h), on the platform's main thread - the UI
   thread - after mp_render_init and mp_audio_init.

   A frame: the input (mp_input_poll - also while the XMB is over the app, it runs the system's callbacks - and the
   stick, with auto-repeat) -> the UI's update -> the draw list (the player screen asks mp_player_frame for the picture
   due when this frame goes on screen) -> mp_r_end (it waits for a free buffer: the loop runs at the display's rate) ->
   a screenshot when asked for (mp_test_shot_request). The loop ends on the user's choice (the quit dialog), when the
   system asks the app to end (mp_quit_requested: Quit Game) or when the simulator's script is done; before mp_main
   returns the player is closed (its SPEs and threads stopped) and the settings are written. Nothing here blocks for
   long: what is slow runs in the UI's worker thread or the player's threads.
   V0.0.2: the media library (mp_library.h: /dev_hdd0/TEE_mediaplayer, watched by its own thread) starts before the
   UI - its first look runs while the start screen shows - and stops after it, once every player is closed. A picture
   that finds no memory for its decode has the player give back the picture block it keeps for the next video
   (mp_image_on_low_memory -> mp_player_give_back_memory): after a video the console has too little left otherwise. */
#include "mp_image.h"
#include "mp_library.h"
#include "mp_plat.h"
#include "mp_player.h"
#include "mp_render.h"
#include "ui.h"

int mp_main(int argc, char **argv)
{
	int64_t flip;
	int64_t frames = 0;

	(void)argc;
	(void)argv;
	mp_image_on_low_memory(mp_player_give_back_memory);
	if (mp_library_start() != 0)
		mp_log("app: the media library did not start - the gallery stays empty");
	if (ui_init() != 0)
		mp_log("app: the UI started with missing parts (see above)");
	while (!ui_should_quit()) {
		mp_watch("input");
		ui_frame_input();
		mp_watch("update");
		ui_frame_update();
		mp_watch("mp_r_begin");
		mp_r_begin(ui_frame_clear());
		mp_watch("draw");
		ui_frame_draw();
		mp_watch("mp_r_end");
		flip = mp_r_end();
		mp_watch("frame end");
		ui_frame_end(flip);
		frames++;
	}
	mp_watch("the app ends");
	mp_log("app: the loop ends after %lld frames (%s)", (long long)frames,
	       mp_quit_requested() ? "the system asked" : mp_test_script_done() ? "the script is done" : "the user quit");
	ui_shutdown();
	mp_library_stop();
	return 0;
}
