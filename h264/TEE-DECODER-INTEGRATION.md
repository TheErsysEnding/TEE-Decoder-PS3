# Integrating the TEE Decoder

**For a Claude session that builds the TEE Decoder into a PS3 app** – TEE Vanced first, later perhaps a
Movian-like player or a game. This file explains how.

The module is an H.264 decoder of TEE's own. It runs on the SPEs and decodes YouTube's 1080p60 at 60 fps. Sony's
`cellVdec`, which TEE Vanced used until now, manages about 35 fps at 1080p.

- **Project:** `~/Desktop/CLAUDE-CODE/TEE-Decoder PS3`. The path has a space; `ps3/build.sh` copes with
  that.
- **The module:** `baustein/source/tee_decoder/`. It is made from the project's sources by
  `tools/make_baustein.sh` and copied into an app by `baustein/install.sh`.
- **Interface:** `baustein/source/tee_decoder/tee_decoder.h`. Its comment at the top is the short manual.
- **Reference integration:** the project's test app.
  - `ps3/source/main.c`: `feed_thread`, `play`.
  - `ps3/source/gfx.c`: `gfx_map`, `gfx_show`.
  - It feeds a stream access unit by access unit, shows every picture at 60 Hz straight from the decoder's
    buffers through the RSX, and releases each one once the RSX has read it.

---

## What it decodes

- **Supported:**
  - H.264 High Profile and Main Profile.
  - 8 bit, 4:2:0, CABAC.
  - Progressive frames, one slice per picture.
  - Up to 1920 × 1088.
  - This is what YouTube serves as `avc1` up to 1080p60, and what x264 makes by default.
- **Not supported:** CAVLC (Baseline), interlaced pictures, several slices per picture, 10 bit and 4:2:2.
  - Such a stream stops with a clear error from `tdec_error()`, for example `more than one slice per picture
    (not supported)`. It never shows garbage.
  - Camera files, TV recordings and Blu-ray rips often have several slices per picture. YouTube's do not.
- **Start anywhere:** a stream may start at any point. Pictures before the first IDR or I picture are dropped.
  A reference missing after an open GOP is replaced by the nearest one; the log says so.
- **Output:** pictures come out in display order. Each one carries the time stamp its access unit was fed with
  (`pts`, passed through unchanged).

## The two tiers

| Tier | SPEs | Measured on the console (1080p60, every picture equal to ffmpeg) |
|---|---|---|
| `TDEC_TIER_1` | 1 CABAC + 3 pixel = **4** | 60 fps up to 16 Mbit/s with 19–30 % headroom (71.6–77.9 pictures/s at full speed). At 20 Mbit/s 2 of 3 test streams hold. |
| `TDEC_TIER_2` | 2 CABAC + 4 pixel = **6** | 85–91 pictures/s at 20 Mbit/s; paced at 60 Hz all three test streams without a late picture |

- Version 1.3.0 measured them again on 7 Nov 2026 (`results/baustein/`), as the module in the test app.
  - 12 600 pictures, all equal to the reference, no time stamp wrong.
  - The same speed as 1.2.1.
  - Paced at 60 Hz, picture by picture: tier 1 held all three streams at 16 Mbit/s and two of three at
    20 Mbit/s. Tier 2 held all three at 20 Mbit/s with 0 late and 0 dropped.
- YouTube's 1080p60 H.264 is 3–12 Mbit/s, so **tier 1 is the default**. It leaves 2 SPEs to the app (audio
  decoding, for example).

## Sound

The module decodes the picture only; the sound stays with the app.
- **TEE Vanced already has it:**
  - Yo! Player decodes AAC with `cellAdec` (1 SPU), also YouTube's separate DASH audio stream
    (`createVideoPlayerSplit`).
  - The sound output drives the clock: `video-player.c` shows the picture whose pts is due. Keep all of that.
- **Sync:**
  - Every picture comes out with the pts its access unit was fed with, unchanged. The console checked this on
    12 600 pictures, and none was wrong.
  - Feed the same time base the sound uses, and show each picture when the sound's clock reaches its pts. Yo!
    Player does exactly that with `cellVdec`'s pictures today.
