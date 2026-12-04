#!/usr/bin/env node
// check_module_mac.mjs SET [-j N] - the building block tee_hevc (hevc/ps3/source/tee_hevc.c, the PS3's PPU side
// unchanged) on the Mac: the SPEs are worker processes running the SPU programs built with the stand-in SPU headers
// (hevc/mac/th_plat_mac.c, th_worker.c), the stream goes through hevc/mac/module_sim.
//   SET  feat | real | all | <stream name>[,<stream name>...]
//   -j N streams at a time (default: CPUs / 4; every run starts 2 - 6 worker processes)
// Builds into hevc/mac/build-module, or $HEVC_MODULE_BUILD (clang -Werror; the pixel program with the alignment
// sanitizer, as check_spu_pixel.mjs builds it): th_worker_entropy, th_worker_pixel, module_sim. Then per stream (leaf 1.5.2: the
// decoder's default split follows the load from 1 entropy + 5 pixel SPEs; -fixed keeps a split; every split of more
// than one entropy SPE runs pictures' entropy side by side, following the collocated pictures' progress lines):
//   feature streams (feat, vt):   1 entropy + 1 pixel SPE, Annex B and length-prefixed (hvcC);
//                                 2 + 4 SPEs fixed, Annex B and length-prefixed;
//                                 2 + 4 SPEs fixed with every picture in CTB-row bands and seeded random delays in the
//                                 workers (other interleavings of the SPEs), two jobs a pixel SPE (the default is one);
//                                 3 + 3 SPEs fixed, intra pictures in bands
//                                 of two CTB rows, length-prefixed;
//                                 the default (1 + 5, the split following the load) set up for 3840 x 2160 as the PS3
//                                 app sets up every stream (the picture block carved by the stream's size: f23_refs'
//                                 DPB of 9), the app holding the last 3 pictures;
//                                 an SPE switching its program every 3 pictures, with random delays;
//                                 3 + 3 SPEs fixed with a tiny limit on the entropy program's waits for collocated rows
//                                 (they give up and the slice segments run again) and random delays
//   real streams:                 the default set up for 3840 x 2160, Annex B; 2 + 4 SPEs fixed, length-prefixed;
//                                 elden_1080p60_20M, costa_1440p30_10M and london_4k30_20M also in CTB-row bands with
//                                 random delays (2 + 4 fixed), costa_1080p60_8M with an SPE switching every 8 pictures,
//                                 elden_1080p60_8M and costa_1440p30_10M starting at 3 + 3 with the split following the
//                                 load (the workers' tick counts are times: the Mac's loads - at least one switch),
//                                 (leaf 1.5.5) costa_1080p60_20M and london_4k30_20M with every look at the split trying
//                                 the split one SPE away (-try: at least one trial, kept or undone by the SPEs' use);
//                                 (leaf 1.5.6) costa_1080p60_20M (set up for 4K), london_4k30_20M and elden_1440p30_25M
//                                 (from 3 + 3) with every look trying a swinging SPE (-tryswing; in the whole set a
//                                 swinging SPE must have switched)
//   seeks (with SET all / real):  f20_cra and elden_1080p60_8M, 2 + 4 SPEs: three times thevc_flush after some pictures
//                                 and the stream fed again from its start; the last pass counts; (leaf 1.5.5)
//                                 elden_1080p60_8M with -try and the flushes after 80 pictures: they come while a split
//                                 is tried (the trial's split goes back), the last pass tries again; the same with
//                                 -tryswing (a flush stops the swinging SPE)
//   size changes (SET all / feat): f24_tiny + f05_b + f24_tiny + f19_odd as one stream (four coded video sequences of
//                                 three sizes: the block carved anew at each), set up for the largest and for 3840 x
//                                 2160, the app holding 3 pictures, Annex B and length-prefixed; the reference is the
//                                 parts' references one after the other
//                (SET all / real): the first 16 pictures of costa_4k60_30M, of costa_1080p60_8M and of costa_4k60_30M
//                                 again as one stream, set up for 3840 x 2160, the app holding 3 pictures (4K -> 1080p
//                                 -> 4K in the 4K block); the reference is the Mac model's (hevcdec-full -hash -md5 of
//                                 the same stream: check_mac.mjs's bit-exact decoder)
//   refusals (with SET all / feat): f31_main10 and f32_422 (check_refuse.mjs's streams), Annex B and length-prefixed:
//                                 each must end with status=ERROR, an "unsupported" reason and not one picture out
// Annex B is fed in pieces of random sizes (seeded per run), length-prefixed as MP4 gives it: the access units, the
// first parameter sets in an hvcC record. Every run with -hash: every decoded picture hash SEI is checked (x265's
// streams carry one per picture: checked = decoded, none differs). Every output picture's MD5 must equal the reference
// by check_mac.mjs's rule: ffmpeg's <name>.framemd5; where Apple's VideoToolbox (<name>.vt.framemd5) disagrees with
// it, VideoToolbox's - then every picture hash SEI of the encoder must have been checked (ffmpeg 9.0.2 deviates on
// f08_ctu16 and f11_culossless). The length-prefixed runs also check every output picture's pts (its decoding order
// number). The runs that switch programs must have switched, those with the tiny wait limit must have run entropy
// jobs again (or followed no line at all). Prints "MODULE MAC BITEXACT n/n" (streams) only when every run of every
// stream passes.
import { execFileSync, spawn } from 'node:child_process';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const here = path.dirname(fileURLToPath(import.meta.url));
const hevc = path.join(here, '..');
const dir = process.env.HEVC_STREAMS || path.join(os.homedir(), 'Library/Caches/tee-hevc-streams');
const out = process.env.HEVC_MODULE_BUILD || path.join(hevc, 'mac', 'build-module');   // (another folder: runs side by side)

