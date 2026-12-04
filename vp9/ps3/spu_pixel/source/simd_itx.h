/* TEE VP9 SPU Test, pixel SPU: libvpx's inverse transforms with SIMD (included by main.c: on the SPU, and in the Mac
   model with TVP9_MAC_SIMD).

   The 1-D transforms (idct4/8/16/32, iadst4/8/16) come from tools/gen_itx.py (simd_itx_gen.h), eight side by side.
   Here the 2-D frame around them, as libvpx's vp9_iht*_add_c / vpx_idct32x32_1024_add_c:
     - the coefficients arrive transposed (itx_put): one vector holds column c of eight rows
     - the row pass (8 rows at a time; groups of rows without coefficients are zeros and skipped)
     - an 8x8 halfword transpose per tile
     - the column pass (8 columns at a time)
     - (x + 2^(s-1)) >> s and the clipped add into the block
   (M3.6) A 16x16 or 32x32 DCT whose inputs are zero beyond the first 4 or 8 runs the generator's kernel for those
   zeros (idct16_4/_8, idct32_4/_8, as libvpx's idct16x16_10/_38 and idct32x32_34 do): the row pass when the
   coefficients' columns are all below 4 or 8, the column pass when their rows are (a row without coefficients
   transforms to zeros). The output is the full kernel's bit for bit: only products of zeros drop out. What tells:
   the coefficients' positions or-ed together - below 4 or 8 in its row or its column bits exactly when every
   coefficient's row or column is.
   A DCT_DCT block with only its DC (eob 1) is libvpx's _1 shortcut, one value added to every pixel, as libvpx's
   decoder does it. Needs simd_mc.h (qb, qh, qw, mc_lo, mc_hi) and simd_lpf.h (lf_ih0/1, lf_iw0/1). */

static qb itx_pk;                           /* two word vectors (even lanes, odd lanes) -> their low halfwords */
static qb itx_zl, itx_zh;                   /* bytes 0..7 / 8..15 zero-extended to halfwords */
static qb itx_lo8;                          /* two halfword vectors -> their low bytes */
static qb itx_r1, itx_r3;                   /* the 4x4 transpose's rows 1 and 3 */
static qb itx_z4[4], itx_p4[4], itx_p8[2];  /* 4 / 8 pixels at a quadword offset: zero-extend, put back */
static qh itx_ct[128] __attribute__((aligned(16)));    /* the coefficients, transposed (itx_put) */
static qh itx_a[128] __attribute__((aligned(16)));
static qh itx_b[128] __attribute__((aligned(16)));

#include "simd_itx_gen.h"

static void itx_init(void)
{
	int i, x;

	for (i = 0; i < 16; i++) {
		const int j = i >> 1;               /* the halfword lane */

		((uint8_t *)&itx_pk)[i] = (uint8_t)(((j & 1) ? 16 : 0) + 4 * (j >> 1) + 2 + (i & 1));
		((uint8_t *)&itx_zl)[i] = (uint8_t)((i & 1) ? j : 0x80);
		((uint8_t *)&itx_zh)[i] = (uint8_t)((i & 1) ? 8 + j : 0x80);
		((uint8_t *)&itx_lo8)[i] = (uint8_t)(2 * i + 1);
		((uint8_t *)&itx_r1)[i] = (uint8_t)(((i & 7) < 4 ? 4 : 20) + (i & 3));
		((uint8_t *)&itx_r3)[i] = (uint8_t)(((i & 7) < 4 ? 12 : 28) + (i & 3));
	}
	for (x = 0; x < 4; x++)
		for (i = 0; i < 16; i++) {
			((uint8_t *)&itx_z4[x])[i] = (uint8_t)(i < 8 && (i & 1) ? 4 * x + (i >> 1) : 0x80);
			((uint8_t *)&itx_p4[x])[i] = (uint8_t)(i >= 4 * x && i < 4 * x + 4 ? 2 * (i - 4 * x) + 1 : 16 + i);
		}
	for (x = 0; x < 2; x++)
		for (i = 0; i < 16; i++)
			((uint8_t *)&itx_p8[x])[i] = (uint8_t)(i >= 8 * x && i < 8 * x + 8 ? 2 * (i - 8 * x) + 1 : 16 + i);
}

/* a halfword stored for the vector loads that read it: as it is on the SPU; the Mac model's stand-ins
   (mac/spu_stub/simd: vectors as the SPU's big-endian register bytes) bring their own */
#ifndef SPU_HALF_ST
#define SPU_HALF_ST(x) (x)
#endif

