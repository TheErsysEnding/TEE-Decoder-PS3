/* FROZEN COPY (TEE Decoder 1.0.2, from TEE CABAC SPU Test): the CABAC parser before the SPU tuning, kept as the
   reference and the baseline of the console benchmark (ps3/spu_cabac built with -DCABAC_V0). Do not change.

   CABAC slice-data parser - see cabac_slice.h.

   One source, three builds:
     -DCABAC_ENGINE_EXACT  the spec's arithmetic decoder (9.3.3.2), bit by bit: the reference
     (default)             the fast decoder: offset and range scaled to 32 bits, 16-bit refills,
                           decisions without branches (mask/select), normalisation by clz
     __SPU__               the fast decoder with SPU intrinsics; the SPU program includes this file
                           after defining its DMA ring source (CABAC_SRC_*), see ps3/spu/source
   CABAC_STATS counts bins per syntax element class (slower; the reference build always counts).

   Only what an 8-bit 4:2:0 progressive High Profile stream uses: no MBAFF/field, no 4:4:4, no SP/SI. */
#include "cabac_slice.h"
#include "cabac_tables.h"
#include "h264_hdr.h"

#include <string.h>

#ifdef CABAC_ENGINE_EXACT
#define CABAC_STATS 1
#ifndef CABAC_SUFFIX
#define CABAC_SUFFIX _exact
#endif
#elif !defined(CABAC_SUFFIX)
#define CABAC_SUFFIX _fast
#endif
#define FN_CAT2(a, b) a##b
#define FN_CAT(a, b)  FN_CAT2(a, b)
#define FN(name)      FN_CAT(name, CABAC_SUFFIX)

#ifdef __SPU__
#include <spu_intrinsics.h>
#ifndef VEC4
#define VEC4(a, b, c, d) ((vec_uint4){ (a), (b), (c), (d) })
#endif
#endif

#define LIKELY(x)   __builtin_expect(!!(x), 1)
#define UNLIKELY(x) __builtin_expect(!!(x), 0)
#define INLINE      static inline __attribute__((always_inline))

#ifdef __SPU__
INLINE uint32_t clz32(uint32_t x)
{
	return spu_extract(spu_cntlz(spu_promote(x, 0)), 0);
}
#else
#define clz32(x) ((uint32_t)__builtin_clz(x))
#endif

/* ---- arithmetic decoding engine ----------------------------------------------------------------- */

/* The engine state is a few words: parse_mb keeps a copy in a local, and with every syntax function
   inlined its words live in registers. The context states live apart from it, in cabac_ctx[]. */

#ifdef CABAC_ENGINE_EXACT

/* 9.3.1.2 / 9.3.3.2: codIRange, codIOffset, bit by bit */
typedef struct {
	uint32_t range, offset;
	uint32_t bitpos, nbits;
	const uint8_t *data;
} engine;

static uint8_t cabac_ctx[CABAC_NCTX];           /* 2 * pStateIdx + valMPS */
#define CTX_GET(i)     (cabac_ctx[i])
#define CTX_SET(i, v)  (cabac_ctx[i] = (uint8_t)(v))

static uint32_t eng_bit(engine *e)
{
	uint32_t b;

	if (e->bitpos >= e->nbits) {
		e->bitpos++;
		return 0;
	}
	b = (e->data[e->bitpos >> 3] >> (7 - (e->bitpos & 7))) & 1;
	e->bitpos++;
	return b;
}

static void eng_start(engine *e, uint32_t bytepos)
{
	int i;

	e->bitpos = bytepos * 8;
	e->range = 510;
	e->offset = 0;
	for (i = 0; i < 9; i++)
		e->offset = (e->offset << 1) | eng_bit(e);
}

static uint32_t eng_consumed(const engine *e)
{
	return e->bitpos;
}

static int eng_decision(engine *e, int ci)
{
	uint32_t s = CTX_GET(ci), p = s >> 1, m = s & 1, lps, bin;

	lps = cabac_range_lps[p][(e->range >> 6) & 3];
	e->range -= lps;
	if (e->offset >= e->range) {
		bin = !m;
		e->offset -= e->range;
		e->range = lps;
		if (p == 0)
			m = 1 - m;
		p = cabac_trans_lps[p];
	} else {
		bin = m;
		p = cabac_trans_mps[p];
	}
	while (e->range < 256) {
		e->range <<= 1;
		e->offset = (e->offset << 1) | eng_bit(e);
	}
	CTX_SET(ci, 2 * p + m);
	return (int)bin;
}

static int eng_bypass(engine *e)
{
	e->offset = (e->offset << 1) | eng_bit(e);
	if (e->offset >= e->range) {
		e->offset -= e->range;
		return 1;
	}
	return 0;
}

static int eng_terminate(engine *e)
{
	e->range -= 2;
	if (e->offset >= e->range)
		return 1;                  /* no renormalisation (see the end check below) */
	while (e->range < 256) {
		e->range <<= 1;
		e->offset = (e->offset << 1) | eng_bit(e);
	}
	return 0;
}

#else /* fast engine */

/* RS = codIRange << 23 (bit 31 set once normalised), V = codIOffset << 23 | k fresh bits below it.
   A decision shifts both left by clz(new range); k counts the fresh bits left and is topped up by
   16 whenever it falls below 8, so V always holds the 9 offset bits plus at least 7 more. */
typedef struct {
	uint32_t RS, V;
	int32_t k;
	uint32_t pos;                  /* bytes taken from the source */
	const uint8_t *data;           /* Mac source; the SPU ring keeps its own state */
} engine;

#ifdef __SPU__
/* one quadword per context: a load needs no rotate and a store no read-modify-write */
static vec_uint4 cabac_ctx[CABAC_NCTX];
#define CTX_GET(i)     spu_extract(cabac_ctx[i], 0)
#define CTX_SET(i, v)  (cabac_ctx[i] = spu_promote((uint32_t)(v), 0))
#else
static uint32_t cabac_ctx[CABAC_NCTX];
#define CTX_GET(i)     (cabac_ctx[i])
#define CTX_SET(i, v)  (cabac_ctx[i] = (uint32_t)(v))
#endif

/* per state s = 2 * pStateIdx + valMPS: the four LPS ranges (by (range >> 6) & 3), pre-shifted by 23,
   and the next state after MPS / LPS */
#ifdef __SPU__
static vec_uint4 lps_q[128];
static vec_uint4 next_q[128];     /* {after MPS, after LPS, valMPS, 0} */
#else
static uint32_t lps_q[128][4];
static uint8_t next_q[128][2];
#endif
static int tables_ready;

