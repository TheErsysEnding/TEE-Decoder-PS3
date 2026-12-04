// media.mjs - what the demuxer's oracles share: the test media (made by player/tools/media/mkmedia.sh and, for the
// sound files of V0.0.2, mkaudio.sh), the test program, ffprobe, and the conversions of ffprobe's numbers into what
// mp_demux.h says the demuxer returns.
import { execFileSync, spawnSync } from 'node:child_process';
import { existsSync, statSync, openSync, readSync, closeSync, readFileSync } from 'node:fs';
import { dirname, join } from 'node:path';
import { fileURLToPath } from 'node:url';
import { homedir } from 'node:os';

export const HERE = dirname(fileURLToPath(import.meta.url));
export const ROOT = join(HERE, '..', '..', '..');
export const MEDIA = process.env.PLAYER_MEDIA || join(homedir(), 'Library', 'Caches', 'tee-player-media');

// Every test file with what the demuxer must say about it (format by content; seekable; the probe's verdict).
// These are the specification (ARCHITECTURE.md "Formats of V0.0.1" and mp_demux.h), not measurements.
export const FILES = [
  { name: 'webm_vp9_opus.webm', format: 'WebM', seek: true, playable: 1, reason: '' },
  { name: 'webm_vp9_only.webm', format: 'WebM', seek: true, playable: 1, reason: '' },
  { name: 'mkv_hevc_opus.mkv', format: 'Matroska', seek: true, playable: 1, reason: '' },
  { name: 'mkv_hevc_aac51.mkv', format: 'Matroska', seek: true, playable: 1, reason: '' },
  { name: 'mp4_hevc_hvc1_aac.mp4', format: 'MP4', seek: true, playable: 1, reason: '' },
  { name: 'mp4_hevc_hev1_aac.mp4', format: 'MP4', seek: true, playable: 1, reason: '' },
  { name: 'mp4_vp9_opus.mp4', format: 'MP4', seek: true, playable: 1, reason: '' },
  { name: 'fmp4_hevc4k_aac.mp4', format: 'MP4', seek: true, playable: 1, reason: '' },
  { name: 'fmp4_hevc_sidx.mp4', format: 'MP4', seek: true, playable: 1, reason: '' },
  { name: 'fmp4_hevc_noidx.mp4', format: 'MP4', seek: false, playable: 1, reason: '' },
  { name: 'mp4_moov_end_64.mp4', format: 'MP4', seek: true, playable: 1, reason: '' },
  { name: 'ivf_vp9.ivf', format: 'IVF', seek: true, playable: 1, reason: '' },
  { name: 'annexb_hevc.hevc', format: 'HEVC', seek: true, playable: 1, reason: '' },
  { name: 'annexb_vt.h265', format: 'HEVC', seek: true, playable: 1, reason: '' },
  { name: 'mp4_h264_aac.mp4', format: 'MP4', seek: true, playable: 0, reason: 'H.264 wird noch nicht unterstützt' },
  { name: 'webm_av1_opus.webm', format: 'WebM', seek: true, playable: 0, reason: 'AV1 wird noch nicht unterstützt' },
  { name: 'mp4_av1_ac3.mp4', format: 'MP4', seek: true, playable: 0, reason: 'AV1 wird noch nicht unterstützt' },
  { name: 'mkv_hevc_ac3.mkv', format: 'Matroska', seek: true, playable: 1, reason: 'Ton: AC-3 wird noch nicht unterstützt' },
  { name: 'mkv_nocues.mkv', format: 'Matroska', seek: true, playable: 1, reason: '' },
  { name: 'mkv_lacing.mkv', format: 'Matroska', seek: true, playable: 1, reason: '' },
  { name: 'webm_live.webm', format: 'WebM', seek: true, playable: 1, reason: '' },
  { name: 'mkv_dense.mkv', format: 'Matroska', seek: true, playable: 1, reason: '' },
  { name: 'fmp4_dense.mp4', format: 'MP4', seek: true, playable: 1, reason: '' },
  { name: 'annexb_dense.h265', format: 'HEVC', seek: true, playable: 1, reason: '' },
  { name: 'mov_hevc_aac.mov', format: 'QuickTime', seek: true, playable: 1, reason: '' },
  { name: 'annexb_slices.hevc', format: 'HEVC', seek: true, playable: 1, reason: '' },
  // the probe's verdicts (also read and compared; video-less files are not seek-checked)
  { name: 'mkv_hevc_main10.mkv', format: 'Matroska', seek: true, playable: 0, reason: 'HEVC Main 10 wird noch nicht unterstützt' },
  { name: 'annexb_422.hevc', format: 'HEVC', seek: true, playable: 0, reason: 'HEVC 4:2:2 wird noch nicht unterstützt' },
  { name: 'webm_vp9_profile2.webm', format: 'WebM', seek: true, playable: 0, reason: 'VP9 Profil 2 (10 / 12 Bit) wird noch nicht unterstützt' },
  { name: 'mkv_mpeg2.mkv', format: 'Matroska', seek: true, playable: 0, reason: 'MPEG-2 wird noch nicht unterstützt' },
  // V0.0.2: a file without a video track whose sound the player decodes plays as music (mp_demux.h's playable)
  { name: 'webm_audio_only.webm', format: 'WebM', seek: true, playable: 1, reason: '', noVideo: true },
  { name: 'avi_mpeg4.avi', format: 'AVI', open: false, playable: 0, reason: 'AVI wird noch nicht unterstützt' },
];

