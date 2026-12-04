/* TEE HEVC - CABAC: the arithmetic decoding engine (9.3.4.3) and the context variables of every version 1 syntax
 * element (9.3.2.2). Owner: leaf "parser". Used by hevc_ctu.c; hevc/mac/test_cabac.c checks it bin for bin against a
 * literal clause-by-clause engine.
 *
 * Engine layout (the production engine, meant to be ported to the SPU as it is):
 *   rs   ivlCurrRange << 23: bit 31 is set whenever the engine is normalised (ivlCurrRange 256 .. 510)
 *   v    ivlOffset << 23, and below it k "fresh" bits that are already loaded but not yet part of ivlOffset
 *   k    number of fresh bits, 8 .. 23 between two bins (topped up by 16 bits when it falls below 8)
 * A decision is a table lookup and selects without a branch (rangeTabLps by state and qRangeIdx, the next state by
 * state and MPS / LPS), the renormalisation one count-leading-zeros and two shifts. Since the fresh bits lie below
 * the 9 bits of ivlOffset, every comparison of v with a range (range << 23) gives the same result as the spec's
 * comparison of ivlOffset, so the fresh bits never change a bin; they only save reads. The bits the spec has read
 * into ivlOffset (read_bits in 9.3.2.5 and RenormD) are pos * 8 - k: hevc_cabac_bitpos.
 *
 * A context variable is one byte s = pStateIdx << 1 | valMps (0 .. 125 after initialisation).
 *
 * The SPU flavour (HEVC_SPU: the SPU entropy program and its Mac simulation) decodes the same bins with the same
 * arithmetic, laid out for the SPU's quadword registers and local store:
 *  - rs, v and k are quadwords (the value in word 0), so that the bin path stays in vector registers;
 *  - a context variable is one quadword (hevc_ctx_t: its state's four LPS ranges << 23 with the state in the low bits,
 *    hevc_cabac_lpsq): a decision reads its LPS range by rotating the quadword (no table look-up after the context's
 *    load) and stores its new state without a read-modify-write (one select of the state's two successors,
 *    hevc_cabac_nextq);
 *  - runs of bypass bins (signs, coeff_abs_level_remaining) are decoded up to 8 at a time as one quotient
 *    (hevc_cabac_peek8 / hevc_cabac_skip with the reciprocals hevc_cabac_rcp);
 *  - the engine reads the slice data through the program's source at absolute positions in the slice data, 16 bits at
 *    even positions (one byte first when a substream starts at an odd byte), so that no 16-bit read crosses a
 *    quadword: HEVC_CABAC_FAST16(pos) reads where pos + 2 <= lim (lim: the end of what the program's ring holds and of
 *    the substream), HEVC_CABAC_SLOW16(c) (out of line) does the rest - the next chunk, zeros past the substream's end
 *    - and sets a new lim; it must not let the engine's address escape (an engine copied into a function's local then
 *    stays in registers: everything on the bin path is always_inline). pos / end / hevc_cabac_bitpos are then
 *    absolute.
 * Fresh bits are loaded in another rhythm than in the Mac engine, which by the argument above changes no bin and no
 * bit position. */
#ifndef HEVC_CABAC_H
#define HEVC_CABAC_H

#include <stddef.h>
#include <stdint.h>

#ifdef HEVC_SPU
#include <spu_intrinsics.h>
#include "spe_simd.h"                        /* (hevc/ps3/spu_entropy: quadword helpers, the same on the Mac) */
typedef vec_uint4 hevc_ctx_t;                /* one quadword per context variable: hevc_cabac_lpsq[its state] */
extern vec_uint4 hevc_cabac_lpsq[128];
#define HEVC_CTX_STATE(c)   ((spu_extract((c), 0) >> 5) & 127)
#define HEVC_CTX_MAKE(st)   (hevc_cabac_lpsq[(st) & 127])
#else
typedef uint8_t hevc_ctx_t;                  /* one byte per context variable */
#define HEVC_CTX_STATE(c)   ((uint32_t)(c))
#define HEVC_CTX_MAKE(st)   ((uint8_t)(st))
#endif

