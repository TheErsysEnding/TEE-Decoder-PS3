// check_seek.mjs - leaf 1.3 G3: seeking to 50 targets in every seekable test file (V0.0.1's and, since V0.0.2, the
// sound files: Ogg, WAV, ADTS, MKA / WebM / M4A sound-only) lands on the video key frame at or before each target, by ffprobe's key frames (the last key packet in decoding order whose pts is at or before the
// target; before the first one: the first one). Per target it checks the first video packet after mp_demux_seek
// (position, pts, key flag), the 7 video packets after it (equal to ffprobe's packets that follow the key frame:
// reading goes on correctly), and that the first sound packet is within 1.5 s of the key frame ("audio from about the
// same time"). A file without an index where mp_demux.h says so (fragmented MP4 without sidx / mfra) must answer
// mp_demux_can_seek 0 and refuse every seek. Every track is enabled (so that files whose video the player cannot
// decode still seek on their video track); a file without video seeks on its sound track (every packet a key: the
// packet at or before the target; the Vorbis stream whose times are its generator's, not ffprobe's, is left out).
// Targets: before the start, 0, beyond the end, key frames exactly and 1 us either side, the rest random (fixed seed),
// in a shuffled order (seeks back and forth).
// ADTS and raw MP3 have no index: beyond what was walked a seek scans the headers, more than dmx_adts_scan_max (32 MB)
// ahead it jumps - ADTS by the average frame size, MP3 by its Xing TOC / VBRI table when it has one, else the
// average - and syncs on a frame (the times from there on estimates). With the limit lowered to 8 KB (DMX_ADTS_SCAN)
// every far target of the ADTS and MP3 files jumps (MP3 frames up to 128 KB are counted at open: those never jump):
// the first packet must be one of ffprobe's frames (position, size, data) and the 7 after it the frames that follow,
// their times continuous from the first; its time within 2 % of the duration of the frame's true one (ffprobe's) and
// at most a frame after the target; a seek to 0 lands exactly; at least one landing must be an estimate (the jump
// was taken).
// Prints DEMUX SEEK OK when every target of every file is right; exits 1 otherwise. Negative controls: a result
// shifted to the next key frame, and a jump landing moved off its frame, must be found wrong.
import { ALL, mediaPath, build, run, parseDump, expectedFor } from './media.mjs';

function rng(seed) {
  let s = seed >>> 0;
  return () => {
    s = (s + 0x6D2B79F5) >>> 0;
    let t = s;
    t = Math.imul(t ^ (t >>> 15), t | 1);
    t ^= t + Math.imul(t ^ (t >>> 7), t | 61);
    return ((t ^ (t >>> 14)) >>> 0) / 4294967296;
  };
}

function targets(keys, last, seed) {
  const r = rng(seed);
  const set = [-1000000n, 0n, last + 2000000n, last];
  const pick = keys.length <= 8 ? keys : Array.from({ length: 8 }, (_, i) => keys[Math.floor((i * keys.length) / 8)]);
  for (const k of pick) set.push(k.pts, k.pts - 1n, k.pts + 1n);
  while (set.length < 50) set.push(BigInt(Math.floor(r() * Number(last))));
  const out = set.slice(0, 50);
  for (let i = out.length - 1; i > 0; i--) {
    const j = Math.floor(r() * (i + 1));
    [out[i], out[j]] = [out[j], out[i]];
  }
  return out;
}

// the expected key packet (index into the video packets) for a target
function want(video, target) {
  let best = -1, first = -1;
  video.forEach((p, i) => {
    if (!p.key || p.pts === undefined || p.pts === null) return;
    if (first < 0) first = i;
    if (p.pts <= target) best = i;
  });
  return best >= 0 ? best : first;
}

