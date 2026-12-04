/* dmx_annexb.c - TEE Media Player PS3, containers: HEVC Annex B elementary streams (.hevc / .265 / .h265, H.265
   Annex B byte streams).

   Access units (H.265 7.4.2.4.4): a new one begins at the first of these NAL units (nuh_layer_id 0) after the last
   VCL NAL unit of a picture: AUD, VPS, SPS, PPS, prefix SEI, NAL types 41..44 and 48..55, or a VCL NAL unit with
   first_slice_segment_in_pic_flag (types 0..9 and 16..21: the reserved VCL types join the picture they are in, as in
   ffmpeg's parser); EOS / EOB and suffix SEI end the access unit they are in. The zero_byte of a 4-byte start code
   belongs to the unit it starts (further zeros to the one before). A packet is all bytes of an access unit, start
   codes kept (nal_length_size 0).
   Key: the picture is IRAP (types 16..23).
   Time: the stream has none. The frame rate is the SPS VUI timing, else the VPS timing, else 30000/1001. A picture's
   pts is its place in the output order: within a coded video sequence the output order is the POC order, so
   pts = (seg_frame + POC - seg_poc) x frame duration, where a sequence that restarts the POC (IDR, BLA, a CRA first in
   the stream or after an end of sequence) continues after the largest frame given before (seg_frame) and maps its
   lowest output POC (the IRAP's, or a RADL picture's in front of it: looked ahead) to it. This assumes POCs one apart
   in output order (x265, the HM, VideoToolbox, NVENC all do so). RASL pictures of such a restart are not output
   (they get their places all the same). dts: unknown.
   Seeking: an index of the IRAP pictures (position, place, POC state) built while reading and, as far as a seek
   needs, by walking the access units ahead (headers only). The pts of a picture are the same whichever way it was
   reached. */
#include <string.h>
#include <stdio.h>
#include "dmx_int.h"

typedef struct {
	int64_t pos;                            /* the access unit */
	int64_t frame, poc, seg_poc, seg_frame;
	int reset;                              /* it restarted the POC (its RASL pictures are not output) */
} irap_e;

typedef struct {
	int64_t start, end;                     /* the access unit's bytes */
	int type, tid;                          /* the picture's first VCL NAL unit (-1: no picture) */
	int pps_ok;
	int pic_output;
	int64_t poc_lsb;                        /* DMX_NOTS: an IDR or not parsed */
	int log2_max_lsb;
	int eos;                                /* an end of sequence / bitstream inside */
} au_info;

typedef struct {
	dmx_hevc_sps sps[16];
	dmx_hevc_pps pps[64];
	uint8_t vps_tick_ok;
	uint32_t vps_tick, vps_scale;
	int64_t fps_num, fps_den;
	int64_t next;                           /* where the next access unit starts */
	int first;                              /* no picture yet */
	int after_eos;
	int64_t prev_tid0;                      /* POC of the previous TemporalId-0 reference picture */
	int64_t seg_poc, seg_frame;             /* this POC sequence: its lowest output POC and the frame it maps to */
	int64_t max_frame;                      /* the largest frame given so far (-1: none) */
	int rasl_skip;                          /* the last IRAP restarted the POC: its RASL pictures are not output */
	irap_e *ix;
	int64_t nix, ix_cap;
	int index_done;
	int64_t restore;                        /* the index entry the next access unit is (after a seek), -1 */
	int64_t max_all;                        /* the largest frame seen anywhere (the duration once at the end) */
	uint8_t *ps;                            /* the first VPS / SPS / PPS (Annex B), the track's extradata */
	int64_t ps_len, ps_cap;
} annexb;

static int is_vcl(int t) { return (t >= 0 && t <= 9) || (t >= 16 && t <= 21); }
static int is_irap(int t) { return t >= 16 && t <= 23; }
static int starts_au(int t)
{
	return (t >= 32 && t <= 35) || t == 39 || (t >= 41 && t <= 44) || (t >= 48 && t <= 55);
}

/* the first 00 00 01 in p[0 .. n) (all three bytes inside), -1 */
static int scan_sc(const uint8_t *p, int n)
{
	int i = 2;

	while (i < n) {
		if (p[i] > 1)
			i += 3;
		else if (p[i] == 1) {
			if (p[i - 1] == 0 && p[i - 2] == 0)
				return i - 2;
			i += 3;
		} else {
			i++;
		}
	}
	return -1;
}

