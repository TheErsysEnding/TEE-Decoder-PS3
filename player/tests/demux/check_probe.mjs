// check_probe.mjs - leaf 1.3 G5 and leaf 2.2 G3: mp_demux_probe (the browser's quick look) and mp_demux_tag give every
// test file's (V0.0.1's and V0.0.2's sound files) format, codecs, picture size, frame rate, duration, sound rate and
// channels, tags and playable / reason as expected, the probe from the headers alone.
//   format, playable, reason: the specification (media.mjs FILES / AUDIO: ARCHITECTURE.md's formats - H.264 and AV1
//     "wird noch nicht unterstützt", AC-3 sound as a note "Ton: AC-3 wird noch nicht unterstützt"; V0.0.2: a file
//     without video whose sound the player decodes (Opus, AAC, PCM; since leaf 2.5 MP3 / MP2, FLAC, Vorbis) plays as
//     music, other sound "Ton: <codec> wird noch nicht unterstützt"; FLAC with blocks larger than mp_adec takes:
//     "Ton: FLAC mit Blöcken von N Samples wird noch nicht unterstützt").
//   has_video: a video stream in ffprobe's view that is not a cover picture (attached_pic).
//   codecs, size, sound rate / channels: ffprobe (the video stream; the sound stream the player would choose: the
//     default Opus / AAC / PCM stream, else the first of them, else the first sound stream).
//   frame rate: within 0.5 % of ffprobe's r_frame_rate or avg_frame_rate (Annex B: VUI timing, else 30000/1001).
//   duration: Matroska: ffprobe's (the Info Duration) within 1 ms, 0 for a file without Duration (live WebM);
//     MP4 / QuickTime: ffprobe's within 100 ms; IVF: ffprobe's last packet's pts + a frame within a frame (ffprobe's own IVF
//     duration counts frames as ticks); HEVC Annex B: 0 (mp_demux.h: no time stamps to tell); Ogg, WAV: the end of
//     ffprobe's last packet of the sound (pts + duration in its ticks, once to us) exactly - the end of the sound;
//     ADTS: the same exactly when the frames are at most 128 KB (counted), else within 2 % (no index: estimated from
//     the frame sizes); raw MP3: the end of the sound in ffmpeg's view (its skip samples off the start, its discard
//     padding off the end: LAME's delays) exactly when a Xing / Info / VBRI frame counts the frames or the frames are at
//     most 128 KB, else within 2 %; FLAC: the end of ffprobe's last frame exactly (the STREAMINFO's total samples).
//   tags (mp_demux_tag, read with dmx_dump info): ffprobe's (media.mjs ffTags: the format's, else the first sound
//     stream's), or the specification's where ffprobe merges what mp_demux_tag ranks (media.mjs AUDIO tags: Matroska's
//     tag levels, WAV's id3 chunk over LIST INFO); as UTF-8 cut to 127 bytes at a character; the probe's title / artist
//     / album the same cut to 95 bytes. A file the demuxer only names has none.
//   speed: a probe reads at most 2 MB in at most 24 file calls (headers only); Ogg: beyond its header pages (they are
//     read whole: the tags and Vorbis' setup header may lie behind a picture of megabytes), those in reads of 48 KB
//     at least (three quarters of the probe's 64 KB block).
//   The review's cases (media.mjs AUDIO, expectedFor): a file made of another's frames or links (from) is that file
//     in ffprobe's view (ffmpeg cannot read ADTS blocks with CRC; a chain of one serial plays its first link); ADTS
//     frames of several blocks without CRC last their blocks x 1024 samples (ISO/IEC 13818-7; ffmpeg counts 1024 a
//     frame).
// Prints PROBE OK when every file is right; exits 1 otherwise. Negative controls: a planted wrong verdict, a planted
// wrong tag and a planted wrong sound rate must each be found wrong.
import { ALL, mediaPath, build, run, ffprobe, CODEC_NAMES, ffTags, pcmFormat, rescale, readAt, oggHeaderBytes,
         streamEnd } from './media.mjs';

const TAG_KEYS = { title: 'TITLE', artist: 'ARTIST', album: 'ALBUM', date: 'DATE', track: 'TRACKNUMBER' };

function frac(s) {
  const [a, b] = String(s || '0/0').split('/').map(Number);
  return [a || 0, b || 0];
}

