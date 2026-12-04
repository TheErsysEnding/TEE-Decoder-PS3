/* dmx_flac.c - TEE Media Player PS3, containers: native FLAC (.flac; RFC 9639). Ogg FLAC is dmx_ogg.c's (named, not
   played).

   "fLaC", then metadata blocks, each with a header (the last-block flag, the type in 7 bits, the length in 24):
   STREAMINFO (the first, 34 bytes: the smallest / largest block size, the smallest / largest frame size, the sample
   rate (20 bits), channels - 1 (3), bits a sample - 1 (5), the total samples (36; 0: unknown), the MD5), PADDING,
   APPLICATION, SEEKTABLE (seek points of 18 bytes: the first sample of the frame, its offset from the first frame,
   its samples; placeholders 0xFFFFFFFFFFFFFFFF), VORBIS_COMMENT (the tags: a Vorbis comment list, little-endian
   lengths, no framing bit - read comment by comment, a long one, such as a picture, skipped unread), CUESHEET,
   PICTURE (skipped unread). An ID3v2 tag a tagger put in front of "fLaC" is skipped (its text where the comments have
   none); tags appended behind the frames (ID3v1, APEv2: dmx_end_tags) are not frames.
   Frames: a header - the sync 0xFFF8 (fixed block size) / 0xFFF9 (variable), the block size code, the sample rate
   code, the channel assignment (1 - 8 independent channels; left / side, side / right, mid / side), the sample size
   code, a reserved bit 0, the coded number (UTF-8's form: the frame number when the block size is fixed, the first
   sample's number when it varies), the block size and the rate where their codes say they follow, a CRC-8
   (polynomial 0x07) over the header -, the subframes, a CRC-16 (polynomial 0x8005) over the whole frame. Nothing
   gives a frame's length: it ends where the next one begins. A frame header here is a sync whose header parses with
   its CRC-8 right and with the stream's channels, rate, bits and blocking strategy. The frame it starts ends at the
   first such header in front of which the frame's CRC-16 is right (a gap in the numbers is a cut file, not a broken
   frame), else - the frame is broken - at the first that carries the next number, else at the first at all within
   the longest frame the stream can have; or at the end of the frames.
   Packets: the frames, header to CRC-16 (what ffmpeg's FLAC parser cuts); the track's extradata is the STREAMINFO (34
   bytes, as ffmpeg has it).
   Time: a frame's first sample: its coded number (variable block size), or its frame number x the stream's block
   size (the STREAMINFO's when its smallest and largest are equal, else the first frame's) - pts = that / rate, the
   duration its block size.
   Duration: the STREAMINFO's total samples, else the end of the last frame whose header lies in the last 64 KB.
   Seek: to the frame that holds the target. The seek table's last point at or before it and the next one behind it
   bound the search (else the first frame and the end); between them a bisection on frame headers (at a position,
   the next frame header from there - its frame ending right -, its first sample) narrows it to a few frames, then
   frames are walked forward. */
#include <string.h>
#include <stdio.h>
#include "dmx_int.h"

#define FLAC_SYNC_WIN  (64 << 10)           /* how far a resync looks for the next frame */
#define FLAC_HDR_MAX   16                   /* a frame header's bytes at most (2 + 2 + 7 + 2 + 2 + 1) */
#define FLAC_POINTS    65536                /* seek points kept at most */
#define FLAC_TAG_MAX   (64 << 10)           /* a comment longer than this is not read (a picture, not a tag) */

typedef struct {
	int var;                                /* the blocking strategy: 0 fixed, 1 variable */
	int block, rate, ch, bps;
	int64_t num;                            /* the coded number: frame (fixed) or sample (variable) */
	int len;                                /* the header's bytes */
} flac_fh;