/* the next start code at or after `from` in the file: its position, -1 */
static int64_t find_sc(dmx_io *io, int64_t from)
{
	for (;;) {
		int got, k;
		const uint8_t *p;

		dmx_seek(io, from);
		p = dmx_peek(io, io->cap, &got);
		if (got < 3)
			return -1;
		k = scan_sc(p, got);
		if (k >= 0)
			return from + k;
		if (got < io->cap && from + got >= io->size)
			return -1;
		from += got - 2;
	}
}

/* parameter sets and the first slice segment header (from its NAL header on, escaped, len bytes) */
static void take_ps(annexb *a, int type, const uint8_t *nal, int len)
{
	if (type == 32) {
		uint32_t t, s;

		if (dmx_hevc_parse_vps(nal, len, &t, &s) == 0 && t && s && !a->vps_tick_ok) {
			a->vps_tick = t;
			a->vps_scale = s;
			a->vps_tick_ok = 1;
		}
	} else if (type == 33) {
		dmx_hevc_sps s;

		if (dmx_hevc_parse_sps(nal, len, &s) == 0)
			a->sps[s.sps_id] = s;
	} else if (type == 34) {
		dmx_hevc_pps p;

		if (dmx_hevc_parse_pps(nal, len, &p) == 0)
			a->pps[p.pps_id] = p;
	}
}

static void parse_slice(annexb *a, au_info *au, const uint8_t *nal, int len)
{
	uint8_t buf[96];
	int n = dmx_hevc_unescape(buf, sizeof(buf), nal, len);
	dmx_bits b;
	uint32_t pps_id;
	const dmx_hevc_pps *pp;
	const dmx_hevc_sps *sp;
	int type = au->type;

	if (n < 3)
		return;
	dmx_bits_init(&b, buf + 2, n - 2);
	dmx_u(&b, 1);                            /* first_slice_segment_in_pic_flag (1) */
	if (type >= 16 && type <= 23)
		dmx_u(&b, 1);                        /* no_output_of_prior_pics_flag */
	pps_id = dmx_ue(&b);
	if (b.err || pps_id > 63 || !a->pps[pps_id].ok)
		return;
	pp = &a->pps[pps_id];
	sp = &a->sps[pp->sps_id];
	if (!sp->ok)
		return;
	dmx_skip_bits(&b, pp->num_extra_slice_header_bits);
	dmx_ue(&b);                              /* slice_type */
	au->pic_output = pp->output_flag_present ? (int)dmx_u(&b, 1) : 1;
	if (sp->separate_colour_plane)
		dmx_skip_bits(&b, 2);
	au->log2_max_lsb = sp->log2_max_poc_lsb;
	if (type != 19 && type != 20)
		au->poc_lsb = dmx_u(&b, sp->log2_max_poc_lsb);
	if (b.err)
		return;
	au->pps_ok = 1;
}

/* walks the access unit at `start`: its end, its picture; parameter sets are taken on the way. 0, -1 (nothing left) */
static int scan_au(mp_demux *d, annexb *a, int64_t start, au_info *au)
{
	dmx_io *io = &d->io;
	int64_t sc = find_sc(io, start);
	int seen_vcl = 0;

	memset(au, 0, sizeof(*au));
	au->start = start;
	au->type = au->tid = -1;
	au->poc_lsb = DMX_NOTS;
	au->pic_output = 1;
	if (start >= io->size)
		return -1;
	if (sc < 0) {
		au->end = io->size;
		return 0;
	}
	for (;;) {
		int got, type, layer, tid, first_slice;
		const uint8_t *p;
		int64_t nxt;

		dmx_seek(io, sc + 3);
		p = dmx_peek(io, 3, &got);
		if (got < 2) {
			au->end = io->size;
			return 0;
		}
		type = (p[0] >> 1) & 63;
		layer = (p[0] & 1) << 5 | p[1] >> 3;
		tid = (p[1] & 7) - 1;
		first_slice = got >= 3 && (p[2] & 0x80);
		if (seen_vcl && layer == 0 && (starts_au(type) || (is_vcl(type) && first_slice))) {
			int64_t end = sc;

			if (sc > start) {
				dmx_seek(io, sc - 1);
				p = dmx_peek(io, 1, &got);
				if (got == 1 && p[0] == 0)
					end = sc - 1;
			}
			au->end = end;
			return 0;
		}
		if (layer == 0 && (type == 32 || type == 33 || type == 34)) {
			/* a parameter set: its bytes up to the next start code (4 KB at most) */
			int n;
			const uint8_t *q;

			dmx_seek(io, sc + 3);
			q = dmx_peek(io, 4096, &got);
			n = scan_sc(q, got);
			n = n < 0 ? got : n;
			while (n > 0 && q[n - 1] == 0)
				n--;
			take_ps(a, type, q, n);
		}
		if (layer == 0 && is_vcl(type) && !seen_vcl) {
			const uint8_t *q;

			seen_vcl = 1;
			au->type = type;
			au->tid = tid;
			dmx_seek(io, sc + 3);
			q = dmx_peek(io, 64, &got);
			parse_slice(a, au, q, got);
		}
		if (type == 36 || type == 37)
			au->eos = 1;
		nxt = find_sc(io, sc + 3);
		if (nxt < 0) {
			au->end = io->size;
			return 0;
		}
		sc = nxt;
	}
}

