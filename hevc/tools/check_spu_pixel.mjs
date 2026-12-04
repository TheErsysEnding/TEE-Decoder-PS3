#!/usr/bin/env node
// check_spu_pixel.mjs build | sim SET [-j N] [-n MAX] [-prog] [-bands N] | kernels [ROUNDS] - the SPU pixel program (hevc/ps3/spu_pixel).
//   build   builds the program anew with the PSL1GHT toolchain (~/ps3dev, spu-gcc 9) and reports its local store: code,
//           data, bss (spu-size), the big buffers (spu-nm), and the deepest stack its call graph allows (the frames of
//           -fstack-usage along the calls of spu-objdump; recursions with their bound; calls the analysis cannot
//           follow fail). "SPU PIXEL BUILD OK" only when code + data + bss + that stack + a reserve of 8 KB fit the
//           256 KB local store and the build has no warnings. Every buffer of the program is sized for CtbSizeY 64 and
//           pictures up to 4096 x 2304 (HEVC_MAX_W / H; what a CTB row needs of the row above goes through main memory,
//           so nothing grows with the picture's width), so this budget is the one for 4K at CTB 16, 32 and 64 alike.
//   sim SET first the kernel test (spu_pixel_sim -kernels: the program's kernels against the Mac model's functions
//           on random data), then builds hevc/mac/spu_pixel_sim (the program with the stand-in SPU headers of
//           hevc/mac/spu_stub, the Mac model next to it; with clang's alignment sanitizer: a vector or scalar access at
//           an address its type does not align - which the SPU's loads and stores would make at the aligned address
//           below, and the Mac's make as written - stops it) and runs it over every stream of SET (feat | real | all |
//           name[,name...] | paths of .hevc files): every decoded picture of the SPU program must equal the Mac
//           model's, every decoded picture hash SEI must match, and the output pictures' MD5s must equal the stream's
//           reference (<name>.framemd5; where VideoToolbox's <name>.vt.framemd5 differs from it, the rule of
//           check_mac.mjs: VideoToolbox's, with every picture hash SEI checked). "SPU PIXELS EQUAL n/n" (pictures) only
//           when every stream passes. -j: streams at a time (default: CPUs / 2), -n: at most MAX pictures per stream
//           (diagnostics; the gate runs whole streams and then also needs the reference's picture count); -prog: the
//           jobs with progress lines (stage 3's: the picture's own written per CTB and checked complete at the end, the
//           references' complete ones the program polls before each reference box); -bands N: every picture split
//           into N bands of CTB rows, one job each, run in order (stage 3's paths: rows row0 / row1, the band's records
//           16-aligned, the carry area one job writes and the next reads, above_prog_ea; spu_pixel_sim.c -bands).
//   kernels [ROUNDS]  the kernel test alone -> "KERNELS PASS"
import { execFileSync, spawn, spawnSync } from 'node:child_process';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const here = path.dirname(fileURLToPath(import.meta.url));
const hevc = path.join(here, '..');
const spudir = path.join(hevc, 'ps3', 'spu_pixel');
const streams = process.env.HEVC_STREAMS || path.join(os.homedir(), 'Library/Caches/tee-hevc-streams');
const LS = 256 * 1024;
const RESERVE = 8 * 1024;

const [cmd, ...rest] = process.argv.slice(2);

function toolEnv() {
  const ps3dev = path.join(os.homedir(), 'ps3dev');
  return { ...process.env, PS3DEV: ps3dev, PSL1GHT: ps3dev,
    PATH: `${ps3dev}/bin:${ps3dev}/ppu/bin:${ps3dev}/spu/bin:${process.env.PATH}` };
}

