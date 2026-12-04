/* Original 3.12 context functions, retained only as a regression oracle. */
static int ctx_single_ref_p1(const tile_ctx *t)
{
	const vp9_nb *a = t->above, *l = t->left;
	int c;

	if (a && l) {
		const int ai = !IS_INTER(a), li = !IS_INTER(l);

		if (ai && li) {
			c = 2;
		} else if (ai || li) {
			const vp9_nb *e = ai ? l : a;

			if (!HAS_SECOND(e))
				c = 4 * (e->ref_frame[0] == LAST_FRAME);
			else
				c = 1 + (e->ref_frame[0] == LAST_FRAME || e->ref_frame[1] == LAST_FRAME);
		} else {
			const int a2 = HAS_SECOND(a), l2 = HAS_SECOND(l);
			const int a0 = a->ref_frame[0], a1 = a->ref_frame[1], l0 = l->ref_frame[0], l1 = l->ref_frame[1];

			if (a2 && l2) {
				c = 1 + (a0 == LAST_FRAME || a1 == LAST_FRAME || l0 == LAST_FRAME || l1 == LAST_FRAME);
			} else if (a2 || l2) {
				const int rfs = !a2 ? a0 : l0, crf1 = a2 ? a0 : l0, crf2 = a2 ? a1 : l1;

				if (rfs == LAST_FRAME)
					c = 3 + (crf1 == LAST_FRAME || crf2 == LAST_FRAME);
				else
					c = (crf1 == LAST_FRAME || crf2 == LAST_FRAME);
			} else {
				c = 2 * (a0 == LAST_FRAME) + 2 * (l0 == LAST_FRAME);
			}
		}
	} else if (a || l) {
		const vp9_nb *e = a ? a : l;

		if (!IS_INTER(e))
			c = 2;
		else if (!HAS_SECOND(e))
			c = 4 * (e->ref_frame[0] == LAST_FRAME);
		else
			c = 1 + (e->ref_frame[0] == LAST_FRAME || e->ref_frame[1] == LAST_FRAME);
	} else {
		c = 2;
	}
	return c;
}

static int ctx_single_ref_p2(const tile_ctx *t)
{
	const vp9_nb *a = t->above, *l = t->left;
	int c;

	if (a && l) {
		const int ai = !IS_INTER(a), li = !IS_INTER(l);

		if (ai && li) {
			c = 2;
		} else if (ai || li) {
			const vp9_nb *e = ai ? l : a;

			if (!HAS_SECOND(e)) {
				if (e->ref_frame[0] == LAST_FRAME)
					c = 3;
				else
					c = 4 * (e->ref_frame[0] == GOLDEN_FRAME);
			} else {
				c = 1 + 2 * (e->ref_frame[0] == GOLDEN_FRAME || e->ref_frame[1] == GOLDEN_FRAME);
			}
		} else {
			const int a2 = HAS_SECOND(a), l2 = HAS_SECOND(l);
			const int a0 = a->ref_frame[0], a1 = a->ref_frame[1], l0 = l->ref_frame[0], l1 = l->ref_frame[1];

			if (a2 && l2) {
				if (a0 == l0 && a1 == l1)
					c = 3 * (a0 == GOLDEN_FRAME || a1 == GOLDEN_FRAME || l0 == GOLDEN_FRAME || l1 == GOLDEN_FRAME);
				else
					c = 2;
			} else if (a2 || l2) {
				const int rfs = !a2 ? a0 : l0, crf1 = a2 ? a0 : l0, crf2 = a2 ? a1 : l1;

				if (rfs == GOLDEN_FRAME)
					c = 3 + (crf1 == GOLDEN_FRAME || crf2 == GOLDEN_FRAME);
				else if (rfs == ALTREF_FRAME)
					c = crf1 == GOLDEN_FRAME || crf2 == GOLDEN_FRAME;
				else
					c = 1 + 2 * (crf1 == GOLDEN_FRAME || crf2 == GOLDEN_FRAME);
			} else {
				if (a0 == LAST_FRAME && l0 == LAST_FRAME) {
					c = 3;
				} else if (a0 == LAST_FRAME || l0 == LAST_FRAME) {
					const int e0 = (a0 == LAST_FRAME) ? l0 : a0;

					c = 4 * (e0 == GOLDEN_FRAME);
				} else {
					c = 2 * (a0 == GOLDEN_FRAME) + 2 * (l0 == GOLDEN_FRAME);
				}
			}
		}
	} else if (a || l) {
		const vp9_nb *e = a ? a : l;

		if (!IS_INTER(e) || (e->ref_frame[0] == LAST_FRAME && !HAS_SECOND(e)))
			c = 2;
		else if (!HAS_SECOND(e))
			c = 4 * (e->ref_frame[0] == GOLDEN_FRAME);
		else
			c = 3 * (e->ref_frame[0] == GOLDEN_FRAME || e->ref_frame[1] == GOLDEN_FRAME);
	} else {
		c = 2;
	}
	return c;
}
/* -- symbols -- */