/* ---- places in the output order -------------------------------------------------------------------------------- */
static int64_t frame_us(const annexb *a, int64_t frame)
{
	return dmx_rescale(frame, 1000000 * a->fps_den, a->fps_num);
}

/* PicOrderCntVal from slice_pic_order_cnt_lsb and the previous TemporalId-0 picture's POC (H.265 8.3.1) */
static int64_t derive_poc(int64_t prev, int64_t lsb, int log2)
{
	int64_t max = (int64_t)1 << log2, prev_lsb = ((prev % max) + max) % max, prev_msb = prev - prev_lsb;

	if (lsb < prev_lsb && prev_lsb - lsb >= max / 2)
		return prev_msb + max + lsb;
	if (lsb > prev_lsb && lsb - prev_lsb > max / 2)
		return prev_msb - max + lsb;
	return prev_msb + lsb;
}

/* the lowest POC of the RADL pictures that follow the IRAP picture (POC irap) whose access unit ends at `from` */
static int64_t leading_min(mp_demux *d, annexb *a, int64_t from, int64_t irap)
{
	int64_t lo = irap, pos = from;

	for (int k = 0; k < 64; k++) {
		au_info au;

		if (scan_au(d, a, pos, &au) < 0 || au.end <= au.start)
			break;
		pos = au.end;
		if (au.type < 0)
			continue;
		if (au.type < 6 || au.type > 9)
			break;                              /* the first picture that is not a leading one */
		if ((au.type == 6 || au.type == 7) && au.pps_ok && au.poc_lsb != DMX_NOTS) {
			int64_t poc = derive_poc(irap, au.poc_lsb, au.log2_max_lsb);

			if (poc < lo)
				lo = poc;
		}
	}
	return lo;
}

static void index_irap(annexb *a, const au_info *au, int64_t frame, int64_t poc, int reset)
{
	if (a->nix && au->start <= a->ix[a->nix - 1].pos)
		return;
	if (dmx_grow((void **)&a->ix, &a->ix_cap, a->nix + 1, sizeof(irap_e)) < 0)
		return;
	a->ix[a->nix].pos = au->start;
	a->ix[a->nix].frame = frame;
	a->ix[a->nix].poc = poc;
	a->ix[a->nix].seg_poc = a->seg_poc;
	a->ix[a->nix].seg_frame = a->seg_frame;
	a->ix[a->nix].reset = reset;
	a->nix++;
}

/* the place of the access unit's picture in the output order (DMX_NOTS: no picture); keeps the state */
static int64_t place(mp_demux *d, annexb *a, const au_info *au)
{
	int t = au->type, reset, output = au->pic_output;
	int64_t poc, frame;

	if (t < 0)
		return DMX_NOTS;
	if (a->restore >= 0 && a->ix[a->restore].pos == au->start) {
		const irap_e *e = &a->ix[a->restore];

		a->seg_poc = e->seg_poc;
		a->seg_frame = e->seg_frame;
		a->prev_tid0 = e->poc;
		a->rasl_skip = e->reset;
		a->max_frame = e->frame;
		a->first = a->after_eos = 0;
		a->restore = -1;
		return e->frame;
	}
	a->restore = -1;
	if (!au->pps_ok) {
		/* (no parameter sets for it: the place in decoding order) */
		frame = a->max_frame + 1;
		a->max_frame = frame;
		if (frame > a->max_all)
			a->max_all = frame;
		return frame;
	}
	reset = is_irap(t) && ((t >= 16 && t <= 20) || a->first || a->after_eos);
	if (t == 19 || t == 20)
		poc = 0;
	else
		poc = reset ? au->poc_lsb : derive_poc(a->prev_tid0, au->poc_lsb, au->log2_max_lsb);
	if (au->tid == 0 && !(t >= 6 && t <= 9) && !(t <= 14 && !(t & 1)))
		a->prev_tid0 = poc;
	if (reset) {
		int64_t lo = poc;

		if (t == 16 || t == 17 || t == 19 || t >= 21)
			lo = leading_min(d, a, au->end, poc);
		a->seg_frame = a->max_frame + 1;
		a->seg_poc = lo;
		a->rasl_skip = t != 19 && t != 20;
		a->first = a->after_eos = 0;
	} else if (is_irap(t)) {
		a->rasl_skip = 0;
	}
	frame = a->seg_frame + (poc - a->seg_poc);
	if ((t == 8 || t == 9) && a->rasl_skip)
		output = 0;
	if (output && frame > a->max_frame)
		a->max_frame = frame;
	if (frame > a->max_all)
		a->max_all = frame;
	if (au->eos)
		a->after_eos = 1;
	if (is_irap(t))
		index_irap(a, au, frame, poc, reset);
	return frame;
}

