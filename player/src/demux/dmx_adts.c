/* dmx_adts.c - TEE Media Player PS3, containers: ADTS AAC (.aac; ISO/IEC 13818-7 6.2, ISO/IEC 14496-3 1.A.3.2).

   A stream of frames, each with a 7-byte header (syncword 0xFFF, layer 0, profile, sampling frequency index, channel
   configuration, frame length, number of raw data blocks) and 2 more bytes of CRC (and block positions) when
   protection_absent is 0. ID3v2 tags in front are skipped (and read for the tags); an ID3v1 tag (and an APEv2 tag)
   at the end is not stream (ID3v1 gives tags when there is no ID3v2).
   Open: the first frame must be followed by a second of the same stream (sync on two headers in a row). The track:
   AAC, its rate and channels from the header, the AudioSpecificConfig made from it as extradata (object type =
   profile + 1, the frequency index, the channel configuration). Packets are the frames' raw data without the ADTS
   header - with that AudioSpecificConfig they are what an MP4 or Matroska file carries, and mp_adec decodes them the
   same way (ffmpeg's aac_adtstoasc makes the same packets and config).
   Channel configuration 0: the channels are in a program_config_element, the first element of the first frame (where
   ffmpeg's muxer writes it): it is copied into the AudioSpecificConfig and taken out of the first packet, as
   aac_adtstoasc does (a decoder that starts after a seek knows the channels too); without one the track is refused
   (dmx_check_aac).
   A frame with several raw data blocks: with protection (CRC) its header gives the blocks' positions - one packet a
   block, each block's CRC left out; without, the blocks cannot be told apart (a decoder would play the first only):
   the track is refused when the frames read at open have several, else such a frame stays one packet.
   Time: no time stamps in ADTS: pts = the count of raw data blocks before the packet x 1024 samples at the header's
   rate (ffmpeg's numbers). Duration: counted exactly when the frames are at most 128 KB, else estimated from the
   average frame size at the start, the middle and the end; exact once reading or a seek has walked to the end.
   Seek: to the frame whose pts is the last at or before the target. The frames' positions are noted (every 32nd)
   while reading and seeking, so that a seek walks only from the nearest note; beyond what was walked it scans the
   headers forward (bytes read, not decoded); more than 32 MB ahead it jumps by the average frame size and syncs
   again, and the time stamps from there on are estimates (a scan would read the whole file). Bytes that are not frames
   of the stream (a broken stretch) are passed by syncing on the next frame followed by another; the count goes on. */
#include <string.h>
#include <stdio.h>
#include "dmx_int.h"

#define ADTS_STEP     32                    /* a position noted every 32 frames */
#define ADTS_EXACT    (128 << 10)           /* frames up to this many bytes are counted at open */
#define ADTS_SYNC_WIN (64 << 10)            /* how far a resync looks */

int64_t dmx_adts_scan_max = 32 << 20;       /* a seek scans at most this far before it jumps (tests lower it) */

static const int adts_rates[13] = { 96000, 88200, 64000, 48000, 44100, 32000, 24000, 22050, 16000, 12000, 11025, 8000,
                                    7350 };
static const int adts_channels[8] = { 0, 1, 2, 3, 4, 5, 6, 8 };

typedef struct {
	int id, prot_absent, profile, sfi, chcfg, len, blocks;
} adts_hdr;

typedef struct { int64_t pos, idx; } adts_mark;   /* frame number k * ADTS_STEP: its position, its block index */

typedef struct {
	adts_hdr fixed;                         /* the stream's first header (the fields that must not change) */
	int rate;
	int64_t first, end;                     /* the first frame; the end of the frames */
	int64_t next_pos, next_frame, next_idx; /* the next frame: position, number (-1: unknown), block index */
	int est;                                /* the time stamps are estimates (after a jump) */
	adts_mark *mk;                          /* frames 0, STEP, 2 STEP ... (contiguous from frame 0) */
	int64_t nmk, mk_cap;
	int64_t scan_pos, scan_frame, scan_idx; /* every frame before scan_pos is known: the frontier */
	int scan_done;                          /* the frontier reached the end */
	int64_t avg_q;                          /* bytes a raw data block, about, in 1/65536 (integers: no float in
	                                           the structure - dmx_int.h) */
	int blk;                                /* the next raw data block of the frame at next_pos (a split frame) */
	int pce_skip;                           /* bytes of the first frame's first block that are its PCE (in the ASC) */
	int unsplit;                            /* a frame of several blocks without CRC was seen */
} adts;