/* ---- context variables: offsets of each syntax element's contexts in one array (ctxInc is added) ------------------
   The contexts of one element are shared by the syntax elements named together (e.g. sao_merge_left_flag and
   sao_merge_up_flag, ref_idx_l0 and ref_idx_l1, mvp_l0_flag and mvp_l1_flag), as Table 9-4 assigns them. */
enum {
	HEVC_CTX_SAO_MERGE = 0,          /* sao_merge_left_flag, sao_merge_up_flag                      1 */
	HEVC_CTX_SAO_TYPE = 1,           /* sao_type_idx_luma, sao_type_idx_chroma (first bin)          1 */
	HEVC_CTX_SPLIT_CU = 2,           /* split_cu_flag, ctxInc 0..2 (9.3.4.2.2)                      3 */
	HEVC_CTX_TQ_BYPASS = 5,          /* cu_transquant_bypass_flag                                   1 */
	HEVC_CTX_SKIP = 6,               /* cu_skip_flag, ctxInc 0..2 (9.3.4.2.2)                       3 */
	HEVC_CTX_PRED_MODE = 9,          /* pred_mode_flag                                              1 */
	HEVC_CTX_PART_MODE = 10,         /* part_mode bins 0, 1, 2 (log2CbSize == MinCbLog2SizeY), 3 (AMP) 4 */
	HEVC_CTX_PREV_INTRA = 14,        /* prev_intra_luma_pred_flag                                   1 */
	HEVC_CTX_CHROMA_PRED = 15,       /* intra_chroma_pred_mode (first bin)                          1 */
	HEVC_CTX_RQT_ROOT_CBF = 16,      /* rqt_root_cbf                                                1 */
	HEVC_CTX_MERGE_FLAG = 17,        /* merge_flag                                                  1 */
	HEVC_CTX_MERGE_IDX = 18,         /* merge_idx (first bin)                                       1 */
	HEVC_CTX_INTER_PRED = 19,        /* inter_pred_idc, ctxInc CtDepth or 4                         5 */
	HEVC_CTX_REF_IDX = 24,           /* ref_idx_l0, ref_idx_l1 (bins 0, 1)                          2 */
	HEVC_CTX_MVP_FLAG = 26,          /* mvp_l0_flag, mvp_l1_flag                                    1 */
	HEVC_CTX_SPLIT_TU = 27,          /* split_transform_flag, ctxInc 5 - log2TrafoSize              3 */
	HEVC_CTX_CBF_LUMA = 30,          /* cbf_luma, ctxInc trafoDepth == 0 ? 1 : 0                    2 */
	HEVC_CTX_CBF_CHROMA = 32,        /* cbf_cb, cbf_cr, ctxInc trafoDepth (0..3 in 4:2:0)           4 */
	HEVC_CTX_MVD_GT0 = 36,           /* abs_mvd_greater0_flag[0], [1]                               1 */
	HEVC_CTX_MVD_GT1 = 37,           /* abs_mvd_greater1_flag[0], [1]                               1 */
	HEVC_CTX_QP_DELTA = 38,          /* cu_qp_delta_abs: bin 0 ctxInc 0, bins 1..4 ctxInc 1         2 */
	HEVC_CTX_TSKIP = 40,             /* transform_skip_flag: luma, chroma                           2 */
	HEVC_CTX_LAST_X = 42,            /* last_sig_coeff_x_prefix (9.3.4.2.3)                        18 */
	HEVC_CTX_LAST_Y = 60,            /* last_sig_coeff_y_prefix                                    18 */
	HEVC_CTX_CSBF = 78,              /* coded_sub_block_flag (9.3.4.2.4)                            4 */
	HEVC_CTX_SIG = 82,               /* sig_coeff_flag (9.3.4.2.5): 27 luma + 15 chroma            42 */
	HEVC_CTX_GT1 = 124,              /* coeff_abs_level_greater1_flag (9.3.4.2.6): 16 + 8          24 */
	HEVC_CTX_GT2 = 148,              /* coeff_abs_level_greater2_flag (9.3.4.2.7): 4 + 2            6 */
	HEVC_CTX_N = 154,                /* context variables of version 1 */
	HEVC_CTX_ALLOC = 160             /* array size (multiple of 16 for quadword copies) */
};