// The sound files of V0.0.2 (player/tools/media/mkaudio.sh, in MEDIA/audio): format by content, seekable, the probe's
// verdict - the specification of mp_demux.h V0.0.2 (Opus, AAC, PCM play; since wave 2 (leaf 2.5) MP3 / MP2, FLAC and
// Vorbis too: raw .mp3 / .mp2 is the format "MP3", raw .flac "FLAC").
// tags: what the tags must be where ffprobe cannot tell (Matroska's tag levels: ffprobe merges them). vmodes: the
// Vorbis stream whose packet times are checked against its generator's libvorbis counts, not ffprobe's.
const SND = { sub: 'audio', seek: true, playable: 1, reason: '', noVideo: true };
// mp_adec's limit of frames a packet (mp_audio.h MP_ADEC_MAX_FRAMES): a FLAC stream whose blocks are larger is named,
// not played (dmx_playable) - read from the header, so that raising it there turns the verdict
export const ADEC_MAX_FRAMES = Number(/#define\s+MP_ADEC_MAX_FRAMES\s+(\d+)/.exec(
  readFileSync(join(ROOT, 'player', 'src', 'core', 'mp_audio.h'), 'utf8'))[1]);
const FLAC8192 = ADEC_MAX_FRAMES >= 8192 ? {} :
  { playable: 0, reason: 'Ton: FLAC mit Blöcken von 8192 Samples wird noch nicht unterstützt' };
