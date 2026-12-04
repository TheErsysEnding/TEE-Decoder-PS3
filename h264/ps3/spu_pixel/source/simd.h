/* SIMD versions of the pixel kernels (SPU). Each gives exactly the bytes of its plain C reference in
   common/recon_kernels.h; the self-test (selftest.h) compares them on random input and the test streams
   compare whole pictures with ffmpeg.

   Conventions: 16 samples per quadword; halfword lanes for the 6-tap filters (every intermediate of b, h
   fits 16 bits), word lanes where products need more (j, chroma, weights). The SPU has no byte add and no
   halfword multiply, so multiplies go through mpy/mpyhh (odd/even halfwords -> words). */
#ifndef SIMD_H
#define SIMD_H

#include <spu_intrinsics.h>
#include <stdint.h>

typedef vec_uchar16 vu8;
typedef vec_short8 vs16;
typedef vec_ushort8 vu16;
typedef vec_int4 vs32;
typedef vec_uint4 vu32;

#define SI static inline __attribute__((always_inline))

/* ---- shuffle patterns -------------------------------------------------------------------------------- */

/* bytes k..k+7 of (a, b), zero-extended to 8 halfwords */
SI vu8 pat_u16(int k)
{
	static const vu8 base = { 0x80, 0, 0x80, 1, 0x80, 2, 0x80, 3, 0x80, 4, 0x80, 5, 0x80, 6, 0x80, 7 };

	return (vu8)spu_add((vu16)base, spu_splats((unsigned short)k));
}

/* bytes k..k+15 of (a, b) */
SI vu8 pat_u8(int k)
{
	static const vu8 base = { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15 };

	return (vu8)spu_add((vu16)base, spu_splats((unsigned short)(k * 0x0101)));
}

/* the low bytes of the halfwords of (a, b): 16 bytes */
static const vu8 PACK16 = { 1, 3, 5, 7, 9, 11, 13, 15, 17, 19, 21, 23, 25, 27, 29, 31 };

SI vu8 pack16(vs16 a, vs16 b)
{
	return spu_shuffle((vu8)a, (vu8)b, PACK16);
}

/* clip to 0..255 (the value then sits in the low byte) */
SI vs16 clip255(vs16 v)
{
	v = spu_sel(v, spu_splats((short)255), spu_cmpgt(v, 255));
	return spu_and(v, (vs16)spu_cmpgt(v, -1));
}

/* ---- luma motion compensation (rk_mc_luma) ---------------------------------------------------------- */

SI vs16 tap6v(vs16 a, vs16 b, vs16 c, vs16 d, vs16 e, vs16 f)
{
	vs16 s05 = spu_add(a, f), s14 = spu_add(b, e), s23 = spu_add(c, d);
	vs16 u = spu_sub(spu_sl(s23, 2), s14);           /* 4 s23 - s14 */

	return spu_add(s05, spu_add(spu_sl(u, 2), u));    /* s05 + 20 s23 - 5 s14 */
}

/* horizontal 6-tap (B1, unrounded) of one row for 8 columns: taps from (q[0], q[1]) through P[0..5] */
SI vs16 b1_row(const vu8 *q, const vu8 *P)
{
	vu8 qa = q[0], qb = q[1];

	return tap6v((vs16)spu_shuffle(qa, qb, P[0]), (vs16)spu_shuffle(qa, qb, P[1]), (vs16)spu_shuffle(qa, qb, P[2]),
	             (vs16)spu_shuffle(qa, qb, P[3]), (vs16)spu_shuffle(qa, qb, P[4]), (vs16)spu_shuffle(qa, qb, P[5]));
}

/* clip1((v + 16) >> 5) */
SI vs16 rnd5(vs16 v)
{
	return clip255(spu_rlmaska(spu_add(v, 16), -5));
}

/* the centre sample: clip1((6-tap over six B1 rows + 512) >> 10), in words */
SI vs16 jtap(vs16 a, vs16 b, vs16 c, vs16 d, vs16 e, vs16 f)
{
	static const vu8 inter = { 2, 3, 18, 19, 6, 7, 22, 23, 10, 11, 26, 27, 14, 15, 30, 31 };
	const vs16 k20 = spu_splats((short)20), km5 = spu_splats((short)-5), k1 = spu_splats((short)1);
	const vs32 c512 = spu_splats(512);
	vs16 s05 = spu_add(a, f), s14 = spu_add(b, e), s23 = spu_add(c, d);
	vs32 lo = spu_madd(s05, k1, spu_madd(s14, km5, spu_madd(s23, k20, c512)));          /* odd lanes */
	vs32 hi = spu_mhhadd(s05, k1, spu_mhhadd(s14, km5, spu_mhhadd(s23, k20, c512)));    /* even lanes */

	lo = spu_rlmaska(lo, -10);
	hi = spu_rlmaska(hi, -10);
	return clip255((vs16)spu_shuffle((vu8)hi, (vu8)lo, inter));
}

