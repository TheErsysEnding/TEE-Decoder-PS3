/* TEE HEVC SPU Test - spu_pixel: intra prediction's modes with vectors (8.4.4.2.4 - 8.4.4.2.6; included by main.c),
   bit for bit px_ip_pred_c / hevc_intra_predict, from the substituted and filtered neighbours (px_iref).

     planar   in words: (n - 1 - x) * left[y] + (x + 1) * top[n] + (n - 1 - y) * top[x] + (y + 1) * left[n] + n, three
              multiply-adds for the even lanes (mpyhha) and three for the odd ones (mpya), >> (log2 n + 1)
     DC       the sums with sumb, the rows filled, the luma edge filters of n < 32
     angular  row by row: the 2-tap ((32 - f) * ref[b + i + 1] + f * ref[b + i + 2] + 16) >> 5 with f = 0 giving
              ref[b + i + 1] exactly; modes >= 18 (vertical): i, f of the row, ref along x; modes < 18 (horizontal):
              the transposed process - for output row y the lanes x take ref[y + i(x) + 1] (a shuffle out of the 32
              bytes from y + 1 + i(0) on) with their own f(x); then the boundary filters of modes 10 and 26 */
#ifndef PX_IP_H
#define PX_IP_H

/* ---- the neighbouring samples (8.4.4.2.1 - 8.4.4.2.3) with vectors ---------------------------------------------- */

/* d[0 .. n) = s[0 .. n) (any alignment), 16 a turn */
static inline void ip_copy(uint8_t *d, const uint8_t *s, int n)
{
	int i = 0;

	/* (n >= 1; one turn as a rule: the back edge expected not taken, no hint, no penalty for the usual case) */
	do
		px_stu(d + i, px_ldu(s + i), n - i < 16 ? n - i : 16);
	while (__builtin_expect((i += 16) < n, 0));
}

/* d[0 .. n) = v */
static inline void ip_fill(uint8_t *d, int n, int v)
{
	const qb q = spu_splats((unsigned char)v);
	int i = 0;

	/* (n >= 0: px_stu of 0 bytes writes nothing; one turn as a rule) */
	do
		px_stu(d + i, q, n - i < 16 ? (n - i > 0 ? n - i : 0) : 16);
	while (__builtin_expect((i += 16) < n, 0));
}

/* d[k] = col[k * ds] for k < rows (d 16-aligned, whole quadwords stored; ds a multiple of 16): 16 rows a turn, each
   row's quadword rotated so that the column's byte lands in lane k % 16, the lanes merged by a tree of selects (rows
   from rows on: the last row again) */
static const qb ip_sel[4] = {
	{ 0, 0xFF, 0, 0xFF, 0, 0xFF, 0, 0xFF, 0, 0xFF, 0, 0xFF, 0, 0xFF, 0, 0xFF },
	{ 0, 0, 0xFF, 0xFF, 0, 0, 0xFF, 0xFF, 0, 0, 0xFF, 0xFF, 0, 0, 0xFF, 0xFF },
	{ 0, 0, 0, 0, 0xFF, 0xFF, 0xFF, 0xFF, 0, 0, 0, 0, 0xFF, 0xFF, 0xFF, 0xFF },
	{ 0, 0, 0, 0, 0, 0, 0, 0, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF }
};

/* 8 rows' column bytes into lanes 0 .. 7 (r[j]: row j's quadword, the byte at o) */
static inline qb ip_col8(const qb *r, int o)
{
	qb a[8];

	_Pragma("GCC unroll 8")
	for (int j = 0; j < 8; j++)
		a[j] = spu_rlqwbyte(r[j], o - j);
	_Pragma("GCC unroll 4")
	for (int j = 0; j < 4; j++)
		a[j] = spu_sel(a[2 * j], a[2 * j + 1], ip_sel[0]);
	a[0] = spu_sel(a[0], a[1], ip_sel[1]);
	a[1] = spu_sel(a[2], a[3], ip_sel[1]);
	return spu_sel(a[0], a[1], ip_sel[2]);
}

static void ip_column(uint8_t *d, const uint8_t *col, int ds, int rows)
{
	const uintptr_t a = (uintptr_t)col;
	const uint8_t *q = (const uint8_t *)(a & ~(uintptr_t)15);
	const int o = (int)(a & 15), qs = ds >> 4;

	if (rows == 8) {
		const qb *r = (const qb *)q;
		qb v[8];

		_Pragma("GCC unroll 8")
		for (int j = 0; j < 8; j++)
			v[j] = r[j * qs];
		*(qb *)d = ip_col8(v, o);
		return;
	}
	if (__builtin_expect(!(rows & 15), 1)) {
		/* (16, 32 or 64 rows: no row beyond them read; 16 a turn) */
		for (int k0 = 0; k0 < rows; k0 += 16) {
			const qb *r = (const qb *)(q + k0 * ds);
			qb v[8], w[8];

			_Pragma("GCC unroll 8")
			for (int j = 0; j < 8; j++) {
				v[j] = r[j * qs];
				w[j] = r[(j + 8) * qs];
			}
			*(qb *)(d + k0) = spu_sel(ip_col8(v, o), spu_rlqwbyte(ip_col8(w, o), -8), ip_sel[3]);
		}
		return;
	}
	for (int k0 = 0; k0 < rows; k0 += 16) {
		const int last = rows - 1 - k0;
		qb r[16];

		_Pragma("GCC unroll 16")
		for (int j = 0; j < 16; j++)
			r[j] = spu_rlqwbyte(*(const qb *)(q + (k0 + (j < last ? j : last)) * ds), o - j);
		_Pragma("GCC unroll 8")
		for (int j = 0; j < 8; j++)
			r[j] = spu_sel(r[2 * j], r[2 * j + 1], ip_sel[0]);
		_Pragma("GCC unroll 4")
		for (int j = 0; j < 4; j++)
			r[j] = spu_sel(r[2 * j], r[2 * j + 1], ip_sel[1]);
		r[0] = spu_sel(r[0], r[1], ip_sel[2]);
		r[1] = spu_sel(r[2], r[3], ip_sel[2]);
		*(qb *)(d + k0) = spu_sel(r[0], r[1], ip_sel[3]);
	}
}

