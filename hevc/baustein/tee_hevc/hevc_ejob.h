/* TEE HEVC building block - made by hevc/baustein/make_baustein.sh from hevc/common/hevc_ejob.h; do not edit here: change the
   project's file and run the script again. */
/* TEE HEVC - the entropy side as a job: one slice segment for the SPU entropy program (hevc/ps3/spu_entropy) and its
 * result. Shared by the PPU side (hevc/ps3/source/stage1.c, the Mac simulation hevc/mac/spu_entropy_sim.c) and the
 * SPU program; also the parameter block the parser (hevc_ctu.c) runs from in both of its builds.
 *
 * Layout rules: the PPU (64-bit) and the SPU (32-bit) are both big-endian; every field here is a fixed-width integer
 * (no pointers, no size_t, explicit padding), so the layout is the same on both. Effective addresses are 64-bit
 * fields (on the Mac simulation they are host pointers).
 *
 * The protocol (thp_plat.h): the PPU writes the job's address into the SPE's inbound mailbox; the program DMAs the job
 * in, decodes slice_segment_data() of the slice segment, appends its records to the picture's record buffer (DMA,
 * 16-byte granules), writes the TMVP motion of every CTB it decoded into the current picture's colmv array, puts the
 * result block and throws THP_ANSWER(seq, status) with data1 = ticks_total. Every DMA of the job is complete before
 * the answer. The word 0 ends the program.
 *
 * (leaf 1.5.2) Entropy progress lines, so that a picture's entropy work can follow its collocated picture's while that
 * one is still being decoded (frame-parallel TMVP; the fields were padding before - a job with them 0 runs as before):
 *   - cur_prog_ea: this picture's line (hevc_eprog, one 128-byte line next to its TMVP motion). After the last CTB of a
 *     CTB row the program waits until that row's TMVP motion DMA is complete (its tags), then puts the line with
 *     rows = the CTB rows from the top whose TMVP motion is all in main memory, and waits for that put as well: a
 *     reader never sees a row in the line before its motion. The job that completes a row writes it (the slice
 *     segments of a picture run one after the other), so the line only grows - but a job that runs again (a timeout,
 *     records that did not fit) writes its rows again from its first one: the same motion, a line that may go back
 *     for a while. The PPU sets rows to 0 before the picture's first job and to HEVC_EPROG_ALL (everything passes) when
 *     the decoder stops;
 *   - col_prog_ea: the collocated picture's line while that picture's entropy work runs (0: its motion is complete).
 *     TMVP reads the collocated CTB and the 16x16 column to its right in the same CTB row (8.5.3.2.8): before the
 *     program fetches the collocated motion of CTB row y it polls the line (a 128-byte get) until rows > y; the
 *     prefetch of the next row's first CTB polls once and skips the prefetch when the row is not there yet;
 *   - prog_limit: how long one such wait may take (decrementer ticks; 0: HEVC_EPROG_LIMIT). After it the job ends
 *     with HEVC_ERES_TIMEOUT (its records, motion and boundary state count for nothing; the window keeps no state)
 *     and the PPU runs it again once the collocated picture's entropy work is done. The PPU sends a job with a line to
 *     follow only when every job of the collocated picture is sent and the one not answered yet runs (at the head of
 *     its SPE's queue): what a waiting job waits for always runs - except after that one timed out itself, which the
 *     time limit covers.
 *
 * The window boundary state: the SPU keeps only the current CTB, the left CTB's right column and line buffers of the
 * CTB row above in its local store (hevc_nb.h, window backend). What a later slice segment of the same picture needs
 * of an earlier one (only the boundary strength across the slice edge reads it: f4 flags and motion of the 4x4 blocks
 * along the edge; the line buffers are passed on whole, so that every column is right for the slice segments after)
 * travels through bnd_ea: a slice segment that does not end at the picture's last CTB stores its line buffers and
 * right column there; one that starts after another (not HEVC_EJOB_FIRST) loads them - unless its SPE ran the slice
 * segment before it (pic_seq and slice_idx tell) and still holds them. So the jobs of a picture may run on any SPE,
 * one after the other. */