// a text as UTF-8 cut to at most max bytes at a character boundary (mp_demux_tag's 128-byte, the probe's 96-byte fields)
function cut(s, max) {
  const b = Buffer.from(s, 'utf8');
  if (b.length <= max) return s;
  let n = max;
  while (n > 0 && (b[n] & 0xC0) === 0x80) n--;
  return b.subarray(0, n).toString('utf8');
}

// dmx_dump probe: "probe k=v ..." (spaces as '_'), "probe_<field> <text>", "probe_io k=v ..."; dmx_dump info:
// "tag_<KEY> <text>"
function parseLines(text, out) {
  for (const line of text.split('\n')) {
    const sp = line.indexOf(' ');
    const key = sp < 0 ? line : line.slice(0, sp), rest = sp < 0 ? '' : line.slice(sp + 1);
    if (key === 'probe' || key === 'probe_io')
      for (const kv of rest.split(' ')) {
        const e = kv.indexOf('=');
        out[(key === 'probe_io' ? 'io_' : '') + kv.slice(0, e)] = kv.slice(e + 1).replace(/_/g, ' ');
      }
    else if (key === 'probe_title' || key === 'probe_artist' || key === 'probe_album') out[key] = rest;
    else if (key.startsWith('tag_')) out[key] = rest;
    else if (key === 'error') out.error = rest;
  }
  return out;
}

const playableCodec = (s) => ['opus', 'aac', 'mp3', 'mp2', 'mp1', 'flac', 'vorbis'].includes(s.codec_name) ||
  pcmFormat(s.codec_name) !== null;

// raw MP3 / FLAC: the end of the sound in samples in ffmpeg's view - MP3 less its skip samples (the first packet's) and
// the discard padding of its last packets - and the bytes the frames span (to the tags at the end)
function rawEnd(path, a, fmt) {
  const j = ffprobe(['-show_entries', 'packet=stream_index,pts,duration,pos,size:packet_side_data', '-show_entries',
                     'stream=index,time_base', path]);
  const [tn, td] = frac(j.streams.find((s) => s.index === a.index).time_base);
  const pk = (j.packets || []).filter((p) => p.stream_index === a.index);
  const rate = BigInt(a.sample_rate), ss = (v) => BigInt(v) * rate * BigInt(tn) / BigInt(td);
  const sd = (p) => (p.side_data_list || []).find((x) => x.side_data_type === 'Skip Samples') || {};
  const skip = fmt === 'MP3' && pk.length ? BigInt(sd(pk[0]).skip_samples || 0) : 0n;
  let end = 0n;
  for (const p of pk) {
    const e = ss(p.pts) + ss(p.duration) - BigInt(sd(p).discard_padding || 0);
    if (e > end) end = e;
  }
  return { samples: end - skip, first: pk.length ? Number(pk[0].pos) : 0, span: pk.length ? streamEnd(path) - Number(pk[0].pos) : 0 };
}

// the frames a Xing / Info (frames flag) or VBRI frame right before the first sound frame at `first` counts (0: none)
function mp3TagFrames(path, first) {
  const from = Math.max(0, first - 2400), b = readAt(path, from, first - from);
  for (let q = b.length - 4; q >= 0; q--) {
    if (b[q] !== 0xFF || (b[q + 1] & 0xE0) !== 0xE0) continue;
    for (const o of [13, 21, 36]) {
      const tag = b.subarray(q + o, q + o + 4).toString('latin1');
      if ((tag === 'Xing' || tag === 'Info') && q + o + 12 <= b.length && (b.readUInt32BE(q + o + 4) & 1))
        return b.readUInt32BE(q + o + 8);
      if (o === 36 && tag === 'VBRI' && q + 54 <= b.length) return b.readUInt32BE(q + 50);
    }
  }
  return 0;
}

// the sound stream's packets in ffprobe's view: the end of the last (pts + duration, in us) and the bytes from the
// first packet's start to the last's end
function soundEnd(path, a) {
  const j = ffprobe(['-show_entries', 'packet=stream_index,pts,duration,pos,size', '-show_entries', 'stream=index,time_base', path]);
  const [tn, td] = frac(j.streams.find((s) => s.index === a.index).time_base);
  const pk = (j.packets || []).filter((p) => p.stream_index === a.index);
  let end = null;
  for (const p of pk)
    if (p.pts !== undefined && p.pts !== 'N/A') {
      const e = BigInt(p.pts) + BigInt(p.duration !== undefined && p.duration !== 'N/A' ? p.duration : 0);
      if (end === null || e > end) end = e;
    }
  if (end === null) return null;
  const last = pk[pk.length - 1];
  return { us: Number(rescale(end, BigInt(tn) * 1000000n, BigInt(td))),
           span: Number(last.pos) + Number(last.size) - Number(pk[0].pos) };
}

