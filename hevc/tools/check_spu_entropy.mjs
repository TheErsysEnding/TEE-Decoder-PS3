#!/usr/bin/env node
// check_spu_entropy.mjs build | sim SET [-j N] [-n MAX] - the SPU entropy program (hevc/ps3/spu_entropy).
//   build   builds the program with the PSL1GHT toolchain (~/ps3dev, spu-gcc 9) and reports its local store:
//           code, data, bss (spu-size) and the deepest stack its call graph allows (the frames of -fstack-usage along
//           the calls of spu-objdump, the coding quadtree 4 deep, the transform tree 5 deep; calls the analysis
//           cannot follow are counted with the largest frame of the library). "SPU ENTROPY BUILD OK" only when code +
//           data + bss + that stack + a reserve of 8 KB fit the 256 KB local store, the warnings are none and no
//           function body keeps data below the stack pointer (where the refill's trampoline puts its frame).
//   sim SET first the window backend test (nbtest), then builds hevc/mac/spu_entropy_sim (the program with the
//           stand-in SPU headers of hevc/mac/spu_stub, the Mac model next to it) and runs it over every stream of SET
//           (feat | real | all | name[,name...] | a path to a .hevc file): every picture's records and TMVP motion
//           must equal the Mac model's, and (leaf 1.5.2) every picture's entropy progress line must say all its CTB
//           rows, written by its last job (the simulation gives every job its lines: hevc_ejob.h; at least one line
//           put in the run). "SPU RECORDS EQUAL n/n" (pictures) only when the window backend test passed
//           and every picture of every stream is equal. -j: streams at a time (default: CPUs / 2), -n: at most MAX
//           pictures per stream (diagnostics; the gate runs whole streams).
//   nbtest  hevc/mac/spu_stub/test_nb: hevc_nb.h's window backend against its picture backend on random pictures
//           (up to 4096 wide, CTB 16 / 32 / 64) with slices starting anywhere in a CTB row and the boundary state
//           round trip between slice segments -> "NB TESTS PASS"
import { execFileSync, spawn } from 'node:child_process';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const here = path.dirname(fileURLToPath(import.meta.url));
const hevc = path.join(here, '..');
const spudir = path.join(hevc, 'ps3', 'spu_entropy');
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
    // anew: the warnings are part of the check
    execFileSync('make', ['-s', '-C', spudir, `BINDIR=${bindir}`, 'clean'], { env, stdio: 'pipe' });
    out = execFileSync('make', ['-C', spudir, `BINDIR=${bindir}`], { env, stdio: 'pipe', encoding: 'utf8' });
  } catch (e) {
    console.log(`build failed:\n${(e.stdout || '').toString()}${(e.stderr || '').toString().slice(0, 3000)}`);
    process.exit(1);
  }
  const warn = out.split('\n').filter((l) => /warning:|error:/.test(l));
  const elf = path.join(spudir, 'build', 'tee-hevc-spu-entropy.elf');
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
    m = l.match(/\sbra?sl\s+\$\d+,[0-9a-f]+\s+<([^>+]+)(\+0x[0-9a-f]+)?>/);   // (any link register: brsl $75 too)
    if (m) { calls.get(fn).add(m[1]); continue; }
    if (/\sbisl\s/.test(l)) indirect.add(fn);
  }
  const recursion = { coding_quadtree: 4, transform_tree: 5 };
  // the functions without .su (the library's, the program's assembly): their frames from the code - every lowering of
  // the stack pointer (ai $1,$1,-N, several for a frame beyond ai's range; or il $r,-N and a $1,$1,$r), summed
  const libFrame = new Map();
  fn = null;
  let il = null;
  for (const l of dis.split('\n')) {
    const m = l.match(/^[0-9a-f]+ <([^>]+)>:$/);
    if (m) { fn = m[1]; il = null; continue; }
    if (!fn || frames.has(fn)) continue;
    let a = l.match(/\sai\s+\$1,\$1,(-\d+)/);
    if (a) { libFrame.set(fn, (libFrame.get(fn) || 0) - Number(a[1])); continue; }
    a = l.match(/\sil\s+\$(\d+),(-\d+)/);
    if (a) { il = { r: a[1], n: -Number(a[2]) }; continue; }
    a = l.match(/\sa\s+\$1,\$1,\$(\d+)/);
    if (a && il && a[1] === il.r) libFrame.set(fn, (libFrame.get(fn) || 0) + il.n);
  }
  // the refill's trampoline (spe_slow128_keep, main.c) is called from inside functions GCC may take for leaves and
  // puts its frame below their stack pointer: no function may keep anything there. Every access below $1 must be a
  // prologue's store (before the frame's allocation, the first write of $1) or an epilogue's load (after the write of
  // $1 that releases the frame, up to the next branch).
  const below = [];
  {
    const br = /^(bi|br|brnz|brz|brhz|brhnz|biz|binz|bihz|bihnz|bra)$/;
    let f = null, st = 'pre';
    for (const l of dis.split('\n')) {
      const h = l.match(/^[0-9a-f]+ <([^>]+)>:$/);
      if (h) { f = h[1]; st = 'pre'; continue; }
      const m = l.match(/^\s*([0-9a-f]+):\s+(?:[0-9a-f]{2} ){4}\s*(\S+)\s*(.*)$/);
      if (!m || !f || f === 'spe_slow128_keep') continue;
      const [, addr, op, args] = m;
      if (/^\$1,/.test(args) && /^(a|ai|sf|sfi|il|ori|lqd|lqx)$/.test(op)) { st = st === 'pre' ? 'body' : 'epi'; continue; }
      if (st === 'epi' && br.test(op)) { st = 'body'; continue; }
      if (/^(lqd|stqd)$/.test(op) && /,-\d+\(\$1\)$/.test(args) &&
          !((st === 'pre' && op === 'stqd') || (st === 'epi' && op === 'lqd'))) below.push(`${f}+${addr}: ${op} ${args}`);
    }
  }
  const frameOf = (f) => frames.get(f) ?? libFrame.get(f) ?? 0;
  const memo = new Map();
  const onPath = new Set();
  let unbounded = null;
  function depth(f) {
    if (memo.has(f)) return memo.get(f);
    if (onPath.has(f)) { if (!recursion[f]) unbounded = unbounded || f; return 0; }
    onPath.add(f);
    let deepest = 0;
    for (const g of calls.get(f) || []) if (g !== f) deepest = Math.max(deepest, depth(g));
    let d = frameOf(f) + deepest;
    if (recursion[f] && (calls.get(f) || new Set()).has(f)) d = frameOf(f) * (recursion[f] - 1) + frameOf(f) + deepest;
    onPath.delete(f);
    memo.set(f, d);
    return d;
  }
  const stack = depth('main') + 64;                         // + crt's frame
  // the job's path must not call through pointers (the library's start and exit code may)
  const reach = new Set();
  const walk = (f) => { if (reach.has(f)) return; reach.add(f); for (const g of calls.get(f) || []) walk(g); };
  walk('spe_take_job' in Object.fromEntries(calls) ? 'spe_take_job' : 'main');
  const jobIndirect = [...indirect].filter((f) => reach.has(f) && frames.has(f));
  const statics = text + data + bss;
  const free = LS - statics;
  console.log(`SPU entropy program (spu-gcc ${execFileSync('spu-gcc', ['-dumpversion'], { env, encoding: 'utf8' }).trim()}, ${path.relative(process.cwd(), elf)}):`);
  console.log(`  code ${text} B, data ${data} B, bss ${bss} B: ${statics} B static (${(statics / 1024).toFixed(1)} KB)`);
  const big = ['hevc_nbw', 'cbuf', 'ring', 'job', 'colin', 'colout', 'hevc_ctu_ctx', 'hevc_ctu_wpp', 'spe_cabac_lpsq',
    'spe_cabac_nextq', 'spe_cabac_rcp', 'rc_pack', 'scan_xy', 'scan_pos', 'res'];
  const syms = execFileSync('spu-nm', ['-S', elf], { env, encoding: 'utf8' }).split('\n').map((l) => l.trim().split(/\s+/))
    .filter((p) => p.length === 4).map((p) => [p[3], parseInt(p[1], 16)]);
  console.log(`  of the bss: ${big.map((b) => { const s = syms.find((x) => x[0] === b); return s ? `${b} ${s[1]}` : null; }).filter(Boolean).join(', ')}`);
  const rec = Object.keys(recursion).filter((f) => (calls.get(f) || new Set()).has(f));
  console.log(`  stack: deepest call chain from main ${stack} B (frames of -fstack-usage along spu-objdump's calls; ` +
    `${rec.length ? rec.map((f) => `${f.replace('_', ' ')} x${recursion[f]}`).join(', ') : 'no recursion'})`);
  console.log(`  free for the stack: ${free} B; needed ${stack} + reserve ${RESERVE}: ${free - stack - RESERVE >= 0 ? 'fits' : 'DOES NOT FIT'} (${free - stack - RESERVE} B spare)`);
  console.log(`  below the stack pointer: ${below.length ? `${below.length} accesses in function bodies` : 'prologues and epilogues only (the refill trampoline\'s frame is safe)'}`);
  const fails = [];
  if (warn.length) fails.push(`compiler warnings:\n${warn.join('\n')}`);
  if (unbounded) fails.push(`recursion without a bound: ${unbounded}`);
  if (jobIndirect.length) fails.push(`indirect calls the analysis cannot follow: ${jobIndirect.join(', ')}`);
  if (free - stack - RESERVE < 0) fails.push('the local store is too small');
  if (below.length) fails.push(`stack accesses below $1 in a function's body (the refill's trampoline would overwrite them): ${below.slice(0, 8).join(', ')}`);
  if (fails.length) { for (const f of fails) console.log(`FAIL ${f}`); process.exit(1); }
  console.log('SPU ENTROPY BUILD OK');
}

