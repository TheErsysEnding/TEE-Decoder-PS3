/* TEE HEVC SPU Test - spu_pixel: the pixel side's arithmetic on local store buffers (included by main.c).

   Every kernel computes what the Mac model's function names (hevc/common: hevc_inter.c, hevc_tr.c, hevc_intra.c,
   hevc_dbk.c, hevc_sao.c), bit for bit; the Mac simulation's kernel test (hevc/mac/spu_pixel_sim.c -kernels) compares
   them on random data. Two builds: PX_SIMD (the SPU, and the Mac simulation on the register-image stand-ins of
   hevc/mac/spu_stub/simd) the vector kernels of px_simd.h where there are some, else the plain C ones here.

   Formats:
     prediction samples  int16 p' = predSampleLX - 8192 (8.5.3.3.3 at 8 bits: -16830 .. 33150 fits only offset, as in
                         HM), rows of PX_PS elements
     coefficients        int16 rows of n (d of 8.6.2), residuals int16 rows of n
     samples             bytes in the local store windows (row stride given) */
#ifndef PX_KERN_H
#define PX_KERN_H

#include <stdint.h>
#include <string.h>

#include "px_tab.h"

#define PX_PS 64                             /* row stride (elements) of the prediction sample buffers */

static inline int px_clip3(int lo, int hi, int v)
{
	return v < lo ? lo : v > hi ? hi : v;
}

static inline uint8_t px_clip8(int v)
{
	return (uint8_t)(v < 0 ? 0 : v > 255 ? 255 : v);
}

static inline int px_abs(int v)
{
	return v < 0 ? -v : v;
}

/* ==== inter prediction (8.5.3.3) ================================================================================ */

/* 8.5.3.3.3.2 / 8.5.3.3.3.3 for a w x h block: taps 8 (luma, fL) or 4 (chroma, fC); fx / fy the fractions (0: no
   filter in that direction). src: the first reference sample the filters read - column xInt - (taps / 2 - 1) when
   fx != 0, else xInt; row yInt - (taps / 2 - 1) when fy != 0, else yInt; ss its row stride. dst: p' rows of PX_PS. */
static __attribute__((unused)) void px_mc_c(const uint8_t *src, int ss, int w, int h, int fx, int fy, int taps, int16_t *dst)
{
	const int8_t *kx = taps == 8 ? px_fl[fx] : px_fc[fx], *ky = taps == 8 ? px_fl[fy] : px_fc[fy];

	if (!fx && !fy) {
		for (int y = 0; y < h; y++)
			for (int x = 0; x < w; x++)
				dst[y * PX_PS + x] = (int16_t)(src[y * ss + x] * 64 - 8192);
	} else if (!fy) {
		for (int y = 0; y < h; y++)
			for (int x = 0; x < w; x++) {
				const uint8_t *s = src + y * ss + x;
				int sum = 0;

				for (int i = 0; i < taps; i++)
					sum += kx[i] * s[i];
				dst[y * PX_PS + x] = (int16_t)(sum - 8192);
			}
	} else if (!fx) {
		for (int y = 0; y < h; y++)
			for (int x = 0; x < w; x++) {
				const uint8_t *s = src + y * ss + x;
				int sum = 0;

				for (int i = 0; i < taps; i++)
					sum += ky[i] * s[i * ss];
				dst[y * PX_PS + x] = (int16_t)(sum - 8192);
			}
	} else {
		static int16_t tmp[(64 + 7) * 64];

		for (int r = 0; r < h + taps - 1; r++)
			for (int x = 0; x < w; x++) {
				const uint8_t *s = src + r * ss + x;
				int sum = 0;

				for (int i = 0; i < taps; i++)
					sum += kx[i] * s[i];
				tmp[r * 64 + x] = (int16_t)sum;
			}
		for (int y = 0; y < h; y++)
			for (int x = 0; x < w; x++) {
				int sum = 0;

				for (int i = 0; i < taps; i++)
					sum += ky[i] * tmp[(y + i) * 64 + x];
				dst[y * PX_PS + x] = (int16_t)((sum >> 6) - 8192);
			}
	}
}

/* 8.5.3.3.4.2 / 8.5.3.3.4.3: the final samples of a w x h block into d (row stride ds) from p'0 (and p'1 for bi).
   mode 0 default uni, 1 default bi, 2 explicit uni (weight w0, offset o0), 3 explicit bi; log2wd = log2WD. */
