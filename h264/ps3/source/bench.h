/* TEE Decoder: the CABAC benchmark (PS3 only). Every picture of a stream goes to three CABAC SPEs at once:
   the frozen parser of 1.0.2 (v0), the tuned one (the decoder's) and the tuned one with profile timers.
   Their outputs must be byte-identical (and v0's equal to TEE CABAC SPU Test's Mac reference, when a .cref
   is given); the log gets the SPU time per picture of each, by picture type, and the profile. */
#ifndef BENCH_H
#define BENCH_H

#include <stddef.h>
#include <stdint.h>

typedef struct {
	int pictures, differ, ref_checked, ref_differ, failed;
	double ms[3], ms_type[3][3], ms_max[3][3];     /* [variant] / [variant][P, B, I]: mean and worst */
	int ntype[3];
	double prof_ms[6];                             /* loop, parse_mb, residual, prediction, before / after the loop */
	double seconds;
} bench_result;

/* cref: TEE CABAC SPU Test's reference lines (cabac_tool -r) or NULL; max_pictures 0 = all; cancel: stops
   early when it becomes nonzero */
int bench_run(const uint8_t *stream, size_t size, const char *cref, int max_pictures, volatile int *cancel, bench_result *res);

#endif
