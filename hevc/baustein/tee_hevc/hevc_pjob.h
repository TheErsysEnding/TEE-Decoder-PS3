/* TEE HEVC building block - made by hevc/baustein/make_baustein.sh from hevc/common/hevc_pjob.h; do not edit here: change the
   project's file and run the script again. */
/* TEE HEVC - the pixel side as a job: the CTB rows of one picture for the SPU pixel program (hevc/ps3/spu_pixel) and
 * its result. Shared by the PPU side (hevc/ps3/source/stage2.c, the Mac simulation hevc/mac/spu_pixel_sim.c) and the
 * SPU program. Owner: leaf 1.4.1.
 *
 * Layout rules (as hevc_ejob.h): the PPU (64-bit) and the SPU (32-bit) are both big-endian; every field is a
 * fixed-width integer (no pointers, no size_t, explicit padding), so the layout is the same on both. Effective
 * addresses are 64-bit fields (host pointers in the Mac simulation).
 *
 * The protocol (thp_plat.h): the PPU writes the job's address into the SPE's inbound mailbox; the program DMAs the job
 * in, reconstructs CTB rows [row0, row1) of the picture from its records (hevc_rec.h), deblocks and SAO-filters them
 * and writes the final samples into the picture's planes (cur), then puts the result block and throws
 * THP_ANSWER(seq, status) with data1 = ticks_total. Every DMA of the job is complete before the answer. The word 0
 * ends the program.
 *
 * What the program reads: the job, the records (rec_ea + rec_off, rec_size bytes: the CTU records of the job's rows
 * in order), the slice table in two parts (hevc_pslice for the loop filters, hevc_pinter for inter prediction), the
 * scaling factors when the SPS enables scaling lists, the reference pictures' final planes (by DPB slot, the slice
 * table's ref_slot), and the carry area (below). What it writes: the picture's planes, the carry area, its progress
 * line and the result. Nothing else: the TMVP motion comes from the entropy side.
 *
 * Picture planes: plane i at ea (128-byte aligned), stride a multiple of 128, at least align16(width) of the plane;
 * the program writes whole quadwords, so a row's bytes up to align16(width) may change (the cropping and the MD5 never
 * read them; the program itself never reads them as samples: reference fetches beyond the picture's right edge are
 * clamped to the edge sample in the local store, those above / below to the first / last row by the DMA list).
 *
 * The pipeline (one SPE, CTBs in raster order; S = CtbSizeY, (x0, y0) the CTB's luma position):
 *   reconstruct the CTB (prediction + residual, unfiltered) into a local store window that also holds 32 columns to
 *   its left and 6 rows above it (luma; chroma 32 columns, 4 rows), then
 *   deblock the region [x0 - 4, x0 + S - 4) x [y0 - 4, y0 + S - 4) (chroma: [xc0 - 2, ..) x [yc0 - 2, ..)), whose
 *   edges read and change only samples inside it (luma edges are 8 apart and reach 4 / 3 samples, chroma edges 8 apart
 *   and reach 2 / 1), so that its samples are final after one pass (vertical edges, then horizontal ones), then
 *   SAO-filter the region [x0 - 16, x0 + S - 16) x [y0 - 5, y0 + S - 5) (chroma [xc0 - 16, ..) x [yc0 - 3, ..)) from
 *   the deblocked samples of the window into an output buffer (SAO never reads SAO'd samples) and write it to the
 *   picture: 16-byte aligned columns.
 *   The regions start at 0 in the first CTB column / row and reach the picture's edge in the last one, so that they
 *   tile the picture. What a CTB row needs of the row above travels through the carry area in main memory: per CTB
 *   column one block (HEVC_PCARRY_*) with the 4 unfiltered and 2 deblocked bottom rows (chroma 2 + 2), the side
 *   information of the bottom two 4x4 rows (QpY, no-filter and intra flags, the BS of the vertical edges), the CTB's
 *   SAO parameters and slice. The program writes part A of block cx after the CTB's reconstruction and part B
 *   (the deblocked rows) after the next CTB's deblocking; it reads block cx (and part A of cx + 1: the unfiltered row
 *   above right for intra prediction) before CTB (cx, cy + 1). So a later program (stage 3) can give the rows of a
 *   picture to several SPEs as WPP gives CTB rows: the job of rows below reads the carry of CTB cx + 1 once the
 *   job above has finished CTB cx + 3 of its row (above_prog_ea; at a row's start CTB 2 - one CTB more than the
 *   carry needs), and inter prediction waits, before it asks for a reference window, until the reference picture's
 *   rows it reads are final (its progress line, polled). In stage 2 every reference is complete (prog_ea 0) and one
 *   job does the whole picture. */
#ifndef HEVC_PJOB_H
#define HEVC_PJOB_H

#include <stddef.h>
#include <stdint.h>

