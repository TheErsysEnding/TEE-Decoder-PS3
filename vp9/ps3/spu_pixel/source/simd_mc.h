/* TEE VP9 SPU Test, pixel SPU: inter prediction with SIMD (included by main.c: on the SPU, and in the Mac model with
   TVP9_MAC_SIMD on the stand-ins of mac/spu_stub/simd).

   libvpx's vpx_convolve8 bit for bit: an output is (the sum of 8 taps + 64) >> 7, clipped to 0..255, in two passes, the
   first one's result (h + 7 rows) clipped to 8 bits. A block runs copy / H / V / H+V as its subpel position needs: with
   libvpx's kernels at position 0 being {0, 0, 0, 128, 0, 0, 0, 0} that is the same as always running both passes. The
   sums are exact integers (|sum| < 2^16), so the order in which the taps are added is free.

   16 outputs at a time (a group). The SPU multiplies four 16-bit pairs per instruction (mpya: the odd (low) halfwords
   of the words, plus a third operand; mpyhha: the even (high) ones, adding into its target), so a group is four
   accumulators of four outputs each. With the taps doubled the 32-bit sum is w = 2 * sum + 128, and the clipped result
   is byte 2 of w when byte 1 is 0x00, 255 when it is 0x01 and 0 when it is 0xFF (libvpx's kernels keep -2^16 < w < 2^17).
   Two shuffles pick both bytes of all 16 words, three instructions choose.

   (M3.1, leaf 2.3.1) The schedule:
   - every loop computes a pair of groups (A, B: eight independent multiply chains, as the multiplier's latency of 7
     needs), A and B each with its own input and output address, both moving by the same steps. One prediction: B is
     the group after A (the next row, the next column); U and V of a chroma prediction (mc_run_uv, same position, kernel
     and size): A is U's group, B is V's - half the set-up, and small blocks get eight chains instead of four. No loop
     has an inner loop or a branch inside; a pass is one loop (64 wide: two strips of 32 columns).
   - the horizontal passes use mpya only: the even outputs' tap t takes the low halfwords of the samples t - 1..t + 6
     (17 shuffles for a group of 16 instead of 16 + two register copies for mpyhha's in-place sums); the vertical passes
     start their mpyhha chains with an mpya on a shuffled first row (no register copies either).
   - the last pass writes into the block (with the average of the second reference), no copy loop after it; a copy
     (no subpel) goes from the window into the block in one loop.
   - set-up: the taps come as 8 bytes of one quadword (mc_k1, made once), widened and doubled, splatted by 8 shuffles;
     the patterns are loads.

   Layouts: a window row starts 16-byte aligned, o (0..15) is the offset of the first sample a pass needs. Between the
   passes the rows are packed: w bytes each, back to back, so a 16-byte group is 4 rows of a 4-wide block, 2 rows of an
   8-wide one or 16 columns of a wider row. A pass may read up to 5 rows beyond its window (the 16-wide passes' last
   turn: up to three) and compute rows the next pass never reads (into mc_t); it writes the block only where the block
   is. */

typedef vec_uchar16 qb;
typedef vec_short8 qh;
typedef vec_int4 qw;

/* a pass: a call of its own, its loop scheduled by the list scheduler (-fmodulo-sched doubled or tripled some loops'
   code for a few percent) */
#ifdef __SPU__
#define MC_PASS_ATTR __attribute__((noinline, optimize("no-modulo-sched")))
#else
#define MC_PASS_ATTR __attribute__((noinline))
#endif

static qb mc_pat[17];                       /* P_k = mc_pat[k + 1], k = -1..15: halfword i = (0x80, k + i) (P_-1: lane 0 0x8080) */
static qb mc_q4[9];                         /* Q_k = mc_q4[k + 1], k = -1..7: (0x80, k + i) and (0x80, 16 + k + i), i = 0..3 */
static qb mc_pk, mc_lo, mc_hi, mc_ident, mc_m4;
static qb mc_get8[2], mc_put8[2][2];        /* w = 8 at offset 0 / 8 in a quadword: two rows' bytes; one row back */
static qb mc_get4[4], mc_put4[4][4];        /* w = 4 at offset 0 / 4 / 8 / 12 */
static vec_char16 mc_k1[4][8];              /* libvpx's four kernels as bytes: [filter][position / 2], the even position in
                                               bytes 0..7, the odd one in 8..15 (position 0's 128 does not fit: never used) */
static uint8_t mc_t[72 * 64 + 64] __attribute__((aligned(16)));   /* the packed rows between the passes */
static qb mc_scratch[2];                    /* the w >= 16 passes' first turn: the finish of no pair */
#define MC_TV    2048                       /* mc_run_uv: the V plane's rows between the passes (w <= 32: up to 1248 bytes) */
#define MC_DUMMY 4096                       /* the second group of a single 4x4: four rows at the block's stride, unused */
#if PIX_CDEC
static uint8_t mc_t2[64 * 64 + 64] __attribute__((aligned(16)));   /* (the C decode's 32x32 transform rows: the test
                                                                      variant with TVP9_PIX_C_DECODE) */
#endif

static void mc_init(void)
{
	static const int16_t (*const kt[4])[SUBPEL_TAPS] = { vp9_sub_pel_filters_8, vp9_sub_pel_filters_8lp,
	                                                       vp9_sub_pel_filters_8s, vp9_bilinear_filters };
	int k, i, x, f;

	for (k = 0; k < 17; k++)
		for (i = 0; i < 8; i++) {
			((uint8_t *)&mc_pat[k])[2 * i] = 0x80;
			((uint8_t *)&mc_pat[k])[2 * i + 1] = (uint8_t)(k - 1 + i < 0 ? 0x80 : k - 1 + i);
		}
	for (k = 0; k < 9; k++)
		for (i = 0; i < 4; i++) {
			((uint8_t *)&mc_q4[k])[2 * i] = ((uint8_t *)&mc_q4[k])[8 + 2 * i] = 0x80;
			((uint8_t *)&mc_q4[k])[2 * i + 1] = (uint8_t)(k - 1 + i < 0 ? 0x80 : k - 1 + i);
			((uint8_t *)&mc_q4[k])[8 + 2 * i + 1] = (uint8_t)(k - 1 + i < 0 ? 0x80 : 16 + k - 1 + i);
		}
	/* x = shuffle(a0, a1): bytes 0..7 the value bytes (byte 2 of the words) of outputs 0..7, bytes 8..15 the flag bytes */
	for (i = 0; i < 4; i++) {
		((uint8_t *)&mc_pk)[2 * i] = (uint8_t)(4 * i + 2);
		((uint8_t *)&mc_pk)[2 * i + 1] = (uint8_t)(16 + 4 * i + 2);
		((uint8_t *)&mc_pk)[8 + 2 * i] = (uint8_t)(4 * i + 1);
		((uint8_t *)&mc_pk)[8 + 2 * i + 1] = (uint8_t)(16 + 4 * i + 1);
	}
	for (i = 0; i < 16; i++) {
		((uint8_t *)&mc_ident)[i] = (uint8_t)i;
		((uint8_t *)&mc_lo)[i] = (uint8_t)(i < 8 ? i : 8 + i);          /* 0..7, 16..23 */
		((uint8_t *)&mc_hi)[i] = (uint8_t)(i < 8 ? 8 + i : 16 + i);     /* 8..15, 24..31 */
		((uint8_t *)&mc_m4)[i] = (uint8_t)(i < 4 ? i : i < 8 ? 12 + i : 0x80);
	}
	for (x = 0; x < 2; x++)
		for (i = 0; i < 16; i++) {
			((uint8_t *)&mc_get8[x])[i] = (uint8_t)(i < 8 ? 8 * x + i : 16 + 8 * x + i - 8);
			for (k = 0; k < 2; k++)
				((uint8_t *)&mc_put8[x][k])[i] = (uint8_t)(i >= 8 * x && i < 8 * x + 8 ? 8 * k + i - 8 * x : 16 + i);
		}
	for (x = 0; x < 4; x++)
		for (i = 0; i < 16; i++) {
			((uint8_t *)&mc_get4[x])[i] = (uint8_t)(i < 4 ? 4 * x + i : i < 8 ? 16 + 4 * x + i - 4 : 0x80);
			for (k = 0; k < 4; k++)
				((uint8_t *)&mc_put4[x][k])[i] = (uint8_t)(i >= 4 * x && i < 4 * x + 4 ? 4 * k + i - 4 * x : 16 + i);
		}
	for (f = 0; f < 4; f++)
		for (k = 0; k < 16; k++)
			for (i = 0; i < 8; i++)
				((int8_t *)&mc_k1[f][k >> 1])[(k & 1) * 8 + i] = (int8_t)kt[f][k][i];
}

/* the doubled taps of kernel f at subpel position p, as halfwords */
static inline __attribute__((always_inline)) qh mc_kern(int f, int p)
{
	const qh v = spu_extend((vec_char16)spu_shuffle((qb)mc_k1[f][p >> 1], (qb)mc_k1[f][p >> 1], mc_pat[1 + 8 * (p & 1)]));

	return spu_add(v, v);
}

/* four accumulators (outputs 0,2,4,6 / 1,3,5,7 / 8,10,12,14 / 9,11,13,15) -> 16 clipped bytes */
static inline __attribute__((always_inline)) qb mc_finish(qw a0, qw a1, qw a2, qw a3, qb pk, qb lo, qb hi)
{
	const qb x = spu_shuffle((qb)a0, (qb)a1, pk), y = spu_shuffle((qb)a2, (qb)a3, pk);
	const qb v = spu_shuffle(x, y, lo), g = spu_shuffle(x, y, hi);
	const qb zero = spu_splats((unsigned char)0);

	return spu_sel(spu_cmpgt((vec_char16)g, (vec_char16)zero), v, spu_cmpeq(g, zero));
}

