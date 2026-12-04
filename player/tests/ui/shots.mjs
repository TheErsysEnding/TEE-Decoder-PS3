// shots.mjs - G1 of leaves 1.7 and 2.4: the simulator's scripted sessions take a screenshot of every screen and state
// at 1920 x 1080 and at 1280 x 720; each must be a real picture of what the log says the UI showed then. Four runs at
// once on the real clock (each at both sizes): scripts/shots.txt (V0.0.1's screens: start, home, browser, player,
// settings, info, the dialog, the toasts), scripts/shots2.txt (V0.0.2: home's gallery card and the note for new files
// - two videos and a title appear while it runs (FAKE_LIBRARY_LATE) -, the gallery's three tabs with folders, new
// marks and the folder of 500 clips, the music player playing / paused / with shuffle and repeat, the mini bar on the
// gallery and home, a picture in the viewer with the mini bar (leaf 2.7), a video that stops the music, a title that
// cannot be played), scripts/shots3.txt (English), scripts/shots-empty.txt (an empty library: the empty states). Then
// (leaf 2.7) two runs at once of scripts/shots-pics.txt, in German and in English, on the fixture's library of every
// kind of picture (hdd-pics): the Bilder tab with its thumbnails (landscape, portrait, EXIF-turned, PNG with
// transparency, GIF, BMP, the cards of a broken file, of a text named .jpg, of a picture too large), the viewer
// fitted (landscape, portrait), zoomed with its map, with the info panel, loading (the 64-megapixel chart decodes for
// 4 s: TEE_IMAGE_DELAY), refusing a picture with the reason, in the slideshow, and the gallery after BACK. Then (the
// driver's review of leaf 2.7) a test playlist with VIEW entries (scripts/shots-view.txt, src/ui/ui_test.c) on the
// fixture's hdd-view: the viewer opened on a white picture with its folder as the list, the same in the slideshow, a
// VIEW of a file that is not there (it fails with its reason, the playlist goes on), the photo with keys; its log is
// checked line by line (the list, the lines every second, the result lines with the decode times and the textures).
// Per shot:
//   - the log's line "ui: shot <file> of <view>" names the screen and its state; it must match the shot's expectation
//     below (the screen, the focused item, the probe's verdict, the player's state, the library's counts, the music's
//     title and modes ...); some shots also need a log line between the shot before and this one (the music stopped
//     by a video);
//   - the picture is not blank (luma spread and edges), has the canvas's size, and where a screen has a focus the
//     focus is visible (pixels of the accent gradient: the ring, the row's bar, the dialog's button); the player's
//     shots show a moving picture (spread in the middle); a toast is on screen (an error's amber, a note's teal) and
//     in the log within 4 s before the shot; the music's mini bar is there (or not) at the bottom left;
//   - the 1280 x 720 shot is the 1920 x 1080 one scaled (the same layout: correlation of the luma >= 0.97);
//   - leaf 2.7, the pictures' shots: each card of the Bilder tab shows its thumbnail (a picture's many colours where
//     the placeholder's sign on a tint has few) or, for a file that cannot be shown, the warning sign on a dark card;
//     the viewer's picture where it belongs (dark bars beside a fitted landscape / portrait picture, the display
//     covered when zoomed, with the map's accent frame), the info panel's accent mark, the warning sign of a refused
//     picture, the placeholder's picture while loading, the slideshow's accent line at the bottom without the chrome;
//   - the viewer's text is legible over any picture: beside the text on its rows - the name, the place and the clock
//     at the top, the hints (or the music's mini bar) at the bottom - the scrim lets at most 32 % of the picture's
//     light through (the brightest pixel there at most 0.32 x 255: on a white picture white text 7.9:1, UI_TEXT2
//     ~4:1, measured on the white picture of the VIEW run); a toast the viewer raised is gone once it has gone (the
//     gallery after BACK from a running slideshow: no toast on screen, "ui: toast ended" in the log).
// Negative controls the checks must catch: a blank picture, a view that is not the expected one, a shot without focus
// checked for focus, a 720p shot of another screen, a shot without the toast checked for the toast (an error's, a
// note's), a shot without the mini bar checked for it and one with it checked for its absence; leaf 2.7: the video
// tiles checked as thumbnails, a portrait picture checked as a fitted landscape one, a fitted picture checked as
// zoomed, as refused and as the slideshow, a viewer without the info panel checked for it; the review's: the white
// picture without its scrims (the slideshow's shot) and under the earlier linear scrims (0.62 -> 0 over 248 units at
// the top, 0 -> 0.70 over 280 at the bottom, painted on that shot) checked for legibility, a shot with the slideshow's
// toast checked as one without, and the VIEW run's log with the missing file's entry not failing, with the entries
// after it gone and with the picture outside the folder in the list.
// Verdict: "UI SHOTS OK" (exit 0), else "UI SHOTS FAILED: <why>".
import fs from 'node:fs';
import path from 'node:path';
import { BUILD, FIXTURE, HERE, ROOT, SIM, fail, parseLog, readPng, runSims, writePng } from './lib.mjs';

const TOKEN = 'UI SHOTS';
const OUT = path.join(BUILD, 'shots');
const PICS_ENV = { MP_SIM_VOLUMES: `${FIXTURE}/usb1=USB 1:usb;${FIXTURE}/hdd-pics=:hdd`, TEE_IMAGE_DELAY: '4000:Testchart' };
const RUNS = {
  v1: { script: 'shots.txt', env: { FAKE_PLAYER_FAIL: 'Konzert:1200' } },
  v2: { script: 'shots2.txt', env: {}, late: true },
  en: { script: 'shots3.txt', env: {}, settings: 'language=en' },
  empty: { script: 'shots-empty.txt', env: { MP_SIM_VOLUMES: `${FIXTURE}/usb1=USB 1:usb;${FIXTURE}/hdd-empty=:hdd` } },
  // leaf 2.7 (a second batch: their decodes would slow the first's runs on the real clock)
  pics: { script: 'shots-pics.txt', batch: 2, env: PICS_ENV },
  'pics-en': { script: 'shots-pics.txt', batch: 2, env: PICS_ENV, settings: 'language=en' },
  // the review's: a test playlist (a third batch)
  view: { playlist: 'shots-view.txt', batch: 3, env: { MP_SIM_VOLUMES: `${FIXTURE}/hdd-view=:hdd` } },
};
const ver = (file, name) => (new RegExp(`#define ${name} "([^"]+)"`).exec(fs.readFileSync(path.join(ROOT, file), 'utf8')) || [])[1];
const VP9 = ver('vp9/baustein/tee_vp9/tee_vp9.h', 'TEE_VP9_VERSION'), HEVC = ver('hevc/baustein/tee_hevc/tee_hevc.h', 'TEE_HEVC_VERSION');
const esc = (s) => s.replace(/[.*+?^${}()|[\]\\]/g, '\\$&');

