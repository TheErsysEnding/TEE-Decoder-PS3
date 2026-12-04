// fuzz_demux.mjs - leaf 1.3 G4: broken input ends in an error (or in fewer packets), never in a crash, a hang, a
// memory error or a leak. The test program is built with AddressSanitizer and UndefinedBehaviorSanitizer
// (build/dmx_dump_asan, -fno-sanitize-recover) and counts the demuxer's allocations; each case runs `dmx_dump fuzz`
// (open, read, seek to start / middle / near the end / beyond / before, read after each, probe, close) with a time
// limit of 20 s.
// Cases, per test file (seeded, the same every run): truncations at 27 lengths (the first bytes one by one, then
// growing, and near the end), 200 cases of 1 - 4 bytes flipped in the first 64 KB (headers), 60 in the last 64 KB
// (Cues, mfra, a moov at the end), 80 anywhere (clusters, moofs, frame headers), 30 runs of 8 bytes set to FF (huge
// sizes), 20 truncations with flips; V0.0.2's sound files (a choice of 18: Ogg Opus / Vorbis, ADTS with ID3v2 / ID3v1 /
// CRC, WAV / RF64 / EXTENSIBLE / id3 chunk, Matroska PCM and tag levels, the cover files, MP3) the same with half the
// flips; plus an empty file, random data of 5 lengths, random data behind each format's signature, and made files
// whose headers are right and whose rest is random (Ogg pages with right CRCs: Opus / Vorbis headers with a random
// setup and random packets; RIFF / RF64 with random chunks and formats; ADTS frames with random fields and payloads,
// behind an ID3v2 tag with random frames). The review's cases (leaf 2.2 G7): its files flipped too (ADTS of several
// blocks, with a PCE, behind ID3v2.4 tags; Ogg with a lost page, a chain of one serial, audio on the OpusTags page, a
// 3 MB picture in the comments; Matroska PCM without rate and channels); made Ogg streams with gaps in the page
// sequence, pages lost in a packet, chains (a new serial, the same serial again), granules up to the limits
// (2^63 - 1, -2^63, -2, random 64-bit, falling), Opus packets longer than 120 ms, comment headers that lie (vendor /
// comment lengths, counts) or carry a picture; RF64 with ds64 sizes near 2^63 / 2^64 and RIFF chunks of 0xFFFFFFFF
// bytes; ADTS of 2 - 4 raw data blocks with and without CRC (block positions right, beyond the frame, falling, too
// close), channel configuration 0 with a random PCE or none; ID3v2.4 tags with every frame flag (grouping, data
// length, unsynchronisation, compression, encryption), the header's unsynchronisation, sizes synchsafe and plain
// (iTunes) and wrong; and allocation failures: every allocation of a clean run of 23 files (every demuxer; one a
// 28 s ADTS stream whose seeks grow the scan's marks) made to fail in turn, with all after it (DMX_ALLOC_FAIL) -
// about 19,900 cases. Each family of made files (Ogg, RIFF / RF64,
// ADTS, ID3v2.4) must have files that open and return packets (else they test nothing but the refusal). The broken
// files are not copied: the test's file functions (plat_file.c) cut and flip on reading (DMX_FUZZ).
// Leaf 2.5 (MP3 / FLAC / Vorbis): their files flipped the same way (raw MP3 with Xing / VBRI / junk / MPEG-2, MP2,
// FLAC with and without a seek table, behind ID3v2, 5.1, Ogg / WebM Vorbis, Matroska MP3 / FLAC) and in the
// allocation failures; made MP3 streams (every version and layer, free format, bit rates changing, Xing / Info frames
// with random flags, counts, TOCs and LAME delays, VBRI tables of every entry size, streams of another version or
// mode in between, ID3v2 in front, ID3v1 / APEv2 behind) and made FLAC files (STREAMINFOs at their limits, frame
// headers with a right CRC-8 - every block size, rate, channel assignment and sample size code, fixed and variable
// blocking, numbers up to 2^36 - with random subframes and a right or wrong CRC-16, seek tables of random points,
// lying comment and picture lengths, broken block chains). And the decoders: build/adec_fuzz_asan (build.sh adec:
// the demuxer and src/audio/adec.c with minimp3, dr_flac and stb_vorbis under the same sanitizers) reads each broken
// MP3 / FLAC / Vorbis file as the player does and decodes every packet of its sound track - the flipped real files,
// every made MP3 / FLAC / Ogg Vorbis file (random setup headers too) - never a crash, a hang, a sanitizer report or a
// count beyond the room it was given.
// Negative controls first: a planted heap overflow, a leak, a hang and an integer overflow must each be caught, and a
// heap overflow planted in the decoder stage.
// Prints DEMUX FUZZ OK when every case passes; exits 1 otherwise (each failure with the command that repeats it).
import { spawn, spawnSync } from 'node:child_process';
import { openSync, readSync, closeSync, statSync, mkdirSync, writeFileSync, rmSync, readFileSync } from 'node:fs';
import { join } from 'node:path';
import { cpus } from 'node:os';
import { FILES, AUDIO, MEDIA, ROOT, mediaPath, build } from './media.mjs';

const LIMIT_MS = 20000;            // a case's time limit (the slowest clean one takes about 0.1 s)
const JOBS = Math.max(1, Math.min(6, cpus().length - 2));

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

function readAt(path, pos, n) {
  const fd = openSync(path, 'r');
  const b = Buffer.alloc(n);
  const got = readSync(fd, b, 0, n, pos);
  closeSync(fd);
  return b.subarray(0, got);
}

// an Ogg page (RFC 3533) with its CRC: header type flags, granule position, serial, sequence, packets
const OGG_T = Array.from({ length: 256 }, (_, i) => {
  let c = i << 24;
  for (let k = 0; k < 8; k++) c = c & 0x80000000 ? (c << 1) ^ 0x04C11DB7 : c << 1;
  return c >>> 0;
});
function oggPage(flags, granule, serial, seq, packets, open = false) {
  // (open: the last packet goes on on the next page - its length a multiple of 255, no lacing value below 255)
  const segs = [];
  packets.forEach((p, i) => {
    let n = p.length;
    for (; n >= 255; n -= 255) segs.push(255);
    if (!(open && i === packets.length - 1)) segs.push(n);
  });
  const h = Buffer.alloc(27 + segs.length);
  h.write('OggS', 0);
  h[5] = flags;
  h.writeBigInt64LE(BigInt(granule), 6);
  h.writeUInt32LE(serial >>> 0, 14);
  h.writeUInt32LE(seq >>> 0, 18);
  h[26] = segs.length;
  segs.forEach((x, i) => { h[27 + i] = x; });
  const page = Buffer.concat([h, ...packets]);
  let c = 0;
  for (const x of page) c = ((c << 8) ^ OGG_T[((c >>> 24) ^ x) & 255]) >>> 0;
  page.writeUInt32LE(c, 22);
  return page;
}

function casesFor(name, path, seed, part = 1) {
  const size = statSync(path).size, r = rng(seed), out = [];
  const many = (n) => Math.round(n * part);
  const head = readAt(path, 0, Math.min(size, 65536));
  const tailPos = Math.max(0, size - 65536), tail = readAt(path, tailPos, size - tailPos);
  const rnd = (n) => Math.floor(r() * n);
  const lens = [0, 1, 2, 3, 4, 7, 8, 12, 16, 31, 32, 33, 44, 64, 100, 256, 500, 1000, 2048, 4096, 10000, 65536,
                262144, 1 << 20, size - 1, size - 13, size - 1000, Math.floor(size / 2)];
  for (const l of [...new Set(lens)].filter((x) => x >= 0 && x < size).slice(0, 27))
    out.push({ name, path, fuzz: `t=${l}`, what: `cut at ${l}` });
  const flips = (base, buf, k) => {
    const parts = [];
    for (let i = 0; i < k; i++) parts.push(`${base + rnd(buf.length)}:${(1 + rnd(255)).toString(16)}`);
    return parts.join(',');
  };
  for (let c = 0; c < many(200); c++) out.push({ name, path, fuzz: flips(0, head, 1 + rnd(4)), what: 'flipped header bytes' });
  for (let c = 0; c < many(60); c++) out.push({ name, path, fuzz: flips(tailPos, tail, 1 + rnd(4)), what: 'flipped tail bytes' });
  for (let c = 0; c < many(80); c++) {
    const parts = [];
    for (let i = 1 + rnd(4); i > 0; i--) parts.push(`${rnd(size)}:${(1 + rnd(255)).toString(16)}`);
    out.push({ name, path, fuzz: parts.join(','), what: 'flipped bytes anywhere' });
  }
  for (let c = 0; c < many(30); c++) {
    const at = rnd(Math.max(1, head.length - 8)), parts = [];
    for (let i = 0; i < 8 && at + i < head.length; i++) parts.push(`${at + i}:${(head[at + i] ^ 0xff).toString(16)}`);
    out.push({ name, path, fuzz: parts.join(','), what: '8 bytes set to ff' });
  }
  for (let c = 0; c < many(20); c++) {
    const cut = 1000 + rnd(Math.max(1, Math.min(size, 4 << 20) - 1000));
    out.push({ name, path, fuzz: `t=${cut},${flips(0, head.subarray(0, Math.min(head.length, cut)), 2)}`,
               what: 'cut and flipped' });
  }
  return out;
}

