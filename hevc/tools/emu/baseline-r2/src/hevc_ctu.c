/* TEE HEVC - entropy side: slice_segment_data() (7.3.8) with CABAC (9.3) -> the record stream (hevc_rec.h), the
 * neighbour maps of the current picture, the motion of every prediction unit (hevc_mv.h, 8.5.3.2) and the BS map of
 * every CTB (hevc_bs.h). See hevc_ctu.h.
 *
 * One parser, two builds:
 *   - the Mac model (default): hevc_parse_slice_data with the picture maps of hevc_ectx (hevc_nb.h, picture backend),
 *     the slice data in memory, the records through hevc_recw;
 *   - the SPU entropy program (HEVC_SPU with HEVC_NB_WINDOW; hevc/ps3/spu_entropy includes this file): the window
 *     backend of hevc_nb.h, the slice data through the program's DMA ring (HEVC_SRC_BYTE, HEVC_CABAC_FAST16 /
 *     SLOW16), the records into the program's CTU buffers (a write pointer; hevc_spu_ctb_begin / hevc_spu_ctb_end),
 *     the context variables one quadword each (hevc_cabac.h). Entry: hevc_ctu_parse_window.
 * Both run parse_segment over the parameter block hevc_eprm (hevc_ejob.h) that hevc_eprm_fill makes of the SPS, the
 * PPS and the slice segment header, and both read and write neighbour information only through hevc_nb.h.
 *
 * Structure: the parser state of one slice segment (pst) holds the arithmetic decoder, the slice parameters and the
 * state of the current CTB and quantisation group; a coding unit lives in a small cu_t on the stack. The functions
 * with the most bins (residual_coding, mvd_coding, the intra modes, SAO) work on a local copy of the engine (in
 * registers on the SPU) and write it back. Recursion only follows the coding quadtree and the transform tree
 * (depth <= 4 each). Integer arithmetic only, no allocation per CTU. */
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

/* ---- QpY (8.6.1) ------------------------------------------------------------------------------------------------------- */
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

