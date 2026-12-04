# TEE HEVC - results

Every measured result of the HEVC project with the log or table it comes from. Console numbers are from TEE's PS3 at
the original clock (GPU 500 / VRAM 650 MHz), SPEs alone (no RSX), unless a row says otherwise. Logs and tables are in
`hevc/results/` (kept locally on the build machine, not in git); the plan's records are `.unlazy/hevc/status.log` and
`.unlazy/hevc/gates/*.md`. Times are the console's local time (CET; the status log's ISO times are UTC).

**Adding a run** (no speed round runs at the time of writing; entropy round 4, leaf 1.3.6, waits for its driver review):

- a console module run: `node hevc/tools/analyze_module.mjs exact LOG` (bit-exact) and `... table LOG` (per target:
  "pictures/s lowest" and "mean") -> one row in sections 2 and 4 (PACED: section 5);
  `node .unlazy/hevc/tools/module_gain.mjs BASE NEW 0 --timed-only --programs-may-differ` -> one row in section 3;
- a stage-1 or stage-2 run: `node hevc/tools/analyze_stage1.mjs table LOG` / `analyze_stage2.mjs pixeltable LOG`
  -> one row in section 7 or 8;
- an emulator round: `node .unlazy/hevc/tools/entropy_gain.mjs` / `pixel_gain.mjs` -> one column in section 9.

## 1. Current state (2 Dec 2026, 11:28 - 12:13)

tee_hevc **0.2.3** = 0.2.2 (the swinging SPE: ARCHITECTURE.md, section 9) with entropy round 4: entropy program
`b01f841298bdb2bc` (leaf 1.3.6), pixel program `52213ae57d3139c2` (the structural round, leaf 1.4.4) - the programs the
driver recorded for these runs (status log, revision 14: snapshot v136), and the hashes of the SPU programs built there
and in this tree (`hevc/ps3/spu_entropy/build/`, `spu_pixel/build/`, hashed as `.unlazy/hevc/tools/pixel_gain.mjs`
hashes them). The version string is in `hevc/ps3/source/tee_hevc.h`; `make_baustein.sh` packs the two programs into the
building block folder. The test app of the four runs was built on 2 Dec at 10:05:13 (their first log line); the
console's EBOOT.BIN had the SHA-256 `4e5f64ff615b206b...` (backed up before each next deploy:
`hevc/results/ps3-eboot-backups/EBOOT-20261202-113355.BIN`, `-113647.BIN`, `-114135.BIN`). Module test, 1 entropy + 5
pixel SPEs at the start with the split following the load, set up for 3840 x 2160 with 12 picture buffers, the first
300 pictures of every stream.

- timed (M24): `hevc/results/ps3-hevc-20261202-113407.log` (= `ps3-hevc-136-timed.log`; `MODULE DONE streams=54
  pictures=8262 mismatches=0`, `TEEHEVC RUN END: OK`);
- paced (M25; a display thread at the stream's frame rate, 500 ms start buffer, at most 3 pictures held):
  `hevc/results/ps3-hevc-20261202-113700.log` (= `ps3-hevc-136-paced.log`);
- exact (M26; every stream whole, `NOTIMED`): `hevc/results/ps3-hevc-20261202-114147.log` (= `ps3-hevc-136-exact.log`;
  11:41:47 - 12:13:42; `MODULE DONE streams=54 pictures=13222 mismatches=0`, `TEEHEVC RUN END: OK`).

| target | rate | pictures/s, slowest stream (mean) | holds | paced: late pictures (longest, ms) |
|---|---|---:|---|---|
| 1080p60 | 8 Mbit/s | 127.5 (133.3) | yes | 0 of 596 |
| 1080p60 | 20 Mbit/s | 87.3 (99.4) | yes | 0 of 1434 |
| 1440p30 | 10 Mbit/s | 82.2 (83.4) | yes | 0 of 538 |
| 1440p30 | 25 Mbit/s | 58.2 (59.0) | yes | 0 of 538 |
| 1440p60 | 15 Mbit/s | 85.5 (92.1) | yes | 0 of 596 |
| 1440p60 | 35 Mbit/s | 65.1 (70.7) | yes | 0 of 596 |
| 4K30 | 20 Mbit/s | 38.9 (49.8) | yes | 0 of 894 |
| 4K30 | 50 Mbit/s | 27.1 (35.3) | no | 300 of 1194 (614.4): forest_4k30_50M 242, london_4k30_50M_slower 42, fireworks_4k30_50M 16, london_4k30_50M 0 |
| 4K60 | 30 Mbit/s | 40.0 | no | 282 of 298 (2057.1) |
| 4K60 | 50 Mbit/s | 33.8 | no | 284 of 298 (3381.6) |

"holds": every stream of the target reaches the target's rate in the timed pass (`analyze_module.mjs table`). The
plan's real-time bar (leaf 1.5.4, G1: 1080p60 20M >= 60, 1440p30 25M >= 30, 1440p60 15M >= 60, 4K30 20M and 50M >= 30,
4K60 30M >= 55) is met by 4 of its 6 rows in this timed run (not by 4K30 50M, slowest stream forest_4k30_50M 27.1, and
not by 4K60 30M, 40.0); its check script `analyze_realtime.mjs` is not written yet.

- Against M20 (0.2.2, 09:03) the 24 real streams are **4.8 %** faster on average (elden_1440p30_10M +0.3 % to
  london_4k30_50M_slower +10.0 %), the six streams whose entropy side saturates at 1 + 5 **6.3 %**; against M13 (0.2.1,
  03:05) **28.0 %** (section 3). Played at the frame rate, the 4K30 50M streams had 300 late pictures instead of 376
  (M21), london_4k30_50M none.
- The entropy side is still the busier one on the 4K streams at 50 Mbit/s: in M24 their entropy SPE was busy 86 - 98 %
  of the wall time (`busy=`, the first value). 10 of the 24 real streams got a swinging SPE, 6 kept it; on
  forest_4k30_50M, the slowest 4K30 50M stream, the trial was undone this time (the entropy work 1.05 -> 1.02 SPEs),
  and it ran at 27.1 pictures a second, 26.1 in M20 with its swinging SPE kept (section 6).

**Bit-exact on the console** with exactly this build (M26, every stream whole): `MODULE BITEXACT 54/54 (13222
pictures, ps3-hevc-136-exact.log)` (`node hevc/tools/analyze_module.mjs exact`; the same on
`ps3-hevc-20261202-114147.log`). The entropy program was exact alone as well: stage 1 with round 4 (M23, `STAGE1
RECORDS EQUAL 13222/13222`, `ps3-hevc-136-stage1.log`); the pixel program 1.4.4 is the one of 0.2.2 (stage 2: `STAGE2
PIXELS EQUAL 4126/4126`, `ps3-hevc-20261202-080040.log`).

## 2. Module test runs (tee_hevc on all six SPEs)