static void eng_tables(void)
{
	int s, q;

	if (tables_ready)
		return;
	for (s = 0; s < 128; s++) {
		int p = s >> 1, m = s & 1;
		uint32_t mps = (uint32_t)(2 * cabac_trans_mps[p] + m);
		uint32_t lps = (uint32_t)(2 * cabac_trans_lps[p] + (p == 0 ? 1 - m : m));
#ifdef __SPU__
		uint32_t w[4];

		for (q = 0; q < 4; q++)
			w[q] = (uint32_t)cabac_range_lps[p][q] << 23;
		lps_q[s] = VEC4(w[0], w[1], w[2], w[3]);
		next_q[s] = VEC4(mps, lps, (uint32_t)m, 0);
#else
		for (q = 0; q < 4; q++)
			lps_q[s][q] = (uint32_t)cabac_range_lps[p][q] << 23;
		next_q[s][0] = (uint8_t)mps;
		next_q[s][1] = (uint8_t)lps;
#endif
	}
	tables_ready = 1;
}

/* the source: 16 bits at an even position, or one byte (odd starts after I_PCM) */
#ifndef CABAC_SRC_16
#define CABAC_SRC_16(e)   src16_flat(e)
#define CABAC_SRC_BYTE(e) ((uint32_t)(e)->data[(e)->pos++])
static inline uint32_t src16_flat(engine *e)
{
	uint32_t w = (uint32_t)e->data[e->pos] << 8 | e->data[e->pos + 1];

	e->pos += 2;
	return w;
}
#endif

INLINE void eng_refill(engine *e)
{
	uint32_t w = CABAC_SRC_16(e);

	e->V |= w << (7 - e->k);
	e->k += 16;
}

INLINE void eng_start(engine *e, uint32_t bytepos)
{
	e->pos = bytepos;
	e->V = 0;
	e->k = -9;                     /* the 9 offset bits come first */
	if (e->pos & 1) {
		e->V = CABAC_SRC_BYTE(e) << 24;
		e->k = -1;
	}
	while (e->k < 8)
		eng_refill(e);
	e->RS = 510u << 23;
}

INLINE uint32_t eng_consumed(const engine *e)
{
	return e->pos * 8 - (uint32_t)e->k;
}

INLINE int eng_decision(engine *e, int ci)
{
	uint32_t s = CTX_GET(ci), lps, nmps, nlps;
#ifdef __SPU__
	/* the state's quadwords are loaded as soon as s is known; (RS >> 27) & 12 picks the LPS word */
	vec_uint4 nx = next_q[s];

	lps = spu_extract(spu_rlqwbyte(lps_q[s], (int)((e->RS >> 27) & 12)), 0);
	nmps = spu_extract(nx, 0);
	nlps = spu_extract(spu_rlqwbyte(nx, 4), 0);
#else
	lps = lps_q[s][(e->RS >> 29) & 3];
	nmps = next_q[s][0];
	nlps = next_q[s][1];
#endif
	{
		uint32_t rmps = e->RS - lps;
		uint32_t mpsm = 0u - (uint32_t)(e->V < rmps);         /* ~0 for the most probable symbol */
		uint32_t r = (rmps & mpsm) | (lps & ~mpsm);
		uint32_t bin = (s ^ ~mpsm) & 1, sh;

		e->V -= rmps & ~mpsm;
		CTX_SET(ci, (nmps & mpsm) | (nlps & ~mpsm));
		sh = clz32(r);
		e->RS = r << sh;
		e->V <<= sh;
		e->k -= (int32_t)sh;
		if (UNLIKELY(e->k < 8))
			eng_refill(e);
		return (int)bin;
	}
}

INLINE int eng_bypass(engine *e)
{
	uint32_t half = e->RS >> 1;
	uint32_t m = 0u - (uint32_t)(e->V >= half);

	e->V = (e->V - (half & m)) << 1;
	e->k -= 1;
	if (UNLIKELY(e->k < 8))
		eng_refill(e);
	return (int)(m & 1);
}

INLINE int eng_terminate(engine *e)
{
	uint32_t r = e->RS - (2u << 23), sh;

	if (e->V >= r)
		return 1;                  /* no renormalisation (see the end check below) */
	sh = clz32(r);                 /* 0 or 1 */
	e->RS = r << sh;
	e->V <<= sh;
	e->k -= (int32_t)sh;
	if (e->k < 8)
		eng_refill(e);
	return 0;
}

#endif /* engines */

/* ---- slice state ---------------------------------------------------------------------------------- */

/* what later macroblocks need of a macroblock (its right column / bottom row and flags) */
enum { MBI_SKIP = 1, MBI_INTRA = 2, MBI_I16 = 4, MBI_PCM = 8, MBI_DIRECT = 16, MBI_INXN = 32, MBI_T8 = 64 };
typedef struct {
	uint8_t flags;
	uint8_t cbp_l;                 /* luma cbp as the CBP contexts see it: I_PCM 15, skip 0 */
	uint8_t cbp_c;                 /* chroma cbp likewise: I_PCM 2, skip 0 */
	uint8_t cpred_nz;              /* intra (not I_PCM) with intra_chroma_pred_mode != 0 */
	uint16_t cbf;                  /* luma coded_block_flag, raster bit y*4+x (8x8 transform: the cbp bit) */
	uint8_t dc;                    /* bit 0 luma DC, bit 1 Cb DC, bit 2 Cr DC */
	uint8_t cac;                   /* chroma AC, raster 2x2: Cb bits 0-3, Cr bits 4-7 */
	uint8_t refgt0[2];             /* per list: 8x8 blocks with ref_idx > 0 (not direct) */
	uint8_t pad[2];
	uint8_t mvd_col[2][2][4];      /* [list][x/y][row] |mvd| of the right column, at most 64 */
	uint8_t mvd_row[2][2][4];      /* [list][x/y][col] |mvd| of the bottom row */
} __attribute__((aligned(16))) mb_nb;

typedef struct {
	engine e;
	const cabac_slice_params *p;
	cabac_stats *st;
	cabac_out *out;
	int slice_type, mb_w, qp, last_dqp_nz, addr, mb_x, mb_y;
	int availA, availB;
	const mb_nb *A, *B;
	mb_nb left;
	mb_nb top[CABAC_MAX_MB_W];
	/* the macroblock being parsed */
	int intra;
	uint16_t cbf;
	uint8_t dc, cac;
	uint8_t ref[2];
	uint8_t mvd[2][2][16] __attribute__((aligned(16)));   /* [list][x/y][raster 4x4 block] */
	int error;
} slice;

