/* dmx_mp4.c - TEE Media Player PS3, containers: MP4 / MOV (ISO/IEC 14496-12, QuickTime).

   Open: the top-level boxes in file order (32- and 64-bit sizes, size 0 = to the end); the moov is read into memory
   wherever it is (in front or behind the mdat) and parsed: per trak tkhd, mdhd, hdlr, elst, stsd (vp09 + vpcC,
   hvc1 / hev1 + hvcC, avc1, av01, mp4a + esds, Opus + dOps -> OpusHead, ac-3 + dac3 ...) and the sample tables (stsz /
   stz2, stco / co64, stsc, stts, ctts, stss), kept as they are in the file (a cursor walks them: no per-sample index
   in memory). Fragmented files (mvex): the moofs follow the moov and are read in order (tfhd, tfdt, trun); seeking
   there needs an index (mfra / tfra at the end, or sidx), else mp_demux_can_seek is 0.
   Order: the next sample is the one with the lowest file offset among the enabled tracks, except that a track whose
   time lags more than 1 s behind is taken first (ffmpeg's rule for badly interleaved files).
   Time: pts = decoding time + composition offset (ctts, signed in both versions) - the first edit's media_time
   (+ the duration of empty edits in front), so presentation starts where players start (ffprobe reports the same);
   dts the same, also shifted by the largest negative composition offset so that dts <= pts (as ffmpeg does).
   Ticks of mdhd's time scale, converted to us at the end. Only the first edit is applied (a cut list of several edits
   plays whole).
   Seek: the last sync sample (stss; all samples without one) of the video track with pts at or before the target;
   the other tracks from the last sample at or before that key frame's time. In fragments: the index (tfra / sidx)
   gives the moof to start from, the moofs (headers only) are then scanned forward. */
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include "dmx_int.h"

#define MOOV_MAX (128 << 20)
#define MOOF_MAX (16 << 20)

typedef struct { uint32_t count, delta; } stts_e;
typedef struct { uint32_t count; int32_t off; } ctts_e;
typedef struct { uint32_t first, spc; } stsc_e;

typedef struct {
	uint32_t id;                            /* track_ID */
	int idx;                                /* its mp_track (-1: not listed) */
	uint32_t timescale;
	int64_t shift;                          /* ticks off pts and dts: the edit list */
	int64_t dts_shift;                      /* ticks more off dts: the largest negative composition offset */
	/* the sample tables */
	uint32_t nsamples, size_fixed, *sizes;
	uint64_t *chunks;
	uint32_t nchunks;
	stsc_e *stsc;
	uint32_t nstsc;
	stts_e *stts;
	uint32_t nstts;
	ctts_e *ctts;
	uint32_t nctts;
	uint32_t *stss;
	uint32_t nstss;
	int has_stss;
	/* the cursor: the next sample */
	uint32_t s, chunk, in_chunk, chunk_n, stsc_i, stts_i, stts_left, ctts_i, ctts_left, stss_i;
	uint64_t off;
	int64_t dts;
	int done;                               /* no more samples (or the rest lies beyond the file) */
	/* fragments */
	uint32_t trex_dur, trex_size, trex_flags;
	int64_t frag_dts;                       /* where the next fragment continues without tfdt */
} trk;

typedef struct { int t; uint32_t size; uint64_t off; int64_t dts; int32_t cto; uint32_t dur; int key; } fsample;
typedef struct { int64_t us; int64_t moof; uint32_t track; } fidx;   /* a fragment index entry */

typedef struct {
	trk t[DMX_MAX_TRACKS];
	int nt;
	uint32_t movie_ts;
	int64_t movie_dur, frag_dur;
	int fragmented;
	int64_t first_moof;                     /* -1: none */
	int64_t next_box;                       /* where the walk to the next moof continues */
	int in_frags;                           /* the moov's samples are all read: fragments now */
	fsample *fs;                            /* the current fragment's samples (enabled tracks), by offset */
	int64_t nfs, fs_cap, fs_i;
	fidx *ix;
	int64_t nix, ix_cap;
	uint8_t *moof;                          /* the moof being parsed */
	int64_t moof_cap;
	int started;                            /* a sample was read (or a seek done): now_us is the time reached */
	int64_t now_us;
} mp4;

/* ---- boxes ----------------------------------------------------------------------------------------------------- */
typedef struct { const uint8_t *p; int64_t size; uint32_t type; } box;

/* the next box of [*cur, end): 0, or -1 when no complete header is left (a box larger than what is left is cut
   to it) */
static int next(const uint8_t **cur, const uint8_t *end, box *b)
{
	int64_t left = end - *cur, size;
	int hdr = 8;

	if (left < 8)
		return -1;
	size = rb32(*cur);
	b->type = rb32(*cur + 4);
	if (size == 1) {
		uint64_t s64;

		if (left < 16)
			return -1;
		s64 = rb64(*cur + 8);
		size = s64 > (uint64_t)INT64_MAX ? INT64_MAX : (int64_t)s64;
		hdr = 16;
	} else if (size == 0) {
		size = left;
	}
	if (size < hdr)
		return -1;
	if (size > left)
		size = left;
	b->p = *cur + hdr;
	b->size = size - hdr;
	*cur += size;
	return 0;
}

/* the first child box of a given type in [p, p + n) */
static int find(const uint8_t *p, int64_t n, uint32_t type, box *out)
{
	const uint8_t *cur = p;
	box b;

	while (next(&cur, p + n, &b) == 0)
		if (b.type == type) {
			*out = b;
			return 0;
		}
	return -1;
}

/* ---- the moov -------------------------------------------------------------------------------------------------- */
/* mdhd's language: ISO 639-2 packed in 3 x 5 bits, or (below 0x400, QuickTime) a Macintosh language code */
static void lang_of(uint32_t code, char out[8])
{
	static const char mac[][4] = { "eng", "fra", "ger", "ita", "dut", "sve", "spa", "dan", "por", "nor", "heb",
	                               "jpn", "ara", "fin", "gre", "ice", "mlt", "tur", "hr ", "chi", "urd", "hin",
	                               "tha", "kor", "lit", "pol", "hun", "est", "lav" };

	if (code < sizeof(mac) / sizeof(mac[0])) {
		snprintf(out, 8, "%s", mac[code]);
		return;
	}
	if (code < 0x400 || code == 0x7FFF) {
		snprintf(out, 8, "und");
		return;
	}
	out[0] = (char)(((code >> 10) & 31) + 0x60);
	out[1] = (char)(((code >> 5) & 31) + 0x60);
	out[2] = (char)((code & 31) + 0x60);
	out[3] = 0;
	for (int i = 0; i < 3; i++)
		if (out[i] < 'a' || out[i] > 'z') {
			snprintf(out, 8, "und");
			return;
		}
}

/* ES_Descriptor (esds payload after version / flags): object type, the DecoderSpecificInfo */
static int parse_esds(const uint8_t *p, int64_t n, int *oti, const uint8_t **dsi, int *dsi_len)
{
	int64_t pos = 0;

	*oti = 0;
	*dsi = NULL;
	*dsi_len = 0;
	while (pos + 2 <= n) {
		int tag = p[pos++];
		int64_t len = 0;

		for (int k = 0; k < 4 && pos < n; k++) {
			int c = p[pos++];

			len = len << 7 | (c & 0x7F);
			if (!(c & 0x80))
				break;
		}
		if (len > n - pos)
			len = n - pos;
		if (tag == 3) {                         /* ES_Descriptor: descend */
			int flags;

			if (len < 3)
				return -1;
			flags = p[pos + 2];
			pos += 3;
			if (flags & 0x80)
				pos += 2;
			if (flags & 0x40) {
				if (pos >= n)
					return -1;
				pos += 1 + p[pos];
			}
			if (flags & 0x20)
				pos += 2;
			continue;
		}
		if (tag == 4) {                         /* DecoderConfigDescriptor: descend after its 13 bytes */
			if (len < 13)
				return -1;
			*oti = p[pos];
			pos += 13;
			continue;
		}
		if (tag == 5) {                         /* DecoderSpecificInfo */
			*dsi = p + pos;
			*dsi_len = (int)len;
			return 0;
		}
		pos += len;
	}
	return *oti ? 0 : -1;
}

/* the codec configuration boxes of a sample entry (children from p on), recursively through 'wave' */
static const uint8_t *find_deep(const uint8_t *p, int64_t n, uint32_t type, int64_t *len, int depth)
{
	const uint8_t *cur = p;
	box b;

	while (next(&cur, p + n, &b) == 0) {
		if (b.type == type) {
			*len = b.size;
			return b.p;
		}
		if (b.type == FOURCC('w', 'a', 'v', 'e') && depth < 3) {
			const uint8_t *r = find_deep(b.p, b.size, type, len, depth + 1);

			if (r)
				return r;
		}
	}
	return NULL;
}

