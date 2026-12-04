/* TEE VP9 SPU Test: the pixel stage on the Mac - see vp9_recon.h. The order and the edge rules follow libvpx's
   decoder (vp9_decodeframe.c: decode_block, dec_build_inter_predictors; vp9_reconintra.c: build_intra_predictors;
   vp9_loopfilter.c: the whole frame after all blocks), the arithmetic is libvpx's own (vp9_refdsp.c). */
#include "vp9_recon.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MIN(a, b) ((a) < (b) ? (a) : (b))

static const uint8_t num_8x8_w[BLOCK_SIZES] = { 1, 1, 1, 1, 1, 2, 2, 2, 4, 4, 4, 8, 8 };
static const uint8_t num_8x8_h[BLOCK_SIZES] = { 1, 1, 1, 1, 2, 1, 2, 4, 2, 4, 8, 4, 8 };
static const uint8_t max_txsize[BLOCK_SIZES] = { 0, 0, 0, 1, 1, 1, 2, 2, 2, 3, 3, 3, 3 };
static const uint8_t uv_bsize[BLOCK_SIZES] = { BLOCK_INVALID, BLOCK_INVALID, BLOCK_INVALID, BLOCK_4X4, BLOCK_4X8, BLOCK_8X4,
                                               BLOCK_8X8, BLOCK_8X16, BLOCK_16X8, BLOCK_16X16, BLOCK_16X32, BLOCK_32X16,
                                               BLOCK_32X32 };
static const uint8_t intra_mode_to_tx_type[INTRA_MODES] = { DCT_DCT, ADST_DCT, DCT_ADST, DCT_DCT, ADST_ADST,
                                                            ADST_DCT, DCT_ADST, DCT_ADST, ADST_DCT, ADST_ADST };
enum { NEED_LEFT = 2, NEED_ABOVE = 4, NEED_ABOVERIGHT = 8 };
static const uint8_t extend_modes[INTRA_MODES] = { NEED_ABOVE | NEED_LEFT, NEED_ABOVE, NEED_LEFT, NEED_ABOVERIGHT,
                                                   NEED_LEFT | NEED_ABOVE, NEED_LEFT | NEED_ABOVE, NEED_LEFT | NEED_ABOVE,
                                                   NEED_LEFT, NEED_ABOVERIGHT, NEED_LEFT | NEED_ABOVE };

static void set_err(char *err, int errlen, const char *fmt, ...)
{
	va_list ap;

	va_start(ap, fmt);
	vsnprintf(err, (size_t)errlen, fmt, ap);
	va_end(ap);
}

void vp9_recon_init(vp9_recon *rc)
{
	int i;

	memset(rc, 0, sizeof(*rc));
	for (i = 0; i < NUM_REF_FRAMES; i++)
		rc->slot[i] = -1;
}

void vp9_recon_free(vp9_recon *rc)
{
	int i;

	for (i = 0; i < VP9_FRAMES; i++)
		free(rc->frames[i].mem);
	free(rc->mi);
	free(rc->grid);
	memset(rc, 0, sizeof(*rc));
}

static int frame_alloc(vp9_frame *f, int w, int h)
{
	const int aw = (w + 63) & ~63, ah = (h + 63) & ~63;
	const int sy = aw + 2 * VP9_PAD, ry = ah + 2 * VP9_PAD, sc = aw / 2 + VP9_PAD, rcn = ah / 2 + VP9_PAD;

	if (f->mem && f->width == w && f->height == h)
		return 0;
	free(f->mem);
	f->mem = calloc((size_t)sy * (size_t)ry + 2 * (size_t)sc * (size_t)rcn, 1);
	if (!f->mem)
		return -1;
	f->stride_y = sy;
	f->stride_c = sc;
	f->y = f->mem + (size_t)VP9_PAD * (size_t)sy + VP9_PAD;
	f->u = f->mem + (size_t)sy * (size_t)ry + (size_t)(VP9_PAD / 2) * (size_t)sc + VP9_PAD / 2;
	f->v = f->u + (size_t)sc * (size_t)rcn;
	f->width = w;
	f->height = h;
	return 0;
}

