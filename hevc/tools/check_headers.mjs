#!/usr/bin/env node
// check_headers.mjs [--selftest] [--jobs N] [name|file.hevc ...]
//   For every stream of streams.tsv (or the names / .hevc paths given), compares every syntax element of every SPS,
//   PPS and slice segment header that the Mac decoder reads (hevcdec -headers -v: "@ <structure>" and
//   "<bit> <name> = <value>" lines on stdout) with ffmpeg's trace_headers of the same stream (the cbs_h265 trace,
//   after the extradata copy): same structures in the same order, and in each the same syntax elements in the same
//   order with the same names (spec names; subscripts as ffmpeg writes them), bit positions and values. The NAL unit
//   header fields and the trailing / alignment bits are part of the comparison. Prints "HEADERS MATCH <n> ..." only
//   when every stream matches; else the first differences of each failing stream, exit 1.
//   --selftest: on one stream, shows that the comparison passes unchanged and fails for each deliberately changed
//   dump (changed value, bit position or name, dropped, added or swapped element, dropped structure).
import { execFileSync, spawn } from 'node:child_process';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import readline from 'node:readline';
import { fileURLToPath } from 'node:url';

const here = path.dirname(fileURLToPath(import.meta.url));
const mac = path.join(here, '..', 'mac');
const dir = process.env.HEVC_STREAMS || path.join(os.homedir(), 'Library/Caches/tee-hevc-streams');
const TITLES = new Set(['Sequence Parameter Set', 'Picture Parameter Set', 'Slice Segment Header']);

let args = process.argv.slice(2);
const selftest = args.includes('--selftest');
let jobs = Math.max(1, Math.min(6, os.cpus().length - 2));
{
  const j = args.indexOf('--jobs');
  if (j >= 0) { jobs = Math.max(1, Number(args[j + 1]) || 1); args.splice(j, 2); }
}
args = args.filter((a) => a !== '--selftest');