/* the eight doubled taps of a kernel row (kv) splatted, the rounding, the finish's patterns */
#define MC_SPLAT(t) ((qb)spu_splats((unsigned short)((2 * (t)) << 8 | (2 * (t) + 1))))
#define MC_COEFS(kv)                                                                                                  \
	const qb kb_ = (qb)(kv);                                                                                          \
	const qh c0 = (qh)spu_shuffle(kb_, kb_, MC_SPLAT(0)), c1 = (qh)spu_shuffle(kb_, kb_, MC_SPLAT(1));                \
	const qh c2 = (qh)spu_shuffle(kb_, kb_, MC_SPLAT(2)), c3 = (qh)spu_shuffle(kb_, kb_, MC_SPLAT(3));                \
	const qh c4 = (qh)spu_shuffle(kb_, kb_, MC_SPLAT(4)), c5 = (qh)spu_shuffle(kb_, kb_, MC_SPLAT(5));                \
	const qh c6 = (qh)spu_shuffle(kb_, kb_, MC_SPLAT(6)), c7 = (qh)spu_shuffle(kb_, kb_, MC_SPLAT(7));                \
	const qw rnd = spu_splats((int)128);                                                                              \
	const qb pk = mc_pk, lo = mc_lo, hi = mc_hi

/* tap t of a group g (accumulators g0..g3): mpya on the four vectors */
#define MC_TAP(g, C, V0, V1, V2, V3)                                                                                  \
	g##0 = spu_madd(V0, C, g##0);                                                                                     \
	g##1 = spu_madd(V1, C, g##1);                                                                                     \
	g##2 = spu_madd(V2, C, g##2);                                                                                     \
	g##3 = spu_madd(V3, C, g##3)
#define MC_TAP0(g, V0, V1, V2, V3)                                                                                    \
	qw g##0 = spu_madd(V0, c0, rnd), g##1 = spu_madd(V1, c0, rnd), g##2 = spu_madd(V2, c0, rnd);                      \
	qw g##3 = spu_madd(V3, c0, rnd)
#define MC_TAP0S(g, V0, V1, V2, V3)                                                                                   \
	g##0 = spu_madd(V0, c0, rnd);                                                                                     \
	g##1 = spu_madd(V1, c0, rnd);                                                                                     \
	g##2 = spu_madd(V2, c0, rnd);                                                                                     \
	g##3 = spu_madd(V3, c0, rnd)
/* the same for the vertical passes: g0 and g2 (the even columns) take the high halfwords (mpyhha) */
#define MC_TAPV(g, C, V0, V1)                                                                                         \
	g##0 = spu_mhhadd(V0, C, g##0);                                                                                   \
	g##1 = spu_madd(V0, C, g##1);                                                                                     \
	g##2 = spu_mhhadd(V1, C, g##2);                                                                                   \
	g##3 = spu_madd(V1, C, g##3)

/* ---- the sinks: where a pair of groups (va, vb) goes ---------------------------------------------------------------
   MC_SQ   a quadword each (rows between the passes, or block rows of w >= 16: 16-aligned); MC_SQA averaged with what
           is there (the second reference);
   MC_S8   two block rows of 8 each (da, da + ds: 16-aligned rows, the block at 8 * x in them), averaged with what is
           there where am is all ones (avgb(v, v) = v elsewhere: the 8- and 4-wide passes keep one function for both);
   MC_S4   four block rows of 4 each (at 4 * x). Both groups' rows are read before either is written. */
enum { MC_SQ, MC_SQA, MC_S8, MC_S4 };

#define MC_PUTPAT(sink, x)                                                                                            \
	const qb g_ = (sink) == MC_S4 ? mc_get4[x] : mc_get8[(x) & 1];                                                    \
	const qb s0_ = (sink) == MC_S4 ? mc_put4[x][0] : mc_put8[(x) & 1][0];                                             \
	const qb s1_ = (sink) == MC_S4 ? mc_put4[x][1] : mc_put8[(x) & 1][1];                                             \
	const qb s2_ = (sink) == MC_S4 ? mc_put4[x][2] : s0_, s3_ = (sink) == MC_S4 ? mc_put4[x][3] : s1_

static inline __attribute__((always_inline)) void mc_sink(qb va, qb vb, uint8_t *da, uint8_t *db, int ds, qb g, qb s0, qb s1,
                                                          qb s2, qb s3, qb lo, qb am, const int sink)
{
	if (sink == MC_SQ) {
		*(qb *)da = va;
		*(qb *)db = vb;
	} else if (sink == MC_SQA) {
		const qb xa = *(qb *)da, xb = *(qb *)db;

		*(qb *)da = spu_avg(va, xa);
		*(qb *)db = spu_avg(vb, xb);
	} else if (sink == MC_S8) {
		qb *a0 = (qb *)da, *a1 = (qb *)(da + ds), *b0 = (qb *)db, *b1 = (qb *)(db + ds);
		const qb xa0 = *a0, xa1 = *a1, xb0 = *b0, xb1 = *b1;

		va = spu_avg(va, spu_sel(va, spu_shuffle(xa0, xa1, g), am));
		vb = spu_avg(vb, spu_sel(vb, spu_shuffle(xb0, xb1, g), am));
		*a0 = spu_shuffle(va, xa0, s0);
		*a1 = spu_shuffle(va, xa1, s1);
		*b0 = spu_shuffle(vb, xb0, s0);
		*b1 = spu_shuffle(vb, xb1, s1);
	} else {
		qb *a0 = (qb *)da, *a1 = (qb *)(da + ds), *a2 = (qb *)(da + 2 * ds), *a3 = (qb *)(da + 3 * ds);
		qb *b0 = (qb *)db, *b1 = (qb *)(db + ds), *b2 = (qb *)(db + 2 * ds), *b3 = (qb *)(db + 3 * ds);
		const qb xa0 = *a0, xa1 = *a1, xa2 = *a2, xa3 = *a3, xb0 = *b0, xb1 = *b1, xb2 = *b2, xb3 = *b3;

		va = spu_avg(va, spu_sel(va, spu_shuffle(spu_shuffle(xa0, xa1, g), spu_shuffle(xa2, xa3, g), lo), am));
		vb = spu_avg(vb, spu_sel(vb, spu_shuffle(spu_shuffle(xb0, xb1, g), spu_shuffle(xb2, xb3, g), lo), am));
		*a0 = spu_shuffle(va, xa0, s0);
		*a1 = spu_shuffle(va, xa1, s1);
		*a2 = spu_shuffle(va, xa2, s2);
		*a3 = spu_shuffle(va, xa3, s3);
		*b0 = spu_shuffle(vb, xb0, s0);
		*b1 = spu_shuffle(vb, xb1, s1);
		*b2 = spu_shuffle(vb, xb2, s2);
		*b3 = spu_shuffle(vb, xb3, s3);
	}
}

/* ---- the horizontal pass, w >= 16 ------------------------------------------------------------------------------------
   A group: 16 outputs of a row from x (its samples 0..15, the window's bytes o.. of three quadwords) and y (16..31).
   V_k (k = -1..15) = samples k..k+7 as halfwords; outputs 2j / 2j + 1 take, at tap t, the low halfword of V_t-1 / V_t
   (outputs 8.. those of V_t+7 / V_t+8) */
#define H16_VECS(V, X, Y)                                                                                             \
	const qh V##m1 = (qh)spu_shuffle(X, Y, pm1), V##0 = (qh)spu_shuffle(X, Y, p0), V##1 = (qh)spu_shuffle(X, Y, p1);  \
	const qh V##2 = (qh)spu_shuffle(X, Y, p2), V##3 = (qh)spu_shuffle(X, Y, p3), V##4 = (qh)spu_shuffle(X, Y, p4);    \
	const qh V##5 = (qh)spu_shuffle(X, Y, p5), V##6 = (qh)spu_shuffle(X, Y, p6), V##7 = (qh)spu_shuffle(X, Y, p7);    \
	const qh V##8 = (qh)spu_shuffle(X, Y, p8), V##9 = (qh)spu_shuffle(X, Y, p9), V##10 = (qh)spu_shuffle(X, Y, p10);  \
	const qh V##11 = (qh)spu_shuffle(X, Y, p11), V##12 = (qh)spu_shuffle(X, Y, p12);                                   \
	const qh V##13 = (qh)spu_shuffle(X, Y, p13), V##14 = (qh)spu_shuffle(X, Y, p14);                                   \
	const qh V##15 = (qh)spu_shuffle(X, Y, p15)
