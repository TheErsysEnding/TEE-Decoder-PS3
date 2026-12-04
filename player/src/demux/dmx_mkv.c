/* dmx_mkv.c - TEE Media Player PS3, containers: Matroska and WebM (RFC 8794 EBML, RFC 9559 Matroska).

   Open: the EBML header (DocType "webm" -> "WebM"), the Segment (its size may be unknown: live WebM), the top-level
   elements before the first Cluster (SeekHead, Info, Tracks, Cues, Tags), then what the SeekHead points to behind the
   clusters (Info / Tracks, Cues, Tags). The first blocks of a video track fill in what the header leaves open (VP9
   profile, frame rate without DefaultDuration). PCM tracks (A_PCM/INT/LIT, INT/BIG, FLOAT/IEEE with their BitDepth)
   become MP_ACODEC_PCM with mp_audio.h's extradata; a PCM block of more than 4096 frames is returned in packets of
   at most 4096 (mp_adec's limit), their times from the block's.
   Tags (RFC 9559 5.1.8, the Matroska tagging guidelines): the SimpleTags (TagName / TagString) of every Tag whose
   Targets name the whole file (no UID) or one of its tracks (TagTrackUID): TITLE, ARTIST, ALBUM, DATE_RELEASED or
   DATE, PART_NUMBER (or TRACKNUMBER). A song-level Tag (TargetTypeValue 30) wins over the album level (50, the
   default) and that over a track's tags; when the file has both a song-level and an album-level TITLE, the
   album-level one is the ALBUM. Without a TITLE tag the TITLE is Info's Title (dmx_core.c).
   Read: Cluster by Cluster in file order (a Cluster of unknown size ends at the next top-level element), SimpleBlock
   and BlockGroup (key: the SimpleBlock flag / no ReferenceBlock), the three lacings (Xiph, EBML, fixed) as one packet
   a frame, header stripping (ContentCompression algorithm 3); a broken element makes the reader look for the next
   Cluster.
   Time: block time = (Cluster Timestamp + the block's offset) x TimestampScale - CodecDelay (ns, RFC 9559 5.1.4.1.15),
   exact, then to us; a laced frame n of N: + n / N of the block's duration (BlockDuration, else N x DefaultDuration),
   unknown without one. Matroska has no decoding time: dts unknown.
   Seek: from the last cue point of the track at or before the target (Cues), or without Cues from the last Cluster at
   or before it (an index of Cluster positions built by walking the Clusters as far as needed), the blocks are scanned
   forward (headers only) to the last key frame at or before the target; when there is none in that stretch, the scan
   starts further back. */
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include "dmx_int.h"

enum {
	ID_EBML = 0x1A45DFA3, ID_DOCTYPE = 0x4282, ID_SEGMENT = 0x18538067,
	ID_SEEKHEAD = 0x114D9B74, ID_SEEK = 0x4DBB, ID_SEEKID = 0x53AB, ID_SEEKPOS = 0x53AC,
	ID_INFO = 0x1549A966, ID_TSCALE = 0x2AD7B1, ID_DURATION = 0x4489, ID_TITLE = 0x7BA9,
	ID_TRACKS = 0x1654AE6B, ID_TRACKENTRY = 0xAE, ID_TRACKNUM = 0xD7, ID_TRACKTYPE = 0x83, ID_FLAGDEFAULT = 0x88,
	ID_DEFDUR = 0x23E383, ID_NAME = 0x536E, ID_LANGUAGE = 0x22B59C, ID_LANGBCP47 = 0x22B59D, ID_CODECID = 0x86,
	ID_CODECPRIV = 0x63A2, ID_CODECDELAY = 0x56AA,
	ID_VIDEO = 0xE0, ID_PIXW = 0xB0, ID_PIXH = 0xBA, ID_COLOUR = 0x55B0, ID_BITSPERCH = 0x55B2,
	ID_AUDIO = 0xE1, ID_SFREQ = 0xB5, ID_CHANNELS = 0x9F,
	ID_ENCODINGS = 0x6D80, ID_ENCODING = 0x6240, ID_ENCTYPE = 0x5033, ID_COMPRESSION = 0x5034,
	ID_COMPALGO = 0x4254, ID_COMPSETTINGS = 0x4255,
	ID_CLUSTER = 0x1F43B675, ID_TIMESTAMP = 0xE7, ID_SIMPLEBLOCK = 0xA3, ID_BLOCKGROUP = 0xA0, ID_BLOCK = 0xA1,
	ID_BLOCKDUR = 0x9B, ID_REFBLOCK = 0xFB, ID_DISCARD = 0x75A2,
	ID_CUES = 0x1C53BB6B, ID_CUEPOINT = 0xBB, ID_CUETIME = 0xB3, ID_CUETRACKPOS = 0xB7, ID_CUETRACK = 0xF7,
	ID_CUECLPOS = 0xF1, ID_CUERELPOS = 0xF0,
	ID_TAGS = 0x1254C367, ID_CHAPTERS = 0x1043A770, ID_ATTACHMENTS = 0x1941A469,
	ID_TRACKUID = 0x73C5, ID_BITDEPTH = 0x6264,
	ID_TAG = 0x7373, ID_TARGETS = 0x63C0, ID_TTV = 0x68CA, ID_TTYPE = 0x63CA, ID_TAGTRACKUID = 0x63C5,
	ID_TAGEDITIONUID = 0x63C9, ID_TAGCHAPTERUID = 0x63C4, ID_TAGATTACHUID = 0x63C6, ID_SIMPLETAG = 0x67C8,
	ID_TAGNAME = 0x45A3, ID_TAGSTRING = 0x4487
};

#define MAX_LACES 256
#define META_MAX  (16 << 20)                /* SeekHead / Info / Tracks read into memory at most this large */
#define CUES_MAX  (64 << 20)
#define TAGS_MAX  (1 << 20)                 /* Tags read at most (only whole SimpleTags in it are used) */
#define PCM_MAX_FRAMES 4096                 /* a PCM packet at most (mp_adec: MP_ADEC_MAX_FRAMES) */

typedef struct { int64_t time; int64_t cluster; int track; } mkv_cue;   /* ticks, absolute position, TrackNumber */
typedef struct { int64_t pos, ts, end; } mkv_cl;      /* a Cluster: element position, Timestamp, end (-1 unknown) */

typedef struct {
	uint64_t num;                           /* TrackNumber */
	uint64_t uid;                           /* TrackUID (Tags name tracks by it) */
	int idx;                                /* its mp_track (-1: not listed) */
	int pcm_block;                          /* PCM: bytes a frame (0: not PCM) */
	int64_t def_dur;                        /* DefaultDuration (ns), 0 */
	int64_t delay;                          /* CodecDelay (ns) */
	uint8_t *strip;                         /* header stripping: bytes in front of every frame */
	int strip_len;
	dmx_vorbis vb;                          /* Vorbis: its packets' durations from its headers (vb.ok) */
	int vb_rate;
} mkv_trk;

typedef struct {
	int64_t seg, seg_end;                   /* the Segment's data: start, end (the file's end when unknown) */
	int64_t scale;                          /* TimestampScale (ns a tick) */
	mkv_trk trk[DMX_MAX_TRACKS];
	int ntrk;
	int64_t first_cluster;
	int64_t sh_info, sh_tracks, sh_cues, sh_tags;   /* SeekHead's positions (absolute, -1) */
	int64_t cues_at, tags_at;               /* Cues / Tags met before the first Cluster (-1) */
	mkv_cue *cues;
	int64_t ncues, cues_cap;
	mkv_cl *cls;                            /* Clusters walked so far (contiguous from the first) */
	int64_t ncls, cls_cap;
	int cls_done;                           /* walked to the end */
	/* reading */
	int in_cl;
	int64_t cl_pos, cl_end, cl_ts;          /* the Cluster being read: position, end (-1: unknown size), Timestamp */
	/* the frames of the block read last */
	int nlace, ilace, lace_trk, lace_key;
	int32_t lace_off[MAX_LACES], lace_len[MAX_LACES];
	int64_t lace_ns, lace_dur_ns, lace_pos;
	int lace_vb, lace_rate;                 /* Vorbis: the frames' samples (lace_smp) at lace_rate give their times */
	int32_t lace_smp[MAX_LACES];
	int lace_own;                           /* the block's duration is the stream's own (DefaultDuration, Vorbis) */
	int64_t lace_discard;                   /* DiscardPadding (ns, > 0): off the last frame's end where lace_own */
	int64_t lace_sub;                       /* PCM: bytes of the current lace already returned */
	/* after a seek on a sound track: of its first block's packets (laces, PCM pieces) the last at or before skip_us
	   is the first returned */
	int skip_on, skip_trk;
	int64_t skip_us;
	uint8_t *fbuf;                          /* a frame with its stripped header in front */
	int64_t fbuf_cap;
} mkv;

/* ---- EBML ------------------------------------------------------------------------------------------------------ */
/* the length of an EBML number from its first byte (1 .. 8; 0: invalid) */
static int vlen(uint8_t b)
{
	int n = 1;

	if (!b)
		return 0;
	while (!(b & 0x80)) {
		b <<= 1;
		n++;
	}
	return n;
}

