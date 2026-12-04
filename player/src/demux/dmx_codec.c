/* dmx_codec.c - TEE Media Player PS3, containers: the codec headers the demuxers look into (HEVC parameter sets and
   hvcC (H.265 7.3.2, ISO/IEC 14496-15 8.3.3), the VP9 uncompressed header (VP9 bitstream 6.2), AAC's
   AudioSpecificConfig (ISO/IEC 14496-3 1.6.2.1), Opus' OpusHead (RFC 7845 5.1) and MP4's dOps), time arithmetic, the
   tracks' names and what the player can play. Every parser reads within the bytes it is given; broken input sets an
   error, never reads beyond. */
#include <string.h>
#include <stdio.h>
#include "dmx_int.h"

/* ---- memory ---------------------------------------------------------------------------------------------------- */
void *dmx_zalloc(size_t n)
{
	void *p;

	if (n == 0 || n > (size_t)1 << 30)
		return NULL;
	p = dmx_alloc(n);
	if (p)
		memset(p, 0, n);
	return p;
}

int dmx_grow(void **buf, int64_t *cap, int64_t n, size_t elem)
{
	int64_t c = *cap;
	void *p;

	if (n <= c)
		return 0;
	if (n < 0 || elem == 0 || (uint64_t)n > ((uint64_t)1 << 31) / elem)
		return -1;
	c = c < 16 ? 16 : c;
	while (c < n)
		c += c / 2;
	if ((uint64_t)c > ((uint64_t)1 << 31) / elem)
		c = n;
	p = dmx_realloc(*buf, (size_t)c * elem);
	if (!p)
		return -1;
	*buf = p;
	*cap = c;
	return 0;
}

/* ---- bits ------------------------------------------------------------------------------------------------------ */
void dmx_bits_init(dmx_bits *b, const uint8_t *p, int len)
{
	b->p = p;
	b->len_bits = len > 0 ? (int64_t)len * 8 : 0;
	b->pos = 0;
	b->err = 0;
}

uint32_t dmx_u(dmx_bits *b, int n)
{
	uint32_t v = 0;

	for (int i = 0; i < n; i++) {
		uint32_t bit = 0;

		if (b->pos < b->len_bits)
			bit = (uint32_t)(b->p[b->pos >> 3] >> (7 - (b->pos & 7))) & 1;
		else
			b->err = 1;
		b->pos++;
		v = v << 1 | bit;
	}
	return v;
}

void dmx_skip_bits(dmx_bits *b, int64_t n)
{
	if (n < 0 || b->pos + n > b->len_bits) {
		b->err = 1;
		b->pos = b->len_bits;
		return;
	}
	b->pos += n;
}

uint32_t dmx_ue(dmx_bits *b)
{
	int zeros = 0;

	while (!dmx_u(b, 1)) {
		if (b->err || ++zeros > 31) {
			b->err = 1;
			return 0;
		}
	}
	if (zeros == 0)
		return 0;
	return (uint32_t)(((uint64_t)1 << zeros) - 1 + dmx_u(b, zeros));
}

int32_t dmx_se(dmx_bits *b)
{
	uint32_t k = dmx_ue(b);

	return (k & 1) ? (int32_t)((k >> 1) + 1) : -(int32_t)(k >> 1);
}

/* ---- time ------------------------------------------------------------------------------------------------------ */
int64_t dmx_mul(int64_t a, int64_t b)
{
	if (a == DMX_NOTS || b == DMX_NOTS)
		return DMX_NOTS;
	if (a == 0 || b == 0)
		return 0;
	{
		uint64_t ua = a > 0 ? (uint64_t)a : -(uint64_t)a, ub = b > 0 ? (uint64_t)b : -(uint64_t)b;

		if (ua > (uint64_t)INT64_MAX / ub)
			return DMX_NOTS;
	}
	return a * b;
}

int64_t dmx_rescale(int64_t a, int64_t b, int64_t c)
{
	uint64_t ua, r, hi, lo, q;
	int neg;

	if (a == DMX_NOTS || c <= 0 || b < 0)
		return DMX_NOTS;
	neg = a < 0;
	ua = neg ? -(uint64_t)a : (uint64_t)a;
	r = (uint64_t)c / 2;
	if (ua < ((uint64_t)1 << 31) && (uint64_t)b < ((uint64_t)1 << 31)) {
		q = (ua * (uint64_t)b + r) / (uint64_t)c;
		return neg ? -(int64_t)q : (int64_t)q;
	}
	/* 128-bit product ua * b + r, then a long division by c */
	{
		uint64_t a0 = ua & 0xFFFFFFFFu, a1 = ua >> 32, b0 = (uint64_t)b & 0xFFFFFFFFu, b1 = (uint64_t)b >> 32;
		uint64_t t = a0 * b0, mid1 = a1 * b0, mid2 = a0 * b1, carry;

		lo = t;
		hi = a1 * b1;
		carry = (mid1 & 0xFFFFFFFFu) + (mid2 & 0xFFFFFFFFu) + (lo >> 32);
		lo = (lo & 0xFFFFFFFFu) | carry << 32;
		hi += (mid1 >> 32) + (mid2 >> 32) + (carry >> 32);
		lo += r;
		if (lo < r)
			hi++;
	}
	if (hi >= (uint64_t)c)
		return DMX_NOTS;                    /* the quotient does not fit 64 bits */
	q = 0;
	for (int i = 63; i >= 0; i--) {         /* (hi:lo) / c, bit by bit; hi < c throughout */
		int top = (int)(hi >> 63);

		hi = hi << 1 | lo >> 63;
		lo <<= 1;
		q <<= 1;
		if (top || hi >= (uint64_t)c) {
			hi -= (uint64_t)c;
			q |= 1;
		}
		(void)i;
	}
	if (q > (uint64_t)INT64_MAX)
		return DMX_NOTS;
	return neg ? -(int64_t)q : (int64_t)q;
}

