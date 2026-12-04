/* mp_assets.h - TEE Media Player PS3: the generated assets compiled into the program (the C files in assets/gen,
   made on the Mac by assets/tools - see assets/README.md): the UI sounds and the icon atlas. All original work of this project
   (the sounds synthesized, the icons drawn from geometric shapes); the fonts: mp_font.h. */
#ifndef MP_ASSETS_H
#define MP_ASSETS_H
#include <stdint.h>

/* ---- UI sounds: 48 kHz, stereo, 16-bit signed, interleaved -------------------------------------------------------- */
enum {
	MP_SND_MOVE = 0,     /* focus moved to the next item: a soft, short tick (< 60 ms) */
	MP_SND_SELECT,       /* confirm / open: a bright two-note rise (< 200 ms) */
	MP_SND_BACK,         /* back / close: a two-note fall (< 200 ms) */
	MP_SND_ERROR,        /* not possible / failed: a low, short double tone (< 300 ms) */
	MP_SND_PLAY,         /* playback starts: a soft upward sweep (< 400 ms) */
	MP_SND_TOGGLE,       /* a switch in the settings: a click (< 80 ms) */
	MP_SND_STARTUP,      /* the app starts: a warm three-note chord with a gentle tail (< 2.5 s) */
	MP_SND_NOTIFY,       /* new files in the library (V0.0.2): a soft two-note chime (< 600 ms) */
	MP_SND_COUNT
};
typedef struct {
	const char *name;
	int frames;                           /* sample frames (pairs) */
	const int16_t *pcm;                   /* frames x 2 */
} mp_sound_data;
extern const mp_sound_data mp_sounds[MP_SND_COUNT];

/* ---- icons: one SDF8 atlas (see mp_render.h MP_TEX_SDF8), each icon a square cell ------------------------------- */
enum {
	MP_ICON_USB = 0, MP_ICON_HDD, MP_ICON_FOLDER, MP_ICON_FILE_VIDEO, MP_ICON_FILE_AUDIO, MP_ICON_FILE_OTHER,
	MP_ICON_SETTINGS, MP_ICON_INFO, MP_ICON_PLAY, MP_ICON_PAUSE, MP_ICON_BACK, MP_ICON_FORWARD, MP_ICON_REWIND,
	MP_ICON_SOUND_ON, MP_ICON_SOUND_OFF, MP_ICON_CHECK, MP_ICON_WARNING, MP_ICON_HOME, MP_ICON_CHIP /* decoder */,
	MP_ICON_COUNT
};
typedef struct {
	int atlas_w, atlas_h;
	const uint8_t *atlas;                 /* SDF8, 128 = the edge */
	int cell;                             /* texels a side of a cell */
	int spread;                           /* the SDF's reach in texels each side of the edge */
	struct { uint16_t x, y; } pos[MP_ICON_COUNT];   /* each icon's cell (top left texel) */
} mp_icon_data;
extern const mp_icon_data mp_icons;

#endif