/* an element header at the reader's position: ID (with its marker), size (-1: unknown); 0, -1 */
static int read_head(dmx_io *io, uint32_t *id, int64_t *size)
{
	int got, il, sl;
	const uint8_t *p = dmx_peek(io, 12, &got);
	uint64_t v;

	if (got < 2)
		return -1;
	il = vlen(p[0]);
	if (il < 1 || il > 4 || il >= got)
		return -1;
	*id = 0;
	for (int i = 0; i < il; i++)
		*id = *id << 8 | p[i];
	sl = vlen(p[il]);
	if (sl < 1 || il + sl > got)
		return -1;
	v = p[il] & (0xFFu >> sl);
	for (int i = 1; i < sl; i++)
		v = v << 8 | p[il + i];
	*size = v == (((uint64_t)1 << (7 * sl)) - 1) ? -1 : (int64_t)v;
	DMX_TRACE("dmx: mkv element %08x size %lld at %lld", (unsigned)*id, (long long)*size, (long long)io->pos);
	dmx_skip(io, il + sl);
	return 0;
}

/* elements in memory */
typedef struct { const uint8_t *p, *end; } mem;

static int mem_el(mem *m, uint32_t *id, const uint8_t **data, int64_t *size)
{
	int il, sl;
	uint64_t v;
	int64_t left = m->end - m->p;

	if (left < 2)
		return -1;
	il = vlen(m->p[0]);
	if (il < 1 || il > 4 || il >= left)
		return -1;
	sl = vlen(m->p[il]);
	if (sl < 1 || il + sl > left)
		return -1;
	*id = 0;
	for (int i = 0; i < il; i++)
		*id = *id << 8 | m->p[i];
	v = m->p[il] & (0xFFu >> sl);
	for (int i = 1; i < sl; i++)
		v = v << 8 | m->p[il + i];
	m->p += il + sl;
	left -= il + sl;
	if (v == (((uint64_t)1 << (7 * sl)) - 1) || v > (uint64_t)left)
		v = (uint64_t)left;                 /* (unknown or too large inside a master: up to its end) */
	*data = m->p;
	*size = (int64_t)v;
	m->p += v;
	return 0;
}

static uint64_t ebml_uint(const uint8_t *p, int64_t n)
{
	uint64_t v = 0;

	for (int64_t i = 0; i < n && i < 8; i++)
		v = v << 8 | p[i];
	return v;
}

/* an EBML float (4 or 8 bytes, big-endian) - read as an integer into an aligned local first, which the compiler must
   keep in memory (the empty asm): the PPU stops a thread on a floating-point load from an address that is not
   word-aligned (an alignment interrupt), and GCC turns "the bytes, then memcpy into a float" into exactly such a load
   (lfs / lfd) from the element's own address. On the console every Matroska file whose Duration or SamplingFrequency
   lay at such an offset froze the player in mp_demux_open (2 Dec 2026); RPCS3 and the Mac do not mind. */
static double ebml_float(const uint8_t *p, int64_t n)
{
	union {
		uint64_t u;
		uint32_t w;
		double d;
		float f;
	} x;

	if (n == 4) {
		x.w = rb32(p);
		__asm__ volatile("" : "+m"(x));
		return x.f;
	}
	if (n == 8) {
		x.u = rb64(p);
		__asm__ volatile("" : "+m"(x));
		return x.d;
	}
	return 0;
}

static void ebml_str(char *dst, int cap, const uint8_t *p, int64_t n)
{
	int64_t k = 0;

	while (k < n && k < cap - 1 && p[k])
		k++;
	memcpy(dst, p, (size_t)k);
	dst[k] = 0;
}

/* reads n bytes at pos into a new buffer (the caller frees it); NULL when it cannot */
static uint8_t *load(mp_demux *d, int64_t pos, int64_t n)
{
	uint8_t *b;

	if (n < 0 || n > CUES_MAX || pos + n > d->io.size)
		return NULL;
	b = dmx_alloc((size_t)(n ? n : 1));
	if (!b)
		return NULL;
	dmx_seek(&d->io, pos);
	if (dmx_readx(&d->io, b, n) < 0) {
		dmx_free(b);
		return NULL;
	}
	return b;
}

static mkv_trk *trk_by_num(mkv *m, uint64_t num)
{
	for (int i = 0; i < m->ntrk; i++)
		if (m->trk[i].num == num)
			return &m->trk[i];
	return NULL;
}

/* ---- header elements ------------------------------------------------------------------------------------------- */
static void parse_seekhead(mkv *m, const uint8_t *p, int64_t n)
{
	mem s = { p, p + n }, e;
	uint32_t id, sid;
	const uint8_t *data, *sd;
	int64_t size, ss;

	while (mem_el(&s, &id, &data, &size) == 0) {
		uint32_t target = 0;
		int64_t pos = -1;

		if (id != ID_SEEK)
			continue;
		e.p = data;
		e.end = data + size;
		while (mem_el(&e, &sid, &sd, &ss) == 0) {
			if (sid == ID_SEEKID)
				target = (uint32_t)ebml_uint(sd, ss);
			else if (sid == ID_SEEKPOS)
				pos = (int64_t)ebml_uint(sd, ss);
		}
		if (pos < 0 || pos > m->seg_end - m->seg)
			continue;
		if (target == ID_INFO && m->sh_info < 0)
			m->sh_info = m->seg + pos;
		else if (target == ID_TRACKS && m->sh_tracks < 0)
			m->sh_tracks = m->seg + pos;
		else if (target == ID_CUES && m->sh_cues < 0)
			m->sh_cues = m->seg + pos;
		else if (target == ID_TAGS && m->sh_tags < 0)
			m->sh_tags = m->seg + pos;
	}
}

static void parse_info(mp_demux *d, mkv *m, const uint8_t *p, int64_t n)
{
	mem s = { p, p + n };
	uint32_t id;
	const uint8_t *data;
	int64_t size;
	double dur = -1;

	while (mem_el(&s, &id, &data, &size) == 0) {
		if (id == ID_TSCALE) {
			uint64_t v = ebml_uint(data, size);

			if (v > 0 && v <= 1000000000000ull)
				m->scale = (int64_t)v;
		} else if (id == ID_DURATION) {
			dur = ebml_float(data, size);
		} else if (id == ID_TITLE) {
			ebml_str(d->title, sizeof(d->title), data, size);
		}
	}
	if (dur > 0 && dur * dmx_i2d(m->scale) < 9.0e18)
		d->duration_us = dmx_d2i(dur * dmx_i2d(m->scale) / 1000.0 + 0.5);
}

static int starts(const char *s, const char *prefix)
{
	return strncmp(s, prefix, strlen(prefix)) == 0;
}

