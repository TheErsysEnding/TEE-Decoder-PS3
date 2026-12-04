// perf.mjs - G3 of leaf 1.7 and leaf 2.4: perf_ui (the app's loop with the draw timed) runs scripts/perf.txt, which
// holds every screen - start, home, browser, player (with the display and the statistics), settings, info, the quit
// dialog; V0.0.2: the gallery's tabs (videos, music, pictures), its folder of 500 clips, the music player, home with
// the music's mini bar - for more than 600 frames. Every screen's median time to build its draw list must be under
// 1 ms, and no frame (screen changes included) may have more than 2000 quads or drop any. The library is the
// fixture's (MP_SIM_LIBRARY, the test double fake_library.c).
// Leaf 2.7: a second run, scripts/perf-pics.txt on the fixture's hdd-perf: the Bilder tab in a folder of 500 pictures
// (scrolled 30 rows down and back while the thumbnails come) and the picture viewer, fitted and zoomed, under the same
// rules; and its pictures' figures (the PICS line): the thumbnails' textures at once never more than their bound (most
// at once logged), and no picture decode tried on the UI thread (the module's guard counts 0).
// Negative controls: the verdict must refuse planted results (a screen at 1.2 ms, a frame of 2100 quads, a screen with
// too few frames, a missing screen, the gallery of 500 at 1.1 ms, the gallery of 500 missing; leaf 2.7: the 500
// pictures at 1.1 ms, the viewer missing, the thumbnails' textures over their bound, a decode on the UI thread).
// Verdict: "UI PERF OK" (exit 0), else "UI PERF FAILED: <why>".
import { spawnSync } from 'node:child_process';
import fs from 'node:fs';
import path from 'node:path';
import { BUILD, FIXTURE, HERE, LIBRARY, LIBRARY_INFO, VOLUMES, fail } from './lib.mjs';

const TOKEN = 'UI PERF';
const BIN = path.join(BUILD, 'perf', 'perf_ui'), OUT = path.join(BUILD, 'perf-run');
const SCREENS = ['start', 'home', 'browser', 'player', 'settings', 'info', 'dialog',
                 'gallery-videos', 'gallery-500', 'gallery-music', 'gallery-pictures', 'music', 'home-music',
                 'gallery-500-pictures', 'viewer', 'viewer-zoom'];
if (!fs.existsSync(BIN)) fail(TOKEN, `no ${BIN}`);
fs.rmSync(OUT, { recursive: true, force: true });
fs.mkdirSync(OUT, { recursive: true });

// one run of perf_ui: its PERF rows and its PICS figures
function perfRun(tag, script, volumes) {
  const env = { ...process.env, MP_SIM_SCRIPT: path.join(HERE, 'scripts', script), MP_SIM_DATA: path.join(OUT, `data-${tag}`),
                MP_SIM_SHOT_DIR: OUT, MP_SIM_VOLUMES: volumes, MP_SIM_DISPLAY: '1920x1080', FAKE_PLAYER_STATIC: '1', MP_SIM_LIMIT_S: '300',
                MP_SIM_LIBRARY: LIBRARY, FAKE_LIBRARY_INFO: LIBRARY_INFO };
  delete env.FAKE_LIBRARY_LATE;
  delete env.MP_SIM_REALTIME;
  delete env.MP_SIM_WAV;
  delete env.TEE_IMAGE_DELAY;
  const r = spawnSync(BIN, [], { env, encoding: 'utf8', maxBuffer: 64 << 20, timeout: 600000 });
  fs.writeFileSync(path.join(OUT, `log-${tag}.txt`), r.stderr || '');
  if (r.status !== 0) fail(TOKEN, `perf_ui (${script}) ended with ${r.status} / ${r.signal}`);
  const out = (r.stdout || '').split('\n');
  const rows = out.filter((l) => l.startsWith('PERF ')).map((l) => {
    const [, name, n, med, p95, max, quads, dropped, ...fill] = l.split(' ');
    return { name, n: +n, med: +med, p95: +p95, max: +max, quads: +quads, dropped: +dropped, fill: fill.map(Number) };
  });
  const p = (out.find((l) => l.startsWith('PICS ')) || '').split(' ').slice(1).map(Number);
  const pics = p.length === 11 ? { thumbMax: p[0], thumbCap: p[1], viewMax: p[2], viewKB: p[3], bothMax: p[4], made: p[5], cached: p[6],
                                   failed: p[7], viewDecodes: p[8], uploadUs: p[9], guard: p[10] } : null;
  return { rows, pics };
}
const run1 = perfRun('screens', 'perf.txt', VOLUMES);
const run2 = perfRun('pictures', 'perf-pics.txt', `${FIXTURE}/usb1=USB 1:usb;${FIXTURE}/hdd-perf=:hdd`);
// (the second run's screens that the first measured too - start, home - under names of their own: "home@pictures")
const rows = [...run1.rows, ...run2.rows.map((x) => (run1.rows.some((y) => y.name === x.name) ? { ...x, name: `${x.name}@pictures` } : x))];
const picsAll = [run1.pics, run2.pics];

