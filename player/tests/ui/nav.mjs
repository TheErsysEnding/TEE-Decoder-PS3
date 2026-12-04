// nav.mjs - G2 of leaves 1.7 and 2.4: scripted navigation reaches every screen - start, home, the quit dialog,
// settings, info, the browser, the player, and (V0.0.2) the gallery and the music player - and comes back from each
// with BACK, never a dead end (the runs end through the quit dialog, "TEEMP RUN END: OK"); every action plays its
// sound; the settings - the music's shuffle and repeat among them - survive a restart (scripts/nav2.txt on nav1's data
// folder). V0.0.2, run 3 (scripts/nav3.txt, on a small library of its own): a file put into the library while the app
// runs - copied in by this test, as an FTP upload would - shows up on home and in the gallery within 3 s (with its
// note "1 neues Video"); the music's rules: next / previous / the end of a title go to the right title, shuffle plays
// every title once, repeat all starts a new order, repeat one the same title, the queue ends at its last title with
// repeat off; the music plays on behind the gallery and home (START pauses it there) and a video stops it.
// Leaf 2.7, run 4 (scripts/nav4.txt, on a library of its own: five pictures and a video): the viewer reached from the
// gallery and BACK returns to the same picture (the one the viewer showed last); left / right go to the right
// neighbours, the first picture's end answers with the error sound; the slideshow advances by itself (no key between
// its start and the crossfade) and stops on a key (no crossfade after it); the viewer ends only a toast of its own
// when it goes: a picture copied into bilder/ 5 s after that key brings the library's news "1 neues Bild" over the
// viewer, and BACK keeps it ("ui: toast kept", no "ui: toast ended"); a picture copied into bilder/ while the
// gallery shows is there with its thumbnail within 5 s; no picture is decoded while a video plays - the log has no
// decode's start or end between "ui: pictures: held" and "ui: pictures: released", and the thumbnail running when the
// video started (TEE_IMAGE_DELAY: 12 s) was stopped; every action plays its sound (as runs 1 and 3); no run's log has
// a picture decode on the UI thread ("image: GUARD").
//
// The sounds are checked twice in runs 1 and 3: (1) every key press of the script is answered by a "ui: sound" line in
// the frame that takes it (within PRESS_WINDOW_US of the script's time: both runs go on the real clock, and on a Mac
// busy with other builds a software-rendered 1080p frame can take well over 60 ms - the driver saw a pause press
// answered late that way on 3 Dec under a load average of 11); (2) every sound line is found in what the simulator
// played (MP_SIM_WAV): the sound's samples (the player's own, from assets/gen via dump_sounds) at a block boundary after
// the line's time, correlation >= 0.97, taken out of the recording one after the other; what is left must be silence
// (< 1 % of the energy) - no sound without its line, no line without its sound. (The music's test double plays no
// sound of its own.)
// Negative controls the checks must catch: a sound line missing (its sound stays in the recording), a sound cut out of
// the recording, a press without a sound, a restart without the saved settings (a fresh data folder), a put file that
// never shows up (its lines taken out of the log), a music rule broken (the end of a title going to the wrong one, a
// shuffled order playing a title twice); leaf 2.7: a viewer that went to the wrong neighbour, a slideshow that did not
// advance, BACK landing on another picture, the viewer ending the library's news, a copied picture that never got its
// thumbnail, a decode while the video played.
// Verdict: "UI NAV OK" (exit 0), else "UI NAV FAILED: <why>".
import { spawnSync } from 'node:child_process';
import fs from 'node:fs';
import path from 'node:path';
import { BUILD, FIXTURE, HERE, SIM, fail, parseLog, readWav, runSim, runSimLive, scriptPresses } from './lib.mjs';

const TOKEN = 'UI NAV';
const OUT = path.join(BUILD, 'nav');
const NAV1 = path.join(HERE, 'scripts', 'nav1.txt'), NAV2 = path.join(HERE, 'scripts', 'nav2.txt');
const NAV3 = path.join(HERE, 'scripts', 'nav3.txt'), NAV4 = path.join(HERE, 'scripts', 'nav4.txt');
const IMAGES = path.join(process.env.PLAYER_MEDIA || path.join(process.env.HOME, 'Library', 'Caches', 'tee-player-media'), 'images');
const RATE = 48000, BLOCK = 256;
const ALBUM = ['Lichter der Stadt', 'Mitternacht', 'Interlude', 'Neonregen', 'Kilometer', 'Outro'];

if (!fs.existsSync(SIM)) fail(TOKEN, `no simulator at ${SIM}`);
fs.rmSync(OUT, { recursive: true, force: true });
fs.mkdirSync(path.join(OUT, 'sounds'), { recursive: true });

// ---- the references: the sounds compiled into the player ----------------------------------------------------------------
const dump = spawnSync(path.join(BUILD, 'dump_sounds'), [path.join(OUT, 'sounds')], { encoding: 'utf8' });
if (dump.status !== 0) fail(TOKEN, `dump_sounds: ${dump.stderr}`);
const REF = {};
for (const line of dump.stdout.trim().split('\n')) {
  const [name] = line.split(' '), b = fs.readFileSync(path.join(OUT, 'sounds', `${name}.s16`));
  const n = b.length / 4, L = new Float32Array(n), R = new Float32Array(n);
  for (let i = 0; i < n; i++) { L[i] = b.readInt16LE(4 * i) / 32768; R[i] = b.readInt16LE(4 * i + 2) / 32768; }
  REF[name] = { L, R, n };
}

