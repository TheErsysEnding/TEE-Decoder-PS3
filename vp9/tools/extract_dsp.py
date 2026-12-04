#!/usr/bin/env python3
"""TEE VP9 SPU Test: libvpx's reference pixel functions (inverse transforms, intra predictors, the 8-tap convolution,
the loop filter with its edge masks) copied into common/vp9_refdsp.c, made static, after a small prelude that gives
them the types and fields they expect. This is the Mac reference decoder's pixel side: every rounding exactly as
libvpx does it. The SPE versions are the project's own and are checked against this.

extract_dsp.py <libvpx source dir> > common/vp9_refdsp.c        (python3 -I: the source is downloaded)"""
import os
import re
import sys

ITEMS = [
    ('vpx_dsp/inv_txfm.c', ['iadst4_c', 'idct4_c', 'iadst8_c', 'idct8_c', 'iadst16_c', 'idct16_c', 'idct32_c',
                            'vpx_iwht4x4_16_add_c', 'vpx_idct32x32_1024_add_c']),
    ('vp9/common/vp9_idct.c', ['IHT_8', 'IHT_16', 'vp9_iht4x4_16_add_c', 'vp9_iht8x8_64_add_c', 'vp9_iht16x16_256_add_c']),
    ('vpx_dsp/intrapred.c', ['d207_predictor', 'd63_predictor', 'd45_predictor', 'd117_predictor', 'd135_predictor',
                             'd153_predictor', 'v_predictor', 'h_predictor', 'tm_predictor', 'dc_128_predictor',
                             'dc_left_predictor', 'dc_top_predictor', 'dc_predictor', 'vpx_d207_predictor_4x4_c',
                             'vpx_d63_predictor_4x4_c', 'vpx_d45_predictor_4x4_c', 'vpx_d117_predictor_4x4_c',
                             'vpx_d135_predictor_4x4_c', 'vpx_d153_predictor_4x4_c']),
    ('vpx_dsp/vpx_convolve.c', ['convolve_horiz', 'convolve_vert', 'vpx_convolve8_c', 'vpx_convolve_avg_c',
                                'vpx_convolve8_avg_c']),
    ('vpx_dsp/loopfilter.c', ['signed_char_clamp', 'filter_mask', 'flat_mask4', 'flat_mask5', 'hev_mask', 'filter4',
                              'vpx_lpf_horizontal_4_c', 'vpx_lpf_horizontal_4_dual_c', 'vpx_lpf_vertical_4_c',
                              'vpx_lpf_vertical_4_dual_c', 'filter8', 'vpx_lpf_horizontal_8_c',
                              'vpx_lpf_horizontal_8_dual_c', 'vpx_lpf_vertical_8_c', 'vpx_lpf_vertical_8_dual_c',
                              'filter16', 'mb_lpf_horizontal_edge_w', 'vpx_lpf_horizontal_16_c',
                              'vpx_lpf_horizontal_16_dual_c', 'mb_lpf_vertical_edge_w', 'vpx_lpf_vertical_16_c',
                              'vpx_lpf_vertical_16_dual_c']),
    ('vp9/common/vp9_common_data.c', ['num_8x8_blocks_wide_lookup',
                                      'num_8x8_blocks_high_lookup', 'uv_txsize_lookup']),
    ('vp9/common/vp9_loopfilter.c', ['left_64x64_txform_mask', 'above_64x64_txform_mask', 'left_prediction_mask',
                                     'above_prediction_mask', 'size_mask', 'left_border', 'above_border',
                                     'left_64x64_txform_mask_uv', 'above_64x64_txform_mask_uv',
                                     'left_prediction_mask_uv', 'above_prediction_mask_uv', 'size_mask_uv',
                                     'left_border_uv', 'above_border_uv', 'mode_lf_lut', 'update_sharpness',
                                     'get_filter_level', 'vp9_loop_filter_init', 'vp9_loop_filter_frame_init',
                                     'filter_selectively_vert_row2', 'filter_selectively_horiz', 'build_masks',
                                     'build_y_mask', 'vp9_adjust_mask', 'vp9_setup_mask', 'vp9_filter_block_plane_ss00',
                                     'vp9_filter_block_plane_ss11']),
]