int dmx_fps_runs(const int64_t *delta, const int64_t *count, int n, int64_t tb_num, int64_t tb_den, int *num, int *den)
{
	int64_t vals[32], cnts[32], frames = 0, best = 0, best_c = 0;
	double total = 0;
	int nv = 0;

	*num = *den = 0;
	for (int i = 0; i < n; i++) {
		int k;

		if (delta[i] <= 0 || count[i] <= 0 || delta[i] > ((int64_t)1 << 40) || count[i] > ((int64_t)1 << 31) ||
		    frames > ((int64_t)1 << 40))
			continue;
		frames += count[i];
		total += (double)delta[i] * (double)count[i];
		for (k = 0; k < nv && vals[k] != delta[i]; k++)
			;
		if (k == nv && nv < 32) {
			vals[nv] = delta[i];
			cnts[nv++] = 0;
		}
		if (k < nv)
			cnts[k] += count[i];
	}
	for (int k = 0; k < nv; k++)
		if (cnts[k] > best_c) {
			best_c = cnts[k];
			best = vals[k];
		}
	if (!frames)
		return 0;
	if (best && (double)best >= total / (double)frames * 0.99 && (double)best <= total / (double)frames * 1.01) {
		/* the usual duration is the mean's: its exact rate (a first or last odd one does not count) */
		int64_t a = tb_den, b = dmx_mul(best, tb_num);

		if (dmx_guess_fps(1, best, tb_num, tb_den, num, den))
			return 1;
		if (b != DMX_NOTS && b > 0) {
			dmx_reduce(&a, &b);
			if (a <= INT32_MAX && b <= INT32_MAX && (double)a / (double)b > 0.5 && (double)a / (double)b < 1000) {
				*num = (int)a;
				*den = (int)b;
				return 1;
			}
		}
	}
	/* durations that jitter (time stamps of whole milliseconds): the mean */
	if (total <= 0 || total > 9.0e18)
		return 0;
	return dmx_guess_fps(frames, (int64_t)total, tb_num, tb_den, num, den);
}

void dmx_reduce(int64_t *num, int64_t *den)
{
	int64_t a = *num < 0 ? -*num : *num, b = *den < 0 ? -*den : *den;

	while (b) {
		int64_t t = a % b;

		a = b;
		b = t;
	}
	if (a > 1) {
		*num /= a;
		*den /= a;
	}
}

int dmx_guess_fps(int64_t frames, int64_t ticks, int64_t tb_num, int64_t tb_den, int *num, int *den)
{
	static const int rates[][2] = {
		{ 24000, 1001 }, { 24, 1 }, { 25, 1 }, { 30000, 1001 }, { 30, 1 }, { 48, 1 }, { 50, 1 }, { 60000, 1001 },
		{ 60, 1 }, { 72, 1 }, { 90, 1 }, { 100, 1 }, { 120000, 1001 }, { 120, 1 }, { 144, 1 }, { 240, 1 },
		{ 15, 1 }, { 12, 1 }, { 10, 1 }, { 5, 1 }, { 25, 2 }, { 15000, 1001 }, { 48000, 1001 }, { 1, 1 }
	};
	double fps;

	*num = *den = 0;
	if (frames <= 0 || ticks <= 0 || tb_num <= 0 || tb_den <= 0)
		return 0;
	fps = (double)frames * (double)tb_den / ((double)ticks * (double)tb_num);
	if (!(fps > 0.5 && fps < 1000.0))
		return 0;
	{
		/* the nearest usual rate within 0.1 % (60 and 60000/1001 are 0.1 % apart: the nearer one) */
		int best = -1;
		double best_err = 0.001;

		for (size_t i = 0; i < sizeof(rates) / sizeof(rates[0]); i++) {
			double r = (double)rates[i][0] / rates[i][1], err = fps > r ? fps / r - 1 : r / fps - 1;

			if (err < best_err) {
				best_err = err;
				best = (int)i;
			}
		}
		if (best >= 0) {
			*num = rates[best][0];
			*den = rates[best][1];
			return 1;
		}
	}
	{
		int64_t n = (int64_t)(fps * 1000.0 + 0.5), d = 1000;

		dmx_reduce(&n, &d);
		*num = (int)n;
		*den = (int)d;
	}
	return 1;
}

