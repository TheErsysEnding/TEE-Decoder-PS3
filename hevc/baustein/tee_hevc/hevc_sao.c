/* TEE HEVC building block - made by hevc/baustein/make_baustein.sh from hevc/common/hevc_sao.c; do not edit here: change the
   project's file and run the script again. */
/* TEE HEVC - sample adaptive offset of a deblocked picture (8.7.3), pixel side.
 *
 * 8.7.3.1: saoPicture starts as a copy of the deblocked picture; every CTB whose slice has slice_sao_luma_flag
 * (luma) / slice_sao_chroma_flag (chroma) set runs the CTB modification process 8.7.3.2 for that component. All
 * decisions read the deblocked samples (src), never samples SAO has already changed, so src -> dst needs no order.
 *
 * 8.7.3.2, per sample of the CTB inside the picture:
 *   unchanged  pcm with pcm_loop_filter_disabled_flag, cu_transquant_bypass_flag (fi->nofilt4), SaoTypeIdx 0
 *   edge (2)   hPos / vPos from Table 8-13 by SaoEoClass; edgeIdx = 0 (sample unchanged) when a neighbour lies outside
 *              the picture, or in another slice where the later of the two slices (in decoding order, i.e. by
 *              MinTbAddrZs) has slice_loop_filter_across_slices_enabled_flag 0 (no tiles in version 1); otherwise
 *              edgeIdx = 2 + Sign(c - a) + Sign(c - b), 0 / 1 / 2 mapped to 1 / 2 / 0
 *   band (1)   bandTable[(k + sao_band_position) & 31] = k + 1, bandIdx = bandTable[sample >> (bitDepth - 5)]
 *   result     Clip3(0, 255, sample + SaoOffsetVal[idx]), SaoOffsetVal[0] = 0 (hevc_sao_ctb.offset = [1..4])
 * Samples of different slices always lie in different CTBs, so the slice rule is decided once per neighbouring CTB.
 *
 * 8-bit 4:2:0 only (version 1). Integer arithmetic, no allocation. */
#include "hevc_filter.h"

#include <string.h>

static inline uint8_t clip1(int v)
{
	return (uint8_t)(v < 0 ? 0 : v > 255 ? 255 : v);
}

static inline int sign3(int v)
{
	return (v > 0) - (v < 0);
}

/* decoding order of a CTB: MinTbAddrZs of its first minimum transform block (6.5.2); without avail the raster
   address, which is the same order when there are no tiles */
static inline uint32_t ctb_order(const hevc_avail *avail, int rx, int ry, int ctb_addr_rs)
{
	if (!avail || !avail->min_tb_addr_zs)
		return (uint32_t)ctb_addr_rs;
	{
		const int shift = avail->log2_ctb - avail->log2_min_tb;

		return avail->min_tb_addr_zs[(size_t)(ry << shift) * avail->min_tb_w + (size_t)(rx << shift)];
	}
}

/* ok[1 + dy][1 + dx]: may the edge classification of a sample of CTB (rx, ry) use a neighbour sample in CTB
   (rx + dx, ry + dy)? (8.7.3.2: a neighbour in another slice is unusable when the slice that comes later in decoding
   order has slice_loop_filter_across_slices_enabled_flag 0.) Neighbours outside the picture are tested per sample. */
static void sao_neighbours(const hevc_filter_info *fi, const hevc_sps *sps, const hevc_slice_ent *slices,
                           const hevc_avail *avail, int rx, int ry, uint8_t ok[3][3])
{
	const int ctb = ry * sps->pic_w_ctb + rx;
	const hevc_slice_ent *se = &slices[fi->ctb_slice[ctb]];
	const uint32_t order = ctb_order(avail, rx, ry, ctb);

	for (int dy = -1; dy <= 1; dy++)
		for (int dx = -1; dx <= 1; dx++) {
			const int nx = rx + dx, ny = ry + dy, nb = ny * sps->pic_w_ctb + nx;
			int v;

			if (nx < 0 || ny < 0 || nx >= sps->pic_w_ctb || ny >= sps->pic_h_ctb || fi->ctb_slice[nb] < 0)
				v = 0;
			else if (dx == 0 && dy == 0)
				v = 1;
			else {
				const hevc_slice_ent *sn = &slices[fi->ctb_slice[nb]];

				if (sn->slice_addr_rs == se->slice_addr_rs)
					v = 1;                               /* same slice */
				else
					v = (ctb_order(avail, nx, ny, nb) > order ? sn : se)->lf_across_slices != 0;
			}
			ok[dy + 1][dx + 1] = (uint8_t)v;
		}
}

/* Table 8-13: (hPos[0], vPos[0]), (hPos[1], vPos[1]) per SaoEoClass */
static const int8_t eo_pos[4][2][2] = {
	{ { -1, 0 }, { 1, 0 } },                             /* 0: horizontal */
	{ { 0, -1 }, { 0, 1 } },                             /* 1: vertical */
	{ { -1, -1 }, { 1, 1 } },                            /* 2: 135 degrees */
	{ { 1, -1 }, { -1, 1 } },                            /* 3: 45 degrees */
};

