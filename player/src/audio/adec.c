/* adec.c - TEE Media Player PS3: the sound decoders (mp_audio.h).
     Opus, mono / stereo (channel mapping family 0): TEE's Opus building block (third_party/tee_opus) over libopus
       1.5.2 - pre-skip, the run-in after a seek and libopus's soft clipping are the block's; a mono stream stays mono
       (the block's stereo output carries it on both channels: one is taken).
     Opus, mapping family 1 (1 - 8 channels in Vorbis order): libopus's multistream decoder, the same soft clipping
       per channel, then down-mixed to stereo.
     AAC (LC, HE-AAC v1 / v2, Main, LTP; faad2 2.11.2): from the AudioSpecificConfig (MP4 esds, Matroska
       CodecPrivate) or from ADTS frames (extradata NULL and the packets begin with an ADTS header; without one an
       AudioSpecificConfig is made from the rate and channels given to mp_adec_open). faad2 hands out float; more
       than two channels are down-mixed by their positions (faad2's channel_position); a mono stream without
       parametric stereo stays mono.
     PCM (V0.0.2: WAV, Matroska A_PCM): mp_audio.h's extradata - bits per sample, 1 if float, 1 if big-endian - and,
       when the demuxer has one, the WAVE channel mask in 4 more bytes (little-endian). Unsigned 8, signed 16 / 24 /
       32 bit, float 32 / 64 bit; to float the way ffmpeg converts (libswresample's: u8 (x - 128) / 128, s16 x / 2^15,
       s24 as s32 (x << 8) / 2^31, s32 (float)x / 2^31, f64 (float)x): bit-exact to `ffmpeg -f f32le`. Up to 8
       channels; more than two down-mixed by the speakers' positions (the channel mask, else the usual WAVE order
       for the count). A float sample is never loaded straight from the packet (the PPU's alignment interrupt on a
       floating-point load from an address that is not word-aligned: see pcm_f32 / pcm_f64).
     MP3 (V0.0.2 wave 2: raw .mp3, Matroska A_MPEG/L3, MP4): minimp3 - MPEG-1 / 2 / 2.5, layers I - III, CBR, VBR
       and free format; a packet may hold several frames (each is cut at its header's length - a free-format frame
       at the next header of the stream - and decoded alone, so that minimp3 never searches for a sync and keeps its
       bit reservoir and overlap across packets). A frame whose bit reservoir reaches back before what was decoded
       (the first frames after a seek) gives no sound: at the packet's start it counts as skipped, after sound in the
       packet as silence. The rate is the track's; frames of another rate are dropped; mono stays mono, a frame of
       other channels than the track's is mixed (stereo -> mono: the mean) or doubled (mono -> stereo).
     FLAC (raw .flac, Matroska A_FLAC; extradata: the 34-byte STREAMINFO, or "fLaC" with the metadata blocks):
       dr_flac, a packet a frame (FLAC frames are independent): each packet is decoded by a dr_flac opened on a
       stream of 42 bytes made here - "fLaC" and a STREAMINFO with the frame's block size, rate, channels and bits -
       followed by the packet, its memory from this decoder's arena (no allocation per packet). The frame header's
       CRC-8 and the frame's CRC-16 are checked (a frame that fails is not played); integers to float exactly as
       ffmpeg converts them (x / 2^(bits - 1): bit-exact). Up to 8 channels in FLAC's order, more than two
       down-mixed.
     Vorbis (Ogg, Matroska A_VORBIS; extradata: the three headers in Xiph lacing): stb_vorbis's pushdata decoder
       fed Ogg pages made here (stb_vorbis reads Ogg pages only): the identification header, the comment header
       (an empty one: the tags are the demuxer's) and the setup header at open, then one page a packet. stb_vorbis
       hands out a packet's samples from its left window's start to its right window's, libvorbis (and ffmpeg, and
       the demuxers' packet durations) from the previous block's centre to this block's: a long block before a
       short one gives (long - short) / 4 samples early, kept back here and handed out with the next packet, so
       that every packet gives what its duration says (the first packet after the open or a reset gives none, as
       the specification wants; the one after it starts that many samples late: mp_adec_skipped). The mode of each
       packet (its block size, the next block's) from the setup header's modes, read from its end as ffmpeg's
       Vorbis parser does; stb_vorbis's memory one block from the open (its alloc_buffer: no alloca while decoding,
       which a broken stream could make huge on the sound thread's stack). Up to 8 channels in Vorbis order.
   Every floating-point load and store here is at an address the PPU listing proves word-aligned (build_check.sh
   runs player/tests/demux/ppu_floats.mjs over this whole file): the stack, or a float array whose pointer went
   through word_aligned. minimp3, dr_flac and stb_vorbis write their samples into this decoder's buffers (or the
   caller's, word-aligned) and read nothing of a file as float.
   Down-mix: ITU-R BS.775 gains (mp_downmix_gains), normalised so that the sum cannot exceed the loudest input.
   The decoders allocate in mp_adec_open only (faad2 decodes into this decoder's buffer: NeAACDecDecode2; dr_flac and
   stb_vorbis take their memory from blocks allocated there). */
#include <stdlib.h>
#include <string.h>
#include <opus.h>
#include <opus_multistream.h>
#include <neaacdec.h>
#include "tp_config.h"
#include "minimp3.h"
#include "dr_flac.h"
#define STB_VORBIS_HEADER_ONLY
#include "stb_vorbis.c"
#include "tee_opus.h"
#include "audio_int.h"
#include "../core/mp_plat.h"

#define AAC_MAX_FRAME 2048               /* frames a packet gives at most (1024 x 2 with SBR) */
#define MAX_REPORTS   5                  /* broken packets logged per decoder */
#define MP3_FRAME_MAX 2304               /* bytes of the largest frame minimp3 takes (its maindata buffer) */
#define VB_PAGE_MAX   (192 << 10)        /* the largest Vorbis packet taken (bytes; libvorbis' are a few KB) */
#define VB_MEM_MIN    (256 << 10)        /* stb_vorbis's first memory block, doubled up to VB_MEM_MAX while the */
#define VB_MEM_MAX    (32 << 20)         /*   setup header needs more */

/* a float array's pointer with its two low bits cleared, so that the PPU listing shows the accesses through it
   word-aligned (the PPU stops a thread on a floating-point load or store at an address that is not a multiple of 4;
   ppu_floats.mjs flags every access whose address it cannot prove one). Every pointer given here is malloc's, a
   member array of the decoder, mp_downmix_gains' caller's float arrays (aligned as C requires) or mp_adec_decode's
   output, which it refuses when it is not word-aligned: the mask changes nothing at run time. The empty asm keeps
   GCC from dropping it. */
static inline void *word_aligned(const void *p)
{
	uintptr_t u = (uintptr_t)p;

	__asm__("" : "+r"(u));
	return (void *)(u & ~(uintptr_t)3);
}

struct mp_adec {
	int codec;
	int rate, channels;                  /* what it hands out */
	int skipped;                         /* mp_adec_skipped */
	float *buf;                          /* decode scratch */
	size_t buf_floats;
	int reports;
	/* Opus */
	topus *top;                          /* family 0 */
	OpusMSDecoder *ms;                   /* family 1 */
	int ms_ch, ms_drop;
	float ms_clip[8];
	/* down-mix (Opus family 1 with more than two channels; AAC with more than two) */
	float gl[64], gr[64];
	unsigned char pos[64];
	int pos_n;
	/* AAC */
	NeAACDecHandle aac;
	int aac_adts;                        /* 1: the packets are ADTS frames */
	int aac_undecided;                   /* extradata NULL: the first packet tells ADTS from raw */
	int aac_frame;                       /* frames a packet gives (what faad2's first after open / reset drops) */
	int aac_mono;                        /* the stream is mono (no parametric stereo): one channel out */
	int aac_ch;                          /* channels faad2 hands out */
	int open_rate, open_ch;
	/* PCM */
	int pcm_bits, pcm_float, pcm_be;
	int pcm_ch, pcm_block;               /* the stream's channels, bytes a frame */
	/* MP3 */
	mp3dec_t *mp3;
	/* FLAC */
	int flac_ch, flac_bps;               /* the STREAMINFO's channels and bits a sample (every frame must have them) */
	uint8_t flac_head[42];               /* "fLaC" and a STREAMINFO block (made for each frame) */
	const uint8_t *flac_pkt;             /* the stream dr_flac reads: flac_head, then the packet */
	size_t flac_len, flac_pos;
	void *flac_arena;                    /* dr_flac's one allocation (its drflac and the decoded samples) */
	size_t flac_arena_cap;
	int flac_arena_used;
	/* Vorbis */
	stb_vorbis *vb;
	uint8_t *vb_mem;                     /* stb_vorbis's memory (alloc_buffer) */
	uint8_t *vb_page;                    /* the Ogg page(s) of a packet */
	int vb_page_cap;
	uint8_t vb_dummy[64];                /* a page with a right CRC and 3 bytes after it: ends stb_vorbis's page search */
	int vb_dummy_len;
	uint32_t vb_crc[256];
	uint32_t vb_seq;                     /* the pages' sequence numbers */
	int vb_ch;                           /* the stream's channels */
	int vb_bs[2];                        /* block sizes */
	int vb_modes, vb_mode_bits;
	unsigned char vb_mode_long[64];      /* the modes' block flags */
	int vb_carry_n;                      /* frames kept back from the last packet (d->channels each) */
	int vb_last_d;                       /* what the last packet decoded kept back (or would have) */
	int vb_started;                      /* a packet gave samples since the open / reset */
};