#define H16_PAIR(A, B)                                                                                                \
	MC_TAP0S(a, A##m1, A##0, A##7, A##8);                                                                              \
	MC_TAP0S(b, B##m1, B##0, B##7, B##8);                                                                              \
	MC_TAP(a, c1, A##0, A##1, A##8, A##9);                                                                            \
	MC_TAP(b, c1, B##0, B##1, B##8, B##9);                                                                            \
	MC_TAP(a, c2, A##1, A##2, A##9, A##10);                                                                           \
	MC_TAP(b, c2, B##1, B##2, B##9, B##10);                                                                           \
	MC_TAP(a, c3, A##2, A##3, A##10, A##11);                                                                          \
	MC_TAP(b, c3, B##2, B##3, B##10, B##11);                                                                          \
	MC_TAP(a, c4, A##3, A##4, A##11, A##12);                                                                          \
	MC_TAP(b, c4, B##3, B##4, B##11, B##12);                                                                          \
	MC_TAP(a, c5, A##4, A##5, A##12, A##13);                                                                          \
	MC_TAP(b, c5, B##4, B##5, B##12, B##13);                                                                          \
	MC_TAP(a, c6, A##5, A##6, A##13, A##14);                                                                          \
	MC_TAP(b, c6, B##5, B##6, B##13, B##14);                                                                          \
	MC_TAP(a, c7, A##6, A##7, A##14, A##15);                                                                          \
	MC_TAP(b, c7, B##6, B##7, B##14, B##15)

/* n pairs: A's row quadwords at pa, its 16 outputs to oa; B's at pb, ob; all move by dp / dq a pair. Software pipelined:
   turn i finishes pair i - 1 (turn 0: no pair, into mc_scratch) while pair i's taps run; turn n's taps (on the
   quadwords after the last pair's) are not used */
static inline __attribute__((always_inline)) void mc_h16_k(const uint8_t *pa, const uint8_t *pb, int dp, uint8_t *oa, uint8_t *ob,
                                                           int dq, int n, qb rot, qh kv, const int sink)
{
	MC_COEFS(kv);
	const qb pm1 = mc_pat[0], p0 = mc_pat[1], p1 = mc_pat[2], p2 = mc_pat[3], p3 = mc_pat[4], p4 = mc_pat[5];
	const qb p5 = mc_pat[6], p6 = mc_pat[7], p7 = mc_pat[8], p8 = mc_pat[9], p9 = mc_pat[10], p10 = mc_pat[11];
	const qb p11 = mc_pat[12], p12 = mc_pat[13], p13 = mc_pat[14], p14 = mc_pat[15], p15 = mc_pat[16];
	const int bi = (int)(pb - pa), bo = (int)(ob - oa);
	/* (pixel-4k60) MC_SQ: turn 0 writes its finish of no pair into pair 0's own outputs, which turn 1 writes again
	   (the outputs are not the window: nothing reads them in between) - B's outputs are then always sa + bo, stored
	   with bo as the index (no sb to keep); MC_SQA (which reads what is there) still finishes turn 0 into mc_scratch */
	uint8_t *sa = sink == MC_SQ ? oa : (uint8_t *)&mc_scratch[0], *sb = (uint8_t *)&mc_scratch[1];
	qw a0 = rnd, a1 = rnd, a2 = rnd, a3 = rnd, b0 = rnd, b1 = rnd, b2 = rnd, b3 = rnd;
	/* (agent-mc) the turn's rotated quadwords come from the turn before: their loads and rotations fill the odd
	   slots beside the taps (the last turn loads a turn beyond: unused) */
	const qb *q0a = (const qb *)pa, *q0b = (const qb *)(pa + bi);
	qb xa = spu_shuffle(q0a[0], q0a[1], rot), ya = spu_shuffle(q0a[1], q0a[2], rot);
	qb xb = spu_shuffle(q0b[0], q0b[1], rot), yb = spu_shuffle(q0b[1], q0b[2], rot);
	/* (pixel-4k60) B's quadwords by index registers (lqx, no pa + bi a turn), the loop's end by pa (no counter) */
	int bi16 = bi + 16, bi32 = bi + 32;
	const uint8_t *const pe = pa + n * dp;

	__asm__("" : "+r"(bi16));
	__asm__("" : "+r"(bi32));
	while (pa != pe) {
		const qb fa = mc_finish(a0, a1, a2, a3, pk, lo, hi), fb = mc_finish(b0, b1, b2, b3, pk, lo, hi);
		H16_VECS(A, xa, ya);
		H16_VECS(B, xb, yb);
		mc_sink(fa, fb, sa, sink == MC_SQ ? sa + bo : sb, 0, lo, lo, lo, lo, lo, lo, lo, sink);
		pa += dp;
		{
			const qb *qa = (const qb *)pa;
			const qb b0q = *(const qb *)(pa + bi), b1q = *(const qb *)(pa + bi16), b2q = *(const qb *)(pa + bi32);

			xa = spu_shuffle(qa[0], qa[1], rot);
			ya = spu_shuffle(qa[1], qa[2], rot);
			xb = spu_shuffle(b0q, b1q, rot);
			yb = spu_shuffle(b1q, b2q, rot);
		}
		H16_PAIR(A, B);
		sa = oa;
		sb = oa + bo;
		oa += dq;
	}
	/* (agent-mc) the last pair's finish after the loop: no turn of taps that nobody uses */
	mc_sink(mc_finish(a0, a1, a2, a3, pk, lo, hi), mc_finish(b0, b1, b2, b3, pk, lo, hi), sa, sink == MC_SQ ? sa + bo : sb, 0,
	        lo, lo, lo, lo, lo, lo, lo, sink);
}

static MC_PASS_ATTR void mc_h16(const uint8_t *pa, const uint8_t *pb, int dp, uint8_t *oa, uint8_t *ob, int dq, int n,
                                             qb rot, qh kv)
{
	mc_h16_k(pa, pb, dp, oa, ob, dq, n, rot, kv, MC_SQ);
}

#if !PIX_MC2                                /* (agent-mc: mc2_strip16 averages through mc_h16t below) */
static MC_PASS_ATTR void mc_h16a(const uint8_t *pa, const uint8_t *pb, int dp, uint8_t *oa, uint8_t *ob, int dq, int n,
                                              qb rot, qh kv)
{
	mc_h16_k(pa, pb, dp, oa, ob, dq, n, rot, kv, MC_SQA);
}
#endif

/* ---- the horizontal pass, w = 8: a group is two rows (8 outputs each), V_k from each row's two quadwords ------------ */
#define H9_VECS(V, X, Y)                                                                                              \
	const qh V##m1 = (qh)spu_shuffle(X, Y, rm1), V##0 = (qh)spu_shuffle(X, Y, r0), V##1 = (qh)spu_shuffle(X, Y, r1);  \
	const qh V##2 = (qh)spu_shuffle(X, Y, r2), V##3 = (qh)spu_shuffle(X, Y, r3), V##4 = (qh)spu_shuffle(X, Y, r4);    \
	const qh V##5 = (qh)spu_shuffle(X, Y, r5), V##6 = (qh)spu_shuffle(X, Y, r6), V##7 = (qh)spu_shuffle(X, Y, r7)
/* a pair of groups, each from two vector sets L (outputs 0..7) and H (8..15) of V_-1..V_7 */
#define H9_PAIR(LA, HA, LB, HB)                                                                                       \
	MC_TAP0(a, LA##m1, LA##0, HA##m1, HA##0);                                                                         \
	MC_TAP0(b, LB##m1, LB##0, HB##m1, HB##0);                                                                         \
	MC_TAP(a, c1, LA##0, LA##1, HA##0, HA##1);                                                                        \
	MC_TAP(b, c1, LB##0, LB##1, HB##0, HB##1);                                                                        \
	MC_TAP(a, c2, LA##1, LA##2, HA##1, HA##2);                                                                        \
	MC_TAP(b, c2, LB##1, LB##2, HB##1, HB##2);                                                                        \
	MC_TAP(a, c3, LA##2, LA##3, HA##2, HA##3);                                                                        \
	MC_TAP(b, c3, LB##2, LB##3, HB##2, HB##3);                                                                        \
	MC_TAP(a, c4, LA##3, LA##4, HA##3, HA##4);                                                                        \
	MC_TAP(b, c4, LB##3, LB##4, HB##3, HB##4);                                                                        \
	MC_TAP(a, c5, LA##4, LA##5, HA##4, HA##5);                                                                        \
	MC_TAP(b, c5, LB##4, LB##5, HB##4, HB##5);                                                                        \
	MC_TAP(a, c6, LA##5, LA##6, HA##5, HA##6);                                                                        \
	MC_TAP(b, c6, LB##5, LB##6, HB##5, HB##6);                                                                        \
	MC_TAP(a, c7, LA##6, LA##7, HA##6, HA##7);                                                                        \
	MC_TAP(b, c7, LB##6, LB##7, HB##6, HB##7)

/* A's two rows at pa, pa + span; B's at pb; ds, x: the block rows of the sinks MC_S8 / MC_S8A */
static inline __attribute__((always_inline)) void mc_h8_k(const uint8_t *pa, const uint8_t *pb, int dp, int span, uint8_t *oa,
                                                          uint8_t *ob, int dq, int n, int o, qh kv, int ds, int x, qb am, const int sink)
{
	MC_COEFS(kv);
	const unsigned short ou = (unsigned short)o;
	const qb rm1 = (qb)spu_add((vec_ushort8)mc_pat[0], ou), r0 = (qb)spu_add((vec_ushort8)mc_pat[1], ou);
	const qb r1 = (qb)spu_add((vec_ushort8)mc_pat[2], ou), r2 = (qb)spu_add((vec_ushort8)mc_pat[3], ou);
	const qb r3 = (qb)spu_add((vec_ushort8)mc_pat[4], ou), r4 = (qb)spu_add((vec_ushort8)mc_pat[5], ou);
	const qb r5 = (qb)spu_add((vec_ushort8)mc_pat[6], ou), r6 = (qb)spu_add((vec_ushort8)mc_pat[7], ou);
	const qb r7 = (qb)spu_add((vec_ushort8)mc_pat[8], ou);
	MC_PUTPAT(sink, x);
	const int bi = (int)(pb - pa), bo = (int)(ob - oa);
	int i;

	for (i = 0; i < n; i++, pa += dp, oa += dq) {
		const uint8_t *sa = pa, *sb = pa + bi;
		const qb a00 = *(const qb *)sa, a01 = *(const qb *)(sa + 16), a10 = *(const qb *)(sa + span);
		const qb a11 = *(const qb *)(sa + span + 16);
		const qb b00 = *(const qb *)sb, b01 = *(const qb *)(sb + 16), b10 = *(const qb *)(sb + span);
		const qb b11 = *(const qb *)(sb + span + 16);
		H9_VECS(LA, a00, a01);
		H9_VECS(HA, a10, a11);
		H9_VECS(LB, b00, b01);
		H9_VECS(HB, b10, b11);
		H9_PAIR(LA, HA, LB, HB);
		mc_sink(mc_finish(a0, a1, a2, a3, pk, lo, hi), mc_finish(b0, b1, b2, b3, pk, lo, hi), oa, oa + bo, ds, g_, s0_,
		        s1_, s2_, s3_, lo, am, sink);
	}
}

/* (agent-mc) H9_PAIR into the accumulators of the turn before (assignments: the software pipelined pass) */
#define H9_PAIRS(LA, HA, LB, HB)                                                                                      \
	MC_TAP0S(a, LA##m1, LA##0, HA##m1, HA##0);                                                                        \
	MC_TAP0S(b, LB##m1, LB##0, HB##m1, HB##0);                                                                        \
	MC_TAP(a, c1, LA##0, LA##1, HA##0, HA##1);                                                                        \
	MC_TAP(b, c1, LB##0, LB##1, HB##0, HB##1);                                                                        \
	MC_TAP(a, c2, LA##1, LA##2, HA##1, HA##2);                                                                        \
	MC_TAP(b, c2, LB##1, LB##2, HB##1, HB##2);                                                                        \
	MC_TAP(a, c3, LA##2, LA##3, HA##2, HA##3);                                                                        \
	MC_TAP(b, c3, LB##2, LB##3, HB##2, HB##3);                                                                        \
	MC_TAP(a, c4, LA##3, LA##4, HA##3, HA##4);                                                                        \
	MC_TAP(b, c4, LB##3, LB##4, HB##3, HB##4);                                                                        \
	MC_TAP(a, c5, LA##4, LA##5, HA##4, HA##5);                                                                        \
	MC_TAP(b, c5, LB##4, LB##5, HB##4, HB##5);                                                                        \
	MC_TAP(a, c6, LA##5, LA##6, HA##5, HA##6);                                                                        \
	MC_TAP(b, c6, LB##5, LB##6, HB##5, HB##6);                                                                        \
	MC_TAP(a, c7, LA##6, LA##7, HA##6, HA##7);                                                                        \
	MC_TAP(b, c7, LB##6, LB##7, HB##6, HB##7)

/* (agent-mc) mc_h8_k for the packed rows (MC_SQ) software pipelined as mc_h16_k: turn i finishes pair i - 1 (turn 0
   into mc_scratch) while pair i's taps run, and loads the quadwords of turn i + 1 (the last turn's: unused) */
static inline __attribute__((always_inline)) void mc_h8_kq(const uint8_t *pa, const uint8_t *pb, int dp, int span, uint8_t *oa,
                                                           uint8_t *ob, int dq, int n, int o, qh kv)
{
	MC_COEFS(kv);
	const unsigned short ou = (unsigned short)o;
	const qb rm1 = (qb)spu_add((vec_ushort8)mc_pat[0], ou), r0 = (qb)spu_add((vec_ushort8)mc_pat[1], ou);
	const qb r1 = (qb)spu_add((vec_ushort8)mc_pat[2], ou), r2 = (qb)spu_add((vec_ushort8)mc_pat[3], ou);
	const qb r3 = (qb)spu_add((vec_ushort8)mc_pat[4], ou), r4 = (qb)spu_add((vec_ushort8)mc_pat[5], ou);
	const qb r5 = (qb)spu_add((vec_ushort8)mc_pat[6], ou), r6 = (qb)spu_add((vec_ushort8)mc_pat[7], ou);
	const qb r7 = (qb)spu_add((vec_ushort8)mc_pat[8], ou);
	const int bi = (int)(pb - pa), bo = (int)(ob - oa);
	qb a00 = *(const qb *)pa, a01 = *(const qb *)(pa + 16), a10 = *(const qb *)(pa + span), a11 = *(const qb *)(pa + span + 16);
	qb b00 = *(const qb *)(pa + bi), b01 = *(const qb *)(pa + bi + 16), b10 = *(const qb *)(pa + bi + span);
	qb b11 = *(const qb *)(pa + bi + span + 16);
	int i;

	for (i = 0; i < n; i++, oa += dq) {
		H9_VECS(LA, a00, a01);
		H9_VECS(HA, a10, a11);
		H9_VECS(LB, b00, b01);
		H9_VECS(HB, b10, b11);
		pa += dp;
		a00 = *(const qb *)pa;
		a01 = *(const qb *)(pa + 16);
		a10 = *(const qb *)(pa + span);
		a11 = *(const qb *)(pa + span + 16);
		b00 = *(const qb *)(pa + bi);
		b01 = *(const qb *)(pa + bi + 16);
		b10 = *(const qb *)(pa + bi + span);
		b11 = *(const qb *)(pa + bi + span + 16);
		H9_PAIR(LA, HA, LB, HB);
		mc_sink(mc_finish(a0, a1, a2, a3, pk, lo, hi), mc_finish(b0, b1, b2, b3, pk, lo, hi), oa, oa + bo, 0, lo, lo, lo, lo,
		        lo, lo, lo, MC_SQ);
	}
}

/* ---- the horizontal pass, w = 4: a group is four rows (4 outputs each), each row rotated to its first sample ------- */
static inline __attribute__((always_inline)) void mc_h4_k(const uint8_t *pa, const uint8_t *pb, int dp, int span, uint8_t *oa,
                                                          uint8_t *ob, int dq, int n, qb rot, qh kv, int ds, int x, qb am, const int sink)
{
	MC_COEFS(kv);
	const qb rm1 = mc_q4[0], r0 = mc_q4[1], r1 = mc_q4[2], r2 = mc_q4[3], r3 = mc_q4[4], r4 = mc_q4[5], r5 = mc_q4[6];
	const qb r6 = mc_q4[7], r7 = mc_q4[8];
	MC_PUTPAT(sink, x);
	const int bi = (int)(pb - pa), bo = (int)(ob - oa), s2 = 2 * span, s3 = 3 * span;
	int i;

	for (i = 0; i < n; i++, pa += dp, oa += dq) {
		const uint8_t *sa = pa, *sb = pa + bi;
		const qb xa0 = spu_shuffle(*(const qb *)sa, *(const qb *)(sa + 16), rot);
		const qb xa1 = spu_shuffle(*(const qb *)(sa + span), *(const qb *)(sa + span + 16), rot);
		const qb xa2 = spu_shuffle(*(const qb *)(sa + s2), *(const qb *)(sa + s2 + 16), rot);
		const qb xa3 = spu_shuffle(*(const qb *)(sa + s3), *(const qb *)(sa + s3 + 16), rot);
		const qb xb0 = spu_shuffle(*(const qb *)sb, *(const qb *)(sb + 16), rot);
		const qb xb1 = spu_shuffle(*(const qb *)(sb + span), *(const qb *)(sb + span + 16), rot);
		const qb xb2 = spu_shuffle(*(const qb *)(sb + s2), *(const qb *)(sb + s2 + 16), rot);
		const qb xb3 = spu_shuffle(*(const qb *)(sb + s3), *(const qb *)(sb + s3 + 16), rot);
		H9_VECS(LA, xa0, xa1);
		H9_VECS(HA, xa2, xa3);
		H9_VECS(LB, xb0, xb1);
		H9_VECS(HB, xb2, xb3);
		H9_PAIR(LA, HA, LB, HB);
		mc_sink(mc_finish(a0, a1, a2, a3, pk, lo, hi), mc_finish(b0, b1, b2, b3, pk, lo, hi), oa, oa + bo, ds, g_, s0_,
		        s1_, s2_, s3_, lo, am, sink);
	}
}

/* ---- the vertical pass, w >= 16, on rows rs bytes apart (packed rows, or the window itself) ----------------------- */
#define V16_VECS(Z, T)                                                                                                \
	const qb Z##x0 = *(const qb *)(T), Z##x1 = *(const qb *)((T) + rs), Z##x2 = *(const qb *)((T) + r2);              \
	const qb Z##x3 = *(const qb *)((T) + r3), Z##x4 = *(const qb *)((T) + r4), Z##x5 = *(const qb *)((T) + r5);       \
	const qb Z##x6 = *(const qb *)((T) + r6), Z##x7 = *(const qb *)((T) + r7);                                        \
	const qh Z##ls = (qh)spu_shuffle(Z##x0, Z##x0, pm1), Z##hs = (qh)spu_shuffle(Z##x0, Z##x0, p7);                   \
	const qh Z##l0 = (qh)spu_shuffle(Z##x0, Z##x0, p0), Z##h0 = (qh)spu_shuffle(Z##x0, Z##x0, p8);                    \
	const qh Z##l1 = (qh)spu_shuffle(Z##x1, Z##x1, p0), Z##h1 = (qh)spu_shuffle(Z##x1, Z##x1, p8);                    \
	const qh Z##l2 = (qh)spu_shuffle(Z##x2, Z##x2, p0), Z##h2 = (qh)spu_shuffle(Z##x2, Z##x2, p8);                    \
	const qh Z##l3 = (qh)spu_shuffle(Z##x3, Z##x3, p0), Z##h3 = (qh)spu_shuffle(Z##x3, Z##x3, p8);                    \
	const qh Z##l4 = (qh)spu_shuffle(Z##x4, Z##x4, p0), Z##h4 = (qh)spu_shuffle(Z##x4, Z##x4, p8);                    \
	const qh Z##l5 = (qh)spu_shuffle(Z##x5, Z##x5, p0), Z##h5 = (qh)spu_shuffle(Z##x5, Z##x5, p8);                    \
	const qh Z##l6 = (qh)spu_shuffle(Z##x6, Z##x6, p0), Z##h6 = (qh)spu_shuffle(Z##x6, Z##x6, p8);                    \
	const qh Z##l7 = (qh)spu_shuffle(Z##x7, Z##x7, p0), Z##h7 = (qh)spu_shuffle(Z##x7, Z##x7, p8)
/* (agent-mc) V16_VECS with rows 0 and 1 loaded and spread in the turn before: Z##ls, hs, l0, h0, l1, h1 given */
#define V16_VECS_Q(Z, T)                                                                                              \
	const qb Z##x2 = *(const qb *)((T) + r2);                                                                         \
	const qb Z##x3 = *(const qb *)((T) + r3), Z##x4 = *(const qb *)((T) + r4), Z##x5 = *(const qb *)((T) + r5);       \
	const qb Z##x6 = *(const qb *)((T) + r6), Z##x7 = *(const qb *)((T) + r7);                                        \
	const qh Z##l2 = (qh)spu_shuffle(Z##x2, Z##x2, p0), Z##h2 = (qh)spu_shuffle(Z##x2, Z##x2, p8);                    \
	const qh Z##l3 = (qh)spu_shuffle(Z##x3, Z##x3, p0), Z##h3 = (qh)spu_shuffle(Z##x3, Z##x3, p8);                    \
	const qh Z##l4 = (qh)spu_shuffle(Z##x4, Z##x4, p0), Z##h4 = (qh)spu_shuffle(Z##x4, Z##x4, p8);                    \
	const qh Z##l5 = (qh)spu_shuffle(Z##x5, Z##x5, p0), Z##h5 = (qh)spu_shuffle(Z##x5, Z##x5, p8);                    \
	const qh Z##l6 = (qh)spu_shuffle(Z##x6, Z##x6, p0), Z##h6 = (qh)spu_shuffle(Z##x6, Z##x6, p8);                    \
	const qh Z##l7 = (qh)spu_shuffle(Z##x7, Z##x7, p0), Z##h7 = (qh)spu_shuffle(Z##x7, Z##x7, p8)
#define V16_PRE(Z, T)                                                                                                 \
	do {                                                                                                              \
		const qb y0_ = *(const qb *)(T), y1_ = *(const qb *)((T) + rs);                                               \
		Z##ls = (qh)spu_shuffle(y0_, y0_, pm1);                                                                       \
		Z##hs = (qh)spu_shuffle(y0_, y0_, p7);                                                                        \
		Z##l0 = (qh)spu_shuffle(y0_, y0_, p0);                                                                        \
		Z##h0 = (qh)spu_shuffle(y0_, y0_, p8);                                                                        \
		Z##l1 = (qh)spu_shuffle(y1_, y1_, p0);                                                                        \
		Z##h1 = (qh)spu_shuffle(y1_, y1_, p8);                                                                        \
	} while (0)
/* the columns 0..7 (l) and 8..15 (h) of the 8 rows; ls / hs: the even columns of row 0 in the low halfwords */
#define V16_PAIR(A, B)                                                                                                \
	MC_TAP0S(a, A##ls, A##l0, A##hs, A##h0);                                                                           \
	MC_TAP0S(b, B##ls, B##l0, B##hs, B##h0);                                                                           \
	MC_TAPV(a, c1, A##l1, A##h1);                                                                                     \
	MC_TAPV(b, c1, B##l1, B##h1);                                                                                     \
	MC_TAPV(a, c2, A##l2, A##h2);                                                                                     \
	MC_TAPV(b, c2, B##l2, B##h2);                                                                                     \
	MC_TAPV(a, c3, A##l3, A##h3);                                                                                     \
	MC_TAPV(b, c3, B##l3, B##h3);                                                                                     \
	MC_TAPV(a, c4, A##l4, A##h4);                                                                                     \
	MC_TAPV(b, c4, B##l4, B##h4);                                                                                     \
	MC_TAPV(a, c5, A##l5, A##h5);                                                                                     \
	MC_TAPV(b, c5, B##l5, B##h5);                                                                                     \
	MC_TAPV(a, c6, A##l6, A##h6);                                                                                     \
	MC_TAPV(b, c6, B##l6, B##h6);                                                                                     \
	MC_TAPV(a, c7, A##l7, A##h7);                                                                                     \
	MC_TAPV(b, c7, B##l7, B##h7)

/* A's group: rows pa, pa + rs, .. pa + 7 rs, its outputs to oa; B's at pb, ob. Pipelined as mc_h16_k */
static inline __attribute__((always_inline)) void mc_v16_k(const uint8_t *pa, const uint8_t *pb, int dp, int rs, uint8_t *oa,
                                                           uint8_t *ob, int dq, int n, qh kv, const int sink)
{
	MC_COEFS(kv);
	const qb pm1 = mc_pat[0], p0 = mc_pat[1], p7 = mc_pat[8], p8 = mc_pat[9];
	const int bi = (int)(pb - pa), bo = (int)(ob - oa);
	const int r2 = 2 * rs, r3 = 3 * rs, r4 = 4 * rs, r5 = 5 * rs, r6 = 6 * rs, r7 = 7 * rs;
	uint8_t *sa = (uint8_t *)&mc_scratch[0], *sb = (uint8_t *)&mc_scratch[1];
	qw a0 = rnd, a1 = rnd, a2 = rnd, a3 = rnd, b0 = rnd, b1 = rnd, b2 = rnd, b3 = rnd;
	qh Als, Ahs, Al0, Ah0, Al1, Ah1, Bls, Bhs, Bl0, Bh0, Bl1, Bh1;
	/* (agent-mc) the mpyhha accumulators (even columns) handed to the next turn's finish by a shuffle (odd pipe), not by
	   the register copies (ori, even pipe) the allocator made */
	const qb id = mc_ident;
	qw e0 = rnd, e2 = rnd, f0 = rnd, f2 = rnd;
	int i;

	V16_PRE(A, pa);
	V16_PRE(B, pa + bi);
	for (i = 0; i < n; i++) {
		const qb fa = mc_finish(e0, a1, e2, a3, pk, lo, hi), fb = mc_finish(f0, b1, f2, b3, pk, lo, hi);
		const uint8_t *ta = pa, *tb = pa + bi;
		V16_VECS_Q(A, ta);
		V16_VECS_Q(B, tb);
		V16_PAIR(A, B);
		pa += dp;
		V16_PRE(A, pa);
		V16_PRE(B, pa + bi);
		mc_sink(fa, fb, sa, sb, 0, lo, lo, lo, lo, lo, lo, lo, sink);
		e0 = (qw)spu_shuffle((qb)a0, (qb)a0, id);
		e2 = (qw)spu_shuffle((qb)a2, (qb)a2, id);
		f0 = (qw)spu_shuffle((qb)b0, (qb)b0, id);
		f2 = (qw)spu_shuffle((qb)b2, (qb)b2, id);
		sa = oa;
		sb = oa + bo;
		oa += dq;
	}
	/* (agent-mc) the last pair's finish after the loop: no turn of taps that nobody uses */
	mc_sink(mc_finish(a0, a1, a2, a3, pk, lo, hi), mc_finish(b0, b1, b2, b3, pk, lo, hi), sa, sb, 0, lo, lo, lo, lo, lo, lo,
	        lo, sink);
}

static MC_PASS_ATTR void mc_v16(const uint8_t *pa, const uint8_t *pb, int dp, int rs, uint8_t *oa, uint8_t *ob, int dq,
                                             int n, qh kv)
{
	mc_v16_k(pa, pb, dp, rs, oa, ob, dq, n, kv, MC_SQ);
}

static MC_PASS_ATTR void mc_v16a(const uint8_t *pa, const uint8_t *pb, int dp, int rs, uint8_t *oa, uint8_t *ob, int dq,
                                              int n, qh kv)
{
	mc_v16_k(pa, pb, dp, rs, oa, ob, dq, n, kv, MC_SQA);
}

/* ---- the vertical pass, w = 8: two output rows from 9 packed rows (5 quadwords from T), z_j = row j ---------------- */
#define V8_VECS(Z, T)                                                                                                 \
	const qb Z##y0 = *(const qb *)(T), Z##y1 = *(const qb *)((T) + 16), Z##y2 = *(const qb *)((T) + 32);              \
	const qb Z##y3 = *(const qb *)((T) + 48), Z##y4 = *(const qb *)((T) + 64);                                        \
	const qh Z##0 = (qh)spu_shuffle(Z##y0, Z##y0, p0), Z##1 = (qh)spu_shuffle(Z##y0, Z##y0, p8);                      \
	const qh Z##2 = (qh)spu_shuffle(Z##y1, Z##y1, p0), Z##3 = (qh)spu_shuffle(Z##y1, Z##y1, p8);                      \
	const qh Z##4 = (qh)spu_shuffle(Z##y2, Z##y2, p0), Z##5 = (qh)spu_shuffle(Z##y2, Z##y2, p8);                      \
	const qh Z##6 = (qh)spu_shuffle(Z##y3, Z##y3, p0), Z##7 = (qh)spu_shuffle(Z##y3, Z##y3, p8);                      \
	const qh Z##8 = (qh)spu_shuffle(Z##y4, Z##y4, p0);                                                                \
	const qh Z##s0 = (qh)spu_shuffle(Z##y0, Z##y0, pm1), Z##s1 = (qh)spu_shuffle(Z##y0, Z##y0, p7)
/* the 4-wide pass alike: three quadwords of four rows each, z_j = rows j, j + 1 */
#define V4_VECS(Z, T)                                                                                                 \
	const qb Z##y0 = *(const qb *)(T), Z##y1 = *(const qb *)((T) + 16), Z##y2 = *(const qb *)((T) + 32);              \
	const qh Z##0 = (qh)spu_shuffle(Z##y0, Z##y0, p0), Z##1 = (qh)spu_shuffle(Z##y0, Z##y0, p4);                      \
	const qh Z##2 = (qh)spu_shuffle(Z##y0, Z##y0, p8), Z##3 = (qh)spu_shuffle(Z##y0, Z##y1, p12);                     \
	const qh Z##4 = (qh)spu_shuffle(Z##y1, Z##y1, p0), Z##5 = (qh)spu_shuffle(Z##y1, Z##y1, p4);                      \
	const qh Z##6 = (qh)spu_shuffle(Z##y1, Z##y1, p8), Z##7 = (qh)spu_shuffle(Z##y1, Z##y2, p12);                     \
	const qh Z##8 = (qh)spu_shuffle(Z##y2, Z##y2, p0), Z##9 = (qh)spu_shuffle(Z##y2, Z##y2, p4);                      \
	const qh Z##s0 = (qh)spu_shuffle(Z##y0, Z##y0, pm1), Z##s2 = (qh)spu_shuffle(Z##y0, Z##y0, p7)
/* output rows of L at tap t: z_t; of H: z_t+d (d = 1 for w = 8, 2 for w = 4); sl / sh the even columns of tap 0 */
#define VS_PAIR(A, B, SH, D1, D2, D3, D4, D5, D6, D7, D8)                                                             \
	MC_TAP0(a, A##s0, A##0, A##SH, A##D1);                                                                            \
	MC_TAP0(b, B##s0, B##0, B##SH, B##D1);                                                                            \
	MC_TAPV(a, c1, A##1, A##D2);                                                                                      \
	MC_TAPV(b, c1, B##1, B##D2);                                                                                      \
	MC_TAPV(a, c2, A##2, A##D3);                                                                                      \
	MC_TAPV(b, c2, B##2, B##D3);                                                                                      \
	MC_TAPV(a, c3, A##3, A##D4);                                                                                      \
	MC_TAPV(b, c3, B##3, B##D4);                                                                                      \
	MC_TAPV(a, c4, A##4, A##D5);                                                                                      \
	MC_TAPV(b, c4, B##4, B##D5);                                                                                      \
	MC_TAPV(a, c5, A##5, A##D6);                                                                                      \
	MC_TAPV(b, c5, B##5, B##D6);                                                                                      \
	MC_TAPV(a, c6, A##6, A##D7);                                                                                      \
	MC_TAPV(b, c6, B##6, B##D7);                                                                                      \
	MC_TAPV(a, c7, A##7, A##D8);                                                                                      \
	MC_TAPV(b, c7, B##7, B##D8)

static inline __attribute__((always_inline)) void mc_v8_k(const uint8_t *pa, const uint8_t *pb, int dp, uint8_t *oa, uint8_t *ob,
                                                          int dq, int n, qh kv, int ds, int x, qb am, const int sink)
{
	MC_COEFS(kv);
	const qb pm1 = mc_pat[0], p0 = mc_pat[1], p7 = mc_pat[8], p8 = mc_pat[9];
	MC_PUTPAT(sink, x);
	const int bi = (int)(pb - pa), bo = (int)(ob - oa);
	int i;

	for (i = 0; i < n; i++, pa += dp, oa += dq) {
		const uint8_t *ta = pa, *tb = pa + bi;
		V8_VECS(A, ta);
		V8_VECS(B, tb);
		VS_PAIR(A, B, s1, 1, 2, 3, 4, 5, 6, 7, 8);
		mc_sink(mc_finish(a0, a1, a2, a3, pk, lo, hi), mc_finish(b0, b1, b2, b3, pk, lo, hi), oa, oa + bo, ds, g_, s0_,
		        s1_, s2_, s3_, lo, am, sink);
	}
}

static inline __attribute__((always_inline)) void mc_v4_k(const uint8_t *pa, const uint8_t *pb, int dp, uint8_t *oa, uint8_t *ob,
                                                          int dq, int n, qh kv, int ds, int x, qb am, const int sink)
{
	MC_COEFS(kv);
	const qb pm1 = mc_pat[0], p0 = mc_pat[1], p4 = mc_pat[5], p7 = mc_pat[8], p8 = mc_pat[9], p12 = mc_pat[13];
	MC_PUTPAT(sink, x);
	const int bi = (int)(pb - pa), bo = (int)(ob - oa);
	int i;

	for (i = 0; i < n; i++, pa += dp, oa += dq) {
		const uint8_t *ta = pa, *tb = pa + bi;
		V4_VECS(A, ta);
		V4_VECS(B, tb);
		VS_PAIR(A, B, s2, 2, 3, 4, 5, 6, 7, 8, 9);
		mc_sink(mc_finish(a0, a1, a2, a3, pk, lo, hi), mc_finish(b0, b1, b2, b3, pk, lo, hi), oa, oa + bo, ds, g_, s0_,
		        s1_, s2_, s3_, lo, am, sink);
	}
}

/* ---- copying (no subpel): the window's rows, packed or into the block -------------------------------------------- */
static inline __attribute__((always_inline)) void mc_c16_k(const uint8_t *pa, const uint8_t *pb, int dp, uint8_t *oa, uint8_t *ob,
                                                           int dq, int n, qb rot, const int sink)
{
	const qb lo = mc_lo;
	const int bi = (int)(pb - pa), bo = (int)(ob - oa);
	/* (agent-mc) the quadwords of the next turn loaded in this one (the last turn's: unused) */
	qb x0 = ((const qb *)pa)[0], x1 = ((const qb *)pa)[1], y0 = ((const qb *)(pa + bi))[0], y1 = ((const qb *)(pa + bi))[1];
	int i;

	for (i = 0; i < n; i++, oa += dq) {
		const qb va = spu_shuffle(x0, x1, rot), vb = spu_shuffle(y0, y1, rot);

		pa += dp;
		x0 = ((const qb *)pa)[0];
		x1 = ((const qb *)pa)[1];
		y0 = ((const qb *)(pa + bi))[0];
		y1 = ((const qb *)(pa + bi))[1];
		mc_sink(va, vb, oa, oa + bo, 0, lo, lo, lo, lo, lo, lo, lo, sink);
	}
}

/* w = 8: a group is two rows, w = 4: four */
static inline __attribute__((always_inline)) void mc_c8_k(const uint8_t *pa, const uint8_t *pb, int dp, int span, uint8_t *oa,
                                                          uint8_t *ob, int dq, int n, qb rot, int ds, int x, qb am, const int sink)
{
	const qb lo = mc_lo;
	MC_PUTPAT(sink, x);
	const int bi = (int)(pb - pa), bo = (int)(ob - oa);
	int i;

	for (i = 0; i < n; i++, pa += dp, oa += dq) {
		const uint8_t *sa = pa, *sb = pa + bi;
		const qb xa0 = spu_shuffle(*(const qb *)sa, *(const qb *)(sa + 16), rot);
		const qb xa1 = spu_shuffle(*(const qb *)(sa + span), *(const qb *)(sa + span + 16), rot);
		const qb xb0 = spu_shuffle(*(const qb *)sb, *(const qb *)(sb + 16), rot);
		const qb xb1 = spu_shuffle(*(const qb *)(sb + span), *(const qb *)(sb + span + 16), rot);

		mc_sink(spu_shuffle(xa0, xa1, lo), spu_shuffle(xb0, xb1, lo), oa, oa + bo, ds, g_, s0_, s1_, s2_, s3_, lo, am, sink);
	}
}

static inline __attribute__((always_inline)) void mc_c4_k(const uint8_t *pa, const uint8_t *pb, int dp, int span, uint8_t *oa,
                                                          uint8_t *ob, int dq, int n, qb rot, int ds, int x, qb am, const int sink)
{
	const qb lo = mc_lo, m4 = mc_m4;
	MC_PUTPAT(sink, x);
	const int bi = (int)(pb - pa), bo = (int)(ob - oa), s2 = 2 * span, s3 = 3 * span;
	int i;

	for (i = 0; i < n; i++, pa += dp, oa += dq) {
		const uint8_t *sa = pa, *sb = pa + bi;
		const qb xa0 = spu_shuffle(*(const qb *)sa, *(const qb *)(sa + 16), rot);
		const qb xa1 = spu_shuffle(*(const qb *)(sa + span), *(const qb *)(sa + span + 16), rot);
		const qb xa2 = spu_shuffle(*(const qb *)(sa + s2), *(const qb *)(sa + s2 + 16), rot);
		const qb xa3 = spu_shuffle(*(const qb *)(sa + s3), *(const qb *)(sa + s3 + 16), rot);
		const qb xb0 = spu_shuffle(*(const qb *)sb, *(const qb *)(sb + 16), rot);
		const qb xb1 = spu_shuffle(*(const qb *)(sb + span), *(const qb *)(sb + span + 16), rot);
		const qb xb2 = spu_shuffle(*(const qb *)(sb + s2), *(const qb *)(sb + s2 + 16), rot);
		const qb xb3 = spu_shuffle(*(const qb *)(sb + s3), *(const qb *)(sb + s3 + 16), rot);

		mc_sink(spu_shuffle(spu_shuffle(xa0, xa1, m4), spu_shuffle(xa2, xa3, m4), lo),
		        spu_shuffle(spu_shuffle(xb0, xb1, m4), spu_shuffle(xb2, xb3, m4), lo), oa, oa + bo, ds, g_, s0_, s1_, s2_,
		        s3_, lo, am, sink);
	}
}

static MC_PASS_ATTR void mc_c16(const uint8_t *pa, const uint8_t *pb, int dp, uint8_t *oa, uint8_t *ob, int dq, int n,
                                             qb rot)
{
	mc_c16_k(pa, pb, dp, oa, ob, dq, n, rot, MC_SQ);
}

static MC_PASS_ATTR void mc_c16a(const uint8_t *pa, const uint8_t *pb, int dp, uint8_t *oa, uint8_t *ob, int dq, int n,
                                              qb rot)
{
	mc_c16_k(pa, pb, dp, oa, ob, dq, n, rot, MC_SQA);
}

#if PIX_MC2
/* (agent-mc) the horizontal pass averaged into the block (a compound block's second prediction, H only): into the
   packed rows (ta, tb, td), then averaged into the block by the copy pass - instead of mc_h16a's own code */
static __attribute__((noinline)) void mc_h16t(const uint8_t *pa, const uint8_t *pb, int dp, uint8_t *ta, uint8_t *tb, int td,
                                              uint8_t *oa, uint8_t *ob, int dq, int n, qb rot, qh kv)
{
	mc_h16(pa, pb, dp, ta, tb, td, n, rot, kv);
	mc_c16a(ta, tb, td, oa, ob, dq, n, mc_ident);
}
#endif

/* the 8- and 4-wide passes: one function per pass and sink, all with the same arguments (pa, pb, dp: A's and B's input,
   both moving by dp a pair; oa, ob, dq: their outputs; n pairs; span: the window's row stride; o / rot: the first
   sample's offset; kv: the doubled kernel row; ds, x, am: the block rows of the sinks MC_S8 / MC_S4, all ones: average) */
typedef void mc_pass_fn(const uint8_t *pa, const uint8_t *pb, int dp, int span, uint8_t *oa, uint8_t *ob, int dq, int n, int o,
                        qb rot, qh kv, int ds, int x, qb am);
#define MC_PASS(name, call)                                                                                           \
	static MC_PASS_ATTR void name(const uint8_t *pa, const uint8_t *pb, int dp, int span, uint8_t *oa, uint8_t *ob,   \
	                              int dq, int n, int o, qb rot, qh kv, int ds, int x, qb am)                          \
	{                                                                                                                 \
		(void)span;                                                                                                   \
		(void)o;                                                                                                      \
		(void)rot;                                                                                                    \
		(void)kv;                                                                                                     \
		call;                                                                                                         \
	}
MC_PASS(mc_h8t, mc_h8_kq(pa, pb, dp, span, oa, ob, dq, n, o, kv))
MC_PASS(mc_h8p, mc_h8_k(pa, pb, dp, span, oa, ob, dq, n, o, kv, ds, x, am, MC_S8))
MC_PASS(mc_v8p, mc_v8_k(pa, pb, dp, oa, ob, dq, n, kv, ds, x, am, MC_S8))
MC_PASS(mc_c8t, mc_c8_k(pa, pb, dp, span, oa, ob, dq, n, rot, ds, x, am, MC_SQ))
MC_PASS(mc_c8p, mc_c8_k(pa, pb, dp, span, oa, ob, dq, n, rot, ds, x, am, MC_S8))
MC_PASS(mc_h4t, mc_h4_k(pa, pb, dp, span, oa, ob, dq, n, rot, kv, ds, x, am, MC_SQ))
MC_PASS(mc_h4p, mc_h4_k(pa, pb, dp, span, oa, ob, dq, n, rot, kv, ds, x, am, MC_S4))
MC_PASS(mc_v4p, mc_v4_k(pa, pb, dp, oa, ob, dq, n, kv, ds, x, am, MC_S4))
MC_PASS(mc_c4t, mc_c4_k(pa, pb, dp, span, oa, ob, dq, n, rot, ds, x, am, MC_SQ))
MC_PASS(mc_c4p, mc_c4_k(pa, pb, dp, span, oa, ob, dq, n, rot, ds, x, am, MC_S4))

#if !PIX_MC2                                /* (leaf 3.6: mc2_* below) */
/* ---- one prediction, or U and V together ---------------------------------------------------------------------------
   wa / wb: the windows' first rows (y0 - 3 with vertical filtering, else y0), o the offset of their first needed
   sample (x0 - 3 with horizontal filtering, else x0); da / db the blocks (16-aligned for w >= 16, at 0/8 in a quadword
   for w = 8, 0/4/8/12 for w = 4); uv 0: one prediction (wb, db unused), 1: U (wa, da) and V (wb, db) of a chroma
   prediction (same position in their planes, same kernel, subpel position and size: plan_chroma). avg: the rounded
   average with what is there */
static PIX_KEEP_CALL void mc_pred(const uint8_t *wa, const uint8_t *wb, int span, int o, int w, int h, int filter, int subx,
                                  int suby, uint8_t *da, uint8_t *db, int ds, int avg, int uv)
{
	const qb rot = (qb)spu_add((vec_ushort8)mc_ident, (unsigned short)(o * 0x0101));
	const qh kx = mc_kern(filter, subx), ky = mc_kern(filter, suby);
	const int rows = suby ? h + 7 : h;
	uint8_t *const t = mc_t;

	if (w >= 16) {
		const int ns = w == 64 || (uv && w == 32) ? 2 : 1, rs = w == 16 ? 16 : w;
		int s;

		for (s = 0; s < ns; s++) {
			/* this strip's pairs: inputs pa / pa + bi moving by dp, nh pairs for the first pass; between the passes
			   ta / ta + tb by td; the block oa / oa + ob by od, nf pairs */
			const uint8_t *pa;
			uint8_t *ta, *oa;
			int bi, dp, nh, tb, td, ob, od, nf;

			if (w == 16 && uv) {
				pa = wa, bi = (int)(wb - wa), dp = span, nh = rows;
				ta = t, tb = MC_TV, td = 16;
				oa = da, ob = (int)(db - da), od = ds, nf = h;
			} else if (w == 16) {
				pa = wa, bi = span, dp = 2 * span, nh = (rows + 1) >> 1;
				ta = t, tb = 16, td = 32;
				oa = da, ob = ds, od = 2 * ds, nf = h >> 1;
			} else {
				pa = (uv && s ? wb : wa) + (w == 64 ? 32 * s : 0), bi = 16, dp = span, nh = rows;
				ta = t + (uv ? s * MC_TV : 32 * s), tb = 16, td = w;
				oa = (uv && s ? db : da) + (w == 64 ? 32 * s : 0), ob = 16, od = ds, nf = h;
			}
			if (subx && suby) {
				mc_h16(pa, pa + bi, dp, ta, ta + tb, td, nh, rot, kx);
				(avg ? mc_v16a : mc_v16)(ta, ta + tb, td, rs, oa, oa + ob, od, nf, ky);
			} else if (subx) {
				(avg ? mc_h16a : mc_h16)(pa, pa + bi, dp, oa, oa + ob, od, nf, rot, kx);
			} else if (suby) {
				mc_c16(pa, pa + bi, dp, ta, ta + tb, td, nh, rot);
				(avg ? mc_v16a : mc_v16)(ta, ta + tb, td, rs, oa, oa + ob, od, nf, ky);
			} else {
				(avg ? mc_c16a : mc_c16)(pa, pa + bi, dp, oa, oa + ob, od, nf, rot);
			}
		}
	} else {
		/* a group: g = 16 / w rows; a pair: two groups of the prediction (A rows 0.., B rows g..) or U's and V's */
		const int lg = w == 8 ? 1 : 2, g = 1 << lg, x = (int)(((uintptr_t)da >> (4 - lg)) & (g - 1));
		const qb am = (qb)spu_splats((unsigned char)(avg ? 0xFF : 0));
		uint8_t *const al = (uint8_t *)((uintptr_t)da & ~(uintptr_t)15);
		uint8_t *const bl = uv ? (uint8_t *)((uintptr_t)db & ~(uintptr_t)15) : h > g ? al + g * ds : t + MC_DUMMY;
		const uint8_t *const pb = uv ? wb : h > g ? wa + g * span : wa;
		const int dp = (uv ? g : 2 * g) * span, od = (uv ? g : 2 * g) * ds;
		const int nh = uv ? (rows + g - 1) >> lg : (rows + 2 * g - 1) >> (lg + 1);
		const int nf = uv ? h >> lg : (h + 2 * g - 1) >> (lg + 1);
		uint8_t *const tv = uv ? t + MC_TV : t + 16;
		const int td = uv ? 16 : 32;

		if (subx || suby) {
			/* the first pass: into the packed rows with a vertical one after it, else into the block */
			mc_pass_fn *const f = subx ? (suby ? (w == 8 ? mc_h8t : mc_h4t) : w == 8 ? mc_h8p : mc_h4p) : w == 8 ? mc_c8t : mc_c4t;

			if (suby)
				f(wa, uv ? wb : wa + g * span, dp, span, t, tv, td, nh, o, rot, kx, ds, x, am);
			else
				f(wa, pb, dp, span, al, bl, od, nf, o, rot, kx, ds, x, am);
		}
		if (suby)   /* the vertical pass on the packed rows: a group's rows start 16 bytes after the one before */
			(w == 8 ? mc_v8p : mc_v4p)(t, uv ? t + MC_TV : h > g ? t + 16 : t, uv ? 16 : 32, span, al, bl, od, nf, o, rot, ky,
			                           ds, x, am);
		else if (!subx)
			(w == 8 ? mc_c8p : mc_c4p)(wa, pb, dp, span, al, bl, od, nf, o, rot, kx, ds, x, am);
	}
}

/* one prediction (luma, the self-test; win, o as mc_pred's wa, o) */
#define mc_run(win, span, o, w, h, filter, subx, suby, dst, ds, avg)                                                  \
	mc_pred((win), (win), (span), (o), (w), (h), (filter), (subx), (suby), (dst), (dst), (ds), (avg), 0)
/* U and V of a chroma prediction */
#define mc_run_uv(wu, wv, span, o, w, h, filter, subx, suby, du, dv, ds, avg)                                         \
	mc_pred((wu), (wv), (span), (o), (w), (h), (filter), (subx), (suby), (du), (dv), (ds), (avg), 1)
#endif

#if PIX_MC2
/* ---- (leaf 3.6, M5) mc_pred split by case -----------------------------------------------------------------------------
   One function per block width (4, 8, 16, 32, 64), plane kind (uv 0: one prediction, 1: U and V of a chroma prediction)
   and pass shape (MC2_C copy, MC2_V vertical, MC2_H horizontal, MC2_HV both: (subx != 0) << 1 | (suby != 0)), reached
   through mc2_tab[(width index * 2 + uv) * 4 + shape] with the call's target known early (mc_block). Each computes
   mc_pred's arguments for its case with the width, the plane kind and the shape constants and calls the passes of that
   case directly: the w >= 16 cases with a branch on the second reference's average to its last pass (rare: only a
   compound block's second prediction takes it), the small passes with it as their mask (am) as before. mc_pred had 4 to 5 mispredicted branches a call on the width, the shape and the
   average and saved 38 registers (about 280 cycles a call). The passes, their arguments and their order are mc_pred's */
typedef void mc2_fn(const uint8_t *wa, const uint8_t *wb, int span, int o, int h, int filter, int subx, int suby,
                    uint8_t *da, uint8_t *db, int ds, int avg);
#define MC2_C  0
#define MC2_V  1
#define MC2_H  2
#define MC2_HV 3

/* strip s of a w >= 16 prediction: mc_pred's loop body with w, uv, s and the shape constants (avg 0 or 1) */
static inline __attribute__((always_inline)) void mc2_strip16(const uint8_t *wa, const uint8_t *wb, int span, qb rot, qh kx, qh ky,
                                                              int h, uint8_t *da, uint8_t *db, int ds, int avg, const int w,
                                                              const int uv, const int s, const int shape)
{
	uint8_t *const t = mc_t;
	const int rows = (shape & MC2_V) ? h + 7 : h, rs = w == 16 ? 16 : w;
	const uint8_t *pa;
	uint8_t *ta, *oa;
	int bi, dp, nh, tb, td, ob, od, nf;

	if (w == 16 && uv) {
		pa = wa, bi = (int)(wb - wa), dp = span, nh = rows;
		ta = t, tb = MC_TV, td = 16;
		oa = da, ob = (int)(db - da), od = ds, nf = h;
	} else if (w == 16) {
		pa = wa, bi = span, dp = 2 * span, nh = (rows + 1) >> 1;
		ta = t, tb = 16, td = 32;
		oa = da, ob = ds, od = 2 * ds, nf = h >> 1;
	} else {
		pa = (uv && s ? wb : wa) + (w == 64 ? 32 * s : 0), bi = 16, dp = span, nh = rows;
		ta = t + (uv ? s * MC_TV : 32 * s), tb = 16, td = w;
		oa = (uv && s ? db : da) + (w == 64 ? 32 * s : 0), ob = 16, od = ds, nf = h;
	}
	if (shape == MC2_HV)
		mc_h16(pa, pa + bi, dp, ta, ta + tb, td, nh, rot, kx);
	else if (shape == MC2_V)
		mc_c16(pa, pa + bi, dp, ta, ta + tb, td, nh, rot);
	if (shape & MC2_V) {
		if (__builtin_expect(avg, 0))
			mc_v16a(ta, ta + tb, td, rs, oa, oa + ob, od, nf, ky);
		else
			mc_v16(ta, ta + tb, td, rs, oa, oa + ob, od, nf, ky);
	} else if (shape == MC2_H) {
		if (__builtin_expect(avg, 0))
			mc_h16t(pa, pa + bi, dp, ta, ta + tb, td, oa, oa + ob, od, nf, rot, kx);
		else
			mc_h16(pa, pa + bi, dp, oa, oa + ob, od, nf, rot, kx);
	} else {
		if (__builtin_expect(avg, 0))
			mc_c16a(pa, pa + bi, dp, oa, oa + ob, od, nf, rot);
		else
			mc_c16(pa, pa + bi, dp, oa, oa + ob, od, nf, rot);
	}
}

/* a w < 16 prediction (w 8, 4): mc_pred's second branch with w, uv and the shape constants */
static inline __attribute__((always_inline)) void mc2_small(const uint8_t *wa, const uint8_t *wb, int span, int o, int h, qb rot,
                                                            qh kx, qh ky, uint8_t *da, uint8_t *db, int ds, int avg, const int w,
                                                            const int uv, const int shape)
{
	uint8_t *const t = mc_t;
	const int rows = (shape & MC2_V) ? h + 7 : h;
	const int lg = w == 8 ? 1 : 2, g = 1 << lg, x = (int)(((uintptr_t)da >> (4 - lg)) & (g - 1));
	const qb am = (qb)spu_splats((unsigned char)(avg ? 0xFF : 0));
	/* (one prediction: whether it has a second group, h > g - a 4x8 or a 4x4 - picked by a mask, not a branch) */
	const uintptr_t hm = -(uintptr_t)(h > g);
#define MC2_PICK(a, b) ((uintptr_t)(b) ^ (((uintptr_t)(a) ^ (uintptr_t)(b)) & hm))   /* a if h > g, else b */
	uint8_t *const al = (uint8_t *)((uintptr_t)da & ~(uintptr_t)15);
	uint8_t *const bl = uv ? (uint8_t *)((uintptr_t)db & ~(uintptr_t)15) : (uint8_t *)MC2_PICK(al + g * ds, t + MC_DUMMY);
	const uint8_t *const pb = uv ? wb : (const uint8_t *)MC2_PICK(wa + g * span, wa);
	uint8_t *const t2 = uv ? t + MC_TV : (uint8_t *)MC2_PICK(t + 16, t);
#undef MC2_PICK
	const int dp = (uv ? g : 2 * g) * span, od = (uv ? g : 2 * g) * ds;
	const int nh = uv ? (rows + g - 1) >> lg : (rows + 2 * g - 1) >> (lg + 1);
	const int nf = uv ? h >> lg : (h + 2 * g - 1) >> (lg + 1);
	uint8_t *const tv = uv ? t + MC_TV : t + 16;
	const int td = uv ? 16 : 32;

	if (shape == MC2_HV)
		(w == 8 ? mc_h8t : mc_h4t)(wa, uv ? wb : wa + g * span, dp, span, t, tv, td, nh, o, rot, kx, ds, x, am);
	else if (shape == MC2_V)
		(w == 8 ? mc_c8t : mc_c4t)(wa, uv ? wb : wa + g * span, dp, span, t, tv, td, nh, o, rot, kx, ds, x, am);
	else if (shape == MC2_H)
		(w == 8 ? mc_h8p : mc_h4p)(wa, pb, dp, span, al, bl, od, nf, o, rot, kx, ds, x, am);
	if (shape & MC2_V)
		(w == 8 ? mc_v8p : mc_v4p)(t, t2, uv ? 16 : 32, span, al, bl, od, nf, o, rot, ky, ds, x, am);
	else if (shape == MC2_C)
		(w == 8 ? mc_c8p : mc_c4p)(wa, pb, dp, span, al, bl, od, nf, o, rot, kx, ds, x, am);
}

/* the case functions: rot and the kernels the shape needs (mc_pred's), then the strips / the small block */
#define MC2_DEF(W, UV, SHAPE)                                                                                         \
	static __attribute__((noinline)) void mc2_##W##_##UV##_##SHAPE(const uint8_t *wa, const uint8_t *wb, int span, int o,  \
	                                                              int h, int filter, int subx, int suby, uint8_t *da,  \
	                                                              uint8_t *db, int ds, int avg)                        \
	{                                                                                                                 \
		const qb rot = (qb)spu_add((vec_ushort8)mc_ident, (unsigned short)(o * 0x0101));                              \
		const qh z = (qh)spu_splats((short)0);                                                                        \
		const qh kx = ((SHAPE) & MC2_H) ? mc_kern(filter, subx) : z, ky = ((SHAPE) & MC2_V) ? mc_kern(filter, suby) : z; \
                                                                                                                      \
		if ((W) >= 16) {                                                                                              \
			mc2_strip16(wa, wb, span, rot, kx, ky, h, da, db, ds, avg & 1, W, UV, 0, SHAPE);                          \
			if ((W) == 64 || ((UV) && (W) == 32))                                                                     \
				mc2_strip16(wa, wb, span, rot, kx, ky, h, da, db, ds, avg & 1, W, UV, 1, SHAPE);                      \
		} else                                                                                                        \
			mc2_small(wa, wb, span, o, h, rot, kx, ky, da, db, ds, avg, W, UV, SHAPE);                                \
	}
#define MC2_SHAPES(W, UV) MC2_DEF(W, UV, 0) MC2_DEF(W, UV, 1) MC2_DEF(W, UV, 2) MC2_DEF(W, UV, 3)
MC2_SHAPES(4, 0)
MC2_SHAPES(4, 1)
MC2_SHAPES(8, 0)
MC2_SHAPES(8, 1)
MC2_SHAPES(16, 0)
MC2_SHAPES(16, 1)
MC2_SHAPES(32, 0)
MC2_SHAPES(32, 1)
MC2_SHAPES(64, 0)
#undef MC2_SHAPES
#undef MC2_DEF
#define MC2_ROW(W, UV) mc2_##W##_##UV##_0, mc2_##W##_##UV##_1, mc2_##W##_##UV##_2, mc2_##W##_##UV##_3
/* [(log2(w) - 2) * 2 + uv][shape] (a 64-wide chroma prediction does not exist: its row repeats luma's, never reached) */
static mc2_fn *const mc2_tab[40] __attribute__((aligned(16))) = { MC2_ROW(4, 0), MC2_ROW(4, 1), MC2_ROW(8, 0), MC2_ROW(8, 1),
                                                                    MC2_ROW(16, 0), MC2_ROW(16, 1), MC2_ROW(32, 0), MC2_ROW(32, 1),
                                                                    MC2_ROW(64, 0), MC2_ROW(64, 0) };
#undef MC2_ROW
#endif
