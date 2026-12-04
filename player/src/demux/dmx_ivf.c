/* dmx_ivf.c - TEE Media Player PS3, containers: IVF (the libvpx test container): a 32-byte header ("DKIF", version,
   header length, FourCC, width, height, time base denominator and numerator, frame count), then per frame a 12-byte
   header (size, 64-bit time stamp, little endian) and the frame (VP9: possibly a superframe).
   Key frames: from the first frame header of the packet (VP9: frame_type KEY_FRAME and not show_existing_frame, as
   ffmpeg's VP9 parser; VP8: the frame tag; AV1: a sequence header OBU in the temporal unit).
   Seeking: IVF has no index: the frame headers are walked once as far as a seek needs (an index of the key frames
   built on the way and while reading). */
#include <string.h>
#include <stdio.h>
#include "dmx_int.h"

typedef struct { int64_t pos, pts; } ivf_key;

typedef struct {
	uint32_t num, den;                      /* time base: num / den s a tick */
	uint32_t fourcc;
	int64_t first, next;                    /* the first frame header; the next one to read */
	ivf_key *kx;                            /* key frames (contiguous from the first frame up to `scanned`) */
	int64_t nkx, kx_cap;
	int64_t scanned;                        /* every frame before this position is in kx */
	int scan_done;
} ivf;

static int64_t ivf_us(const ivf *v, int64_t ticks)
{
	return dmx_rescale(ticks, (int64_t)1000000 * v->num, v->den);
}

static int is_key(const ivf *v, const uint8_t *p, int n)
{
	if (v->fourcc == FOURCC('V', 'P', '9', '0')) {
		dmx_vp9_hdr h;

		return dmx_parse_vp9(p, n, &h) == 0 && !h.show_existing && h.key;
	}
	if (v->fourcc == FOURCC('V', 'P', '8', '0'))
		return n > 0 && !(p[0] & 1);
	if (v->fourcc == FOURCC('A', 'V', '0', '1')) {
		int pos = 0;

		while (pos < n) {                       /* OBUs: a sequence header makes a random access point */
			int h = p[pos], type = (h >> 3) & 15, ext = (h >> 2) & 1, has_size = (h >> 1) & 1;
			uint64_t size = 0;

			if (type == 1)
				return 1;
			pos += 1 + ext;
			if (!has_size)
				return 0;
			for (int k = 0; k < 8 && pos < n; k++) {
				size |= (uint64_t)(p[pos] & 0x7F) << (7 * k);
				if (!(p[pos++] & 0x80))
					break;
			}
			if (size > (uint64_t)n)
				return 0;
			pos += (int)size;
		}
		return 0;
	}
	return 1;
}

/* the frame header at pos: size, ticks, and the first bytes of the frame; 0, -1 (no complete frame there) */
static int frame_at(mp_demux *d, int64_t pos, uint32_t *size, int64_t *ticks, uint8_t *head, int *head_len)
{
	uint8_t h[12];
	int got;
	const uint8_t *p;

	dmx_seek(&d->io, pos);
	if (dmx_readx(&d->io, h, 12) < 0)
		return -1;
	*size = rl32(h);
	*ticks = (int64_t)(rl64(h + 4) & (INT64_MAX >> 1));
	if ((int64_t)*size > d->io.size - pos - 12)
		return -1;
	if (head) {
		p = dmx_peek(&d->io, 32, &got);
		if (got > (int)*size)
			got = (int)*size;
		memcpy(head, p, (size_t)got);
		*head_len = got;
	}
	return 0;
}

static void note_key(ivf *v, int64_t pos, int64_t pts)
{
	if (dmx_grow((void **)&v->kx, &v->kx_cap, v->nkx + 1, sizeof(ivf_key)) < 0)
		return;
	v->kx[v->nkx].pos = pos;
	v->kx[v->nkx].pts = pts;
	v->nkx++;
}

static int ivf_read(mp_demux *d, mp_packet *p)
{
	ivf *v = d->priv;
	uint32_t size;
	int64_t ticks, pos = v->next;
	uint8_t *pk;

	if (!d->enabled[0])
		return 0;
	if (frame_at(d, pos, &size, &ticks, NULL, NULL) < 0)
		return 0;                              /* the end (or a cut last frame) */
	v->next = pos + 12 + size;                 /* (also after an error: the next read goes on behind it) */
	pk = dmx_pkt_room(d, size);
	if (!pk)
		return -1;
	if (dmx_readx(&d->io, pk, size) < 0)
		return d->io.err ? dmx_fail(d, "IVF: Lesefehler") : 0;
	p->track = 0;
	p->data = pk;
	p->size = (int)size;
	p->pos = pos;
	p->pts_us = p->dts_us = ivf_us(v, ticks);
	p->key = is_key(v, pk, (int)size);
	if (pos == v->scanned) {
		if (p->key)
			note_key(v, pos, p->pts_us);
		v->scanned = pos + 12 + size;
	}
	return 1;
}

