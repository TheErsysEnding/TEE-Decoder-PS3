/* media.c - see media.h */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../../src/core/mp_audio.h"
#include "media.h"

uint8_t *file_load(const char *path, long *size)
{
	FILE *f = fopen(path, "rb");
	uint8_t *d;
	long n;

	if (!f)
		return NULL;
	fseek(f, 0, SEEK_END);
	n = ftell(f);
	fseek(f, 0, SEEK_SET);
	d = malloc((size_t)n + 16);
	if (!d || fread(d, 1, (size_t)n, f) != (size_t)n) {
		free(d);
		fclose(f);
		return NULL;
	}
	fclose(f);
	*size = n;
	return d;
}

static uint32_t be32(const uint8_t *p)
{
	return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

static uint64_t be64(const uint8_t *p)
{
	return (uint64_t)be32(p) << 32 | be32(p + 4);
}

static void add_packet(media *m, const uint8_t *p, int len)
{
	if ((m->n & 255) == 0) {
		m->pkt = realloc(m->pkt, (size_t)(m->n + 256) * sizeof(*m->pkt));
		m->len = realloc(m->len, (size_t)(m->n + 256) * sizeof(*m->len));
	}
	m->pkt[m->n] = p;
	m->len[m->n] = len;
	m->n++;
}

/* Ogg: the logical stream's packets in order (one stream); the first is the OpusHead, the second OpusTags */
static int load_ogg(media *m)
{
	const uint8_t *p = m->data, *end = m->data + m->size;
	uint8_t *buf = malloc((size_t)m->size);   /* packets copied together (a packet may span pages) */
	long used = 0, start = 0;
	int npk = 0;

	if (!buf)
		return -1;
	while (p + 27 <= end && !memcmp(p, "OggS", 4)) {
		const int nseg = p[26];
		const uint8_t *seg = p + 27, *body = seg + nseg;
		int i;

		if (body > end)
			break;
		for (i = 0; i < nseg; i++) {
			if (body + seg[i] > end)
				break;
			memcpy(buf + used, body, seg[i]);
			used += seg[i];
			body += seg[i];
			if (seg[i] < 255) {          /* a packet ends here */
				if (npk == 0) {
					m->extra = buf + start;
					m->extra_len = (int)(used - start);
				} else if (npk >= 2)
					add_packet(m, buf + start, (int)(used - start));
				npk++;
				start = used;
			}
		}
		p = body;
	}
	/* (buf belongs to m now: data swapped) */
	free(m->data);
	m->data = buf;
	return m->extra && m->n > 0 ? 0 : -1;
}

static int load_adts(media *m)
{
	const uint8_t *p = m->data, *end = m->data + m->size;

	while (p + 7 <= end && p[0] == 0xFF && (p[1] & 0xF6) == 0xF0) {
		const int len = (p[3] & 3) << 11 | p[4] << 3 | p[5] >> 5;

		if (len < 7 || p + len > end)
			break;
		add_packet(m, p, len);
		p += len;
	}
	m->adts = 1;
	return m->n > 0 ? 0 : -1;
}

/* MP4: the first track's sample table (one audio track), the AudioSpecificConfig from esds */
typedef struct {
	const uint8_t *stsz, *stco, *stsc, *esds;
	int co64, stsz_len, stco_len, stsc_len, esds_len;
} mp4_boxes;

static void mp4_walk(const uint8_t *p, const uint8_t *end, mp4_boxes *b)
{
	while (p + 8 <= end) {
		uint64_t size = be32(p);
		const uint8_t *body = p + 8;
		char t[5];

		memcpy(t, p + 4, 4);
		t[4] = 0;
		if (size == 1) {
			size = be64(p + 8);
			body = p + 16;
		} else if (size == 0)
			size = (uint64_t)(end - p);
		if (size < 8 || p + size > end)
			return;
		if (!strcmp(t, "moov") || !strcmp(t, "trak") || !strcmp(t, "mdia") || !strcmp(t, "minf") ||
		    !strcmp(t, "stbl"))
			mp4_walk(body, p + size, b);
		else if (!strcmp(t, "stsd")) {
			/* stsd: version/flags 4, count 4, then mp4a: size 4 type 4, 28 bytes of the audio sample entry, children */
			const uint8_t *e = body + 8;

			if (e + 36 <= p + size && !memcmp(e + 4, "mp4a", 4))
				mp4_walk(e + 36, e + be32(e), b);
		} else if (!strcmp(t, "esds")) {
			b->esds = body;
			b->esds_len = (int)(p + size - body);
		} else if (!strcmp(t, "stsz")) {
			b->stsz = body;
			b->stsz_len = (int)(p + size - body);
		} else if (!strcmp(t, "stco") || !strcmp(t, "co64")) {
			b->stco = body;
			b->stco_len = (int)(p + size - body);
			b->co64 = t[0] == 'c';
		} else if (!strcmp(t, "stsc")) {
			b->stsc = body;
			b->stsc_len = (int)(p + size - body);
		}
		p += size;
	}
}

/* the DecoderSpecificInfo (tag 5) in an esds */
static int esds_asc(const uint8_t *p, int len, const uint8_t **asc)
{
	int i = 4;                           /* version / flags */

	while (i < len) {
		const int tag = p[i++];
		int n = 0, k;

		for (k = 0; k < 4 && i < len; k++) {
			const int c = p[i++];
			n = n << 7 | (c & 0x7F);
			if (!(c & 0x80))
				break;
		}
		if (tag == 3) {                  /* ES_Descriptor: ES_ID 2, flags 1 (+ optional parts) */
			const int fl = p[i + 2];
			i += 3;
			if (fl & 0x80)
				i += 2;
			if (fl & 0x40)
				i += 1 + p[i];
			if (fl & 0x20)
				i += 2;
			continue;
		}
		if (tag == 4) {                  /* DecoderConfigDescriptor: 13 bytes, then its children */
			i += 13;
			continue;
		}
		if (tag == 5) {
			*asc = p + i;
			return n;
		}
		i += n;
	}
	return 0;
}

static int load_mp4(media *m)
{
	mp4_boxes b;
	uint32_t count, nchunk, nsc, i, c, s = 0;

	memset(&b, 0, sizeof(b));
	mp4_walk(m->data, m->data + m->size, &b);
	if (!b.stsz || !b.stco || !b.stsc || !b.esds)
		return -1;
	m->extra_len = esds_asc(b.esds, b.esds_len, &m->extra);
	if (m->extra_len <= 0)
		return -1;
	if (be32(b.stsz + 4) != 0)
		return -1;                       /* (one size for every sample: not made by ffmpeg / AudioToolbox) */
	count = be32(b.stsz + 8);
	nchunk = be32(b.stco + 4);
	nsc = be32(b.stsc + 4);
	for (c = 0; c < nchunk && s < count; c++) {
		uint64_t off = b.co64 ? be64(b.stco + 8 + 8 * c) : be32(b.stco + 8 + 4 * c);
		uint32_t per = 0;

		for (i = 0; i < nsc; i++)        /* the entry whose first chunk is at or before this one (1-based) */
			if (be32(b.stsc + 8 + 12 * i) <= c + 1)
				per = be32(b.stsc + 8 + 12 * i + 4);
		for (i = 0; i < per && s < count; i++, s++) {
			const uint32_t sz = be32(b.stsz + 12 + 4 * s);

			if (off + sz > (uint64_t)m->size)
				return -1;
			add_packet(m, m->data + off, (int)sz);
			off += sz;
		}
	}
	return s == count ? 0 : -1;
}

static void read_info(const char *base, media *m)
{
	char path[1024], line[512];
	FILE *f;
	char *p;

	snprintf(path, sizeof(path), "%s.info", base);
	f = fopen(path, "r");
	if (!f)
		return;
	if (fgets(line, sizeof(line), f)) {
		if ((p = strstr(line, "sample_rate=")))
			m->rate = atoi(p + 12);
		if ((p = strstr(line, "channels=")))
			m->channels = atoi(p + 9);
		if ((p = strstr(line, "channel_layout="))) {
			sscanf(p + 15, "%31s", m->layout);
		}
		m->ref_s16 = strstr(line, "format=s16") != NULL;
	}
	fclose(f);
}

int info_load(const char *path, media *m)
{
	char base[1024];
	const char *dot = strrchr(path, '.');

	memset(m, 0, sizeof(*m));
	if (!dot)
		return -1;
	snprintf(base, sizeof(base), "%.*s", (int)(dot - path), path);
	read_info(base, m);
	return m->channels > 0 && m->rate > 0 ? 0 : -1;
}

int media_load(const char *path, media *m)
{
	char base[1024];
	const char *dot = strrchr(path, '.');
	int r;

	memset(m, 0, sizeof(*m));
	m->data = file_load(path, &m->size);
	if (!m->data || !dot)
		return -1;
	snprintf(base, sizeof(base), "%.*s", (int)(dot - path), path);
	read_info(base, m);
	if (!strcmp(dot, ".opus")) {
		m->codec = MP_ACODEC_OPUS;
		r = load_ogg(m);
	} else if (!strcmp(dot, ".aac")) {
		m->codec = MP_ACODEC_AAC;
		r = load_adts(m);
	} else {
		m->codec = MP_ACODEC_AAC;
		r = load_mp4(m);
	}
	return r;
}

void media_free(media *m)
{
	free(m->data);
	free(m->pkt);
	free(m->len);
	memset(m, 0, sizeof(*m));
}

float *ref_load(const char *path, const media *m, long *frames)
{
	char base[1024], rp[1100];
	const char *dot = strrchr(path, '.');
	uint8_t *d;
	long size, n, i;
	float *out;

	if (!dot || m->channels <= 0)
		return NULL;
	snprintf(base, sizeof(base), "%.*s", (int)(dot - path), path);
	snprintf(rp, sizeof(rp), "%s.ref", base);
	d = file_load(rp, &size);
	if (!d)
		return NULL;
	n = size / (m->ref_s16 ? 2 : 4);
	out = malloc((size_t)(n > 0 ? n : 1) * sizeof(float));
	for (i = 0; out && i < n; i++) {
		if (m->ref_s16)
			out[i] = (float)(int16_t)(d[2 * i] | d[2 * i + 1] << 8) / 32768.0f;
		else {
			const uint32_t v = (uint32_t)d[4 * i] | (uint32_t)d[4 * i + 1] << 8 | (uint32_t)d[4 * i + 2] << 16 |
			                   (uint32_t)d[4 * i + 3] << 24;
			memcpy(&out[i], &v, 4);
		}
	}
	free(d);
	*frames = n / m->channels;
	return out;
}
