/* TEE HEVC building block - made by hevc/baustein/make_baustein.sh from hevc/common/hevc_rec.h; do not edit here: change the
   project's file and run the script again. */
/* TEE HEVC - the record stream: everything the pixel side needs of one picture, written by the entropy side.
 *
 * Format version 1. Byte oriented, every multi-byte field BIG-endian (the SPUs' byte order), so that the records of
 * the Mac model and of an SPU program can be compared byte for byte. The records of a picture are the records of its
 * slice segments in decoding order; without tiles that is CTB raster order, one CTU record per CTB of the picture.
 *
 * CTU record
 *   u8   0xC7                                   marker
 *   u8   slice                                  index into the picture's slice table (hevc_slice_ent)
 *   u16  ctb_addr_rs                            CTB address in raster scan
 *   u8   n_cu                                   CU records that follow (1 .. 64)
 *   u8   0                                      reserved
 *   3 x  { u8 type; u8 param; s8 offset[4]; }   SAO of Y, Cb, Cr (hevc_sao_ctb): type 0 off / 1 band / 2 edge,
 *                                               param = sao_band_position (band) or SaoEoClass (edge), offsets =
 *                                               SaoOffsetVal[1..4]; all zero when the slice has SAO off
 *   n_cu x CU record
 *   BS map                                      (CtbSizeY / 8) * (CtbSizeY / 4) * 2 values of 2 bits, 4 per byte, the
 *                                               first value in bits 7..6: first the vertical edges, for each edge
 *                                               column x = 0, 8, .. (within the CTB) its segments of 4 rows from the
 *                                               top; then the horizontal edges, for each edge row y = 0, 8, .. its
 *                                               segments of 4 columns from the left. BS of the luma edge (8.7.2.4),
 *                                               0 where the edge is not filtered (picture / slice / tile edge rules,
 *                                               slice_deblocking_filter_disabled_flag, outside the picture).
 *                                               CTB 64: 64 bytes, 32: 16 bytes, 16: 4 bytes.
 *
 * CU record (coding units in decoding order, i.e. z-order within the CTB)
 *   u8   b0   bits 7..6 pred: 0 MODE_INTRA, 1 MODE_INTER, 2 MODE_SKIP (inter, merge 2Nx2N, no residual)
 *             bits 5..3 part_mode (HEVC_PART_*), bit 2 cu_transquant_bypass_flag, bit 1 pcm_flag,
 *             bit 0 a transform tree follows (intra non-PCM: always 1; inter: rqt_root_cbf)
 *   u8   b1   bits 7..5 x0 / 8, bits 4..2 y0 / 8 (position in the CTB), bits 1..0 log2CbSize - 3
 *   u8   qp   QpY of the coding unit (8.6.1), 0 .. 51
 *   intra (not PCM): u8 IntraPredModeY x (part NxN ? 4 : 1) in z-order, then u8 IntraPredModeC (the final mode)
 *   PCM:   CbSize^2 luma bytes, then 2 x (CbSize / 2)^2 chroma bytes (Cb, then Cr), raster order, the sample values
 *          already shifted to 8 bits (pcm_sample << (BitDepth - PcmBitDepth))
 *   inter / skip, per prediction unit (1, 2 or 4 by part_mode, in partIdx order):
 *          u8 dir (1 L0, 2 L1, 3 bi), u8 (refIdxL0 << 4 | refIdxL1) (unused list: 0),
 *          s16 mvL0x, s16 mvL0y (when L0 used), s16 mvL1x, s16 mvL1y (when L1 used) - the final motion vectors
 *   when a transform tree follows: u16 n_tu, then n_tu TU records (transform tree leaves in decoding order)
 *
 * TU record
 *   u8   bits 7..4 x0 / 4, bits 3..0 y0 / 4 (luma position in the CTB)
 *   u8   bits 7..6 log2TrafoSize - 2, bit 5 cbf_luma, bit 4 cbf_cb, bit 3 cbf_cr,
 *        bit 2 transform_skip_flag luma, bit 1 ts Cb, bit 0 ts Cr
 *   then one coefficient block for each set cbf, in the order Y, Cb, Cr:
 *        u8 n_sb (coded 4x4 sub-blocks, 1 .. 64), then per coded sub-block
 *        u8 position (bits 5..3 yS, bits 2..0 xS: sub-block coordinates in the TB), u16 significance mask (bit i =
 *        the coefficient at raster position i = y * 4 + x of the sub-block is nonzero), and for each set bit, from
 *        bit 0 upwards, s16 TransCoeffLevel (sign data hiding resolved)
 *   4:2:0 and log2TrafoSize == 2: the chroma cbfs and blocks of an 8x8 split sit in the 4th TU (blkIdx 3) only; they
 *   describe the 4x4 chroma blocks at the parent's position (x0 - 4) / 2, (y0 - 4) / 2 in chroma samples, which the
 *   pixel side predicts (intra) and reconstructs right after the luma of that 4th TU. In the TUs blkIdx 0..2 the
 *   chroma bits are 0. For log2TrafoSize > 2 the chroma blocks are at x0 / 2, y0 / 2, size log2TrafoSize - 1.
 *
 * The record stream holds no padding; readers walk it with the helpers below. */