#include "hevc.h"

#define HEVC_PJOB_MAGIC     0x48504A42u      /* "HPJB" */
#define HEVC_PRES_MAGIC     0x48505253u      /* "HPRS" */
#define HEVC_PJOB_VERSION   1

/* job flags */
#define HEVC_PJOB_NO_OUT    1u               /* diagnostics: everything but the picture's write-back (and progress) */
#define HEVC_PJOB_COLD      2u               /* tests: forget the program's state between jobs (it keeps none in version 1) */

/* result status (the answer word's 8 bits) */
enum {
	HEVC_PRES_OK = 0,
	HEVC_PRES_BAD_JOB = 1,                   /* magic, version, an address, a size or the geometry not as below (msg) */
	HEVC_PRES_RECORDS = 2,                   /* the records are not the picture the job describes (msg says where) */
	HEVC_PRES_BAD_ADDR = 4,                  /* the job's own address or its result's was not aligned (no result) */
	HEVC_PRES_TIMEOUT = 5                    /* a progress line did not reach the rows waited for (stage 3) */
};

/* ---- the planes of a picture as the SPE sees them ------------------------------------------------------------- */
typedef struct {
	uint64_t ea;                             /* 128-byte aligned; 0: no plane */
	uint32_t stride;                         /* a multiple of 128, >= align16 of the plane's width */
	uint32_t pad;
} hevc_pplane;

/* a reference picture (by DPB slot) */
typedef struct {
	uint64_t prog_ea;                        /* its progress line (hevc_pprog), 0: the picture is complete */
	uint32_t pad[2];
	hevc_pplane plane[3];
} hevc_pref;

/* a picture's progress (one 128-byte line, written by the job that makes the rows final) */
typedef struct {
	uint32_t rows_y, rows_c;                 /* luma / chroma rows from the top that are final in main memory */
	uint32_t ctb_row, ctb_col;               /* the CTB row being worked on and the CTBs of it that are done (their
	                                            carry blocks written, part B of the block before them too) */
	uint32_t seq;                            /* the writing job's seq */
	uint32_t pad[27];
} __attribute__((aligned(128))) hevc_pprog;

/* ---- the slice table, two parts ------------------------------------------------------------------------------- */
/* what the loop filters and the reconstruction need of every slice segment of the picture (16 bytes) */
typedef struct {
	uint32_t slice_addr_rs;                  /* SliceAddrRs */
	uint8_t type;                            /* HEVC_SLICE_* */
	uint8_t sao;                             /* bit 0 SAO luma, bit 1 SAO chroma (with sample_adaptive_offset_enabled_flag) */
	uint8_t lf_across;                       /* slice_loop_filter_across_slices_enabled_flag */
	int8_t beta_offset_div2, tc_offset_div2;
	int8_t cb_qp_offset, cr_qp_offset;       /* pps_cb_qp_offset + slice_cb_qp_offset (8.6.1), the same for Cr */
	uint8_t pad[5];
} hevc_pslice;

/* what inter prediction needs of a slice segment (448 bytes) */
typedef struct {
	uint8_t num_ref[2];
	uint8_t wp;                              /* explicit weighted prediction (hevc_slice_ent.wp) */
	uint8_t luma_log2_wd, chroma_log2_wd;
	uint8_t pad[11];
	int8_t ref_slot[2][HEVC_MAX_REFS];       /* DPB slot of RefPicListX[i] (-1: none) */
	int16_t luma_w[2][HEVC_MAX_REFS], luma_o[2][HEVC_MAX_REFS];
	int16_t chroma_w[2][HEVC_MAX_REFS][2], chroma_o[2][HEVC_MAX_REFS][2];
	uint8_t pad2[16];
} hevc_pinter;

/* ---- the carry area: what a CTB row needs of the row above (CtbSizeY <= 64) ---------------------------------------
   Sample lines, full width, written in 16-byte aligned spans (16-byte aligned reads):
     Y lines (6):  rows y0 + S - 6, - 5 deblocked, rows y0 + S - 4 .. - 1 unfiltered (y0: the CTB row's first row)
     C lines (2 x 4, Cb then Cr): rows yc0 + S / 2 - 4, - 3 deblocked, - 2, - 1 unfiltered
   and per CTB column a block of 128 bytes:
     [0, 18)    the CTB's SAO: 3 x { u8 type, u8 param, s8 offset[4] } as in its record
     [18]       the CTB's index in the slice table
     [32, 64)   QpY of the bottom two 4x4 rows (row -2: 16 bytes, row -1: 16 bytes), per 4x4 column
     [64, 96)   their flags HEVC_PFL_*
     [96, 128)  the BS of the vertical edge on the left of each of their 4x4 blocks (0 where x % 8 != 0) */