PRELUDE = r'''/* TEE VP9 SPU Test: libvpx's reference pixel functions, copied by tools/extract_dsp.py - do not edit.
   libvpx: Copyright (c) 2010 The WebM project authors. All rights reserved. BSD-style license (libvpx/LICENSE) and
   an additional patent grant (libvpx/PATENTS). Only the prelude (types, fields, small helpers) is ours. */
#include "vp9_refdsp.h"

#include <assert.h>
#include <stdlib.h>
#include <string.h>

#define INLINE inline
#define DECLARE_ALIGNED(n, typ, val) typ val __attribute__((aligned(n)))
#define ROUND_POWER_OF_TWO(value, n) (((value) + (1 << ((n)-1))) >> (n))
#define VPXMIN(x, y) (((x) < (y)) ? (x) : (y))
#define VPXMAX(x, y) (((x) > (y)) ? (x) : (y))
#define FILTER_BITS 7
#define SUBPEL_MASK (SUBPEL_SHIFTS - 1)
#define DCT_CONST_BITS 14
#define UNIT_QUANT_SHIFT 2
#define WRAPLOW(x) ((int32_t)(x))
#define MI_BLOCK_SIZE 8
#define MI_BLOCK_SIZE_LOG2 3
#define MI_MASK (MI_BLOCK_SIZE - 1)
#define MAX_SHARPNESS 7
#define SIMD_WIDTH 16
#define SEGMENT_ABSDATA 1
#define MAX_MB_PLANE 3

#ifdef VP9_TRAN_HIGH_32
typedef int32_t tran_high_t;           /* libvpx's 8-bit build (the SPU has no 64-bit multiply) */
#else
typedef int64_t tran_high_t;
#endif
typedef int32_t tran_coef_t;
typedef uint8_t BLOCK_SIZE;
typedef uint8_t TX_SIZE;
typedef uint8_t PREDICTION_MODE;
typedef void (*transform_1d)(const tran_low_t *, tran_low_t *);
typedef struct {
	transform_1d cols, rows;
} transform_2d;
typedef vp9_mi MODE_INFO;
typedef vp9_lf_info loop_filter_info_n;
typedef vp9_lf_mask LOOP_FILTER_MASK;
typedef vp9_lf_common VP9_COMMON;
struct buf_2d {
	uint8_t *buf;
	int stride;
};
struct macroblockd_plane {
	struct buf_2d dst;
	int subsampling_x, subsampling_y;
};
enum { SEG_LVL_ALT_LF_ = SEG_LVL_ALT_LF };

static const tran_coef_t cospi_1_64 = 16364, cospi_2_64 = 16305, cospi_3_64 = 16207, cospi_4_64 = 16069,
	cospi_5_64 = 15893, cospi_6_64 = 15679, cospi_7_64 = 15426, cospi_8_64 = 15137, cospi_9_64 = 14811,
	cospi_10_64 = 14449, cospi_11_64 = 14053, cospi_12_64 = 13623, cospi_13_64 = 13160, cospi_14_64 = 12665,
	cospi_15_64 = 12140, cospi_16_64 = 11585, cospi_17_64 = 11003, cospi_18_64 = 10394, cospi_19_64 = 9760,
	cospi_20_64 = 9102, cospi_21_64 = 8423, cospi_22_64 = 7723, cospi_23_64 = 7005, cospi_24_64 = 6270,
	cospi_25_64 = 5520, cospi_26_64 = 4756, cospi_27_64 = 3981, cospi_28_64 = 3196, cospi_29_64 = 2404,
	cospi_30_64 = 1606, cospi_31_64 = 804;
static const tran_coef_t sinpi_1_9 = 5283, sinpi_2_9 = 9929, sinpi_3_9 = 13377, sinpi_4_9 = 15212;

static INLINE uint8_t clip_pixel(int val)
{
	return (val > 255) ? 255 : (val < 0) ? 0 : val;
}

static INLINE tran_high_t dct_const_round_shift(tran_high_t input)
{
	return ROUND_POWER_OF_TWO(input, DCT_CONST_BITS);
}

static INLINE uint8_t clip_pixel_add(uint8_t dest, tran_high_t trans)
{
	trans = WRAPLOW(trans);
	return clip_pixel(dest + (int)trans);
}

static INLINE int clamp(int value, int low, int high)
{
	return value < low ? low : (value > high ? high : value);
}

static INLINE int is_inter_block(const MODE_INFO *mi)
{
	return mi->ref_frame[0] > INTRA_FRAME;
}

static INLINE int segfeature_active(const vp9_lf_seg *seg, int segment_id, int feature_id)
{
	return seg->enabled && (seg->feature_mask[segment_id] & (1 << feature_id));
}

static INLINE int get_segdata(const vp9_lf_seg *seg, int segment_id, int feature_id)
{
	return seg->feature_data[segment_id][feature_id];
}

#define MAX_MODE_LF_DELTAS 2
#define MAX_REF_LF_DELTAS 4
#ifndef VP9_LPF_OWN                   /* the includer may bring its own edge filters (the SPU: SIMD) */
#define vpx_lpf_horizontal_4 vpx_lpf_horizontal_4_c
#define vpx_lpf_horizontal_4_dual vpx_lpf_horizontal_4_dual_c
#define vpx_lpf_vertical_4 vpx_lpf_vertical_4_c
#define vpx_lpf_vertical_4_dual vpx_lpf_vertical_4_dual_c
#define vpx_lpf_horizontal_8 vpx_lpf_horizontal_8_c
#define vpx_lpf_horizontal_8_dual vpx_lpf_horizontal_8_dual_c
#define vpx_lpf_vertical_8 vpx_lpf_vertical_8_c
#define vpx_lpf_vertical_8_dual vpx_lpf_vertical_8_dual_c
#define vpx_lpf_horizontal_16 vpx_lpf_horizontal_16_c
#define vpx_lpf_horizontal_16_dual vpx_lpf_horizontal_16_dual_c
#define vpx_lpf_vertical_16 vpx_lpf_vertical_16_c
#define vpx_lpf_vertical_16_dual vpx_lpf_vertical_16_dual_c
#endif
#define DST(x, y) dst[(x) + (y)*stride]
#define AVG3(a, b, c) (((a) + 2 * (b) + (c) + 2) >> 2)
#define AVG2(a, b) (((a) + (b) + 1) >> 1)
#define vp9_zero(dest) memset(&(dest), 0, sizeof(dest))
#define memset_lfm(p) memset(p, 0, sizeof(*p))

'''


