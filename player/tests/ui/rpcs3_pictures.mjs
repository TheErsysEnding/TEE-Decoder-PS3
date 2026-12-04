// rpcs3_pictures.mjs O - the comparison of G7 (leaf 2.7, rpcs3_pictures.sh, which made O): the pictures in the whole
// app in RPCS3 against the Mac simulator's run of the same playlist on the same pictures.
//  1. The states: each log has the playlist's six shots ("ui: shot <file> of <view>"), RPCS3's views equal to the
//     simulator's pair by pair and the ones asked for - the Bilder tab with every thumbnail made (thumbs=7/7), the
//     12-megapixel photo fitted and sharp ("shown", not the placeholder), the next picture, the next (the photo turned
//     by its EXIF orientation: 3000 x 4000), the previous, BACK to the gallery at the picture shown last.
//  2. The screens: RPCS3's BMP (read back from the RSX's colour buffer) against the simulator's PNG (the soft
//     renderer), the clock in the header left out (the two clocks run apart). The tolerance and why:
//     - the viewer's screens (the picture alone on the dark ground, the bars faded) as they are: the pictures are
//       decoded by the same C code on the PPU and on the Mac and drawn at the display's pixels; what may differ is a
//       level here and there (the scaler's float sums - the PPU's compiler fuses multiply-adds its own way - and
//       RPCS3's bilinear weights of a few bits where a small picture is enlarged). So: the mean difference (the
//       three channels averaged) at most 0.5 levels of 255, at most 0.1 % of the pixels more than 32 levels apart,
//       no 64 x 64 block whose mean difference is more than 4 levels. Measured: 0.00 - 0.01, 0 %, 0.2.
//     - the gallery's screens after taking away what varies slowly (each channel minus its 33 x 33 box average):
//       its background's two large glows drift with each app's own clock (mp_time_us starts elsewhere on the Mac and
//       on the console), and RPCS3 draws the glow's texture (256 x 256, A8) with a block of its texels missing - a
//       straight-edged cut in the teal glow, in every run, before any picture was decoded too (the PPU never writes
//       that texture's memory again: an emulator fault, not this leaf's). The cards, the thumbnails, the text - all
//       that has edges - stay. RPCS3 draws through Vulkan with the GPU's rasterizer into an 8-bit target that rounds
//       after every blend, the simulator in float (tests/render/compare.c: within 0.6 levels apart from edge pixels);
//       text and rounded corners differ at their edges by up to a whole step. So: mean at most 1.2 levels, at most
//       0.8 % of the pixels more than 32 levels apart, no 64 x 64 block over 26. Measured: 0.70 - 0.92, 0.34 -
//       0.36 %, 18.3 (the selected tab's pill); one card's thumbnail painted flat: 1.46 - 1.76, 1.48 - 1.59 %,
//       34.5 - 54.7.
//     RPCS3's timing says nothing about the console's: its decode times are listed, not judged.
//  3. RPCS3's log: no picture decoded on the UI thread ("image: GUARD"), no texture refused ("no texture", "no local
//     memory"), the decodes' and thumbnails' times and the textures (the RSX's texture lines, the viewer's "on
//     screen" lines, the most at once at the end) listed.
//  Negative controls (each must be found different): RPCS3's photo with red and blue swapped (a texture's byte
//  order), the photo upside down (the orientation lost), the photo against the simulator's next picture (the wrong
//  neighbour), the gallery with one card's thumbnail painted over in one colour (a thumbnail missing), the views
//  shifted by one shot (a state missing).
// Last line: "PICTURES RPCS3 OK (...)" or "PICTURES RPCS3 FAILED: why".
import fs from 'node:fs';
import path from 'node:path';
import { readPng, writePng } from './lib.mjs';

const TOKEN = 'PICTURES RPCS3';
const O = process.argv[2];
const fail = (why) => { console.log(`${TOKEN} FAILED: ${why}`); process.exit(1); };
if (!O || !fs.existsSync(O)) fail('usage: rpcs3_pictures.mjs <the output folder of rpcs3_pictures.sh>');

