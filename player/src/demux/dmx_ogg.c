/* dmx_ogg.c - TEE Media Player PS3, containers: Ogg (RFC 3533) - Opus (RFC 7845), Vorbis (Vorbis I specification,
   appendix A); FLAC, Speex, Theora and other streams are named, not played.

   Pages: the capture pattern "OggS", version 0, header type (continued / first / last page), granule position,
   serial number, sequence number, CRC-32 (polynomial 0x04C11DB7, not reflected, over the page with the CRC field as
   zeros - a page whose CRC does not match is not a page: the reader looks for the next capture pattern), the segment
   table; packets are the segments up to one shorter than 255 bytes, a packet may go on over pages (a page's continued
   flag; a continuation without its start - after a seek or a lost page - is dropped). A stream's pages are numbered:
   a gap in the numbers (a lost page, or one whose CRC is broken) drops the packet the missing page went on and the
   rest of it on the next page (libogg's rule - not joined into one packet of two halves).
   Open: the first pages of every stream (they come before any data) give the tracks; the header packets: Opus:
   OpusHead (the track's extradata as it is; pre-skip -> codec_delay_us) and OpusTags (the tags); Vorbis: the
   identification header (rate, channels, the two block sizes), the comment header (the tags), the setup header (only
   its modes, read from its end as ffmpeg's vorbis parser does: the block flag of each mode); the three become the
   extradata in Xiph lacing (2, the lengths of the first two, the three packets), as Matroska's A_VORBIS and ffmpeg
   have it. A comment header keeps only what the tags need while it is read (a cover picture of megabytes in it is
   skipped, not stored); header packets nothing needs (FLAC's other metadata, Theora's setup) are not stored at all;
   the header phase reads up to 64 MB of pages. Audio packets on the page the headers end on (RFC 7845 wants the
   comment header to end its page; ffmpeg keeps them): reading starts on that page, behind the headers.
   Chained files (a further first page after the data - a new serial number or one used before): the first link is
   played, the rest is not read.
   Time (ffmpeg's rules, so that ffprobe's numbers are the reference): a granule position is the sample count (Opus:
   48 kHz, pre-skip included) at the end of the last packet that ends on that page (negative ones other than -1 count
   as -1: no packet ends there; the sums saturate instead of overflowing). An Opus packet longer than 120 ms (RFC 6716
   3.2.5) has no duration. The first packets: their start is
   the first such page's granule minus the durations of the packets ending on it; then every packet starts where the
   one before ended (its duration from the packet: Opus from the TOC byte, Vorbis from the mode's block size and the
   previous block's), and the packet after the last one ending on a page starts at that page's granule. pts = that
   start (Opus: minus pre-skip; the first packets have negative pts, mp_demux.h's convention); the duration of the
   last packets of the last page is cut to its granule (Opus: the end trim; Vorbis: as ffmpeg). Packets of other
   codecs (named only) have no time stamps (DMX_NOTS).
   Duration: the last page's granule of the stream (the last 64 KB, else up to 1 MB of the file's end).
   Seek (Ogg has no index): bisection on the pages' granules for the last page whose granule (as a pts) is at or
   before the target, reading from there (one page earlier when that is the stream's last), then packets are read
   and not returned until the last one whose pts is at or before the target - the packet a reader from the start
   would have at that time. */
#include <string.h>
#include <stdio.h>
#include "dmx_int.h"

#define OGG_PAGE_MAX  (27 + 255 + 255 * 255)
#define OGG_SYNC_WIN  (1 << 20)             /* how far the reader looks for the next page */
#define OGG_HEAD_BYTES (64 << 20)           /* the header phase reads at most this many bytes of pages */
#define OGG_TAG_MAX   (64 << 10)            /* a comment longer than this is not kept (a picture, not a tag) */
#define OGG_TAGS_MAX  (1 << 20)             /* the comments kept of a header together */

enum { OK_OPUS = 1, OK_VORBIS, OK_FLAC, OK_SPEEX, OK_THEORA, OK_SKELETON, OK_OTHER };

typedef struct {
	uint32_t serial;
	int idx;                                /* its mp_track (-1: no track, e.g. Skeleton) */
	int kind;                               /* OK_* */
	int nhead, npkt;                        /* header packets; packets ended so far */
	int rate;                               /* granule units a second (0: no time) */
	int64_t preskip;                        /* Opus */
	/* the packet being put together */
	uint8_t *part;
	int64_t plen, pcap;
	int64_t ppos;                           /* the page its first byte came from */
	int open;                               /* a packet is under way (bytes of it were seen, kept or not) */
	int lost;                               /* its start is missing: dropped when it ends */
	int reset;                              /* the packet was returned: start a new one at the next segment */
	uint32_t seq;                           /* the sequence number the stream's next page must have */
	int seq_ok;                             /* (seq known) */
	/* a header packet's filter (cf_*): what of it is kept */
	int cf, cf_lenb, cf_keyn, cf_keep;
	uint32_t cf_n, cf_count, cf_kept;
	int64_t cf_count_at;
	uint8_t cf_len[4], cf_key[16];
	/* time, in granule units */
	int anchored;
	int64_t next;                           /* where the next packet starts */
	int64_t final_pts, final_dur;           /* Vorbis, the last page */
	int64_t end_gp;                         /* the stream's last granule (-1) */
	/* Vorbis */
	dmx_vorbis vb;                          /* its packets' durations */
	uint8_t *vh[3];
	int vhl[3];
} ogg_stream;

