#ifndef VP9_BENCH_H
#define VP9_BENCH_H
#include <stdint.h>
#define VP9_BENCH_CASES 8
#define VP9_BENCH_OPS 262144u
#define VP9_BENCH_REPEATS 5
#define VP9_BENCH_SEED 0x315C0DEu
/* Separate diagnostic output; normal decoder job/results retain their ABI. */
typedef struct {
 uint32_t operations, seed;
 uint32_t ticks[VP9_BENCH_CASES], checksum[VP9_BENCH_CASES];
 uint32_t reserved[14];
} __attribute__((aligned(128))) vp9_bench_result;
#endif
