/* TEE VP9 SPU Test, pixel SPU: libvpx's intra predictors (vpx_dsp/intrapred.c, picked as vp9_ref_intra_predict picks
   them) with byte vectors.

   The directional modes build an edge array in the local store; each row is a 16-byte window of it at an offset that
   moves by a fixed step per row (D45 +1, D135 -1, D153 -2, D207 +2; D63 and D117 keep one array for the even rows and
   one for the odd ones). DC, V, H and TM fill their rows directly. AVG2 is the SPU's avgb; AVG3(a, b, c) =
   avgb(b, ~avgb(~a, ~c)), as the inner average then rounds down. Rows narrower than 16 bytes go in by a read-modify-write
   of their quadword. The self-test compares every mode, size and position with libvpx's C. */

#if !PIX_IP2
static uint8_t ip_buf[320] __attribute__((aligned(16)));    /* the edge arrays */
#endif
static qb ip_crev, ip_cev, ip_ceo, ip_cri3, ip_cri7, ip_cri15, ip_cil_lo, ip_cil_hi, ip_c153, ip_cpk;
#if !PIX_CDEC
enum { c_ip = 0 };                          /* (the production variant, the test variant without TVP9_PIX_C_DECODE: no C intra
                                               predictors in the decode) */
#else
static int c_ip;                            /* this job: libvpx's C intra predictors */
#endif

static void ip_init(void)
{
	uint8_t t[16] __attribute__((aligned(16)));
	int i;

#define IP_CTL(v, expr) do { for (i = 0; i < 16; i++) t[i] = (uint8_t)(expr); v = *(const qb *)t; } while (0)
	IP_CTL(ip_crev, 15 - i);
	IP_CTL(ip_cev, (30 - 2 * i) & 31);         /* byte i: D[30 - 2i] (the even rows' first column, upwards) */
	IP_CTL(ip_ceo, (31 - 2 * i) & 31);         /* byte i: D[31 - 2i] (the odd rows') */
	IP_CTL(ip_cri3, i & 1 ? 16 + ((3 - (i >> 1)) & 15) : (3 - (i >> 1)) & 15);
	IP_CTL(ip_cri7, i & 1 ? 16 + ((7 - (i >> 1)) & 15) : (7 - (i >> 1)) & 15);
	IP_CTL(ip_cri15, i & 1 ? 16 + ((15 - (i >> 1)) & 15) : (15 - (i >> 1)) & 15);
	IP_CTL(ip_cil_lo, i & 1 ? 16 + (i >> 1) : i >> 1);
	IP_CTL(ip_cil_hi, i & 1 ? 24 + (i >> 1) : 8 + (i >> 1));
	IP_CTL(ip_c153, i == 14 ? 1 : 0);          /* bytes 14, 15: above[0], above[-1] (from above - 1) */
	IP_CTL(ip_cpk, i & 1 ? 16 + i : i + 1);     /* two halfword vectors (even, odd bytes) -> bytes */
#undef IP_CTL
}

/* 16 bytes at any address (addresses as uintptr_t: 32 bits on the SPU, 64 in the Mac model) */
static inline __attribute__((always_inline)) qb ip_ld(const uint8_t *p)
{
	const uint32_t o = (uint32_t)((uintptr_t)p & 15);
	const qb *q = (const qb *)((uintptr_t)p - o);

	return spu_or(spu_slqwbyte(q[0], o), spu_rlmaskqwbyte(q[1], (int)o - 16));
}

/* 16 bytes to any address: two read-modify-writes */
static inline __attribute__((always_inline)) void ip_stu(uint8_t *p, qb v)
{
	const uint32_t o = (uint32_t)((uintptr_t)p & 15);
	qb *q = (qb *)((uintptr_t)p - o);
	const qb m = spu_maskb((unsigned short)(0xFFFFu >> o));

	q[0] = spu_sel(q[0], spu_rlmaskqwbyte(v, -(int)o), m);
	q[1] = spu_sel(spu_slqwbyte(v, 16 - o), q[1], m);   /* v's last o bytes into bytes 0..o-1; o 0: q[1] kept */
}

static inline __attribute__((always_inline)) qb ip_avg3(qb a, qb b, qb c)
{
	const qb ones = spu_splats((unsigned char)0xFF);

	return spu_avg(b, spu_xor(spu_avg(spu_xor(a, ones), spu_xor(c, ones)), ones));
}

/* a row: bs bytes of v, w (the second 16 of a 32-wide row) at dst (16-aligned from 16 wide on) */
static inline __attribute__((always_inline)) void ip_row(uint8_t *dst, int bs, qb v, qb w)
{
	if (bs >= 16) {
		*(qb *)dst = v;
		if (bs == 32)
			*(qb *)(dst + 16) = w;
	} else {
		const uint32_t o = (uint32_t)((uintptr_t)dst & 15);
		qb *q = (qb *)((uintptr_t)dst - o);

		*q = spu_sel(*q, spu_rlmaskqwbyte(v, -(int)o), spu_maskb((unsigned short)((0xFFFFu << (16 - bs) & 0xFFFFu) >> o)));
	}
}

#if !PIX_IP2
/* rows 0..bs-1 from edge array e: row r at e + off + r * step */
static void ip_slide(uint8_t *dst, int stride, int bs, const uint8_t *e, int off, int step)
{
	int r;

	for (r = 0; r < bs; r++, dst += stride, off += step)
		ip_row(dst, bs, ip_ld(e + off), ip_ld(e + off + 16));
}

static void ip_fill(uint8_t *dst, int stride, int bs, qb v)
{
	int r;

	for (r = 0; r < bs; r++, dst += stride)
		ip_row(dst, bs, v, v);
}

/* the sum of the first bs bytes of q0, q1 */
static int ip_sum(qb q0, qb q1, int bs)
{
	const qb zero = spu_splats((unsigned char)0);
	const vec_uint4 s = (vec_uint4)spu_sumb(bs < 16 ? spu_and(q0, spu_maskb((unsigned short)(0xFFFFu << (16 - bs)))) : q0,
	                                        bs == 32 ? q1 : zero);
	vec_uint4 t = spu_add(spu_rlmask(s, -16), spu_and(s, 0xFFFFu));

	t = spu_add(t, spu_rlqwbyte(t, 8));
	t = spu_add(t, spu_rlqwbyte(t, 4));
	return (int)spu_extract(t, 0);
}

/* intra prediction of a bs x bs block (bs = 4 << tx_size): above[-1..2 bs - 1] (16-aligned at above), left[0..bs - 1]
   (16-aligned), as predict_intra builds them; the same bytes as vp9_ref_intra_predict */
