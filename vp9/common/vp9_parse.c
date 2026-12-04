/* TEE VP9 SPU Test: the parse stage - see vp9_dec.h. Headers, the boolean-coded tiles (partitions, modes, motion
   vectors with their candidate search, coefficients) into records, and the backward probability adaptation. The rules
   follow libvpx's decoder (vp9_decodeframe.c, vp9_decodemv.c, vp9_detokenize.c, vp9_pred_common.c, vp9_mvref_common.h,
   vp9_entropy*.c; BSD-3-Clause), whose output this decoder must match bit for bit.

   One source for the Mac, the PPU and the SPU. The SPU build (ps3/spu/source/main.c) defines VP9_SPU and the hooks
   below before including this file: the frame's bytes come from a DMA ring, records leave by DMA, the previous and this
   frame's vectors move per superblock. The mode info of earlier blocks lives in a small window (the superblock, 3 rows
   above, 3 columns to the left) and in 3 rows above the superblock row, not in a whole-frame grid. */
#include "vp9_dec.h"

#include <string.h>
#ifndef VP9_SPU
#include <stdio.h>
#include <stdlib.h>
#endif

/* VP9_PB(condition, p): the condition; p is the measured probability that it holds. tools/pb_profile.sh wraps the
   conditions of this file with it for the SPU build (common/vp9_parse_pb.c): the SPU has no branch prediction, a taken
   branch the compiler did not expect costs 18 cycles, and without these GCC only guesses */
#ifndef VP9_PB
#if defined(VP9_SPU) && defined(VP9_PB_BUILD)
#define VP9_PB(c, p) __builtin_expect_with_probability(!!(c), 1, (p))
#else
#define VP9_PB(c, p) (c)
#endif
#endif

#define MIN(a, b) ((a) < (b) ? (a) : (b))
#define MAX(a, b) ((a) > (b) ? (a) : (b))
#define NO_REF_FRAME (-1)
#define VP9_ALWAYS_INLINE inline __attribute__((always_inline))
#define IS_INTER(m)   ((m)->ref_frame[0] > INTRA_FRAME)
#define HAS_SECOND(m) ((m)->ref_frame[1] > INTRA_FRAME)

/* ---- platform hooks (the Mac's and the PPU's; the SPU build brings its own) --------------------------------- */
#ifndef VP9_SPU
#define VP9_SRC_BYTE(s, pos)                     ((s)->src[pos])        /* a byte of the frame */
#define VP9_OUT_ROOM(p, n)                       out_room(p, n)         /* room for n record bytes at p->ow */
#define VP9_TILE_BEGIN(p, tr, tc)                ((void)0)
#define VP9_SB_BEGIN(p, r, c, col0, col1, row1)  ((void)0)              /* a superblock starts / ends */
#define VP9_SB_END(p, r, c)                      ((void)0)
#define VP9_PREV_MV(p, r, c)                     (&(p)->prev_mvs[(r) * (p)->h.mi_cols + (c)])
#define VP9_CUR_MV(p, r, c)                      (&(p)->mvs[(r) * (p)->h.mi_cols + (c)])
#define VP9_SWAP_MVS(p)                          swap_mvs(p)
#define VP9_NOINLINE

static uint8_t out_scratch[8192] __attribute__((aligned(16)));

static void out_room(vp9_parser *p, size_t n)
{
	if (p->overflow || p->ow + n > p->oend) {
		p->overflow = 1;                    /* the rest is dropped; the tile reports VP9_E_RECORDS_FULL */
		p->ow = out_scratch;
	}
}

static void swap_mvs(vp9_parser *p)
{
	vp9_mvref *tmp = p->prev_mvs;

	p->prev_mvs = p->mvs;
	p->mvs = tmp;
}
#endif
/* room for n record bytes at w, the caller's copy of p->ow (kept in a register through a block's transform blocks):
   p->ow is w again afterwards, w p->ow. The SPU build brings one that touches p->ow only when the buffer switches */
#ifndef VP9_OUT_ROOM_AT
#define VP9_OUT_ROOM_AT(p, w, n) do { (p)->ow = (w); VP9_OUT_ROOM(p, n); (w) = (p)->ow; } while (0)
#endif

/* block size lookups (libvpx's vp9_common_data.c) */
static const uint8_t num_4x4_wide[BLOCK_SIZES] = { 1, 1, 2, 2, 2, 4, 4, 4, 8, 8, 8, 16, 16 };
static const uint8_t num_4x4_high[BLOCK_SIZES] = { 1, 2, 1, 2, 4, 2, 4, 8, 4, 8, 16, 8, 16 };
static const uint8_t size_group[BLOCK_SIZES] = { 0, 0, 0, 1, 1, 1, 2, 2, 2, 3, 3, 3, 3 };
static const uint8_t max_txsize[BLOCK_SIZES] = { 0, 0, 0, 1, 1, 1, 2, 2, 2, 3, 3, 3, 3 };
static const uint8_t tx_mode_to_biggest[TX_MODES] = { TX_4X4, TX_8X8, TX_16X16, TX_32X32, TX_32X32 };
/* 4:2:0 chroma block of a block (8x8 and up) */
static const uint8_t uv_bsize[BLOCK_SIZES] = { BLOCK_INVALID, BLOCK_INVALID, BLOCK_INVALID, BLOCK_4X4, BLOCK_4X8, BLOCK_8X4,
                                               BLOCK_8X8, BLOCK_8X16, BLOCK_16X8, BLOCK_16X16, BLOCK_16X32, BLOCK_32X16,
                                               BLOCK_32X32 };
static const uint8_t subsize_lookup[PARTITION_TYPES][BLOCK_SIZES] = {
	{ BLOCK_4X4, BLOCK_4X8, BLOCK_8X4, BLOCK_8X8, BLOCK_8X16, BLOCK_16X8, BLOCK_16X16, BLOCK_16X32, BLOCK_32X16, BLOCK_32X32,
	  BLOCK_32X64, BLOCK_64X32, BLOCK_64X64 },
	{ BLOCK_INVALID, BLOCK_INVALID, BLOCK_INVALID, BLOCK_8X4, BLOCK_INVALID, BLOCK_INVALID, BLOCK_16X8, BLOCK_INVALID,
	  BLOCK_INVALID, BLOCK_32X16, BLOCK_INVALID, BLOCK_INVALID, BLOCK_64X32 },
	{ BLOCK_INVALID, BLOCK_INVALID, BLOCK_INVALID, BLOCK_4X8, BLOCK_INVALID, BLOCK_INVALID, BLOCK_8X16, BLOCK_INVALID,
	  BLOCK_INVALID, BLOCK_16X32, BLOCK_INVALID, BLOCK_INVALID, BLOCK_32X64 },
	{ BLOCK_INVALID, BLOCK_INVALID, BLOCK_INVALID, BLOCK_4X4, BLOCK_INVALID, BLOCK_INVALID, BLOCK_8X8, BLOCK_INVALID,
	  BLOCK_INVALID, BLOCK_16X16, BLOCK_INVALID, BLOCK_INVALID, BLOCK_32X32 }
};
static const uint8_t partition_ctx_above[BLOCK_SIZES] = { 15, 15, 14, 14, 14, 12, 12, 12, 8, 8, 8, 0, 0 };
static const uint8_t partition_ctx_left[BLOCK_SIZES] = { 15, 14, 15, 14, 12, 14, 12, 8, 12, 8, 0, 8, 0 };
static const uint8_t intra_mode_to_tx_type[INTRA_MODES] = { DCT_DCT, ADST_DCT, DCT_ADST, DCT_DCT, ADST_ADST,
                                                            ADST_DCT, DCT_ADST, DCT_ADST, ADST_DCT, ADST_ADST };
static const int8_t segment_tree[TREE_SIZE(MAX_SEGMENTS)] = { 2, 4, 6, 8, 10, 12, 0, -1, -2, -3, -4, -5, -6, -7 };
static const int8_t idx_n_column_to_subblock[4][2] = { { 1, 2 }, { 1, 3 }, { 3, 2 }, { 3, 3 } };
static const uint8_t vp9_cat1_prob[] = { 159 }, vp9_cat2_prob[] = { 165, 145 }, vp9_cat3_prob[] = { 173, 148, 140 },
	vp9_cat4_prob[] = { 176, 155, 140, 135 }, vp9_cat5_prob[] = { 180, 157, 141, 134, 130 };

static const int16_t *const scans[TX_SIZES][TX_TYPES] = {
	{ vp9_default_scan_4x4, vp9_row_scan_4x4, vp9_col_scan_4x4, vp9_default_scan_4x4 },
	{ vp9_default_scan_8x8, vp9_row_scan_8x8, vp9_col_scan_8x8, vp9_default_scan_8x8 },
	{ vp9_default_scan_16x16, vp9_row_scan_16x16, vp9_col_scan_16x16, vp9_default_scan_16x16 },
	{ vp9_default_scan_32x32, vp9_default_scan_32x32, vp9_default_scan_32x32, vp9_default_scan_32x32 }
};
#ifdef VP9_MICRO                            /* only the micro benchmark's old kernel still reads these */
static const int16_t *const neighbors[TX_SIZES][TX_TYPES] = {
	{ vp9_default_scan_4x4_neighbors, vp9_row_scan_4x4_neighbors, vp9_col_scan_4x4_neighbors, vp9_default_scan_4x4_neighbors },
	{ vp9_default_scan_8x8_neighbors, vp9_row_scan_8x8_neighbors, vp9_col_scan_8x8_neighbors, vp9_default_scan_8x8_neighbors },
	{ vp9_default_scan_16x16_neighbors, vp9_row_scan_16x16_neighbors, vp9_col_scan_16x16_neighbors,
	  vp9_default_scan_16x16_neighbors },
	{ vp9_default_scan_32x32_neighbors, vp9_default_scan_32x32_neighbors, vp9_default_scan_32x32_neighbors,
	  vp9_default_scan_32x32_neighbors }
};
#endif
/* a scan position's neighbours, as the coefficient reader wants them (decode_coefs) */
#include "vp9_nbx.h"
static const uint32_t *const nbxs[TX_SIZES][TX_TYPES] = {
	{ nbx_default_4x4, nbx_row_4x4, nbx_col_4x4, nbx_default_4x4 },
	{ nbx_default_8x8, nbx_row_8x8, nbx_col_8x8, nbx_default_8x8 },
	{ nbx_default_16x16, nbx_row_16x16, nbx_col_16x16, nbx_default_16x16 },
	{ nbx_default_32x32, nbx_default_32x32, nbx_default_32x32, nbx_default_32x32 }
};

static int fail(vp9_parser *p, int code, int a, int b)
{
	p->error = code;
	p->error_a = a;
	p->error_b = b;
	return -1;
}

#ifndef VP9_SPU
void vp9_error_text(const vp9_parser *p, char *buf, int len)
{
	static const char *const text[VP9_E_COUNT] = {
		"no error", "no frame marker", "profile %d (only profile 0: 8 bit 4:2:0)", "no sync code", "sRGB in profile 0",
		"reference %d (slot %d) is empty", "a reference of another size (scaled prediction is not supported)",
		"no compressed header", "%d 8x8 columns (at most %d)", "headers longer than the frame",
		"frame context %d not initialized", "compressed header: marker bit set",
		"compressed header: %d bits read from %d bytes", "tile %d: its size does not fit (%d bytes left)",
		"tile %d: marker bit set", "tile %d: corrupt block at 8x8 row %d", "records full",
		"tile %d: %d coefficients beyond 16 bits", "tile %d: read %d bits past its end",
		"show_existing_frame of an empty slot %d", "segmentation (not in the SPU build yet)", "no memory"
	};

	if (p->error > 0 && p->error < VP9_E_COUNT)
		snprintf(buf, (size_t)len, text[p->error], p->error_a, p->error_b);
	else
		snprintf(buf, (size_t)len, "error %d", p->error);
}
#endif

/* ---- the boolean decoder ------------------------------------------------------------------------------------- */

#ifndef VP9_SPU
#define SRC_PARAM          , const uint8_t *src
#define SRC_PASS(b)        , (b)->src
#define SRC_AT(pos)        src[pos]
#define SRC_BE32(b, pos)   ((uint32_t)(b)->src[pos] << 24 | (uint32_t)(b)->src[(pos) + 1] << 16 | \
                            (uint32_t)(b)->src[(pos) + 2] << 8 | (uint32_t)(b)->src[(pos) + 3])
#endif

typedef struct {
	uint32_t value, pos;
	int32_t count;
} fill_state;

/* the refill near the data's end: byte by byte, then zeros (libvpx's LOTS_OF_BITS). By value, so the callers can keep
   the decoder's state in registers. */
static VP9_NOINLINE fill_state bool_fill_slow(uint32_t value, int32_t count, uint32_t pos, uint32_t end SRC_PARAM)
{
	fill_state s;
	int shift = 16 - count;                 /* BD_VALUE_SIZE - CHAR_BIT - (count + CHAR_BIT), 32-bit value */

	while (shift >= 0) {
		if (pos >= end) {
			count += VP9_LOTS_OF_BITS;      /* past the end: zeros */
			break;
		}
		value |= (uint32_t)SRC_AT(pos) << shift;
		pos++;
		shift -= 8;
		count += 8;
	}
	s.value = value;
	s.pos = pos;
	s.count = count;
	return s;
}

/* libvpx's vpx_reader_fill: with 4 or more bytes left, 3 bytes at once (4 at the start) from one word */
static VP9_ALWAYS_INLINE void bool_fill(vp9_bool *b)
{
	if (__builtin_expect(b->end - b->pos >= 4, 1)) {
		const int shift = 16 - b->count, bits = (shift & ~7) + 8;     /* count -8..-1: shift 17..24, bits 24 or 32 */

		b->value |= (SRC_BE32(b, b->pos) >> (32 - bits)) << (shift & 7);
		b->count += bits;
		b->pos += (uint32_t)bits >> 3;
	} else {
		const fill_state f = bool_fill_slow(b->value, b->count, b->pos, b->end SRC_PASS(b));

		b->value = f.value;
		b->pos = f.pos;
		b->count = f.count;
	}
}

/* the product of two values' low 16 bits: one instruction on the SPU (mpyu). GCC finds it by itself only where it
   still sees both factors as 16-bit values; a probability cut out of a word with shift and mask is not one, and the
   product became a full 32-bit multiply (five instructions) */
#ifdef VP9_SPU
static VP9_ALWAYS_INLINE uint32_t mul16(uint32_t a, uint32_t b)
{
	return spu_extract(spu_mulo((vec_ushort8)spu_promote(a, 0), (vec_ushort8)spu_promote(b, 0)), 0);
}
#else
#define mul16(a, b) ((uint32_t)(uint16_t)(a) * (uint32_t)(uint16_t)(b))
#endif

/* one decision without a branch: split = (range * prob + 256 - prob) >> 8 = 1 + ((range - 1) * prob >> 8), both
   factors below 256 (a 16-bit multiply on the SPU) */
static VP9_ALWAYS_INLINE __attribute__((unused)) int vp9_read(vp9_bool *b, int prob)   /* (entropie-5: the trees read with
                                                                                         vp9_read_e now; the micro benchmark's) */
{
	uint32_t split, bigsplit, bit, range, value;
	int shift;

	if (__builtin_expect(b->count < 0, 0))
		bool_fill(b);
	split = 1 + (((uint32_t)(uint16_t)(b->range - 1) * (uint32_t)(uint16_t)prob) >> 8);
	bigsplit = split << 24;
	bit = b->value >= bigsplit;
	range = bit ? b->range - split : split;
	value = bit ? b->value - bigsplit : b->value;
	shift = __builtin_clz(range) - 24;      /* libvpx's vpx_norm[range] (range is 1..255 here) */
	b->range = range << shift;
	b->value = value << shift;
	b->count -= shift;
	return (int)bit;
}

/* a decision that steers a branch, with the outcome to expect (0 or 1, a constant). vp9_read's selections become a
   branch of their own in the compiler, which then merges it with the caller's - and the caller's __builtin_expect is
   lost on the way (3.66: the likely path of the coefficient loop's decisions was the taken branch, 18 cycles each).
   Here the first branch carries the expectation, and the expected outcome is the first arm: SPU-GCC lays out an if's
   first arm as the fall-through whatever the expectation says (3.82: the frequent outcome of the coefficient loop's
   ONE and EOB decisions was the taken branch, 18 cycles each; with the arms in this order it falls through).
   _nf: without the refill check - the caller has made sure of count >= 0 (bool_need). */
static VP9_ALWAYS_INLINE int vp9_read_e_nf(vp9_bool *b, int prob, int expect)
{
	uint32_t split, bigsplit, range, value;
	int shift, bit;

	split = 1 + (mul16(b->range - 1, (uint32_t)prob) >> 8);
	bigsplit = split << 24;
	if (expect) {
		if (__builtin_expect(b->value >= bigsplit, 1)) {
			range = b->range - split;
			value = b->value - bigsplit;
			bit = 1;
		} else {
			range = split;
			value = b->value;
			bit = 0;
		}
	} else {
		if (__builtin_expect(b->value < bigsplit, 1)) {
			range = split;
			value = b->value;
			bit = 0;
		} else {
			range = b->range - split;
			value = b->value - bigsplit;
			bit = 1;
		}
	}
	shift = __builtin_clz(range) - 24;
	b->range = range << shift;
	b->value = value << shift;
	b->count -= shift;
	return bit;
}

/* at least n bits below value's top 8 (count >= n; n 0..8): a refill now. A decision moves by at most 7 bits, the sign
   (an equal-probability bit) by at most 1, so one bool_need(b, 8) covers a decision, a sign and one more decision.
   The refill takes the same bytes whenever it runs (whole bytes into the free low bits: 16 bits at count 1..7, 24
   at -7..0), and past the data's end it gives zeros either way: the decisions and bool_bits_used stay as they are. */
static VP9_ALWAYS_INLINE void bool_need(vp9_bool *b, int n)
{
	if (__builtin_expect(b->count < n, 0))
		bool_fill(b);
}

static VP9_ALWAYS_INLINE int vp9_read_e(vp9_bool *b, int prob, int expect)
{
	bool_need(b, 0);
	return vp9_read_e_nf(b, prob, expect);
}

/* the same decision with the range/value selection by mask (3.17's reader): better where the bit is data (tree indices,
   accumulated bits, stored flags) than where it steers a branch anyway (decode_coefs keeps vp9_read) */
static VP9_ALWAYS_INLINE int vp9_read_m(vp9_bool *b, int prob)
{
	uint32_t split, bigsplit, bit, mask, range, value;
	int shift;

	if (__builtin_expect(b->count < 0, 0))
		bool_fill(b);
	split = 1 + (((uint32_t)(uint16_t)(b->range - 1) * (uint32_t)(uint16_t)prob) >> 8);
	bigsplit = split << 24;
	bit = b->value >= bigsplit;
	mask = 0u - bit;
	range = split ^ ((split ^ (b->range - split)) & mask);
	value = b->value - (bigsplit & mask);
	shift = __builtin_clz(range) - 24;
	b->range = range << shift;
	b->value = value << shift;
	b->count -= shift;
	return (int)bit;
}

/* Equal-probability bits: normalized input range is 128..255. Its two halves
   are 64..128, so normalization is only zero or one bit (no general CLZ). */
static VP9_ALWAYS_INLINE __attribute__((unused)) int vp9_read_bit(vp9_bool *b)    /* (the micro benchmark's) */
{
	uint32_t split, bigsplit, bit, range, value, shift;

	if (__builtin_expect(b->count < 0, 0))
		bool_fill(b);
	split = (b->range + 1) >> 1;
	bigsplit = split << 24;
	bit = b->value >= bigsplit;
	range = bit ? b->range - split : split;
	value = bit ? b->value - bigsplit : b->value;
	shift = range < 128;
	b->range = range << shift;
	b->value = value << shift;
	b->count -= (int)shift;
	return (int)bit;
}

/* ---- the same readers with the refill as a call (_f) --------------------------------------------------------
   An inlined refill is about 70 instructions at every place a decision is read (the ring's checks, two calls for
   the data's end), and in 3.66 that was more than half of the SPU program. A decision needs one once in about 30
   times, so where decisions are rare (large coefficients, intra modes) or made once a frame (the headers), the
   refill is one shared function: about 20 instructions a place, some 30 cycles more when it runs. The readers the
   loops live on (vp9_read, vp9_read_e, vp9_read_bit, vp9_read_m) keep theirs inline. The motion vectors' readers
   (read_mv_component and its trees, all inside read_mv_fn) take the shared one since 2.2.3: their 31 inlined refills
   made read_mv_fn 17 KB, about 6 KB of it refills; a vector needs about one refill (it takes some 20 bits). */
static VP9_NOINLINE fill_state bool_fill_fn(uint32_t value, int32_t count, uint32_t pos, uint32_t end SRC_PARAM)
{
	vp9_bool b;
	fill_state s;

	b.value = value;
	b.range = 0;
	b.count = count;
	b.pos = pos;
	b.end = end;
#ifndef VP9_SPU
	b.src = src;
#endif
	bool_fill(&b);
	s.value = b.value;
	s.pos = b.pos;
	s.count = b.count;
	return s;
}

static VP9_ALWAYS_INLINE void bool_fill_far(vp9_bool *b)
{
	const fill_state f = bool_fill_fn(b->value, b->count, b->pos, b->end SRC_PASS(b));

	b->value = f.value;
	b->pos = f.pos;
	b->count = f.count;
}

static VP9_ALWAYS_INLINE int vp9_read_f(vp9_bool *b, int prob)
{
	uint32_t split, bigsplit, bit, range, value;
	int shift;

	if (__builtin_expect(b->count < 0, 0))
		bool_fill_far(b);
	split = 1 + (((uint32_t)(uint16_t)(b->range - 1) * (uint32_t)(uint16_t)prob) >> 8);
	bigsplit = split << 24;
	bit = b->value >= bigsplit;
	range = bit ? b->range - split : split;
	value = bit ? b->value - bigsplit : b->value;
	shift = __builtin_clz(range) - 24;
	b->range = range << shift;
	b->value = value << shift;
	b->count -= shift;
	return (int)bit;
}

/* vp9_read_e with the refill as a call (potenzial-2026-11-28 entropie-2): a decision that steers a branch, rare
   enough for the shared refill, whose more frequent outcome is known - the coefficient tokens above ONE, the motion
   vector trees, the intra modes' root. vp9_read_f's selections become a branch of their own, merged with the caller's,
   and GCC chose its fall-through regardless of VP9_PB: in those trees the more frequent outcome was mostly the taken
   branch, 18 cycles each */
static VP9_ALWAYS_INLINE int vp9_read_e_f(vp9_bool *b, int prob, int expect)
{
	if (__builtin_expect(b->count < 0, 0))
		bool_fill_far(b);
	return vp9_read_e_nf(b, prob, expect);
}

static VP9_ALWAYS_INLINE int vp9_read_m_f(vp9_bool *b, int prob)
{
	uint32_t split, bigsplit, bit, mask, range, value;
	int shift;

	if (__builtin_expect(b->count < 0, 0))
		bool_fill_far(b);
	split = 1 + (((uint32_t)(uint16_t)(b->range - 1) * (uint32_t)(uint16_t)prob) >> 8);
	bigsplit = split << 24;
	bit = b->value >= bigsplit;
	mask = 0u - bit;
	range = split ^ ((split ^ (b->range - split)) & mask);
	value = b->value - (bigsplit & mask);
	shift = __builtin_clz(range) - 24;
	b->range = range << shift;
	b->value = value << shift;
	b->count -= shift;
	return (int)bit;
}

static VP9_ALWAYS_INLINE int vp9_read_bit_f(vp9_bool *b)
{
	uint32_t split, bigsplit, bit, range, value, shift;

	if (__builtin_expect(b->count < 0, 0))
		bool_fill_far(b);
	split = (b->range + 1) >> 1;
	bigsplit = split << 24;
	bit = b->value >= bigsplit;
	range = bit ? b->range - split : split;
	value = bit ? b->value - bigsplit : b->value;
	shift = range < 128;
	b->range = range << shift;
	b->value = value << shift;
	b->count -= (int)shift;
	return (int)bit;
}

static VP9_ALWAYS_INLINE int vp9_read_literal_f(vp9_bool *b, int bits)
{
	int v = 0;

	while (bits-- > 0)
		v = v << 1 | vp9_read_bit_f(b);
	return v;
}