const DMX_LINE = /^fuzz open=\d packets=\d+ last=-?\d+ leak=0$/m;
const ADEC_LINE = /^adec open=\d codec=\d+ packets=\d+ frames=\d+ refused=\d bad=0$/m;

function runCase(bin, c, env = {}, limit = LIMIT_MS) {
  return new Promise((resolve) => {
    const t0 = Date.now();
    const adec = !!c.adec;
    const p = spawn(adec ? c.adec : bin, adec ? [c.path] : ['fuzz', c.path], { env: { ...process.env, DMX_FUZZ: c.fuzz || '', ...env,
      ASAN_OPTIONS: 'abort_on_error=1:detect_stack_use_after_return=1', UBSAN_OPTIONS: 'print_stacktrace=1' } });
    let out = '', err = '', hung = false;
    const timer = setTimeout(() => { hung = true; p.kill('SIGKILL'); }, limit);
    p.stdout.on('data', (d) => { out += d; });
    p.stderr.on('data', (d) => { err += d; });
    p.on('close', (code, sig) => {
      clearTimeout(timer);
      const problems = [];
      if (hung) problems.push(`no end after ${limit / 1000} s (a hang)`);
      else if (code !== 0) problems.push(`exit ${code}${sig ? ` (${sig})` : ''}`);
      if (/AddressSanitizer|runtime error|LeakSanitizer/.test(err)) problems.push('sanitizer report');
      if (!hung && !(adec ? ADEC_LINE : DMX_LINE).test(out)) problems.push('no clean result line');
      resolve({ c, problems, out, err: err.slice(0, 2000), ms: Date.now() - t0 });
    });
  });
}

const decodedMade = [];
async function pool(bin, cases) {
  const fails = [], made = [];
  let i = 0, slow = 0;
  async function worker() {
    while (i < cases.length) {
      const c = cases[i++];
      const r = await runCase(bin, c, c.env || {});
      slow = Math.max(slow, r.ms);
      if (r.problems.length) fails.push(r);
      if (c.what === 'made') made.push(r);
      if (c.what === 'decoded') decodedMade.push(r);
    }
  }
  await Promise.all(Array.from({ length: JOBS }, worker));
  return { fails, slow, made };
}

const { asan } = build();
// the decoder stage's program (build.sh adec)
const adecBin = spawnSync('sh', [join(ROOT, 'player', 'tests', 'demux', 'build.sh'), 'adec'], { encoding: 'utf8' }).stdout.trim();
let bad = 0;

// negative controls: each planted fault must be caught
const ctl = { path: mediaPath('annexb_vt.h265'), fuzz: '' };
for (const plant of ['overflow', 'leak', 'hang', 'ubsan']) {
  const r = await runCase(asan, ctl, { DMX_PLANT: plant }, 5000);
  if (r.problems.length) console.log(`negative control ${plant}: caught (${r.problems.join(', ')})`);
  else { console.log(`negative control ${plant}: NOT caught`); bad++; }
}
{
  const actl = { path: mediaPath('snd_mp3_vbr_v2_st44.mp3', 'audio'), fuzz: '', adec: adecBin };
  const clean = await runCase(asan, actl, {}, 20000);
  const r = await runCase(asan, actl, { DMX_PLANT: 'adec' }, 20000);
  if (!clean.problems.length && r.problems.length) console.log(`negative control adec: caught (${r.problems.join(', ')}); the same run unplanted clean`);
  else { console.log(`negative control adec: ${clean.problems.length ? `the clean run failed (${clean.problems.join(', ')})` : 'NOT caught'}`); bad++; }
}

// the cases
const cases = [];
FILES.forEach((f, k) => cases.push(...casesFor(f.name, mediaPath(f.name), 4000 + k)));
const SOUND = ['snd_opus_ogg_032k_mono48.opus', 'snd_opus_ogg_pages_st48.opus', 'snd_opus_ogg_51_48.opus', 'snd_vorbis_ogg_st44.ogg',
               'snd_vorbis_ogg_modes.ogg', 'snd_aac_adts_032k_mono44.aac', 'snd_aac_adts_256k_st48.aac', 'snd_aac_adts_crc_mono48.aac',
               'snd_wav_u8_mono44.wav', 'snd_wav_f64_mono48.wav', 'snd_wav_s16_rf64_st48.wav', 'snd_wav_s24_51_48.wav',
               'snd_wav_s16_id3_st44.wav', 'snd_pcm_mka_s24_st96.mka', 'snd_opus_mka_levels.mka', 'snd_opus_mka_320k_st48.mka',
               'snd_aac_m4a_256k_st44_at.m4a', 'snd_mp3_128k_st44.mp3',
               // the review's files (the two with a 3 MB picture: a fifth of the cases - each reads 3 MB)
               'snd_aac_adts_blocks_crc_st44.aac', 'snd_aac_adts_blocks_st44.aac', 'snd_aac_adts_pce_21_48.aac',
               'snd_aac_adts_id3v24_st48.aac', 'snd_opus_ogg_lost_st48.opus', 'snd_opus_ogg_chain_same.opus',
               'snd_opus_ogg_shared_st48.opus', 'snd_pcm_mka_nodef_mono8.mka', 'snd_opus_ogg_bigtags_st48.opus',
               'snd_vorbis_ogg_bigtags_st44.ogg',
               // leaf 2.5: MP3 (Xing + LAME, MPEG-2, VBRI, junk, no tag), MP2, FLAC (seek table, none, 5.1, ID3v2 in
               // front), Vorbis (libvorbis, 5.1, WebM), MP3 / FLAC in Matroska
               'snd_mp3_vbr_v2_st44.mp3', 'snd_mp3_032k_mono22.mp3', 'snd_mp3_vbri_st44.mp3', 'snd_mp3_junk_st48.mp3',
               'snd_mp3_notag_st44.mp3', 'snd_mp2_192k_st48.mp2', 'snd_flac_16_st48_seek.flac', 'snd_flac_24_st96.flac',
               'snd_flac_16_51_48.flac', 'snd_flac_16_st44_id3.flac', 'snd_vorbis_ogg_064k_st44.ogg',
               'snd_vorbis_ogg_51_48.ogg', 'snd_vorbis_webm_128k_st44.webm', 'snd_mp3_mka_128k_st44.mka',
               'snd_flac_mka_st48.mka'];