/* ---- intra (vp9_reconintra.c: build_intra_predictors) ------------------------------------------------------ */

static void predict_intra(const vp9_header *h, int plane, uint8_t *dst, int stride, int mode, int tx_size, int up_available,
                          int left_available, int right_available, int x0, int y0, int to_right, int to_bottom)
{
	const int bs = 4 << tx_size, aw = (h->width + 7) & ~7, ahh = (h->height + 7) & ~7;
	const int frame_width = plane ? aw >> 1 : aw, frame_height = plane ? ahh >> 1 : ahh;
	const uint8_t *ref = dst;
	uint8_t left_col[32], above_data[64 + 16], *above_row = above_data + 16;
	int i;

	memset(above_data, 0, sizeof(above_data));
	memset(left_col, 0, sizeof(left_col));
	if (extend_modes[mode] & NEED_LEFT) {
		if (left_available) {
			if (to_bottom < 0 && y0 + bs > frame_height) {
				const int extend_bottom = frame_height - y0;

				for (i = 0; i < extend_bottom; i++)
					left_col[i] = ref[i * stride - 1];
				for (; i < bs; i++)
					left_col[i] = ref[(extend_bottom - 1) * stride - 1];
			} else {
				for (i = 0; i < bs; i++)
					left_col[i] = ref[i * stride - 1];
			}
		} else {
			memset(left_col, 129, (size_t)bs);
		}
	}
	if (extend_modes[mode] & NEED_ABOVE) {
		if (up_available) {
			const uint8_t *above_ref = ref - stride;

			if (to_right < 0) {
				if (x0 + bs <= frame_width) {
					memcpy(above_row, above_ref, (size_t)bs);
				} else if (x0 <= frame_width) {
					const int r = frame_width - x0;

					memcpy(above_row, above_ref, (size_t)r);
					memset(above_row + r, above_row[r - 1], (size_t)(x0 + bs - frame_width));
				}
			} else {
				memcpy(above_row, above_ref, (size_t)bs);
			}
			above_row[-1] = left_available ? above_ref[-1] : 129;
		} else {
			memset(above_row, 127, (size_t)bs);
			above_row[-1] = 127;
		}
	}
	if (extend_modes[mode] & NEED_ABOVERIGHT) {
		if (up_available) {
			const uint8_t *above_ref = ref - stride;

			if (to_right < 0) {
				if (x0 + 2 * bs <= frame_width) {
					if (right_available && bs == 4) {
						memcpy(above_row, above_ref, (size_t)(2 * bs));
					} else {
						memcpy(above_row, above_ref, (size_t)bs);
						memset(above_row + bs, above_row[bs - 1], (size_t)bs);
					}
				} else if (x0 + bs <= frame_width) {
					const int r = frame_width - x0;

					if (right_available && bs == 4) {
						memcpy(above_row, above_ref, (size_t)r);
						memset(above_row + r, above_row[r - 1], (size_t)(x0 + 2 * bs - frame_width));
					} else {
						memcpy(above_row, above_ref, (size_t)bs);
						memset(above_row + bs, above_row[bs - 1], (size_t)bs);
					}
				} else if (x0 <= frame_width) {
					const int r = frame_width - x0;

					memcpy(above_row, above_ref, (size_t)r);
					memset(above_row + r, above_row[r - 1], (size_t)(x0 + 2 * bs - frame_width));
				}
			} else {
				memcpy(above_row, above_ref, (size_t)bs);
				if (bs == 4 && right_available)
					memcpy(above_row + bs, above_ref + bs, (size_t)bs);
				else
					memset(above_row + bs, above_row[bs - 1], (size_t)bs);
			}
			above_row[-1] = left_available ? above_ref[-1] : 129;
		} else {
			memset(above_row, 127, (size_t)(bs * 2));
			above_row[-1] = 127;
		}
	}
	vp9_ref_intra_predict(mode, tx_size, left_available, up_available, dst, stride, above_row, left_col);
}

