/* dmx_mp3.c - TEE Media Player PS3, containers: raw MPEG audio (.mp3; ISO/IEC 11172-3 2.4.1, ISO/IEC 13818-3 2.4.1
   and MPEG 2.5): layer III, and layers I and II the same way (minimp3 decodes all three).

   A stream of frames, each with a 4-byte header: sync (11 bits), version (MPEG-1, MPEG-2, MPEG-2.5 - which minimp3
   takes in layer III only), layer, protection (a CRC-16 follows the header), bitrate index, sampling frequency,
   padding, private, mode (mono: one channel), mode extension, copyright, original, emphasis. A frame's length in
   bytes: layer I 12 x bitrate / rate slots of 4 bytes (+ a padding slot), layers II and III 144 x bitrate / rate
   (+ 1) - 72 x for layer III of MPEG-2 / 2.5, whose frames have 576 samples instead of 1152 (layer I: 384). Free
   format (bitrate index 0): every frame of the stream is as long as the first without its padding slot - the distance
   from the first header to the next header of the stream after which a third follows at the same distance
   (minimp3's rule; up to its 2304 bytes); ffmpeg does not read free format.
   Tags: ID3v2 tags in front are skipped and read for the tags; at the end ID3v1 (with an Enhanced TAG in front of it),
   APEv2, Lyrics3 v2 and an appended ID3v2 tag (dmx_end_tags) are not stream; ID3v1's text fills what ID3v2 has not.
   Open: the first frame within 64 KB behind the tags (junk in between is skipped, as ffmpeg skips it) is a header
   followed by three more frames of its stream - the same version, layer, sample rate and free format or not (what
   minimp3 needs to go on from one frame to the next) -, or by frames up to the end of a shorter stream.
   The first frame of a layer III stream may carry a tag instead of sound: Xing ("Xing" for VBR, "Info" for CBR; at
   17 / 32 bytes behind the header for mono / not in MPEG-1, 9 / 17 in MPEG-2 / 2.5): flags, the frames (behind this
   one), the bytes, a TOC of 100 entries (the byte position of each percent of the duration, in 256ths of the bytes),
   a quality; then LAME's extension: the encoder's short version (9 bytes), ..., the encoder delay and the padding (12
   bits each, at its byte 21). Or VBRI (Fraunhofer, 32 bytes behind the header: version 1, delay, quality, bytes,
   frames, a TOC of byte sizes of groups of frames). Such a frame is not a packet (ffmpeg skips it) when it gives the
   frames or the bytes. ffmpeg's rule: a file more than 1/16 longer than the tag's bytes is not what the tag counted
   (its frames are not used).
   Time (ffmpeg's numbers, ffprobe the reference): no time stamps in the stream - frame k starts at sample k x the
   samples a frame. LAME's delay (a Xing tag whose encoder is "LAME", "Lavf" or "Lavc"): the encoder's delay + 529
   (the decoder's 528 + 1) samples are codec_delay_us, the first packet's pts is minus that (mp_demux.h); with the
   tag's frame count, the samples from frames x spf - padding + 529 up to frames x spf are not sound (ffmpeg's first
   and last discard sample): the packet they begin in is shortened to the sound before them (the end trim: its
   duration), the packets wholly among them are not returned; frames behind the tag's count come as they are.
   Duration: the tag's frames (less delay and padding), else counted when the frames are at most 128 KB, else
   estimated from the bytes a frame at the start, the middle and the end; exact once reading or a seek has walked to
   the end of the frames.
   Seek: as ADTS (dmx_adts.c): the frames' positions are noted every 32 frames while reading and seeking, beyond what
   was walked the headers are scanned forward; more than dmx_adts_scan_max ahead it jumps - by the Xing TOC or the
   VBRI table when the file has one, else by the average frame size - and syncs on a frame: the time stamps from there
   on are estimates (and nothing is cut at the end) until a seek lands on known frames again. A broken stretch (bytes
   that are not frames of the stream) is passed by syncing on the next frame followed by another; the count goes on. */
#include <string.h>
#include <stdio.h>
#include "dmx_int.h"

#define MP3_STEP      32                    /* a position noted every 32 frames */
#define MP3_EXACT     (128 << 10)           /* frames up to this many bytes are counted at open */
#define MP3_SYNC_WIN  (64 << 10)            /* how far the open and a resync look for frames */
#define MP3_CHAIN     4                     /* headers in a row the open wants */
#define MP3_FREE_MAX  2304                  /* the longest free-format frame (minimp3's MAX_FREE_FORMAT_FRAME_SIZE) */
#define MP3_MIN_LEN   16                    /* a frame is longer (24 bytes at least: 8 kbit/s at 24 kHz) */
#define MP3_WIN       (MP3_CHAIN * (MP3_FREE_MAX + 4) + 8)   /* bytes the open's sync looks at a candidate */
#define MP3_DEC_DELAY 529                   /* the decoder's delay in LAME's numbers (528 + 1) */
#define MP3_TOC_N     101                   /* the jump table of a Xing TOC: 0 .. 100 % */

