# TEE VP9 SPU Test

**Goal:** how far the PS3 can go with VP9. The target is 2560 × 1440 at 60 and at 30 fps (YouTube's VP9 formats 308
and 271), decoded on the SPEs like the TEE Decoder does with H.264.

- The HDMI output stays 1080p; the RSX scales the 1440p picture down.
- TEE's words: the maximum, however it turns out. After this: VP9 and H.265 at 1080p60.

This is the feasibility test, as TEE CABAC SPU Test and TEE Pixel SPU Test were for H.264: measure the two big parts on
the console before a decoder is built. German summary for TEE: `results/ERGEBNIS.md` (once there are results).

## Starting point: the TEE Decoder's numbers (H.264, console)

- **Tier 1 at 1080p60:** 1 CABAC + 3 pixel SPEs holds 60 fps up to 16 Mbit/s.
- **Pixel side:** 38–42 ms per 1080p picture on one SPE for the 16–20 Mbit/s test streams; about 30–33 ms for
  the YouTube stream.
- **CABAC:** 9.5–13.5 ms per picture at 16–20 Mbit/s.
- **SPEs in TEE Vanced:** the sound (`cellAdec`) takes 1 of the 6, so 5 are left for the picture.

## The task in numbers (estimates, not measured)

- **Pixel rates:**
  - 1440p is 3.69 Mpixel per picture, 1.78× 1080p.
  - 1440p60 is 221 Mpixel/s (1080p60: 124).
  - 1440p30 is 111 Mpixel/s, 0.89× of 1080p60.
- **VP9 per pixel, compared with H.264:**
  - Motion compensation filters luma and chroma with 8 taps; H.264 uses 6-tap luma and bilinear chroma. That is
    about 1.4× the MC work.
  - Transforms go up to 32×32, with ADST beside the DCT.
  - The loop filter is up to 16 samples wide, but on fewer edges.
  - Superblocks are 64×64, so flat areas get fewer and bigger blocks.
  - Altogether perhaps **1.1–1.4× per pixel**.
- **Pixel side per 1440p picture on one SPE**, tuned as far as the H.264 one: 30–42 ms × 1.78 × 1.1–1.4 ≈
  **60–105 ms**.
  - **1440p30** (33.3 ms per picture): 2–3 pixel SPEs.
  - **1440p60** (16.7 ms per picture): 4–6 pixel SPEs.
- **Entropy** (VP9's boolean decoder, its counterpart of CABAC):
  - The probabilities stay fixed within a frame and are adapted once after it, so each symbol costs less than
    with CABAC.
  - YouTube's 1440p60 VP9 is about 9–13 Mbit/s, about 20–27 KB per picture, but with 1.78× the blocks.
  - Estimate: 6–12 ms per picture, i.e. **1 SPE**. Tile columns are independent, so a second SPE or the PPU
    can share a frame.
- **Memory:**
  - A 1440p picture with borders is about 6.3 MB.
  - VP9 keeps up to 8 reference slots (YouTube uses 3: last, golden, alt-ref). With the pictures in flight that
    is about 10–12 pictures, 65–80 MB, plus the entropy stage's output ring.
- **Expected before measuring:**
  - **1440p30** should fit in 4 SPEs, like tier 1.
  - **1440p60** needs 5–7 SPE-equivalents. It may just work for typical YouTube content with all 6 SPEs, if the
    sound is decoded on the PPU instead of an SPE, and the PPU's two threads could take the entropy of some tile
    columns. The measurements decide.

## What YouTube's VP9 asks of a decoder

- **Format:** profile 0 (8 bit 4:2:0).
- **Frame structure:**
  - Superframes: a hidden alt-ref frame and a shown frame in one packet.
  - `show_existing_frame`.
- **Entropy:**
  - Tile columns (expected: 4 at 1440p).
  - Probability updates in the compressed header.
  - Backward adaptation after every frame, unless the stream sets `frame_parallel_decoding_mode`.
- **Prediction:**
  - Switchable interpolation filters (regular, smooth, sharp).
  - Compound prediction.
  - Motion vector candidate lists that also use the previous frame's vectors.
  - Ten intra modes.
- **Transforms:** `TX_MODE_SELECT`, DCT and ADST at 4, 8, 16 and 32.
- **Loop filter:** levels per segment, reference and mode.

The real stream's analysis (stage 1) shows which of these YouTube actually uses.

## Plan

1. **Test streams.**
   - `tools/make_streams.sh` encodes three sources YouTube-like with libvpx: 2-pass, 4 tile columns, alt-ref,
     backward adaptation. Each comes as 1440p60 at 12 Mbit/s and 1440p30 at 8 Mbit/s, in raw IVF, in
     `~/Library/Caches/tee-vp9-streams`.
   - In addition, a real YouTube 1440p VP9 stream from one of TEE's videos.
   - `tools/vp9_headers.py` lists what each stream uses: frame types, hidden frames, tiles, adaptation, filters,
     sizes.
2. **Mac reference:** an own VP9 decoder in plain C (`mac/`). Every frame is checked against ffmpeg. Everything
   after is compared with it.
3. **SPU entropy:** the boolean decoder and all syntax on one SPE, writing records like the CABAC SPE. Console:
   pictures per second on one SPE, and with the tile columns split over two.
4. **SPU pixel side:** prediction, inverse transforms and the loop filter for a whole 1440p picture per job.
   Console: ms per picture.
5. **Verdict:** 1440p30 and 1440p60, and how many SPEs each needs (and whether the PPU must help). If it fits,
   the decoder follows, built like TEE Decoder 1.x and joining its module.

## Stage 1 and 2: results (7 Nov 2026)

**Test streams** (`tools/make_streams.sh`, analysis `results/stream_headers.md` by `tools/vp9_headers.py`):
- 6 streams, 3150 shown pictures in all.
- **Per picture:** 24 KB at 1440p60 12 Mbit/s, 33 KB at 1440p30 8 Mbit/s.
- **Hidden alt-ref frames:** every 10th to 12th frame, about 100 KB each. At 1440p60 the decoder therefore
  decodes about 66 frames per second, not 60.
- **Tiles:** 4 tile columns everywhere.
- **Adaptation:** backward adaptation after every frame (`frame_parallel_decoding_mode` 0).
- **Not used:** no segmentation, no `show_existing_frame`.

**References** (`tools/make_refs.sh` → `refs/*.framemd5`): ffmpeg's own VP9 decoder and libvpx agree on every
picture.

**The Mac decoder** (`mac/vp9dec`): the parse stage writes records, the pixel stage reads them, as the SPEs will
work.
- `common/vp9_parse.c`, own code following libvpx's rules: headers, the boolean decoder, partitions, modes, motion
  vectors with the candidate search, coefficients, the backward adaptation.
- `common/vp9_recon.c`, own code: intra edges, inter prediction with edge replication, the transform block order,
  the loop filter frame loop.
- The arithmetic is libvpx's own, copied by script, never typed: the tables in `common/vp9_tables.c`
  (`tools/extract_tables.py`), the transforms, intra predictors, 8-tap convolution and loop filter in
  `common/vp9_refdsp.c` (`tools/extract_dsp.py`).

**Result: all 3150 pictures of all 6 streams equal to ffmpeg/libvpx** (`results/dec_*.txt`).

**The parse stage** (`mac/vp9parse`):
- Every tile ends with exactly 22 bits left.
- 400–800 KB of records per frame (blocks of 64 bytes plus coefficients; a compact form for the SPEs comes with
  stage 3).
- 4–10 thousand blocks, 9–15 thousand transform blocks and 20–41 thousand coefficients per frame.

**Mac times** (one core of an M5, plain C, six runs at once):
- Parse: 1.9–2.7 ms per frame.
- Pixels: 22–27 ms per frame, with libvpx's plain C pixel functions and a slow edge-clamping copy.

These say little about the SPE; stages 3 and 4 measure that.

## Stage 3: the entropy stage on the SPEs (7 Nov 2026)

**One parser source for the Mac, the PPU and the SPU** (`common/vp9_parse.c`):
- The SPU build (`ps3/spu/source/main.c`) defines `VP9_SPU` and its memory hooks, then includes the parser.
- **Mode info:** earlier blocks' mode info lives in a window (the superblock, 3 rows above, 3 columns to the left:
  as far as motion vector candidates reach) and in the 3 rows above the superblock row. No whole-frame grid.
  `vp9_nb` is 32 bytes per 8x8.