#ifdef CABAC_STATS
#define CNT(s, cls)   ((s)->st->class_bins[cls]++)
#define CNTN(s, f)    ((s)->st->f++)
#else
#define CNT(s, cls)   ((void)0)
#define CNTN(s, f)    ((void)0)
#endif

#define DEC(ci, cls)  (CNT(s, cls), CNTN(s, bins_decision), eng_decision(E, (ci)))
#define BYP(cls)      (CNT(s, cls), CNTN(s, bins_bypass), eng_bypass(E))
#define TERM()        (CNT(s, BC_END), CNTN(s, bins_terminate), eng_terminate(E))

/* 9.3.1.1: context initialisation from the slice QP and cabac_init_idc */
static void init_contexts(slice *s)
{
	const int8_t (*mn)[2] = cabac_init_mn[s->slice_type == SLICE_I ? 0 : 1 + s->p->cabac_init_idc];
	int qp = s->p->slice_qp < 0 ? 0 : s->p->slice_qp > 51 ? 51 : s->p->slice_qp;
	int i;

	for (i = 0; i < CABAC_NCTX; i++) {
		int pre = ((mn[i][0] * qp) >> 4) + mn[i][1];

		pre = pre < 1 ? 1 : pre > 126 ? 126 : pre;
		if (pre <= 63)
			CTX_SET(i, 2 * (63 - pre));
		else
			CTX_SET(i, 2 * (pre - 64) + 1);
	}
}

/* ---- syntax elements ------------------------------------------------------------------------------ */

/* I_16x16 mb_type after its first bin and the terminate bin: 0..23 = 12 * luma + 4 * chroma + pred.
   b: context of the first suffix bin minus 1 (ffmpeg's numbering); islice: the I-slice layout */
INLINE int i16_rest(slice *s, engine *E, int b, int islice)
{
	int t = 12 * DEC(b + 1, BC_MBTYPE);

	(void)s;
	if (DEC(b + 2, BC_MBTYPE))
		t += 4 + 4 * DEC(b + 2 + islice, BC_MBTYPE);
	t += 2 * DEC(b + 3 + islice, BC_MBTYPE);
	t += DEC(b + 3 + 2 * islice, BC_MBTYPE);
	return t;
}

/* intra mb_type in P/B slices (suffix at ctx 17 / 32): 0 = I_NxN, 1..24 = I_16x16, 25 = I_PCM */
INLINE int intra_suffix(slice *s, engine *E, int base)
{
	if (!DEC(base, BC_MBTYPE))
		return 0;
	if (TERM())
		return 25;
	return 1 + i16_rest(s, E, base, 0);
}

INLINE int mb_type_i(slice *s, engine *E)
{
	int inc = (s->availA && !(s->A->flags & MBI_INXN)) + (s->availB && !(s->B->flags & MBI_INXN));

	if (!DEC(3 + inc, BC_MBTYPE))
		return 0;
	if (TERM())
		return 25;
	return 1 + i16_rest(s, E, 3 + 2, 1);
}

/* P: 0 = 16x16, 1 = 16x8, 2 = 8x16, 3 = 8x8; 5 + intra type */
INLINE int mb_type_p(slice *s, engine *E)
{
	if (!DEC(14, BC_MBTYPE)) {
		if (!DEC(15, BC_MBTYPE))
			return 3 * DEC(16, BC_MBTYPE);
		return 2 - DEC(17, BC_MBTYPE);
	}
	return 5 + intra_suffix(s, E, 17);
}

/* B: 0..22 (table 7-14), 23 + intra type */
INLINE int mb_type_b(slice *s, engine *E)
{
	int inc = (s->availA && !(s->A->flags & MBI_DIRECT)) + (s->availB && !(s->B->flags & MBI_DIRECT));
	int bits;

	if (!DEC(27 + inc, BC_MBTYPE))
		return 0;
	if (!DEC(27 + 3, BC_MBTYPE))
		return 1 + DEC(27 + 5, BC_MBTYPE);
	bits = DEC(27 + 4, BC_MBTYPE) << 3;
	bits |= DEC(27 + 5, BC_MBTYPE) << 2;
	bits |= DEC(27 + 5, BC_MBTYPE) << 1;
	bits |= DEC(27 + 5, BC_MBTYPE);
	if (bits < 8)
		return bits + 3;
	if (bits == 13)
		return 23 + intra_suffix(s, E, 32);
	if (bits == 14)
		return 11;
	if (bits == 15)
		return 22;
	bits = (bits << 1) | DEC(27 + 5, BC_MBTYPE);
	return bits - 4;
}

INLINE int sub_type_p(slice *s, engine *E)
{
	(void)s;
	if (DEC(21, BC_SUBTYPE))
		return 0;
	if (!DEC(22, BC_SUBTYPE))
		return 1;
	if (DEC(23, BC_SUBTYPE))
		return 2;
	return 3;
}

INLINE int sub_type_b(slice *s, engine *E)
{
	int t;

	(void)s;
	if (!DEC(36, BC_SUBTYPE))
		return 0;
	if (!DEC(37, BC_SUBTYPE))
		return 1 + DEC(39, BC_SUBTYPE);
	t = 3;
	if (DEC(38, BC_SUBTYPE)) {
		if (DEC(39, BC_SUBTYPE))
			return 11 + DEC(39, BC_SUBTYPE);
		t += 4;
	}
	t += 2 * DEC(39, BC_SUBTYPE);
	t += DEC(39, BC_SUBTYPE);
	return t;
}

/* ref_idx_lX of the partition whose top-left 8x8 block is b8 */
INLINE int ref_idx(slice *s, engine *E, int list, int b8)
{
	int x8 = b8 & 1, y8 = b8 >> 1, a, b, ci, ref = 0;

	a = x8 ? (s->ref[list] >> (b8 - 1)) & 1 : (s->availA ? (s->A->refgt0[list] >> (b8 + 1)) & 1 : 0);
	b = y8 ? (s->ref[list] >> (b8 - 2)) & 1 : (s->availB ? (s->B->refgt0[list] >> (b8 + 2)) & 1 : 0);
	ci = 54 + a + 2 * b;
	while (DEC(ci, BC_REF)) {
		ref++;
		ci = ci < 58 ? 58 : 59;
		if (ref >= 32) {
			s->error = CABAC_ERR_REF;
			return 0;
		}
	}
	return ref;
}

