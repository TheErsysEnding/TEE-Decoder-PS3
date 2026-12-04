# TEE HEVC - architecture

State: 2 Dec 2026, building block `tee_hevc` 0.2.3. How the decoder is split between the PPU and the SPEs, what the
two SPU programs exchange, and how the PPU schedules them. Paths are relative to the repository root. The measured
numbers are in [RESULTS.md](RESULTS.md), how everything is checked in [TESTING.md](TESTING.md).

## 1. The split

```
 app thread ── thevc_feed ──> input ring ──> decoder thread (PPU, tee_hevc.c + hevc_dec)
                                              NAL units, VPS / SPS / PPS, slice headers, POC, RPS,
                                              reference lists, DPB, output order, picture hash SEI
                                                 │ one job per slice segment     │ one job per picture (or band)
                                                 v                               v
                                        entropy SPEs (spu_entropy)        pixel SPEs (spu_pixel)
                                        CABAC, CTU syntax, merge / AMVP /  intra / inter prediction, scaling,
                                        TMVP, boundary strength            transforms, PCM, bypass, deblocking, SAO
                                                 │ records + TMVP motion ──────>│ final samples
                                                 v                               v
                                              main memory: record pool, picture buffers, progress lines
                                                                                 │
 display thread <── thevc_get_picture <── output queue (output order) <──────────┘
```

- **PPU side** (`hevc/common/hevc_dec.c` and the modules it calls, driven by `hevc/ps3/source/tee_hevc.c`): NAL units
  (Annex B or length-prefixed with an hvcC record), parameter sets, slice segment headers, POC, RPS and marking,
  reference picture lists, the DPB with bumping (C.5.2), the output order, the decoded picture hash SEI. In the
  building block it computes no sample; it reads pictures only for the optional hash SEI check and `thevc_copy_i420`.
- **Entropy side** (`hevc/ps3/spu_entropy`): one slice segment per job. CABAC, the whole `slice_segment_data()` syntax
  of version 1, QpY, merge / AMVP / TMVP, the boundary strength of every CTB. Output: the record stream of the
  picture, the picture's TMVP motion (16x16 granularity) and a result block.
- **Pixel side** (`hevc/ps3/spu_pixel`): the CTB rows of one picture per job (a whole picture by default). It reads
  nothing but the records, the slice table and the reference pictures' final samples, and writes the final samples.
- The two sides exchange **only** the records (`hevc/common/hevc_rec.h`), the slice table and the pictures. The Mac
  model keeps exactly that boundary (`hevc/common/hevc.h`, head comment), so every SPU program can be compared byte
  for byte with it.

The same C sources build three things:

| build | what | where |
|---|---|---|
| Mac model | the whole decoder on one CPU (synchronous); the oracle of every check | `hevc/mac/Makefile`: `hevcdec`, `hevcdec-full` |
| SPU programs | `hevc_cabac.c`, `hevc_ctu.c`, `hevc_mv.c`, `hevc_bs.c` included into `spu_entropy/source/main.c` with `HEVC_SPU` and `HEVC_NB_WINDOW`; the pixel program has its own vector kernels (`spu_pixel/source/px_*.h`) checked against the Mac model's functions | `hevc/ps3/spu_entropy`, `hevc/ps3/spu_pixel` |
| PPU side | `hevc_dec` with pictures in flight (`hevc_dec_set_async`), `tee_hevc.c`, the platform layer `thp_plat.h` | `hevc/ps3/source`, packed into `hevc/baustein/tee_hevc` |

## 2. Code map