// name -> { run, view: the view it must show, focus: visible, picture: the player's moving picture, toast: [kind,
// text] in the 4 s before, minibar: true / false (there / not there), log: a line (or lines) between the shot before
// and this; leaf 2.7: file: the script's name of the shot when the table's differs (the English run of the same
// script, the playlist's test-NNN.png), cards: a letter a card of the grid (T its thumbnail, B the warning of a file
// that cannot be shown, - a folder: not looked at), pic: the viewer's look (landscape, portrait, zoom, info, refused,
// loading, slideshow), scrim: the viewer's text over its scrims (legible over any picture), notoast: no toast on screen,
// plain: a picture of one colour (the white one: its few colours are no sign of a blank shot - its spread and edges are) }
const S = (run, view, o = {}) => ({ run, view, ...o });
// the pictures' shots, the same in both languages (their texts aside; { de, en }: a text of each)
const PICS = {
  '50-pics-thumbs.png': [/^gallery tab=pictures folder="" focus="Costa Rica\.jpg" \(1\/10\) picture JPEG 4000x3000 thumb thumbs=10\/10$/, { focus: true, cards: 'TTTBBTTTTB' }],
  '51-pics-broken.png': [/^gallery tab=pictures folder="" focus="Kaputt\.jpg" \(4\/10\) picture JPEG 640x480 broken "Bild ist beschädigt" thumbs=10\/10$/, { focus: true, cards: 'TTTBBTTTTB' }],
  '52-viewer-landscape.png': [/^viewer "Costa Rica\.jpg" \(1\/10\) shown JPEG 4000x3000 zoom=\d+%$/, { pic: 'landscape', scrim: true }],
  '53-viewer-info.png': [/^viewer "Costa Rica\.jpg" \(1\/10\) shown JPEG 4000x3000 zoom=\d+% info$/, { pic: 'info', scrim: true }],
  '54-viewer-zoom.png': [/^viewer "Costa Rica\.jpg" \(1\/10\) shown JPEG 4000x3000 zoom=\d+% at 0\.57,0\.60 sharp$/, { pic: 'zoom', scrim: true }],
  '55-viewer-portrait.png': [/^viewer "Hochformat\.jpg" \(3\/10\) shown JPEG 3000x4000 zoom=\d+%$/, { pic: 'portrait', scrim: true }],
  '56-viewer-slideshow.png': [/^viewer "Hochformat\.jpg" \(3\/10\) shown JPEG 3000x4000 zoom=\d+% slideshow$/, { pic: 'slideshow', toast: ['note', { de: 'Diashow läuft', en: 'Slideshow running' }] }],
  // (the slideshow's toast ends with the viewer - BACK from the running slideshow)
  '57-pics-back.png': [/^gallery tab=pictures folder="" focus="Hochformat\.jpg" \(3\/10\) picture JPEG 3000x4000 thumb thumbs=10\/10$/,
    { focus: true, cards: 'TTTBBTTTTB', notoast: true, log: [/^ui: screen viewer -> gallery \(back\)$/, { de: /^ui: toast ended: Diashow läuft$/, en: /^ui: toast ended: Slideshow running$/ }] }],
  '58-viewer-loading.png': [/^viewer "Testchart 64 MP\.jpg" \(8\/10\) placeholder$/, { pic: 'loading', scrim: true }],
  '59-viewer-refused.png': [/^viewer "Zu groß\.jpg" \(10\/10\) refused "Bild zu groß \(9000 x 9000; höchstens 8000 x 8000\)"$/, { pic: 'refused', scrim: true }],
};
const picShots = (run, lang) => Object.fromEntries(Object.entries(PICS).map(([name, [view, o]]) => {
  const w = { ...o };
  if (w.toast) w.toast = [w.toast[0], w.toast[1][lang]];
  if (w.log) w.log = w.log.map((x) => (x instanceof RegExp ? x : x[lang]));
  return [lang === 'de' ? name : name.replace('.png', '-en.png'), S(run, view, { ...w, file: name })];
}));
const SHOTS = {
  '01-start.png': S('v1', /^start (intro|title)$/),
  '02-home.png': S('v1', /^home focus="Galerie" \(1\/5, 2 volumes\) gallery=516\/15\/12 new=0$/, { focus: true }),
  '03-browser-root.png': S('v1', /^browser path=\/dev_usb000 focus="Filme" \(1\/6\) folder$/, { focus: true }),
  '04-browser-playable.png': S('v1', /^browser path=\/dev_usb000\/Filme focus="Elden Ring – 1440p60\.webm" \(3\/13\) playable WebM VP9$/, { focus: true }),
  '05-browser-unplayable.png': S('v1', /^browser path=\/dev_usb000\/Filme focus="Urlaub 2019 \(H\.264\)\.mp4" \(11\/13\) not playable: H\.264 wird noch nicht unterstützt$/, { focus: true }),
  '06-toast.png': S('v1', /^browser path=\/dev_usb000\/Filme focus="Urlaub 2019 \(H\.264\)\.mp4" \(11\/13\) not playable/, { focus: true, toast: ['error', 'H.264 wird noch nicht unterstützt'] }),
  '07-browser-nosound.png': S('v1', /^browser path=\/dev_usb000\/Filme focus="Kinoabend \(AC-3\)\.mkv" \(5\/13\) playable Matroska HEVC note: Ton: AC-3 wird noch nicht unterstützt$/, { focus: true }),
  '08-browser-folder.png': S('v1', /^browser path=\/dev_usb000 focus="Musik" \(2\/6\) folder$/, { focus: true }),
  '09-browser-empty.png': S('v1', /^browser path=\/dev_usb000\/Musik empty$/),
  '10-player-playing.png': S('v1', /^player file="Elden Ring – 1440p60" playing osd=on stats=off picture$/, { picture: true }),
  '11-player-paused.png': S('v1', /^player file="Elden Ring – 1440p60" paused osd=on stats=off picture$/, { picture: true }),
  '12-player-stats.png': S('v1', /^player file="Elden Ring – 1440p60" paused osd=on stats=on picture$/, { picture: true }),
  '13-player-seeking.png': S('v1', /^player file="Elden Ring – 1440p60" playing osd=on stats=on seek=0:15 picture$/, { picture: true }),
  '14-player-end.png': S('v1', /^player file="Elden Ring – 1440p60" ended osd=on stats=on picture$/, { picture: true }),
  '15-settings.png': S('v1', /^settings focus="Töne der Oberfläche" sounds=1 volume=60 stats=0 all_files=0 language=de$/, { focus: true }),
  '16-info.png': S('v1', new RegExp(`^info focus=app vp9=${esc(VP9)} hevc=${esc(HEVC)}$`), { focus: true }),
  '17-dialog.png': S('v1', /^dialog quit focus=yes over home$/, { focus: true }),
  '18-settings-en.png': S('v1', /^settings focus="Language" sounds=1 volume=60 stats=0 all_files=0 language=en$/, { focus: true }),
  '19-home-en.png': S('v1', /^home focus="Settings" \(4\/5, 2 volumes\) gallery=516\/15\/12 new=0$/, { focus: true }),
  '20-browser-en.png': S('v1', /^browser path=\/dev_usb000\/Filme focus="Urlaub 2019 \(H\.264\)\.mp4" \(11\/13\) not playable/, { focus: true }),
  '21-player-error.png': S('v1', /^browser path=\/dev_usb000\/Filme focus="Konzert im Park \(HEVC\)\.mkv" \(6\/13\) playable Matroska HEVC$/, { focus: true, toast: ['error', 'Playback stopped – read error'] }),
  // V0.0.2
  '22-home-gallery.png': S('v2', /^home focus="Galerie" \(1\/5, 2 volumes\) gallery=514\/14\/12 new=0$/, { focus: true, minibar: false }),
  '23-home-news.png': S('v2', /^home focus="Galerie" \(1\/5, 2 volumes\) gallery=516\/14\/12 new=2$/, { focus: true, toast: ['news', '2 neue Videos'] }),
  '24-gallery-videos.png': S('v2', /^gallery tab=videos folder="" focus="Serien" \(1\/13\) folder 4 files$/, { focus: true }),
  '25-gallery-new.png': S('v2', /^gallery tab=videos folder="" focus="Neu im Dezember\.mp4" \(10\/13\) playable new MP4 VP9$/, { focus: true }),
  '26-gallery-long.png': S('v2', /^gallery tab=videos folder="Viele Clips" focus="Clip 041\.mp4" \(41\/500\) playable MP4 VP9$/, { focus: true }),
  '27-gallery-folder.png': S('v2', /^gallery tab=videos folder="Serien\/Staffel 1" focus="Folge 1\.mkv" \(1\/3\) playable Matroska HEVC$/, { focus: true }),
  '28-gallery-music.png': S('v2', /^gallery tab=music folder="" focus="Neuer Morgen\.opus" \(4\/4\) playable new Ogg Opus$/, { focus: true }),
  '29-gallery-album.png': S('v2', /^gallery tab=music folder="Nachtfahrt" focus="01 Lichter der Stadt\.opus" \(1\/6\) playable Ogg Opus$/, { focus: true, minibar: false }),
  '30-music-playing.png': S('v2', /^music title="Lichter der Stadt" artist="Neon Wellen" playing pos=0:0\d shuffle=off repeat=off n=1\/6$/),
  '31-music-paused.png': S('v2', /^music title="Lichter der Stadt" artist="Neon Wellen" paused pos=0:0\d shuffle=off repeat=off n=1\/6$/),
  '32-music-modes.png': S('v2', /^music title="Lichter der Stadt" artist="Neon Wellen" playing pos=0:0\d shuffle=on repeat=one n=1\/6$/, { focus: true }),
  '33-gallery-minibar.png': S('v2', /^gallery tab=music folder="Nachtfahrt" focus="01 Lichter der Stadt\.opus" \(1\/6\) playable Ogg Opus music$/, { focus: true, minibar: true }),
  '34-gallery-pictures.png': S('v2', /^gallery tab=pictures folder="" focus="Screenshots" \(1\/6\) folder 2 files thumbs=4\/4 music$/, { focus: true, minibar: true, cards: '--TTTT' }),
  '35-viewer-music.png': S('v2', /^viewer "Familie\.png" \(1\/4\) shown PNG 1280x720 zoom=\d+% music$/, { minibar: true, scrim: true }),
  '36-home-minibar.png': S('v2', /^home focus="Galerie" \(1\/5, 2 volumes\) gallery=516\/15\/12 new=3 music="Lichter der Stadt"$/, { focus: true, minibar: true }),
  '37-home-minibar-focus.png': S('v2', /^home focus="minibar" \(1\/5, 2 volumes\) gallery=516\/15\/12 new=3 music="Lichter der Stadt"$/, { focus: true, minibar: true }),
  '38-player-from-gallery.png': S('v2', /^player file="Elden Ring – 1440p60" playing osd=on stats=off picture$/, { picture: true, log: /^ui: music: stopped \(a video starts\)$/ }),
  '39-gallery-after-video.png': S('v2', /^gallery tab=videos folder="" focus="Elden Ring – 1440p60\.webm" \(7\/13\) playable WebM VP9$/, { focus: true, minibar: false }),
  '40-music-unplayable.png': S('v2', /^gallery tab=music folder="Singles" focus="Alte Liebe\.mp3" \(1\/7\) not playable MP3 MP3$/, { focus: true, toast: ['error', 'MP3 wird noch nicht unterstützt'] }),
  '41-home-en.png': S('en', /^home focus="Gallery" \(1\/5, 2 volumes\) gallery=516\/15\/12 new=0$/, { focus: true }),
  '42-gallery-en.png': S('en', /^gallery tab=videos folder="" focus="Elden Ring – 1440p60\.webm" \(7\/13\) playable WebM VP9$/, { focus: true }),
  '43-music-en.png': S('en', /^music title="Neonregen" artist="Neon Wellen" playing pos=0:0\d shuffle=on repeat=off n=1\/6$/, { focus: true }),
  '44-viewer-en.png': S('en', /^viewer "Bildschirmfoto 1\.png" \(1\/2\) shown PNG 1280x720 zoom=\d+% music$/, { minibar: true, scrim: true }),
  '45-home-empty.png': S('empty', /^home focus="Galerie" \(1\/5, 2 volumes\) gallery=0\/0\/0 new=0$/, { focus: true }),
  '46-empty-videos.png': S('empty', /^gallery tab=videos folder="" empty$/),
  '47-empty-music.png': S('empty', /^gallery tab=music folder="" empty$/),
  '48-empty-pictures.png': S('empty', /^gallery tab=pictures folder="" empty$/),
  // leaf 2.7
  ...picShots('pics', 'de'),
  ...picShots('pics-en', 'en'),
  // the review's VIEW run (a test playlist: its shots are test-NNN.png; test-002, the white picture in the slideshow,
  // is the scrim check's negative control below)
  '60-view-white.png': S('view', /^viewer "02 Weiß\.png" \(2\/3\) shown PNG 2560x1440 zoom=\d+%$/, { file: 'test-001.png', scrim: true, plain: true }),
  '61-view-refused.png': S('view', /^viewer "03 Zu groß 9000x9000\.jpg" \(3\/3\) refused "Bild zu groß \(9000 x 9000; höchstens 8000 x 8000\)"$/, { file: 'test-003.png', pic: 'refused', scrim: true }),
  '62-view-zoom.png': S('view', /^viewer "01 Foto 12 MP\.jpg" \(1\/3\) shown JPEG 4000x3000 zoom=\d+% at 0\.50,0\.50 sharp$/, { file: 'test-004.png', pic: 'zoom', scrim: true }),
  '63-view-home.png': S('view', /^home focus="Galerie" \(1\/4, 1 volume\) gallery=0\/0\/4 new=0$/, { file: 'test-005.png', focus: true }),
};

