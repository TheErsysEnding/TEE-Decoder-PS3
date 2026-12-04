/* TEE VP9 SPU Test: libvpx's reference pixel functions (vp9_refdsp.c, copied by tools/extract_dsp.py) - the Mac
   reference decoder's pixel side. The structures carry libvpx's field names, so its code runs on them unchanged. */
#ifndef VP9_REFDSP_H
#define VP9_REFDSP_H

#include <stdint.h>

#include "vp9_dec.h"

typedef int32_t tran_low_t;
typedef int16_t InterpKernel[SUBPEL_TAPS];

typedef struct {
	uint8_t mblim[16] __attribute__((aligned(16)));
	uint8_t lim[16] __attribute__((aligned(16)));
	uint8_t hev_thr[16] __attribute__((aligned(16)));
} loop_filter_thresh;

typedef struct {
	loop_filter_thresh lfthr[MAX_LOOP_FILTER + 1];
	uint8_t lvl[MAX_SEGMENTS][MAX_REF_FRAMES][2];
} vp9_lf_info;

typedef struct {
	uint64_t left_y[TX_SIZES], above_y[TX_SIZES], int_4x4_y;
	uint16_t left_uv[TX_SIZES], above_uv[TX_SIZES], int_4x4_uv;
	uint8_t lfl_y[64];
} vp9_lf_mask;

struct loopfilter {
	int filter_level, last_filt_level, sharpness_level, last_sharpness_level;
	uint8_t mode_ref_delta_enabled, mode_ref_delta_update;
	signed char ref_deltas[4], last_ref_deltas[4], mode_deltas[2], last_mode_deltas[2];
	vp9_lf_mask *lfm;
	int lfm_stride;
};

struct segmentation {
	uint8_t enabled, update_map, update_data, abs_delta, temporal_update;
	uint8_t tree_probs[SEG_TREE_PROBS], pred_probs[PREDICTION_PROBS];
	int16_t feature_data[MAX_SEGMENTS][SEG_LVL_MAX];
	uint32_t feature_mask[MAX_SEGMENTS];
	int aq_av_offset;
};
typedef struct segmentation vp9_lf_seg;

typedef struct {
	int mi_rows, mi_cols, mi_stride;
	vp9_lf_info lf_info;
	struct loopfilter lf;
	struct segmentation seg;
} vp9_lf_common;

/* coef: the transform block's dequantized coefficients (raster, all of them), added to dst */
void vp9_ref_inverse_transform(int tx_size, int tx_type, int lossless, const tran_low_t *coef, uint8_t *dst, int stride);
/* above: above[-1 .. 2 * size - 1] valid; left[0 .. size - 1] */
void vp9_ref_intra_predict(int mode, int tx_size, int have_left, int have_above, uint8_t *dst, int stride, const uint8_t *above,
                           const uint8_t *left);
/* 8-tap: src is the block's top-left full-pel position; avg: average into dst (the second reference) */
void vp9_ref_convolve(const uint8_t *src, int src_stride, uint8_t *dst, int dst_stride, const InterpKernel *kernel, int subpel_x,
                      int subpel_y, int w, int h, int avg);
void vp9_ref_lf_init(vp9_lf_common *cm);
void vp9_ref_lf_frame_init(vp9_lf_common *cm, int level);
/* the loop filter of one 64x64 superblock (all planes), in libvpx's order */
void vp9_ref_lf_superblock(vp9_lf_common *cm, vp9_mi **grid, int mi_row, int mi_col, uint8_t *y, int y_stride, uint8_t *u,
                           uint8_t *v, int uv_stride);

#endif
