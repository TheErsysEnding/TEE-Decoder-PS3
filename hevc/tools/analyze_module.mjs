#!/usr/bin/env node
// analyze_module.mjs exact|table|baustein [LOG] - the module test of TEE HEVC SPU Test (hevc/ps3/source/th_test.c: every
// stream through the building block tee_hevc on its SPEs, a timed and an exact pass) and the building block's folder.
//   LOG       default: the newest console log hevc/results/ps3-hevc-*.log with MODULE lines (tools/ps3_cycle.sh copies
//             them there); an RPCS3 log (hevc/results/rpcs3-module-*.log) may be given by name or path
//   exact     every stream's MODULE line says status=OK (th_test.c's checks: every picture decoded - with LIMIT up to the
//             limit -, every output picture's MD5 equal to the reference's, no picture hash SEI mismatch with HASHSEI),
//             output > 0 and equal = output, no PIC line says md5=BAD, the MODULE DONE line has mismatches=0 and the log
//             ends with "TEEHEVC RUN END: OK" -> "MODULE BITEXACT <streams>/<streams> (<pictures> pictures, <log>)"
//   table     the timed pass as a markdown table, written to hevc/results/module-<log name>.md and printed: per stream
//             the size, rate, Mbit/s, pictures a second (output pictures from the first piece fed to the last picture
//             out), the SPE time of a picture (entropy, pixel), the SPEs' busy shares, (leaf 1.5.2) the split - at the
//             start, at the end, the switches, the entropy SPEs on average - and the entropy jobs that followed a
//             collocated picture's rows (those that ran again), the decoder thread's waits, the pixel SPEs' waits,
//             retries, memory and picture buffers; (leaf 1.5.5) the split's trials (tried / kept; leaf 1.5.6: the
//             switches of a swinging SPE) and, in a PACED log,
//             the display's count per stream - late pictures, the longest and the mean lateness, the mean latency
//             from feed to screen, the start (th_test.c's paced pass defines them); per target (1080p60, 1440p30,
//             1440p60, 4K30, 4K60) and bit rate the streams' pictures a second (lowest, mean) and whether every one
//             of them holds the target's rate (PACED: whether none had a late picture) -> "MODULE TABLE"
//   baustein  hevc/baustein/tee_hevc: every file in it is named in tee_hevc.sha256 with its checksum, and the folder
//             builds alone with the PS3 toolchain (~/ps3dev: ppu-gcc 13 -Wall -Werror, PSL1GHT): every .c compiled,
//             then linked with a small program that calls every function of tee_hevc.h -> "BAUSTEIN OK"
import { execFileSync } from 'node:child_process';
import crypto from 'node:crypto';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const here = path.dirname(fileURLToPath(import.meta.url));
const hevc = path.join(here, '..');
const results = path.join(hevc, 'results');
const [mode, logArg] = process.argv.slice(2);
if (!['exact', 'table', 'baustein'].includes(mode)) {
  console.log('usage: analyze_module.mjs exact|table|baustein [LOG]');
  process.exit(2);
}