typedef struct {
	int mode, log2wd, w0, w1, o0, o1;
} px_wp;

static __attribute__((unused)) void px_wp_c(uint8_t *d, int ds, const int16_t *p0, const int16_t *p1, int w, int h, const px_wp *wp)
{
	for (int y = 0; y < h; y++)
		for (int x = 0; x < w; x++) {
			const int a = p0[y * PX_PS + x] + 8192;
			int v;

			switch (wp->mode) {
			case 0:
				v = (a + 32) >> 6;
				break;
			case 1:
				v = (a + p1[y * PX_PS + x] + 8192 + 64) >> 7;
				break;
			case 2:
				v = ((a * wp->w0 + (1 << (wp->log2wd - 1))) >> wp->log2wd) + wp->o0;
				break;
			default:
				v = (a * wp->w0 + (p1[y * PX_PS + x] + 8192) * wp->w1 + (wp->o0 + wp->o1 + 1) * (1 << wp->log2wd)) >>
				    (wp->log2wd + 1);
				break;
			}
			d[y * ds + x] = px_clip8(v);
		}
}

/* ==== scaling and transformation (8.6.2 - 8.6.4) ================================================================= */

/* 8.6.3 for one level: Clip3(-32768, 32767, ((level * m * levelScale[qP % 6] << (qP / 6)) + (1 << (bdShift - 1))) >>
   bdShift), bdShift = log2n + 3, in 32 bits: |level * m * levelScale| <= 32768 * 255 * 72 < 2^31 */
static inline int px_dequant(int level, int m, int qp, int log2n)
{
	const int prod = level * (m * px_level_scale[qp % 6]);
	const int s = qp / 6, b = log2n + 3;

	if (s >= b) {
		const int k = s - b;

		if (prod >= 0)
			return prod > (32767 >> k) ? 32767 : prod << k;
		return prod < -(32768 >> k) ? -32768 : prod * (1 << k);
	}
	{
		const int k = b - s;
		const int v = (prod + (1 << (k - 1))) >> k;

		return v < -32768 ? -32768 : v > 32767 ? 32767 : v;
	}
}

static inline int32_t px_clip16(int32_t v)
{
	return v < -32768 ? -32768 : v > 32767 ? 32767 : v;
}

/* one-dimensional inverse DCT of size 1 << log2n (out[i] = sum_j mat[j * 32 / n][i] * in[j * s]), partial butterflies
   as hevc_tr.c's idct_1d; inputs j >= nz are zero */
static void px_idct_1d(int32_t *out, const int32_t *in, int s, int log2n, int nz)
{
	if (log2n == 2) {
		const int32_t e0 = 64 * in[0] + 64 * in[2 * s], e1 = 64 * in[0] - 64 * in[2 * s];
		const int32_t o0 = 83 * in[s] + 36 * in[3 * s], o1 = 36 * in[s] - 83 * in[3 * s];

		out[0] = e0 + o0;
		out[1] = e1 + o1;
		out[2] = e1 - o1;
		out[3] = e0 - o0;
		return;
	}
	{
		const int n = 1 << log2n, half = n >> 1, step = 32 >> log2n;
		int32_t e[16];

		px_idct_1d(e, in, 2 * s, log2n - 1, (nz + 1) >> 1);
		for (int i = 0; i < half; i++) {
			int32_t o = 0;

			for (int j = 1; j < nz; j += 2)
				o += px_mat[j * step][i] * in[j * s];
			out[i] = e[i] + o;
			out[n - 1 - i] = e[i] - o;
		}
	}
}

/* r (n x n residuals) from d (n x n coefficients): 8.6.4.2 with trType 0, steps 3 - 4 of 8.6.2 (hevc_tr_idct) */
static __attribute__((unused)) void px_idct_c(int16_t *r, const int16_t *d, int log2n, int nzw, int nzh)
{
	static int32_t g[32 * 32];
	const int n = 1 << log2n;
	int32_t col[32], out[32];

	for (int x = 0; x < n; x++) {
		if (x >= nzw) {
			for (int y = 0; y < n; y++)
				g[y * n + x] = 0;
			continue;
		}
		for (int y = 0; y < n; y++)
			col[y] = y < nzh ? d[y * n + x] : 0;
		px_idct_1d(out, col, 1, log2n, nzh);
		for (int y = 0; y < n; y++)
			g[y * n + x] = px_clip16((out[y] + 64) >> 7);
	}
	for (int y = 0; y < n; y++) {
		px_idct_1d(out, &g[y * n], 1, log2n, nzw);
		for (int x = 0; x < n; x++)
			r[y * n + x] = (int16_t)((out[x] + 2048) >> 12);
	}
}

