/* TEE HEVC building block - made by hevc/baustein/make_baustein.sh from hevc/common/hevc_ps.h; do not edit here: change the
   project's file and run the script again. */
/* TEE HEVC - PPU side: sequence and picture parameter sets (7.3.2.2, 7.3.2.3, 7.4.3.2, 7.4.3.3) with
 * profile_tier_level (7.3.3), scaling_list_data (7.3.4, 7.4.5), st_ref_pic_set (7.3.7, 7.4.8), VUI and HRD parameters
 * (E.2.1, E.2.2, E.2.3; parsed so that the fields after them are read correctly). The VPS is not needed for decoding
 * the base layer and is not parsed. Every syntax element goes through the bit reader's trace (hevc_bits.h). */
#ifndef HEVC_PS_H
#define HEVC_PS_H

#include "hevc.h"
#include "hevc_bits.h"

/* SPS RBSP after the NAL unit header. Returns HEVC_OK when the syntax is valid; a valid SPS that version 1 does not
   decode (chroma format, bit depth, picture size, CTB size, profile space, range / multilayer / 3D / SCC extensions)
   is returned with HEVC_OK, sps->valid = 0 and the reason in unsup (code HEVC_E_UNSUPPORTED); it is refused when a
   picture activates it. HEVC_E_BITSTREAM for a syntax or range error. */
int hevc_sps_parse(hevc_br *b, hevc_sps *sps, hevc_err *unsup, hevc_err *err);

/* PPS RBSP after the NAL unit header, as hevc_sps_parse (unsupported: tiles, range / multilayer / 3D / SCC
   extensions). The ranges that depend on the SPS are checked by hevc_pps_check. */
int hevc_pps_parse(hevc_br *b, hevc_pps *pps, hevc_err *unsup, hevc_err *err);

/* activation of a PPS for a picture with its SPS (7.4.3.3 ranges that need the SPS; tile column widths / row heights
   in CTBs, 6.5.1). HEVC_E_BITSTREAM when a value is out of range for this SPS. */
int hevc_pps_check(hevc_pps *pps, const hevc_sps *sps, hevc_err *err);

/* st_ref_pic_set( stRpsIdx ) (7.3.7) with inter RPS prediction resolved (7.4.8); sets[0 .. idx - 1] are the
   candidate reference sets (the SPS's), num_sets = num_short_term_ref_pic_sets, max_dec_minus1 =
   sps_max_dec_pic_buffering_minus1[ sps_max_sub_layers_minus1 ]. Used for the SPS sets and the slice header set. */
int hevc_st_rps_parse(hevc_br *b, int idx, int num_sets, const hevc_st_rps *sets, int max_dec_minus1,
                      hevc_st_rps *out, hevc_err *err);

/* the default scaling factors (Tables 7-5 and 7-6) and flat 16 */
void hevc_scaling_default(hevc_scaling *sc);
void hevc_scaling_flat(hevc_scaling *sc);

#endif