static void parse_stsd(mp_demux *d, mp_track *t, const uint8_t *p, int64_t n, int qt)
{
	uint32_t fourcc;
	int64_t esz, children, clen;
	const uint8_t *e, *cfg;
	int i = t->index;

	if (n < 8 + 16 || rb32(p + 4) < 1)
		return;
	e = p + 8;
	esz = rb32(e);
	if (esz < 16 || esz > n - 8)
		esz = n - 8;
	fourcc = rb32(e + 4);
	{
		char name[5];

		for (int k = 0; k < 4; k++) {
			char c = (char)e[4 + k];

			name[k] = c >= 32 && c < 127 ? c : '?';
		}
		name[4] = 0;
		dmx_set_name(t, name);
	}
	if (t->type == MP_TRACK_VIDEO) {
		children = 86;
		if (esz >= 36) {
			int w = (int)rb16(e + 32), h = (int)rb16(e + 34);

			if (w && h) {
				t->width = w;
				t->height = h;
			}
		}
		clen = esz - children;
		t->codec = MP_VCODEC_OTHER;
		if (fourcc == FOURCC('h', 'v', 'c', '1') || fourcc == FOURCC('h', 'e', 'v', '1') ||
		    fourcc == FOURCC('d', 'v', 'h', '1') || fourcc == FOURCC('d', 'v', 'h', 'e')) {
			t->codec = MP_VCODEC_HEVC;
			dmx_set_name(t, "HEVC");
			if (clen > 0 && (cfg = find_deep(e + children, clen, FOURCC('h', 'v', 'c', 'C'), &clen, 0))) {
				dmx_set_extra(d, i, cfg, (int)clen);
				dmx_hevc_from_hvcc(d, i);
			}
		} else if (fourcc == FOURCC('a', 'v', 'c', '1') || fourcc == FOURCC('a', 'v', 'c', '3')) {
			t->codec = MP_VCODEC_H264;
			dmx_set_name(t, "H.264");
			if (clen > 0 && (cfg = find_deep(e + children, clen, FOURCC('a', 'v', 'c', 'C'), &clen, 0)))
				dmx_set_extra(d, i, cfg, (int)clen);
		} else if (fourcc == FOURCC('a', 'v', '0', '1')) {
			t->codec = MP_VCODEC_AV1;
			dmx_set_name(t, "AV1");
			if (clen > 0 && (cfg = find_deep(e + children, clen, FOURCC('a', 'v', '1', 'C'), &clen, 0)))
				dmx_set_extra(d, i, cfg, (int)clen);
		} else if (fourcc == FOURCC('v', 'p', '0', '9')) {
			t->codec = MP_VCODEC_VP9;
			dmx_set_name(t, "VP9");
			if (clen > 0 && (cfg = find_deep(e + children, clen, FOURCC('v', 'p', 'c', 'C'), &clen, 0)) && clen >= 6 &&
			    cfg[0] == 1)
				t->profile = cfg[4];
		} else if (fourcc == FOURCC('v', 'p', '0', '8')) {
			dmx_set_name(t, "VP8");
		} else if (fourcc == FOURCC('m', 'p', '4', 'v')) {
			int oti = 0, dl;
			const uint8_t *dsi;

			if (clen > 0 && (cfg = find_deep(e + children, clen, FOURCC('e', 's', 'd', 's'), &clen, 0)) && clen > 4)
				parse_esds(cfg + 4, clen - 4, &oti, &dsi, &dl);
			dmx_set_name(t, oti >= 0x60 && oti <= 0x65 ? "MPEG-2" : oti == 0x6A ? "MPEG-1" : "MPEG-4");
		} else if (fourcc == FOURCC('a', 'p', 'c', 'h') || fourcc == FOURCC('a', 'p', 'c', 'n') ||
		           fourcc == FOURCC('a', 'p', 'c', 's') || fourcc == FOURCC('a', 'p', 'c', 'o') ||
		           fourcc == FOURCC('a', 'p', '4', 'h')) {
			dmx_set_name(t, "ProRes");
		} else if (fourcc == FOURCC('j', 'p', 'e', 'g') || fourcc == FOURCC('m', 'j', 'p', 'a')) {
			dmx_set_name(t, "MJPEG");
		} else if (fourcc == FOURCC('e', 'n', 'c', 'v')) {
			dmx_set_name(t, "DRM (verschlüsselt)");
		}
	} else if (t->type == MP_TRACK_AUDIO) {
		int ver = esz >= 18 ? (int)rb16(e + 16) : 0, rate, ch;

		/* QuickTime sound descriptions v1 / v2 carry more fields (as ffmpeg: in QuickTime files, or in a version 0
		   stsd) */
		if (!qt && p[0] != 0)
			ver = 0;
		children = ver == 1 ? 52 : ver == 2 ? 72 : 36;
		if (esz < children)
			children = esz;
		ch = esz >= 26 ? (int)rb16(e + 24) : 0;
		rate = esz >= 36 ? (int)(rb32(e + 32) >> 16) : 0;
		if (ver == 2 && esz >= 64) {      /* QuickTime sound v2: a float64 rate, a 32-bit channel count */
			double r = dmx_f64_bits(rb64(e + 40));   /* (never a floating-point load off the box: dmx_int.h) */

			rate = r > 0 && r < 1e6 ? (int)(r + 0.5) : rate;
			ch = (int)rb32(e + 48);
		}
		t->sample_rate = rate;
		t->channels = ch > 0 && ch <= 255 ? ch : 0;
		clen = esz - children;
		t->codec = MP_ACODEC_OTHER;
		if (fourcc == FOURCC('m', 'p', '4', 'a')) {
			int oti = 0, dl = 0, aot, r2, c2;
			const uint8_t *dsi = NULL;

			if (clen > 0 && (cfg = find_deep(e + children, clen, FOURCC('e', 's', 'd', 's'), &clen, 0)) && clen > 4)
				parse_esds(cfg + 4, clen - 4, &oti, &dsi, &dl);
			if (oti == 0x40 || oti == 0x66 || oti == 0x67 || oti == 0x68 || oti == 0) {
				t->codec = MP_ACODEC_AAC;
				dmx_set_name(t, "AAC");
				if (dsi && dl > 0) {
					dmx_set_extra(d, i, dsi, dl);
					if (dmx_parse_asc(dsi, dl, &aot, &r2, &c2) == 0) {
						d->aac_aot[i] = aot;
						t->sample_rate = r2;
						if (c2)
							t->channels = c2;
					}
				} else if (t->sample_rate && t->channels) {
					/* (no decoder configuration: AAC LC of the sample entry's rate and channels - the samples are raw
					   AAC frames, not ADTS) */
					uint8_t asc[5];

					dmx_set_extra(d, i, asc, dmx_make_asc(asc, 2, t->sample_rate, t->channels, 0));
				}
			} else {
				dmx_set_name(t, oti == 0x69 || oti == 0x6B ? "MP3" : oti == 0xA5 ? "AC-3" : oti == 0xA6 ? "E-AC-3" :
				             oti == 0xA9 ? "DTS" : oti == 0xDD ? "Vorbis" : "MPEG-4 Audio");
				t->codec = oti == 0x69 || oti == 0x6B ? MP_ACODEC_MP3 : oti == 0xDD ? MP_ACODEC_VORBIS : MP_ACODEC_OTHER;
				if (oti == 0xDD && dsi && dl > 0)
					dmx_set_extra(d, i, dsi, dl);   /* (Vorbis: its three headers in Xiph lacing, as ffmpeg writes them) */
			}
		} else if (fourcc == FOURCC('O', 'p', 'u', 's')) {
			uint8_t head[19 + 2 + 255];
			int hl;

			t->codec = MP_ACODEC_OPUS;
			dmx_set_name(t, "Opus");
			t->sample_rate = 48000;
			if (clen > 0 && (cfg = find_deep(e + children, clen, FOURCC('d', 'O', 'p', 's'), &clen, 0)) &&
			    (hl = dmx_dops_to_opus_head(cfg, (int)clen, head, sizeof(head))) > 0) {
				int pre;

				dmx_set_extra(d, i, head, hl);
				if (dmx_parse_opus_head(head, hl, &t->channels, &pre) == 0)
					t->codec_delay_us = dmx_rescale(pre, 1000000, 48000);
			}
		} else if (fourcc == FOURCC('a', 'c', '-', '3') || fourcc == FOURCC('e', 'c', '-', '3')) {
			static const int acmod_ch[8] = { 2, 1, 2, 3, 3, 4, 4, 5 };

			dmx_set_name(t, fourcc == FOURCC('a', 'c', '-', '3') ? "AC-3" : "E-AC-3");
			if (fourcc == FOURCC('a', 'c', '-', '3') && clen > 0 &&
			    (cfg = find_deep(e + children, clen, FOURCC('d', 'a', 'c', '3'), &clen, 0)) && clen >= 3) {
				uint32_t v = rb24(cfg);
				int fscod = (int)(v >> 22) & 3, acmod = (int)(v >> 11) & 7, lfe = (int)(v >> 10) & 1;

				t->channels = acmod_ch[acmod] + lfe;
				if (fscod < 3)
					t->sample_rate = fscod == 0 ? 48000 : fscod == 1 ? 44100 : 32000;
			}
		} else if (fourcc == FOURCC('f', 'L', 'a', 'C')) {
			t->codec = MP_ACODEC_FLAC;
			dmx_set_name(t, "FLAC");
			/* dfLa (FLAC in ISOBMFF): version / flags, then metadata blocks, the STREAMINFO first - its 34 bytes are
			   the extradata (as ffmpeg's), its rate and channels the track's (the sample entry's 16.16 rate cannot
			   say 96 kHz) */
			if (clen > 0 && (cfg = find_deep(e + children, clen, FOURCC('d', 'f', 'L', 'a'), &clen, 0)) &&
			    clen >= 4 + 4 + 34 && (cfg[4] & 0x7F) == 0 && rb24(cfg + 5) >= 34) {
				const uint8_t *si = cfg + 8;

				dmx_set_extra(d, i, si, 34);
				if (rb24(si + 10) >> 4)
					t->sample_rate = (int)(rb24(si + 10) >> 4);
				t->channels = ((si[12] >> 1) & 7) + 1;
			}
		} else if (fourcc == FOURCC('a', 'l', 'a', 'c')) {
			dmx_set_name(t, "ALAC");
		} else if (fourcc == FOURCC('.', 'm', 'p', '3')) {
			t->codec = MP_ACODEC_MP3;
			dmx_set_name(t, "MP3");
		} else if (fourcc == FOURCC('s', 'o', 'w', 't') || fourcc == FOURCC('t', 'w', 'o', 's') ||
		           fourcc == FOURCC('l', 'p', 'c', 'm') || fourcc == FOURCC('i', 'p', 'c', 'm') ||
		           fourcc == FOURCC('f', 'p', 'c', 'm') || fourcc == FOURCC('i', 'n', '2', '4') ||
		           fourcc == FOURCC('i', 'n', '3', '2') || fourcc == FOURCC('f', 'l', '3', '2') ||
		           fourcc == FOURCC('r', 'a', 'w', ' ')) {
			dmx_set_name(t, "PCM");
		} else if ((fourcc >> 8) == FOURCC(0, 'd', 't', 's')) {
			dmx_set_name(t, "DTS");
		} else if (fourcc == FOURCC('s', 'a', 'm', 'r')) {
			dmx_set_name(t, "AMR");
		} else if (fourcc == FOURCC('e', 'n', 'c', 'a')) {
			dmx_set_name(t, "DRM (verschlüsselt)");
		}
	} else if (t->type == MP_TRACK_SUBTITLE) {
		dmx_set_name(t, fourcc == FOURCC('t', 'x', '3', 'g') ? "TX3G" : fourcc == FOURCC('w', 'v', 't', 't') ? "WebVTT" :
		             fourcc == FOURCC('s', 't', 'p', 'p') ? "TTML" : fourcc == FOURCC('c', '6', '0', '8') ? "CEA-608" :
		             t->codec_name);
	}
}

