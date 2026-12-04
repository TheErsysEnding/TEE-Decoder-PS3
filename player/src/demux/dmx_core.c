/* dmx_core.c - TEE Media Player PS3, containers: the mp_demux_* functions (mp_demux.h), the format detection by
   content (never by the file's name), the browser's probe, the tags, and the rules of what the player plays (VP9
   profile 0, HEVC Main 8-bit 4:2:0 without tiles; Opus (mapping family 0 / 1), AAC, PCM 8 / 16 / 24 / 32-bit integer
   and 32 / 64-bit float, MPEG audio layers I - III (minimp3: up to 48 kHz, mono / stereo), FLAC (4 - 32 bit, blocks
   up to mp_audio.h's MP_ADEC_MAX_FRAMES), Vorbis (1 - 8 channels, blocks of 256 - 8192) - sound at 8 to 96 kHz,
   mp_astream's range) with the German reasons for everything else. Raw MPEG audio (.mp3 / .mp2: dmx_mp3.c, the
   format "MP3") and native FLAC (dmx_flac.c, "FLAC") are found by their frames / "fLaC", behind ID3v2 tags. */
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include "dmx_int.h"

/* ---- shared helpers -------------------------------------------------------------------------------------------- */
int dmx_fail(mp_demux *d, const char *fmt, ...)
{
	va_list ap;

	va_start(ap, fmt);
	vsnprintf(d->err, sizeof(d->err), fmt, ap);
	va_end(ap);
	return -1;
}

mp_track *dmx_new_track(mp_demux *d, int type)
{
	mp_track *t;

	if (d->ntracks >= DMX_MAX_TRACKS)
		return NULL;
	t = &d->tracks[d->ntracks];
	dmx_track_init(t, d->ntracks);
	t->type = type;
	d->ntracks++;
	return t;
}

int dmx_set_extra(mp_demux *d, int i, const uint8_t *p, int len)
{
	uint8_t *e;

	if (len <= 0 || len > (16 << 20))
		return -1;
	e = dmx_alloc((size_t)len + DMX_PAD);
	if (!e)
		return -1;
	memcpy(e, p, (size_t)len);
	memset(e + len, 0, DMX_PAD);
	dmx_free(d->extra[i]);
	d->extra[i] = e;
	d->tracks[i].extradata = e;
	d->tracks[i].extradata_len = len;
	return 0;
}

uint8_t *dmx_pkt_room(mp_demux *d, int64_t n)
{
	if (n < 0 || n > DMX_MAX_PACKET) {
		dmx_fail(d, "Paket zu groß (%d MB): Datei beschädigt", n < 0 ? -1 : (int)(n >> 20 < 999999 ? n >> 20 : 999999));
		return NULL;
	}
	if (dmx_grow((void **)&d->pkt, &d->pkt_cap, n + DMX_PAD, 1) < 0) {
		dmx_fail(d, "zu wenig Speicher für ein Paket von %d KB", (int)(n >> 10));
		return NULL;
	}
	memset(d->pkt + n, 0, DMX_PAD);
	return d->pkt;
}

int dmx_seek_track(const mp_demux *d)
{
	for (int i = 0; i < d->ntracks; i++)
		if (d->enabled[i] && d->tracks[i].type == MP_TRACK_VIDEO)
			return i;
	for (int i = 0; i < d->ntracks; i++)
		if (d->enabled[i])
			return i;
	return -1;
}

