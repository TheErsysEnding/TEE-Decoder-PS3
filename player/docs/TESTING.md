# TEE Media Player PS3 - testing (V0.0.1, V0.0.2)

Every part was built against acceptance gates: each gate is a command with the token it must print (the part's own
check) or a review by the driver. The driver re-ran every part's commands itself before taking the part
(`gate-check --reverify`), and once more for the release (node gate N1). The console runs come last.

## The parts' checks (Mac and RPCS3)

Run from the repository root. "RPCS3" checks start a PS3 test program in the RPCS3 emulator under a lock (one at a
time) and read its log.

| Part | Check | Command | Prints |
|---|---|---|---|
| 1.1 assets | the tools make every asset; a second run gives the same bytes | `sh player/assets/tools/build_assets.sh --twice` | ASSETS OK |
| 1.1 assets | fonts (character set, metrics, kerning, atlas size), sounds (length, peak ≤ -1 dBFS, zero at both ends), icons | `node player/assets/tools/check_assets.mjs` | ASSETS CHECK OK |
| 1.1 assets | the generated C compiles without a warning (clang, ppu-gcc) | `sh player/assets/tools/compile_check.sh` | ASSETS COMPILE OK |
| 1.2 renderer | every shape, text and video case at probed pixels (coverage, colour, gradients, soft edges, strokes, SDF text, YUV → RGB within 1/255), clipping, opacity | `make -s -C player/tests/render check` | RENDER MAC OK |
| 1.2 renderer | the RSX backend and its fragment / vertex programs build | `sh player/tests/render/ps3_build.sh` | RENDER PS3 BUILD OK |
| 1.2 renderer | RPCS3 draws the same scenes as the Mac (screenshots compared) | `sh player/tests/render/rpcs3_scene.sh` | RENDER RPCS3 PARITY OK |
| 1.3 containers | the 32 test media are made | `sh player/tools/media/mkmedia.sh` | MEDIA OK |
| 1.3 containers | every packet and track of every test file as ffprobe sees it | `node player/tests/demux/check_demux.mjs` | DEMUX EQUAL |
| 1.3 containers | 50 seeks a seekable file land on the key frame at or before | `node player/tests/demux/check_seek.mjs` | DEMUX SEEK OK |
| 1.3 containers | broken input never crashes or hangs (ASan, UBSan, a time limit a case) | `node player/tests/demux/fuzz_demux.mjs` | DEMUX FUZZ OK |
| 1.3 containers | the browser's quick look (format, codecs, size, duration, playable / reason) | `node player/tests/demux/check_probe.mjs` | PROBE OK |
| 1.3 containers | the sources build without a warning (clang, ppu-gcc) | `sh player/tests/demux/build_check.sh` | DEMUX BUILD OK |
| 1.4 sound | Opus like libopus, AAC like ffmpeg (SNR) | `make -s -C player/tests/audio adec` | ADEC OK |
| 1.4 sound | the resampler to 48 kHz (THD+N, image rejection, fixed delay) | `make -s -C player/tests/audio resample` | RESAMPLE OK |
| 1.4 sound | the stream's clock within 1 ms through gaps, overlaps, pause, flush | `make -s -C player/tests/audio astream` | ASTREAM OK |
| 1.4 sound | the mixer (bit-exact alone, eight at once, volumes, no clipping) | `make -s -C player/tests/audio mixer` | MIXER OK |
| 1.4 sound | the sound code and the PPU libraries build | `sh player/tests/audio/ps3_build.sh` | AUDIO PS3 BUILD OK |
| 1.4 sound | RPCS3: 10 s of tone and UI sounds through the audio port, no underrun, clock rate 1.000 ± 0.2 % | `sh player/tests/audio/rpcs3_audio.sh` | AUDIO RPCS3 OK |
| 1.5 platform | threads, mutex, cond with time limits, files, folders, volumes, the input script | `make -s -C player/tests/plat check` | PLAT MAC OK |
| 1.5 platform | the PS3 build makes the EBOOT and the pkg TEEM00001 without a warning | `sh player/tests/plat/ps3_build.sh` | PS3 PKG OK |
| 1.5 platform | RPCS3: the platform test program (threads, conds, files, volumes, log, its own end) | `sh player/tests/plat/rpcs3_plat.sh` | PLAT RPCS3 OK |
| 1.5 platform | the console tools against a local stand-in: they refuse what TEE's rules forbid and keep backups | `sh player/tests/plat/tools_selftest.sh` | PS3 TOOLS OK |
| 1.6 playback | every test medium start to end through the engine on the Mac: order, nothing skipped uncounted, sound clock and pictures within a frame, pause / resume, 20 seeks, the end | `make -s -C player/tests/playback check` | PLAYBACK MAC OK |
| 1.6 playback | the HEVC adapter's first 60 pictures = ffmpeg's frame MD5s | `make -s -C player/tests/playback vdec_hevc` | VDEC HEVC MAC OK |
| 1.6 playback | the engine and both adapters build for the PS3 | `sh player/tests/playback/ps3_build.sh` | PLAYBACK PS3 BUILD OK |
| 1.6 playback | RPCS3: a VP9 and an HEVC file through the engine (order, reference MD5s, sound, a seek, the end) | `sh player/tests/playback/rpcs3_play.sh` | PLAYBACK RPCS3 OK |
| 1.7 UI | a screenshot of every screen and state at 1080p and 720p | `make -s -C player/tests/ui shots` | UI SHOTS OK |
| 1.7 UI | navigation reaches every screen and comes back; every action's sound; settings survive a restart | `make -s -C player/tests/ui nav` | UI NAV OK |
| 1.7 UI | a frame's draw list in under 1 ms (median of 600), at most 2000 quads | `make -s -C player/tests/ui perf` | UI PERF OK |
| 1.7 UI | the whole app builds for the PS3 and the Mac without a warning | `sh player/tests/ui/build_all.sh` | UI BUILD OK |
| 2.1 library (V0.0.2) | the folders made, every item in its kind, files and folders put in / moved out while it runs seen within two looks, new marks, the seen file, the hold (also under ThreadSanitizer) | `make -s -C player/tests/library check` | LIBRARY MAC OK |
| 2.1 library | builds with PSL1GHT and links into the app | `sh player/tests/library/ps3_build.sh` | LIBRARY PS3 BUILD OK |
| 2.1 library | RPCS3: the library on the virtual dev_hdd0, files copied in while it runs | `sh player/tests/library/rpcs3_library.sh` | LIBRARY RPCS3 OK |
| 2.2 / 2.5 sound files | the sound test media: Ogg Opus / Vorbis, WAV / RF64, ADTS, M4A, MKA / WebM, MP3 (32 - 320 kbit/s, VBR, ID3, MP2), FLAC (16 / 24 bit, up to 96 kHz, 5.1) | `sh player/tools/media/mkaudio.sh` | AUDIO MEDIA OK |
| 2.2 / 2.5 sound files | every packet and track as ffprobe sees it; the tags; broken input; the build | the 1.3 commands above | DEMUX EQUAL, PROBE OK, DEMUX FUZZ OK, DEMUX BUILD OK |
| 2.2 / 2.5 sound files | PCM like ffmpeg's conversion, MP3 like mp3float (127 - 130 dB), FLAC bit-exact, Vorbis like libvorbis (140 dB) | `make -s -C player/tests/audio adec` | ADEC OK |
| 2.5 sound files | RPCS3: an MP3, a FLAC and a Vorbis file decoded on the PPU into the audio port without an underrun | `sh player/tests/audio/rpcs3_audio.sh` | AUDIO RPCS3 OK |
| 2.3 playback | as 1.6, and every sound-only file of mkaudio.sh start to end, its length to the sample, 20 seeks, the tags | `make -s -C player/tests/playback check` | PLAYBACK MAC OK |
| 2.4 / 2.7 UI | the screenshots now with the gallery, the music player, the mini bar, the thumbnails and the viewer (white pictures under the chrome: at most 30 % of white through), a VIEW test playlist | `make -s -C player/tests/ui shots` | UI SHOTS OK |
| 2.4 / 2.7 UI | navigation: gallery, music player, viewer and back; files put in while it runs; no picture decoded while a video plays | `make -s -C player/tests/ui nav` | UI NAV OK |
| 2.6 pictures | the test pictures (JPEG, PNG, BMP, GIF, EXIF orientations, broken ones) | `sh player/tools/media/mkimages.sh` | IMAGE MEDIA OK |
| 2.6 pictures | every picture as ffmpeg / djpeg / stb_image decode it, the scaler against ffmpeg's area scaler, the memory against the estimate, the thumbnail cache, broken files and fuzzing (ASan, UBSan) | `make -s -C player/tests/image check` | IMAGE MAC OK |
| 2.6 pictures | builds with PSL1GHT, no floating point in the module | `sh player/tests/image/ps3_build.sh` | IMAGE PS3 BUILD OK |
| 2.6 pictures | RPCS3: the pictures decoded on the PPU equal the Mac's | `sh player/tests/image/rpcs3_image.sh` | IMAGE RPCS3 OK |
| 2.7 pictures in the app | RPCS3: the Bilder tab with thumbnails, the 12 MP photo in the viewer, next / previous, BACK - its screenshots against the simulator's | `sh player/tests/ui/rpcs3_pictures.sh` | PICTURES RPCS3 OK |
| node 2 | a picture after a video: the module asks the player for its kept picture block (simulator memory limit) | `make -s -C player/tests/plat reclaim` | RECLAIM MAC OK |
| node 2 | "Bild zu groß" names the largest size that shows - exact to the pixel for the test pictures and 4000 random headers | `make -s -C player/tests/plat maxsize` | MAXSIZE MAC OK |