/* one mvd component; base 40 (x) or 47 (y); amvd = |mvd A| + |mvd B| */
INLINE int mvd_comp(slice *s, engine *E, int base, int amvd, int *absv)
{
	int v, ci;

	if (!DEC(base + (amvd < 3 ? 0 : amvd > 32 ? 2 : 1), BC_MVD)) {
		*absv = 0;
		return 0;
	}
	v = 1;
	ci = base + 3;
	while (v < 9 && DEC(ci, BC_MVD)) {
		if (v < 4)
			ci++;
		v++;
	}
	if (v >= 9) {
		int k = 3;

		while (BYP(BC_MVD)) {
			v += 1 << k;
			if (++k > 24) {
				s->error = CABAC_ERR_MVD;
				*absv = 0;
				return 0;
			}
		}
		while (k--)
			v += BYP(BC_MVD) << k;
	}
	*absv = v;
	return BYP(BC_MVD) ? -v : v;
}

/* the mvd pair of a partition: top-left 4x4 block (x, y), w x h blocks; written to the output */
INLINE void mvd_part(slice *s, engine *E, int list, int x, int y, int w, int h, int16_t **mp)
{
	int c, i, j;

	for (c = 0; c < 2; c++) {
		int a = x ? s->mvd[list][c][y * 4 + x - 1] : (s->availA ? s->A->mvd_col[list][c][y] : 0);
		int b = y ? s->mvd[list][c][(y - 1) * 4 + x] : (s->availB ? s->B->mvd_row[list][c][x] : 0);
		int absv, v = mvd_comp(s, E, c ? 47 : 40, a + b, &absv);
		uint8_t clip = (uint8_t)(absv > 64 ? 64 : absv);

		for (j = 0; j < h; j++)
			for (i = 0; i < w; i++)
				s->mvd[list][c][(y + j) * 4 + x + i] = clip;
		*(*mp)++ = (int16_t)v;
	}
}

INLINE int cbp_luma(slice *s, engine *E)
{
	int a = s->availA ? s->A->cbp_l : 15, b = s->availB ? s->B->cbp_l : 15, cbp = 0;

	cbp |= DEC(73 + !((a >> 1) & 1) + 2 * !((b >> 2) & 1), BC_CBP);
	cbp |= DEC(73 + !(cbp & 1) + 2 * !((b >> 3) & 1), BC_CBP) << 1;
	cbp |= DEC(73 + !((a >> 3) & 1) + 2 * !(cbp & 1), BC_CBP) << 2;
	cbp |= DEC(73 + !((cbp >> 2) & 1) + 2 * !((cbp >> 1) & 1), BC_CBP) << 3;
	return cbp;
}

INLINE int cbp_chroma(slice *s, engine *E)
{
	int a = s->availA ? s->A->cbp_c : 0, b = s->availB ? s->B->cbp_c : 0;

	if (!DEC(77 + (a > 0) + 2 * (b > 0), BC_CBP))
		return 0;
	return 1 + DEC(77 + 4 + (a == 2) + 2 * (b == 2), BC_CBP);
}

INLINE int t8_flag(slice *s, engine *E)
{
	return DEC(399 + (s->availA && (s->A->flags & MBI_T8)) + (s->availB && (s->B->flags & MBI_T8)), BC_T8);
}

INLINE int chroma_pred(slice *s, engine *E)
{
	int inc = (s->availA && s->A->cpred_nz) + (s->availB && s->B->cpred_nz);

	if (!DEC(64 + inc, BC_INTRA))
		return 0;
	if (!DEC(67, BC_INTRA))
		return 1;
	return DEC(67, BC_INTRA) ? 3 : 2;
}

INLINE int qp_delta(slice *s, engine *E)
{
	int ci = 60 + s->last_dqp_nz, v = 0;

	while (DEC(ci, BC_QP)) {
		ci = ci < 62 ? 62 : 63;
		if (++v > 52) {
			s->error = CABAC_ERR_QP;
			return 0;
		}
	}
	return (v & 1) ? (v + 1) >> 1 : -((v + 1) >> 1);
}

/* ---- residual ------------------------------------------------------------------------------------- */

/* ctxBlockCat 0..5: luma DC, luma AC (I16), luma 4x4, chroma DC, chroma AC, luma 8x8 (frame coding) */
static const uint16_t sig_base[6]  = { 105 + 0, 105 + 15, 105 + 29, 105 + 44, 105 + 47, 402 };
static const uint16_t last_base[6] = { 166 + 0, 166 + 15, 166 + 29, 166 + 44, 166 + 47, 417 };
static const uint16_t abs_base[6]  = { 227 + 0, 227 + 10, 227 + 20, 227 + 30, 227 + 39, 426 };
static const uint8_t cbf_base[5]   = { 85 + 0, 85 + 4, 85 + 8, 85 + 12, 85 + 16 };

/* The hot part: the coefficients of a block whose coded_block_flag is 1. The engine is copied into a
   local, so its words stay in registers for the whole block.

   Significance map: one bin per step, no branch on the bins. State st = 0 reads
   significant_coeff_flag[i], st = 1 last_significant_coeff_flag[i]:
     st 0, bin 1: coefficient i is significant, read its last flag next (same i)
     st 1, bin 1: it is the last one - done
     either, bin 0: next position
   The significant positions collect in a bit mask; the levels are then read from the highest bit down
   (clz), as the syntax wants them in reverse scanning order. */

#define DECE(e, ci, cls) (CNT(s, cls), CNTN(s, bins_decision), eng_decision((e), (ci)))
#define BYPE(e, cls)     (CNT(s, cls), CNTN(s, bins_bypass), eng_bypass(e))

/* the levels of the coefficients in mask (bit p = position base + p), highest first; *gt1 / *eq1 count
   the levels > 1 / == 1 read so far in this block. Returns the count, or -1 on a broken stream. */