typedef struct {
	uint32_t crc[256];
	ogg_stream s[DMX_MAX_TRACKS];
	int ns;
	int64_t data_start;                     /* the first page after the headers */
	/* the page being read */
	uint8_t *pg;
	int64_t pg_pos;                         /* -1: none */
	int pg_len, pg_hlen, pg_nseg, pg_seg, pg_off, pg_last_end, pg_flags, pg_si, pg_first;
	int64_t pg_gp;
	uint32_t pg_seq;
	int data_seg, data_off;                 /* the page at data_start: its segments (bytes) that are headers */
	int64_t next_page;                      /* where the reader looks for the next page */
	int pend;                               /* a stream whose finished packet is returned by the next read, -1 */
	/* after a seek: the seek stream's packets before the target are not returned */
	int dropping, drop_si;
	int64_t drop_target;
	int have_cand;
	mp_packet cand;                         /* the latest packet at or before the target (data in d->pkt) */
	mp_packet pend_pkt;                     /* the packet `pend` returns (data in its stream's buffer) */
	int heading;                            /* the header phase of open */
} ogg;

/* ---- pages ----------------------------------------------------------------------------------------------------- */
static void crc_init(ogg *o)
{
	for (uint32_t i = 0; i < 256; i++) {
		uint32_t r = i << 24;

		for (int k = 0; k < 8; k++)
			r = r & 0x80000000u ? r << 1 ^ 0x04C11DB7u : r << 1;
		o->crc[i] = r;
	}
}

static uint32_t crc_page(const ogg *o, const uint8_t *p, int len)
{
	uint32_t c = 0;

	for (int i = 0; i < len; i++)
		c = c << 8 ^ o->crc[(c >> 24 ^ (i >= 22 && i < 26 ? 0 : p[i])) & 0xFF];
	return c;
}

int dmx_ogg_detect(const uint8_t *p, int len)
{
	return len >= 27 && !memcmp(p, "OggS", 4) && p[4] == 0 && (p[5] & 2);
}

static int stream_of(const ogg *o, uint32_t serial)
{
	for (int i = 0; i < o->ns; i++)
		if (o->s[i].serial == serial)
			return i;
	return -1;
}

/* the page at pos, its CRC right: into o->pg; 0, -1 (no page there) */
static int load_page(mp_demux *d, ogg *o, int64_t pos)
{
	int got, nseg, len;
	const uint8_t *p;

	dmx_seek(&d->io, pos);
	p = dmx_peek(&d->io, 27 + 255, &got);
	if (got < 27 || memcmp(p, "OggS", 4) || p[4] != 0 || (p[5] & 0xF8))
		return -1;
	nseg = p[26];
	if (got < 27 + nseg)
		return -1;
	len = 27 + nseg;
	for (int k = 0; k < nseg; k++)
		len += p[27 + k];
	p = dmx_peek(&d->io, len, &got);
	if (got < len || crc_page(o, p, len) != rl32(p + 22))
		return -1;
	memcpy(o->pg, p, (size_t)len);
	o->pg_pos = pos;
	o->pg_len = len;
	o->pg_hlen = 27 + nseg;
	o->pg_nseg = nseg;
	o->pg_seg = o->pg_off = 0;
	o->pg_flags = p[5];
	o->pg_gp = (int64_t)rl64(p + 6);
	if (o->pg_gp < -1)
		o->pg_gp = -1;                      /* (not a sample count: as if no packet ended on the page) */
	o->pg_seq = rl32(p + 18);
	o->pg_si = stream_of(o, rl32(p + 14));
	o->pg_last_end = -1;
	for (int k = nseg - 1; k >= 0; k--)
		if (p[27 + k] < 255) {
			o->pg_last_end = k;
			break;
		}
	o->pg_first = 1;
	return 0;
}

/* the first page at or after pos and before limit: loaded, its position returned; -1 when there is none */
static int64_t find_page(mp_demux *d, ogg *o, int64_t pos, int64_t limit)
{
	/* (the window a look takes: a quarter of the reader's block, so that walking page by page refills the buffer in
	   reads of three quarters of a block at least, not a page at a time) */
	const int win = d->io.block / 4 > 4096 ? d->io.block / 4 : 4096;

	while (pos + 27 <= d->io.size && pos < limit) {
		int got, k, hit = -1;
		const uint8_t *p;

		dmx_seek(&d->io, pos);
		p = dmx_peek(&d->io, win, &got);
		if (got < 27)
			return -1;
		for (k = 0; k + 4 <= got; k++)
			if (p[k] == 'O' && p[k + 1] == 'g' && p[k + 2] == 'g' && p[k + 3] == 'S') {
				hit = k;
				break;
			}
		if (hit < 0) {
			pos += got - 3;
			continue;
		}
		if (load_page(d, o, pos + hit) == 0)
			return pos + hit;
		pos += hit + 1;                     /* (a capture pattern in the data, or a broken page) */
	}
	return -1;
}

/* the first page of stream si with a granule position at or after pos (before limit) in the first link; -1 (also at
   a first page behind the data's start: a chained file's next link, whatever its serial) */
static int64_t find_stream_page(mp_demux *d, ogg *o, int si, int64_t pos, int64_t limit)
{
	for (;;) {
		int64_t at = find_page(d, o, pos, limit);

		if (at < 0 || (at > o->data_start && (o->pg_flags & 2)))
			return -1;
		if (o->pg_si == si && o->pg_gp != -1)
			return at;
		pos = at + o->pg_len;
	}
}

/* ---- codecs ---------------------------------------------------------------------------------------------------- */
/* Opus: samples of a packet from its TOC (RFC 6716 3.1; ffmpeg's opus_duration); -1 when it has none (also more than
   120 ms: RFC 6716 3.2.5's limit - not an Opus packet) */
static int64_t opus_samples(const uint8_t *p, int64_t n)
{
	int cfg, fs, frames;

	if (n < 1)
		return -1;
	cfg = p[0] >> 3;
	fs = cfg < 12 ? (cfg & 3 ? 960 * (cfg & 3) : 480) : cfg < 16 ? 480 << (cfg & 1) : 120 << (cfg & 3);
	switch (p[0] & 3) {
	case 0: frames = 1; break;
	case 3:
		if (n < 2)
			return -1;
		frames = p[1] & 63;
		break;
	default: frames = 2; break;
	}
	return fs * frames > 5760 ? -1 : (int64_t)fs * frames;
}

