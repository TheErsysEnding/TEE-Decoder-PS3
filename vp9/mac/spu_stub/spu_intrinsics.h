/* Mac stand-in for the SPU intrinsics the VP9 SPU programs use: mac/spu_sim (the entropy program, ps3/spu/source/main.c
   with common/vp9_parse.c) and mac/spu_pixel_sim, mac/test_chroma_plan (the pixel program's paths outside __SPU__).

   A vector is a clang vector of its lane type (16 bytes, 16-byte aligned), so loads, stores, initializers, compound
   literals and casts are plain C, as in the SPU program. Lanes keep their values in host order at the lane numbers of
   the SPU: lane values are the same on both machines, and so are vector loads and stores of memory whose element width
   is the lane width (context bytes as vec_uchar16, the counts' words as vec_uint4). Lane-wise intrinsics below are
   therefore exact in either byte order.

   The SPU is big-endian (register byte 0 is the top byte of lane 0), the Mac is not. That shows only where bytes cross
   lanes: a vector loaded from memory of another element width, a cast between lane widths, byte rotates and shuffles.
   The stand-ins of those take their operands as the SPU programs make them today - each says how. A new use of them,
   or an intrinsic that is not here (it does not compile), needs its own look at the byte order.

   One place the stand-ins cannot reach: a store of word lanes into the records (put_quad in vp9_parse.c, a stream of
   16-bit units) leaves each word's two halves in host order, low half first, where the SPU writes the high half first.
   mac/spu_sim knows where those quadwords are (the record format) and turns them before it compares. */
#ifndef SPU_STUB_INTRINSICS_H
#define SPU_STUB_INTRINSICS_H

#include <stdint.h>
#include <string.h>

typedef unsigned char  vec_uchar16 __attribute__((vector_size(16)));
typedef signed char    vec_char16  __attribute__((vector_size(16)));
typedef unsigned short vec_ushort8 __attribute__((vector_size(16)));
typedef short          vec_short8  __attribute__((vector_size(16)));
typedef unsigned int   vec_uint4   __attribute__((vector_size(16)));
typedef int            vec_int4    __attribute__((vector_size(16)));

/* the operands of a lane-wise intrinsic: one vector type (the SPU's overloads take no mixed lane widths) */
#define STUB_SAME_TYPE(a, b) _Static_assert(__builtin_types_compatible_p(__typeof__(a), __typeof__(b)), \
                                            "SPU stand-in: operands of different vector types")

/* ---- lane-wise: exact in either byte order ------------------------------------------------------------------ */

static inline vec_uchar16 stub_splats_u8(unsigned char x)
{
	return (vec_uchar16){ x, x, x, x, x, x, x, x, x, x, x, x, x, x, x, x };
}

static inline vec_char16 stub_splats_s8(signed char x)
{
	return (vec_char16){ x, x, x, x, x, x, x, x, x, x, x, x, x, x, x, x };
}

static inline vec_ushort8 stub_splats_u16(unsigned short x)
{
	return (vec_ushort8){ x, x, x, x, x, x, x, x };
}

static inline vec_short8 stub_splats_s16(short x)
{
	return (vec_short8){ x, x, x, x, x, x, x, x };
}

static inline vec_uint4 stub_splats_u32(unsigned int x)
{
	return (vec_uint4){ x, x, x, x };
}

static inline vec_int4 stub_splats_s32(int x)
{
	return (vec_int4){ x, x, x, x };
}

/* the vector of the scalar's type (a plain char counts as unsigned, as the old stand-in had it) */
#define spu_splats(x) _Generic((x), unsigned char: stub_splats_u8, char: stub_splats_u8, signed char: stub_splats_s8, \
                               unsigned short: stub_splats_u16, short: stub_splats_s16, unsigned int: stub_splats_u32, \
                               int: stub_splats_s32)(x)

#define spu_add(a, b) ({ STUB_SAME_TYPE(a, b); (__typeof__(a))((a) + (b)); })
#define spu_sub(a, b) ({ STUB_SAME_TYPE(a, b); (__typeof__(a))((a) - (b)); })
#define spu_and(a, b) ({ STUB_SAME_TYPE(a, b); (__typeof__(a))((a) & (b)); })
#define spu_or(a, b)  ({ STUB_SAME_TYPE(a, b); (__typeof__(a))((a) | (b)); })
#define spu_xor(a, b) ({ STUB_SAME_TYPE(a, b); (__typeof__(a))((a) ^ (b)); })
#define spu_andc(a, b) ({ STUB_SAME_TYPE(a, b); (__typeof__(a))((a) & ~(b)); })

/* bits of m set: b's, else a's. m has the lane width of a and b (the SPU's selb is bitwise; with one representation
   for all three that is exact) */
#define spu_sel(a, b, m) ({ STUB_SAME_TYPE(a, b); \
                            _Static_assert(sizeof((a)[0]) == sizeof((m)[0]), "SPU stand-in: spu_sel mask of another lane width"); \
                            __typeof__(a) m_ = (__typeof__(a))(m); \
                            (__typeof__(a))(((a) & ~m_) | ((b) & m_)); })

/* equal bytes: 0xFF, else 0. b is a vec_uchar16 or a byte (the SPU's immediate form) */
static inline vec_uchar16 stub_cmpeq_u8(vec_uchar16 a, vec_uchar16 b)
{
	return (vec_uchar16)(a == b);
}
#define spu_cmpeq(a, b) _Generic((a), vec_uchar16: stub_cmpeq_u8)((a), (vec_uchar16){ 0 } + (b))