SOUND.forEach((n, k) => {
  const f = AUDIO.find((x) => x.name === n);
  if (!f) throw new Error(`${n}: not in media.mjs AUDIO`);
  cases.push(...casesFor(n, mediaPath(n, f.sub), 5000 + k, /bigtags/.test(n) ? 0.2 : 0.5));
});
// allocation failures: the n-th allocation of a clean run and every later one fail (n = 1 .. all of them)
const dir = join(MEDIA, 'fuzz');
mkdirSync(dir, { recursive: true });
// a long ADTS stream (the frames of snd_aac_adts_128k_st44.aac four times, about 28 s, beyond the 128 KB counted at
// open): the seeks' scans walk past the 512th frame, where the array of marks grows - that allocation failing must
// end the seek in an error (the review found the scan going round forever there)
const longAdts = join(dir, 'alloc_adts_long.aac');
{
  const src = readFileSync(mediaPath('snd_aac_adts_128k_st44.aac', 'audio'));
  let at = 0;
  if (src.subarray(0, 3).toString('latin1') === 'ID3')
    at = 10 + ((src[6] & 127) << 21 | (src[7] & 127) << 14 | (src[8] & 127) << 7 | (src[9] & 127)) + (src[5] & 0x10 ? 10 : 0);
  const frames = [];
  while (at + 7 <= src.length && src[at] === 0xFF && (src[at + 1] & 0xF6) === 0xF0) {
    const len = ((src[at + 3] & 3) << 11) | (src[at + 4] << 3) | (src[at + 5] >> 5);
    if (len < 7 || at + len > src.length) break;
    frames.push(src.subarray(at, at + len));
    at += len;
  }
  if (frames.length < 200) {
    console.log(`snd_aac_adts_128k_st44.aac: only ${frames.length} ADTS frames found`);
    bad++;
  }
  writeFileSync(longAdts, Buffer.concat([...frames, ...frames, ...frames, ...frames]));
}
const ALLOC = ['mkv_hevc_opus.mkv', 'mp4_hevc_hvc1_aac.mp4', 'fmp4_hevc_sidx.mp4', 'ivf_vp9.ivf', 'annexb_hevc.hevc',
               'webm_vp9_opus.webm', 'audio/snd_aac_m4a_256k_st44_at.m4a', 'audio/snd_opus_webm_064k_st48.webm',
               'audio/snd_aac_adts_032k_mono44.aac', 'audio/snd_aac_adts_320k_st44.aac', 'audio/snd_aac_adts_blocks_crc_st44.aac',
               'audio/snd_aac_adts_pce_21_48.aac', 'audio/snd_aac_adts_id3v24_st48.aac', 'audio/snd_opus_ogg_032k_mono48.opus',
               'audio/snd_opus_ogg_lost_st48.opus', 'audio/snd_opus_ogg_bigtags_st48.opus', 'audio/snd_vorbis_ogg_st44.ogg',
               'audio/snd_vorbis_ogg_bigtags_st44.ogg', 'audio/snd_wav_s16_rf64_st48.wav', 'audio/snd_wav_s16_id3_st44.wav',
               'audio/snd_pcm_mka_nodef_mono8.mka', 'audio/snd_opus_mka_levels.mka', longAdts,
               'audio/snd_mp3_vbr_v2_st44.mp3', 'audio/snd_mp3_vbri_st44.mp3', 'audio/snd_mp3_notag_st44.mp3',
               'audio/snd_flac_16_st48_seek.flac', 'audio/snd_flac_24_st96.flac', 'audio/snd_flac_16_st44_id3.flac',
               'audio/snd_vorbis_webm_128k_st44.webm', 'audio/snd_flac_mka_st48.mka'];
