/* CABAC slice-data parser - see cabac_slice.h.

   One source, two builds:
     (Mac)    plain C, for the Mac tools (pixel_tool, tdec_sim); the reference for bit-exactness is the frozen
              parser in ps3/spu_cabac/v0 (with the spec's bit-by-bit engine) and TEE CABAC SPU Test's .ref files
     __SPU__  the same decoder with SPU intrinsics; the SPU program includes this file after defining its DMA
              ring source (CABAC_SRC_*), see ps3/spu_cabac/source
   CABAC_STATS counts bins per syntax element class (slower).

   Tuned for the SPU (TEE Decoder 1.1; the old code took 104-152 cycles per bin):
     - a context is one quadword; its preferred word is c = 16 * state | valMPS, the byte offset of the state's
       row in the LPS and next-state tables (a quadword load ignores the low 4 bits), so a decision needs no
       index arithmetic: context -> row -> rotate by the range bits
     - decisions without branches, each select one selb, the bin as a mask straight from the compare
     - the significance map as a branch-free state machine on context byte offsets; for 8x8 blocks the two
       candidate contexts of the next step are fetched one step ahead
     - unary prefixes (levels, mvd, ref_idx, qp) keep their context in a register
     - per macroblock: no divisions, header fields and the neighbour info built with quadword stores
   Only what an 8-bit 4:2:0 progressive High Profile stream uses: no MBAFF/field, no 4:4:4, no SP/SI. */
#include "cabac_slice.h"
#include "cabac_tables.h"
#include "h264_hdr.h"

#include <string.h>

#ifndef CABAC_SUFFIX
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

/* MARK(name): a comment in the SPU assembly, so tools/spu_loops.py can name the loop (analysis builds only) */
#ifdef CABAC_MARKS
#define MARK(name)  __asm__ volatile("#mark " name)
#else
#define MARK(name)  ((void)0)
#endif

#define LIKELY(x)   __builtin_expect(!!(x), 1)
#define UNLIKELY(x) __builtin_expect(!!(x), 0)
#define INLINE      static inline __attribute__((always_inline))

/* ---- word helpers: one SPU instruction each ----------------------------------------------------------- */

#define clz32(x) ((uint32_t)__builtin_clz(x))          /* the SPU's clz; x != 0 */

INLINE uint32_t lt32(uint32_t a, uint32_t b)          /* ~0 if a < b (unsigned), else 0: one clgt */
{
	return 0u - (uint32_t)(a < b);
}

#if defined(__SPU__) && !defined(SPU_STUB)
/* Inline assembly keeps scalars and quadwords in the same registers: with spu_promote / spu_extract,
   spu-gcc 9.5 copied values between them (ori), and the even pipe, which does all the arithmetic, is
   what limits the parser. */
INLINE uint32_t sel32(uint32_t a, uint32_t b, uint32_t m)    /* bits of b where m is set, else a */
{
	uint32_t r;

	__asm__("selb %0,%1,%2,%3" : "=r"(r) : "r"(a), "r"(b), "r"(m));
	return r;
}

/* selb with the second operand a quadword whose preferred word is meant (no extraction) */
INLINE uint32_t sel32q(uint32_t a, vec_uint4 b, uint32_t m)
{
	uint32_t r;

	__asm__("selb %0,%1,%2,%3" : "=r"(r) : "r"(a), "r"(b), "r"(m));
	return r;
}

/* rotates through the intrinsics: spu-gcc then knows their latency (4) and schedules around them */
#define qw_at(q, n) spu_extract(spu_rlqwbyte((q), (int)(n)), 0)
#define qw4(q)      spu_extract((q), 1)
#define qw8(q)      spu_extract((q), 2)

INLINE uint32_t qw0(vec_uint4 q)                      /* the preferred word: no instruction */
{
	uint32_t r;

	__asm__("" : "=r"(r) : "0"(q));
	return r;
}

INLINE vec_uint4 qv(uint32_t x)                       /* a word as a quadword (preferred slot) */
{
	vec_uint4 r;

	__asm__("" : "=r"(r) : "0"(x));
	return r;
}
#else
INLINE uint32_t sel32(uint32_t a, uint32_t b, uint32_t m)
{
	return (a & ~m) | (b & m);
}
#ifdef __SPU__                                        /* the Mac's stand-in for the SPU (mac/spu_cabac_sim) */
INLINE uint32_t qw_at(vec_uint4 q, uint32_t n)
{
	return spu_extract(spu_rlqwbyte(q, (int)n), 0);
}
#define qw4(q) spu_extract((q), 1)
#define qw8(q) spu_extract((q), 2)
#define qw0(q) spu_extract((q), 0)
#define qv(x)  spu_promote((uint32_t)(x), 0)
#define sel32q(a, b, m) sel32((a), spu_extract((b), 0), (m))
#endif
#endif