/* lanes 0 .. n2 - 1 (n2 8 or 16) = col[k ds] for k < rows (1 .. n2), the lanes from rows on the last row's again
   (nothing read beyond the rows); ds a multiple of 16 */
static inline qb ip_lcol(const uint8_t *col, int ds, int rows, int n2)
{
	const uintptr_t a = (uintptr_t)col;
	const qb *q = (const qb *)(a & ~(uintptr_t)15);
	const int o = (int)(a & 15), qs = ds >> 4;
	qb v[8], w[8];

	if (__builtin_expect(rows == n2, 1)) {
		_Pragma("GCC unroll 8")
		for (int j = 0; j < 8; j++)
			v[j] = q[j * qs];
		if (n2 == 8)
			return ip_col8(v, o);
		_Pragma("GCC unroll 8")
		for (int j = 0; j < 8; j++)
			w[j] = q[(j + 8) * qs];
	} else {
		_Pragma("GCC unroll 8")
		for (int j = 0; j < 8; j++)
			v[j] = q[(j < rows ? j : rows - 1) * qs];
		if (n2 == 8)
			return ip_col8(v, o);
		_Pragma("GCC unroll 8")
		for (int j = 0; j < 8; j++)
			w[j] = q[(j + 8 < rows ? j + 8 : rows - 1) * qs];
	}
	return spu_sel(ip_col8(v, o), spu_rlqwbyte(ip_col8(w, o), -8), ip_sel[3]);
}

/* d[0 .. n) = s[0 .. n) (d 16-aligned: whole quadwords stored, the bytes beyond n undefined) */
static inline void ip_copya(uint8_t *d, const uint8_t *s, int n)
{
	for (int i = 0; i < n; i += 16)
		*(qb *)(d + i) = px_ldu(s + i);
}

/* d[i0 .. n2) = v for a 16-aligned d (whole quadwords: the bytes from n2 to the quadword's end too) */
static inline void ip_fill_from(uint8_t *d, int i0, int n2, int v)
{
	const qb vv = spu_splats((unsigned char)v);
	int j = i0 & ~15;
	qb *q = (qb *)(d + j);

	*q = spu_sel(*q, vv, spu_cmpgt(DBK_ADDB(px_iota, 1), spu_splats((unsigned char)(i0 - j))));
	for (j += 16, q++; j < n2; j += 16, q++)
		*q = vv;
}

/* a mask of contiguous bits (not 0) */
static inline int ip_run(uint32_t m)
{
	const uint32_t r = m >> __builtin_ctz(m);

	return (r & (r + 1)) == 0;
}

/* 8.4.4.2.2 from the availability of units of u samples: bit k of al the left column's unit k
   (p[-1][k u .. k u + u - 1]), bit k of at the top row's (p[k u .. k u + u - 1][-1]), k < nq, and the corner p[-1][-1].
   In the process's order (the left column from its bottom up, the corner, the top row from the left) the available
   units are one run as a rule: the units before it take its first sample, those after it its last (splat stores).
   None available: 128 throughout; gaps in the run (constrained intra prediction, slices): the process sample by sample
   (px_ip_substitute). */
static void ip_subst(px_iref *p, uint32_t al, uint32_t at, int corner, int u, int nq, int log2n)
{
	const int n2 = 2 << log2n;

	if (__builtin_expect(corner && al == (1u << nq) - 1 && at == (1u << nq) - 1, 1))
		return;                                  /* (all available) */
	if (!(al | at | (uint32_t)corner)) {
		ip_fill(p->left, n2 + 1, 128);
		ip_fill(p->top, n2 + 1, 128);
		return;
	}
	/* gaps: a side's units not one run; or the left run not reaching unit 0 with the corner or the top after it; or
	   the top run not starting at unit 0 with the corner or the left before it; or both sides without the corner */
	const int gl = (al != 0) & !ip_run(al | !al), gt = (at != 0) & !ip_run(at | !at);   /* (gaps in a side's run) */

	if (__builtin_expect(gl | gt | ((al != 0) & ((corner != 0) | (at != 0)) & ((al & 1) == 0)) |
	                     ((at != 0) & ((corner != 0) | (al != 0)) & ((at & 1) == 0)) | ((al != 0) & (at != 0) & (corner == 0)), 0)) {
		p->avl[0] = p->avt[0] = (uint8_t)corner;
		for (int k = 0; k < nq; k++) {
			ip_fill(p->avl + 1 + k * u, u, (int)(al >> k) & 1);
			ip_fill(p->avt + 1 + k * u, u, (int)(at >> k) & 1);
		}
		px_ip_substitute(p, log2n);
		return;
	}
	/* before the run: its first sample */
	if (al) {
		const int k = 31 - __builtin_clz(al);    /* (the lowest unit available: its bottom sample) */

		ip_fill_from(p->left + 1, PX_MUL16(k + 1, u), n2, p->left[PX_MUL16(k + 1, u)]);
	} else if (corner)
		ip_fill(p->left + 1, n2, p->left[0]);
	else {
		const int k = __builtin_ctz(at), v = p->top[1 + k * u];

		ip_fill(p->left, n2 + 1, v);
		ip_fill(p->top, k * u + 1, v);
	}
	/* after the run: its last sample */
	if (at) {
		const int k = 31 - __builtin_clz(at);    /* (the rightmost unit available: its right sample) */

		ip_fill_from(p->top + 1, PX_MUL16(k + 1, u), n2, p->top[PX_MUL16(k + 1, u)]);
	} else if (corner)
		ip_fill(p->top, n2 + 1, p->left[0]);
	else {
		const int k = __builtin_ctz(al), v = p->left[1 + k * u];

		ip_fill(p->left, k * u + 1, v);
		ip_fill(p->top, n2 + 1, v);
	}
}

