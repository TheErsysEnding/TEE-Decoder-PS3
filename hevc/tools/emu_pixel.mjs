#!/usr/bin/env node
// emu_pixel.mjs - the SPU pixel program (hevc/ps3/spu_pixel) in TEE VP9's SPU timing model: its cycles per picture.
//
//   table [-j N] [--elf ELF] [--streams a,b,..]
//          for each stream of the table (costa_1080p60_20M, blizzard_1440p60_15M, london_4k30_50M, costa_4k60_30M in
//          ~/Library/Caches/tee-hevc-streams) two pictures: I = decode index 0, P/B = the first decode index >= 1 with
//          B slices (else the first with P slices; hevc/mac/hevcdec-full -v's PIC lines); each picture's job dumped by
//          the Mac simulation (hevc/mac/spu_pixel_sim.c -dump) and run in the emulator
//          (hevc/ps3/spu_pixel/emu/pxemu.py), whose picture must equal the Mac model's bit for bit. Prints the table
//          (markdown), writes it to hevc/results/pixel-emu-<date>.md and every job's JSON to
//          hevc/results/pixel-emu/<stream>_<decode#>.json; the last line "PIXEL EMU TABLE" (exit 0) only when every
//          job reproduced its picture.
//   job STREAM DECODE# [--elf ELF] [--dma-at-wait | --check-dma]
//          one job (diagnostics): its numbers and its functions. --dma-at-wait: every DMA's data move at its tag
//          wait (the Mac simulation's stand-in MFC) instead of at the issue (the emulator's default: a program whose
//          picture differs between the two reads a buffer it has asked a GET for before waiting for it);
//          --check-dma: the same, and every local store load / store of a GET in flight is reported (where, which
//          GET). Both also for table (a cache of their own).
//   feat [-j N] [--elf ELF]
//          every feature stream (streams.tsv's feat and vt rows, as check_spu_pixel.mjs sim feat: f01 .. f30_vt): its
//          I picture (decode index 0) and its first P / B picture (the first decode index >= 1 with P or B slices; an
//          intra-only stream: its second picture), and its first B picture when that is another one, each job run in
//          the emulator against the Mac model's picture.
//          Writes hevc/results/pixel-emu-feat-<date>.md; the last line "PIXEL EMU FEATURES EQUAL n/n" (exit 0) only
//          when every job reproduced its picture (and its result status is OK).
//   stubtest
//          the Mac stand-in's SPU intrinsics (hevc/mac/spu_stub/simd/spu_intrinsics.h) against the SPU's:
//          hevc/ps3/spu_pixel/stubtest/stubtest.c built for the SPU (spu-gcc -O2, run in the emulator by stubrun.py)
//          and for the Mac (clang with the stand-in), every result quadword compared, per group of the test (an
//          intrinsic with one operand type: random and edge operands, every shift count -80 .. 80, every shuffle
//          pattern byte). The last line "STUB INTRINSICS EQUAL n/n groups (m results)" (exit 0) only when all are equal.
//          (What the stand-in cannot model - a plain vector or scalar dereference at an address the SPU would round
//          down - the simulations catch with clang's alignment sanitizer.)
//   selftest
//          the emulator itself: every instruction it compiles against TEE's spusim on random data (pxtest.py sem); two
//          jobs of f24_tiny (I, B) in TEE's Python model too (pxref.py), with equal cycles, instructions, dual issues,
//          penalties, stalls and cycles per function (pxtest.py job); f02_intra 0, f05_b 0 and 3 bit for bit.
//          Last line "PIXEL EMU SELFTEST OK".
//
// The program: built from the current sources with its own Makefile in a tree of links to the repository
// (~/Library/Caches/tee-hevc-pixel-emu/tree: nothing is written into the repository but the results), or --elf ELF.
// Cached (~/Library/Caches/tee-hevc-pixel-emu): the Mac simulation and hevcdec-full by a hash of their sources, the
// picture types by stream, the dumps by the simulation's sources (older dumps removed: a 4K dump is ~100 MB), every
// job's result by the ELF's sha1, the emulator's sources and the dump's content - a re-run with an unchanged ELF
// and unchanged dumps only reads the results. -j N: N jobs at a time (default: CPUs / 2), the largest first.
//
// The model (pxemu.py, TEE VP9's spusim.py / p1emu.py): in-order issue, dual issue of an even-pipe instruction at
// 0 mod 8 and the odd-pipe one after it, latencies, static branch hints, 18 cycles a mispredicted branch. Not
// modelled: DMA timing (every DMA completes when issued), instruction fetch, the MFC queue. 3.2 GHz.
import { execFileSync, spawn, spawnSync } from 'node:child_process';
import crypto from 'node:crypto';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const here = path.dirname(fileURLToPath(import.meta.url));
const hevc = path.join(here, '..');
const emuDir = path.join(hevc, 'ps3', 'spu_pixel', 'emu');
const cache = process.env.PIXEL_EMU_CACHE || path.join(os.homedir(), 'Library/Caches/tee-hevc-pixel-emu');
const streams = process.env.HEVC_STREAMS || path.join(os.homedir(), 'Library/Caches/tee-hevc-streams');
const ps3dev = path.join(os.homedir(), 'ps3dev');
const env = { ...process.env, PS3DEV: ps3dev, PSL1GHT: ps3dev,
  PATH: `${ps3dev}/bin:${ps3dev}/ppu/bin:${ps3dev}/spu/bin:${process.env.PATH}` };

export const TABLE = ['costa_1080p60_20M', 'blizzard_1440p60_15M', 'london_4k30_50M', 'costa_4k60_30M'];
const GHZ = 3.2;
// (the alignment sanitizer as in check_spu_pixel.mjs: a vector or scalar access the SPU would make at the aligned
// address below stops the simulation)
const SIM_CF = ['-std=gnu99', '-O2', '-g', '-Wall', '-Wextra', '-Werror', '-fsanitize=alignment',
  '-fno-sanitize-recover=alignment'];