/* ---- reading / seeking ----------------------------------------------------------------------------------------- */
static int annexb_read(mp_demux *d, mp_packet *p)
{
	annexb *a = d->priv;
	au_info au;
	int64_t frame, size;
	uint8_t *pk;

	if (!d->enabled[0])
		return 0;
	if (scan_au(d, a, a->next, &au) < 0 || au.end <= au.start)
		return 0;
	frame = place(d, a, &au);
	size = au.end - au.start;
	a->next = au.end;                          /* (also after an error: the next read goes on behind it) */
	pk = dmx_pkt_room(d, size);
	if (!pk)
		return -1;
	dmx_seek(&d->io, au.start);
	if (dmx_readx(&d->io, pk, size) < 0)
		return d->io.err ? dmx_fail(d, "HEVC: Lesefehler") : 0;
	p->track = 0;
	p->data = pk;
	p->size = (int)size;
	p->pos = au.start;
	p->key = is_irap(au.type);
	p->pts_us = frame == DMX_NOTS ? DMX_NOTS : frame_us(a, frame);
	p->dts_us = DMX_NOTS;
	p->duration_us = frame == DMX_NOTS ? 0 : frame_us(a, 1);
	if (a->next >= d->io.size && !a->index_done && a->nix && a->ix[0].pos == 0) {
		/* (read to the end from the start: every IRAP picture is in the index, the duration is known) */
		a->index_done = 1;
		d->duration_us = frame_us(a, a->max_all + 1);
	}
	return 1;
}

static int annexb_seek(mp_demux *d, int64_t target)
{
	annexb *a = d->priv;
	int64_t k = -1;
	/* the reading state, kept for a seek that finds nothing */
	const int64_t s_next = a->next, s_prev = a->prev_tid0, s_sp = a->seg_poc, s_sf = a->seg_frame, s_max = a->max_frame,
	              s_restore = a->restore;
	const int s_first = a->first, s_eos = a->after_eos, s_rasl = a->rasl_skip;

	if (!a->index_done && (a->nix == 0 || frame_us(a, a->ix[a->nix - 1].frame) <= target)) {
		/* walk on from the last IRAP picture indexed (or the start) until one after the target */
		int64_t pos = 0, n0 = a->nix;

		if (a->nix) {
			pos = a->ix[a->nix - 1].pos;
			a->restore = a->nix - 1;
		} else {
			a->first = 1;
			a->after_eos = 0;
			a->max_frame = -1;
			a->restore = -1;
		}
		dmx_io_block(&d->io, 65536);
		for (;;) {
			au_info au;

			if (scan_au(d, a, pos, &au) < 0 || au.end <= au.start) {
				a->index_done = 1;
				d->duration_us = frame_us(a, a->max_all + 1);
				break;
			}
			place(d, a, &au);
			pos = au.end;
			if (a->nix > n0 && frame_us(a, a->ix[a->nix - 1].frame) > target)
				break;
		}
		dmx_io_block(&d->io, DMX_IO_BLOCK);
	}
	for (int64_t i = 0; i < a->nix; i++)
		if (frame_us(a, a->ix[i].frame) <= target)
			k = i;
	if (k < 0 && a->nix)
		k = 0;
	if (k < 0) {
		a->next = s_next;
		a->prev_tid0 = s_prev;
		a->seg_poc = s_sp;
		a->seg_frame = s_sf;
		a->max_frame = s_max;
		a->restore = s_restore;
		a->first = s_first;
		a->after_eos = s_eos;
		a->rasl_skip = s_rasl;
		return dmx_fail(d, "HEVC: kein IRAP-Bild zum Springen");
	}
	a->next = a->ix[k].pos;
	a->restore = k;
	return 0;
}