/* the codec of a track from its CodecID */
static void set_codec(mp_demux *d, int i, const char *cid, const uint8_t *priv, int64_t plen, int bits_per_channel)
{
	mp_track *t = &d->tracks[i];

	if (t->type == MP_TRACK_VIDEO) {
		t->codec = MP_VCODEC_OTHER;
		if (!strcmp(cid, "V_VP9")) {
			t->codec = MP_VCODEC_VP9;
			dmx_set_name(t, "VP9");
			/* VP9 CodecPrivate: features (ID, length, value); 1 = profile */
			for (int64_t k = 0; priv && k + 2 <= plen; ) {
				int fid = priv[k], fl = priv[k + 1];

				if (k + 2 + fl > plen)
					break;
				if (fid == 1 && fl == 1)
					t->profile = priv[k + 2];
				k += 2 + fl;
			}
			if (t->profile < 0 && bits_per_channel > 8)
				t->profile = 2;
		} else if (!strcmp(cid, "V_MPEGH/ISO/HEVC")) {
			t->codec = MP_VCODEC_HEVC;
			dmx_set_name(t, "HEVC");
			t->nal_length_size = 4;
		} else if (!strcmp(cid, "V_MPEG4/ISO/AVC")) {
			t->codec = MP_VCODEC_H264;
			dmx_set_name(t, "H.264");
		} else if (!strcmp(cid, "V_AV1")) {
			t->codec = MP_VCODEC_AV1;
			dmx_set_name(t, "AV1");
		} else if (!strcmp(cid, "V_VP8")) {
			dmx_set_name(t, "VP8");
		} else if (!strcmp(cid, "V_MPEG1")) {
			dmx_set_name(t, "MPEG-1");
		} else if (!strcmp(cid, "V_MPEG2")) {
			dmx_set_name(t, "MPEG-2");
		} else if (starts(cid, "V_MPEG4/")) {
			dmx_set_name(t, "MPEG-4");
		} else if (!strcmp(cid, "V_THEORA")) {
			dmx_set_name(t, "Theora");
		} else if (starts(cid, "V_REAL/")) {
			dmx_set_name(t, "RealVideo");
		} else if (!strcmp(cid, "V_PRORES")) {
			dmx_set_name(t, "ProRes");
		} else if (!strcmp(cid, "V_MS/VFW/FOURCC") && priv && plen >= 40) {
			char fcc[5];
			uint32_t f = rb32(priv + 16);

			for (int k = 0; k < 4; k++) {
				char c = (char)priv[16 + k];

				fcc[k] = c >= 32 && c < 127 ? c : '?';
			}
			fcc[4] = 0;
			if (f == FOURCC('H', '2', '6', '4') || f == FOURCC('h', '2', '6', '4') || f == FOURCC('X', '2', '6', '4') ||
			    f == FOURCC('a', 'v', 'c', '1')) {
				t->codec = MP_VCODEC_H264;
				dmx_set_name(t, "H.264");
			} else if (f == FOURCC('X', 'V', 'I', 'D') || f == FOURCC('D', 'I', 'V', 'X') ||
			           f == FOURCC('D', 'X', '5', '0') || f == FOURCC('F', 'M', 'P', '4')) {
				dmx_set_name(t, "MPEG-4");
			} else if (f == FOURCC('W', 'V', 'C', '1')) {
				dmx_set_name(t, "VC-1");
			} else {
				dmx_set_name(t, fcc);
			}
		} else {
			dmx_set_name(t, cid);
		}
	} else if (t->type == MP_TRACK_AUDIO) {
		t->codec = MP_ACODEC_OTHER;
		if (!strcmp(cid, "A_OPUS")) {
			t->codec = MP_ACODEC_OPUS;
			dmx_set_name(t, "Opus");
		} else if (starts(cid, "A_AAC")) {
			t->codec = MP_ACODEC_AAC;
			dmx_set_name(t, "AAC");
		} else if (!strcmp(cid, "A_AC3")) {
			dmx_set_name(t, "AC-3");
		} else if (!strcmp(cid, "A_EAC3")) {
			dmx_set_name(t, "E-AC-3");
		} else if (starts(cid, "A_DTS")) {
			dmx_set_name(t, "DTS");
		} else if (!strcmp(cid, "A_TRUEHD")) {
			dmx_set_name(t, "TrueHD");
		} else if (!strcmp(cid, "A_FLAC")) {
			t->codec = MP_ACODEC_FLAC;
			dmx_set_name(t, "FLAC");
		} else if (!strcmp(cid, "A_VORBIS")) {
			t->codec = MP_ACODEC_VORBIS;
			dmx_set_name(t, "Vorbis");
		} else if (!strcmp(cid, "A_MPEG/L3")) {
			t->codec = MP_ACODEC_MP3;
			dmx_set_name(t, "MP3");
		} else if (!strcmp(cid, "A_MPEG/L2") || !strcmp(cid, "A_MPEG/L1")) {
			t->codec = MP_ACODEC_MP3;       /* (minimp3 decodes layers I and II as well) */
			dmx_set_name(t, cid[8] == '2' ? "MP2" : "MP1");
		} else if (starts(cid, "A_PCM/")) {
			t->codec = MP_ACODEC_PCM;       /* (the extradata below, from BitDepth) */
			dmx_set_name(t, "PCM");
		} else if (!strcmp(cid, "A_ALAC")) {
			dmx_set_name(t, "ALAC");
		} else if (starts(cid, "A_REAL/")) {
			dmx_set_name(t, "RealAudio");
		} else {
			dmx_set_name(t, cid);
		}
	} else if (t->type == MP_TRACK_SUBTITLE) {
		dmx_set_name(t, !strcmp(cid, "S_TEXT/UTF8") ? "SRT" : starts(cid, "S_TEXT/ASS") || starts(cid, "S_TEXT/SSA") ?
		             "ASS" : !strcmp(cid, "S_HDMV/PGS") ? "PGS" : !strcmp(cid, "S_VOBSUB") ? "VobSub" :
		             !strcmp(cid, "S_TEXT/WEBVTT") ? "WebVTT" : cid);
	} else {
		dmx_set_name(t, cid);
	}

	if (t->codec == MP_ACODEC_FLAC && priv && plen >= 42 && !memcmp(priv, "fLaC", 4) && (priv[4] & 0x7F) == 0 &&
	    rb24(priv + 5) == 34) {
		/* A_FLAC: "fLaC" and the metadata blocks; the extradata from the STREAMINFO on (ffmpeg's
		   matroska_parse_flac: what follows the first block header), its rate and channels where the track has none */
		dmx_set_extra(d, i, priv + 8, (int)plen - 8);
		if (!t->sample_rate)
			t->sample_rate = (int)(rb24(priv + 18) >> 4);
		if (!t->channels)
			t->channels = ((priv[20] >> 1) & 7) + 1;
	} else if (priv && plen > 0) {
		dmx_set_extra(d, i, priv, (int)plen);
	}
	if (t->type == MP_TRACK_AUDIO && t->codec == MP_ACODEC_PCM) {
		/* RFC 9559 / ffmpeg: INT/LIT and INT/BIG of 8 bits are unsigned, the others signed; FLOAT/IEEE little-endian */
		int fl = !strcmp(cid, "A_PCM/FLOAT/IEEE"), be = !strcmp(cid, "A_PCM/INT/BIG");

		if (fl || be || !strcmp(cid, "A_PCM/INT/LIT"))       /* (no BitDepth: ffmpeg's 16 / 32) */
			dmx_set_pcm(d, i, bits_per_channel ? bits_per_channel : fl ? 32 : 16, fl, be, 0);
		else
			t->codec = MP_ACODEC_OTHER;
	}
	if (t->codec == MP_VCODEC_HEVC)
		dmx_hevc_from_hvcc(d, i);
	if (t->codec == MP_ACODEC_AAC && t->type == MP_TRACK_AUDIO) {
		int aot, rate, ch;

		if (!t->extradata && strcmp(cid, "A_AAC") != 0) {
			/* the old CodecIDs name the profile and carry no CodecPrivate: make the AudioSpecificConfig */
			uint8_t asc[5];
			int prof = strstr(cid, "/MAIN") ? 1 : strstr(cid, "/SSR") ? 3 : strstr(cid, "/LTP") ? 4 : 2;
			int n = dmx_make_asc(asc, prof, t->sample_rate ? t->sample_rate : 8000, t->channels ? t->channels : 1,
			                     strstr(cid, "SBR") != NULL);   /* (without the elements: their defaults) */

			dmx_set_extra(d, i, asc, n);
		}
		if (t->extradata && dmx_parse_asc(t->extradata, t->extradata_len, &aot, &rate, &ch) == 0) {
			d->aac_aot[i] = aot;
			if (!t->sample_rate)
				t->sample_rate = rate;
			if (!t->channels)
				t->channels = ch;
		}
	}
	if (t->codec == MP_ACODEC_OPUS && t->type == MP_TRACK_AUDIO) {
		int ch, pre;

		if (t->extradata && dmx_parse_opus_head(t->extradata, t->extradata_len, &ch, &pre) == 0) {
			if (!t->channels)
				t->channels = ch;
		}
		if (!t->sample_rate)
			t->sample_rate = 48000;
	}
}

