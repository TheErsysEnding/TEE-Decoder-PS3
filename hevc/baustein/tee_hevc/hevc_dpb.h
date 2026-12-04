/* TEE HEVC building block - made by hevc/baustein/make_baustein.sh from hevc/common/hevc_dpb.h; do not edit here: change the
   project's file and run the script again. */
/* TEE HEVC - PPU side: the decoded picture buffer. Decoding process for the reference picture set and reference
 * marking (8.3.2), generation of unavailable reference pictures (8.3.3), reference picture lists (8.3.4), and the
 * output order DPB of C.5.2 (output and removal before decoding C.5.2.2, marking and additional bumping after
 * decoding C.5.2.3, the bumping process C.5.2.4). The picture samples are the decoder's (hevc_dec.c); this module
 * keeps the marking, POCs and the output state of every picture storage buffer.
 *
 * Also declared here: the hooks of the PPU decoder beyond hevc_dec.h (trace, log and record sinks), so that
 * hevc/common has no file I/O of its own. */
#ifndef HEVC_DPB_H
#define HEVC_DPB_H

#include "hevc.h"
#include "hevc_bits.h"
#include "hevc_dec.h"

enum { HEVC_REF_UNUSED = 0, HEVC_REF_SHORT = 1, HEVC_REF_LONG = 2 };

typedef struct {
	int used;                                /* the picture storage buffer holds a picture */
	int poc;                                 /* PicOrderCntVal */
	int ref;                                 /* HEVC_REF_*: "used for short-term / long-term reference" */
	int output;                              /* "needed for output" */
	uint32_t latency;                        /* PicLatencyCount (C.5.2.3) */
	uint32_t cvs;                            /* coded video sequence counter of the picture */
	int generated;                           /* made by the decoding process for unavailable pictures (8.3.3) */
	int decoding;                            /* the current picture, not completely decoded yet */
	uint32_t decode_index;                   /* decoding order number (decoded pictures) */
	int nal_type;
	int crop[4];                             /* conformance window of its SPS in luma samples: left, right, top,
	                                            bottom */
	hevc_pic pic;                            /* samples and TMVP motion (owned by the decoder) */
} hevc_dpb_pic;

/* output (discard 0) or removal without output (discard 1, NoOutputOfPriorPicsFlag) of a picture */
typedef void (*hevc_dpb_out_fn)(void *user, hevc_dpb_pic *p, int discard);

typedef struct {
	hevc_dpb_pic pic[HEVC_MAX_DPB];
	/* the active SPS's values for HighestTid = sps_max_sub_layers_minus1 */
	int max_num_reorder;                     /* sps_max_num_reorder_pics */
	int max_latency;                         /* SpsMaxLatencyPictures, 0: no limit */
	int max_dec;                             /* sps_max_dec_pic_buffering_minus1 + 1 */
	hevc_dpb_out_fn out;
	void *user;
} hevc_dpb;

void hevc_dpb_init(hevc_dpb *d, hevc_dpb_out_fn out, void *user);
void hevc_dpb_set_sps(hevc_dpb *d, const hevc_sps *sps);
int hevc_dpb_count(const hevc_dpb *d);       /* pictures in the DPB */

/* the five lists of the RPS of the current picture (8.3.2): POCs and DPB slots (-1: "no reference picture") */
enum { HEVC_RPS_ST_CURR_BEFORE, HEVC_RPS_ST_CURR_AFTER, HEVC_RPS_ST_FOLL, HEVC_RPS_LT_CURR, HEVC_RPS_LT_FOLL };
typedef struct {
	int n[5];
	int poc[5][HEVC_MAX_REFS];               /* PocStCurrBefore .. PocLtFoll */
	uint8_t msb[5][HEVC_MAX_REFS];           /* LT lists: CurrDeltaPocMsbPresentFlag / FollDeltaPocMsbPresentFlag */
	int8_t slot[5][HEVC_MAX_REFS];
} hevc_rps;

/* 8.3.2 for the current picture (POC poc, slice header of its first slice segment): derives the RPS, marks the
   reference pictures (all unused first when irap_no_rasl: an IRAP picture with NoRaslOutputFlag 1). Entries of the
   Curr lists must be available (HEVC_E_BITSTREAM otherwise); missing Foll entries stay -1. */
int hevc_dpb_rps(hevc_dpb *d, const hevc_slice_hdr *sh, int poc, int irap_no_rasl, int log2_max_poc_lsb,
                 hevc_rps *rps, hevc_err *err);

/* C.5.2.2 after the RPS of the current picture: new_cvs_not_first = an IRAP picture with NoRaslOutputFlag 1 that is
   not picture 0, then no_output_of_prior = NoOutputOfPriorPicsFlag. */
void hevc_dpb_before_decode(hevc_dpb *d, int new_cvs_not_first, int no_output_of_prior);

/* an empty picture storage buffer for a new picture, -1 when the DPB is full */
int hevc_dpb_free_slot(const hevc_dpb *d);

/* 8.3.3.1: the missing entries of RefPicSetStFoll / RefPicSetLtFoll become generated pictures (PicOutputFlag 0);
   their buffers are taken with hevc_dpb_free_slot and reported in new_slots[*n_new] for the caller to fill (sample
   value 1 << (BitDepth - 1), intra). HEVC_E_BITSTREAM when the DPB has no room. */
int hevc_dpb_generate(hevc_dpb *d, hevc_rps *rps, int log2_max_poc_lsb, uint32_t cvs, int new_slots[],
                      int *n_new, hevc_err *err);

/* C.5.2.3: the current picture (slot) is decoded: PicLatencyCount, "needed for output" (output_flag =
   PicOutputFlag), "used for short-term reference", additional bumping */
void hevc_dpb_after_decode(hevc_dpb *d, int slot, int output_flag);

/* the end of the bitstream: every picture still needed for output is output in POC order, the DPB is emptied */
void hevc_dpb_flush(hevc_dpb *d);

/* 8.3.4 for one P or B slice: RefPicList0 / RefPicList1 (with ref_pic_lists_modification) into the slice table
   entry: num_ref, ref_slot, ref_poc, ref_lt */
int hevc_dpb_ref_lists(const hevc_dpb *d, const hevc_rps *rps, const hevc_slice_hdr *sh, int num_pic_total_curr,
                       hevc_slice_ent *se, hevc_err *err);

/* ---- decoder hooks beyond hevc_dec.h (set right after hevc_dec_open) ------------------------------------------- */
/* the header dump: every syntax element of the SPS, PPS and slice segment headers as it is read */
void hevc_dec_set_trace(hevc_dec *d, const hevc_trace *trace);
/* the verbose lines (opts.verbose): one text line per call, without the newline */
void hevc_dec_set_log(hevc_dec *d, void (*log)(void *user, const char *line), void *user);
/* the writer of the record files (opts.record_dir): rec_<decode_index>.bin in dir; returns 0 or a negative
   HEVC_E_* (the decoder stops with it) */
typedef int (*hevc_rec_writer)(void *user, const char *dir, uint32_t decode_index, const uint8_t *rec, size_t size);
void hevc_dec_set_rec_writer(hevc_dec *d, hevc_rec_writer w, void *user);

#endif
