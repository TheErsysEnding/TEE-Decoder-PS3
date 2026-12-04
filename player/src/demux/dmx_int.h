/* dmx_int.h - TEE Media Player PS3, containers: what the demuxers of src/demux share. Not an interface of the player
   (that is mp_demux.h); nothing outside src/demux includes it.

   Layout: dmx_core.c (the mp_demux_* functions, format detection, the probe), dmx_io.c (buffered reading over
   mp_plat.h's files), dmx_codec.c (codec headers: HEVC parameter sets / slice headers, hvcC, VP9 frame header, AAC
   AudioSpecificConfig, Opus head, frame rates, time arithmetic), dmx_tags.c (the tags: Vorbis comments, ID3v2 / v1,
   text conversion to UTF-8), dmx_mkv.c, dmx_mp4.c, dmx_ivf.c, dmx_annexb.c, and the sound files of V0.0.2:
   dmx_ogg.c, dmx_wav.c, dmx_adts.c.

   Time: every format keeps its own ticks and converts with dmx_rescale (round to nearest, halves away from zero) at
   the end, so that a time stamp is the container's value converted once. */
#ifndef DMX_INT_H
#define DMX_INT_H
#include <stddef.h>
#include <stdint.h>
#include "mp_demux.h"
#include "mp_audio.h"
#include "mp_plat.h"

/* mp_demux_trace: the steps left to log (0: off) */
extern int dmx_trace_left;
#define DMX_TRACE(...) do { if (dmx_trace_left > 0) { dmx_trace_left--; mp_log(__VA_ARGS__); } } while (0)

#define DMX_MAX_TRACKS   64                 /* more are ignored */
#define DMX_MAX_PACKET   (48 << 20)         /* a larger packet is an error (a broken file), not an allocation */
#define DMX_IO_BLOCK     (256 << 10)        /* bytes a buffered read asks the file for (PS3: few, large calls) */
#define DMX_PROBE_BLOCK  (64 << 10)         /* ... while probing (headers only) */
#define DMX_PAD          16                 /* zero bytes after every packet (decoders that read a little ahead) */
#define DMX_NOTS         INT64_MIN

/* ---- allocation (the Mac tests count it: DMX_ALLOC_HOOK) ------------------------------------------------------- */
#ifdef DMX_ALLOC_HOOK
void *dmx_test_alloc(size_t n);
void *dmx_test_realloc(void *p, size_t n);
void  dmx_test_free(void *p);
#define dmx_alloc   dmx_test_alloc
#define dmx_realloc dmx_test_realloc
#define dmx_free    dmx_test_free
#else
#include <stdlib.h>
#define dmx_alloc   malloc
#define dmx_realloc realloc
#define dmx_free    free
#endif
void *dmx_zalloc(size_t n);                 /* zeroed; NULL when n is 0 or too large */
/* grows *buf (with *cap elements of size elem) to hold at least n; 0 on success, -1 (buffer unchanged) when it
   cannot */
int dmx_grow(void **buf, int64_t *cap, int64_t n, size_t elem);

/* ---- buffered reading ---------------------------------------------------------------------------------------- */
typedef struct {
	mp_file *f;
	int64_t size;                           /* the file's size */
	uint8_t *buf;                           /* the block buffer (cap bytes) */
	int cap;
	int block;                              /* bytes a refill asks for (<= cap) */
	int64_t buf_pos;                        /* file offset of buf[0] */
	int buf_len;                            /* valid bytes in buf */
	int64_t pos;                            /* where the next read starts */
	int64_t fpos;                           /* where the file stands (-1: not known), to spare mp_fseek calls */
	int err;                                /* a file call failed (sticky) */
	int64_t calls, bytes;                   /* mp_fread calls and bytes so far (statistics, the probe's tests) */
} dmx_io;

int  dmx_io_open(dmx_io *io, const char *path, int block);    /* 0 on success */
void dmx_io_close(dmx_io *io);
void dmx_io_block(dmx_io *io, int block);                     /* changes the refill size (<= the first one) */
static inline int64_t dmx_tell(const dmx_io *io) { return io->pos; }
static inline void dmx_seek(dmx_io *io, int64_t pos) { io->pos = pos < 0 ? 0 : pos; }
static inline void dmx_skip(dmx_io *io, int64_t n) { dmx_seek(io, io->pos + n); }
static inline int dmx_eof(const dmx_io *io) { return io->pos >= io->size; }
/* copies n bytes from the position on; returns how many (fewer at the end of the file or after an error) */
int64_t dmx_read(dmx_io *io, void *dst, int64_t n);
/* up to n (<= cap) bytes at the position without moving it: *got is how many are there (fewer only at the end of
   the file or after an error); the pointer is valid until the next call on io */
