#!/usr/bin/env node
// summary.mjs LOG [--perf] - the table of a console run of TEE Media Player PS3 with a test playlist (run_console.sh):
// one row per entry from the app's "test:" lines (src/ui/ui_test.c) - how it ended, the time, the position reached,
// the pictures shown and the rate they were shown at while playing, the dropped pictures (all / after the first 3 s
// of playing), the decode rate (average / lowest), the largest A/V offset, the error - and the lines that matter
// around it (the toasts, the end line). --perf also judges each entry against the targets of node-1:N3: no picture
// dropped after the start and the A/V offset within 40 ms, except the stress cases (names with "stress" in the
// playlist's comment are not known here: files named *fireworks*, *35*, *50*, *4k60*, webm_live are reported only).
// Prints "SUMMARY OK (<n> entries, <k> failed)"; --perf: "TARGETS MET" or "TARGETS MISSED: <names>".
import fs from 'node:fs';

const args = process.argv.slice(2);
const file = args.find((a) => !a.startsWith('--'));
const perf = args.includes('--perf');
if (!file || !fs.existsSync(file)) {
  console.log('usage: summary.mjs LOG [--perf]');
  process.exit(2);
}
const lines = fs.readFileSync(file, 'utf8').split(/\r?\n/);
// a line's own time in seconds, to the millisecond: the console's "HH:MM:SS +    s.sss  ..." or the simulator's
// "[    s.sss] ..." (null: none)
const stamp = (l) => { const x = l.match(/^\d\d:\d\d:\d\d \+\s+([\d.]+)\s/) || l.match(/^\[\s*([\d.]+)\]/); return x ? +x[1] : null; };
const rows = [];
let cur = null;
for (const l of lines) {
  let m;
  if ((m = l.match(/test: entry (\d+)\/(\d+) (.*?) \((\d+) s/))) {
    const kind = (m[3].match(/^(VIEW|MUSIC|PROBE) /) || [])[1];
    cur = { i: +m[1], n: +m[2], path: m[3], kind, name: (kind ? `${kind} ` : '') + m[3].split('/').pop(), samples: [],
            notes: [], music: [] };
    rows.push(cur);
  } else if (cur && (m = l.match(/test: t=([\d.]+) (\w+) pos=([\d.-]+) buf=([\d.-]+) pictures=(\d+) dec=([\d.]+) dropped=(\d+) av=([+-]?\d+) ms/))) {
    cur.samples.push({ t: +m[1], state: m[2], pos: +m[3], buf: +m[4], pictures: +m[5], dec: +m[6], dropped: +m[7], av: +m[8] });
  } else if (cur && (m = l.match(/test: t=([\d.]+) view .* music=([\d.]+)( paused)?$/))) {
    // (a VIEW with the music of a MUSIC ... KEEP; the line's own time - "t=" is rounded to a tenth)
    cur.music.push({ t: stamp(l) ?? +m[1], pos: +m[2], paused: !!m[3] });
  } else if (cur && (m = l.match(/ui: toast (\w+): (.*)$/))) {
    cur.notes.push(`toast ${m[1]}: ${m[2]}`);
  } else if (cur && (m = l.match(/test: result \d+\/\d+ [^:]*: (.*)$/))) {
    cur.result = m[1];
    cur = null;
  }
}
const end = lines.find((l) => /TEEMP RUN END/.test(l)) || '(no end line)';
const done = lines.find((l) => /test: playlist done/.test(l)) || '(the playlist did not finish)';

// the rate pictures were shown at while playing: pictures over time between consecutive "playing" samples
const shownRate = (s) => {
  let p = 0, t = 0;
  for (let k = 1; k < s.length; k++)
    if (s[k].state === 'playing' && s[k - 1].state === 'playing') { p += s[k].pictures - s[k - 1].pictures; t += s[k].t - s[k - 1].t; }
  return t > 0 ? p / t : 0;
};
const stress = (n) => /fireworks|35\.|blizzard35|50\.|forest50|4k60|hevc4k|webm_live/.test(n);
const missed = [];
console.log('| # | file | result | shown fps | dropped (after 3 s) | decode avg / min | A/V max | UI fps / longest frame | note |');
console.log('|---|---|---|---|---|---|---|---|---|');
let failed = 0;
for (const r of rows) {
  const ui = (r.result || '').match(/UI ([\d.]+) fps, longest frame (\d+) ms/);
  const uiCell = ui ? `${ui[1]} / ${ui[2]} ms` : '-';
  if (r.path === 'HOME') {
    console.log(`| ${r.i} | HOME | ${(r.result || '-').replace(/, UI .*$/, '')} | | | | | ${uiCell} | |`);
    continue;
  }
  const res = r.result || 'no result line';
  const m = res.match(/^(the queue ended|\S+(?: by the playlist| by a key)?)(?: after ([\d.]+) s)?/);
  const how = m ? m[1] : res;
  const g = (re) => { const x = res.match(re); return x ? x.slice(1) : null; };
  const pics = g(/pictures (\d+)/);
  const drop = g(/dropped (\d+) \((\d+) after/);
  const dec = g(/decode ([\d.]+) \(min ([\d.]+)\)/);
  const av = g(/A\/V max (\d+) ms/);
  const err = g(/error: (.*)$/) || g(/not opened: (.*)$/);
  if (/failed/.test(how)) failed++;
  const fps = shownRate(r.samples);
  // a VIEW entry (V0.0.2): its pictures, the decodes (fit / zoom), the textures at once, the longest frame's uploads
  const view = r.kind === 'VIEW' &&
    g(/pictures (\d+) shown, (\d+) refused, of (\d+); fit decodes (\d+) \(average (\d+) ms, longest (\d+) ms\), zoom decodes (\d+) \(average (\d+) ms, longest (\d+) ms\); the most textures at once (\d+) \(the viewer's (\d+), (\d+) KB\), the longest frame's textures (\d+) us/);
  const viewNote = view ? `${view[0]}/${view[2]} shown, ${view[1]} refused; fit ${view[3]}x avg ${view[4]} / max ${view[5]} ms, ` +
                          `zoom ${view[6]}x avg ${view[7]} / max ${view[8]} ms; textures ${view[9]} (viewer ${view[10]}, ` +
                          `${(+view[11] / 1024).toFixed(1)} MB); uploads in a frame ${view[12]} us` : '';
  // the music beside it (MUSIC ... KEEP): how far it moved each second while playing - a stall on the PPU shows as a
  // second that moved less (below 0.9 s: a failure, the sound had a gap)
  let musicNote = '';
  if (r.music.length > 1) {
    let moved = 0, secs = 0, worst = Infinity;
    for (let k = 1; k < r.music.length; k++) {
      const a = r.music[k - 1], b = r.music[k], dt = b.t - a.t;
      if (a.paused || b.paused || dt <= 0 || b.pos < a.pos) continue;   // (paused, or the next title began)
      moved += b.pos - a.pos; secs += dt; worst = Math.min(worst, (b.pos - a.pos) / dt);
    }
    if (secs > 0) {
      musicNote = `music ${(moved / secs).toFixed(3)}x over ${secs.toFixed(0)} s, slowest second ${worst.toFixed(2)}`;
      if (worst < 0.9) { musicNote += ' - A GAP'; r.musicGap = true; }
    }
  }
  if (r.musicGap) failed++;
  // a MUSIC entry (V0.0.2): the titles heard, the last one and where it stood
  const mus = r.kind === 'MUSIC' && g(/(\d+) titles heard, last "(.*)" \((\w+), pos ([\d.]+) of ([\d.]+)\)/);
  const musNote = mus ? `${mus[0]} title${mus[0] === '1' ? '' : 's'} heard, last "${mus[1]}" (${mus[2]}, ${mus[3]} of ${mus[4]} s)` : '';
  const note = err ? err[0] : [viewNote, musicNote, musNote, ...r.notes.filter((n) => !/^toast error/.test(n))]
    .filter(Boolean).join('; ');
  console.log(`| ${r.i} | ${r.name} | ${how}${m && m[2] ? ` (${m[2]} s)` : ''} | ${fps ? fps.toFixed(1) : '-'} | ` +
              `${drop ? `${drop[0]} (${drop[1]})` : '-'} | ${dec ? `${dec[0]} / ${dec[1]}` : '-'} | ` +
              `${av ? `${av[0]} ms` : '-'} | ${uiCell} | ${note.replace(/\|/g, '/')} |`);
  if (perf && !stress(r.name)) {
    const ok = !err && drop && +drop[1] === 0 && av && +av[0] <= 40 && /ended|stopped/.test(how);
    if (!ok) missed.push(r.name);
  }
}
// the pictures (V0.0.2, when the run had any): the gallery's thumbnails (made / from the cache, their times), the
// viewer's decodes, the picture module's memory estimates, the textures' upload into the RSX's local memory, the most
// textures at once; a picture decoded on the UI thread ("image: GUARD") or a texture refused counts as a failure
const after = (re) => lines.map((l) => { const x = l.match(re); return x ? x : null; }).filter(Boolean);
const med = (a) => { const s = [...a].sort((x, y) => x - y); return s.length ? s[s.length >> 1] : 0; };
const thumbs = after(/ui: thumbs: "(.*)" (\d+) x (\d+) (made|from the cache) in (\d+) ms$/);
const decodes = after(/ui: viewer: (\w+) "(.*)" (\d+) x (\d+) \((.*)\) decoded in (\d+) ms$/);
const estimates = after(/image: .*: (.*) -> (\d+) x (\d+) in (\d+) ms, about (\d+) MB$/);
const tex = after(/render_rsx: texture (\d+) x (\d+) \(RGBA8\) at local offset 0x[0-9a-f]+, (\d+) KB, (\d+) us$/);
const most = lines.find((l) => /ui: pictures: the most textures at once: /.test(l));
const bad = lines.filter((l) => /image: GUARD |ui: (viewer|thumbs): .*: no texture|render_rsx: no (local memory|\d+ KB of local)/.test(l));
if (thumbs.length || decodes.length || tex.length) {
  console.log('');
  console.log('pictures:');
  for (const kind of ['made', 'from the cache']) {
    const t = thumbs.filter((m) => m[4] === kind).map((m) => +m[5]);
    if (t.length) console.log(`- thumbnails ${kind}: ${t.length}, median ${med(t)} ms, longest ${Math.max(...t)} ms`);
  }
  for (const m of decodes) console.log(`- viewer: ${m[1]} "${m[2]}" ${m[3]} x ${m[4]} (${m[5]}) in ${m[6]} ms`);
  if (estimates.length) console.log(`- the module's largest estimate: ${Math.max(...estimates.map((m) => +m[5]))} MB`);
  if (tex.length) {
    const kb = tex.reduce((s, m) => s + +m[3], 0), us = tex.reduce((s, m) => s + +m[4], 0);
    const slow = tex.reduce((a, m) => (+m[4] > +a[4] ? m : a));
    console.log(`- RGBA textures of 64 KB or more: ${tex.length}, ${(kb / 1024).toFixed(1)} MB in ${(us / 1000).toFixed(1)} ms ` +
                `(${us ? (kb / 1024 / (us / 1e6)).toFixed(0) : '-'} MB/s), the slowest ${slow[1]} x ${slow[2]} ${slow[3]} KB in ${slow[4]} us`);
  }
  if (most) console.log(`- ${most.replace(/^.*ui: pictures: /, '')}`);
  for (const l of bad) console.log(`- FAILURE: ${l.replace(/^.*?(image:|ui:|render_rsx:)/, '$1')}`);
  failed += bad.length ? 1 : 0;
}
console.log('');
console.log(`playlist: ${done.replace(/^.*test: /, '')}`);
console.log(`end: ${end.replace(/^.*?(TEEMP RUN END)/, '$1')}`);
console.log(`SUMMARY OK (${rows.filter((r) => r.path !== 'HOME').length} entries, ${failed} failed)`);
if (perf) console.log(missed.length ? `TARGETS MISSED: ${[...new Set(missed)].join(', ')}` : 'TARGETS MET');
