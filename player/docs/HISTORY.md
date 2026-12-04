# TEE Media Player PS3 - history

## V0.0.2 (3 December 2026)

TEE's wishes for the next update (3 Dec, 00:05): keep improving, a smaller statistics panel, and a library watched
live in /dev_hdd0/TEE_mediaplayer - videos, music and pictures listed with their formats, a gallery like a phone's.

- **The media library** (`src/library`, `mp_library.h`): the folders `video/`, `audio/` and `bilder/`, made when
  missing; a low-priority thread looks at them every 1.5 s (an unchanged folder costs one listing), down to 4 levels,
  up to 4096 items a kind; every file gets the demuxer's quick look (pictures: the picture module's look at their
  header) once, again when it changes; "new" until opened (kept in `library.seen`); held while a video plays.
- **The gallery** (`scr_gallery.c`): tabs Videos, Musik, Bilder with their counts, folders, cards and rows with
  formats, codecs, sizes, lengths, the reason a file cannot be played; the home screen's gallery card with live counts
  and a note when files appear (with its own chime).
- **Sound files and the music player** (`scr_music.c`, `ui_music.c`): Ogg (Opus, Vorbis), WAV / RF64 (PCM), ADTS
  AAC, raw MP3 and FLAC, sound-only WebM / Matroska / MP4, their tags; MP3 (minimp3), FLAC (dr_flac) and Vorbis
  (stb_vorbis) decoders besides Opus and AAC; the folder as the queue, shuffle, repeat, gapless ends trimmed; the mini
  bar on home and in the gallery while browsing.
- **Pictures** (`src/image`, `ui_pics.c`, `scr_viewer.c`): JPEG (progressive too, EXIF orientation), PNG, BMP, GIF
  through stb_image with the module's own memory accounting (no full-size copy, a box filter scaling the rows as they
  come, up to 64 megapixels and a 120 MB budget), thumbnails made by worker threads and cached, a viewer with zoom to
  the picture's own pixels (the part in view decoded again), pan, an info panel and a slideshow; textures written into
  the RSX's local memory in bands, at most 1.25 MB a frame.
- **Playback**: more decoder lead - VP9 up to 1080p 16 pictures, 1440p 13; HEVC 24 / 20 (4K as before) - sized by
  the memory free at the open; sound-only files (music) without a picture block; no write to the HDD on the UI
  thread.
- **UI**: the statistics panel smaller (20-unit numbers, 27-unit lines); the viewer's chrome on scrims dark enough
  for white text on white pictures.