/* ---- HEVC ------------------------------------------------------------------------------------------------------ */
int dmx_hevc_unescape(uint8_t *dst, int cap, const uint8_t *src, int len)
{
	int n = 0, zeros = 0;

	for (int i = 0; i < len && n < cap; i++) {
		if (zeros >= 2 && src[i] == 3) {
			zeros = 0;
			continue;
		}
		zeros = src[i] == 0 ? zeros + 1 : 0;
		dst[n++] = src[i];
	}
	return n;
}

/* profile_tier_level(1, max_sub_layers_minus1): the general part into s (if not NULL) */
static void parse_ptl(dmx_bits *b, int max_sub_layers_minus1, dmx_hevc_sps *s)
{
	int sub_profile[8] = { 0 }, sub_level[8] = { 0 };
	int space = (int)dmx_u(b, 2), tier = (int)dmx_u(b, 1), idc = (int)dmx_u(b, 5);
	uint32_t compat = dmx_u(b, 32);
	int level;

	dmx_skip_bits(b, 4 + 43 + 1);
	level = (int)dmx_u(b, 8);
	if (s) {
		s->profile_space = space;
		s->tier = tier;
		s->profile_idc = idc;
		s->compat = compat;
		s->level_idc = level;
	}
	for (int i = 0; i < max_sub_layers_minus1; i++) {
		sub_profile[i] = (int)dmx_u(b, 1);
		sub_level[i] = (int)dmx_u(b, 1);
	}
	if (max_sub_layers_minus1 > 0)
		for (int i = max_sub_layers_minus1; i < 8; i++)
			dmx_skip_bits(b, 2);
	for (int i = 0; i < max_sub_layers_minus1; i++) {
		if (sub_profile[i])
			dmx_skip_bits(b, 88);
		if (sub_level[i])
			dmx_skip_bits(b, 8);
	}
}

static int nal_rbsp(const uint8_t *nal, int len, uint8_t *buf, int cap, dmx_bits *b)
{
	int n;

	if (len < 3)
		return -1;
	n = dmx_hevc_unescape(buf, cap, nal, len);
	dmx_bits_init(b, buf + 2, n - 2);          /* after the 2-byte NAL unit header */
	return 0;
}

int dmx_hevc_parse_vps(const uint8_t *nal, int len, uint32_t *num_units_in_tick, uint32_t *time_scale)
{
	uint8_t buf[1024];
	dmx_bits b;
	int max_sub, ordering, max_layer_id;
	uint32_t num_sets;

	*num_units_in_tick = *time_scale = 0;
	if (nal_rbsp(nal, len, buf, sizeof(buf), &b) < 0)
		return -1;
	dmx_skip_bits(&b, 4 + 1 + 1 + 6);
	max_sub = (int)dmx_u(&b, 3);
	dmx_skip_bits(&b, 1 + 16);
	parse_ptl(&b, max_sub, NULL);
	ordering = (int)dmx_u(&b, 1);
	for (int i = ordering ? 0 : max_sub; i <= max_sub; i++) {
		dmx_ue(&b);
		dmx_ue(&b);
		dmx_ue(&b);
	}
	max_layer_id = (int)dmx_u(&b, 6);
	num_sets = dmx_ue(&b);
	if (b.err || num_sets > 1023)
		return -1;
	dmx_skip_bits(&b, (int64_t)num_sets * (max_layer_id + 1));
	if (dmx_u(&b, 1)) {
		uint32_t t = dmx_u(&b, 32), sc = dmx_u(&b, 32);

		if (!b.err && t && sc) {
			*num_units_in_tick = t;
			*time_scale = sc;
		}
	}
	return b.err ? -1 : 0;
}

static void skip_scaling_list_data(dmx_bits *b)
{
	for (int size = 0; size < 4 && !b->err; size++)
		for (int m = 0; m < 6; m += size == 3 ? 3 : 1) {
			if (!dmx_u(b, 1)) {
				dmx_ue(b);
			} else {
				int coefs = 1 << (4 + (size << 1));

				if (coefs > 64)
					coefs = 64;
				if (size > 1)
					dmx_se(b);
				for (int i = 0; i < coefs && !b->err; i++)
					dmx_se(b);
			}
		}
}