/* copies a table of n entries of `per` 32-bit words (from p, the box payload after version / flags + count) */
static uint32_t *words(const uint8_t *p, int64_t avail, uint32_t n, int per)
{
	uint32_t *w;

	if (n == 0 || (int64_t)n * per * 4 > avail)
		return NULL;
	w = dmx_alloc((size_t)n * per * 4);
	if (!w)
		return NULL;
	for (int64_t k = 0; k < (int64_t)n * per; k++)
		w[k] = rb32(p + k * 4);
	return w;
}

static int parse_stbl(mp_demux *d, trk *tk, mp_track *t, const uint8_t *p, int64_t n, int qt)
{
	const uint8_t *cur = p;
	box b;

	while (next(&cur, p + n, &b) == 0) {
		uint32_t cnt;

		if (b.type == FOURCC('s', 't', 's', 'd')) {
			parse_stsd(d, t, b.p, b.size, qt);
			continue;
		}
		if (b.size < 8)
			continue;
		cnt = rb32(b.p + 4);
		switch (b.type) {
		case FOURCC('s', 't', 't', 's'):
			if (!tk->stts && cnt) {
				tk->stts = (stts_e *)words(b.p + 8, b.size - 8, cnt, 2);
				tk->nstts = tk->stts ? cnt : 0;
			}
			break;
		case FOURCC('c', 't', 't', 's'):
			if (!d->probe && !tk->ctts && cnt) {
				tk->ctts = (ctts_e *)words(b.p + 8, b.size - 8, cnt, 2);
				tk->nctts = tk->ctts ? cnt : 0;
			}
			break;
		case FOURCC('s', 't', 's', 'c'):
			if (!d->probe && !tk->stsc && cnt && (int64_t)cnt * 12 <= b.size - 8) {
				tk->stsc = dmx_alloc((size_t)cnt * sizeof(stsc_e));
				if (tk->stsc) {
					for (uint32_t k = 0; k < cnt; k++) {
						tk->stsc[k].first = rb32(b.p + 8 + k * 12);
						tk->stsc[k].spc = rb32(b.p + 12 + k * 12);
					}
					tk->nstsc = cnt;
				}
			}
			break;
		case FOURCC('s', 't', 's', 's'):
			tk->has_stss = cnt != 0;            /* (an empty one: every sample a sync sample, as ffmpeg reads it) */
			if (!d->probe && !tk->stss && cnt) {
				tk->stss = words(b.p + 8, b.size - 8, cnt, 1);
				tk->nstss = tk->stss ? cnt : 0;
			}
			break;
		case FOURCC('s', 't', 'c', 'o'):
		case FOURCC('c', 'o', '6', '4'):
			if (!d->probe && !tk->chunks && cnt) {
				int w = b.type == FOURCC('c', 'o', '6', '4') ? 8 : 4;

				if ((int64_t)cnt * w > b.size - 8)
					break;
				tk->chunks = dmx_alloc((size_t)cnt * 8);
				if (tk->chunks) {
					for (uint32_t k = 0; k < cnt; k++)
						tk->chunks[k] = w == 8 ? rb64(b.p + 8 + (int64_t)k * 8) : rb32(b.p + 8 + (int64_t)k * 4);
					tk->nchunks = cnt;
				}
			}
			break;
		case FOURCC('s', 't', 's', 'z'):
			if (b.size >= 12 && !tk->nsamples) {
				uint32_t fixed = rb32(b.p + 4), count = rb32(b.p + 8);

				tk->size_fixed = fixed;
				tk->nsamples = count;
				if (!fixed && count && !d->probe) {
					tk->sizes = words(b.p + 12, b.size - 12, count, 1);
					if (!tk->sizes)
						tk->nsamples = 0;
				}
			}
			break;
		case FOURCC('s', 't', 'z', '2'):
			if (b.size >= 12 && !tk->nsamples) {
				int fs = b.p[7];
				uint32_t count = rb32(b.p + 8);

				tk->nsamples = count;
				if (d->probe || !count)
					break;
				if ((fs != 4 && fs != 8 && fs != 16) || ((int64_t)count * fs + 7) / 8 > b.size - 12 ||
				    !(tk->sizes = dmx_alloc((size_t)count * 4))) {
					tk->nsamples = 0;
					break;
				}
				for (uint32_t k = 0; k < count; k++) {
					const uint8_t *q = b.p + 12;

					tk->sizes[k] = fs == 16 ? rb16(q + (int64_t)k * 2) : fs == 8 ? q[k] :
					               (k & 1) ? (uint32_t)(q[k / 2] & 15) : (uint32_t)(q[k / 2] >> 4);
				}
			}
			break;
		default:
			break;
		}
	}
	return 0;
}