/* ---- HEVC tracks ----------------------------------------------------------------------------------------------- */
void dmx_hevc_from_hvcc(mp_demux *d, int i)
{
	mp_track *t = &d->tracks[i];
	const uint8_t *e = t->extradata;
	int n = t->extradata_len;
	dmx_hvcc h;

	if (!e || n < 4)
		return;
	if (e[0] == 0 && e[1] == 0 && (e[2] == 1 || (e[2] == 0 && e[3] == 1))) {
		/* (some muxers put Annex B parameter sets there: then the samples carry start codes too) */
		dmx_hevc_sps s;
		dmx_hevc_pps p;
		int have_s = 0, have_p = 0;

		t->nal_length_size = 0;
		for (int k = 0; k + 3 < n; k++) {
			if (e[k] || e[k + 1] || e[k + 2] != 1)
				continue;
			int b = k + 3, end = b, type;

			while (end + 2 < n && !(e[end] == 0 && e[end + 1] == 0 && e[end + 2] <= 1))
				end++;
			if (end + 2 >= n)
				end = n;
			type = (e[b] >> 1) & 63;
			if (type == 33 && !have_s && dmx_hevc_parse_sps(e + b, end - b, &s) == 0)
				have_s = 1;
			if (type == 34 && !have_p && dmx_hevc_parse_pps(e + b, end - b, &p) == 0)
				have_p = 1;
			k = end - 1;
		}
		dmx_hevc_note(d, i, have_s ? &s : NULL, have_p ? &p : NULL);
		return;
	}
	if (dmx_parse_hvcc(e, n, &h) < 0)
		return;
	t->nal_length_size = h.nal_length_size;
	if (t->profile < 0 && h.profile_idc)
		t->profile = h.profile_idc;
	if (h.have_sps) {
		dmx_hevc_note(d, i, &h.sps, h.have_pps ? &h.pps : NULL);
	} else {
		d->hevc_chroma[i] = h.chroma_format_idc + 1;
		d->hevc_depth[i] = h.bit_depth;
		dmx_hevc_note(d, i, NULL, h.have_pps ? &h.pps : NULL);
	}
	if (!t->fps_num && h.vps_scale && h.vps_tick) {
		int64_t a = h.vps_scale, b = h.vps_tick;

		dmx_reduce(&a, &b);
		if (a <= INT32_MAX && b <= INT32_MAX) {
			t->fps_num = (int)a;
			t->fps_den = (int)b;
		}
	}
}

/* ---- what plays ------------------------------------------------------------------------------------------------ */
/* FLAC's STREAMINFO in a track's extradata as mp_adec finds it ("fLaC" and the metadata blocks - Matroska's A_FLAC -,
   one block with its header, or the 34 bytes); NULL */
static const uint8_t *flac_si(const mp_track *t)
{
	const uint8_t *e = t->extradata;
	const int len = t->extradata_len;

	if (!e)
		return NULL;
	if (len >= 42 && !memcmp(e, "fLaC", 4) && (e[4] & 0x7F) == 0 && rb24(e + 5) >= 34)
		return e + 8;
	if (len == 38 && (e[0] & 0x7F) == 0 && rb24(e + 1) == 34)
		return e + 4;
	return len >= 34 ? e : NULL;
}

/* Vorbis' identification header (30 bytes) in a track's extradata - the three headers in Xiph lacing; NULL */
static const uint8_t *vorbis_id(const mp_track *t)
{
	const uint8_t *e = t->extradata;
	const int len = t->extradata_len;
	int at = 1, n1 = 0;

	if (!e || len < 3 || e[0] != 2)
		return NULL;
	while (at < len && e[at] == 255)
		n1 += e[at++];
	if (at >= len)
		return NULL;
	n1 += e[at++];
	while (at < len && e[at] == 255)
		at++;
	if (++at >= len || n1 < 30 || n1 > len - at || e[at] != 1 || memcmp(e + at + 1, "vorbis", 6))
		return NULL;
	return e + at;
}