const args = process.argv.slice(2);
let set = null, jobs = Math.max(1, Math.floor(os.cpus().length / 4));
for (let i = 0; i < args.length; i++) {
  if (args[i] === '-j') jobs = Number(args[++i]);
  else set = args[i];
}
if (!set || !(jobs >= 1)) {
  console.log('usage: check_module_mac.mjs feat|real|all|name[,name...] [-j N]');
  process.exit(2);
}
const rows = fs.readFileSync(path.join(dir, 'streams.tsv'), 'utf8').trim().split('\n').map((l) => l.split('\t'));
let names;
if (set === 'feat') names = rows.filter((r) => r[1] === 'feat' || r[1] === 'vt').map((r) => r[0]);
else if (set === 'real') names = rows.filter((r) => r[1] === 'real').map((r) => r[0]);
else if (set === 'all') names = rows.filter((r) => ['feat', 'vt', 'real'].includes(r[1])).map((r) => r[0]);
else names = set.split(',').filter(Boolean);
if (!names.length) { console.log('no streams'); process.exit(1); }
for (const n of names) if (!fs.existsSync(path.join(dir, `${n}.hevc`))) { console.log(`no stream ${n}`); process.exit(1); }

// ---- the build ----------------------------------------------------------------------------------------------------
function build() {
  fs.mkdirSync(out, { recursive: true });
  const cf = ['-std=gnu99', '-O2', '-g', '-Wall', '-Wextra', '-Werror'];
  const san = ['-fsanitize=alignment', '-fno-sanitize-recover=alignment'];
  const c = (n) => path.join(hevc, 'common', `${n}.c`);
  const common = ['hevc_bits', 'hevc_ps', 'hevc_sh', 'hevc_sei', 'hevc_dpb', 'hevc_dec', 'md5', 'hevc_cabac', 'hevc_ctu',
    'hevc_mv', 'hevc_recon', 'hevc_intra', 'hevc_tr', 'hevc_inter', 'hevc_bs', 'hevc_dbk', 'hevc_sao', 'hevc_avail'].map(c);
  const stub = path.join(hevc, 'mac', 'spu_stub');
  const inc = [`-I${path.join(hevc, 'common')}`, `-I${path.join(hevc, 'ps3', 'source')}`, `-I${path.join(hevc, 'mac')}`];
  const steps = [
    [...cf, '-Wno-unused-parameter', `-I${stub}`, `-I${path.join(hevc, 'ps3', 'spu_entropy')}`,
      `-I${path.join(hevc, 'ps3', 'source')}`, `-I${path.join(hevc, 'common')}`, '-c', path.join(stub, 'spe_program.c'),
      '-o', path.join(out, 'spe_program.o')],
    [...cf, ...san, '-Wno-unused-parameter', `-I${path.join(stub, 'simd')}`, `-I${stub}`,
      `-I${path.join(hevc, 'ps3', 'spu_pixel', 'source')}`, `-I${path.join(hevc, 'ps3', 'source')}`,
      `-I${path.join(hevc, 'common')}`, '-c', path.join(stub, 'px_program.c'), '-o', path.join(out, 'px_program.o')],
    [...cf, '-DTHW_ENTROPY', ...inc, '-o', path.join(out, 'th_worker_entropy'), path.join(hevc, 'mac', 'th_worker.c'),
      path.join(out, 'spe_program.o')],
    [...cf, ...san, '-DTHW_PIXEL', ...inc, '-o', path.join(out, 'th_worker_pixel'), path.join(hevc, 'mac', 'th_worker.c'),
      path.join(out, 'px_program.o'), c('hevc_inter'), c('hevc_intra'), c('hevc_tr'), c('hevc_avail')],
    [...cf, '-DTHEVC_IMAGES_NONE', ...inc, '-o', path.join(out, 'module_sim'), path.join(hevc, 'mac', 'module_sim.c'),
      path.join(hevc, 'ps3', 'source', 'tee_hevc.c'), path.join(hevc, 'mac', 'th_plat_mac.c'), ...common],
  ];
  for (const s of steps) {
    try {
      execFileSync('clang', s, { stdio: 'pipe' });
    } catch (e) {
      console.log(`build failed (clang ${s.slice(-3).map((x) => path.basename(x)).join(' ')}):\n${(e.stderr || '').toString().slice(0, 4000)}`);
      process.exit(1);
    }
  }
  return path.join(out, 'module_sim');
}

