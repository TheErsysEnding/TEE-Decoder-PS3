# TEE HEVC - testing

State: 2 Dec 2026. What is checked, with which streams and references, by which script, and what a pass prints. Paths
are relative to the repository root; the check scripts run from there (`--root . --cwd .` in the plan's gates). The
plan's gates (`.unlazy/hevc/gates/*.md`, kept locally) record every run that verified a leaf, with its command, its
expected line and the evidence.

## 1. The levels

| level | what runs | what it proves | tools |
|---|---|---|---|
| Mac model | the whole decoder on one CPU (`hevc/mac/hevcdec-full`) | the decoder is right: every picture against the references | `check_mac.mjs`, unit tests, `check_headers.mjs`, `check_order.mjs`, `check_refuse.mjs` |
| SPU programs on the Mac | the SPU programs compiled with stand-in SPU headers (`hevc/mac/spu_stub`) | the programs produce the Mac model's records / pictures byte for byte, on every stream | `check_spu_entropy.mjs`, `check_spu_pixel.mjs` |
| building block on the Mac | `tee_hevc.c` unchanged, every SPE a worker process | the scheduler: orderings, splits, bands, seeks, size changes, broken streams | `check_module_mac.mjs` |
| SPU emulator | the real SPU ELF instruction by instruction (TEE VP9's timing model) | real SPU semantics (what the stand-ins cannot show) and cycles per job | `emu_entropy.mjs`, `emu_pixel.mjs`, the driver oracles |
| RPCS3 | the PSL1GHT app with the real SPU programs | the console build runs end to end; never a speed | `rpcs3_run.sh` |
| console | TEE's PS3, original clock | bit-exact on the hardware, and every speed number | `ps3_upload.sh`, `ps3_flags.sh`, `ps3_cycle.sh`, `analyze_*.mjs` |

**Bit-exact** means: every output picture's MD5 (the cropped picture as ffmpeg's rawvideo yuv420p frame) equals the
reference's, in order and number; on the Mac also every decoded picture hash SEI of the encoder matches.

## 2. Test streams and references

Made by `hevc/tools/make_streams.sh [feat|real|stress|all]` (x265 4.3, ffmpeg 9.0.2; every x265 stream with `--hash 1`,
the MD5 decoded picture hash SEI on every picture) into `$HEVC_STREAMS` (default `~/Library/Caches/tee-hevc-streams`,
outside the repository; `streams.tsv` lists what was made). `node hevc/tools/check_streams.mjs` checks the set:
every stream there, HEVC Main 4:2:0 8-bit, ffmpeg's framemd5 with as many pictures as encoded, the real streams within
+-12 % of their rate, every feature stream's tool visible in its own headers -> **`STREAMS OK 54`**.

**30 feature streams** (832 x 480 at 30 fps unless named otherwise, from the lossless 1080p60 clip of the VP9 project,
QP 27 unless named):

| stream | switches on | stream | switches on |
|---|---|---|---|
| f01_intra_nolf | intra only, no SAO, no deblocking | f16_qp51 | QP 51 |
| f02_intra | intra only | f17_qg | AQ, quantisation groups of 8, chroma QP offsets 3 / -2 |
| f03_p1_nolf | P, 1 reference, no TMVP, no loop filters | f18_dbkoffs | deblocking offsets 6 / -6 |
| f04_p | P, 3 references, weighted P | f19_odd | 1000 x 562 (odd size, cropping) |
| f05_b | B pictures (x265 default) | f20_cra | open GOP, CRA every 24 pictures, 72 pictures |
| f06_tools | rect / AMP, transform skip, weighted B, 5 merge candidates, 5 references, TU depth 4 | f21_nostrong | no strong intra smoothing |
| f07_ctu32 | CTB 32 | f22_nosignhide | no sign data hiding |
| f08_ctu16 | CTB 16, min CU 8 | f23_refs | 8 references, 8 B frames (DPB of 9) |
| f09_scaling | default scaling lists | f24_tiny | 200 x 120 |
| f10_lossless | lossless (transquant bypass everywhere), 12 pictures | f25_maxtu8 | largest TU 8 |
| f11_culossless | lossless CUs, QP 18, 24 pictures | f26_maxtu4 | largest TU 4, 24 pictures |
| f12_slices | 4 slices a picture | f27_zerolat | zero latency tuning |
| f13_nowpp | no WPP | f28_mincu16 | smallest CU 16 |
| f14_cip | constrained intra prediction | f29_crf_slow | preset slower, CRF 20 |
| f15_qp4 | QP 4, 12 pictures | f30_vt | Apple's VideoToolbox encoder at 3 Mbit/s (other encoder decisions, no hash SEI) |

**20 real streams**: the YouTube sources of the VP9 test clips (`yt_costarica`, `yt_elden`, `yt_blizzard`,
`yt_london4k`, `yt_forest4k`, `yt_fireworks4k`, `yt_costarica4k`) re-encoded with x265 in two passes with VBV
(max rate 1.5 x, buffer 2 x), two rates per target:

| target | streams |
|---|---|
| 1080p60 | costa_1080p60_8M / _20M (600 pictures), elden_1080p60_8M / _20M (480) |
| 1440p30 | elden_1440p30_10M / _25M (240), costa_1440p30_10M / _25M (552, 29.97 fps) |
| 1440p60 | elden_1440p60_15M / _35M (480), blizzard_1440p60_15M / _35M (600) |
| 4K30 | london_4k30_20M / _50M (601), forest_4k30_20M / _50M (450), fireworks_4k30_20M / _50M (618) |
| 4K60 | costa_4k60_30M / _50M (600) |

**4 stress streams**: elden_1080p60_20M_nowpp (no WPP), elden_1080p60_20M_zl (zero latency), elden_1080p60_20M_slower
(preset slower, 240 pictures), london_4k30_50M_slower (preset slower, 300 pictures). All 54 together have 13,222
pictures (`STAGE1 DONE streams=54 pictures=13222`, `hevc/results/ps3-hevc-20261201-140848.log`).

**2 refusal streams** next to them: f31_main10 (Main 10) and f32_422 (RExt 4:2:2).

**References** (next to each stream):

| file | made by | used by |
|---|---|---|
| `<name>.framemd5` | ffmpeg 9.0.2 (`make_streams.sh`) | every picture check |
| `<name>.vt.framemd5` | Apple's VideoToolbox decoder (`make_vt_refs.sh`, a second, independent decoder) | the streams where ffmpeg disagrees |
| the MD5 SEI in the stream | x265, over its own reconstruction | `hevcdec -hash`, the module test's `HASHSEI` |
| `<name>.rhash` | `node hevc/tools/make_rhash.mjs` (the Mac model's FNV-1a 64 of every picture's records) -> `RHASH OK <streams> streams, <pictures> pictures` | the stage-1 test |

### Why ffmpeg 9.0.2 is out-voted on f08_ctu16 and f11_culossless

On these two streams ffmpeg 9.0.2's framemd5 differs from this decoder. Two independent references agree with this
decoder instead: the encoder's MD5 decoded picture hash SEI of every picture (x265's hash of its own reconstruction,
which a conforming decoder must reproduce) and Apple's VideoToolbox decoder. The rule since plan revision 3
(`.unlazy/hevc/PLAN.md`; `check_mac.mjs` head comment): ffmpeg's framemd5 is the reference; where it disagrees with
`<name>.vt.framemd5`, a stream passes only if every picture equals VideoToolbox's **and** every picture hash SEI of the
encoder matches. The check scripts name the streams where this happened (`ffmpeg out-voted (encoder MD5 SEI +
VideoToolbox agree ...)`); the uploads put a `.vt.framemd5` on the console only for those streams, and the app takes
it before the `.framemd5`.