INLINE int levels32(slice *s, engine *e, int ab, int16_t *blk, uint32_t mask, int base, int *gt1, int *eq1)
{
	int cnt = 0;

	(void)s;                       /* only the statistics use it */

	while (mask) {
		uint32_t p = 31 - clz32(mask), sign;
		int lvl;

		mask &= ~(1u << p);
		if (!DECE(e, ab + (*gt1 ? 0 : (*eq1 < 3 ? 1 + *eq1 : 4)), BC_LEVEL)) {
			lvl = 1;
			(*eq1)++;
		} else {
			int cn = ab + 5 + (*gt1 < 4 ? *gt1 : 4), pre = 1;

			while (pre < 14 && DECE(e, cn, BC_LEVEL))
				pre++;
			if (UNLIKELY(pre == 14)) {
				int k = 0;

				while (BYPE(e, BC_LEVEL)) {
					pre += 1 << k;
					if (++k > 16)
						return -1;
				}
				while (k--)
					pre += BYPE(e, BC_LEVEL) << k;
			}
			lvl = pre + 1;
			(*gt1)++;
		}
		sign = (uint32_t)BYPE(e, BC_LEVEL);
		blk[base + (int)p] = (int16_t)(((uint32_t)lvl ^ (0u - sign)) + sign);
		cnt++;
	}
	return cnt;
}

/* ctxBlockCat 0..4 (n = 4, 15 or 16 coefficients): sig/last context = base + i (chroma DC: min(i, 2)
   is i for its 3 flags). For chroma DC the level contexts would cap at 5 + 3, which 4 coefficients
   never reach, so all five share this code. Coefficient i goes to blk[off + i]. */
INLINE int res16(slice *s, engine *E, int sb, int lb, int ab, int16_t *blk, int off, int n)
{
	uint32_t mask = 0, i = 0, last, st = 0;
	const uint32_t nm1 = (uint32_t)n - 1;
	int gt1 = 0, eq1 = 0, cnt;

	do {
		uint32_t b = (uint32_t)DECE(E, (int)((st ? (uint32_t)lb : (uint32_t)sb) + i), st ? BC_LAST : BC_SIG);

		mask |= (b & (st ^ 1)) << i;
		last = st & b;
		i += b ^ 1;
		st = (st ^ 1) & b;
	} while (!last && i < nm1);
	if (!last)
		mask |= 1u << nm1;
	cnt = levels32(s, E, ab, blk, mask, off, &gt1, &eq1);
	if (UNLIKELY(cnt < 0)) {
		s->error = CABAC_ERR_LEVEL;
		return 0;
	}
	return cnt;
}

/* ctxBlockCat 5, 8x8 luma (frame coded): contexts from table 9-43 by scanning position */
static const uint16_t ctx64[2][64] = {
#define S(i) (402 + i)
	{ S(0),S(1),S(2),S(3),S(4),S(5),S(5),S(4),S(4),S(3),S(3),S(4),S(4),S(4),S(5),S(5),
	  S(4),S(4),S(4),S(4),S(3),S(3),S(6),S(7),S(7),S(7),S(8),S(9),S(10),S(9),S(8),S(7),
	  S(7),S(6),S(11),S(12),S(13),S(11),S(6),S(7),S(8),S(9),S(14),S(10),S(9),S(8),S(6),S(11),
	  S(12),S(13),S(11),S(6),S(9),S(14),S(10),S(9),S(11),S(12),S(13),S(11),S(14),S(10),S(12),S(0) },
#undef S
#define L(i) (417 + i)
	{ L(0),L(1),L(1),L(1),L(1),L(1),L(1),L(1),L(1),L(1),L(1),L(1),L(1),L(1),L(1),L(1),
	  L(2),L(2),L(2),L(2),L(2),L(2),L(2),L(2),L(2),L(2),L(2),L(2),L(2),L(2),L(2),L(2),
	  L(3),L(3),L(3),L(3),L(3),L(3),L(3),L(3),L(4),L(4),L(4),L(4),L(4),L(4),L(4),L(4),
	  L(5),L(5),L(5),L(5),L(6),L(6),L(6),L(6),L(7),L(7),L(7),L(7),L(8),L(8),L(8),L(8) },
#undef L
};

INLINE int res64(slice *s, engine *E, int16_t *blk)
{
	uint32_t lo = 0, hi = 0, i = 0, last, st = 0;
	int gt1 = 0, eq1 = 0, c1, c0;

	do {
		uint32_t b = (uint32_t)DECE(E, ctx64[st][i], st ? BC_LAST : BC_SIG);
		uint32_t bit = (b & (st ^ 1)) << (i & 31);

		lo |= bit & (0u - (uint32_t)(i < 32));
		hi |= bit & (0u - (uint32_t)(i >= 32));
		last = st & b;
		i += b ^ 1;
		st = (st ^ 1) & b;
	} while (!last && i < 63);
	if (!last)
		hi |= 1u << 31;
	c1 = levels32(s, E, 426, blk, hi, 32, &gt1, &eq1);
	c0 = c1 < 0 ? -1 : levels32(s, E, 426, blk, lo, 0, &gt1, &eq1);
	if (UNLIKELY(c0 < 0)) {
		s->error = CABAC_ERR_LEVEL;
		return 0;
	}
	return c1 + c0;
}

/* coded_block_flag contexts. Unavailable neighbours count 1 for intra macroblocks, else 0. */
INLINE int cbf_luma4x4(slice *s, engine *E, int cat, int x, int y)
{
	int a, b;

	a = x ? (s->cbf >> (y * 4 + x - 1)) & 1 : s->availA ? (s->A->cbf >> (y * 4 + 3)) & 1 : s->intra;
	b = y ? (s->cbf >> ((y - 1) * 4 + x)) & 1 : s->availB ? (s->B->cbf >> (12 + x)) & 1 : s->intra;
	return DEC(cbf_base[cat] + a + 2 * b, BC_CBF);
}

INLINE int cbf_dc(slice *s, engine *E, int cat, int bit)
{
	int a = s->availA ? (s->A->dc >> bit) & 1 : s->intra;
	int b = s->availB ? (s->B->dc >> bit) & 1 : s->intra;

	return DEC(cbf_base[cat] + a + 2 * b, BC_CBF);
}

INLINE int cbf_chroma_ac(slice *s, engine *E, int c, int x, int y)
{
	int a, b;

	a = x ? (s->cac >> (c * 4 + y * 2)) & 1 : s->availA ? (s->A->cac >> (c * 4 + y * 2 + 1)) & 1 : s->intra;
	b = y ? (s->cac >> (c * 4 + x)) & 1 : s->availB ? (s->B->cac >> (c * 4 + 2 + x)) & 1 : s->intra;
	return DEC(cbf_base[4] + a + 2 * b, BC_CBF);
}

/* zeroing n int16 values at a 16-byte aligned p (n a multiple of 8): output records and blocks always
   start on a quadword, so the SPU stores whole quadwords instead of calling memset */
