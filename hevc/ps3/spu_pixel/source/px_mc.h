/* TEE HEVC SPU Test - spu_pixel: inter prediction samples with vectors (8.5.3.3; included by main.c).

   Interpolation (8.5.3.3.3) into p' = predSampleLX - 8192 (int16 rows of PX_PS): 8 outputs a turn, each an exact
   integer sum, so the order of the taps is free.
     horizontal pass  the 16 samples s[x .. x + 15] of a row in one register; V_t = the samples s[x + 2j + t], j = 0..3,
                      in the low halfwords of the four words (one shuffle each, t = 0 .. taps); the even outputs
                      (x + 0, 2, 4, 6) are sum_i f[i] * V_i, the odd ones sum_i f[i] * V_{i+1}: mpya (the low halfwords'
                      products added to a word) - taps + 1 shuffles and 2 * taps multiply-adds for 8 outputs
     vertical pass    rows of int16 (the horizontal pass's sums, or the samples times 64 when there is no horizontal
                      pass): mpyhha (the high halfwords: the even outputs) and mpya (the odd ones) on a row with the
                      tap splatted, from - 8192 * 64, then >> 6 (exact: shift2 = 6 of the two-pass case, and the
                      samples' factor 64 of the vertical-only one)
     the first pass's sums fit 16 bits at 8 bits (-6120 .. 22440 luma), as do the samples times 64 (16320); the
     second pass's words reach 88 * 22440 at most
   Weighted sample prediction (8.5.3.3.4) of p' into bytes, every case with the clauses' rounding:
     default uni  (p + 32) >> 6 = (((p' >> 1) + 16) >> 5) + 128          (16 bits: (p' >> 1) + 16 fits)
     default bi   (p0 + p1 + 64) >> 7 = (((p0' >> 1) + (p1' >> 1) + (p0' & p1' & 1) + 32) >> 6) + 128
     explicit     in words: p' * w + (8192 * w + rounding), mpya / mpyhha */
#ifndef PX_MC_H
#define PX_MC_H

/* the even outputs' words (a) and the odd ones' (b) back into 8 halfwords: the low halfword of each word */
static const qb mc_pk = { 2, 3, 18, 19, 6, 7, 22, 23, 10, 11, 26, 27, 14, 15, 30, 31 };

/* The passes compute groups of 8 outputs (a row's columns x .. x + 7), four groups a turn (eight independent multiply
   chains: mpya's latency is 7), at offsets from the turn's first row fixed for the call by the width w8 (a multiple of
   8, at most 32): 8 - four rows of one group, 16 - two rows of two, 24 / 32 - one row of four (24: the fourth group's
   outputs beyond the width, in the destination row's room). A last turn with fewer rows left than a turn takes
   computes rows beyond the count into the destination's room (mc_tmp has a row more than a strip and the filter's
   margin; the prediction buffers' rows reach beyond a chroma block's 2 or 6), the horizontal pass's reading the last
   row again (its source offsets clamped: nothing read beyond the rows). */
#define MC_LAYOUT(SS, DS)                                                                                             \
	const int lg_ = w8 <= 8 ? 0 : w8 <= 16 ? 1 : 2, rpt_ = 4 >> lg_;                                                  \
	const int turns_ = (rows + rpt_ - 1) >> (2 - lg_), rem_ = rows & (rpt_ - 1);                                      \
	int so1 = lg_ == 0 ? (SS) : 8, so2 = lg_ == 2 ? 16 : lg_ == 1 ? (SS) : 2 * (SS);                                  \
	int so3 = lg_ == 2 ? 24 : lg_ == 1 ? (SS) + 8 : 3 * (SS);                                                         \
	const int do1 = lg_ == 0 ? (DS) : 8, do2 = lg_ == 2 ? 16 : lg_ == 1 ? (DS) : 2 * (DS);                            \
	const int do3 = lg_ == 2 ? 24 : lg_ == 1 ? (DS) + 8 : 3 * (DS)

/* the source offsets of the last turn when rem_ (1 .. rpt_ - 1) rows are left: the groups' rows beyond rem_ - 1 to
   that one */
#define MC_CLAMP(SS)                                                                                                  \
	do {                                                                                                              \
		if (lg_ == 0) {                                                                                               \
			so1 = rem_ > 1 ? (SS) : 0;                                                                                \
			so2 = (rem_ > 2 ? 2 : rem_ - 1) * (SS);                                                                   \
			so3 = (rem_ - 1) * (SS);                                                                                  \
		} else {                                                                                                      \
			so2 = 0;                                                                                                  \
			so3 = 8;                                                                                                  \
		}                                                                                                             \
	} while (0)

/* one group of the horizontal pass from its two quadwords q0, q1 (the group's first sample at its pattern's byte):
   X_k = the samples k .. k + 7 as halfwords (one shuffle each: alignment and widening at once); word j of X_k holds
   samples 2j + k (high halfword) and 2j + k + 1 (low): the even outputs 2j take tap t from X_t's high (t even) /
   X_{t-1}'s low (t odd) halfword, the odd outputs 2j + 1 from X_t's low (t even) / X_{t+1}'s high (t odd) - mpyhha /
   mpya: five shuffles (three for 4 taps) and 2 * taps multiply-adds for 8 outputs */