int dmx_hevc_parse_sps(const uint8_t *nal, int len, dmx_hevc_sps *s)
{
	uint8_t buf[4096];
	dmx_bits b;
	int ordering, nsets, num_delta[65];
	uint32_t w, h, cw[4] = { 0 };

	memset(s, 0, sizeof(*s));
	if (nal_rbsp(nal, len, buf, sizeof(buf), &b) < 0)
		return -1;
	s->vps_id = (int)dmx_u(&b, 4);
	s->max_sub_layers = (int)dmx_u(&b, 3) + 1;
	if (s->max_sub_layers > 7)
		return -1;
	dmx_skip_bits(&b, 1);
	parse_ptl(&b, s->max_sub_layers - 1, s);
	s->sps_id = (int)dmx_ue(&b);
	s->chroma_format_idc = (int)dmx_ue(&b);
	if (s->sps_id > 15 || s->chroma_format_idc > 3)
		return -1;
	if (s->chroma_format_idc == 3)
		s->separate_colour_plane = (int)dmx_u(&b, 1);
	w = dmx_ue(&b);
	h = dmx_ue(&b);
	if (dmx_u(&b, 1))
		for (int i = 0; i < 4; i++)
			cw[i] = dmx_ue(&b);
	s->bit_depth_luma = (int)dmx_ue(&b) + 8;
	s->bit_depth_chroma = (int)dmx_ue(&b) + 8;
	s->log2_max_poc_lsb = (int)dmx_ue(&b) + 4;
	if (b.err || w == 0 || h == 0 || w > 16888 || h > 16888 || s->log2_max_poc_lsb > 16 || s->bit_depth_luma > 16 ||
	    s->bit_depth_chroma > 16)
		return -1;
	{
		int sw = s->chroma_format_idc == 1 || s->chroma_format_idc == 2 ? 2 : 1;
		int sh = s->chroma_format_idc == 1 ? 2 : 1;
		int64_t cx, cy;

		if (s->separate_colour_plane)
			sw = sh = 1;
		cx = ((int64_t)cw[0] + cw[1]) * sw;
		cy = ((int64_t)cw[2] + cw[3]) * sh;
		s->width = cx < w ? (int)(w - cx) : (int)w;
		s->height = cy < h ? (int)(h - cy) : (int)h;
	}
	ordering = (int)dmx_u(&b, 1);
	for (int i = ordering ? 0 : s->max_sub_layers - 1; i < s->max_sub_layers; i++) {
		s->max_dec_pic_buffering = (int)dmx_ue(&b) + 1;
		s->max_num_reorder = (int)dmx_ue(&b);
		s->max_latency_increase_plus1 = (int)dmx_ue(&b);
	}
	for (int i = 0; i < 6; i++)
		dmx_ue(&b);                          /* coding / transform block sizes and depths */
	if (dmx_u(&b, 1) && dmx_u(&b, 1))        /* scaling_list_enabled, sps_scaling_list_data_present */
		skip_scaling_list_data(&b);
	dmx_skip_bits(&b, 2);                    /* amp, sao */
	if (dmx_u(&b, 1)) {                      /* pcm */
		dmx_skip_bits(&b, 8);
		dmx_ue(&b);
		dmx_ue(&b);
		dmx_skip_bits(&b, 1);
	}
	nsets = (int)dmx_ue(&b);
	if (b.err || nsets > 64)
		return -1;
	for (int i = 0; i < nsets; i++) {        /* st_ref_pic_set(i) */
		int inter = i != 0 ? (int)dmx_u(&b, 1) : 0;

		if (inter) {
			int ref = i - 1, n = 0;

			dmx_skip_bits(&b, 1);            /* delta_rps_sign */
			dmx_ue(&b);                      /* abs_delta_rps_minus1 */
			for (int j = 0; j <= num_delta[ref]; j++) {
				int used = (int)dmx_u(&b, 1), use_delta = 1;

				if (!used)
					use_delta = (int)dmx_u(&b, 1);
				if (used || use_delta)
					n++;
			}
			num_delta[i] = n;
		} else {
			uint32_t neg = dmx_ue(&b), pos = dmx_ue(&b);

			if (neg > 16 || pos > 16)
				return -1;
			for (uint32_t j = 0; j < neg + pos; j++) {
				dmx_ue(&b);
				dmx_skip_bits(&b, 1);
			}
			num_delta[i] = (int)(neg + pos);
		}
		if (b.err || num_delta[i] > 32)
			return -1;
	}
	if (dmx_u(&b, 1)) {                      /* long_term_ref_pics_present */
		uint32_t n = dmx_ue(&b);

		if (n > 32)
			return -1;
		dmx_skip_bits(&b, (int64_t)n * (s->log2_max_poc_lsb + 1));
	}
	dmx_skip_bits(&b, 2);                    /* temporal mvp, strong intra smoothing */
	if (dmx_u(&b, 1)) {                      /* vui_parameters */
		if (dmx_u(&b, 1) && dmx_u(&b, 8) == 255)
			dmx_skip_bits(&b, 32);
		if (dmx_u(&b, 1))
			dmx_skip_bits(&b, 1);
		if (dmx_u(&b, 1)) {
			dmx_skip_bits(&b, 4);
			if (dmx_u(&b, 1))
				dmx_skip_bits(&b, 24);
		}
		if (dmx_u(&b, 1)) {
			dmx_ue(&b);
			dmx_ue(&b);
		}
		dmx_skip_bits(&b, 1);                /* neutral_chroma_indication */
		s->field_seq = (int)dmx_u(&b, 1);
		dmx_skip_bits(&b, 1);                /* frame_field_info_present */
		if (dmx_u(&b, 1))                    /* default_display_window */
			for (int i = 0; i < 4; i++)
				dmx_ue(&b);
		if (dmx_u(&b, 1)) {
			uint32_t t = dmx_u(&b, 32), sc = dmx_u(&b, 32);

			if (!b.err && t && sc) {
				s->timing = 1;
				s->num_units_in_tick = t;
				s->time_scale = sc;
			}
		}
	}
	/* the fields up to the timing info are what the demuxer needs: an error after the picture size only drops the
	   timing */
	if (b.err && !s->timing)
		s->timing = 0;
	s->ok = 1;
	return 0;
}