static void parse_trak(mp_demux *d, mp4 *m, const uint8_t *p, int64_t n, int qt)
{
	box tkhd = { NULL, 0, 0 }, mdia, mdhd, hdlr, minf, stbl, edts, elst;
	uint32_t handler = 0, id = 0, flags = 0;
	int64_t media_time = 0, empty = 0;
	int type;
	mp_track *t;
	trk *tk;

	if (find(p, n, FOURCC('m', 'd', 'i', 'a'), &mdia) < 0 ||
	    find(mdia.p, mdia.size, FOURCC('m', 'd', 'h', 'd'), &mdhd) < 0)
		return;
	if (find(mdia.p, mdia.size, FOURCC('h', 'd', 'l', 'r'), &hdlr) == 0 && hdlr.size >= 12)
		handler = rb32(hdlr.p + 8);
	if (find(p, n, FOURCC('t', 'k', 'h', 'd'), &tkhd) < 0)
		tkhd.size = 0;
	if (tkhd.size >= 24) {
		flags = rb24(tkhd.p + 1);
		id = rb32(tkhd.p + (tkhd.p[0] == 1 ? 20 : 12));
	}
	type = handler == FOURCC('v', 'i', 'd', 'e') ? MP_TRACK_VIDEO :
	       handler == FOURCC('s', 'o', 'u', 'n') ? MP_TRACK_AUDIO :
	       handler == FOURCC('s', 'u', 'b', 't') || handler == FOURCC('s', 'b', 't', 'l') ||
	       handler == FOURCC('t', 'e', 'x', 't') || handler == FOURCC('c', 'l', 'c', 'p') ? MP_TRACK_SUBTITLE :
	       MP_TRACK_OTHER;
	if (m->nt >= DMX_MAX_TRACKS || !(t = dmx_new_track(d, type)))
		return;
	tk = &m->t[m->nt++];
	memset(tk, 0, sizeof(*tk));
	tk->id = id;
	tk->idx = t->index;
	t->is_default = (flags & 1) != 0;
	if (mdhd.size >= 24) {
		char lang[8];

		if (mdhd.p[0] == 1 && mdhd.size >= 36) {
			tk->timescale = rb32(mdhd.p + 20);
			lang_of(rb16(mdhd.p + 32), lang);
		} else {
			tk->timescale = rb32(mdhd.p + 12);
			lang_of(rb16(mdhd.p + 20), lang);
		}
		snprintf(t->language, sizeof(t->language), "%s", lang);
	}
	if (!tk->timescale)
		tk->timescale = 1;
	if (type == MP_TRACK_VIDEO && tkhd.size >= 84) {
		t->width = (int)(rb32(tkhd.p + tkhd.size - 8) >> 16);
		t->height = (int)(rb32(tkhd.p + tkhd.size - 4) >> 16);
	}
	/* the edit list: empty edits in front delay, the first real edit's media_time is where presentation starts */
	if (find(p, n, FOURCC('e', 'd', 't', 's'), &edts) == 0 &&
	    find(edts.p, edts.size, FOURCC('e', 'l', 's', 't'), &elst) == 0 &&
	    elst.size >= 8) {
		int v1 = elst.p[0] == 1, es = v1 ? 20 : 12;
		uint32_t cnt = rb32(elst.p + 4);

		for (uint32_t k = 0; k < cnt && 8 + (int64_t)(k + 1) * es <= elst.size; k++) {
			const uint8_t *e = elst.p + 8 + (int64_t)k * es;
			int64_t seg = v1 ? (int64_t)(rb64(e) & INT64_MAX) : (int64_t)rb32(e);
			int64_t mt = v1 ? (int64_t)rb64(e + 8) : (int64_t)(int32_t)rb32(e + 4);

			if (mt == -1) {
				empty += seg < ((int64_t)1 << 53) ? seg : 0;
				if (empty > ((int64_t)1 << 53))
					empty = (int64_t)1 << 53;
				continue;
			}
			media_time = mt < 0 || mt > ((int64_t)1 << 53) ? 0 : mt;
			break;
		}
		if (empty && m->movie_ts) {
			empty = dmx_rescale(empty, tk->timescale, m->movie_ts);
			if (empty == DMX_NOTS)
				empty = 0;
		}
		tk->shift = media_time - empty;
	}
	if (find(mdia.p, mdia.size, FOURCC('m', 'i', 'n', 'f'), &minf) == 0 &&
	    find(minf.p, minf.size, FOURCC('s', 't', 'b', 'l'), &stbl) == 0)
		parse_stbl(d, tk, t, stbl.p, stbl.size, qt);
	if (type == MP_TRACK_AUDIO && tk->shift > 0 && t->codec != MP_ACODEC_OPUS)
		t->codec_delay_us = dmx_rescale(tk->shift, 1000000, tk->timescale);
	/* the largest negative composition offset: dts moves back by it */
	for (uint32_t k = 0; k < tk->nctts; k++)
		if (tk->ctts[k].count && -(int64_t)tk->ctts[k].off > tk->dts_shift)
			tk->dts_shift = -(int64_t)tk->ctts[k].off;
	/* frame rate from the decoding times (the first 4096 runs of stts) */
	if (type == MP_TRACK_VIDEO && tk->nstts) {
		int64_t dl[64], cn[64];
		int n = 0;

		for (uint32_t k = 0; k < tk->nstts && k < 4096; k++) {
			dl[n] = tk->stts[k].delta;
			cn[n] = tk->stts[k].count;
			if (++n == 64) {
				/* (merge equal durations so that the 64 slots hold the distinct ones) */
				int w = 0;

				for (int i = 0; i < n; i++) {
					int j;

					for (j = 0; j < w && dl[j] != dl[i]; j++)
						;
					if (j < w)
						cn[j] += cn[i];
					else {
						dl[w] = dl[i];
						cn[w++] = cn[i];
					}
				}
				n = w;
				if (n >= 60)
					break;
			}
		}
		dmx_fps_runs(dl, cn, n, 1, tk->timescale, &t->fps_num, &t->fps_den);
	}
}

static void parse_title(mp_demux *d, const uint8_t *p, int64_t n)
{
	box udta, meta, ilst, nam, data;

	if (find(p, n, FOURCC('u', 'd', 't', 'a'), &udta) < 0)
		return;
	if (find(udta.p, udta.size, FOURCC('m', 'e', 't', 'a'), &meta) == 0 && meta.size > 4) {
		/* (an ISO meta box has version / flags; QuickTime's has none) */
		const uint8_t *mp = meta.p + 4;
		int64_t ms = meta.size - 4;

		if (meta.size >= 8 && rb32(meta.p + 4) == FOURCC('h', 'd', 'l', 'r')) {
			mp = meta.p;
			ms = meta.size;
		}
		if (find(mp, ms, FOURCC('i', 'l', 's', 't'), &ilst) == 0 &&
		    find(ilst.p, ilst.size, FOURCC(0xA9, 'n', 'a', 'm'), &nam) == 0 &&
		    find(nam.p, nam.size, FOURCC('d', 'a', 't', 'a'), &data) == 0 && data.size > 8) {
			int64_t l = data.size - 8 < (int64_t)sizeof(d->title) - 1 ? data.size - 8 : (int64_t)sizeof(d->title) - 1;

			memcpy(d->title, data.p + 8, (size_t)l);
			d->title[l] = 0;
			return;
		}
	}
	if (find(udta.p, udta.size, FOURCC(0xA9, 'n', 'a', 'm'), &nam) == 0 && nam.size > 4) {
		int64_t l = rb16(nam.p);

		if (l > nam.size - 4)
			l = nam.size - 4;
		if (l > (int64_t)sizeof(d->title) - 1)
			l = sizeof(d->title) - 1;
		memcpy(d->title, nam.p + 4, (size_t)l);
		d->title[l] = 0;
	}
}

/* the tags: moov/udta/meta/ilst (iTunes metadata: the data atoms of (c)nam (c)ART (c)alb (c)day trkn) and QuickTime's
   user data text atoms ((c)nam ... in udta: a 16-bit length, a 16-bit language, the text) */
static void parse_tags(mp_demux *d, const uint8_t *p, int64_t n)
{
	static const struct { uint32_t type; int key; } map[] = {
		{ FOURCC(0xA9, 'n', 'a', 'm'), DMX_TAG_TITLE }, { FOURCC(0xA9, 'A', 'R', 'T'), DMX_TAG_ARTIST },
		{ FOURCC(0xA9, 'a', 'l', 'b'), DMX_TAG_ALBUM }, { FOURCC(0xA9, 'd', 'a', 'y'), DMX_TAG_DATE },
		{ FOURCC('t', 'r', 'k', 'n'), DMX_TAG_TRACK },
	};
	box udta, meta, ilst, it, data;
	const uint8_t *cur;

	if (find(p, n, FOURCC('u', 'd', 't', 'a'), &udta) < 0)
		return;
	if (find(udta.p, udta.size, FOURCC('m', 'e', 't', 'a'), &meta) == 0 && meta.size > 4) {
		/* (an ISO meta box has version / flags; QuickTime's has none) */
		const uint8_t *mp = meta.p + 4;
		int64_t ms = meta.size - 4;

		if (meta.size >= 8 && rb32(meta.p + 4) == FOURCC('h', 'd', 'l', 'r')) {
			mp = meta.p;
			ms = meta.size;
		}
		if (find(mp, ms, FOURCC('i', 'l', 's', 't'), &ilst) == 0)
			for (cur = ilst.p; next(&cur, ilst.p + ilst.size, &it) == 0;) {
				int key = -1;

				for (size_t k = 0; k < sizeof(map) / sizeof(map[0]); k++)
					if (map[k].type == it.type)
						key = map[k].key;
				if (key < 0 || find(it.p, it.size, FOURCC('d', 'a', 't', 'a'), &data) < 0 || data.size < 8)
					continue;
				if (key == DMX_TAG_TRACK) {
					/* (binary: 2 bytes, the track, the count of tracks, 2 bytes - "3" or "3/12" as ffmpeg says) */
					char b[16];
					int tr, tot;

					if (data.size < 12)
						continue;
					tr = (int16_t)rb16(data.p + 10);
					tot = data.size >= 14 ? (int16_t)rb16(data.p + 12) : 0;
					if (tot)
						snprintf(b, sizeof(b), "%d/%d", tr, tot);
					else
						snprintf(b, sizeof(b), "%d", tr);
					dmx_tag_set(d, key, (const uint8_t *)b, (int64_t)strlen(b), DMX_TXT_UTF8, 2);
				} else {
					/* data: version, a 24-bit type (1 UTF-8, 2 UTF-16), a locale, the value */
					dmx_tag_set(d, key, data.p + 8, data.size - 8, rb24(data.p + 1) == 2 ? DMX_TXT_UTF16BE :
					            DMX_TXT_TEXT, 2);
				}
			}
	}
	for (cur = udta.p; next(&cur, udta.p + udta.size, &it) == 0;) {
		int64_t l;

		for (size_t k = 0; k < sizeof(map) / sizeof(map[0]) - 1; k++)
			if (map[k].type == it.type && it.size > 4) {
				l = rb16(it.p);
				if (l > it.size - 4)
					l = it.size - 4;
				dmx_tag_set(d, map[k].key, it.p + 4, l, DMX_TXT_TEXT, 1);
			}
	}
}