/* the coefficient at raster position pos of a (4 << tx_size)-square block, into the transposed layout: column c of
   rows 8g..8g+7 is vector g * n + c (lane r & 7); a 4x4 uses lanes 0..3 of vectors 0..3 (the same formula: r < 4 there,
   so g = 0 and lane r; (M3.3) no branch on the size) */
static inline __attribute__((always_inline)) void itx_put(int tx_size, uint32_t pos, int val)
{
	const int lg = tx_size + 2, n = 1 << lg, p = (int)pos & ((1 << (2 * lg)) - 1);
	const int r = p >> lg, c = p & (n - 1);

	((int16_t *)itx_ct)[((((r >> 3) << lg) + c) << 3) + (r & 7)] = (int16_t)SPU_HALF_ST(val);
}

#if !PIX_LZ
/* (M3.3) the first 8 vectors always (a 4x4 or 8x8 block's: no loop, no branch), the rest of a 16x16 or 32x32's in a loop */
static void itx_clear(int tx_size)
{
	static const uint8_t nv[4] = { 4, 8, 32, 128 };
	const qh z = spu_splats((short)0);
	int i;

	itx_ct[0] = z;
	itx_ct[1] = z;
	itx_ct[2] = z;
	itx_ct[3] = z;
	itx_ct[4] = z;
	itx_ct[5] = z;
	itx_ct[6] = z;
	itx_ct[7] = z;
	if (tx_size >= TX_16X16)
		for (i = 8; i < nv[tx_size]; i++)
			itx_ct[i] = z;
}

#define itx_unclear(tx_size, por) ((void)0)
#else
/* (agent-verwaltung, VW1) itx_ct stays zero between transform blocks (clear_local_store leaves it so): after a block's
   transform this zeroes what itx_put wrote - the first 8 vectors (a 4x4's or 8x8's all), and of a 16x16 or 32x32 the
   groups of 8 rows up to rmax and the columns up to cmax, eight vectors at a time (por: every position's row and column
   are at most its row and column bits). itx_clear is then nothing: before, a 32x32 cleared all 128 vectors */
static inline __attribute__((always_inline)) void itx_unclear(int tx_size, uint32_t por)
{
	const qh z = spu_splats((short)0);

	itx_ct[0] = z;
	itx_ct[1] = z;
	itx_ct[2] = z;
	itx_ct[3] = z;
	itx_ct[4] = z;
	itx_ct[5] = z;
	itx_ct[6] = z;
	itx_ct[7] = z;
	if (__builtin_expect(tx_size >= TX_16X16, 0)) {
		const int lg = tx_size + 2, cmax = (int)(por & ((1u << lg) - 1)), gmax = (int)(por >> lg) >> 3;
		int g, c;

		for (g = 0; g <= gmax; g++)
			for (c = g ? 0 : 8; c <= cmax; c += 8) {
				qh *const q = itx_ct + (g << lg) + c;

				q[0] = z;
				q[1] = z;
				q[2] = z;
				q[3] = z;
				q[4] = z;
				q[5] = z;
				q[6] = z;
				q[7] = z;
			}
	}
}
#define itx_clear(tx_size) ((void)(tx_size))
#endif

/* 8x8 halfwords: in[0..7] (8 rows) -> out[0..7] (8 columns) */
static void itx_tr8(const qh *in, qh *out)
{
	const qb i0 = (qb)in[0], i1 = (qb)in[1], i2 = (qb)in[2], i3 = (qb)in[3], i4 = (qb)in[4], i5 = (qb)in[5], i6 = (qb)in[6];
	const qb i7 = (qb)in[7];
	const qb a0 = spu_shuffle(i0, i1, lf_ih0), a1 = spu_shuffle(i0, i1, lf_ih1), a2 = spu_shuffle(i2, i3, lf_ih0);
	const qb a3 = spu_shuffle(i2, i3, lf_ih1), a4 = spu_shuffle(i4, i5, lf_ih0), a5 = spu_shuffle(i4, i5, lf_ih1);
	const qb a6 = spu_shuffle(i6, i7, lf_ih0), a7 = spu_shuffle(i6, i7, lf_ih1);
	const qb b0 = spu_shuffle(a0, a2, lf_iw0), b1 = spu_shuffle(a0, a2, lf_iw1), b2 = spu_shuffle(a1, a3, lf_iw0);
	const qb b3 = spu_shuffle(a1, a3, lf_iw1), b4 = spu_shuffle(a4, a6, lf_iw0), b5 = spu_shuffle(a4, a6, lf_iw1);
	const qb b6 = spu_shuffle(a5, a7, lf_iw0), b7 = spu_shuffle(a5, a7, lf_iw1);

	out[0] = (qh)spu_shuffle(b0, b4, mc_lo);
	out[1] = (qh)spu_shuffle(b0, b4, mc_hi);
	out[2] = (qh)spu_shuffle(b1, b5, mc_lo);
	out[3] = (qh)spu_shuffle(b1, b5, mc_hi);
	out[4] = (qh)spu_shuffle(b2, b6, mc_lo);
	out[5] = (qh)spu_shuffle(b2, b6, mc_hi);
	out[6] = (qh)spu_shuffle(b3, b7, mc_lo);
	out[7] = (qh)spu_shuffle(b3, b7, mc_hi);
}