export const AUDIO = [
  ...['snd_aac_adts_032k_mono44.aac', 'snd_aac_adts_064k_st48_pns.aac', 'snd_aac_adts_128k_st44.aac', 'snd_aac_adts_256k_st48.aac',
      'snd_aac_adts_320k_st44.aac', 'snd_aac_adts_crc_mono48.aac'].map((name) => ({ ...SND, name, format: 'AAC' })),
  ...['snd_aac_m4a_032k_mono48.m4a', 'snd_aac_m4a_064k_st44.m4a', 'snd_aac_m4a_128k_st48_at.m4a', 'snd_aac_m4a_256k_st44_at.m4a',
      'snd_aac_m4a_320k_st48.m4a'].map((name) => ({ ...SND, name, format: 'MP4' })),
  ...['snd_opus_ogg_032k_mono48.opus', 'snd_opus_ogg_064k_st44.opus', 'snd_opus_ogg_128k_st48.opus', 'snd_opus_ogg_256k_mono44.opus',
      'snd_opus_ogg_320k_st48.opus', 'snd_opus_ogg_pages_st48.opus', 'snd_opus_ogg_51_48.opus'].map((name) => ({ ...SND, name, format: 'Ogg' })),
  ...['snd_opus_webm_032k_mono44.webm', 'snd_opus_webm_064k_st48.webm', 'snd_opus_webm_128k_st44.webm', 'snd_opus_webm_256k_st48.webm',
      'snd_opus_webm_320k_st44.webm'].map((name) => ({ ...SND, name, format: 'WebM' })),
  ...['snd_opus_mka_032k_mono48.mka', 'snd_opus_mka_064k_st44.mka', 'snd_opus_mka_128k_st48.mka', 'snd_opus_mka_256k_mono44.mka',
      'snd_opus_mka_320k_st48.mka', 'snd_aac_mka_128k_st44.mka', 'snd_pcm_mka_s16be_st48.mka', 'snd_pcm_mka_s24_st96.mka',
      'snd_pcm_mka_f32_st44.mka', 'snd_pcm_mka_u8_mono48.mka'].map((name) => ({ ...SND, name, format: 'Matroska' })),
  { ...SND, name: 'snd_opus_mka_levels.mka', format: 'Matroska', containerTitle: 'Info-Titel der Ebenen',
    tags: { title: 'Lied der Ebene 30', artist: 'Lied-Künstler', album: 'Album der Ebenen', date: '2021', track: '7' } },
  { ...SND, name: 'snd_vorbis_ogg_st44.ogg', format: 'Ogg' },
  { ...SND, name: 'snd_vorbis_ogg_modes.ogg', format: 'Ogg', vmodes: true },
  ...['snd_wav_u8_mono44.wav', 'snd_wav_s16_st44.wav', 'snd_wav_s16_mono48.wav', 'snd_wav_s24_st48.wav', 'snd_wav_s24_st96.wav',
      'snd_wav_s32_mono96.wav', 'snd_wav_f32_st44.wav', 'snd_wav_f32_st96.wav', 'snd_wav_f64_mono48.wav', 'snd_wav_s16_rf64_st48.wav',
      'snd_wav_s24_51_48.wav'].map((name) => ({ ...SND, name, format: 'WAV' })),
  // LIST INFO and an id3 chunk: the id3 chunk wins (mp_demux_tag; ffprobe keeps INFO's and adds a second title): the
  // generator's id3 chunk (the 44th of its 86 files)
  { ...SND, name: 'snd_wav_s16_id3_st44.wav', format: 'WAV',
    tags: { title: 'wav s16 id3 st44 – ID3-Titel ÿ€', artist: 'TEE Klangwerk', album: 'Testalbum Äöü ß – 🎵', date: '2026', track: '44/86' } },
  { ...SND, name: 'snd_mp3_128k_st44.mp3', format: 'MP3' },
  { ...SND, name: 'snd_flac_st44.flac', format: 'FLAC' },
  { ...SND, name: 'snd_mp3_mka_128k_st44.mka', format: 'Matroska' },
  // The review's cases (leaf 2.2 G7; expectedFor below says where an oracle other than ffprobe decides):
  //   4 raw data blocks a frame with CRC: one packet a block - ffmpeg cannot read the file, its frames are those of
  //     snd_aac_adts_128k_st44.aac (from: the oracle's file; split: blocks a frame);
  { ...SND, name: 'snd_aac_adts_blocks_crc_st44.aac', format: 'AAC', from: 'snd_aac_adts_128k_st44.aac', split: 4 },
  //   2 blocks a frame without CRC: refused (no positions); the packets ffmpeg's, their times the blocks' (blockTimes)
  { ...SND, name: 'snd_aac_adts_blocks_st44.aac', format: 'AAC', playable: 0, blockTimes: true,
    reason: 'Ton: AAC mit mehreren Blöcken je ADTS-Rahmen wird nicht unterstützt' },
  //   channel configuration 0 with the PCE in the first frame (ffmpeg's aac_adtstoasc: the PCE into the extradata)
  { ...SND, name: 'snd_aac_adts_pce_21_48.aac', format: 'AAC' },
  //   two ID3v2.4 tags: the generator's text (ffmpeg's ID3 reader is not the oracle for unsynchronisation, grouping,
  //     iTunes' plain frame sizes); the track number its place in the list (55th of 86)
  { ...SND, name: 'snd_aac_adts_id3v24_st48.aac', format: 'AAC',
    tags: { title: 'Unsynchronisiert ÿà ÿ Titel', artist: 'Gruppe ÿ Künstlerin', album: `iTunes-Album ${'abcdefghij'.repeat(30)}`,
            date: '2026', track: '55/86' } },
  //   a lost middle page (CRC broken) of a packet over three pages: the intact twin's packets without that packet
  //     (libogg's rule: the partial packet and the orphan continuation dropped; ffmpeg joins the two pieces)
  { ...SND, name: 'snd_opus_ogg_lost_st48.opus', format: 'Ogg', lost: true },
  //   two links of one serial (cat a a): the first link, the file it was made from (from)
  { ...SND, name: 'snd_opus_ogg_chain_same.opus', format: 'Ogg', from: 'snd_opus_ogg_032k_mono48.opus' },
  //   audio packets on the OpusTags page; a 3 MB cover picture first in the comments (Opus, Vorbis); Matroska PCM
  //     without SamplingFrequency / Channels: ffprobe's view
  { ...SND, name: 'snd_opus_ogg_shared_st48.opus', format: 'Ogg' },
  { ...SND, name: 'snd_opus_ogg_bigtags_st48.opus', format: 'Ogg' },
  { ...SND, name: 'snd_vorbis_ogg_bigtags_st44.ogg', format: 'Ogg' },
  { ...SND, name: 'snd_pcm_mka_nodef_mono8.mka', format: 'Matroska' },
  // Leaf 2.5 (MP3 / FLAC / Vorbis played): MP3 CBR 32 (MPEG-2) / 64 / 256 / 320, VBR with Xing (LAME, ffmpeg) and
  // with VBRI, without any tag, behind junk; MP2; LAME's delays: ffmpeg's skip / discard (expected() below)
  ...['snd_mp3_032k_mono22.mp3', 'snd_mp3_064k_mono44.mp3', 'snd_mp3_256k_st48.mp3', 'snd_mp3_320k_st44.mp3',
      'snd_mp3_vbr_v2_st44.mp3', 'snd_mp3_vbr_q4_st48.mp3', 'snd_mp3_notag_st44.mp3', 'snd_mp3_vbri_st44.mp3',
      'snd_mp3_junk_st48.mp3'].map((name) => ({ ...SND, name, format: 'MP3' })),
  //   MP2 behind an unsynchronised ID3v2.3 tag (UTF-16: its byte order marks FF FE become FF 00 FE) and with ID3v1:
  //     ffmpeg reads the frame sizes of a v2.3 tag as sizes in the unsynchronised bytes and loses every frame after
  //     the first (ID3v2.3 5: the whole tag is unsynchronised, the sizes are those of the frames) - the generator's
  //     text (audiotools.py id3wrap; the 71st of 86 files), ID3v2's over ID3v1's
  { ...SND, name: 'snd_mp2_192k_st48.mp2', format: 'MP3',
    tags: { title: 'mp2 192k st48', artist: 'TEE Klangwerk', album: 'Testalbum Äöü ß – 🎵', date: '2026', track: '71/86' } },
  //   FLAC: 16 / 24 bit, 44.1 / 48 / 96 kHz, mono / stereo / 5.1, with and without a seek table, a PICTURE, ID3v2 in
  //     front and ID3v1 behind (ffmpeg keeps the Vorbis comments and puts the ID3v1 bytes into its last packet: the
  //     tags and the packet's bytes are the stream's); blocks of 8192 (ffmpeg's encoder at 96 kHz): FLAC8192
  ...['snd_flac_16_st48_seek.flac', 'snd_flac_24_st96.flac', 'snd_flac_24_st48_seek.flac', 'snd_flac_16_mono44.flac',
      'snd_flac_16_51_48.flac', 'snd_flac_16_st44_id3.flac'].map((name) => ({ ...SND, name, format: 'FLAC' })),
  { ...SND, name: 'snd_flac_24_st96_ff.flac', format: 'FLAC', ...FLAC8192 },
  { ...SND, name: 'snd_flac_mka_st48.mka', format: 'Matroska' },
  //   Vorbis (libvorbis ABR 32 - 320 kbit/s, 5.1) in Ogg, and in WebM
  ...['snd_vorbis_ogg_032k_mono44.ogg', 'snd_vorbis_ogg_064k_st44.ogg', 'snd_vorbis_ogg_128k_st48.ogg',
      'snd_vorbis_ogg_256k_st44.ogg', 'snd_vorbis_ogg_320k_st48.ogg', 'snd_vorbis_ogg_51_48.ogg'].map((name) => ({ ...SND, name, format: 'Ogg' })),
  { ...SND, name: 'snd_vorbis_webm_128k_st44.webm', format: 'WebM' },
];
export const ALL = [...FILES, ...AUDIO];

