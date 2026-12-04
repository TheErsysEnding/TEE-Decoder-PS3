# TEE Decoder

An own H.264 High Profile decoder for the PS3, running on the SPEs. This is its first real-time test: the
user's YouTube video `97id4jD7keo` (format 299: 1920x1080, 60 fps, H.264 High 4.2, 3.6 Mbit/s), two
minutes of it, read from the hard disk, decoded and shown at the display's 60 Hz. No sound, no network.
A stress test with nine synthetic 1080p60 streams at 8, 12 and 20 Mbit/s followed (version 1.0.2), then two
rounds of CABAC tuning for the SPU (1.1.0, 1.1.1: 1.36x, bit-exact) and two of the pixel side (1.2.0, 1.2.1).

**Since 1.3.0 it is a building block for apps** (`tee_decoder.h`; first user: TEE Vanced). It is fed access unit
by access unit from memory, with time stamps, and comes in two tiers: 1 CABAC + 3 pixel SPEs, or 2 + 4. How to
build it into an app: `TEE-DECODER-INTEGRATION.md`. The test app is its reference integration.

It builds on two feasibility tests, copied here and left unchanged in their own folders:

- **TEE CABAC SPU Test:** the CABAC parser.
- **TEE Pixel SPU Test 1.4:** the pixel side (motion compensation, residual, intra, deblocking) with its SIMD kernels.

German summary for the user: `results/ERGEBNIS.md`.

## Result

Console run on PS3 <PS3-IP>, 6 Nov 2026: the measurement with version 1.0
(`results/decoder-20261106-191142.log`, tables in `results/tables-console-run1.md`), the display check with
1.0.1 (`results/display-check/`).

**Yes: the own decoder plays this video in real time at 60 fps with 4 SPEs, 1 CABAC SPE plus 3 pixel
SPEs.**
- Over the whole two minutes, 7393 pictures, no picture was late and none was dropped.
- Every picture is bit-identical to ffmpeg.
- At full speed the same 4 SPEs decode 87 pictures/s, 45 % above real time.

**3 SPEs (1 + 2) are not enough for this video.**
- On average they reach exactly 60.1 pictures/s.
- In a more demanding section, around 50-70 s into the clip, they drop to 57-58 pictures/s.
- Afterwards their margin over the display's 59.87 Hz is too small to catch up.

| run | SPEs | mode | pictures/s | shown | late | dropped | check |
|---|---|---|---|---|---|---|---|
| 1+3-60Hz | 1 + 3 | paced, 60 Hz | **60.0** | 7393 | **0** | **0** | 7393 equal |
| 1+2-60Hz | 1 + 2 | paced, 60 Hz | 59.7 | 5497 | 2484 | 1896 | 7393 equal |
| 1+1-60Hz | 1 + 1 | paced, 1800 pictures | 30.8 | 1012 | 995 | 788 | 1800 equal |
| 1+3-max | 1 + 3 | full speed | **87.2** | | | | |
| 1+2-max | 1 + 2 | full speed | 60.1 | | | | |
| 1+1-max | 1 + 1 | full speed, 1800 pictures | 30.8 | | | | |
| 1+4-max | 1 + 4 | full speed, 1800 pictures | 109.9 | | | | 1800 equal |

The check compared 18 386 pictures with the reference, and 0 differed. At 110 pictures/s (1+4) the CABAC
SPE is 97 % busy and becomes the limit.

**SPE load at 60 Hz (1+3):**
- **CABAC SPE:** 51 % busy.
- **Pixel SPEs:** 90 %, 68 % and 42 %; the next picture always goes to the first idle pixel SPE.
- **Total work for 60 pictures/s:** about 2.5 SPEs.
- **Reference waits:** pixel SPEs almost never waited for reference rows (at most 0.3 % of their time), so
  frame threading costs next to nothing.
- **CABAC lead:** the CABAC SPE stayed a median 390 ms (23 pictures) ahead of the pixel stage.

**Time per picture on one SPE (1+3, 60 Hz):**

| | P | B | I (IDR) | all | 99th percentile | worst |
|---|---|---|---|---|---|---|
| CABAC (ms) | 8.39 | 8.46 | 39.97 | 8.56 | 12.81 | 64.57 |
| pixel side (ms) | 32.32 | 34.03 | 46.26 | 33.34 | 37.96 | 48.53 |

**IDR pictures:** their CABAC takes 40 ms on average and 65 ms at most. That is 2.4-3.9 picture times;
65-118 ms had been estimated.

**Pixel parts**, ms per picture (about 3 ms of loop and bookkeeping between the timed parts is not
listed):

| part | ms |
|---|---|
| stage A (motion vectors, direct, MC plan) | 9.84 |
| motion compensation | 6.15 |
| residual | 2.68 |
| row DMA of the deblocking | 2.51 |
| deblocking strengths | 2.46 |
| deblocking filter | 2.12 |
| MB buffers | 2.06 |
| record reading | 1.25 |
| reference block DMA wait | 0.51 |
| intra | 0.45 |
| borders | 0.20 |
| waiting for reference rows | 0.00 |

**Display:** version 1.0 showed a uniform green, RGB (0, 77, 0), after the first picture of every run; the
textures read as zeros. The measurement was not affected: flips, timeline and counting ran normally, and
the check hashes the decoded pictures directly.

1.0.1 fixes the display (see the pitfalls below). It was checked on the console the same evening
(`results/display-check/`):
- **1800 pictures, 1+3, paced at 60 Hz:** 60.1 pictures/s, 0 late, 0 dropped, all equal to the reference,
  with the same per-picture times as before.
- **Screen snapshot after 300 pictures:** the right picture, 40.4 dB against ffmpeg's BT.709 conversion
  (`results/display-check/console_snapshot_out300.png`).

### Stress test: 8, 12 and 20 Mbit/s (version 1.0.2)

Console run on PS3 <PS3-IP>, 6 Nov 2026, 20:40: one app start, 30 runs, just under 6 minutes
(`results/stress/decoder-20261106-204011.log`; summary in `results/stress/tables-console-stress.md`, made
by `tools/analyze_stress.py`).

