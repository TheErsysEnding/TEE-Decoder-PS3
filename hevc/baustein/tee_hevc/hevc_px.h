/* TEE HEVC building block - made by hevc/baustein/make_baustein.sh from hevc/common/hevc_px.h; do not edit here: change the
   project's file and run the script again. */
/* TEE HEVC - the pixel side's interface beyond hevc_recon.h / hevc_filter.h (owner: leaf 1.4.1; leaf 1.5.1: the async
 * fields and the CTB row index).
 *
 * The pixel hook: the pixel side done elsewhere - the SPU pixel program on the PS3 (hevc/ps3/source/stage2.c), its
 * Mac simulation (hevc/mac/spu_pixel_sim.c). When it is set (hevc_dec_set_pixel, right after hevc_dec_open), hevc_dec
 * calls it once per decoded picture instead of hevc_recon_picture, hevc_deblock and hevc_sao, after the entropy side
 * of every slice segment and before the decoded picture hash check, the marking and the output: the callee writes the
 * picture's final samples (after deblocking and SAO) into job->cur's planes. hevc_dec then keeps no pixel-side
 * buffers of its own (no picture before the loop filters, no filter maps).
 *
 * (leaf 1.5.1) With hevc_dec_set_async (hevc_dec.h) the hook is called when the picture's last slice segment has been
 * handed to the entropy hook - its records are not there yet (rec NULL, rec_size 0): the callee queues the picture's
 * pixel work behind its entropy work and returns; everything the job points to is valid during the call only.
 *
 * The decoder's pictures (every mode): each plane 128-byte aligned, the row stride a multiple of 128 bytes and at
 * least the plane's width rounded up to 16 (a power of two gets 128 more: rows far apart), so that an SPU can read
 * and write them by DMA in whole quadwords (hevc_pjob.h). */
#ifndef HEVC_PX_H
#define HEVC_PX_H

#include <stddef.h>
#include <stdint.h>

#include "hevc.h"

/* one picture for the pixel side */
typedef struct {
	const hevc_sps *sps;
	const hevc_pps *pps;
	const hevc_slice_ent *slices;            /* the picture's slice table */
	int nslices;
	hevc_pic *const *dpb;                    /* [HEVC_MAX_DPB] by DPB slot: the decoded pictures (final samples) the
	                                            picture may refer to, NULL elsewhere */
	hevc_pic *cur;                           /* receives every sample of the decoded picture */
	const uint8_t *rec;                      /* its records (hevc_rec.h): pic_size_ctb CTU records */
	size_t rec_size;
	uint32_t decode_index;                   /* decoding order number */
	int poc;
	/* (leaf 1.5.1) with hevc_dec_set_async: the caller's handles of cur and of the pictures in dpb[] (NULL where dpb[]
	   is NULL); NULL without async */
	void *cur_handle;
	void *const *dpb_handle;
} hevc_pixel_job;

/* 0, or a negative HEVC_E_* (the decoder stops with it; err has the text) */
typedef int (*hevc_pixel_fn)(void *user, const hevc_pixel_job *job, hevc_err *err);

/* the row stride of a plane of width w as the decoder lays its pictures out */
static inline __attribute__((unused)) int hevc_px_stride(int w)
{
	int s = (w + 127) & ~127;

	if ((s & (s - 1)) == 0)
		s += 128;                            /* a power of two: XDR banks */
	return s;
}

/* (leaf 1.5.1) the bytes of a picture buffer as the decoder lays it out: Y, Cb, Cr one after the other (each
   128-byte aligned: the strides are multiples of 128) */
static inline __attribute__((unused)) size_t hevc_px_pic_bytes(int w, int h)
{
	return (size_t)hevc_px_stride(w) * (size_t)h + 2 * (size_t)hevc_px_stride(w / 2) * (size_t)(h / 2);
}

/* (leaf 1.5.1) the CTB rows of a picture's records (hevc_rec.h): off[r] = the byte where the CTU record of the first
   CTB of row r starts, r = 0 .. pic_h_ctb - 1, and off[pic_h_ctb] = size (the end), for pixel jobs of CTB-row bands
   (hevc_pjob.h: rec_off / rec_size). The walk reads the CTU, CU and TU headers and the sub-block masks, never the
   coefficients' values. 0, or HEVC_E_STATE when the records are not those of a picture with this geometry. */
int hevc_rec_row_offsets(const uint8_t *rec, size_t size, int log2_ctb, int pic_w_ctb, int pic_h_ctb, uint32_t *off,
                         hevc_err *err);

#ifndef HEVC_SPU
#include "hevc_dec.h"

/* the pixel hook (NULL: the Mac model's pixel side on this CPU) */
void hevc_dec_set_pixel(hevc_dec *d, hevc_pixel_fn fn, void *user);
#endif

#endif