export function mediaPath(name, sub) {
  const p = join(MEDIA, sub || '', name);
  if (!existsSync(p) || statSync(p).size === 0)
    throw new Error(`${name}: missing in ${join(MEDIA, sub || '')} (run sh player/tools/media/${sub ? 'mkaudio' : 'mkmedia'}.sh)`);
  return p;
}

export function readAt(path, pos, n) {
  const fd = openSync(path, 'r');
  const b = Buffer.alloc(n);
  const got = readSync(fd, b, 0, n, pos);
  closeSync(fd);
  return b.subarray(0, got);
}

// CRC-32 (zlib's, as ffprobe's -show_data_hash CRC32 and dmx_dump): 8 hex digits
const CRC_T = Array.from({ length: 256 }, (_, i) => { let c = i; for (let k = 0; k < 8; k++) c = c & 1 ? 0xEDB88320 ^ (c >>> 1) : c >>> 1; return c >>> 0; });
export function crc32hex(buf) {
  let c = 0xFFFFFFFF;
  for (const x of buf) c = CRC_T[(c ^ x) & 0xFF] ^ (c >>> 8);
  return ((c ^ 0xFFFFFFFF) >>> 0).toString(16).padStart(8, '0');
}

// builds the test programs (player/tests/demux/build.sh): { dump, asan }
export function build() {
  const out = execFileSync('sh', [join(HERE, 'build.sh')], { encoding: 'utf8' }).trim().split('\n');
  return { dump: out[0], asan: out[1] };
}

export function run(bin, args, opts = {}) {
  const r = spawnSync(bin, args, { encoding: 'utf8', maxBuffer: 1 << 30, ...opts });
  if (r.error) throw r.error;
  return r;
}

export function ffprobe(args) {
  const out = execFileSync('ffprobe', ['-v', 'error', '-of', 'json', ...args], { maxBuffer: 1 << 30 });
  return JSON.parse(out.toString('utf8'));
}

// a * b / c rounded to the nearest, halves away from zero (BigInt) - the demuxer's dmx_rescale
export function rescale(a, b, c) {
  a = BigInt(a); b = BigInt(b); c = BigInt(c);
  const neg = a < 0n;
  const x = (neg ? -a : a) * b;
  const q = (x + c / 2n) / c;
  return neg ? -q : q;
}

// "N" or an integer string from dmx_dump -> BigInt or null
export function tsOf(s) { return s === 'N' ? null : BigInt(s); }

// dmx_dump's output: { info: {format, duration, ...}, tracks: [...], packets: [...], end, error }
export function parseDump(text) {
  const res = { info: {}, tracks: [], packets: [], seeks: [], error: null, end: null };
  let seek = null;
  for (const line of text.split('\n')) {
    if (!line) continue;
    const sp = line.indexOf(' ');
    const key = sp < 0 ? line : line.slice(0, sp), rest = sp < 0 ? '' : line.slice(sp + 1);
    if (key === 'track') {
      const f = rest.split(' ');
      const t = { index: Number(f[0]) };
      for (const kv of f.slice(1)) {
        const e = kv.indexOf('=');
        t[kv.slice(0, e)] = kv.slice(e + 1);
      }
      res.tracks.push(t);
    } else if (key === 'pkt' || key === 'first' || key === 'vid') {
      const f = (key === 'pkt' ? rest : rest.slice(4)).split(' ');
      const p = { track: Number(f[0]), pts: tsOf(f[1]), dts: tsOf(f[2]), dur: BigInt(f[3]), key: Number(f[4]),
                  size: Number(f[5]), pos: Number(f[6]), crc: f[7] };
      if (key === 'first') seek.first.push(p); else if (key === 'vid') seek.vid.push(p); else res.packets.push(p);
    } else if (key === 'seek') {
      const f = rest.split(' ');
      seek = { target: BigInt(f[0]), r: Number(f[1].slice(2)), first: [], vid: [], err: '' };
      res.seeks.push(seek);
    } else if (key === 'seekerr') {
      seek.err = rest;
    } else if (key === 'error') {
      res.error = rest;
    } else if (key === 'end') {
      res.end = rest;
    } else {
      res.info[key] = rest;
    }
  }
  return res;
}