#ifndef HEVC_EJOB_H
#define HEVC_EJOB_H

#include <stdint.h>

#include "hevc.h"
#include "hevc_rec.h"

#define HEVC_EJOB_MAGIC     0x48454A42u      /* "HEJB" */
#define HEVC_ERES_MAGIC     0x48455253u      /* "HERS" */
#define HEVC_EJOB_VERSION   1

/* job flags */
#define HEVC_EJOB_FIRST     1u               /* the picture's first slice segment: no boundary state to load */
#define HEVC_EJOB_NO_REC    2u               /* diagnostics: the records are made but not sent (rec_bytes still counts) */
#define HEVC_EJOB_COLD      4u               /* tests: forget the window state as a fresh SPE would (the boundary state
                                                then comes by DMA even after the slice segment before on this SPE) */

/* result status (the answer word's 8 bits) */
enum {
	HEVC_ERES_OK = 0,
	HEVC_ERES_BAD_JOB = 1,                   /* magic, version, an address or a size not as below; msg says which */
	HEVC_ERES_PARSE = 2,                     /* the slice data is not a valid slice segment: code / msg as the Mac model */
	HEVC_ERES_REC_FULL = 3,                  /* the records do not fit rec_cap */
	HEVC_ERES_BAD_ADDR = 4,                  /* the job's own address was not 16-byte aligned (no result written) */
	HEVC_ERES_TIMEOUT = 5                    /* (leaf 1.5.2) the collocated picture's line did not reach the CTB row
	                                            waited for within prog_limit (see the top) */
};

/* ---- (leaf 1.5.2) a picture's entropy progress line (see the top): one 128-byte line, put whole ------------------ */
typedef struct {
	uint32_t rows;                           /* CTB rows from the top whose TMVP motion is complete in main memory */
	uint32_t seq;                            /* the writing job's seq */
	uint32_t pad[30];
} __attribute__((aligned(128))) hevc_eprog;

#define HEVC_EPROG_ALL      0x7FFFFFFFu      /* rows of a line that lets every wait through (the decoder stops) */
#define HEVC_EPROG_LIMIT    (2u * 79800000u) /* prog_limit 0: 2 s of the PS3's decrementer (79.8 MHz) */

/* ---- the parameter block: what the entropy side needs of the SPS, the PPS and the slice segment header ----------
   Filled by hevc_eprm_fill (hevc_ctu.c) on the PPU side; read by the parser in both builds. */
typedef struct {
	uint16_t pic_w, pic_h;                   /* luma samples (pic_width / pic_height_in_luma_samples) */
	uint16_t pic_w_ctb, pic_h_ctb;           /* PicWidthInCtbsY, PicHeightInCtbsY */
	uint32_t pic_size_ctb;                   /* PicSizeInCtbsY */
	uint8_t log2_ctb, log2_min_cb, log2_min_tb, log2_max_tb;
	uint8_t max_th_depth_inter, max_th_depth_intra, amp, pcm;
	uint8_t pcm_bit_depth, pcm_bit_depth_c, log2_min_pcm, log2_max_pcm;
	uint8_t pcm_loop_filter_disabled, sign_data_hiding, transform_skip, cu_qp_delta;
	uint8_t diff_cu_qp_delta_depth, transquant_bypass, entropy_sync, log2_parallel_merge_level;
	uint8_t slice_type, slice_qp, init_type, sao_luma;   /* HEVC_SLICE_*, SliceQpY, initType (9.3.2.2) */
	uint8_t sao_chroma, max_num_merge_cand, mvd_l1_zero, tmvp;   /* tmvp: a collocated picture's motion is given */
	uint8_t num_ref_idx[2];                  /* num_ref_idx_l0 / l1_active (0 for unused lists) */
	uint16_t num_entry_points;
	uint32_t segment_addr;                   /* slice_segment_address = SliceAddrRs (independent slice segments) */
	int32_t cur_poc, col_poc;                /* PicOrderCntVal of the current and of the collocated picture */
	uint32_t pad[2];
} hevc_eprm;

