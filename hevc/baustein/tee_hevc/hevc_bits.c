/* TEE HEVC building block - made by hevc/baustein/make_baustein.sh from hevc/common/hevc_bits.c; do not edit here: change the
   project's file and run the script again. */
/* TEE HEVC - PPU side: Annex B byte stream, NAL unit header, RBSP extraction, bit reader */
#include "hevc_bits.h"

#include <stdlib.h>
#include <string.h>

/* ---- Annex B (B.2 byte_stream_nal_unit, B.3 decoding of the byte stream) ---------------------------------------- */
int hevc_annexb_next(const uint8_t *buf, size_t size, int eof, size_t *nal_start, size_t *nal_end, size_t *next)
{
	size_t i = 0;

	for (;;) {
		size_t sc = 0, e = 0, end;
		int found = 0;

		/* start_code_prefix_one_3bytes; zero_byte and leading_zero_8bits before it are skipped with the bytes
		   before the start code */
		for (size_t k = i; k + 2 < size; k++)
			if (buf[k] == 0 && buf[k + 1] == 0 && buf[k + 2] == 1) {
				sc = k;
				found = 1;
				break;
			}
		if (!found) {
			/* keep the last two bytes: they may begin a start code completed by the next data */
			*next = eof ? size : (size - i > 2 ? size - 2 : i);
			return 0;
		}
		/* the NAL unit ends before the next three-byte sequence 0x000000 or 0x000001 (B.3) */
		found = 0;
		for (size_t k = sc + 3; k + 2 < size; k++)
			if (buf[k] == 0 && buf[k + 1] == 0 && buf[k + 2] <= 1) {
				e = k;
				found = 1;
				break;
			}
		if (!found) {
			if (!eof) {
				*next = sc;
				return 0;
			}
			e = size;
		}
		/* trailing_zero_8bits are not part of the NAL unit (its last byte is not 0x00) */
		end = e;
		while (end > sc + 3 && buf[end - 1] == 0)
			end--;
		if (end > sc + 3) {
			*nal_start = sc + 3;
			*nal_end = end;
			*next = e;
			return 1;
		}
		if (e >= size) {
			*next = size;
			return 0;
		}
		i = e;                               /* empty NAL unit */
	}
}

/* ---- bit reader -------------------------------------------------------------------------------------------------- */
void hevc_br_init(hevc_br *b, const uint8_t *buf, size_t size, const hevc_trace *trace, uint32_t trace_base)
{
	size_t last = size;

	b->buf = buf;
	b->size = size;
	b->pos = 0;
	b->overrun = 0;
	b->bad_code = 0;
	b->trace = trace;
	b->trace_base = trace_base;
	/* 7.2 more_rbsp_data(): the last bit equal to 1 in the RBSP is the rbsp_stop_one_bit */
	while (last > 0 && buf[last - 1] == 0)
		last--;
	if (last == 0)
		b->stop = 0;
	else {
		int bit = 0;

		while (!((buf[last - 1] >> bit) & 1))
			bit++;
		b->stop = (last - 1) * 8 + (size_t)(7 - bit);
	}
}

uint32_t hevc_br_u(hevc_br *b, int n)
{
	uint32_t v = 0;

	while (n > 0) {
		const size_t byte = b->pos >> 3;
		const int bit = (int)(b->pos & 7);
		int take = 8 - bit;
		unsigned cur = 0;

		if (take > n)
			take = n;
		if (byte < b->size)
			cur = b->buf[byte];
		else
			b->overrun = 1;
		v = (v << take) | ((cur >> (8 - bit - take)) & ((1u << take) - 1));
		b->pos += (size_t)take;
		n -= take;
	}
	return v;
}

/* 9.2: ue(v) - leadingZeroBits, then codeNum = 2^leadingZeroBits - 1 + read_bits(leadingZeroBits) */
uint32_t hevc_br_ue(hevc_br *b)
{
	int lz = 0;

	while (hevc_br_u(b, 1) == 0) {
		if (b->overrun || ++lz > 31) {
			b->bad_code = 1;
			return UINT32_MAX;
		}
	}
	if (lz == 0)
		return 0;
	return (uint32_t)(((uint64_t)1 << lz) - 1 + hevc_br_u(b, lz));
}

