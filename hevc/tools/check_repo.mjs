#!/usr/bin/env node
// check_repo.mjs (run from the repository root) - the repository check before and after a push of the HEVC work:
//   1. a scan of every file in the index (git ls-files -s: the content a commit takes, read with git cat-file; text
//      and binary alike) and of every commit's author and committer:
//      a. the upload password: every 10-byte window that starts with '=' hashed (SHA-256) and compared with the
//         password's hash (the password itself is never written into the repository, this file included);
//      b. the PS3's address: the text of ~/.tee-ps3-ip (the one place it is kept; it must exist);
//      c. e-mail addresses: in text files every token shaped like an address, allowed only the GitHub noreply ones,
//         noreply@anthropic.com, noreply@github.com and example domains; the owner's address also by its hash; in the commits only the
//         noreply ones;
//      d. no file above 8 MB;
//      a finding fails the check unless the same file held it as often at commit cb33edc (the last commit before the
//      HEVC work: vp9/'s tools and notes name the PS3's address there) - those are listed as warnings and
//      go before the repository is made public, as do absolute home paths (/Users/<name>/), counted and listed.
//   2. --scan-only: stops here ("SCAN OK"); used before a commit, on the staged files (git ls-files lists them).
//   3. the state after the push: nothing under hevc/ or player/ (nor README.md, .gitignore) modified, staged or
//      untracked and not ignored; HEAD equal to the branch on GitHub (git ls-remote); for each product its tag there,
//      the same object on GitHub as here, its commit's version file of that version and HEAD a descendant of it:
//      hevc-<TEE_HEVC_VERSION of hevc/baustein/tee_hevc/tee_hevc.h>, and once player/ is committed
//      player-<MP_APP_VERSION of player/src/core/mp_plat.h> (TEE Media Player PS3; until V0.0.1 UI_VERSION of
//      player/src/ui/ui.h, which now takes it from there). "REPO OK" only then.
import { execFileSync } from 'node:child_process';
import crypto from 'node:crypto';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';

const PASSWORD_SHA256 = '2ae00a97c9794f11d82269cd1426db3440b62d3f652bb0ad0a244d329fa3496c';
const OWNER_MAIL_SHA256 = 'df8c0984985a072e2cad32f738b5ecf001bd80b9a631bca75828c25270cfd0c5';
const MAX_BYTES = 8 * 1024 * 1024;
const scanOnly = process.argv.includes('--scan-only');

const git = (...a) => execFileSync('git', a, { encoding: 'utf8', maxBuffer: 256 * 1024 * 1024 }).trim();
const sha = (b) => crypto.createHash('sha256').update(b).digest('hex');
const problems = [];
const bad = (m) => { problems.push(m); console.log(`  FINDING ${m}`); };
const BASE = 'cb33edc';                    // the last commit before the HEVC work (28 Nov 2026)
const earlier = [];

if (!fs.existsSync('.git') || !fs.existsSync('hevc/tools/check_repo.mjs')) {
  console.log('REPO CHECK FAILED: run it from the repository root');
  process.exit(2);
}
const ipFile = path.join(os.homedir(), '.tee-ps3-ip');
if (!fs.existsSync(ipFile)) { console.log(`REPO CHECK FAILED: no ${ipFile}`); process.exit(2); }
const ip = fs.readFileSync(ipFile, 'utf8').trim();
if (!/^\d{1,3}(\.\d{1,3}){3}$/.test(ip)) { console.log(`REPO CHECK FAILED: ${ipFile} holds no address`); process.exit(2); }
const ipBuf = Buffer.from(ip);

const mailOk = (m) => /@users\.noreply\.github\.com$/i.test(m) || /^noreply@(anthropic|github)\.com$/i.test(m) ||
  /@(example\.(com|org|net)|localhost)$/i.test(m);
const mailRe = /[A-Za-z0-9._%+-]+@[A-Za-z0-9-]+(\.[A-Za-z0-9-]+)*\.[A-Za-z]{2,}/g;
// third-party licence texts shipped verbatim: their authors' addresses (SHA-256 of the lower-case address) are part of
// the copyright line they require - Lato's OFL.txt names its author's
const LICENCE_MAIL = { 'player/assets/fonts/OFL.txt': ['6e631f02b0f22947eda6301eded1c420e58352b6508d5d6bd10c757135cfa78d'] };