static int parse_moov(mp_demux *d, mp4 *m, const uint8_t *p, int64_t n, int qt)
{
	const uint8_t *cur = p;
	box b, mvhd, mvex;

	if (find(p, n, FOURCC('m', 'v', 'h', 'd'), &mvhd) == 0 && mvhd.size >= 20) {
		if (mvhd.p[0] == 1 && mvhd.size >= 32) {
			m->movie_ts = rb32(mvhd.p + 20);
			m->movie_dur = (int64_t)(rb64(mvhd.p + 24) & INT64_MAX);
		} else {
			m->movie_ts = rb32(mvhd.p + 12);
			m->movie_dur = rb32(mvhd.p + 16);
		}
		if (m->movie_dur == 0xFFFFFFFF || m->movie_dur == INT64_MAX)
			m->movie_dur = 0;
	}
	while (next(&cur, p + n, &b) == 0)
		if (b.type == FOURCC('t', 'r', 'a', 'k'))
			parse_trak(d, m, b.p, b.size, qt);
	if (find(p, n, FOURCC('m', 'v', 'e', 'x'), &mvex) == 0) {
		const uint8_t *c2 = mvex.p;
		box e;

		m->fragmented = 1;
		while (next(&c2, mvex.p + mvex.size, &e) == 0) {
			if (e.type == FOURCC('t', 'r', 'e', 'x') && e.size >= 24) {
				uint32_t id = rb32(e.p + 4);

				for (int k = 0; k < m->nt; k++)
					if (m->t[k].id == id) {
						m->t[k].trex_dur = rb32(e.p + 12);
						m->t[k].trex_size = rb32(e.p + 16);
						m->t[k].trex_flags = rb32(e.p + 20);
					}
			} else if (e.type == FOURCC('m', 'e', 'h', 'd') && e.size >= 8) {
				m->frag_dur = e.p[0] == 1 && e.size >= 12 ? (int64_t)(rb64(e.p + 4) & INT64_MAX) : rb32(e.p + 4);
			}
		}
	}
	parse_title(d, p, n);
	parse_tags(d, p, n);
	return 0;
}

/* ---- the sample cursor ----------------------------------------------------------------------------------------- */
static uint32_t ssize(const trk *t, uint32_t s)
{
	return t->sizes ? t->sizes[s] : t->size_fixed;
}

/* sets the chunk fields for t->chunk (skipping chunks without samples) */
static void chunk_enter(trk *t)
{
	for (;;) {
		if (t->chunk >= t->nchunks || !t->nstsc) {
			t->done = 1;
			return;
		}
		while (t->stsc_i + 1 < t->nstsc && t->chunk + 1 >= t->stsc[t->stsc_i + 1].first)
			t->stsc_i++;
		t->chunk_n = t->stsc[t->stsc_i].spc;
		t->in_chunk = 0;
		t->off = t->chunks[t->chunk];
		if (t->chunk_n)
			return;
		t->chunk++;
	}
}

static void cur_reset(trk *t)
{
	t->s = t->chunk = t->stsc_i = t->stts_i = t->ctts_i = t->stss_i = 0;
	t->dts = 0;
	t->done = t->nsamples == 0 || !t->nchunks || !t->nstsc || !t->nstts || (!t->sizes && !t->size_fixed);
	t->stts_left = t->nstts ? t->stts[0].count : 0;
	t->ctts_left = t->nctts ? t->ctts[0].count : 0;
	while (t->stts_i + 1 < t->nstts && !t->stts_left)
		t->stts_left = t->stts[++t->stts_i].count;
	while (t->ctts_i + 1 < t->nctts && !t->ctts_left)
		t->ctts_left = t->ctts[++t->ctts_i].count;
	if (!t->done)
		chunk_enter(t);
}

static void cur_next(trk *t)
{
	t->off += ssize(t, t->s);
	t->s++;
	if (t->s >= t->nsamples) {
		t->done = 1;
		return;
	}
	if (++t->in_chunk >= t->chunk_n) {
		t->chunk++;
		chunk_enter(t);
	}
	if (t->nstts) {
		t->dts += t->stts[t->stts_i].delta;
		if (t->stts_left)
			t->stts_left--;
		while (!t->stts_left && t->stts_i + 1 < t->nstts)
			t->stts_left = t->stts[++t->stts_i].count;
	}
	if (t->nctts) {
		if (t->ctts_left)
			t->ctts_left--;
		while (!t->ctts_left && t->ctts_i + 1 < t->nctts)
			t->ctts_left = t->ctts[++t->ctts_i].count;
	}
}

static int32_t cur_cto(const trk *t)
{
	return t->nctts && t->ctts_left ? t->ctts[t->ctts_i].off : 0;
}

static int cur_key(trk *t)
{
	if (!t->has_stss)
		return 1;
	while (t->stss_i < t->nstss && t->stss[t->stss_i] < t->s + 1)
		t->stss_i++;
	return t->stss_i < t->nstss && t->stss[t->stss_i] == t->s + 1;
}

static int64_t to_us(const trk *t, int64_t ticks)
{
	return dmx_rescale(ticks, 1000000, t->timescale);
}

static void cur_seek(trk *t, uint32_t n)
{
	cur_reset(t);
	while (!t->done && t->s < n)
		cur_next(t);
}

/* ---- fragments ------------------------------------------------------------------------------------------------- */
static trk *trk_by_id(mp4 *m, uint32_t id)
{
	for (int k = 0; k < m->nt; k++)
		if (m->t[k].id == id)
			return &m->t[k];
	return NULL;
}

static int fs_cmp(const void *a, const void *b)
{
	const fsample *x = a, *y = b;

	return x->off < y->off ? -1 : x->off > y->off;
}

/* parses the moof at pos (size bytes) into m->fs: the samples of tracks with want[] set (all if want is NULL), by
   file offset; returns 0, -1 */
static int parse_moof(mp_demux *d, mp4 *m, int64_t pos, int64_t size, const int *want)
{
	const uint8_t *cur, *end;
	box traf;
	int64_t prev_end = pos;
	int first = 1;

	m->nfs = m->fs_i = 0;
	if (size < 8 || size > MOOF_MAX || pos + size > d->io.size)
		return -1;
	if (dmx_grow((void **)&m->moof, &m->moof_cap, size, 1) < 0)
		return -1;
	dmx_seek(&d->io, pos);
	if (dmx_readx(&d->io, m->moof, size) < 0)
		return -1;
	cur = m->moof + 8;
	end = m->moof + size;
	if (rb32(m->moof) == 1)
		cur += 8;
	while (next(&cur, end, &traf) == 0) {
		box tfhd, b;
		const uint8_t *c2;
		uint32_t fl, id;
		int64_t base, data, dts = DMX_NOTS;
		uint32_t def_dur, def_size, def_flags;
		trk *t;
		int use;

		if (traf.type != FOURCC('t', 'r', 'a', 'f') || find(traf.p, traf.size, FOURCC('t', 'f', 'h', 'd'), &tfhd) < 0 ||
		    tfhd.size < 8)
			continue;
		fl = rb24(tfhd.p + 1);
		id = rb32(tfhd.p + 4);
		t = trk_by_id(m, id);
		if (!t)
			continue;
		def_dur = t->trex_dur;
		def_size = t->trex_size;
		def_flags = t->trex_flags;
		{
			int64_t q = 8;

			base = (fl & 0x20000) || first ? pos : prev_end;
			if (fl & 1) {
				if (q + 8 > tfhd.size)
					continue;
				base = (int64_t)(rb64(tfhd.p + q) & INT64_MAX);
				if (base > d->io.size)
					base = d->io.size;              /* (samples there are beyond the file: dropped when read) */
				q += 8;
			}
			if (fl & 2)
				q += 4;
			if (fl & 8) {
				if (q + 4 > tfhd.size)
					continue;
				def_dur = rb32(tfhd.p + q);
				q += 4;
			}
			if (fl & 0x10) {
				if (q + 4 > tfhd.size)
					continue;
				def_size = rb32(tfhd.p + q);
				q += 4;
			}
			if (fl & 0x20) {
				if (q + 4 > tfhd.size)
					continue;
				def_flags = rb32(tfhd.p + q);
			}
		}
		first = 0;
		if (find(traf.p, traf.size, FOURCC('t', 'f', 'd', 't'), &b) == 0 && b.size >= 8)
			dts = b.p[0] == 1 && b.size >= 12 ? (int64_t)(rb64(b.p + 4) & (INT64_MAX >> 1)) : (int64_t)rb32(b.p + 4);
		if (dts == DMX_NOTS)
			dts = t->frag_dts;                  /* (no tfdt: on from where the track's last fragment ended) */
		use = t->idx >= 0 && (!want || want[t->idx]);
		data = base;
		c2 = traf.p;
		while (next(&c2, traf.p + traf.size, &b) == 0) {
			uint32_t tf, cnt;
			int64_t q = 8;
			uint32_t first_flags = 0;
			int have_first = 0;

			if (b.type != FOURCC('t', 'r', 'u', 'n') || b.size < 8)
				continue;
			tf = rb24(b.p + 1);
			cnt = rb32(b.p + 4);
			if (tf & 1) {
				if (q + 4 > b.size)
					break;
				data = base + (int32_t)rb32(b.p + q);
				q += 4;
			}
			if (tf & 4) {
				if (q + 4 > b.size)
					break;
				first_flags = rb32(b.p + q);
				have_first = 1;
				q += 4;
			}
			{
				int per = ((tf & 0x100) != 0) + ((tf & 0x200) != 0) + ((tf & 0x400) != 0) + ((tf & 0x800) != 0);

				if ((int64_t)cnt * per * 4 > b.size - q)
					break;
				if (use && dmx_grow((void **)&m->fs, &m->fs_cap, m->nfs + cnt, sizeof(fsample)) < 0)
					return -1;
			}
			for (uint32_t k = 0; k < cnt; k++) {
				uint32_t dur = def_dur, sz = def_size, sf = def_flags;
				int32_t cto = 0;

				if (tf & 0x100) {
					dur = rb32(b.p + q);
					q += 4;
				}
				if (tf & 0x200) {
					sz = rb32(b.p + q);
					q += 4;
				}
				if (tf & 0x400) {
					sf = rb32(b.p + q);
					q += 4;
				}
				if (tf & 0x800) {
					cto = (int32_t)rb32(b.p + q);
					q += 4;
				}
				if (k == 0 && have_first)
					sf = first_flags;
				if (use) {
					fsample *f = &m->fs[m->nfs++];

					f->t = (int)(t - m->t);
					f->size = sz;
					f->off = (uint64_t)data;
					f->dts = dts;
					f->cto = cto;
					f->dur = dur;
					f->key = !(sf & 0x01010000);    /* not sample_is_non_sync, not depends_on == 1 */
				}
				data += sz;
				if (dts != DMX_NOTS)
					dts += dur;
			}
		}
		prev_end = data;
		t->frag_dts = dts;
	}
	qsort(m->fs, (size_t)m->nfs, sizeof(fsample), fs_cmp);
	return 0;
}

