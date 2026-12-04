/* TEE HEVC building block - made by hevc/baustein/make_baustein.sh from hevc/common/hevc_bs.h; do not edit here: change the
   project's file and run the script again. */
/* TEE HEVC - boundary filtering strength of the luma edges of one CTB (8.7.2.2 - 8.7.2.4), computed on the entropy
 * side and carried to the pixel side in the CTU record. Owner: leaf "filters". Called by the parser after a CTB. */
#ifndef HEVC_BS_H
#define HEVC_BS_H

#include "hevc.h"

/* BS of every 4-sample segment of the vertical and horizontal edges on the 8x8 grid whose q0 side lies in CTB
   ctb_addr_rs (its left and top CTB edges included), packed as hevc_rec.h describes (hevc_rec_bs_bytes(log2_ctb)
   bytes into bs). Reads maps->f4 (HEVC_F4_TU_* / PU_* edges, INTRA, CBF), maps->mvf (ref_slot, mv, pred) and,
   through maps->ctb_slice, the slices' deblocking_disabled and lf_across_slices. 0 for: the picture edge, an edge
   of a slice whose (q side) slice_deblocking_filter_disabled_flag is 1, the left / top slice edge of a slice with
   slice_loop_filter_across_slices_enabled_flag 0, segments outside the picture, and edges that are neither a
   transform nor a prediction / coding block edge. */
void hevc_bs_ctb(const hevc_sps *sps, const hevc_pps *pps, const hevc_picmaps *maps, int ctb_addr_rs, uint8_t *bs);

#endif
