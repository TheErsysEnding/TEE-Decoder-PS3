# TEE HEVC building block 0.2.3 - integration guide (2 Dec 2026)

HEVC (H.265) Main on the PS3's SPEs behind an interface that follows TEE VP9's `tee_vp9.h` function by function
(`tvp9_` -> `thevc_`), so that TEE Vanced's player can drive it as it drives the VP9 block. This folder is made by
`hevc/baustein/make_baustein.sh` from the project's files: **do not edit the files here** - change the project's file and
run the script again. `tee_hevc.sha256` has the checksum of every file.

## What it decodes

- HEVC Main profile: 8 bit, 4:2:0, every Main tool except tiles and dependent slice segments (WPP, several slices a
  picture, AMP, transform skip, weighted prediction, scaling lists, PCM, lossless CUs, long-term references, CRA / BLA /
  RASL / RADL pictures), up to 4096 x 2304 (`max_width` / `max_height`, 1920 x 1080 by default).
- As Annex B bytes in any split (an elementary stream, a transport stream's payload), or as MP4 / MKV samples:
  length-prefixed NAL units, the parameter sets in the track's hvcC record (`thevc_config.hvcc`).
- **Refused** with an error (`thevc_error`), never garbage: Main10 and every other bit depth, 4:0:0 / 4:2:2 / 4:4:4 and
  the range extensions, tiles, dependent slice segments, a picture larger than the configuration, a stream whose DPB
  needs more than `pictures - 2` buffers. `thevc_probe` tells it from the parameter sets before a decoder is opened
  (`info.supported`, `info.why`).
- YouTube serves HEVC only in some places (and mostly VP9 / AV1); MP4 files of cameras and phones are HEVC Main or
  Main10 - Main10 is refused.

## State - what is checked and what is not

| | |
|---|---|
| Every output picture equal to the reference (ffmpeg's framemd5; VideoToolbox's where ffmpeg 9.0.2 is wrong: f08_ctu16, f11_culossless) and every decoded picture hash SEI matching, through this block's PPU code with the SPU programs as worker processes on the Mac | yes: all 54 test streams (30 feature streams, 24 real streams 1080p60 - 4K60 up to 50 Mbit/s), Annex B and length-prefixed: the default (1 + 5, the split following the load) set up for 3840 x 2160 (the picture block carved by the stream's size; f23_refs with its DPB of 9), the app holding 3 pictures; 1 + 1, 2 + 4 and 3 + 3 SPEs fixed (pictures' entropy following their collocated pictures' rows), in CTB-row bands with random delays of the SPEs, an SPE switching its program every 3 pictures, entropy waits giving up (the slice segments run again); size changes (f24_tiny / f05_b / f19_odd as one stream; 4K -> 1080p -> 4K in the 4K block); seeks (`thevc_flush`), also while a split is tried or an SPE swings; the split's trials and a swinging SPE forced at every look (`split_try` 1 / 2) - `node hevc/tools/check_module_mac.mjs all` |
| The same in RPCS3 (the PSL1GHT build, the real SPU programs) | yes: 5 streams (intra, B with TMVP and weights, 4 slices a picture, CRA, a real 1080p stream), 30 pictures each, set up for 3840 x 2160, on 2 + 2 SPEs fixed (`sh hevc/tools/rpcs3_run.sh module`) and on all six with an SPE switching its program every 8 pictures, every picture in CTB-row bands and MP4-like samples with an hvcC record (`rpcs3_run.sh modulex`), the timed pass played by the test's display thread (`PACED`), the picture buffers from the memory left. RPCS3's SPU compiler stalls make a job give up waiting now and then: the work runs again and stays exact (`retries`, `eretries`) |
| Broken streams | end in an error that names the picture, never a hang (36 runs of corrupted, cut and truncated streams on the Mac); unsupported streams (Main10, 4:2:2) refused with "unsupported" and no picture out |
| On the console | **0.2.3** (2 Dec 2026, `hevc/docs/RESULTS.md`; entropy round 4 `b01f841298bdb2bc`, pixel 1.4.4 `52213ae57d3139c2`, the programs in this folder): **54 of 54 streams exact** (13,222 pictures, every stream whole: `ps3-hevc-136-exact.log`). Stage 1 (11:28, `ps3-hevc-136-stage1.log`): every picture's records equal (`STAGE1 RECORDS EQUAL 13222/13222`), the entropy SPE 10.2 - 12.9 % faster a picture than round 3's on every real stream. Timed (11:34, 300 pictures a stream, `ps3-hevc-136-timed.log`), slowest stream (mean) per target: 1080p60 8M 127.5 (133.3), 20M 87.3 (99.4); 1440p30 10M 82.2 (83.4), 25M 58.2 (59.0); 1440p60 15M 85.5 (92.1), 35M 65.1 (70.7); 4K30 20M 38.9 (49.8), 50M 27.1 (35.3; london_4k30_50M 35.0); 4K60 30M 40.0, 50M 33.8 - every target up to 1440p60 35M and 4K30 20M at its rate; +4.8 % over 0.2.2 on the 24 real streams, +6.3 % on the six whose entropy side saturates (4K30 50M, 1440p30 25M). Paced (11:37, a display at the stream's rate, `ps3-hevc-136-paced.log`): no late picture up to 1440p60 35M and 4K30 20M; 4K30 50M 300 of 1194 late (forest 242, london_slower 42, fireworks 16, london 0), 4K60 282 and 284 of 298. **0.2.2** (tag `hevc-0.2.2`, entropy round 3 `b9423d10ee2306b4`): 54 of 54 exact (`ps3-hevc-20261202-091056.log`); timed (`ps3-hevc-20261202-090304.log`) 4K30 50M 26.1, 4K60 30M 39.0; paced (`ps3-hevc-20261202-090606.log`) 4K30 50M 376 of 1194 late; its swinging SPE +5.9 % on the six streams against 0.2.1 with the same programs (`ps3-hevc-20261202-081317.log`); a swinging SPE's switch takes 0.7 - 10 ms on average at 4K (the lv2 group stop and start in the decoder thread). 0.2.1 (02:31, pixel 1.4.2, entropy round 2): 54 of 54 exact (`ps3-hevc-20261202-023124.log`) |
| Compiles with PSL1GHT (ppu-gcc 13, `-Wall -Werror`) | yes, this folder alone - `node hevc/tools/analyze_module.mjs baustein` |
| Sony's Cell SDK (TEE Vanced's build) | **no platform file yet**: `thp_plat.h` has to be implemented with the SDK's names (`thp_plat_cell.c`, after TEE VP9's `tv9_plat_cell.c`: the same SPU thread groups, event queue, wake-up port and threads, plus SPEs started one by one with the program each runs, `thp_ea64`, `thp_mem_info`) and compiled on the build machine |
| Speed | per picture on one SPE (`RESULTS.md` sections 7 and 8): the pixel program 1.4.4 and the entropy program of round 4 - see the stage 1 and stage 2 tables there. The pixel side is the limit of most streams; the 4K30 50M streams keep the single entropy SPE busy 92 - 98 % of the time (`ps3-hevc-136-timed.log`), where a swinging SPE helps |