## 3. The Mac model

Build: `make -s -C hevc/mac hevcdec-full` (clang, `-std=gnu99 -O2 -Wall -Wextra -Werror`). The driver:

```
hevcdec [-headers|-parse] [-hash] [-md5 FILE] [-rec DIR] [-rhash FILE] [-v] stream.hevc
```

Its last line is `HEVCDEC decoded=<n> output=<n> hash_checked=<n> hash_mismatch=<n> bins=<n> records=<bytes>
status=<OK|ERROR> <text>`; exit 0 only with `status=OK`.

| check | what | pass line |
|---|---|---|
| `make -s -C hevc/mac check-ppu` (`check-parser`, `check-motion`, `check-recon`, `check-inter`, `check-filters`, `check-shared`) | a module's sources compile alone, warnings as errors | `CHECK-PPU OK` (and so on) |
| `make -s -C hevc/mac test_cabac && hevc/mac/test_cabac` | a clause-by-clause arithmetic decoder (9.3.4.3) against the engine on random data; every context initialisation in range | `CABAC TESTS PASS` |
| `... test_mv` | MV scaling against the formula; hand-built merge / AMVP neighbourhoods (incl. the parallel merge level) | `MV TESTS PASS` |
| `... test_recon` | inverse transforms against the matrix product with its clipping, scaling (8.6.3), every intra mode against a per-sample evaluation | `RECON TESTS PASS` |
| `... test_inter` | every fractional position, sizes 4 - 64 with AMP, far-out vectors, uni / bi, default and explicit weights | `INTER TESTS PASS` |
| `... test_filters` | deblocking decisions and filters, SAO band and edge, BS of hand-built maps | `FILTER TESTS PASS` |
| `node hevc/tools/check_headers.mjs` | every SPS / PPS / slice segment header syntax element (name, bit position, value) against ffmpeg's trace_headers; `--selftest` shows it fails on deliberate changes | `HEADERS MATCH <n> ...` |
| `node hevc/tools/check_order.mjs` | headers-only decode: as many output pictures as the framemd5, POCs increasing per coded video sequence, one hash SEI per picture of every x265 stream | `ORDER OK <n> ...` |
| `node hevc/tools/check_mac.mjs parse all` | the entropy side alone: every slice segment parses exactly (strict end checks), every picture decoded | `MAC PARSE EXACT 54/54` |
| `node hevc/tools/check_mac.mjs full feat` / `real` / `all` | the whole decoder: every output picture's MD5 against the reference (section 2's rule), every hash SEI | `MAC BITEXACT n/n` |
| `node hevc/tools/check_refuse.mjs` | f31_main10 and f32_422 refused (exit 1, `status=ERROR`, an "unsupported" reason, no picture); f01_intra_nolf as the positive control is not refused | `REFUSE OK <n>` |

