/* TEE HEVC SPU Test - stubtest: the Mac stand-in's SPU intrinsics (hevc/mac/spu_stub/simd/spu_intrinsics.h) against
   the SPU's own.

   Every intrinsic of the stand-in - each with every operand type it takes - on random operands and on the edges:
   every shift / rotate count from -80 to 80 (beyond the lane widths both ways, negative ones included) in the register
   form, the immediate counts the pixel program writes, every shuffle pattern byte value 0x00 - 0xFF in every lane,
   the sign and wrap-around edges of every lane width (0, 1, -1, the largest and smallest values, 0x00FF / 0x0100 ...),
   scalars as the second operand where the stand-in takes them. (spu_promote leaves the other lanes undefined on the
   SPU: only its lane is compared. spu_orx is SPU-only code of the program's stack scan: the stand-in has none.)

   Built twice from this file: for the SPU (spu-gcc -O2, the toolchain's spu_intrinsics.h; run in the SPU emulator,
   hevc/ps3/spu_pixel/stubtest/stubrun.py: the results put by DMA from 64 KB above the address the mailbox gives) and
   for the Mac (clang with the stand-in headers: the results into the file argv[1], the groups' names and ranges as
   "GROUP <name> <first result> <results>" lines on stdout). hevc/tools/emu_pixel.mjs stubtest compares the two byte for
   byte. Every result is one quadword in the SPU's register image (which the stand-in keeps), so a scalar result is
   stored big-endian into a quadword of zeros. The operands come from memory (a xorshift generator, the same on both),
   so that spu-gcc cannot fold the operations away. */
#include <spu_intrinsics.h>
#include <stdint.h>
#include <string.h>
#ifdef __SPU__
#include <spu_mfcio.h>
#else
#include <stdio.h>
#include <stdlib.h>
#endif

typedef vec_uchar16 qb;
typedef vec_char16 qsb;
typedef vec_ushort8 qhu;
typedef vec_short8 qh;
typedef vec_uint4 qwu;
typedef vec_int4 qw;

/* ---- the results ---------------------------------------------------------------------------------------------- */
#define CHUNK 1024                               /* quadwords a DMA (16 KB) */
static qb out[CHUNK] __attribute__((aligned(128)));
static uint32_t outn, flushed;
#ifdef __SPU__
static uint32_t out_ea;
#else
static FILE *outf;
#endif

static void flush(void)
{
	if (!outn)
		return;
#ifdef __SPU__
	mfc_put(out, out_ea + flushed * 16u, outn * 16u, 0, 0, 0);
	mfc_write_tag_mask(1);
	mfc_read_tag_status_all();
#else
	if (fwrite(out, 16, outn, outf) != outn) {
		fprintf(stderr, "stubtest: write error\n");
		exit(1);
	}
#endif
	flushed += outn;
	outn = 0;
}

static __attribute__((noinline)) void put(qb v)
{
	out[outn++] = v;
	if (outn == CHUNK)
		flush();
}
#define PUT(v) put((qb)(v))

/* a scalar result: big-endian at the start of a quadword of zeros */
static __attribute__((noinline)) void put_scalar(uint32_t x, int bytes)
{
	uint8_t b[16] __attribute__((aligned(16)));
	qb v;

	memset(b, 0, sizeof(b));
	for (int i = 0; i < bytes; i++)
		b[i] = (uint8_t)(x >> (8 * (bytes - 1 - i)));
	memcpy(&v, b, 16);
	put(v);
}

static const char *gname;
static uint32_t gstart;

static void group(const char *name)
{
#ifndef __SPU__
	if (gname)
		printf("GROUP %s %u %u\n", gname, gstart, flushed + outn - gstart);
#endif
	gname = name;
	gstart = flushed + outn;
}

/* ---- the operands --------------------------------------------------------------------------------------------- */
static uint32_t rs = 0x9E3779B9u;

static uint32_t rnd(void)
{
	rs ^= rs << 13;
	rs ^= rs >> 17;
	rs ^= rs << 5;
	return rs;
}

