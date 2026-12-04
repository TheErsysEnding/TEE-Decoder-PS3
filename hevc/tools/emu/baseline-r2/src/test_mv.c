/* TEE HEVC - unit tests of the motion vector derivation (hevc_mv.c, ITU-T H.265 8.5.3.2).
 *   1. MV scaling (8.5.3.2.7 spatial, 8.5.3.2.9 temporal) through AMVP and the temporal merging candidate, against a
 *      literal transcription of the equations: random and extreme POC distances (clipping) and vectors (clipping)
 *   2. hand-built pictures whose merge lists (every one of MaxNumMergeCand entries) and AMVP pairs were worked out
 *      from the clauses: pruning, unavailable / intra / not yet decoded neighbours, a second slice, the partIdx 1
 *      exclusions, the NxN rule of 6.4.2, parallel merge levels 3 and 4, the 8x4 rule, temporal bottom right vs
 *      centre (CTB row, picture edge), NoBackwardPredFlag, collocated_from_l0, long-term rules, combined and zero
 *      candidates, isScaledFlag 0, the equal-POC-distance rule
 *   3. hevc_mv_colmv_build on a hand-built picture
 *   4. random pictures (CU / PU trees, AMP, NxN, slices, intra, references with long-term pictures, a collocated
 *      picture) against a slow model written literally from the clauses, every merge list entry and both AMVP
 *      candidates of every prediction unit
 * Prints "MV TESTS PASS" only when every check passed (exit status 0). */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "hevc_mv.h"
#include "hevc_rec.h"

/* ---- checks ---------------------------------------------------------------------------------------------------- */

static long n_check, n_fail;