typedef struct {
	int rate, ch, bps;                      /* the STREAMINFO's */
	int min_bs, max_bs, max_fs;
	int64_t total;                          /* samples (0: unknown) */
	int var;                                /* the stream's blocking strategy (its first frame's) */
	int64_t fixed_bs;                       /* fixed: the block size a frame number counts */
	int64_t first, end;                     /* the first frame; the end of the frames */
	int64_t frame_max;                      /* the longest a frame of the stream can be */
	int64_t next_pos;                       /* the next frame */
	int64_t *st_s, *st_o;                   /* the seek table: samples, offsets from the first frame (ascending) */
	int st_n;
	uint16_t crc16[256];
	uint8_t crc8[256];
} flacs;

/* ---- frame headers --------------------------------------------------------------------------------------------- */
/* the frame header at p (n bytes): 0 with *h when it parses, its CRC-8 is right and its channels, rate, bits and
   blocking strategy are the stream's (var < 0: either strategy); -1 */
static int parse_fh(const flacs *s, const uint8_t *p, int n, int var, flac_fh *h)
{
	static const int rates[12] = { 0, 88200, 176400, 192000, 8000, 16000, 22050, 24000, 32000, 44100, 48000, 96000 };
	static const int bits[8] = { 0, 8, 12, 0, 16, 20, 24, 32 };
	int bsc, src, ca, ssc, k, extra, c;
	int64_t v;
	unsigned crc = 0;

	if (n < 6 || p[0] != 0xFF || (p[1] & 0xFE) != 0xF8)
		return -1;
	h->var = p[1] & 1;
	if (var >= 0 && h->var != var)
		return -1;
	bsc = p[2] >> 4;
	src = p[2] & 15;
	ca = p[3] >> 4;
	ssc = (p[3] >> 1) & 7;
	if (bsc == 0 || src == 15 || ca > 10 || ssc == 3 || (p[3] & 1))
		return -1;
	/* the coded number (RFC 9639 9.1.5: 1 - 7 bytes, a frame number 31 bits at most) */
	c = p[4];
	if (!(c & 0x80)) {
		v = c;
		extra = 0;
	} else if ((c & 0xE0) == 0xC0) {
		v = c & 0x1F;
		extra = 1;
	} else if ((c & 0xF0) == 0xE0) {
		v = c & 0x0F;
		extra = 2;
	} else if ((c & 0xF8) == 0xF0) {
		v = c & 0x07;
		extra = 3;
	} else if ((c & 0xFC) == 0xF8) {
		v = c & 0x03;
		extra = 4;
	} else if ((c & 0xFE) == 0xFC) {
		v = c & 0x01;
		extra = 5;
	} else if (c == 0xFE && h->var) {
		v = 0;
		extra = 6;
	} else {
		return -1;
	}
	k = 5;
	if (k + extra + 1 > n)
		return -1;
	for (int i = 0; i < extra; i++, k++) {
		if ((p[k] & 0xC0) != 0x80)
			return -1;
		v = v << 6 | (p[k] & 0x3F);
	}
	h->num = v;
	if (bsc == 6 || bsc == 7) {
		if (k + (bsc == 7 ? 2 : 1) + 1 > n)
			return -1;
		h->block = (bsc == 6 ? p[k] : (int)rb16(p + k)) + 1;
		k += bsc == 7 ? 2 : 1;
	} else {
		h->block = bsc == 1 ? 192 : bsc <= 5 ? 576 << (bsc - 2) : 256 << (bsc - 8);
	}
	if (src >= 12) {
		if (k + (src == 12 ? 1 : 2) + 1 > n)
			return -1;
		h->rate = src == 12 ? p[k] * 1000 : src == 13 ? (int)rb16(p + k) : (int)rb16(p + k) * 10;
		k += src == 12 ? 1 : 2;
	} else {
		h->rate = src ? rates[src] : s->rate;
	}
	h->ch = ca < 8 ? ca + 1 : 2;
	h->bps = ssc ? bits[ssc] : s->bps;
	if (k + 1 > n || h->block > 65535)
		return -1;
	for (int i = 0; i < k; i++)
		crc = s->crc8[crc ^ p[i]];
	if (crc != p[k] || h->ch != s->ch || h->bps != s->bps || h->rate != s->rate)
		return -1;
	h->len = k + 1;
	return 0;
}

