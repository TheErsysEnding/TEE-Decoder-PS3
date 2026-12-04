#!/usr/bin/env node
// analyze_stage2.mjs pixels|pixeltable [LOG] - the log of a stage-2 run of TEE HEVC SPU Test (hevc/ps3/source/stage2.c:
// per picture the entropy program on SPE 0, then the pixel program on SPE 1, every output picture's MD5 against the
// reference). exact / table are the same as pixels / pixeltable.
//   LOG        default: the newest console log hevc/results/ps3-hevc-*.log with stage-2 lines (tools/ps3_cycle.sh copies
//              them there); an RPCS3 log (hevc/results/rpcs3-stage2-*.log) may be given by name
//   pixels     every stream's line says status=OK (stage2.c's checks: every picture decoded - with LIMIT up to the
//              limit -, every output picture's MD5 equal to the reference's, no picture hash SEI mismatch with
//              HASHSEI), output > 0 and equal = output, no PIC line with md5 other than ok, the STAGE2 DONE line has
//              mismatches=0 and the log ends with "TEEHEVC RUN END: OK"
//              -> "STAGE2 PIXELS EQUAL <equal>/<output> (<n> streams, <log>)"
//   pixeltable the measurement as a markdown table, written to hevc/results/stage2-<log name>.md and printed: per
//              stream the pictures, Mbit/s, the pixel SPE's time per picture (mean, p50, p99, max, slowest I
//              picture), the pictures per second one pixel SPE makes, its DMA waits, the reference boxes and DMA list
//              elements per picture, the entropy SPE's mean; per target (1080p60, 1440p30, 1440p60, 4K30, 4K60) and
//              rate the pixel SPEs it needs = target fps x mean ms / 1000 (and with the p99 time over the pooled
//              pictures of its streams), the entropy SPEs alike, and both together -> "STAGE2 TABLE"
// The SPE times are each SPU program's decrementer from taking its job to its result (DMA waits included); the PPU's
// work (headers, DPB, the MD5s) is outside. RPCS3's times say nothing about the console's.
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const here = path.dirname(fileURLToPath(import.meta.url));
const results = path.join(here, '..', 'results');
const [modeArg, logArg] = process.argv.slice(2);
const mode = { exact: 'pixels', table: 'pixeltable' }[modeArg] || modeArg;
if (!['pixels', 'pixeltable'].includes(mode)) {
  console.log('usage: analyze_stage2.mjs pixels|pixeltable [LOG]   (exact = pixels, table = pixeltable)');
  process.exit(2);
}

function newestLog() {
  if (!fs.existsSync(results)) return null;
  const logs = fs.readdirSync(results).filter((f) => /^ps3-hevc-\d{8}-\d{6}\.log$/.test(f)).sort().reverse();
  for (const f of logs) {
    const p = path.join(results, f);
    if (/\bSTAGE2 (start|DONE)\b/.test(fs.readFileSync(p, 'utf8'))) return p;
  }
  return null;
}
const log = logArg ? (fs.existsSync(logArg) ? logArg : path.join(results, logArg)) : newestLog();
if (!log || !fs.existsSync(log)) {
  console.log(`no stage-2 log${logArg ? ` ${logArg}` : ' in hevc/results (ps3-hevc-*.log): run stage 2 on the console first'}`);
  process.exit(1);
}
const text = fs.readFileSync(log, 'utf8');
const lines = text.split('\n').map((l) => l.replace(/^[0-9:]{8}\s+\+[0-9:]{8}\s+/, '')).filter(Boolean);
const kv = (l) => Object.fromEntries([...l.matchAll(/\b([a-z_0-9]+)=(\S+)/g)].map((m) => [m[1], m[2]]));

// per stream: its summary and its output pictures
const streams = new Map();
const get = (n) => { if (!streams.has(n)) streams.set(n, { name: n, pics: [], sum: null }); return streams.get(n); };
for (const l of lines) {
  let m = l.match(/^PIC (\S+) (\d+) /);
  if (m) {
    const f = kv(l);
    if (!f.md5) continue;                     // (the second line of a mismatch: "PIC <name> <i> md5 <hex>, ...")
    get(m[1]).pics.push({ i: Number(m[2]), dec: f.dec, eus: Number(f.entropy_us), pus: Number(f.pixel_us),
      types: f.types, md5: f.md5, bytes: Number(f.bytes) });
    continue;
  }
  m = l.match(/^STAGE2 (\S+) pictures=/);
  if (m && m[1] !== 'DONE') get(m[1]).sum = { ...kv(l), status: (l.match(/\bstatus=(\S+)/) || [])[1], line: l };
}
const done = lines.find((l) => l.startsWith('STAGE2 DONE '));
const last = lines[lines.length - 1] || '';