function build() {
  const env = toolEnv();
  const bindir = path.join(hevc, 'ps3', 'build', 'spu');
  fs.mkdirSync(bindir, { recursive: true });
  let out;
  try {
    execFileSync('make', ['-s', '-C', spudir, `BINDIR=${bindir}`, 'clean'], { env, stdio: 'pipe' });
  } catch (e) {
    console.log(`make clean failed:\n${(e.stdout || '').toString()}${(e.stderr || '').toString().slice(0, 3000)}`);
    process.exit(1);
  }
  // (the compiler's warnings go to stderr: both streams are read)
  const mk = spawnSync('make', ['-C', spudir, `BINDIR=${bindir}`], { env, encoding: 'utf8', maxBuffer: 64 * 1024 * 1024 });
  out = `${mk.stdout || ''}\n${mk.stderr || ''}`;
  if (mk.status !== 0) {
    console.log(`build failed:\n${out.slice(0, 4000)}`);
    process.exit(1);
  }
  const warn = out.split('\n').filter((l) => /warning:|error:/.test(l));
  const elf = path.join(spudir, 'build', 'tee-hevc-spu-pixel.elf');
  const size = execFileSync('spu-size', [elf], { env, encoding: 'utf8' }).trim().split('\n')[1].trim().split(/\s+/).map(Number);
  const [text, data, bss] = size;
  // stack frames (-fstack-usage) by function name (static functions may carry .isra / .constprop / .part suffixes)
  const frames = new Map();
  for (const f of fs.readdirSync(path.join(spudir, 'build')).filter((f) => f.endsWith('.su'))) {
    for (const l of fs.readFileSync(path.join(spudir, 'build', f), 'utf8').split('\n').filter(Boolean)) {
      const m = l.match(/:([^:\s]+)\s+(\d+)\s+(\S+)/);
      if (!m) continue;
      if (m[3] !== 'static') { console.log(`stack frame of ${m[1]} is ${m[3]} (not static): no bound`); process.exit(1); }
      frames.set(m[1], Math.max(frames.get(m[1]) || 0, Number(m[2])));
    }
  }
  // the call graph from the disassembly: brsl / brasl targets inside each function
  const dis = execFileSync('spu-objdump', ['-d', elf], { env, encoding: 'utf8', maxBuffer: 64 * 1024 * 1024 });
  const calls = new Map();
  const indirect = new Set();
  let fn = null;
  for (const l of dis.split('\n')) {
    let m = l.match(/^[0-9a-f]+ <([^>]+)>:$/);
    if (m) { fn = m[1]; calls.set(fn, new Set()); continue; }
    if (!fn) continue;
    m = l.match(/\sbra?sl\s+\$0,[0-9a-f]+\s+<([^>+]+)(\+0x[0-9a-f]+)?>/);
    if (m) { calls.get(fn).add(m[1]); continue; }
    if (/\sbisl\s/.test(l)) indirect.add(fn);
  }
  // recursions and their depth: the scalar inverse DCT halves its size (32 -> 4)
  const recursion = { px_idct_1d: 4 };
  const libFrame = new Map();
  fn = null;
  let il = null;
  for (const l of dis.split('\n')) {
    const m = l.match(/^[0-9a-f]+ <([^>]+)>:$/);
    if (m) { fn = m[1]; il = null; continue; }
    if (!fn || frames.has(fn) || libFrame.has(fn)) continue;
    let a = l.match(/\sai\s+\$1,\$1,(-\d+)/);
    if (a) { libFrame.set(fn, -Number(a[1])); continue; }
    a = l.match(/\sil\s+\$(\d+),(-\d+)/);
    if (a) { il = { r: a[1], n: -Number(a[2]) }; continue; }
    a = l.match(/\sa\s+\$1,\$1,\$(\d+)/);
    if (a && il && a[1] === il.r) libFrame.set(fn, il.n);
  }
  const base = (f) => f.replace(/\.(isra|constprop|part|cold)\.\d+.*$/, '');
  const frameOf = (f) => frames.get(f) ?? frames.get(base(f)) ?? libFrame.get(f) ?? 0;
  const memo = new Map();
  const onPath = new Set();
  let unbounded = null;
  function depth(f) {
    if (memo.has(f)) return memo.get(f);
    if (onPath.has(f)) { if (!recursion[base(f)]) unbounded = unbounded || f; return 0; }
    onPath.add(f);
    let deepest = 0;
    for (const g of calls.get(f) || []) if (g !== f) deepest = Math.max(deepest, depth(g));
    let d = frameOf(f) + deepest;
    if (recursion[base(f)] && (calls.get(f) || new Set()).has(f)) d = frameOf(f) * recursion[base(f)] + deepest;
    onPath.delete(f);
    memo.set(f, d);
    return d;
  }
  const stack = depth('main') + 64;                         // + crt's frame
  const reach = new Set();
  const walk = (f) => { if (reach.has(f)) return; reach.add(f); for (const g of calls.get(f) || []) walk(g); };
  walk('main');
  const jobIndirect = [...indirect].filter((f) => reach.has(f) && frames.has(f));
  const statics = text + data + bss;
  const free = LS - statics;
  console.log(`SPU pixel program (spu-gcc ${execFileSync('spu-gcc', ['-dumpversion'], { env, encoding: 'utf8' }).trim()}, ${path.relative(process.cwd(), elf)}):`);
  console.log(`  code ${text} B, data ${data} B, bss ${bss} B: ${statics} B static (${(statics / 1024).toFixed(1)} KB)`);
  const syms = execFileSync('spu-nm', ['-S', '--size-sort', elf], { env, encoding: 'utf8' }).split('\n').map((l) => l.trim().split(/\s+/))
    .filter((p) => p.length === 4 && /[bBdD]/.test(p[2])).map((p) => [p[3], parseInt(p[1], 16)]).sort((a, b) => b[1] - a[1]);
  console.log(`  the largest data: ${syms.slice(0, 16).map(([n, s]) => `${n} ${s}`).join(', ')}`);
  console.log(`  stack: deepest call chain from main ${stack} B (frames of -fstack-usage along spu-objdump's calls)`);
  console.log(`  free for the stack: ${free} B; needed ${stack} + reserve ${RESERVE}: ${free - stack - RESERVE >= 0 ? 'fits' : 'DOES NOT FIT'} (${free - stack - RESERVE} B spare)`);
  console.log('  buffers sized for CtbSizeY 64 and 4096 x 2304 pictures: the budget is the one for 4K at CTB 16, 32 and 64');
  const fails = [];
  if (warn.length) fails.push(`compiler warnings:\n${warn.join('\n')}`);
  if (unbounded) fails.push(`recursion without a bound: ${unbounded}`);
  if (jobIndirect.length) fails.push(`indirect calls the analysis cannot follow: ${jobIndirect.join(', ')}`);
  if (free - stack - RESERVE < 0) fails.push('the local store is too small');
  if (fails.length) { for (const f of fails) console.log(`FAIL ${f}`); process.exit(1); }
  console.log('SPU PIXEL BUILD OK');
}