const SIM_COMMON = ['hevc_bits', 'hevc_ps', 'hevc_sh', 'hevc_sei', 'hevc_dpb', 'hevc_dec', 'md5', 'hevc_cabac',
  'hevc_ctu', 'hevc_mv', 'hevc_recon', 'hevc_intra', 'hevc_tr', 'hevc_inter', 'hevc_bs', 'hevc_dbk', 'hevc_sao',
  'hevc_avail'];

function sh(cmd, args, opts = {}) {
  return execFileSync(cmd, args, { env, encoding: 'utf8', maxBuffer: 512 * 1024 * 1024, ...opts });
}

function die(msg) {
  console.log(msg);
  process.exit(1);
}

const sha1 = (b) => crypto.createHash('sha1').update(b).digest('hex');

function listFiles(dir, skip = []) {
  const out = [];
  if (!fs.existsSync(dir)) return out;
  for (const e of fs.readdirSync(dir, { withFileTypes: true }).sort((a, b) => (a.name < b.name ? -1 : 1))) {
    if (skip.includes(e.name) || e.name.startsWith('.')) continue;
    const p = path.join(dir, e.name);
    if (e.isDirectory()) out.push(...listFiles(p, skip));
    else if (e.isFile()) out.push(p);
  }
  return out;
}

function hashFiles(files, extra = '') {
  const h = crypto.createHash('sha1');
  h.update(extra);
  for (const f of files) {
    h.update(path.relative(hevc, f));
    h.update('\0');
    h.update(fs.readFileSync(f));
  }
  return h.digest('hex');
}

function fileSha1(f) {
  const h = crypto.createHash('sha1');
  const fd = fs.openSync(f, 'r');
  const buf = Buffer.alloc(8 << 20);
  for (;;) {
    const n = fs.readSync(fd, buf, 0, buf.length, null);
    if (n <= 0) break;
    h.update(buf.subarray(0, n));
  }
  fs.closeSync(fd);
  return h.digest('hex');
}

const fmt = (v) => Math.round(v).toLocaleString('en-US');
const pct = (a, b) => (b ? (100 * a / b).toFixed(1) : '0.0');

// ---- builds -----------------------------------------------------------------------------------------------------
// a directory of links: every entry of src but those in skip (made real directories by the caller)
function linkDir(src, dst, skip) {
  fs.mkdirSync(dst, { recursive: true });
  const want = new Set();
  for (const e of fs.readdirSync(src)) {
    if (skip.includes(e)) continue;
    want.add(e);
    const d = path.join(dst, e), t = path.join(src, e);
    let ok = false;
    try { ok = fs.readlinkSync(d) === t; } catch { ok = false; }
    if (!ok) {
      fs.rmSync(d, { recursive: true, force: true });
      fs.symlinkSync(t, d);
    }
  }
  for (const e of fs.readdirSync(dst)) {
    const d = path.join(dst, e);
    if (!want.has(e) && fs.lstatSync(d).isSymbolicLink()) fs.unlinkSync(d);
  }
}

// the program as its Makefile builds it (hevc/ps3/spu_pixel/Makefile: spu-gcc 9.5 -O2, the link), in the tree
function buildElf() {
  const tree = path.join(cache, 'tree');
  linkDir(hevc, path.join(tree, 'hevc'), ['ps3']);
  linkDir(path.join(hevc, 'ps3'), path.join(tree, 'hevc', 'ps3'), ['spu_pixel']);
  linkDir(path.join(hevc, 'ps3', 'spu_pixel'), path.join(tree, 'hevc', 'ps3', 'spu_pixel'), ['build', 'emu']);
  const dir = path.join(tree, 'hevc', 'ps3', 'spu_pixel');
  try {
    sh('make', ['-s', '-C', dir, `BINDIR=${path.join(tree, 'bin')}`], { stdio: 'pipe' });
  } catch (e) {
    die(`build of the SPU pixel program failed:\n${(e.stderr || e.stdout || '').toString().slice(0, 4000)}`);
  }
  return path.join(dir, 'build', 'tee-hevc-spu-pixel.elf');
}

// an ELF into the cache by its sha1, with its disassembly and symbols
function stageElf(elf) {
  if (!fs.existsSync(elf)) die(`no ELF ${elf}`);
  const sha = fileSha1(elf);
  const dir = path.join(cache, 'elf');
  fs.mkdirSync(dir, { recursive: true });
  const dst = path.join(dir, `${sha}.elf`);
  if (!fs.existsSync(dst)) fs.copyFileSync(elf, dst);
  const dis = path.join(dir, `${sha}.dis`), nm = path.join(dir, `${sha}.nm`);
  if (!fs.existsSync(dis)) fs.writeFileSync(dis, sh('spu-objdump', ['-d', dst]));
  if (!fs.existsSync(nm)) fs.writeFileSync(nm, sh('spu-nm', ['-S', dst]));
  const t = path.join(dir, `${sha}.text`);
  if (!fs.existsSync(t)) sh('spu-objcopy', ['-O', 'binary', '-j', '.text', dst, t]);
  return { elf: dst, sha, dis, nm, text: sha1(fs.readFileSync(t)), src: elf };
}