/* rk_mc_luma: dst 16-byte aligned rows (ds a multiple of 16), w 4/8/16, h 4/8/16; src = region top-left (2
   left of and above the block), any alignment, ss a multiple of 16. Writes whole quadwords per row.

   Rows go in groups of 4 with no branch inside a group: the SPU executes in order, so only independent
   rows side by side hide the latencies (a lone row of the 6-tap is a chain of ~30 cycles). Both 8-column
   halves are always computed; for w <= 8 the second half repeats the first (as the reference's bytes do
   beyond w), which costs some work on narrow blocks but no branch per row. Quarter positions without an
   average use avgb(v, v) = v instead of a branch. */
#define MC_GROUP4(y0, body)                \
	do {                                   \
		int k_;                            \
		_Pragma("GCC unroll 4")            \
		for (k_ = (y0); k_ < (y0) + 4; k_++) \
			body(k_);                      \
	} while (0)

static void simd_mc_luma(uint8_t *dst, int ds, const uint8_t *src, int ss, int w, int h, int fx, int fy)
{
	const int o = (int)((uintptr_t)src & 15), nh = w > 8 ? 2 : 1;
	const uint8_t *base = src - o;
	vu8 PB[2][6], PC[2];
	int kb[2], kc[2], y, r, hf, t;
	vs16 R[21][2], B[21][2];

#define ROW(r) ((const vu8 *)(base + (r) * ss))
	if (fx == 0 && fy == 0) {               /* the integer samples */
		const int s = o + 2;
		const vu8 P = pat_u8(s & 15);

#define FULL_ROW(k) do { const vu8 *q_ = ROW((k) + 2) + (s >> 4); *(vu8 *)(dst + (k) * ds) = spu_shuffle(q_[0], q_[1], P); } while (0)
		for (y = 0; y < h; y += 4)
			MC_GROUP4(y, FULL_ROW);
#undef FULL_ROW
		return;
	}
	_Pragma("GCC unroll 2")
	for (hf = 0; hf < 2; hf++) {            /* B1 taps of the 8 columns of each half (w <= 8: twice the first) */
		const int s = o + 8 * (hf < nh ? hf : 0);

		kb[hf] = s >> 4;
		_Pragma("GCC unroll 6")
		for (t = 0; t < 6; t++)
			PB[hf][t] = pat_u16((s & 15) + t);
	}
	if (fy == 0) {                          /* b; quarter positions average with G or G one right */
		const int s = o + 2 + (fx == 3);
		const vu8 PG = pat_u8(s & 15), same = (vu8)spu_splats(fx == 2 ? -1 : 0);

#define B_ROW(k)                                                                                    \
	do {                                                                                            \
		const vu8 *q_ = ROW((k) + 2);                                                               \
		vu8 v_ = pack16(rnd5(b1_row(q_ + kb[0], PB[0])), rnd5(b1_row(q_ + kb[1], PB[1])));          \
		*(vu8 *)(dst + (k) * ds) = spu_avg(v_, spu_sel(spu_shuffle(q_[s >> 4], q_[(s >> 4) + 1], PG), v_, same)); \
	} while (0)
		for (y = 0; y < h; y += 4)
			MC_GROUP4(y, B_ROW);
#undef B_ROW
		return;
	}
	/* the columns of the vertical filter: G (dx 0) or one right (dx 1), zero-extended */
	{
		const int dx = fx == 2 ? -1 : fx == 3 ? 1 : 0;      /* j, alone or with b / s, needs no vertical integer filter */

		if (dx >= 0) {
			_Pragma("GCC unroll 2")
			for (hf = 0; hf < 2; hf++) {
				const int s = o + 2 + dx + 8 * (hf < nh ? hf : 0);

				kc[hf] = s >> 4;
				PC[hf] = pat_u16(s & 15);
			}
#define R_ROW(k)                                                                                    \
	do {                                                                                            \
		const vu8 *q0_ = ROW(k) + kc[0], *q1_ = ROW(k) + kc[1];                                     \
		R[k][0] = (vs16)spu_shuffle(q0_[0], q0_[1], PC[0]);                                         \
		R[k][1] = (vs16)spu_shuffle(q1_[0], q1_[1], PC[1]);                                         \
	} while (0)
			for (r = 0; r < h + 4; r += 4)
				MC_GROUP4(r, R_ROW);
			R_ROW(h + 4);
#undef R_ROW
		}
	}
#define H_PAIR(y) pack16(rnd5(tap6v(R[y][0], R[(y) + 1][0], R[(y) + 2][0], R[(y) + 3][0], R[(y) + 4][0], R[(y) + 5][0])), \
                         rnd5(tap6v(R[y][1], R[(y) + 1][1], R[(y) + 2][1], R[(y) + 3][1], R[(y) + 4][1], R[(y) + 5][1])))
	if (fx == 0) {                          /* h; quarter positions average with G or G one down */
		const int gy = 2 + (fy == 3);
		const vu8 same = (vu8)spu_splats(fy == 2 ? -1 : 0);

#define HQ_ROW(k)                                                                                   \
	do {                                                                                            \
		vu8 v_ = H_PAIR(k);                                                                         \
		*(vu8 *)(dst + (k) * ds) = spu_avg(v_, spu_sel(pack16(R[(k) + gy][0], R[(k) + gy][1]), v_, same)); \
	} while (0)
		for (y = 0; y < h; y += 4)
			MC_GROUP4(y, HQ_ROW);
#undef HQ_ROW
		return;
	}
	if (fx != 2 && fy != 2) {               /* diagonal quarters: b (or s one down) with h (or m one right) */
		const int by = fy == 3 ? 3 : 2;

#define D_ROW(k)                                                                                    \
	do {                                                                                            \
		const vu8 *q_ = ROW((k) + by);                                                              \
		*(vu8 *)(dst + (k) * ds) = spu_avg(pack16(rnd5(b1_row(q_ + kb[0], PB[0])), rnd5(b1_row(q_ + kb[1], PB[1]))), H_PAIR(k)); \
	} while (0)
		for (y = 0; y < h; y += 4)
			MC_GROUP4(y, D_ROW);
#undef D_ROW
		return;
	}
	/* j, alone or with b / s (fx 2) or with h / m (fy 2) */
