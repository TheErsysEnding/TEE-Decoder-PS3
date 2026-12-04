#!/usr/bin/env node
// check_order.mjs [--selftest] [--jobs N] [name|file.hevc ...]
//   For every stream of streams.tsv (or the names / .hevc paths given; a path needs its .framemd5 next to it) runs the
//   Mac decoder in headers-only mode (hevcdec -headers -v: POC, RPS, DPB, bumping and output still run) and checks
//   - status OK, and as many output pictures as ffmpeg's framemd5 lists,
//   - the output order: POCs strictly increasing within each coded video sequence, the sequences one after another,
//   - each output picture output once, and each decoded picture output at most once,
//   - for x265 streams (kind != vt; paths: when the stream has hash SEIs at all) exactly one decoded picture hash SEI
//     per decoded picture.
//   Prints "ORDER OK <n> ..." only when every stream passes. --selftest: the checks fail on deliberately changed
//   decoder output (two outputs swapped, one dropped, one doubled, a hash SEI missing).
import { execFileSync, spawn } from 'node:child_process';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const here = path.dirname(fileURLToPath(import.meta.url));
const mac = path.join(here, '..', 'mac');
const dir = process.env.HEVC_STREAMS || path.join(os.homedir(), 'Library/Caches/tee-hevc-streams');
let args = process.argv.slice(2);
const selftest = args.includes('--selftest');
let jobs = Math.max(1, Math.min(6, os.cpus().length - 2));
{
  const j = args.indexOf('--jobs');
  if (j >= 0) { jobs = Math.max(1, Number(args[j + 1]) || 1); args.splice(j, 2); }
}
args = args.filter((a) => a !== '--selftest');
const rows = fs.existsSync(path.join(dir, 'streams.tsv'))
  ? fs.readFileSync(path.join(dir, 'streams.tsv'), 'utf8').trim().split('\n').map((l) => l.split('\t')) : [];

function files(name) {
  if (name.endsWith('.hevc') || name.includes('/')) {
    const f = path.resolve(name);
    return { file: f, md5: f.replace(/\.hevc$/, '') + '.framemd5', kind: 'path' };
  }
  const row = rows.find((r) => r[0] === name);
  return { file: path.join(dir, `${name}.hevc`), md5: path.join(dir, `${name}.framemd5`), kind: row ? row[1] : 'feat' };
}

function runDecoder(file) {
  return new Promise((resolve) => {
    const p = spawn(path.join(mac, 'hevcdec'), ['-headers', '-v', file], { stdio: ['ignore', 'pipe', 'pipe'] });
    let out = '', err = '';
    p.stdout.on('data', (d) => { out = (out + d.toString()).slice(-100000); });
    p.stderr.on('data', (d) => { err += d.toString(); });
    p.on('close', (code) => resolve({ code, out, err }));
  });
}

// the decoder's per-picture lines -> { pics: [{decode, poc, cvs, hashsei}], outs: [{index, poc, cvs, decode}] }
function parse(text) {
  const pics = [], outs = [];
  for (const l of text.split('\n')) {
    let m = l.match(/^PIC (\d+) poc=(-?\d+) cvs=(\d+) .*\bhashsei=(\d+)\b/);
    if (m) { pics.push({ decode: +m[1], poc: +m[2], cvs: +m[3], hashsei: +m[4] }); continue; }
    m = l.match(/^OUT (\d+) poc=(-?\d+) cvs=(\d+) decode=(\d+)\b/);
    if (m) outs.push({ index: +m[1], poc: +m[2], cvs: +m[3], decode: +m[4] });
  }
  return { pics, outs };
}

// the order and hash checks on parsed decoder lines; returns a list of failures
function verify(p, nref, x265) {
  const f = [];
  if (p.outs.length !== nref) f.push(`${p.outs.length} pictures output, ffmpeg's framemd5 lists ${nref}`);
  const seen = new Set();
  for (let i = 0; i < p.outs.length; i++) {
    const o = p.outs[i], prev = p.outs[i - 1];
    if (o.index !== i) f.push(`output ${i} has index ${o.index}`);
    if (seen.has(o.decode)) f.push(`decoded picture ${o.decode} output twice`);
    seen.add(o.decode);
    if (prev && (o.cvs < prev.cvs || (o.cvs === prev.cvs && o.poc <= prev.poc)))
      f.push(`output ${i}: POC ${o.poc} (CVS ${o.cvs}) after POC ${prev.poc} (CVS ${prev.cvs})`);
    const pic = p.pics.find((q) => q.decode === o.decode);
    if (!pic || pic.poc !== o.poc || pic.cvs !== o.cvs) f.push(`output ${i}: no decoded picture ${o.decode} with POC ${o.poc}`);
    if (f.length > 3) break;
  }
  if (x265) {
    const bad = p.pics.filter((q) => q.hashsei !== 1);
    if (bad.length) f.push(`${bad.length} decoded pictures without exactly one picture hash SEI (first: decode ${bad[0].decode} POC ${bad[0].poc} has ${bad[0].hashsei})`);
  }
  return f;
}