// ---- baustein -------------------------------------------------------------------------------------------------------
function baustein() {
  const dir = path.join(hevc, 'baustein', 'tee_hevc');
  const sums = path.join(dir, 'tee_hevc.sha256');
  if (!fs.existsSync(sums)) { console.log(`no ${path.relative(process.cwd(), sums)} (sh hevc/baustein/make_baustein.sh)`); process.exit(1); }
  const listed = new Map();
  for (const l of fs.readFileSync(sums, 'utf8').split('\n').filter(Boolean)) {
    const m = l.match(/^([0-9a-f]{64})\s+\*?(.+)$/);
    if (!m) { console.log(`FAIL tee_hevc.sha256: a line that is no checksum: ${l}`); process.exit(1); }
    listed.set(m[2], m[1]);
  }
  const files = fs.readdirSync(dir).filter((f) => f !== 'tee_hevc.sha256').sort();
  const fails = [];
  for (const f of files) {
    const h = crypto.createHash('sha256').update(fs.readFileSync(path.join(dir, f))).digest('hex');
    if (!listed.has(f)) fails.push(`${f} is not in tee_hevc.sha256`);
    else if (listed.get(f) !== h) fails.push(`${f}: its checksum differs from tee_hevc.sha256's`);
  }
  for (const f of listed.keys()) if (!files.includes(f)) fails.push(`tee_hevc.sha256 names ${f}, which is not there`);
  if (fails.length) { for (const f of fails) console.log(`FAIL ${f}`); process.exit(1); }
  console.log(`checksums: ${files.length} files, all equal to tee_hevc.sha256`);
  // the build with the PS3 toolchain alone: the folder's files, nothing of the project
  const ps3dev = path.join(os.homedir(), 'ps3dev');
  const env = { ...process.env, PS3DEV: ps3dev, PSL1GHT: ps3dev, PATH: `${ps3dev}/bin:${ps3dev}/ppu/bin:${process.env.PATH}` };
  const tmp = fs.mkdtempSync(path.join(os.tmpdir(), 'hevc-baustein-'));
  const cf = ['-O2', '-Wall', '-Werror', '-std=gnu99', '-mcpu=cell', '-mhard-float', '-fmodulo-sched',
    '-ffunction-sections', '-fdata-sections', `-I${dir}`, `-I${ps3dev}/ppu/include`, `-I${ps3dev}/ppu/include/simdmath`];
  const objs = [];
  const csrc = files.filter((f) => f.endsWith('.c'));
  try {
    const v = execFileSync('ppu-gcc', ['-dumpversion'], { env, encoding: 'utf8' }).trim();
    if (!/^13\./.test(v)) { console.log(`FAIL ppu-gcc ${v}, expected GCC 13 (~/ps3dev)`); process.exit(1); }
    for (const f of csrc) {
      const o = path.join(tmp, f.replace(/\.c$/, '.o'));
      execFileSync('ppu-gcc', [...cf, '-c', path.join(dir, f), '-o', o], { env, stdio: 'pipe' });
      objs.push(o);
    }
    // a program that calls every function of the interface (it is linked, not run)
    const main = path.join(tmp, 'baustein_main.c');
    fs.writeFileSync(main, `#include <stdio.h>
#include "tee_hevc.h"
int main(void)
{
	thevc_config c;
	thevc_picture p;
	thevc_stats s;
	thevc_info in;
	char err[200];
	unsigned char b[64] = { 0 }, out[64];
	void *base;
	size_t size;
	int w, h;
	thevc *d;

	thevc_default(&c);
	printf("%u %u\\n", (unsigned)thevc_memory_size(&c), (unsigned)thevc_picture_memory_size(&c));
	thevc_probe(b, sizeof(b), 0, &in);
	d = thevc_open(&c, err, sizeof(err));
	if (!d)
		return 1;
	thevc_feed(d, b, sizeof(b), 0);
	thevc_end_of_stream(d);
	if (thevc_get_picture(d, &p) == 1) {
		thevc_copy_i420(&p, out);
		thevc_release_picture(d, &p);
	}
	thevc_flush(d);
	thevc_picture_memory(d, &base, &size);
	thevc_size(d, &w, &h);
	thevc_get_stats(d, &s);
	printf("%s\\n", thevc_error(d) ? thevc_error(d) : "");
	thevc_close(d);
	return 0;
}
`);
    execFileSync('ppu-gcc', [...cf, '-c', main, '-o', path.join(tmp, 'baustein_main.o')], { env, stdio: 'pipe' });
    execFileSync('ppu-gcc', ['-mhard-float', '-fmodulo-sched', '-ffunction-sections', '-fdata-sections',
      '-o', path.join(tmp, 'baustein.elf'), path.join(tmp, 'baustein_main.o'), ...objs, `-L${ps3dev}/ppu/lib`,
      '-lrt', '-llv2', '-lm'], { env, stdio: 'pipe' });
  } catch (e) {
    console.log(`FAIL the build: ${(e.stderr || e.message || '').toString().slice(0, 3000)}`);
    fs.rmSync(tmp, { recursive: true, force: true });
    process.exit(1);
  }
  const elf = fs.statSync(path.join(tmp, 'baustein.elf')).size;
  fs.rmSync(tmp, { recursive: true, force: true });
  console.log(`build: ${csrc.length} sources with ppu-gcc -Wall -Werror (PSL1GHT), linked with a program that calls every function of tee_hevc.h (${elf} bytes)`);
  console.log('BAUSTEIN OK');
}