/* an equal-probability bit that is data (a coefficient's sign): the selections by mask, as vp9_read_m's. vp9_read_bit's
   two conditional subtractions become a branch around them on the SPU, taken half the time. Without a refill check:
   decode_coefs' bool_need in front of the ONE decision covers it (count >= 1 here, the sign moves by at most 1 bit) */
static VP9_ALWAYS_INLINE int vp9_read_bit_m_nf(vp9_bool *b)
{
	uint32_t split, bigsplit, bit, mask, range, value, shift;

	split = (b->range + 1) >> 1;
	bigsplit = split << 24;
	bit = b->value >= bigsplit;
	mask = 0u - bit;
	range = split ^ ((split ^ (b->range - split)) & mask);
	value = b->value - (bigsplit & mask);
	shift = range < 128;
	b->range = range << shift;
	b->value = value << shift;
	b->count -= (int)shift;
	return (int)bit;
}

static VP9_ALWAYS_INLINE int vp9_read_tree(vp9_bool *b, const int8_t *tree, const uint8_t *probs)
{
	int i = 0;

	while ((i = tree[i + vp9_read_m(b, probs[i >> 1])]) > 0)
		;
	return -i;
}

/* -- the small trees, written out (3.52). vp9_read_tree needs two byte loads between one decision and the next - the
   tree's node, then that node's probability - and both wait for the bit: about as long again as the decision itself
   on the SPU. Here the probabilities a symbol usually needs are loaded before its first decision and the tree is the
   code's shape. Every function follows the table of vp9_tables.c named beside it (index i's children are tree[i]
   for a 0 and tree[i + 1] for a 1, with probability probs[i >> 1]). -- */

static VP9_ALWAYS_INLINE int read_inter_mode_sym(vp9_bool *b, const uint8_t *p)      /* vp9_inter_mode_tree */
{
	const int p0 = p[0], p1 = p[1], p2 = p[2];

	if (!vp9_read_e(b, p0, 1))            /* (entropie-5: the outcome to expect as the fall-through, as measured) */
		return INTER_OFFSET(ZEROMV);
	if (!vp9_read_e(b, p1, 1))
		return INTER_OFFSET(NEARESTMV);
	return vp9_read_m(b, p2) ? INTER_OFFSET(NEWMV) : INTER_OFFSET(NEARMV);
}

static VP9_ALWAYS_INLINE int read_partition_sym(vp9_bool *b, const uint8_t *p)       /* vp9_partition_tree */
{
	const int p0 = p[0], p1 = p[1], p2 = p[2];

	if (!vp9_read_e(b, p0, 0))            /* (entropie-5: the outcome to expect as the fall-through, as measured) */
		return PARTITION_NONE;
	if (!vp9_read_e(b, p1, 1))
		return PARTITION_HORZ;
	return vp9_read_m(b, p2) ? PARTITION_SPLIT : PARTITION_VERT;
}

static VP9_ALWAYS_INLINE int read_interp_sym(vp9_bool *b, const uint8_t *p)          /* vp9_switchable_interp_tree */
{
	const int p0 = p[0], p1 = p[1];

	if (!vp9_read_e(b, p0, 0))            /* (entropie-5: the outcome to expect as the fall-through, as measured) */
		return EIGHTTAP;
	return vp9_read_m(b, p1) ? EIGHTTAP_SHARP : EIGHTTAP_SMOOTH;
}

/* The motion vector trees' decisions with the outcome to expect (vp9_read_e_f, entropie-2) where the clips agree
   (yt_elden, yt_forest4k, yt_fw4k and the profile of tools/pb_profile.sh): vp9_read_f's layout had made the more
   frequent outcome of most of them the taken branch, 18 cycles each */
static VP9_ALWAYS_INLINE int read_mv_joint_sym(vp9_bool *b, const uint8_t *p)        /* vp9_mv_joint_tree */
{
	const int p0 = p[0], p1 = p[1], p2 = p[2];

	if (!vp9_read_e_f(b, p0, 1))          /* (MV_JOINT_ZERO: 0.4 % of the vectors) */
		return MV_JOINT_ZERO;
	if (!vp9_read_e_f(b, p1, 1))
		return MV_JOINT_HNZVZ;
	return vp9_read_m_f(b, p2) ? MV_JOINT_HNZVNZ : MV_JOINT_HZVNZ;
}

static VP9_ALWAYS_INLINE int read_mv_fp_sym(vp9_bool *b, const uint8_t *p)           /* vp9_mv_fp_tree */
{
	const int p0 = p[0], p1 = p[1], p2 = p[2];

	if (!vp9_read_e_f(b, p0, 1))
		return 0;
	if (!vp9_read_e_f(b, p1, 1))
		return 1;
	return 2 + vp9_read_m_f(b, p2);
}

static VP9_ALWAYS_INLINE int read_mv_class_sym(vp9_bool *b, const uint8_t *p)        /* vp9_mv_class_tree */
{
	const int p0 = p[0], p1 = p[1], p2 = p[2], p3 = p[3], p4 = p[4];

	if (!vp9_read_e_f(b, p0, 0))          /* class 0 the fall-through (entropie-2: yt_elden 84 %, yt_forest4k 79 %, yt_fw4k 50 %) */
		return MV_CLASS_0;
	if (!vp9_read_f(b, p1))                /* (class 1 or more: the clips disagree) */
		return MV_CLASS_1;
	if (!vp9_read_e_f(b, p2, 0))
		return vp9_read_m_f(b, p3) ? MV_CLASS_3 : MV_CLASS_2;
	if (!vp9_read_f(b, p4))
		return vp9_read_m_f(b, p[5]) ? MV_CLASS_5 : MV_CLASS_4;
	if (!vp9_read_f(b, p[6]))
		return MV_CLASS_6;
	if (!vp9_read_f(b, p[7]))
		return vp9_read_m_f(b, p[8]) ? MV_CLASS_8 : MV_CLASS_7;
	return vp9_read_m_f(b, p[9]) ? MV_CLASS_10 : MV_CLASS_9;
}

/* root: 0 when the caller has read the root decision (DC_PRED or not) already, see read_intra_mode_sym_dc */
static VP9_ALWAYS_INLINE int read_intra_mode_tree(vp9_bool *b, const uint8_t *p, int root)     /* vp9_intra_mode_tree */
{
	const int p1 = p[1], p2 = p[2], p3 = p[3];

	if (root && !vp9_read_f(b, p[0]))
		return DC_PRED;
	if (!vp9_read_f(b, p1))
		return TM_PRED;
	if (!vp9_read_f(b, p2))
		return V_PRED;
	if (!vp9_read_f(b, p3)) {
		if (!vp9_read_f(b, p[4]))
			return H_PRED;
		return vp9_read_m_f(b, p[5]) ? D117_PRED : D135_PRED;
	}
	if (!vp9_read_f(b, p[6]))
		return D45_PRED;
	if (!vp9_read_f(b, p[7]))
		return D63_PRED;
	return vp9_read_m_f(b, p[8]) ? D207_PRED : D153_PRED;
}

/* The intra modes are read in more than a dozen places: one copy of their tree, called with the decoder's state by
   value and returning it by value (in registers on the SPU; a pointer would force the callers' state into memory).
   Written out in every place it made the SPU program 60 KB larger than its local store has room for. */
typedef struct {
	vp9_bool b;
	int sym;
} sym_result;

static VP9_NOINLINE sym_result read_intra_mode_fn(vp9_bool b, const uint8_t *p, int root)
{
	sym_result s;

	s.sym = read_intra_mode_tree(&b, p, root);
	s.b = b;
	return s;
}

static VP9_ALWAYS_INLINE int read_intra_mode_sym(vp9_bool *b, const uint8_t *p)
{
	const sym_result s = read_intra_mode_fn(*b, p, 1);

	*b = s.b;
	return s.sym;
}

/* the same, the root decision at the call site (entropie-2), for the two frequent places (an intra block's y and uv
   mode in inter frames): DC_PRED, the most frequent mode (yt_fw4k 93 %, yt_forest4k 68 %, yt_elden 64 % of the intra
   modes), needs no call then, and it is the decision's fall-through - read_intra_mode_fn's vp9_read_f had made it the
   taken branch. Not in every place: the local store (about 400 bytes a place) */
static VP9_ALWAYS_INLINE int read_intra_mode_sym_dc(vp9_bool *b, const uint8_t *p)
{
	if (!vp9_read_e_f(b, p[0], 0))
		return DC_PRED;
	{
		const sym_result s = read_intra_mode_fn(*b, p, 0);

		*b = s.b;
		return s.sym;
	}
}

/* the data at [start, start + size) of the frame; returns the marker bit (0: fine) */
static int bool_init(vp9_bool *b, uint32_t start, uint32_t size)
{
	b->start = b->pos = start;
	b->end = start + size;
	b->value = 0;
	b->count = -8;
	b->range = 255;
	bool_fill(b);
	return vp9_read_bit_f(b) != 0;
}

static long bool_bits_used(const vp9_bool *b)
{
	const int32_t count = b->count >= 0x20000000 ? b->count - VP9_LOTS_OF_BITS : b->count;

	return (long)(b->pos - b->start) * 8 - (count + 8);
}

/* ---- the uncompressed header's plain bits ----------------------------------------------------------------- */

typedef struct {
	uint32_t bit, end;
#ifndef VP9_SPU
	const uint8_t *src;
#endif
} rbits;

static int rb_bit(rbits *r)
{
	const uint32_t p = r->bit >> 3;
	int v = 0;

	if (p < r->end)
		v = (VP9_SRC_BYTE(r, p) >> (7 - (r->bit & 7))) & 1;
	r->bit++;
	return v;
}

static int rb_literal(rbits *r, int bits)
{
	int v = 0;

	while (bits-- > 0)
		v = v << 1 | rb_bit(r);
	return v;
}

static int rb_signed(rbits *r, int bits)
{
	const int v = rb_literal(r, bits);

	return rb_bit(r) ? -v : v;
}

#ifndef VP9_SPU
/* ---- superframes ------------------------------------------------------------------------------------------ */

int vp9_superframe(const uint8_t *data, size_t size, const uint8_t **frames, size_t *sizes, int max)
{
	uint8_t marker;

	if (size > 0) {
		marker = data[size - 1];
		if ((marker & 0xe0) == 0xc0) {
			const int n = (marker & 7) + 1, mag = ((marker >> 3) & 3) + 1;
			const size_t index_sz = 2 + (size_t)mag * (size_t)n;

			if (size >= index_sz && data[size - index_sz] == marker && n <= max) {
				const uint8_t *x = data + size - index_sz + 1;
				size_t off = 0;
				int i, j;

				for (i = 0; i < n; i++) {
					size_t this_sz = 0;

					for (j = 0; j < mag; j++)
						this_sz |= (size_t)*x++ << (j * 8);
					frames[i] = data + off;
					sizes[i] = this_sz;
					off += this_sz;
				}
				return n;
			}
		}
	}
	frames[0] = data;
	sizes[0] = size;
	return 1;
}
#endif

/* ---- probabilities: defaults, deltas ---------------------------------------------------------------------- */

static void default_probs(vp9_fc *fc)
{
	memcpy(fc->y_mode_prob, vp9_default_if_y_probs, sizeof(fc->y_mode_prob));
	memcpy(fc->uv_mode_prob, vp9_default_if_uv_probs, sizeof(fc->uv_mode_prob));
	memcpy(fc->partition_prob, vp9_default_partition_probs, sizeof(fc->partition_prob));
	memcpy(fc->coef_probs[TX_4X4], vp9_default_coef_probs_4x4, sizeof(fc->coef_probs[0]));
	memcpy(fc->coef_probs[TX_8X8], vp9_default_coef_probs_8x8, sizeof(fc->coef_probs[0]));
	memcpy(fc->coef_probs[TX_16X16], vp9_default_coef_probs_16x16, sizeof(fc->coef_probs[0]));
	memcpy(fc->coef_probs[TX_32X32], vp9_default_coef_probs_32x32, sizeof(fc->coef_probs[0]));
	memcpy(fc->switchable_interp_prob, vp9_default_switchable_interp_prob, sizeof(fc->switchable_interp_prob));
	memcpy(fc->inter_mode_probs, vp9_default_inter_mode_probs, sizeof(fc->inter_mode_probs));
	memcpy(fc->intra_inter_prob, vp9_default_intra_inter_p, sizeof(fc->intra_inter_prob));
	memcpy(fc->comp_inter_prob, vp9_default_comp_inter_p, sizeof(fc->comp_inter_prob));
	memcpy(fc->single_ref_prob, vp9_default_single_ref_p, sizeof(fc->single_ref_prob));
	memcpy(fc->comp_ref_prob, vp9_default_comp_ref_p, sizeof(fc->comp_ref_prob));
	fc->tx_probs = vp9_default_tx_probs;
	memcpy(fc->skip_probs, vp9_default_skip_probs, sizeof(fc->skip_probs));
	fc->nmvc = vp9_default_nmv_context;
	fc->initialized = 1;
}

static int inv_recenter_nonneg(int v, int m)
{
	if (v > 2 * m)
		return v;
	return (v & 1) ? m - ((v + 1) >> 1) : m + (v >> 1);
}

static int inv_remap_prob(int v, int m)
{
	v = vp9_inv_map_table[v];
	m--;
	if ((m << 1) <= MAX_PROB)
		return 1 + inv_recenter_nonneg(v, m);
	return MAX_PROB - inv_recenter_nonneg(v, MAX_PROB - 1 - m);
}

static int decode_term_subexp(vp9_bool *r)
{
	if (!vp9_read_bit_f(r))
		return vp9_read_literal_f(r, 4);
	if (!vp9_read_bit_f(r))
		return vp9_read_literal_f(r, 4) + 16;
	if (!vp9_read_bit_f(r))
		return vp9_read_literal_f(r, 5) + 32;
	{
		const int v = vp9_read_literal_f(r, 7);         /* decode_uniform: l = 8, m = 65 */

		return 64 + (v < 65 ? v : (v << 1) - 65 + vp9_read_bit_f(r));
	}
}

static void diff_update(vp9_bool *r, uint8_t *p)
{
	if (vp9_read_f(r, DIFF_UPDATE_PROB))
		*p = (uint8_t)inv_remap_prob(decode_term_subexp(r), *p);
}

static void update_mv_probs(uint8_t *p, int n, vp9_bool *r)
{
	int i;

	for (i = 0; i < n; i++)
		if (vp9_read_f(r, 252))
			p[i] = (uint8_t)(vp9_read_literal_f(r, 7) << 1 | 1);
}

/* ---- headers ---------------------------------------------------------------------------------------------------- */

static void setup_past_independence(vp9_parser *p)
{
	vp9_header *h = &p->h;
	int i;

	memset(p->seg_feature_enabled, 0, sizeof(p->seg_feature_enabled));
	memset(p->seg_feature_data, 0, sizeof(p->seg_feature_data));
	p->seg_abs_delta = 0;
#ifndef VP9_SPU
	if (p->last_seg_map)
		memset(p->last_seg_map, 0, (size_t)p->mi_alloc);
	if (p->seg_map)
		memset(p->seg_map, 0, (size_t)p->mi_alloc);
#endif
	p->lf_ref_deltas[INTRA_FRAME] = 1;
	p->lf_ref_deltas[LAST_FRAME] = 0;
	p->lf_ref_deltas[GOLDEN_FRAME] = -1;
	p->lf_ref_deltas[ALTREF_FRAME] = -1;
	p->lf_mode_deltas[0] = p->lf_mode_deltas[1] = 0;
	default_probs(&p->fc);
	if (h->frame_type == KEY_FRAME || h->error_resilient_mode || h->reset_frame_context == 3) {
		for (i = 0; i < 4; i++)
			p->frame_contexts[i] = p->fc;
	} else if (h->reset_frame_context == 2) {
		p->frame_contexts[h->frame_context_idx] = p->fc;
	}
	/* and the frame works with context 0, whatever the header said (libvpx's vp9_setup_past_independence; the VP9
	   spec's uncompressed_header: frame_context_idx = 0 after setup_past_independence). The index read is used
	   above only (reset_frame_context 2). Up to 3.79 a key or intra-only frame with an index other than 0 saved its
	   adapted context into that slot instead of slot 0, and an intra-only frame also started from that slot - none
	   of the target clips has such a frame (3.80). */
	h->frame_context_idx = 0;
}

static int alloc_frame(vp9_parser *p)
{
	/* (the width is checked with the tile layout: a frame wider than the above contexts needs narrow tile columns) */
#ifndef VP9_SPU
	{
		const vp9_header *h = &p->h;
		const int need = h->mi_rows * h->mi_cols;

		if (need <= p->mi_alloc && p->mvs)
			return 0;
		vp9_parser_free(p);
		p->mi_alloc = need;
		p->mvs = calloc((size_t)need, sizeof(vp9_mvref));
		p->prev_mvs = calloc((size_t)need, sizeof(vp9_mvref));
		p->seg_map = calloc((size_t)need, 1);
		p->last_seg_map = calloc((size_t)need, 1);
		if (!p->mvs || !p->prev_mvs || !p->seg_map || !p->last_seg_map)
			return fail(p, VP9_E_NO_MEMORY, 0, 0);
	}
#endif
	return 0;
}


static void frame_size(vp9_header *h, int w, int hgt)
{
	h->width = w;
	h->height = hgt;
	h->mi_cols = (w + 7) >> 3;
	h->mi_rows = (hgt + 7) >> 3;
	h->sb64_cols = (h->mi_cols + 7) >> 3;
	h->sb64_rows = (h->mi_rows + 7) >> 3;
}

static int seg_qindex(const vp9_parser *p, int seg)
{
	if (p->h.seg_enabled && p->seg_feature_enabled[seg][SEG_LVL_ALT_Q]) {
		const int d = p->seg_feature_data[seg][SEG_LVL_ALT_Q];
		const int q = p->seg_abs_delta ? d : p->h.base_qindex + d;

		return q < 0 ? 0 : q > 255 ? 255 : q;
	}
	return p->h.base_qindex;
}

static int qlookup(const int16_t *t, int q)
{
	return t[q < 0 ? 0 : q > 255 ? 255 : q];
}

/* returns the uncompressed header's size in bytes, 0 for show_existing_frame, -1 on an error */
static int read_uncompressed_header(vp9_parser *p, uint32_t size)
{
	vp9_header *h = &p->h;
	rbits r;
	int i, min_log2, max_log2, sb_cols;

	r.bit = 0;
	r.end = size;
#ifndef VP9_SPU
	r.src = p->src;
#endif
	p->last_frame_type = h->frame_type;
	p->last_intra_only = h->intra_only;
	if (rb_literal(&r, 2) != 2) {
		return fail(p, VP9_E_MARKER, 0, 0);
	}
	h->profile = rb_bit(&r);
	h->profile |= rb_bit(&r) << 1;
	if (h->profile > 2)
		h->profile += rb_bit(&r);
	if (h->profile != 0) {
		return fail(p, VP9_E_PROFILE, h->profile, 0);
	}
	h->show_existing_frame = rb_bit(&r);
	if (h->show_existing_frame) {
		h->existing_idx = rb_literal(&r, 3);
		h->refresh_frame_flags = 0;
		h->lf_level = 0;
		h->show_frame = 1;
		return 0;
	}
	h->frame_type = rb_bit(&r);
	h->show_frame = rb_bit(&r);
	h->error_resilient_mode = rb_bit(&r);
	h->intra_only = 0;
	h->reset_frame_context = 0;
	if (h->frame_type == KEY_FRAME) {
		if (rb_literal(&r, 8) != 0x49 || rb_literal(&r, 8) != 0x83 || rb_literal(&r, 8) != 0x42) {
			return fail(p, VP9_E_SYNC, 0, 0);
		}
		if (rb_literal(&r, 3) == 7) {        /* color space sRGB: only in profiles 1 and 3 */
			return fail(p, VP9_E_SRGB, 0, 0);
		}
		rb_bit(&r);                         /* color range */
		h->refresh_frame_flags = 0xff;
		frame_size(h, rb_literal(&r, 16) + 1, rb_literal(&r, 16) + 1);
		if (rb_bit(&r)) {                   /* render size: not needed for decoding */
			rb_literal(&r, 16);
			rb_literal(&r, 16);
		}
	} else {
		h->intra_only = h->show_frame ? 0 : rb_bit(&r);
		h->reset_frame_context = h->error_resilient_mode ? 0 : rb_literal(&r, 2);
		if (h->intra_only) {
			if (rb_literal(&r, 8) != 0x49 || rb_literal(&r, 8) != 0x83 || rb_literal(&r, 8) != 0x42) {
				return fail(p, VP9_E_SYNC, 1, 0);
			}
			h->refresh_frame_flags = rb_literal(&r, 8);
			frame_size(h, rb_literal(&r, 16) + 1, rb_literal(&r, 16) + 1);
			if (rb_bit(&r)) {
				rb_literal(&r, 16);
				rb_literal(&r, 16);
			}
		} else {
			int found = 0, w = 0, hh = 0;

			h->refresh_frame_flags = rb_literal(&r, 8);
			for (i = 0; i < 3; i++) {
				h->ref_frame_idx[i] = rb_literal(&r, 3);
				h->ref_frame_sign_bias[LAST_FRAME + i] = rb_bit(&r);
				if (!p->ref_valid[h->ref_frame_idx[i]]) {
					return fail(p, VP9_E_REF_EMPTY, i, h->ref_frame_idx[i]);
				}
			}
			for (i = 0; i < 3; i++)
				if (rb_bit(&r)) {
					w = p->ref_width[h->ref_frame_idx[i]];
					hh = p->ref_height[h->ref_frame_idx[i]];
					found = 1;
					break;
				}
			if (!found) {
				w = rb_literal(&r, 16) + 1;
				hh = rb_literal(&r, 16) + 1;
			}
			frame_size(h, w, hh);
			for (i = 0; i < 3; i++)
				if (p->ref_width[h->ref_frame_idx[i]] != w || p->ref_height[h->ref_frame_idx[i]] != hh) {
					return fail(p, VP9_E_REF_SIZE, i, 0);
				}
			if (rb_bit(&r)) {
				rb_literal(&r, 16);
				rb_literal(&r, 16);
			}
			h->allow_high_precision_mv = rb_bit(&r);
			if (rb_bit(&r)) {
				h->interp_filter = SWITCHABLE;
			} else {
				static const int literal_to_filter[4] = { EIGHTTAP_SMOOTH, EIGHTTAP, EIGHTTAP_SHARP, BILINEAR };

				h->interp_filter = literal_to_filter[rb_literal(&r, 2)];
			}
		}
	}
	if (!h->error_resilient_mode) {
		h->refresh_frame_context = rb_bit(&r);
		h->frame_parallel_decoding_mode = rb_bit(&r);
	} else {
		h->refresh_frame_context = 0;
		h->frame_parallel_decoding_mode = 1;
	}
	h->frame_context_idx = rb_literal(&r, 2);
	if (alloc_frame(p) != 0)
		return -1;
	if (h->frame_type == KEY_FRAME || h->intra_only || h->error_resilient_mode)
		setup_past_independence(p);
	/* loop filter */
	h->lf_level = rb_literal(&r, 6);
	h->lf_sharpness = rb_literal(&r, 3);
	h->lf_delta_enabled = rb_bit(&r);
	if (h->lf_delta_enabled && rb_bit(&r)) {
		for (i = 0; i < MAX_REF_FRAMES; i++)
			if (rb_bit(&r))
				p->lf_ref_deltas[i] = rb_signed(&r, 6);
		for (i = 0; i < 2; i++)
			if (rb_bit(&r))
				p->lf_mode_deltas[i] = rb_signed(&r, 6);
	}
	memcpy(h->lf_ref_deltas, p->lf_ref_deltas, sizeof(h->lf_ref_deltas));
	memcpy(h->lf_mode_deltas, p->lf_mode_deltas, sizeof(h->lf_mode_deltas));
	/* quantizer */
	h->base_qindex = rb_literal(&r, 8);
	h->y_dc_delta_q = rb_bit(&r) ? rb_signed(&r, 4) : 0;
	h->uv_dc_delta_q = rb_bit(&r) ? rb_signed(&r, 4) : 0;
	h->uv_ac_delta_q = rb_bit(&r) ? rb_signed(&r, 4) : 0;
	h->lossless = h->base_qindex == 0 && h->y_dc_delta_q == 0 && h->uv_dc_delta_q == 0 && h->uv_ac_delta_q == 0;
	/* segmentation */
	h->seg_update_map = h->seg_update_data = 0;
	h->seg_enabled = rb_bit(&r);
#ifdef VP9_SPU
	if (h->seg_enabled)
		return fail(p, VP9_E_SEGMENTATION, 0, 0);
#endif
	if (h->seg_enabled) {
		h->seg_update_map = rb_bit(&r);
		if (h->seg_update_map) {
			for (i = 0; i < SEG_TREE_PROBS; i++)
				p->seg_tree_probs[i] = (uint8_t)(rb_bit(&r) ? rb_literal(&r, 8) : MAX_PROB);
			h->seg_temporal_update = rb_bit(&r);
			for (i = 0; i < PREDICTION_PROBS; i++)
				p->seg_pred_probs[i] = (uint8_t)(h->seg_temporal_update && rb_bit(&r) ? rb_literal(&r, 8) : MAX_PROB);
		}
		h->seg_update_data = rb_bit(&r);
		if (h->seg_update_data) {
			static const int max_data[SEG_LVL_MAX] = { 255, 63, 3, 0 }, bits[SEG_LVL_MAX] = { 8, 6, 2, 0 },
			                 is_signed[SEG_LVL_MAX] = { 1, 1, 0, 0 };
			int j;

			p->seg_abs_delta = rb_bit(&r);
			memset(p->seg_feature_enabled, 0, sizeof(p->seg_feature_enabled));
			memset(p->seg_feature_data, 0, sizeof(p->seg_feature_data));
			for (i = 0; i < MAX_SEGMENTS; i++)
				for (j = 0; j < SEG_LVL_MAX; j++) {
					int d = 0;

					if (rb_bit(&r)) {
						p->seg_feature_enabled[i][j] = 1;
						d = rb_literal(&r, bits[j]);
						if (d > max_data[j])
							d = max_data[j];
						if (is_signed[j] && rb_bit(&r))
							d = -d;
					}
					p->seg_feature_data[i][j] = d;
				}
		}
	}
	memcpy(h->seg_tree_probs, p->seg_tree_probs, sizeof(h->seg_tree_probs));
	memcpy(h->seg_pred_probs, p->seg_pred_probs, sizeof(h->seg_pred_probs));
	memcpy(h->seg_feature_enabled, p->seg_feature_enabled, sizeof(h->seg_feature_enabled));
	memcpy(h->seg_feature_data, p->seg_feature_data, sizeof(h->seg_feature_data));
	h->seg_abs_delta = p->seg_abs_delta;
	for (i = 0; i < (h->seg_enabled ? MAX_SEGMENTS : 1); i++) {
		const int q = seg_qindex(p, i);

		h->y_dequant[i][0] = (int16_t)qlookup(vp9_dc_qlookup, q + h->y_dc_delta_q);
		h->y_dequant[i][1] = (int16_t)qlookup(vp9_ac_qlookup, q);
		h->uv_dequant[i][0] = (int16_t)qlookup(vp9_dc_qlookup, q + h->uv_dc_delta_q);
		h->uv_dequant[i][1] = (int16_t)qlookup(vp9_ac_qlookup, q + h->uv_ac_delta_q);
	}
	/* tiles */
	sb_cols = h->sb64_cols;
	for (min_log2 = 0; (64 << min_log2) < sb_cols; min_log2++)
		;
	for (max_log2 = 1; (sb_cols >> max_log2) >= 4; max_log2++)
		;
	max_log2--;
	h->log2_tile_cols = min_log2;
	for (i = max_log2 - min_log2; i > 0 && rb_bit(&r); i--)
		h->log2_tile_cols++;
	h->log2_tile_rows = rb_bit(&r);
	if (h->log2_tile_rows)
		h->log2_tile_rows += rb_bit(&r);
	/* wider than the above contexts: they hold a tile column at a time (see vp9_parser.ccol). The widest tile column
	   is at most 8 columns wider than the first */
	p->wide = h->mi_cols > VP9_MAX_MI_COLS;
	if (p->wide && (h->log2_tile_rows != 0 || ((sb_cols + (1 << h->log2_tile_cols) - 1) >> h->log2_tile_cols) * 8 > VP9_MAX_MI_COLS))
		return fail(p, VP9_E_TOO_WIDE, h->mi_cols, VP9_MAX_MI_COLS);
	h->compressed_bytes = rb_literal(&r, 16);
	if (!h->compressed_bytes) {
		return fail(p, VP9_E_NO_COMPRESSED, 0, 0);
	}
	h->header_bytes = (int)((r.bit + 7) >> 3);
	return h->header_bytes;
}