// ---- picture measures -------------------------------------------------------------------------------------------------
function luma(img) {
  const n = img.w * img.h, L = new Float32Array(n);
  for (let i = 0; i < n; i++) L[i] = 0.2126 * img.px[3 * i] + 0.7152 * img.px[3 * i + 1] + 0.0722 * img.px[3 * i + 2];
  return L;
}
function spread(L, w, x0, y0, x1, y1) {
  let s = 0, s2 = 0, n = 0;
  for (let y = y0; y < y1; y++) for (let x = x0; x < x1; x++) { const v = L[y * w + x]; s += v; s2 += v * v; n++; }
  const m = s / n;
  return Math.sqrt(Math.max(0, s2 / n - m * m));
}
function edges(L, w, h) {
  let e = 0;
  for (let y = 0; y + 1 < h; y++) for (let x = 0; x + 1 < w; x++) {
    const i = y * w + x;
    if (Math.abs(L[i + 1] - L[i]) + Math.abs(L[i + w] - L[i]) > 24) e++;
  }
  return e / (w * h);
}
// distinct colours (5 bits a channel)
function colours(img) {
  const seen = new Uint8Array(32768);
  let n = 0;
  for (let i = 0; i < img.w * img.h; i++) {
    const k = (img.px[3 * i] >> 3) << 10 | (img.px[3 * i + 1] >> 3) << 5 | img.px[3 * i + 2] >> 3;
    if (!seen[k]) { seen[k] = 1; n++; }
  }
  return n;
}
// pixels on the accent gradient teal #2DD4BF -> violet #7C6CFF (within 30 of the segment)
function accentPixels(img, x0 = 0, y0 = 0, x1 = img.w, y1 = img.h) {
  const A = [45, 212, 191], D = [124 - 45, 108 - 212, 255 - 191], dd = D[0] ** 2 + D[1] ** 2 + D[2] ** 2;
  let n = 0;
  for (let y = y0; y < y1; y++) for (let x = x0; x < x1; x++) {
    const p = 3 * (y * img.w + x), v = [img.px[p] - A[0], img.px[p + 1] - A[1], img.px[p + 2] - A[2]];
    const t = Math.max(0, Math.min(1, (v[0] * D[0] + v[1] * D[1] + v[2] * D[2]) / dd));
    const d2 = (v[0] - t * D[0]) ** 2 + (v[1] - t * D[1]) ** 2 + (v[2] - t * D[2]) ** 2;
    if (d2 < 900) n++;
  }
  return n;
}
// the warning's amber #FBBF24 (within 40), a note's teal #2DD4BF (within 40)
function colourPixels(img, rgb, x0, y0, x1, y1) {
  let n = 0;
  for (let y = y0; y < y1; y++) for (let x = x0; x < x1; x++) {
    const p = 3 * (y * img.w + x);
    if ((img.px[p] - rgb[0]) ** 2 + (img.px[p + 1] - rgb[1]) ** 2 + (img.px[p + 2] - rgb[2]) ** 2 < 1600) n++;
  }
  return n;
}
const amberPixels = (img, x0, y0, x1, y1) => colourPixels(img, [251, 191, 36], x0, y0, x1, y1);
const tealPixels = (img, x0, y0, x1, y1) => colourPixels(img, [45, 212, 191], x0, y0, x1, y1);
// the 1920 x 1080 picture's luma scaled to w x h by area, then the correlation and mean difference with L2
function compareScaled(L1, w1, h1, L2, w2, h2) {
  const sx = w1 / w2, sy = h1 / h2, S = new Float32Array(w2 * h2);
  for (let y = 0; y < h2; y++) for (let x = 0; x < w2; x++) {
    let s = 0, a = 0;
    const fx0 = x * sx, fx1 = (x + 1) * sx, fy0 = y * sy, fy1 = (y + 1) * sy;
    for (let yy = Math.floor(fy0); yy < Math.ceil(fy1); yy++) for (let xx = Math.floor(fx0); xx < Math.ceil(fx1); xx++) {
      const wx = Math.min(xx + 1, fx1) - Math.max(xx, fx0), wy = Math.min(yy + 1, fy1) - Math.max(yy, fy0), k = wx * wy;
      if (k > 0) { s += L1[yy * w1 + xx] * k; a += k; }
    }
    S[y * w2 + x] = s / a;
  }
  // both a little blurred (3 x 3): text antialiased on two pixel grids differs in its finest detail only
  const blur = (A) => {
    const O = new Float32Array(w2 * h2);
    for (let y = 0; y < h2; y++) for (let x = 0; x < w2; x++) {
      let s = 0, c = 0;
      for (let dy = -1; dy <= 1; dy++) for (let dx = -1; dx <= 1; dx++) {
        const xx = x + dx, yy = y + dy;
        if (xx >= 0 && yy >= 0 && xx < w2 && yy < h2) { s += A[yy * w2 + xx]; c++; }
      }
      O[y * w2 + x] = s / c;
    }
    return O;
  };
  const B1 = blur(S), B2 = blur(L2);
  S.set(B1);
  L2 = B2;
  let ma = 0, mb = 0, n = w2 * h2;
  for (let i = 0; i < n; i++) { ma += S[i]; mb += L2[i]; }
  ma /= n; mb /= n;
  let c = 0, va = 0, vb = 0, mad = 0;
  for (let i = 0; i < n; i++) { const a = S[i] - ma, b = L2[i] - mb; c += a * b; va += a * a; vb += b * b; mad += Math.abs(S[i] - L2[i]); }
  return { corr: c / Math.sqrt(va * vb), mad: mad / n };
}