/* 9.2.2: se(v) - (-1)^(k+1) * Ceil(k / 2) */
int32_t hevc_br_se(hevc_br *b)
{
	const uint32_t k = hevc_br_ue(b);

	if (b->bad_code)
		return 0;
	return (k & 1) ? (int32_t)((k >> 1) + 1) : -(int32_t)(k >> 1);
}

int hevc_br_more_rbsp_data(const hevc_br *b)
{
	return b->pos < b->stop;
}

static void trace_el(hevc_br *b, size_t start, const char *name, int nidx, int i0, int i1, int i2, int64_t v)
{
	if (b->trace && b->trace->element) {
		const int idx[3] = { i0, i1, i2 };

		b->trace->element(b->trace->user, (uint32_t)(b->trace_base + start), name, nidx, idx, v);
	}
}

uint32_t hevc_br_tu(hevc_br *b, int n, const char *name, int nidx, int i0, int i1, int i2)
{
	const size_t start = b->pos;
	const uint32_t v = hevc_br_u(b, n);

	trace_el(b, start, name, nidx, i0, i1, i2, v);
	return v;
}

uint32_t hevc_br_tue(hevc_br *b, const char *name, int nidx, int i0, int i1, int i2)
{
	const size_t start = b->pos;
	const uint32_t v = hevc_br_ue(b);

	trace_el(b, start, name, nidx, i0, i1, i2, v);
	return v;
}

int32_t hevc_br_tse(hevc_br *b, const char *name, int nidx, int i0, int i1, int i2)
{
	const size_t start = b->pos;
	const int32_t v = hevc_br_se(b);

	trace_el(b, start, name, nidx, i0, i1, i2, v);
	return v;
}

int hevc_br_trailing_bits(hevc_br *b, hevc_err *err, const char *what)
{
	const size_t at = b->pos;

	if (hevc_br_failed(b))
		return hevc_fail(err, HEVC_E_BITSTREAM, "%s: data end reached before rbsp_trailing_bits", what);
	if (hevc_br_tu(b, 1, "rbsp_stop_one_bit", 0, 0, 0, 0) != 1)
		return hevc_fail(err, HEVC_E_BITSTREAM, "%s: rbsp_stop_one_bit is 0 (bit %zu)", what, at);
	while (!hevc_br_aligned(b))
		if (hevc_br_tu(b, 1, "rbsp_alignment_zero_bit", 0, 0, 0, 0) != 0)
			return hevc_fail(err, HEVC_E_BITSTREAM, "%s: rbsp_alignment_zero_bit is 1", what);
	/* the stop bit must be the last bit equal to 1: else syntax elements were left unread */
	if (at != b->stop || hevc_br_failed(b))
		return hevc_fail(err, HEVC_E_BITSTREAM, "%s: rbsp_trailing_bits at bit %zu, but the RBSP ends at bit %zu",
		                 what, at, b->stop);
	return HEVC_OK;
}

int hevc_nal_header(const uint8_t *nal, size_t size, const hevc_trace *trace, hevc_nal_hdr *h, hevc_err *err)
{
	hevc_br b;
	unsigned tid1;

	if (size < 2)
		return hevc_fail(err, HEVC_E_BITSTREAM, "NAL unit of %zu bytes (no header)", size);
	hevc_br_init(&b, nal, 2, trace, 0);
	if (hevc_br_tu(&b, 1, "forbidden_zero_bit", 0, 0, 0, 0) != 0)
		return hevc_fail(err, HEVC_E_BITSTREAM, "forbidden_zero_bit is 1");
	h->type = (int)hevc_br_tu(&b, 6, "nal_unit_type", 0, 0, 0, 0);
	h->layer_id = (int)hevc_br_tu(&b, 6, "nuh_layer_id", 0, 0, 0, 0);
	tid1 = hevc_br_tu(&b, 3, "nuh_temporal_id_plus1", 0, 0, 0, 0);
	if (tid1 == 0)
		return hevc_fail(err, HEVC_E_BITSTREAM, "nuh_temporal_id_plus1 is 0 (NAL unit type %d)", h->type);
	h->temporal_id = (int)tid1 - 1;
	/* 7.4.2.2: TemporalId of IRAP pictures, VPS, SPS, EOS and EOB is 0 (nuh_layer_id 0) */
	if (h->layer_id == 0 && h->temporal_id != 0 &&
	    ((h->type >= HEVC_NAL_BLA_W_LP && h->type <= 23) || h->type == HEVC_NAL_VPS || h->type == HEVC_NAL_SPS ||
	     h->type == HEVC_NAL_EOS || h->type == HEVC_NAL_EOB))
		return hevc_fail(err, HEVC_E_BITSTREAM, "NAL unit type %d with TemporalId %d", h->type, h->temporal_id);
	return HEVC_OK;
}