- **A picture too large names its largest size** (TEE's wish, 3 Dec evening): "Bild zu groß (9000 × 9000)" and right
  below it "Höchstens 8000 × 8000 Pixel" - the largest picture of its kind (JPEG's sampling and progressive scan,
  PNG's colour and depth) and aspect that the viewer shows, exact to the pixel; in the gallery under the tile's
  warning sign.
- **A picture right after a video**: the player keeps its picture block for the next video (up to 146 MB); a picture
  that finds no memory for its decode now has it given back (`mp_image_on_low_memory`) - found in the driver's review.
- **Console tests**: a slideshow with music (`MUSIC ... KEEP`, the music's position every second: a stall shows),
  the largest pictures right after a video, `mklong.sh` for three minutes of test music.
- **On the console** (3 Dec, 20:06 - 21:00, TEE asleep): VP9 Elden 1440p60 drops 3 pictures in 44 s instead of 33,
  the other targets as V0.0.1 (1080p60 / 1440p60 / 4K30 VP9 and HEVC in real time, A/V within 9 ms); all 50 music
  entries of every format played to their ends; a 12 MP photo shows after 2.0 - 2.2 s, an 8000 x 8000 one after
  6.3 - 6.9 s, the UI at 59.9 - 60 fps meanwhile; the slideshow with music without a gap; files put in by FTP in the
  gallery after at most 1.3 s (docs/TESTING.md). Found and fixed there:
  - the viewer decoded a thumbnail of its own as the placeholder (1.8 s for 12 MP, 6 s for 64 MP) before the fitted
    picture - now the placeholder only from the cache, the thumbnail made from the fitted picture (0.1 s);
  - the test runs, started in a test slot as `/app_home/...`, took the installed player's data folder - now a run
    with the flag PLAY keeps its data in `/dev_hdd0/tmp/teemp/data`;
  - a playlist line of 25 actions was left out (the limit was 24; now 32); the log's build time is the build's.
- **Also**: the resampler kept the last 72 frames of every stream below 48 kHz (1.6 ms at 44.1 kHz) - found through the
  playback check's new to-the-sample lengths of Ogg Vorbis (leaf 2.5) and fixed; the info screen names V0.0.2's
  formats, libraries and licences.
- Built as seven leaves with acceptance gates (the unlazy method): library, sound files, playback, UI, MP3 / FLAC /
  Vorbis, the picture module, pictures in the app.

## V0.0.1 (2 December 2026)

The first version, started right after the decoder work of the same day (TEE VP9 0.4.12, TEE HEVC 0.2.3).

- **Playback** on TEE's own SPU decoders: VP9 (profile 0) through `tee_vp9` 0.4.12, HEVC Main through `tee_hevc`
  0.2.3 - all six SPEs for the one video playing; sound on the PPU: Opus (libopus 1.5.2 through TEE's Opus block),
  AAC (FAAD2 2.11.2), resampled to 48 kHz, mixed with the UI's sounds. The sound heard is the clock; pictures are drawn
  where the decoder wrote them (RSX, BT.709 / BT.601).
- **Containers**: WebM / Matroska (Cues, or an index by scanning the clusters; lacing; live streams of unknown size),
  MP4 / MOV (also fragmented, with mfra or sidx indexes; 64-bit boxes), IVF, HEVC Annex B. The browser names what it
  cannot play yet (H.264, AV1, MPEG-2, Main 10, VP9 profile 2, AC-3 sound, ...).
- **UI**: a 10-foot design system (night-blue gradient, teal / violet accents, Lato, signed-distance text and icons,
  soft shadows, focus scale and glow), screens start, home (volumes, settings, info), browser with an info card,
  player with its on-screen display and statistics overlay, settings (sounds, volume, statistics, all files,
  language Deutsch / English), info (versions, controls, licences); a sound for every action (move, select, back,
  error, play, toggle, startup).
- **Platform**: PSL1GHT on the PS3 (two PPU threads, the RSX through libgcm and fragment programs in
  NV_fragment_program2 assembly, the audio port, the pad with the console's own confirm button, the XMB's quit and
  overlay events), and a Mac simulator with the same renderer arithmetic (PNG screenshots), a virtual clock and
  scripted input for the tests.
- **Tests**: every part has its own checks (player/tests/*); console runs through a test playlist (the flag PLAY,
  src/ui/ui_test.c) - see TESTING.md.
- Built in eight parts with acceptance gates (the unlazy method): assets, renderer, containers, sound, platform,
  playback, UI, integration.
- **On the console** (2 Dec 2026, evening): the UI at 59.9 fps; 23 container test media to their end, 9 refused with
  their reasons; 1080p60 / 1440p60 / 4K30 VP9 and HEVC in real time (docs/TESTING.md). Found and fixed there:
  - every Matroska file froze the player while opening: GCC made the EBML float read an `lfs` / `lfd` straight from
    the element's address, and the PPU stops a thread on a floating-point load that is not word-aligned (RPCS3 and
    the Mac do not) - the float now goes through an aligned local;
  - VP9 1440p after HEVC 4K ran out of memory: the 4K picture block was kept - the block now lives in pages of its
    own outside the heap (`mp_big_alloc`) and goes back to the system when it is far larger than the next need;
  - the log no longer writes to the TTY; a watch thread logs where the UI thread stands when it stops for 3 s;
    `PROBE` entries of the test playlist open a container in a thread of their own with the demuxer's steps logged.