#define BB_ROW(k)                                                                                   \
	do {                                                                                            \
		B[k][0] = b1_row(ROW(k) + kb[0], PB[0]);                                                    \
		B[k][1] = b1_row(ROW(k) + kb[1], PB[1]);                                                    \
	} while (0)
	for (r = 0; r < h + 4; r += 4)
		MC_GROUP4(r, BB_ROW);
	BB_ROW(h + 4);
#undef BB_ROW
#define J_PAIR(y) pack16(jtap(B[y][0], B[(y) + 1][0], B[(y) + 2][0], B[(y) + 3][0], B[(y) + 4][0], B[(y) + 5][0]), \
                         jtap(B[y][1], B[(y) + 1][1], B[(y) + 2][1], B[(y) + 3][1], B[(y) + 4][1], B[(y) + 5][1]))
	if (fx == 2 && fy == 2) {
#define J_ROW(k) (*(vu8 *)(dst + (k) * ds) = J_PAIR(k))
		for (y = 0; y < h; y += 4)
			MC_GROUP4(y, J_ROW);
#undef J_ROW
	} else if (fx == 2) {                   /* with b one row: G row 2 or 3 */
		const int gy = 2 + (fy == 3);

#define JB_ROW(k) (*(vu8 *)(dst + (k) * ds) = spu_avg(J_PAIR(k), pack16(rnd5(B[(k) + gy][0]), rnd5(B[(k) + gy][1]))))
		for (y = 0; y < h; y += 4)
			MC_GROUP4(y, JB_ROW);
#undef JB_ROW
	} else {                                /* with h: column G or one right */
#define JH_ROW(k) (*(vu8 *)(dst + (k) * ds) = spu_avg(J_PAIR(k), H_PAIR(k)))
		for (y = 0; y < h; y += 4)
			MC_GROUP4(y, JH_ROW);
#undef JH_ROW
	}
#undef J_PAIR
#undef H_PAIR
#undef ROW
}

/* ---- chroma motion compensation (rk_mc_chroma) ------------------------------------------------------- */