int dmx_playable(const mp_demux *d, int i)
{
	const mp_track *t = &d->tracks[i];

	if (d->refuse[i])
		return 0;
	if (t->type == MP_TRACK_VIDEO) {
		if (t->codec == MP_VCODEC_VP9)
			return t->profile <= 0;
		if (t->codec == MP_VCODEC_HEVC) {
			if (d->hevc_tiles[i])
				return 0;
			if (d->hevc_chroma[i] || d->hevc_depth[i])
				return d->hevc_chroma[i] == 2 && d->hevc_depth[i] == 8;       /* 4:2:0 (idc 1, stored + 1), 8 bit */
			return t->profile < 0 || t->profile == 1 || t->profile == 3;
		}
		return 0;
	}
	if (t->type == MP_TRACK_AUDIO) {
		const uint8_t *e = t->extradata;

		if (t->sample_rate > 0 && (t->sample_rate < 8000 || t->sample_rate > 96000))
			return 0;                       /* (mp_astream_open's range) */
		if (t->codec == MP_ACODEC_OPUS) {
			/* mp_adec: mapping family 0 (1 or 2 channels) and 1 (up to 8); without an OpusHead mono or stereo */
			if (e && t->extradata_len >= 19 && !memcmp(e, "OpusHead", 8))
				return e[18] == 0 ? e[9] >= 1 && e[9] <= 2 : e[18] == 1 ? e[9] >= 1 && e[9] <= 8 : 0;
			return t->channels >= 1 && t->channels <= 2;
		}
		if (t->codec == MP_ACODEC_AAC) {
			int aot = d->aac_aot[i];

			return aot == 0 || aot == 1 || aot == 2 || aot == 4 || aot == 5 || aot == 29;
		}
		if (t->codec == MP_ACODEC_PCM)
			return e && t->extradata_len >= 3 && dmx_pcm_ok(e[0], e[1]) && t->channels >= 1 && t->channels <= 8;
		/* MPEG audio (minimp3): its sample rates, mono or stereo */
		if (t->codec == MP_ACODEC_MP3)
			return t->sample_rate >= 8000 && t->sample_rate <= 48000 && t->channels >= 1 && t->channels <= 2;
		/* FLAC (dr_flac): a STREAMINFO, 4 - 32 bits, blocks of at most what one packet may give (mp_audio.h) */
		if (t->codec == MP_ACODEC_FLAC) {
			const uint8_t *si = flac_si(t);

			return si && (int)(rb24(si + 10) >> 4) >= 8000 && (int)(rb24(si + 10) >> 4) <= 96000 &&
			       ((si[12] & 1) << 4 | si[13] >> 4) + 1 >= 4 && (int)rb16(si + 2) <= MP_ADEC_MAX_FRAMES;
		}
		/* Vorbis (stb_vorbis): its headers, 1 - 8 channels, block sizes of 256 - 8192 samples */
		if (t->codec == MP_ACODEC_VORBIS) {
			const uint8_t *id = vorbis_id(t);

			return id && id[11] >= 1 && id[11] <= 8 && (id[28] & 15) >= 8 && (id[28] >> 4) <= 13 &&
			       (id[28] & 15) <= (id[28] >> 4);
		}
	}
	return 0;
}

