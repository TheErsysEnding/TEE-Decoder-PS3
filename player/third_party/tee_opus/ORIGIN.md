# TEE Opus 0.1.0 - origin

`tee_opus.c` and `tee_opus.h` are TEE's Opus building block, version 0.1.0 (`TEE_OPUS_VERSION`), copied unchanged
on 2026-12-02 from `TEE-VP9-SPU-TEST/opus/` (identical to this repository's `vp9/opus/`):

| file | sha256 |
|---|---|
| tee_opus.c | de6116552ff20b08235a99cfcc098df240bfce7b0753b6ba966e09172febfda2 |
| tee_opus.h | d1cc3d113ce5189f8667ca325ce7fefd1ba965474448cb3a29221fd2b04b933c |

It is own code of this project (same licence as the repository). It is a thin layer over libopus 1.5.2's decoder
(BSD-3-Clause, see `../ORIGIN.md`): the OpusHead, pre-skip, mono to stereo, libopus's soft clipping for packets that
go beyond full scale. Verified in TEE-VP9-SPU-TEST against ffmpeg's libopus decode (equal within 16-bit resolution)
and on the console (2.1 - 2.8 % of a PPU thread); the player's own check is `make -C player/tests/audio adec`.

libopus is built with the same options as for that verification (float build, `-DVAR_ARRAYS`, the decoder's files
of `celt_sources.mk` / `silk_sources.mk` without the x86 / ARM / MIPS ones, `src/opus.c`, `src/opus_decoder.c`,
`src/extensions.c`) plus `src/opus_multistream.c` and `src/opus_multistream_decoder.c`, which the player's decoder
(`player/src/audio/adec.c`) uses directly for streams of more than two channels (mapping family 1) - the building
block itself decodes mono and stereo only. Built by `../build_libs.sh`.

Do not edit these two files here: a change belongs in the building block's own folder first, then is copied again
with this note's hashes updated.