// ---- the sound checks (runs 1 and 3) ---------------------------------------------------------------------------------------
function soundLines(log) {
  return log.filter((e) => /^ui: sound /.test(e.text)).map((e) => {
    const m = /^ui: sound (\S+) \((.*)\)( - off)?$/.exec(e.text);
    return { t: e.t, name: m[1], why: m[2], off: !!m[3] };
  });
}
// (1) every press answered by a sound in its frame (the frame that takes it: on the real clock, within this window)
const PRESS_WINDOW_US = 250000;
function pressesAnswered(press, snd) {
  for (const p of press)
    if (!snd.some((s) => s.t >= p.t && s.t - p.t <= PRESS_WINDOW_US)) return `the press "${p.line}" at ${(p.t / 1e6).toFixed(3)} s made no sound`;
  return '';
}
// (2) every sound in the recording
function findSounds(rec, events, T0) {
  const L = Float32Array.from(rec.L), R = Float32Array.from(rec.R);
  let total = 0;
  for (let i = 0; i < L.length; i++) total += L[i] * L[i] + R[i] * R[i];
  const found = [];
  for (const ev of events) {
    const ref = REF[ev.name];
    if (!ref) return { why: `no reference for the sound ${ev.name}` };
    const at = Math.round((ev.t - T0) * RATE / 1e6), lo = Math.max(0, Math.floor(at / BLOCK) - 2) * BLOCK;
    /* the sound's first 20 ms find it (a press 40 ms later may already mix the next sound in) */
    const hi = Math.min(L.length - BLOCK, at + Math.round(0.15 * RATE)), N = Math.min(ref.n, 960);
    let rr = 0;
    for (let k = 0; k < N; k++) rr += ref.L[k] * ref.L[k] + ref.R[k] * ref.R[k];
    let pick = -1, pickC = 0;
    for (let c = lo; c <= hi; c += BLOCK) {
      let xr = 0, xx = 0;
      for (let k = 0; k < N && c + k < L.length; k++) {
        xr += L[c + k] * ref.L[k] + R[c + k] * ref.R[k];
        xx += L[c + k] * L[c + k] + R[c + k] * R[c + k];
      }
      const corr = xx > 0 ? xr / Math.sqrt(xx * rr) : 0;
      if (corr >= 0.97) { pick = c; pickC = corr; break; }
    }
    if (pick < 0) return { why: `the sound ${ev.name} (${ev.why}) of ${(ev.t / 1e6).toFixed(3)} s is not in the recording` };
    let xr = 0, r2 = 0;
    for (let k = 0; k < N && pick + k < L.length; k++) {
      xr += L[pick + k] * ref.L[k] + R[pick + k] * ref.R[k];
      r2 += ref.L[k] * ref.L[k] + ref.R[k] * ref.R[k];
    }
    const g = xr / r2;                                         // (its gain, from the same 20 ms)
    for (let k = 0; k < ref.n && pick + k < L.length; k++) { L[pick + k] -= g * ref.L[k]; R[pick + k] -= g * ref.R[k]; }
    found.push({ ...ev, lag: (pick - at) * 1e3 / RATE, gain: g, corr: pickC });
  }
  let left = 0;
  for (let i = 0; i < L.length; i++) left += L[i] * L[i] + R[i] * R[i];
  if (!(total > 0)) return { why: 'the recording is silent' };
  if (left / total > 0.01) return { why: `${(100 * left / total).toFixed(2)} % of the recording is no logged sound`, found };
  return { why: '', found, left: left / total };
}
function soundChecks(tag, log, presses, wavFile) {
  const sounds = soundLines(log);
  const why = pressesAnswered(presses, sounds);
  if (why) fail(TOKEN, `${tag}: ${why}`);
  const devOpen = log.find((e) => /^audio: simulated device/.test(e.text));
  if (!devOpen) fail(TOKEN, `${tag}: the simulated audio device did not open`);
  const T0 = devOpen.t + 2 * BLOCK * 1e6 / RATE;             // block 0 plays two blocks after the device opened
  const wav = readWav(wavFile);
  const playing = sounds.filter((s) => !s.off);
  const res = findSounds(wav, playing, T0);
  if (res.why) fail(TOKEN, `${tag}: ${res.why}`);
  for (const f of res.found)
    if (!(f.gain > 0.2 && f.gain < 1.05)) fail(TOKEN, `${tag}: the sound ${f.name} (${f.why}) played at gain ${f.gain.toFixed(3)}`);
  return { sounds, playing, res, wav, T0 };
}
function screenMoves(log) {
  const moves = [];
  for (const e of log) {
    const m = /^ui: screen (\S+) -> (\S+) \((.*)\)$/.exec(e.text);
    if (m) moves.push({ t: e.t, from: m[1], to: m[2], why: m[3] });
  }
  return moves;
}

// ---- run 1: the navigation ---------------------------------------------------------------------------------------------
const data = path.join(OUT, 'data');
// (on the real clock: the simulated sound device then plays in step with the UI, as the console's does; on the virtual
// clock the UI may run ahead of it and the recording's times would not be the log's)
const r1 = runSim({ script: NAV1, shotDir: path.join(OUT, 'shots1'), dataDir: data, wav: path.join(OUT, 'nav1.wav'),
                    env: { MP_SIM_REALTIME: '1' }, logFile: path.join(OUT, 'nav1-log.txt') });
const last1 = r1.lines.filter((l) => l.trim()).pop() || '';
const log1 = parseLog(r1.lines);
if (r1.rc !== 0 || !/TEEMP RUN END: OK/.test(last1)) fail(TOKEN, `run 1 ended with ${r1.rc} / ${r1.signal}: ${last1}`);