/* 4x4 in lanes 0..3: in[0..3] (rows) -> out[0..3] (columns); lanes 4..7 come out as other columns, never used */
static void itx_tr4(const qh *in, qh *out)
{
	const qb a0 = spu_shuffle((qb)in[0], (qb)in[1], lf_ih0), a1 = spu_shuffle((qb)in[2], (qb)in[3], lf_ih0);

	out[0] = (qh)spu_shuffle(a0, a1, lf_iw0);
	out[1] = (qh)spu_shuffle(a0, a1, itx_r1);
	out[2] = (qh)spu_shuffle(a0, a1, lf_iw1);
	out[3] = (qh)spu_shuffle(a0, a1, itx_r3);
}

static inline __attribute__((always_inline)) qh itx_clamp(qh s)
{
	const qh c255 = spu_splats((short)255), z = spu_splats((short)0);

	s = spu_sel(s, c255, spu_cmpgt(s, c255));
	return spu_andc(s, (qh)spu_cmpgt(z, s));
}

/* (x + 2^(sh-1)) >> sh */
static inline __attribute__((always_inline)) qh itx_round(qh x, int sh)
{
	return spu_rlmaska(spu_add(x, (short)(1 << (sh - 1))), -sh);
}

/* (leaf 3.6) with PIX_DC2 itx_run is the only caller of itx_add4 and itx_add8: they stay calls of their own, as before
   (inlined, itx_run took more cycles than the calls) */
#if PIX_DC2
#define ITX_ADD_ATTR __attribute__((noinline))
#else
#define ITX_ADD_ATTR
#endif

/* 4 rows of 4 pixels (dst at 0/4/8/12 in its quadword) += v[m] (lanes 0..3, already rounded) */
static ITX_ADD_ATTR void itx_add4(const qh *v, uint8_t *dst, int stride)
{
	const int x = (int)(((uintptr_t)dst >> 2) & 3);
	uint8_t *a = (uint8_t *)((uintptr_t)dst & ~(uintptr_t)15);
	int m;

	for (m = 0; m < 4; m++, a += stride) {
		const qb d = *(qb *)a;

		*(qb *)a = spu_shuffle((qb)itx_clamp(spu_add((qh)spu_shuffle(d, d, itx_z4[x]), v[m])), d, itx_p4[x]);
	}
}

/* 8 rows of 8 pixels (dst at 0/8) += v[m] */
static ITX_ADD_ATTR void itx_add8(const qh *v, uint8_t *dst, int stride)
{
	const int x = (int)(((uintptr_t)dst >> 3) & 1);
	const qb z = x ? itx_zh : itx_zl, p = itx_p8[x];
	uint8_t *a = (uint8_t *)((uintptr_t)dst & ~(uintptr_t)15);
	int m;

	for (m = 0; m < 8; m++, a += stride) {
		const qb d = *(qb *)a;

		*(qb *)a = spu_shuffle((qb)itx_clamp(spu_add((qh)spu_shuffle(d, d, z), v[m])), d, p);
	}
}

/* one aligned quadword of pixels += lo (pixels 0..7), hi (8..15) */
static inline __attribute__((always_inline)) void itx_add16(uint8_t *a, qh lo, qh hi)
{
	const qb d = *(qb *)a;

	*(qb *)a = spu_shuffle((qb)itx_clamp(spu_add((qh)spu_shuffle(d, d, itx_zl), lo)),
	                       (qb)itx_clamp(spu_add((qh)spu_shuffle(d, d, itx_zh), hi)), itx_lo8);
}

