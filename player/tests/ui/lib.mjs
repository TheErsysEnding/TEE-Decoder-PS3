// lib.mjs - helpers of the UI's gates (leaf 1.7): run the simulator with a script, read its log, decode the PNG
// screenshots and the WAV of what it played. Node's standard library only.
import { spawn, spawnSync } from 'node:child_process';
import fs from 'node:fs';
import path from 'node:path';
import zlib from 'node:zlib';
import { fileURLToPath } from 'node:url';

export const HERE = path.dirname(fileURLToPath(import.meta.url));
export const ROOT = path.resolve(HERE, '../../..');
export const BUILD = path.join(HERE, 'build');
// (MP_SIM_BIN: another build of the simulator - a trial one; the gates take the Makefile's)
export const SIM = process.env.MP_SIM_BIN || path.join(BUILD, 'sim', 'mp_sim');
export const FIXTURE = path.join(BUILD, 'fixture');
export const VOLUMES = `${FIXTURE}/usb1=USB 1:usb;${FIXTURE}/hdd=:hdd`;
// V0.0.2: the media library where the console has it, on the fixture's internal disk; the music's probe fields
export const LIBRARY = '/dev_hdd0/TEE_mediaplayer';
export const LIBRARY_INFO = path.join(FIXTURE, 'info.tsv');

// the simulator's environment for a run: a script (MP_SIM_SCRIPT) or a test playlist (MP_SIM_PLAYLIST: the UI plays its
// entries - src/ui/ui_test.c - and the app ends after the last; its shots are test-NNN.png in the shot folder)
function simEnv({ script, playlist, shotDir, dataDir, display, wav, env = {} }) {
  fs.mkdirSync(shotDir, { recursive: true });
  fs.mkdirSync(dataDir, { recursive: true });
  const e = {
    ...process.env,
    MP_SIM_SCRIPT: script,
    MP_SIM_SHOT_DIR: shotDir,
    MP_SIM_DATA: dataDir,
    MP_SIM_VOLUMES: VOLUMES,
    MP_SIM_LIMIT_S: '300',
    MP_SIM_LIBRARY: LIBRARY,
    FAKE_LIBRARY_INFO: LIBRARY_INFO,
    ...env,
  };
  if (!script) delete e.MP_SIM_SCRIPT;
  if (playlist) e.MP_SIM_PLAYLIST = playlist; else delete e.MP_SIM_PLAYLIST;
  if (!env.MP_SIM_REALTIME) delete e.MP_SIM_REALTIME;
  if (display) e.MP_SIM_DISPLAY = display; else delete e.MP_SIM_DISPLAY;
  if (wav) e.MP_SIM_WAV = wav; else delete e.MP_SIM_WAV;
  return e;
}

// runs the simulator: script, shot folder, data folder, more environment; returns { rc, log, lines }
export function runSim(o) {
  const r = spawnSync(SIM, [], { env: simEnv(o), encoding: 'utf8', maxBuffer: 64 << 20, timeout: 600000 });
  const log = (r.stderr || '') + (r.stdout || '');
  if (o.logFile) fs.writeFileSync(o.logFile, log);
  return { rc: r.status, signal: r.signal, log, lines: log.split('\n') };
}

// one run, its log handed line by line to onLine(text, t) as it comes (t: the line's time in microseconds of the app's
// clock); resolves to { rc, signal, log, lines } - for tests that act while the app runs
export function runSimLive(o, onLine) {
  return new Promise((resolve) => {
    const p = spawn(SIM, [], { env: simEnv(o) });
    let log = '', part = '';
    const timer = setTimeout(() => p.kill('SIGKILL'), 600000);
    const take = (d) => {
      log += d;
      part += d;
      let i;
      while ((i = part.indexOf('\n')) >= 0) {
        const line = part.slice(0, i);
        part = part.slice(i + 1);
        const m = /^\[\s*(\d+)\.(\d{3})\] (.*)$/.exec(line);
        if (m) onLine(m[3], Number(m[1]) * 1000000 + Number(m[2]) * 1000);
      }
    };
    p.stdout.on('data', take);
    p.stderr.on('data', take);
    p.on('close', (rc, signal) => {
      clearTimeout(timer);
      if (o.logFile) fs.writeFileSync(o.logFile, log);
      resolve({ rc, signal, log, lines: log.split('\n') });
    });
  });
}