// screens reached and left with BACK
const moves = screenMoves(log1);
const reached = new Set(moves.map((m) => m.to));
if (log1.some((e) => e.text === 'ui: dialog quit opened')) reached.add('dialog');
for (const s of ['start', 'home', 'browser', 'player', 'settings', 'info', 'dialog', 'gallery', 'music'])
  if (!reached.has(s)) fail(TOKEN, `the screen ${s} was never reached`);
const presses = scriptPresses(NAV1);
const pressAt = (list, t) => list.find((p) => p.t <= t && t - p.t <= 60000);
const PARENT = [['browser', 'home'], ['player', 'browser'], ['settings', 'home'], ['info', 'home'], ['gallery', 'home'],
                ['music', 'gallery'], ['music', 'home']];
const backs = [];
for (const [s, parent] of PARENT) {
  const m = moves.find((x) => x.from === s && x.to === parent);
  const p = m && pressAt(presses, m.t);
  if (!m || !p || !['back', 'circle'].includes(p.key)) fail(TOKEN, `no way back from ${s} to ${parent} with BACK`);
  backs.push(`${s} -> ${parent}`);
}
{
  const up = log1.find((e) => e.text === 'ui: sound back (browser up)'), p = up && pressAt(presses, up.t);
  if (!up || !p || p.key !== 'back') fail(TOKEN, 'BACK in a folder did not go up');
  backs.push('folder -> parent folder');
  const gup = log1.find((e) => e.text === 'ui: sound back (gallery up)'), gp = gup && pressAt(presses, gup.t);
  if (!gup || !gp || gp.key !== 'back') fail(TOKEN, 'BACK in a gallery folder did not go up');
  backs.push('gallery folder -> its parent');
  const no = log1.find((e) => /^ui: sound back \(dialog (no|back)\)$/.test(e.text));
  if (!no) fail(TOKEN, 'the quit dialog was not closed with "Nein" / BACK');
  backs.push('dialog -> home');
}
if (!log1.some((e) => e.text === "ui: quit (the user's choice)")) fail(TOKEN, 'run 1 did not end through the quit dialog');
const s1 = soundChecks('run 1', log1, presses, path.join(OUT, 'nav1.wav'));
const g40 = s1.res.found.filter((f) => f.t > (log1.find((e) => /settings saved: .*volume=40/.test(e.text)) || { t: Infinity }).t);
if (!g40.length || g40.some((f) => Math.abs(f.gain - 0.4) > 0.03)) fail(TOKEN, 'the sounds after the volume went to 40 % are not at 40 %');

// ---- run 2: the settings survive a restart ------------------------------------------------------------------------------
const cfg = fs.readFileSync(path.join(data, 'settings.cfg'), 'utf8');
for (const kv of ['sounds=1', 'sound_volume=40', 'stats=1', 'all_files=1', 'language=en', 'shuffle=1', 'repeat=all'])
  if (!cfg.split('\n').includes(kv)) fail(TOKEN, `settings.cfg after run 1 lacks ${kv}:\n${cfg}`);
function restart(dataDir, tag) {
  const r = runSim({ script: NAV2, shotDir: path.join(OUT, `shots-${tag}`), dataDir, logFile: path.join(OUT, `${tag}-log.txt`) });
  const log = parseLog(r.lines);
  const loaded = log.find((e) => /^ui: settings (loaded|defaults): /.test(e.text));
  const view = log.find((e) => /^ui: view settings /.test(e.text));
  return { rc: r.rc, loaded: loaded ? loaded.text : '', view: view ? view.text : '' };
}
function persisted(r) {
  if (r.rc !== 0) return `the restart ended with ${r.rc}`;
  if (r.loaded !== 'ui: settings loaded: sounds=1 volume=40 stats=1 all_files=1 language=en shuffle=1 repeat=all')
    return `the restart loaded "${r.loaded}"`;
  if (r.view !== 'ui: view settings focus="Interface sounds" sounds=1 volume=40 stats=1 all_files=1 language=en')
    return `the restarted settings screen shows "${r.view}"`;
  return '';
}
const r2 = restart(data, 'nav2');
{
  const why = persisted(r2);
  if (why) fail(TOKEN, why);
}

// ---- run 3: the live library and the music's rules ----------------------------------------------------------------------
// its own library: three videos, the album with short titles (nav3-info.tsv), a picture - on the fixture's media
const LIB3 = path.join(OUT, 'lib3'), L3 = path.join(LIB3, 'hdd', 'TEE_mediaplayer');
const clone = (src, dst) => {
  fs.mkdirSync(path.dirname(dst), { recursive: true });
  if (spawnSync('cp', ['-c', src, dst]).status !== 0) fs.copyFileSync(src, dst);
};
const FL = path.join(FIXTURE, 'hdd', 'TEE_mediaplayer');
for (const v of ['Costa Rica 4K.mp4', 'Elden Ring – 1440p60.webm', 'Kurzfilm (VP9).mp4'])
  clone(path.join(FL, 'video', v), path.join(L3, 'video', v));
const tracks = ['01 Lichter der Stadt', '02 Mitternacht', '03 Interlude', '04 Neonregen', '05 Kilometer', '06 Outro'];
const secs = [8, 8, 5, 9, 8, 5];
tracks.forEach((t) => clone(path.join(FL, 'audio', 'Nachtfahrt', `${t}.opus`), path.join(L3, 'audio', 'Nachtfahrt', `${t}.opus`)));
clone(path.join(FL, 'bilder', 'Familie.png'), path.join(L3, 'bilder', 'Familie.png'));
const INFO3 = path.join(OUT, 'nav3-info.tsv');
fs.writeFileSync(INFO3, tracks.map((t, i) => [`audio/Nachtfahrt/${t}.opus`, 'format=Ogg', 'acodec=Opus', `duration=${secs[i]}`,
  `title=${ALBUM[i]}`, 'artist=Neon Wellen', 'album=Nachtfahrt', 'rate=48000', 'channels=2', 'playable=1', 'has_video=0'].join('\t')).join('\n') + '\n');