/* (M3.6) d (16 pixels) + lo (pixels 0..7), hi (8..15), clipped; zl, zh, lo8: itx_zl, itx_zh, itx_lo8 in registers */
static inline __attribute__((always_inline)) qb itx_px(qb d, qh lo, qh hi, qb zl, qb zh, qb lo8)
{
	/* (agent-mc) the clip as mc_finish does it: the sums' low bytes (v) and high bytes (g, one shuffle more); a pixel is
	   v where g is 0 (the sum in 0..255), 255 where g > 0, 0 where g < 0 - three instructions for 16 pixels instead of
	   two clamps of four */
	const qh s0 = spu_add((qh)spu_shuffle(d, d, zl), lo), s1 = spu_add((qh)spu_shuffle(d, d, zh), hi);
	const qb hi8 = (qb)spu_sub((vec_ushort8)lo8, spu_splats((unsigned short)0x0101));   /* bytes 2i: no borrow */
	const qb v = spu_shuffle((qb)s0, (qb)s1, lo8), g = spu_shuffle((qb)s0, (qb)s1, hi8);
	const qb zero = spu_splats((unsigned char)0);

	return spu_sel(spu_cmpgt((vec_char16)g, (vec_char16)zero), v, spu_cmpeq(g, zero));
}

#if PIX_DC2
/* (leaf 3.6, M10) DCT_DCT with only the DC coefficient, libvpx's vpx_idctNxN_1_add_c: a1 added to every pixel, clipped.
   - A pixel in three steps instead of eight (zero-extend, add, two clamps, pack): with a = a1 clamped to -255..255 (the
     pixels are 0..255, so the clipped sums stay the same), clip(d + a) = clamp(d, lo, hi) + a, lo = max(0, -a),
     hi = min(255, 255 - a); that sum lies in 0..255 for every pixel, so one halfword add puts a on both bytes of a
     halfword: k = (a & 255) * 0x0101, less 0x100 for a < 0 (the low byte's carry, which a < 0 always has, there)
   - one function a size (itx_dc_tab, its call known early), no branch on the size or in a row's loop: 4x4, 8x8 and
     16x16 straight-line, 32x32 four rows a turn (itx_dc had a mispredicted branch on every 16x16 row and on every
     32x32 one's second quadword) */
typedef void itx_dc_fn(uint8_t *a, int stride, int x, qb lo, qb hi, vec_ushort8 k);

static inline __attribute__((always_inline)) qb itx_dcpx(qb d, qb lo, qb hi, vec_ushort8 k)
{
	d = spu_sel(d, lo, spu_cmpgt(lo, d));
	d = spu_sel(d, hi, spu_cmpgt(d, hi));
	return (qb)spu_add((vec_ushort8)d, k);
}

/* 4x4 / 8x8: the block's bytes of its quadwords (dst at 4x / 8x in them: a the quadword, x the place) */
static void itx_dc4(uint8_t *a, int stride, int x, qb lo, qb hi, vec_ushort8 k)
{
	const qb m = spu_maskb((unsigned short)(0xF000u >> (4 * x)));
	int r;

#pragma GCC unroll 4
	for (r = 0; r < 4; r++) {
		const qb d = *(qb *)(a + r * stride);

		*(qb *)(a + r * stride) = spu_sel(d, itx_dcpx(d, lo, hi, k), m);
	}
}

static void itx_dc8(uint8_t *a, int stride, int x, qb lo, qb hi, vec_ushort8 k)
{
	const qb m = spu_maskb((unsigned short)(0xFF00u >> (8 * x)));
	int r;

#pragma GCC unroll 8
	for (r = 0; r < 8; r++) {
		const qb d = *(qb *)(a + r * stride);

		*(qb *)(a + r * stride) = spu_sel(d, itx_dcpx(d, lo, hi, k), m);
	}
}

static void itx_dc16(uint8_t *a, int stride, int x, qb lo, qb hi, vec_ushort8 k)
{
	int r;

	(void)x;
#pragma GCC unroll 16
	for (r = 0; r < 16; r++)
		*(qb *)(a + r * stride) = itx_dcpx(*(qb *)(a + r * stride), lo, hi, k);
}

static void itx_dc32(uint8_t *a, int stride, int x, qb lo, qb hi, vec_ushort8 k)
{
	int r, j;

	(void)x;
	for (r = 0; r < 32; r += 4, a += 4 * stride) {
#pragma GCC unroll 4
		for (j = 0; j < 4; j++) {
			*(qb *)(a + j * stride) = itx_dcpx(*(qb *)(a + j * stride), lo, hi, k);
			*(qb *)(a + j * stride + 16) = itx_dcpx(*(qb *)(a + j * stride + 16), lo, hi, k);
		}
	}
}

static itx_dc_fn *const itx_dc_tab[4] = { itx_dc4, itx_dc8, itx_dc16, itx_dc32 };