/* walks the frame headers from `scanned` on until a key frame after target (us) or the end */
static void scan(mp_demux *d, ivf *v, int64_t target)
{
	dmx_io_block(&d->io, 65536);
	while (!v->scan_done) {
		uint32_t size;
		int64_t ticks, us;
		uint8_t head[32];
		int hl = 0;

		if (frame_at(d, v->scanned, &size, &ticks, head, &hl) < 0) {
			v->scan_done = 1;
			break;
		}
		us = ivf_us(v, ticks);
		if (is_key(v, head, hl))
			note_key(v, v->scanned, us);
		v->scanned += 12 + (int64_t)size;
		if (v->nkx && v->kx[v->nkx - 1].pts > target)
			break;
	}
	dmx_io_block(&d->io, DMX_IO_BLOCK);
}

static int ivf_seek(mp_demux *d, int64_t target)
{
	ivf *v = d->priv;
	int64_t k = -1;

	if (!v->scan_done && (v->nkx == 0 || v->kx[v->nkx - 1].pts <= target))
		scan(d, v, target);
	for (int64_t i = 0; i < v->nkx; i++)
		if (v->kx[i].pts <= target)
			k = i;
	if (k < 0 && v->nkx)
		k = 0;
	if (k < 0)
		return dmx_fail(d, "IVF: kein Schlüsselbild zum Springen");
	v->next = v->kx[k].pos;
	return 0;
}

static void ivf_close(mp_demux *d)
{
	ivf *v = d->priv;

	if (v) {
		dmx_free(v->kx);
		dmx_free(v);
	}
	d->priv = NULL;
}

static const dmx_ops ivf_ops = { ivf_read, ivf_seek, ivf_close, NULL };

int dmx_ivf_open(mp_demux *d)
{
	ivf *v = dmx_zalloc(sizeof(*v));
	uint8_t h[32];
	mp_track *t;
	int hlen;
	uint32_t frames;

	if (!v)
		return dmx_fail(d, "zu wenig Speicher");
	d->priv = v;
	d->ops = &ivf_ops;
	snprintf(d->format, sizeof(d->format), "IVF");
	dmx_seek(&d->io, 0);
	if (dmx_readx(&d->io, h, 32) < 0 || memcmp(h, "DKIF", 4) != 0)
		return dmx_fail(d, "IVF: Kopf unvollständig");
	hlen = (int)rl16(h + 6);
	v->fourcc = rb32(h + 8);
	v->den = rl32(h + 16);
	v->num = rl32(h + 20);
	frames = rl32(h + 24);
	if (hlen < 32 || hlen > 1024 || !v->num || !v->den)
		return dmx_fail(d, "IVF: Kopf ungültig");
	v->first = v->next = v->scanned = hlen;
	t = dmx_new_track(d, MP_TRACK_VIDEO);
	t->width = (int)rl16(h + 12);
	t->height = (int)rl16(h + 14);
	t->is_default = 1;
	if (v->fourcc == FOURCC('V', 'P', '9', '0')) {
		t->codec = MP_VCODEC_VP9;
		dmx_set_name(t, "VP9");
	} else if (v->fourcc == FOURCC('A', 'V', '0', '1')) {
		t->codec = MP_VCODEC_AV1;
		dmx_set_name(t, "AV1");
	} else {
		char n[5];

		for (int k = 0; k < 4; k++)
			n[k] = h[8 + k] >= 32 && h[8 + k] < 127 ? (char)h[8 + k] : '?';
		n[4] = 0;
		t->codec = MP_VCODEC_OTHER;
		dmx_set_name(t, v->fourcc == FOURCC('V', 'P', '8', '0') ? "VP8" : n);
	}
	/* the first frames: VP9 profile, the frame rate from their time stamps */
	{
		int64_t pos = v->first, ts[17];
		int n = 0;

		dmx_io_block(&d->io, 65536);
		while (n < 17) {
			uint32_t size;
			int64_t ticks;
			uint8_t head[32];
			int hl = 0;

			if (frame_at(d, pos, &size, &ticks, head, &hl) < 0)
				break;
			if (n == 0 && t->codec == MP_VCODEC_VP9) {
				dmx_vp9_hdr vh;

				if (dmx_parse_vp9(head, hl, &vh) == 0)
					t->profile = vh.profile;
			}
			ts[n++] = ticks;
			pos += 12 + (int64_t)size;
		}
		dmx_io_block(&d->io, d->probe ? DMX_PROBE_BLOCK : DMX_IO_BLOCK);
		if (n >= 2) {
			int ones = 1;

			for (int k = 1; k < n; k++)
				if (ts[k] - ts[k - 1] != 1)
					ones = 0;
			if (ones) {
				int64_t a = v->den, b = v->num;

				dmx_reduce(&a, &b);
				if (a <= INT32_MAX && b <= INT32_MAX) {
					t->fps_num = (int)a;
					t->fps_den = (int)b;
				}
			} else if (ts[n - 1] > ts[0]) {
				dmx_guess_fps(n - 1, ts[n - 1] - ts[0], v->num, v->den, &t->fps_num, &t->fps_den);
			}
		}
		if (frames && t->fps_num)
			d->duration_us = dmx_rescale(frames, (int64_t)1000000 * t->fps_den, t->fps_num);
	}
	d->can_seek = 1;
	return 0;
}