const puts = [];
const put = (name, t, why) => {
  // as an upload ends: the file is written under a hidden name and renamed into place
  const dst = path.join(L3, 'video', name), tmp = path.join(L3, 'video', `.${name}.part`);
  fs.copyFileSync(path.join(FL, 'video', 'Kurzfilm (VP9).mp4'), tmp);
  fs.renameSync(tmp, dst);
  puts.push({ name, t, why });
};
const r3 = await runSimLive({ script: NAV3, shotDir: path.join(OUT, 'shots3'), dataDir: path.join(OUT, 'data3'),
  wav: path.join(OUT, 'nav3.wav'), logFile: path.join(OUT, 'nav3-log.txt'),
  env: { MP_SIM_REALTIME: '1', MP_SIM_VOLUMES: `${FIXTURE}/usb1=USB 1:usb;${LIB3}/hdd=:hdd`, FAKE_LIBRARY_INFO: INFO3 } },
(text, t) => {
  if (!puts.length && /^ui: view home .* gallery=3\/6\/1 new=0$/.test(text)) put('Live 1.mp4', t, 'home');
  else if (puts.length === 1 && /^ui: view gallery tab=videos folder=""/.test(text)) put('Live 2.mp4', t, 'gallery');
});
const last3 = r3.lines.filter((l) => l.trim()).pop() || '';
const log3 = parseLog(r3.lines);
if (r3.rc !== 0 || !/TEEMP RUN END: OK/.test(last3)) fail(TOKEN, `run 3 ended with ${r3.rc} / ${r3.signal}: ${last3}`);
if (puts.length !== 2) fail(TOKEN, `run 3: ${puts.length} of the 2 files were put in (the home / gallery views did not come)`);

// a put file on home and in the gallery within 3 s; the note
function liveChecks(log) {
  const within = (t0, re) => log.find((e) => e.t >= t0 && e.t - t0 <= 3000000 && re.test(e.text));
  const [p1, p2] = puts;
  const home = within(p1.t, /^ui: view home .* gallery=4\/6\/1 new=1$/);
  if (!home) return `"${p1.name}", put in on home at ${(p1.t / 1e6).toFixed(2)} s, did not show up there within 3 s`;
  const note = within(p1.t, /^ui: toast news: 1 neues Video$/);
  if (!note) return `no note "1 neues Video" within 3 s of "${p1.name}"`;
  const gal = within(p2.t, /^ui: view gallery tab=videos folder="" focus=".*" \(\d+\/5\)/);
  if (!gal) return `"${p2.name}", put in while the gallery showed, did not show up there within 3 s`;
  return { home: home.t - p1.t, note: note.t - p1.t, gallery: gal.t - p2.t };
}
const live = liveChecks(log3);
if (typeof live === 'string') fail(TOKEN, `run 3: ${live}`);

