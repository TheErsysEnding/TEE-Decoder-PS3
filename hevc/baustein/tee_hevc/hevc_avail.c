/* TEE HEVC building block - made by hevc/baustein/make_baustein.sh from hevc/common/hevc_avail.c; do not edit here: change the
   project's file and run the script again. */
/* TEE HEVC - scan orders and neighbour availability (6.4.1, 6.4.2, 6.5.2) */
#include "hevc_avail.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>

int hevc_fail(hevc_err *e, int code, const char *fmt, ...)
{
	if (e && e->code == 0) {
		va_list ap;

		e->code = code;
		va_start(ap, fmt);
		vsnprintf(e->msg, sizeof(e->msg), fmt, ap);
		va_end(ap);
	}
	return code;
}

int hevc_avail_init(hevc_avail *a, const hevc_sps *sps, hevc_err *err)
{
	const int shift = sps->log2_ctb - sps->log2_min_tb;

	a->pic_w = sps->pic_w;
	a->pic_h = sps->pic_h;
	a->log2_ctb = sps->log2_ctb;
	a->log2_min_tb = sps->log2_min_tb;
	a->pic_w_ctb = sps->pic_w_ctb;
	a->pic_h_ctb = sps->pic_h_ctb;
	/* MinTbAddrZs covers whole CTBs (6.5.2: x < PicWidthInCtbsY << (CtbLog2SizeY - MinTbLog2SizeY)) */
	a->min_tb_w = sps->pic_w_ctb << shift;
	a->min_tb_h = sps->pic_h_ctb << shift;
	a->min_tb_addr_zs = malloc((size_t)a->min_tb_w * a->min_tb_h * sizeof(uint32_t));
	if (!a->min_tb_addr_zs)
		return hevc_fail(err, HEVC_E_MEMORY, "availability table (%d x %d)", a->min_tb_w, a->min_tb_h);
	for (int y = 0; y < a->min_tb_h; y++)
		for (int x = 0; x < a->min_tb_w; x++) {
			const int tb_x = (x << sps->log2_min_tb) >> sps->log2_ctb;
			const int tb_y = (y << sps->log2_min_tb) >> sps->log2_ctb;
			const uint32_t ctb_addr_rs = (uint32_t)(sps->pic_w_ctb * tb_y + tb_x);   /* = CtbAddrRsToTs (no tiles) */
			uint32_t v = ctb_addr_rs << (shift * 2), p = 0;

			for (int i = 0; i < shift; i++) {
				const uint32_t m = 1u << i;

				p += ((m & (uint32_t)x) ? m * m : 0) + ((m & (uint32_t)y) ? 2 * m * m : 0);
			}
			a->min_tb_addr_zs[(size_t)y * a->min_tb_w + x] = v + p;
		}
	return HEVC_OK;
}

void hevc_avail_free(hevc_avail *a)
{
	free(a->min_tb_addr_zs);
	a->min_tb_addr_zs = NULL;
}

int hevc_avail_zs(const hevc_avail *a, const uint32_t *ctb_slice_addr, int x_cur, int y_cur, int x_nb, int y_nb)
{
	if (x_nb < 0 || y_nb < 0 || x_nb >= a->pic_w || y_nb >= a->pic_h)
		return 0;
	{
		const uint32_t zn = a->min_tb_addr_zs[(size_t)(y_nb >> a->log2_min_tb) * a->min_tb_w + (x_nb >> a->log2_min_tb)];
		const uint32_t zc = a->min_tb_addr_zs[(size_t)(y_cur >> a->log2_min_tb) * a->min_tb_w + (x_cur >> a->log2_min_tb)];

		if (zn > zc)
			return 0;
	}
	{
		const int cn = (y_nb >> a->log2_ctb) * a->pic_w_ctb + (x_nb >> a->log2_ctb);
		const int cc = (y_cur >> a->log2_ctb) * a->pic_w_ctb + (x_cur >> a->log2_ctb);

		/* different slice (SliceAddrRs), or not decoded yet; one tile only in version 1 */
		if (ctb_slice_addr[cn] == HEVC_NO_SLICE || ctb_slice_addr[cn] != ctb_slice_addr[cc])
			return 0;
	}
	return 1;
}

int hevc_avail_pb(const hevc_avail *a, const uint32_t *ctb_slice_addr, int x_cb, int y_cb, int n_cb_s, int x_pb,
                  int y_pb, int n_pb_w, int n_pb_h, int part_idx, int x_nb, int y_nb)
{
	const int same_cb = x_cb <= x_nb && y_cb <= y_nb && x_cb + n_cb_s > x_nb && y_cb + n_cb_s > y_nb;

	if (!same_cb)
		return hevc_avail_zs(a, ctb_slice_addr, x_pb, y_pb, x_nb, y_nb);
	/* the second PU of an NxN split must not use the third (not decoded yet) */
	if ((n_pb_w << 1) == n_cb_s && (n_pb_h << 1) == n_cb_s && part_idx == 1 && y_cb + n_pb_h <= y_nb &&
	    x_cb + n_pb_w > x_nb)
		return 0;
	return 1;
}