static int parse_tracks(mp_demux *d, mkv *m, const uint8_t *p, int64_t n)
{
	mem s = { p, p + n };
	uint32_t id;
	const uint8_t *data;
	int64_t size;

	while (mem_el(&s, &id, &data, &size) == 0) {
		mem e = { data, data + size }, f;
		uint32_t eid, fid;
		const uint8_t *ed, *fd, *priv = NULL, *strip = NULL;
		int64_t es, fs, plen = 0, strip_len = 0;
		uint64_t num = 0, type = 0, def_dur = 0, delay = 0, w = 0, h = 0, ch = 0, uid = 0, depth = 0;
		int is_default = 1, bad_enc = 0, bpc = 0, have_rate = 0, have_ch = 0;
		double rate = 0;
		char cid[64] = "", name[96] = "", lang[8] = "eng", bcp[16] = "";
		mp_track *t;
		mkv_trk *mt;
		int ttype;

		if (id != ID_TRACKENTRY)
			continue;
		while (mem_el(&e, &eid, &ed, &es) == 0) {
			switch (eid) {
			case ID_TRACKNUM: num = ebml_uint(ed, es); break;
			case ID_TRACKUID: uid = ebml_uint(ed, es); break;
			case ID_TRACKTYPE: type = ebml_uint(ed, es); break;
			case ID_FLAGDEFAULT: is_default = ebml_uint(ed, es) != 0; break;
			case ID_DEFDUR: def_dur = ebml_uint(ed, es); break;
			case ID_NAME: ebml_str(name, sizeof(name), ed, es); break;
			case ID_LANGUAGE: ebml_str(lang, sizeof(lang), ed, es); break;
			case ID_LANGBCP47: ebml_str(bcp, sizeof(bcp), ed, es); break;
			case ID_CODECID: ebml_str(cid, sizeof(cid), ed, es); break;
			case ID_CODECPRIV: priv = ed; plen = es; break;
			case ID_CODECDELAY: delay = ebml_uint(ed, es); break;
			case ID_VIDEO:
				f.p = ed;
				f.end = ed + es;
				while (mem_el(&f, &fid, &fd, &fs) == 0) {
					if (fid == ID_PIXW)
						w = ebml_uint(fd, fs);
					else if (fid == ID_PIXH)
						h = ebml_uint(fd, fs);
					else if (fid == ID_COLOUR) {
						mem c = { fd, fd + fs };
						uint32_t cid2;
						const uint8_t *cd;
						int64_t cs;

						while (mem_el(&c, &cid2, &cd, &cs) == 0)
							if (cid2 == ID_BITSPERCH)
								bpc = (int)ebml_uint(cd, cs);
					}
				}
				break;
			case ID_AUDIO:
				f.p = ed;
				f.end = ed + es;
				while (mem_el(&f, &fid, &fd, &fs) == 0) {
					if (fid == ID_SFREQ) {
						rate = ebml_float(fd, fs);
						have_rate = 1;
					} else if (fid == ID_CHANNELS) {
						ch = ebml_uint(fd, fs);
						have_ch = 1;
					}
					else if (fid == ID_BITDEPTH)
						depth = ebml_uint(fd, fs);
				}
				break;
			case ID_ENCODINGS:
				f.p = ed;
				f.end = ed + es;
				while (mem_el(&f, &fid, &fd, &fs) == 0) {
					mem c = { fd, fd + fs };
					uint32_t cid2;
					const uint8_t *cd;
					int64_t cs;
					int enc_type = 0;

					if (fid != ID_ENCODING)
						continue;
					while (mem_el(&c, &cid2, &cd, &cs) == 0) {
						if (cid2 == ID_ENCTYPE)
							enc_type = (int)ebml_uint(cd, cs);
						else if (cid2 == ID_COMPRESSION) {
							mem z = { cd, cd + cs };
							uint32_t zid;
							const uint8_t *zd;
							int64_t zs;
							int algo = 0;

							while (mem_el(&z, &zid, &zd, &zs) == 0) {
								if (zid == ID_COMPALGO)
									algo = (int)ebml_uint(zd, zs);
								else if (zid == ID_COMPSETTINGS) {
									strip = zd;
									strip_len = zs;
								}
							}
							if (algo != 3)
								bad_enc = 1;
						}
					}
					if (enc_type != 0)
						bad_enc = 1;                     /* encryption */
				}
				break;
			default: break;
			}
		}
		if (num == 0 || trk_by_num(m, num) || m->ntrk >= DMX_MAX_TRACKS)
			continue;
		ttype = type == 1 ? MP_TRACK_VIDEO : type == 2 ? MP_TRACK_AUDIO : type == 17 ? MP_TRACK_SUBTITLE :
		        type == 0 ? (cid[0] == 'V' ? MP_TRACK_VIDEO : cid[0] == 'A' ? MP_TRACK_AUDIO :
		                     cid[0] == 'S' ? MP_TRACK_SUBTITLE : MP_TRACK_OTHER) : MP_TRACK_OTHER;
		t = dmx_new_track(d, ttype);
		if (!t)
			continue;
		mt = &m->trk[m->ntrk++];
		memset(mt, 0, sizeof(*mt));
		mt->num = num;
		mt->uid = uid;
		mt->idx = t->index;
		mt->def_dur = def_dur <= (uint64_t)INT64_MAX / 1024 ? (int64_t)def_dur : 0;
		mt->delay = delay <= 60000000000ull ? (int64_t)delay : 0;
		if (strip && strip_len > 0 && strip_len <= 4096 && !bad_enc) {
			mt->strip = dmx_alloc((size_t)strip_len);
			if (mt->strip) {
				memcpy(mt->strip, strip, (size_t)strip_len);
				mt->strip_len = (int)strip_len;
			}
		}
		t->is_default = is_default;
		snprintf(t->language, sizeof(t->language), "%s", bcp[0] ? bcp : lang);
		snprintf(t->title, sizeof(t->title), "%s", name);
		t->codec_delay_us = dmx_rescale(mt->delay, 1, 1000);
		if (ttype == MP_TRACK_VIDEO) {
			t->width = w <= 65536 ? (int)w : 0;
			t->height = h <= 65536 ? (int)h : 0;
			if (def_dur > 0)
				dmx_guess_fps(1, (int64_t)mt->def_dur, 1, 1000000000, &t->fps_num, &t->fps_den);
		} else if (ttype == MP_TRACK_AUDIO) {
			t->sample_rate = rate > 0 && rate < 1e6 ? (int)dmx_d2i(rate + 0.5) : 0;
			t->channels = ch <= 255 ? (int)ch : 0;
		}
		set_codec(d, t->index, cid, priv, plen, ttype == MP_TRACK_AUDIO ? (depth <= 64 ? (int)depth : 0) : bpc);
		if (ttype == MP_TRACK_AUDIO) {
			/* elements not there: the specification's defaults (RFC 9559: SamplingFrequency 8000, Channels 1, as
			   ffmpeg) where the codec's own header did not tell (set_codec: the AudioSpecificConfig, the OpusHead) */
			if (!have_rate && !t->sample_rate)
				t->sample_rate = 8000;
			if (!have_ch && !t->channels)
				t->channels = 1;
		}
		if (t->codec == MP_ACODEC_PCM && t->extradata && t->channels > 0)
			mt->pcm_block = t->channels * (t->extradata[0] / 8);
		if (t->codec == MP_ACODEC_VORBIS && t->extradata) {
			/* Vorbis' packet durations from its headers (Matroska gives a block no duration of its own) */
			const uint8_t *h[3];
			int hl[3];

			if (dmx_xiph3(t->extradata, t->extradata_len, h, hl) == 0 && dmx_vorbis_id(&mt->vb, h[0], hl[0]) == 0 &&
			    dmx_vorbis_setup(&mt->vb, h[2], hl[2]) == 0)
				mt->vb_rate = (int)rl32(h[0] + 12);
			if (mt->vb_rate <= 0 || mt->vb_rate > 1000000) {
				mt->vb.ok = 0;
				mt->vb_rate = 0;
			}
		}
		if (bad_enc) {
			char nm[64];

			snprintf(nm, sizeof(nm), "%s (komprimiert)", t->codec_name);
			dmx_set_name(t, nm);
			t->codec = ttype == MP_TRACK_VIDEO ? MP_VCODEC_OTHER : MP_ACODEC_OTHER;
		}
	}
	return 0;
}

static int cue_cmp(const void *a, const void *b)
{
	const mkv_cue *x = a, *y = b;

	if (x->time != y->time)
		return x->time < y->time ? -1 : 1;
	return x->cluster < y->cluster ? -1 : x->cluster > y->cluster;
}

static void parse_cues(mkv *m, const uint8_t *p, int64_t n, int64_t file_size)
{
	mem s = { p, p + n };
	uint32_t id;
	const uint8_t *data;
	int64_t size;
	int sorted = 1;

	while (mem_el(&s, &id, &data, &size) == 0) {
		mem e = { data, data + size };
		uint32_t eid;
		const uint8_t *ed;
		int64_t es;
		int64_t time = -1;

		if (id != ID_CUEPOINT)
			continue;
		while (mem_el(&e, &eid, &ed, &es) == 0) {
			if (eid == ID_CUETIME) {
				uint64_t v = ebml_uint(ed, es);

				time = v <= (uint64_t)INT64_MAX ? (int64_t)v : -1;
			} else if (eid == ID_CUETRACKPOS && time >= 0) {
				mem f = { ed, ed + es };
				uint32_t fid;
				const uint8_t *fd;
				int64_t fs;
				uint64_t track = 0, cl = (uint64_t)-1;

				while (mem_el(&f, &fid, &fd, &fs) == 0) {
					if (fid == ID_CUETRACK)
						track = ebml_uint(fd, fs);
					else if (fid == ID_CUECLPOS)
						cl = ebml_uint(fd, fs);
				}
				if (cl >= (uint64_t)(file_size - m->seg) || track == 0 || track > INT32_MAX)
					continue;
				if (dmx_grow((void **)&m->cues, &m->cues_cap, m->ncues + 1, sizeof(mkv_cue)) < 0)
					return;
				if (m->ncues && time < m->cues[m->ncues - 1].time)
					sorted = 0;
				m->cues[m->ncues].time = time;
				m->cues[m->ncues].cluster = m->seg + (int64_t)cl;
				m->cues[m->ncues].track = (int)track;
				m->ncues++;
			}
		}
	}
	if (!sorted)
		qsort(m->cues, (size_t)m->ncues, sizeof(mkv_cue), cue_cmp);
}

/* an element of a master in memory that must fit in what is left (a Tags master cut at TAGS_MAX: what lies across
   the cut is not used); 0, -1 */
static int mem_el_whole(mem *m, uint32_t *id, const uint8_t **data, int64_t *size)
{
	int il, sl;
	uint64_t v;
	int64_t left = m->end - m->p;

	if (left < 2)
		return -1;
	il = vlen(m->p[0]);
	if (il < 1 || il > 4 || il >= left)
		return -1;
	sl = vlen(m->p[il]);
	if (sl < 1 || il + sl > left)
		return -1;
	*id = 0;
	for (int i = 0; i < il; i++)
		*id = *id << 8 | m->p[i];
	v = m->p[il] & (0xFFu >> sl);
	for (int i = 1; i < sl; i++)
		v = v << 8 | m->p[il + i];
	if (v > (uint64_t)(left - il - sl))
		return -1;
	m->p += il + sl;
	*data = m->p;
	*size = (int64_t)v;
	m->p += v;
	return 0;
}

/* the tag key of a SimpleTag's name (DMX_TAG_*, -1) and its rank among names of the same key (DATE_RELEASED over
   DATE, PART_NUMBER over TRACKNUMBER) */
static int simple_key(const uint8_t *name, int64_t n, int *rank)
{
	static const struct { const char *name; int key, rank; } map[] = {
		{ "TITLE", DMX_TAG_TITLE, 1 }, { "ARTIST", DMX_TAG_ARTIST, 1 }, { "ALBUM", DMX_TAG_ALBUM, 1 },
		{ "DATE_RELEASED", DMX_TAG_DATE, 1 }, { "DATE", DMX_TAG_DATE, 0 }, { "PART_NUMBER", DMX_TAG_TRACK, 1 },
		{ "TRACKNUMBER", DMX_TAG_TRACK, 0 },
	};

	for (size_t k = 0; k < sizeof(map) / sizeof(map[0]); k++) {
		size_t l = strlen(map[k].name), i;

		if ((int64_t)l != n)
			continue;
		for (i = 0; i < l && (name[i] == (uint8_t)map[k].name[i] || name[i] + 'A' - 'a' == map[k].name[i]); i++)
			;
		if (i == l) {
			*rank = map[k].rank;
			return map[k].key;
		}
	}
	return -1;
}

