# TEE Media Player PS3 - assets

Everything the player compiles in besides code, made on the Mac by the tools in `tools/` into `gen/` (the same bytes
on every run). The formats are those of `player/src/core/mp_font.h` and `mp_assets.h`.

| File in `gen/` | Made by | What |
|---|---|---|
| `mp_font_regular.c`, `mp_font_light.c`, `mp_font_bold.c`, `mp_font_mono.c`, `mp_fonts.c` | `tools/mkfont.c` (FreeType) | SDF atlases of Lato Regular (48 px an em), Lato Light (56), Lato Regular emboldened (48), Source Code Pro Regular (48); spread 8; the character set of `mp_font.h` plus U+FFFD; kerning from the fonts' `kern` tables |
| `mp_icons.c` | `tools/mkicons.c` | the 19 `MP_ICON_*` icons: one SDF atlas, 96-texel cells, spread 8, art on a 24-unit grid inside units 2 .. 22; V0.0.2 adds 8 in the same atlas (576 x 480): gallery, music, picture, shuffle, repeat, repeat one, previous, next |
| `mp_icons_more.h` | `tools/mkicons.c` | V0.0.2: the 8 new icons' ids (`MP_ICON_GALLERY = MP_ICON_COUNT` .. `MP_ICON_NEXT`, `MP_ICON_ALL_COUNT`) and their atlas cells (`mp_icons_more[]`, defined in `mp_icons.c`) - until `mp_assets.h` names them |
| `mp_sounds.c`, `wav/*.wav` | `tools/mksounds.py` (Python standard library) | the 7 `MP_SND_*` UI sounds, 48 kHz stereo 16-bit; V0.0.2: `wav/notify.wav` (a soft chime for new files, 560 ms) - a WAV only until `mp_assets.h` names `MP_SND_NOTIFY`, then also in `mp_sounds.c` |
| `ICON0.PNG`, `PIC1.PNG` | `tools/mkimages.c` (FreeType, zlib) | the package's XMB icon (320 x 176) and background (1920 x 1080) |
| `preview.png` | `tools/mkpreview.c`, compiled with the generated C | the review sheet: text at 16 - 120 px from every atlas, every glyph, every icon at 96 / 48 px, the images, the sounds' waveforms and envelopes |

## Building

    sh player/assets/tools/build_assets.sh            # build into a scratch folder, then install into gen/
    sh player/assets/tools/build_assets.sh --twice    # build twice, compare every byte, install; ASSETS OK

Needs clang, Homebrew's FreeType (`/opt/homebrew`), zlib and python3. About 4 s.

## Gates (`.unlazy/player/gates/leaf-1.1.md`)

    sh player/assets/tools/build_assets.sh --twice    # G1: ASSETS OK
    node player/assets/tools/check_assets.mjs         # G2: ASSETS CHECK OK (with 20 planted faults it must catch)
    sh player/assets/tools/compile_check.sh           # G3: ASSETS COMPILE OK (clang and ppu-gcc, read-only data)

## Notes

- **Fonts.** `fonts/` holds the TTFs (SIL Open Font License 1.1, `fonts/OFL.txt`). Lato 1.105 covers only Western and
  Polish Latin Extended-A; `mkfont` composes the other letters from Lato's own base letters and accent glyphs (placed
  where Lato's own composites put them) and draws the arrows, the play triangles and the U+FFFD box from the face's
  measured stems. Each SDF comes from FreeType's `sdf` renderer and is checked against the exact distance transform of
  the outline at 15x; where FreeType deviates by more than 0.25 px (overlapping contours, the emboldened face's
  self-intersections) the exact transform is used. A cell is the glyph's box plus the spread on every side; space and
  U+00A0 have an empty cell (w = h = 0: nothing to draw). An SDF texel: 128 = the edge, one step = spread / 127 px.
- **Sizes in the PS3 build** (ppu-gcc, read-only data): fonts 3.37 MB (atlases 832 x 888, 1024 x 828, 1024 x 748,
  960 x 744; 7687 kerning pairs in each Lato face), icons 184 KB (384 x 480; V0.0.2: 576 x 480, 276 KB), sounds
  622 KB; 4.18 MB in all (V0.0.2: 4.27 MB).
- **`mp_assets.h`'s first comment** contains a slash followed by an asterisk, which `-Wcomment` (part of `-Wall`)
  reports; the generated files wrap their `#include "mp_assets.h"` in a `#pragma GCC diagnostic` until the header is
  worded otherwise.
