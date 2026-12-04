#!/usr/bin/env node
// check_mac.mjs MODE SET - runs the Mac reference decoder over a set of test streams and compares with ffmpeg.
//   MODE parse: hevcdec -parse (entropy side only): every slice segment must parse exactly (hevcdec status OK)
//               and every picture of the stream must be decoded (count = ffmpeg's framemd5)
//   MODE full:  hevcdec-full -hash -md5: every output picture's MD5 equals ffmpeg's framemd5, in order and number,
//               and every decoded picture hash SEI matches (x265 streams carry one per picture).
//               Where ffmpeg's framemd5 and Apple's VideoToolbox decoder (<name>.vt.framemd5, made by
//               make_streams.sh) disagree, ffmpeg is out-voted: the stream passes only if every picture equals
//               VideoToolbox's AND every picture hash SEI of the encoder matches (plan revision 3; ffmpeg 9.0.2
//               deviates on f08_ctu16 and f11_culossless, where the encoder's MD5 SEI and Apple's decoder agree)
//   SET  feat | real | all | <stream name>[,<stream name>...]
// Prints "MAC PARSE EXACT n/n" or "MAC BITEXACT n/n" only when every stream of the set passes.
import { execFileSync, spawnSync } from 'node:child_process';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const here = path.dirname(fileURLToPath(import.meta.url));
const mac = path.join(here, '..', 'mac');
const dir = process.env.HEVC_STREAMS || path.join(os.homedir(), 'Library/Caches/tee-hevc-streams');
const [mode, set] = process.argv.slice(2);
if (!['parse', 'full'].includes(mode) || !set) {
  console.log('usage: check_mac.mjs parse|full feat|real|all|name[,name...]');
  process.exit(2);
}
const rows = fs.readFileSync(path.join(dir, 'streams.tsv'), 'utf8').trim().split('\n').map((l) => l.split('\t'));
let names;
if (set === 'feat') names = rows.filter((r) => r[1] === 'feat' || r[1] === 'vt').map((r) => r[0]);
else if (set === 'real') names = rows.filter((r) => r[1] === 'real').map((r) => r[0]);
else if (set === 'all') names = rows.filter((r) => ['feat', 'vt', 'real'].includes(r[1])).map((r) => r[0]);
else names = set.split(',');
if (names.length === 0) { console.log('no streams'); process.exit(1); }

const bin = path.join(mac, mode === 'full' ? 'hevcdec-full' : 'hevcdec');
try {
  execFileSync('make', ['-s', '-C', mac, path.basename(bin)], { stdio: ['ignore', 'pipe', 'pipe'] });
} catch (e) {
  console.log(`build of ${path.basename(bin)} failed:\n${(e.stderr || '').toString().slice(0, 2000)}`);
  process.exit(1);
}

const tmp = fs.mkdtempSync(path.join(os.tmpdir(), 'hevc-check-'));
const fail = [];
const outvoted = [];
let ok = 0;
for (const name of names) {
  const row = rows.find((r) => r[0] === name);
  const file = path.join(dir, `${name}.hevc`);
  const ref = fs.readFileSync(path.join(dir, `${name}.framemd5`), 'utf8').split('\n')
    .filter((l) => l && !l.startsWith('#')).map((l) => l.split(',').pop().trim());
  const vtPath = path.join(dir, `${name}.vt.framemd5`);
  const vt = fs.existsSync(vtPath) ? fs.readFileSync(vtPath, 'utf8').split('\n')
    .filter((l) => l && !l.startsWith('#')).map((l) => l.split(',').pop().trim()) : null;
  const ffmpegOut = vt && (vt.length !== ref.length || vt.some((m, i) => m !== ref[i]));
  const out = path.join(tmp, `${name}.md5`);
  const args = mode === 'full' ? ['-hash', '-md5', out, file] : ['-parse', file];
  const r = spawnSync(bin, args, { encoding: 'utf8', maxBuffer: 256 * 1024 * 1024 });
  const summary = (r.stdout + r.stderr).split('\n').reverse().find((l) => l.startsWith('HEVCDEC ')) || '';
  const field = (k) => { const m = summary.match(new RegExp(`\\b${k}=(\\S+)`)); return m ? m[1] : undefined; };
  if (r.status !== 0 || field('status') !== 'OK') {
    fail.push(`${name}: exit ${r.status} ${summary || (r.stderr || '').trim().split('\n').pop()}`);
    continue;
  }
  const decoded = Number(field('decoded'));
  if (decoded !== ref.length) { fail.push(`${name}: decoded ${decoded}, ffmpeg ${ref.length}`); continue; }
  if (mode === 'full') {
    const got = fs.readFileSync(out, 'utf8').split('\n').filter(Boolean).map((l) => l.trim());
    const checked = Number(field('hash_checked')), mism = Number(field('hash_mismatch'));
    const x265 = row && row[1] !== 'vt';
    if (mism !== 0 || (x265 && checked !== decoded)) { fail.push(`${name}: picture hash SEI ${checked} checked, ${mism} differ`); continue; }
    const want = ffmpegOut ? vt : ref;
    if (ffmpegOut && !(x265 && checked === decoded)) { fail.push(`${name}: ffmpeg and VideoToolbox disagree and no picture hash SEI decides`); continue; }
    if (got.length !== want.length) { fail.push(`${name}: ${got.length} pictures out, reference ${want.length}`); continue; }
    const first = got.findIndex((m, i) => m !== want[i]);
    if (first >= 0) { fail.push(`${name}: picture ${first} (output order) differs from ${ffmpegOut ? 'VideoToolbox' : 'ffmpeg'}`); continue; }
    if (ffmpegOut) outvoted.push(name);
  }
  ok++;
}
fs.rmSync(tmp, { recursive: true, force: true });
if (fail.length) {
  for (const f of fail.slice(0, 40)) console.log(`FAIL ${f}`);
  console.log(`${ok} ok, ${fail.length} failed of ${names.length}`);
  process.exit(1);
}
if (outvoted.length) console.log(`ffmpeg out-voted (encoder MD5 SEI + VideoToolbox agree with us): ${outvoted.join(' ')}`);
console.log(mode === 'full' ? `MAC BITEXACT ${ok}/${names.length}` : `MAC PARSE EXACT ${ok}/${names.length}`);