**The streams** are the nine synthetic test streams of the CABAC test:
- karts, synth and mandel, each at 8, 12 and 20 Mbit/s;
- all 1080p60 H.264 High with 4 references, B pyramid, weighted prediction and an IDR every 2 seconds;
- karts has 900 pictures, synth and mandel 600 each.

Every run checked every picture.

- **Up to 12 Mbit/s, 4 SPEs (1+3) hold 60 fps.** All six paced runs at 8 and 12 Mbit/s had 0 late and 0
  dropped pictures.
- **At 20 Mbit/s, 4 SPEs are not enough.** With 1+3, karts and synth reach only 53 pictures/s; mandel just
  makes it.
- **5 SPEs (2+3) hold 60 fps on all three 20 Mbit/s streams,** with 0 late and 0 dropped. The margin is
  small: 67-70 pictures/s at full speed.
- **6 SPEs (2+4)** decode the 20 Mbit/s streams at 82-87 pictures/s.
- **Check:** 21 000 pictures in 30 runs, all equal to the reference.

| stream | Mbit/s | 1+3 paced: late / dropped | 1+3 max | 2+3 paced: late / dropped | 2+3 max | 2+4 max |
|---|---|---|---|---|---|---|
| karts | 7.7 | **0 / 0** | 73.7 | | | |
| synth | 8.0 | **0 / 0** | 81.3 | | | |
| mandel | 8.1 | **0 / 0** | 72.3 | | | |
| karts | 11.6 | **0 / 0** | 67.6 | | 71.3 | |
| synth | 11.9 | **0 / 0** | 77.4 | | 78.0 | |
| mandel | 12.2 | **0 / 0** | 71.5 | | 71.5 | |
| karts | 19.2 | 490 / 311 | 53.1 | **0 / 0** | 66.9 | 81.8 |
| synth | 20.0 | 432 / 126 | 53.4 | **0 / 0** | 69.9 | 85.2 |
| mandel | 20.0 | **0 / 0** | 66.2 | **0 / 0** | 70.4 | 86.7 |

"max" is full speed in pictures/s; an empty cell was not measured. Mbit/s come from the file size and the
picture count.

**Time per picture on one SPE** (from the paced 1+3 runs; every run of a stream does the same work):

| stream | Mbit/s | CABAC, all (ms) | CABAC, I pictures: mean / max (ms) | pixel side (ms) | SPEs of work at 60 fps |
|---|---|---|---|---|---|
| karts | 7.7 | 9.37 | 53.8 / 74.4 | 40.1 | 3.0 |
| synth | 8.0 | 7.58 | 24.3 / 28.1 | 35.7 | 2.6 |
| mandel | 8.1 | 8.33 | 30.7 / 35.2 | 41.4 | 3.0 |
| karts | 11.6 | 11.92 | 67.2 / 91.6 | 41.6 | 3.2 |
| synth | 11.9 | 11.41 | 45.0 / 65.7 | 37.6 | 2.9 |
| mandel | 12.2 | 10.68 | 34.5 / 39.7 | 41.9 | 3.2 |
| karts | 19.2 | 16.50 | 87.6 / 114.7 | 44.2 | 3.6 |
| synth | 20.0 | 18.60 | 96.0 / 102.8 | 41.7 | 3.6 |
| mandel | 20.0 | 14.97 | 41.9 / 48.4 | 42.7 | 3.5 |

**Why 1+3 fails at 20 Mbit/s: the single CABAC SPE.**
- **synth:** 18.6 ms per picture on average with the SPE 100 % busy, so at most 54 pictures/s.
- **karts:** 16.5 ms on average, 61 pictures/s on paper, but I pictures take up to 115 ms (7 picture times).
  - In easy stretches the CABAC SPE reaches the lead limit of 24 pictures and idles, 12 % of the run.
  - In hard stretches the pixel SPEs wait for it.
  - Together: 53 pictures/s.
- **mandel:** its I pictures are cheaper (at most 48 ms); 15.0 ms on average is just enough.

**Other observations:**
- **Pixel side:** 36-44 ms per picture on these streams, against 33 ms on the YouTube stream. 3 pixel SPEs
  give at most 68-83 pictures/s, and at 8 Mbit/s they are the limit.
- **The tightest 4-SPE case is karts at 12 Mbit/s.** At full speed its slowest 60 consecutive pictures
  (timed at the end of the pixel stage) run at 52 pictures/s. In the paced run the CABAC lead covers that
  (0 late).
- **With 4 pixel SPEs each one gets slower:** on karts at 20 Mbit/s, 47.9 instead of 44.5 ms per picture.
  The memory bus is busier:
  - DMA waits: 3.4 instead of 1.6 ms;
  - reference-row waits: 1.0 instead of 0.1 ms.
- **Several streams per start (new in 1.0.2):** the picture buffers (65 MB) are allocated once and stay
  mapped for the RSX. With the largest stream (36 MB) loaded, 51 MB of memory stayed free.

**For a player (TEE Vanced):**
- The YouTube clip has 3.6 Mbit/s, 6.8 in its busiest second. Up to 12 Mbit/s, 1+3 held in every test.
- The limit between 12 and 20 Mbit/s was not measured. From the CABAC times it is estimated at about
  15 Mbit/s, depending on the content.
- Above that, 2+3 held at 20 Mbit/s.

### CABAC tuned for the SPU (version 1.1.0)

Console run on PS3 <PS3-IP>, 6 Nov 2026, 22:02 (`results/cabac/decoder-20261106-220231.log`; tables
in `results/cabac/bench-console-1.1.0.md` and `results/cabac/decoder-runs-console-1.1.0.md`).

**What changed in `common/cabac_slice.c`** (the computation only; the output is the same):
- a context's word is the byte offset of its state's row in the LPS / next-state tables, so a decision needs no
  index arithmetic, and it has no branch: the selects are `selb` (inline assembly, because spu-gcc 9.5 copied
  values between scalar and vector registers around `spu_sel`);
- the 4x4 and 8x8 significance maps fetch the next step's two candidate contexts one step ahead;
- the level prefixes keep their context in a register;
- no divisions per macroblock.

The old parser stays frozen in `ps3/spu_cabac/v0`.