/* pairs (s[x + i] high, s[x + i + 1] low) per word, i = 0..3, from byte k of (a, b) */
SI vu8 pat_pair(int k)
{
	static const vu8 base = { 0x80, 0, 0x80, 1, 0x80, 1, 0x80, 2, 0x80, 2, 0x80, 3, 0x80, 3, 0x80, 4 };

	return (vu8)spu_add((vu16)base, spu_splats((unsigned short)k));
}

/* rk_mc_chroma: dst 16-byte aligned rows, w 2/4/8, h 2/4/8; src = the block's integer position, any alignment.
   Rows in pairs; columns 4..7 are always computed (for w <= 4 they lie beyond the block, from the same two
   source quadwords). */
static void simd_mc_chroma(uint8_t *dst, int ds, const uint8_t *src, int ss, int w, int h, int fx, int fy)
{
	static const vu8 packw = { 3, 7, 11, 15, 19, 23, 27, 31, 3, 7, 11, 15, 19, 23, 27, 31 };
	const int o = (int)((uintptr_t)src & 15);
	const uint8_t *base = src - o;
	const vs16 k1 = (vs16)spu_splats((int)(((8 - fx) * (8 - fy) << 16) | (fx * (8 - fy))));
	const vs16 k2 = (vs16)spu_splats((int)(((8 - fx) * fy << 16) | (fx * fy)));
	const vs32 c32 = spu_splats(32);
	const vu8 P0 = pat_pair(o), P1 = pat_pair(o + 4);
	vs16 a0[9], a1[9];
	int y, k;

	(void)w;
	if (fx == 0 && fy == 0) {
		const vu8 P = pat_u8(o);

		for (y = 0; y < h; y += 2) {
			_Pragma("GCC unroll 2")
			for (k = y; k < y + 2; k++) {
				const vu8 *q = (const vu8 *)(base + k * ss);

				*(vu8 *)(dst + k * ds) = spu_shuffle(q[0], q[1], P);
			}
		}
		return;
	}
	/* the sample pairs of rows 0..h */
	for (y = 0; y < h; y += 2) {
		_Pragma("GCC unroll 2")
		for (k = y; k < y + 2; k++) {
			const vu8 *q = (const vu8 *)(base + k * ss);

			a0[k] = (vs16)spu_shuffle(q[0], q[1], P0);
			a1[k] = (vs16)spu_shuffle(q[0], q[1], P1);
		}
	}
	{
		const vu8 *q = (const vu8 *)(base + h * ss);

		a0[h] = (vs16)spu_shuffle(q[0], q[1], P0);
		a1[h] = (vs16)spu_shuffle(q[0], q[1], P1);
	}
	for (y = 0; y < h; y += 2) {
		_Pragma("GCC unroll 2")
		for (k = y; k < y + 2; k++) {
			vs32 u0 = spu_mhhadd(a0[k + 1], k2, spu_madd(a0[k + 1], k2, spu_mhhadd(a0[k], k1, spu_madd(a0[k], k1, c32))));
			vs32 u1 = spu_mhhadd(a1[k + 1], k2, spu_madd(a1[k + 1], k2, spu_mhhadd(a1[k], k1, spu_madd(a1[k], k1, c32))));

			*(vu8 *)(dst + k * ds) = spu_shuffle((vu8)spu_rlmask(u0, -6), (vu8)spu_rlmask(u1, -6), packw);
		}
	}
}

/* ---- weighted sample prediction (rk_pred_*): rows of the aligned predictions a, b (stride ss) into dst,
   whose row may start anywhere in its quadword as long as the block stays inside it ------------------ */

typedef struct {
	vu8 mask;                   /* the block's bytes of the destination quadword */
	int rot;                    /* rotate count from prediction lanes to destination lanes */
} rowput;

SI rowput rowput_of(const uint8_t *dst, int w)
{
	static const vu8 iota = { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15 };
	rowput r;
	int off = (int)((uintptr_t)dst & 15);

	r.rot = (16 - off) & 15;
	r.mask = spu_rlqwbyte(spu_cmpgt(spu_splats((unsigned char)w), iota), r.rot);
	return r;
}

SI void put_row(uint8_t *d, vu8 v, rowput rp)
{
	vu8 *q = (vu8 *)((uintptr_t)d & ~(uintptr_t)15);

	*q = spu_sel(*q, spu_rlqwbyte(v, rp.rot), rp.mask);
}

static void simd_pred_copy(uint8_t *dst, int ds, const uint8_t *a, int ss, int w, int h)
{
	rowput rp = rowput_of(dst, w);
	int y, k;

	for (y = 0; y < h; y += 2) {
		_Pragma("GCC unroll 2")
		for (k = y; k < y + 2; k++)
			put_row(dst + k * ds, *(const vu8 *)(a + k * ss), rp);
	}
}

