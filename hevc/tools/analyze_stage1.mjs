#!/usr/bin/env node
// analyze_stage1.mjs exact|table [LOG] - the log of a stage-1 run of TEE HEVC SPU Test (hevc/ps3/source/stage1.c).
//   LOG   default: the newest console log hevc/results/ps3-hevc-*.log with stage-1 lines (tools/ps3_cycle.sh copies
//         them there); an RPCS3 log (hevc/results/rpcs3-stage1-*.log) may be given by name
//   exact every stream's line says status=OK, every picture of it decoded (pictures = want) and equal to the Mac's
//         record hash (equal = pictures, no PIC line with hash other than ok), the STAGE1 DONE line has mismatches=0
//         and the log ends with "TEEHEVC RUN END: OK" -> "STAGE1 RECORDS EQUAL <pictures>/<pictures> (<n> streams)"
//   table the measurement as a markdown table, written to hevc/results/stage1-<log name>.md and printed: per stream
//         the pictures, Mbit/s, the SPE time per picture (mean, p99, max, slowest I picture) and the pictures per
//         second one SPE decodes; per target (1080p60, 1440p30, 1440p60, 4K30, 4K60) and rate the entropy SPEs it
//         needs = target fps x mean ms / 1000, and with the p99 time (over the pooled pictures of its streams) ->
//         "STAGE1 TABLE"
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const here = path.dirname(fileURLToPath(import.meta.url));
const results = path.join(here, '..', 'results');
const [mode, logArg] = process.argv.slice(2);
if (!['exact', 'table'].includes(mode)) { console.log('usage: analyze_stage1.mjs exact|table [LOG]'); process.exit(2); }

function newestLog() {
  if (!fs.existsSync(results)) return null;
  const logs = fs.readdirSync(results).filter((f) => /^ps3-hevc-\d{8}-\d{6}\.log$/.test(f)).sort().reverse();
  for (const f of logs) {
    const p = path.join(results, f);
    if (/\bSTAGE1 (start|DONE)\b/.test(fs.readFileSync(p, 'utf8'))) return p;
  }
  return null;
}
const log = logArg ? (fs.existsSync(logArg) ? logArg : path.join(results, logArg)) : newestLog();
if (!log || !fs.existsSync(log)) {
  console.log(`no stage-1 log${logArg ? ` ${logArg}` : ' in hevc/results (ps3-hevc-*.log): run stage 1 on the console first'}`);
  process.exit(1);
}
const text = fs.readFileSync(log, 'utf8');
const lines = text.split('\n').map((l) => l.replace(/^[0-9:]{8}\s+\+[0-9:]{8}\s+/, '')).filter(Boolean);
const kv = (l) => Object.fromEntries([...l.matchAll(/\b([a-z_0-9]+)=(\S+)/g)].map((m) => [m[1], m[2]]));

// per stream: its summary and its pictures
const streams = new Map();
for (const l of lines) {
  let m = l.match(/^PIC (\S+) (\d+) /);
  if (m) {
    const f = kv(l);
    if (!f.hash) continue;                    // (the second line of a mismatch)
    if (!streams.has(m[1])) streams.set(m[1], { name: m[1], pics: [], sum: null });
    streams.get(m[1]).pics.push({ i: Number(m[2]), us: Number(f.spu_us), types: f.types, hash: f.hash, bytes: Number(f.bytes) });
    continue;
  }
  m = l.match(/^STAGE1 (\S+) pictures=/);
  if (m && m[1] !== 'DONE') {
    if (!streams.has(m[1])) streams.set(m[1], { name: m[1], pics: [], sum: null });
    streams.get(m[1]).sum = { ...kv(l), status: (l.match(/\bstatus=(\S+)/) || [])[1], line: l };
  }
}
const done = lines.find((l) => l.startsWith('STAGE1 DONE '));
const last = lines[lines.length - 1] || '';

if (mode === 'exact') {
  const fails = [];
  let pics = 0, eq = 0;
  if (!streams.size) fails.push('no stream lines');
  for (const s of streams.values()) {
    const f = s.sum;
    if (!f) { fails.push(`${s.name}: no STAGE1 line (the run stopped in it?)`); continue; }
    const p = Number(f.pictures), e = Number(f.equal), w = Number(f.want);
    pics += p;
    eq += e;
    if (f.status !== 'OK') fails.push(`${s.name}: ${f.line.replace(/^.*status=/, 'status=')}`);
    else if (!(p > 0 && p === w && e === p)) fails.push(`${s.name}: pictures=${p} equal=${e} want=${w}`);
    const bad = s.pics.filter((x) => x.hash !== 'ok');
    if (bad.length) fails.push(`${s.name}: ${bad.length} pictures with hash ${bad[0].hash} (first: picture ${bad[0].i})`);
    if (s.pics.length !== p) fails.push(`${s.name}: ${s.pics.length} PIC lines, pictures=${p}`);
  }
  if (!done) fails.push('no STAGE1 DONE line');
  else if (kv(done).mismatches !== '0') fails.push(done);
  if (!/TEEHEVC RUN END: OK\b/.test(last)) fails.push(`the log does not end with "TEEHEVC RUN END: OK" (${last.slice(0, 120)})`);
  if (fails.length) {
    for (const f of fails.slice(0, 40)) console.log(`FAIL ${f}`);
    console.log(`${path.basename(log)}: ${eq}/${pics} pictures equal`);
    process.exit(1);
  }
  console.log(`STAGE1 RECORDS EQUAL ${eq}/${pics} (${streams.size} streams, ${path.basename(log)})`);
  process.exit(0);
}

