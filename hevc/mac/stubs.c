/* TEE HEVC - weak stand-ins for modules that are not written yet, so that hevcdec links while the leaves are in
 * progress. A real module's (strong) definition replaces its stand-in at link time. The entropy side's helpers
 * (motion vectors, BS) return zeros: parsing does not depend on them, so a parse-only run stays exact. The pixel
 * side's stand-ins refuse, so no picture is ever made from a missing module. hevcdec reports every stand-in used
 * (hevc_stub_used). hevcdec-full links without this file. */
#include <string.h>

#include "hevc_bs.h"
#include "hevc_filter.h"
#include "hevc_inter.h"
#include "hevc_mv.h"
#include "hevc_rec.h"
#include "hevc_recon.h"

unsigned hevc_stub_used;                     /* bit per stand-in that ran */
#define STUB_MV_MERGE  1u
#define STUB_MV_AMVP   2u
#define STUB_MV_COL    4u
#define STUB_BS        8u
#define STUB_RECON     16u
#define STUB_INTER     32u
#define STUB_DEBLOCK   64u
#define STUB_SAO       128u

__attribute__((weak)) int hevc_mv_merge(const hevc_mvctx *c, int x_cb, int y_cb, int n_cb_s, int x_pb, int y_pb,
                                        int n_pb_w, int n_pb_h, int part_idx, int merge_idx, hevc_mvf *out)
{
	(void)c, (void)x_cb, (void)y_cb, (void)n_cb_s, (void)x_pb, (void)y_pb, (void)n_pb_w, (void)n_pb_h;
	(void)part_idx, (void)merge_idx;
	hevc_stub_used |= STUB_MV_MERGE;
	memset(out, 0, sizeof(*out));
	out->ref_idx[0] = 0;
	out->ref_idx[1] = -1;
	out->ref_slot[0] = c->se->ref_slot[0][0];
	out->ref_slot[1] = -1;
	out->pred = 1;
	return 0;
}

__attribute__((weak)) int hevc_mv_amvp(const hevc_mvctx *c, int x_cb, int y_cb, int n_cb_s, int x_pb, int y_pb,
                                       int n_pb_w, int n_pb_h, int part_idx, int list, int ref_idx, int mvp_flag,
                                       int16_t mvp[2])
{
	(void)c, (void)x_cb, (void)y_cb, (void)n_cb_s, (void)x_pb, (void)y_pb, (void)n_pb_w, (void)n_pb_h;
	(void)part_idx, (void)list, (void)ref_idx, (void)mvp_flag;
	hevc_stub_used |= STUB_MV_AMVP;
	mvp[0] = mvp[1] = 0;
	return 0;
}

__attribute__((weak)) void hevc_mv_colmv_build(const hevc_picmaps *maps, int log2_ctb, int pic_w_ctb, int cur_poc,
                                               hevc_colmv *col, int col_w, int col_h)
{
	(void)maps, (void)log2_ctb, (void)pic_w_ctb, (void)cur_poc;
	hevc_stub_used |= STUB_MV_COL;
	memset(col, 0, sizeof(*col) * (size_t)col_w * (size_t)col_h);
}

__attribute__((weak)) void hevc_bs_ctb(const hevc_sps *sps, const hevc_pps *pps, const hevc_picmaps *maps,
                                       int ctb_addr_rs, uint8_t *bs)
{
	(void)pps, (void)maps, (void)ctb_addr_rs;
	hevc_stub_used |= STUB_BS;
	memset(bs, 0, hevc_rec_bs_bytes(sps->log2_ctb));
}

__attribute__((weak)) int hevc_recon_picture(const hevc_recon_ctx *rc, const uint8_t *rec, size_t size, hevc_err *err)
{
	(void)rc, (void)rec, (void)size;
	hevc_stub_used |= STUB_RECON;
	return hevc_fail(err, HEVC_E_STATE, "hevc_recon_picture: module recon not built (stand-in)");
}

__attribute__((weak)) void hevc_inter_pu(hevc_pic *dst, int x_pb, int y_pb, int n_pb_w, int n_pb_h, int dir,
                                         const int16_t mv[2][2], const hevc_pic *const ref[2], const int ref_idx[2],
                                         const hevc_slice_ent *se)
{
	(void)dst, (void)x_pb, (void)y_pb, (void)n_pb_w, (void)n_pb_h, (void)dir, (void)mv, (void)ref, (void)ref_idx;
	(void)se;
	hevc_stub_used |= STUB_INTER;
}

__attribute__((weak)) void hevc_deblock(hevc_pic *pic, const hevc_filter_info *fi, const hevc_sps *sps,
                                        const hevc_pps *pps, const hevc_slice_ent *slices)
{
	(void)pic, (void)fi, (void)sps, (void)pps, (void)slices;
	hevc_stub_used |= STUB_DEBLOCK;
}

__attribute__((weak)) void hevc_sao(hevc_pic *dst, const hevc_pic *src, const hevc_filter_info *fi,
                                    const hevc_sps *sps, const hevc_pps *pps, const hevc_slice_ent *slices,
                                    const hevc_avail *avail)
{
	(void)dst, (void)src, (void)fi, (void)sps, (void)pps, (void)slices, (void)avail;
	hevc_stub_used |= STUB_SAO;
}