/* ---- RBSP (7.3.1.1 nal_unit, 7.4.2 emulation prevention) ------------------------------------------------------------ */
static int grow(void **p, size_t *cap, size_t need, size_t elem)
{
	if (need <= *cap)
		return 0;
	{
		size_t n = *cap ? *cap : 4096;
		void *q;

		while (n < need)
			n *= 2;
		q = realloc(*p, n * elem);
		if (!q)
			return -1;
		*p = q;
		*cap = n;
	}
	return 0;
}

int hevc_rbsp_extract(hevc_rbsp *r, const uint8_t *nal, size_t size, hevc_err *err)
{
	size_t o = 0;
	int zeros = 0;

	/* trailing zero bytes do not belong to a NAL unit (B.2; a NAL unit's last byte is never 0x00) */
	while (size > 2 && nal[size - 1] == 0)
		size--;
	if (size < 2)
		return hevc_fail(err, HEVC_E_BITSTREAM, "NAL unit of %zu bytes (no header)", size);
	if (grow((void **)&r->buf, &r->cap, size - 2 + 8, 1))
		return hevc_fail(err, HEVC_E_MEMORY, "RBSP buffer (%zu bytes)", size);
	r->n_epb = 0;
	for (size_t i = 2; i < size; i++) {
		const uint8_t c = nal[i];

		if (zeros >= 2) {
			if (c == 3) {
				/* emulation_prevention_three_byte; the following byte (when present) is 0x00 .. 0x03 */
				if (i + 1 < size && nal[i + 1] > 3)
					return hevc_fail(err, HEVC_E_BITSTREAM,
					                 "NAL unit byte %zu: 0x000003 followed by 0x%02x", i, nal[i + 1]);
				if (grow((void **)&r->epb, &r->cap_epb, r->n_epb + 1, sizeof(uint32_t)))
					return hevc_fail(err, HEVC_E_MEMORY, "emulation prevention list");
				r->epb[r->n_epb++] = (uint32_t)i;
				zeros = 0;
				continue;
			}
			if (c <= 2)
				return hevc_fail(err, HEVC_E_BITSTREAM, "NAL unit byte %zu: forbidden sequence 0x0000%02x", i - 2, c);
		}
		r->buf[o++] = c;
		zeros = c == 0 ? zeros + 1 : 0;
	}
	memset(r->buf + o, 0, 8);
	r->size = o;
	r->nal_size = size;
	return HEVC_OK;
}

void hevc_rbsp_free(hevc_rbsp *r)
{
	free(r->buf);
	free(r->epb);
	memset(r, 0, sizeof(*r));
}

size_t hevc_rbsp_to_nal(const hevc_rbsp *r, size_t k)
{
	/* the RBSP byte right after emulation prevention byte j is rbsp[epb[j] - 2 - j]; count those <= k */
	size_t lo = 0, hi = r->n_epb;

	while (lo < hi) {
		const size_t mid = (lo + hi) / 2;

		if ((size_t)r->epb[mid] - 2 - mid <= k)
			lo = mid + 1;
		else
			hi = mid;
	}
	return 2 + k + lo;
}

size_t hevc_nal_to_rbsp(const hevc_rbsp *r, size_t p)
{
	size_t lo = 0, hi = r->n_epb;

	while (lo < hi) {
		const size_t mid = (lo + hi) / 2;

		if (r->epb[mid] < p)
			lo = mid + 1;
		else
			hi = mid;
	}
	return p - 2 - lo;
}
