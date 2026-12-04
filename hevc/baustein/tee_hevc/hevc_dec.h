/* TEE HEVC building block - made by hevc/baustein/make_baustein.sh from hevc/common/hevc_dec.h; do not edit here: change the
   project's file and run the script again. */
/* TEE HEVC - the whole decoder on one CPU (Mac reference model; the PPU side of the PS3 block follows its logic).
 * Owner: leaf "ppu" (NAL units, parameter sets, slice headers, POC, RPS, reference lists, DPB, output order,
 * decoded picture hash SEI). It runs, per picture: hevc_parse_slice_data for each slice segment ->
 * hevc_mv_colmv_build -> hevc_recon_picture -> hevc_deblock -> hevc_sao -> DPB.
 *
 * (leaf 1.5.1) Pictures in flight (hevc_dec_set_async, at the end): the entropy and pixel hooks queue their work and
 * return, the picture buffers come from the caller, and a picture goes out only once the caller reports it complete.
 * Without hevc_dec_set_async the decoder works as before (synchronous hooks, buffers of its own). */
#ifndef HEVC_DEC_H
#define HEVC_DEC_H

#include "hevc.h"
#include "hevc_rec.h"

typedef struct hevc_dec hevc_dec;

/* a picture in output order, cropped to the conformance window */
typedef struct {
	const uint8_t *plane[3];
	int stride[3];
	int w, h;                                /* cropped luma size; chroma (w + 1) / 2 x (h + 1) / 2 */
	int poc;
	int index;                               /* output counter from 0 */
	/* (leaf 1.5.1) */
	void *handle;                            /* with hevc_dec_set_async: the caller's handle of the picture's buffer
	                                            (NULL otherwise) */
	uint32_t decode_index;                   /* decoding order number of the picture */
} hevc_out_pic;
typedef void (*hevc_out_fn)(void *user, const hevc_out_pic *pic);

/* (plan revision 3) the entropy side done elsewhere, e.g. by the SPU program on the PS3: when opts.entropy_slice is
   set, hevc_dec calls it for each slice segment instead of hevc_parse_slice_data, and does not call
   hevc_mv_colmv_build: the callee writes the picture's TMVP motion itself into job->cur->col (every block of the
   CTBs it decoded, as hevc_mv_colmv_build would). The job has what hevc_parse_slice_data gets. */
typedef struct {
	const hevc_sps *sps;
	const hevc_pps *pps;
	const hevc_slice_hdr *sh;
	int slice_idx;
	hevc_slice_ent *slices;                  /* the picture's slice table: entry slice_idx is filled; the callee sets
	                                            its num_ctb */
	const uint8_t *data;                     /* slice_segment_data() RBSP (from sh->data_offset on) */
	size_t size;
	int cur_poc;
	const hevc_pic *col_pic;                 /* collocated picture with its col[] motion, NULL when TMVP is off */
	hevc_pic *cur;                           /* the picture being decoded: its col[] receives the TMVP motion */
	hevc_recw *rec;                          /* the picture's records: append this slice segment's */
	/* (leaf 1.5.1) with hevc_dec_set_async: the job is queued, not done, when the hook returns - everything it points
	   to (sh, slices, data, the parameter sets) is valid during the call only, so the callee copies what it needs;
	   rec is NULL (the records belong to the caller) and slices[slice_idx].num_ctb is not set by the callee (the
	   caller checks each slice segment's CTB count against the next one's address when its job is done) */
	void *cur_handle;                        /* the caller's handles of cur and col_pic (NULL without async) */
	void *col_handle;
	uint32_t decode_index;                   /* decoding order number of the picture */
	int nal_type;
} hevc_entropy_job;
typedef int (*hevc_entropy_fn)(void *user, const hevc_entropy_job *job, hevc_err *err);