static int read_compressed_header(vp9_parser *p, uint32_t start, uint32_t size)
{
	vp9_header *h = &p->h;
	vp9_fc *fc = &p->fc;
	vp9_bool r;
	int i, j, k, l, m, t;

#ifndef VP9_SPU
	r.src = p->src;
#endif
	if (bool_init(&r, start, size))
		return fail(p, VP9_E_CH_MARKER, 0, 0);
	if (h->lossless) {
		h->tx_mode = ONLY_4X4;
	} else {
		h->tx_mode = vp9_read_literal_f(&r, 2);
		if (h->tx_mode == ALLOW_32X32)
			h->tx_mode += vp9_read_bit_f(&r);
	}
	if (h->tx_mode == TX_MODE_SELECT) {
		for (i = 0; i < TX_SIZE_CONTEXTS; i++)
			diff_update(&r, &fc->tx_probs.p8x8[i][0]);
		for (i = 0; i < TX_SIZE_CONTEXTS; i++)
			for (j = 0; j < TX_SIZES - 2; j++)
				diff_update(&r, &fc->tx_probs.p16x16[i][j]);
		for (i = 0; i < TX_SIZE_CONTEXTS; i++)
			for (j = 0; j < TX_SIZES - 1; j++)
				diff_update(&r, &fc->tx_probs.p32x32[i][j]);
	}
	for (t = TX_4X4; t <= tx_mode_to_biggest[h->tx_mode]; t++)
		if (vp9_read_bit_f(&r))
			for (i = 0; i < PLANE_TYPES; i++)
				for (j = 0; j < REF_TYPES; j++)
					for (k = 0; k < COEF_BANDS; k++)
						for (l = 0; l < (k == 0 ? 3 : COEFF_CONTEXTS); l++)
							for (m = 0; m < UNCONSTRAINED_NODES; m++)
								diff_update(&r, &fc->coef_probs[t][i][j][k][l][m]);
	for (i = 0; i < SKIP_CONTEXTS; i++)
		diff_update(&r, &fc->skip_probs[i]);
	if (!(h->frame_type == KEY_FRAME || h->intra_only)) {
		for (i = 0; i < INTER_MODE_CONTEXTS; i++)
			for (j = 0; j < INTER_MODES - 1; j++)
				diff_update(&r, &fc->inter_mode_probs[i][j]);
		if (h->interp_filter == SWITCHABLE)
			for (i = 0; i < SWITCHABLE_FILTER_CONTEXTS; i++)
				for (j = 0; j < SWITCHABLE_FILTERS - 1; j++)
					diff_update(&r, &fc->switchable_interp_prob[i][j]);
		for (i = 0; i < INTRA_INTER_CONTEXTS; i++)
			diff_update(&r, &fc->intra_inter_prob[i]);
		h->reference_mode = SINGLE_REFERENCE;
		if (h->ref_frame_sign_bias[GOLDEN_FRAME] != h->ref_frame_sign_bias[LAST_FRAME] ||
		    h->ref_frame_sign_bias[ALTREF_FRAME] != h->ref_frame_sign_bias[LAST_FRAME])
			h->reference_mode = vp9_read_bit_f(&r) ? (vp9_read_bit_f(&r) ? REFERENCE_MODE_SELECT : COMPOUND_REFERENCE)
			                                     : SINGLE_REFERENCE;
		if (h->reference_mode != SINGLE_REFERENCE) {
			const int *sb = h->ref_frame_sign_bias;

			if (sb[LAST_FRAME] == sb[GOLDEN_FRAME]) {
				h->comp_fixed_ref = ALTREF_FRAME;
				h->comp_var_ref[0] = LAST_FRAME;
				h->comp_var_ref[1] = GOLDEN_FRAME;
			} else if (sb[LAST_FRAME] == sb[ALTREF_FRAME]) {
				h->comp_fixed_ref = GOLDEN_FRAME;
				h->comp_var_ref[0] = LAST_FRAME;
				h->comp_var_ref[1] = ALTREF_FRAME;
			} else {
				h->comp_fixed_ref = LAST_FRAME;
				h->comp_var_ref[0] = GOLDEN_FRAME;
				h->comp_var_ref[1] = ALTREF_FRAME;
			}
		}
		if (h->reference_mode == REFERENCE_MODE_SELECT)
			for (i = 0; i < COMP_INTER_CONTEXTS; i++)
				diff_update(&r, &fc->comp_inter_prob[i]);
		if (h->reference_mode != COMPOUND_REFERENCE)
			for (i = 0; i < REF_CONTEXTS; i++) {
				diff_update(&r, &fc->single_ref_prob[i][0]);
				diff_update(&r, &fc->single_ref_prob[i][1]);
			}
		if (h->reference_mode != SINGLE_REFERENCE)
			for (i = 0; i < REF_CONTEXTS; i++)
				diff_update(&r, &fc->comp_ref_prob[i]);
		for (j = 0; j < BLOCK_SIZE_GROUPS; j++)
			for (i = 0; i < INTRA_MODES - 1; i++)
				diff_update(&r, &fc->y_mode_prob[j][i]);
		for (j = 0; j < PARTITION_CONTEXTS; j++)
			for (i = 0; i < PARTITION_TYPES - 1; i++)
				diff_update(&r, &fc->partition_prob[j][i]);
		update_mv_probs(fc->nmvc.joints, MV_JOINTS - 1, &r);
		for (i = 0; i < 2; i++) {
			vp9_nmv_component *c = &fc->nmvc.comps[i];

			update_mv_probs(&c->sign, 1, &r);
			update_mv_probs(c->classes, MV_CLASSES - 1, &r);
			update_mv_probs(c->class0, CLASS0_SIZE - 1, &r);
			update_mv_probs(c->bits, MV_OFFSET_BITS, &r);
		}
		for (i = 0; i < 2; i++) {
			vp9_nmv_component *c = &fc->nmvc.comps[i];

			for (j = 0; j < CLASS0_SIZE; j++)
				update_mv_probs(c->class0_fp[j], MV_FP_SIZE - 1, &r);
			update_mv_probs(c->fp, MV_FP_SIZE - 1, &r);
		}
		if (h->allow_high_precision_mv)
			for (i = 0; i < 2; i++) {
				update_mv_probs(&fc->nmvc.comps[i].class0_hp, 1, &r);
				update_mv_probs(&fc->nmvc.comps[i].hp, 1, &r);
			}
	}
	if (bool_bits_used(&r) > (long)size * 8)
		return fail(p, VP9_E_CH_OVERREAD, (int)bool_bits_used(&r), (int)size);
	return 0;
}

/* ---- a tile ----------------------------------------------------------------------------------------------------- */

typedef struct {
	vp9_parser *p;
	vp9_bool r;
	int mi_col_start, mi_col_end, mi_row_start, mi_row_end, idx;
	int sb_row, sb_col;                             /* the superblock being parsed (its top-left 8x8) */
	uint8_t left_partition[16] __attribute__((aligned(16)));   /* (8 used) */
	uint8_t left_nz[3][16] __attribute__((aligned(16)));
	/* the block being parsed */
	int mi_row, mi_col, bw, bh, wi;                 /* bw, bh in 8x8 units; wi: its top-left 8x8 in the window */
	int to_left, to_right, to_top, to_bottom;       /* the mb_to_*_edge distances, 1/8 pel */
	const vp9_nb *above, *left;
	vp9_mi mi;
	vp9_counts *counts;                             /* always &p->counts (counted in every frame) */
	int coef_range;
	uint32_t blocks, tx_blocks, coefs;
	uint32_t tk_modes, tk_tokens, tk_rest;
	const uint8_t *partition_probs;                 /* the frame's partition probabilities, [ctx][3]: key frames and
	                                                   intra-only frames have fixed ones (chosen once a tile, not a node) */
} tile_ctx;
#ifdef __SPU__
_Static_assert(offsetof(tile_ctx, mi_row) % 16 == 0 && offsetof(tile_ctx, mi_col) == offsetof(tile_ctx, mi_row) + 4 &&
               offsetof(tile_ctx, bw) == offsetof(tile_ctx, mi_row) + 8 && offsetof(tile_ctx, bh) == offsetof(tile_ctx, mi_row) + 12 &&
               offsetof(tile_ctx, wi) == offsetof(tile_ctx, mi_row) + 16 && offsetof(tile_ctx, to_left) == offsetof(tile_ctx, mi_row) + 20 &&
               offsetof(tile_ctx, to_right) == offsetof(tile_ctx, mi_row) + 24 && offsetof(tile_ctx, to_top) == offsetof(tile_ctx, mi_row) + 28 &&
               offsetof(tile_ctx, to_bottom) == offsetof(tile_ctx, mi_row) + 32 && offsetof(tile_ctx, above) == offsetof(tile_ctx, mi_row) + 36 &&
               offsetof(tile_ctx, left) == offsetof(tile_ctx, mi_row) + 40 && offsetof(tile_ctx, mi) >= offsetof(tile_ctx, mi_row) + 48,
               "decode_block_in stores mi_row .. left as three quadwords");
#endif

#ifndef VP9_DIAG
#define VP9_DIAG 0                          /* 1, 2: the three block timers count parts of the mode info instead (a measurement) */
#endif
#define DG(n, field, a, b) do { if (VP9_DIAG == (n)) t->field += (a) - (b); } while (0)
#ifndef VP9_TICKS
#define VP9_TICKS() 0u                      /* the SPU: its decrementer (counting down) */
#endif

#ifdef VP9_SPU
_Static_assert(sizeof(vp9_mi) == 64, "decode_block clears vp9_mi as 4 quadwords");

/* context bytes on the SPU: a run of n bytes (1, 2, 4, 8 or 16) at p, aligned to n, so inside one quadword - whole
   quadword loads and stores instead of byte by byte (a byte store is a read-modify-write there) */
static VP9_ALWAYS_INLINE vec_uchar16 *ctx_q(const uint8_t *p)
{
	return (vec_uchar16 *)((uintptr_t)p & ~(uintptr_t)15);
}

/* the bytes [p, p + n) of their quadword: a mask for spu_sel */
static VP9_ALWAYS_INLINE vec_uchar16 ctx_mask(const uint8_t *p, int n)
{
	const uint32_t off = (uint32_t)(uintptr_t)p & 15;

	return spu_maskb((unsigned short)((0xFFFFu >> (16 - n)) << (16 - off - n)));
}

/* whether one of the n bytes at p is non-zero */
static VP9_ALWAYS_INLINE int ctx_any(const uint8_t *p, int n)
{
	return spu_extract(spu_gather(spu_and(spu_cmpeq(*ctx_q(p), (uint8_t)0), ctx_mask(p, n))), 0) !=
	       spu_extract(spu_gather(ctx_mask(p, n)), 0);
}

/* the n bytes at p set to v */
static VP9_ALWAYS_INLINE void ctx_set(uint8_t *p, int n, uint8_t v)
{
	vec_uchar16 *q = ctx_q(p);

	*q = spu_sel(*q, spu_splats(v), ctx_mask(p, n));
}

/* the n bytes at p: the first vis (0..n) set to v, the rest to 0 */
static VP9_ALWAYS_INLINE void ctx_set_vis(uint8_t *p, int n, int vis, uint8_t v)
{
	vec_uchar16 *q = ctx_q(p);

	*q = spu_sel(*q, spu_and(spu_splats(v), ctx_mask(p, vis)), ctx_mask(p, n));
}

/* a byte shuffle, the SPU's shufb: byte i of the result is byte pat[i] of the 32 bytes of a (0x00..0x0F) and b
   (0x10..0x1F); 0x80 gives a zero. The Mac's stand-in vectors (mac/spu_sim) have no spu_shuffle: there it is written
   out byte by byte, with the same patterns - the operands are quadwords loaded from byte memory and stored back to
   it, whose lanes are the memory's bytes in either byte order */
#ifdef __SPU__
#define vp9_shuf(a, b, pat) spu_shuffle(a, b, pat)
#else
static VP9_ALWAYS_INLINE vec_uchar16 vp9_shuf(vec_uchar16 a, vec_uchar16 b, vec_uchar16 pat)
{
	vec_uchar16 r;
	int i;

	for (i = 0; i < 16; i++)
		r[i] = pat[i] & 0x80 ? 0 : pat[i] & 0x10 ? b[pat[i] & 15] : a[pat[i] & 15];
	return r;
}
#endif

/* decode_block's window entry (vp9_nb, two quadwords) and vectors (vp9_mvref) from the block's vp9_mi, whose first
   three quadwords are q0 (bytes 0..15), q1 (16..31), q2 (32..47); the byte offsets are checked below */
#define NB_Q0_INTER ((vec_uchar16){ 0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07,    /* q1: mv[0], mv[1] */           \
                                    0x10, 0x11, 0x12, 0x13, 0x14, 0x15, 0x16, 0x17 })  /* q2: bmv[1][0], bmv[1][1] */
#define NB_Q0_INTRA ((vec_uchar16){ 0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07,    /* q1: mv[0], mv[1] (0) */       \
                                    0x1A, 0x1B, 0x1C, 0x1D, 0x80, 0x80, 0x80, 0x80 })  /* q0: bmode[0..3], zeros */
#define NB_Q1_INTER ((vec_uchar16){ 0x08, 0x09, 0x0A, 0x0B, 0x0C, 0x0D, 0x0E, 0x0F,    /* q2: bmv[2][0], bmv[2][1] */   \
                                    0x18, 0x19, 0x10, 0x11, 0x14, 0x13, 0x17, 0x16 })  /* q0: ref_frame[0..1], sb_type, \
                                                                       mode, skip, tx_size, interp_filter, seg_id_predicted */
#define NB_Q1_INTRA ((vec_uchar16){ 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80,    /* zeros */                      \
                                    0x18, 0x19, 0x10, 0x11, 0x14, 0x13, 0x17, 0x16 })
#define MVREF_Q     ((vec_uchar16){ 0x08, 0x09, 0x80, 0x80, 0x10, 0x11, 0x12, 0x13,    /* q0: ref_frame[0..1]; q1: mv[0] */ \
                                    0x14, 0x15, 0x16, 0x17, 0x80, 0x80, 0x80, 0x80 })  /* q1: mv[1] */
_Static_assert(offsetof(vp9_mi, sb_type) == 0 && offsetof(vp9_mi, mode) == 1 && offsetof(vp9_mi, tx_size) == 3 &&
               offsetof(vp9_mi, skip) == 4 && offsetof(vp9_mi, seg_id_predicted) == 6 && offsetof(vp9_mi, interp_filter) == 7 &&
               offsetof(vp9_mi, ref_frame) == 8 && offsetof(vp9_mi, bmode) == 10 && offsetof(vp9_mi, mv) == 16 &&
               offsetof(vp9_mi, bmv) == 24 && sizeof(vp9_int_mv) == 4, "vp9_mi as NB_Q* and MVREF_Q read it");
_Static_assert(offsetof(vp9_nb, mv) == 0 && offsetof(vp9_nb, u) == 8 && offsetof(vp9_nb, ref_frame) == 24 &&
               offsetof(vp9_nb, sb_type) == 26 && offsetof(vp9_nb, mode) == 27 && offsetof(vp9_nb, skip) == 28 &&
               offsetof(vp9_nb, tx_size) == 29 && offsetof(vp9_nb, interp_filter) == 30 &&
               offsetof(vp9_nb, seg_id_predicted) == 31 && sizeof(vp9_nb) == 32, "vp9_nb as NB_Q* write it");
_Static_assert(offsetof(vp9_mvref, ref_frame) == 0 && offsetof(vp9_mvref, mv) == 4 && sizeof(vp9_mvref) == 16,
               "vp9_mvref as MVREF_Q writes it");
#endif

/* -- contexts (vp9_pred_common.c) -- */

/* without branches (entropie-5, as ctx_tx_size in entropie-3): a missing neighbour reads nb_zero, the rules for missing
   neighbours by masks (all ones: there) - GCC makes branches of ?: and of && / || here, 18 cycles on the SPU each time
   the guess is wrong. NB_THERE(n): the mask of a neighbour pointer, NB_OR_ZERO(n, m): the neighbour or nb_zero */
static const vp9_nb nb_zero;
#define NB_THERE(n)        (0u - (uint32_t)((n) != NULL))
#define NB_OR_ZERO(n, m)   ((const vp9_nb *)(((uintptr_t)(n) & (uintptr_t)(int32_t)(m)) | ((uintptr_t)&nb_zero & ~(uintptr_t)(int32_t)(m))))

static VP9_ALWAYS_INLINE int ctx_skip(const tile_ctx *t)
{
	const uint32_t am = NB_THERE(t->above), lm = NB_THERE(t->left);

	return NB_OR_ZERO(t->above, am)->skip + NB_OR_ZERO(t->left, lm)->skip;
}

/* without branches and inline (entropie-3: it was a call, with a branch for each neighbour, and its return had no
   hint): a missing neighbour reads no_nb, whose skip gives max_tx as for a skipped one, then the rules for missing
   neighbours - libvpx's get_tx_size_context. The selects are masks: GCC made branches of ?: here */
static const vp9_nb no_nb = { .skip = 1 };

static VP9_ALWAYS_INLINE int ctx_tx_size(const tile_ctx *t, int max_tx)
{
	const uintptr_t am = -(uintptr_t)(t->above != NULL), lm = -(uintptr_t)(t->left != NULL);   /* all ones: there */
	const vp9_nb *const an = (const vp9_nb *)(((uintptr_t)t->above & am) | ((uintptr_t)&no_nb & ~am));
	const vp9_nb *const ln = (const vp9_nb *)(((uintptr_t)t->left & lm) | ((uintptr_t)&no_nb & ~lm));
	const int as = -(an->skip != 0), ls = -(ln->skip != 0);                                   /* all ones: skip */
	const int a0 = (max_tx & as) | (an->tx_size & ~as), l0 = (max_tx & ls) | (ln->tx_size & ~ls);
	const int l = (l0 & (int)lm) | (a0 & ~(int)lm);                                            /* no left: a */
	const int a = (a0 & (int)am) | (l & ~(int)am);                                             /* no above: l */

	return (a + l) > max_tx;
}

/* a select by mask: a where m is all ones, b where it is 0 */
#define SEL_M(a, b, m)     ((int)(((uint32_t)(a) & (m)) | ((uint32_t)(b) & ~(m))))

/* libvpx's get_intra_inter_context: both there: 3 if both are intra, else 1 if one is; one there: 2 if it is intra;
   none: 0. ai, li: intra and there (a missing neighbour reads nb_zero: ref_frame[0] 0, intra - masked off) */
static VP9_ALWAYS_INLINE int ctx_intra_inter(const tile_ctx *t)
{
	const uint32_t am = NB_THERE(t->above), lm = NB_THERE(t->left);
	const int ai = (!IS_INTER(NB_OR_ZERO(t->above, am))) & (int)(am & 1), li = (!IS_INTER(NB_OR_ZERO(t->left, lm))) & (int)(lm & 1);

	return SEL_M(ai + li + (ai & li), 2 * (ai + li), am & lm);
}

/* libvpx's get_pred_context_switchable_interp (a missing neighbour: SWITCHABLE_FILTERS); the rules from the last to
   the first, each select overriding the one before */
static VP9_ALWAYS_INLINE int ctx_interp(const tile_ctx *t)
{
	const uint32_t am = NB_THERE(t->above), lm = NB_THERE(t->left);
	const int l = SEL_M(NB_OR_ZERO(t->left, lm)->interp_filter, SWITCHABLE_FILTERS, lm);
	const int a = SEL_M(NB_OR_ZERO(t->above, am)->interp_filter, SWITCHABLE_FILTERS, am);
	int c = SWITCHABLE_FILTERS;

	c = SEL_M(l, c, 0u - (uint32_t)(a == SWITCHABLE_FILTERS));
	c = SEL_M(a, c, 0u - (uint32_t)(l == SWITCHABLE_FILTERS));
	return SEL_M(l, c, 0u - (uint32_t)(l == a));
}

/* libvpx's get_reference_mode_context, by masks: per neighbour s (it has a second reference), f (its first is the
   fixed one), i (intra) */