/* the Tags master: pass 0 only notes whether the whole file has a song-level (30) TITLE, pass 1 takes the tags */
static void parse_tags(mp_demux *d, mkv *m, const uint8_t *p, int64_t n, int pass, int *song_title)
{
	mem s = { p, p + n };
	uint32_t id;
	const uint8_t *data;
	int64_t size;

	while (mem_el_whole(&s, &id, &data, &size) == 0) {
		mem t = { data, data + size }, e;
		uint32_t tid, eid;
		const uint8_t *td, *ed;
		int64_t ts, es;
		uint64_t ttv = 50;
		int tracks = 0, ours = 0, other = 0, level;

		if (id != ID_TAG)
			continue;
		/* the targets first (they may come after the SimpleTags) */
		while (mem_el_whole(&t, &tid, &td, &ts) == 0) {
			if (tid != ID_TARGETS)
				continue;
			e.p = td;
			e.end = td + ts;
			while (mem_el_whole(&e, &eid, &ed, &es) == 0) {
				if (eid == ID_TTV) {
					ttv = ebml_uint(ed, es);
				} else if (eid == ID_TAGTRACKUID) {
					uint64_t uid = ebml_uint(ed, es);

					if (uid) {
						tracks++;
						for (int k = 0; k < m->ntrk; k++)
							if (m->trk[k].uid == uid)
								ours = 1;
					}
				} else if ((eid == ID_TAGEDITIONUID || eid == ID_TAGCHAPTERUID || eid == ID_TAGATTACHUID) &&
				           ebml_uint(ed, es)) {
					other = 1;          /* (an edition's, a chapter's, an attachment's: not the file's) */
				}
			}
		}
		if (other || (tracks && !ours))
			continue;
		level = tracks ? 2 : ttv == 30 ? 4 : ttv == 50 ? 3 : 1;
		t.p = data;
		while (mem_el_whole(&t, &tid, &td, &ts) == 0) {
			const uint8_t *name = NULL, *str = NULL;
			int64_t name_len = 0, str_len = 0;
			int key, rank = 0;

			if (tid != ID_SIMPLETAG)
				continue;
			e.p = td;
			e.end = td + ts;
			while (mem_el_whole(&e, &eid, &ed, &es) == 0) {
				if (eid == ID_TAGNAME && !name) {
					name = ed;
					name_len = es;
				} else if (eid == ID_TAGSTRING && !str) {
					str = ed;
					str_len = es;
				}
			}
			if (!name || !str || (key = simple_key(name, name_len, &rank)) < 0)
				continue;
			if (pass == 0) {
				if (key == DMX_TAG_TITLE && level == 4)
					*song_title = 1;
				continue;
			}
			if (key == DMX_TAG_TITLE && level == 3 && *song_title)
				dmx_tag_set(d, DMX_TAG_ALBUM, str, str_len, DMX_TXT_TEXT, 3 * 4 - 1);   /* (the album's title) */
			else
				dmx_tag_set(d, key, str, str_len, DMX_TXT_TEXT, level * 4 + rank);
		}
	}
}

/* reads the master element at pos (its header must have id) into memory and parses it */
static int load_master(mp_demux *d, mkv *m, int64_t pos, uint32_t want)
{
	uint32_t id;
	int64_t size;
	uint8_t *b;

	DMX_TRACE("dmx: mkv master %08x at %lld", (unsigned)want, (long long)pos);
	dmx_seek(&d->io, pos);
	if (read_head(&d->io, &id, &size) < 0 || id != want || size < 0)
		return -1;
	if (want == ID_TAGS && size > TAGS_MAX)
		size = TAGS_MAX;                    /* (cover pictures as tags: the text before them is enough) */
	if (size > (want == ID_CUES ? CUES_MAX : META_MAX))
		return -1;
	if (dmx_tell(&d->io) + size > d->io.size)
		size = d->io.size - dmx_tell(&d->io);             /* (a cut file: what is there) */
	b = load(d, dmx_tell(&d->io), size);
	if (!b)
		return -1;
	if (want == ID_INFO)
		parse_info(d, m, b, size);
	else if (want == ID_TRACKS)
		parse_tracks(d, m, b, size);
	else if (want == ID_SEEKHEAD)
		parse_seekhead(m, b, size);
	else if (want == ID_CUES)
		parse_cues(m, b, size, d->io.size);
	else if (want == ID_TAGS) {
		int song = 0;

		parse_tags(d, m, b, size, 0, &song);
		parse_tags(d, m, b, size, 1, &song);
	}
	dmx_free(b);
	return 0;
}

/* ---- blocks ---------------------------------------------------------------------------------------------------- */
typedef struct {
	int found;
	mkv_trk *t;
	int64_t el_pos;                         /* the SimpleBlock / BlockGroup element */
	int64_t data_pos, data_len;             /* the block (Block / SimpleBlock payload) */
	int64_t ticks;                          /* its time (Cluster Timestamp + offset), DMX_NOTS */
	int key, flags, hlen;
	int64_t dur;                            /* BlockDuration (ticks), -1 */
	int64_t discard;                        /* DiscardPadding (ns; RFC 9559 5.1.3.5.3), 0 */
} blk;

/* the header of the block whose payload is at pos (len bytes): track, time, flags */
static int block_head(mp_demux *d, mkv *m, int64_t pos, int64_t len, blk *b)
{
	int got, tl;
	const uint8_t *p;
	uint64_t num;

	dmx_seek(&d->io, pos);
	p = dmx_peek(&d->io, 12, &got);
	if (got > len)
		got = (int)len;
	if (got < 1)
		return -1;
	tl = vlen(p[0]);
	if (tl < 1 || tl > 8 || tl + 3 > got)
		return -1;
	num = p[0] & (0xFFu >> tl);
	for (int i = 1; i < tl; i++)
		num = num << 8 | p[i];
	b->t = trk_by_num(m, num);
	b->data_pos = pos;
	b->data_len = len;
	b->hlen = tl + 3;
	b->flags = p[tl + 2];
	if (m->cl_ts == DMX_NOTS)
		b->ticks = DMX_NOTS;
	else
		b->ticks = m->cl_ts + (int16_t)rb16(p + tl);
	return 0;
}

/* looks for the next Cluster from pos on (a broken element): 0 with the reader there, -1 if there is none */
static int resync(mp_demux *d, mkv *m, int64_t pos)
{
	dmx_io *io = &d->io;
	int64_t limit = pos + (64 << 20);

	while (pos + 4 <= m->seg_end && pos < limit) {
		int got;
		const uint8_t *p;

		dmx_seek(io, pos);
		p = dmx_peek(io, 4096, &got);
		if (got < 4)
			return -1;
		for (int k = 0; k + 4 <= got; k++)
			if (p[k] == 0x1F && p[k + 1] == 0x43 && p[k + 2] == 0xB6 && p[k + 3] == 0x75) {
				dmx_seek(io, pos + k);
				m->in_cl = 0;
				return 0;
			}
		pos += got - 3;
	}
	return -1;
}

/* adds a Cluster to the index, which starts at the first Cluster and has no gaps: `next` says that pos is the
   Cluster after the last one indexed (the walk knows; reading knows it when pos is where the last one ended) */
static void note_cluster(mkv *m, int64_t pos, int64_t ts, int64_t end, int next)
{
	if (m->ncls ? pos <= m->cls[m->ncls - 1].pos || !(next || pos == m->cls[m->ncls - 1].end) :
	              pos != m->first_cluster)
		return;
	if (dmx_grow((void **)&m->cls, &m->cls_cap, m->ncls + 1, sizeof(mkv_cl)) < 0)
		return;
	m->cls[m->ncls].pos = pos;
	m->cls[m->ncls].ts = ts;
	m->cls[m->ncls].end = end;
	m->ncls++;
}

