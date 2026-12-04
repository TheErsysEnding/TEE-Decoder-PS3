/* SPU side of TEE VP9 SPU Test, stage 4: VP9's pixel stage on one SPE - everything after the entropy stage for one frame
   per job: inter prediction (8-tap, compound), intra prediction, inverse transforms, the loop filter, the borders of
   reference frames. Input: the entropy stage's records (vp9_dec.h) in main memory; output: the frame in main memory.
   The arithmetic is libvpx's own: SIMD versions of its convolution, edge filters, inverse transforms and intra
   predictors (simd_*.h) that a self-test job compares with its C ones (common/vp9_refdsp.c; a job flag switches the
   decode back to C in the test variant built with TVP9_PIX_C_DECODE); the order and the edge rules follow the Mac
   reference (common/vp9_recon.c), which is bit-exact with libvpx.

   Started once and kept running: every word in its inbound mailbox is the address of a pix_job; an address of 0 ends it.

   Pass 1, blocks in the records' order (tile by tile, superblocks in raster order within a tile):
     - a superblock is built in a local store buffer (luma rows -1..63 x columns -16..63, chroma alike): the row above
       comes unfiltered from the frame (the superblock above was written back in this pass), the column to the left
       from the previous superblock's buffer; when done it is written back with one DMA list per plane and its loop
       filter mask (libvpx's vp9_setup_mask on the superblock's mode info) goes to main memory
     - inter prediction: per block, reference and plane the window its filtering needs (w + 7 x h + 7, less without a
       subpel part) comes in by one DMA list (rows); inside the reference's filled border directly, farther out row by
       row with clamping. A block's windows are asked for together, those of the next block while this one computes
       (each in one half of a window arena)
   Pass 2, the loop filter, superblock by superblock in raster order as libvpx does after the whole frame: a window of
   rows -8..63 x columns -16..63 (the left 16 columns carried over from the superblock before), filtered a plane at a
   time (simd_lpf.h, or libvpx's vp9_filter_block_plane_ss00/ss11), written back (the last 16 columns only with the next
   superblock; with the superblock store its 8 bottom rows go there, and the next row writes them back, SB_BOT). The
   next superblock's window comes in while this one is filtered.
   Pass 3, reference frames only: the borders filled with the edge samples. */
#if defined(VP9_PB_BUILD) && !defined(VP9_PB_INCLUDED)
/* the SPU build compiles this file's copy with measured branch probabilities (main_pb.inc, made by
   tools/pb_profile.sh from this file: every condition a run on the Mac has counts for is wrapped in VP9_PB) */
#define VP9_PB_INCLUDED
#include "main_pb.inc"
#else
#ifndef VP9_PB
#if defined(__SPU__) && defined(VP9_PB_BUILD)
#define VP9_PB(c, p) __builtin_expect_with_probability(!!(c), 1, (p))
#else
#define VP9_PB(c, p) (c)
#endif
#endif
#include <spu_intrinsics.h>
#include <spu_mfcio.h>
#include <sys/spu_event.h>
#include <sys/spu_thread.h>
#include <stddef.h>
#include <string.h>

#define NDEBUG 1
#ifndef PIX_DETAIL_TIMERS
#define PIX_DETAIL_TIMERS 0                 /* 1: pass 1 also times the coefficient walk and the next-block prefetch per block
                                               (3.32d: diagnosis build, and the head, plan, transform walk, masks, sb_begin,
                                               row_done) */
#endif
/* (M3.7) the two variants of this program:
   - TVP9_PIX_PRODUCTION 1, the building block's (TEE Vanced; bau.mjs --fassung produktiv): the SIMD kernels only - no
     self-test, no fallbacks to libvpx's C (it stays for the lossless frames' WHT), no checksum, no RSX debug checks.
     A job asking for any of them, or for a flag this variant does not know (PIX_PRODUCTION_FLAGS), ends PIX_BAD_JOB:
     never pixels made some other way than asked;
   - 0, the test app's: the self-test, the checksum, the RSX debug checks; the decode's C paths only with
     TVP9_PIX_C_DECODE (below) */
#ifndef TVP9_PIX_PRODUCTION
#define TVP9_PIX_PRODUCTION 0
#endif
/* PIX_SIMD: the SIMD kernels (simd_*.h) are built in - on the SPU, and in the Mac model with TVP9_MAC_SIMD (its
   stand-ins in mac/spu_stub/simd hold a vector as the SPU's big-endian register bytes). Without them (the Mac model's C
   build) libvpx's C functions are the kernels, in either variant. PIX_CREF: libvpx's C kernels are built in (the
   fallbacks and the self-test's reference, or the Mac model's kernels) */
#if defined(__SPU__) || defined(TVP9_MAC_SIMD)
#define PIX_SIMD 1
#else
#define PIX_SIMD 0
#endif
#define PIX_CREF (!PIX_SIMD || !TVP9_PIX_PRODUCTION)
/* (revision 4) TVP9_PIX_C_DECODE, the test variant only (default 0): its decode runs libvpx's C kernels where a job asks
   for them - PIXJ_C_MC, C_LPF, C_TX, C_IP, C_LFM (the test app's fallbacks after a failed self-test, its files C_MC, C_LPF,
   C_TX, C_IP). Without it the test variant turns such a job away with PIX_BAD_JOB as the production variant does (never
   pixels made some other way than asked) and keeps libvpx's C as the self-test's reference only; the self-test's answer
   names the C paths there are (pix_result.pad2: PIX_CDEC_FLAGS or 0). PIX_CDEC: the decode's C paths are built in - with
   the switch, and in the Mac model's C build, whose kernels they are */
#ifndef TVP9_PIX_C_DECODE
#define TVP9_PIX_C_DECODE 0
#endif
#if TVP9_PIX_C_DECODE && TVP9_PIX_PRODUCTION
#error "TVP9_PIX_C_DECODE is the test variant's switch: the production variant has no C decode paths"
#endif
#define PIX_CDEC (!PIX_SIMD || (!TVP9_PIX_PRODUCTION && TVP9_PIX_C_DECODE))
#define PIX_CDEC_FLAGS (PIXJ_C_MC | PIXJ_C_LPF | PIXJ_C_TX | PIXJ_C_IP | PIXJ_C_LFM)
/* PIX_KEEP_CALL: a kernel the self-test calls as well stays a call of its own in the production variant too - without the
   self-test GCC inlines each one where it is left, and the production variant's code took another shape than the one
   the console measured (pass1 5 KB larger, prefetch_next and sb_begin calls of their own) */
#define PIX_KEEP_CALL __attribute__((noinline))
/* (leaf 3.3, M3/M4) PIX_IP2: the production variant's intra prediction - a function per mode and size, its edges built
   without a branch (simd_ipred.h, ip2_tab), and an intra block's own loop with its coefficients straight from the
   records ring (intra_block). The test variant keeps ipred and the loop of before: the 2 KB of local store it has
   left would not take them (as -Os in 2.3.4); the self-test checks ipred there, the Mac model and the console's
   module runs check this path */
#define PIX_IP2 (PIX_SIMD && TVP9_PIX_PRODUCTION)
/* (leaf 3.6) the production variant's further steps without mispredicted branches, each a switch of its own (a build
   with -DPIX_LF_DP=0 etc. has the code of before, for measuring and for checks); the test variant keeps the code of
   before - its local store would not take them:
   - PIX_LF_DP (M6): pass 2's data paths - the window's DMA, its copies (lf_fix, lf_carry) and the write-back's lists -
     straight-line for the usual superblock, the same transfers in the same order;
   - PIX_MC2 (M5): a prediction's convolution passes chosen by a table, one function a case (simd_mc.h: mc2_*), its
     call hinted, the kernels called directly;
   - PIX_LF_TR (M8): for the vertical edges only the 16x16 blocks an edge run reads are transposed (simd_lpf.h);
   - PIX_DC2 (M10): itx_dc without a branch on the size or in a row's loop, a pixel in three steps (simd_itx.h) */
#ifndef PIX_LF_DP
#define PIX_LF_DP (PIX_SIMD && TVP9_PIX_PRODUCTION)
#endif
#ifndef PIX_MC2
#define PIX_MC2 (PIX_SIMD && TVP9_PIX_PRODUCTION)
#endif
#ifndef PIX_LF_TR
#define PIX_LF_TR (PIX_SIMD && TVP9_PIX_PRODUCTION)
#endif
#ifndef PIX_DC2
#define PIX_DC2 (PIX_SIMD && TVP9_PIX_PRODUCTION)
#endif
/* (leaf 3.8) PIX_P1: the production variant's block head (do_block, prefetch_next) and coefficients without the branches
   the compiler did not expect - flags as masks, not && (GCC made a branch of each), and the branches laid out for the
   jobs without the RSX: main_pb.inc's probabilities come from the Mac model's runs, three quarters of them with the RSX,
   and an inter block without it took about 19 unexpected branches of 18 cycles (results/feinschliff/leaf-3.8). The
   test variant keeps the code of before */
#ifndef PIX_P1
#define PIX_P1 (PIX_SIMD && TVP9_PIX_PRODUCTION)
#endif
/* ... its hint for code the Mac model's C build does not compile (no measured probabilities there: main_pb.inc leaves
   it as it is); without PIX_P1 the condition as before */
#if PIX_P1
#define P1X(c, v) __builtin_expect((c), (v))
#else
#define P1X(c, v) (c)
#endif
/* (M9) PIX_M9: the production variant's windows for groups of blocks without the RSX (see "the windows of a group of
   blocks" below); a build with -DPIX_M9=0 has the code of before. The test variant keeps the windows block by block */
#ifndef PIX_M9
#define PIX_M9 (PIX_SIMD && TVP9_PIX_PRODUCTION)
#endif
/* (agent-verwaltung, VW1) PIX_LZ: the transposed coefficients (simd_itx.h, itx_ct) stay zero between transform blocks:
   zeroed after a block's transform where it was written (itx_unclear), not cleared in full before it */
#ifndef PIX_LZ
#define PIX_LZ (PIX_SIMD && TVP9_PIX_PRODUCTION)
#endif
#define PIX_PRODUCTION_FLAGS (PIXJ_BORDERS | PIXJ_NO_LF | PIXJ_LF_NEW | PIXJ_PART_REC | PIXJ_PART_LF | PIXJ_HALF_A | PIXJ_HALF_B |    \
                              PIXJ_LF_LAG2 | PIXJ_HALF_LAZY | PIXJ_RSX_PRED | PIXJ_RSX_STRIPS | PIXJ_RSX_COMPOUND |              \
                              PIXJ_RSX_MARKER | PIXJ_SBSTORE)
#define VP9_TRAN_HIGH_32 1
#include "vp9_pix_job.h"
#include "vp9_tables.c"

#if PIX_SIMD && PIX_CREF
/* the test variant: vpx_idct32x32_1024_add_c's 4 KB of intermediate rows not on the stack (the C transform path,
   pass1 > vp9_ref_inverse_transform > vpx_idct32x32_1024_add_c, was the deepest stack of all, about 2 KB below the
   next; leaf 2.1.3: 544 bytes of the local store were left), but in a buffer free while that transform runs
   (pix_idct32_rows): with TVP9_PIX_C_DECODE the convolutions' second scratch buffer (simd_mc.h's mc_t2: a block's
   transforms run after its convolutions; dq, the coefficients, is mc_t), without it - the transform then runs in the
   self-test only - the window arena's second half */
static void *pix_idct32_rows(void);
#define VP9_IDCT32_OUT ((tran_low_t *)pix_idct32_rows())
#endif
#if !PIX_CREF
/* the production variant uses libvpx's C for the lossless frames' WHT only: the rest of the file goes unused */
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wunused-const-variable"
#endif
#if defined(__SPU__) && !TVP9_PIX_PRODUCTION
/* (M3.6) the test variant compiles libvpx's C for size: the self-test's reference, the C decode paths
   (TVP9_PIX_C_DECODE) and the two C functions both variants run (the lossless frames' WHT, vp9_loop_filter_frame_init
   once a frame) - 5.5 KB of local store for the partial transform kernels (simd_itx_gen.h), with the self-test's
   own code (below, 2.5 KB). The production variant compiles them as before */
#pragma GCC push_options
#pragma GCC optimize ("Os")
#endif
#include "vp9_refdsp.c"
#if defined(__SPU__) && !TVP9_PIX_PRODUCTION
#pragma GCC pop_options
#endif
#if !PIX_CREF
#pragma GCC diagnostic pop
#endif

static vp9_lf_common lfc;                   /* the loop filter's levels and thresholds (also used by simd_lpf.h) */

#if PIX_SIMD
#include "simd_mc.h"
#include "simd_lpf.h"
#include "simd_itx.h"
#include "simd_ipred.h"
#endif
#if PIX_SIMD && PIX_CDEC
static void *pix_idct32_rows(void)
{
	_Static_assert(sizeof(mc_t2) >= 32 * 32 * sizeof(tran_low_t), "vpx_idct32x32_1024_add_c's rows fit mc_t2");
	return mc_t2;
}
#endif

#ifndef MIN
#define MIN(a, b) ((a) < (b) ? (a) : (b))
#endif
_Static_assert(sizeof(vp9_lf_mask) <= PIX_LFM_BYTES, "the loop filter mask does not fit its slot");

#define TAG_JOB    0
#define TAG_REC    1                        /* +0..3: one per records ring slot */
#define TAG_REF    5
#define TAG_ROW    6
#define TAG_OUT    7                        /* +0..1: one per superblock buffer */
#define TAG_LFM    9
#define TAG_LFIN   10
#define TAG_LFOUT  11
#define TAG_BRD    12
#define TAG_WIN    13                       /* +0..1: one per arena half */
#define TAG_PROG   15                       /* this frame's progress out, the references' in */
#define TAG_PRED   16                       /* PIXJ_RSX_PRED: a superblock's predictions */
#define TAG_RSXL   17                       /* ... the RSX's row label */

static pix_job job;
static pix_result result;

static void wait_tags(uint32_t mask)
{
	mfc_write_tag_mask(mask);
	spu_mfcstat(MFC_TAG_UPDATE_ALL);
}

static void wait_io(uint32_t mask)
{
	const uint32_t t0 = spu_read_decrementer();

	wait_tags(mask);
	result.ticks_wait_io += t0 - spu_read_decrementer();
}

static uint32_t eal(uint64_t ea)
{
	return (uint32_t)ea;
}

/* DMA lists written a quadword (two elements) at a time - a store below 16 bytes is a read-modify-write on the SPU.
   n elements {size, ea + i * stride}; l 16-aligned, an even number of elements written */
static void list_rows(mfc_list_element_t *l, int n, uint32_t size, uint32_t ea, uint32_t stride)
{
#ifdef __SPU__
	vec_uint4 *q = (vec_uint4 *)l;
	vec_uint4 v = (vec_uint4){ size, ea, size, ea + stride };
	const vec_uint4 step = (vec_uint4){ 0, 2 * stride, 0, 2 * stride };
	int i;

	for (i = 0; i < n; i += 2) {
		*q++ = v;
		v = spu_add(v, step);
	}
#else
	int i;

	for (i = 0; i < n; i++) {
		l[i].notify = 0;
		l[i].reserved = 0;
		l[i].size = size;
		l[i].eal = ea + (uint32_t)i * stride;
	}
#endif
}

/* n rows {size, ea + i * stride}, each but the last followed by a dummy {gap, scratch} over the local store's margin:
   2n - 1 elements */
static void list_rows_gaps(mfc_list_element_t *l, int n, uint32_t size, uint32_t ea, uint32_t stride, uint32_t gap, uint32_t scratch)
{
#ifdef __SPU__
	vec_uint4 *q = (vec_uint4 *)l;
	vec_uint4 v = (vec_uint4){ size, ea, gap, scratch };
	const vec_uint4 step = (vec_uint4){ 0, stride, 0, 0 };
	int i;

	for (i = 0; i < n; i++) {
		*q++ = v;
		v = spu_add(v, step);
	}
#else
	int i;

	for (i = 0; i < 2 * n; i++) {
		l[i].notify = 0;
		l[i].reserved = 0;
		l[i].size = i & 1 ? gap : size;
		l[i].eal = i & 1 ? scratch : ea + (uint32_t)(i >> 1) * stride;
	}
#endif
}

/* ---- the records: a DMA ring, read forward --------------------------------------------------------------- */

#define RCHUNK 2048                         /* 4 x 2 KB: room for the stack (4 KB chunks need 16 KB) */
#define RSLOT  4

static uint8_t rring[RCHUNK * RSLOT] __attribute__((aligned(128)));
static uint64_t rec_ea;
static uint32_t rec_size, rec_lo, rec_hi, rec_next;

static void rec_start(uint64_t ea, uint32_t size)
{
	wait_tags(15u << TAG_REC);
	rec_ea = ea;
	rec_size = size;
	rec_lo = rec_hi = 0;
	rec_next = 0;
}

static void rec_fetch(uint32_t c)
{
	const uint32_t off = c * RCHUNK, slot = c % RSLOT;
	uint32_t n = rec_size - off;

	if (n > RCHUNK)
		n = RCHUNK;
	wait_tags(1u << (TAG_REC + slot));
	mfc_get(rring + slot * RCHUNK, rec_ea + off, n, TAG_REC + slot, 0, 0);
}

/* the ring holds chunks rec_next - RSLOT .. rec_next - 1; reading chunk c keeps c - 1 (a look at the next block's head
   goes back to this block's data) and fetches up to c + 2 */
static __attribute__((noinline)) void rec_need(uint32_t pos)
{
	const uint32_t c = pos / RCHUNK, t0 = spu_read_decrementer();

	if (c >= rec_next || c + RSLOT < rec_next)
		rec_next = c;
	while (rec_next < c + RSLOT - 1 && rec_next * RCHUNK < rec_size)
		rec_fetch(rec_next++);
	wait_tags(1u << (TAG_REC + c % RSLOT));
	rec_lo = c * RCHUNK;
	rec_hi = rec_lo + RCHUNK < rec_size ? rec_lo + RCHUNK : rec_size;
	result.ticks_wait_rec += t0 - spu_read_decrementer();
}

/* a 16-bit unit at an even position */
static inline uint32_t rec_u16(uint32_t pos)
{
	if (__builtin_expect(pos - rec_lo >= rec_hi - rec_lo, 0))
		rec_need(pos);
	return *(const uint16_t *)(rring + (pos & (RCHUNK * RSLOT - 1)));
}

/* ---- the frame -------------------------------------------------------------------------------------------- */

static int mi_rows, mi_cols, sb_rows, sb_cols, frame_w8, frame_h8;
static int lf_ready;
static uint32_t lfm_scratch;                /* the superblock write-back's dummy elements land here (low word) */
static int lf_on, brd_on;                   /* this job: the loop filter; the borders (a reference frame) */
static int half, c_lo, c_hi;                /* PIXJ_HALF_*: 1 the left half, 2 the right; the superblock columns filtered */
static int lf_next;                         /* the next superblock row to make final (loop filter, borders, progress) */
static uint32_t peer_seen;                  /* PIXJ_HALF_*: the other half's filtered rows, as last read */
static int32_t rlim_y[3], rlim_c[3];        /* the references' final rows as last read (pix_prog) */
static pix_prog progbuf[2] __attribute__((aligned(128)));   /* [0] this frame's progress going out, [1] a reference's */
static uint32_t ticks_p2, ticks_p3;         /* pass 2 and 3, inside pass 1's loop */
static int brd_y, brd_c;                    /* luma / chroma rows with their left and right borders */
static int p1_sbr;                          /* the superblock row pass 1 is in */

/* the checksum over the frame's final pixels as they go out (the same decode gives the same sum; the test variant's:
   the building block does not read it) */
#if defined(__SPU__) && !TVP9_PIX_PRODUCTION
#define PIX_CSUM 1
#else
#define PIX_CSUM 0
#endif
#if PIX_CSUM
static vec_uint4 csum_q;

static void csum_add(const uint8_t *p, int quads)
{
	vec_uint4 a = csum_q, b = spu_splats(0u);
	int i;

	for (i = 0; i + 1 < quads; i += 2) {
		a = spu_add(a, *(const vec_uint4 *)(p + 16 * i));
		b = spu_add(b, *(const vec_uint4 *)(p + 16 * i + 16));
	}
	if (i < quads)
		a = spu_add(a, *(const vec_uint4 *)(p + 16 * i));
	csum_q = spu_add(a, b);
}

/* rows of a plane's bytes from row y0, column x0 (nq quadwords a row, ws apart) into the checksum, as far as they are
   in the picture: rows below it and whole quadwords right of it are not (a split frame's halves leave different bytes
   there, which the borders overwrite and nothing shows or predicts from) */
static void csum_rows(const uint8_t *p, int ws, int rows, int y0, int x0, int nq, int plane)
{
	const int ph = plane ? ((int)job.height + 1) >> 1 : (int)job.height, pw = plane ? ((int)job.width + 1) >> 1 : (int)job.width;
	const int vr = MIN(rows, ph - y0), vq = MIN(nq, (pw - x0) >> 4);
	int i;

	if (vq <= 0 || vr <= 0)
		return;
	if (vq * 16 == ws) {                    /* whole rows: one run */
		csum_add(p, vr * vq);
		return;
	}
	for (i = 0; i < vr; i++)
		csum_add(p + i * ws, vq);
}

/* what superblock (r, c)'s stores added to the checksum since q0, into its row's and its column's part */
static void csum_note(int r, int c, vec_uint4 q0)
{
	const vec_uint4 d = spu_sub(csum_q, q0);
	const uint32_t s = spu_extract(d, 0) + 3u * spu_extract(d, 1) + 5u * spu_extract(d, 2) + 7u * spu_extract(d, 3);

	result.csum_row[r < PIX_CSUM_ROWS ? r : PIX_CSUM_ROWS - 1] += s;
	result.csum_col[c < PIX_CSUM_COLS ? c : PIX_CSUM_COLS - 1] += s;
}
#define CSUM_MARK()     const vec_uint4 csum_q0 = csum_q
#define CSUM_NOTE(r, c) csum_note((r), (c), csum_q0)
#else
#define csum_add(p, quads) ((void)0)
#define csum_rows(p, ws, rows, y0, x0, nq, plane) ((void)0)
#define CSUM_MARK()     ((void)0)
#define CSUM_NOTE(r, c) ((void)0)
#endif

/* a plane of a frame: its top-left visible sample and stride */
static uint64_t plane_ea(const pix_frame *f, int plane)
{
	return plane == 0 ? f->y : plane == 1 ? f->u : f->v;
}

/* ---- pass 1: superblocks ---------------------------------------------------------------------------------- */

#define YS 80                               /* luma buffer stride: columns -16..63 */
#define CS 48                               /* chroma: -16..31 */

typedef struct {
	uint8_t y[65 * YS];                     /* rows -1..63 */
	uint8_t u[33 * CS], v[33 * CS];         /* rows -1..31 */
} __attribute__((aligned(128))) sb_buf;

static sb_buf sbb[2];
_Static_assert(sizeof(sb_buf) == PIX_STORE_SB, "PIXJ_SBSTORE: a superblock in the store is this buffer");
static int sb_store;                        /* this job: PIXJ_SBSTORE and the loop filter on */
static int sb_cur, sb_r = -1, sb_c = -1, sb_open;
static int sb_left;                         /* the superblock's left margin holds the superblock before (sb_begin) */
static int sb_pf_r = -1, sb_pf_c = -1;      /* the superblock whose row above was asked for into the other buffer */
static vp9_mi sbmi[64];                     /* the superblock's mode info (for the loop filter masks) */
static vp9_mi *sbgrid[64] __attribute__((aligned(16)));   /* rows of 8: two quadwords each */
static mfc_list_element_t olist[2][256] __attribute__((aligned(16)));   /* per buffer: luma 128 elements, chroma 2 x 64 */
static uint8_t lfm_buf[PIX_LFM_BYTES] __attribute__((aligned(128)));

/* ---- the loop filter masks, block by block ----------------------------------------------------------------------
   libvpx's vp9_setup_mask walks a superblock's blocks at its end and ORs each one's masks (build_masks, build_y_mask)
   into 64-bit words with variable 64-bit shifts - many instructions each on the SPU. Here every block ORs its masks in
   as it is decoded, into 32-bit halves (rows 0..3, rows 4..7 of the superblock's 8x8s): a block lies in one half unless
   it is 8 rows high (then it starts at row 0), and a shift by its column never carries into the next row. A block also
   gives the chroma masks when it starts on an even row and column (libvpx: build_masks there, build_y_mask elsewhere).
   sb_masks_end then does vp9_adjust_mask's steps on the halves (3.38: lane-wise on quadwords). The self-test compares the two on random
   superblocks; PIXJ_C_LFM takes libvpx's. */
#if !defined(__SPU__)
enum { c_lfm = 1 };                         /* the Mac model: libvpx's vp9_setup_mask (the block by block masks are SPU code) */
#elif !PIX_CDEC
enum { c_lfm = 0 };                         /* the production variant, the test variant without TVP9_PIX_C_DECODE: the masks
                                               block by block only (vp9_setup_mask is the self-test's reference) */
#else
static int c_lfm;                           /* this job: libvpx's vp9_setup_mask */
#endif
#ifdef __SPU__
/* 3.37: the accumulators as quadwords, lanes {rows 0..3, rows 4..7, chroma, 0}: a block's contribution is one table
   quadword, moved by one shuffle and one per-lane shift, ORed in with one load and one store. The luma lanes count in
   a[tx] / l[tx] (the block's transform size), the chroma lane in auv[txuv] / luv[txuv] (its chroma transform size): a
   block ORs the same quadword into both, and sb_masks_end reads each array's own lanes */
typedef struct {
	vec_uint4 a[TX_SIZES], l[TX_SIZES], auv[TX_SIZES], luv[TX_SIZES], i;   /* i: 4x4 inner edges, luma and chroma lanes */
	uint8_t lfl[64] __attribute__((aligned(16)));
} __attribute__((aligned(16))) sb_mask_vacc;

static sb_mask_vacc sbv;

/* libvpx's tables as quadwords {low 32 bits, high 32 bits, chroma (16 bits), 0}, at the superblock's origin */
static vec_uint4 mk_pred_a[BLOCK_SIZES], mk_pred_l[BLOCK_SIZES];                 /* the prediction block's edges */
static vec_uint4 mk_tx_a[BLOCK_SIZES][TX_SIZES], mk_tx_l[BLOCK_SIZES][TX_SIZES];  /* its transform blocks' edges */
static vec_uint4 mk_int[BLOCK_SIZES][TX_SIZES];                                  /* 4x4 inner edges */
static int mk_ready;

static vec_uint4 mk_quad(uint64_t y, uint32_t uv)
{
	vec_uint4 v = spu_splats(0u);

	v = spu_insert((uint32_t)y, v, 0);
	v = spu_insert((uint32_t)(y >> 32), v, 1);
	return spu_insert(uv, v, 2);
}

static void mk_tables(void)
{
	int bs, tx;

	for (bs = 0; bs < BLOCK_SIZES; bs++) {
		mk_pred_a[bs] = mk_quad(above_prediction_mask[bs], above_prediction_mask_uv[bs]);
		mk_pred_l[bs] = mk_quad(left_prediction_mask[bs], left_prediction_mask_uv[bs]);
		for (tx = 0; tx < TX_SIZES; tx++) {
			const int txuv = uv_txsize_lookup[bs][tx][1][1];

			mk_tx_a[bs][tx] = mk_quad(size_mask[bs] & above_64x64_txform_mask[tx], size_mask_uv[bs] & above_64x64_txform_mask_uv[txuv]);
			mk_tx_l[bs][tx] = mk_quad(size_mask[bs] & left_64x64_txform_mask[tx], size_mask_uv[bs] & left_64x64_txform_mask_uv[txuv]);
			mk_int[bs][tx] = mk_quad(tx == TX_4X4 ? size_mask[bs] : 0, txuv == TX_4X4 ? (uint32_t)(size_mask_uv[bs] & 0xffff) : 0);
		}
	}
	mk_ready = 1;
}

static PIX_KEEP_CALL void sb_masks_begin(void)
{
	vec_uint4 *q = (vec_uint4 *)&sbv;
	int i;

	if (!mk_ready)
		mk_tables();
	for (i = 0; i < (int)(sizeof(sbv) / 16); i++)
		q[i] = spu_splats(0u);
}

/* the block's masks (libvpx's build_masks with chroma, build_y_mask without); mi at row r, column c of the superblock.
   A 64-bit mask moved to (r, c): rows 0..3 shift by r * 8 + c in the low lane and the high lane by c (a block 8 rows
   high starts at row 0); from row 4 on the low lane goes to the high one, shifted by (r - 4) * 8 + c - a shift by the
   column never carries into the next row. Chroma: by (r / 2) * 4 + c / 2, only for a block on an even row and column.
   (M3.6) libvpx's get_filter_level and is_inter_block written out: the test variant compiles vp9_refdsp.c for size, and
   its functions would not be inlined here */
static __attribute__((noinline)) void mask_block(const vp9_mi *mi, int r, int c)
{
	static const vec_uchar16 id = { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15 };
	static const vec_uchar16 down = { 0x80, 0x80, 0x80, 0x80, 0, 1, 2, 3, 8, 9, 10, 11, 0x80, 0x80, 0x80, 0x80 };
	static const vec_uchar16 rows8 = { 0, 1, 2, 3, 4, 5, 6, 7, 255, 255, 255, 255, 255, 255, 255, 255 };
	const int bs = mi->sb_type, tx = mi->tx_size, level = lfc.lf_info.lvl[mi->segment_id][mi->ref_frame[0]][mode_lf_lut[mi->mode]];
	const int uv = !(r & 1) && !(c & 1), txuv = uv_txsize_lookup[bs][tx][1][1], suv = (r >> 1) * 4 + (c >> 1);
	/* (lf-potenzial) a skipped inter block has no transform edges: a mask, read before the stores below (they made the
	   compiler read mi again after them); no branch: its masks are or-ed in once */
	const uint32_t tm = (uint32_t)(mi->skip && mi->ref_frame[0] > INTRA_FRAME) - 1u;
	const uint32_t hi4 = (uint32_t)-(r >= 4);
	vec_uint4 sc, keep, v, t;
	vec_uchar16 mv;

	/* level 0: no filter, nothing or-ed in - as a mask, without the early return (the one return gets its hint) */
	const uint32_t lm = (uint32_t)-(level != 0);

	{
		/* lfl_y[y * 8 + c ..] = level, w bytes, rows y = r .. r + h - 1, without a loop: the block's bytes of the 8 rows
		   (bytes 0..7, one bit a column, column 0 the high bit) as the 4 quadwords' select masks (halfword q: rows 2q,
		   2q + 1) */
		const int w = num_8x8_blocks_wide_lookup[bs], h = num_8x8_blocks_high_lookup[bs];
		const vec_uchar16 lv = spu_splats((uint8_t)level);
		const vec_uchar16 in = spu_andc(spu_cmpgt(spu_splats((uint8_t)(r + h)), rows8), spu_cmpgt(spu_splats((uint8_t)r), rows8));
		const vec_ushort8 fb = (vec_ushort8)spu_and(spu_and(in, (vec_uchar16)spu_splats(lm)),
		                                            spu_splats((uint8_t)((0xFFu >> (8 - w)) << (8 - c - w))));
		vec_uchar16 *const q = (vec_uchar16 *)sbv.lfl;

		q[0] = spu_sel(q[0], lv, spu_maskb(spu_extract(fb, 0)));
		q[1] = spu_sel(q[1], lv, spu_maskb(spu_extract(fb, 1)));
		q[2] = spu_sel(q[2], lv, spu_maskb(spu_extract(fb, 2)));
		q[3] = spu_sel(q[3], lv, spu_maskb(spu_extract(fb, 3)));
	}
	/* r >= 4: sc = { 0, (r - 4) * 8 + c, suv, 0 }, mv = down; else { r * 8 + c, c, suv, - }, mv = id (without a branch) */
	sc = spu_insert((uint32_t)(r * 8 + c) & ~hi4, spu_splats(0u), 0);
	sc = spu_insert((uint32_t)c + ((uint32_t)((r - 4) * 8) & hi4), sc, 1);
	mv = spu_sel(id, down, (vec_uchar16)spu_splats(hi4));
	sc = spu_insert((uint32_t)suv, sc, 2);
	keep = spu_insert(uv ? 0xFFFFFFFFu : 0u, spu_splats(0xFFFFFFFFu), 2);
	keep = spu_and(spu_insert(0u, keep, 3), spu_splats(lm));
	t = spu_splats(tm);
#define MK_MOVE(t) spu_and(spu_sl(spu_shuffle((t), (t), mv), sc), keep)
	v = spu_or(MK_MOVE(mk_pred_a[bs]), spu_and(MK_MOVE(mk_tx_a[bs][tx]), t));
	sbv.a[tx] = spu_or(sbv.a[tx], v);
	sbv.auv[txuv] = spu_or(sbv.auv[txuv], v);
	v = spu_or(MK_MOVE(mk_pred_l[bs]), spu_and(MK_MOVE(mk_tx_l[bs][tx]), t));
	sbv.l[tx] = spu_or(sbv.l[tx], v);
	sbv.luv[txuv] = spu_or(sbv.luv[txuv], v);
	sbv.i = spu_or(sbv.i, spu_and(MK_MOVE(mk_int[bs][tx]), t));
#undef MK_MOVE
}