typedef struct {
	hevc_entropy_fn entropy_slice;           /* NULL: hevc_parse_slice_data on this CPU */
	void *entropy_user;
	const char *record_dir;                  /* when set: write each picture's records to <dir>/rec_<decode#>.bin */
	int check_hash;                          /* check the decoded picture hash SEI (MD5 / CRC / checksum) */
	int headers_only;                        /* parse NAL units, parameter sets and slice headers only */
	int parse_only;                          /* run the entropy side but no reconstruction / loop filters / hash check */
	int verbose;                             /* per picture one line on stderr: decode#, POC, type, refs, bins */
} hevc_dec_opts;

hevc_dec *hevc_dec_open(const hevc_dec_opts *opts, hevc_out_fn out, void *user, hevc_err *err);
/* one NAL unit without its start code (emulation prevention bytes still inside) */
int hevc_dec_nal(hevc_dec *d, const uint8_t *nal, size_t size);
/* end of stream: decode what is pending and output every remaining picture */
int hevc_dec_flush(hevc_dec *d);
void hevc_dec_close(hevc_dec *d);
const hevc_err *hevc_dec_error(const hevc_dec *d);

/* statistics for the tests */
typedef struct {
	uint32_t pictures_decoded, pictures_output;
	uint32_t hash_checked, hash_mismatch;    /* pictures whose picture hash SEI was compared, and differed */
	uint64_t bins_ctx, bins_bypass, bins_term;
	uint64_t record_bytes;
	/* (leaf 1.5.1) */
	uint32_t pictures_skipped;               /* pictures before the first IRAP picture and RASL pictures of an IRAP
	                                            picture with NoRaslOutputFlag 1: neither decoded nor output */
	uint32_t pictures_discarded;             /* removed without output (NoOutputOfPriorPicsFlag) */
} hevc_dec_stats;
void hevc_dec_get_stats(const hevc_dec *d, hevc_dec_stats *st);

/* ---- (leaf 1.5.1) pictures in flight --------------------------------------------------------------------------------
   hevc_dec_set_async, right after hevc_dec_open, with opts.entropy_slice set and a pixel hook (hevc_dec_set_pixel,
   hevc_px.h): both hooks may queue their work and return before it is done. The decoder's NAL unit, header, POC, RPS,
   reference list and DPB work then runs ahead of the pictures' entropy and pixel work:
     - the picture buffers come from the caller (pic_get: planes as hevc_px.h lays them out, the TMVP motion), each
       with a handle; the decoder holds a buffer while a DPB slot has its picture, while the picture waits for output
       and until the caller reports it complete (hevc_dec_pic_done) - then pic_put. The caller keeps its own counts for
       its jobs (a picture's buffer, its references', its collocated picture's) and for the app, so that a buffer is
       reused only when nobody needs it;
     - the hooks get the caller's handles (hevc_entropy_job.cur_handle / col_handle, hevc_pixel_job.cur_handle /
       dpb_handle[]); the entropy hook's rec is NULL and the pixel hook's rec / rec_size are NULL / 0: the records are
       the caller's;
     - output (hevc_out_fn, hevc_out_pic.handle set) only of complete pictures, in output order (C.5.2: a picture
       "bumped" before it is complete waits, and so do the pictures after it);
     - with opts.check_hash the decoded picture hash SEI of a picture (its suffix SEI) is checked when it is complete;
     - per-picture errors: the caller reports a failed picture with hevc_dec_pic_done(status < 0): the decoder stops
       with that error, the picture named ("picture POC <poc> (decode <n>): <text>");
     - the unavailable pictures of 8.3.3 (generated for a CRA / BLA picture with NoRaslOutputFlag 1) get a buffer of
       pic_get(grey = 1); the caller may give them none (plane[0] NULL) - they are only referenced by the RASL pictures
       the decoder skips, and a picture of the stream that refers to one anyway stops the decoder with
       HEVC_E_BITSTREAM, never garbage;
     - record_dir, the record writer, the picture-done hook and the parse / headers modes are not available with it. */
