static __attribute__((noinline)) int plan_block_baseline(const rec_q *b, uint32_t pos, uint32_t coef, int slot, int cap)
{
	const rhead hd = b->h;
	const uint32_t tf = RH(hd, 2), rf = RH(hd, 5);
	const int bsize = (int)(tf >> 8), compound = (int8_t)(rf & 0xFF) > INTRA_FRAME;
	const int big = compound && (bsize == BLOCK_64X64 || bsize == BLOCK_32X64);
	const int x = (int)RH(hd, 1) * 8, y = (int)RH(hd, 0) * 8;
	plan_ctx c;
	int ref, i;

	if (big && cap <= ARENA_HALF)
		return 0;
	c.p = &plans[slot];
	c.abase = warena + slot * ARENA_HALF;
	c.l = wlist + slot * LIST_HALF;
	c.used = c.n = c.slow = c.wait = 0;
	c.slot = slot;
	c.filt = (int)(RH(hd, 3) >> 4) & 3;
	for (ref = 0; ref < 1 + compound; ref++) {
		const int k0 = (int)(int8_t)(ref ? rf & 0xFF : rf >> 8) - LAST_FRAME, k = k0 < 0 ? 0 : k0 > 2 ? 2 : k0;
		const rvec mvv = b->mv[ref];

		if (bsize >= BLOCK_8X8) {
			const int w = num_8x8_w[bsize] * 8, h = num_8x8_h[bsize] * 8, mr = RV(mvv, 0), mc = RV(mvv, 1);

			plan_win(&c, ref, k, 0, x, y, mr, mc, w, h, 0, 0);
			plan_win(&c, ref, k, 1, x >> 1, y >> 1, mr, mc, w >> 1, h >> 1, 0, 0);
			plan_win(&c, ref, k, 2, x >> 1, y >> 1, mr, mc, w >> 1, h >> 1, 0, 0);
		} else {
			const int mr = (int16_t)round_q4(RV(mvv, 0) + RV(mvv, 2) + RV(mvv, 4) + RV(mvv, 6));
			const int mc = (int16_t)round_q4(RV(mvv, 1) + RV(mvv, 3) + RV(mvv, 5) + RV(mvv, 7));

			for (i = 0; i < 4; i++)
				plan_win(&c, ref, k, 0, x, y, RV(mvv, 2 * i), RV(mvv, 2 * i + 1), 4, 4, (i & 1) * 4, (i >> 1) * 4);
			plan_win(&c, ref, k, 1, x >> 1, y >> 1, mr, mc, 4, 4, 0, 0);
			plan_win(&c, ref, k, 2, x >> 1, y >> 1, mr, mc, 4, 4, 0, 0);
		}
	}
	if (c.wait)
		return 512 | (c.wait - 1);
	meta_put(&c.p->m, pos, c.n, big, coef);
	return c.n | c.slow << 8;
}

