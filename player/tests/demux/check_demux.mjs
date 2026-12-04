// check_demux.mjs - leaf 1.3 G2 / leaf 2.2 G2: for every test file (V0.0.1's and the sound files of V0.0.2), every
// packet the demuxer gives (track, size, data, pts, dts, duration where ffprobe has the container's, key flag,
// position, order per track) and every track (codec, profile, size, frame rate, sample rate, channels, extradata,
// language, the codec delay of Opus, of raw MP3 and of Matroska's CodecDelay) equal what ffprobe reports. A file the
// player does not read (AVI) must fail to open with the reason the browser shows. Prints DEMUX EQUAL when all files
// agree; exits 1 otherwise.
// The sound files' rules (media.mjs expected(): mp_demux.h V0.0.2): ADTS packets and extradata as ffmpeg's
// aac_adtstoasc makes them (its framehash: the frames without their headers, the AudioSpecificConfig - with the PCE of
// channel configuration 0 - as extradata); PCM with mp_audio.h's 3-byte extradata (+ the channel mask of
// WAVE_FORMAT_EXTENSIBLE) and pieces of at most 4096 frames; cover pictures are not tracks; Ogg Opus pts at 48 kHz
// with the pre-skip off (ffprobe's numbers as they are); the hand-made Vorbis stream's times by libvorbis' sample
// counts from its generator (ffmpeg's parser counts a short block after a long one as two short ones). The review's
// cases where ffprobe is no oracle (media.mjs expectedFor): ADTS blocks with CRC - the source file's frames at the
// places their bytes lie; blocks without CRC - their times by the blocks; an Ogg page lost - the intact twin without
// the lost packet (libogg's rule); a chain of one serial - its first link. Leaf 2.5's raw MP3 and FLAC (media.mjs
// expected()): MP3's pts less ffmpeg's skip samples (LAME's encoder delay + 529: the track's codec delay), its
// discard padding off the last packets' durations (packets wholly discarded not returned); a packet that reaches into
// the tags at the file's end (ffmpeg's last FLAC packet takes an ID3v1 tag along) ends where they begin; FLAC's
// extradata the 34-byte STREAMINFO (Matroska's A_FLAC: what follows its "fLaC" and block header).
//
// How ffprobe's numbers become the demuxer's (the conversions are the specification of mp_demux's times):
//   pts / dts: ticks of the stream's time base -> us, rounded to the nearest (halves away from zero) like dmx_rescale.
//   Matroska: the demuxer subtracts CodecDelay exactly (ns); ffmpeg subtracts it rounded to whole ticks. The expected
//     value undoes ffmpeg's rounding: ((pts + round(delay / tick)) x tick - delay) ns -> us, delay from ffprobe's
//     initial_padding (samples) at the track's rate. Matroska has no dts: the demuxer says unknown, not compared.
//   MP4: both apply the first edit's media_time; dts compared too, durations too (stts / trun).
//   HEVC Annex B: ffprobe has no times there; the expected pts of a packet is the place of its picture in ffmpeg's
//     decoded output order (ffprobe -show_frames, matched by packet position) x the frame duration (VUI timing,
//     else 30000/1001).
//   Key flags: ffprobe's K. Data: CRC-32 of every packet and of the extradata.
// A negative control runs first: faults planted in a correct result (a size, a pts, a key flag, the order, the data,
// the extradata) must each be found, or the oracle itself is broken.
import { ALL, mediaPath, build, run, parseDump, expectedFor, vmodesExpect, rescale } from './media.mjs';