// ---- the references ---------------------------------------------------------------------------------------------
function readMd5(p) {
  return fs.existsSync(p) ? fs.readFileSync(p, 'utf8').split('\n').filter((l) => l && !l.startsWith('#'))
    .map((l) => l.split(',').pop().trim()) : null;
}

// ---- the runs -----------------------------------------------------------------------------------------------------
const feat = (n) => { const r = rows.find((x) => x[0] === n); return r && (r[1] === 'feat' || r[1] === 'vt'); };
const runs = [];
let seed = 1;
const K4 = ['-maxw', '3840', '-maxh', '2160'];
for (const n of names) {
  const list = feat(n) ? [
    ['1+1 annexb', ['-e', '1', '-p', '1']],
    ['1+1 length', ['-e', '1', '-p', '1', '-length']],
    ['2+4 fixed annexb', ['-e', '2', '-p', '4', '-fixed']],
    ['2+4 fixed length', ['-e', '2', '-p', '4', '-fixed', '-length']],
    ['2+4 fixed bands delays, two jobs a pixel SPE', ['-e', '2', '-p', '4', '-fixed', '-bands', '1', '-delay', '400', '-pqueue', '2']],
    ['3+3 fixed intra bands of 2 rows, length', ['-e', '3', '-p', '3', '-fixed', '-bands', '2', '-rows', '2', '-length']],
    ['default set up for 4K, app holds 3', [...K4, '-hold', '3']],
    ['switch every 3 delays', ['-switch', '3', '-delay', '300'], { switched: true }],
    ['3+3 fixed entropy waits give up, delays', ['-e', '3', '-p', '3', '-fixed', '-ewait', '200000', '-delay', '300'], { eretry: true }],
  ] : [
    ['default set up for 4K annexb', [...K4]],
    ['2+4 fixed length', ['-e', '2', '-p', '4', '-fixed', '-length']],
  ];
  if (['elden_1080p60_20M', 'costa_1440p30_10M', 'london_4k30_20M'].includes(n))
    list.push(['2+4 fixed bands delays, two jobs a pixel SPE', ['-e', '2', '-p', '4', '-fixed', '-bands', '1', '-delay', '300', '-pqueue', '2']]);
  if (n === 'costa_1080p60_8M')
    list.push(['switch every 8, set up for 4K, length', ['-switch', '8', ...K4, '-length'], { switched: true }]);
  if (['elden_1080p60_8M', 'costa_1440p30_10M'].includes(n))
    list.push(['the split following the load from 3+3', ['-e', '3', '-p', '3'], { switched: true }]);
  if (['costa_1080p60_20M', 'london_4k30_20M'].includes(n))
    list.push(['trials (TRY): every look tries the split one SPE away, set up for 4K', ['-try', ...K4], { tried: true }]);
  if (n === 'costa_1080p60_20M')
    list.push(['a swinging SPE (TRYSWING): every look tries one, set up for 4K', ['-tryswing', ...K4], { tried: true }]);
  if (['london_4k30_20M', 'elden_1440p30_25M'].includes(n))
    list.push(['a swinging SPE (TRYSWING) from 3 + 3', ['-tryswing', '-e', '3', '-p', '3'], { tried: true }]);
  if (['f20_cra', 'elden_1080p60_8M'].includes(n) && (set === 'all' || set === 'real' || set.includes(n)))
    list.push(['2+4 seeks', ['-e', '2', '-p', '4', '-fixed', '-flushes', n === 'f20_cra' ? '5' : '20', '-chunk', '8192']]);
  if (n === 'elden_1080p60_8M' && (set === 'all' || set === 'real' || set.includes(n))) {
    list.push(['seeks while a split is tried (TRY)', ['-try', '-flushes', '80'], { tried: true }]);
    list.push(['seeks while an SPE swings (TRYSWING)', ['-tryswing', '-flushes', '80'], { tried: true }]);
  }
  for (const [label, a, x] of list) runs.push({ name: n, label, args: [...a, '-seed', String(seed++)], ...(x || {}) });
}
// size changes: one stream of four coded video sequences (each part begins with its parameter sets and an IDR picture)
const CONCAT = ['f24_tiny', 'f05_b', 'f24_tiny', 'f19_odd'];
const concat = (set === 'all' || set === 'feat') && CONCAT.every((n) => fs.existsSync(path.join(dir, `${n}.hevc`)));
if (concat)
  for (const [label, a] of [
    ['size changes, set up for the largest, app holds 3', ['-hold', '3']],
    ['size changes, set up for 4K, app holds 3, length', [...K4, '-hold', '3', '-length']],
    ['size changes, 2+4 fixed, delays', ['-e', '2', '-p', '4', '-fixed', '-delay', '300']],
  ]) runs.push({ name: 'sizes', label, args: [...a, '-seed', String(seed++)], parts: CONCAT });
