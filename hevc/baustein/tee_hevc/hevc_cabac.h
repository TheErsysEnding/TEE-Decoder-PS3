/* TEE HEVC building block - made by hevc/baustein/make_baustein.sh from hevc/common/hevc_cabac.h; do not edit here: change the
   project's file and run the script again. */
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
 *  - rs, v and k are quadwords (the value in word 0), so that the bin path stays in vector registers; v is a window
 *    of 128 bits (ivlOffset and up to 119 fresh bits), refilled about once per 100 bits, and not at all inside the
 *    hot loops (they make room for their bins first);
 *  - a context variable is one quadword (hevc_ctx_t: its state's four LPS ranges << 23 with the state in the low bits,
 *    hevc_cabac_lpsq): a decision reads its LPS range by rotating the quadword (no table look-up after the context's
 *    load) and stores its new state without a read-modify-write (one select of the state's two successors,
 *    hevc_cabac_nextq, addressed by the quadword itself);
 *  - runs of bypass bins (signs, coeff_abs_level_remaining) are decoded up to 8 at a time as one quotient
 *    (hevc_cabac_peek8 / hevc_cabac_skip with the reciprocals hevc_cabac_rcp);
 *  - the engine reads the slice data through the program's source at absolute positions in the slice data, 16 bytes
 *    at a time (any position): HEVC_CABAC_FAST128(pos) reads where pos + 16 <= lim (lim: the end of what the
 *    program's ring holds and of the substream), HEVC_CABAC_SLOW128(c) (out of line) does the rest - the next chunk,
 *    zeros past the substream's end - and sets a new lim; it must not let the engine's address escape (an engine
 *    copied into a function's local then stays in registers: everything on the bin path is always_inline). pos / end
 *    / hevc_cabac_bitpos are then absolute.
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
#define HEVC_CTX_STATE(c)   ((spu_extract((c), 0) >> 4) & 127)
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
   Its words are quadwords, so that the bin path stays in vector registers:
     rs  word 0: ivlCurrRange << 23; words 1 .. 3 zero (every update keeps them zero: the arithmetic on rs is lane by
         lane, and the bits rs gives v - its MPS range, half of it - must leave v's lower words alone)
     v   the 128-bit window: ivlOffset in its top 9 bits (word 0, bits 31 .. 23), below them the k fresh bits, below
         those only zeros or the slice data's following bits (a refill ORs the same bits over them again). A decision
         renormalises the whole window by one shlqbi (at most 6 bits), so that the window holds up to 119 fresh bits
     k   word 0: the fresh bits
   Between syntax elements the engine holds at least 8 fresh bits: every function below that ends a run of bins
   refills when fewer are left, and a refill fills the window up (14 bytes when k < 8: k >= 112 after it), so that
   only about one in 100 bits costs a refill. The hot sequences call the decisions that do not refill (_u, dec_q,
   dec_si): their caller makes room first (hevc_cabac_need), for the most bits the sequence can take - a decision
   takes at most 6 bits (rangeTabLps >= 6 for every state a context can reach), a bypass bin 1, a terminate 1. */
typedef struct {
	vec_uint4 rs;                            /* ivlCurrRange << 23 (word 0) */
	vec_uint4 v;                             /* the window */
	vec_uint4 k;                             /* fresh bits in the window (word 0) */
	uint32_t pos;                            /* the next byte of the slice data not in the window (absolute) */
	uint32_t lim;                            /* 16 bytes at pos load fast while pos + 16 <= lim */
	uint32_t end;                            /* the end of the substream (absolute): bytes at or past it load as 0 */
	uint32_t n_ctx, n_byp, n_term;           /* bins decoded (statistics) */
	uint32_t n_sb;                           /* coded sub-blocks of residual_coding (statistics: with the slice's) */
} hevc_cabac;

/* tables (hevc_cabac_tables): the context variable of state s, lpsq[s] = { rangeTabLps[s >> 1][q] << 23 | s << 4 |
   valMps * 15 : q = 0 .. 3 } (the four LPS ranges, picked by rotating the quadword, below them the state's byte
   offset in the successor tables and valMps in bits 3 .. 0); its successors next0q[s] = lpsq[the state after an LPS],
   next1q[s] = lpsq[the state after an MPS]. A decision then needs no table look-up after its context's load: the LPS
   range is in the quadword, and its word 0 itself addresses the successors (lqx: the local store's addresses wrap at
   256 KB, so the LPS range above bit 18 drops out, and a quadword load ignores bits 3 .. 0); the new quadword is one
   select of the two. (next0q, next1q: the halves of nextq) */
extern vec_uint4 hevc_cabac_nextq[256];
#define HEVC_CABAC_NEXT0Q (hevc_cabac_nextq)
#define HEVC_CABAC_NEXT1Q (hevc_cabac_nextq + 128)
#ifdef __SPU__
#define HEVC_CABAC_SUCC(t, w)  (*(const vec_uint4 *)(const void *)((uintptr_t)(t) + (w)))
#else
#define HEVC_CABAC_SUCC(t, w)  ((t)[((w) >> 4) & 127])
#endif
/* floor((2^24 - 1) / R) for ivlCurrRange R = 256 .. 511 (index R - 256): bypass bins 8 at a time */
extern uint16_t hevc_cabac_rcp[256];
void hevc_cabac_tables(void);

#if !defined(HEVC_CABAC_FAST128) || !defined(HEVC_CABAC_SLOW128)
#error "the SPU flavour of the engine needs the program's HEVC_CABAC_FAST128(pos) and HEVC_CABAC_SLOW128(c)"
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

/* word 0 alone of a quadword (the masks of the lane-0 arithmetic) */
#define HEVC_CABAC_W0(x) ((vec_uint4){ (x), 0, 0, 0 })

/* the window filled up: the whole bytes that fit below the k fresh bits (k <= 111). The chunk's 16 bytes are loaded
   first (the fast read has no side effect) and replaced on the rare slow path: the common path then has no taken
   branch, whatever block order GCC picks for the paths that come here. */
static inline __attribute__((always_inline)) void hevc_cabac_refill(hevc_cabac *c)
{
	const uint32_t k = spu_extract(c->k, 0), nb = (119u - k) >> 3;
	vec_uint4 d = HEVC_CABAC_FAST128(c->pos);

	if (__builtin_expect(c->pos + 16 > c->lim, 0))
		d = HEVC_CABAC_SLOW128(c);

	c->v = c->v | spe_shr128(d, 9u + k);         /* the slice data's bit at pos into the bit after the fresh ones */
	c->k = c->k + spe_splat32(nb << 3);
	c->pos += nb;
}

/* at least n fresh bits (n <= 112) */
static inline __attribute__((always_inline)) void hevc_cabac_need(hevc_cabac *c, uint32_t n)
{
	if (__builtin_expect(spu_extract(c->k, 0) < n, 0))
		hevc_cabac_refill(c);
}

static inline __attribute__((always_inline)) void hevc_cabac_refill_if(hevc_cabac *c)
{
	hevc_cabac_need(c, 8);
}

/* the decision with its bin as a mask (all ones: binVal 1), for the parser's bit masks: valMps's mask is known before
   the compare, the bin is one eqv after it. No refill (at most 6 bits). */
static inline __attribute__((always_inline)) uint32_t hevc_cabac_decision_mu(hevc_cabac *c, hevc_ctx_t *ctx)
{
	const hevc_ctx_t cq = *ctx;
	const uint32_t w = spu_extract(cq, 0);
	const uint32_t vm = 0u - (w & 1);                               /* valMps as a mask */
	const vec_uint4 n0 = HEVC_CABAC_SUCC(HEVC_CABAC_NEXT0Q, w), n1 = HEVC_CABAC_SUCC(HEVC_CABAC_NEXT1Q, w);
	const vec_uint4 lps = spu_rlqwbyte(cq, (int)((spu_extract(c->rs, 0) >> 27) & 12)) & HEVC_CABAC_W0(0xFF800000u);
	const vec_uint4 rmps = c->rs - lps;                             /* (words 1 .. 3: 0) */
	const vec_uint4 mps = spe_cgt32u(rmps, c->v);                  /* all ones: MPS (words 1 .. 3: 0) */
	const vec_uint4 r = spe_sel32(lps, rmps, mps);
	const vec_uint4 sh = spu_cntlz(r);                              /* (words 1 .. 3: 32) */

	c->v = spe_shl128b(spe_sel32(c->v - rmps, c->v, mps), spu_extract(sh, 0));
	*ctx = spe_sel32(n0, n1, spe_maskw(spu_extract(mps, 0)));
	c->rs = spe_shl32(r, sh);
	c->k = c->k - sh;
	c->n_ctx++;
	return ~(spu_extract(mps, 0) ^ vm);                             /* MPS: valMps, LPS: !valMps */
}

/* the decision of a context held in a register (cq: its value) for the hot sequences of the residual coding: the
   context's new value to *nw, the MPS mask in every word to *m (for selects over whole contexts), the MPS mask in
   word 0 as the result. No refill and no bin count (the sequences count their bins at once). */
static inline __attribute__((always_inline)) vec_uint4 hevc_cabac_dec_q(hevc_cabac *c, vec_uint4 cq, vec_uint4 *nw,
                                                                         vec_uint4 *m)
{
	const uint32_t w = spu_extract(cq, 0);
	const vec_uint4 n0 = HEVC_CABAC_SUCC(HEVC_CABAC_NEXT0Q, w), n1 = HEVC_CABAC_SUCC(HEVC_CABAC_NEXT1Q, w);
	const vec_uint4 lps = spu_rlqwbyte(cq, (int)((spu_extract(c->rs, 0) >> 27) & 12)) & HEVC_CABAC_W0(0xFF800000u);
	const vec_uint4 rmps = c->rs - lps;
	const vec_uint4 mps = spe_cgt32u(rmps, c->v);
	const vec_uint4 r = spe_sel32(lps, rmps, mps);
	const vec_uint4 sh = spu_cntlz(r);
	const vec_uint4 mm = spe_maskw(spu_extract(mps, 0));

	c->v = spe_shl128b(spe_sel32(c->v - rmps, c->v, mps), spu_extract(sh, 0));
	*nw = spe_sel32(n0, n1, mm);
	*m = mm;
	c->rs = spe_shl32(r, sh);
	c->k = c->k - sh;
	return mps;
}

#ifdef __SPU__
/* the engine's words for the hot sequences written with the si_ intrinsics: every operand a quadword register, so
   that GCC moves nothing between the scalar and the vector view of a value (it copies such a value with an ori, and
   on the bin path those copies lie on the range's chain of dependencies). lpsm: the LPS range's bits in word 0;
   nx0, nx1: the successor tables' addresses in word 0. */
typedef struct {
	qword rs, v, k, lpsm, nx0, nx1;
} hevc_cabac_q;

static inline __attribute__((always_inline)) void hevc_cabac_q_open(hevc_cabac_q *e, const hevc_cabac *c)
{
	e->rs = (qword)c->rs;
	e->v = (qword)c->v;
	e->k = (qword)c->k;
	e->lpsm = (qword)HEVC_CABAC_W0(0xFF800000u);
	e->nx0 = si_from_uint((uint32_t)(uintptr_t)HEVC_CABAC_NEXT0Q);
	e->nx1 = si_from_uint((uint32_t)(uintptr_t)HEVC_CABAC_NEXT1Q);
	__asm__("" : "+r"(e->lpsm));                 /* (a register, not a constant GCC would load again per use) */
}

static inline __attribute__((always_inline)) void hevc_cabac_q_close(const hevc_cabac_q *e, hevc_cabac *c)
{
	c->rs = (vec_uint4)e->rs;
	c->v = (vec_uint4)e->v;
	c->k = (vec_uint4)e->k;
}

/* hevc_cabac_dec_q in these words: the MPS mask (word 0) as the result, the context's new value to *nw, the MPS mask
   in every word to *m; no refill, no bin count */
static inline __attribute__((always_inline)) qword hevc_cabac_dec_si(hevc_cabac_q *e, qword cq, qword *nw, qword *m)
{
	const qword n0 = si_lqx(e->nx0, cq), n1 = si_lqx(e->nx1, cq);   /* (word 0 of cq addresses the successors) */
	const qword lps = si_and(si_rotqby(cq, si_andi(si_rotmi(e->rs, -27), 12)), e->lpsm);
	const qword rmps = si_sf(lps, e->rs);                          /* rs - lps */
	const qword mps = si_clgt(rmps, e->v);
	const qword r = si_selb(lps, rmps, mps);
	const qword sh = si_clz(r);
	const qword mm = si_fsm(mps);

	e->v = si_shlqbi(si_selb(si_sf(rmps, e->v), e->v, mps), sh);  /* (v - rmps for an LPS) << sh */
	*nw = si_selb(n0, n1, mm);
	*m = mm;
	e->rs = si_shl(r, sh);
	e->k = si_sf(sh, e->k);
	return mps;
}
#endif

static inline __attribute__((always_inline)) uint32_t hevc_cabac_decision_m(hevc_cabac *c, hevc_ctx_t *ctx)
{
	const uint32_t b = hevc_cabac_decision_mu(c, ctx);

	hevc_cabac_refill_if(c);
	return b;
}

static inline __attribute__((always_inline)) int hevc_cabac_decision(hevc_cabac *c, hevc_ctx_t *ctx)
{
	return (int)(hevc_cabac_decision_m(c, ctx) & 1);
}

/* one bypass bin without refill */
static inline __attribute__((always_inline)) uint32_t hevc_cabac_bypass_u(hevc_cabac *c)
{
	const vec_uint4 half = c->rs >> 1;                              /* (words 1 .. 3: 0) */
	const vec_uint4 one = ~spe_cgt32u(half, c->v);                /* ivlOffset (<< 1 | bit) >= ivlCurrRange */

	c->v = spe_shl128b(c->v - (half & one), 1);
	c->k = c->k - spe_splat32(1);
	c->n_byp++;
	return spu_extract(one, 0) & 1;
}

static inline __attribute__((always_inline)) int hevc_cabac_bypass(hevc_cabac *c)
{
	const uint32_t b = hevc_cabac_bypass_u(c);

	hevc_cabac_refill_if(c);
	return (int)b;
}

/* n (0 .. 8) bypass bins in a row, the first in the most significant bit (ivlCurrRange does not change in bypass
   decoding; k >= 8 between syntax elements) */
static inline __attribute__((always_inline)) uint32_t hevc_cabac_bypass_run(hevc_cabac *c, int n)
{
	const vec_uint4 half = c->rs >> 1;
	vec_uint4 v = c->v;
	uint32_t x = 0;

	for (int i = 0; i < n; i++) {
		const vec_uint4 one = ~spe_cgt32u(half, v);

		v = spe_shl128b(v - (half & one), 1);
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
   bn as a number), here mod 2^32 in word 0 (the result fits; R * the bins from rs's words, so words 1 .. 3 get 0) */
static inline __attribute__((always_inline)) void hevc_cabac_skip(hevc_cabac *c, uint32_t q, int n)
{
	const vec_uint4 qr = spe_mpyu32(spe_promote32(q >> (8 - n)), c->rs >> 23) << 23;

	c->v = spe_shl128(c->v, (uint32_t)n) - qr;
	c->k = c->k - spe_splat32((uint32_t)n);
	c->n_byp += (uint32_t)n;
	hevc_cabac_refill_if(c);
}

/* a run of bypass bins with the range's reciprocal looked up once (ivlCurrRange does not change in bypass decoding):
   r = ivlCurrRange, rc = hevc_cabac_rcp[r - 256], rv = rs >> 23 (words 1 .. 3 zero) */
typedef struct {
	uint32_t r, rc;
	vec_uint4 rv;
} hevc_cabac_byp;

static inline __attribute__((always_inline)) void hevc_cabac_byp_open(hevc_cabac_byp *b, const hevc_cabac *c)
{
	b->r = spu_extract(c->rs, 0) >> 23;
	b->rc = hevc_cabac_rcp[b->r & 255];
	b->rv = c->rs >> 23;
}

/* hevc_cabac_peek8 and hevc_cabac_skip with the run's reciprocal (V >> 1 is the window's word 0 >> 16) */
static inline __attribute__((always_inline)) uint32_t hevc_cabac_peek8b(const hevc_cabac *c, const hevc_cabac_byp *b)
{
	const uint32_t w = spu_extract(c->v, 0), v = w >> 15;
	const uint32_t q = spe_mulu16(w >> 16, b->rc) >> 23;

	return q + (v - spe_mulu16(q, b->r) >= b->r);
}

static inline __attribute__((always_inline)) void hevc_cabac_skipb(hevc_cabac *c, const hevc_cabac_byp *b, uint32_t q,
                                                                    int n)
{
	const vec_uint4 qr = spe_mpyu32(spe_promote32(q >> (8 - n)), b->rv) << 23;

	c->v = spe_shl128(c->v, (uint32_t)n) - qr;
	c->k = c->k - spe_splat32((uint32_t)n);
	c->n_byp += (uint32_t)n;
	hevc_cabac_refill_if(c);
}

#ifdef __SPU__
/* the same in the si_ intrinsics, the run's values as registers (r: ivlCurrRange, rc its reciprocal, word 0; words
   1 .. 3 of r zero), the bins peeked as a register (word 0), n a register (word 0, 0 .. 8) */
static inline __attribute__((always_inline)) void hevc_cabac_byp_q(qword *r, qword *rc, const hevc_cabac *c)
{
	*r = si_rotmi((qword)c->rs, -23);
	*rc = si_from_uint(hevc_cabac_rcp[si_to_uint(*r) & 255]);
}

static inline __attribute__((always_inline)) qword hevc_cabac_peek8q(const hevc_cabac *c, qword r, qword rc)
{
	const qword v = si_rotmi((qword)c->v, -15);
	const qword q0 = si_rotmi(si_mpyu(si_rotmi((qword)c->v, -16), rc), -23);
	const qword t = si_sf(si_mpyu(q0, r), v);                       /* V - q0 R */

	return si_a(q0, si_ai(si_clgt(r, t), 1));                      /* q0 + (t >= R) */
}

static inline __attribute__((always_inline)) void hevc_cabac_skipq(hevc_cabac *c, qword r, qword q, qword n)
{
	const qword qr = si_shli(si_mpyu(si_rotm(q, si_ai(n, -8)), r), 23);   /* (q >> (8 - n)) R, words 1 .. 3: 0 */

	c->v = (vec_uint4)si_sf(qr, si_shlqbi(si_shlqbybi((qword)c->v, n), n));
	c->k = (vec_uint4)si_sf(n, (qword)c->k);
	c->n_byp += si_to_uint(n);
	hevc_cabac_refill_if(c);
}

/* hevc_cabac_skipq without the refill (the caller's window holds the bins) */
static inline __attribute__((always_inline)) void hevc_cabac_skipq_nr(hevc_cabac *c, qword r, qword q, qword n)
{
	const qword qr = si_shli(si_mpyu(si_rotm(q, si_ai(n, -8)), r), 23);

	c->v = (vec_uint4)si_sf(qr, si_shlqbi(si_shlqbybi((qword)c->v, n), n));
	c->k = (vec_uint4)si_sf(n, (qword)c->k);
	c->n_byp += si_to_uint(n);
}

/* hevc_cabac_bypass_n16 in these terms (n 1 .. 16) */
static inline __attribute__((always_inline)) uint32_t hevc_cabac_bypass_n16q(hevc_cabac *c, qword r, qword rc, int n)
{
	qword q = hevc_cabac_peek8q(c, r, rc), x;

	if (__builtin_expect(n <= 8, 1)) {
		hevc_cabac_skipq(c, r, q, si_from_int(n));
		return si_to_uint(si_rotm(q, si_from_int(n - 8)));
	}
	/* (more than 8: the window filled up first, at least 112 fresh bits, then both halves without a check - the
	   way back from this rare block then has no branch near it and gets its hint; the fill leaves the bits peeked) */
	hevc_cabac_refill(c);
	hevc_cabac_skipq_nr(c, r, q, si_il(8));
	x = si_shl(q, si_from_int(n - 8));
	q = hevc_cabac_peek8q(c, r, rc);
	hevc_cabac_skipq_nr(c, r, q, si_from_int(n - 8));
	return si_to_uint(si_or(x, si_rotm(q, si_from_int(n - 16))));
}
#endif

/* hevc_cabac_bypass_n16 with the run's reciprocal */
static inline __attribute__((always_inline)) uint32_t hevc_cabac_bypass_n16b(hevc_cabac *c, const hevc_cabac_byp *b,
                                                                              int n)
{
	uint32_t q = hevc_cabac_peek8b(c, b), x;

	if (__builtin_expect(n <= 8, 1)) {
		hevc_cabac_skipb(c, b, q, n);
		return q >> (8 - n);
	}
	hevc_cabac_skipb(c, b, q, 8);
	x = q << (n - 8);
	q = hevc_cabac_peek8b(c, b);
	hevc_cabac_skipb(c, b, q, n - 8);
	return x | q >> (16 - n);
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
	const vec_uint4 r = c->rs - HEVC_CABAC_W0(2u << 23);
	vec_uint4 sh;

	c->n_term++;
	if (spu_extract(c->v, 0) >= spu_extract(r, 0))
		return 1;
	sh = spu_cntlz(r);
	c->rs = spe_shl32(r, sh);
	c->v = spe_shl128b(c->v, spu_extract(sh, 0));
	c->k = c->k - sh;
	hevc_cabac_refill_if(c);
	return 0;
}
#endif /* HEVC_SPU */

#endif