// ffprobe's codec_name -> the demuxer's codec_name
export const CODEC_NAMES = {
  vp9: 'VP9', hevc: 'HEVC', h264: 'H.264', av1: 'AV1', vp8: 'VP8', opus: 'Opus', aac: 'AAC', ac3: 'AC-3',
  eac3: 'E-AC-3', mp3: 'MP3', mp2: 'MP2', flac: 'FLAC', vorbis: 'Vorbis', dts: 'DTS',
  mpeg2video: 'MPEG-2', mpeg1video: 'MPEG-1', mpeg4: 'MPEG-4',
  pcm_u8: 'PCM', pcm_s16le: 'PCM', pcm_s16be: 'PCM', pcm_s24le: 'PCM', pcm_s24be: 'PCM', pcm_s32le: 'PCM', pcm_s32be: 'PCM',
  pcm_f32le: 'PCM', pcm_f32be: 'PCM', pcm_f64le: 'PCM', pcm_f64be: 'PCM',
};

// PCM: mp_audio.h's extradata from ffprobe's codec name (bits, float, big-endian; 8 bits are unsigned), and the WAVE
// channel mask of WAVE_FORMAT_EXTENSIBLE files with more than two channels from ffprobe's channel layout
export function pcmFormat(codec) {
  const m = /^pcm_([usf])(8|16|24|32|64)(le|be)?$/.exec(codec);
  return m ? { bits: Number(m[2]), float: m[1] === 'f' ? 1 : 0, be: m[3] === 'be' ? 1 : 0 } : null;
}
const LAYOUT_MASK = { '2.1': 0x0B, '3.0': 0x07, 'quad': 0x33, '4.0': 0x107, '5.0': 0x37, '5.0(side)': 0x607, '5.1': 0x3F,
                      '5.1(side)': 0x60F, '6.1': 0x13F, '7.1': 0x63F };
export function pcmExtra(codec, layout, channels, wavExtensible) {
  const f = pcmFormat(codec);
  const b = [f.bits, f.float, f.be];
  const mask = wavExtensible && channels > 2 ? LAYOUT_MASK[layout] || 0 : 0;
  if (mask) b.push(mask & 255, (mask >> 8) & 255, (mask >> 16) & 255, (mask >>> 24) & 255);
  return Buffer.from(b);
}

// ADTS as ffmpeg makes it raw AAC: its aac_adtstoasc (the frames without their headers; the AudioSpecificConfig -
// with channel configuration 0 the PCE of the first frame in it, that frame without it - as new extradata of the first
// packet), each packet's size and CRC-32 from ffmpeg's framehash. null when ffmpeg cannot read the file.
export function adtsFfmpeg(path) {
  const r = spawnSync('ffmpeg', ['-v', 'error', '-nostdin', '-i', path, '-map', '0:a:0', '-c', 'copy', '-bsf:a', 'aac_adtstoasc',
                                 '-f', 'framehash', '-hash', 'crc32', '-'], { encoding: 'utf8', maxBuffer: 1 << 30 });
  if (r.error || r.status !== 0) return null;
  const packets = [];
  let extra = null;
  for (const line of r.stdout.split('\n')) {
    if (!line || line[0] === '#') continue;
    // stream, dts, pts, duration, size, hash [, S=n, size, hash ...]
    const f = line.split(',').map((s) => s.trim());
    packets.push({ size: Number(f[4]), crc: f[5] });
    if (f[6] && f[6].startsWith('S=')) {
      if (f[6] !== 'S=1' || extra) return null;    // (one side data: the new extradata, once)
      extra = { size: Number(f[7]), crc: f[8] };
    }
  }
  return { packets, extra };
}

// Ogg: the bytes of the header pages - up to the first page with a granule position above 0 (the first audio page)
export function oggHeaderBytes(path) {
  const d = readFileSync(path);
  for (let at = d.indexOf('OggS'); at >= 0 && at + 27 <= d.length; ) {
    const n = d[at + 26];
    let len = 27 + n;
    for (let k = 0; k < n; k++) len += d[at + 27 + k];
    if (d.readBigInt64LE(at + 6) > 0n) return at;
    at += len;
  }
  return d.length;
}

// the tags as ffprobe sees them: the format's, else (Ogg: Vorbis comments are a stream's) the first sound stream's;
// keys without regard to case; DATE_RELEASED for DATE, PART_NUMBER / TRACKNUMBER for track (ffmpeg calls it track)
export function ffTags(j) {
  const lower = (o) => Object.fromEntries(Object.entries(o || {}).map(([k, v]) => [k.toLowerCase(), v]));
  const f = lower(j.format && j.format.tags);
  const a = (j.streams || []).find((s) => s.codec_type === 'audio');
  const st = lower(a && a.tags);
  const pick = (...keys) => { for (const k of keys) { if (f[k] !== undefined) return f[k]; } for (const k of keys) { if (st[k] !== undefined) return st[k]; } return ''; };
  return { title: pick('title'), artist: pick('artist'), album: pick('album'), date: pick('date_released', 'date'),
           track: pick('track', 'part_number', 'tracknumber') };
}
// ffprobe's profile names of VP9 / HEVC -> the number the demuxer reports
export function profileNumber(codec, name) {
  if (codec === 'vp9') { const m = /^Profile (\d)$/.exec(name || ''); return m ? Number(m[1]) : null; }
  if (codec === 'hevc') return { 'Main': 1, 'Main 10': 2, 'Main Still Picture': 3, 'Rext': 4 }[name] ?? null;
  return null;
}