// the tolerances (8-bit levels; the regions in display pixels at 1920 x 1080); hp: the radius of the box average taken
// away first (0: the screen as it is)
const FAR = 32, BLOCK = 64;
const TOL = {
  viewer: { hp: 0, mad: 0.5, far: 0.001, block: 4 },
  gallery: { hp: 16, mad: 1.2, far: 0.008, block: 26 },
};
const CLOCK = [1600, 56, 1840, 150];      // ui_clock's text: right-aligned at UI_SAFE_R, centred at y 96 / 104

// the shots asked for, in the playlist's order
const WANT = [
  { what: 'the Bilder tab with the thumbnails',
    re: /^gallery tab=pictures folder="" focus="Costa Rica\.jpg" \(1\/7\) picture( new)? JPEG 4000x3000 thumb thumbs=7\/7$/ },
  { what: 'the 12-megapixel photo fitted', re: /^viewer "Costa Rica\.jpg" \(1\/7\) shown JPEG 4000x3000 zoom=36%$/ },
  { what: 'next: the portrait chart', re: /^viewer "Diagramm\.png" \(2\/7\) shown PNG 480x640 zoom=\d+%$/ },
  { what: 'next: the photo turned by EXIF', re: /^viewer "Hochformat\.jpg" \(3\/7\) shown JPEG 3000x4000 zoom=27%$/ },
  { what: 'previous: the portrait chart', re: /^viewer "Diagramm\.png" \(2\/7\) shown PNG 480x640 zoom=\d+%$/ },
  { what: 'BACK: the gallery at the chart',
    re: /^gallery tab=pictures folder="" focus="Diagramm\.png" \(2\/7\) picture( new)? PNG 480x640 thumb thumbs=7\/7$/ },
];

// ---- reading ---------------------------------------------------------------------------------------------------------
// a log's lines without their time: the simulator's "[   12.345] text", the console's "18:21:25 +   40.418  text"
function readLog(file) {
  if (!fs.existsSync(file)) fail(`no ${file}`);
  return fs.readFileSync(file, 'utf8').split('\n').map((l) => l.replace(/^(?:\[\s*[\d.]+\]|\d\d:\d\d:\d\d \+\s*[\d.]+)\s+/, ''));
}

function shotsOf(lines, dir) {
  const out = [];
  for (const l of lines) {
    const m = /^ui: shot (.+?\.(?:png|bmp)) of (.*?)( - failed)?$/.exec(l);
    if (m) out.push({ file: path.join(dir, path.basename(m[1])), view: m[2], failed: !!m[3] });
  }
  return out;
}

// a 24-bit BMP (render_rsx.c: bottom-up, rows padded to 4 bytes, B G R) -> { w, h, px } RGB top-down
function readBmp(file) {
  const d = fs.readFileSync(file);
  if (d.toString('latin1', 0, 2) !== 'BM') throw new Error(`${file}: not a BMP`);
  const off = d.readUInt32LE(10), w = d.readInt32LE(18), hh = d.readInt32LE(22), bpp = d.readUInt16LE(28);
  if (bpp !== 24 || w <= 0 || hh === 0) throw new Error(`${file}: BMP ${w} x ${hh} at ${bpp} bits not read here`);
  const h = Math.abs(hh), row = (w * 3 + 3) & ~3, px = Buffer.alloc(w * h * 3);
  if (d.length < off + row * h) throw new Error(`${file}: cut short`);
  for (let y = 0; y < h; y++) {
    const s = off + (hh > 0 ? h - 1 - y : y) * row;
    for (let x = 0; x < w; x++) {
      px[(y * w + x) * 3] = d[s + x * 3 + 2];
      px[(y * w + x) * 3 + 1] = d[s + x * 3 + 1];
      px[(y * w + x) * 3 + 2] = d[s + x * 3];
    }
  }
  return { w, h, px };
}

