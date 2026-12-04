/* playback_int.h - TEE Media Player PS3: what the files of src/playback share beside the contracts mp_video.h and
   mp_player.h (leaf 1.6; V0.0.2 leaf 2.3). Internal: only src/playback and its tests (player/tests/playback) include
   it.

     vdec.c          mp_video.h: one decoder behind the interface - the backend by codec, the size it is set up for,
                     the pictures before a seek target released at once, the colour of the pictures, the counters,
                     the statistics line; (V0.0.2) the set-ups' plan and the picture block's keeping
     vdec_hevc.c     the backend over TEE HEVC (hevc/baustein/tee_hevc; on the Mac with its Mac platform)
     vdec_vp9.c      the backend over TEE VP9 (vp9/baustein/tee_vp9) - the PS3 only (MP_PLAT_PS3)
     vdec_vp9_mac.c  the Mac's VP9 stand-in: ffmpeg decoding to raw I420 through two pipes
     player.c        mp_player.h: the reader, the sound's decoder, the clock, the pictures, pause, seek, end; (V0.0.2)
                     sound only (music) and the tags */
#ifndef MP_PLAYBACK_INT_H
#define MP_PLAYBACK_INT_H
#include <stddef.h>
#include <stdint.h>
#include "mp_audio.h"
#include "mp_demux.h"
#include "mp_player.h"
#include "mp_video.h"

/* ---- a decoder backend (one per codec and platform) --------------------------------------------------------------- */
/* What a backend tells about itself for the statistics line and the player */
typedef struct {
	char name[40];                        /* e.g. "HEVC 0.2.3", "VP9 0.4.12", "VP9 (ffmpeg)" */
	int entropy, pixel;                   /* SPEs of each kind now (the stand-in: 0 / 0) */
	double fps;                           /* the decoder's own rate (its statistics) */
	int buffers;                          /* picture buffers (of the largest size) */
	int skipped;                          /* pictures the decoder left out on its own since open / flush (TEE VP9's
	                                         tvp9_skip_before) - the player counts those of playback as dropped */
	size_t memory;                        /* bytes the decoder holds (0 if unknown) */
} vdec_info;

/* ---- the set-ups (V0.0.2: more lead up to 1440p) ------------------------------------------------------------------ */
/* The pictures a decoder may run ahead of the screen are its picture buffers less the stream's references, the
   frames being decoded and the 3 the player holds - V0.0.1's 10 VP9 buffers gave about 7 pictures (117 ms at 60 fps),
   too few for the passages of a 1440p60 stream the decoder takes a little longer for. vdec_plan says which numbers of
   picture buffers a decoder tries, the most first (vdec.c has the table and the memory each takes); every step but
   the last is taken only while VDEC_RESERVE bytes stay free beside it (a block of that size held through the
   decoder's open - mp_plat.h cannot say how much memory is free); the last step is V0.0.1's set-up, as it was. */
#define VDEC_RESERVE    ((size_t)16 << 20)
#define VDEC_STEPS      4
/* the picture buffers to try for codec (MP_VCODEC_*) at max_w x max_h, the most first, into pictures[VDEC_STEPS]
   (0: the building block's own default); returns how many (1 .. VDEC_STEPS) */
int  vdec_plan(int codec, int max_w, int max_h, int *pictures);
/* (tests) the next opens refuse this many steps of their plans, as if their memory were not there (each opened
   decoder takes one step less from it), so that the step down is checked on the Mac; 0 = off */
extern int vdec_test_refuse;
int  vdec_test_refuse_step(void);         /* 1: refuse the step at hand (and count it) */

typedef struct {
	const char *codec;                    /* "VP9", "HEVC" */
	/* NULL with the reason in err (German or the decoder's own words) */
	void *(*open)(const mp_track *t, int max_w, int max_h, char *err, int errlen);
	/* 0 taken, 1 full (again later with the same packet), < 0 failed */
	int  (*feed)(void *h, const uint8_t *data, int size, int64_t pts, int key);
	void (*end)(void *h);
	/* 1 a picture (planes, pts_us, key, priv set), 0 none yet, -1 the end, < -1 failed */
	int  (*get)(void *h, mp_vframe *f);
	void (*release)(void *h, const mp_vframe *f);
	int  (*flush)(void *h);               /* 0, < 0 failed */
	void (*skip_hint)(void *h, int64_t pts);   /* frames below pts that no frame refers to may be left out (NULL: no) */
	void (*memory)(void *h, void **base, size_t *size);
	const char *(*error)(void *h);        /* NULL while all is well */
	void (*info)(void *h, vdec_info *i);
	void (*close)(void *h);
} vdec_ops;

extern const vdec_ops vdec_hevc_ops;     /* vdec_hevc.c */
extern const vdec_ops vdec_vp9_ops;      /* vdec_vp9.c (PS3) or vdec_vp9_mac.c (Mac) */

/* the size a decoder is set up for: the track's size rounded up to 1920 x 1080 / 2560 x 1440 / 3840 x 2160 /
   4096 x 2304 (portrait sizes to the same classes turned), 1920 x 1080 when the track does not say; 0, or -1 when
   the picture is larger than 4096 x 2304 (or 2304 x 4096) */
int vdec_max_size(const mp_track *t, int *max_w, int *max_h);