The plan's evidence for the Mac model: MAC PARSE EXACT 54/54 and MAC BITEXACT 54/54 (status log, node 1.2), headers
equal to ffmpeg on 500,910 syntax elements of 44 streams and the selftests of check_headers (11 / 11 deliberate
changes caught) and check_order (6 / 6) (gate leaf-1.2.1 G4), 10.9 M unit checks of the reconstruction (leaf-1.2.4 G3).
Not covered by any encoder stream: PCM (x265 makes none) and a parallel merge level (x265 cannot make one; unit tests
only) - gates leaf-1.2.2 G3, leaf-1.2.3 G3.

## 4. The SPU programs on the Mac

| check | what | pass line |
|---|---|---|
| `node hevc/tools/check_spu_entropy.mjs build` | builds `spu_entropy` with spu-gcc 9.5; code + data + bss + the deepest stack its call graph allows + an 8 KB reserve fit the 256 KB local store; no warnings | `SPU ENTROPY BUILD OK` |
| `node hevc/tools/check_spu_entropy.mjs nbtest` | the window neighbour maps against the picture maps on random pictures up to 4096 wide, CTB 16 / 32 / 64, slices anywhere, the boundary state round trip | `NB TESTS PASS` |
| `node hevc/tools/check_spu_entropy.mjs sim all` | the program on the Mac (`hevc/mac/spu_entropy_sim`) over every stream: every picture's records and TMVP motion byte for byte the Mac model's, every entropy progress line complete | `SPU RECORDS EQUAL n/n` (pictures) |
| `node hevc/tools/check_spu_pixel.mjs build` | builds `spu_pixel`; the local store budget as above, every buffer sized for CTB 64 and 4096 x 2304 | `SPU PIXEL BUILD OK` |
| `node hevc/tools/check_spu_pixel.mjs kernels` | the program's kernels against the Mac model's functions on random data | `KERNELS PASS` |
| `node hevc/tools/check_spu_pixel.mjs sim all` | the program on the Mac under clang's alignment sanitizer: every picture equal to the Mac model's, every hash SEI, every output MD5 against the reference | `SPU PIXELS EQUAL n/n` |
| `node hevc/tools/check_spu_pixel.mjs sim feat -prog -bands 3` | stage 3's paths: progress lines written and polled, every picture in 3 bands of CTB rows (the carry area handed from job to job) | `SPU PIXELS EQUAL n/n` |
| `node hevc/tools/check_module_mac.mjs all` | the building block with worker processes: 1 + 1, 2 + 4, 3 + 3 fixed, the default 1 + 5 set up for 3840 x 2160, bands with random delays, an SPE switching every 3 pictures, entropy waits that give up, forced split trials, (0.2.2) a swinging SPE forced at every look (`-tryswing`: costa_1080p60_20M set up for 4K, london_4k30_20M, elden_1440p30_25M from 3 + 3, and seeks while an SPE swings; in the whole set a swinging SPE must have switched), Annex B in random pieces and length-prefixed samples with hvcC, three seeks, size changes in one stream, the refusals | `MODULE MAC BITEXACT n/n` (streams) |