// ---- comparing ------------------------------------------------------------------------------------------------------
// each channel minus its (2r + 1) x (2r + 1) box average (by an integral image; clipped at the frame's edges)
function highpass(img, r) {
  const { w, h, px } = img, out = new Float32Array(w * h * 3), S = new Float64Array((w + 1) * (h + 1));
  for (let c = 0; c < 3; c++) {
    for (let y = 0; y < h; y++) {
      let row = 0;
      for (let x = 0; x < w; x++) {
        row += px[(y * w + x) * 3 + c];
        S[(y + 1) * (w + 1) + x + 1] = S[y * (w + 1) + x + 1] + row;
      }
    }
    for (let y = 0; y < h; y++) {
      const y0 = Math.max(0, y - r), y1 = Math.min(h, y + r + 1);
      for (let x = 0; x < w; x++) {
        const x0 = Math.max(0, x - r), x1 = Math.min(w, x + r + 1);
        const sum = S[y1 * (w + 1) + x1] - S[y0 * (w + 1) + x1] - S[y1 * (w + 1) + x0] + S[y0 * (w + 1) + x0];
        out[(y * w + x) * 3 + c] = px[(y * w + x) * 3 + c] - sum / ((x1 - x0) * (y1 - y0));
      }
    }
  }
  return out;
}

// a (the simulator's) against b (RPCS3's) under the tolerance t, the clock left out: { mad, far, block, why }
function compare(a, b, t) {
  if (a.w !== b.w || a.h !== b.h) return { mad: 0, far: 0, block: { mean: 0, x: 0, y: 0 }, why: `${b.w} x ${b.h} against ${a.w} x ${a.h}` };
  const k = a.w / 1920, mask = CLOCK.map((v) => Math.round(v * k));
  const P = t.hp ? highpass(a, Math.round(t.hp * k)) : a.px, Q = t.hp ? highpass(b, Math.round(t.hp * k)) : b.px;
  const bw = Math.ceil(a.w / BLOCK), bh = Math.ceil(a.h / BLOCK);
  const bsum = new Float64Array(bw * bh), bn = new Uint32Array(bw * bh);
  let sum = 0, n = 0, far = 0;
  for (let y = 0; y < a.h; y++) {
    for (let x = 0; x < a.w; x++) {
      if (x >= mask[0] && x < mask[2] && y >= mask[1] && y < mask[3]) continue;
      const i = (y * a.w + x) * 3;
      const d0 = Math.abs(P[i] - Q[i]), d1 = Math.abs(P[i + 1] - Q[i + 1]), d2 = Math.abs(P[i + 2] - Q[i + 2]);
      const d = (d0 + d1 + d2) / 3, bi = Math.floor(y / BLOCK) * bw + Math.floor(x / BLOCK);
      sum += d;
      n++;
      if (Math.max(d0, d1, d2) > FAR) far++;
      bsum[bi] += d;
      bn[bi]++;
    }
  }
  const block = { mean: 0, x: 0, y: 0 };
  for (let i = 0; i < bw * bh; i++) {
    if (bn[i] < (BLOCK * BLOCK) / 4) continue;     // (the frame's last column / row of blocks: whole ones only)
    const m = bsum[i] / bn[i];
    if (m > block.mean) Object.assign(block, { mean: m, x: (i % bw) * BLOCK, y: Math.floor(i / bw) * BLOCK });
  }
  const r = { mad: sum / n, far: far / n, block }, why = [];
  if (r.mad > t.mad) why.push(`mean difference ${r.mad.toFixed(2)} levels (at most ${t.mad})`);
  if (r.far > t.far) why.push(`${(100 * r.far).toFixed(2)} % of the pixels more than ${FAR} levels apart (at most ${100 * t.far} %)`);
  if (block.mean > t.block) why.push(`the block at ${block.x},${block.y} differs by ${block.mean.toFixed(1)} levels (at most ${t.block})`);
  if (why.length) r.why = why.join('; ');
  return r;
}
const said = (r) => `mean ${r.mad.toFixed(2)}, ${(100 * r.far).toFixed(3)} % > ${FAR}, worst block ${r.block.mean.toFixed(1)} at ${r.block.x},${r.block.y}`;
const kindOf = (view) => (/^viewer /.test(view) ? 'viewer' : 'gallery');

