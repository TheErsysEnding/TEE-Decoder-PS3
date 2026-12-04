#!/usr/bin/env node
// check_refuse.mjs - streams that version 1 does not support must be refused cleanly by the Mac decoder: exit 1,
// status=ERROR with an "unsupported" reason, and not one picture output. The refusal streams (made once, next to
// the test streams): f31_main10 (Main 10), f32_422 (RExt 4:2:2). Prints "REFUSE OK <n>" only when all are refused.
// Positive control: the same run on f01_intra_nolf must NOT be refused (else the check could pass on a broken
// decoder that refuses everything).
import { execFileSync, spawnSync } from 'node:child_process';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const here = path.dirname(fileURLToPath(import.meta.url));
const mac = path.join(here, '..', 'mac');
const dir = process.env.HEVC_STREAMS || path.join(os.homedir(), 'Library/Caches/tee-hevc-streams');
try {
  execFileSync('make', ['-s', '-C', mac, 'hevcdec-full'], { stdio: ['ignore', 'pipe', 'pipe'] });
} catch (e) {
  console.log(`build of hevcdec-full failed:\n${(e.stderr || '').toString().slice(0, 2000)}`);
  process.exit(1);
}
const bin = path.join(mac, 'hevcdec-full');
const tmp = fs.mkdtempSync(path.join(os.tmpdir(), 'hevc-refuse-'));
function runOne(name) {
  const out = path.join(tmp, `${name}.md5`);
  const r = spawnSync(bin, ['-md5', out, path.join(dir, `${name}.hevc`)], { encoding: 'utf8' });
  const summary = (r.stdout + r.stderr).split('\n').reverse().find((l) => l.startsWith('HEVCDEC ')) || '';
  const pictures = fs.existsSync(out) ? fs.readFileSync(out, 'utf8').split('\n').filter(Boolean).length : 0;
  return { status: r.status, summary, pictures };
}
const fail = [];
let ok = 0;
for (const name of ['f31_main10', 'f32_422']) {
  if (!fs.existsSync(path.join(dir, `${name}.hevc`))) { fail.push(`${name}: stream missing`); continue; }
  const r = runOne(name);
  if (r.status !== 1 || !/status=ERROR/.test(r.summary) || !/unsupported/i.test(r.summary) || r.pictures !== 0 ||
      !/\boutput=0\b/.test(r.summary)) {
    fail.push(`${name}: exit ${r.status}, ${r.pictures} pictures, ${r.summary}`);
    continue;
  }
  ok++;
}
const control = runOne('f01_intra_nolf');
if (control.status !== 0 || !/status=OK/.test(control.summary) || control.pictures === 0)
  fail.push(`positive control f01_intra_nolf not decoded: exit ${control.status}, ${control.summary}`);
fs.rmSync(tmp, { recursive: true, force: true });
if (fail.length) {
  for (const f of fail) console.log(`FAIL ${f}`);
  process.exit(1);
}
console.log(`REFUSE OK ${ok}`);