## What is in the folder

| file | what |
|---|---|
| `tee_hevc.h` | the interface; read its head comment first |
| `tee_hevc.c` | the decoder's PPU side: the input ring, the scheduler of the entropy and pixel jobs, the picture pool, the output queue, flush |
| `thp_plat.h`, `thp_plat_ps3.c` | what the decoder needs from the system, with PSL1GHT (the test application's). Sony's SDK: see above |
| `hevc_*.c`, `hevc_*.h`, `md5.*` | hevc/common: NAL units, parameter sets, slice headers, POC, RPS, reference lists, DPB, output order, the picture hash SEI (`hevc_dec.c` with pictures in flight), the job formats of the SPU programs (`hevc_ejob.h`, `hevc_pjob.h`, `hevc_rec.h`) and the code that makes the jobs. The rest of hevc/common (the parser, the pixel side) is linked because the decoder's synchronous mode refers to it; tee_hevc never runs it on the PPU |
| `thevc_spu_images.c` | the two SPU programs (spu_entropy, spu_pixel) as arrays, stripped: no symbols, no paths of the build machine; the script compares their loaded segments with the tested programs' |

Compile every `.c` file as C99 (`-std=gnu99`) with the folder on the include path; libraries: liblv2, librt, libm (PSL1GHT).
All names of the block start with `thevc_`, `thp_` or `hevc_`: nothing clashes with TEE VP9 (`tvp9_`, `tv9p_`) or the TEE
Decoder (`tdec_`). One decoder at a time: each takes the SPEs.

## Driving it from TEE Vanced's player

| the player wants | TEE HEVC |
|---|---|
| can it play this track | `thevc_probe(hvcc, size, 1, &info)`: 1 and `info.supported`, `info.width` x `info.height` within the configuration |
| open for a stream | `thevc_default(&c); c.max_width = ...; c.hvcc = ...; c.hvcc_size = ...; c.log = ...; d = thevc_open(&c, err, sizeof(err))` |
| feed a sample with its pts | `thevc_feed(d, sample, size, pts)`: 1 taken, 0 full (retry a little later), -1 never |
| next picture | `thevc_get_picture(d, &pic)`: 1, 0 none yet, -1 the end or an error |
| done with it | `thevc_release_picture(d, &pic)` |
| seek | release every picture, `thevc_flush(d)`, feed from a sync sample (an IRAP picture) |
| end of file | `thevc_end_of_stream(d)`, then pictures until -1 |
| close | `thevc_close(d)` - always before the app ends (the SPEs stop) |
| why it stopped | `thevc_error(d)` |

What is different from VP9:

- **HEVC reorders.** The pictures come out in output order (POC), each with the pts fed with its sample: B pictures come
  later than they were fed. `pic.decode_index` is the picture's place in decoding order, `pic.poc` its POC.
- **The parameter sets** of an MP4 / MKV track are in its hvcC record (`hvcC` box, `CodecPrivate` in MKV): give it at
  open. Samples may carry more parameter sets in band (hev1): the decoder takes them.
- **Starting anywhere**: the decoder starts at the first IRAP picture (IDR, CRA, BLA); pictures before it are dropped, so
  are the RASL pictures of a CRA it starts with (`thevc_stats.skipped`).
- **Draw from the block, do not copy**: `pic.y / u / v` with `pic.stride_y / stride_c`, or `pic.offset_y / _u / _v` into the
  picture block (`thevc_picture_memory`; `thevc_config.picture_memory` takes a 1 MB aligned block the app has mapped for
  the RSX). The planes are not packed; the picture is the cropped one (conformance window).
- **Hold at most 3 pictures**: a held picture keeps its buffer. A stream needs its DPB (5 - 6 pictures for YouTube-like
  4K, up to 16 for small pictures) + 2 buffers; the rest is room for pictures in flight and for the app.
- **Playing at the frame rate**: the test app's flag `PACED<ms>` plays the timed pass as such a player does - a display
  thread takes every picture while it holds fewer than 3, shows picture k at the start buffer (ms after the first picture
  came out) + k / fps and releases the one shown before - and counts the pictures that came out more than 1 ms after
  their deadline (`late`, the longest and the mean lateness, the mean latency from feed to screen, the start): what a
  start buffer buys and where a stream stutters.

## Threads and SPEs

- `thevc_feed` / `thevc_end_of_stream` from one thread, `thevc_get_picture` / `thevc_release_picture` from one thread (the
  same or another), `thevc_flush` / `thevc_close` while nothing is fed. The decoder runs one PPU thread of its own
  (priority 1000, 256 KB stack); it never waits busily (an lv2 event queue: the SPEs' answers, wake-ups).
- `thevc_open` starts `entropy_spes + pixel_spes` SPU threads (one group each; all six by default: 1 entropy + 5 pixel at
  the start) and `thevc_close` ends them. Close TEE VP9 and the TEE Decoder first: a 7th SPU thread froze the console.
- The split follows the stream's steady state (`fixed_split` 0, the default; 0.2.1): the decoder keeps, per kind of
  picture (inter, intra), running means of the SPE time a picture needs of the entropy program and of the pixel program
  with its waits for reference rows (the pixel side as it runs when it is the slower), and weighs them by the share of
  intra pictures. The first 16 inter pictures are not counted, and nothing is decided before 48 inter pictures are done
  - the first pictures (an IDR and its first P / B pictures) and IRAP pictures do not stand for the stream. Every 16
  decoded pictures it compares the pictures a second each split one SPE away would give (the slower side's); when one
  promises at least 10 % more, it is **tried**: the SPEs' use over the last 32 pictures (their work over the wall time
  and the SPEs; none of them intra, or all of them in an intra-only stream) is kept, one SPE
  finishes its jobs, is stopped and started with the other program (`thp_spe_stop` / `thp_spe_start`), and 16 pictures
  later the use of the next 32 decides - at least 3 % more keeps the trial, else the split goes back and no trial
  follows for 1024 pictures. A flush during a trial puts the split before it back. A switch costs about 0.7 ms of the
  decoder thread (console, 2 Dec: stop 0.4 - 0.6 ms, start ~0.24 ms). An SPU thread group of its own is destroyed and
  created again; lv2 takes the 256 KB of its local store context from the user memory while it starts: an app that
  allocates in another thread at that moment could take them - the SPE then starts its old program again, or the
  decoder goes on with one SPE fewer. With round 4's entropy program (0.2.3) one entropy SPE carries every target on
  average but 4K30 50M and 4K60 50M (stage 1: 1.01 and 1.33 entropy SPEs, `RESULTS.md` section 7); there it can become
  the limit, and a trial moves a second SPE to entropy - its pictures' entropy then runs side by side, each following
  its collocated picture's progress line.
- **A swinging SPE** (0.2.2, `swing` 0, the default): at every look the decoder also takes the SPEs' busy shares over
  the last 32 pictures. When one side is saturated (its SPEs busy at least 95 % of the time) and the other has room (at
  most 90 %), the model's split one SPE away is not the answer - for forest_4k30_50M with entropy round 3 (entropy
  41 ms a picture, pixel 175 ms with its waits) 1 + 5 is entropy-bound and 2 + 4 pixel-bound at about the same rate.
  Instead one SPE of the side with room swings, a trial like the others. It follows the pictures that wait between the
  sides (entropy work done, pixel work not begun): after a pixel job it turns to entropy whenever at most one picture
  waits and a slice segment waits for an entropy SPE; it stays on entropy job after job until two pictures wait, then
  goes back to pixel work (it holds one entropy job at a time, so it can turn after it). The two sides then share the
  six SPEs as the stream asks (a fractional split, e.g. 1.15 + 4.85). (Console 2 Dec 08:22, the first rule - turn to
  entropy only when no pixel job at all could go out: london_4k30_50M +9.3 %, but forest_4k30_50M's swinging SPE did
  entropy 6 % of its time and its trial was undone.) Its switches are counted (`thevc_stats.swing_switches`), not
  logged one by one; the verdict line gives their mean and longest time (the console showed 5 - 7 ms a swing switch at
  4K against 0.6 ms for the logged ones). `swing` -1 turns it off (test flag `NOSWING`).
- **Every trial is judged by the work rate of the side it gives an SPE to** (0.2.2): that side's work over the wall time
  of 32 pictures of one kind, after the trial against before; at least 3 % more keeps it. While a side is the limit,
  its work rate is the pictures a second times its work a picture - the same for a harder or an easier passage of the
  stream, more only when it gets more done. (0.2.1 compared all SPEs' use, which a passage with more pixel work raises
  while one entropy SPE alone sets the pace.)
- An SPE that does not answer within `timeout_ms` (10 s) stops the decoder with an error; `thevc_close` then ends the SPU
  threads by force. A broken stream ends in an error, never in a hang.

## Memory

`thevc_memory_size(&c)` bytes (the picture block included unless the app gives it), allocated in `thevc_open` after the
SPEs started, given back in `thevc_close`; nothing per picture. The log line "tee_hevc memory: ..." has the parts.

| max_width x max_height (defaults) | pictures | total | of it the picture block | with `pictures = 8` |
|---|---:|---:|---:|---:|
| 1920 x 1080 | 16 | 73.5 MB | 53.0 MB | 47.5 MB |
| 2560 x 1440 | 12 | 96.2 MB | 68.0 MB | 73.2 MB |
| 3840 x 2160 | 10 | 167.8 MB | 125.0 MB | 142.8 MB |
| 3840 x 2160, `pictures = 12` | 12 | 192.8 MB | 150.0 MB | - |
| 4096 x 2304 | 10 | 189.9 MB | 147.0 MB | 160.9 MB |

The 4K default: 10 picture buffers of 12.4 MB (planes, TMVP motion, the pixel and the entropy progress line), records
24 MB (a picture at most 8 MB: `records_per_picture`; a 4K picture of 50 Mbit/s needs up to 5 MB), slice data 6 MB,
input 6 MB + 3 MB for the NAL unit being put together, 8 pictures in flight x 0.45 MB of jobs. The room a picture's
records get while its entropy runs follows what the stream's pictures took (1.5 times the most per byte of slice data and
area, once 8 pictures of its kind - intra or not - are done; before that the old generous guess): at 4K 50 Mbit/s about
2 MB instead of 5.5, so the 24 MB pool holds more pictures in flight. A picture that needs more runs its slice segment
again with the most room (`thevc_stats.rec_grows`).