**The lesson of CTB 16.** The stand-in SPU headers model the intrinsics, but not a plain vector dereference: the SPU
drops the low 4 bits of a load address, the Mac does not. The first console run of the pixel program
(`hevc/results/ps3-hevc-20261201-185332.log`) had f08_ctu16 wrong on every picture while the Mac simulation was exact
(SAO window loads 8 bytes off alignment). Since then the simulations run under `-fsanitize=alignment`, and two
emulator gates cover what the sanitizer cannot see: the feature sweep and the stand-in audit (section 5).

## 5. The SPU emulator flows

The emulator is TEE VP9's SPU timing model (`spusim.py`, `p1emu.py`, `fullemu3.py`), copied into the project: for the
entropy program a C port (`hevc/tools/emu/spuemu.c`, checked against the Python model by `emu_entropy.mjs selftest`),
for the pixel program `hevc/ps3/spu_pixel/emu/pxemu.py`. It runs the real ELF on a job dumped by the Mac simulation and
compares every output with the Mac model's.

- Modelled: in-order issue; dual issue of an even-pipe instruction at an address 0 mod 8 with the odd-pipe one after
  it; latencies FX 2, shifts 4, byte ops 4, multiplies 7, shuffles 4, loads / stores / channels 6; static branch hints
  (at least 11 cycles before the branch), 18 cycles a mispredicted branch; 3.2 GHz.
- Not modelled: DMA timing (every DMA completes when issued), instruction fetch, the MFC queue. A job's cycles run
  from its mailbox read to the program's next one.
- How well it predicts the console: after leaf 1.4.1 the console's pixel times were "the same as the SPU emulator"
  with DMA waits of 0.2 - 0.3 % (PLAN.md, revision 6); entropy round 1's emulator gain arrived fully on the console
  (revision 5).