/* the 4x4 DST of intra luma (trType 1) */
static __attribute__((unused)) void px_idst_c(int16_t *r, const int16_t *d)
{
	int32_t g[16];

	for (int x = 0; x < 4; x++)
		for (int i = 0; i < 4; i++) {
			int32_t e = 0;

			for (int j = 0; j < 4; j++)
				e += px_dst[j][i] * d[j * 4 + x];
			g[i * 4 + x] = px_clip16((e + 64) >> 7);
		}
	for (int y = 0; y < 4; y++)
		for (int i = 0; i < 4; i++) {
			int32_t v = 0;

			for (int j = 0; j < 4; j++)
				v += px_dst[j][i] * g[y * 4 + j];
			r[y * 4 + i] = (int16_t)((v + 2048) >> 12);
		}
}

/* transform skip (4x4): r = ((d << 7) + 2048) >> 12 */
static __attribute__((unused)) void px_tskip_c(int16_t *r, const int16_t *d)
{
	for (int i = 0; i < 16; i++)
		r[i] = (int16_t)((d[i] * 128 + 2048) >> 12);
}

/* 8.6.7: dst = Clip1(dst + r) for an n x n block */
static __attribute__((unused)) void px_add_c(uint8_t *dst, int ds, const int16_t *r, int log2n)
{
	const int n = 1 << log2n;

	for (int y = 0; y < n; y++)
		for (int x = 0; x < n; x++)
			dst[y * ds + x] = px_clip8(dst[y * ds + x] + r[y * n + x]);
}

/* ==== intra prediction (8.4.4.2) ================================================================================= */
/* the neighbouring samples of an nTbS x nTbS block: left[1 + y] = p[-1][y], top[1 + x] = p[x][-1], index 0 p[-1][-1];
   av*: 1 = available for intra prediction (hevc_intra_ref of the Mac model) */
typedef struct {
	uint8_t lpad[15];                        /* (left + 1 and top + 1 16-aligned: whole quadwords are stored there) */
	uint8_t left[65 + 16];
	uint8_t tpad[15];
	uint8_t top[65 + 16];
	uint8_t avl[65 + 15], avt[65 + 15];
} __attribute__((aligned(16))) px_iref;

/* 8.4.4.2.2 */
static void px_ip_substitute(px_iref *p, int log2n)
{
	const int n2 = 2 << log2n;
	int any = 0;

	for (int i = 0; i <= n2; i++)
		any |= p->avl[i] | p->avt[i];
	if (!any) {
		memset(p->left, 128, (size_t)n2 + 1);
		memset(p->top, 128, (size_t)n2 + 1);
		return;
	}
	if (!p->avl[n2]) {
		int v = -1;

		for (int i = n2 - 1; i >= 0 && v < 0; i--)
			if (p->avl[i])
				v = p->left[i];
		for (int i = 1; i <= n2 && v < 0; i++)
			if (p->avt[i])
				v = p->top[i];
		p->left[n2] = (uint8_t)v;
	}
	for (int i = n2 - 1; i >= 0; i--)
		if (!p->avl[i])
			p->left[i] = p->left[i + 1];
	p->top[0] = p->left[0];
	for (int i = 1; i <= n2; i++)
		if (!p->avt[i])
			p->top[i] = p->top[i - 1];
}