INLINE uint32_t min32(uint32_t a, uint32_t b)
{
	return sel32(a, b, lt32(b, a));
}

/* ---- arithmetic decoding engine ----------------------------------------------------------------- */

/* RS = codIRange << 23 (bit 31 set once normalised), V = codIOffset << 23 | k fresh bits below it.
   A decision shifts both left by clz(new range); k counts the fresh bits left and is topped up by
   16 whenever it falls below 8, so V always holds the 9 offset bits plus at least 7 more. The engine
   state is a few words: parse_mb keeps a copy in a local, and with every syntax function inlined its
   words live in registers. */
typedef struct {
	uint32_t RS, V;
	int32_t k;
	uint32_t pos;                  /* bytes taken from the source */
	const uint8_t *data;           /* Mac source; the SPU ring keeps its own state */
} engine;

/* A context is a quadword (16 bytes) on both builds, so contexts can be addressed by byte offsets
   (16 * ctxIdx). Its first word: c = 16 * s, s = 2 * pStateIdx + valMPS - the byte offset of the state's
   row in the tables below. */
#ifdef __SPU__
typedef vec_uint4 ctxq;
#define CTXV(p)       qw0(*(p))
#define CTXW(p, v)    (*(p) = qv(v))
#else
typedef struct { uint32_t w[4]; } ctxq;
#define CTXV(p)       ((p)->w[0])
#define CTXW(p, v)    ((p)->w[0] = (uint32_t)(v))
#endif
static ctxq cabac_ctx[CABAC_NCTX] __attribute__((aligned(16)));
#define CTX_AT(off)   ((ctxq *)((char *)cabac_ctx + (off)))
#define CTX_C(s)      ((uint32_t)(s) << 4)

/* per state s: the four LPS ranges (by (range >> 6) & 3), pre-shifted by 23, and the next state's c after
   MPS / LPS. The row of c is the quadword at byte offset c. */
#ifdef __SPU__
static vec_uint4 lps_q[128];
static vec_uint4 next_q[128];     /* {c after MPS, c after LPS, valMPS as a mask, 0} */
#define ROW(tab, c)   (*(const vec_uint4 *)((const char *)(tab) + (c)))
#else
static uint32_t lps_q[128][4];
static uint32_t next_q[128][4];
#endif
static int tables_ready;