int dmx_hevc_parse_pps(const uint8_t *nal, int len, dmx_hevc_pps *p)
{
	uint8_t buf[512];
	dmx_bits b;

	memset(p, 0, sizeof(*p));
	if (nal_rbsp(nal, len, buf, sizeof(buf), &b) < 0)
		return -1;
	p->pps_id = (int)dmx_ue(&b);
	p->sps_id = (int)dmx_ue(&b);
	if (b.err || p->pps_id > 63 || p->sps_id > 15)
		return -1;
	p->dependent_slices = (int)dmx_u(&b, 1);
	p->output_flag_present = (int)dmx_u(&b, 1);
	p->num_extra_slice_header_bits = (int)dmx_u(&b, 3);
	dmx_skip_bits(&b, 2);                    /* sign data hiding, cabac_init_present */
	dmx_ue(&b);
	dmx_ue(&b);                              /* num_ref_idx defaults */
	dmx_se(&b);                              /* init_qp_minus26 */
	dmx_skip_bits(&b, 2);                    /* constrained intra, transform skip */
	if (dmx_u(&b, 1))
		dmx_ue(&b);                          /* diff_cu_qp_delta_depth */
	dmx_se(&b);
	dmx_se(&b);                              /* cb / cr qp offsets */
	dmx_skip_bits(&b, 4);                    /* slice chroma qp offsets, weighted pred / bipred, transquant bypass */
	p->tiles = (int)dmx_u(&b, 1);
	p->entropy_sync = (int)dmx_u(&b, 1);
	if (b.err)
		return -1;
	p->ok = 1;
	return 0;
}

int dmx_parse_hvcc(const uint8_t *r, int len, dmx_hvcc *h)
{
	int narrays, pos;

	memset(h, 0, sizeof(*h));
	if (len < 23 || r[0] != 1)
		return -1;
	h->profile_idc = r[1] & 31;
	h->chroma_format_idc = r[16] & 3;
	h->bit_depth = (r[17] & 7) + 8;
	h->nal_length_size = (r[21] & 3) + 1;
	narrays = r[22];
	pos = 23;
	for (int a = 0; a < narrays; a++) {
		int type, n;

		if (pos + 3 > len)
			return -1;
		type = r[pos] & 63;
		n = (int)rb16(r + pos + 1);
		pos += 3;
		for (int k = 0; k < n; k++) {
			int nl;

			if (pos + 2 > len)
				return -1;
			nl = (int)rb16(r + pos);
			pos += 2;
			if (pos + nl > len)
				return -1;
			if (type == 32 && !h->vps_scale)
				dmx_hevc_parse_vps(r + pos, nl, &h->vps_tick, &h->vps_scale);
			if (type == 33 && !h->have_sps && dmx_hevc_parse_sps(r + pos, nl, &h->sps) == 0)
				h->have_sps = 1;
			if (type == 34 && !h->have_pps && dmx_hevc_parse_pps(r + pos, nl, &h->pps) == 0)
				h->have_pps = 1;
			pos += nl;
		}
	}
	h->ok = 1;
	return 0;
}

/* ---- VP9 ------------------------------------------------------------------------------------------------------- */
int dmx_parse_vp9(const uint8_t *p, int len, dmx_vp9_hdr *v)
{
	dmx_bits b;

	memset(v, 0, sizeof(*v));
	dmx_bits_init(&b, p, len);
	if (dmx_u(&b, 2) != 2)
		return -1;
	v->profile = (int)dmx_u(&b, 1);
	v->profile |= (int)dmx_u(&b, 1) << 1;
	if (v->profile == 3 && dmx_u(&b, 1))
		return -1;
	v->show_existing = (int)dmx_u(&b, 1);
	if (v->show_existing) {
		v->ok = !b.err;
		return b.err ? -1 : 0;
	}
	v->key = dmx_u(&b, 1) == 0;
	v->show_frame = (int)dmx_u(&b, 1);
	dmx_skip_bits(&b, 1);                    /* error_resilient_mode */
	if (v->key) {
		int cs;

		if (dmx_u(&b, 24) != 0x498342)
			return -1;
		v->bit_depth = v->profile >= 2 ? (dmx_u(&b, 1) ? 12 : 10) : 8;
		cs = (int)dmx_u(&b, 3);
		if (cs != 7) {
			dmx_skip_bits(&b, 1);
			if (v->profile == 1 || v->profile == 3)
				dmx_skip_bits(&b, 3);
		} else if (v->profile == 1 || v->profile == 3) {
			dmx_skip_bits(&b, 1);
		}
		v->width = (int)dmx_u(&b, 16) + 1;
		v->height = (int)dmx_u(&b, 16) + 1;
	}
	if (b.err)
		return -1;
	v->ok = 1;
	return 0;
}