/* 8.4.4.2.3 (luma only in 4:2:0) */
static void px_ip_filter(px_iref *p, int log2n, int mode, int strong)
{
	const int n = 1 << log2n, n2 = 2 * n;
	int c;

	if (mode == 1 || n == 4)
		return;
	{
		const int dv = px_abs(mode - 26), dh = px_abs(mode - 10);
		const int md = dv < dh ? dv : dh;
		const int thres = n == 8 ? 7 : n == 16 ? 1 : 0;

		if (md <= thres)
			return;
	}
	c = p->left[0];
	if (strong && n == 32 && px_abs(c + p->top[n2] - 2 * p->top[n]) < 8 && px_abs(c + p->left[n2] - 2 * p->left[n]) < 8) {
		const int l63 = p->left[64], t63 = p->top[64];

		for (int i = 0; i < 63; i++) {
			p->left[1 + i] = (uint8_t)(((63 - i) * c + (i + 1) * l63 + 32) >> 6);
			p->top[1 + i] = (uint8_t)(((63 - i) * c + (i + 1) * t63 + 32) >> 6);
		}
		return;
	}
	{
		uint8_t l[65], t[65];

		memcpy(l, p->left, (size_t)n2 + 1);
		memcpy(t, p->top, (size_t)n2 + 1);
		p->left[0] = p->top[0] = (uint8_t)((l[1] + 2 * c + t[1] + 2) >> 2);
		for (int i = 1; i < n2; i++) {
			p->left[i] = (uint8_t)((l[i + 1] + 2 * l[i] + l[i - 1] + 2) >> 2);
			p->top[i] = (uint8_t)((t[i + 1] + 2 * t[i] + t[i - 1] + 2) >> 2);
		}
	}
}

/* 8.4.4.2.4 - 8.4.4.2.6 into dst (row stride ds) */
static __attribute__((unused)) void px_ip_pred_c(uint8_t *dst, int ds, const px_iref *p, int log2n, int mode, int cidx)
{
	const uint8_t *const left = p->left + 1, *const top = p->top + 1;
	const int n = 1 << log2n;

	if (mode == 0) {
		for (int y = 0; y < n; y++)
			for (int x = 0; x < n; x++)
				dst[y * ds + x] = (uint8_t)(((n - 1 - x) * left[y] + (x + 1) * top[n] + (n - 1 - y) * top[x] +
				                             (y + 1) * left[n] + n) >> (log2n + 1));
	} else if (mode == 1) {
		int sum = n, dc;

		for (int i = 0; i < n; i++)
			sum += top[i] + left[i];
		dc = sum >> (log2n + 1);
		for (int y = 0; y < n; y++)
			memset(dst + y * ds, dc, (size_t)n);
		if (cidx == 0 && n < 32) {
			dst[0] = (uint8_t)((left[0] + 2 * dc + top[0] + 2) >> 2);
			for (int x = 1; x < n; x++)
				dst[x] = (uint8_t)((top[x] + 3 * dc + 2) >> 2);
			for (int y = 1; y < n; y++)
				dst[y * ds] = (uint8_t)((left[y] + 3 * dc + 2) >> 2);
		}
	} else {
		const int angle = px_angle[mode];
		uint8_t ref_buf[32 + 1 + 64];
		uint8_t *const ref = ref_buf + 32;
		const uint8_t *const mref = mode >= 18 ? top : left, *const sref = mode >= 18 ? left : top;

		for (int k = 0; k <= n; k++)
			ref[k] = mref[k - 1];
		if (angle < 0) {
			const int last = (n * angle) >> 5;

			if (last < -1)
				for (int k = last; k <= -1; k++)
					ref[k] = sref[-1 + ((k * px_inv_angle[mode - 11] + 128) >> 8)];
		} else {
			for (int k = n + 1; k <= 2 * n; k++)
				ref[k] = mref[k - 1];
		}
		for (int a = 0; a < n; a++) {
			const int ii = ((a + 1) * angle) >> 5, f = ((a + 1) * angle) & 31;

			for (int b = 0; b < n; b++) {
				const int v = f ? ((32 - f) * ref[b + ii + 1] + f * ref[b + ii + 2] + 16) >> 5 : ref[b + ii + 1];

				if (mode >= 18)
					dst[a * ds + b] = (uint8_t)v;
				else
					dst[b * ds + a] = (uint8_t)v;
			}
		}
		if (cidx == 0 && n < 32) {
			if (mode == 26)
				for (int y = 0; y < n; y++)
					dst[y * ds] = px_clip8(top[0] + ((left[y] - left[-1]) >> 1));
			else if (mode == 10)
				for (int x = 0; x < n; x++)
					dst[x] = px_clip8(left[0] + ((top[x] - top[-1]) >> 1));
		}
	}
}

/* ==== deblocking (8.7.2.5) ======================================================================================== */
static inline int px_dsam(const uint8_t *l, ptrdiff_t xs, int dpq, int beta, int tc)
{
	const int p0 = l[-xs], p3 = l[-4 * xs], q0 = l[0], q3 = l[3 * xs];

	return dpq < (beta >> 2) && px_abs(p3 - p0) + px_abs(q0 - q3) < (beta >> 3) && px_abs(p0 - q0) < ((5 * tc + 1) >> 1);
}