static PIX_KEEP_CALL void ipred(int mode, int tx_size, int have_left, int have_above, uint8_t *dst, int stride, const uint8_t *above,
                  const uint8_t *left)
{
	const int bs = 4 << tx_size;
	const qb a0 = *(const qb *)above, a1 = *(const qb *)(above + 16), l0 = *(const qb *)left, l1 = *(const qb *)(left + 16);
	const qb ones = spu_splats((unsigned char)0xFF);
	uint8_t *e = ip_buf;
	int r, j;

	switch (mode) {
	case DC_PRED: {
		int sum = 0, n = 0, dc = 128;

		if (have_above) {
			sum += ip_sum(a0, a1, bs);
			n += bs;
		}
		if (have_left) {
			sum += ip_sum(l0, l1, bs);
			n += bs;
		}
		if (n)
			dc = (sum + (n >> 1)) >> (n > bs ? tx_size + 3 : tx_size + 2);
		ip_fill(dst, stride, bs, spu_splats((unsigned char)dc));
		return;
	}
	case V_PRED:
		for (r = 0; r < bs; r++, dst += stride)
			ip_row(dst, bs, a0, a1);
		return;
	case H_PRED:
		for (r = 0; r < bs; r++, dst += stride) {
			const qb h = spu_splats((unsigned char)spu_extract(r < 16 ? l0 : l1, r & 15));

			ip_row(dst, bs, h, h);
		}
		return;
	case TM_PRED: {
		const qh x = spu_splats((short)above[-1]), zero = spu_splats((short)0), top = spu_splats((short)255);
		const qh e0 = spu_sub((qh)spu_rlmask((vec_ushort8)a0, -8), x), o0 = spu_sub((qh)spu_and((vec_ushort8)a0, 0xFF), x);
		const qh e1 = spu_sub((qh)spu_rlmask((vec_ushort8)a1, -8), x), o1 = spu_sub((qh)spu_and((vec_ushort8)a1, 0xFF), x);

		for (r = 0; r < bs; r++, dst += stride) {
			const qh l = spu_splats((short)spu_extract(r < 16 ? l0 : l1, r & 15));
			qh ve = spu_add(e0, l), vo = spu_add(o0, l), we = spu_add(e1, l), wo = spu_add(o1, l);

			ve = spu_sel(spu_sel(ve, zero, spu_cmpgt(zero, ve)), top, spu_cmpgt(ve, top));
			vo = spu_sel(spu_sel(vo, zero, spu_cmpgt(zero, vo)), top, spu_cmpgt(vo, top));
			we = spu_sel(spu_sel(we, zero, spu_cmpgt(zero, we)), top, spu_cmpgt(we, top));
			wo = spu_sel(spu_sel(wo, zero, spu_cmpgt(zero, wo)), top, spu_cmpgt(wo, top));
			ip_row(dst, bs, spu_shuffle((qb)ve, (qb)vo, ip_cpk), spu_shuffle((qb)we, (qb)wo, ip_cpk));
		}
		return;
	}
	case D45_PRED: {
		/* e[i] = AVG3(above[i..i + 2]), from bs - 1 on the above-right sample above[bs - 1] (4x4: e[6] = above[7]) */
		const int lim0 = bs == 4 ? 6 : bs - 1;
		const qb ar = spu_splats(above[bs == 4 ? 7 : bs - 1]);

		for (j = 0; j < (2 * bs + 15) >> 4; j++) {
			const int lim = lim0 - 16 * j;
			qb v = ip_avg3(ip_ld(above + 16 * j), ip_ld(above + 16 * j + 1), ip_ld(above + 16 * j + 2));

			if (lim < 16)
				v = spu_sel(v, ar, lim <= 0 ? ones : spu_maskb((unsigned short)(0xFFFFu >> lim)));
			*(qb *)(e + 16 * j) = v;
		}
		ip_slide(dst, stride, bs, e, 0, 1);
		return;
	}
	case D63_PRED: {
		/* rows 0, 1: AVG2 / AVG3 of above; row 2k, 2k + 1: those from k on, from bs - 1 on the above-right sample above[bs - 1]
		   (4x4: no such fill) */
		const qb ar = spu_splats(above[bs - 1]);
		qb r0a = ones, r0b = ones, r1a = ones, r1b = ones;

		for (j = 0; j < (bs + (bs >> 1) + 15) >> 4; j++) {
			const qb x0 = ip_ld(above + 16 * j), x1 = ip_ld(above + 16 * j + 1), x2 = ip_ld(above + 16 * j + 2);
			qb v2 = spu_avg(x0, x1), v3 = ip_avg3(x0, x1, x2);

			if (j == 0) {
				r0a = v2;
				r1a = v3;
			} else if (j == 1) {
				r0b = v2;
				r1b = v3;
			}
			if (bs > 4 && bs - 1 - 16 * j < 16) {
				const int lim = bs - 1 - 16 * j;
				const qb m = lim <= 0 ? ones : spu_maskb((unsigned short)(0xFFFFu >> lim));

				v2 = spu_sel(v2, ar, m);
				v3 = spu_sel(v3, ar, m);
			}
			*(qb *)(e + 16 * j) = v2;
			*(qb *)(e + 64 + 16 * j) = v3;
		}
		ip_row(dst, bs, r0a, r0b);
		ip_row(dst + stride, bs, r1a, r1b);
		for (r = 2; r < bs; r++) {
			const uint8_t *s = e + (r & 1 ? 64 : 0) + (r >> 1);

			ip_row(dst + r * stride, bs, ip_ld(s), ip_ld(s + 16));
		}
		return;
	}
	case D117_PRED: {
		/* y: above[-1], left[0..] - the first column below row 1 is AVG3 of it (D); x: left[0], above[-1], above[0..] - row
		   1 is AVG3 of it; row 0 AVG2 of above[-1..]. Even rows 2k: e[16 - k..] (the first column's even entries upwards, then
		   row 0), odd rows 2k + 1: e[80 - k..] (odd entries, then row 1) */
		uint8_t *y = e + 160, *x = e + 224;

		ip_stu(y - 15, ip_ld(above - 16));
		ip_stu(y + 1, l0);
		ip_stu(y + 17, l1);
		ip_stu(x - 15, ip_ld(left - 15));
		ip_stu(x + 1, ip_ld(above - 1));
		ip_stu(x + 17, ip_ld(above + 15));
		ip_stu(x + 33, ip_ld(above + 31));    /* 32x32: row 1's last column reads x[33] = above[31] */
		{
			const qb d0 = ip_avg3(ip_ld(y), ip_ld(y + 1), ip_ld(y + 2)), d1 = ip_avg3(ip_ld(y + 16), ip_ld(y + 17), ip_ld(y + 18));

			*(qb *)e = spu_shuffle(d0, d1, ip_cev);
			*(qb *)(e + 64) = spu_shuffle(d0, d1, ip_ceo);
		}
		*(qb *)(e + 16) = spu_avg(ip_ld(above - 1), a0);
		*(qb *)(e + 32) = spu_avg(ip_ld(above + 15), a1);
		*(qb *)(e + 80) = ip_avg3(ip_ld(x), ip_ld(x + 1), ip_ld(x + 2));
		*(qb *)(e + 96) = ip_avg3(ip_ld(x + 16), ip_ld(x + 17), ip_ld(x + 18));
		for (r = 0; r < bs; r++) {
			const uint8_t *s = (r & 1 ? e + 80 : e + 16) - (r >> 1);

			ip_row(dst + r * stride, bs, ip_ld(s), ip_ld(s + 16));
		}
		return;
	}
	case D135_PRED: {
		/* t: left[bs - 1..0], above[-1..bs - 1]; b[j] = AVG3(t[j..j + 2]); row i = b[bs - 1 - i..] */
		uint8_t *t = e + 32, *b = e + 160;

		if (bs == 32) {
			*(qb *)t = spu_shuffle(l1, l1, ip_crev);
			*(qb *)(t + 16) = spu_shuffle(l0, l0, ip_crev);
		} else {
			ip_stu(t + bs - 16, spu_shuffle(l0, l0, ip_crev));
		}
		ip_stu(t + bs, ip_ld(above - 1));
		ip_stu(t + bs + 16, ip_ld(above + 15));
		ip_stu(t + bs + 32, ip_ld(above + 31));
		for (j = 0; j < (2 * bs + 14) >> 4; j++)
			*(qb *)(b + 16 * j) = ip_avg3(ip_ld(t + 16 * j), ip_ld(t + 16 * j + 1), ip_ld(t + 16 * j + 2));
		ip_slide(dst, stride, bs, b, bs - 1, -1);
		return;
	}
	case D153_PRED: {
		/* the first column AVG2 of y (above[-1], left[0..]), the second AVG3 of z (above[0], above[-1], left[0..]); p: their
		   pairs from row bs - 1 up to row 0, then row 0's columns 2.. (AVG3 of above[-1..]); row r = p[2 (bs - 1 - r)..] */
		uint8_t *y = e + 160, *z = e + 224, *p = e;

		ip_stu(y - 15, ip_ld(above - 16));
		ip_stu(y + 1, l0);
		ip_stu(y + 17, l1);
		ip_stu(z - 14, spu_shuffle(ip_ld(above - 1), ip_ld(above - 1), ip_c153));
		ip_stu(z + 2, l0);
		ip_stu(z + 18, l1);
		{
			const qb c00 = spu_avg(ip_ld(y), ip_ld(y + 1)), c01 = spu_avg(ip_ld(y + 16), ip_ld(y + 17));
			const qb c10 = ip_avg3(ip_ld(z), ip_ld(z + 1), ip_ld(z + 2)), c11 = ip_avg3(ip_ld(z + 16), ip_ld(z + 17), ip_ld(z + 18));

			for (j = 0; j < (bs + 7) >> 3; j++) {
				const int hi = bs - 1 - 8 * j;
				const qb ctl = (hi & 15) == 15 ? ip_cri15 : (hi & 15) == 7 ? ip_cri7 : ip_cri3;

				*(qb *)(p + 16 * j) = spu_shuffle(hi >= 16 ? c01 : c00, hi >= 16 ? c11 : c10, ctl);
			}
		}
		{
			const qb r0 = ip_avg3(ip_ld(above - 1), a0, ip_ld(above + 1));

			if (bs == 32) {
				*(qb *)(p + 64) = r0;
				*(qb *)(p + 80) = ip_avg3(ip_ld(above + 15), a1, ip_ld(above + 17));
			} else {
				ip_stu(p + 2 * bs, r0);
			}
		}
		ip_slide(dst, stride, bs, p, 2 * (bs - 1), -2);
		return;
	}
	case D207_PRED: {
		/* lx: left, then left[bs - 1] repeated; the pairs (AVG2(lx[j], lx[j + 1]), AVG3(lx[j..j + 2])) forward in q; row r =
		   q[2 r..] */
		uint8_t *lx = e + 160, *q = e;
		const qb ll = spu_splats((unsigned char)spu_extract(bs == 32 ? l1 : l0, (bs - 1) & 15));

		*(qb *)lx = l0;
		*(qb *)(lx + 16) = bs == 32 ? l1 : ll;
		*(qb *)(lx + 32) = ll;
		*(qb *)(lx + 48) = ll;
		*(qb *)(lx + 64) = ll;
		if (bs < 16)
			ip_stu(lx + bs, ll);
		for (j = 0; j < (3 * bs + 30) >> 5; j++) {
			const qb x0 = ip_ld(lx + 16 * j), x1 = ip_ld(lx + 16 * j + 1), x2 = ip_ld(lx + 16 * j + 2);
			const qb c0 = spu_avg(x0, x1), c1 = ip_avg3(x0, x1, x2);

			*(qb *)(q + 32 * j) = spu_shuffle(c0, c1, ip_cil_lo);
			*(qb *)(q + 32 * j + 16) = spu_shuffle(c0, c1, ip_cil_hi);
		}
		ip_slide(dst, stride, bs, q, 0, 2);
		return;
	}
	}
}

