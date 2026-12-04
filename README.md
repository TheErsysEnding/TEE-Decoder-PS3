# TEE Decoder PS3

TEE's own video decoders for the PlayStation 3, running on the SPEs of the Cell - **H.264**, **VP9** and **HEVC
(H.265)** - and **TEE Media Player PS3**, the media player built on them. Every decoder is bit-exact against the
reference decoders (every picture equals ffmpeg's) and measured on a real console. Each comes as a building block for
apps; TEE's apps use them: [TEE Vanced PS3](https://github.com/TheErsysEnding/TEE-Vanced-PS3) (YouTube, H.264 and
VP9), [TEE Witch PS3](https://github.com/TheErsysEnding/TEE-Witch-PS3) (Twitch, H.264) and
[TEE Media Player PS3](https://github.com/TheErsysEnding/TEE-Media-Player-PS3) (VP9 and HEVC).

| Folder | What | State |
|---|---|---|
| `vp9/` | **TEE VP9**: VP9 decoder (profile 0, up to 4K) on 2 entropy + 4 pixel SPEs, optional RSX prediction; the building block `tee_vp9` for apps (`vp9/baustein/`) | block **0.4.12** (tag `vp9-0.4.12`) |
| `hevc/` | **TEE HEVC**: HEVC (H.265) Main decoder (8-bit 4:2:0, up to 4096 x 2304) on the SPEs alone, 1 entropy + 5 pixel SPEs with the split following the load (and a swinging SPE); the building block `tee_hevc` for apps (`hevc/baustein/`) | block **0.2.3**: bit-exact on the console, real time up to 1440p60 at 35 Mbit/s and 4K30 at 20 Mbit/s, not yet at 4K30 50 Mbit/s and 4K60 - details in [HEVC](#hevc) |
| `player/` | **TEE Media Player PS3**: a media player for the PS3 on the two blocks - WebM / Matroska / MP4 / MOV / IVF / HEVC Annex B, Opus and AAC sound, a 10-foot UI drawn by the RSX with a sound for every action; since V0.0.2 a gallery of videos, music and pictures watched live in `/dev_hdd0/TEE_mediaplayer`, a music player (MP3, FLAC, Vorbis, Opus, AAC, WAV) and a picture viewer (JPEG, PNG, BMP, GIF); pkg `TEEM00001` | **V0.0.2** (tag `player-0.0.2`): 1080p60, 1440p60 and 4K30 of VP9 and HEVC in real time on the console - details in `player/README.md` (German), `player/docs/HISTORY.md` and `player/docs/TESTING.md` |
| `h264/` | **TEE Decoder**: H.264 High Profile decoder (8-bit 4:2:0, CABAC, up to 1080p) on 1 CABAC + 3 pixel SPEs or 2 + 4; the building block `tee_decoder` for apps (`h264/baustein/`), the one in TEE Vanced and TEE Witch | block **1.3.0** (tag `h264-1.3.0`): YouTube's 1080p60 in real time on 4 SPEs (87 pictures a second at full speed), every picture equal to ffmpeg's - details in `h264/README.md` |
| `encoder/` | encoder(s) for the PS3 | to follow |

**TEE Media Player PS3** has a page of its own with the packages to install (CFW and HEN):
[TheErsysEnding/TEE-Media-Player-PS3](https://github.com/TheErsysEnding/TEE-Media-Player-PS3) - its source is
`player/` here.

**This public repository starts at these versions (3 December 2026)**: VP9 0.4.12, HEVC 0.2.3 and the player
V0.0.2 and the TEE Decoder (H.264) 1.3.0, each with its tag; the development history before them is not published.
The documents still name older versions and their tags - those exist only in the private history, as does the
repository's earlier name TEE-PS3-Codecs.

## Licence

**GPL-3.0** (see `LICENSE`) for everything but `h264/`: you may use, change and share this code, also commercially - but a program you distribute
that contains it has to be published under the GPL-3.0 as well, with its source. Keep the copyright and licence notices
and say where the code came from.

Copyright (C) 2026 TEE (GitHub: TheErsysEnding).

**`h264/` (TEE Decoder) is under the LGPL-2.1-or-later** (see `h264/LICENSE`): parts of its CABAC decoding follow
the structure of FFmpeg's `libavcodec/h264_cabac.c`. Apps may link it without becoming LGPL themselves - TEE Vanced
and TEE Witch (Apache-2.0) do.

Third-party code inside (its own licences, all compatible with the GPL-3.0): see `THIRD-PARTY.md`.

## Patents

This is source code of codec implementations. **VP9** comes with Google's royalty-free patent grant
(`vp9/baustein/tee_vp9/libvpx.PATENTS`). **H.264 / H.265** are covered by patents held by many companies (patent
pools); whoever distributes binaries - above all commercially - is responsible for any patent licences their country
requires. This project is non-commercial, and this note is not legal advice.

## Getting it

```bash
git clone https://github.com/TheErsysEnding/TEE-Decoder-PS3.git
```

Check a building block in its folder with `sha256sum -c tee_vp9.sha256` (HEVC: `tee_hevc.sha256`). **Windows:** the
repository has a `.gitattributes` that turns off line-ending conversion, so the checksums hold.

## Building (H.264)

`h264/ps3/build.sh` (the test app) with the PSL1GHT toolchain; for an app copy the building block with
`h264/baustein/install.sh` - start with `h264/START-HERE.md` and `h264/TEE-DECODER-INTEGRATION.md` (English) or
`h264/baustein/ERKLAERUNG.md` (German). Its master is TEE's project folder; `tools/h264_import.sh` brings it here (the
embedded SPU programs' linked path taken out by `tools/scrub_spu_names.py`, as TEE Vanced ships them).

## Building (VP9)

`vp9/ps3/build.sh` with the PSL1GHT toolchain in `~/ps3dev`; the building block is packed by `vp9/tools/make_baustein.sh`.
Start with `vp9/baustein/START-HIER.md` (German) or `vp9/baustein/TEE-VP9-INTEGRATION.md` (English). The test streams
are not part of this repository (`vp9/tools/make_streams.sh`; `vp9/refs/` holds the references of the synthetic clips).

The console scripts read the PS3's address from `PS3_IP` (or `~/.tee-ps3-ip`); paths start at `$HOME`.

## HEVC

TEE's own HEVC decoder for the PS3 (`hevc/`, since 29 Nov 2026). The PPU parses NAL units, parameter sets and slice
headers and keeps the DPB; entropy SPEs decode CABAC and the CTU syntax of every slice segment into records; pixel
SPEs make the pictures from the records (prediction, transforms, deblocking, SAO). Version 1 decodes HEVC Main - 8-bit
4:2:0, every Main tool except tiles and dependent slice segments, up to 4096 x 2304, Annex B or MP4 / MKV samples - and
refuses Main10, 4:2:2 / 4:4:4, tiles and dependent slice segments with an error, never with garbage.

State on 2 Dec 2026, 11:34 (block 0.2.3: entropy round 4 and the pixel structural round, console, original clock,
SPEs alone; logs named in `hevc/README.md`). Since 0.2.2 one SPE swings between the two programs when one side is
saturated and the other has room.

- **Bit-exact:** all 54 test streams (13,222 pictures, every stream whole) in the module test of exactly this build
  (block 0.2.3 with its two SPU programs). The reference is ffmpeg's framemd5; on the two streams where ffmpeg 9.0.2
  is wrong, Apple's VideoToolbox decoder and the encoder's MD5 SEI decide.
- **Real time** (the slowest stream of a target, first 300 pictures; pictures a second): 1080p60 at 8 and 20 Mbit/s
  (127.5 / 87.3), 1440p30 at 10 and 25 (82.2 / 58.2), 1440p60 at 15 and 35 (85.5 / 65.1), 4K30 at 20 (38.9) - and
  played at the stream's frame rate no picture of these targets is late. Not yet: 4K30 at 50 Mbit/s (27.1; 300 of 1194
  pictures late when played) and 4K60 at 30 and 50 Mbit/s (40.0 / 33.8).
- **Against VP9 0.4.11** on the same content at similar rates: 0.68 - 0.82 x its pictures a second (VP9 is faster), the
  fireworks clip excepted (HEVC 2.26 x).
- Against 0.2.2 the 24 real streams got 4.8 % faster on average, against the state of 03:05 (block 0.2.1) 28.0 %; no
  speed round is running.

Start with `hevc/README.md` (German), the technical documents `hevc/docs/` (English: architecture, testing, results,
history), and for an app `hevc/baustein/README.md`.

## Building (HEVC)

`hevc/ps3/build.sh` with the PSL1GHT toolchain in `~/ps3dev`; the building block is packed by
`hevc/baustein/make_baustein.sh` and checked by `node hevc/tools/analyze_module.mjs baustein`. The test streams are not
part of this repository (`hevc/tools/make_streams.sh`, `$HEVC_STREAMS`); the logs and tables (`hevc/results/`) and the
plan (`.unlazy/`) stay on the build machine (`.gitignore`). The HEVC console scripts read the console's address only
from `$TEE_PS3_IP` or `~/.tee-ps3-ip`; the RPCS3 scripts take RPCS3 from `$RPCS3_APP`.
