/* mp_audio.h - TEE Media Player PS3: sound. One output at 48 kHz stereo (float) fed by a mixer thread from the UI
   sounds (mp_assets.h) and one stream (the film's sound). The platform supplies the device (src/plat/ps3/audio_out.c:
   PSL1GHT's audio port, 8 blocks of 256 frames; src/plat/mac/audio_out.c: a clock that consumes at 48 kHz and can
   write what it would have played to a WAV file for tests); the mixer, the stream's ring buffer, the resampler and
   the decoders are portable (src/audio/). */
#ifndef MP_AUDIO_H
#define MP_AUDIO_H
#include <stdint.h>

#define MP_AUDIO_RATE 48000

/* ---- the device (platform) ------------------------------------------------------------------------------------- */
/* the platform calls `fill` from its audio thread for every block of `frames` stereo frames to play, interleaved
   float -1 .. 1, and keeps the time the block's first frame reaches the speaker in *play_time_us (mp_time_us), so
   that the stream can tell what is heard when */
typedef void (*mp_audio_fill_fn)(float *out, int frames, int64_t play_time_us, void *user);
int  mp_audio_device_open(mp_audio_fill_fn fill, void *user);   /* 0 on success */
void mp_audio_device_close(void);
int  mp_audio_device_latency_us(void);    /* from fill to the speaker, about */

/* ---- the mixer (src/audio/mixer.c) ----------------------------------------------------------------------------- */
int  mp_audio_init(void);                 /* opens the device with the mixer as its fill */
void mp_audio_shutdown(void);
void mp_sound_play(int id);               /* MP_SND_*: starts the UI sound (several may overlap; at most 8 at once) */
void mp_sound_volume(float v);            /* UI sounds 0 (off) .. 1 */
void mp_stream_volume(float v);           /* the film's sound 0 .. 1 */

/* ---- the stream: PCM from the playback engine ------------------------------------------------------------------ */
typedef struct mp_astream mp_astream;
/* at most one stream at a time; rate 8000 .. 96000 (resampled to 48 kHz), 1 or 2 channels (more: mixed down by the
   decoder). NULL when there is no working device: the player then plays without sound. */
mp_astream *mp_astream_open(int rate, int channels);
/* appends PCM (interleaved float) whose first frame has time stamp pts_us; returns the frames taken (may be fewer
   than given when the ring is full: the caller tries again later). A gap or overlap of the time stamps against the
   samples queued is absorbed: the stream inserts silence for a gap > 40 ms and drops samples of an overlap. After a
   partial write the caller writes the rest with pts_us + taken * 1e6 / rate. */
int  mp_astream_write(mp_astream *s, const float *pcm, int frames, int64_t pts_us);
int  mp_astream_room(const mp_astream *s);       /* frames that fit now (at the input rate) */
int64_t mp_astream_queued_us(const mp_astream *s);   /* the sound queued and not heard yet */
/* the time stamp of the sample heard at mp_time_us() == now (the master clock of playback); -1 before the first
   sample was heard or while paused before any */
int64_t mp_astream_clock_us(const mp_astream *s, int64_t now);
void mp_astream_pause(mp_astream *s, int on);    /* paused: outputs silence, the clock stands still */
void mp_astream_flush(mp_astream *s);            /* drops everything queued (seek); the clock restarts with the next write */
void mp_astream_close(mp_astream *s);            /* only after its writer thread has stopped */

/* ---- decoders (src/audio/adec.c) ------------------------------------------------------------------------------- */
/* PCM (WAV, Matroska A_PCM): the track's extradata is 3 bytes - bits per sample (integer 8, 16, 24 or 32; float 32
   or 64), 1 if float, 1 if big-endian - and, when the file names its speakers (WAVE_FORMAT_EXTENSIBLE), 4 more: the
   WAVE channel mask, little-endian (the downmix of more than two channels places the speakers by it).
   MP3 / FLAC / Vorbis (V0.0.2 wave 2, leaf 2.5): decoded by minimp3, dr_flac and stb_vorbis. MP3: no extradata (the
   frames say it all; MP2 too). Vorbis' extradata: its three headers in Xiph lacing (as Matroska's A_VORBIS
   CodecPrivate). FLAC's: "fLaC" with its metadata blocks (Matroska's A_FLAC), a metadata block (header and
   STREAMINFO), or the 34-byte STREAMINFO alone (Ogg FLAC, MP4's dfLa as the demuxers give it). */
enum { MP_ACODEC_NONE = 0, MP_ACODEC_OPUS, MP_ACODEC_AAC, MP_ACODEC_PCM, MP_ACODEC_MP3, MP_ACODEC_FLAC, MP_ACODEC_VORBIS,
       MP_ACODEC_OTHER };
typedef struct mp_adec mp_adec;
/* extradata: Opus: the OpusHead (WebM CodecPrivate / MP4 dOps converted to OpusHead); AAC: the AudioSpecificConfig
   (MP4 esds / Matroska CodecPrivate; for an ADTS file the demuxer makes it from the first header - every container's
   packets are raw AAC frames, without ADTS headers). The PCM comes at the decoder's own rate (mp_adec_rate: Opus
   48000, AAC the stream's); more than two channels are mixed down to stereo, mono stays mono. */
mp_adec *mp_adec_open(int codec, const uint8_t *extradata, int extralen, int sample_rate, int channels);
int  mp_adec_rate(const mp_adec *d);      /* the rate of the PCM it returns */
int  mp_adec_channels(const mp_adec *d);  /* 1 or 2 */
#define MP_ADEC_MAX_FRAMES 16384         /* the most PCM frames one packet can give: FLAC's streamable subset above
                                            48 kHz (blocks up to 16384; ffmpeg writes 8192 at 88.2 / 96 kHz) - Opus
                                            gives 5760 at most (120 ms at 48 kHz), AAC 2048, MP3 1152 */
/* one packet -> PCM (interleaved float) into out (room for max_frames); returns frames, < 0 on a broken packet (the
   caller goes on with the next). out must be word-aligned (the PPU's floating-point stores trap on an unaligned
   address): -1 otherwise */
int  mp_adec_decode(mp_adec *d, const uint8_t *pkt, int len, float *out, int max_frames);
/* frames the last mp_adec_decode produced and did not hand out (Opus pre-skip, the run-in after a reset, AAC's first
   frame): the first returned frame's time stamp is pkt_pts + skipped * 1e6 / rate (pkt_pts: the packet's time stamp
   as the demuxer gives it) */
int  mp_adec_skipped(const mp_adec *d);
void mp_adec_reset(mp_adec *d);           /* after a seek */
void mp_adec_close(mp_adec *d);

#endif