function picsVerdict(list) {
  for (const p of list) {
    if (!p) return 'perf_ui gave no PICS line';
    if (p.guard !== 0) return `${p.guard} picture decode(s) tried on the UI thread`;
    if (!(p.thumbMax <= p.thumbCap)) return `${p.thumbMax} thumbnail textures at once (their bound: ${p.thumbCap})`;
  }
  return '';
}

function verdict(rows) {
  for (const s of SCREENS) {
    const x = rows.find((q) => q.name === s);
    if (!x) return `the screen ${s} was not measured`;
    if (x.n < 600) return `${s}: only ${x.n} frames measured`;
    if (!(x.med < 1000)) return `${s}: the draw list takes ${x.med.toFixed(1)} us (median of ${x.n} frames)`;
  }
  for (const x of rows) {
    if (x.quads > 2000) return `${x.name}: a frame of ${x.quads} quads`;
    if (x.dropped) return `${x.name}: ${x.dropped} quads dropped`;
  }
  return '';
}
const why = verdict(rows);
console.log('screen             frames  median us   p95 us   max us  max quads   shaded Mpx (fill shape rgba a8 sdf yuv)');
for (const x of rows) console.log(`${x.name.padEnd(18)} ${String(x.n).padStart(6)} ${x.med.toFixed(1).padStart(10)} ${x.p95.toFixed(1).padStart(8)} ${x.max.toFixed(1).padStart(8)} ${String(x.quads).padStart(10)}   ${x.n > 300 ? x.fill.map((f) => f.toFixed(2)).join(' ') : '-'}`);
if (why) fail(TOKEN, why);
{
  const p = run2.pics;
  const pw = picsVerdict(picsAll);
  if (pw) fail(TOKEN, pw);
  if (!(p.made + p.cached >= 150)) fail(TOKEN, `the 500 pictures' run made only ${p.made + p.cached} thumbnails (scrolled 30 rows: 150 and more)`);
  console.log(`pictures: thumbnail textures at once at most ${p.thumbMax} (bound ${p.thumbCap}), the viewer's ${p.viewMax} (${p.viewKB} KB), both ${p.bothMax}; ` +
              `thumbnails ${p.made} made, ${p.cached} from the cache, ${p.failed} failed; ${p.viewDecodes} viewer decodes; the longest frame's texture making ${p.uploadUs} us on the app's clock (perf_ui's virtual clock stands still within a frame: see RPCS3's figure); ` +
              `decodes on the UI thread: ${run1.pics.guard} + ${p.guard}`);
}

let caught = 0;
const planted = [
  rows.map((x) => (x.name === 'browser' ? { ...x, med: 1200 } : x)),
  rows.map((x) => (x.name === 'info' ? { ...x, quads: 2100 } : x)),
  rows.map((x) => (x.name === 'settings' ? { ...x, n: 599 } : x)),
  rows.filter((x) => x.name !== 'player'),
  rows.map((x) => (x.name === 'gallery-500' ? { ...x, med: 1100 } : x)),
  rows.filter((x) => x.name !== 'gallery-500'),
  rows.map((x) => (x.name === 'gallery-500-pictures' ? { ...x, med: 1100 } : x)),
  rows.filter((x) => x.name !== 'viewer'),
];
for (const p of planted) if (verdict(p)) caught++; else fail(TOKEN, 'a negative control passed');
for (const p of [[run1.pics, { ...run2.pics, thumbMax: run2.pics.thumbCap + 1 }], [{ ...run1.pics, guard: 1 }, run2.pics]])
  if (picsVerdict(p)) caught++; else fail(TOKEN, 'a negative control of the pictures passed');
const worst = rows.filter((x) => SCREENS.includes(x.name)).reduce((a, b) => (b.med > a.med ? b : a));
const most = rows.reduce((a, b) => (b.quads > a.quads ? b : a));
console.log(`${TOKEN} OK (every screen's median under 1 ms - the slowest ${worst.name} ${worst.med.toFixed(1)} us; at most ${most.quads} quads (${most.name}); ${caught} negative controls caught)`);