void dmx_reason(const mp_demux *d, int i, char *buf, int len)
{
	const mp_track *t = &d->tracks[i];
	const char *name = t->codec_name[0] ? t->codec_name : "Dieses Format";

	if (d->refuse[i]) {
		snprintf(buf, (size_t)len, "%s", d->refuse[i]);
		return;
	}
	if (t->type == MP_TRACK_VIDEO && t->codec == MP_VCODEC_HEVC) {
		int depth = d->hevc_depth[i], chroma = d->hevc_chroma[i] - 1;

		if (d->hevc_tiles[i])
			snprintf(buf, (size_t)len, "HEVC mit Tiles wird noch nicht unterstützt");
		else if (chroma == 0 || chroma == 2 || chroma == 3)
			snprintf(buf, (size_t)len, "HEVC %s%s wird noch nicht unterstützt",
			         chroma == 0 ? "4:0:0" : chroma == 2 ? "4:2:2" : "4:4:4",
			         depth == 10 ? " 10 Bit" : depth == 12 ? " 12 Bit" : depth > 8 ? " > 8 Bit" : "");
		else if (depth == 10)
			snprintf(buf, (size_t)len, "HEVC Main 10 wird noch nicht unterstützt");
		else if (depth > 8)
			snprintf(buf, (size_t)len, "HEVC %d Bit wird noch nicht unterstützt", depth);
		else if (t->profile == 2)
			snprintf(buf, (size_t)len, "HEVC Main 10 wird noch nicht unterstützt");
		else
			snprintf(buf, (size_t)len, "HEVC-Profil %d wird noch nicht unterstützt", t->profile);
		return;
	}
	if (t->type == MP_TRACK_VIDEO && t->codec == MP_VCODEC_VP9) {
		snprintf(buf, (size_t)len, "VP9 Profil %d (%s) wird noch nicht unterstützt", t->profile,
		         t->profile == 1 ? "4:2:2 / 4:4:4" : t->profile == 2 ? "10 / 12 Bit" : "4:4:4, 10 / 12 Bit");
		return;
	}
	if (t->type == MP_TRACK_AUDIO) {
		const uint8_t *e = t->extradata;

		if (t->sample_rate > 0 && (t->sample_rate < 8000 || t->sample_rate > 96000)) {
			snprintf(buf, (size_t)len, "%s mit %d Hz wird nicht unterstützt", name, t->sample_rate);
			return;
		}
		if (t->codec == MP_ACODEC_OPUS && e && t->extradata_len >= 19 && !memcmp(e, "OpusHead", 8)) {
			snprintf(buf, (size_t)len, "Opus mit %d Kanälen (Mapping %d) wird noch nicht unterstützt", e[9], e[18]);
			return;
		}
		if (t->codec == MP_ACODEC_AAC) {
			snprintf(buf, (size_t)len, "AAC (Objekttyp %d) wird noch nicht unterstützt", d->aac_aot[i]);
			return;
		}
		if (t->codec == MP_ACODEC_PCM && e && t->extradata_len >= 3 && !dmx_pcm_ok(e[0], e[1])) {
			snprintf(buf, (size_t)len, "PCM mit %d Bit%s wird noch nicht unterstützt", e[0], e[1] ? " Gleitkomma" : "");
			return;
		}
		if (t->codec == MP_ACODEC_PCM && t->channels > 8) {
			snprintf(buf, (size_t)len, "PCM mit %d Kanälen wird nicht unterstützt", t->channels);
			return;
		}
		if (t->codec == MP_ACODEC_MP3) {
			if (t->sample_rate < 8000 || t->sample_rate > 48000)
				snprintf(buf, (size_t)len, "%s mit %d Hz wird nicht unterstützt", name, t->sample_rate);
			else
				snprintf(buf, (size_t)len, "%s mit %d Kanälen wird nicht unterstützt", name, t->channels);
			return;
		}
		if (t->codec == MP_ACODEC_FLAC) {
			const uint8_t *si = flac_si(t);
			const int rate = si ? (int)(rb24(si + 10) >> 4) : 0, bits = si ? ((si[12] & 1) << 4 | si[13] >> 4) + 1 : 0;

			if (!si)
				snprintf(buf, (size_t)len, "FLAC ohne STREAMINFO wird nicht unterstützt");
			else if (rate < 8000 || rate > 96000)
				snprintf(buf, (size_t)len, "FLAC mit %d Hz wird nicht unterstützt", rate);
			else if (bits < 4)
				snprintf(buf, (size_t)len, "FLAC mit %d Bit wird nicht unterstützt", bits);
			else
				snprintf(buf, (size_t)len, "FLAC mit Blöcken von %d Samples wird noch nicht unterstützt", (int)rb16(si + 2));
			return;
		}
		if (t->codec == MP_ACODEC_VORBIS) {
			const uint8_t *id = vorbis_id(t);

			if (!id)
				snprintf(buf, (size_t)len, "Vorbis ohne seine Kopfdaten wird nicht unterstützt");
			else if (id[11] < 1 || id[11] > 8)
				snprintf(buf, (size_t)len, "Vorbis mit %d Kanälen wird nicht unterstützt", id[11]);
			else
				snprintf(buf, (size_t)len, "Vorbis mit Blockgrößen %d / %d wird nicht unterstützt", 1 << (id[28] & 15),
				         1 << (id[28] >> 4));
			return;
		}
	}
	snprintf(buf, (size_t)len, "%s wird noch nicht unterstützt", name);
}

void dmx_check_aac(mp_demux *d)
{
	for (int i = 0; i < d->ntracks; i++) {
		mp_track *t = &d->tracks[i];
		int ch;

		if (t->type != MP_TRACK_AUDIO || t->codec != MP_ACODEC_AAC || !t->extradata)
			continue;
		ch = dmx_asc_pce_channels(t->extradata, t->extradata_len);
		if (ch == 0)
			d->refuse[i] = "AAC mit Kanalkonfiguration 0 ohne PCE wird nicht unterstützt";
		else if (ch > 0 && !t->channels)
			t->channels = ch;
	}
}