/* kbit/s by MPEG-1 / MPEG-2 and 2.5, layer I / II / III, bitrate index (ISO/IEC 11172-3 2.4.2.3, 13818-3 2.4.2.3) */
static const uint16_t kbps_tab[2][3][15] = {
	{ { 0, 32, 64, 96, 128, 160, 192, 224, 256, 288, 320, 352, 384, 416, 448 },
	  { 0, 32, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 384 },
	  { 0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320 } },
	{ { 0, 32, 48, 56, 64, 80, 96, 112, 128, 144, 160, 176, 192, 224, 256 },
	  { 0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160 },
	  { 0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160 } },
};

typedef struct {
	int ver;                                /* 3 MPEG-1, 2 MPEG-2, 0 MPEG-2.5 */
	int layer, rate, mono, spf, kbps;
	int slot;                               /* the padding slot's bytes (0; 1, in layer I 4) */
	int len;                                /* the frame's bytes (free format: the stream's length + slot; 0 unknown) */
} mp3_hdr;

typedef struct {
	uint8_t ref[4];                         /* the stream's first header (version, layer, rate, free format) */
	int ffb;                                /* free format: the frames' length without the padding slot, else 0 */
	int rate, spf;
	int64_t first, end;                     /* the first sound frame (behind a tag frame); the end of the frames */
	int64_t next_pos, next_frame, next_idx; /* the next frame: position, number (-1: unknown), number for the times */
	int est;                                /* the time stamps are estimates (after a jump) */
	int64_t *mk;                            /* positions of frames 0, STEP, 2 STEP ... (contiguous from frame 0) */
	int64_t nmk, mk_cap;
	int64_t scan_pos, scan_frame;           /* every frame before scan_pos is known: the frontier */
	int scan_done;
	int64_t avg_q;                          /* bytes a frame, about, in 1/65536 (no float in the structure) */
	int64_t delay;                          /* samples before the sound: LAME's encoder delay + 529, else 0 */
	int cut;                                /* the samples [cut_from, cut_to) are not sound (LAME's padding) */
	int64_t cut_from, cut_to;               /* (from the first packet's start, as ffmpeg counts them) */
	int64_t tag_frames;                     /* the tag's frame count (0: none) */
	int64_t *jt_s, *jt_b;                   /* the jump table: samples -> bytes (Xing TOC / VBRI), jt_n points */
	int jt_n;
} mp3s;

/* ---- headers --------------------------------------------------------------------------------------------------- */
/* the header at p (4 bytes) as minimp3 takes it (its hdr_valid); ffb: the stream's free-format length (0: unknown,
   len 0 then). 0, -1 */
static int parse_hdr(const uint8_t *p, int ffb, mp3_hdr *h)
{
	static const int hz[3] = { 44100, 48000, 32000 };
	const int ver = (p[1] >> 3) & 3, lay = (p[1] >> 1) & 3, bri = p[2] >> 4, sri = (p[2] >> 2) & 3;

	if (p[0] != 0xFF || (p[1] & 0xE0) != 0xE0 || ver == 1 || lay == 0 || bri == 15 || sri == 3 || (ver == 0 && lay != 1))
		return -1;
	h->ver = ver;
	h->layer = 4 - lay;
	h->rate = hz[sri] >> (ver == 3 ? 0 : ver == 2 ? 1 : 2);
	h->mono = (p[3] >> 6) == 3;
	h->spf = h->layer == 1 ? 384 : h->layer == 3 && ver != 3 ? 576 : 1152;
	h->slot = (p[2] >> 1) & 1 ? (h->layer == 1 ? 4 : 1) : 0;
	h->kbps = kbps_tab[ver != 3][h->layer - 1][bri];
	if (h->kbps)
		h->len = h->layer == 1 ? 12000 * h->kbps / h->rate * 4 + h->slot : h->spf / 8 * 1000 * h->kbps / h->rate + h->slot;
	else
		h->len = ffb > 0 ? ffb + h->slot : 0;
	return 0;
}

/* a header of the stream whose first header is r: the same version, layer, sample rate, free format or not (what
   minimp3 compares to decode a frame from its state; channels may change) */