#endif /* !PIX_IP2 */

#if !PIX_IP2
/* ---- the edges, as predict_intra builds them: copies and fills whole quadwords (the bytes past the asked ones are
   never read) ---- */

/* n bytes (n <= 64) from src to dst */
static inline __attribute__((always_inline)) void ip_copy(uint8_t *dst, const uint8_t *src, int n)
{
	int i;

	for (i = 0; i < n; i += 16)
		ip_stu(dst + i, ip_ld(src + i));
}

/* n bytes of value v at dst */
static inline __attribute__((always_inline)) void ip_set(uint8_t *dst, int v, int n)
{
	const qb s = spu_splats((unsigned char)v);
	int i;

	for (i = 0; i < n; i += 16)
		ip_stu(dst + i, s);
}

/* left[0..n - 1] = ref[i * stride - 1]: the left column, one byte a row into a register */
static inline __attribute__((always_inline)) void ip_left(uint8_t *left, const uint8_t *ref, int stride, int n)
{
	qb v = spu_splats((unsigned char)0), w = v;
	int i;

	for (i = 0; i < n && i < 16; i++)
		v = spu_insert(ref[i * stride - 1], v, i);
	for (; i < n; i++)
		w = spu_insert(ref[i * stride - 1], w, i - 16);
	*(qb *)left = v;
	*(qb *)(left + 16) = w;
}
#endif /* !PIX_IP2 */