function check(file, exp, got, tlist, vtrack, atrack) {
  const errs = [];
  const video = exp.packets[vtrack];
  if (got.error) return [`open failed: ${got.error}`];
  if (got.seeks.length !== tlist.length) return [`${got.seeks.length} seek results for ${tlist.length} targets`];
  got.seeks.forEach((s, n) => {
    const at = `target ${s.target}`;
    if (errs.length >= 10) return;
    if (s.r !== 0) { errs.push(`${at}: seek failed (${s.err})`); return; }
    const k = want(video, s.target);
    const e = video[k], v = s.vid;
    if (!v.length) { errs.push(`${at}: no video packet after the seek`); return; }
    if (v[0].pos !== e.pos || v[0].pts !== e.pts || v[0].key !== 1)
      errs.push(`${at}: first video packet pos ${v[0].pos} pts ${v[0].pts} key ${v[0].key}, want the key frame at pos ${e.pos} pts ${e.pts}`);
    for (let i = 1; i < v.length && k + i < video.length; i++) {
      const x = video[k + i];
      if (v[i].pos !== x.pos || (x.pts !== undefined && v[i].pts !== x.pts) || v[i].size !== x.size) {
        errs.push(`${at}: video packet ${i} after the seek pos ${v[i].pos} pts ${v[i].pts}, want pos ${x.pos} pts ${x.pts}`);
        break;
      }
    }
    // sound: required when ffprobe has sound behind the key frame in the file from about its time on
    const need = atrack >= 0 && exp.packets[atrack].some((p) => p.pos !== null && p.pos > e.pos && p.pts !== undefined &&
                                                         p.pts !== null && p.pts >= e.pts - 1500000n);
    if (need) {
      const a = s.first.find((p) => p.track === atrack);
      if (!a) errs.push(`${at}: no sound packet after the seek`);
      else if (a.pts === null || (a.pts - e.pts > 1500000n || e.pts - a.pts > 1500000n))
        errs.push(`${at}: sound from ${a.pts}, the key frame at ${e.pts}`);
    }
    void n;
  });
  return errs;
}

const { dump } = build();
let bad = 0, control = null;
for (const f of ALL) {
  if (f.open === false || f.vmodes) {
    console.log(`${f.name}: not checked (${f.vmodes ? 'its times are its generator\'s' : 'not opened'})`);
    continue;
  }
  const path = mediaPath(f.name, f.sub);
  const exp = expectedFor(f, path);
  // the track a seek lands on: the video track; a file without one seeks on its sound (every packet a key)
  const vtrack = f.noVideo ? exp.tracks.findIndex((t) => t.type === 1) : exp.tracks.findIndex((t) => t.type === 0);
  const atrack = f.noVideo ? -1 : exp.tracks.findIndex((t) => t.type === 1 && ['Opus', 'AAC'].includes(t.name));
  const video = exp.packets[vtrack];
  const keys = video.filter((p) => p.key && p.pts !== undefined && p.pts !== null);
  const last = video.reduce((m, p) => (p.pts !== undefined && p.pts !== null && p.pts > m ? p.pts : m), 0n);
  const tl = targets(keys, last, 1303 + f.name.length);
  const r = run(dump, ['seek', path, 'all', ...tl.map(String)]);
  if (r.status !== 0) {
    console.log(`${f.name}: dmx_dump exit ${r.status} ${r.stderr.slice(0, 300)}`);
    bad++;
    continue;
  }
  const got = parseDump(r.stdout);
  if (!f.seek) {
    const ok = got.info.can_seek === '0' && got.seeks.every((s) => s.r < 0);
    console.log(`${f.name}: ${ok ? 'not seekable, as it must be (no sidx / mfra)' : 'WRONG: seekable or a seek succeeded'}`);
    if (!ok) bad++;
    continue;
  }
  const errs = got.info.can_seek === '1' ? check(f.name, exp, got, tl, vtrack, atrack) : ['mp_demux_can_seek is 0'];
  if (errs.length) {
    bad++;
    console.log(`${f.name}: WRONG`);
    for (const e of errs) console.log(`  ${e}`);
  } else {
    console.log(`${f.name}: ${tl.length} targets right (${keys.length} key frames)`);
    if (!control && keys.length >= 2) control = { name: f.name, exp, got, tl, vtrack, atrack };
  }
}
// ---- ADTS jumps ----
function checkJumps(pk, dur, seeks, tlist) {
  const errs = [];
  let estimated = 0;
  if (seeks.length !== tlist.length) return { errs: [`${seeks.length} seek results for ${tlist.length} targets`], estimated };
  for (const s of seeks) {
    const at = `target ${s.target}`;
    if (s.r !== 0) { errs.push(`${at}: seek failed (${s.err})`); continue; }
    const v = s.vid;
    const k = v.length ? pk.findIndex((p) => p.pos === v[0].pos) : -1;
    if (k < 0 || pk[k].size !== v[0].size || pk[k].crc !== v[0].crc) {
      errs.push(`${at}: the first packet (pos ${v.length ? v[0].pos : '-'}) is not one of the frames`);
      continue;
    }
    for (let i = 1; i < v.length; i++) {
      const x = pk[k + i];
      const step = x ? (v[i].pts - v[0].pts) - (x.pts - pk[k].pts) : 0n;
      if (!x || v[i].pos !== x.pos || v[i].size !== x.size || v[i].crc !== x.crc || step > 1n || step < -1n) {
        errs.push(`${at}: packet ${i} after the seek pos ${v[i].pos} pts ${v[i].pts}, want the frame at ${x ? x.pos : '-'} (time step ${step})`);
        break;
      }
    }
    const off = v[0].pts - pk[k].pts;
    if (off !== 0n) estimated++;
    if ((off < 0n ? -off : off) > BigInt(Math.ceil(dur * 0.02)))
      errs.push(`${at}: landed at ${v[0].pts}, the frame's time is ${pk[k].pts} (more than 2 % of ${dur} us off)`);
    if (s.target >= 0n && v[0].pts > s.target + pk[k].dur)
      errs.push(`${at}: landed at ${v[0].pts}, more than a frame after the target`);
    if (s.target <= 0n && (k !== 0 || off !== 0n))
      errs.push(`${at}: landed at frame ${k} time ${v[0].pts}, want the first frame at 0`);
  }
  return { errs, estimated };
}