#ifndef HEVC_REC_H
#define HEVC_REC_H

#include <stddef.h>
#include <stdint.h>

#define HEVC_REC_VERSION   1
#define HEVC_REC_CTU       0xC7
#define HEVC_REC_CTU_HDR   24                /* bytes of a CTU record before its CU records */

enum { HEVC_PRED_INTRA = 0, HEVC_PRED_INTER = 1, HEVC_PRED_SKIP = 2 };
enum { HEVC_PART_2Nx2N = 0, HEVC_PART_2NxN = 1, HEVC_PART_Nx2N = 2, HEVC_PART_NxN = 3, HEVC_PART_2NxnU = 4,
       HEVC_PART_2NxnD = 5, HEVC_PART_nLx2N = 6, HEVC_PART_nRx2N = 7 };

/* bytes of the BS map of a CTB of size 1 << log2_ctb (4 .. 6) */
static inline __attribute__((unused)) size_t hevc_rec_bs_bytes(int log2_ctb)
{
	const size_t s = (size_t)1 << log2_ctb;

	return (s / 8) * (s / 4) * 2 / 4;
}

/* ---- writer ---------------------------------------------------------------------------------------------------- */
typedef struct {
	uint8_t *buf;
	size_t cap, pos;
	int overflow;                            /* set when a write went past cap (pos still counts the bytes) */
} hevc_recw;

static inline __attribute__((unused)) void hevc_recw_init(hevc_recw *w, uint8_t *buf, size_t cap)
{
	w->buf = buf;
	w->cap = cap;
	w->pos = 0;
	w->overflow = 0;
}

static inline __attribute__((unused)) void hevc_recw_u8(hevc_recw *w, unsigned v)
{
	if (w->pos < w->cap)
		w->buf[w->pos] = (uint8_t)v;
	else
		w->overflow = 1;
	w->pos++;
}

static inline __attribute__((unused)) void hevc_recw_u16(hevc_recw *w, unsigned v)
{
	hevc_recw_u8(w, (v >> 8) & 0xFF);
	hevc_recw_u8(w, v & 0xFF);
}

static inline __attribute__((unused)) void hevc_recw_s16(hevc_recw *w, int v)
{
	hevc_recw_u16(w, (unsigned)(uint16_t)(int16_t)v);
}

/* patch a byte written earlier (for counts known only later, e.g. n_cu, n_tu) */
static inline __attribute__((unused)) void hevc_recw_put8(hevc_recw *w, size_t at, unsigned v)
{
	if (at < w->cap)
		w->buf[at] = (uint8_t)v;
}

static inline __attribute__((unused)) void hevc_recw_put16(hevc_recw *w, size_t at, unsigned v)
{
	hevc_recw_put8(w, at, (v >> 8) & 0xFF);
	hevc_recw_put8(w, at + 1, v & 0xFF);
}

/* ---- reader ---------------------------------------------------------------------------------------------------- */
typedef struct {
	const uint8_t *buf;
	size_t size, pos;
	int underflow;                           /* set when a read went past size (the value read is 0) */
} hevc_recr;

static inline __attribute__((unused)) void hevc_recr_init(hevc_recr *r, const uint8_t *buf, size_t size)
{
	r->buf = buf;
	r->size = size;
	r->pos = 0;
	r->underflow = 0;
}

static inline __attribute__((unused)) unsigned hevc_recr_u8(hevc_recr *r)
{
	if (r->pos >= r->size) {
		r->underflow = 1;
		r->pos++;
		return 0;
	}
	return r->buf[r->pos++];
}

static inline __attribute__((unused)) unsigned hevc_recr_u16(hevc_recr *r)
{
	const unsigned hi = hevc_recr_u8(r);

	return hi << 8 | hevc_recr_u8(r);
}

static inline __attribute__((unused)) int hevc_recr_s16(hevc_recr *r)
{
	return (int16_t)(uint16_t)hevc_recr_u16(r);
}

#endif