#if PIX_IP2
/* ==== (leaf 3.3: M3, M4) the production variant's intra prediction: a function per mode and size ===================

   ipred above (the test variant's, its self-test's) takes every mode and size: a switch, rows in loops as long as the
   block. On the SPU most of its time went into branches - the switch's jump, the loops' unhinted ones: 57-70 % of its
   cycles were branch penalties (results/feinschliff/leaf-3.1). Here each mode and size has a function of its own (DC
   four: with both edges, the left, the top, none - libvpx's dc_predictor, dc_left, dc_top, dc_128), reached through
   ip2_tab by one indirect call the compiler hints. Nothing in them branches on the mode, the size, the edges or a
   row: the rows are unrolled (32x32's directional modes, and TM at every size, in turns of 4 rows). The arithmetic of
   every mode is ipred's, operation for operation; the edge arrays ipred builds in the local store (and reads back at
   byte offsets) are here quadwords in registers, a read at k bytes past one is ip2_win of it and the next (ip_ld's
   shifts, k known).

   Each function builds its edges first, as predict_intra does, without a branch either (ip2_edges):
   - left: the column left of the block, gathered from the rows' quadwords by shuffles; the rows at and below the
     frame's bottom (br: rows left in the frame) as the last one in it; 129 without a left edge;
   - above: the row above, from min(bs (8 for a 4x4 that reads the above-right samples and has them), rr: samples left
     in the frame's row) on as the last one taken; 127 without a top edge (above[-1] too); above[-1] 129 without a left
     edge.
   Bytes past those are left as they come (libvpx's C reads only the asked ones; the self-test shows on random edges
   that ipred reads no others either): nothing is cleared first. av: bit 0 the left edge, 1 the top, 2 the above-right
   samples (4x4) are there. */

#ifdef __SPU__
#define IP2_PRAGMA(x) _Pragma(#x)
#else
#define IP2_PRAGMA(x)
#endif

/* the edges a mode reads (main.c's extend_modes) */
enum { IP2_L = 2, IP2_A = 4, IP2_AR = 8 };
#define IP2_NEED(m)                                                                                                     \
	((m) == V_PRED ? IP2_A : (m) == H_PRED || (m) == D207_PRED ? IP2_L : (m) == D45_PRED || (m) == D63_PRED ? IP2_AR      \
	                                                                                                           : IP2_L | IP2_A)

typedef struct {
	qb am;                                  /* above[-16..-1]: byte 15 is above[-1] */
	qb a0, a1, a2, a3;                      /* above[0..63] */
	qb l0, l1;                              /* left[0..31] */
} ip2_edge;

/* bytes k..k + 15 of x, y (k a constant, 0..15): what ip_ld reads k bytes past x's start */
static inline __attribute__((always_inline)) qb ip2_win(qb x, qb y, const int k)
{
	return k ? spu_or(spu_slqwbyte(x, k), spu_rlmaskqwbyte(y, k - 16)) : x;
}

/* byte o of n rows' quadwords (n 4, 8 or 16; row k's at c + k * stride, 16-aligned) into bytes 0..n - 1. ctl is o,
   o + 16, o, o + 16, ...: a shuffle of two rows puts the first one's byte into the even bytes, the second one's into
   the odd ones; selects merge them */
static inline __attribute__((always_inline)) qb ip2_gather(const uint8_t *c, const int stride, const qb ctl, const int n)
{
#define IP2_Q(k) (*(const qb *)(c + (k) * stride))
#define IP2_U(k) spu_shuffle(IP2_Q(2 * (k)), IP2_Q(2 * (k) + 1), ctl)
	qb v = spu_sel(IP2_U(0), IP2_U(1), spu_maskb(0x3000));

	if (n >= 8)
		v = spu_sel(v, spu_sel(IP2_U(2), IP2_U(3), spu_maskb(0x0300)), spu_maskb(0x0F00));
	if (n >= 16)
		v = spu_sel(v, spu_sel(spu_sel(IP2_U(4), IP2_U(5), spu_maskb(0x0030)), spu_sel(IP2_U(6), IP2_U(7), spu_maskb(0x0003)),
		                       spu_maskb(0x000F)), spu_maskb(0x00FF));
#undef IP2_U
#undef IP2_Q
	return v;
}

/* the edges of the bs x bs block at dst that a mode reads (need: IP2_NEED) */
static inline __attribute__((always_inline)) void ip2_edges(ip2_edge *e, const int need, const int bs, const uint8_t *dst,
                                                             const int stride, const uint32_t av, const int rr, const int br)
{
	const qb idx0 = (qb){ 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15 };
	const qb idx1 = (qb){ 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31 };
	const qb no_left = (qb)spu_splats((unsigned int)(av & 1) - 1u), no_top = (qb)spu_splats((unsigned int)((av >> 1) & 1) - 1u);

	if (need & IP2_L) {
		const uint8_t *c = dst - 1;
		const uint32_t o = (uint32_t)((uintptr_t)c & 15);
		const uint8_t *cq = c - o;
		const qb ctl = spu_or(spu_splats((unsigned char)o), ((qb){ 0, 16, 0, 16, 0, 16, 0, 16, 0, 16, 0, 16, 0, 16, 0, 16 }));
		const int m = br < bs ? br : bs;    /* the rows in the frame */
		const qb ms = spu_splats((unsigned char)(m - 1));
		qb l0 = ip2_gather(cq, stride, ctl, bs < 16 ? bs : 16), l1 = l0, rep;

		if (bs == 32)
			l1 = ip2_gather(cq + 16 * stride, stride, ctl, 16);
		rep = spu_shuffle(l0, l1, ms);
		l0 = spu_sel(l0, rep, spu_cmpgt(idx0, ms));
		l1 = spu_sel(l1, rep, spu_cmpgt(idx1, ms));
		e->l0 = spu_sel(l0, spu_splats((unsigned char)129), no_left);
		e->l1 = spu_sel(l1, spu_splats((unsigned char)129), no_left);
	}
	if (need & (IP2_A | IP2_AR)) {
		const uint8_t *a = dst - stride;
		const int n0 = (need & IP2_AR) && bs == 4 ? 4 + (int)(av & 4) : bs;
		const int n = rr < n0 ? rr : n0;    /* taken from the row above */
		const qb ns = spu_splats((unsigned char)(n - 1)), c127 = spu_splats((unsigned char)127), b15 = spu_maskb(1);
		qb a0, a1, am, rep;

		if (bs >= 16) {                     /* (16-aligned from 16 wide on) */
			a0 = *(const qb *)a;
			a1 = *(const qb *)(a + 16);
			am = *(const qb *)(a - 16);
		} else {
			a0 = ip_ld(a);
			a1 = a0;
			am = ip_ld(a - 16);
		}
		rep = spu_shuffle(a0, a1, ns);
		e->a0 = spu_sel(spu_sel(a0, rep, spu_cmpgt(idx0, ns)), c127, no_top);
		e->a1 = spu_sel(spu_sel(a1, rep, spu_cmpgt(idx1, ns)), c127, no_top);
		e->a2 = e->a3 = spu_sel(rep, c127, no_top);
		am = spu_sel(am, spu_splats((unsigned char)129), spu_and(no_left, b15));
		e->am = spu_sel(am, c127, spu_and(no_top, b15));
	}
}

