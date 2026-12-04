/* TEE HEVC building block - made by hevc/baustein/make_baustein.sh from hevc/common/hevc_recon.h; do not edit here: change the
   project's file and run the script again. */
/* TEE HEVC - pixel side: the record stream of a picture -> prediction + residual (before the loop filters), and
 * the per-picture side information the loop filters need. Owner: leaf "recon" (intra prediction 8.4.4.2, scaling
 * and transformation 8.6.2 - 8.6.4, PCM, transquant bypass). Calls hevc_inter.h for inter prediction units. */
#ifndef HEVC_RECON_H
#define HEVC_RECON_H

#include "hevc.h"
#include "hevc_avail.h"

typedef struct {
	const hevc_sps *sps;
	const hevc_pps *pps;
	const hevc_avail *avail;
	const hevc_slice_ent *slices;            /* the picture's slice table */
	int nslices;
	hevc_pic *const *dpb;                    /* [HEVC_MAX_DPB] decoded pictures by slot (final samples) */
	hevc_pic *cur;                           /* receives the samples before deblocking (every sample written) */
	hevc_filter_info *fi;                    /* receives bs_v, bs_h, qp4, nofilt4, ctb_slice and sao of the picture */
} hevc_recon_ctx;

/* Reconstruct a whole picture from its records (rec, size: exactly pic_size_ctb CTU records). Strict: the records
   must cover every CTB once and every coding unit of a CTB exactly (HEVC_E_STATE otherwise). Intra prediction uses
   the z-scan availability (hevc_avail_zs, with the slices' SliceAddrRs from the CTU records) and
   constrained_intra_pred. */
int hevc_recon_picture(const hevc_recon_ctx *rc, const uint8_t *rec, size_t size, hevc_err *err);

#endif