/* initType (9.3.2.2): I 0; P cabac_init_flag ? 2 : 1; B cabac_init_flag ? 1 : 2. slice_type: HEVC_SLICE_* */
int hevc_cabac_init_type(int slice_type, int cabac_init_flag);

/* 9.3.2.2: initialise the HEVC_CTX_N context variables for initType and SliceQpY (ctx[HEVC_CTX_ALLOC]) */
void hevc_cabac_init_contexts(hevc_ctx_t *ctx, int init_type, int slice_qp);

/* initValue of context ctx_idx (0 .. HEVC_CTX_N - 1) for initType (Tables 9-5 ff.); 154 where an element has no
   context for that initType (it is never decoded there) */
int hevc_cabac_init_value(int init_type, int ctx_idx);

/* the spec's state tables (9.3.4.3.2): rangeTabLps[pStateIdx][qRangeIdx], transIdxLps, transIdxMps */
extern const uint8_t hevc_cabac_range_tab_lps[64][4];
extern const uint8_t hevc_cabac_trans_idx_lps[64];
extern const uint8_t hevc_cabac_trans_idx_mps[64];

#ifndef HEVC_SPU
/* ---- the production engine --------------------------------------------------------------------------------------- */
typedef struct {
	uint32_t rs;                             /* ivlCurrRange << 23 */
	uint32_t v;                              /* ivlOffset << 23 | k fresh bits */
	int32_t k;                               /* fresh bits below ivlOffset */
	uint32_t pos;                            /* bytes loaded from buf (bytes at pos >= len load as 0) */
	uint32_t len;                            /* bytes of the substream */
	const uint8_t *buf;                      /* first byte of the substream */
	uint32_t n_ctx, n_byp, n_term;           /* bins decoded (statistics) */
} hevc_cabac;

/* engine tables, built from the spec's tables by hevc_cabac_tables() (idempotent; hevc_cabac_start calls it):
   lps[s][q] = rangeTabLps[s >> 1][q] << 23, next[s][0] = state s after an LPS, next[s][1] = after an MPS */
extern uint32_t hevc_cabac_lps[128][4];
extern uint8_t hevc_cabac_next[128][2];
void hevc_cabac_tables(void);

/* 9.3.2.5: initialisation of the arithmetic decoding engine at buf[0] (ivlCurrRange = 510, ivlOffset = read_bits(9));
   len bytes belong to the substream, reads past them give zero bits. The bin counters are kept. Returns 0, or -1
   when ivlOffset is 510 or 511 (which 9.3.2.5 forbids). */
int hevc_cabac_start(hevc_cabac *c, const uint8_t *buf, uint32_t len);

/* bits read into ivlOffset since hevc_cabac_start (9 after the start): the bit after the last bit read */
static inline uint32_t hevc_cabac_bitpos(const hevc_cabac *c)
{
	return c->pos * 8u - (uint32_t)c->k;
}

/* 16 more fresh bits below the k fresh bits (k <= 7 on entry; also used by hevc_cabac_start with k < 0) */
static inline void hevc_cabac_refill(hevc_cabac *c)
{
	uint32_t w = 0;

	if (c->pos < c->len)
		w = (uint32_t)c->buf[c->pos] << 8;
	if (c->pos + 1 < c->len)
		w |= c->buf[c->pos + 1];
	c->pos += 2;
	c->v |= w << (7 - c->k);
	c->k += 16;
}