## The console runs

The app on TEE's PS3 (stock clock GPU 500 / VRAM 650, started from the XMB with webMAN's `play.ps3`, never ended
from outside before its end line) with a test playlist: the flag `PLAY` makes the UI play
`/dev_hdd0/tmp/teemp/playlist.txt` through its real screens (`src/ui/ui_test.c`: timed keys and screenshots,
a state line every second, a result line per entry, the app ends after the last). Until the pkg TEEM00001 is
installed the runs use the slot of the HEVC test app (TEEHEVC01): its EBOOT.BIN is backed up, replaced by the player
signed for that slot, and put back afterwards.

```
bash player/tests/console/run_console.sh ui      # the screens without a video
bash player/tests/console/run_console.sh media   # the 32 container test media (mkmedia.sh)
bash player/tests/console/run_console.sh perf    # the performance media (mkperf.sh): 1080p60 / 1440p60 / 4K30
bash player/tests/console/run_console.sh library # V0.0.2: the media library, watched live while files arrive
bash player/tests/console/run_console.sh music   # V0.0.2: every sound format through the music player (Opus, AAC,
                                                  # PCM, MP3, FLAC, Vorbis at 32 - 320 kbit/s), an album's queue
bash player/tests/console/run_console.sh pictures # V0.0.2: thumbnails, the viewer through eleven pictures, zoom,
                                                  # slideshow, a video, the largest pictures after it, the
                                                  # slideshow with music (once before: sh tests/console/mklong.sh)
```