/* ---- AAC / Opus ------------------------------------------------------------------------------------------------ */
static const int aac_rates[13] = { 96000, 88200, 64000, 48000, 44100, 32000, 24000, 22050, 16000, 12000, 11025, 8000,
                                   7350 };
static const int aac_channels[16] = { 0, 1, 2, 3, 4, 5, 6, 8, 0, 0, 0, 7, 8, 24, 8, 0 };

static int asc_aot(dmx_bits *b)
{
	int aot = (int)dmx_u(b, 5);

	return aot == 31 ? 32 + (int)dmx_u(b, 6) : aot;
}

static int asc_rate(dmx_bits *b)
{
	int i = (int)dmx_u(b, 4);

	return i == 15 ? (int)dmx_u(b, 24) : i < 13 ? aac_rates[i] : 0;
}

int dmx_parse_asc(const uint8_t *p, int len, int *aot, int *rate, int *channels)
{
	dmx_bits b;
	int cfg;

	dmx_bits_init(&b, p, len);
	*aot = asc_aot(&b);
	*rate = asc_rate(&b);
	cfg = (int)dmx_u(&b, 4);
	*channels = aac_channels[cfg];
	if (*aot == 5 || *aot == 29) {           /* explicit SBR / PS: the output rate, then the core's object type */
		int ext = asc_rate(&b);

		if (ext)
			*rate = ext;
		if (*aot == 29 && *channels == 1)
			*channels = 2;
		asc_aot(&b);
	}
	return b.err || *aot == 0 || *rate <= 0 ? -1 : 0;
}

/* a bit writer for dmx_copy_pce (out of room: err) */
typedef struct {
	uint8_t *p;
	int cap, pos, err;
} pce_put;

static void put_bits(pce_put *w, int n, uint32_t v)
{
	for (int i = n - 1; i >= 0; i--) {
		if (w->pos >= w->cap * 8) {
			w->err = 1;
			return;
		}
		if ((v >> i) & 1)
			w->p[w->pos >> 3] |= (uint8_t)(0x80 >> (w->pos & 7));
		w->pos++;
	}
}

static uint32_t copy_bits(dmx_bits *b, pce_put *w, int n)
{
	uint32_t v = dmx_u(b, n);

	put_bits(w, n, v);
	return v;
}

int dmx_copy_pce(dmx_bits *b, uint8_t *out, int cap, int *channels)
{
	pce_put w = { out, cap, 0, 0 };
	int front, side, back, lfe, assoc, cc, ch = 0, comment;

	memset(out, 0, (size_t)cap);
	copy_bits(b, &w, 10);                       /* element_instance_tag, object_type, sampling_frequency_index */
	front = (int)copy_bits(b, &w, 4);
	side = (int)copy_bits(b, &w, 4);
	back = (int)copy_bits(b, &w, 4);
	lfe = (int)copy_bits(b, &w, 2);
	assoc = (int)copy_bits(b, &w, 3);
	cc = (int)copy_bits(b, &w, 4);
	if (copy_bits(b, &w, 1))                    /* mono_mixdown_present: its element number */
		copy_bits(b, &w, 4);
	if (copy_bits(b, &w, 1))                    /* stereo_mixdown_present */
		copy_bits(b, &w, 4);
	if (copy_bits(b, &w, 1))                    /* matrix_mixdown_idx_present: index, pseudo_surround_enable */
		copy_bits(b, &w, 3);
	for (int i = 0; i < front + side + back; i++)
		ch += copy_bits(b, &w, 5) & 16 ? 2 : 1;   /* (is_cpe, element_tag_select) */
	ch += lfe;
	for (int i = 0; i < lfe + assoc; i++)
		copy_bits(b, &w, 4);
	for (int i = 0; i < cc; i++)
		copy_bits(b, &w, 5);
	/* byte_alignment(): the stream's relative to its buffer's start, the copy's to out's */
	dmx_skip_bits(b, (8 - (b->pos & 7)) & 7);
	w.pos = (w.pos + 7) & ~7;
	comment = (int)copy_bits(b, &w, 8);
	for (int i = 0; i < comment; i++)
		copy_bits(b, &w, 8);
	if (b->err || w.err || w.pos > w.cap * 8)
		return -1;
	*channels = ch;
	return w.pos / 8;
}

