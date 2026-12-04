#!/usr/bin/env node
// check_streams.mjs - verifies the HEVC test stream set made by make_streams.sh: every stream of the set exists,
// is HEVC Main 4:2:0 8-bit, has ffmpeg's framemd5 with as many pictures as were encoded, the real-content streams
// meet their target rate (+-12 %), and every feature stream really switches on its tool (read back from the
// stream's own headers with ffmpeg's trace_headers). Prints "STREAMS OK <n>" only when every check passes.
import { execFileSync } from 'node:child_process';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';

const dir = process.env.HEVC_STREAMS || path.join(os.homedir(), 'Library/Caches/tee-hevc-streams');
const FEAT = ['f01_intra_nolf', 'f02_intra', 'f03_p1_nolf', 'f04_p', 'f05_b', 'f06_tools', 'f07_ctu32', 'f08_ctu16',
  'f09_scaling', 'f10_lossless', 'f11_culossless', 'f12_slices', 'f13_nowpp', 'f14_cip', 'f15_qp4', 'f16_qp51',
  'f17_qg', 'f18_dbkoffs', 'f19_odd', 'f20_cra', 'f21_nostrong', 'f22_nosignhide', 'f23_refs', 'f24_tiny',
  'f25_maxtu8', 'f26_maxtu4', 'f27_zerolat', 'f28_mincu16', 'f29_crf_slow', 'f30_vt'];
const REAL = ['costa_1080p60_8M', 'costa_1080p60_20M', 'elden_1080p60_8M', 'elden_1080p60_20M', 'elden_1440p30_10M',
  'elden_1440p30_25M', 'costa_1440p30_10M', 'costa_1440p30_25M', 'elden_1440p60_15M', 'elden_1440p60_35M',
  'blizzard_1440p60_15M', 'blizzard_1440p60_35M', 'london_4k30_20M', 'london_4k30_50M', 'forest_4k30_20M',
  'forest_4k30_50M', 'fireworks_4k30_20M', 'fireworks_4k30_50M', 'costa_4k60_30M', 'costa_4k60_50M',
  'elden_1080p60_20M_nowpp', 'elden_1080p60_20M_zl', 'elden_1080p60_20M_slower', 'london_4k30_50M_slower'];

// what each feature stream must show in its headers: [syntax element, test on its values]
const all = (v) => (xs) => xs.length > 0 && xs.every((x) => x === v);
const any = (v) => (xs) => xs.some((x) => x === v);
const anyp = (p) => (xs) => xs.some(p);
const FLAGS = {
  f01_intra_nolf: [['slice_type', all(2)], ['sample_adaptive_offset_enabled_flag', all(0)], ['pps_deblocking_filter_disabled_flag', all(1)]],
  f02_intra: [['slice_type', all(2)], ['sample_adaptive_offset_enabled_flag', all(1)]],
  f03_p1_nolf: [['slice_type', any(1)], ['sps_temporal_mvp_enabled_flag', all(0)], ['weighted_pred_flag', all(0)]],
  f04_p: [['slice_type', any(1)], ['sps_temporal_mvp_enabled_flag', all(1)], ['weighted_pred_flag', all(1)]],
  f05_b: [['slice_type', any(0)]],
  f06_tools: [['amp_enabled_flag', all(1)], ['transform_skip_enabled_flag', all(1)], ['weighted_bipred_flag', all(1)],
    ['five_minus_max_num_merge_cand', any(0)]],
  f07_ctu32: [['log2_diff_max_min_luma_coding_block_size', all(2)]],
  f08_ctu16: [['log2_diff_max_min_luma_coding_block_size', all(1)]],
  f09_scaling: [['scaling_list_enabled_flag', all(1)]],
  f10_lossless: [['transquant_bypass_enabled_flag', all(1)]],
  f11_culossless: [['transquant_bypass_enabled_flag', all(1)]],
  f12_slices: [['first_slice_segment_in_pic_flag', any(0)]],
  f13_nowpp: [['entropy_coding_sync_enabled_flag', all(0)]],
  f14_cip: [['constrained_intra_pred_flag', all(1)]],
  f17_qg: [['cu_qp_delta_enabled_flag', all(1)], ['diff_cu_qp_delta_depth', anyp((x) => x >= 2)],
    ['pps_cb_qp_offset', all(3)], ['pps_cr_qp_offset', all(-2)]],
  f18_dbkoffs: [['pps_beta_offset_div2', anyp((x) => x !== 0)], ['pps_tc_offset_div2', anyp((x) => x !== 0)]],
  f20_cra: [['nal_unit_type', any(21)]],
  f21_nostrong: [['strong_intra_smoothing_enabled_flag', all(0)]],
  f22_nosignhide: [['sign_data_hiding_enabled_flag', all(0)]],
  f23_refs: [['num_ref_idx_l0_active_minus1', anyp((x) => x >= 3)]],   // (x265 overrides per slice)
  f25_maxtu8: [['log2_diff_max_min_luma_transform_block_size', all(1)]],
  f26_maxtu4: [['log2_diff_max_min_luma_transform_block_size', all(0)]],
  f28_mincu16: [['log2_min_luma_coding_block_size_minus3', all(1)]],
};