/* a + b, at INT64_MIN / INT64_MAX instead of beyond (a file's granules can be anything) */
static int64_t sat_add(int64_t a, int64_t b)
{
	if (b > 0 && a > INT64_MAX - b)
		return INT64_MAX;
	if (b < 0 && a < INT64_MIN - b)
		return INT64_MIN;
	return a + b;
}

/* Vorbis: the setup header's modes, the parser's reset, samples a packet adds (dmx_codec.c's parser) */
static int vorbis_setup(ogg_stream *s, const uint8_t *p, int64_t n)
{
	return dmx_vorbis_setup(&s->vb, p, n);
}

static void vorbis_reset(ogg_stream *s)
{
	dmx_vorbis_reset(&s->vb);
}

static int64_t vorbis_samples(ogg_stream *s, const uint8_t *p, int64_t n)
{
	return dmx_vorbis_samples(&s->vb, p, n);
}

static int64_t samples_of(ogg_stream *s, const uint8_t *p, int64_t n)
{
	return s->kind == OK_OPUS ? opus_samples(p, n) : s->kind == OK_VORBIS ? vorbis_samples(s, p, n) : -1;
}

/* ---- streams: the first packet, the headers -------------------------------------------------------------------- */
static void new_stream(mp_demux *d, ogg *o, uint32_t serial, const uint8_t *p, int64_t n)
{
	ogg_stream *s;
	mp_track *t = NULL;
	int video = 0, nv = 0, na = 0;
	char name[32] = "";

	if (o->ns >= DMX_MAX_TRACKS)
		return;
	s = &o->s[o->ns++];
	memset(s, 0, sizeof(*s));
	s->serial = serial;
	s->idx = -1;
	s->end_gp = -1;
	s->nhead = 1;
	for (int i = 0; i < d->ntracks; i++) {
		nv += d->tracks[i].type == MP_TRACK_VIDEO;
		na += d->tracks[i].type == MP_TRACK_AUDIO;
	}
	if (n >= 19 && !memcmp(p, "OpusHead", 8) && !(p[8] & 0xF0) && p[9]) {
		s->kind = OK_OPUS;
		s->nhead = 2;
		s->rate = 48000;
		s->preskip = rl16(p + 10);
	} else if (n >= 30 && p[0] == 1 && !memcmp(p + 1, "vorbis", 6)) {
		s->kind = OK_VORBIS;
		s->nhead = 3;
		s->rate = (int)rl32(p + 12);
		if (dmx_vorbis_id(&s->vb, p, n) < 0 || s->rate <= 0 || s->rate > 1000000)
			s->rate = 0;                    /* (not a valid identification header: no time) */
	} else if (n >= 13 + 38 && !memcmp(p, "\x7F" "FLAC", 5) && !memcmp(p + 9, "fLaC", 4)) {
		s->kind = OK_FLAC;
		s->nhead = 1 + (int)rb16(p + 7);
		if (s->nhead > 64)
			s->nhead = 1;
	} else if (n >= 80 && !memcmp(p, "Speex   ", 8)) {
		s->kind = OK_SPEEX;
		s->nhead = 2 + (rl32(p + 68) < 16 ? (int)rl32(p + 68) : 0);
	} else if (n >= 42 && p[0] == 0x80 && !memcmp(p + 1, "theora", 6)) {
		s->kind = OK_THEORA;
		s->nhead = 3;
		video = 1;
	} else if (n >= 8 && !memcmp(p, "fishead", 8)) {
		s->kind = OK_SKELETON;              /* (an index of the other streams: not a track; its packets ignored) */
		s->nhead = 1 << 20;
		return;
	} else {
		s->kind = OK_OTHER;
		video = n >= 5 && (!memcmp(p, "OVP80", 5) || !memcmp(p, "\x80" "daala", 6) || !memcmp(p, "BBCD", 4));
	}
	if (!(t = dmx_new_track(d, video ? MP_TRACK_VIDEO : MP_TRACK_AUDIO)))
		return;
	s->idx = t->index;
	snprintf(t->language, sizeof(t->language), "und");
	t->is_default = video ? nv == 0 : na == 0;
	switch (s->kind) {
	case OK_OPUS:
		t->codec = MP_ACODEC_OPUS;
		dmx_set_name(t, "Opus");
		t->sample_rate = 48000;
		t->channels = p[9];
		t->codec_delay_us = dmx_rescale(s->preskip, 1000000, 48000);
		dmx_set_extra(d, t->index, p, (int)(n < 512 ? n : 512));
		break;
	case OK_VORBIS:
		t->codec = MP_ACODEC_VORBIS;
		dmx_set_name(t, "Vorbis");
		t->sample_rate = s->rate;
		t->channels = p[11];
		break;
	case OK_FLAC:
		t->codec = MP_ACODEC_FLAC;
		dmx_set_name(t, "FLAC");
		t->sample_rate = (int)(rb24(p + 13 + 4 + 10) >> 4);
		t->channels = ((p[13 + 4 + 12] >> 1) & 7) + 1;
		dmx_set_extra(d, t->index, p + 13 + 4, 34);   /* (STREAMINFO, as ffmpeg and Matroska's A_FLAC carry it) */
		d->refuse[t->index] = "FLAC in Ogg wird noch nicht unterstützt";   /* (its packets are not cut into frames) */
		break;
	case OK_SPEEX:
		t->codec = MP_ACODEC_OTHER;
		dmx_set_name(t, "Speex");
		t->sample_rate = rl32(p + 36) <= 192000 ? (int)rl32(p + 36) : 0;
		t->channels = rl32(p + 48) <= 2 ? (int)rl32(p + 48) : 0;
		break;
	case OK_THEORA:
		t->codec = MP_VCODEC_OTHER;
		dmx_set_name(t, "Theora");
		t->width = (int)rb24(p + 14);
		t->height = (int)rb24(p + 17);
		if (rb32(p + 22) && rb32(p + 26)) {
			int64_t a = rb32(p + 22), b = rb32(p + 26);

			dmx_reduce(&a, &b);
			if (a <= INT32_MAX && b <= INT32_MAX) {
				t->fps_num = (int)a;
				t->fps_den = (int)b;
			}
		}
		break;
	default:
		for (int k = 0; k < 8 && k < n; k++)
			name[k] = p[k] >= 32 && p[k] < 127 ? (char)p[k] : (char)0;
		name[8] = 0;
		for (int k = (int)strlen(name); k > 0 && name[k - 1] == ' '; k--)
			name[k - 1] = 0;
		t->codec = video ? MP_VCODEC_OTHER : MP_ACODEC_OTHER;
		dmx_set_name(t, !memcmp(p, "OVP80", 5) ? "VP8" : !memcmp(p, "BBCD", 4) ? "Dirac" :
		             n >= 6 && !memcmp(p + 1, "daala", 5) ? "Daala" : name[0] ? name : "Ogg-Strom");
		break;
	}
}