static PIX_KEEP_CALL void itx_dc(int tx_size, int dc, uint8_t *dst, int stride)
{
	itx_dc_fn *const f = itx_dc_tab[tx_size & 3];
	const int ge8 = (tx_size + 3) >> 2, ge16 = (tx_size + 2) >> 2;   /* (tx_size >= TX_8X8, >= TX_16X16: shifts, not compares -
	                                                                  GCC made a branch of those) */
	const int sh = 4 + ge8 + ge16, lg = 2 + ge8;   /* (lg: 4x4 at 4-byte steps in its quadword, else 8) */
	int out = (int16_t)(((int)(int16_t)dc * 11585 + 8192) >> 14), a, t;

	out = (int16_t)((out * 11585 + 8192) >> 14);
	a = (short)((out + (1 << (sh - 1))) >> sh);
	t = a + ((255 - a) & -(a > 255));       /* (masks, not branches: clamped to -255..255) */
	a = t + ((-255 - t) & -(t < -255));
	f((uint8_t *)((uintptr_t)dst & ~(uintptr_t)15), stride, (int)(((uintptr_t)dst >> lg) & ((16 >> lg) - 1)),
	  spu_splats((unsigned char)((-a) & (a >> 31))), spu_splats((unsigned char)(255 - (a & ~(a >> 31)))),
	  spu_splats((unsigned short)(((uint32_t)(a & 255) * 0x0101u - ((uint32_t)(a >> 31) & 0x100u)) & 0xFFFFu)));
}
#else
/* DCT_DCT with only the DC coefficient: libvpx's vpx_idctNxN_1_add_c */
static PIX_KEEP_CALL void itx_dc(int tx_size, int dc, uint8_t *dst, int stride)
{
	const int sh = tx_size == TX_4X4 ? 4 : tx_size == TX_8X8 ? 5 : 6, n = 4 << tx_size;
	int out = (int16_t)(((int)(int16_t)dc * 11585 + 8192) >> 14);
	qh v, w[8];
	int m;

	out = (int16_t)((out * 11585 + 8192) >> 14);
	v = spu_splats((short)((out + (1 << (sh - 1))) >> sh));
	for (m = 0; m < 8; m++)
		w[m] = v;
	if (tx_size == TX_4X4) {
		itx_add4(w, dst, stride);
	} else if (tx_size == TX_8X8) {
		itx_add8(w, dst, stride);
	} else {
		for (m = 0; m < n; m++, dst += stride) {
			itx_add16(dst, v, v);
			if (n == 32)
				itx_add16(dst + 16, v, v);
		}
	}
}
#endif

typedef void (*itx_fn)(const qh *, qh *);

/* (M3.6) the 1-D DCT for inputs 0..m that may be nonzero (m: the inputs' indexes or-ed, exact below 4 and 8): the kernel
   for zeros beyond the first 4 or 8, or the full one */
static inline __attribute__((always_inline)) itx_fn itx_dct16_for(int m)
{
	return m < 4 ? itx_idct16_4 : m < 8 ? itx_idct16_8 : itx_idct16;
}

static inline __attribute__((always_inline)) itx_fn itx_dct32_for(int m)
{
	return m < 4 ? itx_idct32_4 : m < 8 ? itx_idct32_8 : itx_idct32;
}

#if PIX_P1
/* (leaf 3.8, P1) itx_run (below) without the branches it took for nearly every block (forest's key frame: five of 18
   cycles an 8x8 block, about ten a 16x16 one): the sizes in the order of their counts (8x8, 16x16, 4x4, 32x32: the
   switch's compares sent 8x8 and 16x16 off the straight way), the 1-D kernels by tables (16x16: the DCT's kernel by
   its zeros as itx_dct16_for, the ADST at 3 - masks, not ?:), the transposes between two kernel calls inlined (a call
   right behind the return of another has no room for its hint), the loops over the rows unrolled. The same kernels on
   the same values in the same order: bit for bit itx_run. 32x32 as there. (No function's address taken: bau.mjs counts
   an indirect call as one into every such function - the kernels' calls here would have made a recursion of it) */
#define ITX_RUN_P1 static inline __attribute__((always_inline))