static PIX_KEEP_CALL void sb_masks_end(vp9_lf_mask *lfm, int mi_row, int mi_col)
{
	/* 3.38: on quadwords {rows 0..3, rows 4..7, chroma, -} - luma from a[] / l[], the chroma lane from auv[] / luv[] -
	   vp9_adjust_mask's steps as lane-wise and / or, then packed into libvpx's vp9_lf_mask by shuffles */
	static const vec_uint4 lane2 = { 0, 0, 0xFFFFFFFFu, 0 };
	static const vec_uint4 lborder = { 0x11111111u, 0x11111111u, 0x1111u, 0 }, aborder = { 0xffu, 0xffu, 0x000fu, 0 };
	static const vec_uint4 m16 = { 0xFFFFFFFFu, 0xFFFFFFFFu, 0xffffu, 0xFFFFFFFFu };
	static const vec_uint4 col0 = { 0xfefefefeu, 0xfefefefeu, 0xeeeeu, 0xFFFFFFFFu };
	static const vec_uint4 uv_ff00 = { 0, 0, 0xff00u, 0 }, uv_cccc = { 0, 0, 0xccccu, 0 };
	/* (hi, lo) of two lane pairs: a big-endian uint64 is its high word first */
	static const vec_uchar16 hl2 = { 4, 5, 6, 7, 0, 1, 2, 3, 20, 21, 22, 23, 16, 17, 18, 19 };
	static const vec_uchar16 uv2 = { 10, 11, 26, 27, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80 };
	static const vec_uchar16 cat4 = { 0, 1, 2, 3, 16, 17, 18, 19, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80 };
	static const vec_uchar16 ihl = { 4, 5, 6, 7, 0, 1, 2, 3, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80 };
	static const vec_uchar16 cat8 = { 0, 1, 2, 3, 4, 5, 6, 7, 16, 17, 18, 19, 20, 21, 22, 23 };
	static const vec_uchar16 au_iuv = { 0, 1, 2, 3, 4, 5, 6, 7, 26, 27, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80 };
	static const vec_uchar16 x10_6 = { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 16, 17, 18, 19, 20, 21 };
	static const vec_uchar16 s6 = { 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21 };
	static const vec_uchar16 s6end = { 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80 };
	const vec_uint4 *f = (const vec_uint4 *)sbv.lfl;
	vec_uint4 L[TX_SIZES], A[TX_SIZES], I = spu_and(sbv.i, m16), *q = (vec_uint4 *)lfm, lu, au, x;
	int i;

	for (i = 0; i < TX_SIZES; i++) {
		L[i] = spu_sel(sbv.l[i], sbv.luv[i], lane2);
		A[i] = spu_sel(sbv.a[i], sbv.auv[i], lane2);
	}
	L[TX_16X16] = spu_or(L[TX_16X16], L[TX_32X32]);   /* the 16x16 filter also for 32x32 transforms */
	A[TX_16X16] = spu_or(A[TX_16X16], A[TX_32X32]);
	L[TX_8X8] = spu_or(L[TX_8X8], spu_and(L[TX_4X4], lborder));   /* at least 8 taps on every 32x32's border */
	L[TX_4X4] = spu_andc(L[TX_4X4], lborder);
	A[TX_8X8] = spu_or(A[TX_8X8], spu_and(A[TX_4X4], aborder));
	A[TX_4X4] = spu_andc(A[TX_4X4], aborder);
	for (i = 0; i < TX_SIZES; i++) {        /* (libvpx's chroma masks are 16 bits) */
		L[i] = spu_and(L[i], m16);
		A[i] = spu_and(A[i], m16);
	}
	if (mi_row + MI_BLOCK_SIZE > lfc.mi_rows) {
		const int rows = lfc.mi_rows - mi_row;
		vec_uint4 mr = spu_splats(0xFFFFFFFFu);

		mr = spu_insert(rows >= 4 ? 0xffffffffu : (1u << (rows * 8)) - 1, mr, 0);
		mr = spu_insert(rows <= 4 ? 0u : (1u << ((rows - 4) * 8)) - 1, mr, 1);
		mr = spu_insert((1u << (((rows + 1) >> 1) << 2)) - 1, mr, 2);
		for (i = 0; i < TX_32X32; i++) {
			L[i] = spu_and(L[i], mr);
			A[i] = spu_and(A[i], mr);
		}
		I = spu_and(I, mr);
		if (rows == 1) {                    /* no wide filter on the last chroma row */
			A[TX_8X8] = spu_or(A[TX_8X8], spu_and(A[TX_16X16], lane2));
			A[TX_16X16] = spu_andc(A[TX_16X16], lane2);
		}
		if (rows == 5) {
			A[TX_8X8] = spu_or(A[TX_8X8], spu_and(A[TX_16X16], uv_ff00));
			A[TX_16X16] = spu_andc(A[TX_16X16], uv_ff00);
		}
	}
	if (mi_col + MI_BLOCK_SIZE > lfc.mi_cols) {
		const int columns = lfc.mi_cols - mi_col;
		const uint32_t my = ((1u << columns) - 1) * 0x01010101u;
		vec_uint4 mc = spu_splats(my), mi;

		mc = spu_insert(0xFFFFFFFFu, mc, 3);
		mi = spu_insert(((1u << (columns >> 1)) - 1) * 0x1111, mc, 2);   /* no inner edges on the last column */
		mc = spu_insert(((1u << ((columns + 1) >> 1)) - 1) * 0x1111, mc, 2);
		for (i = 0; i < TX_32X32; i++) {
			L[i] = spu_and(L[i], mc);
			A[i] = spu_and(A[i], mc);
		}
		I = spu_and(I, mi);
		if (columns == 1) {                 /* no wide filter on the last chroma column */
			L[TX_8X8] = spu_or(L[TX_8X8], spu_and(L[TX_16X16], lane2));
			L[TX_16X16] = spu_andc(L[TX_16X16], lane2);
		}
		if (columns == 5) {
			L[TX_8X8] = spu_or(L[TX_8X8], spu_and(L[TX_16X16], uv_cccc));
			L[TX_16X16] = spu_andc(L[TX_16X16], uv_cccc);
		}
	}
	if (mi_col == 0)                        /* no filter on the image's first column */
		for (i = 0; i < TX_32X32; i++)
			L[i] = spu_and(L[i], col0);
	/* vp9_lf_mask: left_y[4] (0), above_y[4] (32), int_4x4_y (64), left_uv[4] (72), above_uv[4] (80), int_4x4_uv (88),
	   lfl_y[64] (90..153), padding to 160 */
	q[0] = (vec_uint4)spu_shuffle((vec_uchar16)L[0], (vec_uchar16)L[1], hl2);
	q[1] = (vec_uint4)spu_shuffle((vec_uchar16)L[2], (vec_uchar16)L[3], hl2);
	q[2] = (vec_uint4)spu_shuffle((vec_uchar16)A[0], (vec_uchar16)A[1], hl2);
	q[3] = (vec_uint4)spu_shuffle((vec_uchar16)A[2], (vec_uchar16)A[3], hl2);
	lu = (vec_uint4)spu_shuffle(spu_shuffle((vec_uchar16)L[0], (vec_uchar16)L[1], uv2), spu_shuffle((vec_uchar16)L[2], (vec_uchar16)L[3], uv2), cat4);
	au = (vec_uint4)spu_shuffle(spu_shuffle((vec_uchar16)A[0], (vec_uchar16)A[1], uv2), spu_shuffle((vec_uchar16)A[2], (vec_uchar16)A[3], uv2), cat4);
	q[4] = (vec_uint4)spu_shuffle(spu_shuffle((vec_uchar16)I, (vec_uchar16)I, ihl), (vec_uchar16)lu, cat8);
	x = (vec_uint4)spu_shuffle((vec_uchar16)au, (vec_uchar16)I, au_iuv);
	q[5] = (vec_uint4)spu_shuffle((vec_uchar16)x, (vec_uchar16)f[0], x10_6);
	q[6] = (vec_uint4)spu_shuffle((vec_uchar16)f[0], (vec_uchar16)f[1], s6);
	q[7] = (vec_uint4)spu_shuffle((vec_uchar16)f[1], (vec_uchar16)f[2], s6);
	q[8] = (vec_uint4)spu_shuffle((vec_uchar16)f[2], (vec_uchar16)f[3], s6);
	q[9] = (vec_uint4)spu_shuffle((vec_uchar16)f[3], (vec_uchar16)f[3], s6end);
}
_Static_assert(sizeof(vp9_lf_mask) == 160 && offsetof(vp9_lf_mask, lfl_y) == 90 && offsetof(vp9_lf_mask, left_uv) == 72 &&
               offsetof(vp9_lf_mask, above_uv) == 80 && offsetof(vp9_lf_mask, int_4x4_uv) == 88, "sb_masks_end packs this layout");
#else
#define sb_masks_begin() ((void)0)
#define mask_block(mi, r, c) ((void)0)
#define sb_masks_end(lfm, mi_row, mi_col) ((void)0)
#endif

static uint8_t *sb_plane(sb_buf *b, int plane)
{
	return plane == 0 ? b->y + YS + 16 : plane == 1 ? b->u + CS + 16 : b->v + CS + 16;
}

/* PIXJ_SBSTORE: where superblock (r, c) lies in the store */
static __attribute__((noinline)) uint64_t sb_store_ea(int r, int c)
{
	return job.store_ea + (uint64_t)((uint32_t)((r & (int)(job.store_rows - 1)) * sb_cols + c) * PIX_STORE_SB);
}

/* the row above superblock (r, c), unfiltered (pass 2 runs a superblock row behind), into row -1 of buffer b */
static void sb_row_get(sb_buf *b, int r, int c)
{
	if (sb_store) {                         /* the last rows of the superblock above as it lies in the store */
		const uint64_t s = sb_store_ea(r - 1, c);

		mfc_get(b->y, s + 64 * YS, 80, TAG_ROW, 0, 0);
		mfc_get(b->u, s + sizeof(b->y) + 32 * CS, 48, TAG_ROW, 0, 0);
		mfc_get(b->v, s + sizeof(b->y) + sizeof(b->u) + 32 * CS, 48, TAG_ROW, 0, 0);
		return;
	}
	mfc_get(b->y, job.cur.y + (uint64_t)(int64_t)((r * 64 - 1) * (int)job.stride_y + c * 64 - 16), 80, TAG_ROW, 0, 0);
	mfc_get(b->u, job.cur.u + (uint64_t)(int64_t)((r * 32 - 1) * (int)job.stride_c + c * 32 - 16), 48, TAG_ROW, 0, 0);
	mfc_get(b->v, job.cur.v + (uint64_t)(int64_t)((r * 32 - 1) * (int)job.stride_c + c * 32 - 16), 48, TAG_ROW, 0, 0);
}

/* ---- PIXJ_RSX_PRED: the RSX's predictions --------------------------------------------------------------------- */

static uint8_t warena[2 * 16384] __attribute__((aligned(128)));   /* (the window arena: see its definition) */

static int rsx_pred;                        /* this job: PIXJ_RSX_PRED */
static int rsx_rows_ok;                     /* the superblock rows the RSX is known to be done with: 0 .. rsx_rows_ok */
static int rsx_dead;                        /* a row did not come within 4 s: no more waiting (the job ends PIX_RSX_TIMEOUT) */
static uint32_t rsxlab[4] __attribute__((aligned(16)));
/* the predictions and their lists borrow the window arena's end (defined below). The windows of the blocks the SPU
   predicts itself stay below PRED_OFF (see prefetch_next). Pass 2 uses all of the arena, but runs between superblock
   rows, when no prediction is asked for ahead */
#define PRED_BYTES (64 * 64 + 2 * 32 * 32)
#define PRED_OFF   (2 * 16384 - PRED_BYTES - 128 * 8)
/* (3.55) the cell layout's list has 32 elements, not 128: its predictions lie PRED_UP bytes further up, and the
   arena's second half has 10.0 KB for windows instead of 9.2 - a 32x32 block with two references (9.4 KB) fits */
#define PRED_UP    (96 * 8)
static int pred_up;                         /* this job: PRED_UP with the cell layout, else 0 */
#define PRED_AT    (warena + PRED_OFF + pred_up)
static int pred_r = -1, pred_c = -1;        /* the superblock whose predictions are asked for (in the arena's end) */
#if TVP9_PIX_PRODUCTION
enum { rsx_check = 0, rsx_reread = 0 };     /* (the RSX debug checks are the test variant's) */
#else
static int rsx_check;                       /* this job: PIXJ_RSX_CHECK */
#endif
static uint32_t chk_sum, chk_age, chk_lab_t;   /* the fetched predictions' sum; the fetch's ticks after the row's label was
                                                  seen; when that was */
static int chk_waited, chk_row = -1;
#if !TVP9_PIX_PRODUCTION
static int rsx_reread;                      /* this job: PIXJ_RSX_REREAD */
#endif
static uint32_t rsx_sizes;                  /* this job: the block sizes the RSX predicts (pix_job.rsx_sizes) */
static uint32_t rsx_sizes2;                 /* ... of the blocks with two references (0 without PIXJ_RSX_COMPOUND) */
static int rsx_strips;                      /* this job: PIXJ_RSX_STRIPS (the prediction surface in cells of 192 x 32) */
static int strip_per;                       /* (3.76) ... that many cells a line: the pitch / PIX_STRIP_W (12, at 4K 20) */

/* row i of plane `plane` of the superblock's predictions as they lie in the arena's end: plane after plane (the
   frame-shaped surface, fetched row by row), or as the surface's cell (PIXJ_RSX_STRIPS, fetched as it is) */
static inline const uint8_t *pred_row(int plane, int i)
{
	const uint8_t *const pb = PRED_AT;

	if (rsx_strips)
		return plane == 0 ? pb + (i & 31) * PIX_STRIP_W + (i >> 5) * 64 : pb + i * PIX_STRIP_W + (plane == 1 ? 128 : 160);
	return plane == 0 ? pb + i * 64 : pb + (plane == 1 ? 4096 : 5120) + i * 32;
}
static int rsx_two;                         /* this job: PIXJ_RSX_COMPOUND (blocks with two references too) */
static uint32_t rr_sum[2], rr_age[2];       /* a row's first two superblocks: their predictions' sums and ages as first read */

/* a sum over the predictions in the arena's end */
static uint32_t pred_sum(void)
{
	const uint32_t *p = (const uint32_t *)PRED_AT;
	uint32_t s1 = 0, s2 = 0;
	int i;

	for (i = 0; i < PRED_BYTES / 4; i++) {
		s1 += p[i];
		s2 += s1;
	}
	return s1 ^ s2 * 31u;
}

/* the rows the RSX says are predicted: 0 .. this. Its label, or (PIXJ_RSX_MARKER) the marker it draws after a row */
static int rsx_rows_there(void)
{
	if (job.flags & PIXJ_RSX_MARKER) {
		const uint8_t *m = (const uint8_t *)rsxlab;
		const unsigned b = m[0];

		if (sb_rows > 31)                   /* (3.76) tall frames: two bits of the count, six of the row (rsx_mc.c mark_byte) */
			return (b >> 6) == (job.pred_lab_base & 3) && m[15] == (uint8_t)(b + 15) ? (int)(b & 63) - 1 : -1;
		return (b >> 5) == (job.pred_lab_base & 7) && m[15] == (uint8_t)(b + 15) ? (int)(b & 31) - 1 : -1;
	}
	return (int32_t)(rsxlab[0] - job.pred_lab_base);
}

/* until the RSX's label says superblock row r is predicted */
static void rsx_wait_row(int r)
{
	const uint32_t t0 = spu_read_decrementer();

	for (;;) {
		mfc_get(rsxlab, job.pred_lab_ea, 16, TAG_RSXL, 0, 0);
		wait_tags(1u << TAG_RSXL);
		if (rsx_rows_there() >= r)
			break;
		if (t0 - spu_read_decrementer() > 4u * 79800000u) {
			rsx_dead = 1;
			result.ticks_wait_rsx += t0 - spu_read_decrementer();
			return;
		}
		{
			const uint32_t t1 = spu_read_decrementer();

			while (t1 - spu_read_decrementer() < 80)   /* about a microsecond between two looks */
				;
		}
	}
	rsx_rows_ok = rsx_rows_there();
	result.ticks_wait_rsx += t0 - spu_read_decrementer();
}

/* superblock (r, c)'s predictions (luma 64 x 64, chroma 2 x 32 x 32) asked for: one list per plane, into the arena's
   end */
static void rsx_pred_ask(int r, int c)
{
	uint8_t *const predbuf = PRED_AT;
	mfc_list_element_t *const plist = (mfc_list_element_t *)(predbuf + PRED_BYTES);
	int plane;

	if (rsx_strips) {                       /* the superblock's cell: 32 rows of 192 bytes */
		const uint32_t n = (uint32_t)(r * sb_cols + c), pitch = job.pred_pitch_y, per = (uint32_t)strip_per;
		const uint64_t ea = job.pred.y + (uint64_t)(n / per) * PIX_STRIP_H * pitch + (n % per) * PIX_STRIP_W;

		list_rows(plist, PIX_STRIP_H, PIX_STRIP_W, eal(ea), pitch);
		mfc_getl(predbuf, ea, plist, PIX_STRIP_H * 8, TAG_PRED, 0, 0);
		pred_r = r;
		pred_c = c;
		return;
	}
	for (plane = 0; plane < 3; plane++) {
		const int n = plane ? 32 : 64;
		const uint32_t pitch = plane ? job.pred_pitch_c : job.pred_pitch_y;
		const uint64_t ea = (plane == 0 ? job.pred.y : plane == 1 ? job.pred.u : job.pred.v) +
		                    (uint64_t)(r * n) * pitch + (uint64_t)(c * n);
		mfc_list_element_t *l = plist + (plane == 0 ? 0 : plane == 1 ? 64 : 96);

		list_rows(l, n, (uint32_t)n, eal(ea), pitch);
		mfc_getl(predbuf + (plane == 0 ? 0 : plane == 1 ? 4096 : 5120), ea, l, (uint32_t)n * 8, TAG_PRED, 0, 0);
	}
	pred_r = r;
	pred_c = c;
}

/* superblock (r, c)'s predictions into buffer b's rows 0.. (row by row: the buffer's rows have margins a list cannot
   skip without overwriting them), and the next superblock's asked for: they come in while this one is decoded (a
   list of 128 small elements takes the MFC some 10 us) */
static PIX_KEEP_CALL void rsx_pred_fetch(sb_buf *b, int r, int c)
{
	const uint32_t t0 = spu_read_decrementer();
	int plane, i;

	if (pred_r != r || pred_c != c) {       /* a row's first superblock */
		const int new_row = (rsx_check || rsx_reread) && r != chk_row;

		if (new_row)
			chk_waited = job.pred_lab_ea && r > rsx_rows_ok;
		if (job.pred_lab_ea && r > rsx_rows_ok && !rsx_dead)
			rsx_wait_row(r);
		if (new_row) {                      /* this row's label is there from now on (as far as this SPU knows) */
			chk_lab_t = spu_read_decrementer();
			chk_row = r;
		}
		wait_tags(1u << TAG_LFIN | 3u << TAG_WIN | 1u << TAG_PRED);   /* (pass 2's last transfers out of the arena) */
		rsx_pred_ask(r, c);
	}
	wait_tags(1u << TAG_PRED);
	if (rsx_check) {
		chk_sum = pred_sum();
		chk_age = chk_lab_t - spu_read_decrementer();
	}
	if (rsx_reread && (unsigned)(c - c_lo) < 2u) {
		rr_sum[c - c_lo] = pred_sum();
		rr_age[c - c_lo] = chk_lab_t - spu_read_decrementer();
	}
#ifdef __SPU__
	if (rsx_strips) {
		/* a cell's row: 12 vectors - luma row i, luma row 32 + i, U row i, V row i (3.49's first form asked pred_row
		   for every row: 1.7 ms a frame more than the loop below) */
		const vec_uchar16 *q = (const vec_uchar16 *)PRED_AT;
		vec_uchar16 *ya = (vec_uchar16 *)sb_plane(b, 0), *yb = (vec_uchar16 *)(sb_plane(b, 0) + 32 * YS);
		vec_uchar16 *u = (vec_uchar16 *)sb_plane(b, 1), *v = (vec_uchar16 *)sb_plane(b, 2);

		_Static_assert(YS % 16 == 0 && CS % 16 == 0 && PIX_STRIP_W == 192, "whole vectors a row");
		for (i = 0; i < 32; i++, q += 12, ya += YS / 16, yb += YS / 16, u += CS / 16, v += CS / 16) {
			const vec_uchar16 a0 = q[0], a1 = q[1], a2 = q[2], a3 = q[3], b0 = q[4], b1 = q[5], b2 = q[6], b3 = q[7];
			const vec_uchar16 c0 = q[8], c1 = q[9], d0 = q[10], d1 = q[11];

			ya[0] = a0;
			ya[1] = a1;
			ya[2] = a2;
			ya[3] = a3;
			yb[0] = b0;
			yb[1] = b1;
			yb[2] = b2;
			yb[3] = b3;
			u[0] = c0;
			u[1] = c1;
			v[0] = d0;
			v[1] = d1;
		}
	} else
#endif
	for (plane = 0; plane < 3; plane++) {
		const int n = plane ? 32 : 64, stride = plane ? CS : YS;
		uint8_t *d = sb_plane(b, plane);
#ifdef __SPU__
		const uint8_t *s = PRED_AT + (plane == 0 ? 0 : plane == 1 ? 4096 : 5120);
#endif

		for (i = 0; i < n; i++)
#ifdef __SPU__
		{
			const vec_uchar16 *q = (const vec_uchar16 *)(s + i * n);
			vec_uchar16 *o = (vec_uchar16 *)(d + i * stride);

			o[0] = q[0];
			o[1] = q[1];
			if (n == 64) {
				o[2] = q[2];
				o[3] = q[3];
			}
		}
#else
			memcpy(d + i * stride, pred_row(plane, i), (size_t)n);
#endif
	}
	pred_r = pred_c = -1;
	if (c + 1 < c_hi && !rsx_check)         /* (the same row: the RSX is done with it) */
		rsx_pred_ask(r, c + 1);
	result.ticks_pred += t0 - spu_read_decrementer();
}

/* PIXJ_RSX_CHECK: the block at (mi_row, mi_col) of size index bsize, just predicted by the SPU into the superblock
   buffer, against the RSX's bytes for it (still in the arena's end: nothing is asked for ahead in this mode) */
static void rsx_block_check(int mi_row, int mi_col, int bsize, int bw8, int bh8)
{
	sb_buf *b = &sbb[sb_cur];
	uint32_t bad = 0, at = 0, vals = 0;
	int plane, x, y;

	for (plane = 0; plane < 3; plane++) {
		const int ss = plane ? 1 : 0, w = (bw8 * 8) >> ss, h = (bh8 * 8) >> ss, stride = plane ? CS : YS;
		const int x0 = ((mi_col & 7) * 8) >> ss, y0 = ((mi_row & 7) * 8) >> ss;
		const uint8_t *s = sb_plane(b, plane) + y0 * stride + x0;

		for (y = 0; y < h; y++) {
			const uint8_t *p = pred_row(plane, y0 + y) + x0;

			for (x = 0; x < w; x++)
				if (s[y * stride + x] != p[x] && !bad++) {
					at = (uint32_t)plane << 28 | (uint32_t)(((mi_row * 8) >> ss) + y) << 14 | (uint32_t)(((mi_col * 8) >> ss) + x);
					vals = (uint32_t)bsize << 16 | (uint32_t)p[x] << 8 | s[y * stride + x];
				}
		}
	}
	result.rsx_cmp_blocks++;
	if (!bad)
		return;
	result.rsx_cmp_bytes += bad;
	if (!result.rsx_cmp_bad++) {
		const uint32_t sum0 = pred_sum();

		result.rsx_cmp_first = (uint32_t)mi_row << 16 | (uint32_t)mi_col;
		result.rsx_cmp_at = at;
		result.rsx_cmp_vals = vals;
		result.rsx_cmp_age = chk_age;
		result.rsx_cmp_waited = (uint32_t)chk_waited;
		/* the superblock's predictions once more: the same wrong bytes still, or the right ones now? */
		rsx_pred_ask(sb_r, sb_c);
		wait_tags(1u << TAG_PRED);
		pred_r = pred_c = -1;
		result.rsx_cmp_again = pred_sum() != sum0;
		chk_sum = pred_sum();               /* (sb_end's re-read check compares with this) */
	}
}

/* PIXJ_RSX_REREAD: row r is done (nothing is asked for ahead now): its first two superblocks' predictions once more.
   Different now: the SPU read them before the RSX's pixels were all in memory */
static void rsx_reread_row(int r)
{
	int i;

	for (i = 0; i < 2 && c_lo + i < c_hi; i++) {
		rsx_pred_ask(r, c_lo + i);
		wait_tags(1u << TAG_PRED);
		pred_r = pred_c = -1;
		result.rsx_chk_n++;
		if (pred_sum() != rr_sum[i] && !result.rsx_chk_bad++) {
			result.rsx_chk_first = (uint32_t)r << 16 | (uint32_t)(c_lo + i);
			result.rsx_chk_age = rr_age[i];
			result.rsx_chk_waited = (uint32_t)chk_waited;
		}
	}
}

/* (agent-verwaltung, VW1) n quadwords (n a multiple of 8) from s, ss bytes apart, to d, ds apart: eight loads before
   their eight stores. Load, store, load, store between two buffers the compiler cannot tell apart made every load wait
   for the store before it - about 7 cycles a quadword (sb_begin's left columns, lf_carry_dp) */
static inline __attribute__((always_inline)) void qcopy8(uint8_t *d, int ds, const uint8_t *s, int ss, int n)
{
	int i;

#pragma GCC unroll 1
	for (i = 0; i < n; i += 8) {
		const vec_uchar16 a0 = *(const vec_uchar16 *)s, a1 = *(const vec_uchar16 *)(s + ss);
		const vec_uchar16 a2 = *(const vec_uchar16 *)(s + 2 * ss), a3 = *(const vec_uchar16 *)(s + 3 * ss);
		const vec_uchar16 a4 = *(const vec_uchar16 *)(s + 4 * ss), a5 = *(const vec_uchar16 *)(s + 5 * ss);
		const vec_uchar16 a6 = *(const vec_uchar16 *)(s + 6 * ss), a7 = *(const vec_uchar16 *)(s + 7 * ss);

		*(vec_uchar16 *)d = a0;
		*(vec_uchar16 *)(d + ds) = a1;
		*(vec_uchar16 *)(d + 2 * ds) = a2;
		*(vec_uchar16 *)(d + 3 * ds) = a3;
		*(vec_uchar16 *)(d + 4 * ds) = a4;
		*(vec_uchar16 *)(d + 5 * ds) = a5;
		*(vec_uchar16 *)(d + 6 * ds) = a6;
		*(vec_uchar16 *)(d + 7 * ds) = a7;
		s += 8 * ss;
		d += 8 * ds;
	}
}

static void sb_begin(int r, int c, int tile_sb_col_start)
{
	sb_buf *prev = &sbb[sb_cur], *b;
	const int left = c > tile_sb_col_start && sb_open == 0 && sb_r == r && sb_c == c - 1;

	sb_cur ^= 1;
	sb_left = left;
	b = &sbb[sb_cur];
	/* this buffer's last write-back; also the other's when the superblock just done is the one above (a tile one
	   superblock wide): the row above must be in the frame */
	wait_io(1u << (TAG_OUT + sb_cur) | 1u << TAG_ROW | (sb_r == r - 1 && sb_c == c ? 1u << (TAG_OUT + (sb_cur ^ 1)) : 0));
	if (r > 0 && !(sb_pf_r == r && sb_pf_c == c))
		sb_row_get(b, r, c);                /* not asked for ahead */
	if (left) {
		qcopy8(b->y + YS, YS, prev->y + YS + 16 + 48, YS, 64);   /* (VW1) */
		qcopy8(b->u + CS, CS, prev->u + CS + 16 + 16, CS, 32);
		qcopy8(b->v + CS, CS, prev->v + CS + 16 + 16, CS, 32);
	}
	if (r > 0)
		wait_io(1u << TAG_ROW);
	/* the next superblock of this row gets its row above now, into the other buffer's row -1: the row above is
	   reconstructed (the superblock row before is done), and the other buffer's write-back reads rows 0..63 only */
	sb_pf_r = sb_pf_c = -1;
	if (r > 0 && c + 1 < sb_cols) {
		sb_row_get(&sbb[sb_cur ^ 1], r, c + 1);
		sb_pf_r = r;
		sb_pf_c = c + 1;
	}
	sb_r = r;
	sb_c = c;
	sb_open = 1;
	if (c_lfm)
		memset(sbgrid, 0, sizeof(sbgrid));
	else
		sb_masks_begin();
	if (rsx_pred)
		rsx_pred_fetch(b, r, c);
}

/* one plane of the superblock back to the frame. Its buffer's rows start with a margin of 16 columns:
   - the margin holds the superblock before (sb_left): whole buffer rows go out, one list element a row. The 16 columns
     left of the superblock are written once more with the bytes the superblock before wrote there (3.45: half the
     list elements - the MFC takes some 80 ns for one, and the pixel SPUs waited for these transfers);
   - it does not (a tile's first superblock: the columns left of it are another tile's, or the frame's border): per
     row the visible columns, then a dummy element over the margin (written to the scratch area) */
static void sb_put_plane(int plane, int tag)
{
	sb_buf *b = &sbb[sb_cur];
	const int n = plane ? 32 : 64, bs = plane ? CS : YS, stride = plane ? (int)job.stride_c : (int)job.stride_y;
	const uint64_t base = plane_ea(&job.cur, plane) + (uint64_t)(int64_t)(sb_r * n * stride + sb_c * n);
	mfc_list_element_t *l = olist[sb_cur] + (plane == 0 ? 0 : plane == 1 ? 128 : 192);

	if (!lf_on)
		csum_rows(sb_plane(b, plane), bs, n, sb_r * n, sb_c * n, n >> 4, plane);
	if (sb_left) {
		list_rows(l, n, (uint32_t)bs, eal(base - 16), (uint32_t)stride);
		mfc_putl(sb_plane(b, plane) - 16, base - 16, l, (uint32_t)n * 8, tag, 0, 0);
		return;
	}
	list_rows_gaps(l, n, (uint32_t)n, eal(base), (uint32_t)stride, (uint32_t)(bs - n), lfm_scratch);   /* dummies: scratch */
	mfc_putl(sb_plane(b, plane), base, l, (uint32_t)(2 * n - 1) * 8, tag, 0, 0);
}

static void sb_end(void)
{
	const uint32_t t0 = spu_read_decrementer();
	vp9_lf_mask lfm;

	if (rsx_check && rsx_pred) {            /* the predictions read again: still what was read at the superblock's start? */
		rsx_pred_ask(sb_r, sb_c);
		wait_tags(1u << TAG_PRED);
		pred_r = pred_c = -1;
		result.rsx_chk_n++;
		if (pred_sum() != chk_sum && !result.rsx_chk_bad++) {
			result.rsx_chk_first = (uint32_t)sb_r << 16 | (uint32_t)sb_c;
			result.rsx_chk_age = chk_age;
			result.rsx_chk_waited = (uint32_t)chk_waited;
		}
	}
	{
		CSUM_MARK();

		if (sb_store) {                     /* the buffer as it is, one piece (its margin and row -1 go along unread) */
			mfc_put(&sbb[sb_cur], sb_store_ea(sb_r, sb_c), PIX_STORE_SB, TAG_OUT + sb_cur, 0, 0);
		} else {
			sb_put_plane(0, TAG_OUT + sb_cur);
			sb_put_plane(1, TAG_OUT + sb_cur);
			sb_put_plane(2, TAG_OUT + sb_cur);
#if PIX_DIAG
			if ((job.flags & PIXJ_DIAG_OUT2) && lf_on) {   /* (a measurement: the same bytes out again) */
				sb_put_plane(0, TAG_OUT + sb_cur);
				sb_put_plane(1, TAG_OUT + sb_cur);
				sb_put_plane(2, TAG_OUT + sb_cur);
			}
#endif
		}
		CSUM_NOTE(sb_r, sb_c);
	}
	if (job.lf_level && !(job.flags & PIXJ_NO_LF)) {
		if (c_lfm) {
			vp9_setup_mask(&lfc, sb_r * 8, sb_c * 8, sbgrid, 8, &lfm);
			vp9_adjust_mask(&lfc, sb_r * 8, sb_c * 8, &lfm);
			wait_tags(1u << TAG_LFM);
			memcpy(lfm_buf, &lfm, sizeof(lfm));
		} else {
			wait_tags(1u << TAG_LFM);       /* (the last superblock's masks have left lfm_buf) */
			sb_masks_end((vp9_lf_mask *)lfm_buf, sb_r * 8, sb_c * 8);
		}
		mfc_put(lfm_buf, job.lfm_ea + (uint64_t)(sb_r * sb_cols + sb_c) * PIX_LFM_BYTES, PIX_LFM_BYTES, TAG_LFM, 0, 0);
	}
	sb_open = 0;
	result.ticks_lfmask += t0 - spu_read_decrementer();
}

/* ---- inter prediction: kernels ---------------------------------------------------------------------------- */

#if PIX_CREF
/* libvpx's C convolution's kernels (the SIMD kernels take theirs from simd_mc.h's mc_k1, by the filter's number) */
static const int16_t (*const kernels[4])[SUBPEL_TAPS] = { vp9_sub_pel_filters_8, vp9_sub_pel_filters_8lp, vp9_sub_pel_filters_8s,
                                                           vp9_bilinear_filters };
#endif
#if !PIX_SIMD
static int c_mc;                            /* the Mac model's C build: 1 (run_job), libvpx's C convolution with full windows
                                               (mac/test_chroma_plan.c sets it itself) */
#elif !PIX_CDEC
enum { c_mc = 0, c_tx = 0 };                /* the production variant, the test variant without TVP9_PIX_C_DECODE: the SIMD
                                               kernels only (simd_lpf.h, simd_ipred.h: lf_c, c_ip) */
#else
static int c_mc;                            /* this job: libvpx's C convolution (always both passes, full windows) */
static int c_tx;                            /* this job: libvpx's C inverse transforms */
#endif

static int clampi(int v, int lo, int hi)
{
	return v < lo ? lo : v > hi ? hi : v;
}

static int round_q4(int v)
{
	return (v < 0 ? v - 2 : v + 2) / 4;
}

/* ---- intra prediction (vp9_recon.c's predict_intra, which follows libvpx's build_intra_predictors) ------------ */

#if !PIX_IP2
enum { NEED_LEFT = 2, NEED_ABOVE = 4, NEED_ABOVERIGHT = 8 };
static const uint8_t extend_modes[INTRA_MODES] = { NEED_ABOVE | NEED_LEFT, NEED_ABOVE, NEED_LEFT, NEED_ABOVERIGHT,
                                                   NEED_LEFT | NEED_ABOVE, NEED_LEFT | NEED_ABOVE, NEED_LEFT | NEED_ABOVE,
                                                   NEED_LEFT, NEED_ABOVERIGHT, NEED_LEFT | NEED_ABOVE };

/* the edges' copies and fills: on the SPU whole quadwords (simd_ipred.h; the bytes past the asked ones are never read,
   the arrays have room for them) */
#if PIX_SIMD
#define IP_COPY(d, s, n) ip_copy((d), (s), (n))
#define IP_SET(d, v, n)  ip_set((d), (v), (n))
#else
#define IP_COPY(d, s, n) memcpy((d), (s), (size_t)(n))
#define IP_SET(d, v, n)  memset((d), (v), (size_t)(n))
#endif
#endif /* !PIX_IP2 */

static void predict_intra(int plane, uint8_t *dst, int stride, int mode, int tx_size, int up_available, int left_available,
                          int right_available, int x0, int y0, int to_right, int to_bottom)
{
#if PIX_IP2
	/* (leaf 3.3) the function for the mode and size builds the edges itself (simd_ipred.h): the same bytes as below */
	const int frame_width = plane ? frame_w8 >> 1 : frame_w8, frame_height = plane ? frame_h8 >> 1 : frame_h8;
	const uint32_t av = (uint32_t)(left_available != 0) | (uint32_t)(up_available != 0) << 1 | (uint32_t)(right_available != 0) << 2;

	(void)to_right;
	(void)to_bottom;
	ip2_for(tx_size, mode, av)(dst, stride, av, frame_width - x0, frame_height - y0);
#else
	const int bs = 4 << tx_size;
	const int frame_width = plane ? frame_w8 >> 1 : frame_w8, frame_height = plane ? frame_h8 >> 1 : frame_h8;
	const uint8_t *ref = dst;
	uint8_t left_col[32 + 16] __attribute__((aligned(16))), above_data[64 + 16 + 16] __attribute__((aligned(16)));
	uint8_t *above_row = above_data + 16;
	int i;

#if PIX_SIMD
	for (i = 0; i < (int)sizeof(above_data); i += 16)
		*(qb *)(above_data + i) = spu_splats((unsigned char)0);
	for (i = 0; i < (int)sizeof(left_col); i += 16)
		*(qb *)(left_col + i) = spu_splats((unsigned char)0);
#else
	memset(above_data, 0, sizeof(above_data));
	memset(left_col, 0, sizeof(left_col));
#endif
	if (extend_modes[mode] & NEED_LEFT) {
		if (left_available) {
			if (to_bottom < 0 && y0 + bs > frame_height) {
				const int extend_bottom = frame_height - y0;

				for (i = 0; i < extend_bottom; i++)
					left_col[i] = ref[i * stride - 1];
				for (; i < bs; i++)
					left_col[i] = ref[(extend_bottom - 1) * stride - 1];
			} else {
#if PIX_SIMD
				ip_left(left_col, ref, stride, bs);
#else
				for (i = 0; i < bs; i++)
					left_col[i] = ref[i * stride - 1];
#endif
			}
		} else {
			IP_SET(left_col, 129, bs);
		}
	}
	if (extend_modes[mode] & NEED_ABOVE) {
		if (up_available) {
			const uint8_t *above_ref = ref - stride;

			if (to_right < 0) {
				if (x0 + bs <= frame_width) {
					IP_COPY(above_row, above_ref, bs);
				} else if (x0 <= frame_width) {
					const int r = frame_width - x0;

					IP_COPY(above_row, above_ref, r);
					IP_SET(above_row + r, above_row[r - 1], x0 + bs - frame_width);
				}
			} else {
				IP_COPY(above_row, above_ref, bs);
			}
			above_row[-1] = left_available ? above_ref[-1] : 129;
		} else {
			IP_SET(above_row, 127, bs);
			above_row[-1] = 127;
		}
	}
	if (extend_modes[mode] & NEED_ABOVERIGHT) {
		if (up_available) {
			const uint8_t *above_ref = ref - stride;

			if (to_right < 0) {
				if (x0 + 2 * bs <= frame_width) {
					if (right_available && bs == 4) {
						IP_COPY(above_row, above_ref, 2 * bs);
					} else {
						IP_COPY(above_row, above_ref, bs);
						IP_SET(above_row + bs, above_row[bs - 1], bs);
					}
				} else if (x0 + bs <= frame_width) {
					const int r = frame_width - x0;

					if (right_available && bs == 4) {
						IP_COPY(above_row, above_ref, r);
						IP_SET(above_row + r, above_row[r - 1], x0 + 2 * bs - frame_width);
					} else {
						IP_COPY(above_row, above_ref, bs);
						IP_SET(above_row + bs, above_row[bs - 1], bs);
					}
				} else if (x0 <= frame_width) {
					const int r = frame_width - x0;

					IP_COPY(above_row, above_ref, r);
					IP_SET(above_row + r, above_row[r - 1], x0 + 2 * bs - frame_width);
				}
			} else {
				IP_COPY(above_row, above_ref, bs);
				if (bs == 4 && right_available)
					IP_COPY(above_row + bs, above_ref + bs, bs);
				else
					IP_SET(above_row + bs, above_row[bs - 1], bs);
			}
			above_row[-1] = left_available ? above_ref[-1] : 129;
		} else {
			IP_SET(above_row, 127, bs * 2);
			above_row[-1] = 127;
		}
	}
#if PIX_SIMD
	if (!c_ip) {
		ipred(mode, tx_size, left_available, up_available, dst, stride, above_row, left_col);
		return;
	}
#endif
#if PIX_CDEC
	vp9_ref_intra_predict(mode, tx_size, left_available, up_available, dst, stride, above_row, left_col);
#endif
#endif /* !PIX_IP2 */
}