static void annexb_close(mp_demux *d)
{
	annexb *a = d->priv;

	if (a) {
		dmx_free(a->ix);
		dmx_free(a->ps);
		dmx_free(a);
	}
	d->priv = NULL;
}

static const dmx_ops annexb_ops = { annexb_read, annexb_seek, annexb_close, NULL };

int dmx_annexb_detect(const uint8_t *p, int len)
{
	for (int k = 0; k + 5 <= len && k < 64; k++) {
		int type;

		if (p[k] != 0)
			return 0;
		if (p[k + 1] != 0 || p[k + 2] != 1)
			continue;
		type = (p[k + 3] >> 1) & 63;
		if ((p[k + 3] & 0x80) || (p[k + 3] & 1) || (p[k + 4] >> 3) || !(p[k + 4] & 7))
			return 0;                           /* forbidden bit, a layer above 0, TemporalId + 1 == 0 */
		return type == 32 || type == 33 || type == 34 || type == 35 || type == 39 || (type >= 16 && type <= 21);
	}
	return 0;
}

int dmx_annexb_open(mp_demux *d)
{
	annexb *a = dmx_zalloc(sizeof(*a));
	dmx_io *io = &d->io;
	mp_track *t;
	int64_t sc;
	int have_sps = -1, have_pps = -1;

	if (!a)
		return dmx_fail(d, "zu wenig Speicher");
	d->priv = a;
	d->ops = &annexb_ops;
	snprintf(d->format, sizeof(d->format), "HEVC");
	a->max_frame = a->max_all = -1;
	a->restore = -1;
	a->first = 1;
	/* the parameter sets in front of the first picture: parsed, and (Annex B, 4-byte start codes) the extradata */
	sc = find_sc(io, 0);
	while (sc >= 0 && sc < (2 << 20)) {
		int got, type, n;
		const uint8_t *p;

		dmx_seek(io, sc + 3);
		p = dmx_peek(io, 4096, &got);
		if (got < 2)
			break;
		type = (p[0] >> 1) & 63;
		if (is_vcl(type) && !(p[0] & 1) && !(p[1] >> 3))
			break;
		if (type >= 32 && type <= 34 && !(p[0] & 1) && !(p[1] >> 3)) {
			/* (the unit's bytes up to the next 00 00 01: a 4-byte start code's zero_byte stays with it, as in
			   ffmpeg's extradata; trailing zeros are allowed there) */
			n = scan_sc(p, got);
			n = n < 0 ? got : n;
			take_ps(a, type, p, n);
			if (dmx_grow((void **)&a->ps, &a->ps_cap, a->ps_len + 4 + n, 1) == 0) {
				memcpy(a->ps + a->ps_len, "\0\0\0\1", 4);
				dmx_seek(io, sc + 3);
				p = dmx_peek(io, 4096, &got);
				memcpy(a->ps + a->ps_len + 4, p, (size_t)n);
				a->ps_len += 4 + n;
			}
		}
		sc = find_sc(io, sc + 3);
	}
	for (int i = 0; i < 16 && have_sps < 0; i++)
		if (a->sps[i].ok)
			have_sps = i;
	for (int i = 0; i < 64 && have_pps < 0; i++)
		if (a->pps[i].ok)
			have_pps = i;
	if (have_sps < 0)
		return dmx_fail(d, "HEVC: keine Parameter-Sets am Anfang des Datenstroms");
	t = dmx_new_track(d, MP_TRACK_VIDEO);
	t->codec = MP_VCODEC_HEVC;
	t->is_default = 1;
	t->nal_length_size = 0;
	dmx_set_name(t, "HEVC");
	if (a->ps_len)
		dmx_set_extra(d, 0, a->ps, (int)a->ps_len);
	dmx_hevc_note(d, 0, &a->sps[have_sps], have_pps >= 0 ? &a->pps[have_pps] : NULL);
	if (!t->fps_num && a->vps_tick_ok) {
		int64_t n = a->vps_scale, dd = a->vps_tick;

		dmx_reduce(&n, &dd);
		if (n <= INT32_MAX && dd <= INT32_MAX) {
			t->fps_num = (int)n;
			t->fps_den = (int)dd;
		}
	}
	if (!t->fps_num) {
		t->fps_num = 30000;
		t->fps_den = 1001;
	}
	a->fps_num = t->fps_num;
	a->fps_den = t->fps_den;
	d->can_seek = 1;
	a->next = 0;
	return 0;
}