#define MC_H8(q0, q1, P, e, o)                                                                                        \
	do {                                                                                                              \
		const qh x0 = (qh)spu_shuffle(q0, q1, P##0), x2 = (qh)spu_shuffle(q0, q1, P##2);                             \
		const qh x4 = (qh)spu_shuffle(q0, q1, P##4), x6 = (qh)spu_shuffle(q0, q1, P##6);                             \
		const qh x8 = (qh)spu_shuffle(q0, q1, P##8);                                                                  \
                                                                                                                      \
		e = spu_mule(x0, c0); o = spu_mulo(x0, c0);                                                                   \
		e = spu_madd(x0, c1, e); o = spu_mhhadd(x2, c1, o);                                                           \
		e = spu_mhhadd(x2, c2, e); o = spu_madd(x2, c2, o);                                                           \
		e = spu_madd(x2, c3, e); o = spu_mhhadd(x4, c3, o);                                                           \
		e = spu_mhhadd(x4, c4, e); o = spu_madd(x4, c4, o);                                                           \
		e = spu_madd(x4, c5, e); o = spu_mhhadd(x6, c5, o);                                                           \
		e = spu_mhhadd(x6, c6, e); o = spu_madd(x6, c6, o);                                                           \
		e = spu_madd(x6, c7, e); o = spu_mhhadd(x8, c7, o);                                                           \
	} while (0)

#define MC_H4(q0, q1, P, e, o)                                                                                        \
	do {                                                                                                              \
		const qh x0 = (qh)spu_shuffle(q0, q1, P##0), x2 = (qh)spu_shuffle(q0, q1, P##2);                             \
		const qh x4 = (qh)spu_shuffle(q0, q1, P##4);                                                                  \
                                                                                                                      \
		e = spu_mule(x0, c0); o = spu_mulo(x0, c0);                                                                   \
		e = spu_madd(x0, c1, e); o = spu_mhhadd(x2, c1, o);                                                           \
		e = spu_mhhadd(x2, c2, e); o = spu_madd(x2, c2, o);                                                           \
		e = spu_madd(x2, c3, e); o = spu_mhhadd(x4, c3, o);                                                           \
	} while (0)

/* the horizontal pass over rows rows of w8 outputs (a multiple of 8, at most 32) from src (the first sample a filter
   reads; any alignment, the same in every row: ss a multiple of 16): dst[r * PX_PS + x] = init + sum_i f[i] *
   src[r * ss + x + i]; taps 8 or 4 (the sums fit 16 bits: init added to the packed halfwords). Each group's two
   quadwords at its 16-aligned offset and its patterns (by its alignment: the first group's al, or al + 8 for a group 8
   columns on) fixed for the call. The next turn's loads with a turn's multiplies (the last turn's "next" loads read its
   own rows again). */
#define MC_HPASS(NAME, TAPS, BODY)                                                                                    \
static void NAME(const uint8_t *src, int ss, int w8, int rows, const int8_t *f, int16_t *dst, int init, int np,       \
                 int soff, int doff)                                                                                  \
{                                                                                                                     \
	const qh hi0 = spu_splats((short)init);                                                                           \
	const qh c0 = spu_splats((short)f[0]), c1 = spu_splats((short)f[1]), c2 = spu_splats((short)f[2]);                \
	const qh c3 = spu_splats((short)f[3]), c4 = spu_splats((short)f[TAPS > 4 ? 4 : 3]);                               \
	const qh c5 = spu_splats((short)f[TAPS > 4 ? 5 : 3]), c6 = spu_splats((short)f[TAPS > 4 ? 6 : 3]);                \
	const qh c7 = spu_splats((short)f[TAPS > 4 ? 7 : 3]);                                                             \
	const unsigned al = (unsigned)((uintptr_t)src & 15), a8 = (al + 8) & 15;                                          \
	/* the patterns: A (alignment al), B (al + 8): halfword lane i = byte al + k + i, its high byte 0 */                \
	const qhu k2 = spu_splats((unsigned short)2);                                                                     \
	const qb A0 = (qb)spu_add((qhu)px_lo8, spu_splats((unsigned short)al)), A2 = (qb)spu_add((qhu)A0, k2);           \
	const qb A4 = (qb)spu_add((qhu)A2, k2), A6 = (qb)spu_add((qhu)A4, k2), A8 = (qb)spu_add((qhu)A6, k2);             \
	MC_LAYOUT(ss, PX_PS);                                                                                             \
	/* (groups 1 and 3 at an odd multiple of 8 columns - but in one-group rows - take the patterns of al + 8) */      \
	const qb B0 = (qb)spu_add((qhu)px_lo8, spu_splats((unsigned short)(lg_ ? a8 : al))), B2 = (qb)spu_add((qhu)B0, k2); \
	const qb B4 = (qb)spu_add((qhu)B2, k2), B6 = (qb)spu_add((qhu)B4, k2), B8 = (qb)spu_add((qhu)B6, k2);             \
	const int sstep = ss << (2 - lg_), tc = rem_ ? turns_ - 2 : -2;   /* (rpt_ * ss; tc: the turn that loads the      \
	                                                                        partial one) */                            \
	const int so1i = so1, so2i = so2, so3i = so3;                                                                     \
                                                                                                                      \
	(void)c4; (void)c5; (void)c6; (void)c7; (void)A6; (void)A8; (void)B6; (void)B8;                                   \
	/* (np planes at soff bytes / doff elements from the first: chroma's Cb and Cr, the setup made once) */           \
	for (int pl = 0; pl < np; pl++) {                                                                                 \
	const uint8_t *sp = (const uint8_t *)((uintptr_t)(src + pl * soff) & ~(uintptr_t)15);                             \
	int16_t *dp = dst + pl * doff;                                                                                    \
	int sa1, sa2, sa3;                                                                                                \
	qb q00, q01, q10, q11, q20, q21, q30, q31;                                                                        \
                                                                                                                      \
	so1 = so1i;                                                                                                       \
	so2 = so2i;                                                                                                       \
	so3 = so3i;                                                                                                       \
	if (tc == -1)                                                                                                     \
		MC_CLAMP(ss);                                                                                                 \
	sa1 = (int)((al + (unsigned)so1) & ~15u);                                                                         \
	sa2 = (int)((al + (unsigned)so2) & ~15u);                                                                         \
	sa3 = (int)((al + (unsigned)so3) & ~15u);                                                                         \
	q00 = *(const qb *)sp; q01 = *(const qb *)(sp + 16);                                                              \
	q10 = *(const qb *)(sp + sa1); q11 = *(const qb *)(sp + sa1 + 16);                                                \
	q20 = *(const qb *)(sp + sa2); q21 = *(const qb *)(sp + sa2 + 16);                                                \
	q30 = *(const qb *)(sp + sa3); q31 = *(const qb *)(sp + sa3 + 16);                                                \
	for (int t = 0; t < turns_; t++) {                                                                                \
		/* (masks, not conditions: spu-gcc makes branches of the conditional forms) */                                \
		const uint8_t *np_ = sp + (sstep & -(t + 1 < turns_));                                                        \
		qw e0, o0, e1, o1, e2, o2, e3, o3;                                                                            \
                                                                                                                      \
		if (__builtin_expect(t == tc, 0)) {                                                                           \
			MC_CLAMP(ss);                                                                                             \
			sa1 = (int)((al + (unsigned)so1) & ~15u);                                                                 \
			sa2 = (int)((al + (unsigned)so2) & ~15u);                                                                 \
			sa3 = (int)((al + (unsigned)so3) & ~15u);                                                                 \
		}                                                                                                             \
		BODY(q00, q01, A, e0, o0);                                                                                    \
		BODY(q10, q11, B, e1, o1);                                                                                    \
		BODY(q20, q21, A, e2, o2);                                                                                    \
		BODY(q30, q31, B, e3, o3);                                                                                    \
		q00 = *(const qb *)np_; q01 = *(const qb *)(np_ + 16);                                                        \
		q10 = *(const qb *)(np_ + sa1); q11 = *(const qb *)(np_ + sa1 + 16);                                          \
		q20 = *(const qb *)(np_ + sa2); q21 = *(const qb *)(np_ + sa2 + 16);                                          \
		q30 = *(const qb *)(np_ + sa3); q31 = *(const qb *)(np_ + sa3 + 16);                                          \
		*(qh *)dp = spu_add((qh)spu_shuffle((qb)e0, (qb)o0, mc_pk), hi0);                                             \
		*(qh *)(dp + do1) = spu_add((qh)spu_shuffle((qb)e1, (qb)o1, mc_pk), hi0);                                     \
		*(qh *)(dp + do2) = spu_add((qh)spu_shuffle((qb)e2, (qb)o2, mc_pk), hi0);                                     \
		*(qh *)(dp + do3) = spu_add((qh)spu_shuffle((qb)e3, (qb)o3, mc_pk), hi0);                                     \
		dp += rpt_ * PX_PS;                                                                                           \
		sp = np_;                                                                                                     \
	}                                                                                                                 \
	}                                                                                                                 \
}
MC_HPASS(mc_h8, 8, MC_H8)
MC_HPASS(mc_h4, 4, MC_H4)

/* one group of the vertical pass: rows r0 .. r7 of s (stride PX_PS) times the taps, mpyhha for the even outputs
   (the high halfwords of the words), mpya for the odd ones */
#define MC_V8(s, e, o)                                                                                                \
	do {                                                                                                              \
		const qh r0 = s[0], r1 = s[PX_PS / 8], r2 = s[2 * PX_PS / 8], r3 = s[3 * PX_PS / 8];                          \
		const qh r4 = s[4 * PX_PS / 8], r5 = s[5 * PX_PS / 8], r6 = s[6 * PX_PS / 8], r7 = s[7 * PX_PS / 8];          \
                                                                                                                      \
		e = spu_mule(r0, c0); o = spu_mulo(r0, c0);                                                                 \
		e = spu_mhhadd(r1, c1, e); o = spu_madd(r1, c1, o);                                                           \
		e = spu_mhhadd(r2, c2, e); o = spu_madd(r2, c2, o);                                                           \
		e = spu_mhhadd(r3, c3, e); o = spu_madd(r3, c3, o);                                                           \
		e = spu_mhhadd(r4, c4, e); o = spu_madd(r4, c4, o);                                                           \
		e = spu_mhhadd(r5, c5, e); o = spu_madd(r5, c5, o);                                                           \
		e = spu_mhhadd(r6, c6, e); o = spu_madd(r6, c6, o);                                                           \
		e = spu_mhhadd(r7, c7, e); o = spu_madd(r7, c7, o);                                                           \
	} while (0)

#define MC_V4(s, e, o)                                                                                                \
	do {                                                                                                              \
		const qh r0 = s[0], r1 = s[PX_PS / 8], r2 = s[2 * PX_PS / 8], r3 = s[3 * PX_PS / 8];                          \
                                                                                                                      \
		e = spu_mule(r0, c0); o = spu_mulo(r0, c0);                                                                 \
		e = spu_mhhadd(r1, c1, e); o = spu_madd(r1, c1, o);                                                           \
		e = spu_mhhadd(r2, c2, e); o = spu_madd(r2, c2, o);                                                           \
		e = spu_mhhadd(r3, c3, e); o = spu_madd(r3, c3, o);                                                           \
	} while (0)

/* the vertical pass over rows rows of w8 outputs (a multiple of 8, at most 32) from int16 rows t (stride PX_PS), the sums
   times 64 (the samples of a pass without a horizontal one come in times 64):
   dst[y * PX_PS + x] = (sum_i f[i] * t[(y + i) * PX_PS + x] >> 6) - 8192, exact (a partial last turn's rows beyond the
   count read rows of mc_tmp beyond the filter's, inside it) */
#define MC_VPASS(NAME, TAPS, BODY)                                                                                    \
static __attribute__((noinline)) void NAME(const int16_t *t, int w8, int rows, const int8_t *f, int16_t *dst, int np, \
                                           int toff, int doff)                                                        \
{                                                                                                                     \
	const qh k8192 = spu_splats((short)-8192);                                                                        \
	const qh c0 = spu_splats((short)f[0]), c1 = spu_splats((short)f[1]), c2 = spu_splats((short)f[2]);                \
	const qh c3 = spu_splats((short)f[3]), c4 = spu_splats((short)f[TAPS > 4 ? 4 : 3]);                               \
	const qh c5 = spu_splats((short)f[TAPS > 4 ? 5 : 3]), c6 = spu_splats((short)f[TAPS > 4 ? 6 : 3]);                \
	const qh c7 = spu_splats((short)f[TAPS > 4 ? 7 : 3]);                                                             \
	MC_LAYOUT(PX_PS, PX_PS);                                                                                          \
                                                                                                                      \
	(void)c4; (void)c5; (void)c6; (void)c7; (void)rem_;                                                               \
	/* (np planes at toff / doff elements from the first) */                                                          \
	for (int pl = 0; pl < np; pl++) {                                                                                 \
	const int16_t *sp = t + pl * toff;                                                                                \
	int16_t *dp = dst + pl * doff;                                                                                    \
                                                                                                                      \
	for (int tt = 0; tt < turns_; tt++) {                                                                             \
		const qh *q0 = (const qh *)sp, *q1 = (const qh *)(sp + so1), *q2 = (const qh *)(sp + so2);                   \
		const qh *q3 = (const qh *)(sp + so3);                                                                        \
		qw e0, o0, e1, o1, e2, o2, e3, o3;                                                                            \
                                                                                                                      \
		BODY(q0, e0, o0);                                                                                             \
		BODY(q1, e1, o1);                                                                                             \
		BODY(q2, e2, o2);                                                                                             \
		BODY(q3, e3, o3);                                                                                             \
		*(qh *)dp = spu_add((qh)spu_shuffle((qb)spu_rlmaska(e0, -6), (qb)spu_rlmaska(o0, -6), mc_pk), k8192);         \
		*(qh *)(dp + do1) = spu_add((qh)spu_shuffle((qb)spu_rlmaska(e1, -6), (qb)spu_rlmaska(o1, -6), mc_pk), k8192); \
		*(qh *)(dp + do2) = spu_add((qh)spu_shuffle((qb)spu_rlmaska(e2, -6), (qb)spu_rlmaska(o2, -6), mc_pk), k8192); \
		*(qh *)(dp + do3) = spu_add((qh)spu_shuffle((qb)spu_rlmaska(e3, -6), (qb)spu_rlmaska(o3, -6), mc_pk), k8192); \
		sp += rpt_ * PX_PS;                                                                                           \
		dp += rpt_ * PX_PS;                                                                                           \
	}                                                                                                                 \
	}                                                                                                                 \
}
MC_VPASS(mc_v8, 8, MC_V8)
MC_VPASS(mc_v4, 4, MC_V4)

/* rows rows of w8 samples (a multiple of 8, at most 32; 16 written a group: the rows have room) as halfwords:
   dst = src * 64 + add; src at any alignment, the same in every row (ss a multiple of 16): the alignment and the
   widening in one shuffle a half, its patterns fixed for the call. Four groups of 16 a turn: four rows of one (w8 <= 16)
   or two rows of two; the last turn's rows beyond the count repeat its last row. */
static void mc_widen(const uint8_t *src, int ss, int w8, int rows, int16_t *dst, int add, int np, int soff, int doff)
{
	static const qb lo = { 16, 0, 16, 1, 16, 2, 16, 3, 16, 4, 16, 5, 16, 6, 16, 7 };
	static const qb hi = { 16, 8, 16, 9, 16, 10, 16, 11, 16, 12, 16, 13, 16, 14, 16, 15 };
	const qh a = spu_splats((short)add);
	const unsigned al = (unsigned)((uintptr_t)src & 15);
	const qb pa = (qb)spu_add((qhu)px_iota, spu_splats((unsigned short)(al * 0x0101u)));
	const qb k80 = spu_splats((unsigned char)0x80);
	const qb plo = spu_shuffle(pa, k80, lo), phi = spu_shuffle(pa, k80, hi);
	const int one = w8 <= 16, rpt = one ? 4 : 2, turns = (rows + rpt - 1) >> (one ? 2 : 1);
	const int rem = rows & (rpt - 1);

	/* group k: row offset (bytes / halfwords) and column; the last turn's when rem rows are left - its groups' rows
	   beyond rem - 1 that one: by a mask, no branch in the turn */
	const int s1n = one ? ss : 16, s2n = one ? 2 * ss : ss, s3n = one ? 3 * ss : ss + 16;
	const int d1n = one ? PX_PS : 16, d2n = one ? 2 * PX_PS : PX_PS, d3n = one ? 3 * PX_PS : PX_PS + 16;
	const int s1c = one ? (rem > 1 ? ss : 0) : s1n, d1c = one ? (rem > 1 ? PX_PS : 0) : d1n;
	const int s2c = one ? (rem > 2 ? 2 : rem - 1) * ss : 0, d2c = one ? (rem > 2 ? 2 : rem - 1) * PX_PS : 0;
	const int s3c = one ? (rem - 1) * ss : 16, d3c = one ? (rem - 1) * PX_PS : 16;

	/* (np planes at soff bytes / doff elements from the first) */
	for (int pl = 0; pl < np; pl++) {
	const uint8_t *sp = (const uint8_t *)((uintptr_t)(src + pl * soff) & ~(uintptr_t)15);
	int16_t *dp = dst + pl * doff;

	for (int t = 0; t < turns; t++) {
		const int m = -((t == turns - 1) & (rem != 0));
		const int s1 = (s1n & ~m) | (s1c & m), s2 = (s2n & ~m) | (s2c & m), s3 = (s3n & ~m) | (s3c & m);
		const int d1 = (d1n & ~m) | (d1c & m), d2 = (d2n & ~m) | (d2c & m), d3 = (d3n & ~m) | (d3c & m);

		{
			const qb q00 = *(const qb *)sp, q01 = *(const qb *)(sp + 16);
			const qb q10 = *(const qb *)(sp + s1), q11 = *(const qb *)(sp + s1 + 16);
			const qb q20 = *(const qb *)(sp + s2), q21 = *(const qb *)(sp + s2 + 16);
			const qb q30 = *(const qb *)(sp + s3), q31 = *(const qb *)(sp + s3 + 16);
			qh *e0 = (qh *)dp, *e1 = (qh *)(dp + d1), *e2 = (qh *)(dp + d2), *e3 = (qh *)(dp + d3);

			e0[0] = spu_add(spu_sl((qh)spu_shuffle(q00, q01, plo), 6), a);
			e0[1] = spu_add(spu_sl((qh)spu_shuffle(q00, q01, phi), 6), a);
			e1[0] = spu_add(spu_sl((qh)spu_shuffle(q10, q11, plo), 6), a);
			e1[1] = spu_add(spu_sl((qh)spu_shuffle(q10, q11, phi), 6), a);
			e2[0] = spu_add(spu_sl((qh)spu_shuffle(q20, q21, plo), 6), a);
			e2[1] = spu_add(spu_sl((qh)spu_shuffle(q20, q21, phi), 6), a);
			e3[0] = spu_add(spu_sl((qh)spu_shuffle(q30, q31, plo), 6), a);
			e3[1] = spu_add(spu_sl((qh)spu_shuffle(q30, q31, phi), 6), a);
		}
		sp += ss << (one ? 2 : 1);       /* (rpt * ss) */
		dp += rpt * PX_PS;
	}
	}
}

static int16_t mc_tmp[(STRIP + 8) * PX_PS] __attribute__((aligned(16)));   /* (a strip, the filter's margin, a turn's row;
                                                                               chroma: both planes' strips, CH_TOFF apart) */
#define CH_TOFF ((STRIP / 2 + 4) * PX_PS)   /* (a chroma strip's rows, the filter's margin and a turn's row) */

/* 8.5.3.3.3: p' of a w x h block (taps 8: luma, 4: chroma; fx / fy the fractions). src: the first reference sample the
   filters read (column xInt - (taps / 2 - 1) when fx != 0, else xInt; row yInt - (taps / 2 - 1) when fy != 0, else
   yInt), ss its row stride (a multiple of 16). Reads up to 31 bytes beyond a row's last sample used; dst's rows
   (PX_PS) are written up to the next multiple of 16 beyond w. In columns of 32 (the passes' widest layout). np planes
   (chroma: Cb, Cr) at soff bytes / doff elements of dst from the first, the dispatch made once (the passes run the
   planes): 1 or 2 (2: h <= STRIP / 2, mc_tmp holds both planes' rows CH_TOFF apart). */
static void px_mc_p(const uint8_t *src, int ss, int w, int h, int fx, int fy, int taps, int16_t *dst, int np, int soff,
                    int doff)
{
	for (int x = 0; x < w; x += 32, src += 32, dst += 32) {
		const int w8 = ((w - x < 32 ? w - x : 32) + 7) & ~7;

		if (__builtin_expect((fx != 0) & (fy != 0), 1)) {
			/* (both fractions: the most frequent case first) */
			if (taps == 8) {
				mc_h8(src, ss, w8, h + 7, px_fl[fx], mc_tmp, 0, 1, 0, 0);
				mc_v8(mc_tmp, w8, h, px_fl[fy], dst, 1, 0, 0);
			} else {
				mc_h4(src, ss, w8, h + 3, px_fc[fx], mc_tmp, 0, np, soff, CH_TOFF);
				mc_v4(mc_tmp, w8, h, px_fc[fy], dst, np, CH_TOFF, doff);
			}
		} else if (!fy) {
			if (!fx)
				mc_widen(src, ss, w8, h, dst, -8192, np, soff, doff);
			else if (taps == 8)
				mc_h8(src, ss, w8, h, px_fl[fx], dst, -8192, 1, 0, 0);
			else
				mc_h4(src, ss, w8, h, px_fc[fx], dst, -8192, np, soff, doff);
		} else if (taps == 8) {
			mc_widen(src, ss, w8, h + 7, mc_tmp, 0, 1, 0, 0);
			mc_v8(mc_tmp, w8, h, px_fl[fy], dst, 1, 0, 0);
		} else {
			mc_widen(src, ss, w8, h + 3, mc_tmp, 0, np, soff, CH_TOFF);
			mc_v4(mc_tmp, w8, h, px_fc[fy], dst, np, CH_TOFF, doff);
		}
		if (__builtin_expect(w <= 32, 1))
			break;
	}
}

/* one plane */
static inline void px_mc(const uint8_t *src, int ss, int w, int h, int fx, int fy, int taps, int16_t *dst)
{
	px_mc_p(src, ss, w, h, fx, fy, taps, dst, 1, 0, 0);
}

/* the bytes of v[0 .. n) to p (any alignment, 0 <= n <= 16): the one or two quadwords there merged with a mask */
static inline void px_stu(uint8_t *p, qb v, int n)
{
	const uintptr_t a = (uintptr_t)p;
	qb *q = (qb *)(a & ~(uintptr_t)15);
	const int o = (int)(a & 15), e = o + n;
	const qb r = spu_rlqwbyte(v, 16 - o);                  /* lane i: v[i - o] */
	/* (e <= 31: lanes < e of the first quadword, lanes < e - 16 of the second - signed, none for e <= 16) */
	const qb m0 = spu_andc(spu_cmpgt(spu_splats((unsigned char)e), px_iota), spu_cmpgt(spu_splats((unsigned char)o), px_iota));
	const qb m1 = (qb)spu_cmpgt(spu_splats((signed char)(e - 16)), (qsb)px_iota);

	q[0] = spu_sel(q[0], r, m0);
	/* (no branch: the second quadword is written always, unchanged when the bytes end in the first) */
	q[1] = spu_sel(q[1], r, m1);
}

/* the default weights' whole-sample case (8.5.3.3.3 gives p' = 64 sample - 8192): uni the reference samples themselves
   ((64 s + 32) >> 6 = s), bi their rounded average ((64 s0 + 64 s1 + 64) >> 7 = avgb). The sources' rows at one
   alignment each (strides multiples of 16): their patterns fixed for the call; a row of a multiple of 16 at a 16-aligned d
   stored whole, a row of 8 or fewer inside one quadword merged with a mask, else px_stu */
static __attribute__((noinline)) void mc_copy_n(uint8_t *d, int ds, int doff, const uint8_t *p0, int s0, int off0,
                                                const uint8_t *p1, int s1, int off1, int w, int h, int bi, int np)
{
	/* (np planes: chroma's Cb and Cr, doff / off0 / off1 bytes apart) */
	for (int pl = 0; pl < np; pl++, d += doff, p0 += off0, p1 += off1) {
	const unsigned o = (unsigned)((uintptr_t)d & 15), a0 = (unsigned)((uintptr_t)p0 & 15), a1 = (unsigned)((uintptr_t)p1 & 15);
	const qb pa = (qb)spu_add((qhu)px_iota, spu_splats((unsigned short)(a0 * 0x0101u)));
	const qb pb = (qb)spu_add((qhu)px_iota, spu_splats((unsigned short)(a1 * 0x0101u)));
	const uint8_t *q0 = (const uint8_t *)((uintptr_t)p0 & ~(uintptr_t)15), *q1 = (const uint8_t *)((uintptr_t)p1 & ~(uintptr_t)15);
	const qb bm = spu_splats((unsigned char)-bi);      /* (uni: the average of a with itself) */

	/* (two rows a turn where the rows are short - the second the first again in a last turn of one row: the same
	   values twice - every load before the turn's stores) */
#define MCC_ROW(r0, r1) spu_avg(spu_shuffle(*(const qb *)(r0), *(const qb *)((r0) + 16), pa),                          \
                                spu_sel(spu_shuffle(*(const qb *)(r0), *(const qb *)((r0) + 16), pa),                 \
                                        spu_shuffle(*(const qb *)(r1), *(const qb *)((r1) + 16), pb), bm))
	if (w == 16 && !o) {
		uint8_t *rd = d;

		for (int y = 0; y < h; y += 2, q0 += 2 * s0, q1 += 2 * s1, rd += 2 * ds) {
			const int nx = -(y + 1 < h);
			const qb v0 = MCC_ROW(q0, q1), v1 = MCC_ROW(q0 + (s0 & nx), q1 + (s1 & nx));

			*(qb *)rd = v0;
			*(qb *)(rd + (ds & nx)) = v1;
		}
	} else if (!(w & 15) && !o) {
		uint8_t *rd = d;

		for (int y = 0; y < h; y++, q0 += s0, q1 += s1, rd += ds)
			for (int x = 0; x < w; x += 16) {
				const qb a = spu_shuffle(*(const qb *)(q0 + x), *(const qb *)(q0 + x + 16), pa);
				const qb b = spu_shuffle(*(const qb *)(q1 + x), *(const qb *)(q1 + x + 16), pb);

				*(qb *)(rd + x) = spu_avg(a, spu_sel(a, b, bm));
			}
	} else if (w <= 8 && o + (unsigned)w <= 16) {
		const qb m = spu_andc(spu_cmpgt(spu_splats((unsigned char)(o + (unsigned)w)), px_iota),
		                      spu_cmpgt(spu_splats((unsigned char)o), px_iota));
		qb *dq = (qb *)(d - o);
		const int qs = ds >> 4;

		/* (the rows' samples rotated to lane o and merged) */
		for (int y = 0; y < h; y += 2, q0 += 2 * s0, q1 += 2 * s1, dq += 2 * qs) {
			const int nx = -(y + 1 < h);
			const qb v0 = MCC_ROW(q0, q1), v1 = MCC_ROW(q0 + (s0 & nx), q1 + (s1 & nx));
			const qb d0 = dq[0], d1 = dq[qs & nx];

			dq[0] = spu_sel(d0, spu_rlqwbyte(v0, 16 - (int)o), m);
			dq[qs & nx] = spu_sel(d1, spu_rlqwbyte(v1, 16 - (int)o), m);
		}
	} else
	{
		const uint8_t *r0 = p0, *r1 = p1;
		uint8_t *rd = d;

		for (int y = 0; y < h; y++, r0 += s0, r1 += s1, rd += ds)
			for (int x = 0; x < w; x += 16) {
				const qb a = px_ldu(r0 + x);

				px_stu(rd + x, bi ? spu_avg(a, px_ldu(r1 + x)) : a, w - x < 16 ? w - x : 16);
			}
	}
#undef MCC_ROW
	}
}

static inline void mc_copy(uint8_t *d, int ds, const uint8_t *p0, int s0, const uint8_t *p1, int s1, int w, int h, int bi)
{
	mc_copy_n(d, ds, 0, p0, s0, 0, p1, s1, 0, w, h, bi, 1);
}

/* 8.5.3.3.4: the explicit weights' arithmetic on 8 lanes: words p'0 * w0 (+ p'1 * w1) + the constant, >> sh, the words
   first clipped to -1024 .. 1024 (small denominators with large weights reach beyond 16 bits; the final clip to 0 .. 255
   after the offset (-128 .. 127) cannot tell), + o (uni) */
static inline qh wp_ex(qh av, qh bv, qh w0, qh w1, qw kk, int sh, qh oo)
{
	const qw kmax = spu_splats((int)1024), kmin = spu_splats((int)-1024);
	qw e = spu_mhhadd(bv, w1, spu_mhhadd(av, w0, kk)), od = spu_madd(bv, w1, spu_madd(av, w0, kk));

	e = spu_rlmaska(e, -sh);
	od = spu_rlmaska(od, -sh);
	e = spu_sel(e, kmax, spu_cmpgt(e, kmax));
	e = spu_sel(e, kmin, spu_cmpgt(kmin, e));
	od = spu_sel(od, kmax, spu_cmpgt(od, kmax));
	od = spu_sel(od, kmin, spu_cmpgt(kmin, od));
	return spu_add((qh)spu_shuffle((qb)e, (qb)od, mc_pk), oo);
}

/* 8.5.3.3.4 into d (row stride ds): the w x h samples from p'0 (and p'1), 16 a group from two halves of 8, the mode's
   loop chosen once: w a multiple of 16 at a 16-aligned d - columns of 32, two groups a turn (two rows of 16 or a row's
   32), stored whole; w <= 8 inside one quadword of each row, h even - two rows a group (8 lanes each), merged into the
   rows' quadwords; else the groups of 16 flattened over the rows, merged by px_stu */
static void px_wpred(uint8_t *d, int ds, const int16_t *p0, const int16_t *p1, int w, int h, const px_wp *wp)
{
	const qh one = spu_splats((short)1), k16 = spu_splats((short)16), k32 = spu_splats((short)32);
	const qh k128 = spu_splats((short)128);
	const int bi = wp->mode & 1;
	const unsigned o = (unsigned)((uintptr_t)d & 15);

#define WP_M0(a, b) spu_add(spu_rlmaska(spu_add(spu_rlmaska(a, -1), k16), -5), k128)
#define WP_M1(a, b)                                                                                                   \
	spu_add(spu_rlmaska(spu_add(spu_add(spu_rlmaska(a, -1), spu_rlmaska(b, -1)), spu_add(spu_and(spu_and(a, b), one), k32)), \
	                    -6), k128)
#define WP_M2(a, b) wp_ex(a, b, w0, w1, kk, sh, oo)
/* columns of 32 (or 16): two groups a turn - rows y and y + 1 of a 16-column chunk, or a row's two halves. Each
   turn's loads made before the turn before stores (a store of bytes may change anything for the compiler, which
   would keep the turns apart): the next turn's values loaded ahead - the last turn's "next" its own again */
#define WP_L16(M)                                                                                                     \
	for (int x = 0; x < w; x += 32) {                                                                                 \
		const int c16 = w - x < 32, ha = c16 ? PX_PS : 16, da = c16 ? ds : 16, rs = c16 ? 2 : 1;                     \
		const int16_t *a = p0 + x, *b = p1 + x;                                                                       \
		uint8_t *dd = d + x;                                                                                          \
		qh a00 = *(const qh *)a, a01 = *(const qh *)(a + 8), a10 = *(const qh *)(a + ha);                             \
		qh a11 = *(const qh *)(a + ha + 8), b00 = *(const qh *)b, b01 = *(const qh *)(b + 8);                         \
		qh b10 = *(const qh *)(b + ha), b11 = *(const qh *)(b + ha + 8);                                              \
                                                                                                                      \
		for (int y = 0; y < h; y += rs, dd += rs * ds) {                                                              \
			const qb r0 = px_pack_clip(M(a00, b00), M(a01, b01)), r1 = px_pack_clip(M(a10, b10), M(a11, b11));        \
			const int st = rs * PX_PS & -(y + rs < h);                                                                \
                                                                                                                      \
			a += st;                                                                                                  \
			b += st;                                                                                                  \
			a00 = *(const qh *)a; a01 = *(const qh *)(a + 8); a10 = *(const qh *)(a + ha);                            \
			a11 = *(const qh *)(a + ha + 8); b00 = *(const qh *)b; b01 = *(const qh *)(b + 8);                        \
			b10 = *(const qh *)(b + ha); b11 = *(const qh *)(b + ha + 8);                                             \
			*(qb *)dd = r0;                                                                                           \
			*(qb *)(dd + da) = r1;                                                                                    \
		}                                                                                                             \
		(void)b00; (void)b01; (void)b10; (void)b11;  /* (uni: unused) */                                              \
	}
/* two rows a group: row y's w bytes from lanes 0 .. 7, row y + 1's from 8 .. 15, each rotated to the column offset o of
   its row's quadword and merged with the mask of [o, o + w) (the next turn's values loaded ahead, as WP_L16) */
#define WP_L8(M)                                                                                                      \
	{                                                                                                                 \
		const qb m = spu_andc(spu_cmpgt(spu_splats((unsigned char)(o + (unsigned)w)), px_iota),                       \
		                      spu_cmpgt(spu_splats((unsigned char)o), px_iota));                                      \
		const int16_t *a = p0, *b = p1;                                                                               \
		qb *q = (qb *)(d - o);                                                                                        \
		const int qs = ds >> 4;                                                                                       \
		qh a0 = *(const qh *)a, a1 = *(const qh *)(a + PX_PS), b0 = *(const qh *)b, b1 = *(const qh *)(b + PX_PS);    \
		qb w0 = q[0], w1 = q[qs];                                                                                     \
                                                                                                                      \
		for (int y = 0; y < h; y += 2) {                                                                              \
			const qb r = px_pack_clip(M(a0, b0), M(a1, b1));                                                          \
			const qb n0 = spu_sel(w0, spu_rlqwbyte(r, 16 - (int)o), m), n1 = spu_sel(w1, spu_rlqwbyte(r, 8 - (int)o), m); \
			const int st = 2 * PX_PS & -(y + 2 < h), sq = 2 * qs & -(y + 2 < h);                                      \
			qb *const q0 = q;                                                                                         \
                                                                                                                      \
			a += st;                                                                                                  \
			b += st;                                                                                                  \
			q += sq;                                                                                                  \
			a0 = *(const qh *)a; a1 = *(const qh *)(a + PX_PS); b0 = *(const qh *)b; b1 = *(const qh *)(b + PX_PS);   \
			w0 = q[0];                                                                                                \
			w1 = q[qs];                                                                                               \
			q0[0] = n0;                                                                                               \
			q0[qs] = n1;                                                                                              \
		}                                                                                                             \
		(void)b0; (void)b1;  /* (uni: unused) */                                                                      \
	}
/* the general case: groups of 16 flattened over the rows (the pointers stepping on without a branch), px_stu */
#define WP_LG(M)                                                                                                      \
	{                                                                                                                 \
		const int ng_ = h * ((w + 15) >> 4);                                                                          \
		const int16_t *ra_ = p0, *rb_ = p1;                                                                           \
		uint8_t *ro_ = d;                                                                                             \
		int x = 0;                                                                                                    \
                                                                                                                      \
		for (int g_ = 0; g_ < ng_; g_++) {                                                                            \
			const qh a0 = *(const qh *)(ra_ + x), a1 = *(const qh *)(ra_ + x + 8);                                    \
			const qh b0 = *(const qh *)(rb_ + x), b1 = *(const qh *)(rb_ + x + 8);                                    \
                                                                                                                      \
			(void)b0; (void)b1;                                                                                       \
			px_stu(ro_ + x, px_pack_clip(M(a0, b0), M(a1, b1)), w - x < 16 ? w - x : 16);                             \
			{                                                                                                         \
				const int wr_ = -(x + 16 >= w);  /* (a mask: no branch) */                                            \
                                                                                                                      \
				x = (x + 16) & ~wr_;                                                                                  \
				ra_ += PX_PS & wr_;                                                                                   \
				rb_ += PX_PS & wr_;                                                                                   \
				ro_ += ds & wr_;                                                                                      \
			}                                                                                                         \
		}                                                                                                             \
	}
	/* (uni: p'1 read from p'0 - unused by default, times w1 = 0 in the explicit case) */
	p1 = bi ? p1 : p0;
	if (__builtin_expect(wp->mode < 2, 1)) {
		/* (the default weights: the layouts by masks, one branch each) */
		const int l16 = ((w & 15) == 0) & (o == 0) & !((h & 1) & ((w & 16) != 0));
		const int l8 = (w <= 8) & (o + (unsigned)w <= 16) & ((h & 1) == 0);

		if (l16) {
			if (bi)
				WP_L16(WP_M1)
			else
				WP_L16(WP_M0)
		} else if (l8) {
			if (bi)
				WP_L8(WP_M1)
			else
				WP_L8(WP_M0)
		} else if (bi)
			WP_LG(WP_M1)
		else
			WP_LG(WP_M0)
	} else {
		/* the explicit weights (rare): the constant 8192 (w0 + w1) + (o0 + o1 + 1) << log2wd for bi, 8192 w0 +
		   rounding for uni; by the general loop */
		const int sh = bi ? wp->log2wd + 1 : wp->log2wd;
		const int k = bi ? 8192 * (wp->w0 + wp->w1) + (wp->o0 + wp->o1 + 1) * (1 << wp->log2wd)
		                 : 8192 * wp->w0 + (1 << (wp->log2wd - 1));
		const qw kk = spu_splats(k);
		const qh w0 = spu_splats((short)wp->w0), w1 = spu_splats((short)(bi ? wp->w1 : 0));
		const qh oo = spu_splats((short)(bi ? 0 : wp->o0));

		WP_LG(WP_M2)
	}
#undef WP_LG
#undef WP_L8
#undef WP_L16
#undef WP_M2
#undef WP_M1
#undef WP_M0
}


#endif