// the end of a raw MP3 / FLAC stream: before the tags at the file's end, as mp_demux.h counts them (ID3v1 with an
// Enhanced TAG in front, APEv2, Lyrics3 v2, an appended ID3v2 tag - in any order, each once)
export function streamEnd(path) {
  let end = statSync(path).size;
  for (let k = 0; k < 4; k++) {
    const t = readAt(path, Math.max(0, end - 227), Math.min(end, 227));
    const at = (n) => t.length - n;
    if (end >= 128 && t.subarray(at(128), at(125)).toString('latin1') === 'TAG') {
      end -= 128;
      if (end >= 227 && readAt(path, end - 227, 4).toString('latin1') === 'TAG+') end -= 227;
      continue;
    }
    if (end >= 32 && t.subarray(at(32), at(24)).toString('latin1') === 'APETAGEX') {
      const f = t.subarray(at(32));
      const size = f.readUInt32LE(12) + ((f.readUInt32LE(20) >>> 31) ? 32 : 0);
      if (size <= end) { end -= size; continue; }
    }
    if (end >= 15 && t.subarray(at(9)).toString('latin1') === 'LYRICS200') {
      const size = Number(t.subarray(at(15), at(9)).toString('latin1')) + 15;
      if (size <= end && readAt(path, end - size, 11).toString('latin1') === 'LYRICSBEGIN') { end -= size; continue; }
    }
    if (end >= 10 && t.subarray(at(10), at(7)).toString('latin1') === '3DI') {
      const b = t.subarray(at(10));
      const size = ((b[6] & 127) << 21 | (b[7] & 127) << 14 | (b[8] & 127) << 7 | (b[9] & 127)) + 20;
      if (size <= end) { end -= size; continue; }
    }
    break;
  }
  return end;
}

// the expected view from ffprobe (see check_demux.mjs for the conversions): { tracks, packets per stream, title }
function frac(s) {
  const [a, b] = String(s || '0/0').split('/').map(Number);
  return [a || 0, b || 0];
}