// the Mac simulation (the two clang commands of the iteration helper: px_program.o with the stand-in SPU headers,
// then the simulation), by a hash of every source it can read
function buildSim() {
  const files = [path.join(hevc, 'mac', 'spu_pixel_sim.c'), ...listFiles(path.join(hevc, 'mac', 'spu_stub'), ['build']),
    ...listFiles(path.join(hevc, 'common')), ...listFiles(path.join(hevc, 'ps3', 'spu_pixel', 'source')),
    ...listFiles(path.join(hevc, 'ps3', 'source')).filter((f) => f.endsWith('.h'))];
  const key = hashFiles(files, `${SIM_CF.join(' ')} ${SIM_COMMON.join(' ')}`).slice(0, 16);
  const dir = path.join(cache, 'sim', key);
  const bin = path.join(dir, 'spu_pixel_sim');
  if (fs.existsSync(bin)) return { bin, key };
  const tmp = path.join(cache, 'sim', `tmp-${process.pid}`);
  fs.mkdirSync(tmp, { recursive: true });
  try {
    sh('clang', [...SIM_CF, '-Wno-unused-parameter', '-DPX_DEBUG', '-include', 'stdio.h', '-Imac/spu_stub/simd',
      '-Imac/spu_stub', '-Ips3/spu_pixel/source', '-Ips3/source', '-Icommon', '-c', 'mac/spu_stub/px_program.c', '-o',
      path.join(tmp, 'px_program.o')], { cwd: hevc, stdio: 'pipe' });
    sh('clang', [...SIM_CF, '-Icommon', '-Imac', '-Ips3/source', '-o', path.join(tmp, 'spu_pixel_sim'),
      'mac/spu_pixel_sim.c', path.join(tmp, 'px_program.o'), ...SIM_COMMON.map((n) => `common/${n}.c`)],
    { cwd: hevc, stdio: 'pipe' });
  } catch (e) {
    fs.rmSync(tmp, { recursive: true, force: true });
    die(`build of spu_pixel_sim failed:\n${(e.stderr || e.stdout || '').toString().slice(0, 4000)}`);
  }
  fs.mkdirSync(dir, { recursive: true });
  fs.renameSync(path.join(tmp, 'spu_pixel_sim'), bin);
  fs.rmSync(tmp, { recursive: true, force: true });
  return { bin, key };
}

// hevcdec-full: hevc/mac/Makefile's command (make -n: nothing written there), its output into the cache
function buildDec() {
  const mac = path.join(hevc, 'mac');
  const cmd = sh('make', ['-s', '-n', '-B', '-C', mac, 'hevcdec-full']).trim().split('\n').pop().split(/\s+/);
  const files = [path.join(mac, 'hevcdec.c'), ...listFiles(path.join(hevc, 'common'))];
  const key = hashFiles(files, cmd.join(' ')).slice(0, 16);
  const bin = path.join(cache, 'hevcdec', key, 'hevcdec-full');
  if (fs.existsSync(bin)) return bin;
  const args = cmd.slice(1);
  const k = args.indexOf('-o');
  if (k < 0 || args[k + 1] !== 'hevcdec-full') die(`hevc/mac/Makefile: unexpected hevcdec-full command: ${cmd.join(' ')}`);
  fs.mkdirSync(path.dirname(bin), { recursive: true });
  args[k + 1] = `${bin}.tmp`;
  try {
    sh(cmd[0], args, { cwd: mac, stdio: 'pipe' });
  } catch (e) {
    die(`build of hevcdec-full failed:\n${(e.stderr || e.stdout || '').toString().slice(0, 4000)}`);
  }
  fs.renameSync(`${bin}.tmp`, bin);
  return bin;
}

// ---- the pictures -------------------------------------------------------------------------------------------------
// I = decode index 0; P/B = the first decode index >= 1 whose picture has B slices, else the first with P slices
function pictureTypes(dec, stream) {
  const f = path.join(streams, `${stream}.hevc`);
  if (!fs.existsSync(f)) die(`no stream ${f}`);
  const st = fs.statSync(f);
  const cf = path.join(cache, 'types', `${stream}-${st.size}-${Math.round(st.mtimeMs)}.json`);
  if (fs.existsSync(cf)) return Promise.resolve(JSON.parse(fs.readFileSync(cf, 'utf8')));
  return new Promise((resolve) => {
    const p = spawn(dec, ['-v', f], { stdio: ['ignore', 'ignore', 'pipe'] });
    const pics = [];
    let buf = '', found = null;
    p.stderr.on('data', (d) => {
      buf += d;
      let i;
      while ((i = buf.indexOf('\n')) >= 0) {
        const l = buf.slice(0, i);
        buf = buf.slice(i + 1);
        const m = /^PIC (\d+) poc=(-?\d+) .*?types=(\S+)/.exec(l);
        if (!m || found) continue;
        const pic = { index: Number(m[1]), poc: Number(m[2]), types: m[3] };
        pics.push(pic);
        if (pic.index >= 1 && pic.types.includes('B')) {
          found = pic;
          p.kill('SIGTERM');
        }
      }
    });
    p.on('close', () => {
      const i = pics.find((x) => x.index === 0);
      const pb = found || pics.find((x) => x.index >= 1 && x.types.includes('P'));
      if (!i || !pb) die(`${stream}: no picture 0 or no P / B picture (hevcdec-full -v)`);
      const r = { stream, pics: [{ ...i, kind: 'I' }, { ...pb, kind: pb.types.includes('B') ? 'B' : 'P' }] };
      fs.mkdirSync(path.dirname(cf), { recursive: true });
      fs.writeFileSync(cf, JSON.stringify(r));
      resolve(r);
    });
  });
}

// the jobs of decode indices idx of a stream, dumped by the simulation (DIR/job<N>.bin, .mem, .out)
function dumpJobs(sim, stream, idx) {
  const dir = path.join(cache, 'dumps', sim.key, stream);
  const want = idx.filter((n) => !['bin', 'mem', 'out'].every((x) => fs.existsSync(path.join(dir, `job${n}.${x}`))));
  if (want.length) {
    fs.mkdirSync(dir, { recursive: true });
    let out;
    try {
      out = sh(sim.bin, ['-n', String(Math.max(...want) + 1), '-dump', dir, '-dumpat', want.join(','),
        path.join(streams, `${stream}.hevc`)], { stdio: 'pipe' });
    } catch (e) {
      die(`${stream}: the simulation failed: ${(e.stdout || '').toString().slice(-800)} ${(e.stderr || '').toString().slice(-800)}`);
    }
    const line = out.split('\n').find((l) => l.startsWith('SIMRESULT')) || '';
    if (!/status=OK/.test(line)) die(`${stream}: ${line}`);
    fs.writeFileSync(path.join(dir, 'SIMRESULT'), line);
  }
  // the dumps of older simulations: away but the newest other one (4K dumps are ~100 MB each)
  const root = path.join(cache, 'dumps');
  const old = fs.readdirSync(root).filter((k) => k !== sim.key)
    .map((k) => ({ k, t: fs.statSync(path.join(root, k)).mtimeMs })).sort((a, b) => b.t - a.t);
  for (const { k } of old.slice(1)) fs.rmSync(path.join(root, k), { recursive: true, force: true });
  return dir;
}

