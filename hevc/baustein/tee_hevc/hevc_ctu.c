/* TEE HEVC building block - made by hevc/baustein/make_baustein.sh from hevc/common/hevc_ctu.c; do not edit here: change the
   project's file and run the script again. */
/* TEE HEVC - entropy side: slice_segment_data() (7.3.8) with CABAC (9.3) -> the record stream (hevc_rec.h), the
 * neighbour maps of the current picture, the motion of every prediction unit (hevc_mv.h, 8.5.3.2) and the BS map of
 * every CTB (hevc_bs.h). See hevc_ctu.h.
 *
 * One parser, two builds:
 *   - the Mac model (default): hevc_parse_slice_data with the picture maps of hevc_ectx (hevc_nb.h, picture backend),
 *     the slice data in memory, the records through hevc_recw;
 *   - the SPU entropy program (HEVC_SPU with HEVC_NB_WINDOW; hevc/ps3/spu_entropy includes this file): the window
 *     backend of hevc_nb.h, the slice data through the program's DMA ring (HEVC_SRC_BYTE, HEVC_CABAC_FAST128 /
 *     SLOW128), the records into the program's CTU buffers (a write pointer; hevc_spu_ctb_begin / hevc_spu_ctb_end),
 *     the context variables one quadword each (hevc_cabac.h). Entry: hevc_ctu_parse_window.
 * Both run parse_segment over the parameter block hevc_eprm (hevc_ejob.h) that hevc_eprm_fill makes of the SPS, the
 * PPS and the slice segment header, and both read and write neighbour information only through hevc_nb.h.
 *
 * Structure: the parser state of one slice segment (pst) holds the arithmetic decoder, the slice parameters and the
 * state of the current CTB and quantisation group; a coding unit lives in a small cu_t on the stack. The functions
 * with the most bins (residual_coding, mvd_coding, the intra modes, SAO) work on a local copy of the engine (in
 * registers on the SPU) and write it back. The Mac model's coding tree (coding_quadtree .. transform_unit, SAO, QpY) is
 * the oracle; the SPU has its own of the same syntax, records and checks, laid out for its pipelines: ctu_tree_spu
 * (the coding units of a CTB without recursion), its coding_tree_unit (SAO in quadwords) and its residual_coding
 * (hevc/tools/check_spu_entropy.mjs sim compares their records with the Mac model's for every picture, and
 * hevc/tools/emu_entropy.mjs verify runs the SPU build in TEE VP9's SPU emulator). In the Mac model recursion only
 * follows the coding quadtree and the transform tree (depth <= 4 each). Integer arithmetic only, no allocation per
 * CTU. */
#include "hevc_ctu.h"

#include <stdlib.h>
#include <string.h>

#include "hevc_bs.h"
#include "hevc_cabac.h"
#include "hevc_ejob.h"
#include "hevc_mv.h"
#include "hevc_nb.h"

#if defined(HEVC_NB_WINDOW) != defined(HEVC_SPU)
#error "the window backend and the SPU program's I/O go together (HEVC_NB_WINDOW with HEVC_SPU)"
#endif

#ifdef HEVC_SPU
/* what the SPU program provides (declared before it includes this file):
     HEVC_SRC_BYTE(pos)                           one byte of the slice data (pos < its size)
     HEVC_CABAC_FAST16(pos), HEVC_CABAC_SLOW16(c) the engine's reads of the slice data (hevc_cabac.h)
     int hevc_spu_ctb_begin(uint8_t **wp, int ctb_addr)
                                                  a CTB starts: *wp = where its CTU record goes (room for the
                                                  largest CTU record); 0 or a negative HEVC_E_*
     int hevc_spu_ctb_end(uint8_t **wp, int ctb_addr)
                                                  its CTU record (BS map included) ends at *wp and the window holds
                                                  the whole CTB: records and TMVP motion out; 0 or a negative HEVC_E_* */
static int hevc_spu_ctb_begin(uint8_t **wp, int ctb_addr);
static int hevc_spu_ctb_end(uint8_t **wp, int ctb_addr);
static void rc_tables(void);
static void hevc_mv_tables(void);            /* (hevc_mv.c, included before this file) */
#define HEVC_LIKELY(x)   __builtin_expect(!!(x), 1)
#define HEVC_UNLIKELY(x) __builtin_expect(!!(x), 0)
#define HEVC_HOT         static inline __attribute__((always_inline))
#else
#define HEVC_LIKELY(x)   (x)
#define HEVC_UNLIKELY(x) (x)
#define HEVC_HOT         static inline
#endif

enum { INTRA_PLANAR = 0, INTRA_DC = 1, INTRA_HOR = 10, INTRA_VER = 26, INTRA_34 = 34 };
enum { PRED_L0 = 0, PRED_L1 = 1, PRED_BI = 2 };          /* inter_pred_idc (7.4.9.6) */

/* ---- scan orders (6.5.3 - 6.5.5) ------------------------------------------------------------------------------------
   scan_xy[log2BlkSize][scanIdx][sPos] = x | y << 4 for blkSize = 1 << log2BlkSize (0..3): scanIdx 0 up-right
   diagonal, 1 horizontal, 2 vertical. scan_pos is the inverse: scan_pos[l][s][(y << l) + x] = sPos. */
static uint8_t scan_xy[4][3][64];
static uint8_t scan_pos[4][3][64];

static void build_scans(void)
{
	for (int l = 0; l < 4; l++) {
		const int n = 1 << l;
		int i = 0, x = 0, y = 0;

		/* 6.5.3 up-right diagonal scan order array initialisation */
		while (i < n * n) {
			while (y >= 0) {
				if (x < n && y < n)
					scan_xy[l][0][i++] = (uint8_t)(x | y << 4);
				y--;
				x++;
			}
			y = x;
			x = 0;
		}
		/* 6.5.4 horizontal, 6.5.5 vertical */
		i = 0;
		for (y = 0; y < n; y++)
			for (x = 0; x < n; x++)
				scan_xy[l][1][i++] = (uint8_t)(x | y << 4);
		i = 0;
		for (x = 0; x < n; x++)
			for (y = 0; y < n; y++)
				scan_xy[l][2][i++] = (uint8_t)(x | y << 4);
		for (int s = 0; s < 3; s++)
			for (i = 0; i < n * n; i++)
				scan_pos[l][s][((scan_xy[l][s][i] >> 4) << l) + (scan_xy[l][s][i] & 15)] = (uint8_t)i;
	}
}

/* 9.3.4.2.5: ctxIdxMap for log2TrafoSize == 2 by (yC << 2) + xC, and sigCtx of the other sizes by prevCsbf and the
   position (yP << 2) + xP in the sub-block (before the offsets for luma sub-blocks and the TB size) */
static const uint8_t ctx_idx_map[16] = { 0, 1, 4, 5, 2, 3, 4, 5, 6, 6, 8, 8, 7, 7, 8, 8 };
static uint8_t sig_ctx_tab[4][16];

static void build_sig_ctx(void)
{
	for (int p = 0; p < 16; p++) {
		const int xp = p & 3, yp = p >> 2;

		sig_ctx_tab[0][p] = (uint8_t)(xp + yp == 0 ? 2 : xp + yp < 3 ? 1 : 0);
		sig_ctx_tab[1][p] = (uint8_t)(yp == 0 ? 2 : yp == 1 ? 1 : 0);
		sig_ctx_tab[2][p] = (uint8_t)(xp == 0 ? 2 : xp == 1 ? 1 : 0);
		sig_ctx_tab[3][p] = 2;
	}
}

/* the parser's tables (idempotent; the SPU program calls it once at its start) */
static void hevc_ctu_tables(void)
{
#ifndef HEVC_SPU
	static int ready;

	if (ready)
		return;
	ready = 1;
#else
	hevc_mv_tables();
#endif
	hevc_cabac_tables();
	build_scans();
	build_sig_ctx();
#ifdef HEVC_SPU
	rc_tables();
#endif
}

#ifndef HEVC_NB_WINDOW
/* ---- private state of the entropy side, picture maps (allocated by hevc_ectx_init for one SPS) ------------------ */
typedef struct {
	int pic_w, pic_h;
	int log2_ctb, w_ctb, h_ctb, n_ctb;
	int log2_min_cb, w_cb, h_cb;             /* picture size in minimum coding blocks */
	int w4, h4;
	uint8_t *ct_depth;                       /* [h_cb * w_cb] CtDepth */
	uint8_t *skip;                           /* [h_cb * w_cb] cu_skip_flag */
	uint8_t *ipm;                            /* [h4 * w4] IntraPredModeY; INTRA_DC for inter and PCM coding units */
	hevc_sao_ctb *sao;                       /* [n_ctb] SAO parameters (sources of sao_merge_left / up) */
	hevc_ctx_t ctx_wpp[HEVC_CTX_ALLOC];      /* TableStateIdxWpp / TableMpsValWpp (9.3.2.3) */
} priv_t;
#else
/* the SPU program's context variables and WPP storage (one quadword each) */
static hevc_ctx_t hevc_ctu_ctx[HEVC_CTX_ALLOC] __attribute__((aligned(128)));
static hevc_ctx_t hevc_ctu_wpp[HEVC_CTX_ALLOC] __attribute__((aligned(128)));
#endif

/* ---- the parser state of one slice segment ------------------------------------------------------------------------ */
typedef struct {
	hevc_cabac cab;                          /* the arithmetic decoder (first: its words in one place) */
	hevc_ctx_t *ctx;                         /* the context variables [HEVC_CTX_ALLOC] */
	hevc_ctx_t *ctx_wpp;                     /* their WPP storage */
	hevc_nb *nb;                             /* the neighbour maps */
	const hevc_eprm *prm;
	const hevc_slice_ent *se;
	const uint32_t *entry;                   /* entry_point_offset of the substreams 1 .. num_entry_points */
	hevc_err *err;
	hevc_mvctx mvc;
#ifndef HEVC_SPU
	const uint8_t *data;
	uint32_t eng_base;                       /* byte of data where the arithmetic decoder was (re)initialised */
	hevc_recw *rec;
	hevc_ctx_t ctx_store[HEVC_CTX_ALLOC];
#else
	uint8_t *wp;                             /* the record write pointer (the program's CTU buffer) */
	uint32_t rc_pf;                          /* residual_coding: sign_data_hiding_enabled_flag << 2,
	                                            transform_skip_enabled_flag << 3 (CQ_RCF's bits) */
#endif
	/* slice segment */
	int slice_idx;
	uint32_t slice_addr;                     /* SliceAddrRs */
	int slice_type, slice_qp, init_type;
	int log2_ctb, ctb_size;
	int log2_qg;                             /* Log2MinCuQpDeltaSize */
	uint32_t size;                           /* bytes of the slice data */
	int n_sub, sub;                          /* substreams and the current one */
	uint32_t sub_start, sub_end;             /* bytes of the current substream in the slice data */
	/* CTB */
	int ctb_addr, x_ctb, y_ctb;
	int cx, cy;                              /* its column and row (counted: no division on the SPU) */
	int n_cu;
	/* quantisation group (8.6.1) */
	int is_cu_qp_delta_coded, cu_qp_delta_val;
	int qg_x, qg_y, qg_pred_valid, qp_pred;
	int first_qg;                            /* next QG is the first of the slice or of a CTB row (WPP) */
	int last_qpy;                            /* QpY of the previous coding unit in decoding order */
	/* statistics */
	uint32_t ctus, cus, tus, coded_sb;
} pst;

/* one coding unit */
typedef struct {
	int x0, y0, log2, n, depth;
	int pred;                                /* HEVC_PRED_* */
	int part;                                /* HEVC_PART_* */
	int bypass, pcm;
	int intra_split, max_trafo_depth;
	int merge0;                              /* merge_flag[x0][y0] */
	int ipm_c;                               /* IntraPredModeC */
	uint8_t ipm[4];                          /* IntraPredModeY of the prediction blocks (z-order) */
	int n_tu;
} cu_t;

/* the engine: E (a pointer to the decoder in use: the parser state's, or a function's local copy) and C (the context
   variables) are in scope wherever bins are decoded */
#define ENGINE(s)        hevc_cabac *const E = &(s)->cab; hevc_ctx_t *const C = (s)->ctx
#define ENGINE_LOCAL(s)  hevc_cabac e_ = (s)->cab; hevc_cabac *const E = &e_; hevc_ctx_t *const C = (s)->ctx
#define ENGINE_SAVE(s)   ((s)->cab = e_)
/* a call that decodes bins with the parser state's engine, from a function with a local copy */
#define ENGINE_CALL(s, call) ({ int r_; ENGINE_SAVE(s); r_ = (call); e_ = (s)->cab; r_; })
#define DEC(ci)          hevc_cabac_decision(E, &C[ci])
#define BYP()            hevc_cabac_bypass(E)
#define BYPN(n)          hevc_cabac_bypass_bits(E, (n))
#define FAIL(...)        hevc_fail(s->err, HEVC_E_BITSTREAM, __VA_ARGS__)

/* ---- the record writer (hevc_rec.h byte order): hevc_recw in the Mac model, a write pointer on the SPU ------------
   RW_*: through the parser state; RL_*: a function's local writer (RL_OPEN / RL_CLOSE around it) */
#ifndef HEVC_SPU
typedef size_t rec_at;
#define RW_U8(s, v)        hevc_recw_u8((s)->rec, (v))
#define RW_U16(s, v)       hevc_recw_u16((s)->rec, (v))
#define RW_S16(s, v)       hevc_recw_s16((s)->rec, (v))
#define RW_AT(s)           ((s)->rec->pos)
#define RW_PUT8(s, at, v)  hevc_recw_put8((s)->rec, (at), (v))
#define RW_PUT16(s, at, v) hevc_recw_put16((s)->rec, (at), (v))
#define RL_OPEN(s)         hevc_recw *const w_ = (s)->rec
#define RL_CLOSE(s)        ((void)w_)
#define RL_U8(v)           hevc_recw_u8(w_, (v))
#define RL_U16(v)          hevc_recw_u16(w_, (v))
#define RL_S16(v)          hevc_recw_s16(w_, (v))
#define RL_AT()            (w_->pos)
#define RL_PUT8(at, v)     hevc_recw_put8(w_, (at), (v))
#else
typedef uint8_t *rec_at;
#define RW_U8(s, v)        (*(s)->wp++ = (uint8_t)(v))
#define RW_U16(s, v)       do { const unsigned v_ = (unsigned)(v); (s)->wp[0] = (uint8_t)(v_ >> 8); \
                                (s)->wp[1] = (uint8_t)v_; (s)->wp += 2; } while (0)
#define RW_S16(s, v)       RW_U16(s, (unsigned)(uint16_t)(int16_t)(v))
#define RW_AT(s)           ((s)->wp)
#define RW_PUT8(s, at, v)  (*(at) = (uint8_t)(v))
#define RW_PUT16(s, at, v) do { const unsigned v_ = (unsigned)(v); (at)[0] = (uint8_t)(v_ >> 8); \
                                (at)[1] = (uint8_t)v_; } while (0)
#define RL_OPEN(s)         uint8_t *w_ = (s)->wp
#define RL_CLOSE(s)        ((s)->wp = w_)
#define RL_U8(v)           (*w_++ = (uint8_t)(v))
#define RL_U16(v)          do { const unsigned v_ = (unsigned)(v); w_[0] = (uint8_t)(v_ >> 8); \
                                w_[1] = (uint8_t)v_; w_ += 2; } while (0)
#define RL_S16(v)          RL_U16((unsigned)(uint16_t)(int16_t)(v))
#define RL_AT()            (w_)
#define RL_PUT8(at, v)     (*(at) = (uint8_t)(v))

/* The SPU's record writer for the record's busy parts (coefficient blocks, prediction units): the quadword at qp lives
   in acc, its bytes before offset o are written; rq_put (with the residual coding below) appends up to 16 bytes at a
   time by one rotate and selects, storing the quadword every time (its bytes from o on are no records: what comes
   later covers them) - no byte read-modify-write, no branch. */
typedef struct {
	spe_u8 *qp;
	spe_u8 acc;
	uint32_t o;
} recq;

static inline __attribute__((always_inline)) void rq_open(recq *q, uint8_t *w)
{
	q->qp = (spe_u8 *)(void *)((uintptr_t)w & ~(uintptr_t)15);
	q->o = (uint32_t)((uintptr_t)w & 15);
	q->acc = *q->qp;
}

/* the first n bytes (0 .. 16) of v appended */
static inline __attribute__((always_inline)) void rq_put(recq *q, spe_u8 v, uint32_t n)
{
	const uint32_t o = q->o, e = o + n;
	const spe_u8 r = spe_rotq(v, (int)(16 - o));             /* byte 0 of v at byte o */
	const spe_u8 acc = spe_sel8(q->acc, r, spe_maskb(0xFFFFu >> o));

	*q->qp = acc;
	q->qp += e >> 4;
	q->acc = spe_sel8(acc, r, spe_u8_of32(spe_maskw(0u - (e >> 4))));
	q->o = e & 15;
}

static inline __attribute__((always_inline)) uint8_t *rq_close(recq *q)
{
	*q->qp = q->acc;
	return (uint8_t *)q->qp + q->o;
}

/* n bytes (n <= 64) of the quadwords src to the record at w, whole quadwords (the bytes after the n in the last one
   are no records: what comes later covers them, as with recq); returns the new write pointer */
static inline __attribute__((always_inline)) uint8_t *rq_copy(uint8_t *w, const spe_u8 *src, int n)
{
	spe_u8 *q = (spe_u8 *)(void *)((uintptr_t)w & ~(uintptr_t)15);
	const int o = (int)((uintptr_t)w & 15), nq = (o + n + 15) >> 4, ns = (n + 15) >> 4;
	/* destination byte j of quadword k <- source byte 16 k + j - o: from quadword k - 1 (j < o) or k */
	const spe_u8 pat = spe_splat8(0x10 - o) + (spe_u8){ 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15 };
	spe_u8 prev = src[0];

	q[0] = spe_sel8(q[0], spe_shuf(src[0], src[0], pat), spe_bytes(o, 16 - o));
	for (int k = 1; k < nq; k++) {
		const spe_u8 cur = src[k < ns ? k : ns - 1];

		q[k] = spe_shuf(prev, cur, pat);
		prev = cur;
	}
	return w + n;
}
#endif

/* ---- the slice data and the engine's position in it ------------------------------------------------------------ */
#ifndef HEVC_SPU
#define SRC_BYTE(s, i)     ((unsigned)(s)->data[i])
#else
#define SRC_BYTE(s, i)     ((unsigned)HEVC_SRC_BYTE(i))
#endif

/* 9.3.2.5: (re)initialise the arithmetic decoder at byte pos of the slice data, for a substream ending at end */
static int eng_start(pst *s, uint32_t pos, uint32_t end)
{
#ifndef HEVC_SPU
	s->eng_base = pos;
	return hevc_cabac_start(&s->cab, s->data + pos, end - pos);
#else
	return hevc_cabac_start_at(&s->cab, pos, end);
#endif
}

/* the bit of the slice data after the last bit the arithmetic decoder read */
static inline uint32_t eng_bit(const pst *s)
{
#ifndef HEVC_SPU
	return s->eng_base * 8 + hevc_cabac_bitpos(&s->cab);
#else
	return hevc_cabac_bitpos(&s->cab);
#endif
}

/* ---- binarisations with bypass bins ---------------------------------------------------------------------------------- */
/* 9.3.3.3 k-th order Exp-Golomb (bypass): the value, or -1 when the prefix is longer than any legal value needs */
HEVC_HOT int32_t exp_golomb(hevc_cabac *E, int k, int max_prefix)
{
	uint32_t v = 0;
	int n = 0;

	while (BYP()) {
		if (++n > max_prefix)
			return -1;
		v += 1u << k;
		k++;
	}
	return (int32_t)(v + BYPN(k));
}

/* ---- SAO (7.3.8.3, 7.4.9.3) -------------------------------------------------------------------------------------------- */
#ifndef HEVC_SPU                                 /* (the SPU's: in its coding_tree_unit) */
static int sao_syntax(pst *s, int rx, int ry, hevc_sao_ctb *o)
{
	const int w_ctb = s->prm->pic_w_ctb;
	int merge_left = 0, merge_up = 0;
	ENGINE_LOCAL(s);

	memset(o, 0, sizeof(*o));
	/* leftCtbInSliceSeg = CtbAddrInRs > SliceAddrRs, upCtbInSliceSeg = CtbAddrInRs - PicWidthInCtbsY >= SliceAddrRs;
	   one tile: leftCtbInTile and upCtbInTile are 1 */
	if (rx > 0 && (uint32_t)s->ctb_addr > s->slice_addr)
		merge_left = DEC(HEVC_CTX_SAO_MERGE);
	if (ry > 0 && !merge_left && s->ctb_addr - w_ctb >= (int)s->slice_addr)
		merge_up = DEC(HEVC_CTX_SAO_MERGE);
	if (merge_left || merge_up) {
		*o = *(merge_left ? hevc_nb_sao_left(s->nb) : hevc_nb_sao_up(s->nb));
		ENGINE_SAVE(s);
		return 0;
	}
	for (int c = 0; c < 3; c++) {
		int t;

		if (!(c == 0 ? s->prm->sao_luma : s->prm->sao_chroma))
			continue;                                /* SaoTypeIdx inferred 0 */
		if (c < 2)                                   /* sao_type_idx_luma / _chroma: TR cMax 2, bin 1 bypass */
			t = DEC(HEVC_CTX_SAO_TYPE) ? (BYP() ? 2 : 1) : 0;
		else
			t = o->type[1];                          /* Cr shares SaoTypeIdx with Cb */
		o->type[c] = (uint8_t)t;
		if (t == 0)
			continue;
		{
			int abs[4];

			/* sao_offset_abs: TR, cMax = (1 << (Min(bitDepth, 10) - 5)) - 1 = 7 for 8 bit, bypass */
			for (int i = 0; i < 4; i++) {
				int v = 0;

				while (v < 7 && BYP())
					v++;
				abs[i] = v;
			}
			if (t == 1) {                            /* band offset: signs, then sao_band_position FL 5 */
				for (int i = 0; i < 4; i++)
					o->offset[c][i] = (int8_t)(abs[i] && BYP() ? -abs[i] : abs[i]);
				o->band_pos[c] = (uint8_t)BYPN(5);
			} else {                                 /* edge offset: + + - -, sao_eo_class FL 2 (Cr: Cb's) */
				o->offset[c][0] = (int8_t)abs[0];
				o->offset[c][1] = (int8_t)abs[1];
				o->offset[c][2] = (int8_t)-abs[2];
				o->offset[c][3] = (int8_t)-abs[3];
				o->eo_class[c] = (uint8_t)(c < 2 ? BYPN(2) : o->eo_class[1]);
			}
		}
	}
	ENGINE_SAVE(s);
	return 0;
}
#endif

/* ---- QpY (8.6.1) ------------------------------------------------------------------------------------------------------- */
#ifndef HEVC_SPU
/* qPY_PRED of the current quantisation group, from qPY_PREV and the QpY left of / above (xQg, yQg) inside the CTB */
static int qp_prediction(pst *s)
{
	const int mask = s->ctb_size - 1;
	const int prev = s->first_qg ? s->slice_qp : s->last_qpy;
	const int a = (s->qg_x & mask) ? (int)hevc_nb_qp(s->nb, s->qg_x - 1, s->qg_y) : prev;
	const int b = (s->qg_y & mask) ? (int)hevc_nb_qp(s->nb, s->qg_x, s->qg_y - 1) : prev;

	s->first_qg = 0;
	return (a + b + 1) >> 1;
}
#endif

/* ---- residual coding (7.3.8.11, 9.3.4.2.3 - 9.3.4.2.7, 9.3.3.11) ---------------------------------------------------- */
#ifndef HEVC_SPU
/* coeff_abs_level_remaining (9.3.3.11): prefix TR (cMax 4 << cRiceParam) and suffix EGk (k = cRiceParam + 1) */
HEVC_HOT int32_t coeff_abs_level_remaining(hevc_cabac *E, int rice)
{
	int ones = 0;

	while (BYP())
		if (++ones > 4 + 20)
			return -1;                               /* far beyond any 16-bit level */
	if (ones < 4)
		return (int32_t)(((uint32_t)ones << rice) + BYPN(rice));
	{
		const int e = ones - 4, k = rice + 1;

		return (int32_t)((4u << rice) + (((1u << e) - 1) << k) + BYPN(k + e));
	}
}
#else
/* the SPU's coeff_abs_level_remaining is in residual_coding (8 bins looked at once, two values from them when they
   fit); here the rest of one whose prefix starts with 4 ones (already consumed): bin by bin; -1 when too long */
#ifdef __SPU__
/* coeff_abs_level_escape with looks at 8 bins (the run's range r and reciprocal rc): the prefix's further ones counted
   by clz of the look, the suffix as one or two runs of up to 16 */
static int32_t rc_escape_q(hevc_cabac *E, qword r, qword rc, int rice)
{
	uint32_t q = si_to_uint(hevc_cabac_peek8q(E, r, rc)), ones = hevc_cabac_clz(~(q << 24)), n;
	int e = 0;

	while (HEVC_UNLIKELY(ones == 8)) {
		hevc_cabac_skipq(E, r, si_from_uint(q), si_il(8));
		if ((e += 8) > 20)
			return -1;                               /* far beyond any 16-bit level */
		q = si_to_uint(hevc_cabac_peek8q(E, r, rc));
		ones = hevc_cabac_clz(~(q << 24));
	}
	hevc_cabac_skipq(E, r, si_from_uint(q), si_from_uint(ones + 1));
	if ((e += (int)ones) > 20)
		return -1;
	n = (uint32_t)(rice + 1 + e);
	q = (4u << rice) + (((1u << e) - 1) << (rice + 1));
	if (HEVC_UNLIKELY(n > 16))
		q += hevc_cabac_bypass_n16q(E, r, rc, (int)n - 16) << 16, n = 16;
	return (int32_t)(q + hevc_cabac_bypass_n16q(E, r, rc, (int)n));
}
#endif

static int32_t coeff_abs_level_escape(hevc_cabac *E, int rice)
{
	int ones = 4;

	while (BYP())
		if (++ones > 4 + 20)
			return -1;                               /* far beyond any 16-bit level */
	{
		const int e = ones - 4, k = rice + 1;

		return (int32_t)((4u << rice) + (((1u << e) - 1) << k) + BYPN(k + e));
	}
}
#endif

#ifndef HEVC_SPU
static int residual_coding(pst *s, const cu_t *cu, int x0, int y0, int log2, int cidx, int *ts_flag)
{
	const hevc_eprm *prm = s->prm;
	const int nsb = 1 << (log2 - 2);
	const int sig_base = HEVC_CTX_SIG + (cidx ? 27 : 0);
	const int gt1_base = HEVC_CTX_GT1 + (cidx ? 16 : 0);
	const int gt2_base = HEVC_CTX_GT2 + (cidx ? 4 : 0);
	const int csbf_base = HEVC_CTX_CSBF + (cidx ? 2 : 0);
	const int hiding = prm->sign_data_hiding && !cu->bypass;
	int ctx_off, ctx_shift, cmax, px, py, lx, ly, scan = 0, last_sb, last_pos, g1state = 1, n_out = 0;
	uint64_t csbf = 0;                               /* coded_sub_block_flag, bit yS * 8 + xS */
	const uint8_t *sbscan, *cscan;
	rec_at nsb_at;
	ENGINE_LOCAL(s);
	RL_OPEN(s);

	/* transform_skip_flag: Log2MaxTransformSkipSize is 2 in version 1 */
	*ts_flag = 0;
	if (prm->transform_skip && !cu->bypass && log2 == 2)
		*ts_flag = DEC(HEVC_CTX_TSKIP + (cidx ? 1 : 0));

	/* last_sig_coeff_x/y_prefix: TR cMax (log2TrafoSize << 1) - 1, ctxInc (binIdx >> ctxShift) + ctxOffset */
	if (cidx == 0) {
		ctx_off = 3 * (log2 - 2) + ((log2 - 1) >> 2);
		ctx_shift = (log2 + 1) >> 2;
	} else {
		ctx_off = 15;
		ctx_shift = log2 - 2;
	}
	cmax = (log2 << 1) - 1;
	px = 0;
	while (px < cmax && DEC(HEVC_CTX_LAST_X + ctx_off + (px >> ctx_shift)))
		px++;
	py = 0;
	while (py < cmax && DEC(HEVC_CTX_LAST_Y + ctx_off + (py >> ctx_shift)))
		py++;
	/* suffixes FL with (prefix >> 1) - 1 bits (7.4.9.11) */
	lx = px > 3 ? (1 << ((px >> 1) - 1)) * (2 + (px & 1)) + (int)BYPN((px >> 1) - 1) : px;
	ly = py > 3 ? (1 << ((py >> 1) - 1)) * (2 + (py & 1)) + (int)BYPN((py >> 1) - 1) : py;

	/* scanIdx (7.4.9.11): mode dependent for intra 4x4 (luma and chroma) and 8x8 luma */
	if (cu->pred == HEVC_PRED_INTRA && (log2 == 2 || (log2 == 3 && cidx == 0))) {
		const int m = cidx ? cu->ipm_c : (int)hevc_nb_ipm(s->nb, x0, y0);

		scan = (m >= 6 && m <= 14) ? 2 : (m >= 22 && m <= 30) ? 1 : 0;
	}
	if (scan == 2) {                                 /* vertical scan: the coordinates are swapped */
		const int t = lx;

		lx = ly;
		ly = t;
	}
	sbscan = scan_xy[log2 - 2][scan];
	cscan = scan_xy[2][scan];
	last_sb = scan_pos[log2 - 2][scan][((ly >> 2) << (log2 - 2)) + (lx >> 2)];
	last_pos = scan_pos[2][scan][((ly & 3) << 2) + (lx & 3)];

	nsb_at = RL_AT();
	RL_U8(0);                                        /* n_sb, patched */
	for (int i = last_sb; i >= 0; i--) {
		const int xs = sbscan[i] & 15, ys = sbscan[i] >> 4;
		const int right = xs + 1 < nsb ? (int)(csbf >> (ys * 8 + xs + 1)) & 1 : 0;
		const int below = ys + 1 < nsb ? (int)(csbf >> ((ys + 1) * 8 + xs)) & 1 : 0;
		int coded = 1, infer_dc = 0, n = 15;
		uint32_t sig = 0;                            /* bit n: sig_coeff_flag of scan position n */

		if (i < last_sb && i > 0) {                  /* coded_sub_block_flag, ctxInc Min(csbfCtx, 1) (+2 chroma) */
			coded = DEC(csbf_base + (right | below));
			infer_dc = 1;
		}
		if (!coded)
			continue;
		csbf |= 1ull << (ys * 8 + xs);
		if (i == last_sb) {
			sig = 1u << last_pos;
			n = last_pos - 1;
		}
		/* sig_coeff_flag (9.3.4.2.5) */
		{
			const uint8_t *tab = sig_ctx_tab[right | below << 1];
			const int add = (cidx == 0 && (xs | ys) ? 3 : 0) +
			                (log2 == 3 ? (scan == 0 ? 9 : 15) : (cidx == 0 ? 21 : 12));

			for (; n >= 0; n--) {
				const int p = ((cscan[n] >> 4) << 2) + (cscan[n] & 15);
				int sc;

				if (n == 0 && infer_dc) {            /* inferred 1: no other coefficient of the sub-block is set */
					sig |= 1;
					break;
				}
				if (log2 == 2)
					sc = ctx_idx_map[p];
				else if ((xs | ys) == 0 && p == 0)
					sc = 0;                          /* xC + yC == 0 */
				else
					sc = tab[p] + add;
				if (DEC(sig_base + sc)) {
					sig |= 1u << n;
					infer_dc = 0;
				}
			}
		}
		if (!sig)
			continue;                                /* only the DC sub-block can be coded without a coefficient */
		{
			int ctx_set = (i == 0 || cidx > 0) ? 0 : 2, g1ctx = 1, first_g1 = -1, cnt = 0, gt2 = 0;
			uint32_t gt1 = 0, sbits;
			const int last_sig = 31 - __builtin_clz(sig), first_sig = __builtin_ctz(sig);
			const int hidden = hiding && last_sig - first_sig > 3;
			const int nsig = __builtin_popcount(sig), nsign = nsig - hidden;
			int rice = 0, num = 0, sum = 0;
			uint32_t mask = 0;
			int16_t lv[16];

			/* coeff_abs_level_greater1_flag (9.3.4.2.6): ctxSet + 1 when the previous sub-block with greater1 flags
			   ended with greater1Ctx 0 (lastGreater1Ctx); greater1Ctx 1, 0 after a 1, else up to 3 */
			if (g1state == 0)
				ctx_set++;
			for (int m = last_sig; m >= 0 && cnt < 8; m--) {
				if (!(sig >> m & 1))
					continue;
				if (DEC(gt1_base + ctx_set * 4 + g1ctx)) {
					gt1 |= 1u << m;
					if (first_g1 < 0)
						first_g1 = m;
					g1ctx = 0;
				} else if (g1ctx > 0 && g1ctx < 3) {
					g1ctx++;
				}
				cnt++;
			}
			g1state = g1ctx;
			/* coeff_abs_level_greater2_flag (9.3.4.2.7) of lastGreater1ScanPos */
			if (first_g1 >= 0)
				gt2 = DEC(gt2_base + ctx_set);
			/* coeff_sign_flag (bypass), from the highest scan position down; sign data hiding (7.3.8.11) leaves
			   out the sign of firstSigScanPos */
			sbits = nsign ? BYPN(nsign) << (32 - nsign) : 0;
			for (int m = last_sig; m >= 0; m--) {
				int base, a, v, p;

				if (!(sig >> m & 1))
					continue;
				base = 1 + (int)(gt1 >> m & 1) + (m == first_g1 ? gt2 : 0);
				a = base;
				if (base == (num < 8 ? (m == first_g1 ? 3 : 2) : 1)) {
					const int32_t rem = coeff_abs_level_remaining(E, rice);

					if (HEVC_UNLIKELY(rem < 0 || rem > 32768))
						return FAIL("coeff_abs_level_remaining too long (CTB %d, TB %dx%d at %d,%d)", s->ctb_addr,
						            1 << log2, 1 << log2, x0, y0);
					a = base + rem;
					/* cRiceParam = Min(cLastRiceParam + (cLastAbsLevel > 3 * (1 << cLastRiceParam)), 4) */
					if (a > 3 * (1 << rice) && rice < 4)
						rice++;
				}
				if (hidden && m == first_sig) {
					v = a;
				} else {
					v = (sbits >> 31) ? -a : a;
					sbits <<= 1;
				}
				if (hidden) {
					sum += a;
					if (m == first_sig && (sum & 1))
						v = -v;
				}
				/* TransCoeffLevel in CoeffMinY .. CoeffMaxY = -32768 .. 32767 (7.4.9.11) */
				if (HEVC_UNLIKELY(v < -32768 || v > 32767))
					return FAIL("coefficient level %d out of the 16-bit range (CTB %d)", v, s->ctb_addr);
				p = ((cscan[m] >> 4) << 2) + (cscan[m] & 15);
				lv[p] = (int16_t)v;
				mask |= 1u << p;
				num++;
			}
			/* the coded sub-block: position, significance mask (raster bit y * 4 + x), levels by ascending bit */
			RL_U8((unsigned)(ys << 3 | xs));
			RL_U16(mask);
			for (uint32_t mm = mask; mm; mm &= mm - 1)
				RL_S16(lv[__builtin_ctz(mm)]);
			n_out++;
		}
	}
	RL_PUT8(nsb_at, (unsigned)n_out);
	RL_CLOSE(s);
	ENGINE_SAVE(s);
	s->coded_sb += (uint32_t)n_out;
	return 0;
}

#else /* HEVC_SPU */
/* ---- residual coding on the SPU ------------------------------------------------------------------------------------
   The syntax, records and checks of the Mac model's residual_coding above (the oracle), written for the SPU's
   pipelines: decoded bins go into masks and quadwords rather than into branches, the bins of a run are straight code
   (the engine makes room for the whole run first, hevc_cabac_need; the sequences count their bins at once), and the
   work per coefficient is done once per sub-block with quadwords. On the SPU the bin steps of the sequences are
   written with the si_ intrinsics (hevc_cabac_q, hevc_cabac_dec_si: every operand a register, so that GCC copies
   nothing between scalar and vector views on the range's chain); elsewhere the same steps in the portable helpers.
   The hot bin sequences are inline asm (RC_PFX_ASM, RC_SIG_ASM, RC_G1_ASM, RC_REM_ASM below; the portable code
   beside them is the Mac simulation's and the reference): pairs of an even and an odd instruction a cycle, the
   decision's chain 20 cycles (the LPS lane keeps its context's state bits; rs | 0x7FFFFF minus the lane against
   v | 0x7FFFFF is the exact compare; the next lane's rotate count from the range before its shift), entries by a
   bi hinted at least 11 cycles ahead, each block's size independent of its start's alignment (GCC's dual-issue
   padding after it stays right). Per TB: last_sig_coeff_x/y_prefix (RC_PFX_ASM) after a top-up of the window, the
   next bin's context loaded before this one's is stored. Per coded sub-block:
     sig_coeff_flag   the window topped up first (in the shadow of the asm's entry); the halfword offsets of the
                      contexts of its 16 positions (rc_hoff4 / rc_hpat, from a base pointer of the sub-block);
                      positions top .. 1 as straight code entered at top (RC_SIG_ASM): each loads the next position's
                      context before it stores its own, and takes its new value instead when both are the same context
                      (no load waits for a store); the bins as MPS masks and valMps bytes, gbb makes the mask (bit n:
                      scan position n); then position 0 (inferred 1 when the sub-block's flag was decoded and no other
                      position is significant)
     greater1 / 2     the first 8 significant positions from the top (RC_G1_ASM): greater1Ctx is 1, 2, 3, 3, .. up to
                      the first 1 and 0 after it, so the contexts are the set's 1, 2, 3 (fresh, then 3 chained) and 0
                      (fresh after the first 1, then chained) - one select per bin, held in registers; the flags by rank
                      (bit 15 - t: the t-th significant position from the top); the greater2 flag decoded without a
                      branch and undone when no greater1 flag is 1
     signs            one bypass run, the run's reciprocal of the range looked up once for the signs and the remaining
                      values (the range does not change in bypass decoding)
     ranks            in byte lanes (lane j = scan position 15 - j): a lane's rank is the exclusive prefix count of the
                      significant lanes before it; the sign and the greater1 flag of a lane are then byte rank of the
                      run's mask (one shufb each), and the masks of the first 8 positions, of lastGreater1ScanPos and of
                      the positions that need a remaining value follow lane by lane
     remaining        only for the positions that need it, in decoding order (RC_REM_ASM): one look at 8 bins a value,
                      its rc_rv entry gives the bins it takes, their number for the skip and the value, which goes into
                      the halfword lane of its position; escapes in C
     levels           16 halfwords at once: base levels from the masks, remaining values, signs, the hidden sign from
                      the parity of the lanes' low bits; scan order lanes L0 lane i = scan position 7 - i, L1 lane i =
                      15 - i, shuffled to raster order lanes R0 lane j = raster position 7 - j, R1 lane j = 15 - j; the
                      record's masks from the significance alone (no level needed), the levels packed (rc_pack) and
                      appended by rq_put (no branch) */
#ifndef __SPU__                                  /* (the SPU's: rc_hoff4, rc_hpat below) */
static spe_u8 rc_ctxo4[3];                   /* byte n: 16 x ctxIdxMap of scan position n (4x4 TBs) in scan s */
static spe_u8 rc_pato[3][4];                 /* byte n: 16 x sig_ctx_tab[prevCsbf][raster position of scan position n] */
#endif
static spe_u8 rc_perm[3][2];                 /* (L0, L1) -> R0, R1 in scan s */
static spe_u8 rc_pack[256];                  /* the R lanes of the raster positions set in b (8 bits), ascending */
static spe_u8 rc_ins[16][2];                 /* scan position m's halfword into (L0, L1), from source bytes 2, 3 */
/* coeff_abs_level_remaining (9.3.3.11) from the next 8 bypass bins b (the first in bit 7) with cRiceParam r (0 .. 4):
   rc_rem[r][b] = v | n << 8 | i1 << 12 | i2 << 13 | i3 << 14 with v the value (a prefix of fewer than 4 ones: ones << r
   | the r suffix bins), n its bins (ones + 1 + r <= 8) and ik the step of cRiceParam after it when the base level is k
   (k + v > 3 << r, r < 4); 0x8000 for a prefix of 4 ones (an escape: the rest bin by bin) */
#ifndef __SPU__                                  /* (the SPU's: rc_rv below) */
static uint16_t rc_rem[5][256];
#else
/* the sig_coeff_flag contexts' byte offsets as halfwords (the asm steps' rotqbyi brings one into the low halfword of
   word 0, the one before it into the high halfword: a multiple of 2^20 there, which the local store's address mask
   drops): [0] positions 8 .. 15, [1] positions 0 .. 7 (halfword p & 7) - of 4x4 TBs (rc_hoff4) and by prevCsbf */
static spe_u16 rc_hoff4[3][2];
static spe_u16 rc_hpat[3][4][2];
/* coeff_abs_level_remaining (RC_REM_ASM) per cRiceParam r and next 8 bins q (the first in bit 7): row r indexed by
   q >> (4 - r) (its code - 4 ones, their 0, r suffix bins - lies in the first 4 + r bins); (X << 7) << 16 | value << 8
   | n with n the bins it takes (prefix ones + 1 + r <= 8), X those bins as a number (q >> (8 - n): the skip subtracts
   X R << 23, mpyh by R) and the value; 0 for a prefix of 4 ones (an escape: n = 0). The look at q0 + 1 may read one
   past a row (never taken: q < 256). */
/* (rows of 16, 32, 64, 128, 256 entries at 0, 16, 48, 112, 240) */
static const uint32_t rc_rv[496] __attribute__((aligned(16))) = {
	0x00000001, 0x00000001, 0x00000001, 0x00000001, 0x00000001, 0x00000001, 0x00000001, 0x00000001,
	0x01000102, 0x01000102, 0x01000102, 0x01000102, 0x03000203, 0x03000203, 0x07000304, 0x00000000,
	0x00000002, 0x00000002, 0x00000002, 0x00000002, 0x00000002, 0x00000002, 0x00000002, 0x00000002,
	0x00800102, 0x00800102, 0x00800102, 0x00800102, 0x00800102, 0x00800102, 0x00800102, 0x00800102,
	0x02000203, 0x02000203, 0x02000203, 0x02000203, 0x02800303, 0x02800303, 0x02800303, 0x02800303,
	0x06000404, 0x06000404, 0x06800504, 0x06800504, 0x0e000605, 0x0e800705, 0x00000000, 0x00000000,
	0x00000003, 0x00000003, 0x00000003, 0x00000003, 0x00000003, 0x00000003, 0x00000003, 0x00000003,
	0x00800103, 0x00800103, 0x00800103, 0x00800103, 0x00800103, 0x00800103, 0x00800103, 0x00800103,
	0x01000203, 0x01000203, 0x01000203, 0x01000203, 0x01000203, 0x01000203, 0x01000203, 0x01000203,
	0x01800303, 0x01800303, 0x01800303, 0x01800303, 0x01800303, 0x01800303, 0x01800303, 0x01800303,
	0x04000404, 0x04000404, 0x04000404, 0x04000404, 0x04800504, 0x04800504, 0x04800504, 0x04800504,
	0x05000604, 0x05000604, 0x05000604, 0x05000604, 0x05800704, 0x05800704, 0x05800704, 0x05800704,
	0x0c000805, 0x0c000805, 0x0c800905, 0x0c800905, 0x0d000a05, 0x0d000a05, 0x0d800b05, 0x0d800b05,
	0x1c000c06, 0x1c800d06, 0x1d000e06, 0x1d800f06, 0x00000000, 0x00000000, 0x00000000, 0x00000000,
	0x00000004, 0x00000004, 0x00000004, 0x00000004, 0x00000004, 0x00000004, 0x00000004, 0x00000004,
	0x00800104, 0x00800104, 0x00800104, 0x00800104, 0x00800104, 0x00800104, 0x00800104, 0x00800104,
	0x01000204, 0x01000204, 0x01000204, 0x01000204, 0x01000204, 0x01000204, 0x01000204, 0x01000204,
	0x01800304, 0x01800304, 0x01800304, 0x01800304, 0x01800304, 0x01800304, 0x01800304, 0x01800304,
	0x02000404, 0x02000404, 0x02000404, 0x02000404, 0x02000404, 0x02000404, 0x02000404, 0x02000404,
	0x02800504, 0x02800504, 0x02800504, 0x02800504, 0x02800504, 0x02800504, 0x02800504, 0x02800504,
	0x03000604, 0x03000604, 0x03000604, 0x03000604, 0x03000604, 0x03000604, 0x03000604, 0x03000604,
	0x03800704, 0x03800704, 0x03800704, 0x03800704, 0x03800704, 0x03800704, 0x03800704, 0x03800704,
	0x08000805, 0x08000805, 0x08000805, 0x08000805, 0x08800905, 0x08800905, 0x08800905, 0x08800905,
	0x09000a05, 0x09000a05, 0x09000a05, 0x09000a05, 0x09800b05, 0x09800b05, 0x09800b05, 0x09800b05,
	0x0a000c05, 0x0a000c05, 0x0a000c05, 0x0a000c05, 0x0a800d05, 0x0a800d05, 0x0a800d05, 0x0a800d05,
	0x0b000e05, 0x0b000e05, 0x0b000e05, 0x0b000e05, 0x0b800f05, 0x0b800f05, 0x0b800f05, 0x0b800f05,
	0x18001006, 0x18001006, 0x18801106, 0x18801106, 0x19001206, 0x19001206, 0x19801306, 0x19801306,
	0x1a001406, 0x1a001406, 0x1a801506, 0x1a801506, 0x1b001606, 0x1b001606, 0x1b801706, 0x1b801706,
	0x38001807, 0x38801907, 0x39001a07, 0x39801b07, 0x3a001c07, 0x3a801d07, 0x3b001e07, 0x3b801f07,
	0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000,
	0x00000005, 0x00000005, 0x00000005, 0x00000005, 0x00000005, 0x00000005, 0x00000005, 0x00000005,
	0x00800105, 0x00800105, 0x00800105, 0x00800105, 0x00800105, 0x00800105, 0x00800105, 0x00800105,
	0x01000205, 0x01000205, 0x01000205, 0x01000205, 0x01000205, 0x01000205, 0x01000205, 0x01000205,
	0x01800305, 0x01800305, 0x01800305, 0x01800305, 0x01800305, 0x01800305, 0x01800305, 0x01800305,
	0x02000405, 0x02000405, 0x02000405, 0x02000405, 0x02000405, 0x02000405, 0x02000405, 0x02000405,
	0x02800505, 0x02800505, 0x02800505, 0x02800505, 0x02800505, 0x02800505, 0x02800505, 0x02800505,
	0x03000605, 0x03000605, 0x03000605, 0x03000605, 0x03000605, 0x03000605, 0x03000605, 0x03000605,
	0x03800705, 0x03800705, 0x03800705, 0x03800705, 0x03800705, 0x03800705, 0x03800705, 0x03800705,
	0x04000805, 0x04000805, 0x04000805, 0x04000805, 0x04000805, 0x04000805, 0x04000805, 0x04000805,
	0x04800905, 0x04800905, 0x04800905, 0x04800905, 0x04800905, 0x04800905, 0x04800905, 0x04800905,
	0x05000a05, 0x05000a05, 0x05000a05, 0x05000a05, 0x05000a05, 0x05000a05, 0x05000a05, 0x05000a05,
	0x05800b05, 0x05800b05, 0x05800b05, 0x05800b05, 0x05800b05, 0x05800b05, 0x05800b05, 0x05800b05,
	0x06000c05, 0x06000c05, 0x06000c05, 0x06000c05, 0x06000c05, 0x06000c05, 0x06000c05, 0x06000c05,
	0x06800d05, 0x06800d05, 0x06800d05, 0x06800d05, 0x06800d05, 0x06800d05, 0x06800d05, 0x06800d05,
	0x07000e05, 0x07000e05, 0x07000e05, 0x07000e05, 0x07000e05, 0x07000e05, 0x07000e05, 0x07000e05,
	0x07800f05, 0x07800f05, 0x07800f05, 0x07800f05, 0x07800f05, 0x07800f05, 0x07800f05, 0x07800f05,
	0x10001006, 0x10001006, 0x10001006, 0x10001006, 0x10801106, 0x10801106, 0x10801106, 0x10801106,
	0x11001206, 0x11001206, 0x11001206, 0x11001206, 0x11801306, 0x11801306, 0x11801306, 0x11801306,
	0x12001406, 0x12001406, 0x12001406, 0x12001406, 0x12801506, 0x12801506, 0x12801506, 0x12801506,
	0x13001606, 0x13001606, 0x13001606, 0x13001606, 0x13801706, 0x13801706, 0x13801706, 0x13801706,
	0x14001806, 0x14001806, 0x14001806, 0x14001806, 0x14801906, 0x14801906, 0x14801906, 0x14801906,
	0x15001a06, 0x15001a06, 0x15001a06, 0x15001a06, 0x15801b06, 0x15801b06, 0x15801b06, 0x15801b06,
	0x16001c06, 0x16001c06, 0x16001c06, 0x16001c06, 0x16801d06, 0x16801d06, 0x16801d06, 0x16801d06,
	0x17001e06, 0x17001e06, 0x17001e06, 0x17001e06, 0x17801f06, 0x17801f06, 0x17801f06, 0x17801f06,
	0x30002007, 0x30002007, 0x30802107, 0x30802107, 0x31002207, 0x31002207, 0x31802307, 0x31802307,
	0x32002407, 0x32002407, 0x32802507, 0x32802507, 0x33002607, 0x33002607, 0x33802707, 0x33802707,
	0x34002807, 0x34002807, 0x34802907, 0x34802907, 0x35002a07, 0x35002a07, 0x35802b07, 0x35802b07,
	0x36002c07, 0x36002c07, 0x36802d07, 0x36802d07, 0x37002e07, 0x37002e07, 0x37802f07, 0x37802f07,
	0x70003008, 0x70803108, 0x71003208, 0x71803308, 0x72003408, 0x72803508, 0x73003608, 0x73803708,
	0x74003808, 0x74803908, 0x75003a08, 0x75803b08, 0x76003c08, 0x76803d08, 0x77003e08, 0x77803f08,
	0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000,
	0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000,
};
/* per cRiceParam r (16 r): word 0 rc_rv's row, word 1 the compare of its step: (3 << r) << 8 | 0xFF in the low
   halfword, 0xFFFF above (r = 4: all ones, no step); 5 + r: word 0 r - 25 (rotm: the row's index (q >> (4 - r)) << 2
   from the look's product) */
static vec_uint4 rc_rr[10];
/* per scan position m (64 m): the controls putting byte 2 of an entry (the value, the high byte 0) into m's halfword
   lane of L0 and of L1, the control putting BASE's lane of m (1 + g) into byte 2 of word 0, and word 0 1 << m */
static const spe_u8 rc_pr[16][4] = {
	{ { 0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0a, 0x0b, 0x0c, 0x0d, 0x80, 0x12 },
	  { 0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0a, 0x0b, 0x0c, 0x0d, 0x0e, 0x0f },
	  { 0x80, 0x80, 0x0f, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80 },
	  { 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 } },
	{ { 0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0a, 0x0b, 0x80, 0x12, 0x0e, 0x0f },
	  { 0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0a, 0x0b, 0x0c, 0x0d, 0x0e, 0x0f },
	  { 0x80, 0x80, 0x0e, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80 },
	  { 0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 } },
	{ { 0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x80, 0x12, 0x0c, 0x0d, 0x0e, 0x0f },
	  { 0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0a, 0x0b, 0x0c, 0x0d, 0x0e, 0x0f },
	  { 0x80, 0x80, 0x0d, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80 },
	  { 0x00, 0x00, 0x00, 0x04, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 } },
	{ { 0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x80, 0x12, 0x0a, 0x0b, 0x0c, 0x0d, 0x0e, 0x0f },
	  { 0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0a, 0x0b, 0x0c, 0x0d, 0x0e, 0x0f },
	  { 0x80, 0x80, 0x0c, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80 },
	  { 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 } },
	{ { 0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x80, 0x12, 0x08, 0x09, 0x0a, 0x0b, 0x0c, 0x0d, 0x0e, 0x0f },
	  { 0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0a, 0x0b, 0x0c, 0x0d, 0x0e, 0x0f },
	  { 0x80, 0x80, 0x0b, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80 },
	  { 0x00, 0x00, 0x00, 0x10, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 } },
	{ { 0x00, 0x01, 0x02, 0x03, 0x80, 0x12, 0x06, 0x07, 0x08, 0x09, 0x0a, 0x0b, 0x0c, 0x0d, 0x0e, 0x0f },
	  { 0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0a, 0x0b, 0x0c, 0x0d, 0x0e, 0x0f },
	  { 0x80, 0x80, 0x0a, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80 },
	  { 0x00, 0x00, 0x00, 0x20, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 } },
	{ { 0x00, 0x01, 0x80, 0x12, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0a, 0x0b, 0x0c, 0x0d, 0x0e, 0x0f },
	  { 0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0a, 0x0b, 0x0c, 0x0d, 0x0e, 0x0f },
	  { 0x80, 0x80, 0x09, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80 },
	  { 0x00, 0x00, 0x00, 0x40, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 } },
	{ { 0x80, 0x12, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0a, 0x0b, 0x0c, 0x0d, 0x0e, 0x0f },
	  { 0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0a, 0x0b, 0x0c, 0x0d, 0x0e, 0x0f },
	  { 0x80, 0x80, 0x08, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80 },
	  { 0x00, 0x00, 0x00, 0x80, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 } },
	{ { 0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0a, 0x0b, 0x0c, 0x0d, 0x0e, 0x0f },
	  { 0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0a, 0x0b, 0x0c, 0x0d, 0x80, 0x12 },
	  { 0x80, 0x80, 0x07, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80 },
	  { 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 } },
	{ { 0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0a, 0x0b, 0x0c, 0x0d, 0x0e, 0x0f },
	  { 0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0a, 0x0b, 0x80, 0x12, 0x0e, 0x0f },
	  { 0x80, 0x80, 0x06, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80 },
	  { 0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 } },
	{ { 0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0a, 0x0b, 0x0c, 0x0d, 0x0e, 0x0f },
	  { 0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x80, 0x12, 0x0c, 0x0d, 0x0e, 0x0f },
	  { 0x80, 0x80, 0x05, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80 },
	  { 0x00, 0x00, 0x04, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 } },
	{ { 0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0a, 0x0b, 0x0c, 0x0d, 0x0e, 0x0f },
	  { 0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x80, 0x12, 0x0a, 0x0b, 0x0c, 0x0d, 0x0e, 0x0f },
	  { 0x80, 0x80, 0x04, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80 },
	  { 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 } },
	{ { 0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0a, 0x0b, 0x0c, 0x0d, 0x0e, 0x0f },
	  { 0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x80, 0x12, 0x08, 0x09, 0x0a, 0x0b, 0x0c, 0x0d, 0x0e, 0x0f },
	  { 0x80, 0x80, 0x03, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80 },
	  { 0x00, 0x00, 0x10, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 } },
	{ { 0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0a, 0x0b, 0x0c, 0x0d, 0x0e, 0x0f },
	  { 0x00, 0x01, 0x02, 0x03, 0x80, 0x12, 0x06, 0x07, 0x08, 0x09, 0x0a, 0x0b, 0x0c, 0x0d, 0x0e, 0x0f },
	  { 0x80, 0x80, 0x02, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80 },
	  { 0x00, 0x00, 0x20, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 } },
	{ { 0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0a, 0x0b, 0x0c, 0x0d, 0x0e, 0x0f },
	  { 0x00, 0x01, 0x80, 0x12, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0a, 0x0b, 0x0c, 0x0d, 0x0e, 0x0f },
	  { 0x80, 0x80, 0x01, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80 },
	  { 0x00, 0x00, 0x40, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 } },
	{ { 0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0a, 0x0b, 0x0c, 0x0d, 0x0e, 0x0f },
	  { 0x80, 0x12, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0a, 0x0b, 0x0c, 0x0d, 0x0e, 0x0f },
	  { 0x80, 0x80, 0x00, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80 },
	  { 0x00, 0x00, 0x80, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 } },
};
/* the last significant coefficient by its coordinates as decoded (the vertical scan's tables transposed: no swap),
   per scanIdx: rc_lsb its sub-block, last_sb | xS << 8 | yS << 12 | dc0 << 15 (log2TrafoSize > 2, last_sb 0) by
   (y >> 2) << (log2TrafoSize - 2) | x >> 2, for
   log2TrafoSize 2 .. 5 at 8, 24, 40, 64 (16-byte aligned: rotated by its offset alone), each part after its 16
   bytes of the position in the sub-block by (y & 3) << 2 | (x & 3) (made by a script from scan_xy / scan_pos: the
   TB's set-up is even-pipe bound, loads and odd-pipe shifts cost none of it) */
static const uint16_t rc_lsb[3][128] __attribute__((aligned(16))) = {
	{
		0x0002, 0x0509, 0x0104, 0x080c, 0x0307, 0x0b0e, 0x060a, 0x0d0f,
		0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000,
		0x0002, 0x0509, 0x0104, 0x080c, 0x0307, 0x0b0e, 0x060a, 0x0d0f,
		0x8000, 0x0102, 0x1001, 0x1103, 0x0000, 0x0000, 0x0000, 0x0000,
		0x0002, 0x0509, 0x0104, 0x080c, 0x0307, 0x0b0e, 0x060a, 0x0d0f,
		0x8000, 0x0102, 0x0205, 0x0309, 0x1001, 0x1104, 0x1208, 0x130c,
		0x2003, 0x2107, 0x220b, 0x230e, 0x3006, 0x310a, 0x320d, 0x330f,
		0x0002, 0x0509, 0x0104, 0x080c, 0x0307, 0x0b0e, 0x060a, 0x0d0f,
		0x8000, 0x0102, 0x0205, 0x0309, 0x040e, 0x0514, 0x061b, 0x0723,
		0x1001, 0x1104, 0x1208, 0x130d, 0x1413, 0x151a, 0x1622, 0x172a,
		0x2003, 0x2107, 0x220c, 0x2312, 0x2419, 0x2521, 0x2629, 0x2730,
		0x3006, 0x310b, 0x3211, 0x3318, 0x3420, 0x3528, 0x362f, 0x3735,
		0x400a, 0x4110, 0x4217, 0x431f, 0x4427, 0x452e, 0x4634, 0x4739,
		0x500f, 0x5116, 0x521e, 0x5326, 0x542d, 0x5533, 0x5638, 0x573c,
		0x6015, 0x611d, 0x6225, 0x632c, 0x6432, 0x6537, 0x663b, 0x673e,
		0x701c, 0x7124, 0x722b, 0x7331, 0x7436, 0x753a, 0x763d, 0x773f,
	},
	{
		0x0001, 0x0203, 0x0405, 0x0607, 0x0809, 0x0a0b, 0x0c0d, 0x0e0f,
		0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000,
		0x0001, 0x0203, 0x0405, 0x0607, 0x0809, 0x0a0b, 0x0c0d, 0x0e0f,
		0x8000, 0x0101, 0x1002, 0x1103, 0x0000, 0x0000, 0x0000, 0x0000,
		0x0001, 0x0203, 0x0405, 0x0607, 0x0809, 0x0a0b, 0x0c0d, 0x0e0f,
		0x8000, 0x0101, 0x0202, 0x0303, 0x1004, 0x1105, 0x1206, 0x1307,
		0x2008, 0x2109, 0x220a, 0x230b, 0x300c, 0x310d, 0x320e, 0x330f,
		0x0001, 0x0203, 0x0405, 0x0607, 0x0809, 0x0a0b, 0x0c0d, 0x0e0f,
		0x8000, 0x0101, 0x0202, 0x0303, 0x0404, 0x0505, 0x0606, 0x0707,
		0x1008, 0x1109, 0x120a, 0x130b, 0x140c, 0x150d, 0x160e, 0x170f,
		0x2010, 0x2111, 0x2212, 0x2313, 0x2414, 0x2515, 0x2616, 0x2717,
		0x3018, 0x3119, 0x321a, 0x331b, 0x341c, 0x351d, 0x361e, 0x371f,
		0x4020, 0x4121, 0x4222, 0x4323, 0x4424, 0x4525, 0x4626, 0x4727,
		0x5028, 0x5129, 0x522a, 0x532b, 0x542c, 0x552d, 0x562e, 0x572f,
		0x6030, 0x6131, 0x6232, 0x6333, 0x6434, 0x6535, 0x6636, 0x6737,
		0x7038, 0x7139, 0x723a, 0x733b, 0x743c, 0x753d, 0x763e, 0x773f,
	},
	{
		0x0001, 0x0203, 0x0405, 0x0607, 0x0809, 0x0a0b, 0x0c0d, 0x0e0f,
		0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000,
		0x0001, 0x0203, 0x0405, 0x0607, 0x0809, 0x0a0b, 0x0c0d, 0x0e0f,
		0x8000, 0x1001, 0x0102, 0x1103, 0x0000, 0x0000, 0x0000, 0x0000,
		0x0001, 0x0203, 0x0405, 0x0607, 0x0809, 0x0a0b, 0x0c0d, 0x0e0f,
		0x8000, 0x1001, 0x2002, 0x3003, 0x0104, 0x1105, 0x2106, 0x3107,
		0x0208, 0x1209, 0x220a, 0x320b, 0x030c, 0x130d, 0x230e, 0x330f,
		0x0001, 0x0203, 0x0405, 0x0607, 0x0809, 0x0a0b, 0x0c0d, 0x0e0f,
		0x8000, 0x1001, 0x2002, 0x3003, 0x4004, 0x5005, 0x6006, 0x7007,
		0x0108, 0x1109, 0x210a, 0x310b, 0x410c, 0x510d, 0x610e, 0x710f,
		0x0210, 0x1211, 0x2212, 0x3213, 0x4214, 0x5215, 0x6216, 0x7217,
		0x0318, 0x1319, 0x231a, 0x331b, 0x431c, 0x531d, 0x631e, 0x731f,
		0x0420, 0x1421, 0x2422, 0x3423, 0x4424, 0x5425, 0x6426, 0x7427,
		0x0528, 0x1529, 0x252a, 0x352b, 0x452c, 0x552d, 0x652e, 0x752f,
		0x0630, 0x1631, 0x2632, 0x3633, 0x4634, 0x5635, 0x6636, 0x7637,
		0x0738, 0x1739, 0x273a, 0x373b, 0x473c, 0x573d, 0x673e, 0x773f,
	},
};
/* per scanIdx, chroma and log2TrafoSize - 2, the TB's set-up words: the byte offsets from C of the first sub-block's
   sigCtx contexts (cb0: sig_base + the TB size's offset; in hevc_ctu_ctx, the SPU program's C - cb3 48 bytes on for
   luma; 4x4: sig_base's in cb3, the first sub-block's without dc0), cv0 (the first sub-block's context offsets: rc_hoff4 for 4x4, else rc_hpat[scan][0]),
   sbscan (scan_xy) and rc_lsb's part */
static const uint32_t rc_tbp[3][2][4][4] __attribute__((aligned(16))) = {
	{
		{ { (uint32_t)(uintptr_t)((const uint8_t *)hevc_ctu_ctx + 1264), (uint32_t)(uintptr_t)rc_hoff4[0], (uint32_t)(uintptr_t)scan_xy[0][0], (uint32_t)(uintptr_t)&rc_lsb[0][8] },
		  { (uint32_t)(uintptr_t)((const uint8_t *)hevc_ctu_ctx + 1456), (uint32_t)(uintptr_t)rc_hpat[0], (uint32_t)(uintptr_t)scan_xy[1][0], (uint32_t)(uintptr_t)&rc_lsb[0][24] },
		  { (uint32_t)(uintptr_t)((const uint8_t *)hevc_ctu_ctx + 1648), (uint32_t)(uintptr_t)rc_hpat[0], (uint32_t)(uintptr_t)scan_xy[2][0], (uint32_t)(uintptr_t)&rc_lsb[0][40] },
		  { (uint32_t)(uintptr_t)((const uint8_t *)hevc_ctu_ctx + 1648), (uint32_t)(uintptr_t)rc_hpat[0], (uint32_t)(uintptr_t)scan_xy[3][0], (uint32_t)(uintptr_t)&rc_lsb[0][64] } },
		{ { (uint32_t)(uintptr_t)((const uint8_t *)hevc_ctu_ctx + 1744), (uint32_t)(uintptr_t)rc_hoff4[0], (uint32_t)(uintptr_t)scan_xy[0][0], (uint32_t)(uintptr_t)&rc_lsb[0][8] },
		  { (uint32_t)(uintptr_t)((const uint8_t *)hevc_ctu_ctx + 1888), (uint32_t)(uintptr_t)rc_hpat[0], (uint32_t)(uintptr_t)scan_xy[1][0], (uint32_t)(uintptr_t)&rc_lsb[0][24] },
		  { (uint32_t)(uintptr_t)((const uint8_t *)hevc_ctu_ctx + 1936), (uint32_t)(uintptr_t)rc_hpat[0], (uint32_t)(uintptr_t)scan_xy[2][0], (uint32_t)(uintptr_t)&rc_lsb[0][40] },
		  { (uint32_t)(uintptr_t)((const uint8_t *)hevc_ctu_ctx + 1936), (uint32_t)(uintptr_t)rc_hpat[0], (uint32_t)(uintptr_t)scan_xy[3][0], (uint32_t)(uintptr_t)&rc_lsb[0][64] } },
	},
	{
		{ { (uint32_t)(uintptr_t)((const uint8_t *)hevc_ctu_ctx + 1264), (uint32_t)(uintptr_t)rc_hoff4[1], (uint32_t)(uintptr_t)scan_xy[0][1], (uint32_t)(uintptr_t)&rc_lsb[1][8] },
		  { (uint32_t)(uintptr_t)((const uint8_t *)hevc_ctu_ctx + 1552), (uint32_t)(uintptr_t)rc_hpat[1], (uint32_t)(uintptr_t)scan_xy[1][1], (uint32_t)(uintptr_t)&rc_lsb[1][24] },
		  { (uint32_t)(uintptr_t)((const uint8_t *)hevc_ctu_ctx + 1648), (uint32_t)(uintptr_t)rc_hpat[1], (uint32_t)(uintptr_t)scan_xy[2][1], (uint32_t)(uintptr_t)&rc_lsb[1][40] },
		  { (uint32_t)(uintptr_t)((const uint8_t *)hevc_ctu_ctx + 1648), (uint32_t)(uintptr_t)rc_hpat[1], (uint32_t)(uintptr_t)scan_xy[3][1], (uint32_t)(uintptr_t)&rc_lsb[1][64] } },
		{ { (uint32_t)(uintptr_t)((const uint8_t *)hevc_ctu_ctx + 1744), (uint32_t)(uintptr_t)rc_hoff4[1], (uint32_t)(uintptr_t)scan_xy[0][1], (uint32_t)(uintptr_t)&rc_lsb[1][8] },
		  { (uint32_t)(uintptr_t)((const uint8_t *)hevc_ctu_ctx + 1984), (uint32_t)(uintptr_t)rc_hpat[1], (uint32_t)(uintptr_t)scan_xy[1][1], (uint32_t)(uintptr_t)&rc_lsb[1][24] },
		  { (uint32_t)(uintptr_t)((const uint8_t *)hevc_ctu_ctx + 1936), (uint32_t)(uintptr_t)rc_hpat[1], (uint32_t)(uintptr_t)scan_xy[2][1], (uint32_t)(uintptr_t)&rc_lsb[1][40] },
		  { (uint32_t)(uintptr_t)((const uint8_t *)hevc_ctu_ctx + 1936), (uint32_t)(uintptr_t)rc_hpat[1], (uint32_t)(uintptr_t)scan_xy[3][1], (uint32_t)(uintptr_t)&rc_lsb[1][64] } },
	},
	{
		{ { (uint32_t)(uintptr_t)((const uint8_t *)hevc_ctu_ctx + 1264), (uint32_t)(uintptr_t)rc_hoff4[2], (uint32_t)(uintptr_t)scan_xy[0][2], (uint32_t)(uintptr_t)&rc_lsb[2][8] },
		  { (uint32_t)(uintptr_t)((const uint8_t *)hevc_ctu_ctx + 1552), (uint32_t)(uintptr_t)rc_hpat[2], (uint32_t)(uintptr_t)scan_xy[1][2], (uint32_t)(uintptr_t)&rc_lsb[2][24] },
		  { (uint32_t)(uintptr_t)((const uint8_t *)hevc_ctu_ctx + 1648), (uint32_t)(uintptr_t)rc_hpat[2], (uint32_t)(uintptr_t)scan_xy[2][2], (uint32_t)(uintptr_t)&rc_lsb[2][40] },
		  { (uint32_t)(uintptr_t)((const uint8_t *)hevc_ctu_ctx + 1648), (uint32_t)(uintptr_t)rc_hpat[2], (uint32_t)(uintptr_t)scan_xy[3][2], (uint32_t)(uintptr_t)&rc_lsb[2][64] } },
		{ { (uint32_t)(uintptr_t)((const uint8_t *)hevc_ctu_ctx + 1744), (uint32_t)(uintptr_t)rc_hoff4[2], (uint32_t)(uintptr_t)scan_xy[0][2], (uint32_t)(uintptr_t)&rc_lsb[2][8] },
		  { (uint32_t)(uintptr_t)((const uint8_t *)hevc_ctu_ctx + 1984), (uint32_t)(uintptr_t)rc_hpat[2], (uint32_t)(uintptr_t)scan_xy[1][2], (uint32_t)(uintptr_t)&rc_lsb[2][24] },
		  { (uint32_t)(uintptr_t)((const uint8_t *)hevc_ctu_ctx + 1936), (uint32_t)(uintptr_t)rc_hpat[2], (uint32_t)(uintptr_t)scan_xy[2][2], (uint32_t)(uintptr_t)&rc_lsb[2][40] },
		  { (uint32_t)(uintptr_t)((const uint8_t *)hevc_ctu_ctx + 1936), (uint32_t)(uintptr_t)rc_hpat[2], (uint32_t)(uintptr_t)scan_xy[3][2], (uint32_t)(uintptr_t)&rc_lsb[2][64] } },
	},
};
/* per chroma and log2TrafoSize - 2 the TB's words (loaded, not computed: the TB's set-up is even-pipe bound): RC_PFX's
   (RC_PFX_HINT's entry offset (9 - cMax) 168, the address of its first context C[HEVC_CTX_LAST_X + ctxOffset] in
   hevc_ctu_ctx (luma: ctxOffset 3 (log2 - 2) + ((log2 - 1) >> 2), chroma 15), on1 (16 for ctxShift 0: luma
   (log2 + 1) >> 2, chroma log2 - 2)), the transform_skip_flag mask (8 for 4x4) | cb3's 48 bytes (luma) | the bits the
   prefixes can take << 8 (2 cMax decisions of at most 6 bits); the prefix contexts' byte offsets of
   the steps s = 0 .. 15 as halfwords (8 .. 15 in the next quadword): 16 ((s - (9 - cMax)) >> ctxShift) from step
   9 - cMax on; the context bases sig_base, gt1_base, gt2_base, csbf_base */
_Static_assert(HEVC_CTX_LAST_X == 42 && HEVC_CTX_SIG == 82 && HEVC_CTX_GT1 == 124 && HEVC_CTX_GT2 == 148 &&
               HEVC_CTX_CSBF == 78, "rc_tbb's context offsets");
static const uint32_t rc_tbb[2][4][16] __attribute__((aligned(16))) = {
	{
		{ 1008, (uint32_t)(uintptr_t)((const uint8_t *)hevc_ctu_ctx + 672), 16, 0x2438,
		  0x00000000, 0x00000000, 0x00000000, 0x00000010, 0x00200030, 0x00400050, 0x00600070, 0x00800090,
		  HEVC_CTX_SIG + 0, HEVC_CTX_GT1 + 0, HEVC_CTX_GT2 + 0, HEVC_CTX_CSBF + 0 },
		{ 672, (uint32_t)(uintptr_t)((const uint8_t *)hevc_ctu_ctx + 720), 0, 0x3c30,
		  0x00000000, 0x00000000, 0x00000000, 0x00100010, 0x00200020, 0x00300030, 0x00400040, 0x00500050,
		  HEVC_CTX_SIG + 0, HEVC_CTX_GT1 + 0, HEVC_CTX_GT2 + 0, HEVC_CTX_CSBF + 0 },
		{ 336, (uint32_t)(uintptr_t)((const uint8_t *)hevc_ctu_ctx + 768), 0, 0x5430,
		  0x00000000, 0x00000000, 0x00100010, 0x00200020, 0x00300030, 0x00400040, 0x00500050, 0x00600060,
		  HEVC_CTX_SIG + 0, HEVC_CTX_GT1 + 0, HEVC_CTX_GT2 + 0, HEVC_CTX_CSBF + 0 },
		{ 0, (uint32_t)(uintptr_t)((const uint8_t *)hevc_ctu_ctx + 832), 0, 0x6c30,
		  0x00000000, 0x00100010, 0x00200020, 0x00300030, 0x00400040, 0x00500050, 0x00600060, 0x00700070,
		  HEVC_CTX_SIG + 0, HEVC_CTX_GT1 + 0, HEVC_CTX_GT2 + 0, HEVC_CTX_CSBF + 0 },
	},
	{
		{ 1008, (uint32_t)(uintptr_t)((const uint8_t *)hevc_ctu_ctx + 912), 16, 0x2408,
		  0x00000000, 0x00000000, 0x00000000, 0x00000010, 0x00200030, 0x00400050, 0x00600070, 0x00800090,
		  HEVC_CTX_SIG + 27, HEVC_CTX_GT1 + 16, HEVC_CTX_GT2 + 4, HEVC_CTX_CSBF + 2 },
		{ 672, (uint32_t)(uintptr_t)((const uint8_t *)hevc_ctu_ctx + 912), 0, 0x3c00,
		  0x00000000, 0x00000000, 0x00000000, 0x00100010, 0x00200020, 0x00300030, 0x00400040, 0x00500050,
		  HEVC_CTX_SIG + 27, HEVC_CTX_GT1 + 16, HEVC_CTX_GT2 + 4, HEVC_CTX_CSBF + 2 },
		{ 336, (uint32_t)(uintptr_t)((const uint8_t *)hevc_ctu_ctx + 912), 0, 0x5400,
		  0x00000000, 0x00000000, 0x00000000, 0x00100010, 0x00100010, 0x00200020, 0x00200020, 0x00300030,
		  HEVC_CTX_SIG + 27, HEVC_CTX_GT1 + 16, HEVC_CTX_GT2 + 4, HEVC_CTX_CSBF + 2 },
		{ 0, (uint32_t)(uintptr_t)((const uint8_t *)hevc_ctu_ctx + 912), 0, 0x6c00,
		  0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00100010, 0x00100010, 0x00100010, 0x00100010,
		  HEVC_CTX_SIG + 27, HEVC_CTX_GT1 + 16, HEVC_CTX_GT2 + 4, HEVC_CTX_CSBF + 2 },
	},
};
#endif

/* (after build_scans and build_sig_ctx) */
static void rc_tables(void)
{
	for (int sc = 0; sc < 3; sc++) {
		for (int n = 0; n < 16; n++) {
			const int p = ((scan_xy[2][sc][n] >> 4) << 2) + (scan_xy[2][sc][n] & 15);

#ifndef __SPU__
			rc_ctxo4[sc][n] = (uint8_t)(16 * ctx_idx_map[p]);
			for (int c = 0; c < 4; c++)
				rc_pato[sc][c][n] = (uint8_t)(16 * sig_ctx_tab[c][p]);
#else
			rc_hoff4[sc][n < 8][n & 7] = (uint16_t)(16 * ctx_idx_map[p]);
			for (int c = 0; c < 4; c++)
				rc_hpat[sc][c][n < 8][n & 7] = (uint16_t)(16 * sig_ctx_tab[c][p]);
#endif
		}
		for (int k = 0; k < 2; k++)
			for (int j = 0; j < 8; j++) {
				const int n = scan_pos[2][sc][8 * k + 7 - j];
				const int src = n < 8 ? 2 * (7 - n) : 16 + 2 * (15 - n);

				rc_perm[sc][k][2 * j] = (uint8_t)src;
				rc_perm[sc][k][2 * j + 1] = (uint8_t)(src + 1);
			}
	}
	for (int b = 0; b < 256; b++) {
		int t = 0;

		for (int i = 0; i < 16; i++)
			rc_pack[b][i] = 0x80;
		for (int qq = 0; qq < 8; qq++)
			if (b >> qq & 1) {
				rc_pack[b][2 * t] = (uint8_t)(2 * (7 - qq));
				rc_pack[b][2 * t + 1] = (uint8_t)(2 * (7 - qq) + 1);
				t++;
			}
	}
#ifndef __SPU__
	for (int r = 0; r < 5; r++)
		for (int b = 0; b < 256; b++) {
			int ones = 0;

			while (ones < 8 && (b >> (7 - ones) & 1))
				ones++;
			if (ones >= 4) {
				rc_rem[r][b] = 0x8000;
			} else {
				const int n = ones + 1 + r, v = ones << r | ((b >> (8 - n)) & ((1 << r) - 1));
				int e = v | n << 8;

				for (int k = 1; k <= 3; k++)
					e |= ((k + v > 3 << r) && r < 4) << (11 + k);
				rc_rem[r][b] = (uint16_t)e;
			}
		}
#else
	for (int r = 0; r < 5; r++) {
		rc_rr[r] = (vec_uint4){ (uint32_t)(uintptr_t)&rc_rv[(16 << r) - 16], r < 4 ? 0xFFFF00FFu | (3u << r) << 8 : ~0u, 0, 0 };
		rc_rr[5 + r] = (vec_uint4){ (uint32_t)(r - 25), 0, 0, 0 };
	}
#endif
	for (int m = 0; m < 16; m++)
		for (int k = 0; k < 2; k++) {
			const int lane = m < 8 ? 7 - m : 15 - m;

			for (int i = 0; i < 16; i++)
				rc_ins[m][k][i] = (uint8_t)i;
			if ((m < 8) == (k == 0)) {
				rc_ins[m][k][2 * lane] = 0x12;
				rc_ins[m][k][2 * lane + 1] = 0x13;
			}
		}
}

/* byte 3 of a byte quadword (the preferred word's low byte) */
#define RC_B3(v) (spe_word0(spe_u32_of8(v)) & 0xFFu)
/* the bins' quadword: its bytes move one up, byte 15 gets byte 3 of the word (bit 0: the bin) */
#define RC_ACC ((spe_u8){ 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 0x13 })

#ifdef __SPU__
/* The SPU hang rule. spu-gcc's -msafe-hints (on by default: "insert hbrp instructions after hinted branch targets to
   avoid the SPU hang issue"; gcc/config/spu: the SPU might hang when it executes 48 inline instructions after a
   hinted branch jumps to its hinted target) keeps the code GCC sees safe, not what an asm does inside, nor the
   targets of a computed goto. GCC's rule at such a target: a branch within the first 32 instructions (at an even
   address when after the first 10), else two hbrps within 4 and 16 instructions. Every place where a hinted branch
   of the asm blocks below can land (a step or rank start, an internal label, the end after a hinted br) has a branch
   that is never taken - brz on a register that is never 0, to the next instruction - within its first 10
   instructions (an odd slot that was an lnop, or one freed by moving a successor load later), and so have rem_at's
   two targets in residual_coding (RC_SAFE_HINTS); the refill's trampoline (main.c) has one after its call. */
#define RC_SAFE_HINTS "brz\t$1,.+4"

/* sig_coeff_flag steps 15 .. 1 on the SPU, one asm (RC_SIG_ASM below): 20 cycles a bin, an even and an odd instruction
   a cycle. The range's chain is rotqby (the context's LPS lane, by ix) - sf (rs | 0x7FFFFF minus the lane: the lane
   keeps its state bits, below bit 23) - clgt (with v | 0x7FFFFF: holds exactly when ivlOffset < ivlCurrRange - LPS) -
   selb (the new range, state bits below bit 23) - clz - ai, rotm, andi (the next ix, (r >> (27 - sh)) & 12, from the
   range before its shift); beside it the exact range (rx: the lane or rs - lane without the bits below 23) shifted
   into rs, the offset (v - rmps for an LPS) shifted into v, the successor of the context, the next position's
   context (loaded before this one's is stored, the new value instead when it is the same context: ceqh of the two
   offsets), the bins as MPS masks (am) and the contexts' valMps (av, byte 3 of each context: bit 0 = valMps) in
   bytes moved up one a step (gbb of am ^ av: bit n - 1 for position n is MPS != valMps, the bin's complement). The
   offsets of positions n and n - 1 come from hh / hl (rc_hpat) by rotqbyi; each step makes those of the next. Step n
   in registers: A lane, then the MPS mask in every word; B ix, rs | 0x7FFFFF, rs - lane, the range, sh - 27, the
   next ix; C v | 0x7FFFFF, then the MPS mask (word 0); D eq, lps, rx, the successor; E rmps, v - rmps, the new
   offset before its shift; G the same-context mask; I, J the successors; K the next position's context; L sh (k
   takes it at the next step's start). */
#define RC_SIG_ASM \
	"81:\t.balignl\t8,0x40200000\n82:\n" \
	/* entry: the bi to position top's step (.Lrc_sig_s15 + (15 - top) * 160), hinted by RC_SIG_HINT; ix ($65), the \
	   offsets of positions top - 1, top ($76, $77) and the context of top ($78) come as the operands in those \
	   registers (made by residual_coding beside the window's top-up); the DC's context ($79), the zeros */ \
	"\til\t$73,0\n\tlqd\t$79,0(%[c0a])\n" \
	"\til\t$74,0\n\tlnop\n" \
	"\til\t$75,0\n.Lrc_sig_bi:\tbi\t%[t]\n" \
	/* (position 0 inferred: no bin) */ \
	"18:\til\t$74,1\n\tbr\t89f\n" \
	/* (top -1, no position before the last: the target 8 bytes before position 15's step) */ \
	"\til\t$74,0\n\tbr\t89f\n" \
	".Lrc_sig_s15:\n" \
	/* position 15 */ \
	"\tsf\t%[k],$73,%[k]\n\trotqby\t$64,$78,$65\n" \
	"\torc\t$65,%[rs],%[lm]\n\tlqx\t$72,%[cb],$76\n" \
	"\tceqh\t$67,$76,$77\n\tbrz\t%[lm],.+4\n" \
	"\torc\t$66,%[v],%[lm]\n\tlqx\t$71,%[n1b],$78\n" \
	"\tsf\t$65,$64,$65\n\tfsm\t$69,$67\n" \
	"\tand\t$67,$64,%[lm]\n\tshufb\t$75,$75,$78,%[ap]\n" \
	"\tclgt\t$66,$65,$66\n\tlqx\t$70,%[n0b],$78\n" \
	"\tand\t$68,$65,%[lm]\n\tlnop\n" \
	"\tselb\t$65,$64,$65,$66\n\tfsm\t$64,$66\n" \
	"\tselb\t$67,$67,$68,$66\n\tshufb\t$74,$74,$66,%[ap]\n" \
	"\tclz\t$73,$65\n\tlnop\n" \
	"\tsf\t$68,$68,%[v]\n\tlnop\n" \
	"\tai\t$65,$73,-27\n\tlnop\n" \
	"\tshl\t%[rs],$67,$73\n\tlnop\n" \
	"\trotm\t$65,$67,$65\n\tlnop\n" \
	"\tselb\t$67,$70,$71,$64\n\tlnop\n" \
	"\tselb\t$68,$68,%[v],$66\n\trotqbyi\t$76,%[hh],8\n" \
	"\tselb\t$78,$72,$67,$69\n\tstqx\t$67,%[cb],$77\n" \
	"\tandi\t$65,$65,12\n\trotqbyi\t$77,%[hh],10\n" \
	"\tnop\n\tshlqbi\t%[v],$68,$73\n" \
	/* position 14 */ \
	"\tsf\t%[k],$73,%[k]\n\trotqby\t$64,$78,$65\n" \
	"\torc\t$65,%[rs],%[lm]\n\tlqx\t$72,%[cb],$76\n" \
	"\tceqh\t$67,$76,$77\n\tbrz\t%[lm],.+4\n" \
	"\torc\t$66,%[v],%[lm]\n\tlqx\t$71,%[n1b],$78\n" \
	"\tsf\t$65,$64,$65\n\tfsm\t$69,$67\n" \
	"\tand\t$67,$64,%[lm]\n\tshufb\t$75,$75,$78,%[ap]\n" \
	"\tclgt\t$66,$65,$66\n\tlqx\t$70,%[n0b],$78\n" \
	"\tand\t$68,$65,%[lm]\n\tlnop\n" \
	"\tselb\t$65,$64,$65,$66\n\tfsm\t$64,$66\n" \
	"\tselb\t$67,$67,$68,$66\n\tshufb\t$74,$74,$66,%[ap]\n" \
	"\tclz\t$73,$65\n\tlnop\n" \
	"\tsf\t$68,$68,%[v]\n\tlnop\n" \
	"\tai\t$65,$73,-27\n\tlnop\n" \
	"\tshl\t%[rs],$67,$73\n\tlnop\n" \
	"\trotm\t$65,$67,$65\n\tlnop\n" \
	"\tselb\t$67,$70,$71,$64\n\tlnop\n" \
	"\tselb\t$68,$68,%[v],$66\n\trotqbyi\t$76,%[hh],6\n" \
	"\tselb\t$78,$72,$67,$69\n\tstqx\t$67,%[cb],$77\n" \
	"\tandi\t$65,$65,12\n\trotqbyi\t$77,%[hh],8\n" \
	"\tnop\n\tshlqbi\t%[v],$68,$73\n" \
	/* position 13 */ \
	"\tsf\t%[k],$73,%[k]\n\trotqby\t$64,$78,$65\n" \
	"\torc\t$65,%[rs],%[lm]\n\tlqx\t$72,%[cb],$76\n" \
	"\tceqh\t$67,$76,$77\n\tbrz\t%[lm],.+4\n" \
	"\torc\t$66,%[v],%[lm]\n\tlqx\t$71,%[n1b],$78\n" \
	"\tsf\t$65,$64,$65\n\tfsm\t$69,$67\n" \
	"\tand\t$67,$64,%[lm]\n\tshufb\t$75,$75,$78,%[ap]\n" \
	"\tclgt\t$66,$65,$66\n\tlqx\t$70,%[n0b],$78\n" \
	"\tand\t$68,$65,%[lm]\n\tlnop\n" \
	"\tselb\t$65,$64,$65,$66\n\tfsm\t$64,$66\n" \
	"\tselb\t$67,$67,$68,$66\n\tshufb\t$74,$74,$66,%[ap]\n" \
	"\tclz\t$73,$65\n\tlnop\n" \
	"\tsf\t$68,$68,%[v]\n\tlnop\n" \
	"\tai\t$65,$73,-27\n\tlnop\n" \
	"\tshl\t%[rs],$67,$73\n\tlnop\n" \
	"\trotm\t$65,$67,$65\n\tlnop\n" \
	"\tselb\t$67,$70,$71,$64\n\tlnop\n" \
	"\tselb\t$68,$68,%[v],$66\n\trotqbyi\t$76,%[hh],4\n" \
	"\tselb\t$78,$72,$67,$69\n\tstqx\t$67,%[cb],$77\n" \
	"\tandi\t$65,$65,12\n\trotqbyi\t$77,%[hh],6\n" \
	"\tnop\n\tshlqbi\t%[v],$68,$73\n" \
	/* position 12 */ \
	"\tsf\t%[k],$73,%[k]\n\trotqby\t$64,$78,$65\n" \
	"\torc\t$65,%[rs],%[lm]\n\tlqx\t$72,%[cb],$76\n" \
	"\tceqh\t$67,$76,$77\n\tbrz\t%[lm],.+4\n" \
	"\torc\t$66,%[v],%[lm]\n\tlqx\t$71,%[n1b],$78\n" \
	"\tsf\t$65,$64,$65\n\tfsm\t$69,$67\n" \
	"\tand\t$67,$64,%[lm]\n\tshufb\t$75,$75,$78,%[ap]\n" \
	"\tclgt\t$66,$65,$66\n\tlqx\t$70,%[n0b],$78\n" \
	"\tand\t$68,$65,%[lm]\n\tlnop\n" \
	"\tselb\t$65,$64,$65,$66\n\tfsm\t$64,$66\n" \
	"\tselb\t$67,$67,$68,$66\n\tshufb\t$74,$74,$66,%[ap]\n" \
	"\tclz\t$73,$65\n\tlnop\n" \
	"\tsf\t$68,$68,%[v]\n\tlnop\n" \
	"\tai\t$65,$73,-27\n\tlnop\n" \
	"\tshl\t%[rs],$67,$73\n\tlnop\n" \
	"\trotm\t$65,$67,$65\n\tlnop\n" \
	"\tselb\t$67,$70,$71,$64\n\tlnop\n" \
	"\tselb\t$68,$68,%[v],$66\n\trotqbyi\t$76,%[hh],2\n" \
	"\tselb\t$78,$72,$67,$69\n\tstqx\t$67,%[cb],$77\n" \
	"\tandi\t$65,$65,12\n\trotqbyi\t$77,%[hh],4\n" \
	"\tnop\n\tshlqbi\t%[v],$68,$73\n" \
	/* position 11 */ \
	"\tsf\t%[k],$73,%[k]\n\trotqby\t$64,$78,$65\n" \
	"\torc\t$65,%[rs],%[lm]\n\tlqx\t$72,%[cb],$76\n" \
	"\tceqh\t$67,$76,$77\n\tbrz\t%[lm],.+4\n" \
	"\torc\t$66,%[v],%[lm]\n\tlqx\t$71,%[n1b],$78\n" \
	"\tsf\t$65,$64,$65\n\tfsm\t$69,$67\n" \
	"\tand\t$67,$64,%[lm]\n\tshufb\t$75,$75,$78,%[ap]\n" \
	"\tclgt\t$66,$65,$66\n\tlqx\t$70,%[n0b],$78\n" \
	"\tand\t$68,$65,%[lm]\n\tlnop\n" \
	"\tselb\t$65,$64,$65,$66\n\tfsm\t$64,$66\n" \
	"\tselb\t$67,$67,$68,$66\n\tshufb\t$74,$74,$66,%[ap]\n" \
	"\tclz\t$73,$65\n\tlnop\n" \
	"\tsf\t$68,$68,%[v]\n\tlnop\n" \
	"\tai\t$65,$73,-27\n\tlnop\n" \
	"\tshl\t%[rs],$67,$73\n\tlnop\n" \
	"\trotm\t$65,$67,$65\n\tlnop\n" \
	"\tselb\t$67,$70,$71,$64\n\tlnop\n" \
	"\tselb\t$68,$68,%[v],$66\n\trotqbyi\t$76,%[hh],0\n" \
	"\tselb\t$78,$72,$67,$69\n\tstqx\t$67,%[cb],$77\n" \
	"\tandi\t$65,$65,12\n\trotqbyi\t$77,%[hh],2\n" \
	"\tnop\n\tshlqbi\t%[v],$68,$73\n" \
	/* position 10 */ \
	"\tsf\t%[k],$73,%[k]\n\trotqby\t$64,$78,$65\n" \
	"\torc\t$65,%[rs],%[lm]\n\tlqx\t$72,%[cb],$76\n" \
	"\tceqh\t$67,$76,$77\n\tbrz\t%[lm],.+4\n" \
	"\torc\t$66,%[v],%[lm]\n\tlqx\t$71,%[n1b],$78\n" \
	"\tsf\t$65,$64,$65\n\tfsm\t$69,$67\n" \
	"\tand\t$67,$64,%[lm]\n\tshufb\t$75,$75,$78,%[ap]\n" \
	"\tclgt\t$66,$65,$66\n\tlqx\t$70,%[n0b],$78\n" \
	"\tand\t$68,$65,%[lm]\n\tlnop\n" \
	"\tselb\t$65,$64,$65,$66\n\tfsm\t$64,$66\n" \
	"\tselb\t$67,$67,$68,$66\n\tshufb\t$74,$74,$66,%[ap]\n" \
	"\tclz\t$73,$65\n\tlnop\n" \
	"\tsf\t$68,$68,%[v]\n\tlnop\n" \
	"\tai\t$65,$73,-27\n\tlnop\n" \
	"\tshl\t%[rs],$67,$73\n\tlnop\n" \
	"\trotm\t$65,$67,$65\n\tlnop\n" \
	"\tselb\t$67,$70,$71,$64\n\tlnop\n" \
	"\tselb\t$68,$68,%[v],$66\n\trotqbyi\t$76,%[hh],14\n" \
	"\tselb\t$78,$72,$67,$69\n\tstqx\t$67,%[cb],$77\n" \
	"\tandi\t$65,$65,12\n\trotqbyi\t$77,%[hh],0\n" \
	"\tnop\n\tshlqbi\t%[v],$68,$73\n" \
	/* position 9 */ \
	"\tsf\t%[k],$73,%[k]\n\trotqby\t$64,$78,$65\n" \
	"\torc\t$65,%[rs],%[lm]\n\tlqx\t$72,%[cb],$76\n" \
	"\tceqh\t$67,$76,$77\n\tbrz\t%[lm],.+4\n" \
	"\torc\t$66,%[v],%[lm]\n\tlqx\t$71,%[n1b],$78\n" \
	"\tsf\t$65,$64,$65\n\tfsm\t$69,$67\n" \
	"\tand\t$67,$64,%[lm]\n\tshufb\t$75,$75,$78,%[ap]\n" \
	"\tclgt\t$66,$65,$66\n\tlqx\t$70,%[n0b],$78\n" \
	"\tand\t$68,$65,%[lm]\n\tlnop\n" \
	"\tselb\t$65,$64,$65,$66\n\tfsm\t$64,$66\n" \
	"\tselb\t$67,$67,$68,$66\n\tshufb\t$74,$74,$66,%[ap]\n" \
	"\tclz\t$73,$65\n\tlnop\n" \
	"\tsf\t$68,$68,%[v]\n\tlnop\n" \
	"\tai\t$65,$73,-27\n\tlnop\n" \
	"\tshl\t%[rs],$67,$73\n\tlnop\n" \
	"\trotm\t$65,$67,$65\n\tlnop\n" \
	"\tselb\t$67,$70,$71,$64\n\tlnop\n" \
	"\tselb\t$68,$68,%[v],$66\n\trotqbyi\t$76,%[hl],12\n" \
	"\tselb\t$78,$72,$67,$69\n\tstqx\t$67,%[cb],$77\n" \
	"\tandi\t$65,$65,12\n\trotqbyi\t$77,%[hh],14\n" \
	"\tnop\n\tshlqbi\t%[v],$68,$73\n" \
	/* position 8 */ \
	"\tsf\t%[k],$73,%[k]\n\trotqby\t$64,$78,$65\n" \
	"\torc\t$65,%[rs],%[lm]\n\tlqx\t$72,%[cb],$76\n" \
	"\tceqh\t$67,$76,$77\n\tbrz\t%[lm],.+4\n" \
	"\torc\t$66,%[v],%[lm]\n\tlqx\t$71,%[n1b],$78\n" \
	"\tsf\t$65,$64,$65\n\tfsm\t$69,$67\n" \
	"\tand\t$67,$64,%[lm]\n\tshufb\t$75,$75,$78,%[ap]\n" \
	"\tclgt\t$66,$65,$66\n\tlqx\t$70,%[n0b],$78\n" \
	"\tand\t$68,$65,%[lm]\n\tlnop\n" \
	"\tselb\t$65,$64,$65,$66\n\tfsm\t$64,$66\n" \
	"\tselb\t$67,$67,$68,$66\n\tshufb\t$74,$74,$66,%[ap]\n" \
	"\tclz\t$73,$65\n\tlnop\n" \
	"\tsf\t$68,$68,%[v]\n\tlnop\n" \
	"\tai\t$65,$73,-27\n\tlnop\n" \
	"\tshl\t%[rs],$67,$73\n\tlnop\n" \
	"\trotm\t$65,$67,$65\n\tlnop\n" \
	"\tselb\t$67,$70,$71,$64\n\tlnop\n" \
	"\tselb\t$68,$68,%[v],$66\n\trotqbyi\t$76,%[hl],10\n" \
	"\tselb\t$78,$72,$67,$69\n\tstqx\t$67,%[cb],$77\n" \
	"\tandi\t$65,$65,12\n\trotqbyi\t$77,%[hl],12\n" \
	"\tnop\n\tshlqbi\t%[v],$68,$73\n" \
	/* position 7 */ \
	"\tsf\t%[k],$73,%[k]\n\trotqby\t$64,$78,$65\n" \
	"\torc\t$65,%[rs],%[lm]\n\tlqx\t$72,%[cb],$76\n" \
	"\tceqh\t$67,$76,$77\n\tbrz\t%[lm],.+4\n" \
	"\torc\t$66,%[v],%[lm]\n\tlqx\t$71,%[n1b],$78\n" \
	"\tsf\t$65,$64,$65\n\tfsm\t$69,$67\n" \
	"\tand\t$67,$64,%[lm]\n\tshufb\t$75,$75,$78,%[ap]\n" \
	"\tclgt\t$66,$65,$66\n\tlqx\t$70,%[n0b],$78\n" \
	"\tand\t$68,$65,%[lm]\n\tlnop\n" \
	"\tselb\t$65,$64,$65,$66\n\tfsm\t$64,$66\n" \
	"\tselb\t$67,$67,$68,$66\n\tshufb\t$74,$74,$66,%[ap]\n" \
	"\tclz\t$73,$65\n\tlnop\n" \
	"\tsf\t$68,$68,%[v]\n\tlnop\n" \
	"\tai\t$65,$73,-27\n\tlnop\n" \
	"\tshl\t%[rs],$67,$73\n\tlnop\n" \
	"\trotm\t$65,$67,$65\n\tlnop\n" \
	"\tselb\t$67,$70,$71,$64\n\tlnop\n" \
	"\tselb\t$68,$68,%[v],$66\n\trotqbyi\t$76,%[hl],8\n" \
	"\tselb\t$78,$72,$67,$69\n\tstqx\t$67,%[cb],$77\n" \
	"\tandi\t$65,$65,12\n\trotqbyi\t$77,%[hl],10\n" \
	"\tnop\n\tshlqbi\t%[v],$68,$73\n" \
	/* position 6 */ \
	"\tsf\t%[k],$73,%[k]\n\trotqby\t$64,$78,$65\n" \
	"\torc\t$65,%[rs],%[lm]\n\tlqx\t$72,%[cb],$76\n" \
	"\tceqh\t$67,$76,$77\n\tbrz\t%[lm],.+4\n" \
	"\torc\t$66,%[v],%[lm]\n\tlqx\t$71,%[n1b],$78\n" \
	"\tsf\t$65,$64,$65\n\tfsm\t$69,$67\n" \
	"\tand\t$67,$64,%[lm]\n\tshufb\t$75,$75,$78,%[ap]\n" \
	"\tclgt\t$66,$65,$66\n\tlqx\t$70,%[n0b],$78\n" \
	"\tand\t$68,$65,%[lm]\n\tlnop\n" \
	"\tselb\t$65,$64,$65,$66\n\tfsm\t$64,$66\n" \
	"\tselb\t$67,$67,$68,$66\n\tshufb\t$74,$74,$66,%[ap]\n" \
	"\tclz\t$73,$65\n\tlnop\n" \
	"\tsf\t$68,$68,%[v]\n\tlnop\n" \
	"\tai\t$65,$73,-27\n\tlnop\n" \
	"\tshl\t%[rs],$67,$73\n\tlnop\n" \
	"\trotm\t$65,$67,$65\n\tlnop\n" \
	"\tselb\t$67,$70,$71,$64\n\tlnop\n" \
	"\tselb\t$68,$68,%[v],$66\n\trotqbyi\t$76,%[hl],6\n" \
	"\tselb\t$78,$72,$67,$69\n\tstqx\t$67,%[cb],$77\n" \
	"\tandi\t$65,$65,12\n\trotqbyi\t$77,%[hl],8\n" \
	"\tnop\n\tshlqbi\t%[v],$68,$73\n" \
	/* position 5 */ \
	"\tsf\t%[k],$73,%[k]\n\trotqby\t$64,$78,$65\n" \
	"\torc\t$65,%[rs],%[lm]\n\tlqx\t$72,%[cb],$76\n" \
	"\tceqh\t$67,$76,$77\n\tbrz\t%[lm],.+4\n" \
	"\torc\t$66,%[v],%[lm]\n\tlqx\t$71,%[n1b],$78\n" \
	"\tsf\t$65,$64,$65\n\tfsm\t$69,$67\n" \
	"\tand\t$67,$64,%[lm]\n\tshufb\t$75,$75,$78,%[ap]\n" \
	"\tclgt\t$66,$65,$66\n\tlqx\t$70,%[n0b],$78\n" \
	"\tand\t$68,$65,%[lm]\n\tlnop\n" \
	"\tselb\t$65,$64,$65,$66\n\tfsm\t$64,$66\n" \
	"\tselb\t$67,$67,$68,$66\n\tshufb\t$74,$74,$66,%[ap]\n" \
	"\tclz\t$73,$65\n\tlnop\n" \
	"\tsf\t$68,$68,%[v]\n\tlnop\n" \
	"\tai\t$65,$73,-27\n\tlnop\n" \
	"\tshl\t%[rs],$67,$73\n\tlnop\n" \
	"\trotm\t$65,$67,$65\n\tlnop\n" \
	"\tselb\t$67,$70,$71,$64\n\tlnop\n" \
	"\tselb\t$68,$68,%[v],$66\n\trotqbyi\t$76,%[hl],4\n" \
	"\tselb\t$78,$72,$67,$69\n\tstqx\t$67,%[cb],$77\n" \
	"\tandi\t$65,$65,12\n\trotqbyi\t$77,%[hl],6\n" \
	"\tnop\n\tshlqbi\t%[v],$68,$73\n" \
	/* position 4 */ \
	"\tsf\t%[k],$73,%[k]\n\trotqby\t$64,$78,$65\n" \
	"\torc\t$65,%[rs],%[lm]\n\tlqx\t$72,%[cb],$76\n" \
	"\tceqh\t$67,$76,$77\n\tbrz\t%[lm],.+4\n" \
	"\torc\t$66,%[v],%[lm]\n\tlqx\t$71,%[n1b],$78\n" \
	"\tsf\t$65,$64,$65\n\tfsm\t$69,$67\n" \
	"\tand\t$67,$64,%[lm]\n\tshufb\t$75,$75,$78,%[ap]\n" \
	"\tclgt\t$66,$65,$66\n\tlqx\t$70,%[n0b],$78\n" \
	"\tand\t$68,$65,%[lm]\n\tlnop\n" \
	"\tselb\t$65,$64,$65,$66\n\tfsm\t$64,$66\n" \
	"\tselb\t$67,$67,$68,$66\n\tshufb\t$74,$74,$66,%[ap]\n" \
	"\tclz\t$73,$65\n\tlnop\n" \
	"\tsf\t$68,$68,%[v]\n\tlnop\n" \
	"\tai\t$65,$73,-27\n\tlnop\n" \
	"\tshl\t%[rs],$67,$73\n\tlnop\n" \
	"\trotm\t$65,$67,$65\n\tlnop\n" \
	"\tselb\t$67,$70,$71,$64\n\tlnop\n" \
	"\tselb\t$68,$68,%[v],$66\n\trotqbyi\t$76,%[hl],2\n" \
	"\tselb\t$78,$72,$67,$69\n\tstqx\t$67,%[cb],$77\n" \
	"\tandi\t$65,$65,12\n\trotqbyi\t$77,%[hl],4\n" \
	"\tnop\n\tshlqbi\t%[v],$68,$73\n" \
	/* position 3 */ \
	"\tsf\t%[k],$73,%[k]\n\trotqby\t$64,$78,$65\n" \
	"\torc\t$65,%[rs],%[lm]\n\tlqx\t$72,%[cb],$76\n" \
	"\tceqh\t$67,$76,$77\n\tbrz\t%[lm],.+4\n" \
	"\torc\t$66,%[v],%[lm]\n\tlqx\t$71,%[n1b],$78\n" \
	"\tsf\t$65,$64,$65\n\tfsm\t$69,$67\n" \
	"\tand\t$67,$64,%[lm]\n\tshufb\t$75,$75,$78,%[ap]\n" \
	"\tclgt\t$66,$65,$66\n\tlqx\t$70,%[n0b],$78\n" \
	"\tand\t$68,$65,%[lm]\n\tlnop\n" \
	"\tselb\t$65,$64,$65,$66\n\tfsm\t$64,$66\n" \
	"\tselb\t$67,$67,$68,$66\n\tshufb\t$74,$74,$66,%[ap]\n" \
	"\tclz\t$73,$65\n\tlnop\n" \
	"\tsf\t$68,$68,%[v]\n\tlnop\n" \
	"\tai\t$65,$73,-27\n\tlnop\n" \
	"\tshl\t%[rs],$67,$73\n\tlnop\n" \
	"\trotm\t$65,$67,$65\n\tlnop\n" \
	"\tselb\t$67,$70,$71,$64\n\tlnop\n" \
	"\tselb\t$68,$68,%[v],$66\n\trotqbyi\t$76,%[hl],0\n" \
	"\tselb\t$78,$72,$67,$69\n\tstqx\t$67,%[cb],$77\n" \
	"\tandi\t$65,$65,12\n\trotqbyi\t$77,%[hl],2\n" \
	"\tnop\n\tshlqbi\t%[v],$68,$73\n" \
	/* position 2 */ \
	"\tsf\t%[k],$73,%[k]\n\trotqby\t$64,$78,$65\n" \
	"\torc\t$65,%[rs],%[lm]\n\tlqx\t$72,%[cb],$76\n" \
	"\tceqh\t$67,$76,$77\n\tbrz\t%[lm],.+4\n" \
	"\torc\t$66,%[v],%[lm]\n\tlqx\t$71,%[n1b],$78\n" \
	"\tsf\t$65,$64,$65\n\tfsm\t$69,$67\n" \
	"\tand\t$67,$64,%[lm]\n\tshufb\t$75,$75,$78,%[ap]\n" \
	"\tclgt\t$66,$65,$66\n\tlqx\t$70,%[n0b],$78\n" \
	"\tand\t$68,$65,%[lm]\n\tlnop\n" \
	"\tselb\t$65,$64,$65,$66\n\tfsm\t$64,$66\n" \
	"\tselb\t$67,$67,$68,$66\n\tshufb\t$74,$74,$66,%[ap]\n" \
	"\tclz\t$73,$65\n\tlnop\n" \
	"\tsf\t$68,$68,%[v]\n\tlnop\n" \
	"\tai\t$65,$73,-27\n\tlnop\n" \
	"\tshl\t%[rs],$67,$73\n\tlnop\n" \
	"\trotm\t$65,$67,$65\n\tlnop\n" \
	"\tselb\t$67,$70,$71,$64\n\tlnop\n" \
	"\tselb\t$68,$68,%[v],$66\n\trotqbyi\t$76,%[hl],14\n" \
	"\tselb\t$78,$72,$67,$69\n\tstqx\t$67,%[cb],$77\n" \
	"\tandi\t$65,$65,12\n\trotqbyi\t$77,%[hl],0\n" \
	"\tnop\n\tshlqbi\t%[v],$68,$73\n" \
	/* position 1 */ \
	"\tsf\t%[k],$73,%[k]\n\trotqby\t$64,$78,$65\n" \
	"\torc\t$65,%[rs],%[lm]\n\tlqx\t$72,%[cb],$76\n" \
	"\tceqh\t$67,$76,$77\n\tbrz\t%[lm],.+4\n" \
	"\torc\t$66,%[v],%[lm]\n\tlqx\t$71,%[n1b],$78\n" \
	"\tsf\t$65,$64,$65\n\tfsm\t$69,$67\n" \
	"\tand\t$67,$64,%[lm]\n\tshufb\t$75,$75,$78,%[ap]\n" \
	"\tclgt\t$66,$65,$66\n\tlqx\t$70,%[n0b],$78\n" \
	"\tand\t$68,$65,%[lm]\n\tlnop\n" \
	"\tselb\t$65,$64,$65,$66\n\tfsm\t$64,$66\n" \
	"\tselb\t$67,$67,$68,$66\n\tshufb\t$74,$74,$66,%[ap]\n" \
	"\tclz\t$73,$65\n\tlnop\n" \
	"\tsf\t$68,$68,%[v]\n\tlnop\n" \
	"\tai\t$65,$73,-27\n\tlnop\n" \
	"\tshl\t%[rs],$67,$73\n\tlnop\n" \
	"\trotm\t$65,$67,$65\n\tlnop\n" \
	"\tselb\t$67,$70,$71,$64\n\tlnop\n" \
	"\tselb\t$68,$68,%[v],$66\n\trotqbyi\t$76,%[hl],14\n" \
	"\tselb\t$78,$72,$67,$69\n\tstqx\t$67,%[cb],$77\n" \
	"\tandi\t$65,$65,12\n\trotqbyi\t$77,%[hl],14\n" \
	"\tnop\n\tshlqbi\t%[v],$68,$73\n" \
	/* position 0: its context (sigCtx 0 when dc0, stored at c0x), the bins of top .. 1 (then in $74: bit n for \
	   position n), the inferred case (has_csbf, none of them 1: to 18 before any of this decision's results is \
	   kept), its bin or-ed in */ \
	"\tselb\t$78,$78,$79,%[dcm]\n\tbrz\t%[lm],.+4\n" \
	"\txor\t$74,$74,$75\n\thbrr\t17f,89f\n" \
	"\torc\t$66,%[rs],%[lm]\n\trotqby\t$64,$78,$65\n" \
	"\torc\t$67,%[v],%[lm]\n\tgbb\t$74,$74\n" \
	"\tsf\t%[k],$73,%[k]\n\tlqx\t$70,%[n0b],$78\n" \
	"\tnop\n\tlqx\t$71,%[n1b],$78\n" \
	"\tsf\t$66,$64,$66\n\tlnop\n" \
	"\txor\t$74,$74,%[tm]\n\tlnop\n" \
	"\tclgt\t$67,$66,$67\n\tlnop\n" \
	"\ta\t$74,$74,$74\n\tlnop\n" \
	"\tselb\t$80,$64,$66,$67\n\tfsm\t$72,$67\n" \
	"\tceqi\t$79,$74,0\n\tlnop\n" \
	"\tclz\t$73,$80\n\tlnop\n" \
	"\tand\t$79,$79,%[inf]\n\tlnop\n" \
	"\tand\t$69,$66,%[lm]\n\tlnop\n" \
	"\tand\t$68,$64,%[lm]\n\tbrnz\t$79,18b\n" \
	"\tsf\t$81,$69,%[v]\n\tlnop\n" \
	"\tselb\t$68,$68,$69,$67\n\tlnop\n" \
	"\teqv\t$64,$78,$67\n\tlnop\n" \
	"\tselb\t$70,$70,$71,$72\n\tlnop\n" \
	"\tshl\t%[rs],$68,$73\n\tlnop\n" \
	"\tselb\t$81,$81,%[v],$67\n\tstqd\t$70,0(%[c0x])\n" \
	"\tandi\t$64,$64,1\n\tlnop\n" \
	"\tsf\t%[k],$73,%[k]\n\tshlqbi\t%[v],$81,$73\n" \
	"\tor\t$74,$74,$64\n17:\tbr\t89f\n" \
	"\t.space\t82b-81b\n" \
	"89:\n\tbrz\t%[lm],.+4\n"
/* RC_SIG_ASM's entry address (position top's step: off = (15 - top) 160) and the hint of its entry bi, before the
   window's top-up (no branch between them is taken or hinted; three lines, no newline after the last: GCC counts an
   asm's lines for its size) */
#define RC_SIG_HINT \
	"\tila\t%[at],.Lrc_sig_s15\n\ta\t%[at],%[at],%[off]\n\thbr\t.Lrc_sig_bi,%[at]"

/* coded_sub_block_flag on the SPU, one asm (RC_CSBF_ASM): the decision of RC_SIG_ASM's steps on the context cx (at ca),
   ix from the caller; the bin (0 / 1) to bin, the context's new value stored. Aligned as the other blocks (the hinted
   branch over the padding, a branch after its end for the SPU hang rule). Registers: $64 lane, then the MPS mask;
   $65 rs | 0x7FFFFF, rs - lane, the range; $66 v | 0x7FFFFF, then the MPS mask (word 0); $67 lps, rx, the successor;
   $68 rmps, v - rmps, the new offset; $70, $71 successors; $73 sh. */
#define RC_CSBF_ASM \
	"81:\t.balignl\t8,0x40200000\n82:\n" \
	"\torc\t$65,%[rs],%[lm]\n\trotqby\t$64,%[cx],%[ix]\n" \
	"\torc\t$66,%[v],%[lm]\n\tlqx\t$70,%[n0b],%[cx]\n" \
	"\tnop\n\tlqx\t$71,%[n1b],%[cx]\n" \
	"\tnop\n\thbrr\t83f,84f\n" \
	"\tsf\t$65,$64,$65\n\tlnop\n" \
	"\tand\t$67,$64,%[lm]\n\tlnop\n" \
	"\tclgt\t$66,$65,$66\n\tlnop\n" \
	"\tand\t$68,$65,%[lm]\n\tlnop\n" \
	"\tselb\t$65,$64,$65,$66\n\tfsm\t$64,$66\n" \
	"\tselb\t$67,$67,$68,$66\n\tlnop\n" \
	"\tclz\t$73,$65\n\tlnop\n" \
	"\tsf\t$68,$68,%[v]\n\tlnop\n" \
	"\teqv\t%[bin],%[cx],$66\n\tlnop\n" \
	"\tshl\t%[rs],$67,$73\n\tlnop\n" \
	"\tselb\t$67,$70,$71,$64\n\tlnop\n" \
	"\tselb\t$68,$68,%[v],$66\n\tlnop\n" \
	"\tsf\t%[k],$73,%[k]\n\tstqd\t$67,0(%[ca])\n" \
	"\tandi\t%[bin],%[bin],1\n\tshlqbi\t%[v],$68,$73\n" \
	"\tnop\n83:\tbr\t84f\n" \
	"\t.space\t82b-81b\n" \
	"84:\n\tbrz\t%[lm],.+4"


/* coeff_abs_level_greater1_flag ranks 0 .. n1 - 1 on the SPU, one asm (RC_G1_ASM): the decision as RC_SIG_ASM's (the
   exact range rx = r & lm), 22 cycles a rank. Rank 0 takes context 1, rank 1 context 2 or (after a 1) context 0 fresh,
   ranks from 2 the generic step: context 3 (fresh at rank 2, then chained) up to the first 1, context 0 fresh at the
   rank after it, chained later. Per rank: the bin as a mask in every word (bm = fsm(eqv(context, MPS mask)): bit 0 of
   the context's word 0 .. 3 is valMps), any (a 1 before this rank: or-ed at the next rank's start), the context's
   offset from the set (gi = 48 & ~any; ranks 0, 1: 16, 32 & ~any), the next context (f1 = bm & ~any: context 0
   fresh, else the new value), the bins into acc's bytes as RC_SIG_ASM's (gbb: rank t in bit n1 - 1 - t). After rank
   0 a bi to the end (n1 = 1) or on, after rank 1 into the generic ranks (8 - n1 of their 176 bytes from rank 2; the
   end for n1 = 2), each hinted a rank ahead. Registers: A lane, then the MPS mask; X0 ix .. ix (as B there); C vo,
   MPS; D rx; F rmps, v - rmps, the new offset; I, J successors (I then f1); N the new value; L sh. */
#define RC_G1_ASM \
	"81:\t.balignl\t8,0x40200000\n82:\n" \
	/* entry: contexts 0 .. 3 of the set, ix, the branch targets (after rank 0: the end when n1 = 1; after rank 1: the end when n1 = 2, else generic rank 2 + (8 - n1) steps of 176 bytes) */ \
	"\trotmi\t$65,%[rs],-27\n\tlqd\t$78,16(%[gq])\n" \
	"\tila\t$83,88f\n\tlqd\t$72,0(%[gq])\n" \
	"\tila\t$81,4f\n\tlqd\t$69,32(%[gq])\n" \
	"\tila\t$82,3f\n\tlqd\t$79,48(%[gq])\n" \
	"\tandi\t$65,$65,12\n\tlqd\t$74,0(%[g2q])\n" \
	"\tselb\t$81,$81,$83,%[e1]\n\tlnop\n" \
	/* rank 0: context 1 */ \
	"\til\t$76,0\n\trotqby\t$64,$78,$65\n" \
	"\tsfi\t$77,%[n1],8\n\tlqx\t$70,%[n0b],$78\n" \
	"\torc\t$66,%[v],%[lm]\n\tlqx\t$71,%[n1b],$78\n" \
	"\torc\t$65,%[rs],%[lm]\n\thbr\t15f,$81\n" \
	"\tmpyi\t$77,$77,176\n\tshufb\t$84,$84,$76,%[ap]\n" \
	"\tsf\t$65,$64,$65\n\tlnop\n" \
	"\til\t$85,0\n\tlnop\n" \
	"\tclgt\t$66,$65,$66\n\tlnop\n" \
	"\tand\t$68,$65,%[lm]\n\tlnop\n" \
	"\tselb\t$65,$64,$65,$66\n\tfsm\t$64,$66\n" \
	"\teqv\t$75,$78,$66\n\tlnop\n" \
	"\tclz\t$73,$65\n\tlnop\n" \
	"\tand\t$67,$65,%[lm]\n\tfsm\t$75,$75\n" \
	"\tai\t$65,$73,-27\n\tlnop\n" \
	"\tsf\t$68,$68,%[v]\n\tlnop\n" \
	"\trotm\t$65,$67,$65\n\tlnop\n" \
	"\tselb\t$80,$70,$71,$64\n\tshufb\t$85,$85,$75,%[ap]\n" \
	"\ta\t$82,$82,$77\n\tlnop\n" \
	"\tselb\t$68,$68,%[v],$66\n\tstqd\t$80,16(%[gq])\n" \
	"\tandi\t$65,$65,12\n\tlnop\n" \
	"\tselb\t$78,$69,$72,$75\n\tshlqbi\t%[v],$68,$73\n" \
	"\tshl\t%[rs],$67,$73\n15:\tbi\t$81\n" \
	"4:\n" \
	/* rank 1: context 2, or 0 after a 1 */ \
	"\tor\t$76,$76,$75\n\trotqby\t$64,$78,$65\n" \
	"\tsf\t%[k],$73,%[k]\n\tlqx\t$70,%[n0b],$78\n" \
	"\torc\t$66,%[v],%[lm]\n\tbrz\t%[lm],.+4\n" \
	"\torc\t$65,%[rs],%[lm]\n\thbr\t16f,$82\n" \
	"\tnor\t$77,$76,$76\n\tlqx\t$71,%[n1b],$78\n" \
	"\tsf\t$65,$64,$65\n\tshufb\t$84,$84,$76,%[ap]\n" \
	"\tandi\t$77,$77,32\n\tlnop\n" \
	"\tclgt\t$66,$65,$66\n\tlnop\n" \
	"\tand\t$68,$65,%[lm]\n\tlnop\n" \
	"\tselb\t$65,$64,$65,$66\n\tfsm\t$64,$66\n" \
	"\teqv\t$75,$78,$66\n\tlnop\n" \
	"\tclz\t$73,$65\n\tlnop\n" \
	"\tand\t$67,$65,%[lm]\n\tfsm\t$75,$75\n" \
	"\tai\t$65,$73,-27\n\tlnop\n" \
	"\tsf\t$68,$68,%[v]\n\tlnop\n" \
	"\trotm\t$65,$67,$65\n\tlnop\n" \
	"\tselb\t$80,$70,$71,$64\n\tshufb\t$85,$85,$75,%[ap]\n" \
	"\tselb\t$70,$79,$72,$75\n\tlnop\n" \
	"\tselb\t$68,$68,%[v],$66\n\tstqx\t$80,%[gq],$77\n" \
	"\tandi\t$65,$65,12\n\tlnop\n" \
	"\tselb\t$78,$70,$80,$76\n\tshlqbi\t%[v],$68,$73\n" \
	"\tshl\t%[rs],$67,$73\n16:\tbi\t$82\n" \
	"3:\n" \
	/* rank 2 (or later when n1 < 8): context 3 up to the first 1, then 0 */ \
	"\tor\t$76,$76,$75\n\trotqby\t$64,$78,$65\n" \
	"\tsf\t%[k],$73,%[k]\n\tlqx\t$70,%[n0b],$78\n" \
	"\torc\t$66,%[v],%[lm]\n\tlqx\t$71,%[n1b],$78\n" \
	"\torc\t$65,%[rs],%[lm]\n\tbrz\t%[lm],.+4\n" \
	"\tnor\t$77,$76,$76\n\tshufb\t$84,$84,$76,%[ap]\n" \
	"\tsf\t$65,$64,$65\n\tlnop\n" \
	"\tandi\t$77,$77,48\n\tlnop\n" \
	"\tclgt\t$66,$65,$66\n\tlnop\n" \
	"\tand\t$68,$65,%[lm]\n\tlnop\n" \
	"\tselb\t$65,$64,$65,$66\n\tfsm\t$64,$66\n" \
	"\teqv\t$75,$78,$66\n\tlnop\n" \
	"\tclz\t$73,$65\n\tlnop\n" \
	"\tand\t$67,$65,%[lm]\n\tfsm\t$75,$75\n" \
	"\tai\t$65,$73,-27\n\tlnop\n" \
	"\tsf\t$68,$68,%[v]\n\tlnop\n" \
	"\trotm\t$65,$67,$65\n\tlnop\n" \
	"\tselb\t$80,$70,$71,$64\n\tshufb\t$85,$85,$75,%[ap]\n" \
	"\tandc\t$70,$75,$76\n\tlnop\n" \
	"\tselb\t$68,$68,%[v],$66\n\tstqx\t$80,%[gq],$77\n" \
	"\tandi\t$65,$65,12\n\tlnop\n" \
	"\tselb\t$78,$80,$72,$70\n\tshlqbi\t%[v],$68,$73\n" \
	"\tshl\t%[rs],$67,$73\n\tlnop\n" \
	/* rank 3 (or later when n1 < 8): context 3 up to the first 1, then 0 */ \
	"\tor\t$76,$76,$75\n\trotqby\t$64,$78,$65\n" \
	"\tsf\t%[k],$73,%[k]\n\tlqx\t$70,%[n0b],$78\n" \
	"\torc\t$66,%[v],%[lm]\n\tlqx\t$71,%[n1b],$78\n" \
	"\torc\t$65,%[rs],%[lm]\n\tbrz\t%[lm],.+4\n" \
	"\tnor\t$77,$76,$76\n\tshufb\t$84,$84,$76,%[ap]\n" \
	"\tsf\t$65,$64,$65\n\tlnop\n" \
	"\tandi\t$77,$77,48\n\tlnop\n" \
	"\tclgt\t$66,$65,$66\n\tlnop\n" \
	"\tand\t$68,$65,%[lm]\n\tlnop\n" \
	"\tselb\t$65,$64,$65,$66\n\tfsm\t$64,$66\n" \
	"\teqv\t$75,$78,$66\n\tlnop\n" \
	"\tclz\t$73,$65\n\tlnop\n" \
	"\tand\t$67,$65,%[lm]\n\tfsm\t$75,$75\n" \
	"\tai\t$65,$73,-27\n\tlnop\n" \
	"\tsf\t$68,$68,%[v]\n\tlnop\n" \
	"\trotm\t$65,$67,$65\n\tlnop\n" \
	"\tselb\t$80,$70,$71,$64\n\tshufb\t$85,$85,$75,%[ap]\n" \
	"\tandc\t$70,$75,$76\n\tlnop\n" \
	"\tselb\t$68,$68,%[v],$66\n\tstqx\t$80,%[gq],$77\n" \
	"\tandi\t$65,$65,12\n\tlnop\n" \
	"\tselb\t$78,$80,$72,$70\n\tshlqbi\t%[v],$68,$73\n" \
	"\tshl\t%[rs],$67,$73\n\tlnop\n" \
	/* rank 4 (or later when n1 < 8): context 3 up to the first 1, then 0 */ \
	"\tor\t$76,$76,$75\n\trotqby\t$64,$78,$65\n" \
	"\tsf\t%[k],$73,%[k]\n\tlqx\t$70,%[n0b],$78\n" \
	"\torc\t$66,%[v],%[lm]\n\tlqx\t$71,%[n1b],$78\n" \
	"\torc\t$65,%[rs],%[lm]\n\tbrz\t%[lm],.+4\n" \
	"\tnor\t$77,$76,$76\n\tshufb\t$84,$84,$76,%[ap]\n" \
	"\tsf\t$65,$64,$65\n\tlnop\n" \
	"\tandi\t$77,$77,48\n\tlnop\n" \
	"\tclgt\t$66,$65,$66\n\tlnop\n" \
	"\tand\t$68,$65,%[lm]\n\tlnop\n" \
	"\tselb\t$65,$64,$65,$66\n\tfsm\t$64,$66\n" \
	"\teqv\t$75,$78,$66\n\tlnop\n" \
	"\tclz\t$73,$65\n\tlnop\n" \
	"\tand\t$67,$65,%[lm]\n\tfsm\t$75,$75\n" \
	"\tai\t$65,$73,-27\n\tlnop\n" \
	"\tsf\t$68,$68,%[v]\n\tlnop\n" \
	"\trotm\t$65,$67,$65\n\tlnop\n" \
	"\tselb\t$80,$70,$71,$64\n\tshufb\t$85,$85,$75,%[ap]\n" \
	"\tandc\t$70,$75,$76\n\tlnop\n" \
	"\tselb\t$68,$68,%[v],$66\n\tstqx\t$80,%[gq],$77\n" \
	"\tandi\t$65,$65,12\n\tlnop\n" \
	"\tselb\t$78,$80,$72,$70\n\tshlqbi\t%[v],$68,$73\n" \
	"\tshl\t%[rs],$67,$73\n\tlnop\n" \
	/* rank 5 (or later when n1 < 8): context 3 up to the first 1, then 0 */ \
	"\tor\t$76,$76,$75\n\trotqby\t$64,$78,$65\n" \
	"\tsf\t%[k],$73,%[k]\n\tlqx\t$70,%[n0b],$78\n" \
	"\torc\t$66,%[v],%[lm]\n\tlqx\t$71,%[n1b],$78\n" \
	"\torc\t$65,%[rs],%[lm]\n\tbrz\t%[lm],.+4\n" \
	"\tnor\t$77,$76,$76\n\tshufb\t$84,$84,$76,%[ap]\n" \
	"\tsf\t$65,$64,$65\n\tlnop\n" \
	"\tandi\t$77,$77,48\n\tlnop\n" \
	"\tclgt\t$66,$65,$66\n\tlnop\n" \
	"\tand\t$68,$65,%[lm]\n\tlnop\n" \
	"\tselb\t$65,$64,$65,$66\n\tfsm\t$64,$66\n" \
	"\teqv\t$75,$78,$66\n\tlnop\n" \
	"\tclz\t$73,$65\n\tlnop\n" \
	"\tand\t$67,$65,%[lm]\n\tfsm\t$75,$75\n" \
	"\tai\t$65,$73,-27\n\tlnop\n" \
	"\tsf\t$68,$68,%[v]\n\tlnop\n" \
	"\trotm\t$65,$67,$65\n\tlnop\n" \
	"\tselb\t$80,$70,$71,$64\n\tshufb\t$85,$85,$75,%[ap]\n" \
	"\tandc\t$70,$75,$76\n\tlnop\n" \
	"\tselb\t$68,$68,%[v],$66\n\tstqx\t$80,%[gq],$77\n" \
	"\tandi\t$65,$65,12\n\tlnop\n" \
	"\tselb\t$78,$80,$72,$70\n\tshlqbi\t%[v],$68,$73\n" \
	"\tshl\t%[rs],$67,$73\n\tlnop\n" \
	/* rank 6 (or later when n1 < 8): context 3 up to the first 1, then 0 */ \
	"\tor\t$76,$76,$75\n\trotqby\t$64,$78,$65\n" \
	"\tsf\t%[k],$73,%[k]\n\tlqx\t$70,%[n0b],$78\n" \
	"\torc\t$66,%[v],%[lm]\n\tlqx\t$71,%[n1b],$78\n" \
	"\torc\t$65,%[rs],%[lm]\n\tbrz\t%[lm],.+4\n" \
	"\tnor\t$77,$76,$76\n\tshufb\t$84,$84,$76,%[ap]\n" \
	"\tsf\t$65,$64,$65\n\tlnop\n" \
	"\tandi\t$77,$77,48\n\tlnop\n" \
	"\tclgt\t$66,$65,$66\n\tlnop\n" \
	"\tand\t$68,$65,%[lm]\n\tlnop\n" \
	"\tselb\t$65,$64,$65,$66\n\tfsm\t$64,$66\n" \
	"\teqv\t$75,$78,$66\n\tlnop\n" \
	"\tclz\t$73,$65\n\tlnop\n" \
	"\tand\t$67,$65,%[lm]\n\tfsm\t$75,$75\n" \
	"\tai\t$65,$73,-27\n\tlnop\n" \
	"\tsf\t$68,$68,%[v]\n\tlnop\n" \
	"\trotm\t$65,$67,$65\n\tlnop\n" \
	"\tselb\t$80,$70,$71,$64\n\tshufb\t$85,$85,$75,%[ap]\n" \
	"\tandc\t$70,$75,$76\n\tlnop\n" \
	"\tselb\t$68,$68,%[v],$66\n\tstqx\t$80,%[gq],$77\n" \
	"\tandi\t$65,$65,12\n\tlnop\n" \
	"\tselb\t$78,$80,$72,$70\n\tshlqbi\t%[v],$68,$73\n" \
	"\tshl\t%[rs],$67,$73\n\tlnop\n" \
	/* rank 7 (or later when n1 < 8): context 3 up to the first 1, then 0 */ \
	"\tor\t$76,$76,$75\n\trotqby\t$64,$78,$65\n" \
	"\tsf\t%[k],$73,%[k]\n\tlqx\t$70,%[n0b],$78\n" \
	"\torc\t$66,%[v],%[lm]\n\tlqx\t$71,%[n1b],$78\n" \
	"\torc\t$65,%[rs],%[lm]\n\tbrz\t%[lm],.+4\n" \
	"\tnor\t$77,$76,$76\n\tshufb\t$84,$84,$76,%[ap]\n" \
	"\tsf\t$65,$64,$65\n\tlnop\n" \
	"\tandi\t$77,$77,48\n\tlnop\n" \
	"\tclgt\t$66,$65,$66\n\tlnop\n" \
	"\tand\t$68,$65,%[lm]\n\tlnop\n" \
	"\tselb\t$65,$64,$65,$66\n\tfsm\t$64,$66\n" \
	"\teqv\t$75,$78,$66\n\tlnop\n" \
	"\tclz\t$73,$65\n\tlnop\n" \
	"\tand\t$67,$65,%[lm]\n\tfsm\t$75,$75\n" \
	"\tai\t$65,$73,-27\n\tlnop\n" \
	"\tsf\t$68,$68,%[v]\n\tlnop\n" \
	"\trotm\t$65,$67,$65\n\tlnop\n" \
	"\tselb\t$80,$70,$71,$64\n\tshufb\t$85,$85,$75,%[ap]\n" \
	"\tandc\t$70,$75,$76\n\tlnop\n" \
	"\tselb\t$68,$68,%[v],$66\n\tstqx\t$80,%[gq],$77\n" \
	"\tandi\t$65,$65,12\n\tlnop\n" \
	"\tselb\t$78,$80,$72,$70\n\tshlqbi\t%[v],$68,$73\n" \
	"\tshl\t%[rs],$67,$73\n\tlnop\n" \
	/* 88: coeff_abs_level_greater2_flag, the decision on $74 (its context, loaded at the entry) as a rank's, undone \
	   by any (a 1 among the ranks: $76 | $75): else the engine's words and the context stay, the bin 0. Then the \
	   lanes' masks (G1 by rank from $85, the first 1 - where no 1 came before - by $84), the run's range and \
	   reciprocal, the 8 bins peeked (RC_REM_ASM's division) for q0 and q0 + 1 at once - the skip of the first \
	   min(nsign, 8) and the signs' lanes for both, picked by the correction (its last steps - v - QR, the lanes \
	   & XM - after the asm: the time GCC's hint of the jump past the greater1 flags needs). The tail's constants \
	   from kq (the reciprocal table's base, the jump's targets), 2 R straight from the range (rotm by sh - 22), \
	   the shifts by bytes on the odd pipe, the skip's products by mpyh on rs (R << 23, exact). The padding \
	   then nops, run through */ \
	"88:\torc\t$66,%[rs],%[lm]\n\trotqby\t$64,$74,$65\n" \
	"\torc\t$67,%[v],%[lm]\n\tlqx\t$65,%[n0b],$74\n" \
	"\tor\t$76,$76,$75\n\tbrz\t%[lm],.+4\n" \
	"\tsfi\t$69,%[n1],16\n\tlqx\t$68,%[n1b],$74\n" \
	"\tsf\t$70,$64,$66\n\trotqbyi\t$71,%[kq],4\n" \
	"\tclgtbi\t$72,%[r],7\n\trotqby\t$66,$85,$69\n" \
	"\tclgt\t$77,$70,$67\n\trotqby\t$75,$84,$69\n" \
	"\tand\t$67,$70,%[lm]\n\trotqbyi\t$69,%[kq],8\n" \
	"\tselb\t$78,$64,$70,$77\n\tfsm\t$79,$77\n" \
	"\tsf\t$70,$67,%[v]\n\tshufb\t$64,$66,$66,%[r]\n" \
	"\tclz\t$67,$78\n\tshufb\t$66,$75,$75,%[r]\n" \
	"\tand\t$75,$78,%[lm]\n\trotqbyi\t$80,%[kq],12\n" \
	"\tand\t$78,$67,$76\n\tlnop\n" \
	"\tselb\t$67,%[rs],$75,$76\n\tlnop\n" \
	"\tai\t$75,$78,-22\n\tlnop\n" \
	"\tselb\t$81,$70,%[v],$77\n\tlnop\n" \
	"\trotm\t$70,$67,$75\n\tlnop\n" \
	"\tselb\t$75,%[v],$81,$76\n\tlnop\n" \
	"\teqv\t$81,$74,$77\n\tlnop\n" \
	"\tai\t$77,$78,-23\n\tshlqbi\t%[v],$75,$78\n" \
	"\tai\t$75,$70,-2\n\tlqx\t$82,%[kq],$70\n" \
	"\trotm\t%[rq],$67,$77\n\tfsm\t$70,$81\n" \
	"\tand\t$77,$64,%[s]\n\tlnop\n" \
	"\tai\t$81,%[ns],-8\n\trotqmbyi\t$64,%[v],-2\n" \
	"\tandc\t$83,$77,$66\n\trotqmbyi\t$84,%[v],-1\n" \
	"\tand\t$66,$70,$76\n\tshlqbybi\t$85,%[v],%[ns]\n" \
	"\tand\t$70,$72,%[s]\n\trotqby\t%[rcq],$82,$75\n" \
	"\tandc\t$72,$83,$66\n\tgbb\t%[g1],$77\n" \
	"\tshl\t%[rs],$67,$78\n\trotqmbii\t$75,$84,-7\n" \
	"\tandc\t$67,$77,$72\n\tshlqbi\t%[v],$85,%[ns]\n" \
	"\tmpyu\t$72,$64,%[rcq]\n\tlnop\n" \
	"\tor\t$64,$67,$70\n\tlnop\n" \
	"\tselb\t$67,$65,$68,$79\n\tlnop\n" \
	"\tsf\t%[k],$73,%[k]\n\tgbb\t%[nd],$64\n" \
	"\tselb\t$64,$74,$67,$76\n\tlnop\n" \
	"\tand\t$65,$83,$66\n\tlnop\n" \
	"\tandbi\t$66,%[s],1\n\tstqd\t$64,0(%[g2q])\n" \
	"\trotmi\t$64,$72,-23\n\tgbb\t%[g2],$65\n" \
	"\tandbi\t$67,$77,1\n\tlnop\n" \
	"\tceqi\t$68,%[nd],0\n\tlnop\n" \
	"\tsf\t%[k],$78,%[k]\n\tlnop\n" \
	"\tmpyu\t$70,$64,%[rq]\n\tshlqbyi\t$72,$64,1\n" \
	"\tai\t$73,$64,1\n\tlnop\n" \
	"\trotm\t$74,$64,$81\n\tlnop\n" \
	"\trotm\t$64,$73,$81\n\tshlqbyi\t$76,$73,1\n" \
	"\tandbi\t$73,$65,1\n\tfsmb\t$77,$72\n" \
	"\tah\t$65,$66,$67\n\tlnop\n" \
	"\tmpyh\t$66,%[rs],$74\n\tlnop\n" \
	"\tsf\t$67,$70,$75\n\tfsmb\t$72,$76\n" \
	"\tmpyh\t$70,%[rs],$64\n\tshufb\t$74,$77,$77,%[r]\n" \
	"\tclgt\t$64,%[rq],$67\n\tlnop\n" \
	"\tselb\t$67,$71,$69,$68\n\tlnop\n" \
	"\tah\t%[base],$65,$73\n\tfsm\t$68,$64\n" \
	"\tsf\t%[k],%[ns],%[k]\n\tshufb\t$65,$72,$72,%[r]\n" \
	"\tselb\t%[tgt],$67,$80,%[m8]\n\tlnop\n" \
	"\tnop\n\tlnop\n" \
	"\tselb\t%[qr],$70,$66,$64\n\tlnop\n" \
	"\tselb\t%[neg],$65,$74,$68\n\tlnop\n" \
	"\t.fill\t(82b-81b)/4,4,0x40200000\n" \
	"89:\n\tbrz\t%[lm],.+4\n" \
	"\n"

/* coeff_abs_level_remaining of the positions in x (at most 12: 8 bins a value, 8 to look at and 8 for an escape in
   the window's 112 fresh bits) on the SPU, one asm loop (RC_REM_ASM), 35 cycles a value: the 8 bins peeked as RC's
   division (q0 = ((w >> 16) rc) >> 23, mpyhhu by rc << 16; P + 2^23 for q0 + 1 by mpyhhau on 2^23 preloaded by
   ilhu) and both rc_rv entries of q0 and q0 + 1 loaded at once,
   the one of q (t = V - q0 R < R: q0) taken; the skip v << n - X R << 23 (n in the entry's low byte: shlqbybi,
   shlqbi; mpyh); the value from byte 2 into its position's lane (rc_pr); cRiceParam's step (rc_rr[r]: (value + 1 +
   g) << 8 | n > thr << 8 | 0xFF, clgth) moves the record; the loop's bi to the next value, the end (the last value:
   x & (x - 1) 0) or the escape block, hinted 12 cycles ahead (an escape predicted by q0 > 0xEF). An escape's entry
   is 0, so the loop's tail changes nothing for it; its block (8, 54 cycles) decodes it in the loop: q from q0 and the
   correction, e1 more ones in the look's last 4 bins (under 4), the prefix (5 + e1 bins of the look) skipped (X R <<
   23 by mpyh of R << 23), the suffix (cRiceParam + 1 + e1 <= 8 bins) from a second look (the suffixes of q0 and q0 +
   1 from P and P + 2^23, their values and skips made beside the correction, the one of q taken), the value ((1 <<
   e1) + 1) << (cRiceParam + 1) + suffix into its lane (both its bytes: the record's controls changed by the bytes
   0x13, 0x12 loaded), cRiceParam + 1 (at most 4) - while the slack sl
   (the fresh bits beyond 8 a value and 8 to look) holds its bins beyond 8; else, and for e1 4, the C way (7: m back
   into x, status 1). Registers: $64 P, then q0 R; $82 q0; $65 V, t, the no-correction mask; $66 clz, the position's
   record; $67, $85 the rows' indices; $68 the target; $69 2^23, P + 2^23, its index; $70 e(q0), X R << 23; $71
   e(q0 + 1), v << n; $72 the entry; $73 n; $74 .. $77 the position's record; $76 then (1 + g) << 8 and the step;
   $78 the rice record; $79 the count record; $81 the count records; $83 thrq; $84 the last value's mask, then the
   target with the escape's (es); the targets: lp loaded (77: 1f, 8f, 89f), es and ex rotated from it in the loop. */
#define RC_REM_ASM \
	"\t.section\t.rodata\n\t.balign\t16\n77:\t.long\t1f,8f,89f,0\n" \
	"78:\t.long\t0x13131313,0x13131313,0x13131313,0x13131313\n" \
	"79:\t.long\t0x12121212,0x12121212,0x12121212,0x12121212\n\t.previous\n" \
	"81:\t.balignl\t8,0x40200000\n82:\n" \
	/* entry: the loop's targets (one load: lp; es, ex by rotates in the loop), the status, 2^23, the count records
	   (5 records after the rice records) */ \
	"\til\t%[st],0\n\tlqr\t%[lp],77b\n" \
	"\tai\t$81,%[rrb],80\n\tlnop\n" \
	"\tilhu\t$69,128\n\tlnop\n" \
	"1:\n" \
	/* a value: position m = 31 - clz(x), its entry from the 8 bins peeked (q0 or q0 + 1), the skip, cRiceParam */ \
	"\tmpyhhu\t$64,%[v],%[rch]\n\tbrz\t%[c16],.+4\n" \
	"\tmpyhhau\t$69,%[v],%[rch]\n\tlqx\t$79,$81,%[idx]\n" \
	"\tclz\t$66,%[x]\n\tlqx\t$78,%[rrb],%[idx]\n" \
	"\tai\t$84,%[x],-1\n\trotqbyi\t%[es],%[lp],4\n" \
	"\tshli\t$66,$66,6\n\trotqbyi\t%[ex],%[lp],8\n" \
	"\tand\t$84,$84,%[x]\n\tlnop\n" \
	"\trotmi\t$65,%[v],-15\n\tlnop\n" \
	"\trotmi\t$82,$64,-23\n\tlnop\n" \
	"\trotm\t$67,$64,$79\n\trotqbyi\t$83,$78,4\n" \
	"\trotm\t$69,$69,$79\n\tlnop\n" \
	"\tsf\t$66,$66,%[pb]\n\tlnop\n" \
	"\tmpyu\t$64,$82,%[rr]\n\tlnop\n" \
	"\tandc\t$85,$67,%[m3]\n\tlqx\t$70,$78,$67\n" \
	"\tandc\t$67,$69,%[m3]\n\tlqx\t$71,$78,$69\n" \
	"\tceqi\t$84,$84,0\n\tlqd\t$77,48($66)\n" \
	"\tilhu\t$69,128\n\tlqd\t$76,32($66)\n" \
	"\tselb\t$68,%[lp],%[ex],$84\n\tlqd\t$74,0($66)\n" \
	"\tclgti\t$84,$82,239\n\tlqd\t$75,16($66)\n" \
	"\tsf\t$65,$64,$65\n\trotqby\t$70,$70,$85\n" \
	"\tselb\t$84,$68,%[es],$84\n\trotqby\t$71,$71,$67\n" \
	"\tclgt\t$65,%[rr],$65\n\tlnop\n" \
	"\tandc\t%[x],%[x],$77\n\tshufb\t$76,%[base],%[base],$76\n" \
	"\tnop\n\thbr\t9f,$84\n" \
	"\tselb\t$72,$71,$70,$65\n\tlnop\n" \
	"\tnop\n\tlnop\n" \
	"\tmpyh\t$70,$72,%[rr]\n\tshlqbybi\t$71,%[v],$72\n" \
	"\tandi\t$73,$72,15\n\tlnop\n" \
	"\ta\t$76,$72,$76\n\tlnop\n" \
	"\ta\t%[nb],%[nb],$73\n\tlnop\n" \
	"\tclgth\t$76,$76,$83\n\tshlqbi\t$71,$71,$72\n" \
	"\tceqi\t$85,$73,0\n\tshufb\t%[r0],%[r0],$72,$74\n" \
	"\tand\t$76,$76,%[c16]\n\tshufb\t%[r1],%[r1],$72,$75\n" \
	"\tselb\t$84,$68,%[es],$85\n\tlnop\n" \
	"\tsf\t%[v],$70,$71\n\tlnop\n" \
	"\ta\t%[idx],%[idx],$76\n9:\tbi\t$84\n" \
	/* an escape (4 ones; e1 more in the look's last 4 bins, under 4) in the loop: q from q0 and the correction, the\
	   prefix (5 + e1 bins of the look) skipped, the suffix (cRiceParam + 1 + e1 <= 8 bins) from a second look, the\
	   value ((1 << e1) + 1) << (cRiceParam + 1) + suffix into its lane, cRiceParam + 1 (at most 4), on to the next\
	   value; while the slack (the fresh bits beyond 8 a value and 8 to look) holds the bins beyond 8 (else, and for\
	   e1 4, the C way at 7) */ \
	"8:\ta\t$66,$82,$65\n\tbrz\t%[c16],.+4\n" \
	"\trotmi\t$70,%[idx],-4\n\tlqr\t$64,78b\n" \
	"\tai\t$66,$66,1\n\tlqr\t$65,79b\n" \
	"\til\t$83,1\n\tlnop\n" \
	"\tshli\t$67,$66,28\n\tlnop\n" \
	"\tai\t$71,$70,1\n\tlnop\n" \
	"\tclgti\t$72,%[sl],7\n\tlnop\n" \
	"\tshli\t$85,%[rr],23\n\tlnop\n" \
	"\tnor\t$67,$67,$67\n\tlnop\n" \
	"\tclgti\t$80,%[idx],63\n\tlnop\n" \
	"\tclz\t$67,$67\n\tlnop\n" \
	"\tandc\t$80,%[c16],$80\n\tlnop\n" \
	"\tai\t$76,$67,-3\n\tlnop\n" \
	"\tai\t$84,$67,5\n\tlnop\n" \
	"\trotm\t$76,$66,$76\n\tlnop\n" \
	"\tceqi\t$79,$67,4\n\tshlqbybi\t$73,%[v],$84\n" \
	"\ta\t$78,$71,$67\n\tlnop\n" \
	"\torc\t$79,$79,$72\n\tlnop\n" \
	"\tmpyh\t$76,$85,$76\n\tlnop\n" \
	"\tshl\t$82,$83,$67\n\tbrnz\t$79,7f\n" \
	"\tai\t$72,$78,-31\n\tshlqbi\t$73,$73,$84\n" \
	"\ta\t$70,$84,$78\n\tlnop\n" \
	"\ta\t%[idx],%[idx],$80\n\tlnop\n" \
	"\tai\t$82,$82,1\n\tlnop\n" \
	"\ta\t%[nb],%[nb],$70\n\tlnop\n" \
	"\tsf\t$73,$76,$73\n\tlnop\n" \
	"\tai\t$70,$70,-8\n\tlnop\n" \
	"\tmpyhhu\t$79,$73,%[rch]\n\tshlqbybi\t$83,$73,$78\n" \
	"\tmpyhhau\t$69,$73,%[rch]\n\tlnop\n" \
	"\tsf\t%[sl],$70,%[sl]\n\tlnop\n" \
	"\tshl\t$82,$82,$71\n\tlnop\n" \
	"\trotmi\t$70,$73,-15\n\tshlqbi\t$83,$83,$78\n" \
	"\tceqbi\t$66,$74,18\n\tlnop\n" \
	"\tceqbi\t$67,$75,18\n\tlnop\n" \
	"\trotmi\t$76,$79,-23\n\tshlqbyi\t$71,$66,1\n" \
	"\trotm\t$79,$79,$72\n\tshlqbyi\t$78,$67,1\n" \
	"\trotm\t$84,$69,$72\n\thbr\t6f,$68\n" \
	"\tselb\t$74,$74,$64,$66\n\tlnop\n" \
	"\tmpyu\t$80,$76,%[rr]\n\tlnop\n" \
	"\tmpyh\t$72,$85,$79\n\tlnop\n" \
	"\tmpyh\t$73,$85,$84\n\tlnop\n" \
	"\tselb\t$75,$75,$64,$67\n\tlnop\n" \
	"\tilhu\t$69,128\n\tlnop\n" \
	"\tselb\t$74,$74,$65,$71\n\tlnop\n" \
	"\ta\t$79,$82,$79\n\tlnop\n" \
	"\tsf\t$80,$80,$70\n\tlnop\n" \
	"\ta\t$84,$82,$84\n\tlnop\n" \
	"\tclgt\t$80,%[rr],$80\n\tlnop\n" \
	"\tselb\t$75,$75,$65,$78\n\tlnop\n" \
	"\tselb\t$79,$84,$79,$80\n\tlnop\n" \
	"\tselb\t$72,$73,$72,$80\n\tlnop\n" \
	"\tnop\n\tshufb\t%[r0],%[r0],$79,$74\n" \
	"\tsf\t%[v],$72,$83\n\tshufb\t%[r1],%[r1],$79,$75\n" \
	"\tnop\n6:\tbi\t$68\n" \
	"\t.space\t82b-81b\n" \
	/* the C way for an escape (4 ones): m back into x, status 1 (falls into the end) */ \
	"7:\tor\t%[x],%[x],$77\n\tlnop\n" \
	"\til\t%[st],1\n\tlnop\n" \
	"89:\n\tbrz\t%[c16],.+4\n"

/* the levels block's constants (residual_coding): the word-0 splat control, ones, 16, 3 */
static const spe_u32 rc_lk[4] = { { 0x00010203u, 0x00010203u, 0x00010203u, 0x00010203u }, { ~0u, ~0u, ~0u, ~0u },
                                  { 16, 16, 16, 16 }, { 3, 3, 3, 3 } };
/* last_sig_coeff_x_prefix and _y_prefix on the SPU, one asm (RC_PFX_ASM): 9 steps (168 bytes each, 21 cycles a bin:
   the decision as RC_SIG_ASM's) run twice, entered at step 9 - cMax (the bi hinted at the entry; at the switch by
   steps 3 .. 8, the ones in the hint's range); a step loads the next bin's context before it stores its own (the new
   value instead when the same: ceqh of the offsets from rc_tbb), counts the bin (p from -1) and leaves on a 0 (biz to
   the switch, in the y pass to the end); after step 8 p + 1 (cMax). The switch: px, p from -1, the y contexts (18
   contexts on), the y pass. Registers as RC_SIG_ASM's ($64 .. $73), $74 the bin's mask (valMps == MPS), $75 the new
   value, $76 .. $79 the context, the offsets of the next and this bin, the base; $80 y's bin-0 context, $81 the exit,
   $82 the pass, $83 the entry. */
#define RC_PFX_ASM \
	"81:\t.balignl\t8,0x40200000\n82:\n" \
	/* entry: step 9 - cMax (at: .Lrc_pfx_s0 + (9 - cMax) 168, its bi hinted by RC_PFX_HINT at the TB's start), the \
	   contexts of bin 0 (x; y 18 contexts on), the offsets of bins 0, 1, ix, the exit to the switch */ \
	"\tori\t$83,%[at],0\n\tlqd\t$76,0(%[bx])\n" \
	"\tila\t$81,3f\n\tlqd\t$80,288(%[bx])\n" \
	"\trotmi\t$65,%[rs],-27\n\trotqbyi\t$77,%[on1],0\n" \
	"\til\t$78,0\n\trotqbyi\t$79,%[bx],0\n" \
	"\til\t$82,0\n\tlnop\n" \
	"\til\t$73,0\n\tlnop\n" \
	"\tandi\t$65,$65,12\n\tlnop\n" \
	"\til\t%[py],-1\n.Lrc_pfx_bi:\tbi\t$83\n" \
	".Lrc_pfx_s0:\n" \
	/* step 0 */ \
	"\tsf\t%[k],$73,%[k]\n\trotqby\t$64,$76,$65\n" \
	"\torc\t$65,%[rs],%[lm]\n\tlqx\t$72,$79,$77\n" \
	"\tceqh\t$67,$77,$78\n\tbrz\t%[lm],.+4\n" \
	"\torc\t$66,%[v],%[lm]\n\tlqx\t$71,%[n1b],$76\n" \
	"\tsf\t$65,$64,$65\n\tfsm\t$69,$67\n" \
	"\tai\t%[py],%[py],1\n\tfsm\t$74,$76\n" \
	"\tclgt\t$66,$65,$66\n\tlqx\t$70,%[n0b],$76\n" \
	"\tand\t$68,$65,%[lm]\n\tlnop\n" \
	"\tselb\t$65,$64,$65,$66\n\tfsm\t$64,$66\n" \
	"\tsf\t$68,$68,%[v]\n\tlnop\n" \
	"\tclz\t$73,$65\n\tlnop\n" \
	"\tand\t$67,$65,%[lm]\n\tlnop\n" \
	"\tai\t$65,$73,-27\n\tlnop\n" \
	"\tselb\t$68,$68,%[v],$66\n\tlnop\n" \
	"\trotm\t$65,$67,$65\n\tlnop\n" \
	"\tshl\t%[rs],$67,$73\n\tshlqbi\t%[v],$68,$73\n" \
	"\tselb\t$75,$70,$71,$64\n\trotqbyi\t$77,%[h0],2\n" \
	"\teqv\t$74,$74,$64\n\tlnop\n" \
	"\tandi\t$65,$65,12\n\tstqx\t$75,$79,$78\n" \
	"\tselb\t$76,$72,$75,$69\n\trotqbyi\t$78,%[h0],0\n" \
	"\tai\t%[nc],%[nc],1\n\tbiz\t$74,$81\n" \
	/* step 1 */ \
	"\tsf\t%[k],$73,%[k]\n\trotqby\t$64,$76,$65\n" \
	"\torc\t$65,%[rs],%[lm]\n\tlqx\t$72,$79,$77\n" \
	"\tceqh\t$67,$77,$78\n\tbrz\t%[lm],.+4\n" \
	"\torc\t$66,%[v],%[lm]\n\tlqx\t$71,%[n1b],$76\n" \
	"\tsf\t$65,$64,$65\n\tfsm\t$69,$67\n" \
	"\tai\t%[py],%[py],1\n\tfsm\t$74,$76\n" \
	"\tclgt\t$66,$65,$66\n\tlqx\t$70,%[n0b],$76\n" \
	"\tand\t$68,$65,%[lm]\n\tlnop\n" \
	"\tselb\t$65,$64,$65,$66\n\tfsm\t$64,$66\n" \
	"\tsf\t$68,$68,%[v]\n\tlnop\n" \
	"\tclz\t$73,$65\n\tlnop\n" \
	"\tand\t$67,$65,%[lm]\n\tlnop\n" \
	"\tai\t$65,$73,-27\n\tlnop\n" \
	"\tselb\t$68,$68,%[v],$66\n\tlnop\n" \
	"\trotm\t$65,$67,$65\n\tlnop\n" \
	"\tshl\t%[rs],$67,$73\n\tshlqbi\t%[v],$68,$73\n" \
	"\tselb\t$75,$70,$71,$64\n\trotqbyi\t$77,%[h0],4\n" \
	"\teqv\t$74,$74,$64\n\tlnop\n" \
	"\tandi\t$65,$65,12\n\tstqx\t$75,$79,$78\n" \
	"\tselb\t$76,$72,$75,$69\n\trotqbyi\t$78,%[h0],2\n" \
	"\tai\t%[nc],%[nc],1\n\tbiz\t$74,$81\n" \
	/* step 2 */ \
	"\tsf\t%[k],$73,%[k]\n\trotqby\t$64,$76,$65\n" \
	"\torc\t$65,%[rs],%[lm]\n\tlqx\t$72,$79,$77\n" \
	"\tceqh\t$67,$77,$78\n\tbrz\t%[lm],.+4\n" \
	"\torc\t$66,%[v],%[lm]\n\tlqx\t$71,%[n1b],$76\n" \
	"\tsf\t$65,$64,$65\n\tfsm\t$69,$67\n" \
	"\tai\t%[py],%[py],1\n\tfsm\t$74,$76\n" \
	"\tclgt\t$66,$65,$66\n\tlqx\t$70,%[n0b],$76\n" \
	"\tand\t$68,$65,%[lm]\n\tlnop\n" \
	"\tselb\t$65,$64,$65,$66\n\tfsm\t$64,$66\n" \
	"\tsf\t$68,$68,%[v]\n\tlnop\n" \
	"\tclz\t$73,$65\n\tlnop\n" \
	"\tand\t$67,$65,%[lm]\n\tlnop\n" \
	"\tai\t$65,$73,-27\n\tlnop\n" \
	"\tselb\t$68,$68,%[v],$66\n\tlnop\n" \
	"\trotm\t$65,$67,$65\n\tlnop\n" \
	"\tshl\t%[rs],$67,$73\n\tshlqbi\t%[v],$68,$73\n" \
	"\tselb\t$75,$70,$71,$64\n\trotqbyi\t$77,%[h0],6\n" \
	"\teqv\t$74,$74,$64\n\tlnop\n" \
	"\tandi\t$65,$65,12\n\tstqx\t$75,$79,$78\n" \
	"\tselb\t$76,$72,$75,$69\n\trotqbyi\t$78,%[h0],4\n" \
	"\tai\t%[nc],%[nc],1\n\tbiz\t$74,$81\n" \
	/* step 3 */ \
	"\tsf\t%[k],$73,%[k]\n\trotqby\t$64,$76,$65\n" \
	"\torc\t$65,%[rs],%[lm]\n\tlqx\t$72,$79,$77\n" \
	"\tceqh\t$67,$77,$78\n\tbrz\t%[lm],.+4\n" \
	"\torc\t$66,%[v],%[lm]\n\tlqx\t$71,%[n1b],$76\n" \
	"\tsf\t$65,$64,$65\n\tfsm\t$69,$67\n" \
	"\tai\t%[py],%[py],1\n\tfsm\t$74,$76\n" \
	"\tclgt\t$66,$65,$66\n\thbr\t20f,$83\n" \
	"\tand\t$68,$65,%[lm]\n\tlqx\t$70,%[n0b],$76\n" \
	"\tselb\t$65,$64,$65,$66\n\tfsm\t$64,$66\n" \
	"\tsf\t$68,$68,%[v]\n\tlnop\n" \
	"\tclz\t$73,$65\n\tlnop\n" \
	"\tand\t$67,$65,%[lm]\n\tlnop\n" \
	"\tai\t$65,$73,-27\n\tlnop\n" \
	"\tselb\t$68,$68,%[v],$66\n\tlnop\n" \
	"\trotm\t$65,$67,$65\n\tlnop\n" \
	"\tshl\t%[rs],$67,$73\n\tshlqbi\t%[v],$68,$73\n" \
	"\tselb\t$75,$70,$71,$64\n\trotqbyi\t$77,%[h0],8\n" \
	"\teqv\t$74,$74,$64\n\tlnop\n" \
	"\tandi\t$65,$65,12\n\tstqx\t$75,$79,$78\n" \
	"\tselb\t$76,$72,$75,$69\n\trotqbyi\t$78,%[h0],6\n" \
	"\tai\t%[nc],%[nc],1\n\tbiz\t$74,$81\n" \
	/* step 4 */ \
	"\tsf\t%[k],$73,%[k]\n\trotqby\t$64,$76,$65\n" \
	"\torc\t$65,%[rs],%[lm]\n\tlqx\t$72,$79,$77\n" \
	"\tceqh\t$67,$77,$78\n\tbrz\t%[lm],.+4\n" \
	"\torc\t$66,%[v],%[lm]\n\tlqx\t$71,%[n1b],$76\n" \
	"\tsf\t$65,$64,$65\n\tfsm\t$69,$67\n" \
	"\tai\t%[py],%[py],1\n\tfsm\t$74,$76\n" \
	"\tclgt\t$66,$65,$66\n\thbr\t20f,$83\n" \
	"\tand\t$68,$65,%[lm]\n\tlqx\t$70,%[n0b],$76\n" \
	"\tselb\t$65,$64,$65,$66\n\tfsm\t$64,$66\n" \
	"\tsf\t$68,$68,%[v]\n\tlnop\n" \
	"\tclz\t$73,$65\n\tlnop\n" \
	"\tand\t$67,$65,%[lm]\n\tlnop\n" \
	"\tai\t$65,$73,-27\n\tlnop\n" \
	"\tselb\t$68,$68,%[v],$66\n\tlnop\n" \
	"\trotm\t$65,$67,$65\n\tlnop\n" \
	"\tshl\t%[rs],$67,$73\n\tshlqbi\t%[v],$68,$73\n" \
	"\tselb\t$75,$70,$71,$64\n\trotqbyi\t$77,%[h0],10\n" \
	"\teqv\t$74,$74,$64\n\tlnop\n" \
	"\tandi\t$65,$65,12\n\tstqx\t$75,$79,$78\n" \
	"\tselb\t$76,$72,$75,$69\n\trotqbyi\t$78,%[h0],8\n" \
	"\tai\t%[nc],%[nc],1\n\tbiz\t$74,$81\n" \
	/* step 5 */ \
	"\tsf\t%[k],$73,%[k]\n\trotqby\t$64,$76,$65\n" \
	"\torc\t$65,%[rs],%[lm]\n\tlqx\t$72,$79,$77\n" \
	"\tceqh\t$67,$77,$78\n\tbrz\t%[lm],.+4\n" \
	"\torc\t$66,%[v],%[lm]\n\tlqx\t$71,%[n1b],$76\n" \
	"\tsf\t$65,$64,$65\n\tfsm\t$69,$67\n" \
	"\tai\t%[py],%[py],1\n\tfsm\t$74,$76\n" \
	"\tclgt\t$66,$65,$66\n\thbr\t20f,$83\n" \
	"\tand\t$68,$65,%[lm]\n\tlqx\t$70,%[n0b],$76\n" \
	"\tselb\t$65,$64,$65,$66\n\tfsm\t$64,$66\n" \
	"\tsf\t$68,$68,%[v]\n\tlnop\n" \
	"\tclz\t$73,$65\n\tlnop\n" \
	"\tand\t$67,$65,%[lm]\n\tlnop\n" \
	"\tai\t$65,$73,-27\n\tlnop\n" \
	"\tselb\t$68,$68,%[v],$66\n\tlnop\n" \
	"\trotm\t$65,$67,$65\n\tlnop\n" \
	"\tshl\t%[rs],$67,$73\n\tshlqbi\t%[v],$68,$73\n" \
	"\tselb\t$75,$70,$71,$64\n\trotqbyi\t$77,%[h0],12\n" \
	"\teqv\t$74,$74,$64\n\tlnop\n" \
	"\tandi\t$65,$65,12\n\tstqx\t$75,$79,$78\n" \
	"\tselb\t$76,$72,$75,$69\n\trotqbyi\t$78,%[h0],10\n" \
	"\tai\t%[nc],%[nc],1\n\tbiz\t$74,$81\n" \
	/* step 6 */ \
	"\tsf\t%[k],$73,%[k]\n\trotqby\t$64,$76,$65\n" \
	"\torc\t$65,%[rs],%[lm]\n\tlqx\t$72,$79,$77\n" \
	"\tceqh\t$67,$77,$78\n\tbrz\t%[lm],.+4\n" \
	"\torc\t$66,%[v],%[lm]\n\tlqx\t$71,%[n1b],$76\n" \
	"\tsf\t$65,$64,$65\n\tfsm\t$69,$67\n" \
	"\tai\t%[py],%[py],1\n\tfsm\t$74,$76\n" \
	"\tclgt\t$66,$65,$66\n\thbr\t20f,$83\n" \
	"\tand\t$68,$65,%[lm]\n\tlqx\t$70,%[n0b],$76\n" \
	"\tselb\t$65,$64,$65,$66\n\tfsm\t$64,$66\n" \
	"\tsf\t$68,$68,%[v]\n\tlnop\n" \
	"\tclz\t$73,$65\n\tlnop\n" \
	"\tand\t$67,$65,%[lm]\n\tlnop\n" \
	"\tai\t$65,$73,-27\n\tlnop\n" \
	"\tselb\t$68,$68,%[v],$66\n\tlnop\n" \
	"\trotm\t$65,$67,$65\n\tlnop\n" \
	"\tshl\t%[rs],$67,$73\n\tshlqbi\t%[v],$68,$73\n" \
	"\tselb\t$75,$70,$71,$64\n\trotqbyi\t$77,%[h1],14\n" \
	"\teqv\t$74,$74,$64\n\tlnop\n" \
	"\tandi\t$65,$65,12\n\tstqx\t$75,$79,$78\n" \
	"\tselb\t$76,$72,$75,$69\n\trotqbyi\t$78,%[h0],12\n" \
	"\tai\t%[nc],%[nc],1\n\tbiz\t$74,$81\n" \
	/* step 7 */ \
	"\tsf\t%[k],$73,%[k]\n\trotqby\t$64,$76,$65\n" \
	"\torc\t$65,%[rs],%[lm]\n\tlqx\t$72,$79,$77\n" \
	"\tceqh\t$67,$77,$78\n\tbrz\t%[lm],.+4\n" \
	"\torc\t$66,%[v],%[lm]\n\tlqx\t$71,%[n1b],$76\n" \
	"\tsf\t$65,$64,$65\n\tfsm\t$69,$67\n" \
	"\tai\t%[py],%[py],1\n\tfsm\t$74,$76\n" \
	"\tclgt\t$66,$65,$66\n\thbr\t20f,$83\n" \
	"\tand\t$68,$65,%[lm]\n\tlqx\t$70,%[n0b],$76\n" \
	"\tselb\t$65,$64,$65,$66\n\tfsm\t$64,$66\n" \
	"\tsf\t$68,$68,%[v]\n\tlnop\n" \
	"\tclz\t$73,$65\n\tlnop\n" \
	"\tand\t$67,$65,%[lm]\n\tlnop\n" \
	"\tai\t$65,$73,-27\n\tlnop\n" \
	"\tselb\t$68,$68,%[v],$66\n\tlnop\n" \
	"\trotm\t$65,$67,$65\n\tlnop\n" \
	"\tshl\t%[rs],$67,$73\n\tshlqbi\t%[v],$68,$73\n" \
	"\tselb\t$75,$70,$71,$64\n\trotqbyi\t$77,%[h1],0\n" \
	"\teqv\t$74,$74,$64\n\tlnop\n" \
	"\tandi\t$65,$65,12\n\tstqx\t$75,$79,$78\n" \
	"\tselb\t$76,$72,$75,$69\n\trotqbyi\t$78,%[h1],14\n" \
	"\tai\t%[nc],%[nc],1\n\tbiz\t$74,$81\n" \
	/* step 8 */ \
	"\tsf\t%[k],$73,%[k]\n\trotqby\t$64,$76,$65\n" \
	"\torc\t$65,%[rs],%[lm]\n\tlqx\t$72,$79,$77\n" \
	"\tceqh\t$67,$77,$78\n\tbrz\t%[lm],.+4\n" \
	"\torc\t$66,%[v],%[lm]\n\tlqx\t$71,%[n1b],$76\n" \
	"\tsf\t$65,$64,$65\n\tfsm\t$69,$67\n" \
	"\tai\t%[py],%[py],1\n\tfsm\t$74,$76\n" \
	"\tclgt\t$66,$65,$66\n\thbr\t20f,$83\n" \
	"\tand\t$68,$65,%[lm]\n\tlqx\t$70,%[n0b],$76\n" \
	"\tselb\t$65,$64,$65,$66\n\tfsm\t$64,$66\n" \
	"\tsf\t$68,$68,%[v]\n\tlnop\n" \
	"\tclz\t$73,$65\n\tlnop\n" \
	"\tand\t$67,$65,%[lm]\n\tlnop\n" \
	"\tai\t$65,$73,-27\n\tlnop\n" \
	"\tselb\t$68,$68,%[v],$66\n\tlnop\n" \
	"\trotm\t$65,$67,$65\n\tlnop\n" \
	"\tshl\t%[rs],$67,$73\n\tshlqbi\t%[v],$68,$73\n" \
	"\tselb\t$75,$70,$71,$64\n\trotqbyi\t$77,%[h1],2\n" \
	"\teqv\t$74,$74,$64\n\tlnop\n" \
	"\tandi\t$65,$65,12\n\tstqx\t$75,$79,$78\n" \
	"\tselb\t$76,$72,$75,$69\n\trotqbyi\t$78,%[h1],0\n" \
	"\tai\t%[nc],%[nc],1\n\tbiz\t$74,$81\n" \
	/* after step 8 (cMax ones) and the exits of the x pass: px, the y pass (its exits and its end to the end) */ \
	"\tai\t%[py],%[py],1\n\tlnop\n" \
	"3:\tai\t$79,$79,288\n\tbrnz\t$82,89f\n" \
	"\tori\t%[px],%[py],0\n\trotqbyi\t$76,$80,0\n" \
	"\til\t%[py],-1\n\trotqbyi\t$77,%[on1],0\n" \
	"\til\t$78,0\n\tlnop\n" \
	"\til\t$82,1\n\tlnop\n" \
	"\tila\t$81,89f\n20:\tbi\t$83\n" \
	"\t.space\t82b-81b\n" \
	"89:\n" \
	"\tsf\t%[k],$73,%[k]\n"
/* RC_PFX_ASM's entry address (step 9 - cMax for log2TrafoSize l: off = (10 - 2 l) 168) and the hint of its entry bi,
   at the TB's start: no branch between them is taken or hinted, so the asm needs no wait for it (once per TB in
   residual_coding: the labels are the asm's; three lines, no newline after the last: GCC counts an asm's lines for
   its size, and its dual-issue padding after it needs the true one) */
#define RC_PFX_HINT \
	"\tila\t%[at],.Lrc_pfx_s0\n\ta\t%[at],%[at],%[off]\n\thbr\t.Lrc_pfx_bi,%[at]"



#endif
/* sig_coeff_flag of position n (15 .. 1): cur is the context of position n (at byte offset o from cb); the context of
   position n - 1 is loaded before this one is stored, and replaced by the new value when it is the same context. On
   the SPU in the si_ intrinsics (hevc_cabac_q), elsewhere the same steps in the portable helpers. */
#ifdef __SPU__
#define RC_SIG(n) do { \
		const qword on_ = si_andi(si_rotqbyi(cvq, ((n) - 4) & 15), 255); \
		const qword ld_ = si_lqx(cbq, on_); \
		qword nw_, m_; \
		const qword mps_ = hevc_cabac_dec_si(&eq, cur, &nw_, &m_); \
		si_stqx(nw_, cbq, oq); \
		acc = si_shufb(acc, si_eqv(cur, mps_), accp); \
		cur = si_selb(ld_, nw_, si_fsm(si_ceq(on_, oq))); \
		oq = on_; \
	} while (0)
#else
#define RC_SIG(n) do { \
		const uint32_t on_ = RC_B3(spe_rotq(cv, (n) - 4)); \
		const hevc_ctx_t ld_ = *(const hevc_ctx_t *)(const void *)(cb + on_); \
		const uint32_t w_ = spe_word0(cur); \
		hevc_ctx_t nw_, m_; \
		const uint32_t mps_ = spe_word0(hevc_cabac_dec_q(E, cur, &nw_, &m_)); \
		*(hevc_ctx_t *)(void *)(cb + o) = nw_; \
		cur = spe_sel32(ld_, nw_, spe_maskw(0u - (uint32_t)(on_ == o))); \
		o = on_; \
		acc = spe_shuf(acc, spe_u8_of32(spe_promote32(~(w_ ^ mps_))), RC_ACC); \
	} while (0)
#endif

/* coeff_abs_level_greater1_flag number t (rank t): gc its context's value, gi its place's byte offset from g; B its
   bin in every bit, f1 all ones when it is the sub-block's first 1, any when a 1 came so far; on the SPU the bins
   into the bytes of g1acc as the sig_coeff_flags' (gbb then gives rank t in bit n1 - 1 - t) */
#ifdef __SPU__
#define RC_G1(t) do { \
		const qword vm_ = si_sfi(si_andi(gc, 1), 0); \
		qword m_; \
		(void)hevc_cabac_dec_si(&eq, gc, &nw, &m_); \
		si_stqx(nw, gq, gi); \
		B = si_eqv(vm_, m_); \
		f1 = si_andc(B, any); \
		any = si_or(any, B); \
		g1acc = si_shufb(g1acc, B, accp); \
	} while (0)
/* the next bin (rank t >= 3) after RC_G1: before the first 1 the set's context 3 (chained), at the first 1 context 0
   fresh, after it context 0 chained */
#define RC_G1N() do { \
		gc = si_selb(nw, g0f, f1); \
		gi = si_andc(si_il(48), any); \
	} while (0)
#else
#define RC_G1(t) do { \
		const vec_uint4 vm_ = spe_splat32(0) - (gc & spe_splat32(1)); \
		hevc_ctx_t m_; \
		(void)hevc_cabac_dec_q(E, gc, &nw, &m_); \
		*(hevc_ctx_t *)(void *)((uint8_t *)g + gi) = nw; \
		B = ~(vm_ ^ m_); \
		f1 = B & ~any; \
		any = any | B; \
		g1r |= spe_word0(B) & (0x8000u >> (t)); \
	} while (0)
#define RC_G1N() do { \
		gc = spe_sel32(nw, g0f, f1); \
		gi = 48u & ~spe_word0(any); \
	} while (0)
#endif

/* a select of scalars for residual_coding's set-up (one selb: spe_sel's vector view makes GCC copy its operands) */
#ifdef __SPU__
static inline __attribute__((always_inline)) uint32_t rc_sel(uint32_t a, uint32_t b, uint32_t m)
{
	uint32_t r;

	__asm__("selb\t%0,%1,%2,%3" : "=r"(r) : "r"(a), "r"(b), "r"(m));
	return r;
}
#else
#define rc_sel spe_sel
#endif

/* (on the SPU without loop-invariant motion: hoisted constants would hold dozens of the callee-saved registers, which
   every call then saves and restores; GCC makes them again where they are used) */
#ifdef __SPU__
__attribute__((optimize("no-move-loop-invariants", "no-crossjumping")))
#endif
/* the record from wp, scan_in the block's scanIdx (the caller's, from CQ_RCF); returns its bytes << 1 |
   transform_skip_flag, or the error (< 0) */
static int residual_coding(pst *s, const cu_t *cu, uint8_t *wp, int x0, int y0, int log2, int cidx, int scan_in)
{
#ifndef __SPU__
	/* the entries of the sig_coeff_flag sequence by top + 1: positions top .. 1, then position 0 (top -1: none) */
	static void *const sig_at[17] = { &&sig_none, &&sig_0, &&sig_1, &&sig_2, &&sig_3, &&sig_4, &&sig_5, &&sig_6, &&sig_7,
	                                  &&sig_8, &&sig_9, &&sig_10, &&sig_11, &&sig_12, &&sig_13, &&sig_14, &&sig_15 };
#endif
	/* the coding unit's scanIdx and flag word (CQ_RCF: in its fourth quadword, after the cu_t), its flags with the
	   slice's */
	const uint32_t rcf = spe_word_at(((const spe_u32 *)(const void *)cu)[3], 12), rpf = rcf & s->rc_pf;
#ifdef __SPU__
	/* the TB size's words (rc_tbb): the prefix asm's and the context bases, loaded (the set-up is even-pipe bound) */
	const uint32_t *const tbb = rc_tbb[cidx != 0][log2 - 2];
	const spe_u32 pfp = *(const spe_u32 *)(const void *)tbb, tbq = *(const spe_u32 *)(const void *)(tbb + 12);
	const int sig_base = (int)spe_word0(tbq);
	const int gt1_base = (int)spe_word_at(tbq, 4);
	const int gt2_base = (int)spe_word_at(tbq, 8);
	const int csbf_base = (int)spe_word_at(tbq, 12);
#else
	const int sig_base = HEVC_CTX_SIG + (cidx ? 27 : 0);
	const int gt1_base = HEVC_CTX_GT1 + (cidx ? 16 : 0);
	const int gt2_base = HEVC_CTX_GT2 + (cidx ? 4 : 0);
	const int csbf_base = HEVC_CTX_CSBF + (cidx ? 2 : 0);
#endif
	const int hiding = (int)(rpf >> 2) & 1;          /* sign_data_hiding_enabled_flag, no cu_transquant_bypass */
	int px, py, lx, ly, scan, last_sb, last_pos;
#ifndef __SPU__
	int cmax, add, plus3;
#endif
	int n_out = 0;                                   /* coded sub-blocks (bits 7 .. 0), transform_skip_flag (bit 8) */
	uint32_t g1prev = 0;                             /* a greater1 flag 1 in the coded sub-block before (ctxSet + 1) */
	spe_u8 csq = spe_splat8(0);                      /* byte r: coded_sub_block_flag of sub-block row r, bit xS */
	const spe_u16 zero16 = spe_splat16(0);
	const uint8_t *sbscan;
	uint8_t *nsb_at;
	recq q;
#ifdef __SPU__
	qword pfx_at;                                    /* (RC_PFX_HINT) */
	spe_u32 tbp;                                     /* (rc_tbp) */
	qword lsb_r;                                     /* (rc_lsb's entry in bytes 0, 1) */

#endif
	ENGINE_LOCAL(s);

	/* transform_skip_flag: Log2MaxTransformSkipSize is 2 in version 1 */
#ifdef __SPU__
	if (HEVC_UNLIKELY(rpf & spe_word_at(pfp, 12)))   /* (transform_skip_enabled_flag, no bypass, 4x4: rc_tbb's mask;
	                                                    rpf has no bits 5 .. 4) */
#else
	if (HEVC_UNLIKELY(rpf & 8) && log2 == 2)       /* (transform_skip_enabled_flag, no bypass) */
#endif
		n_out = (int)DEC(HEVC_CTX_TSKIP + (cidx ? 1 : 0)) << 8;

	/* last_sig_coeff_x/y_prefix: TR cMax (log2TrafoSize << 1) - 1, ctxInc (binIdx >> ctxShift) + ctxOffset; at most
	   2 x 9 decisions after the window's top-up */
#ifdef __SPU__
	/* the TB's set-up words (rc_tbp) before the prefixes: their loads in its shadow */
	scan = scan_in;
	tbp = *(const spe_u32 *)(const void *)(rc_tbp[0][cidx != 0][log2 - 2] + 32 * scan);   /* (a scan: 128 bytes on) */
#endif
#ifdef __SPU__
	hevc_cabac_need(E, spe_word_at(pfp, 12) >> 8);   /* (12 cMax bits: rc_tbb's) */
	/* (the entry's hint after the top-up's branch: its way back would take the hint register) */
	__asm__ volatile(RC_PFX_HINT : [at] "=&r"(pfx_at) : [off] "r"((qword)pfp));
	{
		/* RC_PFX_ASM: x and y prefix, entered at step 9 - cMax (y's contexts 18 after x's); its words from rc_tbb */
		const spe_u16 *const hv = (const spe_u16 *)(const void *)(tbb + 4);
		const qword bx = si_from_uint(spe_word_at(pfp, 4));   /* (hevc_ctu_ctx: the SPU program's C) */
		const qword on1 = si_rotqbyi((qword)pfp, 8);
		const qword lm = (qword)HEVC_CABAC_W0(0xFF800000u);
		const qword nx0 = si_from_uint((uint32_t)(uintptr_t)HEVC_CABAC_NEXT0Q);
		const qword nx1 = si_from_uint((uint32_t)(uintptr_t)HEVC_CABAC_NEXT1Q);
		qword pxq, pyq;
		qword ncq = si_from_uint(E->n_ctx);          /* (the asm counts its decisions: a step's last even slot) */

		/* (the engine's words in place) */
		__asm__ volatile(
			RC_PFX_ASM
			: [rs] "+r"(E->rs), [v] "+r"(E->v), [k] "+r"(E->k), [px] "=&r"(pxq), [py] "=&r"(pyq), [nc] "+r"(ncq)
			: [bx] "r"(bx), [h0] "r"((qword)hv[0]), [h1] "r"((qword)hv[1]), [on1] "r"(on1), [at] "r"(pfx_at),
			  [lm] "r"(lm), [n0b] "r"(nx0), [n1b] "r"(nx1)
			: "$64", "$65", "$66", "$67", "$68", "$69", "$70", "$71", "$72", "$73", "$74", "$75", "$76", "$77", "$78",
			  "$79", "$80", "$81", "$82", "$83", "memory");
		px = si_to_int(pxq);
		py = si_to_int(pyq);
		E->n_ctx = si_to_uint(ncq);
	}
#else
	{
		/* luma: ctxOffset 3 (log2 - 2) + ((log2 - 1) >> 2), ctxShift (log2 + 1) >> 2; chroma: 15, log2 - 2 */
		const int ch = -(cidx != 0), lo = 3 * (log2 - 2) + ((log2 - 1) >> 2), ls = (log2 + 1) >> 2;
		const int ctx_off = lo ^ ((15 ^ lo) & ch);
		const int ctx_shift = ls ^ (((log2 - 2) ^ ls) & ch);
		uint32_t b;

		cmax = (log2 << 1) - 1;                      /* (3 .. 9) */
		hevc_cabac_refill(E);
		px = 0;
		do {
			b = hevc_cabac_decision_mu(E, &C[HEVC_CTX_LAST_X + ctx_off + (px >> ctx_shift)]) & 1;
			px += (int)b;
		} while (b & (px < cmax));
		py = 0;
		do {
			b = hevc_cabac_decision_mu(E, &C[HEVC_CTX_LAST_Y + ctx_off + (py >> ctx_shift)]) & 1;
			py += (int)b;
		} while (b & (py < cmax));
	}
#endif
	hevc_cabac_refill_if(E);
	/* suffixes FL with (prefix >> 1) - 1 bits (7.4.9.11) */
	lx = px;
	ly = py;
#ifdef __SPU__
	/* (both in a row: at most 6 bypass bins, peeked at once - the window has 8 after the top-up; one rare block, no
	   loop) */
	if (HEVC_UNLIKELY((px | py) > 3)) {
		const uint32_t mx = 0u - (uint32_t)(px > 3), my = 0u - (uint32_t)(py > 3);
		const uint32_t nx = (((uint32_t)px >> 1) - 1) & mx, ny = (((uint32_t)py >> 1) - 1) & my;
		qword r, rc, q;
		uint32_t b;

		hevc_cabac_byp_q(&r, &rc, E);
		q = hevc_cabac_peek8q(E, r, rc);
		hevc_cabac_skipq_nr(E, r, q, si_from_uint(nx + ny));
		b = si_to_uint(q) >> (8 - nx - ny);
		lx = (int)rc_sel((uint32_t)px, (2u + ((uint32_t)px & 1)) << nx | b >> ny, mx);
		ly = (int)rc_sel((uint32_t)py, (2u + ((uint32_t)py & 1)) << ny | (b & ((1u << ny) - 1)), my);
		hevc_cabac_refill_if(E);
	}
#else
	if (HEVC_UNLIKELY(px > 3))
		lx = (1 << ((px >> 1) - 1)) * (2 + (px & 1)) + (int)BYPN((px >> 1) - 1);
	if (HEVC_UNLIKELY(py > 3))
		ly = (1 << ((py >> 1) - 1)) * (2 + (py & 1)) + (int)BYPN((py >> 1) - 1);
#endif

#ifdef __SPU__
	/* the last position by rc_tbp's tables, from the coordinates as decoded: rc_lsb's halfword rotated into bytes 0, 1
	   (its part 16-byte aligned: by the offset alone), its fields by odd-pipe shifts; the position row 16 bytes
	   before rotated by (y & 3) << 2 | (x & 3) (the rotation's 4 bits) into byte 0 */
	{
		const uint32_t la = spe_word_at(tbp, 12), lo = (((uint32_t)ly >> 2 << (log2 - 2)) + ((uint32_t)lx >> 2)) * 2;

		lsb_r = si_rotqby(*(const qword *)(uintptr_t)(la + lo), si_from_uint(lo));
		last_pos = (int)si_to_uint(si_rotqmbyi(si_rotqby(*(const qword *)(uintptr_t)(la - 16),
		                                                  si_from_uint(((uint32_t)ly << 2) + ((uint32_t)lx & 3))), -3));
	}
	last_sb = (int)(si_to_uint(si_rotqmbyi(lsb_r, -2)) & 255);
	sbscan = (const uint8_t *)(uintptr_t)spe_word_at(tbp, 8);
#else
	/* scanIdx (7.4.9.11): mode dependent for intra 4x4 (luma and chroma) and 8x8 luma: 2 (vertical) for modes 6 .. 14,
	   1 (horizontal) for 22 .. 30 */
	{
		/* (the caller's, from CQ_RCF) */
		const uint32_t sv = (uint32_t)scan_in;
		const uint32_t sw = 0u - (uint32_t)(sv == 2);   /* vertical scan: the coordinates are swapped */
		const uint32_t ux = (uint32_t)lx, uy = (uint32_t)ly;

		scan = (int)sv;
		lx = (int)rc_sel(ux, uy, sw);
		ly = (int)rc_sel(uy, ux, sw);
	}
	sbscan = scan_xy[log2 - 2][scan];
	last_sb = scan_pos[log2 - 2][scan][((ly >> 2) << (log2 - 2)) + (lx >> 2)];
	last_pos = scan_pos[2][scan][((ly & 3) << 2) + (lx & 3)];
	/* sigCtx offsets of the TB size (9.3.4.2.5), without the + 3 of luma sub-blocks other than the first */
	add = log2 == 3 ? (scan == 0 ? 9 : 15) : (cidx == 0 ? 21 : 12);
	plus3 = cidx == 0 ? 3 : 0;
#endif

	nsb_at = wp;
#ifdef __SPU__
	rq_open(&q, wp + 1);                             /* (after n_sb: written at the end, after rq_close) */
#else
	rq_open(&q, wp);
	rq_put(&q, spe_splat8(0), 1);                    /* n_sb, patched */
#endif
	/* the sub-blocks from last_sb down; a sub-block's values are made at the end of the one before (the loop's last
	   block then is long enough for the hint of its branch back) */
	{
	int i = last_sb, xs, ys, has_csbf, top, dc0;
	uint32_t right, below, sig;
	uint8_t *cb;
#ifdef __SPU__
	/* the contexts' offsets as halfwords (rc_hpat) for the asm steps */
	const spe_u16 *cv;
	qword hhq, hlq, cbq;
	const qword accp = (qword)RC_ACC;
#define RC_SB_SPU() do { \
		hhq = (qword)cv[0]; \
		hlq = (qword)cv[1]; \
		cbq = si_from_uint((uint32_t)(uintptr_t)cb); \
	} while (0)
#define RC_ENTRY(t) do { } while (0)
	const spe_u16 (*const pat)[2] = rc_hpat[scan];
#define RC_CV4 rc_hoff4[scan]
#else
	void *entry;
	spe_u8 cv;
	const spe_u8 *const pat = rc_pato[scan];
#define RC_SB_SPU() do { } while (0)
#define RC_ENTRY(t) (entry = sig_at[(t) + 1])
#define RC_CV4 rc_ctxo4[scan]
#endif
	/* the sigCtx offsets of a TB larger than 4x4: its first sub-block's and (luma: + 3) the others' (9.3.4.2.5); a
	   sub-block other than the first sits elsewhere than at (0, 0) */
#ifdef __SPU__
	uint8_t *const cb0 = (uint8_t *)(uintptr_t)spe_word0(tbp), *const cb3 = cb0 + (spe_word_at(pfp, 12) & 48);
#else
	uint8_t *const cb0 = (uint8_t *)(void *)&C[sig_base + add], *const cb3 = cb0 + 16 * plus3;
#endif
	/* the last sub-block (last_sb): no neighbour coded yet, its first position last_pos - 1 (the one at last_pos is
	   significant); a 4x4 TB has this sub-block alone */
#ifdef __SPU__
	xs = (int)(si_to_uint(si_rotqmbyi(lsb_r, -3)) & 15);
	ys = (int)(si_to_uint(si_rotqmbii(si_rotqmbyi(lsb_r, -3), -4)) & 7);
#else
	xs = sbscan[last_sb] & 15;
	ys = sbscan[last_sb] >> 4;
#endif
	right = below = 0;
#ifdef __SPU__
	dc0 = (int)(si_to_uint(lsb_r) >> 31);            /* (rc_lsb's: log2TrafoSize > 2, last_sb 0) */
	{
		/* (rc_tbp's: for 4x4 cv0 rc_hoff4, cb3 sig_base; else cb0 for the DC sub-block, cb3 the others) */
		cv = (const spe_u16 *)(uintptr_t)spe_word_at(tbp, 4);
		cb = (uint8_t *)(uintptr_t)rc_sel((uint32_t)(uintptr_t)cb3, (uint32_t)(uintptr_t)cb0, 0u - (uint32_t)dc0);
	}
#else
	cv = log2 == 2 ? RC_CV4 : pat[0];
	cb = log2 == 2 ? (uint8_t *)(void *)&C[sig_base] : last_sb ? cb3 : cb0;
#endif
#ifndef __SPU__
	dc0 = (log2 > 2) & (last_sb == 0);
#endif
	RC_SB_SPU();
	has_csbf = 0;
	top = last_pos - 1;
	RC_ENTRY(top);
	sig = 1u << last_pos;
#ifdef __SPU__
	/* the next sub-block's coded_sub_block_flag context (its address, its value, ix), loaded at sb_next */
	hevc_ctx_t *csa = &C[csbf_base];
	qword csx = (qword)*csa, csi = si_il(0);
	uint32_t nsb = sbscan[last_sb - (last_sb != 0)];   /* (the next sub-block's position byte, loaded ahead) */
	/* RC_SIG_ASM's values of top (the last sub-block's here, every other sub-block's at sb_next: top 15): the hint's
	   offset (8 bytes before position 15's step when top is -1), the positions' mask below top, cnt (every word) */
	uint32_t sof = rc_sel((uint32_t)(15 - top) * 160u, (uint32_t)-8, 0u - (uint32_t)(top < 0));
	uint32_t stm = (1u << (top & 31)) - 1;
	const qword scnt = (qword)spu_splats(2 * top - 2);
	/* the offsets of positions top (hl or hh by cnt) and top - 1 (by cnt - 2) */
	qword so77 = si_rotqby(si_selb(hlq, hhq, si_cgti(scnt, 13)), scnt);
	qword so76 = si_rotqby(si_selb(hlq, hhq, si_cgti(scnt, 15)), si_ai(scnt, -2));
#endif
	for (;;) {
		uint32_t coded = 1;
#ifdef __SPU__
		hevc_cabac_q eq;
#else
		spe_u8 acc = spe_splat8(0);
		uint32_t o, w0, m0q;
		hevc_ctx_t cur, nw0, mm0;
#endif

		/* the sub-block's context room: coded_sub_block_flag, 15 sig_coeff_flags and the one of position 0 (the
		   window is filled up after every coded sub-block, so this rarely refills) */
#ifdef __SPU__
		hevc_cabac_refill_if(E);                     /* (the coded sub-block's top-up: below, in RC_SIG_ASM's entry) */
#else
		hevc_cabac_need(E, 17 * 6);
#endif
#ifdef __SPU__
		if (HEVC_LIKELY(has_csbf)) {                 /* coded_sub_block_flag, ctxInc Min(csbfCtx, 1) (+2 chroma) */
			const qword lm = (qword)HEVC_CABAC_W0(0xFF800000u);
			const qword nx0 = si_from_uint((uint32_t)(uintptr_t)HEVC_CABAC_NEXT0Q);
			const qword nx1 = si_from_uint((uint32_t)(uintptr_t)HEVC_CABAC_NEXT1Q);
			qword rs = (qword)E->rs, v = (qword)E->v, k = (qword)E->k, bin;

			__asm__ volatile(
				RC_CSBF_ASM
				: [rs] "+r"(rs), [v] "+r"(v), [k] "+r"(k), [bin] "=&r"(bin)
				: [cx] "r"(csx), [ix] "r"(csi), [ca] "r"(csa), [lm] "r"(lm),
				  [n0b] "r"(nx0), [n1b] "r"(nx1)
				: "$64", "$65", "$66", "$67", "$68", "$70", "$71", "$73", "memory");
			E->rs = (vec_uint4)rs;
			E->v = (vec_uint4)v;
			E->k = (vec_uint4)k;
			E->n_ctx++;
			coded = si_to_uint(bin);
		}
#else
		if (HEVC_LIKELY(has_csbf))                   /* coded_sub_block_flag, ctxInc Min(csbfCtx, 1) (+2 chroma) */
			coded = hevc_cabac_decision_mu(E, &C[csbf_base + (int)(right | below)]) & 1;
#endif
		if (HEVC_UNLIKELY(!coded))
			goto sb_next;
#ifdef __SPU__
		/* (byte ys bit xs: a one in byte 0 shifted by xs bits, then moved to byte ys - odd-pipe work) */
		{
			const spe_u32 one0 = { 0x01000000u, 0, 0, 0 };

			csq |= (spe_u8)si_rotqmby(si_shlqbi((qword)one0, si_from_int(xs)), si_from_int(-ys));
		}
#else
		csq |= spe_maskb(0x8000u >> ys) & spe_splat8(1u << xs);
#endif
		/* sig_coeff_flag (9.3.4.2.5): positions top .. 1 as straight code, then 0 (inferred 1 when the sub-block's
		   flag was decoded and no other position is significant) */
#ifdef __SPU__
		{
			/* RC_SIG_ASM's entry hinted first (its target: position top's step, 8 bytes before position 15's when top
			   is -1: no position to decode), its values made, then the window filled up for the sub-block's 16
			   decisions: the asm starts with its bi */
			qword sat;
			const qword c0a = si_from_uint((uint32_t)(uintptr_t)&C[sig_base]), dcm = si_fsm(si_from_int(-dc0));
			const qword inf = si_from_int(-has_csbf), tm = si_from_uint(stm);
			const qword lm = (qword)HEVC_CABAC_W0(0xFF800000u);
			const qword nx0 = si_from_uint((uint32_t)(uintptr_t)HEVC_CABAC_NEXT0Q);
			const qword nx1 = si_from_uint((uint32_t)(uintptr_t)HEVC_CABAC_NEXT1Q);

			__asm__ volatile(RC_SIG_HINT : [at] "=&r"(sat) : [off] "r"(si_from_uint(sof)));
			/* the entry's values in the asm's registers: ix, the offsets of positions top - 1 (hl or hh by cnt - 2)
			   and top (by cnt), the context of top */
			register qword r65 __asm__("$65") = si_andi(si_rotmi((qword)E->rs, -27), 12);
			register qword r77 __asm__("$77") = so77;
			register qword r76 __asm__("$76") = so76;
			register qword r78 __asm__("$78") = si_lqx(cbq, r77);

			hevc_cabac_refill(E);
		{
			/* positions top .. 0 (RC_SIG_ASM), entered at position top; $74: their bins (bit n: position n), 1 when
			   position 0 is inferred */
			qword rs = (qword)E->rs, v = (qword)E->v, k = (qword)E->k;
			/* position 0's context address (sigCtx 0 when dc0, else its offset from hl) */
			const qword c0x = si_selb(si_a(cbq, si_rotqbyi(hlq, 14)), c0a, dcm);
			register qword r74 __asm__("$74") = si_il(0);

			__asm__ volatile(
				RC_SIG_ASM
				: [rs] "+r"(rs), [v] "+r"(v), [k] "+r"(k), "+r"(r74), "+r"(r65), "+r"(r76), "+r"(r77),
				  "+r"(r78)
				: [t] "r"(sat), [hh] "r"(hhq), [hl] "r"(hlq), [cb] "r"(cbq), [n0b] "r"(nx0), [n1b] "r"(nx1),
				  [lm] "r"(lm), [ap] "r"(accp), [c0a] "r"(c0a), [dcm] "r"(dcm), [inf] "r"(inf), [tm] "r"(tm),
				  [c0x] "r"(c0x)
				: "$64", "$66", "$67", "$68", "$69", "$70", "$71", "$72", "$73", "$75", "$79", "$80", "$81", "memory");
			E->rs = (vec_uint4)rs;
			E->v = (vec_uint4)v;
			E->k = (vec_uint4)k;
			sig |= si_to_uint(r74);
			E->n_ctx += (uint32_t)top + (uint32_t)!(has_csbf & (si_to_uint(r74) >> 1 == 0));
		}
		}
#else
		o = RC_B3(spe_rotq(cv, top - 3));
		cur = *(const hevc_ctx_t *)(const void *)(cb + o);
		goto *entry;
sig_15:	RC_SIG(15);
sig_14:	RC_SIG(14);
sig_13:	RC_SIG(13);
sig_12:	RC_SIG(12);
sig_11:	RC_SIG(11);
sig_10:	RC_SIG(10);
sig_9:	RC_SIG(9);
sig_8:	RC_SIG(8);
sig_7:	RC_SIG(7);
sig_6:	RC_SIG(6);
sig_5:	RC_SIG(5);
sig_4:	RC_SIG(4);
sig_3:	RC_SIG(3);
sig_2:	RC_SIG(2);
sig_1:	RC_SIG(1);
sig_0:	E->n_ctx += (uint32_t)top;
		sig |= spe_gather8(acc) << 1;                /* (byte 16 - n: position n; the bytes before top's are 0) */
		if (HEVC_UNLIKELY(has_csbf && !sig)) {
			sig = 1;
		} else {
			/* position 0: sigCtx 0 in the first sub-block of a TB larger than 4x4, else its offset in cv */
			hevc_ctx_t *const c0p = dc0 ? &C[sig_base] : (hevc_ctx_t *)(void *)(cb + o);

			cur = dc0 ? C[sig_base] : cur;
			w0 = spe_word0(cur);
			m0q = spe_word0(hevc_cabac_dec_q(E, cur, &nw0, &mm0));
			*c0p = nw0;
			E->n_ctx++;
			sig |= ~(w0 ^ m0q) & 1;
		}
sig_none:
		hevc_cabac_refill_if(E);
#endif
		/* (on the SPU the window holds at least 112 - 16 * 6 = 16 fresh bits here: RC_SIG_ASM's 16 decisions after the
		   top-up) */
		if (HEVC_UNLIKELY(!sig))
			goto sb_next;                            /* only the DC sub-block can be coded without a coefficient */
		{
			const int nsig = __builtin_popcount(sig), n1 = nsig < 8 ? nsig : 8;
#ifdef __SPU__
			/* (ctxSet by a mask: GCC's select of two constants and its address in steps take a dozen instructions) */
			const uint32_t cs = (2u & (0u - (uint32_t)((i != 0) & (cidx == 0)))) + g1prev;
#else
			const int ctx_set = ((i == 0 || cidx > 0) ? 0 : 2) + (int)g1prev;
			hevc_ctx_t *const g = &C[gt1_base + ctx_set * 4];
#endif
			const uint32_t low = sig & (0u - sig);   /* firstSigScanPos */
			const int hidden = hiding & (__builtin_clz(low) - __builtin_clz(sig) > 3);
			const int nsign = nsig - hidden;
			uint32_t x, g1r = 0, gt2 = 0, g1bits, g2bit, sbits, need, amax = 0;
			spe_u8 NEG, BASE;                        /* by byte lane (below): negative, base level */
			/* byte lanes: lane j = scan position 15 - j (fsmb of a position mask gives its lanes, gbb takes them back);
			   a lane's rank: the exclusive prefix count of the significant lanes before it (made here, out of the way
			   of the bins below) */
			const spe_u8 S = spe_maskb(sig), one8 = spe_splat8(1);
			spe_u8 R = spe_shrq(S & one8, 1);

#ifdef __SPU__
			/* (byte lanes whose sums stay below 256 added as halfwords: the SPU has no byte add, GCC's takes four
			   instructions) */
#define RC_ADD8(a, b) ((spe_u8)((spe_u16)(a) + (spe_u16)(b)))
			R = RC_ADD8(R, spe_shrq(R, 1));
			R = RC_ADD8(R, spe_shrq(R, 2));
			R = RC_ADD8(R, spe_shrq(R, 4));
			R = RC_ADD8(R, spe_shrq(R, 8));
			/* (for RC_G1_ASM's tail: the signs it takes, the lanes with a sign) */
			const int n1st = nsign < 8 ? nsign : 8;
			const spe_u8 XM = spe_maskb(sig ^ (low & (0u - (uint32_t)hidden)));   /* (the lanes with a sign) */
			qword rq, rcq;                           /* (the run's range, its reciprocal) */
			void *rem_at;                            /* (the remaining values' block or past it: a hinted jump) */
#undef RC_ADD8
#else
			R += spe_shrq(R, 1);
			R += spe_shrq(R, 2);
			R += spe_shrq(R, 4);
			R += spe_shrq(R, 8);
#endif
			int rice = 0;
			spe_u8 r0 = spe_splat8(0), r1 = spe_splat8(0);
#ifndef __SPU__
			hevc_cabac_byp byp;
#endif

			/* coeff_abs_level_greater1_flag (9.3.4.2.6): greater1Ctx 1, 0 after a 1, else up to 3; ctxSet + 1 when
			   the coded sub-block before had a 1 */
#ifdef __SPU__
			hevc_cabac_need(E, 9 * 6 + 16);          /* (8 greater1 flags, the greater2 flag, 8 signs, 8 left after) */
#else
			hevc_cabac_need(E, 9 * 6);               /* (8 greater1 flags, the greater2 flag) */
#endif
#ifdef __SPU__
			{
				const qword gq = si_from_uint((uint32_t)(uintptr_t)C + ((uint32_t)gt1_base << 4) + (cs << 6));
				/* (n1 = 2: rank 1 jumps to 2 + 6 generic ranks on - the greater2 step right after them) */
				const qword n1q = si_from_int(n1), e1 = si_from_int(-(n1 == 1));   /* ((8 - n1) 176: in the asm) */
				const qword lm = (qword)HEVC_CABAC_W0(0xFF800000u);
				const qword nx0 = si_from_uint((uint32_t)(uintptr_t)HEVC_CABAC_NEXT0Q);
				const qword nx1 = si_from_uint((uint32_t)(uintptr_t)HEVC_CABAC_NEXT1Q);
				/* (the greater2 flag's context: its step at the asm's end, below) */
				const qword g2q = si_from_uint((uint32_t)(uintptr_t)C + ((uint32_t)gt2_base << 4) + (cs << 4));
				/* (the tail's constants in one quadword, loaded: the reciprocal table's base 512 bytes back (indexed by
				   2 R, R = 256 .. 511), the targets of the jump past the greater1 flags (the remaining values, none,
				   more than 8 signs first: by m8)) */
				static void *const rc_g1k[4] __attribute__((aligned(16))) = {
					(void *)((char *)hevc_cabac_rcp - 512), &&rem_go, &&rem_none, &&rem_big
				};
				const qword nsq = si_from_int(n1st), kq = *(const qword *)(const void *)rc_g1k;
				const qword m8 = si_from_int(-(nsign > 8));
				qword rs = (qword)E->rs, v = (qword)E->v, k = (qword)E->k, ndq, g1q, g2o, baseq, negq, tgtq, qrq;

				/* (the asm's tail: the masks need / g1bits / g2bit / BASE as below for the Mac, and the first signs) */
				__asm__ volatile(
					RC_G1_ASM
					: [rs] "+r"(rs), [v] "+r"(v), [k] "+r"(k), [nd] "=&r"(ndq), [g1] "=&r"(g1q), [g2] "=&r"(g2o),
					  [base] "=&r"(baseq), [tgt] "=&r"(tgtq), [rq] "=&r"(rq), [rcq] "=&r"(rcq), [neg] "=&r"(negq),
					  [qr] "=&r"(qrq)
					: [gq] "r"(gq), [n1] "r"(n1q), [e1] "r"(e1), [m8] "r"(m8), [kq] "r"(kq),
					  [lm] "r"(lm), [n0b] "r"(nx0), [n1b] "r"(nx1), [ap] "r"(accp), [g2q] "r"(g2q),
					  [s] "r"((qword)S), [ns] "r"(nsq), [r] "r"((qword)R)
					: "$64", "$65", "$66", "$67", "$68", "$69", "$70", "$71", "$72", "$73", "$74", "$75", "$76",
					  "$77", "$78", "$79", "$80", "$81", "$82", "$83", "$84", "$85", "memory");
				E->rs = (vec_uint4)rs;
				E->v = (vec_uint4)si_sf(qrq, v);     /* (the skip's last step and the signs' mask here: after the asm, */
				                                     /* the time GCC's hint of the jump below needs) */
				E->k = (vec_uint4)k;
				need = si_to_uint(ndq);
				g1bits = si_to_uint(g1q);
				g2bit = si_to_uint(g2o);
				BASE = (spe_u8)baseq;
				NEG = (spe_u8)si_and(negq, (qword)XM);   /* (the first 8 signs) */
				rem_at = (void *)(uintptr_t)si_to_uint(tgtq);   /* (more than 8 signs: first rem_big) */
				(void)g1r;
				(void)gt2;
			}
#else
			{
				const hevc_ctx_t g0f = g[0], g2f = g[2], g3f = g[3];
				hevc_ctx_t gc = g[1], nw;
				vec_uint4 B, f1, any = spe_splat32(0);
				uint32_t gi = 16;

				RC_G1(0);
				if (n1 > 1) {
					gc = spe_sel32(g2f, g0f, B);
					gi = 32u & ~spe_word0(B);
					RC_G1(1);
					if (n1 > 2) {
						gc = spe_sel32(g3f, spe_sel32(nw, g0f, f1), any);
						gi = 48u & ~spe_word0(any);
						RC_G1(2);
						if (n1 > 3) {
							RC_G1N();
							RC_G1(3);
							if (n1 > 4) {
								RC_G1N();
								RC_G1(4);
								if (n1 > 5) {
									RC_G1N();
									RC_G1(5);
									if (n1 > 6) {
										RC_G1N();
										RC_G1(6);
										if (n1 > 7) {
											RC_G1N();
											RC_G1(7);
										}
									}
								}
							}
						}
					}
				}
			}
#endif
			E->n_ctx += (uint32_t)n1;
#ifdef __SPU__
			g1prev = g1bits != 0;
			E->n_ctx += (uint32_t)(g1bits != 0);     /* (the greater2 flag: at RC_G1_ASM's end, undone there without a 1) */
#else
			g1prev = g1r != 0;
			/* coeff_abs_level_greater2_flag (9.3.4.2.7) of lastGreater1ScanPos (the first greater1 position: rank
			   clz(g1r) - 16) */
			{
				/* decoded without a branch when g1r is 0 and undone then (the bin, the engine's words, the context:
				   its new value or the old one stored back) */
				hevc_ctx_t *const c2 = &C[gt2_base + ctx_set];
				const hevc_ctx_t old2 = *c2;
				const vec_uint4 rs2 = E->rs, v2 = E->v, k2 = E->k;
				const uint32_t keep = 0u - (uint32_t)(g1r != 0);
				const vec_uint4 kq = spe_splat32(keep);

				gt2 = hevc_cabac_decision_mu(E, c2) & 1 & keep;
				*c2 = spe_sel32(old2, *c2, kq);
				E->rs = spe_sel32(rs2, E->rs, kq);
				E->v = spe_sel32(v2, E->v, kq);
				E->k = spe_sel32(k2, E->k, kq);
				E->n_ctx -= 1u + keep;               /* (decision_mu counted it: one less when undone) */
			}
			hevc_cabac_refill_if(E);
			hevc_cabac_byp_open(&byp, E);            /* (the range of the signs and remaining values) */
			{
				const spe_u8 gt2m = spe_splat8(0u - gt2);
				spe_u8 F8, G2, N, G1;

				/* the greater1 flag of a lane: byte R of the flags by rank (rank r in bit 15 - r) */
				G1 = spe_shuf(spe_maskb(g1r), spe_splat8(0), R) & S;
				F8 = spe_cgt8u(spe_splat8(8), R) & S; /* the first 8 significant positions (greater1 flags) */
				/* lastGreater1ScanPos: its rank clz(g1r) - 16 (g1r != 0), greater1 there */
				G2 = spe_ceq8(R, spe_splat8(hevc_cabac_clz(g1r) - 16)) & G1;
				/* coeff_abs_level_remaining where the base level 1 + greater1 + greater2 is short of its maximum (3 at
				   lastGreater1ScanPos, else 2, for the first 8; 1 after them) */
				N = (S & ~F8) | (G1 & ~(G2 & ~gt2m));
				need = spe_gather8(N);
				g1bits = spe_gather8(G1);
				g2bit = spe_gather8(G2) & (0u - gt2);
				BASE = (S & one8) + (G1 & one8) + (G2 & gt2m & one8);
			}
#endif
			/* coeff_sign_flag (bypass), from the highest position down, without firstSigScanPos when hidden: the k-th
			   sign of the run belongs to the k-th of these positions from the top. In the lanes (from position 15
			   down: L1 lanes 0 .. 7, then L0 lanes 0 .. 7) a position's rank is the exclusive prefix count of the
			   significant lanes before it (firstSigScanPos, the lowest, changes no rank); the run shifted left by the
			   rank has the position's sign in bit 15, the greater1 flags by rank the position's flag. */
#ifdef __SPU__
			/* (RC_G1_ASM took the first min(nsign, 8): their bins from bit 15 down, the later bins below them fall in
			   lanes x leaves out; more than 8 signs: the window filled up, the rest) */
			E->n_byp += (uint32_t)n1st;
			if (0) {
rem_big:
				/* more than 8 signs (rem_at's third target, out of the way): the asm took 8; the window filled up,
				   the rest - their lanes from q2's bins (the asm's lanes of ranks 8 on are 0) */
				__asm__ volatile(RC_SAFE_HINTS);
				{
					qword q2;

					hevc_cabac_refill(E);
					q2 = hevc_cabac_peek8q(E, rq, rcq);
					hevc_cabac_skipq_nr(E, rq, q2, si_from_int(nsign - 8));
					NEG |= spe_shuf(spe_maskb(si_to_uint(q2)), spe_splat8(0), R) & XM;
				}
				goto rem_go;                         /* (more than 8 signs: positions past the 8th - remaining values) */
			}
#else
			sbits = hevc_cabac_bypass_n16b(E, &byp, nsign) << (16 - nsign);   /* (nsign >= 1): first sign in bit 15 */
			x = sig ^ (low & (0u - (uint32_t)hidden));
			/* the sign of a lane: byte R of the run's mask (rank r in bit 15 - r) */
			NEG = spe_shuf(spe_maskb(sbits), spe_splat8(0), R) & spe_maskb(x);
#endif
			/* coeff_abs_level_remaining: cRiceParam = Min(cLastRiceParam + (cLastAbsLevel > 3 * (1 << cLastRiceParam)),
			   4) */
#ifdef __SPU__
#define RC_PEEK()     si_to_uint(hevc_cabac_peek8q(E, rq, rcq))
#define RC_SKIP(q, n) hevc_cabac_skipq(E, rq, si_from_uint(q), si_from_int((int)(n)))
#else
#define RC_PEEK()     hevc_cabac_peek8b(E, &byp)
#define RC_SKIP(q, n) hevc_cabac_skipb(E, &byp, (q), (int)(n))
#endif
			/* in decoding order, one value from one look at 8 bins: the bins it takes (a prefix below 4 ones with its 0
			   and the cRiceParam (<= 4) suffix bins are at most 8 bins; 4 ones: an escape, the rest bin by bin), the
			   value and the step of cRiceParam from rc_rem. A value goes into the halfword lane of its position. */
#ifdef __SPU__
			goto *rem_at;
rem_go:
			/* (a branch, never taken, at each target of the hinted jump: GCC marks no computed goto's target for its
			   -msafe-hints rule, see RC_SAFE_HINTS) */
			__asm__ volatile(RC_SAFE_HINTS);
			{
				/* RC_REM_ASM for at most 12 positions at a time after a top-up of the window (the highest first, the
				   lower ones in the next round); an escape here, then the round goes on from the next position */
				const qword rch = si_shli(rcq, 16), m3 = si_il(3), c16 = si_il(16), baseq = (qword)BASE;
				const qword rrb = si_from_uint((uint32_t)(uintptr_t)rc_rr);
				const qword pb = si_from_uint((uint32_t)(uintptr_t)rc_pr + 64 * 31);
				qword r0q = (qword)r0, r1q = (qword)r1;
				uint32_t xr = need;

				{
rem_round:;
					uint32_t xa = xr, nv = (uint32_t)__builtin_popcount(xa);
					qword v, xq, idx, nb = si_il(0), st, lp, ex, slq, esq;

					if (HEVC_UNLIKELY(nv > 12)) {
						for (uint32_t d = nv - 12; d; d--)
							xa &= xa - 1;
						nv = 12;
					}
					/* (up to 8 bins a value, 8 to look at, 8 more for an escape in the asm) */
					hevc_cabac_need(E, 8 * nv + 16);
					xr ^= xa;
					v = (qword)E->v;
					xq = si_from_uint(xa);
					idx = si_from_uint(16u * (uint32_t)rice);
					/* (the slack: fresh bits beyond the round's 8 a value and 8 to look, for the asm's escapes) */
					slq = si_sf(si_from_uint(8 * nv + 8), (qword)E->k);
					__asm__ volatile(
						RC_REM_ASM
						: [v] "+r"(v), [x] "+r"(xq), [idx] "+r"(idx), [r0] "+r"(r0q), [r1] "+r"(r1q), [nb] "+r"(nb),
						  [st] "=&r"(st), [lp] "=&r"(lp), [ex] "=&r"(ex), [sl] "+r"(slq), [es] "=&r"(esq)
						: [rch] "r"(rch), [rr] "r"(rq), [m3] "r"(m3), [c16] "r"(c16), [rrb] "r"(rrb), [pb] "r"(pb),
						  [base] "r"(baseq)
						: "$64", "$65", "$66", "$67", "$68", "$69", "$70", "$71", "$72", "$73", "$74", "$75", "$76",
						  "$77", "$78", "$79", "$80", "$81", "$82", "$83", "$84", "$85", "memory");
					E->v = (vec_uint4)v;
					E->k = E->k - spe_splat32(si_to_uint(nb));
					E->n_byp += si_to_uint(nb);
					rice = (int)(si_to_uint(idx) >> 4);
					/* (one test on the common way, which falls through: an escape, or values left for another round) */
					if (HEVC_UNLIKELY(si_to_uint(st) | xr)) {
					if (si_to_uint(st)) {
						/* an escape (4 ones) at the highest position left: the rest bin by bin */
						const int m = 31 - __builtin_clz(xa = si_to_uint(xq));
						const uint32_t q = RC_PEEK(), g = ((g1bits >> m) & 1) + ((g2bit >> m) & 1);
						int32_t rem;
						uint32_t a;

						RC_SKIP(q, 4);
						rem = rc_escape_q(E, rq, rcq, rice);
						if (HEVC_UNLIKELY(rem < 0 || rem > 32768))
							return FAIL("coeff_abs_level_remaining too long (CTB %d, TB %dx%d at %d,%d)", s->ctb_addr,
							            1 << log2, 1 << log2, x0, y0);
						a = 1 + g + (uint32_t)rem;
						rice += (a > (3u << rice)) & (rice < 4);
						amax = a > amax ? a : amax;
						{
							const qword vw = si_from_uint((uint32_t)rem);

							r0q = si_shufb(r0q, vw, (qword)rc_ins[m][0]);
							r1q = si_shufb(r1q, vw, (qword)rc_ins[m][1]);
						}
						xr |= xa ^ (1u << m);
					}
					/* (another round after an escape or for more than 12 values) */
					if (xr)
						goto rem_round;
					}
				}
				r0 = (spe_u8)r0q;
				r1 = (spe_u8)r1q;
			}
rem_none:
			__asm__ volatile(RC_SAFE_HINTS);
#else
			x = need;
			if (x) do {
				const int m = 31 - __builtin_clz(x);
				const uint32_t q = RC_PEEK();
				const uint32_t e = rc_rem[rice][q];
				const uint32_t g = ((g1bits >> m) & 1) + ((g2bit >> m) & 1);   /* (the base level - 1) */

				x ^= 1u << m;
				if (HEVC_LIKELY(!(e & 0x8000))) {
					const spe_u8 vw = spe_u8_of32(spe_promote32(e & 255));

					r0 = spe_shuf(r0, vw, rc_ins[m][0]);
					r1 = spe_shuf(r1, vw, rc_ins[m][1]);
					rice += (int)((e >> (12 + g)) & 1);
					RC_SKIP(q, (e >> 8) & 15);
				} else {
					/* an escape: the rest bin by bin */
					int32_t rem;
					uint32_t a;

					RC_SKIP(q, 4);
					rem = coeff_abs_level_escape(E, rice);
					if (HEVC_UNLIKELY(rem < 0 || rem > 32768))
						return FAIL("coeff_abs_level_remaining too long (CTB %d, TB %dx%d at %d,%d)", s->ctb_addr,
						            1 << log2, 1 << log2, x0, y0);
					a = 1 + g + (uint32_t)rem;
					rice += (a > (3u << rice)) & (rice < 4);
					amax = a > amax ? a : amax;
					{
						const spe_u8 vw = spe_u8_of32(spe_promote32((uint32_t)rem));

						r0 = spe_shuf(r0, vw, rc_ins[m][0]);
						r1 = spe_shuf(r1, vw, rc_ins[m][1]);
					}
				}
			} while (x);
#endif
#undef RC_PEEK
#undef RC_SKIP
#ifndef __SPU__                                  /* (the SPU's: before the next coded sub-block's sig_coeff_flags) */
			/* the window filled up for the next sub-block (out of the way of its bins: the levels below take no bin) */
			hevc_cabac_refill(E);
#endif
			/* the levels: the byte lanes 0 .. 7 to the halfword lanes L1, 8 .. 15 to L0 */
#ifdef __SPU__
			{
				/* (in qwords throughout: a scalar view costs GCC a copy at each change of view, and this block is bound
				   by the even pipe, where those copies go) */
				const qword h1 = (qword)(spe_u8){ 0x80, 0, 0x80, 1, 0x80, 2, 0x80, 3, 0x80, 4, 0x80, 5, 0x80, 6, 0x80, 7 };
				const qword h0 = (qword)(spe_u8){ 0x80, 8, 0x80, 9, 0x80, 10, 0x80, 11, 0x80, 12, 0x80, 13, 0x80, 14, 0x80, 15 };
				const qword d1 = (qword)(spe_u8){ 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7 };
				const qword d0 = (qword)(spe_u8){ 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13, 14, 14, 15, 15 };
				const qword bq = (qword)BASE, ngq = (qword)NEG, sq = (qword)S;

				(void)zero16;                        /* (the portable code's) */
				const qword a0 = si_ah(si_shufb(bq, bq, h0), (qword)r0), a1 = si_ah(si_shufb(bq, bq, h1), (qword)r1);
				const qword na0 = si_sfhi(a0, 0), na1 = si_sfhi(a1, 0);
				/* the signs of the run (lanes), the lanes of firstSigScanPos when its sign is hidden */
				const qword neg1 = si_shufb(ngq, ngq, d1), neg0 = si_shufb(ngq, ngq, d0);
				const qword hmq = (qword)spe_maskb(low & (0u - (uint32_t)hidden));
				const qword hm1 = si_shufb(hmq, hmq, d1), hm0 = si_shufb(hmq, hmq, d0);
				/* the record's significance masks (raster bit y * 4 + x) from the significance alone, by the levels'
				   shuffle: they need no level */
				const qword s1 = si_shufb(sq, sq, d1), s0 = si_shufb(sq, sq, d0);
				const qword m0q = si_gbh(si_shufb(s0, s1, (qword)rc_perm[scan][0]));
				const qword m1q = si_gbh(si_shufb(s0, s1, (qword)rc_perm[scan][1]));
				/* sign data hiding: sumAbsLevel odd - firstSigScanPos negative (the parity of the lanes' low bits); the
				   levels with and without that sign made beside it, the parity picks them last */
				const qword pm = si_fsmh(si_sfi(si_andi(si_cntb(si_gbh(si_xor(a0, a1))), 1), 0));
				const qword lp0 = si_selb(a0, na0, neg0), lh0 = si_selb(a0, na0, si_or(neg0, hm0));
				const qword lp1 = si_selb(a1, na1, neg1), lh1 = si_selb(a1, na1, si_or(neg1, hm1));
				qword l0, l1;

				/* TransCoeffLevel in CoeffMinY .. CoeffMaxY = -32768 .. 32767 (7.4.9.11) */
				if (HEVC_UNLIKELY(amax > 32767)) {
					const uint32_t neg = spe_gather16((spe_u16)si_selb(neg1, si_or(neg1, hm1), pm)) << 8 |
					                     spe_gather16((spe_u16)si_selb(neg0, si_or(neg0, hm0), pm));   /* (bit m: position m) */

					for (x = need; x; x &= x - 1) {
						const int m = __builtin_ctz(x);
						/* (halfword 7 - m of a0, or 15 - m of a1, into bytes 2, 3: no indexed vector, no spill) */
						const int a = (int)(spe_word_at((spe_u32)(m < 8 ? a0 : a1), 2 * (m < 8 ? 7 - m : 15 - m) - 2) &
						                    0xFFFFu);
						const int v = (neg >> m & 1) ? -a : a;

						if (v < -32768 || v > 32767)
							return FAIL("coefficient level %d out of the 16-bit range (CTB %d)", v, s->ctb_addr);
					}
				}
				l0 = si_selb(lp0, lh0, pm);
				l1 = si_selb(lp1, lh1, pm);
				{
					/* the coded sub-block: position, significance mask (raster bit y * 4 + x), levels by ascending bit
					   (the header's bytes by two shuffles from their words' byte 3; the levels packed by the composed
					   control rc_perm then rc_pack; the three pieces as rq_put's, the offset kept negated in every word
					   (no = -o): the rotate and the mask (rotqmby of ones) by it, a crossing by one compare) */
					const qword hp1 = (qword)(spe_u8){ 3, 0x13, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80,
					                                   0x80, 0x80, 0x80, 0x80 };
					const qword hp2 = (qword)(spe_u8){ 0, 1, 0x13, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80,
					                                   0x80, 0x80, 0x80, 0x80 };
					const qword hq = si_shufb(si_shufb(si_from_uint((uint32_t)(ys << 3 | xs)), m1q, hp1), m0q, hp2);
					const qword pk = si_from_ptr(rc_pack);
					const qword p0 = si_shufb(l0, l1, si_shufb((qword)rc_perm[scan][0], (qword)rc_perm[scan][0],
					                                           si_lqx(pk, si_shli(m0q, 4))));
					const qword p1 = si_shufb(l0, l1, si_shufb((qword)rc_perm[scan][1], (qword)rc_perm[scan][1],
					                                           si_lqx(pk, si_shli(m1q, 4))));
					/* (word 0 in every word: the pieces' sizes 2 c and the negated offset; the block's constants loaded
					   - volatile: the odd pipe's loads, where GCC would make them on the even one, this block's bound) */
					const qword splw = *(volatile const qword *)(const void *)&rc_lk[0];
					const qword c0q = si_cntb(m0q), c1q = si_cntb(m1q);
					const qword n0 = si_shufb(si_a(c0q, c0q), c0q, splw), n1 = si_shufb(si_a(c1q, c1q), c1q, splw);
					const qword ones = *(volatile const qword *)(const void *)&rc_lk[1];
					const qword c16q = *(volatile const qword *)(const void *)&rc_lk[2];
					qword no = si_shufb(si_sfi(si_from_uint(q.o), 0), ones, splw), acc = (qword)q.acc;
					spe_u8 *qp = q.qp;
#define RC_PUTN(v_, n_) do { \
						const qword r_ = si_rotqby((v_), no), a1_ = si_selb(acc, r_, si_rotqmby(ones, no)); \
						const qword ne_ = si_sf((n_), no), keep_ = si_cgti(ne_, -16), x_ = si_andc(c16q, keep_); \
						\
						*(qword *)(void *)qp = a1_; \
						acc = si_selb(r_, a1_, keep_); \
						qp = (spe_u8 *)(void *)((uint8_t *)qp + si_to_uint(x_)); \
						no = si_a(ne_, x_); \
					} while (0)
					RC_PUTN(hq, *(volatile const qword *)(const void *)&rc_lk[3]);
					RC_PUTN(p0, n0);
					RC_PUTN(p1, n1);
#undef RC_PUTN
					q.o = 0u - si_to_uint(no);
					q.acc = (spe_u8)acc;
					q.qp = qp;
				}
			}
#else
			{
				const spe_u8 h1 = { 0x80, 0, 0x80, 1, 0x80, 2, 0x80, 3, 0x80, 4, 0x80, 5, 0x80, 6, 0x80, 7 };
				const spe_u8 h0 = { 0x80, 8, 0x80, 9, 0x80, 10, 0x80, 11, 0x80, 12, 0x80, 13, 0x80, 14, 0x80, 15 };
				const spe_u8 d1 = { 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7 };
				const spe_u8 d0 = { 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13, 14, 14, 15, 15 };
				const spe_u16 a0 = spe_u16_of8(spe_shuf(BASE, BASE, h0)) + spe_u16_of8(r0);
				const spe_u16 a1 = spe_u16_of8(spe_shuf(BASE, BASE, h1)) + spe_u16_of8(r1);
				/* the signs of the run (lanes), the lanes of firstSigScanPos when its sign is hidden */
				const spe_u16 neg1 = spe_u16_of8(spe_shuf(NEG, NEG, d1)), neg0 = spe_u16_of8(spe_shuf(NEG, NEG, d0));
				const spe_u8 HM = spe_maskb(low & (0u - (uint32_t)hidden));
				const spe_u16 hm1 = spe_u16_of8(spe_shuf(HM, HM, d1)), hm0 = spe_u16_of8(spe_shuf(HM, HM, d0));
				/* the record's significance masks (raster bit y * 4 + x) from the significance alone, by the levels'
				   shuffle: they need no level */
				const spe_u8 S1 = spe_shuf(S, S, d1), S0 = spe_shuf(S, S, d0);
				const uint32_t m0 = spe_gather16(spe_u16_of8(spe_shuf(S0, S1, rc_perm[scan][0])));
				const uint32_t m1 = spe_gather16(spe_u16_of8(spe_shuf(S0, S1, rc_perm[scan][1])));
				/* sign data hiding: sumAbsLevel odd - firstSigScanPos negative (the parity of the lanes' low bits) */
				const spe_u16 pm = spe_splat16(0u - ((uint32_t)__builtin_popcount(spe_gather16(a0 ^ a1)) & 1));
				const spe_u16 n1 = neg1 | (hm1 & pm), n0 = neg0 | (hm0 & pm);
				spe_u8 l0, l1, R0, R1;

				/* TransCoeffLevel in CoeffMinY .. CoeffMaxY = -32768 .. 32767 (7.4.9.11) */
				if (HEVC_UNLIKELY(amax > 32767)) {
					const uint32_t neg = spe_gather16(n1) << 8 | spe_gather16(n0);   /* (bit m: position m) */

					for (x = need; x; x &= x - 1) {
						const int m = __builtin_ctz(x);
						const int a = (int)(m < 8 ? a0[7 - m] : a1[15 - m]);
						const int v = (neg >> m & 1) ? -a : a;

						if (v < -32768 || v > 32767)
							return FAIL("coefficient level %d out of the 16-bit range (CTB %d)", v, s->ctb_addr);
					}
				}
				l0 = spe_u8_of16(spe_sel16(a0, zero16 - a0, n0));
				l1 = spe_u8_of16(spe_sel16(a1, zero16 - a1, n1));
				R0 = spe_shuf(l0, l1, rc_perm[scan][0]);
				R1 = spe_shuf(l0, l1, rc_perm[scan][1]);
				/* the coded sub-block: position, significance mask (raster bit y * 4 + x), levels by ascending bit */
				rq_put(&q, spe_u8_of32(spe_promote32((uint32_t)(ys << 3 | xs) << 24 | m1 << 16 | m0 << 8)), 3);
				rq_put(&q, spe_shuf(R0, R0, rc_pack[m0]), 2 * (uint32_t)__builtin_popcount(m0));
				rq_put(&q, spe_shuf(R1, R1, rc_pack[m1]), 2 * (uint32_t)__builtin_popcount(m1));
			}
#endif
			n_out++;
		}
sb_next:
		if (HEVC_UNLIKELY(i == 0))
			break;
		i--;
		/* the next sub-block (of a TB larger than 4x4): its position, its right and lower neighbours' coded flags (csq
		   rows ys, ys + 1 in bytes 2, 3 of the word), its contexts; its first position 15 */
#ifdef __SPU__
		xs = (int)(nsb & 15);
		ys = (int)(nsb >> 4);
		nsb = sbscan[i - (i != 0)];
#else
		xs = sbscan[i] & 15;
		ys = sbscan[i] >> 4;
#endif
		{
			const uint32_t w = spe_word0(spe_u32_of8(spe_rotq(csq, ys - 2)));

			right = (w >> (9 + xs)) & 1;
			below = (w >> xs) & 1;
		}
		cv = pat[right | below << 1];
		cb = i ? cb3 : cb0;
		dc0 = i == 0;
		has_csbf = i > 0;
#ifdef __SPU__
		/* (its context and ix now: the window takes no bin before its decision) */
		csa = &C[csbf_base + (int)(right | below)];
		csx = (qword)*csa;
		csi = si_andi(si_rotmi((qword)E->rs, -27), 12);
#endif
		RC_SB_SPU();
		top = 15;
		RC_ENTRY(15);
		sig = 0;
#ifdef __SPU__
		sof = 0;
		stm = 0x7FFF;
		so77 = si_rotqbyi(hhq, 12);                  /* (top 15: cnt 28, hh) */
		so76 = si_rotqbyi(hhq, 10);
#endif
	}
	}
#undef RC_SB_SPU
#undef RC_ENTRY
#undef RC_CV4
	{
		const uint8_t *const we = rq_close(&q);

		*nsb_at = (uint8_t)n_out;
#ifdef __SPU__
		{
			/* the engine back as five whole quadwords (no read-modify-write: the struct's last eight bytes are its
			   padding) */
			spe_u32 *const cw = (spe_u32 *)(void *)&s->cab;

			_Static_assert(offsetof(pst, cab) == 0 && offsetof(hevc_cabac, pos) == 48 &&
			               offsetof(hevc_cabac, lim) == 52 && offsetof(hevc_cabac, end) == 56 &&
			               offsetof(hevc_cabac, n_ctx) == 60 && offsetof(hevc_cabac, n_byp) == 64 &&
			               offsetof(hevc_cabac, n_term) == 68 && offsetof(hevc_cabac, n_sb) == 72 &&
			               sizeof(hevc_cabac) == 80, "hevc_cabac: 5 quadwords");
			cw[0] = e_.rs;
			cw[1] = e_.v;
			cw[2] = e_.k;
			/* (words joined by shuffles of two constant patterns, not by four cwd masks) */
			const spe_u8 p01 = { 0, 1, 2, 3, 16, 17, 18, 19, 0, 1, 2, 3, 16, 17, 18, 19 };
			const spe_u8 p0145 = { 0, 1, 2, 3, 4, 5, 6, 7, 16, 17, 18, 19, 20, 21, 22, 23 };
			const spe_u8 a = spe_shuf(spe_u8_of32(spe_promote32(e_.pos)), spe_u8_of32(spe_promote32(e_.lim)), p01);
			const spe_u8 b = spe_shuf(spe_u8_of32(spe_promote32(e_.end)), spe_u8_of32(spe_promote32(e_.n_ctx)), p01);

			cw[3] = spe_u32_of8(spe_shuf(a, b, p0145));
			/* (the coded sub-blocks counted in the engine's n_sb, its quadword stored anyway: no read-modify-write of
			   s->coded_sb) */
			const spe_u8 c = spe_shuf(spe_u8_of32(spe_promote32(e_.n_byp)), spe_u8_of32(spe_promote32(e_.n_term)), p01);

			cw[4] = spe_u32_of8(spe_shuf(c, spe_u8_of32(spe_promote32(e_.n_sb + ((uint32_t)n_out & 255))), p0145));
		}
#else
		ENGINE_SAVE(s);
		s->coded_sb += (uint32_t)n_out & 255;
#endif
		return (int)((uint32_t)(we - wp) << 1) | n_out >> 8;
	}
}
#undef RC_SIG
#undef RC_G1
#undef RC_G1N
#endif /* HEVC_SPU */

/* ---- transform tree (7.3.8.8, 7.3.8.10, 7.3.8.12) -------------------------------------------------------------------- */
#ifndef HEVC_SPU                                 /* (the SPU's: ctu_tree_spu below) */
static int transform_unit(pst *s, cu_t *cu, int x0, int y0, int xb, int yb, int log2, int blk, int cbf_l, int cbf_cb,
                          int cbf_cr)
{
	/* 4:2:0, log2TrafoSize 2: the chroma of the 8x8 parent sits in blkIdx 3 (hevc_rec.h) */
	const int rec_cb = (log2 > 2 || blk == 3) ? cbf_cb : 0, rec_cr = (log2 > 2 || blk == 3) ? cbf_cr : 0;
	int ts_y = 0, ts_cb = 0, ts_cr = 0, r;
	rec_at at;

	RW_U8(s, (unsigned)(((x0 - s->x_ctb) >> 2) << 4 | ((y0 - s->y_ctb) >> 2)));
	at = RW_AT(s);
	RW_U8(s, 0);                                     /* patched below */
	hevc_nb_f4_or(s->nb, x0, y0, 1 << log2, 1 << log2, cbf_l ? HEVC_F4_CBF : 0, HEVC_F4_TU_L, HEVC_F4_TU_T);
	/* cbfChroma: for log2TrafoSize 2 the parent's chroma cbfs (inferred, 7.4.9.8) count in all four TUs */
	if (cbf_l || cbf_cb || cbf_cr) {
		if (s->prm->cu_qp_delta && !s->is_cu_qp_delta_coded) {
			/* cu_qp_delta_abs (9.3.3.10): prefix TR cMax 5 (ctxInc 0, then 1), suffix EG0; sign bypass */
			int v = 0;
			ENGINE_LOCAL(s);

			while (v < 5 && DEC(HEVC_CTX_QP_DELTA + (v ? 1 : 0)))
				v++;
			if (v == 5) {
				const int32_t sfx = exp_golomb(E, 0, 16);

				if (sfx < 0 || sfx > 64)
					return FAIL("cu_qp_delta_abs out of range (CTB %d)", s->ctb_addr);
				v += sfx;
			}
			if (v && BYP())
				v = -v;
			ENGINE_SAVE(s);
			/* CuQpDeltaVal in -(26 + QpBdOffsetY / 2) .. +(25 + QpBdOffsetY / 2) */
			if (v < -26 || v > 25)
				return FAIL("CuQpDeltaVal %d out of range (CTB %d)", v, s->ctb_addr);
			s->is_cu_qp_delta_coded = 1;
			s->cu_qp_delta_val = v;
		}
		if (cbf_l && (r = residual_coding(s, cu, x0, y0, log2, 0, &ts_y)) < 0)
			return r;
		if (log2 > 2) {
			if (cbf_cb && (r = residual_coding(s, cu, x0, y0, log2 - 1, 1, &ts_cb)) < 0)
				return r;
			if (cbf_cr && (r = residual_coding(s, cu, x0, y0, log2 - 1, 2, &ts_cr)) < 0)
				return r;
		} else if (blk == 3) {
			if (cbf_cb && (r = residual_coding(s, cu, xb, yb, 2, 1, &ts_cb)) < 0)
				return r;
			if (cbf_cr && (r = residual_coding(s, cu, xb, yb, 2, 2, &ts_cr)) < 0)
				return r;
		}
	}
	RW_PUT8(s, at, (unsigned)((log2 - 2) << 6 | cbf_l << 5 | rec_cb << 4 | rec_cr << 3 | ts_y << 2 | ts_cb << 1 | ts_cr));
	cu->n_tu++;
	s->tus++;
	return 0;
}

/* pcb / pcr: cbf_cb / cbf_cr of the parent node (trafoDepth - 1); ignored at trafoDepth 0 */
static int transform_tree(pst *s, cu_t *cu, int x0, int y0, int xb, int yb, int log2, int depth, int blk, int pcb,
                          int pcr)
{
	const hevc_eprm *prm = s->prm;
	int split, cbf_cb, cbf_cr;
	ENGINE_LOCAL(s);

	if (log2 <= prm->log2_max_tb && log2 > prm->log2_min_tb && depth < cu->max_trafo_depth &&
	    !(cu->intra_split && depth == 0)) {
		split = DEC(HEVC_CTX_SPLIT_TU + 5 - log2);
	} else {
		/* inferred (7.4.9.8): interSplitFlag = max_transform_hierarchy_depth_inter == 0 && MODE_INTER &&
		   PartMode != PART_2Nx2N && trafoDepth == 0 */
		const int inter_split = prm->max_th_depth_inter == 0 && cu->pred == HEVC_PRED_INTER &&
		                        cu->part != HEVC_PART_2Nx2N && depth == 0;

		split = log2 > prm->log2_max_tb || (cu->intra_split && depth == 0) || inter_split;
	}
	if (log2 > 2) {
		cbf_cb = (depth == 0 || pcb) ? DEC(HEVC_CTX_CBF_CHROMA + depth) : 0;
		cbf_cr = (depth == 0 || pcr) ? DEC(HEVC_CTX_CBF_CHROMA + depth) : 0;
	} else {
		cbf_cb = pcb;                                /* 4:2:0, log2TrafoSize 2: cbf_cb[xBase][yBase][trafoDepth - 1] */
		cbf_cr = pcr;
	}
	if (split) {
		const int h = 1 << (log2 - 1);
		int r;

		ENGINE_SAVE(s);
		if ((r = transform_tree(s, cu, x0, y0, x0, y0, log2 - 1, depth + 1, 0, cbf_cb, cbf_cr)) < 0 ||
		    (r = transform_tree(s, cu, x0 + h, y0, x0, y0, log2 - 1, depth + 1, 1, cbf_cb, cbf_cr)) < 0 ||
		    (r = transform_tree(s, cu, x0, y0 + h, x0, y0, log2 - 1, depth + 1, 2, cbf_cb, cbf_cr)) < 0 ||
		    (r = transform_tree(s, cu, x0 + h, y0 + h, x0, y0, log2 - 1, depth + 1, 3, cbf_cb, cbf_cr)) < 0)
			return r;
		return 0;
	} else {
		int cbf_l = 1;                               /* inferred 1 when not present */

		if (cu->pred == HEVC_PRED_INTRA || depth != 0 || cbf_cb || cbf_cr)
			cbf_l = DEC(HEVC_CTX_CBF_LUMA + (depth == 0 ? 1 : 0));
		ENGINE_SAVE(s);
		return transform_unit(s, cu, x0, y0, xb, yb, log2, blk, cbf_l, cbf_cb, cbf_cr);
	}
}
#endif

/* ---- prediction unit (7.3.8.6, 7.3.8.9, 8.5.3.2.1) -------------------------------------------------------------------- */
static inline int mvd_coding(const pst *s, hevc_cabac *E, int mvd[2])
{
	hevc_ctx_t *const C = s->ctx;
	int gt0[2], gt1[2] = { 0, 0 };

	gt0[0] = DEC(HEVC_CTX_MVD_GT0);
	gt0[1] = DEC(HEVC_CTX_MVD_GT0);
	if (gt0[0])
		gt1[0] = DEC(HEVC_CTX_MVD_GT1);
	if (gt0[1])
		gt1[1] = DEC(HEVC_CTX_MVD_GT1);
	for (int c = 0; c < 2; c++) {
		int32_t a = 0;

		if (gt0[c]) {
			a = 1;
			if (gt1[c]) {                            /* abs_mvd_minus2: EG1 */
				const int32_t m2 = exp_golomb(E, 1, 20);

				if (m2 < 0 || m2 > 32766)
					return FAIL("abs_mvd_minus2 out of range (CTB %d)", s->ctb_addr);
				a = m2 + 2;
			}
			if (BYP())                               /* mvd_sign_flag */
				a = -a;
			else if (a > 32767)                      /* MvdLX in -2^15 .. 2^15 - 1 (7.4.9.9) */
				return FAIL("mvd %d out of range (CTB %d)", (int)a, s->ctb_addr);
		}
		mvd[c] = (int)a;
	}
	return 0;
}

#ifdef HEVC_SPU
#define CQ_INLINE static inline __attribute__((always_inline))

/* scalar masks (all ones where true) and the select (bits of m set: b's, else a's), one instruction each on the SPU
   (ceq, cgt, clgt: GCC's flag value is all ones; selb). Plain C on scalars: spe_simd.h's spe_sel / spe_ltu go through
   spu_promote / spu_extract, and GCC copies (ori) every value it uses both as a scalar and in such a quadword. */
CQ_INLINE uint32_t cq_eqm(uint32_t a, uint32_t b)
{
	return 0u - (uint32_t)(a == b);
}

CQ_INLINE uint32_t cq_gtm(int32_t a, int32_t b)                /* signed a > b */
{
	return 0u - (uint32_t)(a > b);
}

CQ_INLINE uint32_t cq_ltu(uint32_t a, uint32_t b)              /* unsigned a < b */
{
	return 0u - (uint32_t)(a < b);
}

#ifdef __SPU__
CQ_INLINE uint32_t cq_sel(uint32_t a, uint32_t b, uint32_t m)
{
	uint32_t r;

	/* (selb with its latency known to GCC's scheduler: a quadword select on the preferred slot) */
	r = spu_extract(spu_sel(spu_promote(a, 0), spu_promote(b, 0), spu_promote(m, 0)), 0);
	return r;
}
#else
CQ_INLINE uint32_t cq_sel(uint32_t a, uint32_t b, uint32_t m)
{
	return (a & ~m) | (b & m);
}
#endif
#endif

#ifdef HEVC_SPU
/* The coding quadtree's decisions in runs without the refill after each (hevc_cabac_decision_mu): a run of at most D
   decisions with nothing else that reads bits starts with NEED(6 D + 8) - a decision takes at most 6 bits - so that
   the engine holds its 8 bits between syntax elements again after the run (for the bypass bins, terminate, the
   refilling decisions and the calls that follow) */
#define DECN(ci)         ((int)(hevc_cabac_decision_mu(E, &C[ci]) & 1))
#define NEED(n)          hevc_cabac_need(E, (n))

/* exp_golomb on the parser's copy of the engine through s->cab: the copy's address stays in the inlined code, so
   that GCC keeps it in registers (an address passed to a call would give it a home in memory, written before and read
   after every call) */
static inline __attribute__((always_inline)) int32_t cq_exp_golomb(pst *s, hevc_cabac *E, int k, int max_prefix)
{
	int32_t v;

	s->cab = *E;
	v = exp_golomb(&s->cab, k, max_prefix);
	*E = s->cab;
	return v;
}

/* mvd_coding on the SPU. After the four context-coded flags every bin of the two components is bypass: per component
   (abs_mvd_greater0_flag g, abs_mvd_greater1_flag h) abs_mvd_minus2 when h (EG1: a prefix of p ones and a zero, p + 1
   suffix bits), the sign when g - read from one look at 8 bins and skipped at once when they hold them (h with p <= 2:
   2 p + 3 bins; h = 0: g bins), as selects, else (a longer prefix) bin by bin as above */
#define MVD_COMP_SPU(g_, h_, out_) do { \
	const uint32_t q_ = hevc_cabac_peek8(E); \
	const uint32_t p_ = hevc_cabac_clz(~q_ << 24);     /* the prefix's ones among the 8 (8: all) */ \
	if (__builtin_expect((h_) & (p_ > 2), 0)) { \
		const int32_t m2_ = cq_exp_golomb(s, E, 1, 20); \
		int32_t a_; \
		if (m2_ < 0 || m2_ > 32766) \
			return FAIL("abs_mvd_minus2 out of range (CTB %d)", s->ctb_addr); \
		a_ = m2_ + 2; \
		if (BYP()) \
			a_ = -a_; \
		else if (a_ > 32767)                         /* MvdLX in -2^15 .. 2^15 - 1 (7.4.9.9) */ \
			return FAIL("mvd %d out of range (CTB %d)", (int)a_, s->ctb_addr); \
		(out_) = (int)a_; \
	} else { \
		/* h: abs_mvd_minus2 + 2 = 2^(p + 1) + the suffix, the sign the bin after it; else g, the sign */ \
		const uint32_t hm_ = 0u - (uint32_t)(h_), pp_ = cq_sel(p_, 2, cq_ltu(2, p_)); \
		const uint32_t n_ = cq_sel((uint32_t)(g_), 2 * pp_ + 3, hm_); \
		const uint32_t a_ = cq_sel((uint32_t)(g_), (2u << pp_) + ((q_ >> (6 - 2 * pp_)) & ((2u << pp_) - 1)), hm_); \
		const uint32_t ng_ = 0u - ((q_ >> (8 - n_)) & 1);   /* (n 0: q >> 8 is 0) */ \
		(out_) = (int)((a_ ^ ng_) - ng_); \
		hevc_cabac_skip(E, q_, (int)n_); \
	} \
	} while (0)

static inline __attribute__((always_inline)) int mvd_coding_spu(pst *s, hevc_cabac *E, int mvd[2])
{
	hevc_ctx_t *const C = s->ctx;
	uint32_t g0, g1, h0 = 0, h1 = 0;

	NEED(4 * 6 + 8);                                 /* (the four flags, then the peek's 8 bins) */
	g0 = (uint32_t)DECN(HEVC_CTX_MVD_GT0);
	g1 = (uint32_t)DECN(HEVC_CTX_MVD_GT0);
	if (__builtin_expect(g0, 1))
		h0 = (uint32_t)DECN(HEVC_CTX_MVD_GT1);
	if (__builtin_expect(g1, 1))
		h1 = (uint32_t)DECN(HEVC_CTX_MVD_GT1);
	MVD_COMP_SPU(g0, h0, mvd[0]);
	MVD_COMP_SPU(g1, h1, mvd[1]);
	return 0;
}
#undef MVD_COMP_SPU

/* cu_qp_delta_abs (9.3.3.10: prefix TR cMax 5, ctxInc 0 then 1; suffix EG0) and cu_qp_delta_sign_flag (bypass) on the
   engine in s->cab: CuQpDeltaVal to *qd, or an error. (ctu_tree_spu's split transform trees call it: once per
   quantisation group, and their many copies of the transform unit stay small.) */
static __attribute__((noinline)) int cq_qp_delta(pst *s, int *qd)
{
	hevc_ctx_t *const C = s->ctx;
	hevc_cabac e_ = s->cab;
	hevc_cabac *const E = &e_;
	int v = 0;

	while (v < 5 && DEC(HEVC_CTX_QP_DELTA + (v ? 1 : 0)))
		v++;
	if (v == 5) {
		const int32_t sfx = exp_golomb(E, 0, 16);

		if (sfx < 0 || sfx > 64) {
			s->cab = e_;
			return FAIL("cu_qp_delta_abs out of range (CTB %d)", s->ctb_addr);
		}
		v += sfx;
	}
	if (v && BYP())
		v = -v;
	s->cab = e_;
	/* CuQpDeltaVal in -(26 + QpBdOffsetY / 2) .. +(25 + QpBdOffsetY / 2) */
	if (v < -26 || v > 25)
		return FAIL("CuQpDeltaVal %d out of range (CTB %d)", v, s->ctb_addr);
	*qd = v;
	return 0;
}
#endif

#ifndef HEVC_SPU
static int prediction_unit(pst *s, cu_t *cu, int xp, int yp, int w, int h, int part_idx)
{
	const hevc_eprm *prm = s->prm;
	hevc_mvf mv __attribute__((aligned(16)));    /* (hevc_nb_set_mvf: one quadword on the SPU) */
	int merge = 1;
	ENGINE_LOCAL(s);

	memset(&mv, 0, sizeof(mv));
	if (cu->pred != HEVC_PRED_SKIP)
		merge = DEC(HEVC_CTX_MERGE_FLAG);
	if (part_idx == 0)
		cu->merge0 = merge;
	if (merge) {
		/* merge_idx: TR cMax MaxNumMergeCand - 1, bin 0 context coded, the rest bypass; inferred 0 */
		const int cmax = prm->max_num_merge_cand - 1;
		int idx = 0;

		if (cmax > 0 && DEC(HEVC_CTX_MERGE_IDX)) {
			idx = 1;
			while (idx < cmax && BYP())
				idx++;
		}
		ENGINE_SAVE(s);
		if (hevc_mv_merge(&s->mvc, cu->x0, cu->y0, cu->n, xp, yp, w, h, part_idx, idx, &mv) != 0)
			return hevc_fail(s->err, HEVC_E_STATE, "merge derivation failed (CTB %d)", s->ctb_addr);
	} else {
		int ipi = PRED_L0, ref[2] = { -1, -1 }, mvd[2][2] = { { 0, 0 }, { 0, 0 } }, mvp[2] = { 0, 0 }, r;

		if (s->slice_type == HEVC_SLICE_B) {
			/* inter_pred_idc (9.3.3.8): nPbW + nPbH != 12: L0 00, L1 01, BI 1 (bin 0 ctxInc CtDepth); else L0 0,
			   L1 1; the last bin ctxInc 4 */
			if (w + h != 12 && DEC(HEVC_CTX_INTER_PRED + cu->depth))
				ipi = PRED_BI;
			else
				ipi = DEC(HEVC_CTX_INTER_PRED + 4) ? PRED_L1 : PRED_L0;
		}
		for (int x = 0; x < 2; x++) {
			if (ipi == (x == 0 ? PRED_L1 : PRED_L0))
				continue;
			ref[x] = 0;
			if (prm->num_ref_idx[x] > 1) {           /* ref_idx_lX: TR cMax num_ref_idx_active - 1, bins 0, 1 ctx */
				const int cmax = prm->num_ref_idx[x] - 1;

				while (ref[x] < cmax && (ref[x] < 2 ? DEC(HEVC_CTX_REF_IDX + ref[x]) : BYP()))
					ref[x]++;
			}
			if (x == 1 && prm->mvd_l1_zero && ipi == PRED_BI) {
				mvd[1][0] = mvd[1][1] = 0;           /* MvdL1 = 0 */
			} else if ((r = mvd_coding(s, E, mvd[x])) < 0) {
				return r;
			}
			mvp[x] = DEC(HEVC_CTX_MVP_FLAG);
		}
		ENGINE_SAVE(s);
		for (int x = 0; x < 2; x++) {
			int16_t p[2];

			if (ref[x] < 0) {
				mv.ref_idx[x] = -1;
				mv.ref_slot[x] = -1;
				continue;
			}
			if (hevc_mv_amvp(&s->mvc, cu->x0, cu->y0, cu->n, xp, yp, w, h, part_idx, x, ref[x], mvp[x], p) != 0)
				return hevc_fail(s->err, HEVC_E_STATE, "AMVP derivation failed (CTB %d)", s->ctb_addr);
			/* 8.5.3.2.1: uLX = (mvpLX + mvdLX + 2^16) % 2^16, mvLX = uLX >= 2^15 ? uLX - 2^16 : uLX */
			mv.mv[x][0] = (int16_t)(uint16_t)((unsigned)(p[0] + mvd[x][0]) & 0xFFFF);
			mv.mv[x][1] = (int16_t)(uint16_t)((unsigned)(p[1] + mvd[x][1]) & 0xFFFF);
			mv.ref_idx[x] = (int8_t)ref[x];
			mv.ref_slot[x] = s->se->ref_slot[x][ref[x]];
			mv.pred |= (uint8_t)(1 << x);
		}
	}
	/* unused lists: no motion, reference index -1 */
	for (int x = 0; x < 2; x++)
		if (!(mv.pred >> x & 1)) {
			mv.mv[x][0] = mv.mv[x][1] = 0;
			mv.ref_idx[x] = -1;
			mv.ref_slot[x] = -1;
		}
	if (!(mv.pred & 3) || (mv.pred & 1 && (mv.ref_idx[0] < 0 || mv.ref_idx[0] >= prm->num_ref_idx[0])) ||
	    (mv.pred & 2 && (mv.ref_idx[1] < 0 || mv.ref_idx[1] >= prm->num_ref_idx[1])))
		return hevc_fail(s->err, HEVC_E_STATE, "prediction unit without a valid reference (CTB %d)", s->ctb_addr);
	hevc_nb_set_mvf(s->nb, xp, yp, w, h, &mv);
	hevc_nb_f4_or(s->nb, xp, yp, w, h, HEVC_F4_DECODED, HEVC_F4_PU_L, HEVC_F4_PU_T);
	/* record: dir, refIdxL0 << 4 | refIdxL1, the motion vectors of the used lists */
#ifndef HEVC_SPU
	RW_U8(s, mv.pred);
	RW_U8(s, (unsigned)((mv.pred & 1 ? mv.ref_idx[0] : 0) << 4 | (mv.pred & 2 ? mv.ref_idx[1] : 0)));
	for (int x = 0; x < 2; x++)
		if (mv.pred >> x & 1) {
			RW_S16(s, mv.mv[x][0]);
			RW_S16(s, mv.mv[x][1]);
		}
#else
	{
		/* (one quadword write: the bytes as words, big-endian on both machines) */
		const uint32_t u0 = mv.pred & 1u, u1 = (mv.pred >> 1) & 1u;
		const uint32_t m0 = (uint32_t)(uint16_t)mv.mv[0][0] << 16 | (uint16_t)mv.mv[0][1];
		const uint32_t m1 = (uint32_t)(uint16_t)mv.mv[1][0] << 16 | (uint16_t)mv.mv[1][1];
		const uint32_t a = u0 ? m0 : m1;         /* the first list in use, then L1 when both are */
		const uint32_t h = (uint32_t)mv.pred << 8 | (uint32_t)((u0 ? mv.ref_idx[0] : 0) << 4 | (u1 ? mv.ref_idx[1] : 0));
		recq q;

		rq_open(&q, s->wp);
		rq_put(&q, spe_u8_of32((spe_u32){ h << 16 | a >> 16, a << 16 | m1 >> 16, m1 << 16, 0 }), 2 + 4 * (u0 + u1));
		s->wp = rq_close(&q);
	}
#endif
	return 0;
}

/* ---- intra modes (8.4.2, 8.4.3) ------------------------------------------------------------------------------------- */
static int luma_mode(const pst *s, int xp, int yp, int prev_flag, int mpm_idx, int rem)
{
	int a, b, l[3];

	/* candIntraPredModeA (xPb - 1, yPb), B (xPb, yPb - 1): INTRA_DC when unavailable, not MODE_INTRA or pcm_flag
	   (the map holds INTRA_DC for those), or for B in the CTB row above */
	a = hevc_nb_avail_lt(s->nb, xp - 1, yp) ? (int)hevc_nb_ipm(s->nb, xp - 1, yp) : INTRA_DC;
	b = (yp - 1 >= ((yp >> s->log2_ctb) << s->log2_ctb) && hevc_nb_avail_lt(s->nb, xp, yp - 1)) ?
	    (int)hevc_nb_ipm(s->nb, xp, yp - 1) : INTRA_DC;
	if (a == b) {
		if (a < 2) {
			l[0] = INTRA_PLANAR;
			l[1] = INTRA_DC;
			l[2] = INTRA_VER;
		} else {
			l[0] = a;
			l[1] = 2 + ((a + 29) % 32);
			l[2] = 2 + ((a - 2 + 1) % 32);
		}
	} else {
		l[0] = a;
		l[1] = b;
		l[2] = (a != INTRA_PLANAR && b != INTRA_PLANAR) ? INTRA_PLANAR :
		       (a != INTRA_DC && b != INTRA_DC) ? INTRA_DC : INTRA_VER;
	}
	if (prev_flag)
		return l[mpm_idx];
	/* rem_intra_luma_pred_mode: candidates in ascending order, the mode steps over each candidate <= it */
	if (l[0] > l[1]) {
		const int t = l[0];

		l[0] = l[1];
		l[1] = t;
	}
	if (l[0] > l[2]) {
		const int t = l[0];

		l[0] = l[2];
		l[2] = t;
	}
	if (l[1] > l[2]) {
		const int t = l[1];

		l[1] = l[2];
		l[2] = t;
	}
	for (int i = 0; i < 3; i++)
		if (rem >= l[i])
			rem++;
	return rem;
}
#endif

/* ---- PCM (7.3.8.5, 7.3.8.7, 9.3.2.5) ----------------------------------------------------------------------------------- */
static unsigned read_bits_at(const pst *s, uint32_t *pos, int n)
{
	unsigned v = 0;

	for (int i = 0; i < n; i++, (*pos)++)
		v = v << 1 | (SRC_BYTE(s, *pos >> 3) >> (7 - (*pos & 7)) & 1);
	return v;
}

/* After pcm_flag (DecodeTerminate 1): pcm_alignment_zero_bits from the bit after the last bit the arithmetic decoder
   read up to the byte boundary, then pcm_sample(); the arithmetic decoder is initialised again (9.3.2.5) at the byte
   after the samples (the context variables are kept). The record gets the samples shifted to 8 bits. */
static int pcm_sample_rec(pst *s, const cu_t *cu)
{
	const hevc_eprm *prm = s->prm;
	const uint32_t bit = eng_bit(s);
	const int bd = prm->pcm_bit_depth, bdc = prm->pcm_bit_depth_c, n = cu->n;
	uint32_t pos = ((bit + 7) >> 3) << 3, nbits;

	if (bd < 1 || bd > 8 || bdc < 1 || bdc > 8)
		return hevc_fail(s->err, HEVC_E_UNSUPPORTED, "PCM bit depth %d / %d (8-bit video)", bd, bdc);
	nbits = (uint32_t)(n * n * bd + 2 * (n >> 1) * (n >> 1) * bdc);
	if (bit > s->sub_end * 8u || pos + nbits > s->sub_end * 8u)
		return FAIL("PCM samples past the end of the substream (CTB %d)", s->ctb_addr);
	if ((bit & 7) && ((SRC_BYTE(s, bit >> 3) << (bit & 7)) & 0xFF))
		return FAIL("pcm_alignment_zero_bit is 1 (CTB %d)", s->ctb_addr);
	for (int i = 0; i < n * n; i++)
		RW_U8(s, read_bits_at(s, &pos, bd) << (8 - bd));
	for (int i = 0; i < 2 * (n >> 1) * (n >> 1); i++)
		RW_U8(s, read_bits_at(s, &pos, bdc) << (8 - bdc));
	if (eng_start(s, pos >> 3, s->sub_end) < 0)
		return FAIL("ivlOffset 510 or 511 after PCM samples (CTB %d)", s->ctb_addr);
	return 0;
}

/* ---- coding unit (7.3.8.5) --------------------------------------------------------------------------------------------- */
#ifndef HEVC_SPU                                 /* (the SPU's: ctu_tree_spu below) */
static int coding_unit(pst *s, int x0, int y0, int log2, int depth)
{
	const hevc_eprm *prm = s->prm;
	const int n = 1 << log2;
	cu_t cu;
	int r, qpy, tree = 0;
	rec_at cu_rec;
	ENGINE_LOCAL(s);

	memset(&cu, 0, sizeof(cu));
	cu.x0 = x0;
	cu.y0 = y0;
	cu.log2 = log2;
	cu.n = n;
	cu.depth = depth;
	cu_rec = RW_AT(s);
	if (s->n_cu >= 64)
		return hevc_fail(s->err, HEVC_E_STATE, "more than 64 coding units in CTB %d", s->ctb_addr);
	RW_U8(s, 0);                                     /* b0, patched */
	RW_U8(s, (unsigned)(((x0 - s->x_ctb) >> 3) << 5 | ((y0 - s->y_ctb) >> 3) << 2 | (log2 - 3)));
	RW_U8(s, 0);                                     /* qp, patched */

	if (prm->transquant_bypass)
		cu.bypass = DEC(HEVC_CTX_TQ_BYPASS);
	cu.pred = HEVC_PRED_INTRA;
	if (s->slice_type != HEVC_SLICE_I) {
		/* cu_skip_flag: ctxInc = condL && availableL + condA && availableA (9.3.4.2.2) */
		const int inc = (hevc_nb_avail_lt(s->nb, x0 - 1, y0) && hevc_nb_skip(s->nb, x0 - 1, y0)) +
		                (hevc_nb_avail_lt(s->nb, x0, y0 - 1) && hevc_nb_skip(s->nb, x0, y0 - 1));

		if (DEC(HEVC_CTX_SKIP + inc))
			cu.pred = HEVC_PRED_SKIP;
	}
#ifndef HEVC_NB_WINDOW
	hevc_nb_set_cu(s->nb, x0, y0, log2, (unsigned)depth, cu.pred == HEVC_PRED_SKIP);
#endif

	if (cu.pred == HEVC_PRED_SKIP) {
		if ((r = ENGINE_CALL(s, prediction_unit(s, &cu, x0, y0, n, n, 0))) < 0)
			return r;
	} else {
		if (s->slice_type != HEVC_SLICE_I)
			cu.pred = DEC(HEVC_CTX_PRED_MODE) ? HEVC_PRED_INTRA : HEVC_PRED_INTER;
		/* part_mode (9.3.3.7): bins 0, 1 ctxInc 0, 1; bin 2 ctxInc 2 at the minimum size, 3 for the AMP bin;
		   the last AMP bin bypass */
		if (cu.pred == HEVC_PRED_INTRA) {
			if (log2 == prm->log2_min_cb)
				cu.part = DEC(HEVC_CTX_PART_MODE) ? HEVC_PART_2Nx2N : HEVC_PART_NxN;
		} else if (DEC(HEVC_CTX_PART_MODE)) {
			cu.part = HEVC_PART_2Nx2N;
		} else if (log2 == prm->log2_min_cb) {
			if (DEC(HEVC_CTX_PART_MODE + 1))
				cu.part = HEVC_PART_2NxN;
			else if (log2 == 3)
				cu.part = HEVC_PART_Nx2N;
			else
				cu.part = DEC(HEVC_CTX_PART_MODE + 2) ? HEVC_PART_Nx2N : HEVC_PART_NxN;
		} else if (!prm->amp) {
			cu.part = DEC(HEVC_CTX_PART_MODE + 1) ? HEVC_PART_2NxN : HEVC_PART_Nx2N;
		} else if (DEC(HEVC_CTX_PART_MODE + 1)) {
			cu.part = DEC(HEVC_CTX_PART_MODE + 3) ? HEVC_PART_2NxN : BYP() ? HEVC_PART_2NxnD : HEVC_PART_2NxnU;
		} else {
			cu.part = DEC(HEVC_CTX_PART_MODE + 3) ? HEVC_PART_Nx2N : BYP() ? HEVC_PART_nRx2N : HEVC_PART_nLx2N;
		}

		if (cu.pred == HEVC_PRED_INTRA) {
#ifndef HEVC_NB_WINDOW
			hevc_mvf none;

			memset(&none, 0, sizeof(none));
			none.ref_idx[0] = none.ref_idx[1] = -1;
			none.ref_slot[0] = none.ref_slot[1] = -1;
			hevc_nb_set_mvf(s->nb, x0, y0, n, n, &none);
#endif
			/* (the window keeps no motion for intra blocks: every reader of it - merge / AMVP candidates, the BS
			   motion rule, the TMVP motion - looks at the f4 map's HEVC_F4_INTRA first) */
			hevc_nb_f4_or(s->nb, x0, y0, n, n, HEVC_F4_DECODED | HEVC_F4_INTRA, HEVC_F4_PU_L, HEVC_F4_PU_T);
			if (cu.part == HEVC_PART_2Nx2N && prm->pcm && log2 >= prm->log2_min_pcm && log2 <= prm->log2_max_pcm)
				cu.pcm = hevc_cabac_terminate(E);
			if (cu.pcm) {
				if ((r = ENGINE_CALL(s, pcm_sample_rec(s, &cu))) < 0)
					return r;
				hevc_nb_set_ipm(s->nb, x0, y0, n, n, INTRA_DC);
			} else {
				const int np = cu.part == HEVC_PART_NxN ? 4 : 1, pb = cu.part == HEVC_PART_NxN ? n >> 1 : n;
				int prev[4], mpm[4], rem[4], icpm;

				cu.intra_split = cu.part == HEVC_PART_NxN;
				for (int j = 0; j < np; j++)
					prev[j] = DEC(HEVC_CTX_PREV_INTRA);
				for (int j = 0; j < np; j++) {
					mpm[j] = rem[j] = 0;
					if (prev[j])                     /* mpm_idx: TR cMax 2, bypass */
						mpm[j] = BYP() ? 1 + BYP() : 0;
					else                             /* rem_intra_luma_pred_mode: FL 5, bypass */
						rem[j] = (int)BYPN(5);
				}
				/* intra_chroma_pred_mode: 4 "0", 0..3 "1" + FL 2 bypass */
				icpm = DEC(HEVC_CTX_CHROMA_PRED) ? (int)BYPN(2) : 4;
				for (int j = 0; j < np; j++) {
					const int xp = x0 + (j & 1) * pb, yp = y0 + (j >> 1) * pb;

					cu.ipm[j] = (uint8_t)luma_mode(s, xp, yp, prev[j], mpm[j], rem[j]);
					hevc_nb_set_ipm(s->nb, xp, yp, pb, pb, cu.ipm[j]);
					if (np == 4)
						hevc_nb_f4_or(s->nb, xp, yp, pb, pb, 0, HEVC_F4_PU_L, HEVC_F4_PU_T);
				}
				/* IntraPredModeC (8.4.3, 4:2:0) */
				if (icpm == 4) {
					cu.ipm_c = cu.ipm[0];
				} else {
					static const uint8_t modes[4] = { INTRA_PLANAR, INTRA_VER, INTRA_HOR, INTRA_DC };

					cu.ipm_c = modes[icpm] == cu.ipm[0] ? INTRA_34 : modes[icpm];
				}
				for (int j = 0; j < np; j++)
					RW_U8(s, cu.ipm[j]);
				RW_U8(s, (unsigned)cu.ipm_c);
			}
		} else {
			const int h2 = n >> 1, q = n >> 2;

			ENGINE_SAVE(s);
			switch (cu.part) {
			case HEVC_PART_2Nx2N:
				r = prediction_unit(s, &cu, x0, y0, n, n, 0);
				break;
			case HEVC_PART_2NxN:
				if ((r = prediction_unit(s, &cu, x0, y0, n, h2, 0)) == 0)
					r = prediction_unit(s, &cu, x0, y0 + h2, n, h2, 1);
				break;
			case HEVC_PART_Nx2N:
				if ((r = prediction_unit(s, &cu, x0, y0, h2, n, 0)) == 0)
					r = prediction_unit(s, &cu, x0 + h2, y0, h2, n, 1);
				break;
			case HEVC_PART_2NxnU:
				if ((r = prediction_unit(s, &cu, x0, y0, n, q, 0)) == 0)
					r = prediction_unit(s, &cu, x0, y0 + q, n, n - q, 1);
				break;
			case HEVC_PART_2NxnD:
				if ((r = prediction_unit(s, &cu, x0, y0, n, n - q, 0)) == 0)
					r = prediction_unit(s, &cu, x0, y0 + n - q, n, q, 1);
				break;
			case HEVC_PART_nLx2N:
				if ((r = prediction_unit(s, &cu, x0, y0, q, n, 0)) == 0)
					r = prediction_unit(s, &cu, x0 + q, y0, n - q, n, 1);
				break;
			case HEVC_PART_nRx2N:
				if ((r = prediction_unit(s, &cu, x0, y0, n - q, n, 0)) == 0)
					r = prediction_unit(s, &cu, x0 + n - q, y0, q, n, 1);
				break;
			default:                                 /* PART_NxN */
				if ((r = prediction_unit(s, &cu, x0, y0, h2, h2, 0)) == 0 &&
				    (r = prediction_unit(s, &cu, x0 + h2, y0, h2, h2, 1)) == 0 &&
				    (r = prediction_unit(s, &cu, x0, y0 + h2, h2, h2, 2)) == 0)
					r = prediction_unit(s, &cu, x0 + h2, y0 + h2, h2, h2, 3);
				break;
			}
			e_ = s->cab;
			if (r < 0)
				return r;
		}
		if (!cu.pcm) {
			tree = 1;                                /* rqt_root_cbf, inferred 1 when not present */
			if (cu.pred != HEVC_PRED_INTRA && !(cu.part == HEVC_PART_2Nx2N && cu.merge0))
				tree = DEC(HEVC_CTX_RQT_ROOT_CBF);
			if (tree) {
				rec_at at;

				cu.max_trafo_depth = cu.pred == HEVC_PRED_INTRA ? prm->max_th_depth_intra + cu.intra_split :
				                                                  prm->max_th_depth_inter;
				at = RW_AT(s);
				RW_U16(s, 0);                        /* n_tu, patched */
				if ((r = ENGINE_CALL(s, transform_tree(s, &cu, x0, y0, x0, y0, log2, 0, 0, 1, 1))) < 0)
					return r;
				RW_PUT16(s, at, (unsigned)cu.n_tu);
			}
		}
	}
	ENGINE_SAVE(s);
#ifndef HEVC_NB_WINDOW
	if (cu.pred != HEVC_PRED_INTRA)
		hevc_nb_set_ipm(s->nb, x0, y0, n, n, INTRA_DC);
#endif
	if (!tree)                                       /* the coding block is one transform block without residual */
		hevc_nb_f4_or(s->nb, x0, y0, n, n, 0, HEVC_F4_TU_L, HEVC_F4_TU_T);
	if (cu.bypass || (cu.pcm && prm->pcm_loop_filter_disabled))
		hevc_nb_f4_or(s->nb, x0, y0, n, n, HEVC_F4_NOFILT, 0, 0);

	/* QpY (8.6.1): qPY_PRED of the quantisation group + CuQpDeltaVal, modulo 52 (8 bit: QpBdOffsetY 0) */
	if (!s->qg_pred_valid) {
		s->qp_pred = qp_prediction(s);
		s->qg_pred_valid = 1;
	}
	{
		/* (x % 52 for x = qPY_PRED + CuQpDeltaVal + 52 in 26 .. 128: the SPU has no divider, and no 32-bit high
		   multiply to replace one) */
		const int x = s->qp_pred + s->cu_qp_delta_val + 52;

		qpy = x - (x >= 52 ? 52 : 0) - (x >= 104 ? 52 : 0);
	}
	s->last_qpy = qpy;
#ifndef HEVC_NB_WINDOW
	hevc_nb_set_qp(s->nb, x0, y0, n, n, (unsigned)qpy);
#else
	/* (the window: CtDepth and cu_skip_flag of the CU are read only by later CUs, its QpY too; IntraPredModeY DC for
	   inter CUs here, intra modes as their prediction blocks come) */
	hevc_nbw_cu_maps(s->nb, x0, y0, log2, (unsigned)depth, cu.pred == HEVC_PRED_SKIP, (unsigned)qpy,
	                 cu.pred != HEVC_PRED_INTRA ? INTRA_DC : -1);
#endif

	RW_PUT8(s, cu_rec, (unsigned)(cu.pred << 6 | cu.part << 3 | cu.bypass << 2 | cu.pcm << 1 | tree));
	RW_PUT8(s, cu_rec + 2, (unsigned)qpy);
	s->n_cu++;
	s->cus++;
	return 0;
}

/* ---- coding quadtree (7.3.8.4) ----------------------------------------------------------------------------------------- */
static int coding_quadtree(pst *s, int x0, int y0, int log2, int depth)
{
	const hevc_eprm *prm = s->prm;
	int split;

	if (x0 + (1 << log2) <= prm->pic_w && y0 + (1 << log2) <= prm->pic_h && log2 > prm->log2_min_cb) {
		/* split_cu_flag: ctxInc = (CtDepth left > cqtDepth) + (CtDepth above > cqtDepth), with availability */
		const int inc = (hevc_nb_avail_lt(s->nb, x0 - 1, y0) && (int)hevc_nb_ct_depth(s->nb, x0 - 1, y0) > depth) +
		                (hevc_nb_avail_lt(s->nb, x0, y0 - 1) && (int)hevc_nb_ct_depth(s->nb, x0, y0 - 1) > depth);
		ENGINE(s);

		split = DEC(HEVC_CTX_SPLIT_CU + inc);
	} else {
		split = log2 > prm->log2_min_cb;             /* inferred */
	}
	if (log2 >= s->log2_qg) {                        /* a new quantisation group: IsCuQpDeltaCoded = CuQpDeltaVal = 0 */
		s->is_cu_qp_delta_coded = 0;
		s->cu_qp_delta_val = 0;
		s->qg_x = x0;
		s->qg_y = y0;
		s->qg_pred_valid = 0;
	}
	if (split) {
		const int x1 = x0 + (1 << (log2 - 1)), y1 = y0 + (1 << (log2 - 1));
		int r;

		if ((r = coding_quadtree(s, x0, y0, log2 - 1, depth + 1)) < 0)
			return r;
		if (x1 < prm->pic_w && (r = coding_quadtree(s, x1, y0, log2 - 1, depth + 1)) < 0)
			return r;
		if (y1 < prm->pic_h && (r = coding_quadtree(s, x0, y1, log2 - 1, depth + 1)) < 0)
			return r;
		if (x1 < prm->pic_w && y1 < prm->pic_h && (r = coding_quadtree(s, x1, y1, log2 - 1, depth + 1)) < 0)
			return r;
		return 0;
	}
	return coding_unit(s, x0, y0, log2, depth);
}
#endif

#ifdef HEVC_SPU
/* ---- the SPU's coding tree: the coding units of a CTB in one function ----------------------------------------------
   The coding quadtree (7.3.8.4), coding units (7.3.8.5), prediction units (7.3.8.6, 7.3.8.9), intra modes (8.4.2,
   8.4.3), PCM and the transform trees and units (7.3.8.8, 7.3.8.10, 7.3.8.12) of a CTB - residual_coding, the motion
   derivation and pcm_sample_rec called from it - with the syntax, records and checks of coding_quadtree ..
   transform_unit above (the Mac model's code, the oracle: hevc/tools/check_spu_entropy.mjs sim compares every
   picture), laid out for the SPU:
     - no recursion: the quadtree and the transform tree are walked by their nodes' positions (a node's next sibling
       and its parent follow from its coordinates and size), so that the parser's values stay in registers for the
       whole CTB (the recursive functions save and restore 20 - 30 registers per call);
     - the coding units' neighbours - CtDepth, cu_skip_flag, IntraPredModeY, QpY left of and above a coding unit, a
       quantisation group or an intra prediction block - from the window's per-row / per-column maps of the CTB
       (hevc_nb.h cu_rows / cu_cols, in registers here), where unavailable neighbours read as the values the readers
       then take: no availability tests, two quadword selects per map and coding unit instead of a row per 4x4 row;
       IntraPredModeY goes into the window map only for intra prediction blocks (residual_coding's scanIdx);
     - the f4 flags of a coding unit (DECODED, INTRA, NOFILT, the edges of its prediction blocks and, without
       transform tree, of its transform block) in one pass at its end - nothing reads them before (the motion
       derivation takes a prediction block of the same coding unit as available without its flags, hevc_mv.c) -
       and one pass per transform unit (hevc_nbw_f4_or4);
     - branches only where the syntax decides (a bin, a flag of the slice), the rest as selects; the record bytes
       that are patched later (CU header, n_tu, TU header) written once at the end of their part, without a branch;
       the slice segment's parameters in locals; the arithmetic decoder in a local copy, in the parser state around
       the calls that decode with it (residual_coding, pcm_sample_rec). */

/* the prediction blocks of each part mode in partIdx order (7.3.8.5): x, y, width, height in quarters of the coding
   block, 3 bits each */
#define CQ_PB(x, y, w, h) ((x) | (y) << 3 | (w) << 6 | (h) << 9)
static const uint16_t cq_pb[8][4] = {
	{ CQ_PB(0, 0, 4, 4), 0, 0, 0 },                                                  /* PART_2Nx2N */
	{ CQ_PB(0, 0, 4, 2), CQ_PB(0, 2, 4, 2), 0, 0 },                                  /* PART_2NxN */
	{ CQ_PB(0, 0, 2, 4), CQ_PB(2, 0, 2, 4), 0, 0 },                                  /* PART_Nx2N */
	{ CQ_PB(0, 0, 2, 2), CQ_PB(2, 0, 2, 2), CQ_PB(0, 2, 2, 2), CQ_PB(2, 2, 2, 2) },   /* PART_NxN */
	{ CQ_PB(0, 0, 4, 1), CQ_PB(0, 1, 4, 3), 0, 0 },                                  /* PART_2NxnU */
	{ CQ_PB(0, 0, 4, 3), CQ_PB(0, 3, 4, 1), 0, 0 },                                  /* PART_2NxnD */
	{ CQ_PB(0, 0, 1, 4), CQ_PB(1, 0, 3, 4), 0, 0 },                                  /* PART_nLx2N */
	{ CQ_PB(0, 0, 3, 4), CQ_PB(3, 0, 1, 4), 0, 0 }                                   /* PART_nRx2N */
};
#undef CQ_PB
/* per part mode: prediction blocks; the second block column's and row's offset in quarters of the coding block */
static const uint8_t cq_npb[8] = { 1, 2, 2, 4, 2, 2, 2, 2 };
static const uint8_t cq_vs[8] = { 0, 0, 2, 2, 0, 0, 1, 3 };
static const uint8_t cq_hs[8] = { 0, 2, 0, 2, 1, 3, 0, 0 };


/* scanIdx of an intra mode (7.4.9.11): 2 (vertical) for 6 .. 14, 1 (horizontal) for 22 .. 30, else 0 */
CQ_INLINE uint32_t cq_scan(uint32_t m)
{
	return (cq_ltu(m - 6, 9) & 2) | (cq_ltu(m - 22, 9) & 1);
}

/* the bytes a, b, c, d in this order in memory as one word of the host (cu_t's ipm[4]) */
CQ_INLINE uint32_t cq_bytes4(uint32_t a, uint32_t b, uint32_t c, uint32_t d)
{
#ifdef __SPU__
	return a << 24 | b << 16 | c << 8 | d;
#else
	return a | b << 8 | c << 16 | d << 24;
#endif
}

/* z-order: 4-bit x and y interleaved (x in the even bits), and back */
CQ_INLINE uint32_t cq_zx(uint32_t z)
{
	z &= 0x55;
	z = (z | z >> 1) & 0x33;
	return (z | z >> 2) & 0x0F;
}

CQ_INLINE uint32_t cq_zpos(uint32_t x, uint32_t y)
{
	return hevc_nb_spread4(x) | hevc_nb_spread4(y) << 1;
}

/* the level of the largest aligned block at z-order index z > 0 (in 4x4 / 8x8 units), at most top */
CQ_INLINE int cq_zlevel(uint32_t z, int top)
{
	const int t = (31 - __builtin_clz(z & (0u - z))) >> 1;           /* (trailing zeros / 2) */

	return t < top ? t : top;
}

/* the quadtree's nodes by their z-order index z in 8x8 units of a 64x64 CTB (0 .. 63): the level of the largest
   aligned block there (trailing zeros / 2; below the CTB's own for every z inside a smaller CTB) in byte 0, its
   position in the CTB in samples, x in byte 1 and y in byte 2 (cq_zx's) - the loop carries the coding unit's z */
static const uint32_t cq_zt[64] __attribute__((aligned(16))) = {
	0x000003, 0x000800, 0x080000, 0x080800, 0x001001, 0x001800, 0x081000, 0x081800,
	0x100001, 0x100800, 0x180000, 0x180800, 0x101001, 0x101800, 0x181000, 0x181800,
	0x002002, 0x002800, 0x082000, 0x082800, 0x003001, 0x003800, 0x083000, 0x083800,
	0x102001, 0x102800, 0x182000, 0x182800, 0x103001, 0x103800, 0x183000, 0x183800,
	0x200002, 0x200800, 0x280000, 0x280800, 0x201001, 0x201800, 0x281000, 0x281800,
	0x300001, 0x300800, 0x380000, 0x380800, 0x301001, 0x301800, 0x381000, 0x381800,
	0x202002, 0x202800, 0x282000, 0x282800, 0x203001, 0x203800, 0x283000, 0x283800,
	0x302001, 0x302800, 0x382000, 0x382800, 0x303001, 0x303800, 0x383000, 0x383800
};

/* the window's f4 / ipm row y4 (0 .. 15) of the CTB, columns 0 .. 15 (rows of 48 bytes, row -1 first) */
#define CQ_ROW(map, y4) ((spe_u8 *)(void *)((map) + (((y4) + 1) << 5) + (((y4) + 1) << 4) + 16))

/* the first n bytes (1 .. 16) of v to p (any alignment), the bytes around them kept: always two quadwords (the
   second with no byte when the n bytes end in the first; the CTU buffers have room past the records), no branch */
CQ_INLINE void cq_store_u(uint8_t *p, spe_u8 v, int n)
{
	const uintptr_t a = (uintptr_t)p;
	spe_u8 *const q = (spe_u8 *)(void *)(a & ~(uintptr_t)15);
	const int o = (int)(a & 15);
	const spe_u8 r = spe_rotq(v, 16 - o);                     /* byte i of v at byte (i + o) mod 16 */
	/* (bytes 0 .. n - 1: a constant mask, shifted right by o bytes for the first quadword, left by 16 - o for the
	   second - 16 and more give none) */
	const spe_u8 b = spe_maskb((0xFFFFu << (16 - n)) & 0xFFFFu);

	q[0] = spe_sel8(q[0], r, spe_shrq(b, o));
	q[1] = spe_sel8(q[1], r, spe_shlq(b, 16 - o));
}

/* the coding unit's f4 flags in one pass: all on its n4 x n4 4x4 blocks at (x4, y4), HEVC_F4_PU_L on the left column
   of each prediction block (columns x4, x4 + vs4), HEVC_F4_PU_T on the top row of each (rows y4, y4 + hs4), and
   with tu (all ones: no transform tree) the coding block's transform block edges. Up to 4 rows without a branch
   (rows past the coding unit get 0: hevc_nb.h HEVC_NBW_F4PAD). */
CQ_INLINE void cq_f4_cu(hevc_nb *nb, int x4, int y4, int n4, unsigned all, int vs4, int hs4, uint32_t tu)
{
	const spe_u8 m = hevc_nbw_cols(x4, n4), m1 = hevc_nbw_cols(x4, 1), mv = hevc_nbw_cols(x4 + vs4, 1);
	const spe_u8 mid = (m & spe_splat8(all)) | ((m1 | mv) & spe_splat8(HEVC_F4_PU_L)) |
	                   (m1 & spe_splat8(HEVC_F4_TU_L & tu));
	const spe_u8 hsr = mid | (m & spe_splat8(HEVC_F4_PU_T));
	spe_u8 *const q = CQ_ROW(nb->f4, y4);
	/* (the row of the second prediction block's top: a word compare per row, no fsmb) */
	const spe_u32 vh = spe_splat32((uint32_t)hs4);
#define CQ_HSM(j) spe_u8_of32(spe_ceq32(vh, spe_splat32((uint32_t)(j))))

	q[0] |= hsr | (m & spe_splat8(HEVC_F4_TU_T & tu));
	if (n4 <= 4) {
		/* (n4 2 or 4: row 1 always, rows 2 and 3 for 4) */
		const spe_u8 m4 = spe_maskb(cq_gtm(n4, 2));

		q[3] |= spe_sel8(mid, hsr, CQ_HSM(1));
		q[6] |= spe_sel8(mid, hsr, CQ_HSM(2)) & m4;
		q[9] |= spe_sel8(mid, hsr, CQ_HSM(3)) & m4;
	} else {
		/* (n4 8 or 16: rows 1 .. 7, then rows 8 .. 15 for 16, without a loop) */
#define CQ_F4R(j) (q[3 * (j)] |= spe_sel8(mid, hsr, CQ_HSM(j)))
		CQ_F4R(1), CQ_F4R(2), CQ_F4R(3), CQ_F4R(4), CQ_F4R(5), CQ_F4R(6), CQ_F4R(7);
		if (__builtin_expect(n4 > 8, 0)) {            /* (64x64 coding units: few - a loop, small code) */
			for (int j = 8; j < 16; j++)
				CQ_F4R(j);
		}
#undef CQ_F4R
	}
#undef CQ_HSM
}

/* the motion entry m (hevc_mvf's bytes) on the w4 x h4 4x4 blocks at (x4, y4) of the window's CTB: a fixed number of
   stores per row (hevc_nb_set_mvf's) */
#define CQ_ST(k) (*(spe_u8 *)(void *)(p + ((k) < last ? (k) : last) * 16) = m)
CQ_INLINE void cq_set_mvf(hevc_nb *nb, int x4, int y4, int w4, int h4, spe_u8 m)
{
	char *p = (char *)(void *)nb->mvf + ((y4 + 1) << 8) + ((y4 + 1) << 5) + ((x4 + 1) << 4);   /* (rows of 18 x 16) */
	const int last = w4 - 1;

	if (__builtin_expect((w4 | h4) <= 4, 1)) {
		/* up to 4 x 4 blocks: 16 stores without a branch, the rows past the block repeating its last row */
		const int lr = h4 - 1;
		char *const p0 = p, *const p1 = p + (lr < 1 ? lr : 1) * (HEVC_NBW_MS * 16);
		char *const p2 = p + (lr < 2 ? lr : 2) * (HEVC_NBW_MS * 16), *const p3 = p + lr * (HEVC_NBW_MS * 16);

		p = p0;
		CQ_ST(0), CQ_ST(1), CQ_ST(2), CQ_ST(3);
		p = p1;
		CQ_ST(0), CQ_ST(1), CQ_ST(2), CQ_ST(3);
		p = p2;
		CQ_ST(0), CQ_ST(1), CQ_ST(2), CQ_ST(3);
		p = p3;
		CQ_ST(0), CQ_ST(1), CQ_ST(2), CQ_ST(3);
	} else if (last >= 8) {
		for (int j = 0; j < h4; j++, p += HEVC_NBW_MS * 16) {
			CQ_ST(0), CQ_ST(1), CQ_ST(2), CQ_ST(3), CQ_ST(4), CQ_ST(5), CQ_ST(6), CQ_ST(7), CQ_ST(8), CQ_ST(9);
			CQ_ST(10), CQ_ST(11), CQ_ST(12), CQ_ST(13), CQ_ST(14), CQ_ST(15);
		}
	} else if (last >= 4) {
		for (int j = 0; j < h4; j++, p += HEVC_NBW_MS * 16) {
			CQ_ST(0), CQ_ST(1), CQ_ST(2), CQ_ST(3), CQ_ST(4), CQ_ST(5), CQ_ST(6), CQ_ST(7);
		}
	} else {
		for (int j = 0; j < h4; j++, p += HEVC_NBW_MS * 16) {
			CQ_ST(0), CQ_ST(1), CQ_ST(2), CQ_ST(3);
		}
	}
}
#undef CQ_ST

/* 8.4.2: IntraPredModeY from candIntraPredModeA / B and prev_intra_luma_pred_flag, mpm_idx, rem_intra_luma_pred_mode
   (luma_mode's arithmetic, as selects). rem_intra_luma_pred_mode steps over every candidate <= it in ascending order;
   with the candidates sorted (u0 < u1 < u2, distinct) that is rem + [rem >= u0] + [rem + 1 >= u1] + [rem + 2 >= u2]
   (once a step fails the later ones fail too), and the k-th sorted candidate is the one with k smaller others: the
   sum over the candidates of [rem + rank >= candidate] - three compares in parallel instead of a sort and a chain */
/* cq_luma_mode in two parts: the candidates and their ranks from a, b (cq_mpm: before the block's bins, beside
   their decisions), then the pick (cq_mpm_pick) */
typedef struct {
	uint32_t l0, l1, l2, r0, r1, r2;
} cq_mpm_t;

CQ_INLINE cq_mpm_t cq_mpm(uint32_t a, uint32_t b)
{
	const uint32_t eq = cq_eqm(a, b), lo = cq_ltu(a, 2);
	const uint32_t c = cq_sel(cq_sel(INTRA_VER, INTRA_DC, ~(cq_eqm(a, INTRA_DC) | cq_eqm(b, INTRA_DC))), INTRA_PLANAR,
	                           ~(cq_eqm(a, INTRA_PLANAR) | cq_eqm(b, INTRA_PLANAR)));
	cq_mpm_t t;

	t.l0 = cq_sel(a, INTRA_PLANAR, eq & lo);
	t.l1 = cq_sel(b, cq_sel(2 + ((a + 29) & 31), INTRA_DC, lo), eq);
	t.l2 = cq_sel(c, cq_sel(2 + ((a - 1) & 31), INTRA_VER, lo), eq);
	{
		const uint32_t t01 = cq_ltu(t.l0, t.l1), t02 = cq_ltu(t.l0, t.l2), t12 = cq_ltu(t.l1, t.l2);

		t.r0 = 2 + t01 + t02;
		t.r1 = 1 - t01 + t12;
		t.r2 = 0 - t02 - t12;
	}
	return t;
}

CQ_INLINE uint32_t cq_mpm_pick(cq_mpm_t t, uint32_t prev, uint32_t mpm, uint32_t rem)
{
	const uint32_t m = rem + 3 + cq_ltu(rem + t.r0, t.l0) + cq_ltu(rem + t.r1, t.l1) + cq_ltu(rem + t.r2, t.l2);

	return cq_sel(m, cq_sel(cq_sel(t.l2, t.l1, cq_eqm(mpm, 1)), t.l0, cq_eqm(mpm, 0)), prev);
}

CQ_INLINE uint32_t cq_luma_mode(uint32_t a, uint32_t b, uint32_t prev, uint32_t mpm, uint32_t rem)
{
	const uint32_t eq = cq_eqm(a, b), lo = cq_ltu(a, 2);
	/* a != b: candModeList[2] = Planar unless one of them is, else DC unless one is, else vertical */
	const uint32_t c = cq_sel(cq_sel(INTRA_VER, INTRA_DC, ~(cq_eqm(a, INTRA_DC) | cq_eqm(b, INTRA_DC))), INTRA_PLANAR,
	                           ~(cq_eqm(a, INTRA_PLANAR) | cq_eqm(b, INTRA_PLANAR)));
	/* a == b >= 2: a, 2 + ((a + 29) % 32), 2 + ((a - 2 + 1) % 32) (& 31: a + 29 < 64) */
	const uint32_t l0 = cq_sel(a, INTRA_PLANAR, eq & lo);
	const uint32_t l1 = cq_sel(b, cq_sel(2 + ((a + 29) & 31), INTRA_DC, lo), eq);
	const uint32_t l2 = cq_sel(c, cq_sel(2 + ((a - 1) & 31), INTRA_VER, lo), eq);
	/* ranks (all ones: less): l0's is 2 + [l0 < l1] + [l0 < l2] as masks, l1's 1 - [l0 < l1] + [l1 < l2], l2's
	   0 - [l0 < l2] - [l1 < l2] */
	const uint32_t t01 = cq_ltu(l0, l1), t02 = cq_ltu(l0, l2), t12 = cq_ltu(l1, l2);
	const uint32_t r0 = 2 + t01 + t02, r1 = 1 - t01 + t12, r2 = 0 - t02 - t12;
	/* [rem + rank >= candidate] is 1 + (rem + rank < candidate as a mask) */
	const uint32_t m = rem + 3 + cq_ltu(rem + r0, l0) + cq_ltu(rem + r1, l1) + cq_ltu(rem + r2, l2);

	/* prev_intra_luma_pred_flag: candModeList[mpm_idx] */
	return cq_sel(m, cq_sel(cq_sel(l2, l1, cq_eqm(mpm, 1)), l0, cq_eqm(mpm, 0)), prev);
}

static int ctu_tree_spu(pst *s)
{
	const hevc_eprm *const prm = s->prm;
	hevc_nb *const nb = s->nb;
	hevc_ctx_t *const C = s->ctx;
	hevc_cabac e_ = s->cab;
	hevc_cabac *const E = &e_;
	/* the slice segment's parameters */
	const int pic_w = prm->pic_w, pic_h = prm->pic_h, log2_ctb = s->log2_ctb, log2_min_cb = prm->log2_min_cb;
	const int log2_qg = s->log2_qg, min_tb = prm->log2_min_tb, max_tb = prm->log2_max_tb;
	const int not_i = s->slice_type != HEVC_SLICE_I, is_b = s->slice_type == HEVC_SLICE_B;
	const int tq_bypass = prm->transquant_bypass, amp = prm->amp, pcm_lfd = prm->pcm_loop_filter_disabled;
	/* (no PCM: no CB in range; selects, not branches: this runs per CTB) */
	const int pcm_lo = (int)cq_sel(7u, (uint32_t)prm->log2_min_pcm, 0u - (uint32_t)(prm->pcm != 0));
	const int pcm_hi = prm->log2_max_pcm;
	/* the coding block sizes with pcm_flag (bit log2CbSize; PART_2Nx2N): one word for the test of every intra CU */
	const uint32_t pcm_lm = ((2u << (pcm_hi & 31)) - (1u << (pcm_lo & 31))) & cq_gtm(pcm_hi + 1, pcm_lo) & 0xFFu;
	/* the transform block sizes with split_transform_flag (bit log2TrafoSize: MinTbLog2SizeY < l <= MaxTbLog2SizeY) */
	const uint32_t tu_lm = (2u << max_tb) - (2u << min_tb);
	const int qpd_on = prm->cu_qp_delta, th_inter = prm->max_th_depth_inter, th_intra = prm->max_th_depth_intra;
	const int merge_cmax = prm->max_num_merge_cand - 1, nref0 = prm->num_ref_idx[0], nref1 = prm->num_ref_idx[1];
	const int mvd_l1_zero = prm->mvd_l1_zero, slice_qp = s->slice_qp;
	const int x_ctb = s->x_ctb, y_ctb = s->y_ctb, cmask = s->ctb_size - 1;
	/* the coding unit neighbours (hevc_nb.h), the record write pointer, the quantisation group (8.6.1) */
	spe_u8 rctd = nb->cu_rows[HEVC_NBW_CTD], rskip = nb->cu_rows[HEVC_NBW_SKIP], ripm = nb->cu_rows[HEVC_NBW_IPM];
	spe_u8 rqp = nb->cu_rows[HEVC_NBW_QP], cctd = nb->cu_cols[HEVC_NBW_CTD], cskip = nb->cu_cols[HEVC_NBW_SKIP];
	spe_u8 cipm = nb->cu_cols[HEVC_NBW_IPM], cqp = nb->cu_cols[HEVC_NBW_QP];
	uint8_t *w = s->wp;
	uint32_t first_qg = 0u - (uint32_t)(s->first_qg != 0), last_qpy = (uint32_t)s->last_qpy;
	/* (the quantisation group's position: its first coding unit's, the one coding unit that uses it - qg_valid 0) */
	uint32_t qg_coded = 0, qp_delta = 0, qg_valid = 0, qp_pred = 0;
	int x = x_ctb, y = y_ctb, l = log2_ctb, n_cu = 0, r;
	uint32_t z = 0;                                  /* the node's z-order index (8x8 units of the CTB) */
	/* CtDepth left of and above the node (its first row's and column's bytes of rctd / cctd): made at the coding
	   unit's end for the next node, out of the way of the split_cu_flag decision; a split's first child is at the
	   node's position */
	uint32_t ctdl = spe_byte(rctd, 0), ctda = spe_byte(cctd, 0);
	/* (and cu_skip_flag's ctxInc there: the skip flags left and above) */
	uint32_t skc = spe_byte(rskip, 0) + spe_byte(cskip, 0);
	/* (and QpY left and above: qPY_A, qPY_B of a quantisation group's first coding unit) */
	uint32_t qpl = spe_byte(rqp, 0), qpa = spe_byte(cqp, 0);
	uint32_t n_tus = 0;

/* an error: the parser state as the recursive functions leave it (one exit for all: cq_exit) */
#define CQ_RET(v) do { r = (v); goto cq_exit; } while (0)

	for (;;) {
		const int depth = log2_ctb - l, x4 = (x - x_ctb) >> 2, y4 = (y - y_ctb) >> 2;
		int split;

		/* ---- the coding quadtree's node (x, y, l) */
		{
			/* split_cu_flag present: inside the picture and larger than the minimum */
			const uint32_t dec = ~(cq_ltu((uint32_t)pic_w, (uint32_t)(x + (1 << l))) |
			                       cq_ltu((uint32_t)pic_h, (uint32_t)(y + (1 << l)))) &
			                     cq_ltu((uint32_t)log2_min_cb, (uint32_t)l);

			/* inferred: 1 at the picture's edges above the minimum size, else 0 - or-ed in after the decision's
			   block (no else branch: one forward branch skips the block, no jump back) */
			int sd = 0;

			/* (a run: split_cu_flag, then the coding unit's cu_transquant_bypass_flag, cu_skip_flag,
			   pred_mode_flag and up to three bins of part_mode) */
			NEED(7 * 6 + 8);
			if (__builtin_expect(dec != 0, 1))
				/* ctxInc = (CtDepth left > cqtDepth) + (CtDepth above > cqtDepth) (9.3.4.2.2) */
				sd = DECN(HEVC_CTX_SPLIT_CU + ((int)ctdl > depth) + ((int)ctda > depth));
			split = sd | (int)(~dec & (uint32_t)(l > log2_min_cb));
		}
		{
			/* a new quantisation group: IsCuQpDeltaCoded = CuQpDeltaVal = 0 */
			const uint32_t qg = ~cq_ltu((uint32_t)l, (uint32_t)log2_qg);

			qg_coded &= ~qg;
			qp_delta &= ~qg;
			qg_valid &= ~qg;
		}
		l -= split;                                  /* split: its first child, at the same position */
		if (__builtin_expect(split, 0))
			continue;

		/* ---- the coding unit at (x, y), size 1 << l */
		{
			const int n = 1 << l, n4 = n >> 2;
			uint8_t *const cu_rec = w;
			int pred = HEVC_PRED_INTRA, part = HEVC_PART_2Nx2N, bypass = 0, pcm = 0, tree = 0, merge0 = 0;
			int intra_split = 0, nx, ny, nl, fin = 0;    /* (nx, ny, nl, nz: the next node; fin: the CTB's last) */
			uint32_t nz;
			/* the coding block's transform edges and CBF for its f4 pass: the whole block without transform tree and
			   as one transform unit; none when its transform units have their own */
			uint32_t tu_edge = ~0u, tu_cbf = 0;
			uint32_t qpy, ipm_c = INTRA_DC, ipm4 = 0x01010101u, ipm0 = INTRA_DC;   /* (IntraPredModeC, the blocks' IntraPredModeY) */
			uint32_t rcs = 0;                        /* (CQ_RCF's scans: intra coding units) */
			union {
				cu_t c;
				spe_u32 q[4];
			} cuq __attribute__((aligned(16)));          /* the coding unit for residual_coding / pcm_sample_rec */

			w += 3;                                  /* b0, b1, qp: written at its end */
			if (__builtin_expect(tq_bypass, 0))
				bypass = DECN(HEVC_CTX_TQ_BYPASS);
			_Static_assert(HEVC_PRED_INTRA == 0 && HEVC_PRED_INTER == 1 && HEVC_PART_2Nx2N == 0, "pred, part codes");
			if (__builtin_expect(not_i, 0)) {
				/* cu_skip_flag: ctxInc = condL && availableL + condA && availableA (9.3.4.2.2); pred_mode_flag (1:
				   MODE_INTRA) */
				if (DECN(HEVC_CTX_SKIP + (int)skc))
					pred = HEVC_PRED_SKIP;
				else
					pred = DECN(HEVC_CTX_PRED_MODE) ^ 1;
			}
			if (pred != HEVC_PRED_SKIP) {
				/* part_mode (9.3.3.7): bins 0, 1 ctxInc 0, 1; bin 2 ctxInc 2 at the minimum size, 3 for the AMP bin;
				   the last AMP bin bypass */
				if (pred == HEVC_PRED_INTRA) {
					/* (1: PART_2Nx2N, 0: PART_NxN; not present above the minimum size: 2Nx2N) */
					int nxn = 0;

					if (l == log2_min_cb)
						nxn = DECN(HEVC_CTX_PART_MODE) ^ 1;
					part = HEVC_PART_NxN & -nxn;
				} else if (__builtin_expect(DECN(HEVC_CTX_PART_MODE), 1)) {   /* (2Nx2N: the most common) */
					part = HEVC_PART_2Nx2N;
				} else if (l == log2_min_cb) {
					if (DECN(HEVC_CTX_PART_MODE + 1))
						part = HEVC_PART_2NxN;
					else if (l == 3)
						part = HEVC_PART_Nx2N;
					else
						part = DECN(HEVC_CTX_PART_MODE + 2) ? HEVC_PART_Nx2N : HEVC_PART_NxN;
				} else if (!amp) {
					part = DECN(HEVC_CTX_PART_MODE + 1) ? HEVC_PART_2NxN : HEVC_PART_Nx2N;
				} else if (DECN(HEVC_CTX_PART_MODE + 1)) {
					part = DECN(HEVC_CTX_PART_MODE + 3) ? HEVC_PART_2NxN : BYP() ? HEVC_PART_2NxnD : HEVC_PART_2NxnU;
				} else {
					part = DECN(HEVC_CTX_PART_MODE + 3) ? HEVC_PART_Nx2N : BYP() ? HEVC_PART_nRx2N : HEVC_PART_nLx2N;
				}
			}
/* cu_t's words in four quadwords (x0 .. n; depth, pred, part, bypass; pcm, intra_split, max_trafo_depth, merge0;
   ipm_c, ipm[4], n_tu) */
/* CQ_RCF, the fourth quadword's word 3 (after the cu_t) for residual_coding: bits 8 q + 1 .. 8 q the luma scanIdx of
   the prediction block in quadrant q (q = 2 (y0 >> sh & 1) + (x0 >> sh & 1), sh = log2CbSize - 1: all four the same
   for PART_2Nx2N), bits 5 .. 4 the chroma scanIdx (scans 0 for inter coding units), bits 3, 2 set without
   cu_transquant_bypass_flag (residual_coding takes them with s->rc_pf's), bits 31 .. 27 sh */
#define CQ_RCF() (rcs | (uint32_t)(l - 1) << 27 | (12u & ((uint32_t)bypass - 1u)))
#define CQ_CU(pcm_, split_, mtd_, merge_) do { \
	cuq.q[0] = (spe_u32){ (uint32_t)x, (uint32_t)y, (uint32_t)l, (uint32_t)n }; \
	cuq.q[1] = (spe_u32){ (uint32_t)depth, (uint32_t)pred, (uint32_t)part, (uint32_t)bypass }; \
	cuq.q[2] = (spe_u32){ (uint32_t)(pcm_), (uint32_t)(split_), (uint32_t)(mtd_), (uint32_t)(merge_) }; \
	cuq.q[3] = (spe_u32){ ipm_c, ipm4, 0, CQ_RCF() };   /* (ipm[4]: ipm4's bytes in memory order; n_tu 0) */ \
	} while (0)
			_Static_assert(offsetof(cu_t, x0) == 0 && offsetof(cu_t, depth) == 16 && offsetof(cu_t, pcm) == 32 &&
			               offsetof(cu_t, ipm_c) == 48 && offsetof(cu_t, ipm) == 52 && offsetof(cu_t, n_tu) == 56 &&
			               sizeof(cu_t) <= 60, "cu_t: four quadwords, word 15 free (CQ_RCF)");
			if (pred == HEVC_PRED_INTRA) {
				if (__builtin_expect((pcm_lm >> l) & (part == HEVC_PART_2Nx2N), 0))
					pcm = hevc_cabac_terminate(E);
				if (__builtin_expect(pcm, 0)) {
					CQ_CU(1, 0, 0, 0);
					s->cab = e_;
					s->wp = w;
					r = pcm_sample_rec(s, &cuq.c);
					e_ = s->cab;
					w = s->wp;
					if (r < 0)
						CQ_RET(r);
				} else {
					/* prev_intra_luma_pred_flag of every prediction block, then their mpm_idx (TR cMax 2, bypass)
					   / rem_intra_luma_pred_mode (FL 5, bypass), intra_chroma_pred_mode (4 "0", 0..3 "1" + FL 2
					   bypass); the modes (8.4.2, 8.4.3) */
					static const uint8_t cmodes[4] = { INTRA_PLANAR, INTRA_VER, INTRA_HOR, INTRA_DC };
					uint32_t icpm;

#define CQ_MODE_BINS(j) do { \
	if (prev[j]) \
		mpm[j] = BYP() ? 1u + (uint32_t)BYP() : 0u; \
	else \
		rem[j] = BYPN(5); \
	} while (0)
/* IntraPredModeC (8.4.3, 4:2:0): mode 4 takes the luma mode, a mode equal to it becomes 34 */
#define CQ_MODE_C(m0) do { \
	const uint32_t cm_ = cmodes[icpm & 3]; \
	ipm_c = cq_sel(cq_sel(cm_, INTRA_34, cq_eqm(cm_, (m0))), (m0), cq_eqm(icpm, 4)); \
	} while (0)
					/* (2Nx2N and NxN apart: one branch on the part mode, not one at each step) */
					if (__builtin_expect(part != HEVC_PART_NxN, 1)) {
						uint32_t prev[1], mpm[1] = { 0 }, rem[1] = { 0 }, m0;

						cq_mpm_t ml;

						NEED(4 * 6 + 8);             /* (a run: the prev_intra_luma_pred_flag) */
						/* candIntraPredModeA (xPb - 1, yPb), B (xPb, yPb - 1): the maps hold INTRA_DC where 8.4.2
						   takes it (unavailable, not MODE_INTRA, pcm_flag, B in the CTB row above); the candidate
						   list beside the flag's decision */
						ml = cq_mpm(spe_byte(ripm, y4), spe_byte(cipm, x4));
						prev[0] = (uint32_t)DECN(HEVC_CTX_PREV_INTRA);
						/* (2Nx2N: mpm_idx (TR cMax 2) and rem_intra_luma_pred_mode (FL 5) both from one look at 8
						   bypass bins, the flag's bins skipped at once - no branch on a bin) */
						{
							const uint32_t q_ = hevc_cabac_peek8(E), b0_ = q_ >> 7;

							mpm[0] = b0_ + (b0_ & (q_ >> 6));
							rem[0] = q_ >> 3;
							hevc_cabac_skip(E, q_, (int)cq_sel(5u, 1u + b0_, 0u - prev[0]));
						}
						icpm = DECN(HEVC_CTX_CHROMA_PRED) ? BYPN(2) : 4u;   /* (after bypass bins: 8 bits) */
						/* candIntraPredModeA (xPb - 1, yPb), B (xPb, yPb - 1): the maps hold INTRA_DC where 8.4.2
						   takes it (unavailable, not MODE_INTRA, pcm_flag, B in the CTB row above); 2Nx2N: its mode
						   into the maps with the coding unit's other values, at its end */
						m0 = cq_mpm_pick(ml, 0u - prev[0], mpm[0], rem[0]);
						ipm0 = m0;
						CQ_MODE_C(m0);
						/* (CQ_RCF's scans) */
						rcs = cq_scan(ipm_c) << 4 | cq_scan(m0) * 0x01010101u;
						/* record: IntraPredModeY, IntraPredModeC */
						ipm4 = cq_bytes4(m0, INTRA_DC, INTRA_DC, INTRA_DC);
						cq_store_u(w, spe_u8_of32(spe_promote32(m0 << 24 | ipm_c << 16)), 2);
						w += 2;
					} else {
						const int pb4 = n4 >> 1;
						uint32_t prev[4], mpm[4] = { 0, 0, 0, 0 }, rem[4] = { 0, 0, 0, 0 }, mode[4], mrec = 0;

						NEED(4 * 6 + 8);             /* (a run: the prev_intra_luma_pred_flags) */
						prev[0] = (uint32_t)DECN(HEVC_CTX_PREV_INTRA);
						prev[1] = (uint32_t)DECN(HEVC_CTX_PREV_INTRA);
						prev[2] = (uint32_t)DECN(HEVC_CTX_PREV_INTRA);
						prev[3] = (uint32_t)DECN(HEVC_CTX_PREV_INTRA);
						CQ_MODE_BINS(0);
						CQ_MODE_BINS(1);
						CQ_MODE_BINS(2);
						CQ_MODE_BINS(3);
						icpm = DECN(HEVC_CTX_CHROMA_PRED) ? BYPN(2) : 4u;
						/* each block's mode into the maps before the next block's candidates */
#define CQ_MODE(j) do { \
	const int px4 = x4 + ((j) & 1) * pb4, py4 = y4 + ((j) >> 1) * pb4; \
	mode[j] = cq_luma_mode(spe_byte(ripm, py4), spe_byte(cipm, px4), 0u - prev[j], mpm[j], rem[j]); \
	ripm = spe_sel8(ripm, spe_splat8(mode[j]), hevc_nbw_cols(py4, pb4)); \
	cipm = spe_sel8(cipm, spe_splat8(mode[j]), hevc_nbw_cols(px4, pb4)); \
	mrec = mrec << 8 | mode[j]; \
	} while (0)
						CQ_MODE(0);
						CQ_MODE(1);
						CQ_MODE(2);
						CQ_MODE(3);
#undef CQ_MODE
						intra_split = 1;
						CQ_MODE_C(mode[0]);
						rcs = cq_scan(ipm_c) << 4 | cq_scan(mode[0]) | cq_scan(mode[1]) << 8 | cq_scan(mode[2]) << 16 |
						      cq_scan(mode[3]) << 24;
						/* record: IntraPredModeY x 4, IntraPredModeC */
						ipm4 = cq_bytes4(mode[0], mode[1], mode[2], mode[3]);
						cq_store_u(w, spe_u8_of32((spe_u32){ mrec, ipm_c << 24, 0, 0 }), 5);
						w += 5;
					}
#undef CQ_MODE_BINS
#undef CQ_MODE_C
					tree = 1;                            /* (rqt_root_cbf inferred 1; pcm: 0) */
				}
			} else {
				/* the prediction units (7.3.8.6) */
				const int qsl = l - 2, npb = cq_npb[part];    /* (a quarter of the coding block: 1 << qsl) */
				int j = 0;

				for (;;) {
					const unsigned g = cq_pb[part][j];
					const int xp = x + ((int)(g & 7) << qsl), yp = y + ((int)((g >> 3) & 7) << qsl);
					const int wp = (int)((g >> 6) & 7) << qsl, hp = (int)(g >> 9) << qsl;
					hevc_mvf mv __attribute__((aligned(16)));    /* (merge and the SPU's AMVP store it whole, one quadword) */
					int merge = 1;

#ifndef __SPU__
					memset(&mv, 0, sizeof(mv));              /* (the AMVP path below sets fields) */
#endif
					NEED(2 * 6 + 8);                     /* (a run: merge_flag, merge_idx's first bin) */
					if (pred != HEVC_PRED_SKIP)
						merge = DECN(HEVC_CTX_MERGE_FLAG);
					if (j == 0)
						merge0 = merge;
					if (merge) {
						/* merge_idx: TR cMax MaxNumMergeCand - 1, bin 0 context coded, the rest bypass; inferred 0 */
						int idx = 0;

						if (merge_cmax > 0 && DECN(HEVC_CTX_MERGE_IDX)) {
							idx = 1;
							while (idx < merge_cmax && BYP())
								idx++;
						}
						if (__builtin_expect(hevc_mv_merge(&s->mvc, x, y, n, xp, yp, wp, hp, j, idx, &mv) != 0, 0))
							CQ_RET(hevc_fail(s->err, HEVC_E_STATE, "merge derivation failed (CTB %d)", s->ctb_addr));
					} else {
						int ipi = PRED_L0, ref[2] = { -1, -1 }, mvd[2][2] = { { 0, 0 }, { 0, 0 } }, mvp[2] = { 0, 0 };

						if (is_b) {
							/* inter_pred_idc (9.3.3.8): nPbW + nPbH != 12: L0 00, L1 01, BI 1 (bin 0 ctxInc CtDepth);
							   else L0 0, L1 1; the last bin ctxInc 4 */
							if (wp + hp != 12 && DEC(HEVC_CTX_INTER_PRED + depth))
								ipi = PRED_BI;
							else
								ipi = DEC(HEVC_CTX_INTER_PRED + 4) ? PRED_L1 : PRED_L0;
						}
						for (int li = 0; li < 2; li++) {
							const int nref = li ? nref1 : nref0;

							if (ipi == (li == 0 ? PRED_L1 : PRED_L0))
								continue;
							ref[li] = 0;
							if (nref > 1) {      /* ref_idx_lX: TR cMax num_ref_idx_active - 1, bins 0, 1 ctx */
								const int cmax = nref - 1;

								while (ref[li] < cmax && (ref[li] < 2 ? DEC(HEVC_CTX_REF_IDX + ref[li]) : BYP()))
									ref[li]++;
							}
							if ((li == 1) & mvd_l1_zero & (ipi == PRED_BI)) {
								mvd[1][0] = mvd[1][1] = 0;   /* MvdL1 = 0 */
							} else if ((r = mvd_coding_spu(s, E, mvd[li])) < 0) {
								CQ_RET(r);
							}
							mvp[li] = DEC(HEVC_CTX_MVP_FLAG);
						}
#ifdef __SPU__
						/* the motion as one quadword in a register (hevc_mvf's bytes: mv L0 0 .. 3, L1 4 .. 7, refIdx 8, 9,
						   DPB slot 10, 11, pred 12 - the SPU's byte order: big-endian halfwords), stored once below: no
						   byte read-modify-write per field */
						spe_u8 mq_ = spe_splat8(0);

						for (int li = 0; li < 2; li++) {
							int16_t pv[2];

							if (ref[li] < 0)
								continue;            /* (an unused list's bytes: set below, as for merge) */
							if (__builtin_expect(hevc_mv_amvp(&s->mvc, x, y, n, xp, yp, wp, hp, j, li, ref[li], mvp[li],
							                                  pv) != 0, 0))
								CQ_RET(hevc_fail(s->err, HEVC_E_STATE, "AMVP derivation failed (CTB %d)", s->ctb_addr));
							{
								/* 8.5.3.2.1: uLX = (mvpLX + mvdLX + 2^16) % 2^16, mvLX = uLX >= 2^15 ? uLX - 2^16 : uLX
								   (the two halfwords of a word, the first high: hevc_mvf's byte order on both machines) */
								const uint32_t mw = ((uint32_t)(pv[0] + mvd[li][0]) & 0xFFFFu) << 16 |
								                    ((uint32_t)(pv[1] + mvd[li][1]) & 0xFFFFu);
								const uint32_t rf = (uint32_t)ref[li] & 0xFFu, sl = (uint32_t)(uint8_t)s->se->ref_slot[li][ref[li]];
								const spe_u8 t = spe_u8_of32((spe_u32){ mw, mw, rf << 24 | rf << 16 | sl << 8 | sl,
								                                        (1u << li) << 24 });

								mq_ = spe_sel8(mq_, t, spe_maskb(li ? 0x0F50u : 0xF0A0u)) | (t & spe_maskb(0x0008u));
							}
						}
						mvw_store16(&mv, mq_);
#else
						for (int li = 0; li < 2; li++) {
							int16_t pv[2];

							if (ref[li] < 0)
								continue;            /* (an unused list's bytes: set below, as for merge) */
							if (__builtin_expect(hevc_mv_amvp(&s->mvc, x, y, n, xp, yp, wp, hp, j, li, ref[li], mvp[li],
							                                  pv) != 0, 0))
								CQ_RET(hevc_fail(s->err, HEVC_E_STATE, "AMVP derivation failed (CTB %d)", s->ctb_addr));
							/* 8.5.3.2.1: uLX = (mvpLX + mvdLX + 2^16) % 2^16, mvLX = uLX >= 2^15 ? uLX - 2^16 : uLX */
							mv.mv[li][0] = (int16_t)(uint16_t)((unsigned)(pv[0] + mvd[li][0]) & 0xFFFF);
							mv.mv[li][1] = (int16_t)(uint16_t)((unsigned)(pv[1] + mvd[li][1]) & 0xFFFF);
							mv.ref_idx[li] = (int8_t)ref[li];
							mv.ref_slot[li] = s->se->ref_slot[li][ref[li]];
							mv.pred |= (uint8_t)(1 << li);
						}
#endif
					}
#ifdef __SPU__
					{
						/* the motion's quadword read once (hevc_mvf's bytes: mv L0 0 .. 3, L1 4 .. 7, refIdx 8, 9, pred 12;
						   the SPU's: big-endian halfwords, as the record has them) and its fields taken from it */
						const spe_u8 v = mvw_q16(&mv);
						const uint32_t pr = spe_byte(v, 12), u0 = pr & 1u, u1 = (pr >> 1) & 1u;
						const uint32_t r0 = spe_byte(v, 8), r1 = spe_byte(v, 9);
						/* unused lists: no motion, reference index and slot -1 (bytes 0 .. 3, 8, 10 for L0; 4 .. 7,
						   9, 11 for L1) - hevc_mvf's bytes, as both machines lay them out */
						const spe_u8 mq = spe_sel8(v, (spe_u8){ 0, 0, 0, 0, 0, 0, 0, 0, 0xFF, 0xFF, 0xFF, 0xFF, 0, 0, 0, 0 },
						                           spe_maskb((0xF0A0u & (u0 - 1)) | (0x0F50u & (u1 - 1))));
						/* (refIdx as a byte: -1 is 255, at least num_ref_idx_active as the signed compare had it) */
						const int bad = !(pr & 3) | (u0 & (r0 >= (unsigned)nref0)) | (u1 & (r1 >= (unsigned)nref1));

						if (__builtin_expect(bad, 0))
							CQ_RET(hevc_fail(s->err, HEVC_E_STATE, "prediction unit without a valid reference (CTB %d)",
							                 s->ctb_addr));
						cq_set_mvf(nb, (xp - x_ctb) >> 2, (yp - y_ctb) >> 2, wp >> 2, hp >> 2, mq);
						{
							/* record: dir, refIdxL0 << 4 | refIdxL1, the motion vectors of the used lists (L0's when in
							   use, then L1's when in use): one shuffle of the header word and the motion's bytes */
							const uint32_t hd = pr << 24 | ((r0 & 15 & (0u - u0)) << 4 | (r1 & 15 & (0u - u1))) << 16;
							const spe_u8 p01 = { 16, 17, 0, 1, 2, 3, 4, 5, 6, 7, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80 };
							const spe_u8 p1 = { 16, 17, 4, 5, 6, 7, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80 };
							recq q;

							rq_open(&q, w);
							rq_put(&q, spe_shuf(v, spe_u8_of32(spe_promote32(hd)), spe_sel8(p1, p01, spe_maskb(0u - u0))),
							       2 + 4 * (u0 + u1));
							w = rq_close(&q);
						}
					}
#else
					{
						const uint32_t pr = mv.pred, u0 = pr & 1u, u1 = (pr >> 1) & 1u;
						/* unused lists: no motion, reference index and slot -1 (bytes 0 .. 3, 8, 10 for L0; 4 .. 7,
						   9, 11 for L1) - hevc_mvf's bytes, as both machines lay them out */
						const spe_u8 mq = spe_sel8(*(const spe_u8 *)(const void *)&mv,
						                           (spe_u8){ 0, 0, 0, 0, 0, 0, 0, 0, 0xFF, 0xFF, 0xFF, 0xFF, 0, 0, 0, 0 },
						                           spe_maskb((0xF0A0u & (u0 - 1)) | (0x0F50u & (u1 - 1))));
						const int bad = !(pr & 3) | (u0 & ((unsigned)mv.ref_idx[0] >= (unsigned)nref0)) |
						                (u1 & ((unsigned)mv.ref_idx[1] >= (unsigned)nref1));

						if (__builtin_expect(bad, 0))
							CQ_RET(hevc_fail(s->err, HEVC_E_STATE, "prediction unit without a valid reference (CTB %d)",
							                 s->ctb_addr));
						cq_set_mvf(nb, (xp - x_ctb) >> 2, (yp - y_ctb) >> 2, wp >> 2, hp >> 2, mq);
					}
					{
						/* record: dir, refIdxL0 << 4 | refIdxL1, the motion vectors of the used lists (one
						   quadword write: the bytes as words, big-endian on both machines) */
						const uint32_t u0 = mv.pred & 1u, u1 = (mv.pred >> 1) & 1u;
						const uint32_t m0 = (uint32_t)(uint16_t)mv.mv[0][0] << 16 | (uint16_t)mv.mv[0][1];
						const uint32_t m1 = (uint32_t)(uint16_t)mv.mv[1][0] << 16 | (uint16_t)mv.mv[1][1];
						const uint32_t a = cq_sel(m1, m0, 0u - u0);   /* the first list in use, then L1 when both are */
						const uint32_t hd = (uint32_t)mv.pred << 8 | ((uint32_t)mv.ref_idx[0] & 15 & (0u - u0)) << 4 |
						                    ((uint32_t)mv.ref_idx[1] & 15 & (0u - u1));
						recq q;

						rq_open(&q, w);
						rq_put(&q, spe_u8_of32((spe_u32){ hd << 16 | a >> 16, a << 16 | m1 >> 16, m1 << 16, 0 }),
						       2 + 4 * (u0 + u1));
						w = rq_close(&q);
					}
#endif
					if (__builtin_expect(++j >= npb, 1))
						break;
				}
				/* rqt_root_cbf (MODE_INTER but a merged 2Nx2N block; inferred 1, skip: 0) */
				if (pred != HEVC_PRED_SKIP) {
					tree = 1;
					if (!(part == HEVC_PART_2Nx2N && merge0))
						tree = DEC(HEVC_CTX_RQT_ROOT_CBF);
				}
			}

			/* ---- the transform tree (7.3.8.8) */
			if (tree) {
				uint8_t *const ntu_at = w;
				const int max_td = pred == HEVC_PRED_INTRA ? th_intra + intra_split : th_inter;
				/* interSplitFlag (7.4.9.8) at trafoDepth 0 */
				const int isplit = (th_inter == 0) & (pred == HEVC_PRED_INTER) & (part != HEVC_PART_2Nx2N);
				int split0, cb0, cr0, n_tu;
				uint32_t trec;                           /* (CQ_TU's record) */

				/* (residual_coding reads the coding unit's word 15 alone, CQ_RCF: the other words of CQ_CU are not made
				   here) */
				cuq.q[3] = spe_u32_of8(spe_rotq(spe_u8_of32(spe_promote32(CQ_RCF())), 4));
				w += 2;                              /* n_tu: written at the end */
				/* the root (trafoDepth 0, log2TrafoSize = log2CbSize >= 3): split_transform_flag present or inferred,
				   cbf_cb and cbf_cr always (trafoDepth 0) */
				split0 = (l > max_tb) | intra_split | isplit;
				NEED(4 * 6 + 8);                         /* (a run: split_transform_flag, cbf_cb, cbf_cr, cbf_luma) */
				if ((tu_lm >> l) & (max_td > 0) & !intra_split)
					split0 = DECN(HEVC_CTX_SPLIT_TU + 5 - l);
				cb0 = DECN(HEVC_CTX_CBF_CHROMA);
				cr0 = DECN(HEVC_CTX_CBF_CHROMA);
/* (the SPU's transform_skip_flags in one word, set by an or: a way without a residual block then changes nothing - no
   rare block that only zeroes a flag and jumps back) */
#ifdef __SPU__
#define CQ_TS_DECL()     uint32_t ts_ = 0
#define CQ_TS(v_, b_)    ts_ |= (uint32_t)(r & 1) << (b_)
#define CQ_TS_WORD()     ts_
#else
#define CQ_TS_DECL()     int ts_y = 0, ts_cb = 0, ts_cr = 0
#define CQ_TS(v_, b_)    v_ = r & 1
#define CQ_TS_WORD()     (uint32_t)(ts_y << 2 | ts_cb << 1 | ts_cr)
#endif
/* a transform unit (7.3.8.10) after its cbf_luma: cu_qp_delta, its residual blocks, its record (position, then
   log2TrafoSize - 2, cbfs, transform_skip_flags); tu_at: its record's two bytes, reserved */
#define CQ_TU(tx_, ty_, tl_, blk_, cb_, cr_, cbf_l_, tu_at_, c4_, sy_) do { \
	const int tx4_ = ((tx_) - x_ctb) >> 2, ty4_ = ((ty_) - y_ctb) >> 2; \
	/* scanIdx (7.4.9.11): the luma one sy_ (the caller's), the chroma one for log2TrafoSize 2 (rcs: CQ_RCF's) */ \
	const int sc_ = (int)((rcs >> 4) & 3 & (0u - (uint32_t)((tl_) <= 3))); \
	/* 4:2:0, log2TrafoSize 2: the chroma of the 8x8 parent sits in blkIdx 3 (hevc_rec.h) */ \
	const uint32_t chm_ = 0u - (uint32_t)(!(c4_) || (tl_) > 2 || (blk_) == 3); \
	CQ_TS_DECL();                                /* (transform_skip_flag: residual_coding's result) */ \
	/* cbfChroma: for log2TrafoSize 2 the parent's chroma cbfs count in all four TUs */ \
	if (__builtin_expect((cbf_l_) | (cb_) | (cr_), 1)) { \
		if (!(c4_) && __builtin_expect(qpd_on & !qg_coded, 0)) { \
			/* cu_qp_delta_abs (9.3.3.10): prefix TR cMax 5 (ctxInc 0, then 1), suffix EG0; sign bypass */ \
			int v = 0; \
			NEED(5 * 6 + 8);                     /* (a run: the prefix) */ \
			while (v < 5 && DECN(HEVC_CTX_QP_DELTA + (v ? 1 : 0))) \
				v++; \
			if (v == 5) { \
				const int32_t sfx = exp_golomb(E, 0, 16); \
				if (sfx < 0 || sfx > 64) \
					CQ_RET(FAIL("cu_qp_delta_abs out of range (CTB %d)", s->ctb_addr)); \
				v += sfx; \
			} \
			if (v && BYP()) \
				v = -v; \
			/* CuQpDeltaVal in -(26 + QpBdOffsetY / 2) .. +(25 + QpBdOffsetY / 2) */ \
			if (v < -26 || v > 25) \
				CQ_RET(FAIL("CuQpDeltaVal %d out of range (CTB %d)", v, s->ctb_addr)); \
			qg_coded = ~0u; \
			qp_delta = (uint32_t)v; \
		} \
		s->cab = e_; \
		if ((c4_) && __builtin_expect(qpd_on & !qg_coded, 0)) { \
			/* (the split transform trees': the same, on s->cab by a call - their copies of this macro small) */ \
			int qd_; \
			if (__builtin_expect((r = cq_qp_delta(s, &qd_)) < 0, 0)) \
				CQ_RET(r); \
			qg_coded = ~0u; \
			qp_delta = (uint32_t)qd_; \
		} \
		/* (the likely ways fall through: a residual block's call, then on with no jump back) */ \
		if (__builtin_expect(cbf_l_, 1)) { \
			if (__builtin_expect((r = residual_coding(s, &cuq.c, w, (tx_), (ty_), (tl_), 0, (sy_))) < 0, 0)) \
				CQ_RET(r); \
			w += r >> 1; \
			CQ_TS(ts_y, 2); \
		} \
		if (!(c4_) || (tl_) > 2) { \
			if (__builtin_expect(cb_, 1)) { \
				if (__builtin_expect((r = residual_coding(s, &cuq.c, w, (tx_), (ty_), (tl_) - 1, 1, sc_)) < 0, 0)) \
					CQ_RET(r); \
				w += r >> 1; \
				CQ_TS(ts_cb, 1); \
			} \
			if (__builtin_expect(cr_, 1)) { \
				if (__builtin_expect((r = residual_coding(s, &cuq.c, w, (tx_), (ty_), (tl_) - 1, 2, sc_)) < 0, 0)) \
					CQ_RET(r); \
				w += r >> 1; \
				CQ_TS(ts_cr, 0); \
			} \
		} else if ((blk_) == 3) { \
			const int xb_ = (tx_) & ~7, yb_ = (ty_) & ~7;   /* the 8x8 parent */ \
			if (__builtin_expect(cb_, 1)) { \
				if (__builtin_expect((r = residual_coding(s, &cuq.c, w, xb_, yb_, 2, 1, sc_)) < 0, 0)) \
					CQ_RET(r); \
				w += r >> 1; \
				CQ_TS(ts_cb, 1); \
			} \
			if (__builtin_expect(cr_, 1)) { \
				if (__builtin_expect((r = residual_coding(s, &cuq.c, w, xb_, yb_, 2, 2, sc_)) < 0, 0)) \
					CQ_RET(r); \
				w += r >> 1; \
				CQ_TS(ts_cr, 0); \
			} \
		} \
		/* (the words residual_coding changes: end and n_term stay) */ \
		e_.rs = s->cab.rs; \
		e_.v = s->cab.v; \
		e_.k = s->cab.k; \
		e_.pos = s->cab.pos; \
		e_.lim = s->cab.lim; \
		e_.n_ctx = s->cab.n_ctx; \
		e_.n_byp = s->cab.n_byp; \
		e_.n_sb = s->cab.n_sb; \
	} \
	trec = (uint32_t)(tx4_ << 4 | ty4_) << 8 | (uint32_t)((tl_) - 2) << 6 | (uint32_t)(cbf_l_) << 5 | \
	       ((uint32_t)((cb_) << 4 | (cr_) << 3) & chm_) | CQ_TS_WORD(); \
	if (c4_)                                     /* (the coding block's one unit: with n_tu, by the caller) */ \
		cq_store_u((tu_at_), spe_u8_of32(spe_promote32(trec << 16)), 2); \
	} while (0)
				if (__builtin_expect(!split0, 1)) {
					/* one transform unit, the coding block (its f4 flags go in with the coding unit's, below):
					   cbf_luma present for intra or with a chroma cbf */
					uint8_t *const tu_at = w;
					const int cbf_l = (pred == HEVC_PRED_INTRA || cb0 || cr0) ? DECN(HEVC_CTX_CBF_LUMA + 1) : 1;

					w += 2;
					tu_cbf = HEVC_F4_CBF & (0u - (uint32_t)cbf_l);
					CQ_TU(x, y, l, 0, cb0, cr0, cbf_l, tu_at, 0, (int)(rcs & 3 & (0u - (uint32_t)(l <= 3))));
					n_tu = 1;
					/* n_tu (1) and the unit's record, adjacent: one store */
					cq_store_u(ntu_at, spe_u8_of32(spe_promote32(1u << 16 | trec)), 4);
				} else if (l == 3) {
					/* an 8x8 coding block split: four 4x4 transform units (log2TrafoSize 2 <= MinTbLog2SizeY: no
					   split_transform_flag, the parent's chroma cbfs, its chroma in blkIdx 3), unrolled - the generic
					   walk below without its z-order steps and branches */
#define CQ_TU4(blk_) do { \
	const int tx_ = x + ((blk_) & 1) * 4, ty_ = y + ((blk_) >> 1) * 4; \
	const int cbf4_ = DEC(HEVC_CTX_CBF_LUMA); \
	uint8_t *const at4_ = w; \
	w += 2; \
	hevc_nbw_f4_or4(nb, x4 + ((blk_) & 1), y4 + ((blk_) >> 1), 1, 1, HEVC_F4_CBF & (0u - (uint32_t)cbf4_), \
	                HEVC_F4_TU_L, HEVC_F4_TU_T); \
	CQ_TU(tx_, ty_, 2, (blk_), cb0, cr0, cbf4_, at4_, 1, (int)((rcs >> (8 * (blk_))) & 3)); \
	} while (0)
					CQ_TU4(0);
					CQ_TU4(1);
					CQ_TU4(2);
					CQ_TU4(3);
#undef CQ_TU4
					n_tu = 4;
					tu_edge = 0;                     /* (the transform units have their own) */
				} else {
					/* the children: trafoDepth >= 1, walked in z-order (the parent's chroma cbfs on the path) */
					int tx = x, ty = y, tl = l - 1, td = 1;
					uint32_t pcbf = (uint32_t)(cb0 | cr0 << 1);   /* bits 2d, 2d + 1: cbf_cb, cbf_cr at depth d */

					n_tu = 0;
					for (;;) {
						const uint32_t pc = pcbf >> (2 * td - 2);   /* the parent's cbf_cb (bit 0), cbf_cr */
						int split_t, cb, cr;

						/* split_transform_flag present, else inferred (trafoDepth > 0: no interSplitFlag) */
						split_t = tl > max_tb;
						if (__builtin_expect((tl <= max_tb) & (tl > min_tb) & (td < max_td), 0))
							split_t = DEC(HEVC_CTX_SPLIT_TU + 5 - tl);
						/* cbf_cb, cbf_cr present where the parent's is 1 (log2TrafoSize > 2); 4:2:0, log2TrafoSize 2:
						   the parent's (inferred) */
						cb = (int)(pc & 1);
						cr = (int)(pc >> 1 & 1);
						if (__builtin_expect(tl > 2, 0)) {
							if (cb)
								cb = DEC(HEVC_CTX_CBF_CHROMA + td);
							if (cr)
								cr = DEC(HEVC_CTX_CBF_CHROMA + td);
						}
						if (__builtin_expect(split_t, 0)) {
							pcbf = (pcbf & ~(3u << (2 * td))) | (uint32_t)(cb | cr << 1) << (2 * td);
							td++;
							tl--;                        /* its first child: the same position */
							continue;
						}
						{
							/* cbf_luma: present (trafoDepth > 0) */
							const int blk = ((tx >> tl) & 1) | ((ty >> tl) & 1) << 1;
							const int cbf_l = DEC(HEVC_CTX_CBF_LUMA);
							uint8_t *const tu_at = w;

							w += 2;                      /* position, flags: written after its blocks */
							hevc_nbw_f4_or4(nb, (tx - x_ctb) >> 2, (ty - y_ctb) >> 2, 1 << (tl - 2), 1 << (tl - 2),
							                HEVC_F4_CBF & (0u - (uint32_t)cbf_l), HEVC_F4_TU_L, HEVC_F4_TU_T);
							CQ_TU(tx, ty, tl, blk, cb, cr, cbf_l, tu_at, 1,
							      (int)((rcs >> (8 * ((uint32_t)ty >> (l - 1) & 1) * 2 + 8 * ((uint32_t)tx >> (l - 1) & 1))) & 3 &
							            (0u - (uint32_t)(tl <= 3))));
							n_tu++;
						}
						/* the next node of the transform tree: the largest block at the z-order index after this one
						   (all four children of a node exist; 4x4 units of the coding block) */
						{
							const uint32_t z = cq_zpos((uint32_t)(tx - x) >> 2, (uint32_t)(ty - y) >> 2) +
							                   (1u << (2 * (tl - 2)));

							if (__builtin_expect(z >= 1u << (2 * (l - 2)), 0))
								break;
							tl = 2 + cq_zlevel(z, l - 2);
							td = l - tl;
							tx = x + (int)(cq_zx(z) << 2);
							ty = y + (int)(cq_zx(z >> 1) << 2);
						}
					}
					tu_edge = 0;                     /* (the transform units have their own) */
				}
#undef CQ_TU
				if (__builtin_expect(split0, 0))
					cq_store_u(ntu_at, spe_u8_of32(spe_promote32((uint32_t)n_tu << 16)), 2);
				n_tus += (uint32_t)n_tu;
			}

			/* ---- the coding unit's end: f4, QpY, the neighbour maps, the CU record's first bytes */
			{
				const uint32_t intra = cq_eqm((uint32_t)pred, HEVC_PRED_INTRA);
				const uint32_t all = HEVC_F4_DECODED | (HEVC_F4_INTRA & intra) |
				                     (HEVC_F4_NOFILT & (0u - (uint32_t)(bypass | (pcm & pcm_lfd))));

				/* (the second prediction block's column / row: cq_vs / cq_hs [part] * n4 / 4, the table as 2-bit fields
				   of a constant, n4 = 1 << (l - 2): no load, no multiply) */
				const int vs4 = (int)((((0xD0A0u >> (2 * part)) & 3) << l) >> 4);
				const int hs4 = (int)((((0x0D88u >> (2 * part)) & 3) << l) >> 4);

				cq_f4_cu(nb, x4, y4, n4, all | tu_cbf, vs4, hs4, tu_edge);
			}
			/* QpY (8.6.1): qPY_PRED of the quantisation group + CuQpDeltaVal, modulo 52 (8 bit: QpBdOffsetY 0) */
			{
				/* qPY_PRED of the group's first coding unit: qPY_PREV, and qPY_A / qPY_B left of / above (xQg, yQg)
				   when inside the CTB (as selects: the group's later coding units keep it). (xQg, yQg) is that first
				   coding unit's own position (a group's first node and its first children share it), so x, y */
				const uint32_t prev = cq_sel(last_qpy, (uint32_t)slice_qp, first_qg);
				const uint32_t qa = cq_sel(prev, qpl, ~cq_eqm((uint32_t)x & (uint32_t)cmask, 0));
				const uint32_t qb = cq_sel(prev, qpa, ~cq_eqm((uint32_t)y & (uint32_t)cmask, 0));

				first_qg &= qg_valid;
				qp_pred = cq_sel((qa + qb + 1) >> 1, qp_pred, qg_valid);
				qg_valid = ~0u;
			}
			{
				/* (x % 52 for x = qPY_PRED + CuQpDeltaVal + 52 in 26 .. 128) */
				const uint32_t t = qp_pred + qp_delta + 52;

				qpy = t - (52 & cq_ltu(51, t)) - (52 & cq_ltu(103, t));
			}
			last_qpy = qpy;
			{
				const spe_u8 mr = hevc_nbw_cols(y4, n4), mc = hevc_nbw_cols(x4, n4);   /* (byte shifts) */
				const spe_u8 vd = spe_splat8((unsigned)depth), vs = spe_splat8(pred == HEVC_PRED_SKIP);
				const spe_u8 vq = spe_splat8(qpy);
				/* IntraPredModeY: an intra 2Nx2N coding unit's mode, INTRA_DC for inter and PCM ones (NxN: its blocks'
				   are in already) */
				const spe_u8 um = spe_maskb(0u - (uint32_t)!intra_split);

				rctd = spe_sel8(rctd, vd, mr);
				cctd = spe_sel8(cctd, vd, mc);
				rskip = spe_sel8(rskip, vs, mr);
				cskip = spe_sel8(cskip, vs, mc);
				rqp = spe_sel8(rqp, vq, mr);
				cqp = spe_sel8(cqp, vq, mc);
				ripm = spe_sel8(ripm, spe_splat8(ipm0), mr & um);
				cipm = spe_sel8(cipm, spe_splat8(ipm0), mc & um);
			}
			{
				/* record: pred << 6 | part << 3 | bypass << 2 | pcm << 1 | tree; position and size; QpY */
				const uint32_t b0 = (uint32_t)(pred << 6 | part << 3 | bypass << 2 | pcm << 1 | tree);
				const uint32_t b1 = (uint32_t)((x4 >> 1) << 5 | (y4 >> 1) << 2 | (l - 3));

				cq_store_u(cu_rec, spe_u8_of32(spe_promote32(b0 << 24 | b1 << 16 | qpy << 8)), 3);
			}
			/* ---- the next node of the quadtree: the largest block at the z-order index after this coding unit (8x8
			   units of the CTB); one outside the picture is left out with its whole block (at the picture's edges).
			   (Found before the coding unit's end, so that the loop closes a long block: its branch gets a hint.) */
			{
				const int top = log2_ctb - 3;
				uint32_t t;

				nz = z + (1u << (2 * (l - 3)));
				t = cq_zt[nz & 63];
				nl = 3 + (int)(t & 0xFF);
				nx = x_ctb + (int)((t >> 8) & 0xFF);
				ny = y_ctb + (int)(t >> 16);
				if (__builtin_expect((nz >= 1u << (2 * top)) | (nx >= pic_w) | (ny >= pic_h), 0)) {
					for (;;) {
						if (nz >= 1u << (2 * top)) {
							fin = 1;             /* the CTB is done */
							break;
						}
						t = cq_zt[nz];
						nl = 3 + (int)(t & 0xFF);
						nx = x_ctb + (int)((t >> 8) & 0xFF);
						ny = y_ctb + (int)(t >> 16);
						if (nx < pic_w && ny < pic_h)
							break;
						nz += 1u << (2 * (t & 0xFF));
					}
				}
			}

			n_cu++;
			if (__builtin_expect(fin, 0))
				goto done;
			ctdl = spe_byte(rctd, (ny - y_ctb) >> 2);
			ctda = spe_byte(cctd, (nx - x_ctb) >> 2);
			skc = spe_byte(rskip, (ny - y_ctb) >> 2) + spe_byte(cskip, (nx - x_ctb) >> 2);
			qpl = spe_byte(rqp, (ny - y_ctb) >> 2);
			qpa = spe_byte(cqp, (nx - x_ctb) >> 2);
			x = nx;
			y = ny;
			l = nl;
			z = nz;
		}
	}
done:
	/* (cannot happen: coding blocks of 8x8 and more, each 8x8 unit of the CTB in one - checked once per CTB, not per
	   coding unit as the Mac model's coding_quadtree does) */
	if (__builtin_expect(n_cu > 64, 0))
		CQ_RET(hevc_fail(s->err, HEVC_E_STATE, "more than 64 coding units in CTB %d", s->ctb_addr));
	nb->cu_rows[HEVC_NBW_CTD] = rctd;
	nb->cu_rows[HEVC_NBW_SKIP] = rskip;
	nb->cu_rows[HEVC_NBW_IPM] = ripm;
	nb->cu_rows[HEVC_NBW_QP] = rqp;
	nb->cu_cols[HEVC_NBW_CTD] = cctd;
	nb->cu_cols[HEVC_NBW_SKIP] = cskip;
	nb->cu_cols[HEVC_NBW_IPM] = cipm;
	nb->cu_cols[HEVC_NBW_QP] = cqp;
	s->first_qg = first_qg != 0;
	s->last_qpy = (int)last_qpy;
	r = 0;
cq_exit:
	s->cab = e_;
	s->wp = w;
	s->n_cu = n_cu;
	s->cus += (uint32_t)n_cu;
	s->tus += n_tus;
	return r;
#undef CQ_RET
#undef CQ_CU
}
#endif /* HEVC_SPU */

/* ---- context variables at the start of a slice segment or of a CTB row with WPP (9.3.1, 9.3.2.1) ------------------- */
/* the context variables to their WPP storage or back (the SPU's: quadwords, no library call) */
static void ctx_copy(hevc_ctx_t *dst, const hevc_ctx_t *src)
{
#ifdef HEVC_SPU
	/* (loads before stores: as far as GCC knows each store could change what the next load reads) */
	_Static_assert(HEVC_CTX_ALLOC % 8 == 0, "contexts in eights");
	for (int i = 0; i < HEVC_CTX_ALLOC; i += 8) {
		const hevc_ctx_t a = src[i], b = src[i + 1], c = src[i + 2], d = src[i + 3];
		const hevc_ctx_t e = src[i + 4], f = src[i + 5], g = src[i + 6], h = src[i + 7];

		dst[i] = a;
		dst[i + 1] = b;
		dst[i + 2] = c;
		dst[i + 3] = d;
		dst[i + 4] = e;
		dst[i + 5] = f;
		dst[i + 6] = g;
		dst[i + 7] = h;
	}
#else
	memcpy(dst, src, sizeof(hevc_ctx_t) * HEVC_CTX_ALLOC);
#endif
}

static void contexts_for_ctb(pst *s)
{
	if (s->ctb_addr != 0 && s->prm->entropy_sync && s->x_ctb == 0) {
		/* the spatial neighbour T (x0 + CtbSizeY, y0 - CtbSizeY), availability by 6.4.1: synchronise (9.3.2.4)
		   with TableStateIdxWpp / TableMpsValWpp, else initialise */
		if (hevc_nb_avail_zs(s->nb, s->x_ctb, s->y_ctb, s->x_ctb + s->ctb_size, s->y_ctb - s->ctb_size)) {
			ctx_copy(s->ctx, s->ctx_wpp);
			return;
		}
	}
	/* the first CTB in the tile, a CTB row without T, or the start of an (independent) slice segment */
	hevc_cabac_init_contexts(s->ctx, s->init_type, s->slice_qp);
}

/* ---- substreams (7.3.8.1, 9.3.2.5, 9.3.4.3.5) ---------------------------------------------------------------------- */
static int start_substream(pst *s, int k)
{
	s->sub = k;
	s->sub_start = k == 0 ? 0 : s->entry[k - 1];
	s->sub_end = k + 1 < s->n_sub ? s->entry[k] : s->size;
	if (eng_start(s, s->sub_start, s->sub_end) < 0)
		return FAIL("ivlOffset 510 or 511 at the start of substream %d", k);
	return 0;
}

/* After end_of_slice_segment_flag or end_of_subset_one_bit (DecodeTerminate 1): the last bit the arithmetic decoder
   read is rbsp_stop_one_bit / alignment_bit_equal_to_one, the bits after it up to the byte boundary are 0. That byte
   is the last byte of the substream (the next one starts at its entry point); after the last substream only
   cabac_zero_words (0x0000) may follow. */
static int end_substream(pst *s, int last)
{
	const uint32_t bit = eng_bit(s);
	const uint32_t b = (bit - 1) >> 3;

	if (b >= s->sub_end)
		return FAIL("substream %d: the arithmetic decoder read %u bits past its end", s->sub, bit - s->sub_end * 8);
	if (((SRC_BYTE(s, b) << ((bit - 1) & 7)) & 0xFF) != 0x80)
		return FAIL("substream %d: no stop / alignment bit pattern after the last CABAC bit (byte %u: %02x)", s->sub, b,
		            SRC_BYTE(s, b));
	if (!last) {
		if (b + 1 != s->sub_end)
			return FAIL("substream %d ends at byte %u, its entry point is %u", s->sub, b + 1, s->sub_end);
		return 0;
	}
	for (uint32_t i = b + 1; i < s->size; i++)
		if (SRC_BYTE(s, i))
			return FAIL("slice segment data: byte %u after rbsp_slice_segment_trailing_bits is %02x", i, SRC_BYTE(s, i));
	if ((s->size - b - 1) & 1)
		return FAIL("slice segment data: %u zero bytes after the trailing bits (cabac_zero_word is 0x0000)",
		            s->size - b - 1);
	return 0;
}

/* ---- coding tree unit (7.3.8.2) ------------------------------------------------------------------------------------- */
#ifdef HEVC_SPU
/* the SPU's: sao_syntax's syntax with hevc_sao_ctb's bytes in two quadword registers (byte i of q0 / q1: byte i /
   16 + i of the struct; a merge copies the window's quadwords), the CTU record's first 24 bytes from them in two
   quadword writes */
CQ_INLINE spe_u8 cq_ins8(spe_u8 q, int i, uint32_t v)            /* byte i (0 .. 15) of q = v */
{
	return spe_sel8(q, spe_splat8(v), spe_maskb(0x8000u >> i));
}

static int coding_tree_unit(pst *s)
{
	const hevc_eprm *const prm = s->prm;
	hevc_nb *const nb = s->nb;
	uint8_t *const hdr = s->wp;
	spe_u8 q0 = spe_splat8(0), q1 = spe_splat8(0);
	uint8_t bs[64] __attribute__((aligned(16)));
	int r;

	if (prm->sao_luma || prm->sao_chroma) {
		/* ---- SAO (7.3.8.3, 7.4.9.3): leftCtbInSliceSeg = CtbAddrInRs > SliceAddrRs, upCtbInSliceSeg =
		   CtbAddrInRs - PicWidthInCtbsY >= SliceAddrRs; one tile: leftCtbInTile and upCtbInTile are 1 */
		int merge_left = 0, merge_up = 0;
		ENGINE_LOCAL(s);

		if (s->cx > 0 && (uint32_t)s->ctb_addr > s->slice_addr)
			merge_left = DEC(HEVC_CTX_SAO_MERGE);
		if (s->cy > 0 && !merge_left && s->ctb_addr - prm->pic_w_ctb >= (int)s->slice_addr)
			merge_up = DEC(HEVC_CTX_SAO_MERGE);
		if (merge_left | merge_up) {
			const hevc_nbw_sao *const m = merge_left ? &nb->sao_left : &nb->sao_line[nb->cx];

			q0 = m->q[0];
			q1 = m->q[1];
		} else {
			uint32_t t1 = 0, eo1 = 0;

			for (int c = 0; c < 3; c++) {
				uint32_t t, a[4];

				if (!(c == 0 ? prm->sao_luma : prm->sao_chroma))
					continue;                    /* SaoTypeIdx inferred 0 */
				if (c < 2)                       /* sao_type_idx_luma / _chroma: TR cMax 2, bin 1 bypass */
					t = DEC(HEVC_CTX_SAO_TYPE) ? (BYP() ? 2u : 1u) : 0u;
				else
					t = t1;                      /* Cr shares SaoTypeIdx with Cb */
				if (c == 1)
					t1 = t;
				q0 = cq_ins8(q0, c, t);           /* type[c] */
				if (t == 0)
					continue;
				/* sao_offset_abs: TR, cMax = (1 << (Min(bitDepth, 10) - 5)) - 1 = 7 for 8 bit, bypass */
				for (int i = 0; i < 4; i++) {
					uint32_t v = 0;

					while (v < 7 && BYP())
						v++;
					a[i] = v;
				}
				if (t == 1) {                    /* band offset: signs, then sao_band_position FL 5 */
					for (int i = 0; i < 4; i++)
						if (a[i] && BYP())
							a[i] = 0u - a[i];
					q0 = cq_ins8(q0, 3 + c, BYPN(5));                 /* band_pos[c] */
				} else {                         /* edge offset: + + - -, sao_eo_class FL 2 (Cr: Cb's) */
					const uint32_t eo = c < 2 ? BYPN(2) : eo1;

					if (c == 1)
						eo1 = eo;
					a[2] = 0u - a[2];
					a[3] = 0u - a[3];
					q0 = cq_ins8(q0, 6 + c, eo);                      /* eo_class[c] */
				}
				for (int i = 0; i < 4; i++) {    /* offset[c][i]: byte 9 + 4c + i */
					const int b = 9 + 4 * c + i;

					if (b < 16)
						q0 = cq_ins8(q0, b, a[i] & 0xFF);
					else
						q1 = cq_ins8(q1, b - 16, a[i] & 0xFF);
				}
			}
		}
		ENGINE_SAVE(s);
	}
	hevc_nbw_sao_putq(nb, q0, q1);
	{
		/* record: 0xC7, slice, ctb_addr (u16), n_cu (patched), 0; SAO of Y, Cb, Cr: type, param (band position for
		   type 1, SaoEoClass for type 2, else 0), offsets[4] */
		const spe_u8 z = spe_splat8(0);
		const spe_u8 band = spe_shuf(q0, q0, (spe_u8){ 3, 4, 5, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80,
		                                                0x80, 0x80, 0x80, 0x80 });
		const spe_u8 eo = spe_shuf(q0, q0, (spe_u8){ 6, 7, 8, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80,
		                                              0x80, 0x80, 0x80, 0x80 });
		const spe_u8 par = spe_sel8(eo, band, spe_ceq8(q0, spe_splat8(1))) & ~spe_ceq8(q0, z);   /* (bytes 0 .. 2) */
		const uint32_t h = (uint32_t)HEVC_REC_CTU << 24 | ((uint32_t)s->slice_idx & 0xFF) << 16 |
		                   ((uint32_t)s->ctb_addr & 0xFFFF);
		/* p: bytes 0 .. 2 the params, 3 .. 7 q1's bytes 0 .. 4, 8 .. 11 the header word, 12 .. 15 zero */
		const spe_u8 p2 = spe_shuf(par, q1, (spe_u8){ 0, 1, 2, 0x10, 0x11, 0x12, 0x13, 0x14, 0x80, 0x80, 0x80, 0x80,
		                                               0x80, 0x80, 0x80, 0x80 });
		const spe_u8 p = spe_shuf(p2, spe_u8_of32(spe_promote32(h)), (spe_u8){ 0, 1, 2, 3, 4, 5, 6, 7, 0x10, 0x11, 0x12,
		                                                                        0x13, 0x80, 0x80, 0x80, 0x80 });

		cq_store_u(hdr, spe_shuf(p, q0, (spe_u8){ 8, 9, 10, 11, 12, 13, 0x10, 0, 0x19, 0x1A, 0x1B, 0x1C, 0x11, 1, 0x1D,
		                                           0x1E }), 16);
		cq_store_u(hdr + 16, spe_shuf(p, q0, (spe_u8){ 0x1F, 3, 0x12, 2, 4, 5, 6, 7, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80,
		                                                0x80, 0x80 }), 8);
	}
	s->wp = hdr + HEVC_REC_CTU_HDR;
	s->n_cu = 0;
	if ((r = ctu_tree_spu(s)) < 0)
		return r;
	hdr[4] = (uint8_t)s->n_cu;
	hevc_bs_ctb(NULL, NULL, NULL, s->ctb_addr, bs);
	if (__builtin_expect(s->log2_ctb == 6, 1)) {
		/* rq_copy of the 64 bytes of a 64x64 CTB, unrolled: five quadwords (the fifth's bytes past the map are
		   free: the records go on there) */
		spe_u8 *const q = (spe_u8 *)(void *)((uintptr_t)s->wp & ~(uintptr_t)15);
		const int o = (int)((uintptr_t)s->wp & 15);
		const spe_u8 pat = spe_splat8(0x10 - o) + (spe_u8){ 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15 };
		const spe_u8 *const src = (const spe_u8 *)(const void *)bs;
		const spe_u8 s0 = src[0], s1 = src[1], s2 = src[2], s3 = src[3], q0 = q[0];

		_Static_assert(sizeof(bs) == 64, "the BS map of a 64x64 CTB");
		q[0] = spe_sel8(q0, spe_shuf(s0, s0, pat), spe_bytes(o, 16 - o));
		q[1] = spe_shuf(s0, s1, pat);
		q[2] = spe_shuf(s1, s2, pat);
		q[3] = spe_shuf(s2, s3, pat);
		q[4] = spe_shuf(s3, s3, pat);
		s->wp += 64;
	} else {
		s->wp = rq_copy(s->wp, (const spe_u8 *)(const void *)bs, (int)hevc_rec_bs_bytes(s->log2_ctb));
	}
	s->ctus++;
	/* 9.3.2.3 storage for WPP after the CTU with CtbAddrInRs % PicWidthInCtbsY == 1 */
	if (prm->entropy_sync && s->cx == 1)
		ctx_copy(s->ctx_wpp, s->ctx);
	return 0;
}
#else
static int coding_tree_unit(pst *s)
{
	hevc_sao_ctb sao;
	uint8_t bs[64] __attribute__((aligned(16)));     /* (the SPU's BS: quadwords) */
	const rec_at hdr = RW_AT(s);
	int r;

	RW_U8(s, HEVC_REC_CTU);
	RW_U8(s, (unsigned)s->slice_idx);
	RW_U16(s, (unsigned)s->ctb_addr);
	RW_U8(s, 0);                                     /* n_cu, patched */
	RW_U8(s, 0);
	if (s->prm->sao_luma || s->prm->sao_chroma) {
		if ((r = sao_syntax(s, s->x_ctb >> s->log2_ctb, s->y_ctb >> s->log2_ctb, &sao)) < 0)
			return r;
	} else {
		memset(&sao, 0, sizeof(sao));
	}
	hevc_nb_sao_put(s->nb, &sao);
	for (int c = 0; c < 3; c++) {
		RW_U8(s, sao.type[c]);
		RW_U8(s, sao.type[c] == 1 ? sao.band_pos[c] : sao.type[c] == 2 ? sao.eo_class[c] : 0);
		for (int i = 0; i < 4; i++)
			RW_U8(s, (uint8_t)sao.offset[c][i]);
	}
	s->n_cu = 0;
	if ((r = coding_quadtree(s, s->x_ctb, s->y_ctb, s->log2_ctb, 0)) < 0)
		return r;
	RW_PUT8(s, hdr + 4, (unsigned)s->n_cu);
	hevc_bs_ctb(s->mvc.sps, s->mvc.pps, s->nb->maps, s->ctb_addr, bs);
	for (size_t i = 0; i < hevc_rec_bs_bytes(s->log2_ctb); i++)
		RW_U8(s, bs[i]);
	s->ctus++;
	/* 9.3.2.3 storage for WPP after the CTU with CtbAddrInRs % PicWidthInCtbsY == 1 */
	if (s->prm->entropy_sync && s->cx == 1)
		ctx_copy(s->ctx_wpp, s->ctx);
	return 0;
}
#endif

/* ---- slice_segment_data (7.3.8.1): both builds ---------------------------------------------------------------- */
/* the parser state of slice segment slice_idx from the parameter block (the build's fields are the caller's) */
static void pst_setup(pst *s, const hevc_eprm *prm, const hevc_slice_ent *se, const uint32_t *entry, uint32_t size,
                      int slice_idx, hevc_err *err)
{
	s->prm = prm;
	s->se = se;
	s->entry = entry;
	s->err = err;
	s->slice_idx = slice_idx;
	s->slice_addr = prm->segment_addr;               /* independent slice segment: SliceAddrRs */
	s->slice_type = prm->slice_type;
	s->slice_qp = prm->slice_qp;
	s->init_type = prm->init_type;
	s->log2_ctb = prm->log2_ctb;
	s->ctb_size = 1 << prm->log2_ctb;
	s->log2_qg = prm->log2_ctb - (prm->cu_qp_delta ? prm->diff_cu_qp_delta_depth : 0);
	s->size = size;
	s->n_sub = prm->num_entry_points + 1;
	s->mvc.se = se;
	s->mvc.cur_poc = prm->cur_poc;
	s->mvc.col_poc = prm->col_poc;
#ifdef HEVC_SPU
	s->rc_pf = (uint32_t)!!prm->sign_data_hiding << 2 | (uint32_t)!!prm->transform_skip << 3;
#endif
}

/* the CTBs of the slice segment; *n_ctb: CTBs started. Returns 0, or the negative HEVC_E_* of the first error with
   decode_twice set when the first error was a CTB decoded before (the Mac model's maps detect it) */
static int parse_segment(pst *s, int *n_ctb, int *decoded_twice)
{
	const hevc_eprm *prm = s->prm;
	int r;

	*n_ctb = 0;
	*decoded_twice = 0;
	if ((r = start_substream(s, 0)) < 0)
		return r;
	s->first_qg = 1;                                 /* the first quantisation group of the slice */
	s->last_qpy = s->slice_qp;
	s->ctb_addr = (int)prm->segment_addr;
	s->cx = s->ctb_addr % prm->pic_w_ctb;            /* (the one division of the slice segment) */
	s->cy = s->ctb_addr / prm->pic_w_ctb;
	for (;;) {
		int eos;

#ifdef HEVC_SPU
		if (hevc_nbw_ctb_begin_spu(s->nb, s->ctb_addr, s->cx, s->cy) < 0) {
#else
		if (hevc_nb_ctb_begin(s->nb, s->ctb_addr, s->cx, s->cy, s->slice_idx) < 0) {
#endif
			*decoded_twice = 1;
			return hevc_fail(s->err, HEVC_E_BITSTREAM, "CTB %d decoded twice", s->ctb_addr);
		}
		s->x_ctb = s->cx << s->log2_ctb;
		s->y_ctb = s->cy << s->log2_ctb;
#ifdef HEVC_SPU
		if ((r = hevc_spu_ctb_begin(&s->wp, s->ctb_addr)) < 0)
			break;
#endif
		if (s->ctb_addr == (int)prm->segment_addr || (prm->entropy_sync && s->x_ctb == 0))
			contexts_for_ctb(s);
		if (prm->entropy_sync && s->x_ctb == 0)
			s->first_qg = 1;                         /* the first quantisation group of a CTB row (WPP) */
		if ((r = coding_tree_unit(s)) < 0)
			break;
#ifdef HEVC_SPU
		if ((r = hevc_spu_ctb_end(&s->wp, s->ctb_addr)) < 0)
			break;
#endif
#ifdef HEVC_SPU
		hevc_nbw_ctb_end_spu(s->nb);
#else
		hevc_nb_ctb_end(s->nb);
#endif
		eos = hevc_cabac_terminate(&s->cab);         /* end_of_slice_segment_flag */
		s->ctb_addr++;
		if (++s->cx == prm->pic_w_ctb) {
			s->cx = 0;
			s->cy++;
		}
		(*n_ctb)++;
		if (eos) {
			if (s->sub != s->n_sub - 1) {
				r = FAIL("slice segment ends in substream %d of %d", s->sub + 1, s->n_sub);
				break;
			}
			r = end_substream(s, 1);
			break;
		}
		if (s->ctb_addr >= (int)prm->pic_size_ctb) {
			r = FAIL("end_of_slice_segment_flag is 0 after the last CTB of the picture");
			break;
		}
		if (prm->entropy_sync && s->cx == 0) {
			if (!hevc_cabac_terminate(&s->cab)) {    /* end_of_subset_one_bit, byte_alignment() */
				r = FAIL("end_of_subset_one_bit is 0 (CTB %d)", s->ctb_addr);
				break;
			}
			if ((r = end_substream(s, 0)) < 0)
				break;
			if (s->sub + 1 >= s->n_sub) {
				r = FAIL("no entry point for the substream of CTB row %d", s->cy);
				break;
			}
			if ((r = start_substream(s, s->sub + 1)) < 0)
				break;
		}
	}
	return r;
}

/* ---- the parameter block (PPU side) -------------------------------------------------------------------------- */
#ifndef HEVC_SPU
int hevc_eprm_fill(hevc_eprm *p, const hevc_sps *sps, const hevc_pps *pps, const hevc_slice_hdr *sh,
                   const hevc_slice_ent *se, int cur_poc, const hevc_pic *col_pic, size_t size, hevc_err *err)
{
	const int w_ctb = (sps->pic_w + (1 << sps->log2_ctb) - 1) >> sps->log2_ctb;
	const int h_ctb = (sps->pic_h + (1 << sps->log2_ctb) - 1) >> sps->log2_ctb;

	memset(p, 0, sizeof(*p));
	if (sps->log2_ctb < 4 || sps->log2_ctb > 6 || sps->log2_min_cb < 3 || sps->log2_min_cb > sps->log2_ctb ||
	    (sps->pic_w >> sps->log2_min_cb) << sps->log2_min_cb != sps->pic_w ||
	    (sps->pic_h >> sps->log2_min_cb) << sps->log2_min_cb != sps->pic_h || sps->pic_w < 1 || sps->pic_h < 1 ||
	    sps->pic_w > HEVC_MAX_W || sps->pic_h > HEVC_MAX_H || w_ctb != sps->pic_w_ctb || h_ctb != sps->pic_h_ctb ||
	    w_ctb * h_ctb != sps->pic_size_ctb || sps->log2_min_tb < 2 || sps->log2_min_tb > sps->log2_max_tb ||
	    sps->log2_max_tb > 5)
		return hevc_fail(err, HEVC_E_UNSUPPORTED, "picture %dx%d, CTB %d, min CB %d", sps->pic_w, sps->pic_h,
		                 1 << sps->log2_ctb, 1 << sps->log2_min_cb);
	if (sps->chroma_format_idc != 1 || sps->bit_depth != 8 || sps->bit_depth_c != 8)
		return hevc_fail(err, HEVC_E_UNSUPPORTED, "only 8-bit 4:2:0 (Main)");
	if (pps->tiles)
		return hevc_fail(err, HEVC_E_UNSUPPORTED, "tiles");
	if (sh->dependent)
		return hevc_fail(err, HEVC_E_UNSUPPORTED, "dependent slice segments");
	if (size > 0x7FFFFFFFu)
		return hevc_fail(err, HEVC_E_UNSUPPORTED, "slice segment data of %zu bytes", size);
	if (sh->segment_addr < 0 || sh->segment_addr >= sps->pic_size_ctb)
		return hevc_fail(err, HEVC_E_BITSTREAM, "slice_segment_address %d", sh->segment_addr);
	if (sh->num_entry_points < 0 || sh->num_entry_points > HEVC_MAX_ENTRY ||
	    (!pps->entropy_sync && sh->num_entry_points != 0))
		return hevc_fail(err, HEVC_E_BITSTREAM, "%d entry points", sh->num_entry_points);
	for (int i = 0; i < sh->num_entry_points; i++)
		if (sh->entry_point[i] <= (i ? sh->entry_point[i - 1] : 0) || sh->entry_point[i] >= size)
			return hevc_fail(err, HEVC_E_BITSTREAM, "entry point %d at byte %u of %zu", i + 1, sh->entry_point[i],
			                 size);
	if (sh->type == HEVC_SLICE_B ? (sh->num_ref_idx[0] < 1 || sh->num_ref_idx[1] < 1) :
	    sh->type == HEVC_SLICE_P ? sh->num_ref_idx[0] < 1 : 0)
		return hevc_fail(err, HEVC_E_STATE, "slice without active references");
	if (sh->type != HEVC_SLICE_I && (sh->max_num_merge_cand < 1 || sh->max_num_merge_cand > 5))
		return hevc_fail(err, HEVC_E_STATE, "MaxNumMergeCand %d", sh->max_num_merge_cand);
	if (sh->qp < 0 || sh->qp > 51)
		return hevc_fail(err, HEVC_E_STATE, "SliceQpY %d", sh->qp);
	if (se->slice_addr_rs != (uint32_t)sh->segment_addr)
		return hevc_fail(err, HEVC_E_STATE, "slice table: SliceAddrRs %u, slice segment address %u", se->slice_addr_rs,
		                 (uint32_t)sh->segment_addr);
	if (sh->num_ref_idx[0] > HEVC_MAX_REFS || sh->num_ref_idx[1] > HEVC_MAX_REFS || sh->num_ref_idx[0] < 0 ||
	    sh->num_ref_idx[1] < 0)
		return hevc_fail(err, HEVC_E_STATE, "%d / %d active references", sh->num_ref_idx[0], sh->num_ref_idx[1]);
	p->pic_w = (uint16_t)sps->pic_w;
	p->pic_h = (uint16_t)sps->pic_h;
	p->pic_w_ctb = (uint16_t)w_ctb;
	p->pic_h_ctb = (uint16_t)h_ctb;
	p->pic_size_ctb = (uint32_t)sps->pic_size_ctb;
	p->log2_ctb = (uint8_t)sps->log2_ctb;
	p->log2_min_cb = (uint8_t)sps->log2_min_cb;
	p->log2_min_tb = (uint8_t)sps->log2_min_tb;
	p->log2_max_tb = (uint8_t)sps->log2_max_tb;
	p->max_th_depth_inter = (uint8_t)sps->max_th_depth_inter;
	p->max_th_depth_intra = (uint8_t)sps->max_th_depth_intra;
	p->amp = (uint8_t)!!sps->amp;
	p->pcm = (uint8_t)!!sps->pcm;
	p->pcm_bit_depth = (uint8_t)sps->pcm_bit_depth;
	p->pcm_bit_depth_c = (uint8_t)sps->pcm_bit_depth_c;
	p->log2_min_pcm = (uint8_t)sps->log2_min_pcm;
	p->log2_max_pcm = (uint8_t)sps->log2_max_pcm;
	p->pcm_loop_filter_disabled = (uint8_t)!!sps->pcm_loop_filter_disabled;
	p->sign_data_hiding = (uint8_t)!!pps->sign_data_hiding;
	p->transform_skip = (uint8_t)!!pps->transform_skip;
	p->cu_qp_delta = (uint8_t)!!pps->cu_qp_delta;
	p->diff_cu_qp_delta_depth = (uint8_t)pps->diff_cu_qp_delta_depth;
	p->transquant_bypass = (uint8_t)!!pps->transquant_bypass;
	p->entropy_sync = (uint8_t)!!pps->entropy_sync;
	p->log2_parallel_merge_level = (uint8_t)pps->log2_parallel_merge_level;
	p->slice_type = (uint8_t)sh->type;
	p->slice_qp = (uint8_t)sh->qp;
	p->init_type = (uint8_t)hevc_cabac_init_type(sh->type, sh->cabac_init_flag);
	p->sao_luma = (uint8_t)!!sh->sao_luma;
	p->sao_chroma = (uint8_t)!!sh->sao_chroma;
	p->max_num_merge_cand = (uint8_t)sh->max_num_merge_cand;
	p->mvd_l1_zero = (uint8_t)!!sh->mvd_l1_zero;
	p->tmvp = (uint8_t)(col_pic && col_pic->col);
	p->num_ref_idx[0] = (uint8_t)sh->num_ref_idx[0];
	p->num_ref_idx[1] = (uint8_t)sh->num_ref_idx[1];
	p->num_entry_points = (uint16_t)sh->num_entry_points;
	p->segment_addr = (uint32_t)sh->segment_addr;
	p->cur_poc = cur_poc;
	p->col_poc = col_pic ? col_pic->poc : 0;
	return HEVC_OK;
}

int hevc_ejob_prepare(hevc_ejob *j, const hevc_entropy_job *ej, const hevc_ejob_mem *m, hevc_err *err)
{
	const hevc_sps *sps = ej->sps;
	int r;

	if (ej->slice_idx < 0 || ej->slice_idx >= HEVC_MAX_SLICES)
		return hevc_fail(err, HEVC_E_STATE, "slice index %d", ej->slice_idx);
	memset(j, 0, HEVC_EJOB_HEAD);
	if ((r = hevc_eprm_fill(&j->prm, sps, ej->pps, ej->sh, &ej->slices[ej->slice_idx], ej->cur_poc, ej->col_pic,
	                        ej->size, err)) < 0)
		return r;
	if (!ej->cur || !ej->cur->col || ej->cur->col_w != (sps->pic_w + 15) / 16 ||
	    (j->prm.tmvp && ej->col_pic->col_w != ej->cur->col_w))
		return hevc_fail(err, HEVC_E_STATE, "entropy job: TMVP motion arrays");
	if (ej->rec->overflow || ej->rec->pos > ej->rec->cap || (ej->rec->cap & 15) || ej->rec->cap > 0xFFFFFFF0u)
		return hevc_fail(err, HEVC_E_STATE, "entropy job: record buffer (%zu of %zu bytes)", ej->rec->pos,
		                 ej->rec->cap);
	if ((m->data_ea & 15) || (m->data_dma & 15) || m->data_dma < ej->size || (m->rec_ea & 15) ||
	    (m->result_ea & 127) || (m->bnd_ea & 127) || !m->bnd_ea || (m->cur_col_ea & 15) ||
	    (j->prm.tmvp && (m->col_ea & 15)))
		return hevc_fail(err, HEVC_E_STATE, "entropy job: buffer addresses not aligned");
	j->magic = HEVC_EJOB_MAGIC;
	j->version = HEVC_EJOB_VERSION;
	j->seq = m->seq;
	j->flags = m->flags | (ej->slice_idx == 0 ? HEVC_EJOB_FIRST : 0u);
	j->slice_idx = (uint32_t)ej->slice_idx;
	j->n_entry = j->prm.num_entry_points;
	j->pic_seq = m->pic_seq;
	j->data_ea = m->data_ea;
	j->data_size = (uint32_t)ej->size;
	j->data_dma = m->data_dma;
	j->rec_ea = m->rec_ea;
	j->rec_pos = (uint32_t)ej->rec->pos;
	j->rec_cap = (uint32_t)ej->rec->cap;
	j->col_ea = j->prm.tmvp ? m->col_ea : 0;
	j->cur_col_ea = m->cur_col_ea;
	j->col_w = (uint32_t)ej->cur->col_w;
	j->col_h = (uint32_t)((sps->pic_h + 15) / 16);
	j->bnd_ea = m->bnd_ea;
	j->result_ea = m->result_ea;
	j->se = ej->slices[ej->slice_idx];
	for (uint32_t i = 0; i < j->n_entry; i++)
		j->entry[i] = ej->sh->entry_point[i];
	return HEVC_OK;
}

int hevc_ejob_finish(const hevc_eres *r, const hevc_ejob *j, const hevc_entropy_job *ej, hevc_err *err)
{
	hevc_recw *w = ej->rec;
	char msg[sizeof(r->msg) + 1];

	if (r->magic != HEVC_ERES_MAGIC || r->seq != j->seq)
		return hevc_fail(err, HEVC_E_STATE, "entropy job %u: no result (magic %08x, seq %u)", j->seq, r->magic, r->seq);
	ej->slices[j->slice_idx].num_ctb = r->num_ctb;
	if (r->status == HEVC_ERES_OK) {
		if (r->rec_bytes > w->cap - w->pos)
			return hevc_fail(err, HEVC_E_STATE, "entropy job %u: %u record bytes at %zu of %zu", j->seq, r->rec_bytes,
			                 w->pos, w->cap);
		w->pos += r->rec_bytes;
		return HEVC_OK;
	}
	memcpy(msg, r->msg, sizeof(r->msg));
	msg[sizeof(r->msg)] = 0;
	if (r->status == HEVC_ERES_REC_FULL) {
		w->overflow = 1;
		return hevc_fail(err, HEVC_E_MEMORY, "records of the slice segment at CTB %u do not fit the record buffer of "
		                 "%zu bytes (%s)", j->prm.segment_addr, w->cap, msg);
	}
	if (r->status == HEVC_ERES_PARSE)
		return hevc_fail(err, r->code < 0 ? r->code : HEVC_E_BITSTREAM, "%s", msg);
	return hevc_fail(err, HEVC_E_STATE, "entropy job %u refused (status %u): %s", j->seq, r->status, msg);
}
#endif

#ifndef HEVC_NB_WINDOW
/* ---- the Mac model's entry (picture maps) --------------------------------------------------------------------- */
int hevc_parse_slice_data(hevc_ectx *ec, const hevc_slice_hdr *sh, int slice_idx, const uint8_t *data, size_t size,
                          hevc_err *err)
{
	pst st;
	pst *const s = &st;
	priv_t *pv = ec ? (priv_t *)ec->priv : NULL;
	const hevc_sps *sps;
	const hevc_pps *pps;
	hevc_eprm prm;
	hevc_nb nb;
	int r, n_ctb, twice;

	if (!pv || !ec->sps || !ec->pps || !ec->avail || !ec->maps || !ec->ctb_slice_addr || !ec->slices || !ec->rec || !sh)
		return hevc_fail(err, HEVC_E_STATE, "hevc_parse_slice_data: entropy context not set up");
	sps = ec->sps;
	pps = ec->pps;
	if (sps->pic_w != pv->pic_w || sps->pic_h != pv->pic_h || sps->log2_ctb != pv->log2_ctb ||
	    sps->log2_min_cb != pv->log2_min_cb || ec->maps->w4 != pv->w4 || ec->maps->h4 != pv->h4)
		return hevc_fail(err, HEVC_E_STATE, "hevc_parse_slice_data: entropy context made for another SPS");
	if (slice_idx < 0 || slice_idx >= HEVC_MAX_SLICES)
		return hevc_fail(err, HEVC_E_STATE, "slice index %d", slice_idx);
	if ((r = hevc_eprm_fill(&prm, sps, pps, sh, &ec->slices[slice_idx], ec->cur_poc, ec->col_pic, size, err)) < 0)
		return r;

	memset(s, 0, sizeof(*s));
	memset(&nb, 0, sizeof(nb));
	nb.pic_w = sps->pic_w;
	nb.pic_h = sps->pic_h;
	nb.log2_ctb = sps->log2_ctb;
	nb.pic_w_ctb = sps->pic_w_ctb;
	nb.w4 = pv->w4;
	nb.log2_min_cb = pv->log2_min_cb;
	nb.w_cb = pv->w_cb;
	nb.pml = pps->log2_parallel_merge_level;
	nb.slice_addr = prm.segment_addr;
	nb.se = &ec->slices[slice_idx];
	nb.avail = ec->avail;
	nb.ctb_slice_addr = ec->ctb_slice_addr;
	nb.maps = ec->maps;
	nb.ct_depth = pv->ct_depth;
	nb.skip = pv->skip;
	nb.ipm = pv->ipm;
	nb.sao = pv->sao;
	nb.col_pic = ec->col_pic;
	s->nb = &nb;
	s->ctx = s->ctx_store;
	s->ctx_wpp = pv->ctx_wpp;
	s->data = data;
	s->rec = ec->rec;
	pst_setup(s, &prm, &ec->slices[slice_idx], sh->entry_point, (uint32_t)size, slice_idx, err);
	s->mvc.sps = sps;
	s->mvc.pps = pps;
	s->mvc.avail = ec->avail;
	s->mvc.ctb_slice_addr = ec->ctb_slice_addr;
	s->mvc.maps = ec->maps;
	s->mvc.col_pic = ec->col_pic;
	hevc_ctu_tables();

	r = parse_segment(s, &n_ctb, &twice);
	if (twice)
		return r;
	ec->bins_ctx += s->cab.n_ctx;
	ec->bins_bypass += s->cab.n_byp;
	ec->bins_term += s->cab.n_term;
	ec->ctus += s->ctus;
	ec->cus += s->cus;
	ec->tus += s->tus;
	ec->coded_sb += s->coded_sb;
	ec->slices[slice_idx].num_ctb = (uint32_t)n_ctb;
	if (r < 0)
		return r;
	if (s->rec->overflow)
		return hevc_fail(err, HEVC_E_MEMORY, "record buffer of %zu bytes too small", s->rec->cap);
	return 0;
}

/* ---- the entropy context ---------------------------------------------------------------------------------------------- */
int hevc_ectx_init(hevc_ectx *ec, const hevc_sps *sps, hevc_err *err)
{
	priv_t *pv = calloc(1, sizeof(*pv));

	ec->priv = NULL;
	if (!pv)
		return hevc_fail(err, HEVC_E_MEMORY, "entropy context");
	pv->pic_w = sps->pic_w;
	pv->pic_h = sps->pic_h;
	pv->log2_ctb = sps->log2_ctb;
	pv->w_ctb = (sps->pic_w + (1 << sps->log2_ctb) - 1) >> sps->log2_ctb;
	pv->h_ctb = (sps->pic_h + (1 << sps->log2_ctb) - 1) >> sps->log2_ctb;
	pv->n_ctb = pv->w_ctb * pv->h_ctb;
	pv->log2_min_cb = sps->log2_min_cb;
	pv->w_cb = sps->pic_w >> sps->log2_min_cb;
	pv->h_cb = sps->pic_h >> sps->log2_min_cb;
	pv->w4 = sps->pic_w >> 2;
	pv->h4 = sps->pic_h >> 2;
	if (sps->log2_ctb < 4 || sps->log2_ctb > 6 || sps->log2_min_cb < 3 || sps->log2_min_cb > sps->log2_ctb ||
	    pv->w_cb << sps->log2_min_cb != sps->pic_w || pv->h_cb << sps->log2_min_cb != sps->pic_h || pv->n_ctb < 1 ||
	    pv->n_ctb > 65535) {
		free(pv);
		return hevc_fail(err, HEVC_E_UNSUPPORTED, "picture %dx%d, CTB %d, min CB %d", sps->pic_w, sps->pic_h,
		                 1 << sps->log2_ctb, 1 << sps->log2_min_cb);
	}
	pv->ct_depth = calloc((size_t)pv->w_cb * pv->h_cb, 1);
	pv->skip = calloc((size_t)pv->w_cb * pv->h_cb, 1);
	pv->ipm = calloc((size_t)pv->w4 * pv->h4, 1);
	pv->sao = calloc((size_t)pv->n_ctb, sizeof(hevc_sao_ctb));
	ec->priv = pv;
	if (!pv->ct_depth || !pv->skip || !pv->ipm || !pv->sao) {
		hevc_ectx_free(ec);
		return hevc_fail(err, HEVC_E_MEMORY, "entropy context maps");
	}
	hevc_ctu_tables();
	return HEVC_OK;
}

void hevc_ectx_free(hevc_ectx *ec)
{
	priv_t *pv = ec ? (priv_t *)ec->priv : NULL;

	if (!pv)
		return;
	free(pv->ct_depth);
	free(pv->skip);
	free(pv->ipm);
	free(pv->sao);
	free(pv);
	ec->priv = NULL;
}

void hevc_ectx_new_picture(hevc_ectx *ec)
{
	priv_t *pv = (priv_t *)ec->priv;
	hevc_picmaps *m = ec->maps;

	if (m) {
		const size_t n4 = (size_t)m->w4 * m->h4;

		if (m->mvf)
			memset(m->mvf, 0, n4 * sizeof(*m->mvf));
		if (m->f4)
			memset(m->f4, 0, n4);
		if (m->qp4)
			memset(m->qp4, 0, n4);
		if (m->ctb_slice && pv)
			memset(m->ctb_slice, 0xFF, (size_t)pv->n_ctb * sizeof(*m->ctb_slice));   /* -1 */
	}
	if (pv) {
		if (ec->ctb_slice_addr)
			memset(ec->ctb_slice_addr, 0xFF, (size_t)pv->n_ctb * sizeof(*ec->ctb_slice_addr));   /* HEVC_NO_SLICE */
		memset(pv->ct_depth, 0, (size_t)pv->w_cb * pv->h_cb);
		memset(pv->skip, 0, (size_t)pv->w_cb * pv->h_cb);
		memset(pv->ipm, INTRA_DC, (size_t)pv->w4 * pv->h4);
		memset(pv->sao, 0, (size_t)pv->n_ctb * sizeof(hevc_sao_ctb));
		memset(pv->ctx_wpp, 0, sizeof(pv->ctx_wpp));
	}
	ec->bins_ctx = ec->bins_bypass = ec->bins_term = 0;
	ec->ctus = ec->cus = ec->tus = ec->coded_sb = 0;
}

#else /* HEVC_NB_WINDOW */
/* ---- the SPU program's entry (window maps) ------------------------------------------------------------------ */
typedef struct {
	uint32_t num_ctb;
	uint32_t bins_ctx, bins_bypass, bins_term;
	uint32_t ctus, cus, tus, coded_sb;
} hevc_ctu_out;

/* decode the slice segment of the parameter block prm (slice table entry se, entry points entry[], size bytes of
   slice data) with the window hevc_nbw, which the caller has set up for the slice (hevc_nbw_slice; col / col_on per
   CTB in hevc_spu_ctb_begin). Statistics into *out also on an error. */
static int hevc_ctu_parse_window(const hevc_eprm *prm, const hevc_slice_ent *se, const uint32_t *entry, uint32_t size,
                                 int slice_idx, hevc_ctu_out *out, hevc_err *err)
{
	pst st;
	pst *const s = &st;
	int r, n_ctb, twice;

	memset(s, 0, sizeof(*s));
	s->nb = &hevc_nbw;
	s->ctx = hevc_ctu_ctx;
	s->ctx_wpp = hevc_ctu_wpp;
	pst_setup(s, prm, se, entry, size, slice_idx, err);
	r = parse_segment(s, &n_ctb, &twice);
	out->num_ctb = (uint32_t)n_ctb;
	out->bins_ctx = s->cab.n_ctx;
	out->bins_bypass = s->cab.n_byp;
	out->bins_term = s->cab.n_term;
	out->ctus = s->ctus;
	out->cus = s->cus;
	out->tus = s->tus;
	out->coded_sb = s->coded_sb + s->cab.n_sb;   /* (the SPU's residual_coding counts in the engine) */
	return r;
}
#endif