/* the next moof from m->next_box on: its position and size, -1 at the end */
static int find_moof(mp_demux *d, mp4 *m, int64_t *pos, int64_t *size)
{
	dmx_io *io = &d->io;
	int64_t p = m->next_box;

	while (p + 8 <= io->size) {
		uint8_t h[16];
		int64_t sz;
		uint32_t type;

		int64_t got;

		dmx_seek(io, p);
		got = dmx_read(io, h, 16);
		if (got < 8)
			return -1;
		sz = rb32(h);
		type = rb32(h + 4);
		if (sz == 1) {
			if (got < 16)
				return -1;
			sz = (int64_t)(rb64(h + 8) & INT64_MAX);
		}
		else if (sz == 0)
			sz = io->size - p;
		if (sz < 8)
			return -1;
		if (type == FOURCC('m', 'o', 'o', 'f')) {
			*pos = p;
			*size = sz;
			m->next_box = p + sz;
			return 0;
		}
		if (sz > io->size - p)
			return -1;                          /* (a box past the file's end: no moof after it) */
		p += sz;
	}
	return -1;
}

/* ---- reading --------------------------------------------------------------------------------------------------- */
static int emit(mp_demux *d, trk *t, uint64_t off, uint32_t size, int64_t dts, int32_t cto, uint32_t dur, int key,
                mp_packet *p)
{
	uint8_t *pk;

	if (off > (uint64_t)d->io.size || size > (uint64_t)d->io.size - off)
		return 0;                              /* (beyond the file: a cut file ends here) */
	pk = dmx_pkt_room(d, size);
	if (!pk)
		return -1;
	dmx_seek(&d->io, (int64_t)off);
	if (dmx_readx(&d->io, pk, size) < 0)
		return d->io.err ? dmx_fail(d, "MP4: Lesefehler") : 0;
	p->track = t->idx;
	p->data = pk;
	p->size = (int)size;
	p->pos = (int64_t)off;
	p->key = key;
	if (dts != DMX_NOTS) {
		p->pts_us = to_us(t, dts + cto - t->shift);
		p->dts_us = to_us(t, dts - t->shift - t->dts_shift);
	}
	p->duration_us = to_us(t, dur);
	return 1;
}

static int read_moov_sample(mp_demux *d, mp4 *m, mp_packet *p)
{
	trk *best = NULL;
	int64_t best_us = 0;

	for (int k = 0; k < m->nt; k++) {
		trk *t = &m->t[k];
		int64_t us;

		if (t->done || t->idx < 0 || !d->enabled[t->idx])
			continue;
		us = to_us(t, t->dts - t->shift);
		if (!best) {
			best = t;
			best_us = us;
			continue;
		}
		{
			uint64_t diff = us > best_us ? (uint64_t)us - (uint64_t)best_us : (uint64_t)best_us - (uint64_t)us;

			if ((diff <= 1000000 && t->off < best->off) || (diff > 1000000 && us < best_us)) {
				best = t;
				best_us = us;
			}
		}
	}
	if (!best)
		return 0;
	m->started = 1;
	m->now_us = best_us;
	{
		trk *t = best;
		uint32_t dur = t->nstts ? t->stts[t->stts_i].delta : 0;
		int r = emit(d, t, t->off, ssize(t, t->s), t->dts, cur_cto(t), dur, cur_key(t), p);

		if (r == 0) {
			t->done = 1;                       /* (this track's samples run past the file's end) */
			return read_moov_sample(d, m, p);
		}
		cur_next(t);                           /* (also after an error: the next read goes on with the next one) */
		if (t->dts > ((int64_t)1 << 62))
			t->done = 1;
		return r;
	}
}

static int mp4_read(mp_demux *d, mp_packet *p)
{
	mp4 *m = d->priv;

	if (!m->in_frags) {
		int r = read_moov_sample(d, m, p);

		if (r != 0)
			return r;
		if (!m->fragmented || m->first_moof < 0)
			return 0;
		m->in_frags = 1;
		m->next_box = m->first_moof;
		m->nfs = m->fs_i = 0;
	}
	for (;;) {
		while (m->fs_i < m->nfs) {
			fsample *f = &m->fs[m->fs_i++];
			trk *t = &m->t[f->t];
			int r;

			if (t->idx < 0 || !d->enabled[t->idx])
				continue;
			r = emit(d, t, f->off, f->size, f->dts, f->cto, f->dur, f->key, p);
			if (r != 0)
				return r;
		}
		{
			int64_t pos, size;

			if (find_moof(d, m, &pos, &size) < 0)
				return 0;
			if (parse_moof(d, m, pos, size, d->enabled) < 0) {
				if (d->io.err)
					return dmx_fail(d, "%s: Lesefehler", d->format);
				m->nfs = m->fs_i = 0;          /* (a broken fragment: on with the next one) */
			}
		}
	}
}

/* ---- seeking --------------------------------------------------------------------------------------------------- */
/* the moov samples of t: the last key sample with pts at or before target (us), else the first key sample; its
   index or -1, its pts. (A sample after the target ends the search once one is found: an IRAP / key frame never
   comes after a picture it precedes in presentation.) */
static int64_t moov_key(trk *t, int64_t target, int64_t *pts)
{
	int64_t best = -1;

	cur_reset(t);
	while (!t->done) {
		int key = cur_key(t);
		int64_t us = to_us(t, t->dts + cur_cto(t) - t->shift);

		if (us != DMX_NOTS && us > target && best >= 0)
			break;
		if (key && us != DMX_NOTS) {
			best = t->s;
			*pts = us;
			if (us > target)
				break;                          /* (the first key frame comes after the target) */
		}
		cur_next(t);
	}
	return best;
}

/* positions the other enabled tracks' moov cursors at their last sample at or before us */
/* positions t's cursor at its last sample with pts at or before us (its first when there is none) */
static void align_track(trk *t, int64_t us)
{
	uint32_t n = 0;

	cur_reset(t);
	while (!t->done) {
		int64_t s = to_us(t, t->dts + cur_cto(t) - t->shift);

		if (s != DMX_NOTS && s > us)
			break;
		n = t->s;
		cur_next(t);
	}
	cur_seek(t, n);
}

static void moov_align(mp_demux *d, mp4 *m, trk *main, int64_t us)
{
	for (int k = 0; k < m->nt; k++) {
		trk *t = &m->t[k];

		if (t == main || t->idx < 0)
			continue;
		cur_reset(t);
		if (d->enabled[t->idx])
			align_track(t, us);
	}
}

/* a track switched on while reading: its samples from the time reached on (a fragment's from the next fragment) */
static void mp4_enable(mp_demux *d, int track)
{
	mp4 *m = d->priv;

	if (!m->started || m->in_frags)
		return;
	for (int k = 0; k < m->nt; k++)
		if (m->t[k].idx == track)
			align_track(&m->t[k], m->now_us);
}

static int seek_moov(mp_demux *d, mp4 *m, trk *t, int64_t target)
{
	int64_t pts = 0, s = t->nsamples ? moov_key(t, target, &pts) : -1;

	if (s < 0)
		return -1;
	cur_seek(t, (uint32_t)s);
	moov_align(d, m, t, pts);
	m->in_frags = 0;
	m->nfs = m->fs_i = 0;
	m->next_box = m->first_moof;
	m->started = 1;
	m->now_us = pts;
	return 0;
}

/* scans the moofs from `from` on (the track's samples only): the last key sample at or before target, else the first
   key sample after it; stops at the first sample after the target once it has one. *le: the candidate is at or
   before the target */
static void scan_frags(mp_demux *d, mp4 *m, trk *t, int64_t from, int64_t target, int64_t *cpos, int64_t *csize,
                       uint64_t *coff, int *le)
{
	int64_t fpos, fsize;

	*cpos = -1;
	*le = 0;
	m->next_box = from;
	for (;;) {
		int want[DMX_MAX_TRACKS] = { 0 };

		want[t->idx] = 1;
		if (find_moof(d, m, &fpos, &fsize) < 0 || parse_moof(d, m, fpos, fsize, want) < 0)
			return;
		for (int64_t i = 0; i < m->nfs; i++) {
			fsample *f = &m->fs[i];
			int64_t us = f->dts == DMX_NOTS ? DMX_NOTS : to_us(t, f->dts + f->cto - t->shift);

			if (us == DMX_NOTS)
				continue;
			if (us > target && (*cpos >= 0 || f->key)) {
				if (*cpos < 0) {                       /* (the first key frame comes after the target) */
					*cpos = fpos;
					*csize = fsize;
					*coff = f->off;
				}
				return;
			}
			if (f->key) {
				*cpos = fpos;
				*csize = fsize;
				*coff = f->off;
				*le = 1;
			}
		}
	}
}