/* 9.3.4.3.2 DecodeDecision with RenormD (9.3.4.3.3); *ctx is the context variable (updated). Returns binVal. */
static inline int hevc_cabac_decision(hevc_cabac *c, uint8_t *ctx)
{
	const uint32_t s = *ctx;
	const uint32_t lps = hevc_cabac_lps[s][(c->rs >> 29) & 3];      /* qRangeIdx = (ivlCurrRange >> 6) & 3 */
	const uint32_t rmps = c->rs - lps;                              /* ivlCurrRange - ivlLpsRange */
	const uint32_t mps = 0u - (uint32_t)(c->v < rmps);              /* all ones: ivlOffset < ivlCurrRange (MPS) */
	const uint32_t r = (lps & ~mps) | (rmps & mps);
	const int sh = __builtin_clz(r);                                /* RenormD: shifts until ivlCurrRange >= 256 */

	c->v = ((c->v - rmps) & ~mps) | (c->v & mps);
	*ctx = hevc_cabac_next[s][mps & 1];
	c->rs = r << sh;
	c->v <<= sh;
	c->k -= sh;
	if (c->k < 8)
		hevc_cabac_refill(c);
	c->n_ctx++;
	return (int)((s ^ ~mps) & 1);                                   /* MPS: valMps, LPS: !valMps */
}

/* 9.3.4.3.4 DecodeBypass */
static inline int hevc_cabac_bypass(hevc_cabac *c)
{
	const uint32_t half = c->rs >> 1;                               /* (ivlOffset << 1 | bit) >= ivlCurrRange */
	const uint32_t one = 0u - (uint32_t)(c->v >= half);

	c->v = (c->v - (half & one)) << 1;
	c->k -= 1;
	if (c->k < 8)
		hevc_cabac_refill(c);
	c->n_byp++;
	return (int)(one & 1);
}

/* n (0 .. 32) bypass bins, the first one in the most significant bit (FL / suffix binarisations) */
static inline uint32_t hevc_cabac_bypass_bits(hevc_cabac *c, int n)
{
	uint32_t x = 0;

	while (n-- > 0)
		x = x << 1 | (uint32_t)hevc_cabac_bypass(c);
	return x;
}

/* 9.3.4.3.5 DecodeTerminate: binVal 1 leaves the engine as it is (the caller then reads hevc_cabac_bitpos, the
   position after the last bit read, and re-initialises at a later byte), binVal 0 renormalises */
static inline int hevc_cabac_terminate(hevc_cabac *c)
{
	const uint32_t r = c->rs - (2u << 23);
	int sh;

	c->n_term++;
	if (c->v >= r)
		return 1;
	sh = __builtin_clz(r);                                          /* 0 or 1 */
	c->rs = r << sh;
	c->v <<= sh;
	c->k -= sh;
	if (c->k < 8)
		hevc_cabac_refill(c);
	return 0;
}

#else /* HEVC_SPU */
/* ---- the SPU flavour of the engine (see the top) --------------------------------------------------------------
   Its words rs, v and k are quadwords (the value in word 0, the other words don't matter): the bin path is then
   quadword code from end to end - with scalar words GCC moves every value between its scalar and its vector view
   (selb, fsm, the context's rotation), copies that sit on the range's chain of dependencies. */
typedef struct {
	vec_uint4 rs;                            /* ivlCurrRange << 23 */
	vec_uint4 v;                             /* ivlOffset << 23 | k fresh bits */
	vec_uint4 k;                             /* fresh bits below ivlOffset (8 .. 23 between bins) */
	uint32_t pos;                            /* the next byte to load (absolute in the slice data; even after the
	                                            start) */
	uint32_t lim;                            /* 16 bits at pos load fast while pos + 2 <= lim */
	uint32_t end;                            /* the end of the substream (absolute): bytes at or past it load as 0 */
	uint32_t n_ctx, n_byp, n_term;           /* bins decoded (statistics) */
} hevc_cabac;

/* tables (hevc_cabac_tables): the context variable of state s, lpsq[s] = { rangeTabLps[s >> 1][q] << 23 | s << 5 :
   q = 0 .. 3 } (the four LPS ranges, picked by rotating the quadword, and the state below them); and its successors,
   nextq[2 s] = lpsq[the state after an LPS], nextq[2 s + 1] = lpsq[the state after an MPS] (s << 5: the pair's
   byte offset). A decision then needs no table look-up after its context's load: the LPS range is in the quadword,
   the new quadword one select of the pair it can fetch at once. */