/* a header packet (number k, 0 = the first) of stream s */
static void header(mp_demux *d, ogg_stream *s, int k, const uint8_t *p, int64_t n)
{
	int prio = s->idx >= 0 && d->tracks[s->idx].type == MP_TRACK_AUDIO ? 2 : 1;

	if (s->kind == OK_OPUS && k == 1 && n >= 8 && !memcmp(p, "OpusTags", 8))
		dmx_vorbis_comments(d, p + 8, n - 8, prio);
	else if (s->kind == OK_VORBIS && k == 1 && n >= 7 && !memcmp(p, "\x03vorbis", 7))
		dmx_vorbis_comments(d, p + 7, n - 7, prio);
	else if (s->kind == OK_VORBIS && k == 2)
		vorbis_setup(s, p, n);
	else if (s->kind == OK_THEORA && k == 1 && n >= 7 && !memcmp(p, "\x81theora", 7))
		dmx_vorbis_comments(d, p + 7, n - 7, prio);
	else if (s->kind == OK_SPEEX && k == 1)
		dmx_vorbis_comments(d, p, n, prio);
	else if (s->kind == OK_FLAC && k >= 1 && n >= 4 && (p[0] & 0x7F) == 4)
		dmx_vorbis_comments(d, p + 4, n - 4, prio);
	if (s->kind == OK_VORBIS && k < 3 && !s->vh[k] && n > 0 && n < (16 << 20)) {
		/* kept for the extradata - the comment header without its comments (the vendor string, no comment, the
		   framing bit), as ffmpeg keeps it: a decoder needs nothing of them */
		int64_t keep = n;

		if (k == 1 && n > 10 && !memcmp(p, "\x03vorbis", 7)) {
			int64_t nl = 7 + 4 + (int64_t)rl32(p + 7) + 4 + 1;

			if (nl >= 16 && nl < n)
				keep = nl;
		}
		s->vh[k] = dmx_alloc((size_t)keep);
		if (s->vh[k]) {
			memcpy(s->vh[k], p, (size_t)keep);
			if (keep < n) {
				wl32(s->vh[k] + keep - 5, 0);
				s->vh[k][keep - 1] = 1;
			}
			s->vhl[k] = (int)keep;
		}
	}
}

/* Vorbis: the three headers in Xiph lacing as the track's extradata */
static void vorbis_extra(mp_demux *d, ogg_stream *s)
{
	int64_t n;
	uint8_t *e;
	int o = 1;

	if (s->idx < 0 || !s->vh[0] || !s->vh[1] || !s->vh[2])
		return;
	n = 1 + (s->vhl[0] / 255 + 1) + (s->vhl[1] / 255 + 1) + (int64_t)s->vhl[0] + s->vhl[1] + s->vhl[2];
	if (n > (16 << 20) || !(e = dmx_alloc((size_t)n)))
		return;
	e[0] = 2;
	for (int k = 0; k < 2; k++) {
		int l = s->vhl[k];

		for (; l >= 255; l -= 255)
			e[o++] = 255;
		e[o++] = (uint8_t)l;
	}
	for (int k = 0; k < 3; k++) {
		memcpy(e + o, s->vh[k], (size_t)s->vhl[k]);
		o += s->vhl[k];
	}
	dmx_set_extra(d, s->idx, e, o);
	dmx_free(e);
}

/* ---- packets --------------------------------------------------------------------------------------------------- */
/* What a header packet keeps (s->cf): all of it, nothing (FLAC metadata other than its comments, Theora's setup), or,
   of a comment header (Vorbis comments: prefix, vendor length + vendor, count, comments of length + text, Vorbis'
   framing byte), the prefix, the vendor, and only the comments dmx_tag_key knows of at most OGG_TAG_MAX bytes (the
   count made theirs) - a METADATA_BLOCK_PICTURE of megabytes passes without being stored. */
enum { CF_ALL = 0, CF_NONE, CF_PREFIX, CF_VLEN, CF_VENDOR, CF_COUNT, CF_CLEN, CF_KEY, CF_VALUE, CF_SKIP, CF_TAIL };

/* appends n bytes to the packet; -1 when it cannot (too large, no memory) */
static int part_put(ogg_stream *s, const uint8_t *q, int64_t n)
{
	if (n <= 0)
		return 0;
	if (s->plen + n > DMX_MAX_PACKET || dmx_grow((void **)&s->part, &s->pcap, s->plen + n + DMX_PAD, 1) < 0)
		return -1;
	memcpy(s->part + s->plen, q, (size_t)n);
	s->plen += n;
	return 0;
}