/* (a + 2 b + c + 2) >> 2 of the 16 bytes from q with a = q[-1], b = q[0], c = q[1]: avg(b, (a + c) >> 1), the floor
   average as (a & c) + ((a ^ c) >> 1) (no carry between the bytes of a halfword add: the sums fit a byte) - exact */
static inline qb ip_121(const uint8_t *q)
{
	const qb a = px_ldu(q - 1), b = px_ldu(q), c = px_ldu(q + 1);
	const qb h = spu_and((qb)spu_rlmask((qhu)spu_xor(a, c), -1), spu_splats((unsigned char)0x7F));

	return spu_avg(b, (qb)spu_add((qhu)spu_and(a, c), (qhu)h));
}

/* (a + 2 b + c + 2) >> 2 per byte, exact (as ip_121) */
static inline qb ip_121r(qb a, qb b, qb c)
{
	const qb h = spu_and((qb)spu_rlmask((qhu)spu_xor(a, c), -1), spu_splats((unsigned char)0x7F));

	return spu_avg(b, (qb)spu_add((qhu)spu_and(a, c), (qhu)h));
}

/* 8.4.4.2.3 (luma only in 4:2:0), bit for bit px_ip_filter: the [1 2 1] filter of both sides 16 samples a turn (every
   turn computed before the first store), the strong filter of 32 x 32 as there */
static __attribute__((noinline)) void px_ip_filter_v(px_iref *p, int log2n, int mode, int strong)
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
		px_ip_filter(p, log2n, mode, strong);
		return;
	}
	{
		const int corner = (p->left[1] + 2 * c + p->top[1] + 2) >> 2;
		const int nc = n2 >> 4;                  /* turns for samples 1 .. n2 - 1 (n2 stays) */
		qb rl[4], rt[4];

		for (int j = 0; j < nc; j++) {
			rl[j] = ip_121(p->left + 1 + 16 * j);
			rt[j] = ip_121(p->top + 1 + 16 * j);
		}
		for (int j = 0; j < nc; j++) {
			const int m = j == nc - 1 ? 15 : 16;

			px_stu(p->left + 1 + 16 * j, rl[j], m);
			px_stu(p->top + 1 + 16 * j, rt[j], m);
		}
		p->left[0] = p->top[0] = (uint8_t)corner;
	}
}

/* ---- the modes ----------------------------------------------------------------------------------------------------- */

/* the horizontal angular modes (2 .. 17) per group of 16 output columns x0 = 16 g: lane x's pattern byte
   ii(x0 + x) - imin and fraction f(x0 + x), ii(a) = ((a + 1) * angle) >> 5, f(a) = ((a + 1) * angle) & 31, imin the
   least ii of the group's 16 lanes (made once) */
/* the projection of the side reference for negative angles (modes 11 .. 25): byte 32 + k (k = -32 .. -1) is
   15 + ((k * invAngle + 128) >> 8), the byte of p[-1][-1 + that] (vertical modes; transposed: p[..][-1]) in the two
   quadwords before / at the side reference's first sample (ip_init) */
static uint8_t ip_proj[15][32] __attribute__((aligned(16)));
static uint8_t ip_hpat[16][2][16] __attribute__((aligned(16)));
static int16_t ip_hf[16][2][16] __attribute__((aligned(16)));
static int8_t ip_hmin[16][2];
static int ip_ready;

static void ip_init(void)
{
	for (int m = 0; m < 16; m++) {
		const int angle = px_angle[m + 2];

		for (int g = 0; g < 2; g++) {
			int imin = 1 << 30;

			for (int x = 0; x < 16; x++) {
				const int ii = ((16 * g + x + 1) * angle) >> 5;

				imin = ii < imin ? ii : imin;
			}
			ip_hmin[m][g] = (int8_t)imin;
			for (int x = 0; x < 16; x++) {
				const int a = 16 * g + x;

				ip_hpat[m][g][x] = (uint8_t)((((a + 1) * angle) >> 5) - imin);
				ip_hf[m][g][x] = PX_HST(((a + 1) * angle) & 31);
			}
		}
	}
	for (int m = 11; m <= 25; m++)
		for (int kk = -32; kk <= -1; kk++)
			ip_proj[m - 11][kk + 32] = (uint8_t)(15 + ((kk * px_inv_angle[m - 11] + 128) >> 8));
	ip_ready = 1;
}

/* 8.4.4.2.5 (16x16, 32x32: whole quadwords, dst 16-aligned): P(x, y) = ((n - 1 - x) left[y] + (x + 1) top[n] +
   (n - 1 - y) top[x] + (y + 1) left[n] + n) >> (log2n + 1) by rows: Acc(x) + U(x) left[y] with U = n - 1 - x, Acc
   from (x + 1) top[n] + (n - 1) top[x] + left[n] + n on by left[n] - top[x] a row (every sum below 2^15) - everything
   times 2^(7 - log2n), so the result is bits 8 .. 15 of the sum: byte 2 of its word, picked by the pack (no shift).
   The words: even lanes x (mpyhha, the high halfwords) and odd ones (mpya); left[y] splatted from the column's
   quadwords (no load in the loop) */