static int same_stream(const uint8_t *r, const uint8_t *p)
{
	return !((r[1] ^ p[1]) & 0xFE) && !((r[2] ^ p[2]) & 0x0C) && !(r[2] >> 4) == !(p[2] >> 4);
}

/* the free-format length (without the padding slot) of the stream whose first frame starts p (n bytes; whole: the
   stream ends at n): the distance to the next header of the stream, less the slot, when a third header follows at
   that distance (or the stream ends there); 0 when there is none */
static int free_len(const uint8_t *p, int n, int whole)
{
	mp3_hdr h, g;

	if (parse_hdr(p, 0, &h) < 0)
		return 0;
	for (int k = MP3_MIN_LEN; k + 4 <= n && k < MP3_FREE_MAX; k++) {
		int fb, next;

		if (p[k] != 0xFF || !same_stream(p, p + k) || parse_hdr(p + k, 0, &g) < 0)
			continue;
		fb = k - h.slot;
		next = fb + g.slot;
		if (fb < MP3_MIN_LEN)
			continue;
		if ((whole && k + next == n) ||
		    (k + next + 4 <= n && same_stream(p, p + k + next) && parse_hdr(p + k + next, 0, &g) == 0))
			return fb;
	}
	return 0;
}

/* `want` headers of one stream one after the other from p[0] on (n bytes; whole: the stream ends at n - then fewer
   frames up to the end do, the last one perhaps cut off); its free-format length in *ffb. 1, 0 */
static int mem_chain(const uint8_t *p, int n, int whole, int want, int *ffb)
{
	mp3_hdr h;
	int at = 0, fb = 0;

	if (n < 4 || parse_hdr(p, 0, &h) < 0)
		return 0;
	if (!h.kbps && !(fb = free_len(p, n, whole)))
		return 0;
	for (int k = 0; k < want; k++) {
		if (whole && at >= n && k > 0)
			break;
		if (at + 4 > n || parse_hdr(p + at, fb, &h) < 0 || !same_stream(p, p + at) || h.len < MP3_MIN_LEN)
			return 0;
		at += h.len;
	}
	*ffb = fb;
	return 1;
}

int dmx_mp3_detect(const uint8_t *p, int len, int whole)
{
	mp3_hdr h;
	int ffb;

	if (len < 4 || parse_hdr(p, 0, &h) < 0)
		return 0;
	if (whole && len >= 128 + 4 && p[len - 128] == 'T' && p[len - 127] == 'A' && p[len - 126] == 'G')
		len -= 128;                             /* (a short file: its ID3v1 tag is not stream) */
	return mem_chain(p, len, whole, 3, &ffb) ? 2 : 1;
}

int dmx_mp3_find(const uint8_t *p, int len)
{
	int ffb;

	for (int i = 0; i + 4 <= len; i++)
		if (p[i] == 0xFF && (p[i + 1] & 0xE0) == 0xE0 && mem_chain(p + i, len - i, 0, MP3_CHAIN, &ffb))
			return i;
	return -1;
}

/* ---- frames in the file ---------------------------------------------------------------------------------------- */
/* the header of the frame at pos when it is one of the stream's and complete before the end; 0, -1 */
static int frame_at(mp_demux *d, mp3s *m, int64_t pos, mp3_hdr *h)
{
	int got;
	const uint8_t *p;

	if (pos < m->first || pos + 4 > m->end)
		return -1;
	dmx_seek(&d->io, pos);
	p = dmx_peek(&d->io, 4, &got);
	if (got < 4 || parse_hdr(p, m->ffb, h) < 0 || !same_stream(m->ref, p) || h->len < MP3_MIN_LEN ||
	    pos + h->len > m->end)
		return -1;
	return 0;
}

/* the first position at or after pos (within MP3_SYNC_WIN) where a frame of the stream is followed by another (or
   ends exactly at the end): 0 with *out, -1 */
static int resync(mp_demux *d, mp3s *m, int64_t pos, int64_t *out)
{
	const int64_t limit = pos + MP3_SYNC_WIN;

	if (pos < m->first)
		pos = m->first;
	for (; pos + 4 <= m->end && pos < limit; pos++) {
		mp3_hdr h, h2;
		int got;
		const uint8_t *p;

		dmx_seek(&d->io, pos);
		p = dmx_peek(&d->io, 1, &got);
		if (got < 1 || p[0] != 0xFF || frame_at(d, m, pos, &h) < 0)
			continue;
		if (pos + h.len == m->end || frame_at(d, m, pos + h.len, &h2) == 0) {
			*out = pos;
			return 0;
		}
	}
	return -1;
}

/* the frontier moves over the frame at pos (number scan_frame): a mark every MP3_STEP frames; 0, -1 without memory
   for the mark (the frontier stays) */