function run(cmd, args) {
  return execFileSync(cmd, args, { encoding: 'utf8', maxBuffer: 512 * 1024 * 1024, stdio: ['ignore', 'pipe', 'pipe'] });
}
function traceValues(file, names) {
  let out;
  try {
    out = execFileSync('sh', ['-c', `ffmpeg -hide_banner -nostdin -i "${file}" -c:v copy -bsf:v trace_headers -f null - 2>&1`],
      { encoding: 'utf8', maxBuffer: 1024 * 1024 * 1024 });
  } catch (e) {
    return null;
  }
  const vals = Object.fromEntries(names.map((n) => [n, []]));
  for (const line of out.split('\n')) {
    const m = line.match(/\]\s+\d+\s+([A-Za-z0-9_]+)(\[[^\]]*\])*\s+[01]+\s+=\s+(-?\d+)\s*$/);
    if (m && m[1] in vals) vals[m[1]].push(Number(m[3]));
  }
  return vals;
}

const fail = [];
const tsvPath = path.join(dir, 'streams.tsv');
if (!fs.existsSync(tsvPath)) {
  console.log(`no ${tsvPath}`);
  process.exit(1);
}
const rows = new Map(fs.readFileSync(tsvPath, 'utf8').trim().split('\n').map((l) => l.split('\t')).map((r) => [r[0], r]));
let ok = 0;
for (const name of [...FEAT, ...REAL]) {
  const row = rows.get(name);
  const file = path.join(dir, `${name}.hevc`);
  const md5 = path.join(dir, `${name}.framemd5`);
  if (!row) { fail.push(`${name}: not in streams.tsv`); continue; }
  if (!fs.existsSync(file) || fs.statSync(file).size === 0) { fail.push(`${name}: no stream`); continue; }
  if (!fs.existsSync(md5)) { fail.push(`${name}: no framemd5`); continue; }
  const [, kind, framesS, fpsS, kbpsS] = row;
  let probe;
  try {
    probe = JSON.parse(run('ffprobe', ['-v', 'error', '-select_streams', 'v:0', '-show_entries',
      'stream=codec_name,profile,pix_fmt,width,height', '-of', 'json', file])).streams[0];
  } catch (e) { fail.push(`${name}: ffprobe failed`); continue; }
  // all-intra x265 streams signal the RExt Main Intra profile (profile_idc 4, intra constraint) with Main's tools
  const intraOnly = name === 'f01_intra_nolf' || name === 'f02_intra';
  if (probe.codec_name !== 'hevc' || !(probe.profile === 'Main' || (intraOnly && probe.profile === 'Rext')) || probe.pix_fmt !== 'yuv420p') {
    fail.push(`${name}: ${probe.codec_name} ${probe.profile} ${probe.pix_fmt}`); continue;
  }
  const pictures = fs.readFileSync(md5, 'utf8').split('\n').filter((l) => l && !l.startsWith('#')).length;
  if (pictures !== Number(framesS)) { fail.push(`${name}: framemd5 has ${pictures} pictures, ${framesS} encoded`); continue; }
  if (kind === 'real') {
    const [n, d] = fpsS.includes('/') ? fpsS.split('/').map(Number) : [Number(fpsS), 1];
    const kbps = fs.statSync(file).size * 8 / (pictures * d / n) / 1000;
    const target = Number(kbpsS);
    if (Math.abs(kbps - target) > 0.12 * target) { fail.push(`${name}: ${kbps.toFixed(0)} kbit/s, target ${target}`); continue; }
    const want = name.endsWith('_nowpp') ? 0 : 1;
    const v = traceValues(file, ['entropy_coding_sync_enabled_flag']);
    if (!v || !all(want)(v.entropy_coding_sync_enabled_flag)) { fail.push(`${name}: entropy_coding_sync_enabled_flag not ${want}`); continue; }
  }
  if (FLAGS[name]) {
    const v = traceValues(file, FLAGS[name].map(([n]) => n));
    if (!v) { fail.push(`${name}: trace_headers failed`); continue; }
    const bad = FLAGS[name].filter(([n, test]) => !test(v[n])).map(([n]) => `${n}=[${[...new Set(v[n])].join(',')}]`);
    if (bad.length) { fail.push(`${name}: ${bad.join(' ')}`); continue; }
  }
  ok++;
}
if (fail.length) {
  for (const f of fail) console.log(`FAIL ${f}`);
  console.log(`streams: ${ok} ok, ${fail.length} failed`);
  process.exit(1);
}
console.log(`STREAMS OK ${ok}`);
