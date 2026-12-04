/* TEE HEVC building block - made by hevc/baustein/make_baustein.sh from hevc/common/hevc_bits.h; do not edit here: change the
   project's file and run the script again. */
/* TEE HEVC - PPU side: byte stream (Annex B), NAL unit header (7.3.1.2), RBSP extraction (7.3.1.1, 7.4.2) and the
 * bit reader for the RBSP syntax (u(n), ue(v), se(v), more_rbsp_data, byte alignment), with an optional trace of every
 * syntax element read (name, bit position, value) for the header checks against ffmpeg's trace_headers. */
#ifndef HEVC_BITS_H
#define HEVC_BITS_H

#include "hevc.h"

/* ---- Annex B byte stream (B.2, B.3) ----------------------------------------------------------------------------- */
/* Find the next NAL unit in buf[0 .. size). A NAL unit starts after a start code prefix 0x000001 (3- or 4-byte start
   codes: the zero_byte / leading_zero_8bits before it are skipped) and ends before the next 0x000000 or 0x000001
   three-byte sequence (trailing_zero_8bits, the next start code) or, when eof is set, at the end of buf; trailing zero
   bytes are not part of the NAL unit (its last byte is never 0x00). Empty NAL units are skipped.
   Returns 1 with the NAL unit at buf[*nal_start .. *nal_end) and *next = where the search for the following one
   continues. Returns 0 when buf holds no complete NAL unit; then *next is how many leading bytes can be dropped
   (bytes before a start code; with eof everything). */
int hevc_annexb_next(const uint8_t *buf, size_t size, int eof, size_t *nal_start, size_t *nal_end, size_t *next);

/* ---- NAL unit header (7.3.1.2) ---------------------------------------------------------------------------------- */
typedef struct {
	int type;                                /* nal_unit_type */
	int layer_id;                            /* nuh_layer_id */
	int temporal_id;                         /* TemporalId = nuh_temporal_id_plus1 - 1 */
} hevc_nal_hdr;

/* ---- trace of the syntax elements read (header checks) ------------------------------------------------------------ */
typedef struct {
	/* a syntax structure starts (one per NAL unit: "Sequence Parameter Set", "Picture Parameter Set",
	   "Slice Segment Header") */
	void (*begin)(void *user, const char *title);
	/* one syntax element: bit position in the NAL unit (header included), the spec's name, nidx subscripts in idx[],
	   the value (se(v) signed) */
	void (*element)(void *user, uint32_t bitpos, const char *name, int nidx, const int *idx, int64_t value);
	void *user;
} hevc_trace;

/* ---- bit reader over an RBSP ---------------------------------------------------------------------------------- */
typedef struct {
	const uint8_t *buf;
	size_t size;                             /* bytes */
	size_t pos;                              /* bit position */
	size_t stop;                             /* bit position of the rbsp_stop_one_bit (the last bit equal to 1) */
	int overrun;                             /* a read went past the end (the value read there is 0) */
	int bad_code;                            /* an ue(v) / se(v) code longer than 32 bits + 1 */
	const hevc_trace *trace;                 /* NULL: no trace */
	uint32_t trace_base;                     /* added to pos in the trace (16: the NAL unit header before the RBSP) */
} hevc_br;

void hevc_br_init(hevc_br *b, const uint8_t *buf, size_t size, const hevc_trace *trace, uint32_t trace_base);
uint32_t hevc_br_u(hevc_br *b, int n);       /* u(n), n = 0 .. 32 */
uint32_t hevc_br_ue(hevc_br *b);             /* ue(v), 0 .. 2^32 - 2 (longer codes set bad_code) */
int32_t hevc_br_se(hevc_br *b);              /* se(v) */
int hevc_br_more_rbsp_data(const hevc_br *b); /* 7.2: more data before rbsp_trailing_bits() */
static inline int hevc_br_aligned(const hevc_br *b)
{
	return (b->pos & 7) == 0;
}
static inline size_t hevc_br_left(const hevc_br *b)
{
	return b->pos < b->size * 8 ? b->size * 8 - b->pos : 0;
}
static inline int hevc_br_failed(const hevc_br *b)
{
	return b->overrun || b->bad_code;
}

/* the same with a trace entry (name with nidx subscripts i0, i1, i2) */
uint32_t hevc_br_tu(hevc_br *b, int n, const char *name, int nidx, int i0, int i1, int i2);
uint32_t hevc_br_tue(hevc_br *b, const char *name, int nidx, int i0, int i1, int i2);
int32_t hevc_br_tse(hevc_br *b, const char *name, int nidx, int i0, int i1, int i2);
static inline void hevc_br_begin(hevc_br *b, const char *title)
{
	if (b->trace && b->trace->begin)
		b->trace->begin(b->trace->user, title);
}

/* rbsp_trailing_bits() (7.3.2.11): rbsp_stop_one_bit, then rbsp_alignment_zero_bit until byte aligned.
   HEVC_E_BITSTREAM when the bits differ or more data than trailing zero bits follow (trailing_zeros: cabac_zero_words
   allowed after it, slice data only). */
int hevc_br_trailing_bits(hevc_br *b, hevc_err *err, const char *what);

/* the NAL unit header with the bit reader on the first two bytes (traced like the rest of the NAL unit) */
int hevc_nal_header(const uint8_t *nal, size_t size, const hevc_trace *trace, hevc_nal_hdr *h, hevc_err *err);

/* ---- RBSP extraction (7.3.1.1) --------------------------------------------------------------------------------- */
typedef struct {
	uint8_t *buf;                            /* rbsp_byte[]: the NAL unit after its 2-byte header, emulation
	                                            prevention bytes removed */
	size_t size, cap;
	uint32_t *epb;                           /* positions of the removed emulation_prevention_three_bytes in the NAL
	                                            unit (bytes from the start of the NAL unit header) */
	size_t n_epb, cap_epb;
	size_t nal_size;                         /* NumBytesInNalUnit */
} hevc_rbsp;

/* nal: the whole NAL unit (header included). Checks the byte sequences 7.4.2 forbids (0x000000, 0x000001, 0x000002,
   0x000003 followed by a byte > 3). The buffers grow as needed (HEVC_E_MEMORY). */
int hevc_rbsp_extract(hevc_rbsp *r, const uint8_t *nal, size_t size, hevc_err *err);
void hevc_rbsp_free(hevc_rbsp *r);
/* the NAL unit byte position (header included, emulation prevention bytes counted) of RBSP byte k */
size_t hevc_rbsp_to_nal(const hevc_rbsp *r, size_t k);
/* the RBSP byte that NAL unit byte position p (header included) maps to: p minus the emulation prevention bytes
   before it and minus the header (an emulation prevention byte itself maps to the RBSP byte after it) */
size_t hevc_nal_to_rbsp(const hevc_rbsp *r, size_t p);

#endif