// the same, several at once: resolves to the results in order
export function runSims(list) {
  return Promise.all(list.map((o) => new Promise((resolve) => {
    const p = spawn(SIM, [], { env: simEnv(o) });
    let log = '';
    const timer = setTimeout(() => p.kill('SIGKILL'), 600000);
    p.stdout.on('data', (d) => { log += d; });
    p.stderr.on('data', (d) => { log += d; });
    p.on('close', (rc, signal) => {
      clearTimeout(timer);
      if (o.logFile) fs.writeFileSync(o.logFile, log);
      resolve({ rc, signal, log, lines: log.split('\n') });
    });
  })));
}

// "[   12.345] text" -> { t: microseconds, text }
export function parseLog(lines) {
  const out = [];
  for (const l of lines) {
    const m = /^\[\s*(\d+)\.(\d{3})\] (.*)$/.exec(l);
    if (m) out.push({ t: Number(m[1]) * 1000000 + Number(m[2]) * 1000, text: m[3] });
  }
  return out;
}

// the times (microseconds) at which a script's keys go down: [{ t, key, line, note }] (note: the line's comment)
export function scriptPresses(file) {
  const out = [];
  let t = 0;
  for (const raw of fs.readFileSync(file, 'utf8').split('\n')) {
    const line = raw.replace(/#.*/, '').trim(), note = (/#(.*)$/.exec(raw) || ['', ''])[1].trim();
    if (!line) continue;
    const [cmd, a, b] = line.split(/\s+/);
    if (cmd === 'wait') t += Number(a) * 1000;
    else if (cmd === 'press') { out.push({ t, key: a, line, note }); t += 50000; }
    else if (cmd === 'hold') { out.push({ t, key: a, line, note }); t += Number(b) * 1000; }
    else if (cmd === 'end') break;
  }
  return out;
}

// ---- PNG ---------------------------------------------------------------------------------------------------------------
export function readPng(file) {
  const d = fs.readFileSync(file);
  if (d.subarray(0, 8).toString('hex') !== '89504e470d0a1a0a') throw new Error(`${file}: not a PNG`);
  let p = 8, w = 0, h = 0, depth = 0, ctype = 0;
  const idat = [];
  while (p < d.length) {
    const len = d.readUInt32BE(p), type = d.toString('latin1', p + 4, p + 8), body = d.subarray(p + 8, p + 8 + len);
    if (type === 'IHDR') { w = body.readUInt32BE(0); h = body.readUInt32BE(4); depth = body[8]; ctype = body[9]; }
    else if (type === 'IDAT') idat.push(body);
    else if (type === 'IEND') break;
    p += 12 + len;
  }
  if (depth !== 8 || (ctype !== 2 && ctype !== 6)) throw new Error(`${file}: PNG type ${ctype}/${depth} not read here`);
  const ch = ctype === 6 ? 4 : 3, stride = w * ch, raw = zlib.inflateSync(Buffer.concat(idat));
  const px = Buffer.alloc(w * h * 3);
  let prev = Buffer.alloc(stride), cur = Buffer.alloc(stride);
  for (let y = 0; y < h; y++) {
    const f = raw[y * (stride + 1)], row = raw.subarray(y * (stride + 1) + 1, (y + 1) * (stride + 1));
    for (let i = 0; i < stride; i++) {
      const a = i >= ch ? cur[i - ch] : 0, b = prev[i], c = i >= ch ? prev[i - ch] : 0;
      let v = row[i];
      if (f === 1) v += a;
      else if (f === 2) v += b;
      else if (f === 3) v += (a + b) >> 1;
      else if (f === 4) { const q = a + b - c, pa = Math.abs(q - a), pb = Math.abs(q - b), pc = Math.abs(q - c); v += pa <= pb && pa <= pc ? a : pb <= pc ? b : c; }
      cur[i] = v & 255;
    }
    for (let x = 0; x < w; x++) for (let k = 0; k < 3; k++) px[(y * w + x) * 3 + k] = cur[x * ch + k];
    [prev, cur] = [cur, prev];
  }
  return { w, h, px };
}

// a PNG of an RGB image (for the negative controls)
export function writePng(file, w, h, px) {
  const raw = Buffer.alloc((w * 3 + 1) * h);
  for (let y = 0; y < h; y++) px.copy(raw, y * (w * 3 + 1) + 1, y * w * 3, (y + 1) * w * 3);
  const crcT = new Int32Array(256).map((_, n) => { let c = n; for (let k = 0; k < 8; k++) c = c & 1 ? 0xEDB88320 ^ (c >>> 1) : c >>> 1; return c; });
  const crc = (b) => { let c = -1; for (const x of b) c = crcT[(c ^ x) & 255] ^ (c >>> 8); return (c ^ -1) >>> 0; };
  const chunk = (type, body) => { const l = Buffer.alloc(4); l.writeUInt32BE(body.length); const tb = Buffer.concat([Buffer.from(type, 'latin1'), body]); const c = Buffer.alloc(4); c.writeUInt32BE(crc(tb)); return Buffer.concat([l, tb, c]); };
  const ihdr = Buffer.alloc(13); ihdr.writeUInt32BE(w, 0); ihdr.writeUInt32BE(h, 4); ihdr[8] = 8; ihdr[9] = 2;
  fs.writeFileSync(file, Buffer.concat([Buffer.from('89504e470d0a1a0a', 'hex'), chunk('IHDR', ihdr), chunk('IDAT', zlib.deflateSync(raw)), chunk('IEND', Buffer.alloc(0))]));
}

// ---- WAV (IEEE float stereo, the simulator's MP_SIM_WAV; or 16-bit PCM) ----------------------------------------------------
export function readWav(file) {
  const d = fs.readFileSync(file);
  if (d.toString('latin1', 0, 4) !== 'RIFF' || d.toString('latin1', 8, 12) !== 'WAVE') throw new Error(`${file}: not a WAV`);
  let p = 12, fmt = 0, ch = 0, rate = 0, bits = 0, data = null;
  while (p + 8 <= d.length) {
    const id = d.toString('latin1', p, p + 4), len = d.readUInt32LE(p + 4);
    if (id === 'fmt ') { fmt = d.readUInt16LE(p + 8); ch = d.readUInt16LE(p + 10); rate = d.readUInt32LE(p + 12); bits = d.readUInt16LE(p + 22); }
    if (id === 'data') { data = d.subarray(p + 8, Math.min(d.length, p + 8 + (len || d.length))); break; }
    p += 8 + len + (len & 1);
  }
  if (!data || ch !== 2) throw new Error(`${file}: no stereo data`);
  const n = Math.floor(data.length / (ch * bits / 8)), L = new Float32Array(n), R = new Float32Array(n);
  for (let i = 0; i < n; i++) {
    if (fmt === 3 && bits === 32) { L[i] = data.readFloatLE(i * 8); R[i] = data.readFloatLE(i * 8 + 4); }
    else if (fmt === 1 && bits === 16) { L[i] = data.readInt16LE(i * 4) / 32768; R[i] = data.readInt16LE(i * 4 + 2) / 32768; }
    else throw new Error(`${file}: format ${fmt}/${bits} not read here`);
  }
  return { rate, L, R, n };
}

export function fail(token, why) {
  console.log(`${token} FAILED: ${why}`);
  process.exit(1);
}