// 1. the files - their content as the index holds it (what a commit takes; after the commit, HEAD's), not the work
// tree's: one `git cat-file --batch` over every staged blob
const entries = git('ls-files', '-s', '-z').split('\0').filter(Boolean).map((e) => {
  const [meta, f] = e.split('\t');
  const [mode, id] = meta.split(' ');
  return { f, mode, id };
}).filter((e) => e.mode !== '160000' && e.mode !== '120000');   // (no submodules, no symbolic links)
const blobs = execFileSync('git', ['cat-file', '--batch'], { input: entries.map((e) => e.id).join('\n') + '\n',
  maxBuffer: 1024 * 1024 * 1024 });
const content = new Map();
for (let p = 0, k = 0; k < entries.length; k++) {
  const nl = blobs.indexOf(0x0a, p);
  const [, type, size] = blobs.subarray(p, nl).toString('latin1').split(' ');
  if (type !== 'blob') { console.log(`REPO CHECK FAILED: ${entries[k].f} is not a blob in the index`); process.exit(2); }
  content.set(entries[k].f, blobs.subarray(nl + 1, nl + 1 + Number(size)));
  p = nl + 1 + Number(size) + 1;
}
const files = entries.map((e) => e.f);
// the findings in one file's content (messages), and the /Users/<name>/ paths it holds
function detect(d, f) {
  const out = [];
  if (d.length > MAX_BYTES) out.push(`${(d.length / 1048576).toFixed(1)} MB, above 8 MB`);
  for (let i = d.indexOf(0x3d); i >= 0 && i + 10 <= d.length; i = d.indexOf(0x3d, i + 1)) {
    if (sha(d.subarray(i, i + 10)) === PASSWORD_SHA256) out.push('the upload password');
  }
  if (d.indexOf(ipBuf) >= 0) {
    // the address alone, not as part of a longer number (e.g. 10.0.0.1 inside 10.0.0.12)
    const t = d.toString('latin1');
    for (let i = t.indexOf(ip); i >= 0; i = t.indexOf(ip, i + 1)) {
      const before = i > 0 ? t[i - 1] : '', after = t[i + ip.length] || '';
      if (!/[0-9.]/.test(before) && !/[0-9]/.test(after)) out.push("the PS3's address");
    }
  }
  let homeN = 0;
  if (!d.subarray(0, 8000).includes(0)) {          // text: address tokens and home paths
    const t = d.toString('utf8');
    for (const m of t.matchAll(mailRe)) {
      if (sha(m[0].toLowerCase()) === OWNER_MAIL_SHA256) out.push("the owner's e-mail address");
      else if (!mailOk(m[0]) && !(LICENCE_MAIL[f] || []).includes(sha(m[0].toLowerCase()))) out.push(`e-mail address ${m[0]}`);
    }
    homeN = [...t.matchAll(/\/Users\/([A-Za-z0-9._-]+)\//g)].length;
  }
  return { out, homeN };   // (every occurrence: a file may keep as many as it had at BASE, not more)
}
// the files as they were at BASE (for findings that are older than the HEVC work). The public repository (3 Dec
// 2026, started without the private history) has no BASE: there every finding and every home path counts.
let hasBase = true;
try { execFileSync('git', ['cat-file', '-e', `${BASE}^{commit}`], { stdio: 'ignore' }); } catch { hasBase = false; }
const baseIds = new Map((hasBase ? git('ls-tree', '-r', '-z', BASE) : '').split('\0').filter(Boolean).map((e) => {
  const [meta, f] = e.split('\t');
  return [f, meta.split(' ')[2]];
}));
const baseFindings = (f) => {
  const id = baseIds.get(f);
  return id ? detect(execFileSync('git', ['cat-file', 'blob', id], { maxBuffer: 256 * 1024 * 1024 }), f).out : [];
};
let bytes = 0;
const homes = new Map();
for (const f of files) {
  const d = content.get(f);
  bytes += d.length;
  const { out, homeN } = detect(d, f);
  if (homeN) homes.set(f, homeN);
  if (!out.length) continue;
  const left = baseFindings(f);
  const count = new Map();
  for (const m of out) count.set(m, (count.get(m) || 0) + 1);
  for (const [m, n] of count) {
    const was = left.filter((x) => x === m).length;
    if (n > was) bad(`${f}: ${m}${n > 1 ? ` (${n} times, ${was} at ${BASE})` : ''}`);
    else earlier.push(`${f}: ${m}${n > 1 ? ` (${n} times)` : ''}`);
  }
}
const people = git('log', '--all', '--format=%ae%n%ce').split('\n').filter(Boolean);
// (noreply@github.com: GitHub's own committer address, the repository's first commit made on the website)
for (const m of new Set(people)) if (!/@users\.noreply\.github\.com$/i.test(m) && m !== 'noreply@github.com') bad(`a commit by ${m}`);
console.log(`scan: ${files.length} files, ${(bytes / 1048576).toFixed(1)} MB, ${new Set(people).size} commit addresses`);
if (earlier.length) {
  console.log(`  WARN ${earlier.length} findings already there at ${BASE} - to scrub before the repository goes public:`);
  for (const e of earlier) console.log(`    ${e}`);
}
if (homes.size && hasBase) {
  console.log(`  WARN home paths (/Users/<name>/) in ${homes.size} files - fine while the repository is private:`);
  for (const [f, n] of [...homes].sort()) console.log(`    ${f} (${n})`);
}
if (!hasBase) for (const [f, n] of [...homes].sort()) bad(`${f}: a home path (/Users/<name>/)${n > 1 ? ` (${n} times)` : ''}`);
if (problems.length) { console.log(`REPO CHECK FAILED: ${problems.length} findings`); process.exit(1); }
if (scanOnly) { console.log('SCAN OK'); process.exit(0); }

// 3. the state
const dirty = git('status', '--porcelain', '--', 'hevc', 'player', 'README.md', '.gitignore');
if (dirty) bad(`not committed:\n${dirty.split('\n').slice(0, 12).map((l) => `      ${l}`).join('\n')}`);
const branch = git('rev-parse', '--abbrev-ref', 'HEAD');
const head = git('rev-parse', 'HEAD');
const remoteHead = git('ls-remote', 'origin', `refs/heads/${branch}`).split(/\s+/)[0] || '';
if (remoteHead !== head) bad(`${branch} on GitHub is ${remoteHead.slice(0, 7) || 'missing'}, here ${head.slice(0, 7)}`);
// the products and their tags: the version in a file, the tag "<prefix><version>"
const products = [
  { file: 'hevc/baustein/tee_hevc/tee_hevc.h', re: /#define TEE_HEVC_VERSION "([0-9.]+)"/, prefix: 'hevc-' },
  { file: 'player/src/core/mp_plat.h', re: /#define MP_APP_VERSION\s+"([0-9.]+)"/, prefix: 'player-' },
];
for (const p of products) {
  let tracked = '';
  try { tracked = git('ls-files', '--', p.file); } catch { tracked = ''; }
  if (!tracked) { if (p.prefix === 'hevc-') bad(`${p.file} is not in the repository`); continue; }
  const h = fs.readFileSync(p.file, 'utf8');
  const ver = (h.match(p.re) || [])[1];
  if (!ver) { bad(`no version in ${p.file}`); continue; }
  const tag = `${p.prefix}${ver}`;
  let tagObj = '';
  try { tagObj = git('rev-parse', `refs/tags/${tag}`); } catch { bad(`no tag ${tag} here`); }
  if (!tagObj) continue;
  const remote = git('ls-remote', '--tags', 'origin', `refs/tags/${tag}`).split(/\s+/)[0] || '';
  if (remote !== tagObj) bad(`tag ${tag} on GitHub is ${remote.slice(0, 7) || 'missing'}, here ${tagObj.slice(0, 7)}`);
  const tagged = git('rev-parse', `${tag}^{commit}`);
  let th = '';
  try { th = git('show', `${tagged}:${p.file}`); } catch { th = ''; }
  if (!(th.match(p.re) || [])[1] || (th.match(p.re) || [])[1] !== ver) bad(`tag ${tag}'s ${p.file} is not version ${ver}`);
  try { git('merge-base', '--is-ancestor', tagged, head); } catch { bad(`HEAD does not contain tag ${tag}`); }
  console.log(`state: ${branch} ${head.slice(0, 7)} on GitHub, tag ${tag} -> ${tagged.slice(0, 7)}`);
}
if (problems.length) { console.log(`REPO CHECK FAILED: ${problems.length} findings`); process.exit(1); }
console.log('REPO OK');