**How it was measured:** a benchmark run type (`ps3/source/bench.c`) gives every picture to three SPEs at once:
the frozen parser, the tuned one, and the tuned one with profile timers (`-DCABAC_PROFILE`). The outputs are
compared byte by byte, and the frozen parser's also against TEE CABAC SPU Test's Mac reference (`.cref`).

**Result:**
- **The tuned parser is 12-23 % faster, about 16 % on average.**
- **All 6480 benchmark pictures are identical** across the three parsers and the Mac reference.
- **The 4200 pictures of the decoder runs** with the tuned parser are all equal to the reference.

| stream | ms per picture, v0 | tuned | speed-up | worst I picture, v0 / tuned |
|---|---|---|---|---|
| karts 8 Mbit/s | 9.37 | 8.33 | 1.12x | 74.4 / 60.5 |
| synth 8 Mbit/s | 7.58 | 6.44 | 1.18x | 28.1 / 23.9 |
| mandel 8 Mbit/s | 8.33 | 7.12 | 1.17x | 35.2 / 29.4 |
| karts 12 Mbit/s | 11.92 | 10.53 | 1.13x | 91.6 / 74.5 |
| synth 12 Mbit/s | 11.41 | 9.84 | 1.16x | 65.7 / 53.0 |
| mandel 12 Mbit/s | 10.68 | 9.03 | 1.18x | 39.7 / 33.1 |
| karts 20 Mbit/s | 16.49 | 14.35 | 1.15x | 114.7 / 93.6 |
| synth 20 Mbit/s | 18.60 | 16.18 | 1.15x | 102.8 / 81.1 |
| mandel 20 Mbit/s | 14.97 | 12.56 | 1.19x | 48.4 / 40.4 |
| verify_allparts (all partition types) | 82.07 | 66.47 | 1.23x | 157.5 / 122.9 |
| verify_lowqp (very low QP) | 61.21 | 51.40 | 1.19x | 114.1 / 92.6 |

**Where the tuned parser's time goes now** (share of the time per picture):

| bitrate | coefficients (residual) | prediction syntax (refs, mvds) | other macroblock syntax |
|---|---|---|---|
| 8 Mbit/s | 23-37 % | 17-29 % | 29-35 % |
| 12 Mbit/s | 30-42 % | 19-29 % | 27-31 % |
| 20 Mbit/s | 40-51 % | 18-27 % | 22-26 % |

**Tier 1 (1 CABAC + 3 pixel SPEs) at 20 Mbit/s with the tuned parser:**

| stream | paced 60 Hz, 1.0.2 | paced 60 Hz, 1.1.0 | full speed 1.0.2 / 1.1.0 |
|---|---|---|---|
| synth | 432 late, 126 dropped | **0 / 0** | 53.4 / 61.3 pictures/s |
| mandel | 0 / 0 | **0 / 0** | 66.2 / 70.4 pictures/s |
| karts | 490 late, 311 dropped | 343 late, 241 dropped | 53.1 / 58.4 pictures/s |

**Why karts still misses:** on karts both sides are tight: the CABAC SPE manages 70 pictures/s on paper, the pixel
SPEs 68.
- The CABAC SPE idles 16 % of the time, at the limit of 24 pictures of lead.
- In heavy stretches the pixel SPEs then wait for it.
- A larger lead (48 pictures, a 64 MB records ring) may already fix that; not measured yet.

**Expectation versus result:** less than hoped. `tools/spu_loops.py`, a rough in-order timing model of the
SPU, promised about 30 % fewer cycles in the hottest loop. On the SPU the instruction order matters a lot and
spu-gcc's schedule is not ideal; and most of the time is now outside the coefficient loops.

### CABAC round 2 (version 1.1.1)

Console run on PS3 <PS3-IP>, 6 Nov 2026, 22:31 (`results/cabac/decoder-20261106-223130.log`; tables in
`results/cabac/bench-console-1.1.1.md` and `results/cabac/decoder-runs-console-1.1.1.md`).

**What was added** (again the computation only):
- **mvd fills:** each partition's clipped |mvd| goes into the 4x4 map with one `selb` and a partition byte mask,
  instead of up to 16 byte stores.
- **Neighbour info:** the right column and bottom row come from shuffles.
- **Record header:** built in registers (shuffles, the odd pipe) and written as four quadwords.
- **Engine:** a local for the whole slice.
- **New 16 Mbit/s test streams** (`tools/make_streams16.sh`, kept in `~/Library/Caches/tee-decoder-streams`): the
  user's experience is that YouTube's 1080p60 H.264 stays below that. Every picture is checked against ffmpeg.

**Result: the CABAC stage is now 1.26-1.39x as fast as in 1.0.2** (about 1.36x on average; round 1 alone:
1.16x).
- All benchmark pictures are identical across the three parsers and the Mac reference.
- All decoder pictures are equal to the reference.

| stream | ms per picture: 1.0.2 | round 1 | round 2 | speed-up over 1.0.2 |
|---|---|---|---|---|
| karts 8 Mbit/s | 9.37 | 8.33 | 6.75 | 1.39x |
| synth 8 Mbit/s | 7.58 | 6.44 | 5.61 | 1.35x |
| mandel 8 Mbit/s | 8.33 | 7.12 | 6.02 | 1.38x |
| karts 12 Mbit/s | 11.92 | 10.53 | 8.75 | 1.36x |
| synth 12 Mbit/s | 11.41 | 9.84 | 8.25 | 1.38x |
| mandel 12 Mbit/s | 10.68 | 9.03 | 7.78 | 1.37x |
| karts 16 Mbit/s | 14.28 | | 10.61 | 1.35x |
| synth 16 Mbit/s | 15.38 | | 11.07 | 1.39x |
| mandel 16 Mbit/s | 12.90 | | 9.47 | 1.36x |
| karts 20 Mbit/s | 16.49 | 14.35 | 12.37 | 1.33x |

**Tier 1 (1 CABAC + 3 pixel SPEs) holds 60 fps on all three 16 Mbit/s streams:**

