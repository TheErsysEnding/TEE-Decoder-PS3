# TEE VP9 building block 0.4.12 - integration guide (2 Dec 2026)

VP9 on the PS3's SPEs behind an interface that follows the TEE Decoder's (`tee_decoder.h`) function by function. **0.2
adds the RSX prediction as an option** (`tvp9_config.rsx`): the RSX computes the inter prediction of most blocks and
the pixel SPEs fetch it. Without the option the block behaves as 0.1.1 did.

Recommended order: first the picture on the SPEs alone (`rsx = 0`, nothing of the chapter "The RSX prediction" is
needed for that), then the RSX part. Its Sony SDK build has never run on a console.

## What changed since 0.4.11 (0.4.12): a faster entropy SPE for high bit rates

- **Files that differ from 0.4.11:**
  - `tv9_spu_images.c`: the entropy program only. The pixel program in it is 0.4.11's program: its loadable segments
    are the same byte for byte. Only its `.note.spu_name` (a note for debuggers that holds the file name and is not
    loaded) is 32 bytes shorter, as 0.4.12 was built in a folder with a shorter path; so its array has 160,768 bytes
    instead of 160,800.
  - `TEE_VP9_VERSION "0.4.12"` in `tee_vp9.h`.
  - `tee_vp9.sha256`.
  - `tee_vp9.c` and every other file are 0.4.11's.