| folder | contents |
|---|---|
| `hevc/common/` | the decoder: `hevc_bits` (RBSP), `hevc_ps` (VPS / SPS / PPS), `hevc_sh` (slice headers), `hevc_sei`, `hevc_dpb`, `hevc_dec` (the whole flow, hooks, async mode), `hevc_cabac` + `hevc_ctu` (parser), `hevc_mv` (merge, AMVP, TMVP), `hevc_bs` (BS), `hevc_nb.h` (neighbour maps, two backends), `hevc_recon` + `hevc_intra` + `hevc_tr` (reconstruction), `hevc_inter` (interpolation, weighted prediction), `hevc_dbk` + `hevc_sao` (loop filters), `md5`; the contract headers `hevc.h`, `hevc_rec.h`, `hevc_ejob.h`, `hevc_pjob.h`, `hevc_px.h` |
| `hevc/mac/` | `hevcdec.c` (the Mac driver), unit tests `test_*.c`, `spu_entropy_sim.c` / `spu_pixel_sim.c` (the SPU programs compiled with stand-in SPU headers from `spu_stub/`), `module_sim.c` + `th_plat_mac.c` + `th_worker.c` (the building block on the Mac, every SPE a worker process) |
| `hevc/ps3/` | the test app TEE HEVC SPU Test (`source/`: `main.c`, `stage1.c`, `stage2.c`, `th_test.c`, `selftest.c`, `tee_hevc.c/.h`, `thp_plat.h`, `thp_plat_ps3.c`), the SPU programs `spu_entropy/`, `spu_pixel/` (with its emulator `emu/` and the intrinsics test `stubtest/`), `spu_echo/` (the self-test program), `build.sh`, `Makefile` |
| `hevc/tools/` | stream and reference scripts, the check scripts, the SPU emulator flows (`emu_entropy.mjs`, `emu_pixel.mjs`, `emu/`), the console and RPCS3 scripts, the log analyses |
| `hevc/baustein/` | `make_baustein.sh` and the building block folder `tee_hevc/` with its integration guide `README.md` |
| `hevc/results/` | console, RPCS3 and emulator logs and tables (kept locally, not in git: `.gitignore`) |

## 3. The PPU side

`hevc_dec` (`hevc/common/hevc_dec.h`) runs per picture: the entropy side of each slice segment, then the pixel side,
then the decoded picture hash check, the marking and the output. Two hooks move the work elsewhere:

- `entropy_slice` (`hevc_entropy_job`): called per slice segment instead of `hevc_parse_slice_data`; the callee writes
  the records and the picture's TMVP motion.
- the pixel hook (`hevc/common/hevc_px.h`, `hevc_pixel_job`): called once per picture instead of reconstruction,
  deblocking and SAO; the callee writes the final samples.
- `hevc_dec_set_async` (leaf 1.5.1): the hooks only queue their work, the picture buffers come from the caller, and a
  picture goes out once the caller reports it complete. Without it the decoder is the synchronous Mac model.

Picture buffers (every mode): each plane 128-byte aligned, the row stride a multiple of 128 and at least the plane's
width rounded up to 16 (a power of two gets 128 more, so that rows lie far apart), so that an SPU reads and writes them
in whole quadwords (`hevc_px.h`).

## 4. The record stream (`hevc/common/hevc_rec.h`, format version 1)