async function checkOne(name) {
  const { file, md5, kind } = files(name);
  if (!fs.existsSync(file) || !fs.existsSync(md5)) return { name, fail: [`missing ${fs.existsSync(file) ? md5 : file}`] };
  const nref = fs.readFileSync(md5, 'utf8').split('\n').filter((l) => l && !l.startsWith('#')).length;
  const r = await runDecoder(file);
  const summary = (r.out + r.err).split('\n').reverse().find((l) => l.startsWith('HEVCDEC ')) || '';
  if (r.code !== 0 || !/status=OK/.test(summary)) return { name, fail: [`hevcdec exit ${r.code}: ${summary || r.err.trim().split('\n').pop()}`] };
  const p = parse(r.err);
  const decoded = Number((summary.match(/\bdecoded=(\d+)/) || [])[1]);
  const fail = [];
  if (decoded !== p.pics.length) fail.push(`summary decoded=${decoded}, ${p.pics.length} PIC lines`);
  const x265 = kind === 'path' ? p.pics.some((q) => q.hashsei > 0) : kind !== 'vt';
  fail.push(...verify(p, nref, x265));
  return { name, fail, p, nref, x265, cvs: new Set(p.pics.map((q) => q.cvs)).size };
}

try {
  execFileSync('make', ['-s', '-C', mac, 'hevcdec'], { stdio: ['ignore', 'pipe', 'pipe'] });
} catch (e) {
  console.log(`build of hevcdec failed:\n${(e.stderr || '').toString().slice(0, 2000)}`);
  process.exit(1);
}

if (selftest) {
  const name = args[0] || 'f20_cra';
  const r = await checkOne(name);
  if (r.fail.length) { console.log(`SELFTEST: ${name} fails unchanged: ${r.fail.join('; ')}`); process.exit(1); }
  const clone = () => ({ pics: r.p.pics.map((q) => ({ ...q })), outs: r.p.outs.map((q) => ({ ...q })) });
  const k = Math.floor(r.p.outs.length / 2);
  const muts = [
    ['two outputs swapped', (p) => { const t = p.outs[k]; p.outs[k] = p.outs[k + 1]; p.outs[k + 1] = t; p.outs[k].index = k; p.outs[k + 1].index = k + 1; }],
    ['one output dropped', (p) => { p.outs.splice(k, 1); p.outs.forEach((o, i) => { o.index = i; }); }],
    ['one output doubled', (p) => { p.outs.splice(k, 0, { ...p.outs[k] }); p.outs.forEach((o, i) => { o.index = i; }); p.outs.pop(); }],
    ['a POC changed', (p) => { p.outs[k].poc = p.outs[k - 1].poc; }],
    ['a picture without hash SEI', (p) => { p.pics[3].hashsei = 0; }],
    ['a picture with two hash SEIs', (p) => { p.pics[5].hashsei = 2; }],
  ];
  let caught = 0;
  for (const [what, f] of muts) {
    const p = clone();
    f(p);
    const d = verify(p, r.nref, true);
    console.log(`${d.length ? 'caught ' : 'MISSED '} ${what}${d.length ? `: ${d[0]}` : ''}`);
    if (d.length) caught++;
  }
  if (caught !== muts.length) { console.log(`SELFTEST FAILED ${caught}/${muts.length}`); process.exit(1); }
  console.log(`SELFTEST OK ${caught}/${muts.length} deliberate changes caught (${name}: ${r.p.outs.length} outputs in order unchanged)`);
  process.exit(0);
}

const names = args.length ? args : rows.map((r) => r[0]);
if (names.length === 0) { console.log('no streams'); process.exit(1); }
const results = [];
let next = 0;
async function worker() {
  while (next < names.length) {
    const n = names[next++];
    const r = await checkOne(n);
    if (r.fail.length) console.log(`FAIL ${n}: ${r.fail.slice(0, 4).join('\n    ')}`);
    else console.log(`ok   ${n}: ${r.p.outs.length} pictures in POC order, ${r.cvs} CVS${r.x265 ? ', one hash SEI each' : ''}`);
    results.push(r);
  }
}
await Promise.all(Array.from({ length: Math.min(jobs, names.length) }, worker));
const bad = results.filter((r) => r.fail.length);
if (bad.length) {
  console.log(`${results.length - bad.length} ok, ${bad.length} failed of ${names.length}`);
  process.exit(1);
}
const pics = results.reduce((s, r) => s + r.p.outs.length, 0);
console.log(`ORDER OK ${results.length} streams (${pics} pictures)`);
