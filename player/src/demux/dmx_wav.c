/* dmx_wav.c - TEE Media Player PS3, containers: WAV - RIFF / WAVE (Microsoft's Multimedia Programming Interface and
   Data Specifications 1.0), RF64 (EBU Tech 3306: sizes above 4 GB in a ds64 chunk) and BW64 (ITU-R BS.2088, the
   same layout).

   Open: the chunks in file order (each padded to an even length), wherever they are - fmt (WAVEFORMATEX: PCM 1, IEEE
   float 3, WAVE_FORMAT_EXTENSIBLE 0xFFFE with its sub-format GUID, valid bits and channel mask), data (its size from
   ds64 in RF64 / BW64; a RIFF data size of 0 or 0xFFFFFFFF - a file written as a stream - means "to the end of the
   file", and nothing behind it is looked at, as ffmpeg does), LIST / INFO (INAM title, IART artist, IPRD album, ICRD
   date, ITRK or IPRT track: UTF-8 when valid, else ISO 8859-1) and an ID3v2 tag in an "id3 " chunk (it wins over
   INFO). PCM becomes one track MP_ACODEC_PCM (mp_audio.h's extradata: the container's bits per sample - 8 unsigned,
   16 / 24 / 32 signed, or 32 / 64-bit float - little-endian, and the channel mask of WAVE_FORMAT_EXTENSIBLE when it
   names as many speakers as there are channels); other formats (A-law, ADPCM, MP3 ...) are named, not played.
   Read: packets of 2^k frames - the largest power of two not above a tenth of a second of frames (ffmpeg's packets),
   at most 4096 (mp_adec's limit of MP_ADEC_MAX_FRAMES a packet), the last one shorter; pts / duration exact from the
   frame index (rate ticks to us once). A partial frame at the end is left out.
   Seek: byte arithmetic - to the packet whose pts is the last at or before the target. */
#include <string.h>
#include <stdio.h>
#include "dmx_int.h"

#define WAV_MAX_FRAMES 4096                 /* frames a packet at most */
#define WAV_MAX_CHUNKS 512                  /* chunks looked at (a broken file with many tiny ones) */
#define WAV_LIST_MAX   (256 << 10)          /* LIST INFO read at most */
#define WAV_ID3_MAX    (1 << 20)            /* "id3 " chunk read at most (cover pictures behind the text are cut) */

typedef struct {
	int64_t data;                           /* the first sample byte */
	int block;                              /* bytes a frame (nBlockAlign) */
	int rate;
	int pcm;                                /* MP_ACODEC_PCM: frames, time stamps; else blocks without times */
	int fpp;                                /* frames (PCM) / blocks a packet */
	int64_t frames;                         /* frames (blocks) in the data */
	int64_t next;                           /* the next packet's first frame (block) */
} wav;

int dmx_wav_detect(const uint8_t *p, int len)
{
	return len >= 12 && (!memcmp(p, "RIFF", 4) || !memcmp(p, "RF64", 4) || !memcmp(p, "BW64", 4)) &&
	       !memcmp(p + 8, "WAVE", 4);
}

static int wav_read(mp_demux *d, mp_packet *p)
{
	wav *w = d->priv;
	int64_t n, bytes, pos, got;
	uint8_t *pk;

	if (!d->enabled[0] || w->next >= w->frames)
		return 0;
	n = w->frames - w->next < w->fpp ? w->frames - w->next : w->fpp;
	bytes = n * w->block;
	pos = w->data + w->next * w->block;
	if (!(pk = dmx_pkt_room(d, bytes)))
		return -1;
	dmx_seek(&d->io, pos);
	got = dmx_read(&d->io, pk, bytes);
	if (got < bytes) {
		if (d->io.err)
			return dmx_fail(d, "WAV: Lesefehler");
		n = got / w->block;                 /* (the file is shorter than it said: its whole frames) */
		w->frames = w->next + n;
		if (n <= 0)
			return 0;
		bytes = n * w->block;
		memset(pk + bytes, 0, DMX_PAD);
	}
	p->track = 0;
	p->data = pk;
	p->size = (int)bytes;
	p->pos = pos;
	p->key = 1;
	if (w->pcm) {
		p->pts_us = p->dts_us = dmx_rescale(w->next, 1000000, w->rate);
		p->duration_us = dmx_rescale(n, 1000000, w->rate);
	}
	w->next += n;
	return 1;
}

static int wav_seek(mp_demux *d, int64_t target)
{
	wav *w = d->priv;
	int64_t np = (w->frames + w->fpp - 1) / w->fpp, k = 0;

	if (!w->pcm)
		return -1;
	if (np > 0 && target > 0) {
		int64_t f = dmx_rescale(target, w->rate, 1000000);

		k = f == DMX_NOTS ? np - 1 : f / w->fpp;
		if (k > np - 1)
			k = np - 1;
		/* (the pts are rounded to us: settle on the last packet whose pts is at or before the target) */
		while (k > 0 && dmx_rescale(k * w->fpp, 1000000, w->rate) > target)
			k--;
		while (k + 1 < np && dmx_rescale((k + 1) * w->fpp, 1000000, w->rate) <= target)
			k++;
	}
	w->next = k * w->fpp;
	return 0;
}