| command | what | pass line |
|---|---|---|
| `node hevc/tools/emu_entropy.mjs dump` | the job set: an I and a P / B picture (decode index 0 and 2) of costa_1080p60_20M, blizzard_1440p60_15M, london_4k30_50M, costa_4k60_30M | - |
| `... baseline` / `baseline-r2` | the job set with the kept ELF of leaf 1.3.1 / 1.3.3 -> `hevc/tools/emu/baseline/baseline.json` / `baseline-r2/baseline-r2.json` | - |
| `... measure` | the current program built by its Makefile on the job set -> `hevc/tools/emu/build/measure.json` | - |
| `... compare` / `compare-r2` | per job and in total against the baseline, outputs equal (byte for byte the baseline's for r2); total at least 35 % / 30 % lower | `ENTROPY EMU FASTER` / `ENTROPY EMU FASTER R2` |
| `... table [baseline\|r2\|current] [JOB]` | cycles by symbol and by source function (inlined code to its origin) | - |
| `... verify [all\|NAMES] [N]` | the first N (4) pictures of every stream in the emulator against the Mac model | `EMU VERIFY OK n/n` |
| `... selftest` | the C emulator against the Python model on two small pictures: equal cycles, instructions, dual issues, stalls, outputs | `EMU SELFTEST OK` |
| `node hevc/tools/emu_pixel.mjs table` | the eight table jobs (I = decode index 0, P / B = the first with B slices, of the same four streams) -> `hevc/results/pixel-emu-<date>.md`, per-job JSON in `hevc/results/pixel-emu/` | `PIXEL EMU TABLE` |
| `... job STREAM DECODE# [--dma-at-wait\|--check-dma]` | one job; DMA data moved at the tag wait instead of the issue, or every local-store access to a GET in flight reported | - |
| `... feat` | every feature stream's I picture and first P / B (and first B) picture, 84 jobs -> `hevc/results/pixel-emu-feat-<date>.md` | `PIXEL EMU FEATURES EQUAL n/n` |
| `... stubtest` | every intrinsic of the Mac stand-in that the program uses, against the SPU (random and edge operands, every shift count -80 .. 80, every shuffle pattern byte) | `STUB INTRINSICS EQUAL n/n groups (m results)` |
| `... selftest` | the emulator's instructions against TEE's spusim; two f24_tiny jobs in the Python model too | `PIXEL EMU SELFTEST OK` |

The pixel flow builds in a tree of links under `~/Library/Caches/tee-hevc-pixel-emu` and caches dumps and results
there; nothing but the results is written into the repository.

### The driver's oracles (`.unlazy/hevc/tools`, run by the driver at the speed rounds' gates)

| oracle | checks | pass line |
|---|---|---|
| `entropy_gain.mjs PCT [BASELINE]` | the frozen emulator (sha256 list of `hevc/tools/emu`), `emu_entropy.mjs measure`, every baseline job equal and its outputs (records, TMVP motion, the result's time-free words) byte for byte the baseline's; total at least PCT % lower, no job more than 2 % slower. Baselines: `.unlazy/hevc/baselines/entropy-1.3.4`, `entropy-1.5.2`, `entropy-1.3.5` (round 3, the base of round 4) | `ENTROPY EMU FASTER <gain> %` |
| `pixel_gain.mjs PCT [BASELINE]` | the frozen pixel emulator, `emu_pixel.mjs table`, every job bit-exact, the emulated ELF's loadable segments equal to the built program's; total at least PCT % lower, no job more than 2 % slower. Baselines: `pixel-1.4.1`, `pixel-1.4.2`, `pixel-1.4.3` | `PIXEL EMU FASTER <gain> %` |
| `module_gain.mjs BASE_LOG NEW_LOG PCT [--programs-may-differ] [--timed-only] [--only a,b,..] [--max-slower P]` | two console module logs: NEW has every stream exact (unless `--timed-only`); the mean of the per-stream ratios of the 24 real streams' timed pictures a second (`--only`: of the listed real streams - a change that targets some streams) at least 1 + PCT / 100, no real stream more than 5 % (`--max-slower P`: P %) slower | `MODULE FASTER <gain> %`; else `MODULE GAIN FAILED: ...` |

## 6. RPCS3

`sh hevc/tools/rpcs3_run.sh [--no-build] MODE` builds the app (`build.sh fast`), runs it in RPCS3 with a HOME of its
own (`~/Library/Caches/tee-rpcs3-tests/hevc-home`, the user's RPCS3 settings untouched), copies the log to
`hevc/results/rpcs3-<mode>-<name>` and checks it. `$RPCS3_APP` names the RPCS3 binary (the script's default is a
path on the author's Mac).

| mode | flags | streams | pass line |
|---|---|---|---|
| `selftest` | SELFTEST, SELFTEST_TERM | none | `RPCS3 SELFTEST OK` |
| `stage1` | STAGE1, LIMIT60 | f12_slices, f05_b, elden_1080p60_8M, with fresh `.rhash` | `RPCS3 STAGE1 OK` |
| `stage2` | STAGE2, LIMIT30 | f02_intra, f06_tools, elden_1080p60_8M | `RPCS3 STAGE2 OK` |
| `module` | MODULE, SPLIT2x2, LIMIT30, PACED | f02_intra, f06_tools, f12_slices, f20_cra, elden_1080p60_8M | `RPCS3 MODULE OK` |
| `modulex` | MODULE, SWITCH8, BANDS1, LENGTH, LIMIT30, PACED200 | the same five | `RPCS3 MODULEX OK` |

- RPCS3's times say nothing about the console's. Its SPU compiler stalls make a job give up waiting now and then; the
  work runs again and stays exact (`retries`, `eretries` in the MODULE lines).
- RPCS3 empties `/dev_hdd0/tmp` at boot, so the app takes streams and flags from
  `/dev_hdd0/game/TEEHEVC01/USRDIR/streams` there.
- The RPCS3 log names carry RPCS3's clock, two hours ahead of the files' times (e.g.
  `rpcs3-stage2-hevc-20261202-034115.log` was written at 01:41).

## 7. The test app on the console

**TEE HEVC SPU Test** (title ID `TEEHEVC01`, `hevc/ps3`). One run per start, chosen by flag files (files without a dot
in the stream folder `/dev_hdd0/tmp/teehevc/streams`); the log goes to `/dev_hdd0/tmp/teehevc/hevc-YYYYMMDD-HHMMSS.log`
and always ends with `TEEHEVC RUN END: <OK|CHECKS FAILED|INCOMPLETE|CANCELLED> (version <v>)`. No graphics; START
cancels a run.

| flag | run |
|---|---|
| `SELFTEST` (+ `SELFTEST_TERM`) or no flag | the self-test: the SPU echo program on 1 - 6 SPEs (`SELFTEST OK: <n> jobs checked on 1 - 6 SPEs`) |
| `STAGE1` | stage 1 (`stage1.c`): every slice segment on ONE entropy SPE, every picture's record hash against `<name>.rhash`; `STAGE1 <name> ...` per stream, `STAGE1 DONE ...` |
| `STAGE2` | stage 2 (`stage2.c`): per picture the entropy program on SPE 0, then the pixel program on SPE 1, every output picture's MD5 against the reference; `STAGE2 ...` lines |
| `MODULE` | the module test (`th_test.c`): every stream through `tee_hevc` on all six SPEs, a timed and an exact pass, one `MODULE <name> key=value ...` line per stream, `MODULE DONE ...` |
| `LIMIT<n>` | at most n pictures a stream (stages 1, 2 and the module test) |
| `HASHSEI` | also check every decoded picture hash SEI (stage 2, module test) |
| `NOTIMED`, `NOEXACT` | module test: leave the timed or the exact pass out |
| `PACED`, `PACED<ms>` | module test: the timed pass played by a display thread at the stream's frame rate after a start buffer (default 500 ms), at most 3 pictures held; late = out more than 1 ms after its deadline; Annex B fed in 64 KB pieces |
| `AUTO<e>x<p>`, `SPLIT<e>x<p>`, `SWITCH<n>`, `TRY`, `TRYSWING`, `NOSWING`, `COLWAIT`, `BANDS<0\|1\|2>`, `ROWS<n>`, `FLIGHT<n>`, `PICS<n>`, `QUEUE1`, `PQUEUE2`, `REFWAIT`, `FIT`, `LENGTH` | module test: the decoder's set-up (`hevc/ps3/source/th_test.h` has each one; the building block's knobs in `hevc/baustein/README.md`) |
| `AUTOQUIT` | the app ends by itself after the run (RPCS3 only) |

The timed pass feeds Annex B in pieces of 1 MB read from the disk and releases every picture at once: its pictures a
second run from the first piece fed to the last picture out (PPU, SPEs and the disk together). The exact pass decodes
again and checks every output picture's MD5 on the PPU (slow: the whole set takes about 32 minutes,
`ps3-hevc-20261202-023124.log` ran +00:32:14, with 0.2.2 `ps3-hevc-20261202-091056.log` +00:31:52, with 0.2.3
`ps3-hevc-20261202-114147.log` +00:31:54). Every stream is set up for 3840 x 2160 by default (the same allocations
every time; smaller streams are carved from the picture block).

### Scripts (the console's address only from `$TEE_PS3_IP` or the one line of `~/.tee-ps3-ip`, never in the repository)

| script | what | lines |
|---|---|---|
| `sh hevc/tools/ps3_upload.sh [--full] [--skip-same] FILE ...` | streams and references by FTP into the stream folder, each checked by its size (`--full`: read back byte for byte); only while the console is in the XMB; nothing deleted | `UPLOAD DONE: <n> files ...`; a failed check: `UPLOAD ERROR`, exit 4 (upload that file again) |
| `sh hevc/tools/ps3_flags.sh list` / `on NAME ...` / `off NAME ...` | flag files switched by renaming `NAME` <-> `OFF_NAME`, new ones as empty files, every change read back; only in the XMB; anything with DUMP is never touched | `on: NAME`, `off: NAME`; `FLAGS ERROR: ...` |
| `sh hevc/tools/ps3_cycle.sh [--deploy]` | one run (below) | `RUN END after <s> s: ...`, `CONSOLE FREE` |

`ps3_cycle.sh`, step by step (its head comment):

1. the console must be in the XMB (webMAN's status page) - else ABORT, nothing touched;
2. the RSX at its original clock GPU 500 / VRAM 650 MHz - else ABORT before the start;
3. `--deploy`: `hevc/ps3/build/pkg/USRDIR/EBOOT.BIN` onto the console by FTP; the console's EBOOT.BIN is backed up
   first (`hevc/results/ps3-eboot-backups/`), the new one read back and compared; a difference puts the backup back
   and stops. The app must be on the console already (never through webMAN's `install.ps3`);
4. the start only through webMAN's `play.ps3`, from the XMB;
5. it waits for `TEEHEVC RUN END` and never ends the app before it; a log that does not grow for `CYCLE_STALL`
   seconds (180) is `HANG?`: it dumps what can be read into `hevc/results` and stops without touching the app;
6. after the run end line: the app ended through webMAN's `xmb.ps3$exit`, the XMB checked, the clock checked again;
7. the log copied to `hevc/results/ps3-<log name>`, its key lines printed, `CONSOLE FREE`.

Exit codes: 0 the run ended (its verdict is the RUN END line), 2 not in the XMB / no address / webMAN silent /
locked, 3 deploy failed, 4 the app did not start, 5 HANG?, 6 no run end line within `CYCLE_MAX` (seconds, default
1800), 7 the clock is not the original one, 8 the app ended without its run end line, 9 it did not go back to the XMB.

### Reading the logs

| command | what | pass line |
|---|---|---|
| `node hevc/tools/analyze_stage1.mjs exact [LOG]` | every stream complete, every picture's record hash equal, `STAGE1 DONE ... mismatches=0`, `RUN END: OK` | `STAGE1 RECORDS EQUAL <p>/<p> (<n> streams, <log>)` |
| `node hevc/tools/analyze_stage1.mjs table [LOG]` | per stream the entropy SPU time per picture (mean, p99, max, slowest I picture); per target the entropy SPEs needed = fps x ms / 1000 -> `hevc/results/stage1-<log>.md` | `STAGE1 TABLE` |
| `node hevc/tools/analyze_stage2.mjs pixels [LOG]` | every output picture equal, `STAGE2 DONE ... mismatches=0`, `RUN END: OK` | `STAGE2 PIXELS EQUAL <e>/<o> (<n> streams, <log>)` |
| `node hevc/tools/analyze_stage2.mjs pixeltable [LOG]` | per stream the pixel SPU time per picture, DMA waits, reference boxes; per target pixel and entropy SPEs needed -> `hevc/results/stage2-<log>.md` | `STAGE2 TABLE` |
| `node hevc/tools/analyze_module.mjs exact [LOG]` | every stream's line `status=OK` with `equal = output > 0`, no `md5=BAD`, `MODULE DONE ... mismatches=0`, `RUN END: OK` | `MODULE BITEXACT <s>/<s> (<p> pictures, <log>)` |
| `node hevc/tools/analyze_module.mjs table [LOG]` | per stream pictures a second, SPE ms, busy shares, split, waits, memory (PACED: late pictures, latency); per target lowest and mean and whether it holds -> `hevc/results/module-<log>.md` | `MODULE TABLE` |
| `node hevc/tools/analyze_module.mjs baustein` | `hevc/baustein/tee_hevc` against its `tee_hevc.sha256`, and the folder alone builds with ppu-gcc 13 `-Wall -Werror`, linked with a program that calls every function of `tee_hevc.h` | `BAUSTEIN OK` |

Without LOG they take the newest `hevc/results/ps3-hevc-*.log` with their kind of lines.

### TEE's rules for the console (`.unlazy/hevc/PLAN.md`, conventions; `ps3_cycle.sh`)

- Only through the cycle scripts, started from the XMB, at the original clock GPU 500 / VRAM 650, checked before and
  after every run.
- Announce a run to the TEE Vanced session before it and report "Konsole frei" after it (the script's `CONSOLE FREE`).
- Never end the app before its run end line; never webMAN's `install.ps3`; no power-off and no restart.
- A hang: dump what can be read, stop, and tell TEE; TEE decides what comes next.
- At most 6 SPEs (a 7th SPU thread froze the console).
- Flags and uploads only while the console is in the XMB; nothing on the console is deleted; files with DUMP in their
  name are never touched.
- One cycle at a time (a lock in `hevc/results`).

## 8. Building

- `sh hevc/ps3/build.sh` (all anew), `build.sh fast` (what changed), `build.sh clean`. Toolchain `~/ps3dev` only
  (ppu-gcc 13, spu-gcc 9.5 - the script refuses others). Products (not in git): `hevc/ps3/tee-hevc-spu-test.pkg`,
  `.gnpdrm.pkg`, `.self`, and `hevc/ps3/build/pkg/USRDIR/EBOOT.BIN`. The plan's gates check it with
  `sh hevc/ps3/build.sh && echo PS3 BUILD OK` -> `PS3 BUILD OK`.
- `sh hevc/baustein/make_baustein.sh` (after `build.sh`) makes `hevc/baustein/tee_hevc/`: the PPU sources with a first
  line naming their origin, the two SPU programs stripped into `thevc_spu_images.c` (their loaded segments compared with
  the built programs', no machine paths left), the README, `tee_hevc.sha256`. Check: `node hevc/tools/analyze_module.mjs
  baustein` -> `BAUSTEIN OK`.

## 9. The repository check (before a commit, after a push)

`node hevc/tools/check_repo.mjs [--scan-only]`, run from the repository root (its head comment has every rule):

1. **The scan** - every file git tracks (`git ls-files`; text and binary alike) and the author and committer of every
   commit, for what must not leave the build machine:
   - the upload password: every 10-byte window that starts with `=` is hashed (SHA-256) and compared with the
     password's hash - the password itself is written nowhere in the repository, the script included;
   - the PS3's address: the one line of `~/.tee-ps3-ip`, the one place it is kept (the check stops if that file is
     missing or holds no address);
   - e-mail addresses: in text files every token shaped like one; only GitHub's noreply addresses,
     `noreply@anthropic.com`, `noreply@github.com` and example domains may stand there, the owner's address is also
     caught by its hash; in the commits only noreply addresses;
   - no file above 8 MB.

   A finding in the HEVC work (`hevc/`, `README.md`, `.gitignore`) fails the check (`FINDING ...`, then `REPO CHECK
   FAILED: <n> findings`, exit 1). Findings in files that were on GitHub before it (`vp9/`: its tools and notes name
   the PS3's address) and absolute home paths (`/Users/<name>/`) are listed as warnings (`WARN ...`): they go before the
   repository is made public.
2. **`--scan-only`** stops after the scan with **`SCAN OK`** - the check before a commit, on the staged files (`git
   ls-files` lists them).
3. **The state after the push** (without `--scan-only`): nothing under `hevc/`, nor `README.md` or `.gitignore`,
   modified, staged or untracked and not ignored; `HEAD` equal to the branch on GitHub (`git ls-remote`); the tag
   `hevc-<version>` (the `TEE_HEVC_VERSION` of `hevc/baustein/tee_hevc/tee_hevc.h`, e.g. `hevc-0.2.2`) there, the same
   object on GitHub as here, its commit's `tee_hevc.h` of that version and `HEAD` a descendant of it. It prints
   `state: <branch> <commit> on GitHub, tag <tag> -> <commit>` and **`REPO OK`** only then.

The check needs git and, for step 3, the network; it changes nothing. 0.2.2 went out as commit `7f728f2` with the tag
`hevc-0.2.2` (status log, revision 14); the check's own output for it is not recorded in these documents.