static int parse_hdr(const uint8_t *p, int n, adts_hdr *h)
{
	if (n < 7 || p[0] != 0xFF || (p[1] & 0xF6) != 0xF0)
		return -1;
	h->id = (p[1] >> 3) & 1;
	h->prot_absent = p[1] & 1;
	h->profile = p[2] >> 6;
	h->sfi = (p[2] >> 2) & 15;
	h->chcfg = (p[2] & 1) << 2 | p[3] >> 6;
	h->len = (p[3] & 3) << 11 | p[4] << 3 | p[5] >> 5;
	h->blocks = p[6] & 3;
	if (h->sfi >= 13 || h->len <= 7 + (h->prot_absent ? 0 : 2 * h->blocks + 2))
		return -1;
	return 0;
}

/* the header's length: 7, with protection the block positions and the CRC */
static int hdr_len(const adts_hdr *h)
{
	return 7 + (h->prot_absent ? 0 : 2 * h->blocks + 2);
}

static int same_stream(const adts_hdr *a, const adts_hdr *b)
{
	return a->id == b->id && a->prot_absent == b->prot_absent && a->profile == b->profile && a->sfi == b->sfi &&
	       a->chcfg == b->chcfg;
}

int dmx_adts_detect(const uint8_t *p, int len)
{
	adts_hdr a, b;

	return parse_hdr(p, len, &a) == 0 && a.len + 7 <= len && parse_hdr(p + a.len, len - a.len, &b) == 0 &&
	       same_stream(&a, &b);
}

/* the header of the frame at pos when it is one of the stream's and complete before the end; 0, -1 */
static int frame_at(mp_demux *d, adts *a, int64_t pos, adts_hdr *h)
{
	int got;
	const uint8_t *p;

	if (pos < a->first || pos + 7 > a->end)
		return -1;
	dmx_seek(&d->io, pos);
	p = dmx_peek(&d->io, 9, &got);
	if (parse_hdr(p, got, h) < 0 || !same_stream(h, &a->fixed) || pos + h->len > a->end)
		return -1;
	if (h->blocks && h->prot_absent)
		a->unsplit = 1;
	return 0;
}

/* a protected frame of several raw data blocks: off[0 .. blocks + 1], the blocks' starts from the end of the header
   (raw_data_block_position[i]: from the first block's start, ISO/IEC 13818-7 6.2.1) and the end; every block is
   followed by its 2-byte CRC. 0, -1 when they do not fit the frame */
static int block_offsets(mp_demux *d, int64_t pos, const adts_hdr *h, int off[5])
{
	const int hl = hdr_len(h);
	int got;
	const uint8_t *p;

	dmx_seek(&d->io, pos);
	p = dmx_peek(&d->io, hl, &got);
	if (got < hl)
		return -1;
	off[0] = 0;
	for (int i = 1; i <= h->blocks; i++)
		off[i] = (int)rb16(p + 7 + 2 * (i - 1));
	off[h->blocks + 1] = h->len - hl;
	for (int i = 0; i <= h->blocks; i++)
		if (off[i + 1] - off[i] < 3)            /* (a block of a byte at least, and its CRC) */
			return -1;
	return 0;
}

/* the first position at or after pos (within ADTS_SYNC_WIN) where a frame of the stream is followed by another (or
   ends exactly at the end): 0 with *out, -1 */
static int resync(mp_demux *d, adts *a, int64_t pos, int64_t *out)
{
	int64_t limit = pos + ADTS_SYNC_WIN;

	if (pos < a->first)
		pos = a->first;
	for (; pos + 7 <= a->end && pos < limit; pos++) {
		adts_hdr h, h2;

		/* (frame_at peeks the reader's buffer: a file read only when the position leaves it) */
		if (frame_at(d, a, pos, &h) < 0)
			continue;
		if (pos + h.len == a->end || frame_at(d, a, pos + h.len, &h2) == 0) {
			*out = pos;
			return 0;
		}
	}
	return -1;
}