/* the next block in file order (headers only): 1 with b filled, 0 at the end; -1 on an error that ends reading */
static int next_block(mp_demux *d, mkv *m, blk *b)
{
	dmx_io *io = &d->io;
	int fails = 0;

	b->found = 0;
	for (;;) {
		int64_t pos = dmx_tell(io), end;
		uint32_t id;
		int64_t size;

		if (m->in_cl && m->cl_end >= 0 && pos >= m->cl_end)
			m->in_cl = 0;
		if (pos >= m->seg_end || pos >= io->size)
			return 0;
		if (read_head(io, &id, &size) < 0 || (size < 0 && id != ID_CLUSTER && id != ID_SEGMENT)) {
			if (io->err)
				return dmx_fail(d, "Matroska: Lesefehler");
			if (pos + 12 >= io->size)
				return 0;                       /* a cut file: the end */
			if (++fails > 64 || resync(d, m, pos + 1) < 0)
				return 0;
			continue;
		}
		end = size < 0 ? -1 : dmx_tell(io) + size;
		if (end > m->seg_end)
			end = m->seg_end;
		switch (id) {
		case ID_CLUSTER:
			m->in_cl = 1;
			m->cl_pos = pos;
			m->cl_end = end;
			m->cl_ts = DMX_NOTS;
			continue;
		case ID_TIMESTAMP:
			if (m->in_cl && size <= 8) {
				int got;
				const uint8_t *p = dmx_peek(io, (int)size, &got);
				uint64_t v = ebml_uint(p, got);

				m->cl_ts = v <= (uint64_t)INT64_MAX / 2 ? (int64_t)v : DMX_NOTS;
				note_cluster(m, m->cl_pos, m->cl_ts, m->cl_end, 0);
			}
			dmx_seek(io, end);
			continue;
		case ID_SIMPLEBLOCK:
			if (!m->in_cl)
				break;
			if (m->cl_end >= 0 && end > m->cl_end)
				end = m->cl_end;
			if (block_head(d, m, dmx_tell(io), end - dmx_tell(io), b) == 0 && b->t) {
				b->el_pos = pos;
				b->key = (b->flags & 0x80) != 0;
				b->dur = -1;
				b->discard = 0;
				b->found = 1;
				dmx_seek(io, end);
				return 1;
			}
			dmx_seek(io, end);
			continue;
		case ID_BLOCKGROUP: {
			int64_t bpos = -1, blen = 0, dur = -1, discard = 0;
			int ref = 0;

			if (!m->in_cl)
				break;
			if (m->cl_end >= 0 && end > m->cl_end)
				end = m->cl_end;
			while (dmx_tell(io) < end) {
				uint32_t cid;
				int64_t cs, cend;

				if (read_head(io, &cid, &cs) < 0 || cs < 0)
					break;
				cend = dmx_tell(io) + cs;
				if (cend > end)
					cend = end;
				if (cid == ID_BLOCK) {
					bpos = dmx_tell(io);
					blen = cend - bpos;
				} else if (cid == ID_BLOCKDUR && cs <= 8) {
					int got;
					const uint8_t *p = dmx_peek(io, (int)cs, &got);
					uint64_t v = ebml_uint(p, got);

					dur = v <= (uint64_t)INT64_MAX / 4 ? (int64_t)v : -1;
				} else if (cid == ID_DISCARD && cs >= 1 && cs <= 8) {
					/* a signed integer: padding at the end (> 0) or at the start (< 0, not used here) */
					int got;
					const uint8_t *p = dmx_peek(io, (int)cs, &got);
					uint64_t v = ebml_uint(p, got);

					if (got == cs && cs < 8 && (v >> (8 * cs - 1)) & 1)
						v |= ~(uint64_t)0 << (8 * cs);
					discard = (int64_t)v;
				} else if (cid == ID_REFBLOCK) {
					ref = 1;
				}
				dmx_seek(io, cend);
			}
			if (bpos >= 0 && block_head(d, m, bpos, blen, b) == 0 && b->t) {
				b->el_pos = pos;
				b->key = !ref;
				b->dur = dur;
				b->discard = discard > 0 ? discard : 0;
				b->found = 1;
				dmx_seek(io, end);
				return 1;
			}
			dmx_seek(io, end);
			continue;
		}
		case ID_SEGMENT:
		case ID_EBML:
			return 0;                           /* (a second Segment: chained files are not followed) */
		default:
			break;
		}
		/* anything else: skipped; a top-level element ends an unknown-size Cluster */
		if (id == ID_CUES || id == ID_TAGS || id == ID_CHAPTERS || id == ID_ATTACHMENTS || id == ID_SEEKHEAD ||
		    id == ID_INFO || id == ID_TRACKS)
			m->in_cl = 0;
		if (end < 0)
			return 0;
		dmx_seek(io, end);
	}
}

/* the block's time in us (first frame): CodecDelay off, DMX_NOTS if unknown */
static int64_t block_ns(mkv *m, mkv_trk *t, int64_t ticks)
{
	int64_t ns = dmx_mul(ticks, m->scale);

	if (ns == DMX_NOTS)
		return DMX_NOTS;
	if (ns < INT64_MIN / 2 + t->delay)
		return DMX_NOTS;
	return ns - t->delay;
}

static int64_t ns_us(int64_t ns)
{
	return ns == DMX_NOTS ? DMX_NOTS : dmx_rescale(ns, 1, 1000);
}

/* reads the block b found into the packet buffer and cuts its frames */
static int load_block(mp_demux *d, mkv *m, blk *b)
{
	uint8_t *pk;
	int64_t n = b->data_len, pos, left;
	int lacing = (b->flags >> 1) & 3, count = 1;
	mkv_trk *t = b->t;

	if (n < b->hlen)
		return 0;
	pk = dmx_pkt_room(d, n);
	if (!pk)
		return -1;
	dmx_seek(&d->io, b->data_pos);
	if (dmx_readx(&d->io, pk, n) < 0)
		return d->io.err ? dmx_fail(d, "Matroska: Lesefehler") : 0;
	pos = b->hlen;
	if (lacing) {
		if (pos >= n)
			return 0;
		count = pk[pos++] + 1;
	}
	left = n - pos;
	if (lacing == 0) {
		m->lace_off[0] = (int32_t)pos;
		m->lace_len[0] = (int32_t)left;
	} else if (lacing == 1) {                   /* Xiph */
		int64_t sum = 0;

		for (int i = 0; i < count - 1; i++) {
			int64_t sz = 0;

			for (;;) {
				if (pos >= n)
					return 0;
				sz += pk[pos];
				if (pk[pos++] != 255)
					break;
			}
			m->lace_len[i] = (int32_t)sz;
			sum += sz;
		}
		if (sum > n - pos)
			return 0;
		m->lace_len[count - 1] = (int32_t)(n - pos - sum);
	} else if (lacing == 3) {                   /* EBML: the first size, then signed differences */
		int64_t sz = 0, sum = 0;

		for (int i = 0; i < count - 1; i++) {
			int l;
			uint64_t v;

			if (pos >= n)
				return 0;
			l = vlen(pk[pos]);
			if (l < 1 || pos + l > n)
				return 0;
			v = pk[pos] & (0xFFu >> l);
			for (int k = 1; k < l; k++)
				v = v << 8 | pk[pos + k];
			pos += l;
			if (i == 0)
				sz = (int64_t)v;
			else
				sz += (int64_t)v - (((int64_t)1 << (7 * l - 1)) - 1);
			if (sz < 0 || sz > n)
				return 0;
			m->lace_len[i] = (int32_t)sz;
			sum += sz;
		}
		if (sum > n - pos)
			return 0;
		m->lace_len[count - 1] = (int32_t)(n - pos - sum);
	} else {                                    /* fixed */
		if ((n - pos) % count)
			return 0;
		for (int i = 0; i < count; i++)
			m->lace_len[i] = (int32_t)((n - pos) / count);
	}
	for (int i = 0; i < count; i++) {
		m->lace_off[i] = (int32_t)pos;
		pos += m->lace_len[i];
	}
	m->nlace = count;
	m->ilace = 0;
	m->lace_sub = 0;
	m->lace_trk = t->idx;
	m->lace_key = b->key;
	m->lace_pos = b->data_pos;
	m->lace_ns = b->ticks == DMX_NOTS ? DMX_NOTS : block_ns(m, t, b->ticks);
	/* the frames' durations: Vorbis' own from its block sizes; else the block's (BlockDuration, else DefaultDuration x
	   frames) - with DiscardPadding the DefaultDuration's (ffmpeg writes BlockDuration less the padding, rounded to the
	   TimestampScale; the padding comes off the stream's own duration exactly) */
	m->lace_discard = b->discard;
	m->lace_vb = 0;
	if (t->vb.ok && !t->strip_len && t->vb_rate > 0) {
		m->lace_vb = 1;
		m->lace_rate = t->vb_rate;
		for (int i = 0; i < count && m->lace_vb; i++) {
			const int64_t smp = dmx_vorbis_samples(&t->vb, pk + m->lace_off[i], m->lace_len[i]);

			if (smp < 0) {
				m->lace_vb = 0;             /* (a broken packet: the block's times as without Vorbis' own) */
				dmx_vorbis_reset(&t->vb);
			} else {
				m->lace_smp[i] = (int32_t)smp;
			}
		}
	}
	m->lace_own = m->lace_vb || (t->def_dur > 0 && (b->dur < 0 || b->discard > 0));
	m->lace_dur_ns = b->dur >= 0 && !(b->discard > 0 && t->def_dur > 0) ? dmx_mul(b->dur, m->scale) :
	                 t->def_dur > 0 ? dmx_mul(t->def_dur, count) : 0;
	if (m->lace_dur_ns == DMX_NOTS)
		m->lace_dur_ns = 0;
	return 1;
}

/* frame i of the block read last: its start and end (ns from the block's time) - Vorbis by the samples of the frames
   before it and its own, else its share of the block's duration; the block's DiscardPadding off the last frame's end
   where the duration is the stream's own. 1, 0 when not known */
static int lace_span(const mkv *m, int i, int64_t *a, int64_t *b)
{
	*a = *b = 0;
	if (m->lace_vb) {
		int64_t s0 = 0;

		for (int k = 0; k < i; k++)
			s0 += m->lace_smp[k];
		*a = dmx_rescale(s0, 1000000000, m->lace_rate);
		*b = dmx_rescale(s0 + m->lace_smp[i], 1000000000, m->lace_rate);
	} else if (m->lace_dur_ns > 0) {
		*a = dmx_rescale(m->lace_dur_ns, i, m->nlace);
		*b = dmx_rescale(m->lace_dur_ns, i + 1, m->nlace);
	} else {
		return 0;
	}
	if (i == m->nlace - 1 && m->lace_discard > 0 && m->lace_own)
		*b = *b - *a > m->lace_discard ? *b - m->lace_discard : *a;
	return 1;
}