/* ---- down-mix ---------------------------------------------------------------------------------------------------- */

void mp_downmix_gains(int n, const unsigned char *pos, float *gl, float *gr)
{
	const float h = 0.70710678f;
	float sl = 0.0f, sr = 0.0f, k;
	int i;

	gl = word_aligned(gl);
	gr = word_aligned(gr);
	for (i = 0; i < n; i++) {
		float l, r;

		switch (pos[i]) {
		case MP_POS_FL: l = 1.0f; r = 0.0f; break;
		case MP_POS_FR: l = 0.0f; r = 1.0f; break;
		case MP_POS_FC: l = h; r = h; break;
		case MP_POS_SL: case MP_POS_BL: l = h; r = 0.0f; break;
		case MP_POS_SR: case MP_POS_BR: l = 0.0f; r = h; break;
		case MP_POS_BC: l = 0.5f; r = 0.5f; break;
		case MP_POS_LFE: l = 0.0f; r = 0.0f; break;
		default: l = h; r = h; break;
		}
		gl[i] = l;
		gr[i] = r;
		sl += l;
		sr += r;
	}
	k = sl > sr ? sl : sr;
	if (k > 1.0f)
		for (i = 0; i < n; i++) {
			gl[i] /= k;
			gr[i] /= k;
		}
}

/* n frames of `ch` interleaved channels at in -> stereo at out with the gains for d->pos */
static void downmix(const mp_adec *d, const float *in, int ch, int n, float *out)
{
	const float *gl = word_aligned(d->gl), *gr = word_aligned(d->gr);
	int i, c;

	in = word_aligned(in);
	out = word_aligned(out);
	for (i = 0; i < n; i++) {
		const float *x = in + (size_t)i * ch;
		float l = 0.0f, r = 0.0f;

		for (c = 0; c < ch; c++) {
			l += x[c] * gl[c];
			r += x[c] * gr[c];
		}
		out[2 * i] = l;
		out[2 * i + 1] = r;
	}
}

static void set_positions(mp_adec *d, int n, const unsigned char *pos)
{
	if (n == d->pos_n && !memcmp(pos, d->pos, (size_t)n))
		return;
	memcpy(d->pos, pos, (size_t)n);
	d->pos_n = n;
	mp_downmix_gains(n, d->pos, d->gl, d->gr);
}

static const char *codec_name(int codec)
{
	return codec == MP_ACODEC_OPUS ? "Opus" : codec == MP_ACODEC_AAC ? "AAC" : codec == MP_ACODEC_PCM ? "PCM" :
	       codec == MP_ACODEC_MP3 ? "MP3" : codec == MP_ACODEC_FLAC ? "FLAC" : "Vorbis";
}

static int report(mp_adec *d, const char *what, int code)
{
	if (d->reports < MAX_REPORTS) {
		d->reports++;
		mp_log("audio: %s packet not decoded: %s (%d)%s", codec_name(d->codec), what, code,
		       d->reports == MAX_REPORTS ? " - further ones not logged" : "");
	}
	return -1;
}

/* ---- Opus ------------------------------------------------------------------------------------------------------- */

/* the speakers of mapping family 1 (Vorbis order) for 1 - 8 channels */
static const unsigned char vorbis_pos[8][8] = {
	{ MP_POS_FC },
	{ MP_POS_FL, MP_POS_FR },
	{ MP_POS_FL, MP_POS_FC, MP_POS_FR },
	{ MP_POS_FL, MP_POS_FR, MP_POS_BL, MP_POS_BR },
	{ MP_POS_FL, MP_POS_FC, MP_POS_FR, MP_POS_BL, MP_POS_BR },
	{ MP_POS_FL, MP_POS_FC, MP_POS_FR, MP_POS_BL, MP_POS_BR, MP_POS_LFE },
	{ MP_POS_FL, MP_POS_FC, MP_POS_FR, MP_POS_SL, MP_POS_SR, MP_POS_BC, MP_POS_LFE },
	{ MP_POS_FL, MP_POS_FC, MP_POS_FR, MP_POS_SL, MP_POS_SR, MP_POS_BL, MP_POS_BR, MP_POS_LFE },
};

static int adec_opus_open(mp_adec *d, const uint8_t *h, int len, int channels)
{
	uint8_t head[19];
	char err[160];
	int ch, family;

	if (!h || len < 19 || memcmp(h, "OpusHead", 8)) {
		/* no OpusHead (a container that lost it): a plain mono / stereo stream without pre-skip */
		if (channels < 1 || channels > 2) {
			mp_log("audio: Opus without OpusHead and %d channels: not decoded", channels);
			return -1;
		}
		memset(head, 0, sizeof(head));
		memcpy(head, "OpusHead", 8);
		head[8] = 1;
		head[9] = (uint8_t)channels;
		head[12] = 0x80;                 /* 48000, little-endian */
		head[13] = 0xBB;
		h = head;
		len = 19;
		mp_log("audio: Opus without OpusHead: taken as %d channel(s), no pre-skip", channels);
	}
	ch = h[9];
	family = h[18];
	d->rate = TOPUS_RATE;
	if (family == 0) {
		d->top = topus_open(h, (size_t)len, err, sizeof(err));
		if (!d->top) {
			mp_log("audio: Opus: %s", err);
			return -1;
		}
		d->channels = topus_channels(d->top);
		d->buf_floats = (size_t)TOPUS_MAX_FRAMES * 2;
	} else if (family == 1) {
		const int streams = len >= 21 ? h[19] : 0, coupled = len >= 21 ? h[20] : 0;
		const int preskip = h[10] | h[11] << 8, gain = (int16_t)(h[16] | h[17] << 8);
		int e = 0, i;

		if ((h[8] & 0xF0) || ch < 1 || ch > 8 || len < 21 + ch || streams < 1 || coupled > streams ||
		    streams + coupled > 255) {
			mp_log("audio: Opus: an OpusHead of mapping family 1 with %d channels that is not valid", ch);
			return -1;
		}
		for (i = 0; i < ch; i++)
			if (h[21 + i] != 255 && h[21 + i] >= streams + coupled) {
				mp_log("audio: Opus: channel %d maps to stream %d of %d", i, h[21 + i], streams + coupled);
				return -1;
			}
		d->ms = opus_multistream_decoder_create(TOPUS_RATE, ch, streams, coupled, h + 21, &e);
		if (!d->ms || e != OPUS_OK) {
			mp_log("audio: Opus: libopus made no multistream decoder (%d)", e);
			return -1;
		}
		if (gain)
			opus_multistream_decoder_ctl(d->ms, OPUS_SET_GAIN(gain));
		d->ms_ch = ch;
		d->ms_drop = preskip;
		d->channels = ch <= 2 ? ch : 2;
		set_positions(d, ch, vorbis_pos[ch - 1]);
		d->buf_floats = (size_t)TOPUS_MAX_FRAMES * (ch > 2 ? ch : 2);
	} else {
		mp_log("audio: Opus with channel mapping family %d (%d channels): not decoded", family, ch);
		return -1;
	}
	return 0;
}

static int adec_opus_decode(mp_adec *d, const uint8_t *pkt, int len, float *out, int max_frames)
{
	const float *buf = word_aligned(d->buf);
	int n, i, skip;

	out = word_aligned(out);
	if (d->top) {
		const int all = topus_packet_frames(pkt, (size_t)len);

		if (all > max_frames)
			return report(d, "output buffer too small", all);
		n = topus_decode(d->top, pkt, (size_t)len, d->buf);
		if (n < 0)
			return report(d, "not Opus", n);
		d->skipped = all > n ? all - n : 0;
		if (d->channels == 2)
			memcpy(out, d->buf, (size_t)n * 2 * sizeof(float));
		else
			for (i = 0; i < n; i++)
				out[i] = buf[2 * i];
		return n;
	}
	n = opus_multistream_decode_float(d->ms, pkt, len, d->buf, TOPUS_MAX_FRAMES, 0);
	if (n < 0)
		return report(d, opus_strerror(n), n);
	/* as libopus does for 16-bit output and TEE's block for mono / stereo: bent back softly beyond full scale */
	opus_pcm_soft_clip(d->buf, n, d->ms_ch, d->ms_clip);
	skip = d->ms_drop < n ? d->ms_drop : n;
	if (n - skip > max_frames)
		return report(d, "output buffer too small", n - skip);
	d->ms_drop -= skip;
	d->skipped = skip;
	n -= skip;
	if (d->ms_ch > 2)
		downmix(d, d->buf + (size_t)skip * d->ms_ch, d->ms_ch, n, out);
	else
		memcpy(out, d->buf + (size_t)skip * d->ms_ch, (size_t)n * d->ms_ch * sizeof(float));
	return n;
}

/* ---- AAC -------------------------------------------------------------------------------------------------------- */

static const int aac_rates[13] = { 96000, 88200, 64000, 48000, 44100, 32000, 24000, 22050, 16000, 12000, 11025,
                                   8000, 7350 };

typedef struct {
	const uint8_t *p;
	int len, bit;
} bits;

static unsigned getb(bits *b, int n)
{
	unsigned v = 0;

	while (n-- > 0) {
		unsigned x = 0;

		if (b->bit < b->len * 8)
			x = (unsigned)(b->p[b->bit >> 3] >> (7 - (b->bit & 7))) & 1u;
		b->bit++;
		v = v << 1 | x;
	}
	return v;
}

