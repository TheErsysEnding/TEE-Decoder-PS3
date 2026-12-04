/* TEE HEVC - Mac stand-in for the SPU intrinsics the entropy program uses (hevc/ps3/spu_entropy with the shared
 * hevc/common sources in their SPU flavour), for hevc/mac/spu_entropy_sim.c. After TEE VP9 SPU Test's
 * mac/spu_stub/spu_intrinsics.h, with the semantics this program needs.
 *
 * A vector is a clang vector of its lane type (16 bytes, 16-byte aligned). Lanes hold the values of the SPU's lanes
 * (lane 0 is the SPU's lane 0), so lane-wise intrinsics, loads and stores of memory of the lane width, initializers
 * and spu_extract / spu_promote are exact on both machines. Where bytes cross lanes the SPU's register is big-endian:
 * spu_rlqwbyte of a vec_uint4 rotates that big-endian register (for the program's rotations by whole words - the
 * CABAC state tables - it moves whole lanes). The program does not cast between lane widths on the Mac (its one cast,
 * reading 16 bits of the slice data ring, is SPU-only code with a byte-wise Mac version next to it). An intrinsic that
 * is not here does not compile: a new use needs its own look at the byte order. */
#ifndef SPU_STUB_INTRINSICS_H
#define SPU_STUB_INTRINSICS_H

#include <stdint.h>
#include <string.h>

typedef unsigned char  vec_uchar16 __attribute__((vector_size(16)));
typedef unsigned int   vec_uint4   __attribute__((vector_size(16)));

#define STUB_SAME_TYPE(a, b) _Static_assert(__builtin_types_compatible_p(__typeof__(a), __typeof__(b)), \
                                            "SPU stand-in: operands of different vector types")

/* ---- lane-wise ------------------------------------------------------------------------------------------------ */
static inline vec_uchar16 stub_splats_u8(unsigned char x)
{
	return (vec_uchar16){ x, x, x, x, x, x, x, x, x, x, x, x, x, x, x, x };
}

static inline vec_uint4 stub_splats_u32(unsigned int x)
{
	return (vec_uint4){ x, x, x, x };
}

#define spu_splats(x) _Generic((x), unsigned char: stub_splats_u8, unsigned int: stub_splats_u32)(x)

#define spu_and(a, b) ({ STUB_SAME_TYPE(a, b); (__typeof__(a))((a) & (b)); })
#define spu_or(a, b)  ({ STUB_SAME_TYPE(a, b); (__typeof__(a))((a) | (b)); })

/* bits of m set: b's, else a's (selb is bitwise) */
#define spu_sel(a, b, m) ({ STUB_SAME_TYPE(a, b); STUB_SAME_TYPE(a, m); \
                            (__typeof__(a))(((a) & ~(m)) | ((b) & (m))); })

/* fsmb: bit 15 of m (its top bit) is byte 0 */
static inline vec_uchar16 spu_maskb(unsigned short m)
{
	vec_uchar16 v;

	for (int i = 0; i < 16; i++)
		v[i] = (m >> (15 - i)) & 1 ? 0xFF : 0;
	return v;
}

/* clz of every word (32 for 0) */
static inline vec_uint4 spu_cntlz(vec_uint4 a)
{
	vec_uint4 r;

	for (int i = 0; i < 4; i++)
		r[i] = a[i] ? (unsigned)__builtin_clz(a[i]) : 32u;
	return r;
}

/* a scalar into lane i (the preferred slot for i = 0); the other lanes are undefined on the SPU, 0 here */
static inline vec_uint4 spu_promote(unsigned int x, int i)
{
	vec_uint4 v = { 0, 0, 0, 0 };

	v[i & 3] = x;
	return v;
}

static inline unsigned int stub_extract_u32(vec_uint4 v, int i)
{
	return v[i & 3];
}

static inline unsigned char stub_extract_u8(vec_uchar16 v, int i)
{
	return v[i & 15];
}
#define spu_extract(v, i) _Generic((v), vec_uint4: stub_extract_u32, vec_uchar16: stub_extract_u8)((v), (i))

/* ---- across lanes: the SPU's big-endian register ------------------------------------------------------------- */
/* shufb of byte vectors: pattern byte k selects a's byte k & 15 (k & 0x10 == 0) or b's; 10xxxxxx gives 0x00, 110xxxxx
   0xFF, 111xxxxx 0x80 */
static inline vec_uchar16 spu_shuffle(vec_uchar16 a, vec_uchar16 b, vec_uchar16 pattern)
{
	vec_uchar16 r;

	for (int i = 0; i < 16; i++) {
		const unsigned k = pattern[i];

		r[i] = (k & 0xC0) == 0x80 ? 0x00 : (k & 0xE0) == 0xC0 ? 0xFF : (k & 0xE0) == 0xE0 ? 0x80 :
		       (k & 0x10) ? b[k & 15] : a[k & 15];
	}
	return r;
}

/* rotqby: the register rotated left by n bytes (n mod 16) */
static inline vec_uchar16 stub_rlqwbyte_u8(vec_uchar16 v, int n)
{
	vec_uchar16 r;

	for (int i = 0; i < 16; i++)
		r[i] = v[(i + n) & 15];
	return r;
}

static inline vec_uint4 stub_rlqwbyte_u32(vec_uint4 v, int n)
{
	uint8_t b[16];
	vec_uint4 r;

	for (int i = 0; i < 4; i++) {                /* the SPU register's bytes: every word big-endian */
		b[4 * i] = (uint8_t)(v[i] >> 24);
		b[4 * i + 1] = (uint8_t)(v[i] >> 16);
		b[4 * i + 2] = (uint8_t)(v[i] >> 8);
		b[4 * i + 3] = (uint8_t)v[i];
	}
	for (int i = 0; i < 4; i++)
		r[i] = (uint32_t)b[(4 * i + n) & 15] << 24 | (uint32_t)b[(4 * i + 1 + n) & 15] << 16 |
		       (uint32_t)b[(4 * i + 2 + n) & 15] << 8 | b[(4 * i + 3 + n) & 15];
	return r;
}
#define spu_rlqwbyte(v, n) _Generic((v), vec_uchar16: stub_rlqwbyte_u8, vec_uint4: stub_rlqwbyte_u32)((v), (int)(n))

#endif