The results (log, screenshots, summary.md) land in `~/Library/Caches/tee-player-console/run-<date>-<time>-<slot>/`.

V0.0.2's library run fills `/dev_hdd0/TEE_mediaplayer/{video,audio,bilder}` before the start
(`tests/console/library-library.txt`) and changes it while the app runs (`tests/console/live-library.txt`, through
`tools/console/ps3_library.sh live`: files put in by FTP and moved out by renaming - nothing on the console is ever
deleted); after each change the script reads the app's log until the library names it (`library: + <path>`,
`library: - <path>`) and notes how long that took by the Mac's clock (an upper bound: the upload's end to the line read
back) - `live.txt` in the run folder, "LIBRARY LIVE OK" when every change was seen within 4 s. The test content lives in
folders named `TEE Test`; `ps3_library.sh move-out` takes it away again (into `/dev_hdd0/tmp/teemp/moved/`).

### Run "ui" - 2 December 2026, 20:24 (run-20261202-202347-TEEHEVC01)

The screens without a video, in the slot TEEHEVC01: started from the XMB at GPU 500 / VRAM 650 (the same after), the
slot's own EBOOT.BIN back afterwards (its checksum compared).

| What | Result |
|---|---|
| start | `TEEMP RUN END: OK (version 0.0.1, mp_main 0, quit none)` after 41 s, back in the XMB by itself |
| memory | `plat: user memory 209 MB, 198 MB free` after the UI's start (fonts and icons in RSX local memory) |
| display | 1920 x 1080 at 59.94 Hz; the home screen's clock in local time (UTC+60 min) |
| frame rate | the entry without screenshots: UI 59.9 fps, longest frame 17 ms; with screenshots 34.0 fps (a screenshot - reading back 8 MB of the display and writing the BMP - stalls the UI 1.5 s) |
| sound | the audio port: 8 blocks of 256 frames, 4 filled ahead (21.3 ms); the startup, select, move and back sounds logged |
| screens | home, the browser of the internal disk (32 folders), info, settings - the screenshots match the simulator's |