function simBuild() {
  const out = path.join(hevc, 'mac', 'spu_stub', 'build');   // (build/ stays out of git)
  fs.mkdirSync(out, { recursive: true });
  const cf = ['-std=gnu99', '-O2', '-g', '-Wall', '-Wextra', '-Werror'];
  const san = ['-fsanitize=alignment', '-fno-sanitize-recover=alignment'];
  const common = ['hevc_bits', 'hevc_ps', 'hevc_sh', 'hevc_sei', 'hevc_dpb', 'hevc_dec', 'md5', 'hevc_cabac', 'hevc_ctu',
    'hevc_mv', 'hevc_recon', 'hevc_intra', 'hevc_tr', 'hevc_inter', 'hevc_bs', 'hevc_dbk', 'hevc_sao', 'hevc_avail']
    .map((n) => path.join(hevc, 'common', `${n}.c`));
  try {
    // the program's quadword loads and stores must be 16-byte aligned: the SPU's lqd / stqd drop an address's low 4
    // bits, the Mac's vector loads do not - clang's alignment sanitizer stops the simulation at the first one that is
    // not (the lesson of the pixel program's CTB 16 fault; the stand-in cannot make a plain dereference behave as the
    // SPU's)
    execFileSync('clang', [...cf, ...san, '-Wno-unused-parameter', `-I${path.join(hevc, 'mac', 'spu_stub')}`,
      `-I${spudir}`, `-I${path.join(hevc, 'ps3', 'source')}`, `-I${path.join(hevc, 'common')}`, '-c',
      path.join(hevc, 'mac', 'spu_stub', 'spe_program.c'), '-o', path.join(out, 'spe_program.o')], { stdio: 'pipe' });
    execFileSync('clang', [...cf, ...san, `-I${path.join(hevc, 'common')}`, `-I${path.join(hevc, 'mac')}`,
      `-I${path.join(hevc, 'ps3', 'source')}`, '-o', path.join(out, 'spu_entropy_sim'),
      path.join(hevc, 'mac', 'spu_entropy_sim.c'), path.join(out, 'spe_program.o'), ...common], { stdio: 'pipe' });
  } catch (e) {
    console.log(`build of spu_entropy_sim failed:\n${(e.stderr || '').toString().slice(0, 4000)}`);
    process.exit(1);
  }
  return path.join(out, 'spu_entropy_sim');
}