static void check(int ok, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void check(int ok, const char *fmt, ...)
{
	n_check++;
	if (!ok) {
		if (n_fail < 40) {
			va_list ap;

			va_start(ap, fmt);
			printf("FAIL ");
			vprintf(fmt, ap);
			printf("\n");
			va_end(ap);
		}
		n_fail++;
	}
}

static uint64_t rng_state = 0x2545F4914F6CDD1Dull;

static uint32_t rnd32(void)
{
	rng_state ^= rng_state << 13;
	rng_state ^= rng_state >> 7;
	rng_state ^= rng_state << 17;
	return (uint32_t)(rng_state >> 32);
}

static int rnd(int n)                        /* 0 .. n - 1 */
{
	return (int)(rnd32() % (uint32_t)n);
}

static int rnd_range(int lo, int hi)         /* lo .. hi */
{
	return lo + rnd(hi - lo + 1);
}

/* ---- the spec's operators, written out (no reliance on the compiler's signed shift) ----------------------------- */

static int Clip3(int lo, int hi, int v) { return v < lo ? lo : v > hi ? hi : v; }
static int Abs(int v) { return v < 0 ? -v : v; }
static int Sign(int v) { return v > 0 ? 1 : v < 0 ? -1 : 0; }

static int asr(int v, int n)                 /* x >> n of a two's complement integer: floor(v / 2^n) */
{
	const int d = 1 << n;

	return v >= 0 ? v / d : -((-v + d - 1) / d);
}

/* 8.5.3.2.7 / 8.5.3.2.9, literally: td, tb, tx, distScaleFactor, the scaled component */
static int spec_scale(int mv, int poc_diff_cand, int poc_diff_target)
{
	const int td = Clip3(-128, 127, poc_diff_cand);
	const int tb = Clip3(-128, 127, poc_diff_target);
	const int tx = (16384 + asr(Abs(td), 1)) / td;
	const int distScaleFactor = Clip3(-4096, 4095, asr(tb * tx + 32, 6));

	return Clip3(-32768, 32767, Sign(distScaleFactor * mv) * asr(Abs(distScaleFactor * mv) + 127, 8));
}

/* ---- a test picture -------------------------------------------------------------------------------------------- */

#define MAXW 256
#define MAXH 256
#define MAXW4 (MAXW / 4)
#define MAXH4 (MAXH / 4)
#define MAXCTB ((MAXW / 16) * (MAXH / 16))

typedef struct {
	hevc_sps sps;
	hevc_pps pps;
	hevc_avail avail;
	int avail_ok;
	uint32_t ctb_slice_addr[MAXCTB];
	hevc_mvf mvf[MAXH4 * MAXW4];
	uint8_t f4[MAXH4 * MAXW4];
	uint8_t qp4[MAXH4 * MAXW4];
	int16_t ctb_slice[MAXCTB];
	hevc_slice_ent slices[4];
	hevc_picmaps maps;
	hevc_mvctx c;
	hevc_pic col;                            /* the collocated picture: only its 16x16 motion */
	hevc_colmv colbuf[MAXCTB];
} tpic;

static tpic T, TC;                           /* the current picture; the collocated one (random tests) */

static void tp_init(tpic *t, int w, int h, int log2_ctb, int pml)
{
	hevc_err err;

	if (t->avail_ok)
		hevc_avail_free(&t->avail);
	memset(t, 0, sizeof(*t));
	memset(&err, 0, sizeof(err));
	t->sps.pic_w = w;
	t->sps.pic_h = h;
	t->sps.log2_ctb = log2_ctb;
	t->sps.log2_min_tb = 2;
	t->sps.log2_max_tb = log2_ctb < 5 ? log2_ctb : 5;
	t->sps.log2_min_cb = 3;
	t->sps.ctb_size = 1 << log2_ctb;
	t->sps.pic_w_ctb = (w + t->sps.ctb_size - 1) >> log2_ctb;
	t->sps.pic_h_ctb = (h + t->sps.ctb_size - 1) >> log2_ctb;
	t->sps.pic_size_ctb = t->sps.pic_w_ctb * t->sps.pic_h_ctb;
	t->sps.min_cb_size = 8;
	t->sps.pic_w_min_cb = w / 8;
	t->sps.pic_h_min_cb = h / 8;
	t->sps.temporal_mvp = 1;
	t->sps.amp = 1;
	if (hevc_avail_init(&t->avail, &t->sps, &err) != HEVC_OK) {
		printf("hevc_avail_init: %s\n", err.msg);
		exit(1);
	}
	t->avail_ok = 1;
	t->pps.log2_parallel_merge_level = pml;
	for (int i = 0; i < MAXCTB; i++) {
		t->ctb_slice_addr[i] = HEVC_NO_SLICE;
		t->ctb_slice[i] = -1;
	}
	t->maps.w4 = w / 4;
	t->maps.h4 = h / 4;
	t->maps.mvf = t->mvf;
	t->maps.f4 = t->f4;
	t->maps.qp4 = t->qp4;
	t->maps.ctb_slice = t->ctb_slice;
	t->maps.slices = t->slices;
	t->c.sps = &t->sps;
	t->c.pps = &t->pps;
	t->c.avail = &t->avail;
	t->c.ctb_slice_addr = t->ctb_slice_addr;
	t->c.maps = &t->maps;
	t->c.se = &t->slices[0];
	t->c.col_pic = NULL;
	t->col.w = w;
	t->col.h = h;
	t->col.col = t->colbuf;
	t->col.col_w = (w + 15) / 16;
}

/* CTBs [first, end) form slice idx (SliceAddrRs first) and have been decoded or are being decoded */
static hevc_slice_ent *tp_slice(tpic *t, int idx, int first, int end, int type)
{
	hevc_slice_ent *se = &t->slices[idx];

	for (int a = first; a < end; a++) {
		t->ctb_slice_addr[a] = (uint32_t)first;
		t->ctb_slice[a] = (int16_t)idx;
	}
	se->type = (uint8_t)type;
	se->slice_addr_rs = (uint32_t)first;
	se->segment_addr = (uint32_t)first;
	se->num_ctb = (uint32_t)(end - first);
	se->max_num_merge_cand = 5;
	se->collocated_from_l0 = 1;
	for (int l = 0; l < 2; l++)
		for (int i = 0; i < HEVC_MAX_REFS; i++)
			se->ref_slot[l][i] = -1;
	return se;
}

/* list l of se: n pictures with POCs poc[] and long-term flags lt[] (NULL: all short-term); DPB slot POC & 15 */
static void tp_list(hevc_slice_ent *se, int l, int n, const int *poc, const int *lt)
{
	se->num_ref[l] = (uint8_t)n;
	for (int i = 0; i < HEVC_MAX_REFS; i++) {
		se->ref_poc[l][i] = 0;
		se->ref_lt[l][i] = 0;
		se->ref_slot[l][i] = -1;
	}
	for (int i = 0; i < n; i++) {
		se->ref_poc[l][i] = poc[i];
		se->ref_lt[l][i] = (uint8_t)(lt ? lt[i] : 0);
		se->ref_slot[l][i] = (int8_t)(poc[i] & 15);
	}
}

static hevc_mvf MV(int pred, int r0, int x0, int y0, int r1, int x1, int y1)
{
	hevc_mvf m;

	memset(&m, 0, sizeof(m));
	m.pred = (uint8_t)pred;
	m.ref_idx[0] = (int8_t)((pred & 1) ? r0 : -1);
	m.ref_idx[1] = (int8_t)((pred & 2) ? r1 : -1);
	m.mv[0][0] = (int16_t)x0;
	m.mv[0][1] = (int16_t)y0;
	m.mv[1][0] = (int16_t)x1;
	m.mv[1][1] = (int16_t)y1;
	m.ref_slot[0] = m.ref_slot[1] = -1;
	return m;
}
#define L0(r, x, y) MV(1, r, x, y, -1, 0, 0)
#define L1(r, x, y) MV(2, -1, 0, 0, r, x, y)
#define BI(r0, x0, y0, r1, x1, y1) MV(3, r0, x0, y0, r1, x1, y1)

static void tp_put(tpic *t, int x, int y, int w, int h, hevc_mvf m, unsigned f4)
{
	for (int yy = y >> 2; yy < (y + h) >> 2; yy++)
		for (int xx = x >> 2; xx < (x + w) >> 2; xx++) {
			t->mvf[yy * t->maps.w4 + xx] = m;
			t->f4[yy * t->maps.w4 + xx] = (uint8_t)f4;
		}
}

/* a coding unit parsed earlier (inter) */
static void tp_inter(tpic *t, int x, int y, int w, int h, hevc_mvf m)
{
	tp_put(t, x, y, w, h, m, HEVC_F4_DECODED);
}

static void tp_intra(tpic *t, int x, int y, int w, int h)
{
	tp_put(t, x, y, w, h, MV(0, -1, 0, 0, -1, 0, 0), HEVC_F4_DECODED | HEVC_F4_INTRA);
}

/* a prediction unit of the current coding unit: motion stored, the coding unit not marked yet */
static void tp_cur(tpic *t, int x, int y, int w, int h, hevc_mvf m)
{
	tp_put(t, x, y, w, h, m, 0);
}

static void col_set(tpic *t, int bx, int by, int flags, int x0, int y0, int pd0, int x1, int y1, int pd1)
{
	hevc_colmv *c = &t->colbuf[by * t->col.col_w + bx];

	memset(c, 0, sizeof(*c));
	c->flags = (uint8_t)flags;
	c->mv[0][0] = (int16_t)x0;
	c->mv[0][1] = (int16_t)y0;
	c->mv[1][0] = (int16_t)x1;
	c->mv[1][1] = (int16_t)y1;
	c->poc_diff[0] = (int16_t)pd0;
	c->poc_diff[1] = (int16_t)pd1;
}

/* ---- expected lists ------------------------------------------------------------------------------------------- */

typedef struct {
	int pred, r0, x0, y0, r1, x1, y1;
} ex;
#define E0(r, x, y) { 1, r, x, y, -1, 0, 0 }
#define E1(r, x, y) { 2, -1, 0, 0, r, x, y }
#define EB(r0, x0, y0, r1, x1, y1) { 3, r0, x0, y0, r1, x1, y1 }

static int mvf_is(const hevc_mvf *o, const hevc_slice_ent *se, const ex *e)
{
	int ok = o->pred == e->pred;

	for (int l = 0; l < 2; l++) {
		const int r = l ? e->r1 : e->r0, x = l ? e->x1 : e->x0, y = l ? e->y1 : e->y0;

		if (e->pred >> l & 1)
			ok = ok && o->ref_idx[l] == r && o->mv[l][0] == x && o->mv[l][1] == y &&
			     o->ref_slot[l] == se->ref_slot[l][r];
		else
			ok = ok && o->ref_idx[l] == -1 && o->ref_slot[l] == -1 && o->mv[l][0] == 0 && o->mv[l][1] == 0;
	}
	return ok;
}

/* every entry of the merge candidate list (merge_idx 0 .. MaxNumMergeCand - 1) */
static void check_merge(tpic *t, const char *name, int xcb, int ycb, int ncb, int xpb, int ypb, int w, int h,
                        int part, int n, const ex *e)
{
	const hevc_slice_ent *se = t->c.se;

	check(se->max_num_merge_cand == n, "%s: %d entries expected, MaxNumMergeCand %d", name, n, se->max_num_merge_cand);
	for (int i = 0; i < n; i++) {
		hevc_mvf o;

		memset(&o, 0x5A, sizeof(o));
		hevc_mv_merge(&t->c, xcb, ycb, ncb, xpb, ypb, w, h, part, i, &o);
		check(mvf_is(&o, se, &e[i]),
		      "%s: merge_idx %d is pred %d L0 r%d (%d,%d) slot %d / L1 r%d (%d,%d) slot %d; want pred %d L0 r%d (%d,%d) "
		      "/ L1 r%d (%d,%d)", name, i, o.pred, o.ref_idx[0], o.mv[0][0], o.mv[0][1], o.ref_slot[0], o.ref_idx[1],
		      o.mv[1][0], o.mv[1][1], o.ref_slot[1], e[i].pred, e[i].r0, e[i].x0, e[i].y0, e[i].r1, e[i].x1, e[i].y1);
	}
}

/* both AMVP candidates (mvp_lX_flag 0 and 1) */
static void check_amvp(tpic *t, const char *name, int xcb, int ycb, int ncb, int xpb, int ypb, int w, int h,
                       int part, int list, int ref_idx, int x0, int y0, int x1, int y1)
{
	for (int f = 0; f < 2; f++) {
		int16_t mvp[2] = { 0x5A5A, 0x5A5A };
		const int ex_x = f ? x1 : x0, ex_y = f ? y1 : y0;

		hevc_mv_amvp(&t->c, xcb, ycb, ncb, xpb, ypb, w, h, part, list, ref_idx, f, mvp);
		check(mvp[0] == ex_x && mvp[1] == ex_y, "%s: L%d refIdx %d mvp_flag %d is (%d,%d), want (%d,%d)", name, list,
		      ref_idx, f, mvp[0], mvp[1], ex_x, ex_y);
	}
}

/* ==== 1. MV scaling =========================================================================================== */

static const int mv_extremes[] = { -32768, -32767, -16384, -4097, -4096, -257, -256, -255, -129, -128, -127, -2, -1,
                                   0, 1, 2, 127, 128, 129, 255, 256, 257, 4095, 4096, 16383, 32766, 32767 };
static const int poc_extremes[] = { -300, -200, -129, -128, -127, -122, -121, -72, -71, -64, -3, -2, -1, 1, 2, 3, 64,
                                    71, 72, 76, 121, 122, 126, 127, 128, 129, 200, 300 };
#define N_MVX ((int)(sizeof(mv_extremes) / sizeof(mv_extremes[0])))
#define N_POCX ((int)(sizeof(poc_extremes) / sizeof(poc_extremes[0])))

static int rnd_mv(void)
{
	switch (rnd(4)) {
	case 0:
		return mv_extremes[rnd(N_MVX)];
	case 1:
		return rnd_range(-64, 64);
	default:
		return rnd_range(-32768, 32767);
	}
}

static int rnd_poc_dist(void)
{
	int d;

	if (rnd(3) == 0)
		return poc_extremes[rnd(N_POCX)];
	do
		d = rnd_range(-300, 300);
	while (d == 0);
	return d;
}

static void test_scaling(void)
{
	tpic *t = &T;
	hevc_slice_ent *se;
	long bad_amvp = 0, bad_tmvp = 0;

	/* spatial: CU 8x8 at (16, 16); A1 (15, 23) refers to the second picture of L0, the target is the first; A0, B0,
	   B1, B2 intra -> mvpL0[0] = mvLXA scaled by the POC distances (8.5.3.2.7 step 7) */
	tp_init(t, 64, 64, 4, 2);
	se = tp_slice(t, 0, 0, 16, HEVC_SLICE_P);
	tp_intra(t, 0, 0, 64, 16);
	tp_intra(t, 0, 24, 16, 8);
	t->c.cur_poc = 1000;
	for (int it = 0; it < 300000; it++) {
		int td, tb;
		const int mx = rnd_mv(), my = rnd_mv();
		int pocs[2];
		int16_t mvp[2];

		do {
			td = rnd_poc_dist();
			tb = rnd_poc_dist();
		} while (td == tb);
		pocs[0] = 1000 - tb;
		pocs[1] = 1000 - td;
		tp_list(se, 0, 2, pocs, NULL);
		tp_inter(t, 0, 16, 16, 8, L0(1, mx, my));
		hevc_mv_amvp(&t->c, 16, 16, 8, 16, 16, 8, 8, 0, 0, 0, 0, mvp);
		if (mvp[0] != spec_scale(mx, td, tb) || mvp[1] != spec_scale(my, td, tb)) {
			if (bad_amvp++ < 5)
				check(0, "spatial scaling td %d tb %d mv (%d,%d): got (%d,%d), want (%d,%d)", td, tb, mx, my, mvp[0],
				      mvp[1], spec_scale(mx, td, tb), spec_scale(my, td, tb));
		}
		n_check++;
	}
	check(bad_amvp == 0, "spatial scaling: %ld of 300000 differ", bad_amvp);

	/* temporal: every spatial neighbour intra, TMVP on; the bottom right collocated block of CU 8x8 at (24, 16) is
	   (32, 24) -> block (2, 1); its L0 vector refers colPocDiff POCs back; the target is refIdx 0 of L0 */
	tp_init(t, 64, 64, 4, 2);
	se = tp_slice(t, 0, 0, 16, HEVC_SLICE_P);
	tp_intra(t, 0, 0, 64, 64);
	se->temporal_mvp = 1;
	t->c.col_pic = &t->col;
	t->c.cur_poc = 1000;
	for (int it = 0; it < 300000; it++) {
		const int td = rnd_poc_dist(), tb = rnd(8) == 0 ? td : rnd_poc_dist();
		const int mx = rnd_mv(), my = rnd_mv();
		const int poc = 1000 - tb;
		const int ex_x = td == tb ? mx : spec_scale(mx, td, tb), ex_y = td == tb ? my : spec_scale(my, td, tb);
		hevc_mvf o;

		tp_list(se, 0, 1, &poc, NULL);
		col_set(t, 2, 1, HEVC_COL_L0, mx, my, td, 0, 0, 0);
		hevc_mv_merge(&t->c, 24, 16, 8, 24, 16, 8, 8, 0, 0, &o);
		if (o.pred != 1 || o.ref_idx[0] != 0 || o.mv[0][0] != ex_x || o.mv[0][1] != ex_y) {
			if (bad_tmvp++ < 5)
				check(0, "temporal scaling colPocDiff %d currPocDiff %d mv (%d,%d): got pred %d (%d,%d), want (%d,%d)",
				      td, tb, mx, my, o.pred, o.mv[0][0], o.mv[0][1], ex_x, ex_y);
		}
		n_check++;
	}
	check(bad_tmvp == 0, "temporal scaling: %ld of 300000 differ", bad_tmvp);
}

/* ==== 2. hand-built pictures ================================================================================= */

/* Layout of most cases: picture 64x64, CTB 16 (4 x 4 CTBs), single slice with CTBs 0..5 decoded, the current coding
   unit in CTB 5 at (16, 16). CTB 4 is left of it (x 0..15, y 16..31), CTB 1 above (x 16..31, y 0..15), CTB 2 above
   right, CTB 0 above left; CTB 8 (below left) is not decoded. */

static void test_merge_spatial(void)
{
	tpic *t = &T;
	hevc_slice_ent *se;
	static const int p876[3] = { 8, 7, 6 };

	/* M1: 16x16 CU 2Nx2N. A1 (15,31), B1 (31,15) same motion -> B1 pruned; B0 (32,15) is compared with B1 (availableB1
	   is TRUE although B1 was pruned) and differs; A0 (15,32) in CTB 8 not decoded; B2 (15,15) differs from A1 and
	   B1, three candidates so far -> included. Zero candidates refIdx 0, 1 (numRefIdx 3). */
	tp_init(t, 64, 64, 4, 2);
	se = tp_slice(t, 0, 0, 6, HEVC_SLICE_P);
	tp_list(se, 0, 3, p876, NULL);
	t->c.cur_poc = 9;
	tp_inter(t, 0, 16, 16, 16, L0(0, 4, -2));
	tp_inter(t, 16, 0, 16, 16, L0(0, 4, -2));
	tp_inter(t, 32, 0, 16, 16, L0(1, -8, 6));
	tp_inter(t, 0, 0, 16, 16, L0(2, 1, 1));
	{
		static const ex e[5] = { E0(0, 4, -2), E0(1, -8, 6), E0(2, 1, 1), E0(0, 0, 0), E0(1, 0, 0) };
		check_merge(t, "M1 pruning", 16, 16, 16, 16, 16, 16, 16, 0, 5, e);
	}
	/* M1b: B0 equal to B1 -> B0 pruned against the (itself pruned) B1; zero candidates 0, 1, 2 */
	tp_inter(t, 32, 0, 16, 16, L0(0, 4, -2));
	{
		static const ex e[5] = { E0(0, 4, -2), E0(2, 1, 1), E0(0, 0, 0), E0(1, 0, 0), E0(2, 0, 0) };
		check_merge(t, "M1b B0 pruned against pruned B1", 16, 16, 16, 16, 16, 16, 16, 0, 5, e);
	}
	/* M1c: MaxNumMergeCand 2 */
	se->max_num_merge_cand = 2;
	{
		static const ex e[2] = { E0(0, 4, -2), E0(2, 1, 1) };
		check_merge(t, "M1c MaxNumMergeCand 2", 16, 16, 16, 16, 16, 16, 16, 0, 2, e);
	}
	se->max_num_merge_cand = 1;
	{
		static const ex e[1] = { E0(0, 4, -2) };
		check_merge(t, "M1d MaxNumMergeCand 1", 16, 16, 16, 16, 16, 16, 16, 0, 1, e);
	}

	/* M2: 8x8 CU at (16,16): A1 (15,23), B1 (23,15), B0 (24,15), A0 (15,24), B2 (15,15) all different and available
	   -> four candidates, B2 left out; one reference -> zero candidate refIdx 0 */
	tp_init(t, 64, 64, 4, 2);
	se = tp_slice(t, 0, 0, 6, HEVC_SLICE_P);
	tp_list(se, 0, 1, p876, NULL);
	t->c.cur_poc = 9;
	tp_inter(t, 0, 16, 16, 8, L0(0, 1, 0));
	tp_inter(t, 0, 24, 16, 8, L0(0, 2, 0));
	tp_inter(t, 16, 0, 8, 16, L0(0, 3, 0));
	tp_inter(t, 24, 0, 8, 16, L0(0, 4, 0));
	tp_inter(t, 0, 0, 16, 16, L0(0, 5, 0));
	tp_inter(t, 32, 0, 32, 16, L0(0, 6, 0));
	{
		static const ex e[5] = { E0(0, 1, 0), E0(0, 3, 0), E0(0, 4, 0), E0(0, 2, 0), E0(0, 0, 0) };
		check_merge(t, "M2 four spatial, no B2", 16, 16, 8, 16, 16, 8, 8, 0, 5, e);
	}
	/* M2b: A0 intra -> B2 comes in */
	tp_intra(t, 0, 24, 16, 8);
	{
		static const ex e[5] = { E0(0, 1, 0), E0(0, 3, 0), E0(0, 4, 0), E0(0, 5, 0), E0(0, 0, 0) };
		check_merge(t, "M2b A0 intra -> B2", 16, 16, 8, 16, 16, 8, 8, 0, 5, e);
		/* the same with stale motion left in the intra-marked blocks: CuPredMode decides, not the motion map */
		tp_put(t, 0, 24, 16, 8, L0(0, 2, 0), HEVC_F4_DECODED | HEVC_F4_INTRA);
		check_merge(t, "M2b A0 intra with stale motion", 16, 16, 8, 16, 16, 8, 8, 0, 5, e);
		tp_intra(t, 0, 24, 16, 8);
	}
	/* M2c: A0 back, B1 equal to A1 -> B1 pruned; B0, A0 and B2 in; B2 is compared with A1 and B1 */
	tp_inter(t, 0, 24, 16, 8, L0(0, 2, 0));
	tp_inter(t, 16, 0, 8, 16, L0(0, 1, 0));
	{
		static const ex e[5] = { E0(0, 1, 0), E0(0, 4, 0), E0(0, 2, 0), E0(0, 5, 0), E0(0, 0, 0) };
		check_merge(t, "M2c B1 = A1", 16, 16, 8, 16, 16, 8, 8, 0, 5, e);
	}
	/* M2d: B1 distinct again, A0 intra, B2 equal to B1 -> B2 pruned against B1; two zero candidates refIdx 0 */
	tp_inter(t, 16, 0, 8, 16, L0(0, 3, 0));
	tp_intra(t, 0, 24, 16, 8);
	tp_inter(t, 0, 0, 16, 16, L0(0, 3, 0));
	{
		static const ex e[5] = { E0(0, 1, 0), E0(0, 3, 0), E0(0, 4, 0), E0(0, 0, 0), E0(0, 0, 0) };
		check_merge(t, "M2d B2 = B1", 16, 16, 8, 16, 16, 8, 8, 0, 5, e);
	}
	/* M2e: same motion vectors but another reference index is different motion; another list is too */
	tp_inter(t, 16, 0, 8, 16, MV(1, 0, 1, 0, -1, 0, 0));
	tp_inter(t, 0, 16, 16, 8, MV(1, 0, 1, 0, -1, 77, 77));   /* L1 fields unused: must not be compared */
	tp_inter(t, 24, 0, 8, 16, L0(0, 4, 0));
	tp_inter(t, 0, 0, 16, 16, L0(0, 9, 9));
	{
		static const ex e[5] = { E0(0, 1, 0), E0(0, 4, 0), E0(0, 9, 9), E0(0, 0, 0), E0(0, 0, 0) };
		check_merge(t, "M2e unused list ignored in the comparison", 16, 16, 8, 16, 16, 8, 8, 0, 5, e);
	}

	/* M3: 16x16 CU Nx2N; partIdx 1 at (24,16) 8x16: A1 (23,31) lies in PU 0 -> excluded; B1 (31,15), B0 (32,15),
	   B2 (23,15) in; A0 (23,32) not decoded. PU 0's motion is stored but the CU is not marked decoded yet. */
	tp_init(t, 64, 64, 4, 2);
	se = tp_slice(t, 0, 0, 6, HEVC_SLICE_P);
	tp_list(se, 0, 3, p876, NULL);
	t->c.cur_poc = 9;
	tp_inter(t, 0, 0, 16, 16, L0(0, 13, 1));
	tp_inter(t, 16, 0, 8, 16, L0(0, 9, 1));
	tp_inter(t, 24, 0, 8, 16, L0(0, 10, 1));
	tp_inter(t, 32, 0, 16, 16, L0(0, 11, 1));
	tp_inter(t, 0, 16, 16, 16, L0(0, 12, 1));
	{
		static const ex e[5] = { E0(0, 12, 1), E0(0, 9, 1), E0(0, 10, 1), E0(0, 13, 1), E0(0, 0, 0) };
		check_merge(t, "M3 Nx2N partIdx 0", 16, 16, 16, 16, 16, 8, 16, 0, 5, e);
	}
	tp_cur(t, 16, 16, 8, 16, L0(0, 7, 7));
	{
		static const ex e[5] = { E0(0, 10, 1), E0(0, 11, 1), E0(0, 9, 1), E0(0, 0, 0), E0(1, 0, 0) };
		check_merge(t, "M3 Nx2N partIdx 1 (no A1)", 16, 16, 16, 24, 16, 8, 16, 1, 5, e);
	}
	/* AMVP of the same PU has no partIdx exclusion: A1 = PU 0 of the same CU (6.4.2 sameCb), B0 (32,15) */
	check_amvp(t, "M3 AMVP Nx2N partIdx 1", 16, 16, 16, 24, 16, 8, 16, 1, 0, 0, 7, 7, 11, 1);
	/* nLx2N partIdx 1 at (20,16) 12x16 (A1 (19,31) in PU 0 -> excluded); nRx2N partIdx 1 at (28,16) 4x16 */
	tp_cur(t, 16, 16, 4, 16, L0(0, 7, 7));
	{
		/* B1 (31,15) = (10,1), B0 (32,15) = (11,1), A0 (19,32) not decoded, B2 (19,15) = (9,1) */
		static const ex e[5] = { E0(0, 10, 1), E0(0, 11, 1), E0(0, 9, 1), E0(0, 0, 0), E0(1, 0, 0) };
		check_merge(t, "M3 nLx2N partIdx 1", 16, 16, 16, 20, 16, 12, 16, 1, 5, e);
	}
	tp_cur(t, 16, 16, 12, 16, L0(0, 7, 7));
	{
		/* B1 (31,15) = (10,1), B0 (32,15) = (11,1), B2 (27,15) = (10,1) = B1 -> pruned */
		static const ex e[5] = { E0(0, 10, 1), E0(0, 11, 1), E0(0, 0, 0), E0(1, 0, 0), E0(2, 0, 0) };
		check_merge(t, "M3 nRx2N partIdx 1", 16, 16, 16, 28, 16, 4, 16, 1, 5, e);
	}

	/* M3b: 16x16 CU 2NxN; partIdx 1 at (16,24) 16x8: B1 (31,23) in PU 0 -> excluded; A1 (15,31); B0 (32,23) in CTB
	   6 not decoded; A0 (15,32) not decoded; B2 (15,23) differs from A1 */
	tp_init(t, 64, 64, 4, 2);
	se = tp_slice(t, 0, 0, 6, HEVC_SLICE_P);
	tp_list(se, 0, 3, p876, NULL);
	t->c.cur_poc = 9;
	tp_inter(t, 0, 0, 64, 16, L0(2, 40, 40));
	tp_inter(t, 0, 16, 16, 8, L0(1, -3, 2));
	tp_inter(t, 0, 24, 16, 8, L0(1, -4, 2));
	tp_cur(t, 16, 16, 16, 8, L0(0, 6, 6));
	{
		static const ex e[5] = { E0(1, -4, 2), E0(1, -3, 2), E0(0, 0, 0), E0(1, 0, 0), E0(2, 0, 0) };
		check_merge(t, "M3b 2NxN partIdx 1 (no B1)", 16, 16, 16, 16, 24, 16, 8, 1, 5, e);
	}
	/* AMVP: A1 (15,31) refers to POC 7, target POC 8 -> scaled: td 2, tb 1 -> dsf 128 -> (-2, 1); B1 (31,23) is
	   PU 0 of this CU (no exclusion in AMVP) -> (6, 6) */
	check_amvp(t, "M3b AMVP 2NxN partIdx 1", 16, 16, 16, 16, 24, 16, 8, 1, 0, 0, -2, 1, 6, 6);
	/* 2NxnU partIdx 1 at (16,20) 16x12 and 2NxnD partIdx 1 at (16,28) 16x4: B1 in PU 0 -> excluded */
	tp_cur(t, 16, 16, 16, 4, L0(0, 6, 6));
	{
		/* A1 (15,31) = (-4,2) r1; B0 (32,19) not decoded; A0 not decoded; B2 (15,19) = (-3,2) r1 */
		static const ex e[5] = { E0(1, -4, 2), E0(1, -3, 2), E0(0, 0, 0), E0(1, 0, 0), E0(2, 0, 0) };
		check_merge(t, "M3b 2NxnU partIdx 1", 16, 16, 16, 16, 20, 16, 12, 1, 5, e);
	}
	tp_cur(t, 16, 16, 16, 12, L0(0, 6, 6));
	{
		/* A1 (15,31) = (-4,2) r1; B2 (15,27) = (-4,2) r1 -> pruned */
		static const ex e[5] = { E0(1, -4, 2), E0(0, 0, 0), E0(1, 0, 0), E0(2, 0, 0), E0(0, 0, 0) };
		check_merge(t, "M3b 2NxnD partIdx 1", 16, 16, 16, 16, 28, 16, 4, 1, 5, e);
	}

	/* M4: inter NxN 16x16 CU at (16,16), 8x8 PUs P0 (16,16) P1 (24,16) P2 (16,24) P3 (24,24), decoded in order.
	   P1: A1 (23,23) = P0; A0 (23,24) lies in P2 -> unavailable by the NxN rule of 6.4.2 although stale motion is in
	   the map; B1 (31,15), B0 (32,15), B2 (23,15). */
	tp_init(t, 64, 64, 4, 2);
	se = tp_slice(t, 0, 0, 6, HEVC_SLICE_P);
	tp_list(se, 0, 3, p876, NULL);
	t->c.cur_poc = 9;
	tp_inter(t, 0, 0, 16, 16, L0(0, 13, 1));
	tp_inter(t, 16, 0, 8, 16, L0(0, 9, 1));
	tp_inter(t, 24, 0, 8, 16, L0(0, 10, 1));
	tp_inter(t, 32, 0, 16, 16, L0(0, 11, 1));
	tp_inter(t, 0, 16, 16, 8, L0(1, 30, 0));
	tp_inter(t, 0, 24, 16, 8, L0(1, 31, 0));
	tp_cur(t, 16, 16, 8, 8, L0(0, 7, 7));
	tp_cur(t, 16, 24, 8, 8, L0(0, 99, 99));      /* not decoded yet (stale) */
	tp_cur(t, 24, 24, 8, 8, L0(0, 98, 98));      /* not decoded yet (stale) */
	{
		static const ex e[5] = { E0(0, 7, 7), E0(0, 10, 1), E0(0, 11, 1), E0(0, 9, 1), E0(0, 0, 0) };
		check_merge(t, "M4 NxN partIdx 1", 16, 16, 16, 24, 16, 8, 8, 1, 5, e);
	}
	/* AMVP P1: without the NxN rule A0 = (99,99) refIdx 0 would win */
	check_amvp(t, "M4 AMVP NxN partIdx 1", 16, 16, 16, 24, 16, 8, 8, 1, 0, 0, 7, 7, 11, 1);
	tp_cur(t, 24, 16, 8, 8, L0(0, 20, 0));
	{
		/* P2: A1 (15,31) = (31,0) r1; B1 (23,23) = P0; B0 (24,23) = P1 (same CB, decoded); A0 (15,32) not decoded;
		   B2 (15,23) = (30,0) r1 */
		static const ex e[5] = { E0(1, 31, 0), E0(0, 7, 7), E0(0, 20, 0), E0(1, 30, 0), E0(0, 0, 0) };
		check_merge(t, "M4 NxN partIdx 2", 16, 16, 16, 16, 24, 8, 8, 2, 5, e);
	}
	tp_cur(t, 16, 24, 8, 8, L0(0, 21, 0));
	{
		/* P3: A1 (23,31) = P2; B1 (31,23) = P1; B0 (32,23) not decoded; A0 (23,32) not decoded; B2 (23,23) = P0 */
		static const ex e[5] = { E0(0, 21, 0), E0(0, 20, 0), E0(0, 7, 7), E0(0, 0, 0), E0(1, 0, 0) };
		check_merge(t, "M4 NxN partIdx 3", 16, 16, 16, 24, 24, 8, 8, 3, 5, e);
	}

	/* M6: merge estimation regions. Picture 64x64, one CTB 64. CU 8x8 at (16,24): A1 (15,31), B2 (15,23), B1 (23,23)
	   and B0 (24,23) precede it in z-order, A0 (15,32) does not. Log2ParMrgLevel 4: B1, B0 lie in the CU's 16x16
	   region (1,1) -> excluded, A1 and B2 (region (0,1)) stay. Log2ParMrgLevel 2: all four. */
	for (int pml = 2; pml <= 4; pml += 2) {
		tp_init(t, 64, 64, 6, pml);
		se = tp_slice(t, 0, 0, 1, HEVC_SLICE_P);
		tp_list(se, 0, 1, p876, NULL);
		t->c.cur_poc = 9;
		tp_inter(t, 0, 0, 64, 16, L0(0, 50, 50));
		tp_inter(t, 0, 24, 16, 8, L0(0, 1, 1));
		tp_inter(t, 0, 16, 16, 8, L0(0, 2, 2));
		tp_inter(t, 16, 16, 8, 8, L0(0, 3, 3));
		tp_inter(t, 24, 16, 8, 8, L0(0, 4, 4));
		if (pml == 4) {
			static const ex e[5] = { E0(0, 1, 1), E0(0, 2, 2), E0(0, 0, 0), E0(0, 0, 0), E0(0, 0, 0) };
			check_merge(t, "M6 Log2ParMrgLevel 4", 16, 24, 8, 16, 24, 8, 8, 0, 5, e);
		} else {
			static const ex e[5] = { E0(0, 1, 1), E0(0, 3, 3), E0(0, 4, 4), E0(0, 2, 2), E0(0, 0, 0) };
			check_merge(t, "M6 Log2ParMrgLevel 2", 16, 24, 8, 16, 24, 8, 8, 0, 5, e);
		}
		/* AMVP ignores the merge estimation region: A1 (1,1), B0 (4,4) */
		check_amvp(t, "M6 AMVP", 16, 24, 8, 16, 24, 8, 8, 0, 0, 0, 1, 1, 4, 4);
	}
	/* M6b: Log2ParMrgLevel 5 (32x32 regions), CTB 64, 16x16 CU at (16,16): A1 (15,31), B1 (31,15), B2 (15,15) all in
	   region (0,0) -> excluded; B0 (32,15), A0 (15,32) follow in z-order -> nothing but zero candidates */
	tp_init(t, 64, 64, 6, 5);
	se = tp_slice(t, 0, 0, 1, HEVC_SLICE_P);
	tp_list(se, 0, 2, p876, NULL);
	t->c.cur_poc = 9;
	tp_inter(t, 0, 0, 32, 16, L0(0, 1, 1));
	tp_inter(t, 0, 16, 16, 16, L0(1, 2, 2));
	{
		static const ex e[5] = { E0(0, 0, 0), E0(1, 0, 0), E0(0, 0, 0), E0(0, 0, 0), E0(0, 0, 0) };
		check_merge(t, "M6b Log2ParMrgLevel 5", 16, 16, 16, 16, 16, 16, 16, 0, 5, e);
	}

	/* M7: second slice. Slice 0 = CTBs 0, 1 (B), slice 1 = CTBs 2..5 (P, POCs 8, 6). CU 8x8 at (16,16) in CTB 5:
	   A1 (15,23), A0 (15,24) in CTB 4 (slice 1, same motion -> A0 pruned); B1, B0 (CTB 1), B2 (CTB 0) in slice 0 ->
	   unavailable. Zero: refIdx 0, 1, then 0. */
	tp_init(t, 64, 64, 4, 2);
	{
		static const int p86[2] = { 8, 6 };
		hevc_slice_ent *s0 = tp_slice(t, 0, 0, 2, HEVC_SLICE_B);

		tp_list(s0, 0, 2, p86, NULL);
		tp_list(s0, 1, 2, p86, NULL);
		se = tp_slice(t, 1, 2, 6, HEVC_SLICE_P);
		tp_list(se, 0, 2, p86, NULL);
	}
	t->c.se = se;
	t->c.cur_poc = 9;
	tp_inter(t, 0, 16, 16, 16, L0(1, 2, 3));
	tp_inter(t, 16, 0, 16, 16, L0(0, 5, 5));
	tp_inter(t, 0, 0, 16, 16, L0(0, 6, 6));
	tp_inter(t, 32, 0, 32, 16, L0(0, 7, 7));
	{
		static const ex e[5] = { E0(1, 2, 3), E0(0, 0, 0), E0(1, 0, 0), E0(0, 0, 0), E0(0, 0, 0) };
		check_merge(t, "M7 second slice", 16, 16, 8, 16, 16, 8, 8, 0, 5, e);
	}
	/* AMVP target POC 8: A0 (15,24) refers to POC 6 -> scaled td 3 tb 1 -> dsf 85: (2,3) -> (1,1); B in slice 0 */
	check_amvp(t, "M7 AMVP second slice", 16, 16, 8, 16, 16, 8, 8, 0, 0, 0, 1, 1, 0, 0);
}

static void test_merge_b(void)
{
	tpic *t = &T;
	hevc_slice_ent *se;
	static const int p84[2] = { 8, 4 }, p1216[2] = { 12, 16 };

	/* M5: Log2ParMrgLevel 3, B slice (POC 10, L0 {8, 4}, L1 {12, 16}). CU 8x8 at (16,16) -> singleMCLFlag: every PU
	   uses the list of the 8x8 2Nx2N PU. A1 (15,23) bi; B1 (23,15) L0 r1; B0 (24,15) bi like A1 but compared with B1
	   only; A0 (15,24) L1 r1; four -> no B2. Combined (numOrigMergeCand 4): combIdx 0 (A1, B1): B1 has no L1;
	   combIdx 1 (B1, A1): L0 r1 (5,0) + L1 r0 (-1,-2), POC 4 vs 12 -> added, list full. */
	tp_init(t, 64, 64, 4, 3);
	se = tp_slice(t, 0, 0, 6, HEVC_SLICE_B);
	tp_list(se, 0, 2, p84, NULL);
	tp_list(se, 1, 2, p1216, NULL);
	t->c.cur_poc = 10;
	tp_inter(t, 0, 0, 16, 16, L0(0, 6, 6));
	tp_inter(t, 16, 0, 8, 16, L0(1, 5, 0));
	tp_inter(t, 24, 0, 8, 16, BI(0, 1, 2, 0, -1, -2));
	tp_inter(t, 32, 0, 32, 16, L0(0, 60, 60));
	tp_inter(t, 0, 16, 16, 8, BI(0, 1, 2, 0, -1, -2));
	tp_inter(t, 0, 24, 16, 8, L1(1, 3, 3));
	{
		static const ex e[5] = { EB(0, 1, 2, 0, -1, -2), E0(1, 5, 0), EB(0, 1, 2, 0, -1, -2), E1(1, 3, 3),
		                         EB(1, 5, 0, 0, -1, -2) };
		check_merge(t, "M5 2Nx2N 8x8 (bi kept)", 16, 16, 8, 16, 16, 8, 8, 0, 5, e);
	}
	{
		/* 8x4 PUs of 2NxN: same list, every bi candidate becomes L0 only (nOrigPbW + nOrigPbH == 12) */
		static const ex e[5] = { E0(0, 1, 2), E0(1, 5, 0), E0(0, 1, 2), E1(1, 3, 3), E0(1, 5, 0) };

		check_merge(t, "M5 singleMCL 2NxN partIdx 0 (8x4)", 16, 16, 8, 16, 16, 8, 4, 0, 5, e);
		tp_cur(t, 16, 16, 8, 4, L0(0, 50, 50));
		check_merge(t, "M5 singleMCL 2NxN partIdx 1 (8x4)", 16, 16, 8, 16, 20, 8, 4, 1, 5, e);
		check_merge(t, "M5 singleMCL Nx2N partIdx 1 (4x8)", 16, 16, 8, 20, 16, 4, 8, 1, 5, e);
	}
	/* M5b: the same maps with Log2ParMrgLevel 2: PU 1 of 2NxN at (16,20) 8x4 has its own list: A1 (15,23) bi; B1
	   (23,19) in PU 0 -> excluded; B0 (24,19) not decoded yet; A0 (15,24) L1 r1; B2 (15,19) = A1 -> pruned.
	   Combined: (A1, A0): L0 r0 (1,2) + L1 r1 (3,3), POC 8 vs 16 -> added; (A0, A1): A0 has no L0. Zero: bi refIdx
	   0, 1 (numRefIdx 2). Then the 8x4 rule. */
	t->pps.log2_parallel_merge_level = 2;
	{
		static const ex e[5] = { E0(0, 1, 2), E1(1, 3, 3), E0(0, 1, 2), E0(0, 0, 0), E0(1, 0, 0) };
		check_merge(t, "M5b 2NxN partIdx 1 (8x4) without singleMCL", 16, 16, 8, 16, 20, 8, 4, 1, 5, e);
	}

	/* M11: zero candidates. B slice L0 {8, 6, 4}, L1 {12, 14}: numRefIdx 2 -> bi refIdx 0, 1, then 0 */
	{
		static const int p864[3] = { 8, 6, 4 }, p1214[2] = { 12, 14 };

		tp_init(t, 64, 64, 4, 2);
		se = tp_slice(t, 0, 0, 6, HEVC_SLICE_B);
		tp_list(se, 0, 3, p864, NULL);
		tp_list(se, 1, 2, p1214, NULL);
		t->c.cur_poc = 10;
		tp_intra(t, 0, 0, 64, 32);
		{
			static const ex e[5] = { EB(0, 0, 0, 0, 0, 0), EB(1, 0, 0, 1, 0, 0), EB(0, 0, 0, 0, 0, 0),
			                         EB(0, 0, 0, 0, 0, 0), EB(0, 0, 0, 0, 0, 0) };
			check_merge(t, "M11 zero B", 16, 16, 16, 16, 16, 16, 16, 0, 5, e);
		}
		/* with one spatial candidate (A1) zeroIdx still starts at 0 */
		tp_inter(t, 0, 16, 16, 16, L1(1, 3, -3));
		{
			static const ex e[5] = { E1(1, 3, -3), EB(0, 0, 0, 0, 0, 0), EB(1, 0, 0, 1, 0, 0), EB(0, 0, 0, 0, 0, 0),
			                         EB(0, 0, 0, 0, 0, 0) };
			check_merge(t, "M11 one candidate + zero B", 16, 16, 16, 16, 16, 16, 16, 0, 5, e);
		}
	}
	{
		static const int p6[6] = { 9, 8, 7, 6, 5, 4 };

		tp_init(t, 64, 64, 4, 2);
		se = tp_slice(t, 0, 0, 6, HEVC_SLICE_P);
		tp_list(se, 0, 4, p6, NULL);
		t->c.cur_poc = 10;
		tp_intra(t, 0, 0, 64, 32);
		{
			static const ex e[5] = { E0(0, 0, 0), E0(1, 0, 0), E0(2, 0, 0), E0(3, 0, 0), E0(0, 0, 0) };
			check_merge(t, "M11 zero P 4 refs", 16, 16, 16, 16, 16, 16, 16, 0, 5, e);
		}
		tp_list(se, 0, 6, p6, NULL);
		{
			static const ex e[5] = { E0(0, 0, 0), E0(1, 0, 0), E0(2, 0, 0), E0(3, 0, 0), E0(4, 0, 0) };
			check_merge(t, "M11 zero P 6 refs", 16, 16, 16, 16, 16, 16, 16, 0, 5, e);
		}
		/* 8x4 PU at (16,16) of an 8x8 CU: zero candidates are L0 only in P slices anyway */
		{
			static const ex e[5] = { E0(0, 0, 0), E0(1, 0, 0), E0(2, 0, 0), E0(3, 0, 0), E0(4, 0, 0) };
			check_merge(t, "M11 zero P 8x4", 16, 16, 8, 16, 16, 8, 4, 0, 5, e);
		}
	}

	/* M12: combined candidates and "DiffPicOrderCnt(...) != 0 || mv differ". B slice POC 10, L0 {8, 6}, L1 {12, 8}
	   (L1[1] is the picture L0[0]). CU 8x8 at (16,16): A1 L0 r0 (1,1); B1 L1 r1 (1,1); B0 bi L0 r1 (2,2) L1 r0 (3,3);
	   A0, B2 intra. combIdx 0 (A1,B1): POC 8 == 8 and mv equal -> not added (a test of refIdx would add it);
	   1 (B1,A1) no L0; 2 (A1,B0): L0 r0 (1,1) + L1 r0 (3,3) added; 3 (B0,A1) no L1; 4 (B1,B0) no L0;
	   5 (B0,B1): L0 r1 (2,2) + L1 r1 (1,1), POC 6 vs 8 -> added. */
	{
		static const int p86[2] = { 8, 6 }, p128[2] = { 12, 8 };

		tp_init(t, 64, 64, 4, 2);
		se = tp_slice(t, 0, 0, 6, HEVC_SLICE_B);
		tp_list(se, 0, 2, p86, NULL);
		tp_list(se, 1, 2, p128, NULL);
		t->c.cur_poc = 10;
		tp_intra(t, 0, 0, 16, 16);
		tp_intra(t, 0, 24, 16, 8);
		tp_inter(t, 0, 16, 16, 8, L0(0, 1, 1));
		tp_inter(t, 16, 0, 8, 16, L1(1, 1, 1));
		tp_inter(t, 24, 0, 8, 16, BI(1, 2, 2, 0, 3, 3));
		tp_inter(t, 32, 0, 32, 16, L0(0, 70, 70));
		{
			static const ex e[5] = { E0(0, 1, 1), E1(1, 1, 1), EB(1, 2, 2, 0, 3, 3), EB(0, 1, 1, 0, 3, 3),
			                         EB(1, 2, 2, 1, 1, 1) };
			check_merge(t, "M12 combined, same picture and vector", 16, 16, 8, 16, 16, 8, 8, 0, 5, e);
		}
		se->max_num_merge_cand = 4;
		{
			static const ex e[4] = { E0(0, 1, 1), E1(1, 1, 1), EB(1, 2, 2, 0, 3, 3), EB(0, 1, 1, 0, 3, 3) };
			check_merge(t, "M12 combined, MaxNumMergeCand 4", 16, 16, 8, 16, 16, 8, 8, 0, 4, e);
		}
		se->max_num_merge_cand = 3;
		{
			static const ex e[3] = { E0(0, 1, 1), E1(1, 1, 1), EB(1, 2, 2, 0, 3, 3) };
			check_merge(t, "M12 numOrigMergeCand == MaxNumMergeCand: no combined", 16, 16, 8, 16, 16, 8, 8, 0, 3, e);
		}
		/* same picture, different vector -> combIdx 0 is added */
		se->max_num_merge_cand = 5;
		tp_inter(t, 16, 0, 8, 16, L1(1, 1, 2));
		{
			static const ex e[5] = { E0(0, 1, 1), E1(1, 1, 2), EB(1, 2, 2, 0, 3, 3), EB(0, 1, 1, 1, 1, 2),
			                         EB(0, 1, 1, 0, 3, 3) };
			check_merge(t, "M12b combined, same picture other vector", 16, 16, 8, 16, 16, 8, 8, 0, 5, e);
		}
		/* AMVP, target L0 r0 (POC 8): A0 intra, A1 L0 r0 -> (1,1); B0 bi: L0 r1 POC 6 no, L1 r0 POC 12 no; B1 L1 r1
		   POC 8 = the target picture through list 1 -> (1,2) */
		check_amvp(t, "A2 AMVP B, B1 through LY", 16, 16, 8, 16, 16, 8, 8, 0, 0, 0, 1, 1, 1, 2);
		/* target L1 r1 (POC 8): A1 L1 unused, L0 r0 POC 8 -> (1,1) through LY; B0: L1 r0 POC 12, L0 r1 POC 6 no;
		   B1 L1 r1 -> (1,2) */
		check_amvp(t, "A2 AMVP B, target L1", 16, 16, 8, 16, 16, 8, 8, 0, 1, 1, 1, 1, 1, 2);
		/* target L1 r0 (POC 12): no same picture among A0, A1 -> A1 L0 r0 scaled td 2 tb -2: tx 8192, dsf
		   (-16384 + 32) >> 6 = -256 -> (1,1) -> (-1,-1); B0 L1 r0 is POC 12 -> (3,3) */
		check_amvp(t, "A2 AMVP B, target L1 POC 12", 16, 16, 8, 16, 16, 8, 8, 0, 1, 0, -1, -1, 3, 3);
	}
}

static void test_temporal(void)
{
	tpic *t = &T;
	hevc_slice_ent *se;
	static const int p8[1] = { 8 }, p86[2] = { 8, 6 };

	/* M8: P slice POC 9, L0 {8}; every spatial neighbour intra; colPic blocks per 16x16 (4 x 4). Expected list:
	   [Col, zero refIdx 0 x 4]. */
	tp_init(t, 64, 64, 4, 2);
	se = tp_slice(t, 0, 0, 16, HEVC_SLICE_P);
	tp_list(se, 0, 1, p8, NULL);
	t->c.cur_poc = 9;
	tp_intra(t, 0, 0, 64, 64);
	se->temporal_mvp = 1;
	t->c.col_pic = &t->col;
	col_set(t, 2, 1, HEVC_COL_L0, 40, -40, 1, 0, 0, 0);    /* (32,16) */
	col_set(t, 1, 1, HEVC_COL_L0, 80, 80, 1, 0, 0, 0);     /* (16,16) */
	col_set(t, 2, 2, HEVC_COL_L0, 60, 60, 1, 0, 0, 0);     /* (32,32) */
	col_set(t, 3, 1, HEVC_COL_L0, 70, 70, 1, 0, 0, 0);     /* (48,16) */
	col_set(t, 1, 3, HEVC_COL_L0, 90, 90, 1, 0, 0, 0);     /* (16,48) */
	{
		/* CU 8x8 at (24,16): bottom right (32,24) is in the CTB row of the PU -> block (2,1) */
		static const ex e[5] = { E0(0, 40, -40), E0(0, 0, 0), E0(0, 0, 0), E0(0, 0, 0), E0(0, 0, 0) };
		check_merge(t, "M8 bottom right", 24, 16, 8, 24, 16, 8, 8, 0, 5, e);
	}
	{
		/* CU 8x8 at (24,24): bottom right (32,32) is in the next CTB row -> centre (28,28) -> block (1,1) */
		static const ex e[5] = { E0(0, 80, 80), E0(0, 0, 0), E0(0, 0, 0), E0(0, 0, 0), E0(0, 0, 0) };
		check_merge(t, "M8 bottom right across the CTB row -> centre", 24, 24, 8, 24, 24, 8, 8, 0, 5, e);
	}
	{
		/* CU 8x8 at (56,16): bottom right (64,24) outside the picture -> centre (60,20) -> block (3,1) */
		static const ex e[5] = { E0(0, 70, 70), E0(0, 0, 0), E0(0, 0, 0), E0(0, 0, 0), E0(0, 0, 0) };
		check_merge(t, "M8 bottom right outside the picture", 56, 16, 8, 56, 16, 8, 8, 0, 5, e);
	}
	{
		/* CU 8x8 at (16,56): bottom right (24,64) below the picture (and the CTB row) -> centre (20,60) -> (1,3) */
		static const ex e[5] = { E0(0, 90, 90), E0(0, 0, 0), E0(0, 0, 0), E0(0, 0, 0), E0(0, 0, 0) };
		check_merge(t, "M8 bottom right below the picture", 16, 56, 8, 16, 56, 8, 8, 0, 5, e);
	}
	/* bottom right intra -> centre */
	col_set(t, 2, 1, 0, 40, -40, 1, 0, 0, 0);
	{
		static const ex e[5] = { E0(0, 80, 80), E0(0, 0, 0), E0(0, 0, 0), E0(0, 0, 0), E0(0, 0, 0) };
		check_merge(t, "M8 bottom right intra -> centre", 24, 16, 8, 24, 16, 8, 8, 0, 5, e);
	}
	/* bottom right long-term (target short-term) -> availableFlagLXCol 0 -> centre */
	col_set(t, 2, 1, HEVC_COL_L0 | HEVC_COL_LT0, 40, -40, 1, 0, 0, 0);
	{
		static const ex e[5] = { E0(0, 80, 80), E0(0, 0, 0), E0(0, 0, 0), E0(0, 0, 0), E0(0, 0, 0) };
		check_merge(t, "M8 bottom right long-term mismatch -> centre", 24, 16, 8, 24, 16, 8, 8, 0, 5, e);
	}
	/* both unavailable -> no temporal candidate */
	col_set(t, 1, 1, 0, 0, 0, 0, 0, 0, 0);
	{
		static const ex e[5] = { E0(0, 0, 0), E0(0, 0, 0), E0(0, 0, 0), E0(0, 0, 0), E0(0, 0, 0) };
		check_merge(t, "M8 no collocated motion", 24, 16, 8, 24, 16, 8, 8, 0, 5, e);
	}
	/* scaling: colPocDiff 2, currPocDiff 1 -> tx 8192, dsf 128: (40,-40) -> (20,-20) */
	col_set(t, 2, 1, HEVC_COL_L0, 40, -40, 2, 0, 0, 0);
	{
		static const ex e[5] = { E0(0, 20, -20), E0(0, 0, 0), E0(0, 0, 0), E0(0, 0, 0), E0(0, 0, 0) };
		check_merge(t, "M8 scaled", 24, 16, 8, 24, 16, 8, 8, 0, 5, e);
	}
	/* a collocated block with L1 only: listCol L1 */
	col_set(t, 2, 1, HEVC_COL_L1, 0, 0, 0, -6, 6, 1);
	{
		static const ex e[5] = { E0(0, -6, 6), E0(0, 0, 0), E0(0, 0, 0), E0(0, 0, 0), E0(0, 0, 0) };
		check_merge(t, "M8 collocated L1 only", 24, 16, 8, 24, 16, 8, 8, 0, 5, e);
	}
	/* slice_temporal_mvp_enabled_flag 0 */
	se->temporal_mvp = 0;
	{
		static const ex e[5] = { E0(0, 0, 0), E0(0, 0, 0), E0(0, 0, 0), E0(0, 0, 0), E0(0, 0, 0) };
		check_merge(t, "M8 TMVP off", 24, 16, 8, 24, 16, 8, 8, 0, 5, e);
	}
	se->temporal_mvp = 1;

	/* the CTB row rule with bigger CTBs: 16x16 CU at (0,16); bottom right (16,32): CTB 64 -> same row -> block
	   (1,2); CTB 32 -> next row -> centre (8,24) -> block (0,1) */
	for (int log2_ctb = 5; log2_ctb <= 6; log2_ctb++) {
		tp_init(t, 64, 64, log2_ctb, 2);
		se = tp_slice(t, 0, 0, log2_ctb == 5 ? 4 : 1, HEVC_SLICE_P);
		tp_list(se, 0, 1, p8, NULL);
		t->c.cur_poc = 9;
		tp_intra(t, 0, 0, 64, 64);
		se->temporal_mvp = 1;
		t->c.col_pic = &t->col;
		col_set(t, 1, 2, HEVC_COL_L0, 12, 0, 1, 0, 0, 0);
		col_set(t, 0, 1, HEVC_COL_L0, 0, 12, 1, 0, 0, 0);
		{
			static const ex e64[5] = { E0(0, 12, 0), E0(0, 0, 0), E0(0, 0, 0), E0(0, 0, 0), E0(0, 0, 0) };
			static const ex e32[5] = { E0(0, 0, 12), E0(0, 0, 0), E0(0, 0, 0), E0(0, 0, 0), E0(0, 0, 0) };

			check_merge(t, log2_ctb == 6 ? "M8 CTB 64 bottom right" : "M8 CTB 32 centre", 0, 16, 16, 0, 16, 16, 16, 0,
			            5, log2_ctb == 6 ? e64 : e32);
		}
	}

	/* M9: B slice POC 10, L0 {8, 4}, L1 {12, 16} (L1 after the current picture -> NoBackwardPredFlag 0). The
	   collocated block is bi: L0 (8,8) colPocDiff 4, L1 (-4,4) colPocDiff -4.
	   collocated_from_l0 1 -> listCol L1 for both lists: L0Col: td -4 tb 2 -> tx -4096, dsf -128 -> (2,-2);
	   L1Col: td -4 tb -2 -> dsf 128 -> (-2,2). numOrigMergeCand 1 -> no combined; zero bi refIdx 0, 1, 0, 0. */
	tp_init(t, 64, 64, 4, 2);
	se = tp_slice(t, 0, 0, 16, HEVC_SLICE_B);
	{
		static const int p84[2] = { 8, 4 }, p1216[2] = { 12, 16 };

		tp_list(se, 0, 2, p84, NULL);
		tp_list(se, 1, 2, p1216, NULL);
	}
	t->c.cur_poc = 10;
	tp_intra(t, 0, 0, 64, 64);
	se->temporal_mvp = 1;
	t->c.col_pic = &t->col;
	col_set(t, 2, 1, HEVC_COL_L0 | HEVC_COL_L1, 8, 8, 4, -4, 4, -4);
	{
		static const ex e[5] = { EB(0, 2, -2, 0, -2, 2), EB(0, 0, 0, 0, 0, 0), EB(1, 0, 0, 1, 0, 0),
		                         EB(0, 0, 0, 0, 0, 0), EB(0, 0, 0, 0, 0, 0) };
		check_merge(t, "M9 collocated_from_l0 1 -> col L1", 24, 16, 8, 24, 16, 8, 8, 0, 5, e);
	}
	/* collocated_from_l0 0 -> listCol L0: L0Col td 4 tb 2 -> dsf 128 -> (4,4); L1Col tb -2 -> dsf -128 -> (-4,-4) */
	se->collocated_from_l0 = 0;
	{
		static const ex e[5] = { EB(0, 4, 4, 0, -4, -4), EB(0, 0, 0, 0, 0, 0), EB(1, 0, 0, 1, 0, 0),
		                         EB(0, 0, 0, 0, 0, 0), EB(0, 0, 0, 0, 0, 0) };
		check_merge(t, "M9 collocated_from_l0 0 -> col L0", 24, 16, 8, 24, 16, 8, 8, 0, 5, e);
	}
	/* AMVP L1 refIdx 1 (POC 16, tb -6) from the collocated L0 (8,8) td 4: tx 4096, dsf (-24576 + 32) >> 6 = -384 ->
	   -384 * 8 = -3072 -> -((3072 + 127) >> 8) = -12 */
	check_amvp(t, "M9 AMVP L1 temporal", 24, 16, 8, 24, 16, 8, 8, 0, 1, 1, -12, -12, 0, 0);
	/* NoBackwardPredFlag 1 (L1 {6, 2}): listCol = LX whatever collocated_from_l0 says: L0Col (8,8) td 4 tb 2 ->
	   (4,4); L1Col (-4,4) td -4 tb 4 -> tx -4096, dsf (-16384 + 32) >> 6 = -256 -> (4,-4) */
	{
		static const int p62[2] = { 6, 2 };

		tp_list(se, 1, 2, p62, NULL);
	}
	{
		static const ex e[5] = { EB(0, 4, 4, 0, 4, -4), EB(0, 0, 0, 0, 0, 0), EB(1, 0, 0, 1, 0, 0),
		                         EB(0, 0, 0, 0, 0, 0), EB(0, 0, 0, 0, 0, 0) };
		check_merge(t, "M9 NoBackwardPredFlag 1, collocated_from_l0 0", 24, 16, 8, 24, 16, 8, 8, 0, 5, e);
		se->collocated_from_l0 = 1;
		check_merge(t, "M9 NoBackwardPredFlag 1, collocated_from_l0 1", 24, 16, 8, 24, 16, 8, 8, 0, 5, e);
	}

	/* M9b: P slice with a later reference (POC 10, L0 {12}) and a bi collocated block: NoBackwardPredFlag 0 ->
	   N = collocated_from_l0_flag, inferred 1 in a P slice (se says 0 here) -> col L1 (-4,4) td -4 tb -2 -> (-2,2) */
	{
		static const int p12[1] = { 12 };

		se = tp_slice(t, 0, 0, 16, HEVC_SLICE_P);
		tp_list(se, 0, 1, p12, NULL);
		se->num_ref[1] = 0;
		se->temporal_mvp = 1;
		se->collocated_from_l0 = 0;
		{
			static const ex e[5] = { E0(0, -2, 2), E0(0, 0, 0), E0(0, 0, 0), E0(0, 0, 0), E0(0, 0, 0) };
			check_merge(t, "M9b P slice, inferred collocated_from_l0", 24, 16, 8, 24, 16, 8, 8, 0, 5, e);
		}
		/* NoBackwardPredFlag 1 (L0 {8}; list 1 must not be looked at in a P slice, even when the slice table has a
		   stray entry there) -> col L0 (8,8) td 4 tb 2 */
		tp_list(se, 0, 1, p8, NULL);
		se->ref_poc[1][0] = 100;
		{
			static const ex e[5] = { E0(0, 4, 4), E0(0, 0, 0), E0(0, 0, 0), E0(0, 0, 0), E0(0, 0, 0) };
			check_merge(t, "M9b P slice, NoBackwardPredFlag 1", 24, 16, 8, 24, 16, 8, 8, 0, 5, e);
			se->num_ref[1] = 1;
			check_merge(t, "M9b P slice, stray list 1 entry", 24, 16, 8, 24, 16, 8, 8, 0, 5, e);
			se->num_ref[1] = 0;
		}
	}

	/* M10: long-term rules. P slice POC 10, L0 {2 (long-term)}: a short-term collocated vector -> unavailable;
	   a long-term one -> taken unscaled */
	{
		static const int p2[1] = { 2 }, lt1[1] = { 1 };

		tp_list(se, 0, 1, p2, lt1);
		col_set(t, 2, 1, HEVC_COL_L0, 8, 8, 4, 0, 0, 0);
		col_set(t, 1, 1, HEVC_COL_L0, 9, 9, 4, 0, 0, 0);
		{
			static const ex e[5] = { E0(0, 0, 0), E0(0, 0, 0), E0(0, 0, 0), E0(0, 0, 0), E0(0, 0, 0) };
			check_merge(t, "M10 long-term target, short-term col", 24, 16, 8, 24, 16, 8, 8, 0, 5, e);
		}
		col_set(t, 2, 1, HEVC_COL_L0 | HEVC_COL_LT0, 8, 8, 6, 0, 0, 0);
		{
			static const ex e[5] = { E0(0, 8, 8), E0(0, 0, 0), E0(0, 0, 0), E0(0, 0, 0), E0(0, 0, 0) };
			check_merge(t, "M10 long-term both, unscaled", 24, 16, 8, 24, 16, 8, 8, 0, 5, e);
		}
	}
	/* B slice POC 10, L0 {8}, L1 {3 (long-term)}; collocated bi: L0 (8,8) short-term td 4, L1 (-4,4) long-term;
	   NoBackwardPredFlag 1 -> listCol = LX: L0Col (4,4) scaled; L1Col long-term both -> (-4,4) */
	{
		static const int p3[1] = { 3 }, lt1[1] = { 1 };

		se = tp_slice(t, 0, 0, 16, HEVC_SLICE_B);
		tp_list(se, 0, 1, p8, NULL);
		tp_list(se, 1, 1, p3, lt1);
		se->temporal_mvp = 1;
		col_set(t, 2, 1, HEVC_COL_L0 | HEVC_COL_L1 | HEVC_COL_LT1, 8, 8, 4, -4, 4, 7);
		{
			static const ex e[5] = { EB(0, 4, 4, 0, -4, 4), EB(0, 0, 0, 0, 0, 0), EB(0, 0, 0, 0, 0, 0),
			                         EB(0, 0, 0, 0, 0, 0), EB(0, 0, 0, 0, 0, 0) };
			check_merge(t, "M10 B long-term L1", 24, 16, 8, 24, 16, 8, 8, 0, 5, e);
		}
		/* collocated L0 only, long-term: L0Col mismatch (target short-term); L1Col (target long-term) takes the col
		   L0 vector unscaled -> the candidate is L1 only */
		col_set(t, 2, 1, HEVC_COL_L0 | HEVC_COL_LT0, 5, 5, 3, 0, 0, 0);
		col_set(t, 1, 1, 0, 0, 0, 0, 0, 0, 0);
		{
			static const ex e[5] = { E1(0, 5, 5), EB(0, 0, 0, 0, 0, 0), EB(0, 0, 0, 0, 0, 0), EB(0, 0, 0, 0, 0, 0),
			                         EB(0, 0, 0, 0, 0, 0) };
			check_merge(t, "M10 Col L1 only", 24, 16, 8, 24, 16, 8, 8, 0, 5, e);
		}
	}

	/* M13: combined candidates with Col. B slice POC 10, L0 {8, 6}, L1 {12, 8}, collocated_from_l0 1, CU 8x8 at
	   (24,16): A1 (23,23) L0 r1 (2,2); col bi as in M9 -> Col bi r0 (2,-2) / r0 (-2,2) (L1Col tb = 10 - 12).
	   combIdx 0 (A1, Col): L0 r1 (2,2) + L1 r0 (-2,2), POC 6 vs 12 -> added; 1 (Col, A1): A1 has no L1. Zero bi
	   refIdx 0, 1. */
	{
		static const int p128[2] = { 12, 8 };

		tp_init(t, 64, 64, 4, 2);
		se = tp_slice(t, 0, 0, 16, HEVC_SLICE_B);
		tp_list(se, 0, 2, p86, NULL);
		tp_list(se, 1, 2, p128, NULL);
		t->c.cur_poc = 10;
		tp_intra(t, 0, 0, 64, 64);
		tp_inter(t, 16, 16, 8, 8, L0(1, 2, 2));
		se->temporal_mvp = 1;
		t->c.col_pic = &t->col;
		col_set(t, 2, 1, HEVC_COL_L0 | HEVC_COL_L1, 8, 8, 4, -4, 4, -4);
		{
			static const ex e[5] = { E0(1, 2, 2), EB(0, 2, -2, 0, -2, 2), EB(1, 2, 2, 0, -2, 2), EB(0, 0, 0, 0, 0, 0),
			                         EB(1, 0, 0, 1, 0, 0) };
			check_merge(t, "M13 combined with Col", 24, 16, 8, 24, 16, 8, 8, 0, 5, e);
		}
		/* MaxNumMergeCand 2 with three original candidates possible: A1, Col only */
		se->max_num_merge_cand = 2;
		{
			static const ex e[2] = { E0(1, 2, 2), EB(0, 2, -2, 0, -2, 2) };
			check_merge(t, "M13 MaxNumMergeCand 2", 24, 16, 8, 24, 16, 8, 8, 0, 2, e);
		}
		se->max_num_merge_cand = 5;
		/* an 8x4 PU sharing nothing: 2NxN partIdx 0 at (24,16) 8x4 of the 8x8 CU (Log2ParMrgLevel 2): A1 (23,19) L0
		   r1; B1 / B0 / B2 intra; Col: bottom right (32,20) -> block (2,1) -> bi -> L0 only (8x4 rule) */
		{
			static const ex e[5] = { E0(1, 2, 2), E0(0, 2, -2), E0(1, 2, 2), E0(0, 0, 0), E0(1, 0, 0) };
			check_merge(t, "M13 8x4 PU: Col and combined become L0", 24, 16, 8, 24, 16, 8, 4, 0, 5, e);
		}
	}
}

static void test_amvp(void)
{
	tpic *t = &T;
	hevc_slice_ent *se;
	static const int p86[2] = { 8, 6 };

	/* A4: isScaledFlag 0 (A0, A1 intra). P slice POC 9, L0 {8, 6}. CU 8x8 at (16,16): B0 (24,15) L0 r1 (12,-9),
	   B1 (23,15) L0 r0 (2,2), B2 (15,15) L0 r0 (7,7).
	   target r0 (POC 8): B first pass -> B1 (2,2); it becomes A; B again with scaling: B0 r1 td 3 tb 1 -> dsf 85 ->
	   (12,-9) -> (4,-3). */
	tp_init(t, 64, 64, 4, 2);
	se = tp_slice(t, 0, 0, 6, HEVC_SLICE_P);
	tp_list(se, 0, 2, p86, NULL);
	t->c.cur_poc = 9;
	tp_intra(t, 0, 16, 16, 16);
	tp_inter(t, 0, 0, 16, 16, L0(0, 7, 7));
	tp_inter(t, 16, 0, 8, 16, L0(0, 2, 2));
	tp_inter(t, 24, 0, 8, 16, L0(1, 12, -9));
	tp_inter(t, 32, 0, 32, 16, L0(0, 50, 50));
	check_amvp(t, "A4 isScaledFlag 0", 16, 16, 8, 16, 16, 8, 8, 0, 0, 0, 2, 2, 4, -3);
	/* target r1 (POC 6): B0 is the target picture -> A = (12,-9); B again: B0 first, equal POC distances -> unscaled
	   (12,-9) = A -> removed; no TMVP -> zero */
	check_amvp(t, "A4 isScaledFlag 0, same B twice", 16, 16, 8, 16, 16, 8, 8, 0, 0, 1, 12, -9, 0, 0);
	/* with A1 available (L0 r1 (30,30), not the target POC 8) isScaledFlag is 1: A = A1 scaled td 3 tb 1 ->
	   (10,10); B = B1 (2,2), never re-derived */
	tp_inter(t, 0, 16, 16, 8, L0(1, 30, 30));
	check_amvp(t, "A4 isScaledFlag 1", 16, 16, 8, 16, 16, 8, 8, 0, 0, 0, 10, 10, 2, 2);
	/* A available, B equal to A -> one candidate + zero */
	tp_inter(t, 16, 0, 8, 16, L0(0, 10, 10));
	tp_inter(t, 24, 0, 8, 16, L0(0, 10, 10));
	tp_inter(t, 0, 0, 16, 16, L0(0, 10, 10));
	check_amvp(t, "A4 A == B", 16, 16, 8, 16, 16, 8, 8, 0, 0, 0, 10, 10, 0, 0);

	/* A5: the equal-POC-distance rule with |t| >= 72. P slice POC 100, L0 {28} (tb 72), A0, A1 intra, B0 (24,15)
	   L0 r0 (1000,-1000), B1, B2 intra. A = B0 (1000,-1000); B re-derived from B0, same picture -> unscaled (HM /
	   ffmpeg) = A -> removed. (Scaling with td = tb = 72 would give distScaleFactor 257 -> (1004,-1004).) */
	{
		static const int p28[1] = { 28 };

		tp_init(t, 64, 64, 4, 2);
		se = tp_slice(t, 0, 0, 6, HEVC_SLICE_P);
		tp_list(se, 0, 1, p28, NULL);
		t->c.cur_poc = 100;
		tp_intra(t, 0, 0, 64, 32);
		tp_inter(t, 24, 0, 8, 16, L0(0, 1000, -1000));
		check_amvp(t, "A5 equal distance 72 not scaled", 16, 16, 8, 16, 16, 8, 8, 0, 0, 0, 1000, -1000, 0, 0);
	}

	/* A6: long-term. P slice POC 9, L0 {8, 2 LT, 1 LT}. CU 8x8 at (16,16): A0 (15,24) L0 r2 (7,7); A1 (15,23) L0 r0
	   (3,3); B0 (24,15) L0 r2 (5,5); B1 (23,15) L0 r0 (6,6); B2 intra. */
	{
		static const int p821[3] = { 8, 2, 1 }, lt[3] = { 0, 1, 1 };

		tp_init(t, 64, 64, 4, 2);
		se = tp_slice(t, 0, 0, 6, HEVC_SLICE_P);
		tp_list(se, 0, 3, p821, lt);
		t->c.cur_poc = 9;
		tp_intra(t, 0, 0, 16, 16);
		tp_inter(t, 0, 16, 16, 8, L0(0, 3, 3));
		tp_inter(t, 0, 24, 16, 8, L0(2, 7, 7));
		tp_inter(t, 16, 0, 8, 16, L0(0, 6, 6));
		tp_inter(t, 24, 0, 8, 16, L0(2, 5, 5));
		tp_inter(t, 32, 0, 32, 16, L0(0, 50, 50));
		/* target r1 (POC 2, LT): no same picture; A0 long-term like the target -> (7,7) unscaled; B: no same
		   picture, isScaledFlag 1 -> no B */
		check_amvp(t, "A6 long-term target", 16, 16, 8, 16, 16, 8, 8, 0, 0, 1, 7, 7, 0, 0);
		/* target r0 (POC 8): A1 same picture (3,3); B1 same picture (6,6) */
		check_amvp(t, "A6 short-term target", 16, 16, 8, 16, 16, 8, 8, 0, 0, 0, 3, 3, 6, 6);
		/* A1 intra: target r0: A0 long-term vs short-term target -> no A; B1 (6,6) */
		tp_intra(t, 0, 16, 16, 8);
		check_amvp(t, "A6 A0 long-term only", 16, 16, 8, 16, 16, 8, 8, 0, 0, 0, 6, 6, 0, 0);
	}

	/* A7: the temporal predictor. P slice POC 9, L0 {8, 6}, every spatial neighbour intra, CU 8x8 at (24,16):
	   bottom right block (2,1) L0 (5,-5) colPocDiff 1. */
	tp_init(t, 64, 64, 4, 2);
	se = tp_slice(t, 0, 0, 16, HEVC_SLICE_P);
	tp_list(se, 0, 2, p86, NULL);
	t->c.cur_poc = 9;
	tp_intra(t, 0, 0, 64, 64);
	se->temporal_mvp = 1;
	t->c.col_pic = &t->col;
	col_set(t, 2, 1, HEVC_COL_L0, 5, -5, 1, 0, 0, 0);
	/* target r1 (POC 6, tb 3): td 1 -> tx 16384, dsf (49152 + 32) >> 6 = 768 -> (15,-15) */
	check_amvp(t, "A7 temporal scaled", 24, 16, 8, 24, 16, 8, 8, 0, 0, 1, 15, -15, 0, 0);
	check_amvp(t, "A7 temporal", 24, 16, 8, 24, 16, 8, 8, 0, 0, 0, 5, -5, 0, 0);
	/* A1 (23,23) available (the 8x8 CU left of it in CTB 5) -> [A1, Col] */
	tp_inter(t, 16, 16, 8, 8, L0(0, 1, 1));
	check_amvp(t, "A7 A + temporal", 24, 16, 8, 24, 16, 8, 8, 0, 0, 0, 1, 1, 5, -5);
	/* B0 (32,15) different from A -> no temporal */
	tp_inter(t, 32, 0, 16, 16, L0(0, 9, 9));
	check_amvp(t, "A7 A + B, no temporal", 24, 16, 8, 24, 16, 8, 8, 0, 0, 0, 1, 1, 9, 9);
	/* B0 equal to A -> B removed -> temporal */
	tp_inter(t, 32, 0, 16, 16, L0(0, 1, 1));
	check_amvp(t, "A7 A == B + temporal", 24, 16, 8, 24, 16, 8, 8, 0, 0, 0, 1, 1, 5, -5);
}

/* ==== 3. the 16x16 motion a picture keeps ===================================================================== */

static void test_colmv_build(void)
{
	tpic *t = &T;
	hevc_slice_ent *s0, *s1;
	hevc_colmv col[5 * 3];
	static const int p84[2] = { 8, 4 }, lt01[2] = { 0, 1 }, p12[1] = { 12 }, p16[1] = { 16 };

	/* picture 72x40 (col 5 x 3, the last column and row partial), CTB 16 (5 x 3 CTBs). Slice 0 = CTBs 0..6 (B, L0 {8,
	   4 LT}, L1 {12}), slice 1 = CTBs 7..13 (P, L0 {16}); CTB 14 not decoded. POC 10. */
	tp_init(t, 72, 40, 4, 2);
	s0 = tp_slice(t, 0, 0, 7, HEVC_SLICE_B);
	tp_list(s0, 0, 2, p84, lt01);
	tp_list(s0, 1, 1, p12, NULL);
	s1 = tp_slice(t, 1, 7, 14, HEVC_SLICE_P);
	tp_list(s1, 0, 1, p16, NULL);
	tp_inter(t, 0, 0, 16, 16, BI(1, 1, 2, 0, 3, 4));
	tp_inter(t, 4, 0, 4, 4, L0(0, 9, 9));        /* not the block's top-left 4x4: ignored */
	tp_intra(t, 16, 0, 16, 16);
	tp_inter(t, 16, 0, 4, 4, L0(0, 9, 9));       /* a top-left 4x4 that is inter in an intra-marked block: no */
	t->f4[4] = HEVC_F4_DECODED | HEVC_F4_INTRA;
	/* (32,0): not decoded, though stale motion is in the map */
	tp_put(t, 32, 0, 16, 16, L0(0, 7, 7), 0);
	tp_inter(t, 48, 0, 16, 16, L1(0, 5, 6));
	tp_inter(t, 64, 0, 8, 16, L0(0, -32768, 32767));
	tp_inter(t, 0, 16, 16, 16, L0(1, -7, 8));    /* CTB 5, slice 0 */
	tp_inter(t, 16, 16, 16, 16, BI(0, 1, 1, 0, 2, 2));   /* CTB 6, slice 0 */
	tp_inter(t, 32, 16, 16, 16, L0(0, 11, 12));  /* CTB 7, slice 1 */
	tp_inter(t, 48, 16, 24, 24, L0(0, 13, 14));  /* CTBs 8, 9, 13, 14 */
	tp_inter(t, 0, 32, 48, 8, L0(0, 15, 16));    /* CTBs 10, 11, 12 */
	t->ctb_slice[14] = -1;
	t->ctb_slice_addr[14] = HEVC_NO_SLICE;
	hevc_mv_colmv_build(&t->maps, 4, 5, 10, col, 5, 3);
	{
		/* flags, mv L0, mv L1, poc_diff L0, L1 */
		static const struct { int fl, x0, y0, x1, y1, d0, d1; } e[15] = {
			{ HEVC_COL_L0 | HEVC_COL_L1 | HEVC_COL_LT0, 1, 2, 3, 4, 6, -2 },
			{ 0, 0, 0, 0, 0, 0, 0 },
			{ 0, 0, 0, 0, 0, 0, 0 },
			{ HEVC_COL_L1, 0, 0, 5, 6, 0, -2 },
			{ HEVC_COL_L0, -32768, 32767, 0, 0, 2, 0 },
			{ HEVC_COL_L0 | HEVC_COL_LT0, -7, 8, 0, 0, 6, 0 },
			{ HEVC_COL_L0 | HEVC_COL_L1, 1, 1, 2, 2, 2, -2 },
			{ HEVC_COL_L0, 11, 12, 0, 0, -6, 0 },
			{ HEVC_COL_L0, 13, 14, 0, 0, -6, 0 },
			{ HEVC_COL_L0, 13, 14, 0, 0, -6, 0 },
			{ HEVC_COL_L0, 15, 16, 0, 0, -6, 0 },
			{ HEVC_COL_L0, 15, 16, 0, 0, -6, 0 },
			{ HEVC_COL_L0, 15, 16, 0, 0, -6, 0 },
			{ HEVC_COL_L0, 13, 14, 0, 0, -6, 0 },
			{ 0, 0, 0, 0, 0, 0, 0 },
		};
		for (int i = 0; i < 15; i++) {
			const hevc_colmv *c = &col[i];
			const int ok = c->flags == e[i].fl && c->mv[0][0] == e[i].x0 && c->mv[0][1] == e[i].y0 &&
			               c->mv[1][0] == e[i].x1 && c->mv[1][1] == e[i].y1 && c->poc_diff[0] == e[i].d0 &&
			               c->poc_diff[1] == e[i].d1;

			check(ok, "colmv block %d: flags %d mv (%d,%d) (%d,%d) poc_diff %d %d; want flags %d (%d,%d) (%d,%d) %d %d", i,
			      c->flags, c->mv[0][0], c->mv[0][1], c->mv[1][0], c->mv[1][1], c->poc_diff[0], c->poc_diff[1], e[i].fl,
			      e[i].x0, e[i].y0, e[i].x1, e[i].y1, e[i].d0, e[i].d1);
		}
	}
}

/* ==== 4. random pictures against a literal model ================================================================ */

typedef struct {
	int pred;
	int mv[2][2];
	int ref[2];
} rmot;

static struct {
	int w, h, log2_ctb, log2_min_cb, pml, w4, wctb;
	int cur_poc, cur_slice, tmvp;
	int ctb_sl[MAXCTB];
	uint8_t dec[MAXH4 * MAXW4], intra[MAXH4 * MAXW4];
	rmot mot[MAXH4 * MAXW4];
	const hevc_slice_ent *sl;
	int col_on, col_poc, c_log2_ctb, c_wctb;
	const hevc_picmaps *cm;
	long pus, merge_checks, amvp_checks, tmvp_hits;
} R;

static int POC(int l, int r) { return R.sl[R.cur_slice].ref_poc[l][r]; }
static int LT(int l, int r) { return R.sl[R.cur_slice].ref_lt[l][r] != 0; }

/* 6.4.1 / 6.4.2 in decoding-order terms: inside the picture, in the current slice, already decoded (an earlier
   coding unit, or an earlier prediction unit of the current one), not intra */
static int r_avail(int xn, int yn)
{
	int i;

	if (xn < 0 || yn < 0 || xn >= R.w || yn >= R.h)
		return 0;
	if (R.ctb_sl[(yn >> R.log2_ctb) * R.wctb + (xn >> R.log2_ctb)] != R.cur_slice)
		return 0;
	i = (yn >> 2) * R.w4 + (xn >> 2);
	return R.dec[i] && !R.intra[i];
}

static rmot r_mot(int xn, int yn)
{
	return R.mot[(yn >> 2) * R.w4 + (xn >> 2)];
}

/* "the same motion vectors and the same reference indices" (the lists in use) */
static int r_same(const rmot *a, const rmot *b)
{
	if (a->pred != b->pred)
		return 0;
	for (int l = 0; l < 2; l++)
		if ((a->pred >> l & 1) && (a->ref[l] != b->ref[l] || a->mv[l][0] != b->mv[l][0] || a->mv[l][1] != b->mv[l][1]))
			return 0;
	return 1;
}

/* 8.5.3.2.9 with colPb the prediction block covering (xColPb, yColPb) of the collocated picture */
static int r_colmv(int xColPb, int yColPb, int X, int refIdxLX, int mvLXCol[2])
{
	const hevc_slice_ent *se = &R.sl[R.cur_slice];
	const hevc_picmaps *cm = R.cm;
	const int i = (yColPb >> 2) * cm->w4 + (xColPb >> 2);
	const int s = cm->ctb_slice[(yColPb >> R.c_log2_ctb) * R.c_wctb + (xColPb >> R.c_log2_ctb)];
	const hevc_mvf *m = &cm->mvf[i];
	int predFlagL0Col, predFlagL1Col, mvCol[2], refIdxCol, listCol;

	if (s < 0 || !(cm->f4[i] & HEVC_F4_DECODED) || (cm->f4[i] & HEVC_F4_INTRA))
		return 0;                            /* colPb coded in an intra prediction mode (or not coded) */
	predFlagL0Col = m->pred & 1;
	predFlagL1Col = m->pred >> 1 & 1;
	if (!predFlagL0Col && !predFlagL1Col)
		return 0;
	if (predFlagL0Col == 0)
		listCol = 1;
	else if (predFlagL1Col == 0)
		listCol = 0;
	else {
		int NoBackwardPredFlag = 1;

		for (int l = 0; l < (se->type == HEVC_SLICE_B ? 2 : 1); l++)
			for (int k = 0; k < se->num_ref[l]; k++)
				if (se->ref_poc[l][k] - R.cur_poc > 0)
					NoBackwardPredFlag = 0;
		/* collocated_from_l0_flag is inferred 1 when absent (P slices) */
		listCol = NoBackwardPredFlag ? X : (se->type == HEVC_SLICE_B ? se->collocated_from_l0 : 1);
	}
	mvCol[0] = m->mv[listCol][0];
	mvCol[1] = m->mv[listCol][1];
	refIdxCol = m->ref_idx[listCol];
	{
		const hevc_slice_ent *cs = &cm->slices[s];
		const int colLT = cs->ref_lt[listCol][refIdxCol] != 0, curLT = se->ref_lt[X][refIdxLX] != 0;
		int colPocDiff, currPocDiff;

		if (colLT != curLT)
			return 0;
		colPocDiff = R.col_poc - cs->ref_poc[listCol][refIdxCol];
		currPocDiff = R.cur_poc - se->ref_poc[X][refIdxLX];
		if (curLT || colPocDiff == currPocDiff) {
			mvLXCol[0] = mvCol[0];
			mvLXCol[1] = mvCol[1];
		} else {
			mvLXCol[0] = spec_scale(mvCol[0], colPocDiff, currPocDiff);
			mvLXCol[1] = spec_scale(mvCol[1], colPocDiff, currPocDiff);
		}
	}
	return 1;
}

/* 8.5.3.2.8 */
static int r_tmvp(int xPb, int yPb, int nPbW, int nPbH, int X, int refIdxLX, int mvLXCol[2])
{
	int availableFlagLXCol = 0;
	const int xColBr = xPb + nPbW, yColBr = yPb + nPbH;

	mvLXCol[0] = mvLXCol[1] = 0;
	if (!R.tmvp || !R.col_on)
		return 0;
	if ((yPb >> R.log2_ctb) == (yColBr >> R.log2_ctb) && yColBr < R.h && xColBr < R.w)
		availableFlagLXCol = r_colmv((xColBr >> 4) << 4, (yColBr >> 4) << 4, X, refIdxLX, mvLXCol);
	if (!availableFlagLXCol) {
		const int xColCtr = xPb + (nPbW >> 1), yColCtr = yPb + (nPbH >> 1);

		availableFlagLXCol = r_colmv((xColCtr >> 4) << 4, (yColCtr >> 4) << 4, X, refIdxLX, mvLXCol);
	}
	if (!availableFlagLXCol)
		mvLXCol[0] = mvLXCol[1] = 0;
	if (availableFlagLXCol)
		R.tmvp_hits++;
	return availableFlagLXCol;
}

static const int l0CandIdx[12] = { 0, 1, 0, 2, 1, 2, 0, 3, 1, 3, 2, 3 };
static const int l1CandIdx[12] = { 1, 0, 2, 0, 2, 1, 3, 0, 3, 1, 3, 2 };

/* 8.5.3.2.2 - 8.5.3.2.5, the whole list every time */
static rmot r_merge(int xCb, int yCb, int nCbS, int xPb, int yPb, int nPbW, int nPbH, int partIdx, int PartMode,
                    int merge_idx)
{
	const hevc_slice_ent *se = &R.sl[R.cur_slice];
	const int nOrigPbW = nPbW, nOrigPbH = nPbH, L = R.pml, MaxNumMergeCand = se->max_num_merge_cand;
	const rmot none = { 0, { { 0, 0 }, { 0, 0 } }, { -1, -1 } };
	rmot A1 = none, B1 = none, B0 = none, A0 = none, B2 = none, Col = none, mergeCandList[8], N;
	int availableA1, availableB1, availableB0, availableA0, availableB2;
	int availableFlagA1, availableFlagB1, availableFlagB0, availableFlagA0, availableFlagB2;
	int availableFlagL0Col, availableFlagL1Col = 0, availableFlagCol, mvL0Col[2], mvL1Col[2] = { 0, 0 };
	int numCurrMergeCand = 0, numOrigMergeCand;

	if (L > 2 && nCbS == 8) {
		xPb = xCb;
		yPb = yCb;
		nPbW = nCbS;
		nPbH = nCbS;
		partIdx = 0;
	}
	/* 8.5.3.2.3 */
	{
		const int xNbA1 = xPb - 1, yNbA1 = yPb + nPbH - 1;

		availableA1 = r_avail(xNbA1, yNbA1);
		if (availableA1 && (xPb >> L) == (xNbA1 >> L) && (yPb >> L) == (yNbA1 >> L))
			availableA1 = 0;
		if ((PartMode == HEVC_PART_Nx2N || PartMode == HEVC_PART_nLx2N || PartMode == HEVC_PART_nRx2N) && partIdx == 1)
			availableA1 = 0;
		availableFlagA1 = availableA1;
		if (availableA1)
			A1 = r_mot(xNbA1, yNbA1);
	}
	{
		const int xNbB1 = xPb + nPbW - 1, yNbB1 = yPb - 1;

		availableB1 = r_avail(xNbB1, yNbB1);
		if (availableB1 && (xPb >> L) == (xNbB1 >> L) && (yPb >> L) == (yNbB1 >> L))
			availableB1 = 0;
		if ((PartMode == HEVC_PART_2NxN || PartMode == HEVC_PART_2NxnU || PartMode == HEVC_PART_2NxnD) && partIdx == 1)
			availableB1 = 0;
		if (availableB1)
			B1 = r_mot(xNbB1, yNbB1);
		availableFlagB1 = availableB1 && !(availableA1 && r_same(&A1, &B1));
	}
	{
		const int xNbB0 = xPb + nPbW, yNbB0 = yPb - 1;

		availableB0 = r_avail(xNbB0, yNbB0);
		if (availableB0 && (xPb >> L) == (xNbB0 >> L) && (yPb >> L) == (yNbB0 >> L))
			availableB0 = 0;
		if (availableB0)
			B0 = r_mot(xNbB0, yNbB0);
		availableFlagB0 = availableB0 && !(availableB1 && r_same(&B1, &B0));
	}
	{
		const int xNbA0 = xPb - 1, yNbA0 = yPb + nPbH;

		availableA0 = r_avail(xNbA0, yNbA0);
		if (availableA0 && (xPb >> L) == (xNbA0 >> L) && (yPb >> L) == (yNbA0 >> L))
			availableA0 = 0;
		if (availableA0)
			A0 = r_mot(xNbA0, yNbA0);
		availableFlagA0 = availableA0 && !(availableA1 && r_same(&A1, &A0));
	}
	{
		const int xNbB2 = xPb - 1, yNbB2 = yPb - 1;

		availableB2 = r_avail(xNbB2, yNbB2);
		if (availableB2 && (xPb >> L) == (xNbB2 >> L) && (yPb >> L) == (yNbB2 >> L))
			availableB2 = 0;
		if (availableB2)
			B2 = r_mot(xNbB2, yNbB2);
		availableFlagB2 = availableB2 && !(availableA1 && r_same(&A1, &B2)) && !(availableB1 && r_same(&B1, &B2)) &&
		                  availableFlagA0 + availableFlagA1 + availableFlagB0 + availableFlagB1 != 4;
	}
	/* 8.5.3.2.2 steps 2 - 4 */
	availableFlagL0Col = r_tmvp(xPb, yPb, nPbW, nPbH, 0, 0, mvL0Col);
	availableFlagCol = availableFlagL0Col;
	if (se->type == HEVC_SLICE_B) {
		availableFlagL1Col = r_tmvp(xPb, yPb, nPbW, nPbH, 1, 0, mvL1Col);
		availableFlagCol = availableFlagL0Col || availableFlagL1Col;
	}
	Col.pred = availableFlagL0Col | availableFlagL1Col << 1;
	Col.ref[0] = availableFlagL0Col ? 0 : -1;
	Col.ref[1] = availableFlagL1Col ? 0 : -1;
	Col.mv[0][0] = availableFlagL0Col ? mvL0Col[0] : 0;
	Col.mv[0][1] = availableFlagL0Col ? mvL0Col[1] : 0;
	Col.mv[1][0] = availableFlagL1Col ? mvL1Col[0] : 0;
	Col.mv[1][1] = availableFlagL1Col ? mvL1Col[1] : 0;
	/* step 5 */
	if (availableFlagA1)
		mergeCandList[numCurrMergeCand++] = A1;
	if (availableFlagB1)
		mergeCandList[numCurrMergeCand++] = B1;
	if (availableFlagB0)
		mergeCandList[numCurrMergeCand++] = B0;
	if (availableFlagA0)
		mergeCandList[numCurrMergeCand++] = A0;
	if (availableFlagB2)
		mergeCandList[numCurrMergeCand++] = B2;
	if (availableFlagCol)
		mergeCandList[numCurrMergeCand++] = Col;
	numOrigMergeCand = numCurrMergeCand;
	/* 8.5.3.2.4 */
	if (se->type == HEVC_SLICE_B && numOrigMergeCand > 1 && numOrigMergeCand < MaxNumMergeCand) {
		int combIdx = 0, combStop = 0;

		while (!combStop) {
			const rmot l0Cand = mergeCandList[l0CandIdx[combIdx]], l1Cand = mergeCandList[l1CandIdx[combIdx]];

			if ((l0Cand.pred & 1) && (l1Cand.pred & 2) &&
			    (POC(0, l0Cand.ref[0]) - POC(1, l1Cand.ref[1]) != 0 || l0Cand.mv[0][0] != l1Cand.mv[1][0] ||
			     l0Cand.mv[0][1] != l1Cand.mv[1][1])) {
				rmot comb;

				comb.pred = 3;
				comb.ref[0] = l0Cand.ref[0];
				comb.ref[1] = l1Cand.ref[1];
				comb.mv[0][0] = l0Cand.mv[0][0];
				comb.mv[0][1] = l0Cand.mv[0][1];
				comb.mv[1][0] = l1Cand.mv[1][0];
				comb.mv[1][1] = l1Cand.mv[1][1];
				mergeCandList[numCurrMergeCand++] = comb;
			}
			combIdx++;
			if (combIdx == numOrigMergeCand * (numOrigMergeCand - 1) || numCurrMergeCand == MaxNumMergeCand)
				combStop = 1;
		}
	}
	/* 8.5.3.2.5 */
	{
		const int numRefIdx = se->type == HEVC_SLICE_P ? se->num_ref[0]
		                      : (se->num_ref[0] < se->num_ref[1] ? se->num_ref[0] : se->num_ref[1]);
		int zeroIdx = 0;

		while (numCurrMergeCand < MaxNumMergeCand) {
			rmot z = none;

			z.ref[0] = zeroIdx < numRefIdx ? zeroIdx : 0;
			if (se->type == HEVC_SLICE_P) {
				z.pred = 1;
			} else {
				z.pred = 3;
				z.ref[1] = zeroIdx < numRefIdx ? zeroIdx : 0;
			}
			mergeCandList[numCurrMergeCand++] = z;
			zeroIdx++;
		}
	}
	/* steps 9, 10 */
	N = mergeCandList[merge_idx];
	if (N.pred == 3 && nOrigPbW + nOrigPbH == 12) {
		N.ref[1] = -1;
		N.pred = 1;
		N.mv[1][0] = N.mv[1][1] = 0;
	}
	return N;
}

/* 8.5.3.2.7 for the target list X, refIdxLX: one pass over the neighbours k; `scaled` 0: the same picture (LX, then
   LY); 1: the same long-term status (LX, then LY), scaled when both are short-term (not when the distances are the
   same: HM / ffmpeg) */
static int r_pick(const rmot *m, int X, int refIdxLX, int scaled, int mv[2])
{
	const int Y = !X;

	if (!scaled) {
		if ((m->pred >> X & 1) && POC(X, m->ref[X]) == POC(X, refIdxLX)) {
			mv[0] = m->mv[X][0];
			mv[1] = m->mv[X][1];
			return 1;
		}
		if ((m->pred >> Y & 1) && POC(Y, m->ref[Y]) == POC(X, refIdxLX)) {
			mv[0] = m->mv[Y][0];
			mv[1] = m->mv[Y][1];
			return 1;
		}
		return 0;
	}
	{
		int refIdxN, refPicListN;

		if ((m->pred >> X & 1) && LT(X, refIdxLX) == LT(X, m->ref[X])) {
			mv[0] = m->mv[X][0];
			mv[1] = m->mv[X][1];
			refIdxN = m->ref[X];
			refPicListN = X;
		} else if ((m->pred >> Y & 1) && LT(X, refIdxLX) == LT(Y, m->ref[Y])) {
			mv[0] = m->mv[Y][0];
			mv[1] = m->mv[Y][1];
			refIdxN = m->ref[Y];
			refPicListN = Y;
		} else {
			return 0;
		}
		if (!LT(refPicListN, refIdxN) && !LT(X, refIdxLX)) {
			const int td = R.cur_poc - POC(refPicListN, refIdxN), tb = R.cur_poc - POC(X, refIdxLX);

			if (td != tb) {
				mv[0] = spec_scale(mv[0], td, tb);
				mv[1] = spec_scale(mv[1], td, tb);
			}
		}
		return 1;
	}
}

/* 8.5.3.2.6 / 8.5.3.2.7 */
static void r_amvp(int xPb, int yPb, int nPbW, int nPbH, int X, int refIdxLX, int mvp_flag, int mvpLX[2])
{
	const int xNbA[2] = { xPb - 1, xPb - 1 }, yNbA[2] = { yPb + nPbH, yPb + nPbH - 1 };
	const int xNbB[3] = { xPb + nPbW, xPb + nPbW - 1, xPb - 1 }, yNbB[3] = { yPb - 1, yPb - 1, yPb - 1 };
	int availableA[2], availableB[3], isScaledFlagLX = 0;
	int availableFlagLXA = 0, availableFlagLXB = 0, availableFlagLXCol, mvLXA[2] = { 0, 0 }, mvLXB[2] = { 0, 0 };
	int mvLXCol[2] = { 0, 0 }, mvpListLX[3][2], i = 0;

	for (int k = 0; k < 2; k++)
		availableA[k] = r_avail(xNbA[k], yNbA[k]);
	if (availableA[0] || availableA[1])
		isScaledFlagLX = 1;
	for (int k = 0; k < 2; k++)
		if (availableA[k] && !availableFlagLXA) {
			const rmot m = r_mot(xNbA[k], yNbA[k]);

			availableFlagLXA = r_pick(&m, X, refIdxLX, 0, mvLXA);
		}
	for (int k = 0; k < 2 && !availableFlagLXA; k++)
		if (availableA[k]) {
			const rmot m = r_mot(xNbA[k], yNbA[k]);

			availableFlagLXA = r_pick(&m, X, refIdxLX, 1, mvLXA);
		}
	for (int k = 0; k < 3; k++) {
		availableB[k] = r_avail(xNbB[k], yNbB[k]);
		if (availableB[k] && !availableFlagLXB) {
			const rmot m = r_mot(xNbB[k], yNbB[k]);

			availableFlagLXB = r_pick(&m, X, refIdxLX, 0, mvLXB);
		}
	}
	if (!isScaledFlagLX && availableFlagLXB) {
		availableFlagLXA = 1;
		mvLXA[0] = mvLXB[0];
		mvLXA[1] = mvLXB[1];
	}
	if (!isScaledFlagLX) {
		availableFlagLXB = 0;
		for (int k = 0; k < 3 && !availableFlagLXB; k++)
			if (availableB[k]) {
				const rmot m = r_mot(xNbB[k], yNbB[k]);

				availableFlagLXB = r_pick(&m, X, refIdxLX, 1, mvLXB);
			}
	}
	/* 8.5.3.2.6 */
	if (availableFlagLXA && availableFlagLXB && (mvLXA[0] != mvLXB[0] || mvLXA[1] != mvLXB[1]))
		availableFlagLXCol = 0;
	else
		availableFlagLXCol = r_tmvp(xPb, yPb, nPbW, nPbH, X, refIdxLX, mvLXCol);
	if (availableFlagLXA) {
		mvpListLX[i][0] = mvLXA[0];
		mvpListLX[i++][1] = mvLXA[1];
		if (availableFlagLXB && (mvLXA[0] != mvLXB[0] || mvLXA[1] != mvLXB[1])) {
			mvpListLX[i][0] = mvLXB[0];
			mvpListLX[i++][1] = mvLXB[1];
		}
	} else if (availableFlagLXB) {
		mvpListLX[i][0] = mvLXB[0];
		mvpListLX[i++][1] = mvLXB[1];
	}
	if (i < 2 && availableFlagLXCol) {
		mvpListLX[i][0] = mvLXCol[0];
		mvpListLX[i++][1] = mvLXCol[1];
	}
	while (i < 2) {
		mvpListLX[i][0] = 0;
		mvpListLX[i++][1] = 0;
	}
	mvpLX[0] = mvpListLX[mvp_flag][0];
	mvpLX[1] = mvpListLX[mvp_flag][1];
}

/* ---- random picture generation -------------------------------------------------------------------------------- */

typedef struct {
	int poc, lt, slot;
} rpic;

static rpic dpb[8];
static int ndpb;

static void rnd_refs(hevc_slice_ent *se, int type)
{
	const int nl = type == HEVC_SLICE_B ? 2 : 1;

	for (int l = 0; l < 2; l++) {
		se->num_ref[l] = 0;
		for (int i = 0; i < HEVC_MAX_REFS; i++) {
			se->ref_poc[l][i] = R.cur_poc + 1000;   /* garbage that must not be read */
			se->ref_lt[l][i] = 0;
			se->ref_slot[l][i] = -1;
		}
	}
	for (int l = 0; l < nl; l++) {
		se->num_ref[l] = (uint8_t)(1 + rnd(rnd(4) ? 3 : 5));
		for (int i = 0; i < se->num_ref[l]; i++) {
			const rpic *p = &dpb[rnd(ndpb)];

			se->ref_poc[l][i] = p->poc;
			se->ref_lt[l][i] = (uint8_t)p->lt;
			se->ref_slot[l][i] = (int8_t)p->slot;
		}
	}
}

/* the collocated picture: random CUs with random motion, 1..3 slices with their own reference lists */
static void gen_col(int w, int h, int log2_ctb)
{
	tpic *t = &TC;
	const int nctb = ((w + (1 << log2_ctb) - 1) >> log2_ctb) * ((h + (1 << log2_ctb) - 1) >> log2_ctb);
	const int ns = 1 + rnd(3);
	int first = 0;

	tp_init(t, w, h, log2_ctb, 2);
	for (int s = 0; s < ns && first < nctb; s++) {
		const int end = s == ns - 1 ? nctb : first + 1 + rnd(nctb - first);
		const int type = rnd(5) ? (rnd(2) ? HEVC_SLICE_B : HEVC_SLICE_P) : HEVC_SLICE_I;
		hevc_slice_ent *se = tp_slice(t, s, first, end, type);

		for (int l = 0; l < 2; l++) {
			se->num_ref[l] = (uint8_t)(type == HEVC_SLICE_I || (l == 1 && type == HEVC_SLICE_P) ? 0 : 1 + rnd(4));
			for (int i = 0; i < se->num_ref[l]; i++) {
				int d;

				do
					d = rnd(3) ? rnd_range(-20, 20) : rnd_range(-250, 250);
				while (d == 0);
				se->ref_poc[l][i] = R.col_poc - d;
				se->ref_lt[l][i] = (uint8_t)(rnd(6) == 0);
			}
		}
		first = end;
	}
	/* blocks of 8x8 .. 32x32 with one motion each */
	for (int y = 0; y < h; y += 8)
		for (int x = 0; x < w; x += 8) {
			const int si = t->ctb_slice[(y >> log2_ctb) * t->sps.pic_w_ctb + (x >> log2_ctb)];
			const hevc_slice_ent *se = &t->slices[si];
			hevc_mvf m;
			int pred;

			if (rnd(30) == 0)
				continue;                    /* not decoded (a lost slice segment, say) */
			if (se->type == HEVC_SLICE_I || rnd(5) == 0) {
				tp_intra(t, x, y, 8, 8);
				continue;
			}
			pred = se->type == HEVC_SLICE_P ? 1 : 1 + rnd(3);
			m = MV(pred, rnd(se->num_ref[0] ? se->num_ref[0] : 1), rnd_mv(), rnd_mv(),
			       rnd(se->num_ref[1] ? se->num_ref[1] : 1), rnd_mv(), rnd_mv());
			tp_inter(t, x, y, 8, 8, m);
		}
	/* some CTBs of a picture that was not fully decoded */
	if (rnd(10) == 0) {
		const int a = rnd(nctb);

		t->ctb_slice[a] = -1;
		t->ctb_slice_addr[a] = HEVC_NO_SLICE;
	}
}

static int wrap16(int v)                     /* 8.5.3.2.1: (v + 2^16) % 2^16, then back into -2^15 .. 2^15 - 1 */
{
	const int u = (v + 65536 * 2) % 65536;

	return u >= 32768 ? u - 65536 : u;
}

static void store_pu(int x, int y, int w, int h, const rmot *r)
{
	const hevc_slice_ent *se = T.c.se;
	hevc_mvf m;

	memset(&m, 0, sizeof(m));
	m.pred = (uint8_t)r->pred;
	for (int l = 0; l < 2; l++) {
		if (r->pred >> l & 1) {
			m.mv[l][0] = (int16_t)r->mv[l][0];
			m.mv[l][1] = (int16_t)r->mv[l][1];
			m.ref_idx[l] = (int8_t)r->ref[l];
			m.ref_slot[l] = se->ref_slot[l][r->ref[l]];
		} else {
			/* an unused list: refIdx -1, the vector left over (must not matter) */
			m.mv[l][0] = (int16_t)rnd_range(-100, 100);
			m.mv[l][1] = (int16_t)rnd_range(-100, 100);
			m.ref_idx[l] = -1;
			m.ref_slot[l] = -1;
		}
	}
	for (int yy = y >> 2; yy < (y + h) >> 2; yy++)
		for (int xx = x >> 2; xx < (x + w) >> 2; xx++) {
			T.mvf[yy * T.maps.w4 + xx] = m;
			R.mot[yy * R.w4 + xx] = *r;
			R.dec[yy * R.w4 + xx] = 1;
		}
}

static void do_pu(int xcb, int ycb, int ncb, int x, int y, int w, int h, int part_idx, int part_mode)
{
	const hevc_slice_ent *se = T.c.se;
	rmot res;

	R.pus++;
	memset(&res, 0, sizeof(res));
	res.ref[0] = res.ref[1] = -1;
	if (rnd(2)) {                            /* merge: every entry of the list */
		const int max = se->max_num_merge_cand;

		for (int mi = 0; mi < max; mi++) {
			const rmot e = r_merge(xcb, ycb, ncb, x, y, w, h, part_idx, part_mode, mi);
			const ex ee = { e.pred, e.ref[0], e.mv[0][0], e.mv[0][1], e.ref[1], e.mv[1][0], e.mv[1][1] };
			hevc_mvf o;

			memset(&o, 0x5A, sizeof(o));
			hevc_mv_merge(&T.c, xcb, ycb, ncb, x, y, w, h, part_idx, mi, &o);
			R.merge_checks++;
			check(mvf_is(&o, se, &ee),
			      "random merge PU (%d,%d) %dx%d CU (%d,%d) %d part %d/%d idx %d: pred %d L0 r%d (%d,%d) L1 r%d (%d,%d); "
			      "model pred %d L0 r%d (%d,%d) L1 r%d (%d,%d)", x, y, w, h, xcb, ycb, ncb, part_mode, part_idx, mi,
			      o.pred, o.ref_idx[0], o.mv[0][0], o.mv[0][1], o.ref_idx[1], o.mv[1][0], o.mv[1][1], e.pred, e.ref[0],
			      e.mv[0][0], e.mv[0][1], e.ref[1], e.mv[1][0], e.mv[1][1]);
		}
		res = r_merge(xcb, ycb, ncb, x, y, w, h, part_idx, part_mode, rnd(max));
	} else {                                 /* AMVP: both candidates of every list used */
		int dir = se->type == HEVC_SLICE_P ? 1 : 1 + rnd(w + h == 12 ? 2 : 3);

		res.pred = dir;
		for (int l = 0; l < 2; l++) {
			int ref, e[2][2];

			if (!(dir >> l & 1))
				continue;
			ref = rnd(se->num_ref[l]);
			for (int f = 0; f < 2; f++) {
				int16_t mvp[2] = { 0x5A5A, 0x5A5A };

				r_amvp(x, y, w, h, l, ref, f, e[f]);
				hevc_mv_amvp(&T.c, xcb, ycb, ncb, x, y, w, h, part_idx, l, ref, f, mvp);
				R.amvp_checks++;
				check(mvp[0] == e[f][0] && mvp[1] == e[f][1],
				      "random AMVP PU (%d,%d) %dx%d CU (%d,%d) %d part %d/%d L%d ref %d flag %d: (%d,%d), model (%d,%d)", x,
				      y, w, h, xcb, ycb, ncb, part_mode, part_idx, l, ref, f, mvp[0], mvp[1], e[f][0], e[f][1]);
			}
			{
				const int f = rnd(2), big = rnd(8) == 0;

				res.ref[l] = ref;
				res.mv[l][0] = wrap16(e[f][0] + (big ? rnd_range(-32768, 32767) : rnd_range(-40, 40)));
				res.mv[l][1] = wrap16(e[f][1] + (big ? rnd_range(-32768, 32767) : rnd_range(-40, 40)));
			}
		}
	}
	store_pu(x, y, w, h, &res);
}

static void do_cu(int x, int y, int s)
{
	static const int parts[8] = { HEVC_PART_2Nx2N, HEVC_PART_2NxN, HEVC_PART_Nx2N, HEVC_PART_NxN, HEVC_PART_2NxnU,
	                              HEVC_PART_2NxnD, HEVC_PART_nLx2N, HEVC_PART_nRx2N };
	const int h2 = s / 2, q = s / 4;
	int pm;

	if (rnd(100) < 12) {                     /* intra */
		for (int yy = y >> 2; yy < (y + s) >> 2; yy++)
			for (int xx = x >> 2; xx < (x + s) >> 2; xx++) {
				memset(&T.mvf[yy * T.maps.w4 + xx], 0, sizeof(hevc_mvf));
				T.mvf[yy * T.maps.w4 + xx].ref_idx[0] = T.mvf[yy * T.maps.w4 + xx].ref_idx[1] = -1;
				T.f4[yy * T.maps.w4 + xx] = HEVC_F4_DECODED | HEVC_F4_INTRA;
				R.dec[yy * R.w4 + xx] = 1;
				R.intra[yy * R.w4 + xx] = 1;
			}
		return;
	}
	for (;;) {
		pm = rnd(3) ? parts[rnd(3)] : parts[rnd(8)];
		if (pm == HEVC_PART_NxN && !(s == (1 << R.log2_min_cb) && s > 8))
			continue;                        /* inter NxN: minimum CU size above 8 only */
		if (pm >= HEVC_PART_2NxnU && s == (1 << R.log2_min_cb))
			continue;                        /* AMP: log2CbSize > MinCbLog2SizeY */
		break;
	}
	switch (pm) {
	case HEVC_PART_2Nx2N:
		do_pu(x, y, s, x, y, s, s, 0, pm);
		break;
	case HEVC_PART_2NxN:
		do_pu(x, y, s, x, y, s, h2, 0, pm);
		do_pu(x, y, s, x, y + h2, s, h2, 1, pm);
		break;
	case HEVC_PART_Nx2N:
		do_pu(x, y, s, x, y, h2, s, 0, pm);
		do_pu(x, y, s, x + h2, y, h2, s, 1, pm);
		break;
	case HEVC_PART_NxN:
		do_pu(x, y, s, x, y, h2, h2, 0, pm);
		do_pu(x, y, s, x + h2, y, h2, h2, 1, pm);
		do_pu(x, y, s, x, y + h2, h2, h2, 2, pm);
		do_pu(x, y, s, x + h2, y + h2, h2, h2, 3, pm);
		break;
	case HEVC_PART_2NxnU:
		do_pu(x, y, s, x, y, s, q, 0, pm);
		do_pu(x, y, s, x, y + q, s, s - q, 1, pm);
		break;
	case HEVC_PART_2NxnD:
		do_pu(x, y, s, x, y, s, s - q, 0, pm);
		do_pu(x, y, s, x, y + s - q, s, q, 1, pm);
		break;
	case HEVC_PART_nLx2N:
		do_pu(x, y, s, x, y, q, s, 0, pm);
		do_pu(x, y, s, x + q, y, s - q, s, 1, pm);
		break;
	default:                                 /* nRx2N */
		do_pu(x, y, s, x, y, s - q, s, 0, pm);
		do_pu(x, y, s, x + s - q, y, q, s, 1, pm);
		break;
	}
	/* the coding unit is marked decoded only now (the parser may do it after its prediction units) */
	for (int yy = y >> 2; yy < (y + s) >> 2; yy++)
		for (int xx = x >> 2; xx < (x + s) >> 2; xx++)
			T.f4[yy * T.maps.w4 + xx] = HEVC_F4_DECODED;
}

static void gen_tree(int x, int y, int log2s)
{
	const int s = 1 << log2s;

	if (x >= R.w || y >= R.h)
		return;
	if (log2s > R.log2_min_cb && (x + s > R.w || y + s > R.h || rnd(100) < (log2s >= 5 ? 70 : 45))) {
		const int h = s / 2;

		gen_tree(x, y, log2s - 1);
		gen_tree(x + h, y, log2s - 1);
		gen_tree(x, y + h, log2s - 1);
		gen_tree(x + h, y + h, log2s - 1);
		return;
	}
	do_cu(x, y, s);
}

static void test_random(int pictures)
{
	for (int pic = 0; pic < pictures; pic++) {
		const int log2_ctb = 4 + rnd(3);
		const int log2_min_cb = rnd(4) == 0 && log2_ctb > 4 ? 4 : 3;
		const int unit = 1 << log2_min_cb;
		const int w = unit * rnd_range((16 + unit - 1) / unit, 160 / unit);
		const int h = unit * rnd_range((16 + unit - 1) / unit, 128 / unit);
		const int pml = rnd_range(2, log2_ctb);
		const int nctb = ((w + (1 << log2_ctb) - 1) >> log2_ctb) * ((h + (1 << log2_ctb) - 1) >> log2_ctb);
		const int ns = 1 + rnd(3);
		int first = 0, slice_end[4], nsl = 0;

		memset(R.dec, 0, sizeof(R.dec));
		memset(R.intra, 0, sizeof(R.intra));
		memset(R.mot, 0, sizeof(R.mot));
		R.w = w;
		R.h = h;
		R.log2_ctb = log2_ctb;
		R.log2_min_cb = log2_min_cb;
		R.pml = pml;
		R.w4 = w / 4;
		R.wctb = (w + (1 << log2_ctb) - 1) >> log2_ctb;
		R.cur_poc = 300 + rnd(100);
		R.tmvp = rnd(4) != 0;
		R.col_on = R.tmvp && rnd(8) != 0;
		/* the DPB: pictures with distinct POCs on both sides, some long-term */
		ndpb = 2 + rnd(6);
		for (int i = 0; i < ndpb; i++) {
			int d, dup;

			do {
				d = rnd(3) ? rnd_range(-24, 24) : rnd_range(-230, 230);
				dup = d == 0;
				for (int k = 0; k < i; k++)
					dup |= dpb[k].poc == R.cur_poc - d;
			} while (dup);
			dpb[i].poc = R.cur_poc - d;
			dpb[i].lt = rnd(6) == 0;
			dpb[i].slot = i;
		}
		R.col_poc = dpb[rnd(ndpb)].poc;
		tp_init(&T, w, h, log2_ctb, pml);
		T.sps.log2_min_cb = log2_min_cb;
		R.sl = T.slices;
		if (R.col_on) {
			gen_col(w, h, log2_ctb);
			R.cm = &TC.maps;
			R.c_log2_ctb = log2_ctb;
			R.c_wctb = TC.sps.pic_w_ctb;
			hevc_mv_colmv_build(&TC.maps, log2_ctb, TC.sps.pic_w_ctb, R.col_poc, T.colbuf, T.col.col_w,
			                    (h + 15) / 16);
			T.col.poc = R.col_poc;
			T.c.col_pic = &T.col;
			T.c.col_poc = R.col_poc;
		} else {
			T.c.col_pic = NULL;
		}
		T.c.cur_poc = R.cur_poc;
		/* slices */
		for (int s = 0; s < ns && first < nctb; s++) {
			const int end = s == ns - 1 ? nctb : first + 1 + rnd(nctb - first);
			hevc_slice_ent *se = &T.slices[s];

			memset(se, 0, sizeof(*se));
			se->type = (uint8_t)(rnd(5) < 3 ? HEVC_SLICE_B : HEVC_SLICE_P);
			rnd_refs(se, se->type);
			se->max_num_merge_cand = (uint8_t)(1 + rnd(5));
			se->temporal_mvp = (uint8_t)R.tmvp;
			se->collocated_from_l0 = (uint8_t)rnd(2);
			se->slice_addr_rs = (uint32_t)first;
			slice_end[nsl++] = end;
			first = end;
		}
		for (int a = 0; a < nctb; a++)
			R.ctb_sl[a] = -1;
		/* half of the pictures start with stale motion everywhere (f4 still 0): availability must come from 6.4.1 /
		   6.4.2 and the decoded marks, never from an empty motion map */
		if (rnd(2))
			for (int i = 0; i < T.maps.w4 * T.maps.h4; i++)
				T.mvf[i] = MV(1 + rnd(3), 0, rnd_mv(), rnd_mv(), 0, rnd_mv(), rnd_mv());
		/* decode the CTBs in raster order */
		for (int a = 0, s = 0; a < nctb; a++) {
			while (a >= slice_end[s])
				s++;
			T.ctb_slice_addr[a] = T.slices[s].slice_addr_rs;
			T.ctb_slice[a] = (int16_t)s;
			R.ctb_sl[a] = s;
			R.cur_slice = s;
			T.c.se = &T.slices[s];
			gen_tree((a % R.wctb) << log2_ctb, (a / R.wctb) << log2_ctb, log2_ctb);
		}
	}
}

int main(void)
{
	test_scaling();
	test_merge_spatial();
	test_merge_b();
	test_temporal();
	test_amvp();
	test_colmv_build();
	{
		const long before = n_fail;

		test_random(6000);
		printf("random: %ld prediction units, %ld merge entries, %ld AMVP candidates, %ld temporal hits in the model, "
		       "%ld failures\n", R.pus, R.merge_checks, R.amvp_checks, R.tmvp_hits, n_fail - before);
	}
	if (T.avail_ok)
		hevc_avail_free(&T.avail);
	if (TC.avail_ok)
		hevc_avail_free(&TC.avail);
	if (n_fail) {
		printf("MV TESTS FAILED: %ld of %ld checks\n", n_fail, n_check);
		return 1;
	}
	printf("%ld checks\nMV TESTS PASS\n", n_check);
	return 0;
}