static __attribute__((noinline)) void ip_planar(uint8_t *dst, int ds, const uint8_t *left, const uint8_t *top, int log2n)
{
	static const qb pk_lo = { 2, 18, 6, 22, 10, 26, 14, 30, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80 };
	static const qb pk_hi = { 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 2, 18, 6, 22, 10, 26, 14, 30 };
	static const qb lsp = { 0x80, 0, 0x80, 0, 0x80, 0, 0x80, 0, 0x80, 0, 0x80, 0, 0x80, 0, 0x80, 0 };
	const int n = 1 << log2n, sh = 7 - log2n;
	const qb L0 = *(const qb *)left, L1 = *(const qb *)(left + 16);
	const qh tn = spu_splats((short)top[n]), nm1 = spu_splats((short)(n - 1)), m1 = spu_splats((short)-1);
	const qw kw = spu_splats(left[n] + n), lw = spu_splats((int)left[n]);
	const qh i0 = (qh)spu_shuffle(px_iota, px_iota, px_lo8), i1 = (qh)spu_shuffle(px_iota, px_iota, px_hi8);

	for (int x0 = 0; x0 < n; x0 += 16) {
		const qb tq = *(const qb *)(top + x0);
		const qh T0 = (qh)spu_shuffle(tq, tq, px_lo8), T1 = (qh)spu_shuffle(tq, tq, px_hi8);
		const qh X0 = spu_add(i0, spu_splats((short)(x0 + 1))), X1 = spu_add(i1, spu_splats((short)(x0 + 1)));
		const qh U0 = spu_sl(spu_sub(nm1, spu_sub(X0, spu_splats((short)1))), (unsigned)sh);
		const qh U1 = spu_sl(spu_sub(nm1, spu_sub(X1, spu_splats((short)1))), (unsigned)sh);
		qw ae0 = spu_sl(spu_mhhadd(X0, tn, spu_mhhadd(T0, nm1, kw)), (unsigned)sh);
		qw ao0 = spu_sl(spu_madd(X0, tn, spu_madd(T0, nm1, kw)), (unsigned)sh);
		qw ae1 = spu_sl(spu_mhhadd(X1, tn, spu_mhhadd(T1, nm1, kw)), (unsigned)sh);
		qw ao1 = spu_sl(spu_madd(X1, tn, spu_madd(T1, nm1, kw)), (unsigned)sh);
		const qw be0 = spu_sl(spu_mhhadd(T0, m1, lw), (unsigned)sh), bo0 = spu_sl(spu_madd(T0, m1, lw), (unsigned)sh);
		const qw be1 = spu_sl(spu_mhhadd(T1, m1, lw), (unsigned)sh), bo1 = spu_sl(spu_madd(T1, m1, lw), (unsigned)sh);
		qb ctl = lsp;
		uint8_t *d = dst + x0;

		_Pragma("GCC unroll 2")   /* (two rows a turn: their chains overlap) */
		for (int y = 0; y < n; y++, d += ds) {
			const qh ly = (qh)spu_shuffle(L0, L1, ctl);
			const qw e0 = spu_mhhadd(U0, ly, ae0), o0 = spu_madd(U0, ly, ao0);
			const qw e1 = spu_mhhadd(U1, ly, ae1), o1 = spu_madd(U1, ly, ao1);

			*(qb *)d = spu_or(spu_shuffle((qb)e0, (qb)o0, pk_lo), spu_shuffle((qb)e1, (qb)o1, pk_hi));
			ctl = (qb)spu_add((qhu)ctl, spu_splats((unsigned short)1));
			ae0 = spu_add(ae0, be0);
			ao0 = spu_add(ao0, bo0);
			ae1 = spu_add(ae1, be1);
			ao1 = spu_add(ao1, bo1);
		}
	}
}

static __attribute__((noinline)) void ip_dc(uint8_t *dst, int ds, const uint8_t *left, const uint8_t *top, int log2n, int cidx)
{
	const int n = 1 << log2n;
	/* (16x16, 32x32: top and left 16-aligned - the sums of 4 bytes by sumb, then the halfwords added up) */
	qh s = (qh)spu_sumb(*(const qb *)top, *(const qb *)left);
	int dc;

	if (n == 32)
		s = spu_add(s, (qh)spu_sumb(*(const qb *)(top + 16), *(const qb *)(left + 16)));
	s = spu_add(s, spu_rlqwbyte(s, 8));
	s = spu_add(s, spu_rlqwbyte(s, 4));
	s = spu_add(s, spu_rlqwbyte(s, 2));
	dc = (spu_extract(s, 0) + n) >> (log2n + 1);
	{
		const qb v = spu_splats((unsigned char)dc);

		if (cidx == 0 && n < 32) {
			/* (16x16 luma, every row written once: row 0 (top[x] + 3 dc + 2) >> 2 and its sample 0 (left[0] + 2 dc +
			   top[0] + 2) >> 2, column 0 below (left[y] + 3 dc + 2) >> 2) */
			static const qb m0 = { 0xFF, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 };
			const qh k = spu_splats((short)(3 * dc + 2));
			const qb tq = *(const qb *)top, lq = *(const qb *)left;
			const qb tf = spu_shuffle((qb)spu_rlmask((qhu)spu_add((qh)spu_shuffle(tq, tq, px_lo8), k), -2),
			                          (qb)spu_rlmask((qhu)spu_add((qh)spu_shuffle(tq, tq, px_hi8), k), -2), px_pack8);
			const qb lf = spu_shuffle((qb)spu_rlmask((qhu)spu_add((qh)spu_shuffle(lq, lq, px_lo8), k), -2),
			                          (qb)spu_rlmask((qhu)spu_add((qh)spu_shuffle(lq, lq, px_hi8), k), -2), px_pack8);
			qb ctl = spu_splats((unsigned char)1);
			uint8_t *d = dst + ds;

			*(qb *)dst = spu_sel(tf, spu_splats((unsigned char)((left[0] + 2 * dc + top[0] + 2) >> 2)), m0);
			for (int y = 1; y < 16; y++, d += ds) {
				*(qb *)d = spu_sel(v, spu_shuffle(lf, lf, ctl), m0);
				ctl = DBK_ADDB(ctl, 1);
			}
			return;
		}
		/* (the columns outside: the long loop inside, four rows a turn - long enough for its branch's hint) */
		for (int x = 0; x < n; x += 16) {
			uint8_t *d = dst + x;

			for (int y = 0; y < n; y += 4, d += 4 * ds) {
				*(qb *)d = v;
				*(qb *)(d + ds) = v;
				*(qb *)(d + 2 * ds) = v;
				*(qb *)(d + 3 * ds) = v;
			}
		}
	}
}