/* the first sample of the frame with header h */
static int64_t fh_sample(const flacs *s, const flac_fh *h)
{
	return h->var ? h->num : h->num * s->fixed_bs;
}

/* the number the frame after h carries */
static int64_t fh_next_num(const flac_fh *h)
{
	return h->var ? h->num + h->block : h->num + 1;
}

/* the frame header at pos: 0 with *h, -1 */
static int fh_at(mp_demux *d, flacs *s, int64_t pos, flac_fh *h)
{
	int got;
	const uint8_t *p;

	if (pos < s->first || pos + 6 > s->end)
		return -1;
	dmx_seek(&d->io, pos);
	p = dmx_peek(&d->io, FLAC_HDR_MAX, &got);
	if (got > s->end - pos)
		got = (int)(s->end - pos);
	return parse_fh(s, p, got, s->var, h);
}

/* the end of the frame at pos (header h): see the file's comment. Returns the end, -1 when none was found within the
   longest frame; *ok: its CRC-16 is right */
static int64_t frame_end(mp_demux *d, flacs *s, int64_t pos, const flac_fh *h, int *ok)
{
	const int64_t limit = s->end - pos < s->frame_max ? s->end : pos + s->frame_max;
	const int64_t want_num = fh_next_num(h);
	int64_t c = pos, fb_next = -1, fb_any = -1;
	unsigned crc = 0;                       /* the CRC-16 of [pos, c - 2) */
	uint8_t lag[2] = { 0, 0 };              /* the bytes at c - 2, c - 1 */

	*ok = 0;
	while (c <= limit) {
		const int want = (int)(limit - c + FLAC_HDR_MAX < d->io.cap ? limit - c + FLAC_HDR_MAX : d->io.cap);
		int got, i;
		const uint8_t *p;

		dmx_seek(&d->io, c);
		p = dmx_peek(&d->io, want, &got);
		if (got > s->end - c)
			got = (int)(s->end - c);
		for (i = 0; c + i <= limit; i++) {
			const int64_t at = c + i;
			const int left = got - i;

			/* at: a candidate end (the next frame's start); crc covers [pos, at - 2), lag holds at - 2, at - 1 */
			if (at - pos >= h->len + 3) {
				const unsigned stored = (unsigned)lag[0] << 8 | lag[1];

				if (at == s->end) {
					*ok = crc == stored;
					return at;
				}
				if (left > 0 && p[i] == 0xFF) {
					flac_fh g;

					if (left < FLAC_HDR_MAX && at + left < s->end)
						break;              /* (the header lies past this window: from here on) */
					if (parse_fh(s, p + i, left, s->var, &g) == 0) {
						if (crc == stored) {
							*ok = 1;
							return at;
						}
						if (fb_next < 0 && g.num == want_num)
							fb_next = at;
						if (fb_any < 0)
							fb_any = at;
					}
				}
			}
			if (left <= 0)
				break;
			/* the byte at - 2 joins the CRC; the byte at moves into the lag */
			if (at - pos >= 2)
				crc = (crc << 8 & 0xFFFF) ^ s->crc16[(crc >> 8) ^ lag[0]];
			lag[0] = lag[1];
			lag[1] = p[i];
		}
		if (i == 0)
			break;                          /* (a read error or the end: no progress) */
		c += i;
	}
	return fb_next >= 0 ? fb_next : fb_any;
}

/* the first frame header at or after pos (within `span` bytes) whose frame ends right (its CRC-16, or a header of
   the next number behind it): 0 with *at, *h, *end; -1 */