let allocCases = 0;
for (const n of ALLOC) {
  const [sub, name] = n === longAdts ? ['', 'alloc_adts_long.aac'] : n.includes('/') ? n.split('/') : ['', n];
  const path = n === longAdts ? longAdts : mediaPath(name, sub);
  const clean = spawnSync(asan, ['fuzz', path], { encoding: 'utf8', env: { ...process.env, DMX_FUZZ: '' } });
  const m = /^allocs (\d+)$/m.exec(clean.stdout);
  if (clean.status !== 0 || !m || !/^fuzz open=1 packets=[1-9]/m.test(clean.stdout)) {
    console.log(`${name}: its clean run failed (${clean.status}): ${clean.stdout.slice(0, 200)}`);
    bad++;
    continue;
  }
  for (let k = 1; k <= Number(m[1]); k++, allocCases++)
    cases.push({ name, path, fuzz: '', env: { DMX_ALLOC_FAIL: String(k) }, what: `allocation ${k} of ${m[1]} and the later ones fail` });
}
console.log(`allocation failures: ${allocCases} cases over ${ALLOC.length} files`);
{
  const r = rng(77);
  const bytes = (n) => Buffer.from(Array.from({ length: n }, () => Math.floor(r() * 256)));
  const make = (n, data) => { const p = join(dir, n); writeFileSync(p, data); cases.push({ name: n, path: p, fuzz: '', what: 'made' }); };
  make('empty.bin', Buffer.alloc(0));
  for (const n of [1, 100, 4096, 65537, 1 << 20]) make(`random_${n}.bin`, bytes(n));
  const sig = {
    'ebml.mkv': Buffer.from([0x1a, 0x45, 0xdf, 0xa3]), 'ebml_seg.mkv': Buffer.from([0x1a, 0x45, 0xdf, 0xa3, 0x80, 0x18, 0x53, 0x80, 0x67, 0x01, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff]),
    'dkif.ivf': Buffer.concat([Buffer.from('DKIF'), Buffer.from([0, 0, 32, 0]), Buffer.from('VP90')]),
    'ftyp.mp4': Buffer.concat([Buffer.from([0, 0, 0, 16]), Buffer.from('ftypisom'), Buffer.from([0, 0, 0, 0])]),
    'moov.mp4': Buffer.concat([Buffer.from([0, 0, 0x10, 0]), Buffer.from('moov')]),
    'annexb.hevc': Buffer.from([0, 0, 0, 1, 0x40, 0x01]),
    'oggs.ogg': Buffer.from([0x4F, 0x67, 0x67, 0x53, 0, 2]),
    'riff.wav': Buffer.concat([Buffer.from('RIFF'), Buffer.from([0x40, 0x9C, 0, 0]), Buffer.from('WAVEfmt ')]),
    'rf64.wav': Buffer.concat([Buffer.from('RF64'), Buffer.from([0xFF, 0xFF, 0xFF, 0xFF]), Buffer.from('WAVEds64')]),
    'adts.aac': Buffer.from([0xFF, 0xF1, 0x50, 0x80]),
    'id3_adts.aac': Buffer.from([0x49, 0x44, 0x33, 4, 0, 0, 0, 0, 0, 0, 0xFF, 0xF1, 0x50, 0x80]),
    'id3.mp3': Buffer.from([0x49, 0x44, 0x33, 3, 0, 0, 0, 0, 1, 0]),
  };
  for (const [n, s] of Object.entries(sig)) {
    make(`sig_${n}`, Buffer.concat([s, bytes(20000)]));
    make(`sig_short_${n}`, Buffer.concat([s, bytes(40)]));
  }
  // V0.0.2's sound formats: right headers, the rest random
  const u16 = (v) => { const b = Buffer.alloc(2); b.writeUInt16LE(v & 0xFFFF); return b; };
  const u32 = (v) => { const b = Buffer.alloc(4); b.writeUInt32LE(v >>> 0); return b; };
  const u64 = (v) => { const b = Buffer.alloc(8); b.writeBigUInt64LE(BigInt(v)); return b; };
  const pick = (a) => a[Math.floor(r() * a.length)];
  const opusHead = (ch, fam) => Buffer.concat([Buffer.from('OpusHead'), Buffer.from([1, ch]), u16(312), u32(48000), u16(0),
    Buffer.from([fam]), fam ? Buffer.concat([Buffer.from([Math.ceil(ch / 2), ch >> 1]), bytes(ch)]) : Buffer.alloc(0)]);
  const vorbisId = () => Buffer.concat([Buffer.from([1]), Buffer.from('vorbis'), u32(0), Buffer.from([2]), u32(44100), u32(0),
    u32(128000), u32(0), Buffer.from([pick([0xB8, 0x88, 0xBB, 0x8B, 0x00, 0xFF]), 1])]);
  const comments = (magic) => Buffer.concat([magic, u32(4), Buffer.from('TEST'), u32(2), u32(11), Buffer.from('TITLE=Titel'),
    u32(Math.floor(r() * 300)), bytes(12)]);
  for (let v = 0; v < 6; v++) {
    const serial = Math.floor(r() * 2 ** 32), pages = [];
    const vorbis = v >= 3;
    pages.push(oggPage(2, 0n, serial, 0, [vorbis ? vorbisId() : opusHead(pick([1, 2, 6]), v === 2 ? 1 : 0)]));
    pages.push(oggPage(0, 0n, serial, 1, vorbis ? [comments(Buffer.from('\x03vorbis', 'latin1')),
      Buffer.concat([Buffer.from('\x05vorbis', 'latin1'), bytes(50 + Math.floor(r() * 400))])] : [comments(Buffer.from('OpusTags'))]));
    let gp = 0n;
    for (let k = 0; k < 30; k++) {
      const pk = Array.from({ length: 1 + Math.floor(r() * 6) }, () => bytes(Math.floor(r() * 700)));
      gp += BigInt(Math.floor(r() * 9000));
      const last = k === 29;
      pages.push(oggPage((pick([0, 0, 0, 1]) && k ? 1 : 0) | (last ? 4 : 0), r() < 0.1 ? -1n : gp, serial, 2 + k, pk));
    }
    make(`made_ogg_${vorbis ? 'vorbis' : 'opus'}_${v}.ogg`, Buffer.concat(pages));
  }
  // WAV: right formats (PCM 8 - 32 bit, float 32 / 64, EXTENSIBLE with a right mask and GUID) and random ones, in
  // RIFF and RF64, with LIST INFO / id3 chunks, data sizes right, too large, 0xFFFFFFFF
  const fmt = (tag, ch, rate, bits, ext, mask, sub) => {
    const block = ch * Math.ceil(bits / 8);
    const base = Buffer.concat([u16(tag), u16(ch), u32(rate), u32(rate * block), u16(block), u16(bits)]);
    return ext ? Buffer.concat([base, u16(22), u16(bits), u32(mask), u16(sub), Buffer.from('000000001000800000aa00389b71', 'hex')]) : base;
  };
  const goodFmt = () => {
    const ch = pick([1, 2, 6]), rate = pick([44100, 48000, 96000]), kind = pick(['pcm', 'float', 'ext']);
    if (kind === 'pcm') return fmt(1, ch, rate, pick([8, 16, 24, 32]), 0);
    if (kind === 'float') return fmt(3, ch, rate, pick([32, 64]), 0);
    const fl = r() < 0.3;
    return fmt(0xFFFE, ch, rate, fl ? 32 : pick([16, 24, 32]), 1, { 1: 4, 2: 3, 6: 0x3F }[ch], fl ? 3 : 1);
  };
  const badFmt = () => fmt(pick([1, 3, 1, 0xFFFE, 2, 0x55]), pick([1, 2, 6, 0, 9]), pick([44100, 48000, 96000, 0, 7]),
    pick([8, 16, 24, 32, 64, 12]), r() < 0.5, Math.floor(r() * 2 ** 32), pick([1, 3, 0x55]));
  const chunk = (id, data) => Buffer.concat([Buffer.from(id), u32(data.length), data, data.length & 1 ? Buffer.alloc(1) : Buffer.alloc(0)]);
  for (let v = 0; v < 10; v++) {
    const good = v < 4 || v === 7 || v === 8;
    const body = [chunk('fmt ', good ? goodFmt() : badFmt())];
    if (v & 2) body.push(chunk('LIST', Buffer.concat([Buffer.from('INFO'), chunk('INAM', bytes(20)), chunk('IART', bytes(9)), bytes(30)])));
    if (v & 4) body.push(chunk('id3 ', Buffer.concat([Buffer.from([0x49, 0x44, 0x33, 3, 0, 0x80, 0, 0, 1, 0]), bytes(128)])));
    const dsize = v === 7 ? 0xFFFFFFFF : v === 3 || v === 5 ? 30000 : 20000;
    body.push(Buffer.concat([Buffer.from('data'), u32(dsize), bytes(20000)]));
    const all = Buffer.concat(body);
    if (v >= 7)
      make(`made_rf64_${v}.wav`, Buffer.concat([Buffer.from('RF64'), u32(0xFFFFFFFF), Buffer.from('WAVE'),
        chunk('ds64', Buffer.concat([u64(all.length + 4), u64(v === 9 ? Math.floor(r() * 2 ** 40) : 20000), u64(5000), u32(0)])), all]));
    else make(`made_riff_${v}.wav`, Buffer.concat([Buffer.from('RIFF'), u32(all.length + 4), Buffer.from('WAVE'), all]));
  }
  make('made_riff_chunks.wav', Buffer.concat([Buffer.from('RIFF'), u32(40000), Buffer.from('WAVE'), bytes(30000)]));
  // ADTS: 200 frames of one stream (right fields: LC, a rate, mono / stereo, with or without CRC; random lengths and
  // payloads) or of random fields, behind an ID3v2 tag with random frames, before an ID3v1 tag
  const adtsHead = (id, profile, sfi, ch, len, blocks) => Buffer.from([0xFF, id, (profile << 6) | (sfi << 2) | ((ch >> 2) & 1),
    ((ch & 3) << 6) | ((len >> 11) & 3), (len >> 3) & 0xFF, ((len & 7) << 5) | 0x1F, 0xFC | blocks]);
  for (let v = 0; v < 6; v++) {
    const good = v < 4;
    const id = pick([0xF1, 0xF9, 0xF0, 0xF8]), profile = good ? 1 : pick([1, 0, 3]), sfi = good ? pick([3, 4, 8]) : pick([3, 11, 13, 15]);
    const ch = good ? pick([1, 2]) : pick([2, 0, 7]);
    const frames = Array.from({ length: 200 }, () => {
      const crc = (id & 1) === 0, blocks = good ? 0 : pick([0, 0, 3]);
      const len = good ? (crc ? 9 : 7) + Math.floor(r() * 600) : pick([7, 8, 9, 200, 400, 8191, 300]);
      const h = adtsHead(good ? id : pick([0xF1, 0xF0, 0xF9]), profile, good ? sfi : pick([sfi, 4]), ch, len, blocks);
      return Buffer.concat([h, bytes(Math.max(0, len - 7))]);
    });
    const id3 = v & 1 ? Buffer.concat([Buffer.from([0x49, 0x44, 0x33, pick([2, 3, 4]), 0, pick([0, 0x40, 0x80]), 0, 0, 2, 0]), bytes(256)]) : Buffer.alloc(0);
    make(`made_adts_${v}.aac`, Buffer.concat([id3, ...frames, v & 2 ? Buffer.concat([Buffer.from('TAG'), bytes(125)]) : Buffer.alloc(0)]));
  }

  // ---- the review's cases ----
  // Ogg: an Opus stream (headers right) whose data pages break the rules: gaps in the sequence, pages of a packet
  // lost, chains of a new serial and of the same serial, granules at the limits, packets of more than 120 ms
  const I64 = [2n ** 63n - 1n, 2n ** 63n - 2n, -(2n ** 63n), -2n, -1n, 0n, 2n ** 62n];
  const rnd64 = () => BigInt.asIntN(64, (BigInt(Math.floor(r() * 2 ** 32)) << 32n) | BigInt(Math.floor(r() * 2 ** 32)));
  const opusPacket = () => {
    // TOC: any config, code 0 - 3; code 3: a frame count (up to 63: 120 ms and far beyond)
    const code = Math.floor(r() * 4), toc = (Math.floor(r() * 32) << 3) | (r() < 0.5 ? 4 : 0) | code;
    const head = code === 3 ? [toc, (r() < 0.5 ? 0x80 : 0) | Math.floor(r() * 64)] : [toc];
    return Buffer.concat([Buffer.from(head), bytes(Math.floor(r() * 300))]);
  };
  const opusLink = (serial, seq0, v, gpOf) => {
    const pages = [oggPage(2, 0n, serial, seq0, [opusHead(pick([1, 2]), 0)]),
                   oggPage(0, 0n, serial, seq0 + 1, [comments(Buffer.from('OpusTags'))])];
    let seq = seq0 + 2, gp = 0n, spilled = false;
    for (let k = 0; k < 24; k++) {
      // a packet over pages: a page whose last packet goes on, the next flagged as continued (mostly)
      const pk = Array.from({ length: 1 + Math.floor(r() * 4) }, opusPacket);
      const spill = r() < 0.4, flags = spilled ? (r() < 0.8 ? 1 : 0) : r() < 0.15 ? 1 : 0;
      if (spill) pk.push(bytes(255 * (1 + Math.floor(r() * 3))));
      gp += BigInt(Math.floor(r() * 5000));
      const page = oggPage(flags, gpOf(k, gp), serial, seq, pk, spill);
      spilled = spill;
      // sequence gaps: a page skipped now and then (v 0), the numbers jumping (v 1)
      seq += v === 0 && r() < 0.2 ? 2 : v === 1 && r() < 0.1 ? Math.floor(r() * 2 ** 31) : 1;
      if (!(v === 0 && r() < 0.15)) pages.push(page);       // (v 0: some pages lost)
    }
    return pages;
  };
  for (let v = 0; v < 8; v++) {
    const serial = Math.floor(r() * 2 ** 32);
    const gpOf = v === 2 ? () => pick(I64) : v === 3 ? () => rnd64() : v === 4 ? (k) => BigInt(100000 - k * 4000) : (k, gp) => gp;
    let pages = opusLink(serial, 0, v, gpOf);
    if (v === 5) pages = pages.concat(opusLink(serial, 0, 9, (k, gp) => gp));                       // the same serial again
    if (v === 6) pages = pages.concat(opusLink((serial + 1) >>> 0, 0, 9, (k, gp) => gp));           // a new serial
    if (v === 7) {                                                                                  // interleaved new BOS
      const other = opusLink((serial + 7) >>> 0, 0, 9, (k, gp) => gp);
      pages = [pages[0], pages[1], other[0], ...pages.slice(2, 10), other[1], ...other.slice(2), ...pages.slice(10)];
    }
    make(`made_ogg2_${v}.opus`, Buffer.concat(pages));
  }
  // comment headers that lie or are large: vendor / comment lengths past the packet, counts too large, a picture of
  // 200 KB first; Vorbis' setup header behind it
  const lyingComments = (magic, w) => {
    const c = [magic];
    if (w === 0) c.push(u32(0xFFFFFFFF), bytes(40));
    else if (w === 1) c.push(u32(4), Buffer.from('TEST'), u32(0xFFFFFFFF), u32(11), Buffer.from('TITLE=Titel'));
    else if (w === 2) c.push(u32(4), Buffer.from('TEST'), u32(3), u32(11), Buffer.from('TITLE=Titel'), u32(0x7FFFFFFF), bytes(60));
    else {
      const pic = Buffer.concat([Buffer.from('METADATA_BLOCK_PICTURE='), bytes(200000).map((x) => 65 + (x % 26))]);
      c.push(u32(4), Buffer.from('TEST'), u32(3), u32(pic.length), pic, u32(11), Buffer.from('TITLE=Titel'),
             u32(70000), Buffer.from('ARTIST='), bytes(69993).map((x) => 65 + (x % 26)));
    }
    return Buffer.concat(c);
  };
  for (let w = 0; w < 4; w++) {
    for (const vorbis of [false, true]) {
      const serial = Math.floor(r() * 2 ** 32);
      const heads = vorbis ? [lyingComments(Buffer.from('\x03vorbis', 'latin1'), w), Buffer.concat([Buffer.from('\x05vorbis', 'latin1'), bytes(300)])]
        : [lyingComments(Buffer.from('OpusTags'), w)];
      // the headers over pages of at most 16 lacing values (4 KB)
      const lace = [];
      for (const h of heads) { let n = h.length; for (; n >= 255; n -= 255) lace.push(255); lace.push(n); }
      const body = Buffer.concat(heads), pages = [oggPage(2, 0n, serial, 0, [vorbis ? vorbisId() : opusHead(2, 0)])];
      let seq = 1, off = 0;
      for (let i = 0; i < lace.length; i += 16) {
        const chunk = lace.slice(i, i + 16), n = chunk.reduce((a, b) => a + b, 0);
        const h = Buffer.alloc(27 + chunk.length);
        h.write('OggS', 0);
        h[5] = i && lace[i - 1] === 255 ? 1 : 0;
        h.writeBigInt64LE(i + 16 >= lace.length ? 0n : -1n, 6);
        h.writeUInt32LE(serial >>> 0, 14);
        h.writeUInt32LE(seq++, 18);
        h[26] = chunk.length;
        chunk.forEach((x, j) => { h[27 + j] = x; });
        const page = Buffer.concat([h, body.subarray(off, off + n)]);
        off += n;
        let c = 0;
        for (const x of page) c = ((c << 8) ^ OGG_T[((c >>> 24) ^ x) & 255]) >>> 0;
        page.writeUInt32LE(c, 22);
        pages.push(page);
      }
      let gp = 0n;
      for (let k = 0; k < 10; k++) {
        gp += 2880n;
        pages.push(oggPage(k === 9 ? 4 : 0, gp, serial, seq++, [vorbis ? bytes(200) : opusPacket(), opusPacket()]));
      }
      make(`made_ogg3_${vorbis ? 'vorbis' : 'opus'}_${w}.ogg`, Buffer.concat(pages));
    }
  }
  // RF64 / RIFF sizes at the limits: ds64 RIFF / data sizes near 2^63 and 2^64, a chunk table of 2^32 - 1 entries,
  // RIFF chunks of 0xFFFFFFFF bytes before the data
  const BIG = [2n ** 64n - 1n, 2n ** 63n, 2n ** 63n - 1n, 2n ** 63n - 2n, 2n ** 62n, 20001n, 0n];
  for (let v = 0; v < 8; v++) {
    const body = Buffer.concat([chunk('fmt ', fmt(1, 2, 48000, 16, 0)), Buffer.concat([Buffer.from('data'), u32(0xFFFFFFFF), bytes(20000)])]);
    const ds = Buffer.alloc(28);
    ds.writeBigUInt64LE(BIG[v % BIG.length], 0);
    ds.writeBigUInt64LE(BIG[(v * 3 + 1) % BIG.length], 8);
    ds.writeBigUInt64LE(BIG[(v * 5 + 2) % BIG.length], 16);
    ds.writeUInt32LE(v & 1 ? 0xFFFFFFFF : 0, 24);
    make(`made_rf64x_${v}.wav`, Buffer.concat([Buffer.from('RF64'), u32(0xFFFFFFFF), Buffer.from('WAVE'), chunk('ds64', ds), body]));
  }
  for (let v = 0; v < 4; v++) {
    // the chunk of 0xFFFFFFFF bytes before the data (its end beyond the file: the data cannot be found) or after it
    // (the data's size right, or 0xFFFFFFFF: to the end)
    const big = Buffer.concat([Buffer.from(pick(['LIST', 'JUNK', 'id3 ', 'bext'])), u32(0xFFFFFFFF - v), bytes(64)]);
    const f = chunk('fmt ', fmt(1, 1, 44100, 16, 0));
    const data = Buffer.concat([Buffer.from('data'), u32(v === 3 ? 0xFFFFFFFF : 20000), bytes(20000)]);
    const parts = v === 0 ? [f, big, data] : v === 1 ? [big, f, data] : [f, data, big];
    make(`made_riffx_${v}.wav`, Buffer.concat([Buffer.from('RIFF'), u32(0xFFFFFFFF), Buffer.from('WAVE'), ...parts]));
  }
  // ADTS of several raw data blocks: with CRC (positions right, beyond the frame, falling, too close) and without;
  // channel configuration 0 with a random PCE first (or another element)
  const bitw = () => {
    const out = [];
    let acc = 0, n = 0;
    const put = (v, k) => { for (let i = k - 1; i >= 0; i--) { acc = (acc << 1) | ((v >> i) & 1); if (++n === 8) { out.push(acc); acc = 0; n = 0; } } };
    return { put, align: () => { while (n) put(0, 1); }, bytes: () => { const b = Buffer.from(out); return n ? Buffer.concat([b, Buffer.from([acc << (8 - n)])]) : b; } };
  };
  const pce = () => {
    const w = bitw(), cnt = () => Math.floor(r() * 16);
    const nf = cnt(), ns = cnt() >> 1, nb = cnt() >> 1, nl = Math.floor(r() * 4), na = Math.floor(r() * 8), nc = cnt();
    w.put(5, 3); w.put(Math.floor(r() * 16), 4); w.put(1, 2); w.put(3, 4);
    w.put(nf, 4); w.put(ns, 4); w.put(nb, 4); w.put(nl, 2); w.put(na, 3); w.put(nc, 4);
    for (let k = 0; k < 3; k++) { const b = r() < 0.3 ? 1 : 0; w.put(b, 1); if (b) w.put(Math.floor(r() * 16), k === 2 ? 3 : 4); }
    for (let k = 0; k < nf + ns + nb; k++) { w.put(r() < 0.5 ? 1 : 0, 1); w.put(Math.floor(r() * 16), 4); }
    for (let k = 0; k < nl + na; k++) w.put(Math.floor(r() * 16), 4);
    for (let k = 0; k < nc; k++) { w.put(r() < 0.5 ? 1 : 0, 1); w.put(Math.floor(r() * 16), 4); }
    w.align();
    const cl = Math.floor(r() * 256);
    w.put(cl, 8);
    return Buffer.concat([w.bytes(), bytes(r() < 0.8 ? cl : Math.floor(cl / 2))]);
  };
  for (let v = 0; v < 10; v++) {
    const crc = v < 6, chcfg0 = v >= 8, sfi = pick([3, 4]);
    const frames = Array.from({ length: 120 }, (_, i) => {
      const blocks = chcfg0 ? 0 : 1 + Math.floor(r() * 3);
      const sizes = Array.from({ length: blocks + 1 }, () => 3 + Math.floor(r() * 300));
      const raws = sizes.map((n, b) => (chcfg0 && i === 0 && b === 0 && v === 8 ? Buffer.concat([pce(), bytes(n)]) : bytes(n)));
      const hl = crc ? 7 + 2 * blocks + 2 : 7;
      const bodyParts = raws.map((x) => (crc && blocks ? Buffer.concat([x, bytes(2)]) : x));
      const body = Buffer.concat(bodyParts);
      const len = hl + body.length;
      const h = adtsHead(crc ? 0xF0 : 0xF1, 1, sfi, chcfg0 ? 0 : 2, len, blocks);
      const pos = [];
      let at = 0;
      for (let b = 0; b < blocks; b++) {
        at += bodyParts[b].length;
        const mode = v % 3;     // positions right (0), wrong now and then (1: beyond, falling, too close), random (2)
        pos.push(mode === 0 ? at : mode === 1 && r() < 0.3 ? pick([len + 5, 0, at - 400, at + 1, 0xFFFF]) : mode === 2 ? Math.floor(r() * 65536) : at);
      }
      const prot = crc ? Buffer.concat([...pos.map((x) => { const b = Buffer.alloc(2); b.writeUInt16BE(x & 0xFFFF); return b; }), bytes(2)]) : Buffer.alloc(0);
      return Buffer.concat([h, prot, body]);
    });
    make(`made_adts2_${v}.aac`, Buffer.concat(frames));
  }
  // ID3v2.4 tags (in front of ADTS frames): every frame flag, the header's unsynchronisation, extended header /
  // footer flags, sizes synchsafe, plain (iTunes) and wrong, texts in every encoding with FF 00 / FF E0 patterns
  const ss = (n) => Buffer.from([(n >> 21) & 127, (n >> 14) & 127, (n >> 7) & 127, n & 127]);
  const unsync = (b) => { const o = []; for (let i = 0; i < b.length; i++) { o.push(b[i]); if (b[i] === 0xFF && (i + 1 === b.length || b[i + 1] === 0 || b[i + 1] >= 0xE0)) o.push(0); } return Buffer.from(o); };
  const goodFrames = Buffer.concat(Array.from({ length: 30 }, () => {
    const id = pick(['TIT2', 'TPE1', 'TALB', 'TRCK', 'TDRC', 'TYER', 'TXXX', 'APIC', 'COMM']);
    const enc = Math.floor(r() * 4);
    let data = Buffer.concat([Buffer.from([enc]), enc === 1 ? Buffer.from([0xFF, 0xFE]) : Buffer.alloc(0),
                              Buffer.from(Array.from({ length: Math.floor(r() * 80) }, () => pick([0xFF, 0x00, 0xE0, 0x41, 0xC3, 0xBF])))]);
    const fl = pick([0x00, 0x40, 0x02, 0x01, 0x43, 0x08, 0x04, 0x4F]);
    if (fl & 0x40) data = Buffer.concat([Buffer.from([Math.floor(r() * 256)]), data]);
    if (fl & 0x01) data = Buffer.concat([ss(data.length), data]);
    if (fl & 0x02) data = unsync(data);
    const size = pick(['ss', 'ss', 'raw', 'wrong']);
    const sz = size === 'ss' ? ss(data.length) : size === 'raw' ? u32(data.length).reverse() : u32(Math.floor(r() * 2 ** 32));
    return Buffer.concat([Buffer.from(id), sz, Buffer.from([0, fl]), data]);
  }));
  const okFrames = Array.from({ length: 50 }, () => { const b = adtsHead(0xF1, 1, 4, 2, 7 + 100, 0); return Buffer.concat([b, bytes(100)]); });
  for (let v = 0; v < 8; v++) {
    const flags = pick([0x00, 0x80, 0x40, 0x10, 0xC0, 0x90]);
    const frames = v & 1 ? unsync(goodFrames) : goodFrames;
    const tag = Buffer.concat([Buffer.from('ID3'), Buffer.from([4, 0, flags]), ss(frames.length + (v & 4 ? 10 : 0)), frames,
                               v & 4 ? Buffer.concat([Buffer.from('3DI'), Buffer.from([4, 0, flags]), ss(frames.length)]) : Buffer.alloc(0)]);
    make(`made_id3_${v}.aac`, Buffer.concat([tag, ...okFrames]));
  }

  // ---- leaf 2.5: MPEG audio ----
  const KB = [[[0, 32, 64, 96, 128, 160, 192, 224, 256, 288, 320, 352, 384, 416, 448],
               [0, 32, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 384],
               [0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320]],
              [[0, 32, 48, 56, 64, 80, 96, 112, 128, 144, 160, 176, 192, 224, 256],
               [0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160],
               [0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160]]];
  // a frame: version (3 MPEG-1, 2 MPEG-2, 0 MPEG-2.5), layer, bit rate index (0: free format of ffb bytes), rate index,
  // padding, mono; its payload random (side information, scale factors, Huffman data: anything)
  const mpa = (ver, lay, bri, sri, pad, mono, ffb = 417) => {
    const rate = [44100, 48000, 32000][sri] >> (ver === 3 ? 0 : ver === 2 ? 1 : 2);
    const kbps = KB[ver === 3 ? 0 : 1][lay - 1][bri], spf = lay === 1 ? 384 : lay === 3 && ver !== 3 ? 576 : 1152;
    const len = !kbps ? ffb + (pad ? (lay === 1 ? 4 : 1) : 0) :
      lay === 1 ? Math.floor(12000 * kbps / rate) * 4 + 4 * pad : Math.floor(spf / 8 * 1000 * kbps / rate) + pad;
    const h = Buffer.from([0xFF, 0xE0 | (ver << 3) | ((4 - lay) << 1) | (r() < 0.8 ? 1 : 0), (bri << 4) | (sri << 2) | (pad << 1),
                           (mono ? 0xC0 : pick([0x00, 0x40, 0x80])) | Math.floor(r() * 64)]);
    return Buffer.concat([h, bytes(Math.max(0, len - 4))]);
  };
  // a Xing / Info frame (MPEG-1 layer III 128k 44.1 kHz stereo: 417 bytes) with LAME's tag
  const xing = (tag, flags, frames, size, toc, delays) => {
    const f = Buffer.concat([Buffer.from([0xFF, 0xFB, 0x90, 0x00]), Buffer.alloc(413)]);
    let o = 36;
    f.write(tag, o); f.writeUInt32BE(flags >>> 0, o + 4); o += 8;
    if (flags & 1) { f.writeUInt32BE(frames >>> 0, o); o += 4; }
    if (flags & 2) { f.writeUInt32BE(size >>> 0, o); o += 4; }
    if (flags & 4) { toc.copy(f, o); o += 100; }
    if (flags & 8) { f.writeUInt32BE(50, o); o += 4; }
    f.write(pick(['LAME3.100', 'Lavf62.0', 'Lavc62.0', 'GOGO']), o);
    f.writeUIntBE(delays & 0xFFFFFF, o + 21, 3);
    return f;
  };
  // a VBRI frame (MPEG-1 layer III 320k 44.1 kHz: 1044 bytes): bytes, frames, the table (entries x size, scale, frames
  // an entry)
  const vbri = (size, frames, entries, scale, esize, fpe) => {
    const f = Buffer.concat([Buffer.from([0xFF, 0xFB, 0xE0, 0x00]), Buffer.alloc(1040)]);
    f.write('VBRI', 36); f.writeUInt16BE(1, 40); f.writeUInt16BE(pick([0, 1105, 0xFFFF]), 42); f.writeUInt16BE(75, 44);
    f.writeUInt32BE(size >>> 0, 46); f.writeUInt32BE(frames >>> 0, 50);
    f.writeUInt16BE(entries & 0xFFFF, 54); f.writeUInt16BE(scale & 0xFFFF, 56); f.writeUInt16BE(esize & 0xFFFF, 58);
    f.writeUInt16BE(fpe & 0xFFFF, 60);
    bytes(980).copy(f, 62);
    return f;
  };
  const id3 = () => Buffer.concat([Buffer.from([0x49, 0x44, 0x33, pick([2, 3, 4]), 0, pick([0, 0x40, 0x80]), 0, 0, Math.floor(r() * 8), Math.floor(r() * 128)]), bytes(1200)]);
  const v1 = () => Buffer.concat([Buffer.from('TAG'), bytes(125)]);
  const ape = () => { const f = Buffer.alloc(32); f.write('APETAGEX'); f.writeUInt32LE(2000, 8); f.writeUInt32LE(pick([32, 200, 0xFFFFFFFF]), 12); f.writeUInt32LE(1, 16); f.writeUInt32LE(pick([0, 0x80000000]), 20); return Buffer.concat([bytes(150), f]); };
  for (let v = 0; v < 12; v++) {
    const parts = [];
    const ver = [3, 2, 0, 3, 3, 3, 3, 2, 3, 3, 0, 2][v], lay = [3, 3, 3, 2, 1, 3, 3, 3, 3, 3, 3, 3][v];
    const sri = Math.floor(r() * 3), mono = v === 1 || v === 10;
    if (v === 8 || v === 9) parts.push(id3());
    if (v === 5 || v === 9) {
      const toc = bytes(100);
      if (r() < 0.5) toc.sort();
      parts.push(xing(pick(['Xing', 'Info']), Math.floor(r() * 2 ** 32) | pick([0, 15, 7]), pick([0, 1, 50, 0xFFFFFFFF, Math.floor(r() * 2 ** 32)]),
                      pick([0, 1, 30000, 0xFFFFFFFF, Math.floor(r() * 2 ** 32)]), toc, pick([0xFFFFFF, 0x240C1D, Math.floor(r() * 2 ** 24)])));
    }
    if (v === 6) parts.push(vbri(pick([0, 30000, 0xFFFFFFFF]), pick([0, 300, 0xFFFFFFFF]), pick([0, 1, 37, 500, 0xFFFF]), pick([0, 1, 7]),
                                 pick([0, 1, 2, 3, 4, 5, 0xFFFF]), pick([0, 1, 8, 0xFFFF])));
    for (let k = 0; k < 300; k++) {
      // bit rates changing (VBR), free format (v 4 / 11), another stream's frames and junk in between (v 7), the mode
      // changing (v 9)
      const bri = v === 4 || v === 11 ? 0 : v === 0 ? 9 : 1 + Math.floor(r() * 14);
      if (v === 7 && r() < 0.05) parts.push(r() < 0.5 ? bytes(Math.floor(r() * 300)) : mpa(ver === 3 ? 2 : 3, 3, 5, 1, 0, 0));
      parts.push(mpa(ver, lay, bri, sri, r() < 0.3 ? 1 : 0, v === 9 ? r() < 0.5 : mono, v === 11 ? 333 : 417));
    }
    if (v === 8 || v === 10) parts.push(ape());
    if (v === 8 || v === 9 || v === 10) parts.push(v1());
    make(`made_mp3_${v}.mp3`, Buffer.concat(parts));
  }

  // ---- leaf 2.5: FLAC ----
  const crc8 = (b) => { let c = 0; for (const x of b) { c ^= x; for (let k = 0; k < 8; k++) c = c & 0x80 ? ((c << 1) ^ 0x07) & 0xFF : (c << 1) & 0xFF; } return c; };
  const crc16 = (b) => { let c = 0; for (const x of b) { c ^= x << 8; for (let k = 0; k < 8; k++) c = c & 0x8000 ? ((c << 1) ^ 0x8005) & 0xFFFF : (c << 1) & 0xFFFF; } return c; };
  const utf8n = (v) => {                    // FLAC's coded number (UTF-8's form, up to 36 bits)
    let x = BigInt(v);
    if (x < 0x80n) return [Number(x)];
    const n = x < 0x800n ? 2 : x < 0x10000n ? 3 : x < 0x200000n ? 4 : x < 0x4000000n ? 5 : x < 0x80000000n ? 6 : 7;
    const out = [];
    for (let i = n - 1; i > 0; i--) { out.unshift(0x80 | Number(x & 0x3Fn)); x >>= 6n; }
    out.unshift(n === 7 ? 0xFE : ((0xFF00 >> n) & 0xFF) | Number(x));
    return out;
  };
  const fhead = (varbs, bsc, src, ca, ssc, num, bsx = 0, srx = 0) => {
    const h = [0xFF, 0xF8 | (varbs ? 1 : 0), (bsc << 4) | src, (ca << 4) | (ssc << 1), ...utf8n(num)];
    if (bsc === 6) h.push(bsx & 0xFF); else if (bsc === 7) h.push((bsx >> 8) & 0xFF, bsx & 0xFF);
    if (src === 12) h.push(srx & 0xFF); else if (src === 13 || src === 14) h.push((srx >> 8) & 0xFF, srx & 0xFF);
    h.push(crc8(h));
    return Buffer.from(h);
  };
  const fframe = (head, n, good) => {
    const body = Buffer.concat([head, bytes(n)]), c = good ? crc16(body) : Math.floor(r() * 65536);
    return Buffer.concat([body, Buffer.from([c >> 8, c & 255])]);
  };
  // a frame that decodes: CONSTANT and VERBATIM subframes of random samples (the side channel of a stereo
  // decorrelation a bit wider), its CRC-16 right - so that dr_flac's whole frame path runs, not only its refusals
  const fvalid = (head, bs, ch, bps, ca) => {
    const w = bitw();
    const put = (v, k) => { if (k > 31) { w.put(0, k - 31); k = 31; } w.put(v, k); };
    for (let c = 0; c < ch; c++) {
      const bits = bps + ((ca === 8 && c === 1) || (ca === 9 && c === 0) || (ca === 10 && c === 1) ? 1 : 0);
      const verbatim = bs <= 1152 && r() < 0.5;
      w.put(0, 1); w.put(verbatim ? 1 : 0, 6); w.put(0, 1);
      for (let i = 0; i < (verbatim ? bs : 1); i++) put(Math.floor(r() * 2 ** Math.min(bits, 31)), bits);
    }
    w.align();
    const body = Buffer.concat([head, w.bytes()]), c = crc16(body);
    return Buffer.concat([body, Buffer.from([c >> 8, c & 255])]);
  };
  const streaminfo = (minbs, maxbs, rate, ch, bps, total) => {
    const b = Buffer.alloc(34);
    b.writeUInt16BE(minbs & 0xFFFF, 0); b.writeUInt16BE(maxbs & 0xFFFF, 2);
    b.writeUIntBE(Math.floor(r() * 2 ** 24), 4, 3); b.writeUIntBE(Math.floor(r() * 2 ** 24), 7, 3);
    b.writeBigUInt64BE((BigInt(rate & 0xFFFFF) << 44n) | (BigInt((ch - 1) & 7) << 41n) | (BigInt((bps - 1) & 31) << 36n) |
                       (BigInt(total) & 0xFFFFFFFFFn), 10);
    bytes(16).copy(b, 18);
    return b;
  };
  const block = (type, last, data, len) => {
    const l = len === undefined ? data.length : len;
    return Buffer.concat([Buffer.from([(last ? 0x80 : 0) | type, (l >> 16) & 255, (l >> 8) & 255, l & 255]), data]);
  };
  // block size codes and their sizes (6 / 7: the size follows), the sample size codes of a bit depth
  const BSC = [[1, 192], [2, 576], [3, 1152], [4, 2304], [5, 4608], [8, 256], [9, 512], [10, 1024], [11, 2048], [12, 4096]];
  const SSC = { 8: 1, 12: 2, 16: 4, 20: 5, 24: 6, 32: 7 };
  for (let v = 0; v < 12; v++) {
    const ch = [2, 2, 2, 8, 2, 1, 2, 2, 2, 1, 2, 6][v], bps = [16, 16, 24, 32, 16, 16, 12, 16, 8, 20, 24, 16][v];
    const rate = [44100, 48000, 96000, 655350, 44100, 22050, 32000, 44100, 8000, 192000, 88200, 48000][v];
    const varbs = v === 2 || v === 7, fixed = 4096;
    const total = [0, 120 * 4096, 0, 2 ** 36 - 1, 50000, 0, 1, 0, 0, 0, 0, 7][v];
    const meta = [block(0, v === 0 || v === 1 || v === 3 || v > 8, streaminfo(v === 3 ? 16 : fixed, v === 3 ? 65535 : fixed, rate, ch, bps, total))];
    if (v === 4) {
      // a seek table of random points: unsorted, past the end, placeholders
      const pts = Buffer.alloc(18 * 200);
      for (let i = 0; i < 200; i++) {
        pts.writeBigUInt64BE(r() < 0.1 ? 0xFFFFFFFFFFFFFFFFn : BigInt(Math.floor(r() * (r() < 0.2 ? 2 ** 50 : 600000))), 18 * i);
        pts.writeBigUInt64BE(BigInt(Math.floor(r() * (r() < 0.2 ? 2 ** 50 : 400000))), 18 * i + 8);
        pts.writeUInt16BE(Math.floor(r() * 65536), 18 * i + 16);
      }
      meta.push(block(3, true, pts));
    }
    if (v === 5) meta.push(block(4, false, Buffer.concat([u32(0xFFFFFF00), bytes(60)])), block(6, true, bytes(500), 0xFFFFFF));
    if (v === 6) meta.push(block(1, false, bytes(100), 0xFFFFF0));          // (a block longer than the file: the chain breaks)
    if (v === 7) meta.push(block(4, false, comments(Buffer.alloc(0)).subarray(0)), block(1, true, Buffer.alloc(300)));
    if (v === 8) meta.push(block(5, false, bytes(40)), block(2, true, bytes(80)));
    const frames = [];
    let sample = 0;
    for (let k = 0; k < 120; k++) {
      // every block size code (explicit sizes too), the rate codes of the STREAMINFO's rate or explicit ones,
      // channel assignments of the channels (stereo: left / side, side / right, mid / side), the sample size code of
      // its bits or 0; numbers in order, with gaps (v 8), past 2^31 (v 2: sample numbers)
      const [bsc, bs] = v === 0 || v === 1 ? [12, 4096] : r() < 0.3 ? (r() < 0.5 ? [6, 1 + Math.floor(r() * 256)] : [7, 1 + Math.floor(r() * 8192)]) : pick(BSC);
      const src = v === 3 ? pick([12, 13, 14]) : v === 6 ? 8 : 0;
      const ca = ch === 2 ? pick([1, 8, 9, 10]) : ch - 1;
      const ssc = r() < 0.5 ? 0 : SSC[bps] ?? 0;
      const num = varbs ? (v === 2 ? 2 ** 31 + sample : sample) : v === 8 && r() < 0.1 ? k + 1000 : k;
      const head = fhead(varbs, bsc, src, v === 9 ? pick([8, 9, 10, 11, 15]) : ca, v === 9 ? 3 : ssc, num, bs - 1,
                         src === 12 ? Math.floor(rate / 1000) : src === 13 ? rate & 0xFFFF : Math.floor(rate / 10) & 0xFFFF);
      const ca2 = v === 9 ? -1 : ca;
      if ((v === 1 || v === 2 || v === 10 || v === 11) && r() < 0.6 && bs <= 4608)
        frames.push(fvalid(head, bs, ch, bps, ca2));
      else
        frames.push(fframe(head, Math.floor(r() * (v === 10 ? 4000 : 1500)), v !== 0 && r() < 0.7));
      sample += bs;
    }
    const parts = [Buffer.from('fLaC'), ...meta, ...frames];
    if (v === 7) parts.unshift(id3());
    if (v === 7 || v === 11) parts.push(v1());
    make(`made_flac_${v}.flac`, Buffer.concat(parts));
  }

  // ---- leaf 2.5: Vorbis - a real stream's headers (libvorbis), random audio packets ----
  {
    const src = readFileSync(mediaPath('snd_vorbis_ogg_064k_st44.ogg', 'audio'));
    let at = 0, serial = 0, seq = 0;
    const head = [];
    while (at + 27 <= src.length && src.subarray(at, at + 4).toString('latin1') === 'OggS') {
      const n = src[at + 26];
      let len = 27 + n;
      for (let k = 0; k < n; k++) len += src[at + 27 + k];
      if (src.readBigInt64LE(at + 6) > 0n) break;         // (the first audio page)
      serial = src.readUInt32LE(at + 14);
      seq = src.readUInt32LE(at + 18) + 1;
      head.push(src.subarray(at, at + len));
      at += len;
    }
    for (let v = 0; v < 4; v++) {
      const pages = [...head];
      let gp = 0n;
      for (let k = 0; k < 40; k++) {
        const pk = Array.from({ length: 1 + Math.floor(r() * 4) }, () => {
          const b = bytes(1 + Math.floor(r() * (v === 3 ? 6000 : 400)));
          b[0] &= 0xFE;                                    // (audio, not a header; its mode bits random)
          return b;
        });
        gp += BigInt(Math.floor(r() * 4000));
        pages.push(oggPage(k === 39 ? 4 : 0, gp, serial, seq++, pk));
      }
      make(`made_vorbis_rnd_${v}.ogg`, Buffer.concat(pages));
    }
  }
}
// the decoder stage: every made MP3 / FLAC / Ogg Vorbis file, the flipped real files
const adecFamilies = ['made_mp3_', 'made_flac_', 'made_ogg_vorbis_', 'made_ogg3_vorbis_', 'made_vorbis_rnd_'];
for (const c of cases.filter((x) => x.what === 'made' && adecFamilies.some((f) => x.name.startsWith(f))))
  cases.push({ ...c, adec: adecBin, what: 'decoded' });