/* a row: bs >= 16 whole quadwords (16-aligned), narrower ones into their quadword (o: their offset in it, m: their
   bytes - the same in every row, the strides are multiples of 16), v already moved to o (IP2_AT) */
static inline __attribute__((always_inline)) void ip2_row(uint8_t *dst, const int bs, const qb v, const qb w, const uint32_t o, const qb m)
{
	if (bs >= 16) {
		*(qb *)dst = v;
		if (bs == 32)
			*(qb *)(dst + 16) = w;
	} else {
		qb *q = (qb *)((uintptr_t)dst - o);

		*q = spu_sel(*q, v, m);
	}
}

#define IP2_NARROW(dst, bs)                                                                                             \
	const uint32_t o_ = (bs) < 16 ? (uint32_t)((uintptr_t)(dst) & 15) : 0u;                                             \
	const qb m_ = spu_maskb((unsigned short)((bs) < 16 ? (0xFFFFu << (16 - (bs) % 16) & 0xFFFFu) >> o_ : 0u))
#define IP2_AT(v) ((bs) < 16 ? spu_rlmaskqwbyte((v), -(int)o_) : (v))

static uint8_t ip2_buf[128] __attribute__((aligned(16)));   /* 32x32: a directional mode's rows read from here */

/* rows r of a directional mode: bytes off(r) .. off(r) + bs - 1 of the chunks P[0..5] (16 bytes each). Up to 16x16
   unrolled, each row from the chunks in registers; 32x32 in turns of 4 rows from ip2_buf (unrolled it would take
   1.2-2.1 KB a mode, for the fewest blocks) */
#define IP2_ROWS(P, OFF)                                                                                                \
	do {                                                                                                                \
		int r_;                                                                                                         \
		if (bs == 32) {                                                                                                 \
			int j_;                                                                                                     \
			for (j_ = 0; j_ < 6; j_++)                                                                                  \
				*(qb *)(ip2_buf + 16 * j_) = P[j_];                                                                    \
			IP2_PRAGMA(GCC unroll 4)                                                                                    \
			for (r_ = 0; r_ < bs; r_++, dst += stride) {                                                                \
				const uint8_t *s_ = ip2_buf + (OFF);                                                                    \
				ip2_row(dst, bs, ip_ld(s_), ip_ld(s_ + 16), o_, m_);                                                    \
			}                                                                                                           \
		} else {                                                                                                        \
			IP2_PRAGMA(GCC unroll 16)                                                                                   \
			for (r_ = 0; r_ < bs; r_++, dst += stride) {                                                                \
				const int off_ = (OFF), k_ = off_ >> 4, s_ = off_ & 15;                                                 \
				ip2_row(dst, bs, IP2_AT(ip2_win(P[k_], P[k_ + 1], s_)), ip2_win(P[k_ + 1], P[k_ + 2], s_), o_, m_);   \
			}                                                                                                           \
		}                                                                                                               \
	} while (0)
/* the same for two interleaved arrays (D63, D117): even rows from PE, odd ones from PO at off(r) (below 32) */
#define IP2_ROWS2(PE, PO, OFF)                                                                                          \
	do {                                                                                                                \
		int r_;                                                                                                         \
		if (bs == 32) {                                                                                                 \
			int j_;                                                                                                     \
			for (j_ = 0; j_ < 3; j_++) {                                                                                \
				*(qb *)(ip2_buf + 16 * j_) = PE[j_];                                                                   \
				*(qb *)(ip2_buf + 64 + 16 * j_) = PO[j_];                                                              \
			}                                                                                                           \
			IP2_PRAGMA(GCC unroll 4)                                                                                    \
			for (r_ = R0_; r_ < bs; r_++, dst += stride) {                                                              \
				const uint8_t *s_ = ip2_buf + ((r_ & 1) << 6) + (OFF);                                                  \
				ip2_row(dst, bs, ip_ld(s_), ip_ld(s_ + 16), o_, m_);                                                    \
			}                                                                                                           \
		} else {                                                                                                        \
			IP2_PRAGMA(GCC unroll 16)                                                                                   \
			for (r_ = R0_; r_ < bs; r_++, dst += stride) {                                                              \
				const int off_ = (OFF), k_ = off_ >> 4, s_ = off_ & 15;                                                 \
				if (r_ & 1)                                                                                             \
					ip2_row(dst, bs, IP2_AT(ip2_win(PO[k_], PO[k_ + 1], s_)), ip2_win(PO[k_ + 1], PO[k_ + 2], s_), o_, m_); \
				else                                                                                                    \
					ip2_row(dst, bs, IP2_AT(ip2_win(PE[k_], PE[k_ + 1], s_)), ip2_win(PE[k_ + 1], PE[k_ + 2], s_), o_, m_); \
			}                                                                                                           \
		}                                                                                                               \
	} while (0)

static inline __attribute__((always_inline)) int ip2_sum(qb q0, qb q1, const int bs)
{
	const qb zero = spu_splats((unsigned char)0);
	const vec_uint4 s = (vec_uint4)spu_sumb(bs < 16 ? spu_and(q0, spu_maskb((unsigned short)(0xFFFFu << (16 - bs % 16)))) : q0,
	                                        bs == 32 ? q1 : zero);
	vec_uint4 t = spu_add(spu_rlmask(s, -16), spu_and(s, 0xFFFFu));

	t = spu_add(t, spu_rlqwbyte(t, 8));
	t = spu_add(t, spu_rlqwbyte(t, 4));
	return (int)spu_extract(t, 0);
}

static inline __attribute__((always_inline)) void ip2_fill(uint8_t *dst, const int stride, const int bs, const qb v)
{
	IP2_NARROW(dst, bs);
	int r;

	IP2_PRAGMA(GCC unroll 32)
	for (r = 0; r < bs; r++, dst += stride)
		ip2_row(dst, bs, v, v, o_, m_);
}