typedef struct {
	int aot, rate, chcfg, sbr, ps, frame960;
} asc_info;

static int asc_aot(bits *b)
{
	int aot = (int)getb(b, 5);

	return aot == 31 ? 32 + (int)getb(b, 6) : aot;
}

static int asc_rate(bits *b)
{
	const int i = (int)getb(b, 4);

	return i == 15 ? (int)getb(b, 24) : i < 13 ? aac_rates[i] : 0;
}

/* what the decoder needs to know beyond faad2: the core rate, the channel configuration, SBR / PS, the frame length.
   0 on success (a PCE - configuration 0 - ends the parse early: faad2 knows the channels) */
static int asc_parse(const uint8_t *p, int len, asc_info *a)
{
	bits b = { p, len, 0 };

	memset(a, 0, sizeof(*a));
	if (!p || len < 2)
		return -1;
	a->aot = asc_aot(&b);
	a->rate = asc_rate(&b);
	a->chcfg = (int)getb(&b, 4);
	if (a->aot == 5 || a->aot == 29) {   /* explicit hierarchical signalling */
		a->sbr = 1;
		a->ps = a->aot == 29;
		(void)asc_rate(&b);              /* (the output rate: faad2 reports it) */
		a->aot = asc_aot(&b);
	}
	if (a->rate <= 0)
		return -1;
	switch (a->aot) {
	case 1: case 2: case 3: case 4: case 6: case 7: case 17: case 19: case 20: case 21: case 22: case 23:
		a->frame960 = (int)getb(&b, 1);
		if (getb(&b, 1))                 /* dependsOnCoreCoder */
			(void)getb(&b, 14);
		(void)getb(&b, 1);               /* extensionFlag (its fields concern ER object types only) */
		if (a->chcfg == 0)
			return 0;
		if (a->aot == 17 || a->aot == 19 || a->aot == 20 || a->aot == 23)
			return 0;
		/* backward-compatible signalling of SBR / PS after the core's config */
		if (!a->sbr && b.len * 8 - b.bit >= 16 && getb(&b, 11) == 0x2B7) {
			if (asc_aot(&b) == 5) {
				a->sbr = (int)getb(&b, 1);
				if (a->sbr) {
					(void)asc_rate(&b);
					if (b.len * 8 - b.bit >= 12 && getb(&b, 11) == 0x548)
						a->ps = (int)getb(&b, 1);
				}
			}
		}
		return 0;
	default:
		return -1;
	}
}

/* an ADTS header at p: 0 and the core's AOT, rate and channels, else -1 */
static int adts_parse(const uint8_t *p, int len, asc_info *a)
{
	int sfi;

	if (!p || len < 7 || p[0] != 0xFF || (p[1] & 0xF6) != 0xF0)
		return -1;
	memset(a, 0, sizeof(*a));
	a->aot = ((p[2] >> 6) & 3) + 1;
	sfi = (p[2] >> 2) & 15;
	if (sfi >= 13)
		return -1;
	a->rate = aac_rates[sfi];
	a->chcfg = (p[2] & 1) << 2 | p[3] >> 6;
	return 0;
}

/* an AudioSpecificConfig of AOT 2 for a rate and channel count (when the container has none) */
static int asc_make(uint8_t *out, int rate, int channels)
{
	int sfi, cfg, i;

	for (sfi = 0; sfi < 13; sfi++)
		if (aac_rates[sfi] == rate)
			break;
	cfg = channels >= 1 && channels <= 6 ? channels : channels == 8 ? 7 : 2;
	if (sfi < 13) {
		out[0] = (uint8_t)(2 << 3 | sfi >> 1);
		out[1] = (uint8_t)((sfi & 1) << 7 | cfg << 3);
		return 2;
	}
	/* an escaped rate: AOT 2 (5 bits), 15 (4), the rate (24), the configuration (4), GASpecificConfig 0 (3) */
	{
		uint64_t v = (uint64_t)2 << 35 | (uint64_t)15 << 31 | (uint64_t)(rate & 0xFFFFFF) << 7 | (uint64_t)cfg << 3;

		for (i = 0; i < 5; i++)
			out[i] = (uint8_t)(v >> (32 - 8 * i));
		return 5;
	}
}

static int aac_init_info(mp_adec *d, const asc_info *a, unsigned long rate, unsigned char ch)
{
	const int base = a->frame960 ? 960 : 1024;

	d->rate = (int)rate;
	d->aac_frame = (int)rate >= 2 * a->rate - 1 ? 2 * base : base;   /* SBR (or faad2's up-sampling) doubles it */
	d->aac_ch = ch;
	/* faad2 hands out two channels for a mono stream (for parametric stereo): mono stays mono unless PS is signalled */
	d->aac_mono = a->chcfg == 1 && !a->ps;
	d->channels = d->aac_mono ? 1 : 2;
	if (d->aac_frame > AAC_MAX_FRAME || rate < 8000 || rate > 96000) {
		mp_log("audio: AAC at %lu Hz (%d frames a packet): not decoded", rate, d->aac_frame);
		return -1;
	}
	return 0;
}

static int adec_aac_open(mp_adec *d, const uint8_t *asc, int len, int rate, int channels)
{
	NeAACDecConfigurationPtr cfg;
	unsigned long r = 0;
	unsigned char ch = 0;
	uint8_t made[8];
	asc_info a;

	d->aac = NeAACDecOpen();
	if (!d->aac) {
		mp_log("audio: faad2 made no decoder");
		return -1;
	}
	cfg = NeAACDecGetCurrentConfiguration(d->aac);
	cfg->outputFormat = FAAD_FMT_FLOAT;
	cfg->downMatrix = 0;                 /* (the down-mix is ours, by the speakers' positions) */
	cfg->defObjectType = LC;
	cfg->defSampleRate = rate > 0 ? (unsigned long)rate : 44100;
	cfg->dontUpSampleImplicitSBR = 0;
	NeAACDecSetConfiguration(d->aac, cfg);
	d->open_rate = rate;
	d->open_ch = channels;
	if (asc && len >= 7 && adts_parse(asc, len, &a) == 0) {
		/* an ADTS header given as extradata: the packets are ADTS frames */
		if ((long)NeAACDecInit(d->aac, (unsigned char *)asc, (unsigned long)len, &r, &ch) < 0) {
			mp_log("audio: AAC: faad2 refused the ADTS header");
			return -1;
		}
		d->aac_adts = 1;
	} else if (asc && len >= 2) {
		if (asc_parse(asc, len, &a) != 0) {
			mp_log("audio: AAC: an AudioSpecificConfig of object type %d is not decoded", a.aot);
			return -1;
		}
		if ((signed char)NeAACDecInit2(d->aac, (unsigned char *)asc, (unsigned long)len, &r, &ch) < 0) {
			mp_log("audio: AAC: faad2 refused the AudioSpecificConfig (object type %d)", a.aot);
			return -1;
		}
	} else {
		/* none: raw packets with a made-up configuration - unless the first packet is ADTS */
		const int n = asc_make(made, rate, channels);

		if (rate < 7350 || rate > 96000 || asc_parse(made, n, &a) != 0 ||
		    (signed char)NeAACDecInit2(d->aac, made, (unsigned long)n, &r, &ch) < 0) {
			mp_log("audio: AAC without AudioSpecificConfig at %d Hz, %d channels: not decoded", rate, channels);
			return -1;
		}
		d->aac_undecided = 1;
	}
	if (aac_init_info(d, &a, r, ch) != 0)
		return -1;
	d->buf_floats = (size_t)AAC_MAX_FRAME * (ch > 8 ? ch : 8);
	return 0;
}

/* faad2's output of one frame (n frames of fch channels at d->buf) -> out */
static int aac_out(mp_adec *d, const NeAACDecFrameInfo *fi, int n, float *out)
{
	const float *buf = word_aligned(d->buf);
	const int fch = fi->channels;
	int i;

	out = word_aligned(out);
	if (d->channels == 1) {
		if (fch == 1)
			memcpy(out, buf, (size_t)n * sizeof(float));
		else if (!fi->ps)                /* faad2's mono on both channels */
			for (i = 0; i < n; i++)
				out[i] = buf[(size_t)i * fch];
		else                             /* parametric stereo found in a stream announced as mono: averaged */
			for (i = 0; i < n; i++)
				out[i] = 0.5f * (buf[(size_t)i * fch] + buf[(size_t)i * fch + 1]);
	} else if (fch == 2) {
		memcpy(out, buf, (size_t)n * 2 * sizeof(float));
	} else if (fch == 1) {
		for (i = 0; i < n; i++)
			out[2 * i] = out[2 * i + 1] = buf[i];
	} else {
		set_positions(d, fch, fi->channel_position);
		downmix(d, d->buf, fch, n, out);
	}
	return n;
}