/* the frontier moves over the frame at pos (number scan_frame): a mark every ADTS_STEP frames; 0, -1 when there is
   no memory for the mark (the frontier stays: the caller ends in an error) */
static int note_frame(adts *a, int64_t pos, const adts_hdr *h)
{
	if (a->scan_frame % ADTS_STEP == 0 && a->scan_frame / ADTS_STEP == a->nmk) {
		if (dmx_grow((void **)&a->mk, &a->mk_cap, a->nmk + 1, sizeof(adts_mark)) < 0)
			return -1;
		a->mk[a->nmk].pos = pos;
		a->mk[a->nmk].idx = a->scan_idx;
		a->nmk++;
	}
	a->scan_pos = pos + h->len;
	a->scan_frame++;
	a->scan_idx += h->blocks + 1;
	return 0;
}

static void end_reached(mp_demux *d, adts *a)
{
	if (a->scan_done)
		return;
	a->scan_done = 1;
	d->duration_us = dmx_rescale(a->scan_idx * 1024, 1000000, a->rate);
}

/* walks the frontier forward over at most `bytes` bytes or until a frame's block index passes stop_idx; 0 when it
   stopped for the index, 1 at the end, -1 when the byte budget ran out, -2 without memory */
static int scan(mp_demux *d, adts *a, int64_t stop_idx, int64_t bytes)
{
	int64_t from = a->scan_pos;

	/* (the frames lie back to back: every block of the file is needed, the reader's full blocks are the cheapest) */
	for (;;) {
		adts_hdr h;

		if (a->scan_done)
			return 1;
		if (a->scan_idx > stop_idx)
			return 0;
		if (a->scan_pos - from > bytes)
			return -1;
		if (frame_at(d, a, a->scan_pos, &h) < 0) {
			int64_t at;

			/* a broken stretch: on from the stream's next frame (not frames: the count goes on), else the end */
			if (a->scan_pos + 7 <= a->end && resync(d, a, a->scan_pos + 1, &at) == 0 && at > a->scan_pos)
				a->scan_pos = at;
			else
				end_reached(d, a);
			continue;
		}
		if (note_frame(a, a->scan_pos, &h) < 0)
			return -2;
	}
}

/* the frame at next_pos is done: the next one (the frontier moved over it when reading was there) */
static int frame_done(mp_demux *d, adts *a, const adts_hdr *h)
{
	if (a->next_frame >= 0 && a->next_frame == a->scan_frame && a->next_pos == a->scan_pos && !a->est &&
	    note_frame(a, a->next_pos, h) < 0)
		return dmx_fail(d, "zu wenig Speicher");
	a->next_pos += h->len;
	a->next_idx += h->blocks + 1;
	if (a->next_frame >= 0)
		a->next_frame++;
	a->blk = 0;
	return 0;
}

static int adts_read(mp_demux *d, mp_packet *p)
{
	adts *a = d->priv;
	adts_hdr h;
	int hl, split, off[5] = { 0 };
	int64_t size, from;
	uint8_t *pk;

	if (!d->enabled[0])
		return 0;
	for (;;) {
		if (frame_at(d, a, a->next_pos, &h) < 0) {
			int64_t at;
			const int front = a->next_frame >= 0 && a->next_frame == a->scan_frame && a->next_pos == a->scan_pos &&
			                  !a->est;

			if (resync(d, a, a->next_pos + 1, &at) < 0 || frame_at(d, a, at, &h) < 0) {
				/* the end: when everything before was read from the frontier on, the count is the duration */
				if (front)
					end_reached(d, a);
				return 0;
			}
			/* a broken stretch skipped (not frames: the count goes on, the frames numbered as scan() numbers them) */
			if (front)
				a->scan_pos = at;
			a->next_pos = at;
			a->blk = 0;
		}
		hl = hdr_len(&h);
		split = h.blocks > 0 && !h.prot_absent;
		if (!split || block_offsets(d, a->next_pos, &h, off) == 0)
			break;
		/* block positions that do not fit the frame: its blocks are not returned (their time passes) */
		if (frame_done(d, a, &h) < 0)
			return -1;
	}
	if (a->blk > h.blocks || !split)
		a->blk = 0;
	if (split) {
		from = a->next_pos + hl + off[a->blk];
		size = off[a->blk + 1] - off[a->blk] - 2;
	} else {
		from = a->next_pos + hl;
		size = h.len - hl;
	}
	if (a->next_pos == a->first && a->blk == 0 && a->pce_skip > 0 && size > a->pce_skip) {
		from += a->pce_skip;                    /* (the first packet without the PCE: it is in the extradata) */
		size -= a->pce_skip;
	}
	if (!(pk = dmx_pkt_room(d, size)))
		return -1;
	dmx_seek(&d->io, from);
	if (dmx_readx(&d->io, pk, size) < 0)
		return d->io.err ? dmx_fail(d, "AAC: Lesefehler") : 0;
	p->track = 0;
	p->data = pk;
	p->size = (int)size;
	p->pos = a->blk ? from : a->next_pos;
	p->key = 1;
	p->pts_us = p->dts_us = dmx_rescale((a->next_idx + a->blk) * 1024, 1000000, a->rate);
	p->duration_us = dmx_rescale((int64_t)(split ? 1 : h.blocks + 1) * 1024, 1000000, a->rate);
	if (split && a->blk < h.blocks)
		a->blk++;
	else if (frame_done(d, a, &h) < 0)
		return -1;
	return 1;
}