static VP9_ALWAYS_INLINE int ctx_reference_mode(const tile_ctx *t)
{
	const vp9_header *h = &t->p->h;
	const uint32_t am = NB_THERE(t->above), lm = NB_THERE(t->left);
	const vp9_nb *a = NB_OR_ZERO(t->above, am), *l = NB_OR_ZERO(t->left, lm);
	const int sa = HAS_SECOND(a), sl = HAS_SECOND(l);
	const int fa = a->ref_frame[0] == h->comp_fixed_ref, fl = l->ref_frame[0] == h->comp_fixed_ref;
	const int ia = !IS_INTER(a), il = !IS_INTER(l);
	/* both there: neither has a second fa ^ fl; only l has one 2 + (fa | ia); only a 2 + (fl | il); both 4 */
	const int both = SEL_M(SEL_M(4, 2 + (fl | il), 0u - (uint32_t)sl), SEL_M(2 + (fa | ia), fa ^ fl, 0u - (uint32_t)sl),
	                       0u - (uint32_t)sa);
	/* one there (e): a second 3, else its f */
	const int se = SEL_M(sa, sl, am), fe = SEL_M(fa, fl, am);
	const int one = SEL_M(3, fe, 0u - (uint32_t)se);

	return SEL_M(both, SEL_M(one, 1, am | lm), am & lm);
}

static int ctx_comp_ref(const tile_ctx *t)
{
	const vp9_header *h = &t->p->h;
	const vp9_nb *a = t->above, *l = t->left;
	const int fix_ref_idx = h->ref_frame_sign_bias[h->comp_fixed_ref], var_ref_idx = !fix_ref_idx;
	int c;

	if (a && l) {
		const int ai = !IS_INTER(a), li = !IS_INTER(l);

		if (ai && li) {
			c = 2;
		} else if (ai || li) {
			const vp9_nb *e = ai ? l : a;

			if (!HAS_SECOND(e))
				c = 1 + 2 * (e->ref_frame[0] != h->comp_var_ref[1]);
			else
				c = 1 + 2 * (e->ref_frame[var_ref_idx] != h->comp_var_ref[1]);
		} else {
			const int l_sg = !HAS_SECOND(l), a_sg = !HAS_SECOND(a);
			const int vrfa = a_sg ? a->ref_frame[0] : a->ref_frame[var_ref_idx];
			const int vrfl = l_sg ? l->ref_frame[0] : l->ref_frame[var_ref_idx];

			if (vrfa == vrfl && h->comp_var_ref[1] == vrfa) {
				c = 0;
			} else if (l_sg && a_sg) {
				if ((vrfa == h->comp_fixed_ref && vrfl == h->comp_var_ref[0]) ||
				    (vrfl == h->comp_fixed_ref && vrfa == h->comp_var_ref[0]))
					c = 4;
				else if (vrfa == vrfl)
					c = 3;
				else
					c = 1;
			} else if (l_sg || a_sg) {
				const int vrfc = l_sg ? vrfa : vrfl, rfs = a_sg ? vrfa : vrfl;

				if (vrfc == h->comp_var_ref[1] && rfs != h->comp_var_ref[1])
					c = 1;
				else if (rfs == h->comp_var_ref[1] && vrfc != h->comp_var_ref[1])
					c = 2;
				else
					c = 4;
			} else if (vrfa == vrfl) {
				c = 4;
			} else {
				c = 2;
			}
		}
	} else if (a || l) {
		const vp9_nb *e = a ? a : l;

		if (!IS_INTER(e))
			c = 2;
		else if (HAS_SECOND(e))
			c = 4 * (e->ref_frame[var_ref_idx] != h->comp_var_ref[1]);
		else
			c = 3 * (e->ref_frame[0] != h->comp_var_ref[1]);
	} else {
		c = 2;
	}
	return c;
}

/* The two single-reference contexts use only presence and the two reference IDs
   of each neighbor. Compute their shared index once, then reuse both context values. */
#include "vp9_ref_contexts.h"

static VP9_ALWAYS_INLINE unsigned ref_context_index(const vp9_nb *n)
{
	return n ? 1u + (unsigned)(n->ref_frame[0] + 1) * 5u + (unsigned)(n->ref_frame[1] + 1) : 0u;
}

static VP9_ALWAYS_INLINE unsigned single_ref_contexts(const tile_ctx *t)
{
	return vp9_single_ref_contexts[ref_context_index(t->above) * 26u + ref_context_index(t->left)];
}

static VP9_ALWAYS_INLINE int read_intra_mode_y(tile_ctx *t, vp9_bool *r, int group)
{
	const int m = read_intra_mode_sym(r, t->p->fc.y_mode_prob[group]);

	t->counts->y_mode[group][m]++;
	return m;
}

static VP9_ALWAYS_INLINE int read_inter_mode(tile_ctx *t, vp9_bool *r, int ctx)
{
	const int m = read_inter_mode_sym(r, t->p->fc.inter_mode_probs[ctx]);

	t->counts->inter_mode[ctx][m]++;
	return NEARESTMV + m;
}

static VP9_ALWAYS_INLINE int read_tx_size(tile_ctx *t, vp9_bool *r, int allow_select)
{
	const vp9_header *h = &t->p->h;
	const int max_tx = max_txsize[t->mi.sb_type];

	if (allow_select && h->tx_mode == TX_MODE_SELECT && t->mi.sb_type >= BLOCK_8X8) {
		const int ctx = ctx_tx_size(t, max_tx);
		const uint8_t *probs = max_tx == TX_8X8 ? t->p->fc.tx_probs.p8x8[ctx] : max_tx == TX_16X16 ? t->p->fc.tx_probs.p16x16[ctx]
		                                                                                        : t->p->fc.tx_probs.p32x32[ctx];
		int tx = vp9_read_m(r, probs[0]);

		if (tx != TX_4X4 && max_tx >= TX_16X16) {
			tx += vp9_read_m(r, probs[1]);
			if (tx != TX_8X8 && max_tx >= TX_32X32)
				tx += vp9_read_m(r, probs[2]);
		}
		{
			if (max_tx == TX_8X8)
				t->counts->tx8x8[ctx][tx]++;
			else if (max_tx == TX_16X16)
				t->counts->tx16x16[ctx][tx]++;
			else
				t->counts->tx32x32[ctx][tx]++;
		}
		return tx;
	}
	return MIN(max_tx, tx_mode_to_biggest[h->tx_mode]);
}

static VP9_ALWAYS_INLINE int read_skip(tile_ctx *t, vp9_bool *r)
{
	const vp9_header *h = &t->p->h;

	if (h->seg_enabled && h->seg_feature_enabled[t->mi.segment_id][SEG_LVL_SKIP])
		return 1;
	{
		const int ctx = ctx_skip(t), s = vp9_read_m(r, t->p->fc.skip_probs[ctx]);

		t->counts->skip[ctx][s]++;
		return s;
	}
}
/* the segment ids of the block's 8x8s in the frame's map */
static void set_segment_id(tile_ctx *t, int x_mis, int y_mis, int seg)
{
#ifndef VP9_SPU
	int x, y;

	for (y = 0; y < y_mis; y++)
		for (x = 0; x < x_mis; x++)
			t->p->seg_map[(t->mi_row + y) * t->p->h.mi_cols + t->mi_col + x] = (uint8_t)seg;
#else
	(void)t, (void)x_mis, (void)y_mis, (void)seg;   /* the SPU build refuses segmentation at the header */
#endif
}

static void copy_segment_id(tile_ctx *t, int x_mis, int y_mis)
{
#ifndef VP9_SPU
	int x, y;

	for (y = 0; y < y_mis; y++)
		for (x = 0; x < x_mis; x++) {
			const int o = (t->mi_row + y) * t->p->h.mi_cols + t->mi_col + x;

			t->p->seg_map[o] = t->p->last_seg_map[o];
		}
#else
	(void)t, (void)x_mis, (void)y_mis;
#endif
}

static VP9_ALWAYS_INLINE int read_intra_segment_id(tile_ctx *t, vp9_bool *r, int x_mis, int y_mis)
{
	const vp9_header *h = &t->p->h;
	int seg;

	if (!h->seg_enabled)
		return 0;
	if (!h->seg_update_map) {
		copy_segment_id(t, x_mis, y_mis);
		return 0;
	}
	seg = vp9_read_tree(r, segment_tree, h->seg_tree_probs);
	set_segment_id(t, x_mis, y_mis, seg);
	return seg;
}

static VP9_ALWAYS_INLINE int read_inter_segment_id(tile_ctx *t, vp9_bool *r, int x_mis, int y_mis)
{
	const vp9_header *h = &t->p->h;
	int pred = MAX_SEGMENTS, seg, x, y;

	if (!h->seg_enabled)
		return 0;
#ifndef VP9_SPU
	for (y = 0; y < y_mis; y++)
		for (x = 0; x < x_mis; x++)
			pred = MIN(pred, t->p->last_seg_map[(t->mi_row + y) * h->mi_cols + t->mi_col + x]);
#else
	(void)x, (void)y;
#endif
	if (!h->seg_update_map) {
		copy_segment_id(t, x_mis, y_mis);
		return pred;
	}
	if (h->seg_temporal_update) {
		const int ctx = NB_OR_ZERO(t->above, NB_THERE(t->above))->seg_id_predicted + NB_OR_ZERO(t->left, NB_THERE(t->left))->seg_id_predicted;

		t->mi.seg_id_predicted = (uint8_t)vp9_read_m(r, h->seg_pred_probs[ctx]);
		seg = t->mi.seg_id_predicted ? pred : vp9_read_tree(r, segment_tree, h->seg_tree_probs);
	} else {
		seg = vp9_read_tree(r, segment_tree, h->seg_tree_probs);
	}
	set_segment_id(t, x_mis, y_mis, seg);
	return seg;
}
/* -- motion vectors -- */

static VP9_ALWAYS_INLINE int read_mv_component(tile_ctx *t, vp9_bool *r, int comp, int usehp)
{
	const vp9_nmv_component *c = &t->p->fc.nmvc.comps[comp];
	vp9_mv_comp_counts *cc = &t->counts->mv[comp];
	const int sign = vp9_read_m_f(r, c->sign);
	const int mv_class = read_mv_class_sym(r, c->classes);
	const int class0 = mv_class == MV_CLASS_0;
	int mag, d, fr, hp, i;

	if (class0) {
		d = vp9_read_m_f(r, c->class0[0]);
		mag = 0;
	} else {
		const int n = mv_class + CLASS0_BITS - 1;

		d = 0;
		for (i = 0; i < n; i++)
			d |= vp9_read_m_f(r, c->bits[i]) << i;
		mag = CLASS0_SIZE << (mv_class + 2);
	}
	fr = read_mv_fp_sym(r, class0 ? c->class0_fp[d] : c->fp);
	hp = usehp ? vp9_read_m_f(r, class0 ? c->class0_hp : c->hp) : 1;
	{                                               /* as libvpx's vp9_inc_mv counts the value */
		cc->sign[sign]++;
		cc->classes[mv_class]++;
		if (class0) {
			cc->class0[d]++;
			cc->class0_fp[d][fr]++;
			cc->class0_hp[hp]++;
		} else {
			for (i = 0; i < mv_class + CLASS0_BITS - 1; i++)
				cc->bits[i][(d >> i) & 1]++;
			cc->fp[fr]++;
			cc->hp[hp]++;
		}
	}
	mag += ((d << 3) | (fr << 1) | hp) + 1;
	return sign ? -mag : mag;
}

static int use_mv_hp(const vp9_int_mv *mv)
{
	return mv->as_mv.row > -64 && mv->as_mv.row < 64 && mv->as_mv.col > -64 && mv->as_mv.col < 64;
}

/* a vector as one word (vp9_int_mv's as_int: row and col in memory order) and its components as ints: the candidate
   search keeps its vectors in registers */
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
#define MV_ROW_SHIFT 16
#define MV_COL_SHIFT 0
#elif defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
#define MV_ROW_SHIFT 0
#define MV_COL_SHIFT 16
#else
#error "byte order unknown"
#endif
static VP9_ALWAYS_INLINE int mv_row_of(uint32_t v)
{
	return (int16_t)(uint16_t)(v >> MV_ROW_SHIFT);
}

static VP9_ALWAYS_INLINE int mv_col_of(uint32_t v)
{
	return (int16_t)(uint16_t)(v >> MV_COL_SHIFT);
}

static VP9_ALWAYS_INLINE uint32_t mv_of(int row, int col)
{
	return (uint32_t)(uint16_t)row << MV_ROW_SHIFT | (uint32_t)(uint16_t)col << MV_COL_SHIFT;
}

/* libvpx's lower_mv_precision on a value, without branches (it was a call that called use_mv_hp): unless the frame
   allows 1/8 pel and the vector is short, an odd component goes one step towards zero - (x + (x < 0)) & ~1 does that
   for an odd x and keeps an even one */
static VP9_ALWAYS_INLINE uint32_t lower_mv_precision_v(uint32_t v, int allow_hp)
{
	const int r = mv_row_of(v), c = mv_col_of(v);
	const int lower = ((allow_hp != 0) & (r > -64) & (r < 64) & (c > -64) & (c < 64)) - 1;   /* -1: lower, 0: keep */

	return mv_of((r + (lower & (r < 0))) & ~(lower & 1), (c + (lower & (c < 0))) & ~(lower & 1));
}

/* 0: the vector is out of range */
static VP9_ALWAYS_INLINE int read_mv_body(tile_ctx *t, vp9_bool *r, vp9_int_mv *mv, const vp9_int_mv *ref)
{
	const int joint = read_mv_joint_sym(r, t->p->fc.nmvc.joints);
	const int usehp = t->p->h.allow_high_precision_mv && use_mv_hp(ref);
	int dr = 0, dc = 0, mr, mc;

	if (joint == MV_JOINT_HZVNZ || joint == MV_JOINT_HNZVNZ)
		dr = read_mv_component(t, r, 0, usehp);
	if (joint == MV_JOINT_HNZVZ || joint == MV_JOINT_HNZVNZ)
		dc = read_mv_component(t, r, 1, usehp);
	t->counts->mv_joints[joint]++;
	mr = ref->as_mv.row + dr;
	mc = ref->as_mv.col + dc;
	mv->as_mv.row = (int16_t)mr;
	mv->as_mv.col = (int16_t)mc;
	return mr > MV_LOW && mr < MV_UPP && mc > MV_LOW && mc < MV_UPP;
}

/* a vector is read in two places (blocks from 8x8 on, and below): one copy of the code, the decoder's state by value
   (see read_intra_mode_fn) */
typedef struct {
	vp9_bool b;
	uint32_t mv;
	int ok;
} mv_result;

static VP9_NOINLINE mv_result read_mv_fn(tile_ctx *t, vp9_bool b, uint32_t ref_as_int)
{
	mv_result m;
	vp9_int_mv mv, ref;

	ref.as_int = ref_as_int;
	mv.as_int = 0;
	m.ok = read_mv_body(t, &b, &mv, &ref);
	m.mv = mv.as_int;
	m.b = b;
	return m;
}

static VP9_ALWAYS_INLINE int read_mv(tile_ctx *t, vp9_bool *r, vp9_int_mv *mv, const vp9_int_mv *ref)
{
	const mv_result m = read_mv_fn(t, *r, ref->as_int);

	*r = m.b;
	mv->as_int = m.mv;
	return m.ok;
}

/* clamp_mv_ref's order on one component: below lo it becomes lo, else above hi it becomes hi (lo > hi happens in
   frames narrower than the block) - as selects without branches */
static VP9_ALWAYS_INLINE int clamp_lohi(int v, int lo, int hi)
{
	const int a = v > hi ? hi : v;

	return v < lo ? lo : a;
}

static VP9_ALWAYS_INLINE uint32_t clamp_mv_v(uint32_t v, int lo_r, int hi_r, int lo_c, int hi_c)
{
	return mv_of(clamp_lohi(mv_row_of(v), lo_r, hi_r), clamp_lohi(mv_col_of(v), lo_c, hi_c));
}

static int is_inside(const tile_ctx *t, const vp9_position *pos)
{
	/* 0 <= row < mi_rows and mi_col_start <= col < mi_col_end, as two unsigned compares and no branch */
	const int row = t->mi_row + pos->row, col = t->mi_col + pos->col;

	return ((unsigned)row < (unsigned)t->p->h.mi_rows) & ((unsigned)(col - t->mi_col_start) < (unsigned)(t->mi_col_end - t->mi_col_start));
}

static const vp9_nb *candidate(const tile_ctx *t, const vp9_position *pos)
{
	return &t->p->win[t->wi + pos->row * VP9_WIN_STRIDE + pos->col];
}

/* a sub-8x8 neighbour's vector of its 4x4 block sub (1, 2 or 3) */
static vp9_int_mv sub_mv(const vp9_nb *c, int sub, int ref)
{
	return sub == 3 ? c->mv[ref] : c->u.bmv[sub - 1][ref];
}

static vp9_int_mv scale_mv(const tile_ctx *t, const vp9_nb *m, int ref, int this_ref)
{
	vp9_int_mv mv = m->mv[ref];

	if (t->p->h.ref_frame_sign_bias[m->ref_frame[ref]] != t->p->h.ref_frame_sign_bias[this_ref]) {
		mv.as_mv.row = (int16_t)-mv.as_mv.row;
		mv.as_mv.col = (int16_t)-mv.as_mv.col;
	}
	return mv;
}

/* libvpx's dec_find_mv_refs: candidates for ref_frame into list[0..1], of which 2 are used for NEARMV, else 1; returns
   the last used, list[cnt - 1] (what a block of 8x8 or more takes). The candidates stay in registers until the end and
   the block's position and the tile's bounds are loaded once (entropie-3: a store through list - a vp9_int_mv - may
   alias t's ints, and GCC reloaded them after every neighbour) */
static uint32_t find_mv_refs(tile_ctx *t, int mode, int ref_frame, const vp9_position *search, vp9_int_mv *list, int block)
{
	vp9_parser *const p = t->p;
	const int *sign_bias = p->h.ref_frame_sign_bias;
	const int early_break = mode != NEARMV;
	const int row = t->mi_row, col = t->mi_col - t->mi_col_start;
	const unsigned rows = (unsigned)p->h.mi_rows, cols = (unsigned)(t->mi_col_end - t->mi_col_start);
	const vp9_nb *const w = &p->win[t->wi];
	const vp9_mvref *prev;
	uint32_t m0 = 0, m1 = 0;            /* list[0], list[1] */
	int i = 0, have = 0, different_ref_found = 0;

#define INSIDE(pos) (((unsigned)(row + (pos)->row) < rows) & ((unsigned)(col + (pos)->col) < cols))
#define CAND(pos)   (&w[(pos)->row * VP9_WIN_STRIDE + (pos)->col])
#define ADD(mvv)                                          \
	do {                                                  \
		const uint32_t m_ = (mvv);                        \
		if (have) {                                       \
			if (m_ != m0) {                               \
				m1 = m_;                                  \
				goto done;                                \
			}                                             \
		} else {                                          \
			m0 = m_;                                      \
			have = 1;                                     \
			if (early_break)                              \
				goto done;                                \
		}                                                 \
	} while (0)
	if (block >= 0) {
		for (i = 0; i < 2; i++) {
			const vp9_position *pos = &search[i];

			if (INSIDE(pos)) {
				const vp9_nb *c = CAND(pos);

				different_ref_found = 1;
				if (c->ref_frame[0] == ref_frame)
					ADD(c->sb_type < BLOCK_8X8 ? sub_mv(c, idx_n_column_to_subblock[block][pos->col == 0], 0).as_int : c->mv[0].as_int);
				else if (c->ref_frame[1] == ref_frame)
					ADD(c->sb_type < BLOCK_8X8 ? sub_mv(c, idx_n_column_to_subblock[block][pos->col == 0], 1).as_int : c->mv[1].as_int);
			}
		}
	}
	/* the neighbours with ref_frame; most calls end here, at the first or second (with early_break the list is still
	   empty here). A neighbour's entry is read before its bounds are known - every search position lies in the window,
	   whose entries are always initialized - so that the loads overlap the bounds check: one branch for "inside and a
	   match". ADD written out, so that its decisions get their measured probabilities */
	for (; i < MVREF_NEIGHBOURS; i++) {
		const vp9_position *pos = &search[i];
		const vp9_nb *c = CAND(pos);
		const int in = INSIDE(pos), r0 = c->ref_frame[0] == ref_frame, r1 = c->ref_frame[1] == ref_frame;
		const uint32_t v0 = c->mv[0].as_int, v1 = c->mv[1].as_int;

		different_ref_found |= in;
		if (in & (r0 | r1)) {
			const uint32_t m_ = r0 ? v0 : v1;

			if (early_break) {
				m0 = m_;
				goto done;
			}
			if (!have) {
				m0 = m_;
				have = 1;
			} else if (m_ != m0) {
				m1 = m_;
				goto done;
			}
		}
	}
	prev = p->h.use_prev_frame_mvs ? VP9_PREV_MV(p, t->mi_row, t->mi_col) : NULL;
	if (prev) {
		if (prev->ref_frame[0] == ref_frame)
			ADD(prev->mv[0].as_int);
		else if (prev->ref_frame[1] == ref_frame)
			ADD(prev->mv[1].as_int);
	}
	if (different_ref_found) {
		for (i = 0; i < MVREF_NEIGHBOURS; i++) {
			const vp9_position *pos = &search[i];

			if (INSIDE(pos)) {
				const vp9_nb *c = CAND(pos);

				if (IS_INTER(c)) {
					if (c->ref_frame[0] != ref_frame)
						ADD(scale_mv(t, c, 0, ref_frame).as_int);
					if (HAS_SECOND(c) && c->ref_frame[1] != ref_frame && c->mv[1].as_int != c->mv[0].as_int)
						ADD(scale_mv(t, c, 1, ref_frame).as_int);
				}
			}
		}
	}
	if (prev) {
		if (prev->ref_frame[0] != ref_frame && prev->ref_frame[0] > INTRA_FRAME) {
			uint32_t mv = prev->mv[0].as_int;

			if (sign_bias[prev->ref_frame[0]] != sign_bias[ref_frame])
				mv = mv_of(-mv_row_of(mv), -mv_col_of(mv));
			ADD(mv);
		}
		if (prev->ref_frame[1] > INTRA_FRAME && prev->ref_frame[1] != ref_frame && prev->mv[1].as_int != prev->mv[0].as_int) {
			uint32_t mv = prev->mv[1].as_int;

			if (sign_bias[prev->ref_frame[1]] != sign_bias[ref_frame])
				mv = mv_of(-mv_row_of(mv), -mv_col_of(mv));
			ADD(mv);
		}
	}
#undef ADD
#undef CAND
#undef INSIDE
done:
	{
		/* clamp_mv_ref on the entries in use: list[0], and list[1] for NEARMV (otherwise it is 0, unclamped) - list[1]
		   and the returned entry chosen by masks, not a branch: a branch here took the return's hint away */
		const int lo_c = t->to_left - MV_BORDER, hi_c = t->to_right + MV_BORDER;
		const int lo_r = t->to_top - MV_BORDER, hi_r = t->to_bottom + MV_BORDER;
		const uint32_t c0 = clamp_mv_v(m0, lo_r, hi_r, lo_c, hi_c);
		const uint32_t c1 = clamp_mv_v(m1, lo_r, hi_r, lo_c, hi_c) & ((uint32_t)early_break - 1);

		list[0].as_int = c0;
		list[1].as_int = c1;
		return c1 | (c0 & -(uint32_t)early_break);
	}
}

static void append_sub8x8(tile_ctx *t, const vp9_position *search, int b_mode, int block, int ref, vp9_int_mv *best)
{
	vp9_int_mv list[MAX_MV_REF_CANDIDATES];
	const vp9_mi *mi = &t->mi;
	int n;

	switch (block) {
	case 0:
		best->as_int = find_mv_refs(t, b_mode, mi->ref_frame[ref], search, list, block);
		break;
	case 1:
	case 2:
		if (b_mode == NEARESTMV) {
			best->as_int = mi->bmv[0][ref].as_int;
		} else {
			find_mv_refs(t, b_mode, mi->ref_frame[ref], search, list, block);
			best->as_int = 0;
			for (n = 0; n < 2; n++)
				if (mi->bmv[0][ref].as_int != list[n].as_int) {
					best->as_int = list[n].as_int;
					break;
				}
		}
		break;
	default:
		if (b_mode == NEARESTMV) {
			best->as_int = mi->bmv[2][ref].as_int;
		} else {
			best->as_int = 0;
			if (mi->bmv[2][ref].as_int != mi->bmv[1][ref].as_int) {
				best->as_int = mi->bmv[1][ref].as_int;
				break;
			}
			if (mi->bmv[2][ref].as_int != mi->bmv[0][ref].as_int) {
				best->as_int = mi->bmv[0][ref].as_int;
				break;
			}
			find_mv_refs(t, b_mode, mi->ref_frame[ref], search, list, block);
			for (n = 0; n < 2; n++)
				if (mi->bmv[2][ref].as_int != list[n].as_int) {
					best->as_int = list[n].as_int;
					break;
				}
		}
		break;
	}
}