// compares; returns a list of differences (empty: equal)
function compare(exp, got, fmt, limit = 12) {
  const diff = [];
  const add = (s) => { if (diff.length < limit) diff.push(s); };
  if (got.error) { add(`open failed: ${got.error}`); return diff; }
  if (got.info.format !== fmt) add(`format ${got.info.format}, want ${fmt}`);
  if (!/^end 0 /.test('end ' + got.end)) add(`reading ended with: ${got.end}`);
  const title = got.info.title === '-' ? '' : got.info.title.replace(/_/g, ' ');
  const wantTitle = exp.containerTitle !== undefined ? exp.containerTitle : exp.title;
  if (title !== wantTitle.replace(/_/g, ' ')) add(`title "${title}", want "${wantTitle}"`);
  if (got.tracks.length !== exp.tracks.length) add(`${got.tracks.length} tracks, ffprobe ${exp.tracks.length}`);
  exp.tracks.forEach((e, i) => {
    const g = got.tracks[i];
    if (!g) return;
    const w = (what, a, b) => { if (String(a) !== String(b)) add(`track ${i} ${what}: ${a}, ffprobe ${b}`); };
    w('type', g.type, e.type);
    w('codec', g.name, e.name);
    if (e.type === 0) {
      w('width', g.w, e.w);
      w('height', g.h, e.h);
      if (e.profile !== null) w('profile', g.profile, e.profile);
      // the frame rate: within 0.5 % of one of ffprobe's two estimates (r_frame_rate, avg_frame_rate); Annex B: the
      // timing rule
      const [gn, gd] = g.fps.split('/').map(Number);
      const cand = fmt === 'HEVC' ? [e.frameRate] : [e.rfps, e.fps].filter((x) => x[1] && x[0]);
      if (cand.length && !cand.some((x) => gd && Math.abs(gn / gd - x[0] / x[1]) <= (x[0] / x[1]) * 0.005))
        add(`track ${i} frame rate ${g.fps}, ffprobe ${cand.map((x) => x.join('/')).join(' / ')}`);
    }
    if (e.type === 1) {
      w('sample rate', g.rate, e.rate);
      w('channels', g.ch, e.ch);
    }
    // extradata: for the codecs whose extradata the container carries (Annex B HEVC: the stream's parameter sets, as
    // the demuxer gives them); for others (MPEG-2 ...) ffmpeg makes its own from the stream's headers
    if (['hevc', 'h264', 'av1', 'vp9', 'opus', 'aac', 'ac3', 'vorbis', 'flac', 'mp3', 'mp2'].includes(e.codec) ||
        e.codec.startsWith('pcm_')) {
      const [el, ec] = g.extra.split(':');
      w('extradata size', el, e.extraLen);
      if (e.extraLen > 0) w('extradata crc', ec, e.extraCrc);
    }
    if (fmt !== 'IVF' && fmt !== 'HEVC') w('language', g.lang === '-' ? 'und' : g.lang, e.lang);
    // Opus: the pre-skip as codec_delay_us (mp_demux.h; the packets' pts have it taken off); raw MP3: LAME's delay
    // (ffmpeg's skip samples); Matroska: CodecDelay (ffprobe's initial padding)
    if (e.codec === 'opus') w('codec delay', g.delay, rescale(e.delay, 1000000n, 48000n));
    else if (e.type === 1 && (fmt === 'MP3' || e.delay > 0)) w('codec delay', g.delay, rescale(e.delay, 1000000n, BigInt(e.rate)));
    // packets of the track, in order
    const gp = got.packets.filter((p) => p.track === i), ep = exp.packets[i];
    if (fmt === 'HEVC') {
      // every packet's picture must be in ffmpeg's output (else its pts would go unchecked)
      const missing = ep.filter((b) => b.pts === undefined).length;
      if (missing) add(`track ${i}: ${missing} packets without a picture in ffmpeg's output (pts not checkable)`);
    }
    if (gp.length !== ep.length) add(`track ${i}: ${gp.length} packets, ffprobe ${ep.length}`);
    for (let k = 0; k < Math.min(gp.length, ep.length); k++) {
      const a = gp[k], b = ep[k];
      const at = `track ${i} packet ${k}`;
      if (a.size !== b.size) add(`${at} size ${a.size}, ffprobe ${b.size}`);
      if (a.crc !== b.crc) add(`${at} data crc ${a.crc}, ffprobe ${b.crc}`);
      if (a.key !== b.key) add(`${at} key ${a.key}, ffprobe ${b.key}`);
      if (b.pos !== null && a.pos !== b.pos) add(`${at} pos ${a.pos}, ffprobe ${b.pos}`);
      if (b.pts !== undefined && a.pts !== b.pts) add(`${at} pts ${a.pts}, ffprobe ${b.pts}`);
      if (b.dts !== null && b.dts !== undefined && a.dts !== b.dts) add(`${at} dts ${a.dts}, ffprobe ${b.dts}`);
      if (b.dur !== null && b.dur !== undefined && a.dur !== b.dur) add(`${at} duration ${a.dur}, ffprobe ${b.dur}`);
    }
  });
  return diff;
}