static void simd_pred_avg(uint8_t *dst, int ds, const uint8_t *a, const uint8_t *b, int ss, int w, int h)
{
	rowput rp = rowput_of(dst, w);
	int y, k;

	for (y = 0; y < h; y += 2) {
		_Pragma("GCC unroll 2")
		for (k = y; k < y + 2; k++)
			put_row(dst + k * ds, spu_avg(*(const vu8 *)(a + k * ss), *(const vu8 *)(b + k * ss)), rp);
	}
}

/* the 16 bytes of a and b as (a high, b low) halfword pairs per word, 4 words per vector */
static const vu8 PAIRAB[4] = {
	{ 0x80, 0, 0x80, 16, 0x80, 1, 0x80, 17, 0x80, 2, 0x80, 18, 0x80, 3, 0x80, 19 },
	{ 0x80, 4, 0x80, 20, 0x80, 5, 0x80, 21, 0x80, 6, 0x80, 22, 0x80, 7, 0x80, 23 },
	{ 0x80, 8, 0x80, 24, 0x80, 9, 0x80, 25, 0x80, 10, 0x80, 26, 0x80, 11, 0x80, 27 },
	{ 0x80, 12, 0x80, 28, 0x80, 13, 0x80, 29, 0x80, 14, 0x80, 30, 0x80, 15, 0x80, 31 },
};
/* the low halfwords of the words of (a, b): 8 halfwords */
static const vu8 PACKW16 = { 2, 3, 6, 7, 10, 11, 14, 15, 18, 19, 22, 23, 26, 27, 30, 31 };

static void simd_pred_bi(uint8_t *dst, int ds, const uint8_t *a, const uint8_t *b, int ss, int w, int h, int w0, int w1,
                         int logwd, int o)
{
	rowput rp = rowput_of(dst, w);
	const vs16 k = (vs16)spu_splats((int)((w0 << 16) | (w1 & 0xFFFF)));
	const vs32 rnd = spu_splats(1 << logwd), off = spu_splats(o);
	const int sh = -(logwd + 1);
	int y, j, i;

	for (y = 0; y < h; y += 2) {
		_Pragma("GCC unroll 2")
		for (j = y; j < y + 2; j++) {
			vu8 va = *(const vu8 *)(a + j * ss), vb = *(const vu8 *)(b + j * ss);
			vs32 r[4];

			_Pragma("GCC unroll 4")
			for (i = 0; i < 4; i++) {
				vs16 pr = (vs16)spu_shuffle(va, vb, PAIRAB[i]);

				r[i] = spu_add(spu_rlmaska(spu_mhhadd(pr, k, spu_madd(pr, k, rnd)), sh), off);
			}
			put_row(dst + j * ds, pack16(clip255((vs16)spu_shuffle((vu8)r[0], (vu8)r[1], PACKW16)),
			                             clip255((vs16)spu_shuffle((vu8)r[2], (vu8)r[3], PACKW16))), rp);
		}
	}
}

static void simd_pred_uni(uint8_t *dst, int ds, const uint8_t *a, int ss, int w, int h, int wt, int logwd, int o)
{
	rowput rp = rowput_of(dst, w);
	const vs16 k = (vs16)spu_splats((int)(wt & 0xFFFF));          /* low halfword: the weight, high 0 */
	const vs32 rnd = spu_splats(logwd >= 1 ? 1 << (logwd - 1) : 0), off = spu_splats(o);
	const vu8 zero = spu_splats((unsigned char)0);
	const int sh = -logwd;
	int y, j, i;

	for (y = 0; y < h; y += 2) {
		_Pragma("GCC unroll 2")
		for (j = y; j < y + 2; j++) {
			vu8 va = *(const vu8 *)(a + j * ss);
			vs32 r[4];

			_Pragma("GCC unroll 4")
			for (i = 0; i < 4; i++)
				r[i] = spu_add(spu_rlmaska(spu_madd((vs16)spu_shuffle(zero, va, PAIRAB[i]), k, rnd), sh), off);
			put_row(dst + j * ds, pack16(clip255((vs16)spu_shuffle((vu8)r[0], (vu8)r[1], PACKW16)),
			                             clip255((vs16)spu_shuffle((vu8)r[2], (vu8)r[3], PACKW16))), rp);
		}
	}
}

#endif