#define HEVC_PFL_NOFILT     1                /* pcm with pcm_loop_filter_disabled_flag or cu_transquant_bypass */
#define HEVC_PFL_INTRA      2                /* CuPredMode == MODE_INTRA */
#define HEVC_PCARRY_BLK     128
#define HEVC_PCARRY_SAO     0
#define HEVC_PCARRY_SLICE   18
#define HEVC_PCARRY_QP      32
#define HEVC_PCARRY_FL      64
#define HEVC_PCARRY_BSV     96
/* the row length of the Y / C lines of a picture pic_w luma samples wide: room for whole quadwords and for the reads
   of 32 (chroma 16) samples beyond the last CTB, a multiple of 128 */
#define HEVC_PCARRY_YW(pic_w)  (((((uint32_t)(pic_w) + 15u) & ~15u) + 96u + 127u) & ~127u)
#define HEVC_PCARRY_CW(pic_w)  (((((uint32_t)(pic_w) / 2u + 15u) & ~15u) + 64u + 127u) & ~127u)
#define HEVC_PCARRY_YOFF       0u
#define HEVC_PCARRY_COFF(pic_w)   (6u * HEVC_PCARRY_YW(pic_w))
#define HEVC_PCARRY_BOFF(pic_w)   (HEVC_PCARRY_COFF(pic_w) + 8u * HEVC_PCARRY_CW(pic_w))
/* bytes of the carry area (one block more than CTB columns: the reads of block cx + 1) */
#define HEVC_PCARRY_BYTES(pic_w, pic_w_ctb) (HEVC_PCARRY_BOFF(pic_w) + ((uint32_t)(pic_w_ctb) + 1u) * HEVC_PCARRY_BLK)

/* ---- the job --------------------------------------------------------------------------------------------------- */
typedef struct {
	uint32_t magic, version;                 /* HEVC_PJOB_MAGIC, HEVC_PJOB_VERSION */
	uint32_t seq;                            /* the job's number: the answer word carries its low 16 bits */
	uint32_t flags;                          /* HEVC_PJOB_* */
	/* the SPS / PPS (version 1: 8-bit 4:2:0) */
	uint16_t pic_w, pic_h;                   /* luma samples (multiples of MinCbSizeY >= 8) */
	uint16_t pic_w_ctb, pic_h_ctb;
	uint8_t log2_ctb, log2_min_cb, log2_min_tb, log2_max_tb;
	uint8_t pcm, pcm_bit_depth, pcm_bit_depth_c, pcm_loop_filter_disabled;
	uint8_t log2_min_pcm, log2_max_pcm, amp, transform_skip;
	uint8_t transquant_bypass, constrained_intra_pred, strong_intra_smoothing, sao;
	uint8_t scaling;                         /* scaling_list_enabled_flag: the factors are at scaling_ea */
	int8_t pps_cb_qp_offset, pps_cr_qp_offset;   /* cQpPicOffset of the chroma deblocking */
	uint8_t pad0;
	uint16_t row0, row1;                     /* the job's CTB rows [row0, row1) */
	uint32_t nslices;                        /* entries of the slice table */
	uint32_t pic_seq;                        /* the caller's number of the picture */
	uint32_t pad1[2];
	/* at byte 64 */
	uint64_t rec_ea;                         /* the picture's record buffer: 16-byte aligned */
	uint32_t rec_off;                        /* the first CTU record of row0 (bytes into the buffer, a multiple of 16
	                                            in version 1: 0) */
	uint32_t rec_size;                       /* the bytes of the job's CTU records from rec_off */
	uint32_t rec_dma;                        /* bytes the SPU may read from rec_ea + rec_off (>= rec_size, a multiple of
	                                            16) */
	uint32_t pad2;
	uint64_t slices_ea;                      /* hevc_pslice[nslices], 16-byte aligned */
	uint64_t inter_ea;                       /* hevc_pinter[nslices], 16-byte aligned */
	uint64_t scaling_ea;                     /* hevc_scaling of the PPS (scaling_list_data present) or else the SPS,
	                                            16-byte aligned (job.scaling) */
	uint64_t carry_ea;                       /* HEVC_PCARRY_BYTES(pic_w, pic_w_ctb), 128-byte aligned */
	uint64_t result_ea;                      /* hevc_pres, 128-byte aligned */
	uint64_t cur_prog_ea;                    /* this picture's progress line (hevc_pprog), 0: none */
	uint64_t above_prog_ea;                  /* row0 > 0: the progress line of the job of the rows above (0: done) */
	/* at byte 144 */
	hevc_pplane cur[3];                      /* the picture: Y, Cb, Cr */
	uint32_t pad4[16];
	/* at byte 256 */
	hevc_pref ref[HEVC_MAX_DPB];             /* the reference pictures by DPB slot (plane[0].ea 0: not a reference) */
} __attribute__((aligned(128))) hevc_pjob;

