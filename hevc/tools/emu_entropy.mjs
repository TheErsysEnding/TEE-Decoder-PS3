#!/usr/bin/env node
// emu_entropy.mjs - the SPU entropy program (hevc/ps3/spu_entropy) in TEE VP9's SPU emulator on a fixed job set.
//
//   dump       the job set: hevc/mac/spu_entropy_sim.c (built here, with -dump) decodes each stream of the set up to
//              its picture 2 and dumps pictures 0 (I) and 2 (P / B) with what the Mac model made of them
//              (hevc/tools/emu/build/jobs/<stream>_<picture>.hejd); each must be one slice segment
//   baseline   the cycles of the job set with leaf 1.3.1's program (hevc/tools/emu/baseline/spu_entropy-1.3.1.elf, the
//              console's ELF of the first measurement, kept) -> hevc/tools/emu/baseline/baseline.json
//   measure    builds the current program with its Makefile (hevc/ps3/spu_entropy, BUILD=emubuild; the ELFs to
//              hevc/tools/emu/build/cur), once more with -g1 for the profile's source lines (both must have the same
//              code; spu-gcc's -g can change it, -g1 does not)
//              and runs the job set -> hevc/tools/emu/build/measure.json; every job's outputs must equal the Mac model's
//   compare    measure, then the job set by source function before (baseline.json) and after, per job and in total
//              the cycles before and after; "ENTROPY EMU FASTER" only when every job's outputs equal the Mac model's
//              and the total is at least 35 % lower
//   baseline-r2
//              the round-2 baseline: the job set with leaf 1.3.3's program (hevc/tools/emu/baseline-r2/
//              spu_entropy-1.3.3.elf, kept before round 2's first change, its sources in baseline-r2/src) ->
//              baseline-r2/baseline-r2.json, with every job's outputs (records, TMVP motion, the result's time-free
//              words: baseline-r2/out/<job>.out and their SHA-256)
//   compare-r2 measure, then as compare against the round-2 baseline: "ENTROPY EMU FASTER R2" only when every job's
//              outputs equal the Mac model's and leaf 1.3.3's byte for byte and the total is at least 30 % lower
//   table [baseline|r2|current] [JOB]
//              per-function cycles of the job set (or one job): by symbol (functions the compiler kept) and by source
//              function (inlined code to the function it came from, spu-addr2line -i), with instructions, branch
//              penalties, stalls, calls
//   verify [all|NAMES] [N]
//              the current program on the first N (4) pictures of every stream (or of NAMES), each picture's jobs in
//              the emulator, the outputs against the Mac model's -> "EMU VERIFY OK n/n" (the SPU's own code paths)
//   selftest   the C emulator (hevc/tools/emu/spuemu.c) against TEE's Python model (hevc/tools/emu/entemu.py on
//              spusim.py / p1emu.py / fullemu3.py), the baseline and the current program on two small pictures: equal
//              cycles, instructions, dual issues, penalties, stalls and outputs -> "EMU SELFTEST OK"
// The emulator: in-order dual issue, latencies, static branch hints, 18 cycles a mispredicted branch; no instruction
// fetch, no DMA timing (hevc/tools/emu/spuemu.c). A job's cycles run from its mailbox read to the next one.
import { execFileSync, spawn } from 'node:child_process';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import crypto from 'node:crypto';
import { fileURLToPath } from 'node:url';

const here = path.dirname(fileURLToPath(import.meta.url));
const hevc = path.join(here, '..');
const emu = path.join(here, 'emu');
const build = path.join(emu, 'build');
const jobsDir = path.join(build, 'jobs');
const baseDir = path.join(emu, 'baseline');
const baseElf = path.join(baseDir, 'spu_entropy-1.3.1.elf');
const baseElfG = path.join(baseDir, 'spu_entropy-1.3.1-g.elf');
const baseJson = path.join(baseDir, 'baseline.json');
const r2Dir = path.join(emu, 'baseline-r2');
const r2Elf = path.join(r2Dir, 'spu_entropy-1.3.3.elf');
const r2ElfG = path.join(r2Dir, 'spu_entropy-1.3.3-g.elf');
const r2Json = path.join(r2Dir, 'baseline-r2.json');
const streams = process.env.HEVC_STREAMS || path.join(os.homedir(), 'Library/Caches/tee-hevc-streams');
const ps3dev = path.join(os.homedir(), 'ps3dev');
const env = { ...process.env, PS3DEV: ps3dev, PSL1GHT: ps3dev, PATH: `${ps3dev}/bin:${ps3dev}/spu/bin:${process.env.PATH}` };

