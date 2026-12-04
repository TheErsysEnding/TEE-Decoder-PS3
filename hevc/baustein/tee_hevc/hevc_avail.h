/* TEE HEVC building block - made by hevc/baustein/make_baustein.sh from hevc/common/hevc_avail.h; do not edit here: change the
   project's file and run the script again. */
/* TEE HEVC - scan orders and neighbour availability (6.4.1, 6.4.2, 6.5.1, 6.5.2), shared by the entropy side
 * (contexts, MPM, merge / AMVP) and the pixel side (intra reference samples). Version 1 has no tiles, so the CTB
 * tile scan equals the raster scan and every CTB is in tile 0. */
#ifndef HEVC_AVAIL_H
#define HEVC_AVAIL_H

#include "hevc.h"

typedef struct {
	int pic_w, pic_h;                        /* luma samples */
	int log2_ctb, log2_min_tb;
	int pic_w_ctb, pic_h_ctb;
	int min_tb_w, min_tb_h;                  /* picture size in minimum transform blocks */
	uint32_t *min_tb_addr_zs;                /* [min_tb_h * min_tb_w] MinTbAddrZs (6.5.2), row-major (y * w + x) */
} hevc_avail;

/* CTB slice map value of a CTB that has not been decoded yet */
#define HEVC_NO_SLICE 0xFFFFFFFFu

int hevc_avail_init(hevc_avail *a, const hevc_sps *sps, hevc_err *err);
void hevc_avail_free(hevc_avail *a);

/* 6.4.1: is the block at (x_nb, y_nb) available for the block at (x_cur, y_cur)? ctb_slice_addr[ctbAddrRs] holds
   SliceAddrRs of the slice that contains each decoded CTB (HEVC_NO_SLICE for CTBs not decoded yet). Returns 0/1. */
int hevc_avail_zs(const hevc_avail *a, const uint32_t *ctb_slice_addr, int x_cur, int y_cur, int x_nb, int y_nb);

/* 6.4.2: availability of a neighbouring prediction block, without the MODE_INTRA test (the caller checks
   CuPredMode of the neighbour, e.g. with HEVC_F4_INTRA). Returns 0/1. */
int hevc_avail_pb(const hevc_avail *a, const uint32_t *ctb_slice_addr, int x_cb, int y_cb, int n_cb_s, int x_pb,
                  int y_pb, int n_pb_w, int n_pb_h, int part_idx, int x_nb, int y_nb);

#endif