/* ---- formats by content ---------------------------------------------------------------------------------------- */
enum { F_NONE, F_MKV, F_MP4, F_IVF, F_ANNEXB, F_OGG, F_WAV, F_ADTS, F_MP3, F_FLAC };

static int is_box(const uint8_t *p, int n)
{
	static const char *types[] = { "ftyp", "moov", "mdat", "free", "skip", "wide", "pnot", "uuid", "moof", "styp",
	                               "sidx", "junk", "PICT", NULL };
	uint32_t size;

	if (n < 8)
		return 0;
	size = rb32(p);
	if (size != 0 && size != 1 && size < 8)
		return 0;
	for (int i = 0; types[i]; i++)
		if (memcmp(p + 4, types[i], 4) == 0)
			return 1;
	return 0;
}

/* an unsupported container or stream we can name: its name, else NULL */
static const char *known_other(const uint8_t *p, int n)
{
	if (n >= 12 && memcmp(p, "RIFF", 4) == 0 && memcmp(p + 8, "AVI ", 4) == 0)
		return "AVI";
	if (n >= 12 && memcmp(p, "RIFF", 4) == 0 && memcmp(p + 8, "WAVE", 4) == 0)
		return "WAV";
	if (n >= 377 && p[0] == 0x47 && p[188] == 0x47 && p[376] == 0x47)
		return "MPEG-TS";
	if (n >= 389 && p[4] == 0x47 && p[196] == 0x47 && p[388] == 0x47)
		return "MPEG-TS";
	if (n >= 4 && rb32(p) == 0x000001BA)
		return "MPEG-PS";
	if (n >= 4 && rb32(p) == 0x000001B3)
		return "MPEG-2";
	if (n >= 3 && memcmp(p, "FLV", 3) == 0)
		return "FLV";
	if (n >= 8 && rb32(p) == 0x3026B275 && rb32(p + 4) == 0x8E66CF11)
		return "WMV";
	if (n >= 4 && memcmp(p, "OggS", 4) == 0)
		return "Ogg";
	if (n >= 4 && memcmp(p, "fLaC", 4) == 0)
		return "FLAC";
	if (n >= 3 && (memcmp(p, "ID3", 3) == 0 || (p[0] == 0xFF && (p[1] & 0xE6) == 0xE2)))
		return "MP3";
	if (n >= 2 && p[0] == 0xFF && (p[1] & 0xF6) == 0xF0)
		return "AAC (ADTS)";
	/* an H.264 elementary stream: a start code and an SPS / AUD / SEI header (forbidden bit 0) */
	for (int k = 0; k + 4 < n && k < 64; k++)
		if (p[k] == 0 && p[k + 1] == 0 && p[k + 2] == 1) {
			int h = p[k + 3];

			if (!(h & 0x80) && ((h & 0x1F) == 7 || (h & 0x1F) == 9 || (h & 0x1F) == 6))
				return "H.264";
			break;
		}
	return NULL;
}

/* the position behind the ID3v2 tags a file starts with (0 when it has none); the bytes there in after[] */
static int64_t skip_id3(mp_demux *d, uint8_t *after, int cap, int *n_after)
{
	int64_t pos = 0;
	int got;
	const uint8_t *p;

	for (int k = 0; k < 8; k++) {
		int64_t len;

		dmx_seek(&d->io, pos);
		p = dmx_peek(&d->io, 10, &got);
		if (!(len = dmx_id3v2_len(p, got)) || pos + len > d->io.size)
			break;
		pos += len;
	}
	dmx_seek(&d->io, pos);
	p = dmx_peek(&d->io, cap, &got);
	memcpy(after, p, (size_t)got);
	*n_after = got;
	return pos;
}

