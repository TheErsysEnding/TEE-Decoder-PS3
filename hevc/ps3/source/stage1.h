/* TEE HEVC SPU Test - stage 1: the entropy side of HEVC on ONE SPE (spu_entropy), measured per picture.

   For every stream <name>.hevc in dir that has its <name>.rhash (the Mac's record hashes, hevc/tools/make_rhash.mjs),
   in name order: the PPU side of hevc/common (hevc_dec, parse only) reads the stream piece by piece and hands every
   slice segment as a job to the SPE (hevc_ejob.h); per picture the FNV-1a 64 of the records the SPE wrote is compared
   with the Mac's. Flags (files without a dot in dir): STAGE1 runs it (main.c), LIMIT<n> decodes at most n pictures of
   each stream. Logs "PIC ..." per picture, "STAGE1 <name> ..." per stream and "STAGE1 DONE ..." (the formats are in
   stage1.c). Returns RUN_OK (every picture equal), RUN_CHECKS_FAILED, RUN_INCOMPLETE or RUN_CANCELLED (log.h); the
   SPE and the platform are stopped. */
#ifndef STAGE1_H
#define STAGE1_H

int stage1_run(const char *dir, const volatile int *cancel);

#endif