/* raw data blocks in n bytes at the average size, rounded (a->avg_q > 0) */
static int64_t blocks_in(const adts *a, int64_t n)
{
	if (n <= 0)
		return 0;
	if (n < (INT64_MAX >> 17))
		return ((n << 16) + a->avg_q / 2) / a->avg_q;
	return n / ((a->avg_q >> 16) + 1);
}

static int adts_seek(mp_demux *d, int64_t target)
{
	adts *a = d->priv;
	int64_t b, lo, hi, m, pos, idx, frame;

	/* the block index whose pts is the last at or before the target */
	b = target <= 0 ? 0 : dmx_rescale(target, a->rate, 1024 * (int64_t)1000000);
	if (b == DMX_NOTS || b < 0 || b > INT64_MAX / 4096)
		b = target <= 0 ? 0 : INT64_MAX / 4096;
	while (b > 0 && dmx_rescale(b * 1024, 1000000, a->rate) > target)
		b--;
	for (;;) {                                  /* (the pts are rounded to us) */
		int64_t nx = dmx_rescale((b + 1) * 1024, 1000000, a->rate);

		if (nx == DMX_NOTS || nx > target || b >= INT64_MAX / 4096)
			break;
		b++;
	}
	/* beyond what was walked: scan forward (or jump when that is far) */
	if (!a->scan_done && a->scan_idx <= b) {
		const int64_t nb = b - a->scan_idx;
		const int64_t ahead = nb > (INT64_MAX >> 17) / a->avg_q ? INT64_MAX >> 1 : nb * a->avg_q >> 16;

		if (ahead > dmx_adts_scan_max) {
			/* aimed two frames before frame b (the resync takes the next frame boundary), then forward to b */
			const int64_t aim = ahead - (2 * a->avg_q >> 16);
			int64_t at, want = aim < a->end - a->scan_pos ? a->scan_pos + aim : a->end;

			if (want > a->end - ADTS_SYNC_WIN)
				want = a->end - ADTS_SYNC_WIN;  /* (at the end: the last stretch, then its last frame) */
			if (want < a->scan_pos)
				want = a->scan_pos;
			if (resync(d, a, want, &at) == 0) {
				int64_t idx = a->scan_idx + blocks_in(a, at - a->scan_pos);
				adts_hdr h, h2;

				while (frame_at(d, a, at, &h) == 0 && idx + h.blocks + 1 <= b &&
				       frame_at(d, a, at + h.len, &h2) == 0) {
					at += h.len;
					idx += h.blocks + 1;
				}
				a->next_pos = at;
				a->next_idx = idx;
				a->next_frame = -1;
				a->est = 1;
				goto block;
			}
		}
		if (scan(d, a, b, INT64_MAX / 2) == -2)
			return dmx_fail(d, "zu wenig Speicher");
	}
	/* from the last mark at or before b, frame by frame */
	if (a->nmk == 0)
		return dmx_fail(d, "AAC: kein Rahmen zum Springen");
	lo = 0;
	hi = a->nmk - 1;
	while (lo < hi) {
		m = (lo + hi + 1) / 2;
		if (a->mk[m].idx <= b)
			lo = m;
		else
			hi = m - 1;
	}
	pos = a->mk[lo].pos;
	idx = a->mk[lo].idx;
	frame = lo * ADTS_STEP;
	for (;;) {
		adts_hdr h;
		int64_t np = 0, ni;

		if (frame_at(d, a, pos, &h) < 0)
			break;
		ni = idx + h.blocks + 1;
		if (ni > b || frame + 1 >= a->scan_frame)
			break;                          /* (the next frame starts after b, or is not known) */
		np = pos + h.len;
		if (frame_at(d, a, np, &h) < 0 && (resync(d, a, np + 1, &np) < 0 || frame_at(d, a, np, &h) < 0))
			break;                          /* (a broken stretch: the next frame as the frontier found it) */
		pos = np;
		idx = ni;
		frame++;
	}
	a->next_pos = pos;
	a->next_idx = idx;
	a->next_frame = frame;
	a->est = 0;
block:
	/* a split frame: from the block at b */
	a->blk = 0;
	{
		adts_hdr h;

		if (frame_at(d, a, a->next_pos, &h) == 0 && h.blocks > 0 && !h.prot_absent && b > a->next_idx)
			a->blk = (int)(b - a->next_idx < h.blocks ? b - a->next_idx : h.blocks);
	}
	return 0;
}