function expect(f, fpath) {
  if (f.open === false)        // a container the probe only names: nothing else is known
    return { format: f.format, vcodec: '-', acodec: '-', w: 0, h: 0, playable: 0, reason: f.reason, fps: [], dur: 0, tol: 0,
             hasVideo: 0, arate: 0, ach: 0, tags: null, head: 0 };
  const path = f.from ? mediaPath(f.from, f.sub) : fpath;
  const j = ffprobe(['-show_format', '-show_streams', path]);
  const streams = (j.streams || []).filter((s) => !(s.disposition && s.disposition.attached_pic) && s.codec_type !== 'attachment');
  const v = streams.find((s) => s.codec_type === 'video');
  const audio = streams.filter((s) => s.codec_type === 'audio');
  const playableA = audio.filter(playableCodec);
  const a = playableA.find((s) => s.disposition && s.disposition.default) || playableA[0] || audio[0];
  const e = {
    format: f.format, vcodec: v ? CODEC_NAMES[v.codec_name] || v.codec_name : '-',
    acodec: a ? CODEC_NAMES[a.codec_name] || a.codec_name : '-', w: v ? v.width : 0, h: v ? v.height : 0,
    playable: f.playable, reason: f.reason || '-', hasVideo: v ? 1 : 0,
    arate: a ? Number(a.sample_rate || 0) : 0, ach: a ? a.channels || 0 : 0,
    tags: f.tags || ffTags(j),
  };
  const r = frac(v && v.r_frame_rate), g = frac(v && v.avg_frame_rate);
  e.fps = f.format === 'HEVC' ? [r[0] && r[1] && r[0] / r[1] < 1000 ? r[0] / r[1] : 30000 / 1001]
    : [r, g].filter((x) => x[0] && x[1]).map((x) => x[0] / x[1]);
  if (f.format === 'HEVC') { e.dur = 0; e.tol = 0; }
  else if (f.name === 'webm_live.webm') { e.dur = 0; e.tol = 0; }
  else if (f.format === 'WebM' || f.format === 'Matroska') { e.dur = Math.round(Number(j.format.duration) * 1e6); e.tol = 1000; }
  else if (f.format === 'MP4' || f.format === 'QuickTime') { e.dur = Math.round(Number(j.format.duration) * 1e6); e.tol = 100000; }
  else if (f.format === 'IVF') {
    const pk = ffprobe(['-show_entries', 'packet=pts', '-show_entries', 'stream=time_base', path]);
    const [tn, td] = frac(pk.streams[0].time_base);
    const last = pk.packets.reduce((m, p) => Math.max(m, Number(p.pts)), 0) * tn * 1e6 / td;
    const frame = 1e6 / e.fps[0];
    e.dur = Math.round(last + frame);
    e.tol = Math.ceil(frame) + 1000;
  } else if (f.format === 'MP3' || f.format === 'FLAC') {
    const x = rawEnd(path, a, f.format);
    e.dur = Number(rescale(x.samples, 1000000n, BigInt(e.arate)));
    e.tol = f.format === 'MP3' && x.span > 131072 && !mp3TagFrames(path, x.first) ? Math.ceil(e.dur * 0.02) : 0;
  } else if (f.format === 'Ogg' || f.format === 'WAV' || f.format === 'AAC') {
    const s = soundEnd(path, a);
    e.dur = s ? s.us : 0;
    // ADTS: the frames counted when they span at most 128 KB, else the duration estimated
    e.tol = f.format === 'AAC' && s && s.span > 131072 ? Math.ceil(e.dur * 0.02) : 0;
    if (f.blockTimes) {
      // the raw data blocks of ffprobe's frames (their headers) x 1024 samples
      const pk = ffprobe(['-show_entries', 'packet=pos', path]).packets || [];
      const blocks = pk.reduce((n, p) => n + (readAt(path, Number(p.pos), 7)[6] & 3) + 1, 0);
      e.dur = Number(rescale(BigInt(blocks) * 1024n, 1000000n, BigInt(e.arate)));
    }
  }
  e.head = f.format === 'Ogg' ? oggHeaderBytes(fpath) : 0;
  return e;
}