// the music's rules, at the tagged presses of nav3.txt
const presses3 = scriptPresses(NAV3);
const tagged = (tag) => presses3.filter((p) => p.note.includes(`(${tag})`));
function musicChecks(log) {
  const plays = [];
  for (const e of log) {
    const m = /^ui: music: play (\d+)\/(\d+) "(.*)" \((.*?)\)( - failed: .*)?$/.exec(e.text);
    if (m) plays.push({ t: e.t, i: +m[1], n: +m[2], title: m[3], why: m[4], failed: !!m[5] });
  }
  const after = (t, ms) => plays.filter((p) => p.t >= t && p.t - t <= ms * 1000);
  const line = (t, ms, re) => log.find((e) => e.t >= t && e.t - t <= ms * 1000 && re.test(e.text));
  const want = (p, i, title, why) => p && p.i === i && p.n === 6 && p.title === title && p.why === why && !p.failed;
  const one = (tag) => { const p = tagged(tag); if (p.length !== 1) throw new Error(`nav3.txt has ${p.length} presses (${tag})`); return p[0]; };
  const fmt = (p) => p ? `${p.i}/${p.n} "${p.title}" (${p.why})` : 'none';
  let p;
  // E1 - E3: started, next, previous early
  if (!want(p = after(one('E1').t, 1000)[0], 3, 'Interlude', 'started')) return `E1: the title chosen did not start (${fmt(p)})`;
  if (!want(p = after(one('E2').t, 1000)[0], 4, 'Neonregen', 'R1')) return `E2: R1 did not go to the next title (${fmt(p)})`;
  const e3 = after(one('E3').t, 1000)[0];
  if (!want(e3, 3, 'Interlude', 'L1')) return `E3: L1 early did not go to the title before (${fmt(e3)})`;
  // E4: the end of a title: the next
  if (!want(p = plays.filter((x) => x.t > e3.t)[0], 4, 'Neonregen', 'the end of the title') || p.t - e3.t > 7000000)
    return `E4: the end of a title did not go to the next (${fmt(p)})`;
  // E5: previous after 3 s: the title's start, no other title
  if (!line(one('E5').t, 1000, /^ui: music: back to the start of "Neonregen"$/) || after(one('E5').t, 1000).length)
    return 'E5: L1 after 3 s did not go back to the start of the title';
  // E6: shuffle on: the title plays on, first of the new order
  {
    const t6 = one('E6').t, e7 = tagged('E7');
    if (!line(t6, 1000, /^ui: music: shuffle on$/)) return 'E6: shuffle did not go on';
    if (plays.some((x) => x.t > t6 && x.t < e7[0].t)) return 'E6: shuffle changed the title playing';
    if (!line(t6, 1000, /^ui: view music title="Neonregen" .* shuffle=on .* n=1\/6$/)) return 'E6: the title playing is not the first of the new order';
    // E7: the rest of the order, every title once
    const seen = ['Neonregen'];
    for (let k = 0; k < 5; k++) {
      const q = after(e7[k].t, 900)[0];
      if (!q || q.i !== k + 2 || q.n !== 6 || q.why !== 'R1' || q.failed) return `E7: R1 ${k + 1} in the shuffled order gave ${fmt(q)}`;
      if (seen.includes(q.title) || !ALBUM.includes(q.title)) return `E7: the shuffled order played "${q.title}" twice or not from the album`;
      seen.push(q.title);
    }
  }
  // E8: repeat all: after the last of the order, the first of a new order - not the title just heard
  const last = after(tagged('E7')[4].t, 900)[0];
  if (!line(one('E8').t, 1000, /^ui: music: repeat all$/)) return 'E8: repeat did not go to all';
  const e8 = plays.filter((x) => x.t > one('E8').t)[0];
  if (!e8 || e8.i !== 1 || e8.why !== 'repeat all' || e8.title === last.title || e8.t - one('E8').t > 11000000)
    return `E8: after the order's last title with repeat all came ${fmt(e8)} (the last was "${last.title}")`;
  // E9: repeat one: the same title again
  if (!line(one('E9').t, 1000, /^ui: music: repeat one$/)) return 'E9: repeat did not go to one';
  const e9 = plays.filter((x) => x.t > one('E9').t)[0];
  if (!e9 || e9.i !== 1 || e9.why !== 'repeat one' || e9.title !== e8.title || e9.t - one('E9').t > 11000000)
    return `E9: at the end with repeat one came ${fmt(e9)}, not "${e8.title}" again`;
  // E11: the music plays on behind the gallery and home; START pauses and resumes it on home
  if (!line(one('E11a').t, 1500, /^ui: view gallery .* music$/)) return 'E11: the gallery did not show the music playing on';
  if (!line(one('E11b').t, 1500, /^ui: view home .* music="[^"]+"$/)) return 'E11: home did not show the music playing on';
  if (!line(one('E11c').t, 300, /^ui: music: pause \(START on home\)$/)) return 'E11: START on home did not pause the music';
  if (!line(one('E11d').t, 300, /^ui: music: resume \(START on home\)$/)) return 'E11: START on home did not resume the music';
  // E10: the last title with repeat off: the queue ends
  if (!want(p = after(one('E10').t, 1000)[0], 6, 'Outro', 'started')) return `E10: the last title did not start (${fmt(p)})`;
  const end = line(p.t, 7000, /^ui: music: the queue ended$/);
  if (!end || plays.some((x) => x.t > p.t && x.t < end.t)) return 'E10: the queue did not end after its last title with repeat off';
  // E12: a video stops the music
  if (!line(one('E12').t, 1000, /^ui: music: stopped \(a video starts\)$/)) return 'E12: the video did not stop the music';
  return '';
}
{
  let why;
  try { why = musicChecks(log3); } catch (e) { why = e.message; }
  if (why) fail(TOKEN, `run 3: ${why}`);
}
const moves3 = screenMoves(log3);
for (const s of ['gallery', 'music', 'player'])
  if (!moves3.some((m) => m.to === s)) fail(TOKEN, `run 3 never reached the screen ${s}`);
if (!log3.some((e) => e.text === "ui: quit (the user's choice)")) fail(TOKEN, 'run 3 did not end through the quit dialog');
const s3 = soundChecks('run 3', log3, presses3, path.join(OUT, 'nav3.wav'));

// ---- run 4: the pictures (leaf 2.7) -----------------------------------------------------------------------------------------
const LIB4 = path.join(OUT, 'lib4'), L4 = path.join(LIB4, 'hdd', 'TEE_mediaplayer');
for (const [src, dst] of [['photo_12mp.jpg', 'Costa Rica.jpg'], ['chart_480x640.png', 'Diagramm.png'],
  ['photo_12mp_o6.jpg', 'Hochformat.jpg'], ['bmp24_640x480.bmp', 'Skizze.bmp'], ['jpeg420_8000x8000.jpg', 'Testchart 64 MP.jpg']])
  clone(path.join(IMAGES, src), path.join(L4, 'bilder', dst));
clone(path.join(FL, 'video', 'Kurzfilm (VP9).mp4'), path.join(L4, 'video', 'Kurzfilm (VP9).mp4'));
fs.mkdirSync(path.join(L4, 'audio'), { recursive: true });
const copies = [], copied = (name) => copies.find((c) => c.name === name);
// (Abend.jpg: ABEND_US after the key that stops the slideshow - its news up over the viewer when BACK comes 3 s later,
// with room for a late scan and a late frame both: the toast stays 4 s)
const ABEND_US = 5000000;
let abend = null;
const copyPicture = (src, name, t, why) => {
  // as an upload ends: written under a hidden name, renamed into place
  const dst = path.join(L4, 'bilder', name), tmp = path.join(L4, 'bilder', `.${name}.part`);
  fs.copyFileSync(path.join(IMAGES, src), tmp);
  fs.renameSync(tmp, dst);
  copies.push({ name, t, why });
};
const r4 = await runSimLive({ script: NAV4, shotDir: path.join(OUT, 'shots4'), dataDir: path.join(OUT, 'data4'),
  wav: path.join(OUT, 'nav4.wav'), logFile: path.join(OUT, 'nav4-log.txt'),
  env: { MP_SIM_REALTIME: '1', MP_SIM_VOLUMES: `${FIXTURE}/usb1=USB 1:usb;${LIB4}/hdd=:hdd`, TEE_IMAGE_DELAY: '12000:Testchart klein' } },
(text, t) => {
  if (!abend && text === 'ui: viewer: slideshow off (a key)')
    abend = setTimeout(() => copyPicture('jpeg420_640x480.jpg', 'Abend.jpg', t + ABEND_US, 'the news over the viewer'), ABEND_US / 1000);
  else if (!copied('Neu.jpg') && text === 'ui: screen viewer -> gallery (back)') copyPicture('jpeg420_640x480.jpg', 'Neu.jpg', t, 'the gallery shows');
  else if (copied('Neu.jpg') && !copied('Testchart klein.jpg') && /^ui: thumbs: "Neu\.jpg" \d+ x \d+ made in/.test(text))
    copyPicture('jpeg420_640x480.jpg', 'Testchart klein.jpg', t, 'a thumbnail that takes 12 s');
});
const last4 = r4.lines.filter((l) => l.trim()).pop() || '';
const log4 = parseLog(r4.lines);
if (r4.rc !== 0 || !/TEEMP RUN END: OK/.test(last4)) fail(TOKEN, `run 4 ended with ${r4.rc} / ${r4.signal}: ${last4}`);
if (copies.length !== 3) fail(TOKEN, `run 4: ${copies.length} of the 3 pictures were copied in (${copies.map((c) => c.name).join(', ')}: the slideshow's end / the gallery / the thumbnail did not come)`);
const presses4 = scriptPresses(NAV4);
function viewerChecks(log) {
  const one = (tag) => { const p = presses4.filter((q) => q.note.includes(`(${tag})`)); if (p.length !== 1) throw new Error(`nav4.txt has ${p.length} presses (${tag})`); return p[0]; };
  const line = (t, ms, re) => log.find((e) => e.t >= t && e.t - t <= ms * 1000 && re.test(e.text));
  const views = log.filter((e) => /^ui: view /.test(e.text));
  // V1: the viewer from the gallery at the focused picture
  const v1 = one('V1').t;
  if (!line(v1, 1000, /^ui: screen gallery -> viewer \(ok\)$/) || !line(v1, 1500, /^ui: view viewer "Hochformat\.jpg" \(3\/5\) /))
    return 'V1: OK on Hochformat.jpg did not open the viewer at it';
  // V2 - V4: the neighbours
  for (const [tag, re] of [['V2', /^ui: viewer: 4\/5 "Skizze\.bmp" \(next\)$/], ['V3', /^ui: viewer: 3\/5 "Hochformat\.jpg" \(previous\)$/],
    ['V4', /^ui: viewer: 2\/5 "Diagramm\.png" \(previous\)$/]])
    if (!line(one(tag).t, 600, re)) return `${tag}: the viewer did not go to the right neighbour (${re})`;
  // V5: the first picture's end
  const v5 = one('V5').t;
  if (!line(v5, 400, /^ui: sound error \(viewer: the first picture\)$/) || line(v5, 600, /^ui: viewer: \d+\/5 /))
    return 'V5: LEFT on the first picture did not stay with the error sound';
  // S1, S2: the slideshow advances by itself, a key stops it
  const s1 = one('S1').t, s2 = one('S2').t;
  if (!line(s1, 500, /^ui: viewer: slideshow on \(START\)$/)) return 'S1: START did not start the slideshow';
  if (presses4.some((p) => p.t > s1 && p.t < s2)) throw new Error('nav4.txt presses a key between S1 and S2');
  const xf = log.find((e) => e.t > s1 && e.t < s2 && /^ui: viewer: slideshow: crossfade to 2\/5 "Diagramm\.png"$/.test(e.text));
  if (!xf || xf.t - s1 < 4500000) return `S1: the slideshow did not go on to the next picture by itself (${xf ? `after ${((xf.t - s1) / 1e6).toFixed(2)} s` : 'no crossfade'})`;
  if (!log.some((e) => e.t > xf.t && e.t < s2 && e.text === 'ui: viewer: 2/5 "Diagramm.png" (the slideshow)'))
    return 'S1: the crossfade did not end on the next picture';
  if (!line(s2, 500, /^ui: viewer: slideshow off \(a key\)$/)) return 'S2: a key did not stop the slideshow';
  const v6 = one('V6').t;
  if (log.some((e) => e.t > s2 && e.t < v6 && /^ui: viewer: slideshow: crossfade/.test(e.text))) return 'S2: the slideshow went on after the key';
  // V6: BACK to the gallery at the picture the viewer showed last
  const lastView = views.filter((e) => e.t < v6 && /^ui: view viewer /.test(e.text)).pop();
  const shown = lastView && /^ui: view viewer "(.*?)" \(/.exec(lastView.text)[1];
  const back = line(v6, 600, /^ui: screen viewer -> gallery \(back\)$/);
  const gal = back && views.find((e) => e.t >= back.t && /^ui: view gallery /.test(e.text));
  if (!back || !gal || !gal.text.includes(`focus="${shown}"`)) return `V6: BACK did not return to the gallery at "${shown}" (${gal ? gal.text : 'no gallery'})`;
  return { shown, xf: xf.t - s1 };
}
// the viewer's own toast ends with it, another's stays: the library's news (Abend.jpg) up over the viewer at V6, BACK keeps it
function toastChecks4(log) {
  const c = copied('Abend.jpg'), v6 = presses4.find((p) => p.note.includes('(V6)')).t;
  const news = c && log.filter((e) => e.t >= c.t - 200000 && e.t < v6 && e.text === 'ui: toast news: 1 neues Bild').pop();
  if (!news || v6 - news.t > 3400000)
    return `the library's news of Abend.jpg was not up over the viewer at V6 (${news ? `${((v6 - news.t) / 1e6).toFixed(2)} s before` : 'none'})`;
  const after = log.filter((e) => e.t >= v6 && e.t - v6 <= 600000);
  const ended = after.find((e) => /^ui: toast ended: /.test(e.text));
  if (ended || !after.some((e) => e.text === 'ui: toast kept: 1 neues Bild (not "Diashow beendet")'))
    return `V6: leaving the viewer did not keep the library's news (${ended ? ended.text : 'no "ui: toast kept" line'})`;
  return { news: v6 - news.t };
}
function liveChecks4(log) {
  const c = copied('Neu.jpg');
  const made = log.find((e) => e.t >= c.t && /^ui: thumbs: "Neu\.jpg" \d+ x \d+ made in/.test(e.text));
  const shown = log.find((e) => e.t >= c.t && /^ui: view gallery tab=pictures .* thumbs=7\/7/.test(e.text));
  if (!made || !shown || shown.t - c.t > 5000000)
    return `"${c.name}", copied in at ${(c.t / 1e6).toFixed(2)} s, did not show with its thumbnail within 5 s (${shown ? `after ${((shown.t - c.t) / 1e6).toFixed(2)} s` : 'never'})`;
  return { made: made.t - c.t, shown: shown.t - c.t };
}
function holdChecks(log) {
  const held = log.find((e) => /^ui: pictures: held \(a video starts\): \d+ decodes? stopped/.test(e.text));
  const rel = held && log.find((e) => e.t >= held.t && /^ui: pictures: released \(the video ended\)$/.test(e.text));
  if (!held || !rel) return 'the video did not hold the pictures (or never released them)';
  const busy = log.find((e) => e.t > held.t && e.t < rel.t &&
    (/^ui: (thumbs|viewer): start /.test(e.text) || / (made|decoded) in \d+ ms$/.test(e.text) || /^image: .* in \d+ ms/.test(e.text)));
  if (busy) return `a picture decoded while the video played: "${busy.text}"`;
  const stopped = log.find((e) => e.t >= held.t && e.t < rel.t && /^ui: thumbs: "Testchart klein\.jpg" stopped \(a video plays\) after \d+ ms$/.test(e.text));
  if (!stopped) return 'the thumbnail running when the video started was not stopped';
  const opened = log.find((e) => e.t >= held.t && /^ui: screen gallery -> player /.test(e.text));
  const again = log.find((e) => e.t > rel.t && e.text === 'ui: thumbs: start "Testchart klein.jpg"');
  if (!again) return 'the stopped thumbnail was not started again after the video';
  return { held: held.text.replace('ui: pictures: ', ''), video: rel.t - held.t, opened: !!opened };
}
let pics4;
{
  let why;
  try { why = viewerChecks(log4); } catch (e) { why = e.message; }
  if (typeof why === 'string') fail(TOKEN, `run 4: ${why}`);
  const live4 = liveChecks4(log4), hold4 = holdChecks(log4), toast4 = toastChecks4(log4);
  if (typeof live4 === 'string') fail(TOKEN, `run 4: ${live4}`);
  if (typeof hold4 === 'string') fail(TOKEN, `run 4: ${hold4}`);
  if (typeof toast4 === 'string') fail(TOKEN, `run 4: ${toast4}`);
  pics4 = { viewer: why, live: live4, hold: hold4, toast: toast4 };
}
if (!screenMoves(log4).some((m) => m.to === 'viewer')) fail(TOKEN, 'run 4 never reached the viewer');
if (!log4.some((e) => e.text === "ui: quit (the user's choice)")) fail(TOKEN, 'run 4 did not end through the quit dialog');
const s4 = soundChecks('run 4', log4, presses4, path.join(OUT, 'nav4.wav'));
for (const [tag, lg] of [['run 1', log1], ['run 3', log3], ['run 4', log4]]) {
  const g = lg.find((e) => /^image: GUARD/.test(e.text));
  if (g) fail(TOKEN, `${tag}: a picture decoded on the UI thread: ${g.text}`);
}

// ---- negative controls ----------------------------------------------------------------------------------------------------
let caught = 0;
{
  const drop = s1.playing.findIndex((s) => s.name === 'select');
  const less = s1.playing.filter((_, i) => i !== drop);
  if (findSounds(s1.wav, less, s1.T0).why) caught++;
  else fail(TOKEN, 'negative control: a missing sound line went unnoticed');
}
{
  const f = s1.res.found.find((x) => x.name === 'toggle'), cut = { ...s1.wav, L: Float32Array.from(s1.wav.L), R: Float32Array.from(s1.wav.R) };
  const at = Math.round((f.t - s1.T0) * RATE / 1e6) + Math.round(f.lag * RATE / 1e3);
  for (let k = 0; k < REF.toggle.n; k++) { cut.L[at + k] = 0; cut.R[at + k] = 0; }
  if (findSounds(cut, s1.playing, s1.T0).why) caught++;
  else fail(TOKEN, 'negative control: a sound cut out of the recording went unnoticed');
}
if (pressesAnswered([...presses, { t: presses[presses.length - 1].t + 700000, key: 'down', line: 'press down (planted)' }], s1.sounds)) caught++;
else fail(TOKEN, 'negative control: a press without a sound went unnoticed');
if (persisted(restart(path.join(OUT, 'fresh'), 'fresh'))) caught++;
else fail(TOKEN, 'negative control: a restart without the saved settings passed');
if (typeof liveChecks(log3.filter((e) => !/^ui: view home .* gallery=4\//.test(e.text))) === 'string') caught++;
else fail(TOKEN, 'negative control: a put file that never showed up on home passed');
{
  // the end of Interlude going to the wrong title
  const bad = log3.map((e) => (e.text === 'ui: music: play 4/6 "Neonregen" (the end of the title)' ? { ...e, text: 'ui: music: play 5/6 "Kilometer" (the end of the title)' } : e));
  let why;
  try { why = musicChecks(bad); } catch (e) { why = e.message; }
  if (/E4/.test(why)) caught++;
  else fail(TOKEN, `negative control: the end of a title going to the wrong one passed (${why || 'no failure'})`);
}
{
  // a shuffled order playing a title twice: the third R1's title made the second's
  const e7 = tagged('E7');
  const e7plays = log3.filter((e) => /^ui: music: play \d\/6 ".*" \(R1\)$/.test(e.text) && e.t >= e7[0].t && e.t <= e7[4].t + 900000);
  const t2 = e7plays.length >= 3 ? /"(.*)"/.exec(e7plays[1].text)[1] : '';
  const bad = log3.map((e) => (e === e7plays[2] ? { ...e, text: e.text.replace(/"(.*)"/, `"${t2}"`) } : e));
  let why;
  try { why = musicChecks(bad); } catch (e) { why = e.message; }
  if (e7plays.length >= 3 && /E7/.test(why)) caught++;
  else fail(TOKEN, `negative control: a shuffled order playing a title twice passed (${why || 'no failure'})`);
}

// leaf 2.7
{
  const swap = (from, to) => log4.map((e) => (from.test(e.text) ? { ...e, text: e.text.replace(from, to) } : e));
  const planted = [
    ['a viewer that went to the wrong neighbour', () => viewerChecks(swap(/^ui: viewer: 4\/5 "Skizze\.bmp" \(next\)$/, 'ui: viewer: 5/5 "Testchart 64 MP.jpg" (next)')), /V2/],
    ['a slideshow that did not advance', () => viewerChecks(log4.filter((e) => !/^ui: viewer: slideshow: crossfade/.test(e.text))), /S1/],
    ['BACK landing on another picture', () => viewerChecks(log4.map((e) => (/^ui: view gallery .*focus="Diagramm\.png"/.test(e.text) ? { ...e, text: e.text.replace('focus="Diagramm.png"', 'focus="Costa Rica.jpg"') } : e))), /V6/],
    ['the viewer ending the library\'s news', () => toastChecks4(swap(/^ui: toast kept: 1 neues Bild \(not "Diashow beendet"\)$/, 'ui: toast ended: 1 neues Bild')), /V6/],
    ['a copied picture that never got its thumbnail', () => liveChecks4(log4.filter((e) => !/thumbs=7\/7/.test(e.text))), /did not show/],
    ['a decode while the video played', () => {
      const held = log4.find((e) => /^ui: pictures: held \(a video starts\)/.test(e.text));
      return holdChecks([...log4, { t: held.t + 1000, text: 'ui: viewer: start fit "Costa Rica.jpg"' }].sort((a, b) => a.t - b.t));
    }, /decoded while/],
  ];
  for (const [what, run, re] of planted) {
    let why;
    try { why = run(); } catch (e) { why = e.message; }
    if (typeof why === 'string' && re.test(why)) caught++;
    else fail(TOKEN, `negative control: ${what} passed (${typeof why === 'string' ? why : 'no failure'})`);
  }
}

const lags = [...s1.res.found, ...s3.res.found, ...s4.res.found].map((f) => f.lag), gains = [...s1.res.found, ...s3.res.found, ...s4.res.found].map((f) => f.gain);
console.log(`screens reached: ${[...reached].join(', ')}; back with BACK: ${backs.join(', ')}`);
console.log(`presses: ${presses.length} + ${presses3.length} + ${presses4.length}, each answered by its sound; sounds: ${s1.sounds.length} + ${s3.sounds.length} + ${s4.sounds.length} logged, ` +
            `${s1.playing.length} + ${s3.playing.length} + ${s4.playing.length} found in the recordings (lag ${Math.min(...lags).toFixed(1)} .. ${Math.max(...lags).toFixed(1)} ms, ` +
            `gain ${Math.min(...gains).toFixed(3)} .. ${Math.max(...gains).toFixed(3)}, left ${(100 * s1.res.left).toFixed(3)} / ${(100 * s3.res.left).toFixed(3)} / ${(100 * s4.res.left).toFixed(3)} % of the energy)`);
console.log(`settings.cfg: ${cfg.trim().split('\n').filter((l) => !l.startsWith('#')).join(' ')}; restart: ${r2.loaded.replace('ui: ', '')}`);
console.log(`library: a file put in showed up on home after ${(live.home / 1e6).toFixed(2)} s (the note after ${(live.note / 1e6).toFixed(2)} s), ` +
            `in the gallery after ${(live.gallery / 1e6).toFixed(2)} s; music: next, previous, the end, shuffle (every title once), repeat all / one, ` +
            `the queue's end, on behind the gallery and home, stopped by a video`);
console.log(`pictures: the viewer from the gallery and BACK to "${pics4.viewer.shown}", the neighbours, the first picture's end, ` +
            `the slideshow on by itself after ${(pics4.viewer.xf / 1e6).toFixed(2)} s and stopped by a key; BACK kept the library's news (up ` +
            `${(pics4.toast.news / 1e6).toFixed(2)} s) and ended only the viewer's own toast; a picture copied in showed with its thumbnail ` +
            `after ${(pics4.live.shown / 1e6).toFixed(2)} s; the video: ${pics4.hold.held}, no decode while it played (${(pics4.hold.video / 1e6).toFixed(1)} s); no decode on the UI thread`);
console.log(`${TOKEN} OK (${caught} negative controls caught)`);