function simBuild() {
  const out = path.join(hevc, 'mac', 'spu_stub', 'build');   // (build/ stays out of git)
  fs.mkdirSync(out, { recursive: true });
  const cf = ['-std=gnu99', '-O2', '-g', '-Wall', '-Wextra', '-Werror'];
  const common = ['hevc_bits', 'hevc_ps', 'hevc_sh', 'hevc_sei', 'hevc_dpb', 'hevc_dec', 'md5', 'hevc_cabac', 'hevc_ctu',
    'hevc_mv', 'hevc_recon', 'hevc_intra', 'hevc_tr', 'hevc_inter', 'hevc_bs', 'hevc_dbk', 'hevc_sao', 'hevc_avail']
    .map((n) => path.join(hevc, 'common', `${n}.c`));
  const stub = path.join(hevc, 'mac', 'spu_stub');
  // the program's vector loads and stores must be 16-byte aligned: the SPU's lqd / stqd drop an address's low 4 bits,
  // the Mac's vector loads do not - the alignment sanitizer stops the simulation at the first one that is not (the
  // stand-in cannot make a plain dereference behave as the SPU's)
  const san = ['-fsanitize=alignment', '-fno-sanitize-recover=alignment'];
  try {
    execFileSync('clang', [...cf, ...san, '-Wno-unused-parameter', `-I${path.join(stub, 'simd')}`, `-I${stub}`,
      `-I${path.join(spudir, 'source')}`, `-I${path.join(hevc, 'ps3', 'source')}`, `-I${path.join(hevc, 'common')}`, '-c',
      path.join(stub, 'px_program.c'), '-o', path.join(out, 'px_program.o')], { stdio: 'pipe' });
    execFileSync('clang', [...cf, ...san, `-I${path.join(hevc, 'common')}`, `-I${path.join(hevc, 'mac')}`,
      `-I${path.join(hevc, 'ps3', 'source')}`, '-o', path.join(out, 'spu_pixel_sim'),
      path.join(hevc, 'mac', 'spu_pixel_sim.c'), path.join(out, 'px_program.o'), ...common], { stdio: 'pipe' });
  } catch (e) {
    console.log(`build of spu_pixel_sim failed:\n${(e.stderr || '').toString().slice(0, 4000)}`);
    process.exit(1);
  }
  return path.join(out, 'spu_pixel_sim');
}