function nbtest(pictures) {
  const dir = path.join(hevc, 'mac', 'spu_stub');
  const out = path.join(dir, 'build');
  const cf = ['-std=gnu99', '-O2', '-g', '-Wall', '-Wextra', '-Werror', `-I${path.join(hevc, 'common')}`];
  fs.mkdirSync(out, { recursive: true });
  try {
    execFileSync('clang', [...cf, `-I${dir}`, `-I${spudir}`, '-DTNB_WINDOW', '-c', path.join(dir, 'tnb_backend.c'), '-o',
      path.join(out, 'tnb_win.o')], { stdio: 'pipe' });
    execFileSync('clang', [...cf, '-c', path.join(dir, 'tnb_backend.c'), '-o', path.join(out, 'tnb_pic.o')], { stdio: 'pipe' });
    execFileSync('clang', [...cf, '-o', path.join(out, 'test_nb'), path.join(dir, 'test_nb.c'), path.join(out, 'tnb_win.o'),
      path.join(out, 'tnb_pic.o'), path.join(hevc, 'common', 'hevc_avail.c')], { stdio: 'pipe' });
  } catch (e) {
    console.log(`build of test_nb failed:\n${(e.stderr || '').toString().slice(0, 3000)}`);
    process.exit(1);
  }
  let text;
  try {
    text = execFileSync(path.join(out, 'test_nb'), [String(pictures)], { encoding: 'utf8' });
  } catch (e) {
    text = (e.stdout || '').toString();
  }
  const lines = text.trim().split('\n');
  return { ok: lines[lines.length - 1] === 'NB TESTS PASS', text: lines.slice(-12).join('\n'), summary: lines[lines.length - 2] };
}