/* ---- a block -------------------------------------------------------------------------------------------- */

static const uint8_t num_8x8_w[BLOCK_SIZES] = { 1, 1, 1, 1, 1, 2, 2, 2, 4, 4, 4, 8, 8 };
static const uint8_t num_8x8_h[BLOCK_SIZES] = { 1, 1, 1, 1, 2, 1, 2, 4, 2, 4, 8, 4, 8 };
static const uint8_t max_txsize[BLOCK_SIZES] = { 0, 0, 0, 1, 1, 1, 2, 2, 2, 3, 3, 3, 3 };
static const uint8_t uv_bsize[BLOCK_SIZES] = { BLOCK_INVALID, BLOCK_INVALID, BLOCK_INVALID, BLOCK_4X4, BLOCK_4X8, BLOCK_8X4,
                                               BLOCK_8X8, BLOCK_8X16, BLOCK_16X8, BLOCK_16X16, BLOCK_16X32, BLOCK_32X16,
                                               BLOCK_32X32 };
static const uint8_t intra_mode_to_tx_type[INTRA_MODES] = { DCT_DCT, ADST_DCT, DCT_ADST, DCT_DCT, ADST_ADST,
                                                            ADST_DCT, DCT_ADST, DCT_ADST, ADST_DCT, ADST_ADST };

/* A block's head (vp9_rec_block) and vectors stay the quadwords they come in as. Unpacking them field by field into a
   struct cost a read-modify-write per field on the SPU (a store below 16 bytes is one), copying that struct a memcpy
   call; the fields come out of the head in registers instead (RH: halfword i of the head, RV: of a vector quadword). */
#ifdef __SPU__
typedef vec_ushort8 rhead;
typedef vec_short8 rvec;
#define RH(h, i) ((uint32_t)spu_extract((h), (i)))
#define RV(m, i) ((int)spu_extract((m), (i)))
#else
typedef struct {
	uint16_t u[8];
} __attribute__((aligned(16))) rhead;
typedef struct {
	int16_t s[8];
} __attribute__((aligned(16))) rvec;
#define RH(h, i) ((uint32_t)(h).u[i])
#define RV(m, i) ((int)(m).s[i])
#endif

typedef struct {
	rhead h;                                /* the head */
	rvec mv[2];                             /* per reference: sub-8x8 its four 4x4 blocks' vectors (row, col), else the
	                                           block's vector in halfwords 0, 1 */
} rec_q;

/* the quadword at a 16-aligned position (heads and vector quadwords are, so none straddles a chunk) */
static inline rhead rec_q16(uint32_t pos)
{
	if (__builtin_expect(pos - rec_lo >= rec_hi - rec_lo, 0))
		rec_need(pos);
	return *(const rhead *)(rring + (pos & (RCHUNK * RSLOT - 1)));
}

static inline rvec rec_v16(uint32_t pos)
{
#ifdef __SPU__
	return (rvec)rec_q16(pos);
#else
	const rhead h = rec_q16(pos);
	rvec v;

	memcpy(&v, &h, sizeof(v));
	return v;
#endif
}

/* the head's vector (halfwords 6, 7: an 8x8-or-larger inter block's first) as halfwords 0, 1 of a vector quadword */
static inline rvec head_mv(rhead h)
{
#ifdef __SPU__
	return (rvec)spu_rlqwbyte(h, 12);
#else
	rvec v;

	memset(&v, 0, sizeof(v));
	v.s[0] = (int16_t)h.u[6];
	v.s[1] = (int16_t)h.u[7];
	return v;
#endif
}

/* the block at pos, head h (already read): head and vectors into b; returns where its transform data start */
static uint32_t rec_read(uint32_t pos, rhead h, rec_q *b)
{
	const uint32_t tf = RH(h, 2);

	b->h = h;
	if (!(tf & VP9_RB_INTER))
		return pos + 16;
	if ((tf >> 8) < BLOCK_8X8) {
		b->mv[0] = rec_v16(pos + 16);
		if (!(tf & VP9_RB_COMPOUND))
			return pos + 32;
		b->mv[1] = rec_v16(pos + 32);
		return pos + 48;
	}
	b->mv[0] = head_mv(h);
	if (!(tf & VP9_RB_COMPOUND))
		return pos + 16;
	b->mv[1] = rec_v16(pos + 16);
	return pos + 32;
}

/* a product of two values that fit 16 bits (signed): one multiply on the SPU (mpy; a 32-bit product takes five) */
static inline int mul16(int a, int b)
{
	return (int)(int16_t)a * (int)(int16_t)b;
}

/* ---- inter prediction: the reference windows -------------------------------------------------------------- */

#define ARENA_HALF 16384
#define LIST_HALF  192

/* one prediction (a block, a reference, a plane; a 4x4 part below 8x8), packed into a quadword so that it is written by
   one store: word 0 = window offset in the arena << 16 | row stride; 1 = o << 24 | w << 16 | h << 8 | plane (o: the
   first needed sample's offset in a row); 2 = avg << 24 | filter << 16 | subx << 8 | suby; 3 = xo << 24 | yo << 16 */
typedef struct {
	uint32_t w[4];
} __attribute__((aligned(16))) mc_desc;

/* a plan's scalars, written by one store */
typedef union {
	struct {
		uint32_t pos;                       /* the block's head in the records */
		int32_t n, big;                     /* predictions; the windows need both halves */
		uint32_t coef;                      /* where its transform data start */
	} f;
#ifdef __SPU__
	vec_uint4 q;
#endif
} plan_meta;

typedef struct {
	plan_meta m;
	mc_desc d[12];
	rec_q rq;                               /* the block's head and vectors (a prefetched block's: read once, never copied) */
} mc_plan;

/* per job and plane: what a reference window needs (the reference frames share the current one's size and strides) */
typedef struct {
	int32_t stride, xlo, xhi, ylo, yhi, fw, fh, pad;   /* a window inside [xlo, xhi) x [ylo, yhi) comes in directly */
} __attribute__((aligned(16))) win_plane;

/* the window arena: pass 1's reference windows; pass 2's loop filter windows; pass 3's border rows; the self-test */
static uint8_t warena[2 * ARENA_HALF] __attribute__((aligned(128)));
_Static_assert(ARENA_HALF == 16384 && PRED_OFF >= 24576 && PRED_OFF % 128 == 0, "the early declaration of warena; the predictions lie behind a compound block's windows");
_Static_assert(PRED_UP % 128 == 0 && PRED_OFF + PRED_UP + PRED_BYTES + PIX_STRIP_H * 8 <= 2 * ARENA_HALF && PIX_STRIP_W * PIX_STRIP_H == PRED_BYTES,
               "the cell layout's predictions and their list end with the arena");
_Static_assert(PRED_OFF + PRED_UP - ARENA_HALF >= 2 * (39 * 64 + 2 * 23 * 48), "a 32x32 block's windows for two references fit the arena's second half");
static mfc_list_element_t wlist[2 * LIST_HALF] __attribute__((aligned(16)));
static uint8_t rowtmp[256] __attribute__((aligned(128)));
static mc_plan plans[2];
static int pf_slot = -1;                    /* the half with the next block's windows (in flight); -1: none */
/* (3.55) with the RSX: the blocks prefetch_next looked past on its way to the next block the SPU predicts itself -
   the RSX's and intra blocks, which need no windows - in the records' order: each one's head and where its data
   end. do_block takes a block's end from here, so the transform data are walked once */
#define LA_N 8
static uint32_t la_pos[LA_N], la_end[LA_N];
static int la_head, la_cnt;
static uint32_t pf_tried = ~0u;             /* the block whose plan found a reference without the rows: not asked again ahead */
static win_plane wpl[3];
static uint32_t wea[3][3], weah[3][3];      /* [reference][plane]: the plane's address, low and high word */

#ifdef __SPU__
#define GETL_HI(ls, eah, l, bytes, tag) spu_mfcdma64((ls), (eah), (unsigned int)(l), (bytes), (tag), MFC_GETL_CMD)
#else
#define GETL_HI(ls, eah, l, bytes, tag) mfc_getl((ls), (uint64_t)(eah) << 32, (l), (bytes), (tag), 0, 0)
#endif

#if PIX_M9
/* (M9) (a, b, c, d) as a vector through the intrinsics: an initializer of words would be host-endian in the Mac model */
static inline vec_int4 v4i(int a, int b, int c, int d)
{
	return spu_insert(d, spu_insert(c, spu_insert(b, spu_promote(a, 0), 1), 2), 3);
}

static vec_int4 g_lim[2];                   /* (M9) luma's, chroma's (xlo, ylo, -xhi, -yhi): a window not below them comes in
                                               directly */

/* (M9) not 0 when a word of compare result m is set (the SPU: one gb; the Mac model has gather of bytes only) */
static inline uint32_t g_any(vec_uint4 m)
{
#ifdef __SPU__
	return spu_extract(spu_gather(m), 0);
#else
	return spu_extract(m, 0) | spu_extract(m, 1) | spu_extract(m, 2) | spu_extract(m, 3);
#endif
}
#endif

/* this job's window constants */
static void win_setup(void)
{
	int k, plane;

	for (plane = 0; plane < 3; plane++) {
		const int ss = plane ? 1 : 0, B = plane ? PIX_BORDER_C : PIX_BORDER_Y;
		win_plane *w = &wpl[plane];

		w->stride = plane ? (int)job.stride_c : (int)job.stride_y;
		w->xlo = -B;
		w->xhi = ((int)job.aw >> ss) + B;
		w->ylo = -B;
		w->yhi = ((int)job.ah >> ss) + B;
		w->fw = plane ? ((int)job.width + 1) >> 1 : (int)job.width;
		w->fh = plane ? ((int)job.height + 1) >> 1 : (int)job.height;
		w->pad = 0;
#if PIX_M9
		if (plane < 2)
			g_lim[plane] = v4i(w->xlo, w->ylo, -w->xhi, -w->yhi);
#endif
		for (k = 0; k < 3; k++) {
			const uint64_t ea = plane_ea(&job.ref[k], plane);

			wea[k][plane] = (uint32_t)ea;
			weah[k][plane] = (uint32_t)(ea >> 32);
		}
	}
}

/* windows that reach past the reference's filled border: the planner only notes them (it stays a leaf function, which
   saves no registers); plan() then builds them row by row with every coordinate clamped (libvpx's build_mc_border) */
typedef struct {
	int32_t off, k, plane, xs, ys, cols, rows, pad;
} slow_win;

static slow_win slow_q[24];
static int slow_n;

static __attribute__((noinline)) void plan_slow(uint8_t *abase)
{
	int i, r, c;

	for (i = 0; i < slow_n; i++) {
		const slow_win *q = &slow_q[i];
		const uint64_t base = plane_ea(&job.ref[q->k], q->plane);
		const int stride = wpl[q->plane].stride, fw = wpl[q->plane].fw, fh = wpl[q->plane].fh;
		const int xs = q->xs, cols = q->cols, xa = clampi(xs, 0, fw - 1), xb = clampi(xs + cols - 1, 0, fw - 1);
		const int sa = xa & ~15, sb = (xb + 16) & ~15, span = (cols + 15) & ~15;
		uint8_t *wr = abase + q->off;

		result.slow_windows++;
		for (r = 0; r < q->rows; r++, wr += span) {
			mfc_get(rowtmp, base + (uint64_t)(int64_t)(clampi(q->ys + r, 0, fh - 1) * stride + sa), (uint32_t)(sb - sa), TAG_REF, 0, 0);
			wait_tags(1u << TAG_REF);
			for (c = 0; c < cols; c++)
				wr[c] = rowtmp[clampi(xs + c, 0, fw - 1) - sa];
		}
	}
	slow_n = 0;
}

static inline void desc_put(mc_desc *d, uint32_t w0, uint32_t w1, uint32_t w2, uint32_t w3)
{
#ifdef __SPU__
	vec_uint4 v = spu_promote(w0, 0);

	v = spu_insert(w1, v, 1);
	v = spu_insert(w2, v, 2);
	v = spu_insert(w3, v, 3);
	*(vec_uint4 *)d->w = v;
#else
	d->w[0] = w0;
	d->w[1] = w1;
	d->w[2] = w2;
	d->w[3] = w3;
#endif
}

static inline void meta_put(plan_meta *m, uint32_t pos, int n, int big, uint32_t coef)
{
#ifdef __SPU__
	vec_uint4 v = spu_promote(pos, 0);

	v = spu_insert((uint32_t)n, v, 1);
	v = spu_insert((uint32_t)big, v, 2);
	m->q = spu_insert(coef, v, 3);
#else
	m->f.pos = pos;
	m->f.n = n;
	m->f.big = big;
	m->f.coef = coef;
#endif
}

/* a plan being built */
typedef struct {
	mc_plan *p;
	uint8_t *abase;
	mfc_list_element_t *l;
	int used, n, slot, filt, slow;
	int wait;                               /* 1 + a reference whose rows a window needs that are not final yet */
} plan_ctx;

/* (M3.3) a window's DMA list as list_rows writes it, four elements (two quadwords) a loop and without a branch before
   it: n rows {size, ea + i * stride}, (n + 1) & ~1 elements and up to 2 more after them, which the next window's list
   overwrites or nothing reads (the most a half's plan uses is 176 of its LIST_HALF = 192 elements, a compound 64x64 or
   32x64 block's 304 of both halves' 384). A window's list was a loop of two elements with a branch around it (3.39d:
   about 390 cycles a window for the planning) */
static inline __attribute__((always_inline)) void list_rows4(mfc_list_element_t *l, int n, uint32_t size, uint32_t ea, uint32_t stride)
{
#ifdef __SPU__
	vec_uint4 *q = (vec_uint4 *)l, *const e = q + 2 * ((n + 3) >> 2);
	vec_uint4 v0 = (vec_uint4){ size, ea, size, ea + stride };
	const vec_uint4 s2 = (vec_uint4){ 0, 2 * stride, 0, 2 * stride }, s4 = spu_add(s2, s2);
	vec_uint4 v1 = spu_add(v0, s2);

	do {
		q[0] = v0;
		q[1] = v1;
		v0 = spu_add(v0, s4);
		v1 = spu_add(v1, s4);
		q += 2;
	} while (q < e);
#else
	list_rows(l, n, size, ea, stride);
#endif
}

/* (M3.3) the lists of a U and a V window (the same rows, size and stride; at eu, ev) in one loop: lu as list_rows4,
   lv = lu + ((n + 3) & ~3), where U's last two quadwords cannot reach (VP9's chroma windows have 4, 8, 16, 32 rows or
   7 more: (n + 3) & ~3 is (n + 1) & ~1, the lists lie as before) */
static inline __attribute__((always_inline)) void list_rows4_uv(mfc_list_element_t *lu, int n, uint32_t size, uint32_t eu, uint32_t ev,
                                                                uint32_t stride)
{
#ifdef __SPU__
	vec_uint4 *q = (vec_uint4 *)lu, *const e = q + 2 * ((n + 3) >> 2);
	const int dv = ((n + 3) & ~3) >> 1;         /* (quadwords from U's list to V's) */
	vec_uint4 u0 = (vec_uint4){ size, eu, size, eu + stride }, w0 = (vec_uint4){ size, ev, size, ev + stride };
	const vec_uint4 s2 = (vec_uint4){ 0, 2 * stride, 0, 2 * stride }, s4 = spu_add(s2, s2);
	vec_uint4 u1 = spu_add(u0, s2), w1 = spu_add(w0, s2);

	do {
		q[0] = u0;
		q[1] = u1;
		q[dv] = w0;
		q[dv + 1] = w1;
		u0 = spu_add(u0, s4);
		u1 = spu_add(u1, s4);
		w0 = spu_add(w0, s4);
		w1 = spu_add(w1, s4);
		q += 2;
	} while (q < e);
#else
	list_rows(lu, n, size, eu, stride);
	list_rows(lu + ((n + 3) & ~3), n, size, ev, stride);
#endif
}

/* one window (reference ref = frame k, a plane; a w x h prediction at (x, y) + (xo, yo) with vector (mr, mc) in the
   plane's units): its DMA list and descriptor, or a note for plan_slow. (M3.3) Masks, not branches, for the subpel
   rows and columns and the window's place against the reference's filled border */
static inline __attribute__((always_inline)) void plan_win(plan_ctx *c, int ref, int k, int plane, int x, int y, int mr, int mc,
                                                           int w, int h, int xo, int yo)
{
	const int ss = plane ? 1 : 0, smv_r = mr * (1 << (1 - ss)), smv_c = mc * (1 << (1 - ss));
	const int subx = smv_c & 15, suby = smv_r & 15, x0 = x + xo + (smv_c >> 4), y0 = y + yo + (smv_r >> 4);
	const int hx = -((subx != 0) | (c_mc != 0)), vy = -((suby != 0) | (c_mc != 0));   /* (all ones: 8 taps) */
	const int xs = x0 - (hx & 3), ys = y0 - (vy & 3), xe = x0 + w + (hx & 4), ye = y0 + h + (vy & 4);
	const int rows = ye - ys, cols = xe - xs;
	const win_plane *wp = &wpl[plane];
	int span, o;

	if (ye > (plane ? rlim_c[k] : rlim_y[k])) {   /* the reference's job has not got that far: plan() waits */
		c->wait = k + 1;
		return;
	}
	if ((xs >= wp->xlo) & (xe <= wp->xhi) & (ys >= wp->ylo) & (ye <= wp->yhi)) {
		const int s0 = xs & ~15, stride = wp->stride;

		span = ((xe + 15) & ~15) - s0;
		o = xs - s0;
		list_rows4(c->l, rows, (uint32_t)span, wea[k][plane] + (uint32_t)(mul16(ys, stride) + s0), (uint32_t)stride);
		GETL_HI(c->abase + c->used, weah[k][plane], c->l, (uint32_t)rows * 8, TAG_WIN + c->slot);
		c->l += (rows + 1) & ~1;
	} else {
		slow_win *q = &slow_q[slow_n++];

		q->off = c->used;
		q->k = k;
		q->plane = plane;
		q->xs = xs;
		q->ys = ys;
		q->cols = cols;
		q->rows = rows;
		c->slow = 1;
		span = (cols + 15) & ~15;
		o = 0;
	}
	desc_put(&c->p->d[c->n], (uint32_t)c->used << 16 | (uint32_t)span,
	         (uint32_t)o << 24 | (uint32_t)w << 16 | (uint32_t)h << 8 | (uint32_t)plane,
	         (uint32_t)ref << 24 | (uint32_t)c->filt << 16 | (uint32_t)subx << 8 | (uint32_t)suby, (uint32_t)xo << 24 | (uint32_t)yo << 16);
	c->n++;
	c->used += mul16(rows, span);
}

/* Profile 0: U and V share geometry, stride and progress. Compute those once;
   each plane still owns its DMA list, destination and descriptor. (M3.3) Masks as in plan_win, U and V one after the
   other without a loop */
static inline __attribute__((always_inline)) void plan_chroma(plan_ctx *c, int ref, int k,
                                                               int x, int y, int mr, int mc, int w, int h)
{
	const int subx = mc & 15, suby = mr & 15;
	const int x0 = x + (mc >> 4), y0 = y + (mr >> 4);
	const int hx = -((subx != 0) | (c_mc != 0)), vy = -((suby != 0) | (c_mc != 0));
	const int xs = x0 - (hx & 3), ys = y0 - (vy & 3);
	const int xe = x0 + w + (hx & 4), ye = y0 + h + (vy & 4);
	const int rows = ye - ys, cols = xe - xs;
	const win_plane *wp = &wpl[1];
	const int direct = (xs >= wp->xlo) & (xe <= wp->xhi) & (ys >= wp->ylo) & (ye <= wp->yhi);
	const int s0 = xs & ~15, stride = wp->stride;
	const int dm = -direct, span = (dm & (((xe + 15) & ~15) - s0)) | (~dm & ((cols + 15) & ~15));
	const int o = dm & (xs - s0);
	const int area = mul16(rows, span);
	const uint32_t addr_off = (uint32_t)(mul16(ys, stride) + s0);
	const uint32_t desc1 = (uint32_t)o << 24 | (uint32_t)w << 16 | (uint32_t)h << 8;
	const uint32_t desc2 = (uint32_t)ref << 24 | (uint32_t)c->filt << 16 | (uint32_t)subx << 8 | (uint32_t)suby;
	const int lstep = (rows + 3) & ~3;          /* (list_rows4_uv) */

	if (ye > rlim_c[k]) {
		c->wait = k + 1;
		return;
	}
	if (direct) {
		list_rows4_uv(c->l, rows, (uint32_t)span, wea[k][1] + addr_off, wea[k][2] + addr_off, (uint32_t)stride);
		GETL_HI(c->abase + c->used, weah[k][1], c->l, (uint32_t)rows * 8, TAG_WIN + c->slot);
		GETL_HI(c->abase + c->used + area, weah[k][2], c->l + lstep, (uint32_t)rows * 8, TAG_WIN + c->slot);
		c->l += 2 * lstep;
	} else {
		int plane;

		for (plane = 1; plane <= 2; plane++) {
			slow_win *q = &slow_q[slow_n++];

			q->off = c->used + (plane - 1) * area;
			q->k = k;
			q->plane = plane;
			q->xs = xs;
			q->ys = ys;
			q->cols = cols;
			q->rows = rows;
		}
		c->slow = 1;
	}
	desc_put(&c->p->d[c->n], (uint32_t)c->used << 16 | (uint32_t)span, desc1 | 1u, desc2, 0);
	desc_put(&c->p->d[c->n + 1], (uint32_t)(c->used + area) << 16 | (uint32_t)span, desc1 | 2u, desc2, 0);
	c->n += 2;
	c->used += 2 * area;
}

#if PIX_M9
/* ---- (M9) a prediction's window as a piece of its own: plan_block's and a group's (see "the windows of a group of
   blocks" below) ------------------------------------------------------------------------------------------------- */

/* a prediction's window while it is planned (V's has cls 2: it goes with U's, the one before it) */
typedef struct {
	int16_t xs, ys, xe, ye;                 /* the plane's samples [xs, xe) x [ys, ye), the filter's included */
	uint8_t k, cls, direct, pad;            /* the reference frame (0..2), 0 luma / 1 U and V; inside the filled border */
} g_win;

static int g_wait_k;                        /* g_block: the reference that lacked rows */

static inline void desc_w0(mc_desc *d, uint32_t w0)
{
#ifdef __SPU__
	*(vec_uint4 *)d->w = spu_insert(w0, *(vec_uint4 *)d->w, 0);
#else
	d->w[0] = w0;
#endif
}

/* a prediction's window and descriptor(s), as plan_win (plane 0) and plan_chroma (1: U's and V's, one geometry, two
   descriptors); word 0, its place, comes later. 0: the reference lacks the rows */
static __attribute__((noinline)) int g_one(mc_desc *d, g_win *g, int ref, int k, int plane, int x, int y, int mr, int mc, int w, int h,
                                           int xo, int yo, int filt)
{
	const int smv_r = mr << (plane ^ 1), smv_c = mc << (plane ^ 1);   /* (luma: 1/8 to 1/16 of a sample) */
	const int subx = smv_c & 15, suby = smv_r & 15, x0 = x + xo + (smv_c >> 4), y0 = y + yo + (smv_r >> 4);
	const int hx = -((subx != 0) | (c_mc != 0)), vy = -((suby != 0) | (c_mc != 0));   /* (all ones: 8 taps) */
	const int xs = x0 - (hx & 3), ys = y0 - (vy & 3), xe = x0 + w + (hx & 4), ye = y0 + h + (vy & 4);
	const win_plane *wp = &wpl[plane];
	const int direct = (xs >= wp->xlo) & (xe <= wp->xhi) & (ys >= wp->ylo) & (ye <= wp->yhi);
	const uint32_t d1 = (uint32_t)(direct ? xs & 15 : 0) << 24 | (uint32_t)w << 16 | (uint32_t)h << 8;
	const uint32_t d2 = (uint32_t)ref << 24 | (uint32_t)filt << 16 | (uint32_t)subx << 8 | (uint32_t)suby;

	g->xs = (int16_t)xs;
	g->ys = (int16_t)ys;
	g->xe = (int16_t)xe;
	g->ye = (int16_t)ye;
	g->k = (uint8_t)k;
	g->cls = (uint8_t)plane;
	g->direct = (uint8_t)direct;
	desc_put(d, 0, d1 | (uint32_t)plane, d2, (uint32_t)xo << 24 | (uint32_t)yo << 16);
	if (plane) {
		g[1].cls = 2;
		desc_put(d + 1, 0, d1 | 2u, d2, 0);
	}
	return ye <= (plane ? rlim_c[k] : rlim_y[k]);
}

/* block b's predictions into d, g (as plan_block, in its order): how many, -1 when a reference lacks rows (g_wait_k) */
static __attribute__((noinline)) int g_block(mc_desc *d, g_win *g, const rec_q *b)
{
	const rhead hd = b->h;
	const uint32_t tf = RH(hd, 2), rf = RH(hd, 5);
	const int bsize = (int)(tf >> 8), compound = (int8_t)(rf & 0xFF) > INTRA_FRAME;
	const int x = (int)RH(hd, 1) * 8, y = (int)RH(hd, 0) * 8, filt = (int)(RH(hd, 3) >> 4) & 3;
	int ref, i, n = 0, wait = -1;

	for (ref = 0; ref < 1 + compound; ref++) {
		const int k0 = (int)(int8_t)(ref ? rf & 0xFF : rf >> 8) - LAST_FRAME, k = k0 < 0 ? 0 : k0 > 2 ? 2 : k0;
		const rvec mvv = b->mv[ref];
		int ok = 1;

		if (bsize >= BLOCK_8X8) {
			const int w = num_8x8_w[bsize] * 8, h = num_8x8_h[bsize] * 8, mr = RV(mvv, 0), mc = RV(mvv, 1);

			ok &= g_one(d + n, g + n, ref, k, 0, x, y, mr, mc, w, h, 0, 0, filt);
			ok &= g_one(d + n + 1, g + n + 1, ref, k, 1, x >> 1, y >> 1, mr, mc, w >> 1, h >> 1, 0, 0, filt);
			n += 3;
		} else {
			const int mr = (int16_t)round_q4(RV(mvv, 0) + RV(mvv, 2) + RV(mvv, 4) + RV(mvv, 6));
			const int mc = (int16_t)round_q4(RV(mvv, 1) + RV(mvv, 3) + RV(mvv, 5) + RV(mvv, 7));

			for (i = 0; i < 4; i++)
				ok &= g_one(d + n + i, g + n + i, ref, k, 0, x, y, RV(mvv, 2 * i), RV(mvv, 2 * i + 1), 4, 4, (i & 1) * 4, (i >> 1) * 4, filt);
			ok &= g_one(d + n + 4, g + n + 4, ref, k, 1, x >> 1, y >> 1, mr, mc, 4, 4, 0, 0, filt);
			n += 6;
		}
		wait = ok ? wait : k;
	}
	g_wait_k = wait;
	return wait < 0 ? n : -1;
}

/* a window or rectangle of reference k and class cls (0 luma, 1 U and V: V's area bytes after U's) from (s0, ys), rows x
   span, into ls with list l, asked for with tag; returns the list after it (list_rows4's and list_rows4_uv's advance) */
static __attribute__((noinline)) mfc_list_element_t *g_fetch(mfc_list_element_t *l, uint8_t *ls, int k, int cls, int s0, int ys,
                                                             int rows, int span, int area, int tag)
{
	const int stride = wpl[cls].stride;
	const uint32_t ao = (uint32_t)(mul16(ys, stride) + s0);

	if (!cls) {
		list_rows4(l, rows, (uint32_t)span, wea[k][0] + ao, (uint32_t)stride);
		GETL_HI(ls, weah[k][0], l, (uint32_t)rows * 8, tag);
		return l + ((rows + 1) & ~1);
	}
	{
		const int lstep = (rows + 3) & ~3;

		list_rows4_uv(l, rows, (uint32_t)span, wea[k][1] + ao, wea[k][2] + ao, (uint32_t)stride);
		GETL_HI(ls, weah[k][1], l, (uint32_t)rows * 8, tag);
		GETL_HI(ls + area, weah[k][2], l + lstep, (uint32_t)rows * 8, tag);
		return l + 2 * lstep;
	}
}

/* a prediction's own window at abase + used, as plan_win / plan_chroma: inside the filled border asked for now (tag),
   beyond it a note for plan_slow; its descriptor's word 0 (V's too); returns used after it */
static __attribute__((noinline)) int g_place(mc_desc *d, const g_win *w, uint8_t *abase, int used, mfc_list_element_t **lp, int tag)
{
	const int cls = w->cls, rows = w->ye - w->ys;
	int span, a;

	if (w->direct) {
		const int s0 = w->xs & ~15;

		span = ((w->xe + 15) & ~15) - s0;
		a = mul16(rows, span);
		*lp = g_fetch(*lp, abase + used, w->k, cls, s0, w->ys, rows, span, a, tag);
	} else {
		const int cols = w->xe - w->xs;
		int p;

		span = (cols + 15) & ~15;
		a = mul16(rows, span);
		for (p = 0; p <= cls; p++) {
			slow_win *q = &slow_q[slow_n++];

			q->off = used + p * a;
			q->k = w->k;
			q->plane = cls + p;
			q->xs = w->xs;
			q->ys = w->ys;
			q->cols = cols;
			q->rows = rows;
		}
	}
	desc_w0(d, (uint32_t)used << 16 | (uint32_t)span);
	if (cls)
		desc_w0(d + 1, (uint32_t)(used + a) << 16 | (uint32_t)span);
	return used + (a << cls);
}

/* (M9) plan_block from these pieces: the same windows in the same order and places, the same descriptors; nothing is
   asked for when a reference lacks rows (plan waits for nothing then). 4.6 KB of local store less than the leaf of
   before, which the group's planning would have doubled */
static __attribute__((noinline)) int plan_block(const rec_q *b, uint32_t pos, uint32_t coef, int slot, int cap)
{
	const uint32_t tf = RH(b->h, 2), rf = RH(b->h, 5);
	const int bsize = (int)(tf >> 8), compound = (int8_t)(rf & 0xFF) > INTRA_FRAME;
	const int big = compound & ((bsize == BLOCK_64X64) | (bsize == BLOCK_32X64));
	mc_plan *const p = &plans[slot];
	uint8_t *const abase = warena + slot * ARENA_HALF;
	mfc_list_element_t *l = wlist + slot * LIST_HALF;
	g_win gw[12];
	int n, j, used = 0;

	if (big && cap <= ARENA_HALF)
		return 0;
	n = g_block(p->d, gw, b);
	if (n < 0)
		return 512 | g_wait_k;
	for (j = 0; j < n; j++)
		if (gw[j].cls != 2)
			used = g_place(&p->d[j], &gw[j], abase, used, &l, TAG_WIN + slot);
	meta_put(&p->m, pos, n, big, coef);
	return n | (slow_n != 0) << 8;
}
#else
/* the windows of block b (head at pos, transform data from coef) into half `slot` (with cap 2 * ARENA_HALF: both, from
   half 0) and their DMA; returns how many (+ 256: plan_slow has windows to build), 0: they cannot fit (nothing asked
   for), 512 + k: reference k lacks rows (some windows may be asked for: wait for them before planning again). A compound 64x64 or 32x64 block needs both halves (up to 23.6 KB, 304 list elements); every other block fits one
   (16.6 KB / 176 elements at most). A leaf: no calls, so no registers to save */
static __attribute__((noinline)) int plan_block(const rec_q *b, uint32_t pos, uint32_t coef, int slot, int cap)
{
	const rhead hd = b->h;
	const uint32_t tf = RH(hd, 2), rf = RH(hd, 5);
	const int bsize = (int)(tf >> 8), compound = (int8_t)(rf & 0xFF) > INTRA_FRAME;
	const int big = compound & ((bsize == BLOCK_64X64) | (bsize == BLOCK_32X64));   /* (M3.3: no branches) */
	const int x = (int)RH(hd, 1) * 8, y = (int)RH(hd, 0) * 8;
	plan_ctx c;
	int ref, i;

	if (big && cap <= ARENA_HALF)
		return 0;
	c.p = &plans[slot];
	c.abase = warena + slot * ARENA_HALF;
	c.l = wlist + slot * LIST_HALF;
	c.used = c.n = c.slow = c.wait = 0;
	c.slot = slot;
	c.filt = (int)(RH(hd, 3) >> 4) & 3;
	for (ref = 0; ref < 1 + compound; ref++) {
		const int k0 = (int)(int8_t)(ref ? rf & 0xFF : rf >> 8) - LAST_FRAME, k = k0 < 0 ? 0 : k0 > 2 ? 2 : k0;
		const rvec mvv = b->mv[ref];

		if (bsize >= BLOCK_8X8) {
			const int w = num_8x8_w[bsize] * 8, h = num_8x8_h[bsize] * 8, mr = RV(mvv, 0), mc = RV(mvv, 1);

			plan_win(&c, ref, k, 0, x, y, mr, mc, w, h, 0, 0);
			plan_chroma(&c, ref, k, x >> 1, y >> 1, mr, mc, w >> 1, h >> 1);
		} else {
			const int mr = (int16_t)round_q4(RV(mvv, 0) + RV(mvv, 2) + RV(mvv, 4) + RV(mvv, 6));
			const int mc = (int16_t)round_q4(RV(mvv, 1) + RV(mvv, 3) + RV(mvv, 5) + RV(mvv, 7));

			for (i = 0; i < 4; i++)
				plan_win(&c, ref, k, 0, x, y, RV(mvv, 2 * i), RV(mvv, 2 * i + 1), 4, 4, (i & 1) * 4, (i >> 1) * 4);
			plan_chroma(&c, ref, k, x >> 1, y >> 1, mr, mc, 4, 4);
		}
	}
	if (c.wait)
		return 512 | (c.wait - 1);
	meta_put(&c.p->m, pos, c.n, big, coef);
	return c.n | c.slow << 8;
}
#endif

/* reference k's progress, read again (no address: a frame decoded before, complete) */
static void ref_refresh(int k)
{
	if (!job.ref_prog_ea[k]) {
		rlim_y[k] = rlim_c[k] = PIX_LIM_ALL;
		return;
	}
	mfc_get(&progbuf[1], job.ref_prog_ea[k], sizeof(pix_prog), TAG_PROG, 0, 0);
	wait_tags(1u << TAG_PROG);
	rlim_y[k] = progbuf[1].lim_y;
	rlim_c[k] = progbuf[1].lim_c;
}