/* itx_tr8, inlined */
static inline __attribute__((always_inline)) void itx_tr8i(const qh *in, qh *out)
{
	const qb i0 = (qb)in[0], i1 = (qb)in[1], i2 = (qb)in[2], i3 = (qb)in[3], i4 = (qb)in[4], i5 = (qb)in[5], i6 = (qb)in[6];
	const qb i7 = (qb)in[7];
	const qb a0 = spu_shuffle(i0, i1, lf_ih0), a1 = spu_shuffle(i0, i1, lf_ih1), a2 = spu_shuffle(i2, i3, lf_ih0);
	const qb a3 = spu_shuffle(i2, i3, lf_ih1), a4 = spu_shuffle(i4, i5, lf_ih0), a5 = spu_shuffle(i4, i5, lf_ih1);
	const qb a6 = spu_shuffle(i6, i7, lf_ih0), a7 = spu_shuffle(i6, i7, lf_ih1);
	const qb b0 = spu_shuffle(a0, a2, lf_iw0), b1 = spu_shuffle(a0, a2, lf_iw1), b2 = spu_shuffle(a1, a3, lf_iw0);
	const qb b3 = spu_shuffle(a1, a3, lf_iw1), b4 = spu_shuffle(a4, a6, lf_iw0), b5 = spu_shuffle(a4, a6, lf_iw1);
	const qb b6 = spu_shuffle(a5, a7, lf_iw0), b7 = spu_shuffle(a5, a7, lf_iw1);

	out[0] = (qh)spu_shuffle(b0, b4, mc_lo);
	out[1] = (qh)spu_shuffle(b0, b4, mc_hi);
	out[2] = (qh)spu_shuffle(b1, b5, mc_lo);
	out[3] = (qh)spu_shuffle(b1, b5, mc_hi);
	out[4] = (qh)spu_shuffle(b2, b6, mc_lo);
	out[5] = (qh)spu_shuffle(b2, b6, mc_hi);
	out[6] = (qh)spu_shuffle(b3, b7, mc_lo);
	out[7] = (qh)spu_shuffle(b3, b7, mc_hi);
}

static itx_fn const itx_k4[2] = { itx_idct4, itx_iadst4 }, itx_k8[2] = { itx_idct8, itx_iadst8 };
static itx_fn const itx_k16[4] = { itx_idct16_4, itx_idct16_8, itx_idct16, itx_iadst16 };

ITX_RUN_P1 void itx_run4(int tx_type, uint32_t por, uint8_t *dst, int stride)
{
	qh *ct = itx_ct, *a = itx_a, *b = itx_b;
	const itx_fn rows = itx_k4[(tx_type >> 1) & 1], cols = itx_k4[tx_type & 1];
	int m;

	(void)por;
	rows(ct, a);
	itx_tr4(a, b);
	cols(b, a);
#pragma GCC unroll 4
	for (m = 0; m < 4; m++)
		a[m] = itx_round(a[m], 4);
	itx_add4(a, dst, stride);
}

ITX_RUN_P1 void itx_run8(int tx_type, uint32_t por, uint8_t *dst, int stride)
{
	qh *ct = itx_ct, *a = itx_a, *b = itx_b;
	const itx_fn rows = itx_k8[(tx_type >> 1) & 1], cols = itx_k8[tx_type & 1];
	int m;

	(void)por;
	rows(ct, a);
	itx_tr8i(a, b);
	cols(b, a);
#pragma GCC unroll 8
	for (m = 0; m < 8; m++)
		a[m] = itx_round(a[m], 5);
	itx_add8(a, dst, stride);
}

ITX_RUN_P1 void itx_run16(int tx_type, uint32_t por, uint8_t *dst, int stride)
{
	qh *ct = itx_ct, *a = itx_a, *b = itx_b;
	const qh z = spu_splats((short)0);
	const int rmax = (int)(por >> 4), cmax = (int)(por & 15);
	const qb zl = itx_zl, zh = itx_zh, lo8 = itx_lo8;
	/* (itx_dct16_for(m): below 4 -> 0, below 8 -> 1, else 2 - the signs of 3 - m and 7 - m; the ADST: 3) */
	const uint32_t ar = -(uint32_t)((tx_type >> 1) & 1), ac = -(uint32_t)(tx_type & 1);
	const uint32_t ir = ((uint32_t)(3 - cmax) >> 31) + ((uint32_t)(7 - cmax) >> 31), ic = ((uint32_t)(3 - rmax) >> 31) + ((uint32_t)(7 - rmax) >> 31);
	const itx_fn rows = itx_k16[(ir & ~ar) | (3 & ar)], cols = itx_k16[(ic & ~ac) | (3 & ac)];
	int m;

	/* a[16g + k]: column k of rows 8g..8g+7; b[16h + r]: row r, columns 8h..8h+7 */
	rows(ct, a);
	itx_tr8i(a, b);
	itx_tr8i(a + 8, b + 16);
	if (rmax >= 8) {
		rows(ct + 16, a + 16);
		itx_tr8i(a + 16, b + 8);
		itx_tr8i(a + 24, b + 24);
	} else if (tx_type & 1) {               /* rows 8..15 are zeros: iadst16 reads them (the DCT's kernel for them does not) */
#pragma GCC unroll 8
		for (m = 0; m < 8; m++) {
			b[8 + m] = z;
			b[24 + m] = z;
		}
	}
	cols(b, a);
	cols(b + 16, a + 16);
#pragma GCC unroll 8
	for (m = 0; m < 16; m += 2, dst += 2 * stride) {
		const qb d0 = *(qb *)dst, d1 = *(qb *)(dst + stride);
		const qh v0 = itx_round(a[m], 6), v1 = itx_round(a[16 + m], 6), w0 = itx_round(a[m + 1], 6), w1 = itx_round(a[17 + m], 6);

		*(qb *)dst = itx_px(d0, v0, v1, zl, zh, lo8);
		*(qb *)(dst + stride) = itx_px(d1, w0, w1, zl, zh, lo8);
	}
}