static int adec_aac_decode(mp_adec *d, const uint8_t *pkt, int len, float *out, int max_frames)
{
	int got = 0, used = 0;

	if (d->aac_undecided) {
		asc_info a;

		d->aac_undecided = 0;
		if (adts_parse(pkt, len, &a) == 0) {
			/* ADTS after all: faad2 again, from this frame's header */
			const size_t cap = d->buf_floats;

			NeAACDecClose(d->aac);
			d->aac = NULL;
			if (adec_aac_open(d, pkt, len, d->open_rate, d->open_ch) != 0 || !d->aac_adts)
				return report(d, "ADTS header refused", 0);
			if (d->buf_floats > cap) {
				float *nb = realloc(d->buf, d->buf_floats * sizeof(float));

				if (!nb)
					return report(d, "no memory", 0);
				d->buf = nb;
			} else
				d->buf_floats = cap;
		}
	}
	d->skipped = 0;
	while (used < len) {
		NeAACDecFrameInfo fi;
		void *dst = d->buf;
		int n;

		memset(&fi, 0, sizeof(fi));
		NeAACDecDecode2(d->aac, &fi, (unsigned char *)pkt + used, (unsigned long)(len - used), &dst,
		                (unsigned long)(d->buf_floats * sizeof(float)));
		if (fi.error)
			return report(d, NeAACDecGetErrorMessage(fi.error), fi.error);
		if (fi.bytesconsumed == 0)
			break;
		used += (int)fi.bytesconsumed;
		if (fi.samples == 0) {           /* faad2's first frame after open / reset: the decoder's delay */
			d->skipped += d->aac_frame;
			if (!d->aac_adts)
				break;
			continue;
		}
		if (fi.channels == 0 || fi.samples % fi.channels)
			return report(d, "odd sample count", (int)fi.samples);
		n = (int)(fi.samples / fi.channels);
		if ((int)fi.samplerate != d->rate && d->reports < MAX_REPORTS) {
			d->reports++;
			mp_log("audio: AAC: a frame at %lu Hz in a stream opened at %d Hz", fi.samplerate, d->rate);
		}
		if (got + n > max_frames)
			return report(d, "output buffer too small", got + n);
		aac_out(d, &fi, n, out + (size_t)got * d->channels);
		got += n;
		if (!d->aac_adts)
			break;                       /* raw: one access unit a packet */
	}
	return got;
}

/* ---- PCM -------------------------------------------------------------------------------------------------------- */

/* the speakers of a WAVE channel mask's bits (FL FR FC LFE BL BR FLC FRC BC SL SR, then the top ones: unknown) */
static unsigned char mask_pos(int bit)
{
	static const unsigned char p[11] = { MP_POS_FL, MP_POS_FR, MP_POS_FC, MP_POS_LFE, MP_POS_BL, MP_POS_BR, MP_POS_FL,
	                                     MP_POS_FR, MP_POS_BC, MP_POS_SL, MP_POS_SR };

	return bit < 11 ? p[bit] : MP_POS_UNKNOWN;
}

static int adec_pcm_open(mp_adec *d, const uint8_t *e, int len, int rate, int channels)
{
	/* the usual WAVE order when there is no mask: 3.0, quad, 5.0, 5.1, 6.1, 7.1 */
	static const uint32_t def_mask[9] = { 0, 0x4, 0x3, 0x7, 0x33, 0x37, 0x3F, 0x70F, 0x63F };
	uint32_t mask;
	unsigned char pos[8];
	int n = 0, bit;

	if (!e || len < 3) {
		mp_log("audio: PCM without its format (extradata)");
		return -1;
	}
	d->pcm_bits = e[0];
	d->pcm_float = e[1] != 0;
	d->pcm_be = e[2] != 0;
	if (!(d->pcm_float ? d->pcm_bits == 32 || d->pcm_bits == 64 :
	      d->pcm_bits == 8 || d->pcm_bits == 16 || d->pcm_bits == 24 || d->pcm_bits == 32) ||
	    channels < 1 || channels > 8 || rate < 1 || rate > 1000000) {
		mp_log("audio: PCM of %d bit%s, %d channels, %d Hz: not decoded", d->pcm_bits, d->pcm_float ? " float" : "",
		       channels, rate);
		return -1;
	}
	d->rate = rate;
	d->pcm_ch = channels;
	d->pcm_block = channels * (d->pcm_bits / 8);
	d->channels = channels <= 2 ? channels : 2;
	d->buf_floats = (size_t)MP_ADEC_MAX_FRAMES * (size_t)channels;
	if (channels > 2) {
		mask = len >= 7 ? (uint32_t)e[3] | (uint32_t)e[4] << 8 | (uint32_t)e[5] << 16 | (uint32_t)e[6] << 24 : 0;
		for (bit = 0, n = 0; bit < 32; bit++)
			n += (mask >> bit) & 1;
		if (n != channels)
			mask = def_mask[channels];      /* (none, or one that does not name every channel) */
		for (bit = 0, n = 0; bit < 32 && n < channels; bit++)
			if ((mask >> bit) & 1)
				pos[n++] = mask_pos(bit);
		set_positions(d, channels, pos);
	}
	return 0;
}

/* a float's / a double's bits from the packet into an aligned local the compiler must keep in memory, then the
   floating-point load from there (never an lfs / lfd off the packet: the PPU stops on an unaligned one) */
static float pcm_f32(uint32_t u)
{
	union {
		uint32_t u;
		float f;
	} x;

	x.u = u;
	__asm__ volatile("" : "+m"(x));
	return x.f;
}

static float pcm_f64(uint64_t u)
{
	union {
		uint64_t u;
		double d;
	} x;

	x.u = u;
	__asm__ volatile("" : "+m"(x));
	return (float)x.d;
}

/* out[i] = v through an address that the listing shows word-aligned whatever induction variable GCC picks (for 4-byte
   samples it computes out + i from the packet's pointer, whose alignment the code does not show) */
static inline void put_f(float *out, int i, float v)
{
	*(float *)word_aligned(out + i) = v;
}

/* n samples at p (the format of d) -> float at out. Kept a function of its own: the only code that turns a file's
   bytes into floats - through pcm_f32 / pcm_f64's aligned locals, never a floating-point load off the packet (whose
   alignment the code cannot show: build_check.sh's listing check would flag it) */