#ifdef __SPU__
#define ZERO(p, n) do { vec_uint4 *q_ = (vec_uint4 *)(void *)(p); \
		for (int z_ = 0; z_ < (n) / 8; z_++) q_[z_] = spu_splats(0u); } while (0)
#define ZEROB(p, bytes) ZERO((int16_t *)(void *)(p), (bytes) / 2)
#else
#define ZERO(p, n) memset((p), 0, (size_t)(n) * sizeof(int16_t))
#define ZEROB(p, bytes) memset((p), 0, (bytes))
#endif

/* the residual of the current macroblock, written at *wp */
INLINE void residual(slice *s, engine *E, int i16, int t8, int cbp, int16_t **wp, int16_t *hdr)
{
	int16_t *w = *wp;
	int b8, i, c, coeffs = 0, chroma = cbp >> 4;

	if (i16) {
		ZERO(w, 16);
		if (cbf_dc(s, E, 0, 0)) {
			s->dc |= 1;
			coeffs += res16(s, E, sig_base[0], last_base[0], abs_base[0], w, 0, 16);
			w += 16;
		}
	}
	for (b8 = 0; b8 < 4; b8++) {
		int bx = (b8 & 1) * 2, by = (b8 >> 1) * 2;

		if (!((cbp >> b8) & 1))
			continue;
		if (t8) {
			ZERO(w, 64);
			coeffs += res64(s, E, w);
			w += 64;
			s->cbf |= (uint16_t)(0x33u << (by * 4 + bx));
			continue;
		}
		for (i = 0; i < 4; i++) {
			int x = bx + (i & 1), y = by + (i >> 1);
			int cat = i16 ? 1 : 2;

			if (cbf_luma4x4(s, E, cat, x, y)) {
				s->cbf |= (uint16_t)(1u << (y * 4 + x));
				ZERO(w, 16);
				coeffs += res16(s, E, sig_base[cat], last_base[cat], abs_base[cat], w, i16, i16 ? 15 : 16);
				w += 16;
			}
		}
	}
	if (chroma) {
		for (c = 0; c < 2; c++) {
			if (cbf_dc(s, E, 3, 1 + c)) {
				s->dc |= (uint8_t)(2 << c);
				ZERO(w, 8);
				coeffs += res16(s, E, sig_base[3], last_base[3], abs_base[3], w, 0, 4);
				w += 8;
			}
		}
	}
	if (chroma == 2) {
		for (c = 0; c < 2; c++) {
			for (i = 0; i < 4; i++) {
				if (cbf_chroma_ac(s, E, c, i & 1, i >> 1)) {
					s->cac |= (uint8_t)(1u << (c * 4 + i));
					ZERO(w, 16);
					coeffs += res16(s, E, sig_base[4], last_base[4], abs_base[4], w, 1, 15);
					w += 16;
				}
			}
		}
	}
	hdr[MBH_CBF_LUMA] = (int16_t)s->cbf;
	hdr[MBH_CBF_CHROMA] = (int16_t)(s->dc | s->cac << 3);
	s->st->coeffs += (uint32_t)coeffs;
	*wp = w;
}

/* ---- macroblock layer ----------------------------------------------------------------------------- */

/* B macroblock types 0..21: partition shape (0 16x16, 1 16x8, 2 8x16) and the lists each partition
   uses (bit 0 = L0, bit 1 = L1) */
static const uint8_t b_shape[22] = { 0, 0, 0, 0, 1, 2, 1, 2, 1, 2, 1, 2, 1, 2, 1, 2, 1, 2, 1, 2, 1, 2 };
static const uint8_t b_pred[22][2] = {
	{ 0, 0 }, { 1, 0 }, { 2, 0 }, { 3, 0 }, { 1, 1 }, { 1, 1 }, { 2, 2 }, { 2, 2 }, { 1, 2 }, { 1, 2 },
	{ 2, 1 }, { 2, 1 }, { 1, 3 }, { 1, 3 }, { 2, 3 }, { 2, 3 }, { 3, 1 }, { 3, 1 }, { 3, 2 }, { 3, 2 },
	{ 3, 3 }, { 3, 3 }
};
/* B sub-macroblock types 0..12: lists (0 = direct) and shape (0 8x8, 1 8x4, 2 4x8, 3 4x4) */
static const uint8_t bsub_pred[13] = { 0, 1, 2, 3, 1, 1, 2, 2, 3, 3, 1, 2, 3 };
static const uint8_t bsub_shape[13] = { 0, 0, 0, 0, 1, 2, 1, 2, 1, 2, 3, 3, 3 };

/* the partitions of one shape: 4x4 offset (x, y) and size (w, h), in 4x4 blocks */
static const uint8_t shape_n[4] = { 1, 2, 2, 4 };
static const uint8_t mb_part[3][2][4] = {      /* [16x16, 16x8, 8x16][part]{x, y, w, h} */
	{ { 0, 0, 4, 4 }, { 0, 0, 0, 0 } },
	{ { 0, 0, 4, 2 }, { 0, 2, 4, 2 } },
	{ { 0, 0, 2, 4 }, { 2, 0, 2, 4 } },
};
static const uint8_t sub_part[4][4][4] = {     /* [8x8, 8x4, 4x8, 4x4][part]{x, y, w, h} */
	{ { 0, 0, 2, 2 } },
	{ { 0, 0, 2, 1 }, { 0, 1, 2, 1 } },
	{ { 0, 0, 1, 2 }, { 1, 0, 1, 2 } },
	{ { 0, 0, 1, 1 }, { 1, 0, 1, 1 }, { 0, 1, 1, 1 }, { 1, 1, 1, 1 } },
};
/* the 8x8 blocks a partition covers (bit b8), per shape and partition */
static const uint8_t part_b8[3][2] = { { 15, 0 }, { 3, 12 }, { 5, 10 } };

static void finish_info(slice *s, mb_nb *n)
{
	int l, c, i;

	n->cbf = s->cbf;
	n->dc = s->dc;
	n->cac = s->cac;
	n->refgt0[0] = s->ref[0];
	n->refgt0[1] = s->ref[1];
	for (l = 0; l < 2; l++)
		for (c = 0; c < 2; c++)
			for (i = 0; i < 4; i++) {
				n->mvd_col[l][c][i] = s->mvd[l][c][i * 4 + 3];
				n->mvd_row[l][c][i] = s->mvd[l][c][12 + i];
			}
}