extern vec_uint4 hevc_cabac_nextq[256];
/* floor((2^24 - 1) / R) for ivlCurrRange R = 256 .. 511 (index R - 256): bypass bins 8 at a time */
extern uint16_t hevc_cabac_rcp[256];
void hevc_cabac_tables(void);

#if !defined(HEVC_CABAC_FAST16) || !defined(HEVC_CABAC_SLOW16)
#error "the SPU flavour of the engine needs the program's HEVC_CABAC_FAST16(pos) and HEVC_CABAC_SLOW16(c)"
#endif

/* 9.3.2.5 at byte pos (absolute) of a substream that ends at byte end; -1 for ivlOffset 510 / 511 */
int hevc_cabac_start_at(hevc_cabac *c, uint32_t pos, uint32_t end);

static inline uint32_t hevc_cabac_bitpos(const hevc_cabac *c)
{
	return c->pos * 8u - spu_extract(c->k, 0);
}

static inline uint32_t hevc_cabac_clz(uint32_t x)
{
	return spu_extract(spu_cntlz(spu_promote(x, 0)), 0);
}

/* 16 more fresh bits below the k fresh bits (k <= 7 on entry; pos even) */
static inline __attribute__((always_inline)) void hevc_cabac_refill(hevc_cabac *c)
{
	const uint32_t w = __builtin_expect(c->pos + 2 <= c->lim, 1) ? HEVC_CABAC_FAST16(c->pos) : HEVC_CABAC_SLOW16(c);

	c->pos += 2;
	c->v = c->v | (spe_promote32(w) << (spe_splat32(7) - c->k));
	c->k = c->k + spe_splat32(16);
}

static inline __attribute__((always_inline)) void hevc_cabac_refill_if(hevc_cabac *c)
{
	if (__builtin_expect(spu_extract(c->k, 0) < 8, 0))
		hevc_cabac_refill(c);
}

/* the decision with its bin as a mask (all ones: binVal 1), for the parser's bit masks: valMps's mask is known before
   the compare, the bin is one eqv after it */
static inline __attribute__((always_inline)) uint32_t hevc_cabac_decision_m(hevc_cabac *c, hevc_ctx_t *ctx)
{
	const hevc_ctx_t cq = *ctx;
	const uint32_t w = spu_extract(cq, 0);
	const uint32_t vm = 0u - ((w >> 5) & 1);                        /* valMps as a mask */
	const hevc_ctx_t *nx = (const hevc_ctx_t *)(const void *)((const char *)hevc_cabac_nextq + (w & 0xFFFu));
	const vec_uint4 lps = spu_rlqwbyte(cq, (int)((spu_extract(c->rs, 0) >> 27) & 12)) & spe_splat32(0xFF800000u);
	const vec_uint4 rmps = c->rs - lps;
	const vec_uint4 mps = spe_cgt32u(rmps, c->v);                  /* all ones: MPS */
	const vec_uint4 r = spe_sel32(lps, rmps, mps);
	const vec_uint4 sh = spu_cntlz(r);

	c->v = spe_sel32(c->v - rmps, c->v, mps) << sh;
	*ctx = spe_sel32(nx[0], nx[1], spe_maskw(spu_extract(mps, 0)));
	c->rs = r << sh;
	c->k = c->k - sh;
	hevc_cabac_refill_if(c);
	c->n_ctx++;
	return ~(spu_extract(mps, 0) ^ vm);                             /* MPS: valMps, LPS: !valMps */
}

static inline __attribute__((always_inline)) int hevc_cabac_decision(hevc_cabac *c, hevc_ctx_t *ctx)
{
	return (int)(hevc_cabac_decision_m(c, ctx) & 1);
}

static inline __attribute__((always_inline)) int hevc_cabac_bypass(hevc_cabac *c)
{
	const vec_uint4 half = c->rs >> 1;
	const vec_uint4 one = ~spe_cgt32u(half, c->v);                /* ivlOffset (<< 1 | bit) >= ivlCurrRange */

	c->v = (c->v - (half & one)) << 1;
	c->k = c->k - spe_splat32(1);
	hevc_cabac_refill_if(c);
	c->n_byp++;
	return (int)(spu_extract(one, 0) & 1);
}