// The demuxer's view as ffprobe's numbers make it, with the rules of mp_demux.h V0.0.2 for the sound files:
//   cover pictures (ffprobe's attached_pic streams: MP4 covr, Matroska attachments) are tags of a file, not tracks;
//   PCM: the extradata is mp_audio.h's 3 bytes (+ the WAVE channel mask), and a packet of more than 4096 frames is
//     returned in pieces of 4096 (mp_adec's limit): their data read from the file at ffprobe's positions, their
//     times ffprobe's + the frames before them;
//   ADTS: the packets are the frames as ffmpeg's aac_adtstoasc makes them (mp_demux.h: AAC with an
//     AudioSpecificConfig): sizes and data from its framehash, the extradata its new extradata (adtsFfmpeg); positions
//     and times ffprobe's;
//   durations: also compared for Ogg, WAV, ADTS, MP3 and FLAC (ffprobe's, the pieces' their own);
//   raw MP3 (leaf 2.5): no time stamps in the stream - ffmpeg counts frame k from 0, the demuxer from minus LAME's
//     delay (codec_delay_us): ffmpeg's first packet's skip samples (encoder delay + 529) taken off every pts and as
//     the track's codec delay; the end: ffmpeg's discard padding of a packet shortens its duration, a packet wholly
//     discarded is not returned;
//   raw MP3 and FLAC: a packet reaching into the tags at the file's end (ffmpeg's FLAC parser puts an ID3v1 tag into
//     the last frame) ends where they begin (streamEnd), its data read from the file.
export function expected(path, fmt) {
  const j = ffprobe(['-show_format', '-show_streams', '-show_packets', '-show_data_hash', 'CRC32', path]);
  const all = j.streams || [];
  const keep = all.map((s) => !(s.disposition && s.disposition.attached_pic) && s.codec_type !== 'attachment');
  const streams = all.filter((s, i) => keep[i]);
  const index = new Map();
  all.forEach((s, i) => { if (keep[i]) index.set(i, index.size); });
  const per = streams.map(() => []);
  let order = null;
  if (fmt === 'HEVC') {
    // the output order of the pictures: their packets' positions
    const fr = ffprobe(['-show_entries', 'frame=pkt_pos', '-select_streams', 'v:0', path]).frames || [];
    order = new Map();
    fr.forEach((f, i) => order.set(Number(f.pkt_pos), i));
  }
  let wavExt = false;
  if (fmt === 'WAV') {                     // (the fmt chunk's format tag: WAVE_FORMAT_EXTENSIBLE)
    const h = readAt(path, 0, 4096), at = h.indexOf('fmt ');
    wavExt = at >= 0 && h.readUInt16LE(at + 8) === 0xFFFE;
  }
  const tracks = streams.map((s) => {
    const [tn, td] = frac(s.time_base);
    const t = {
      type: s.codec_type === 'video' ? 0 : s.codec_type === 'audio' ? 1 : s.codec_type === 'subtitle' ? 2 : 3,
      name: CODEC_NAMES[s.codec_name] || s.codec_name, codec: s.codec_name,
      profile: profileNumber(s.codec_name, s.profile),
      w: s.width || 0, h: s.height || 0, rate: Number(s.sample_rate || 0), ch: s.channels || 0,
      extraLen: s.extradata_size || 0, extraCrc: (s.extradata_hash || '').replace('CRC32:', ''),
      lang: (s.tags && s.tags.language) || 'und', tn, td,
      delay: Number(s.initial_padding || 0),
      fps: frac(s.avg_frame_rate)[1] ? frac(s.avg_frame_rate) : frac(s.r_frame_rate), rfps: frac(s.r_frame_rate),
      layout: s.channel_layout || '',
    };
    if (pcmFormat(s.codec_name)) {
      const e = pcmExtra(s.codec_name, t.layout, t.ch, wavExt);
      t.extraLen = e.length;
      t.extraCrc = crc32hex(e);
      t.block = t.ch * pcmFormat(s.codec_name).bits / 8;
    }
    if (fmt === 'HEVC') {
      // the frame rate rule of mp_demux.h: VUI / VPS timing, else 30000/1001 (ffmpeg says 1200000/1 without timing)
      t.frameRate = t.rfps[0] && t.rfps[1] && t.rfps[0] / t.rfps[1] < 1000 ? t.rfps : [30000, 1001];
    }
    return t;
  });
  const sound = fmt === 'Ogg' || fmt === 'WAV' || fmt === 'AAC' || fmt === 'MP3' || fmt === 'FLAC';
  const rawEnd = fmt === 'MP3' || fmt === 'FLAC' ? streamEnd(path) : null;
  let mp3Skip = null;
  const adts = fmt === 'AAC' ? adtsFfmpeg(path) : null;
  if (adts && tracks.length && adts.extra) { tracks[0].extraLen = adts.extra.size; tracks[0].extraCrc = adts.extra.crc; }
  else if (fmt === 'AAC' && tracks.length) { tracks[0].extraLen = -1; tracks[0].extraCrc = 'ffmpeg-failed'; }
  let nadts = 0;
  for (const p of j.packets || []) {
    if (!index.has(p.stream_index)) continue;
    const si = index.get(p.stream_index), t = tracks[si];
    const conv = (v) => {
      if (v === undefined || v === 'N/A' || v === null) return null;
      const ticks = BigInt(v);
      if ((fmt === 'WebM' || fmt === 'Matroska') && t.delay > 0 && t.rate > 0) {
        // undo ffmpeg's whole-tick CodecDelay: delay_ns from initial_padding, tick in ns
        const tickNs = (BigInt(t.tn) * 1000000000n) / BigInt(t.td);
        const delayNs = rescale(t.delay, 1000000000n, t.rate);
        const delayTicks = rescale(delayNs, 1n, tickNs);
        return rescale((ticks + delayTicks) * tickNs - delayNs, 1n, 1000n);
      }
      return rescale(ticks, BigInt(t.tn) * 1000000n, BigInt(t.td));
    };
    const e = {
      size: Number(p.size), crc: (p.data_hash || '').replace('CRC32:', ''), key: (p.flags || '').includes('K') ? 1 : 0,
      pos: p.pos === undefined || p.pos === 'N/A' ? null : Number(p.pos),
      pts: conv(p.pts), dts: fmt === 'MP4' || fmt === 'QuickTime' ? conv(p.dts) : null,
      // durations: MP4's stts / trun as ffprobe reports them, for HEVC, AAC and Opus; for other codecs ffmpeg's
      // parsers put their own (VP9: the frame rate's, AC-3: its frame size's) in place of the container's. The sound
      // files (Ogg, WAV, ADTS): every packet's
      dur: ((fmt === 'MP4' || fmt === 'QuickTime') && ['hevc', 'aac', 'opus'].includes(t.codec) || sound) &&
        p.duration !== undefined && p.duration !== 'N/A' ? rescale(BigInt(p.duration), BigInt(t.tn) * 1000000n, BigInt(t.td)) : null,
    };
    if (fmt === 'MP3') {
      // ffmpeg's ticks (1/14112000: every MPEG audio rate divides it) to samples; its skip / discard side data
      const sd = (p.side_data_list || []).find((x) => x.side_data_type === 'Skip Samples') || {};
      const samples = (v) => {
        const x = BigInt(v) * BigInt(t.rate) * BigInt(t.tn);
        if (x % BigInt(t.td)) throw new Error(`${path}: ffprobe's MP3 time ${v} is not a whole sample`);
        return x / BigInt(t.td);
      };
      if (mp3Skip === null) {
        mp3Skip = BigInt(sd.skip_samples || 0);
        t.delay = Number(mp3Skip);
      }
      const n = samples(p.duration), disc = BigInt(sd.discard_padding || 0);
      if (disc >= n) continue;               // (wholly in LAME's padding)
      e.pts = rescale(samples(p.pts) - mp3Skip, 1000000n, BigInt(t.rate));
      e.dur = rescale(n - disc, 1000000n, BigInt(t.rate));
    }
    if (rawEnd !== null && e.pos !== null && e.pos + e.size > rawEnd) {
      e.size = Math.max(0, rawEnd - e.pos);
      e.crc = crc32hex(readAt(path, e.pos, e.size));
    }
    if (fmt === 'AAC') {
      // ADTS: ffmpeg's packet of this frame (the same count: one a frame)
      const a = adts && adts.packets.length === (j.packets || []).length ? adts.packets[nadts++] : null;
      e.size = a ? a.size : -1;
      e.crc = a ? a.crc : 'ffmpeg-failed';
    }
    if (t.block && e.size > 4096 * t.block && e.pos !== null) {
      // PCM: pieces of 4096 frames. WAV: ffprobe's position is the samples' (a piece's its own), the time base 1 /
      // rate (a piece's time exact from its frame); Matroska: the position is the block's (every piece keeps it), the
      // samples follow the block header (track number, time, flags - checked: the whole packet's CRC must match),
      // a piece's time the block's (us) + its frames'
      const mkv = fmt === 'WebM' || fmt === 'Matroska';
      let base = e.pos;
      if (mkv) {
        const b0 = readAt(path, e.pos, 1)[0];
        let l = 1;
        while (l < 8 && !(b0 & (0x80 >> (l - 1)))) l++;
        base = e.pos + l + 3;
        if (crc32hex(readAt(path, base, e.size)) !== e.crc) e.crc = 'block-not-found';
      }
      const ticks = !mkv && t.tn === 1 && t.td === t.rate && p.pts !== undefined && p.pts !== 'N/A' ? BigInt(p.pts) : null;
      for (let off = 0; off < e.size; off += 4096 * t.block) {
        const n = Math.min(4096 * t.block, e.size - off), frames = BigInt(off / t.block);
        per[si].push({ ...e, size: n, pos: mkv ? e.pos : e.pos + off,
                       crc: e.crc === 'block-not-found' ? e.crc : crc32hex(readAt(path, base + off, n)),
                       pts: ticks !== null ? rescale(ticks + frames, 1000000n, BigInt(t.rate)) :
                         e.pts === null ? null : e.pts + rescale(frames, 1000000n, BigInt(t.rate)),
                       dur: e.dur === null && !mkv ? null : rescale(BigInt(n / t.block), 1000000n, BigInt(t.rate)) });
      }
      continue;
    }
    if (fmt === 'HEVC') {
      const k = order.get(e.pos);
      e.pts = k === undefined ? undefined : rescale(k, 1000000n * BigInt(t.frameRate[1]), BigInt(t.frameRate[0]));
    }
    per[si].push(e);
  }
  return { tracks, packets: per, title: ffTags(j).title, tags: ffTags(j) };
}