INLINE void parse_mb_e(slice *s, engine *E, mb_nb *n)
{
	cabac_out *o = s->out;
	int16_t *h = o->wp, *w = h + MBH_SIZE;
	const cabac_slice_params *p = s->p;
	int mbt, i16 = 0, inxn = 0, t8 = 0, cbp = 0, i, l, b8;
	int dq = 0;

	ZERO(h, MBH_SIZE);
	ZEROB(n, sizeof(*n));
	s->cbf = 0;
	s->dc = s->cac = 0;
	s->ref[0] = s->ref[1] = 0;
	ZEROB(s->mvd, sizeof(s->mvd));
	h[MBH_ADDR] = (int16_t)s->addr;
	for (i = 0; i < 4; i++) {
		h[MBH_SUB0 + i] = -1;
		h[MBH_REF0 + i] = (int16_t)0xFFFF;
	}
	s->st->mbs++;

	if (s->slice_type != SLICE_I) {
		int inc = (s->availA && !(s->A->flags & MBI_SKIP)) + (s->availB && !(s->B->flags & MBI_SKIP));

		if (DEC((s->slice_type == SLICE_P ? 11 : 24) + inc, BC_SKIP)) {
			n->flags = (uint8_t)(MBI_SKIP | (s->slice_type == SLICE_B ? MBI_DIRECT : 0));
			s->last_dqp_nz = 0;
			s->st->skip++;
			h[MBH_TYPE] = MBT_SKIP;
			h[MBH_QP] = (int16_t)s->qp;
			h[MBH_FLAGS] = MBF_OUT_SKIP;
			h[MBH_LEN] = MBH_SIZE;
			o->wp = w;
			return;
		}
	}

	if (s->slice_type == SLICE_I)
		mbt = mb_type_i(s, E) + 100;           /* 100 + intra type: a common numbering below */
	else if (s->slice_type == SLICE_P)
		mbt = mb_type_p(s, E), mbt = mbt >= 5 ? 100 + mbt - 5 : mbt;
	else
		mbt = mb_type_b(s, E), mbt = mbt >= 23 ? 100 + mbt - 23 : mbt;
	h[MBH_TYPE] = (int16_t)mbt;

	if (mbt >= 100) {                   /* intra */
		int it = mbt - 100;

		s->intra = 1;
		s->st->intra++;
		n->flags = MBI_INTRA;
		if (it == 25) {                 /* I_PCM: byte aligned samples, then a new engine start */
			uint32_t pos = (eng_consumed(E) + 7) >> 3, k;


			s->st->pcm++;
			n->flags |= MBI_PCM;
			n->cbp_l = 15;
			n->cbp_c = 2;
			s->cbf = 0xFFFF;
			s->dc = 7;
			s->cac = 0xFF;
#ifdef CABAC_ENGINE_EXACT
			for (k = 0; k < 384; k++)
				w[k] = (int16_t)E->data[pos + k];
			eng_start(E, pos + 384);
#else
			E->pos = pos;
			for (k = 0; k < 384; k++)
				w[k] = (int16_t)CABAC_SRC_BYTE(E);
			eng_start(E, pos + 384);
#endif
			w += 384;
			s->last_dqp_nz = 0;
			h[MBH_FLAGS] = MBF_OUT_PCM;
			h[MBH_QP] = (int16_t)s->qp;
			h[MBH_CBF_LUMA] = (int16_t)0xFFFF;
			h[MBH_CBF_CHROMA] = 0x7FF;
			finish_info(s, n);
			h[MBH_LEN] = (int16_t)(w - h);
			o->wp = w;
			return;
		}
		if (it == 0) {                  /* I_NxN */
			int nb, k;

			inxn = 1;
			s->st->inxn++;
			n->flags |= MBI_INXN;
			if (p->transform_8x8_mode)
				t8 = t8_flag(s, E);
			nb = t8 ? 4 : 16;
			for (k = 0; k < nb; k++) {
				int m;

				if (DEC(68, BC_INTRA))
					m = 8;
				else {
					m = DEC(69, BC_INTRA);
					m |= DEC(69, BC_INTRA) << 1;
					m |= DEC(69, BC_INTRA) << 2;
				}
				h[MBH_IPRED0 + (k >> 2)] |= (int16_t)(m << ((k & 3) * 4));
			}
		} else {                        /* I_16x16 */
			i16 = 1;
			s->st->i16++;
			n->flags |= MBI_I16;
			cbp = ((it - 1) >= 12 ? 15 : 0) | (((it - 1) >> 2) % 3) << 4;
		}
		h[MBH_CPRED] = (int16_t)chroma_pred(s, E);
		n->cpred_nz = h[MBH_CPRED] != 0;
	} else {                            /* inter */
		int16_t *mv = w;
		int no_sub8x8 = 1;

		s->intra = 0;
		s->st->inter++;
		if (s->slice_type == SLICE_B && mbt == 0) {
			n->flags = MBI_DIRECT;      /* B_Direct_16x16: no prediction syntax */
			if (!p->direct_8x8_inference)
				no_sub8x8 = 0;
		} else if ((s->slice_type == SLICE_P && mbt == 3) || (s->slice_type == SLICE_B && mbt == 22)) {
			int sub[4], pred[4], shape[4];

			for (b8 = 0; b8 < 4; b8++) {
				if (s->slice_type == SLICE_P) {
					sub[b8] = sub_type_p(s, E);
					pred[b8] = 1;
					shape[b8] = sub[b8];
				} else {
					sub[b8] = sub_type_b(s, E);
					pred[b8] = bsub_pred[sub[b8]];
					shape[b8] = bsub_shape[sub[b8]];
				}
				h[MBH_SUB0 + b8] = (int16_t)sub[b8];
				if (pred[b8] ? shape[b8] != 0 : !p->direct_8x8_inference)
					no_sub8x8 = 0;
			}
			for (l = 0; l < 2; l++) {
				int nref = l ? p->num_ref_idx_l1 : p->num_ref_idx_l0;

				for (b8 = 0; b8 < 4; b8++) {
					int r = 0;

					if (!((pred[b8] >> l) & 1))
						continue;
					if (nref > 1)
						r = ref_idx(s, E, l, b8);
					if (r > 0)
						s->ref[l] |= (uint8_t)(1u << b8);
					h[MBH_REF0 + b8] = (int16_t)((h[MBH_REF0 + b8] & ~(0xFF << (8 * l))) | (r << (8 * l)));
				}
			}
			for (l = 0; l < 2; l++)
				for (b8 = 0; b8 < 4; b8++) {
					int k, sh = shape[b8];

					if (!((pred[b8] >> l) & 1))
						continue;
					for (k = 0; k < shape_n[sh]; k++) {
						const uint8_t *q = sub_part[sh][k];

						mvd_part(s, E, l, (b8 & 1) * 2 + q[0], (b8 >> 1) * 2 + q[1], q[2], q[3], &mv);
					}
				}
		} else {
			int shape = s->slice_type == SLICE_P ? (mbt == 0 ? 0 : mbt) : b_shape[mbt];
			int np = shape ? 2 : 1, k;
			int pr[2];

			pr[0] = s->slice_type == SLICE_P ? 1 : b_pred[mbt][0];
			pr[1] = s->slice_type == SLICE_P ? 1 : b_pred[mbt][1];
			for (l = 0; l < 2; l++) {
				int nref = l ? p->num_ref_idx_l1 : p->num_ref_idx_l0;

				for (k = 0; k < np; k++) {
					int r = 0, first = shape == 2 ? k : 2 * k;   /* top-left 8x8 of the partition */
					int cover = part_b8[shape][k];

					if (!((pr[k] >> l) & 1))
						continue;
					if (nref > 1)
						r = ref_idx(s, E, l, first);
					if (r > 0)
						s->ref[l] |= (uint8_t)cover;
					for (b8 = 0; b8 < 4; b8++)
						if ((cover >> b8) & 1)
							h[MBH_REF0 + b8] = (int16_t)((h[MBH_REF0 + b8] & ~(0xFF << (8 * l))) | (r << (8 * l)));
				}
			}
			for (l = 0; l < 2; l++)
				for (k = 0; k < np; k++) {
					const uint8_t *q = mb_part[shape][k];

					if ((pr[k] >> l) & 1)
						mvd_part(s, E, l, q[0], q[1], q[2], q[3], &mv);
				}
		}
		h[MBH_NMVD] = (int16_t)((mv - w) / 2);
		while ((mv - w) & 7)
			*mv++ = 0;
		w = mv;
		cbp = cbp_luma(s, E) | cbp_chroma(s, E) << 4;
		if ((cbp & 15) && p->transform_8x8_mode && no_sub8x8)
			t8 = t8_flag(s, E);
	}
	if (inxn)
		cbp = cbp_luma(s, E) | cbp_chroma(s, E) << 4;

	if (cbp || i16) {
		dq = qp_delta(s, E);
		if (dq < -26 || dq > 25)
			s->error = CABAC_ERR_QP;
		s->qp = (s->qp + dq + 52) % 52;
		residual(s, E, i16, t8, cbp, &w, h);
	}
	s->last_dqp_nz = dq != 0;

	if (t8) {
		n->flags |= MBI_T8;
		s->st->t8++;
	}
	n->cbp_l = (uint8_t)(cbp & 15);
	n->cbp_c = (uint8_t)(cbp >> 4);
	finish_info(s, n);
	h[MBH_CBP] = (int16_t)cbp;
	h[MBH_QP] = (int16_t)s->qp;
	h[MBH_FLAGS] = (int16_t)(t8 ? MBF_OUT_T8 : 0);
	h[MBH_LEN] = (int16_t)(w - h);
	o->wp = w;
}