/* one luma edge segment of 4 lines (hevc_dbk.c's luma_segment): q at q0 of line 0, xs across the edge, ls along it
   (the scalar form of px_dbk.h's vectors: the Mac simulation's kernel test) */
static __attribute__((unused)) void px_dbk_luma(uint8_t *q, ptrdiff_t xs, ptrdiff_t ls, int beta, int tc, int no_p, int no_q)
{
	const uint8_t *l3 = q + 3 * ls;
	const int dp0 = px_abs(q[-3 * xs] - 2 * q[-2 * xs] + q[-xs]), dq0 = px_abs(q[2 * xs] - 2 * q[xs] + q[0]);
	const int dp3 = px_abs(l3[-3 * xs] - 2 * l3[-2 * xs] + l3[-xs]), dq3 = px_abs(l3[2 * xs] - 2 * l3[xs] + l3[0]);
	const int dpq0 = dp0 + dq0, dpq3 = dp3 + dq3;
	const int side = (beta + (beta >> 1)) >> 3;
	int strong, dep, deq;

	if (dpq0 + dpq3 >= beta)
		return;
	strong = px_dsam(q, xs, 2 * dpq0, beta, tc) && px_dsam(l3, xs, 2 * dpq3, beta, tc);
	dep = dp0 + dp3 < side;
	deq = dq0 + dq3 < side;
	for (int k = 0; k < 4; k++, q += ls) {
		const int p0 = q[-xs], p1 = q[-2 * xs], p2 = q[-3 * xs], q0 = q[0], q1 = q[xs], q2 = q[2 * xs];

		if (strong) {
			const int p3 = q[-4 * xs], q3 = q[3 * xs], tc2 = 2 * tc;

			if (!no_p) {
				q[-xs] = (uint8_t)px_clip3(p0 - tc2, p0 + tc2, (p2 + 2 * p1 + 2 * p0 + 2 * q0 + q1 + 4) >> 3);
				q[-2 * xs] = (uint8_t)px_clip3(p1 - tc2, p1 + tc2, (p2 + p1 + p0 + q0 + 2) >> 2);
				q[-3 * xs] = (uint8_t)px_clip3(p2 - tc2, p2 + tc2, (2 * p3 + 3 * p2 + p1 + p0 + q0 + 4) >> 3);
			}
			if (!no_q) {
				q[0] = (uint8_t)px_clip3(q0 - tc2, q0 + tc2, (p1 + 2 * p0 + 2 * q0 + 2 * q1 + q2 + 4) >> 3);
				q[xs] = (uint8_t)px_clip3(q1 - tc2, q1 + tc2, (p0 + q0 + q1 + q2 + 2) >> 2);
				q[2 * xs] = (uint8_t)px_clip3(q2 - tc2, q2 + tc2, (p0 + q0 + q1 + 3 * q2 + 2 * q3 + 4) >> 3);
			}
		} else {
			int delta = (9 * (q0 - p0) - 3 * (q1 - p1) + 8) >> 4;

			if (px_abs(delta) >= tc * 10)
				continue;
			delta = px_clip3(-tc, tc, delta);
			if (!no_p) {
				q[-xs] = px_clip8(p0 + delta);
				if (dep)
					q[-2 * xs] = px_clip8(p1 + px_clip3(-(tc >> 1), tc >> 1, (((p2 + p0 + 1) >> 1) - p1 + delta) >> 1));
			}
			if (!no_q) {
				q[0] = px_clip8(q0 - delta);
				if (deq)
					q[xs] = px_clip8(q1 + px_clip3(-(tc >> 1), tc >> 1, (((q2 + q0 + 1) >> 1) - q1 - delta) >> 1));
			}
		}
	}
}

/* one chroma line (8.7.2.5.8) */
static inline __attribute__((unused)) void px_dbk_chroma(uint8_t *q, ptrdiff_t xs, int tc, int no_p, int no_q)
{
	const int p0 = q[-xs], p1 = q[-2 * xs], q0 = q[0], q1 = q[xs];
	const int delta = px_clip3(-tc, tc, (((q0 - p0) * 4) + p1 - q1 + 4) >> 3);

	if (!no_p)
		q[-xs] = px_clip8(p0 + delta);
	if (!no_q)
		q[0] = px_clip8(q0 - delta);
}

#endif