// ---- leaf 2.7: the pictures' measures ----------------------------------------------------------------------------------
// a region given in 1920 x 1080 units: its distinct colours (5 bits a channel), luma mean and spread, warm pixels (the
// warning's amber, also where it is drawn a little faded), pixels of the accent gradient
function regionStats(img, x0, y0, x1, y1) {
  const s = img.w / 1920, X0 = Math.round(x0 * s), Y0 = Math.round(y0 * s), X1 = Math.round(x1 * s), Y1 = Math.round(y1 * s);
  const seen = new Uint8Array(32768);
  let colours = 0, sum = 0, sum2 = 0, n = 0, warm = 0;
  for (let y = Y0; y < Y1; y++) for (let x = X0; x < X1; x++) {
    const p = 3 * (y * img.w + x), R = img.px[p], G = img.px[p + 1], B = img.px[p + 2];
    const k = (R >> 3) << 10 | (G >> 3) << 5 | B >> 3;
    if (!seen[k]) { seen[k] = 1; colours++; }
    const L = 0.2126 * R + 0.7152 * G + 0.0722 * B;
    sum += L; sum2 += L * L; n++;
    if (R > 150 && G > 100 && B < 90 && R - B > 110 && R >= G) warm++;
  }
  const mean = sum / n;
  return { colours, mean, spread: Math.sqrt(Math.max(0, sum2 / n - mean * mean)), warm, accent: accentPixels(img, X0, Y0, X1, Y1), n };
}
// the grid's cards (five a row from the safe area's left, 326.4 x 184 apart by 350.4 x 300, from y 316). A card's
// face without its middle (where the placeholder's sign or the warning sits): the placeholder is the file's tint, a
// gradient from top to bottom - each row one colour, its luma's spread along the row 0 -; a thumbnail varies along its
// rows (the fixture's flattest, three colour bars, 6.7). T: the thumbnail (the rows' spread >= 3); B: the warning on a
// dark card (rows even, dark, the warning's warm pixels in the middle); -: a folder, not looked at.
function cardFace(img, i) {
  const s = img.w / 1920, r = Math.floor(i / 5), c = i % 5, X = 96 + c * 350.4, Y = 316 + r * 300;
  const lum = (x, y) => { const p = 3 * (y * img.w + x); return 0.2126 * img.px[p] + 0.7152 * img.px[p + 1] + 0.0722 * img.px[p + 2]; };
  let tot = 0, rows = 0;
  for (let y = Math.round((Y + 24) * s); y < Math.round((Y + 160) * s); y++) {
    if (Math.abs(y / s - Y - 92) < 42) continue;
    let a = 0, a2 = 0, k = 0;
    for (let x = Math.round((X + 24) * s); x < Math.round((X + 230) * s); x++) { const v = lum(x, y); a += v; a2 += v * v; k++; }
    const m = a / k;
    tot += Math.sqrt(Math.max(0, a2 / k - m * m));
    rows++;
  }
  return { rowSpread: tot / rows, face: regionStats(img, X + 24, Y + 24, X + 302, Y + 160), middle: regionStats(img, X + 113, Y + 42, X + 213, Y + 142) };
}
function checkCards(img, cards) {
  const k2 = (img.w / 1920) ** 2;
  for (let i = 0; i < cards.length; i++) {
    const want = cards[i];
    if (want === '-') continue;
    const f = cardFace(img, i);
    if (want === 'T' && !(f.rowSpread >= 3)) return `card ${i + 1} shows no thumbnail (its rows' spread ${f.rowSpread.toFixed(2)}: the tint)`;
    if (want === 'B' && !(f.rowSpread < 1.5 && f.face.mean < 50 && f.middle.warm >= 100 * k2))
      return `card ${i + 1} shows no warning on a dark card (rows' spread ${f.rowSpread.toFixed(2)}, mean ${f.face.mean.toFixed(1)}, ${f.middle.warm} warm pixels)`;
  }
  return '';
}
// the viewer: where the picture is, what is over it
function checkViewer(img, pic) {
  const dark = (x0, x1) => { const st = regionStats(img, x0, 300, x1, 800); return st.mean < 25 && st.spread < 6 ? '' : `mean ${st.mean.toFixed(1)}, spread ${st.spread.toFixed(1)}`; };
  const content = (x0, x1) => { const st = regionStats(img, x0, 300, x1, 800); return st.spread > 12 ? '' : `spread ${st.spread.toFixed(1)}`; };
  let why;
  if (pic === 'landscape' || pic === 'info') {
    // 4:3 fitted: the picture 240 .. 1680, dark bars beside it (on the right the info panel, when it is open)
    if ((why = dark(20, 220)) || (pic === 'landscape' && (why = dark(1700, 1900)))) return `no dark bar beside the fitted landscape picture (${why})`;
    if ((why = content(260, 520)) || (pic === 'landscape' && (why = content(1400, 1660)))) return `no picture where the fitted landscape one belongs (${why})`;
  }
  if (pic === 'portrait' || pic === 'slideshow') {
    // 3:4 fitted: the picture 555 .. 1365
    if ((why = dark(120, 520)) || (why = dark(1400, 1800))) return `no dark bars beside the fitted portrait picture (${why})`;
    if ((why = content(600, 1320))) return `no picture where the fitted portrait one belongs (${why})`;
  }
  if (pic === 'info') {
    const st = regionStats(img, 1250, 196, 1340, 222);
    if (st.accent < 120 * (img.w / 1920) ** 2) return `no info panel (its accent mark: ${st.accent} pixels)`;
  }
  if (pic === 'zoom') {
    if (!(regionStats(img, 20, 300, 220, 800).spread > 8)) return 'the zoomed picture does not cover the display (a dark bar on the left)';
    const st = regionStats(img, 1500, 700, 1840, 960);
    if (st.accent < 150 * (img.w / 1920)) return `no map of the zoomed picture (its accent frame: ${st.accent} pixels)`;
  }
  if (pic === 'refused') {
    const st = regionStats(img, 860, 340, 1060, 540);
    if (st.warm < 400 * (img.w / 1920) ** 2) return `no warning sign of a refused picture (${st.warm} warm pixels)`;
  }
  if (pic === 'loading') {
    // the 64-megapixel chart's thumbnail stretched over its place (1080 x 1080 in the middle) while it decodes
    if ((why = content(500, 1420))) return `no placeholder picture while loading (${why})`;
  }
  if (pic === 'slideshow') {
    const line = regionStats(img, 0, 1074, 1920, 1080), chrome = regionStats(img, 96, 70, 540, 170);
    if (line.accent < 200 * (img.w / 1920)) return `no slideshow line at the bottom (${line.accent} accent pixels)`;
    if (chrome.spread > 4) return `the chrome shows in the slideshow (the name's place: spread ${chrome.spread.toFixed(1)})`;
  }
  return '';
}