static int emit(mp_demux *d, mkv *m, mp_packet *p)
{
	int i = m->ilace, rate = 0, known;
	mkv_trk *t = NULL;
	int64_t a = 0, b = 0, piece = 0;

	for (int k = 0; k < m->ntrk; k++)
		if (m->trk[k].idx == m->lace_trk)
			t = &m->trk[k];
	if (t && t->pcm_block > 0 && !t->strip_len && d->tracks[t->idx].codec == MP_ACODEC_PCM &&
	    (rate = d->tracks[t->idx].sample_rate) > 0 &&
	    (m->lace_sub > 0 || m->lace_len[i] > (int64_t)PCM_MAX_FRAMES * t->pcm_block))
		piece = (int64_t)PCM_MAX_FRAMES * t->pcm_block;  /* (a long PCM block: pieces of PCM_MAX_FRAMES frames) */
	if (!piece || m->lace_len[i] - m->lace_sub <= piece) {
		m->ilace++;
		piece = 0;
	}
	p->track = m->lace_trk;
	p->data = d->pkt + m->lace_off[i] + m->lace_sub;
	p->size = piece ? (int)piece : m->lace_len[i] - (int)m->lace_sub;
	p->key = m->lace_key;
	p->pos = m->lace_pos;
	known = lace_span(m, i, &a, &b);
	if (m->lace_ns == DMX_NOTS || (i > 0 && !known))
		p->pts_us = DMX_NOTS;
	else
		p->pts_us = ns_us(m->lace_ns + a);
	p->dts_us = DMX_NOTS;
	p->duration_us = known ? ns_us(b - a) : 0;
	if (rate > 0 && (piece || m->lace_sub > 0)) {
		/* a piece: its time from the frames before it in the block, its duration its own frames' */
		if (p->pts_us != DMX_NOTS)
			p->pts_us += dmx_rescale(m->lace_sub / t->pcm_block, 1000000, rate);
		p->duration_us = dmx_rescale(p->size / t->pcm_block, 1000000, rate);
	}
	m->lace_sub = piece ? m->lace_sub + piece : 0;
	if (t && t->strip_len) {
		int64_t sz = (int64_t)t->strip_len + p->size;

		if (dmx_grow((void **)&m->fbuf, &m->fbuf_cap, sz + DMX_PAD, 1) < 0)
			return dmx_fail(d, "zu wenig Speicher");
		memcpy(m->fbuf, t->strip, (size_t)t->strip_len);
		memcpy(m->fbuf + t->strip_len, p->data, (size_t)p->size);
		memset(m->fbuf + sz, 0, DMX_PAD);
		p->data = m->fbuf;
		p->size = (int)sz;
	}
	return 1;
}

/* the time the next packet of the block read last would have (DMX_NOTS: none left, or not known) - emit()'s rule */
static int64_t next_pts(mp_demux *d, mkv *m)
{
	int i = m->ilace, known;
	int64_t us, a, b;

	if (i >= m->nlace || m->lace_ns == DMX_NOTS)
		return DMX_NOTS;
	known = lace_span(m, i, &a, &b);
	if (i > 0 && !known)
		return DMX_NOTS;
	us = ns_us(m->lace_ns + a);
	if (m->lace_sub > 0)
		for (int k = 0; k < m->ntrk; k++)
			if (m->trk[k].idx == m->lace_trk && m->trk[k].pcm_block > 0 && d->tracks[m->lace_trk].sample_rate > 0)
				us += dmx_rescale(m->lace_sub / m->trk[k].pcm_block, 1000000, d->tracks[m->lace_trk].sample_rate);
	return us;
}

static int mkv_read(mp_demux *d, mp_packet *p)
{
	mkv *m = d->priv;
	blk b;

	for (;;) {
		int r;

		if (m->ilace < m->nlace) {
			r = emit(d, m, p);
			if (r == 1 && m->skip_on && p->track == m->skip_trk) {
				/* the first block of the sound track a seek landed on: on while the next packet is still at or
				   before the target */
				int64_t nx = next_pts(d, m);

				if (p->pts_us != DMX_NOTS && nx != DMX_NOTS && nx <= m->skip_us)
					continue;
				m->skip_on = 0;
			}
			return r;
		}
		m->nlace = m->ilace = 0;
		r = next_block(d, m, &b);
		if (r <= 0)
			return r;
		if (b.t->idx < 0 || !d->enabled[b.t->idx])
			continue;
		{
			int64_t after = dmx_tell(&d->io);

			r = load_block(d, m, &b);
			dmx_seek(&d->io, after);
			if (r < 0)
				return r;
		}
	}
}

/* ---- seeking --------------------------------------------------------------------------------------------------- */
typedef struct {
	int found;
	int64_t el_pos, cl_pos, cl_end, cl_ts, pts;
} keypos;

/* scans blocks from `from` on: the last key frame of track t with a time at or before target (us); stops at the
   first block of t after the target */
static void scan_keys(mp_demux *d, mkv *m, mkv_trk *t, int64_t from, int64_t target, keypos *kp)
{
	blk b;

	dmx_seek(&d->io, from);
	m->in_cl = 0;
	m->nlace = m->ilace = 0;
	while (next_block(d, m, &b) == 1) {
		int64_t us;

		if (b.t != t)
			continue;
		us = b.ticks == DMX_NOTS ? DMX_NOTS : ns_us(block_ns(m, t, b.ticks));
		if (us == DMX_NOTS)
			continue;
		if (us > target)
			break;
		if (b.key) {
			kp->found = 1;
			kp->el_pos = b.el_pos;
			kp->cl_pos = m->cl_pos;
			kp->cl_end = m->cl_end;
			kp->cl_ts = m->cl_ts;
			kp->pts = us;
		}
	}
}

/* the first key frame of track t (looking at most 64 MB into the file) */
static void first_key(mp_demux *d, mkv *m, mkv_trk *t, keypos *kp)
{
	blk b;

	dmx_seek(&d->io, m->first_cluster);
	m->in_cl = 0;
	m->nlace = m->ilace = 0;
	while (dmx_tell(&d->io) < m->first_cluster + (64 << 20) && next_block(d, m, &b) == 1)
		if (b.t == t && b.key) {
			kp->found = 1;
			kp->el_pos = b.el_pos;
			kp->cl_pos = m->cl_pos;
			kp->cl_end = m->cl_end;
			kp->cl_ts = m->cl_ts;
			return;
		}
}

/* walks the Clusters (their headers) until one starts after target (us) or the end */
static void walk_clusters(mp_demux *d, mkv *m, int64_t target)
{
	dmx_io *io = &d->io;
	int64_t pos;

	if (m->cls_done || m->first_cluster < 0)
		return;
	pos = m->ncls ? m->cls[m->ncls - 1].pos : m->first_cluster;
	dmx_io_block(io, 16384);
	for (;;) {
		uint32_t id;
		int64_t size, end;

		if (m->ncls && m->cls[m->ncls - 1].ts != DMX_NOTS &&
		    dmx_rescale(dmx_mul(m->cls[m->ncls - 1].ts, m->scale), 1, 1000) > target)
			break;
		dmx_seek(io, pos);
		if (pos >= m->seg_end || read_head(io, &id, &size) < 0) {
			m->cls_done = 1;
			break;
		}
		if (id != ID_CLUSTER) {
			if (size < 0 || id == ID_SEGMENT || id == ID_EBML) {
				m->cls_done = 1;
				break;
			}
			pos = dmx_tell(io) + size;
			continue;
		}
		end = size < 0 ? -1 : dmx_tell(io) + size;
		/* its Timestamp: the first children */
		{
			int64_t ts = DMX_NOTS;

			for (int k = 0; k < 4; k++) {
				uint32_t cid;
				int64_t cs;

				if (read_head(io, &cid, &cs) < 0 || cs < 0)
					break;
				if (cid == ID_TIMESTAMP && cs <= 8) {
					int got;
					const uint8_t *p = dmx_peek(io, (int)cs, &got);
					uint64_t v = ebml_uint(p, got);

					ts = v <= (uint64_t)INT64_MAX / 2 ? (int64_t)v : DMX_NOTS;
					dmx_skip(io, cs);
					break;
				}
				dmx_skip(io, cs);
			}
			note_cluster(m, pos, ts, end, 1);
		}
		if (end >= 0) {
			pos = end;
			continue;
		}
		/* unknown size: the next Cluster is found by going through the elements */
		{
			int64_t q = dmx_tell(io);
			int found = 0;

			for (;;) {
				uint32_t cid;
				int64_t cs, at = q;

				dmx_seek(io, q);
				if (q >= m->seg_end || read_head(io, &cid, &cs) < 0)
					break;
				if (cid == ID_CLUSTER) {
					pos = at;
					found = 1;
					break;
				}
				if (cs < 0)
					break;
				q = dmx_tell(io) + cs;
			}
			if (!found) {
				m->cls_done = 1;
				break;
			}
		}
	}
	dmx_io_block(io, DMX_IO_BLOCK);
}

static int mkv_seek(mp_demux *d, int64_t target)
{
	mkv *m = d->priv;
	int ti = dmx_seek_track(d);
	mkv_trk *t = NULL;
	keypos kp;

	if (ti < 0 || m->first_cluster < 0)
		return -1;
	for (int k = 0; k < m->ntrk; k++)
		if (m->trk[k].idx == ti)
			t = &m->trk[k];
	if (!t)
		return -1;
	for (int k = 0; k < m->ntrk; k++)
		dmx_vorbis_reset(&m->trk[k].vb);    /* (Vorbis: the block before the landing unknown - taken as short) */
	memset(&kp, 0, sizeof(kp));
	if (m->ncues) {
		/* the cue points of the track (else of every track) at or before the target: from the latest one; when its
		   stretch has no key frame of the track, from cue points further back (1, 2, 4 ... cue points) */
		int any = 1;
		int64_t i, step = 1;

		for (i = 0; i < m->ncues && any; i++)
			if ((uint64_t)m->cues[i].track == t->num)
				any = 0;
		i = m->ncues - 1;
		while (!kp.found) {
			int64_t skip = step;

			while (i >= 0) {
				const mkv_cue *c = &m->cues[i];
				int64_t us = ns_us(block_ns(m, t, c->time));

				if ((any || (uint64_t)c->track == t->num) && us != DMX_NOTS && us <= target && --skip <= 0)
					break;
				i--;
			}
			scan_keys(d, m, t, i >= 0 ? m->cues[i].cluster : m->first_cluster, target, &kp);
			if (i < 0)
				break;
			i--;
			step *= 2;
		}
	} else {
		int64_t k, step = 1;

		walk_clusters(d, m, target);
		k = m->ncls - 1;
		while (k > 0 && (m->cls[k].ts == DMX_NOTS ||
		                 dmx_rescale(dmx_mul(m->cls[k].ts, m->scale), 1, 1000) > target))
			k--;
		for (;;) {
			scan_keys(d, m, t, k >= 0 && m->ncls ? m->cls[k].pos : m->first_cluster, target, &kp);
			if (kp.found || k <= 0)
				break;
			k -= step;
			step *= 2;
			if (k < 0)
				k = 0;
		}
	}
	if (!kp.found)
		first_key(d, m, t, &kp);                /* nothing at or before the target: the first key frame */
	if (!kp.found)
		return dmx_fail(d, "%s: kein Schlüsselbild zum Springen", d->format);
	m->in_cl = 1;
	m->cl_pos = kp.cl_pos;
	m->cl_end = kp.cl_end;
	m->cl_ts = kp.cl_ts;
	m->nlace = m->ilace = 0;
	m->lace_sub = 0;
	/* a sound track: its block's packets (laces, PCM pieces) from the last one at or before the target */
	m->skip_on = d->tracks[ti].type == MP_TRACK_AUDIO;
	m->skip_trk = ti;
	m->skip_us = target;
	dmx_seek(&d->io, kp.el_pos);
	return 0;
}

