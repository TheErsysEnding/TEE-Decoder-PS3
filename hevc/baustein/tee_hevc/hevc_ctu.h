/* TEE HEVC building block - made by hevc/baustein/make_baustein.sh from hevc/common/hevc_ctu.h; do not edit here: change the
   project's file and run the script again. */
/* TEE HEVC - entropy side: CABAC (9.3) and the CTU syntax of one slice segment (7.3.8) -> records (hevc_rec.h).
 * Owner: leaf "parser". Calls hevc_mv.h (merge / AMVP) and hevc_bs.h (BS of each CTB). */
#ifndef HEVC_CTU_H
#define HEVC_CTU_H

#include "hevc.h"
#include "hevc_avail.h"
#include "hevc_rec.h"

typedef struct {
	/* set by the caller (PPU side) */
	const hevc_sps *sps;
	const hevc_pps *pps;                     /* the PPS of the current picture */
	const hevc_avail *avail;
	hevc_picmaps *maps;                      /* allocated by the caller for the SPS's size; hevc_ectx_new_picture
	                                            clears them */
	uint32_t *ctb_slice_addr;                /* [pic_size_ctb]; hevc_ectx_new_picture sets HEVC_NO_SLICE; the
	                                            parser stores SliceAddrRs of a CTB when it starts decoding it */
	hevc_slice_ent *slices;                  /* the picture's slice table: the caller fills entry i before parsing
	                                            slice segment i; the parser sets num_ctb */
	int cur_poc;
	const hevc_pic *col_pic;                 /* collocated picture (its col[] motion), NULL when TMVP is off */
	hevc_recw *rec;                          /* records of the picture, slice segment after slice segment */
	/* statistics of the picture (hevc_ectx_new_picture resets them) */
	uint64_t bins_ctx, bins_bypass, bins_term;
	uint32_t ctus, cus, tus, coded_sb;
	void *priv;                              /* the parser's own state (more neighbour maps, contexts, WPP storage) */
} hevc_ectx;

/* allocate the private state for the SPS's picture size (maps are the caller's) */
int hevc_ectx_init(hevc_ectx *ec, const hevc_sps *sps, hevc_err *err);
void hevc_ectx_free(hevc_ectx *ec);
/* before the first slice segment of a picture: clears maps (mvf / f4 / qp4 zero, ctb_slice -1), ctb_slice_addr
   (HEVC_NO_SLICE), the private maps and the statistics */
void hevc_ectx_new_picture(hevc_ectx *ec);

/* Decode slice_segment_data() of slice segment slice_idx. data/size: the RBSP of the NAL unit from sh->data_offset
   on (emulation prevention removed), sh->entry_point[] relative to data. Appends one CTU record per CTB to ec->rec,
   fills ec->maps, sets ec->slices[slice_idx].num_ctb, and builds nothing else. Strict: HEVC_E_BITSTREAM unless
   end_of_slice_segment_flag is 1 exactly at the slice segment's last CTB, end_of_subset_one_bit is 1 at the end of
   every substream (WPP), each substream ends exactly at its entry point (the arithmetic decoder's last bit read
   lies in the last byte before it), the data after the last substream are rbsp_slice_segment_trailing_bits (and
   cabac_zero_words) only, and every syntax element is in its range. HEVC_E_UNSUPPORTED for what version 1 refuses. */
int hevc_parse_slice_data(hevc_ectx *ec, const hevc_slice_hdr *sh, int slice_idx, const uint8_t *data, size_t size,
                          hevc_err *err);

#endif