**At 4K the picture buffers limit the pictures in flight**: a 4K stream's DPB of 6 leaves 4 of the default 10 buffers for
pictures run ahead, the output queue and the app - the console's 4K streams waited for a buffer most of the time
(`wait_buffers`, 0.2.0: 7 - 16 s of a 300-picture run) while the five pixel SPEs worked 84 - 92 % of it. Every buffer
more (`pictures`, 12.5 MB each at 4K) lets one more picture run ahead; the module test sets its decoder up with as many
as fit while 8 MB of the user memory stay free for the SPU thread groups (lv2 takes a 256 KB context for each from the
user memory: six at `thevc_open`, one at every switch), the threads and the heap's growth - 12 in the test app
(211 MB; 11 with its MP4-like sample buffers), logged as "MODULE memory: ...". An app that leaves less than about 2 MB
free after `thevc_open` risks an SPE that does not start again at a switch. TEE Vanced keeps the default unless its
memory allows more.

**The picture block is carved by the stream's own size**: `pictures` buffers of `max_width` x `max_height` make the block;
a smaller stream gets as many buffers of its size as fit (at most 24) - in the 4K block 22 of 1440p, 24 of 1080p and
smaller. So a decoder opened for 4K plays a 1080p stream with a DPB of up to 16 (and more pictures in flight), no extra
memory. At an SPS change to another size (an IDR / BLA / CRA picture that starts a coded video sequence) the block is
carved anew: buffers of the new size that lie where pictures of the old size are still held (in flight, waiting for
output, with the app) come free as those are released; the new picture waits until the old ones it needs out of the
way are out (pictures the DPB only keeps as references go at the IDR itself). The log says each carving: `tee_hevc:
picture buffers for <w>x<h>: <n> of <bytes> ...`.