// 4K -> 1080p -> 4K: the first pictures of real streams, cut before a picture's first slice segment
const BIG = [['costa_4k60_30M', 16], ['costa_1080p60_8M', 16], ['costa_4k60_30M', 16]];
const big = (set === 'all' || set === 'real') && BIG.every(([n]) => fs.existsSync(path.join(dir, `${n}.hevc`)));
if (big)
  runs.push({ name: 'bigsizes', label: '4K -> 1080p -> 4K, set up for 4K, app holds 3', args: [...K4, '-hold', '3', '-seed', String(seed++)], big: true });
// the first n pictures of an Annex B stream: its bytes up to the start code of picture n + 1's first slice segment
function cutPictures(b, n) {
  let pics = 0;
  for (let i = 0; i + 4 < b.length; i++) {
    if (b[i] !== 0 || b[i + 1] !== 0 || b[i + 2] !== 1) continue;
    const t = (b[i + 3] >> 1) & 63, layer = ((b[i + 3] & 1) << 5) | (b[i + 4] >> 3);
    const vcl = t <= 21 && (t <= 9 || t >= 16);
    if (vcl && !layer && i + 5 < b.length && (b[i + 5] & 0x80) && ++pics > n)
      return b.subarray(0, i > 0 && b[i - 1] === 0 ? i - 1 : i);
    i += 2;
  }
  return b;
}
const refusals = (set === 'all' || set === 'feat') ? ['f31_main10', 'f32_422'].filter((n) => fs.existsSync(path.join(dir, `${n}.hevc`))) : [];
for (const n of refusals)
  for (const [label, a] of [['refusal annexb', []], ['refusal length', ['-length']]])
    runs.push({ name: n, label, refuse: true, args: ['-e', '2', '-p', '4', ...a, '-seed', String(seed++)] });