export const JOBSET = ['costa_1080p60_20M', 'blizzard_1440p60_15M', 'london_4k30_50M', 'costa_4k60_30M'];
const PICS = [0, 2];
const GOAL = 0.35;                       // at least 35 % fewer cycles in total (round 1, against leaf 1.3.1)
const GOAL_R2 = 0.30;                    // round 2: at least 30 % fewer than leaf 1.3.3
const jobNames = () => JOBSET.flatMap((s) => PICS.map((p) => `${s}_${p}`));

function sh(cmd, args, opts = {}) {
  return execFileSync(cmd, args, { env, encoding: 'utf8', maxBuffer: 256 * 1024 * 1024, ...opts });
}

function die(msg) { console.log(msg); process.exit(1); }

// ---- builds ----------------------------------------------------------------------------------------------------
function buildSim() {
  const out = path.join(build, 'sim');
  fs.mkdirSync(out, { recursive: true });
  const cf = ['-std=gnu99', '-O2', '-g', '-Wall', '-Wextra', '-Werror'];
  const san = ['-fsanitize=alignment', '-fno-sanitize-recover=alignment'];   // (as check_spu_entropy.mjs sim)
  const spudir = path.join(hevc, 'ps3', 'spu_entropy');
  const common = ['hevc_bits', 'hevc_ps', 'hevc_sh', 'hevc_sei', 'hevc_dpb', 'hevc_dec', 'md5', 'hevc_cabac', 'hevc_ctu',
    'hevc_mv', 'hevc_recon', 'hevc_intra', 'hevc_tr', 'hevc_inter', 'hevc_bs', 'hevc_dbk', 'hevc_sao', 'hevc_avail']
    .map((n) => path.join(hevc, 'common', `${n}.c`));
  try {
    sh('clang', [...cf, ...san, '-Wno-unused-parameter', `-I${path.join(hevc, 'mac', 'spu_stub')}`, `-I${spudir}`,
      `-I${path.join(hevc, 'ps3', 'source')}`, `-I${path.join(hevc, 'common')}`, '-c',
      path.join(hevc, 'mac', 'spu_stub', 'spe_program.c'), '-o', path.join(out, 'spe_program.o')], { stdio: 'pipe' });
    sh('clang', [...cf, ...san, `-I${path.join(hevc, 'common')}`, `-I${path.join(hevc, 'mac')}`,
      `-I${path.join(hevc, 'ps3', 'source')}`, '-o', path.join(out, 'spu_entropy_sim'),
      path.join(hevc, 'mac', 'spu_entropy_sim.c'), path.join(out, 'spe_program.o'), ...common], { stdio: 'pipe' });
  } catch (e) {
    die(`build of spu_entropy_sim failed:\n${(e.stderr || '').toString().slice(0, 4000)}`);
  }
  return path.join(out, 'spu_entropy_sim');
}

function buildEmu() {
  const bin = path.join(build, 'spuemu');
  const src = path.join(emu, 'spuemu.c');
  fs.mkdirSync(build, { recursive: true });
  if (!fs.existsSync(bin) || fs.statSync(bin).mtimeMs < fs.statSync(src).mtimeMs)
    sh('clang', ['-std=gnu99', '-O2', '-Wall', '-Wextra', '-Werror', '-o', bin, src], { stdio: 'pipe' });
  return bin;
}

// the program as its Makefile builds it (hevc/ps3/spu_entropy/Makefile: the compiler, the flags, the link), into a
// build folder of its own there (BUILD=emubuild, removed again: the PS3 app's build/ stays untouched); extra flags
// (SPUOPT: -g1 for the profile's source lines; EMU_SPUOPT for experiments) go to the Makefile's SPUOPT
function makeBuild(spuopt, out) {
  const spudir = path.join(hevc, 'ps3', 'spu_entropy');
  const tmp = path.join(spudir, 'emubuild');
  fs.rmSync(tmp, { recursive: true, force: true });
  try {
    sh('make', ['-s', '-C', spudir, 'BUILD=emubuild', `BINDIR=${path.join(tmp, 'bin')}`, `SPUOPT=${spuopt}`], { stdio: 'pipe' });
    fs.copyFileSync(path.join(tmp, 'tee-hevc-spu-entropy.elf'), out);
  } finally {
    fs.rmSync(tmp, { recursive: true, force: true });
  }
  return out;
}