static int note_frame(mp3s *m, int64_t pos, const mp3_hdr *h)
{
	if (m->scan_frame % MP3_STEP == 0 && m->scan_frame / MP3_STEP == m->nmk) {
		if (dmx_grow((void **)&m->mk, &m->mk_cap, m->nmk + 1, sizeof(int64_t)) < 0)
			return -1;
		m->mk[m->nmk++] = pos;
	}
	m->scan_pos = pos + h->len;
	m->scan_frame++;
	return 0;
}

/* the end of the sound in samples (from the first packet's start) of the first n frames: with the cut, a frame
   beginning in it ends at cut_from, frames behind cut_to are whole */
static int64_t sound_end(const mp3s *m, int64_t n)
{
	const int64_t e = n * m->spf;

	if (m->cut && e > m->cut_from && e <= m->cut_to)
		return m->cut_from > 0 ? m->cut_from : 0;
	return e;
}

static void set_duration(mp_demux *d, const mp3s *m, int64_t frames)
{
	const int64_t s = sound_end(m, frames) - m->delay;

	d->duration_us = s > 0 ? dmx_rescale(s, 1000000, m->rate) : 0;
	if (d->duration_us == DMX_NOTS)
		d->duration_us = 0;
}

static void end_reached(mp_demux *d, mp3s *m)
{
	if (m->scan_done)
		return;
	m->scan_done = 1;
	set_duration(d, m, m->scan_frame);
}

/* walks the frontier forward over at most `bytes` bytes or until the frame number passes stop; 0 when it stopped for
   the number, 1 at the end, -1 when the byte budget ran out, -2 without memory */
static int scan(mp_demux *d, mp3s *m, int64_t stop, int64_t bytes)
{
	const int64_t from = m->scan_pos;

	for (;;) {
		mp3_hdr h;

		if (m->scan_done)
			return 1;
		if (m->scan_frame > stop)
			return 0;
		if (m->scan_pos - from > bytes)
			return -1;
		if (frame_at(d, m, m->scan_pos, &h) < 0) {
			int64_t at;

			/* a broken stretch: on from the stream's next frame (the count goes on), else the end */
			if (m->scan_pos + 4 <= m->end && resync(d, m, m->scan_pos + 1, &at) == 0 && at > m->scan_pos)
				m->scan_pos = at;
			else
				end_reached(d, m);
			continue;
		}
		if (note_frame(m, m->scan_pos, &h) < 0)
			return -2;
	}
}

/* the frame at next_pos is done: the next one (the frontier moved over it when reading was there) */
static int frame_done(mp_demux *d, mp3s *m, const mp3_hdr *h)
{
	if (m->next_frame >= 0 && m->next_frame == m->scan_frame && m->next_pos == m->scan_pos && !m->est &&
	    note_frame(m, m->next_pos, h) < 0)
		return dmx_fail(d, "zu wenig Speicher");
	m->next_pos += h->len;
	m->next_idx++;
	if (m->next_frame >= 0)
		m->next_frame++;
	return 0;
}

/* the samples of frame k that are sound (the cut), from its start */
static int64_t frame_keep(const mp3s *m, int64_t k)
{
	const int64_t s = k * m->spf;

	if (!m->cut || m->est || s >= m->cut_to || s + m->spf <= m->cut_from)
		return m->spf;
	return m->cut_from > s ? m->cut_from - s : 0;
}

static int mp3_read(mp_demux *d, mp_packet *p)
{
	mp3s *m = d->priv;
	mp3_hdr h;
	int64_t keep;
	uint8_t *pk;

	if (!d->enabled[0])
		return 0;
	for (;;) {
		if (frame_at(d, m, m->next_pos, &h) < 0) {
			int64_t at;
			const int front = m->next_frame >= 0 && m->next_frame == m->scan_frame && m->next_pos == m->scan_pos &&
			                  !m->est;

			if (resync(d, m, m->next_pos + 1, &at) < 0 || frame_at(d, m, at, &h) < 0) {
				/* the end: when everything before was read from the frontier on, the count is the duration */
				if (front)
					end_reached(d, m);
				return 0;
			}
			/* a broken stretch skipped (not frames: the count goes on, numbered as scan() numbers them) */
			if (front)
				m->scan_pos = at;
			m->next_pos = at;
		}
		keep = frame_keep(m, m->next_idx);
		if (keep > 0)
			break;
		/* wholly after the sound's end (LAME's padding): not a packet */
		if (frame_done(d, m, &h) < 0)
			return -1;
	}
	if (!(pk = dmx_pkt_room(d, h.len)))
		return -1;
	dmx_seek(&d->io, m->next_pos);
	if (dmx_readx(&d->io, pk, h.len) < 0)
		return d->io.err ? dmx_fail(d, "MP3: Lesefehler") : 0;
	p->track = 0;
	p->data = pk;
	p->size = h.len;
	p->pos = m->next_pos;
	p->key = 1;
	p->pts_us = p->dts_us = dmx_rescale(m->next_idx * m->spf - m->delay, 1000000, m->rate);
	p->duration_us = dmx_rescale(keep, 1000000, m->rate);
	if (frame_done(d, m, &h) < 0)
		return -1;
	return 1;
}