// the viewer's text over its scrims (the driver's review): the brightest pixel beside the text on its rows - the scrim
// is even across the display, so what shows there shows behind the text: at the top x 1400 .. 1640 on the rows of the
// name, the place, the clock and the zoom chip's text (y 64 .. 166); at the bottom left of the hints on their rows (x
// 100 .. 700, y 968 .. 1026) or, with the music's mini bar, between it and the hints (x 800 .. 1080, y 944 .. 1016).
// At most 32 % of white gets through (a white picture under the plateau's 0.70 black: luma 76.5).
const SCRIM_MAX = 0.32 * 255;
const scrimZones = (music) => [['top', 1400, 64, 1640, 166], music ? ['bottom', 800, 944, 1080, 1016] : ['bottom', 100, 968, 700, 1026]];
function zoneLuma(img, x0, y0, x1, y1) {
  const s = img.w / 1920, v = [];
  for (let y = Math.round(y0 * s); y < Math.round(y1 * s); y++) for (let x = Math.round(x0 * s); x < Math.round(x1 * s); x++) {
    const p = 3 * (y * img.w + x);
    v.push(0.2126 * img.px[p] + 0.7152 * img.px[p + 1] + 0.0722 * img.px[p + 2]);
  }
  v.sort((a, b) => a - b);
  return { max: v[v.length - 1], median: v[v.length >> 1] };
}
function scrimCheck(img, music) {
  for (const [where, ...z] of scrimZones(music)) {
    const { max } = zoneLuma(img, ...z);
    if (max > SCRIM_MAX)
      return `the viewer's text at the ${where} is not legible over any picture (beside it on its rows a pixel of luma ${max.toFixed(0)}: more than 32 % of white gets through the scrim)`;
  }
  return '';
}
// WCAG's contrast of two sRGB colours
const lin = (c) => { const v = c / 255; return v <= 0.04045 ? v / 12.92 : ((v + 0.055) / 1.055) ** 2.4; };
const relL = ([r, g, b]) => 0.2126 * lin(r) + 0.7152 * lin(g) + 0.0722 * lin(b);
const contrast = (a, b) => { const x = relL(a), y = relL(b); return (Math.max(x, y) + 0.05) / (Math.min(x, y) + 0.05); };
const UI_TEXT = [0xF4, 0xF7, 0xFB], UI_TEXT2 = [0xA9, 0xB4, 0xC8];

// ---- the review's VIEW run: its log (src/ui/ui_test.c's lines, as the console's summary reads them) ------------------
const VIEW_DIR = '/dev_hdd0/TEE_mediaplayer/bilder/TEE Test/Bilder-Lauf';
const viewResult = (k, name, how, shown, refused, of) => new RegExp(`^test: result ${k}/4 VIEW ${esc(name)}: ${how} after (\\d+\\.\\d) s, `
  + `pictures ${shown} shown, ${refused} refused, of ${of}; fit decodes (\\d+) \\(average \\d+ ms, longest (\\d+) ms\\), `
  + `zoom decodes (\\d+) \\(average \\d+ ms, longest (\\d+) ms\\); the most textures at once (\\d+) \\(the viewer's (\\d+), (\\d+) KB\\), `
  + `the longest frame's textures (\\d+) us; UI [\\d.]+ fps, longest frame \\d+ ms(?:, error: (.*))?$`);