static inline __attribute__((always_inline)) void ip2_dc(const int tx, const int hl, const int ha, uint8_t *dst, const int stride,
                                                          const ip2_edge *e)
{
	const int bs = 4 << tx;
	int sum = 0, n = 0, dc = 128;

	if (ha) {
		sum += ip2_sum(e->a0, e->a1, bs);
		n += bs;
	}
	if (hl) {
		sum += ip2_sum(e->l0, e->l1, bs);
		n += bs;
	}
	if (n)
		dc = (sum + (n >> 1)) >> (n > bs ? tx + 3 : tx + 2);
	ip2_fill(dst, stride, bs, spu_splats((unsigned char)dc));
}

static inline __attribute__((always_inline)) void ip2_v(const int bs, uint8_t *dst, const int stride, const ip2_edge *e)
{
	IP2_NARROW(dst, bs);
	const qb v = IP2_AT(e->a0);
	int r;

	IP2_PRAGMA(GCC unroll 32)
	for (r = 0; r < bs; r++, dst += stride)
		ip2_row(dst, bs, v, e->a1, o_, m_);
}

static inline __attribute__((always_inline)) void ip2_h(const int bs, uint8_t *dst, const int stride, const ip2_edge *e)
{
	IP2_NARROW(dst, bs);
	int r;

	IP2_PRAGMA(GCC unroll 32)
	for (r = 0; r < bs; r++, dst += stride) {
		const qb h = spu_shuffle(e->l0, e->l1, spu_splats((unsigned char)r));   /* left[r] in every byte */

		ip2_row(dst, bs, h, h, o_, m_);
	}
}

static inline __attribute__((always_inline)) void ip2_tm(const int bs, uint8_t *dst, const int stride, const ip2_edge *e)
{
	IP2_NARROW(dst, bs);
	const qh x = spu_splats((short)spu_extract(e->am, 15)), zero = spu_splats((short)0), top = spu_splats((short)255);
	const qb a0 = e->a0, a1 = e->a1;
	const qh e0 = spu_sub((qh)spu_rlmask((vec_ushort8)a0, -8), x), o0 = spu_sub((qh)spu_and((vec_ushort8)a0, 0xFF), x);
	const qh e1 = spu_sub((qh)spu_rlmask((vec_ushort8)a1, -8), x), o1 = spu_sub((qh)spu_and((vec_ushort8)a1, 0xFF), x);
	int r;

	IP2_PRAGMA(GCC unroll 4)
	for (r = 0; r < bs; r++, dst += stride) {
		const qh l = spu_splats((short)spu_extract(r < 16 ? e->l0 : e->l1, r & 15));
		qh ve = spu_add(e0, l), vo = spu_add(o0, l), we = spu_add(e1, l), wo = spu_add(o1, l);

		ve = spu_sel(spu_sel(ve, zero, spu_cmpgt(zero, ve)), top, spu_cmpgt(ve, top));
		vo = spu_sel(spu_sel(vo, zero, spu_cmpgt(zero, vo)), top, spu_cmpgt(vo, top));
		we = spu_sel(spu_sel(we, zero, spu_cmpgt(zero, we)), top, spu_cmpgt(we, top));
		wo = spu_sel(spu_sel(wo, zero, spu_cmpgt(zero, wo)), top, spu_cmpgt(wo, top));
		ip2_row(dst, bs, IP2_AT(spu_shuffle((qb)ve, (qb)vo, ip_cpk)), spu_shuffle((qb)we, (qb)wo, ip_cpk), o_, m_);
	}
}

/* D45: e[i] = AVG3(above[i..i + 2]), from bs - 1 on the above-right sample above[bs - 1] (4x4: from 6 on above[7]);
   row r = e[r..] */
static inline __attribute__((always_inline)) void ip2_d45(const int bs, uint8_t *dst, const int stride, const ip2_edge *e)
{
	IP2_NARROW(dst, bs);
	const qb ones = spu_splats((unsigned char)0xFF);
	const int lim0 = bs == 4 ? 6 : bs - 1, nj = (2 * bs + 15) >> 4;
	const qb ar = spu_shuffle(e->a0, e->a1, spu_splats((unsigned char)(bs == 4 ? 7 : bs - 1)));
	const qb a[5] = { e->a0, e->a1, e->a2, e->a3, e->a3 };
	qb E[6];
	int j;

	IP2_PRAGMA(GCC unroll 4)
	for (j = 0; j < 4; j++) {
		const int lim = lim0 - 16 * j;
		qb v = ip_avg3(a[j], ip2_win(a[j], a[j + 1], 1), ip2_win(a[j], a[j + 1], 2));

		if (lim < 16)
			v = spu_sel(v, ar, lim <= 0 ? ones : spu_maskb((unsigned short)(0xFFFFu >> lim)));
		E[j] = j < nj ? v : E[0];
	}
	E[4] = E[5] = E[0];
	IP2_ROWS(E, r_);
}

/* D63: rows 0, 1: AVG2 / AVG3 of above; rows 2k, 2k + 1: those from k on, from bs - 1 on the above-right sample
   above[bs - 1] (4x4: no such fill) */
static inline __attribute__((always_inline)) void ip2_d63(const int bs, uint8_t *dst, const int stride, const ip2_edge *e)
{
	IP2_NARROW(dst, bs);
	const qb ones = spu_splats((unsigned char)0xFF);
	const int nj = (bs + (bs >> 1) + 15) >> 4;
	const qb ar = spu_shuffle(e->a0, e->a1, spu_splats((unsigned char)(bs - 1)));
	const qb a[4] = { e->a0, e->a1, e->a2, e->a3 };
	qb E2[5], E3[5];                        /* AVG2, AVG3 of above (filled) */
	qb r0a = ones, r0b = ones, r1a = ones, r1b = ones;
	int j;

	IP2_PRAGMA(GCC unroll 3)
	for (j = 0; j < 3; j++) {
		const qb x0 = a[j], x1 = ip2_win(a[j], a[j + 1], 1), x2 = ip2_win(a[j], a[j + 1], 2);
		qb v2 = spu_avg(x0, x1), v3 = ip_avg3(x0, x1, x2);

		if (j == 0) {
			r0a = v2;
			r1a = v3;
		} else if (j == 1) {
			r0b = v2;
			r1b = v3;
		}
		if (bs > 4 && bs - 1 - 16 * j < 16) {
			const int lim = bs - 1 - 16 * j;
			const qb m = lim <= 0 ? ones : spu_maskb((unsigned short)(0xFFFFu >> lim));

			v2 = spu_sel(v2, ar, m);
			v3 = spu_sel(v3, ar, m);
		}
		E2[j] = j < nj ? v2 : E2[0];
		E3[j] = j < nj ? v3 : E3[0];
	}
	E2[3] = E2[4] = E2[0];
	E3[3] = E3[4] = E3[0];
	ip2_row(dst, bs, IP2_AT(r0a), r0b, o_, m_);
	ip2_row(dst + stride, bs, IP2_AT(r1a), r1b, o_, m_);
	dst += 2 * stride;
	{
		enum { R0_ = 2 };                   /* (rows 2..: k at r >> 1, below 16) */

		IP2_ROWS2(E2, E3, r_ >> 1);
	}
}