const bin = build();
const tmp = fs.mkdtempSync(path.join(os.tmpdir(), 'hevc-module-'));
const results = [];
// the size-change stream: the parts one after the other (each begins with its VPS, SPS, PPS and an IDR picture)
const sizesPath = path.join(tmp, 'sizes.hevc');
if (concat) {
  fs.writeFileSync(sizesPath, Buffer.concat(CONCAT.map((n) => fs.readFileSync(path.join(dir, `${n}.hevc`)))));
  for (const r of runs) if (r.parts && !r.args.includes('-maxw')) r.args.unshift('-maxw', '1000', '-maxh', '576');
}
// the 4K -> 1080p -> 4K stream and its reference: the Mac model's output of the same bytes
const bigPath = path.join(tmp, 'bigsizes.hevc'), bigMd5 = path.join(tmp, 'bigsizes.ref.md5');
let bigRef = null;
if (big) {
  fs.writeFileSync(bigPath, Buffer.concat(BIG.map(([n, k]) => cutPictures(fs.readFileSync(path.join(dir, `${n}.hevc`)), k))));
  try {
    execFileSync('make', ['-s', '-C', path.join(hevc, 'mac'), 'hevcdec-full'], { stdio: 'pipe' });
    const o = execFileSync(path.join(hevc, 'mac', 'hevcdec-full'), ['-hash', '-md5', bigMd5, bigPath], { encoding: 'utf8' });
    const line = o.trim().split('\n').pop();
    if (!/status=OK/.test(line) || !/hash_mismatch=0/.test(line)) throw new Error(line);
    bigRef = fs.readFileSync(bigMd5, 'utf8').split('\n').filter(Boolean).map((l) => l.trim());
  } catch (e) {
    console.log(`the Mac model on the 4K -> 1080p -> 4K stream failed: ${(e.stderr || e.message || '').toString().slice(0, 400)}`);
    process.exit(1);
  }
}
const t0 = Date.now();
await new Promise((resolve) => {
  let next = 0, running = 0;
  const launch = () => {
    while (running < jobs && next < runs.length) {
      const r = runs[next++];
      const md5 = path.join(tmp, `${r.name}.${next}.md5`);
      running++;
      const p = spawn(bin, [...r.args, '-hash', '-md5', md5, r.parts ? sizesPath : r.big ? bigPath : path.join(dir, `${r.name}.hevc`)],
        { stdio: ['ignore', 'pipe', 'pipe'], env: { ...process.env, THP_WORKERS: out } });
      let so = '', se = '';
      const timer = setTimeout(() => p.kill('SIGKILL'), 1800 * 1000);
      p.stdout.on('data', (d) => { so += d; });
      p.stderr.on('data', (d) => { se += d; if (se.length > 65536) se = se.slice(-65536); });
      p.on('close', (code, signal) => {
        clearTimeout(timer);
        results.push({ ...r, code, signal, so, se, md5 });
        running--;
        if (next >= runs.length && running === 0) resolve(); else launch();
      });
    }
  };
  launch();
});