/* (the entry points start on a quadword after the slice table entry) */
#define HEVC_EJOB_PAD2      (((16 - (192 + sizeof(hevc_slice_ent)) % 16) % 16) / 4 + 4)   /* (+ 4: never an empty array) */

/* ---- the job --------------------------------------------------------------------------------------------------- */
typedef struct {
	uint32_t magic, version;                 /* HEVC_EJOB_MAGIC, HEVC_EJOB_VERSION */
	uint32_t seq;                            /* the job's number: the answer word carries its low 16 bits */
	uint32_t flags;                          /* HEVC_EJOB_* */
	uint32_t slice_idx;                      /* index of the slice segment in the picture's slice table */
	uint32_t n_entry;                        /* entry points that follow (= prm.num_entry_points) */
	uint32_t pic_seq;                        /* the picture's number (the caller's; with slice_idx it tells the SPU
	                                            that its own window state is the boundary state: no load) */
	uint32_t pad0;
	uint64_t data_ea;                        /* slice_segment_data() RBSP: 16-byte aligned */
	uint32_t data_size;                      /* its bytes; reads past it give zero bits */
	uint32_t data_dma;                       /* bytes the SPU may read at data_ea (>= data_size, a multiple of 16) */
	uint64_t rec_ea;                         /* the picture's record buffer: 16-byte aligned */
	uint32_t rec_pos;                        /* where this slice segment's records start (bytes into the buffer) */
	uint32_t rec_cap;                        /* the buffer's bytes (a multiple of 16); the SPU never writes past it */
	uint64_t col_ea;                         /* the collocated picture's hevc_colmv[col_h][col_w] (prm.tmvp) */
	uint64_t cur_col_ea;                     /* the current picture's hevc_colmv[col_h][col_w]: the SPU writes the
	                                            TMVP motion of every CTB it decodes (hevc_mv_colmv_build's values) */
	uint32_t col_w, col_h;                   /* (pic_w + 15) / 16, (pic_h + 15) / 16 */
	uint64_t bnd_ea;                         /* the picture's window boundary state, HEVC_EJOB_BND_BYTES, 128-aligned */
	uint64_t result_ea;                      /* hevc_eres, 128-byte aligned */
	/* (leaf 1.5.2) the progress lines (see the top; 0: none) */
	uint64_t col_prog_ea;                    /* the collocated picture's hevc_eprog while its entropy work runs */
	uint64_t cur_prog_ea;                    /* this picture's hevc_eprog */
	uint32_t prog_limit;                     /* decrementer ticks a wait on col_prog_ea may take (0: HEVC_EPROG_LIMIT) */
	uint32_t pad1;
	hevc_eprm prm;                           /* at byte 128, 64 bytes */
	hevc_slice_ent se;                       /* at byte 192: the slice table entry of this slice segment */
	uint32_t pad2[HEVC_EJOB_PAD2];
	uint32_t entry[HEVC_MAX_ENTRY];          /* entry_point offsets of the substreams 1 .. n_entry (sh->entry_point) */
} __attribute__((aligned(128))) hevc_ejob;

/* the bytes of the job the SPU fetches (the entry points it needs, whole quadwords) */
#define HEVC_EJOB_HEAD      offsetof(hevc_ejob, entry)
static inline __attribute__((unused)) uint32_t hevc_ejob_dma_bytes(uint32_t n_entry)
{
	return (uint32_t)((HEVC_EJOB_HEAD + 4 * n_entry + 15) & ~(size_t)15);
}