/* frames in n bytes at the average size, rounded (m->avg_q > 0) */
static int64_t frames_in(const mp3s *m, int64_t n)
{
	if (n <= 0)
		return 0;
	if (n < (INT64_MAX >> 17))
		return ((n << 16) + m->avg_q / 2) / m->avg_q;
	return n / ((m->avg_q >> 16) + 1);
}

/* the jump table at x on axis a (0: samples -> bytes, 1: bytes -> samples), linear between its points; jt_n >= 2 */
static int64_t jt_map(const mp3s *m, int64_t x, int a)
{
	const int64_t *in = a ? m->jt_b : m->jt_s, *out = a ? m->jt_s : m->jt_b;
	int i = 0;

	if (x <= in[0])
		return out[0];
	while (i + 2 < m->jt_n && in[i + 1] <= x)
		i++;
	if (x >= in[i + 1])
		return out[i + 1];
	return out[i] + dmx_rescale(x - in[i], out[i + 1] - out[i], in[i + 1] - in[i]);
}

static int mp3_seek(mp_demux *d, int64_t target)
{
	mp3s *m = d->priv;
	int64_t b, lo, hi, mid, pos, frame;

	/* the frame whose pts is the last at or before the target (pts = frame x spf - delay, rounded to us) */
	b = target <= 0 ? 0 : dmx_rescale(target, m->rate, (int64_t)m->spf * 1000000);
	if (b != DMX_NOTS && b >= 0 && b < INT64_MAX / 4096)
		b += m->delay / m->spf;
	if (b == DMX_NOTS || b < 0 || b > INT64_MAX / 4096)
		b = target <= 0 ? 0 : INT64_MAX / 4096;
	while (b > 0 && dmx_rescale(b * m->spf - m->delay, 1000000, m->rate) > target)
		b--;
	for (;;) {                                  /* (the pts are rounded to us) */
		int64_t nx;

		if (b >= INT64_MAX / 4096)
			break;
		nx = dmx_rescale((b + 1) * m->spf - m->delay, 1000000, m->rate);
		if (nx == DMX_NOTS || nx > target)
			break;
		b++;
	}
	/* frames wholly in LAME's padding are not packets: the last packet before them */
	if (m->cut && b * m->spf >= m->cut_from && b * m->spf < m->cut_to)
		b = m->cut_from > 0 ? (m->cut_from - 1) / m->spf : 0;
	/* beyond what was walked: scan forward (or jump when that is far) */
	if (!m->scan_done && m->scan_frame <= b) {
		const int64_t nb = b - m->scan_frame;
		const int64_t ahead = nb > (INT64_MAX >> 17) / m->avg_q ? INT64_MAX >> 1 : nb * m->avg_q >> 16;

		if (ahead > dmx_adts_scan_max) {
			/* aimed two frames before frame b by the TOC (or the average), then forward to b */
			int64_t want = m->jt_n >= 2 ? jt_map(m, b * m->spf, 0) : m->scan_pos + ahead;
			int64_t at;

			want -= 2 * m->avg_q >> 16;
			if (want > m->end - MP3_SYNC_WIN)
				want = m->end - MP3_SYNC_WIN;   /* (at the end: the last stretch, then its last frame) */
			if (want < m->scan_pos)
				want = m->scan_pos;
			if (resync(d, m, want, &at) == 0) {
				int64_t idx = m->jt_n >= 2 ? (jt_map(m, at, 1) + m->spf / 2) / m->spf :
				              m->scan_frame + frames_in(m, at - m->scan_pos);
				mp3_hdr h, h2;

				if (idx < m->scan_frame)
					idx = m->scan_frame;
				while (frame_at(d, m, at, &h) == 0 && idx + 1 <= b && frame_at(d, m, at + h.len, &h2) == 0) {
					at += h.len;
					idx++;
				}
				m->next_pos = at;
				m->next_idx = idx;
				m->next_frame = -1;
				m->est = 1;
				return 0;
			}
		}
		if (scan(d, m, b, INT64_MAX / 2) == -2)
			return dmx_fail(d, "zu wenig Speicher");
	}
	/* from the last mark at or before b, frame by frame */
	if (m->nmk == 0)
		return dmx_fail(d, "MP3: kein Rahmen zum Springen");
	lo = 0;
	hi = m->nmk - 1;
	while (lo < hi) {
		mid = (lo + hi + 1) / 2;
		if (mid * MP3_STEP <= b)
			lo = mid;
		else
			hi = mid - 1;
	}
	pos = m->mk[lo];
	frame = lo * MP3_STEP;
	for (;;) {
		mp3_hdr h;
		int64_t np;

		if (frame_at(d, m, pos, &h) < 0 || frame + 1 > b || frame + 1 >= m->scan_frame)
			break;                          /* (the next frame starts after b, or is not known) */
		np = pos + h.len;
		if (frame_at(d, m, np, &h) < 0 && (resync(d, m, np + 1, &np) < 0 || frame_at(d, m, np, &h) < 0))
			break;                          /* (a broken stretch: the next frame as the frontier found it) */
		pos = np;
		frame++;
	}
	m->next_pos = pos;
	m->next_idx = m->next_frame = frame;
	m->est = 0;
	return 0;
}

