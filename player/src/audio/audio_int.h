/* audio_int.h - TEE Media Player PS3: the sound part's own interfaces (src/audio/ and the two audio_out.c), beside
   the contract mp_audio.h. Nothing outside the sound part and its tests includes this file. */
#ifndef MP_AUDIO_INT_H
#define MP_AUDIO_INT_H
#include <stdint.h>
#include "../core/mp_audio.h"

/* ---- proposed for mp_audio.h (see the leaf's report); used here until the driver decides ------------------------ */
/* (MP_ADEC_MAX_FRAMES: in mp_audio.h - 16384 since the driver took leaf 2.5's proposal; mp_adec_decode's out needs
   room for that many frames x mp_adec_channels) */
/* frames the last mp_adec_decode decoded but did not hand out: Opus pre-skip and the run-in after mp_adec_reset,
   AAC's first frame (decoder delay) and the first after a reset. The PCM it returned starts this many frames (at
   mp_adec_rate) after the packet's first sample: its first frame's time stamp is
   packet pts - track codec delay + skipped * 1e6 / rate */
int mp_adec_skipped(const mp_adec *d);

/* ---- the device's counters (each audio_out.c) -------------------------------------------------------------------- */
typedef struct {
	int64_t blocks;                       /* blocks filled */
	int64_t underruns;                    /* blocks the device played before they were filled (PS3: the port passed
	                                         the filler; Mac: never - its clock waits for the filler) */
	int64_t late_us_max;                  /* PS3: the latest an event was taken after its block began */
	int64_t timestamp_fallbacks;          /* PS3: play times taken from the event time, not the port's time stamp */
	int lead_blocks;                      /* blocks filled ahead of the one playing */
	int block_frames;                     /* frames a block (256) */
} mp_audio_dev_stats;
void mp_audio_device_stats(mp_audio_dev_stats *st);

/* ---- the resampler (resample.c): any rate 8 .. 96 kHz -> 48 kHz ------------------------------------------------- */
/* A windowed-sinc polyphase filter (Kaiser, 105 dB stop band, pass band to 0.9 x the lower Nyquist frequency, stop band
   from the lower Nyquist frequency): exact phases where 48000 / rate reduces to at most MP_RS_MAX_PHASES phases (every
   usual rate), else MP_RS_TABLE phases interpolated linearly. Output frame k is the input's band-limited value at input
   position k * rate / 48000 - delay: a fixed delay of taps / 2 input frames (mp_rs_delay_in). */
#define MP_RS_MAX_PHASES 1024
#define MP_RS_TABLE 512
typedef struct mp_rs mp_rs;
mp_rs *mp_rs_new(int in_rate, int channels);   /* channels 1 or 2; NULL: no memory or a rate out of range */
void   mp_rs_free(mp_rs *r);
void   mp_rs_reset(mp_rs *r);                  /* history to silence, position 0 */
int    mp_rs_taps(const mp_rs *r);             /* filter length in input frames */
double mp_rs_delay_in(const mp_rs *r);         /* the delay in input frames (taps / 2) */
/* output frames that n more input frames complete / the most input frames whose output fits in max_out frames */
int    mp_rs_out_for(const mp_rs *r, int n_in);
int    mp_rs_in_for(const mp_rs *r, int max_out);
/* consumes n_in frames (interleaved, `channels` a frame; NULL = silence) and writes every output frame they complete
   to out as interleaved stereo (a mono input on both channels); out needs room for mp_rs_out_for(r, n_in) frames.
   Returns the frames written. */
int    mp_rs_process(mp_rs *r, const float *in, int n_in, float *out);
/* the tail: the output frames the last taps / 2 input frames still owe (their filter reaches into input not there
   yet), made as if silence followed - from a copy of the history: the resampler is unchanged and goes on with the
   real input. out needs room for mp_rs_tail_max(r) frames (interleaved stereo). Returns the frames written: those
   that would follow the last mp_rs_process output had silence come. */
int    mp_rs_tail_max(const mp_rs *r);
int    mp_rs_tail(mp_rs *r, float *out);

/* ---- the stream and the mixer (astream.c, mixer.c) ------------------------------------------------------------- */
#define MP_MIX_BLOCK 256                      /* the mixer's block (the PS3 port's); fill splits longer requests */
/* the audio thread's part of a stream: adds up to `frames` frames of the ring (stereo, volume ramped from g0 to g1)
   to acc and notes that they play from play_time_us. Called by the mixer only, with its stream lock held. */
void mp_astream_mix_(mp_astream *s, float *acc, int frames, int64_t play_time_us, float g0, float g1);
/* the mixer's side of open / close: the stream it mixes (one at a time); 0 = taken, -1 = a stream is open already */
int  mp_mixer_attach_(mp_astream *s);
void mp_mixer_detach_(mp_astream *s);
int  mp_mixer_running_(void);                 /* mp_audio_init succeeded and no shutdown since */
/* the mixer's fill (what mp_audio_init hands the device) - for tests that drive a simulated device themselves */
void mp_mixer_fill_(float *out, int frames, int64_t play_time_us, void *user);

typedef struct {
	int64_t blocks;                       /* blocks mixed */
	int64_t limited_blocks;               /* blocks in which the limiter lowered the gain */
	float min_gain;                       /* the lowest limiter gain since init */
	int64_t sounds_started, sounds_stolen, commands_lost;
	int voices_active;
} mp_mixer_stats;
void mp_mixer_stats_get(mp_mixer_stats *st);

typedef struct {
	int64_t frames_in;                    /* input frames taken (time line, silence included) */
	int64_t silence_frames;               /* input frames of silence inserted for gaps > 40 ms */
	int64_t dropped_frames;               /* input frames dropped for overlaps */
	int64_t anchors;                      /* time stamp anchors set (start, small gaps) */
	int64_t starved_blocks;               /* blocks the ring could not fill while playing */
	int64_t frames_out;                   /* 48 kHz frames handed to the device */
} mp_astream_stats;
void mp_astream_stats_get(const mp_astream *s, mp_astream_stats *st);

/* ---- down-mixing (adec.c) -------------------------------------------------------------------------------------- */
/* speaker positions (the values of faad2's channel_position) */
enum { MP_POS_UNKNOWN = 0, MP_POS_FC, MP_POS_FL, MP_POS_FR, MP_POS_SL, MP_POS_SR, MP_POS_BL, MP_POS_BR, MP_POS_BC,
       MP_POS_LFE };
/* ITU-R BS.775 stereo down-mix gains for n channels at these positions: front left / right 1, centre 0.7071 to both,
   side and back left / right 0.7071 to their side, back centre 0.5 to both, LFE 0, unknown 0.7071 to both; then
   scaled so that no output can exceed the largest input (each output's gains sum to at most 1) */
void mp_downmix_gains(int n, const unsigned char *pos, float *gl, float *gr);

#endif