static void eng_tables(void)
{
	int s, q;

	if (tables_ready)
		return;
	for (s = 0; s < 128; s++) {
		int p = s >> 1, m = s & 1;
		uint32_t mps = CTX_C(2 * cabac_trans_mps[p] + m);
		uint32_t lps = CTX_C(2 * cabac_trans_lps[p] + (p == 0 ? 1 - m : m));
#ifdef __SPU__
		uint32_t w[4];

		for (q = 0; q < 4; q++)
			w[q] = (uint32_t)cabac_range_lps[p][q] << 23;
		lps_q[s] = VEC4(w[0], w[1], w[2], w[3]);
		next_q[s] = VEC4(mps, lps, 0u - (uint32_t)m, 0);
#else
		for (q = 0; q < 4; q++)
			lps_q[s][q] = (uint32_t)cabac_range_lps[p][q] << 23;
		next_q[s][0] = mps;
		next_q[s][1] = lps;
		next_q[s][2] = 0u - (uint32_t)m;
		next_q[s][3] = 0;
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

/* One decision with the context value c (in a register). Returns the bin as a mask (~0 = 1) and the
   context's next value in *cn. */
INLINE uint32_t eng_dec_c(engine *e, uint32_t c, uint32_t *cn)
{
	uint32_t lps, nlps, vm, rmps, m, r, sh;
#ifdef __SPU__
	vec_uint4 nx = ROW(next_q, c);

	lps = qw_at(ROW(lps_q, c), (e->RS >> 27) & 12);
	nlps = qw4(nx);
	vm = qw8(nx);
#else
	uint32_t nmps;

	lps = lps_q[c >> 4][(e->RS >> 29) & 3];
	nmps = next_q[c >> 4][0];
	nlps = next_q[c >> 4][1];
	vm = next_q[c >> 4][2];
#endif
	rmps = e->RS - lps;
	m = lt32(e->V, rmps);                  /* ~0: the most probable symbol */
	r = sel32(lps, rmps, m);
	e->V = sel32(e->V - rmps, e->V, m);
#ifdef __SPU__
	*cn = sel32q(nlps, nx, m);             /* nx's first word: the state after MPS */
#else
	*cn = sel32(nlps, nmps, m);
#endif
	sh = clz32(r);
	e->RS = r << sh;
	e->V <<= sh;
	e->k -= (int32_t)sh;
	if (UNLIKELY(e->k < 8))
		eng_refill(e);
	return ~(vm ^ m);                      /* MPS: valMPS, LPS: its opposite */
}

/* a decision with the context in memory (at p); the bin as a mask */
INLINE uint32_t eng_dec_m(engine *e, ctxq *p)
{
	uint32_t cn, b = eng_dec_c(e, CTXV(p), &cn);

	CTXW(p, cn);
	return b;
}

INLINE int eng_decision(engine *e, int ci)
{
	return (int)(eng_dec_m(e, &cabac_ctx[ci]) & 1);
}

INLINE int eng_bypass(engine *e)
{
	uint32_t half = e->RS >> 1;
	uint32_t m = ~lt32(e->V, half);        /* V >= half: 1 */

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
	uint8_t pad[6];
	uint8_t mvd_col[2][2][4];      /* [list][x/y][row] |mvd| of the right column, at most 64: quadword 1 */
	uint8_t mvd_row[2][2][4];      /* [list][x/y][col] |mvd| of the bottom row: quadword 2 */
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
#define INFO(s, f)    ((s)->st->f++)
#else
#define CNT(s, cls)   ((void)0)
#define CNTN(s, f)    ((void)0)
#define INFO(s, f)    ((void)0)          /* skip, intra, ... counts: only with CABAC_STATS */
#endif

/* CABAC_PROFILE (SPU only): decrementer ticks per part of the macroblock layer into st->class_bins
   (the console benchmark's profile variant) */
enum { PROF_LOOP, PROF_MB, PROF_RES, PROF_PRED, PROF_PRE, PROF_POST };
#if defined(CABAC_PROFILE) && defined(__SPU__)
#define PROF_T()         spu_read_decrementer()
#define PROF_ADD(i, t0)  (s->st->class_bins[i] += (t0) - spu_read_decrementer())
#else
#define PROF_T()         0u
#define PROF_ADD(i, t0)  ((void)(t0))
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
		CTXW(&cabac_ctx[i], CTX_C(pre <= 63 ? 2 * (63 - pre) : 2 * (pre - 64) + 1));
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

/* the 4x4 blocks a partition covers, as byte masks over the raster 4x4 of s->mvd[list][x/y]: macroblock
   partitions [16x16, 16x8, 8x16][part], sub-macroblock partitions [8x8, 8x4, 4x8, 4x4][part] of the top-left
   8x8 (shifted to the others) */
static const uint8_t mvd_mask_mb[3][2][16] __attribute__((aligned(16))) = {
	{ { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF }, { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 } },
	{ { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0, 0, 0, 0, 0, 0, 0, 0 }, { 0, 0, 0, 0, 0, 0, 0, 0, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF } },
	{ { 0xFF, 0xFF, 0, 0, 0xFF, 0xFF, 0, 0, 0xFF, 0xFF, 0, 0, 0xFF, 0xFF, 0, 0 }, { 0, 0, 0xFF, 0xFF, 0, 0, 0xFF, 0xFF, 0, 0, 0xFF, 0xFF, 0, 0, 0xFF, 0xFF } },
};
static const uint8_t mvd_mask_sub[4][4][16] __attribute__((aligned(16))) = {
	{ { 0xFF, 0xFF, 0, 0, 0xFF, 0xFF, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 }, { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 }, { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 }, { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 } },
	{ { 0xFF, 0xFF, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 }, { 0, 0, 0, 0, 0xFF, 0xFF, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 }, { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 }, { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 } },
	{ { 0xFF, 0, 0, 0, 0xFF, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 }, { 0, 0xFF, 0, 0, 0, 0xFF, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 }, { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 }, { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 } },
	{ { 0xFF, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 }, { 0, 0xFF, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 }, { 0, 0, 0, 0, 0xFF, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 }, { 0, 0, 0, 0, 0, 0xFF, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 } },
};

#ifdef __SPU__
INLINE vec_uint4 splat_byte(uint32_t v)       /* v (0..255) in every byte */
{
#ifdef SPU_STUB
	return spu_splats(v * 0x01010101u);
#else
	return spu_shuffle(spu_promote(v, 0), spu_promote(v, 0), (vec_uchar16)spu_splats((unsigned char)3));
#endif
}
#endif

/* the mvd pair of a partition: top-left 4x4 block (x, y), w x h blocks, mask mk shifted by `shift` blocks
   (the SPU fills the clipped |mvd| with one select instead of up to 16 byte stores); written to the output */
INLINE void mvd_part(slice *s, engine *E, int list, int x, int y, int w, int h, const uint8_t *mk, int shift, int16_t **mp)
{
	int c;
#ifdef __SPU__
	vec_uint4 mask = spu_rlmaskqwbyte(*(const vec_uint4 *)mk, -shift);

	(void)w;
	(void)h;
#else
	(void)mk;
	(void)shift;
#endif
	for (c = 0; c < 2; c++) {
		int a = x ? s->mvd[list][c][y * 4 + x - 1] : (s->availA ? s->A->mvd_col[list][c][y] : 0);
		int b = y ? s->mvd[list][c][(y - 1) * 4 + x] : (s->availB ? s->B->mvd_row[list][c][x] : 0);
		int absv, v = mvd_comp(s, E, c ? 47 : 40, a + b, &absv);
		uint32_t clip = (uint32_t)(absv > 64 ? 64 : absv);
#ifdef __SPU__
		vec_uint4 *q = (vec_uint4 *)s->mvd[list][c];

		*q = spu_sel(*q, splat_byte(clip), mask);
#else
		int i, j;

		for (j = 0; j < h; j++)
			for (i = 0; i < w; i++)
				s->mvd[list][c][(y + j) * 4 + x + i] = (uint8_t)clip;
#endif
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

/* The hot part: the coefficients of a block whose coded_block_flag is 1 - at 20 Mbit/s three quarters of
   all bins. The engine is copied into a local, so its words stay in registers for the whole block.

   Significance map: one bin per step, no branch on the bins. State st (a mask) = 0 reads
   significant_coeff_flag[i], st = ~0 last_significant_coeff_flag[i]:
     st 0, bin 1: coefficient i is significant, read its last flag next (same i)
     st 1, bin 1: it is the last one - done
     either, bin 0: next position
   Contexts are addressed by byte offset (16 per context). The significant positions collect in a bit
   mask; the levels are then read from the highest bit down (clz), as the syntax wants them in reverse
   scanning order. */

#define DECE(e, ci, cls) (CNT(s, cls), CNTN(s, bins_decision), eng_decision((e), (ci)))
#define BYPE(e, cls)     (CNT(s, cls), CNTN(s, bins_bypass), eng_bypass(e))
#define DECM(e, off)     (CNTN(s, bins_decision), eng_dec_m((e), CTX_AT(off)))

/* ctxBlockCat 0..4: the sig / last contexts of position i at byte offsets os + 16 i / ol + 16 i, positions
   0 .. nm1 - 1 coded (nm1 = 15 or 3 for chroma DC, whose 3 flags use their own contexts 0..2). Returns the
   mask of significant positions; the last position nm1 counts when no last flag ended the map. */
INLINE uint32_t sig16(slice *s, engine *e, uint32_t os, uint32_t ol, uint32_t nm1)
{
	uint32_t mask = 0, bit = 1, st = 0, more, off = os, c = CTXV(CTX_AT(os));
	const uint32_t endbit = 1u << nm1;

	(void)s;
	do {
		/* the next step's candidates, fetched before this step's bin is known: sig of the next position,
		   last of this one (when this step is that last flag, the next step is never it) */
		uint32_t cS = CTXV(CTX_AT(os + 16)), cL = CTXV(CTX_AT(ol)), cn, nst, adv16;
		uint32_t bm = eng_dec_c(e, c, &cn);

		MARK("sig16");
		CNTN(s, bins_decision);
		CTXW(CTX_AT(off), cn);
		nst = bm & ~st;                            /* sig flag 1: its last flag next */
		adv16 = ~bm & 16;                          /* bin 0: next position */
		more = ~(st & bm);                         /* last flag 1: done */
		mask |= bit & nst;
		off = sel32(os + 16, ol, nst);
		c = sel32(cS, cL, nst);
		st = nst;
		os += adv16;
		ol += adv16;
		bit <<= adv16 >> 4;
	} while (more & lt32(bit, endbit));
	return mask | (endbit & more);
}

/* ctxBlockCat 5 (8x8 luma, frame coded): the contexts by position from table 9-43, as byte offsets; the
   next step's two candidates (last of this position, sig of the next) are fetched one step ahead. Two
   halves of 32 positions, so each mask is one word. */
static const uint32_t ctx64_off[2][65] = {
#define S(i) ((402 + i) * 16)
	{ S(0),S(1),S(2),S(3),S(4),S(5),S(5),S(4),S(4),S(3),S(3),S(4),S(4),S(4),S(5),S(5),
	  S(4),S(4),S(4),S(4),S(3),S(3),S(6),S(7),S(7),S(7),S(8),S(9),S(10),S(9),S(8),S(7),
	  S(7),S(6),S(11),S(12),S(13),S(11),S(6),S(7),S(8),S(9),S(14),S(10),S(9),S(8),S(6),S(11),
	  S(12),S(13),S(11),S(6),S(9),S(14),S(10),S(9),S(11),S(12),S(13),S(11),S(14),S(10),S(12),S(0), S(0) },
#undef S
#define L(i) ((417 + i) * 16)
	{ L(0),L(1),L(1),L(1),L(1),L(1),L(1),L(1),L(1),L(1),L(1),L(1),L(1),L(1),L(1),L(1),
	  L(2),L(2),L(2),L(2),L(2),L(2),L(2),L(2),L(2),L(2),L(2),L(2),L(2),L(2),L(2),L(2),
	  L(3),L(3),L(3),L(3),L(3),L(3),L(3),L(3),L(4),L(4),L(4),L(4),L(4),L(4),L(4),L(4),
	  L(5),L(5),L(5),L(5),L(6),L(6),L(6),L(6),L(7),L(7),L(7),L(7),L(8),L(8),L(8),L(8), L(8) },
#undef L
};

/* one half of the 8x8 map: positions *pi .. iend - 1; *cur is the context of the step to come, *pst its
   state. Returns the half's mask (bit = position - first of the half); *pmore = 0 once a last flag was 1. */
INLINE uint32_t sig64_half(slice *s, engine *e, uint32_t *pi, uint32_t *cur, uint32_t *pst, uint32_t *pmore, uint32_t iend)
{
	uint32_t mask = 0, bit = 1, st = *pst, i = *pi, c = *cur, more;
	uint32_t S = ctx64_off[0][i + 1], L = ctx64_off[1][i];

	(void)s;
	do {
		uint32_t Sn = ctx64_off[0][i + 2], Ln = ctx64_off[1][i + 1];   /* if this step advances */
		uint32_t bm = DECM(e, c);

		MARK("sig64");
		uint32_t nst = bm & ~st, advm = ~bm;

		more = ~(st & bm);
		mask |= bit & nst;
		c = sel32(S, L, nst);
		S = sel32(S, Sn, advm);
		L = sel32(L, Ln, advm);
		st = nst;
		i += advm & 1;
		bit <<= advm & 1;
	} while (more & lt32(i, iend));
	*pi = i;
	*cur = c;
	*pst = st;
	*pmore = more;
	return mask;
}

/* the levels of the coefficients in mask (bit p = position base + p), highest first; *gt1 / *eq1 count
   the levels > 1 / == 1 read so far in this block; oab: byte offset of the block's first level context.
   Returns the count, or -1 on a broken stream. The first bin of a level 1 decides alone (most
   coefficients); the unary prefix keeps its context in a register. */
INLINE int levels32(slice *s, engine *e, uint32_t oab, int16_t *blk, uint32_t mask, int base, uint32_t *pgt1, uint32_t *peq1)
{
	uint32_t gt1 = *pgt1, eq1 = *peq1, gt1m = 0u - (uint32_t)(gt1 != 0);
	int cnt = 0;

	(void)s;
	while (mask) {
		uint32_t p = 31 - clz32(mask), sign, lvl = 1, bm;
		uint32_t inc = sel32(min32(eq1 + 1, 4), 0, gt1m);

		MARK("level");
		mask &= ~(1u << p);
		bm = DECM(e, oab + (inc << 4));
		if (UNLIKELY(bm)) {
			ctxq *pc = CTX_AT(oab + ((5 + min32(gt1, 4)) << 4));
			uint32_t c = CTXV(pc), pre = 1, b;

			do {
				MARK("prefix");
				b = eng_dec_c(e, c, &c);
				pre -= b;                          /* b = ~0: one more */
			} while (b && pre < 14);
			CTXW(pc, c);
			if (UNLIKELY(pre == 14)) {
				int k = 0;

				while (BYPE(e, BC_LEVEL)) {
					pre += 1u << k;
					if (++k > 16)
						return -1;
				}
				while (k--)
					pre += (uint32_t)BYPE(e, BC_LEVEL) << k;
			}
			lvl = pre + 1;
		}
		gt1 -= bm;                                 /* bm = ~0: +1 */
		eq1 += bm + 1;
		gt1m |= bm;
		sign = 0u - (uint32_t)BYPE(e, BC_LEVEL);
		blk[base + (int)p] = (int16_t)((lvl ^ sign) - sign);
		cnt++;
	}
	*pgt1 = gt1;
	*peq1 = eq1;
	return cnt;
}

/* ctxBlockCat 0..4 (n = 4, 15 or 16 coefficients); coefficient i goes to blk[off + i]. For chroma DC the
   level contexts would cap at 5 + 3, which 4 coefficients never reach, so all five share this code. */
INLINE int res16(slice *s, engine *E, int sb, int lb, int ab, int16_t *blk, int off, int n)
{
	uint32_t gt1 = 0, eq1 = 0, mask;
	int cnt;

	mask = sig16(s, E, (uint32_t)sb << 4, (uint32_t)lb << 4, (uint32_t)n - 1);
	cnt = levels32(s, E, (uint32_t)ab << 4, blk, mask, off, &gt1, &eq1);
	if (UNLIKELY(cnt < 0)) {
		s->error = CABAC_ERR_LEVEL;
		return 0;
	}
	return cnt;
}

INLINE int res64(slice *s, engine *E, int16_t *blk)
{
	uint32_t i = 0, cur = ctx64_off[0][0], st = 0, more = ~0u, lo, hi = 0, gt1 = 0, eq1 = 0;
	int c1, c0;

	lo = sig64_half(s, E, &i, &cur, &st, &more, 32);
	if (more) {                                             /* on at position 32 (st is 0 there) */
		hi = sig64_half(s, E, &i, &cur, &st, &more, 63);
		hi |= (1u << 31) & more;                            /* position 63 without a last flag */
	}
	c1 = levels32(s, E, 426 * 16, blk, hi, 32, &gt1, &eq1);
	c0 = c1 < 0 ? -1 : levels32(s, E, 426 * 16, blk, lo, 0, &gt1, &eq1);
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
INLINE void residual(slice *s, engine *E, int i16, int t8, int cbp, int16_t **wp)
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
#ifdef CABAC_STATS
	s->st->coeffs += (uint32_t)coeffs;
#else
	(void)coeffs;
#endif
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

#ifdef __SPU__
/* shufb patterns: the right column (bytes 3, 7, 11, 15) and the bottom row (bytes 12..15) of the four mvd
   quadwords, two at a time (0x80: a zero byte) */
static const uint8_t nb_pat[4][16] __attribute__((aligned(16))) = {
	{ 3, 7, 11, 15, 19, 23, 27, 31, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80 },
	{ 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 3, 7, 11, 15, 19, 23, 27, 31 },
	{ 12, 13, 14, 15, 28, 29, 30, 31, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80 },
	{ 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 12, 13, 14, 15, 28, 29, 30, 31 },
};
#define NB_PAT(i) (*(const vec_uchar16 *)nb_pat[i])
#endif

static void finish_info(slice *s, mb_nb *n)
{
	n->cbf = s->cbf;
	n->dc = s->dc;
	n->cac = s->cac;
	n->refgt0[0] = s->ref[0];
	n->refgt0[1] = s->ref[1];
#ifdef __SPU__
	{
		const vec_uint4 *q = (const vec_uint4 *)s->mvd;           /* [list][x/y]: quadwords 0..3 */
		vec_uint4 *nq = (vec_uint4 *)n;

		nq[1] = spu_or(spu_shuffle(q[0], q[1], NB_PAT(0)), spu_shuffle(q[2], q[3], NB_PAT(1)));
		nq[2] = spu_or(spu_shuffle(q[0], q[1], NB_PAT(2)), spu_shuffle(q[2], q[3], NB_PAT(3)));
	}
#else
	{
		int l, c, i;

		for (l = 0; l < 2; l++)
			for (c = 0; c < 2; c++)
				for (i = 0; i < 4; i++) {
					n->mvd_col[l][c][i] = s->mvd[l][c][i * 4 + 3];
					n->mvd_row[l][c][i] = s->mvd[l][c][12 + i];
				}
	}
#endif
}

/* The record header (MBH_*), collected in locals and written once: on the SPU as four quadwords built in
   registers (shuffles, the odd pipe) instead of a load-modify-store per field. ref: per list the ref_idx of
   the four 8x8 blocks, one byte each (0xFF: list not used); ip: the intra 4x4 / 8x8 modes of blocks 0-7 and
   8-15, 4 bits each. */
INLINE void head_write(slice *s, int16_t *h, int type, int cbp, int flags, int cpred, const int32_t *sub, const uint32_t *ref,
                       int nmvd, uint32_t ipl, uint32_t iph, int len)
{
	int32_t r[4], k;

	for (k = 0; k < 4; k++)
		r[k] = (int32_t)(((ref[0] >> (8 * k)) & 0xFF) | ((ref[1] >> (8 * k)) & 0xFF) << 8);
#if defined(__SPU__) && !defined(SPU_STUB)
	{
		vec_short8 *q = (vec_short8 *)h;

		q[0] = (vec_short8){ (short)s->addr, (short)type, (short)cbp, (short)s->qp, (short)flags, (short)cpred, (short)sub[0],
		                     (short)sub[1] };
		q[1] = (vec_short8){ (short)sub[2], (short)sub[3], (short)r[0], (short)r[1], (short)r[2], (short)r[3], (short)nmvd,
		                     (short)s->cbf };
		q[2] = (vec_short8){ (short)(s->dc | s->cac << 3), (short)(ipl & 0xFFFF), (short)(ipl >> 16), (short)(iph & 0xFFFF),
		                     (short)(iph >> 16), (short)len, 0, 0 };
		q[3] = spu_splats((short)0);
	}
#else
	ZERO(h, MBH_SIZE);
	h[MBH_ADDR] = (int16_t)s->addr;
	h[MBH_TYPE] = (int16_t)type;
	h[MBH_CBP] = (int16_t)cbp;
	h[MBH_QP] = (int16_t)s->qp;
	h[MBH_FLAGS] = (int16_t)flags;
	h[MBH_CPRED] = (int16_t)cpred;
	for (k = 0; k < 4; k++) {
		h[MBH_SUB0 + k] = (int16_t)sub[k];
		h[MBH_REF0 + k] = (int16_t)r[k];
	}
	h[MBH_NMVD] = (int16_t)nmvd;
	h[MBH_CBF_LUMA] = (int16_t)s->cbf;
	h[MBH_CBF_CHROMA] = (int16_t)(s->dc | s->cac << 3);
	h[MBH_IPRED0] = (int16_t)(ipl & 0xFFFF);
	h[MBH_IPRED0 + 1] = (int16_t)(ipl >> 16);
	h[MBH_IPRED0 + 2] = (int16_t)(iph & 0xFFFF);
	h[MBH_IPRED0 + 3] = (int16_t)(iph >> 16);
	h[MBH_LEN] = (int16_t)len;
#endif
}

INLINE void parse_mb_e(slice *s, engine *E, mb_nb *n)
{
	cabac_out *o = s->out;
	int16_t *h = o->wp, *w = h + MBH_SIZE;
	const cabac_slice_params *p = s->p;
	int mbt, i16 = 0, inxn = 0, t8 = 0, cbp = 0, l, b8;
	int dq = 0, cpred = 0, nmvd = 0;
	int32_t sub[4] = { -1, -1, -1, -1 };
	uint32_t ref[2] = { ~0u, ~0u }, ipl = 0, iph = 0;

	ZEROB(n, sizeof(*n));
	s->cbf = 0;
	s->dc = s->cac = 0;
	s->ref[0] = s->ref[1] = 0;
	ZEROB(s->mvd, sizeof(s->mvd));

	if (s->slice_type != SLICE_I) {
		int inc = (s->availA && !(s->A->flags & MBI_SKIP)) + (s->availB && !(s->B->flags & MBI_SKIP));

		if (DEC((s->slice_type == SLICE_P ? 11 : 24) + inc, BC_SKIP)) {
			n->flags = (uint8_t)(MBI_SKIP | (s->slice_type == SLICE_B ? MBI_DIRECT : 0));
			s->last_dqp_nz = 0;
			INFO(s, skip);
			head_write(s, h, MBT_SKIP, 0, MBF_OUT_SKIP, 0, sub, ref, 0, 0, 0, MBH_SIZE);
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

	if (mbt >= 100) {                   /* intra */
		int it = mbt - 100;

		s->intra = 1;
		INFO(s, intra);
		n->flags = MBI_INTRA;
		if (it == 25) {                 /* I_PCM: byte aligned samples, then a new engine start */
			uint32_t pos = (eng_consumed(E) + 7) >> 3, k;


			INFO(s, pcm);
			n->flags |= MBI_PCM;
			n->cbp_l = 15;
			n->cbp_c = 2;
			s->cbf = 0xFFFF;
			s->dc = 7;
			s->cac = 0xFF;
			E->pos = pos;
			for (k = 0; k < 384; k++)
				w[k] = (int16_t)CABAC_SRC_BYTE(E);
			eng_start(E, pos + 384);
			w += 384;
			s->last_dqp_nz = 0;
			finish_info(s, n);
			head_write(s, h, mbt, 0, MBF_OUT_PCM, 0, sub, ref, 0, 0, 0, (int)(w - h));
			o->wp = w;
			return;
		}
		if (it == 0) {                  /* I_NxN */
			int nb, k;

			inxn = 1;
			INFO(s, inxn);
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
				if (k < 8)
					ipl |= (uint32_t)m << (k * 4);
				else
					iph |= (uint32_t)m << ((k - 8) * 4);
			}
		} else {                        /* I_16x16 */
			i16 = 1;
			INFO(s, i16);
			n->flags |= MBI_I16;
			cbp = ((it - 1) >= 12 ? 15 : 0) | (((it - 1) >> 2) % 3) << 4;
		}
		cpred = chroma_pred(s, E);
		n->cpred_nz = cpred != 0;
	} else {                            /* inter */
		int16_t *mv = w;
		int no_sub8x8 = 1;
		uint32_t tp = PROF_T();

		s->intra = 0;
		INFO(s, inter);
		if (s->slice_type == SLICE_B && mbt == 0) {
			n->flags = MBI_DIRECT;      /* B_Direct_16x16: no prediction syntax */
			if (!p->direct_8x8_inference)
				no_sub8x8 = 0;
		} else if ((s->slice_type == SLICE_P && mbt == 3) || (s->slice_type == SLICE_B && mbt == 22)) {
			int pred[4], shape[4];          /* sub[]: the header's, declared above */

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
					ref[l] = (ref[l] & ~(0xFFu << (8 * b8))) | (uint32_t)r << (8 * b8);
				}
			}
			for (l = 0; l < 2; l++)
				for (b8 = 0; b8 < 4; b8++) {
					int k, sh = shape[b8];

					if (!((pred[b8] >> l) & 1))
						continue;
					for (k = 0; k < shape_n[sh]; k++) {
						const uint8_t *q = sub_part[sh][k];

						mvd_part(s, E, l, (b8 & 1) * 2 + q[0], (b8 >> 1) * 2 + q[1], q[2], q[3], mvd_mask_sub[sh][k],
						         (b8 & 1) * 2 + (b8 >> 1) * 8, &mv);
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
							ref[l] = (ref[l] & ~(0xFFu << (8 * b8))) | (uint32_t)r << (8 * b8);
				}
			}
			for (l = 0; l < 2; l++)
				for (k = 0; k < np; k++) {
					const uint8_t *q = mb_part[shape][k];

					if ((pr[k] >> l) & 1)
						mvd_part(s, E, l, q[0], q[1], q[2], q[3], mvd_mask_mb[shape][k], 0, &mv);
				}
		}
		PROF_ADD(PROF_PRED, tp);
		nmvd = (int)((mv - w) / 2);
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
		s->qp += dq;                       /* (qp + dq + 52) % 52 with dq in -26..25 */
		s->qp += s->qp < 0 ? 52 : 0;
		s->qp -= s->qp >= 52 ? 52 : 0;
		{
			uint32_t tr = PROF_T();

			residual(s, E, i16, t8, cbp, &w);
			PROF_ADD(PROF_RES, tr);
		}
	}
	s->last_dqp_nz = dq != 0;

	if (t8) {
		n->flags |= MBI_T8;
		INFO(s, t8);
	}
	n->cbp_l = (uint8_t)(cbp & 15);
	n->cbp_c = (uint8_t)(cbp >> 4);
	finish_info(s, n);
	head_write(s, h, mbt, cbp, t8 ? MBF_OUT_T8 : 0, cpred, sub, ref, nmvd, ipl, iph, (int)(w - h));
	o->wp = w;
}


int FN(cabac_parse_slice)(const cabac_slice_params *p, const uint8_t *data, cabac_out *out, cabac_stats *st)
{
	static slice sl;                   /* big: keep it off the (SPU) stack */
	slice *s = &sl;
	engine eng, *E = &eng;          /* a local for the whole slice: with every syntax function inlined, its
	                                   words live in registers instead of memory */
	int total, end = 0;
	uint32_t nmb = 0, outv = 0, tpre = PROF_T(), tpost;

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
	eng_tables();
	eng.data = data;
	init_contexts(s);
	eng_start(E, 0);

	total = p->mb_width * p->mb_height;
	PROF_ADD(PROF_PRE, tpre);
	s->mb_x = p->first_mb % s->mb_w;   /* then counted on: no division per macroblock */
	s->mb_y = p->first_mb / s->mb_w;
	for (s->addr = p->first_mb; s->addr < total; s->addr++) {
		mb_nb cur;
		int16_t *w0;
		uint32_t t0 = PROF_T(), t1;

		s->availA = s->mb_x > 0 && s->addr - 1 >= p->first_mb;
		s->availB = s->mb_y > 0 && s->addr - s->mb_w >= p->first_mb;
		s->A = &s->left;
		s->B = &s->top[s->mb_x];
		if (out->end - out->wp < CABAC_MB_ROOM)
			out->flush(out);
		w0 = out->wp;
		t1 = PROF_T();
		parse_mb_e(s, E, &cur);
		PROF_ADD(PROF_MB, t1);
		nmb++;
		outv += (uint32_t)(out->wp - w0);
		s->left = cur;
		s->top[s->mb_x] = cur;
		if (s->error)
			break;
		end = TERM();
		PROF_ADD(PROF_LOOP, t0);
		if (end)
			break;
		if (++s->mb_x == s->mb_w) {
			s->mb_x = 0;
			s->mb_y++;
		}
	}
	tpost = PROF_T();
	st->mbs = nmb;
	st->out_values = outv;
	s->e = eng;
	st->consumed_bits = eng_consumed(E);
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
	PROF_ADD(PROF_POST, tpost);
	return st->error;
}