// the run's lines (texts): returns { why: a reason or "", info: what it measured }
function checkViewLog(texts) {
  const at = (re, a = 0, b = texts.length) => { for (let i = a; i < b; i++) if (re.test(texts[i])) return i; return -1; };
  if (at(/^test: playlist .*: 4 entries$/) < 0) return { why: 'the playlist was not read as 4 entries' };
  // each entry's lines: from its line to the next's (the last's to the playlist's end)
  const starts = [1, 2, 3, 4].map((k) => at(new RegExp(`^test: entry ${k}/4 `)));
  const done = at(/^test: playlist done: /);
  for (const [k, s] of starts.entries())
    if (s < 0 || (k > 0 && s < starts[k - 1])) return { why: `no entry ${k + 1}/4 after the one before (the playlist did not go on)` };
  if (done < starts[3]) return { why: 'the playlist did not end after its 4 entries' };
  const E = (k) => texts.slice(starts[k - 1], k < 4 ? starts[k] : done);
  const has = (k, s) => E(k).includes(s);
  const res = (k, re) => E(k).map((t) => re.exec(t)).find(Boolean);
  const info = [];
  // 1. the white picture: its folder (3 pictures - the one outside it not), a line every second, the slideshow
  if (E(1)[0] !== `test: entry 1/4 VIEW ${VIEW_DIR}/02 Weiß.png (9 s, 3 actions)`) return { why: `entry 1 began with "${E(1)[0]}"` };
  if (!has(1, 'test: VIEW: 3 pictures (the folder\'s, as the library lists it), showing 2 "02 Weiß.png"'))
    return { why: 'entry 1: not the folder\'s 3 pictures with the white one second' };
  const sec = E(1).filter((t) => /^test: t=\d+\.\d view 2\/3 "02 Weiß\.png" ready zoom=\d+%( slideshow)? ui=[\d.]+$/.test(t));
  if (sec.length < 7 || sec.filter((t) => / slideshow /.test(t)).length < 3)
    return { why: `entry 1: ${sec.length} lines a second (${sec.filter((t) => / slideshow /.test(t)).length} in the slideshow) of its 9 s` };
  const r1 = res(1, viewResult(1, '02 Weiß.png', 'stopped by the playlist', 1, 0, 3));
  if (!r1 || r1[10] !== undefined || !(+r1[2] >= 1) || !(+r1[6] >= 1) || !(+r1[8] > 0)) return { why: 'entry 1: no result line of the white picture shown (with its decodes and textures)' };
  info.push(`white: fit ${r1[2]} (longest ${r1[3]} ms), textures ${r1[6]} (${r1[8]} KB)`);
  // 2. the missing file: it fails at once with the picture module's reason
  if (E(2)[0] !== `test: entry 2/4 VIEW ${VIEW_DIR}/04 Fehlt.jpg (6 s, 0 actions)`) return { why: `entry 2 began with "${E(2)[0]}"` };
  if (!has(2, 'test: VIEW: 1 picture (the file alone), showing 1 "04 Fehlt.jpg"')) return { why: 'entry 2: not the missing file alone' };
  if (!has(2, 'test: VIEW: 1/1 "04 Fehlt.jpg" refused: Datei kann nicht geöffnet werden')) return { why: 'entry 2: the missing file not refused with its reason' };
  const r2 = res(2, viewResult(2, '04 Fehlt.jpg', 'failed', 0, 1, 1));
  if (!r2 || r2[10] !== 'Datei kann nicht geöffnet werden' || !(+r2[1] < 3)) return { why: 'entry 2: the missing file\'s entry did not fail at once with "Datei kann nicht geöffnet werden"' };
  info.push(`missing: failed after ${r2[1]} s`);
  // 3. the photo: next, next (refused: too large), back, zoom
  if (E(3)[0] !== `test: entry 3/4 VIEW ${VIEW_DIR}/01 Foto 12 MP.jpg (9 s, 7 actions)`) return { why: `entry 3 began with "${E(3)[0]}"` };
  if (!has(3, 'test: VIEW: 3 pictures (the folder\'s, as the library lists it), showing 1 "01 Foto 12 MP.jpg"')) return { why: 'entry 3: not the folder\'s 3 pictures with the photo first' };
  if (!has(3, 'test: VIEW: 3/3 "03 Zu groß 9000x9000.jpg" refused: Bild zu groß (9000 x 9000; höchstens 8000 x 8000)')) return { why: 'entry 3: the picture too large not refused with its reason' };
  for (const re of [/^test: t=\S+ view 1\/3 "01 Foto 12 MP\.jpg" ready /, /^test: t=\S+ view 2\/3 "02 Weiß\.png" ready /, /^test: t=\S+ view 3\/3 "03 Zu groß 9000x9000\.jpg" refused "Bild zu groß \(9000 x 9000; höchstens 8000 x 8000\)" /])
    if (!E(3).some((t) => re.test(t))) return { why: `entry 3: no line a second ${re}` };
  const r3 = res(3, viewResult(3, '01 Foto 12 MP.jpg', 'stopped by the playlist', 2, 1, 3));
  if (!r3 || r3[10] !== undefined || !(+r3[2] >= 2) || !(+r3[4] >= 1)) return { why: 'entry 3: no result line of 2 pictures shown, 1 refused, 2 fitted and 1 zoomed' };
  info.push(`photo: fit ${r3[2]} (longest ${r3[3]} ms), zoom ${r3[4]} (longest ${r3[5]} ms), textures ${r3[6]} (${r3[8]} KB), uploads ${r3[9]} us`);
  // 4. home: every VIEW went back to it
  if (!E(4).some((t) => /^test: result 4\/4 HOME: [\d.]+ s, back on the home screen, /.test(t))) return { why: 'entry 4: not back on the home screen' };
  if (texts[done] !== 'test: playlist done: 4 entries, 1 failed') return { why: `the playlist ended "${texts[done]}"` };
  return { why: '', info: info.join('; ') };
}

// one shot's checks; returns a reason or ""
function checkImage(name, img, want, size) {
  const { focus, picture, toast, minibar } = want, k = size === 1080 ? 1 : (1280 * 720) / (1920 * 1080);
  const L = luma(img), sp = spread(L, img.w, 0, 0, img.w, img.h), ed = edges(L, img.w, img.h);
  if (img.w !== (size === 1080 ? 1920 : 1280) || img.h !== size) return `${img.w} x ${img.h}, not the display's size`;
  const cols = colours(img);
  if (sp < 8 || ed < 0.0002 || (cols < 100 && !want.plain))
    return `blank (luma spread ${sp.toFixed(1)}, edges ${(100 * ed).toFixed(3)} %, ${cols} colours)`;
  if (focus) {
    const a = accentPixels(img);
    if (a < 150 * k) return `no visible focus (${a} accent pixels)`;
  }
  if (picture) {
    const c = spread(L, img.w, Math.round(img.w * 0.3), Math.round(img.h * 0.45), Math.round(img.w * 0.7), Math.round(img.h * 0.6));
    if (c < 5) return `no picture in the middle (luma spread ${c.toFixed(1)})`;
  }
  if (toast) {
    // the toast: at the bottom in the middle (above the music's mini bar when that is there)
    const s = img.w / 1920, r = [Math.round(260 * s), Math.round(836 * s), Math.round(1660 * s), Math.round(1030 * s)];
    if (toast[0] === 'error') {
      const am = amberPixels(img, ...r);
      if (am < 40 * k) return `no error toast on screen (${am} amber pixels at the bottom)`;
    } else {
      const te = tealPixels(img, ...r);
      if (te < 60 * k) return `no ${toast[0]} toast on screen (${te} teal pixels at the bottom)`;
    }
  }
  if (want.notoast) {
    // (none: 0 of either; a note's toast 267, an error's 203 at 1080p)
    const s = img.w / 1920, r = [Math.round(260 * s), Math.round(836 * s), Math.round(1660 * s), Math.round(1030 * s)];
    const te = tealPixels(img, ...r), am = amberPixels(img, ...r);
    if (te >= 15 * k || am >= 15 * k) return `a toast on screen where none belongs (${te} teal, ${am} amber pixels at the bottom)`;
  }
  if (minibar !== undefined) {
    // the mini bar's place at the bottom left: its cover, title and progress - or the quiet background
    const s = img.w / 1920, sp = spread(L, img.w, Math.round(110 * s), Math.round(950 * s), Math.round(760 * s), Math.round(1010 * s));
    if (minibar && sp < 18) return `no mini bar at the bottom left (luma spread ${sp.toFixed(1)})`;
    if (!minibar && sp > 8) return `a mini bar at the bottom left where none belongs (luma spread ${sp.toFixed(1)})`;
  }
  if (want.cards) {
    const why = checkCards(img, want.cards);
    if (why) return why;
  }
  if (want.pic) {
    const why = checkViewer(img, want.pic);
    if (why) return why;
  }
  if (want.scrim) {
    const why = scrimCheck(img, want.minibar === true);
    if (why) return why;
  }
  return '';
}