| stream | paced 60 Hz: late / dropped | full speed | CABAC SPE busy | pixel SPEs busy |
|---|---|---|---|---|
| karts 16 Mbit/s | **0 / 0** | 68.9 pictures/s | 64 % | 86 % |
| synth 16 Mbit/s | **0 / 0** | 73.5 pictures/s | 66 % | 80 % |
| mandel 16 Mbit/s | **0 / 0** | 70.9 pictures/s | 57 % | 85 % |

**karts at 20 Mbit/s, tier 1:**
- Now 106 late and 82 dropped (round 1: 343 / 241; 1.0.2: 490 / 311).
- A CABAC lead of 48 pictures changes nothing, because the CABAC SPE is no longer the limit: it is 74 % busy, the
  pixel SPEs 88 %.
- **At 20 Mbit/s the pixel side is the limit now:** 44 ms per picture, at most 68 pictures/s on 3 SPEs.

synth and mandel at 20 Mbit/s were not re-measured:
- The config listed 14 streams and the app took 12, so the last runs played karts again.
- Fixed: 24 streams now, and too many end the config with a log line instead of silently reusing a stream.
- Both held already with round 1's slower CABAC.

**Where the time goes now** (16-20 Mbit/s): coefficients 41-54 %, prediction syntax 14-24 %, other macroblock
syntax 21-24 %. The ~0.3 ms per picture outside the macroblock loop is almost all the profile timers themselves:
before and after the loop only 0.01 ms pass.

### Pixel side, round 1 (version 1.2.0)

Console run on PS3 <PS3-IP>, 6 Nov 2026, 22:59: 15 decoder runs on the 16 and 20 Mbit/s streams
(`results/pixel/decoder-20261106-225918.log`, table `results/pixel/decoder-runs-console-1.2.0.md`).

**What changed:**
- **The row deblocking is double-buffered** (`deblock_row` in `ps3/spu_pixel/source/main.c`): chunk k + 1 comes
  in and chunk k - 1 goes out while chunk k is filtered. Chunk k + 1's overlap is copied from chunk k's buffer
  after the filter; chunk k's put is issued only after chunk k - 1's landed, so the overlap's final bytes are
  written last.
- **Stage A's motion vectors are timed by macroblock kind** (`RT_M_*` in `common/recon.h`, carried in
  `pix_result.aprof`).

**Result:** the deblocking's DMA time falls from about 3.1 to 1.7-2.0 ms per picture; the whole pixel side gets
0.4-0.8 ms faster (1-2 %), as the new timers cost a little themselves. All pictures are equal to the reference.

| stream | pixel ms per picture, before → now | of that deblocking DMA |
|---|---|---|
| karts 16 Mbit/s | 43.18 → 42.65 | 3.09 → 1.99 |
| synth 16 Mbit/s | 40.17 → 39.35 | 3.07 → 1.70 |
| mandel 16 Mbit/s | 42.02 → 41.31 | 3.11 → 1.77 |
| karts 20 Mbit/s | 44.30 → 43.86 | 3.04 → 1.96 |

**Tiers now:**

| stream | tier 1 paced: late / dropped | tier 1 max | tier 2 max |
|---|---|---|---|
| karts 16 Mbit/s | **0 / 0** | 69.8 pictures/s | |
| synth 16 Mbit/s | **0 / 0** | 75.0 | |
| mandel 16 Mbit/s | **0 / 0** | 72.1 | |
| karts 20 Mbit/s | 109 / 83 | 64.7 | 83.2 |
| synth 20 Mbit/s | **0 / 0** | 70.6 | 87.4 |
| mandel 20 Mbit/s | **0 / 0** | 71.6 | 87.8 |

**Stage A's motion vectors by macroblock kind** (SPU cycles per macroblock):

| kind | cycles per MB | per picture |
|---|---|---|
| P_Skip | 850-1020 | small |
| B_Skip / B_Direct_16x16 | **2800-3000** | up to 3.6 ms (mandel) |
| 16x16, 16x8, 8x16 | 1460-2000 | 1.2-2.3 ms |
| 8x8 | 7400-7700 | 0.5-1.5 ms |

The waits for the colocated motion field are negligible (0.04-0.14 ms per picture).

**Conclusion:** B direct is the most expensive common case. It calls the general neighbour search twice, runs the
prediction through many branches and checks four colocated blocks one by one. A version that computes the
common 16x16 case without calls and branches should gain the most there. After it come the MC plan (3.5-4.6 ms
per picture) and the 16x16 partitions.

### Pixel side, round 2: stage A (version 1.2.1)

Console run on PS3 <PS3-IP>, 6 Nov 2026, 23:21: the same 15 runs as round 1
(`results/pixel/decoder-20261106-232123.log`, table `results/pixel/decoder-runs-console-1.2.1.md`).

**What changed in `common/recon.c`:**
- **B_Skip / B_Direct_16x16 with spatial direct** (`direct16`): the neighbours of both lists read once
  (`nbr16`, no calls), the references as an unsigned minimum, the prediction (`pred16`), and colZeroFlag of the
  four colocated blocks with selects (`rsel`: an inline `selb` on the SPU) instead of branches. The rare case of
  motion differing per 8x8 block still goes through `direct_spatial`.
- **P_Skip and the 16x16 prediction** use the same path.
- **MC plan:** the reference block clamps use selects, and the reference-progress check calls `wait_ref` only
  when the reference may still be behind.

**Result: the pixel side is 1.2-1.9 ms per picture faster (3.5-4.7 %)**, every picture equal to the reference.

| run (full speed) | pixel ms per picture | stage A | pictures/s, round 1 → 2 |
|---|---|---|---|
| karts 16 Mbit/s, tier 1 | 42.65 → 41.18 | 13.2 → 11.1 | 69.8 → 71.6 |
| synth 16 Mbit/s, tier 1 | 39.35 → 37.90 | 10.9 → 9.1 | 75.0 → 77.9 |
| mandel 16 Mbit/s, tier 1 | 41.31 → 39.37 | 12.7 → 10.1 | 72.1 → 75.6 |
| karts 20 Mbit/s, tier 1 | 43.86 → 42.36 | 13.8 → 11.7 | 64.7 → 65.6 |
| synth 20 Mbit/s, tier 1 | 41.44 → 40.00 | 11.4 → 9.7 | 70.6 → 72.9 |
| mandel 20 Mbit/s, tier 1 | 41.62 → 39.70 | 12.7 → 10.2 | 71.6 → 75.0 |
| karts 20 Mbit/s, tier 2 | 47.18 → 46.38 | 13.9 → 11.7 | 83.2 → 84.6 |
| synth 20 Mbit/s, tier 2 | 44.62 → 43.44 | 11.4 → 9.7 | 87.4 → 89.7 |
| mandel 20 Mbit/s, tier 2 | 44.50 → 42.68 | 12.8 → 10.2 | 87.8 → 91.6 |