int dmx_asc_pce_channels(const uint8_t *p, int len)
{
	dmx_bits b;
	int aot, cfg, ch = 0;
	uint8_t tmp[DMX_PCE_MAX];

	dmx_bits_init(&b, p, len);
	aot = asc_aot(&b);
	(void)asc_rate(&b);
	cfg = (int)dmx_u(&b, 4);
	if (aot == 5 || aot == 29) {
		(void)asc_rate(&b);
		aot = asc_aot(&b);
	}
	if (b.err || cfg != 0)
		return -1;
	switch (aot) {
	case 1: case 2: case 3: case 4: case 6: case 7: case 17: case 19: case 20: case 21: case 22: case 23:
		break;
	default:
		return -1;
	}
	dmx_skip_bits(&b, 1);                       /* frameLengthFlag */
	if (dmx_u(&b, 1))                           /* dependsOnCoreCoder */
		dmx_skip_bits(&b, 14);
	dmx_skip_bits(&b, 1);                       /* extensionFlag */
	if (b.err || dmx_copy_pce(&b, tmp, sizeof(tmp), &ch) < 0)
		return 0;
	return ch;
}

int dmx_make_asc(uint8_t out[5], int aot, int rate, int channels, int sbr)
{
	int ri = 15, ci = 0, ext = 15;

	for (int i = 0; i < 13; i++) {
		if (aac_rates[i] == rate)
			ri = i;
		if (aac_rates[i] == rate * 2)
			ext = i;
	}
	if (ri == 15)
		ri = 3;                              /* (an odd rate: 48 kHz; the decoder takes the stream's) */
	for (int i = 1; i < 8; i++)
		if (aac_channels[i] == channels)
			ci = i;
	out[0] = (uint8_t)(aot << 3 | ri >> 1);
	out[1] = (uint8_t)((ri & 1) << 7 | ci << 3);
	if (!sbr || ext == 15)
		return 2;
	/* backward-compatible explicit SBR signalling: sync extension 0x2b7, SBR object type, flag, extension rate */
	out[2] = 0x56;
	out[3] = 0xE5;
	out[4] = (uint8_t)(0x80 | ext << 3);
	return 5;
}

int dmx_parse_opus_head(const uint8_t *p, int len, int *channels, int *preskip)
{
	if (len < 19 || memcmp(p, "OpusHead", 8) != 0 || (p[8] & 0xF0) != 0)
		return -1;
	*channels = p[9];
	*preskip = (int)rl16(p + 10);
	return *channels > 0 ? 0 : -1;
}

int dmx_dops_to_opus_head(const uint8_t *d, int len, uint8_t *out, int cap)
{
	int ch, family, n;

	if (len < 11 || d[0] != 0 || cap < 19)
		return -1;
	ch = d[1];
	family = d[10];
	n = 19;
	memcpy(out, "OpusHead", 8);
	out[8] = 1;
	out[9] = (uint8_t)ch;
	wl16(out + 10, rb16(d + 2));             /* pre-skip */
	wl32(out + 12, rb32(d + 4));             /* input sample rate */
	wl16(out + 16, rb16(d + 8));             /* output gain */
	out[18] = (uint8_t)family;
	if (family != 0) {
		if (len < 13 + ch || cap < 21 + ch)
			return -1;
		memcpy(out + 19, d + 11, (size_t)(2 + ch));
		n += 2 + ch;
	}
	return n;
}

/* ---- Vorbis ---------------------------------------------------------------------------------------------------- */
static int vb_ilog2(int v)
{
	int n = 0;

	while (v > 1) {
		v >>= 1;
		n++;
	}
	return n;
}

int dmx_vorbis_id(dmx_vorbis *v, const uint8_t *p, int64_t n)
{
	if (n < 30 || p[0] != 1 || memcmp(p + 1, "vorbis", 6))
		return -1;
	v->bs[0] = 1 << (p[28] & 15);
	v->bs[1] = 1 << (p[28] >> 4);
	v->prev_bs = v->bs[0];
	return v->bs[0] >= 64 && v->bs[1] >= v->bs[0] && v->bs[1] <= 8192 ? 0 : -1;
}