### Runs "media" (22:16) and "repro" (23:11): the player froze on every Matroska file

The first run with videos played two VP9 files and then stood still for good opening `mkv_hevc_opus.mkv` (22:17:28,
not even the time limit ended it; TEE's hardware restart). Not reproduced on the Mac nor in RPCS3 (the whole app,
`tests/console/rpcs3_app.sh`). The first suspicion, the log's TTY output (TEE's test apps never write there), was
taken out - and the repro run froze in the same place. This time the app's new watch (`mp_watch`) showed where: the
UI thread stood in `mp_player_open`, after "open ..." and before "the container read", the log's lock free, the
sound thread running.

### Run "probe" (23:22): the cause

`PROBE` entries open a container in a thread of their own with the demuxer's steps in the log, so that the UI goes
on and the app ends by itself whatever happens. In a fresh app every `.mkv` stood still - right after loading the
Info element (`mkv_hevc_aac51`, `mkv_nocues`) or the Tracks (`mkv_hevc_opus`) - while the WebM opened in 19 ms.

The cause, in the PPU code GCC made of `dmx_mkv.c`'s `ebml_float`: "the bytes into an integer, then memcpy into a
float" became a single `lfs` / `lfd` straight from the element's address. On the console a floating-point load from
an address that is not word-aligned stops the thread (an alignment interrupt); RPCS3 and the Mac do not mind. The
offsets fit: Duration at offset 65 of `mkv_hevc_aac51`'s Info (froze), at 92 in `mkv_hevc_opus` (word-aligned, went
on to its Opus track's SamplingFrequency and froze there), at 64 in the WebM (fine). The fix reads the float through an
aligned local the compiler must keep in memory; the PPU code was checked (the remaining `lfs` / `lfd` load constants
of the TOC and the stack). Run "probe" again (23:28): every `.mkv` opened in 18 - 59 ms, 300 packets each.

### Run "media" (23:29, run-20261202-232942-TEEHEVC01): every container test medium

| What | Result |
|---|---|
| playable files | all 23 played to their end, with pauses, seeks (also past the end, and in a file that cannot seek), screenshots |
| not playable | all 9 refused at once with their reasons: H.264, AV1 (2), HEVC Main 10, HEVC 4:2:2, VP9 profile 2, MPEG-2, no video track, AVI |
| the app | ended by itself (`TEEMP RUN END: OK`), no hang |
| screenshots | 22, every screen and state as in the simulator (video, chips, progress, statistics) |

Each screenshot on the console stalls the UI 1.5 - 9 s (the display read back from the RSX's memory while the
decoders work, then 6 MB written); the pictures due meanwhile are dropped - which is all that this run's dropped
pictures and large A/V offsets come from. The performance runs take no screenshots.