function compare(e, g) {
  const errs = [];
  const w = (what, a, b) => { if (String(a) !== String(b)) errs.push(`${what} "${a}", want "${b}"`); };
  w('result', g.r, 0);
  w('format', g.format, e.format);
  w('video codec', g.vcodec, e.vcodec);
  w('sound codec', g.acodec, e.acodec);
  w('width', g.w, e.w);
  w('height', g.h, e.h);
  w('playable', g.playable, e.playable);
  w('reason', g.reason, e.reason);
  w('has_video', g.has_video, e.hasVideo);
  w('sound rate', g.arate, e.arate);
  w('sound channels', g.ach, e.ach);
  const [n, d] = String(g.fps).split('/').map(Number);
  if (e.fps.length && !e.fps.some((x) => d && Math.abs(n / d - x) <= x * 0.005))
    errs.push(`frame rate ${g.fps}, want ${e.fps.map((x) => x.toFixed(3)).join(' or ')}`);
  if (Math.abs(Number(g.duration) - e.dur) > e.tol) errs.push(`duration ${g.duration}, want ${e.dur} +- ${e.tol}`);
  const maxBytes = (2 << 20) + e.head, maxReads = 24 + Math.ceil(e.head / 49152);
  if (Number(g.io_bytes) > maxBytes || Number(g.io_reads) > maxReads)
    errs.push(`read ${g.io_bytes} bytes in ${g.io_reads} calls (headers only: at most ${maxBytes} bytes, ${maxReads} calls)`);
  const t = e.tags || { title: '', artist: '', album: '', date: '', track: '' };
  for (const k of ['title', 'artist', 'album'])
    w(`probe ${k}`, g[`probe_${k}`], cut(t[k], 95));
  if (e.tags)
    for (const [k, key] of Object.entries(TAG_KEYS)) w(`tag ${key}`, g[`tag_${key}`], cut(t[k], 127));
  return errs;
}

const { dump } = build();
let bad = 0;
const control = {};
for (const f of ALL) {
  const path = mediaPath(f.name, f.sub);
  const e = expect(f, path);
  const r = run(dump, ['probe', path]);
  const g = parseLines(r.stdout, {});
  let errs = r.status === 0 ? [] : [`dmx_dump probe exit ${r.status}`];
  if (e.tags) {
    const ri = run(dump, ['info', path]);
    parseLines(ri.stdout, g);
    if (ri.status !== 0 || g.error) errs.push(`dmx_dump info: exit ${ri.status} ${g.error || ''}`);
  }
  if (!errs.length) errs = compare(e, g);
  if (errs.length) {
    bad++;
    console.log(`${f.name}: WRONG`);
    for (const x of errs) console.log(`  ${x}`);
  } else {
    const tags = e.tags ? ` "${g.tag_TITLE}" / "${g.tag_ARTIST}" / "${g.tag_ALBUM}" / ${g.tag_DATE || '-'} / ${g.tag_TRACKNUMBER || '-'}` : '';
    console.log(`${f.name}: ${g.format}, ${g.has_video === '1' ? `${g.vcodec} ${g.w}x${g.h} ${g.fps}` : 'no video'}, ` +
                `${g.acodec}${g.arate !== '0' ? ` ${g.arate} Hz ${g.ach} ch` : ''}, ${g.duration} us` +
                `${e.tol ? ` (+- ${e.tol})` : ''}, ${g.playable === '1' ? 'playable' : 'not playable'}` +
                `${g.reason !== '-' ? ` (${g.reason})` : ''}, ${g.io_reads} reads / ${g.io_bytes} bytes;${tags}`);
    if (!control.verdict && f.playable === 0 && f.open !== false) control.verdict = { e, g: { ...g, playable: '1', reason: '-' } };
    if (!control.tag && e.tags && e.tags.artist) control.tag = { e, g: { ...g, tag_ARTIST: `${g.tag_ARTIST}x` } };
    if (!control.rate && f.noVideo && e.arate) control.rate = { e, g: { ...g, arate: String(e.arate === 48000 ? 44100 : 48000) } };
  }
}
for (const what of ['verdict', 'tag', 'rate']) {
  const c = control[what];
  if (!c) {
    console.log(`negative control: no file to plant a ${what} in`);
    bad++;
  } else if (compare(c.e, c.g).length) {
    console.log(`negative control: a planted wrong ${what} found wrong`);
  } else {
    console.log(`negative control: planted ${what} NOT found`);
    bad++;
  }
}
if (bad) {
  console.log(`PROBE WRONG: ${bad} file(s)`);
  process.exit(1);
}
console.log(`PROBE OK (${ALL.length} files)`);