- **Records** (`vp9_dec.h`) are a front-to-back stream of 16-bit units, so the hash is the same on either byte order.
  - A block is a 16-byte head, 0–2 quadwords of vectors, then its transform data.
  - Nothing is patched afterwards. The loop filter's "skip" of inter blocks without residual is derived by the
    reader.
  - 233–338 KB per frame (was 400–800 KB).
- **Bool decoder:** a 32-bit window, as libvpx uses on 32-bit hosts.
- **Check:** the Mac decoder with this parser is still bit-exact on all 3150 pictures.

**The SPU program** (`ps3/spu/source/main.c`):
- **Local store:** 214 KB used, 47 KB stack.
  - Bitstream through a 4 × 4 KB DMA ring.
  - Records out through two 4 KB buffers.
  - Previous/current vectors per superblock by DMA: 768 bytes each, superblock-major in main memory.
- **Two SPEs per frame:** each takes half the tile columns, they swap their counts through main memory (double
  buffered by frame parity), and both adapt the probabilities identically.
- `mac/spu_sim` runs the same program on the Mac with stand-in headers. All 3502 frames match the reference
  (`vp9parse -r` → `refs/*.ref`: per frame size, record bytes, hash, blocks).

**The console app** (`ps3/`, `ps3/build.sh` → `TEE-VP9-SPU-Test.pkg`, title ID `TEEVP9SP1`). Per stream:
- A: 1 SPE, every frame's records hashed against the Mac's.
- B: 1 SPE without sending the records.
- C: 2 SPEs, half the tile columns each, checked like A.
- D: the PPU on the first 120 frames, the same C code.

Streams and references go to `/dev_hdd0/tmp/teevp9/streams` (`ps3/tools/upload.sh`); the log goes to
`/dev_hdd0/tmp/teevp9/vp9-*.log` (`ps3/tools/fetch_log.sh`). `tools/rpcs3_run.sh` runs a short check in RPCS3.

## Stage 3 on the console (7 Nov 2026, 1.0, `results/vp9-20261107-193521.log`)

- **Correctness:** all 3502 frames of the 6 streams equal to the Mac in every run (1 SPE, 1 SPE without sending,
  2 SPEs, PPU).
- **1 SPE:** 27–41 ms per frame (mean over all frames, hidden and key frames included), so 21.6–34.1 shown pictures
  per second.
- **2 SPEs:** 18–26 ms per frame, 35–50 pictures/s. The split gives 1.2–1.9×; synth's tile columns are unevenly
  loaded, and its SPEs wait up to 10 ms per frame for each other.
- **PPU:** 28–44 ms per frame, as slow as this first SPE version.
- **Key frames:** 70–356 ms. Sending the records costs nothing (DMA waits about 0.004 ms per frame).
- **Cost model** (least squares over all frames, R² 0.99):
  - 8.2 ms fixed per frame (window and vector bookkeeping per 8x8 and per superblock, 32-byte struct copies).
  - 5800 cycles per block (mode info, motion vector candidates, record head).
  - 180 cycles per bit (bool decoder, coefficient tokens).
  - This is a straight port of the C code; the tuned H.264 CABAC SPE did 9.5–13.5 ms per 1080p picture at 16–20 Mbit/s.
- **Needed:**
  - 1440p60 is about 66 frames/s with the hidden ones, so ≤ 15 ms per frame on 1 SPE: 1.8–2.4× faster than now
    (1.2–1.5× with 2 SPEs).
  - 1440p30 already fits on 2 SPEs (35–42 pictures/s).

## Console, 1.1 (7 Nov 2026, `results/vp9-20261107-201518.log`)

**Sound on the PPU** (TEE: use all 6 SPEs for the picture, so the sound must move off its SPE).
- **Setup:** 53 s of TEE-Karts intro v2, decoded on a PPU thread (`source/audio_test.c`):
  - FAAD2 2.11.2 for AAC-LC 128k 44.1 kHz (itag 140, what TEE Vanced plays via cellAdec).
  - libopus 1.5.2 for Opus 160k 48 kHz (itag 251).
- **Cost per second of audio:**
  - AAC: 11.5 ms (1.2 % of a PPU thread) alone; 15.8 ms with the other PPU thread busy and all 6 SPEs streaming
    19.3 GB/s.
  - Opus: 20.5 ms alone; 27.8 ms under the same load.
  - Two decoders at once: 16.7 / 28.4 ms each.
  - The slowest frame stays under 1.2 ms.
- **Load effects:** SPE memory traffic does not slow the PPU's decode measurably; the busy second hardware thread
  adds about a third.