/* 0: a vector out of range */
static VP9_ALWAYS_INLINE int assign_mv(tile_ctx *t, vp9_bool *r, int mode, vp9_int_mv mv[2], const vp9_int_mv ref_mv[2], const vp9_int_mv near_nearest[2],
                     int is_compound)
{
	int i, ok = 1;

	switch (mode) {
	case NEWMV:
		for (i = 0; i < 1 + is_compound; i++)
			ok &= read_mv(t, r, &mv[i], &ref_mv[i]);
		break;
	case NEARMV:
	case NEARESTMV:
		mv[0] = near_nearest[0];
		mv[1] = near_nearest[1];
		break;
	case ZEROMV:
		mv[0].as_int = mv[1].as_int = 0;
		break;
	default:
		return 0;
	}
	return ok;
}

static VP9_ALWAYS_INLINE void read_ref_frames(tile_ctx *t, vp9_bool *r)
{
	const vp9_header *h = &t->p->h;
	vp9_fc *fc = &t->p->fc;
	vp9_mi *mi = &t->mi;

	if (h->seg_enabled && h->seg_feature_enabled[mi->segment_id][SEG_LVL_REF_FRAME]) {
		mi->ref_frame[0] = (int8_t)h->seg_feature_data[mi->segment_id][SEG_LVL_REF_FRAME];
		mi->ref_frame[1] = NO_REF_FRAME;
		return;
	}
	{
		int mode = h->reference_mode;

		if (mode == REFERENCE_MODE_SELECT) {
			const int ctx = ctx_reference_mode(t);

			mode = vp9_read_m(r, fc->comp_inter_prob[ctx]);
			t->counts->comp_inter[ctx][mode]++;
		}
		if (mode == COMPOUND_REFERENCE) {
			const int idx = h->ref_frame_sign_bias[h->comp_fixed_ref], ctx = ctx_comp_ref(t);
			const int bit = vp9_read_m(r, fc->comp_ref_prob[ctx]);

			t->counts->comp_ref[ctx][bit]++;
			mi->ref_frame[idx] = (int8_t)h->comp_fixed_ref;
			mi->ref_frame[!idx] = (int8_t)h->comp_var_ref[bit];
		} else {
			const unsigned contexts = single_ref_contexts(t);
			const int ctx0 = (int)(contexts & 7), bit0 = vp9_read_m(r, fc->single_ref_prob[ctx0][0]);

			t->counts->single_ref[ctx0][0][bit0]++;
			if (bit0) {
				const int ctx1 = (int)(contexts >> 3), bit1 = vp9_read_m(r, fc->single_ref_prob[ctx1][1]);

				t->counts->single_ref[ctx1][1][bit1]++;
				mi->ref_frame[0] = (int8_t)(bit1 ? ALTREF_FRAME : GOLDEN_FRAME);
			} else {
				mi->ref_frame[0] = LAST_FRAME;
			}
			mi->ref_frame[1] = NO_REF_FRAME;
		}
	}
}

/* 0: corrupt */
static VP9_ALWAYS_INLINE int read_inter_block_mode_info(tile_ctx *t, vp9_bool *r)
{
	const vp9_header *h = &t->p->h;
	vp9_mi *mi = &t->mi;
	const int bsize = mi->sb_type, allow_hp = h->allow_high_precision_mv;
	const vp9_position *search = vp9_mv_ref_blocks[bsize];
	vp9_int_mv best_ref_mvs[2];
	int ref, is_compound, ctx_count, inter_mode_ctx;

	const uint32_t d0 = VP9_DIAG ? VP9_TICKS() : 0;
	uint32_t d1, d2;

	best_ref_mvs[0].as_int = best_ref_mvs[1].as_int = 0;
	read_ref_frames(t, r);
	is_compound = HAS_SECOND(mi);
	{
		/* the inter mode's context: the first two neighbours' modes counted, without branches (entropie-3: a loop with
		   a branch for each, about 160 cycles). Their entries are read before it is known whether they are inside -
		   every search position lies in the window, whose entries always hold a mode a block wrote (or the zeros of
		   vp9_parser_init), so the index is in range; a neighbour outside counts 0 */
		const int k0 = vp9_mode_2_counter[candidate(t, &search[0])->mode];
		const int k1 = vp9_mode_2_counter[candidate(t, &search[1])->mode];

		ctx_count = (k0 & -is_inside(t, &search[0])) + (k1 & -is_inside(t, &search[1]));
	}
	inter_mode_ctx = vp9_counter_to_context[ctx_count];
	if (h->seg_enabled && h->seg_feature_enabled[mi->segment_id][SEG_LVL_SKIP]) {
		mi->mode = ZEROMV;
		if (bsize < BLOCK_8X8)
			return 0;
	} else if (bsize >= BLOCK_8X8) {
		mi->mode = (uint8_t)read_inter_mode(t, r, inter_mode_ctx);
	}
	if (h->interp_filter == SWITCHABLE) {
		const int ctx = ctx_interp(t);

		mi->interp_filter = (uint8_t)read_interp_sym(r, t->p->fc.switchable_interp_prob[ctx]);
		t->counts->switchable_interp[ctx][mi->interp_filter]++;
	} else {
		mi->interp_filter = (uint8_t)h->interp_filter;
	}
	d1 = VP9_DIAG ? VP9_TICKS() : 0;
	DG(1, tk_tokens, d0, d1);                /* reference frames, mode context, inter mode, filter */
	if (bsize < BLOCK_8X8) {
		const int w4 = num_4x4_wide[bsize], h4 = num_4x4_high[bsize];
		int idx, idy, b_mode = 0, got_new = 0;
		vp9_int_mv best_sub8x8[2];

		best_sub8x8[0].as_int = 0;
		best_sub8x8[1].as_int = 0x80008000u;
		for (idy = 0; idy < 2; idy += h4)
			for (idx = 0; idx < 2; idx += w4) {
				const int j = idy * 2 + idx;

				b_mode = read_inter_mode(t, r, inter_mode_ctx);
				if (b_mode == NEARESTMV || b_mode == NEARMV) {
					for (ref = 0; ref < 1 + is_compound; ref++)
						append_sub8x8(t, search, b_mode, j, ref, &best_sub8x8[ref]);
				} else if (b_mode == NEWMV && !got_new) {
					for (ref = 0; ref < 1 + is_compound; ref++) {
						vp9_int_mv tmp[MAX_MV_REF_CANDIDATES];

						best_ref_mvs[ref].as_int = lower_mv_precision_v(find_mv_refs(t, NEWMV, mi->ref_frame[ref], search, tmp, -1), allow_hp);
						got_new = 1;
					}
				}
				mi->bmode[j] = (uint8_t)b_mode;
				if (!assign_mv(t, r, b_mode, mi->bmv[j], best_ref_mvs, best_sub8x8, is_compound))
					return 0;
				if (h4 == 2) {
					mi->bmode[j + 2] = mi->bmode[j];
					mi->bmv[j + 2][0] = mi->bmv[j][0];
					mi->bmv[j + 2][1] = mi->bmv[j][1];
				}
				if (w4 == 2) {
					mi->bmode[j + 1] = mi->bmode[j];
					mi->bmv[j + 1][0] = mi->bmv[j][0];
					mi->bmv[j + 1][1] = mi->bmv[j][1];
				}
			}
		mi->mode = (uint8_t)b_mode;
		mi->mv[0] = mi->bmv[3][0];
		mi->mv[1] = mi->bmv[3][1];
		DG(2, tk_tokens, d1, VP9_TICKS());   /* blocks below 8x8: everything after the filter */
		return 1;
	}
	if (mi->mode != ZEROMV)
		for (ref = 0; ref < 1 + is_compound; ref++) {
			vp9_int_mv tmp[MAX_MV_REF_CANDIDATES];
			best_ref_mvs[ref].as_int = lower_mv_precision_v(find_mv_refs(t, mi->mode, mi->ref_frame[ref], search, tmp, -1), allow_hp);
		}
	d2 = VP9_DIAG ? VP9_TICKS() : 0;
	DG(1, tk_rest, d1, d2);                  /* the candidate search (find_mv_refs) */
	{
		const int ok = assign_mv(t, r, mi->mode, mi->mv, best_ref_mvs, best_ref_mvs, is_compound);

		DG(2, tk_modes, d2, VP9_TICKS());    /* the vectors read */
		return ok;
	}
}

static VP9_ALWAYS_INLINE void read_intra_modes_inter_frame(tile_ctx *t, vp9_bool *r)
{
	vp9_mi *mi = &t->mi;

	switch (mi->sb_type) {
	case BLOCK_4X4:
		mi->bmode[0] = (uint8_t)read_intra_mode_y(t, r, 0);
		mi->bmode[1] = (uint8_t)read_intra_mode_y(t, r, 0);
		mi->bmode[2] = (uint8_t)read_intra_mode_y(t, r, 0);
		mi->bmode[3] = (uint8_t)read_intra_mode_y(t, r, 0);
		mi->mode = mi->bmode[3];
		break;
	case BLOCK_4X8:
		mi->bmode[0] = mi->bmode[2] = (uint8_t)read_intra_mode_y(t, r, 0);
		mi->bmode[1] = mi->bmode[3] = mi->mode = (uint8_t)read_intra_mode_y(t, r, 0);
		break;
	case BLOCK_8X4:
		mi->bmode[0] = mi->bmode[1] = (uint8_t)read_intra_mode_y(t, r, 0);
		mi->bmode[2] = mi->bmode[3] = mi->mode = (uint8_t)read_intra_mode_y(t, r, 0);
		break;
	default:
		{
			const int group = size_group[mi->sb_type], m = read_intra_mode_sym_dc(r, t->p->fc.y_mode_prob[group]);

			t->counts->y_mode[group][m]++;      /* = read_intra_mode_y, with the root decision here */
			mi->mode = (uint8_t)m;
		}
	}
	{
		const int m = read_intra_mode_sym_dc(r, t->p->fc.uv_mode_prob[mi->mode]);

		t->counts->uv_mode[mi->mode][m]++;
		mi->uv_mode = (uint8_t)m;
	}
	mi->interp_filter = SWITCHABLE_FILTERS;
	mi->ref_frame[0] = INTRA_FRAME;
	mi->ref_frame[1] = NO_REF_FRAME;
}

/* the above / left block's mode next to 4x4 block b (keyframes: the modes' context) */
static int above_mode(const vp9_mi *cur, const vp9_nb *a, int b)
{
	if (b == 0 || b == 1) {
		if (!a || IS_INTER(a))
			return DC_PRED;
		return a->sb_type < BLOCK_8X8 ? a->u.bmode[b + 2] : a->mode;
	}
	return cur->bmode[b - 2];
}

static int left_mode(const vp9_mi *cur, const vp9_nb *l, int b)
{
	if (b == 0 || b == 2) {
		if (!l || IS_INTER(l))
			return DC_PRED;
		return l->sb_type < BLOCK_8X8 ? l->u.bmode[b + 1] : l->mode;
	}
	return cur->bmode[b - 1];
}

static VP9_ALWAYS_INLINE int read_kf_y_mode(tile_ctx *t, vp9_bool *r, int b)
{
	return read_intra_mode_sym(r, vp9_kf_y_mode_prob[above_mode(&t->mi, t->above, b)][left_mode(&t->mi, t->left, b)]);
}

/* 0: corrupt */
static VP9_ALWAYS_INLINE int read_mode_info(tile_ctx *t, vp9_bool *r, int x_mis, int y_mis)
{
	const vp9_header *h = &t->p->h;
	vp9_mi *mi = &t->mi;
	int w, y;

	if (h->frame_type == KEY_FRAME || h->intra_only) {
		mi->segment_id = (uint8_t)read_intra_segment_id(t, r, x_mis, y_mis);
		mi->skip = (uint8_t)read_skip(t, r);
		mi->tx_size = (uint8_t)read_tx_size(t, r, 1);
		mi->ref_frame[0] = INTRA_FRAME;
		mi->ref_frame[1] = NO_REF_FRAME;
		mi->interp_filter = SWITCHABLE_FILTERS;
		switch (mi->sb_type) {
		case BLOCK_4X4:
			for (w = 0; w < 4; w++)
				mi->bmode[w] = (uint8_t)read_kf_y_mode(t, r, w);
			mi->mode = mi->bmode[3];
			break;
		case BLOCK_4X8:
			mi->bmode[0] = mi->bmode[2] = (uint8_t)read_kf_y_mode(t, r, 0);
			mi->bmode[1] = mi->bmode[3] = mi->mode = (uint8_t)read_kf_y_mode(t, r, 1);
			break;
		case BLOCK_8X4:
			mi->bmode[0] = mi->bmode[1] = (uint8_t)read_kf_y_mode(t, r, 0);
			mi->bmode[2] = mi->bmode[3] = mi->mode = (uint8_t)read_kf_y_mode(t, r, 2);
			break;
		default:
			mi->mode = (uint8_t)read_kf_y_mode(t, r, 0);
		}
		mi->uv_mode = (uint8_t)read_intra_mode_sym(r, vp9_kf_uv_mode_prob[mi->mode]);
		return 1;
	}
	{
		const uint32_t e0 = VP9_DIAG ? VP9_TICKS() : 0;
		uint32_t e1, e2;
		int inter;

		mi->segment_id = (uint8_t)read_inter_segment_id(t, r, x_mis, y_mis);
		mi->skip = (uint8_t)read_skip(t, r);
		if (h->seg_enabled && h->seg_feature_enabled[mi->segment_id][SEG_LVL_REF_FRAME]) {
			inter = h->seg_feature_data[mi->segment_id][SEG_LVL_REF_FRAME] != INTRA_FRAME;
		} else {
			const int ctx = ctx_intra_inter(t);

			inter = vp9_read_m(r, t->p->fc.intra_inter_prob[ctx]);
			t->counts->intra_inter[ctx][inter]++;
		}
		mi->tx_size = (uint8_t)read_tx_size(t, r, !mi->skip || !inter);
		e1 = VP9_DIAG ? VP9_TICKS() : 0;
		DG(1, tk_modes, e0, e1);             /* segment, skip, intra / inter, transform size */
		if (inter) {
			if (!read_inter_block_mode_info(t, r))
				return 0;
		} else {
			read_intra_modes_inter_frame(t, r);
		}
		e2 = VP9_DIAG ? VP9_TICKS() : 0;
		if (!inter)
			DG(2, tk_rest, e1, e2);          /* intra blocks of inter frames ... */
		/* this frame's vectors for the next frame's candidate search: one quadword per 8x8 (the SPU stores them with
		   the window, at the end of decode_block) */
#ifndef VP9_SPU
		{
			vp9_mvref m;

			memset(&m, 0, sizeof(m));
			m.ref_frame[0] = mi->ref_frame[0];
			m.ref_frame[1] = mi->ref_frame[1];
			m.mv[0] = mi->mv[0];
			m.mv[1] = mi->mv[1];
			for (y = 0; y < y_mis; y++)
				for (w = 0; w < x_mis; w++)
					*VP9_CUR_MV(t->p, t->mi_row + y, t->mi_col + w) = m;
		}
#else
		(void)y;
#endif
		DG(2, tk_rest, e2, VP9_TICKS());     /* ... and the vectors stored for the next frame */
	}
	return 1;
}

/* -- coefficients -- */

/* one transform block; its non-zero coefficients go to out as (position, value) pairs. Returns the eob. */
/* VP9_KEEP(x): x is computed here, not later (the compiler would move a value that only one branch uses into that
   branch - behind the decision it was meant to be ready for) */
#if defined(__GNUC__)
#define VP9_KEEP(x) __asm__("" : "+r"(x))
#else
#define VP9_KEEP(x) ((void)0)
#endif

/* The probabilities the coefficient reader works with: p->fc.coef_probs with a word per (band, context) - node 0 in
   bits 31..24, node 1 in 23..16, node 2 in 15..8 - so one aligned load brings all three. Made once a frame. */
_Static_assert(offsetof(vp9_counts, coef) % 16 == 0, "a (band, context)'s four counts are one aligned quadword");

static void expand_coef_probs(vp9_parser *p)
{
	const uint8_t *src = (const uint8_t *)p->fc.coef_probs;
	uint32_t *dst = (uint32_t *)p->xprobs;
	int i;

	for (i = 0; i < TX_SIZES * PLANE_TYPES * REF_TYPES * COEF_BANDS * COEFF_CONTEXTS; i++)
		dst[i] = (uint32_t)src[3 * i] << 24 | (uint32_t)src[3 * i + 1] << 16 | (uint32_t)src[3 * i + 2] << 8;
}

/* One transform block's coefficients: (position, value) pairs to `out`, the number of pairs to *nnz; returns the eob.

   What a decision costs on the SPU is less the arithmetic (25 cycles from one range to the next) than what has to
   come out of memory before it: the context of a position is half the sum of two earlier tokens, and its
   probabilities lie where band and context point. So the reader is built to have that ready early:
   - the token cache (p->token_cache) is kept in scan order and holds 2 * the token's class, a word each (a word
     comes out of a quadword with one rotate, a byte needs two instructions more). It is all zero between blocks:
     only tokens that are not zero are stored, and the block's end clears what it wrote.
   - ahead of the decisions of position c, the reader has looked up position c + 1 (nbx: both neighbours and the
     band in one word) and loaded its probabilities as they are if c's token is zero - c's cache entry is still
     zero, so that sum is the right one - and the places of c + 2's neighbours. A run of zeros then costs little
     more than its decisions.
   - if c's token is not zero, the same sum is corrected by the token (nbx says whether c is one of c + 1's
     neighbours, once or twice): no second look into the cache. The state for c + 1 is made right then, before
     c's sign is read.
   Since leaf 2.2.2 of fps-umsetzung (results/fps-plan-2026-11-25/2-entropie.md, M2.2, M2.3, M2.5):
   - position 0's EOB check comes first, with nothing but its probabilities: a block without coefficients (yt_fw4k:
     110934 of 206411 a frame) ends there, before the look-ups and loads the others need.
   - one refill check for a token that is not zero, in front of its ONE decision, makes sure of 8 bits (bool_need):
     the ONE decision moves by at most 7, the sign by at most 1, so the sign and the next EOB check read without one.
     The SPU issues in order and a branch ends what the compiler may interleave: the sign's refill check used to end
     the block of c + 1's look-ups, and the sign began some 48 cycles after the range it needs was there. Now the
     sign, the look-ups and the EOB check after them are one stretch of code.
   - the loop is laid out the way it mostly goes (M2.3): "more" of the EOB check, "not zero" of the first zero check
     after it and ONE fall through; a run of zeros is a loop of its own, closed by the next position's zero check,
     so the look-ups of a position and its zero check are one stretch of code too. The decisions that end those
     stretches (the EOB check, the zero check) are computed before the branch in front of them (the block's end, the
     refill check): their split needs nothing but the range.
   cnt: the frame's counts are needed (backward adaptation). YouTube's streams never adapt
   (frame_parallel_decoding_mode), their frames go through the copy of this function without the counting.
   Where that copy counts (3.80): never in front of a decision. The SPU issues in order, and a count is a chain of
   load, add and store (the EOB count's 16 cycles: load, rotate, add, insert, store) - in front of a decision, or in
   the block that ends with the next decision's refill check, the decision waits for it when that chain is the
   block's longest (3.79: EOB check 80 instead of 53 cycles, results/fps-plan-2026-11-25/2-entropie.md, M2.1). So
   the counts go where loads are waited for anyway:
   - EOB checks: the one of position 0 behind its decision; the one of position c + 1 among the look-ups behind c's
     token that is not zero (that EOB check follows unless c + 1 is max_eob);
   - zero tokens: behind the look-ups of the next position (their loads before the count's store).
   The counts are sums, so the totals are the same as counting in front of each decision. */