/* n (0 .. 8) bypass bins in a row, the first in the most significant bit: between bins the engine holds at least 8
   fresh bits, so the run needs no refill until its end (ivlCurrRange does not change in bypass decoding) */
static inline __attribute__((always_inline)) uint32_t hevc_cabac_bypass_run(hevc_cabac *c, int n)
{
	const vec_uint4 half = c->rs >> 1;
	vec_uint4 v = c->v;
	uint32_t x = 0;

	for (int i = 0; i < n; i++) {
		const vec_uint4 one = ~spe_cgt32u(half, v);

		v = (v - (half & one)) << 1;
		x = x << 1 | (spu_extract(one, 0) & 1);
	}
	c->v = v;
	c->k = c->k - spe_splat32((uint32_t)n);
	c->n_byp += (uint32_t)n;
	hevc_cabac_refill_if(c);
	return x;
}

/* The next 8 bypass bins without consuming them, the first in bit 7. Bypass decoding is the binary long division of
   the offset by ivlCurrRange R, which bypass bins do not change: n bins are floor(V / R) with V = ivlOffset << n | the
   next n bits (V < R << n). The engine has the 8 bits between bins (k >= 8), v >> 15 is V for n = 8. The quotient
   (< 256) from the reciprocal: q = ((V >> 1) * rcp[R]) >> 23 is floor(V / R) or one less (the error of the two
   truncations is below 1 / 256 + 2^16 / 2^23), so one correction makes it exact. */
static inline __attribute__((always_inline)) uint32_t hevc_cabac_peek8(const hevc_cabac *c)
{
	const uint32_t r = spu_extract(c->rs, 0) >> 23, v = spu_extract(c->v, 0) >> 15;
	const uint32_t q = spe_mulu16(v >> 1, hevc_cabac_rcp[r & 255]) >> 23;

	return q + (v - spe_mulu16(q, r) >= r);
}

/* the first n (0 .. 8) of the 8 bins peeked as q decoded: after bins b1 .. bn the offset is 2^n ivlOffset - R * (b1 ..
   bn as a number), here mod 2^32 (the result fits) */
static inline __attribute__((always_inline)) void hevc_cabac_skip(hevc_cabac *c, uint32_t q, int n)
{
	c->v = (c->v << n) - spe_promote32(spe_mulu16(q >> (8 - n), spu_extract(c->rs, 0) >> 23) << 23);
	c->k = c->k - spe_splat32((uint32_t)n);
	c->n_byp += (uint32_t)n;
	hevc_cabac_refill_if(c);
}

/* n (0 .. 16) bypass bins, the first in the most significant bit, 8 at a time */
static inline __attribute__((always_inline)) uint32_t hevc_cabac_bypass_n16(hevc_cabac *c, int n)
{
	uint32_t q = hevc_cabac_peek8(c), x;

	if (__builtin_expect(n <= 8, 1)) {
		hevc_cabac_skip(c, q, n);
		return q >> (8 - n);
	}
	hevc_cabac_skip(c, q, 8);
	x = q << (n - 8);
	q = hevc_cabac_peek8(c);
	hevc_cabac_skip(c, q, n - 8);
	return x | q >> (16 - n);
}

static inline __attribute__((always_inline)) uint32_t hevc_cabac_bypass_bits(hevc_cabac *c, int n)
{
	uint32_t x = 0;

	while (__builtin_expect(n > 8, 0)) {
		x = x << 8 | hevc_cabac_bypass_run(c, 8);
		n -= 8;
	}
	return x << n | hevc_cabac_bypass_run(c, n);
}

static inline __attribute__((always_inline)) int hevc_cabac_terminate(hevc_cabac *c)
{
	const vec_uint4 r = c->rs - spe_splat32(2u << 23);
	vec_uint4 sh;

	c->n_term++;
	if (spu_extract(c->v, 0) >= spu_extract(r, 0))
		return 1;
	sh = spu_cntlz(r);
	c->rs = r << sh;
	c->v = c->v << sh;
	c->k = c->k - sh;
	hevc_cabac_refill_if(c);
	return 0;
}
#endif /* HEVC_SPU */

#endif