/* a packet of stream s starts: its filter */
static void cf_start(ogg_stream *s)
{
	const int k = s->npkt;

	s->cf = CF_ALL;
	s->cf_lenb = s->cf_keyn = 0;
	s->cf_kept = 0;
	if (k >= s->nhead)
		return;
	if (k == 1 && (s->kind == OK_OPUS || s->kind == OK_VORBIS || s->kind == OK_THEORA || s->kind == OK_SPEEX)) {
		s->cf = CF_PREFIX;
		s->cf_n = s->kind == OK_OPUS ? 8 : s->kind == OK_SPEEX ? 0 : 7;
		if (!s->cf_n)
			s->cf = CF_VLEN;
	} else if (s->kind == OK_FLAC && k >= 1) {
		s->cf = CF_PREFIX;                      /* (the metadata block header: type 4 is the comments) */
		s->cf_n = 4;
	} else if (s->kind == OK_THEORA && k == 2) {
		s->cf = CF_NONE;
	}
}

/* a byte of a comment header through the filter; -1 when the packet cannot be kept */
static int cf_byte(ogg_stream *s, uint8_t c)
{
	static const char *const magic[] = { "", "OpusTags", "\003vorbis", "", "", "\201theora" };
	uint32_t v;

	switch (s->cf) {
	case CF_PREFIX:
		if (s->kind == OK_FLAC) {
			if (s->plen == 0 && (c & 0x7F) != 4) {
				s->cf = CF_NONE;            /* (not the comments: nothing of it is needed) */
				return 0;
			}
		} else if (s->kind < (int)(sizeof(magic) / sizeof(magic[0])) && magic[s->kind][0] &&
		           (uint8_t)magic[s->kind][s->plen] != c) {
			s->cf = CF_ALL;                 /* (not a comment header: kept as it is) */
			return part_put(s, &c, 1);
		}
		if (part_put(s, &c, 1) < 0)
			return -1;
		if (--s->cf_n == 0)
			s->cf = CF_VLEN;
		return 0;
	case CF_VLEN: case CF_COUNT: case CF_CLEN:
		s->cf_len[s->cf_lenb++] = c;
		if (s->cf_lenb < 4)
			return 0;
		s->cf_lenb = 0;
		v = rl32(s->cf_len);
		if (s->cf == CF_VLEN) {
			if (part_put(s, s->cf_len, 4) < 0)
				return -1;
			s->cf_n = v;
			s->cf = v > OGG_TAG_MAX ? CF_NONE : v ? CF_VENDOR : CF_COUNT;   /* (a vendor that long: broken) */
		} else if (s->cf == CF_COUNT) {
			s->cf_count_at = s->plen;
			if (part_put(s, (const uint8_t *)"\0\0\0\0", 4) < 0)
				return -1;
			s->cf_count = v;
			s->cf = v ? CF_CLEN : CF_TAIL;
		} else {
			s->cf_n = v;
			s->cf_keyn = 0;
			s->cf = v ? CF_KEY : (--s->cf_count ? CF_CLEN : CF_TAIL);
		}
		return 0;
	case CF_VENDOR:
		if (part_put(s, &c, 1) < 0)
			return -1;
		if (--s->cf_n == 0)
			s->cf = CF_COUNT;
		return 0;
	case CF_KEY:
		/* the comment's first bytes, to its "=": kept when the name is one of the tags and the comment is short */
		s->cf_key[s->cf_keyn++] = c;
		s->cf_n--;
		if (c != '=' && s->cf_n && s->cf_keyn < (int)sizeof(s->cf_key))
			return 0;
		s->cf_keep = c == '=' && dmx_tag_key(s->cf_key, s->cf_keyn - 1) >= 0 && s->cf_keyn + s->cf_n <= OGG_TAG_MAX &&
		             s->plen <= OGG_TAGS_MAX;
		if (s->cf_keep) {
			uint8_t l[4];

			wl32(l, (uint32_t)(s->cf_keyn + s->cf_n));
			if (part_put(s, l, 4) < 0 || part_put(s, s->cf_key, s->cf_keyn) < 0)
				return -1;
			s->cf_kept++;
			wl32(s->part + s->cf_count_at, s->cf_kept);
		}
		s->cf = !s->cf_n ? (--s->cf_count ? CF_CLEN : CF_TAIL) : s->cf_keep ? CF_VALUE : CF_SKIP;
		return 0;
	case CF_VALUE: case CF_SKIP:
		if (s->cf == CF_VALUE && part_put(s, &c, 1) < 0)
			return -1;
		if (--s->cf_n == 0)
			s->cf = --s->cf_count ? CF_CLEN : CF_TAIL;
		return 0;
	case CF_TAIL:
		s->cf = CF_NONE;                        /* (Vorbis' framing byte; nothing after it) */
		return part_put(s, &c, 1);
	default:
		return 0;
	}
}

/* n bytes of the packet under way, through its filter; -1 when it cannot be kept */
static int part_add(ogg_stream *s, const uint8_t *q, int n)
{
	int i = 0;

	for (; i < n && s->cf != CF_ALL && s->cf != CF_NONE; i++)
		if (cf_byte(s, q[i]) < 0)
			return -1;
	/* (all of it kept - from the start, or from where the filter found it is not a comment header) */
	return s->cf == CF_ALL ? part_put(s, q + i, n - i) : 0;
}

/* a stream's packet under way is dropped */
static void drop_part(ogg_stream *s)
{
	s->plen = 0;
	s->open = s->lost = s->reset = 0;
}

/* the page's next segments into their stream's packet: 1 when a packet ended (*si, *last: it was the last packet
   ending on the page, *lost: its start is missing), 0 when the page has no more */