static VP9_ALWAYS_INLINE int decode_coefs(tile_ctx *t, vp9_bool *r, int plane_type, int ref, int tx_size, int tx_type, const int16_t *dq, int ctx,
                        uint16_t *out, int *nnz, unsigned *range, const int cnt)
{
	vp9_parser *const ps = t->p;
	const uint32_t *const pbase = ps->xprobs[tx_size][plane_type][ref];
	uint32_t (*const coef_counts)[UNCONSTRAINED_NODES + 1] = t->counts->coef[tx_size][plane_type][ref][0];
	uint32_t *const eob_counts = t->counts->eob_branch[tx_size][plane_type][ref][0];
	/* COEF_COUNT(q, k, inc): token k at the position whose probabilities q points at */
#ifdef VP9_SPU
	/* a count is one of four words of a 16-byte aligned quadword: load, add one of these, store */
	const vec_uint4 inc_zero = { 1, 0, 0, 0 }, inc_one = { 0, 1, 0, 0 }, inc_two = { 0, 0, 1, 0 }, inc_eob = { 0, 0, 0, 1 };
#define COEF_COUNT(q, k, inc) do { vec_uint4 *cq_ = (vec_uint4 *)coef_counts[(q) - pbase]; *cq_ = spu_add(*cq_, inc); } while (0)
#else
#define COEF_COUNT(q, k, inc) (coef_counts[(q) - pbase][k]++)
#endif
	const uint32_t *pr = pbase + ctx;       /* position 0: band 0, the context from the blocks above and to the left */
	uint32_t w = *pr;

	/* position 0's EOB check: a block without coefficients ends here */
	if (!vp9_read_e(r, (int)(w >> 24), 1)) {
		if (cnt) {
			eob_counts[ctx]++;
			COEF_COUNT(pr, 3, inc_eob);          /* EOB_MODEL_TOKEN */
		}
		*nnz = 0;
		return 0;
	}
	{
		const int max_eob = 16 << (tx_size << 1);
		const uintptr_t pb2 = (uintptr_t)pbase + 2;         /* + 2: the sum's rounding, see below */
		const int16_t *const scan = scans[tx_size][tx_type];
		const uint32_t *const nx = nbxs[tx_size][tx_type];
		uint32_t *const cache = ps->token_cache;
		const uint8_t *const cb = (const uint8_t *)cache;
		const int dq_shift = tx_size == TX_32X32;
		const int dq0 = dq[0], dq1 = dq[1];     /* loaded once: the cache's byte stores could be stores to dq for all the compiler knows */
		int c = 0, n = 0;
		unsigned cr = 0;                        /* coefficients outside int16, for *range */
		/* What is kept ready for position c, ahead of its decisions:
		     w        c's probabilities (pr points at them)
		     e, bs    the table word of c + 1 and its context sum while c's token counts as zero: 2 * (class a + class
		              b) + 2 on top of the band's offset - without its low two bits that is 4 * ((1 + a + b) >> 1), the
		              context's byte offset
		     prn, wn  c + 1's probabilities for that case
		     e2       the table word of c + 2; na, nb: where its neighbours lie in the cache
		   Position 0: the cache is all zero, so c + 1's sum is its band alone. */
		uint32_t e = nx[1], e2 = nx[2];
		uintptr_t bs = pb2 + (e & 0xF8);
		const uint32_t *prn = (const uint32_t *)(bs & ~(uintptr_t)3);
		uint32_t wn = *prn;
		const uint32_t *na = (const uint32_t *)(cb + (e2 >> 20)), *nb = (const uint32_t *)(cb + ((e2 >> 8) & 0xFFC));
		uint32_t zp = (w >> 16) & 0xFF;         /* c's zero check probability, made where w is loaded (entropie-2) */

		if (cnt)
			eob_counts[ctx]++;              /* position 0's EOB check, behind the loads above */
		for (;;) {
			uint32_t tok2, zs, zb, es, eb, op;
			int val, v, sh, dqv;

			/* position c's zero check, the first after an EOB check: its split before the refill check (the range
			   is all it needs), the comparison behind it */
			zs = 1 + (mul16(r->range - 1, zp) >> 8);
			zb = zs << 24;
			bool_need(r, 0);
			if (__builtin_expect(r->value >= zb, 1)) {
				/* not zero (the more frequent outcome of this check): straight on below */
			} else {
				/* a run of zeros. Each turn takes the zero, moves one position on and computes the next zero check,
				   whose branch closes the loop: the look-ups of the next position and that decision are one stretch
				   of code, and the block's end and the refill share one rare branch */
				do {
					const uint32_t *pz;
					uint32_t zn;
					uintptr_t bsn;

					sh = __builtin_clz(zs) - 24;     /* the zero: range = split */
					r->range = zs << sh;
					r->value <<= sh;
					r->count -= sh;
					/* in front of the rare branch below (entropie-2; the SPU issues in order, behind it both chains
					   began late): the next position's zero split - it needs the range and wn (loaded a position
					   ahead) only, the refill changes neither - and the cache loads for the position after it */
					zn = 1 + (mul16(r->range - 1, (wn >> 16) & 0xFF) >> 8);
					bsn = pb2 + (e2 & 0xF8) + *na + *nb;
					VP9_KEEP(zn);
					VP9_KEEP(bsn);
					if ((++c >= max_eob) | (r->count < 0)) {
						if (c >= max_eob) {
							if (cnt)
								COEF_COUNT(pr, ZERO_TOKEN, inc_zero);
							goto done;
						}
						bool_fill(r);
					}
					pz = pr;
					pr = prn;
					w = wn;
					/* the same one position on. Its neighbours' places were looked up a position ahead, so
					   between two decisions of a run of zeros lie two loads from the cache and one of the
					   probabilities */
					e = e2;
					bs = bsn;
					prn = (const uint32_t *)(bs & ~(uintptr_t)3);
					wn = *prn;
					VP9_KEEP(wn);                   /* (in front of the loop's branch: GCC moved it behind) */
					e2 = nx[c + 2];
					na = (const uint32_t *)(cb + (e2 >> 20));
					nb = (const uint32_t *)(cb + ((e2 >> 8) & 0xFFC));
					if (cnt)
						COEF_COUNT(pz, ZERO_TOKEN, inc_zero);    /* behind the loads: they need not wait for its store */
					zs = zn;
					zb = zs << 24;
				} while (r->value < zb);
			}
			/* not zero: range - split, value - split */
			{
				const uint32_t rg = r->range - zs;

				sh = __builtin_clz(rg) - 24;
				r->range = rg << sh;
				r->value = (r->value - zb) << sh;
				r->count -= sh;
			}
			/* the ONE decision's probability ahead of the refill check below (entropie-2: behind it, its two
			   instructions came after the range was there) */
			op = (w >> 8) & 0xFF;
			VP9_KEEP(op);
			/* 8 bits for the ONE decision, the sign and the next EOB check (see bool_need) */
			bool_need(r, 8);
			dqv = c ? dq1 : dq0;            /* (made here: a value carried through the run of zeros cost a copy on its way out) */
			if (vp9_read_e_nf(r, (int)op, 0)) {
				const uint8_t *p = vp9_pareto8_full[op - 1];

				if (cnt)
					COEF_COUNT(pr, TWO_TOKEN, inc_two);
				if (vp9_read_e_f(r, p[0], 0)) {
					if (vp9_read_e_f(r, p[3], 0)) {
						tok2 = 10;
						if (vp9_read_e_f(r, p[5], 0)) {
							int i, b = 0;

							if (vp9_read_e_f(r, p[7], 0)) {
								for (i = 0; i < 14; i++)
									b = b << 1 | vp9_read_m_f(r, vp9_cat6_prob[i]);
								val = 67 + b;
							} else {
								for (i = 0; i < 5; i++)
									b = b << 1 | vp9_read_m_f(r, vp9_cat5_prob[i]);
								val = 35 + b;
							}
						} else if (vp9_read_e_f(r, p[6], 0)) {
							int i, b = 0;

							for (i = 0; i < 4; i++)
								b = b << 1 | vp9_read_m_f(r, vp9_cat4_prob[i]);
							val = 19 + b;
						} else {
							int i, b = 0;

							for (i = 0; i < 3; i++)
								b = b << 1 | vp9_read_m_f(r, vp9_cat3_prob[i]);
							val = 11 + b;
						}
					} else {
						tok2 = 8;
						if (vp9_read_e_f(r, p[4], 0)) {
							const int hi = vp9_read_m_f(r, vp9_cat2_prob[0]);    /* (the order of the reads in two statements) */

							val = 7 + (hi << 1 | vp9_read_m_f(r, vp9_cat2_prob[1]));
						} else {
							val = 5 + vp9_read_m_f(r, vp9_cat1_prob[0]);
						}
					}
					v = (val * dqv) >> dq_shift;
				} else if (vp9_read_e_f(r, p[1], 0)) {
					tok2 = 6;
					v = ((3 + vp9_read_m_f(r, p[2])) * dqv) >> dq_shift;
				} else {
					tok2 = 4;
					v = (2 * dqv) >> dq_shift;
				}
			} else {
				if (cnt)
					COEF_COUNT(pr, ONE_TOKEN, inc_one);
				tok2 = 2;
				v = dqv >> dq_shift;
			}
			/* the sign and the next EOB check: after ONE (bool_need(r, 8) above) there are 7 bits at least, after the
			   tokens above ONE the refill may be due. Here rather than at the end of those (entropie-2): there it
			   was the branch back to this code, taken unhinted, 18 cycles a token above ONE */
			bool_need(r, 1);
			cache[c] = tok2;
			/* All of position c + 1's state now: these look-ups run beside the sign and the next decision instead of
			   in front of them. c's token in the sum that was made without it: 0, 1 or 2 times */
			pr = (const uint32_t *)((bs + mul16(tok2, e & 3)) & ~(uintptr_t)3);
			w = *pr;
			zp = (w >> 16) & 0xFF;
			e = e2;
			bs = pb2 + (e & 0xF8) + *na + *nb;
			prn = (const uint32_t *)(bs & ~(uintptr_t)3);
			wn = *prn;
			e2 = nx[c + 3];
			na = (const uint32_t *)(cb + (e2 >> 20));
			nb = (const uint32_t *)(cb + ((e2 >> 8) & 0xFFC));
			if (cnt)
				eob_counts[pr - pbase] += c + 1 < max_eob;   /* position c + 1's EOB check, if there is one */
			{
				const int s = vp9_read_bit_m_nf(r);

				VP9_KEEP(r->value);             /* the sign's value now: the next EOB check waits for it (entropie-2:
				                                   behind the pins below, as before, it came 17 cycles late in a build) */
				v = (v ^ -s) + s;               /* s ? -v : v, without a branch */
			}
			VP9_KEEP(w);
			VP9_KEEP(zp);
			VP9_KEEP(wn);
			VP9_KEEP(na);
			VP9_KEEP(nb);
			cr += (uint32_t)(v + 32768) > 65535u;
			out[2 * n] = (uint16_t)scan[c];
			out[2 * n + 1] = (uint16_t)v;
			n++;
			/* position c + 1's EOB check, computed before it is known whether there is one (no refill check: the
			   one in front of the ONE decision covers it); taken behind the block's end */
			es = 1 + (mul16(r->range - 1, w >> 24) >> 8);
			eb = es << 24;
			VP9_KEEP(es);
			VP9_KEEP(eb);
			if (++c >= max_eob)
				break;
			if (__builtin_expect(r->value >= eb, 1)) {
				const uint32_t rg = r->range - es;       /* more */

				sh = __builtin_clz(rg) - 24;
				r->range = rg << sh;
				r->value = (r->value - eb) << sh;
				r->count -= sh;
			} else {
				sh = __builtin_clz(es) - 24;             /* the block's end */
				r->range = es << sh;
				r->value <<= sh;
				r->count -= sh;
				if (cnt)
					COEF_COUNT(pr, 3, inc_eob);      /* EOB_MODEL_TOKEN */
				break;
			}
		}
done:
		/* the cache is zero again for the next block: tokens were stored below c only (c is 1 or more here). 4 words
		   a quadword; most blocks end within the first four (yt_elden 78 %, yt_forest4k 86 %, yt_fw4k 97 % of the
		   blocks with coefficients), which are cleared without a branch. (With two quadwords before the loop, as up to
		   entropie-2, its guard was a taken branch for the blocks ending within 8 and its exit a missed hint for the
		   others: 18 cycles every block.) */
		{
#ifdef VP9_SPU
			vec_uint4 *const cq = (vec_uint4 *)cache;
			int i;

			cq[0] = cq[1] = cq[2] = cq[3] = spu_splats(0u);
			if (__builtin_expect(c > 16, 0))
				for (i = 16; i < c; i += 4)
					cq[i >> 2] = spu_splats(0u);
#else
			memset(cache, 0, (size_t)((c + 3) & ~3) * sizeof(*cache));
#endif
		}
		*range += cr;
		*nnz = n;
		return c;
	}
#undef COEF_COUNT
}

/* the block's transform blocks, all planes, straight into the records; returns the sum of the eobs.
   On the SPU (since potenzial-2026-11-28, measure 1) a plane's context bytes are read once and written once: the block's
   above and left bytes (0 or 1 each) lie in one quadword each - the block's run of them starts at a multiple of its
   length, at most 16 - and between them they are two bit masks in registers, bit 15 - i for the block's 4x4 column (row)
   i. The transform blocks' context and its update are then a few register operations instead of a quadword load per
   context and a read-modify-write per update, and the update of one transform block no longer stands between the
   loads of the next. The records' write position stays in a register (ow) through the block as well. */
static VP9_ALWAYS_INLINE int read_tokens(tile_ctx *t, vp9_bool *r, const int cnt)
{
	vp9_parser *p = t->p;
	const vp9_header *h = &p->h;
	const vp9_mi *mi = &t->mi;
	const int ref = IS_INTER(mi), bsize = mi->sb_type;
	int plane, eobtotal = 0;
	uint32_t txb = 0, coefs = 0;            /* for t->tx_blocks, t->coefs and t->coef_range: added once a block */
	unsigned range = 0;
	uint8_t *ow = p->ow;                    /* p->ow, in a register (VP9_OUT_ROOM_AT); back into p->ow at the end */

	for (plane = 0; plane < 3; plane++) {
		const int ss = plane ? 1 : 0;
		const int tx_size = plane ? (bsize < BLOCK_8X8 ? TX_4X4 : MIN(mi->tx_size, max_txsize[uv_bsize[bsize]])) : mi->tx_size;
		const int n4_w = (t->bw << 1) >> ss, n4_h = (t->bh << 1) >> ss, step = 1 << tx_size;
		const int max_w = n4_w + (t->to_right >= 0 ? 0 : t->to_right >> (5 + ss));
		const int max_h = n4_h + (t->to_bottom >= 0 ? 0 : t->to_bottom >> (5 + ss));
		uint8_t *above = p->above_nz[plane] + (((t->mi_col - p->ccol) * 2) >> ss);
		uint8_t *left = t->left_nz[plane] + (((t->mi_row * 2) & 15) >> ss);
		const int16_t *dq = plane ? h->uv_dequant[h->seg_enabled ? mi->segment_id : 0] : h->y_dequant[h->seg_enabled ? mi->segment_id : 0];
		int row, col;
#ifdef VP9_SPU
		/* am, lm: the quadwords' bytes' low bits (gbb: bit 15 - k is byte k), moved so that bit 15 is the block's first
		   byte (bits above 15: the bytes before it, kept as they are). s0: one transform block's run (step bits from bit
		   15), sa / sl: that run at the transform block's column / row. va, vl: the 4x4 columns / rows inside the frame
		   (max_w, max_h: 1..16) - outside them an update writes 0, as ctx_set_vis did */
		vec_uchar16 *const aq = ctx_q(above), *const lq = ctx_q(left);
		const uint32_t ao = (uint32_t)(uintptr_t)above & 15, lo = (uint32_t)(uintptr_t)left & 15;
		const uint32_t s0 = (0xFFFFu << (16 - step)) & 0xFFFFu;
		const uint32_t va = (0xFFFFu << (16 - max_w)) & 0xFFFFu, vl = (0xFFFFu << (16 - max_h)) & 0xFFFFu;
		uint32_t am = spu_extract(spu_gather(*aq), 0) << ao, lm = spu_extract(spu_gather(*lq), 0) << lo, sl = s0;
#endif

		for (row = 0; row < max_h; row += step) {
#ifdef VP9_SPU
			uint32_t sa = s0;
#endif
			for (col = 0; col < max_w; col += step) {
				int tx_type = DCT_DCT, ctx, eob, nnz = 0;
#ifndef VP9_SPU
				int i;
#endif
				uint16_t *q;

				if (!plane && !ref && !h->lossless && tx_size < TX_32X32) {
					const int mode = bsize < BLOCK_8X8 ? mi->bmode[(row << 1) + col] : mi->mode;

					tx_type = intra_mode_to_tx_type[mode];
				}
#ifdef VP9_SPU
				ctx = ((am & sa) != 0) + ((lm & sl) != 0);   /* = ctx_any(above + col, step) + ctx_any(left + row, step) */
#else
				ctx = 0;
				for (i = 0; i < step; i++)
					ctx |= above[col + i];
				ctx = !!ctx;
				{
					int lc = 0;

					for (i = 0; i < step; i++)
						lc |= left[row + i];
					ctx += !!lc;
				}
#endif
				VP9_OUT_ROOM_AT(p, ow, 4 + 4 * (16u << (tx_size << 1)));
				q = (uint16_t *)ow;
#ifdef VP9_COEF_TICKS                        /* a diagnostic build: "the rest" is the time inside decode_coefs */
				{
					const uint32_t ct0 = VP9_TICKS();

					eob = decode_coefs(t, r, plane > 0, ref, tx_size, tx_type, dq, ctx, q + 2, &nnz, &range, cnt);
					t->tk_rest += ct0 - VP9_TICKS();
				}
#else
				eob = decode_coefs(t, r, plane > 0, ref, tx_size, tx_type, dq, ctx, q + 2, &nnz, &range, cnt);
#endif
#ifdef VP9_SPU
				{
					const uint32_t nzm = 0u - (uint32_t)(eob > 0);    /* = ctx_set_vis(above + col, step, ..., eob > 0), left alike */

					am = (am & ~sa) | (sa & va & nzm);
					lm = (lm & ~sl) | (sl & vl & nzm);
				}
				sa >>= step;
#else
				for (i = 0; i < step; i++) {
					above[col + i] = (uint8_t)((eob > 0) && (col + i < max_w));
					left[row + i] = (uint8_t)((eob > 0) && (row + i < max_h));
				}
#endif
				eobtotal += eob;
				txb++;
				coefs += (uint32_t)nnz;
				q[0] = (uint16_t)eob;
				if (eob > 0) {
					q[1] = (uint16_t)nnz;
					ow += 4 + 4 * (size_t)nnz;
				} else {
					ow += 2;
				}
			}
#ifdef VP9_SPU
			sl >>= step;
#endif
		}
#ifdef VP9_SPU
		/* back to the quadwords: the bytes the visited transform blocks cover - their columns (rows) from 0 to max_w
		   (max_h) rounded up to a whole transform block, as ctx_set_vis wrote them; the others as they were */
		{
			const uint32_t wa = (uint32_t)(((max_w + step - 1) >> tx_size) << tx_size), wl = (uint32_t)(((max_h + step - 1) >> tx_size) << tx_size);
			const vec_uchar16 one = spu_splats((uint8_t)1);

			*aq = spu_sel(*aq, spu_and(spu_maskb((unsigned short)(am >> ao)), one), spu_maskb((unsigned short)(((0xFFFFu << (16 - wa)) & 0xFFFFu) >> ao)));
			*lq = spu_sel(*lq, spu_and(spu_maskb((unsigned short)(lm >> lo)), one), spu_maskb((unsigned short)(((0xFFFFu << (16 - wl)) & 0xFFFFu) >> lo)));
		}
#endif
	}
	p->ow = ow;
	t->tx_blocks += txb;
	t->coefs += coefs;
	t->coef_range += (int)range;
	return eobtotal;
}

#ifdef VP9_SPU
/* the counting token reader as a function of its own on the SPU (entropie-5): inlined into the superblock walker
   (decode_sbs), its transform block loop lost registers to the walk and kept more of its values on the stack (Elden in
   the SPU emulator: twice the stack loads and stores of 0.4.11's read_tokens). A call saves and restores about 45
   registers: that pays where blocks have many tokens - Elden, the 4K fireworks and forest, the high bit rates, whose
   frames adapt and count - not where they have few (the copy without counts as a function: yt_blizzard +2 %). The
   copy without counts (streams that do not adapt) stays inline. The decoder's state goes in and comes back by
   value, in registers */
typedef struct {
	vp9_bool b;
	int eobtotal;
} tok_result;

static VP9_NOINLINE tok_result read_tokens_fv1(tile_ctx *t, vp9_bool b)
{
	tok_result s;

	s.eobtotal = read_tokens(t, &b, 1);
	s.b = b;
	return s;
}

static VP9_ALWAYS_INLINE int read_tokens_fn1(tile_ctx *t, vp9_bool *r)
{
	const tok_result s = read_tokens_fv1(t, *r);

	*r = s.b;
	return s.eobtotal;
}

#endif

/* -- blocks, superblocks -- */

/* 16 bytes of records at a 16-byte boundary, given as 4 words (high half first in the record stream) */
static VP9_ALWAYS_INLINE void put_quad(uint8_t *at, uint32_t a, uint32_t b, uint32_t c, uint32_t d)
{
#ifdef VP9_SPU
	*(vec_uint4 *)at = (vec_uint4){ a, b, c, d };
#else
	uint16_t *w = (uint16_t *)at;

	w[0] = (uint16_t)(a >> 16);
	w[1] = (uint16_t)a;
	w[2] = (uint16_t)(b >> 16);
	w[3] = (uint16_t)b;
	w[4] = (uint16_t)(c >> 16);
	w[5] = (uint16_t)c;
	w[6] = (uint16_t)(d >> 16);
	w[7] = (uint16_t)d;
#endif
}

static VP9_ALWAYS_INLINE uint32_t mv_word(vp9_int_mv m)
{
	return (uint32_t)(uint16_t)m.as_mv.row << 16 | (uint16_t)m.as_mv.col;
}

/* zeros up to the next 16-byte boundary */
static VP9_ALWAYS_INLINE void pad16(vp9_parser *p)
{
#ifdef VP9_SPU
	const uint32_t off = (uint32_t)(uintptr_t)p->ow & 15;

	if (off) {
		vec_uchar16 *q = (vec_uchar16 *)((uintptr_t)p->ow & ~(uintptr_t)15);

		*q = spu_and(*q, spu_maskb((unsigned short)(0xFFFFu << (16 - off))));
		p->ow += 16 - off;
	}
#else
	while ((uintptr_t)p->ow & 15)
		*p->ow++ = 0;
#endif
}

/* one block: mode info, its record, its transform data, the window. r: the tile's decoder state, the caller's copy
   (decode_block on the Mac, the superblock walker on the SPU: entropie-5) */