## The knobs (for measurements; the defaults are the measured best once the console has run them)

| field | what | test app flag |
|---|---|---|
| `entropy_spes`, `pixel_spes` | the split of the 6 SPEs at the start (1 + 5) | `AUTO<e>x<p>` |
| `fixed_split` | 1: the split stays (no switches) | `SPLIT<e>x<p>` |
| `switch_every` | an SPE switches its program every n decoded pictures, one more entropy SPE and back: the cost of a switch (`tee_hevc split` lines: stop, start, the first answer's latency) | `SWITCH<n>` |
| `col_wait` | 1: a picture's entropy waits for its collocated picture's to be done (default: it follows that picture's CTB rows, the entropy progress lines) | `COLWAIT` |
| `col_wait_ticks` | the entropy program's limit for one wait on a progress line (0: 2 s) | - |
| `bands`, `band_rows` | 0 (default, measured best on the console 2026-12-01 with the 1 + 5 split): a picture is one pixel job; 1: every picture in bands of CTB rows on several pixel SPEs (WPP-like); 2: intra pictures only. CtbSizeY 16 always whole (the pixel program's lag between bands is one CTB short there) | `BANDS<n>`, `ROWS<n>` |
| `split_try` | (tests) every look at the split tries, whatever the load says: 1 the split one SPE away, 2 a swinging SPE; the SPEs' measured use keeps or undoes it | `TRY`, `TRYSWING` |
| `swing` | 0 (default): a swinging SPE when one side is saturated and the other has room; -1 never | `NOSWING` |
| `flight` | pictures parsed and not complete (8) | `FLIGHT<n>` |
| `pictures` | picture buffers of the largest size in the block (smaller streams: as many of their size as fit, at most 24); the module test: as many as fit with 8 MB free (12 at 4K) | `PICS<n>` |
| `queue` | jobs an entropy SPE holds (2: the next one waits in its mailbox) | `QUEUE1` |
| `pixel_queue` | jobs a pixel SPE holds (1: a pixel job is long - a second one would wait behind it while another SPE idles, and the pictures following it could not start before it runs) | `PQUEUE2` |
| `ref_wait` | 1: a pixel job waits for complete references instead of following their progress lines | `REFWAIT` |
| `records_bytes`, `records_per_picture`, `slice_bytes`, `input_bytes` | the pools | - |

## How the work is split (tee_hevc.c's head comment has the rules)

- **Entropy**: one job per slice segment; a picture's slice segments one after the other (on the SPE that ran the one
  before), several pictures at a time on the entropy SPEs. A picture whose collocated picture is still being decoded
  starts once every slice job of that picture is sent and the one not answered yet runs; its jobs then follow that
  picture's entropy progress line (`hevc_ejob.h`: the program puts a 128-byte line after each CTB row once the row's
  TMVP motion is in main memory, and polls the collocated picture's line before it fetches a row of its motion). A wait
  that takes longer than 2 s gives up; the slice segment runs again once the collocated picture is done
  (`thevc_stats.entropy_retries`). Records are reserved in decoding order.
- **Pixel**: once a picture's entropy work is done; one job per picture (or per band). A job that reads a reference still
  being made follows its progress line (the SPU program polls it before each reference window) - sent only when the
  reference's jobs all run, so that what a running job waits for always runs. If an SPU's progress wait gives up (its spin
  limit), the picture runs again as one job once its references are complete: the same samples, the output stays exact
  (`thevc_stats.retries`).
- **The PPU** parses ahead of the SPEs (up to `flight` pictures), sends jobs before it parses on, and keeps two jobs per
  SPE so that an SPE does not wait for the PPU. A picture whose next one cannot start yet (no buffer, no slot in
  flight) is ended at once, and so is the picture of an MP4 / MKV sample at the sample's end: its pixel work need not
  wait for the next picture.

## Log lines

- `tee_hevc 0.2.3: <e> entropy + <p> pixel SPEs ...` and `tee_hevc memory: ...` at `thevc_open`;
- `tee_hevc: picture buffers for <w>x<h>: ...` at every carving of the picture block (the first picture, a new size);
- `tee_hevc split: SPE <k> pixel -> entropy (a trial: inter pictures need .. ms entropy, .. ms pixel with its waits, ..
  % intra; the SPEs worked .. % of the time; 1 + 5 -> 2 + 4)` when a trial begins (`(split_try)` when forced; `forced
  (switch_every)` for `SWITCH<n>`), `tee_hevc split: the trial of 2 + 4 is kept: the SPEs worked .. % of the time, .. %
  before` or `tee_hevc split: SPE <k> entropy -> pixel (the trial undone: the SPEs worked .. % of the time, .. % before;
  no trial for 1024 pictures; ...)` at its end, `(a flush during a trial: the split before it; ...)` at a seek;
  `tee_hevc split: SPE <k> runs the pixel program after .. us (stop .. us, start .. us)` when an SPE changed its program,
  `tee_hevc split: SPE <k>'s first pixel job after its switch answered .. us after it was sent, .. us of it its own time`
  (the program's start-up is the difference);
- `tee_hevc split: SPE <k> swings between the programs (a trial: the entropy SPEs were busy .. % of the time, the pixel
  SPEs .. %; inter pictures need .. ms entropy, .. ms pixel with its waits; the entropy work comes to .. SPEs, the SPEs
  worked .. % of the time)`, then `tee_hevc split: the swinging SPE <k> is kept: the entropy work came to .. SPEs, ..
  before; the SPEs worked .. %, .. % before; <n> switches, .. us each on average, the longest .. us; the entropy program
  .. % of its time` or `tee_hevc split: SPE <k> stops swinging (... the trial undone, ...)` (also `(a flush; ...)`); a
  trial of a split one SPE away ends with `the trial of 2 + 4 is kept: the entropy work came to .. SPEs, .. before; ...`
  or `... (the entropy work came to ..; the trial undone, not again for 1024 pictures; ...)`;
- `tee_hevc: picture POC .. (decode ..): entropy job .. gave up waiting (...)` when an entropy wait gave up;
- `tee_hevc waits: input .. ms, buffers .. ms, flight .. ms, pools .. ms, busy .. ms, ppu .. ms - <n> pictures decoded ...`
  and `tee_hevc split: SPEs EPPPPP at the end, <n> switches (.. us; <n> of a swinging SPE), entropy SPEs on average ..,
  <n> carvings ...` at
  `thevc_close`;
- `TEE HEVC stops: <why>` when it stops; after a time limit `tee_hevc state: ...` lines (every SPE's jobs, every picture
  in flight).

## Licences

GPL-3.0, as the repository TEE-PS3-Codecs it comes from (its `LICENSE` file: GNU General Public License, version 3).
The block contains no code of other projects.
