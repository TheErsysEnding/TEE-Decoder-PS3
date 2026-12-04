#!/usr/bin/env node
// check_assets.mjs - TEE Media Player PS3, gate G2 of leaf 1.1: the generated assets meet mp_font.h / mp_assets.h.
//
//   node player/assets/tools/check_assets.mjs
//
// The data is read as the program sees it: dump_assets.c is compiled (clang) with the C files of player/assets/gen
// through the real headers and dumps them; the PNGs are read from the files. The contract's numbers come from the
// headers themselves: the character set from mp_font.h's comment, the icon names and the sounds' length limits from
// mp_assets.h. Checked:
//   fonts:  MP_FONT_COUNT faces; every code point of the character set (and U+FFFD); glyphs sorted, unique; cells
//           inside the atlas, not overlapping (a cell may be shared by identical glyphs), each non-blank glyph with an
//           edge (texels >= 128 and < 128) and clear of the cell's border; sane metrics (ascent / descent / gap,
//           cap height, advances; a monospaced face's advances all equal); kerning sorted by (left, right), unique,
//           between glyphs of the face, small; Lato's kerning present; atlases at most 1024 x 1024;
//   icons:  every MP_ICON_* cell - mp_assets.h's and, since V0.0.2, those of gen/mp_icons_more.h beyond its
//           MP_ICON_COUNT - inside the atlas, not overlapping, with an edge and a clear border; cell 64 .. 96;
//   sounds: every MP_SND_* of mp_assets.h (the 7 of V0.0.1 at least, in their order) within its length, peak at most -1 dBFS, first and last frame exactly zero and reached by
//           fades (the first half millisecond under a quarter of the peak - an attack of about 1.5 ms or more - and the
//           last under a twentieth), no DC offset;
//   images: ICON0.PNG 320 x 176 and PIC1.PNG 1920 x 1080 valid PNGs (signature, chunk CRCs, IHDR, IDAT inflating to
//           the image's size with valid filter bytes, IEND).
// Negative control: the same checks run on copies with planted faults (a missing glyph, unsorted glyphs / kerning,
// a too-large atlas, a cell outside the atlas, a blank glyph, a sound too long / too loud / not ending at zero / cut
// in hard, a blank icon, a PNG of the wrong size / with a bad CRC, ...); each must be caught, or the check fails.
// Prints ASSETS CHECK OK when the real assets pass and every planted fault is caught.

import { spawnSync } from "node:child_process";
import { existsSync, mkdtempSync, readFileSync, rmSync } from "node:fs";
import { tmpdir } from "node:os";
import { dirname, join } from "node:path";
import { fileURLToPath } from "node:url";
import { inflateSync } from "node:zlib";

const TOOLS = dirname(fileURLToPath(import.meta.url));
const ASSETS = dirname(TOOLS);
const GEN = join(ASSETS, "gen");
const CORE = join(ASSETS, "..", "src", "core");
const GEN_C = ["mp_font_regular.c", "mp_font_light.c", "mp_font_bold.c", "mp_font_mono.c", "mp_fonts.c", "mp_icons.c",
  "mp_sounds.c"];
const V001_SOUNDS = ["MP_SND_MOVE", "MP_SND_SELECT", "MP_SND_BACK", "MP_SND_ERROR", "MP_SND_PLAY", "MP_SND_TOGGLE",
  "MP_SND_STARTUP"];

const hex = (v) => "U+" + v.toString(16).toUpperCase().padStart(4, "0");

// ---- the contract, read from the headers ------------------------------------------------------------------------