function kernels(bin, rounds) {
  let text;
  try {
    text = execFileSync(bin, ['-kernels', String(rounds)], { encoding: 'utf8', maxBuffer: 64 * 1024 * 1024 });
  } catch (e) {
    text = (e.stdout || '').toString() + (e.stderr || '').toString();
  }
  const lines = text.trim().split('\n');
  const last = lines[lines.length - 1] || '';
  return { ok: /^KERNELS PASS/.test(last), text: lines.slice(-16).join('\n'), summary: last };
}

function readRows() {
  return fs.readFileSync(path.join(streams, 'streams.tsv'), 'utf8').trim().split('\n').map((l) => l.split('\t'));
}

function streamSet(set) {
  const rows = readRows();
  let names;
  if (set === 'feat') names = rows.filter((r) => r[1] === 'feat' || r[1] === 'vt').map((r) => r[0]);
  else if (set === 'real') names = rows.filter((r) => r[1] === 'real').map((r) => r[0]);
  else if (set === 'all') names = rows.filter((r) => ['feat', 'vt', 'real'].includes(r[1])).map((r) => r[0]);
  else names = set.split(',');
  return names.filter((n) => n);
}

function streamPath(n) {
  return n.endsWith('.hevc') ? path.resolve(n) : path.join(streams, `${n}.hevc`);
}

function readMd5(p) {
  return fs.existsSync(p) ? fs.readFileSync(p, 'utf8').split('\n').filter((l) => l && !l.startsWith('#'))
    .map((l) => l.split(',').pop().trim()) : null;
}