if (mode === 'pixels') {
  const fails = [];
  let outs = 0, eq = 0;
  if (!streams.size) fails.push('no stream lines');
  for (const s of streams.values()) {
    const f = s.sum;
    if (!f) { fails.push(`${s.name}: no STAGE2 line (the run stopped in it?)`); continue; }
    const o = Number(f.output), e = Number(f.equal);
    outs += o;
    eq += e;
    if (f.status !== 'OK') fails.push(`${s.name}: ${f.line.replace(/^.*status=/, 'status=')}`);
    else if (!(o > 0 && e === o)) fails.push(`${s.name}: output=${o} equal=${e}`);
    const bad = s.pics.filter((x) => x.md5 !== 'ok');
    if (bad.length) fails.push(`${s.name}: ${bad.length} output pictures with md5=${bad[0].md5} (first: output ${bad[0].i})`);
    if (s.pics.length !== o) fails.push(`${s.name}: ${s.pics.length} PIC lines, output=${o}`);
  }
  if (!done) fails.push('no STAGE2 DONE line');
  else if (kv(done).mismatches !== '0') fails.push(done);
  if (!/TEEHEVC RUN END: OK\b/.test(last)) fails.push(`the log does not end with "TEEHEVC RUN END: OK" (${last.slice(0, 120)})`);
  if (fails.length) {
    for (const f of fails.slice(0, 40)) console.log(`FAIL ${f}`);
    console.log(`${path.basename(log)}: ${eq}/${outs} output pictures equal`);
    process.exit(1);
  }
  console.log(`STAGE2 PIXELS EQUAL ${eq}/${outs} (${streams.size} streams, ${path.basename(log)})`);
  process.exit(0);
}

// ---- pixeltable ----
const TARGETS = { '1080p60': 60, '1440p30': 30, '1440p60': 60, '4k30': 30, '4k60': 60 };
const label = (t) => t.replace('4k', '4K');
const q = (v, p) => { if (!v.length) return 0; const s = [...v].sort((a, b) => a - b); return s[Math.min(s.length, Math.max(1, Math.ceil(p * s.length))) - 1]; };
const f1 = (x) => (Number.isFinite(x) ? x.toFixed(1) : '-');
const f2 = (x) => (Number.isFinite(x) ? x.toFixed(2) : '-');
const mean = (v) => (v.length ? v.reduce((a, b) => a + b, 0) / v.length : NaN);
const rowsS = [];
for (const s of streams.values()) {
  if (!s.sum) continue;
  const ps = s.pics.filter((x) => Number.isFinite(x.pus));
  const pus = ps.map((x) => x.pus), eus = ps.map((x) => x.eus);
  const intra = ps.filter((x) => x.types === 'I').map((x) => x.pus);
  const m = s.name.match(/^(.+?)_(1080p60|1440p30|1440p60|4k30|4k60)_(\d+)M$/i);
  const n = (k) => Number(s.sum[k]);
  rowsS.push({ name: s.name, pictures: n('pictures'), output: n('output'), equal: n('equal'), mbps: n('mbps'),
    // (the PIC lines are the output pictures; the STAGE2 line's numbers cover every decoded picture: they come first)
    mean: Number.isFinite(n('pixel_ms_mean')) ? n('pixel_ms_mean') : mean(pus) / 1000,
    p50: Number.isFinite(n('p50')) ? n('p50') : q(pus, 0.5) / 1000, p99: Number.isFinite(n('p99')) ? n('p99') : q(pus, 0.99) / 1000,
    max: Number.isFinite(n('max')) ? n('max') : Math.max(...pus) / 1000,
    imax: Number.isFinite(n('imax')) ? n('imax') : (intra.length ? Math.max(...intra) / 1000 : NaN),
    emean: Number.isFinite(n('entropy_ms_mean')) ? n('entropy_ms_mean') : mean(eus) / 1000,
    ep99: n('entropy_p99'), wait: n('wait_pct'), boxes: n('boxes'), elems: n('elems'), size: s.sum.size,
    status: s.sum.status, target: m ? m[2].toLowerCase() : null, rate: m ? Number(m[3]) : null, pus, eus });
}
if (!rowsS.length) { console.log(`no STAGE2 stream lines in ${path.basename(log)}`); process.exit(1); }
const out = [];
out.push('# Stage 2: the pixel side of HEVC on one SPE', '');
out.push(`Log: \`${path.basename(log)}\`${done ? ` - ${done}` : ''}. Pixel SPE time per picture = the pixel program's ` +
  'decrementer from taking the job to its result (prediction, residuals, deblocking, SAO, its DMA waits included; ' +
  'the PPU\'s work outside); entropy = the entropy program\'s jobs of the picture, summed. One picture at a time ' +
  '(entropy, then pixels: stage 3 overlaps them).', '');