Byte oriented, every multi-byte field big-endian (the SPU's order), no padding, so the Mac model's records and an SPU
program's compare byte for byte. A picture's records are its slice segments' records in decoding order; without tiles
that is one CTU record per CTB in raster order.

| record | layout |
|---|---|
| CTU | `u8 0xC7` marker, `u8` slice (index into the picture's slice table), `u16 ctb_addr_rs`, `u8 n_cu` (1 .. 64), `u8 0`, then SAO of Y, Cb, Cr as 3 x `{u8 type, u8 param, s8 offset[4]}` (24 bytes so far, `HEVC_REC_CTU_HDR`), the `n_cu` CU records, then the CTB's BS map |
| BS map | 2-bit values, 4 per byte, first value in bits 7..6: the vertical edges (each edge column x = 0, 8, .. in segments of 4 rows), then the horizontal ones; the BS of the luma edge (8.7.2.4), 0 where the edge is not filtered. CTB 64: 64 bytes, 32: 16, 16: 4 |
| CU | `b0`: prediction mode (intra / inter / skip), part_mode, `cu_transquant_bypass_flag`, `pcm_flag`, "a transform tree follows"; `b1`: x0 / 8, y0 / 8 in the CTB, log2CbSize - 3; `qp`: QpY (8.6.1). Intra: the luma mode(s) and the final chroma mode. PCM: the samples, already at 8 bits. Inter / skip, per prediction unit: direction, reference indices, the final motion vectors (s16). Then `u16 n_tu` and the TU records |
| TU | `u8` position (x0 / 4, y0 / 4); `u8` with log2TrafoSize - 2, the three cbfs and the three transform_skip flags; per coded block (Y, Cb, Cr): `u8 n_sb`, then per coded 4x4 sub-block its position, a `u16` significance mask and one `s16` TransCoeffLevel per set bit (sign data hiding already resolved). 4:2:0 4x4 chroma of an 8x8 split sits in the TU with blkIdx 3 |

The boundary strength is computed on the entropy side (it needs the motion and the coefficients' cbfs) and travels in
the records, so the pixel side needs no motion field of its own. `HEVC_CTU_REC_MAX(log2_ctb)` (`hevc_ejob.h`) bounds a
CTU record (every 8x8 CU with four fully coded 4x4 TUs).

## 5. The job formats

Both follow the same protocol (`hevc/ps3/source/thp_plat.h`): the PPU writes the job's 32-bit effective address into
the SPE's inbound mailbox; the program fetches the job by DMA, does it, puts a result block and throws
`THP_ANSWER(seq, status)` (the job's 16-bit number and an 8-bit status) with `data1` = the job's SPU time. The word 0
ends a program. At most 3 words wait in a mailbox. Every field is a fixed-width integer with explicit padding, so the
64-bit PPU and the 32-bit SPU (both big-endian) see the same layout; static asserts pin the offsets.

### Entropy job (`hevc/common/hevc_ejob.h`)

- `hevc_ejob` (128-byte aligned): magic `HEJB`, version 1, `seq`, flags (`FIRST`: the picture's first slice segment;
  `NO_REC` and `COLD` for diagnostics / tests), `slice_idx`, `pic_seq`; the slice data (`data_ea`, `data_size`,
  `data_dma`); the picture's record buffer (`rec_ea`, `rec_pos` where this slice segment's records start, `rec_cap`);
  the collocated picture's TMVP motion `col_ea` and the current picture's `cur_col_ea` (16x16 entries of 16 bytes);
  `bnd_ea` (the window boundary state); `result_ea`; the progress lines `col_prog_ea`, `cur_prog_ea`, `prog_limit`
  (added in leaf 1.5.2 where padding was); at byte 128 the parameter block `hevc_eprm` (64 bytes: what the parser
  needs of the SPS, PPS and slice header), at byte 192 the slice table entry, then the entry points (WPP substreams).
- `hevc_eres` (384 bytes): status (`OK`, `BAD_JOB`, `PARSE`, `REC_FULL`, `BAD_ADDR`, `TIMEOUT`), the error code and
  text, CTBs, record bytes, CU / TU / bin counts, and SPU decrementer ticks: total, waits for slice data, records,
  TMVP motion, the boundary state, the collocated picture's progress line, idle time, the answer of the job before.
- The window boundary state: the SPU keeps only the current CTB, the left CTB's right column and line buffers of the
  CTB row above (`hevc/common/hevc_nb.h`, window backend). A slice segment that does not end at the picture's last CTB
  stores its line buffers and right column at `bnd_ea`; the next one loads them, unless its SPE ran the slice segment
  before and still holds them. So a picture's slice segments may run on any entropy SPE, one after the other.

### Pixel job (`hevc/common/hevc_pjob.h`)

- `hevc_pjob` (1280 bytes): magic `HPJB`, version 1, the SPS / PPS fields the pixel side needs (8-bit 4:2:0), the
  job's CTB rows `[row0, row1)`, the records (`rec_ea`, `rec_off`, `rec_size`, `rec_dma`), the slice table in two parts
  (`hevc_pslice`, 16 bytes per slice segment, for the loop filters; `hevc_pinter`, 448 bytes, for inter prediction:
  reference slots and weights), the scaling factors, the carry area, the result, this picture's progress line
  (`cur_prog_ea`) and the band above's (`above_prog_ea`), the picture's three planes, and `ref[16]`: per DPB slot a
  reference's progress line and planes.
- `hevc_pres` (384 bytes): status (`OK`, `BAD_JOB`, `RECORDS`, `BAD_ADDR`, `TIMEOUT`), counts (CTBs, CUs, TUs, PUs,
  reference boxes and their DMA list elements) and SPU ticks per part: waits for records, references, the carry area,
  the write-back; intra, inter, residuals, deblocking, SAO; idle and answer.
- The carry area (`HEVC_PCARRY_*`): what a CTB row needs of the row above - 6 luma lines (2 deblocked, 4 unfiltered),
  2 x 4 chroma lines, and per CTB column a 128-byte block with the CTB's SAO parameters, slice index, QpY and flags of
  the bottom two 4x4 rows and the BS of their vertical edges. Through main memory, so nothing in the local store grows
  with the picture's width: one budget covers 4K at CTB 16, 32 and 64.

## 6. The entropy SPU program (`hevc/ps3/spu_entropy/source/main.c`)

- The parser of `hevc/common` in its SPU build: window maps (`hevc_nb.h`), quadword context variables, its own DMA.
- Local store (head comment of `main.c`): slice data through a ring of 4 x 4 KB filled two chunks ahead; records in
  two CTU buffers of the largest CTU record each - one CTU is written whole into one, its quadwords leave by DMA while
  the next CTU fills the other; per CTB the collocated picture's 16x16 motion of the CTB and the column right of it
  (fetched one CTB ahead) and the CTB's own motion (sent after it); the window maps and line buffers for pictures up
  to 4096 luma samples wide; context variables and their WPP storage.
- Leaf 1.3.4 added SPU-only code fenced by `HEVC_SPU` (its own coding tree walk `ctu_tree_spu`, register-held residual
  sequences, a 128-bit bit window); the Mac model's recursive parser stays untouched as the oracle (gate leaf-1.3.4
  G6).
- Leaf 1.3.5 (round 3) added more of it: inline-asm significance / greater1 / remaining / prefix loops, a hinted
  computed goto, a non-recursive CU / TU / PU path, DMA lists for the TMVP rows, one put per CTU record. Every hinted
  landing place of the hand-written code keeps the SPU hang rule, checked by `hevc/tools/emu/safehints_check.py`; the
  Mac model's sources preprocess as before (gate leaf-1.3.5 G10).
- Leaf 1.3.6 (round 4, tee_hevc 0.2.3; program `b01f841298bdb2bc`) went further in the same SPU-only code of
  `hevc/common/hevc_ctu.c` (its comments): coded_sub_block_flag in one asm block (`RC_CSBF_ASM`) beside the
  significance asm, the last significant coefficient's position looked up by its coordinates as decoded (`rc_lsb`: the
  vertical scan's tables transposed, no swap), the transform block's set-up words loaded from tables instead of
  computed (`rc_tbp`, `rc_tbb`: that set-up is even-pipe bound), `coeff_abs_level_remaining` for at most 12 positions
  per asm call, `cq_luma_mode` in two parts (`cq_mpm` ranks the candidates before the block's bins). It also touched
  `hevc_cabac.h`, `hevc_mv.c`, `hevc_nb.h`, `spu_entropy/source/main.c` and `safehints_check.py` (status log, the merge
  at 09:39). In the emulator: -14.6 % cycles, stalls 74.3 -> 39.2 M (RESULTS.md, section 9); records unchanged.
- Local store measured at the gates: 190,128 B static + 11,024 B stack (leaf 1.3.1), 210,272 B static with 38,736 B
  spare (round 2, leaf 1.3.4), 222,696 B static, 6,680 B under the 229,376 B limit (round 3, leaf 1.3.5) -
  `.unlazy/hevc/gates/leaf-1.3.1.md` G7, `leaf-1.3.4.md` G6, `leaf-1.3.5.md` G10. Round 4: 222,224 B static (code
  107,104 + data 816 + bss 114,304 by `spu-size` of the built program; the same measure gives round 3's 222,696 and
  round 2's 210,272), 472 B less than round 3; its stack bound is not written down outside the gate's build check
  (G1, passed).

## 7. The pixel SPU program (`hevc/ps3/spu_pixel/source/main.c`)

Per CTB, in raster order (`hevc_pjob.h` has the regions and why one pass is enough):

1. the carry of the CTB row above (prefetched one CTB ahead) into the window, the 4x4 maps and the CTB history;
2. reconstruction: the CTU record walked CU by CU; intra prediction from the window's unfiltered samples, inter
   prediction from reference windows already in the local store, residuals on top; the 4x4 maps (QpY, flags) and the
   BS map of the record;
3. deblocking of the region `[x0 - 4, x0 + S - 4) x [y0 - 4, y0 + S - 4)` (chroma - 2): its edges read and change only
   samples inside it, so its samples are final after one pass (vertical edges, then horizontal);
4. the carry for the row below out to main memory;
5. SAO of the region `[x0 - 16, x0 + S - 16) x [y0 - 5, y0 + S - 5)` (chroma: 16-aligned columns, rows - 3) from the
   deblocked window into an output buffer (SAO never reads SAO'd samples), written to the picture by one DMA list;
6. the window, the maps and the history move one CTB to the left.

- **Reference windows:** a planner walks the records ahead of the reconstruction, takes the inter prediction units in
  batches, merges the windows of a batch that read the same reference picture into common boxes, and asks for every
  box with one DMA list per plane into a 32 KB ring. Rows above / below the picture repeat its first / last row by the
  DMA list; columns beyond its left / right edge are filled with the edge sample once the box is there.
- **Arithmetic:** `px_kern.h` and the vector kernels (`px_mc.h` interpolation, `px_tr.h` transforms, `px_ip.h` intra,
  `px_dbk.h`, `px_sao.h`), every sample equal to the Mac model's `hevc_recon.c`, `hevc_inter.c`, `hevc_intra.c`,
  `hevc_tr.c`, `hevc_dbk.c`, `hevc_sao.c`.
- **Local store** at the gates: 232,936 B static + 5,456 B stack (leaf 1.4.1), 242,768 B + 5,536 B with 5,648 B spare
  (round 1, leaf 1.4.2), 245,736 B + 5,408 B with 2,808 B spare (round 2, leaf 1.4.3; the 8 KB reserve kept),
  245,376 B + 5,120 B with 3,456 B spare (the structural round, leaf 1.4.4) - `.unlazy/hevc/gates/leaf-1.4.1.md`,
  `leaf-1.4.2.md`, `leaf-1.4.3.md`, `leaf-1.4.4.md` (G8 each). The full local store is what stopped round 2 short of its
  goal (see [HISTORY.md](HISTORY.md)); the structural round reached its 20 % with kernel work (vector planar / DC
  intra prediction, angular four rows a turn, branch-free availability, SAO edge offset four rows at a time, chroma
  deblocking edges checked once for both planes) and a record ring halved to 8 KB, without overlays.
- **Alignment rule:** an SPU quadword load or store drops the low 4 bits of its address. A plain vector dereference 8
  bytes off alignment reads the quadword below on the SPU but the right bytes on the Mac. This was the CTB-16 bug of
  leaf 1.4.1 (SAO window loads at 8 mod 16, fixed with `px_ldu`); since then the Mac simulations run under clang's
  alignment sanitizer and the SPU emulator runs every feature stream (TESTING.md, sections 4 and 5).

**Bands** (`thevc_config.bands`): a picture can also be split into bands of CTB rows, one job each, run like WPP: a
band's job reads the carry of CTB `cx + 1` once the job above has finished CTB `cx + 3` of its row
(`above_prog_ea`). Measured on the console with the 1 + 5 split, bands were 5.6 % slower than whole pictures on
average over the real streams (RESULTS.md, section 3, M3 -> M4), so 0 (whole pictures) is the default; CtbSizeY 16
pictures always run whole.

## 8. Progress lines

Two kinds of 128-byte lines in main memory, put whole by DMA, polled by other SPEs:

| line | written by | when | read by |
|---|---|---|---|
| entropy (`hevc_eprog`: `rows`, `seq`) | the entropy job that completes a CTB row | after the last CTB of a row, once that row's TMVP motion DMA is complete; the program waits for the put as well, so a reader never sees a row before its motion | entropy jobs of a picture whose collocated picture is still being decoded (`col_prog_ea`): before fetching the collocated motion of CTB row y they poll until `rows > y` |
| pixel (`hevc_pprog`: `rows_y`, `rows_c`, `ctb_row`, `ctb_col`, `seq`) | the pixel job (whole picture), or the decoder thread as bands finish in order | per CTB as rows become final | pixel jobs that read a reference still being made (polled before each reference window); the band below (`above_prog_ea`) |

Rules (`tee_hevc.c` head comment, `hevc_ejob.h`):

- **Only follow running work.** A job gets a line to follow only when every job of the picture it waits for is sent and
  the one not answered yet runs at the head of its SPE's queue. What a waiting job waits for therefore always runs.
- **Time limits.** An entropy wait gives up after `prog_limit` (default 2 s of the 79.8 MHz decrementer,
  `HEVC_EPROG_LIMIT`) with `HEVC_ERES_TIMEOUT`; its outputs count for nothing and the PPU runs the slice segment again
  once the collocated picture is done (`thevc_stats.entropy_retries`). A pixel job whose progress wait gives up
  (`HEVC_PRES_TIMEOUT`) makes its picture run again as one whole job once its references are complete - the same
  samples again, so whoever followed its line read nothing wrong (`thevc_stats.retries`).
- **Stop.** When the decoder stops, every line of the pictures in flight is set to "complete" (`HEVC_EPROG_ALL`,
  `NO_PROG`), so no SPU waits for rows that will not come.

## 9. The scheduler (`hevc/ps3/source/tee_hevc.c`)

**Threads.** The app's feeding thread puts bytes into an input ring; the decoder's own PPU thread (priority 1000, 256 KB
stack) parses and schedules; the app's display thread takes pictures from the output queue. They talk through
single-writer rings and `thp_wake`; there is no lock. The decoder thread never waits busily: it waits in `thp_wait`
(an SPE's answer, a wake-up, a time limit) on one lv2 event queue.

**Dependencies** (never violated; the dispatch checks them):

- Entropy: a picture's slice segments one after the other, on the SPE that ran the one before when it is free; a
  picture's first slice segment once its records have room (reserved in decoding order: a younger picture takes room
  only while what the oldest may need stays free); every slice segment once its collocated picture's TMVP motion is
  complete or followable (section 8). Several pictures at a time on the entropy SPEs. A slice segment whose records
  outgrow the room its picture got runs again with `records_per_picture` (`thevc_stats.rec_grows`); the room follows
  what the stream's pictures took (1.5 times the most per byte of slice data and area, once 8 pictures of a kind are
  done: `REC_LEARN`).
- Pixel: once the picture's entropy work is done; references followed by their progress lines (section 8).
- The PPU parses ahead of the SPEs (up to `flight` = 8 pictures in flight), sends jobs before it parses on, and keeps
  two jobs per entropy SPE (`queue`) and one per pixel SPE (`pixel_queue`: a pixel job is long, a second one would wait
  behind it while another SPE idles). A picture whose next one cannot start yet is ended at once, so its pixel work
  need not wait.

**Buffers.** A picture buffer (planes, TMVP motion, both progress lines) is reference-counted: the DPB's hold, the
pictures in flight that read it (reference, collocated), the output queue and the app. It is reused only at 0. The
picture block is carved by the stream's own size (leaf 1.5.2): buffers of `max_width` x `max_height` make the block, a
smaller stream gets as many of its own size as fit (at most 24), so a decoder opened for 4K plays a 1080p stream with
a DPB of up to 16. At a size change (an IRAP picture of another SPS) the block is carved anew. Records, slice data and
jobs come from pools allocated in `thevc_open`; the next NAL unit is parsed only when what it may need is there, so
`hevc_dec` never meets a full pool.

**The adaptive split** (leaf 1.5.2, made steady in leaf 1.5.5, a swinging SPE since leaf 1.5.6 = 0.2.2). Each of the 6
SPEs runs one SPU thread group of its own and either program; `thevc_open` starts 1 entropy + 5 pixel SPEs. With
`fixed_split` 0 (the default):

| constant (`tee_hevc.c`) | value | meaning |
|---|---:|---|
| `SPLIT_SKIP` | 16 | the first inter pictures are not counted (an IDR and its first P / B pictures do not stand for the stream) |
| `SPLIT_MIN` | 48 | no look at the split before this many inter pictures |
| `SPLIT_EVERY` | 16 | decoded pictures between two looks |
| `SPLIT_GAIN` | 110 | a split one SPE away is tried only when it promises at least 10 % more pictures a second |
| `SPLIT_SETTLE` | 16 | pictures after a switch before its window starts |
| `SPLIT_WIN` | 32 | pictures (of one kind, no intra among inter) whose work rate a trial compares |
| `SPLIT_KEEP` | 103 | % of the work rate before that keeps a trial |
| `SPLIT_LOCK` | 1024 | pictures without a trial of that kind after its verdict |
| `SAT_BUSY` | 95 | (0.2.2) % busy: a side is saturated ... |
| `ROOM_BUSY` | 90 | ... and the other has room (at most this % busy): one SPE swings, as a trial |

**The model.** Running means per kind of picture (inter, intra) of the entropy SPU time and of the pixel SPU time with
its waits for reference rows, weighted by the share of intra pictures, predict the pictures a second of the splits one
SPE away (the slower side's); one that promises `SPLIT_GAIN` is tried.

**The swinging SPE** (0.2.2; `thevc_config.swing` 0, the default; -1 or the test flag `NOSWING` turns it off). Every
look also takes the busy shares of the entropy and of the pixel SPEs since the look before the last (`look_shares`;
none when an SPE switched in between). When one side is saturated (`SAT_BUSY`) and the other has room (`ROOM_BUSY`), a
split one SPE away is no answer - forest_4k30_50M with entropy round 3 is entropy-bound at 1 + 5 and pixel-bound at
2 + 4 at about the same rate (`hevc/baustein/README.md`) - so one SPE of the side with room (the one with the fewest
jobs) swings between the programs, as a trial. `swing_step` moves it, following the pictures that wait between the
sides (their entropy work done, their pixel work not begun):

- as a pixel SPE that has finished its job it turns to entropy whenever at most one picture waits (the other pixel SPEs
  keep up) and a slice segment waits for an entropy SPE;
- as an entropy SPE it stays there job after job until two pictures wait (then it finishes its job and turns back), or
  until no slice segment waits while a pixel job could go out;
- it changes after a job of its program (or after 2 ms without one) and holds one entropy job at a time (`spe_room`),
  so it can turn after that job.

The two sides then share the six SPEs as the stream asks, a fractional split between 1 + 5 and 2 + 4 (M20: 1.01 - 1.22
entropy SPEs on average on the streams that swung; RESULTS.md, section 6). While an SPE swings, the model proposes no
split one SPE away. A flush stops the swinging SPE (the load is measured anew). Its switches are counted, not logged
one by one (`thevc_stats.swing_switches`). The first rule (console 08:22, `ps3-hevc-20261202-082212.log`) turned to
entropy only when no pixel job at all could go out: forest_4k30_50M's swinging SPE then ran the entropy program 6 % of
its time, too little to relieve one entropy SPE that a picture keeps busy 41 ms against the pixel side's 177 ms with
its waits (`swing_step`'s comment; the trial's line in that log: 41.0 and 177.2 ms).

**The verdict** (0.2.2). A trial - a split one SPE away or a swinging SPE - is judged by the work rate of the side it
gives an SPE to: that side's SPU work over the wall time of `SPLIT_WIN` pictures of one kind (`split_use`; the window's
first picture left out, its work was done before the window), from `SPLIT_SETTLE` pictures after the switch, against
the same before the switch; at least `SPLIT_KEEP` % keeps it. While a side is the limit, its work rate is the pictures
a second times its work a picture: the same for a harder or an easier passage of the stream, more only when that side
gets more done. tee_hevc 0.2.1 compared all SPEs' use, which a passage with more pixel work raises while the entropy
side alone sets the pace. The log gives the rate in SPEs, e.g. for forest_4k30_50M in M20: "the swinging SPE 1 is kept:
the entropy work came to 1.12 SPEs, 1.06 before". In M20 15 of the 24 real streams got a swinging SPE - 12 kept, 2
undone (costa_1080p60_20M, elden_1080p60_20M), 1 not judged before its 240 pictures ended (elden_1080p60_20M_slower) -
no split one SPE away was tried, and every stream ended at `EPPPPP`.

**A switch**: the SPE gets no new jobs, finishes its jobs, is stopped (`thp_spe_stop`) and started with the other
program (`thp_spe_start`); its time is the decoder thread's from the stop to the end of the start.

- A logged switch (a split one SPE away) takes 0.6 - 0.8 ms: e.g. "SPE 1 runs the entropy program after 647 us (stop
  404 us, start 242 us)" (`hevc/results/ps3-hevc-20261202-030538.log`, blizzard_1440p60_35M); 570 - 819 us for the 12
  of M21 (`ps3-hevc-20261202-090606.log`).
- **The switches of a swinging SPE take longer.** The verdict lines of M20 (`ps3-hevc-20261202-090304.log`, "<n>
  switches, .. us each on average, the longest .. us" over the trial's window): 6 - 16 switches per window, 692 -
  10,216 us each on average (2,674 us over all 154), the longest 813 - 43,390 us; on the 4K streams 1,184 - 10,216 us
  on average. Over whole streams M20's 564 swing switches took 2,750 ms of the decoder thread, 4.9 ms each (per stream
  0.7 - 9.0 ms; the `SPEs ... at the end` lines). M21's windows: 717 - 15,589 us on average, the longest 62,600 us.
  Where the extra time goes is not measured yet: the log splits stop and start only for the logged switches.
- With 0.2.1 (M13) a trial was judged by all SPEs' use: the same log has a trial undone (the SPEs worked 71 % of the
  time, 77 % before) and trials kept (london_4k30_50M: 70 % against 65 %; london_4k30_50M_slower: 83 % against 68 %).
  tee_hevc 0.2.0 had no trials and decided from running means that included the first pictures: it moved
  costa_1080p60_20M to 2 + 4 and back (2 switches in `ps3-hevc-20261202-001747.log`) and lost 9.7 % against a fixed
  1 + 5 (RESULTS.md, section 3).

**Its log lines** (`hevc/baustein/README.md`, "Log lines", has them all), as M20 / M21 wrote them:

```
tee_hevc split: SPE 1 swings between the programs (a trial: the entropy SPEs were busy 100 % of the time, the pixel
  SPEs 76 %; inter pictures need 14.0 ms entropy, 50.3 ms pixel with its waits; the entropy work comes to 1.01 SPEs,
  the SPEs worked 78 % of the time)
tee_hevc split: the swinging SPE 1 is kept: the entropy work came to 1.05 SPEs, 1.01 before; the SPEs worked 82 % of
  the time, 78 % before; 8 switches, 692 us each on average, the longest 813 us; the entropy program 15 % of its time
tee_hevc split: SPE 4 stops swinging (the entropy work came to 0.96 SPEs, 0.99 before; the SPEs worked 64 % of the
  time, 67 % before; 10 switches, 2941 us each on average, the longest 23401 us; the entropy program 18 % of its time;
  the trial undone, no swinging for 1024 pictures; 10 switches, pixel now)
tee_hevc split: the trial of 2 + 4 is kept: the entropy work came to 0.92 SPEs, 0.83 before; the SPEs worked 61 % of
  the time, 59 % before
tee_hevc split: SPEs EPPPPP at the end, 40 switches (359071 us; 40 of a swinging SPE), entropy SPEs on average 1.1, 1
  carvings of the picture block
```

(M20: blizzard_1440p60_35M, costa_1080p60_20M, blizzard_1440p60_35M's close; M21: fireworks_4k30_50M; the lines are
wrapped here.) The test flags `TRYSWING` (every look tries a swinging SPE, `split_try` 2) and `NOSWING` set it up for
measurements (`hevc/ps3/source/th_test.h`).

**Failure handling.** An SPE that does not answer within `timeout_ms` (10 s) stops the decoder with an error;
`thevc_close` then ends the SPU threads by force. A job's error stops it too, the picture named. A broken stream ends
in an error, never in a hang (gate leaf-1.5.1 G10: 36 broken-stream runs on the Mac end in errors).

## 10. Memory at 4K

The decoder allocates everything in `thevc_open` (after the SPEs started) and nothing per picture. Set up for
3840 x 2160 with 12 picture buffers, the console log of 0.2.2 says (`hevc/results/ps3-hevc-20261202-090304.log`;
0.2.3 the same, `ps3-hevc-20261202-113407.log`; 0.2.1: 202152064 bytes, `ps3-hevc-20261202-030538.log`):

```
tee_hevc memory: 202152576 bytes (192.8 MB): pictures 12 x 13056256 (150.0 MB; smaller pictures: as many as fit,
at most 24), records 24.0 MB (a picture at most 8.0 MB), slice data 6.0 MB, input 6.0 MB + 3145792,
flights 8 x 464000 (3.5 MB), entropy jobs 64
MODULE memory: 205.6 MB free after the test's buffers; the decoder set up for 3840x2160 with 12 picture buffers takes
192.8 MB (10: 167.8 MB), 8.0 MB kept free (SPU thread groups, threads, the heap)
```

- The test app has 211.0 MB of user memory (second line of every console log). The decoder's default at 4K is 10
  buffers, 167.8 MB; the module test takes as many as fit while 8 MB stay free (12), because lv2 takes a 256 KB local
  store context from the user memory for each SPU thread group it starts - six at `thevc_open`, one more at every
  switch.
- **What the extra buffers buy.** With 10 buffers (tee_hevc 0.2.0, `hevc/results/ps3-hevc-20261202-001747.log`) the
  4K streams' decoder thread waited for a free picture buffer 6,975 - 15,957 ms of a 300-picture run. With 12 (0.2.1,
  `ps3-hevc-20261202-030538.log`) those waits are 159 - 719 ms on all 4K streams but london_4k30_50M_slower (9,797 ms);
  the thread then mostly waits for the pictures-in-flight limit, and the five pixel SPEs are busy 74 - 94 % of the wall
  time on the 20 and 30 Mbit/s 4K streams (`busy=` of their MODULE lines; 85 - 94 % but for one SPE on
  fireworks_4k30_20M).
- Memory per configuration of the building block: table in `hevc/baustein/README.md` (section "Memory").

## 11. Platform layer

`hevc/ps3/source/thp_plat.h` is TEE VP9's `tv9_plat.h` with other names (`tv9p_` -> `thp_`), plus several SPU programs
and SPEs started and stopped one by one. Implementations:

- `thp_plat_ps3.c`: PSL1GHT (the test app and the building block as it is now). One SPU thread group per SPE, all
  answers through one lv2 event queue that also carries `thp_wake`. At most 6 SPEs (`THP_MAX_SPES`: asking for a 7th
  froze the console).
- `hevc/mac/th_plat_mac.c`: the same PPU code on the Mac; every SPE is a worker process running the SPU program built
  with the stand-in SPU headers, main memory one shared mapping at a fixed address, mailboxes and answers through
  pipes, seeded random delays for other interleavings.
- Sony's Cell SDK (TEE Vanced's build): no implementation yet (`thp_plat_cell.c` after TEE VP9's `tv9_plat_cell.c`;
  `hevc/baustein/README.md`, "State").