// the negative control: planted faults must be found
function negativeControl(exp, got, fmt) {
  const clone = () => ({ ...got, info: { ...got.info }, tracks: got.tracks.map((t) => ({ ...t })),
                         packets: got.packets.map((p) => ({ ...p })) });
  const faults = {
    size: (g) => { g.packets[3].size += 1; },
    pts: (g) => { const p = g.packets.find((x) => x.pts !== null); p.pts += 1n; },
    key: (g) => { g.packets[0].key ^= 1; },
    order: (g) => { const t = g.packets[5].track; const k = g.packets.findIndex((p, i) => i > 5 && p.track === t);
                    [g.packets[5], g.packets[k]] = [g.packets[k], g.packets[5]]; },
    data: (g) => { g.packets[7].crc = g.packets[7].crc === '00000000' ? '00000001' : '00000000'; },
    extradata: (g) => { const t = g.tracks.find((x) => !x.extra.startsWith('0:')); t.extra = t.extra.slice(0, -1) + (t.extra.endsWith('0') ? '1' : '0'); },
    missing: (g) => { g.packets.pop(); },
  };
  const missed = [];
  if (compare(exp, got, fmt).length) return ['the control file itself differs'];
  for (const [name, plant] of Object.entries(faults)) {
    const g = clone();
    plant(g);
    if (!compare(exp, g, fmt).length) missed.push(name);
  }
  return missed;
}

const { dump } = build();
let bad = 0;
let control = null;
for (const f of ALL) {
  const path = mediaPath(f.name, f.sub);
  if (f.open === false) {
    // a container the player does not read: the open must fail with the reason the browser shows
    const r = run(dump, ['packets', path, 'all']);
    const got = parseDump(r.stdout);
    if (r.status === 0 && got.error === f.reason) console.log(`${f.name}: not opened, as it must be ("${got.error}")`);
    else { console.log(`${f.name}: WRONG: ${got.error ? `error "${got.error}"` : 'opened'}, want "${f.reason}"`); bad++; }
    continue;
  }
  const exp = expectedFor(f, path);
  if (f.containerTitle !== undefined) exp.containerTitle = f.containerTitle;
  if (f.vmodes) {
    // the times by libvorbis' counts (the generator's), everything else (data, sizes, positions) ffprobe's
    const v = vmodesExpect(path);
    if (v.length !== exp.packets[0].length) { console.log(`${f.name}: ${v.length} generated packets, ffprobe ${exp.packets[0].length}`); bad++; continue; }
    exp.packets[0].forEach((p, i) => { p.pts = v[i].pts; p.dur = v[i].dur; });
  }
  const r = run(dump, ['packets', path, 'all']);
  if (r.status !== 0) {
    console.log(`${f.name}: dmx_dump exit ${r.status} ${r.stderr.slice(0, 300)}`);
    bad++;
    continue;
  }
  const got = parseDump(r.stdout);
  const diff = compare(exp, got, f.format);
  const n = got.packets.length;
  if (diff.length) {
    bad++;
    console.log(`${f.name}: DIFFERENT (${n} packets)`);
    for (const d of diff) console.log(`  ${d}`);
  } else {
    console.log(`${f.name}: equal, ${got.tracks.length} tracks, ${n} packets`);
    if (!control && f.name === 'mkv_hevc_opus.mkv') control = { exp, got, fmt: f.format };
  }
}
if (!control) {
  console.log('negative control: no control file (mkv_hevc_opus.mkv must be equal first)');
  bad++;
} else {
  const missed = negativeControl(control.exp, control.got, control.fmt);
  if (missed.length) {
    console.log(`negative control: planted faults NOT found: ${missed.join(', ')}`);
    bad++;
  } else {
    console.log('negative control: every planted fault found (size, pts, key, order, data, extradata, missing)');
  }
}
if (bad) {
  console.log(`DEMUX DIFFERENT: ${bad} file(s)`);
  process.exit(1);
}
console.log('DEMUX EQUAL');
