#!/usr/bin/env node
// make_rhash.mjs [SET] [-j N] - the Mac's per-picture record hashes for the stage-1 test (hevc/ps3/source/stage1.c):
// for every stream of SET (feat | real | all | name[,name...]; default all) hevcdec -parse -rhash, written next to the
// stream as <name>.rhash:
//   # TEE HEVC record hashes v1 stream=<name> fps=<num>/<den> pictures=<n> bytes=<stream bytes> records=<bytes>
//   <FNV-1a 64 of the picture's records, 16 hex digits> <record bytes> <POC>      (one line per picture, decoding order)
// fps comes from streams.tsv. A stream whose hevcdec run fails or whose picture count differs from its framemd5 is an
// error (no .rhash is left for it). Prints "RHASH OK <streams> streams, <pictures> pictures" when all are written.
import { execFileSync, spawn } from 'node:child_process';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const here = path.dirname(fileURLToPath(import.meta.url));
const mac = path.join(here, '..', 'mac');
const dir = process.env.HEVC_STREAMS || path.join(os.homedir(), 'Library/Caches/tee-hevc-streams');

let set = 'all', jobs = Math.max(1, Math.floor(os.cpus().length / 2));
const args = process.argv.slice(2);
for (let i = 0; i < args.length; i++) {
  if (args[i] === '-j') jobs = Number(args[++i]);
  else if (args[i].startsWith('-')) { console.log('usage: make_rhash.mjs [feat|real|all|name[,name...]] [-j N]'); process.exit(2); }
  else set = args[i];
}
const rows = fs.readFileSync(path.join(dir, 'streams.tsv'), 'utf8').trim().split('\n').map((l) => l.split('\t'));
let names;
if (set === 'feat') names = rows.filter((r) => r[1] === 'feat' || r[1] === 'vt').map((r) => r[0]);
else if (set === 'real') names = rows.filter((r) => r[1] === 'real').map((r) => r[0]);
else if (set === 'all') names = rows.filter((r) => ['feat', 'vt', 'real'].includes(r[1])).map((r) => r[0]);
else names = set.split(',').filter(Boolean);
if (!names.length) { console.log('no streams'); process.exit(1); }

try {
  execFileSync('make', ['-s', '-C', mac, 'hevcdec'], { stdio: ['ignore', 'pipe', 'pipe'] });
} catch (e) {
  console.log(`build of hevcdec failed:\n${(e.stderr || '').toString().slice(0, 2000)}`);
  process.exit(1);
}
const bin = path.join(mac, 'hevcdec');
const tmp = fs.mkdtempSync(path.join(os.tmpdir(), 'hevc-rhash-'));

function fpsOf(name) {
  const r = rows.find((x) => x[0] === name);
  const f = r ? r[3] : '';
  if (/^\d+\/\d+$/.test(f)) return f;
  if (/^\d+$/.test(f)) return `${f}/1`;
  return null;
}

function one(name) {
  return new Promise((resolve) => {
    const file = path.join(dir, `${name}.hevc`);
    const fps = fpsOf(name);
    if (!fs.existsSync(file)) return resolve(`${name}: no stream`);
    if (!fps) return resolve(`${name}: no frame rate in streams.tsv`);
    const out = path.join(tmp, `${name}.rh`);
    const p = spawn(bin, ['-parse', '-rhash', out, file], { stdio: ['ignore', 'pipe', 'pipe'] });
    let text = '';
    p.stdout.on('data', (d) => { text += d; });
    p.stderr.on('data', () => {});
    p.on('close', (code) => {
      const summary = text.split('\n').reverse().find((l) => l.startsWith('HEVCDEC ')) || '';
      const status = (summary.match(/\bstatus=(\S+)/) || [])[1];
      if (code !== 0 || status !== 'OK') return resolve(`${name}: hevcdec exit ${code} ${summary}`);
      const lines = fs.readFileSync(out, 'utf8').split('\n').filter(Boolean);
      const ref = fs.readFileSync(path.join(dir, `${name}.framemd5`), 'utf8').split('\n').filter((l) => l && !l.startsWith('#'));
      if (lines.length !== ref.length) return resolve(`${name}: ${lines.length} pictures, framemd5 ${ref.length}`);
      if (lines.some((l) => !/^[0-9a-f]{16} \d+ -?\d+$/.test(l))) return resolve(`${name}: a line of hevcdec -rhash is not "<hash> <bytes> <poc>"`);
      const records = lines.reduce((s, l) => s + Number(l.split(' ')[1]), 0);
      const head = `# TEE HEVC record hashes v1 stream=${name} fps=${fps} pictures=${lines.length} ` +
        `bytes=${fs.statSync(file).size} records=${records}\n`;
      const dst = path.join(dir, `${name}.rhash`);
      fs.writeFileSync(`${dst}.tmp`, head + lines.join('\n') + '\n');
      fs.renameSync(`${dst}.tmp`, dst);
      resolve({ name, pictures: lines.length });
    });
  });
}

const results = [];
let next = 0;
await new Promise((done) => {
  let running = 0;
  const launch = () => {
    while (running < jobs && next < names.length) {
      const n = names[next++];
      running++;
      one(n).then((r) => {
        results.push(r);
        running--;
        if (next >= names.length && running === 0) done(); else launch();
      });
    }
  };
  launch();
});
fs.rmSync(tmp, { recursive: true, force: true });
const fails = results.filter((r) => typeof r === 'string');
if (fails.length) {
  for (const f of fails) console.log(`FAIL ${f}`);
  process.exit(1);
}
const pics = results.reduce((s, r) => s + r.pictures, 0);
console.log(`RHASH OK ${results.length} streams, ${pics} pictures (${dir})`);