/* until reference k gets on: the job decoding it publishes more rows */
static __attribute__((noinline)) void ref_wait(int k)
{
	const int32_t y0 = rlim_y[k], c0 = rlim_c[k];
	const uint32_t t0 = spu_read_decrementer();

	for (;;) {
		uint32_t t1;

		ref_refresh(k);
		if (rlim_y[k] != y0 || rlim_c[k] != c0)
			break;
		t1 = spu_read_decrementer();
		while (t1 - spu_read_decrementer() < 80)   /* about a microsecond between two looks */
			;
	}
	result.ticks_wait_prog += t0 - spu_read_decrementer();
}

/* plan_block until the references have the rows, then the windows it left to plan_slow; returns how many windows.
   wait 0 (a prefetch): 0 as soon as a reference lacks rows, nothing in flight (the block plans again when it comes) */
static int plan(const rec_q *b, uint32_t pos, uint32_t coef, int slot, int cap, int wait)
{
	for (;;) {
		const int r = plan_block(b, pos, coef, slot, cap);

		if (!(r & 512)) {
			if (r & 256)
				plan_slow(warena + slot * ARENA_HALF);
			return r & 255;
		}
		slow_n = 0;
		wait_tags(1u << (TAG_WIN + slot));  /* the windows asked for so far: their lists get written again */
		if (!wait)
			return 0;
		ref_wait(r & 3);
	}
}

/* pass 1's counters and timers: kept in registers, into the result once at the end */
typedef struct {
	uint32_t blocks, prefetched, windows, inter, wref, intra, resid, txl;
#if PIX_DETAIL_TIMERS
	uint32_t coef, next, head, plan, txw, mask, sbb, row;
#endif
#if PIX_P1
	uint32_t rsx;                           /* (leaf 3.8) the blocks the RSX predicted: result.rsx_blocks */
#endif
} p1_stats;