ITX_RUN_P1 void itx_run32(int tx_type, uint32_t por, uint8_t *dst, int stride)
{
	qh *ct = itx_ct, *a = itx_a, *b = itx_b;
	const qh z = spu_splats((short)0);
	const int rmax = (int)(por >> 5), cmax = (int)(por & 31);
	const qb zl = itx_zl, zh = itx_zh, lo8 = itx_lo8;
	const itx_fn rows = itx_dct32_for(cmax), cols = itx_dct32_for(rmax);
	int g, h, m;

	(void)tx_type;                          /* (32x32: DCT_DCT only) */
	rows(ct, a);
	for (h = 0; h < 4; h++)
		itx_tr8(a + 8 * h, b + 32 * h);
	if (rmax >= 8)                          /* the full kernel: the other groups of rows (zeros above rmax) */
		for (g = 1; g < 4; g++) {
			if (g * 8 > rmax) {
				for (h = 0; h < 4; h++)
					for (m = 0; m < 8; m++)
						b[32 * h + 8 * g + m] = z;
				continue;
			}
			rows(ct + 32 * g, a + 32 * g);
			for (h = 0; h < 4; h++)
				itx_tr8(a + 32 * g + 8 * h, b + 32 * h + 8 * g);
		}
	for (h = 0; h < 4; h++)
		cols(b + 32 * h, a + 32 * h);
	for (m = 0; m < 32; m += 2, dst += 2 * stride) {   /* (M3.6) two rows a loop, four chains (as for 16x16) */
		uint8_t *const e = dst + stride;
		const qb d0 = *(qb *)dst, d1 = *(qb *)(dst + 16), d2 = *(qb *)e, d3 = *(qb *)(e + 16);
		const qh v0 = itx_round(a[m], 6), v1 = itx_round(a[32 + m], 6), v2 = itx_round(a[64 + m], 6), v3 = itx_round(a[96 + m], 6);
		const qh w0 = itx_round(a[m + 1], 6), w1 = itx_round(a[33 + m], 6), w2 = itx_round(a[65 + m], 6);
		const qh w3 = itx_round(a[97 + m], 6);

		*(qb *)dst = itx_px(d0, v0, v1, zl, zh, lo8);
		*(qb *)(dst + 16) = itx_px(d1, v2, v3, zl, zh, lo8);
		*(qb *)e = itx_px(d2, w0, w1, zl, zh, lo8);
		*(qb *)(e + 16) = itx_px(d3, w2, w3, zl, zh, lo8);
	}
}

static PIX_KEEP_CALL void itx_run(int tx_size, int tx_type, uint32_t por, uint8_t *dst, int stride)
{
	if (__builtin_expect(tx_size == TX_8X8, 1))
		itx_run8(tx_type, por, dst, stride);
	else if (__builtin_expect(tx_size == TX_16X16, 1))
		itx_run16(tx_type, por, dst, stride);
	else if (tx_size == TX_4X4)
		itx_run4(tx_type, por, dst, stride);
	else
		itx_run32(tx_type, por, dst, stride);
}
#undef ITX_RUN_P1
#else
/* the transform of the coefficients in itx_ct, added into dst. por: their positions (raster: row << (tx_size + 2) |
   column) or-ed together - its row bits rmax are at least the largest row (the groups of 8 rows up to rmax >> 3 are
   transformed, those above are zeros), its column bits cmax at least the largest column; both are below 4 or 8 exactly
   when all the rows or columns are (M3.6) */