- **Check:** the energy matches ffmpeg's decode on the Mac.
- **Verdict:** one PPU thread takes the sound with under 3 % of its time; all 6 SPEs can go to the picture.

**Entropy 1.1** (branch-free bool decoder with its state in registers for a whole block, quadword copies of window,
vectors and record heads, the 2-SPE split by tile bytes):
- **Speed:** 1.46–1.61× faster on 1 SPE.
  - 1 SPE: 17.0–28.4 ms per frame, 31.6–55.0 pictures/s.
  - 2 SPEs: 11.2–15.3 ms per frame, 58.7–83.2 pictures/s; the waits for each other are down to 0.9–2.7 ms.
- **Checks:** all 3502 frames equal in every run.
- **Cost model:**
  - fixed: 8.2 → 2.8 ms per frame
  - bits: 178 → 109 cycles each
  - blocks: 5823 → 5048 cycles each, now the largest share (47 %)
- **Fits now:** 1440p30 on 1 SPE, 1440p60 on 2 SPEs.

`tools/analyze_log.py` makes the per-stream table and the cost model from a log.

## Stage 4: the pixel side on one SPE (started 7 Nov 2026, app 2.0)

TEE's decision after 1.1: the entropy is enough for now (1440p30 on 1 SPE, 1440p60 on 2), the pixel side decides how many
SPEs 1440p60 needs.