static void wav_close(mp_demux *d)
{
	dmx_free(d->priv);
	d->priv = NULL;
}

static const dmx_ops wav_ops = { wav_read, wav_seek, wav_close, NULL };

/* the subchunks of a LIST INFO (from its type on) */
static void parse_info(mp_demux *d, const uint8_t *b, int64_t n)
{
	static const struct { char id[5]; int key; } map[] = {
		{ "INAM", DMX_TAG_TITLE }, { "IART", DMX_TAG_ARTIST }, { "IPRD", DMX_TAG_ALBUM }, { "ICRD", DMX_TAG_DATE },
		{ "ITRK", DMX_TAG_TRACK }, { "IPRT", DMX_TAG_TRACK },
	};
	int64_t pos = 4;

	while (pos + 8 <= n) {
		int64_t size = rl32(b + pos + 4);

		if (size > n - pos - 8)
			size = n - pos - 8;
		for (size_t k = 0; k < sizeof(map) / sizeof(map[0]); k++)
			if (!memcmp(b + pos, map[k].id, 4))
				dmx_tag_set(d, map[k].key, b + pos + 8, size, DMX_TXT_TEXT, 1);
		pos += 8 + size + (size & 1);
	}
}

/* reads n bytes at pos into a new buffer (the caller frees it); NULL when it cannot */
static uint8_t *load(mp_demux *d, int64_t pos, int64_t n)
{
	uint8_t *b;

	if (n <= 0 || pos < 0 || pos + n > d->io.size)
		return NULL;
	if (!(b = dmx_alloc((size_t)n)))
		return NULL;
	dmx_seek(&d->io, pos);
	if (dmx_readx(&d->io, b, n) < 0) {
		dmx_free(b);
		return NULL;
	}
	return b;
}

static int chunk_id_ok(const uint8_t *id)
{
	for (int k = 0; k < 4; k++)
		if (id[k] < 32 || id[k] > 126)
			return 0;
	return 1;
}

static const char *format_name(int tag)
{
	switch (tag) {
	case 0x0002: return "MS ADPCM";
	case 0x0006: return "A-law";
	case 0x0007: return "µ-law";
	case 0x0011: return "IMA ADPCM";
	case 0x0050: return "MPEG Audio";
	case 0x0055: return "MP3";
	case 0x00FF: case 0x1610: case 0x706D: case 0xA106: return "AAC";
	case 0x0161: case 0x0162: case 0x0163: return "WMA";
	case 0x2000: return "AC-3";
	case 0x2001: return "DTS";
	case 0xF1AC: return "FLAC";
	default: return NULL;
	}
}