- **Seek:** reset both. `tdec_flush` resets the picture; the sound decoder needs its own reset (`resetAacDecoder`).
- **SPEs:** the sound decoder's SPU counts against the 6 (see below).
- **Other apps** need a sound decoder of their own: AAC through `cellAdec`, or a decoder on the PPU. The PPU has
  room, since the picture runs on the SPEs.

---

## Before you start – check these

1. **SPEs:**
   - The decoder takes its SPEs at `tdec_open` and gives them back at `tdec_close`: 4 for tier 1, 6 for tier 2.
     Each is a raw SPU thread group of its own.
   - **App plus decoder must not exceed 6 SPEs.** A 7th (`sys_spu_initialize(7, …)`) froze TEE's console twice.
   - `tdec_open` calls `sys_spu_initialize(6, 0)` once. If the app did that already, the call fails harmlessly.
   - **Other SPU users count too:**
     - Sony's decoders (`cellVdec`, `cellAdec`) run SPU threads of their own while they are open.
     - A SPURS instance holds the SPUs it was made with for as long as it lives.
   - **TEE Vanced** (checked in its sources on 7 Nov 2026):
     - `cellVdec` (`libs/simple-lib-av/src/decode-h264.c`) takes 4 raw SPU threads. It goes away when this
       decoder replaces it.
     - `cellAdec` decodes the AAC sound (`decode-aac.c`) on 1 SPU while a video plays, and it stays.
     - So it is **tier 1: 4 + 1 = 5 SPEs.** Tier 2 (6 SPEs) does not fit next to the sound decoder.
     - TEE Vanced uses no SPURS, and decodes its PNG/JPEG thumbnails on the PPU.
2. **Memory** (defaults, as measured):

   | Item | Size |
   |---|---|
   | Picture buffers: 16 at 1080p, `pictures` | 65 MB |
   | CABAC records ring, `records_bytes` | 32 MB |
   | Input ring, `input_bytes` | 8 MB |
   | Slice data ring | 4 MB |
   | NAL buffer and the rest | about 2.5 MB |
   | **Total** | **about 112 MB** |

   - A leaner setting for YouTube (up to about 12 Mbit/s): `pictures = 10`, `records_bytes = 16 MB`,
     `input_bytes = 4 MB`. That is about 66 MB.
     - In the Mac simulation karts at 16 Mbit/s came out complete and equal to the reference with it. It has not
       been measured on the console.
     - With too few picture buffers the decoder waits. It needs at least the stream's reference pictures + 2;
       YouTube uses 3–4.
   - `tdec_open` fails with a clear message when memory is short.
3. **Threads:**
   - `tdec_open` starts one PPU thread, `teedec`, at priority 600 with a 64 KB stack. It sleeps on an event
     queue whenever it has nothing to do.
   - Feeding (`tdec_feed`) and taking pictures (`tdec_get_picture` / `tdec_release_picture`) may each run on any
     one thread of the app.
   - `tdec_flush` and `tdec_close` must only run while no thread is feeding.