/* ---- the result -------------------------------------------------------------------------------------------------- */
typedef struct {
	uint32_t magic, seq, status;             /* HEVC_ERES_MAGIC, the job's seq, HEVC_ERES_* */
	int32_t code;                            /* HEVC_E_* of the first error (0: none) */
	uint32_t num_ctb;                        /* CTBs of the slice segment (hevc_slice_ent.num_ctb) */
	uint32_t rec_bytes;                      /* record bytes appended at rec_pos */
	uint32_t ctus, cus, tus, coded_sb;       /* statistics as hevc_ectx's */
	uint32_t bins_ctx, bins_bypass, bins_term;
	uint32_t ctu_rec_max;                    /* the largest CTU record of the slice segment */
	/* SPU decrementer ticks (the timebase: 79.8 MHz on the PS3) */
	uint32_t ticks_total;                    /* from taking the job's address out of the mailbox to the result's DMA:
	                                            everything the SPU does for the job, DMA waits included */
	uint32_t ticks_wait_data;                /* waiting for slice data DMA */
	uint32_t ticks_wait_rec;                 /* waiting for record DMA */
	uint32_t ticks_wait_col;                 /* waiting for TMVP motion DMA (in and out) */
	uint32_t ticks_wait_bnd;                 /* loading / storing the boundary state */
	uint32_t ticks_idle;                     /* waiting for this job after answering the one before */
	uint32_t ticks_answer;                   /* the answer of the job before (result DMA and event) */
	uint32_t jobs;                           /* jobs taken since the program started, this one included */
	uint32_t stack_low;                      /* the lowest local store address the stack has reached so far */
	uint32_t ls_end;                         /* the end of the program's static data (_end) */
	/* (leaf 1.5.2) */
	uint32_t ticks_wait_prog;                /* waiting for the collocated picture's rows (its line; also in
	                                            ticks_wait_col) */
	uint32_t prog_polls;                     /* gets of the collocated picture's line */
	uint32_t prog_puts;                      /* lines put (CTB rows completed) */
	uint32_t pad[5];
	char msg[192];                           /* at byte 128: the first error's text (hevc_err.msg, shortened) */
} __attribute__((aligned(128))) hevc_eres;

/* ---- the window boundary state in main memory (see the top) ------------------------------------------------------
   line: the bottom 4x4 row of the CTB row above for every 4x4 column (motion, then f4 flags), right: the last
   decoded CTB's right 4x4 column. Sizes for the largest picture (HEVC_MAX_W) and CTB (64). */
#define HEVC_EJOB_LINE_N    (HEVC_MAX_W / 4 + 32)               /* entries of the line buffers (hevc_nb.h) */
#define HEVC_EJOB_BND_LMVF  0                                    /* hevc_mvf[HEVC_EJOB_LINE_N] */
#define HEVC_EJOB_BND_LF4   (HEVC_EJOB_BND_LMVF + 16 * HEVC_EJOB_LINE_N)   /* uint8_t[HEVC_EJOB_LINE_N] */
#define HEVC_EJOB_BND_RMVF  (HEVC_EJOB_BND_LF4 + HEVC_EJOB_LINE_N)     /* hevc_mvf[16] */
#define HEVC_EJOB_BND_RF4   (HEVC_EJOB_BND_RMVF + 16 * 16)              /* uint8_t[16] */
#define HEVC_EJOB_BND_BYTES ((HEVC_EJOB_BND_RF4 + 16 + 127) & ~127)

/* the largest CTU record of a CTB of size 1 << log2_ctb: every 8x8 coding unit with four 4x4 TUs whose coefficients
   are all nonzero (241 bytes per 8x8, hevc_rec.h; 256 counted), the CTU header and the BS map */
#define HEVC_CTU_REC_MAX(log2_ctb) (HEVC_REC_CTU_HDR + (1 << (2 * (log2_ctb) - 5)) / 2 + (1 << (2 * (log2_ctb) - 6)) * 256)

_Static_assert(sizeof(hevc_eprm) == 64, "hevc_eprm layout");
_Static_assert(offsetof(hevc_ejob, prm) == 128 && offsetof(hevc_ejob, se) == 192, "hevc_ejob layout");
_Static_assert(offsetof(hevc_ejob, col_prog_ea) == 104 && offsetof(hevc_ejob, prog_limit) == 120,
               "hevc_ejob progress lines: where pad1[6] was");
_Static_assert(offsetof(hevc_eres, msg) == 128 && offsetof(hevc_eres, ticks_wait_prog) == 96, "hevc_eres layout");
_Static_assert(sizeof(hevc_eprog) == 128, "hevc_eprog: one 128-byte line");
_Static_assert(sizeof(hevc_mvf) == 16 && sizeof(hevc_colmv) == 16, "16-byte motion entries");
_Static_assert(sizeof(hevc_ejob) % 128 == 0 && HEVC_EJOB_HEAD % 16 == 0, "hevc_ejob layout");
_Static_assert(sizeof(hevc_eres) == 384, "hevc_eres layout");
_Static_assert(HEVC_EJOB_LINE_N % 16 == 0, "line buffers of whole quadwords");