function streamSet(set) {
  const rows = fs.readFileSync(path.join(streams, 'streams.tsv'), 'utf8').trim().split('\n').map((l) => l.split('\t'));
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

async function sim(args) {
  let set = null, jobs = Math.max(1, Math.floor(os.cpus().length / 2)), max = null;
  for (let i = 0; i < args.length; i++) {
    if (args[i] === '-j') jobs = Number(args[++i]);
    else if (args[i] === '-n') max = Number(args[++i]);
    else set = args[i];
  }
  if (!set) { console.log('usage: check_spu_entropy.mjs sim feat|real|all|name[,name...] [-j N] [-n MAX]'); process.exit(2); }
  const names = streamSet(set);
  if (!names.length) { console.log('no streams'); process.exit(1); }
  for (const n of names) if (!fs.existsSync(streamPath(n))) { console.log(`no stream ${n}`); process.exit(1); }
  const nb = nbtest(2000);
  console.log(`window backend test: ${nb.summary}`);
  if (!nb.ok) { console.log(nb.text); console.log('FAIL the window backend test'); process.exit(1); }
  const bin = simBuild();
  const results = new Map();
  let next = 0;
  const t0 = Date.now();
  await new Promise((resolve) => {
    let running = 0;
    const launch = () => {
      while (running < jobs && next < names.length) {
        const n = names[next++];
        running++;
        const a = [...(max !== null ? ['-n', String(max)] : []), streamPath(n)];
        const p = spawn(bin, a, { stdio: ['ignore', 'pipe', 'pipe'] });
        let out = '', err = '';
        p.stdout.on('data', (d) => { out += d; });
        p.stderr.on('data', (d) => { err += d; if (err.length > 65536) err = err.slice(-65536); });
        p.on('close', (code, signal) => {
          results.set(n, { code, signal, out, err });
          running--;
          if (next >= names.length && running === 0) resolve(); else launch();
        });
      }
      if (names.length === 0) resolve();
    };
    launch();
  });
  const fails = [];
  let pics = 0, equal = 0, bins = 0, rec = 0, recMax = 0, polls = 0, puts = 0;
  for (const n of names) {
    const r = results.get(n);
    const line = r.out.split('\n').reverse().find((l) => l.startsWith('SIMRESULT ')) || '';
    const f = (k) => { const m = line.match(new RegExp(`\\b${k}=(\\S+)`)); return m ? m[1] : undefined; };
    const p = Number(f('pictures') || 0), e = Number(f('equal') || 0);
    pics += p;
    equal += e;
    bins += Number(f('bins') || 0);
    rec += Number(f('records') || 0);
    recMax = Math.max(recMax, Number(f('ctu_rec_max') || 0));
    polls += Number(f('prog_polls') || 0);
    puts += Number(f('prog_puts') || 0);
    if (r.code !== 0 || f('status') !== 'OK' || p === 0 || e !== p)
      fails.push(`${n}: ${line ? line.replace(/^SIMRESULT /, '').slice(0, 400) : `exit ${r.code}${r.signal ? ` (${r.signal})` : ''} ${r.err.trim().split('\n').slice(-3).join(' | ')}`}`);
  }
  console.log(`${names.length} streams, ${pics} pictures, ${(bins / 1e6).toFixed(1)} M bins, ${(rec / 1e6).toFixed(1)} MB records, largest CTU record ${recMax} B, ${((Date.now() - t0) / 1000).toFixed(0)} s`);
  // (leaf 1.5.2) every picture's progress line was checked by the simulation (all its CTB rows); the lines' traffic
  console.log(`progress lines: ${puts} put (one a CTB row), ${polls} polls of the collocated pictures' lines`);
  if (pics > 0 && puts === 0) fails.push('no progress line was put (the program writes none?)');
  if (fails.length) {
    for (const x of fails.slice(0, 40)) console.log(`FAIL ${x}`);
    console.log(`${equal}/${pics} pictures equal, ${fails.length} of ${names.length} streams failed`);
    process.exit(1);
  }
  console.log(`SPU RECORDS EQUAL ${equal}/${pics}`);
}

if (cmd === 'build') build();
else if (cmd === 'sim') await sim(rest);
else if (cmd === 'nbtest') {
  const r = nbtest(Number(rest[0] || 2000));
  console.log(r.text);
  process.exit(r.ok ? 0 : 1);
} else { console.log('usage: check_spu_entropy.mjs build | sim feat|real|all|name[,name...] [-j N] [-n MAX] | nbtest [PICTURES]'); process.exit(2); }