static int mp4_seek(mp_demux *d, int64_t target)
{
	mp4 *m = d->priv;
	int ti = dmx_seek_track(d);
	trk *t = NULL;
	int64_t k = -1, step = 1, cand_pos = -1, cand_size = 0;
	uint64_t cand_off = 0;
	int any = 1, le = 0;

	for (int i = 0; i < m->nt; i++)
		if (m->t[i].idx == ti)
			t = &m->t[i];
	if (!t)
		return -1;
	if (!m->fragmented || m->first_moof < 0)
		return seek_moov(d, m, t, target) == 0 ? 0 : dmx_fail(d, "%s: kein Schlüsselbild zum Springen", d->format);
	if (m->nix == 0)
		return -1;
	/* fragments: the scan starts at the moof of the last index entry (of the track, else of any) at or before the
	   target; index entries need not be key frames (ffmpeg's tfra lists every fragment): when that stretch has no
	   key frame at or before the target, the scan starts 1, 2, 4 ... entries further back, at last at the first moof */
	for (int64_t i = 0; i < m->nix && any; i++)
		if (m->ix[i].track == t->id)
			any = 0;
	for (int64_t i = m->nix - 1; i >= 0 && k < 0; i--)
		if ((any || m->ix[i].track == t->id) && m->ix[i].us <= target)
			k = i;
	for (;;) {
		int64_t from = k >= 0 && m->ix[k].moof >= m->first_moof ? m->ix[k].moof : m->first_moof;

		scan_frags(d, m, t, from, target, &cand_pos, &cand_size, &cand_off, &le);
		if (le || k < 0)
			break;
		for (int64_t n = 0; n < step && k >= 0;) {
			k--;
			if (k >= 0 && (any || m->ix[k].track == t->id))
				n++;
		}
		step *= 2;
	}
	/* the moov's own samples come before every fragment: their key frame serves when the fragments have none at or
	   before the target (theirs at or before it, else their first: the first of the file) */
	if (!le && t->nsamples) {
		int64_t pts;

		if (moov_key(t, target, &pts) >= 0)
			return seek_moov(d, m, t, target);
	}
	if (cand_pos < 0)
		return dmx_fail(d, "%s: kein Schlüsselbild zum Springen", d->format);
	/* the moof of the key sample with every enabled track; its samples before the key sample's offset dropped */
	if (parse_moof(d, m, cand_pos, cand_size, d->enabled) < 0)
		return dmx_fail(d, "%s: Fragment nicht lesbar", d->format);
	m->fs_i = 0;
	while (m->fs_i < m->nfs && m->fs[m->fs_i].off < cand_off)
		m->fs_i++;
	m->next_box = cand_pos + cand_size;
	for (int i = 0; i < m->nt; i++)
		m->t[i].done = 1;
	m->in_frags = 1;
	return 0;
}

/* ---- fragment indexes ------------------------------------------------------------------------------------------ */
static void add_ix(mp4 *m, uint32_t track, int64_t us, int64_t moof)
{
	if (us == DMX_NOTS || moof < 0 || dmx_grow((void **)&m->ix, &m->ix_cap, m->nix + 1, sizeof(fidx)) < 0)
		return;
	m->ix[m->nix].track = track;
	m->ix[m->nix].us = us;
	m->ix[m->nix].moof = moof;
	m->nix++;
}

static void parse_mfra(mp_demux *d, mp4 *m)
{
	uint8_t tail[16], *buf;
	int64_t size, at;
	const uint8_t *cur;
	box b;

	if (d->io.size < 16)
		return;
	dmx_seek(&d->io, d->io.size - 16);
	if (dmx_readx(&d->io, tail, 16) < 0 || rb32(tail + 4) != FOURCC('m', 'f', 'r', 'o'))
		return;
	size = rb32(tail + 12);
	at = d->io.size - size;
	if (size < 16 || size > MOOF_MAX || at < 0)
		return;
	buf = dmx_alloc((size_t)size);
	if (!buf)
		return;
	dmx_seek(&d->io, at);
	if (dmx_readx(&d->io, buf, size) < 0 || rb32(buf + 4) != FOURCC('m', 'f', 'r', 'a')) {
		dmx_free(buf);
		return;
	}
	cur = buf + 8;
	while (next(&cur, buf + size, &b) == 0) {
		uint32_t id, cnt, lens;
		int v1, ts, ms, tr, sn, es;
		trk *t;
		const uint8_t *e;

		if (b.type != FOURCC('t', 'f', 'r', 'a') || b.size < 16)
			continue;
		v1 = b.p[0] == 1;
		id = rb32(b.p + 4);
		lens = rb32(b.p + 8);
		cnt = rb32(b.p + 12);
		t = trk_by_id(m, id);
		if (!t)
			continue;
		ts = v1 ? 8 : 4;
		ms = v1 ? 8 : 4;
		tr = (int)((lens >> 4) & 3) + 1;
		sn = (int)((lens >> 2) & 3) + 1;
		es = ts + ms + tr + sn + (int)(lens & 3) + 1;
		e = b.p + 16;
		for (uint32_t k = 0; k < cnt && (int64_t)(k + 1) * es <= b.size - 16; k++, e += es) {
			int64_t time = v1 ? (int64_t)(rb64(e) & INT64_MAX) : rb32(e);
			int64_t moof = v1 ? (int64_t)(rb64(e + ts) & INT64_MAX) : rb32(e + ts);

			add_ix(m, id, to_us(t, time - t->shift), moof);
		}
	}
	dmx_free(buf);
}

/* a sidx at pos (its whole box in b, payload): its references as index entries */
static void parse_sidx(mp4 *m, const uint8_t *p, int64_t n, int64_t box_end)
{
	uint32_t id, scale, cnt;
	int64_t ept, off, q, sh;
	trk *t;

	if (n < 24)
		return;
	id = rb32(p + 4);
	scale = rb32(p + 8);
	if (p[0] == 1) {
		if (n < 32)
			return;
		ept = (int64_t)(rb64(p + 12) & (INT64_MAX >> 1));
		off = (int64_t)(rb64(p + 20) & (INT64_MAX >> 1));
		q = 28;
	} else {
		ept = rb32(p + 12);
		off = rb32(p + 16);
		q = 20;
	}
	cnt = rb16(p + q + 2);
	q += 4;
	t = trk_by_id(m, id);
	if (!t || !scale)
		return;
	sh = dmx_rescale(t->shift, scale, t->timescale);
	if (sh == DMX_NOTS)
		sh = 0;
	off += box_end;
	for (uint32_t k = 0; k < cnt && q + 12 <= n; k++, q += 12) {
		uint32_t ref = rb32(p + q), dur = rb32(p + q + 4);

		if (!(ref & 0x80000000u))
			add_ix(m, id, dmx_rescale(ept - sh, 1000000, scale), off);
		off += ref & 0x7FFFFFFF;
		ept += dur;
	}
}

/* ---- the end of a fragmented file ------------------------------------------------------------------------------ */
/* the last moof of the file: by mfra's last entry, else by looking back from the file's end (the last 4 MB) for a
   moof header whose box ends where an mdat (or the file) begins; 0 with its position and size, -1 */
static int last_moof(mp_demux *d, mp4 *m, int64_t *pos, int64_t *size)
{
	dmx_io *io = &d->io;
	int64_t best = -1, from = io->size > (4 << 20) ? io->size - (4 << 20) : 0;
	uint8_t h[16];

	for (int64_t i = 0; i < m->nix; i++)
		if (m->ix[i].moof > best)
			best = m->ix[i].moof;
	if (best >= 0) {
		dmx_seek(io, best);
		if (dmx_readx(io, h, 8) == 0 && rb32(h + 4) == FOURCC('m', 'o', 'o', 'f') && rb32(h) >= 8) {
			*pos = best;
			*size = rb32(h);
			return 0;
		}
	}
	/* backwards in steps of a block: a 'moof' type whose size fits and is followed by mdat / the end */
	for (int64_t at = io->size; at > from;) {
		int64_t start = at - 65536 > from ? at - 65536 : from;
		int got;
		const uint8_t *p;

		dmx_seek(io, start);
		p = dmx_peek(io, (int)(at - start + 8 < 65536 + 8 ? at - start + 8 : 65536 + 8), &got);
		for (int k = got - 8; k >= 4; k--) {
			int64_t sz;

			if (p[k] != 'm' || p[k + 1] != 'o' || p[k + 2] != 'o' || p[k + 3] != 'f')
				continue;
			sz = rb32(p + k - 4);
			if (sz < 16 || start + k - 4 + sz > io->size)
				continue;
			if (start + k - 4 + sz < io->size) {
				dmx_seek(io, start + k - 4 + sz);
				if (dmx_readx(io, h, 8) < 0 || rb32(h + 4) != FOURCC('m', 'd', 'a', 't'))
					continue;
			}
			*pos = start + k - 4;
			*size = sz;
			return 0;
		}
		at = start;
	}
	return -1;
}