4. **One decoder at a time.** The platform layer is a singleton.
5. **Toolchains.** The SPU programs come as C arrays (`td_spu_images.c`), so the app needs no SPU toolchain and
   gets exactly the code that was measured.
   - **PSL1GHT** (`~/ps3dev`, GCC 13): built and run on the console.
     - Use `td_plat_ps3.c`, not `td_plat_cell.c`.
     - Not tried with the games' GCC 7.2 toolchain. The PPU code is plain C99, but check it with RPCS3 first.
   - **Cell SDK 4.75** (TEE's mini PC, `ppu-lv2-gcc` 4.1.1): every file compiles with `-Wall` without a warning,
     and a test program links (7 Nov 2026).
     - Use `td_plat_cell.c`, not `td_plat_ps3.c`.
     - No library beyond the default ones (libc, liblv2) is needed.
     - **`td_plat_cell.c` has not run on the console yet.** The first Cell SDK app checks it (see "Testing").
   - **C++:** `tee_decoder.h` has `extern "C"`. Compile the module's `.c` files as C.
6. **File and symbol names:**
   - Every file of the module starts with `td_` or `tee_decoder`. PSL1GHT's flat `build/` folder would
     otherwise let equal names overwrite each other silently.
   - Every internal global symbol is renamed to `tdec__…` by `td_names.h`. Only the interface (`tdec_*`) and the
     SPU arrays (`tdec_spu_cabac`, `tdec_spu_pixel`) are visible, so nothing clashes with the app's own
     `plat_init` or `h264_parse_sps`.

## Rules from experience – please keep them

- **Never change module code inside an app.** Change the project's files (`ps3/source/`, `common/`), run
  `ps3/build.sh`, then `tools/make_baustein.sh`, then `baustein/install.sh`; otherwise the copies drift apart.
- **Decoder changes** only with the Mac checks:
  - `cd mac && make tdec_sim tdec_sim_baustein`, then the streams below. Every picture is compared with the
    references that `mac/pixel_tool` checked against ffmpeg.
  - Then the console run with the test app.
- **TEE's PS3** (<PS3-IP>, sometimes .123; webMAN MOD, FTP without password):
  - **Ask TEE first** before installing or starting anything on it.
  - **Allowed without asking:** reading (ping, FTP listing and download, logs) and uploading.
  - **Packages** go to `/dev_hdd0/packages/` with a telling name. Read them back over FTP and compare the
    sha256. TEE installs them through the Package Manager.
  - **Never** use webMAN's `install.ps3` (it froze the console twice), and never touch `dev_flash` or
    `dev_blind`.
- **SPU programs:** never ask for more than 6 SPEs. Never build the SPU programs with another compiler than
  `~/ps3dev`'s spu-gcc 9.5. The measured speed depends on it, and `td_spu_images.c` carries it into every app.

---

## Step 1: copy the module into the app

```bash
~/Desktop/CLAUDE-CODE/TEE-Decoder\ PS3/baustein/install.sh <the app's source folder>
```

This creates or replaces `<source folder>/tee_decoder/` and touches nothing else. Run it again after every
change of the module.

## Step 2: build

**PSL1GHT Makefile** (the variable names are those of PSL1GHT's template):

```make
SOURCES		+=	source/tee_decoder
INCLUDES	+=	source/tee_decoder
# the Cell SDK's platform layer is not for PSL1GHT:
CFILES		:=	$(filter-out td_plat_cell.c,$(CFILES))
```

- If the Makefile collects `CFILES` with a wildcard over `SOURCES`, put the `filter-out` after that line.
- No library beyond `-llv2` (always there) is needed.

**Cell SDK / Visual Studio (TEE Vanced):**
- Add every `.c` of `tee_decoder/` to the project except `td_plat_ps3.c`.
- Add the folder to the include path.
- Compile them as C (the project's `.cpp` files include `tee_decoder.h`, which has `extern "C"`).
- `td_spu_images.c` is about 760 KB of source (150 KB of data). That is normal.

## Step 3: code

```c
#include "tee_decoder.h"

tdec_config c;
char err[200];
tdec_default(&c);              /* tier 1, up to 1920 x 1088, 16 picture buffers */
c.log = my_log;                /* optional: void my_log(const char *line), from any thread */
tdec *d = tdec_open(&c, err, sizeof(err));     /* SPEs start; NULL: err says why */
```

**Feeding** (the demuxer's thread):
- One call per access unit, i.e. one picture's NAL units in decode order.
- `tdec_feed` copies the data, so the caller's buffer is free again at once.
- It returns 0 when the input ring is full. The decoder is then ahead; wait a millisecond and try again.

```c
/* MP4 / MKV: the avcC box (codec private data) once, then the samples as they are */
int fmt = tdec_feed_avcc_config(d, avcc, avcc_size);       /* returns 4 (or 1, 2): the samples' length size */
while ((r = tdec_feed(d, sample, sample_size, fmt, pts)) == 0)
	sleep_a_millisecond();

/* Annex B (.264, MPEG-TS, Yo! Player's demuxer output): TDEC_ANNEXB; tdec_next_au cuts a buffer into access units */
while ((r = tdec_feed(d, au, au_size, TDEC_ANNEXB, pts)) == 0)
	sleep_a_millisecond();

tdec_end_of_stream(d);         /* at the end: the rest comes out, then tdec_get_picture returns -1 */
```

**Display** (the render thread, at every frame):

```c
tdec_picture pic;
if (tdec_get_picture(d, &pic) == 1) {          /* the next picture in display order (1), none yet (0), the end / an error (-1) */
	/* pic.y / pic.u / pic.v: the visible picture's top left sample; pic.stride_y / pic.stride_c; pic.width x pic.height
	   (e.g. 1920 x 1080; chroma half of each); pic.pts; pic.offset_y/_u/_v: offsets into the picture memory block */
	draw(&pic);
	...once the RSX has read it (a label / fence):
	tdec_release_picture(d, &pic);
}
```

- **Hold at most 3 pictures at a time.** A held picture keeps its buffer, and with too few free buffers the
  decoder waits.
- **Pacing:** the test app keeps the pictures it has taken in a small queue. At every vertical blank it shows
  the newest one that is due and releases the older ones as dropped (`play()` in `ps3/source/main.c`).
- **Picking by pts:** an app with a clock (audio) does the same with the pts.
- **Present on vsync. The PS3 shows 59.94 pictures a second, not 60.** A 60 fps video then has one picture too
  many about every 17 seconds.
  - TEE Vanced's first build without vsync hitched every few seconds. With vsync it ran steadily at 60 fps
    (7 Nov 2026: tier 1 plus `cellAdec`, 5 SPEs).
  - With the sound as the clock, the player skips that one picture now and then, which is hardly visible.
  - To skip none, play the sound 0.1 % slower (resample it).
  - Never show every picture on vsync while the sound runs at full speed: the lips drift by 60 ms per minute.

**Drawing:**
- **Straight from the decoder's buffers** (no copy, what the test app does):
  1. Map the picture memory block for the RSX once, with `gcmMapMainMemory` / `cellGcmMapMainMemory`. Get it
     with `tdec_picture_memory()`, or give the decoder your own 1 MB aligned block in `c.picture_memory` /
     `c.picture_memory_bytes` (`tdec_picture_memory_size(&c)` bytes).
  2. Use three 8-bit textures (Y, U, V) at the block's RSX offset plus `pic.offset_y/_u/_v`, linear, with pitch
     `pic.stride_y` / `pic.stride_c`.
  3. Convert the colours in a fragment program: BT.709, limited range.
  - `baustein/rsx/yuv_fp.asm` and `quad_vp.asm` are the test app's shaders. `gfx_show()` in `ps3/source/gfx.c`
    sets the textures and draws the quad (PSL1GHT's `rsx*` calls; with libgcm they are the `cellGcmSet*` of the
    same names).
  - The planes have a 64-sample border (32 for chroma). `gfx_show` starts its textures there, so their offsets
    stay 128-byte aligned.
- **As a copy:** `tdec_copy_i420(&pic, buf)` packs Y, U and V of the visible size one after the other
  (width × height × 3 / 2 bytes) on the PPU. At 1080p60 that is about 190 MB/s of copying.

**Seek:**
1. Stop feeding.
2. Release every picture (and let the RSX finish with them).
3. Call `tdec_flush(d)`. The SPEs restart in a few ms.
4. Feed from the new position's key frame on.

The SPS and PPS are kept, so an MP4 needs no second `tdec_feed_avcc_config`.

**End:** `tdec_close(d)`. The SPEs and the thread stop, and the memory is freed. The block passed in
`c.picture_memory` stays the app's.

### TEE Vanced: replacing `cellVdec`

Yo! Player's `libs/simple-lib-av/include/decode-h264.h` maps onto this module one to one:

| decode-h264.h | TEE Decoder |
|---|---|
| `createH264Decoder(w, h, level, refs)` | `tdec_open` (size, level and references come from the stream itself; nothing to rewrite) |
| `decodeAuH264(d, au, size, pts)`: 0 fed, 1 queues full | `tdec_feed(d, au, size, TDEC_ANNEXB, pts)`: 1 taken, 0 full |
| `getAuBacklogH264` | not needed: `tdec_feed` copies, the caller's buffer is free at once |
| `getFrameH264(d, yuv, &w, &h, &pts)` | `tdec_get_picture` + `tdec_copy_i420` + `tdec_release_picture` (or draw without the copy, see above) |
| `resetH264Decoder` | `tdec_flush` |
| `destroyH264Decoder` | `tdec_close` |

- `getFrameH264` packs the **coded** size (e.g. 1088 rows) into its buffer. `tdec_copy_i420` packs the
  **visible** size (1080 rows). Copy row by row into the old layout, or make the upload use the visible size.
- `cellVdec`'s pitfalls go away: the exact coded size it had to be told, the reference count rewritten down,
  and the console lock-up with a wrong size.

---

## Testing

- **On the Mac** (`mac/`, after `make tdec_sim tdec_sim_baustein`):
  - The streams are in `~/Desktop/CLAUDE-CODE/TEE-CABAC-SPU-TEST/streams/` (8, 12, 20 Mbit/s and the
    verify streams) and `~/Library/Caches/tee-decoder-streams/` (16 Mbit/s, made by `tools/make_streams16.sh`).
    The references are in `streams_ref/*.dref`.
  - `tdec_sim_baustein` runs the module exactly as it is copied into apps, with the renamed symbols.

  ```bash
  mac/tdec_sim -c 1 -p 3 -a 4 <stream.264> streams_ref/<stream>.dref              # MP4-like: avcC + 4-byte lengths
  mac/tdec_sim -c 2 -p 4 -j -i 2048 -F 300:480 <karts_20M.264> streams_ref/karts_20M.dref   # tier 2, feeder with pauses, seek
  mac/tdec_sim_baustein -c 1 -p 3 -k 100 -F 200:50 <synth_20M.264> streams_ref/synth_20M.dref  # start mid-stream, seek back
  ```

- **On the console, the module alone:** the test app (`ps3/build.sh`, then `ps3/tools/upload.sh` with
  `ps3/tools/decoder_baustein.cfg`). It decodes the test streams with both tiers. Every picture is hashed and
  compared with the reference, and every time stamp is checked. The log goes to `/dev_hdd0/tmp/teedecoder/`.
- **In the app:**
  1. Play TEE's test video 97id4jD7keo (1080p60) and watch it.
  2. Log `tdec_pictures_decoded()` per second, and log the times `tdec_feed` returned 0.
  3. For a hard check, hash the pictures as the test app does (`td_pichash.h`, `pichash_picture` over the
     visible planes). Compare with a reference that `mac/pixel_tool -d` makes from the same stream bytes.
- **Cell SDK:** the first Cell SDK app also checks `td_plat_cell.c`:
  - The SPEs start (the log line `4 SPU threads running`).
  - Pictures come out.
  - A seek works (`tdec_flush`).
  - The app ends cleanly.

## Changing the module

1. Change it in the project: the core is `ps3/source/decoder.c`, the interface `tee_decoder.c`, the platform
   `plat_ps3.c` / `plat_cell.c`; the parser, picture buffers and reconstruction are in `common/`.
2. `ps3/build.sh`: builds the test app and the SPU programs, and makes `data/td_spu_images.c`.
3. Check:
   - `cd mac && make tdec_sim tdec_sim_baustein`.
   - The Mac runs above.
   - RPCS3: `tools/rpcs3_run.sh … ps3/tools/rpcs3_baustein.cfg`.
   - The console.
4. `tools/make_baustein.sh`: assembles `baustein/source/tee_decoder/`, compiles it on its own with `-Wall`, and
   checks that only `tdec_*` symbols are global.
5. `baustein/install.sh <app source folder>` for every app that uses it.
