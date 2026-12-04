#!/usr/bin/env python3
"""TEE VP9 SPU Test: the VP9 tables our decoder needs, copied from libvpx (Google's VP9 reference, BSD-3-Clause)
into common/vp9_tables.c, so no number is typed by hand. Only the initializers are taken; the declarations (types,
sizes, names) are ours, given below. Enum names inside the initializers (DC_PRED, PARTITION_NONE, ...) are defined
in common/vp9_tables.h with libvpx's values.

extract_tables.py <libvpx source dir> > common/vp9_tables.c        (run with python3 -I: the source is downloaded)"""
import os
import re
import sys

# (file, libvpx name, our declaration without '= ...')
TABLES = [
    ('vp9/common/vp9_entropy.c', 'vp9_cat6_prob', 'const uint8_t vp9_cat6_prob[]'),
    ('vp9/common/vp9_entropy.c', 'vp9_coefband_trans_8x8plus', 'const uint8_t vp9_coefband_trans_8x8plus[1024]'),
    ('vp9/common/vp9_entropy.c', 'vp9_coefband_trans_4x4', 'const uint8_t vp9_coefband_trans_4x4[16]'),
    ('vp9/common/vp9_entropy.c', 'vp9_pt_energy_class', 'const uint8_t vp9_pt_energy_class[ENTROPY_TOKENS]'),
    ('vp9/common/vp9_entropy.c', 'vp9_pareto8_full', 'const uint8_t vp9_pareto8_full[COEFF_PROB_MODELS][MODEL_NODES]'),
    ('vp9/common/vp9_entropy.c', 'default_coef_probs_4x4', 'const uint8_t vp9_default_coef_probs_4x4[2][2][6][6][3]'),
    ('vp9/common/vp9_entropy.c', 'default_coef_probs_8x8', 'const uint8_t vp9_default_coef_probs_8x8[2][2][6][6][3]'),
    ('vp9/common/vp9_entropy.c', 'default_coef_probs_16x16', 'const uint8_t vp9_default_coef_probs_16x16[2][2][6][6][3]'),
    ('vp9/common/vp9_entropy.c', 'default_coef_probs_32x32', 'const uint8_t vp9_default_coef_probs_32x32[2][2][6][6][3]'),
    ('vp9/common/vp9_entropy.c', 'vp9_coef_con_tree', 'const int8_t vp9_coef_con_tree[TREE_SIZE(ENTROPY_TOKENS)]'),
    ('vp9/common/vp9_entropymode.c', 'vp9_kf_y_mode_prob', 'const uint8_t vp9_kf_y_mode_prob[INTRA_MODES][INTRA_MODES][INTRA_MODES - 1]'),
    ('vp9/common/vp9_entropymode.c', 'vp9_kf_uv_mode_prob', 'const uint8_t vp9_kf_uv_mode_prob[INTRA_MODES][INTRA_MODES - 1]'),
    ('vp9/common/vp9_entropymode.c', 'default_if_y_probs', 'const uint8_t vp9_default_if_y_probs[BLOCK_SIZE_GROUPS][INTRA_MODES - 1]'),
    ('vp9/common/vp9_entropymode.c', 'default_if_uv_probs', 'const uint8_t vp9_default_if_uv_probs[INTRA_MODES][INTRA_MODES - 1]'),
    ('vp9/common/vp9_entropymode.c', 'vp9_kf_partition_probs', 'const uint8_t vp9_kf_partition_probs[PARTITION_CONTEXTS][PARTITION_TYPES - 1]'),
    ('vp9/common/vp9_entropymode.c', 'default_partition_probs', 'const uint8_t vp9_default_partition_probs[PARTITION_CONTEXTS][PARTITION_TYPES - 1]'),
    ('vp9/common/vp9_entropymode.c', 'default_inter_mode_probs', 'const uint8_t vp9_default_inter_mode_probs[INTER_MODE_CONTEXTS][INTER_MODES - 1]'),
    ('vp9/common/vp9_entropymode.c', 'vp9_intra_mode_tree', 'const int8_t vp9_intra_mode_tree[TREE_SIZE(INTRA_MODES)]'),
    ('vp9/common/vp9_entropymode.c', 'vp9_inter_mode_tree', 'const int8_t vp9_inter_mode_tree[TREE_SIZE(INTER_MODES)]'),
    ('vp9/common/vp9_entropymode.c', 'vp9_partition_tree', 'const int8_t vp9_partition_tree[TREE_SIZE(PARTITION_TYPES)]'),
    ('vp9/common/vp9_entropymode.c', 'default_intra_inter_p', 'const uint8_t vp9_default_intra_inter_p[INTRA_INTER_CONTEXTS]'),
    ('vp9/common/vp9_entropymode.c', 'default_comp_inter_p', 'const uint8_t vp9_default_comp_inter_p[COMP_INTER_CONTEXTS]'),
    ('vp9/common/vp9_entropymode.c', 'default_comp_ref_p', 'const uint8_t vp9_default_comp_ref_p[REF_CONTEXTS]'),
    ('vp9/common/vp9_entropymode.c', 'default_single_ref_p', 'const uint8_t vp9_default_single_ref_p[REF_CONTEXTS][2]'),
    ('vp9/common/vp9_entropymode.c', 'default_tx_probs', 'const vp9_tx_probs vp9_default_tx_probs'),
    ('vp9/common/vp9_entropymode.c', 'default_skip_probs', 'const uint8_t vp9_default_skip_probs[SKIP_CONTEXTS]'),
    ('vp9/common/vp9_entropymode.c', 'vp9_switchable_interp_tree', 'const int8_t vp9_switchable_interp_tree[TREE_SIZE(SWITCHABLE_FILTERS)]'),
    ('vp9/common/vp9_entropymode.c', 'default_switchable_interp_prob', 'const uint8_t vp9_default_switchable_interp_prob[SWITCHABLE_FILTER_CONTEXTS][SWITCHABLE_FILTERS - 1]'),
    ('vp9/common/vp9_entropymv.c', 'vp9_mv_joint_tree', 'const int8_t vp9_mv_joint_tree[TREE_SIZE(MV_JOINTS)]'),
    ('vp9/common/vp9_entropymv.c', 'vp9_mv_class_tree', 'const int8_t vp9_mv_class_tree[TREE_SIZE(MV_CLASSES)]'),
    ('vp9/common/vp9_entropymv.c', 'vp9_mv_class0_tree', 'const int8_t vp9_mv_class0_tree[TREE_SIZE(CLASS0_SIZE)]'),
    ('vp9/common/vp9_entropymv.c', 'vp9_mv_fp_tree', 'const int8_t vp9_mv_fp_tree[TREE_SIZE(MV_FP_SIZE)]'),
    ('vp9/common/vp9_entropymv.c', 'default_nmv_context', 'const vp9_nmv_context vp9_default_nmv_context'),
    ('vp9/common/vp9_scan.c', 'default_scan_4x4', 'const int16_t vp9_default_scan_4x4[16]'),
    ('vp9/common/vp9_scan.c', 'col_scan_4x4', 'const int16_t vp9_col_scan_4x4[16]'),
    ('vp9/common/vp9_scan.c', 'row_scan_4x4', 'const int16_t vp9_row_scan_4x4[16]'),
    ('vp9/common/vp9_scan.c', 'default_scan_8x8', 'const int16_t vp9_default_scan_8x8[64]'),
    ('vp9/common/vp9_scan.c', 'col_scan_8x8', 'const int16_t vp9_col_scan_8x8[64]'),
    ('vp9/common/vp9_scan.c', 'row_scan_8x8', 'const int16_t vp9_row_scan_8x8[64]'),
    ('vp9/common/vp9_scan.c', 'default_scan_16x16', 'const int16_t vp9_default_scan_16x16[256]'),
    ('vp9/common/vp9_scan.c', 'col_scan_16x16', 'const int16_t vp9_col_scan_16x16[256]'),
    ('vp9/common/vp9_scan.c', 'row_scan_16x16', 'const int16_t vp9_row_scan_16x16[256]'),
    ('vp9/common/vp9_scan.c', 'default_scan_32x32', 'const int16_t vp9_default_scan_32x32[1024]'),
    ('vp9/common/vp9_scan.c', 'default_scan_4x4_neighbors', 'const int16_t vp9_default_scan_4x4_neighbors[17 * MAX_NEIGHBORS]'),
    ('vp9/common/vp9_scan.c', 'col_scan_4x4_neighbors', 'const int16_t vp9_col_scan_4x4_neighbors[17 * MAX_NEIGHBORS]'),
    ('vp9/common/vp9_scan.c', 'row_scan_4x4_neighbors', 'const int16_t vp9_row_scan_4x4_neighbors[17 * MAX_NEIGHBORS]'),
    ('vp9/common/vp9_scan.c', 'col_scan_8x8_neighbors', 'const int16_t vp9_col_scan_8x8_neighbors[65 * MAX_NEIGHBORS]'),
    ('vp9/common/vp9_scan.c', 'row_scan_8x8_neighbors', 'const int16_t vp9_row_scan_8x8_neighbors[65 * MAX_NEIGHBORS]'),
    ('vp9/common/vp9_scan.c', 'default_scan_8x8_neighbors', 'const int16_t vp9_default_scan_8x8_neighbors[65 * MAX_NEIGHBORS]'),
    ('vp9/common/vp9_scan.c', 'col_scan_16x16_neighbors', 'const int16_t vp9_col_scan_16x16_neighbors[257 * MAX_NEIGHBORS]'),
    ('vp9/common/vp9_scan.c', 'row_scan_16x16_neighbors', 'const int16_t vp9_row_scan_16x16_neighbors[257 * MAX_NEIGHBORS]'),
    ('vp9/common/vp9_scan.c', 'default_scan_16x16_neighbors', 'const int16_t vp9_default_scan_16x16_neighbors[257 * MAX_NEIGHBORS]'),
    ('vp9/common/vp9_scan.c', 'default_scan_32x32_neighbors', 'const int16_t vp9_default_scan_32x32_neighbors[1025 * MAX_NEIGHBORS]'),
    ('vp9/common/vp9_filter.c', 'bilinear_filters', 'const int16_t vp9_bilinear_filters[SUBPEL_SHIFTS][SUBPEL_TAPS]'),
    ('vp9/common/vp9_filter.c', 'sub_pel_filters_8', 'const int16_t vp9_sub_pel_filters_8[SUBPEL_SHIFTS][SUBPEL_TAPS]'),
    ('vp9/common/vp9_filter.c', 'sub_pel_filters_8s', 'const int16_t vp9_sub_pel_filters_8s[SUBPEL_SHIFTS][SUBPEL_TAPS]'),
    ('vp9/common/vp9_filter.c', 'sub_pel_filters_8lp', 'const int16_t vp9_sub_pel_filters_8lp[SUBPEL_SHIFTS][SUBPEL_TAPS]'),
    ('vp9/common/vp9_quant_common.c', 'dc_qlookup', 'const int16_t vp9_dc_qlookup[QINDEX_RANGE]'),
    ('vp9/common/vp9_quant_common.c', 'ac_qlookup', 'const int16_t vp9_ac_qlookup[QINDEX_RANGE]'),
    ('vp9/decoder/vp9_dsubexp.c', 'inv_map_table', 'const uint8_t vp9_inv_map_table[MAX_PROB]'),
    ('vp9/common/vp9_mvref_common.h', 'mode_2_counter', 'const int8_t vp9_mode_2_counter[MB_MODE_COUNT]'),
    ('vp9/common/vp9_mvref_common.h', 'counter_to_context', 'const int8_t vp9_counter_to_context[19]'),
    ('vp9/common/vp9_mvref_common.h', 'mv_ref_blocks', 'const vp9_position vp9_mv_ref_blocks[BLOCK_SIZES][MVREF_NEIGHBOURS]'),
]