static VP9_ALWAYS_INLINE int decode_block_in(tile_ctx *t, vp9_bool *r, int mi_row, int mi_col, int bsize, int bw, int bh)
{
	vp9_parser *p = t->p;
	const vp9_header *h = &p->h;
	const int x_mis = MIN(bw, h->mi_cols - mi_col), y_mis = MIN(bh, h->mi_rows - mi_row);
	vp9_mi *mi = &t->mi;
	int wi;                                 /* t->wi */
	const uint32_t tk0 = VP9_TICKS();
	uint32_t tk1, tk2;
	int x, y, inter, compound;

#ifdef VP9_SPU
	{
		vec_uint4 *m = (vec_uint4 *)mi;      /* 4 quadwords */

		m[0] = m[1] = m[2] = m[3] = spu_splats(0u);
	}
#else
	memset(mi, 0, sizeof(*mi));
#endif
	mi->sb_type = (uint8_t)bsize;
#ifdef __SPU__
	/* the block's place in tile_ctx as three quadword stores (entropie-5): eleven word stores were a load, a shuffle and
	   a store each, those into one quadword one after the other (the layout: _Static_assert at tile_ctx) */
	{
		const uint32_t am = 0u - (uint32_t)(mi_row != 0), lm = 0u - (uint32_t)(mi_col > t->mi_col_start);
		vec_uint4 *const tq = (vec_uint4 *)(void *)&t->mi_row;

		wi = VP9_WIN(mi_row - t->sb_row, mi_col - t->sb_col);
		tq[0] = (vec_uint4){ (uint32_t)mi_row, (uint32_t)mi_col, (uint32_t)bw, (uint32_t)bh };
		tq[1] = (vec_uint4){ (uint32_t)wi, (uint32_t)(-((mi_col * 8) * 8)), (uint32_t)(((h->mi_cols - bw - mi_col) * 8) * 8),
		                     (uint32_t)(-((mi_row * 8) * 8)) };
		tq[2] = (vec_uint4){ (uint32_t)(((h->mi_rows - bh - mi_row) * 8) * 8),
		                     (uint32_t)(uintptr_t)&p->win[wi - VP9_WIN_STRIDE] & am, (uint32_t)(uintptr_t)&p->win[wi - 1] & lm, 0 };
	}
#else
	t->mi_row = mi_row;
	t->mi_col = mi_col;
	t->bw = bw;
	t->bh = bh;
	t->wi = wi = VP9_WIN(mi_row - t->sb_row, mi_col - t->sb_col);
	t->to_top = -((mi_row * 8) * 8);
	t->to_bottom = ((h->mi_rows - bh - mi_row) * 8) * 8;
	t->to_left = -((mi_col * 8) * 8);
	t->to_right = ((h->mi_cols - bw - mi_col) * 8) * 8;
	t->above = mi_row ? &p->win[t->wi - VP9_WIN_STRIDE] : NULL;
	t->left = mi_col > t->mi_col_start ? &p->win[t->wi - 1] : NULL;
#endif
	if (!read_mode_info(t, r, x_mis, y_mis))
		return -1;
	tk1 = VP9_TICKS();
	inter = IS_INTER(mi);
	compound = HAS_SECOND(mi);
	/* the record: head and vectors (p->ow is 16-byte aligned here) */
	VP9_OUT_ROOM(p, 48);
	/* (the flags and the last word by arithmetic and a mask, not ?: - GCC made branches of those: entropie-5) */
	{
		const uint32_t im = 0u - (uint32_t)inter;   /* all ones: inter */

		put_quad(p->ow, (uint32_t)mi_row << 16 | (uint32_t)mi_col,
		         ((uint32_t)bsize << 8 | (uint32_t)(mi->skip == 0) * VP9_RB_COEFS | (uint32_t)inter * VP9_RB_INTER |
		          (uint32_t)compound * VP9_RB_COMPOUND) << 16 |
		             (uint32_t)(mi->tx_size << 8 | mi->interp_filter << 4 | mi->segment_id),
		         (uint32_t)(mi->mode << 8 | mi->uv_mode) << 16 | (uint32_t)((uint8_t)mi->ref_frame[0] << 8 | (uint8_t)mi->ref_frame[1]),
		         (mv_word(mi->mv[0]) & im) |
		             (((uint32_t)mi->bmode[0] << 24 | (uint32_t)mi->bmode[1] << 16 | (uint32_t)mi->bmode[2] << 8 | mi->bmode[3]) & ~im));
	}
	p->ow += 16;
	if (inter && bsize < BLOCK_8X8) {
		int ref;

		for (ref = 0; ref < 1 + compound; ref++, p->ow += 16)
			put_quad(p->ow, mv_word(mi->bmv[0][ref]), mv_word(mi->bmv[1][ref]), mv_word(mi->bmv[2][ref]), mv_word(mi->bmv[3][ref]));
	} else if (compound) {
		put_quad(p->ow, mv_word(mi->mv[1]), 0, 0, 0);
		p->ow += 16;
	}
	if (mi->skip) {
		int plane;

		for (plane = 0; plane < 3; plane++) {
			const int ss = plane ? 1 : 0;

#ifdef VP9_SPU
			ctx_set(p->above_nz[plane] + (((mi_col - p->ccol) * 2) >> ss), (bw << 1) >> ss, 0);
			ctx_set(t->left_nz[plane] + (((mi_row * 2) & 15) >> ss), (bh << 1) >> ss, 0);
#else
			memset(p->above_nz[plane] + (((mi_col - p->ccol) * 2) >> ss), 0, (size_t)((bw << 1) >> ss));
			memset(t->left_nz[plane] + (((mi_row * 2) & 15) >> ss), 0, (size_t)((bh << 1) >> ss));
#endif
		}
	} else {
		/* two copies of the token reader: with the counts a frame that adapts needs, and without */
#ifdef VP9_SPU
		const int eobtotal = p->count_enabled ? read_tokens_fn1(t, r)       /* (two lines: the two copies' debug lines differ) */
		                                      : read_tokens(t, r, 0);
#else
		const int eobtotal = p->count_enabled ? read_tokens(t, r, 1)        /* (two lines: the two copies' debug lines differ) */
		                                      : read_tokens(t, r, 0);
#endif

		if (inter && bsize >= BLOCK_8X8 && eobtotal == 0)
			mi->skip = 1;                   /* no residual: later contexts and the loop filter see a skipped block */
	}
	tk2 = VP9_TICKS();
	VP9_OUT_ROOM(p, 16);
	pad16(p);
	/* the window, for the blocks after this one */
#ifdef VP9_SPU
	/* ... and this frame's vectors for the next frame's candidate search (sb_cur, one quadword per 8x8; main.c sends
	   them after the superblock in inter frames, in the others nothing reads them). Both are cut out of mi's first
	   three quadwords by byte shuffles - the window entry is two quadwords, the vectors one - and stored for all of
	   the block's bw x bh 8x8s, a quadword at a time and without a loop for a single 8x8. (3.84 built them field by
	   field in memory, every byte a load, an insert and a store, and stored them in two loops over x_mis x y_mis:
	   about 330 cycles a block in yt_confetti.) bw x bh, not x_mis x y_mis: a block lies inside its superblock, so
	   the window and sb_cur have room for it, and the 8x8s past the frame's edge are never read - is_inside() keeps
	   every candidate inside the frame, sb_begin and sb_rows_out copy only those, and the next frame reads a block's
	   vectors at its top-left 8x8. */
	{
		const vec_uchar16 *mq = (const vec_uchar16 *)mi;
		const vec_uchar16 q0 = mq[0], q1 = mq[1], q2 = mq[2];
		const vec_uchar16 im = spu_splats((uint8_t)(inter ? 0 : 0xFF));   /* intra: all ones */
		const vec_uchar16 e0 = vp9_shuf(q1, spu_sel(q2, q0, im), spu_sel(NB_Q0_INTER, NB_Q0_INTRA, im));
		const vec_uchar16 e1 = vp9_shuf(q2, q0, spu_sel(NB_Q1_INTER, NB_Q1_INTRA, im));
		const vec_uchar16 mv = vp9_shuf(q0, q1, MVREF_Q);
		vec_uchar16 *w = (vec_uchar16 *)&p->win[wi], *v = (vec_uchar16 *)VP9_CUR_MV(p, mi_row, mi_col);
		/* the top-left 2 x 2 8x8s without a branch: those a block does not have (bw or bh 1) are its top-left 8x8 or
		   the one beside it again */
		const int dx = bw > 1, dy = bh > 1;
		vec_uchar16 *w1 = w + 2 * dx, *w2 = w + 2 * VP9_WIN_STRIDE * dy, *w3 = w2 + 2 * dx;
		vec_uchar16 *v1 = v + dx, *v2 = v + 8 * dy, *v3 = v2 + dx;

#define NB_PUT(k) (w[2 * (k)] = e0, w[2 * (k) + 1] = e1, v[k] = mv)
		w[0] = e0, w[1] = e1, v[0] = mv;
		w1[0] = e0, w1[1] = e1, v1[0] = mv;
		w2[0] = e0, w2[1] = e1, v2[0] = mv;
		w3[0] = e0, w3[1] = e1, v3[0] = mv;
		if (__builtin_expect((bw | bh) >= 4, 0)) {  /* 16x32 and up (bw, bh powers of 2; bw 2, 4 or 8): all of them */
			switch (bw) {
			case 2:
				for (y = 0; y < bh; y++, w += 2 * VP9_WIN_STRIDE, v += 8)
					NB_PUT(0), NB_PUT(1);
				break;
			case 4:
				for (y = 0; y < bh; y++, w += 2 * VP9_WIN_STRIDE, v += 8)
					NB_PUT(0), NB_PUT(1), NB_PUT(2), NB_PUT(3);
				break;
			default:
				for (y = 0; y < bh; y++, w += 2 * VP9_WIN_STRIDE, v += 8)
					NB_PUT(0), NB_PUT(1), NB_PUT(2), NB_PUT(3), NB_PUT(4), NB_PUT(5), NB_PUT(6), NB_PUT(7);
				break;
			}
		}
#undef NB_PUT
		(void)x;
	}
#else
	{
		vp9_nb e;

		memset(&e, 0, sizeof(e));
		e.mv[0] = mi->mv[0];
		e.mv[1] = mi->mv[1];
		if (inter) {
			e.u.bmv[0][0] = mi->bmv[1][0];
			e.u.bmv[0][1] = mi->bmv[1][1];
			e.u.bmv[1][0] = mi->bmv[2][0];
			e.u.bmv[1][1] = mi->bmv[2][1];
		} else {
			memcpy(e.u.bmode, mi->bmode, 4);
		}
		e.ref_frame[0] = mi->ref_frame[0];
		e.ref_frame[1] = mi->ref_frame[1];
		e.sb_type = mi->sb_type;
		e.mode = mi->mode;
		e.skip = mi->skip;
		e.tx_size = mi->tx_size;
		e.interp_filter = mi->interp_filter;
		e.seg_id_predicted = mi->seg_id_predicted;
		for (y = 0; y < y_mis; y++)
			for (x = 0; x < x_mis; x++)
				p->win[wi + y * VP9_WIN_STRIDE + x] = e;
	}
#endif
	t->blocks++;
	{
		const uint32_t tk3 = VP9_TICKS();

		if (!VP9_DIAG) {
			t->tk_modes += tk0 - tk1;        /* (the SPU's decrementer counts down) */
			t->tk_tokens += tk1 - tk2;
#ifndef VP9_COEF_TICKS
			t->tk_rest += tk2 - tk3;
#endif
		}
	}
	return 0;
}

#ifndef VP9_SPU
static int decode_block(tile_ctx *t, int mi_row, int mi_col, int bsize, int bw, int bh)
{
	vp9_bool br = t->r;                     /* the block's symbols with the decoder's state in registers */
	const int ret = decode_block_in(t, &br, mi_row, mi_col, bsize, bw, bh);

	t->r = br;
	return ret;
}
#endif

/* 3 or 8 window entries copied, written out (two quadword loads and stores each on the SPU): the loops over a few
   entries that 3.84 had cost a mispredicted branch at the end of each row, 18 cycles on the SPU - with the copies
   about 700 cycles a superblock */
#ifndef VP9_SPU
#define NB_COPY3(d, s) do { vp9_nb *d_ = (d); const vp9_nb *s_ = (s); d_[0] = s_[0]; d_[1] = s_[1]; d_[2] = s_[2]; } while (0)
#define NB_COPY8(d, s) do { vp9_nb *d_ = (d); const vp9_nb *s_ = (s); d_[0] = s_[0]; d_[1] = s_[1]; d_[2] = s_[2];   \
                            d_[3] = s_[3]; d_[4] = s_[4]; d_[5] = s_[5]; d_[6] = s_[6]; d_[7] = s_[7]; } while (0)
#else
/* the SPU: as quadwords, all of a copy's loads before its first store (entropie-5) - p->win and p->above3 may overlap
   as GCC sees them, so entry by entry each store waited for its load (6 cycles): sb_begin and sb_rows_out stalled
   more than half of their 0.8 M cycles a frame (Elden in the SPU emulator) */
#define NB_LD(k) const vec_uchar16 x##k = s_[k]
#define NB_ST(k) d_[k] = x##k
#define NB_COPY3(d, s) do { vec_uchar16 *d_ = (vec_uchar16 *)(d); const vec_uchar16 *s_ = (const vec_uchar16 *)(s);          \
                            NB_LD(0); NB_LD(1); NB_LD(2); NB_LD(3); NB_LD(4); NB_LD(5);                                   \
                            NB_ST(0); NB_ST(1); NB_ST(2); NB_ST(3); NB_ST(4); NB_ST(5); } while (0)
#define NB_COPY8(d, s) do { vec_uchar16 *d_ = (vec_uchar16 *)(d); const vec_uchar16 *s_ = (const vec_uchar16 *)(s);          \
                            NB_LD(0); NB_LD(1); NB_LD(2); NB_LD(3); NB_LD(4); NB_LD(5); NB_LD(6); NB_LD(7);               \
                            NB_LD(8); NB_LD(9); NB_LD(10); NB_LD(11); NB_LD(12); NB_LD(13); NB_LD(14); NB_LD(15);         \
                            NB_ST(0); NB_ST(1); NB_ST(2); NB_ST(3); NB_ST(4); NB_ST(5); NB_ST(6); NB_ST(7);               \
                            NB_ST(8); NB_ST(9); NB_ST(10); NB_ST(11); NB_ST(12); NB_ST(13); NB_ST(14); NB_ST(15); } while (0)
/* two rows' left columns at once (sb_begin): 12 loads, then 12 stores */
#define NB_COPY3X2(d, s, e, t) do { vec_uchar16 *d_ = (vec_uchar16 *)(d); const vec_uchar16 *s_ = (const vec_uchar16 *)(s);  \
                                    vec_uchar16 *e_ = (vec_uchar16 *)(e); const vec_uchar16 *t_ = (const vec_uchar16 *)(t);  \
                                    NB_LD(0); NB_LD(1); NB_LD(2); NB_LD(3); NB_LD(4); NB_LD(5);                           \
                                    const vec_uchar16 y0 = t_[0], y1 = t_[1], y2 = t_[2], y3 = t_[3], y4 = t_[4], y5 = t_[5]; \
                                    NB_ST(0); NB_ST(1); NB_ST(2); NB_ST(3); NB_ST(4); NB_ST(5);                           \
                                    e_[0] = y0; e_[1] = y1; e_[2] = y2; e_[3] = y3; e_[4] = y4; e_[5] = y5; } while (0)
_Static_assert(sizeof(vp9_nb) == 32, "NB_COPY*: two quadwords an entry");
#endif
_Static_assert(VP9_WIN_ROWS == 11 && VP9_WIN_STRIDE >= 11, "sb_begin: the window's rows 0..10, columns 0..10");

/* superblock column c0's last 3 rows (the window's rows 8..10) to above3, for the next superblock row */
static void sb_rows_out(vp9_parser *p, int c0)
{
	const int n = MIN(8, p->h.mi_cols - c0);
	int r, c;

	if (n == 8) {                           /* (all but a frame's last superblock column, when it is narrower) */
		NB_COPY8(&p->above3[0][c0 - p->ccol], &p->win[8 * VP9_WIN_STRIDE + 3]);
		NB_COPY8(&p->above3[1][c0 - p->ccol], &p->win[9 * VP9_WIN_STRIDE + 3]);
		NB_COPY8(&p->above3[2][c0 - p->ccol], &p->win[10 * VP9_WIN_STRIDE + 3]);
		return;
	}
	for (r = 0; r < 3; r++)
		for (c = 0; c < n; c++)
			p->above3[r][c0 + c - p->ccol] = p->win[(8 + r) * VP9_WIN_STRIDE + 3 + c];
}

/* the window of the superblock at (R, C): the 3 rows above it from above3 (columns C-3 .. C+7 of the tile), the left
   superblock's last 3 columns; then the left superblock's last rows go to above3 - only now, as this superblock read
   above3 up to 3 columns to its left */
static void sb_begin(vp9_parser *p, tile_ctx *t, int R, int C)
{
	int r, c;

	t->sb_row = R;
	t->sb_col = C;
	if (R > 0) {
		const int c0 = MAX(C - 3, t->mi_col_start), c1 = MIN(C + 8, t->mi_col_end), a = C - p->ccol;

		/* C and the tile's columns start at multiples of 8: c0 is C - 3, or C at the tile's left edge; c1 is C + 8
		   but in a frame's last superblock column when that is narrower */
		if (c1 == C + 8 && c0 == C - 3) {
			NB_COPY3(&p->win[0], &p->above3[0][a - 3]);
			NB_COPY8(&p->win[3], &p->above3[0][a]);
			NB_COPY3(&p->win[VP9_WIN_STRIDE], &p->above3[1][a - 3]);
			NB_COPY8(&p->win[VP9_WIN_STRIDE + 3], &p->above3[1][a]);
			NB_COPY3(&p->win[2 * VP9_WIN_STRIDE], &p->above3[2][a - 3]);
			NB_COPY8(&p->win[2 * VP9_WIN_STRIDE + 3], &p->above3[2][a]);
		} else if (c1 == C + 8 && c0 == C) {
			NB_COPY8(&p->win[3], &p->above3[0][a]);
			NB_COPY8(&p->win[VP9_WIN_STRIDE + 3], &p->above3[1][a]);
			NB_COPY8(&p->win[2 * VP9_WIN_STRIDE + 3], &p->above3[2][a]);
		} else {
			for (r = 0; r < 3; r++)
				for (c = c0; c < c1; c++)
					p->win[r * VP9_WIN_STRIDE + c - C + 3] = p->above3[r][c - p->ccol];
		}
	}
	if (C > t->mi_col_start) {
		vp9_nb *w = p->win;

#ifdef VP9_SPU
		NB_COPY3X2(&w[3 * VP9_WIN_STRIDE], &w[3 * VP9_WIN_STRIDE + 8], &w[4 * VP9_WIN_STRIDE], &w[4 * VP9_WIN_STRIDE + 8]);
		NB_COPY3X2(&w[5 * VP9_WIN_STRIDE], &w[5 * VP9_WIN_STRIDE + 8], &w[6 * VP9_WIN_STRIDE], &w[6 * VP9_WIN_STRIDE + 8]);
		NB_COPY3X2(&w[7 * VP9_WIN_STRIDE], &w[7 * VP9_WIN_STRIDE + 8], &w[8 * VP9_WIN_STRIDE], &w[8 * VP9_WIN_STRIDE + 8]);
		NB_COPY3X2(&w[9 * VP9_WIN_STRIDE], &w[9 * VP9_WIN_STRIDE + 8], &w[10 * VP9_WIN_STRIDE], &w[10 * VP9_WIN_STRIDE + 8]);
#else
		NB_COPY3(&w[3 * VP9_WIN_STRIDE], &w[3 * VP9_WIN_STRIDE + 8]);
		NB_COPY3(&w[4 * VP9_WIN_STRIDE], &w[4 * VP9_WIN_STRIDE + 8]);
		NB_COPY3(&w[5 * VP9_WIN_STRIDE], &w[5 * VP9_WIN_STRIDE + 8]);
		NB_COPY3(&w[6 * VP9_WIN_STRIDE], &w[6 * VP9_WIN_STRIDE + 8]);
		NB_COPY3(&w[7 * VP9_WIN_STRIDE], &w[7 * VP9_WIN_STRIDE + 8]);
		NB_COPY3(&w[8 * VP9_WIN_STRIDE], &w[8 * VP9_WIN_STRIDE + 8]);
		NB_COPY3(&w[9 * VP9_WIN_STRIDE], &w[9 * VP9_WIN_STRIDE + 8]);
		NB_COPY3(&w[10 * VP9_WIN_STRIDE], &w[10 * VP9_WIN_STRIDE + 8]);
#endif
		sb_rows_out(p, C - 8);
	}
}

#ifndef VP9_SPU
/* the partition tree of a superblock, recursively (the Mac and the PPU; the SPU walks it without recursion, see
   decode_sbs) */
static int decode_partition(tile_ctx *t, int mi_row, int mi_col, int bsize, int n8x8_l2)
{
	vp9_parser *p = t->p;
	const vp9_header *h = &p->h;
	const int num_8x8 = 1 << n8x8_l2, hbs = num_8x8 >> 1;
	const int has_rows = (mi_row + hbs) < h->mi_rows, has_cols = (mi_col + hbs) < h->mi_cols;
	const uint8_t *probs;
	int partition, subsize, ctx;

	if (mi_row >= h->mi_rows || mi_col >= h->mi_cols)
		return 0;
	ctx = ((t->left_partition[mi_row & 7] >> n8x8_l2) & 1) * 2 + ((p->above_partition[mi_col - p->ccol] >> n8x8_l2) & 1) + n8x8_l2 * PARTITION_PLOFFSET;
	probs = t->partition_probs + ctx * (PARTITION_TYPES - 1);
	if (has_rows && has_cols)
		partition = read_partition_sym(&t->r, probs);
	else if (!has_rows && has_cols)
		partition = vp9_read_m(&t->r, probs[1]) ? PARTITION_SPLIT : PARTITION_HORZ;
	else if (has_rows && !has_cols)
		partition = vp9_read_m(&t->r, probs[2]) ? PARTITION_SPLIT : PARTITION_VERT;
	else
		partition = PARTITION_SPLIT;
	t->counts->partition[ctx][partition]++;
	subsize = subsize_lookup[partition][bsize];
	if (!hbs) {
		if (decode_block(t, mi_row, mi_col, subsize, 1, 1) != 0)
			return -1;
	} else {
		switch (partition) {
		case PARTITION_NONE:
			if (decode_block(t, mi_row, mi_col, subsize, num_8x8, num_8x8) != 0)
				return -1;
			break;
		case PARTITION_HORZ:
			if (decode_block(t, mi_row, mi_col, subsize, num_8x8, hbs) != 0)
				return -1;
			if (has_rows && decode_block(t, mi_row + hbs, mi_col, subsize, num_8x8, hbs) != 0)
				return -1;
			break;
		case PARTITION_VERT:
			if (decode_block(t, mi_row, mi_col, subsize, hbs, num_8x8) != 0)
				return -1;
			if (has_cols && decode_block(t, mi_row, mi_col + hbs, subsize, hbs, num_8x8) != 0)
				return -1;
			break;
		default:
			if (decode_partition(t, mi_row, mi_col, subsize, n8x8_l2 - 1) != 0 ||
			    decode_partition(t, mi_row, mi_col + hbs, subsize, n8x8_l2 - 1) != 0 ||
			    decode_partition(t, mi_row + hbs, mi_col, subsize, n8x8_l2 - 1) != 0 ||
			    decode_partition(t, mi_row + hbs, mi_col + hbs, subsize, n8x8_l2 - 1) != 0)
				return -1;
			break;
		}
	}
	if (bsize >= BLOCK_8X8 && (bsize == BLOCK_8X8 || partition != PARTITION_SPLIT)) {
#ifdef VP9_SPU
		ctx_set(p->above_partition + mi_col - p->ccol, num_8x8, partition_ctx_above[subsize]);
		ctx_set(t->left_partition + (mi_row & 7), num_8x8, partition_ctx_left[subsize]);
#else
		memset(p->above_partition + mi_col - p->ccol, partition_ctx_above[subsize], (size_t)num_8x8);
		memset(t->left_partition + (mi_row & 7), partition_ctx_left[subsize], (size_t)num_8x8);
#endif
	}
	return 0;
}
#else
/* VP9_PBH(condition, p): as VP9_PB, for the SPU's own code, which tools/pb_profile.sh does not measure (the Mac's coverage
   build has no VP9_SPU): p comes from the Mac's measurement of the same condition in decode_partition / parse_tile, or
   from the SPU program's simulation on the Mac (entropie-5) */
#ifdef VP9_PB_BUILD
#define VP9_PBH(c, p) __builtin_expect_with_probability(!!(c), 1, (p))
#else
#define VP9_PBH(c, p) (c)
#endif

/* The tile's superblocks, each one's partition tree walked without recursion (entropie-5): 0.4.11's decode_partition
   called itself down to the 8x8s and decode_block for every block, about 365 cycles a block of calls, returns and
   register saves (decode_block saved and restored all 48 of the SPU's callee-saved registers, about 100 loads and
   stores a block) and the decoder's state through memory. Here every block goes through the one inlined decode_block_in
   in the loop, the decoder's state stays in this function's registers for the whole tile, and a superblock's nodes
   are visited in their decode order by their first 8x8 in z-order (z: bits 5, 3, 1 the row, 4, 2, 0 the column inside
   the superblock) and their size (l2: 2^l2 8x8s a side): a split goes down to its first child at the same z, any other
   node's end moves z on by its 4^l2 8x8s, and the next node is the largest one starting there - l2 = (trailing zeros
   of z) / 2 (a split's children are read in z-order: top-left, top-right, bottom-left, bottom-right).
   The partition contexts of a node are set right after its partition is read, not after its blocks as in
   decode_partition: only the partition reads use them, and none comes between. Returns -1, or the superblock row
   (mi_row) of a corrupt block. */
static VP9_NOINLINE int decode_sbs(vp9_parser *p, tile_ctx *t)
{
	const vp9_header *h = &p->h;
	vp9_bool br = t->r;
	/* the walk's state across a block in memory (volatile), not in registers: inside a block it is not needed, and in
	   registers it took them from decode_block_in's transform block loop, which then kept more of its own on the stack.
	   vw: the node's z | l2 << 6 | the offset of its second block (rows << 4 | columns, 0: none) << 8 */
	volatile int vR, vC, vlast;
	volatile uint32_t vw;

	for (vR = t->mi_row_start; vR < t->mi_row_end; vR += 8) {
		vlast = t->mi_col_start;
		memset(t->left_partition, 0, sizeof(t->left_partition));
		memset(t->left_nz, 0, sizeof(t->left_nz));
		for (vC = t->mi_col_start; vC < t->mi_col_end; vC += 8) {
			uint32_t z = 0;
			int l2 = 3;

			{
				const int R = vR, C = vC;

				sb_begin(p, t, R, C);
				VP9_SB_BEGIN(p, R, C, t->mi_col_start, t->mi_col_end, t->mi_row_end);
			}
			for (;;) {
				const int mi_row = t->sb_row + (int)(((z >> 3) & 4) | ((z >> 2) & 2) | ((z >> 1) & 1));
				const int mi_col = t->sb_col + (int)(((z >> 2) & 4) | ((z >> 1) & 2) | (z & 1));

				if (VP9_PBH(mi_row < h->mi_rows, 0.9925) && VP9_PBH(mi_col < h->mi_cols, 0.9995)) {
					const int num_8x8 = 1 << l2, hbs = num_8x8 >> 1;
					const int has_rows = (mi_row + hbs) < h->mi_rows, has_cols = (mi_col + hbs) < h->mi_cols;
					const int ctx = ((t->left_partition[mi_row & 7] >> l2) & 1) * 2 + ((p->above_partition[mi_col - p->ccol] >> l2) & 1) +
					                l2 * PARTITION_PLOFFSET;
					const uint8_t *probs = t->partition_probs + ctx * (PARTITION_TYPES - 1);
					int partition, subsize, bw, bh;
					uint32_t d = 0;

					if (VP9_PBH(has_rows, 0.9957) && VP9_PBH(has_cols, 0.9995))
						partition = read_partition_sym(&br, probs);
					else if (VP9_PBH(!has_rows, 0.9995) && VP9_PBH(has_cols, 0.9995))
						partition = vp9_read_m(&br, probs[1]) ? PARTITION_SPLIT : PARTITION_HORZ;
					else if (has_rows && !has_cols)
						partition = vp9_read_m(&br, probs[2]) ? PARTITION_SPLIT : PARTITION_VERT;
					else
						partition = PARTITION_SPLIT;
					t->counts->partition[ctx][partition]++;
					if (VP9_PBH(partition == PARTITION_SPLIT && l2 > 0, 0.25)) {
						l2--;                               /* its first child: the same z */
						continue;
					}
					/* subsize_lookup[partition][bsize] for a node's bsize (BLOCK_8X8 + 3 * l2): bsize - partition */
					subsize = BLOCK_8X8 + 3 * l2 - partition;
					ctx_set(p->above_partition + mi_col - p->ccol, num_8x8, partition_ctx_above[subsize]);
					ctx_set(t->left_partition + (mi_row & 7), num_8x8, partition_ctx_left[subsize]);
					/* the node's blocks: one, or two for a horizontal or vertical split whose second half is in the frame
					   (an 8x8 node has one block of its subsize whatever the partition) */
					bw = bh = num_8x8;
					if (VP9_PBH(l2 == 0, 0.43)) {
						bw = bh = 1;
					} else if (VP9_PBH(partition == PARTITION_HORZ, 0.3)) {
						bh = hbs;
						d = (uint32_t)(hbs << 4) & (0u - (uint32_t)has_rows);
					} else if (VP9_PBH(partition == PARTITION_VERT, 0.4)) {
						bw = hbs;
						d = (uint32_t)hbs & (0u - (uint32_t)has_cols);
					}
					vw = z | (uint32_t)l2 << 6 | d << 8;
					{
						int r = mi_row, c = mi_col;

						for (;;) {
							uint32_t w;

							if (VP9_PBH(decode_block_in(t, &br, r, c, subsize, bw, bh) != 0, 0.0005))
								goto corrupt;
							w = vw;
							z = w & 63;
							l2 = (int)(w >> 6) & 3;
							if (VP9_PBH(w < 256, 0.9))
								break;
							vw = w & 255;               /* the second block: as the first, moved by the offset */
							r = t->mi_row + (int)(w >> 12);
							c = t->mi_col + (int)((w >> 8) & 15);
							subsize = t->mi.sb_type;
							bw = t->bw;
							bh = t->bh;
						}
					}
				}
				z += 1u << (2 * l2);                        /* the node is done: the next */
				if (VP9_PBH(z >= 64, 0.12))
					break;
				l2 = (31 - (int)__builtin_clz(z & (0u - z))) >> 1;
			}
			VP9_SB_END(p, vR, vC);
			vlast = vC;
		}
		sb_rows_out(p, vlast);
	}
	t->r = br;
	return -1;
corrupt:
	t->r = br;
	return vR;
}
#endif