/* the predictions of the block at (mi_row, mi_col) into the superblock buffer, its windows in half `slot` */
#if PIX_M9
/* (M9: the predictions come as pdesc[0 .. n - 1] - a group's or plans[slot]'s) */
static inline __attribute__((always_inline)) void mc_block(int mi_row, int mi_col, int slot, p1_stats *st, const mc_desc *pdesc, const int n)
{
	const uint8_t *abase = warena + slot * ARENA_HALF;
	sb_buf *b = &sbb[sb_cur];
#define MCD pdesc
#else
static inline __attribute__((always_inline)) void mc_block(int mi_row, int mi_col, int slot, p1_stats *st)
{
	const mc_plan *p = &plans[slot];
	const uint8_t *abase = warena + slot * ARENA_HALF;
	sb_buf *b = &sbb[sb_cur];
	const int n = p->m.f.n;
#define MCD p->d
#endif
#if PIX_P1
	/* (leaf 3.8, P1) the first turn's function, worked out before the channel instructions below (the scheduler moves
	   no load across them): after them its target came too late for the call's hint - 18 cycles a block */
	mc2_fn *const f_first = mc2_tab[((29 - (int)__builtin_clz((unsigned)((MCD[0].w[1] >> 16) & 255))) * 2 + (int)(MCD[0].w[1] & 1)) * 4 +
	                                ((((int)((MCD[0].w[2] >> 8) & 255) + 15) >> 4) << 1 | (((int)(MCD[0].w[2] & 255) + 15) >> 4))];
#endif
	uint32_t t0 = spu_read_decrementer();
	int i;

	wait_tags(1u << (TAG_WIN + slot));
	st->wref += t0 - spu_read_decrementer();
	t0 = spu_read_decrementer();
#if PIX_MC2
	/* (leaf 3.6, M5) a prediction a turn - U and V (plane 1, then 2: plan_chroma) as one - through its case's function
	   (simd_mc.h, mc2_tab): the case, the second window and block chosen without a branch. Every block has a luma and a
	   chroma prediction, so the first two turns are written out: the call of the second gets its hint after the first
	   returns (a loop's back edge after a call has none - the callee took the hint). Compound and sub-8x8 blocks go on in
	   the loop. (The production variant has no C convolution: c_mc is 0) */
#define MC2_TURN() MC2_TURN_F(mc2_tab[((29 - (int)__builtin_clz((unsigned)w)) * 2 + uv) * 4 + shape])
#define MC2_TURN_F(fn)                                                                                                \
	do {                                                                                                              \
		static const int16_t poff[3] = { YS + 16, offsetof(sb_buf, u) + CS + 16, offsetof(sb_buf, v) + CS + 16 };   /* sb_plane */ \
		const uint32_t w0 = MCD[i].w[0], w1 = MCD[i].w[1], w2 = MCD[i].w[2], w3 = MCD[i].w[3];                    \
		const int span = (int)(w0 & 0xFFFF), o = (int)(w1 >> 24), w = (int)(w1 >> 16) & 255, h = (int)(w1 >> 8) & 255; \
		const int plane = (int)(w1 & 255), avg = (int)(w2 >> 24), filter = (int)(w2 >> 16) & 255;                    \
		const int subx = (int)(w2 >> 8) & 255, suby = (int)(w2 & 255), xo = (int)(w3 >> 24), yo = (int)(w3 >> 16) & 255; \
		/* (plane 0, 1 or 2; subpel positions 0..15: arithmetic, not compares - GCC made branches of those) */       \
		const int uv = plane & 1, ss = (plane + 1) >> 1, stride = YS - (YS - CS) * ss;                                 \
		const int shape = ((subx + 15) >> 4) << 1 | ((suby + 15) >> 4);                                              \
		mc2_fn *const f = (fn);                                                                                      \
		(void)w;                                                                                                      \
		(void)shape;                                                                                                  \
		uint8_t *dst = (uint8_t *)b + poff[plane] + ((((mi_row & 7) * 8) >> ss) + yo) * stride + (((mi_col & 7) * 8) >> ss) + xo; \
		const uint8_t *win = abase + (w0 >> 16), *winb = abase + (MCD[i + uv].w[0] >> 16);                           \
                                                                                                                      \
		f(win, winb, span, o, h, filter, subx, suby, dst, dst + uv * (int)sizeof(b->u), stride, avg);                 \
		i += 1 + uv;                                                                                                  \
	} while (0)
	_Static_assert(sizeof(b->u) == sizeof(b->v) && offsetof(sb_buf, v) == offsetof(sb_buf, u) + sizeof(b->u),
	               "V's block lies a plane after U's");
	i = 0;
#if PIX_P1
	/* (an inter block has a luma and a chroma prediction a reference: n >= 3) */
	MC2_TURN_F(f_first);
	if (__builtin_expect(i < n, 1))
		MC2_TURN();
	while (__builtin_expect(i < n, 0))
		MC2_TURN();
#else
	if (__builtin_expect(n > 0, 1)) {
		MC2_TURN();
		if (__builtin_expect(i < n, 1))
			MC2_TURN();
		while (__builtin_expect(i < n, 0))
			MC2_TURN();
	}
#endif
#undef MC2_TURN_F
#undef MC2_TURN
	(void)c_mc;
#else
	for (i = 0; i < n; i++) {
		const uint32_t w0 = MCD[i].w[0], w1 = MCD[i].w[1], w2 = MCD[i].w[2], w3 = MCD[i].w[3];
		const int span = (int)(w0 & 0xFFFF), o = (int)(w1 >> 24), w = (int)(w1 >> 16) & 255, h = (int)(w1 >> 8) & 255;
		const int plane = (int)(w1 & 255), avg = (int)(w2 >> 24), filter = (int)(w2 >> 16) & 255, subx = (int)(w2 >> 8) & 255;
		const int suby = (int)(w2 & 255), xo = (int)(w3 >> 24), yo = (int)(w3 >> 16) & 255;
		const int ss = plane ? 1 : 0, stride = plane ? CS : YS;
		uint8_t *dst = sb_plane(b, plane) + ((((mi_row & 7) * 8) >> ss) + yo) * stride + (((mi_col & 7) * 8) >> ss) + xo;
		const uint8_t *win = abase + (w0 >> 16);

#if PIX_SIMD
		if (!c_mc) {
			if (plane == 1) {
				/* U, then V (plan_chroma): the same position, kernel, subpel position, size and span - one call */
				mc_run_uv(win, abase + (MCD[i + 1].w[0] >> 16), span, o, w, h, filter, subx, suby, dst,
				          dst + (sb_plane(b, 2) - sb_plane(b, 1)), stride, avg);
				i++;
				continue;
			}
			mc_run(win, span, o, w, h, filter, subx, suby, dst, stride, avg);
			continue;
		}
#endif
#if PIX_CDEC
		vp9_ref_convolve(win + 3 * span + o + 3, span, dst, stride, (const InterpKernel *)kernels[filter], subx, suby, w, h, avg);
#endif
	}
#endif
	st->inter += t0 - spu_read_decrementer();
#undef MCD
}

/* (M3.3) a transform block with eob > 0 of an inter block, as tx_walk lists it for the residual after the predictions:
   where its eob lies in the records, its top-left pixel (an offset into the superblock buffer), its size, the plane's
   row stride - one quadword, written by one store */
typedef struct {
	uint32_t pos, off, tx, stride;
} __attribute__((aligned(16))) tx_nz;

#define NZ_MAX 32                           /* the list's length: an inter block with more transform blocks with eob > 0
                                               takes the walk of before (yt_elden, yt_forest4k, 15 frames looked at: 2 in
                                               10,000 have more than 32, none more than 47) */
static tx_nz nzl[NZ_MAX + 1];               /* (+ 1: every transform block is written at the list's end, the end moves
                                               on for one with eob > 0 only - no branch) */
static tx_nz nz_dummy;                      /* the list of a walk that lists nothing (prefetch_next's look ahead) */
static int nz_n;                            /* tx_walk: the block's transform blocks with eob > 0 (also beyond NZ_MAX) */

/* a list entry: t (the plane's tx and stride; on the SPU a quadword with them in words 2, 3) with pos, off */
#ifdef __SPU__
typedef vec_uint4 nz_plane;
#define NZ_PLANE(tx, stride) spu_insert((uint32_t)(stride), spu_promote((uint32_t)(tx), 2), 3)
#else
typedef tx_nz nz_plane;
#define NZ_PLANE(tx, stride) ((tx_nz){ 0, 0, (uint32_t)(tx), (uint32_t)(stride) })
#endif

static inline void nz_put(tx_nz *e, nz_plane t, uint32_t pos, uint32_t off)
{
#ifdef __SPU__
	*(vec_uint4 *)e = spu_insert(off, spu_insert(pos, t, 0), 1);
#else
	*e = t;
	e->pos = pos;
	e->off = off;
#endif
}

/* (M3.3) the bytes [pos, pos + 4) of the records straight from the ring, without rec_u16's look per halfword: lo, lim
   describe the chunk rec_u16 last asked for (rec_lo, and rec_hi - rec_lo - 2: an eob and its count fit there before
   pos - lo reaches lim) */
#define REC_LIM(lo, hi) ((hi) - (lo) >= 16 ? (hi) - (lo) - 2 : 0u)

/* Where the transform data of a block end (its geometry: bsize, tx_y, mi_row, mi_col; the data from coef: per plane
   Y, U, V and transform block in raster order an eob, for eob > 0 its count of coefficients and 4 bytes per
   coefficient), and (M3.3) the list of its transform blocks with eob > 0 in nz[0 .. cap - 1] with their pixels in the
   superblock buffer (nz_n: how many; nz[cap] takes the rest). One walk without a branch per transform block on what
   it holds: every transform block is written at the list's end, which moves on for eob > 0 only, and the next
   position is selected (bytes of 2 or 4 + 4 * count); an eob and its count are read straight from the ring while they
   lie in the chunk rec_u16 last asked for. Until 2.3.2 coef_end walked once with two rec_u16 a transform block and a
   branch on eob that went either way (yt_elden: 60 % of them have eob 0), and do_block walked a second time */
#if PIX_M9
static uint32_t walk_hi = ~0u;              /* (M9) the look ahead's walk stops before here (returns 0); else ~0 */
#endif
static __attribute__((noinline)) uint32_t tx_walk(uint32_t coef, int bsize, int tx_y, int mi_row, int mi_col, tx_nz *nz, int cap)
{
	static const uint16_t pl_off[3] = { YS + 16, sizeof(sbb[0].y) + CS + 16, sizeof(sbb[0].y) + sizeof(sbb[0].u) + CS + 16 };
	const int bw = num_8x8_w[bsize], bh = num_8x8_h[bsize];
	const int to_right = ((mi_cols - bw - mi_col) * 8) * 8, to_bottom = ((mi_rows - bh - mi_row) * 8) * 8;
	const int tx_uv = bsize < BLOCK_8X8 ? TX_4X4 : MIN(tx_y, max_txsize[uv_bsize[bsize]]);
	uint32_t lo = rec_lo, lim = REC_LIM(rec_lo, rec_hi);
	uint32_t po = coef & (RCHUNK * RSLOT - 1);   /* coef's place in the ring (while coef is in the chunk) */
	int plane, n = 0;

	for (plane = 0; plane < 3; plane++) {
		/* (the plane's geometry without branches: a block reaches past the frame's right / bottom edge when to_right /
		   to_bottom < 0, its transform blocks there are not coded) */
		const int ss = (plane + 1) >> 1, tx_size = plane ? tx_uv : tx_y, step = 1 << tx_size, stride = plane ? CS : YS;
		const int max_w = ((bw << 1) >> ss) + ((to_right >> (5 + ss)) & (to_right >> 31));
		const int max_h = ((bh << 1) >> ss) + ((to_bottom >> (5 + ss)) & (to_bottom >> 31));
		const int cols0 = (max_w + step - 1) >> tx_size, rows0 = (max_h + step - 1) >> tx_size;
		const int cols = cols0 & ~(cols0 >> 31), rows = rows0 & ~(rows0 >> 31);
		const int cstep = 4 << tx_size, wrap = ((4 * stride) << tx_size) - (cols << (tx_size + 2));
		const nz_plane t = NZ_PLANE(tx_size, stride);
		int off = pl_off[plane] + mul16((mi_row & 7) * 8 >> ss, stride) + ((mi_col & 7) * 8 >> ss);
		int i = mul16(rows, cols), c = 0;

		/* one transform block: eob and count read (eob 0: the count is not looked at); into the list; on */
#define TXW_ONE(eob, cnt)                                                                                                   \
		do {                                                                                                                \
			const uint32_t zm_ = -(uint32_t)((eob) == 0), len_ = 2 + (~zm_ & (2 + 4 * (cnt)));                              \
			uint32_t w_;                                                                                                    \
			nz_put(&nz[cap + ((n - cap) & ((n - cap) >> 31))], t, coef, (uint32_t)off);   /* (at min(n, cap)) */          \
			n += 1 + (int)zm_;                                                                                              \
			coef += len_;                                                                                                   \
			po += len_;                                                                                                     \
			c++;                                                                                                            \
			w_ = -(uint32_t)(c == cols);                    /* (the row's last) */                                          \
			off += cstep + (int)(w_ & (uint32_t)wrap);                                                                      \
			c &= ~(int)w_;                                                                                                  \
			i--;                                                                                                            \
		} while (0)
		while (i > 0) {
			if (coef - lo < lim) {
				/* the transform blocks while they lie in the chunk: one loop with one branch, no look per halfword */
				do {
					const uint32_t eob = *(const uint16_t *)(rring + po), cnt = *(const uint16_t *)(rring + po + 2);

					TXW_ONE(eob, cnt);
				} while ((i > 0) & (coef - lo < lim));
			} else {
#if PIX_M9
				if (__builtin_expect(coef + 4 > walk_hi, 0))
					return 0;               /* (M9: the look ahead reads no further) */
#endif
				const uint32_t eob = rec_u16(coef), cnt = eob ? rec_u16(coef + 2) : 0;

				lo = rec_lo;
				lim = REC_LIM(rec_lo, rec_hi);
				po = coef & (RCHUNK * RSLOT - 1);
				TXW_ONE(eob, cnt);
				po = coef & (RCHUNK * RSLOT - 1);
			}
		}
#undef TXW_ONE
	}
	nz_n = n;
	return (coef + 15) & ~15u;
}

#ifndef __SPU__
/* where the transform data of a block end: the Mac model orders the records with it (mac/spu_pixel_sim.c) */
static uint32_t coef_end(uint32_t coef, int bsize, int tx_y, int mi_row, int mi_col)
{
	return tx_walk(coef, bsize, tx_y, mi_row, mi_col, &nz_dummy, 0);
}
#endif

/* the next block after this one's data (end): if it is an inter block, its head and vectors read into the other plan
   and its windows asked for now, into the half this block (in half slot, -1: none) does not use; returns how many.
   With the RSX (3.55) the look goes on past blocks without windows (the RSX's, intra ones), up to LA_N of them and no
   further than lim in the records (the ring keeps the chunk of this block's data when the one after it is read, not
   when a later one is): the next block the SPU predicts itself is asked for while those before it are still to come.
   Until 3.54 only the very next block was looked at, so a block behind one of the RSX's got its windows a few
   microseconds ahead of its need at best (blizzard: 4.1 ms a frame waiting for windows with the RSX, 1.9 without) */
#if PIX_P1
/* (leaf 3.8, P1) prefetch_next's plan for a sub-8x8 block or one with two references (rec_read, then plan): a call of its
   own, so that the usual block's call of plan lies in a block of its own and gets its hint (after a join of three ways
   it had none: 18 cycles a block) */
static __attribute__((noinline)) int plan_ahead_rare(uint32_t np, rhead h, int ns)
{
	const uint32_t coef = rec_read(np, h, &plans[ns].rq);

	return plan(&plans[ns].rq, np, coef, ns, ARENA_HALF, 0);
}

/* (leaf 3.8, P1) prefetch_next as below, the same looks in the same order; the conditions that end the look as one
   mask (they all return 0, nothing between them has an effect), the way without the RSX falls through */
static int prefetch_next(uint32_t end, int slot, uint32_t lim)
{
	uint32_t np = end, w0, w1, w2;
	rhead h;
	int ns;

	if (__builtin_expect(pf_slot >= 0, 0))
		return 0;                           /* (a later block's windows are in flight) */
	if (__builtin_expect(la_cnt != 0, 0))
		np = la_end[(la_head + la_cnt - 1) & (LA_N - 1)];   /* (on behind the blocks looked past before) */
	for (;;) {
		for (;;) {
			if (__builtin_expect(np + 16 > job.records_bytes, 0))
				return 0;
			h = rec_q16(np);
			w0 = RH(h, 0);
			w1 = RH(h, 1);
			if (__builtin_expect(!(((w0 == VP9_REC_TILE_HI) & (w1 == VP9_REC_TILE_LO)) | ((w0 == VP9_REC_END) & (w1 == VP9_REC_END))), 1))
				break;
			np += 16;
		}
		w2 = RH(h, 2);
		/* the next superblock row (its start runs pass 2 in the window arena first), a block that needs both halves,
		   a head that is none */
		if (__builtin_expect(((int)(w0 >> 3) != p1_sbr) | ((slot >= 0) & (plans[slot & 1].m.f.big != 0)) |
		                     (w0 >= (uint32_t)mi_rows) | (w1 >= (uint32_t)mi_cols) | ((w2 >> 8) >= BLOCK_SIZES), 0))
			return 0;
#if !PIX_M9
		if (__builtin_expect(!rsx_pred, 1)) {
			if (__builtin_expect(!(w2 & VP9_RB_INTER), 0))
				return 0;
			ns = slot != 1;                 /* (slot >= 0 ? slot ^ 1 : 1) */
			break;
		}
#endif
		{
			/* (with the RSX: as below) */
			const int nb = (int)(w2 >> 8), two = (int8_t)(RH(h, 5) & 0xFF) > INTRA_FRAME;

			if (rsx_check || np == pf_tried)
				return 0;
			if ((w2 & VP9_RB_INTER) && !((two ? rsx_sizes2 : rsx_sizes) >> nb & 1)) {
				ns = slot >= 0 ? slot ^ 1 : 0;
				if (ns && (nb == BLOCK_64X64 || (two && (nb > BLOCK_32X32 || (nb == BLOCK_32X32 && !pred_up)))))
					return 0;
				break;
			}
			if (la_cnt == LA_N || np + 48 > lim)
				return 0;
			{
				const uint32_t coef = np + (!(w2 & VP9_RB_INTER) ? 16 : (nb < BLOCK_8X8 ? 32 : 16) + ((w2 & VP9_RB_COMPOUND) ? 16 : 0));
				const int i = (la_head + la_cnt) & (LA_N - 1);

				la_pos[i] = np;
				np = (w2 & VP9_RB_COEFS) ? tx_walk(coef, nb, (int)(RH(h, 3) >> 8) & 3, (int)w0, (int)w1, &nz_dummy, 0) : (coef + 15) & ~15u;
				la_end[i] = np;
				la_cnt++;
			}
		}
	}
	{
		/* (the block is an inter one) */
		int n;

		if (__builtin_expect(((w2 >> 8) < BLOCK_8X8) | ((w2 & VP9_RB_COMPOUND) != 0), 0)) {
			n = plan_ahead_rare(np, h, ns);
		} else {
			/* rec_read's for the usual inter block: 8x8 or larger, one reference, its vector in the head */
			plans[ns].rq.h = h;
			plans[ns].rq.mv[0] = head_mv(h);
			n = plan(&plans[ns].rq, np, np + 16, ns, ARENA_HALF, 0);
		}
		if (__builtin_expect(n != 0, 1))
			pf_slot = ns;
		else
			pf_tried = np;
		return n;
	}
}
#else
static int prefetch_next(uint32_t end, int slot, uint32_t lim)
{
	uint32_t np = end, w0, w1, w2;
	rhead h;
	int ns;

	if (pf_slot >= 0)
		return 0;                           /* (a later block's windows are in flight) */
	if (la_cnt)
		np = la_end[(la_head + la_cnt - 1) & (LA_N - 1)];   /* (on behind the blocks looked past before) */
	for (;;) {
		for (;;) {
			if (np + 16 > job.records_bytes)
				return 0;
			h = rec_q16(np);
			w0 = RH(h, 0);
			w1 = RH(h, 1);
			if (!((w0 == VP9_REC_TILE_HI && w1 == VP9_REC_TILE_LO) || (w0 == VP9_REC_END && w1 == VP9_REC_END)))
				break;
			np += 16;
		}
		if ((int)(w0 >> 3) != p1_sbr || (slot >= 0 && plans[slot].m.f.big))
			return 0;                       /* the next superblock row: its start runs pass 2 in the window arena first */
		w2 = RH(h, 2);
		if (w0 >= (uint32_t)mi_rows || w1 >= (uint32_t)mi_cols || (w2 >> 8) >= BLOCK_SIZES)
			return 0;
		if (!rsx_pred) {
			if (!(w2 & VP9_RB_INTER))
				return 0;
			ns = slot >= 0 ? slot ^ 1 : 1;
			break;
		}
		{
			/* the RSX predicts the block: no windows. One the SPU predicts itself (two references, or a size left to
			   it) is asked for ahead as without the RSX. Into the first half everything fits that fits a half; the
			   second ends where the predictions lie: PRED_OFF + pred_up - ARENA_HALF = 9.2 KB (10.0 with the cell
			   layout), enough for all but a 64x64 block (11.8 KB) and blocks of 32x32 on with two references (9.4 KB
			   on; 32x32 itself fits with the cell layout). The check mode keeps a superblock's predictions in the
			   arena for its comparisons and asks for nothing ahead */
			const int nb = (int)(w2 >> 8), two = (int8_t)(RH(h, 5) & 0xFF) > INTRA_FRAME;

			if (rsx_check || np == pf_tried)
				return 0;
			if ((w2 & VP9_RB_INTER) && !((two ? rsx_sizes2 : rsx_sizes) >> nb & 1)) {
				ns = slot >= 0 ? slot ^ 1 : 0;  /* (no windows in use: the whole first half) */
				if (ns && (nb == BLOCK_64X64 || (two && (nb > BLOCK_32X32 || (nb == BLOCK_32X32 && !pred_up)))))
					return 0;
				break;
			}
			if (la_cnt == LA_N || np + 48 > lim)
				return 0;
			{
				const uint32_t coef = np + (!(w2 & VP9_RB_INTER) ? 16 : (nb < BLOCK_8X8 ? 32 : 16) + ((w2 & VP9_RB_COMPOUND) ? 16 : 0));
				const int i = (la_head + la_cnt) & (LA_N - 1);

				la_pos[i] = np;
				np = (w2 & VP9_RB_COEFS) ? tx_walk(coef, nb, (int)(RH(h, 3) >> 8) & 3, (int)w0, (int)w1, &nz_dummy, 0) : (coef + 15) & ~15u;
				la_end[i] = np;
				la_cnt++;
			}
		}
	}
	{
		const uint32_t coef = rec_read(np, h, &plans[ns].rq);
		const int n = plan(&plans[ns].rq, np, coef, ns, ARENA_HALF, 0);

		if (n)
			pf_slot = ns;
		else
			pf_tried = np;
		return n;
	}
}
#endif

#if PIX_M9
/* ---- (M9) the windows of a group of blocks, asked for together -------------------------------------------------- */

/* Without the RSX the SPU asked for each inter block's windows alone, one block ahead (prefetch_next). An 8x8 block's
   luma window has 15 rows, its chroma windows 11 each, and neighbouring blocks with the same reference fetch rows that
   overlap. A list element costs the pixel SPE about 22 ns at 4K (test app 4.08w, every window fetched twice: the forest
   44.3 -> 35.4 pictures/s, London 58.6 -> 50.5, Elden 73.8 -> 66.1). So M9 looks ahead over a group of up to G_BLK
   inter blocks of the row (the intra blocks between them read past), plans their windows together and fetches, per
   reference and plane (U and V together), one rectangle around the windows when that saves list elements: at most
   BOX_MAX bytes a plane and at most twice the bytes of the windows it replaces (the Mac count, results/m9: the
   forest's list elements -28.7 %, its windows -54 %). A prediction's descriptor points into its rectangle with the
   rectangle's span; o stays the first sample's offset in its 16-byte unit, so the convolutions read the same bytes as
   before. Windows beyond the reference's filled border go through plan_slow as before.
   The look ahead walks each block's transform data once (tx_walk) and keeps its end; an inter block's list of transform
   blocks with eob > 0 and the group's descriptors lie at the top of the group's half: do_block takes them from there,
   no block is walked twice (the walk is 2.14 ms a forest frame). It reads no further than the records ring's chunk
   after the current block's (walk_hi): a third chunk would push the current block's out of the ring.
   A group is asked for when a half is free: at the first block of the group before it, so its DMA runs beside that
   whole group's work. Not with the RSX (its own look ahead, prefetch_next) and not for a block that needs both halves
   (64x64 or 32x64 with two references): such a block, and one the look ahead did not reach, is planned as before */
#define G_BLK   8                           /* inter blocks a group */
#define G_DESC  32                          /* predictions a group */
#define GQ_N    16                          /* blocks looked at ahead and not taken yet (a ring) */
#define G_CAP   12                          /* a block's transform blocks with eob > 0 kept (more: do_block walks again) */
#define G_NZ    ((G_CAP + 1) * (int)sizeof(tx_nz))          /* a block's list's room: tx_walk writes up to G_CAP + 1 */
#define G_LTOP  (ARENA_HALF - G_BLK * G_NZ)                 /* a half's lists, from here */
#define G_BTOP  (G_LTOP - G_BLK * 16)                       /* ... its blocks' places in the group (a quadword each) */
#define G_TOP   (G_BTOP - G_DESC * (int)sizeof(mc_desc))    /* ... its descriptors */
#define G_IT    (6 + 2 * (G_DESC / 3))                       /* what a group's list fetches: 6 boxes, 2 windows a reference */
#define G_STOP  (G_TOP - (G_DESC + G_IT) * 16)              /* ... m9_form's scratch (windows, items: no stack for them);
                                                               the windows below */
#define BOX_MAX 8192                        /* a rectangle's bytes a plane (agent-verwaltung, VW3: was 4096; the Mac count, 3.6 - 3.8 % fewer window elements with VW2) */
_Static_assert(G_NZ % 16 == 0 && G_STOP % 16 == 0 && G_STOP >= 11 * 1024,
               "M9: a block's windows (11 KB at most when it does not need both halves) fit below the scratch");
_Static_assert(G_DESC >= 12 && (GQ_N & (GQ_N - 1)) == 0, "M9: a block has at most 12 predictions; the look ahead's ring");

typedef struct {
	int nb, left;                           /* inter blocks; those do_block has not taken yet. A block's place, at G_BTOP in
	                                           the half: (where its transform data start, its first prediction among the
	                                           half's descriptors at G_TOP, how many, 0) - a quadword, written whole */
} mc_group;

/* a block looked at ahead, a quadword written and read whole: its head, the end of its data (16-aligned), its group's
   half << 16 | its place there (-1: an intra block, no windows), its transform blocks with eob > 0 (> G_CAP: not kept) */
static vec_uint4 gq[GQ_N];
static int gq_head, gq_cnt;
static uint32_t gq_next;                    /* where the look ahead goes on: the head after the last block looked at */
static uint32_t gq_tried = ~0u;             /* a group's first block whose references lacked rows: not tried ahead again */
static uint32_t gq_wpos = ~0u, gq_wlim;     /* ... whose data reached walk_hi, and walk_hi then: tried again in a later chunk */
static vec_uint4 gq_kept;                   /* a block walked for a group it did not fit (no room): (head, end, its transform
                                               blocks with eob > 0, its list's place in the arena); head ~0: none */
static mc_group grp[2];

/* the group's one DMA list being written: its elements, the LS place after them, the run of one address high word */
typedef struct {
	mfc_list_element_t *l0;
	uint8_t *abase;
	int ne, seg, segoff, used, tag;
	uint32_t seah;
} g_list;

/* (the group's DMA as one list) a plane's rows of a window or rectangle at the list's end: rows elements and, when rows is
   odd, the last row once more, so that the next ones start on a quadword (list_rows4 writes two a store) and the LS
   places stay those the plan gave (rows rounded up, a row of span bytes each); returns how many */
static inline int g_rows(mfc_list_element_t *l, int rows, uint32_t span, uint32_t ea, uint32_t stride)
{
	list_rows4(l, rows, span, ea, stride);
	if (rows & 1)
		l[rows] = l[rows - 1];
	return (rows + 1) & ~1;
}

/* the list's elements of the run so far as one GETL */
static inline __attribute__((always_inline)) void g_flush(g_list *q)
{
	if (q->ne > q->seg)
		GETL_HI(q->abase + q->segoff, q->seah, q->l0 + q->seg, (uint32_t)(q->ne - q->seg) * 8, q->tag);
	q->seg = q->ne;
	q->segoff = q->used;
}



/* a box's place: whether its windows come in one rectangle; *cb, *cl its bytes (U and V: both planes) and list elements,
   *sp, *rs the rectangle's span and rows (rounded up to even). b: (x0, y0, -x1, -y1) of the windows (at least one),
   t: (n, bytes, list elements, 0) of them one by one (a plane's bytes, rows rounded up to even). Without a branch (a
   select the compiler made a branch of cost 18 cycles a box): plain registers once inlined */
static inline __attribute__((always_inline)) int g_cost(vec_int4 b, vec_int4 t, int cls, int *cb, int *cl, int *sp, int *rs)
{
	const int n = spu_extract(t, 0), tb = spu_extract(t, 1), tl = spu_extract(t, 2);
	const int x0 = spu_extract(b, 0), y0 = spu_extract(b, 1), x1 = -spu_extract(b, 2), y1 = -spu_extract(b, 3);
	const int r = (y1 - y0 + 1) & ~1, s = ((x1 + 15) & ~15) - (x0 & ~15), a = mul16(r, s);
	const int m = (n >= 2) & (a <= BOX_MAX) & (a <= 2 * tb), mm = -m;

	*cb = (tb + ((a - tb) & mm)) << cls;
	*cl = tl + (((r << cls) - tl) & mm);
	*sp = s;
	*rs = r;
	return m;
}

/* a plane's rows of a window or rectangle at the list's end (q's run; a new run, with a GETL of the one before, when the
   address high word differs - never on the console) */
static inline __attribute__((always_inline)) void g_put(g_list *q, int kk, int pl, int s0, int ys, int rows, int span)
{
	const int st = wpl[pl].stride;

	if (__builtin_expect(weah[kk][pl] != q->seah, 0)) {
		g_flush(q);
		q->seah = weah[kk][pl];
	}
	q->ne += g_rows(q->l0 + q->ne, rows, (uint32_t)span, wea[kk][pl] + (uint32_t)(mul16(ys, st) + s0), (uint32_t)st);
	q->used += mul16((rows + 1) & ~1, span);
}

/* a block's (x, y) for luma and chroma, (x, y, x / 2, y / 2): the head's halfwords 1, 0 (mi_col, mi_row) times 8 */
static inline vec_int4 g_xy(rhead h)
{
#ifdef __SPU__
	const vec_uint4 c = (vec_uint4)spu_shuffle(h, h, ((vec_uchar16){ 128, 128, 2, 3, 128, 128, 0, 1, 128, 128, 2, 3, 128, 128, 0, 1 }));

	return (vec_int4)spu_sel(spu_sl(c, 2), spu_sl(c, 3), (vec_uint4)spu_maskb(0xFF00));
#else
	const int x = (int)RH(h, 1) * 8, y = (int)RH(h, 0) * 8;

	return v4i(x, y, x >> 1, y >> 1);
#endif
}

/* an 8x8-or-larger block's vector (row, col: halfwords 0, 1) as (col, row, col, row) */
static inline vec_int4 g_mv(rvec m)
{
#ifdef __SPU__
	return spu_extend((vec_short8)spu_shuffle(m, m, ((vec_uchar16){ 128, 128, 2, 3, 128, 128, 0, 1, 128, 128, 2, 3, 128, 128, 0, 1 })));
#else
	return v4i(RV(m, 1), RV(m, 0), RV(m, 1), RV(m, 0));
#endif
}

/* a descriptor written whole (the Mac model: word by word, as desc_put) */
static inline void desc_vput(mc_desc *d, vec_uint4 v)
{
#ifdef __SPU__
	*(vec_uint4 *)d->w = v;
#else
	d->w[0] = spu_extract(v, 0);
	d->w[1] = spu_extract(v, 1);
	d->w[2] = spu_extract(v, 2);
	d->w[3] = spu_extract(v, 3);
#endif
}

/* a reference's index 0..2 from ref_frame - LAST_FRAME, clamped as plan_block's (without a branch) */
static inline int g_k(int v)
{
	v &= ~(v >> 31);
	return v - ((v - 2) & -(v > 2));
}

/* the costs of reference k's boxes 2k (luma) and 2k + 1 (U and V) renewed, both at once in the lanes (luma, chroma) -
   g_cost's rule, which phase B applies box by box: returns the change of the group's (bytes luma, bytes chroma, list
   elements luma, list elements chroma); bc[k] holds them */
static inline __attribute__((always_inline)) vec_int4 g_upd(const vec_int4 *bx, const vec_int4 *bs, vec_int4 *bc, int k, vec_uint4 *mo)
{
	static const vec_uchar16 p01 = { 0, 1, 2, 3, 16, 17, 18, 19, 4, 5, 6, 7, 20, 21, 22, 23 };   /* (a.w0, b.w0, a.w1, b.w1) */
	const vec_uchar16 p23 = (vec_uchar16)spu_add((vec_ushort8)p01, spu_splats((unsigned short)0x0808));   /* ... w2, w3 */
	const vec_int4 xl = bx[2 * k], xc = bx[2 * k + 1], sl = bs[2 * k], sc = bs[2 * k + 1];
	const vec_int4 X0 = spu_shuffle(xl, xc, p01);                         /* (x0 L, x0 C, y0 L, y0 C) */
	const vec_int4 X1 = spu_sub(spu_splats(0), spu_shuffle(xl, xc, p23));  /* (x1 L, x1 C, y1 L, y1 C) */
	const vec_int4 SP = spu_sub(spu_and(spu_add(X1, 15), ~15), spu_and(X0, ~15));          /* lanes 0, 1: spans */
	const vec_int4 R = spu_rlqwbyte(spu_and(spu_add(spu_sub(X1, X0), 1), ~1), 8);           /* lanes 0, 1: rows */
	const vec_int4 A = spu_madd((vec_short8)SP, (vec_short8)R, spu_splats(0));             /* lanes 0, 1: a plane's bytes */
	const vec_int4 NT = spu_shuffle(sl, sc, p01);                         /* (n L, n C, tb L, tb C) */
	const vec_int4 TB = spu_rlqwbyte(NT, 8), TL = spu_shuffle(sl, sc, p23);   /* lanes 0, 1: tb; tl */
	const vec_uint4 M = spu_and(spu_and(spu_cmpgt(NT, 1), spu_cmpgt(spu_splats(BOX_MAX + 1), A)),
	                            spu_cmpgt(spu_add(spu_add(TB, TB), 1), A));   /* lanes 0, 1: one rectangle */
	const vec_int4 C1 = (vec_int4)spu_maskb(0x0F00);                     /* lane 1 (chroma: U and V) */
	const vec_int4 CB = spu_sel(TB, A, M), R2 = spu_add(R, spu_and(R, C1));
	static const vec_uchar16 pcl = { 0, 1, 2, 3, 4, 5, 6, 7, 16, 17, 18, 19, 20, 21, 22, 23 };   /* (a.w0, a.w1, b.w0, b.w1) */
	const vec_int4 N = spu_shuffle(spu_add(CB, spu_and(CB, C1)), spu_sel(TL, R2, M), pcl);   /* (cb L, cb C, cl L, cl C) */
	const vec_int4 d = spu_sub(N, bc[k]);

	bc[k] = N;
	*mo = spu_and(M, (vec_uint4)spu_maskb(0xFF00));   /* (VW2: lanes 0, 1 - whether luma, chroma come in one rectangle) */
	return d;
}

/* the next group into half s (free): the blocks from gq_next on, no further than lim in the records; returns how many
   predictions it asked for (0: none - the blocks it looked at are kept all the same). Written for the SPU (the fifth
   version; the fourth cost twice plan_block's cycles, a quarter of them branches the compiler made of selects):
   - an inter block of 8x8 or more (99.7 %; smaller ones end the group and are planned by themselves): its luma and
     chroma prediction of a reference at once in the lanes of one vector (x, y, x / 2, y / 2) - window, sizes, the
     three descriptors and both boxes' changes by shuffles, no branch;
   - the boxes stay vectors ((x0, y0, -x1, -y1), empty: all lanes the largest int, so that one minimum takes a window
     in); a block renews the costs of the boxes it touches only (a running sum);
   - every quadword it keeps (the look ahead's entry, a block's place in the group, a descriptor) is written whole */
static __attribute__((noinline)) int m9_form(int s, uint32_t lim)
{
	/* (vector constants as their bytes, a word's big-endian: the same on the SPU and in the Mac model) */
	static const vec_uchar16 p_wl = { 0, 1, 2, 3, 4, 5, 6, 7, 16, 17, 18, 19, 20, 21, 22, 23 };   /* (xs, ys, -xe, -ye) luma */
	static const vec_uchar16 p_12 = { 0, 1, 2, 3, 16, 17, 18, 19, 8, 9, 10, 11, 24, 25, 26, 27 };   /* d1, d2 luma, chroma */
	static const vec_uchar16 p_dl = { 128, 128, 128, 128, 0, 1, 2, 3, 4, 5, 6, 7, 16, 17, 18, 19 };   /* (0, d1, d2, box) */
	static const vec_uchar16 p_du = { 128, 128, 128, 128, 8, 9, 10, 11, 12, 13, 14, 15, 20, 21, 22, 23 };   /* ... U */
	static const vec_uchar16 p_al = { 128, 128, 128, 128, 0, 1, 2, 3, 16, 17, 18, 19, 128, 128, 128, 128 };   /* (0, bytes, rows, 0) */
	/* ... the chroma ones: each byte 8 more (a pattern byte from 128 on stays one that gives 0) */
	const vec_uchar16 p_wc = (vec_uchar16)spu_add((vec_ushort8)p_wl, spu_splats((unsigned short)0x0808));
	const vec_uchar16 p_ac = (vec_uchar16)spu_add((vec_ushort8)p_al, spu_splats((unsigned short)0x0808));
	const vec_uint4 c_m01 = (vec_uint4)spu_maskb(0xFF00);                    /* lanes 0, 1 */
	const vec_int4 c_one = spu_slqwbyte(spu_splats(1), 12);                  /* (1, 0, 0, 0) */
	const vec_int4 c_k01 = spu_rlmaskqwbyte(c_one, -4);                      /* (0, 1, 0, 0) */
	const vec_uint4 c_k03 = (vec_uint4)spu_or(c_k01, spu_sl(c_k01, 1));      /* (0, 3, 0, 0) */
	mc_group *const g = &grp[s];
	uint8_t *const abase = warena + s * ARENA_HALF;
	mc_desc *const gd = (mc_desc *)(abase + G_TOP);
	vec_uint4 *const gb = (vec_uint4 *)(abase + G_BTOP);   /* its blocks' places */
	vec_int4 *const gwv = (vec_int4 *)(abase + G_STOP);    /* a prediction's window (xs, ys, -xe, -ye): luma's and U's
	                                                          (V's is U's); then the list's items */
	vec_int4 bx[6], bs[6], bc[3], grl[3];   /* the boxes [k * 2 + class]: (x0, y0, -x1, -y1), (n, bytes, list, 0); a
	                                           reference's boxes' costs (g_upd); reference k's last rows as (-, luma, -,
	                                           chroma) */
	const vec_int4 glim = v4i(G_STOP, 0x7FFFFFFF, LIST_HALF - 2, 0x7FFFFFFF);
	vec_int4 tot = spu_splats(0);           /* the group's costs, as bc's (bytes below the scratch, list elements) */
	vec_uint4 bm[3];                        /* (agent-verwaltung, VW2) reference k's boxes in one rectangle (lanes 0 luma,
	                                           1 chroma): a block that would break one up ends the group (its windows would
	                                           come one by one: the Mac count, 4 - 5 % fewer window elements) */
	uint32_t um = 0;                        /* the boxes that have windows */
	int nb = 0, nd = 0, j;
	uint32_t np = gq_next;

	if ((np == gq_wpos) & (lim == gq_wlim))
		return 0;                           /* (the same block reached the same limit before) */
	for (j = 0; j < 6; j++) {
		bx[j] = spu_splats(0x7FFFFFFF);
		bs[j] = spu_splats(0);
	}
	for (j = 0; j < 3; j++) {
		bc[j] = spu_splats(0);
		bm[j] = spu_splats(0u);
		grl[j] = v4i(0x7FFFFFFF, rlim_y[j], 0x7FFFFFFF, rlim_c[j]);
	}
	walk_hi = lim;
	for (;;) {
		rhead h;
		rvec mv0, mv1;
		uint32_t w0, w1, w2, coef, end, nzn = 0;
		int bsize, inter, two, n = 0;

		for (;;) {
			if (__builtin_expect((np + 16 > job.records_bytes) | (np + 48 > lim), 0))
				goto done;
			h = rec_q16(np);
			w0 = RH(h, 0);
			w1 = RH(h, 1);
			if (__builtin_expect(!(((w0 == VP9_REC_TILE_HI) & (w1 == VP9_REC_TILE_LO)) | ((w0 == VP9_REC_END) & (w1 == VP9_REC_END))), 1))
				break;
			np += 16;
		}
		w2 = RH(h, 2);
		bsize = (int)(w2 >> 8);
		inter = (w2 & VP9_RB_INTER) != 0;
		if (__builtin_expect(((int)(w0 >> 3) != p1_sbr) | (w0 >= (uint32_t)mi_rows) | (w1 >= (uint32_t)mi_cols) | (bsize >= BLOCK_SIZES) |
		                     (gq_cnt == GQ_N), 0))
			break;                          /* (the next superblock row: its start runs pass 2 in the arena) */
		coef = np + 16;
		two = (w2 & VP9_RB_COMPOUND) != 0;
		mv0 = head_mv(h);
		mv1 = rec_v16(coef);                /* (a block with two references: its second vector; else not used) */
		if (__builtin_expect(inter, 1)) {
			if (__builtin_expect((nb == G_BLK) | (nd + 6 > G_DESC) | (bsize < BLOCK_8X8) |
			                     (two & ((bsize == BLOCK_64X64) | (bsize == BLOCK_32X64))) | (np == gq_tried), 0)) {
				if (nb == 0)
					gq_tried = np;          /* (planned by itself when it comes) */
				break;
			}
			coef += (uint32_t)two << 4;     /* (rec_read's for 8x8 and up: the second vector after the head) */
		}
		/* its data walked first: its end, an inter block's list into its place at the top of the half (one that then
		   does not fit the group is walked again by do_block - once a group) */
		if (w2 & VP9_RB_COEFS) {
			tx_nz *const l = inter ? (tx_nz *)(abase + G_LTOP + nb * G_NZ) : &nz_dummy;
			const vec_uint4 kw = gq_kept;

			if (__builtin_expect(spu_extract(kw, 0) == np, 0)) {
				/* walked for the group before, which it did not fit: its end and list (when kept) from there - the
				   other half's slot, which no one writes before this group is formed */
				const int kn = (int)spu_extract(kw, 2), kc = kn <= G_CAP ? kn : 0;
				const tx_nz *const kl = (const tx_nz *)(warena + spu_extract(kw, 3));
				int i;

				for (i = 0; i < kc; i++)
					l[i] = kl[i];
				end = spu_extract(kw, 1);
				nz_n = kn;
			} else
				end = tx_walk(coef, bsize, (int)(RH(h, 3) >> 8) & 3, (int)w0, (int)w1, l, inter ? G_CAP : 0);
			if (__builtin_expect(!end, 0)) {   /* its data reach walk_hi: not looked at now */
				gq_wpos = np;
				gq_wlim = lim;
				break;
			}
			nzn = (uint32_t)nz_n;
		} else
			end = (coef + 15) & ~15u;
		if (__builtin_expect(inter, 1)) {
			/* its predictions as plan_block makes them (per reference luma, U, V), each window into its box; the boxes
			   it can touch kept for a way back */
			const uint32_t rf = RH(h, 5);
			const int ka = g_k((int)(int8_t)(rf >> 8) - LAST_FRAME);
			const int kb = ka + ((g_k((int)(int8_t)(rf & 0xFF) - LAST_FRAME) - ka) & -two);
			const int a0 = 2 * ka, b0 = 2 * kb;
			const vec_int4 sxa0 = bx[a0], sxa1 = bx[a0 + 1], sxb0 = bx[b0], sxb1 = bx[b0 + 1];
			const vec_int4 ssa0 = bs[a0], ssa1 = bs[a0 + 1], ssb0 = bs[b0], ssb1 = bs[b0 + 1];
			const vec_int4 sca = bc[ka], scb = bc[kb];
			const vec_int4 MV0 = g_mv(mv0), MV1 = g_mv(mv1);
			const int lw = num_8x8_w[bsize] * 8, lh = num_8x8_h[bsize] * 8, filt = (int)(RH(h, 3) >> 4) & 3;
			const vec_int4 P = g_xy(h), SZ = v4i(lw, lh, lw >> 1, lh >> 1);
			const vec_int4 WH = spu_or(spu_sl(SZ, 16), spu_rlqwbyte(spu_sl(SZ, 8), 4));   /* lanes 0, 2: w << 16 | h << 8 */
			uint32_t bad = 0;
			int ref;

			for (ref = 0;; ref++) {
				/* lanes (luma x, luma y, chroma x, chroma y), as g_one: the vector in 1/16 sample (luma's doubled),
				   its subpel part and the window around the filter (8 taps where there is a subpel part) */
				const int k = ka + ((kb - ka) & -ref), k2 = 2 * k;
				const vec_int4 MV = spu_sel(MV0, MV1, spu_splats((unsigned int)-ref));
				const vec_int4 SMV = spu_sel(MV, spu_sl(MV, 1), c_m01);
				const vec_int4 SUB = spu_and(SMV, 15);
				const vec_int4 P0 = spu_add(P, spu_rlmaska(SMV, -4));
				const vec_int4 M8 = (vec_int4)spu_cmpgt(SUB, 0);
				const vec_int4 S = spu_sub(P0, spu_and(M8, 3)), E = spu_add(spu_add(P0, SZ), spu_and(M8, 4));
				const vec_int4 NE = spu_sub(spu_splats(0), E);
				const vec_int4 wl = spu_shuffle(S, NE, p_wl), wc = spu_shuffle(S, NE, p_wc);
				const vec_int4 RR = spu_rlqwbyte(spu_and(spu_add(spu_sub(E, S), 1), ~1), 4);     /* lanes 0, 2: rows (even) */
				const vec_int4 SP = spu_sub(spu_and(spu_add(E, 15), ~15), spu_and(S, ~15));    /* lanes 0, 2: spans */
				const vec_int4 AR = spu_madd((vec_short8)SP, (vec_short8)RR, spu_splats(0));   /* lanes 0, 2: bytes */
				const vec_int4 D1 = spu_or(spu_sl(spu_and(S, 15), 24), WH);
				const vec_int4 D2 = spu_or(spu_or(spu_sl(SUB, 8), spu_rlqwbyte(SUB, 4)), spu_splats(ref << 24 | filt << 16));
				const vec_int4 T = spu_shuffle(D1, D2, p_12), KB = spu_add(spu_splats(k2), c_k01);
				const vec_uint4 dl = (vec_uint4)spu_shuffle(T, KB, p_dl);
				const vec_uint4 du = (vec_uint4)spu_or(spu_shuffle(T, KB, p_du), c_k01);
				const vec_int4 c0 = bx[k2], c1 = bx[k2 + 1];

				/* the reference lacks rows, or a window lies beyond the filled border: not ahead */
				bad |= g_any(spu_or(spu_cmpgt(E, grl[k]), spu_or(spu_cmpgt(g_lim[0], wl), spu_cmpgt(g_lim[1], wc))));
				bx[k2] = spu_sel(c0, wl, spu_cmpgt(c0, wl));
				bx[k2 + 1] = spu_sel(c1, wc, spu_cmpgt(c1, wc));
				bs[k2] = spu_add(bs[k2], spu_or(spu_shuffle(AR, RR, p_al), c_one));
				bs[k2 + 1] = spu_add(bs[k2 + 1], spu_or(spu_shuffle(AR, spu_sl(RR, 1), p_ac), c_one));
				gwv[nd + n] = wl;
				gwv[nd + n + 1] = wc;
				desc_vput(&gd[nd + n], dl);
				desc_vput(&gd[nd + n + 1], du);
				desc_vput(&gd[nd + n + 2], spu_xor(du, c_k03));   /* (V: plane 2) */
				um |= 3u << k2;
				n += 3;
				if (__builtin_expect(ref == two, 1))   /* (VW1: one reference, 96 %: no hint back) */
					break;
			}
			if (__builtin_expect(!bad, 1)) {
				/* with it the group's windows must fit below the descriptors, and their list elements a half's */
				const int nr = two & (kb != ka);
				vec_int4 nt = tot, h2;
				vec_uint4 mk[2], fl = spu_splats(0u);
				int r;

				for (r = 0;; r++) {         /* (the boxes of a second reference: a second turn) */
					const int kk = ka + ((kb - ka) & -r);

					nt = spu_add(nt, g_upd(bx, bs, bc, kk, &mk[r]));
					fl = spu_or(fl, spu_andc(bm[kk], mk[r]));   /* (VW2: a rectangle broken up) */
					if (__builtin_expect(r == nr, 1))   /* (VW1) */
						break;
				}
				h2 = spu_add(nt, spu_rlqwbyte(nt, 4));   /* lanes 0, 2: bytes, list elements */
				if (__builtin_expect((g_any(spu_cmpgt(h2, glim)) | g_any(fl)) == 0, 1)) {
					tot = nt;
					bm[ka] = mk[0];
					bm[kb] = mk[nr];
				} else
					bad = 4;
			}
			if (__builtin_expect(bad != 0, 0)) {   /* (all it changed undone; um may keep a box with no window) */
				bx[b0] = sxb0;
				bx[b0 + 1] = sxb1;
				bs[b0] = ssb0;
				bs[b0 + 1] = ssb1;
				bc[kb] = scb;
				bx[a0] = sxa0;
				bx[a0 + 1] = sxa1;
				bs[a0] = ssa0;
				bs[a0 + 1] = ssa1;
				bc[ka] = sca;
				if (nb == 0)
					gq_tried = np;          /* (planned when it comes: it waits for the rows, plan_slow builds the window) */
				if ((bad == 4) & ((w2 & VP9_RB_COEFS) != 0))   /* (its walk for the next group, which starts with it) */
					gq_kept = (vec_uint4)v4i((int)np, (int)end, (int)nzn, (int)(abase - warena) + G_LTOP + nb * G_NZ);
				break;
			}
			gb[nb] = (vec_uint4)v4i((int)coef, nd, n, 0);   /* (the block in the group) */
			nd += n;
		}
		gq[(gq_head + gq_cnt) & (GQ_N - 1)] = (vec_uint4)v4i((int)np, (int)end, inter ? s << 16 | nb : -1, (int)nzn);
		nb += inter;
		gq_cnt++;
		np = end;
	}
done:
	walk_hi = ~0u;
	gq_next = np;
	if (!nb)
		return 0;
	{
		/* the rectangles, then the windows by themselves, all in one DMA list: their places in the half follow each
		   other as the list's elements do, so one GETL takes the group (one a run of the same address high word, which on
		   the console is all of them). The places first, then one loop writes the list (one copy of g_put: the list's
		   state stays in registers) */
		vec_int4 mrg[6];                    /* a box: (one rectangle, its place minus y0 * span + s0, span, a plane's bytes) */
		vec_int4 *const it = gwv + G_DESC;  /* what the list fetches: (box, s0, y0, rows | span << 16), G_IT at most */
		g_list q;
		int ni = 0, used = 0, i;

		for (j = 0; j < 6; j++)
			mrg[j] = spu_splats(0);
		while (um) {
			const int k = 31 - (int)__builtin_clz(um & -um);
			int cb, cl, sp, rs;

			um &= um - 1;
			if (__builtin_expect(spu_extract(bs[k], 0) != 0, 1) &&
			    __builtin_expect(g_cost(bx[k], bs[k], k & 1, &cb, &cl, &sp, &rs), 1)) {
				const int s0 = spu_extract(bx[k], 0) & ~15, y0 = spu_extract(bx[k], 1), rows = -spu_extract(bx[k], 3) - y0;
				const int a = mul16(rs, sp);

				mrg[k] = v4i(1, used - mul16(y0, sp) - s0, sp, a);
				it[ni++] = v4i(k, s0, y0, rows | sp << 16);
				used += a << (k & 1);
			}
		}
		for (j = 0; j < nd; j += 3) {
			/* a reference's three predictions: luma (box b), U and V (box b + 1) */
			const int b = (int)(gd[j].w[3] & 255);
			const vec_int4 wl = gwv[j], wc = gwv[j + 1], ml = mrg[b], mc = mrg[b + 1];
			const int xl = spu_extract(wl, 0), yl = spu_extract(wl, 1), xc = spu_extract(wc, 0), yc = spu_extract(wc, 1);
			uint32_t w0l, w0u, w0v;

			if (__builtin_expect(spu_extract(ml, 0) != 0, 1)) {
				const int sp = spu_extract(ml, 2);

				w0l = (uint32_t)(spu_extract(ml, 1) + mul16(yl, sp) + (xl & ~15)) << 16 | (uint32_t)sp;
			} else {                        /* (by itself, at the end) */
				const int s0 = xl & ~15, sp = ((-spu_extract(wl, 2) + 15) & ~15) - s0, rows = -spu_extract(wl, 3) - yl;

				w0l = (uint32_t)used << 16 | (uint32_t)sp;
				it[ni++] = v4i(b, s0, yl, rows | sp << 16);
				used += mul16((rows + 1) & ~1, sp);
			}
			if (__builtin_expect(spu_extract(mc, 0) != 0, 1)) {
				const int sp = spu_extract(mc, 2), o = spu_extract(mc, 1) + mul16(yc, sp) + (xc & ~15);

				w0u = (uint32_t)o << 16 | (uint32_t)sp;
				w0v = (uint32_t)(o + spu_extract(mc, 3)) << 16 | (uint32_t)sp;
			} else {
				const int s0 = xc & ~15, sp = ((-spu_extract(wc, 2) + 15) & ~15) - s0, rows = -spu_extract(wc, 3) - yc;
				const int a = mul16((rows + 1) & ~1, sp);

				w0u = (uint32_t)used << 16 | (uint32_t)sp;
				w0v = (uint32_t)(used + a) << 16 | (uint32_t)sp;
				it[ni++] = v4i(b + 1, s0, yc, rows | sp << 16);
				used += 2 * a;
			}
			desc_w0(&gd[j], w0l);
			desc_w0(&gd[j + 1], w0u);
			desc_w0(&gd[j + 2], w0v);
		}
		q.l0 = wlist + s * LIST_HALF;
		q.abase = abase;
		q.ne = q.seg = q.segoff = q.used = 0;
		q.tag = TAG_WIN + s;
		q.seah = weah[0][0];
#pragma GCC unroll 1
		for (i = 0; i < ni; i++) {
			const vec_int4 e = it[i];
			const int bk = spu_extract(e, 0), s0 = spu_extract(e, 1), y0 = spu_extract(e, 2), rs = spu_extract(e, 3);
			int pl;

#pragma GCC unroll 1
			for (pl = bk & 1; pl <= 2 * (bk & 1); pl++)   /* (luma; U, then V) */
				g_put(&q, bk >> 1, pl, s0, y0, rs & 0xFFFF, rs >> 16);
		}
		g_flush(&q);
	}
	g->nb = g->left = nb;
	pf_slot = s;
	return nd;
}

/* (never seen: the records gave another block than the look ahead took) all of it dropped, nothing in flight */
static __attribute__((noinline)) void m9_drop(void)
{
	wait_tags(3u << TAG_WIN);
	gq_cnt = 0;
	grp[0].left = grp[1].left = 0;
	pf_slot = -1;
}
#endif

/* the mode info the loop filter masks read (quadword 0 of vp9_mi: sb_type, mode, tx_size, skip, segment_id,
   ref_frame[2]; the rest 0), by one store; the vectors after it are not read there */
_Static_assert(offsetof(vp9_mi, mode) == 1 && offsetof(vp9_mi, tx_size) == 3 && offsetof(vp9_mi, skip) == 4 &&
               offsetof(vp9_mi, segment_id) == 5 && offsetof(vp9_mi, ref_frame) == 8, "vp9_mi's first quadword moved");

static inline void mi_put(vp9_mi *m, rhead h, int skip)
{
#ifdef __SPU__
	const vec_uchar16 pick = { 4, 8, 0x80, 6, 0x80, 7, 0x80, 0x80, 10, 11, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80 };
	const vec_uchar16 keep = { 0xFF, 0xFF, 0, 3, 0, 15, 0, 0, 0xFF, 0xFF, 0, 0, 0, 0, 0, 0 };
	const vec_uchar16 q = spu_and(spu_shuffle((vec_uchar16)h, (vec_uchar16)h, pick), keep);

	*(vec_uchar16 *)m = spu_insert((unsigned char)skip, q, 4);
#else
	memset(m, 0, sizeof(*m));
	m->sb_type = (uint8_t)(RH(h, 2) >> 8);
	m->mode = (uint8_t)(RH(h, 4) >> 8);
	m->tx_size = (uint8_t)((RH(h, 3) >> 8) & 3);
	m->segment_id = (uint8_t)(RH(h, 3) & 15);
	m->ref_frame[0] = (int8_t)(RH(h, 5) >> 8);
	m->ref_frame[1] = (int8_t)(RH(h, 5) & 0xFF);
	m->skip = (uint8_t)skip;
#endif
}

/* sbgrid rows r0.. (nr), columns c0.. (nc) = m: a row of 8 pointers is two quadwords, each written once */
static inline void grid_put(int r0, int c0, int nr, int nc, vp9_mi *m)
{
#ifdef __SPU__
	const vec_uint4 v = spu_splats((uint32_t)m);
	const uint32_t bits = ((1u << nc) - 1) << (8 - c0 - nc);   /* bit 7: column 0 */
	const vec_uint4 s0 = spu_maskw(bits >> 4), s1 = spu_maskw(bits & 15);
	vec_uint4 *q = (vec_uint4 *)(sbgrid + r0 * 8);
	int r;

	for (r = 0; r < nr; r++, q += 2) {
		q[0] = spu_sel(q[0], v, s0);
		q[1] = spu_sel(q[1], v, s1);
	}
#else
	int x, y;

	for (y = 0; y < nr; y++)
		for (x = 0; x < nc; x++)
			sbgrid[(r0 + y) * 8 + c0 + x] = m;
#endif
}

/* a transform block's coefficients for libvpx's C transforms (PIXJ_C_TX, lossless frames, the self-test). On the SPU
   they borrow the convolutions' scratch rows (simd_mc.h): a block's convolutions are done before its transform
   blocks, and the local store has no 4 KB to spare (3.45) */
#if PIX_SIMD
_Static_assert(sizeof(mc_t) >= 32 * 32 * sizeof(tran_low_t), "the coefficients fit the convolutions' scratch rows");
#define dq ((tran_low_t *)mc_t)
#else
static tran_low_t dq[32 * 32] __attribute__((aligned(16)));
#endif

#if PIX_SIMD
/* (M3.3) the residuals of an inter block's transform blocks with eob > 0 as tx_walk listed them (nzl[0 .. n - 1], in
   the order of the walk, which is libvpx's): DCT_DCT, libvpx's _1 shortcut for a DC alone. Eob, count and coefficients
   straight from the records ring: do_block calls it when all the block's transform data lie in the chunk rec_u16 last
   asked for */
#if PIX_M9
static inline __attribute__((always_inline)) void tx_resid_nz(sb_buf *b, const tx_nz *nzl_, int n)   /* (M9: the list given) */
#define NZL nzl_
#else
static inline __attribute__((always_inline)) void tx_resid_nz(sb_buf *b, int n)
#define NZL nzl
#endif
{
	int j;

	for (j = 0; j < n; j++) {
		const int tx_size = (int)NZL[j].tx, stride = (int)NZL[j].stride, lg = tx_size + 2;
		const uint32_t mask = (1u << (2 * lg)) - 1;
		const uint16_t *p = (const uint16_t *)(rring + (NZL[j].pos & (RCHUNK * RSLOT - 1))), *q = p + 2;
		const uint32_t eob = p[0], cnt = p[1];
		uint8_t *dst = (uint8_t *)b + NZL[j].off;
		uint32_t k, por = 0;                /* the positions or-ed (itx_run: their rows and columns, M3.6) */

		if ((eob == 1) & (cnt == 1) & (q[0] == 0)) {
			itx_dc(tx_size, (int16_t)q[1], dst, stride);   /* libvpx's _1 shortcut */
			continue;
		}
		itx_clear(tx_size);
		/* two coefficients a loop: the second's position is worked out while the first goes in (the stores stay in
		   order: two may land in one quadword) */
		for (k = 0; k + 1 < cnt; k += 2) {
			const uint32_t cp = q[2 * k] & mask, cp2 = q[2 * k + 2] & mask;

			por |= cp | cp2;
			itx_put(tx_size, cp, (int16_t)q[2 * k + 1]);
			itx_put(tx_size, cp2, (int16_t)q[2 * k + 3]);
		}
		if (k < cnt) {
			const uint32_t cp = q[2 * k] & mask;

			por |= cp;
			itx_put(tx_size, cp, (int16_t)q[2 * k + 1]);
		}
		itx_run(tx_size, DCT_DCT, por, dst, stride);
		itx_unclear(tx_size, por);
	}
}
#undef NZL
#endif

#if PIX_IP2
/* (leaf 3.3, M4) an intra block's transform blocks, plane by plane in raster order (libvpx's): each predicted - the
   function for its mode and size (ip2_tab), which builds its edges without a branch - then its residual added: eob,
   count and coefficients straight from the records ring, two coefficients a turn, as tx_resid_nz (do_block calls it
   when all the block's transform data lie in the chunk rec_u16 last asked for, the two bytes after them too: a
   transform block's count is read with its eob). One loop a plane: the transform block's place, the frame's rows and
   columns left and the edges' flags worked out without a branch (as tx_walk). Until 0.4.1 the loop of do_block did
   this with two rec_u16 a coefficient and predict_intra's edges with a branch for each case. coefs: the block has
   transform data (a constant: the loop twice) */
static inline __attribute__((always_inline)) void intra_block(sb_buf *b, rhead hd, int bsize, int mi_row, int mi_col, int tx_y, int mode,
                                                              int uv_mode, int tile_col_start, int to_right, int to_bottom,
                                                              uint32_t coef, const int coefs)
{
	static const uint16_t pl_off[3] = { YS + 16, sizeof(sbb[0].y) + CS + 16, sizeof(sbb[0].y) + sizeof(sbb[0].u) + CS + 16 };
	const int bw = num_8x8_w[bsize], bh = num_8x8_h[bsize];
	const int tx_uv = bsize < BLOCK_8X8 ? TX_4X4 : MIN(tx_y, max_txsize[uv_bsize[bsize]]);
	const uint32_t top0 = mi_row > 0, left0 = mi_col > tile_col_start, sub = -(uint32_t)(bsize < BLOCK_8X8);
	const uint16_t *p = (const uint16_t *)(rring + (coef & (RCHUNK * RSLOT - 1)));
	int plane;

	for (plane = 0; plane < 3; plane++) {
		/* (the plane's values by masks: GCC made a branch of every ?: on the plane) */
		const uint32_t ch = -(uint32_t)(plane != 0);  /* chroma */
		const int ss = (plane + 1) >> 1, tx_size = (int)(((uint32_t)tx_y & ~ch) | ((uint32_t)tx_uv & ch)), step = 1 << tx_size;
		const int stride = YS - (int)((YS - CS) & ch);
		const int n4_w = (bw << 1) >> ss, n4_h = (bh << 1) >> ss;
		const int max_w = n4_w + ((to_right >> (5 + ss)) & (to_right >> 31));
		const int max_h = n4_h + ((to_bottom >> (5 + ss)) & (to_bottom >> 31));
		const int cols0 = (max_w + step - 1) >> tx_size, rows0 = (max_h + step - 1) >> tx_size;
		const int cols = cols0 & ~(cols0 >> 31), rows = rows0 & ~(rows0 >> 31);   /* (as tx_walk) */
		const int px = (mi_col * 8) >> ss, py = (mi_row * 8) >> ss;
		const int rr0 = (frame_w8 >> ss) - px, br0 = (frame_h8 >> ss) - py;
		const uint32_t mask = (16u << (2 * tx_size)) - 1;   /* a coefficient's position */
		const int rstep = (4 * stride) << tx_size;          /* a row of transform blocks */
		/* the mode: chroma's, a sub-8x8 luma block's 4x4 ones (msub), or the block's; the transform type: by the
		   mode for luma below 32x32 (DCT_DCT is 0) */
		const uint32_t msub = sub & ~ch, mfix = (ch & (uint32_t)uv_mode) | (~ch & (uint32_t)mode);
		const uint32_t ttm = ~ch & -(uint32_t)(tx_size != TX_32X32);
		uint8_t *rowp = (uint8_t *)b + pl_off[plane] + mul16((mi_row & 7) * 8 >> ss, stride) + ((mi_col & 7) * 8 >> ss);
		int i = mul16(rows, cols), r = 0, c = 0;
		/* a transform block's mode (sub-8x8: the 4x4 blocks' modes, bmode[2 row + col] = head halfword 6 + row, high
		   byte for col 0; row & 1: the look one block past the last stays in the head) and its edges' flags (row, col
		   in 4x4 blocks) */
#if PIX_P1
	/* (leaf 3.8, P1) the same values with masks: GCC made a branch of the shift by (col == 0) << 3 and of the
	   (col + step < n4_w) << 2 (the sign of col + step - n4_w) */
#define IB_MODE(row, col)                                                                                               \
	(int)((msub & ((((RH(hd, 6 + ((row) & 1)) >> 8) & -(uint32_t)((col) == 0)) | (RH(hd, 6 + ((row) & 1)) & ~-(uint32_t)((col) == 0))) & 255)) | \
	      (~msub & mfix))
#define IB_AV(row, col)                                                                                                 \
	(((uint32_t)((col) != 0) | left0) | ((uint32_t)((row) != 0) | top0) << 1 | ((uint32_t)((col) + step - n4_w) >> 31) << 2)
#else
#define IB_MODE(row, col)                                                                                               \
	(int)((msub & ((RH(hd, 6 + ((row) & 1)) >> ((uint32_t)((col) == 0) << 3)) & 255)) | (~msub & mfix))
#define IB_AV(row, col)                                                                                                 \
	(((uint32_t)((col) != 0) | left0) | ((uint32_t)((row) != 0) | top0) << 1 | (uint32_t)((col) + step < n4_w) << 2)
#endif
		int imode = IB_MODE(0, 0);
		uint32_t av = IB_AV(0, 0);
		ip2_fn *fn = ip2_for(tx_size, imode, av);   /* (one transform block ahead: the call's target is known early, so the
		                                               compiler hints it) */

		while (i > 0) {
			const int row = r << tx_size, col = c << tx_size, im = imode;
			uint8_t *const dst = rowp + 4 * col;

			fn(dst, stride, av, rr0 - 4 * col, br0 - 4 * row);
			{
				const int w = -(++c == cols);   /* (the row's last: on to the next row) */

				r -= w;
				c &= ~w;
				rowp += w & rstep;
			}
			imode = IB_MODE(r << tx_size, c << tx_size);
			av = IB_AV(r << tx_size, c << tx_size);
			fn = ip2_for(tx_size, imode, av);
			if (coefs) {
				const uint32_t eob = p[0], cnt = p[1];   /* (eob 0: the count is not looked at) */

				if (P1X(eob != 0, 1)) {
					const int tt = (int)(ttm & intra_mode_to_tx_type[im]);
					const uint16_t *q = p + 2;

					/* (leaf 3.8, P1: an intra block's transform blocks have more than a DC as a rule) */
					if (P1X((eob == 1) & (cnt == 1) & (q[0] == 0) & (tt == DCT_DCT), 0)) {
						itx_dc(tx_size, (int16_t)q[1], dst, stride);   /* libvpx's _1 shortcut */
					} else {
						uint32_t k, por = 0;   /* the positions or-ed (itx_run: their rows and columns) */

						itx_clear(tx_size);
						for (k = 0; k + 1 < cnt; k += 2) {
							const uint32_t cp = q[2 * k] & mask, cp2 = q[2 * k + 2] & mask;

							por |= cp | cp2;
							itx_put(tx_size, cp, (int16_t)q[2 * k + 1]);
							itx_put(tx_size, cp2, (int16_t)q[2 * k + 3]);
						}
						if (k < cnt) {
							const uint32_t cp = q[2 * k] & mask;

							por |= cp;
							itx_put(tx_size, cp, (int16_t)q[2 * k + 1]);
						}
						itx_run(tx_size, tt, por, dst, stride);
						itx_unclear(tx_size, por);
					}
				}
				p += 1 + (eob ? 1 + 2 * cnt : 0);   /* (halfwords: 2 or 4 + 4 * count bytes) */
			}
			i--;
		}
#undef IB_AV
#undef IB_MODE
	}
}
#endif

/* the block at the records' position pos (head hd); returns the position after its transform data. Inlined into pass1,
   so that its registers are saved once a frame, not once a block */
static inline __attribute__((always_inline)) uint32_t do_block(uint32_t pos, rhead hd, int tile_col_start, p1_stats *st)
{
#if PIX_P1
	/* (leaf 3.8, P1) the flags as masks (pf_slot & 1: a valid plan to look at; the test is masked out for -1) */
	const int pfs = pf_slot;
	const int prefetched = (pfs >= 0) & (plans[pfs & 1].m.f.pos == pos);
#else
	const int prefetched = pf_slot >= 0 && plans[pf_slot].m.f.pos == pos;
#endif
	const uint32_t tf = RH(hd, 2), tsg = RH(hd, 3), md = RH(hd, 4);
	const int bsize = (int)(tf >> 8), mi_row = (int)RH(hd, 0), mi_col = (int)RH(hd, 1);
	const int tx_y = (int)(tsg >> 8) & 3, mode = (int)(md >> 8), uv_mode = (int)(md & 0xFF);
	const int bw = num_8x8_w[bsize], bh = num_8x8_h[bsize];
	const int to_right = ((mi_cols - bw - mi_col) * 8) * 8, to_bottom = ((mi_rows - bh - mi_row) * 8) * 8;
	const int has_coefs = (tf & VP9_RB_COEFS) != 0, is_inter = (tf & VP9_RB_INTER) != 0;
	/* inter blocks this SPU predicts itself: all, or with PIXJ_RSX_PRED only those with two references (with
	   PIXJ_RSX_CHECK all again, and the RSX's are compared with them) */
#if PIX_P1
	const uint32_t two = -(uint32_t)((int8_t)(RH(hd, 5) & 0xFF) > INTRA_FRAME);
	const int rsx_block = is_inter & (rsx_pred != 0) & (int)((((rsx_sizes & ~two) | (rsx_sizes2 & two)) >> bsize) & 1);
	const int mc = is_inter & ((rsx_block ^ 1) | (rsx_check != 0));   /* (rsx_check: 0 in the production variant) */
#else
	const int rsx_block = is_inter && rsx_pred && (((int8_t)(RH(hd, 5) & 0xFF) > INTRA_FRAME ? rsx_sizes2 : rsx_sizes) >> bsize & 1);
	const int mc = is_inter && (!rsx_block || rsx_check);
#endif
#if PIX_SIMD
	/* (M3.3) the residual from tx_walk's list (SIMD transforms; a lossless frame's WHT takes the walk of before) */
#if PIX_P1
	int tx_list = is_inter & has_coefs & (c_tx == 0) & (job.lossless == 0);
#else
	int tx_list = is_inter && has_coefs && !c_tx && !job.lossless;
#endif
#else
	const int tx_list = 0;
#endif
	sb_buf *b = &sbb[sb_cur];
	rec_q lq;
	uint32_t coef, end, t_intra = 0, t_resid = 0;
	int plane, slot = -1, eobtotal = 0, nzc = 0;
#if PIX_DETAIL_TIMERS
	const uint32_t th0 = spu_read_decrementer();
#endif
#if !PIX_SIMD
	(void)nzc;                              /* (the Mac model's C build: no list) */
#endif

#if PIX_M9
	const tx_nz *nzp = nzl;                 /* (M9) the block's transform blocks with eob > 0: its group's kept list or nzl */
	const mc_desc *pdesc = plans[0].d;      /* ... its predictions: its group's or plans[slot]'s */
	int ndesc = 0;

	if (__builtin_expect(rsx_pred == 0, 1)) {
		int lone = 0;                       /* an inter block planned by itself */

		const vec_uint4 e = gq[gq_head];

		if (__builtin_expect((gq_cnt != 0) & (spu_extract(e, 0) == pos), 1)) {
			/* looked at ahead: its end and list are kept; an inter block has its windows on the way with its group */
			const uint32_t eg = spu_extract(e, 2);
			const int gs = (int)(int16_t)(eg >> 16), gi = (int)(eg & 0xFFFF);

			gq_head = (gq_head + 1) & (GQ_N - 1);
			gq_cnt--;
			end = spu_extract(e, 1);
			coef = pos + 16;
			if (gs >= 0) {
				mc_group *const g = &grp[gs];
				const vec_uint4 gb = ((const vec_uint4 *)(warena + gs * ARENA_HALF + G_BTOP))[gi];

				coef = spu_extract(gb, 0);
				slot = gs;
				pdesc = (const mc_desc *)(warena + gs * ARENA_HALF + G_TOP) + spu_extract(gb, 1);
				ndesc = (int)spu_extract(gb, 2);
				pf_slot = pf_slot == gs ? -1 : pf_slot;   /* (its group is the one being taken now) */
				g->left--;
				st->prefetched++;
				nzc = (int)spu_extract(e, 3);
				nzp = (const tx_nz *)(warena + gs * ARENA_HALF + G_LTOP + gi * G_NZ);
				if (__builtin_expect(has_coefs & (nzc > G_CAP), 0)) {
					tx_walk(coef, bsize, tx_y, mi_row, mi_col, nzl, NZ_MAX);   /* (a long list: walked again) */
					nzp = nzl;
					nzc = nz_n;
				}
			}
		} else {
			if (__builtin_expect(gq_cnt != 0, 0))
				m9_drop();
			coef = is_inter ? rec_read(pos, hd, &lq) : pos + 16;
			if (mc) {                       /* (nothing looked at ahead: both halves are free) */
				slot = 0;
				st->windows += (uint32_t)plan(&lq, pos, coef, 0, 2 * ARENA_HALF, 1);
				pdesc = plans[0].d;
				ndesc = plans[0].m.f.n;
				lone = 1;
			}
			end = has_coefs ? tx_walk(coef, bsize, tx_y, mi_row, mi_col, nzl, NZ_MAX) : (coef + 15) & ~15u;
			nzc = has_coefs ? nz_n : 0;
			gq_next = end;
		}
		st->blocks++;
		if (pf_slot < 0) {
			/* the next group, into a half no block still needs (the one this block does not use first); not while a
			   block that needs both halves is planned */
			const int h0 = slot != 1;
			const int h = ((h0 != slot) & (grp[h0].left == 0)) ? h0 : ((((h0 ^ 1) != slot) & (grp[h0 ^ 1].left == 0)) ? h0 ^ 1 : -1);

			if ((h >= 0) & !(lone & (plans[0].m.f.big != 0)))
				st->windows += (uint32_t)m9_form(h, (coef & ~(uint32_t)(RCHUNK - 1)) + 2 * RCHUNK);
		}
	} else
#endif
#if PIX_M9
	{
#endif
#if PIX_P1
	/* (leaf 3.8, P1) the usual inter block without the RSX (prefetch_next planned it, its windows are on the way) and
	   an intra block with nothing asked for ahead fall through; the rest takes the way of before */
	if (__builtin_expect(prefetched & mc, 1)) {
		coef = plans[pfs].m.f.coef;
		slot = pfs;
		st->prefetched++;
		pf_slot = -1;
	} else if (__builtin_expect((is_inter | (pfs >= 0)) == 0, 1)) {
		coef = pos + 16;                    /* (rec_read's for an intra block; lq is not read) */
	} else {
		coef = rec_read(pos, hd, &lq);
		if (mc) {                           /* (not prefetched here) */
			if (pf_slot >= 0)
				wait_tags(1u << (TAG_WIN + pf_slot));   /* asked for another block (records out of order): dropped */
			slot = 0;
#if PIX_DETAIL_TIMERS
			{
				const uint32_t tp0 = spu_read_decrementer();

				st->windows += (uint32_t)plan(&lq, pos, coef, 0, 2 * ARENA_HALF, 1);   /* both halves are free */
				st->plan += tp0 - spu_read_decrementer();
			}
#else
			st->windows += (uint32_t)plan(&lq, pos, coef, 0, 2 * ARENA_HALF, 1);   /* both halves are free */
#endif
			pf_slot = -1;
		} else if (pf_slot >= 0 && plans[pf_slot].m.f.pos <= pos) {
			wait_tags(1u << (TAG_WIN + pf_slot));   /* (never seen: a block before this one, asked for and not come) */
			pf_slot = -1;
		}
	}
	st->blocks++;
#else
	if (prefetched)
		coef = plans[pf_slot].m.f.coef;
	else
		coef = rec_read(pos, hd, &lq);
	st->blocks++;
	if (mc) {
		if (prefetched) {
			slot = pf_slot;
			st->prefetched++;
		} else {
			if (pf_slot >= 0)
				wait_tags(1u << (TAG_WIN + pf_slot));   /* asked for another block (records out of order): dropped */
			slot = 0;
#if PIX_DETAIL_TIMERS
			{
				const uint32_t tp0 = spu_read_decrementer();

				st->windows += (uint32_t)plan(&lq, pos, coef, 0, 2 * ARENA_HALF, 1);   /* both halves are free */
				st->plan += tp0 - spu_read_decrementer();
			}
#else
			st->windows += (uint32_t)plan(&lq, pos, coef, 0, 2 * ARENA_HALF, 1);   /* both halves are free */
#endif
		}
		pf_slot = -1;
	} else if (pf_slot >= 0 && plans[pf_slot].m.f.pos <= pos) {
		wait_tags(1u << (TAG_WIN + pf_slot));   /* (never seen: a block before this one, asked for and not come) */
		pf_slot = -1;
	}
#endif
	/* (3.55: a block without windows leaves a later block's in flight - prefetch_next looked past it) */
#if PIX_DETAIL_TIMERS
	st->head += th0 - spu_read_decrementer();
#endif
	{
#if PIX_DETAIL_TIMERS
		uint32_t t0 = spu_read_decrementer(), t1;
#endif
		const uint32_t lim = (coef & ~(uint32_t)(RCHUNK - 1)) + 2 * RCHUNK;

#if PIX_P1
		if (__builtin_expect((la_cnt != 0) & (la_pos[la_head] == pos), 0)) {   /* (only with the RSX) */
#else
		if (la_cnt && la_pos[la_head] == pos) {   /* looked past before: its end is known */
#endif
			end = la_end[la_head];
			la_head = (la_head + 1) & (LA_N - 1);
			la_cnt--;
			if (tx_list) {
				tx_walk(coef, bsize, tx_y, mi_row, mi_col, nzl, NZ_MAX);   /* (the look ahead listed nothing) */
				nzc = nz_n;
			}
		} else {
			la_cnt = 0;
			end = has_coefs ? tx_walk(coef, bsize, tx_y, mi_row, mi_col, nzl, NZ_MAX) : (coef + 15) & ~15u;
			nzc = has_coefs ? nz_n : 0;     /* (read before prefetch_next walks on) */
		}
#if PIX_DETAIL_TIMERS
		t1 = spu_read_decrementer();
		st->coef += t0 - t1;
		st->windows += (uint32_t)prefetch_next(end, slot, lim);
		st->next += t1 - spu_read_decrementer();
#else
		st->windows += (uint32_t)prefetch_next(end, slot, lim);
#endif
	}
#if PIX_M9
	if (mc) {
		pdesc = plans[slot].d;
		ndesc = plans[slot].m.f.n;
	}
	}
#endif
#if PIX_P1
#if PIX_M9
	if (__builtin_expect(mc, 1))
		mc_block(mi_row, mi_col, slot, st, pdesc, ndesc);
#else
	if (__builtin_expect(mc, 1))
		mc_block(mi_row, mi_col, slot, st);
#endif
	st->rsx += (uint32_t)rsx_block;         /* (result.rsx_blocks, in p1_flush) */
	if (rsx_check)                          /* (0 in the production variant) */
		rsx_block_check(mi_row, mi_col, bsize, bw, bh);
#else
	if (mc)
		mc_block(mi_row, mi_col, slot, st);
	if (rsx_block) {
		result.rsx_blocks++;
		if (rsx_check)
			rsx_block_check(mi_row, mi_col, bsize, bw, bh);
	}
#endif
	const uint32_t tw0 = spu_read_decrementer();   /* (3.36: one timer pair a block; per transform block only with
	                                                  PIX_DETAIL_TIMERS, a decrementer read costs ~15 cycles) */
#if PIX_SIMD
#if PIX_P1
	if (__builtin_expect(tx_list & (nzc <= NZ_MAX), 1)) {
#else
	if (tx_list && nzc <= NZ_MAX) {
#endif
		/* (M3.3) an inter block's residual: only its transform blocks with eob > 0, as tx_walk listed them - when all
		   its transform data lie in one chunk of the ring (prefetch_next may have read on into the next: back) */
#if PIX_P1
		if (__builtin_expect(coef - rec_lo >= rec_hi - rec_lo, 0))
			rec_need(coef);
		if (__builtin_expect(end - 1 - rec_lo < rec_hi - rec_lo, 1)) {
#else
		if (coef - rec_lo >= rec_hi - rec_lo)
			rec_need(coef);
		if (end - 1 - rec_lo < rec_hi - rec_lo) {   /* (end and rec_hi 16-aligned: the data end before rec_hi) */
#endif
#if PIX_M9
			tx_resid_nz(b, nzp, nzc);
#else
			tx_resid_nz(b, nzc);
#endif
			eobtotal = nzc;
			tx_list = 2;
		}
	}
#if PIX_IP2
	/* (leaf 3.3, M4) an intra block: its own loop - unless its transform data do not lie in one chunk of the ring (the
	   loop below, which reads them with rec_u16) or the frame is lossless (the WHT). (leaf 3.8, P1: laid out for the
	   inter frames, the most) */
	if (P1X(((uint32_t)is_inter | job.lossless) == 0, 0)) {   /* (one branch, not two: an intra block in a lossy frame) */
		if (P1X(!has_coefs, 0)) {
			intra_block(b, hd, bsize, mi_row, mi_col, tx_y, mode, uv_mode, tile_col_start, to_right, to_bottom, coef, 0);
			tx_list = 2;
		} else {
			if (P1X(coef - rec_lo >= rec_hi - rec_lo, 0))
				rec_need(coef);
			if (P1X(end - rec_lo < rec_hi - rec_lo, 1)) {   /* (end and rec_hi 16-aligned: the data and two bytes after them) */
				intra_block(b, hd, bsize, mi_row, mi_col, tx_y, mode, uv_mode, tile_col_start, to_right, to_bottom, coef, 1);
				tx_list = 2;
			}
		}
	}
#endif
#if PIX_P1
	/* (leaf 3.8, P1) the loop below only for what is left: a lossless frame, a block whose data straddle two chunks of
	   the ring, more than NZ_MAX transform blocks (an inter block without coefficients has nothing to do here) */
	if (__builtin_expect((tx_list != 2) & ((is_inter ^ 1) | has_coefs), 0))
#else
	if (tx_list != 2)
#endif
#endif
	if (!is_inter || has_coefs)
	/* intra prediction and residual, transform block by transform block */
	for (plane = 0; plane < 3; plane++) {
		const int ss = plane ? 1 : 0;
		const int tx_size = plane ? (bsize < BLOCK_8X8 ? TX_4X4 : MIN(tx_y, max_txsize[uv_bsize[bsize]])) : tx_y;
		const int n4_w = (bw << 1) >> ss, n4_h = (bh << 1) >> ss, step = 1 << tx_size;
		const int max_w = n4_w + (to_right >= 0 ? 0 : to_right >> (5 + ss));
		const int max_h = n4_h + (to_bottom >= 0 ? 0 : to_bottom >> (5 + ss));
		const int stride = plane ? CS : YS;
		const int px = (mi_col * 8) >> ss, py = (mi_row * 8) >> ss;
		uint8_t *base = sb_plane(b, plane) + ((mi_row & 7) * 8 >> ss) * stride + ((mi_col & 7) * 8 >> ss);
		int row, col;

		for (row = 0; row < max_h; row += step)
			for (col = 0; col < max_w; col += step) {
				uint8_t *dst = base + 4 * row * stride + 4 * col;
				int tx_type = DCT_DCT;

				if (!is_inter) {
					/* sub-8x8: the 4x4 blocks' modes, bmode[2 row + col] = head halfword 6 + row, high byte for col 0 */
					const int imode = plane ? uv_mode : (bsize < BLOCK_8X8 ? (int)(RH(hd, 6 + row) >> (col ? 0 : 8)) & 255 : mode);
					const int have_top = row || mi_row > 0;
					const int have_left = col || mi_col > tile_col_start;
					const int have_right = (col + step) < n4_w;
#if PIX_DETAIL_TIMERS
					const uint32_t t1 = spu_read_decrementer();
#endif

					predict_intra(plane, dst, stride, imode, tx_size, have_top, have_left, have_right, px + 4 * col, py + 4 * row, to_right,
					              to_bottom);
#if PIX_DETAIL_TIMERS
					t_intra += t1 - spu_read_decrementer();
#endif
					if (!plane && !job.lossless)
						tx_type = intra_mode_to_tx_type[imode];
				}
				if (has_coefs) {
					const uint32_t eob = rec_u16(coef);

					eobtotal += (int)eob;
					if (eob) {
						const uint32_t nnz = rec_u16(coef + 2);
#if PIX_DETAIL_TIMERS
						const uint32_t t1 = spu_read_decrementer();
#endif
						const int tt = tx_size == TX_32X32 ? DCT_DCT : tx_type;
						uint32_t k;

#if PIX_SIMD
						if (!c_tx && !job.lossless) {
							if (eob == 1 && tt == DCT_DCT && nnz == 1 && rec_u16(coef + 4) == 0) {
								itx_dc(tx_size, (int16_t)rec_u16(coef + 6), dst, stride);   /* libvpx's _1 shortcut */
							} else {
								const int lg = tx_size + 2;
								uint32_t por = 0;   /* the positions or-ed (itx_run: rows and columns) */

								itx_clear(tx_size);
								for (k = 0; k < nnz; k++) {
									const uint32_t cp = rec_u16(coef + 4 + 4 * k) & ((1u << (2 * lg)) - 1);

									por |= cp;
									itx_put(tx_size, cp, (int16_t)rec_u16(coef + 6 + 4 * k));
								}
								itx_run(tx_size, tt, por, dst, stride);
								itx_unclear(tx_size, por);
							}
						} else
#endif
						{
							memset(dq, 0, sizeof(tran_low_t) * (size_t)(16 << (tx_size << 1)));
							for (k = 0; k < nnz; k++)
								dq[rec_u16(coef + 4 + 4 * k) & ((16u << (tx_size << 1)) - 1)] = (int16_t)rec_u16(coef + 6 + 4 * k);
#if PIX_CDEC
							vp9_ref_inverse_transform(tx_size, tt, (int)job.lossless, dq, dst, stride);
#else
							vpx_iwht4x4_16_add_c(dq, dst, stride);   /* (the production variant, the test variant without
							                                            TVP9_PIX_C_DECODE: a lossless frame - all its
							                                            transforms are 4x4 WHTs, as vp9_ref_inverse_transform
							                                            does them) */
#endif
						}
						coef += 4 + 4 * nnz;
#if PIX_DETAIL_TIMERS
						t_resid += t1 - spu_read_decrementer();
#endif
					} else {
						coef += 2;
					}
				}
			}
	}
	st->intra += t_intra;
	st->resid += t_resid;
	{
		const uint32_t tw1 = spu_read_decrementer();

		st->txl += tw0 - tw1;
#if PIX_DETAIL_TIMERS
		st->txw += (tw0 - tw1) - t_intra - t_resid;
#endif
	}
#if PIX_DETAIL_TIMERS
	const uint32_t tm0 = spu_read_decrementer();
#endif
	/* the mode info for the loop filter masks (the skip of libvpx's mi after the residual) */
	{
		vp9_mi *m = &sbmi[(mi_row & 7) * 8 + (mi_col & 7)];

		mi_put(m, hd, !has_coefs || (is_inter && bsize >= BLOCK_8X8 && eobtotal == 0));
		if (lf_on) {
			if (c_lfm)
				grid_put(mi_row & 7, mi_col & 7, MIN(bh, mi_rows - mi_row), MIN(bw, mi_cols - mi_col), m);
			else
				mask_block(m, mi_row & 7, mi_col & 7);
		}
	}
#if PIX_DETAIL_TIMERS
	st->mask += tm0 - spu_read_decrementer();
#endif
	return end;                             /* (the walk's: the transform data's end, 16-aligned) */
}

static inline __attribute__((always_inline)) void p1_flush(const p1_stats *st)
{
	result.blocks += st->blocks;
	result.prefetched += st->prefetched;
	result.ref_windows += st->windows;
	result.ticks_inter += st->inter;
	result.ticks_wait_ref += st->wref;
	result.ticks_intra += st->intra;
	result.ticks_resid += st->resid;
	result.ticks_txloop += st->txl;
#if PIX_P1
	result.rsx_blocks += st->rsx;
#endif
#if PIX_DETAIL_TIMERS
	result.ticks_coef += st->coef;
	result.ticks_next += st->next;
	result.ticks_head += st->head;
	result.ticks_plan += st->plan;
	result.ticks_txwalk += st->txw;
	result.ticks_mask += st->mask;
	result.ticks_sbbegin += st->sbb;
	result.ticks_rowdone += st->row;
#endif
}

static void row_done(int r);
static void rows_final(int k);
static void final_upto(int k, int wait);
static uint32_t line_wait(uint64_t ea, uint32_t need, int seam);

/* pass 1, with pass 2 and 3 a superblock row behind: the records come superblock row by row (every row tile by tile,
   each tile's part after a copy of its tile record), so when row r + 1 starts, row r is reconstructed and row r - 1
   can be loop filtered (row r's intra prediction used row r - 1's unfiltered bottom row) */
static __attribute__((noinline)) int pass1(void)
{
	p1_stats st = { 0 };                     /* (not memset: GCC then keeps the counters in registers) */
	uint32_t pos = 0;
	int tile_col_start = 0;

	sb_open = 0;
	sb_r = sb_c = -1;
	sb_pf_r = sb_pf_c = -1;
	pf_slot = -1;
	la_head = la_cnt = 0;
	pf_tried = ~0u;
	p1_sbr = -1;
#if PIX_M9
	gq_head = gq_cnt = 0;
	gq_next = 0;
	gq_tried = gq_wpos = ~0u;
	gq_kept = spu_splats(~0u);
	grp[0].left = grp[1].left = 0;
#endif
#if PIX_P1
	/* (leaf 3.8, P1) the loop rotated: the next head is read at the end of a turn, so that the jump back lies a dozen
	   instructions behind the block's last call (mask_block) and gets its hint - 5 instructions behind it, it had none:
	   18 cycles a block. The same tests in the same order, the usual way through falls through */
	if (__builtin_expect(pos + 16 <= job.records_bytes, 1)) {
		rhead hd = rec_q16(pos);

		for (;;) {
			const uint32_t w0 = RH(hd, 0), w1 = RH(hd, 1);

			if (__builtin_expect((w0 == VP9_REC_TILE_HI) & (w1 == VP9_REC_TILE_LO), 0)) {
				tile_col_start = (int16_t)RH(hd, 2);
				pos += 16;
			} else if (__builtin_expect((w0 == VP9_REC_END) & (w1 == VP9_REC_END), 0)) {
				pos += 16;
			} else {
				if (__builtin_expect(((int)w0 >= mi_rows) | ((int)w1 >= mi_cols) | ((RH(hd, 2) >> 8) >= BLOCK_SIZES), 0)) {
					p1_flush(&st);
					return -1;
				}
				if (__builtin_expect((int)(w0 >> 3) != p1_sbr, 0)) {
					if ((int)(w0 >> 3) != p1_sbr + 1) {   /* the records must come superblock row by row */
						p1_flush(&st);
						return -1;
					}
#if PIX_M9
					if (gq_cnt)                     /* (never: the look ahead stays in the row) */
						m9_drop();
#endif
					if (pf_slot >= 0) {             /* (never: a block asked for ahead is in the row it was seen from) */
						wait_tags(1u << (TAG_WIN + pf_slot));
						pf_slot = -1;
					}
					if (p1_sbr >= 0) {
#if PIX_DETAIL_TIMERS
						const uint32_t tr0 = spu_read_decrementer();

						row_done(p1_sbr);
						st.row += tr0 - spu_read_decrementer();
#else
						row_done(p1_sbr);
#endif
					}
					p1_sbr = (int)(w0 >> 3);
				}
				if (__builtin_expect((sb_open == 0) | ((int)(w0 >> 3) != sb_r) | ((int)(w1 >> 3) != sb_c), 0)) {
					if (sb_open)
						sb_end();               /* (it leaves sb_open 0, keeps sb_r, sb_c) */
#if PIX_DETAIL_TIMERS
					{
						const uint32_t tb0 = spu_read_decrementer();

						sb_begin((int)(w0 >> 3), (int)(w1 >> 3), tile_col_start >> 3);
						st.sbb += tb0 - spu_read_decrementer();
					}
#else
					sb_begin((int)(w0 >> 3), (int)(w1 >> 3), tile_col_start >> 3);
#endif
				}
				pos = do_block(pos, hd, tile_col_start, &st);
			}
			/* (the end of the records, or the next head in another chunk of the ring: a way of its own with its own
			   jump back - joined before the usual one's, that one's block was too short for the hint) */
			if (__builtin_expect((pos + 16 > job.records_bytes) | (pos - rec_lo >= rec_hi - rec_lo), 0)) {
				if (pos + 16 > job.records_bytes)
					break;
				hd = rec_q16(pos);
				continue;
			}
			hd = *(const rhead *)(rring + (pos & (RCHUNK * RSLOT - 1)));   /* (rec_q16's, in the chunk) */
		}
	}
#else
	while (pos + 16 <= job.records_bytes) {
		const rhead hd = rec_q16(pos);
		const uint32_t w0 = RH(hd, 0), w1 = RH(hd, 1);

		if (w0 == VP9_REC_TILE_HI && w1 == VP9_REC_TILE_LO) {
			tile_col_start = (int16_t)RH(hd, 2);
			pos += 16;
			continue;
		}
		if (w0 == VP9_REC_END && w1 == VP9_REC_END) {
			pos += 16;
			continue;
		}
		if ((int)w0 >= mi_rows || (int)w1 >= mi_cols || (RH(hd, 2) >> 8) >= BLOCK_SIZES) {
			p1_flush(&st);
			return -1;
		}
		if ((int)(w0 >> 3) != p1_sbr) {
			if ((int)(w0 >> 3) != p1_sbr + 1) { /* the records must come superblock row by row */
				p1_flush(&st);
				return -1;
			}
			if (pf_slot >= 0) {                 /* (never: a block asked for ahead is in the row it was seen from) */
				wait_tags(1u << (TAG_WIN + pf_slot));
				pf_slot = -1;
			}
			if (p1_sbr >= 0) {
#if PIX_DETAIL_TIMERS
				const uint32_t tr0 = spu_read_decrementer();

				row_done(p1_sbr);
				st.row += tr0 - spu_read_decrementer();
#else
				row_done(p1_sbr);
#endif
			}
			p1_sbr = (int)(w0 >> 3);
		}
		if (!sb_open || (int)(w0 >> 3) != sb_r || (int)(w1 >> 3) != sb_c) {
			if (sb_open) {
				sb_end();
				/* sb_end leaves sb_open 0 but keeps sb_r, sb_c: the next superblock knows its left neighbour */
			}
#if PIX_DETAIL_TIMERS
			{
				const uint32_t tb0 = spu_read_decrementer();

				sb_begin((int)(w0 >> 3), (int)(w1 >> 3), tile_col_start >> 3);
				st.sbb += tb0 - spu_read_decrementer();
			}
#else
			sb_begin((int)(w0 >> 3), (int)(w1 >> 3), tile_col_start >> 3);
#endif
		}
		pos = do_block(pos, hd, tile_col_start, &st);
	}
#endif
	if (p1_sbr != sb_rows - 1) {            /* rows missing */
		p1_flush(&st);
		return -1;
	}
	row_done(p1_sbr);
	if (!(job.flags & PIXJ_PART_REC))
		final_upto(p1_sbr, 1);              /* the rest, waiting for the other half where needed */
	wait_io(3u << TAG_OUT | 1u << TAG_LFM | 3u << TAG_WIN);
	p1_flush(&st);
	return 0;
}

/* ---- pass 2: the loop filter ------------------------------------------------------------------------------ */

#define LYS 80                              /* luma window stride: columns -16..63 */
#define LCS 48                              /* chroma: -16..31 */
#define LF_SET   9856                       /* a window set in the arena: y 72 x 80, u, v 40 x 48 (rows -8..), the masks */
#define LF_MASK  (72 * LYS + 80 * LCS)
#define LF_TT    (2 * LF_SET)               /* the transposed plane: 80 x 64 */
#define LF_LISTS (LF_TT + 80 * 64)          /* per set 456 elements: gets y 72, u 40, v 40; puts y 144, u 80, v 80 */
#define TAG_LF_(k)    ((k) ? TAG_WIN : TAG_LFIN)            /* set k's fetch and write-back (pass 1's window tags are
                                                               free here); one tag, so a fenced fetch follows the write-back */
_Static_assert(LF_LISTS + 2 * 456 * 8 <= 2 * ARENA_HALF, "pass 2 does not fit the window arena");

/* PIXJ_SBSTORE: the frame's 16 columns left of a row's first superblock (luma 72 rows from row -8, then chroma 2 x 40;
   without a row above 64 and 2 x 32) and their list, in the output lists' memory - those are unused then: the
   superblocks go to the store in one piece */
#define LF_LEFT      ((uint8_t *)olist[0])
#define LF_LEFT_LIST ((mfc_list_element_t *)olist[1] + 48)
_Static_assert(sizeof(olist[0]) + 48 * 8 >= (72 + 80) * 16 && sizeof(olist[1]) >= (48 + 152) * 8, "LF_LEFT in the output lists");

/* (M3.4) PIXJ_SBSTORE: a superblock's 8 bottom rows after its filter (luma 56..63, chroma 24..31, columns -16..63 /
   -16..31) go to its own place in the store, where they lie in one piece: its buffer's rows 57..64, read by then (the
   loop filter and the next row's reconstruction took theirs). The next row's filter takes them from there as its 8
   rows above - one element a plane instead of 8 - and the frame gets them from that row, as its rows -8..-1, final.
   Columns 48..63 (16..31) of them change once more with the superblock to the right's left edge: those come from its
   bottom rows' columns -16..-1, into LF_FIX and from there over the window (lf_fix). The left half's last superblock
   also writes them into the frame: the right half's first takes its columns -16..-1 from there (LF_LEFT) */
#define SB_BOT(plane) ((plane) == 0 ? 57 * YS : (plane) == 1 ? sizeof(sbb[0].y) + 25 * CS : sizeof(sbb[0].y) + sizeof(sbb[0].u) + 25 * CS)
/* ... set k's 8 rows of the superblock to the right (luma 640 bytes, chroma 2 x 384): in the superblock buffer pass 1
   left last, which is unused until the next row starts (row_done waited for its write-back; a row above asked for
   ahead lands in the other buffer) */
#define LF_FIX(k, plane) ((uint8_t *)&sbb[sb_cur] + (k) * 1408 + ((plane) == 0 ? 0 : (plane) == 1 ? 640 : 1024))
_Static_assert(YS == LYS && CS == LCS && 2 * 1408 <= sizeof(sb_buf), "M3.4: the bottom rows lie alike in a window and a buffer");

static uint8_t *lf_win(int set, int plane)
{
	return warena + set * LF_SET + (plane == 0 ? 0 : plane == 1 ? 72 * LYS : 72 * LYS + 40 * LCS);
}

static mfc_list_element_t *lf_list(int set, int out, int plane)
{
	static const uint16_t off[2][3] = { { 0, 72, 112 }, { 152, 296, 376 } };

	return (mfc_list_element_t *)(warena + LF_LISTS + set * 456 * 8) + off[out][plane];
}

/* superblock (r, c)'s window into set k: rows -8..63 (0..63 in the top row) x columns -16..63, and its masks */
static void lf_fetch(int r, int c, int k)
{
	const int r0 = r ? -8 : 0;
	int plane;

	/* (3.57) PIXJ_SBSTORE: the superblock's own rows come from the store: per plane one piece, the buffer rows as they
	   are (their margin of 16 columns is the superblock before, unfiltered: lf_carry or lf_left replace it); (M3.4) the
	   8 rows above too (SB_BOT). The first superblock of this job's part of the row has no superblock before it in a
	   window: the 16 columns left of it come from the frame, 16 bytes a row into LF_LEFT, and lf_left copies them in */
	const uint64_t s = sb_store ? sb_store_ea(r, c) : 0, su = sb_store && r0 ? sb_store_ea(r - 1, c) : 0;   /* (M3.4: su + PIX_STORE_SB
	                                                                                                     is (r - 1, c + 1)) */

#if PIX_DIAG
	for (plane = (job.flags & PIXJ_DIAG_LF2) && !sb_store ? -3 : 0; plane < 0; plane++) {   /* (a measurement: the window twice) */
		const int pl = plane + 3, n = pl ? 32 : 64, ws = pl ? LCS : LYS, stride = pl ? (int)job.stride_c : (int)job.stride_y;
		const uint64_t base = plane_ea(&job.cur, pl);
		mfc_list_element_t *l = lf_list(k, 0, pl);

		list_rows(l, n - r0, (uint32_t)ws, eal(base + (uint64_t)(int64_t)((r * n + r0) * stride + c * n - 16)), (uint32_t)stride);
		mfc_getlf(lf_win(k, pl) + (r0 + 8) * ws, base, l, (uint32_t)(n - r0) * 8, TAG_LF_(k), 0, 0);
	}
#endif
	for (plane = 0; plane < 3; plane++) {
		const int n = plane ? 32 : 64, ws = plane ? LCS : LYS, stride = plane ? (int)job.stride_c : (int)job.stride_y;
		const uint64_t base = plane_ea(&job.cur, plane);
		const uint32_t at = eal(base) + (uint32_t)((r * n + r0) * stride + c * n - 16);
		mfc_list_element_t *l = lf_list(k, 0, plane);

		if (!sb_store) {
			list_rows(l, n - r0, (uint32_t)ws, at, (uint32_t)stride);
			mfc_getlf(lf_win(k, plane) + (r0 + 8) * ws, base, l, (uint32_t)(n - r0) * 8, TAG_LF_(k), 0, 0);
			continue;
		}
		if (r0) {                           /* (M3.4) the rows above: (r - 1, c)'s bottom rows, (r - 1, c + 1)'s for lf_fix */
			mfc_getf(lf_win(k, plane), su + SB_BOT(plane), (uint32_t)(8 * ws), TAG_LF_(k), 0, 0);
			if (c + 1 < sb_cols)
				mfc_getf(LF_FIX(k, plane), su + PIX_STORE_SB + SB_BOT(plane), (uint32_t)(8 * ws), TAG_LF_(k), 0, 0);
		}
		mfc_getf(lf_win(k, plane) + 8 * ws, s + (plane == 0 ? YS : plane == 1 ? sizeof(sbb[0].y) + CS : sizeof(sbb[0].y) + sizeof(sbb[0].u) + CS),
		         (uint32_t)(n * ws), TAG_LF_(k), 0, 0);
		if (c == c_lo) {                    /* (rows r0..n - 1: the right half's rows above are the left half's, final) */
			mfc_list_element_t *ll = LF_LEFT_LIST + (plane == 0 ? 0 : plane == 1 ? 72 : 112);

			list_rows(ll, n - r0, 16, at, (uint32_t)stride);
			mfc_getlf(LF_LEFT + (plane == 0 ? 0 : plane == 1 ? 1152 : 1792), base, ll, (uint32_t)(n - r0) * 8, TAG_LF_(k), 0, 0);
		}
	}
	mfc_getf(warena + k * LF_SET + LF_MASK, job.lfm_ea + (uint64_t)(r * sb_cols + c) * PIX_LFM_BYTES, PIX_LFM_BYTES, TAG_LF_(k), 0, 0);
}

#if !PIX_LF_DP                              /* (leaf 3.6: lf_store_dp, lf_fix_dp, lf_carry_dp below) */
/* set k back, whole local rows (columns -16..63): one list element a row. Columns 48..63 are not final yet (the next
   superblock's left edge changes them) and go out again with the next superblock's write-back as its columns -16..-1,
   which pass2 orders after this one; on the first superblock of a row columns -16..-1 are the frame's left border,
   written back as they came in. (M3.4) With the store: rows -8..55 (chroma -8..23) into the frame, the 8 bottom rows in
   one piece a plane to the store (SB_BOT) - into the frame as well on the left half's last superblock, and only there
   in the frame's last superblock row */
static void lf_store(int r, int c, int k)
{
	const int r0 = r ? -8 : 0;
	const int bot = sb_store && r < sb_rows - 1, all = !bot || (half == 1 && c == c_hi - 1);   /* (M3.4: SB_BOT) */
	const uint64_t sb = bot ? sb_store_ea(r, c) : 0;
	int plane;
	CSUM_MARK();

	for (plane = 0; plane < 3; plane++) {
		const int n = plane ? 32 : 64, ws = plane ? LCS : LYS, stride = plane ? (int)job.stride_c : (int)job.stride_y;
		const int rows = n - r0 - (all ? 0 : 8);
		const uint64_t base = plane_ea(&job.cur, plane);
		mfc_list_element_t *l = lf_list(k, 1, plane);

		list_rows(l, rows, (uint32_t)ws, eal(base + (uint64_t)(int64_t)((r * n + r0) * stride + c * n - 16)), (uint32_t)stride);
		/* the checksum (the test variant's): every pixel of the picture once, when it is final - the same bytes whether
		   the frame is split or not, with the store or without. A byte that goes out more than once counts at its final
		   write only (the superblock before wrote columns -16..-1 too, as its 48..63, before this one's left edge; the
		   left half's last superblock also writes rows 56..63, for the right half). Rows r0..n - 9 (r0..n - 1 in the
		   frame's last superblock row; the rows above are final after this superblock's top edge), from column -16 (0 at
		   the frame's left edge: the border) to n - 17 (n - 1 at its right edge): columns n - 16.. change once more with
		   the next superblock's left edge, rows n - 8.. with the next row's top edge - those count them */
		csum_rows(lf_win(k, plane) + (r0 + 8) * ws + (c ? 0 : 16), ws, (r == sb_rows - 1 ? n : n - 8) - r0, r * n + r0,
		          c ? c * n - 16 : 0, (n >> 4) - (c ? 0 : 1) + (c == sb_cols - 1), plane);
		mfc_putl(lf_win(k, plane) + (r0 + 8) * ws, base, l, (uint32_t)rows * 8, TAG_LF_(k), 0, 0);
		if (bot)
			mfc_put(lf_win(k, plane) + n * ws, sb + SB_BOT(plane), (uint32_t)(8 * ws), TAG_LF_(k), 0, 0);
	}
	CSUM_NOTE(r, c);
}

/* (M3.4) set k's rows above, columns 48..63 (chroma 16..31): the superblock to the right's bottom rows' columns
   -16..-1 (LF_FIX), final - its left edge changed them after this superblock's bottom rows went to the store */
static void lf_fix(int k)
{
	int plane, y;

	for (plane = 0; plane < 3; plane++) {
		const int n = plane ? 32 : 64, ws = plane ? LCS : LYS;
		const uint8_t *src = LF_FIX(k, plane);
		uint8_t *dst = lf_win(k, plane) + n;

		for (y = 0; y < 8; y++)
			*(vec_uchar16 *)(dst + y * ws) = *(const vec_uchar16 *)(src + y * ws);
	}
}

/* the left 16 columns of set k: the right 16 of the superblock before (set k ^ 1), as filtered so far */
static void lf_carry(int k, int r0)
{
	int plane, y;

	for (plane = 0; plane < 3; plane++) {
		const int n = plane ? 32 : 64, ws = plane ? LCS : LYS;
		const uint8_t *src = lf_win(k ^ 1, plane) + 16 + n - 16;
		uint8_t *dst = lf_win(k, plane);

		for (y = r0 + 8; y < n + 8; y++)
			*(vec_uchar16 *)(dst + y * ws) = *(const vec_uchar16 *)(src + y * ws);
	}
}

#endif

/* PIXJ_SBSTORE, the first superblock of this job's part of a row: the 16 columns left of it (rows r0..), as lf_fetch
   got them from the frame into LF_LEFT, over the window's margin */
static void lf_left(int k, int r0)
{
	int plane, y;

	for (plane = 0; plane < 3; plane++) {
		const int n = plane ? 32 : 64, ws = plane ? LCS : LYS;
		const uint8_t *src = LF_LEFT + (plane == 0 ? 0 : plane == 1 ? 1152 : 1792);
		uint8_t *dst = lf_win(k, plane) + (r0 + 8) * ws;

		for (y = 0; y < n - r0; y++)
			*(vec_uchar16 *)(dst + y * ws) = *(const vec_uchar16 *)(src + y * 16);
	}
}

#if PIX_LF_DP
/* (leaf 3.6, M6) the usual superblock's data paths without a loop or a branch: the planes one after the other with their
   constants, every copy and list written out. Before, lf_fetch, lf_store, lf_fix and lf_carry had loops of 8 to 72 turns
   whose ends and plane loops missed (leaf 3.1: 34 % of rows_final's cycles were mispredicted branches; the lists' loop
   of two instructions had no hint at all, every turn missed). Same bytes, same transfers in the same order; the rarer
   fetches (the first superblock of a row, the top row, the last column, no store) take lf_fetch as before */
_Static_assert(!PIX_CSUM, "M6: the checksum's rows are not counted here (the test variant keeps lf_store)");
#define LF_WU (72 * LYS)                    /* a window set's planes: U and V after Y */
#define LF_WV (72 * LYS + 40 * LCS)

/* where superblock (r, c) lies in the store (sb_store_ea, inline) */
static inline __attribute__((always_inline)) uint64_t sb_store_ea_i(int r, int c)
{
	return job.store_ea + (uint64_t)((uint32_t)((r & (int)(job.store_rows - 1)) * sb_cols + c) * PIX_STORE_SB);
}

/* n list elements {size, ea + i * stride} (n a multiple of 8, a constant), straight-line: four chains of quadwords, each
   8 rows a step. The lists here are written in full (luma 72, chroma 40); a transfer takes the first rows * 8 bytes */
static inline __attribute__((always_inline)) void lf_list_n(mfc_list_element_t *l, const int n, uint32_t size, uint32_t ea, uint32_t stride)
{
#ifdef __SPU__
	vec_uint4 *q = (vec_uint4 *)l;
	const vec_uint4 s2 = (vec_uint4){ 0, 2 * stride, 0, 2 * stride }, s8 = spu_sl(s2, 2);
	vec_uint4 v0 = (vec_uint4){ size, ea, size, ea + stride };
	vec_uint4 v1 = spu_add(v0, s2), v2 = spu_add(v1, s2), v3 = spu_add(v2, s2);
	int i;

	_Static_assert(sizeof(mfc_list_element_t) == 8, "a list element is two words");
#pragma GCC unroll 16
	for (i = 0; i < n / 2; i += 4) {
		q[i] = v0;
		q[i + 1] = v1;
		q[i + 2] = v2;
		q[i + 3] = v3;
		v0 = spu_add(v0, s8);
		v1 = spu_add(v1, s8);
		v2 = spu_add(v2, s8);
		v3 = spu_add(v3, s8);
	}
#else
	list_rows(l, n, size, ea, stride);
#endif
}

/* lf_fix: set k's rows above, columns 48..63 (chroma 16..31), from LF_FIX */
static inline __attribute__((always_inline)) void lf_fix_dp(int k)
{
	const uint8_t *const s = LF_FIX(k, 0);  /* (its planes at + 640, + 1024) */
	uint8_t *const d = lf_win(k, 0);
	int y;

#pragma GCC unroll 8
	for (y = 0; y < 8; y++) {
		*(vec_uchar16 *)(d + 64 + y * LYS) = *(const vec_uchar16 *)(s + y * LYS);
		*(vec_uchar16 *)(d + LF_WU + 32 + y * LCS) = *(const vec_uchar16 *)(s + 640 + y * LCS);
		*(vec_uchar16 *)(d + LF_WV + 32 + y * LCS) = *(const vec_uchar16 *)(s + 1024 + y * LCS);
	}
}

/* (lf-potenzial) 8 rows of the three planes (lu 1: luma only), all loaded before any is stored: the two sets do not overlap,
   but the compiler cannot tell, and a copy stored before the next load waited for its load (6 cycles a quadword) */
static inline __attribute__((always_inline)) void lf_carry8(uint8_t *d, const uint8_t *s, int y, const int lu)
{
	vec_uchar16 a[8], b[8], c[8];
	int j;

#pragma GCC unroll 8
	for (j = 0; j < 8; j++) {
		a[j] = *(const vec_uchar16 *)(s + 64 + (y + j) * LYS);
		if (!lu) {
			b[j] = *(const vec_uchar16 *)(s + LF_WU + 32 + (y + j) * LCS);
			c[j] = *(const vec_uchar16 *)(s + LF_WV + 32 + (y + j) * LCS);
		}
	}
#pragma GCC unroll 8
	for (j = 0; j < 8; j++) {
		*(vec_uchar16 *)(d + (y + j) * LYS) = a[j];
		if (!lu) {
			*(vec_uchar16 *)(d + LF_WU + (y + j) * LCS) = b[j];
			*(vec_uchar16 *)(d + LF_WV + (y + j) * LCS) = c[j];
		}
	}
}

/* lf_carry: the left 16 columns of set k from the right 16 of set k ^ 1, rows r0.. (the rows -8..-1 only with r0) */
static inline __attribute__((always_inline)) void lf_carry_dp(int k, int r0)
{
	const uint8_t *const s = lf_win(k ^ 1, 0);
	uint8_t *const d = lf_win(k, 0);

	if (__builtin_expect(r0 != 0, 1))
		lf_carry8(d, s, 0, 0);
	lf_carry8(d, s, 8, 0);
	lf_carry8(d, s, 16, 0);
	lf_carry8(d, s, 24, 0);
	lf_carry8(d, s, 32, 0);
	lf_carry8(d, s, 40, 1);
	lf_carry8(d, s, 48, 1);
	lf_carry8(d, s, 56, 1);
	lf_carry8(d, s, 64, 1);
}

/* lf_fetch for c > c_lo with the store, a row above (r > 0) and a superblock to the right (c + 1 < sb_cols) */
static inline __attribute__((always_inline)) void lf_fetch_dp(int r, int c, int k)
{
	const uint64_t s = sb_store_ea_i(r, c), su = sb_store_ea_i(r - 1, c);
	uint8_t *const w = lf_win(k, 0), *const fx = LF_FIX(k, 0);
	const uint32_t tag = TAG_LF_(k);

	mfc_getf(w, su + SB_BOT(0), 8 * LYS, tag, 0, 0);
	mfc_getf(fx, su + PIX_STORE_SB + SB_BOT(0), 8 * LYS, tag, 0, 0);
	mfc_getf(w + 8 * LYS, s + YS, 64 * LYS, tag, 0, 0);
	mfc_getf(w + LF_WU, su + SB_BOT(1), 8 * LCS, tag, 0, 0);
	mfc_getf(fx + 640, su + PIX_STORE_SB + SB_BOT(1), 8 * LCS, tag, 0, 0);
	mfc_getf(w + LF_WU + 8 * LCS, s + sizeof(sbb[0].y) + CS, 32 * LCS, tag, 0, 0);
	mfc_getf(w + LF_WV, su + SB_BOT(2), 8 * LCS, tag, 0, 0);
	mfc_getf(fx + 1024, su + PIX_STORE_SB + SB_BOT(2), 8 * LCS, tag, 0, 0);
	mfc_getf(w + LF_WV + 8 * LCS, s + sizeof(sbb[0].y) + sizeof(sbb[0].u) + CS, 32 * LCS, tag, 0, 0);
	mfc_getf(w + LF_MASK, job.lfm_ea + (uint64_t)(r * sb_cols + c) * PIX_LFM_BYTES, PIX_LFM_BYTES, tag, 0, 0);
}

/* lf_store, every superblock: the three lists in full, then per plane the rows into the frame and (bot) the 8 bottom
   rows to the store, in lf_store's order */
static inline __attribute__((always_inline)) void lf_store_dp(int r, int c, int k)
{
	const int r0 = r ? -8 : 0;
	const int bot = sb_store && r < sb_rows - 1, all = !bot || (half == 1 && c == c_hi - 1);
	const int cut = all ? 0 : 8;
	const uint64_t sb = sb_store_ea_i(r, c);   /* (used with bot only) */
	const int sy = (int)job.stride_y, sc = (int)job.stride_c;
	uint8_t *const w = lf_win(k, 0);
	mfc_list_element_t *const l = lf_list(k, 1, 0);
	const uint32_t tag = TAG_LF_(k);

	_Static_assert(LF_WU == 72 * LYS && LF_WV == 72 * LYS + 40 * LCS, "lf_win's planes");
	lf_list_n(l, 72, LYS, eal(job.cur.y + (uint64_t)(int64_t)((r * 64 + r0) * sy + c * 64 - 16)), (uint32_t)sy);
	lf_list_n(l + 144, 40, LCS, eal(job.cur.u + (uint64_t)(int64_t)((r * 32 + r0) * sc + c * 32 - 16)), (uint32_t)sc);
	lf_list_n(l + 224, 40, LCS, eal(job.cur.v + (uint64_t)(int64_t)((r * 32 + r0) * sc + c * 32 - 16)), (uint32_t)sc);
	mfc_putl(w + (r0 + 8) * LYS, job.cur.y, l, (uint32_t)(64 - r0 - cut) * 8, tag, 0, 0);
	if (__builtin_expect(bot, 1))
		mfc_put(w + 64 * LYS, sb + SB_BOT(0), 8 * LYS, tag, 0, 0);
	mfc_putl(w + LF_WU + (r0 + 8) * LCS, job.cur.u, l + 144, (uint32_t)(32 - r0 - cut) * 8, tag, 0, 0);
	if (__builtin_expect(bot, 1))
		mfc_put(w + LF_WU + 32 * LCS, sb + SB_BOT(1), 8 * LCS, tag, 0, 0);
	mfc_putl(w + LF_WV + (r0 + 8) * LCS, job.cur.v, l + 224, (uint32_t)(32 - r0 - cut) * 8, tag, 0, 0);
	if (__builtin_expect(bot, 1))
		mfc_put(w + LF_WV + 32 * LCS, sb + SB_BOT(2), 8 * LCS, tag, 0, 0);
}
#endif

#if PIX_CREF
/* libvpx's C loop filter on the three planes of a superblock window (as lf_planes). One caller in every build, which
   GCC inlines: with PIX_CDEC lf_planes with simd 0 (the decode's PIXJ_C_LPF, and the self-test's reference through it,
   LF_PLANES_C_REF: the code once, as before revision 4), else the self-test's reference alone */
static void lf_planes_c(uint8_t *y, uint8_t *u, uint8_t *v, const vp9_lf_mask *lfm_p, int mi_row)
{
	vp9_lf_mask lfm = *lfm_p;               /* (libvpx's functions take a mask they may change) */
	struct macroblockd_plane planes[3];

	planes[0].dst.buf = y;
	planes[0].dst.stride = LYS;
	planes[0].subsampling_x = planes[0].subsampling_y = 0;
	planes[1].dst.buf = u;
	planes[2].dst.buf = v;
	planes[1].dst.stride = planes[2].dst.stride = LCS;
	planes[1].subsampling_x = planes[1].subsampling_y = planes[2].subsampling_x = planes[2].subsampling_y = 1;
	vp9_filter_block_plane_ss00(&lfc, &planes[0], mi_row, &lfm);
	vp9_filter_block_plane_ss11(&lfc, &planes[1], mi_row, &lfm);
	vp9_filter_block_plane_ss11(&lfc, &planes[2], mi_row, &lfm);
}
#endif

/* the three planes of a superblock window (y, u, v: row 0, column 0), SIMD or libvpx's C (PIX_CDEC); the masks as they
   came (in the window set: 16-aligned) */
static PIX_KEEP_CALL void lf_planes(uint8_t *y, uint8_t *u, uint8_t *v, const vp9_lf_mask *lfm_p, int mi_row, int simd)
{
	const int r8 = mi_row;

	(void)simd;
#if PIX_SIMD
	if (simd) {
		lf_stats st = { 0, 0, 0, 0, 0 };
#ifndef __SPU__
		/* the Mac model: its masks come from libvpx's vp9_setup_mask in host order; the kernels read them as the SPU
		   holds them, big-endian (simd_lpf.h, version 4) */
		vp9_lf_mask be __attribute__((aligned(16)));
		int i;

		for (i = 0; i < TX_SIZES; i++) {
			be.left_y[i] = __builtin_bswap64(lfm_p->left_y[i]);
			be.above_y[i] = __builtin_bswap64(lfm_p->above_y[i]);
			be.left_uv[i] = __builtin_bswap16(lfm_p->left_uv[i]);
			be.above_uv[i] = __builtin_bswap16(lfm_p->above_uv[i]);
		}
		be.int_4x4_y = __builtin_bswap64(lfm_p->int_4x4_y);
		be.int_4x4_uv = __builtin_bswap16(lfm_p->int_4x4_uv);
		memcpy(be.lfl_y, lfm_p->lfl_y, sizeof(be.lfl_y));
		lfm_p = &be;
#endif

		lf_sb_luma(y, lfm_p, r8, warena + LF_TT, &st);
		lf_sb_chroma(u, v, lfm_p, r8, warena + LF_TT, &st);
		result.lf_edges += st.edges;
		result.lf_f4 += st.f4;
		result.lf_f8 += st.f8;
		result.lf_f16 += st.f16;
		result.ticks_lf_tr += st.ticks_tr;
	} else
#endif
#if PIX_CDEC
		lf_planes_c(y, u, v, lfm_p, r8);
#else
		;                                   /* (the production variant, the test variant without TVP9_PIX_C_DECODE: simd
		                                       is always 1) */
#endif
}

static void lf_filter(int r, int k)
{
	const vp9_lf_mask *lfm = (const vp9_lf_mask *)(warena + k * LF_SET + LF_MASK);   /* (16-aligned) */
	const uint32_t t0 = spu_read_decrementer();

	_Static_assert(LF_SET % 16 == 0 && LF_MASK % 16 == 0, "the masks lie 16-aligned in the window set");
#if PIX_SIMD
	lf_planes(lf_win(k, 0) + 8 * LYS + 16, lf_win(k, 1) + 8 * LCS + 16, lf_win(k, 2) + 8 * LCS + 16, lfm, r * 8, !lf_c);
#else
	lf_planes(lf_win(k, 0) + 8 * LYS + 16, lf_win(k, 1) + 8 * LCS + 16, lf_win(k, 2) + 8 * LCS + 16, lfm, r * 8, 0);
#endif
	result.ticks_lf += t0 - spu_read_decrementer();
}

static void half_put(uint32_t rows, uint32_t seam);

/* superblock row r, superblock by superblock; the next one's window comes in while this one is filtered */
static void pass2_row(int r)
{
	const uint32_t w0 = result.ticks_wait_io;
	int c;

	/* the left half (3.32): row r's last superblock - and only that one - reads columns the right half's seam superblock
	   of row r - 1 changed (the 8 left of the seam, in the rows above this row's window): wait for it just before that
	   window is asked for, not at the row's start, so the superblocks before it are filtered meanwhile */
	if (half == 1 && r > 0 && c_lo == c_hi - 1)
		line_wait(job.peer_ea, (uint32_t)r, 1);
	lf_fetch(r, c_lo, c_lo & 1);
	for (c = c_lo; c < c_hi; c++) {
		const int k = c & 1;

		wait_io(1u << TAG_LF_(k));          /* this window (and the write-back two superblocks before) */
#if PIX_LF_DP
		if (__builtin_expect(sb_store && r > 0 && c + 1 < sb_cols, 1))
			lf_fix_dp(k);
		if (__builtin_expect(c > c_lo, 1))
			lf_carry_dp(k, r ? -8 : 0);
		else if (sb_store)
			lf_left(k, r ? -8 : 0);
#else
		if (sb_store && r > 0 && c + 1 < sb_cols)
			lf_fix(k);
		if (c > c_lo)                       /* (the right half's first superblock: columns -16..-1 came from the frame) */
			lf_carry(k, r ? -8 : 0);
		else if (sb_store)
			lf_left(k, r ? -8 : 0);
#endif
		/* the next window into the other set: fenced in that set's tag, so the MFC starts it only once the superblock
		   before has left that set (its write-back); the SPU filters on meanwhile instead of waiting for it */
		__asm__ __volatile__("" ::: "memory");   /* (the carry has read the other set) */
		if (half == 1 && r > 0 && c + 1 == c_hi - 1)
			line_wait(job.peer_ea, (uint32_t)r, 1);   /* the seam superblock of row r - 1 (see above) */
#if PIX_LF_DP
		if (__builtin_expect(c + 1 < c_hi, 1)) {
			if (__builtin_expect(sb_store && r > 0 && c + 2 < sb_cols, 1))   /* (c + 1 > c_lo) */
				lf_fetch_dp(r, c + 1, k ^ 1);
			else
				lf_fetch(r, c + 1, k ^ 1);
		}
#else
		if (c + 1 < c_hi)
			lf_fetch(r, c + 1, k ^ 1);
#endif
		lf_filter(r, k);
		/* this write-back overlaps the one before by 16 columns and has to land after it: a superblock's filtering
		   later that one (and the fetch behind it) is normally out, the wait only makes sure */
		wait_io(1u << TAG_LF_(k ^ 1));
		if (half == 2 && c == c_lo + 1)     /* the seam's superblock is in the frame: the left half's next row may go */
			half_put((uint32_t)r, (uint32_t)(r + 1));
#if PIX_LF_DP
		lf_store_dp(r, c, k);
#else
		lf_store(r, c, k);
#endif
	}
	wait_io(1u << TAG_LF_(0) | 1u << TAG_LF_(1));   /* the next row reads these rows */
	if (half == 2 && c_hi == c_lo + 1)       /* (a right half one superblock wide) */
		half_put((uint32_t)r, (uint32_t)(r + 1));
	result.ticks_lf_wait += result.ticks_wait_io - w0;
}

/* ---- pass 3: the borders of a reference frame ------------------------------------------------------------ */

/* in the window arena (pass 2 is done with it) */
#define BRD_EDGE0 (warena)                                  /* 16 rows' first quadword */
#define BRD_EDGE1 (warena + 256)                            /* ... and the one with the last sample */
#define BRD_LEFT  (warena + 512)                            /* 16 x PIX_BORDER_Y */
#define BRD_RIGHT (warena + 1792)                           /* 16 x (PIX_BORDER_Y + 64) */
#define BRD_ROW   (warena + 4096)                           /* a row with both borders, up to 2720 */
#define BRD_LIST0 ((mfc_list_element_t *)(warena + 6944))
#define BRD_LIST1 ((mfc_list_element_t *)(warena + 7072))

/* the left and right borders of rows [y0, y1), 16 rows at a time */
static void borders_lr(int plane, int y0, int y1)
{
	const int ss = plane ? 1 : 0, B = plane ? PIX_BORDER_C : PIX_BORDER_Y, stride = plane ? (int)job.stride_c : (int)job.stride_y;
	const int fw = plane ? ((int)job.width + 1) >> 1 : (int)job.width;
	const int aw = (int)job.aw >> ss, xq = (fw - 1) & ~15, rspan = aw + B - xq;
	const uint64_t base = plane_ea(&job.cur, plane);
	int ya, k;

	for (ya = y0; ya < y1; ya += 16) {
		const int n = y1 - ya < 16 ? y1 - ya : 16;

		wait_io(1u << TAG_BRD);             /* the last puts still read these lists (the console runs DMA later than RPCS3) */
		/* (agent-verwaltung, VW2) the lists a quadword at a time (list_rows: up to 16 elements, an even number; field by field
		   each was a read-modify-write) */
		list_rows(BRD_LIST0, n, 16, eal(base + (uint64_t)(int64_t)(ya * stride)), (uint32_t)stride);
		list_rows(BRD_LIST1, n, 16, eal(base + (uint64_t)(int64_t)(ya * stride + xq)), (uint32_t)stride);
		mfc_getl(BRD_EDGE0, base, BRD_LIST0, (uint32_t)n * 8, TAG_BRD, 0, 0);
		mfc_getl(BRD_EDGE1, base, BRD_LIST1, (uint32_t)n * 8, TAG_BRD, 0, 0);
		wait_io(1u << TAG_BRD);
		for (k = 0; k < n; k++) {
			const vec_uchar16 l = spu_splats(BRD_EDGE0[k * 16]), rpx = spu_splats(BRD_EDGE1[k * 16 + ((fw - 1) & 15)]);
			const vec_uchar16 keep = spu_maskb((unsigned short)(0xFFFFu << (15 - ((fw - 1) & 15))));
			int q;

			for (q = 0; q < B; q += 16)
				*(vec_uchar16 *)(BRD_LEFT + k * B + q) = l;
			*(vec_uchar16 *)(BRD_RIGHT + k * rspan) = spu_sel(rpx, *(const vec_uchar16 *)(BRD_EDGE1 + k * 16), keep);
			for (q = 16; q < rspan; q += 16)
				*(vec_uchar16 *)(BRD_RIGHT + k * rspan + q) = rpx;
		}
		list_rows(BRD_LIST0, n, (uint32_t)B, eal(base + (uint64_t)(int64_t)(ya * stride - B)), (uint32_t)stride);
		list_rows(BRD_LIST1, n, (uint32_t)rspan, eal(base + (uint64_t)(int64_t)(ya * stride + xq)), (uint32_t)stride);
		mfc_putl(BRD_LEFT, base, BRD_LIST0, (uint32_t)n * 8, TAG_BRD, 0, 0);
		mfc_putl(BRD_RIGHT, base, BRD_LIST1, (uint32_t)n * 8, TAG_BRD, 0, 0);
	}
	wait_io(1u << TAG_BRD);
}

/* above the frame copies of row 0 with its borders (top), below copies of the last row */
static void borders_tb(int plane, int top)
{
	const int ss = plane ? 1 : 0, B = plane ? PIX_BORDER_C : PIX_BORDER_Y, stride = plane ? (int)job.stride_c : (int)job.stride_y;
	const int fh = plane ? ((int)job.height + 1) >> 1 : (int)job.height, aw = (int)job.aw >> ss, ah = (int)job.ah >> ss;
	const int full = aw + 2 * B;
	const uint64_t base = plane_ea(&job.cur, plane);
	int y;

	if (top) {
		mfc_get(BRD_ROW, base - (uint64_t)B, (uint32_t)full, TAG_BRD, 0, 0);
		wait_io(1u << TAG_BRD);
		for (y = -B; y < 0; y++)
			mfc_put(BRD_ROW, base + (uint64_t)(int64_t)(y * stride - B), (uint32_t)full, TAG_BRD, 0, 0);
	} else {
		mfc_get(BRD_ROW, base + (uint64_t)(int64_t)((fh - 1) * stride - B), (uint32_t)full, TAG_BRD, 0, 0);
		wait_io(1u << TAG_BRD);
		for (y = fh; y < ah + B; y++)
			mfc_put(BRD_ROW, base + (uint64_t)(int64_t)(y * stride - B), (uint32_t)full, TAG_BRD, 0, 0);
	}
	wait_io(1u << TAG_BRD);
}

/* this frame's progress out, after the data it covers (the callers waited for those DMAs) */
static void prog_put(uint32_t rows, int32_t lim_y, int32_t lim_c)
{
	if (!job.prog_ea)
		return;
	wait_tags(1u << TAG_PROG);
	progbuf[0].rows = rows;
	progbuf[0].lim_y = lim_y;
	progbuf[0].lim_c = lim_c;
	progbuf[0].pad = 0;
	mfc_put(&progbuf[0], job.prog_ea, sizeof(pix_prog), TAG_PROG, 0, 0);
}

/* PIXJ_PART_REC: superblock rows reconstructed so far, for the job that filters (after the data it covers) */
static void rec_put(uint32_t rows)
{
	if (!job.rec_ea)
		return;
	wait_tags(1u << TAG_PROG);
	progbuf[0].rows = rows;
	progbuf[0].lim_y = progbuf[0].lim_c = 0;
	progbuf[0].pad = 0;
	mfc_put(&progbuf[0], job.rec_ea, sizeof(pix_prog), TAG_PROG, 0, 0);
}

/* PIXJ_HALF_*: superblock rows this half has loop filtered, and in lim_y the rows whose first superblock it has (the
   right half: the seam's, all the left half's next row waits for), each after the data (pass2_row waited for its stores) */
static void half_put(uint32_t rows, uint32_t seam)
{
	wait_tags(1u << TAG_PROG);
	progbuf[0].rows = rows;
	progbuf[0].lim_y = (int32_t)seam;
	progbuf[0].lim_c = 0;
	progbuf[0].pad = 0;
	mfc_put(&progbuf[0], job.rec_ea, sizeof(pix_prog), TAG_PROG, 0, 0);
}

/* PIXJ_HALF_*: whether the other half is far enough for row k's loop filter (see rows_final), without waiting */
static int peer_ready(int k)
{
	const uint32_t need = half == 1 ? (uint32_t)k : (uint32_t)(k + 1);

	if (peer_seen >= need)
		return 1;
	mfc_get(&progbuf[1], job.peer_ea, sizeof(pix_prog), TAG_PROG, 0, 0);
	wait_tags(1u << TAG_PROG);
	peer_seen = half == 1 ? (uint32_t)progbuf[1].lim_y : progbuf[1].rows;   /* (the left half: the seam's rows) */
	return peer_seen >= need;
}

/* rows lf_next..k final, in order; wait 0 (PIXJ_HALF_LAZY): only as far as the other half lets without waiting */
static void final_upto(int k, int wait)
{
	while (lf_next <= k) {
		if (!wait && half && !peer_ready(lf_next))
			return;
		rows_final(lf_next);
		lf_next++;
	}
}

/* superblock row r is reconstructed: its last superblock out; row r - 1 final (or, the reconstruction half of a big
   frame, the filtering job told) */
static void row_done(int r)
{
	if (sb_open)
		sb_end();                           /* (leaves sb_open 0 but keeps sb_r, sb_c) */
	if (rsx_reread)
		rsx_reread_row(r);
	wait_io(3u << TAG_OUT | 1u << TAG_LFM); /* the row's superblocks and masks are in the frame */
	if (job.flags & PIXJ_PART_REC) {
		rec_put((uint32_t)(r + 1));
		return;
	}
	final_upto(r - ((job.flags & PIXJ_LF_LAG2) ? 2 : 1), !(job.flags & PIXJ_HALF_LAZY));   /* (row k's filter touches rows
	                                                                                            k - 1 and k only) */
	if (sb_store)                           /* row r + 1 takes the store's place of row r + 1 - store_rows: that one filtered,
	                                           and (M3.4: its bottom rows) the row after it */
		final_upto(r + 2 - (int)job.store_rows, 1);
}

/* until the other job of a split frame has `need` superblock rows at its progress line ea (PIXJ_PART_LF: the
   reconstruction's; PIXJ_HALF_*: the other half's loop filter); returns how many it has */
static int wait_row;                        /* line_wait: the superblock row its wait counts for (result.wait_rows) */

static __attribute__((noinline)) uint32_t line_wait(uint64_t ea, uint32_t need, int seam)   /* seam: lim_y's count */
{
	const uint32_t t0 = spu_read_decrementer();
	uint32_t rows, dt;

	for (;;) {
		uint32_t t1;

		mfc_get(&progbuf[1], ea, sizeof(pix_prog), TAG_PROG, 0, 0);
		wait_tags(1u << TAG_PROG);
		rows = seam ? (uint32_t)progbuf[1].lim_y : progbuf[1].rows;
		if (rows >= need)
			break;
		t1 = spu_read_decrementer();
		while (t1 - spu_read_decrementer() < 80)   /* about a microsecond between two looks */
			;
	}
	dt = t0 - spu_read_decrementer();
	result.ticks_wait_half += dt;
	result.wait_rows[wait_row < PIX_WAIT_ROWS ? wait_row : PIX_WAIT_ROWS - 1] += dt;
	return rows;
}

/* PIXJ_PART_LF: the loop filter and the borders of a frame another job reconstructs: superblock row k once row k + 1 is
   reconstructed (its intra prediction read row k unfiltered, and its superblocks fetched their rows above) */
static void lf_part(void)
{
	uint32_t have = 0;
	int k;

	for (k = 0; k < sb_rows; k++) {
		const uint32_t need = (uint32_t)(k + 2 < sb_rows ? k + 2 : sb_rows);

		if (have < need)
			have = line_wait(job.rec_ea, need, 0);
		rows_final(k);
	}
}

/* superblock row k loop filtered (row k + 1 is reconstructed, so row k's intra prediction needs nothing more of it); the
   rows that are final now (the next row's filtering still changes the 8 above it) get their borders; the progress out */
static void rows_final(int k)
{
	const int last = k == sb_rows - 1, fh = (int)job.height, fhc = ((int)job.height + 1) >> 1;
	const int lim_y = last ? fh : MIN(fh, 64 * (k + 1) - 8), lim_c = last ? fhc : MIN(fhc, 32 * (k + 1) - 8);
	uint32_t t0, t1;
	int plane;

	/* a frame split by tile columns, in libvpx's loop filter order across the seam: the left half's row k after the
	   right half's row k - 1 (the seam's vertical edge changed the 8 columns left of it, rows the left half's row k
	   filters again); the right half's row k after the left half's (its first superblock's columns -16..-1 are the
	   left half's last, filtered) */
	wait_row = k;
	if (half == 1 && k > 0 && !lf_on)       /* (with the filter on, pass2_row waits, before its last superblock) */
		line_wait(job.peer_ea, (uint32_t)k, 1);
	if (half == 2)
		line_wait(job.peer_ea, (uint32_t)(k + 1), 0);
	{
		const uint32_t wh0 = result.ticks_wait_half;

		t0 = spu_read_decrementer();
		if (lf_on)
			pass2_row(k);
		t1 = spu_read_decrementer();
		ticks_p2 += (t0 - t1) - (result.ticks_wait_half - wh0);   /* (the left half's seam wait is the halves' wait) */
	}
	if (half == 1) {                        /* the borders and the frame's progress are the right half's */
		half_put((uint32_t)(k + 1), (uint32_t)(k + 1));
		return;
	}
	if (brd_on) {
		for (plane = 0; plane < 3; plane++) {
			const int lim = plane ? lim_c : lim_y, done = plane ? brd_c : brd_y;

			if (lim > done)
				borders_lr(plane, done, lim);
		}
		if (lim_y > brd_y)
			brd_y = lim_y;
		if (lim_c > brd_c)
			brd_c = lim_c;
		for (plane = 0; plane < 3; plane++) {
			if (k == 0)
				borders_tb(plane, 1);
			if (last)
				borders_tb(plane, 0);
		}
	}
	ticks_p3 += t1 - spu_read_decrementer();
	prog_put((uint32_t)(k + 1), last ? PIX_LIM_ALL : lim_y, last ? PIX_LIM_ALL : lim_c);
	if (half == 2)
		half_put((uint32_t)(k + 1), (uint32_t)(k + 1));
}

/* ---- a job ------------------------------------------------------------------------------------------------- */

static void run_job(void)
{
	uint32_t t0, t1;
	int k;

#if TVP9_PIX_PRODUCTION
	if (job.flags & ~(uint32_t)PIX_PRODUCTION_FLAGS) {   /* libvpx's C, a debug check, an unknown flag: not this variant's */
		result.status = PIX_BAD_JOB;
		return;
	}
#elif PIX_SIMD && !PIX_CDEC
	if (job.flags & (uint32_t)PIX_CDEC_FLAGS) {   /* libvpx's C kernels: not built in (TVP9_PIX_C_DECODE) */
		result.status = PIX_BAD_JOB;
		return;
	}
#endif
	mi_rows = ((int)job.height + 7) >> 3;
	mi_cols = ((int)job.width + 7) >> 3;
	sb_rows = (mi_rows + 7) >> 3;
	sb_cols = (mi_cols + 7) >> 3;
	frame_w8 = ((int)job.width + 7) & ~7;
	frame_h8 = ((int)job.height + 7) & ~7;
	if (!lf_ready) {
		memset(&lfc, 0, sizeof(lfc));
		lfc.lf.sharpness_level = 0;
		vp9_loop_filter_init(&lfc);
		lf_ready = 1;
	}
	lfc.mi_rows = mi_rows;
	lfc.mi_cols = mi_cols;
	lfc.mi_stride = 8;
	if (job.lf_level) {
		lfc.lf.filter_level = (int)job.lf_level;
		lfc.lf.sharpness_level = (int)job.lf_sharpness;
		lfc.lf.mode_ref_delta_enabled = (uint8_t)job.lf_delta_enabled;
		for (k = 0; k < 4; k++)
			lfc.lf.ref_deltas[k] = (signed char)job.lf_ref_deltas[k];
		lfc.lf.mode_deltas[0] = (signed char)job.lf_mode_deltas[0];
		lfc.lf.mode_deltas[1] = (signed char)job.lf_mode_deltas[1];
		memset(&lfc.seg, 0, sizeof(lfc.seg));
		vp9_loop_filter_frame_init(&lfc, (int)job.lf_level);
	}
#if PIX_SIMD && PIX_CDEC
	c_mc = (job.flags & PIXJ_C_MC) != 0;
	lf_c = (job.flags & PIXJ_C_LPF) != 0;
	c_tx = (job.flags & PIXJ_C_TX) != 0;
	c_ip = (job.flags & PIXJ_C_IP) != 0;
	lf_new = 1;                             /* (the only SIMD version left) */
#ifdef __SPU__
	c_lfm = (job.flags & PIXJ_C_LFM) != 0;
#endif
#elif PIX_SIMD
	lf_new = 1;                             /* (the production variant, the test variant without TVP9_PIX_C_DECODE: c_mc, lf_c,
	                                           c_tx, c_ip, c_lfm are 0 - the jobs that ask for libvpx's C were turned away
	                                           above) */
#else
	c_mc = 1;                               /* the Mac model's C build: libvpx's C convolution (c_lfm is 1 too) */
#endif
	lfm_scratch = eal(job.lfm_ea + (uint64_t)sb_rows * sb_cols * PIX_LFM_BYTES);
	win_setup();
	rsx_pred = (job.flags & PIXJ_RSX_PRED) != 0 && !job.intra_frame;
	rsx_rows_ok = -1;
	rsx_dead = 0;
	pred_r = pred_c = -1;
#if !TVP9_PIX_PRODUCTION
	rsx_check = rsx_pred && (job.flags & PIXJ_RSX_CHECK) != 0;
	rsx_reread = rsx_pred && !rsx_check && (job.flags & PIXJ_RSX_REREAD) != 0;
#endif
	rsx_sizes = (job.rsx_sizes & 0x1FFFu) ? job.rsx_sizes & 0x1FFFu : 0x1FFFu;
	rsx_two = (job.flags & PIXJ_RSX_COMPOUND) != 0;
	rsx_strips = (job.flags & PIXJ_RSX_STRIPS) != 0;
	strip_per = (int)(job.pred_pitch_y / PIX_STRIP_W);
	pred_up = rsx_strips ? PRED_UP : 0;
	sb_store = (job.flags & PIXJ_SBSTORE) && job.lf_level && !(job.flags & (PIXJ_NO_LF | PIXJ_PART_REC | PIXJ_PART_LF)) &&
	           job.store_rows >= 4 && !(job.store_rows & (job.store_rows - 1));
	rsx_sizes2 = !rsx_two ? 0 : (job.rsx_sizes >> 16 & 0x1FFFu) ? job.rsx_sizes >> 16 & 0x1FFFu : rsx_sizes;
	chk_row = -1;
	lf_on = job.lf_level && !(job.flags & PIXJ_NO_LF);
	brd_on = (job.flags & PIXJ_BORDERS) != 0;
	half = (job.flags & PIXJ_HALF_A) ? 1 : (job.flags & PIXJ_HALF_B) ? 2 : 0;
	lf_next = 0;
	peer_seen = 0;
	c_lo = half == 2 ? (int)job.seam : 0;
	c_hi = half == 1 ? (int)job.seam : sb_cols;
	if (half && (job.seam == 0 || (int)job.seam >= sb_cols)) {
		result.status = PIX_BAD_JOB;
		return;
	}
	ticks_p2 = ticks_p3 = 0;
	brd_y = brd_c = 0;
#if PIX_CSUM
	csum_q = spu_splats(0u);
#endif
	if (job.flags & PIXJ_PART_LF) {         /* the filtering half of a big frame: no records */
		lf_part();
		result.ticks_pass2 = ticks_p2;
		result.ticks_pass3 = ticks_p3;
#if PIX_CSUM
		for (k = 0; k < 4; k++)
			result.csum[k] = spu_extract(csum_q, k);
#endif
		wait_tags(0xFFFFu);
		result.status = PIX_OK;
		return;
	}
	for (k = 0; k < 3; k++)
		if (job.intra_frame)
			rlim_y[k] = rlim_c[k] = PIX_LIM_ALL;   /* no windows */
		else
			ref_refresh(k);
	rec_start(job.records_ea, job.records_bytes);
	t0 = spu_read_decrementer();
	if (pass1() != 0) {
		result.status = PIX_BAD_RECORDS;
		wait_tags(0xFFFFu);
		if (job.flags & PIXJ_PART_REC)
			rec_put((uint32_t)sb_rows);     /* the filtering job goes on (and the frames after it differ) */
		else
			prog_put((uint32_t)sb_rows, PIX_LIM_ALL, PIX_LIM_ALL);   /* the frames that wait for this one go on (and differ) */
		if (half)
			half_put((uint32_t)sb_rows, (uint32_t)sb_rows);    /* ... and the other half */
		wait_tags(0xFFFFu);
		return;
	}
	t1 = spu_read_decrementer();
	result.ticks_pass2 = ticks_p2;          /* pass 2 and 3 run inside pass 1's loop, a superblock row behind */
	result.ticks_pass3 = ticks_p3;
	result.ticks_pass1 = (t0 - t1) - ticks_p2 - ticks_p3 - result.ticks_wait_half;   /* (a half's waits for the other apart) */
#if PIX_CSUM
	for (k = 0; k < 4; k++)
		result.csum[k] = spu_extract(csum_q, k);
#endif
	wait_tags(0xFFFFu);
	result.status = rsx_dead ? PIX_RSX_TIMEOUT : PIX_OK;
}

/* ---- the self-test (PIXJ_SELFTEST): the SIMD kernels against libvpx's C ones on generated input (the test variant)
   ------------------------------------------------------------------------------------------------------------------ */

#if PIX_SIMD && !TVP9_PIX_PRODUCTION
#ifdef __SPU__
/* (M3.6) the self-test's own code is compiled for size, as libvpx's C (its reference): the kernels it checks are
   compiled where they are defined, as in the production variant */
#pragma GCC push_options
#pragma GCC optimize ("Os")
#endif
#define ST_CONV 1440                        /* convolution cases: 13 sizes x 4 kernels, random subpel / offsets / data */
#define ST_LPF  320                         /* loop filter cases: whole superblocks, random edges / levels / frame edges */
#define ST_ITX  2000                        /* inverse transform cases: 4 sizes x 4 types, sparse coefficients, DC only */
#define ST_IP   4000                        /* intra prediction cases: 10 modes x 4 sizes, random edges, positions, neighbours */
#define ST_S    112                         /* the convolution buffers' stride */

static uint32_t st_seed;

static uint32_t st_rand(void)
{
	st_seed = st_seed * 1103515245u + 12345u;
	return st_seed >> 9;
}

/* mode 0: random bytes, 1: 0 or 255 (the sums' extremes), 2: smooth */
static void st_fill(uint8_t *p, int n, int mode)
{
	const int base = (int)(st_rand() & 255);
	int i;

	for (i = 0; i < n; i++) {
		const uint32_t r = st_rand();

		p[i] = mode == 0 ? (uint8_t)r : mode == 1 ? (uint8_t)((r & 1) ? 255 : 0) : (uint8_t)clampi(base + (int)(r & 15) - 8, 0, 255);
	}
}

static int st_cmp(const uint8_t *a, const uint8_t *b, int n)
{
	int i;

	for (i = 0; i < n; i++)
		if (a[i] != b[i])
			return i;
	return -1;
}

/* the first difference: what (1 convolution, 2 edge filter), its parameters, where */
static void st_differs(uint32_t what, uint32_t params, uint32_t where)
{
	if (!result.st_first[0]) {
		result.st_first[0] = what;
		result.st_first[1] = params;
		result.st_first[2] = where;
	}
}

static void selftest_conv(void)
{
	static const uint8_t sizes[13][2] = { { 4, 4 },   { 4, 8 },   { 8, 4 },   { 8, 8 },   { 8, 16 },  { 16, 8 }, { 16, 16 },
	                                      { 16, 32 }, { 32, 16 }, { 32, 32 }, { 32, 64 }, { 64, 32 }, { 64, 64 } };
	uint8_t *src = warena, *d1 = warena + 80 * ST_S, *d2 = d1 + 66 * ST_S;
	int n;

	for (n = 0; n < ST_CONV; n++) {
		const int w = sizes[n % 13][0], h = sizes[n % 13][1], filter = (n / 13) & 3;
		const uint32_t r = st_rand(), r2 = st_rand();
		const int subx = (r & 3) ? (int)((r >> 2) & 15) : 0, suby = (r & 0xC0) ? (int)((r >> 8) & 15) : 0;
		const int avg = (int)((r >> 12) & 1), ox = (int)((r >> 13) & 15);
		const int xo = w >= 16 ? (int)(r2 & 1) * 16 : w == 8 ? (int)(r2 & 1) * 8 : (int)(r2 & 3) * 4;
		const int c0 = 16 + ox - (subx ? 3 : 0), y0 = 8 - (suby ? 3 : 0);
		/* every fourth case up to 32x32: U and V together (mc_run_uv), V's window other rows and columns of the data */
		const int uv = (n & 3) == 3 && w <= 32 && h <= 32, vo = 2 * ST_S + 16;
		uint32_t t0;
		int k;

		st_fill(src, 80 * ST_S, (int)((r2 >> 2) % 3));
		st_fill(d1, 66 * ST_S, 0);
		memcpy(d2, d1, 66 * ST_S);
		t0 = spu_read_decrementer();
		if (uv)
			mc_run_uv(src + y0 * ST_S + (c0 & ~15), src + vo + y0 * ST_S + (c0 & ~15), ST_S, c0 & 15, w, h, filter, subx, suby,
			          d1 + ST_S + 16 + xo, d1 + 34 * ST_S + 16 + xo, ST_S, avg);
		else
			mc_run(src + y0 * ST_S + (c0 & ~15), ST_S, c0 & 15, w, h, filter, subx, suby, d1 + ST_S + 16 + xo, ST_S, avg);
		result.st_ticks[0] += t0 - spu_read_decrementer();
		t0 = spu_read_decrementer();
		vp9_ref_convolve(src + 8 * ST_S + 16 + ox, ST_S, d2 + ST_S + 16 + xo, ST_S, (const InterpKernel *)kernels[filter], subx, suby, w,
		                 h, avg);
		if (uv)
			vp9_ref_convolve(src + vo + 8 * ST_S + 16 + ox, ST_S, d2 + 34 * ST_S + 16 + xo, ST_S, (const InterpKernel *)kernels[filter],
			                 subx, suby, w, h, avg);
		result.st_ticks[1] += t0 - spu_read_decrementer();
		result.st_conv++;
		k = st_cmp(d1, d2, 66 * ST_S);
		if (k >= 0) {
			result.st_conv_bad++;
			st_differs(1, (uint32_t)(w << 24 | h << 16 | filter << 12 | subx << 8 | suby << 4 | avg),
			           (uint32_t)(k | ox << 16 | xo << 24));
		}
	}
}

/* a superblock window plane (rows x cols at stride ws): 8x8 blocks with their own offsets (the edges), plus noise.
   mode 0: smooth, 1: a little noise, 2: more, 3: random */
static void st_lf_fill(uint8_t *w, int ws, int rows, int cols, int mode)
{
	const int base = 40 + (int)(st_rand() % 176);
	int8_t off[10][10];
	int y, x;

	for (y = 0; y < 10; y++)
		for (x = 0; x < 10; x++) {
			const uint32_t q = st_rand();

			off[y][x] = (int8_t)(q % 3 == 0 ? (int)((q >> 2) % 41) - 20 : (int)((q >> 2) % 9) - 4);
		}
	for (y = 0; y < rows; y++)
		for (x = 0; x < cols; x++) {
			const uint32_t q = st_rand();
			const int noise = mode == 0 ? (int)(q % 3) - 1 : mode == 1 ? (int)(q % 7) - 3 : mode == 2 ? (int)(q % 25) - 12 : (int)(q & 255) - base;

			w[y * ws + x] = (uint8_t)clampi(base + off[y >> 3][x >> 3] + noise, 0, 255);
		}
}

/* the reference: libvpx's C loop filter (lf_planes_c) - through lf_planes where the decode has it too, so that its code
   is there once */
#if PIX_CDEC
#define LF_PLANES_C_REF(y, u, v, lfm, mi_row) lf_planes((y), (u), (v), (lfm), (mi_row), 0)
#else
#define LF_PLANES_C_REF(y, u, v, lfm, mi_row) lf_planes_c((y), (u), (v), (lfm), (mi_row))
#endif

/* whole superblocks: random edges / filter sizes / levels / frame edges, the SIMD plane filters against libvpx's
   vp9_filter_block_plane_ss00 / ss11 with its C edge filters */
static void selftest_lf(void)
{
	uint8_t *a = warena, *b = warena + LF_SET;
	int n;

	if (!lf_ready) {
		memset(&lfc, 0, sizeof(lfc));
		vp9_loop_filter_init(&lfc);
		lf_ready = 1;
	}
	for (n = 0; n < ST_LPF; n++) {
		const uint32_t r = st_rand();
		const int mi_row = (int)(r % 3) * 8, rows = clampi(1 + (int)((r >> 2) % 12), 1, 8), mode = (int)((r >> 6) & 3);
		vp9_lf_mask lfm __attribute__((aligned(16)));
		uint32_t t0;
		int i, k;

		lfc.mi_rows = mi_row + rows;
		lfc.mi_cols = 64;
		memset(&lfm, 0, sizeof(lfm));
		for (i = 0; i < 64; i++) {
			const uint32_t q = st_rand();
			const int t = (int)(q % 3), lvl = (q >> 2) % 8 == 0 ? 0 : 1 + (int)((q >> 5) % 63);
			const int tx = t == 0 ? ((q >> 12) & 1 ? TX_8X8 : TX_4X4) : t == 1 ? TX_8X8 : TX_16X16;

			lfm.lfl_y[i] = (uint8_t)lvl;
			if (!lvl)
				continue;
			if ((q >> 11) & 1)
				lfm.left_y[tx] |= (uint64_t)1 << i;
			if ((q >> 13) & 1)
				lfm.above_y[t == 0 ? ((q >> 15) & 1 ? TX_8X8 : TX_4X4) : tx] |= (uint64_t)1 << i;
			if (t == 0 && ((q >> 14) & 1))
				lfm.int_4x4_y |= (uint64_t)1 << i;
		}
		for (i = 0; i < 16; i++) {
			const uint32_t q = st_rand();
			const int t = (int)(q % 3), tx = t == 0 ? ((q >> 12) & 1 ? TX_8X8 : TX_4X4) : t == 1 ? TX_8X8 : TX_16X16;

			if (!lfm.lfl_y[(i >> 2) * 16 + (i & 3) * 2])
				continue;
			if ((q >> 11) & 1)
				lfm.left_uv[tx] |= (uint16_t)(1u << i);
			if ((q >> 13) & 1)
				lfm.above_uv[t == 0 ? ((q >> 15) & 1 ? TX_8X8 : TX_4X4) : tx] |= (uint16_t)(1u << i);
			if (t == 0 && ((q >> 14) & 1))
				lfm.int_4x4_uv |= (uint16_t)(1u << i);
		}
		{
			const uint32_t seed = st_seed;  /* both versions get the same pixels */
			int ver;

			for (ver = 1; ver < 2; ver++) {   /* version 2 (lf_new 1; version 3 is gone) */
				st_seed = seed;
				st_lf_fill(a, LYS, 72, LYS, mode);
				st_lf_fill(a + 72 * LYS, LCS, 40, LCS, mode);
				st_lf_fill(a + 72 * LYS + 40 * LCS, LCS, 40, LCS, mode);
				memcpy(b, a, LF_MASK);
				lf_new = ver;
				t0 = spu_read_decrementer();
				lf_planes(b + 8 * LYS + 16, b + 72 * LYS + 8 * LCS + 16, b + 72 * LYS + 40 * LCS + 8 * LCS + 16, &lfm, mi_row, 1);
				result.st_ticks_lf2 += t0 - spu_read_decrementer();
				t0 = spu_read_decrementer();
				LF_PLANES_C_REF(a + 8 * LYS + 16, a + 72 * LYS + 8 * LCS + 16, a + 72 * LYS + 40 * LCS + 8 * LCS + 16, &lfm, mi_row);
				if (ver == 1)
					result.st_ticks[3] += t0 - spu_read_decrementer();
				k = st_cmp(b, a, LF_MASK);
				if (k >= 0) {
					result.st_lpf_bad2++;
					st_differs(2, (uint32_t)(mi_row | rows << 8 | mode << 16 | ver << 19 | n << 20), (uint32_t)k);
				}
			}
			lf_new = 1;
		}
		result.st_lpf++;
	}
	result.st_ticks[2] = result.st_ticks_lf2;   /* "SIMD" in the summary: version 2 (version 1 is gone) */
	result.st_lpf_bad = result.st_lpf_bad2;
}

#if !PIX_CDEC
/* the test variant without TVP9_PIX_C_DECODE: libvpx's C 32x32 transform runs in selftest_itx only - its rows
   (VP9_IDCT32_OUT) in the arena's second half, the test's blocks in the first 8 KB, its coefficients (dq) in mc_t */
static void *pix_idct32_rows(void)
{
	_Static_assert(2 * 64 * 64 <= ARENA_HALF && 32 * 32 * sizeof(tran_low_t) <= ARENA_HALF,
	               "the self-test's transform blocks and the C 32x32 transform's rows lie apart in the arena");
	return warena + ARENA_HALF;
}
#endif

/* sparse random coefficients (and DC-only blocks) of every size and type: the SIMD transforms against libvpx's C.
   (M3.6) A quarter of the 16x16 and 32x32 cases are shaped: up to 32 coefficients (-64..64) in the rows below rl and
   the columns below cl (4, 8 or N each) - the kernels for inputs that are zero beyond the first 4 or 8, many set */
static void selftest_itx(void)
{
	uint8_t *d1 = warena, *d2 = warena + 64 * 64;
	int n;

	for (n = 0; n < ST_ITX; n++) {
		const uint32_t r = st_rand();
		const int tx_size = n & 3, tt = tx_size == TX_32X32 ? DCT_DCT : (int)((r >> 2) & 3), N = 4 << tx_size;
		const int dconly = tt == DCT_DCT && (r & 0x30) == 0;
		const int xo = N >= 16 ? 0 : N == 8 ? 8 * (int)((r >> 6) & 1) : 4 * (int)((r >> 6) & 3);
		const int shaped = !dconly && N >= 16 && (r >> 30) == 0;
		const uint32_t sh = shaped ? st_rand() : 0;
		const int rl = (sh & 3) == 3 ? N : 4 << (sh & 1), cl = (sh & 12) == 12 ? N : 4 << ((sh >> 2) & 1);
		const int nnz = dconly ? 1 : 1 + (int)(shaped ? (sh >> 8) & 31 : (r >> 8) % 8);
		uint32_t t0, por = 0;
		int k;

		st_fill(d1, 64 * 64, (int)((r >> 12) % 3));
		memcpy(d2, d1, 64 * 64);
		memset(dq, 0, sizeof(tran_low_t) * (size_t)(N * N));
		itx_clear(tx_size);
		for (k = 0; k < nnz; k++) {
			const uint32_t q = st_rand();
			const int lim = (q & 1) ? N : (N + 3) / 4;
			const int rr = dconly ? 0 : (int)((q >> 1) % (uint32_t)(shaped ? rl : lim));
			const int cc = dconly ? 0 : (int)((q >> 7) % (uint32_t)(shaped ? cl : lim));
			const int v = dconly ? (int)((q >> 13) % 4001) - 2000 : shaped ? (int)((q >> 13) % 129) - 64 : (int)((q >> 13) % 401) - 200;

			dq[rr * N + cc] = v;
			itx_put(tx_size, (uint32_t)(rr * N + cc), v);
			por |= (uint32_t)(rr * N + cc);
		}
		t0 = spu_read_decrementer();
		if (dconly)
			itx_dc(tx_size, dq[0], d1 + 8 * 64 + 16 + xo, 64);
		else
			itx_run(tx_size, tt, por, d1 + 8 * 64 + 16 + xo, 64);
		result.st_ticks_itx[0] += t0 - spu_read_decrementer();
		t0 = spu_read_decrementer();
		vp9_ref_inverse_transform(tx_size, tt, 0, dq, d2 + 8 * 64 + 16 + xo, 64);
		result.st_ticks_itx[1] += t0 - spu_read_decrementer();
		result.st_itx++;
		k = st_cmp(d1, d2, 64 * 64);
		if (k >= 0) {
			result.st_itx_bad++;
			st_differs(3, (uint32_t)(tx_size | tt << 4 | dconly << 8 | shaped << 9 | nnz << 12 | n << 20), (uint32_t)k);
		}
	}
}

/* intra prediction: every mode and size on random edges (all of above[-16..79] and left[0..47] random, so a predictor
   reading a byte the C one does not shows), at every position a block of that size can take in a quadword, in a buffer
   of random neighbours */
static void selftest_ipred(void)
{
	static uint8_t above_data[96] __attribute__((aligned(16))), left_col[48] __attribute__((aligned(16)));
	uint8_t *d1 = warena, *d2 = warena + 48 * 80;
	int n;

#if PIX_CDEC
	c_ip = 0;
#endif
	for (n = 0; n < ST_IP; n++) {
		const uint32_t r = st_rand();
		const int mode = n % INTRA_MODES, tx_size = (n / INTRA_MODES) & 3, bs = 4 << tx_size;
		const int xo = bs >= 16 ? 0 : bs == 8 ? 8 * (int)((r >> 4) & 1) : 4 * (int)((r >> 4) & 3);
		const int have_left = (r >> 8) & 1, have_above = (r >> 9) & 1;
		uint8_t *p1 = d1 + 8 * 80 + 16 + xo, *p2 = d2 + 8 * 80 + 16 + xo;
		uint32_t t0;
		int k;

		st_fill(above_data, sizeof(above_data), (int)((r >> 12) % 3));
		st_fill(left_col, sizeof(left_col), (int)((r >> 14) % 3));
		st_fill(d1, 48 * 80, 0);
		memcpy(d2, d1, 48 * 80);
		t0 = spu_read_decrementer();
		ipred(mode, tx_size, have_left, have_above, p1, 80, above_data + 16, left_col);
		result.st_ticks_ip[0] += t0 - spu_read_decrementer();
		t0 = spu_read_decrementer();
		vp9_ref_intra_predict(mode, tx_size, have_left, have_above, p2, 80, above_data + 16, left_col);
		result.st_ticks_ip[1] += t0 - spu_read_decrementer();
		result.st_ip++;
		k = st_cmp(d1, d2, 48 * 80);
		if (k >= 0) {
			result.st_ip_bad++;
			st_differs(4, (uint32_t)(mode | tx_size << 4 | have_left << 8 | have_above << 9 | xo << 12 | n << 20), (uint32_t)k);
		}
	}
}

/* the loop filter's pieces on fixed data: one 16-lane edge run with no filter (random data, level 1), filter4 only,
   filter8 only, filter16 only, filter4 + filter16 (half the lanes each), and one 16x16 block transpose; PIX_ST_BENCH
   runs each, the data restored before every run (outside the timing) */
static void selftest_lfbench(void)
{
	static const int8_t ka[5] = { 8, 4, 8, 16, 16 }, lvl[5] = { 1, 32, 32, 32, 32 };
	uint8_t *src = warena, *buf = warena + 4096;
	int k, n, y, x;

	for (k = 0; k < 5; k++) {
		uint32_t t = 0;

		for (y = 0; y < 32; y++)
			for (x = 0; x < 64; x++) {
				const int noisy = k == 1 || (k == 4 && (x & 15) >= 8);
				const int v = k == 0 ? (int)(st_rand() & 255) : (y < 16 ? 100 : noisy ? 110 : 102) + (noisy ? (int)(st_rand() % 7) - 3 : 0);

				src[y * 64 + x] = (uint8_t)v;
			}
		for (n = 0; n < PIX_ST_BENCH; n++) {
			uint32_t t0;

			memcpy(buf, src, 32 * 64);
			lf_runs[0] = lf_run_put(16 * 64, ka[k], ka[k], lvl[k], lvl[k]);   /* one run */
			t0 = spu_read_decrementer();
			lf_do_runs(lf_runs, 1, buf, 64);
			t += t0 - spu_read_decrementer();
		}
		result.st_bench[k] = t;
	}
	{
		const uint32_t t0 = spu_read_decrementer();

		for (n = 0; n < PIX_ST_BENCH; n++) {
			lf_tblock(src + (n & 7) * 64, 64, buf, 64);
			__asm__ volatile("" ::: "memory");   /* no hoisting the loads out of the loop */
		}
		result.st_bench[5] = t0 - spu_read_decrementer();
	}
}

#ifdef __SPU__                              /* (the block by block mask builder it checks is SPU code) */
/* the loop filter masks: random superblocks (partitions as decode_partition forces them at the frame's edges, random
   block sizes, transform sizes, skips, references, modes, segments, levels; frame edges at every row and column),
   built block by block against libvpx's vp9_setup_mask + vp9_adjust_mask */
#define ST_LFM 2000

static const uint8_t st_max_tx[BLOCK_SIZES] = { 0, 0, 0, 1, 1, 1, 2, 2, 2, 3, 3, 3, 3 };
#define st_mi sbmi                          /* (the decoder's: free during the self-test) */
static uint8_t st_br[64], st_bc[64];
static int st_nb;

static void st_lfm_block(int mi_row, int mi_col, int r, int c, int bs)
{
	vp9_mi *m = &st_mi[st_nb];
	const uint32_t q = st_rand();
	const int inter = (q >> 3) & 1;

	memset(m, 0, sizeof(*m));
	m->sb_type = (uint8_t)bs;
	m->tx_size = (uint8_t)(q % (uint32_t)(st_max_tx[bs] + 1));
	m->ref_frame[0] = (int8_t)(inter ? 1 + (int)((q >> 4) % 3) : INTRA_FRAME);
	m->ref_frame[1] = -1;
	m->mode = (uint8_t)(inter ? NEARESTMV + (int)((q >> 6) & 3) : (int)((q >> 8) % INTRA_MODES));
	m->skip = (uint8_t)((q >> 12) & 1);
	m->segment_id = (uint8_t)((q >> 13) & 7);
	st_br[st_nb] = (uint8_t)r;
	st_bc[st_nb] = (uint8_t)c;
	st_nb++;
	grid_put(r, c, MIN(num_8x8_blocks_high_lookup[bs], lfc.mi_rows - (mi_row + r)), MIN(num_8x8_blocks_wide_lookup[bs], lfc.mi_cols - (mi_col + c)), m);
}

static void st_lfm_part(int mi_row, int mi_col, int r, int c, int n8l2)
{
	static const uint8_t sizes[4][3] = { { BLOCK_8X8, BLOCK_8X4, BLOCK_4X8 }, { BLOCK_16X16, BLOCK_16X8, BLOCK_8X16 },
	                                     { BLOCK_32X32, BLOCK_32X16, BLOCK_16X32 }, { BLOCK_64X64, BLOCK_64X32, BLOCK_32X64 } };
	const int hbs = (1 << n8l2) >> 1, ar = mi_row + r, ac = mi_col + c;
	const int has_rows = ar + hbs < lfc.mi_rows, has_cols = ac + hbs < lfc.mi_cols;
	const uint32_t q = st_rand() & 3;
	int part;

	if (ar >= lfc.mi_rows || ac >= lfc.mi_cols)
		return;
	if (!has_rows && !has_cols)
		part = PARTITION_SPLIT;
	else if (!has_rows)
		part = (q & 1) ? PARTITION_SPLIT : PARTITION_HORZ;
	else if (!has_cols)
		part = (q & 1) ? PARTITION_SPLIT : PARTITION_VERT;
	else
		part = (int)q;
	if (!hbs) {                             /* an 8x8: one mode info, its 4x4 blocks inside */
		st_lfm_block(mi_row, mi_col, r, c, part == PARTITION_SPLIT ? BLOCK_4X4 : sizes[0][part]);
		return;
	}
	switch (part) {
	case PARTITION_NONE:
		st_lfm_block(mi_row, mi_col, r, c, sizes[n8l2][0]);
		break;
	case PARTITION_HORZ:
		st_lfm_block(mi_row, mi_col, r, c, sizes[n8l2][1]);
		if (has_rows)
			st_lfm_block(mi_row, mi_col, r + hbs, c, sizes[n8l2][1]);
		break;
	case PARTITION_VERT:
		st_lfm_block(mi_row, mi_col, r, c, sizes[n8l2][2]);
		if (has_cols)
			st_lfm_block(mi_row, mi_col, r, c + hbs, sizes[n8l2][2]);
		break;
	default:
		st_lfm_part(mi_row, mi_col, r, c, n8l2 - 1);
		st_lfm_part(mi_row, mi_col, r, c + hbs, n8l2 - 1);
		st_lfm_part(mi_row, mi_col, r + hbs, c, n8l2 - 1);
		st_lfm_part(mi_row, mi_col, r + hbs, c + hbs, n8l2 - 1);
		break;
	}
}

static void selftest_lfm(void)
{
	vp9_lf_mask ref __attribute__((aligned(16))), out __attribute__((aligned(16)));
	int n, i, j, k;

	for (n = 0; n < ST_LFM; n++) {
		const uint32_t r = st_rand();
		const int mi_row = 8 * (int)(r % 3), mi_col = 8 * (int)((r >> 2) % 3);
		const int rows = (r >> 4) & 1 ? 8 + 8 : 1 + (int)((r >> 5) % 8), cols = (r >> 8) & 1 ? 8 + 8 : 1 + (int)((r >> 9) % 8);
		uint32_t t0;

		lfc.mi_rows = mi_row + rows;
		lfc.mi_cols = mi_col + cols;
		for (i = 0; i < MAX_SEGMENTS; i++)
			for (j = 0; j < MAX_REF_FRAMES; j++)
				for (k = 0; k < 2; k++) {
					const uint32_t q = st_rand();

					lfc.lf_info.lvl[i][j][k] = (uint8_t)((q & 7) == 0 ? 0 : (q >> 3) % 64);
				}
		memset(sbgrid, 0, sizeof(sbgrid));
		st_nb = 0;
		st_lfm_part(mi_row, mi_col, 0, 0, 3);
		memset(&ref, 0, sizeof(ref));
		t0 = spu_read_decrementer();
		vp9_setup_mask(&lfc, mi_row, mi_col, sbgrid, 8, &ref);
		vp9_adjust_mask(&lfc, mi_row, mi_col, &ref);
		result.st_ticks_lfm[1] += t0 - spu_read_decrementer();
		t0 = spu_read_decrementer();
		sb_masks_begin();
		for (i = 0; i < st_nb; i++)
			mask_block(&st_mi[i], st_br[i], st_bc[i]);
		sb_masks_end(&out, mi_row, mi_col);
		result.st_ticks_lfm[0] += t0 - spu_read_decrementer();
		k = st_cmp((const uint8_t *)&ref, (const uint8_t *)&out, (int)sizeof(ref));
		if (k >= 0) {
			result.st_lfm_bad++;
			st_differs(5, (uint32_t)(mi_row | mi_col << 8 | rows << 16 | cols << 24), (uint32_t)(k | n << 16));
		}
		result.st_lfm++;
	}
}
#endif

static __attribute__((noinline)) void run_selftest(void)
{
	st_seed = 20261107u;
#if PIX_CDEC
	c_mc = 0;
#endif
	/* the C paths this program's decode has (the test app: a kernel that differs needs its C fallback; without one, a job
	   asking for it ends PIX_BAD_JOB). pad2 is that word of pix_result (vp9_pix_job.h) */
	result.pad2 = PIX_CDEC ? (uint32_t)PIX_CDEC_FLAGS : 0u;
	selftest_conv();
	selftest_lf();
#ifdef __SPU__
	selftest_lfm();
#endif
	selftest_lfbench();
	selftest_itx();
	selftest_ipred();
	result.status = PIX_OK;
}
#ifdef __SPU__
#pragma GCC pop_options
#endif
#endif

/* crt1 does not clear .bss and the local store holds what ran before (RPCS3 starts with zeros, the console does not):
   clear it, and the unused stack below this frame, before anything relies on zeros */
#ifdef __SPU__
extern char __bss_start[], _end[];

static __attribute__((noinline)) void clear_local_store(void)
{
	char *top = (char *)__builtin_frame_address(0) - 4096;

	memset(__bss_start, 0, (size_t)(_end - __bss_start));
	if (top > _end)
		memset(_end, 0, (size_t)(top - _end));
}

/* the bytes above the program's end the stack has never written (clear_local_store left zeros there) */
static uint32_t stack_unused(void)
{
	const vec_uint4 *q = (const vec_uint4 *)(((uintptr_t)_end + 15) & ~(uintptr_t)15);
	const vec_uint4 *const top = (const vec_uint4 *)((uintptr_t)__builtin_frame_address(0) & ~(uintptr_t)15);
	uint32_t n = 0;

	while (q < top && spu_extract(spu_gather(spu_cmpeq(*q, spu_splats(0u))), 0) == 15) {
		q++;
		n += 16;
	}
	return n;
}
#else
static void clear_local_store(void)         /* the Mac simulations: statics start as zeros there */
{
}

static uint32_t stack_unused(void)
{
	return 0;
}
#endif

int main(uint64_t arg1, uint64_t arg2, uint64_t arg3, uint64_t arg4)
{
	uint32_t done, answer = 0;

	(void)arg1;
	(void)arg2;
	(void)arg3;
	(void)arg4;
	clear_local_store();
#if PIX_SIMD
	mc_init();
	lf_init();
	itx_init();
	ip_init();
#endif
	sb_r = sb_c = -1;
	spu_write_decrementer(0xFFFFFFFFu);
	done = spu_read_decrementer();
	for (;;) {
		uint32_t ea = spu_read_in_mbox(), start, end;

		if (ea == 0)
			break;
		start = spu_read_decrementer();
		mfc_get(&job, ea, sizeof(job), TAG_JOB, 0, 0);
		wait_tags(1u << TAG_JOB);
		memset(&result, 0, sizeof(result));
		if (job.flags & PIXJ_SELFTEST)
#if PIX_SIMD && !TVP9_PIX_PRODUCTION
			run_selftest();
#elif TVP9_PIX_PRODUCTION
			result.status = PIX_BAD_JOB;    /* (the production variant has no self-test) */
#else
			result.status = PIX_OK;
#endif
		else if (job.records_ea % 128 || job.records_bytes % 16 || job.cur.y % 16 || job.cur.u % 16 || job.cur.v % 16 ||
		    job.stride_y % 16 || job.stride_c % 16 || job.width > 4096 || job.width == 0 || job.height == 0 ||
		    job.stride_y + 0u < job.aw + 2 * PIX_BORDER_Y || job.lfm_ea % 128 || job.prog_ea % 16 || job.rec_ea % 16 || job.peer_ea % 16 || job.ref_prog_ea[0] % 16 ||
		    job.ref_prog_ea[1] % 16 || job.ref_prog_ea[2] % 16)
			result.status = PIX_BAD_JOB;
		else
			run_job();
		end = spu_read_decrementer();
		result.ticks_total = start - end;
		result.ticks_idle = done - start;
		result.ticks_answer = answer;
		result.seq = job.seq;
		result.stack_free = stack_unused();
		mfc_put(&result, job.result_ea, sizeof(result), TAG_JOB, 0, 0);
		wait_tags(1u << TAG_JOB);
		spu_thread_throw_event(PIX_EVENT_PORT, PIX_ANSWER(job.seq, result.status), result.blocks);
		done = spu_read_decrementer();
		answer = end - done;
	}
	spu_thread_exit(0);
	return 0;
}
#endif                                      /* (VP9_PB_BUILD: the copy with branch probabilities instead) */