/* ---- the result ------------------------------------------------------------------------------------------------ */
typedef struct {
	uint32_t magic, seq, status;             /* HEVC_PRES_MAGIC, the job's seq, HEVC_PRES_* */
	int32_t code;                            /* HEVC_E_* of the first error (0: none) */
	uint32_t ctbs, cus, tus, pus;            /* statistics: coding units, transform units, inter prediction units */
	uint32_t intra_tbs, bi_pus, pcm_cus, coded_tbs;
	uint32_t boxes, box_bytes, box_fixes, list_elems;   /* reference windows asked for, their bytes, the windows whose
	                                            columns beyond the picture were filled, DMA list elements of them */
	/* SPU decrementer ticks (79.8 MHz on the PS3) */
	uint32_t ticks_total;                    /* from taking the job's address out of the mailbox to the result's DMA */
	uint32_t ticks_wait_rec;                 /* waiting for record DMA */
	uint32_t ticks_wait_ref;                 /* waiting for reference windows (DMA and the references' progress) */
	uint32_t ticks_wait_carry;               /* waiting for the carry area (DMA and the rows above's progress) */
	uint32_t ticks_wait_out;                 /* waiting for the picture's write-back */
	uint32_t ticks_intra, ticks_inter, ticks_resid;   /* prediction and residuals (waits not counted) */
	uint32_t ticks_dbk, ticks_sao;           /* deblocking, SAO */
	uint32_t ticks_idle;                     /* waiting for this job after answering the one before */
	uint32_t ticks_answer;                   /* the answer of the job before (result DMA and event) */
	uint32_t jobs;                           /* jobs taken since the program started, this one included */
	uint32_t stack_low;                      /* the lowest local store address the stack has reached so far */
	uint32_t ls_end;                         /* the end of the program's static data (_end) */
	uint32_t dma_gets, dma_puts;             /* DMA commands (a list counts once) */
	uint32_t get_bytes, put_bytes;
	uint32_t plan_ahead;                     /* inter prediction units whose windows were asked for a CTB ahead */
	uint32_t pad[28];
	char msg[128];                           /* at byte 256: the first error's text (hevc_err.msg, shortened) */
} __attribute__((aligned(128))) hevc_pres;

_Static_assert(sizeof(hevc_pplane) == 16 && sizeof(hevc_pref) == 64, "hevc_pjob planes layout");
_Static_assert(sizeof(hevc_pprog) == 128, "hevc_pprog layout");
_Static_assert(sizeof(hevc_pslice) == 16 && sizeof(hevc_pinter) == 448, "hevc_pjob slice table layout");
_Static_assert(offsetof(hevc_pjob, rec_ea) == 64 && offsetof(hevc_pjob, cur) == 144 &&
               offsetof(hevc_pjob, ref) == 256 && sizeof(hevc_pjob) == 1280, "hevc_pjob layout");
_Static_assert(offsetof(hevc_pres, msg) == 256 && sizeof(hevc_pres) == 384, "hevc_pres layout");

#ifndef HEVC_SPU
/* ---- the PPU side (implemented in hevc_recon.c) ------------------------------------------------------------------ */
#include "hevc_px.h"

/* what the caller of the SPU program provides for one job (addresses as the SPE sees them; the Mac simulation's are
   host pointers): the buffers the job's tables go into, the picture's planes and the references' */
typedef struct {
	uint32_t seq, pic_seq, flags;
	uint64_t rec_ea;                         /* the job's records (pj->rec as the SPE sees it) */
	hevc_pslice *slices;                     /* room for pj->nslices entries (16-byte aligned), filled here */
	hevc_pinter *inter;                      /* room for pj->nslices entries (16-byte aligned), filled here */
	uint64_t slices_ea, inter_ea;            /* the same as the SPE sees them */
	hevc_scaling *scaling;                   /* room for the factors (16-byte aligned), filled when the SPS enables
	                                            scaling lists */
	uint64_t scaling_ea;
	uint64_t carry_ea, result_ea, cur_prog_ea;
	uint64_t (*ea)(const void *p);           /* an address as the SPE sees it (planes of cur and of the references) */
} hevc_pjob_mem;

/* the job for the whole picture of a pixel hook call (hevc_px.h): checks of the geometry the program supports, the
   slice table converted, the planes' addresses. HEVC_E_UNSUPPORTED / HEVC_E_STATE with the reason. */
int hevc_pjob_prepare(hevc_pjob *j, const hevc_pixel_job *pj, const hevc_pjob_mem *m, hevc_err *err);
/* after the SPU's answer: the result's status as the hook's return value (0, or HEVC_E_* with the text in err) */
int hevc_pjob_finish(const hevc_pres *r, const hevc_pjob *j, hevc_err *err);
#endif /* !HEVC_SPU */

#endif