static int tile_offset(int idx, int mis, int log2)
{
	const int sbs = (mis + 7) >> 3, off = ((idx * sbs) >> log2) << 3;

	return MIN(off, mis);
}

static int parse_tile(vp9_parser *p, int tr, int tc, uint32_t pos, uint32_t tsize)
{
	const vp9_header *h = &p->h;
	tile_ctx t;
	long used;
	int mi_row, mi_col;

	memset(&t, 0, sizeof(t));
	t.p = p;
	/* always count: p->counts is cleared for every frame and only read (adapt, the exchange between two SPUs) when
	 * count_enabled, so counting in the other frames is harmless and saves a test per symbol */
	t.counts = &p->counts;
	t.partition_probs = h->frame_type == KEY_FRAME || h->intra_only ? &vp9_kf_partition_probs[0][0] : &p->fc.partition_prob[0][0];
	t.idx = tr * (1 << h->log2_tile_cols) + tc;
	t.mi_col_start = tile_offset(tc, h->mi_cols, h->log2_tile_cols);
	t.mi_col_end = tile_offset(tc + 1, h->mi_cols, h->log2_tile_cols);
	t.mi_row_start = tile_offset(tr, h->mi_rows, h->log2_tile_rows);
	t.mi_row_end = tile_offset(tr + 1, h->mi_rows, h->log2_tile_rows);
	if (p->wide) {                      /* the above contexts are this tile column's, from 0 (one tile row) */
		const size_t n = (size_t)((t.mi_col_end - t.mi_col_start + 7) & ~7);
		int i;

		p->ccol = t.mi_col_start;
		memset(p->above_partition, 0, n);
		for (i = 0; i < 3; i++)
			memset(p->above_nz[i], 0, n * 2);
	}
	VP9_TILE_BEGIN(p, tr, tc);
	VP9_OUT_ROOM(p, 16);
	put_quad(p->ow, (uint32_t)VP9_REC_TILE_HI << 16 | VP9_REC_TILE_LO, (uint32_t)t.mi_col_start << 16 | (uint32_t)t.mi_col_end,
	         (uint32_t)t.mi_row_start << 16 | (uint32_t)t.mi_row_end, 0);
	p->ow += 16;
#ifndef VP9_SPU
	t.r.src = p->src;
#endif
	if (bool_init(&t.r, pos, tsize))
		return fail(p, VP9_E_TILE_MARKER, t.idx, 0);
#ifdef VP9_SPU
	(void)mi_col;
	if ((mi_row = decode_sbs(p, &t)) >= 0)
		return fail(p, VP9_E_CORRUPT, t.idx, mi_row);
#else
	for (mi_row = t.mi_row_start; mi_row < t.mi_row_end; mi_row += 8) {
		int last = t.mi_col_start;

		memset(t.left_partition, 0, sizeof(t.left_partition));
		memset(t.left_nz, 0, sizeof(t.left_nz));
		for (mi_col = t.mi_col_start; mi_col < t.mi_col_end; mi_col += 8) {
			sb_begin(p, &t, mi_row, mi_col);
			VP9_SB_BEGIN(p, mi_row, mi_col, t.mi_col_start, t.mi_col_end, t.mi_row_end);
			if (decode_partition(&t, mi_row, mi_col, BLOCK_64X64, 3) != 0)
				return fail(p, VP9_E_CORRUPT, t.idx, mi_row);
			VP9_SB_END(p, mi_row, mi_col);
			last = mi_col;
		}
		sb_rows_out(p, last);
	}
#endif
	if (t.coef_range)
		return fail(p, VP9_E_COEF_RANGE, t.idx, t.coef_range);
	used = bool_bits_used(&t.r);
	if (used > (long)tsize * 8)
		return fail(p, VP9_E_TILE_OVERREAD, t.idx, (int)(used - (long)tsize * 8));
	if ((long)tsize * 8 - used > p->tile_slack_bits_max)
		p->tile_slack_bits_max = (long)tsize * 8 - used;
	VP9_OUT_ROOM(p, 16);
	put_quad(p->ow, (uint32_t)VP9_REC_END << 16 | VP9_REC_END, t.blocks, t.tx_blocks, t.coefs);
	p->ow += 16;
	p->blocks += t.blocks;
	p->tx_blocks += t.tx_blocks;
	p->coefs += t.coefs;
	p->tk_modes += t.tk_modes;
	p->tk_tokens += t.tk_tokens;
	p->tk_rest += t.tk_rest;
#ifndef VP9_SPU
	if (p->overflow)
		return fail(p, VP9_E_RECORDS_FULL, 0, 0);
#endif
	return 0;
}

/* ---- adaptation (vp9_entropy.c, vp9_entropymode.c, vp9_entropymv.c) --------------------------------------- */

/* libvpx's get_prob: (num * 256 + den / 2) / den, clipped to 1..255; den > 0 and num <= den (num is one of the two
   counts den sums). libvpx divides in 64 bits, on the SPU a call of __udivdi3 (2.4 KB of code, about 1900 calls a
   frame that adapts). Here the same quotient with 32-bit operations only, exact for every den - so no bound on the
   counts is needed. (A plain 32-bit division would need num * 256 + den / 2 < 2^32, that is den <= 16744511 -
   2^24 - 1 is too much: with num = den it wraps. The frames tee_vp9 takes, at most 4096 x 2304, have at most
   14155776 coefficient positions, and no node of a context is read more than once a position - so it would hold
   there, but not for every frame the Mac parser takes, and it costs as much as this.)
   Eight steps of a binary long division: before each, q * den + r = num * 2^i with 0 <= r <= den. A step doubles
   r - when 2r >= den (tested as r >= den - r, which cannot wrap) it takes den off and the quotient bit is 1 - so r
   stays in 0..den. (r + r can wrap when den > 2^31, but then 2r >= den, and r + r - den is computed modulo 2^32:
   the result, 0..den, is exact.) After 8 steps q * den + r = num * 256, so the quotient is q + (r + den / 2) / den,
   and (r + den / 2) / den is 0 or 1 (r + den / 2 < 2 den): 1 when r >= den - den / 2. (num = den runs with r = den
   throughout: q = 255, then + 1 = 256, as libvpx has it before the clip.) The step takes den off by a mask, not by
   a selection: GCC made that one a branch, 18 cycles on the SPU for every quotient bit 1. */
static uint8_t get_prob(uint32_t num, uint32_t den)
{
	uint32_t r = num, q = 0;
	int i, p;

	for (i = 0; i < 8; i++) {
		const uint32_t m = 0u - (uint32_t)(r >= den - r);       /* all ones when the quotient bit is 1 */

		r = r + r - (den & m);
		q = q + q - m;
	}
	p = (int)(q + (r >= den - (den >> 1)));
	return (uint8_t)(p | ((255 - p) >> 23) | (p == 0));
}

static uint8_t weighted_prob(int p1, int p2, int factor)
{
	return (uint8_t)((p1 * (256 - factor) + p2 * factor + 128) >> 8);
}

static uint8_t merge_probs(uint8_t pre, const uint32_t ct[2], uint32_t count_sat, uint32_t max_update_factor)
{
	const uint32_t den = ct[0] + ct[1];
	const uint8_t prob = den ? get_prob(ct[0], den) : 128;
	const uint32_t count = MIN(den, count_sat), factor = max_update_factor * count / count_sat;

	return weighted_prob(pre, prob, (int)factor);
}

static uint8_t mode_mv_merge(uint8_t pre, const uint32_t ct[2])
{
	static const int count_to_update_factor[21] = { 0, 6, 12, 19, 25, 32, 38, 44, 51, 57, 64,
	                                                70, 76, 83, 89, 96, 102, 108, 115, 121, 128 };
	const uint32_t den = ct[0] + ct[1];

	if (!den)
		return pre;
	return weighted_prob(pre, get_prob(ct[0], den), count_to_update_factor[MIN(den, 20)]);
}

static uint32_t tree_merge(int i, const int8_t *tree, const uint8_t *pre, const uint32_t *counts, uint8_t *probs)
{
	const int l = tree[i], r = tree[i + 1];
	const uint32_t lc = l <= 0 ? counts[-l] : tree_merge(l, tree, pre, counts, probs);
	const uint32_t rc = r <= 0 ? counts[-r] : tree_merge(r, tree, pre, counts, probs);
	const uint32_t ct[2] = { lc, rc };

	probs[i >> 1] = mode_mv_merge(pre[i >> 1], ct);
	return lc + rc;
}

static void adapt(vp9_parser *p)
{
	const vp9_header *h = &p->h;
	vp9_fc *fc = &p->fc;
	const vp9_fc *pre = &p->frame_contexts[h->frame_context_idx];
	const vp9_counts *c = &p->counts;
	uint32_t sat = 24, factor = 112;
	int t, i, j, k, l, m;

	if (h->frame_type == KEY_FRAME || h->intra_only)
		factor = 112;
	else if (p->last_frame_type == KEY_FRAME)
		factor = 128;
	for (t = 0; t < TX_SIZES; t++)
		for (i = 0; i < PLANE_TYPES; i++)
			for (j = 0; j < REF_TYPES; j++)
				for (k = 0; k < COEF_BANDS; k++)
					for (l = 0; l < (k == 0 ? 3 : COEFF_CONTEXTS); l++) {
						const uint32_t *n = c->coef[t][i][j][k][l];
						const uint32_t neob = n[3], ebc = c->eob_branch[t][i][j][k][l];
						const uint32_t ct[3][2] = { { neob, ebc - neob }, { n[0], n[1] + n[2] }, { n[1], n[2] } };

						for (m = 0; m < UNCONSTRAINED_NODES; m++)
							fc->coef_probs[t][i][j][k][l][m] = merge_probs(pre->coef_probs[t][i][j][k][l][m], ct[m], sat, factor);
					}
	if (h->frame_type == KEY_FRAME || h->intra_only)
		return;
	for (i = 0; i < INTRA_INTER_CONTEXTS; i++)
		fc->intra_inter_prob[i] = mode_mv_merge(pre->intra_inter_prob[i], c->intra_inter[i]);
	for (i = 0; i < COMP_INTER_CONTEXTS; i++)
		fc->comp_inter_prob[i] = mode_mv_merge(pre->comp_inter_prob[i], c->comp_inter[i]);
	for (i = 0; i < REF_CONTEXTS; i++)
		fc->comp_ref_prob[i] = mode_mv_merge(pre->comp_ref_prob[i], c->comp_ref[i]);
	for (i = 0; i < REF_CONTEXTS; i++)
		for (j = 0; j < 2; j++)
			fc->single_ref_prob[i][j] = mode_mv_merge(pre->single_ref_prob[i][j], c->single_ref[i][j]);
	for (i = 0; i < INTER_MODE_CONTEXTS; i++)
		tree_merge(0, vp9_inter_mode_tree, pre->inter_mode_probs[i], c->inter_mode[i], fc->inter_mode_probs[i]);
	for (i = 0; i < BLOCK_SIZE_GROUPS; i++)
		tree_merge(0, vp9_intra_mode_tree, pre->y_mode_prob[i], c->y_mode[i], fc->y_mode_prob[i]);
	for (i = 0; i < INTRA_MODES; i++)
		tree_merge(0, vp9_intra_mode_tree, pre->uv_mode_prob[i], c->uv_mode[i], fc->uv_mode_prob[i]);
	for (i = 0; i < PARTITION_CONTEXTS; i++)
		tree_merge(0, vp9_partition_tree, pre->partition_prob[i], c->partition[i], fc->partition_prob[i]);
	if (h->interp_filter == SWITCHABLE)
		for (i = 0; i < SWITCHABLE_FILTER_CONTEXTS; i++)
			tree_merge(0, vp9_switchable_interp_tree, pre->switchable_interp_prob[i], c->switchable_interp[i],
			           fc->switchable_interp_prob[i]);
	if (h->tx_mode == TX_MODE_SELECT)
		for (i = 0; i < TX_SIZE_CONTEXTS; i++) {
			const uint32_t *t8 = c->tx8x8[i], *t16 = c->tx16x16[i], *t32 = c->tx32x32[i];
			const uint32_t b8[1][2] = { { t8[TX_4X4], t8[TX_8X8] } };
			const uint32_t b16[2][2] = { { t16[TX_4X4], t16[TX_8X8] + t16[TX_16X16] }, { t16[TX_8X8], t16[TX_16X16] } };
			const uint32_t b32[3][2] = { { t32[TX_4X4], t32[TX_8X8] + t32[TX_16X16] + t32[TX_32X32] },
			                             { t32[TX_8X8], t32[TX_16X16] + t32[TX_32X32] },
			                             { t32[TX_16X16], t32[TX_32X32] } };

			fc->tx_probs.p8x8[i][0] = mode_mv_merge(pre->tx_probs.p8x8[i][0], b8[0]);
			for (j = 0; j < 2; j++)
				fc->tx_probs.p16x16[i][j] = mode_mv_merge(pre->tx_probs.p16x16[i][j], b16[j]);
			for (j = 0; j < 3; j++)
				fc->tx_probs.p32x32[i][j] = mode_mv_merge(pre->tx_probs.p32x32[i][j], b32[j]);
		}
	for (i = 0; i < SKIP_CONTEXTS; i++)
		fc->skip_probs[i] = mode_mv_merge(pre->skip_probs[i], c->skip[i]);
	/* motion vectors */
	tree_merge(0, vp9_mv_joint_tree, pre->nmvc.joints, c->mv_joints, fc->nmvc.joints);
	for (i = 0; i < 2; i++) {
		vp9_nmv_component *cp = &fc->nmvc.comps[i];
		const vp9_nmv_component *pc = &pre->nmvc.comps[i];
		const vp9_mv_comp_counts *cc = &c->mv[i];

		cp->sign = mode_mv_merge(pc->sign, cc->sign);
		tree_merge(0, vp9_mv_class_tree, pc->classes, cc->classes, cp->classes);
		tree_merge(0, vp9_mv_class0_tree, pc->class0, cc->class0, cp->class0);
		for (j = 0; j < MV_OFFSET_BITS; j++)
			cp->bits[j] = mode_mv_merge(pc->bits[j], cc->bits[j]);
		for (j = 0; j < CLASS0_SIZE; j++)
			tree_merge(0, vp9_mv_fp_tree, pc->class0_fp[j], cc->class0_fp[j], cp->class0_fp[j]);
		tree_merge(0, vp9_mv_fp_tree, pc->fp, cc->fp, cp->fp);
		if (h->allow_high_precision_mv) {
			cp->class0_hp = mode_mv_merge(pc->class0_hp, cc->class0_hp);
			cp->hp = mode_mv_merge(pc->hp, cc->hp);
		}
	}
}

/* ---- a frame ------------------------------------------------------------------------------------------------------ */

void vp9_parser_init(vp9_parser *p)
{
	memset(p, 0, sizeof(*p));
	p->h.frame_type = KEY_FRAME;
}

/* the headers of a frame of `size` bytes: 0 tiles follow, 1 show_existing_frame (nothing to parse), -1 an error */
static int parse_headers(vp9_parser *p, uint32_t size)
{
	vp9_header *h = &p->h;
	int hdr, i;

	p->error = 0;
	hdr = read_uncompressed_header(p, size);
	if (hdr < 0)
		return -1;
	if (hdr == 0) {
		if (!p->ref_valid[h->existing_idx])
			return fail(p, VP9_E_EXISTING_EMPTY, h->existing_idx, 0);
		p->last_width = h->width;
		p->last_height = h->height;
		return 1;
	}
	if ((uint32_t)hdr + (uint32_t)h->compressed_bytes > size)
		return fail(p, VP9_E_HEADERS_LONG, 0, 0);
	h->use_prev_frame_mvs = !h->error_resilient_mode && h->width == p->last_width && h->height == p->last_height &&
	                        !p->last_intra_only && p->last_show_frame && p->last_frame_type != KEY_FRAME;
	p->fc = p->frame_contexts[h->frame_context_idx];
	if (!p->fc.initialized)
		return fail(p, VP9_E_CONTEXT, h->frame_context_idx, 0);
	if (read_compressed_header(p, (uint32_t)hdr, (uint32_t)h->compressed_bytes) != 0)
		return -1;
	p->count_enabled = !h->error_resilient_mode && !h->frame_parallel_decoding_mode;
	expand_coef_probs(p);
	memset(&p->counts, 0, sizeof(p->counts));
	p->blocks = p->tx_blocks = p->coefs = 0;
	p->tk_modes = p->tk_tokens = p->tk_rest = 0;
	p->tile_slack_bits_max = 0;
	p->ccol = 0;
	if (!p->wide) {                     /* (a wide frame's tile columns clear theirs: parse_tile) */
		memset(p->above_partition, 0, (size_t)((h->mi_cols + 7) & ~7));
		for (i = 0; i < 3; i++)
			memset(p->above_nz[i], 0, (size_t)(((h->mi_cols + 7) & ~7) * 2));
	}
	p->tile_data = (uint32_t)hdr + (uint32_t)h->compressed_bytes;
	return 0;
}

/* the tiles of tile columns [col0, col1) of every tile row into records at p->ow (the others' data is skipped). With
   claim (two SPUs on a frame) the columns are handed out instead: claim() gives 0, 1, 2, ... across both SPUs, and
   number k is the same column on both - the columns ordered by their bytes (all tile rows), the most first. */
static __attribute__((noinline)) int parse_tiles(vp9_parser *p, uint32_t size, int col0, int col1, int (*claim)(void))
{
	const vp9_header *h = &p->h;
	const int tile_rows = 1 << h->log2_tile_rows, tile_cols = 1 << h->log2_tile_cols;
	uint32_t pos, col_bytes[16];
	uint8_t order[16];
	int tr, tc, k, sizes = claim != NULL;    /* (with claim: first a pass for the columns' bytes) */

	if (claim) {
		if (tile_cols > 16)                   /* (the stack is tight) */
			return fail(p, VP9_E_TILE_SIZE, tile_cols, 16);
		memset(col_bytes, 0, sizeof(col_bytes));
	}
again:
	pos = p->tile_data;
	for (tr = 0; tr < tile_rows; tr++)
		for (tc = 0; tc < tile_cols; tc++) {
			const int last = tr == tile_rows - 1 && tc == tile_cols - 1, idx = tr * tile_cols + tc;
			uint32_t tsize;

			if (!last) {
				if (pos + 4 > size)
					return fail(p, VP9_E_TILE_SIZE, idx, (int)(size - pos));
				tsize = (uint32_t)VP9_SRC_BYTE(p, pos) << 24 | (uint32_t)VP9_SRC_BYTE(p, pos + 1) << 16 |
				        (uint32_t)VP9_SRC_BYTE(p, pos + 2) << 8 | VP9_SRC_BYTE(p, pos + 3);
				pos += 4;
				if (tsize > size - pos)
					return fail(p, VP9_E_TILE_SIZE, idx, (int)(size - pos));
			} else {
				tsize = size - pos;
			}
			if (sizes)
				col_bytes[tc] += tsize;
			else if (tc >= col0 && tc < col1 && parse_tile(p, tr, tc, pos, tsize) != 0)
				return -1;
			pos += tsize;
		}
	if (!claim)
		return 0;
	if (sizes) {                            /* insertion sort: the most bytes first, ties the left column first */
		for (k = 0; k < tile_cols; k++) {
			int i;

			for (i = k; i > 0 && col_bytes[order[i - 1]] < col_bytes[k]; i--)
				order[i] = order[i - 1];
			order[i] = (uint8_t)k;
		}
		sizes = 0;
	}
	if ((k = claim()) >= tile_cols)
		return 0;
	col0 = order[k];
	col1 = col0 + 1;
	goto again;
}

/* two SPUs on a frame: the tile column where the frame's tile bytes (all tile rows) are split most evenly */
static __attribute__((unused)) int tile_split_col(vp9_parser *p, uint32_t size)
{
	const vp9_header *h = &p->h;
	const int tile_rows = 1 << h->log2_tile_rows, tile_cols = 1 << h->log2_tile_cols;
	uint32_t col_bytes[VP9_MAX_TILE_COLS], pos = p->tile_data, total = 0, sum = 0, best_diff = 0xFFFFFFFFu;
	int tr, tc, best = tile_cols / 2;

	if (tile_cols < 2)
		return tile_cols;
	memset(col_bytes, 0, sizeof(col_bytes));
	for (tr = 0; tr < tile_rows; tr++)
		for (tc = 0; tc < tile_cols; tc++) {
			uint32_t tsize;

			if (tr == tile_rows - 1 && tc == tile_cols - 1) {
				tsize = size > pos ? size - pos : 0;
			} else {
				if (pos + 4 > size)
					return best;
				tsize = (uint32_t)VP9_SRC_BYTE(p, pos) << 24 | (uint32_t)VP9_SRC_BYTE(p, pos + 1) << 16 |
				        (uint32_t)VP9_SRC_BYTE(p, pos + 2) << 8 | VP9_SRC_BYTE(p, pos + 3);
				pos += 4;
			}
			if (tsize > size - pos)
				return best;
			col_bytes[tc] += tsize;
			total += tsize;
			pos += tsize;
		}
	for (tc = 0; tc < tile_cols - 1; tc++) {
		const uint32_t diff = (sum += col_bytes[tc]) * 2 > total ? sum * 2 - total : total - sum * 2;

		if (diff < best_diff) {
			best_diff = diff;
			best = tc + 1;
		}
	}
	return best;
}

/* after all tiles (and, with two SPUs, both halves' counts summed): adaptation, references, the vectors */
static void finish_frame(vp9_parser *p)
{
	const vp9_header *h = &p->h;
	int i;

	if (p->count_enabled)
		adapt(p);
	if (h->refresh_frame_context)
		p->frame_contexts[h->frame_context_idx] = p->fc;
	for (i = 0; i < NUM_REF_FRAMES; i++)
		if (h->refresh_frame_flags & (1 << i)) {
			p->ref_valid[i] = 1;
			p->ref_width[i] = h->width;
			p->ref_height[i] = h->height;
		}
	p->last_show_frame = h->show_frame;
	p->last_width = h->width;
	p->last_height = h->height;
	VP9_SWAP_MVS(p);
#ifndef VP9_SPU
	if (h->seg_enabled) {
		uint8_t *tmp = p->last_seg_map;

		p->last_seg_map = p->seg_map;
		p->seg_map = tmp;
	}
#endif
}

#ifndef VP9_SPU
void vp9_parser_free(vp9_parser *p)
{
	free(p->mvs);
	free(p->prev_mvs);
	free(p->seg_map);
	free(p->last_seg_map);
	p->mvs = p->prev_mvs = NULL;
	p->seg_map = p->last_seg_map = NULL;
	p->mi_alloc = 0;
}

long vp9_parse_frame(vp9_parser *p, const uint8_t *data, size_t size, uint8_t *records, size_t cap, char *err, int errlen)
{
	int r;

	p->src = data;
	p->ow = records;
	p->oend = records + cap;
	p->overflow = 0;
	r = parse_headers(p, (uint32_t)size);
	if (r == 1)
		return 0;
	if (r == 0 && parse_tiles(p, (uint32_t)size, 0, 1 << p->h.log2_tile_cols, NULL) == 0) {
		finish_frame(p);
		return (long)(p->ow - records);
	}
	if (err)
		vp9_error_text(p, err, errlen);
	return -1;
}
#endif