function contract() {
  const font_h = readFileSync(join(CORE, "mp_font.h"), "utf8");
  const assets_h = readFileSync(join(CORE, "mp_assets.h"), "utf8");
  // mp_font.h: "/* the character set every face has: U+0020 - U+007E, ... */"
  const m = font_h.match(/\/\*\s*the character set every face has:([\s\S]*?)\*\//);
  if (!m) throw new Error("mp_font.h: no character set comment");
  let text = m[1];
  const set = new Set();
  for (const r of text.matchAll(/U\+([0-9A-Fa-f]{4,6})\s*-\s*U\+([0-9A-Fa-f]{4,6})/g)) {
    const a = parseInt(r[1], 16), b = parseInt(r[2], 16);
    for (let c = a; c <= b; c++) set.add(c);
  }
  text = text.replace(/U\+([0-9A-Fa-f]{4,6})\s*-\s*U\+([0-9A-Fa-f]{4,6})/g, " ");
  for (const s of text.matchAll(/U\+([0-9A-Fa-f]{4,6})/g)) set.add(parseInt(s[1], 16));
  const charset = [...set].sort((a, b) => a - b);
  if (!set.has(0xfffd) || charset.length < 300) throw new Error("mp_font.h: the character set does not parse");
  // mp_assets.h: the sounds and their limits: "MP_SND_MOVE = 0,     /* ... (< 60 ms) */"
  const sounds = [];
  for (const s of assets_h.matchAll(/(MP_SND_[A-Z_]+)\s*(?:=\s*\d+\s*)?,\s*\/\*([^*]*)\*\//g)) {
    const lim = s[2].match(/\(<\s*([\d.]+)\s*(ms|s)\)/);
    if (!lim) throw new Error(`mp_assets.h: no length limit for ${s[1]}`);
    sounds.push({ id: s[1], limit_s: parseFloat(lim[1]) / (lim[2] === "ms" ? 1000 : 1) });
  }
  // the icon enum, in order; then the V0.0.2 icons of gen/mp_icons_more.h beyond MP_ICON_COUNT
  const e = assets_h.match(/enum\s*\{\s*(MP_ICON_USB[\s\S]*?)MP_ICON_COUNT/);
  if (!e) throw new Error("mp_assets.h: no icon enum");
  const icons = [...e[1].replace(/\/\*[\s\S]*?\*\//g, "").matchAll(/(MP_ICON_[A-Z_]+)/g)].map((x) => x[1]);
  const more_h = readFileSync(join(GEN, "mp_icons_more.h"), "utf8");
  const em = more_h.match(/enum\s*\{\s*(MP_ICON_[A-Z_]+\s*=\s*MP_ICON_COUNT[\s\S]*?)MP_ICON_ALL_COUNT/);
  if (!em) throw new Error("gen/mp_icons_more.h: no icon enum");
  const more = [...em[1].replace(/\/\*[\s\S]*?\*\//g, "").replace(/=\s*MP_ICON_COUNT/, "")
    .matchAll(/(MP_ICON_[A-Z_]+)/g)].map((x) => x[1]);
  if (sounds.length < 7 || V001_SOUNDS.some((id, i) => sounds[i].id !== id) || icons.length < 10 || more.length < 1)
    throw new Error("mp_assets.h / mp_icons_more.h: the enums do not parse");
  if (more.some((id) => icons.includes(id))) throw new Error("mp_icons_more.h names an icon mp_assets.h has");
  return { charset, sounds, icons: [...icons, ...more], base_icons: icons.length };
}

// ---- reading the data --------------------------------------------------------------------------------------------

function dump() {
  for (const f of GEN_C) if (!existsSync(join(GEN, f))) throw new Error(`player/assets/gen/${f} is missing`);
  const tmp = mkdtempSync(join(tmpdir(), "tee-check-assets-"));
  try {
    const exe = join(tmp, "dump_assets"), out = join(tmp, "assets.json");
    const cc = spawnSync("clang", ["-std=gnu99", "-O0", "-Wall", "-Wextra", "-Werror", "-I", CORE, "-I", GEN, "-o", exe,
      join(TOOLS, "dump_assets.c"), ...GEN_C.map((f) => join(GEN, f))], { encoding: "utf8" });
    if (cc.status !== 0) throw new Error("dump_assets does not compile:\n" + cc.stderr);
    const run = spawnSync(exe, [out], { encoding: "utf8" });
    if (run.status !== 0) throw new Error("dump_assets failed:\n" + run.stderr);
    const j = JSON.parse(readFileSync(out, "utf8"));
    for (const f of j.fonts) if (f) f.atlas = new Uint8Array(Buffer.from(f.atlas, "base64"));
    j.icons.atlas = new Uint8Array(Buffer.from(j.icons.atlas, "base64"));
    for (const s of j.sounds) {
      const b = Buffer.from(s.pcm, "base64");
      const pcm = new Int16Array(b.length / 2);
      for (let i = 0; i < pcm.length; i++) pcm[i] = b.readInt16LE(2 * i);
      s.pcm = pcm;
    }
    j.png = { icon0: readFileSync(join(GEN, "ICON0.PNG")), pic1: readFileSync(join(GEN, "PIC1.PNG")) };
    return j;
  } finally {
    rmSync(tmp, { recursive: true, force: true });
  }
}

// ---- PNG -------------------------------------------------------------------------------------------------------

const CRC_TABLE = (() => {
  const t = new Uint32Array(256);
  for (let n = 0; n < 256; n++) {
    let c = n;
    for (let k = 0; k < 8; k++) c = c & 1 ? 0xedb88320 ^ (c >>> 1) : c >>> 1;
    t[n] = c >>> 0;
  }
  return t;
})();
function crc32(buf) {
  let c = 0xffffffff;
  for (let i = 0; i < buf.length; i++) c = CRC_TABLE[(c ^ buf[i]) & 255] ^ (c >>> 8);
  return (c ^ 0xffffffff) >>> 0;
}

function checkPng(name, buf, w, h, fail) {
  const sig = [0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a];
  if (buf.length < 8 || sig.some((v, i) => buf[i] !== v)) return fail("png", `${name}: no PNG signature`);
  let p = 8, ihdr = null, idat = [], iend = false, first = true;
  while (p + 12 <= buf.length) {
    const len = buf.readUInt32BE(p), type = buf.toString("latin1", p + 4, p + 8);
    if (p + 12 + len > buf.length) return fail("png", `${name}: chunk ${type} runs past the end`);
    const crc = buf.readUInt32BE(p + 8 + len);
    if (crc32(buf.subarray(p + 4, p + 8 + len)) !== crc) return fail("png-crc", `${name}: chunk ${type} CRC`);
    if (first && type !== "IHDR") return fail("png", `${name}: IHDR is not the first chunk`);
    first = false;
    if (type === "IHDR") ihdr = buf.subarray(p + 8, p + 8 + len);
    else if (type === "IDAT") idat.push(buf.subarray(p + 8, p + 8 + len));
    else if (type === "IEND") { iend = true; p += 12 + len; break; }
    p += 12 + len;
  }
  if (!ihdr || ihdr.length !== 13) return fail("png", `${name}: no IHDR`);
  if (!iend || p !== buf.length) return fail("png", `${name}: no IEND at the end`);
  const iw = ihdr.readUInt32BE(0), ih = ihdr.readUInt32BE(4), depth = ihdr[8], ctype = ihdr[9];
  if (iw !== w || ih !== h) return fail("png-size", `${name}: ${iw} x ${ih}, not ${w} x ${h}`);
  if (depth !== 8 || (ctype !== 2 && ctype !== 6) || ihdr[10] !== 0 || ihdr[11] !== 0 || ihdr[12] !== 0)
    return fail("png", `${name}: not 8-bit RGB / RGBA, deflate, not interlaced`);
  let raw;
  try {
    raw = inflateSync(Buffer.concat(idat));
  } catch (e) {
    return fail("png", `${name}: IDAT does not inflate (${e.message})`);
  }
  const row = 1 + iw * (ctype === 6 ? 4 : 3);
  if (raw.length !== row * ih) return fail("png", `${name}: IDAT holds ${raw.length} bytes, not ${row * ih}`);
  for (let y = 0; y < ih; y++) if (raw[y * row] > 4) return fail("png", `${name}: row ${y} has filter ${raw[y * row]}`);
}

// ---- the checks ----------------------------------------------------------------------------------------------------

const PEAK_MAX = Math.floor(32767 * Math.pow(10, -1 / 20));   // -1 dBFS

function hasEdge(atlas, aw, x, y, w, h) {
  let hi = 0, lo = 0;
  for (let j = 0; j < h; j++)
    for (let i = 0; i < w; i++) {
      const v = atlas[(y + j) * aw + x + i];
      if (v >= 128) hi++; else lo++;
    }
  return hi > 0 && lo > 0;
}

function borderMax(atlas, aw, x, y, w, h) {
  let m = 0;
  for (let i = 0; i < w; i++) m = Math.max(m, atlas[y * aw + x + i], atlas[(y + h - 1) * aw + x + i]);
  for (let j = 0; j < h; j++) m = Math.max(m, atlas[(y + j) * aw + x], atlas[(y + j) * aw + x + w - 1]);
  return m;
}

function overlaps(rects, what, fail) {
  const r = rects.filter((q) => q.w > 0 && q.h > 0).sort((a, b) => a.x - b.x || a.y - b.y);
  for (let i = 0; i < r.length; i++)
    for (let j = i + 1; j < r.length && r[j].x < r[i].x + r[i].w; j++) {
      const a = r[i], b = r[j];
      const same = a.x === b.x && a.y === b.y && a.w === b.w && a.h === b.h;
      if (!same && a.y < b.y + b.h && b.y < a.y + a.h) {
        fail("overlap", `${what}: cells of ${a.name} and ${b.name} overlap`);
        return;
      }
    }
}

function checkFont(fi, f, C, fail) {
  const tag = `font ${fi} (${f && f.name})`;
  if (!f) return fail("font", `font ${fi}: missing (NULL)`);
  if (typeof f.name !== "string" || !f.name.length) fail("font", `${tag}: no name`);
  if (!(f.atlas_w > 0 && f.atlas_h > 0 && f.atlas_w <= 1024 && f.atlas_h <= 1024))
    fail("atlas-size", `${tag}: atlas ${f.atlas_w} x ${f.atlas_h} not within 1 .. 1024`);
  if (f.atlas.length !== f.atlas_w * f.atlas_h) return fail("font", `${tag}: atlas holds ${f.atlas.length} texels`);
  if (!(f.base_size >= 16 && f.base_size <= 128)) fail("metrics", `${tag}: base size ${f.base_size}`);
  if (!(f.spread >= 2 && f.spread <= 32 && f.spread * 2 < f.base_size)) fail("metrics", `${tag}: spread ${f.spread}`);
  const B = f.base_size;
  if (!(f.ascent > 0.6 * B && f.ascent < 1.3 * B)) fail("metrics", `${tag}: ascent ${f.ascent}`);
  if (!(f.descent > 0.1 * B && f.descent < 0.5 * B)) fail("metrics", `${tag}: descent ${f.descent}`);
  if (!(f.line_gap >= 0 && f.line_gap < 0.5 * B)) fail("metrics", `${tag}: line gap ${f.line_gap}`);
  const lh = f.ascent + f.descent + f.line_gap;
  if (!(lh >= 1.0 * B && lh <= 1.6 * B)) fail("metrics", `${tag}: line height ${lh} for ${B} px an em`);
  if (f.glyphs.length !== f.nglyphs) fail("font", `${tag}: nglyphs ${f.nglyphs} but ${f.glyphs.length} glyphs`);
  // sorted, unique
  for (let i = 1; i < f.glyphs.length; i++)
    if (!(f.glyphs[i][0] > f.glyphs[i - 1][0])) {
      fail("glyph-order", `${tag}: glyphs not sorted at ${hex(f.glyphs[i][0])}`);
      break;
    }
  const byCp = new Map(f.glyphs.map((g) => [g[0], g]));
  const missing = C.charset.filter((c) => !byCp.has(c));
  if (missing.length) fail("charset", `${tag}: missing ${missing.slice(0, 8).map(hex).join(" ")}` +
    (missing.length > 8 ? ` and ${missing.length - 8} more` : ""));
  const rects = [];
  const blankOk = new Set([0x20, 0xa0]);
  let advances = new Set();
  for (const g of f.glyphs) {
    const [cp, x, y, w, h, left, top, adv] = g;
    const id = `${tag} ${hex(cp)}`;
    advances.add(adv);
    if (!(adv > 0 && adv <= 3 * B * 64)) fail("metrics", `${id}: advance ${adv}`);
    if (w === 0 || h === 0) {
      if (!blankOk.has(cp)) fail("blank", `${id}: empty cell`);
      continue;
    }
    if (x + w > f.atlas_w || y + h > f.atlas_h) { fail("cell", `${id}: cell outside the atlas`); continue; }
    if (w < 2 * f.spread + 1 || h < 2 * f.spread + 1 || w > 3 * B + 2 * f.spread || h > 2.5 * B + 2 * f.spread)
      fail("cell", `${id}: cell ${w} x ${h}`);
    if (Math.abs(left) > B || top > 1.6 * B + f.spread || top - h < -B - f.spread)
      fail("metrics", `${id}: cell at left ${left} top ${top}`);
    if (!hasEdge(f.atlas, f.atlas_w, x, y, w, h)) fail("blank", `${id}: no edge in its cell`);
    else if (borderMax(f.atlas, f.atlas_w, x, y, w, h) >= 128) fail("clipped", `${id}: the glyph touches its cell's border`);
    rects.push({ x, y, w, h, name: hex(cp) });
  }
  overlaps(rects, tag, fail);
  // cap height from H: its cell's top less the spread
  const H = byCp.get(0x48);
  if (H && !(H[6] - f.spread > 0.55 * B && H[6] - f.spread < 0.85 * B)) fail("metrics", `${tag}: cap height ${H[6] - f.spread}`);
  if (/mono|code/i.test(f.name) && advances.size !== 1) fail("mono", `${tag}: a monospaced face with ${advances.size} advances`);
  // kerning
  if (f.kern.length !== f.nkern) fail("kern", `${tag}: nkern ${f.nkern} but ${f.kern.length} pairs`);
  for (let i = 0; i < f.kern.length; i++) {
    const [l, r, a] = f.kern[i];
    if (i) {
      const [pl, pr] = f.kern[i - 1];
      if (!(l > pl || (l === pl && r > pr))) { fail("kern-order", `${tag}: kerning not sorted at ${hex(l)} ${hex(r)}`); break; }
    }
    if (!byCp.has(l) || !byCp.has(r)) { fail("kern", `${tag}: kerning pair ${hex(l)} ${hex(r)} outside the face`); break; }
    if (a === 0 || Math.abs(a) > 0.5 * B * 64) { fail("kern", `${tag}: kerning ${hex(l)} ${hex(r)} = ${a}`); break; }
  }
  if (/lato/i.test(f.name)) {
    if (f.kern.length < 1000) fail("kern", `${tag}: only ${f.kern.length} kerning pairs (Lato has a 'kern' table)`);
    const av = f.kern.find((k) => k[0] === 0x41 && k[1] === 0x56);
    if (!av || av[2] >= 0) fail("kern", `${tag}: no negative kerning for "AV"`);
  }
}

function checkIcons(ic, C, fail) {
  if (ic.pos.length !== C.icons.length) fail("icons", `icons: ${ic.pos.length} positions for ${C.icons.length} icons`);
  if (!(ic.atlas_w > 0 && ic.atlas_h > 0 && ic.atlas_w <= 1024 && ic.atlas_h <= 1024))
    fail("atlas-size", `icons: atlas ${ic.atlas_w} x ${ic.atlas_h}`);
  if (ic.atlas.length !== ic.atlas_w * ic.atlas_h) return fail("icons", `icons: atlas holds ${ic.atlas.length} texels`);
  if (!(ic.cell >= 64 && ic.cell <= 96)) fail("icons", `icons: cell ${ic.cell}`);
  if (!(ic.spread >= 4 && ic.spread <= 16)) fail("icons", `icons: spread ${ic.spread}`);
  const rects = [];
  ic.pos.forEach(([x, y], i) => {
    const id = `icon ${C.icons[i] || i}`;
    if (x + ic.cell > ic.atlas_w || y + ic.cell > ic.atlas_h) return fail("cell", `${id}: cell outside the atlas`);
    if (!hasEdge(ic.atlas, ic.atlas_w, x, y, ic.cell, ic.cell)) return fail("blank", `${id}: no edge in its cell`);
    if (borderMax(ic.atlas, ic.atlas_w, x, y, ic.cell, ic.cell) > 8) fail("clipped", `${id}: its field reaches the cell's border`);
    rects.push({ x, y, w: ic.cell, h: ic.cell, name: C.icons[i] });
  });
  const keys = new Set(rects.map((r) => `${r.x},${r.y}`));
  if (keys.size !== rects.length) fail("overlap", "icons: two icons share a cell");
  overlaps(rects, "icons", fail);
}

function checkSounds(snds, C, fail) {
  if (snds.length !== C.sounds.length) fail("sounds", `sounds: ${snds.length} for ${C.sounds.length} ids`);
  const names = new Set();
  snds.forEach((s, i) => {
    const id = `sound ${C.sounds[i] ? C.sounds[i].id : i} (${s.name})`;
    if (!s.name || names.has(s.name)) fail("sounds", `${id}: name missing or repeated`);
    names.add(s.name);
    if (!(s.frames > 0) || s.pcm.length !== s.frames * 2) return fail("sounds", `${id}: ${s.frames} frames, ${s.pcm.length} samples`);
    const limit = C.sounds[i] ? C.sounds[i].limit_s * 48000 : 0;
    if (!(s.frames < limit)) fail("length", `${id}: ${s.frames} frames, not under ${limit}`);
    let peak = 0, sum = 0;
    for (const v of s.pcm) { peak = Math.max(peak, Math.abs(v)); sum += v; }
    if (peak > PEAK_MAX) fail("peak", `${id}: peak ${peak} above -1 dBFS (${PEAK_MAX})`);
    if (peak < 300) fail("peak", `${id}: nearly silent (peak ${peak})`);
    const n = s.pcm.length;
    if (s.pcm[0] !== 0 || s.pcm[1] !== 0) fail("ends", `${id}: does not start at zero`);
    if (s.pcm[n - 2] !== 0 || s.pcm[n - 1] !== 0) fail("ends", `${id}: does not end at zero`);
    // the first and last half millisecond: a fade, not a cut that happens to hit zero
    const q = 24;
    let head = 0, tail = 0;
    for (let k = 0; k < Math.min(q, s.frames); k++) {
      head = Math.max(head, Math.abs(s.pcm[2 * k]), Math.abs(s.pcm[2 * k + 1]));
      tail = Math.max(tail, Math.abs(s.pcm[n - 2 - 2 * k]), Math.abs(s.pcm[n - 1 - 2 * k]));
    }
    if (head > 0.25 * peak) fail("fade", `${id}: starts abruptly (${head} within 0.5 ms)`);
    if (tail > 0.05 * peak) fail("fade", `${id}: ends abruptly (${tail} within the last 0.5 ms)`);
    if (Math.abs(sum / n) > 0.01 * 32767) fail("dc", `${id}: DC offset ${(sum / n).toFixed(1)}`);
  });
}

function check(d, C) {
  const fails = [];
  const fail = (kind, msg) => { fails.push({ kind, msg }); };
  if (d.font_count !== 4 || d.fonts.length !== 4) fail("font", `${d.fonts.length} faces, MP_FONT_COUNT ${d.font_count}`);
  d.fonts.forEach((f, i) => checkFont(i, f, C, fail));
  if (d.icon_count !== C.base_icons || d.icon_count + d.more_count !== C.icons.length)
    fail("icons", `MP_ICON_COUNT ${d.icon_count} + ${d.more_count} more, the headers name ${C.base_icons} + ${C.icons.length - C.base_icons}`);
  checkIcons(d.icons, C, fail);
  if (d.sound_count !== C.sounds.length) fail("sounds", `MP_SND_COUNT ${d.sound_count}`);
  checkSounds(d.sounds, C, fail);
  checkPng("ICON0.PNG", d.png.icon0, 320, 176, fail);
  checkPng("PIC1.PNG", d.png.pic1, 1920, 1080, fail);
  return fails;
}

// ---- negative control: planted faults ----------------------------------------------------------------------------

function clone(d) {
  const c = structuredClone({ ...d, png: null });
  c.png = { icon0: Buffer.from(d.png.icon0), pic1: Buffer.from(d.png.pic1) };
  return c;
}

function fixCrc(buf, off) {   // re-signs the chunk at off after a change
  const len = buf.readUInt32BE(off);
  buf.writeUInt32BE(crc32(buf.subarray(off + 4, off + 8 + len)), off + 8 + len);
}

const PLANTS = [
  ["charset", "a glyph removed", (d) => { const f = d.fonts[0]; f.glyphs = f.glyphs.filter((g) => g[0] !== 0xe4); f.nglyphs--; }],
  ["glyph-order", "two glyphs swapped", (d) => { const g = d.fonts[1].glyphs; [g[10], g[11]] = [g[11], g[10]]; }],
  ["kern-order", "two kerning pairs swapped", (d) => { const k = d.fonts[0].kern; [k[5], k[6]] = [k[6], k[5]]; }],
  ["kern", "a kerning pair outside the face", (d) => { d.fonts[2].kern[d.fonts[2].kern.length - 1][1] = 0x4e00; }],
  ["atlas-size", "an atlas 2048 wide", (d) => { const f = d.fonts[3]; f.atlas_w = 2048; f.atlas = new Uint8Array(2048 * f.atlas_h); }],
  ["cell", "a cell outside the atlas", (d) => { const f = d.fonts[0]; f.glyphs.find((g) => g[0] === 0x41)[1] = f.atlas_w - 3; }],
  ["blank", "a glyph's cell cleared", (d) => {
    const f = d.fonts[1], g = f.glyphs.find((q) => q[0] === 0x6d);
    for (let j = 0; j < g[4]; j++) f.atlas.fill(0, (g[2] + j) * f.atlas_w + g[1], (g[2] + j) * f.atlas_w + g[1] + g[3]);
  }],
  ["overlap", "two cells overlapping", (d) => {
    const f = d.fonts[0], a = f.glyphs.find((g) => g[0] === 0x42), b = f.glyphs.find((g) => g[0] === 0x43);
    b[1] = a[1] + 2; b[2] = a[2] + 2;
  }],
  ["metrics", "a descent of zero", (d) => { d.fonts[2].descent = 0; }],
  ["mono", "the monospaced face with one wider glyph", (d) => { d.fonts[3].glyphs[40][7] += 64; }],
  ["length", "a sound too long", (d) => {
    const s = d.sounds[0], n = 48000 * 2 * 0.1;
    const p = new Int16Array(s.pcm.length + n); p.set(s.pcm); s.pcm = p; s.frames += n / 2;
  }],
  ["peak", "a sound above -1 dBFS", (d) => { d.sounds[1].pcm[2000] = 32000; }],
  ["ends", "a sound not ending at zero", (d) => { const p = d.sounds[2].pcm; p[p.length - 1] = 5; }],
  ["fade", "a sound cut in hard", (d) => { const p = d.sounds[6].pcm; p[2] = 20000; p[3] = -20000; }],
  ["blank", "an icon cleared", (d) => {
    const ic = d.icons, [x, y] = ic.pos[5];
    for (let j = 0; j < ic.cell; j++) ic.atlas.fill(0, (y + j) * ic.atlas_w + x, (y + j) * ic.atlas_w + x + ic.cell);
  }],
  ["overlap", "two icons in one cell", (d) => { d.icons.pos[3] = [...d.icons.pos[4]]; }],
  ["blank", "a V0.0.2 icon cleared", (d) => {
    const ic = d.icons, [x, y] = ic.pos[ic.pos.length - 1];
    for (let j = 0; j < ic.cell; j++) ic.atlas.fill(0, (y + j) * ic.atlas_w + x, (y + j) * ic.atlas_w + x + ic.cell);
  }],
  ["overlap", "a V0.0.2 icon in a V0.0.1 icon's cell", (d) => { d.icons.pos[d.icons.pos.length - 2] = [...d.icons.pos[0]]; }],
  ["png-size", "ICON0 of the wrong size", (d) => { d.png.icon0.writeUInt32BE(321, 16); fixCrc(d.png.icon0, 8); }],
  ["png-crc", "PIC1 with a broken CRC", (d) => { const b = d.png.pic1; b[b.length - 20] ^= 0x55; }],
];

// ---- main --------------------------------------------------------------------------------------------------------

try {
  const C = contract();
  const d = dump();
  const fails = check(d, C);
  for (const f of fails) console.log(`FAIL [${f.kind}] ${f.msg}`);
  let caught = 0;
  for (const [kind, what, plant] of PLANTS) {
    const c = clone(d);
    plant(c);
    const got = check(c, C);
    if (got.some((f) => f.kind === kind)) caught++;
    else console.log(`NEGATIVE CONTROL NOT CAUGHT: ${what} (expected a ${kind} failure; got ${got.map((f) => f.kind).join(", ") || "none"})`);
  }
  const f0 = d.fonts.map((f) => `${f.name} ${f.atlas_w}x${f.atlas_h} ${f.nglyphs} glyphs ${f.nkern} pairs`).join("; ");
  console.log(`fonts: ${f0}`);
  console.log(`icons: ${d.icon_count} + ${d.more_count} (V0.0.2) in ${d.icons.atlas_w}x${d.icons.atlas_h}; sounds: ` +
    d.sounds.map((s) => `${s.name} ${(s.frames / 48).toFixed(1)} ms`).join(", "));
  console.log(`character set: ${C.charset.length} code points from mp_font.h; planted faults caught: ${caught} of ${PLANTS.length}`);
  if (fails.length || caught !== PLANTS.length) {
    console.log(`check_assets: ${fails.length} failure(s), ${PLANTS.length - caught} planted fault(s) missed`);
    process.exit(1);
  }
  console.log("ASSETS CHECK OK");
} catch (e) {
  console.log(`check_assets: ${e.message}`);
  process.exit(1);
}
