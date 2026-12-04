/* TEE HEVC - the window backend of hevc/common/hevc_nb.h against its picture backend (tnb_backend.c built both ways;
 * hevc/tools/check_spu_entropy.mjs nbtest builds and runs it).
 *
 * Random pictures (up to 4096 x 2304; CTB 16, 32, 64; minimum CB 8 / 16, minimum TB 4 / 8), random slice layouts with
 * slices that start anywhere in a CTB row - which no encoder at hand makes (x265 cuts slices at CTB rows) - random
 * coding quadtrees, coding units and prediction units written as the parser writes them, and every neighbour query of
 * the parser, the motion derivation and the BS derivation where those make it (left / above of a coding unit, A0 A1
 * B0 B1 B2 of every prediction unit, QpY inside the CTB, SAO merge candidates, the p side of the CTB's left and top
 * edge where the slice rules let in-loop filtering cross), each answered by both backends and compared. Between
 * slice segments the window backend loses its window and gets the boundary state back from "main memory".
 * Prints "NB TESTS PASS" when every answer agreed. */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "hevc.h"
#include "hevc_rec.h"
#include "tnb_backend.h"

static uint64_t rng_state = 0x9E3779B97F4A7C15ull;
static long checks, fails;

static uint32_t rnd(void)
{
	rng_state ^= rng_state << 13;
	rng_state ^= rng_state >> 7;
	rng_state ^= rng_state << 17;
	return (uint32_t)(rng_state >> 16);
}

static int rndn(int n)
{
	return n > 0 ? (int)(rnd() % (uint32_t)n) : 0;
}

static void fail(const char *fmt, ...)
{
	va_list ap;

	fails++;
	if (fails > 20)
		return;
	va_start(ap, fmt);
	printf("FAIL ");
	vprintf(fmt, ap);
	printf("\n");
	va_end(ap);
}

#define CMP(what, a, b, fmt, ...) do { const long a_ = (long)(a), b_ = (long)(b); checks++; \
	if (a_ != b_) fail("%s: window %ld, picture %ld (" fmt ")", what, a_, b_, __VA_ARGS__); } while (0)

static int pic_w, pic_h, log2_ctb, log2_min_cb, w_ctb, h_ctb, cur_ctb, x_ctb, y_ctb;
static uint32_t slice_addr;

static void cmp_mvf(int x, int y, const char *what)
{
	hevc_mvf a, b;

	tnb_win_mvf(x, y, &a);
	tnb_pic_mvf(x, y, &b);
	checks++;
	if (memcmp(&a, &b, sizeof(a)))
		fail("%s motion at %d,%d (CTB %d)", what, x, y, cur_ctb);
	CMP("f4", tnb_win_f4(x, y), tnb_pic_f4(x, y), "%s at %d,%d CTB %d", what, x, y, cur_ctb);
}

static void random_mvf(hevc_mvf *m, int intra)
{
	memset(m, 0, sizeof(*m));
	if (intra) {
		m->ref_idx[0] = m->ref_idx[1] = -1;
		m->ref_slot[0] = m->ref_slot[1] = -1;
		return;
	}
	m->pred = (uint8_t)(1 + rndn(3));
	for (int l = 0; l < 2; l++) {
		if (m->pred >> l & 1) {
			m->mv[l][0] = (int16_t)(rndn(2000) - 1000);
			m->mv[l][1] = (int16_t)(rndn(2000) - 1000);
			m->ref_idx[l] = (int8_t)rndn(4);
			m->ref_slot[l] = (int8_t)rndn(16);
		} else {
			m->ref_idx[l] = m->ref_slot[l] = -1;
		}
	}
}