/* 16 outputs from the 32 bytes w0:w1: lane x takes bytes pa[x] and pa[x] + 1 with the fraction f[x] (halfwords:
   F0 lanes 0..7, F1 8..15): a + ((f (b - a) + 16) >> 5), which is ((32 - f) a + f b + 16) >> 5 (32 a divides out of
   the floor) */
static inline void ip_2tap(qh *r0, qh *r1, qb w0, qb w1, qb pa, qh F0, qh F1)
{
	/* (pattern bytes <= 31: + 1 without a carry between bytes) */
	const qb a = spu_shuffle(w0, w1, pa), b = spu_shuffle(w0, w1, (qb)spu_add((qhu)pa, spu_splats((unsigned short)0x0101)));
	const qh a0 = (qh)spu_shuffle(a, a, px_lo8), a1 = (qh)spu_shuffle(a, a, px_hi8);
	const qh d0 = spu_sub((qh)spu_shuffle(b, b, px_lo8), a0), d1 = spu_sub((qh)spu_shuffle(b, b, px_hi8), a1);
	const qw k16 = spu_splats(16);
	const qw e0 = spu_mhhadd(d0, F0, k16), o0 = spu_madd(d0, F0, k16);
	const qw e1 = spu_mhhadd(d1, F1, k16), o1 = spu_madd(d1, F1, k16);

	*r0 = spu_add(tr_pk(spu_rlmaska(e0, -5), spu_rlmaska(o0, -5)), a0);
	*r1 = spu_add(tr_pk(spu_rlmaska(e1, -5), spu_rlmaska(o1, -5)), a1);
}

/* the 32 bytes from s (any alignment): three aligned quadwords, two shuffles */
static inline void ip_ld32(const uint8_t *s, qb *w0, qb *w1)
{
	/* (the quadwords shifted by the offset o: shlqby / rotqmby, no pattern to build - a short chain) */
	const qb *q = (const qb *)((uintptr_t)s & ~(uintptr_t)15);
	const int o = (int)((uintptr_t)s & 15);
	const qb q0 = q[0], q1 = q[1], q2 = q[2];

	*w0 = spu_or(spu_slqwbyte(q0, o), spu_rlmaskqwbyte(q1, o - 16));
	*w1 = spu_or(spu_slqwbyte(q1, o), spu_rlmaskqwbyte(q2, o - 16));
}