static int page_packet(ogg *o, int *si, int *last, int *lost)
{
	const uint8_t *lace = o->pg + 27;
	ogg_stream *s;

	if (o->pg_si < 0 || o->s[o->pg_si].kind == OK_SKELETON) {
		o->pg_seg = o->pg_nseg;
		return 0;
	}
	s = &o->s[o->pg_si];
	if (o->pg_first) {
		o->pg_first = 0;
		if (s->seq_ok && o->pg_seq != s->seq) {
			/* a page of the stream is missing: the packet it went on is lost (libogg drops it and skips the rest of it
			   on this page - the continued flag below); the time again from the next granule */
			drop_part(s);
			s->anchored = 0;
		}
		s->seq = o->pg_seq + 1;
		s->seq_ok = 1;
		if (o->pg_seg > 0) {
			drop_part(s);                   /* (reading starts behind the headers: what came before is not data) */
		} else {
			/* the page's continued flag against what the stream has: a continuation without its start is dropped,
			   a packet that should have gone on but did not (a lost page) too */
			if (s->reset)
				drop_part(s);
			if ((o->pg_flags & 1) && !s->open && !s->lost)
				s->lost = 1;
			else if (!(o->pg_flags & 1) && (s->open || s->lost))
				drop_part(s);
		}
	}
	while (o->pg_seg < o->pg_nseg) {
		int v = lace[o->pg_seg];

		if (s->reset)
			drop_part(s);
		if (!s->lost) {
			if (!s->open) {
				s->open = 1;
				s->ppos = o->pg_pos;
				cf_start(s);
			}
			if (part_add(s, o->pg + o->pg_hlen + o->pg_off, v) < 0) {
				s->lost = 1;                /* (larger than any packet may be, or no memory: a broken stream) */
				s->plen = 0;
			}
		}
		o->pg_off += v;
		o->pg_seg++;
		if (v < 255) {
			*si = o->pg_si;
			*last = o->pg_seg - 1 == o->pg_last_end;
			*lost = s->lost;
			s->lost = 0;
			s->open = 0;
			s->reset = 1;                   /* (the next segment starts a new packet) */
			return 1;
		}
	}
	return 0;
}

/* ffmpeg's first-packet rule: the start of the packet just ended = the page's granule minus the samples of it and
   of the packets after it that end on the page */
static int anchor(ogg *o, ogg_stream *s, int64_t dur)
{
	int64_t sum = dur, off = o->pg_off, len = 0;
	int vb_prev = s->vb.prev_bs;

	if (dur < 0 || o->pg_gp == -1)
		return -1;
	if (s->kind == OK_VORBIS) {
		/* (ffmpeg sums with a parser reset, then resets it again for the packets themselves) */
		vorbis_reset(s);
		sum = vorbis_samples(s, s->part, s->plen);
	}
	for (int k = o->pg_seg; k < o->pg_nseg; k++) {
		int v = o->pg[27 + k];

		len += v;
		if (v < 255) {
			int64_t n = samples_of(s, o->pg + o->pg_hlen + off, len);

			if (s->kind == OK_OPUS) {
				if (n > 0)
					sum += n;               /* (ffmpeg: an empty or broken packet counts nothing) */
			} else if (n < 0) {
				sum = o->pg_gp;             /* (ffmpeg: a broken packet - the first one starts at 0) */
				break;
			} else {
				sum += n;
			}
			off += len;
			len = 0;
		}
	}
	if (s->kind == OK_VORBIS)
		s->vb.prev_bs = vb_prev;            /* (the packets go on from the first one's block) */
	if (sum < 0)
		sum = 0;
	s->next = o->pg_gp - sum;               /* (pg_gp >= 0, sum small: no overflow) */
	s->anchored = 1;
	return 0;
}

/* a packet of stream si ended (in s->part): headers, time, the seek's dropping; 1 when p is filled */
static int got_packet(mp_demux *d, ogg *o, int si, int last, int lost, mp_packet *p)
{
	ogg_stream *s = &o->s[si];
	int64_t dur, start = DMX_NOTS;

	if (s->npkt < s->nhead) {
		if (!lost)
			header(d, s, s->npkt, s->part, s->plen);
		s->npkt++;
		if (s->npkt == s->nhead && s->kind == OK_VORBIS)
			vorbis_extra(d, s);
		return 0;
	}
	s->npkt++;
	if (o->heading)
		return 0;                           /* (data during the header phase: read again from data_start) */
	if (lost || s->plen == 0) {
		/* (a packet whose start is missing, or an empty one: nothing to return; the page's granule still counts) */
		if (last && o->pg_gp != -1 && s->rate) {
			s->next = o->pg_gp;
			s->anchored = 1;
		}
		return 0;
	}
	if (s->kind == OK_VORBIS && !s->anchored && s->rate)
		vorbis_reset(s);
	dur = s->rate ? samples_of(s, s->part, s->plen) : -1;
	if (!s->anchored && s->rate && dur >= 0)
		anchor(o, s, dur);
	if (s->anchored) {
		start = s->next;
		if (dur >= 0 && s->next <= INT64_MAX - dur) {
			s->next += dur;
		} else {
			s->anchored = 0;                /* (a packet without a duration: unknown until the next granule) */
		}
	}
	if ((o->pg_flags & 4) && start != DMX_NOTS && dur >= 0 && o->pg_gp != -1) {
		/* the last page: the end is its granule (ffmpeg's end trimming) */
		if (s->kind == OK_OPUS) {
			int64_t skip = sat_add(sat_add(start, dur), -o->pg_gp);

			if (skip > 0)
				dur = skip < dur ? dur - skip : 1;
		} else if (s->kind == OK_VORBIS) {
			if (s->final_pts == DMX_NOTS) {
				s->final_pts = start;
				s->final_dur = 0;
			}
			if (o->pg_seg == o->pg_nseg)
				dur = sat_add(sat_add(o->pg_gp, -s->final_pts), -s->final_dur);
			s->final_dur = sat_add(s->final_dur, dur);
		}
	}
	if (last && o->pg_gp != -1 && s->rate) {
		s->next = o->pg_gp;
		s->anchored = 1;
	}
	p->track = s->idx;
	p->data = s->part;
	p->size = (int)s->plen;
	p->pos = s->ppos;
	p->key = 1;
	p->pts_us = p->dts_us = start == DMX_NOTS ? DMX_NOTS : dmx_rescale(start - s->preskip, 1000000, s->rate);
	p->duration_us = dur > 0 && s->rate ? dmx_rescale(dur, 1000000, s->rate) : 0;
	memset(s->part + s->plen, 0, DMX_PAD);
	if (o->dropping) {
		if (si != o->drop_si)
			return 0;
		if (p->pts_us != DMX_NOTS && p->pts_us <= o->drop_target) {
			uint8_t *c = dmx_pkt_room(d, p->size);

			if (!c)
				return -1;
			memcpy(c, p->data, (size_t)p->size);
			o->cand = *p;
			o->cand.data = c;
			o->have_cand = 1;
			return 0;
		}
		o->dropping = 0;
		if (o->have_cand) {
			/* the candidate first, this packet with the next read */
			o->have_cand = 0;
			o->pend = si;
			o->pend_pkt = *p;
			*p = o->cand;
			return 1;
		}
	}
	if (s->idx < 0 || !d->enabled[s->idx])
		return 0;
	return 1;
}

