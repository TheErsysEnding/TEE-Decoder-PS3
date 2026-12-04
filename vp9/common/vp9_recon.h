/* TEE VP9 SPU Test: the pixel stage on the Mac (the reference) - from the parse stage's records to a decoded
   frame: intra and inter prediction, inverse transforms, loop filter. libvpx's rounding exactly (vp9_refdsp.c). */
#ifndef VP9_RECON_H
#define VP9_RECON_H

#include "vp9_dec.h"
#include "vp9_refdsp.h"

#define VP9_PAD 64                          /* pixels around every plane; planes are sized to whole superblocks */

typedef struct {
	uint8_t *mem;
	uint8_t *y, *u, *v;                     /* the frame's top-left sample */
	int stride_y, stride_c;
	int width, height;                      /* the decoded (crop) size */
	int refs;                               /* holders: reference slots, the output */
} vp9_frame;

typedef struct {
	vp9_frame frames[VP9_FRAMES];
	int slot[NUM_REF_FRAMES];               /* reference slot -> frame, -1 empty */
	vp9_lf_common lf;
	vp9_mi *mi;                             /* the frame's mode info, rebuilt from the records */
	vp9_mi **grid;
	int mi_alloc, lf_ready;
} vp9_recon;

void vp9_recon_init(vp9_recon *rc);
void vp9_recon_free(vp9_recon *rc);
/* the frame of these records (the parser's header h): returns the frame index, -1 on an error */
int  vp9_recon_frame(vp9_recon *rc, const vp9_header *h, const uint8_t *records, long bytes, char *err, int errlen);
/* after vp9_recon_frame / show_existing_frame: the slots refresh_frame_flags names now hold frame `f` */
void vp9_recon_refresh(vp9_recon *rc, const vp9_header *h, int f);

#endif