// ---- the states -----------------------------------------------------------------------------------------------------
const simLines = readLog(path.join(O, 'sim', 'log.txt')), psLines = readLog(path.join(O, 'rpcs3', 'log.txt'));
const sim = shotsOf(simLines, path.join(O, 'sim', 'shots')), ps = shotsOf(psLines, path.join(O, 'rpcs3'));
if (sim.length !== WANT.length) fail(`the simulator's log has ${sim.length} shots, not ${WANT.length}`);
if (ps.length !== WANT.length) fail(`RPCS3's log has ${ps.length} shots, not ${WANT.length}`);
function statesWhy(a, b) {
  for (let i = 0; i < WANT.length; i++) {
    if (a[i].failed || b[i].failed) return `shot ${i + 1} (${WANT[i].what}) failed to be written`;
    if (!WANT[i].re.test(a[i].view)) return `the simulator's shot ${i + 1} shows "${a[i].view}", not ${WANT[i].what} (${WANT[i].re})`;
    if (b[i].view !== a[i].view) return `RPCS3's shot ${i + 1} shows "${b[i].view}", the simulator's "${a[i].view}"`;
  }
  return '';
}
let why = statesWhy(sim, ps);
if (why) fail(why);

// ---- the screens ----------------------------------------------------------------------------------------------------
const imgs = [];
const lines = [];
for (let i = 0; i < WANT.length; i++) {
  let a, b;
  try {
    a = readPng(sim[i].file);
    b = readBmp(ps[i].file);
  } catch (e) {
    fail(`shot ${i + 1}: ${e.message}`);
  }
  const kind = kindOf(sim[i].view), r = compare(a, b, TOL[kind]);
  if (r.why) {
    const diff = path.join(O, `diff-${i + 1}.png`), px = Buffer.alloc(a.px.length);
    for (let j = 0; j < px.length; j++) px[j] = Math.min(255, 4 * Math.abs(a.px[j] - b.px[j]));
    writePng(diff, a.w, a.h, px);
    fail(`shot ${i + 1} (${WANT[i].what}, ${kind}): ${r.why} - ${said(r)}; the difference x 4: ${diff}`);
  }
  imgs.push({ a, b });
  lines.push(`  ${i + 1}. ${WANT[i].what} (${kind}${TOL[kind].hp ? ', the slow variations taken away' : ''}): ${said(r)}`);
}

// ---- the negative controls ------------------------------------------------------------------------------------------
const controls = [];
function plant(what, a, b, kind) {
  const r = compare(a, b, TOL[kind]);
  if (!r.why) fail(`negative control "${what}" was not found different (${said(r)})`);
  controls.push(`${what}: ${r.why}`);
}
{
  const { a, b } = imgs[1], swap = Buffer.from(b.px), flip = Buffer.alloc(b.px.length);
  for (let j = 0; j < swap.length; j += 3) { swap[j] = b.px[j + 2]; swap[j + 2] = b.px[j]; }
  plant('red and blue swapped', a, { ...b, px: swap }, 'viewer');
  for (let y = 0; y < b.h; y++) b.px.copy(flip, (b.h - 1 - y) * b.w * 3, y * b.w * 3, (y + 1) * b.w * 3);
  plant('upside down', a, { ...b, px: flip }, 'viewer');
  plant('the wrong neighbour', imgs[2].a, b, 'viewer');
}
{
  // the gallery: the third card (x 96 + 2 x 350.4, the first row at y 316, 326 x 184; its face where the thumbnail
  // goes) painted in the colour of its face's top-left corner
  const { a, b } = imgs[0], px = Buffer.from(b.px), k = b.w / 1920;
  const x0 = Math.round((96 + 2 * 350.4 + 12) * k), x1 = Math.round((96 + 2 * 350.4 + 314) * k);
  const y0 = Math.round((316 + 12) * k), y1 = Math.round((316 + 172) * k), c = (y0 * b.w + x0) * 3;
  for (let y = y0; y < y1; y++) for (let x = x0; x < x1; x++) b.px.copy(px, (y * b.w + x) * 3, c, c + 3);
  plant('a card without its thumbnail', a, { ...b, px }, 'gallery');
}
{
  const shifted = ps.slice(1).concat(ps[0]);
  if (!statesWhy(sim, shifted)) fail('negative control "the views shifted by one shot" passed');
  controls.push('the views shifted by one shot: found');
}