static mp_demux *open_impl(const char *path, int probe, char *err, int errlen, char *fmt_out, int fmt_len)
{
	mp_demux *d = dmx_zalloc(sizeof(*d));
	uint8_t head[512];
	const uint8_t *p;
	int n, r, kind = F_NONE;
	int64_t start = 0;
	const char *other;

	if (fmt_out && fmt_len > 0)
		fmt_out[0] = 0;
	if (!d) {
		snprintf(err, (size_t)errlen, "zu wenig Speicher");
		return NULL;
	}
	if (dmx_io_open(&d->io, path, probe ? DMX_PROBE_BLOCK : DMX_IO_BLOCK) < 0) {
		snprintf(err, (size_t)errlen, "Datei kann nicht geöffnet werden");
		dmx_free(d);
		return NULL;
	}
	d->probe = probe;
	p = dmx_peek(&d->io, sizeof(head), &n);
	memcpy(head, p, (size_t)n);
	if (n >= 4 && rb32(head) == 0x1A45DFA3)
		kind = F_MKV;
	else if (n >= 4 && memcmp(head, "DKIF", 4) == 0)
		kind = F_IVF;
	else if (is_box(head, n))
		kind = F_MP4;
	else if (dmx_ogg_detect(head, n))
		kind = F_OGG;
	else if (dmx_wav_detect(head, n))
		kind = F_WAV;
	else if (dmx_annexb_detect(head, n))
		kind = F_ANNEXB;
	if (kind == F_NONE) {
		/* ADTS AAC, FLAC and MPEG audio, also behind ID3v2 tags (taggers put them in front of all three: what follows
		   the tags decides) */
		uint8_t *after = dmx_alloc(16384);
		int na = 0;

		if (after) {
			start = skip_id3(d, after, 16384, &na);
			if (dmx_adts_detect(after, na))
				kind = F_ADTS;
			else if (na >= 4 && memcmp(after, "fLaC", 4) == 0)
				kind = F_FLAC;
			else if (dmx_mp3_detect(after, na, start + na >= d->io.size))
				kind = F_MP3;
			else if (start > 0 && na > 0) {
				/* tags in front of something else: what it is, else MP3 behind junk (the open looks for its frames
				   within 64 KB, as ffmpeg does) */
				other = known_other(after, na);
				if (!other || strcmp(other, "MP3") == 0)
					kind = F_MP3;
				memcpy(head, after, (size_t)(na < (int)sizeof(head) ? na : (int)sizeof(head)));
				n = na < (int)sizeof(head) ? na : (int)sizeof(head);
			} else if (na > 0) {
				/* no tags: a start that looks like MPEG audio (the open says what is wrong with it), or MPEG audio
				   behind a few bytes of junk in a file that is nothing else */
				other = known_other(head, n);
				if (other ? strcmp(other, "MP3") == 0 : dmx_mp3_find(after, na) >= 0)
					kind = F_MP3;
			}
			dmx_free(after);
		}
	}
	if (kind == F_NONE) {
		other = known_other(head, n);
		if (n == 0)
			snprintf(err, (size_t)errlen, "Datei ist leer");
		else if (other)
			snprintf(err, (size_t)errlen, "%s wird noch nicht unterstützt", other);
		else
			snprintf(err, (size_t)errlen, "unbekanntes Dateiformat");
		if (other && fmt_out)
			snprintf(fmt_out, (size_t)fmt_len, "%s", other);
		mp_demux_close(d);
		return NULL;
	}
	DMX_TRACE("dmx: %s: %s, %lld bytes", path, kind == F_MKV ? "Matroska" : kind == F_MP4 ? "MP4" : kind == F_IVF ? "IVF" :
	          kind == F_OGG ? "Ogg" : kind == F_WAV ? "WAV" : kind == F_ADTS ? "ADTS" : kind == F_MP3 ? "MP3" :
	          kind == F_FLAC ? "FLAC" : "Annex B", (long long)d->io.size);
	r = kind == F_MKV ? dmx_mkv_open(d) : kind == F_MP4 ? dmx_mp4_open(d) : kind == F_IVF ? dmx_ivf_open(d) :
	    kind == F_OGG ? dmx_ogg_open(d) : kind == F_WAV ? dmx_wav_open(d) : kind == F_ADTS ? dmx_adts_open(d, start) :
	    kind == F_MP3 ? dmx_mp3_open(d, start) : kind == F_FLAC ? dmx_flac_open(d, start) : dmx_annexb_open(d);
	DMX_TRACE("dmx: open: %d (%d tracks)", r, d->ntracks);
	if (fmt_out && d->format[0])
		snprintf(fmt_out, (size_t)fmt_len, "%s", d->format);
	if (r == 0 && d->ntracks == 0)
		r = dmx_fail(d, "%s: keine Spur in der Datei", d->format);
	if (r == 0)
		dmx_check_aac(d);
	if (r < 0) {
		snprintf(err, (size_t)errlen, "%s", d->err[0] ? d->err : "Datei kann nicht gelesen werden");
		mp_demux_close(d);
		return NULL;
	}
	{
		int v = mp_demux_best(d, MP_TRACK_VIDEO), a = mp_demux_best(d, MP_TRACK_AUDIO);

		if (v >= 0)
			d->enabled[v] = 1;
		if (a >= 0)
			d->enabled[a] = 1;
	}
	/* TITLE: the container's title when the file has no title tag (Matroska's Info Title is where ffmpeg and
	   mkvmerge write a file's title) */
	if (d->title[0])
		dmx_tag_set(d, DMX_TAG_TITLE, (const uint8_t *)d->title, (int64_t)strlen(d->title), DMX_TXT_TEXT, 0);
	d->err[0] = 0;
	return d;
}