int dmx_vorbis_setup(dmx_vorbis *v, const uint8_t *p, int64_t n)
{
	int64_t total = n * 8, pos = 0, framing = -1, save;
	int count = 0, last = 0;
#define RBIT(j) ((p[n - 1 - ((j) >> 3)] >> (7 - ((j) & 7))) & 1)

	if (n < 7 || p[0] != 5 || memcmp(p + 1, "vorbis", 6))
		return -1;
	/* behind the last mode: the framing bit (the first 1 from the end, past the padding) */
	while (total - pos > 97) {
		int bit = RBIT(pos);

		pos++;
		if (bit) {
			framing = pos;
			break;
		}
	}
	if (framing < 0)
		return -1;
	/* each mode 41 bits from the end: the mapping (8 bits, below 64), transform and window type (16 bits each, 0),
	   the block flag; in front of the first the count less one (6 bits) - the last place where it matches */
	while (total - pos >= 97) {
		uint32_t map = 0, tr = 0, win = 0, mc = 0;

		for (int k = 0; k < 8; k++)
			map = map << 1 | RBIT(pos + k);
		for (int k = 0; k < 16; k++) {
			tr = tr << 1 | RBIT(pos + 8 + k);
			win = win << 1 | RBIT(pos + 24 + k);
		}
		if (map > 63 || tr || win)
			break;
		pos += 41;                          /* (and the block flag) */
		if (++count > 64)
			break;
		save = pos;
		for (int k = 0; k < 6; k++)
			mc = mc << 1 | RBIT(save + k);
		if ((int)mc + 1 == count)
			last = count;
	}
	if (last < 1 || last > 63)
		return -1;
	v->modes = last;
	v->mode_mask = ((1 << (vb_ilog2(last - 1) + 1)) - 1) << 1;
	v->prev_mask = (v->mode_mask | 1) + 1;
	pos = framing;
	for (int i = last - 1; i >= 0; i--) {
		pos += 40;
		v->mode_long[i] = (uint8_t)RBIT(pos);
		pos++;
	}
#undef RBIT
	v->ok = 1;
	return 0;
}

void dmx_vorbis_reset(dmx_vorbis *v)
{
	v->prev_bs = v->bs[0];
}

int64_t dmx_vorbis_samples(dmx_vorbis *v, const uint8_t *p, int64_t n)
{
	int mode, prev, cur;

	if (!v->ok || n < 1)
		return -1;
	if (p[0] & 1)
		return 0;                           /* (a header packet: no samples) */
	mode = v->modes == 1 ? 0 : (p[0] & v->mode_mask) >> 1;
	if (mode >= v->modes)
		return -1;
	prev = v->prev_bs;
	if (v->mode_long[mode])
		prev = v->bs[(p[0] & v->prev_mask) != 0];   /* (a long block says the previous window's size) */
	cur = v->bs[v->mode_long[mode]];
	v->prev_bs = cur;
	return (prev + cur) >> 2;
}

int dmx_xiph3(const uint8_t *e, int len, const uint8_t *h[3], int hl[3])
{
	int k = 1;

	if (!e || len < 3 || e[0] != 2)
		return -1;
	for (int i = 0; i < 2; i++) {
		hl[i] = 0;
		while (k < len && e[k] == 255 && hl[i] <= len) {
			hl[i] += 255;
			k++;
		}
		if (k >= len)
			return -1;
		hl[i] += e[k++];
	}
	if (hl[0] > len - k || hl[1] > len - k - hl[0])
		return -1;
	hl[2] = len - k - hl[0] - hl[1];
	h[0] = e + k;
	h[1] = h[0] + hl[0];
	h[2] = h[1] + hl[1];
	return 0;
}

/* ---- tracks ---------------------------------------------------------------------------------------------------- */
void dmx_track_init(mp_track *t, int index)
{
	memset(t, 0, sizeof(*t));
	t->index = index;
	t->type = MP_TRACK_OTHER;
	t->profile = -1;
}

void dmx_set_name(mp_track *t, const char *name)
{
	snprintf(t->codec_name, sizeof(t->codec_name), "%s", name);
}

int dmx_pcm_ok(int bits, int is_float)
{
	return is_float ? bits == 32 || bits == 64 : bits == 8 || bits == 16 || bits == 24 || bits == 32;
}

int dmx_set_pcm(mp_demux *d, int i, int bits, int is_float, int big_endian, uint32_t mask)
{
	mp_track *t = &d->tracks[i];
	uint8_t e[7];

	t->codec = MP_ACODEC_PCM;
	dmx_set_name(t, "PCM");
	e[0] = (uint8_t)(bits > 0 && bits < 256 ? bits : 0);
	e[1] = (uint8_t)(is_float != 0);
	e[2] = (uint8_t)(big_endian != 0);
	wl32(e + 3, mask);
	return dmx_set_extra(d, i, e, mask ? 7 : 3);
}

void dmx_hevc_note(mp_demux *d, int i, const dmx_hevc_sps *s, const dmx_hevc_pps *p)
{
	mp_track *t = &d->tracks[i];

	if (s && s->ok) {
		d->hevc_chroma[i] = s->chroma_format_idc + 1;     /* (0 = not known) */
		d->hevc_depth[i] = s->bit_depth_luma > s->bit_depth_chroma ? s->bit_depth_luma : s->bit_depth_chroma;
		if (t->profile < 0)
			t->profile = s->profile_idc;
		if (!t->width) {
			t->width = s->width;
			t->height = s->height;
		}
		if (!t->fps_num && s->timing && s->time_scale && s->num_units_in_tick) {
			int64_t n = s->time_scale, dd = s->num_units_in_tick;

			dmx_reduce(&n, &dd);
			if (n > 0 && n <= INT32_MAX && dd > 0 && dd <= INT32_MAX) {
				t->fps_num = (int)n;
				t->fps_den = (int)dd;
			}
		}
	}
	if (p && p->ok && p->tiles)
		d->hevc_tiles[i] = 1;
}
