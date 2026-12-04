/* TEE HEVC SPU Test - spu_pixel: SAO (8.7.3) of a rectangle of one CTB in quadword groups (included by main.c).

   The rectangle [x0r, x1r) x [y0r, y1r) of a plane lies in one CTB. Its samples are read from the deblocked window
   (sample (x, y) at w[(y - wy) * ws + x - wx]) and written to the output buffer (o[(y - oy) * os + x - ox]); ox is a
   16-aligned picture column and both strides are multiples of 16, so a group of 16 samples is one aligned quadword of
   the output. wx is 16-aligned too except for chroma at CtbSizeY 16 (xc0 - 32 with xc0 = 8 cx: 8 mod 16 in the odd
   CTB columns): the groups are then read with px_ldu - a plain quadword load there would read the aligned quadword
   below on the SPU (lqd / lqx drop an address's low 4 bits). Groups the rectangle covers only in part are merged into
   the output with a lane mask.
   Edge offset (8.7.3.2): edgeIdx = 2 + Sign(c - a) + Sign(c - b) as a 4-bit code of four unsigned compares (c > a,
   a > c, c > b, b > c) whose 16-entry table holds SaoOffsetVal[edge_map[edgeIdx]]; band offset: bandTable as a 32-byte
   table indexed by sample >> 3. The offset (|SaoOffsetVal| <= 7 at 8 bits) goes onto the sample as its positive and
   negative parts, each from its own table (sao_add).
   The vector code reads every neighbour; the samples whose neighbour lies outside the picture or in a CTB whose
   samples SAO may not use (ok[]: the slice rule) get their deblocked value back afterwards: they lie on the CTB's and
   the picture's border rows and columns, which are walked only when the CTB has such a neighbour. */
#ifndef PX_SAO_H
#define PX_SAO_H

typedef struct {
	const uint8_t *w;                        /* the deblocked window */
	int ws, wx, wy;
	uint8_t *o;                              /* the output buffer */
	int os, ox, oy;
	int pw, ph;                              /* the plane's size */
} sao_io;

static const int8_t sao_eo[4][2][2] = {
	{ { -1, 0 }, { 1, 0 } }, { { 0, -1 }, { 0, 1 } }, { { -1, -1 }, { 1, 1 } }, { { 1, -1 }, { -1, 1 } }
};

/* a border sample's check: its deblocked value back when a neighbour of class cls may not be used */
static inline void sao_fix1(const sao_io *io, int x, int y, int cls, const uint8_t ok[3][3], int bx0, int by0, int bx1,
                            int by1)
{
	const int xa = x + sao_eo[cls][0][0], ya = y + sao_eo[cls][0][1];
	const int xb = x + sao_eo[cls][1][0], yb = y + sao_eo[cls][1][1];

	if (xa < 0 || xa >= io->pw || ya < 0 || ya >= io->ph || xb < 0 || xb >= io->pw || yb < 0 || yb >= io->ph ||
	    !ok[ya < by0 ? 0 : ya >= by1 ? 2 : 1][xa < bx0 ? 0 : xa >= bx1 ? 2 : 1] ||
	    !ok[yb < by0 ? 0 : yb >= by1 ? 2 : 1][xb < bx0 ? 0 : xb >= bx1 ? 2 : 1])
		io->o[(y - io->oy) * io->os + x - io->ox] = io->w[(y - io->wy) * io->ws + x - io->wx];
}

/* c + o clipped to 0 .. 255 for |o| <= 7, from P = max(o, 0) and N = max(-o, 0): c clamped to 255 - P (= ~P) before P
   is added and to N before it is subtracted - no carry or borrow crosses a byte in the halfword arithmetic */
static inline qb sao_add(qb c, qb P, qb N)
{
	const qb nP = spu_nor(P, P);
	const qb c1 = (qb)spu_add((qhu)spu_sel(c, nP, spu_cmpgt(c, nP)), (qhu)P);

	return (qb)spu_sub((qhu)spu_sel(c1, N, spu_cmpgt(N, c1)), (qhu)N);
}

/* the table of signed offsets t as its positive and negative parts */
static inline void sao_pn(qb t, qb *P, qb *N)
{
	const qb neg = (qb)spu_cmpgt(spu_splats((signed char)0), (qsb)t), k1 = spu_splats((unsigned char)1);

	*P = spu_andc(t, neg);
	*N = (qb)spu_add((qhu)spu_and(neg, spu_nor(t, t)), (qhu)spu_and(neg, k1));     /* (-t = ~t + 1 where t < 0) */
}