__attribute__((noinline)) static void pcm_convert(const mp_adec *d, const uint8_t *p, int n, float *out)
{
	const int be = d->pcm_be;
	int i;

	switch (d->pcm_float ? -d->pcm_bits : d->pcm_bits) {
	case 8:
		for (i = 0; i < n; i++)
			put_f(out, i, (float)(p[i] - 0x80) * (1.0f / 128.0f));
		break;
	case 16:
		for (i = 0; i < n; i++, p += 2)
			put_f(out, i, (float)(int16_t)(be ? p[0] << 8 | p[1] : p[1] << 8 | p[0]) * (1.0f / 32768.0f));
		break;
	case 24:
		for (i = 0; i < n; i++, p += 3) {
			const uint32_t u = be ? (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 :
			                        (uint32_t)p[2] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[0] << 8;

			put_f(out, i, (float)(int32_t)u * (1.0f / 2147483648.0f));
		}
		break;
	case 32:
		for (i = 0; i < n; i++, p += 4) {
			const uint32_t u = be ? (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3] :
			                        (uint32_t)p[3] << 24 | (uint32_t)p[2] << 16 | (uint32_t)p[1] << 8 | p[0];

			put_f(out, i, (float)(int32_t)u * (1.0f / 2147483648.0f));
		}
		break;
	case -32:
		for (i = 0; i < n; i++, p += 4)
			put_f(out, i, pcm_f32(be ? (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3] :
			                           (uint32_t)p[3] << 24 | (uint32_t)p[2] << 16 | (uint32_t)p[1] << 8 | p[0]));
		break;
	default:                                 /* -64 */
		for (i = 0; i < n; i++, p += 8) {
			uint64_t u = 0;
			int k;

			for (k = 0; k < 8; k++)
				u = u << 8 | p[be ? k : 7 - k];
			put_f(out, i, pcm_f64(u));
		}
		break;
	}
}

static int adec_pcm_decode(mp_adec *d, const uint8_t *pkt, int len, float *out, int max_frames)
{
	const int frames = len / d->pcm_block;      /* (a partial frame at the end is left out) */

	if (frames > max_frames)
		return report(d, "more frames than the output buffer holds", frames);
	if (d->pcm_ch <= 2) {
		pcm_convert(d, pkt, frames * d->pcm_ch, out);
	} else {
		pcm_convert(d, pkt, frames * d->pcm_ch, d->buf);
		downmix(d, d->buf, d->pcm_ch, frames, out);
	}
	return frames;
}

/* ---- MP3 (minimp3) ---------------------------------------------------------------------------------------------- */

/* kbit/s by MPEG-1 / MPEG-2 and 2.5, layer I / II / III, bitrate index (ISO/IEC 11172-3 2.4.2.3, 13818-3 2.4.2.3) */
static const uint16_t mpa_kbps[2][3][15] = {
	{ { 0, 32, 64, 96, 128, 160, 192, 224, 256, 288, 320, 352, 384, 416, 448 },
	  { 0, 32, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 384 },
	  { 0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320 } },
	{ { 0, 32, 48, 56, 64, 80, 96, 112, 128, 144, 160, 176, 192, 224, 256 },
	  { 0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160 },
	  { 0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160 } },
};

typedef struct {
	int layer;                           /* 1 .. 3 */
	int rate, mono, spf;                 /* sample rate, one channel, samples a channel */
	int bytes;                           /* the frame's length with its padding slot (0: free format) */
	int slot;                            /* bytes of its padding slot (0; 1, in layer I 4) */
} mpa_hdr;

/* a frame header at p (4 bytes) that minimp3 takes (its hdr_valid: MPEG-2.5 in layer III only); 0, -1 */
static int mpa_parse(const uint8_t *p, mpa_hdr *h)
{
	static const int hz[3] = { 44100, 48000, 32000 };
	const int ver = (p[1] >> 3) & 3, lay = (p[1] >> 1) & 3, bri = p[2] >> 4, sri = (p[2] >> 2) & 3;
	int lsf, kbps;

	if (p[0] != 0xFF || (p[1] & 0xE0) != 0xE0 || ver == 1 || lay == 0 || bri == 15 || sri == 3 || (ver == 0 && lay != 1))
		return -1;
	h->layer = 4 - lay;
	lsf = ver != 3;
	h->rate = hz[sri] >> (ver == 3 ? 0 : ver == 2 ? 1 : 2);
	h->mono = (p[3] >> 6) == 3;
	h->spf = h->layer == 1 ? 384 : h->layer == 3 && lsf ? 576 : 1152;
	h->slot = (p[2] >> 1) & 1 ? (h->layer == 1 ? 4 : 1) : 0;
	kbps = mpa_kbps[lsf][h->layer - 1][bri];
	h->bytes = !kbps ? 0 : h->layer == 1 ? 12000 * kbps / h->rate * 4 + h->slot :
	           h->spf / 8 * 1000 * kbps / h->rate + h->slot;
	return 0;
}

/* two headers of one stream as minimp3 compares them (hdr_compare: version, layer, rate, free format or not): only
   then does it decode a frame from its state instead of searching it for a sync */
static int mpa_same(const uint8_t *a, const uint8_t *b)
{
	return !((a[1] ^ b[1]) & 0xFE) && !((a[2] ^ b[2]) & 0x0C) && !(a[2] >> 4) == !(b[2] >> 4);
}

/* the length of the free-format frame at p (n bytes there): up to the next header of the stream after which a third
   follows or the bytes end (minimp3's own rule), else all of n */
static int mpa_free_len(const uint8_t *p, int n)
{
	mpa_hdr h, g, g2;
	int k;

	if (mpa_parse(p, &h) < 0)
		return n;
	for (k = 4 + 9; k + 4 <= n && k <= MP3_FRAME_MAX; k++) {
		int next;

		if (p[k] != 0xFF || mpa_parse(p + k, &g) < 0 || !mpa_same(p, p + k))
			continue;
		next = k - h.slot + g.slot;          /* (the next frame: as long, with its own padding slot) */
		if (k + next == n || (k + next + 4 <= n && mpa_parse(p + k + next, &g2) == 0 && mpa_same(p, p + k + next)))
			return k;
	}
	return n;
}

static int adec_mp3_open(mp_adec *d, int rate, int channels)
{
	if (rate < 8000 || rate > 48000) {
		mp_log("audio: MP3 at %d Hz: not decoded", rate);
		return -1;
	}
	d->mp3 = calloc(1, sizeof(*d->mp3));
	if (!d->mp3) {
		mp_log("audio: no memory for an MP3 decoder");
		return -1;
	}
	mp3dec_init(d->mp3);
	d->rate = rate;
	d->channels = channels == 1 ? 1 : 2;
	d->buf_floats = MINIMP3_MAX_SAMPLES_PER_FRAME;
	return 0;
}

/* n frames of minimp3's output of `ch` channels at in -> d->channels at out: stereo to mono their mean, mono to stereo
   on both */
static void mp3_channels(const float *in, int ch, int n, float *out)
{
	int i;

	in = word_aligned(in);
	out = word_aligned(out);
	if (ch == 2)
		for (i = 0; i < n; i++)
			out[i] = 0.5f * (in[2 * i] + in[2 * i + 1]);
	else
		for (i = 0; i < n; i++)
			out[2 * i] = out[2 * i + 1] = in[i];
}

static int adec_mp3_decode(mp_adec *d, const uint8_t *pkt, int len, float *out, int max_frames)
{
	mp3dec_t *dec = d->mp3;
	int pos = 0, got = 0, frames = 0;

	out = word_aligned(out);
	while (len - pos >= 4) {
		const uint8_t *f = pkt + pos;
		mpa_hdr h;
		mp3dec_frame_info_t fi;
		float *dst;
		int fl, n;

		if (mpa_parse(f, &h) < 0) {
			if (!frames)
				return report(d, "no frame header", f[0] << 8 | f[1]);
			break;                       /* (bytes after the frames: not sound) */
		}
		fl = h.bytes ? h.bytes : mpa_free_len(f, len - pos);
		frames++;
		if (fl > len - pos) {
			report(d, "frame cut off", fl);
			break;
		}
		if (fl > MP3_FRAME_MAX || (!h.bytes && fl < 4 + 9 + h.slot)) {
			report(d, "free-format frame of an impossible size", fl);
			pos += fl;
			continue;
		}
		if (h.rate != d->rate) {
			report(d, "a frame of another sample rate than the track's", h.rate);
			pos += fl;
			continue;
		}
		if (got + h.spf > max_frames) {
			report(d, "more frames than the output buffer holds", got + h.spf);
			break;
		}
		/* minimp3 takes a frame on from its state (bit reservoir, overlap, synthesis) only when its last header
		   matches; otherwise it would clear itself and search the frame for a sync - done here instead */
		if (dec->header[0] != 0xFF || !mpa_same(dec->header, f)) {
			memset(dec, 0, sizeof(*dec));
			memcpy(dec->header, f, 4);
		}
		if (!h.bytes)
			dec->free_format_bytes = fl - h.slot;
		dst = (h.mono ? 1 : 2) == d->channels ? out + (size_t)got * (size_t)d->channels : d->buf;
		n = mp3dec_decode_frame(dec, f, fl, dst, &fi);
		pos += fl;
		if (n != h.spf || fi.frame_bytes != fl) {
			/* no sound: its bit reservoir reaches back before what was decoded (a seek's first frames) - skipped at
			   the packet's start, silence after sound */
			if (!got) {
				d->skipped += h.spf;
			} else {
				memset(out + (size_t)got * (size_t)d->channels, 0, (size_t)h.spf * (size_t)d->channels * sizeof(float));
				got += h.spf;
			}
			continue;
		}
		if (dst == d->buf)
			mp3_channels(d->buf, h.mono ? 1 : 2, n, out + (size_t)got * (size_t)d->channels);
		got += n;
	}
	if (!got && !d->skipped)
		return -1;                           /* (nothing decodable: reported above) */
	return got;
}

/* ---- FLAC (dr_flac) --------------------------------------------------------------------------------------------- */

#define FLAC_VEC 64                      /* dr_flac's DRFLAC_MAX_SIMD_VECTOR_SIZE: its sample arrays' granule */

/* the speakers of FLAC's channel orders for 1 - 8 channels (RFC 9639 9.1.3: the WAVE order) */
static const unsigned char flac_pos[8][8] = {
	{ MP_POS_FC },
	{ MP_POS_FL, MP_POS_FR },
	{ MP_POS_FL, MP_POS_FR, MP_POS_FC },
	{ MP_POS_FL, MP_POS_FR, MP_POS_BL, MP_POS_BR },
	{ MP_POS_FL, MP_POS_FR, MP_POS_FC, MP_POS_BL, MP_POS_BR },
	{ MP_POS_FL, MP_POS_FR, MP_POS_FC, MP_POS_LFE, MP_POS_BL, MP_POS_BR },
	{ MP_POS_FL, MP_POS_FR, MP_POS_FC, MP_POS_LFE, MP_POS_BC, MP_POS_SL, MP_POS_SR },
	{ MP_POS_FL, MP_POS_FR, MP_POS_FC, MP_POS_LFE, MP_POS_BL, MP_POS_BR, MP_POS_SL, MP_POS_SR },
};

typedef struct {
	int block, rate, ch, bps;
} flac_frame;

/* the frame header a packet starts with (RFC 9639 9.1): sync, block size, rate (0: the STREAMINFO's), channels, bits
   (0: the STREAMINFO's), the coded number, its CRC-8 (polynomial 0x07). 0, -1 */
static int flac_header(const uint8_t *p, int n, int si_rate, int si_bps, flac_frame *f)
{
	static const int rates[12] = { 0, 88200, 176400, 192000, 8000, 16000, 22050, 24000, 32000, 44100, 48000, 96000 };
	static const int bits[8] = { 0, 8, 12, 0, 16, 20, 24, 32 };
	const int bsc = n >= 4 ? p[2] >> 4 : 0, src = n >= 4 ? p[2] & 15 : 15, ca = n >= 4 ? p[3] >> 4 : 15;
	const int ssc = n >= 4 ? (p[3] >> 1) & 7 : 3;
	int k, extra, i;
	unsigned crc = 0;

	if (n < 6 || p[0] != 0xFF || (p[1] & 0xFE) != 0xF8 || bsc == 0 || src == 15 || ca > 10 || ssc == 3 || (p[3] & 1))
		return -1;
	/* the coded frame / sample number: 1 - 7 bytes, UTF-8's form (its leading ones: the bytes; 0xFE, 7 bytes, only for
	   a sample number - a variable block size) */
	for (extra = 0; extra < 8 && (p[4] << extra) & 0x80; extra++)
		;
	if (extra == 1 || extra == 8 || (extra == 7 && !(p[1] & 1)))
		return -1;
	extra = extra ? extra - 1 : 0;
	k = 5 + extra;
	if (k + 3 > n)
		return -1;
	for (i = 5; i < k; i++)
		if ((p[i] & 0xC0) != 0x80)
			return -1;
	f->block = bsc == 1 ? 192 : bsc <= 5 ? 576 << (bsc - 2) : bsc == 6 ? p[k] + 1 : bsc == 7 ? (p[k] << 8 | p[k + 1]) + 1 :
	           256 << (bsc - 8);
	k += bsc == 6 ? 1 : bsc == 7 ? 2 : 0;
	if (k + 3 > n)
		return -1;
	f->rate = src == 0 ? si_rate : src < 12 ? rates[src] : src == 12 ? p[k] * 1000 : src == 13 ? p[k] << 8 | p[k + 1] :
	          (p[k] << 8 | p[k + 1]) * 10;
	k += src == 12 ? 1 : src >= 13 ? 2 : 0;
	if (k + 1 > n)
		return -1;
	f->ch = ca < 8 ? ca + 1 : 2;
	f->bps = ssc ? bits[ssc] : si_bps;
	for (i = 0; i < k; i++) {
		int b;

		crc ^= p[i];
		for (b = 0; b < 8; b++)
			crc = crc & 0x80 ? (crc << 1 ^ 0x07) & 0xFF : crc << 1 & 0xFF;
	}
	return crc == p[k] && f->rate > 0 ? 0 : -1;
}

/* dr_flac's stream: d->flac_head (42 bytes), then the packet */
static size_t flac_read(void *u, void *dst, size_t n)
{
	mp_adec *d = u;
	const size_t total = sizeof(d->flac_head) + d->flac_len;
	size_t got = 0;

	while (n > 0 && d->flac_pos < total) {
		const int head = d->flac_pos < sizeof(d->flac_head);
		const uint8_t *src = head ? d->flac_head + d->flac_pos : d->flac_pkt + (d->flac_pos - sizeof(d->flac_head));
		size_t k = head ? sizeof(d->flac_head) - d->flac_pos : total - d->flac_pos;

		if (k > n)
			k = n;
		memcpy((uint8_t *)dst + got, src, k);
		got += k;
		n -= k;
		d->flac_pos += k;
	}
	return got;
}

static drflac_bool32 flac_seek(void *u, int offset, drflac_seek_origin origin)
{
	mp_adec *d = u;
	const int64_t total = (int64_t)(sizeof(d->flac_head) + d->flac_len);
	int64_t to = origin == DRFLAC_SEEK_SET ? 0 : origin == DRFLAC_SEEK_CUR ? (int64_t)d->flac_pos : total;

	to += offset;
	if (to < 0 || to > total)
		return DRFLAC_FALSE;
	d->flac_pos = (size_t)to;
	return DRFLAC_TRUE;
}

static drflac_bool32 flac_tell(void *u, drflac_int64 *at)
{
	*at = (drflac_int64)((mp_adec *)u)->flac_pos;
	return DRFLAC_TRUE;
}

/* dr_flac's allocations: the arena (one at a time; a frame's needs were checked against its size) */
static void *flac_malloc(size_t n, void *u)
{
	mp_adec *d = u;

	if (d->flac_arena_used || n > d->flac_arena_cap)
		return NULL;
	d->flac_arena_used = 1;
	return d->flac_arena;
}

static void *flac_realloc(void *p, size_t n, void *u)
{
	mp_adec *d = u;

	if (!p)
		return flac_malloc(n, u);
	return p == d->flac_arena && n <= d->flac_arena_cap ? p : NULL;
}

static void flac_free(void *p, void *u)
{
	mp_adec *d = u;

	if (p && p == d->flac_arena)
		d->flac_arena_used = 0;
}

/* what dr_flac allocates for a frame of `block` samples (drflac_open's arithmetic: its drflac, per channel the
   samples in whole vectors - 64-bit samples for 32-bit streams -, a vector for the alignment) */
static size_t flac_need(int block, int ch, int bps)
{
	const size_t per = FLAC_VEC / (bps == 32 ? 8 : 4);

	return sizeof(drflac) + ((size_t)block + per - 1) / per * FLAC_VEC * (size_t)ch + FLAC_VEC;
}

static int adec_flac_open(mp_adec *d, const uint8_t *e, int len)
{
	const uint8_t *si = NULL;

	/* the STREAMINFO: "fLaC" and the metadata blocks (Matroska's A_FLAC), a block (its header and STREAMINFO), or
	   the 34 bytes alone (Ogg FLAC, MP4's dfLa as the demuxers give it) */
	if (e && len >= 42 && !memcmp(e, "fLaC", 4) && (e[4] & 0x7F) == 0 && (e[5] << 16 | e[6] << 8 | e[7]) >= 34)
		si = e + 8;
	else if (e && len == 38 && (e[0] & 0x7F) == 0 && (e[1] << 16 | e[2] << 8 | e[3]) == 34)
		si = e + 4;
	else if (e && len >= 34)
		si = e;
	if (!si) {
		mp_log("audio: FLAC without its STREAMINFO (extradata)");
		return -1;
	}
	d->rate = si[10] << 12 | si[11] << 4 | si[12] >> 4;
	d->flac_ch = ((si[12] >> 1) & 7) + 1;
	d->flac_bps = ((si[12] & 1) << 4 | si[13] >> 4) + 1;
	if (d->rate < 1 || d->flac_bps < 4) {
		mp_log("audio: FLAC of %d Hz, %d bits: not decoded", d->rate, d->flac_bps);
		return -1;
	}
	d->channels = d->flac_ch == 1 ? 1 : 2;
	if (d->flac_ch > 2)
		set_positions(d, d->flac_ch, flac_pos[d->flac_ch - 1]);
	d->buf_floats = (size_t)MP_ADEC_MAX_FRAMES * (size_t)d->flac_ch;
	d->flac_arena_cap = flac_need(MP_ADEC_MAX_FRAMES, d->flac_ch, d->flac_bps);
	d->flac_arena = malloc(d->flac_arena_cap);
	if (!d->flac_arena) {
		mp_log("audio: no memory for a FLAC decoder");
		return -1;
	}
	return 0;
}

static int adec_flac_decode(mp_adec *d, const uint8_t *pkt, int len, float *out, int max_frames)
{
	drflac_allocation_callbacks cb;
	flac_frame f;
	drflac *fl;
	drflac_uint64 n;
	uint8_t *s = d->flac_head + 8;
	float *dst;

	if (flac_header(pkt, len, d->rate, d->flac_bps, &f) < 0)
		return report(d, "no frame header (or its CRC-8 is wrong)", len);
	if (f.ch != d->flac_ch || f.bps != d->flac_bps || f.rate != d->rate)
		return report(d, "a frame of other channels, bits or rate than the STREAMINFO's", f.ch * 100 + f.bps);
	if (f.block > max_frames || f.block > MP_ADEC_MAX_FRAMES)
		return report(d, "more frames than the output buffer holds", f.block);
	/* "fLaC" and a STREAMINFO (the last metadata block) with this frame's block size as the smallest and the largest:
	   dr_flac's allocation then fits the arena */
	memcpy(d->flac_head, "fLaC\x80\x00\x00\x22", 8);
	memset(s, 0, 34);
	s[0] = s[2] = (uint8_t)(f.block >> 8);
	s[1] = s[3] = (uint8_t)f.block;
	s[10] = (uint8_t)(f.rate >> 12);
	s[11] = (uint8_t)(f.rate >> 4);
	s[12] = (uint8_t)((f.rate & 15) << 4 | (f.ch - 1) << 1 | (f.bps - 1) >> 4);
	s[13] = (uint8_t)(((f.bps - 1) & 15) << 4);         /* (the total: 0, unknown) */
	d->flac_pkt = pkt;
	d->flac_len = (size_t)len;
	d->flac_pos = 0;
	cb.pUserData = d;
	cb.onMalloc = flac_malloc;
	cb.onRealloc = flac_realloc;
	cb.onFree = flac_free;
	fl = drflac_open(flac_read, flac_seek, flac_tell, d, &cb);
	if (!fl)
		return report(d, "dr_flac did not take the frame", 0);
	dst = d->flac_ch == d->channels ? word_aligned(out) : d->buf;
	n = drflac_read_pcm_frames_f32(fl, (drflac_uint64)f.block, dst);
	drflac_close(fl);
	d->flac_arena_used = 0;
	if (n != (drflac_uint64)f.block)
		return report(d, "frame broken (its CRC-16 is wrong, or it ends early)", (int)n);
	if (dst == d->buf)
		downmix(d, d->buf, d->flac_ch, f.block, out);
	return f.block;
}

/* ---- Vorbis (stb_vorbis) ---------------------------------------------------------------------------------------- */

#define VB_SERIAL 0x54454521u            /* the made pages' serial number */

/* the Ogg pages of one packet into dst (cap bytes): 255 lacing values a page at most, the pages after the first
   marked as its continuation; flags: the first page's header type (2: the stream's first). Granule 0 (stb_vorbis
   cuts a stream's end by a granule only on a page marked last: never). Returns the bytes, -1 when they do not fit */
static int vb_pages(mp_adec *d, uint8_t *dst, int cap, const uint8_t *p, int n, int flags)
{
	int at = 0, left = n, first = 1;

	for (;;) {
		const int full = left / 255, ends = full < 255;
		const int segs = ends ? full + 1 : 255, body = ends ? left : 255 * 255;
		uint8_t *h = dst + at;
		uint32_t c = 0;
		int i;

		if (cap - at < 27 + segs + body)
			return -1;
		memset(h, 0, 27);
		memcpy(h, "OggS", 4);
		h[5] = (uint8_t)(first ? flags : 1);
		h[14] = (uint8_t)VB_SERIAL;
		h[15] = (uint8_t)(VB_SERIAL >> 8);
		h[16] = (uint8_t)(VB_SERIAL >> 16);
		h[17] = (uint8_t)(VB_SERIAL >> 24);
		h[18] = (uint8_t)d->vb_seq;
		h[19] = (uint8_t)(d->vb_seq >> 8);
		h[20] = (uint8_t)(d->vb_seq >> 16);
		h[21] = (uint8_t)(d->vb_seq >> 24);
		d->vb_seq++;
		h[26] = (uint8_t)segs;
		for (i = 0; i < segs; i++)
			h[27 + i] = (uint8_t)(i < full ? 255 : left - 255 * full);
		memcpy(h + 27 + segs, p + (n - left), (size_t)body);
		for (i = 0; i < 27 + segs + body; i++)
			c = c << 8 ^ d->vb_crc[(c >> 24) ^ h[i]];
		h[22] = (uint8_t)c;
		h[23] = (uint8_t)(c >> 8);
		h[24] = (uint8_t)(c >> 16);
		h[25] = (uint8_t)(c >> 24);
		at += 27 + segs + body;
		left -= body;
		first = 0;
		if (ends)
			return at;
	}
}

/* stb_vorbis after a flush (a reset, or its own after a broken packet) searches for a page whose CRC is right and
   skips it whole: the made page ends the search, and the next packet decodes (giving no sound: its overlap is
   missing) */
static void vb_resync(mp_adec *d)
{
	float **pcm;
	int ch, n;

	stb_vorbis_flush_pushdata(d->vb);
	(void)stb_vorbis_decode_frame_pushdata(d->vb, d->vb_dummy, d->vb_dummy_len, &ch, &pcm, &n);
	(void)stb_vorbis_get_error(d->vb);
	d->vb_carry_n = 0;
	d->vb_last_d = 0;
	d->vb_started = 0;
}

/* the modes of a setup header (Vorbis I 4.2.4): read from its end as ffmpeg's vorbis_parser.c (and dmx_ogg.c) do -
   behind the last mode the framing bit, each mode 41 bits (its block flag, window and transform type 0, a mapping
   below 64), before the first the count less one in 6 bits. 0, -1 */
static int vb_modes(mp_adec *d, const uint8_t *p, int n)
{
	const int64_t total = (int64_t)n * 8;
	int64_t pos = 0, framing = -1;
	int count = 0, last = 0, i, k;
#define RBIT(j) ((p[n - 1 - (int)((j) >> 3)] >> (7 - (int)((j) & 7))) & 1)

	while (total - pos > 97) {
		const int bit = RBIT(pos);

		pos++;
		if (bit) {
			framing = pos;
			break;
		}
	}
	if (framing < 0)
		return -1;
	while (total - pos >= 97) {
		uint32_t map = 0, tr = 0, win = 0, mc = 0;

		for (k = 0; k < 8; k++)
			map = map << 1 | RBIT(pos + k);
		for (k = 0; k < 16; k++) {
			tr = tr << 1 | RBIT(pos + 8 + k);
			win = win << 1 | RBIT(pos + 24 + k);
		}
		if (map > 63 || tr || win)
			break;
		pos += 41;
		if (++count > 64)
			break;
		for (k = 0; k < 6; k++)
			mc = mc << 1 | RBIT(pos + k);
		if ((int)mc + 1 == count)
			last = count;
	}
	if (last < 1 || last > 64)
		return -1;
	d->vb_modes = last;
	for (d->vb_mode_bits = 0; (1 << d->vb_mode_bits) < last; d->vb_mode_bits++)
		;
	pos = framing;
	for (i = last - 1; i >= 0; i--) {
		pos += 40;
		d->vb_mode_long[i] = (unsigned char)RBIT(pos);
		pos++;
	}
#undef RBIT
	return 0;
}

static int adec_vorbis_open(mp_adec *d, const uint8_t *e, int len)
{
	static const uint8_t comment[16] = { 3, 'v', 'o', 'r', 'b', 'i', 's', 0, 0, 0, 0, 0, 0, 0, 0, 1 };
	const uint8_t *h[3];
	int hl[3], i, k = 1, at, used = 0, err = 0, mem;
	stb_vorbis_alloc al;

	/* the three headers, Xiph-laced */
	if (!e || len < 3 || e[0] != 2) {
		mp_log("audio: Vorbis without its three headers (extradata)");
		return -1;
	}
	for (i = 0; i < 2; i++) {
		hl[i] = 0;
		while (k < len && e[k] == 255 && hl[i] < len)
			hl[i] += e[k++];
		if (k >= len) {
			mp_log("audio: Vorbis: the headers' lacing is broken");
			return -1;
		}
		hl[i] += e[k++];
	}
	hl[2] = len - k - hl[0] - hl[1];
	h[0] = e + k;
	h[1] = h[0] + hl[0];
	h[2] = h[1] + hl[1];
	/* the identification header (Vorbis I 4.2.2) - as stb_vorbis takes it - and the setup header's modes */
	if (hl[0] < 30 || hl[1] < 7 || hl[2] < 7 || memcmp(h[0], "\x01vorbis", 7) || memcmp(h[1], "\x03vorbis", 7) ||
	    memcmp(h[2], "\x05vorbis", 7)) {
		mp_log("audio: Vorbis: the extradata are not its three headers");
		return -1;
	}
	d->vb_ch = h[0][11];
	d->rate = (int)((uint32_t)h[0][12] | (uint32_t)h[0][13] << 8 | (uint32_t)h[0][14] << 16 | (uint32_t)h[0][15] << 24);
	d->vb_bs[0] = 1 << (h[0][28] & 15);
	d->vb_bs[1] = 1 << (h[0][28] >> 4);
	if (h[0][7] | h[0][8] | h[0][9] | h[0][10] || d->vb_ch < 1 || d->vb_ch > 8 || d->rate < 1 || d->rate > 1000000 ||
	    d->vb_bs[0] < 256 || d->vb_bs[1] > 8192 || d->vb_bs[0] > d->vb_bs[1] || !(h[0][29] & 1)) {
		mp_log("audio: Vorbis of %d channels, %d Hz, blocks %d / %d: not decoded", d->vb_ch, d->rate, d->vb_bs[0],
		       d->vb_bs[1]);
		return -1;
	}
	if (vb_modes(d, h[2], hl[2]) < 0) {
		mp_log("audio: Vorbis: no modes found in the setup header");
		return -1;
	}
	d->channels = d->vb_ch == 1 ? 1 : 2;
	if (d->vb_ch > 2)
		set_positions(d, d->vb_ch, vorbis_pos[d->vb_ch - 1]);
	/* scratch: what a packet gives at most (a long block before a short one: 3/4 of it) after what was kept back of
	   the one before */
	d->buf_floats = (size_t)(d->vb_bs[1] * 2) * 2;
	for (i = 0; i < 256; i++) {
		uint32_t c = (uint32_t)i << 24;

		for (k = 0; k < 8; k++)
			c = c & 0x80000000u ? c << 1 ^ 0x04C11DB7u : c << 1;
		d->vb_crc[i] = c;
	}
	/* the pages: the identification header alone on the first (stb_vorbis wants exactly its 30 bytes there), the
	   comment header (an empty one) on the second, the setup header from the third on */
	d->vb_page_cap = 3 * (27 + 255) + 30 + (int)sizeof(comment) + hl[2] + (hl[2] / 65025 + 1) * (27 + 255);
	if (d->vb_page_cap < VB_PAGE_MAX + (VB_PAGE_MAX / 65025 + 1) * (27 + 255))
		d->vb_page_cap = VB_PAGE_MAX + (VB_PAGE_MAX / 65025 + 1) * (27 + 255);
	d->vb_page = malloc((size_t)d->vb_page_cap);
	if (!d->vb_page) {
		mp_log("audio: no memory for a Vorbis decoder");
		return -1;
	}
	at = vb_pages(d, d->vb_page, d->vb_page_cap, h[0], 30, 2);
	at += vb_pages(d, d->vb_page + at, d->vb_page_cap - at, comment, (int)sizeof(comment), 0);
	k = vb_pages(d, d->vb_page + at, d->vb_page_cap - at, h[2], hl[2], 0);
	if (k < 0)
		return -1;
	at += k;
	/* stb_vorbis's memory: one block, larger while its setup does not fit */
	for (mem = VB_MEM_MIN;; mem *= 2) {
		d->vb_mem = malloc((size_t)mem);
		if (!d->vb_mem) {
			mp_log("audio: no memory for a Vorbis decoder (%d KB)", mem >> 10);
			return -1;
		}
		al.alloc_buffer = (char *)d->vb_mem;
		al.alloc_buffer_length_in_bytes = mem;
		err = VORBIS_outofmem;               /* (left so when its own struct does not fit: it sets no error then) */
		d->vb = stb_vorbis_open_pushdata(d->vb_page, at, &used, &err, &al);
		if (d->vb)
			break;
		free(d->vb_mem);
		d->vb_mem = NULL;
		if (err != VORBIS_outofmem || mem >= VB_MEM_MAX) {
			mp_log("audio: Vorbis: stb_vorbis refused the headers (error %d)", err);
			return -1;
		}
	}
	/* the page that ends stb_vorbis's search after a flush: a packet of one byte, 3 bytes after it (the search
	   looks at what lies 3 bytes before the end). Its byte chosen so that the page's CRC has its top bit clear:
	   stb_vorbis's search reads the CRC as data[25] << 24 in an int, which overflows for a top byte of 128 or more
	   (harmless with GCC, which defines it, but undefined behaviour to the sanitizers) */
	{
		const uint32_t seq = d->vb_seq;
		uint8_t one[1] = { 0 };

		do {
			d->vb_seq = seq;
			d->vb_dummy_len = vb_pages(d, d->vb_dummy, (int)sizeof(d->vb_dummy) - 3, one, 1, 0);
		} while ((d->vb_dummy[25] & 0x80) && ++one[0] != 0);
		memset(d->vb_dummy + d->vb_dummy_len, 0, 3);
		d->vb_dummy_len += 3;
	}
	vb_resync(d);                            /* (also clears stb_vorbis's first-packet discard: the rule here is ours) */
	return 0;
}

/* n frames of stb_vorbis's planar output -> d->channels interleaved at out */
static void vb_interleave(const mp_adec *d, float **pcm, int n, float *out)
{
	const float *gl = word_aligned(d->gl), *gr = word_aligned(d->gr);
	const int ch = d->vb_ch;
	const float *c0 = word_aligned(pcm[0]), *c1 = ch > 1 ? word_aligned(pcm[1]) : c0;
	int i, c;

	out = word_aligned(out);
	if (ch == 1) {
		for (i = 0; i < n; i++)
			out[i] = c0[i];
	} else if (ch == 2) {
		for (i = 0; i < n; i++) {
			out[2 * i] = c0[i];
			out[2 * i + 1] = c1[i];
		}
	} else {
		for (i = 0; i < n; i++) {
			float l = 0.0f, r = 0.0f;

			for (c = 0; c < ch; c++) {
				const float *x = word_aligned(pcm[c]);

				l += x[i] * gl[c];
				r += x[i] * gr[c];
			}
			out[2 * i] = l;
			out[2 * i + 1] = r;
		}
	}
}

static int adec_vorbis_decode(mp_adec *d, const uint8_t *pkt, int len, float *out, int max_frames)
{
	const int bs0 = d->vb_bs[0], bs1 = d->vb_bs[1], mb = d->vb_mode_bits, ch = d->channels;
	unsigned bits = (unsigned)pkt[0] | (len > 1 ? (unsigned)pkt[1] << 8 : 0u);
	int mode, lng, prev = 0, next = 0, dk, expect, plen, used, n = 0, nch = 0, give, carry;
	float **pcm = NULL;

	if (bits & 1)
		return report(d, "a header packet among the sound", pkt[0]);
	mode = (int)(bits >> 1) & ((1 << mb) - 1);
	if (mode >= d->vb_modes)
		return report(d, "a mode the setup header does not have", mode);
	lng = d->vb_mode_long[mode];
	if (lng) {
		if (len * 8 < 3 + mb)
			return report(d, "packet too short", len);
		prev = (int)(bits >> (1 + mb)) & 1;
		next = (int)(bits >> (2 + mb)) & 1;
	}
	/* what stb_vorbis gives (from the left window's start to the right one's), and the samples of it that belong to
	   the next packet in libvorbis' count (a long block before a short one: its right window starts that late) */
	dk = lng && !next ? (bs1 - bs0) / 4 : 0;
	expect = !lng ? bs0 / 2 : (next ? bs1 / 2 : (3 * bs1 - bs0) / 4) - (prev ? 0 : (bs1 - bs0) / 4);
	plen = vb_pages(d, d->vb_page, d->vb_page_cap, pkt, len, 0);
	if (plen < 0)
		return report(d, "packet too large", len);
	used = stb_vorbis_decode_frame_pushdata(d->vb, d->vb_page, plen, &nch, &pcm, &n);
	if (used != plen || n < 0 || (n > 0 && (!pcm || nch != d->vb_ch))) {
		const int e = stb_vorbis_get_error(d->vb);

		vb_resync(d);
		return report(d, "stb_vorbis could not decode it", e);
	}
	if (n == 0) {
		/* the first packet after the open or a reset: no sound (its overlap partner is missing) */
		d->vb_carry_n = 0;
		d->vb_last_d = dk;
		d->vb_started = 0;
		return 0;
	}
	carry = d->vb_carry_n;
	if (n != expect || (size_t)(carry + n) * (size_t)ch > d->buf_floats) {
		/* (the setup header's modes as read from its end disagree with stb_vorbis's: its packets as they come) */
		dk = 0;
		if ((size_t)(carry + n) * (size_t)ch > d->buf_floats)
			carry = 0;
	}
	give = carry + n - dk;
	if (give > max_frames) {
		d->vb_carry_n = 0;
		return report(d, "more frames than the output buffer holds", give);
	}
	vb_interleave(d, pcm, n, d->buf + (size_t)carry * (size_t)ch);
	memcpy(out, d->buf, (size_t)give * (size_t)ch * sizeof(float));
	memmove(d->buf, d->buf + (size_t)give * (size_t)ch, (size_t)dk * (size_t)ch * sizeof(float));
	d->vb_carry_n = dk;
	if (!d->vb_started) {
		/* the first sound since the open or a reset begins where stb_vorbis's output did: what the packet before
		   kept back is not there */
		d->skipped = d->vb_last_d;
		d->vb_started = 1;
	}
	d->vb_last_d = dk;
	return give;
}

/* ---- the interface ---------------------------------------------------------------------------------------------- */

mp_adec *mp_adec_open(int codec, const uint8_t *extradata, int extralen, int sample_rate, int channels)
{
	mp_adec *d;
	int r;

	if (codec != MP_ACODEC_OPUS && codec != MP_ACODEC_AAC && codec != MP_ACODEC_PCM && codec != MP_ACODEC_MP3 &&
	    codec != MP_ACODEC_FLAC && codec != MP_ACODEC_VORBIS)
		return NULL;
	d = calloc(1, sizeof(*d));
	if (!d)
		return NULL;
	d->codec = codec;
	r = codec == MP_ACODEC_OPUS ? adec_opus_open(d, extradata, extralen, channels) :
	    codec == MP_ACODEC_AAC ? adec_aac_open(d, extradata, extralen, sample_rate, channels) :
	    codec == MP_ACODEC_MP3 ? adec_mp3_open(d, sample_rate, channels) :
	    codec == MP_ACODEC_FLAC ? adec_flac_open(d, extradata, extralen) :
	    codec == MP_ACODEC_VORBIS ? adec_vorbis_open(d, extradata, extralen) :
	    adec_pcm_open(d, extradata, extralen, sample_rate, channels);
	if (r == 0) {
		d->buf = malloc(d->buf_floats * sizeof(float));
		if (!d->buf) {
			mp_log("audio: no memory for a decoder");
			r = -1;
		}
	}
	if (r != 0) {
		mp_adec_close(d);
		return NULL;
	}
	return d;
}

int mp_adec_rate(const mp_adec *d)
{
	return d ? d->rate : 0;
}

int mp_adec_channels(const mp_adec *d)
{
	return d ? d->channels : 0;
}

int mp_adec_skipped(const mp_adec *d)
{
	return d ? d->skipped : 0;
}

int mp_adec_decode(mp_adec *d, const uint8_t *pkt, int len, float *out, int max_frames)
{
	if (!d || !pkt || len <= 0 || !out || ((uintptr_t)out & 3) || max_frames <= 0)
		return -1;
	d->skipped = 0;
	return d->codec == MP_ACODEC_OPUS ? adec_opus_decode(d, pkt, len, out, max_frames) :
	       d->codec == MP_ACODEC_AAC ? adec_aac_decode(d, pkt, len, out, max_frames) :
	       d->codec == MP_ACODEC_MP3 ? adec_mp3_decode(d, pkt, len, out, max_frames) :
	       d->codec == MP_ACODEC_FLAC ? adec_flac_decode(d, pkt, len, out, max_frames) :
	       d->codec == MP_ACODEC_VORBIS ? adec_vorbis_decode(d, pkt, len, out, max_frames) :
	       adec_pcm_decode(d, pkt, len, out, max_frames);
}

void mp_adec_reset(mp_adec *d)
{
	if (!d)
		return;
	d->skipped = 0;
	if (d->top)
		topus_reset(d->top, TOPUS_SEEK_PREROLL);
	if (d->ms) {
		opus_multistream_decoder_ctl(d->ms, OPUS_RESET_STATE);
		memset(d->ms_clip, 0, sizeof(d->ms_clip));
		d->ms_drop = TOPUS_SEEK_PREROLL;
	}
	if (d->aac) {
		NeAACDecPostSeekReset(d->aac, 0);   /* (frame 0: faad2 drops the next frame, which lacks its overlap) */
	}
	if (d->mp3)
		mp3dec_init(d->mp3);                /* (the next frame seeds it again: no bit reservoir, no overlap) */
	if (d->vb)
		vb_resync(d);
}

void mp_adec_close(mp_adec *d)
{
	if (!d)
		return;
	if (d->top)
		topus_close(d->top);
	if (d->ms)
		opus_multistream_decoder_destroy(d->ms);
	if (d->aac)
		NeAACDecClose(d->aac);
	free(d->mp3);
	free(d->flac_arena);
	free(d->vb_page);
	free(d->vb_mem);                         /* (stb_vorbis and all it holds live in it) */
	free(d->buf);
	free(d);
}
