# TEE Media Player PS3 - architecture (V0.0.1, V0.0.2)

A media player for the PlayStation 3 (PSL1GHT homebrew) on TEE's own decoders: TEE VP9 (`vp9/baustein/tee_vp9`) and
TEE HEVC (`hevc/baustein/tee_hevc`) on the SPEs, Opus (libopus over TEE's Opus block) and AAC (faad2) on the PPU, a
modern 10-foot UI drawn by the RSX, with sounds for every action. Name on the XMB: **TEE Media Player PS3 V0.0.1**,
title id `TEEM00001`.

## Layout

```
player/
  src/core/       the interfaces (mp_*.h) - the contract between the parts; nothing else lives here
  src/render/     the draw list's portable part and the text layer (mp_render.h, mp_font.h)
  src/demux/      containers (mp_demux.h)
  src/audio/      mixer, stream ring buffer, resampler, Opus / AAC decoders (mp_audio.h)
  src/playback/   the video decoder adapters and the player engine (mp_video.h, mp_player.h)
  src/ui/         the design system, widgets, screens, navigation, settings, strings (German / English)
  src/app/        mp_main: the app's loop (input -> UI -> draw -> sound)
  src/plat/ps3/   PSL1GHT: main, threads, files, volumes, pad, sysutil, log, render_rsx.c, audio_out.c
  src/plat/mac/   the simulator: main, pthreads, files, scripted input, render_soft.c (PNG), audio_out.c (WAV)
  assets/tools/   Mac tools that make the assets; assets/gen/ their output as C (fonts, icons, sounds)
  ps3/            the PSL1GHT build (Makefile, fragment / vertex programs, pkg files) -> TEEM00001 pkg / EBOOT.BIN
  mac/            the simulator build (clang) -> mp_sim
  tests/          per part: tests and their oracles
  tools/          media for tests (made from the project's test streams with ffmpeg), console scripts
  docs/           this file, TESTING.md, CREDITS.md (fonts: SIL OFL 1.1; libopus BSD; faad2 GPL)
```

The decoders are used as the building blocks they are (their folders compiled in, unchanged); the player never
changes them.

## Threads (PS3: two PPU hardware threads, six SPEs)

| thread | does | priority |
|---|---|---|
| UI (main) | input, UI state, draw list, `mp_player_frame`, flip at the vertical blank | high |
| audio out | the mixer: UI sounds + the stream's ring buffer -> the audio port, 256 frames a block | highest |
| reader | demux -> `mp_vdec_feed`, audio packets -> queue | normal |
| audio decode | Opus / AAC packets -> PCM -> `mp_astream_write` | normal |
| decoder | the building block's own PPU thread (tee_vp9 / tee_hevc) and its SPU threads | its own |
| probe | the browser's quick looks at files (`mp_demux_probe`), one at a time | low |

## Playback

The reader keeps the decoder's input full and the audio queue about 1 s ahead. The audio clock (the sample heard
now, `mp_astream_clock_us`) is the master: once a display frame the UI asks `mp_player_frame` for the picture whose
pts is due when the coming frame reaches the screen; pictures already late are released and counted. Without sound
the clock is the system clock from the first picture. Pause stops the stream (silence, the clock stands); seek: stop
the reader, release every picture, flush decoder and stream, `mp_demux_seek` to the key frame at or before the
target, `mp_vdec_skip_before(target)`, feed again.

Pictures are drawn where the decoder wrote them: its picture block is registered with the renderer
(`mp_r_register_memory` - on the PS3 mapped for the RSX once), and `mp_r_video` samples the three planes with a
fragment program (BT.709 / BT.601, video / full range), scaled to the screen with its aspect ratio (black bars).

## The renderer

A draw list of quads, each with a shape kind (rounded rectangle with gradient / soft edge / stroke, circle,
triangle, image, SDF glyph or icon, video). The PS3 backend writes the quads into a vertex buffer in main memory
and draws them with five fragment programs (shape, image RGBA, image A8, SDF, YUV) written in
NV_fragment_program2 assembly like TEE VP9's `yuv.fpasm`; textures of the UI (font atlases, icons) live in the RSX's
local memory. The Mac backend evaluates the same signed-distance formulas per pixel in float and writes PNG files -
the simulator's screenshots are how the design is checked before the console.

## Design system (the "very modern" look)

- **Canvas** 1920 x 1080 units, safe area 96 left / right, 64 top / bottom.
- **Colours**: background `#070B14` -> `#0E1526` (vertical), with two large soft glows (teal `#2DD4BF`, violet
  `#7C6CFF`, about 18 % opacity, radius 600, soft edge 400) drifting slowly (30 s cycle); surfaces `#151E33` at 78 %
  with a 2-unit inner line of white at 6 %; text `#F4F7FB` / secondary `#A9B4C8` / muted `#6B7790`; accent gradient
  teal -> violet; success `#34D399`, warning `#FBBF24`, error `#F87171`.