int dmx_wav_open(mp_demux *d)
{
	static const uint8_t ksguid[14] = { 0x00, 0x00, 0x00, 0x00, 0x10, 0x00, 0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B,
	                                    0x71 };
	dmx_io *io = &d->io;
	wav *w = dmx_zalloc(sizeof(*w));
	uint8_t h[12], fmt[40];
	int fmt_len = 0, rf64, chunks = 0;
	int64_t pos = 12, data = -1, data_size = -1, ds64_data = -1;
	mp_track *t;

	if (!w)
		return dmx_fail(d, "zu wenig Speicher");
	d->priv = w;
	d->ops = &wav_ops;
	snprintf(d->format, sizeof(d->format), "WAV");
	dmx_seek(io, 0);
	if (dmx_readx(io, h, 12) < 0 || !dmx_wav_detect(h, 12))
		return dmx_fail(d, "WAV: RIFF-Kopf fehlt");
	rf64 = memcmp(h, "RIFF", 4) != 0;
	/* the chunks */
	while (pos + 8 <= io->size && chunks++ < WAV_MAX_CHUNKS) {
		uint8_t c[8];
		int64_t size, body = pos + 8;

		dmx_seek(io, pos);
		if (dmx_readx(io, c, 8) < 0 || !chunk_id_ok(c))
			break;
		size = rl32(c + 4);
		if (!memcmp(c, "ds64", 4) && rf64 && size >= 24) {
			uint8_t b[24];

			if (dmx_readx(io, b, 24) == 0 && rb32(b + 8) | rb32(b + 12))
				ds64_data = (int64_t)(rl64(b + 8) & INT64_MAX);
		} else if (!memcmp(c, "fmt ", 4) && !fmt_len && size >= 16) {
			fmt_len = size < (int64_t)sizeof(fmt) ? (int)size : (int)sizeof(fmt);
			if (dmx_readx(io, fmt, fmt_len) < 0)
				return dmx_fail(d, "WAV: fmt-Block unvollständig");
		} else if (!memcmp(c, "data", 4) && data < 0) {
			data = body;
			if (rf64 && size == 0xFFFFFFFF && ds64_data >= 0) {
				data_size = ds64_data;
			} else if (!rf64 && (size == 0 || size == 0xFFFFFFFF)) {
				data_size = io->size - body;        /* (written as a stream: to the end, nothing behind) */
				break;
			} else {
				data_size = size;
			}
			size = data_size;
		} else if (!memcmp(c, "LIST", 4) && size >= 4 && size <= WAV_LIST_MAX) {
			uint8_t *b = load(d, body, size);

			if (b && !memcmp(b, "INFO", 4))
				parse_info(d, b, size);
			dmx_free(b);
		} else if ((!memcmp(c, "id3 ", 4) || !memcmp(c, "ID3 ", 4)) && size >= 10) {
			uint8_t *b = load(d, body, size < WAV_ID3_MAX ? size : WAV_ID3_MAX);

			if (b)
				dmx_id3v2_tags(d, b, size < WAV_ID3_MAX ? size : WAV_ID3_MAX, 2);
			dmx_free(b);
		} else if (rf64 && size == 0xFFFFFFFF) {
			break;                          /* (a large chunk other than data: its size is not known here) */
		}
		if (size > io->size - body)
			break;                          /* (a chunk to the end or beyond - ds64 sizes up to 2^63: nothing after it) */
		pos = body + size + (size & 1);
	}
	if (fmt_len < 16)
		return dmx_fail(d, "WAV: fmt-Block fehlt");
	if (data < 0)
		return dmx_fail(d, "WAV: data-Block fehlt");
	if (data_size > io->size - data)
		data_size = io->size - data;        /* (a cut file: what is there) */
	{
		int tag = (int)rl16(fmt), ch = (int)rl16(fmt + 2), bits = (int)rl16(fmt + 14);
		uint32_t rate = rl32(fmt + 4), mask = 0;
		int block = (int)rl16(fmt + 12), cb;

		if (tag == 0xFFFE) {
			/* WAVE_FORMAT_EXTENSIBLE: the sub-format GUID's first two bytes are the format (KSDATAFORMAT_SUBTYPE_*) */
			if (fmt_len >= 40 && rl16(fmt + 16) >= 22 && !memcmp(fmt + 26, ksguid, 14)) {
				mask = rl32(fmt + 20);
				tag = (int)rl16(fmt + 24);
			} else {
				tag = -1;
			}
		}
		if (ch < 1 || block < 1 || rate < 1 || rate > 1000000)
			return dmx_fail(d, "WAV: Format ungültig (%d Kanäle, %u Hz, Block %d)", ch, rate, block);
		t = dmx_new_track(d, MP_TRACK_AUDIO);
		t->sample_rate = (int)rate;
		t->channels = ch;
		t->is_default = 1;
		snprintf(t->language, sizeof(t->language), "und");
		w->rate = (int)rate;
		w->block = block;
		w->data = data;
		cb = block % ch ? 0 : block / ch;   /* bytes a sample: the container (wBitsPerSample may be less) */
		if ((tag == 1 && cb >= 1 && cb <= 4 && bits <= 8 * cb) || (tag == 3 && (cb == 4 || cb == 8) && bits <= 8 * cb)) {
			int n = 0;

			for (uint32_t m = mask; m; m &= m - 1)
				n++;
			if (n != ch)
				mask = 0;                   /* (a mask that does not name every channel: the usual order) */
			if (dmx_set_pcm(d, 0, 8 * cb, tag == 3, 0, ch > 2 ? mask : 0) < 0)
				return dmx_fail(d, "zu wenig Speicher");
			w->pcm = 1;
			/* ffmpeg's packet: the largest power of two not above rate / 10 frames; mp_adec's limit */
			w->fpp = 1;
			while (w->fpp * 2 <= (int)(rate / 10) && w->fpp < WAV_MAX_FRAMES)
				w->fpp *= 2;
		} else {
			const char *name = tag < 0 ? NULL : format_name(tag);
			char nm[32];

			if (!name) {
				snprintf(nm, sizeof(nm), tag < 0 ? "WAV (Sonderformat)" : "WAV-Format 0x%04X", tag);
				name = nm;
			}
			t->codec = tag == 0x55 ? MP_ACODEC_MP3 : tag == 0xF1AC ? MP_ACODEC_FLAC : MP_ACODEC_OTHER;
			dmx_set_name(t, name);
			w->fpp = block >= 4096 ? 1 : 4096 / block;   /* (blocks of the coded data, about 4 KB a packet) */
		}
		w->frames = data_size / block;
	}
	if (w->pcm)
		d->duration_us = dmx_rescale(w->frames, 1000000, w->rate);
	d->can_seek = w->pcm;
	snprintf(d->title, sizeof(d->title), "%s", d->tag[DMX_TAG_TITLE]);
	w->next = 0;
	return 0;
}