### Run "perf" (23:37, run-20261202-233710-TEEHEVC01): the targets

Each file to its end, no screenshots, the statistics overlay off; the decoders on the SPEs alone (no RSX), the UI
drawn by the RSX at 59.94 Hz throughout. "Dropped": pictures not shown (late, or left out by the decoder) - all, and
after the first 3 s of playing.

| File | Shown | Dropped (after 3 s) | Decoded | A/V max | UI |
|---|---|---|---|---|---|
| VP9 1080p60 12 Mbit/s (libvpx, hard content) | 60.0 fps | 1 (1) | 60.0 fps | 9 ms | 59.9 fps |
| VP9 1440p59.94 YouTube Blizzard 13 Mbit/s | 59.9 | 1 (1) | 60.0 | 3 ms | 59.8 |
| VP9 1440p60 YouTube Elden Ring 23 Mbit/s, 44 s | 60.0 | 33 (33) | 59.3 (min 57.5) | 9 ms | 59.8 |
| VP9 2160p30 YouTube forest 22 Mbit/s | 30.0 | 0 | 30.0 | 10 ms | 59.7 |
| VP9 2160p29.97 YouTube London 18 Mbit/s | 30.0 | 0 | 30.0 | 1 ms | 59.8 |
| VP9 2160p29.97 YouTube fireworks 32 Mbit/s (stress) | 24.2 | 93 | 24.2 | 1.4 s | 59.8 |
| HEVC 1080p59.94 8 Mbit/s (MP4) | 60.0 | 0 | 60.0 | 3 ms | 59.9 |
| HEVC 1080p60 20 Mbit/s (MKV) | 60.0 | 1 (1, at the end) | 60.0 | 10 ms | 59.9 |
| HEVC 1440p59.94 15 Mbit/s (MKV, Opus) | 60.0 | 0 | 60.0 | 5 ms | 59.7 |
| HEVC 1440p59.94 35 Mbit/s | 60.0 | 0 | 60.0 | 3 ms | 59.9 |
| HEVC 2160p30 20 Mbit/s forest (MKV) | 30.0 | 3 (3) | 30.0 (min 29.5) | 9 ms | 59.8 |
| HEVC 2160p29.97 20 Mbit/s London (MP4) | 30.0 | 0 | 30.0 | 3 ms | 59.8 |
| HEVC 2160p30 50 Mbit/s forest (stress) | 25.9 | 323 | 25.9 | 1.1 s | 59.7 |