def initializer(text, name, path):
    """the '{ ... }' after '<name>[...] =' or '<name> =' (comments dropped)"""
    m = re.search(r'\b' + re.escape(name) + r'\s*(\[[^\]]*\]\s*)*\)?\s*=\s*\{', text)
    if not m:
        sys.exit('%s: %s not found' % (path, name))
    i = m.end() - 1
    depth = 0
    for j in range(i, len(text)):
        if text[j] == '{':
            depth += 1
        elif text[j] == '}':
            depth -= 1
            if depth == 0:
                body = text[i:j + 1]
                body = re.sub(r'//[^\n]*', '', body)
                body = re.sub(r'/\*.*?\*/', '', body, flags=re.S)
                return body
    sys.exit('%s: %s has no end' % (path, name))


def main():
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    src = sys.argv[1]
    texts = {}
    print('/* TEE VP9 SPU Test: the VP9 tables, copied from libvpx by tools/extract_tables.py - do not edit.')
    print()
    print('   libvpx: Copyright (c) 2010 The WebM project authors. All rights reserved. Use of this source code is')
    print('   governed by a BSD-style license (libvpx/LICENSE) and an additional patent grant (libvpx/PATENTS). */')
    print('#include "vp9_tables.h"')
    print()
    for path, name, decl in TABLES:
        if path not in texts:
            texts[path] = open(os.path.join(src, path), encoding='utf-8').read()
        body = initializer(texts[path], name, path)
        print('/* %s: %s */' % (path, name))
        print('%s = %s;' % (decl, body))
        print()


if __name__ == '__main__':
    main()