/* ---- inter (vp9_decodeframe.c: dec_build_inter_predictors, unscaled; reads outside the reference replicate its
   edge, as build_mc_border does) ---------------------------------------------------------------------------- */

static const int16_t (*const kernels[4])[SUBPEL_TAPS] = { vp9_sub_pel_filters_8, vp9_sub_pel_filters_8lp,
                                                           vp9_sub_pel_filters_8s, vp9_bilinear_filters };

static void predict_inter(const vp9_frame *ref, int plane, uint8_t *dst, int dst_stride, int px, int py, int w, int h,
                          vp9_int_mv mv, int filter, int avg)
{
	const int ss = plane ? 1 : 0;
	const int fw = plane ? (ref->width + 1) >> 1 : ref->width, fh = plane ? (ref->height + 1) >> 1 : ref->height;
	const uint8_t *src = plane == 0 ? ref->y : plane == 1 ? ref->u : ref->v;
	const int sstride = plane ? ref->stride_c : ref->stride_y;
	const int smv_r = mv.as_mv.row * (1 << (1 - ss)), smv_c = mv.as_mv.col * (1 << (1 - ss));
	const int subx = smv_c & 15, suby = smv_r & 15, x0 = px + (smv_c >> 4), y0 = py + (smv_r >> 4);
	const int tw = w + 7, th = h + 7;
	uint8_t tmp[(64 + 7) * (64 + 7)];
	int r, c;

	for (r = 0; r < th; r++) {
		int yy = y0 - 3 + r;
		const uint8_t *row;

		yy = yy < 0 ? 0 : yy > fh - 1 ? fh - 1 : yy;
		row = src + (ptrdiff_t)yy * sstride;
		for (c = 0; c < tw; c++) {
			int xx = x0 - 3 + c;

			xx = xx < 0 ? 0 : xx > fw - 1 ? fw - 1 : xx;
			tmp[r * tw + c] = row[xx];
		}
	}
	vp9_ref_convolve(tmp + 3 * tw + 3, tw, dst, dst_stride, (const InterpKernel *)kernels[filter], subx, suby, w, h, avg);
}

static int round_q4(int v)
{
	return (v < 0 ? v - 2 : v + 2) / 4;
}

/* ---- a frame ------------------------------------------------------------------------------------------------------ */

/* a block record (vp9_dec.h), unpacked */
typedef struct {
	int mi_row, mi_col, sb_type, flags, tx_size, interp_filter, segment_id, mode, uv_mode;
	int8_t ref_frame[2];
	uint8_t bmode[4];
	vp9_int_mv mv[2], bmv[4][2];
} rec_block;

static vp9_int_mv rec_mv(const uint16_t *w)
{
	vp9_int_mv m;

	m.as_mv.row = (int16_t)w[0];
	m.as_mv.col = (int16_t)w[1];
	return m;
}

/* the head and vectors at q; returns where the transform data start */
static const uint8_t *rec_unpack(const uint8_t *q, rec_block *b)
{
	const uint16_t *w = (const uint16_t *)q;

	memset(b, 0, sizeof(*b));
	b->mi_row = w[0];
	b->mi_col = w[1];
	b->sb_type = w[2] >> 8;
	b->flags = w[2] & 0xFF;
	b->tx_size = w[3] >> 8;
	b->interp_filter = (w[3] >> 4) & 15;
	b->segment_id = w[3] & 15;
	b->mode = w[4] >> 8;
	b->uv_mode = w[4] & 0xFF;
	b->ref_frame[0] = (int8_t)(w[5] >> 8);
	b->ref_frame[1] = (int8_t)(w[5] & 0xFF);
	q += 16;
	if (b->flags & VP9_RB_INTER) {
		const int compound = (b->flags & VP9_RB_COMPOUND) != 0;

		b->mv[0] = rec_mv(w + 6);
		if (b->sb_type < BLOCK_8X8) {
			int ref, k;

			for (ref = 0; ref < 1 + compound; ref++, q += 16)
				for (k = 0; k < 4; k++)
					b->bmv[k][ref] = rec_mv((const uint16_t *)q + 2 * k);
			b->mv[0] = b->bmv[3][0];
			b->mv[1] = b->bmv[3][1];
		} else if (compound) {
			b->mv[1] = rec_mv((const uint16_t *)q);
			q += 16;
		}
	} else {
		b->bmode[0] = (uint8_t)(w[6] >> 8);
		b->bmode[1] = (uint8_t)w[6];
		b->bmode[2] = (uint8_t)(w[7] >> 8);
		b->bmode[3] = (uint8_t)w[7];
	}
	return q;
}