if (mode === 'baustein') { baustein(); process.exit(0); }

// ---- the log ----------------------------------------------------------------------------------------------------------
function newestLog() {
  if (!fs.existsSync(results)) return null;
  const logs = fs.readdirSync(results).filter((f) => /^ps3-hevc-\d{8}-\d{6}\.log$/.test(f)).sort().reverse();
  for (const f of logs) {
    const p = path.join(results, f);
    if (/\bMODULE (start|DONE)\b/.test(fs.readFileSync(p, 'utf8'))) return p;
  }
  return null;
}
const log = logArg ? (fs.existsSync(logArg) ? logArg : path.join(results, logArg)) : newestLog();
if (!log || !fs.existsSync(log)) {
  console.log(`no module log${logArg ? ` ${logArg}` : ' in hevc/results (ps3-hevc-*.log): run the module test on the console first'}`);
  process.exit(1);
}
const text = fs.readFileSync(log, 'utf8');
const lines = text.split('\n').map((l) => l.replace(/^[0-9:]{8}\s+\+[0-9:]{8}\s+/, '')).filter(Boolean);
const kv = (l) => Object.fromEntries([...l.matchAll(/\b([a-z_0-9]+)=(\S+)/g)].map((m) => [m[1], m[2]]));
const streams = [];
for (const l of lines) {
  const m = l.match(/^MODULE (\S+) pictures=/);
  if (m) streams.push({ name: m[1], f: kv(l), line: l });
}
const start = lines.find((l) => l.startsWith('MODULE start:')) || '';
const memLine = lines.find((l) => l.startsWith('MODULE memory:')) || '';
const pacedLine = lines.find((l) => l.startsWith('MODULE paced:')) || '';
const done = lines.find((l) => l.startsWith('MODULE DONE')) || '';
const last = text.split('\n').filter((l) => l.trim()).pop() || '';
const logName = path.basename(log);

if (mode === 'exact') {
  const fails = [];
  let pics = 0;
  for (const s of streams) {
    const out = Number(s.f.output), eq = Number(s.f.equal);
    if (s.f.status !== 'OK' || !(out > 0) || eq !== out) fails.push(`${s.name}: ${s.line.slice(0, 260)}`);
    pics += eq || 0;
  }
  const bad = lines.filter((l) => /^PIC \S+ \d+ .*md5=BAD/.test(l));
  if (!streams.length) fails.push('no MODULE line of a stream');
  if (bad.length) fails.push(`${bad.length} PIC lines with md5=BAD (the first: ${bad[0].slice(0, 200)})`);
  if (!/mismatches=0\b/.test(done)) fails.push(`MODULE DONE: ${done || 'none'}`);
  if (!/TEEHEVC RUN END: OK \(version [^)]+\)\s*$/.test(last)) fails.push(`the log's last line: ${last.slice(0, 160)}`);
  if (fails.length) {
    for (const f of fails.slice(0, 30)) console.log(`FAIL ${f}`);
    process.exit(1);
  }
  console.log(`${start.slice(0, 300)}`);
  console.log(`MODULE BITEXACT ${streams.length}/${streams.length} (${pics} pictures, ${logName})`);
  process.exit(0);
}