let jumped = 0, jumpControl = null;
for (const f of ALL.filter((x) => x.format === 'AAC' || x.format === 'MP3')) {
  const path = mediaPath(f.name, f.sub);
  const pk = expectedFor(f, path).packets[0];
  const lastp = pk[pk.length - 1];
  const dur = Number(lastp.pts + lastp.dur);
  const tl = [0.1, 0.5, 0.3, 0.9, 0.75, 0.97].map((x) => BigInt(Math.round(dur * x)))
    .concat([BigInt(dur) + 1000000n, 0n, BigInt(Math.round(dur * 0.2))]);
  const r = run(dump, ['seek', path, 'all', ...tl.map(String)], { env: { ...process.env, DMX_ADTS_SCAN: '8192' } });
  const got = parseDump(r.stdout);
  const { errs, estimated } = r.status === 0 && !got.error ? checkJumps(pk, dur, got.seeks, tl) :
    { errs: [`dmx_dump exit ${r.status} ${got.error || ''}`], estimated: 0 };
  if (errs.length) {
    bad++;
    console.log(`${f.name} (jumps): WRONG`);
    for (const e of errs.slice(0, 10)) console.log(`  ${e}`);
  } else {
    const worst = got.seeks.reduce((m, s) => {
      const k = pk.findIndex((p) => p.pos === s.vid[0].pos);
      const o = Number(s.vid[0].pts - pk[k].pts);
      return Math.max(m, Math.abs(o));
    }, 0);
    console.log(`${f.name} (jumps, 8 KB scan): ${tl.length} targets right, ${estimated} landings estimated (at most ${worst} us off)`);
    jumped += estimated;
    if (!jumpControl && got.seeks.length) jumpControl = { pk, dur, got, tl };
  }
}
if (!jumped) {
  console.log('ADTS / MP3 jumps: no landing was an estimate - the jump was never taken');
  bad++;
}
if (jumpControl) {
  // negative control: a landing moved 1 byte off its frame must be wrong
  const seeks = jumpControl.got.seeks.map((s, i) => (i === 1 ? { ...s, vid: [{ ...s.vid[0], pos: s.vid[0].pos + 1 }, ...s.vid.slice(1)] } : s));
  if (checkJumps(jumpControl.pk, jumpControl.dur, seeks, jumpControl.tl).errs.length) console.log('negative control (ADTS jumps): a planted landing off its frame found wrong');
  else { console.log('negative control (ADTS jumps): planted landing NOT found'); bad++; }
} else {
  console.log('negative control (ADTS jumps): no file to plant in');
  bad++;
}

if (control) {
  // negative control: every result moved to the next key frame (where there is one) must be wrong
  const g = JSON.parse(JSON.stringify(control.got, (k, v) => (typeof v === 'bigint' ? `${v}n` : v)),
    (k, v) => (typeof v === 'string' && /^-?\d+n$/.test(v) ? BigInt(v.slice(0, -1)) : v));
  const video = control.exp.packets[control.vtrack];
  let planted = 0;
  for (const s of g.seeks) {
    const k = want(video, s.target);
    const nk = video.findIndex((p, i) => i > k && p.key);
    if (nk > k && s.vid.length) {
      s.vid[0] = { ...s.vid[0], pos: video[nk].pos, pts: video[nk].pts };
      planted++;
    }
  }
  const errs = check(control.name, control.exp, g, control.tl, control.vtrack, control.atrack);
  if (planted && errs.length) console.log(`negative control (${control.name}): ${planted} planted wrong landings found`);
  else { console.log(`negative control (${control.name}): planted wrong landings NOT found`); bad++; }
} else {
  console.log('negative control: no file to plant in');
  bad++;
}
if (bad) {
  console.log(`DEMUX SEEK WRONG: ${bad} file(s)`);
  process.exit(1);
}
console.log('DEMUX SEEK OK');