/* the queries of a prediction unit (merge / AMVP neighbours), then its motion written */
static void pu(int xcb, int ycb, int ncb, int xp, int yp, int w, int h, int part, int intra)
{
	const int nx[5] = { xp - 1, xp - 1, xp + w, xp + w - 1, xp - 1 };
	const int ny[5] = { yp + h, yp + h - 1, yp - 1, yp - 1, yp - 1 };
	hevc_mvf m;

	for (int k = 0; k < 5; k++) {
		const int a = tnb_win_avail_pb(xcb, ycb, ncb, xp, yp, w, h, part, nx[k], ny[k]);
		const int b = tnb_pic_avail_pb(xcb, ycb, ncb, xp, yp, w, h, part, nx[k], ny[k]);

		CMP("avail_pb", a, b, "PU %d,%d %dx%d part %d, neighbour %d,%d, CTB %d", xp, yp, w, h, part, nx[k], ny[k], cur_ctb);
		CMP("avail_zs", tnb_win_avail_zs(xp, yp, nx[k], ny[k]), tnb_pic_avail_zs(xp, yp, nx[k], ny[k]),
		    "PU %d,%d, neighbour %d,%d, CTB %d", xp, yp, nx[k], ny[k], cur_ctb);
		if (a && b) {
			const int same_cb = xcb <= nx[k] && ycb <= ny[k] && xcb + ncb > nx[k] && ycb + ncb > ny[k];

			/* (inside the coding unit only the prediction units before this one: written) */
			if (!same_cb || part > 0)
				cmp_mvf(nx[k], ny[k], "PU neighbour");
		}
	}
	random_mvf(&m, intra);
	tnb_win_set_mvf(xp, yp, w, h, &m);
	tnb_pic_set_mvf(xp, yp, w, h, &m);
	tnb_win_f4_or(xp, yp, w, h, HEVC_F4_DECODED | (intra ? HEVC_F4_INTRA : 0), HEVC_F4_PU_L, HEVC_F4_PU_T);
	tnb_pic_f4_or(xp, yp, w, h, HEVC_F4_DECODED | (intra ? HEVC_F4_INTRA : 0), HEVC_F4_PU_L, HEVC_F4_PU_T);
}

static void coding_unit(int x0, int y0, int log2, int depth)
{
	const int n = 1 << log2, intra = rndn(3) == 0, mask = (1 << log2_ctb) - 1;
	unsigned ipm;
	int part;

	/* split_cu_flag / cu_skip_flag contexts, the intra mode candidates A / B */
	{
		const int al = tnb_win_avail_lt(x0 - 1, y0), aa = tnb_win_avail_lt(x0, y0 - 1);

		CMP("avail left", al, tnb_pic_avail_lt(x0 - 1, y0), "CU %d,%d CTB %d", x0, y0, cur_ctb);
		CMP("avail above", aa, tnb_pic_avail_lt(x0, y0 - 1), "CU %d,%d CTB %d", x0, y0, cur_ctb);
		if (al) {
			CMP("CtDepth left", tnb_win_ct_depth(x0 - 1, y0), tnb_pic_ct_depth(x0 - 1, y0), "CU %d,%d", x0, y0);
			CMP("skip left", tnb_win_skip(x0 - 1, y0), tnb_pic_skip(x0 - 1, y0), "CU %d,%d", x0, y0);
			CMP("IntraPredModeY left", tnb_win_ipm(x0 - 1, y0), tnb_pic_ipm(x0 - 1, y0), "CU %d,%d", x0, y0);
		}
		if (aa) {
			CMP("CtDepth above", tnb_win_ct_depth(x0, y0 - 1), tnb_pic_ct_depth(x0, y0 - 1), "CU %d,%d", x0, y0);
			CMP("skip above", tnb_win_skip(x0, y0 - 1), tnb_pic_skip(x0, y0 - 1), "CU %d,%d", x0, y0);
			if (y0 & mask)
				CMP("IntraPredModeY above", tnb_win_ipm(x0, y0 - 1), tnb_pic_ipm(x0, y0 - 1), "CU %d,%d", x0, y0);
		}
		if (x0 & mask)
			CMP("QpY left", tnb_win_qp(x0 - 1, y0), tnb_pic_qp(x0 - 1, y0), "CU %d,%d", x0, y0);
		if (y0 & mask)
			CMP("QpY above", tnb_win_qp(x0, y0 - 1), tnb_pic_qp(x0, y0 - 1), "CU %d,%d", x0, y0);
	}
	{
		const unsigned skip = !intra && (rnd() & 1);

		tnb_win_set_cu(x0, y0, log2, (unsigned)depth, skip);
		tnb_pic_set_cu(x0, y0, log2, (unsigned)depth, skip);
	}
	/* (inter 8x8: no NxN, no AMP - quarters of 2 samples do not exist) */
	part = intra ? (n == 8 && rndn(2) ? HEVC_PART_NxN : HEVC_PART_2Nx2N) : n == 8 ? rndn(3) : rndn(8);
	if (intra) {
		pu(x0, y0, n, x0, y0, n, n, 0, 1);
	} else {
		const int h2 = n >> 1, q = n >> 2;

		switch (part) {
		case HEVC_PART_2Nx2N: pu(x0, y0, n, x0, y0, n, n, 0, 0); break;
		case HEVC_PART_2NxN: pu(x0, y0, n, x0, y0, n, h2, 0, 0); pu(x0, y0, n, x0, y0 + h2, n, h2, 1, 0); break;
		case HEVC_PART_Nx2N: pu(x0, y0, n, x0, y0, h2, n, 0, 0); pu(x0, y0, n, x0 + h2, y0, h2, n, 1, 0); break;
		case HEVC_PART_2NxnU: pu(x0, y0, n, x0, y0, n, q, 0, 0); pu(x0, y0, n, x0, y0 + q, n, n - q, 1, 0); break;
		case HEVC_PART_2NxnD: pu(x0, y0, n, x0, y0, n, n - q, 0, 0); pu(x0, y0, n, x0, y0 + n - q, n, q, 1, 0); break;
		case HEVC_PART_nLx2N: pu(x0, y0, n, x0, y0, q, n, 0, 0); pu(x0, y0, n, x0 + q, y0, n - q, n, 1, 0); break;
		case HEVC_PART_nRx2N: pu(x0, y0, n, x0, y0, n - q, n, 0, 0); pu(x0, y0, n, x0 + n - q, y0, q, n, 1, 0); break;
		default:
			pu(x0, y0, n, x0, y0, h2, h2, 0, 0);
			pu(x0, y0, n, x0 + h2, y0, h2, h2, 1, 0);
			pu(x0, y0, n, x0, y0 + h2, h2, h2, 2, 0);
			pu(x0, y0, n, x0 + h2, y0 + h2, h2, h2, 3, 0);
			break;
		}
	}
	ipm = intra ? (unsigned)rndn(35) : 1;
	tnb_win_set_ipm(x0, y0, n, n, ipm);
	tnb_pic_set_ipm(x0, y0, n, n, ipm);
	{
		/* transform blocks of a random size, coefficients somewhere */
		const int t = 1 << (2 + rndn(log2 - 1 > 4 ? 4 : log2 - 1));

		for (int y = y0; y < y0 + n; y += t)
			for (int x = x0; x < x0 + n; x += t) {
				const unsigned cbf = rnd() & 1 ? HEVC_F4_CBF : 0;

				tnb_win_f4_or(x, y, t, t, cbf, HEVC_F4_TU_L, HEVC_F4_TU_T);
				tnb_pic_f4_or(x, y, t, t, cbf, HEVC_F4_TU_L, HEVC_F4_TU_T);
			}
	}
	{
		const unsigned qp = (unsigned)rndn(52);

		tnb_win_set_qp(x0, y0, n, n, qp);
		tnb_pic_set_qp(x0, y0, n, n, qp);
	}
}

