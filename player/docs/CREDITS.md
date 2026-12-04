# Credits - TEE Media Player PS3

## Fonts - SIL Open Font License 1.1

| Font | Copyright | Used as |
|---|---|---|
| **Lato** Regular and Light, version 1.105 | Copyright (c) 2010-2013 by tyPoland Łukasz Dziedzic (http://www.typoland.com/), with Reserved Font Name "Lato". Lato is a trademark of tyPoland Łukasz Dziedzic. | `MP_FONT_REGULAR`, `MP_FONT_LIGHT`, and `MP_FONT_BOLD` (Lato Regular emboldened by the asset tool) |
| **Source Code Pro** Regular, version 2.038 | Copyright 2010, 2012 Adobe Systems Incorporated (http://www.adobe.com/), with Reserved Font Name "Source". Source is a trademark of Adobe Systems Incorporated in the United States and/or other countries. | `MP_FONT_MONO` (the numbers of the statistics overlay) |

Both fonts are licensed under the **SIL Open Font License, Version 1.1**. The licence's full text and the fonts'
copyright notices are in [`player/assets/fonts/OFL.txt`](../assets/fonts/OFL.txt), next to the font files (copied
unchanged from the rdoc gem's darkfish template).

The player carries the fonts as signed-distance-field atlases (`player/assets/gen/mp_font_*.c`, made by
`player/assets/tools/mkfont`): a converted form of the fonts - a "Modified Version" in the licence's terms - in which
the Latin Extended-A letters that Lato 1.105 lacks, the arrows, the play triangles and the U+FFFD box were added from
the fonts' own outlines and measured stems. These files stay under the SIL Open Font License 1.1, not under the
project's licence; each carries the notice in its header. The player never presents them to the user as fonts; it
names the originals here and on its Info screen.

## Libraries

| Library | Licence | Used for |
|---|---|---|
| **libopus** (Opus) | BSD-3-Clause - Copyright the Xiph.Org Foundation and the Opus contributors (the `COPYING` file of the libopus sources) | decoding Opus sound, through TEE's Opus building block |
| **FAAD2** | GNU General Public License, version 2 or later - Copyright M. Bakker, Nero AG and the FAAD2 contributors (the `COPYING` file of the FAAD2 sources) | decoding AAC sound |
| **minimp3** (V0.0.2) | CC0 1.0 (public domain dedication) - lieff and the minimp3 contributors | decoding MP3 sound |
| **dr_flac** (V0.0.2) | public domain or MIT No Attribution - David Reid | decoding FLAC sound |
| **stb_vorbis** (V0.0.2) | public domain or MIT - Sean Barrett and the stb contributors | decoding Vorbis sound |
| **stb_image** (V0.0.2) | public domain or MIT - Sean Barrett and the stb contributors | decoding JPEG / PNG / BMP / GIF pictures |

FAAD2's licence header asks for this notice (GPLv2 section 2c), which the Info screen shows too: *Code from FAAD2 is
copyright (c) Nero AG, www.nero.com*. A program linking FAAD2 is GPL; the player is distributed under the GPL-3.0
with its source, as this repository.

The decoders TEE VP9 and TEE HEVC are this project's own work; the third-party parts they contain (libvpx-derived
tables and parser, PSL1GHT's RSX command words) are listed in the repository's [`THIRD-PARTY.md`](../../THIRD-PARTY.md).

## This project's own work

The icons (drawn from geometric shapes by `player/assets/tools/mkicons.c`), the UI sounds (synthesized by
`player/assets/tools/mksounds.py`) and the package's images `ICON0.PNG` and `PIC1.PNG` (drawn by
`player/assets/tools/mkimages.c`, the lettering set in Lato) are original work of this project.