static int find_frame(mp_demux *d, flacs *s, int64_t pos, int64_t span, int64_t *at, flac_fh *h, int64_t *end)
{
	const int64_t limit = s->end - pos < span ? s->end : pos + span;

	if (pos < s->first)
		pos = s->first;
	while (pos + 6 <= limit) {
		int got, i;
		const uint8_t *p;

		dmx_seek(&d->io, pos);
		p = dmx_peek(&d->io, d->io.cap, &got);
		if (got > s->end - pos)
			got = (int)(s->end - pos);
		for (i = 0; i + 6 <= got && pos + i + 6 <= limit; i++) {
			const int left = got - i;
			int ok;
			int64_t e;
			flac_fh g;

			if (p[i] != 0xFF || (p[i + 1] & 0xFE) != 0xF8)
				continue;
			if (left < FLAC_HDR_MAX && pos + got < s->end)
				break;                          /* (the header runs past the window: read on from it) */
			if (parse_fh(s, p + i, left, s->var, h) < 0)
				continue;
			/* a header: its frame must end right. frame_end and fh_at move the reader: the window is gone */
			e = frame_end(d, s, pos + i, h, &ok);
			if (e > pos + i && (ok || (e < s->end && fh_at(d, s, e, &g) == 0 && g.num == fh_next_num(h)))) {
				*at = pos + i;
				*end = e;
				return 0;
			}
			i++;
			break;
		}
		if (i == 0)
			return -1;                          /* (a read error: no progress) */
		pos += i;
	}
	return -1;
}

/* ---- reading --------------------------------------------------------------------------------------------------- */
static int flac_read(mp_demux *d, mp_packet *p)
{
	flacs *s = d->priv;
	flac_fh h;
	int64_t e;
	int ok;
	uint8_t *pk;

	if (!d->enabled[0])
		return 0;
	for (;;) {
		if (s->next_pos >= s->end)
			return 0;
		if (fh_at(d, s, s->next_pos, &h) == 0 && (e = frame_end(d, s, s->next_pos, &h, &ok)) > s->next_pos)
			break;
		/* not a frame here (a broken stretch): the next one that ends right */
		{
			int64_t at, end2;

			if (find_frame(d, s, s->next_pos + 1, FLAC_SYNC_WIN + s->frame_max, &at, &h, &end2) < 0)
				return 0;
			s->next_pos = at;
		}
	}
	if (!(pk = dmx_pkt_room(d, e - s->next_pos)))
		return -1;
	dmx_seek(&d->io, s->next_pos);
	if (dmx_readx(&d->io, pk, e - s->next_pos) < 0)
		return d->io.err ? dmx_fail(d, "FLAC: Lesefehler") : 0;
	p->track = 0;
	p->data = pk;
	p->size = (int)(e - s->next_pos);
	p->pos = s->next_pos;
	p->key = 1;
	p->pts_us = p->dts_us = dmx_rescale(fh_sample(s, &h), 1000000, s->rate);
	p->duration_us = dmx_rescale(h.block, 1000000, s->rate);
	s->next_pos = e;
	return 1;
}