async function sim(args) {
  let set = null, jobs = Math.max(1, Math.floor(os.cpus().length / 2)), max = null, prog = false, bands = 0;
  for (let i = 0; i < args.length; i++) {
    if (args[i] === '-j') jobs = Number(args[++i]);
    else if (args[i] === '-n') max = Number(args[++i]);
    else if (args[i] === '-prog') prog = true;
    else if (args[i] === '-bands') bands = Number(args[++i]);
    else set = args[i];
  }
  if (!set || !(Number.isInteger(bands) && bands >= 0)) {
    console.log('usage: check_spu_pixel.mjs sim feat|real|all|name[,name...] [-j N] [-n MAX] [-prog] [-bands N]');
    process.exit(2);
  }
  const names = streamSet(set);
  if (!names.length) { console.log('no streams'); process.exit(1); }
  for (const n of names) if (!fs.existsSync(streamPath(n))) { console.log(`no stream ${n}`); process.exit(1); }
  const bin = simBuild();
  const k = kernels(bin, 3000);
  console.log(`kernel test: ${k.summary}`);
  if (!k.ok) { console.log(k.text); console.log('FAIL the kernel test'); process.exit(1); }
  const rows = readRows();
  const tmp = fs.mkdtempSync(path.join(os.tmpdir(), 'hevc-spu-pixel-'));
  const results = new Map();
  let next = 0;
  const t0 = Date.now();
  await new Promise((resolve) => {
    let running = 0;
    const launch = () => {
      while (running < jobs && next < names.length) {
        const n = names[next++];
        const md5 = path.join(tmp, `${path.basename(n, '.hevc')}.md5`);
        running++;
        const a = [...(max !== null ? ['-n', String(max)] : []), ...(prog ? ['-prog'] : []),
          ...(bands > 1 ? ['-bands', String(bands)] : []), '-md5', md5, streamPath(n)];
        const p = spawn(bin, a, { stdio: ['ignore', 'pipe', 'pipe'] });
        let out = '', err = '';
        p.stdout.on('data', (d) => { out += d; });
        p.stderr.on('data', (d) => { err += d; if (err.length > 65536) err = err.slice(-65536); });
        p.on('close', (code, signal) => {
          results.set(n, { code, signal, out, err, md5 });
          running--;
          if (next >= names.length && running === 0) resolve(); else launch();
        });
      }
      if (names.length === 0) resolve();
    };
    launch();
  });
  const fails = [];
  let pics = 0, equal = 0, boxes = 0, elems = 0;
  const outvoted = [];
  for (const n of names) {
    const r = results.get(n);
    const base = path.basename(n, '.hevc');
    const line = r.out.split('\n').reverse().find((l) => l.startsWith('SIMRESULT ')) || '';
    const f = (k2) => { const m = line.match(new RegExp(`\\b${k2}=(\\S+)`)); return m ? m[1] : undefined; };
    const p = Number(f('pictures') || 0), e = Number(f('equal') || 0);
    pics += p;
    equal += e;
    boxes += Number(f('boxes') || 0);
    elems += Number(f('list_elems') || 0);
    if (r.code !== 0 || f('status') !== 'OK' || p === 0 || e !== p) {
      fails.push(`${base}: ${line ? line.replace(/^SIMRESULT /, '').slice(0, 400) : `exit ${r.code}${r.signal ? ` (${r.signal})` : ''} ${r.err.trim().split('\n').slice(-3).join(' | ')}`}`);
      continue;
    }
    // the output against the stream's reference (check_mac.mjs's rule)
    const dir = n.endsWith('.hevc') ? path.dirname(streamPath(n)) : streams;
    const ref = readMd5(path.join(dir, `${base}.framemd5`));
    if (!ref) { fails.push(`${base}: no ${base}.framemd5`); continue; }
    const vt = readMd5(path.join(dir, `${base}.vt.framemd5`));
    const row = rows.find((x) => x[0] === base);
    const x265 = !row || row[1] !== 'vt';
    const checked = Number(f('hash_checked')), mism = Number(f('hash_mismatch'));
    if (mism !== 0 || (x265 && checked !== p)) { fails.push(`${base}: picture hash SEI ${checked} checked of ${p}, ${mism} differ`); continue; }
    const ffmpegOut = vt && (vt.length !== ref.length || vt.some((m, i) => m !== ref[i]));
    const want = (ffmpegOut ? vt : ref).slice(0, max !== null ? Number(f('output')) : undefined);
    if (ffmpegOut && !(x265 && checked === p)) { fails.push(`${base}: ffmpeg and VideoToolbox disagree and no picture hash SEI decides`); continue; }
    const got = fs.readFileSync(r.md5, 'utf8').split('\n').filter(Boolean).map((l) => l.trim());
    if (got.length !== want.length) { fails.push(`${base}: ${got.length} pictures out, reference ${want.length}`); continue; }
    const first = got.findIndex((m, i) => m !== want[i]);
    if (first >= 0) { fails.push(`${base}: output picture ${first} differs from ${ffmpegOut ? 'VideoToolbox' : 'ffmpeg'}`); continue; }
    if (ffmpegOut) outvoted.push(base);
  }
  fs.rmSync(tmp, { recursive: true, force: true });
  console.log(`${names.length} streams, ${pics} pictures, ${boxes} reference boxes, ${(elems / 1e6).toFixed(1)} M DMA list elements, ${((Date.now() - t0) / 1000).toFixed(0)} s`);
  if (outvoted.length) console.log(`ffmpeg out-voted (encoder MD5 SEI + VideoToolbox agree): ${outvoted.join(' ')}`);
  if (fails.length) {
    for (const x of fails.slice(0, 40)) console.log(`FAIL ${x}`);
    console.log(`${equal}/${pics} pictures equal, ${fails.length} of ${names.length} streams failed`);
    process.exit(1);
  }
  console.log(`SPU PIXELS EQUAL ${equal}/${pics}`);
}

if (cmd === 'build') build();
else if (cmd === 'sim') await sim(rest);
else if (cmd === 'kernels') {
  const bin = simBuild();
  const r = kernels(bin, Number(rest[0] || 3000));
  console.log(r.text);
  process.exit(r.ok ? 0 : 1);
} else { console.log('usage: check_spu_pixel.mjs build | sim feat|real|all|name[,name...] [-j N] [-n MAX] [-prog] [-bands N] | kernels [ROUNDS]'); process.exit(2); }