(The "Shown" column of the summary counts the UI's frames with a picture: 60 for the 4K30 files, each picture twice.)

- The targets 1080p60, 1440p60 and 4K30 play in real time for both codecs, with the sound within 10 ms of the picture.
  Not quite "without a dropped picture": single pictures (1 - 3 in 15 - 20 s) are dropped in some files, and in the
  hardest clip, Elden Ring 1440p60, the VP9 decoder (72 fps on average) falls below 60 in a few complex passages and
  leaves 30 frames out in 44 s (1.3 %) - its lead of about 7 pictures is too short to bridge them. The lever for that:
  more lead (TEE Vanced's copy-ahead, or more picture buffers where the memory allows).
- The stress cases stay below real time, as the building blocks do (VP9 fireworks: entropy-bound; HEVC 4K30 at
  50 Mbit/s: 26 - 27 fps).
- VP9 1440p after HEVC 4K failed in this run: no memory - the 125 MB picture block of the 4K file was kept. Fixed
  (`vdec.c`: a block more than 8 MB larger than needed goes back to the system and one of the size needed is made).

### Run "mem" (23:44, run-20261202-234406-TEEHEVC01): the decoders one after the other

HEVC 4K 50 Mbit/s, VP9 1440p, HEVC 4K, VP9 4K, HEVC 1080p, VP9 4K, HEVC 4K, VP9 1080p, then VP9 1440p and HEVC 4K with
seeks, pauses and resumes under load: the picture block 125 / 65 / 125 / 95 / 53 / 95 / 125 / 38 / 65 / 125 MB, every
decoder opened, every file played, the seeks landed (VP9 Elden: 10 pictures dropped around 5 seeks, HEVC 4K: 5 around
2 seeks), `TEEMP RUN END: OK`, 0 failed.

### V0.0.2 - 3 December 2026, 20:06 - 21:00 (TEE asleep; GPU 500 / VRAM 650 before and after every run)

**Run "pictures" (20:06, run-20261203-200623; again 20:48, run-20261203-204826).** The gallery, then the viewer
through `library-pictures.txt`'s eleven pictures, zoom, info, slideshow, VP9 Elden 1440p60, the largest pictures right
after it, the slideshow with music. Times on the PPU (stb_image; RPCS3 had said 0.36 s for the 12 MP photo):

| Picture | Fitted to 1920 x 1080 |
|---|---|
| JPEG 12 MP (4000 x 3000), the EXIF-turned one | 2.0 - 2.2 s |
| progressive JPEG 12 MP | 2.2 - 2.5 s |
| PNG RGBA 12 MP | 1.4 s |
| JPEG 4:2:0 8000 x 8000 (64 MP, the module's estimate 99 MB) | 6.3 - 6.9 s |
| BMP 1920 x 1080, GIF 320 x 240 | 0.5 s, 0.01 s |
| a zoom's window (12 MP photo, 2304 x 1296) | 1.8 - 2.3 s |

- Refused with their reasons: the 6000 x 4000 PNG and the 8000 x 8000 JPEG 4:4:4 (more than the budget), the 9000 x
  9000 JPEG (more than 64 MP), the cut-off JPEG - each with "Bild zu groß (...; höchstens ...)" where too large.
- The UI stays at 59.9 - 60 fps while pictures decode and their textures are made (227 of 258 seconds; the slower
  seconds are the run's 30 screenshots). Textures: 180 MB in 706 - 738 ms (244 - 255 MB/s), at most 9.7 ms a frame.
- VP9 Elden 1440p60 right after the pictures: 3 dropped in 46 s, A/V 9 ms; then the progressive JPEG and the
  8000 x 8000 JPEG (100 MB) decode as before - the player's kept picture block goes back when a picture needs it.
- The slideshow with music (Opus, `MUSIC ... KEEP`): the music's position moved 1.000 s a second over 79 s (the
  slowest second 0.99 - 1.00) while 13 photos were decoded beside it.
- First run: the viewer decoded a thumbnail of its own as the placeholder (1.8 - 2.4 s for 12 MP, 5.8 - 6.3 s for
  64 MP) before the fitted picture. Since then (second run): the placeholder only from the cache; the fitted picture
  makes the thumbnail (107 - 145 ms) - afterwards 26 - 74 ms from the cache, for the gallery too.
- The test runs keep their data (settings, thumbnails, library.seen) in `/dev_hdd0/tmp/teemp/data` since the second
  run: started in a test slot as `/app_home/...`, the app had taken the installed player's folder (not installed on
  this console - nothing was written there; once it is, the runs must not change TEE's settings).

**Run "music" (20:18, run-20261203-201844).** All 50 MUSIC entries played: Opus (Ogg / WebM / MKA, 32 - 320 kbit/s,
5.1), AAC (ADTS, M4A, MKA), PCM (WAV 8 - 64 bit, RF64, 96 kHz, 5.1), MP3 (32 - 320 kbit/s, VBR Xing / VBRI, no tag,
junk in front, MKA), FLAC (16 / 24 bit, mono to 5.1, 96 kHz, ID3, MKA), Vorbis (32 - 320 kbit/s, 5.1, WebM) - each to
its end (at the entry's stop after 6 s the position stood at 5.86 - 5.95 s), no underrun. The album (Opus, WebM, AAC,
WAV, MP3, FLAC, Vorbis): 11 titles in 50 s with next / previous, shuffle, repeat, the mini bar, START on home.
(A first try stopped before the start: an FTP upload timed out; nothing ran.)

**Run "library" (20:28, run-20261203-202816).** The folders' content before the start, then `live-library.txt`'s
five changes while the app ran (files put in by FTP, one moved out): LIBRARY LIVE OK, each seen after at most 1.3 s.

**Run "perf" (20:32, run-20261203-203221).**

| File | Dropped V0.0.2 (V0.0.1) | Decoded | A/V max |
|---|---|---|---|
| VP9 1080p60 12 Mbit/s | 1 (1) | 60.1 | 9 ms |
| VP9 1440p60 Blizzard 13 Mbit/s | 0 (1) | 60.0 | 5 ms |
| VP9 1440p60 Elden 23 Mbit/s, 44 s | **3 (33)** | 60.1 (min 60.0) | 9 ms |
| VP9 2160p30 forest / London | 0 / 0 (0 / 0) | 30.1 / 30.0 | 9 / 5 ms |
| VP9 2160p30 fireworks 32 Mbit/s (stress) | 91 (93) | 24.1 | 1.4 s |
| HEVC 1080p60 8 / 20 Mbit/s | 0 / 1 (0 / 1) | 60.0 / 60.2 | 6 / 9 ms |
| HEVC 1440p60 15 / 35 Mbit/s | 0 / 1 at the start (0 / 0) | 60.0 | 2 / 1 ms |
| HEVC 2160p30 forest 20 Mbit/s | 9 (3) | 30.0 (min 29.0) | 9 ms |
| HEVC 2160p30 London 20 Mbit/s | 0 (0) | 30.0 | 4 ms |
| HEVC 2160p30 forest 50 Mbit/s (stress) | 328 (323) | 26.1 | 1.1 s |

The decoder lead of V0.0.2 (VP9 1440p 13 pictures instead of about 7) takes Elden's dropped pictures from 33 to 3.
HEVC 4K keeps V0.0.1's set-up (10 pictures); its forest clip drops 5 - 9 in one heavy passage (the "mem" run 5, the
seek entry 6) - the decoder at its limit there, as in V0.0.1 (3).

**Run "media" (20:38, run-20261203-203853).** The 32 container test media: 28 to their end (the files whose video the
player cannot decode - H.264, AV1, VP9 profile 2, MPEG-2 - now play their sound alone, with a note), 4 refused with
their reasons (AV1 + AC-3 in MP4, HEVC Main 10, HEVC 4:2:2, AVI). The dropped pictures of this run come from its
screenshots (the UI stands 1.5 s each), as in V0.0.1.

**Run "mem" (20:45, run-20261203-204529).** The decoders one after the other (HEVC 4K 50 Mbit/s, VP9 1440p, HEVC
4K, VP9 4K, HEVC 1080p ...): every one opened, VP9 1440p60 right after HEVC 4K dropped 1 picture.

**Run "ui" (20:30; again 20:57, run-20261203-205701).** Home with the gallery card (6 videos, 13 titles, 18 pictures:
the test folders), the browser, the info screen with V0.0.2's libraries and licences, the settings, the gallery's three
tabs, the music player from a sound file and back: 4 entries, 0 failed, 17 screenshots. The first run had left out its
first entry: 25 actions in one line, more than the 24 an entry took - `ui_test.c` takes 32 now.

### TEE's console rules in every run

V0.0.1 and V0.0.2 alike: started from the XMB with `play.ps3` only, at GPU 500 / VRAM 650 (checked before and after each run); the slot's own
EBOOT.BIN backed up before and put back after each run, read back and compared (after the two hangs by hand once TEE
had restarted the console); flags renamed, never deleted; nothing in dev_flash, no `install.ps3`; the app never ended
from outside before its end line - on the hangs it was left alone and TEE restarted the console by hand; TEE Vanced
told before, during and after.

### Not checked on the console

Quitting from the XMB's PS menu ("Quit Game": the system's exit request, `mp_quit_requested`). The runs above ended
through the UI's own quit after the playlist; the system's request is TEE's check once the pkg is installed - ending
an app from outside while the RSX works is what TEE's rules forbid the scripts.