static void mp3_close(mp_demux *d)
{
	mp3s *m = d->priv;

	if (m) {
		dmx_free(m->mk);
		dmx_free(m->jt_s);
		dmx_free(m->jt_b);
		dmx_free(m);
	}
	d->priv = NULL;
}

static const dmx_ops mp3_ops = { mp3_read, mp3_seek, mp3_close, NULL };

/* ---- open ------------------------------------------------------------------------------------------------------ */
/* the stream's first frame at or after from (within MP3_SYNC_WIN): MP3_CHAIN headers of one stream in a row (fewer up
   to the end); 0 with *at, its header and the free-format length; -1 */
static int find_first(mp_demux *d, mp3s *m, int64_t from, int64_t *at)
{
	const int64_t limit = from + MP3_SYNC_WIN < m->end ? from + MP3_SYNC_WIN : m->end;
	int64_t q = from;

	while (q + 4 <= m->end && q < limit) {
		const int want = (int)(m->end - q < d->io.cap ? m->end - q : d->io.cap);
		int got, i, ffb;
		const uint8_t *p;

		dmx_seek(&d->io, q);
		p = dmx_peek(&d->io, want, &got);
		if (got < 4)
			return -1;
		for (i = 0; i + 4 <= got && q + i < limit; i++) {
			const int n = got - i;
			const int whole = q + got >= m->end;

			if (p[i] != 0xFF)
				continue;
			if (n < MP3_WIN && !whole && i > 0)
				break;                      /* (too few bytes behind it here: from it on) */
			if (mem_chain(p + i, n, whole, MP3_CHAIN, &ffb)) {
				*at = q + i;
				memcpy(m->ref, p + i, 4);
				m->ffb = ffb;
				return 0;
			}
		}
		q += i > 0 ? i : 1;
	}
	return -1;
}

/* a Xing / Info or VBRI tag in the frame at pos (header h): the frames, LAME's delays, the jump table; 1 when the frame
   is a tag frame (not sound), else 0 */