**The pixel SPU program** (`ps3/spu_pixel/source/main.c`, 160 KB of local store). One frame per job, from the entropy
stage's records.
- **Pass 1, blocks in record order:**
  - Each 64x64 superblock is built in a local buffer. The row above comes unfiltered from the frame; the column to the
    left from the previous superblock's buffer.
  - Inter prediction fetches the 8-tap window (w + 7 by h + 7) by DMA list. Inside a reference's filled border it reads
    directly; farther out it goes row by row with clamping.
  - The superblock goes back by DMA list, with dummy elements over the buffer margins, and its loop filter mask
    (libvpx's `vp9_setup_mask`) goes to main memory.
- **Pass 2, the loop filter:** superblocks in raster order, as libvpx does after the whole frame.
  - The window is rows -8..63 by columns -16..63; the left 16 columns are carried over from the superblock before.
  - It is filtered with libvpx's `vp9_filter_block_plane_ss00/ss11` and written back; the last 16 columns go back with
    the next superblock.
- **Pass 3, reference frames only:** the 80 (luma) / 48 (chroma) sample borders are filled with the edge samples.
- **Arithmetic:** libvpx's plain C from `common/vp9_refdsp.c`, with 32-bit intermediates (`VP9_TRAN_HIGH_32`, as
  libvpx's 8-bit build). SIMD comes in the console rounds after the baseline.

**Checks:**
- `mac/spu_pixel_sim` runs the same program on the Mac. The first 30 frames of karts 1440p60 (26 pictures) are equal
  to ffmpeg.
- On the console (2.0), the entropy runs on SPE 0 and the pixels on SPE 2. The PPU compares every shown picture's MD5
  with ffmpeg's (`refs/*.framemd5`, uploaded with the streams).
- `limit.txt` in the stream folder caps the frames per stream (60 for the first plain C run).
- The stage 3 runs come back with a file `ENTROPY`, the sound test with `SOUND`.

### Console, 2.2 (7 Nov 2026, `results/vp9-20261107-211957.log`)

- **Correctness:** all 160 shown pictures (30 frames of each stream) bit-exact to ffmpeg; entropy on SPE 0, pixels on
  SPE 2.
- **Bugs found on the way:**
  - 2.0/2.1 were wrong on the console only. The border pass rewrote its DMA list for the next 16 rows while the
    previous PUTL still read it; RPCS3 and the Mac simulation complete DMA at once, so they could not show it.
  - crt1 does not clear .bss, so both SPU programs now clear their .bss and free stack at start.
- **Plain C baseline per 1440p frame (1 SPE):**
  - Key frames: 316 ms (residual 163, loop filter 82, intra 43).
  - Inter frames: 1219 ms, of which the 8-tap convolution takes 1109 ms (91 %; about 20 600 reference windows of
    172 000 cycles each). The rest: loop filter 68, residual 10, reference waits 17 ms.
- **Next:** SIMD in this order:
  1. The convolution, with copy / horizontal / vertical / 2D cases.
  2. The loop filter.
  3. The inverse transforms.
  4. Reference prefetch.

  Each kernel is self-tested against the C version on the SPU.

### Console, 2.3: SIMD (7 Nov 2026, `results/vp9-20261107-221819.log`)

- **New in 2.3:**
  - `ps3/spu_pixel/source/simd_mc.h`: the 8-tap convolution in SIMD. Copy / H / V / 2D by the subpel position, 16
    outputs per group, four products per `mpya`/`mpyhha`. The taps are doubled, so the clipped byte and its overflow
    flag come straight out of the 32-bit sums. Bit-exact with libvpx's `vpx_convolve8`.
  - `ps3/spu_pixel/source/simd_lpf.h`: libvpx's 12 edge filters (`vpx_lpf_*`) in SIMD, 16 lanes, vertical edges by a
    16x16 transpose. libvpx's loop filter code calls them through `VP9_LPF_OWN`, so the edge order stays libvpx's.
  - Reference windows: each prediction fetches only what its case needs. All windows of a block go out together, and
    the next inter block's windows are fetched while the current block computes (window arena 2 x 16 KB).
  - A self-test job (`PIXJ_SELFTEST`) runs first: 1440 convolution and 2400 edge filter cases against libvpx's C on the
    SPU. A kernel that differs is switched back to C for the decode (`PIXJ_C_MC`, `PIXJ_C_LPF`; files `C_MC`, `C_LPF`
    in the stream folder force it).
  - Local store: 218 KB of 256.
- **Results (60 frames per stream):**
  - Self-test: 0 of 1440 and 0 of 2400 cases differ; convolution 70.9x faster than C, edge filters 2.7x.
  - All 323 shown pictures bit-exact to ffmpeg.
  - Inter frames 63-102 ms (2.2: 1120-1278 ms over the same 30 frames, 12-18x faster). Convolution 10-16 ms (68-103x),
    reference waits 0.35-0.6 ms (2.2: 12-25 ms).
  - Loop filter 26-42 ms, only 2x faster: now the largest part. About 65 calls per superblock, each loading,
    transposing and storing, eat the SIMD gain.
  - Key frames 252-308 ms: residual 105-210 ms, intra 23-68 ms.
  - Block bookkeeping up to 16 ms per frame (karts): DMA lists and window descriptors are written field by field, and
    every store below 16 bytes is a read-modify-write on the SPU.
- **Next (round 2):** the loop filter per superblock in one vectorized pass, the inverse transforms in SIMD, DMA lists
  built with vector stores, then intra prediction.

### PS3 Fat, 2.4: SIMD round 2 (8 Nov 2026, `results/vp9-20261108-013235.log`)

- **New in 2.4:** the loop filter per superblock plane (one transpose for the vertical edges, 16 lanes = two 8x8 block
  rows/columns with their own filter and level, libvpx's order and its 16-pair level quirk), double-buffered in the
  window arena; the inverse transforms in SIMD (`tools/gen_itx.py` generates idct4/8/16/32 and iadst4/8/16 from libvpx's
  C; DC-only blocks take libvpx's `_1` shortcut); DMA lists and window descriptors written with quadword stores. The
  self-test checks 320 whole superblocks of loop filter and 2000 transform blocks against libvpx's C.
- **Run:** TEE's PS3 Fat, one stream (karts 1440p60, all 990 frames), without the reference files, so the app counted
  every picture as different. Self-test: 0 differences in all three kernels; the first 5 pictures' MD5s (in the log)
  equal ffmpeg's.
- **Same 59 inter frames as 2.3:** 93.1 -> 70.3 ms per frame. Residual 6.5 -> 1.3 ms, loop filter 41.1 -> 31.0 ms,
  block bookkeeping 14.9 -> 9.0 ms, masks/lists 4.9 -> 3.1 ms; convolution unchanged (16 ms). Key frame 308 -> 192 ms
  (intra, still C, 69 ms).
- **Whole stream:** inter frames 54.1 ms mean (median 65.7, 90 % < 80.3, 99 % < 133.8 ms).
- **Next:** the loop filter computes filter4, 8 and 16 for every lane of a 16-filter edge and selects afterwards
  (about 80 000 cycles per superblock); skipping the filters no lane takes is the next step there. Then the pixel side
  on several SPEs at once, which decides 1440p60.

### PS3 Fat, 2.4 full run (8 Nov 2026, `results/vp9-20261108-014732.log`)

- Package, all six streams and the reference files uploaded by FTP to the Fat (<IP>), each read back.
- **Correctness:** self-test 0 differences; all 323 shown pictures (60 frames per stream) bit-exact to ffmpeg.
- **Inter frames per 1440p frame, 1 SPE:** karts 70-72 ms (2.3: 93-98), mandel 54-55 (70), synth 47-49 (62-69).
  Key frames 82-192 ms (2.3: 252-308).
- **Where it goes:** loop filtering 16.5-23 ms plus 7.5-8.4 ms of DMA waits in pass 2 (the write-back takes about
  300 list elements per superblock, rows with gaps, and outlasts the filtering); convolution 10-16 ms; block
  bookkeeping 9-10 ms on karts; key frames: intra (C) 23-69 ms, residual 21-31 ms.
- **Estimate:** 1440p60 needs about 66 frames/s, so 4 pixel SPEs have about 60 ms per frame: mandel and synth fit,
  karts needs another 15-20 %.

### PS3 Fat, 2.5 to 2.8 (8 Nov 2026)

All four versions are bit-exact: self-test 0 differences, all 323 shown pictures equal ffmpeg's. Inter frames, 1 SPE,
ms per 1440p frame:

| Version | Change | karts | mandel | synth |
|---|---|---|---|---|
| 2.5 | edge kernel runs only the filters some lane takes; pass 2 writes whole rows back | 65-67 | 49 | 42-44 |
| **2.6** | **plane transposes in registers (8 -> 2 ms)** | **59-61** | **42** | **35-38** |
| 2.7 | two edge runs side by side; block heads unpacked once; pass-1 timers | 64-66 | 45-46 | 38-41 |
| 2.8 | pairs only for equal filter sizes; MFC queue and pair counters | 65-67 | 46 | 39-42 |

- **2.6 stays the fastest.** Its exact `simd_lpf.h` was rebuilt from the session's edit history (the same chain of
  edits reproduces today's 2.8 file byte for byte) and is kept in `ps3/spu_pixel/versions/simd_lpf-2.6.h`.
- **Why 2.7/2.8 lost** (the two builds' SPU code compared):
  - A single run now passes through two more function levels, and filter16 became its own function. Per run that
    means a 464-byte instead of a 288-byte stack frame, with 27 instead of 14 stack stores.
  - The pair function is 1254 instructions with a 912-byte frame and no per-run early exits.
  - Pairs save 20 % on two identical runs in the benchmark, but nothing on real frames. Even synth, with 90 % of its
    runs paired, filters 25 % slower than 2.6.
- **MFC queue:** never full. Issuing the reference windows costs 0.2-0.7 ms per frame, so the 3-9 ms of next-block
  preparation is SPU work: unpacking the head, planning windows, and two `memcpy` calls of the 80-byte block record.
- **Timers cost time:** per-window timers added 0.4-0.9 ms to pass 1, per-block timers 0.3-0.7 ms.
- **Pass-1 bookkeeping (2.6, everything not timed):** karts 14.5-15.4 ms per frame (~3800 cycles per block),
  mandel/synth 5-6 ms (~4300-4800 cycles per block). That is the largest part after motion compensation and the
  loop filter. The SPU code shows `memcpy`/`memset` calls, many scalar byte/word stores (each a quadword load, insert
  and store), and 64-bit address arithmetic (`__muldi3` in `sb_put_plane`).

### 2.9: pass-1 bookkeeping round (8 Nov 2026, `results/vp9-20261108-015717.log`)

**Result on the Fat:** bit-exact (self-test 0 differences, all 323 pictures = ffmpeg).

| Inter frames, 1 SPE | 2.6 | 2.9 | Bookkeeping per frame | Cycles per block |
|---|---|---|---|---|
| karts | 59.0-61.1 ms | **52.8-54.5 ms** | 14.5-15.4 -> 8.7-9.3 ms | ~3800 -> ~2300 |
| mandel | 42.3-42.4 ms | **39.8-39.9 ms** | 5.5-5.8 -> 3.2-3.4 ms | ~4700 -> ~2800 |
| synth | 35.3-38.2 ms | **33.0-35.7 ms** | 5.0-5.9 -> 2.9-3.6 ms | ~4400 -> ~2600 |

- **Key frames:** 168 ms (karts), 70-72 (mandel), 76-85 (synth).
- **karts60 now:** loop filter 19.9 ms, motion compensation 15.6, bookkeeping 8.7, masks 2.9, intra 1.9, I/O waits
  1.5, residual 1.3.
- **1440p60 estimate:** karts60 needs ~68 decoded frames/s (60 decoded per 53 shown).
  - Pixels: 4 pixel SPEs at 54.7 ms per frame (key frame included) give ~73/s, about 7 % margin.
  - Entropy: 2 SPEs give at most ~67/s (29.8 ms per frame on one), right at the line.
  - The real multi-SPE version decides.

The changes:

- The loop filter is 2.6's again, exactly (same function sizes as the 2.6 build).
- **Block records:** a block's head and vectors stay the 1-3 quadwords they arrive as; fields are extracted in
  registers. No more `memset`, ~20 read-modify-write field stores or two `memcpy` calls per block.
- **Pass-1 loop:** the block code is inlined into pass 1, so its registers are saved once per frame instead of once
  per block. Counters and timers live in registers until the frame ends.
- **Window planner:**
  - It is a leaf: windows outside the filled border are noted and built afterwards. It saves 20 instead of 43
    registers.
  - It uses 32-bit addresses from a per-job table, and 16-bit multiplies (one instruction instead of five).
  - 8x8+ and sub-8x8 blocks take separate paths.
- **Mode info:** the loop filter masks' mode info is one shuffle and one store; the 8x8 pointer grid takes two vector
  stores per row.
- **Detail timers:** per-block timers sit behind `PIX_DETAIL_TIMERS` (off). The 2.6-style split (inter, intra,
  residual, waits, masks) stays.

## Stage 5: the whole decoder on 6 SPEs (app 3.0, uploaded to the Fat, sha fa2f79227860)

- **Split:** entropy on SPUs 0 and 1 (half the tile columns of a frame each, two frames ahead); pixels on SPUs 2..5,
  each decoding whole frames, up to 4 frames at once.
- **Row-progressive pixel jobs:**
  - The entropy SPEs report where every superblock row of a tile starts in their records (`vp9_job.rowoff_ea`).
  - The PPU copies the records into superblock-row order, each row tile by tile, each tile part after a copy of its
    tile record. The records themselves are unchanged.
  - The pixel SPU loop filters row r - 1 once row r is reconstructed (libvpx's order: row r's intra prediction used
    row r - 1's unfiltered bottom row). It fills the borders of the rows that are final and writes a `pix_prog` with the
    final luma/chroma row counts. The next filtered row still changes the 8 rows above.
- **Waiting:** before every reference window, the planner checks that the reference frame's rows are final. If not,
  `plan()` waits for that frame's progress. A prefetch does not wait; the block plans again when it comes.
- **Two runs per stream:**
  - A check run with one pixel SPU: records against the Mac's, every shown picture's MD5 against ffmpeg's, and a
    per-frame checksum over all final pixels as they go out.
  - A timing run with four pixel SPUs: wall clock only, and every checksum must equal the check run's, which catches
    errors between the SPEs.
- The Mac pixel simulation still compiles but needs superblock-row-ordered records to run.

### Console, 3.0 (8 Nov 2026, `results/vp9-20261108-024325.log`)

- **Check run** (entropy on 2 SPEs, pixels on 1): all 323 pictures = ffmpeg, all records = the Mac's. The
  superblock-row order and the row-progressive pixel SPU are right.
- **Timing run** (entropy 2 + pixels 4, 60 frames), steady state from frame 11, shown pictures per second:

| Stream | Pictures/s | Realtime |
|---|---|---|
| karts 30 | 45.4 | 1.51x |
| karts 60 | 46.6 | **0.78x** |
| mandel 30 | 62.8 | 2.09x |
| mandel 60 | 69.5 | 1.16x |
| synth 30 | 67.5 | 2.25x |
| synth 60 | 78.0 | 1.30x |

- **Checksum mismatches** (13-31 of 60 per stream): an artifact of the checksum. It summed the left border columns of
  each row's first superblock, which hold the buffer's previous frame. The evidence:
  - key frames mismatched;
  - wrong frames did not propagate to the frames that reference them.
- **karts60:** every 9th frame is a hidden alt-ref frame of ~10x the data (108 ms on one SPE). The next three frames
  wait 50-64 ms each for its rows, so 9 frames take ~180 ms (~50 frames/s). Splitting the big frames over two SPEs
  would bring karts60 to ~71 frames/s (estimate).
- **Under load:** a frame costs +6-9 ms of memory contention.
- **3.1** (uploaded, sha 41269c5f739b, limit 300 frames):
  - the checksum skips the left border;
  - MD5 covers the first 60 pictures, checksums cover all;
  - the frame buffer is logged per frame.

### Console, 3.1 (8 Nov 2026, `results/vp9-20261108-025120.log`): bit-exact on 6 SPEs, 300 frames per stream

- **Bit-exact:** all checksums of the timing run (4 pixel SPUs) equal the check run's (300/300 per stream); the first
  60 MD5s equal ffmpeg's; all records equal the Mac's. The 3.0 mismatches were the checksum's stale border bytes.
- **Verdict** (steady state from frame 11, shown pictures per second):

| Stream | Pictures/s | Realtime |
|---|---|---|
| karts 30 | 48.4 | 1.61x |
| mandel 30 | 58.0 | 1.93x |
| synth 30 | 68.1 | 2.27x |
| karts 60 | 45.2 | **0.75x** |
| mandel 60 | 65.0 | 1.08x |
| synth 60 | 71.3 | 1.19x |

  1440p30 works for all streams; 1440p60 works for mandel and synth (just), not for karts.
- **Losses per frame on a pixel SPU** (karts60 / mandel60 / synth60):
  - Memory contention: +3.9 / +5.9 / +6.1 ms.
  - Waits for reference rows: +15.3 / +4.0 / +6.4 ms. For karts, 86-95 % of the waits fall on the three frames after
    each hidden alt-ref frame (104.5 ms alone).
- **Limits for karts60:**
  - Pixels: even with no waits, 4 pixel SPUs reach ~61 frames/s (0.92x).
  - Entropy: at most ~67 frames/s, exactly the ~67 needed.
  - Realtime needs ~15 % faster pixels, hidden alt-ref stalls and some entropy headroom.

### 3.2: pixel round (for the PS3 at .161, sha e2804a54104d)

- **Intra prediction in SIMD** (`simd_ipred.h`): all 10 modes in all 4 sizes.
  - The directional modes build an edge array; each row is a 16-byte window of it that moves by a fixed step per row.
  - DC/V/H/TM fill directly. AVG2 = `avgb`, AVG3 = `avgb(b, ~avgb(~a, ~c))`.
  - The edges are copied and filled with quadwords instead of `memcpy`/`memset`.
  - The self-test checks 4000 cases against libvpx's C; C is the fallback (file `C_IP`).
- **Loop filter version 2** (next to version 1):
  - A direction's runs are listed first, then filtered in one loop with the filter inlined per size: rows in
    registers, no call and no stack access per run.
  - The self-test times both versions on the same 320 superblocks and checks both against C; the PPU picks the faster
    (file `LF_OLD` forces version 1).
- **Local store:** the records ring is 4 x 2 KB, which leaves 17 KB of stack (the deepest path needs ~6 KB).

### PS3 at .161, 3.3 (8 Nov 2026, `results/vp9-20261108-034252.log`)

- **Bit-exact:** all checksums 300/300, the first 60 MD5s and all records equal; intra SIMD self-test 0 of 4000
  differ (5.6x C); loop filter version 2 in use.
- **Per frame alone, 3.1 -> 3.3, karts60 / mandel60 / synth60:**
  - alt-ref frames: 104.5 -> 93.6 / 59.0 -> 56.7 / 45.1 -> 42.5 ms
  - normal frames: 50.9 -> 47.9 / 42.6 -> 41.2 / 35.2 -> 33.4 ms
  - key frames: 167.6 -> 132.5 / 72.3 -> 55.9 / 82.5 -> 63.2 ms
- **Realtime factor** (steady, shown pictures):

| Stream | 3.3 | 3.1 |
|---|---|---|
| karts 30 | 1.73x | 1.61x |
| mandel 30 | 2.00x | 1.93x |
| synth 30 | 2.35x | 2.27x |
| karts 60 | **0.81x** | 0.75x |
| mandel 60 | 1.11x | 1.08x |
| synth 60 | 1.23x | 1.19x |

- **Limits now:**
  - Pixel SPEs are 87-95 % busy; karts60 waits 12.5 ms per frame for reference rows (after the 93.6 ms alt-refs).
  - Entropy SPEs are 79-97 % busy: synth30 is entropy-bound, and karts60's entropy reaches at most ~69 of the ~67
    frames/s needed.
  - The row-above prefetch saved only ~0.3 ms per frame.

### 3.4: alt-ref on 2 SPEs (sha 0782b4f2ec61)

- **Big frames as a pipeline over two pixel SPUs** (alt-ref = not shown, key, intra-only):
  - Part A (`PIXJ_PART_REC`) runs pass 1 and, after each superblock row's write-back and masks, puts the rows done to
    its own progress line (`rec_ea`).
  - Part B (`PIXJ_PART_LF`) loop filters superblock row k once row k + 1 is reconstructed, fills the borders and puts
    the final rows to the frame's progress, as one job does.
  - Both use the task's mask buffer (per task now, not per SPU), so A's SPU can start the next frame while B finishes.
  - The queue holds A before B, and B before every later frame, so every wait ends.
  - The checksum is the parts' lane-wise sum, equal to one job's.
- **Two timing runs per stream:** whole frames (as 3.3), then split. The table shows both realtime factors ("whole",
  "split"); the per-frame log lines are `mw` and `mt`.
- **Expected:** karts60's alt-ref done in ~68 instead of ~94 ms, ~0.9x. The cost is B's SPU waiting for A most of the
  time, which may eat the gain while the pixel SPUs are busy.

### PS3 at .161, 3.4 (8 Nov 2026, `results/vp9-20261108-040703.log`)

- **Bit-exact:** checksums 300/300 in both timing runs of every stream; the first 60 MD5s and all records equal.
- **Realtime factor, whole frames -> split:** karts30 1.72x -> **1.85x**, mandel30 1.99x -> **2.07x**, synth30
  **2.35x** -> 2.31x, karts60 0.81x -> **0.88x**, mandel60 1.11x -> **1.14x**, synth60 **1.23x** -> 1.20x.
- **Big frames, karts60:** sent -> done 98.7 -> 75.8 ms; part B works 26.4 ms and waits 41.4 ms; the 3 frames after
  wait 110.8 -> 19.9 ms for its rows.
- **synth's big frames have almost no loop filter** (~2-3 ms): its part B waits ~40 ms for 3 ms of work and takes an
  SPU from the other frames, so synth is ~2 % slower split. A split rule by filter work would keep its whole-frame result.
- **karts60 now:** pixel SPEs 96 % busy at ~67 ms of SPU time per frame (59 the frame, ~8 the waiting part Bs): ~59
  frames/s of the ~67 needed. Entropy (15.1 ms per frame) tops out at ~66. Realtime needs ~11 % off the pixels and
  ~2 % off the entropy.

### 3.5: pixel round, loop filter version 3 (sha 615a1bff9be8)

- **Loop filter version 3** (`simd_lpf.h`):
  - The 16-byte groups of an edge line are independent; version 3 takes two neighbouring runs at a time, with no
    branches between them.
  - Per lane a code (none / 4 / 8 / 16) and a level; the thresholds come from 64-byte tables by `shufb`;
    hev_thr = level >> 4.
  - A pair takes its largest filter size; filter16 runs in one helper (`lf3_f16`) after the pair's stores, as its lanes'
    rows in memory are still the originals.
  - The self-test checks versions 2 and 3 on the same 320 superblocks against libvpx's C and times them; the PPU uses
    the faster exact one (file `LF_OLD`: version 2). Version 1 is gone for room (`versions/simd_lpf-3.5-with-v1.h`).
- **Stack:** libvpx's C convolution (the self-test's reference) does unscaled blocks 16 rows at a time (a 64 x 23
  buffer, the same output), down from 8.6 KB + 4 KB of stack. Deepest path ~5.7 KB of 7.7 KB free.
- **Split rule:** a big frame is split only when the last big frame's loop filter and borders took >= 8 ms (file
  `SPLIT<n>`). Three timing runs per stream: whole, every big frame split, by the rule (table "whole", "split",
  "rule"; log lines `mw`, `ms`, `mt`).
- **More numbers:** pass 2's DMA waits, edge counts per frame, version 3's cycles per pair in the bench.

### PS3 at .161, 3.5 (8 Nov 2026, `results/vp9-20261108-043228.log`)

- **Bit-exact** in all three timing runs; the 16-row C convolution reference is exact (1440 cases).
- **Loop filter version 3 is exact but slower:** 6.35 vs 5.79 ms (version 2) on the self-test's 320 superblocks, so the
  decode keeps version 2. Per run in the bench it is ~1.2-1.9x faster (pair / 2: 161 / 248 / 288 / 578 cycles for none
  / 4 / 8 / 16 against 303 / 467 / 481 / 686), but real edges are sparse (karts60: ~46 of 192 possible runs per
  superblock), so a pair often carries an empty or smaller neighbour.
- **Pass 2 at karts60** (19.1 ms a frame): filtering 12.5, transposes 2.1, DMA waits 2.7, rest 1.8 ms; ~940-1360 cycles
  per run in the real decode, listing included.
- **Realtime, whole / every big frame split / by the rule:** karts30 1.72 / 1.85 / 1.84x, mandel30 1.99 / 2.07 / 2.07x,
  synth30 2.34 / 2.31 / 2.34x, karts60 0.81 / 0.88 / 0.88x, mandel60 1.11 / 1.13 / 1.13x, synth60 1.23 / 1.20 / 1.22x.
  The rule splits 6 instead of 32 synth frames and keeps its whole-frame result.
- **The bigger reserve:** a split's filtering SPU waits ~41 ms per karts60 big frame, 4.8 ms of SPU time per frame on
  average (~7 % of the pixel SPUs). The streams have 4 tile columns, which VP9 reconstructs independently: split big
  frames by tile columns instead (both SPUs reconstruct and filter their half; only the loop filter's seam needs a
  handover per row).

### 3.6: frames split by tile columns (sha 067cc58ec694)

- **A frame on two pixel SPUs by tile columns:** job A (`PIXJ_HALF_A`) decodes the tile columns left of `job.seam`
  (the middle tile column's start, superblock column 20 with 4 tile columns), job B (`PIXJ_HALF_B`) the rest.
  - Reconstruction is independent: VP9 takes nothing across a tile column boundary for prediction (left is unavailable
    at a tile start, above-right never leaves the block).
  - Each filters its columns. Across the seam the order is libvpx's raster order: B's row k after A's row k (B's first
    superblock reads A's last one's filtered columns -16..-1); A's row k after B's row k - 1 (the seam's vertical edge
    changed the 8 columns left of it). Each half puts its filtered rows to its own line (`rec_ea`) and waits for the
    other's (`peer_ea`).
  - B, last in every row, fills the borders and puts the frame's progress.
  - The PPU writes A's records (its tiles' parts, row by row) and B's after them into the task's buffer; the counters
    of both jobs add up (the checksum too).
- **Four timing runs per stream:** whole frames; big frames split into passes (the 3.5 rule); big frames split by tile
  columns; every frame split by tile columns (table "whole", "passes", "tiles", "t-all"; log lines `mw`, `mp`, `mt`,
  `ma`).
- **Loop filter version 3 removed** (`versions/simd_lpf-3.5-with-v3.h`): 22.6 KB of stack room, the deepest path ~5.7 KB.

### PS3 at .161, 3.6 (8 Nov 2026, `results/vp9-20261108-052544.log`)

- **Realtime, whole / passes (rule) / big frames by tiles / every frame by tiles:** karts30 1.72 / 1.85 / **1.96** /
  1.87x, mandel30 2.00 / **2.07** / 2.02 / 1.71x, synth30 2.35 / 2.35 / **2.36** / 2.13x, karts60 0.81 / 0.88 /
  **0.95** / 0.87x, mandel60 1.11 / **1.14** / 1.13 / 0.95x, synth60 1.23 / 1.23 / **1.26** / 1.12x.
- karts60's big frames: sent -> done 98.4 -> 55.7 ms (passes: 75.8); halves 50.3 / 50.3 ms of work, 6.5 ms of waits.
  mandel's halves wait ~20 ms for each other (row coupling); synth's are uneven (17 / 31 ms of work).
- **Checksums of the split frames differ, exactly those:** the frames predicted from them all match, so the cause is
  bytes nothing uses - the checksum summed the rows below the picture (1440..1471 of the 1472 aligned), where a half's
  superblock buffer leaves different stale bytes; the bottom border overwrites them.

### 3.7 (sha 6be80d2a98bb)

- **Checksum over the picture only** (`csum_rows`: no rows below it, no whole quadwords right of it).
- **Tile check run:** every frame split by tile columns, the first 60 pictures' MD5s against ffmpeg's and every
  checksum against the check run's.
- **Even seam:** the tile column start that splits the records' bytes most evenly (may be 1 : 3 tile columns).
- **Lazy filter (`PIXJ_HALF_LAZY`):** a half no longer waits each row for the other; it reconstructs on and the loop
  filter catches up when the other half lets it (row k's filter touches rows k - 1 and k only; row k + 1's prediction
  reads row k unfiltered).
- **Five timing runs:** whole; big frames by tiles at the middle; at the even seam; even seam + lazy; every frame so
  (table "whole", "t-mid", "t-bal", "t-lazy", "t-all"; log `mw`, `mm`, `mb`, `mt`, `ma`).

### PS3 at .161, 3.7 (8 Nov 2026, `results/vp9-20261108-054031.log`): the tile split is exact

- **Exact:** the tile check run (every frame split, even seam, lazy filter) has the first 60 pictures equal to
  ffmpeg's and no checksum differing in all 6 streams; all five timing runs 300/300 ("6 streams, 0 differences"). 3.6's
  differences were the rows below the picture only.
- **Realtime, whole / big by tiles at the middle / at the even seam / + lazy / every frame:** karts30 1.72 / 1.95 /
  **1.96** / 1.93 / 1.69x, mandel30 2.00 / **2.02** / 2.01 / **2.02** / 1.63x, synth30 2.35 / **2.36** / **2.36** /
  2.34 / 1.96x, karts60 0.81 / **0.95** / **0.95** / 0.93 / 0.80x, mandel60 1.11 / 1.13 / 1.13 / **1.14** / 0.94x,
  synth60 1.23 / **1.26** / **1.26** / 1.24 / 1.01x.
- The even seam picks 3 : 1 tile columns for most of synth's big frames (fewer waits, the same factor); the lazy filter
  halves mandel's waits but its followers get their rows later, so it gains little (karts loses 0.02x).
- **Best:** big frames by tile columns at the even seam, the filter row by row.
- **karts60 now:** entropy and pixel SPEs both 93 % busy; the entropy (15.1 ms a frame) tops out at ~66 of the ~67
  frames/s needed, the pixels at ~68 - the entropy is next.

### 3.8: entropy round, part 1 (sha 87adedeb2ad1)

- **Where the entropy goes** (regression over 3.7's 1800 frames): karts60 per frame and SPU ~6 ms for the bits, ~6 ms
  for the blocks, ~3.5 ms fixed; headers, adaptation and count swap together only ~1 ms (1.1's log) - it is the tiles.
- **Context bytes by quadword** (`vp9_parse.c`, SPU only: `ctx_any`, `ctx_set`, `ctx_set_vis`): the above/left
  non-zero contexts of every transform block, the partition contexts and a skipped block's context clearing are one
  load, one select and one store instead of byte by byte (a byte store is a read-modify-write on the SPU); the block's
  mode info is cleared as 4 quadwords. `decode_block` calls no memset any more.
- **Entropy timers:** per frame and SPU the blocks' mode info (with the vector candidates), tokens, the rest (records,
  window), and the tiles, count swap, adaptation (log per SPU and stream; per frame in the `mt`/`md` lines).
- **Deeper queues:** a second timing run lets the entropy run 3 frames ahead (not 2) with 7 records buffers (not 5).
- **Memory:** the frames' arena is sized for the frames taken (limit.txt), not the whole file.
- **Timing runs:** 3.7's best (big frames split by tile columns at the even seam) with the old queues and the deeper ones
  (table "queues2", "queues3"; log `mt`, `md`); the check run and the tile check run stay.

### PS3 at .161, 3.8 (8 Nov 2026, `results/vp9-20261108-060049.log`)

- **Exact** (records = Mac, MD5 60/60 in both check runs, all checksums 300/300).
- **Entropy per frame** (the slower SPE): karts60 15.07 -> **13.80 ms** (-8 %), karts30 14.58 -> 13.43, mandel60
  11.63 -> 10.91, synth60 11.68 -> 11.07 ms - the quadword contexts.
- **karts60 per SPU and frame:** modes (with vector candidates) 6.54, tokens 3.75, the blocks' rest 0.64, partitions
  and DMA 2.04, count swap 0.64, adaptation 0.15 ms - the mode info is half of the tiles' time.
- **Uneven tile split** between the entropy SPEs (by bytes, not time): synth 10.7 / 5.8 ms, mandel 7.5 / 9.2 ms; the
  faster waits in the count swap (up to 5 ms).
- **Realtime, 3.7 / queues 2 / queues 3:** karts30 1.96 / 2.00 / **2.06**x, mandel30 2.01 / **1.99** / 1.96x, synth30
  2.36 / 2.39 / **2.43**x, karts60 0.95 / 0.95 / 0.95x, mandel60 1.13 / **1.11** / 1.10x, synth60 1.26 / 1.24 /
  **1.28**x.
- **karts60 is pixel-bound now** (pixel SPEs 96 %, entropy 86 %): 61.9 ms of pixel SPU time per frame (both halves of
  split frames) caps 4 SPEs at 64.6 of the 67 frames/s needed - ~2.2 ms (4 %) short; the loop filter masks (libvpx's
  C `vp9_setup_mask`) take 3.7 ms a frame.

### 3.9: masks round (sha 202e237fd5be)

- **Loop filter masks block by block** (pixel SPU `mask_block`, `sb_masks_end`): libvpx's `vp9_setup_mask` walked the
  superblock's partition tree at its end with a call per block and variable 64-bit shifts (3.7 ms a frame at karts60).
  Now each block ORs its masks in as it is decoded, into 32-bit halves (rows 0..3, 4..7): a block spans both only when
  8 rows high (then at row 0), and a shift by its column never carries into the next row; chroma when it starts on an
  even row and column (libvpx: `build_masks` there, `build_y_mask` elsewhere). `vp9_adjust_mask`'s steps run on the
  halves at the superblock's end.
- **Self-test:** 2000 random superblocks (partitions as `decode_partition` forces them at the frame's edges; random
  block and transform sizes, skips, references, modes, segments, levels; frame edges at every row and column), byte
  for byte against `vp9_setup_mask` + `vp9_adjust_mask`; a difference makes the decode use libvpx's (`PIXJ_C_LFM`).
- Expected: karts60 ~2.5-3 ms of pixel SPU time per frame less (it was ~2.2 ms short).

### PS3 at .161, 3.9 (8 Nov 2026, `results/vp9-20261108-131030.log`): the masks round gains nothing

- **Exact** (mask self-test 2000 superblocks, 0 differ; records, MD5s, checksums as before).
- **No gain:** karts60 0.95x, mandel60 1.11x, synth60 1.28x, karts30 2.06x, mandel30 1.98x, synth30 2.43x.
- **Why:** the "masks" figure (3.7 ms at karts60) was the whole `sb_end` - the three planes' write-back (lists, DMA
  issue) and the wait for the last masks' DMA; `vp9_setup_mask` itself was ~1 ms a frame, and the block-by-block
  version is only 1.06x as fast (self-test 2.15 vs 2.28 ms). "masks" fell 3.69 -> 1.69 ms, pass 1's rest rose 6.9 ->
  8.1 ms; pixel SPU time per frame 61.94 -> 61.91 ms (alone 52.77 -> 52.40).
- **What holds karts60:** 61.9 ms of pixel SPU time a frame under load against 52.4 alone - ~9.5 ms of waits and memory
  contention (reference windows 3.5, io 4.6, loop filter DMA 3.2, reference rows 1.9, halves 1.2); and pass 1's
  unexplained rest, 8.1 ms (~2200 cycles a block of bookkeeping).

## Rules (TEE's, from experience)

- **SPEs:** never ask for more than 6. A 7th froze the console twice.
- **TEE's PS3** (<PS3-IP>, sometimes .123; webMAN MOD, FTP without password):
  - **Allowed without asking:** reading and uploading.
  - **Packages** go to `/dev_hdd0/packages/` with a telling name. Read them back and compare the sha256.
  - **Ask TEE** before anything is installed or started. TEE installs and starts.
  - **Never** use webMAN's `install.ps3`, and never touch `dev_flash` or `dev_blind`.
- **Toolchain:** `~/ps3dev` (GCC 13 PPU, spu-gcc 9.5), as for the TEE Decoder. Not the games' GCC 7.2
  toolchain.
- **RPCS3:** an own `HOME` and own config. Kill only your own instance. Its times mean nothing.
- **Downloads** (YouTube streams, tools) are untrusted data: own folders, `python3 -I`, and deleted after the
  tests.