/* ---- the interface --------------------------------------------------------------------------------------------- */
int dmx_trace_left;

void mp_demux_trace(int lines)
{
	dmx_trace_left = lines > 0 ? lines : 0;
}

mp_demux *mp_demux_open(const char *path, char *err, int errlen)
{
	char dummy[8];

	if (!err || errlen <= 0) {
		err = dummy;
		errlen = sizeof(dummy);
	}
	err[0] = 0;
	if (!path) {
		snprintf(err, (size_t)errlen, "kein Pfad");
		return NULL;
	}
	return open_impl(path, 0, err, errlen, NULL, 0);
}

const char *mp_demux_format(const mp_demux *d) { return d ? d->format : ""; }
int mp_demux_ntracks(const mp_demux *d) { return d ? d->ntracks : 0; }

const mp_track *mp_demux_track(const mp_demux *d, int i)
{
	return d && i >= 0 && i < d->ntracks ? &d->tracks[i] : NULL;
}

int mp_demux_best(const mp_demux *d, int type)
{
	int first = -1;

	if (!d)
		return -1;
	for (int i = 0; i < d->ntracks; i++) {
		if (d->tracks[i].type != type)
			continue;
		if ((type == MP_TRACK_VIDEO || type == MP_TRACK_AUDIO) && !dmx_playable(d, i))
			continue;
		if (d->tracks[i].is_default)
			return i;
		if (first < 0)
			first = i;
	}
	return first;
}

int64_t mp_demux_duration_us(const mp_demux *d) { return d ? d->duration_us : 0; }
const char *mp_demux_title(const mp_demux *d) { return d ? d->title : ""; }

const char *mp_demux_tag(const mp_demux *d, const char *key)
{
	int k;

	if (!d || !key)
		return "";
	k = dmx_tag_key((const uint8_t *)key, (int64_t)strlen(key));
	if (k < 0 && strlen(key) == 5) {
		static const char tr[] = "TRACK";   /* (also "TRACK", ffmpeg's name of it) */
		int i;

		for (i = 0; i < 5 && (key[i] == tr[i] || key[i] == tr[i] + 32); i++)
			;
		if (i == 5)
			k = DMX_TAG_TRACK;
	}
	return k < 0 ? "" : d->tag[k];
}

void mp_demux_enable(mp_demux *d, int track, int on)
{
	if (!d || track < 0 || track >= d->ntracks)
		return;
	if (on && !d->enabled[track]) {
		d->enabled[track] = 1;
		if (d->ops->enable)
			d->ops->enable(d, track);
	}
	d->enabled[track] = on ? 1 : 0;
}

int mp_demux_read(mp_demux *d, mp_packet *p)
{
	int r;

	if (!d || !p)
		return -1;
	memset(p, 0, sizeof(*p));
	p->pts_us = p->dts_us = DMX_NOTS;
	p->track = -1;
	if (d->eof)
		return 0;
	r = d->ops->read(d, p);
	if (r == 0)
		d->eof = 1;
	if (r < 0 && !d->err[0])
		dmx_fail(d, "Lesefehler");
	if (r < 0 && d->io.err)
		dmx_fail(d, "Lesefehler der Datei");
	return r;
}