// the emulator's code (comment lines left out: a comment does not change a result)
function emuHash() {
  const h = crypto.createHash('sha1');
  for (const f of ['pxemu.py', 'pxjob.py', 'spusim.py', 'p1emu.py']) {
    h.update(f);
    for (const l of fs.readFileSync(path.join(emuDir, f), 'utf8').split('\n')) if (!/^\s*#/.test(l)) h.update(`${l}\n`);
  }
  return h.digest('hex').slice(0, 16);
}

// ---- the emulator runs ------------------------------------------------------------------------------------------
function runJobs(e, jobs, nproc, mode) {
  const eh = emuHash();
  const resDir = path.join(cache, 'results');
  fs.mkdirSync(resDir, { recursive: true });
  for (const j of jobs) {
    const dh = ['bin', 'out', 'mem'].map((x) => fileSha1(path.join(j.dir, `job${j.index}.${x}`))).join('');
    j.key = sha1(`${e.sha} ${eh} ${dh} ${mode.join(' ')}`).slice(0, 20);
    j.json = path.join(resDir, `${j.stream}_${j.index}-${j.key}.json`);
  }
  const todo = jobs.filter((j) => !fs.existsSync(j.json)).sort((a, b) => b.area - a.area);
  const cached = jobs.length - todo.length;
  if (cached) console.log(`(${cached} of ${jobs.length} jobs from the cache: same ELF, emulator and dump)`);
  return new Promise((resolve) => {
    let next = 0, running = 0;
    const t0 = Date.now();
    if (!todo.length) { resolve(); return; }
    const launch = () => {
      while (running < nproc && next < todo.length) {
        const j = todo[next++];
        running++;
        const tmp = `${j.json}.tmp-${process.pid}`;
        const args = ['-I', '-B', path.join(emuDir, 'pxemu.py'), e.elf, j.dir, String(j.index), tmp, '--dis', e.dis,
          '--nm', e.nm, '--quiet', ...mode];
        const t1 = Date.now();
        console.log(`  start ${j.stream} ${j.index} (${j.kind}) ...`);
        const p = spawn('python3', args, { env, stdio: ['ignore', 'pipe', 'pipe'] });
        let err = '';
        p.stdout.on('data', (d) => { err += d; });
        p.stderr.on('data', (d) => { err += d; });
        p.on('close', (code) => {
          let r = null;
          try { r = JSON.parse(fs.readFileSync(tmp, 'utf8')); } catch { r = null; }
          if (r && !r.error) fs.renameSync(tmp, j.json);
          else {
            fs.rmSync(tmp, { force: true });
            j.failed = r && r.error ? r.error : `pxemu exit ${code}: ${err.trim().slice(-1500)}`;
          }
          console.log(`  done  ${j.stream} ${j.index} (${j.kind}): ${r && !r.error ? `${fmt(r.cycles)} cycles, ` +
            `${r.equal ? 'bit-exact' : `DIFFERS (${r.why})`}, ${((Date.now() - t1) / 1000).toFixed(0)} s, ` +
            `${(r.instructions_per_second / 1e6).toFixed(2)} M instructions/s` : `FAILED: ${j.failed}`}`);
          running--;
          if (next >= todo.length && running === 0) {
            console.log(`  (${todo.length} jobs in ${((Date.now() - t0) / 1000).toFixed(0)} s)`);
            resolve();
          } else launch();
        });
      }
    };
    launch();
  });
}

function load(j) {
  if (j.failed || !fs.existsSync(j.json)) return null;
  return JSON.parse(fs.readFileSync(j.json, 'utf8'));
}

// ---- the table ----------------------------------------------------------------------------------------------------
function tableText(e, jobs, nproc, wall, mode) {
  const L = [];
  const w = new Date(), p2 = (v) => String(v).padStart(2, '0');
  L.push(`# SPU pixel program in the SPU emulator - ${w.getFullYear()}-${p2(w.getMonth() + 1)}-${p2(w.getDate())} ` +
    `${p2(w.getHours())}:${p2(w.getMinutes())}`);
  L.push('');
  const built = e.src.startsWith(path.join(cache, 'tree'));
  L.push(`Program: ${built ? 'the current sources of `hevc/ps3/spu_pixel` built by its Makefile (spu-gcc 9.5 -O2)' :
    `\`${e.src}\``}, tee-hevc-spu-pixel.elf sha1 ${e.sha.slice(0, 12)}, .text sha1 ${e.text.slice(0, 12)}; emulated by ` +
    '`hevc/ps3/spu_pixel/emu/pxemu.py` (TEE VP9\'s spusim / p1emu timing model), each job checked against the Mac ' +
    'model\'s picture (`hevc/mac/spu_pixel_sim.c -dump`).');
  L.push('');
  L.push('Assumptions: in-order issue; dual issue of an even-pipe instruction at an address 0 mod 8 with the odd-pipe ' +
    'one after it; latencies FX 2, shifts 4, byte ops 4, multiplies 7, shuffles 4, loads / stores / channels 6; ' +
    'static branch hints (a hint at least 11 cycles before its branch), 18 cycles a mispredicted branch. **No DMA ' +
    'timing** (every DMA completes when issued, no waits), **no instruction fetch stalls**, no MFC queue limits. ' +
    `${GHZ} GHz. Cycles: from the job's mailbox read to the program's next mailbox read (the answer included).` +
    (mode.includes('--dma-at-wait') ? ' **DMA mode --dma-at-wait**: a DMA\'s data move at its tag wait (as the Mac ' +
      'simulation\'s stand-in MFC does), not at its issue.' : ''));
  L.push('');
  L.push('| stream | picture | type | size | cycles | ms @3.2 GHz | cycles / luma sample | instructions | ' +
    'dual-issue | branch penalty | stalls | output |');
  L.push('|---|---|---|---|---:|---:|---:|---:|---:|---:|---:|---|');
  let ok = true;
  const rs = [];
  for (const j of jobs) {
    const r = load(j);
    rs.push(r);
    if (!r) {
      ok = false;
      L.push(`| ${j.stream} | ${j.index} (POC ${j.poc}) | ${j.kind} | | | | | | | | | FAILED: ${j.failed || 'no result'} |`);
      continue;
    }
    if (!r.equal) ok = false;
    L.push(`| ${j.stream} | ${j.index} (POC ${j.poc}) | ${j.kind} | ${r.pic_w}x${r.pic_h} | ${fmt(r.cycles)} | ` +
      `${(r.cycles / (GHZ * 1e6)).toFixed(1)} | ${r.cycles_per_luma_sample.toFixed(0)} | ${fmt(r.instructions)} | ` +
      `${pct(2 * r.dual, r.instructions)} % | ${fmt(r.penalty)} (${pct(r.penalty, r.cycles)} %) | ` +
      `${fmt(r.stall)} (${pct(r.stall, r.cycles)} %) | ${r.equal ? 'bit-exact' : `DIFFERS: ${r.why}`} |`);
  }
  L.push('');
  L.push('dual-issue: the share of instructions that issued in a pair (2 x pairs / instructions); branch penalty and ' +
    'stalls: cycles (share of the job\'s cycles); cycles = instructions - pairs + stalls + branch penalty.');
  // the functions
  const good = jobs.map((j, k) => ({ j, r: rs[k] })).filter((x) => x.r && x.r.equal);
  if (good.length) {
    const tot = {};
    for (const { r } of good) for (const [f, v] of Object.entries(r.functions)) tot[f] = (tot[f] || 0) + v.cycles / r.cycles;
    const top = Object.entries(tot).sort((a, b) => b[1] - a[1]).slice(0, 16).map((x) => x[0]);
    L.push('');
    L.push('Per function (spu-nm symbols, inlined code counted in the function it was inlined into): % of the ' +
      'job\'s cycles (the jobs that reproduced their picture).');
    L.push('');
    L.push(`| function | ${good.map(({ j }) => `${j.stream.replace(/_\d+M$/, '')} ${j.kind}`).join(' | ')} |`);
    L.push(`|---|${good.map(() => '---:').join('|')}|`);
    for (const f of top) {
      L.push(`| ${f} | ${good.map(({ r }) => (r.functions[f] ? pct(r.functions[f].cycles, r.cycles) : '-')).join(' | ')} |`);
    }
    L.push(`| (others) | ${good.map(({ r }) => pct(Object.entries(r.functions).filter(([f]) => !top.includes(f))
      .reduce((s, [, v]) => s + v.cycles, 0), r.cycles)).join(' | ')} |`);
    L.push('');
    L.push('Per function, the largest of each job: cycles, instructions, stalls, branch penalty, calls.');
    for (const { j, r } of good) {
      L.push('');
      L.push(`${j.stream} ${j.index} (${j.kind}): result ticks_total ${fmt(r.result.ticks_total)} (x 40 = ` +
        `${fmt(r.result.ticks_total * 40)} cycles), CTBs ${r.result.ctbs}, CUs ${r.result.cus}, PUs ${r.result.pus}, ` +
        `DMA in ${fmt(r.dma.get_bytes)} B / out ${fmt(r.dma.put_bytes)} B; emulated in ${r.seconds.toFixed(0)} s ` +
        `(${(r.instructions_per_second / 1e6).toFixed(2)} M instructions/s)`);
      L.push('');
      L.push('| function | cycles | % | instructions | stalls | branch penalty | calls |');
      L.push('|---|---:|---:|---:|---:|---:|---:|');
      for (const [f, v] of Object.entries(r.functions).slice(0, 8)) {
        L.push(`| ${f} | ${fmt(v.cycles)} | ${pct(v.cycles, r.cycles)} | ${fmt(v.instructions)} | ${fmt(v.stall)} | ` +
          `${fmt(v.penalty)} | ${fmt(v.calls)} |`);
      }
    }
    const ins = good.reduce((s, { r }) => s + r.instructions, 0), secs = good.reduce((s, { r }) => s + r.seconds, 0);
    L.push('');
    L.push(`Emulator: ${fmt(ins)} instructions in ${secs.toFixed(0)} s of emulation (${(ins / secs / 1e6).toFixed(2)} ` +
      `M instructions/s per process; ${nproc} processes${wall !== null ? `, this run ${wall.toFixed(0)} s` : ''}).`);
  }
  return { text: L.join('\n'), ok };
}

// ---- commands -----------------------------------------------------------------------------------------------------
function parseArgs(a) {
  const o = { j: Math.max(1, Math.floor(os.cpus().length / 2)), elf: null, streams: TABLE, rest: [], mode: [] };
  for (let i = 0; i < a.length; i++) {
    if (a[i] === '-j') o.j = Math.max(1, Number(a[++i]));
    else if (/^-j\d+$/.test(a[i])) o.j = Math.max(1, Number(a[i].slice(2)));
    else if (a[i] === '--elf') o.elf = path.resolve(a[++i]);
    else if (a[i] === '--streams') o.streams = a[++i].split(',');
    else if (a[i] === '--dma-at-wait' || a[i] === '--check-dma') o.mode.push(a[i]);
    else o.rest.push(a[i]);
  }
  return o;
}

function prepare(o) {
  const e = stageElf(o.elf || buildElf());
  console.log(`program: ${o.elf ? o.elf : 'built from the current sources'} (sha1 ${e.sha.slice(0, 12)}, .text ` +
    `${e.text.slice(0, 12)})`);
  return { e, sim: buildSim(), dec: buildDec() };
}

async function cmdTable(o) {
  const t0 = Date.now();
  const { e, sim, dec } = prepare(o);
  const jobs = [];
  for (const s of o.streams) {
    const t = await pictureTypes(dec, s);
    const dir = dumpJobs(sim, s, t.pics.map((p) => p.index));
    console.log(`${s}: I = decode ${t.pics[0].index} (POC ${t.pics[0].poc}, types ${t.pics[0].types}), ` +
      `${t.pics[1].kind} = decode ${t.pics[1].index} (POC ${t.pics[1].poc}, types ${t.pics[1].types})`);
    for (const p of t.pics) {
      const b = fs.readFileSync(path.join(dir, `job${p.index}.bin`));
      const area = b.readUInt16BE(12 + 16) * b.readUInt16BE(12 + 18);
      jobs.push({ stream: s, index: p.index, poc: p.poc, kind: p.kind, dir, area });
    }
  }
  await runJobs(e, jobs, o.j, o.mode);
  const { text, ok } = tableText(e, jobs, o.j, (Date.now() - t0) / 1000, o.mode);
  console.log('');
  console.log(text);
  const res = path.join(hevc, 'results');
  const d = new Date();
  const stamp = `${d.getFullYear()}${String(d.getMonth() + 1).padStart(2, '0')}${String(d.getDate()).padStart(2, '0')}-` +
    `${String(d.getHours()).padStart(2, '0')}${String(d.getMinutes()).padStart(2, '0')}${String(d.getSeconds()).padStart(2, '0')}`;
  const tag = o.mode.length ? `${o.mode.map((m) => m.replace(/^--/, '')).join('-')}-` : '';
  fs.mkdirSync(path.join(res, 'pixel-emu'), { recursive: true });
  fs.writeFileSync(path.join(res, `pixel-emu-${tag}${stamp}.md`), `${text}\n`);
  for (const j of jobs) {
    if (fs.existsSync(j.json) && !j.failed) {
      fs.copyFileSync(j.json, path.join(res, 'pixel-emu', `${j.stream}_${j.index}${tag ? `-${tag.slice(0, -1)}` : ''}.json`));
    }
  }
  console.log('');
  console.log(`(written: hevc/results/pixel-emu-${tag}${stamp}.md, hevc/results/pixel-emu/*${tag ? `-${tag.slice(0, -1)}` : ''}.json)`);
  if (!ok) die('PIXEL EMU TABLE FAILED: not every job reproduced its picture');
  console.log('PIXEL EMU TABLE');
}

async function cmdJob(o) {
  const [stream, idx] = o.rest;
  if (!stream || idx === undefined) die('usage: emu_pixel.mjs job STREAM DECODE#');
  const { e, sim } = prepare(o);
  const dir = dumpJobs(sim, stream, [Number(idx)]);
  const b = fs.readFileSync(path.join(dir, `job${idx}.bin`));
  const j = { stream, index: Number(idx), poc: '?', kind: '?', dir, area: b.readUInt16BE(28) * b.readUInt16BE(30) };
  await runJobs(e, [j], 1, o.mode);
  const r = load(j);
  if (!r) die(`FAILED: ${j.failed}`);
  console.log(`${stream} ${idx}: ${r.pic_w}x${r.pic_h}, ${fmt(r.cycles)} cycles (${(r.cycles / (GHZ * 1e6)).toFixed(2)} ms ` +
    `at ${GHZ} GHz, ${r.cycles_per_luma_sample.toFixed(1)} per luma sample), ${fmt(r.instructions)} instructions, ` +
    `dual-issue ${pct(2 * r.dual, r.instructions)} %, branch penalty ${fmt(r.penalty)} (${pct(r.penalty, r.cycles)} %), ` +
    `stalls ${fmt(r.stall)} (${pct(r.stall, r.cycles)} %); ticks_total ${fmt(r.result.ticks_total)}; ` +
    `${r.equal ? 'bit-exact' : `DIFFERS: ${r.why}`}; ${r.seconds.toFixed(0)} s`);
  console.log('  function                                 cycles      %    instructions        stalls     penalty      calls');
  for (const [f, v] of Object.entries(r.functions).slice(0, 30)) {
    console.log(`  ${f.slice(0, 34).padEnd(34)} ${fmt(v.cycles).padStart(14)} ${pct(v.cycles, r.cycles).padStart(6)} ` +
      `${fmt(v.instructions).padStart(15)} ${fmt(v.stall).padStart(13)} ${fmt(v.penalty).padStart(11)} ${fmt(v.calls).padStart(10)}`);
  }
  for (const h of r.pending_get_accesses || []) {
    console.log(`  ${h.access} at ${h.pc} (${h.function}) x${h.count} of local store ${h.ls}: GET in flight (ls ${h.get_ls}, ` +
      `${h.get_size} bytes from ${h.get_ea}, tag ${h.get_tag}, issued at ${h.get_issued_at} in ${h.get_issued_in})`);
  }
  console.log(`  (${j.json})`);
  if (!r.equal) process.exit(1);
}

function py(args, opts = {}) {
  return spawnSyncText('python3', ['-I', '-B', ...args], opts);
}

function spawnSyncText(cmd, args) {
  try {
    return { code: 0, out: sh(cmd, args, { stdio: 'pipe' }) };
  } catch (e) {
    return { code: e.status ?? 1, out: `${e.stdout || ''}${e.stderr || ''}` };
  }
}

async function cmdSelftest(o) {
  let ok = true;
  const s = py([path.join(emuDir, 'pxtest.py'), 'sem', '300']);
  const last = s.out.trim().split('\n').pop();
  console.log(`instructions against spusim: ${last}`);
  if (!/^SEM OK/.test(last)) { console.log(s.out); ok = false; }
  const { e, sim } = prepare(o);
  const cmp = [['f24_tiny', [0, 3], true], ['f02_intra', [0], false], ['f05_b', [0, 3], false]];
  for (const [stream, idx, ref] of cmp) {
    const dir = dumpJobs(sim, stream, idx);
    for (const n of idx) {
      const a = path.join(cache, `selftest-${stream}_${n}-emu.json`), b = path.join(cache, `selftest-${stream}_${n}-ref.json`);
      const x = py([path.join(emuDir, 'pxemu.py'), e.elf, dir, String(n), a, '--dis', e.dis, '--nm', e.nm]);
      console.log(`  ${x.out.trim()}`);
      if (x.code !== 0) ok = false;
      if (ref) {
        const y = py([path.join(emuDir, 'pxref.py'), e.elf, dir, String(n), b]);
        console.log(`  ${y.out.trim()}`);
        const c = py([path.join(emuDir, 'pxtest.py'), 'job', a, b]);
        const l = c.out.trim().split('\n');
        console.log(`  pxemu against TEE's model: ${l.pop()} (${l.filter((t) => /DIFFERENT|functions/.test(t)).join('; ')})`);
        if (c.code !== 0) ok = false;
      }
    }
  }
  if (!ok) die('PIXEL EMU SELFTEST FAILED');
  console.log('PIXEL EMU SELFTEST OK');
}

// ---- feat: the feature streams -----------------------------------------------------------------------------------
function featStreams() {
  const rows = fs.readFileSync(path.join(streams, 'streams.tsv'), 'utf8').trim().split('\n').map((l) => l.split('\t'));
  return rows.filter((r) => r[1] === 'feat' || r[1] === 'vt').map((r) => r[0]).filter(Boolean);
}

// I = decode index 0; the second: the first decode index >= 1 with P or B slices, else (intra only) decode index 1
function featPictures(dec, stream) {
  const f = path.join(streams, `${stream}.hevc`);
  if (!fs.existsSync(f)) die(`no stream ${f}`);
  const st = fs.statSync(f);
  const cf = path.join(cache, 'types', `feat2-${stream}-${st.size}-${Math.round(st.mtimeMs)}.json`);
  if (fs.existsSync(cf)) return JSON.parse(fs.readFileSync(cf, 'utf8'));
  // (hevcdec-full -v writes its PIC lines to stderr)
  const run = spawnSync(dec, ['-v', f], { env, encoding: 'utf8', maxBuffer: 256 * 1024 * 1024 });
  const text = `${run.stderr || ''}`;
  const pics = [];
  for (const l of text.split('\n')) {
    const m = /^PIC (\d+) poc=(-?\d+) .*?types=(\S+)/.exec(l);
    if (m) pics.push({ index: Number(m[1]), poc: Number(m[2]), types: m[3] });
  }
  const i = pics.find((x) => x.index === 0);
  if (!i) die(`${stream}: no picture 0 (hevcdec-full -v)`);
  const pb = pics.filter((x) => x.index >= 1).sort((a, b) => a.index - b.index)
    .find((x) => x.types.includes('P') || x.types.includes('B')) || pics.find((x) => x.index === 1);
  const out = [{ ...i, kind: 'I' }];
  if (pb) out.push({ ...pb, kind: pb.types.includes('B') ? 'B' : pb.types.includes('P') ? 'P' : 'I' });
  // (and the first B picture where the first inter picture is a P one: bi-prediction on the SPU too)
  const b = pics.filter((x) => x.index >= 1).sort((a, c) => a.index - c.index).find((x) => x.types.includes('B'));
  if (b && pb && b.index !== pb.index) out.push({ ...b, kind: 'B' });
  const r = { stream, pics: out };
  fs.mkdirSync(path.dirname(cf), { recursive: true });
  fs.writeFileSync(cf, JSON.stringify(r));
  return r;
}

async function cmdFeat(o) {
  const t0 = Date.now();
  const { e, sim, dec } = prepare(o);
  const jobs = [];
  for (const s of featStreams()) {
    const t = featPictures(dec, s);
    const dir = dumpJobs(sim, s, t.pics.map((p) => p.index));
    for (const p of t.pics) {
      const b = fs.readFileSync(path.join(dir, `job${p.index}.bin`));
      const area = b.readUInt16BE(12 + 16) * b.readUInt16BE(12 + 18);
      jobs.push({ stream: s, index: p.index, poc: p.poc, kind: p.kind, types: p.types, dir, area,
        ctb: 1 << b.readUInt8(12 + 24) });
    }
  }
  console.log(`${jobs.length} jobs of ${new Set(jobs.map((j) => j.stream)).size} feature streams`);
  await runJobs(e, jobs, o.j, o.mode);
  const L = [];
  const w = new Date(), p2 = (v) => String(v).padStart(2, '0');
  L.push(`# SPU pixel program in the SPU emulator: the feature streams - ${w.getFullYear()}-${p2(w.getMonth() + 1)}-` +
    `${p2(w.getDate())} ${p2(w.getHours())}:${p2(w.getMinutes())}`, '');
  L.push(`Program: tee-hevc-spu-pixel.elf sha1 ${e.sha.slice(0, 12)}, .text sha1 ${e.text.slice(0, 12)}; every job ` +
    'emulated by `hevc/ps3/spu_pixel/emu/pxemu.py` (the SPU\'s instructions and MFC rules) and its picture checked ' +
    'against the Mac model\'s (`hevc/mac/spu_pixel_sim.c -dump`). Cycles as in the table (no DMA timing).', '');
  L.push('| stream | picture | type | size | CtbSizeY | cycles | ms @3.2 GHz | output |');
  L.push('|---|---|---|---|---:|---:|---:|---|');
  let good = 0;
  const bad = [];
  for (const j of jobs) {
    const r = load(j);
    const ok = r && r.equal && r.result && r.result.status === 0;
    if (ok) good++;
    else bad.push(`${j.stream} ${j.index} (${j.kind}): ${r ? (r.equal ? `status ${r.result.status} ${r.result.msg}` : r.why) : j.failed || 'no result'}`);
    L.push(`| ${j.stream} | ${j.index} (POC ${j.poc}) | ${j.kind} | ${r ? `${r.pic_w}x${r.pic_h}` : ''} | ${j.ctb} | ` +
      `${r ? fmt(r.cycles) : ''} | ${r ? (r.cycles / (GHZ * 1e6)).toFixed(2) : ''} | ` +
      `${ok ? 'bit-exact' : `DIFFERS: ${r ? r.why : j.failed}`} |`);
  }
  L.push('', `${good} of ${jobs.length} jobs bit-exact; this run ${((Date.now() - t0) / 1000).toFixed(0)} s, ${o.j} processes.`);
  const text = L.join('\n');
  console.log('');
  console.log(text);
  const res = path.join(hevc, 'results');
  const stamp = `${w.getFullYear()}${p2(w.getMonth() + 1)}${p2(w.getDate())}-${p2(w.getHours())}${p2(w.getMinutes())}` +
    `${p2(w.getSeconds())}`;
  fs.mkdirSync(res, { recursive: true });
  fs.writeFileSync(path.join(res, `pixel-emu-feat-${stamp}.md`), `${text}\n`);
  console.log(`(written: hevc/results/pixel-emu-feat-${stamp}.md)`);
  if (bad.length) {
    for (const b of bad.slice(0, 40)) console.log(`FAIL ${b}`);
    die(`PIXEL EMU FEATURES FAILED: ${bad.length} of ${jobs.length} jobs`);
  }
  console.log(`PIXEL EMU FEATURES EQUAL ${good}/${jobs.length}`);
}

// ---- stubtest: the stand-in's intrinsics against the SPU's ---------------------------------------------------------
function cmdStubtest() {
  const src = path.join(hevc, 'ps3', 'spu_pixel', 'stubtest', 'stubtest.c');
  const dir = path.join(cache, 'stubtest');
  fs.mkdirSync(dir, { recursive: true });
  const elf = path.join(dir, 'stubtest.elf'), mac = path.join(dir, 'stubtest-mac');
  const rm = path.join(dir, 'mac.bin'), rs = path.join(dir, 'spu.bin');
  try {
    sh('spu-gcc', ['-O2', '-std=gnu99', '-Wall', '-Wextra', '-Werror', src, '-o', elf], { stdio: 'pipe' });
  } catch (e) {
    die(`build of the SPU stubtest failed:\n${(e.stderr || e.stdout || '').toString().slice(0, 3000)}`);
  }
  try {
    sh('clang', ['-O2', '-std=gnu99', '-Wall', '-Wextra', '-Werror', `-I${path.join(hevc, 'mac', 'spu_stub', 'simd')}`, src,
      '-o', mac], { stdio: 'pipe' });
  } catch (e) {
    die(`build of the Mac stubtest failed:\n${(e.stderr || e.stdout || '').toString().slice(0, 3000)}`);
  }
  const man = sh(mac, [rm]);
  const groups = [];
  let n = 0;
  for (const l of man.split('\n')) {
    const m = /^GROUP (.+) (\d+) (\d+)$/.exec(l);
    if (m) groups.push({ name: m[1], start: Number(m[2]), count: Number(m[3]) });
    const k = /^RESULTS (\d+)$/.exec(l);
    if (k) n = Number(k[1]);
  }
  if (!n || !groups.length) die(`the Mac stubtest wrote no results:\n${man.slice(0, 2000)}`);
  const run = spawnSync('python3', ['-I', '-B', path.join(hevc, 'ps3', 'spu_pixel', 'stubtest', 'stubrun.py'), elf, rs,
    String(n)], { env, encoding: 'utf8' });
  console.log((run.stdout || '').trim());
  if (run.status !== 0) die(`the SPU stubtest did not run in the emulator: ${(run.stderr || '').trim().slice(-2000)}`);
  const a = fs.readFileSync(rs), b = fs.readFileSync(rm);
  if (a.length !== b.length) die(`results: SPU ${a.length} bytes, Mac ${b.length}`);
  let bad = 0;
  for (const g of groups) {
    let nb = 0, first = -1;
    for (let k = g.start; k < g.start + g.count; k++) {
      if (a.compare(b, 16 * k, 16 * k + 16, 16 * k, 16 * k + 16) !== 0) {
        nb++;
        if (first < 0) first = k;
      }
    }
    if (nb) {
      bad++;
      console.log(`DIFFERS ${g.name}: ${nb} of ${g.count} results (first: result ${first - g.start}, SPU ` +
        `${a.subarray(16 * first, 16 * first + 16).toString('hex')}, stand-in ${b.subarray(16 * first, 16 * first + 16).toString('hex')})`);
    }
  }
  console.log(`${groups.length} groups: ${groups.map((g) => g.name).join(', ')}`);
  if (bad) die(`STUB INTRINSICS FAILED: ${bad} of ${groups.length} groups differ`);
  console.log(`STUB INTRINSICS EQUAL ${groups.length}/${groups.length} groups (${n} results)`);
}

const [cmd, ...rest] = process.argv.slice(2);
const opts = parseArgs(rest);
if (cmd === 'table') await cmdTable(opts);
else if (cmd === 'job') await cmdJob(opts);
else if (cmd === 'feat') await cmdFeat(opts);
else if (cmd === 'stubtest') cmdStubtest();
else if (cmd === 'selftest') await cmdSelftest(opts);
else {
  console.log('usage: emu_pixel.mjs table [-j N] [--elf ELF] [--streams a,b,..] [--dma-at-wait] | job STREAM DECODE# ' +
    '[--elf ELF] [--dma-at-wait | --check-dma] | feat [-j N] [--elf ELF] | stubtest | selftest');
  process.exit(2);
}