/* ---- residual coding (7.3.8.11, 9.3.4.2.3 - 9.3.4.2.7, 9.3.3.11) ---------------------------------------------------- */
/* coeff_abs_level_remaining (9.3.3.11): prefix TR (cMax 4 << cRiceParam) and suffix EGk (k = cRiceParam + 1) */
HEVC_HOT int32_t coeff_abs_level_remaining(hevc_cabac *E, int rice)
{
#ifdef HEVC_SPU
	/* the SPU: 8 bins at once (hevc_cabac_peek8); a prefix below 4 with its 0 and the cRiceParam (<= 4) suffix bits
	   is at most 8 bins */
	const uint32_t q = hevc_cabac_peek8(E);
	int ones = (int)hevc_cabac_clz(~q << 24);           /* the prefix's ones among the 8 (32: all 8) */

	if (HEVC_LIKELY(ones < 4)) {
		const int n = ones + 1 + rice;

		hevc_cabac_skip(E, q, n);
		return (int32_t)(((uint32_t)ones << rice) | ((q >> (8 - n)) & ((1u << rice) - 1)));
	}
	hevc_cabac_skip(E, q, 4);                        /* (an escape: the rest bin by bin) */
	ones = 4;
#else
	int ones = 0;
#endif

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
   pipelines: a decoded bin goes into a bit mask rather than into a branch, and the work per coefficient is done once
   per sub-block with quadwords. Per coded sub-block:
     sig_coeff_flag   the context numbers of its 16 positions in one quadword (rc_ctx4 / rc_pat + the offsets), read
                      with a rotating cursor; the flags into a 16-bit mask (bit n: scan position n)
     greater1 / 2     the first 8 significant positions from the top; greater1Ctx (0 .. 3) indexes its 4 contexts
     signs            one bypass run, then dealt out to the significant positions from the top (sign data hiding
                      leaves out firstSigScanPos)
     remaining        only for the positions that need it (their mask follows from the flags), in decoding order, the
                      values into the halfword lanes of their positions
     levels           16 halfwords at once: base levels from the masks, remaining values, signs, the parity of sign data
                      hiding; scan order lanes L0 lane i = scan position 7 - i, L1 lane i = 15 - i, shuffled to raster
                      order lanes R0 lane j = raster position 7 - j, R1 lane j = 15 - j (gbh then gives the raster
                      mask directly), the significant ones packed (rc_pack) and appended by rq_put (no branch) */
static spe_u8 rc_ctx4[3];                    /* byte n: ctxIdxMap of scan position n (4x4 TBs) in scan s */
static spe_u8 rc_pat[3][4];                  /* byte n: sig_ctx_tab[prevCsbf][raster position of scan position n] */
static spe_u8 rc_perm[3][2];                 /* (L0, L1) -> R0, R1 in scan s */
static spe_u8 rc_pack[256];                  /* the R lanes of the raster positions set in b (8 bits), ascending */
static spe_u8 rc_ins[16][2];                 /* scan position m's halfword into (L0, L1), from source bytes 2, 3 */

/* (after build_scans and build_sig_ctx) */
static void rc_tables(void)
{
	for (int sc = 0; sc < 3; sc++) {
		for (int n = 0; n < 16; n++) {
			const int p = ((scan_xy[2][sc][n] >> 4) << 2) + (scan_xy[2][sc][n] & 15);

			rc_ctx4[sc][n] = ctx_idx_map[p];
			for (int c = 0; c < 4; c++)
				rc_pat[sc][c][n] = sig_ctx_tab[c][p];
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

/* the halfword masks of the scan order lanes for the bits of x (bit m: scan position m); gbh gives the bits back */
#define RC_LO(x) spe_maskh((x) & 0xFFu)
#define RC_HI(x) spe_maskh((x) >> 8)
/* the halfword lanes moved k lanes on (lane j gets lane j - k, zeros in) */
#define RC_LANES(v, k) spe_u16_of8(spe_shrq(spe_u8_of16(v), 2 * (k)))

static int residual_coding(pst *s, const cu_t *cu, int x0, int y0, int log2, int cidx, int *ts_flag)
{
	const hevc_eprm *prm = s->prm;
	const int sig_base = HEVC_CTX_SIG + (cidx ? 27 : 0);
	const int gt1_base = HEVC_CTX_GT1 + (cidx ? 16 : 0);
	const int gt2_base = HEVC_CTX_GT2 + (cidx ? 4 : 0);
	const int csbf_base = HEVC_CTX_CSBF + (cidx ? 2 : 0);
	const int hiding = prm->sign_data_hiding && !cu->bypass;
	int ctx_off, ctx_shift, cmax, px, py, lx, ly, scan = 0, last_sb, last_pos, g1state = 1, n_out = 0, add;
	spe_u8 csq = spe_splat8(0);                      /* byte r: coded_sub_block_flag of sub-block row r, bit xS */
	const spe_u16 one16 = spe_splat16(1), zero16 = spe_splat16(0);
	const uint8_t *sbscan;
	uint8_t *nsb_at;
	recq q;
	ENGINE_LOCAL(s);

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
	last_sb = scan_pos[log2 - 2][scan][((ly >> 2) << (log2 - 2)) + (lx >> 2)];
	last_pos = scan_pos[2][scan][((ly & 3) << 2) + (lx & 3)];
	/* sigCtx offsets of the TB size (9.3.4.2.5), without the + 3 of luma sub-blocks other than the first */
	add = log2 == 3 ? (scan == 0 ? 9 : 15) : (cidx == 0 ? 21 : 12);

	nsb_at = s->wp;
	rq_open(&q, s->wp);
	rq_put(&q, spe_splat8(0), 1);                    /* n_sb, patched */
	for (int i = last_sb; i >= 0; i--) {
		const int xs = sbscan[i] & 15, ys = sbscan[i] >> 4;
		const uint32_t right = (spe_byte(csq, ys) >> (xs + 1)) & 1, below = (spe_byte(csq, ys + 1) >> xs) & 1;
		uint32_t sig;
		int top, infer = 0;

		if (i < last_sb && i > 0) {                  /* coded_sub_block_flag, ctxInc Min(csbfCtx, 1) (+2 chroma) */
			if (!DEC(csbf_base + (int)(right | below)))
				continue;
			infer = 1;
		}
		csq |= spe_maskb(0x8000u >> ys) & spe_splat8(1u << xs);
		if (i == last_sb) {
			sig = 1u << last_pos;
			top = last_pos - 1;
		} else {
			sig = 0;
			top = 15;
		}
		/* sig_coeff_flag (9.3.4.2.5): positions top .. 1, then 0 (inferred 1 when the sub-block's flag was decoded and
		   no other position is significant) */
		if (top >= 0) {
			spe_u8 cv;

			if (log2 == 2) {
				cv = rc_ctx4[scan];
			} else {
				cv = rc_pat[scan][right | below << 1] + spe_splat8((unsigned)(add + (cidx == 0 && (xs | ys) ? 3 : 0)));
				if (i == 0)
					cv = spe_sel8(cv, spe_splat8(0), spe_bytes(0, 1));   /* xC + yC == 0: sigCtx 0 */
			}
			cv = spe_rotq(cv + spe_splat8((unsigned)sig_base), top - 3);   /* position top in byte 3 */
			{
				/* the bin goes into sig one round later: the next context's load need not wait for it */
				uint32_t bit = 1u << top, bins = 0;

				for (int n = top; n > 0; n--) {
					const int c = (int)(spe_word0(spe_u32_of8(cv)) & 0xFF);

					cv = spe_rotq(cv, 15);
					sig |= bins;
					bins = bit & hevc_cabac_decision_m(E, &C[c]);
					bit >>= 1;
				}
				sig |= bins;
			}
			if (infer && !sig)
				sig = 1;
			else
				sig |= 1u & hevc_cabac_decision_m(E, &C[spe_word0(spe_u32_of8(cv)) & 0xFF]);
		}
		if (!sig)
			continue;                                /* only the DC sub-block can be coded without a coefficient */
		{
			const int nsig = __builtin_popcount(sig);
			const int ctx_set = ((i == 0 || cidx > 0) ? 0 : 2) + (g1state == 0);
			hevc_ctx_t *const g1c = &C[gt1_base + ctx_set * 4];
			const uint32_t low = sig & (0u - sig);   /* firstSigScanPos */
			const int hidden = hiding & (__builtin_clz(low) - __builtin_clz(sig) > 3);
			const int nsign = nsig - hidden;
			uint32_t x = sig, gt1 = 0, first8 = 0, g1first, gt2, sbits, need, amax = 0;
			spe_u16 neg1, neg0;                      /* the negative levels' lanes */
			int g1x = 1, rice = 0;
			spe_u8 r0 = spe_splat8(0), r1 = spe_splat8(0);

			/* coeff_abs_level_greater1_flag (9.3.4.2.6): greater1Ctx 1, 0 after a 1, else up to 3; ctxSet + 1 when
			   the sub-block before with such flags ended with greater1Ctx 0 */
			for (int t = 0; t < (nsig < 8 ? nsig : 8); t++) {
				const uint32_t bit = 0x80000000u >> __builtin_clz(x);
				uint32_t b;

				x ^= bit;
				first8 |= bit;
				b = hevc_cabac_decision_m(E, &g1c[g1x]);
				gt1 |= bit & b;
				g1x = (g1x + ((unsigned)(g1x - 1) < 2u)) & (int)~b;          /* (b: 0) */
			}
			g1state = g1x;
			/* coeff_abs_level_greater2_flag (9.3.4.2.7) of lastGreater1ScanPos (the first greater1 position) */
			g1first = (0x80000000u >> (hevc_cabac_clz(gt1) & 31)) & (0u - (uint32_t)(gt1 != 0));
			gt2 = gt1 ? (uint32_t)DEC(gt2_base + ctx_set) : 0;
			/* coeff_sign_flag (bypass), from the highest position down, without firstSigScanPos when hidden: the k-th
			   sign of the run belongs to the k-th of these positions from the top. In the lanes (from position 15
			   down: L1 lanes 0 .. 7, then L0 lanes 0 .. 7) a position's rank is the exclusive prefix count of the
			   sign-carrying lanes before it; the run shifted left by the rank has the position's sign in bit 15. */
			sbits = hevc_cabac_bypass_n16(E, nsign) << (16 - nsign);   /* (nsign >= 1): the first sign in bit 15 */
			x = sig ^ (low & (0u - (uint32_t)hidden));
			{
				const spe_u16 c1 = RC_HI(x), c0 = RC_LO(x);
				spe_u16 p1 = RC_LANES(c1 & one16, 1), p0 = RC_LANES(c0 & one16, 1);

				p1 += RC_LANES(p1, 1);
				p0 += RC_LANES(p0, 1);
				p1 += RC_LANES(p1, 2);
				p0 += RC_LANES(p0, 2);
				p1 += RC_LANES(p1, 4);
				p0 += RC_LANES(p0, 4) + spe_splat16((unsigned)__builtin_popcount(x >> 8));
				neg1 = spe_cgt16u((spe_splat16(sbits) << p1) & spe_splat16(0x8000), zero16) & c1;
				neg0 = spe_cgt16u((spe_splat16(sbits) << p0) & spe_splat16(0x8000), zero16) & c0;
			}
			/* coeff_abs_level_remaining: base level 1 + greater1 + greater2 short of its maximum (3 at
			   lastGreater1ScanPos, else 2, for the first 8; 1 after them); cRiceParam = Min(cLastRiceParam +
			   (cLastAbsLevel > 3 * (1 << cLastRiceParam)), 4) */
			need = (sig & ~first8) | (gt1 & ~(g1first & (gt2 - 1u)));
			for (x = need; x;) {
				const int m = 31 - __builtin_clz(x);
				const int32_t rem = coeff_abs_level_remaining(E, rice);
				uint32_t a;

				x ^= 1u << m;
				if (HEVC_UNLIKELY(rem < 0 || rem > 32768))
					return FAIL("coeff_abs_level_remaining too long (CTB %d, TB %dx%d at %d,%d)", s->ctb_addr,
					            1 << log2, 1 << log2, x0, y0);
				a = 1 + ((gt1 >> m) & 1) + (((g1first >> m) & 1) & gt2) + (uint32_t)rem;
				rice += (a > (3u << rice)) & (rice < 4);
				amax = a > amax ? a : amax;
				{
					const spe_u8 vw = spe_u8_of32(spe_promote32((uint32_t)rem));

					r0 = spe_shuf(r0, vw, rc_ins[m][0]);
					r1 = spe_shuf(r1, vw, rc_ins[m][1]);
				}
			}
			/* the levels */
			{
				const uint32_t g2b = g1first & (0u - gt2);
				const spe_u16 a0 = (RC_LO(sig) & one16) + (RC_LO(gt1) & one16) + (RC_LO(g2b) & one16) + spe_u16_of8(r0);
				const spe_u16 a1 = (RC_HI(sig) & one16) + (RC_HI(gt1) & one16) + (RC_HI(g2b) & one16) + spe_u16_of8(r1);
				spe_u8 l0, l1, R0, R1;
				uint32_t m0, m1;

				{
					/* sign data hiding: sumAbsLevel odd - firstSigScanPos negative */
					uint32_t par = spe_gather16(a0) ^ spe_gather16(a1), hn;

					par ^= par >> 4;
					par ^= par >> 2;
					par ^= par >> 1;
					hn = low & (0u - ((uint32_t)hidden & par));
					neg1 |= RC_HI(hn);
					neg0 |= RC_LO(hn);
				}
				/* TransCoeffLevel in CoeffMinY .. CoeffMaxY = -32768 .. 32767 (7.4.9.11) */
				if (HEVC_UNLIKELY(amax > 32767)) {
					const uint32_t neg = spe_gather16(neg1) << 8 | spe_gather16(neg0);   /* (bit m: position m) */

					for (x = need; x; x &= x - 1) {
						const int m = __builtin_ctz(x);
						const int a = (int)(m < 8 ? a0[7 - m] : a1[15 - m]);
						const int v = (neg >> m & 1) ? -a : a;

						if (v < -32768 || v > 32767)
							return FAIL("coefficient level %d out of the 16-bit range (CTB %d)", v, s->ctb_addr);
					}
				}
				l0 = spe_u8_of16(spe_sel16(a0, zero16 - a0, neg0));
				l1 = spe_u8_of16(spe_sel16(a1, zero16 - a1, neg1));
				R0 = spe_shuf(l0, l1, rc_perm[scan][0]);
				R1 = spe_shuf(l0, l1, rc_perm[scan][1]);
				m0 = spe_gather16(~spe_ceq16(spe_u16_of8(R0), zero16));
				m1 = spe_gather16(~spe_ceq16(spe_u16_of8(R1), zero16));
				/* the coded sub-block: position, significance mask (raster bit y * 4 + x), levels by ascending bit */
				rq_put(&q, spe_u8_of32(spe_promote32((uint32_t)(ys << 3 | xs) << 24 | m1 << 16 | m0 << 8)), 3);
				rq_put(&q, spe_shuf(R0, R0, rc_pack[m0]), 2 * (uint32_t)__builtin_popcount(m0));
				rq_put(&q, spe_shuf(R1, R1, rc_pack[m1]), 2 * (uint32_t)__builtin_popcount(m1));
			}
			n_out++;
		}
	}
	s->wp = rq_close(&q);
	*nsb_at = (uint8_t)n_out;
	ENGINE_SAVE(s);
	s->coded_sb += (uint32_t)n_out;
	return 0;
}
#endif /* HEVC_SPU */

/* ---- transform tree (7.3.8.8, 7.3.8.10, 7.3.8.12) -------------------------------------------------------------------- */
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

/* ---- context variables at the start of a slice segment or of a CTB row with WPP (9.3.1, 9.3.2.1) ------------------- */
static void contexts_for_ctb(pst *s)
{
	if (s->ctb_addr != 0 && s->prm->entropy_sync && s->x_ctb == 0) {
		/* the spatial neighbour T (x0 + CtbSizeY, y0 - CtbSizeY), availability by 6.4.1: synchronise (9.3.2.4)
		   with TableStateIdxWpp / TableMpsValWpp, else initialise */
		if (hevc_nb_avail_zs(s->nb, s->x_ctb, s->y_ctb, s->x_ctb + s->ctb_size, s->y_ctb - s->ctb_size)) {
			memcpy(s->ctx, s->ctx_wpp, sizeof(hevc_ctx_t) * HEVC_CTX_ALLOC);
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
#ifdef HEVC_NB_WINDOW
	hevc_bs_ctb(NULL, NULL, NULL, s->ctb_addr, bs);
	s->wp = rq_copy(s->wp, (const spe_u8 *)(const void *)bs, (int)hevc_rec_bs_bytes(s->log2_ctb));
#else
	hevc_bs_ctb(s->mvc.sps, s->mvc.pps, s->nb->maps, s->ctb_addr, bs);
	for (size_t i = 0; i < hevc_rec_bs_bytes(s->log2_ctb); i++)
		RW_U8(s, bs[i]);
#endif
	s->ctus++;
	/* 9.3.2.3 storage for WPP after the CTU with CtbAddrInRs % PicWidthInCtbsY == 1 */
	if (s->prm->entropy_sync && s->cx == 1)
		memcpy(s->ctx_wpp, s->ctx, sizeof(hevc_ctx_t) * HEVC_CTX_ALLOC);
	return 0;
}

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

		if (hevc_nb_ctb_begin(s->nb, s->ctb_addr, s->cx, s->cy, s->slice_idx) < 0) {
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
		hevc_nb_ctb_end(s->nb);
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
	out->coded_sb = s->coded_sb;
	return r;
}
#endif