static int read_tag(mp_demux *d, mp3s *m, int64_t pos, const mp3_hdr *h)
{
	static const int xoff[2][2] = { { 32, 17 }, { 17, 9 } };
	uint8_t f[MP3_FREE_MAX + 8];
	const int n = h->len < (int)sizeof(f) ? h->len : (int)sizeof(f);
	int64_t frames = 0, bytes = 0;
	int o, flags, have = 0;

	if (h->layer != 3)
		return 0;
	dmx_seek(&d->io, pos);
	if (dmx_readx(&d->io, f, n) < 0)
		return 0;
	memset(f + n, 0, sizeof(f) - (size_t)n);
	o = 4 + xoff[h->ver != 3][h->mono];
	if (o + 8 <= n && (!memcmp(f + o, "Xing", 4) || !memcmp(f + o, "Info", 4))) {
		const int64_t xing_pos = pos;
		uint8_t toc[100];
		int has_toc = 0;

		flags = (int)rb32(f + o + 4);
		o += 8;
		if (flags & 1) {
			frames = o + 4 <= n ? rb32(f + o) : 0;
			o += 4;
		}
		if (flags & 2) {
			bytes = o + 4 <= n ? rb32(f + o) : 0;
			o += 4;
		}
		if (flags & 4) {
			if (o + 100 <= n) {
				memcpy(toc, f + o, 100);
				has_toc = 1;
			}
			o += 100;
		}
		if (flags & 8)
			o += 4;
		/* ffmpeg: a file more than 1/16 longer than the tag's bytes is not what it counted (the file's size from
		   behind the tag frame's header, tags at its end included) */
		if (bytes > 0) {
			const int64_t fsize = d->io.size - pos - 4, mn = fsize < bytes ? fsize : bytes;
			const int64_t delta = (fsize > bytes ? fsize : bytes) - mn;

			if (fsize > bytes && delta > mn >> 4)
				frames = 0;
		}
		/* LAME's extension: the encoder's version (9 bytes) ... the delays at its byte 21 */
		if (o + 24 <= n && (!memcmp(f + o, "LAME", 4) || !memcmp(f + o, "Lavf", 4) || !memcmp(f + o, "Lavc", 4))) {
			const uint32_t v = rb24(f + o + 21);

			m->delay = (int64_t)(v >> 12) + MP3_DEC_DELAY;
			if (frames > 0) {
				m->cut = 1;
				m->cut_from = frames * h->spf - (int64_t)(v & 4095) + MP3_DEC_DELAY;
				m->cut_to = frames * h->spf;
			}
		}
		have = frames > 0 || bytes > 0;
		/* the TOC: percent i of the duration at byte toc[i] / 256 x bytes from the tag frame on */
		if (have && has_toc && frames > 0 && bytes > 0 &&
		    (m->jt_s = dmx_alloc(MP3_TOC_N * sizeof(int64_t))) && (m->jt_b = dmx_alloc(MP3_TOC_N * sizeof(int64_t)))) {
			int i, mono = 1;

			for (i = 0; i < MP3_TOC_N; i++) {
				m->jt_s[i] = dmx_rescale(frames * h->spf, i, 100);
				m->jt_b[i] = xing_pos + dmx_rescale(i < 100 ? toc[i] : 256, bytes, 256);
				if (i && m->jt_b[i] < m->jt_b[i - 1])
					mono = 0;
			}
			m->jt_n = mono ? MP3_TOC_N : 0;
		}
	} else if (4 + 32 + 26 <= n && !memcmp(f + 36, "VBRI", 4) && rb16(f + 40) == 1) {
		/* VBRI: version, delay, quality, bytes, frames, TOC entries, scale, entry size, frames an entry, the TOC */
		const int entries = (int)rb16(f + 54), scale = (int)rb16(f + 56), esize = (int)rb16(f + 58);
		const int fpe = (int)rb16(f + 60);

		bytes = rb32(f + 46);
		frames = rb32(f + 50);
		have = frames > 0 || bytes > 0;
		if (have && entries > 0 && esize >= 1 && esize <= 4 && fpe > 0 && 62 + (int64_t)entries * esize <= n &&
		    (m->jt_s = dmx_alloc((size_t)(entries + 1) * sizeof(int64_t))) &&
		    (m->jt_b = dmx_alloc((size_t)(entries + 1) * sizeof(int64_t)))) {
			int64_t at = pos;
			int i, ok = 1;

			m->jt_s[0] = 0;
			m->jt_b[0] = pos;
			for (i = 0; i < entries && ok; i++) {
				int64_t v = 0;

				for (int k = 0; k < esize; k++)
					v = v << 8 | f[62 + i * esize + k];
				at += v * (scale > 0 ? scale : 1);
				ok = v > 0 && at <= m->end;
				m->jt_s[i + 1] = (int64_t)(i + 1) * fpe * h->spf;
				m->jt_b[i + 1] = at;
			}
			m->jt_n = ok ? entries + 1 : 0;
		}
	}
	if (!have) {
		dmx_free(m->jt_s);
		dmx_free(m->jt_b);
		m->jt_s = m->jt_b = NULL;
		m->jt_n = 0;
		m->delay = 0;
		m->cut = 0;
		return 0;
	}
	m->tag_frames = frames;
	return 1;
}

/* the bytes a frame takes on average in the frames from pos on (within 64 KB): bytes, frames */
static void sample_frames(mp_demux *d, mp3s *m, int64_t pos, int64_t *bytes, int64_t *frames)
{
	int64_t at, end;
	mp3_hdr h;

	if (resync(d, m, pos, &at) < 0)
		return;
	end = at + 65536;
	while (at < end && frame_at(d, m, at, &h) == 0) {
		*bytes += h.len;
		(*frames)++;
		at += h.len;
	}
}