typedef struct {
	/* a buffer for a new picture of w x h luma samples (decoding order number, POC): pic->plane[], stride[] as
	   hevc_px.h lays them out (128-byte aligned planes, hevc_px_stride strides), pic->col (the TMVP motion,
	   (w + 15) / 16 x (h + 15) / 16 entries, 128-byte aligned) and col_w; *handle the caller's. grey: an unavailable
	   picture (8.3.3): samples 1 << (BitDepth - 1), motion all intra - or no planes (plane[0] NULL, col NULL).
	   0, or a negative HEVC_E_* (the decoder stops with it: the caller makes sure beforehand that a buffer is free) */
	int (*pic_get)(void *user, int w, int h, int grey, uint32_t decode_index, int poc, hevc_pic *pic, void **handle);
	/* the decoder holds the buffer no longer */
	void (*pic_put)(void *user, void *handle);
} hevc_dec_pool;
void hevc_dec_set_async(hevc_dec *d, const hevc_dec_pool *pool, void *user);
/* the caller's work on picture handle is done: status 0, or a negative HEVC_E_* with msg (the decoder stops with it).
   The picture hash is checked (opts.check_hash), then the pictures whose turn for output has come and that are
   complete go to the output function. Returns 0 or the decoder's error code. */
int hevc_dec_pic_done(hevc_dec *d, void *handle, int status, const char *msg);
/* pictures the decoder holds that are not complete yet, and pictures waiting for output (complete or not) */
void hevc_dec_pending(const hevc_dec *d, int *incomplete, int *waiting_output);
/* a seek (with or without async): the picture being parsed, every picture in the DPB and every one waiting for output
   are dropped without output (their buffers given back); the next picture to decode is an IRAP picture (pictures
   before it skipped, the RASL pictures of a CRA picture then skipped as well); the parameter sets stay. With async only
   while no queued or running job of the caller uses the decoder's pictures. Clears no error. */
void hevc_dec_reset(hevc_dec *d);
/* the RBSP buffers for NAL units of up to max_nal bytes, allocated now (not when the first large NAL unit comes);
   0 or HEVC_E_MEMORY */
int hevc_dec_reserve(hevc_dec *d, size_t max_nal);

/* ---- (leaf 1.5.2) for a caller that must know what the next picture needs before it hands it over ------------------
   (tee_hevc: picture buffers laid out for the stream's size; the hooks of the next picture must find a buffer) */
typedef struct {
	int w, h;                                /* its size (pic_width / pic_height_in_luma_samples) */
	int dpb;                                 /* sps_max_dec_pic_buffering of its SPS */
	int new_cvs;                             /* an IRAP picture with NoRaslOutputFlag 1 that is not the first picture:
	                                            C.5.2.2 empties the DPB before its buffer is taken */
	int no_output_of_prior;                  /* ... without output (NoOutputOfPriorPicsFlag: 1 for a CRA picture, else
	                                            no_output_of_prior_pics_flag) */
} hevc_next_pic;
/* nal - a VCL NAL unit not yet given to hevc_dec_nal - begins a picture: 1 with what that picture needs (the SPS its
   PPS names when it begins a coded video sequence, else the active SPS), 0 when it begins none (not a picture's first
   slice segment, another layer, another NAL unit type) or its parameter sets are not there or refused (hevc_dec_nal
   then skips the picture or stops with the reason). Changes nothing. */
int hevc_dec_peek_picture(const hevc_dec *d, const uint8_t *nal, size_t size, hevc_next_pic *np);
/* async: 1 when the decoder holds the picture of handle for output (marked "needed for output" in the DPB, or bumped
   and waiting until it is complete), else 0 */
int hevc_dec_holds_for_output(const hevc_dec *d, const void *handle);
/* the picture being parsed is complete - the caller knows that its last NAL unit was given: the next NAL unit begins
   a picture or an access unit, or a sample (an access unit of MP4 / MKV) ended. Its end now (with async its pixel
   hook, marking, bumping), as hevc_dec_nal would do at the next NAL unit. 0 or the decoder's error. */
int hevc_dec_end_picture(hevc_dec *d);

#endif