// ffmpeg's cbs names that differ from the spec's syntax element names (H.265 7.3, E.2), normalised on both sides
function norm(name, title) {
  let n = name;
  n = n.replace(/^scaling_list_delta_coeff(?=\[|$)/, 'scaling_list_delta_coef');   // cbs: ..._coeff[sizeId][matrixId][i]
  n = n.replace(/^chroma_offset_l([01])(?=\[)/, 'delta_chroma_offset_l$1');          // cbs: chroma_offset_lX[i][j]
  if (n === 'matrix_coefficients') n = 'matrix_coeffs';                               // E.2.1 matrix_coeffs
  if (n === 'extension_data') n = title === 'Picture Parameter Set' ? 'pps_extension_data_flag' : 'sps_extension_data_flag';
  // reserved bits of profile_tier_level: cbs writes them without the sub-layer subscript (and names the 35 reserved
  // bits of a Main 10 sub-layer "43bits"); compared by position and value
  if (/^reserved_zero_2bits(\[\d+\])?$/.test(n)) n = 'reserved_zero_2bits';
  if (/^sub_layer_reserved_zero_(\d+bits|bit)(\[\d+\])?$/.test(n)) n = n.replace(/(\[\d+\])$/, '').replace(/_\d+bits$/, '_Nbits');
  return n;
}

// the structures of interest, each a list of [bit, name, value]; reads lines from a stream
async function collect(stream, kind) {
  const blocks = [];
  let cur = null, started = kind === 'mine', summary = '';
  const rl = readline.createInterface({ input: stream, crlfDelay: Infinity });
  for await (let line of rl) {
    if (kind === 'ffmpeg') {
      const m = line.match(/^\[trace_headers @ 0x[0-9a-f]+\] (.*)$/);
      if (!m) continue;
      line = m[1];
      if (line.startsWith('Packet:')) { started = true; cur = null; continue; }   // the extradata copy is skipped
      if (!started) continue;
      const e = line.match(/^(\d+)\s+(\S+)\s+[01]+\s+=\s+(-?\d+)\s*$/);
      if (e) { if (cur) cur.el.push([Number(e[1]), norm(e[2], cur.title), e[3]]); continue; }
      const t = line.trim();
      cur = TITLES.has(t) ? { title: t, el: [] } : null;     // any other structure ends the one before
      if (cur) blocks.push(cur);
    } else {
      if (line.startsWith('HEVCDEC ')) { summary = line; cur = null; continue; }
      if (line.startsWith('@ ')) {
        const t = line.slice(2);
        cur = TITLES.has(t) ? { title: t, el: [] } : null;
        if (cur) blocks.push(cur);
        continue;
      }
      const e = line.match(/^(\d+) (\S+) = (-?\d+)$/);
      if (e && cur) cur.el.push([Number(e[1]), norm(e[2], cur.title), e[3]]);
    }
  }
  return { blocks, summary };
}

function run(cmd, argv, kind) {
  return new Promise((resolve) => {
    const p = spawn(cmd, argv, { stdio: ['ignore', 'pipe', 'pipe'] });
    const src = kind === 'ffmpeg' ? p.stderr : p.stdout;
    const other = kind === 'ffmpeg' ? p.stdout : p.stderr;
    let tail = '';
    other.on('data', (d) => { tail = (tail + d.toString()).slice(-4000); });
    const res = collect(src, kind);
    p.on('close', async (code) => resolve({ ...(await res), code, tail }));
  });
}

const hevcdec = path.join(mac, 'hevcdec');
function mine(file) { return run(hevcdec, ['-headers', '-v', file], 'mine'); }
function ffmpeg(file) {
  return run('ffmpeg', ['-hide_banner', '-nostdin', '-i', file, '-c:v', 'copy', '-bsf:v', 'trace_headers', '-f', 'null', '-'], 'ffmpeg');
}

// first differences between two lists of structures (null when equal)
function compare(ref, got, max = 3) {
  const diffs = [];
  const n = Math.max(ref.length, got.length);
  for (let b = 0; b < n && diffs.length < max; b++) {
    const r = ref[b], g = got[b];
    if (!r || !g) { diffs.push(`structure ${b}: ffmpeg ${r ? r.title : 'none'}, hevcdec ${g ? g.title : 'none'} (ffmpeg ${ref.length}, hevcdec ${got.length} structures)`); break; }
    if (r.title !== g.title) { diffs.push(`structure ${b}: ffmpeg ${r.title}, hevcdec ${g.title}`); break; }
    const m = Math.max(r.el.length, g.el.length);
    for (let i = 0; i < m; i++) {
      const x = r.el[i], y = g.el[i];
      if (!x || !y || x[0] !== y[0] || x[1] !== y[1] || x[2] !== y[2]) {
        const f = (e) => (e ? `${e[1]} = ${e[2]} at bit ${e[0]}` : 'nothing');
        diffs.push(`structure ${b} (${r.title}), element ${i}: ffmpeg ${f(x)}, hevcdec ${f(y)}`);
        break;
      }
    }
  }
  return diffs.length ? diffs : null;
}

function streamFile(name) {
  if (name.endsWith('.hevc') || name.includes('/')) return path.resolve(name);
  return path.join(dir, `${name}.hevc`);
}

async function checkOne(name) {
  const file = streamFile(name);
  if (!fs.existsSync(file)) return { name, err: [`missing ${file}`] };
  const [a, b] = await Promise.all([ffmpeg(file), mine(file)]);
  if (!/status=OK/.test(b.summary)) return { name, err: [`hevcdec: exit ${b.code} ${b.summary || b.tail.trim().split('\n').pop()}`] };
  if (a.blocks.length === 0) return { name, err: [`ffmpeg trace_headers printed no headers (exit ${a.code}): ${a.tail.trim().split('\n').pop()}`] };
  const d = compare(a.blocks, b.blocks);
  const count = (t) => a.blocks.filter((x) => x.title === t).length;
  return { name, err: d, ref: a.blocks, got: b.blocks, sps: count('Sequence Parameter Set'), pps: count('Picture Parameter Set'),
    sh: count('Slice Segment Header'), el: a.blocks.reduce((s, x) => s + x.el.length, 0) };
}

try {
  execFileSync('make', ['-s', '-C', mac, 'hevcdec'], { stdio: ['ignore', 'pipe', 'pipe'] });
} catch (e) {
  console.log(`build of hevcdec failed:\n${(e.stderr || '').toString().slice(0, 2000)}`);
  process.exit(1);
}

if (selftest) {
  const name = args[0] || 'f06_tools';
  const r = await checkOne(name);
  if (r.err) { console.log(`SELFTEST: the unchanged dump of ${name} does not match: ${r.err.join('; ')}`); process.exit(1); }
  const clone = () => r.got.map((x) => ({ title: x.title, el: x.el.map((e) => [...e]) }));
  const sl = r.got.map((x, i) => [x, i]).filter(([x]) => x.title === 'Slice Segment Header');
  const mid = sl[Math.floor(sl.length / 2)][1], sps = r.got.findIndex((x) => x.title === 'Sequence Parameter Set');
  const pps = r.got.findIndex((x) => x.title === 'Picture Parameter Set');
  const muts = [
    ['value of a slice header element + 1', (g) => { g[mid].el[9][2] = String(Number(g[mid].el[9][2]) + 1); }],
    ['value of the last SPS element (VUI / trailing bits) changed', (g) => { const e = g[sps].el.at(-8); e[2] = e[2] === '0' ? '1' : '0'; }],
    ['value of a PPS element - 1', (g) => { g[pps].el[12][2] = String(Number(g[pps].el[12][2]) - 1); }],
    ['bit position of an element + 1', (g) => { g[mid].el[6][0] += 1; }],
    ['name of an element changed', (g) => { g[mid].el[5][1] += '_x'; }],
    ['element dropped', (g) => { g[mid].el.splice(7, 1); }],
    ['element added', (g) => { g[mid].el.splice(7, 0, [g[mid].el[7][0], 'extra_flag', '0']); }],
    ['two elements swapped', (g) => { const t = g[mid].el[4]; g[mid].el[4] = g[mid].el[5]; g[mid].el[5] = t; }],
    ['last element of the last structure dropped', (g) => { g.at(-1).el.pop(); }],
    ['structure dropped', (g) => { g.splice(mid, 1); }],
    ['structure title changed', (g) => { g[pps].title = 'Sequence Parameter Set'; }],
  ];
  let caught = 0;
  for (const [what, f] of muts) {
    const g = clone();
    f(g);
    const d = compare(r.ref, g);
    console.log(`${d ? 'caught ' : 'MISSED '} ${what}${d ? `: ${d[0]}` : ''}`);
    if (d) caught++;
  }
  if (caught !== muts.length) { console.log(`SELFTEST FAILED ${caught}/${muts.length}`); process.exit(1); }
  console.log(`SELFTEST OK ${caught}/${muts.length} deliberate changes caught (${name}: ${r.el} elements match unchanged)`);
  process.exit(0);
}

let names = args;
if (names.length === 0) {
  const rows = fs.readFileSync(path.join(dir, 'streams.tsv'), 'utf8').trim().split('\n').map((l) => l.split('\t'));
  names = rows.map((r) => r[0]);
}
if (names.length === 0) { console.log('no streams'); process.exit(1); }

const results = [];
let next = 0;
async function worker() {
  while (next < names.length) {
    const n = names[next++];
    const r = await checkOne(n);
    if (r.err) console.log(`FAIL ${n}: ${r.err.join('\n    ')}`);
    else console.log(`ok   ${n}: ${r.sps} SPS, ${r.pps} PPS, ${r.sh} slice segment headers, ${r.el} syntax elements`);
    results.push(r);
  }
}
await Promise.all(Array.from({ length: Math.min(jobs, names.length) }, worker));
const bad = results.filter((r) => r.err);
if (bad.length) {
  console.log(`${results.length - bad.length} match, ${bad.length} differ of ${names.length}`);
  process.exit(1);
}
const sum = (k) => results.reduce((s, r) => s + r[k], 0);
console.log(`HEADERS MATCH ${results.length} streams (${sum('sps')} SPS, ${sum('pps')} PPS, ${sum('sh')} slice segment headers, ${sum('el')} syntax elements)`);