| run | log (`hevc/results/`) | tee_hevc | entropy program | pixel program | set-up | passes | exact |
|---|---|---|---|---|---|---|---|
| M1 | `ps3-hevc-20261201-212423.log` (1 Dec 21:24) | 0.1.0 | round 1 (`5eab656dfd565204`) | 1.4.1 (`27ef35dd96175868`) | 2 + 4 fixed, whole pictures | timed + exact, whole streams | 53 / 54: f23_refs refused (10 buffers in the 4K set-up; table `module-ps3-hevc-20261201-212423.md`) |
| M2 | `ps3-hevc-20261201-221859.log` (22:18) | 0.1.0 | round 2 (a) | 1.4.1 | 2 + 4 fixed | timed, 300 pictures | - (f23_refs refused) |
| M3 | `ps3-hevc-20261201-222643.log` (22:26) | 0.1.0 | round 2 (a) | 1.4.1 | 1 + 5 fixed | timed, 300 | - (f23_refs refused) |
| M4 | `ps3-hevc-20261201-223246.log` (22:32) | 0.1.0 | round 2 (a) | 1.4.1 | 1 + 5 fixed, CTB-row bands | timed, 300 | - (f23_refs refused) |
| M5 | `ps3-hevc-20261201-223919.log` (22:39) | 0.1.0 | round 2 (a) | 1.4.1 | 2 + 4 fixed, CTB-row bands | timed, 300 | - (f23_refs refused) |
| M6 | `ps3-hevc-20261201-233404.log` (23:34) | 0.1.0 | round 2 (a) | 1.4.2 (`afef5268918405b1`) | 1 + 5 fixed | timed, 300 | - (f23_refs refused) |
| M7 | `ps3-hevc-20261202-001747.log` (2 Dec 00:17) | 0.2.0 | leaf 1.5.2 (progress lines) (b) | 1.4.2 | 1 + 5, the split following the load | timed, 300 | - |
| M8 | `ps3-hevc-20261202-002149.log` (00:21) | 0.2.0 | `018e254fa616f981` | 1.4.1 (`27ef35dd96175868`) | as M7 | timed + exact, whole streams | **54 / 54** (13,222 pictures) |
| M9 | `ps3-hevc-20261202-021707.log` (02:17) | 0.2.0 | leaf 1.5.2 (progress lines) (b) | 1.4.3 (`755beaa1efcc11ac`) | as M7 | timed, 300 | - |
| M10 | `ps3-hevc-20261202-022226.log` (02:22; = `ps3-hevc-155-timed.log`) | 0.2.1 | `018e254fa616f981` | 1.4.2 (`afef5268918405b1`) | 1 + 5, steady-state split, 12 buffers at 4K | timed, 300 | - |
| M11 | `ps3-hevc-20261202-022616.log` (02:26) | 0.2.1 | as M10 | as M10 | as M10 | PACED, 300 | - |
| M12 | `ps3-hevc-20261202-023124.log` (02:31; = `ps3-hevc-155-exact.log`) | 0.2.1 | as M10 | as M10 | as M10 | exact only (NOTIMED), whole streams | **54 / 54** (13,222 pictures) |
| M13 | `ps3-hevc-20261202-030538.log` (03:05) | 0.2.1 | `018e254fa616f981` | 1.4.3 (`755beaa1efcc11ac`) | as M10 | timed, 300 | - |
| M14 | `ps3-hevc-20261202-030918.log` (03:09) | 0.2.1 | as M13 | as M13 | as M13 | PACED, 300 | - |
| M15 | `ps3-hevc-20261202-062027.log` (06:20) | 0.2.1 | round 3 (`b9423d10ee2306b4`) | 1.4.3 (`755beaa1efcc11ac`) | as M10 | timed, 300 | - |
| M16 | `ps3-hevc-20261202-062348.log` (06:23) | 0.2.1 | as M15 | as M15 | as M10 | PACED, 300 | - |
| M17 | `ps3-hevc-20261202-081317.log` (08:13) | 0.2.1 | round 3 (`b9423d10ee2306b4`) | 1.4.4 (`52213ae57d3139c2`) | as M10 | timed, 300 | - |
| M18 | `ps3-hevc-20261202-081623.log` (08:16) | 0.2.1 | as M17 | as M17 | as M10 | PACED, 300 | - |
| M19 | `ps3-hevc-20261202-082212.log` (08:22; = `ps3-hevc-156-timed.log`) | 0.2.2, first rule (c) | round 3 (`b9423d10ee2306b4`) | 1.4.3 (`755beaa1efcc11ac`) | 1 + 5, steady-state split and a swinging SPE, 12 buffers at 4K | timed, 300 | - |
| M20 | `ps3-hevc-20261202-090304.log` (09:03; = `ps3-hevc-156b-timed.log`) | 0.2.2 | round 3 (`b9423d10ee2306b4`) | 1.4.4 (`52213ae57d3139c2`) | as M19 | timed, 300 | - |
| M21 | `ps3-hevc-20261202-090606.log` (09:06; = `ps3-hevc-156b-paced.log`) | 0.2.2 | as M20 | as M20 | as M19 | PACED, 300 | - |
| M22 | `ps3-hevc-20261202-091056.log` (09:10; = `ps3-hevc-156-exact.log`) | 0.2.2 | as M20 | as M20 | as M19 | exact only (NOTIMED), whole streams | **54 / 54** (13,222 pictures) |
| M23 | `ps3-hevc-20261202-112813.log` (11:28; = `ps3-hevc-136-stage1.log`) | - (stage 1, section 7) | round 4 (`b01f841298bdb2bc`) | - | one entropy SPE | every slice segment, every picture | records 13,222 / 13,222 |
| M24 | `ps3-hevc-20261202-113407.log` (11:34; = `ps3-hevc-136-timed.log`) | 0.2.3 | round 4 (`b01f841298bdb2bc`) | 1.4.4 (`52213ae57d3139c2`) | as M19 | timed, 300 | - |
| M25 | `ps3-hevc-20261202-113700.log` (11:37; = `ps3-hevc-136-paced.log`) | 0.2.3 | as M24 | as M24 | as M19 | PACED, 300 | - |
| M26 | `ps3-hevc-20261202-114147.log` (11:41; = `ps3-hevc-136-exact.log`) | 0.2.3 | as M24 | as M24 | as M19 | exact only (NOTIMED), whole streams | **54 / 54** (13,222 pictures) |