const fails = [];
let refusedOk = 0;
const outvoted = new Set();
const okStreams = new Set([...names, ...(concat ? ['sizes'] : []), ...(big ? ['bigsizes'] : [])]);
let pics = 0, eretries = 0, switches = 0, recgrows = 0, trials = 0, kept = 0, swings = 0;
// a stream's reference by check_mac.mjs's rule: ffmpeg's, or VideoToolbox's where it disagrees (then every picture hash
// SEI decides, x265's streams only)
function refOf(n) {
  const row = rows.find((x) => x[0] === n);
  const ref = readMd5(path.join(dir, `${n}.framemd5`));
  const vt = readMd5(path.join(dir, `${n}.vt.framemd5`));
  const out = !!(ref && vt && (vt.length !== ref.length || vt.some((m, i) => m !== ref[i])));
  return { x265: !row || row[1] !== 'vt', ref, vt, out, want: out ? vt : ref };
}
for (const r of results) {
  const line = r.so.split('\n').reverse().find((l) => l.startsWith('MODULE ')) || '';
  const f = (k) => { const m = line.match(new RegExp(`\\b${k}=(\\S+)`)); return m ? m[1] : undefined; };
  const bad = (why) => { fails.push(`${r.name} [${r.label}]: ${why}`); okStreams.delete(r.name); };
  if (r.refuse) {
    const got = fs.existsSync(r.md5) ? fs.readFileSync(r.md5, 'utf8').split('\n').filter(Boolean).length : 0;
    if (r.code === 0 || f('status') !== 'ERROR' || !/\bunsupported\b/.test(line) || Number(f('output')) !== 0 || got !== 0)
      fails.push(`${r.name} [${r.label}]: not refused cleanly: ${line.replace(/^MODULE /, '').slice(0, 240) || `exit ${r.code}`}`);
    else refusedOk++;
    continue;
  }
  if (r.code !== 0 || f('status') !== 'OK') {
    bad(line ? line.replace(/^MODULE /, '').slice(0, 300) : `exit ${r.code}${r.signal ? ` (${r.signal})` : ''} ${r.se.trim().split('\n').slice(-3).join(' | ')}`);
    continue;
  }
  if (r.switched && !(Number(f('switches')) > 0)) { bad(`no SPE switched its program (${f('switches')})`); continue; }
  // (a trial of a split one SPE away switches at once; a swinging SPE only when the other side has work for it)
  if (r.tried && !(Number(f('trials')) > 0 && (r.args.includes('-tryswing') || Number(f('switches')) > 0))) {
    bad(`no split was tried (trials=${f('trials')}, switches=${f('switches')})`);
    continue;
  }
  swings += Number(f('swings') || 0);
  trials += Number(f('trials') || 0);
  kept += Number(f('kept') || 0);
  eretries += Number(f('eretries') || 0);
  recgrows += Number(f('recgrow') || 0);
  switches += Number(f('switches') || 0);
  let x265, ref, vt;
  if (r.big) {
    x265 = true;
    ref = bigRef;
    vt = null;
  } else if (r.parts) {
    /* the parts' references one after the other (none of them out-voted) */
    const parts = r.parts.map(refOf);
    if (parts.some((q) => !q.ref || q.out || !q.x265)) { bad('a part has no plain ffmpeg reference'); continue; }
    x265 = true;
    ref = parts.flatMap((q) => q.ref);
    vt = null;
  } else {
    ({ x265, ref, vt } = refOf(r.name));
  }
  if (!ref) { bad('no framemd5'); continue; }
  const decoded = Number(f('decoded')), checked = Number(f('hash_checked')), mism = Number(f('hash_mismatch'));
  const seeks = r.args.includes('-flushes');
  if (mism !== 0 || (x265 && (seeks ? checked < decoded : checked !== decoded))) {
    bad(`picture hash SEI: ${checked} checked of ${decoded} decoded, ${mism} differ`);
    continue;
  }
  const ffmpegOut = vt && (vt.length !== ref.length || vt.some((m, i) => m !== ref[i]));
  if (ffmpegOut && !(x265 && checked >= decoded && decoded === vt.length)) {
    bad('ffmpeg and VideoToolbox disagree and no picture hash SEI decides');
    continue;
  }
  const want = ffmpegOut ? vt : ref;
  const got = fs.readFileSync(r.md5, 'utf8').split('\n').filter(Boolean).map((l) => l.trim());
  if (got.length !== want.length || Number(f('output')) !== want.length) {
    bad(`${got.length} pictures out, the reference has ${want.length}`);
    continue;
  }
  const first = got.findIndex((m, i) => m !== want[i]);
  if (first >= 0) { bad(`output picture ${first} differs from ${ffmpegOut ? 'VideoToolbox' : 'ffmpeg'}`); continue; }
  if (r.args.includes('-length') && f('pts') !== 'ok') { bad(`pts ${f('pts')}`); continue; }
  if (ffmpegOut) outvoted.add(r.name);
  pics += got.length;
}
fs.rmSync(tmp, { recursive: true, force: true });
const retries = results.reduce((s, r) => { const m = r.so.match(/\bretries=(\d+)/); return s + (m ? Number(m[1]) : 0); }, 0);
console.log(`${names.length} streams${concat ? ' + the size-change stream' : ''}${big ? ' + the 4K -> 1080p -> 4K stream' : ''}, ${runs.length} runs, ${pics} pictures checked, ${retries} pixel retries, ${eretries} entropy retries, ${recgrows} slice segments run again for more record room, ${switches} SPE program switches, ${trials} splits tried (${kept} kept), ${swings} switches of swinging SPEs, ${((Date.now() - t0) / 1000).toFixed(0)} s`);
// (the runs with the tiny wait limit: in the whole set some entropy waits must have given up - the retry path ran)
if ((set === 'all' || set === 'feat') && runs.some((r) => r.eretry) && eretries === 0)
  fails.push('the runs with a tiny limit on the entropy waits ran no entropy job again');
// (leaf 1.5.6: the swinging SPEs of the TRYSWING runs must have switched somewhere in the set)
if (runs.some((r) => r.args.includes('-tryswing')) && swings === 0)
  fails.push('no swinging SPE switched in the TRYSWING runs');
if (refusals.length) console.log(`refused cleanly: ${refusedOk} of ${refusals.length * 2} runs (${refusals.join(' ')}: unsupported, no picture out)`);
if (outvoted.size) console.log(`ffmpeg out-voted (encoder MD5 SEI + VideoToolbox agree): ${[...outvoted].join(' ')}`);
if (fails.length) {
  for (const x of fails.slice(0, 40)) console.log(`FAIL ${x}`);
  console.log(`${okStreams.size} of ${names.length + (concat ? 1 : 0) + (big ? 1 : 0)} streams passed every run`);
  process.exit(1);
}
console.log(`MODULE MAC BITEXACT ${okStreams.size}/${names.length + (concat ? 1 : 0) + (big ? 1 : 0)}`);