- **Unchanged:** the interface, `tvp9_config`, `tvp9_stats`, the log lines, the number of SPEs and how the jobs are
  split. The records (the pixel SPEs' input) are byte for byte 0.4.11's. Only `tee_vp9.c` sets the memory, and it is
  unchanged, so every `tvp9_open` takes the same bytes as with 0.4.11 (not measured again on the console for 0.4.12).
  The 4K key frame limits of the next chapter hold as they are.
- **Why:** TEE asked for videos with more Mbit/s at 30 and 60 fps. Elden 1440p60 (38.5 Mbit/s) and the fireworks 4K30
  (about 52 Mbit/s) are bound by the entropy stage: 10.94 and 38.72 ms a frame on 2 SPEs with 0.4.11.
- **What** (the entropy SPU program; no hand-written assembly; "shared" marks code the Mac's and the PPU's parser run
  as well):
  - A non-recursive superblock walker: `decode_sbs` walks a tile's superblocks and their partition trees in one loop
    (a node is its first 8x8 block in z-order and its size). The block code is inlined once into the walk, and the
    walk keeps its state in one word in memory, so that the block code keeps its registers. The Mac and the PPU keep
    the recursive `decode_partition`, the reference the walker was checked against.
  - The bool decoder's refill takes its 4 bytes from the two quadwords at the read position (two shifts). The slow
    call for the 3 of 16 positions that cross a quadword is gone.
  - No decrementer reads per block (only in measurement builds). The test app's EFAST lines show 0.000 ms for modes,
    tokens and the rest now; the block does not use these fields.
  - Branch-free contexts (shared): skip, intra/inter, the interpolation filter, the reference mode and the segment
    prediction, with masks.
  - The window copies at a superblock's start and a superblock row's end as quadwords, every load before its first
    store.
  - The counting token reader (frames whose probabilities adapt: Elden, the fireworks, the forest) is a function of its
    own; the reader without counts stays inline in the walk.
  - The block record's head is built by arithmetic and a mask (shared); the partition, inter mode and interpolation
    trees put the measured more frequent outcome on the fall-through (shared).
  - The block's place in the tile context is stored as three quadwords instead of eleven words.
  - Local store: 13,584 bytes free (0.4.11: 11,344). The program has 134,380 bytes in the block (0.4.11: 136,332).
- **Speed** (console, clock 500/650, EFAST: the entropy stage alone; test app 4.27 = 0.4.11 -> 4.28 = 0.4.12, ms a
  frame on 2 SPEs, every record of every frame equal to the Mac's):

| Clip | Frames | 0.4.11 | 0.4.12 | Change |
|---|---:|---:|---:|---:|
| confetti 1440p | 1053 | 7.025 | 6.117 | -12.9 % |
| Costa Rica 1440p | 1196 | 4.281 | 3.870 | -9.6 % |
| Costa Rica 4K60 | 291 | 11.245 | 10.220 | -9.1 % |
| forest 4K | 185 | 15.872 | 14.502 | -8.6 % |
| Blizzard 1440p | 1197 | 5.499 | 5.065 | -7.9 % |
| London 4K | 207 | 12.647 | 11.664 | -7.8 % |
| Elden 1440p60 | 533 | 10.937 | 10.209 | -6.7 % |
| fireworks 4K | 81 | 38.722 | 36.302 | -6.3 % |

  - The SPU emulator had counted 4.1 - 9.9 % fewer cycles a frame over whole clips (Elden -5.2 %); more of it reached
    the console.
  - Pictures a second in the console's module test (4.28 against 4.27 run right before it, SPEs alone, every picture of
    the eight target clips bit-exact): Elden 81.3 -> 86.6 (+6.5 %), fireworks 4K 20.5 -> 21.4 (+4.4 %, 4 tasks),
    forest 4K +2.5 %, London 4K +0.9 %, Costa Rica 4K60 +0.5 %, the pixel-bound 1440p clips +0.1 to +0.4 %; no clip and
    no set-up slower (the table: `TEE-VANCED-0.4.12.md`, "Messwerte").
- **Checked:**
  - Every record equal: the Mac on all eight clips with 1 and 2 entropy SPEs (frozen references, the self-test catches
    every planted fault), the SPU emulator on every frame of the eight clips, the console's EFAST on the eight clips.
  - Every picture equal to ffmpeg: the Mac pixel model with the changed shared parser (eight target clips with and
    without the RSX), RPCS3 (test app 4.28, seven streams).
  - The block folder: its checksums, `api-check`, compiled on its own without a warning (with and without
    `-DTV9_RSX`); the loadable segments of both SPU programs are those of the programs tested.
  - The console's module test (2 Dec 2026, 10:12 - 12:55): every picture of the eight target clips equal to ffmpeg,
    the checks with the RSX too, in several parts - three 4K clips in one module test leave the test app no memory for
    the SPU groups after their RSX checks (0x80010004, 4.27 the same), so the 4K clips ran alone or in twos.
  - Not run: the memory lines, the streams with large frames and the runs at the video's pace on the console, and the
    RSX path's pictures a second with 0.4.12.

## 4K key frames up to 1.9 MB (28 Nov 2026; the block stays 0.4.11)

- **Decision:** TEE raised TEE Vanced's limit for 4K key frames from 1,536,000 to 1,945,600 bytes (1.9 x 1,024,000),
  for the set-ups with 4 or 5 tasks and the decoder's own pools. A larger key frame still makes the app switch
  seamlessly to 1440p. No file of the block changes.
- **The limits** (4K, the decoder's entropy pools of 10 MB a SPE):

| Set-up (pictures / tasks / input MB) | Task pool | Key frame limit | Records a byte that fit at the limit |
|---|---:|---:|---:|
| 4 tasks (8/4/10, 7/4/10) | 17,301,504 | 1,945,600 | 8.89 (the task pool) |
| 5 tasks (8/5/6, 8/5/10) | 19,922,944 | 1,945,600 | about 9.1 (an entropy pool) |
| 3 tasks (6/3/6) | 14,680,064 | 1,536,000 | 9.56 (the task pool) |
| pools the app sets itself (2 x 6 + 12 MB) | 12,582,912 | about 0.9 MB, unchanged | - |

- **What the limit rests on:** measurements, not the worst case of the safe sizes of 0.4.6 (min(E / 6.75, R / 9) =
  1.55 MB at 4K; they still hold for every frame).
  - Records a byte: the key frames from 1.35 MB up in the test streams have 7.19 - 7.76. The most has Blackmagic's
    2,019,064-byte key frame, with 15,658,608 bytes in the task pool. Smaller key frames have up to 8.95 (Norway,
    781 KB), inter frames up to 9.18. The app checks only key frames.
  - The two entropy SPEs: a 4K frame above 1,553,428 bytes needs a whole pool. It starts on both SPEs together, once
    every frame before it is taken, and they take its 8 tile columns as each gets free. In the 15 key frames above
    700 KB of the test streams the largest tile column has at most 18.5 % of the frame's bytes. So one SPE gets at most
    about 59 % (estimated from the tile sizes: at most 57.2 %), and 10,485,760 / (1,945,600 x 0.59) = 9.1 bytes of
    records a byte fit.
  - Headroom at 1,945,600 bytes with 4 tasks: 15 % on the records a byte of the largest key frames measured.
- **Not with 3 tasks:** at 7.76 records a byte the 14 MB task pool takes a key frame of at most 1,891,761 bytes, with no
  reserve. The console stops `bmpc4k24` with 3 tasks / 6 pictures at its 2.02 MB key frame: "frame 75: its records
  (15658608 bytes) do not fit the records pool (14680064 bytes)". A stop is final (`tvp9_error` until `tvp9_close`);
  the decoder shows no garbage.
- **Checked on the console** (test application 4.26 = 0.4.11, clock 500/650, SPEs alone, at the pace of the video; log
  `results/ps3-161-vp9-20261128-225310.log`):
  - `bmpc4k24` (Blackmagic C3VFHgxrkTU from about 2:22, key frames of 1.49, 2.02 and 1.35 MB), 415 of 415 pictures
    shown, bit-exact:
    - 4 tasks / 7 pictures: at most 138 ms late, 3 pictures over 100 ms (at the 2.02 MB key frame).
    - 4 tasks / 8 pictures: at most 97 ms late, 3 pictures over 50 ms, none over 100 ms.
    - 5 tasks / 8 pictures: at most 92 ms late, 3 pictures over 50 ms, none over 100 ms.
    - 3 tasks / 6 pictures: the stop above.
    - The set-ups with 8 pictures come from test application 4.27 (log `results/ps3-161-vp9-20261128-232635.log`).
      4.26 left them out after the stop with 3 tasks, and 4.27 measures them. Its 4 / 7 figures and its stop are the
      same to the millisecond as 4.26's.
  - `bmpcstop4k` (from about 1:54, a 1.50 MB key frame and a hidden 1.58 MB inter frame): bit-exact in every set-up; at
    most 84 ms late with 4 tasks / 7 pictures, 44 ms with 4 / 8 and 5 / 8, 124 ms with 3 / 6.
  - `keybig4k` (our own re-encode, a 1.69 MB key frame): bit-exact in every set-up. Its lateness of about 1.3 s comes
    from the stream's IVF time base (30/1), not from the decoder.
- **No real YouTube key frame** of the test streams lies between 1,536,000 and 1,945,600 bytes. TEE Vanced checks the
  new window in the player with other videos (its test 31).

## What changed since 0.4.10 (0.4.11): a faster pixel SPE for 4K60

- **Files that differ from 0.4.10:**
  - `tv9_spu_images.c`: the pixel program only. The entropy program in it is byte for byte 0.4.10's.
  - `TEE_VP9_VERSION "0.4.11"` in `tee_vp9.h`.
  - `tee_vp9.sha256`.
  - `tee_vp9.c` and every other file are 0.4.10's.
- **Unchanged:** the interface, `tvp9_config`, `tvp9_stats`, the log lines, the number of SPEs and how the pixel jobs
  are split. The memory is the same to the byte at every `tvp9_open` of the console runs.
- **Why:** TEE asked for 4K60. TEE Vanced's player with 0.4.10 reached 58.5 of 59.94 pictures a second on Costa Rica 4K60
  (itag 315), bound by the pixel stage.
- **What:**
  - filter4 in halfwords made by shuffles. The odd pipe takes over from the even pipe's shifts, and a 3-instruction clip
    replaces the saturating pack. One clamp is gone: clamping the intermediate to 123 instead of 127 gives the same
    filter1 / filter2. This was checked against libvpx's filter4 over every pixel combination.
  - One compare for the flat tests: the OR of the differences > 1.
  - Size-16 runs are the expected branch (about 80 % of the runs in 4K).
  - A leaner `mc_h16` loop.
  - Local store: 1,776 bytes free (0.4.10: 1,648).
- **Speed** (module test, SPEs alone, default set-ups, pictures a second, 0.4.10 -> 0.4.11): Costa Rica 4K60 58.3 ->
  59.2 (+1.5 %), confetti +1.3 %, London 4K +1.1 %, Blizzard +1.0 %, Costa Rica +0.9 %, forest 4K +0.6 %, Elden and
  fireworks +-0 (entropy-bound). Large frames +0.6 to +0.9 %. The SPU emulator had counted 2.3 - 3.1 % fewer cycles;
  about half of that reaches the console.
  - Costa Rica 4K60 at its pace with 8 pictures and 5 tasks: 59.9 shown a second, at most 109 ms late, 22 ms behind at
    the end (0.4.10: 59.8 / 135 / 65 ms).
- **Checked:** every picture equal to ffmpeg in the Mac model (eight target clips with and without the RSX, 23 special
  cases, the test variant), the SPU emulator (frame and outputs equal to 0.4.10's), RPCS3 (seven streams) and on the
  console (the eight target clips in every set-up, Costa Rica 4K60 at its pace, the streams with large frames, SPEs
  alone). The RSX path was not run on the console with 0.4.11.

## What changed since 0.4.9 (0.4.10): a faster entropy SPE once more

- **Files that differ from 0.4.9:**
  - `tv9_spu_images.c`: the entropy program only. The pixel program in it is byte for byte 0.4.9's.
  - `TEE_VP9_VERSION "0.4.10"` in `tee_vp9.h`. As text it sorts before "0.4.9", so compare versions number by number.
  - `tee_vp9.sha256`.
  - `tee_vp9.c` and every other file are 0.4.9's.
- **Unchanged:** the interface, `tvp9_config`, `tvp9_stats`, the log lines, the number of SPEs and how the pixel jobs
  are split. The memory is the same to the byte at every `tvp9_open` of the console runs.
- **What:**
  - `find_mv_refs` keeps its candidates in registers and writes the list once. Every store into the list had made GCC
    reload the tile's fields. Rounding (`lower_mv_precision`) and clamping work without branches. A typical call takes
    254 cycles instead of 411 (computed).
  - The inter mode context and the transform size context are branch-free and inline.
  - The partition probability table is chosen once a tile.
  - The token cache is cleared without a branch up to position 16.
  - Local store: 11,344 bytes free (0.4.9: 10,704). The records are byte for byte 0.4.9's on every clip with 1 and 2
    entropy SPEs.
- **Speed** (module test, SPEs alone, default set-ups, pictures a second, 0.4.9 -> 0.4.10): Elden 78.3 -> 81.2
  (+3.7 %), forest 4K 50.7 -> 52.0 (+2.6 %), fireworks 4K 20.0 -> 20.4 (+2.0 %), London 4K +1.4 %, the others +0.2 to
  +0.3 %. Entropy time a frame -2.8 to -7.6 %.
  - Large frames: Blackmagic stop 71.2 -> 71.5, forest from 1:00 45.7 -> 46.3, Norway 45.3 -> 46.2, inter1440
    20.2 -> 21.2.
  - Against 0.4.7 (27 Nov): Elden +9.9 %, forest 4K +12.6 %, Costa Rica 4K +13.9 %, Blizzard +20.2 %.
- **Measured on the side:** the PPU as a third entropy worker does not pay. The parser takes 43.3 ms for an Elden frame
  on the PPU with its second thread idle and 85.3 ms beside a busy thread; one SPE takes about 22.7 ms. With 8 tile
  columns that is -5 % at best, and nothing when the app's own thread is busy.
- **Checked:**
  - Every picture equal to ffmpeg:
    - Mac model: the entropy records on every clip with 1 and 2 SPEs, the self-test; the pixel model with the changed
      shared parser on the eight target clips with and without the RSX, 23 special cases; the new big-endian vector
      helpers in the SPU emulator.
    - RPCS3: seven streams.
    - Console: the eight target clips in every set-up, the streams with large frames, SPEs alone.
  - The RSX path was not run on the console with 0.4.10.

## What changed since 0.4.8 (0.4.9): a faster entropy SPE

- **Files that differ from 0.4.8:**
  - `tv9_spu_images.c`: the entropy program only. The pixel program in it is byte for byte 0.4.8's.
  - `TEE_VP9_VERSION "0.4.9"` in `tee_vp9.h`.
  - `tee_vp9.sha256`.
  - `tee_vp9.c` and every other file are 0.4.8's.
- **Unchanged:** the interface, `tvp9_config`, `tvp9_stats`, the log lines, the number of SPEs and how the pixel jobs
  are split. The memory is the same to the byte at every `tvp9_open` of the console runs.
- **Why:** Elden Ring 1440p and the fireworks 4K are bound by the entropy stage. In many decisions of the arithmetic
  decoder GCC made the frequent outcome the taken branch, and an unhinted taken branch costs the SPU 18 cycles.
- **What:**
  - Tokens above ONE: a reader whose expected outcome is the fall-through; the extra bits without a branch; the
    refill check behind the join. A TWO token: 244 cycles instead of 301 (computed).
  - The coefficient loop: probabilities and the next loads ahead of the rare refill branch, in C.
  - Intra modes: DC_PRED, the most frequent mode, needs no call at the two frequent places. An intra block with two DC
    modes: 226 cycles instead of 407 (computed).
  - Motion vector trees: expectations that agree with every clip.
  - Local store 10,704 bytes free (0.4.8: 10,448). The records are byte for byte 0.4.8's on every clip with 1 and 2
    entropy SPEs.
- **Speed** (module test, SPEs alone, default set-ups, pictures a second, 0.4.8 -> 0.4.9): Elden 76.7 -> 78.3 (+2.1 %),
  fireworks 4K 19.5 -> 20.0 (+2.6 %), London 4K +1.3 %, forest 4K +1.0 %, the others +0.0 to +0.3 %. Entropy time a
  frame -0.9 to -3.2 %.
  - Large frames: Blackmagic stop 70.8 -> 71.2, forest from 1:00 45.4 -> 45.7, Norway 45.1 -> 45.3 (4 tasks), inter1440
    19.9 -> 20.2; with 3 tasks +0.4 to +1.0 %. The known stop of `bmpc4k24` with the pools 6/12 is unchanged.
- **Rejected:** splitting a shown inter frame into halves whenever two pixel SPEs are free (test app 4.21): fireworks
  +2.5 %, but forest 4K -4.9 %, London 4K -2.8 %.
- **Checked:**
  - Every picture equal to ffmpeg:
    - Mac model: the entropy records on every clip with 1 and 2 SPEs, the self-test; the pixel model with the changed
      shared parser on the eight target clips with and without the RSX, 23 special cases.
    - RPCS3: seven streams.
    - Console: the eight target clips in every set-up, the streams with large frames, SPEs alone.
  - The RSX path was not run on the console with 0.4.9.

## What changed since 0.4.7 (0.4.8): a faster pixel and entropy SPE, whole frames as pixel jobs

- **Files that differ from 0.4.7:**
  - `tv9_spu_images.c`: both SPU programs.
  - `tee_vp9.c`: the pixel jobs.
  - `TEE_VP9_VERSION "0.4.8"` in `tee_vp9.h`.
  - `tee_vp9.sha256`.
  - Every other file is 0.4.7's.
- **Unchanged:** the interface, `tvp9_config`, `tvp9_stats`, the log lines and the number of SPEs. The memory is the
  same to the byte at every `tvp9_open` of the console runs.
- **Who limits whom** (measured on 0.4.7; this corrects 0.4.7's note):
  - Elden Ring 1440p is bound by the entropy stage. Both entropy SPEs share each frame (tile columns): 12.05 ms x 533
    frames = 6.42 s of 6.50 s, 99 % busy; the pixel SPEs are 80 % busy.
  - The 4K clips, Blizzard, confetti and Costa Rica are bound by the pixel stage.
- **Pixel SPE:** SPU emulator, cycles against 0.4.7: Elden -10.5 %, forest -12.9 %, London -12.3 %.
  Local store 1,648 bytes free (0.4.7: 1,280).
  - Motion compensation: the MC loops load their next rows ahead, and the last pair comes after the loop. The
    transforms clamp more cheaply.
  - Loop filter: one flat test, filter4 first, `mask_block` without branches, `lf_carry_dp` loads ahead, dead code
    removed.
  - Bookkeeping: copies in packets of eight; the transform buffers stay zero instead of being cleared each time; a
    better M9 group rule; branch hints; lists for the borders. 7.7 - 9.5 % less window DMA.
  - M9: a block without room in the window is no longer walked twice.
- **Entropy SPE:** a plane's neighbour flags are bitmasks in registers, and the records' write position stays in a
  register. The records are byte for byte 0.4.7's on every clip with 1 and 2 entropy SPEs. Entropy time a frame on the
  console: Elden 12.05 -> 11.64 ms (-3.4 %),
  fireworks 4K 43.94 -> 41.01 ms (-6.7 %), the other clips -1.4 to -3.9 %. Local store 10,448 bytes free.
- **PPU (`tee_vp9.c`):**
  - A shown inter frame goes to one pixel SPE as one job, so frames run side by side. Until now each frame was split
    into two halves at a tile column, and each half waited for the other's rows: Elden's `halves` wait was 1,001 ms
    for 480 pictures; it is 94 ms now.
  - Key frames, intra-only frames and hidden frames (alt-refs: about twice an inter frame's work, read by the next frame
    in every row) are still split.
  - Only with at least as many tasks as pixel SPEs. With `tasks = 3` and 4 pixel SPEs, whole frames keep only 3 SPEs
    busy: the test build 4.18 was 5 - 16 % slower than halves there (London 4K 59.3 -> 52.9 pictures a second). With
    fewer tasks than pixel SPEs every frame is split as in 0.4.7.
  - A pixel SPE that came free gets its next job before the PPU copies the next frame's records. That copy takes 1.5 ms
    a 4K frame, 9 - 12 ms a 4K alt-ref or key frame.
- **Speed** (module test, SPEs alone, pictures a second, 0.4.7 -> 0.4.8):
  - Default set-ups (1440p 5 tasks / 10 pictures, 4K 4 tasks / 7 pictures): Blizzard 104.7 -> 125.2 (+19.6 %), Costa
    Rica 109.0 -> 128.1 (+17.5 %), Costa Rica 4K 51.2 -> 58.1 (+13.5 %), confetti 106.6 -> 119.0 (+11.6 %), forest 4K
    46.2 -> 50.2 (+8.7 %), London 4K 59.3 -> 62.9 (+6.1 %), Elden 73.9 -> 76.7 (+3.8 %), fireworks 4K 18.9 -> 19.5
    (+3.2 %).
  - 4K with 3 tasks / 6 pictures: London 59.3 -> 63.9 (+7.8 %), forest +9.5 %, Costa Rica 4K +9.1 %, fireworks +7.5 %.
  - Pixel time a frame -11.7 to -17.7 %. Elden and fireworks are bound by the entropy stage, so only its gain reaches
    their pictures a second.
  - Large frames: Blackmagic stop 64.3 -> 70.8 (+10.1 %), forest from 1:00 41.8 -> 45.4 (+8.6 %), Norway
    41.7 -> 45.1 (+8.2 %) with 4 tasks / 7 pictures; +5.2 to +6.8 % with 3 / 6. The known stop is unchanged: `bmpc4k24`
    with the small pools 6/12 at frame 75 (its key frame of 2.02 MB is above their safe size).
- **Checked:**
  - Every picture equal to ffmpeg:
    - Mac model: eight target clips with and without the RSX, 23 special cases; the entropy records on every clip
      with 1 and 2 SPEs.
    - SPU emulator: frame and every output equal to 0.4.7's.
    - RPCS3: seven streams.
    - Console: the eight target clips in every set-up, the streams with large frames, SPEs alone.
  - The RSX path was not run on the console with 0.4.8.

## What changed since 0.4.6 (0.4.7): the pixel SPE fetches the reference windows of a group of blocks together

- **Files that differ from 0.4.6:** `tv9_spu_images.c` (the pixel SPU program; the entropy program is byte for byte
  0.4.6's), `TEE_VP9_VERSION "0.4.7"` in `tee_vp9.h` and `tee_vp9.sha256`. `tee_vp9.c` and every other file are 0.4.6's.
  The interface, `tvp9_config`, `tvp9_stats`, the log lines, memory and the number of SPEs are unchanged.
- **Why:** a DMA list element costs the pixel SPE 22 - 28 ns. That was measured with a build that fetched every window
  twice (forest 4K 44.3 -> 35.4 pictures a second). Until now every block fetched each of its reference windows (luma;
  U and V) with a list of its own, one element a row.
- **What (M9, only without the RSX - with `rsx = 1` the pixel SPE works as in 0.4.6):** the pixel SPE looks ahead in
  the same superblock row and forms groups of up to 8 inter blocks.
  - Per reference and plane it fetches the rectangle around all the group's windows, when it has at most 4 KB and at
    most twice the bytes of the windows it replaces.
  - One DMA list fetches the whole group while the SPE computes the group before.
  - List elements: forest -27 %, London -19 %, Elden -33 %.
  - Blocks below 8x8 (0.26 % of the inter blocks), large blocks with two references, windows beyond the filled border
    and references whose rows are not there yet go block by block as before.
- **Speed** (module test, SPEs alone, default set-ups, pictures a second, 0.4.6 -> 0.4.7):
  - 1440p: confetti 100.2 -> 106.6 (+6.4 %), Costa Rica 105.9 -> 109.0 (+2.9 %), Blizzard 102.8 -> 104.7 (+1.8 %),
    Elden 73.8 -> 73.9.
  - 4K: forest 44.3 -> 46.2 (+4.3 %), Costa Rica 49.7 -> 51.2 (+3.0 %), London 58.6 -> 59.3 (+1.2 %), fireworks 18.9
    -> 18.9.
  - Elden's pixel time falls by 2.5 %, its pictures a second do not. (Corrected with 0.4.8: Elden is bound by the
    entropy stage, not by the pixel SPEs waiting for one another.) Fireworks is bound by the entropy stage.
- **Checked:**
  - Every picture equal to ffmpeg: Mac model (eight target clips with and without the RSX, 23 special cases); SPU
    emulator (frame and every output equal to 0.4.6's); RPCS3 (seven streams); console (the eight target clips and the
    streams with large frames, SPEs alone).
  - The RSX path was not run on the console with 0.4.7: TEE dropped the RSX on 27 Nov, and in the pixel SPE that path
    is 0.4.6's.

## What changed since 0.4.5 (0.4.6): every large frame gets the room it may need

- **Files that differ from 0.4.5:** `tee_vp9.c` (the room rule for every frame; the field `in_frame.key` and its
  `tvp9_probe` call a frame are gone), `TEE_VP9_VERSION "0.4.6"` in `tee_vp9.h` and `tee_vp9.sha256`. The SPU programs
  (`tv9_spu_images.c`), the interface, `tvp9_config`, the structures, `tvp9_stats`, the log lines, the memory and the
  SPE count are unchanged.
- **Why:** TEE Vanced's player stopped in a 4K Blackmagic stream (C3VFHgxrkTU, 24 fps, film grain, at about 1:56) at a
  hidden alt-ref inter frame of 1,579,296 bytes with 11,630,256 bytes of records ("its records do not fit"). 0.4.4 and
  0.4.5 gave more room to large key frames only; inter frames kept OUT_CAP (4K: 5 MB a SPE).
- **The rule:** any frame above OUT_CAP x 4 / 27 (4K: from 776,723 bytes, 1440p: from 699,051 bytes), a key frame or
  not, reserves size x 27 / 4 in each entropy SPE's pool (9 bytes of records a byte, 3/4 of them on one SPE), at most
  the whole pool. Smaller frames get OUT_CAP as before and wait no longer than before.
- **Waits:** a large frame waits until a piece of its need is free in both entropy pools. One that needs the whole pool
  (4K from 1,553,428 bytes, 1440p from 2,097,134) waits until every frame before it is taken into the pixel stage, as
  every large key frame did in 0.4.4 and 0.4.5. On the console that wait cost about 30 ms a frame (module test, 4K,
  4 tasks / 7 pictures: Norway 4.90 s without the rule, 4.93 s with the whole pool; the forest at 1:00 3.94 / 3.97 s).
  With 0.4.6 these two key frames need 5.27 and 8.62 MB and the clips take 4.90 and 3.94 s again.
- **Safe sizes, now for every frame:** min(E / 6.75, R / 9) with E the entropy pool a SPE and R the task pool.
  - 4K with the decoder's pools 1.5 MB (1,536,000 bytes): 10,485,760 / 6.75 = 1,553,446; 17,301,504 / 9 = 1,922,389
    for the 16.5 MB task pool (4 tasks).
  - 4K with the RSX (6/3): the records allow the same 1,536,000 bytes. The entropy pools are the same 10 MB, the 14 MB
    task pool allows 1,631,118, and the RSX's data (prediction surfaces, vertex ring, rows) are not in the records
    pools; 0.4.4 and 0.4.5 said "about 1.45 MB" here. Tighter with the RSX is the input buffer when it has the 3 MB of
    the RSX configuration in "Memory": a block may have at most `input_bytes` / 2 = 1,572,864 bytes, and a hidden
    alt-ref comes in one block (superframe) with the next picture. The Blackmagic block is 1,631,207 bytes (1,579,296 +
    51,911) and would be refused (`tvp9_feed` returns -1; the decoder goes on, the stream lacks that block). A limit
    on blocks of 1,536,000 bytes is safe there; `input_bytes` = 4 MB (1 MB more) allows blocks up to 2 MB.
  - 4K with pools the app sets itself (2 x 6 + 12 MB) about 0.9 MB (6,291,456 / 6.75 = 932,067).
  - 1440p 2 MB (2,048,000 bytes) with or without the RSX: 14,155,776 / 6.75 = 2,097,152; 26,214,400 / 9 = 2,912,711.
  - A block must also be at most half of `input_bytes`: with 10 MB (4K) or 20 MB (1440p) that is no limit.
  - Frames above the threshold have 6.85 - 8.95 bytes of records a byte in every test stream (the highest: Norway's key
    frame); the share of one SPE is not measured (at most 73 % in the forest clip with 0.4.3).
- **Checked on the console** (test application 4.08, original RSX clock, every picture bit-exact):
  - The Blackmagic test stream (423 pictures from about 1:54) stops 0.4.5 after 49 pictures and decodes bit-exact with
    0.4.6, with the decoder's pools and with 2 x 6 + 12 MB, flushes included.
  - Bit-exact too: the eight target clips with and without the RSX and the older 4K variants (11 streams), a 1440p
    stream with a 1.17 MB inter frame, the forest at 1:00, Norway, a second Blackmagic section with key frames up to
    2.02 MB (that one stops with 2 x 6 + 12 MB at its 2.02 MB key frame, as with 0.4.5: above the safe size of those
    pools), and TEE Vanced's settings, also at the pace of the screen.
  - At the pace of the video (24 fps, TEE Vanced's 8/4/10, SPEs alone) one picture of the Blackmagic stream is up to
    56 ms late (19 ms on the screen), right after its 1.5 MB key frame; with 7/4/10 up to 97 ms (69 on the screen); with
    9 pictures (and pools of 2 x 6 + 12 MB) none.
  - On the screen with 7/4/10 the 15 s forest section no longer has three pictures up to 44 ms late after its key
    frame at picture 240 (902,786 bytes); that key frame now needs 6.09 MB instead of the whole pool.
- **Speed unchanged** (module test, SPEs alone, pictures/s, 0.4.5 -> 0.4.6): Elden 73.8 -> 73.8, Blizzard 103.1 ->
  102.8, confetti 99.3 -> 100.2, Costa Rica 1440p 106.0 -> 105.9; 4K London 58.7 -> 58.6, forest 44.3 -> 44.3, Costa
  Rica 49.8 -> 49.7, fireworks 18.9 -> 18.9; all within 1 %. TEE Vanced's settings: Elden 12/5/20 73.7 -> 73.7, forest
  8/4/10 44.2 -> 44.3. The Blackmagic stream runs at 62.8 pictures/s (3840 x 1634, 7/4).

## What changed since 0.4.4 (0.4.5): large key frames at 1440p too

- **Files that differ from 0.4.4:** `tee_vp9.c` (the key frame rule for every size, three comments), `TEE_VP9_VERSION
  "0.4.5"` in `tee_vp9.h` and `tee_vp9.sha256`. The SPU programs (`tv9_spu_images.c`), the interface, the structures,
  `tvp9_stats`, the log lines, the memory and the SPE count are unchanged.
- **The rule:** a key frame above OUT_CAP x 4 / 27 gets the whole entropy pool of each SPE and waits until the frames
  before it are taken: at 1440p above 699 KB it gets 13.5 MB instead of 4.5 MB (new); at 4K above 776 KB 10 MB instead
  of 5 MB (as in 0.4.4). Smaller key frames are handled as before.
- **Safe at 1440p up to 2 MB (2,048,000 bytes)** with the decoder's own pools, with or without the RSX: 14,155,776 /
  (9 x 0.75) = 2,097,152 bytes a SPE, 26,214,400 / 9 = 2,912,711 bytes for the 25 MB task pool (5 tasks). 1440p key
  frames have 7.0 - 8.4 bytes of records per byte (small ones around 80 KB up to 10), 8 tile columns. A block must be at
  most half of `input_bytes`. Inter frames keep 4.5 MB a SPE (YouTube 1440p: at most about 3.8 MB together).
- **Checked on the console:** a 1440p stream with a 2.13 MB key frame (14.62 MB of records) stops 0.4.4 at its first
  frame and decodes bit-exact with 0.4.5, with and without the RSX. The 1440p clips run as fast as with 0.4.4 (Elden
  73.8, Blizzard 103.1, confetti 99.3, Costa Rica 106.0 pictures/s on the SPEs alone).

## What changed since 0.4.3 (0.4.4): large 4K key frames, a faster pixel stage

- **Files that differ from 0.4.3:** `tee_vp9.c` (room for large key frames in the entropy pool), `tv9_spu_images.c`
  (the pixel SPU, production variant), `TEE_VP9_VERSION "0.4.4"` in `tee_vp9.h` and `tee_vp9.sha256`. The interface,
  the structures, `tvp9_stats`, the log lines, the memory and the SPE count are unchanged.
- **Large 4K key frames:**
  - Each of the two entropy SPEs has room for its part of a frame's records: 5 MB above 2560 x 1472 (4.5 MB up to it).
    The SPEs take the tile columns (YouTube 4K and 1440p: 8) as each gets free, not always evenly. 4K key frames have
    7.3 - 9.0 bytes of records per byte, so from about 1.2 MB a key frame could stop 0.4.3 ("the entropy stage reports
    status 2 ... - its records do not fit").
  - Now a key frame above 776 KB (OUT_CAP x 4 / 27) of a stream above 2560 x 1472 gets the whole pool: 10 MB a SPE with
    the decoder's own pools. It waits until the frames before it are taken; no more memory. Smaller key frames are
    handled as before, so they cost nothing.
  - **Safe up to 1.5 MB (1,536,000 bytes)** with 8/4/10 or 7/4/10: at up to 9 bytes of records a byte and up to 3/4
    of them on one SPE, 1,553,446 bytes a SPE and 1,922,389 bytes for the 16.5 MB task pool. With the RSX (6/3) about
    1.45 MB; with pools the app sets itself (2 x 6 + 12 MB) about 0.9 MB. A block must also be at most half of
    `input_bytes`. At 1440p nothing changes: 4.5 MB a SPE, safe about 680 KB.
  - Checked on the console: a 4K stream with a 1.69 MB key frame (13.04 MB of records) stops 0.4.3 at its first frame
    and decodes bit-exact with 0.4.4.
- **Pixel stage** (production variant only): fewer mispredicted branches in every block's head and the coefficients
  (`itx_run` without a `switch`). The pixel time a frame drops 1.6 - 3.2 %.
- **Speed** (module test, SPEs alone, pictures/s, 0.4.3 -> 0.4.4): Elden Ring 1440p60 73.6 -> 73.8, Blizzard /
  confetti / Costa Rica 1440p60 100.7 / 97.6 / 104.0 -> 102.7 / 99.3 / 105.8, 4K30 London 58.0 -> 58.7, forest 43.0 ->
  44.3, Costa Rica 48.9 -> 49.8, fireworks 18.9 -> 18.9. With the RSX: Elden 72.5 -> 72.6, forest (6/3) 38.7 -> 38.6.
- **On the screen** (8/4/10, never skipped): the forest at 30.1 a second, at most 33 ms late (0.4.3: 26 ms; the large
  key frame waits for the pool), none over 50 ms.

## What changed since 0.4.2 (0.4.3): a faster pixel stage once more

- **Files that differ from 0.4.2:** `tv9_spu_images.c` (the pixel SPU, production variant), `TEE_VP9_VERSION "0.4.3"`
  in `tee_vp9.h` and `tee_vp9.sha256`. The interface, the structures, `tvp9_stats`, the log lines, the memory and the
  SPE count are unchanged; replacing the 20 files is all a player does.
- **Speed** (test application 4.02 / 4.03, module test, console at the original RSX clock, every picture bit-exact; the
  pixel SPEs need 4 - 5 % less time a frame):
  - Elden Ring 1440p60 73.6 pictures/s on the SPEs alone (0.4.2: 73.4), 72.5 with the RSX (72.5).
  - Blizzard / confetti / Costa Rica 1440p60 100.7 / 97.6 / 104.0 (96.7 / 94.1 / 99.6).
  - 4K30 London 58.0 (55.1), Costa Rica 48.9 (46.8), forest 43.0 (41.0), with the RSX 38.7 (38.0); fireworks 18.9
    (18.9).
  - Pixel time a frame: London 4K 63.95 -> 60.73 ms, forest 4K 83.77 -> 79.62 ms, Elden Ring 43.44 -> 41.30 ms.
- **Why** (production variant only; each step is exact - the same bytes, the same transfers in the same order):
  - motion compensation: one function per block width, plane kind and filter shape, called through a table, instead
    of one general function with 4 - 5 mispredicted branches a call;
  - the loop filter's row end: the window copies, the write-back lists and the usual superblock's fetch straight-line;
  - vertical edges: only the 16x16 blocks an edge run reads are transposed;
  - DC-only blocks: one function per size, a pixel in three steps instead of eight.
- **Memory:** unchanged (every memory line of the runs names a value of 0.4.2's runs; 4K 142.96 MB on the SPEs alone,
  152.12 MB with the RSX). The pixel SPU's local store has 9,344 bytes free (0.4.2: 26,000).

## What changed since 0.4.1 (0.4.2): faster intra, better balanced halves

- **Files that differ from 0.4.1:** `tee_vp9.c` (the seam of the two halves), `tv9_spu_images.c` (the pixel SPU,
  production variant), `TEE_VP9_VERSION "0.4.2"` in `tee_vp9.h` and `tee_vp9.sha256`. The interface, the structures,
  `tvp9_stats`, the log lines, the memory and the SPE count are unchanged; replacing the 20 files is all a player does.
- **Speed** (test application 4.00 / 4.01, module test, console at the original RSX clock, every picture bit-exact):
  - Elden Ring 1440p60 73.4 pictures/s on the SPEs alone (0.4.1: 72.0), 72.5 with the RSX (72.0).
  - Blizzard / confetti / Costa Rica 1440p60 96.7 / 94.1 / 99.6 (92.0 / 91.5 / 94.9).
  - 4K30 London 55.1 (49.9), Costa Rica 46.8 (45.6), forest 41.0 (38.1), with the RSX 38.0 (36.1); fireworks 18.9
    (17.9).
- **The seam:** the two pixel SPEs of a frame now split it where the estimated work is even (a tile column costs about
  58,800 cycles a superblock and 118 a record byte), not where the records' bytes are. They wait about 27 % less for
  each other on the forest, about 30 % less on Costa Rica and Blizzard at 1440p. The seam is still a tile column start.
- **Intra** (production variant only): a function per prediction mode and size without branches on mode, size or row,
  and an own loop for intra blocks (eob, count and coefficients straight from the records). Key frames and the hidden
  alt-ref frames - the costliest frames of a group - get much faster: the pixel time a frame drops 9 % on London 4K and
  26 % on the fireworks.
- **Memory:** unchanged (4K 142.96 MB on the SPEs alone, 152.12 MB with the RSX).

## What changed since 0.4.0 (0.4.1): a faster pixel stage

- **Only two files differ from 0.4.0:** `tv9_spu_images.c` (the pixel SPU program, production variant) and
  `TEE_VP9_VERSION "0.4.1"` in `tee_vp9.h`. The interface, the structures, `tvp9_stats`, the log lines, the memory
  and the SPE count are unchanged. Replacing the 20 files is all a player has to do.
- **Speed** (test application 3.96, module test, console at the original RSX clock, every picture bit-exact):
  - Elden Ring 1440p60 72.0 pictures/s on the SPEs alone (0.4.0: 68.1), 72.0 with the RSX (70.7).
  - Blizzard / confetti / Costa Rica 1440p60 92.0 / 91.5 / 94.9 (87.0 / 88.5 / 90.5).
  - 4K30 London 49.9 (46.0), Costa Rica 45.6 (42.9), forest 38.1 (35.5), with the RSX 36.1 (34.8); fireworks 17.9
    (17.5).
  - The pixel SPEs need 3 - 8 % less time a picture (Elden Ring 51.30 -> 46.98 ms, London 4K 76.98 -> 70.71 ms). The
    entropy times are unchanged.
- **Why it is faster:**
  - Pass 1 plans the prediction windows with masks instead of branches, writes its DMA lists four at a time and walks
    only the transform blocks that have coefficients.
  - 16x16 and 32x32 inverse DCTs run kernels for inputs that are zero beyond the first 4 or 8 when the coefficients'
    rows or columns allow it. This is exact: only products with zero drop out.
- **On the screen** (test application 3.97 with 0.4.1, never skipped):
  - Elden Ring 60.1 shown a second, at most 6 ms late on the SPEs alone, 22 ms with the RSX.
  - Forest 4K30 30.1 a second, at most 32 ms late on the SPEs alone; with the RSX (6 / 3) 4 pictures over 50 ms, none
    over 100 ms.
  - London 4K30 30.0 a second, none late on the SPEs alone.
- **The RSX:** on the SPEs alone 0.4.1 is about as fast as with the RSX or faster, except Blizzard (95.1 with the RSX
  against 92.0). A third RSX slot is not coming: at 4K it needs 165 MB instead of at most 152, and with it the RSX only
  reaches the speed of the SPEs alone.
- **Where it comes from now:** the private repository `TheErsysEnding/TEE-PS3-Codecs`, tag `vp9-0.4.1`, folder
  `vp9/baustein/tee_vp9/` (see `TEE-VANCED-0.4.1.md`).

## What changed since 0.3.2 (0.4.0): faster, wait reasons, a dead buffer reused

- **Speed** (test application 3.90, module test, console at the original RSX clock, every picture bit-exact):
  Elden Ring 1440p60 68.1 pictures/s on the SPEs alone (0.3.2: 52.2), 70.7 with the RSX (59.6); the calmer 1440p60
  clips 87 - 91 (63 - 66); 4K30 London 46.0 (33.8), forest 35.5 (25.5), with the RSX 34.8 (28.4); fireworks 17.5 (14.6).
  On the SPEs alone the normal 1440p clips and the forest are now as fast as or faster than with the RSX.
- **Same interface:** every function as in 0.3.2. `tvp9_stats` gains fields at its end only: `buffer_waits`,
  `wait_buffers_ms`, `wait_input_ms`, `idle_ms`, `wait_tasks_ms`, `wait_pools_ms`, `wait_slots_ms`, `busy_ms`,
  `ppu_ms`, `wait_rsx_ms`, `wait_halves_ms`, `wait_refs_ms`, `refs_freed`, `refs_lost` (see `tee_vp9.h`).
- **Log lines:** `tee_vp9 memory: <n> bytes ...` at `tvp9_open` and when a stream is set up; `tee_vp9 waits: ...`
  and `tee_vp9 refs: ...` at `tvp9_close`. All integer formatted: the block formats no floating point in its log
  lines (newlib keeps Bigints per thread and never frees them when a thread ends - in 3.82 that broke up the heap).
- **A dead reference buffer reused (4K):** a key frame refreshes all 8 slots, YouTube's frames read slots 0 - 2 only.
  When no picture buffer is free, `take_frame` gives back a buffer that only key frame slots hold which no frame has
  read since. A frame that reads such a slot after all gets a valid stand-in reference and is decoded, but neither it
  nor any picture up to the next key frame is handed out (never a wrong picture); no buffer is given back after that
  until `tvp9_close`. Never seen on the eight YouTube clips.
- **Refused now:** `entropy_spes = 1` above 2560 x 1472 (one entropy SPE has 5 MB for a frame's records; a 4K key
  frame needs up to 7 MB - it used to stop at its first frame).
- **Memory:** unchanged - 4K 142.96 MB on the SPEs alone (7 pictures, 4 tasks), 152.12 MB with the RSX (6 / 3).
- **The pixel SPU program in `tv9_spu_images.c`** is now its production variant (no self-test, no C fallbacks,
  65 KB of local store free); a job flag it does not know ends with an error, never with other pixels.

## What changed since 0.3.1 (0.3.2): frames left out when the player is behind

- **`tvp9_skip_before(d, pts)`**: the shown frames with a time stamp below `pts` that no other frame refers to
  (`refresh_frame_flags = 0`) are parsed but not decoded. Their pictures do not come out: `tvp9_picture.index` skips
  their numbers, `tvp9_stats.skipped` counts them. Every other picture stays exact - such a frame changes no
  reference, and the entropy stage still reads it for the probabilities and motion vectors the next frame takes over.
  `INT64_MIN` (the default, also after `tvp9_flush`) leaves nothing out.
- **How to call it:** at every display tick, with the playback clock plus 100 ms, in the units of the fed time stamps
  (WebM: milliseconds): `tvp9_skip_before(d, clock_ms + 100)`. The decision falls when the entropy stage is done with a
  frame, a few frames before its picture would come; with + 0 ms almost nothing is left out in time (measured), + 200
  ms leaves out more without being better. Any thread may call it.
- **Which streams have such frames:** YouTube's harder ones - a 4K forest in the wind 9 % (every 11th), 4K fireworks
  18 %, the Elden Ring passage (1440p60) 11 %. London, Costa Rica, blizzard and confetti have none; there it changes
  nothing.
- **Measured at a player's pace** (test application 3.78: the whole passage read from the disk block by block, every
  picture taken at its time stamp and held until the next one is due):

  | stream, configuration | not skipped | `tvp9_skip_before(clock + 100)` |
  |---|---|---|
  | forest 4K30 (15 s), `rsx = 1`, 6 pictures, 3 tasks (152 MB) | 27.8 pictures/s, 1.2 s behind at the end | 38 of 450 left out, **on time**; 60 pictures more than 50 ms late, at most 138 ms (after key frames) |
  | forest 4K30, `rsx = 1`, 7 pictures (166 MB) | on time; 85 more than 50 ms late, at most 112 ms | 8 left out; 48 more than 50 ms late, at most 128 ms |
  | forest 4K30, SPEs alone, 7 pictures, 4 tasks (142 MB) | 26.9 pictures/s, 1.8 s behind | 41 left out, still 0.4 s behind |
  | Elden Ring 1440p60 (8 s), `rsx = 1`, 10 pictures | on time; 81 more than 50 ms late, at most 107 ms | 19 of 480 left out; 4 more than 50 ms late, at most 58 ms |
  | Elden Ring 1440p60, SPEs alone | 52.8 pictures/s, 1.1 s behind | 53 left out, 0.5 s behind |
  | London 4K30 (20 s), SPEs alone and `rsx = 1` | on time; 4 - 5 of 601 more than 17 ms late, at most 37 ms | (none to leave out) |
  | fireworks 4K30 (20.6 s) | 9.8 s behind (SPEs alone, 7 pictures) | all 109 left out, still 8.0 s behind: the entropy stage is the limit there |

- **Six pictures at 4K are few for a player:** with the picture on the screen held, the forest ran at 23.5 pictures a
  second with 6 pictures on the SPEs alone against 26.9 with 7 (released at once: 3 % apart), with the RSX 27.8
  against 30.1. With `tvp9_skip_before` the RSX on 6 pictures holds the clock.
- **For TEE Vanced:** 4K only for 24 / 25 / 30 fps streams, with `rsx = 1`, 6 pictures, 3 tasks, `input_bytes = 3 <<
  20`, and `tvp9_skip_before(clock + 100)`. When the picture falls further behind the clock all the same (material like
  the fireworks), change to 1440p.
- Only `tee_vp9.c` and `tee_vp9.h` changed (one function, one stats field at the end of `tvp9_stats`). Checked on
  the console: with every such frame left out, every picture that came out equal to ffmpeg's of its number, on the
  SPEs alone and with the RSX - Elden Ring 427 + 53, forest 154 + 15, fireworks 58 + 11, Costa Rica 269, London 191.

## 4K on the screen (test application 3.79, 21 Nov 2026 - the block unchanged)

The runs above had the RSX predict only. 3.79 put every 4K picture onto the screen as well, with the reference display
`reference/vshow.c` (the RSX scales the picture from the decoder's block to 1920 x 1080 and flips; the picture is
released after the flip), at the stream's pace, each picture handed to the display 12 ms before its vertical blank:

- **Exact:** with the RSX predicting and a frame drawn at every vertical blank, every picture equal to ffmpeg -
  forest 154 (+ 15 left out), London 191, Elden Ring 427 (+ 53).
- **The decoder:** forest 4K30, `rsx = 1`, 6 pictures, `tvp9_skip_before(clock + 100)`: on time at the end with the
  screen too, 39 of 450 left out; but behind the clock for twice as long after the start and after the large key frame
  (about 7 of the 15 s, up to 131 ms behind). London on time with and without the RSX. Elden Ring 1440p60 with the RSX:
  at most 65 ms late (58 without the screen). The pixel SPEs wait 4 - 9 % longer for the RSX's rows when it shows too.
- **The screen:** with the RSX predicting, about one picture in five reached the screen one vertical blank (17 ms)
  late - London 113 of 601, though the decoder was on time; on the SPEs alone 2 of 601. The display's frame waits in
  the one command buffer behind the prediction's rows (14 ms from its commands to its flip on average, up to 29 ms).
  A picture then stands 50 ms instead of 33, the next one 17: a slight judder.
- **For TEE Vanced's display:** release a picture after its flip (as `vshow.c`), not when the next one comes. Draw
  each picture as soon as it comes out, into a third display buffer, and switch at its vertical blank from the PPU
  (`cellGcmSetFlipImmediate`, timed from `cellGcmSetVBlankHandler`) - then the wait in the command buffer does not
  matter. **Not built or measured yet.**
- Details: `4K-ANZEIGE-2026-11-21.md`.

## What changed since 0.3.0 (0.3.1): 4K needs less memory

- **4K in TEE Vanced's memory now, with the RSX too.** The decoder's own figures (`tvp9_picture_memory_size` +
  `tvp9_memory_size`, MB = 2^20 bytes) at 3840 x 2160:

  | | 0.3.0 | 0.3.1 |
  |---|---:|---:|
  | 7 pictures, `tasks = 4` (the default for 4K), SPEs alone | 95 + 77 = 172 | 95 + 47 = 142 |
  | 6 pictures, `tasks = 3`, SPEs alone | 81 + 68 = 149 | 81 + 45 = 126 |
  | 6 pictures, `tasks = 3`, `input_bytes` 3 MB, `rsx = 1` (surfaces, vertex ring, row buffers on top) | 81 + 65 + 42 = 188 | 81 + 42 + 29 = 152 |

  (0.3.0's guide said 85 + 68 = 153 for the second line: 85 was the picture block in decimal megabytes - the
  decoder's own count is 81.)
- **The records live in pools.** Until 0.3.0 every entropy SPE had three fixed slots of 5 MB at 4K and every task a
  fixed buffer of 9 MB: 57 MB with 3 tasks, for frames that carry 0.3 - 1.5 MB of records (key frames up to 7 MB).
  0.3.1 gives every entropy SPE one pool and the tasks one pool together; a frame takes what it needs - 5 MB set
  aside while an entropy SPE parses it, what it wrote from the SPE's answer on, and in the tasks' pool its records
  plus the superblock store. When a pool has no room, the frame waits for an answer or for a task's end.
  `tvp9_stats.entropy_waits` / `records_waits` count the frames that waited.
- **Defaults:** up to 2560 x 1472 the pools are exactly as large as the slots and buffers were, and every frame gets
  its 0.3.0 place first (there it is always free): nothing waits, nothing changed at 1440p (measured again: every
  picture equal, the same speed). Larger: 10 MB an entropy SPE, 9 MB + 2.5 MB for every further task (3 tasks:
  14 MB). `tvp9_config.entropy_pool` / `records_pool` set other sizes (bytes; leave them 0).
- **The RSX part has 2 slots instead of 3 above 2560 x 1472** (`tvp9_config.rsx_slots`, 0 = the default): two
  frames under way at the RSX, one prediction surface less - 24 MB instead of 36 at 4K, and one row buffer less. On
  the four 4K samples two slots were as fast as three or faster. Up to 1440p it stays 3.
- No SPU program changed; the records' bytes and the pictures are the same. The interface only grew (three config
  fields, two stats fields). Replace `tee_vp9.c`, `tee_vp9.h`, `rsx_mc.c`, `rsx_mc.h` (the other files are 0.3.0's)
  and rebuild.

## What changed from 0.2.2 to 0.3.0: 4K

- **Streams up to 3840 x 2160** (in fact up to 4096 x 2304): set `max_width` / `max_height` to 3840 x 2160 before
  `tvp9_open`. YouTube serves 4K as VP9 profile 0: itag **313** (24 / 25 / 30 fps) and **315** (60 fps), next to
  AV1 (checked on 11 videos up to uploads of 14 Nov 2026; only 8K is AV1 alone). **A 60 fps video has no 30 fps 4K
  track**, so 4K is for videos uploaded at 24 / 25 / 30 fps.
- **Speed on the console** (test application 3.76, 2 + 4 SPEs, no RSX; 4 tasks, 7 pictures): a London rain walk in
  4K30 at 18 Mbit/s **33.5 pictures a second**, a forest in wind at 22 Mbit/s **25.2**, TEE's Costa Rica 4K60
  passage **30.9**; with 3 tasks and 6 pictures about 3 % less. So 4K30 holds for ordinary videos and not for heavy
  ones. A fireworks finale at 44 Mbit/s is bound by the entropy stage at about 17. Every picture equal to ffmpeg.
- **What the stream must be:** one tile row and tile columns of at most 2560 pixels (YouTube's 4K: 8 tile columns of
  480). Otherwise the first frame fails with "too wide".
- **Memory at 3840 x 2160:** a picture buffer is 14.1 MB. 7 pictures and `tasks = 4`: 95 MB + 77 MB; 6 pictures and
  `tasks = 3`: 85 + 68 MB (81 + 68 in the decoder's own count). Next to TEE Vanced's own buffers only the second
  fitted - 0.3.1 needs less, see above.
- **The RSX part at 4K works and is bit-exact** (three 4K clips, 315 pictures, 340 of 343 frames predicted by
  it): London 36.2 instead of 32.6 pictures a second, Costa Rica 31.3 instead of 29.4, the forest 26.5 instead of
  24.4 (6 pictures, 3 tasks each way) - 6 - 11 % more, less than at 1440p. The PPU spends 14 - 24 ms a picture on
  the rectangles and commands. It needed 188 MB in all (written as "about 197" then), so it ran only with 8 MB clips
  in the test application and did not fit TEE Vanced - 0.3.1: 152 MB.
- Two fixes for 4K in the RSX part: the row marker had 5 bits for the row and 4K has 34 superblock rows (now 6
  bits above 31 rows); and the cell layout of the prediction surface takes 20 cells a line above 1500 superblocks
  (a render target may be at most 4096 lines tall). Up to 1440p both are as before.
- Up to 2560 x 1472 nothing changed: the same buffers and the same speed (the four YouTube clips measured again with
  3.76: 51.2 / 58.9, 62.4 / 76.9, 65.7 / 72.9, 65.0 / 75.0 pictures a second without / with the RSX, every picture
  equal).
- Replace all files and rebuild (`tee_vp9.c`, `tee_vp9.h`, the SPU images, `rsx_mc.c`, `rsx_mc.h`, `vp9_rsxmc.c`,
  `vp9_rsxmc.h`, `vp9_dec.h`, `vp9_pix_job.h`). The interface did not change.

## What changed from 0.2.1 to 0.2.2

- **A change of quality needs no flush any more.** Feed the other stream (VP9 1080p after 1440p, or back) from one
  of its key frames right after the last block of the first one: the decoder lets the frames before it finish,
  changes its frame buffers over to the new size and goes on. No picture is lost, the pictures of the old size keep
  their planes and size until they are released, the sound is not touched. With the RSX part on, its mappings and
  RSX memory stay (the app may still draw old pictures from the picture block); only its geometry changes.
- The change costs the pipeline's depth once. Measured on the console (1440p -> 1080p -> 1440p, test application
  3.75): the longest wait for a picture 114 ms on the SPEs alone, 127 ms with the RSX, at the change back to 1440p.
  A player that has 8 pictures ready before it changes (133 ms) does not show it.
- Checked: all 500 pictures of that test stream equal to ffmpeg, on the SPEs alone and with the RSX (475 of 527
  frames predicted by it).
- `tvp9_picture` and the interface are unchanged; replace all files and rebuild (`tee_vp9.c`, `tee_vp9.h`,
  `rsx_mc.c`, `rsx_mc.h` changed). A frame of another size that is *not* a key frame is still refused.

## What changed from 0.1.1 to 0.2.1

- **Every file is to be replaced, and everything that includes `tee_vp9.h` recompiled:** `tvp9_config` has a new last
  member `rsx`, `tvp9_stats` a new member `rsx_frames`. `tvp9_default()` sets `rsx = 0`.
- **The RSX part is new** (11 files, see the table) and optional: an app that does not want it compiles the same
  three files as before and does not define `TV9_RSX`; `tvp9_open` with `rsx = 1` then fails with a message.
- `tv9_plat_cell.c` / `tv9_plat_ps3.c`: the log line buffer is 1536 bytes (the RSX part's report lines are long).
  Nothing else changed in them.
- The SPU programs are 0.1.1's, byte for byte.
- **0.2.1 against 0.2.0** (replace all files): when the RSX part fails while a stream plays, the decoder no longer
  stops with an error - it goes on on the SPEs alone (see "When something goes wrong" in "The RSX prediction").
  Nothing changes in what the app has to provide.

## What is in the folder `tee_vp9/`

| file | what |
|---|---|
| `tee_vp9.h` | the interface; read its head comment first |
| `tee_vp9.c` | the decoder's PPU side: input ring, entropy and pixel jobs, picture queue, flush |
| `tv9_plat.h` | what the decoder needs from the system |
| `tv9_plat_cell.c` | ... with Sony's SDK - **the one TEE Vanced compiles** |
| `tv9_plat_ps3.c` | ... with PSL1GHT (the test application's). Compile one of the two, never both |
| `tv9_spu_images.c` | the two SPU programs as arrays (1.5 MB of source, 298 KB in the program). They are stripped: no symbols, no paths of the build machine; the script that packs them compares their loaded segments with the tested programs' |
| `vp9_job.h`, `vp9_pix_job.h` | the jobs the PPU hands to the SPU programs |
| `tee_vp9.sha256` | checksums of the files as they left the project |
| **the RSX part** (only with `-DTV9_RSX`) | |
| `tv9_rsx_host.h` | **what the app's display code has to provide** - nine functions and five rules; read this first |
| `rsx_mc.c`, `rsx_mc.h` | the prediction on the RSX: rows of rectangles, command buffer, vertex ring, two PPU threads |
| `rsx_emit.h` | the RSX command words it writes (functions of the block's own - no libgcm command function is used) |
| `rsx_plat.h` | the five libgcm calls it needs (labels, mapping, offsets, the put register), for Sony's SDK and for PSL1GHT |
| `tv9_rsx_programs.c`, `.h` | its 4 vertex and 8 fragment programs as arrays (cgcomp's output, 5 KB) |
| `vp9_rsxmc.c`, `vp9_rsxmc.h` | the rectangle builder: the entropy stage's records -> rectangles |
| `vp9_dec.h`, `vp9_tables.c`, `vp9_tables.h` | the record layout and the filter tables the builder needs (22 KB in the program) |
| `PSL1GHT.LICENSE` | `rsx_emit.h` is derived from PSL1GHT's librsx (MIT): its notice goes along with that file |
| `tee_vp9.NOTICE`, `libvpx.LICENSE`, `libvpx.PATENTS` | the SPU programs contain libvpx code: an app that ships them has to reproduce libvpx's licence in its documentation. The block's own code has no licence file yet - TEE decides |

Compile `tee_vp9.c`, `tv9_plat_cell.c` and `tv9_spu_images.c` as C99 (`-std=gnu99`). No library beyond liblv2 and
libc. All names start with `tvp9_`, `tv9p_` or `tv9_`; nothing clashes with the TEE Decoder (`tdec_`), and both can
be linked into one program. With the RSX part: also `rsx_mc.c`, `vp9_rsxmc.c`, `vp9_tables.c` and
`tv9_rsx_programs.c`, all (and `tee_vp9.c`) with `-DTV9_RSX`, linked with libgcm_sys (the app has it already). Their
global names start with `rsx_mc_`, `rsxmc_`, `tv9_prog_` and - `vp9_tables.c` - `vp9_` (libvpx's table names: a clash
only if the app links libvpx itself). **Do not edit the files here**: tell the VP9 project what has to change, it makes the
folder again (`tools/make_baustein.sh`).

## State - what is checked and what is not

| | |
|---|---|
| These sources on the console (PSL1GHT build, test application 3.78; 3.79 with the pictures on the screen) | yes |
| `tvp9_skip_before` (0.3.2): every picture that comes out equal to ffmpeg, the count left out right | yes: five YouTube clips (Elden Ring 1440p60, forest and fireworks 4K with such frames; Costa Rica and London 4K without), every such frame left out, on the SPEs alone and with the RSX; at a player's pace on the whole forest, Elden Ring, fireworks, London and Costa Rica passages |
| 4K (0.3.1): every picture equal to ffmpeg, flush | yes: four real YouTube 4K passages, 698 pictures - on the SPEs alone with the default pools and with small ones (2 x 6 + 12 MB, where nearly every frame waits for room), and with the RSX on 2 and on 3 slots |
| 1440p after 0.3.1 | yes: the four YouTube clips again, 3662 pictures each way, equal, none waited, the same speed |
| Every picture equal to ffmpeg, on the SPEs alone and with the RSX | yes: four real YouTube 1440p60 clips, 3662 pictures each way (among them the Elden Ring passage at 38 Mbit/s, which adapts its probabilities); the three own encodes in the test application's own runs |
| `tvp9_flush`, on the SPEs alone and with frames at the RSX | yes, per clip: after the stream's end, five times right after 12 - 80 blocks were fed, then the first 90 blocks again - the first 90 pictures, all equal |
| The RSX's command words | yes: the block's own functions against PSL1GHT's librsx, 58.9 million calls and 283.6 million words of real decoding, 0 differ; all 29 functions in a self-test |
| The RSX shared with a display that draws a picture at every vertical blank | yes, in the test application (see "The RSX prediction"): no hang, all 3662 pictures equal; (3.79) at 4K too: forest and London, 345 pictures, and Elden Ring again, all equal |
| The RSX part failing, or the RSX standing still, in the middle of a stream | yes, made to happen in the test application on two clips: the decoder goes on to the stream's end, every picture it hands out is equal to ffmpeg |
| Everything compiles with SDK 4.75 (`ppu-lv2-gcc -O2 -Wall -Werror -std=gnu99`, with and without `-DTV9_RSX`) | yes for 0.2.2; **0.3.0 - 0.3.2 not yet** (the build machine's ssh port was closed on 15 and 21 Nov) |
| `tv9_plat_cell.c` and the Sony branch of `rsx_plat.h` **run on the console** | **no** - the first build of TEE Vanced with them is that test |
| TEE Vanced's display code keeping the five rules of `tv9_rsx_host.h` | **no** - it has to be written |
| A real YouTube 1080p clip, streams below 1080p, streams with one tile column | no (the decoder is written for them; through this interface only the 1080p60 own encode ran, with 0.1.0) |
| Sound, A/V sync, the app's menus drawn between video frames | not this block's business; nothing of it is tested with VP9 (pacing by time stamps: only in the test application's player loop, 0.3.2) |

## Speed (console, PSL1GHT build, whole clips, pictures a second of wall time)

| YouTube 1440p60 clip | 2 + 4 SPEs | ... and the RSX | ... while the RSX also shows the pictures | 2 + 3 SPEs | 1 + 4 SPEs |
|---|---:|---:|---:|---:|---:|
| blizzard | 62.5 | 77.0 | 74.0 | 35.3 | 55.6 |
| confetti | 65.8 | 73.9 | 71.2 | 36.5 | 49.8 |
| costarica | 65.0 | 75.1 | 70.9 | 38.0 | 63.3 |
| Elden Ring passage (8 s of a real YouTube 1440p60 stream at 38 Mbit/s) | 51.1 | 58.8 | 57.7 | - | - |

Own encodes on 2 + 4 SPEs, measured with 0.1.0: 1080p60 at 12 Mbit/s 86.1, 1440p60 at 18 Mbit/s 50.1, 1440p30 at
18 Mbit/s 38.9. The columns for 5 SPEs were measured with 0.1.0 on the SPEs alone.

4K (0.3.1, test application 3.77, 2 + 4 SPEs, the default pools; real YouTube passages, about 6 - 9 s each):

| YouTube 4K passage | 4 tasks, 7 pictures (142 MB) | 3 tasks, 6 pictures (126 MB) | ... and the RSX, 2 slots (152 MB) | 3 tasks, 6 pictures, 0.3.0's sizes |
|---|---:|---:|---:|---:|
| London rain walk, 4K30, 18 Mbit/s | 33.8 | 32.7 | 36.9 | 32.9 |
| Costa Rica (TEE's stress test, a 4K60 video), 25 Mbit/s | 31.3 | 30.3 | 32.4 | 30.5 |
| forest in wind, 4K30, 22 Mbit/s | 25.5 | 24.7 | 28.4 | 24.9 |
| fireworks finale, 4K30, about 44 Mbit/s | 14.6 | 13.5 | 13.5 | 14.3 |

The fireworks passage is the one place the smaller pools cost something: `entropy_pool = 12 << 20`, `records_pool =
17 << 20` (7 MB more) give 14.3 again. The RSX adds 7 - 15 % at 4K, nothing where the entropy stage is the limit
(fireworks); 3 slots measured the same as 2 (37.0, 32.4, 28.3, 13.5).

- **1440p60 needs all 6 SPEs.** With 5 it does not hold 60. So `cellAdec` (1 SPE) cannot run beside it: for the first
  test play the picture without sound, or decode the sound on the PPU (measured in the VP9 project: Opus with libopus
  takes 2.4 - 3.5 % of a PPU thread beside the full decoder; libopus is BSD, FAAD2 is GPL).
- The reserve over 60 on the SPEs alone is small (2 - 6 pictures a second) on ordinary clips, and **there is none on
  heavy passages**: the Elden Ring passage runs at about 51 pictures a second, with the RSX at 59. (0.3.2) With
  `tvp9_skip_before` the RSX run holds 60 there with 19 of 480 pictures left out; on the SPEs alone it stays behind.
- Whatever else the PPU does at the same time (network, TLS, demuxing, drawing) is not in these numbers.

## Memory

`tvp9_picture_memory_size(&c)` + `tvp9_memory_size(&c)` for the default configuration: **65 MB + 61 MB = 126 MB**.

- The picture block (65 MB, 10 buffers of 6.5 MB) must be 1 MB aligned. On the SPEs alone: give the decoder a block
  the app has mapped for the RSX (`picture_memory`), or let it allocate one and map that (`tvp9_picture_memory`).
  **With `rsx = 1` the block maps the picture memory itself** when the first key frame comes - do not map it before
  (leave `picture_memory` NULL, or pass memory that is not mapped); the app gets its RSX offset with
  `cellGcmAddressToOffset(base, &offset)` once a picture has come out.
- With `rsx = 1`, on top: 17 MB of prediction surfaces and a 3 MB vertex ring (main memory, 1 MB aligned, mapped for
  the RSX by the block), 3 MB of rectangle buffers, and 1.3 MB of RSX memory through `tv9h_local_alloc`. In all the
  block then has 85 MB of main memory mapped for the RSX: that has to fit beside the app's own mappings.
- Smaller streams do not make it smaller: the buffers are laid out for `max_width` x `max_height`. For a 1080p-only
  player set those to 1920 x 1080 before `tvp9_open`.
- **4K (0.3.1)**, `max_width` x `max_height` = 3840 x 2160: a picture buffer is 13.5 MB (the decoder's MB, 2^20
  bytes). 7 pictures, 4 tasks: 95 + 47 = 142 MB; 6 pictures, 3 tasks: 81 + 45 = 126 MB (3 % slower). With `rsx = 1`,
  6 pictures, 3 tasks and `input_bytes = 3 << 20`: 81 + 42 MB and the RSX part's 29 MB (2 prediction surfaces of
  12 MB, the 3 MB vertex ring, 2 row buffers of 1 MB) = 152 MB. TEE Vanced had 26 MB free with the 1440p block at 12
  pictures (140 MB), so about 166 MB for the block: all three fit. (0.3.0 needed 172, 149 and 188 MB.) Opening for 4K costs that memory even while a 1440p stream plays: open for 4K only when a 4K stream
  is chosen, and close and open again for the other size.
- `pictures` can go down to 8 or so when the app holds one picture at a time; too few only makes the decoder wait.
- The decoder allocates in `tvp9_open` and fails there with a message when memory is short. With `rsx = 1` the
  prediction surfaces are taken in `tvp9_open` too; the ring, the rectangle buffers and the RSX memory at the first
  key frame - if those fail, the stream runs on the SPEs alone.

## Driving it from TEE Vanced's player

The shape is `decode-h264.c`'s TEE Decoder backend with other names:

| the player wants | TEE VP9 |
|---|---|
| open for a stream | `tvp9_default(&c); c.log = ...; d = tvp9_open(&c, err, sizeof(err))` |
| feed a sample with its pts | `tvp9_feed(d, block, size, pts)`: 1 taken, 0 full (retry), -1 never |
| backlog | none needed: `tvp9_feed` says 0 when the decoder has enough (6 MB of input, 3 frames in the entropy stage) |
| next picture | `tvp9_get_picture(d, &pic)`: 1, 0 none yet, -1 end or error |
| done with it | `tvp9_release_picture(d, &pic)` |
| seek | release every picture, `tvp9_flush(d)`, feed from a key frame |
| change of quality (1440p <-> 1080p) | no flush: go on feeding with the other stream's key frame (0.2.2) |
| end of file | `tvp9_end_of_stream(d)`, then pictures until -1 |
| close | `tvp9_close(d)` |
| why it stopped | `tvp9_error(d)` |

What is different from H.264:

- **No reordering.** Every block gives one picture or none, in the order fed, with the block's pts. (0.3.2) A player
  that falls behind tells the decoder its clock: `tvp9_skip_before(d, clock + 100)` leaves out the frames no other
  refers to - the harder YouTube streams have one every 5 - 12 frames, calmer ones none.
- **A block is what the container stores**: a WebM `SimpleBlock` / `Block` payload of the video track, unchanged.
  Superframes (a hidden frame in front of a shown one) are split inside. No codec private data is needed.
- **Starting anywhere:** blocks before the first key frame are dropped by the decoder. `tvp9_probe(block, size, &w, &h,
  &profile)` returns 1 for a key frame and gives the size - for the demuxer's seek and for the question "can the
  decoder take this stream" (profile 0, size within the configuration) before opening it.
- **Draw from the block, do not copy.** `pic.y / u / v` with `pic.stride_y / stride_c`, or `pic.offset_y / _u / _v`
  into the picture block for the RSX. The planes are not packed: rows are `stride` apart (2720 and 1376 bytes at
  1440p) and there is a border around the picture. `tvp9_copy_i420` exists, but a 1440p picture is 5.5 MB - at 60 a
  second that is 330 MB/s of copying on the PPU. TEE Vanced's `getFrameH264` copies into the slot's buffer; for VP9
  the slot should hold the `tvp9_picture` and release it when the slot is reused.
- **Hold at most 3 pictures.** A held picture keeps one of the 10 buffers.
- **Scaling:** the picture is 2560 x 1440, the PS3 puts out 1080p. The RSX scales when it draws (a bilinear texture
  fetch); nothing in the decoder scales.

## The RSX prediction (optional)

**What it is.** With `tvp9_config.rsx = 1` the RSX draws the inter prediction of the blocks that have one reference
frame - most blocks of a YouTube stream - into surfaces in main memory, one superblock row after the other, and the
pixel SPEs fetch it there instead of computing it. How many block sizes it gives the RSX the decoder finds out by
measuring while it plays. The pictures are the same, bit for bit; `tvp9_stats.rsx_frames` counts the frames the RSX
had a part in.

**What the app does for it.**

1. Compile `rsx_mc.c`, `vp9_rsxmc.c`, `vp9_tables.c`, `tv9_rsx_programs.c` too, and all of the block with `-DTV9_RSX`.
2. Implement the nine functions of `tv9_rsx_host.h` in its display code and keep the five rules written at the top of
   that header. In short: one command buffer and one lock for the app's drawing and the block's; room made before
   writing, the buffer started over at its beginning instead of wrapping; each side sets all the state it needs and
   the app counts its own draws (`tv9h_state_gen`); **no `cellGcmSetWaitFlip`** - the PPU waits for the flip
   (`cellGcmGetFlipStatus`); a decoder picture is released when the flip after its draw has happened.
3. A command buffer of 512 KB or more (the test application's is 1 MB; TEE Vanced's is 64 KB today). The block asks
   for 49 KB of room before a row and for 1 KB before every draw, and starts the buffer over (rule 2) when that is
   not there; libgcm's own segment callback must never run.
4. `tvp9_default(&c); c.rsx = 1;` - nothing else in the interface changes.

The block starts two PPU threads of its own for the RSX part (priority 1000, 64 KB stacks) and uses the labels 200,
201 and 210 - 212.

**The test application's display code is in `reference/`** (PSL1GHT; this is the code that ran on the console):
`gfx.c` / `gfx.h` - the command buffer's set-up (libgcm's first segment replaced by the whole buffer), the lock, the
restart, the flip without a wait, the state counter, and the nine `tv9h_` functions; `vshow.c` - a thread that draws
the decoder's pictures onto the screen while the block predicts (one frame: target, programs, three plane textures,
one rectangle, flip; 1100 bytes of commands); `yuv.fpasm` - its fragment program. The names differ from Sony's by
their prefix only (`gcmSetFlip` - `cellGcmSetFlip`, `gcmGetFlipStatus` - `cellGcmGetFlipStatus`,
`gcmResetFlipStatus`, `gcmGetControlRegister`, `gcmAddressToOffset`, `gcmMapMainMemory`; `rsxFlushBuffer` is
`cellGcmFlush`, `rsxSetJumpCommand` `cellGcmSetJumpCommand`, `rsxMemalign` is librsx's allocator for RSX memory - an
app with Sony's SDK has its own). `vshow.c` writes its commands with the block's `rsx_emit.h`; an app can use
libgcm's functions for its own drawing just as well.

**Display and prediction together, measured** (test application 3.71; repeated with 3.72, these sources: all pictures
equal again; the RSX scales each 1440p picture to 1080p
with a bilinear fragment program and flips; pictures a second):

| clip | the RSX predicts | ... and shows | shown in order at a player's pace: flips a second, late flips |
|---|---:|---:|---|
| Elden Ring passage | 59.0 | 57.7 | 58.6, 9 late of 478 (the decoder is below 60) |
| blizzard | 77.0 | 74.0 | 59.9, 0 late of 1103 |
| confetti | 73.5 | 71.2 | 59.8, 3 late of 970 (a gap of two vertical blanks each) |
| costarica | 75.0 | 70.9 | 59.9, 0 late of 1103 |

In a check pass a frame was drawn at every vertical blank (25098 flips) while every one of the 3662 pictures was
compared with ffmpeg: all equal. On the SPEs alone showing costs under 1 picture a second. The late flips with the
RSX come from the RSX being behind with rows when a frame's commands arrive (up to 25 ms from a frame's commands to
its flip, 16 ms as a rule); not tried: three display buffers with a frame handed in one vertical blank ahead. (3.79)
At 4K the same: one picture in five a blank late while the RSX predicts - see "4K on the screen".

**When something goes wrong.**

- *The RSX part cannot start* (no memory, a mapping fails): a log line, the stream plays on the SPEs alone.
- *The RSX stops taking the block's commands while a stream plays* - a row's label has not come 2 s after its
  commands, or the command buffer or the vertex ring stays full for 2 s: the block gives the RSX up until
  `tvp9_close`, lets the pixel SPEs go that wait for rows, and goes on on the SPEs alone. The frames that were under
  way then have no proper predictions and the frames after them build on those, so **no picture is handed out until
  the next key frame** that enters the decoder after the failure (`tvp9_picture.index` skips those numbers; real
  YouTube streams have a key frame about every 5 seconds). `tvp9_error` stays NULL; the log says what happened.
  Tested by making it happen after 3000 rows on two clips: 3 and 279 pictures were not handed out, every picture
  that was is equal to ffmpeg.
- *The RSX stands still for a while* (the test: its front end held at a label): 0.5 s is ridden out, all pictures
  come, all equal. 3 s ends as the case before - noticed after 2 s; the RSX's late rows do no harm.
- *A command the RSX hangs on for good* (an app that breaks rule 2 or 4, a wrong state): the screen freezes and only
  a restart of the console by hand helps. **The first runs with `rsx = 1` in the app belong on a console with TEE
  beside it.**

## Threads and SPEs

- `tvp9_feed` / `tvp9_end_of_stream` from one thread, `tvp9_get_picture` / `tvp9_release_picture` from one thread
  (the same or another), `tvp9_flush` / `tvp9_close` while nothing is fed. The decoder has one PPU thread of its own.
- `tvp9_open` starts 6 SPU threads (one group each, as the TEE Decoder does) and `tvp9_close` ends them. Close the
  H.264 decoder first: a 7th SPU thread froze the console.
- (0.3.1) **The SPU groups need memory of the system, outside the app's heap** - a few hundred KB each. In the test
  application (PSL1GHT, a heap that never gives memory back to the system) a 4K open failed with "SPU group 2 did not
  come: 0x80010004" (not enough memory) once the heap had grown to within 1 MB of the process's limit: repeated opens
  with ever larger blocks had grown it. Every open after that failed the same way. For TEE Vanced: leave a few MB
  of the system's memory unallocated beside the heap, and do not let the heap grow for each new stream - one fixed
  picture block (`picture_memory`) for the largest size helps.
- An SPE that does not answer for 10 s stops the decoder with an error; `tvp9_close` then ends the SPU threads by
  force.

## What the decoder refuses

Profile 1 - 3 (10 bit, 4:4:4), a stream larger than the configuration, a reference frame of another size (a size
change without a key frame), and (0.3.0) a frame wider than 2560 pixels with more than one tile row or with a tile
column wider than 2560 pixels. `tvp9_error` says which. YouTube's VP9 up to 4K is profile 0 (except the HDR tracks,
which are profile 2).

## Formats (for the stream choice)

VP9 itags are WebM: 315 (2160p60), 313 (2160p, 24 / 25 / 30 fps), 308 (1440p60), 271 (1440p30), 303 (1080p60), 248
(1080p30), 302 (720p60), 247 (720p30). 337 / 336 are the HDR tracks (profile 2, not decoded). Up to
1080p YouTube also has H.264 in MP4, which TEE Vanced plays today; VP9 is what gives 1440p.