// ---- table ------------------------------------------------------------------------------------------------------
const num = (v) => (v === undefined || v === '-' ? NaN : Number(v));
const f1 = (v) => (Number.isFinite(v) ? v.toFixed(1) : '-');
const f2 = (v) => (Number.isFinite(v) ? v.toFixed(2) : '-');
const rateOf = (s) => { const [n, d] = (s.f.rate || '30/1').split('/').map(Number); return n / (d || 1); };
const heightOf = (s) => Number((s.f.size || '0x0').split('x')[1]);
const targetOf = (s) => {
  const h = heightOf(s), r = rateOf(s) > 40 ? 60 : 30;
  if (h >= 2000) return `4K${r}`;
  if (h >= 1400) return `1440p${r}`;
  if (h >= 1000) return `1080p${r}`;
  return null;
};
const mbitOf = (s) => { const m = s.name.match(/_(\d+)M(_|$)/); return m ? Number(m[1]) : Math.round(num(s.f.mbps)); };
const out = [];
out.push(`# Module test: HEVC through tee_hevc on the SPEs`);
out.push('');
out.push(`Log: \`${logName}\` - ${done || 'no MODULE DONE line'}; last line: ${last.replace(/^[0-9:]{8}\s+\+[0-9:]{8}\s+/, '')}`);
out.push('');
out.push(`Set-up: ${start.replace(/^MODULE start: /, '')}`);
out.push('');
if (memLine) { out.push(`Memory: ${memLine.replace(/^MODULE memory: /, '')}`); out.push(''); }
if (pacedLine) { out.push(`Paced: ${pacedLine.replace(/^MODULE paced: /, '')}`); out.push(''); }
out.push('Pictures a second: the timed pass, output pictures from the first piece fed to the last picture out (the PPU, ' +
  'the SPEs and the stream read from the disk together). SPE ms: the mean SPU time of a picture\'s entropy jobs and of its ' +
  'pixel jobs (sums). Busy: the share of the wall time each SPE had a job (by SPE; older logs: entropy SPEs first). ' +
  'Split: entropy x pixel SPEs at the start (auto: following the load) -> at the end with each SPE\'s program, the ' +
  'switches, the entropy SPEs on average. Follow: entropy jobs that followed a collocated picture\'s rows / ran again. ' +
  'Waits: where the decoder ' +
  'thread waited (ms; input, picture buffers, the pictures-in-flight limit, pools, while an SPE had a job) and its work; ' +
  'px: the pixel SPEs\' own waits for reference rows, the band above, records (ms, summed). Memory: the decoder\'s ' +
  'bytes (the picture buffers it was set up with; 0: its default).');
const paced = streams.some((s) => s.f.paced !== undefined);
const noExact = /; NOEXACT\b/.test(start);   // (no exact pass: the column says - for a stream that ran)
if (paced)
  out.push('', 'Paced (PACED): the timed pass with a display thread that shows picture k at the start buffer after the first ' +
    'picture out plus k / fps - or when it comes, if later; late: out more than 1 ms after its deadline. Late: late ' +
    'pictures of those shown; max / mean: the longest lateness and the lateness summed over all shown pictures / shown ' +
    '(ms); latency: the mean time from the feed of the piece (64 KB) or sample a picture began in to its showing (ms); ' +
    'start: from the first piece fed to the first picture shown (ms). Pictures a second are then the display\'s.');
