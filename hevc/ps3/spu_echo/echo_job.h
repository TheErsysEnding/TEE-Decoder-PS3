/* TEE HEVC SPU Test - a job of the self-test's SPU program spu_echo and its result. Shared by the PPU
   (source/selftest.c) and the SPU (spu_echo/source/main.c): both big-endian with the same alignment, so the layout
   matches. (The model for the other programs' job headers: one per program, in the program's folder.) */
#ifndef ECHO_JOB_H
#define ECHO_JOB_H

#include <stdint.h>

#define ECHO_MAX_BYTES     32768        /* a job's data: up to two DMAs of 16 KB each way */
#define ECHO_JOB_MAGIC     0x45434A42u  /* "ECJB" */
#define ECHO_RESULT_MAGIC  0x45435253u  /* "ECRS" */
#define ECHO_K             0x9E3779B9u  /* the transform's step per word */

/* operations */
#define ECHO_OP_COPY       1            /* data in -> transformed copy out (echo_word) */
#define ECHO_OP_SPIN       2            /* no data: spin until the decrementer has run spin_ticks */

/* status (the answer word's 8 bits, result.status) */
#define ECHO_OK            0
#define ECHO_BAD_JOB       1            /* magic, operation, size or an address not as below */
#define ECHO_BAD_ADDR      2            /* the job's own address was not 16-byte aligned (no result written) */

typedef struct {
	uint32_t magic;                     /* ECHO_JOB_MAGIC */
	uint32_t seq;                       /* the job's number; the answer word carries its low 16 bits */
	uint32_t op;
	uint32_t size;                      /* ECHO_OP_COPY: bytes at in_ea / out_ea, a multiple of 16, 16 .. ECHO_MAX_BYTES */
	uint32_t key;                       /* ECHO_OP_COPY: the transform's key */
	uint32_t spin_ticks;                /* ECHO_OP_SPIN: decrementer ticks (the timebase, 79.8 MHz on the PS3) */
	uint32_t pad0[2];
	uint64_t in_ea, out_ea;             /* 128-byte aligned */
	uint64_t result_ea;                 /* an echo_result, 128-byte aligned */
	uint32_t pad1[18];
} __attribute__((aligned(128))) echo_job;

typedef struct {
	uint32_t magic;                     /* ECHO_RESULT_MAGIC */
	uint32_t seq, op, status, size;     /* the job's */
	uint32_t arg;                       /* the program's main(arg1, ...) arg1: which SPE the PPU started it as */
	uint32_t jobs;                      /* jobs taken since the program started, this one included */
	uint32_t sum_in, sum_out;           /* ECHO_OP_COPY: the sums of the input's and the output's words */
	/* decrementer ticks */
	uint32_t ticks_total;               /* from the job's address in the mailbox to the result's DMA */
	uint32_t ticks_in;                  /* the data's DMA in */
	uint32_t ticks_work;                /* the transform, or the spin */
	uint32_t ticks_out;                 /* the data's DMA out */
	uint32_t ticks_idle;                /* waiting for this job's address after answering the one before */
	uint32_t pad[18];
} __attribute__((aligned(128))) echo_result;

_Static_assert(sizeof(echo_job) == 128, "echo_job is one 128-byte line");
_Static_assert(sizeof(echo_result) == 128, "echo_result is one 128-byte line");

/* the transform: word i of the output = (word i of the input ^ key) + i * ECHO_K (mod 2^32) */
static inline uint32_t echo_word(uint32_t in, uint32_t key, uint32_t i)
{
	return (in ^ key) + i * ECHO_K;
}

#endif