/* the engine stays in a local for the whole macroblock: with every syntax function inlined, its
   words live in registers instead of being loaded and stored around every bin */
static void parse_mb(slice *s, mb_nb *n)
{
	engine eng = s->e;

	parse_mb_e(s, &eng, n);
	s->e = eng;
}

int FN(cabac_parse_slice)(const cabac_slice_params *p, const uint8_t *data, cabac_out *out, cabac_stats *st)
{
	static slice sl;                   /* big: keep it off the (SPU) stack */
	slice *s = &sl;
	engine *E = &s->e;
	int total, end = 0;

	memset(st, 0, sizeof(*st));
	if (p->mb_width < 1 || p->mb_width > CABAC_MAX_MB_W || p->mb_height < 1 ||
	    (p->slice_type != SLICE_P && p->slice_type != SLICE_B && p->slice_type != SLICE_I)) {
		st->error = CABAC_ERR_PARAMS;
		return st->error;
	}
	s->p = p;
	s->st = st;
	s->out = out;
	s->slice_type = p->slice_type;
	s->mb_w = p->mb_width;
	s->qp = p->slice_qp;
	s->last_dqp_nz = 0;
	s->error = 0;
#ifdef CABAC_ENGINE_EXACT
	s->e.data = data;
	s->e.nbits = (uint32_t)p->data_bytes * 8;
#else
	eng_tables();
	s->e.data = data;
#endif
	init_contexts(s);
	eng_start(&s->e, 0);

	total = p->mb_width * p->mb_height;
	for (s->addr = p->first_mb; s->addr < total; s->addr++) {
		mb_nb cur;
		int16_t *w0;

		s->mb_x = s->addr % s->mb_w;
		s->mb_y = s->addr / s->mb_w;
		s->availA = s->mb_x > 0 && s->addr - 1 >= p->first_mb;
		s->availB = s->mb_y > 0 && s->addr - s->mb_w >= p->first_mb;
		s->A = &s->left;
		s->B = &s->top[s->mb_x];
		if (out->end - out->wp < CABAC_MB_ROOM)
			out->flush(out);
		w0 = out->wp;
		parse_mb(s, &cur);
		st->out_values += (uint32_t)(out->wp - w0);
		s->left = cur;
		s->top[s->mb_x] = cur;
		if (s->error)
			break;
		end = TERM();
		if (end)
			break;
	}
	st->consumed_bits = eng_consumed(&s->e);
	/* The spec's encoder flush (9.3.4.5) makes the decoder's last bit the rbsp_stop_one_bit. x264
	   ends the arithmetic codeword on a byte and writes the stop bit after it, so the decoder stops
	   0..7 bits before the stop bit. Either way: end_of_slice_flag after the picture's last
	   macroblock, and nothing but the trailing bits left. */
	st->end_gap = p->stop_bit + 1 - (int32_t)st->consumed_bits;
	st->end_ok = end && !s->error && st->end_gap >= 0 && st->end_gap <= 7 &&
	             (p->first_mb != 0 || s->addr == total - 1);
	if (s->error)
		st->error = s->error;
	else if (!end)
		st->error = CABAC_ERR_OVERRUN;
	out->flush(out);
	return st->error;
}