// ---- the runs ------------------------------------------------------------------------------------------------------------
if (!fs.existsSync(SIM)) fail(TOKEN, `no simulator at ${SIM}`);
fs.rmSync(OUT, { recursive: true, force: true });
// every run at both sizes at once, on the real clock: the UI, its worker (folders, probes) and the library's thread
// then keep the console's pace, so a shot shows what the user would see after the script's waits however busy the Mac
// is (on the virtual clock the UI would run ahead of the threads' real-time work)
const late = fs.readFileSync(path.join(FIXTURE, 'late.txt'), 'utf8').trim();
const jobs = [];
for (const [tag, r] of Object.entries(RUNS)) for (const size of [1080, 720]) {
  const dir = path.join(OUT, tag === 'v1' ? String(size) : `${tag}-${size}`), dataDir = path.join(dir, 'data');
  fs.mkdirSync(dataDir, { recursive: true });
  if (r.settings) fs.writeFileSync(path.join(dataDir, 'settings.cfg'), `# TEE Media Player PS3 - settings\nversion=1\n${r.settings}\n`);
  jobs.push({ tag, size, dir, shotDir: dir, dataDir,
    ...(r.playlist ? { playlist: path.join(HERE, 'scripts', r.playlist) } : { script: path.join(HERE, 'scripts', r.script) }),
    display: size === 1080 ? '1920x1080' : '1280x720',
    env: { MP_SIM_REALTIME: '1', ...r.env, ...(r.late ? { FAKE_LIBRARY_LATE: late } : {}) },
    logFile: path.join(OUT, `log-${tag}-${size}.txt`) });
}
// (the runs of a batch at once, the batches one after the other)
const results = [];
for (const b of [...new Set(jobs.map((j) => RUNS[j.tag].batch || 1))].sort())
  results.push(...await runSims(jobs.filter((j) => (RUNS[j.tag].batch || 1) === b)));
jobs.sort((a, b) => (RUNS[a.tag].batch || 1) - (RUNS[b.tag].batch || 1));
const runs = {};
results.forEach((r, i) => {
  const j = jobs[i], last = r.lines.filter((l) => l.trim()).pop() || '';
  if (r.rc !== 0 || !/TEEMP RUN END: OK/.test(last)) fail(TOKEN, `the ${j.tag} ${j.size}p run ended with ${r.rc} / ${r.signal}: ${last}`);
  const log = parseLog(r.lines), views = {}, toasts = [];
  log.forEach((e, i) => {
    const m = /^ui: shot (.*) of (.*)$/.exec(e.text);
    if (m) views[path.basename(m[1])] = { view: m[2], t: e.t, i };
    const t = /^ui: toast (error|news|note): (.*)$/.exec(e.text);
    if (t) toasts.push({ t: e.t, kind: t[1], text: t[2] });
  });
  runs[`${j.tag}-${j.size}`] = { dir: j.dir, views, toasts, log };
});

let n = 0;
const lines = [];
for (const [name, want] of Object.entries(SHOTS)) {
  const imgs = {};
  for (const size of [1080, 720]) {
    const { dir, views, toasts, log } = runs[`${want.run}-${size}`], v = views[want.file || name];
    const file = path.join(dir, want.file || name);
    if (!v) fail(TOKEN, `${size}p: the log has no shot ${name}`);
    if (!want.view.test(v.view)) fail(TOKEN, `${size}p ${name}: the UI showed "${v.view}", not ${want.view}`);
    if (want.toast && !toasts.some((t) => t.kind === want.toast[0] && t.text === want.toast[1] && t.t <= v.t && v.t - t.t <= 4000000))
      fail(TOKEN, `${size}p ${name}: no ${want.toast[0]} toast "${want.toast[1]}" in the 4 s before the shot`);
    if (want.log) {
      // (by the log's order: the shot before may share its frame with the line looked for)
      const before = Object.values(views).filter((x) => x.i < v.i).reduce((a, x) => Math.max(a, x.i), -1);
      for (const re of [].concat(want.log))
        if (!log.slice(before + 1, v.i).some((e) => re.test(e.text)))
          fail(TOKEN, `${size}p ${name}: no log line ${re} since the shot before`);
    }
    if (!fs.existsSync(file)) fail(TOKEN, `${size}p: ${name} was not written`);
    const img = readPng(file), why = checkImage(name, img, want, size);
    if (why) fail(TOKEN, `${size}p ${name}: ${why}`);
    imgs[size] = img;
    n++;
  }
  const c = compareScaled(luma(imgs[1080]), 1920, 1080, luma(imgs[720]), 1280, 720);
  if (!(c.corr >= 0.97) || !(c.mad <= 6)) fail(TOKEN, `${name}: the 720p shot is not the 1080p one scaled (correlation ${c.corr.toFixed(3)}, mean difference ${c.mad.toFixed(2)})`);
  lines.push(`  ${name.padEnd(28)} ${runs[`${want.run}-1080`].views[want.file || name].view.slice(0, 96)}  [720p r=${c.corr.toFixed(3)}]`);
}
console.log(lines.join('\n'));
const shot = (run, name) => readPng(path.join(run.dir, name));

// the review's VIEW run: its log at both sizes, the slideshow's shot (test-002: no chrome, the scrims' negative control)
let viewInfo = '';
for (const size of [1080, 720]) {
  const r = runs[`view-${size}`], c = checkViewLog(r.log.map((e) => e.text));
  if (c.why) fail(TOKEN, `${size}p VIEW run: ${c.why}`);
  if (!/^viewer "02 Weiß\.png" \(2\/3\) shown PNG 2560x1440 zoom=\d+% slideshow$/.test((r.views['test-002.png'] || {}).view || ''))
    fail(TOKEN, `${size}p VIEW run: test-002.png is not the white picture in the slideshow`);
  if (size === 1080) viewInfo = c.info;
}
console.log(`  VIEW run: ${viewInfo}`);
// the legibility on the white picture (60-view-white, 1080p): what shows beside the text, the text's contrast on it
{
  const img = shot(runs['view-1080'], 'test-001.png'), mid = zoneLuma(img, 700, 450, 1220, 630), parts = [];
  if (mid.median < 250) fail(TOKEN, `60-view-white.png: the picture under the scrims is not white (luma ${mid.median.toFixed(0)} in the middle)`);
  for (const [where, ...z] of scrimZones(false)) {
    const { max, median } = zoneLuma(img, ...z), g = [max, max, max], c1 = contrast(UI_TEXT, g), c2 = contrast(UI_TEXT2, g);
    if (!(c1 >= 7) || !(c2 >= 4)) fail(TOKEN, `60-view-white.png: the text at the ${where} on white ${c1.toFixed(1)}:1, UI_TEXT2 ${c2.toFixed(1)}:1 (not 7:1 and 4:1)`);
    parts.push(`${where} ${(100 * median / 255).toFixed(0)} % of white (at most ${(100 * max / 255).toFixed(0)} %): UI_TEXT ${c1.toFixed(1)}:1, UI_TEXT2 ${c2.toFixed(1)}:1`);
  }
  console.log(`  legibility on a white picture: ${parts.join('; ')}`);
}

