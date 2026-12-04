/* TEE HEVC SPU Test - stage 2: HEVC decoded on the SPEs - per picture the entropy side on SPE 0 (spu_entropy, as in
   stage 1), then the pixel side on SPE 1 (spu_pixel: prediction, residuals, deblocking, SAO), the PPU doing NAL units,
   headers, DPB and output order (hevc_dec). Every output picture's MD5 (cropped, as hevcdec -md5) against the
   reference.

   For every stream <name>.hevc in dir that has a reference - <name>.vt.framemd5 if there is one (the uploads put it
   there only for the streams where ffmpeg is out-voted, check_mac.mjs's rule), else <name>.framemd5 - in name order.
   Flags (files without a dot in dir): STAGE2 runs it (main.c), LIMIT<n> decodes at most n pictures of each stream (the
   pictures output so far are checked), HASHSEI also checks every decoded picture hash SEI of the encoder. Logs "PIC
   ..." per output picture, "STAGE2 <name> ..." per stream and "STAGE2 DONE ..." (the formats are in stage2.c).
   Returns RUN_OK (every picture equal), RUN_CHECKS_FAILED, RUN_INCOMPLETE or RUN_CANCELLED (log.h); the SPEs and the
   platform are stopped. */
#ifndef STAGE2_H
#define STAGE2_H

int stage2_run(const char *dir, const volatile int *cancel);

#endif