void hevc_sao(hevc_pic *dst, const hevc_pic *src, const hevc_filter_info *fi, const hevc_sps *sps,
              const hevc_pps *pps, const hevc_slice_ent *slices, const hevc_avail *avail)
{
	static const uint8_t edge_map[5] = { 1, 2, 0, 3, 4 };   /* edgeIdx 0, 1, 2 -> 1, 2, 0; 3, 4 unchanged */
	const int log2 = sps->log2_ctb;

	(void)pps;                                           /* no tiles in version 1 */
	for (int ry = 0; ry < sps->pic_h_ctb; ry++)
		for (int rx = 0; rx < sps->pic_w_ctb; rx++) {
			const int ctb = ry * sps->pic_w_ctb + rx;
			const int si = fi->ctb_slice[ctb];
			const hevc_slice_ent *se = si >= 0 ? &slices[si] : NULL;
			const hevc_sao_ctb *sp = &fi->sao[ctb];
			uint8_t ok[3][3];
			int have_ok = 0;

			for (int c = 0; c < 3; c++) {
				const int sub = c ? 1 : 0;           /* 4:2:0: chroma CTB and picture are half size */
				const int cs = 1 << (log2 - sub);
				const int pw = sps->pic_w >> sub, ph = sps->pic_h >> sub;
				const int x0 = rx * cs, y0 = ry * cs;
				const int w = x0 + cs <= pw ? cs : pw - x0, h = y0 + cs <= ph ? cs : ph - y0;
				const ptrdiff_t ss = src->stride[c], ds = dst->stride[c];
				const uint8_t *s = src->plane[c] + (size_t)y0 * ss;
				uint8_t *d = dst->plane[c] + (size_t)y0 * ds;
				const int type = (se && sps->sao && (c ? se->sao_chroma : se->sao_luma)) ? sp->type[c] : 0;
				int off[5];

				if (type != 1 && type != 2) {        /* SaoTypeIdx 0 (or SAO off in the slice): copy */
					for (int j = 0; j < h; j++, s += ss, d += ds)
						memcpy(d + x0, s + x0, (size_t)w);
					continue;
				}
				off[0] = 0;
				for (int k = 0; k < 4; k++)
					off[k + 1] = sp->offset[c][k];
				if (type == 1) {
					/* band offset: bandShift = bitDepth - 5 = 3 */
					int band[32];

					memset(band, 0, sizeof(band));
					for (int k = 0; k < 4; k++)
						band[(k + sp->band_pos[c]) & 31] = off[k + 1];
					for (int j = 0; j < h; j++, s += ss, d += ds) {
						const uint8_t *nf = fi->nofilt4 + (size_t)(((y0 + j) << sub) >> 2) * fi->w4;

						for (int x = x0; x < x0 + w; x++)
							d[x] = nf[(x << sub) >> 2] ? s[x] : clip1(s[x] + band[s[x] >> 3]);
					}
				} else {
					/* edge offset */
					const int cls = sp->eo_class[c] & 3;
					const int ax = eo_pos[cls][0][0], ay = eo_pos[cls][0][1];
					const int bx = eo_pos[cls][1][0], by = eo_pos[cls][1][1];

					if (!have_ok) {
						sao_neighbours(fi, sps, slices, avail, rx, ry, ok);
						have_ok = 1;
					}
					for (int j = 0; j < h; j++, s += ss, d += ds) {
						const int y = y0 + j;
						const uint8_t *nf = fi->nofilt4 + (size_t)((y << sub) >> 2) * fi->w4;
						const int ya = y + ay, yb = y + by;
						/* CTB row of the neighbours: 0 above, 1 this CTB, 2 below; -1 outside the picture */
						const int ga = ya < 0 || ya >= ph ? -1 : ya < y0 ? 0 : ya >= y0 + cs ? 2 : 1;
						const int gb = yb < 0 || yb >= ph ? -1 : yb < y0 ? 0 : yb >= y0 + cs ? 2 : 1;
						const uint8_t *sa = ga < 0 ? s : s + ay * ss, *sb = gb < 0 ? s : s + by * ss;

						for (int x = x0; x < x0 + w; x++) {
							const int xa = x + ax, xb = x + bx;
							int e;

							if (nf[(x << sub) >> 2] || ga < 0 || gb < 0 || xa < 0 || xa >= pw || xb < 0 || xb >= pw ||
							    !ok[ga][xa < x0 ? 0 : xa >= x0 + cs ? 2 : 1] ||
							    !ok[gb][xb < x0 ? 0 : xb >= x0 + cs ? 2 : 1]) {
								d[x] = s[x];             /* not modified / edgeIdx 0 */
								continue;
							}
							e = edge_map[2 + sign3(s[x] - sa[xa]) + sign3(s[x] - sb[xb])];
							d[x] = clip1(s[x] + off[e]);
						}
					}
				}
			}
		}
}