static void adts_close(mp_demux *d)
{
	adts *a = d->priv;

	if (a) {
		dmx_free(a->mk);
		dmx_free(a);
	}
	d->priv = NULL;
}

static const dmx_ops adts_ops = { adts_read, adts_seek, adts_close, NULL };

/* the bytes a raw data block takes on average in the frames from pos on (within 64 KB): bytes, blocks */
static void sample_frames(mp_demux *d, adts *a, int64_t pos, int64_t *bytes, int64_t *blocks)
{
	int64_t at, end;
	adts_hdr h;

	if (resync(d, a, pos, &at) < 0)
		return;
	end = at + 65536;
	while (at < end && frame_at(d, a, at, &h) == 0) {
		*bytes += h.len;
		*blocks += h.blocks + 1;
		at += h.len;
	}
}

int dmx_adts_open(mp_demux *d, int64_t start)
{
	dmx_io *io = &d->io;
	adts *a = dmx_zalloc(sizeof(*a));
	adts_hdr h;
	int got;
	const uint8_t *p;
	mp_track *t;
	uint8_t asc[2 + DMX_PCE_MAX];
	int64_t pos = 0;
	int asc_len = 2;

	if (!a)
		return dmx_fail(d, "zu wenig Speicher");
	d->priv = a;
	d->ops = &adts_ops;
	snprintf(d->format, sizeof(d->format), "AAC");
	/* ID3v2 tags in front: their text */
	for (int k = 0; k < 4 && pos + 10 <= start; k++) {
		int64_t len;

		dmx_seek(io, pos);
		p = dmx_peek(io, 10, &got);
		if (!(len = dmx_id3v2_len(p, got)))
			break;
		{
			int64_t n = len < (1 << 20) ? len : (1 << 20);
			uint8_t *b = dmx_alloc((size_t)n);

			dmx_seek(io, pos);
			if (b && dmx_readx(io, b, n) == 0)
				dmx_id3v2_tags(d, b, n, 2);
			dmx_free(b);
		}
		pos += len;
	}
	/* the end of the frames: before an ID3v1 tag and an APEv2 tag */
	a->first = start;
	a->end = io->size;
	if (a->end - a->first >= 128 + 7) {
		dmx_seek(io, a->end - 128);
		p = dmx_peek(io, 128, &got);
		if (got == 128 && p[0] == 'T' && p[1] == 'A' && p[2] == 'G') {
			dmx_id3v1_tags(d, p, 1);
			a->end -= 128;
		}
	}
	if (a->end - a->first >= 32 + 7) {
		dmx_seek(io, a->end - 32);
		p = dmx_peek(io, 32, &got);
		if (got == 32 && !memcmp(p, "APETAGEX", 8)) {
			int64_t n = (int64_t)rl32(p + 12) + ((rl32(p + 20) & 0x80000000u) ? 32 : 0);

			if (n >= 32 && n <= a->end - a->first - 7)
				a->end -= n;
		}
	}
	/* the first frame (its header the stream's) and the one after it */
	dmx_seek(io, start);
	p = dmx_peek(io, 9, &got);
	if (parse_hdr(p, got, &a->fixed) < 0 || frame_at(d, a, start, &h) < 0)
		return dmx_fail(d, "AAC: kein ADTS-Rahmen");
	if (start + h.len != a->end) {
		adts_hdr h2;

		if (frame_at(d, a, start + h.len, &h2) < 0)
			return dmx_fail(d, "AAC: kein zweiter ADTS-Rahmen");
	}
	a->rate = adts_rates[h.sfi];
	a->next_pos = a->scan_pos = start;
	a->next_frame = a->next_idx = a->scan_frame = a->scan_idx = 0;
	if (note_frame(a, start, &h) < 0)           /* (frame 0's mark) */
		return dmx_fail(d, "zu wenig Speicher");
	a->scan_pos = start;                        /* (the frontier stays at frame 0: note_frame moved it) */
	a->scan_frame = 0;
	a->scan_idx = 0;
	t = dmx_new_track(d, MP_TRACK_AUDIO);
	t->codec = MP_ACODEC_AAC;
	dmx_set_name(t, "AAC");
	t->sample_rate = a->rate;
	t->channels = adts_channels[h.chcfg];
	t->is_default = 1;
	snprintf(t->language, sizeof(t->language), "und");
	d->aac_aot[0] = h.profile + 1;
	asc[0] = (uint8_t)((h.profile + 1) << 3 | h.sfi >> 1);
	asc[1] = (uint8_t)((h.sfi & 1) << 7 | h.chcfg << 3);
	if (h.chcfg == 0) {
		/* the program_config_element of the first frame's first block: into the AudioSpecificConfig (behind its
		   GASpecificConfig's three 0 bits), taken out of the first packet */
		uint8_t raw[DMX_PCE_MAX + 16];
		const int hl = hdr_len(&h), n = h.len - hl < (int)sizeof(raw) ? h.len - hl : (int)sizeof(raw);
		int ch = 0, pl;
		dmx_bits b;

		dmx_seek(io, start + hl);
		if (n > 0 && dmx_readx(io, raw, n) == 0) {
			dmx_bits_init(&b, raw, n);
			if (dmx_u(&b, 3) == 5 && (pl = dmx_copy_pce(&b, asc + 2, DMX_PCE_MAX, &ch)) > 0 && ch > 0 &&
			    b.pos / 8 < n) {
				asc_len = 2 + pl;
				a->pce_skip = (int)(b.pos / 8);
				t->channels = ch;
			}
		}
	}
	if (dmx_set_extra(d, 0, asc, asc_len) < 0)
		return dmx_fail(d, "zu wenig Speicher");
	/* duration: counted when short, else estimated from three stretches */
	if (a->end - a->first <= ADTS_EXACT) {
		if (scan(d, a, INT64_MAX / 2, ADTS_EXACT * 2) == -2)
			return dmx_fail(d, "zu wenig Speicher");
		a->avg_q = a->scan_idx ? ((a->scan_pos - a->first) << 16) / a->scan_idx : 8 << 16;
	} else {
		int64_t bytes = 0, blocks = 0, len = a->end - a->first;

		sample_frames(d, a, a->first, &bytes, &blocks);
		sample_frames(d, a, a->first + len / 2, &bytes, &blocks);
		sample_frames(d, a, a->end - 65536, &bytes, &blocks);
		a->avg_q = blocks ? (bytes << 16) / blocks : ((int64_t)h.len << 16) / (h.blocks + 1);
		if (a->avg_q < 8 << 16)
			a->avg_q = 8 << 16;
		d->duration_us = dmx_rescale(blocks_in(a, len) * 1024, 1000000, a->rate);
		if (d->duration_us == DMX_NOTS)
			d->duration_us = 0;
	}
	if (a->avg_q < 8 << 16)
		a->avg_q = 8 << 16;                 /* (a header is 7 bytes) */
	if (a->unsplit)
		d->refuse[0] = "AAC mit mehreren Blöcken je ADTS-Rahmen wird nicht unterstützt";
	d->can_seek = 1;
	snprintf(d->title, sizeof(d->title), "%s", d->tag[DMX_TAG_TITLE]);
	dmx_seek(io, start);
	return 0;
}