/* D117: y: above[-1], left[0..] - the first column below row 1 is AVG3 of it (D); x: left[0], above[-1], above[0..] -
   row 1 is AVG3 of it; row 0 AVG2 of above[-1..]. Even rows 2k: E[16 - k..] (the first column's even entries
   upwards, then row 0), odd rows 2k + 1: E[80 - k..] (odd entries, then row 1) */
static inline __attribute__((always_inline)) void ip2_d117(const int bs, uint8_t *dst, const int stride, const ip2_edge *e)
{
	IP2_NARROW(dst, bs);
	const qb w0 = ip2_win(e->am, e->a0, 15), w1 = ip2_win(e->a0, e->a1, 15), w2 = ip2_win(e->a1, e->a2, 15);   /* above[-1..], [15..], [31..] */
	const qb y0 = ip2_win(e->am, e->l0, 15), y1 = ip2_win(e->l0, e->l1, 15), y2 = ip2_win(e->l1, e->l1, 15);
	const qb lr = spu_rlmaskqwbyte(e->l0, -15);                     /* left[0] in byte 15 */
	const qb x0 = ip2_win(lr, w0, 15), x1 = ip2_win(w0, w1, 15), x2 = ip2_win(w1, w2, 15);
	const qb d0 = ip_avg3(y0, ip2_win(y0, y1, 1), ip2_win(y0, y1, 2)), d1 = ip_avg3(y1, ip2_win(y1, y2, 1), ip2_win(y1, y2, 2));
	const qb Ev[4] = { spu_shuffle(d0, d1, ip_cev), spu_avg(w0, e->a0), spu_avg(w1, e->a1), spu_avg(w1, e->a1) };
	const qb Eo[4] = { spu_shuffle(d0, d1, ip_ceo), ip_avg3(x0, ip2_win(x0, x1, 1), ip2_win(x0, x1, 2)),
	                   ip_avg3(x1, ip2_win(x1, x2, 1), ip2_win(x1, x2, 2)), ip_avg3(x1, ip2_win(x1, x2, 1), ip2_win(x1, x2, 2)) };
	enum { R0_ = 0 };

	IP2_ROWS2(Ev, Eo, 16 - (r_ >> 1));
}

/* D135: t: left[bs - 1..0], above[-1..bs - 1]; b[j] = AVG3(t[j..j + 2]); row i = b[bs - 1 - i..] */
static inline __attribute__((always_inline)) void ip2_d135(const int bs, uint8_t *dst, const int stride, const ip2_edge *e)
{
	IP2_NARROW(dst, bs);
	const qb w0 = ip2_win(e->am, e->a0, 15), w1 = ip2_win(e->a0, e->a1, 15), w2 = ip2_win(e->a1, e->a2, 15);
	const qb r0 = spu_shuffle(e->l0, e->l0, ip_crev), r1 = spu_shuffle(e->l1, e->l1, ip_crev);
	/* the chunks of left reversed (the last bs bytes of P[0], or P[0..1] at 32), then above[-1..] */
	const qb P[6] = { bs == 32 ? r1 : r0, bs == 32 ? r0 : w0, bs == 32 ? w0 : w1, bs == 32 ? w1 : w2, w2, w2 };
	const int s0 = bs < 16 ? 16 - bs : 0;   /* t[0] in P */
	qb T[6], B[6];
	int j;

	IP2_PRAGMA(GCC unroll 5)
	for (j = 0; j < 5; j++)
		T[j] = ip2_win(P[j], P[j + 1], s0);
	T[5] = T[4];
	IP2_PRAGMA(GCC unroll 4)
	for (j = 0; j < 4; j++)
		B[j] = ip_avg3(T[j], ip2_win(T[j], T[j + 1], 1), ip2_win(T[j], T[j + 1], 2));
	B[4] = B[5] = B[3];
	IP2_ROWS(B, bs - 1 - r_);
}

/* D153: the first column AVG2 of y (above[-1], left[0..]), the second AVG3 of z (above[0], above[-1], left[0..]); p:
   their pairs from row bs - 1 up to row 0, then row 0's columns 2.. (AVG3 of above[-1..]); row r = p[2 (bs - 1 - r)..] */
static inline __attribute__((always_inline)) void ip2_d153(const int bs, uint8_t *dst, const int stride, const ip2_edge *e)
{
	IP2_NARROW(dst, bs);
	const qb w0 = ip2_win(e->am, e->a0, 15), w1 = ip2_win(e->a0, e->a1, 15);
	const qb y0 = ip2_win(e->am, e->l0, 15), y1 = ip2_win(e->l0, e->l1, 15), y2 = ip2_win(e->l1, e->l1, 15);
	const qb zh = spu_shuffle(w0, w0, ip_c153);                      /* above[0], above[-1] in bytes 14, 15 */
	const qb z0 = ip2_win(zh, e->l0, 14), z1 = ip2_win(e->l0, e->l1, 14), z2 = ip2_win(e->l1, e->l1, 14);
	const qb c00 = spu_avg(y0, ip2_win(y0, y1, 1)), c01 = spu_avg(y1, ip2_win(y1, y2, 1));
	const qb c10 = ip_avg3(z0, ip2_win(z0, z1, 1), ip2_win(z0, z1, 2)), c11 = ip_avg3(z1, ip2_win(z1, z2, 1), ip2_win(z1, z2, 2));
	const qb q0 = ip_avg3(w0, e->a0, ip2_win(e->a0, e->a1, 1)), q1 = ip_avg3(w1, e->a1, ip2_win(e->a1, e->a2, 1));   /* row 0 from column 2 */
	qb P[8];
	int j;

	IP2_PRAGMA(GCC unroll 4)
	for (j = 0; j < 4; j++) {
		const int hi = bs - 1 - 8 * j;
		const qb ctl = (hi & 15) == 15 ? ip_cri15 : (hi & 15) == 7 ? ip_cri7 : ip_cri3;

		P[j] = spu_shuffle(hi >= 16 ? c01 : c00, hi >= 16 ? c11 : c10, ctl);
	}
	if (bs == 32) {
		P[4] = q0;
		P[5] = q1;
	} else if (bs == 4) {                   /* (q0 from byte 8 on) */
		P[0] = spu_sel(P[0], spu_rlmaskqwbyte(q0, -8), spu_maskb(0x00FF));
		P[1] = spu_slqwbyte(q0, 8);
	} else {
		P[bs >> 3] = q0;                    /* 8: P[1], 16: P[2] */
	}
	P[6] = P[7] = P[0];
	IP2_ROWS(P, 2 * (bs - 1 - r_));
}