function textHash(elf) {
  const t = path.join(build, `text-${process.pid}.bin`);
  sh('spu-objcopy', ['-O', 'binary', '-j', '.text', elf, t]);
  const h = crypto.createHash('sha256').update(fs.readFileSync(t)).digest('hex');
  fs.unlinkSync(t);
  return h;
}

function buildCurrent() {
  const out = path.join(build, 'cur');
  const extra = process.env.EMU_SPUOPT || '';
  fs.mkdirSync(out, { recursive: true });
  let elf, elfg;
  try {
    elf = makeBuild(extra, path.join(out, 'spu_entropy.elf'));
    elfg = makeBuild(`${extra} -g1`.trim(), path.join(out, 'spu_entropy-g.elf'));
  } catch (e) {
    die(`build of the SPU entropy program failed:\n${(e.stderr || e.stdout || '').toString().slice(0, 4000)}`);
  }
  if (textHash(elf) !== textHash(elfg)) die('the -g1 build has other code than the plain one');
  if (extra) console.log(`(diagnostic build: EMU_SPUOPT=${extra})`);
  return { elf, elfg };
}

// ---- the emulator runs ------------------------------------------------------------------------------------------
function disFiles(elf) {
  const h = crypto.createHash('sha256').update(fs.readFileSync(elf)).digest('hex').slice(0, 16);
  const dis = path.join(build, `${h}.dis`), nm = path.join(build, `${h}.nm`);
  if (!fs.existsSync(dis)) fs.writeFileSync(dis, sh('spu-objdump', ['-d', elf]));
  if (!fs.existsSync(nm)) fs.writeFileSync(nm, sh('spu-nm', ['-S', elf]));
  return { dis, nm, h };
}

function runAll(elf, tag, names = jobNames(), dumps = jobsDir, prof = true) {
  const bin = buildEmu();
  const { dis, nm } = disFiles(elf);
  const outDir = path.join(build, `run-${tag}`);
  fs.mkdirSync(outDir, { recursive: true });
  for (const n of names) if (!fs.existsSync(path.join(dumps, `${n}.hejd`))) die(`no dump ${n}: node hevc/tools/emu_entropy.mjs dump`);
  const jobs = Math.max(1, Math.min(names.length, os.cpus().length - 2));
  return new Promise((resolve) => {
    const res = new Map();
    let next = 0, running = 0;
    const launch = () => {
      while (running < jobs && next < names.length) {
        const n = names[next++];
        running++;
        const json = path.join(outDir, `${n}.json`), pf = path.join(outDir, `${n}.prof`), of = path.join(outDir, `${n}.out`);
        fs.rmSync(json, { force: true });            // (never a stale report)
        fs.rmSync(pf, { force: true });
        fs.rmSync(of, { force: true });
        const p = spawn(bin, [dis, nm, elf, path.join(dumps, `${n}.hejd`), json, ...(prof ? ['--prof', pf] : []),
          '--out', of, '--max-steps', '4000000000'], { stdio: ['ignore', 'pipe', 'pipe'] });
        let out = '', err = '';
        p.stdout.on('data', (d) => { out += d; });
        p.stderr.on('data', (d) => { err += d; });
        p.on('close', (code) => {
          let r = null, outHash = null;
          try { r = JSON.parse(fs.readFileSync(json, 'utf8')); } catch { r = null; }
          try { outHash = crypto.createHash('sha256').update(fs.readFileSync(of)).digest('hex'); } catch { outHash = null; }
          res.set(n, { code, out: out.trim(), err: err.trim(), r, prof: pf, outFile: of, outHash });
          running--;
          if (next >= names.length && running === 0) resolve(res); else launch();
        });
      }
    };
    launch();
  });
}