const uint8_t *dmx_peek(dmx_io *io, int n, int *got);
/* reads exactly n bytes: 0, or -1 (short) */
static inline int dmx_readx(dmx_io *io, void *dst, int64_t n) { return dmx_read(io, dst, n) == n ? 0 : -1; }

/* ---- big-endian / little-endian fields (never the host's order) -------------------------------------------------- */
static inline uint32_t rb16(const uint8_t *p) { return (uint32_t)p[0] << 8 | p[1]; }
static inline uint32_t rb24(const uint8_t *p) { return (uint32_t)p[0] << 16 | (uint32_t)p[1] << 8 | p[2]; }
static inline uint32_t rb32(const uint8_t *p)
{
	return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}
static inline uint64_t rb64(const uint8_t *p) { return (uint64_t)rb32(p) << 32 | rb32(p + 4); }
static inline uint32_t rl16(const uint8_t *p) { return (uint32_t)p[1] << 8 | p[0]; }
static inline uint32_t rl32(const uint8_t *p)
{
	return (uint32_t)p[3] << 24 | (uint32_t)p[2] << 16 | (uint32_t)p[1] << 8 | p[0];
}
static inline uint64_t rl64(const uint8_t *p) { return (uint64_t)rl32(p + 4) << 32 | rl32(p); }
static inline void wl16(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static inline void wl32(uint8_t *p, uint32_t v) { wl16(p, v); wl16(p + 2, v >> 16); }
#define FOURCC(a, b, c, d) ((uint32_t)(a) << 24 | (uint32_t)(b) << 16 | (uint32_t)(c) << 8 | (uint32_t)(d))

/* IEEE floats from their bits. Never a float read straight from a buffer: the PPU stops a thread on a floating-point
   load from an address that is not word-aligned (an alignment interrupt), and GCC turns "the bytes, then memcpy into
   a float" into exactly such a load (lfs / lfd) from the buffer's own address. The bits go through an aligned local
   that the empty asm makes the compiler keep in memory, so the floating-point load is from the stack (see ebml_float
   in dmx_mkv.c: every Matroska file whose Duration lay at such an offset froze the console, 2 Dec 2026).
   build_check.sh compiles every demuxer and adec.c with the shipped flags and checks their PPU listings
   (ppu_floats.mjs): every floating-point load AND store must use an address that is provably word-aligned - the
   stack, the TOC (the compiler's constants), a pointer whose alignment the code shows. So the demuxers keep no float
   or double in their structures, convert integers that lie in memory with dmx_i2d and doubles to integers with
   dmx_d2i (else GCC stores fctidz's result from the floating-point register straight into the integer's place). */
static inline double dmx_f64_bits(uint64_t bits)
{
	union {
		uint64_t u;
		double d;
	} x;

	x.u = bits;
	__asm__ volatile("" : "+m"(x));
	return x.d;
}

static inline float dmx_f32_bits(uint32_t bits)
{
	union {
		uint32_t u;
		float f;
	} x;

	x.u = bits;
	__asm__ volatile("" : "+m"(x));
	return x.f;
}

/* an integer as a double: GCC converts an int64 that lies in memory with an lfd straight from its address (and fcfid);
   the empty asm keeps the value in a register, so the conversion goes through the stack */
static inline double dmx_i2d(int64_t v)
{
	__asm__("" : "+r"(v));
	return (double)v;
}

/* a double to an integer (truncated) through a general register: the conversion's floating-point store goes to the
   stack, the integer's own place is written by an integer store */
static inline int64_t dmx_d2i(double x)
{
	int64_t v = (int64_t)x;

	__asm__("" : "+r"(v));
	return v;
}

/* ---- a bit reader (MSB first) over memory --------------------------------------------------------------------- */
typedef struct {
	const uint8_t *p;
	int64_t len_bits, pos;                  /* reading past the end gives zeros and sets err */
	int err;
} dmx_bits;
void     dmx_bits_init(dmx_bits *b, const uint8_t *p, int len);
uint32_t dmx_u(dmx_bits *b, int n);         /* n <= 32 */
void     dmx_skip_bits(dmx_bits *b, int64_t n);
uint32_t dmx_ue(dmx_bits *b);               /* Exp-Golomb (values above 2^32 - 2 set err) */
int32_t  dmx_se(dmx_bits *b);

/* ---- time ------------------------------------------------------------------------------------------------------ */
/* a * b / c rounded to the nearest (halves away from zero) without overflow in between; c > 0, b >= 0; a result
   outside int64 or DMX_NOTS in gives DMX_NOTS */
int64_t dmx_rescale(int64_t a, int64_t b, int64_t c);
/* a * b when it fits, else DMX_NOTS */
int64_t dmx_mul(int64_t a, int64_t b);
/* a frame rate from n frames over `ticks` of a time base tb_num / tb_den, snapped to the usual rates (24000/1001,
   24, 25, 30000/1001, 30, 48, 50, 60000/1001, 60, 100, 120 ...) when within 0.1 %; 0 when it cannot tell */
int dmx_guess_fps(int64_t frames, int64_t ticks, int64_t tb_num, int64_t tb_den, int *num, int *den);
void dmx_reduce(int64_t *num, int64_t *den);
/* the frame rate of frames with these durations (runs: delta ticks of tb_num / tb_den s, count frames): the most
   common duration when it is within 1 % of the mean (exact; a first or last odd frame does not move it), else the
   mean (time stamps of whole milliseconds jitter), snapped as dmx_guess_fps; 0 when it cannot tell */
int dmx_fps_runs(const int64_t *delta, const int64_t *count, int n, int64_t tb_num, int64_t tb_den, int *num, int *den);

/* ---- codec headers --------------------------------------------------------------------------------------------- */
typedef struct {
	int ok;
	int vps_id, sps_id;
	int max_sub_layers;
	int profile_space, tier, profile_idc, level_idc;
	uint32_t compat;                        /* general_profile_compatibility_flags */
	int chroma_format_idc, separate_colour_plane;
	int width, height;                      /* after the conformance window */
	int bit_depth_luma, bit_depth_chroma;
	int log2_max_poc_lsb;
	int max_dec_pic_buffering, max_num_reorder, max_latency_increase_plus1;   /* of the highest sub-layer */
	int timing;                             /* VUI timing info present */
	uint32_t num_units_in_tick, time_scale;
	int field_seq;
} dmx_hevc_sps;
typedef struct {
	int ok;
	int pps_id, sps_id;
	int dependent_slices, output_flag_present, num_extra_slice_header_bits;
	int tiles, entropy_sync;
} dmx_hevc_pps;
/* removes the emulation prevention bytes of a NAL unit (header included): returns the length written to dst */
int dmx_hevc_unescape(uint8_t *dst, int cap, const uint8_t *src, int len);
/* parse escaped NAL units (from the 2-byte header on); 0 on success */
int dmx_hevc_parse_vps(const uint8_t *nal, int len, uint32_t *num_units_in_tick, uint32_t *time_scale);
int dmx_hevc_parse_sps(const uint8_t *nal, int len, dmx_hevc_sps *s);
int dmx_hevc_parse_pps(const uint8_t *nal, int len, dmx_hevc_pps *p);

typedef struct {
	int ok;                                 /* the record parsed */
	int nal_length_size;
	int profile_idc, bit_depth, chroma_format_idc;
	int have_sps, have_pps;
	dmx_hevc_sps sps;                       /* the first SPS of the record */
	dmx_hevc_pps pps;                       /* its first PPS */
	uint32_t vps_tick, vps_scale;           /* VPS timing (0 if none) */
} dmx_hvcc;
int dmx_parse_hvcc(const uint8_t *rec, int len, dmx_hvcc *h);

typedef struct {
	int ok;
	int profile;                            /* 0 .. 3 */
	int show_existing, key, show_frame;
	int bit_depth;                          /* key / intra-only frames, else 0 */
	int width, height;                      /* key frames, else 0 */
} dmx_vp9_hdr;
int dmx_parse_vp9(const uint8_t *p, int len, dmx_vp9_hdr *v);   /* the frame header of p (first frame) */

/* AudioSpecificConfig: object type, sample rate, channels (0 when the config says "from the PCE"); 0 on success */
int dmx_parse_asc(const uint8_t *p, int len, int *aot, int *rate, int *channels);
int dmx_make_asc(uint8_t out[5], int aot, int rate, int channels, int sbr);   /* returns its length */
/* an AudioSpecificConfig of channel configuration 0: the channels its program_config_element names (ISO/IEC 14496-3
   4.4.1.1 / 4.5.2.1.2: the front, side and back elements - a channel pair two - and the LFE channels); 0 when it has
   no PCE that parses (or one of no channel), -1 when the configuration is not 0 or the object type has no
   GASpecificConfig (nothing to say) */
int dmx_asc_pce_channels(const uint8_t *p, int len);
#define DMX_PCE_MAX 320                     /* bytes a program_config_element takes at most (re-aligned, comment too) */
/* copies a program_config_element from b (just behind its 3-bit element id; byte_alignment() relative to the start
   of b's buffer, as in a raw_data_block) to out, re-aligned to out's start (an AudioSpecificConfig's PCE starts at
   its byte 2: the same alignment) - ffmpeg's ff_copy_pce_data; b is left behind the PCE (byte-aligned). Returns the
   bytes written and the channels it names, -1 when it does not parse or does not fit */
int dmx_copy_pce(dmx_bits *b, uint8_t *out, int cap, int *channels);
/* OpusHead (RFC 7845): channels, pre-skip; 0 on success */
int dmx_parse_opus_head(const uint8_t *p, int len, int *channels, int *preskip);
/* MP4's dOps (OpusSpecificBox payload) -> an OpusHead in out (room for 19 + 2 + 255 bytes); returns its length */
int dmx_dops_to_opus_head(const uint8_t *dops, int len, uint8_t *out, int cap);
/* Vorbis' packet durations (Vorbis I 4.3.1; ffmpeg's av_vorbis_parse_frame): the block sizes of the identification
   header, the modes' block flags from the setup header (read from its end, as ffmpeg's vorbis_parser.c does - the
   mode list is the last thing in it), and the block of the packet before */
typedef struct {
	int ok;                                 /* the setup header's modes were found */
	int bs[2];                              /* the short / long block size (set from the identification header) */
	int modes, mode_mask, prev_mask, prev_bs;
	uint8_t mode_long[64];
} dmx_vorbis;
/* the block sizes of the identification header (30 bytes and more: "\x01vorbis" ...); 0, -1 when they are not
   64 - 8192, short <= long */
int dmx_vorbis_id(dmx_vorbis *v, const uint8_t *p, int64_t n);
/* the setup header ("\x05vorbis" ...): its modes; 0, -1 */
int dmx_vorbis_setup(dmx_vorbis *v, const uint8_t *p, int64_t n);
/* after a seek or before a stream's first packet: the previous block taken as short (ffmpeg's parser) */
void dmx_vorbis_reset(dmx_vorbis *v);
/* the samples a packet adds - (previous block + this block) / 4; a header packet 0 -, -1 when it is not one of the
   stream's */
int64_t dmx_vorbis_samples(dmx_vorbis *v, const uint8_t *p, int64_t n);
/* the three headers of Xiph-laced extradata (Matroska's A_VORBIS CodecPrivate, mp_audio.h's Vorbis extradata):
   their starts and lengths; 0, -1 */
int dmx_xiph3(const uint8_t *e, int len, const uint8_t *h[3], int hl[3]);

/* ---- tags (dmx_tags.c) ----------------------------------------------------------------------------------------- */
/* mp_demux_tag's keys; every format maps its own names onto them (Matroska SimpleTags, MP4 ilst atoms, Vorbis
   comments, RIFF INFO, ID3) */
enum { DMX_TAG_TITLE = 0, DMX_TAG_ARTIST, DMX_TAG_ALBUM, DMX_TAG_DATE, DMX_TAG_TRACK, DMX_NTAGS };
#define DMX_TAG_LEN 128                     /* bytes a tag keeps (UTF-8, cut at a character's boundary) */
/* text encodings of the sources: DMX_TXT_TEXT is UTF-8 when it is valid UTF-8, else ISO 8859-1 (RIFF INFO and
   Matroska / MP4 strings of old writers); UTF-16 with a byte order mark (big-endian without one) */
enum { DMX_TXT_UTF8 = 0, DMX_TXT_TEXT, DMX_TXT_LATIN1, DMX_TXT_UTF16, DMX_TXT_UTF16BE };
/* TITLE, ARTIST, ALBUM, DATE, TRACKNUMBER (case does not matter) -> DMX_TAG_*, else -1 */
int  dmx_tag_key(const uint8_t *name, int64_t len);
/* stores tag `key` from n bytes of text (converted to UTF-8, control characters as spaces, spaces at both ends
   off, cut at DMX_TAG_LEN) when it is not empty and prio is higher than the stored one's (the first of equals) */
void dmx_tag_set(mp_demux *d, int key, const uint8_t *s, int64_t n, int enc, int prio);
/* n bytes of text in an encoding -> UTF-8 in dst (cap bytes with the 0, cut at a character); returns the length */
int  dmx_text_utf8(char *dst, int cap, const uint8_t *s, int64_t n, int enc);
/* a UTF-8 string into a smaller buffer, cut at a character's boundary */
void dmx_utf8_copy(char *dst, int cap, const char *src);
/* a Vorbis comment list (Vorbis I 5.2.1 / RFC 7845 5.2) from its vendor length on: TITLE ARTIST ALBUM DATE
   TRACKNUMBER */
void dmx_vorbis_comments(mp_demux *d, const uint8_t *p, int64_t n, int prio);
/* the length of the ID3v2 tag (header, frames, padding, footer) p starts with, 0 if it does not start one */
int64_t dmx_id3v2_len(const uint8_t *p, int n);
/* the tags of a whole ID3v2.2 / 2.3 / 2.4 tag: TIT2 TPE1 TALB TDRC / TYER TRCK (v2.2: TT2 TP1 TAL TYE TRK); TYER with
   TDAT and TIME (4 digits each) make "YYYY-MM-DD hh:mm" as ffmpeg's merge_date does */
void dmx_id3v2_tags(mp_demux *d, const uint8_t *p, int64_t n, int prio);
/* the 128 bytes of an ID3v1 tag ("TAG"): title, artist, album, year, track (ID3v1.1) */
void dmx_id3v1_tags(mp_demux *d, const uint8_t *p, int prio);
/* the end of a stream of frames in front of the tags appended to a file - ID3v1 ("TAG", an Enhanced TAG "TAG+" in
   front of it), APEv2 (its footer), Lyrics3 v2, an ID3v2.4 tag with its footer ("3DI") - in any order, from end back
   to first at most; the ID3v1 tag's text at prio. Returns the stream's end */
int64_t dmx_end_tags(mp_demux *d, int64_t first, int64_t end, int prio);

/* ---- tracks: names and what the player can play --------------------------------------------------------------- */
void dmx_track_init(mp_track *t, int index);
void dmx_set_name(mp_track *t, const char *name);
/* track i as PCM (MP_ACODEC_PCM, "PCM") with mp_audio.h's extradata: bits per sample, 1 if float, 1 if big-endian -
   followed, when mask is not 0, by the WAVE channel mask (4 bytes, little-endian: the speakers' positions for the
   down-mix of more than two channels). 8-bit samples are unsigned (WAV, Matroska), the others signed. 0, -1 */
int dmx_set_pcm(mp_demux *d, int i, int bits, int is_float, int big_endian, uint32_t mask);
/* 1 when (bits, float) is a PCM format mp_adec decodes: 8 / 16 / 24 / 32-bit integer, 32 / 64-bit float */
int dmx_pcm_ok(int bits, int is_float);

/* ---- the demuxer ----------------------------------------------------------------------------------------------- */
typedef struct dmx_ops {
	int  (*read)(mp_demux *d, mp_packet *p);       /* 1 packet, 0 end, < 0 error (dmx_fail) */
	int  (*seek)(mp_demux *d, int64_t pts_us);     /* 0, < 0 */
	void (*close)(mp_demux *d);                    /* frees priv */
	void (*enable)(mp_demux *d, int track);        /* a track is switched on while reading (NULL: nothing to do) */
} dmx_ops;

struct mp_demux {
	const dmx_ops *ops;
	void *priv;
	dmx_io io;
	int probe;                              /* opened by mp_demux_probe: headers only */
	char format[16];
	mp_track tracks[DMX_MAX_TRACKS];
	uint8_t *extra[DMX_MAX_TRACKS];         /* the tracks' extradata (owned) */
	int hevc_tiles[DMX_MAX_TRACKS];         /* HEVC tracks whose PPS enables tiles (the decoder has none) */
	int hevc_chroma[DMX_MAX_TRACKS], hevc_depth[DMX_MAX_TRACKS];   /* 0 if unknown */
	int aac_aot[DMX_MAX_TRACKS];            /* AAC audio object type (0 if unknown) */
	const char *refuse[DMX_MAX_TRACKS];     /* why the player cannot play a track whatever its codec says (German,
	                                           static text for dmx_reason; NULL: no such reason) */
	int ntracks;
	int enabled[DMX_MAX_TRACKS];
	int64_t duration_us;
	char title[128];
	char tag[DMX_NTAGS][DMX_TAG_LEN];       /* mp_demux_tag (dmx_tag_set) */
	int tag_prio[DMX_NTAGS];
	int can_seek;
	int eof;
	char err[160];
	uint8_t *pkt;                           /* the packet buffer (one, grown to the largest packet) */
	int64_t pkt_cap;
};

/* a new track (NULL when there are DMX_MAX_TRACKS) */
mp_track *dmx_new_track(mp_demux *d, int type);
/* copies the extradata of track i; 0, -1 */
int dmx_set_extra(mp_demux *d, int i, const uint8_t *p, int len);
/* the packet buffer with room for n bytes (+ DMX_PAD zeros); NULL with the error set when it cannot */
uint8_t *dmx_pkt_room(mp_demux *d, int64_t n);
/* sets the error text (printf) and returns -1 */
int dmx_fail(mp_demux *d, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
/* the track that a seek positions: the enabled video track, else the first enabled track; -1 if none */
int dmx_seek_track(const mp_demux *d);
/* HEVC tracks: records chroma format / bit depth / tiles (and profile, size, frame rate where the track has none)
   from parsed parameter sets */
void dmx_hevc_note(mp_demux *d, int i, const dmx_hevc_sps *s, const dmx_hevc_pps *p);
/* an HEVC track with an hvcC as its extradata: nal_length_size, profile and the dmx_hevc_note of its SPS / PPS */
void dmx_hevc_from_hvcc(mp_demux *d, int i);
/* 1: the player can play track i (video: VP9 profile 0, HEVC Main 8-bit 4:2:0 without tiles; audio: Opus, AAC) */
int dmx_playable(const mp_demux *d, int i);
/* after a format's open: AAC tracks whose AudioSpecificConfig has channel configuration 0 take their channels from
   its PCE, or are refused when it has none (the decoder could not know the channels) */
void dmx_check_aac(mp_demux *d);
/* why track i cannot be played, in German (e.g. "H.264 wird noch nicht unterstützt") */
void dmx_reason(const mp_demux *d, int i, char *buf, int len);

/* the formats: open fills tracks, format, duration, title, tags, can_seek and sets ops / priv; 0 or -1 (dmx_fail) */
int dmx_mkv_open(mp_demux *d);
int dmx_mp4_open(mp_demux *d);
int dmx_ivf_open(mp_demux *d);
int dmx_annexb_open(mp_demux *d);
int dmx_ogg_open(mp_demux *d);
int dmx_wav_open(mp_demux *d);
int dmx_adts_open(mp_demux *d, int64_t start);    /* start: the first frame (behind ID3v2 tags) */
int dmx_mp3_open(mp_demux *d, int64_t start);     /* start: behind the ID3v2 tags (the first frame within 64 KB) */
int dmx_flac_open(mp_demux *d, int64_t start);    /* start: "fLaC" (behind ID3v2 tags a tagger put in front) */
/* 1 when the bytes at the start of a file look like an HEVC Annex B stream */
int dmx_annexb_detect(const uint8_t *p, int len);
/* 1 when p starts with an Ogg page header (capture pattern, version 0, the first page of a stream) */
int dmx_ogg_detect(const uint8_t *p, int len);
/* 1 when p starts a RIFF / RF64 / BW64 file of form WAVE */
int dmx_wav_detect(const uint8_t *p, int len);
/* 1 when p starts with an ADTS frame header whose frame is followed by a second header of the same stream (both
   within len bytes), 0 otherwise */
int dmx_adts_detect(const uint8_t *p, int len);
/* MPEG audio at p (the start of a file or what follows its ID3v2 tags; whole: the file ends at len): 2 when three
   headers of one stream follow each other from p on (or frames up to the end), 1 when only p starts with a frame
   header, 0 otherwise */
int dmx_mp3_detect(const uint8_t *p, int len, int whole);
/* the first offset in p (len bytes) from which four frames of one MPEG audio stream follow each other; -1 */
int dmx_mp3_find(const uint8_t *p, int len);
/* the bytes an ADTS or MP3 seek scans forward before it jumps by the average frame size or the MP3 file's TOC (32 MB;
   the tests lower it to reach the jump with small files) */
extern int64_t dmx_adts_scan_max;

#endif