// ---- negative controls -------------------------------------------------------------------------------------------------
let caught = 0;
const neg = path.join(OUT, 'negative');
const v1 = runs['v1-1080'], v2 = runs['v2-1080'];
fs.mkdirSync(neg, { recursive: true });
{
  const blank = Buffer.alloc(1920 * 1080 * 3);
  for (let i = 0; i < blank.length; i += 3) { blank[i] = 7; blank[i + 1] = 11; blank[i + 2] = 20; }
  writePng(path.join(neg, 'blank.png'), 1920, 1080, blank);
  if (/blank/.test(checkImage('02-home.png', readPng(path.join(neg, 'blank.png')), SHOTS['02-home.png'], 1080))) caught++;
  else fail(TOKEN, 'negative control: a blank picture passed');
}
if (!SHOTS['04-browser-playable.png'].view.test(v1.views['02-home.png'].view)) caught++;
else fail(TOKEN, 'negative control: the home view passed as the browser');
if (!SHOTS['29-gallery-album.png'].view.test(v2.views['33-gallery-minibar.png'].view)) caught++;
else fail(TOKEN, 'negative control: a gallery with music passed as one without');
if (/focus/.test(checkImage('02-home.png', shot(v1, '09-browser-empty.png'), SHOTS['02-home.png'], 1080))) caught++;
else fail(TOKEN, 'negative control: a picture without focus passed the focus check');
{
  const c = compareScaled(luma(shot(v1, '02-home.png')), 1920, 1080, luma(readPng(path.join(runs['v1-720'].dir, '04-browser-playable.png'))), 1280, 720);
  if (!(c.corr >= 0.97 && c.mad <= 6)) caught++;
  else fail(TOKEN, 'negative control: the 720p browser passed as the 1080p home');
}
if (/toast/.test(checkImage('06-toast.png', shot(v1, '05-browser-unplayable.png'), SHOTS['06-toast.png'], 1080))) caught++;
else fail(TOKEN, 'negative control: a picture without the error toast passed the toast check');
if (/toast/.test(checkImage('23-home-news.png', shot(v2, '22-home-gallery.png'), SHOTS['23-home-news.png'], 1080))) caught++;
else fail(TOKEN, 'negative control: a picture without the note passed the note check');
if (/mini bar/.test(checkImage('36-home-minibar.png', shot(v2, '22-home-gallery.png'), SHOTS['36-home-minibar.png'], 1080))) caught++;
else fail(TOKEN, 'negative control: a home screen without the mini bar passed as one with it');
if (/mini bar/.test(checkImage('39-gallery-after-video.png', shot(v2, '33-gallery-minibar.png'), SHOTS['39-gallery-after-video.png'], 1080))) caught++;
else fail(TOKEN, 'negative control: a gallery with the mini bar passed as one without it');
// leaf 2.7
{
  const pics = runs['pics-1080'], want = (name, o) => ({ ...SHOTS[name], ...o });
  const checks = [
    ['the video tiles passed as thumbnails', /thumbnail/, '50-pics-thumbs.png', shot(v2, '24-gallery-videos.png'), { cards: 'TTTTTTTTTT', focus: false }],
    ['a portrait picture passed as a fitted landscape one', /landscape/, '52-viewer-landscape.png', shot(pics, '55-viewer-portrait.png'), {}],
    ['a fitted picture passed as zoomed', /zoomed/, '54-viewer-zoom.png', shot(pics, '52-viewer-landscape.png'), {}],
    ['a viewer without the info panel passed as one with it', /info panel/, '53-viewer-info.png', shot(pics, '52-viewer-landscape.png'), {}],
    ['a shown picture passed as refused', /refused/, '59-viewer-refused.png', shot(pics, '52-viewer-landscape.png'), {}],
    ['a viewer without the slideshow passed as the slideshow', /slideshow|chrome/, '56-viewer-slideshow.png', shot(pics, '55-viewer-portrait.png'), { toast: undefined }],
  ];
  for (const [what, re, name, img, o] of checks) {
    if (re.test(checkImage(name, img, want(name, o), 1080))) caught++;
    else fail(TOKEN, `negative control: ${what}`);
  }
  // the review's: the slideshow's toast checked as gone
  if (/toast on screen/.test(checkImage('57-pics-back.png', shot(pics, '56-viewer-slideshow.png'), want('57-pics-back.png', { focus: false, cards: undefined }), 1080))) caught++;
  else fail(TOKEN, 'negative control: a shot with the slideshow\'s toast passed as one without a toast');
}
// the review's: the white picture without its scrims (the slideshow's shot) and under the earlier linear ones
{
  const view = runs['view-1080'], white = shot(view, 'test-002.png');
  if (/legible/.test(scrimCheck(white, false))) caught++;
  else fail(TOKEN, 'negative control: the white picture without scrims passed the legibility check');
  const px = Buffer.from(white.px);
  for (let y = 0; y < white.h; y++) {
    const u = (y + 0.5) * 1080 / white.h, a = u < 248 ? 0.62 * (1 - u / 248) : u > 800 ? 0.70 * (u - 800) / 280 : 0;
    for (let i = 3 * y * white.w; i < 3 * (y + 1) * white.w; i++) px[i] = Math.round(px[i] * (1 - a));
  }
  writePng(path.join(neg, 'linear-scrims.png'), white.w, white.h, px);
  if (/legible/.test(scrimCheck(readPng(path.join(neg, 'linear-scrims.png')), false))) caught++;
  else fail(TOKEN, 'negative control: the white picture under the earlier linear scrims passed the legibility check');
  // the VIEW run's log with a planted fault: the missing file's entry not failing, the entries after it gone, the
  // picture outside the folder in the list
  const texts = view.log.map((e) => e.text), r2 = texts.findIndex((t) => /^test: result 2\/4 VIEW /.test(t));
  const faults = [
    ['the missing file\'s entry not failing', texts.map((t, i) => (i === r2 ? t.replace(': failed after', ': stopped by the playlist after').replace(/, error: .*$/, '') : t))],
    ['the entries after the missing file\'s gone', texts.slice(0, r2 + 1)],
    ['the picture outside the folder in the list', texts.map((t) => t.replace('test: VIEW: 3 pictures (the folder\'s, as the library lists it), showing 2 "02 Weiß.png"',
      'test: VIEW: 4 pictures (the folder\'s, as the library lists it), showing 2 "02 Weiß.png"'))],
  ];
  for (const [what, bad] of faults) {
    if (r2 < 0 || JSON.stringify(bad) === JSON.stringify(texts)) fail(TOKEN, `negative control: the planted fault (${what}) changed nothing`);
    if (checkViewLog(bad).why) caught++;
    else fail(TOKEN, `negative control: the VIEW run's log with ${what} passed`);
  }
}

console.log(`${TOKEN} OK (${n} shots: ${Object.keys(SHOTS).length} screens and states at 1920 x 1080 and 1280 x 720, in ${OUT}; the VIEW playlist's 4 entries at both sizes; ${caught} negative controls caught)`);