int mp_demux_seek(mp_demux *d, int64_t pts_us)
{
	int r;

	if (!d || !d->can_seek || !d->ops->seek)
		return -1;
	if (pts_us == DMX_NOTS)
		return -1;
	d->err[0] = 0;
	r = d->ops->seek(d, pts_us);
	if (r == 0)
		d->eof = 0;
	return r;
}

int mp_demux_can_seek(const mp_demux *d) { return d ? d->can_seek : 0; }
const char *mp_demux_error(const mp_demux *d) { return d ? d->err : "kein Demuxer"; }

void mp_demux_close(mp_demux *d)
{
	if (!d)
		return;
	if (d->ops && d->ops->close)
		d->ops->close(d);
	for (int i = 0; i < DMX_MAX_TRACKS; i++)
		dmx_free(d->extra[i]);
	dmx_free(d->pkt);
	dmx_io_close(&d->io);
	dmx_free(d);
}

int mp_demux_probe(const char *path, mp_probe_info *info)
{
	char err[96], fmt[16];
	mp_demux *d;
	int v, a;

	if (!info)
		return -1;
	memset(info, 0, sizeof(*info));
	if (!path) {
		snprintf(info->reason, sizeof(info->reason), "kein Pfad");
		return -1;
	}
	d = open_impl(path, 1, err, sizeof(err), fmt, sizeof(fmt));
	if (!d) {
		snprintf(info->format, sizeof(info->format), "%s", fmt);
		snprintf(info->reason, sizeof(info->reason), "%s", err);
		if (!strcmp(fmt, "H.264") || !strcmp(fmt, "MPEG-2"))
			snprintf(info->vcodec, sizeof(info->vcodec), "%s", fmt);     /* (an elementary stream: the codec too) */
		return fmt[0] ? 0 : -1;
	}
	snprintf(info->format, sizeof(info->format), "%s", d->format);
	v = mp_demux_best(d, MP_TRACK_VIDEO);
	a = mp_demux_best(d, MP_TRACK_AUDIO);
	for (int i = 0; i < d->ntracks; i++)
		if (d->tracks[i].type == MP_TRACK_VIDEO)
			info->has_video = 1;
	/* playable: a video track it decodes, or (music) no video track and a sound it decodes */
	info->playable = v >= 0 || (!info->has_video && a >= 0);
	if (v < 0)
		for (int i = 0; i < d->ntracks && v < 0; i++)
			if (d->tracks[i].type == MP_TRACK_VIDEO)
				v = i;
	if (a < 0)
		for (int i = 0; i < d->ntracks && a < 0; i++)
			if (d->tracks[i].type == MP_TRACK_AUDIO)
				a = i;
	if (v >= 0) {
		const mp_track *t = &d->tracks[v];

		snprintf(info->vcodec, sizeof(info->vcodec), "%s", t->codec_name);
		info->width = t->width;
		info->height = t->height;
		info->fps_num = t->fps_num;
		info->fps_den = t->fps_den;
	}
	if (a >= 0) {
		snprintf(info->acodec, sizeof(info->acodec), "%s", d->tracks[a].codec_name);
		info->audio_rate = d->tracks[a].sample_rate;
		info->audio_channels = d->tracks[a].channels;
	}
	info->duration_us = d->duration_us;
	dmx_utf8_copy(info->title, sizeof(info->title), d->tag[DMX_TAG_TITLE]);
	dmx_utf8_copy(info->artist, sizeof(info->artist), d->tag[DMX_TAG_ARTIST]);
	dmx_utf8_copy(info->album, sizeof(info->album), d->tag[DMX_TAG_ALBUM]);
	if (!info->playable) {
		char r[80];

		if (info->has_video) {
			dmx_reason(d, v, info->reason, sizeof(info->reason));
		} else if (a >= 0) {
			dmx_reason(d, a, r, sizeof(r));
			snprintf(info->reason, sizeof(info->reason), "Ton: %s", r);
		} else {
			snprintf(info->reason, sizeof(info->reason), "keine Video- oder Tonspur");
		}
	} else if (a >= 0 && !dmx_playable(d, a)) {
		char r[80];

		dmx_reason(d, a, r, sizeof(r));
		snprintf(info->reason, sizeof(info->reason), "Ton: %s", r);
	}
	mp_demux_close(d);
	return 0;
}