// ---- RPCS3's log ----------------------------------------------------------------------------------------------------
const guard = psLines.filter((l) => /^image: GUARD /.test(l));
if (guard.length) fail(`a picture on the UI thread in RPCS3: ${guard[0]}`);
const refused = psLines.filter((l) => /^ui: (viewer|thumbs): .*: no texture|^render_rsx: no (local memory|\d+ KB of local)|^render: no texture slot/.test(l));
if (refused.length) fail(`a texture was refused in RPCS3: ${refused[0]}`);
const thumbs = psLines.filter((l) => /^ui: thumbs: ".*" \d+ x \d+ (made|from the cache) in \d+ ms$/.test(l));
const decodes = psLines.filter((l) => /^ui: viewer: \w+ ".*" \d+ x \d+ \(.*\) decoded in \d+ ms$/.test(l));
const onScreen = psLines.filter((l) => /^ui: viewer: \w+ ".*" \d+ x \d+ on screen: /.test(l));
const rsxTex = psLines.filter((l) => /^render_rsx: texture \d+ x \d+ /.test(l));
const most = psLines.find((l) => /^ui: pictures: the most textures at once: /.test(l));
if (thumbs.length < 6) fail(`RPCS3's log has ${thumbs.length} thumbnails made, not the 6 good pictures' (of 7: one is broken)`);
if (!decodes.some((l) => /^ui: viewer: fit "Costa Rica\.jpg" 1440 x 1080 \(JPEG 4000 x 3000\) decoded in/.test(l)))
  fail('RPCS3\'s log has no fit decode of the photo at 1440 x 1080');
if (!most) fail('RPCS3\'s log has no "the most textures at once" line (the pictures did not shut down)');
const ms = (l) => Number(/ in (\d+) ms$/.exec(l)[1]);
const photo = decodes.filter((l) => /^ui: viewer: fit "Costa Rica\.jpg"/.test(l)).map(ms);

fs.writeFileSync(path.join(O, 'times.txt'), ['thumbnails:', ...thumbs, 'viewer decodes:', ...decodes, 'on screen:', ...onScreen,
  'RSX textures:', ...rsxTex, most, ''].join('\n'));
console.log('the screens (RPCS3 against the simulator, the clock left out):');
for (const l of lines) console.log(l);
for (const [kind, t] of Object.entries(TOL))
  console.log(`the tolerance, ${kind}${t.hp ? ` (each channel minus its ${2 * t.hp + 1} x ${2 * t.hp + 1} box average)` : ''}: mean <= ${t.mad} levels, <= ${100 * t.far} % of the pixels > ${FAR} levels apart, every ${BLOCK} x ${BLOCK} block's mean <= ${t.block}`);
console.log('negative controls (found different):');
for (const l of controls) console.log(`  ${l}`);
console.log('RPCS3 (its timing says nothing about the console\'s):');
for (const l of thumbs) console.log(`  ${l}`);
for (const l of decodes) console.log(`  ${l}`);
for (const l of onScreen) console.log(`  ${l}`);
console.log(`  ${rsxTex.length} textures of 64 KB or more made in the RSX's local memory (the fonts' and icons' included); ${most}`);
console.log(`${TOKEN} OK (6 states equal, the screens within the tolerance, ${controls.length} negative controls found; the photo decoded in ${photo.join(' / ')} ms, ${thumbs.length} thumbnails, ${rsxTex.length} textures of 64 KB or more)`);