// The expected view of an entry of the lists: expected(), with the oracles of the review's cases where ffprobe cannot
// be one (media.mjs AUDIO):
//   from + split (ADTS with N raw data blocks a frame and CRC; ffmpeg's bsf refuses it, its parser fails): the
//     packets of the file the frames came from (ffmpeg's, one a frame there, one a block here), each at the position
//     where its bytes lie in this file (found by content, in order), the first block of a frame at the frame (its
//     header: ADTS sync there, CRC flag set, the group's blocks - N, the last group the rest), the times the same;
//   from alone (a chain of two links of one serial): the first link - the file it was made from, byte for byte;
//   blockTimes (frames of several blocks without CRC): ffmpeg's packets and positions, the times by ISO/IEC 13818-7
//     (1024 samples a raw data block; ffmpeg counts 1024 a frame and decodes the first block only);
//   lost (Ogg, a page lost in the middle of a packet): the packets of the intact twin (<name>.intact) without the
//     lost packet (<name>.json "drop": its index) - libogg's rule; ffmpeg joins the pieces around the hole.
export function expectedFor(f, path) {
  if (f.lost) {
    const exp = expected(`${path}.intact`, f.format);
    const drop = JSON.parse(readFileSync(`${path}.json`, 'utf8')).drop;
    exp.packets[0].splice(drop, 1);
    return exp;
  }
  if (f.from && !f.split) return expected(mediaPath(f.from, f.sub), f.format);
  if (f.split) {
    const exp = expected(mediaPath(f.from, f.sub), f.format);
    const src = readFileSync(mediaPath(f.from, f.sub)), d = readFileSync(path);
    // the source's frames' payloads in order: ffprobe's positions there (the header: 7 bytes, no CRC)
    let at = 0;
    exp.packets[0].forEach((p, i) => {
      const body = src.subarray(p.pos + 7, p.pos + 7 + p.size);
      if (crc32hex(body) !== p.crc) { p.crc = 'not-the-source-frame'; return; }
      const q = d.indexOf(body, at);
      if (q < 0) { p.pos = -1; p.crc = 'not-in-file'; return; }
      at = q + body.length;
      if (i % f.split === 0) {
        const k = Math.min(f.split, exp.packets[0].length - i), hl = 7 + 2 * (k - 1) + 2, h = d.subarray(q - hl, q);
        const ok = q >= hl && h[0] === 0xFF && (h[1] & 0xF7) === 0xF0 && (h[6] & 3) === k - 1;
        p.pos = ok ? q - hl : -1;
      } else {
        p.pos = q;
      }
    });
    return exp;
  }
  const exp = expected(path, f.format);
  if (f.blockTimes) {
    const t = exp.tracks[0];
    let blocks = 0n;
    for (const p of exp.packets[0]) {
      const n = BigInt((readAt(path, p.pos, 7)[6] & 3) + 1);
      p.pts = rescale(blocks * 1024n, 1000000n, BigInt(t.rate));
      p.dur = rescale(n * 1024n, 1000000n, BigInt(t.rate));
      blocks += n;
    }
  }
  return exp;
}

// the Vorbis stream made by audiotools.py vmodes: every packet's pts and duration (us) by libvorbis' sample counts,
// from its generator's list (start, samples at 44.1 kHz) - the times as mp_demux returns them: the first packet at
// minus its nominal count (ffmpeg's first-packet rule: the block before it taken as short)
export function vmodesExpect(path) {
  const j = JSON.parse(readFileSync(`${path}.json`, 'utf8'));
  const us = (n) => rescale(n, 1000000n, BigInt(j.rate));
  return j.packets.map((p, i) => i === 0 ? { pts: us(-p.nominal), dur: us(p.nominal) } : { pts: us(p.start), dur: us(p.samples) });
}