/* one CTB's rectangle. sao: { type, param, offset[4] } of the component (16 bytes readable); ok[1 + dy][1 + dx]: may
   samples of this CTB use those of the CTB at (dx, dy) from it (its own: 1); [bx0, bx1) x [by0, by1): the CTB's samples
   in the plane; fix_any: the CTB has a neighbour whose samples it may not use, or lies at the picture's border;
   slices: a neighbour inside the picture whose samples it may not use (ok[] decides; without one, only the
   picture's border rows / columns are fixed, whole) */
static const qb sao_eidx = { 16, 4, 3, 4, 4, 5, 16, 5, 3, 16, 2, 16, 4, 5, 16, 5 };
static const qb sao_sm1 = { 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30 };   /* x[i - 1] of p:c */
static const qb sao_sp1 = { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16 };            /* x[i + 1] of c:n */

/* the deblocked samples of row y, columns [xa, xb) into the output (its groups when they are whole, else bytes) */
static void sao_keep_row(const sao_io *io, int y, int xa, int xb)
{
	for (int x = xa; x < xb; x++)
		io->o[(y - io->oy) * io->os + x - io->ox] = io->w[(y - io->wy) * io->ws + x - io->wx];
}

static void sao_rect(const sao_io *io, int x0r, int x1r, int y0r, int y1r, const uint8_t *sao, const uint8_t ok[3][3],
                     int bx0, int by0, int bx1, int by1, int fix_any, int slices)
{
	const int type = sao[0];
	const int g0 = x0r & ~15, g1 = (x1r + 15) & ~15;
	const qb lm = spu_cmpgt(spu_splats((unsigned char)(x0r - g0)), px_iota);        /* lanes before x0r */
	const qb rm = spu_cmpgt(px_iota, spu_splats((unsigned char)(x1r - (g1 - 16) - 1))); /* lanes from x1r on */
	const qb sv = px_ldu(sao), z = spu_splats((unsigned char)0);
	qb tab0, tab1;
	int cls = 0;

	if (x1r <= x0r || y1r <= y0r)
		return;
	if (type == 1) {
		/* bandTable[(k + band_pos) & 31] = k + 1: lane i of the 32 takes offset (i - band_pos) & 31 when below 4 */
		const qb k31 = spu_splats((unsigned char)31), k4 = spu_splats((unsigned char)4), k16 = spu_splats((unsigned char)16);
		const qb i0 = spu_and(DBK_ADDB(px_iota, 32 - sao[1]), k31), i1 = spu_and(DBK_ADDB(px_iota, 48 - sao[1]), k31);

		tab0 = spu_shuffle(sv, z, spu_sel(k16, DBK_ADDB(i0, 2), spu_cmpgt(k4, i0)));
		tab1 = spu_shuffle(sv, z, spu_sel(k16, DBK_ADDB(i1, 2), spu_cmpgt(k4, i1)));
	} else if (type == 2) {
		/* code = (c > a) | (a > c) << 1 | (c > b) << 2 | (b > c) << 3 -> SaoOffsetVal[edge_map[2 + sa + sb]]: the
		   offsets' bytes of sao by code (16: 0) */
		cls = sao[1] & 3;
		tab0 = tab1 = spu_shuffle(sv, z, sao_eidx);
	} else
		tab0 = tab1 = z;
	{
		qb tP0, tN0, tP1, tN1;

		sao_pn(tab0, &tP0, &tN0);
		sao_pn(tab1, &tP1, &tN1);
#define SAO_BO(c) sao_add(c, spu_shuffle(tP0, tP1, spu_and((qb)spu_rlmask((qhu)(c), -3), k31)),                       \
                          spu_shuffle(tN0, tN1, spu_and((qb)spu_rlmask((qhu)(c), -3), k31)))
#define SAO_EO(c, x) sao_add(c, spu_shuffle(tP0, tP0, x), spu_shuffle(tN0, tN0, x))
	{
		const int ax = sao_eo[cls][0][0], ay = sao_eo[cls][0][1], bx = sao_eo[cls][1][0], by = sao_eo[cls][1][1];
		const qb m1 = spu_splats((unsigned char)1), m2 = spu_splats((unsigned char)2);
		const qb m4 = spu_splats((unsigned char)4), m8 = spu_splats((unsigned char)8);
		const qb k31 = spu_splats((unsigned char)31);
		/* groups shared with the next or previous rectangle (chroma of CTB 16) are merged with a mask; a rectangle
		   that ends at the plane's edge may write the group beyond (the output's padding) */
		const int masked = (x0r & 15) || ((x1r & 15) && x1r < io->pw);
		const int ng = (g1 - g0) >> 4;
		const int ao = ay * io->ws + ax, bo = by * io->ws + bx;

		if (__builtin_expect(!masked && !(((uintptr_t)io->w + (uintptr_t)(g0 - io->wx)) & 15), 1)) {
			/* the usual rectangle (whole groups, the window's quadwords aligned): one loop over its rows' groups, the
			   pointers stepping on to the next row without a branch (masks); the neighbours from aligned quadwords
			   (a: of the two at a0, a1 bytes from the group, shuffled by pa; b likewise) */
			const int ngr = (y1r - y0r) * ng, sst = io->ws - 16 * ng, dsq = (io->os - 16 * ng) >> 4;
			const uint8_t *sp = io->w + (y0r - io->wy) * io->ws + (g0 - io->wx);
			qb *dp = (qb *)(io->o + (y0r - io->oy) * io->os + (g0 - io->ox));
			const int rs = io->ws;
			const int a0 = cls == 0 ? -16 : cls == 1 ? -rs : cls == 2 ? -rs - 16 : -rs;
			const int a1 = cls == 0 ? 0 : cls == 1 ? -rs : cls == 2 ? -rs : -rs + 16;
			const int b0 = cls == 0 ? 0 : cls == 1 ? rs : cls == 2 ? rs : rs - 16;
			const int b1 = cls == 0 ? 16 : cls == 1 ? rs : cls == 2 ? rs + 16 : rs;
			const qb pa = cls == 0 || cls == 2 ? sao_sm1 : cls == 1 ? px_iota : sao_sp1;
			const qb pb = cls == 0 || cls == 2 ? sao_sp1 : cls == 1 ? px_iota : sao_sm1;
			int gx = 0;

			(void)ao;
			(void)bo;
#define SAO_STEP                                                                                                      \
	do {                                                                                                              \
		const int wr_ = -(++gx == ng);                                                                                \
                                                                                                                      \
		sp += 16 + (sst & wr_);                                                                                       \
		dp += 1 + (dsq & wr_);                                                                                        \
		gx &= ~wr_;                                                                                                   \
	} while (0)
			/* (band and edge offset by group columns, two rows a turn - the second the first again in a last turn of
			   one row: independent groups, pointers stepping by constants) */
			const int dqs = io->os >> 4;

			if (type == 1)
				for (int g = 0; g < ng; g++) {
					const uint8_t *sq = sp + 16 * g;
					qb *dq = dp + g;

					for (int y = y0r; y < y1r; y += 2, sq += 2 * rs, dq += 2 * dqs) {
						const int nx = -(y + 1 < y1r);
						const qb c0 = *(const qb *)sq, c1 = *(const qb *)(sq + (rs & nx));

						dq[0] = SAO_BO(c0);
						dq[dqs & nx] = SAO_BO(c1);
					}
				}
			else if (type == 2)
				for (int g = 0; g < ng; g++) {
					const uint8_t *sq = sp + 16 * g;
					qb *dq = dp + g;

					/* (four rows a turn - rows from y1r on are row y again: the same values twice; the 4-bit code by
					   selects: c > x gives the low bit of a neighbour's two, x > c the high one - never both) */
#define SAO_CODE(c, a, b)                                                                                             	spu_sel(spu_sel(spu_sel(spu_and(spu_cmpgt(b, c), m8), spu_cmpgt(c, b), m4), spu_cmpgt(a, c), m2), spu_cmpgt(c, a), m1)
#define SAO_NB(s, o0, o1, p) spu_shuffle(*(const qb *)((s) + (o0)), *(const qb *)((s) + (o1)), p)
					for (int y = y0r; y < y1r; y += 4, sq += 4 * rs, dq += 4 * dqs) {
						const int n1 = -(y + 1 < y1r), n2 = -(y + 2 < y1r), n3 = -(y + 3 < y1r);
						const uint8_t *s1 = sq + (rs & n1), *s2 = sq + (2 * rs & n2), *s3 = sq + (3 * rs & n3);
						const qb c0 = *(const qb *)sq, c1 = *(const qb *)s1, c2 = *(const qb *)s2, c3 = *(const qb *)s3;
						const qb x0 = SAO_CODE(c0, SAO_NB(sq, a0, a1, pa), SAO_NB(sq, b0, b1, pb));
						const qb x1 = SAO_CODE(c1, SAO_NB(s1, a0, a1, pa), SAO_NB(s1, b0, b1, pb));
						const qb x2 = SAO_CODE(c2, SAO_NB(s2, a0, a1, pa), SAO_NB(s2, b0, b1, pb));
						const qb x3 = SAO_CODE(c3, SAO_NB(s3, a0, a1, pa), SAO_NB(s3, b0, b1, pb));

						dq[0] = SAO_EO(c0, x0);
						dq[dqs & n1] = SAO_EO(c1, x1);
						dq[2 * dqs & n2] = SAO_EO(c2, x2);
						dq[3 * dqs & n3] = SAO_EO(c3, x3);
					}
#undef SAO_NB
#undef SAO_CODE
				}
			else if (__builtin_expect(y1r - y0r >= 4, 1)) {
				/* (no offset: the window's samples copied by group columns, four rows a turn - the loads before the
				   stores - the last turn the rectangle's last four rows: rows copied twice take the same values) */
				const int nr = y1r - y0r, sl = (nr - 4) * rs, dl = (nr - 4) * dqs;

				for (int g = 0; g < ng; g++) {
					const uint8_t *sq = sp + 16 * g, *const sq_l = sq + sl;
					qb *dq = dp + g, *const dq_l = dq + dl;

					for (int y = 0; y < nr; y += 4) {
						const qb c0 = *(const qb *)sq, c1 = *(const qb *)(sq + rs);
						const qb c2 = *(const qb *)(sq + 2 * rs), c3 = *(const qb *)(sq + 3 * rs);
						const intptr_t m = -(intptr_t)(y + 8 <= nr);     /* (a mask: the next turn whole) */

						dq[0] = c0;
						dq[dqs] = c1;
						dq[2 * dqs] = c2;
						dq[3 * dqs] = c3;
						sq = (const uint8_t *)(((intptr_t)(sq + 4 * rs) & m) | ((intptr_t)sq_l & ~m));
						dq = (qb *)(((intptr_t)(dq + 4 * dqs) & m) | ((intptr_t)dq_l & ~m));
					}
				}
			} else
				for (int k = 0; k < ngr; k++) {
					*dp = *(const qb *)sp;
					SAO_STEP;
				}
#undef SAO_STEP
		} else
		for (int y = y0r; y < y1r; y++) {
			const uint8_t *s = io->w + (y - io->wy) * io->ws + (g0 - io->wx);
			qb *d = (qb *)(io->o + (y - io->oy) * io->os + (g0 - io->ox));
			const qb first = d[0], last = d[ng - 1];

			/* (the window's groups need not be aligned here: px_ldu) */
			if (type == 1)
				for (int g = 0; g < ng; g++) {
					const qb c = px_ldu(s + 16 * g);

					d[g] = SAO_BO(c);
				}
			else if (type == 2)
				for (int g = 0; g < ng; g++) {
					const qb c = px_ldu(s + 16 * g);
					const qb a = px_ldu(s + 16 * g + ao), b = px_ldu(s + 16 * g + bo);
					const qb code = spu_or(spu_or(spu_and(spu_cmpgt(c, a), m1), spu_and(spu_cmpgt(a, c), m2)),
					                       spu_or(spu_and(spu_cmpgt(c, b), m4), spu_and(spu_cmpgt(b, c), m8)));

					d[g] = SAO_EO(c, code);
				}
			else
				for (int g = 0; g < ng; g++)
					d[g] = px_ldu(s + 16 * g);
			if (__builtin_expect(masked, 0)) {
				d[0] = spu_sel(d[0], first, lm);
				d[ng - 1] = spu_sel(d[ng - 1], last, rm);
			}
		}
	}
#undef SAO_EO
#undef SAO_BO
	}
	/* the border samples whose neighbour may not be used: their deblocked value */
	if (type == 2 && fix_any) {
		if (!slices) {
			/* (only the picture's border: its first / last row for the classes reading above / below, its first /
			   last column for those reading left / right) */
			if (cls != 0) {
				if (y0r == 0)
					sao_keep_row(io, 0, x0r, x1r);
				if (y1r == io->ph)
					sao_keep_row(io, io->ph - 1, x0r, x1r);
			}
			if (cls != 1)
				for (int y = y0r; y < y1r; y++) {
					if (x0r == 0)
						io->o[(y - io->oy) * io->os - io->ox] = io->w[(y - io->wy) * io->ws - io->wx];
					if (x1r == io->pw)
						io->o[(y - io->oy) * io->os + x1r - 1 - io->ox] = io->w[(y - io->wy) * io->ws + x1r - 1 - io->wx];
				}
		} else
			for (int y = y0r; y < y1r; y++) {
				if (y == by0 || y == by1 - 1 || y == 0 || y == io->ph - 1) {
					for (int x = x0r; x < x1r; x++)
						sao_fix1(io, x, y, cls, ok, bx0, by0, bx1, by1);
				} else if (cls != 1) {
					/* (class 1 reads above and below only) */
					if (x0r == bx0 || x0r == 0)
						sao_fix1(io, x0r, y, cls, ok, bx0, by0, bx1, by1);
					if ((x1r == bx1 || x1r == io->pw) && x1r - 1 != x0r)
						sao_fix1(io, x1r - 1, y, cls, ok, bx0, by0, bx1, by1);
				}
			}
	}
}

#endif