/* ---- seeking --------------------------------------------------------------------------------------------------- */
static int flac_seek(mp_demux *d, int64_t target)
{
	flacs *s = d->priv;
	int64_t ts, lo, hi, step;
	flac_fh h;

	/* the sample at the target (pts = sample / rate rounded to us: the frame whose pts is the last at or before the
	   target holds this sample, or ends right before it - the walk below checks the pts) */
	ts = target <= 0 ? 0 : dmx_rescale(target, s->rate, 1000000);
	if (ts == DMX_NOTS || ts < 0)
		ts = INT64_MAX / 4;
	while (ts > 0 && dmx_rescale(ts, 1000000, s->rate) > target)
		ts--;
	/* the bounds: the first frame and the end, narrowed by the seek table - its last point at or before the sample
	   (when a frame of that sample is there: a few points back at most) and the next point behind it */
	if (fh_at(d, s, s->first, &h) < 0)
		return dmx_fail(d, "FLAC: kein Rahmen am Anfang");
	lo = s->first;
	hi = s->end;
	{
		int i = 0;

		while (i < s->st_n && s->st_s[i] <= ts)
			i++;
		for (int j = i - 1; j >= 0 && j >= i - 4; j--) {
			const int64_t at = s->first + s->st_o[j];

			if (at > lo && at < s->end && fh_at(d, s, at, &h) == 0 && fh_sample(s, &h) == s->st_s[j]) {
				lo = at;
				break;
			}
		}
		if (i < s->st_n && s->first + s->st_o[i] > lo && s->first + s->st_o[i] < hi)
			hi = s->first + s->st_o[i];
	}
	/* bisection on frame headers while the stretch holds more than a few frames */
	step = s->max_fs > 0 ? s->max_fs : s->frame_max / 4;
	if (step < 4096)
		step = 4096;
	while (hi - lo > 4 * step) {
		const int64_t mid = lo + (hi - lo) / 2;
		int64_t at, e;

		if (find_frame(d, s, mid, hi - mid, &at, &h, &e) < 0 || at >= hi) {
			hi = mid;
			continue;
		}
		if (fh_sample(s, &h) <= ts) {
			lo = at;
		} else {
			hi = at;
		}
	}
	/* forward frame by frame: the last frame whose pts is at or before the target */
	if (fh_at(d, s, lo, &h) < 0)
		return dmx_fail(d, "FLAC: kein Rahmen zum Springen");
	for (;;) {
		flac_fh g;
		int ok;
		int64_t e = frame_end(d, s, lo, &h, &ok), np = e;

		if (e <= lo || e >= s->end)
			break;
		if (fh_at(d, s, e, &g) < 0) {
			int64_t at, end2;

			if (find_frame(d, s, e + 1, FLAC_SYNC_WIN + s->frame_max, &at, &g, &end2) < 0)
				break;
			np = at;
		}
		if (dmx_rescale(fh_sample(s, &g), 1000000, s->rate) > target)
			break;
		lo = np;
		h = g;
	}
	s->next_pos = lo;
	return 0;
}

static void flac_close(mp_demux *d)
{
	flacs *s = d->priv;

	if (s) {
		dmx_free(s->st_s);
		dmx_free(s->st_o);
		dmx_free(s);
	}
	d->priv = NULL;
}

static const dmx_ops flac_ops = { flac_read, flac_seek, flac_close, NULL };

/* ---- open ------------------------------------------------------------------------------------------------------ */
/* VORBIS_COMMENT: n bytes at pos, comment by comment (a comment longer than FLAC_TAG_MAX is skipped unread) */
static void read_comments(mp_demux *d, int64_t pos, int64_t n)
{
	dmx_io *io = &d->io;
	const int64_t end = pos + n;
	int got;
	const uint8_t *p;
	int64_t count;

	dmx_seek(io, pos);
	p = dmx_peek(io, 4, &got);
	if (got < 4)
		return;
	pos += 4 + (int64_t)rl32(p);                /* (the vendor string) */
	if (pos + 4 > end)
		return;
	dmx_seek(io, pos);
	p = dmx_peek(io, 4, &got);
	if (got < 4)
		return;
	count = rl32(p);
	pos += 4;
	for (int64_t i = 0; i < count && pos + 4 <= end; i++) {
		int64_t len;

		dmx_seek(io, pos);
		p = dmx_peek(io, 4, &got);
		if (got < 4)
			return;
		len = rl32(p);
		pos += 4;
		if (len > end - pos)
			return;
		if (len > 0 && len <= FLAC_TAG_MAX && len <= io->cap) {
			const uint8_t *eq;

			dmx_seek(io, pos);
			p = dmx_peek(io, (int)len, &got);
			if (got == len && (eq = memchr(p, '=', (size_t)len))) {
				const int key = dmx_tag_key(p, eq - p);

				if (key >= 0)
					dmx_tag_set(d, key, eq + 1, len - (eq - p) - 1, DMX_TXT_UTF8, 2);
			}
		}
		pos += len;
	}
}