int vp9_recon_frame(vp9_recon *rc, const vp9_header *h, const uint8_t *records, long bytes, char *err, int errlen)
{
	const uint8_t *p = records, *end = records + bytes;
	const int intra_frame = h->frame_type == KEY_FRAME || h->intra_only;
	const vp9_frame *refs[3] = { NULL, NULL, NULL };
	vp9_frame *f;
	int fi, i, tile_col_start = 0;

	for (fi = 0; fi < VP9_FRAMES && rc->frames[fi].refs; fi++)
		;
	if (fi == VP9_FRAMES) {
		set_err(err, errlen, "no free frame buffer");
		return -1;
	}
	f = &rc->frames[fi];
	if (frame_alloc(f, h->width, h->height) != 0) {
		set_err(err, errlen, "no memory for a %dx%d frame", h->width, h->height);
		return -1;
	}
	if (!intra_frame)
		for (i = 0; i < 3; i++) {
			const int s = rc->slot[h->ref_frame_idx[i]];

			if (s < 0) {
				set_err(err, errlen, "reference slot %d is empty", h->ref_frame_idx[i]);
				return -1;
			}
			refs[i] = &rc->frames[s];
		}
	if (h->mi_rows * h->mi_cols > rc->mi_alloc) {
		free(rc->mi);
		free(rc->grid);
		rc->mi_alloc = h->mi_rows * h->mi_cols;
		rc->mi = calloc((size_t)rc->mi_alloc, sizeof(vp9_mi));
		rc->grid = calloc((size_t)rc->mi_alloc, sizeof(vp9_mi *));
		if (!rc->mi || !rc->grid) {
			set_err(err, errlen, "no memory for the mode info");
			return -1;
		}
	}
	while (p + 16 <= end) {
		const uint16_t *w = (const uint16_t *)p;
		rec_block rb;
		const uint8_t *coef;
		vp9_mi *mi;
		int bsize, bw, bh, to_right, to_bottom, x, y, plane, has_coefs, is_inter, eobtotal = 0;

		if (w[0] == VP9_REC_TILE_HI && w[1] == VP9_REC_TILE_LO) {
			tile_col_start = (int16_t)w[2];
			p += 16;
			continue;
		}
		if (w[0] == VP9_REC_END && w[1] == VP9_REC_END) {
			p += 16;
			continue;
		}
		coef = rec_unpack(p, &rb);
		if (rb.sb_type >= BLOCK_SIZES || rb.mi_row >= h->mi_rows || rb.mi_col >= h->mi_cols) {
			set_err(err, errlen, "records broken at %ld", (long)(p - records));
			return -1;
		}
		bsize = rb.sb_type;
		bw = num_8x8_w[bsize];
		bh = num_8x8_h[bsize];
		to_right = ((h->mi_cols - bw - rb.mi_col) * 8) * 8;
		to_bottom = ((h->mi_rows - bh - rb.mi_row) * 8) * 8;
		has_coefs = (rb.flags & VP9_RB_COEFS) != 0;
		is_inter = (rb.flags & VP9_RB_INTER) != 0;
		/* the mode info, for the loop filter */
		mi = &rc->mi[rb.mi_row * h->mi_cols + rb.mi_col];
		memset(mi, 0, sizeof(*mi));
		mi->sb_type = (uint8_t)rb.sb_type;
		mi->mode = (uint8_t)rb.mode;
		mi->tx_size = (uint8_t)rb.tx_size;
		mi->segment_id = (uint8_t)rb.segment_id;
		mi->ref_frame[0] = rb.ref_frame[0];
		mi->ref_frame[1] = rb.ref_frame[1];
		for (y = 0; y < MIN(bh, h->mi_rows - rb.mi_row); y++)
			for (x = 0; x < MIN(bw, h->mi_cols - rb.mi_col); x++)
				rc->grid[(rb.mi_row + y) * h->mi_cols + rb.mi_col + x] = mi;
		if (is_inter) {
			const int compound = rb.ref_frame[1] > INTRA_FRAME;
			int ref;

			for (ref = 0; ref < 1 + compound; ref++) {
				const vp9_frame *rf = refs[rb.ref_frame[ref] - LAST_FRAME];

				for (plane = 0; plane < 3; plane++) {
					const int ss = plane ? 1 : 0, n4w = (bw * 2) >> ss, n4h = (bh * 2) >> ss;
					uint8_t *base = plane == 0 ? f->y : plane == 1 ? f->u : f->v;
					const int stride = plane ? f->stride_c : f->stride_y;
					const int px = (rb.mi_col * 8) >> ss, py = (rb.mi_row * 8) >> ss;

					if (bsize < BLOCK_8X8) {
						if (!plane) {
							for (i = 0; i < 4; i++) {
								const int ox = (i & 1) * 4, oy = (i >> 1) * 4;

								predict_inter(rf, 0, base + (size_t)(py + oy) * (size_t)stride + px + ox, stride, px + ox, py + oy, 4, 4,
								              rb.bmv[i][ref], rb.interp_filter, ref);
							}
						} else {
							vp9_int_mv m;

							m.as_mv.row = (int16_t)round_q4(rb.bmv[0][ref].as_mv.row + rb.bmv[1][ref].as_mv.row +
							                                rb.bmv[2][ref].as_mv.row + rb.bmv[3][ref].as_mv.row);
							m.as_mv.col = (int16_t)round_q4(rb.bmv[0][ref].as_mv.col + rb.bmv[1][ref].as_mv.col +
							                                rb.bmv[2][ref].as_mv.col + rb.bmv[3][ref].as_mv.col);
							predict_inter(rf, plane, base + (size_t)py * (size_t)stride + px, stride, px, py, 4, 4, m, rb.interp_filter,
							              ref);
						}
					} else {
						predict_inter(rf, plane, base + (size_t)py * (size_t)stride + px, stride, px, py, n4w * 4, n4h * 4, rb.mv[ref],
						              rb.interp_filter, ref);
					}
				}
			}
		}
		/* intra prediction and residual, transform block by transform block */
		for (plane = 0; plane < 3; plane++) {
			const int ss = plane ? 1 : 0;
			const int tx_size = plane ? (bsize < BLOCK_8X8 ? TX_4X4 : MIN(rb.tx_size, max_txsize[uv_bsize[bsize]])) : rb.tx_size;
			const int n4_w = (bw << 1) >> ss, n4_h = (bh << 1) >> ss, step = 1 << tx_size;
			const int max_w = n4_w + (to_right >= 0 ? 0 : to_right >> (5 + ss));
			const int max_h = n4_h + (to_bottom >= 0 ? 0 : to_bottom >> (5 + ss));
			uint8_t *base = plane == 0 ? f->y : plane == 1 ? f->u : f->v;
			const int stride = plane ? f->stride_c : f->stride_y;
			const int px = (rb.mi_col * 8) >> ss, py = (rb.mi_row * 8) >> ss;
			int row, col;

			if (is_inter && !has_coefs)
				continue;
			for (row = 0; row < max_h; row += step)
				for (col = 0; col < max_w; col += step) {
					uint8_t *dst = base + (size_t)(py + 4 * row) * (size_t)stride + px + 4 * col;
					int tx_type = DCT_DCT;

					if (!is_inter) {
						const int mode = plane ? rb.uv_mode : (bsize < BLOCK_8X8 ? rb.bmode[(row << 1) + col] : rb.mode);
						const int have_top = row || rb.mi_row > 0;
						const int have_left = col || rb.mi_col > tile_col_start;
						const int have_right = (col + step) < n4_w;

						predict_intra(h, plane, dst, stride, mode, tx_size, have_top, have_left, have_right, px + 4 * col,
						              py + 4 * row, to_right, to_bottom);
						if (!plane && !h->lossless)
							tx_type = intra_mode_to_tx_type[mode];
					}
					if (has_coefs) {
						const uint16_t eob = *(const uint16_t *)coef;

						eobtotal += eob;
						if (eob) {
							tran_low_t dq[32 * 32];
							const int nnz = ((const uint16_t *)coef)[1];
							const uint8_t *q = coef + 4;
							int k;

							memset(dq, 0, sizeof(tran_low_t) * (size_t)(16 << (tx_size << 1)));
							for (k = 0; k < nnz; k++, q += 4)
								dq[*(const uint16_t *)q] = *(const int16_t *)(q + 2);
							vp9_ref_inverse_transform(tx_size, tx_size == TX_32X32 ? DCT_DCT : tx_type, h->lossless, dq, dst, stride);
							coef += 4 + 4 * (size_t)nnz;
						} else {
							coef += 2;
						}
					}
				}
		}
		/* the loop filter's skip: not coded, or an inter block of 8x8+ without residual */
		mi->skip = (uint8_t)(!has_coefs || (is_inter && bsize >= BLOCK_8X8 && eobtotal == 0));
		p = records + (((coef - records) + 15) & ~15);
	}
	/* the loop filter: the whole frame, superblock by superblock */
	if (h->lf_level) {
		vp9_lf_common *lf = &rc->lf;
		int s, k, mi_row, mi_col;

		lf->mi_rows = h->mi_rows;
		lf->mi_cols = h->mi_cols;
		lf->mi_stride = h->mi_cols;
		if (!rc->lf_ready) {
			lf->lf.sharpness_level = 0;
			vp9_ref_lf_init(lf);
			rc->lf_ready = 1;
		}
		lf->lf.filter_level = h->lf_level;
		lf->lf.sharpness_level = h->lf_sharpness;
		lf->lf.mode_ref_delta_enabled = (uint8_t)h->lf_delta_enabled;
		for (k = 0; k < 4; k++)
			lf->lf.ref_deltas[k] = (signed char)h->lf_ref_deltas[k];
		lf->lf.mode_deltas[0] = (signed char)h->lf_mode_deltas[0];
		lf->lf.mode_deltas[1] = (signed char)h->lf_mode_deltas[1];
		lf->seg.enabled = (uint8_t)h->seg_enabled;
		lf->seg.abs_delta = (uint8_t)h->seg_abs_delta;
		for (s = 0; s < MAX_SEGMENTS; s++) {
			lf->seg.feature_mask[s] = 0;
			for (k = 0; k < SEG_LVL_MAX; k++) {
				if (h->seg_feature_enabled[s][k])
					lf->seg.feature_mask[s] |= 1u << k;
				lf->seg.feature_data[s][k] = (int16_t)h->seg_feature_data[s][k];
			}
		}
		vp9_ref_lf_frame_init(lf, h->lf_level);
		for (mi_row = 0; mi_row < h->mi_rows; mi_row += 8)
			for (mi_col = 0; mi_col < h->mi_cols; mi_col += 8)
				vp9_ref_lf_superblock(lf, rc->grid, mi_row, mi_col, f->y, f->stride_y, f->u, f->v, f->stride_c);
	}
	return fi;
}

void vp9_recon_refresh(vp9_recon *rc, const vp9_header *h, int f)
{
	int i;

	for (i = 0; i < NUM_REF_FRAMES; i++)
		if (h->refresh_frame_flags & (1 << i)) {
			if (rc->slot[i] >= 0)
				rc->frames[rc->slot[i]].refs--;
			rc->slot[i] = f;
			rc->frames[f].refs++;
		}
}