/* fsmb: bit 15 of m (its top bit) is byte 0 */
static inline vec_uchar16 spu_maskb(unsigned short m)
{
	vec_uchar16 v;

	for (int i = 0; i < 16; i++)
		v[i] = (m >> (15 - i)) & 1 ? 0xFF : 0;
	return v;
}

/* gb / gbh / gbb: the lowest bit of every lane, lane 0's the highest, into the low bits of word lane 0 (the
   preferred slot); the other lanes 0 */
static inline vec_uint4 stub_gather_u8(vec_uchar16 a)
{
	uint32_t m = 0;

	for (int i = 0; i < 16; i++)
		m = m << 1 | (a[i] & 1u);
	return (vec_uint4){ m, 0, 0, 0 };
}

static inline vec_uint4 stub_gather_u16(vec_ushort8 a)
{
	uint32_t m = 0;

	for (int i = 0; i < 8; i++)
		m = m << 1 | (a[i] & 1u);
	return (vec_uint4){ m, 0, 0, 0 };
}

static inline vec_uint4 stub_gather_u32(vec_uint4 a)
{
	uint32_t m = 0;

	for (int i = 0; i < 4; i++)
		m = m << 1 | (a[i] & 1u);
	return (vec_uint4){ m, 0, 0, 0 };
}
#define spu_gather(a) _Generic((a), vec_uchar16: stub_gather_u8, vec_ushort8: stub_gather_u16, vec_uint4: stub_gather_u32)(a)

/* a scalar into lane i (the preferred slot for i = 0); the other lanes are undefined on the SPU, 0 here */
static inline vec_uint4 stub_promote_u32(unsigned int x, int i)
{
	vec_uint4 v = { 0, 0, 0, 0 };

	v[i & 3] = x;
	return v;
}

static inline vec_int4 stub_promote_s32(int x, int i)
{
	vec_int4 v = { 0, 0, 0, 0 };

	v[i & 3] = x;
	return v;
}

static inline vec_uchar16 stub_promote_u8(unsigned char x, int i)
{
	vec_uchar16 v = { 0 };

	v[i & 15] = x;
	return v;
}
#define spu_promote(x, i) _Generic((x), unsigned int: stub_promote_u32, int: stub_promote_s32, unsigned char: stub_promote_u8)((x), (i))

static inline unsigned int stub_extract_u32(vec_uint4 v, int i)
{
	return v[i & 3];
}

static inline int stub_extract_s32(vec_int4 v, int i)
{
	return v[i & 3];
}

static inline unsigned short stub_extract_u16(vec_ushort8 v, int i)
{
	return v[i & 7];
}

static inline unsigned char stub_extract_u8(vec_uchar16 v, int i)
{
	return v[i & 15];
}
#define spu_extract(v, i) _Generic((v), vec_uint4: stub_extract_u32, vec_int4: stub_extract_s32, vec_ushort8: stub_extract_u16, \
                                   vec_uchar16: stub_extract_u8)((v), (i))

/* ---- across lanes: here the byte order counts -------------------------------------------------------------------- */

/* rotqby, the register rotated left by n bytes (n mod 16).
   vec_uchar16: exact (a byte lane is a register byte).
   vec_uint4: the operand is taken as the 16 bytes it was loaded from - the SPU program's one use (src_be32 in
   ps3/spu/source/main.c) loads the bitstream ring's bytes as a vec_uint4, where the SPU's register holds those bytes in
   memory order; the result's words are the rotated register's, big-endian, as spu_extract then gives them. A vec_uint4
   that holds words (counts, spu_add's) would come out with its bytes turned. */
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

	memcpy(b, &v, sizeof(b));
	for (int i = 0; i < 4; i++)
		r[i] = (uint32_t)b[(4 * i + n) & 15] << 24 | (uint32_t)b[(4 * i + 1 + n) & 15] << 16 |
		       (uint32_t)b[(4 * i + 2 + n) & 15] << 8 | b[(4 * i + 3 + n) & 15];
	return r;
}
#define spu_rlqwbyte(v, n) _Generic((v), vec_uchar16: stub_rlqwbyte_u8, vec_uint4: stub_rlqwbyte_u32)((v), (int)(n))

/* mpyu: per word, the product of the low halfwords (the odd halfword lanes of the SPU's big-endian register).
   The operands are words cast to vec_ushort8 - the SPU program's one use (mul16 in common/vp9_parse.c:
   (vec_ushort8)spu_promote(x, 0)); a cast is a plain bit copy here, so the stand-in reads them back as those words. A
   vec_ushort8 made of halfwords (loaded from 16-bit memory, or splats) would give the even lanes' product instead. */
static inline vec_uint4 stub_mulo_u16(vec_ushort8 a, vec_ushort8 b)
{
	const vec_uint4 lo = { 0xFFFF, 0xFFFF, 0xFFFF, 0xFFFF };

	return ((vec_uint4)a & lo) * ((vec_uint4)b & lo);
}
#define spu_mulo(a, b) ({ STUB_SAME_TYPE(a, b); _Generic((a), vec_ushort8: stub_mulo_u16)((a), (b)); })

#endif