#define NV 24                                    /* operand vectors: 8 of the edges, 16 random */
static qb ops[NV] __attribute__((aligned(16)));
static int scal[48];                             /* scalar operands */

static const uint8_t e8[16] = { 0x00, 0x01, 0x7E, 0x7F, 0x80, 0x81, 0xFE, 0xFF, 0x10, 0x0F, 0x40, 0xC0, 0x55, 0xAA, 0x20,
                                0xE0 };
static const uint16_t e16[12] = { 0x0000, 0x0001, 0x7FFF, 0x8000, 0x8001, 0xFFFF, 0xFFFE, 0x00FF, 0x0100, 0x7F00, 0x4000,
                                  0xC000 };
static const uint32_t e32[12] = { 0, 1, 0x7FFFFFFFu, 0x80000000u, 0x80000001u, 0xFFFFFFFFu, 0xFFFFu, 0x10000u, 0x7FFFu,
                                  0xFFFF8000u, 0x8000u, 0x00010001u };

/* the operand set for lanes of w bytes: edge vectors (the lane edges, rotated by k), then random ones (a third of
   them with lanes near the edges) */
static void make_ops(int w)
{
	for (int k = 0; k < NV; k++) {
		uint8_t b[16] __attribute__((aligned(16)));

		for (int lane = 0; lane < 16 / w; lane++) {
			uint32_t x;

			if (k < 8)
				x = w == 1 ? e8[(lane + 3 * k) % 16] : w == 2 ? e16[(lane + 5 * k) % 12] : e32[(lane + 7 * k) % 12];
			else if (k % 3 == 0)
				x = (w == 1 ? 0x80u : w == 2 ? 0x8000u : 0x80000000u) + (rnd() % 7) - 3;
			else
				x = rnd();
			for (int i = 0; i < w; i++)
				b[lane * w + i] = (uint8_t)(x >> (8 * (w - 1 - i)));
		}
		memcpy(&ops[k], b, 16);
	}
	for (int i = 0; i < 48; i++)
		scal[i] = i < 16 ? (int)(w == 1 ? (int8_t)e8[i] : w == 2 ? (int16_t)e16[i % 12] : (int32_t)e32[i % 12]) :
		          (int)rnd();
}

/* ---- the groups --------------------------------------------------------------------------------------------------- */
/* a binary lane-wise op over every pair of operands: T the vector type */
#define BIN(NAME, T, W, OP)                                                                                           \
	do {                                                                                                              \
		group(NAME);                                                                                                  \
		make_ops(W);                                                                                                  \
		for (int i = 0; i < NV; i++)                                                                                  \
			for (int j = 0; j < NV; j++) {                                                                            \
				const T a = (T)ops[i], b = (T)ops[j];                                                                 \
                                                                                                                      \
				PUT(OP);                                                                                              \
			}                                                                                                         \
	} while (0)

/* a vector and a scalar of its lane type (the stand-in's scalar forms) */
#define BINS(NAME, T, W, ST, OP)                                                                                      \
	do {                                                                                                              \
		group(NAME);                                                                                                  \
		make_ops(W);                                                                                                  \
		for (int i = 0; i < NV; i++)                                                                                  \
			for (int j = 0; j < 48; j += 3) {                                                                         \
				const T a = (T)ops[i];                                                                                \
				const ST s = (ST)scal[j];                                                                             \
                                                                                                                      \
				PUT(OP);                                                                                              \
			}                                                                                                         \
	} while (0)

/* a shift / rotate by every count from -80 to 80 (register form) */
#define SHIFT(NAME, T, W, OP)                                                                                         \
	do {                                                                                                              \
		group(NAME);                                                                                                  \
		make_ops(W);                                                                                                  \
		for (int i = 0; i < NV; i += 4)                                                                               \
			for (int n = -80; n <= 80; n++) {                                                                         \
				const T a = (T)ops[i];                                                                                \
                                                                                                                      \
				PUT(OP);                                                                                              \
			}                                                                                                         \
	} while (0)