static PIX_KEEP_CALL void itx_run(int tx_size, int tx_type, uint32_t por, uint8_t *dst, int stride)
{
	qh *ct = itx_ct, *a = itx_a, *b = itx_b;
	const qh z = spu_splats((short)0);
	int g, h, m;

	switch (tx_size) {
	case TX_4X4:
		(tx_type & 2 ? itx_iadst4 : itx_idct4)(ct, a);
		itx_tr4(a, b);
		(tx_type & 1 ? itx_iadst4 : itx_idct4)(b, a);
		for (m = 0; m < 4; m++)
			a[m] = itx_round(a[m], 4);
		itx_add4(a, dst, stride);
		break;
	case TX_8X8:
		(tx_type & 2 ? itx_iadst8 : itx_idct8)(ct, a);
		itx_tr8(a, b);
		(tx_type & 1 ? itx_iadst8 : itx_idct8)(b, a);
		for (m = 0; m < 8; m++)
			a[m] = itx_round(a[m], 5);
		itx_add8(a, dst, stride);
		break;
	case TX_16X16: {
		const int rmax = (int)(por >> 4), cmax = (int)(por & 15);
		const qb zl = itx_zl, zh = itx_zh, lo8 = itx_lo8;
		/* the row pass's inputs are a row's columns, the column pass's are the rows (M3.6: a DCT's kernel by its zeros) */
		const itx_fn rows = tx_type & 2 ? itx_iadst16 : itx_dct16_for(cmax), cols = tx_type & 1 ? itx_iadst16 : itx_dct16_for(rmax);

		/* a[16g + k]: column k of rows 8g..8g+7; b[16h + r]: row r, columns 8h..8h+7 */
		rows(ct, a);
		itx_tr8(a, b);
		itx_tr8(a + 8, b + 16);
		if (rmax >= 8) {
			rows(ct + 16, a + 16);
			itx_tr8(a + 16, b + 8);
			itx_tr8(a + 24, b + 24);
		} else if (tx_type & 1) {           /* rows 8..15 are zeros: iadst16 reads them (the DCT's kernel for them does not) */
			for (m = 0; m < 8; m++) {
				b[8 + m] = z;
				b[24 + m] = z;
			}
		}
		cols(b, a);
		cols(b + 16, a + 16);
		/* (M3.6) two rows a loop, both loaded before either is stored: two chains side by side (the compiler cannot tell
		   the pixels from the transform's buffers - one row a loop waited for each row's store) */
		for (m = 0; m < 16; m += 2, dst += 2 * stride) {
			const qb d0 = *(qb *)dst, d1 = *(qb *)(dst + stride);
			const qh v0 = itx_round(a[m], 6), v1 = itx_round(a[16 + m], 6), w0 = itx_round(a[m + 1], 6), w1 = itx_round(a[17 + m], 6);

			*(qb *)dst = itx_px(d0, v0, v1, zl, zh, lo8);
			*(qb *)(dst + stride) = itx_px(d1, w0, w1, zl, zh, lo8);
		}
		break;
	}
	default: {
		const int rmax = (int)(por >> 5), cmax = (int)(por & 31);
		const qb zl = itx_zl, zh = itx_zh, lo8 = itx_lo8;
		const itx_fn rows = itx_dct32_for(cmax), cols = itx_dct32_for(rmax);

		rows(ct, a);
		for (h = 0; h < 4; h++)
			itx_tr8(a + 8 * h, b + 32 * h);
		if (rmax >= 8)                      /* the full kernel: the other groups of rows (zeros above rmax) */
			for (g = 1; g < 4; g++) {
				if (g * 8 > rmax) {
					for (h = 0; h < 4; h++)
						for (m = 0; m < 8; m++)
							b[32 * h + 8 * g + m] = z;
					continue;
				}
				rows(ct + 32 * g, a + 32 * g);
				for (h = 0; h < 4; h++)
					itx_tr8(a + 32 * g + 8 * h, b + 32 * h + 8 * g);
			}
		for (h = 0; h < 4; h++)
			cols(b + 32 * h, a + 32 * h);
		for (m = 0; m < 32; m += 2, dst += 2 * stride) {   /* (M3.6) two rows a loop, four chains (as for 16x16) */
			uint8_t *const e = dst + stride;
			const qb d0 = *(qb *)dst, d1 = *(qb *)(dst + 16), d2 = *(qb *)e, d3 = *(qb *)(e + 16);
			const qh v0 = itx_round(a[m], 6), v1 = itx_round(a[32 + m], 6), v2 = itx_round(a[64 + m], 6), v3 = itx_round(a[96 + m], 6);
			const qh w0 = itx_round(a[m + 1], 6), w1 = itx_round(a[33 + m], 6), w2 = itx_round(a[65 + m], 6);
			const qh w3 = itx_round(a[97 + m], 6);

			*(qb *)dst = itx_px(d0, v0, v1, zl, zh, lo8);
			*(qb *)(dst + 16) = itx_px(d1, v2, v3, zl, zh, lo8);
			*(qb *)e = itx_px(d2, w0, w1, zl, zh, lo8);
			*(qb *)(e + 16) = itx_px(d3, w2, w3, zl, zh, lo8);
		}
		break;
	}
	}
}
#endif