/* ---- the first blocks: VP9 profile, frame rate without DefaultDuration ------------------------------------------ */
static void first_frames(mp_demux *d, mkv *m)
{
	int want_fps = -1, need_profile = 0, blocks = 0, n = 0, cap = d->probe ? 16 : 120;
	int64_t *pts = NULL;
	blk b;

	for (int k = 0; k < m->ntrk; k++) {
		mp_track *t = &d->tracks[m->trk[k].idx];

		if (t->type != MP_TRACK_VIDEO)
			continue;
		if (t->codec == MP_VCODEC_VP9 && t->profile < 0)
			need_profile = 1;
		if (!t->fps_num && want_fps < 0)
			want_fps = t->index;
	}
	if ((!need_profile && want_fps < 0) || m->first_cluster < 0)
		return;
	if (want_fps >= 0 && !(pts = dmx_alloc(sizeof(int64_t) * 2 * (size_t)cap)))
		want_fps = -1;
	dmx_seek(&d->io, m->first_cluster);
	m->in_cl = 0;
	while (blocks++ < 4 * cap + 64 && dmx_tell(&d->io) < m->first_cluster + (8 << 20) && next_block(d, m, &b) == 1) {
		mp_track *t = &d->tracks[b.t->idx];

		if (t->type != MP_TRACK_VIDEO)
			continue;
		if (t->codec == MP_VCODEC_VP9 && t->profile < 0 && b.data_len > b.hlen && !((b.flags >> 1) & 3)) {
			uint8_t hdr[32];
			int64_t after = dmx_tell(&d->io), len = b.data_len - b.hlen;
			dmx_vp9_hdr v;

			if (len > (int64_t)sizeof(hdr))
				len = sizeof(hdr);
			dmx_seek(&d->io, b.data_pos + b.hlen);
			if (dmx_readx(&d->io, hdr, len) == 0 && dmx_parse_vp9(hdr, (int)len, &v) == 0) {
				t->profile = v.profile;
				if (!t->width && v.width) {
					t->width = v.width;
					t->height = v.height;
				}
			}
			dmx_seek(&d->io, after);
		}
		if (t->index == want_fps && b.ticks != DMX_NOTS && n < cap)
			pts[n++] = b.ticks;
		need_profile = 0;
		for (int k = 0; k < m->ntrk; k++) {
			mp_track *u = &d->tracks[m->trk[k].idx];

			if (u->type == MP_TRACK_VIDEO && u->codec == MP_VCODEC_VP9 && u->profile < 0)
				need_profile = 1;
		}
		if (!need_profile && (want_fps < 0 || n >= cap))
			break;
	}
	if (want_fps >= 0 && n >= 4) {
		/* the differences of the sorted time stamps (pictures come in decoding order), each counted once (the
		   counts in the buffer's second half) */
		for (int j = 1; j < n; j++)
			for (int q = j; q > 0 && pts[q] < pts[q - 1]; q--) {
				int64_t x = pts[q];

				pts[q] = pts[q - 1];
				pts[q - 1] = x;
			}
		for (int j = 1; j < n; j++) {
			pts[j - 1] = pts[j] - pts[j - 1];
			pts[cap + j - 1] = 1;
		}
		dmx_fps_runs(pts, pts + cap, n - 1, m->scale, 1000000000, &d->tracks[want_fps].fps_num,
		             &d->tracks[want_fps].fps_den);
	}
	dmx_free(pts);
}

/* ---- open / close ---------------------------------------------------------------------------------------------- */
static void mkv_close(mp_demux *d)
{
	mkv *m = d->priv;

	if (!m)
		return;
	for (int k = 0; k < m->ntrk; k++)
		dmx_free(m->trk[k].strip);
	dmx_free(m->cues);
	dmx_free(m->cls);
	dmx_free(m->fbuf);
	dmx_free(m);
	d->priv = NULL;
}

static const dmx_ops mkv_ops = { mkv_read, mkv_seek, mkv_close, NULL };

int dmx_mkv_open(mp_demux *d)
{
	dmx_io *io = &d->io;
	mkv *m = dmx_zalloc(sizeof(*m));
	uint32_t id;
	int64_t size, pos;
	int have_info = 0, have_tracks = 0;

	if (!m)
		return dmx_fail(d, "zu wenig Speicher");
	d->priv = m;
	d->ops = &mkv_ops;
	m->scale = 1000000;
	m->first_cluster = m->sh_info = m->sh_tracks = m->sh_cues = m->sh_tags = m->cues_at = m->tags_at = -1;
	snprintf(d->format, sizeof(d->format), "Matroska");

	/* the EBML header */
	dmx_seek(io, 0);
	if (read_head(io, &id, &size) < 0 || id != ID_EBML || size < 0 || size > 4096)
		return dmx_fail(d, "Matroska: EBML-Kopf fehlt");
	{
		uint8_t *h = load(d, dmx_tell(io), size);
		mem s;
		uint32_t eid;
		const uint8_t *ed;
		int64_t es;

		if (!h)
			return dmx_fail(d, "Matroska: EBML-Kopf unvollständig");
		s.p = h;
		s.end = h + size;
		while (mem_el(&s, &eid, &ed, &es) == 0)
			if (eid == ID_DOCTYPE && es == 4 && memcmp(ed, "webm", 4) == 0)
				snprintf(d->format, sizeof(d->format), "WebM");
		dmx_free(h);
	}
	/* the Segment */
	pos = dmx_tell(io);
	for (;;) {
		dmx_seek(io, pos);
		if (read_head(io, &id, &size) < 0)
			return dmx_fail(d, "%s: kein Segment", d->format);
		if (id == ID_SEGMENT)
			break;
		if (size < 0)
			return dmx_fail(d, "%s: kein Segment", d->format);
		pos = dmx_tell(io) + size;
	}
	m->seg = dmx_tell(io);
	m->seg_end = size < 0 || m->seg + size > io->size ? io->size : m->seg + size;
	/* the top-level elements before the first Cluster */
	pos = m->seg;
	while (pos < m->seg_end) {
		int64_t at = pos;

		dmx_seek(io, pos);
		if (read_head(io, &id, &size) < 0)
			break;
		if (id == ID_CLUSTER) {
			m->first_cluster = at;
			break;
		}
		if (size < 0)
			break;
		pos = dmx_tell(io) + size;
		if (id == ID_SEEKHEAD)
			load_master(d, m, at, ID_SEEKHEAD);
		else if (id == ID_INFO && !have_info)
			have_info = load_master(d, m, at, ID_INFO) == 0;
		else if (id == ID_TRACKS && !have_tracks)
			have_tracks = load_master(d, m, at, ID_TRACKS) == 0;
		else if (id == ID_CUES && m->cues_at < 0)
			m->cues_at = at;
		else if (id == ID_TAGS && m->tags_at < 0)
			m->tags_at = at;
	}
	if (!have_info && m->sh_info >= 0)
		have_info = load_master(d, m, m->sh_info, ID_INFO) == 0;
	if (!have_tracks && m->sh_tracks >= 0)
		have_tracks = load_master(d, m, m->sh_tracks, ID_TRACKS) == 0;
	if (!have_tracks)
		return dmx_fail(d, "%s: keine Spurliste", d->format);
	{
		int64_t tags = m->tags_at >= 0 ? m->tags_at : m->sh_tags;

		if (tags >= 0)
			load_master(d, m, tags, ID_TAGS);   /* (after Tracks: Tags name tracks by their UID) */
	}
	if (!d->probe) {
		int64_t cues = m->cues_at >= 0 ? m->cues_at : m->sh_cues;

		if (cues >= 0)
			load_master(d, m, cues, ID_CUES);
	}
	if (m->first_cluster < 0) {
		/* (no Cluster before what stopped the walk: look further, e.g. after Cues / Tags of unknown order) */
		dmx_seek(io, pos);
		if (resync(d, m, pos) == 0)
			m->first_cluster = dmx_tell(io);
	}
	first_frames(d, m);
	d->can_seek = m->first_cluster >= 0;
	m->in_cl = 0;
	m->nlace = m->ilace = 0;
	dmx_seek(io, m->first_cluster >= 0 ? m->first_cluster : m->seg_end);
	return 0;
}