out.push('| stream | size | pictures | output = ref | Mbit/s | pixel ms mean | p50 | p99 | max | I max | ' +
  'pictures/s on 1 pixel SPE | DMA waits % | boxes / picture | list elements / picture | entropy ms mean | status |');
out.push('|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---|');
for (const r of rowsS)
  out.push(`| ${r.name} | ${r.size || '-'} | ${r.pictures} | ${r.equal}/${r.output} | ${f1(r.mbps)} | ${f2(r.mean)} | ` +
    `${f2(r.p50)} | ${f2(r.p99)} | ${f2(r.max)} | ${f2(r.imax)} | ${f1(r.mean > 0 ? 1000 / r.mean : NaN)} | ${f2(r.wait)} | ` +
    `${f1(r.boxes)} | ${f1(r.elems)} | ${f2(r.emean)} | ${r.status} |`);
out.push('', '## SPEs per target', '');
out.push('SPEs = target fps x ms per picture / 1000: the mean over the pooled output pictures of the target\'s streams at ' +
  'that rate (their PIC lines; the stream line\'s mean where a stream has none), p99 the same with the 99th ' +
  'percentile, worst = the stream with the highest mean; entropy SPEs alike from the entropy time; total = pixel + ' +
  'entropy (means).', '');
out.push('| target | rate | streams | pictures | pixel ms mean | pixel ms p99 | pixel ms I max | pixel SPEs (mean) | ' +
  'pixel SPEs (p99) | pixel SPEs (worst stream) | entropy SPEs (mean) | SPEs total (mean) |');
out.push('|---|---:|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|');
let targets = 0;
for (const t of Object.keys(TARGETS)) {
  const rates = [...new Set(rowsS.filter((r) => r.target === t).map((r) => r.rate))].sort((a, b) => a - b);
  if (!rates.length) { out.push(`| ${label(t)} | - | (no stream measured) | | | | | | | | | |`); continue; }
  for (const rate of rates) {
    const rs = rowsS.filter((r) => r.target === t && r.rate === rate);
    const allP = rs.flatMap((r) => r.pus), allE = rs.flatMap((r) => r.eus);
    const n = rs.reduce((a, r) => a + r.pictures, 0);
    const pm = allP.length ? mean(allP) / 1000 : rs.reduce((a, r) => a + r.mean * r.pictures, 0) / n;
    const pp = allP.length ? q(allP, 0.99) / 1000 : Math.max(...rs.map((r) => r.p99));
    const em = allE.length ? mean(allE) / 1000 : rs.reduce((a, r) => a + r.emean * r.pictures, 0) / n;
    const worst = Math.max(...rs.map((r) => r.mean));
    const fps = TARGETS[t];
    out.push(`| ${label(t)} | ${rate} Mbit/s | ${rs.map((r) => r.name.split('_')[0]).join(', ')} | ${allP.length || n} | ${f2(pm)} | ` +
      `${f2(pp)} | ${f2(Math.max(...rs.map((r) => r.imax).filter(Number.isFinite)))} | ${f2(fps * pm / 1000)} | ` +
      `${f2(fps * pp / 1000)} | ${f2(fps * worst / 1000)} | ${f2(fps * em / 1000)} | ${f2(fps * (pm + em) / 1000)} |`);
    targets++;
  }
}
out.push('');
const md = out.join('\n');
fs.mkdirSync(results, { recursive: true });
const dst = path.join(results, `stage2-${path.basename(log).replace(/\.log$/, '')}.md`);
fs.writeFileSync(dst, md + '\n');
console.log(md);
console.log(`(written to hevc/results/${path.basename(dst)}; ${rowsS.length} streams, ${targets} target rows)`);
console.log('STAGE2 TABLE');
