/* TEE HEVC building block - made by hevc/baustein/make_baustein.sh from hevc/common/hevc_filter.h; do not edit here: change the
   project's file and run the script again. */
/* TEE HEVC - in-loop filters of a reconstructed picture: deblocking (8.7.2) and sample adaptive offset (8.7.3).
 * Owner: leaf "filters" (also hevc_bs.c). Called by the PPU side after hevc_recon_picture. */
#ifndef HEVC_FILTER_H
#define HEVC_FILTER_H

#include "hevc.h"
#include "hevc_avail.h"

/* 8.7.2: deblocking of the whole picture in place: all vertical edges (luma and chroma) first, then all horizontal
   edges, with BS from fi->bs_v / bs_h (chroma: BS 2 edges on the 8x8 chroma grid), QpY from fi->qp4, the q0 side
   slice's beta / tc offsets (fi->ctb_slice -> slices), pps cb / cr offsets for chroma (cQpPicOffset), and no change
   of samples with fi->nofilt4 set. */
void hevc_deblock(hevc_pic *pic, const hevc_filter_info *fi, const hevc_sps *sps, const hevc_pps *pps,
                  const hevc_slice_ent *slices);

/* 8.7.3: SAO from the deblocked picture src into dst (dst != src, same size; samples without SAO are copied), with
   the CTBs' parameters fi->sao, the slices' sao_luma / sao_chroma, the picture / slice boundary rules (using
   MinTbAddrZs from avail and each slice's lf_across_slices), and no change of samples with fi->nofilt4 set
   (SaoTypeIdx treated as 0 for them; pcm_loop_filter_disabled / cu_transquant_bypass). */
void hevc_sao(hevc_pic *dst, const hevc_pic *src, const hevc_filter_info *fi, const hevc_sps *sps,
              const hevc_pps *pps, const hevc_slice_ent *slices, const hevc_avail *avail);

#endif