/* the presentation end (us) of the fragments: the latest pts + duration in the last moof; 0 when unknown */
static int64_t frags_end(mp_demux *d, mp4 *m)
{
	int64_t pos, size, end = 0;

	if (last_moof(d, m, &pos, &size) < 0 || parse_moof(d, m, pos, size, NULL) < 0)
		return 0;
	for (int64_t i = 0; i < m->nfs; i++) {
		fsample *f = &m->fs[i];
		trk *t = &m->t[f->t];
		int64_t us;

		if (f->dts == DMX_NOTS)
			continue;
		us = to_us(t, f->dts + f->cto + f->dur - t->shift);
		if (us != DMX_NOTS && us > end)
			end = us;
	}
	m->nfs = m->fs_i = 0;
	for (int k = 0; k < m->nt; k++)
		m->t[k].frag_dts = 0;
	return end;
}

/* ---- open / close ---------------------------------------------------------------------------------------------- */
static void mp4_close(mp_demux *d)
{
	mp4 *m = d->priv;

	if (!m)
		return;
	for (int k = 0; k < m->nt; k++) {
		trk *t = &m->t[k];

		dmx_free(t->sizes);
		dmx_free(t->chunks);
		dmx_free(t->stsc);
		dmx_free(t->stts);
		dmx_free(t->ctts);
		dmx_free(t->stss);
	}
	dmx_free(m->fs);
	dmx_free(m->ix);
	dmx_free(m->moof);
	dmx_free(m);
	d->priv = NULL;
}

static const dmx_ops mp4_ops = { mp4_read, mp4_seek, mp4_close, mp4_enable };

int dmx_mp4_open(mp_demux *d)
{
	dmx_io *io = &d->io;
	mp4 *m = dmx_zalloc(sizeof(*m));
	int64_t pos = 0, moov_pos = -1, moov_size = 0, moov_hdr = 8;
	int qt = 0, have_ftyp = 0;

	if (!m)
		return dmx_fail(d, "zu wenig Speicher");
	d->priv = m;
	d->ops = &mp4_ops;
	m->first_moof = -1;
	snprintf(d->format, sizeof(d->format), "MP4");
	/* the top-level boxes */
	while (pos + 8 <= io->size) {
		uint8_t h[16];
		int64_t sz, got;
		uint32_t type;
		int hdr = 8;

		dmx_seek(io, pos);
		got = dmx_read(io, h, 16);
		if (got < 8)
			break;
		sz = rb32(h);
		type = rb32(h + 4);
		if (sz == 1) {
			if (got < 16)
				break;
			sz = (int64_t)(rb64(h + 8) & INT64_MAX);
			hdr = 16;
		} else if (sz == 0) {
			sz = io->size - pos;
		}
		if (sz < hdr)
			break;
		if (type == FOURCC('f', 't', 'y', 'p') && !have_ftyp) {
			have_ftyp = 1;
			if (got >= 12 && rb32(h + 8) == FOURCC('q', 't', ' ', ' ')) {
				qt = 1;
				snprintf(d->format, sizeof(d->format), "QuickTime");
			}
		} else if (type == FOURCC('m', 'o', 'o', 'v') && moov_pos < 0) {
			moov_pos = pos;
			moov_size = sz;
			moov_hdr = hdr;
		} else if (type == FOURCC('m', 'o', 'o', 'f')) {
			if (m->first_moof < 0)
				m->first_moof = pos;
			if (moov_pos >= 0)
				break;                      /* (the fragments follow: read in order later) */
		}
		if (sz > io->size - pos)
			break;                              /* (a cut file: its last box) */
		pos += sz;
	}
	if (!have_ftyp && moov_pos >= 0)
		snprintf(d->format, sizeof(d->format), "QuickTime");
	if (moov_pos < 0)
		return dmx_fail(d, "%s: moov fehlt (Datei unvollständig?)", d->format);
	if (moov_size > MOOV_MAX)
		return dmx_fail(d, "%s: moov zu groß", d->format);
	if (moov_pos + moov_size > io->size)
		moov_size = io->size - moov_pos;
	{
		uint8_t *b = dmx_alloc((size_t)moov_size);

		if (!b)
			return dmx_fail(d, "zu wenig Speicher für den moov (%d KB)", (int)(moov_size >> 10));
		dmx_seek(io, moov_pos);
		if (dmx_readx(io, b, moov_size) < 0) {
			dmx_free(b);
			return dmx_fail(d, "%s: moov nicht lesbar", d->format);
		}
		parse_moov(d, m, b + moov_hdr, moov_size - moov_hdr, qt);
		dmx_free(b);
	}
	/* fragments: the index (sidx between moov and the first moof, mfra at the end) */
	if (m->fragmented && !d->probe) {
		int64_t p = moov_pos + moov_size;

		while (p + 8 <= io->size) {
			uint8_t h[16];
			int64_t sz;
			uint32_t type;

			dmx_seek(io, p);
			if (dmx_read(io, h, 16) < 8)
				break;
			sz = rb32(h);
			type = rb32(h + 4);
			if (sz == 1)
				sz = (int64_t)(rb64(h + 8) & INT64_MAX);
			else if (sz == 0)
				sz = io->size - p;
			if (sz < 8)
				break;
			if (type == FOURCC('m', 'o', 'o', 'f')) {
				if (m->first_moof < 0)
					m->first_moof = p;
				break;
			}
			if (type == FOURCC('s', 'i', 'd', 'x') && sz <= MOOF_MAX) {
				uint8_t *b = dmx_alloc((size_t)sz);

				if (b) {
					int hl = rb32(h) == 1 ? 16 : 8;

					dmx_seek(io, p);
					if (dmx_readx(io, b, sz) == 0)
						parse_sidx(m, b + hl, sz - hl, p + sz);
					dmx_free(b);
				}
			}
			if (sz > io->size - p)
				break;
			p += sz;
		}
		if (m->first_moof >= 0) {
			/* sidx boxes may also sit between the fragments: look until the second moof */
			int64_t q = m->first_moof;

			for (int k = 0; k < 4 && q + 8 <= io->size; k++) {
				uint8_t h[16];
				int64_t sz;

				dmx_seek(io, q);
				if (dmx_read(io, h, 16) < 8)
					break;
				sz = rb32(h);
				if (sz == 1)
					sz = (int64_t)(rb64(h + 8) & INT64_MAX);
				if (sz < 8)
					break;
				if (rb32(h + 4) == FOURCC('s', 'i', 'd', 'x') && sz <= MOOF_MAX && m->nix == 0) {
					uint8_t *b = dmx_alloc((size_t)sz);

					if (b) {
						int hl = rb32(h) == 1 ? 16 : 8;

						dmx_seek(io, q);
						if (dmx_readx(io, b, sz) == 0)
							parse_sidx(m, b + hl, sz - hl, q + sz);
						dmx_free(b);
					}
				}
				if (sz > io->size - q)
					break;
				q += sz;
			}
		}
		parse_mfra(d, m);
	}
	/* frame rate of a fragmented video track without one: its first fragment */
	if (m->fragmented && m->first_moof >= 0) {
		for (int k = 0; k < m->nt; k++) {
			trk *t = &m->t[k];
			mp_track *tr = &d->tracks[t->idx];

			if (tr->type == MP_TRACK_VIDEO && !tr->fps_num) {
				int want[DMX_MAX_TRACKS] = { 0 };
				int64_t fp, fsz, n = 0, ticks = 0;

				/* (the sample durations of the first fragments, up to 4 or 240 samples) */
				int64_t dl[240], cn[240];

				want[t->idx] = 1;
				m->next_box = m->first_moof;
				for (int f = 0; f < 4 && n < 240; f++) {
					if (find_moof(d, m, &fp, &fsz) < 0 || parse_moof(d, m, fp, fsz, want) < 0)
						break;
					for (int64_t i = 0; i < m->nfs && n < 240; i++, n++) {
						dl[n] = m->fs[i].dur;
						cn[n] = 1;
					}
				}
				(void)ticks;
				dmx_fps_runs(dl, cn, (int)n, 1, t->timescale, &tr->fps_num, &tr->fps_den);
				m->nfs = m->fs_i = 0;
				for (int j = 0; j < m->nt; j++)
					m->t[j].frag_dts = 0;
			}
		}
	}
	/* duration: the movie header; fragmented: the fragments' header (mehd), else the end of the last fragment (the
	   movie header there covers the moov's own samples only) */
	if (m->movie_dur && m->movie_ts)
		d->duration_us = dmx_rescale(m->movie_dur, 1000000, m->movie_ts);
	if (m->fragmented && m->frag_dur && m->movie_ts)
		d->duration_us = dmx_rescale(m->frag_dur, 1000000, m->movie_ts);
	else if (m->fragmented && m->first_moof >= 0) {
		int64_t end = frags_end(d, m);

		if (end > d->duration_us)
			d->duration_us = end;
	}
	if (d->duration_us == DMX_NOTS || d->duration_us < 0)
		d->duration_us = 0;
	for (int k = 0; k < m->nt; k++)
		cur_reset(&m->t[k]);
	d->can_seek = !m->fragmented || m->nix > 0;
	if (m->fragmented && m->first_moof < 0)
		d->can_seek = 1;                    /* (fragmented in name only: everything is in the moov) */
	m->in_frags = 0;
	m->next_box = m->first_moof;
	return 0;
}