function summarize(res, names = jobNames()) {
  const jobs = {};
  for (const n of names) {
    const x = res.get(n);
    if (!x || !x.r) { jobs[n] = { equal: false, why: x ? (x.err || x.out || `exit ${x.code}`) : 'not run' }; continue; }
    const r = x.r;
    jobs[n] = { cycles: r.cycles, instructions: r.instructions, dual: r.dual, penalty: r.penalty, stall: r.stall,
      equal: r.equal && x.code === 0, why: r.why, bins: r.bins_ctx + r.bins_bypass + r.bins_term, num_ctb: r.num_ctb,
      rec_bytes: r.rec_bytes, pic: `${r.pic_w}x${r.pic_h}`, poc: r.poc, slice_types: r.slice_types,
      stack_low: r.jobs[0].stack_low, out_sha256: x.outHash, functions: r.functions };
  }
  return jobs;
}

const fmt = (v) => v.toLocaleString('en-US');
const ms = (c) => (c / 3.2e6).toFixed(1);
const typeOf = (st) => (st & 1 ? 'B' : st & 2 ? 'P' : 'I');

function printJobs(jobs, label) {
  console.log(`${label}:`);
  console.log('  job                         picture   type  CTBs     bins        cycles   ms@3.2GHz  cyc/bin  outputs');
  let total = 0;
  for (const [n, j] of Object.entries(jobs)) {
    if (j.cycles === undefined) { console.log(`  ${n.padEnd(26)} ${j.why}`); continue; }
    total += j.cycles;
    console.log(`  ${n.padEnd(26)} ${j.pic.padStart(9)}  ${typeOf(j.slice_types).padStart(3)} ${String(j.num_ctb).padStart(6)} ` +
      `${fmt(j.bins).padStart(10)} ${fmt(j.cycles).padStart(14)} ${ms(j.cycles).padStart(9)} ${(j.cycles / j.bins).toFixed(0).padStart(8)}  ` +
      `${j.equal ? 'equal' : `DIFFER: ${j.why}`}`);
  }
  console.log(`  total ${fmt(total)} cycles (${ms(total)} ms at 3.2 GHz)`);
  return total;
}

// ---- commands ------------------------------------------------------------------------------------------------------
function cmdDump() {
  const sim = buildSim();
  fs.mkdirSync(jobsDir, { recursive: true });
  for (const s of JOBSET) {
    const f = path.join(streams, `${s}.hevc`);
    if (!fs.existsSync(f)) die(`no stream ${f}`);
    let out;
    try {
      out = sh(sim, ['-n', String(Math.max(...PICS) + 1), '-dump', jobsDir, '-dump-at', PICS.join(','), f], { stdio: 'pipe' });
    } catch (e) {
      die(`${s}: the simulation failed: ${(e.stdout || '').toString().slice(-600)} ${(e.stderr || '').toString().slice(-600)}`);
    }
    const line = out.split('\n').find((l) => l.startsWith('SIMRESULT')) || '';
    if (!/status=OK/.test(line)) die(`${s}: ${line}`);
    for (const p of PICS) {
      const d = path.join(jobsDir, `${s}_${p}.hejd`);
      if (!fs.existsSync(d)) die(`${s}: picture ${p} was not dumped`);
      const b = fs.readFileSync(d);
      const nj = b.readUInt32LE(8);
      if (nj !== 1) die(`${s}_${p}: ${nj} slice segments (the job set takes pictures of one slice segment)`);
    }
    console.log(`${s}: pictures ${PICS.join(', ')} dumped (${line.replace(/^SIMRESULT /, '').slice(0, 120)})`);
  }
  console.log('JOB SET DUMPED');
}

async function cmdBaseline() {
  if (!fs.existsSync(baseElf)) die(`no baseline ELF ${baseElf}`);
  if (textHash(baseElf) !== textHash(baseElfG)) die('the baseline -g ELF has other code than the baseline ELF');
  const res = await runAll(baseElf, 'baseline');
  const jobs = summarize(res);
  const total = printJobs(jobs, `baseline (leaf 1.3.1's program, ${path.relative(process.cwd(), baseElf)})`);
  if (!Object.values(jobs).every((j) => j.equal)) die('BASELINE: outputs differ from the Mac model');
  const bySource = sourceTable(baseElfG, res);
  fs.writeFileSync(baseJson, JSON.stringify({ elf: path.relative(hevc, baseElf), text_sha256: textHash(baseElf),
    when: new Date().toISOString(), total, jobs, by_source: bySource }, null, 1));
  console.log(`BASELINE RECORDED ${fmt(total)} cycles -> ${path.relative(process.cwd(), baseJson)}`);
}

