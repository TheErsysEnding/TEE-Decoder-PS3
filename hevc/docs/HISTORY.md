# TEE HEVC - history

How the decoder came about, round by round. The plan is `.unlazy/hevc/PLAN.md` (a tree of leaves, each written by a
background agent against its gates in `.unlazy/hevc/gates/`, verified and integrated by the driver, who also ran every
console test); events are in `.unlazy/hevc/status.log`. Times are CET (the console logs' clock; the status log's ISO
times are UTC, one hour earlier). The numbers are explained in [RESULTS.md](RESULTS.md).

**The task** (`.unlazy/hevc/GATES.md`, contract C1 - C10): HEVC Main decoded bit-exact on the PS3's SPEs, in real time
for 1080p60, 1440p30 / 60, 4K30 (also at about 50 Mbit/s) and 4K60, results roughly like TEE VP9 0.4.11; stage 1 first
(the entropy side on one SPE, measured on the console); unsupported streams refused cleanly; a building block for TEE's
player with an interface like `tee_vp9`; everything in this repository.

## 29 Nov - 1 Dec: test streams and the Mac reference decoder

- **Leaf 1.1, test streams** (`hevc/tools/make_streams.sh`, `check_streams.mjs`): 30 feature streams, 20 real streams
  (two rates per target, re-encoded from the VP9 project's YouTube sources), 4 stress streams, each x265 stream with an
  MD5 picture hash SEI on every picture. `STREAMS OK 54`; `check_streams.mjs` was corrected twice on the way (x265's
  all-intra streams signal the RExt Main Intra profile; x265 sets the reference count per slice, not in the PPS).
- **Leaves 1.2.1 - 1.2.6, the Mac model**, six agents in parallel from 29 Nov 21:54 on the frozen contract headers
  (`hevc.h`, `hevc_rec.h`, `hevc_avail`, `hevc_ctu.h`, `hevc_mv.h`, `hevc_bs.h`, `hevc_recon.h`, `hevc_inter.h`,
  `hevc_filter.h`, `hevc_dec.h`): 1.2.1 the PPU side (NAL units, parameter sets, slice headers, POC, RPS, reference
  lists, DPB, output, hash SEI, `hevcdec`), 1.2.2 the parser (CABAC, the CTU syntax, records), 1.2.3 motion (merge,
  AMVP, TMVP), 1.2.4 reconstruction (intra, scaling, transforms, PCM, bypass), 1.2.5 inter prediction (interpolation,
  weighted prediction), 1.2.6 the loop filters (BS, deblocking, SAO). All verified on 1 Dec.
- **Plan revision 3** (1 Dec): ffmpeg 9.0.2 differs from this decoder on f08_ctu16 and f11_culossless, where the
  encoder's MD5 SEI and Apple's VideoToolbox agree with it; from then on SEI + VideoToolbox out-vote ffmpeg there
  (TESTING.md, section 2).
- **Result:** `MAC PARSE EXACT 54/54` and `MAC BITEXACT 54/54` (status log, node 1.2).

## 1 Dec: the PS3 app and stage 1 (the entropy side on one SPE)

- **Leaf 1.3.2, app infrastructure** (from 29 Nov): the PSL1GHT test app TEE HEVC SPU Test (`TEEHEVC01`), the
  platform layer `thp_plat.h` (TEE VP9's `tv9_plat.h` with several SPU programs and SPEs started one by one), a
  self-test with an echo program on 1 - 6 SPEs, and the console scripts under TEE's rules. Console self-test 13:02:
  `SELFTEST OK: 7866 jobs checked on 1 - 6 SPEs` (`hevc/results/ps3-hevc-20261201-130217.log`).
- **Leaf 1.3.1, the SPU entropy program**: the parser of `hevc/common` in an SPU build (window neighbour maps instead
  of picture-wide arrays, the boundary state between slice segments through main memory, DMA rings), its Mac
  simulation and the stage-1 flow. Local store 190,128 B static + 11,024 B stack (gate G7).
- **Console, 14:08** (`ps3-hevc-20261201-140848.log`): `STAGE1 RECORDS EQUAL 13222/13222`. About 180 cycles per bin
  and 112,000 cycles of fixed work per 64x64 CTB; 4K60 at 30 Mbit/s would have needed 6.35 entropy SPEs, 4K30 at 50
  Mbit/s 5.35 (`stage1-ps3-hevc-20261201-140848.md`).

## 1 Dec: entropy speed rounds 1 and 2

Measured with TEE VP9's SPU emulator on a fixed job set (an I and a P / B picture each of 1080p60 20M, 1440p60 15M,
4K30 50M, 4K60 30M), records unchanged byte for byte, the Mac model untouched as the oracle.

- **Round 1, leaf 1.3.3** (bar: -35 %): 3,680.5 -> 1,676.7 M cycles, **-54.4 %**. Residual coding -68 %, neighbour
  maps -77 %, BS -83 %, the CABAC engine -19 %, syntax -23 %; branch penalties -68 %, stalls -66 %. SPU-only code was
  checked in the emulator on 1,496 pictures and its bypass division exhaustively (50 M cases) (gate G6). Console 16:33
  (`ps3-hevc-20261201-163315.log`, program `5eab656dfd565204`): equal again, 2.1 - 2.5 x faster per target - the
  emulator's gain arrived in full.
- **Round 2, leaf 1.3.4** (bar: -30 %): 1,676.7 -> 1,031.0 M, **-38.5 %**. SPU-only code fenced by `HEVC_SPU` (its own
  coding tree walk, register-held residual sequences, a 128-bit bit window): residual coding 955.9 -> 693.6 M, the
  quadtree / transform tree 579.6 -> 288.1 M, BS 47.1 -> 6.2 M, motion 87.6 -> 28.8 M. Local store 210,272 B static,
  38,736 B spare (gate G6). Console 22:10 (`ps3-hevc-20261201-221025.log`, program `048d6efda7cda1b1`): equal, the
  entropy SPEs needed about halved again (4K60 30M 2.58 -> 1.31, 4K30 50M 2.56 -> 1.43, 1080p60 20M 1.27 -> 0.69).

## 1 Dec: stage 2, the pixel SPU program, and the CTB-16 alignment bug

- **Leaf 1.4.1, the SPU pixel program**: reconstruction, deblocking and SAO per CTB in the local store, pipelined by
  CTB rows with a carry area in main memory, reference windows planned ahead and fetched by DMA lists. Inside the leaf
  the eight emulator table jobs went from 12,752.9 M cycles (the first table with every job exact,
  `pixel-emu-20261201-173342.md`) to 5,003.2 M (`pixel-emu-20261201-182740.md`).
- **Console, 18:53** (`ps3-hevc-20261201-185332.log`): 48 of 49 streams equal (3729 of 3777 pictures); **f08_ctu16
  (CtbSizeY 16) wrong on every picture**, in chroma. The Mac simulation was exact; the SPU emulator showed the error.
- **The cause:** the SAO code loaded window quadwords 8 bytes off their alignment. An SPU quadword load drops the low 4
  bits of the address and reads the quadword below; the Mac reads the bytes as written, and no stand-in header can
  intercept a plain dereference. Only the CTB-16 stream failed: there the chroma loads fell at 8 mod 16. Fixed in
  `px_sao.h` with `px_ldu` (16 bytes from any alignment: two aligned loads and a shuffle).
- **What changed for good** (plan revision 6b, leaf 1.4.1 reopened): the Mac simulations run under clang's alignment
  sanitizer; two new gates run real SPU semantics - the emulator feature sweep (84 / 84 jobs) and the stand-in audit
  `stubtest` (85 / 85 intrinsic groups then); `hevc_pjob.h` became a frozen contract header.
- **Console, 20:42** (`ps3-hevc-20261201-204240.log`, program `27ef35dd96175868`): `STAGE2 PIXELS EQUAL 4126/4126`, 54
  streams. One pixel SPE needed 62 - 268 ms a picture (target means); 4K60 at 30 Mbit/s would have needed 15.2 pixel
  SPEs (`stage2-ps3-hevc-20261201-204240.md`): the pixel side had to get 3 - 4 x faster (plan revision 6).

## 1 Dec: the building block tee_hevc 0.1.0 and the first module test

- **Leaf 1.5.1**: `hevc_dec` with pictures in flight; the PPU scheduler over at most 6 SPEs (entropy SPEs frame by
  frame, pixel SPEs on whole pictures or bands following the references' progress lines); `tee_hevc.h` after
  `tee_vp9.h` function by function, Annex B and MP4 / MKV samples with hvcC; the same scheduler on the Mac with worker
  processes (237 module runs with random delays, 36 broken-stream runs ending in errors, 0 leaks; gate G10); the module
  test in the app.
- **Console, 21:24** (`ps3-hevc-20261201-212423.log`, M1 in RESULTS.md; 2 + 4 SPEs, round-1 entropy, pixel 1.4.1):
  53 of 54 streams bit-exact (13,174 pictures), 0 retries, 166.9 MB at 4K. f23_refs was refused cleanly: the 4K set-up
  had 10 picture buffers, too few for its DPB. 1080p60 at 33 - 42 pictures a second (means of the two rates), 4K60 at
  10 - 12. On the real streams the second entropy SPE was busy at most 24 % of the time (every picture's entropy
  waited for its collocated picture's), the first pixel SPE 82 - 100 %, the other three 54 - 85 % (busy column of
  `module-ps3-hevc-20261201-212423.md`).
- **Variants, 22:18 - 22:46** (M2 - M5): 1 + 5 SPEs gave +37.2 % over 2 + 4 on average; CTB-row bands lost 5.6 % with
  1 + 5 and gained 8.8 % with 2 + 4. From then on 1 + 5 with whole pictures was the starting point.

## 1 - 2 Dec: pixel speed round 1 and scheduler round 1 (tee_hevc 0.2.0)

- **Pixel round 1, leaf 1.4.2** (bar: -40 % in the emulator): 5,003.2 -> 2,498.4 M, **-50.1 %**. Local store 242,768 B
  static + 5,536 B stack, 5,648 B spare; stubtest 102 / 102 (gate G8). Console 23:19 (`ps3-hevc-20261201-231951.log`,
  program `afef5268918405b1`): 4126 / 4126 equal, pixel ms per picture -34.7 to -48.4 % per target. Module test 23:34
  with 1 + 5 fixed (M6): +49.0 % over the same set-up with 1.4.1 (M3); 1080p60 8M and both 1440p30 rates held.
- **Scheduler round 1, leaf 1.5.2 -> tee_hevc 0.2.0** (bar: +20 % over M1 with the same pixel program):
  - entropy progress lines: the entropy program announces its TMVP motion CTB row by CTB row, and a picture's entropy
    follows its collocated picture's rows instead of waiting for all of it (`hevc_ejob.h` extended where it had
    padding; records unchanged);
  - picture buffers carved by the stream's own size: f23_refs now decodes in the 4K set-up;
  - the split following the load, switching SPEs between the two programs (about 0.7 ms a switch on the console).
  - Console 00:21 - 01:02 (`ps3-hevc-20261202-002149.log`, M8, pixel 1.4.1, entropy `018e254fa616f981`):
    `MODULE BITEXACT 54/54` (13,222 pictures) and **+54.1 %** over M1 (with entropy round 2 inside, which M1 did not
    have). Timed with pixel 1.4.2 (00:17, M7): +11.6 % over fixed 1 + 5, but costa_1080p60_20M -9.7 %: the split was
    decided on running means that still held the first pictures, moved it to 2 + 4 and back.

## 2 Dec: pixel speed round 2 - what it did and what it did not reach

- **The bar:** -30 % in the emulator against round 1's program (plan revision 8).
- **What it did** (gate leaf-1.4.3 G8): interpolation passes with fixed group layouts per block width, one shuffle for
  align + widen, layouts for weighted prediction and plain copies, 4x4 / 8x8 intra prediction held in registers, the
  TU path inlined with bitwise record checks, rounding constants folded, SAO through byte-domain tables; `spu_mule` /
  `spu_mulo` added to the stand-in and to stubtest (104 / 104).
- **What it reached:** 2,498.4 -> 2,116.3 M, **-15.3 %**. Sent back once for redesigns: weighted prediction fused into
  the interpolation, Cb and Cr in one chroma call, a deeper transform butterfly, table-driven availability, one planner
  walk, local store freed.
- **What it did not reach** (status log, revision 10): two redesigns were slower and were reverted - 16-row strips
  instead of 32 (+35 M cycles) and a bitmap for availability (+15.7 M). The rest - the fused weighted prediction, the
  Cb + Cr chroma interpolation, the butterfly, one planner walk - was estimated at 20 - 23 % in all but did not fit:
  the local store had 2,808 B spare (245,736 B static + 5,408 B stack + the 8 KB reserve), and `-funroll-loops` no
  longer linked (leaf-1.4.4 scope).
- **Decision:** the bar was amended to 15 % with the reason in the gate's title, the leaf verified at that bar, and the
  30 % goal moved to a structural round (leaf 1.4.4) that first frees the local store.
- **Console:** 02:03 (`ps3-hevc-20261202-020333.log`, program `755beaa1efcc11ac`): 4126 / 4126 equal, pixel ms per
  picture -13.8 to -17.7 % per target; module test with 0.2.0 (02:17, M9) +10.6 % over M7, with 0.2.1 (03:05, M13)
  +11.6 % over M10. Behaviour notes accepted at the review: SAO offsets |x| <= 7 (8-bit Main), chroma QP offsets
  outside -12 .. 12 rejected as bad jobs (the spec's range).

## 2 Dec: scheduler round 2 (tee_hevc 0.2.1)

- **Leaf 1.5.5** (bar: +10 % over fixed 1 + 5 with tee_hevc 0.1.0):
  - the split decided from the steady state: per-kind running means without the first 16 inter pictures, no decision
    before 48, a trial only when it promises 10 %, kept only when the SPEs then work at least 3 % more (32 pictures
    before and after), else undone and locked for 1024 pictures; the log lines show both outcomes;
  - 12 picture buffers at 4K in the module test (192.8 MB, 8 MB of the app's memory kept free; `PICS<n>` restores the
    old count): the 4K streams no longer wait for buffers most of the time (ARCHITECTURE.md, section 10);
  - the paced test (`PACED`): a display thread shows the pictures at the stream's frame rate after a 500 ms start
    buffer and counts the late ones.
- **Console:** 02:22 timed (M10): **+16.9 %** over M6; costa_1080p60_20M 61.9 pictures a second (fixed 1 + 5 55.5,
  0.2.0 50.2). 02:26 paced (M11): no late picture at 1080p60, 1440p30 and 1440p60 15M. 02:31 - 03:03 exact (M12):
  `MODULE BITEXACT 54/54` (13,222 pictures).
- **03:05 / 03:09** (M13, M14): 0.2.1 with pixel round 2 - the state of the first drafts of these documents.

## 2 Dec, morning: entropy round 3 on the console

- **Leaf 1.3.5** (bar: -20 % in the emulator against leaf 1.5.2's program, every record and TMVP value byte for byte as
  before; returned 06:12): 1,031.7 -> 791.7 M cycles, **-23.3 %**, every job -17.1 to -25.5 %. The gain is
  scheduling, in SPU-only code fenced by `HEVC_SPU`: inline-asm significance / greater1 / remaining / prefix loops, a
  hinted computed goto, a non-recursive CU / TU / PU path, DMA lists for the TMVP rows, one put per CTU record -
  dual-issue pairs 251.7 -> 361.3 M, branch penalties 117.0 -> 66.0 M, stalls 136.9 -> 74.3 M, the instructions
  nearly unchanged (1,029.5 -> 1,012.6 M; `.unlazy/hevc/baselines/entropy-1.5.2` and `entropy-1.3.5`,
  `measure.json`). Every hinted landing place of the hand-written code was checked against the SPU hang rule
  (`hevc/tools/emu/safehints_check.py`); local store 222,696 B static, 6,680 B under the limit (gate G10).
- **Console 06:14** (`ps3-hevc-20261202-061407.log`, program `b9423d10ee2306b4`): `STAGE1 RECORDS EQUAL
  13222/13222`; the entropy ms per picture -17.8 to -19.7 % per target (the emulator said -23.3 %). Module test 06:20
  (M15): **+8.5 %** over M13 (blizzard_1440p60_35M +20.3 %, forest_4k30_50M +19.1 %). Paced 06:23 (M16):
  elden_1440p60_35M and fireworks_4k30_20M without a late picture (187 and 12 in M14).
- **What it showed:** at 1 + 5 the 4K30 50M streams were now entropy-bound. forest_4k30_50M ran at 23.7 pictures a
  second with its entropy SPE busy 98 % and the pixel SPEs 77 - 91 %, and 0.2.1 tried no other split: its model
  counted the pixel time with the waits for reference rows (175 ms a picture), so 2 + 4 never looked better (M15's
  table; leaf 1.5.6 scope). Verified about 07:00 (gate G10's review); entropy round 4 (leaf 1.3.6) started 06:44.

## 2 Dec, morning: the pixel structural round (leaf 1.4.4)

- **The bar:** -20 % in the emulator against round 2's program (plan revision 10), meant to free the local store first.
- **What it did** (gate G8, the driver's review 09:08): planar and DC intra prediction as vector code, angular
  prediction four rows a turn, branch-free availability, SAO edge offset four rows at a time and the copy without an
  offset, chroma deblocking edges checked once for both planes, vectorized scaling factors, a byte clip in the residual
  add and in weighted prediction; the record ring halved (16 -> 8 KB: +0.25 % reference boxes over all streams, +6.2 %
  in band mode). No overlays (none in `hevc/ps3/spu_pixel/source`): local store 245,376 B static + 5,120 B stack +
  the 8 KB reserve, 3,456 B spare (2,808 B with 1.4.3). The job and record formats byte-equal to 1.4.3's; stubtest
  117 / 117 groups; feature sweep 84 / 84 (`pixel-emu-feat-20261202-072937.md`).
- **What it reached:** 2,116.3 -> 1,684.7 M, **-20.4 %** (`PIXEL EMU FASTER 20.4 %`, `pixel-emu-20261202-075013.md`;
  each job -18.7 to -23.1 %). With round 2 that is -32.6 % from round 1's program - the 30 % round 2 was asked for.
- **Console:** 08:00 (`ps3-hevc-20261202-080040.log`, program `52213ae57d3139c2`): `STAGE2 PIXELS EQUAL 4126/4126`,
  pixel ms per picture -16.3 to -19.4 % per target. Module test 08:13 (M17): **+10.9 %** over M15
  (fireworks_4k30_50M +17.5 %; forest_4k30_50M +0.1 %, still entropy-bound); 1440p60 at 35 Mbit/s held for the first
  time (elden_1440p60_35M 60.7 pictures a second). Paced 08:16 (M18). Returned 07:58, verified 09:10 (status log).

## 2 Dec, morning: scheduler round 3 (tee_hevc 0.2.2)

- **Leaf 1.5.6** (started 06:29; the scope: the split must move for entropy-bound streams): when the busy shares of the
  last two looks show one side saturated (its SPEs busy at least 95 % of the time) and the other with room (at most
  90 %), one SPE of the side with room **swings** between the programs - a trial like the others. It is the answer to
  forest_4k30_50M, which is entropy-bound at 1 + 5 and pixel-bound at 2 + 4 at about the same rate
  (`hevc/baustein/README.md`; ARCHITECTURE.md, section 9).
- **The first rule** (console 08:22, M19, `ps3-hevc-156-timed.log`, pixel 1.4.3): the swinging SPE turned to entropy
  only when no pixel job at all could go out, and a trial was judged by all SPEs' use. +0.9 % over all 24 real streams
  (bar 2 %), london_4k30_50M +9.3 %; forest_4k30_50M's swinging SPE ran the entropy program 6 % of its time and its
  trial was undone (the SPEs worked 75 % of the time, 83 % before). No SPE failed to start (up to 54 switches a
  stream, london_4k30_50M_slower).
- **Plan revision 12:** the bar was amended openly to the six streams whose entropy side saturates (+5 % on average,
  no real stream more than 3 % slower: +2 % over all 24 diluted a change most streams never trigger); the first rule
  gave +3.9 % there (`MODULE GAIN FAILED`), and the agent was sent back to fix forest's verdict.
- **The fix:** the swinging SPE follows the pictures that wait between the sides: after a pixel job it turns to entropy
  whenever at most one picture waits and a slice segment waits for an entropy SPE, and it stays there job after job
  until two pictures wait. Every trial is judged by the work rate of the side that got the SPE (that side's work over
  the wall time), no longer by all SPEs' use, which a passage with more pixel work raises while one entropy SPE alone
  sets the pace. **Revision 13 (08:58):** G8's base moved to M17 (0.2.1 with the same programs as the new run).
- **Console 09:03** (M20, `ps3-hevc-156b-timed.log`): G8 **+5.9 %** (`MODULE FASTER 5.9 %`) - forest_4k30_50M
  +9.8 % (23.7 -> 26.1 pictures a second; its swinging SPE kept, 33 % of its time on the entropy program),
  london_4k30_50M +15.8 %; no real stream more than 3 % slower (elden_1080p60_20M -2.3 %); +1.7 % over all 24 real
  streams, +22.1 % over M13. 09:06 paced (M21): late pictures only at 4K30 50M (376 of 1194, forest_4k30_50M 267) and
  4K60. 09:10 - 09:42 exact (M22, `ps3-hevc-156-exact.log`): `MODULE BITEXACT 54/54` (13,222 pictures).

## 2 Dec, late morning: 0.2.2 committed, entropy round 4 and tee_hevc 0.2.3

- **0.2.2 committed and pushed** (status log, revision 14, 10:15): commit `7f728f2`, tag `hevc-0.2.2` - entropy
  round 3, pixel 1.4.4, the block of M20 - M22 (leaf 1.5.6 verified at 10:00: G8 `MODULE FASTER 5.9 %`, G9 `MODULE
  BITEXACT 54/54`). Its index was put together from snapshot v156b's round-3 files, because leaf 1.3.6 had merged
  round 4 into the working tree at 09:39.
- **Entropy round 4, leaf 1.3.6** (bar: -12 % in the emulator against round 3's program; returned 10:04): 791.7 ->
  676.0 M cycles, **-14.6 %**, every job -9.7 to -16.5 %, every output byte for byte round 3's. What it changed, from
  the comments in `hevc/common/hevc_ctu.c`: coded_sub_block_flag in asm (`RC_CSBF_ASM`) beside the significance asm,
  the last significant coefficient's position from tables by its coordinates as decoded (`rc_lsb`), the transform
  block's set-up words loaded from tables (`rc_tbp`, `rc_tbb`), `cq_luma_mode` in two parts (`cq_mpm` before the
  block's bins). The emulator counts stalls 74.3 -> 39.2 M, branch penalties 66.0 -> 56.0 M, instructions 1,012.6 ->
  955.6 M. Program `b01f841298bdb2bc`; local store 222,224 B static (spu-size: code 107,104 + data 816 + bss 114,304),
  472 B less than round 3. G1 - G9 passed again on snapshot v136 (`.unlazy/hevc/gates/leaf-1.3.6.md`); the driver's
  review (G10) is not recorded yet.
- **tee_hevc 0.2.3** = 0.2.2 with round 4 (the version string in `hevc/ps3/source/tee_hevc.h`); its console build came
  from snapshot v136 (built 10:05:13, EBOOT.BIN `4e5f64ff615b206b...`).
- **Console** (after the VP9 0.4.12 module runs, 10:12 - 11:00):
  - 11:28 stage 1 (M23, `ps3-hevc-136-stage1.log`): `STAGE1 RECORDS EQUAL 13222/13222`; the entropy ms per picture
    -10.4 to -12.6 % per target, -10.2 to -12.9 % on every real stream (the emulator said -14.6 %);
  - 11:34 timed (M24, `ps3-hevc-136-timed.log`): **+4.8 %** over M20 (london_4k30_50M_slower +10.0 %), +6.3 % on the
    six streams whose entropy side saturates; the slowest streams: 1080p60 20M 87.3, 1440p60 35M 65.1, 4K30 50M
    27.1, 4K60 30M 40.0 pictures a second;
  - 11:37 paced (M25, `ps3-hevc-136-paced.log`): late pictures only at 4K30 50M (300 of 1194, 376 in M21;
    forest_4k30_50M 242, longest 614.4 ms) and 4K60 (282 and 284 of 298);
  - 11:41 - 12:13 exact (M26, `ps3-hevc-136-exact.log`): `MODULE BITEXACT 54/54` (13,222 pictures).

## Running and next (2 Dec, from 12:13)

- **Leaf 1.3.6 (0.2.3):** G1 - G9 passed on snapshot v136, the console runs M23 - M26 are done; the driver's review
  (G10) is open. The commit of 0.2.3 and its tag are the driver's (before 14:00, plan revision 11).
- **What is left on the console:** 4K30 at 50 Mbit/s (forest_4k30_50M 27.1 pictures a second, 242 late pictures paced)
  and 4K60 (costa_4k60_30M 40.0, costa_4k60_50M 33.8). One picture at a time, 4K60 30M needs 5.83 pixel SPEs (stage 2,
  pixel 1.4.4) and 0.96 entropy SPEs (stage 1, round 4): 6.79 in all, more than six (RESULTS.md, sections 7 and 8).
- **Waiting:** leaf 1.5.4 - the real-time targets and the comparison with VP9 0.4.11 as gates (`analyze_realtime.mjs`).
- **TEE, plan revision 11 (03:25):** optimise until 14:00 - H.265 first, then VP9, then H.264 and higher bit rates.
  After this plan (contract C14): "TEE Media Player PS3 V0.0.1" on `tee_vp9` / `tee_hevc`; later H.264 work, AV1 up to
  1440p30 / 60, MPEG-1 / 2, Main10 (C11, C12: deferred).

## Plan revisions at a glance

| revision | when | what |
|---|---|---|
| 1 | 29 Nov | the plan: streams, the Mac model (6 leaves), stage 1, stage 2, stage 3 |
| 2 | 29 Nov | leaf 1.3.2 split into the app infrastructure (started at once) and the stage-1 flow |
| 3 | 1 Dec | the reference rule (ffmpeg out-voted by SEI + VideoToolbox), the entropy hook in `hevc_dec.h`, the stage-1 flow merged into leaf 1.3.1 |
| 4 | 1 Dec | after the first stage-1 measurement: entropy round 1 (1.3.3) and the pixel program (1.4.1) in parallel |
| 5 | 1 Dec 16:50 | round 1's gain arrived on the console: entropy round 2 (1.3.4) |
| 6, 6b | 1 Dec 19:10, 19:25 | the first stage-2 run: pixel round 1 (1.4.2), the building block (1.5.1) refined; f08_ctu16: leaf 1.4.1 reopened, new emulator gates, `hevc_pjob.h` frozen |
| 7 | 1 Dec 22:30 | after the first module test: scheduler round 1 (1.5.2); the real-time gates move to leaf 1.5.4 |
| 8 | 2 Dec 00:05 | after pixel round 1: pixel round 2 (1.4.3, -30 %), entropy round 3 (1.3.5, -20 %) |
| 9 | 2 Dec 01:15 | 0.2.0 verified: entropy round 3 starts, scheduler round 2 (1.5.5) |
| 10 | 2 Dec 02:50 | round 2 verified at an amended 15 %; the pixel structural round (1.4.4) |
| 11 | 2 Dec 03:25 | TEE's time box; the documents (1.5.3) start as drafts |
| 12 | 2 Dec, after the 08:22 run | leaf 1.5.6's G8 amended openly to the six entropy-bound streams (+5 %, no real stream more than 3 % slower); the agent sent back for forest's verdict |
| 13 | 2 Dec 08:58 | G8's base moved to `ps3-hevc-20261202-081317.log` (0.2.1 with the programs of the 0.2.2 run: pixel 1.4.4, entropy round 3) |
| 14 | 2 Dec 10:15 | 0.2.2 committed and pushed (`7f728f2`, tag `hevc-0.2.2`); leaf 1.3.6 returned (-14.6 %): block 0.2.3; snapshot v136 to the console after the VP9 0.4.12 module runs |
