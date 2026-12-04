# Third-party code

| Where | From | Licence |
|---|---|---|
| `vp9/common/vp9_refdsp.c`, `vp9/common/vp9_tables.*`, the parser in `vp9/common/vp9_parse.c` (follows libvpx's decoder), the SPU programs built from them (`vp9/baustein/tee_vp9/tv9_spu_images.c`) | libvpx, the WebM Project | BSD-3-Clause with Google's patent grant: `vp9/baustein/tee_vp9/libvpx.LICENSE`, `libvpx.PATENTS` |
| `h264/`: the CABAC syntax-element decoding of the SPU program (`h264/ps3/spu_cabac`, embedded in `h264/baustein/source/tee_decoder/td_spu_images.c`) follows the structure of `libavcodec/h264_cabac.c`; the CABAC tables are the standard's (checked against libavcodec and libx264) | FFmpeg | LGPL-2.1-or-later: `h264/LICENSE` (the whole of `h264/` is under it) |
| `vp9/ps3/source/rsx_emit.h` (the RSX command words) | PSL1GHT's librsx | MIT: `vp9/baustein/tee_vp9/PSL1GHT.LICENSE` |
| the test application's sound test links FAAD2 and Opus (downloaded and built by `vp9/tools/get_audio_src.sh`, not in this repository) | FAAD2 2.11.2, Opus 1.5.2 | GPL-2.0-or-later, BSD-3-Clause |
| TEE Media Player PS3 (`player/`) links libopus, FAAD2 and - since V0.0.2 - minimp3, dr_flac, stb_vorbis and stb_image, built by `player/third_party/build_libs.sh` from a source cache, not in this repository (`player/third_party/ORIGIN.md`: versions, sha256, configuration) | libopus 1.5.2, FAAD2 2.11.2, minimp3, dr_flac, stb_vorbis, stb_image 2.34 | BSD-3-Clause, GPL-2.0-or-later, CC0, public domain / MIT-0, public domain / MIT, public domain / MIT |
| the test apps' screen font (`vp9/ps3/source/font_data.h`, `h264/ps3/source/font_data.h`, made by `tools/public/make_font_scp.c`) | Source Code Pro, Adobe | SIL Open Font License 1.1: `player/assets/fonts/OFL.txt` |

Nothing of Sony's SDK is in this repository. `vp9/ps3/cell/tv9_plat_cell.c`, `h264/ps3/source/plat_cell.c` and
`h264/baustein/source/tee_decoder/td_plat_cell.c` are own code that calls its APIs and needs
the SDK to build.