def extract(text, name, path):
    # a scalar: '<...> name = value;', a table: '<...> name[...] = {' .. '};', or a function: '<type> name(' .. '}'
    m = re.search(r'^[^\n;{}(]*\b' + re.escape(name) + r'\s*=\s*[^{;\n]+;', text, re.M)
    if m:
        return m.group(0)
    m = re.search(r'^[^\n;{}]*\b' + re.escape(name) + r'\s*(\[[^\]]*\]\s*)*=\s*\{', text, re.M)
    if m and '(' not in text[m.start():m.end()].split(name)[0][-1:]:
        start = m.start()
        i = text.index('{', m.end() - 1)
        depth = 0
        for j in range(i, len(text)):
            if text[j] == '{':
                depth += 1
            elif text[j] == '}':
                depth -= 1
                if depth == 0:
                    k = text.index(';', j)
                    return text[start:k + 1]
    m = re.search(r'^(static\s+)?(INLINE\s+)?[A-Za-z_][\w \*]*?\b' + re.escape(name) + r'\s*\(', text, re.M)
    if not m:
        sys.exit('%s: %s not found' % (path, name))
    start = m.start()
    i = text.index('{', m.end())
    depth = 0
    for j in range(i, len(text)):
        if text[j] == '{':
            depth += 1
        elif text[j] == '}':
            depth -= 1
            if depth == 0:
                return text[start:j + 1]
    sys.exit('%s: %s has no end' % (path, name))