/* D207: lx: left, then left[bs - 1] repeated; the pairs (AVG2(lx[j], lx[j + 1]), AVG3(lx[j..j + 2])) forward in q; row
   r = q[2 r..] */
static inline __attribute__((always_inline)) void ip2_d207(const int bs, uint8_t *dst, const int stride, const ip2_edge *e)
{
	IP2_NARROW(dst, bs);
	const qb ll = spu_shuffle(e->l0, e->l1, spu_splats((unsigned char)(bs - 1)));   /* left[bs - 1] in every byte */
	const qb lx[4] = { bs < 16 ? spu_sel(e->l0, ll, spu_maskb((unsigned short)(0xFFFFu >> (bs % 16)))) : e->l0, bs == 32 ? e->l1 : ll, ll, ll };
	qb Q[8];
	int j;

	IP2_PRAGMA(GCC unroll 3)
	for (j = 0; j < 3; j++) {
		const qb x0 = lx[j], x1 = ip2_win(lx[j], lx[j + 1], 1), x2 = ip2_win(lx[j], lx[j + 1], 2);
		const qb c0 = spu_avg(x0, x1), c1 = ip_avg3(x0, x1, x2);

		Q[2 * j] = spu_shuffle(c0, c1, ip_cil_lo);
		Q[2 * j + 1] = spu_shuffle(c0, c1, ip_cil_hi);
	}
	Q[6] = Q[7] = Q[0];
	IP2_ROWS(Q, 2 * r_);
}

/* a mode's function: its edges, then its prediction (DC with the edges hl, ha it has) */
static inline __attribute__((always_inline)) void ip2_pred(const int mode, const int tx, const int hl, const int ha, uint8_t *dst,
                                                            const int stride, const uint32_t av, const int rr, const int br)
{
	const int bs = 4 << tx;
	ip2_edge e;

	if (mode == DC_PRED) {
		ip2_edges(&e, (hl ? IP2_L : 0) | (ha ? IP2_A : 0), bs, dst, stride, (uint32_t)(hl | ha << 1), rr, br);
		ip2_dc(tx, hl, ha, dst, stride, &e);
		return;
	}
	ip2_edges(&e, IP2_NEED(mode), bs, dst, stride, av, rr, br);
	switch (mode) {                         /* (a constant: no branch is left) */
	case V_PRED:
		ip2_v(bs, dst, stride, &e);
		break;
	case H_PRED:
		ip2_h(bs, dst, stride, &e);
		break;
	case TM_PRED:
		ip2_tm(bs, dst, stride, &e);
		break;
	case D45_PRED:
		ip2_d45(bs, dst, stride, &e);
		break;
	case D63_PRED:
		ip2_d63(bs, dst, stride, &e);
		break;
	case D117_PRED:
		ip2_d117(bs, dst, stride, &e);
		break;
	case D135_PRED:
		ip2_d135(bs, dst, stride, &e);
		break;
	case D153_PRED:
		ip2_d153(bs, dst, stride, &e);
		break;
	default:
		ip2_d207(bs, dst, stride, &e);
		break;
	}
}

typedef void ip2_fn(uint8_t *dst, int stride, uint32_t av, int rr, int br);

#define IP2_DEF(name, mode, tx, hl, ha)                                                                                 \
	static __attribute__((noinline)) void name(uint8_t *dst, int stride, uint32_t av, int rr, int br)                  \
	{                                                                                                                   \
		ip2_pred((mode), (tx), (hl), (ha), dst, stride, av, rr, br);                                                    \
	}
#define IP2_SIZES(name, mode, hl, ha)                                                                                   \
	IP2_DEF(name##_4, mode, 0, hl, ha) IP2_DEF(name##_8, mode, 1, hl, ha) IP2_DEF(name##_16, mode, 2, hl, ha)        \
	IP2_DEF(name##_32, mode, 3, hl, ha)
IP2_SIZES(ip2_dc, DC_PRED, 1, 1)
IP2_SIZES(ip2_dcl, DC_PRED, 1, 0)
IP2_SIZES(ip2_dct, DC_PRED, 0, 1)
IP2_SIZES(ip2_dcn, DC_PRED, 0, 0)
IP2_SIZES(ip2_vp, V_PRED, 0, 0)
IP2_SIZES(ip2_hp, H_PRED, 0, 0)
IP2_SIZES(ip2_tmp, TM_PRED, 0, 0)
IP2_SIZES(ip2_d45p, D45_PRED, 0, 0)
IP2_SIZES(ip2_d63p, D63_PRED, 0, 0)
IP2_SIZES(ip2_d117p, D117_PRED, 0, 0)
IP2_SIZES(ip2_d135p, D135_PRED, 0, 0)
IP2_SIZES(ip2_d153p, D153_PRED, 0, 0)
IP2_SIZES(ip2_d207p, D207_PRED, 0, 0)
#undef IP2_SIZES
#undef IP2_DEF

/* [tx size][mode; 10 + av & 3 (0..2): DC with no edge, only the left one, only the top] */
#define IP2_ROW(t) { ip2_dc_##t, ip2_vp_##t, ip2_hp_##t, ip2_d45p_##t, ip2_d135p_##t, ip2_d117p_##t, ip2_d153p_##t, ip2_d207p_##t, \
                     ip2_d63p_##t, ip2_tmp_##t, ip2_dcn_##t, ip2_dcl_##t, ip2_dct_##t }
static ip2_fn *const ip2_tab[4][13] = { IP2_ROW(4), IP2_ROW(8), IP2_ROW(16), IP2_ROW(32) };
#undef IP2_ROW

/* the function for a block's mode and edges: DC by the edges it has (av: bit 0 left, 1 top). Masks, not ?: (GCC made
   branches of those, mispredicted at every change between DC and the other modes or the edges) */
static inline __attribute__((always_inline)) ip2_fn *ip2_for(int tx_size, int mode, uint32_t av)
{
	const uint32_t x = av & 3, both = -(uint32_t)(x == 3), dc = -(uint32_t)(mode == DC_PRED);
	const uint32_t dk = ~both & (10 + x);   /* DC_PRED (0) with both edges, else 10 + x */

	return ip2_tab[tx_size][(dc & dk) | (~dc & (uint32_t)mode)];
}
#endif /* PIX_IP2 */