/* the end of the stream (or of the first link): a candidate of a seek beyond the last packet is that packet */
static int at_end(mp_demux *d, ogg *o, mp_packet *p)
{
	o->pg_pos = -1;
	o->next_page = d->io.size;
	if (o->have_cand) {
		o->have_cand = 0;
		o->dropping = 0;
		*p = o->cand;
		return 1;
	}
	o->dropping = 0;
	return d->io.err ? dmx_fail(d, "Ogg: Lesefehler") : 0;
}

static int ogg_read(mp_demux *d, mp_packet *p)
{
	ogg *o = d->priv;

	if (o->pend >= 0) {
		*p = o->pend_pkt;
		o->pend = -1;
		return 1;
	}
	for (;;) {
		int64_t at;

		if (o->pg_pos >= 0 && o->pg_seg < o->pg_nseg) {
			int si, last, lost, r;

			if (page_packet(o, &si, &last, &lost) == 1 && (r = got_packet(d, o, si, last, lost, p)) != 0)
				return r;
			continue;
		}
		at = find_page(d, o, o->next_page, o->next_page + OGG_SYNC_WIN);
		if (at < 0)
			return at_end(d, o, p);
		o->next_page = at + o->pg_len;
		if (o->pg_flags & 2)
			return at_end(d, o, p);         /* (a first page: a chained file's next link, whatever its serial) */
		if (at == o->data_start && o->data_seg > 0) {
			o->pg_seg = o->data_seg;        /* (the page the headers end on: its packets behind them) */
			o->pg_off = o->data_off;
		}
	}
}

/* the time of the loaded page's granule as a pts of stream s */
static int64_t page_us(const ogg *o, const ogg_stream *s)
{
	return dmx_rescale(o->pg_gp - s->preskip, 1000000, s->rate);
}

static void restart(ogg *o)
{
	for (int i = 0; i < o->ns; i++) {
		ogg_stream *s = &o->s[i];

		drop_part(s);
		s->anchored = 0;
		s->seq_ok = 0;
		s->final_pts = DMX_NOTS;
		s->final_dur = 0;
		if (s->kind == OK_VORBIS)
			vorbis_reset(s);
	}
	o->pg_pos = -1;
	o->pend = -1;
	o->have_cand = 0;
	o->dropping = 0;
}

static int ogg_seek(mp_demux *d, int64_t target)
{
	ogg *o = d->priv;
	int ti = dmx_seek_track(d), si = -1, last_page = 0;
	int64_t lo = o->data_start, hi = d->io.size, k = -1, kprev = -1, land, pos, lo_gp = -1;
	ogg_stream *s;

	for (int i = 0; i < o->ns && ti >= 0; i++)
		if (o->s[i].idx == ti)
			si = i;
	if (si < 0 || !o->s[si].rate || (o->s[si].kind != OK_OPUS && o->s[si].kind != OK_VORBIS))
		return dmx_fail(d, "Ogg: diese Spur kann nicht springen");
	s = &o->s[si];
	dmx_io_block(&d->io, 65536);
	/* bisection: the last page with a granule at or before the target lies at or after lo; pages at or after hi with
	   a granule are after the target. The first link only: its next link's first page ends the search
	   (find_stream_page), and a granule below lo's (granules only grow within a link: a later link of the same
	   serial) counts as after the target. (Pages of a later link of the same serial whose granules lie between lo's
	   and the target's cannot be told from the first link's: a bisection may land in such a link.) */
	while (hi - lo > 4 * (int64_t)OGG_PAGE_MAX) {
		int64_t mid = lo + (hi - lo) / 2, at = find_stream_page(d, o, si, mid, hi);

		if (at < 0 || o->pg_gp < lo_gp || page_us(o, s) > target) {
			hi = mid;
		} else {
			lo = at;
			lo_gp = o->pg_gp;
		}
	}
	/* then page by page: k the last one at or before the target, kprev the one before it */
	pos = lo;
	for (;;) {
		int64_t at = find_stream_page(d, o, si, pos, d->io.size);

		if (at < 0) {
			last_page = 1;                  /* (the end of the stream, or of the first link) */
			break;
		}
		if (page_us(o, s) > target)
			break;
		kprev = k;
		k = at;
		pos = at + o->pg_len;
	}
	if (k < 0) {
		land = o->data_start;               /* (before the end of the first page: from the start) */
	} else if (!last_page) {
		land = k;                           /* (the packet at the target ends on the page after k) */
	} else {
		/* k is the stream's last page: the target's packet may be the one k continues - one page earlier */
		if (kprev < 0) {
			int64_t from = k - 3 * (int64_t)OGG_PAGE_MAX;

			for (pos = from > o->data_start ? from : o->data_start; pos < k;) {
				int64_t at = find_stream_page(d, o, si, pos, k);

				if (at < 0)
					break;
				kprev = at;
				pos = at + o->pg_len;
			}
		}
		land = kprev >= 0 ? kprev : o->data_start;
	}
	dmx_io_block(&d->io, d->probe ? DMX_PROBE_BLOCK : DMX_IO_BLOCK);
	restart(o);
	o->next_page = land;
	o->dropping = 1;
	o->drop_si = si;
	o->drop_target = target;
	return 0;
}