out.push('');
out.push(`| stream | size | rate | Mbit/s | pictures | exact | pictures/s | entropy ms | pixel ms | busy % | split | follow | waits in/buf/flight/pools/busy/ppu ms | px refs/rows/rec ms | retries | memory MB (pictures) |${paced ? ' late | late max / mean ms | latency ms | start ms |' : ''}`);
out.push(`|---|---|---:|---:|---:|---|---:|---:|---:|---|---|---|---|---|---:|---:|${paced ? '---:|---|---:|---:|' : ''}`);
for (const s of streams) {
  const f = s.f;
  const exact = noExact ? (f.status === 'OK' ? '-' : 'NO') : f.status === 'OK' && f.equal === f.output ? 'yes' : 'NO';
  out.push(`| ${s.name} | ${f.size} | ${f2(rateOf(s))} | ${f2(num(f.mbps))} | ${f.output} | ${exact} | ` +
    `${f1(num(f.fps))} | ${f2(num(f.entropy_ms))} | ${f2(num(f.pixel_ms))} | ${f.busy || '-'} | ` +
    `${f.split || '-'}${f.auto === '1' ? ' auto' : ''}${f.final ? ` -> ${f.final} ${f.kinds || ''}, ${f.switches} sw, ${f.ent}` : ''}` +
    `${f.trials !== undefined ? `, ${f.trials} tried / ${f.kept} kept` : ''}${Number(f.swings) > 0 ? `, ${f.swings} swings` : ''} | ` +
    `${f.follows !== undefined ? `${f.follows}/${f.eretries}` : '-'} | ` +
    `${[f.wait_input, f.wait_buffers, f.wait_flight, f.wait_pools, f.busy_ms, f.ppu_ms].join('/')} | ` +
    `${[f.px_refs, f.px_rows, f.px_rec].join('/')} | ${f.retries} | ${f1(num(f.memory) / 1048576)}${f.pics !== undefined ? ` (${f.pics})` : ''} |` +
    (paced ? (f.paced !== undefined ? ` ${f.late}/${f.shown} | ${f1(num(f.late_max))} / ${f2(num(f.late_mean))} | ${f.latency} | ${f.start} |` : ' - | - | - | - |') : ''));
}
out.push('');
out.push('## Per target');
out.push('');
out.push(`| target | Mbit/s | streams | pictures/s lowest | mean | holds |${paced ? ' late pictures | longest late ms |' : ''}`);
out.push(`|---|---:|---|---:|---:|---|${paced ? '---:|---:|' : ''}`);
const groups = new Map();
for (const s of streams) {
  const t = targetOf(s);
  if (!t || !Number.isFinite(num(s.f.fps))) continue;
  const key = `${t} ${mbitOf(s)}`;
  if (!groups.has(key)) groups.set(key, { t, mbit: mbitOf(s), list: [] });
  groups.get(key).list.push(s);
}
const order = ['1080p60', '1440p30', '1440p60', '4K30', '4K60'];
for (const g of [...groups.values()].sort((a, b) => order.indexOf(a.t) - order.indexOf(b.t) || a.mbit - b.mbit)) {
  const fps = g.list.map((s) => num(s.f.fps));
  const want = Number(g.t.match(/(\d+)$/)[1]);
  const low = Math.min(...fps), mean = fps.reduce((a, b) => a + b, 0) / fps.length;
  if (paced) {
    const late = g.list.reduce((a, s) => a + (num(s.f.late) || 0), 0);
    const lmax = Math.max(0, ...g.list.map((s) => num(s.f.late_max) || 0));
    out.push(`| ${g.t} | ${g.mbit} | ${g.list.map((s) => s.name).join(', ')} | ${f1(low)} | ${f1(mean)} | ${late === 0 ? 'yes' : 'no'} | ${late} | ${f1(lmax)} |`);
  } else
    out.push(`| ${g.t} | ${g.mbit} | ${g.list.map((s) => s.name).join(', ')} | ${f1(low)} | ${f1(mean)} | ${low >= want ? 'yes' : 'no'} |`);
}
out.push('');
fs.mkdirSync(results, { recursive: true });
const md = path.join(results, `module-${logName.replace(/\.log$/, '')}.md`);
fs.writeFileSync(md, `${out.join('\n')}\n`);
console.log(out.join('\n'));
console.log(`(written to ${path.relative(process.cwd(), md)})`);
console.log('MODULE TABLE');