#ifndef HEVC_SPU
/* ---- the PPU side --------------------------------------------------------------------------------------------- */
#include "hevc_dec.h"

/* the parameter block of a slice segment (the checks of hevc_parse_slice_data first: HEVC_E_UNSUPPORTED for tiles,
   dependent slice segments, other than 8-bit 4:2:0; HEVC_E_BITSTREAM / HEVC_E_STATE for a header out of range) */
int hevc_eprm_fill(hevc_eprm *p, const hevc_sps *sps, const hevc_pps *pps, const hevc_slice_hdr *sh,
                   const hevc_slice_ent *se, int cur_poc, const hevc_pic *col_pic, size_t data_size, hevc_err *err);

/* what the caller of the SPU program provides for one job (addresses as the SPE sees them) */
typedef struct {
	uint32_t seq;
	uint32_t pic_seq;                        /* a number of the picture, the same for its slice segments */
	uint64_t data_ea;                        /* the slice data (copied there by the caller), 16-byte aligned */
	uint32_t data_dma;                       /* readable bytes at data_ea (multiple of 16, >= the slice data size) */
	uint64_t rec_ea;                         /* the picture's record buffer (job->rec->buf as the SPE sees it) */
	uint64_t col_ea, cur_col_ea;             /* job->col_pic->col, job->cur->col as the SPE sees them */
	uint64_t bnd_ea, result_ea;
	uint32_t flags;                          /* extra HEVC_EJOB_* (FIRST is set from the slice index) */
} hevc_ejob_mem;

/* the job for one slice segment of the entropy hook (hevc_dec.h) */
int hevc_ejob_prepare(hevc_ejob *j, const hevc_entropy_job *ej, const hevc_ejob_mem *m, hevc_err *err);
/* after the SPU's answer: the result into the hook's outputs (slices[].num_ctb, rec->pos, the error) */
int hevc_ejob_finish(const hevc_eres *r, const hevc_ejob *j, const hevc_entropy_job *ej, hevc_err *err);

/* ---- decoder hooks for the entropy side's tests (implemented in hevc_dec.c; set right after hevc_dec_open) -------
   (plan revision 3 additions; candidates for hevc_dpb.h) */
typedef struct {
	uint32_t decode_index;                   /* decoding order number */
	int poc;
	int nal_type;
	unsigned slice_types;                    /* bit 0: a B slice, bit 1: P, bit 2: I */
	int nslices;
	const hevc_slice_ent *slices;
	const uint8_t *rec;                      /* the picture's records */
	size_t rec_size;
	const hevc_pic *pic;                     /* the picture: col / col_w its TMVP motion, (h + 15) / 16 rows */
	uint64_t bins_ctx, bins_bypass, bins_term;   /* this CPU's entropy side (0 when the entropy hook ran it) */
} hevc_pic_info;
typedef void (*hevc_pic_done_fn)(void *user, const hevc_pic_info *pi);
/* fn runs for every decoded picture (not in headers-only mode) once its records and TMVP motion are complete,
   before its reconstruction */
void hevc_dec_set_pic_done(hevc_dec *d, hevc_pic_done_fn fn, void *user);
/* the record buffer of a picture holds at most max_bytes (0: the default, 6 bytes per luma sample); a picture with
   more records fails with HEVC_E_MEMORY. Takes effect with the next coded video sequence. */
void hevc_dec_set_rec_limit(hevc_dec *d, size_t max_bytes);

/* FNV-1a 64 of a picture's records (the .rhash files) */
static inline __attribute__((unused)) uint64_t hevc_fnv1a64(const uint8_t *p, size_t n)
{
	uint64_t h = 0xcbf29ce484222325ull;

	for (size_t i = 0; i < n; i++) {
		h ^= p[i];
		h *= 0x100000001b3ull;
	}
	return h;
}
#endif /* !HEVC_SPU */

#endif