async function cmdMeasure() {
  const { elf, elfg } = buildCurrent();
  const res = await runAll(elf, 'current');
  const jobs = summarize(res);
  const total = printJobs(jobs, 'current program');
  const bySource = sourceTable(elfg, res);
  fs.writeFileSync(path.join(build, 'measure.json'), JSON.stringify({ elf: path.relative(hevc, elf), text_sha256: textHash(elf),
    when: new Date().toISOString(), total, jobs, by_source: bySource }, null, 1));
  return { jobs, total, bySource };
}

// the current program against a recorded baseline (baseline.json of leaf 1.3.1, or baseline-r2.json of leaf 1.3.3):
// the job set by source function, per job and in total; with outputs, every job's outputs must also equal the
// baseline program's byte for byte (SHA-256 of spuemu's --out)
async function compareWith(bf, label, goal, okLine, outputs) {
  if (!fs.existsSync(bf)) die(`no baseline ${path.relative(process.cwd(), bf)}`);
  const base = JSON.parse(fs.readFileSync(bf, 'utf8'));
  const { jobs, bySource } = await cmdMeasure();
  // the job set by source function (inlined code where it came from) before / after: the shares that guide the work
  if (base.by_source && bySource) {
    const b = base.by_source.functions, a = bySource.functions;
    const tb = Object.values(b).reduce((x, v) => x + v[0], 0), ta = Object.values(a).reduce((x, v) => x + v[0], 0);
    const keys = [...new Set([...Object.keys(b), ...Object.keys(a)])]
      .sort((p, q) => Math.max(b[q]?.[0] || 0, a[q]?.[0] || 0) - Math.max(b[p]?.[0] || 0, a[p]?.[0] || 0));
    console.log(`\nthe job set by source function, cycles before (${label}) / after (share of the total):`);
    for (const k of keys.slice(0, 32)) {
      const x = b[k]?.[0] || 0, y = a[k]?.[0] || 0;
      console.log(`  ${k.slice(0, 34).padEnd(34)} ${fmt(x).padStart(14)} ${(x / tb * 100).toFixed(1).padStart(5)} %  ->` +
        ` ${fmt(y).padStart(14)} ${(y / ta * 100).toFixed(1).padStart(5)} %`);
    }
    const rest = keys.slice(32), rx = rest.reduce((t, k) => t + (b[k]?.[0] || 0), 0), ry = rest.reduce((t, k) => t + (a[k]?.[0] || 0), 0);
    console.log(`  ${`(${rest.length} more)`.padEnd(34)} ${fmt(rx).padStart(14)} ${(rx / tb * 100).toFixed(1).padStart(5)} %  ->` +
      ` ${fmt(ry).padStart(14)} ${(ry / ta * 100).toFixed(1).padStart(5)} %`);
  }
  console.log(`\nper job, cycles before (${label}) / after:`);
  let tb = 0, ta = 0, allEqual = true;
  for (const n of jobNames()) {
    const b = base.jobs[n], a = jobs[n];
    if (!b || b.cycles === undefined) die(`baseline has no job ${n}`);
    tb += b.cycles;
    const same = !outputs || (b.out_sha256 && a && a.out_sha256 === b.out_sha256);
    if (!a || a.cycles === undefined || !a.equal || !same) {
      allEqual = false;
      console.log(`  ${n.padEnd(26)} ${fmt(b.cycles).padStart(14)} -> ${a && a.cycles !== undefined ? fmt(a.cycles) : '-'}  OUTPUTS DIFFER: ` +
        `${a && !a.equal ? a.why : a ? `not ${label}'s (${(a.out_sha256 || '-').slice(0, 16)} / ${(b.out_sha256 || '-').slice(0, 16)})` : 'not run'}`);
      if (a && a.cycles !== undefined) ta += a.cycles;
      continue;
    }
    ta += a.cycles;
    console.log(`  ${n.padEnd(26)} ${fmt(b.cycles).padStart(14)} -> ${fmt(a.cycles).padStart(14)}  ${((1 - a.cycles / b.cycles) * 100).toFixed(1).padStart(5)} % fewer  ` +
      `(${(b.cycles / b.bins).toFixed(0)} -> ${(a.cycles / a.bins).toFixed(0)} cycles/bin)  outputs equal${outputs ? ` (Mac model, ${label})` : ''}`);
  }
  const red = 1 - ta / tb;
  console.log(`  total ${fmt(tb)} -> ${fmt(ta)} cycles: ${(red * 100).toFixed(1)} % fewer (goal: ${goal * 100} %), ` +
    `${allEqual ? `every job's outputs equal the Mac model's${outputs ? ` and ${label}'s` : ''}` : 'NOT every job equal'}`);
  if (allEqual && red >= goal) console.log(okLine);
  else process.exit(1);
}

async function cmdCompare() {
  await compareWith(baseJson, 'leaf 1.3.1', GOAL, 'ENTROPY EMU FASTER', false);
}

// the round-2 baseline: leaf 1.3.3's program on the job set, its outputs kept
async function cmdBaselineR2() {
  if (!fs.existsSync(r2Elf)) die(`no round-2 baseline ELF ${r2Elf}`);
  if (textHash(r2Elf) !== textHash(r2ElfG)) die('the round-2 baseline -g1 ELF has other code than its ELF');
  const res = await runAll(r2Elf, 'baseline-r2');
  const jobs = summarize(res);
  const total = printJobs(jobs, `round-2 baseline (leaf 1.3.3's program, ${path.relative(process.cwd(), r2Elf)})`);
  if (!Object.values(jobs).every((j) => j.equal && j.out_sha256)) die('BASELINE R2: outputs differ from the Mac model');
  const outDir = path.join(r2Dir, 'out');
  fs.mkdirSync(outDir, { recursive: true });
  for (const n of jobNames()) fs.copyFileSync(res.get(n).outFile, path.join(outDir, `${n}.out`));
  const bySource = sourceTable(r2ElfG, res);
  fs.writeFileSync(r2Json, JSON.stringify({ elf: path.relative(hevc, r2Elf), text_sha256: textHash(r2Elf),
    when: new Date().toISOString(), total, jobs, by_source: bySource }, null, 1));
  console.log(`BASELINE R2 RECORDED ${fmt(total)} cycles -> ${path.relative(process.cwd(), r2Json)}`);
}

async function cmdCompareR2() {
  await compareWith(r2Json, 'leaf 1.3.3', GOAL_R2, 'ENTROPY EMU FASTER R2', true);
}

// ---- per-function tables --------------------------------------------------------------------------------------------
// the profile's addresses to their source functions (innermost inlined function) and lines
function sourceTable(elfg, res) {
  const prof = new Map();                      // addr -> [cycles, count, pen, stall]
  for (const [, x] of res) {
    if (!x.prof || !fs.existsSync(x.prof)) continue;
    for (const l of fs.readFileSync(x.prof, 'utf8').split('\n')) {
      if (!l) continue;
      const [a, c, n, p, s] = l.split(' ');
      const e = prof.get(a) || [0, 0, 0, 0];
      e[0] += Number(c); e[1] += Number(n); e[2] += Number(p); e[3] += Number(s);
      prof.set(a, e);
    }
  }
  const addrs = [...prof.keys()];
  const fn = new Map(), line = new Map();
  for (let i = 0; i < addrs.length; i += 2000) {
    const chunk = addrs.slice(i, i + 2000);
    const out = sh('spu-addr2line', ['-f', '-i', '-a', '-e', elfg, ...chunk.map((a) => `0x${a}`)]).split('\n');
    let cur = null, first = true;
    for (let k = 0; k < out.length; k++) {
      const l = out[k];
      if (/^0x[0-9a-f]+$/.test(l)) { cur = parseInt(l, 16).toString(16); first = true; continue; }
      if (cur === null || !l) continue;
      const loc = out[++k] || '';
      if (first) { fn.set(cur, l); line.set(cur, `${l} ${path.basename(loc.split(' ')[0])}`); first = false; }
    }
  }
  const byFn = {}, byLine = {};
  for (const [a, e] of prof) {
    const f = fn.get(a) || '?', ln = line.get(a) || '?';
    const x = byFn[f] || (byFn[f] = [0, 0, 0, 0]);
    const y = byLine[ln] || (byLine[ln] = [0, 0, 0, 0]);
    for (let i = 0; i < 4; i++) { x[i] += e[i]; y[i] += e[i]; }
  }
  const top = Object.entries(byLine).sort((p, q) => q[1][0] - p[1][0]).slice(0, 60);
  return { functions: byFn, lines: Object.fromEntries(top) };
}

function printTable(title, rows, total, n = 40) {
  console.log(`${title}:`);
  console.log('  function                                   cycles   share   instructions   penalties      stalls       calls');
  for (const [k, v] of rows.slice(0, n))
    console.log(`  ${k.slice(0, 38).padEnd(38)} ${fmt(v[0]).padStart(14)} ${(v[0] / total * 100).toFixed(1).padStart(6)} % ${fmt(v[1]).padStart(14)} ` +
      `${fmt(v[2]).padStart(11)} ${fmt(v[3]).padStart(11)} ${v[4] !== undefined ? fmt(v[4]).padStart(11) : ''}`);
}

function cmdTable(which, job) {
  const f = which === 'baseline' ? baseJson : which === 'r2' ? r2Json : path.join(build, 'measure.json');
  if (!fs.existsSync(f)) die(`no ${f}`);
  const m = JSON.parse(fs.readFileSync(f, 'utf8'));
  const names = job ? [job] : Object.keys(m.jobs);
  const sym = {};
  let total = 0;
  for (const n of names) {
    const j = m.jobs[n];
    if (!j) die(`no job ${n}`);
    total += j.cycles;
    for (const [k, v] of Object.entries(j.functions || {})) {
      const x = sym[k] || (sym[k] = [0, 0, 0, 0, 0]);
      for (let i = 0; i < 5; i++) x[i] += v[i];
    }
  }
  console.log(`${which === 'baseline' ? 'baseline (leaf 1.3.1)' : which === 'r2' ? 'round-2 baseline (leaf 1.3.3)' : 'current program'}, ` +
    `${job || 'the job set'}: ${fmt(total)} cycles`);
  printTable('by symbol', Object.entries(sym).sort((a, b) => b[1][0] - a[1][0]), total);
  if (!job && m.by_source) {
    printTable('by source function (inlined code counted where it came from)',
      Object.entries(m.by_source.functions).sort((a, b) => b[1][0] - a[1][0]), total, 50);
    printTable('hottest source lines', Object.entries(m.by_source.lines), total, 40);
  }
}

async function cmdSelftest() {
  // two small pictures of a feature stream (CTB 64, an I and a B picture): both emulators, the same counters
  const sim = buildSim();
  const dir = path.join(build, 'selftest');
  fs.mkdirSync(dir, { recursive: true });
  sh(sim, ['-n', '3', '-dump', dir, '-dump-at', '0,2', path.join(streams, 'f24_tiny.hevc')], { stdio: 'pipe' });
  const bin = buildEmu();
  const { elf: cur } = buildCurrent();
  let ok = true;
  // the baseline (leaf 1.3.1) and the current program: the current one has instructions the baseline has not
  for (const [tag, elf] of [['baseline', baseElf], ['current', cur]]) {
    const { dis, nm } = disFiles(elf);
    for (const p of [0, 2]) {
      const d = path.join(dir, `f24_tiny_${p}.hejd`), jc = path.join(dir, `${tag}-c${p}.json`), jp = path.join(dir, `${tag}-py${p}.json`);
      fs.rmSync(jc, { force: true });
      fs.rmSync(jp, { force: true });
      try { sh(bin, [dis, nm, elf, d, jc], { stdio: 'pipe' }); } catch { /* the JSON says */ }
      try { sh('python3', ['-I', '-B', path.join(emu, 'entemu.py'), elf, d, jp], { stdio: 'pipe' }); } catch { /* the JSON says */ }
      const c = JSON.parse(fs.readFileSync(jc, 'utf8')), y = JSON.parse(fs.readFileSync(jp, 'utf8'));
      const keys = ['cycles', 'instructions', 'dual', 'penalty', 'stall', 'bins_ctx', 'bins_bypass', 'bins_term', 'rec_bytes',
        'gets', 'get_bytes', 'puts', 'put_bytes', 'mfc_bad', 'equal'];
      const diff = keys.filter((k) => c[k] !== y[k]);
      console.log(`${tag} f24_tiny picture ${p}: C ${fmt(c.cycles)} cycles ${fmt(c.instructions)} instructions, Python ${fmt(y.cycles)} / ` +
        `${fmt(y.instructions)} (${y.seconds.toFixed(0)} s); outputs ${c.equal && y.equal ? 'equal the Mac model\'s' : 'DIFFER'}; ` +
        `${diff.length ? `DIFFERENT: ${diff.join(', ')}` : 'every counter equal'}`);
      if (diff.length || !c.equal) ok = false;
    }
  }
  if (!ok) die('EMU SELFTEST FAILED');
  console.log('EMU SELFTEST OK');
}

// the current program on the first pictures of every stream (the SPU's own code - the refill's trampoline, the
// intrinsics - runs only here and on the console; the Mac simulation runs the stand-ins): every output equal
async function cmdVerify(set, npics) {
  const sim = buildSim();
  const { elf } = buildCurrent();
  const dir = path.join(build, 'verify');
  fs.rmSync(dir, { recursive: true, force: true });
  fs.mkdirSync(dir, { recursive: true });
  const rows = fs.readFileSync(path.join(streams, 'streams.tsv'), 'utf8').trim().split('\n').map((l) => l.split('\t'));
  const names = set === 'all' || !set ? rows.filter((r) => ['feat', 'vt', 'real'].includes(r[1])).map((r) => r[0]) : set.split(',');
  const pics = Array.from({ length: npics }, (_, i) => i);
  const dumped = [];
  for (const s of names) {
    try {
      sh(sim, ['-n', String(npics), '-dump', dir, '-dump-at', pics.join(','), path.join(streams, `${s}.hevc`)], { stdio: 'pipe' });
    } catch (e) {
      die(`${s}: the simulation failed: ${(e.stdout || '').toString().slice(-400)}`);
    }
    for (const p of pics) if (fs.existsSync(path.join(dir, `${s}_${p}.hejd`))) dumped.push(`${s}_${p}`);
  }
  const res = await runAll(elf, 'verify', dumped, dir, false);
  let ok = 0, jobs = 0;
  const bad = [];
  for (const n of dumped) {
    const x = res.get(n);
    if (x && x.r && x.r.equal && x.code === 0) { ok++; jobs += x.r.jobs.length; } else bad.push(`${n}: ${x ? (x.r ? x.r.why : x.err || x.out) : 'not run'}`);
  }
  console.log(`${names.length} streams, ${dumped.length} pictures (${jobs} jobs) of the current ELF in the emulator`);
  if (bad.length) { for (const b of bad.slice(0, 30)) console.log(`DIFFER ${b}`); die(`${ok}/${dumped.length} equal`); }
  console.log(`EMU VERIFY OK ${ok}/${dumped.length}`);
}

const [cmd, ...rest] = process.argv.slice(2);
if (cmd === 'dump') cmdDump();
else if (cmd === 'baseline') await cmdBaseline();
else if (cmd === 'measure') { const { jobs } = await cmdMeasure(); if (!Object.values(jobs).every((j) => j.equal)) process.exit(1); }
else if (cmd === 'compare') await cmdCompare();
else if (cmd === 'baseline-r2') await cmdBaselineR2();
else if (cmd === 'compare-r2') await cmdCompareR2();
else if (cmd === 'table') cmdTable(rest[0] || 'current', rest[1]);
else if (cmd === 'selftest') await cmdSelftest();
else if (cmd === 'verify') await cmdVerify(rest[0], Number(rest[1] || 4));
else {
  console.log('usage: emu_entropy.mjs dump | baseline | measure | compare | baseline-r2 | compare-r2 | ' +
    'table [baseline|r2|current] [JOB] | selftest | verify [all|NAMES] [PICTURES]');
  process.exit(2);
}