- **Type** (Lato): display 72 Light, title 56 Light, heading 40 Regular, body 32 Regular, caption 26 Regular,
  badge 22 Bold with +1.5 tracking; numbers in the statistics overlay Source Code Pro 24.
- **Cards**: radius 28, shadow (soft 48, offset 16 down, black 45 %); focus: scale 1.06 with an ease-out of 180 ms,
  a 4-unit outline in the accent gradient and a glow (soft 24, accent 50 %), the label brightens.
- **Lists**: rows 88 high, radius 20, the focused row tinted with the accent and a 6-unit accent bar on the left;
  icons 48.
- **Motion**: focus 180 ms ease-out cubic; screen changes 280 ms (fade + 40-unit slide in the direction of travel);
  the player's on-screen display fades in 200 ms, out 300 ms after 3 s without input; a spinner (a rotating arc in
  the accent) while opening / buffering.
- **Sounds** (`mp_assets.h`): move, select, back, error, play, toggle, startup - quiet by default (60 %), switchable
  in the settings.

## Screens

1. **Start** (about 1.6 s): "TEE" and "Media Player" fade and scale in, an accent line sweeps; the startup sound.
2. **Home**: header (app name, version, clock); a row of large cards: one per volume (USB 1 ..., Interne
   Festplatte) with icon, label and free space, then "Einstellungen" and "Info". Left / right move the focus, OK
   opens.
3. **Browser**: breadcrumbs of the path; on the left the list (folders first, then media files by name; with the
   setting "Alle Dateien" every file); on the right an info card for the focused item: icon, name, size, date, and
   for media the probe's chips (format, video codec / size / frame rate, audio codec, duration) or why it cannot be
   played. OK opens a folder or plays a file; back goes up; L1 / R1 page.
4. **Player**: the picture full screen; the on-screen display on any key (always while paused): title and clock at
   the top; at the bottom a progress bar (position, buffered, the seek target while seeking), times, chips
   ("VP9 · 2560 x 1440 · 60 fps · Opus"), and a hint row. Left / right seek 10 s, L1 / R1 60 s, OK / start pause,
   triangle the statistics overlay (decoder line, SPEs, decode fps, dropped pictures, A/V offset), back stops and
   returns to the browser. At the end: "Ende", back to the browser after 2 s. Errors: a toast with the warning icon.
5. **Settings**: UI sounds on / off and their volume, statistics overlay by default, all files in the browser,
   language Deutsch / English - kept in the app's folder (`settings.cfg`).
6. **Info**: the app and its version, the decoders' versions, the controls, the credits (Lato, Source Code Pro:
   SIL OFL 1.1; libopus; faad2).

## Formats of V0.0.1

| container | video | audio |
|---|---|---|
| WebM / Matroska | VP9 (profile 0), HEVC Main | Opus, AAC |
| MP4 / MOV | HEVC Main (hvc1 / hev1), VP9 (vp09) | AAC, Opus |
| IVF | VP9 | - |
| HEVC Annex B (.hevc / .265 / .h265) | HEVC Main | - |

Not yet (listed by the browser with the reason): H.264, AV1, MPEG-1 / 2, Main10 / HDR, VP9 profile 2, AC-3 / E-AC-3 /
DTS / FLAC / Vorbis sound (the picture plays without sound, with a note), subtitles, network sources.

## V0.0.2: library, gallery, music, pictures

TEE 2026-12-03: the app watches `/dev_hdd0/TEE_mediaplayer` live and becomes a gallery like a phone's.

