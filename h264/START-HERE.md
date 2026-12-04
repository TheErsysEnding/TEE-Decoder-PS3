# TEE Decoder 1.3.0 – start here

**For a Claude session that builds the decoder into an app** (first: TEE Vanced). Talk with TEE (the user) in
German.

This folder is TEE's project folder `~/Desktop/CLAUDE-CODE/TEE-Decoder PS3`, or a ZIP copy of it.
- **The master:** that folder on TEE's Mac stays the master. Fix and improve the decoder there, never inside an
  app, and copy the module into the app again afterwards (`baustein/install.sh`).
- **What a ZIP leaves out:** the old rounds' raw console logs (only the markdown tables are in it) and the test
  streams. The streams are on TEE's Mac and PS3; see the guide's "Testing".

## What it is

TEE's own H.264 decoder on the PS3's SPEs. YouTube's 1080p60 plays at 60 fps; Sony's `cellVdec` manages about
35 fps at 1080p.
- **Since 1.3.0 it is a building block:**
  - An app feeds it access units with time stamps (Annex B, or MP4/MKV samples plus avcC) and takes the
    pictures out in display order.
  - **Seek:** `tdec_flush`.
- **Two tiers:**
  - 1 CABAC + 3 pixel SPEs: 60 fps up to 16 Mbit/s.
  - 2 + 4 SPEs: 85–92 pictures/s at 20 Mbit/s.
- **Platforms:** PSL1GHT, and Sony's Cell SDK as TEE Vanced uses it.
- **Picture only:**
  - The sound stays with the app. Every picture carries its pts for A/V sync.
  - TEE Vanced decodes AAC with `cellAdec` on 1 SPU, so it uses tier 1: 4 + 1 = 5 of 6 SPEs.
  - See "Sound" in the guide.

## State

- **Checked:**
  - Mac (both tiers, MP4-like feeding, seeks, starts mid-stream).
  - RPCS3.
  - The console, 7 Nov 2026: 18 runs, 12 600 pictures equal to ffmpeg's, time stamps right, the same speed as
    before, tier 2 paced at 20 Mbit/s without a late picture (`results/baustein/`).
  - The Cell SDK: compiles and links, also from C++.
- **Not yet:** `td_plat_cell.c` has not run on the console. The first Cell SDK app (TEE Vanced) checks it.

## Read in this order

1. `TEE-DECODER-INTEGRATION.md`: how to build it in. It has the SPE and memory budget, the build steps for
   PSL1GHT and the Cell SDK, the code, TEE Vanced's `decode-h264.h` mapped onto it, testing, and the rules.
2. `baustein/source/tee_decoder/tee_decoder.h`: the interface. Its top comment is the short manual.
3. The reference integration, the project's test app:
   - `ps3/source/main.c`: `feed_thread` and `play`, the 60 Hz display loop.
   - `ps3/source/gfx.c`: `gfx_map`, and `gfx_show`, which draws straight from the decoder's buffers through the
     RSX.
4. `baustein/ERKLAERUNG.md`: the same for TEE, in German.
5. Background:
   - `README.md` (English): design and every round.
   - `results/ERGEBNIS.md` (German): the measurements.

## What is where

| Path | What |
|---|---|
| `baustein/source/tee_decoder/` | **the module as an app gets it**: `tee_decoder.h` + `td_*` (made by `tools/make_baustein.sh`, do not edit) |
| `baustein/install.sh` | copies it into an app: `baustein/install.sh <the app's source folder>` |
| `baustein/rsx/` | the test app's RSX shaders (YUV → RGB, BT.709 limited range) |
| `ps3/source/` | the sources: `tee_decoder.c/h` (interface), `decoder.c/h` (core), `plat_ps3.c` (PSL1GHT), `plat_cell.c` (Cell SDK), the test app (`main.c`, `gfx.c`, `bench.c` ...) |
| `common/` | parser, picture buffers (DPB), reconstruction (shared with the SPU program and the Mac) |
| `ps3/spu_cabac/`, `ps3/spu_pixel/` | the SPU programs (built with `~/ps3dev`'s spu-gcc 9.5 only) |
| `mac/` | the Mac checks: `tdec_sim`, `tdec_sim_baustein` (the module folder itself), `pixel_tool` (the ffmpeg-checked references) |
| `tools/`, `ps3/tools/` | build, module, RPCS3 and console scripts and configs |
| `streams_ref/` | the check hashes of the test streams |

## Rules (TEE's, from experience)

- **SPEs:** never ask for more than 6. A 7th froze the console twice. The app plus the decoder must stay within
  6.
- **TEE's PS3** (<PS3-IP>, sometimes .123; webMAN MOD, FTP without password):
  - **Allowed without asking:** reading and uploading.
  - **Packages** go to `/dev_hdd0/packages/` with a telling name. Read them back and compare the sha256.
  - **Ask TEE** before anything is installed or started. TEE installs and starts.
  - **Never** use webMAN's `install.ps3` (it froze the console twice), and never touch `dev_flash` or
    `dev_blind`.
- **Toolchains:**
  - The PSL1GHT side was built and measured with `~/ps3dev` (GCC 13). The games' GCC 7.2 toolchain is a
    different one; mixing them up froze the console once.
  - The Cell SDK is on TEE's Windows mini PC, reached over SSH (LAN only).
- **RPCS3's times mean nothing.** Pictures, logs and behaviour do. Use an own `HOME` for RPCS3 and kill only
  your own instance.