const ADEC_FLIP = ['snd_mp3_vbr_v2_st44.mp3', 'snd_mp3_032k_mono22.mp3', 'snd_mp2_192k_st48.mp2', 'snd_flac_16_st48_seek.flac',
                   'snd_flac_16_51_48.flac', 'snd_vorbis_ogg_064k_st44.ogg', 'snd_vorbis_ogg_51_48.ogg',
                   'snd_vorbis_webm_128k_st44.webm', 'snd_mp3_mka_128k_st44.mka', 'snd_flac_mka_st48.mka'];
ADEC_FLIP.forEach((n, k) => {
  for (const c of casesFor(n, mediaPath(n, 'audio'), 7000 + k, 0.3)) cases.push({ ...c, adec: adecBin, what: `${c.what} (decoded)` });
});
console.log(`decoder stage: ${cases.filter((c) => c.adec).length} cases (${ADEC_FLIP.length} files flipped and cut, the made MP3 / FLAC / Vorbis files)`);
const t0 = Date.now();
const { fails, slow, made } = await pool(asan, cases);
for (const fam of ['made_ogg_', 'made_riff_', 'made_rf64_', 'made_adts_', 'made_ogg2_', 'made_ogg3_', 'made_rf64x_',
                   'made_riffx_', 'made_adts2_', 'made_id3_', 'made_mp3_', 'made_flac_', 'made_vorbis_rnd_']) {
  const rs = made.filter((x) => x.c.name.startsWith(fam));
  const opened = rs.filter((x) => /^fuzz open=1 packets=[1-9]/m.test(x.out));
  console.log(`${fam}*: ${rs.length} files, ${opened.length} opened and returned packets`);
  if (!opened.length) { console.log(`  none of the ${fam}* files opened: they test only the refusal`); bad++; }
}
// the decoder stage's made files must reach the decoders: some decode frames
for (const fam of ['made_mp3_', 'made_flac_', 'made_vorbis_rnd_', 'made_ogg_vorbis_']) {
  const rs = decodedMade.filter((x) => x.c.name.startsWith(fam));
  const dec = rs.filter((x) => /^adec open=1 codec=\d+ packets=\d+ frames=[1-9]/m.test(x.out));
  const open = rs.filter((x) => /^adec open=1 codec=\d+ packets=\d+ frames=\d+ refused=0/m.test(x.out) && !/codec=0 /.test(x.out));
  console.log(`decoded ${fam}*: ${rs.length} files, ${open.length} with a decoder opened, ${dec.length} decoded frames`);
  if (fam !== 'made_ogg_vorbis_' && !dec.length) { console.log(`  none of the ${fam}* files decoded a frame: the decoders were not reached`); bad++; }
}
if (!fails.length) rmSync(dir, { recursive: true, force: true });   // (kept when a case failed: its repeat needs it)
for (const f of fails.slice(0, 20)) {
  console.log(`FAIL ${f.c.name} (${f.c.what}): ${f.problems.join(', ')}`);
  console.log(`  repeat: ${f.c.env ? Object.entries(f.c.env).map(([k, v]) => `${k}=${v} `).join('') : ''}DMX_FUZZ='${f.c.fuzz}' ${f.c.adec ? `${f.c.adec}` : `${asan} fuzz`} ${f.c.path}`);
  if (f.err) console.log(`  ${f.err.split('\n').slice(0, 6).join('\n  ')}`);
}
bad += fails.length;
console.log(`${cases.length} cases in ${((Date.now() - t0) / 1000).toFixed(0)} s (${JOBS} at a time, the slowest ` +
            `${(slow / 1000).toFixed(1)} s): ${cases.length - fails.length} clean, ${fails.length} failed`);
if (bad) {
  console.log(`DEMUX FUZZ FAILED: ${bad}`);
  process.exit(1);
}
console.log('DEMUX FUZZ OK');