// ---- table ----
const TARGETS = { '1080p60': 60, '1440p30': 30, '1440p60': 60, '4k30': 30, '4k60': 60 };
const label = (t) => t.replace('4k', '4K');
const q = (v, p) => { if (!v.length) return 0; const s = [...v].sort((a, b) => a - b); return s[Math.min(s.length, Math.max(1, Math.ceil(p * s.length))) - 1]; };
const f1 = (x) => (Number.isFinite(x) ? x.toFixed(1) : '-');
const f2 = (x) => (Number.isFinite(x) ? x.toFixed(2) : '-');
const rowsS = [];
for (const s of streams.values()) {
  if (!s.sum) continue;
  const us = s.pics.map((x) => x.us);
  const intra = s.pics.filter((x) => x.types === 'I').map((x) => x.us);
  const mean = us.length ? us.reduce((a, b) => a + b, 0) / us.length / 1000 : Number(s.sum.spu_ms_mean);
  const m = s.name.match(/^(.+?)_(1080p60|1440p30|1440p60|4k30|4k60)_(\d+)M$/i);
  rowsS.push({ name: s.name, pictures: Number(s.sum.pictures), equal: Number(s.sum.equal), mbps: Number(s.sum.mbps),
    mean, p99: us.length ? q(us, 0.99) / 1000 : Number(s.sum.p99), max: us.length ? Math.max(...us) / 1000 : Number(s.sum.max),
    imax: intra.length ? Math.max(...intra) / 1000 : Number(s.sum.imax), size: s.sum.size, status: s.sum.status,
    target: m ? m[2].toLowerCase() : null, rate: m ? Number(m[3]) : null, us });
}
if (!rowsS.length) { console.log(`no STAGE1 stream lines in ${path.basename(log)}`); process.exit(1); }
const out = [];
out.push(`# Stage 1: the entropy side of HEVC on one SPE`, '');
out.push(`Log: \`${path.basename(log)}\`${done ? ` - ${done}` : ''}. SPE time per picture = the SPU program's ` +
  `decrementer from taking the job to its result (CABAC, CTU syntax, motion vectors, BS, DMA waits included; ` +
  `the PPU's work outside).`, '');
out.push('| stream | size | pictures | equal | Mbit/s | ms mean | ms p99 | ms max | ms I max | pictures/s on 1 SPE |');
out.push('|---|---|---:|---:|---:|---:|---:|---:|---:|---:|');
for (const r of rowsS)
  out.push(`| ${r.name} | ${r.size || '-'} | ${r.pictures} | ${r.equal} | ${f1(r.mbps)} | ${f2(r.mean)} | ${f2(r.p99)} | ` +
    `${f2(r.max)} | ${f2(r.imax)} | ${f1(r.mean > 0 ? 1000 / r.mean : NaN)} |`);
out.push('', '## Entropy SPEs per target', '');
out.push('SPEs = target fps x ms per picture / 1000 (mean over the pooled pictures of the target\'s streams at that rate; ' +
  'p99 the same with the 99th percentile; worst = the stream with the highest mean).', '');
out.push('| target | rate | streams | pictures | ms mean | ms p99 | ms I max | SPEs (mean) | SPEs (p99) | SPEs (worst stream) |');
out.push('|---|---:|---|---:|---:|---:|---:|---:|---:|---:|');
let targets = 0;
for (const t of Object.keys(TARGETS)) {
  const rates = [...new Set(rowsS.filter((r) => r.target === t).map((r) => r.rate))].sort((a, b) => a - b);
  if (!rates.length) { out.push(`| ${label(t)} | - | (no stream measured) | | | | | | | |`); continue; }
  for (const rate of rates) {
    const rs = rowsS.filter((r) => r.target === t && r.rate === rate);
    const all = rs.flatMap((r) => r.us);
    const n = rs.reduce((a, r) => a + r.pictures, 0);
    const mean = all.length ? all.reduce((a, b) => a + b, 0) / all.length / 1000 : rs.reduce((a, r) => a + r.mean * r.pictures, 0) / n;
    const p99 = all.length ? q(all, 0.99) / 1000 : Math.max(...rs.map((r) => r.p99));
    const worst = Math.max(...rs.map((r) => r.mean));
    const fps = TARGETS[t];
    out.push(`| ${label(t)} | ${rate} Mbit/s | ${rs.map((r) => r.name.split('_')[0]).join(', ')} | ${n} | ${f2(mean)} | ${f2(p99)} | ` +
      `${f2(Math.max(...rs.map((r) => r.imax)))} | ${f2(fps * mean / 1000)} | ${f2(fps * p99 / 1000)} | ${f2(fps * worst / 1000)} |`);
    targets++;
  }
}
out.push('');
const md = out.join('\n');
fs.mkdirSync(results, { recursive: true });
const dst = path.join(results, `stage1-${path.basename(log).replace(/\.log$/, '')}.md`);
fs.writeFileSync(dst, md + '\n');
console.log(md);
console.log(`(written to hevc/results/${path.basename(dst)}; ${rowsS.length} streams, ${targets} target rows)`);
console.log('STAGE1 TABLE');
