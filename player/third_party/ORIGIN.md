# Third-party code of the player's sound

| What | Version | Licence | In this repository | Built by |
|---|---|---|---|---|
| libopus (Xiph.Org) - the decoder | 1.5.2 | BSD-3-Clause | no (only built) | `build_libs.sh` |
| FAAD2 (AAC decoder) | 2.11.2 | GPL-2.0-or-later | no (only built) | `build_libs.sh` |
| TEE Opus building block | 0.1.0 | this repository's (own code) | `tee_opus/` (see its ORIGIN.md) | the player's builds |
| minimp3 (MP3 decoder), V0.0.2 | commit 48e3a08 (2026-11-22) | CC0 1.0 | no (only built) | `build_libs.sh` |
| dr_flac (FLAC decoder), V0.0.2 | commit dfbebc3 (2026-11-26) | public domain or MIT-0 | no (only built) | `build_libs.sh` |
| stb_vorbis (Vorbis decoder), V0.0.2 | commit 6b5799b (2026-11-19) | public domain or MIT | no (only built) | `build_libs.sh` |
| stb_image v2.34 (JPEG / PNG / BMP / GIF), V0.0.2 | commit 6b5799b (2026-11-19) | public domain or MIT | no (only built) | `build_libs.sh` |

## Sources

The libraries' sources are never copied into the repository. `build_libs.sh` compiles them out of the source cache
`~/Library/Caches/tee-audio-src` (fetched once by TEE-VP9-SPU-TEST's `tools/get_audio_src.sh`; TEE approved that
download on 2026-11-07) and checks before every build:

| Input | sha256 |
|---|---|
| `opus/opus-1.5.2.tar.gz` (downloads.xiph.org/releases/opus) | 65c1d2f78b9f2fb20082c38cbe47c951ad5839345876e46941612ee87f9a7ce1 |
| `faad2/faad2-2.11.2.tar.gz` (github.com/knik0/faad2, tag 2.11.2) | 3fcbd305e4abd34768c62050e18ca0986f7d9c5eca343fb98275418013065c0e |
| the unpacked `opus-1.5.2/`: digest of its .c / .h / .mk files | 942d53609539cb3d6405cf0e19f3c7ff03892c167773cd56e97f89ead381ab7f |
| the unpacked `faad2-2.11.2/`: digest of its .c / .h files | b46333f8f5fda8fc92034ff7d3f5778ca984e7ca0f362ccab0d52494ab05530a |

The single-file libraries (TEE approved their download on 2026-12-03), fetched from raw.githubusercontent.com at
the commits named, each into a folder of its own in the same cache:

| Input | sha256 |
|---|---|
| `minimp3/48e3a085f0e1a99446b34614e1e7f17f09dc2e82/minimp3.h` (github.com/lieff/minimp3) | eb4b44812cfe77a358aa1820462cc877473a8d97206009ebecd18b60a123875a |
| `dr_libs/dfbebc36e7a17a0f9511798c1bd77d96f0e74413/dr_flac.h` (github.com/mackron/dr_libs) | bd569c910a7c465e481fd50af84e2871e81e2154e30ac510d98f953cc0d5a546 |
| `stb/6b5799bae8a1fe3792691ef4b72ae26434c3e799/stb_vorbis.c` (github.com/nothings/stb) | 97a8febc738e6a29fafc8d8bc557c7f17ad3db7ba6544485f59395cc6008b764 |
| `stb/6b5799bae8a1fe3792691ef4b72ae26434c3e799/stb_image.h` (github.com/nothings/stb) | dfc2aadda6295f67f677587773f25e5bf8c8ad427ed0db7c518525c91e72e020 |

They are compiled unchanged, each through a unit build_libs.sh writes (`build/<target>/gen/tp_*.c`: the configuration
`include/tp_config.h`, the implementation macro, the file), into `lib/libminimp3.a`, `libdrflac.a`,
`libstbvorbis.a`, `libstbimage.a`; the configuration: float output, no stdio, no SIMD (the PPU has neither SSE nor
NEON, and the libraries no AltiVec), no Ogg inside dr_flac, stb_image only JPEG / PNG / BMP / GIF up to 16384 pixels
a side. Code that uses them includes `tp_config.h` first.

(The folders' digests were taken on 2026-12-02 after `diff -r` of the folders against freshly unpacked tarballs: equal.
The digest is the sha256 of the `shasum -a 256` lines of the files, sorted by path.)

## Builds

`sh player/third_party/build_libs.sh [mac|ppu|all]` -> `player/third_party/build/<target>/` (not committed):
`lib/libopus.a`, `lib/libfaad2.a`, `include/` (opus.h, opus_types.h, opus_defines.h, opus_multistream.h, neaacdec.h),
`build.log` (the compilers' messages - none) and `BUILD-INFO.txt` (inputs, compiler, flags, file lists, the products'
sha256).

- libopus: the files TEE's Opus block was verified with (libopus's own lists `celt_sources.mk` / `silk_sources.mk`
  without the x86 / ARM / MIPS files, `src/opus.c`, `src/opus_decoder.c`, `src/extensions.c`) plus
  `src/opus_multistream.c`, `src/opus_multistream_decoder.c` (streams of more than two channels); float build,
  `-DOPUS_BUILD -DVAR_ARRAYS -DHAVE_LRINTF=1 -DHAVE_LRINT=1`.
- faad2: every file of `libfaad/` with its CMake build's defines (`HAVE_*`, `PACKAGE_VERSION`, `APPLY_DRC`,
  `HAVE_LRINTF`); float output; SBR and parametric stereo on (faad2's defaults).
- Mac: `cc -O2`. PPU: ~/ps3dev's ppu-gcc 13 (PSL1GHT), `-O2 -mcpu=cell -mhard-float -fmodulo-sched
  -ffunction-sections -fdata-sections`.

## What the licences ask of the player

- **FAAD2, GPL-2.0-or-later**: a program that links it is a derivative work - the player is distributed under the GPL
  (this repository is GPL-3.0, which GPL-2.0-or-later allows) with its source. FAAD2's licence header asks that the
  "appropriate copyright message" of GPLv2 section 2c read: *Code from FAAD2 is copyright (c) Nero AG, www.nero.com* -
  to be shown where the player shows its credits (Info screen, docs/CREDITS.md).
- **libopus, BSD-3-Clause**: binary redistributions reproduce its copyright notice, conditions and disclaimer in the
  documentation or other materials (`COPYING` of opus-1.5.2: "Copyright 2001-2023 Xiph.Org, Skype Limited, Octasic,
  Jean-Marc Valin, Timothy B. Terriberry, CSIRO, Gregory Maxwell, Mark Borgerding, Erik de Castro Lopo, Mozilla,
  Amazon" and the three conditions) - for docs/CREDITS.md and the pkg.
