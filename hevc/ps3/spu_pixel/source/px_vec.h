/* TEE HEVC SPU Test - spu_pixel: vector types and shuffle patterns of the kernels (included by main.c).

   The kernels are written for the SPU's registers (big-endian lanes: byte 0 of a quadword is the top byte of halfword 0
   and of word 0); on the Mac the stand-in hevc/mac/spu_stub/simd/spu_intrinsics.h keeps that register image, so the
   same code runs there bit for bit. Constants that are not bytes are made with spu_splats or loaded from big-endian
   byte tables (PX_BE16), never written as vector initializers of halfwords or words (those would be host-endian on the
   Mac); a halfword a vector load reads and scalar code writes goes through PX_HST. */
#ifndef PX_VEC_H
#define PX_VEC_H

#include <spu_intrinsics.h>

typedef vec_uchar16 qb;
typedef vec_char16 qsb;
typedef vec_ushort8 qhu;
typedef vec_short8 qh;
typedef vec_uint4 qwu;
typedef vec_int4 qw;

/* a halfword's two bytes in the SPU's order (tables loaded as vectors) */
#define PX_BE16(v) (uint8_t)((uint16_t)(v) >> 8), (uint8_t)(v)

/* a halfword that scalar code stores and a vector load reads (the Mac stand-in's lanes are big-endian bytes) */
#ifdef SPU_STUB_REGISTER_IMAGE
#define PX_HST(x) ((int16_t)__builtin_bswap16((uint16_t)(int16_t)(x)))
#define PX_HLD(x) ((int16_t)__builtin_bswap16((uint16_t)(int16_t)(x)))
#else
#define PX_HST(x) ((int16_t)(x))
#define PX_HLD(x) ((int16_t)(x))
#endif

/* a product of two values that fit 16 bits (signed): one mpy (spu-gcc makes three multiplies and two adds of int * int) */
#define PX_MUL16(a, b) ((int)(short)(a) * (int)(short)(b))

/* bytes v + k / v - k (k a byte splat as a halfword 0x0101 * k: no byte add on the SPU - every sum stays below 256,
   every difference at or above 0, so no carry crosses a byte) */
#define DBK_ADDB(v, k) ((qb)spu_add((qhu)(v), spu_splats((unsigned short)(0x0101u * (unsigned)(k)))))
#define DBK_SUBB(v, k) ((qb)spu_sub((qhu)(v), spu_splats((unsigned short)(0x0101u * (unsigned)(k)))))

static const qb px_iota = { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15 };
/* bytes 0..7 / 8..15 of a quadword into the low bytes of 8 halfwords (high bytes 0) */
static const qb px_lo8 = { 0x80, 0, 0x80, 1, 0x80, 2, 0x80, 3, 0x80, 4, 0x80, 5, 0x80, 6, 0x80, 7 };
static const qb px_hi8 = { 0x80, 8, 0x80, 9, 0x80, 10, 0x80, 11, 0x80, 12, 0x80, 13, 0x80, 14, 0x80, 15 };
/* the low bytes of the halfwords of a, then of b */
static const qb px_pack8 = { 1, 3, 5, 7, 9, 11, 13, 15, 17, 19, 21, 23, 25, 27, 29, 31 };

/* 16 bytes from p (any alignment): two aligned loads and a shuffle, no branch (the second quadword is read always:
   buffers read so have 16 bytes after their last use) */
static inline qb px_ldu(const uint8_t *p)
{
	const uintptr_t a = (uintptr_t)p;
	const qb *q = (const qb *)(a & ~(uintptr_t)15);
	const unsigned o = (unsigned)(a & 15);

	return spu_shuffle(q[0], q[1], (qb)spu_add((qhu)px_iota, spu_splats((unsigned short)(o << 8 | o))));
}

/* the clipped sums of 16 unsigned samples and 16 signed byte offsets (|offset| small) */
static inline qb px_addclip8(qb c, qb off)
{
	const qh h0 = (qh)spu_shuffle(c, c, px_lo8), h1 = (qh)spu_shuffle(c, c, px_hi8);
	const qh o0 = spu_extend((qsb)spu_shuffle(off, off, px_lo8)), o1 = spu_extend((qsb)spu_shuffle(off, off, px_hi8));
	const qh k255 = spu_splats((short)255);
	qh v0 = spu_add(h0, o0), v1 = spu_add(h1, o1);

	v0 = spu_andc(v0, spu_rlmaska(v0, -15));               /* below 0: 0 */
	v1 = spu_andc(v1, spu_rlmaska(v1, -15));
	v0 = spu_or(v0, (qh)spu_cmpgt(v0, k255));              /* above 255: low byte 0xFF */
	v1 = spu_or(v1, (qh)spu_cmpgt(v1, k255));
	return spu_shuffle((qb)v0, (qb)v1, px_pack8);
}

/* the high bytes of the halfwords of a, then of b */
static const qb px_packh8 = { 0, 2, 4, 6, 8, 10, 12, 14, 16, 18, 20, 22, 24, 26, 28, 30 };

/* halfwords clipped to 0 .. 255 and packed: the low bytes of a, then of b - a halfword's low byte where its high byte is
   0 (0 .. 255), else 255 where the high byte is positive (256 .. 32767) and 0 where it is negative (the bytes'
   compares: three operations on 16 lanes for eight on two halves) */
static inline qb px_pack_clip(qh a, qh b)
{
	const qb lo = spu_shuffle((qb)a, (qb)b, px_pack8), hi = spu_shuffle((qb)a, (qb)b, px_packh8);

	return spu_sel((qb)spu_cmpgt((qsb)hi, (signed char)0), lo, spu_cmpeq(hi, spu_splats((unsigned char)0)));
}

#endif
