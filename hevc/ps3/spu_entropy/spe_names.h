/* TEE HEVC SPU Test - spu_entropy: the external names of the shared hevc/common sources inside the SPU program. The
   Mac simulation (hevc/mac/spu_entropy_sim.c) links this program next to the Mac model, whose functions of the same
   names run the picture-maps build: here they are spe_*. (Everything else of the program is static.) Included before
   any other header. */
#ifndef SPE_NAMES_H
#define SPE_NAMES_H

#define hevc_fail                 spe_fail
#define hevc_cabac_tables         spe_cabac_tables
#define hevc_cabac_lpsq           spe_cabac_lpsq
#define hevc_cabac_nextq          spe_cabac_nextq
#define hevc_cabac_rcp            spe_cabac_rcp
#define hevc_cabac_range_tab_lps  spe_cabac_range_tab_lps
#define hevc_cabac_trans_idx_lps  spe_cabac_trans_idx_lps
#define hevc_cabac_trans_idx_mps  spe_cabac_trans_idx_mps
#define hevc_cabac_init_type      spe_cabac_init_type
#define hevc_cabac_init_contexts  spe_cabac_init_contexts
#define hevc_cabac_init_value     spe_cabac_init_value
#define hevc_cabac_start_at       spe_cabac_start_at
#define hevc_mv_merge             spe_mv_merge
#define hevc_mv_amvp              spe_mv_amvp
#define hevc_bs_ctb               spe_bs_ctb

#endif