POSTLUDE = r'''
/* ---- ours: the entry points the decoder calls ---- */

void vp9_ref_inverse_transform(int tx_size, int tx_type, int lossless, const tran_low_t *coef, uint8_t *dst, int stride)
{
	if (lossless) {
		vpx_iwht4x4_16_add_c(coef, dst, stride);
		return;
	}
	switch (tx_size) {
	case TX_4X4:
		vp9_iht4x4_16_add_c(coef, dst, stride, tx_type);
		break;
	case TX_8X8:
		vp9_iht8x8_64_add_c(coef, dst, stride, tx_type);
		break;
	case TX_16X16:
		vp9_iht16x16_256_add_c(coef, dst, stride, tx_type);
		break;
	default:
		vpx_idct32x32_1024_add_c(coef, dst, stride);
		break;
	}
}

void vp9_ref_intra_predict(int mode, int tx_size, int have_left, int have_above, uint8_t *dst, int stride, const uint8_t *above,
                           const uint8_t *left)
{
	const int bs = 4 << tx_size;

	if (mode == DC_PRED) {
		if (have_left && have_above)
			dc_predictor(dst, stride, bs, above, left);
		else if (have_left)
			dc_left_predictor(dst, stride, bs, above, left);
		else if (have_above)
			dc_top_predictor(dst, stride, bs, above, left);
		else
			dc_128_predictor(dst, stride, bs, above, left);
		return;
	}
	switch (mode) {
	case V_PRED:
		v_predictor(dst, stride, bs, above, left);
		break;
	case H_PRED:
		h_predictor(dst, stride, bs, above, left);
		break;
	case TM_PRED:
		tm_predictor(dst, stride, bs, above, left);
		break;
	case D45_PRED:
		if (bs == 4)
			vpx_d45_predictor_4x4_c(dst, stride, above, left);
		else
			d45_predictor(dst, stride, bs, above, left);
		break;
	case D63_PRED:
		if (bs == 4)
			vpx_d63_predictor_4x4_c(dst, stride, above, left);
		else
			d63_predictor(dst, stride, bs, above, left);
		break;
	case D117_PRED:
		if (bs == 4)
			vpx_d117_predictor_4x4_c(dst, stride, above, left);
		else
			d117_predictor(dst, stride, bs, above, left);
		break;
	case D135_PRED:
		if (bs == 4)
			vpx_d135_predictor_4x4_c(dst, stride, above, left);
		else
			d135_predictor(dst, stride, bs, above, left);
		break;
	case D153_PRED:
		if (bs == 4)
			vpx_d153_predictor_4x4_c(dst, stride, above, left);
		else
			d153_predictor(dst, stride, bs, above, left);
		break;
	default:
		if (bs == 4)
			vpx_d207_predictor_4x4_c(dst, stride, above, left);
		else
			d207_predictor(dst, stride, bs, above, left);
		break;
	}
}

void vp9_ref_convolve(const uint8_t *src, int src_stride, uint8_t *dst, int dst_stride, const InterpKernel *kernel, int subpel_x,
                      int subpel_y, int w, int h, int avg)
{
	if (avg)
		vpx_convolve8_avg_c(src, src_stride, dst, dst_stride, kernel, subpel_x, 16, subpel_y, 16, w, h);
	else
		vpx_convolve8_c(src, src_stride, dst, dst_stride, kernel, subpel_x, 16, subpel_y, 16, w, h);
}

void vp9_ref_lf_init(vp9_lf_common *cm)
{
	vp9_loop_filter_init(cm);
}

void vp9_ref_lf_frame_init(vp9_lf_common *cm, int level)
{
	vp9_loop_filter_frame_init(cm, level);
}

void vp9_ref_lf_superblock(vp9_lf_common *cm, vp9_mi **grid, int mi_row, int mi_col, uint8_t *y, int y_stride, uint8_t *u,
                           uint8_t *v, int uv_stride)
{
	LOOP_FILTER_MASK lfm;
	struct macroblockd_plane planes[3];

	vp9_setup_mask(cm, mi_row, mi_col, grid + mi_row * cm->mi_stride + mi_col, cm->mi_stride, &lfm);
	vp9_adjust_mask(cm, mi_row, mi_col, &lfm);
	planes[0].dst.buf = y + (size_t)(mi_row * 8) * (size_t)y_stride + (size_t)(mi_col * 8);
	planes[0].dst.stride = y_stride;
	planes[0].subsampling_x = planes[0].subsampling_y = 0;
	planes[1].dst.buf = u + (size_t)(mi_row * 4) * (size_t)uv_stride + (size_t)(mi_col * 4);
	planes[2].dst.buf = v + (size_t)(mi_row * 4) * (size_t)uv_stride + (size_t)(mi_col * 4);
	planes[1].dst.stride = planes[2].dst.stride = uv_stride;
	planes[1].subsampling_x = planes[1].subsampling_y = planes[2].subsampling_x = planes[2].subsampling_y = 1;
	vp9_filter_block_plane_ss00(cm, &planes[0], mi_row, &lfm);
	vp9_filter_block_plane_ss11(cm, &planes[1], mi_row, &lfm);
	vp9_filter_block_plane_ss11(cm, &planes[2], mi_row, &lfm);
}
'''


def unconfig(text):
    """drops the CONFIG_* branches that are off (all CONFIG_* are 0 here); other #if blocks stay as they are"""
    out, stack = [], []          # stack entries: None (an #if we keep), or [keep_now, decided]
    for line in text.split('\n'):
        s = line.strip()
        m = re.match(r'#\s*(if|ifdef|ifndef)\b(.*)', s)
        if m:
            cond = m.group(2).strip()
            if m.group(1) == 'if' and re.fullmatch(r'!?\s*(defined\s*\(?\s*)?CONFIG_\w+\s*\)?', cond):
                neg = cond.startswith('!')
                stack.append([neg, True])
                continue
            if m.group(1) in ('ifdef', 'ifndef') and cond.startswith('CONFIG_'):
                stack.append([m.group(1) == 'ifndef', True])
                continue
            stack.append(None)
        elif re.match(r'#\s*else\b', s) and stack and stack[-1] is not None:
            stack[-1][0] = not stack[-1][0]
            continue
        elif re.match(r'#\s*endif\b', s) and stack:
            if stack.pop() is not None:
                continue
        if all(e is None or e[0] for e in stack):
            out.append(line)
    return '\n'.join(out)


def main():
    src = sys.argv[1]
    out = [PRELUDE]
    for path, names in ITEMS:
        text = open(os.path.join(src, path), encoding='utf-8').read()
        text = unconfig(text)
        for name in names:
            body = extract(text, name, path)
            body = re.sub(r'^(static\s+)?(INLINE\s+)?', lambda mm: 'static ' + (mm.group(2) or ''), body, count=1)
            out.append('/* %s: %s */\n%s\n' % (path, name, body))
    out.append(POSTLUDE)
    sys.stdout.write('\n'.join(out))


if __name__ == '__main__':
    main()