**Motion vector cycles per macroblock:**
- **P_Skip:** 850-1020 → 453, halved.
- **B direct:** 2800-3000 → 1725-1850, about a third less.
- **16x16, 16x8, 8x16:** 1460-2000 → 1025-1730.
- **8x8:** about 7500, unchanged; not touched yet.

**Tier 1, paced:**
- All three 16 Mbit/s streams still hold, now with 19-30 % headroom (71.6-77.9 pictures/s).
- At 20 Mbit/s synth and mandel hold. karts misses 104 pictures; the pixel side is about 10 % short there.

Since the pixel work began (1.1.1 → 1.2.1) the pixel side is 4.6-6.3 % faster. What is left: MC 8.3-9.7 ms, the
deblocking filter 3.0-4.8 ms, the MC plan 3.1-3.9 ms, strengths 2.5 ms, residual 3.4-3.9 ms, and the 8x8
macroblocks up to 1.5 ms.

### The building block (version 1.3.0)

The decoder is now a building block. An app feeds it access units and takes the pictures out
(`ps3/source/tee_decoder.h`, guide: `TEE-DECODER-INTEGRATION.md`, German: `baustein/ERKLAERUNG.md`).

**The core (`decoder.c`) is fed instead of reading a whole stream:**
- **Input:**
  - `dec_feed` copies an access unit with its time stamp into an input ring (8 MB by default); a full ring
    returns 0.
  - The decoder thread parses one access unit at a time: Annex B, or NAL units with 1-, 2- or 4-byte lengths
    (MP4, MKV).
  - `dec_feed_end` ends the stream.
- **Picture buffers:**
  - They are laid out at a run's first slice, from its SPS, for any size up to the maximum the block was made for.
  - The same layout as the last run is kept, so the memory is not cleared again.
- **Start mid-stream:**
  - A run starts at its first IDR or I picture; the access units before it are dropped, also when their
    parameter sets are not known yet.
  - A missing reference after an open GOP is replaced by the nearest one.
- **Per-picture state:**
  - Done flags, buffers and time stamps live in rings of 256.
  - The statistics live in a ring of their own size.
  - A reference's progress is now judged by its buffer, not its picture number.
- **Output:** every output entry carries its access unit's time stamp.
- **Stopping:** `dec_stop` drops what was fed and not decoded. The SPS and PPS are kept, so after a seek an MP4
  needs no second avcC.

**The interface (`tee_decoder.c`):**
- **Calls:** `tdec_open` (tier 1 or 2), `tdec_feed`, `tdec_feed_avcc_config`, `tdec_end_of_stream`,
  `tdec_get_picture` / `tdec_release_picture`, `tdec_copy_i420`, `tdec_flush` (seek), `tdec_close`, and
  `tdec_next_au` (Annex B splitter).
- **Pictures:** they are handed out in display order, with plane pointers, strides, the visible size, pts, and
  offsets into the picture memory block (for the RSX).
- **C++:** the header has `extern "C"`.