static void ogg_close(mp_demux *d)
{
	ogg *o = d->priv;

	if (!o)
		return;
	for (int i = 0; i < o->ns; i++) {
		dmx_free(o->s[i].part);
		for (int k = 0; k < 3; k++)
			dmx_free(o->s[i].vh[k]);
	}
	dmx_free(o->pg);
	dmx_free(o);
	d->priv = NULL;
}

static const dmx_ops ogg_ops = { ogg_read, ogg_seek, ogg_close, NULL };

static int headers_done(const ogg *o)
{
	for (int i = 0; i < o->ns; i++)
		if (o->s[i].kind != OK_SKELETON && o->s[i].npkt < o->s[i].nhead)
			return 0;
	return o->ns > 0;
}

/* the last granule of every stream: from the pages of the file's last 64 KB (else its last 1 MB) */
static void read_end(mp_demux *d, ogg *o)
{
	for (int64_t win = 65536; win <= (1 << 20); win *= 16) {
		int64_t pos = d->io.size - win;
		int found = 0;

		if (pos < o->data_start)
			pos = o->data_start;
		for (;;) {
			int64_t at = find_page(d, o, pos, d->io.size);

			if (at < 0)
				break;
			if (o->pg_si >= 0 && o->pg_gp != -1) {
				o->s[o->pg_si].end_gp = o->pg_gp;
				found = 1;
			}
			pos = at + o->pg_len;
		}
		if (found || d->io.size - win <= o->data_start)
			break;
	}
	for (int i = 0; i < o->ns; i++) {
		ogg_stream *s = &o->s[i];

		if ((s->kind == OK_OPUS || s->kind == OK_VORBIS) && s->rate && s->end_gp >= 0) {
			int64_t us = dmx_rescale(s->end_gp - s->preskip, 1000000, s->rate);

			if (us != DMX_NOTS && us > d->duration_us)
				d->duration_us = us;
		}
	}
}

int dmx_ogg_open(mp_demux *d)
{
	ogg *o = dmx_zalloc(sizeof(*o));
	int64_t pos = 0;

	if (!o)
		return dmx_fail(d, "zu wenig Speicher");
	d->priv = o;
	d->ops = &ogg_ops;
	snprintf(d->format, sizeof(d->format), "Ogg");
	if (!(o->pg = dmx_alloc(OGG_PAGE_MAX)))
		return dmx_fail(d, "zu wenig Speicher");
	crc_init(o);
	o->pend = -1;
	o->pg_pos = -1;
	o->data_start = -1;
	o->heading = 1;
	/* the header phase: the first pages of the streams, then their header packets */
	for (;;) {
		int64_t at = find_page(d, o, pos, pos + OGG_SYNC_WIN);
		int si, last, lost;

		if (at < 0 || at > OGG_HEAD_BYTES)
			break;
		pos = at + o->pg_len;
		if (o->pg_flags & 2) {
			const uint8_t *lace = o->pg + 27;
			int64_t n = 0;
			uint32_t serial = rl32(o->pg + 14);

			if (headers_done(o) || o->pg_si >= 0) {
				o->data_start = at;         /* (a chained file's next link: a new serial, or one used before) */
				break;
			}
			for (int k = 0; k < o->pg_nseg; k++) {
				n += lace[k];
				if (lace[k] < 255)
					break;
			}
			new_stream(d, o, serial, o->pg + o->pg_hlen, n);
			o->pg_si = stream_of(o, serial);
		} else if (headers_done(o)) {
			o->data_start = at;
			break;
		}
		while (page_packet(o, &si, &last, &lost) == 1) {
			got_packet(d, o, si, last, lost, &(mp_packet){ 0 });
			if (headers_done(o) && o->pg_seg < o->pg_nseg) {
				/* packets behind the last header on its page: data, read from here */
				o->data_start = at;
				o->data_seg = o->pg_seg;
				o->data_off = o->pg_off;
				break;
			}
		}
		if (o->data_start >= 0)
			break;
	}
	o->heading = 0;
	if (d->ntracks == 0)
		return dmx_fail(d, "Ogg: kein bekannter Strom");
	if (o->data_start < 0)
		o->data_start = pos;
	for (int i = 0; i < o->ns; i++)
		if (o->s[i].kind == OK_VORBIS && !o->s[i].vb.ok)
			o->s[i].rate = 0;               /* (no setup header: no packet durations, no time) */
	read_end(d, o);
	if (d->duration_us < 0)
		d->duration_us = 0;
	for (int i = 0; i < o->ns; i++)
		if ((o->s[i].kind == OK_OPUS || o->s[i].kind == OK_VORBIS) && o->s[i].rate)
			d->can_seek = 1;
	snprintf(d->title, sizeof(d->title), "%s", d->tag[DMX_TAG_TITLE]);
	restart(o);
	o->next_page = o->data_start;
	return 0;
}