Program hashes: the first 16 hex digits of the SHA-256 of an SPU ELF's loadable segments, as the gates record them
(`.unlazy/hevc/gates/leaf-1.3.3.md`, `leaf-1.4.1.md` .. `leaf-1.4.3.md`, `leaf-1.5.2.md`, `leaf-1.5.5.md`, status
log); the logs carry no hashes. M15 - M22: the status log (revision 11: entropy round 3 `b9423d10ee2306b4` on the
console from 06:13; revision 13: pixel `52213ae57d3139c2` the live program from 08:13); M23 - M26: revision 14
(snapshot v136: entropy round 4 `b01f841298bdb2bc`, pixel `52213ae57d3139c2`); the same hashes come out of
`.unlazy/hevc/baselines/entropy-1.3.5/spu_entropy-1.3.5.elf` (round 3), `hevc/ps3/spu_entropy/build/` and
`spu_pixel/build/` (round 4 and 1.4.4, built in this tree as in the snapshot) and the 0.2.2 building block's
`thevc_spu_images.c`, hashed as `pixel_gain.mjs` hashes. Which pixel program a run had shows in
its feature streams too: f11_culossless `pixel_ms=26.389` with 1.4.3 (M15, M19), 22.593 / 22.592 with 1.4.4 (M17,
M20). (a) The logs of M2 - M6 name no program; their entropy times per picture are those of the round-2 stage-1 run
(e.g. blizzard_1440p60_15M 10.36 ms against 10.47 ms in `stage1-ps3-hevc-20261201-221025.md`, round 1: 20.19 ms in
M1). (b) The records name only the pixel program; tee_hevc 0.2.0 drives the entropy program with progress lines, which
leaf 1.5.2 made. (c) M19's swinging SPE turned to entropy only when no pixel job at all could go out, and its trials
were judged by all SPEs' use; M20 - M22 have the rule and the verdict of section 9 of ARCHITECTURE.md (the
`tee_hevc split` lines of the two logs differ accordingly). Durations (the logs' last lines): M1 44:56, M8 40:24, M12
32:14 (the exact pass of all 54 streams), M22 31:52, M26 31:54, a 300-picture timed pass 2:25 (M24) to 7:15
(M2), a paced one 4:19 (M25) to 4:41 (M11); M23, stage 1, 5:20.

## 3. Gains between module runs

The mean of the per-stream ratios of the 24 real streams' timed pictures a second (`module_gain.mjs ... --timed-only
--programs-may-differ`, which also prints "MODULE GAIN FAILED" when a stream got more than 5 % slower), with the
lowest and highest stream.

| from -> to | what changed | mean | lowest stream | highest stream |
|---|---|---:|---|---|
| M2 -> M3 | 2 + 4 -> 1 + 5 SPEs | +37.2 % | london_4k30_50M_slower -0.5 % | elden_1080p60_20M_zl +83.9 % |
| M3 -> M4 | 1 + 5: whole pictures -> bands | -5.6 % | elden_1080p60_20M_zl -33.1 % | elden_1080p60_20M_slower +21.6 % |
| M2 -> M5 | 2 + 4: whole pictures -> bands | +8.8 % | london_4k30_50M_slower -11.1 % | blizzard_1440p60_15M +22.1 % |
| M3 -> M6 | pixel 1.4.1 -> 1.4.2 (pixel round 1), 1 + 5 fixed | +49.0 % | costa_4k60_50M +26.4 % | fireworks_4k30_20M +79.2 % |
| M1 -> M8 | 0.1.0 2 + 4 -> 0.2.0 auto, entropy round 1 -> 1.5.2 (same pixel 1.4.1; gate leaf-1.5.2 G11) | **+54.1 %** | london_4k30_50M_slower +33.6 % | elden_1080p60_20M_zl +74.5 % |
| M6 -> M7 | 0.1.0 fixed 1 + 5 -> 0.2.0 auto (pixel 1.4.2) | +11.6 % | costa_1080p60_20M -9.7 % | elden_1080p60_20M_slower +40.8 % |
| M7 -> M9 | pixel 1.4.2 -> 1.4.3 (pixel round 2) under 0.2.0 | +10.6 % | elden_1080p60_20M_slower -6.5 % | costa_1440p30_10M +17.9 % |
| M6 -> M10 | 0.1.0 fixed 1 + 5 -> 0.2.1 (pixel 1.4.2; gate leaf-1.5.5 G8) | **+16.9 %** | elden_1080p60_20M_zl +1.4 % | forest_4k30_50M +48.6 % |
| M10 -> M13 | pixel 1.4.2 -> 1.4.3 under 0.2.1 | +11.6 % | blizzard_1440p60_35M -0.1 % | costa_1440p30_10M +18.0 % |
| M9 -> M13 | 0.2.0 -> 0.2.1 (pixel 1.4.3) | +6.0 % | blizzard_1440p60_35M -1.6 % | costa_4k60_50M +20.9 % |
| M6 -> M13 | 0.1.0 fixed 1 + 5 -> 0.2.1 at 03:05 (pixel 1.4.2 -> 1.4.3) | +30.3 % | blizzard_1440p60_35M +14.4 % | forest_4k30_50M +53.9 % |
| M1 -> M13 | the first module test -> 03:05 (M1: whole streams, M13: 300 pictures) | +171.7 % | costa_1080p60_20M +88.6 % | fireworks_4k30_50M +278.7 % |
| M13 -> M15 | entropy round 2 -> round 3 (leaf 1.3.5) under 0.2.1 (pixel 1.4.3) | +8.5 % | costa_1440p30_10M +1.9 % | blizzard_1440p60_35M +20.3 % |
| M15 -> M17 | pixel 1.4.3 -> 1.4.4 (the structural round) under 0.2.1 | +10.9 % | forest_4k30_50M +0.1 % | fireworks_4k30_50M +17.5 % |
| M15 -> M19 | 0.2.1 -> 0.2.2 with its first rule (same programs: entropy round 3, pixel 1.4.3) | +0.9 % | elden_1080p60_20M_slower -1.3 % | london_4k30_50M +9.3 % |
| M17 -> M20 | 0.2.1 -> 0.2.2 (same programs: entropy round 3, pixel 1.4.4; gate leaf-1.5.6 G8's base and run) | +1.7 % | elden_1080p60_20M -2.3 % | london_4k30_50M +15.8 % |
| M13 -> M20 | 03:05 -> 09:03: entropy round 3, pixel 1.4.4, 0.2.2 | **+22.1 %** | costa_1080p60_8M +17.0 % | forest_4k30_50M +31.0 % |
| M6 -> M20 | 0.1.0 fixed 1 + 5 -> 0.2.2 (pixel 1.4.2 -> 1.4.4, entropy round 2 -> 3) | +59.1 % | elden_1080p60_20M_zl +38.4 % | forest_4k30_50M +101.5 % |
| M1 -> M20 | the first module test -> 09:03 (M1: whole streams, M20: 300 pictures) | **+231.8 %** | costa_1080p60_20M +132.1 % | fireworks_4k30_20M +376.7 % |
| M20 -> M24 | entropy round 3 -> round 4 (leaf 1.3.6): 0.2.2 -> 0.2.3 (pixel 1.4.4) | **+4.8 %** | elden_1440p30_10M +0.3 % | london_4k30_50M_slower +10.0 % |
| M13 -> M24 | 03:05 -> 11:34: entropy rounds 3 and 4, pixel 1.4.4, 0.2.2's swinging SPE | **+28.0 %** | costa_1440p30_10M +19.0 % | london_4k30_50M +39.9 % |
| M6 -> M24 | 0.1.0 fixed 1 + 5 -> 0.2.3 (pixel 1.4.2 -> 1.4.4, entropy round 2 -> 4) | +66.8 % | elden_1080p60_20M_zl +47.8 % | forest_4k30_50M +109.4 % |
| M1 -> M24 | the first module test -> 0.2.3 (M1: whole streams, M24: 300 pictures) | **+247.2 %** | costa_1080p60_20M +150.5 % | fireworks_4k30_50M +400.3 % |

The rows from M13 -> M15 on each printed `MODULE FASTER` (PCT 0: no real stream more than 5 % slower). Gate
leaf-1.5.6 G8 counts only the six streams whose entropy side saturates at 1 + 5 (plan revision 12: the first bar, +2 %
over all 24 real streams, diluted a change that most streams never trigger) - `module_gain.mjs
ps3-hevc-20261202-081317.log ps3-hevc-156b-timed.log 5 --timed-only --only forest_4k30_50M,london_4k30_50M,
london_4k30_50M_slower,elden_1440p30_25M,costa_1440p30_25M,fireworks_4k30_50M --max-slower 3`:

| stream (M17 -> M20) | pictures/s | change |
|---|---|---:|
| forest_4k30_50M | 23.74 -> 26.06 | +9.8 % |
| london_4k30_50M | 28.03 -> 32.46 | +15.8 % |
| london_4k30_50M_slower | 29.58 -> 29.97 | +1.3 % |
| fireworks_4k30_50M | 42.27 -> 43.23 | +2.3 % |
| elden_1440p30_25M | 53.28 -> 55.38 | +3.9 % |
| costa_1440p30_25M | 56.09 -> 57.26 | +2.1 % |
| **mean** | | **+5.9 %** (`MODULE FASTER 5.9 %`) |

No real stream lost more than 3 % (the most: elden_1080p60_20M -2.3 %, its swinging SPE's trial undone). The first
rule (M19 against M15, the same six streams and bars) gave +3.9 % (`MODULE GAIN FAILED: the mean gain is 3.9 %, not at
least 5 %`): london_4k30_50M +9.3 %, but forest_4k30_50M's trial was undone.

Entropy round 4 on the same six streams (M20 -> M24, `--only` the six, PCT 0): +6.3 % (`MODULE FASTER 6.3 %`) -
london_4k30_50M_slower +10.0 %, london_4k30_50M +7.8 %, fireworks_4k30_50M +6.7 %, elden_1440p30_25M +5.1 %,
costa_1440p30_25M +4.3 %, forest_4k30_50M +3.9 %.

## 4. Per target, timed pass

Pictures a second of the slowest stream of the target (mean of its streams in brackets); bold where every stream
holds the target's rate. Streams per cell: 1080p60 8M: costa, elden; 20M: costa, elden + the 3 stress streams;
1440p30: costa, elden; 1440p60: blizzard, elden; 4K30 20M: fireworks, forest, london; 50M: the same + london slower;
4K60: costa.

| run | 1080p60 8M | 1080p60 20M | 1440p30 10M | 1440p30 25M | 1440p60 15M | 1440p60 35M | 4K30 20M | 4K30 50M | 4K60 30M | 4K60 50M |
|---|---|---|---|---|---|---|---|---|---|---|
| M1 | 41.2 (42.3) | 32.0 (33.1) | 23.2 (24.4) | 18.2 (19.1) | 24.2 (25.2) | 19.9 (21.8) | 10.7 (11.6) | 7.6 (9.0) | 12.0 | 10.3 |
| M2 | 41.1 (42.0) | 30.4 (33.3) | 21.4 (23.6) | 18.5 (20.0) | 24.0 (24.6) | 20.8 (21.7) | 10.5 (12.1) | 8.7 (10.3) | 11.2 | 10.3 |
| M3 | 55.6 (56.8) | 34.0 (44.1) | **32.5** (33.8) | 24.8 (26.2) | 34.9 (37.6) | 28.0 (30.7) | 15.2 (18.3) | 9.5 (12.2) | 16.7 | 15.0 |
| M4 | 54.9 (56.6) | 37.4 (42.6) | 29.7 (32.8) | 23.3 (25.7) | 32.9 (34.5) | 26.9 (29.1) | 13.4 (14.9) | 10.5 (11.8) | 14.2 | 11.9 |
| M5 | 46.9 (48.3) | 31.2 (36.6) | 25.2 (27.6) | 19.8 (21.9) | 28.0 (29.4) | 22.9 (24.9) | 11.3 (12.5) | 9.0 (10.2) | 11.9 | 10.1 |
| M6 | **79.2** (83.2) | 49.6 (60.5) | **52.0** (53.3) | **36.3** (37.0) | 54.5 (59.3) | 39.6 (44.5) | 23.6 (31.3) | 12.9 (18.6) | 25.5 | 18.9 |
| M7 | **90.0** (94.3) | 50.2 (67.1) | **59.7** (60.0) | **38.5** (40.0) | **61.1** (65.6) | 46.8 (50.1) | 24.5 (32.5) | 16.5 (21.9) | 25.8 | 21.6 |
| M8 | **62.8** (65.9) | 48.0 (51.2) | **34.6** (36.1) | 28.5 (28.8) | 37.0 (39.8) | 30.7 (34.0) | 15.8 (17.7) | 12.7 (13.9) | 18.2 | 15.7 |
| M9 | **102.3** (108.1) | 58.3 (69.7) | **68.6** (69.8) | **44.8** (44.8) | **71.4** (76.4) | 45.8 (51.6) | 28.0 (36.0) | 19.1 (25.1) | 30.0 | 21.3 |
| M10 | **89.0** (93.4) | **61.9** (70.3) | **59.7** (60.0) | **39.1** (40.5) | **61.0** (65.6) | 46.8 (51.6) | 27.6 (35.4) | 19.2 (23.4) | 28.4 | 23.9 |
| M13 | **103.5** (109.4) | **65.7** (77.0) | **68.5** (69.8) | **44.5** (45.4) | **71.3** (76.4) | 49.7 (53.1) | **32.0** (39.3) | 19.9 (26.1) | 32.2 | 25.8 |
| M15 | **108.5** (113.3) | **75.2** (85.0) | **70.6** (71.5) | **48.4** (49.4) | **73.8** (79.1) | 56.0 (62.0) | **33.3** (42.4) | 23.7 (28.4) | 34.3 | 28.8 |
| M17 | **121.6** (128.6) | **80.8** (93.8) | **81.8** (82.6) | **53.3** (54.7) | **85.3** (91.3) | **60.7** (64.8) | **37.6** (47.4) | 23.7 (30.9) | 39.0 | 31.7 |
| M19 | **108.5** (113.2) | **74.9** (84.6) | **71.3** (72.2) | **50.9** (51.2) | **73.1** (78.8) | 56.5 (62.1) | **33.3** (42.4) | 23.7 (29.5) | 34.3 | 28.6 |
| M20 | **121.1** (129.2) | **80.9** (93.2) | **82.0** (83.1) | **55.4** (56.3) | **84.5** (90.3) | **61.0** (65.6) | **37.8** (48.3) | 26.1 (32.9) | 39.0 | 32.0 |
| M24 | **127.5** (133.3) | **87.3** (99.4) | **82.2** (83.4) | **58.2** (59.0) | **85.5** (92.1) | **65.1** (70.7) | **38.9** (49.8) | 27.1 (35.3) | 40.0 | 33.8 |

(M1 and M8 are whole streams, the rest 300 pictures a stream; M12, M22 and M26 have no timed pass. Tables:
`hevc/results/module-<log name>.md`, for M19 - M21 `module-ps3-hevc-156-timed.md`, `module-ps3-hevc-156b-timed.md`,
`module-ps3-hevc-156b-paced.md`, for M24 / M25 `module-ps3-hevc-136-timed.md`, `module-ps3-hevc-136-paced.md`.) The
slowest 4K30 50M stream is forest_4k30_50M in every run from M13 on: entropy round 3 took it from 19.9 to 23.7 pictures
a second (M15), then neither pixel 1.4.4 (M17) nor 0.2.2's first rule (M19) moved it; 0.2.2's swinging SPE did (26.1,
M20), and entropy round 4 took it to 27.1 (M24) although its swinging SPE's trial was undone there.

## 5. Paced runs

Late pictures (out more than 1 ms after their deadline) of all the target's streams, the longest lateness in ms in
brackets; 0 = every picture on time.

| run | 1080p60 8M | 1080p60 20M | 1440p30 10M | 1440p30 25M | 1440p60 15M | 1440p60 35M | 4K30 20M | 4K30 50M | 4K60 30M | 4K60 50M |
|---|---|---|---|---|---|---|---|---|---|---|
| M11 | 0 | 0 | 0 | 0 | 0 | 236 (996.4) | 237 (493.4) | 930 (4880.7) | 285 (4988.9) | 285 (6848.8) |
| M14 | 0 | 0 | 0 | 0 | 0 | 187 (589.2) | 12 (97.5) | 892 (4350.8) | 284 (3753.6) | 285 (5894.8) |
| M16 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 697 (2122.0) | 283 (3243.2) | 285 (4885.1) |
| M18 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 494 (2142.9) | 282 (2301.4) | 284 (4052.4) |
| M21 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 376 (1924.7) | 282 (2312.5) | 284 (3937.8) |
| M25 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 300 (614.4) | 282 (2057.1) | 284 (3381.6) |

Between M11 and M14 (pixel round 2): forest_4k30_20M went from 223 late pictures to 0, fireworks_4k30_20M from 14 to
12, elden_1440p60_35M from 236 to 187; blizzard_1440p60_35M and london_4k30_20M had none in either. With entropy round 3
(M16) elden_1440p60_35M and fireworks_4k30_20M had none left. The 4K30 50M streams, late pictures per stream:

| run | fireworks_4k30_50M | forest_4k30_50M | london_4k30_50M | london_4k30_50M_slower |
|---|---:|---:|---:|---:|
| M14 (0.2.1, entropy round 2, pixel 1.4.3) | 76 | 280 | 261 | 275 |
| M16 (0.2.1, entropy round 3, pixel 1.4.3) | 63 | 274 | 146 | 214 |
| M18 (0.2.1, entropy round 3, pixel 1.4.4) | 27 | 267 | 120 | 80 |
| M21 (0.2.2, entropy round 3, pixel 1.4.4) | 27 | 267 | 1 | 81 |
| M25 (0.2.3, entropy round 4, pixel 1.4.4) | 16 | 242 | 0 | 42 |

The paced pass decides its splits anew: in M21 forest_4k30_50M's swinging SPE was undone (the entropy work 1.06 ->
1.07 SPEs, under the 3 % a trial needs) and a 2 + 4 trial after it too, while in the timed pass (M20) the swinging SPE
was kept (section 6); in M25 forest_4k30_50M's swinging SPE was undone as well (10 switches, entropy SPEs 1.04 on
average). The paced pass's pictures a second are the display's (start buffer and first picture included), not a
speed. Its "latency" (1.4 - 5.0 s on the real streams of M21 and of M25; 1.5 - 5.0 s in M14) runs from the moment
`thevc_feed` took a piece: the test feeds as fast as the decoder takes the bytes, so it includes the time they wait in
the decoder's input (6 MB in this set-up, the `tee_hevc memory` line); it is not the decoder's own delay.

## 6. The current runs per stream (M24 timed, M25 paced)

| stream | fps | Mbit/s | pictures | pictures/s | entropy ms | pixel ms | split at the end, entropy SPEs on average | swinging SPE | paced late | longest late ms |
|---|---:|---:|---:|---:|---:|---:|---|---|---:|---:|
| costa_1080p60_8M | 59.94 | 7.87 | 298 | 127.5 | 5.4 | 36.3 | 1x5 (EPPPPP), 1.00 | - | 0/298 | 0.0 |
| elden_1080p60_8M | 60.00 | 7.83 | 298 | 139.0 | 4.5 | 33.8 | 1x5 (EPPPPP), 1.00 | - | 0/298 | 0.0 |
| costa_1080p60_20M | 59.94 | 19.61 | 298 | 87.3 | 10.2 | 50.1 | 1x5 (EPPPPP), 1.03 | undone, 8 switches | 0/298 | 0.0 |
| elden_1080p60_20M | 60.00 | 19.65 | 298 | 101.5 | 8.3 | 43.9 | 1x5 (EPPPPP), 1.00 | - | 0/298 | 0.0 |
| elden_1080p60_20M_nowpp | 60.00 | 19.57 | 298 | 101.9 | 8.2 | 43.8 | 1x5 (EPPPPP), 1.00 | - | 0/298 | 0.0 |
| elden_1080p60_20M_slower | 60.00 | 19.40 | 240 | 98.2 | 8.6 | 45.9 | 1x5 (EPPPPP), 1.00 | - | 0/240 | 0.0 |
| elden_1080p60_20M_zl | 60.00 | 19.94 | 300 | 108.3 | 9.6 | 38.6 | 1x5 (EPPPPP), 1.09 | kept, 46 switches | 0/300 | 0.0 |
| costa_1440p30_10M | 29.97 | 9.74 | 298 | 84.5 | 7.7 | 55.4 | 1x5 (EPPPPP), 1.00 | - | 0/298 | 0.0 |
| elden_1440p30_10M | 30.00 | 9.80 | 240 | 82.2 | 9.5 | 57.0 | 1x5 (EPPPPP), 1.00 | - | 0/240 | 0.0 |
| costa_1440p30_25M | 29.97 | 24.27 | 298 | 59.8 | 14.4 | 70.2 | 1x5 (EPPPPP), 1.03 | undone, 10 switches | 0/298 | 0.0 |
| elden_1440p30_25M | 30.00 | 24.25 | 240 | 58.2 | 17.8 | 72.3 | 1x5 (EPPPPP), 1.12 | kept, 30 switches | 0/240 | 0.0 |
| blizzard_1440p60_15M | 59.94 | 14.51 | 298 | 98.8 | 7.7 | 48.2 | 1x5 (EPPPPP), 1.00 | - | 0/298 | 0.0 |
| elden_1440p60_15M | 60.00 | 14.73 | 298 | 85.5 | 7.8 | 54.6 | 1x5 (EPPPPP), 1.00 | - | 0/298 | 0.0 |
| blizzard_1440p60_35M | 59.94 | 34.21 | 298 | 76.4 | 12.4 | 54.2 | 1x5 (EPPPPP), 1.01 | undone, 4 switches | 0/298 | 0.0 |
| elden_1440p60_35M | 60.00 | 33.82 | 298 | 65.1 | 13.4 | 67.6 | 1x5 (EPPPPP), 1.00 | - | 0/298 | 0.0 |
| fireworks_4k30_20M | 29.97 | 20.15 | 298 | 57.1 | 14.5 | 82.1 | 1x5 (EPPPPP), 1.02 | kept, 8 switches | 0/298 | 0.0 |
| forest_4k30_20M | 30.00 | 19.72 | 298 | 38.9 | 20.2 | 119.6 | 1x5 (EPPPPP), 1.00 | - | 0/298 | 0.0 |
| london_4k30_20M | 29.97 | 19.73 | 298 | 53.3 | 16.7 | 89.0 | 1x5 (EPPPPP), 1.00 | - | 0/298 | 0.0 |
| fireworks_4k30_50M | 29.97 | 47.48 | 298 | 46.1 | 23.2 | 96.0 | 1x5 (EPPPPP), 1.15 | kept, 28 switches | 16/298 | 80.0 |
| forest_4k30_50M | 30.00 | 49.35 | 298 | 27.1 | 36.4 | 147.9 | 1x5 (EPPPPP), 1.03 | undone, 10 switches | 242/298 | 614.4 |
| london_4k30_50M | 29.97 | 48.64 | 298 | 35.0 | 31.5 | 115.4 | 1x5 (EPPPPP), 1.18 | kept, 44 switches | 0/298 | 0.0 |
| london_4k30_50M_slower | 29.97 | 48.41 | 300 | 33.0 | 32.8 | 122.5 | 1x5 (EPPPPP), 1.14 | kept, 60 switches | 42/300 | 93.6 |
| costa_4k60_30M | 59.94 | 29.55 | 298 | 40.0 | 18.5 | 112.9 | 1x5 (EPPPPP), 1.00 | - | 282/298 | 2057.1 |
| costa_4k60_50M | 59.94 | 49.02 | 298 | 33.8 | 25.2 | 128.6 | 1x5 (EPPPPP), 1.00 | - | 284/298 | 3381.6 |

Mbit/s: the whole stream's mean (file size at its frame rate). Entropy / pixel ms: the mean SPU time of a picture's
entropy jobs and of its pixel job (with its waits for reference rows). Split: the SPEs' programs at the end of the timed
pass (E entropy, P pixel) and the entropy SPEs on average over the stream (a swinging SPE counts with its entropy time).
Swinging SPE: how its trial ended (`tee_hevc split` lines of M24: kept or undone) and its switches over the whole
stream; no split one SPE away was tried, every stream ended at `EPPPPP`. Paced: M25, which decides its splits anew. The
30 feature streams ran too: 54 MODULE lines in each log, all `status=OK`; none of them got a swinging SPE.

Against M20 (0.2.2, the same pixel program) the entropy ms of the real streams fell 10.2 % (blizzard_1440p60_15M) to
16.6 % (costa_1440p30_25M) a picture in M24, and which streams got a swinging SPE changed with it: 15 in M20, 10 in M24
- blizzard_1440p60_35M, costa_1440p30_25M and forest_4k30_50M had it undone this time, and elden_1080p60_20M,
elden_1080p60_20M_nowpp, elden_1080p60_20M_slower, elden_1440p60_35M and costa_4k60_50M got no trial.

## 7. Stage 1: the entropy side on ONE SPE

Every slice segment as a job for one SPE running `spu_entropy`, every picture's record hash against the Mac model's
(`.rhash`); SPU time per picture from the decrementer (DMA waits inside, PPU work outside). All five runs:
`STAGE1 RECORDS EQUAL 13222/13222 (54 streams)`. Entropy SPEs a target needs = fps x mean ms / 1000 over the pooled
pictures of the target's streams. Cells: ms per picture (mean) / SPEs needed.

| run (table in `hevc/results/`) | program | 1080p60 8M | 1080p60 20M | 1440p30 10M | 1440p30 25M | 1440p60 15M | 1440p60 35M | 4K30 20M | 4K30 50M | 4K60 30M | 4K60 50M |
|---|---|---|---|---|---|---|---|---|---|---|---|
| `stage1-ps3-hevc-20261201-140848.md` (1 Dec 14:08) | leaf 1.3.1 (first) | 28.62 / 1.72 | 44.62 / 2.68 | 54.77 / 1.64 | 88.24 / 2.65 | 50.31 / 3.02 | 72.86 / 4.37 | 119.02 / 3.57 | 178.25 / 5.35 | 105.77 / 6.35 | 130.79 / 7.85 |
| `stage1-ps3-hevc-20261201-163315.md` (16:33) | round 1, `5eab656dfd565204` | 11.94 / 0.72 | 21.10 / 1.27 | 23.42 / 0.70 | 41.53 / 1.25 | 20.64 / 1.24 | 33.38 / 2.00 | 51.00 / 1.53 | 85.46 / 2.56 | 43.00 / 2.58 | 58.16 / 3.49 |
| `stage1-ps3-hevc-20261201-221025.md` (22:10) | round 2, `048d6efda7cda1b1` | 6.06 / 0.36 | 11.53 / 0.69 | 12.43 / 0.37 | 23.75 / 0.71 | 10.66 / 0.64 | 18.26 / 1.10 | 26.44 / 0.79 | 47.70 / 1.43 | 21.82 / 1.31 | 30.80 / 1.85 |
| `stage1-ps3-hevc-20261202-061407.md` (2 Dec 06:14) | round 3, `b9423d10ee2306b4` | 4.98 / 0.30 | 9.39 / 0.56 | 10.08 / 0.30 | 19.14 / 0.57 | 8.74 / 0.52 | 14.82 / 0.89 | 21.52 / 0.65 | 38.29 / 1.15 | 17.92 / 1.08 | 25.18 / 1.51 |
| `stage1-ps3-hevc-136-stage1.md` (11:28, M23) | round 4, `b01f841298bdb2bc` | 4.45 / 0.27 | 8.28 / 0.50 | 8.93 / 0.27 | 16.72 / 0.50 | 7.83 / 0.47 | 13.15 / 0.79 | 19.19 / 0.58 | 33.61 / 1.01 | 15.96 / 0.96 | 22.22 / 1.33 |

- The first program cost about 180 SPU cycles per bin plus about 112,000 cycles of fixed work per 64x64 CTB
  (`.unlazy/hevc/PLAN.md`, revision 4; gate leaf-1.3.3 scope). After round 1 the emulator fit was 65 cycles per bin +
  58,100 per CTB (gate leaf-1.3.4 scope).
- Round 1 made the entropy side 2.1 - 2.5 x faster per target (e.g. 4K60 30M 6.35 -> 2.58 SPEs), round 2 about halved
  it again (4K60 30M 2.58 -> 1.31, 4K30 50M 2.56 -> 1.43, 1080p60 20M 1.27 -> 0.69; gate leaf-1.3.4 G6).
- Round 3 (`ps3-hevc-20261202-061407.log`, 06:14 - 06:19) took 17.8 % (1080p60 8M) to 19.7 % (4K30 50M) off the mean
  ms per picture of every target (computed from the round-2 and round-3 rows), e.g. 4K30 50M 1.43 -> 1.15 entropy SPEs,
  4K60 50M 1.85 -> 1.51; the emulator's -23.3 % (section 9) arrived as -18 to -20 % (gate leaf-1.3.5 G10: "entropy
  SPEs needed -18..20 %"). On average one entropy SPE then carried every target except 4K30 50M (1.15 SPEs;
  forest_4k30_50M alone, 41.26 ms a picture: 1.24) and 4K60 (1.08 at 30 Mbit/s, 1.51 at 50).
- Round 4 (M23: `ps3-hevc-136-stage1.log` = `ps3-hevc-20261202-112813.log`, 11:28 - 11:33, `STAGE1 DONE streams=54
  pictures=13222 mismatches=0`) took 10.4 % (1440p60 15M) to 12.6 % (1440p30 25M) off the mean ms per picture of every
  target, and 10.2 % (blizzard_1440p60_15M) to 12.9 % (london_4k30_50M_slower) on every real stream (the feature
  streams 12.3 - 24.3 %), against -14.6 % in the emulator. On average one entropy SPE now carries every target except
  4K30 50M (1.01 SPEs; forest_4k30_50M alone, 36.33 ms a picture: 1.09) and 4K60 at 50 Mbit/s (1.33).
- The per-stream rows (mean, p99, max, slowest I picture, pictures a second on one SPE) are in the five tables.
- RPCS3: `stage1-rpcs3-stage1-hevc-20261201-153304.md` (3 streams, 156 pictures, equal; RPCS3's times say nothing).

## 8. Stage 2: the pixel side on ONE SPE

Per picture the entropy program on SPE 0, then the pixel program on SPE 1 (one picture at a time), every output
picture's MD5 against the reference; the first 120 pictures of every stream (`LIMIT120`). Cells: pixel ms per picture
(mean) / pixel SPEs a target needs / pixel + entropy SPEs.

| run (table in `hevc/results/`) | pixel program | exact | 1080p60 8M | 1080p60 20M | 1440p30 10M | 1440p30 25M | 1440p60 15M | 1440p60 35M | 4K30 20M | 4K30 50M | 4K60 30M | 4K60 50M |
|---|---|---|---|---|---|---|---|---|---|---|---|---|
| `stage2-ps3-hevc-20261201-185332.md` (1 Dec 18:53) | 1.4.1 before the CTB-16 fix | 3729 / 3777 pictures, 48 / 49 streams: f08_ctu16 wrong on every picture | 62.36 / 3.74 / 4.56 | 75.38 / 4.52 / 5.94 | 114.03 / 3.42 / 4.16 | 135.93 / 4.08 / 5.35 | 101.97 / 6.12 / 7.29 | (c) | 216.69 / 6.50 / 7.65 | (c) | 253.29 / 15.20 / 18.35 | 267.91 / 16.07 / 20.19 |
| `stage2-ps3-hevc-20261201-204240.md` (20:42) | 1.4.1, `27ef35dd96175868` | 4126 / 4126, 54 streams | 62.34 / 3.74 / 4.56 | 75.38 / 4.52 / 5.95 | 114.03 / 3.42 / 4.16 | 135.99 / 4.08 / 5.35 | 101.91 / 6.11 / 7.29 | 117.04 / 7.02 / 8.94 | 216.56 / 6.50 / 7.65 | 255.95 / 7.68 / 9.67 | 253.35 / 15.20 / 18.35 | 268.06 / 16.08 / 20.20 |
| `stage2-ps3-hevc-20261201-231951.md` (23:19) | 1.4.2, `afef5268918405b1` | 4126 / 4126, 54 streams | 39.43 / 2.37 / 2.79 | 49.26 / 2.96 / 3.75 | 64.53 / 1.94 / 2.33 | 80.35 / 2.41 / 3.14 | 59.56 / 3.57 / 4.18 | 69.54 / 4.17 / 5.22 | 111.66 / 3.35 / 3.94 | 133.57 / 4.01 / 5.11 | 143.02 / 8.58 / 10.24 | 154.38 / 9.26 / 11.51 |
| `stage2-ps3-hevc-20261202-020333.md` (2 Dec 02:03) | 1.4.3, `755beaa1efcc11ac` | 4126 / 4126, 54 streams | 32.45 / 1.95 / 2.37 | 41.83 / 2.51 / 3.30 | 53.76 / 1.61 / 2.01 | 68.69 / 2.06 / 2.79 | 49.08 / 2.94 / 3.55 | 59.19 / 3.55 / 4.60 | 92.97 / 2.79 / 3.38 | 115.09 / 3.45 / 4.56 | 117.65 / 7.06 / 8.72 | 128.76 / 7.73 / 9.97 |
| `stage2-ps3-hevc-20261202-080040.md` (08:00) | 1.4.4, `52213ae57d3139c2` (d) | 4126 / 4126, 54 streams | 27.04 / 1.62 / 1.97 | 33.95 / 2.04 / 2.68 | 44.48 / 1.33 / 1.65 | 55.91 / 1.68 / 2.26 | 41.09 / 2.47 / 2.96 | 48.50 / 2.91 / 3.76 | 76.26 / 2.29 / 2.77 | 92.76 / 2.78 / 3.67 | 97.21 / 5.83 / 7.18 | 104.75 / 6.28 / 8.11 |

(c) The 18:53 run had 49 of the 54 streams (`STAGE2 DONE streams=49`): its 1440p60 35M row has blizzard only (117.84 /
7.07 / 8.95) and its 4K30 50M row fireworks and forest only (247.58 / 7.43 / 9.31). (d) The 08:00 run's entropy SPE
ran entropy round 3 (`b9423d10ee2306b4`, the same build as M17), so its third number counts that program; the runs of
1 Dec 18:53 and 20:42 ran round 1, those of 23:19 and 02:03 round 2 (the tables' entropy column, e.g.
blizzard_1440p60_15M 19.94, 19.94, 10.26, 10.29 and 8.45 ms a picture). The exact counts come from
`analyze_stage2.mjs pixels` on the logs (08:00: `STAGE2 PIXELS EQUAL 4126/4126 (54 streams,
ps3-hevc-20261202-080040.log)`, 4160 pictures decoded).

- Pixel ms per picture, change per target (computed from the tables above): round 1 (1.4.1 -> 1.4.2) -34.7 % (1080p60
  20M) to -48.4 % (4K30 20M); round 2 (1.4.2 -> 1.4.3) -13.8 % (4K30 50M) to -17.7 % (1080p60 8M, 4K60 30M); the
  structural round (1.4.3 -> 1.4.4) -16.3 % (1440p60 15M) to -19.4 % (4K30 50M), against -20.4 % in the emulator.
- DMA waits of the pixel SPE stayed small (column "DMA waits %"): 0.05 - 0.59 % of its time with 1.4.1, at most
  1.64 % with 1.4.2, 2.06 % with 1.4.3 and 3.35 % with 1.4.4 (elden_1440p60_15M each time) - the faster the program,
  the larger the share.
- The pixel side was the limit after stage 1's rounds: with 1.4.1, 4K60 30M needed 15.2 pixel SPEs; with 1.4.3, 7.06;
  with 1.4.4, 5.83 (and 1.35 entropy SPEs of round 3: 7.18 in all, more than the console's six SPEs; 4K30 50M needs
  3.67 in all, 1440p60 35M 3.76).
- 0.2.3 keeps the pixel program 1.4.4: no stage-2 run was made with entropy round 4 (its entropy times per picture are
  M23's, section 7: e.g. 4K60 30M 0.96 entropy SPEs instead of 1.08).

## 9. SPU emulator

### Entropy program: the fixed job set (cycles in millions)

Jobs: picture 0 (I) and picture 2 (P / B) of four streams, each one slice segment. Sources:

- `hevc/tools/emu/baseline/baseline.json` (leaf 1.3.1's console ELF),
- `hevc/tools/emu/baseline-r2/baseline-r2.json` (round 1),
- `.unlazy/hevc/baselines/entropy-1.3.4/measure.json` (round 2),
- `.unlazy/hevc/baselines/entropy-1.5.2/measure.json` (round 2 + progress lines, the baseline of round 3),
- `.unlazy/hevc/baselines/entropy-1.3.5/measure.json` (round 3, `b9423d10ee2306b4`, measured 2 Dec 05:38 UTC; the
  baseline of round 4),
- `hevc/tools/emu/build/measure.json` (round 4, measured 2 Dec 08:42 UTC; the snapshot v136's measure of 09:27 UTC has
  the same cycles; its `text_sha256` is the `.text` of the built program `b01f841298bdb2bc`).

| job | size | bins | 1.3.1 | round 1 (1.3.3) | round 2 (1.3.4) | + progress lines (1.5.2) | round 3 (1.3.5) | round 4 (1.3.6) |
|---|---|---:|---:|---:|---:|---:|---:|---:|
| costa_1080p60_20M I | 1920x1080 | 2,976,952 | 482.6 | 229.1 | 154.5 | 154.5 | 116.6 | 97.4 |
| costa_1080p60_20M P/B | 1920x1080 | 241,626 | 127.0 | 65.4 | 32.2 | 32.3 | 26.4 | 23.5 |
| blizzard_1440p60_15M I | 2560x1440 | 1,203,912 | 296.9 | 124.9 | 76.3 | 76.3 | 57.5 | 49.8 |
| blizzard_1440p60_15M P/B | 2560x1440 | 366,574 | 178.2 | 78.0 | 39.7 | 39.8 | 32.5 | 29.0 |
| london_4k30_50M I | 3840x2160 | 3,680,524 | 787.2 | 374.0 | 241.4 | 241.5 | 179.9 | 151.7 |
| london_4k30_50M P/B | 3840x2160 | 1,718,400 | 530.4 | 252.9 | 145.5 | 145.7 | 114.5 | 99.8 |
| costa_4k60_30M I | 3840x2160 | 5,183,390 | 986.0 | 437.4 | 290.6 | 290.7 | 222.1 | 186.8 |
| costa_4k60_30M P/B | 3840x2160 | 274,591 | 292.3 | 115.0 | 50.7 | 50.9 | 42.2 | 38.1 |
| **total** | | | **3,680.5** | **1,676.7** (-54.4 %) | **1,031.0** (-38.5 %) | **1,031.7** | **791.7** (-23.3 %) | **676.0** (-14.6 %) |

Where round 1's gain came from (gate leaf-1.3.3 G6): residual coding -68 %, neighbour maps -77 %, BS -83 %, CABAC
engine -19 %, syntax -23 %; instructions -33 %, branch penalties -68 %, stalls -66 %. Round 2 (gate leaf-1.3.4 G6):
residual coding 955.9 -> 693.6 M, quadtree / transform tree 579.6 -> 288.1 M, BS 47.1 -> 6.2 M, motion 87.6 -> 28.8 M,
branch penalties 290 -> 117 M, stalls 388 -> 137 M. Round 3 (leaf 1.3.5, bar: at least 20 % off the 1.5.2 column,
`entropy_gain.mjs 20 entropy-1.5.2`): -23.3 % in total (791,666,621 against 1,031,677,704 cycles), every job -17.1 %
(costa_4k60_30M P/B) to -25.5 % (london_4k30_50M I), the outputs byte for byte the baseline's (the `out_sha256` of
every job equal in both files). Its gain is scheduling (sums of the two measure.json files, as gate leaf-1.3.5 G10
reads them): dual-issue pairs 251.7 -> 361.3 M, branch penalties 117.0 -> 66.0 M, stalls 136.9 -> 74.3 M, while the
instructions only went 1,029.5 -> 1,012.6 M - inline-asm significance / greater1 / remaining / prefix loops, a hinted
computed goto, a non-recursive CU / TU / PU path, DMA lists for the TMVP rows, one put per CTU record (G10's list).
Round 4 (leaf 1.3.6, bar: at least 12 % off the 1.3.5 column, `entropy_gain.mjs 12 entropy-1.3.5`, gate G5 passed on
snapshot v136): -14.6 % (676,026,968 against 791,666,621 cycles), every job -9.7 % (costa_4k60_30M P/B) to -16.5 %
(costa_1080p60_20M I), the outputs byte for byte the baseline's. The instructions went 1,012.6 -> 955.6 M, dual-issue
pairs 361.3 -> 374.7 M, branch penalties 66.0 -> 56.0 M, stalls 74.3 -> 39.2 M. Per function (the measure.json files'
`by_source`, inlined code counted in the function it went into): the coding-tree walk `ctu_tree_spu` 96.5 -> 76.2 M,
`hevc_cabac_decision_mu` 42.4 -> 33.0 M, the record writer `rq_put` 11.7 -> 0.5 M, `hevc_cabac_skipq` 13.4 -> 0.1 M,
`cq_luma_mode` 7.0 -> 1.6 M (now in two parts, `cq_mpm` 0.0 -> 1.6 M), `residual_coding` 420.0 -> 427.0 M. No
further entropy round is planned at the time of writing (`.unlazy/hevc/PLAN.md`).

### Pixel program: the eight table jobs (cycles in millions; ms at 3.2 GHz in brackets)

| job | 1.4.1 (`pixel-emu-20261201-182740.md`) | round 1, 1.4.2 (`pixel-emu-20261201-230414.md`) | round 2, 1.4.3 (`pixel-emu-20261202-014101.md`) | structural round, 1.4.4 (`pixel-emu-20261202-075013.md`) |
|---|---:|---:|---:|---:|
| costa_1080p60_20M I | 353.7 (110.5) | 174.7 (54.6) | 142.0 (44.4) | 109.1 (34.1) |
| costa_1080p60_20M B | 239.8 (74.9) | 160.6 (50.2) | 139.9 (43.7) | 107.6 (33.6) |
| blizzard_1440p60_15M I | 430.4 (134.5) | 177.9 (55.6) | 155.0 (48.4) | 126.0 (39.4) |
| blizzard_1440p60_15M B | 365.5 (114.2) | 200.1 (62.5) | 172.8 (54.0) | 136.8 (42.8) |
| london_4k30_50M I | 945.0 (295.3) | 443.8 (138.7) | 373.2 (116.6) | 294.7 (92.1) |
| london_4k30_50M B | 901.5 (281.7) | 455.9 (142.5) | 395.5 (123.6) | 314.9 (98.4) |
| costa_4k60_30M I | 1,034.1 (323.2) | 469.4 (146.7) | 399.4 (124.8) | 320.8 (100.2) |
| costa_4k60_30M B | 733.3 (229.2) | 416.1 (130.0) | 338.5 (105.8) | 274.8 (85.9) |
| **total** | **5,003.2** | **2,498.4** (-50.1 %) | **2,116.3** (-15.3 %) | **1,684.7** (-20.4 %) |

- The 1.4.1 column is the baseline `.unlazy/hevc/baselines/pixel-1.4.1`; after the CTB-16 fix the same jobs took
  5,000.4 M (`pixel-emu-20261201-194719.md`, `-210713.md`). The 1.4.2 total equals its baseline table
  `.unlazy/hevc/baselines/pixel-1.4.2/pixel-emu-20261201-234651.md`.
- Within leaf 1.4.1 the first table with all eight jobs exact took 12,752.9 M (`pixel-emu-20261201-173342.md`).
- In 1.4.3 the largest shares (per-function table of `pixel-emu-20261202-014101.md`, inlined code counted in the
  function it went into) are the TU path `read_tus` (30.2 - 49.0 % of the I jobs), inter prediction on the B jobs
  (`read_pus`, `plan_walk`, `mc_*`, `px_wpred`), deblocking (2.6 - 15.8 %) and SAO (5.5 - 8.8 %). In 1.4.4
  (`pixel-emu-20261202-075013.md`): `read_tus` 32.4 - 52.8 % of the I jobs, deblocking 3.0 - 19.0 %, SAO
  (`sao_comp`) 5.8 - 9.6 %; dual issue 47.3 - 52.8 % of the instructions, branch penalties 12.4 - 18.3 % and stalls
  9.2 - 10.8 % of the cycles.
- Feature sweeps (every feature stream's I and first P / B pictures under real SPU semantics): every sweep in
  `hevc/results` has all its jobs bit-exact, 84 / 84 from `pixel-emu-feat-20261201-193343.md` to
  `pixel-emu-feat-20261202-072937.md` (the 1.4.4 program: ELF sha1 `2c9b88513855`, the same as in its table).
- Round 2 reached -15.3 % against a bar of 30 % (amended to 15 % at plan revision 10, see HISTORY.md). The structural
  round (leaf 1.4.4, bar: at least 20 % off the 1.4.3 column) reached -20.4 %: `node .unlazy/hevc/tools/pixel_gain.mjs
  20 pixel-1.4.3`, run again on 2 Dec 09:13, printed `PIXEL EMU FASTER 20.4 %` (2,116,339,721 -> 1,684,657,805
  cycles, every job bit-exact, each -18.7 % (blizzard I) to -23.1 % (costa_1080p60_20M I and B); its table
  `pixel-emu-20261202-091336.md` equals 07:50's but for the time stamps). Counted from round 1's program, round 2
  and the structural round together took 32.6 % off (2,498,410,451 -> 1,684,657,805 cycles, the baseline JSON files of
  `.unlazy/hevc/baselines/pixel-1.4.2`): the 30 % round 2 was asked for.

## 10. RPCS3

Every RPCS3 run in `hevc/results/rpcs3-*.log` (45 logs on 2 Dec, 09:20) ended with `TEEHEVC RUN END: OK`:

- the self-test: `SELFTEST OK: 7872` or `7890 jobs checked on 1 - 6 SPEs`;
- stage 1: 3 streams, 156 pictures, `mismatches=0`;
- stage 2: 3 streams, 74 - 76 pictures, `mismatches=0`;
- the module test on 2 + 2 SPEs, and `modulex` on all six with switches, bands and MP4-like samples: 5 streams, 128
  pictures, `mismatches=0` each (tables `module-rpcs3-module-hevc-20261201-222505.md`,
  `module-rpcs3-modulex-hevc-20261202-015028.md`).

RPCS3 proves that the console build runs; its times are no measurement.

## 11. Mac model and simulations

| check | result | where recorded |
|---|---|---|
| test streams | `STREAMS OK 54` | gate leaf-1.1 G1 |
| headers against ffmpeg's trace_headers | `HEADERS MATCH`; at the driver's review 500,910 syntax elements of 44 streams | gate leaf-1.2.1 G2, G4 |
| entropy side | `MAC PARSE EXACT 54/54` | status log (node 1.2), gates of every later leaf |
| whole decoder | `MAC BITEXACT 54/54` (f08_ctu16, f11_culossless: ffmpeg out-voted by the MD5 SEI + VideoToolbox) | status log (node 1.2), leaf-1.4.1 .. 1.5.5 G4 / G2 |
| refusals | f31_main10 and f32_422 end with "unsupported" and no picture, Annex B and length-prefixed, inside `check_module_mac.mjs all`; `check_refuse.mjs` itself is node 1.2's gate N6, not recorded yet | gates leaf-1.5.1 / 1.5.2 / 1.5.5 G1 |
| SPU entropy program on the Mac | `SPU RECORDS EQUAL` on every picture of every stream after every round (round 3 included) | gates leaf-1.3.1 .. 1.5.2, leaf-1.3.5 G2 |
| SPU pixel program on the Mac (alignment sanitizer) | `SPU PIXELS EQUAL` 13222/13222 (round 2; the structural round: 13222/13222 again, and 1280/1280 with progress lines and 3 bands) | gate leaf-1.4.3 G8, leaf-1.4.4 G2 / G3 (numbers from its G8 review) |
| building block with worker processes | `MODULE MAC BITEXACT 54/54` | gates leaf-1.5.1 G1, 1.5.2 G1, 1.5.5 G1 |
| broken streams | 36 runs of corrupted, cut and truncated streams end in errors; 237 module runs with random worker delays | gate leaf-1.5.1 G10 |

## 12. Compared with TEE VP9 0.4.11

VP9: `vp9/baustein/TEE-VANCED-0.4.11.md` (module test of test app 4.26 = block 0.4.11, console, original clock, SPEs
alone, 2 + 4 SPEs, every picture bit-exact; the real YouTube VP9 clips). VP9 rates as the VP9 documents give them:
London 18, Costa Rica 4K60 25, forest 22, fireworks about 44 Mbit/s (`vp9/baustein/TEE-VP9-INTEGRATION.md`, 4K table),
Elden Ring passage 38 Mbit/s (same document), blizzard 13.3 and costarica 9.2 Mbit/s
(`vp9/docs/analyse-1-messlage.md`). HEVC: M24 (`hevc/results/ps3-hevc-20261202-113407.log`), the x265 re-encodes of
the same YouTube sources, first 300 pictures.

| content | VP9 0.4.11: clip, rate, pictures/s | HEVC 0.2.3: stream, Mbit/s, pictures/s | HEVC / VP9 | 0.2.2 at 09:03 (M20) | 0.2.1 at 03:05 (M13) |
|---|---|---|---:|---:|---:|
| Blizzard 1440p60 | 13.3 Mbit/s, 127.0 | blizzard_1440p60_15M, 14.51, 98.8 | 0.78 | 0.76 | 0.64 |
| Elden Ring 1440p60 | 38 Mbit/s, 81.3 | elden_1440p60_35M, 33.82, 65.1 | 0.80 | 0.75 | 0.61 |
| London 4K30 | 18 Mbit/s, 65.3 | london_4k30_20M, 19.73, 53.3 | 0.82 | 0.78 | 0.64 |
| forest 4K30 | 22 Mbit/s, 52.3 | forest_4k30_20M, 19.72, 38.9 | 0.74 | 0.72 | 0.61 |
| Costa Rica 4K60 | 25 Mbit/s, 59.2 | costa_4k60_30M, 29.55, 40.0 | 0.68 | 0.66 | 0.54 |
| fireworks 4K30 | about 44 Mbit/s, 20.4 (VP9 bound by its entropy stage) | fireworks_4k30_50M, 47.48, 46.1 | 2.26 | 2.12 | 1.71 |
| Costa Rica 1440p | 1440p60 at 9.2 Mbit/s, 130.0 | costa_1440p30_10M: 1440p**30**, 9.74, 84.5 | - (twice the bits per picture) | - | - |

- On the same content at a similar rate, HEVC 0.2.3 reaches **0.68 - 0.82 x** VP9 0.4.11's pictures a second (0.2.2:
  0.66 - 0.78 x, 0.2.1: 0.54 - 0.64 x), except the fireworks, where VP9's entropy stage is its limit
  (`TEE-VANCED-0.4.11.md`: "Elden und Feuerwerk hängen an der Entropy-Stufe") and HEVC is 2.26 x faster.
- VP9 0.4.12 (a candidate; 0.4.11 stays the plan's reference): its entropy program needs 6.25 % (fireworks 4K) to
  12.93 % (confetti) less time a frame in the console's EFAST test (`results/v0412/efast-4.27.log`, `efast-4.28.log`
  of the VP9 project TEE-VP9-SPU-TEST, `sh results/v0412/tools/efast-0412.sh` -> `EFAST OK`), and in part 1 of its
  module test (5 clips, every picture bit-exact, `MODUL done: 5 streams tested, 0 with a difference or an error`) the
  default set-up on Elden went 81.3 -> 86.6 pictures a second (+6.5 %; blizzard 126.9 -> 127.1, Costa Rica 130.0 ->
  130.5 in the same two runs: `results/ps3-161-vp9-20261202-101222.log`, test app 4.27 = 0.4.11, and
  `ps3-161-vp9-20261202-103654.log`, 4.28 = 0.4.12) - against it HEVC's Elden ratio would be 0.75.
- Not like for like: VP9's module test runs its eight target clips on 2 + 4 SPEs, HEVC the first 300 pictures of its
  re-encodes with the split following the load; the bit rates differ a little; VP9 0.4.11 has no 1080p number
  (`TEE-VP9-INTEGRATION.md`, "State": no real YouTube 1080p clip). The plan's goal C6 ("results roughly like TEE VP9
  0.4.11") is not reached yet.