int dmx_mp3_open(mp_demux *d, int64_t start)
{
	dmx_io *io = &d->io;
	mp3s *m = dmx_zalloc(sizeof(*m));
	mp3_hdr h;
	mp_track *t;
	int64_t pos = 0, at, read_left = 1 << 20;
	int got;
	const uint8_t *p;

	if (!m)
		return dmx_fail(d, "zu wenig Speicher");
	d->priv = m;
	d->ops = &mp3_ops;
	snprintf(d->format, sizeof(d->format), "MP3");
	/* ID3v2 tags in front: their text (1 MB of them at most) */
	for (int k = 0; k < 8 && pos + 10 <= start; k++) {
		int64_t len;

		dmx_seek(io, pos);
		p = dmx_peek(io, 10, &got);
		if (!(len = dmx_id3v2_len(p, got)))
			break;
		{
			const int64_t n = len < read_left ? len : read_left;
			uint8_t *b = n > 0 ? dmx_alloc((size_t)n) : NULL;

			dmx_seek(io, pos);
			if (b && dmx_readx(io, b, n) == 0)
				dmx_id3v2_tags(d, b, n, 2);
			dmx_free(b);
			read_left -= n;
		}
		pos += len;
	}
	/* the end of the frames: before the tags behind them */
	m->first = start;
	m->end = dmx_end_tags(d, start, io->size, 1);
	/* the first frame */
	if (find_first(d, m, start, &at) < 0)
		return dmx_fail(d, "MP3: keine MPEG-Audio-Rahmen");
	m->first = at;
	if (frame_at(d, m, at, &h) < 0)
		return dmx_fail(d, "MP3: keine MPEG-Audio-Rahmen");
	m->rate = h.rate;
	m->spf = h.spf;
	/* a tag frame (Xing / Info / VBRI): not sound */
	if (read_tag(d, m, at, &h)) {
		m->first = at + h.len;
		if (m->first >= m->end || frame_at(d, m, m->first, &h) < 0) {
			int64_t q;

			if (m->first < m->end && resync(d, m, m->first, &q) == 0)
				m->first = q;
			else if (m->first < m->end)
				return dmx_fail(d, "MP3: kein Rahmen hinter dem Xing-Rahmen");
		}
	}
	m->next_pos = m->scan_pos = m->first;
	m->next_frame = m->next_idx = m->scan_frame = 0;
	if (m->first < m->end) {
		if (frame_at(d, m, m->first, &h) < 0)
			return dmx_fail(d, "MP3: keine MPEG-Audio-Rahmen");
		if (note_frame(m, m->first, &h) < 0)    /* (frame 0's mark) */
			return dmx_fail(d, "zu wenig Speicher");
		m->scan_pos = m->first;                 /* (the frontier stays at frame 0: note_frame moved it) */
		m->scan_frame = 0;
	} else {
		m->scan_done = 1;                       /* (only a tag frame) */
	}
	t = dmx_new_track(d, MP_TRACK_AUDIO);
	t->codec = MP_ACODEC_MP3;
	dmx_set_name(t, h.layer == 3 ? "MP3" : h.layer == 2 ? "MP2" : "MP1");
	t->sample_rate = m->rate;
	t->channels = (m->ref[3] >> 6) == 3 ? 1 : 2;
	t->is_default = 1;
	snprintf(t->language, sizeof(t->language), "und");
	t->codec_delay_us = dmx_rescale(m->delay, 1000000, m->rate);
	/* duration: the tag's frames, else counted when short, else estimated from three stretches */
	if (m->scan_done) {
		d->duration_us = 0;
		m->avg_q = MP3_MIN_LEN << 16;
	} else if (m->end - m->first <= MP3_EXACT) {
		if (scan(d, m, INT64_MAX / 2, MP3_EXACT * 2) == -2)
			return dmx_fail(d, "zu wenig Speicher");
		m->avg_q = m->scan_frame ? ((m->scan_pos - m->first) << 16) / m->scan_frame : MP3_MIN_LEN << 16;
	} else {
		int64_t bytes = 0, frames = 0, len = m->end - m->first;

		sample_frames(d, m, m->first, &bytes, &frames);
		sample_frames(d, m, m->first + len / 2, &bytes, &frames);
		sample_frames(d, m, m->end - 65536, &bytes, &frames);
		m->avg_q = frames ? (bytes << 16) / frames : (int64_t)h.len << 16;
		if (m->avg_q < MP3_MIN_LEN << 16)
			m->avg_q = MP3_MIN_LEN << 16;
		set_duration(d, m, m->tag_frames > 0 ? m->tag_frames : frames_in(m, len));
	}
	if (m->avg_q < MP3_MIN_LEN << 16)
		m->avg_q = MP3_MIN_LEN << 16;
	d->can_seek = 1;
	snprintf(d->title, sizeof(d->title), "%s", d->tag[DMX_TAG_TITLE]);
	dmx_seek(io, m->first);
	return 0;
}