/* one op of a vector with a fixed form (immediate counts) */
#define UN(NAME, T, W, OP)                                                                                            \
	do {                                                                                                              \
		group(NAME);                                                                                                  \
		make_ops(W);                                                                                                  \
		for (int i = 0; i < NV; i++) {                                                                                \
			const T a = (T)ops[i];                                                                                    \
                                                                                                                      \
			PUT(OP);                                                                                                  \
		}                                                                                                             \
	} while (0)

static void run_all(void)
{
	/* splats of scalars of every type */
	group("spu_splats");
	make_ops(4);
	for (int i = 0; i < 48; i++) {
		PUT(spu_splats((unsigned char)scal[i]));
		PUT(spu_splats((signed char)scal[i]));
		PUT(spu_splats((unsigned short)scal[i]));
		PUT(spu_splats((short)scal[i]));
		PUT(spu_splats((unsigned int)scal[i]));
		PUT(spu_splats((int)scal[i]));
	}

	/* bitwise */
	BIN("spu_and qb", qb, 1, spu_and(a, b));
	BIN("spu_and qw", qw, 4, spu_and(a, b));
	BIN("spu_or qhu", qhu, 2, spu_or(a, b));
	BIN("spu_xor qb", qb, 1, spu_xor(a, b));
	BIN("spu_andc qb", qb, 1, spu_andc(a, b));
	BIN("spu_andc qh", qh, 2, spu_andc(a, b));
	BIN("spu_nor qwu", qwu, 4, spu_nor(a, b));
	BINS("spu_and qb scalar", qb, 1, unsigned char, spu_and(a, s));
	BINS("spu_and qhu scalar", qhu, 2, unsigned short, spu_and(a, s));
	BINS("spu_and qw scalar", qw, 4, int, spu_and(a, s));
	BINS("spu_or qh scalar", qh, 2, short, spu_or(a, s));
	BINS("spu_xor qwu scalar", qwu, 4, unsigned int, spu_xor(a, s));
	group("spu_sel");
	make_ops(1);
	for (int i = 0; i < NV; i++)
		for (int j = 0; j < NV; j++) {
			PUT(spu_sel(ops[i], ops[j], ops[(7 * i + j + 1) % NV]));
			PUT(spu_sel((qh)ops[i], (qh)ops[j], (qhu)ops[(5 * i + 3 * j + 2) % NV]));
			PUT(spu_sel((qw)ops[i], (qw)ops[j], (qwu)ops[(3 * i + 5 * j + 4) % NV]));
		}

	/* lane-wise arithmetic */
	BIN("spu_add qhu", qhu, 2, spu_add(a, b));
	BIN("spu_add qh", qh, 2, spu_add(a, b));
	BIN("spu_add qwu", qwu, 4, spu_add(a, b));
	BIN("spu_add qw", qw, 4, spu_add(a, b));
	BIN("spu_sub qhu", qhu, 2, spu_sub(a, b));
	BIN("spu_sub qh", qh, 2, spu_sub(a, b));
	BIN("spu_sub qwu", qwu, 4, spu_sub(a, b));
	BIN("spu_sub qw", qw, 4, spu_sub(a, b));
	BINS("spu_add qhu scalar", qhu, 2, unsigned short, spu_add(a, s));
	BINS("spu_add qh scalar", qh, 2, short, spu_add(a, s));
	BINS("spu_add qw scalar", qw, 4, int, spu_add(a, s));
	/* (spu_sub of a vector and a scalar is no SPU form: the SPU's is the scalar minus the vector, which the stand-in
	   does not take) */
	group("spu_madd");
	make_ops(2);
	for (int i = 0; i < NV; i++)
		for (int j = 0; j < NV; j++)
			PUT(spu_madd((qh)ops[i], (qh)ops[j], (qw)ops[(i + 2 * j) % NV]));
	group("spu_mhhadd");
	for (int i = 0; i < NV; i++)
		for (int j = 0; j < NV; j++)
			PUT(spu_mhhadd((qh)ops[i], (qh)ops[j], (qw)ops[(2 * i + j) % NV]));
	group("spu_mulo");
	for (int i = 0; i < NV; i++)
		for (int j = 0; j < NV; j++)
			PUT(spu_mulo((qh)ops[i], (qh)ops[j]));
	group("spu_mule");
	for (int i = 0; i < NV; i++)
		for (int j = 0; j < NV; j++)
			PUT(spu_mule((qh)ops[i], (qh)ops[j]));
	BIN("spu_avg", qb, 1, spu_avg(a, b));
	BIN("spu_absd", qb, 1, spu_absd(a, b));
	BIN("spu_sumb", qb, 1, spu_sumb(a, b));
	UN("spu_extend qsb", qsb, 1, spu_extend(a));
	UN("spu_extend qh", qh, 2, spu_extend(a));

	/* compares */
	BIN("spu_cmpgt qb", qb, 1, spu_cmpgt(a, b));
	BIN("spu_cmpgt qsb", qsb, 1, spu_cmpgt(a, b));
	BIN("spu_cmpgt qhu", qhu, 2, spu_cmpgt(a, b));
	BIN("spu_cmpgt qh", qh, 2, spu_cmpgt(a, b));
	BIN("spu_cmpgt qwu", qwu, 4, spu_cmpgt(a, b));
	BIN("spu_cmpgt qw", qw, 4, spu_cmpgt(a, b));
	BINS("spu_cmpgt qb scalar", qb, 1, unsigned char, spu_cmpgt(a, s));
	BINS("spu_cmpgt qsb scalar", qsb, 1, signed char, spu_cmpgt(a, s));
	BINS("spu_cmpgt qh scalar", qh, 2, short, spu_cmpgt(a, s));
	BINS("spu_cmpgt qw scalar", qw, 4, int, spu_cmpgt(a, s));
	BIN("spu_cmpeq qb", qb, 1, spu_cmpeq(a, b));
	BIN("spu_cmpeq qsb", qsb, 1, spu_cmpeq(a, b));
	BIN("spu_cmpeq qhu", qhu, 2, spu_cmpeq(a, b));
	BIN("spu_cmpeq qh", qh, 2, spu_cmpeq(a, b));
	BIN("spu_cmpeq qwu", qwu, 4, spu_cmpeq(a, b));
	BIN("spu_cmpeq qw", qw, 4, spu_cmpeq(a, b));
	BINS("spu_cmpeq qhu scalar", qhu, 2, unsigned short, spu_cmpeq(a, s));

	/* shifts within lanes: every count, then the pixel program's immediate counts */
	SHIFT("spu_rlmask qhu", qhu, 2, spu_rlmask(a, n));
	SHIFT("spu_rlmask qh", qh, 2, spu_rlmask(a, n));
	SHIFT("spu_rlmask qwu", qwu, 4, spu_rlmask(a, n));
	SHIFT("spu_rlmask qw", qw, 4, spu_rlmask(a, n));
	SHIFT("spu_rlmaska qh", qh, 2, spu_rlmaska(a, n));
	SHIFT("spu_rlmaska qhu", qhu, 2, spu_rlmaska(a, n));
	SHIFT("spu_rlmaska qw", qw, 4, spu_rlmaska(a, n));
	SHIFT("spu_rlmaska qwu", qwu, 4, spu_rlmaska(a, n));
	SHIFT("spu_sl qhu", qhu, 2, spu_sl(a, n));
	SHIFT("spu_sl qh", qh, 2, spu_sl(a, n));
	SHIFT("spu_sl qwu", qwu, 4, spu_sl(a, n));
	SHIFT("spu_sl qw", qw, 4, spu_sl(a, n));
	UN("spu_rlmask qhu -1", qhu, 2, spu_rlmask(a, -1));
	UN("spu_rlmask qhu -3", qhu, 2, spu_rlmask(a, -3));
	UN("spu_rlmask qw -5", qw, 4, spu_rlmask(a, -5));
	UN("spu_rlmask qwu -5", qwu, 4, spu_rlmask(a, -5));
	UN("spu_rlmaska qh -1", qh, 2, spu_rlmaska(a, -1));
	UN("spu_rlmaska qh -5", qh, 2, spu_rlmaska(a, -5));
	UN("spu_rlmaska qh -6", qh, 2, spu_rlmaska(a, -6));
	UN("spu_rlmaska qh -15", qh, 2, spu_rlmaska(a, -15));
	UN("spu_rlmaska qw -6", qw, 4, spu_rlmaska(a, -6));
	UN("spu_rlmaska qw -7", qw, 4, spu_rlmaska(a, -7));
	UN("spu_rlmaska qw -12", qw, 4, spu_rlmaska(a, -12));
	UN("spu_sl qh 6", qh, 2, spu_sl(a, 6));
	UN("spu_sl qw 6", qw, 4, spu_sl(a, 6));
	/* (leaf 1.4.2's immediate forms: deblocking, the BS map, the coefficient prefix sums, intra, SAO) */
	UN("spu_sl qh 1", qh, 2, spu_sl(a, 1));
	UN("spu_sl qh 2", qh, 2, spu_sl(a, 2));
	UN("spu_sl qh 3", qh, 2, spu_sl(a, 3));
	UN("spu_sl qhu 1", qhu, 2, spu_sl(a, 1));
	UN("spu_rlmaska qh -2", qh, 2, spu_rlmaska(a, -2));
	UN("spu_rlmaska qh -3", qh, 2, spu_rlmaska(a, -3));
	UN("spu_rlmaska qh -4", qh, 2, spu_rlmaska(a, -4));
	UN("spu_rlmaska qw -5", qw, 4, spu_rlmaska(a, -5));
	UN("spu_rlmask qhu -2", qhu, 2, spu_rlmask(a, -2));
	UN("spu_rlmask qhu -4", qhu, 2, spu_rlmask(a, -4));
	UN("spu_rlmask qhu -6", qhu, 2, spu_rlmask(a, -6));
	UN("spu_rlmaskqwbyte qb -1", qb, 1, spu_rlmaskqwbyte(a, -1));
	UN("spu_rlmaskqwbyte qb -2", qb, 1, spu_rlmaskqwbyte(a, -2));
	UN("spu_rlmaskqwbyte qb -4", qb, 1, spu_rlmaskqwbyte(a, -4));
	UN("spu_rlmaskqwbyte qb -8", qb, 1, spu_rlmaskqwbyte(a, -8));

	/* bytes across the quadword */
	SHIFT("spu_rlqwbyte qb", qb, 1, spu_rlqwbyte(a, n));
	SHIFT("spu_rlqwbyte qh", qh, 2, spu_rlqwbyte(a, n));
	SHIFT("spu_slqwbyte qb", qb, 1, spu_slqwbyte(a, n));
	SHIFT("spu_rlmaskqwbyte qb", qb, 1, spu_rlmaskqwbyte(a, n));
	UN("spu_rlqwbyte qb -1", qb, 1, spu_rlqwbyte(a, -1));
	UN("spu_rlqwbyte qb 8", qb, 1, spu_rlqwbyte(a, 8));
	UN("spu_rlqwbyte qb -8", qb, 1, spu_rlqwbyte(a, -8));
	/* (leaf 1.4.4's immediate forms: the planner's sums and its box words, the intra filter and references, the
	   coefficient headers, the DC sums, the byte clip's compares) */
	UN("spu_rlqwbyte qb 1", qb, 1, spu_rlqwbyte(a, 1));
	UN("spu_rlqwbyte qb 7", qb, 1, spu_rlqwbyte(a, 7));
	UN("spu_rlqwbyte qb 15", qb, 1, spu_rlqwbyte(a, 15));
	UN("spu_rlqwbyte qh 2", qh, 2, spu_rlqwbyte(a, 2));
	UN("spu_rlqwbyte qh 4", qh, 2, spu_rlqwbyte(a, 4));
	UN("spu_rlqwbyte qh 8", qh, 2, spu_rlqwbyte(a, 8));
	UN("spu_rlmaskqwbyte qb -12", qb, 1, spu_rlmaskqwbyte(a, -12));
	UN("spu_rlmaskqwbyte qw -12", qw, 4, spu_rlmaskqwbyte(a, -12));
	UN("spu_sl qw 1", qw, 4, spu_sl(a, 1));
	UN("spu_sl qw 3", qw, 4, spu_sl(a, 3));
	UN("spu_sl qw 7", qw, 4, spu_sl(a, 7));
	UN("spu_cmpgt qsb 0", qsb, 1, spu_cmpgt(a, (signed char)0));
	UN("spu_cmpeq qb splat 0", qb, 1, spu_cmpeq(a, spu_splats((unsigned char)0)));
	group("spu_shuffle");
	make_ops(1);
	for (int v = 0; v < 256; v++) {
		uint8_t pb[16] __attribute__((aligned(16)));
		qb p;

		for (int i = 0; i < 16; i++)
			pb[i] = (uint8_t)(v + 37 * i);       /* (every value in every lane over v: 37 is odd) */
		memcpy(&p, pb, 16);
		for (int k = 0; k < 3; k++)
			PUT(spu_shuffle(ops[2 * k + 9], ops[3 * k + 14], p));
		PUT(spu_shuffle((qh)ops[v % NV], (qh)ops[(v + 5) % NV], p));
	}
	group("spu_maskb");
	make_ops(4);
	for (int i = 0; i < 48; i++)
		PUT(spu_maskb((unsigned short)scal[i]));
	UN("spu_gather", qb, 1, spu_gather(a));

	/* one lane */
	group("spu_extract");
	make_ops(1);
	for (int i = 0; i < NV; i++)
		for (int k = -2; k < 18; k++) {
			put_scalar(spu_extract(ops[i], k), 1);
			put_scalar((uint32_t)(int32_t)spu_extract((qsb)ops[i], k), 4);
			put_scalar(spu_extract((qhu)ops[i], k), 2);
			put_scalar((uint32_t)(int32_t)spu_extract((qh)ops[i], k), 4);
			put_scalar(spu_extract((qwu)ops[i], k), 4);
			put_scalar((uint32_t)spu_extract((qw)ops[i], k), 4);
		}
	group("spu_insert");
	for (int i = 0; i < NV; i++)
		for (int k = -2; k < 18; k += 3) {
			const int x = scal[(i + k + 48) % 48];

			PUT(spu_insert((unsigned char)x, ops[i], k));
			PUT(spu_insert((unsigned short)x, (qhu)ops[i], k));
			PUT(spu_insert((short)x, (qh)ops[i], k));
			PUT(spu_insert((unsigned int)x, (qwu)ops[i], k));
			PUT(spu_insert(x, (qw)ops[i], k));
		}
	group("spu_promote (its lane)");
	for (int i = 0; i < 48; i++) {
		put_scalar(spu_extract(spu_promote((unsigned char)scal[i], 0), 0), 1);
		put_scalar(spu_extract(spu_promote((unsigned short)scal[i], 0), 0), 2);
		put_scalar((uint32_t)spu_extract(spu_promote(scal[i], 0), 0), 4);
		put_scalar(spu_extract(spu_promote((unsigned int)scal[i], 2), 2), 4);
	}
	group(NULL);
}

#ifdef __SPU__
int main(void)
{
	out_ea = spu_read_in_mbox() + 65536u;        /* (the emulator's job address: the results 64 KB above it) */
	run_all();
	flush();
	(void)spu_read_in_mbox();                    /* (the emulator ends at the second mailbox read) */
	return 0;
}
#else
int main(int argc, char **argv)
{
	if (argc != 2 || !(outf = fopen(argv[1], "wb"))) {
		fprintf(stderr, "usage: stubtest OUT.bin\n");
		return 2;
	}
	run_all();
	flush();
	fclose(outf);
	printf("RESULTS %u\n", flushed);
	return 0;
}
#endif