int dmx_flac_open(mp_demux *d, int64_t start)
{
	dmx_io *io = &d->io;
	flacs *s = dmx_zalloc(sizeof(*s));
	uint8_t si[34];
	mp_track *t;
	flac_fh h;
	int64_t pos = 0, at, e;
	int got, last = 0, have_si = 0;
	const uint8_t *p;

	if (!s)
		return dmx_fail(d, "zu wenig Speicher");
	d->priv = s;
	d->ops = &flac_ops;
	snprintf(d->format, sizeof(d->format), "FLAC");
	for (int i = 0; i < 256; i++) {
		unsigned c8 = (unsigned)i, c16 = (unsigned)i << 8;

		for (int b = 0; b < 8; b++) {
			c8 = c8 & 0x80 ? (c8 << 1 ^ 0x07) & 0xFF : c8 << 1 & 0xFF;
			c16 = c16 & 0x8000 ? (c16 << 1 ^ 0x8005) & 0xFFFF : c16 << 1 & 0xFFFF;
		}
		s->crc8[i] = (uint8_t)c8;
		s->crc16[i] = (uint16_t)c16;
	}
	/* ID3v2 tags in front (not FLAC's, but taggers put them there): their text where the comments have none */
	for (int k = 0; k < 8 && pos + 10 <= start; k++) {
		int64_t len;

		dmx_seek(io, pos);
		p = dmx_peek(io, 10, &got);
		if (!(len = dmx_id3v2_len(p, got)))
			break;
		{
			const int64_t n = len < (1 << 20) ? len : (1 << 20);
			uint8_t *b = dmx_alloc((size_t)n);

			dmx_seek(io, pos);
			if (b && dmx_readx(io, b, n) == 0)
				dmx_id3v2_tags(d, b, n, 1);
			dmx_free(b);
		}
		pos += len;
	}
	dmx_seek(io, start);
	p = dmx_peek(io, 4, &got);
	if (got < 4 || memcmp(p, "fLaC", 4))
		return dmx_fail(d, "FLAC: kein fLaC");
	/* the metadata blocks */
	pos = start + 4;
	for (int k = 0; !last; k++) {
		int type;
		int64_t len;

		dmx_seek(io, pos);
		p = dmx_peek(io, 4, &got);
		if (got < 4 || k >= 4096)
			return dmx_fail(d, "FLAC: Metadaten abgeschnitten");
		last = p[0] >> 7;
		type = p[0] & 0x7F;
		len = rb24(p + 1);
		pos += 4;
		if (pos + len > io->size)
			return dmx_fail(d, "FLAC: Metadaten abgeschnitten");
		if (k == 0 && (type != 0 || len != 34))
			return dmx_fail(d, "FLAC: kein STREAMINFO");
		if (type == 0 && k == 0) {
			dmx_seek(io, pos);
			if (dmx_readx(io, si, 34) < 0)
				return dmx_fail(d, "FLAC: Lesefehler");
			have_si = 1;
		} else if (type == 3 && !s->st_n && len >= 18) {
			/* SEEKTABLE: the points in ascending order (placeholders and any out of order left out) */
			const int64_t n = len / 18 < FLAC_POINTS ? len / 18 : FLAC_POINTS;

			s->st_s = dmx_alloc((size_t)n * sizeof(int64_t));
			s->st_o = dmx_alloc((size_t)n * sizeof(int64_t));
			if (!s->st_s || !s->st_o)
				return dmx_fail(d, "zu wenig Speicher");
			dmx_seek(io, pos);
			for (int64_t i = 0; i < n; i++) {
				uint8_t pt[18];
				uint64_t smp, off;

				if (dmx_readx(io, pt, 18) < 0)
					break;
				smp = rb64(pt);
				off = rb64(pt + 8);
				if (smp == UINT64_MAX || smp > (uint64_t)INT64_MAX / 4 || off > (uint64_t)INT64_MAX / 4)
					continue;
				if (s->st_n && ((int64_t)smp <= s->st_s[s->st_n - 1] || (int64_t)off <= s->st_o[s->st_n - 1]))
					continue;
				s->st_s[s->st_n] = (int64_t)smp;
				s->st_o[s->st_n] = (int64_t)off;
				s->st_n++;
			}
		} else if (type == 4) {
			read_comments(d, pos, len);
		}
		pos += len;                             /* (PICTURE, PADDING and the rest: not read) */
	}
	if (!have_si)
		return dmx_fail(d, "FLAC: kein STREAMINFO");
	s->min_bs = (int)rb16(si);
	s->max_bs = (int)rb16(si + 2);
	s->max_fs = (int)rb24(si + 7);
	s->rate = (int)(rb24(si + 10) >> 4);
	s->ch = ((si[12] >> 1) & 7) + 1;
	s->bps = ((si[12] & 1) << 4 | si[13] >> 4) + 1;
	s->total = (int64_t)(si[13] & 15) << 32 | rb32(si + 14);
	if (s->rate <= 0 || s->bps < 4)
		return dmx_fail(d, "FLAC: STREAMINFO ungültig (%d Hz, %d Bit)", s->rate, s->bps);
	/* the frames: from the first behind the metadata to the tags behind them */
	s->first = pos;
	s->end = dmx_end_tags(d, pos, io->size, 0);
	{
		const int64_t bs = s->max_bs >= 16 ? s->max_bs : 65535;

		/* (the longest frame: every subframe verbatim - its header, wasted bits, the side channel a bit wider -, or
		   the STREAMINFO's largest frame when that says more) */
		s->frame_max = FLAC_HDR_MAX + (int64_t)s->ch * (8 + (bs * (s->bps + 1) + 7) / 8) + 2 + 64;
		if (s->max_fs + 64 > s->frame_max)
			s->frame_max = s->max_fs + 64;
	}
	s->var = -1;
	s->fixed_bs = s->min_bs == s->max_bs && s->min_bs >= 16 ? s->min_bs : 0;
	if (s->first + 6 <= s->end) {
		if (find_frame(d, s, s->first, FLAC_SYNC_WIN + s->frame_max, &at, &h, &e) < 0)
			return dmx_fail(d, "FLAC: kein Rahmen");
		s->first = at;
		s->var = h.var;
		if (!s->fixed_bs)
			s->fixed_bs = h.block;
	} else {
		s->var = 0;
		s->fixed_bs = s->min_bs > 0 ? s->min_bs : 4096;
	}
	s->next_pos = s->first;
	t = dmx_new_track(d, MP_TRACK_AUDIO);
	t->codec = MP_ACODEC_FLAC;
	dmx_set_name(t, "FLAC");
	t->sample_rate = s->rate;
	t->channels = s->ch;
	t->is_default = 1;
	snprintf(t->language, sizeof(t->language), "und");
	if (dmx_set_extra(d, 0, si, 34) < 0)
		return dmx_fail(d, "zu wenig Speicher");
	/* duration: the total, else the end of the last frame found in the last 64 KB */
	if (s->total > 0) {
		d->duration_us = dmx_rescale(s->total, 1000000, s->rate);
	} else if (s->first + 6 <= s->end) {
		int64_t q = s->end - FLAC_SYNC_WIN > s->first ? s->end - FLAC_SYNC_WIN : s->first, best = -1;

		while (find_frame(d, s, q, s->end - q, &at, &h, &e) == 0) {
			best = fh_sample(s, &h) + h.block;
			q = e;
		}
		d->duration_us = best > 0 ? dmx_rescale(best, 1000000, s->rate) : 0;
	}
	if (d->duration_us == DMX_NOTS)
		d->duration_us = 0;
	d->can_seek = 1;
	snprintf(d->title, sizeof(d->title), "%s", d->tag[DMX_TAG_TITLE]);
	dmx_seek(io, s->first);
	return 0;
}