/* (16 x 16 and 32 x 32: the rows' groups of 16 are aligned in the windows - stored whole) */
static __attribute__((noinline)) void ip_angular(uint8_t *dst, int ds, const uint8_t *left, const uint8_t *top, int log2n, int mode,
                                                 int cidx)
{
	const int n = 1 << log2n;
	const int angle = px_angle[mode];
	/* ref[-32 .. 2n] at rbuf[48 + k] (+ 32 bytes beyond: the 32-byte reads) */
	uint8_t rbuf[48 + 65 + 48] __attribute__((aligned(16)));
	uint8_t *const ref = rbuf + 48;
	const uint8_t *const mref = mode >= 18 ? top : left, *const sref = mode >= 18 ? left : top;

	if (!ip_ready)
		ip_init();
	/* ref[0 .. 2n] = mref[-1 .. 2n - 1] (whole quadwords); for negative angles ref[last .. -1] by the projection
	   (ip_proj: the side reference's bytes 15 + v of its quadwords before / at / after its first sample) */
	for (int i = 0; i <= (angle < 0 ? n : 2 * n); i += 16)
		*(qb *)(ref + i) = px_ldu(mref - 1 + i);
	if (angle < 0 && (n * angle) >> 5 < -1) {
		const qb *sq = (const qb *)(sref - 16);    /* (sref - 1: the corner, the last byte of its quadword) */
		const qb k31 = spu_splats((unsigned char)31);

		for (int h = 0; h < 2; h++) {
			const qb idx = *(const qb *)&ip_proj[mode - 11][16 * h];

			*(qb *)(ref - 32 + 16 * h) = spu_sel(spu_shuffle(sq[0], sq[1], idx), spu_shuffle(sq[1], sq[2], DBK_SUBB(idx, 16)),
			                                     spu_cmpgt(idx, k31));
		}
	}
	if (mode >= 18) {
		/* row y: i, f of the row; lane x: ref[x + i + 1], ref[x + i + 2] (the columns outside: the long loop
		   inside) */
		for (int x0 = 0; x0 < n; x0 += 16)
			_Pragma("GCC unroll 4")   /* (four independent rows a turn: their loads and multiplies overlap) */
			for (int y = 0; y < n; y++) {
				const int ii = ((y + 1) * angle) >> 5, f = ((y + 1) * angle) & 31;
				const qh F = spu_splats((short)f);
				qb w0, w1;
				qh r0, r1;

				ip_ld32(ref + x0 + ii + 1, &w0, &w1);
				ip_2tap(&r0, &r1, w0, w1, px_iota, F, F);
				*(qb *)(dst + y * ds + x0) = spu_shuffle((qb)r0, (qb)r1, px_pack8);
			}
	} else {
		/* the transposed process: output row y (b = y), lane x (a = x): ref[y + i(x) + 1] with f(x) */
		for (int x0 = 0; x0 < n; x0 += 16) {
			const int g = x0 >> 4, imin = ip_hmin[mode - 2][g];

			{
				const qb pa = *(const qb *)ip_hpat[mode - 2][g];
				const qh F0 = *(const qh *)ip_hf[mode - 2][g], F1 = *(const qh *)(ip_hf[mode - 2][g] + 8);

				_Pragma("GCC unroll 4")
				for (int y = 0; y < n; y++) {
					qb w0, w1;
					qh r0, r1;

					ip_ld32(ref + y + imin + 1, &w0, &w1);
					ip_2tap(&r0, &r1, w0, w1, pa, F0, F1);
					*(qb *)(dst + y * ds + x0) = spu_shuffle((qb)r0, (qb)r1, px_pack8);
				}
			}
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

/* ---- 4x4 and 8x8: 16 / n rows a vector -------------------------------------------------------------------------
   Lane l of row group g: y = g R + l / n, x = l % n (R = 16 / n rows a group). The neighbours as vectors: T = top[0 ..
   15], L = left[0 .. 15] (px_iref's aligned arrays), the corner c; the group's 16 outputs computed at once and merged
   into the R rows' quadwords (the block's rows lie inside one quadword: at byte 0, 4, 8, 12 / 0, 8).
     DC       the sums by sumb; the luma edge filters on the lanes of row 0 and column 0
     planar   the four products per lane (mpyhha / mpya on the even / odd halfwords)
     angular  ref[-8 .. 23] in two quadwords (ref[k] at byte 8 + k: the main reference's samples, for negative angles
              the side reference's projected by ip_proj); per lane t = y (vertical modes) or x (horizontal ones), its
              (t + 1) angle from a vector of the 8 multiples, i = >> 5, f = & 31; the bytes a = ref[x + i + 1] (or
              y + i + 1) and b = the next by shuffles; a + ((f (b - a) + 16) >> 5) = ((32 - f) a + f b + 16) >> 5 exactly
              (32 a divides out of the floor); the boundary filters of modes 10 and 26 (luma) on their lanes */
static const qb ips_x[2] = { { 0, 1, 2, 3, 0, 1, 2, 3, 0, 1, 2, 3, 0, 1, 2, 3 }, { 0, 1, 2, 3, 4, 5, 6, 7, 0, 1, 2, 3, 4, 5, 6, 7 } };
static const qb ips_y[2] = { { 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3 }, { 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 1, 1, 1, 1 } };

/* 16 bytes as halfwords: lanes 0-7 (lo), 8-15 (hi) */
#define IPS_LO(v) ((qh)spu_shuffle((v), (v), px_lo8))
#define IPS_HI(v) ((qh)spu_shuffle((v), (v), px_hi8))

/* the merge patterns of a group's rows (ips_pats) by [log2n - 2][o / 4][row yl]: lanes o .. o + n - 1 from byte 16 +
   yl n of the result, the others kept (8x8: o 0 or 8) */
static const qb ips_pm[2][4][4] = {
	{
		{ { 16, 17, 18, 19, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15 }, { 20, 21, 22, 23, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15 }, { 24, 25, 26, 27, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15 }, { 28, 29, 30, 31, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15 } },
		{ { 0, 1, 2, 3, 16, 17, 18, 19, 8, 9, 10, 11, 12, 13, 14, 15 }, { 0, 1, 2, 3, 20, 21, 22, 23, 8, 9, 10, 11, 12, 13, 14, 15 }, { 0, 1, 2, 3, 24, 25, 26, 27, 8, 9, 10, 11, 12, 13, 14, 15 }, { 0, 1, 2, 3, 28, 29, 30, 31, 8, 9, 10, 11, 12, 13, 14, 15 } },
		{ { 0, 1, 2, 3, 4, 5, 6, 7, 16, 17, 18, 19, 12, 13, 14, 15 }, { 0, 1, 2, 3, 4, 5, 6, 7, 20, 21, 22, 23, 12, 13, 14, 15 }, { 0, 1, 2, 3, 4, 5, 6, 7, 24, 25, 26, 27, 12, 13, 14, 15 }, { 0, 1, 2, 3, 4, 5, 6, 7, 28, 29, 30, 31, 12, 13, 14, 15 } },
		{ { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 16, 17, 18, 19 }, { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 20, 21, 22, 23 }, { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 24, 25, 26, 27 }, { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 28, 29, 30, 31 } },
	},
	{
		{ { 16, 17, 18, 19, 20, 21, 22, 23, 8, 9, 10, 11, 12, 13, 14, 15 }, { 24, 25, 26, 27, 28, 29, 30, 31, 8, 9, 10, 11, 12, 13, 14, 15 }, { 32, 33, 34, 35, 36, 37, 38, 39, 8, 9, 10, 11, 12, 13, 14, 15 }, { 40, 41, 42, 43, 44, 45, 46, 47, 8, 9, 10, 11, 12, 13, 14, 15 } },
		{ { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 }, { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 }, { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 }, { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 } },
		{ { 0, 1, 2, 3, 4, 5, 6, 7, 16, 17, 18, 19, 20, 21, 22, 23 }, { 0, 1, 2, 3, 4, 5, 6, 7, 24, 25, 26, 27, 28, 29, 30, 31 }, { 0, 1, 2, 3, 4, 5, 6, 7, 32, 33, 34, 35, 36, 37, 38, 39 }, { 0, 1, 2, 3, 4, 5, 6, 7, 40, 41, 42, 43, 44, 45, 46, 47 } },
		{ { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 }, { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 }, { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 }, { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 } },
	},
};

/* halfword lane j: byte j (lo) / 8 + j (hi) of a byte vector in both its bytes */
static const qb ips_d2l = { 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7 };
static const qb ips_d2h = { 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13, 14, 14, 15, 15 };

/* the groups of a 4x4 / 8x8 block (ip_small_v: one / four, 16 / 8 samples a row) into its rows at dst (the rows'
   quadwords loaded before the stores: a store of bytes may change anything for the compiler) */
static inline void ip_small_put(uint8_t *dst, int ds, int log2n, const qb *v)
{
	const int qs = ds >> 4;
	const unsigned o = (unsigned)((uintptr_t)dst & 15);
	qb *q = (qb *)((uintptr_t)dst & ~(uintptr_t)15);
	const qb *pm = ips_pm[log2n - 2][o >> 2];

	if (log2n == 2) {
		/* (one group: four rows of 4) */
		qb *const q1 = q + qs, *const q2 = q1 + qs, *const q3 = q2 + qs;
		const qb r0 = q[0], r1 = q1[0], r2 = q2[0], r3 = q3[0];

		q[0] = spu_shuffle(r0, v[0], pm[0]);
		q1[0] = spu_shuffle(r1, v[0], pm[1]);
		q2[0] = spu_shuffle(r2, v[0], pm[2]);
		q3[0] = spu_shuffle(r3, v[0], pm[3]);
	} else {
		/* (four groups of two rows of 8) */
		qb *const q1 = q + qs, *const q2 = q1 + qs, *const q3 = q2 + qs, *const q4 = q3 + qs, *const q5 = q4 + qs;
		qb *const q6 = q5 + qs, *const q7 = q6 + qs;
		const qb r0 = q[0], r1 = q1[0], r2 = q2[0], r3 = q3[0], r4 = q4[0], r5 = q5[0], r6 = q6[0], r7 = q7[0];

		q[0] = spu_shuffle(r0, v[0], pm[0]);
		q1[0] = spu_shuffle(r1, v[0], pm[1]);
		q2[0] = spu_shuffle(r2, v[1], pm[0]);
		q3[0] = spu_shuffle(r3, v[1], pm[1]);
		q4[0] = spu_shuffle(r4, v[2], pm[0]);
		q5[0] = spu_shuffle(r5, v[2], pm[1]);
		q6[0] = spu_shuffle(r6, v[3], pm[0]);
		q7[0] = spu_shuffle(r7, v[3], pm[1]);
	}
}

/* (the prediction functions are called, not inlined into intra_tb: each saves only the registers it uses). The
   neighbours in registers: T = top[0 .. 15] (p[x][-1]), L = left[0 .. 15] (p[-1][y]), c = p[-1][-1] (after the
   substitution and the filter); the block's groups into out (4x4: one, 8x8: four of two rows - ip_small_put stores
   them, or the residual is added first) */
static inline __attribute__((always_inline)) void ip_small_b(qb *out, qb T, qb L, int c, int log2n, int mode, int cidx)
{
	const int n = 1 << log2n, R = 16 >> log2n, ng = 1 << (2 * log2n - 4), k = log2n - 2;   /* (ng = n / R) */
	const qb X = ips_x[k];
	const qh XL = IPS_LO(X), XH = IPS_HI(X);

	if (mode == 1) {
		const qhu sb = spu_sumb(T, L);
		const int dc = (spu_extract(sb, 0) + spu_extract(sb, 1) + (n == 8 ? spu_extract(sb, 2) + spu_extract(sb, 3) : 0) + n) >>
		               (log2n + 1);
		const qb v = spu_splats((unsigned char)dc);

		for (int g = 0; g < ng; g++) {
			qb res = v;

			if (cidx == 0) {
				/* row 0: (top[x] + 3 dc + 2) >> 2, column 0: (left[y] + 3 dc + 2) >> 2, (0, 0): (left[0] + 2 dc +
				   top[0] + 2) >> 2 */
				const qb Y = DBK_ADDB(ips_y[k], g * R), Ly = spu_shuffle(L, L, Y), Tx = spu_shuffle(T, T, X);
				const qb row0 = spu_cmpeq(Y, spu_splats((unsigned char)0)), col0 = spu_cmpeq(X, spu_splats((unsigned char)0));
				const qh k3 = spu_splats((short)(3 * dc + 2)), k2 = spu_splats((short)(2 * dc + 2));
				qh e[2];

				for (int h = 0; h < 2; h++) {
					const qh lv = h ? IPS_HI(Ly) : IPS_LO(Ly), tv = h ? IPS_HI(Tx) : IPS_LO(Tx);
					const qhu r0 = (qhu)spu_shuffle(row0, row0, h ? ips_d2h : ips_d2l);
					const qhu c0 = (qhu)spu_shuffle(col0, col0, h ? ips_d2h : ips_d2l);
					const qh s = spu_sel(spu_sel(spu_add(tv, k3), spu_add(lv, k3), c0), spu_add(spu_add(lv, tv), k2),
					                     spu_and(r0, c0));

					e[h] = spu_rlmaska(s, -2);
				}
				res = spu_sel(res, spu_shuffle((qb)e[0], (qb)e[1], px_pack8), spu_or(row0, col0));
			}
			out[g] = res;
		}
		return;
	}
	if (mode == 0) {
		/* ((n - 1 - x) left[y] + (x + 1) top[n] + (n - 1 - y) top[x] + (y + 1) left[n] + n) >> (log2n + 1) */
		const qh tn = spu_splats((short)spu_extract(T, n)), ln = spu_splats((short)spu_extract(L, n));
		const qh nm1 = spu_splats((short)(n - 1)), one = spu_splats((short)1);
		const qw kn = spu_splats(n);
		const qb Tx = spu_shuffle(T, T, X);

		for (int g = 0; g < ng; g++) {
			const qb Y = DBK_ADDB(ips_y[k], g * R), Ly = spu_shuffle(L, L, Y);
			qh r[2];

			for (int h = 0; h < 2; h++) {
				const qh x = h ? XH : XL, y = h ? IPS_HI(Y) : IPS_LO(Y);
				const qh lv = h ? IPS_HI(Ly) : IPS_LO(Ly), tv = h ? IPS_HI(Tx) : IPS_LO(Tx);
				const qh u = spu_sub(nm1, x), v = spu_add(x, one), w = spu_sub(nm1, y), z = spu_add(y, one);
				qw e = spu_mhhadd(u, lv, spu_mhhadd(v, tn, spu_mhhadd(w, tv, spu_mhhadd(z, ln, kn))));
				qw od = spu_madd(u, lv, spu_madd(v, tn, spu_madd(w, tv, spu_madd(z, ln, kn))));

				r[h] = tr_pk(spu_rlmask(e, -(log2n + 1)), spu_rlmask(od, -(log2n + 1)));
			}
			out[g] = spu_shuffle((qb)r[0], (qb)r[1], px_pack8);
		}
		return;
	}
	{
		const int vert = mode >= 18, angle = px_angle[mode];
		/* ref[-8 .. 23]: r0 byte 8 + k = ref[k] (k < 8: ref[0] = c, ref[1 ..] the main reference's samples; for
		   negative angles bytes 0 .. 7 the side reference's projected), r1 byte k - 8 (k >= 8; beyond 2n + 1 unused) */
		const qb mr = vert ? T : L, sr = vert ? L : T, cq = spu_splats((unsigned char)c);
		static const qb r0pat = { 0, 0, 0, 0, 0, 0, 0, 0, 0, 16, 17, 18, 19, 20, 21, 22 };
		static const qb h8 = { 0, 0, 0, 0, 0, 0, 0, 0, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF };
		qb r0 = spu_shuffle(cq, mr, r0pat);
		const qb r1 = spu_rlqwbyte(mr, 7);
		/* (t + 1) angle for t = 0 .. 7 */
		const qh t1 = spu_add(IPS_LO(px_iota), spu_splats((short)1)), an = spu_splats((short)angle);
		const qh av = tr_pk(spu_mhhadd(t1, an, spu_splats(0)), spu_madd(t1, an, spu_splats(0)));
		const qh k31 = spu_splats((short)31), k9 = spu_splats((short)9);
		const qw w16 = spu_splats(16);

		if (!ip_ready)
			ip_init();
		if (angle < 0 && (n * angle) >> 5 < -1)
			r0 = spu_sel(spu_shuffle(cq, sr, spu_rlqwbyte(*(const qb *)&ip_proj[mode - 11][16], 8)), r0, h8);   /* (k = -8 .. -1:
			                                                     byte 15 the corner, 16 + j the side's sample j) */
		for (int g = 0; g < ng; g++) {
			const qb Y = DBK_ADDB(ips_y[k], g * R);
			qh rv[2];
			qb ia, ib, a, b;
			qh i[2], f[2];

			for (int h = 0; h < 2; h++) {
				/* the lane's t: y or x, as a halfword pattern into av (bytes 2 t, 2 t + 1) */
				const qb tl = spu_sel(X, Y, spu_splats((unsigned char)-vert)), t2 = (qb)spu_add((qhu)tl, (qhu)tl);
				const qb tp = (qb)spu_add((qhu)spu_shuffle(t2, t2, h ? ips_d2h : ips_d2l), spu_splats((unsigned short)0x0001));
				const qh vv = (qh)spu_shuffle((qb)av, (qb)av, tp);

				i[h] = spu_rlmaska(vv, -5);
				f[h] = spu_and(vv, k31);
			}
			{
				/* (the lane's base: x or y by a mask - no branch in the turn) */
				const qhu vm = spu_splats((unsigned short)-vert);
				const qh base0 = spu_sel(IPS_LO(Y), XL, vm), base1 = spu_sel(IPS_HI(Y), XH, vm);

				ia = spu_shuffle((qb)spu_add(spu_add(base0, i[0]), k9), (qb)spu_add(spu_add(base1, i[1]), k9), px_pack8);
				ib = DBK_ADDB(ia, 1);
			}
			a = spu_shuffle(r0, r1, ia);
			b = spu_shuffle(r0, r1, ib);
			for (int h = 0; h < 2; h++) {
				const qh av_ = h ? IPS_HI(a) : IPS_LO(a), d = spu_sub(h ? IPS_HI(b) : IPS_LO(b), av_);
				const qw e = spu_rlmaska(spu_mhhadd(d, f[h], w16), -5), od = spu_rlmaska(spu_madd(d, f[h], w16), -5);

				rv[h] = spu_add(tr_pk(e, od), av_);
			}
			if (cidx == 0 && (mode == 26 || mode == 10)) {
				/* mode 26: column 0 = top[0] + ((left[y] - c) >> 1); mode 10: row 0 = left[0] + ((top[x] - c) >> 1) */
				const qb sel = mode == 26 ? spu_cmpeq(X, spu_splats((unsigned char)0)) : spu_cmpeq(Y, spu_splats((unsigned char)0));
				const qb sv = mode == 26 ? spu_shuffle(L, L, Y) : spu_shuffle(T, T, X);
				const qh base = spu_splats((short)spu_extract(mode == 26 ? T : L, 0)), cc = spu_splats((short)c);

				for (int h = 0; h < 2; h++) {
					const qh e = dbk_clip1(spu_add(base, spu_rlmaska(spu_sub(h ? IPS_HI(sv) : IPS_LO(sv), cc), -1)));

					rv[h] = spu_sel(rv[h], e, (qhu)spu_shuffle(sel, sel, h ? ips_d2h : ips_d2l));
				}
			}
			out[g] = spu_shuffle((qb)rv[0], (qb)rv[1], px_pack8);
		}
	}
}

/* (one function a size: the constants of each folded, its registers its own) */
static __attribute__((noinline)) void ip_small4(qb *out, qb T, qb L, int c, int mode, int cidx)
{
	ip_small_b(out, T, L, c, 2, mode, cidx);
}

static __attribute__((noinline)) void ip_small8(qb *out, qb T, qb L, int c, int mode, int cidx)
{
	ip_small_b(out, T, L, c, 3, mode, cidx);
}

static inline void ip_small_v(qb *out, qb T, qb L, int c, int log2n, int mode, int cidx)
{
	if (log2n == 2)
		ip_small4(out, T, L, c, mode, cidx);
	else
		ip_small8(out, T, L, c, mode, cidx);
}

/* 8.4.4.2.4 - 8.4.4.2.6 into dst (row stride ds) */
static void px_ip_pred(uint8_t *dst, int ds, const px_iref *p, int log2n, int mode, int cidx)
{
	const uint8_t *const left = p->left + 1, *const top = p->top + 1;

	if (log2n <= 3) {
		qb v[4];

		ip_small_v(v, *(const qb *)(p->top + 1), *(const qb *)(p->left + 1), p->top[0], log2n, mode, cidx);
		ip_small_put(dst, ds, log2n, v);
	}
	else if (mode == 0)
		ip_planar(dst, ds, left, top, log2n);
	else if (mode == 1)
		ip_dc(dst, ds, left, top, log2n, cidx);
	else
		ip_angular(dst, ds, left, top, log2n, mode, cidx);
}

#endif