/* VP9: what the first frame (and a superframe's others) of a block says */
typedef struct {
	int frames;                           /* frames in the block (a superframe has up to 8) */
	int shows;                            /* one of them is shown (show_frame or show_existing_frame) */
	int key;                              /* the first frame is a key frame */
	int profile, bit_depth;
	int width, height;                    /* key frames, else 0 */
	int color_space;                      /* key frames: VP9's color_space (0 unknown, 1 BT.601, 2 BT.709, 3 SMPTE 170,
	                                         4 SMPTE 240, 5 BT.2020, 7 sRGB), else -1 */
	int full_range;                       /* key frames: color_range, else -1 */
} vdec_vp9_info;
int vdec_vp9_parse(const uint8_t *p, int n, vdec_vp9_info *v);   /* 0 parsed, -1 not a VP9 frame */

/* the decoder's count of pictures it left out on its own (vdec_info.skipped) */
int  vdec_decoder_skipped(mp_vdec *d);
/* during playback, once a display frame: the clock (pts of the picture due now) - TEE VP9 leaves out frames no other
   frame refers to below clock + 100 ms (tvp9_skip_before, as TEE-VP9-INTEGRATION.md says); the others: nothing */
void vdec_clock_hint(mp_vdec *d, int64_t clock_us);
/* pictures handed out and not released (a seek and close want 0) */
int  vdec_held(const mp_vdec *d);
/* the pictures released at once because their pts lay before the seek target (mp_vdec_skip_before) */
int  vdec_seek_skipped(const mp_vdec *d);
/* the log line prefix of a backend: "vdec: " */
void vdec_log_line(const char *line);
/* (tests) the HEVC adapter feeds Annex B access units larger than this in pieces of this size (0: a quarter of the
   decoder's input) */
extern int vdec_hevc_test_piece;
/* PS3: the decoders' picture memory, one block of its own pages (mp_big_alloc) kept from one decoder to the next
   (TEE-VP9-INTEGRATION.md: "do not let the heap grow for each new stream"; PSL1GHT's heap never shrinks): 1 MB
   aligned, at least `need` bytes - the block of the decoder before while it is large enough and not more than 8 MB
   larger, else given back and one of the size needed made. The block is then the decoder's until
   vdec_picture_block_release; NULL when there is no memory for it or another decoder has it (the decoder then
   allocates its own). Not on the Mac: TEE HEVC's Mac platform keeps its pictures in the memory it shares with its
   workers. */
void *vdec_picture_block(size_t need, size_t *size);
/* the decoder that had the block is closed (or did not open): the block is kept for the next one */
void  vdec_picture_block_release(const void *block);
/* the kept block goes back to the system now unless it would do for `need` bytes (before a reserve is taken: the
   block that goes would otherwise count against it) - not while a decoder has it */
void  vdec_picture_block_fit(size_t need);
/* the kept block goes back to the system (why: a sound-only file needs none, a picture needs the memory) - not while
   a decoder has it; nothing before the first player made the block's lock (there is no block then) */
void  vdec_picture_block_trim(const char *why);
/* the block's lock made (mp_player_open: on the UI thread, before the player's threads start) */
void  vdec_picture_block_ready(void);

/* ---- test hooks of player.c (player/tests/playback only; the app never calls them) -------------------------------- */
enum { MP_CLK_NONE = 0, MP_CLK_SYSTEM, MP_CLK_AUDIO };
typedef struct {
	int sound_only;                       /* (V0.0.2) the file plays as sound only */
	int has_decoder;                      /* a video decoder was opened (never for sound only) */
	int clock;                            /* MP_CLK_*: which clock leads */
	int64_t clock_us;                     /* the player's clock at t (INT64_MIN: none) */
	int64_t select_clock_us;              /* the clock the last call chose its pictures by */
	int64_t audio_clock_us;               /* mp_astream_clock_us at t (INT64_MIN without a stream) */
	int64_t audio_queued_us;              /* mp_astream_queued_us (0 without a stream) */
	int has_audio;                        /* a stream plays */
	int gate_open;                        /* the stream is let out (after the first picture, at its time) */
	int sys_stand, buffering;             /* the system clock stands for a late picture / the sound runs dry */
	int held;                             /* decoder pictures the player holds */
	int still;                            /* the picture on screen is the still of a seek */
	int seek_phase;                       /* 0: no seek under way */
	int video_eos, audio_done, reader_eof;
	int dropped_own, dropped_decoder;     /* pictures dropped late by the player / left out by the decoder */
	int seek_skipped;                     /* pictures before a seek target released at once */
	int mem_registered, still_registered; /* the picture memory / the still's buffer registered with the renderer */
	int resyncs;                          /* the sound started anew after it stalled or jumped */
	int64_t pictures_taken;               /* pictures taken from the decoder since open */
	int64_t audio_written;                /* frames (at the sound's rate) written into the stream since open - after
	                                         the trims at the start (priming, a seek's target) and at the end */
	const mp_astream *stream;             /* the player's sound stream (NULL without sound): its counters
	                                         (audio_int.h's mp_astream_stats_get) until mp_player_close */
} mp_player_test_view;
/* 1 when the frame to be shown at display_time_us can be decided without waiting for the decoders: the picture due
   then is there (or a later one), the sound is queued well ahead (or over), or the player is paused, ended, failed.
   The Mac test runs the virtual clock frame by frame only when it says 1 (real time may be slower than the clock). */
int  mp_player_test_ready(mp_player *p, int64_t display_time_us);
/* the sound's part of it only (a test that lets the pictures fall behind on purpose) */
int  mp_player_test_sound_ready(mp_player *p);
/* (tests) hold back the pictures (none taken from the decoder: the next is late) and / or the sound (no packet decoded:
   it comes late) until called again with 0 */
void mp_player_test_hold(mp_player *p, int pictures, int sound);
void mp_player_test_view_get(mp_player *p, int64_t t, mp_player_test_view *v);

#endif