- **The library** (`src/library`, `mp_library.h`): the folders `video/`, `audio/`, `bilder/` under the root, made at
  the start when missing (nothing is ever deleted); a low-priority thread looks every 1.5 s (an unchanged folder costs
  one listing), lists per kind (folders first, natural order, 4 levels), probes media files once (a file still being
  copied in waits until its size stands), marks new files until they are opened (`library.seen` in the data folder;
  the very first start counts what is there as seen), and counts the files that arrived for the home screen's note.
  Held while a video plays (the disk is the reader's).
- **The gallery** (`src/ui`): the home screen's first card "Galerie" with live counts; a screen with the tabs
  Videos / Musik / Bilder (L1 / R1), grids of cards for videos and pictures (thumbnails for pictures), rows for music,
  folders, format / codec / resolution / duration chips, "NEU" marks, empty states that say where to put files.
- **Music**: sound-only files play through the same engine without a decoder or SPE (`mp_player.h`: sound_only, the
  tags); a music session in the UI owns that player - the folder as the queue, next / previous, shuffle / repeat, the
  next title at the end - and plays on while the user browses (a mini bar on home and gallery); a video stops it
  (there is one sound stream). Formats: Opus / AAC / PCM in Ogg, WAV, ADTS, M4A, MKA, WebM; MP3, FLAC and Vorbis through
  minimp3, dr_flac and stb_vorbis.
- **Pictures** (`src/image`, `mp_image.h`): JPEG / PNG / BMP / GIF through a static copy of stb_image on the PPU (from
  a worker thread, never the UI thread) with the module's own memory accounting - rows scaled with a box filter as
  they come, no full-size RGB copy, no floating point (the same bytes on the PPU and the Mac) - EXIF orientation,
  thumbnails cached in the data folder (`thumbs/`, at most 2000, checked against the picture's size and time). Two
  limits: 64 megapixels (8000 x 8000) and a 120 MB budget the decodes share, estimated from the header (a 12 MP JPEG
  needs 24 MB, a 12 MP RGBA PNG 92 MB). The library lists a picture with its format and size from the header
  (`mp_image_info_why`), never while held. Its blocks of 1 MB and more come from `mp_big_alloc` (pages that go back to
  the system when freed); when the system has none, the module calls the app's hook (`mp_image_on_low_memory`) and
  tries once more - the app gives back the player's picture block there (`mp_player_give_back_memory`), which the
  player keeps after a video for the next one (up to 146 MB: a picture after a video found too little otherwise).
- **The viewer and the thumbnails** (`src/ui/ui_pics.c`, `scr_viewer.c`): two worker threads at low priority decode
  with the picture module - one the gallery's thumbnails (the visible cards first, cut to the card's shape), one the
  viewer's pictures (fitted to the display, the neighbours ahead, a window of the picture at the zoom's size) - so that
  a large photo never keeps the cards waiting; the UI thread only says what it wants and makes the textures
  (`mp_render.h`: on the drawing thread). A picture's texture is made in bands of 1 MB of rows (a row of overlap so
  that the filter joins them without a seam), at most 1.25 MB a frame, so that no frame takes long; at most 48
  thumbnail textures live at once (the renderer has 256 in all), one far off screen goes after 1.5 s. While a video
  plays the pictures are held (`ui_pics_hold`: running decodes stop, nothing new starts); the gallery's thumbnail
  textures stay (up to ~13 MB of the RSX's local memory), the viewer frees its own when it closes. The viewer: the
  picture fitted (the thumbnail stretched while it loads), left / right the neighbours, L1 / R1 zoom up to the
  picture's own pixels with a small map of where the view is, the stick or the d-pad pans, triangle the info panel,
  START the slideshow (5 s a picture, a 1 s crossfade), a refused picture's reason; the chrome over dark gradients,
  gone after 3 s without a key, never in the slideshow.
- **One version number**: `MP_APP_VERSION` in `mp_plat.h` - the PS3 title, the simulator, the UI and the Makefile's
  PARAM.SFO title read it; `ps3/pkg/sfo.xml`'s APP_VER (00.02) is set by hand and checked by the tests. New in the
  assets: the sound `MP_SND_NOTIFY` (new files, a soft two-note chime) and the gallery's icons
  (`assets/gen/mp_icons_more.h`).
- **Sound extradata** (`mp_audio.h`): PCM - 3 bytes (bits, float, big-endian) and an optional WAVE channel mask;
  Vorbis - the three headers in Xiph lacing; FLAC - the 34-byte STREAMINFO; AAC from ADTS - the AudioSpecificConfig the
  demuxer builds from the header; packets are raw frames.
- **Third party**: libopus, FAAD2, minimp3, dr_flac, stb_vorbis and stb_image are built from a pinned source cache by
  `third_party/build_libs.sh` (`third_party/ORIGIN.md`), never copied into the repository.
- **The platform's log** writes through a ring and a writer thread (no thread waits for the console's disk); a watch
  thread logs where the UI thread stands when it stops for 3 s (`watch.txt` too); the test playlist's `PROBE` entries
  open a container in a thread of their own with the demuxer's steps logged. Lesson of V0.0.1's console runs: a
  floating-point load from an address that is not word-aligned stops a PPU thread - file bytes are never read as
  float / double directly. Stores trap the same way. The demuxers and the sound decoder go further: they keep no float
  or double in their structures, convert through `dmx_i2d` / `dmx_d2i` (on the PPU GCC turns an int64-to-double
  conversion into a float load straight from the variable's memory), read float bits through `dmx_f32_bits` /
  `dmx_f64_bits`, and mark buffers with `word_aligned()`, so that every floating-point load and store in their PPU
  listings is provably word-aligned; `tests/demux/build_check.sh` compiles them with the shipped flags
  (`player/ps3/Makefile`) and `tests/demux/ppu_floats.mjs` checks every load and store form, with planted controls.
  The picture module uses no floating point at all.
- **The statistics panel** is compact (20-unit numbers, 27-unit lines).

