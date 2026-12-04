/* mp_player.h - TEE Media Player PS3: playback of one file (src/playback/player.c). Threads it runs: a reader
   (demux -> the video decoder's input and the audio packet queue), an audio decoder (packets -> mp_astream). The UI
   thread calls mp_player_frame once a display frame: it picks the picture whose time has come by the master clock
   (the sound heard - mp_astream_clock_us; without sound the system clock from the first picture) and returns it for
   drawing; pictures whose time has passed are released (dropped and counted). */
#ifndef MP_PLAYER_H
#define MP_PLAYER_H
#include <stdint.h>
#include "mp_demux.h"
#include "mp_video.h"

enum {
	MP_PLAYER_OPENING = 0,                /* demuxer and decoder starting, the first pictures not there yet */
	MP_PLAYER_PLAYING,
	MP_PLAYER_PAUSED,
	MP_PLAYER_BUFFERING,                  /* the clock waits for pictures (decoder or file too slow) */
	MP_PLAYER_SEEKING,
	MP_PLAYER_ENDED,
	MP_PLAYER_FAILED                      /* mp_player_error says why */
};

typedef struct {
	int state;                            /* MP_PLAYER_* */
	int64_t position_us;                  /* the picture on screen (or the clock while there is none) */
	int64_t duration_us;                  /* 0 if unknown */
	int64_t buffered_us;                  /* decoded / queued ahead of the position */
	const mp_track *video, *audio;        /* the tracks playing (audio NULL: none or unsupported) */
	const char *format;                   /* the container's name */
	int width, height;
	double fps;                           /* the stream's frame rate (0 if unknown) */
	double decode_fps;                    /* pictures decoded a second, the last 2 s */
	int dropped;                          /* pictures shown late / dropped since open */
	int64_t av_offset_us;                 /* the last picture's pts minus the clock when it went on screen */
	char audio_note[96];                  /* e.g. "Ton: AC-3 wird nicht unterstützt", or "" */
	/* V0.0.2 */
	char title[128], artist[128], album[128];   /* the tags (mp_demux_tag; title: else the container's title), "" */
	int sound_only;                       /* 1: played as sound only (no video track it decodes) */
} mp_player_status;

typedef struct mp_player mp_player;
/* opens the file and starts the threads; returns NULL with the reason in err when the file cannot be played at all
   (neither a video track nor a sound it can decode, an unreadable file). V0.0.2: a file without a video track it can
   decode but with a sound it can decode plays as sound only (music): mp_player_status.video NULL, width / height 0,
   mp_player_frame always NULL, the end after the last sample heard; no SPE is used then. Called on the UI thread
   (once the player screen has slid in): it returns quickly - slow work (the decoder's start, the first reads) runs in
   the player's threads while the state is MP_PLAYER_OPENING. */
mp_player *mp_player_open(const char *path, char *err, int errlen);
/* once a display frame on the UI thread, with the time the coming frame will go on screen (the UI passes the
   previous flip from mp_r_end plus two refresh periods); returns the picture to draw now, or NULL: then the picture
   it returned last stays valid and unchanged (keep drawing it) / nothing yet. A returned pointer stays valid until
   the call that returns the next picture. The renderer calls the player needs (mp_r_register_memory /
   mp_r_unregister_memory for a decoder's picture memory) happen here, on the UI thread. */
const mp_vframe *mp_player_frame(mp_player *p, int64_t display_time_us);
void mp_player_status_get(mp_player *p, mp_player_status *s);
void mp_player_pause(mp_player *p, int on);
void mp_player_toggle_pause(mp_player *p);
/* absolute (relative 0) or relative (relative 1) in microseconds; lands on the key frame at or before and plays from
   the target (pictures before it decoded, not shown) */
void mp_player_seek(mp_player *p, int64_t us, int relative);
const char *mp_player_error(const mp_player *p);
/* the decoder's statistics line (mp_vdec_stats_line) and the demuxer / audio state, for the overlay */
void mp_player_stats(mp_player *p, char *buf, int len);
/* stops the threads, releases every picture, closes decoder and file; called on the UI thread (once the player screen
   has slid out), returns within a few hundred milliseconds */
void mp_player_close(mp_player *p);
/* (V0.0.2) gives the memory kept for the next video back to the system - the decoders' picture block, up to 146 MB
   at VP9 1440p - unless a player has it; any thread, at once (the app hands it to the picture module:
   mp_image_on_low_memory). The next video makes its block anew. */
void mp_player_give_back_memory(void);

#endif