**Two platforms:**
- `plat_ps3.c` (PSL1GHT).
- `plat_cell.c` (Sony's Cell SDK, as TEE Vanced uses). It compiles and links with the SDK 4.75's ppu-lv2-gcc
  4.1.1, also from C++, but has not run on the console yet.
- The SPU programs come as C arrays (`ps3/tools/bin2c.py` → `td_spu_images.c`), so an app needs no SPU
  toolchain and gets exactly the measured code.

**The module folder:**
- `tools/make_baustein.sh` assembles `baustein/source/tee_decoder/`:
  - Every file is renamed to `td_*`.
  - Every internal global symbol is renamed to `tdec__*` through `td_names.h`, made from ppu-nm.
  - The folder is compiled on its own with `-Wall`, and the script checks that only `tdec_*` is global.
- `baustein/install.sh` copies it into an app.

**Checked:**
- **Mac** (`mac/tdec_sim`, now through the interface; `mac/tdec_sim_baustein`: the module folder as apps get it,
  renamed symbols and all):
  - Every picture's copy is hashed against the ffmpeg-checked references, the time stamps are checked, and so
    is the output order.
  - All 900 pictures of karts 20M equal, fed MP4-like (avcC + 4-byte lengths), and fed Annex B at tier 2 with a
    2 MB input ring and a feeder that pauses at random.
  - Seeks forward and back (`-F`) and starts mid-stream (`-k`): equal from the first IDR / I picture on.
  - The lean memory setting (10 picture buffers, 16 MB records, 4 MB input; 66 MB instead of 112 MB):
    karts 16M complete and equal.
- **RPCS3** (`ps3/tools/rpcs3_baustein.cfg`):
  - Tier 1 and tier 2, each 150 pictures equal.
  - The CABAC benchmark beside the module: equal.
  - A paced run: 150 shown, 0 late, 0 dropped.
  - Every time stamp right.
- **Console** (PS3 <PS3-IP>, 7 Nov 2026, 01:01; `ps3/tools/decoder_baustein.cfg`: the runs of 1.2.1 plus
  tier 2 paced at 20 Mbit/s; `results/baustein/decoder-20261107-010122.log`, table
  `results/baustein/decoder-runs-console-1.3.0.md`):
  - All 18 runs, 12 600 pictures, equal to the reference. No time stamp was wrong.
  - Every access unit was fed. The feeder ran ahead and often waited for room, as it should.
  - **Speed as in 1.2.1** (within 1 %): tier 1 at full speed 71.4 / 77.6 / 75.3 pictures/s at 16 Mbit/s
    (karts / synth / mandel), 65.5 / 72.6 / 74.8 at 20 Mbit/s; tier 2 at 20 Mbit/s 85.1 / 89.4 / 90.9.
  - **Paced, picture by picture from the log:** in every paced run without late or dropped pictures, every
    picture was shown exactly at its vertical blank.
  - **New:** tier 2 holds 60 Hz at 20 Mbit/s on all three streams.
  - Tier 1 still misses karts at 20 Mbit/s: 103 late, 82 dropped, at 3.2-6.4 s of the clip.
  - The full-speed runs look uneven on screen by design: they show the newest picture at each vertical blank.

## The stream

| | |
|---|---|
| source | YouTube format 299 (DASH), 2 minutes from 4:00, converted to Annex B (`-c:v copy -bsf:v h264_mp4toannexb`) |
| pictures | 7393: 3209 P, 4154 B, 30 I (IDR every 250) |
| syntax | 1 slice per picture, CABAC, 8x8 transform, P with 3 references, B with 1+1, spatial direct, no weighted prediction, no B pyramid (B pictures are not references), deblocking on, 1088 lines coded and cropped to 1080, max_num_reorder_frames 1 |
| slice data per picture | P 10.7 KB (max 55 KB), B 4.0 KB (max 12 KB), I 125 KB (max 228 KB) |
| CABAC records per picture | P 0.71 MB (max 1.8), B 0.64 MB (max 1.1), I 2.4 MB (max 3.2); 24 pictures in a row at most 22.9 MB (`mac/stream_stats`) |

The pixel side had never run on this stream. On the Mac (`mac/pixel_tool`) every one of the 7393 pictures
is byte-identical to ffmpeg (`results/pixel_yt299.txt`).

## How the work is split

```
 HDD -> PPU decoder thread -----------------------------------------------------------------------
        parse NAL units, SPS/PPS/slice header       picture buffers (DPB) with holds, ref lists,
        slice data -> RBSP ring (4 MB)              output order (POC, max_num_reorder_frames)
              |                                              |
              v                                              v
        CABAC SPE (1, or 2)                        pixel SPEs (1..5), one picture each,
        one picture per job                        several pictures at once (frame threading)
        records -> records ring (32 MB) ---------> records in by DMA, references by DMA lists
        up to 24 pictures ahead                    after the progress of the reference rows
                                                   per MB row: deblock, borders, progress word
                                                             |
                                                             v
        PPU hash thread (check) <------------ decoded pictures, output order ------> main thread:
        FNV hash per picture vs. the Mac's                                          RSX draws the YUV
        ffmpeg-checked reference                                                    planes, 60 Hz flips
```

### CABAC: one SPE runs ahead

CABAC is serial inside a slice, and this stream has one slice per picture, so a picture's CABAC cannot
be split. P and B pictures take a few milliseconds each. An IDR picture is 12-20 times larger and was
estimated at 65-118 ms on one SPE, which is 4-7 picture times. The CABAC SPE therefore works through
the pictures in decode order as far ahead as `lead` (24) pictures. It writes the records (the parser's
int16 output per macroblock) into a power-of-two ring in main memory. A job gets all free room in the
ring. If the records do not fit, the picture is parsed again once enough room is free; with 32 MB this
does not happen in practice. With two CABAC SPEs the ring is split in two halves.

### Pixel side: frame threading, not a wavefront

One SPE needs 30-40 ms for the pixel side of a 1080p picture (TEE Pixel SPU Test). At 60 fps a picture
may take only 16.7 ms, so the work has to be spread over several SPEs. There were two ways to do that:

- **Wavefront inside a picture:** macroblock rows on different SPEs. A row needs the row above it twice:
  for intra prediction and motion vector prediction (the top-right macroblock), and for deblocking (the
  row above must be finished first). The SPEs would have to hand over neighbour data, unfiltered edge
  pixels and deblocking state several times per row.
- **Frame threading (chosen):** each SPE decodes whole pictures, the proven single-picture SPU program
  of TEE Pixel SPU Test, and several pictures are in flight at once. A picture depends on other pictures
  only through its references. So each SPE publishes its picture's progress row by row, and a job waits
  only for the reference rows it actually reads.

Frame threading needs no exchange inside a picture and keeps the per-macroblock pipeline of the pixel
test as it was. Motion vectors may point up to 512 lines away, but most move a few pixels. The wait
therefore follows the real vectors, not the worst case: a picture can start while its reference is still
being decoded and simply trails it by a few rows. P pictures form a chain (each one is the reference of
the next), and they still overlap in this way. B pictures are not references here and run in between.

The SPU program per picture (`ps3/spu_pixel/source/main.c`):

1. **Pass 1 of a macroblock row:** stage A of macroblock n+1 runs before stage B of macroblock n. Stage
   A walks the record, works out the motion vectors and fills the DMA list of the reference blocks. Stage B
   does motion compensation, residual, intra, store and the deblocking strengths. This is unchanged from
   the pixel test.
2. **The row's end:**
   - **Deblocking:** the row is deblocked at once, in place in main memory. It goes in chunks of 24
     macroblocks with the 4 luma and 2 chroma lines above, plus one luma and two chroma macroblocks of
     overlap on the left, because the left edge changes them.
   - **Borders:** for a reference picture, the left and right borders of the lines that just became
     final are filled. The top border comes after row 0, the bottom border after the last row.
   - **Progress word:** a 16-byte line per picture says that luma lines [0, P) are final. That is
     P = 16 r + 13 after row r, because row r+1's top edge still changes 3 lines, and DONE at the end.
     Chroma line c is final once 2c + 1 < P.
3. **Reference waits:** before a reference block is fetched, the SPE compares the block's lowest line with
   the reference's progress. That is the luma rows with the 6-tap margin and the chroma rows, clamped into
   the border like the fetch itself. If the progress is too low, the SPE reads the progress word again
   about every microsecond. B pictures wait the same way for the colocated motion field of
   RefPicList1[0], row by row. The waiting is measured on its own (`refwait`) and kept out of the other
   parts.

Changes to the pixel test's SPU program:
- the plain C kernels and the self-test are gone, which shrank the code from 116 KB to 75 KB;
- the row-end work above is new;
- the deblocking strengths of the current row stay in the local store;
- the records come from the ring, wrapping at its end.

Local store use: 216 KB of 256 KB (CABAC SPE 127 KB).

### Picture buffers and output order

The PPU's decoder thread does all the bookkeeping, so none of it needs a lock (`ps3/source/decoder.c`):

- **Holds:** a picture buffer is held by:
  - its own decoding;
  - every pixel job in flight that refers to it;
  - the display, until the display thread gives it back;
  - the check, until the picture is hashed.
  It is reused once it has no hold and is no reference.
- **Reference marking** (sliding window, MMCO) runs when the pixel job is issued, because it depends only
  on the slice header. The next picture's lists are therefore right even while this one is still being
  decoded.
- **Output order:** pictures leave by POC once more than `max_num_reorder_frames` (from the VUI, 1 here)
  are waiting. An IDR picture flushes the rest.

### Display without an SPE

The decoder's picture buffers are one block in main memory, mapped for the RSX (`gcmMapMainMemory`). For
every picture the RSX draws one screen quad:

- **Textures:** Y, Cb and Cr are three 8-bit linear textures read straight from the decoder's buffer.
  Each texture starts at the left border, so its offset is 128-byte aligned, and the luma texture is twice
  as wide as the chroma ones, so one coordinate serves all three.
- **Colour:** a fragment program converts with BT.709, limited range.
- **Flip:** the picture is flipped at the next vertical blank.

The shaders are written in NV40 assembly (`ps3/shaders/`) and assembled with `cgcomp -a`, which needs no
Cg library. That assembler drops constants (and `ATTRIB`/`OUTPUT` aliases and named temporaries), so the
two constant vectors of the colour matrix come in as texture coordinates 1 and 2, the same at all four
corners. `tools/fpdecode.py` decodes a `.fpo` to check what the assembler made of it.

**Paced runs:** output picture k is due at vertical blank v0 + k (a fixed timeline). After each vertical
blank the main thread shows the newest decoded picture that is due, waiting up to 11 ms for it. The counts:
- **late:** a picture shown after its blank;
- **dropped:** a picture never shown because a newer one was already due;
- **blanks without the due picture:** the last picture stayed on screen.

**Full-speed runs:** the display shows the newest decoded picture at every blank and gives everything else
back at once. The decoder never waits for the display, so these runs measure its throughput.

### Check

A PPU thread hashes every decoded picture: FNV-1a over the cropped planes as big-endian words in 4 lanes
(`common/pichash.h`). It compares the hash with `streams_ref/yt299.dref`. `mac/pixel_tool -d` writes that
file while it compares every picture with ffmpeg. The check runs alongside the decoding and holds a
picture buffer until its picture is hashed.

## The log

`/dev_hdd0/tmp/teedecoder/decoder-*.log`. Every run writes the following.

**Per picture**, in decode order:
- type, output index, POC, slice and record bytes;
- CABAC: SPE, time, DMA waits, tries;
- pixel: SPE, time, row-end time, progress polls, and the parts stage A, MC, DMA wait, intra, residual,
  store, strengths, deblocking, border, records, reference wait and row DMA;
- when it was parsed, CABAC'd and decoded;
- display: due and shown vertical blank, -1 = dropped;
- the check result.

**Per run:**
- the decoder's pictures per second;
- shown, late and dropped pictures and blanks without a picture;
- the check;
- per SPE: jobs, how busy it was over the run, and the share of that spent waiting;
- CABAC and pixel times by picture type, with the averages of the parts.

`tools/analyze_log.py` turns a log into tables.

## Verification before the console

- **Mac, pixel side** (`mac/pixel_tool`): 7393/7393 pictures equal to ffmpeg.
- **Mac, decoder core with simulated SPEs** (`mac/tdec_sim`, `results/sim_*.txt`):
  - Set-up: the PPU's decoder core with every SPE as a forked process on shared memory. The pixel SPEs run
    the real SPU program with plain C kernels; DMA is memcpy with the MFC's rules checked.
  - The full stream with 1+3, 1+2 and 2+4 SPEs: every picture bit-exact, output order right.
  - Also under random DMA delays (`STUB_JITTER=1`), with the fewest picture buffers, with a 4 MB records
    ring (records that did not fit were parsed again) and with lead 1.
- **RPCS3** (`tools/rpcs3_run.sh`, `results/rpcs3_checks.txt`):
  - 4700 pictures through the PS3 build: 1+3 and 2+4 at full speed and 1+2 paced. All equal to the
    reference; the paced run had 0 late and 0 dropped.
  - A screen snapshot of the RSX output against ffmpeg's BT.709 RGB: 41 dB, mean difference about 1 level
    (`results/rpcs3_snapshot_out100.png`).
  - Two RSX FIFO breaks found and fixed on the way (see below). RPCS3's times say nothing about the
    console.
- **Before the stress test:**
  - The 9 test streams on the Mac: `mac/pixel_tool` is equal to ffmpeg on every picture
    (`results/stress/pixel_*.txt`), and `mac/tdec_sim` with 1+3 and 2+3 is bit-exact on all of them
    (`results/stress/sim_stress.txt`).
  - RPCS3 with 1.0.2: 2 streams per start, 450 pictures equal to the reference
    (`results/stress/rpcs3_stress_check.md`).

## Layout

| Path | What |
|---|---|
| `common/` | parser, slice headers (with the VUI now), DPB (hold counts, reset), reconstruction, check hash |
| `ps3/source/tee_decoder.h/.c` | the building block's interface (1.3.0) |
| `ps3/source/decoder.c` | the decoder core: input ring, parsing, CABAC and pixel jobs, buffers, output order, check thread (portable) |
| `ps3/source/plat_ps3.c` | SPU threads, event queue, wake-up port, PPU threads (`plat.h`), PSL1GHT |
| `ps3/source/plat_cell.c` | the same with Sony's Cell SDK (not built into the test app) |
| `baustein/` | the module as apps get it (`tools/make_baustein.sh`), `install.sh`, `ERKLAERUNG.md`, the RSX shaders |
| `TEE-DECODER-INTEGRATION.md` | how to build the module into an app |
| `ps3/source/gfx.c` | RSX: display set-up, text mode, the YUV quad, the command buffer, snapshots |
| `ps3/source/main.c` | the test app and reference integration: config, a feeding thread per run, the 60 Hz display loop, the log |
| `ps3/spu_cabac/`, `ps3/spu_pixel/` | the SPU programs |
| `ps3/shaders/` | the vertex and fragment program (NV40 assembly) |
| `mac/` | `pixel_tool` (reference), `stream_stats`, `tdec_sim` (the interface and the core with simulated SPEs), `tdec_sim_baustein` (the same on the module folder) |
| `tools/` | `rpcs3_run.sh`, `analyze_log.py`, `analyze_stress.py`, `analyze_bench.py`, `spu_loops.py` (SPU loop timing model), `spu_asm.sh`, `snapshot_check.py`, `fpdecode.py` |
| `ps3/spu_cabac/v0/` | the frozen CABAC parser of 1.0.2 (benchmark baseline) |
| `ps3/source/bench.c` | the CABAC benchmark run type |
| `streams_ref/*.dref` | the check hashes (decode order): `yt299` and the 9 stress-test streams |

## Running

```bash
make -C mac
mac/pixel_tool -q -r streams_ref/yt299.pref -d streams_ref/yt299.dref yt299.264   # reference, against ffmpeg
mac/tdec_sim -c 1 -p 3 yt299.264 streams_ref/yt299.dref                          # simulated SPEs
ps3/build.sh                                                                     # tee-decoder.pkg (~/ps3dev)
tools/rpcs3_run.sh yt299.264 streams_ref/yt299.dref ps3/tools/rpcs3.cfg           # RPCS3
ps3/tools/upload.sh <ps3-ip> yt299.264 streams_ref/yt299.dref ps3/tools/decoder.cfg
# TEE installs /dev_hdd0/packages/TEE-Decoder-Test.pkg and starts it (never through webMAN's install)
ps3/tools/fetch_log.sh <ps3-ip>
python3 -I tools/analyze_log.py results/decoder-*.log
```

The stress test (streams from `../TEE-CABAC-SPU-TEST/streams`):

```bash
S=../TEE-CABAC-SPU-TEST/streams
ps3/tools/upload.sh <ps3-ip> $S/karts_8M.264 streams_ref/karts_8M.dref ps3/tools/decoder_stress.cfg \
    --extra $S/synth_8M.264 --extra streams_ref/synth_8M.dref ...   # every other stream and its .dref
python3 -I tools/analyze_stress.py results/stress/decoder-*.log
```

`decoder.cfg` lists the streams and runs:
- `stream <file> [reference]` applies to the runs after it. The reference defaults to `<name>.dref`.
- `run <name> cabac <n> pixel <n> pace <0|1> check <0|1> [pictures <n>]`.

The app never asks for more than 6 SPEs; asking for 7 froze the console. Other settings: picture buffers
(`slots`), records ring (`ring_mb`), CABAC lead, display preroll, and a screen snapshot in the last run.
Configs in `ps3/tools/`:
- `decoder.cfg`: the full measurement, 8 runs, about 11 minutes.
- `decoder_display.cfg`: a 45-second check of the display, 30 s of video and then a snapshot.
- `decoder_stress.cfg`: the stress test, 9 streams and 30 runs, about 6 minutes.
- `decoder_cabacbench.cfg`: the CABAC benchmark (`bench <name> [pictures <n>]` lines) on 11 streams plus
  tier-1 decoder runs at 20 Mbit/s, about 4 minutes.
- `decoder_cabacbench2.cfg`: round 2 with the 16 Mbit/s streams, about 6 minutes. A run line may end with
  `lead <n>` (the CABAC lead for that run). It needs `<name>.cref` files next to the streams: copies of
  `streams_ref/cabac/<name>.ref`.

## Pitfalls found

- **`cgcomp -a`:** it does not need the Cg library, but it silently drops `PARAM` constants,
  `ATTRIB`/`OUTPUT` aliases and named temporaries. Write the form cgc's fp40/vp40 profiles print:
  `R0..`, plain `vertex.*`, `result.*`, `fragment.*`.
- **RSX command buffer:** the rewind of TEE PS3 Live (back to the first segment at half the buffer) broke
  the FIFO in RPCS3 once real draw commands were in the buffer. The first break came at a rewind with a
  draw still unflushed. The second came at a libgcm segment switch after a rewind, where the RSX ran into
  the middle of a vertex's data. The buffer is now 16 MB, used straight through: `context->end` is the
  buffer's end, so libgcm's segment callback never runs. The only rewind happens with the RSX idle, and
  that is between runs. A video frame costs about 1.2 KB of commands; 16 MB hold a whole run.
- **RSX state every frame:** with the texture control, filter and wrap state and the shader loads set
  only once per run, only a run's first picture was right. Every picture after it came out as a uniform
  green on the console, and in RPCS3 alike: the textures read as zeros, and Y = Cb = Cr = 0 gives
  RGB (0, 77, 0). The RPCS3 snapshot had been taken before that change. Now everything is set for every
  frame, and a snapshot after 300 pictures matches ffmpeg (40.9 dB).
- **Config lines one at a time:** `sscanf(line, "stream %63s %63s", ...)` on the whole config text read the
  first word of the next line as the reference's name, because `%s` and `%d` skip newlines. Every line is
  now copied into its own buffer first (1.0.2).
- **spu-gcc and scalar code:** `spu_promote` / `spu_extract` around `spu_sel` made spu-gcc 9.5 copy values
  between registers (`ori`), costing even-pipe slots; inline `selb` avoids that. But spu-gcc does not know the
  latency of inline assembly, so rotates stay intrinsics. The SPU issues in order: a quickly modelled loop
  (`tools/spu_loops.py`) shows where the schedule stalls.
- **The folder name has a space,** and PSL1GHT's makefiles break on such paths: `ps3/build.sh` mirrors
  the sources into `~/Library/Caches/tee-decoder-build` and builds there.