static void quadtree(int x0, int y0, int log2, int depth)
{
	const int inside = x0 + (1 << log2) <= pic_w && y0 + (1 << log2) <= pic_h;
	const int split = log2 > log2_min_cb && (!inside || rndn(3) > 0);

	if (split) {
		const int h = 1 << (log2 - 1);

		quadtree(x0, y0, log2 - 1, depth + 1);
		if (x0 + h < pic_w)
			quadtree(x0 + h, y0, log2 - 1, depth + 1);
		if (y0 + h < pic_h)
			quadtree(x0, y0 + h, log2 - 1, depth + 1);
		if (x0 + h < pic_w && y0 + h < pic_h)
			quadtree(x0 + h, y0 + h, log2 - 1, depth + 1);
		return;
	}
	coding_unit(x0, y0, log2, depth);
}

static void one_picture(int w, int h, int lctb, int lmincb, int lmintb, int pml, int nslices)
{
	int starts[64], ns = 0;
	const int size = 1 << lctb;

	if (getenv("TNB_VERBOSE"))
		printf("picture %dx%d CTB %d min CB %d min TB %d pml %d slices %d\n", w, h, size, 1 << lmincb, 1 << lmintb, pml,
		       nslices);
	pic_w = w;
	pic_h = h;
	log2_ctb = lctb;
	log2_min_cb = lmincb;
	w_ctb = (w + size - 1) >> lctb;
	h_ctb = (h + size - 1) >> lctb;
	tnb_win_setup(w, h, lctb, lmintb, lmincb, pml);
	tnb_pic_setup(w, h, lctb, lmintb, lmincb, pml);
	/* slice starts: CTB 0 and random others (anywhere in a row) */
	starts[ns++] = 0;
	for (int k = 1; k < nslices && w_ctb * h_ctb > 1; k++)
		starts[ns++] = 1 + rndn(w_ctb * h_ctb - 1);
	for (int i = 0; i < ns; i++)
		for (int j = i + 1; j < ns; j++)
			if (starts[j] < starts[i]) {
				const int t = starts[i];

				starts[i] = starts[j];
				starts[j] = t;
			}
	{
		int k = 1;

		for (int i = 1; i < ns; i++)
			if (starts[i] != starts[k - 1])
				starts[k++] = starts[i];
		ns = k;
	}
	for (int si = 0; si < ns; si++) {
		const int end = si + 1 < ns ? starts[si + 1] : w_ctb * h_ctb;
		hevc_slice_ent se;

		memset(&se, 0, sizeof(se));
		se.slice_addr_rs = se.segment_addr = (uint32_t)starts[si];
		se.lf_across_slices = (uint8_t)(rnd() & 1);
		se.num_ctb = (uint32_t)(end - starts[si]);
		slice_addr = se.slice_addr_rs;
		tnb_win_slice(si, &se, si == 0);
		tnb_pic_slice(si, &se, si == 0);
		for (int a = starts[si]; a < end; a++) {
			const int cx = a % w_ctb, cy = a / w_ctb;
			hevc_sao_ctb s;

			cur_ctb = a;
			x_ctb = cx << lctb;
			y_ctb = cy << lctb;
			CMP("ctb_begin", tnb_win_ctb_begin(a, si), tnb_pic_ctb_begin(a, si), "CTB %d", a);
			/* SAO merge candidates: left inside the slice segment, above inside the slice */
			if (cx > 0 && (uint32_t)a > slice_addr) {
				hevc_sao_ctb p, q;

				tnb_win_sao_left(&p);
				tnb_pic_sao_left(&q);
				checks++;
				if (memcmp(&p, &q, sizeof(p)))
					fail("SAO left of CTB %d", a);
			}
			if (cy > 0 && (uint32_t)(a - w_ctb) >= slice_addr) {
				hevc_sao_ctb p, q;

				tnb_win_sao_up(&p);
				tnb_pic_sao_up(&q);
				checks++;
				if (memcmp(&p, &q, sizeof(p)))
					fail("SAO above CTB %d", a);
			}
			for (size_t b = 0; b < sizeof(s); b++)
				((uint8_t *)&s)[b] = (uint8_t)rnd();
			tnb_win_sao_put(&s);
			tnb_pic_sao_put(&s);
			/* WPP: the CTB above right */
			CMP("avail T", tnb_win_avail_zs(x_ctb, y_ctb, x_ctb + size, y_ctb - size),
			    tnb_pic_avail_zs(x_ctb, y_ctb, x_ctb + size, y_ctb - size), "CTB %d", a);
			quadtree(x_ctb, y_ctb, lctb, 0);
			/* BS: the p side of the left and top edge where filtering may cross */
			if (cx > 0) {
				const int c = tnb_pic_lf_cross(a - 1);

				CMP("lf_cross left", tnb_win_lf_cross(a - 1), c, "CTB %d", a);
				if (c)
					for (int y = y_ctb; y < y_ctb + size && y < h; y += 4)
						cmp_mvf(x_ctb - 4, y, "BS left p");
			}
			if (cy > 0) {
				const int c = tnb_pic_lf_cross(a - w_ctb);

				CMP("lf_cross above", tnb_win_lf_cross(a - w_ctb), c, "CTB %d", a);
				if (c)
					for (int x = x_ctb; x < x_ctb + size && x < w; x += 4)
						cmp_mvf(x, y_ctb - 4, "BS top p");
			}
			/* BS: the q side, everywhere in the CTB */
			for (int y = y_ctb; y < y_ctb + size && y < h; y += 4)
				for (int x = x_ctb; x < x_ctb + size && x < w; x += 4)
					cmp_mvf(x, y, "BS q");
			tnb_win_ctb_end();
			tnb_pic_ctb_end();
		}
		tnb_win_slice_end();
		tnb_pic_slice_end();
	}
}

int main(int argc, char **argv)
{
	const int pictures = argc > 1 ? atoi(argv[1]) : 400;

	for (int t = 0; t < pictures && fails < 20; t++) {
		const int lctb = 4 + rndn(3), lmincb = 3 + (lctb > 4 && rndn(3) == 0), lmintb = lmincb > 3 && rndn(2) ? 3 : 2;
		const int big = t % 25 == 0;
		const int mcb = 1 << lmincb;
		int w = big ? 4096 - (rndn(2) ? 0 : mcb * rndn(8)) : mcb * (1 + rndn(80));
		int h = big ? 2160 + mcb * rndn(10) : mcb * (1 + rndn(50));

		if (h > HEVC_MAX_H)
			h = HEVC_MAX_H;
		one_picture(w, h, lctb, lmincb, lmintb, 2 + rndn(5), 1 + rndn(big ? 6 : 12));
	}
	printf("%d pictures, %ld checks, %ld failures\n", pictures, checks, fails);
	if (fails) {
		printf("NB TESTS FAILED\n");
		return 1;
	}
	printf("NB TESTS PASS\n");
	return 0;
}
