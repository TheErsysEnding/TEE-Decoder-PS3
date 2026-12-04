/* TEE HEVC - Mac stand-in for the SPU intrinsics of the pixel program's vector kernels (hevc/ps3/spu_pixel/source/px_*.h),
   from TEE VP9 SPU Test's mac/spu_stub/simd/spu_intrinsics.h (extended): hevc/tools/check_spu_pixel.mjs builds
   hevc/mac/spu_stub/px_program.c with this directory before hevc/mac/spu_stub, so that the pixel program gets these
   vectors and everything else (spu_mfcio.h, sys/) stays the shared stand-ins'. The entropy program never sees this file
   (it keeps hevc/mac/spu_stub/spu_intrinsics.h).

   A vector here is the SPU's register as it is: its 16 bytes in the SPU's order, every lane of more than one byte
   big-endian - as on the SPU, where the kernels cast between lane widths all the time ((qh)bytes, (qb)words) and pick
   bytes of halfwords and words with shuffles (byte 2 of a word is its second lowest). A cast or a vector load or store
   is then a plain copy of the same 16 bytes, exactly as on the SPU, and the intrinsics below read and write their lanes
   big-endian: lane-wise arithmetic, compares and shifts turn the lanes into host order and back (one byte reversal each
   way), bitwise ones work on the bytes, shuffles and quadword shifts move the bytes as the SPU does, with the special
   pattern bytes (10xxxxxx: 0x00, 110xxxxx: 0xFF, 111xxxxx: 0x80). The semantics follow the SPU's instructions as
   spu2vmx.h / si2vmx.h of the PPU toolchain write them in AltiVec (big-endian as well).

   What this cannot be: a vector or scalar loaded or stored through a pointer the SPU's lqd / lqx / stqd see with the
   address's low 4 bits dropped (the quadword below a misaligned address; a scalar is moved within its quadword), the
   Mac at the address as written - a plain C dereference, no intrinsic, so the stand-in cannot make it the SPU's. The
   simulations that compile the pixel program with this file (hevc/tools/check_spu_pixel.mjs sim, emu_pixel.mjs's
   dumps) therefore build it with clang's alignment sanitizer: the first access at an address its type does not align
   stops them (that is how a window read 8 bytes off at CtbSizeY 16 - SAO, chroma - got through before). The
   intrinsics themselves are checked against the SPU's in the SPU emulator: hevc/tools/emu_pixel.mjs stubtest.

   What this cannot see, and the kernels therefore write through the macros at the end (on the SPU plain C):
   - a scalar store of a halfword that a vector load then reads (itx_put: SPU_HALF_ST);
   - a local store address kept in a word lane: the Mac's pointers have 64 bits (lf_run_put: SPU_LS_WORD, SPU_LS_PTR);
   - initializers and C operators on vectors of halfwords or words ((vec_uint4){ a, b, c, d }, a + b, v[i]) would be
     host-endian: the kernels use neither (main.c's few, the DMA lists and the block by block masks, are SPU-only code
     the Mac model runs in C). Bytes ({ 0, 1, 2, ... } patterns, v[i] of a vec_uchar16) are the same either way.
   An intrinsic that is not here, or one with operand types it does not take, does not compile. */
#ifndef SPU_STUB_SIMD_INTRINSICS_H
#define SPU_STUB_SIMD_INTRINSICS_H

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#if defined(__aarch64__)
#include <arm_neon.h>
#endif

#define SPU_STUB_REGISTER_IMAGE 1

typedef unsigned char  vec_uchar16 __attribute__((vector_size(16)));
typedef signed char    vec_char16  __attribute__((vector_size(16)));
typedef unsigned short vec_ushort8 __attribute__((vector_size(16)));
typedef short          vec_short8  __attribute__((vector_size(16)));
typedef unsigned int   vec_uint4   __attribute__((vector_size(16)));
typedef int            vec_int4    __attribute__((vector_size(16)));

/* the operands of a lane-wise intrinsic: one vector type */
#define STUB_SAME(a, b) _Static_assert(__builtin_types_compatible_p(__typeof__(a), __typeof__(b)), \
                                       "SPU stand-in (simd): operands of different vector types")

/* ---- the register image and host lanes ------------------------------------------------------------------------- */

/* a halfword vector's bytes turned within each lane: register image <-> host lanes (its own inverse) */
static inline vec_ushort8 stub_h(vec_ushort8 v)
{
	return (vec_ushort8)__builtin_shufflevector((vec_uchar16)v, (vec_uchar16)v, 1, 0, 3, 2, 5, 4, 7, 6, 9, 8, 11, 10, 13, 12, 15, 14);
}

static inline vec_uint4 stub_w(vec_uint4 v)
{
	return (vec_uint4)__builtin_shufflevector((vec_uchar16)v, (vec_uchar16)v, 3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8, 15, 14, 13, 12);
}

/* ---- splats: every lane the scalar (big-endian in its lane) ---------------------------------------------------- */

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
	const unsigned short s = __builtin_bswap16(x);

	return (vec_ushort8){ s, s, s, s, s, s, s, s };
}

static inline vec_short8 stub_splats_s16(short x)
{
	return (vec_short8)stub_splats_u16((unsigned short)x);
}

static inline vec_uint4 stub_splats_u32(unsigned int x)
{
	const unsigned int s = __builtin_bswap32(x);

	return (vec_uint4){ s, s, s, s };
}

static inline vec_int4 stub_splats_s32(int x)
{
	return (vec_int4)stub_splats_u32((unsigned int)x);
}

#define spu_splats(x) _Generic((x), unsigned char: stub_splats_u8, char: stub_splats_u8, signed char: stub_splats_s8, \
                               unsigned short: stub_splats_u16, short: stub_splats_s16, unsigned int: stub_splats_u32,  \
                               int: stub_splats_s32)(x)

/* the second operand of a vector-and-scalar form (the SPU's immediate forms): a vector of a's type, or a scalar made
   one of a's lane type */
static inline vec_uchar16 stub_v8_id(vec_uchar16 v) { return v; }
static inline vec_uchar16 stub_v8_sc(int x) { return stub_splats_u8((unsigned char)x); }
static inline vec_char16 stub_vs8_id(vec_char16 v) { return v; }
static inline vec_char16 stub_vs8_sc(int x) { return stub_splats_s8((signed char)x); }
static inline vec_ushort8 stub_v16_id(vec_ushort8 v) { return v; }
static inline vec_ushort8 stub_v16_sc(int x) { return stub_splats_u16((unsigned short)x); }
static inline vec_short8 stub_vs16_id(vec_short8 v) { return v; }
static inline vec_short8 stub_vs16_sc(int x) { return stub_splats_s16((short)x); }
static inline vec_uint4 stub_v32_id(vec_uint4 v) { return v; }
static inline vec_uint4 stub_v32_sc(unsigned int x) { return stub_splats_u32(x); }
static inline vec_int4 stub_vs32_id(vec_int4 v) { return v; }
static inline vec_int4 stub_vs32_sc(int x) { return stub_splats_s32(x); }
#define STUB_AS(a, b) _Generic((a),                                                                                  \
	vec_uchar16: _Generic((b), vec_uchar16: stub_v8_id, default: stub_v8_sc),                                         \
	vec_char16: _Generic((b), vec_char16: stub_vs8_id, default: stub_vs8_sc),                                         \
	vec_ushort8: _Generic((b), vec_ushort8: stub_v16_id, default: stub_v16_sc),                                       \
	vec_short8: _Generic((b), vec_short8: stub_vs16_id, default: stub_vs16_sc),                                       \
	vec_uint4: _Generic((b), vec_uint4: stub_v32_id, default: stub_v32_sc),                                           \
	vec_int4: _Generic((b), vec_int4: stub_vs32_id, default: stub_vs32_sc))(b)

/* ---- bitwise: on the bytes ---------------------------------------------------------------------------------------- */

#define spu_and(a, b)  ({ __typeof__(a) a_ = (a); (__typeof__(a))(a_ & STUB_AS(a_, b)); })
#define spu_or(a, b)   ({ __typeof__(a) a_ = (a); (__typeof__(a))(a_ | STUB_AS(a_, b)); })
#define spu_xor(a, b)  ({ __typeof__(a) a_ = (a); (__typeof__(a))(a_ ^ STUB_AS(a_, b)); })
#define spu_andc(a, b) ({ STUB_SAME(a, b); (__typeof__(a))((a) & ~(b)); })
#define spu_nor(a, b)  ({ STUB_SAME(a, b); (__typeof__(a))~((a) | (b)); })

/* bits of m set: b's, else a's (selb: bitwise; m of the same size, any lane type) */
#define spu_sel(a, b, m) ({ STUB_SAME(a, b); _Static_assert(sizeof(m) == 16, "SPU stand-in (simd): spu_sel mask"); \
                            __typeof__(a) m_ = (__typeof__(a))(m); (__typeof__(a))(((a) & ~m_) | ((b) & m_)); })

/* ---- lane-wise arithmetic (modulo the lane width) ---------------------------------------------------------------- */

static inline vec_ushort8 stub_add_u16(vec_ushort8 a, vec_ushort8 b) { return stub_h(stub_h(a) + stub_h(b)); }
static inline vec_short8 stub_add_s16(vec_short8 a, vec_short8 b) { return (vec_short8)stub_add_u16((vec_ushort8)a, (vec_ushort8)b); }
static inline vec_uint4 stub_add_u32(vec_uint4 a, vec_uint4 b) { return stub_w(stub_w(a) + stub_w(b)); }
static inline vec_int4 stub_add_s32(vec_int4 a, vec_int4 b) { return (vec_int4)stub_add_u32((vec_uint4)a, (vec_uint4)b); }
static inline vec_ushort8 stub_sub_u16(vec_ushort8 a, vec_ushort8 b) { return stub_h(stub_h(a) - stub_h(b)); }
static inline vec_short8 stub_sub_s16(vec_short8 a, vec_short8 b) { return (vec_short8)stub_sub_u16((vec_ushort8)a, (vec_ushort8)b); }
static inline vec_uint4 stub_sub_u32(vec_uint4 a, vec_uint4 b) { return stub_w(stub_w(a) - stub_w(b)); }
static inline vec_int4 stub_sub_s32(vec_int4 a, vec_int4 b) { return (vec_int4)stub_sub_u32((vec_uint4)a, (vec_uint4)b); }
/* (the SPU has no byte add or subtract: spu_add / spu_sub of bytes do not compile here either) */
#define spu_add(a, b) ({ __typeof__(a) a_ = (a); _Generic(a_, vec_ushort8: stub_add_u16, vec_short8: stub_add_s16, \
                         vec_uint4: stub_add_u32, vec_int4: stub_add_s32)(a_, STUB_AS(a_, b)); })
#define spu_sub(a, b) ({ __typeof__(a) a_ = (a); _Generic(a_, vec_ushort8: stub_sub_u16, vec_short8: stub_sub_s16, \
                         vec_uint4: stub_sub_u32, vec_int4: stub_sub_s32)(a_, STUB_AS(a_, b)); })

/* mpya: per word, the product of the odd (low) halfwords plus c; mpyhha: of the even (high) ones. Signed 16 x 16 bits */
static inline vec_int4 spu_madd(vec_short8 a, vec_short8 b, vec_int4 c)
{
	const vec_short8 ah = (vec_short8)stub_h((vec_ushort8)a), bh = (vec_short8)stub_h((vec_ushort8)b);
	const vec_int4 x = __builtin_convertvector(__builtin_shufflevector(ah, ah, 1, 3, 5, 7), vec_int4);
	const vec_int4 y = __builtin_convertvector(__builtin_shufflevector(bh, bh, 1, 3, 5, 7), vec_int4);

	return (vec_int4)stub_w((vec_uint4)(x * y) + stub_w((vec_uint4)c));
}

static inline vec_int4 spu_mhhadd(vec_short8 a, vec_short8 b, vec_int4 c)
{
	const vec_short8 ah = (vec_short8)stub_h((vec_ushort8)a), bh = (vec_short8)stub_h((vec_ushort8)b);
	const vec_int4 x = __builtin_convertvector(__builtin_shufflevector(ah, ah, 0, 2, 4, 6), vec_int4);
	const vec_int4 y = __builtin_convertvector(__builtin_shufflevector(bh, bh, 0, 2, 4, 6), vec_int4);

	return (vec_int4)stub_w((vec_uint4)(x * y) + stub_w((vec_uint4)c));
}

/* mpy / mpyhh: per word, the signed product of the odd (low) / even (high) halfwords */
static inline vec_int4 spu_mulo(vec_short8 a, vec_short8 b)
{
	return spu_madd(a, b, (vec_int4){ 0, 0, 0, 0 });
}

static inline vec_int4 spu_mule(vec_short8 a, vec_short8 b)
{
	return spu_mhhadd(a, b, (vec_int4){ 0, 0, 0, 0 });
}

/* avgb: (a + b + 1) >> 1; absdb: |a - b| (bytes, unsigned) */
static inline vec_uchar16 spu_avg(vec_uchar16 a, vec_uchar16 b)
{
	return (a | b) - ((a ^ b) >> 1);
}

static inline vec_uchar16 spu_absd(vec_uchar16 a, vec_uchar16 b)
{
	const vec_uchar16 m = (vec_uchar16)(a > b);

	return ((a - b) & m) | ((b - a) & ~m);
}

/* sumb: per word, the high halfword the sum of b's four bytes, the low one a's */
static inline vec_ushort8 spu_sumb(vec_uchar16 a, vec_uchar16 b)
{
	vec_ushort8 r;

	for (int i = 0; i < 4; i++) {
		r[2 * i] = __builtin_bswap16((unsigned short)(b[4 * i] + b[4 * i + 1] + b[4 * i + 2] + b[4 * i + 3]));
		r[2 * i + 1] = __builtin_bswap16((unsigned short)(a[4 * i] + a[4 * i + 1] + a[4 * i + 2] + a[4 * i + 3]));
	}
	return r;
}

/* xsbh: the odd bytes (the low byte of every halfword), sign-extended to halfwords */
static inline vec_short8 stub_extend_b(vec_char16 a)
{
	const vec_short8 h = __builtin_convertvector(__builtin_shufflevector(a, a, 1, 3, 5, 7, 9, 11, 13, 15), vec_short8);

	return (vec_short8)stub_h((vec_ushort8)h);
}

/* xshw: the odd halfwords (the low half of every word), sign-extended to words */
static inline vec_int4 stub_extend_h(vec_short8 a)
{
	const vec_short8 ah = (vec_short8)stub_h((vec_ushort8)a);
	const vec_int4 w = __builtin_convertvector(__builtin_shufflevector(ah, ah, 1, 3, 5, 7), vec_int4);

	return (vec_int4)stub_w((vec_uint4)w);
}
#define spu_extend(a) _Generic((a), vec_char16: stub_extend_b, vec_short8: stub_extend_h)(a)

/* ---- compares: all ones where true (the mask is the same in either byte order) --------------------------------- */

static inline vec_uchar16 stub_cgt_u8(vec_uchar16 a, vec_uchar16 b) { return (vec_uchar16)(a > b); }
static inline vec_uchar16 stub_cgt_s8(vec_char16 a, vec_char16 b) { return (vec_uchar16)(a > b); }
static inline vec_ushort8 stub_cgt_u16(vec_ushort8 a, vec_ushort8 b) { return (vec_ushort8)(stub_h(a) > stub_h(b)); }
static inline vec_ushort8 stub_cgt_s16(vec_short8 a, vec_short8 b)
{
	return (vec_ushort8)((vec_short8)stub_h((vec_ushort8)a) > (vec_short8)stub_h((vec_ushort8)b));
}
static inline vec_uint4 stub_cgt_u32(vec_uint4 a, vec_uint4 b) { return (vec_uint4)(stub_w(a) > stub_w(b)); }
static inline vec_uint4 stub_cgt_s32(vec_int4 a, vec_int4 b) { return (vec_uint4)((vec_int4)stub_w((vec_uint4)a) > (vec_int4)stub_w((vec_uint4)b)); }
#define spu_cmpgt(a, b) ({ __typeof__(a) a_ = (a); _Generic(a_, vec_uchar16: stub_cgt_u8, vec_char16: stub_cgt_s8,           \
                           vec_ushort8: stub_cgt_u16, vec_short8: stub_cgt_s16, vec_uint4: stub_cgt_u32,                     \
                           vec_int4: stub_cgt_s32)(a_, STUB_AS(a_, b)); })

static inline vec_uchar16 stub_ceq_u8(vec_uchar16 a, vec_uchar16 b) { return (vec_uchar16)(a == b); }
static inline vec_uchar16 stub_ceq_s8(vec_char16 a, vec_char16 b) { return (vec_uchar16)(a == b); }
static inline vec_ushort8 stub_ceq_u16(vec_ushort8 a, vec_ushort8 b) { return (vec_ushort8)(a == b); }
static inline vec_ushort8 stub_ceq_s16(vec_short8 a, vec_short8 b) { return (vec_ushort8)(a == b); }
static inline vec_uint4 stub_ceq_u32(vec_uint4 a, vec_uint4 b) { return (vec_uint4)(a == b); }
static inline vec_uint4 stub_ceq_s32(vec_int4 a, vec_int4 b) { return (vec_uint4)(a == b); }
#define spu_cmpeq(a, b) ({ __typeof__(a) a_ = (a); _Generic(a_, vec_uchar16: stub_ceq_u8, vec_char16: stub_ceq_s8,           \
                           vec_ushort8: stub_ceq_u16, vec_short8: stub_ceq_s16, vec_uint4: stub_ceq_u32,                     \
                           vec_int4: stub_ceq_s32)(a_, STUB_AS(a_, b)); })

/* ---- shifts within lanes (a scalar count, as the kernels give it) ------------------------------------------------ */

/* rotmah / rotma: arithmetic right by (-n) mod 32 (halfwords) / 64 (words) bits; from the lane width on, the sign */
static inline vec_short8 stub_rlmaska_s16(vec_short8 a, int n)
{
	const int s = (-n) & 31;

	return (vec_short8)stub_h((vec_ushort8)((vec_short8)stub_h((vec_ushort8)a) >> (s > 15 ? 15 : s)));
}
static inline vec_ushort8 stub_rlmaska_u16(vec_ushort8 a, int n) { return (vec_ushort8)stub_rlmaska_s16((vec_short8)a, n); }
static inline vec_int4 stub_rlmaska_s32(vec_int4 a, int n)
{
	const int s = (-n) & 63;

	return (vec_int4)stub_w((vec_uint4)((vec_int4)stub_w((vec_uint4)a) >> (s > 31 ? 31 : s)));
}
static inline vec_uint4 stub_rlmaska_u32(vec_uint4 a, int n) { return (vec_uint4)stub_rlmaska_s32((vec_int4)a, n); }
#define spu_rlmaska(a, n) _Generic((a), vec_short8: stub_rlmaska_s16, vec_ushort8: stub_rlmaska_u16, vec_int4: stub_rlmaska_s32, \
                                   vec_uint4: stub_rlmaska_u32)((a), (int)(n))

/* rotmh / rotm: logical right by (-n) mod 32 / 64 bits; from the lane width on, 0 */
static inline vec_ushort8 stub_rlmask_u16(vec_ushort8 a, int n)
{
	const int s = (-n) & 31;

	return s > 15 ? (vec_ushort8){ 0 } : stub_h(stub_h(a) >> s);
}
static inline vec_short8 stub_rlmask_s16(vec_short8 a, int n) { return (vec_short8)stub_rlmask_u16((vec_ushort8)a, n); }
static inline vec_uint4 stub_rlmask_u32(vec_uint4 a, int n)
{
	const int s = (-n) & 63;

	return s > 31 ? (vec_uint4){ 0 } : stub_w(stub_w(a) >> s);
}
static inline vec_int4 stub_rlmask_s32(vec_int4 a, int n) { return (vec_int4)stub_rlmask_u32((vec_uint4)a, n); }
#define spu_rlmask(a, n) _Generic((a), vec_ushort8: stub_rlmask_u16, vec_short8: stub_rlmask_s16, vec_uint4: stub_rlmask_u32, \
                                  vec_int4: stub_rlmask_s32)((a), (int)(n))

/* shlh / shl: left by n mod 32 / 64 bits; from the lane width on, 0 */
static inline vec_ushort8 stub_sl_u16(vec_ushort8 a, int n)
{
	const int s = n & 31;

	return s > 15 ? (vec_ushort8){ 0 } : stub_h(stub_h(a) << s);
}
static inline vec_short8 stub_sl_s16(vec_short8 a, int n) { return (vec_short8)stub_sl_u16((vec_ushort8)a, n); }
static inline vec_uint4 stub_sl_u32(vec_uint4 a, int n)
{
	const int s = n & 63;

	return s > 31 ? (vec_uint4){ 0 } : stub_w(stub_w(a) << s);
}
static inline vec_int4 stub_sl_s32(vec_int4 a, int n) { return (vec_int4)stub_sl_u32((vec_uint4)a, n); }
#define spu_sl(a, n) _Generic((a), vec_ushort8: stub_sl_u16, vec_short8: stub_sl_s16, vec_uint4: stub_sl_u32, \
                              vec_int4: stub_sl_s32)((a), (int)(n))

/* ---- bytes across the quadword ----------------------------------------------------------------------------------- */

/* byte i of the result: byte idx[i] of a (0..15), 0 for any other idx */
static inline vec_uchar16 stub_tbl1(vec_uchar16 a, vec_uchar16 idx)
{
#if defined(__aarch64__)
	return (vec_uchar16)vqtbl1q_u8((uint8x16_t)a, (uint8x16_t)idx);
#else
	vec_uchar16 r;

	for (int i = 0; i < 16; i++)
		r[i] = idx[i] < 16 ? a[idx[i]] : 0;
	return r;
#endif
}

/* shufb: pattern byte p < 0x80 picks byte p & 31 of a:b; 10xxxxxx gives 0x00, 110xxxxx 0xFF, 111xxxxx 0x80 */
static inline vec_uchar16 stub_shufb(vec_uchar16 a, vec_uchar16 b, vec_uchar16 p)
{
	const vec_uchar16 m80 = (vec_uchar16)(p >= 0x80), mc0 = (vec_uchar16)(p >= 0xC0), me0 = (vec_uchar16)(p >= 0xE0);
	const vec_uchar16 special = (mc0 & ~me0) | (me0 & 0x80);
#if defined(__aarch64__)
	const uint8x16x2_t t = { { (uint8x16_t)a, (uint8x16_t)b } };
	const vec_uchar16 r = (vec_uchar16)vqtbl2q_u8(t, (uint8x16_t)(p & 0x1F));
#else
	vec_uchar16 r;

	for (int i = 0; i < 16; i++)
		r[i] = (p[i] & 16) ? b[p[i] & 15] : a[p[i] & 15];
#endif
	return (r & ~m80) | (special & m80);
}
#define spu_shuffle(a, b, p) ({ STUB_SAME(a, b); _Static_assert(__builtin_types_compatible_p(__typeof__(p), vec_uchar16), \
                                "SPU stand-in (simd): spu_shuffle pattern"); \
                                (__typeof__(a))stub_shufb((vec_uchar16)(a), (vec_uchar16)(b), (p)); })

static const vec_uchar16 stub_iota = { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15 };

/* rotqby: rotated left by n mod 16 bytes */
#define spu_rlqwbyte(a, n) ({ __typeof__(a) a_ = (a); _Static_assert(sizeof(a_) == 16, "SPU stand-in (simd): spu_rlqwbyte"); \
                              (__typeof__(a))stub_tbl1((vec_uchar16)a_, (stub_iota + (unsigned char)(n)) & 15); })
/* shlqby: left by n mod 32 bytes, zeros in; from 16 on, 0 */
#define spu_slqwbyte(a, n) ({ __typeof__(a) a_ = (a); _Static_assert(sizeof(a_) == 16, "SPU stand-in (simd): spu_slqwbyte"); \
                              (__typeof__(a))stub_tbl1((vec_uchar16)a_, stub_iota + (unsigned char)((n) & 31)); })
/* rotqmby: right by (-n) mod 32 bytes, zeros in; from 16 on, 0 */
#define spu_rlmaskqwbyte(a, n) ({ __typeof__(a) a_ = (a); _Static_assert(sizeof(a_) == 16, "SPU stand-in (simd): spu_rlmaskqwbyte"); \
                                  (__typeof__(a))stub_tbl1((vec_uchar16)a_, stub_iota - (unsigned char)((-(n)) & 31)); })

/* fsmb: byte i all ones when bit 15 - i of m is set */
static inline vec_uchar16 spu_maskb(unsigned short m)
{
	static const vec_uchar16 bit = { 0x80, 0x40, 0x20, 0x10, 8, 4, 2, 1, 0x80, 0x40, 0x20, 0x10, 8, 4, 2, 1 };
	const vec_uchar16 hi = stub_splats_u8((unsigned char)(m >> 8)), lo = stub_splats_u8((unsigned char)m);
	const vec_uchar16 v = __builtin_shufflevector(hi, lo, 0, 1, 2, 3, 4, 5, 6, 7, 24, 25, 26, 27, 28, 29, 30, 31);

	return (vec_uchar16)((v & bit) != 0);
}

/* gbb: the low bit of every byte, byte 0's highest, into the preferred word; the other words 0 */
static inline vec_uint4 stub_gather_u8(vec_uchar16 a)
{
	unsigned int m = 0;

	for (int i = 0; i < 16; i++)
		m = m << 1 | (a[i] & 1u);
	return (vec_uint4){ __builtin_bswap32(m), 0, 0, 0 };
}
#define spu_gather(a) _Generic((a), vec_uchar16: stub_gather_u8)(a)

/* ---- one lane: element i in the SPU's numbering (big-endian) ---------------------------------------------------- */

static inline unsigned char stub_ext_u8(vec_uchar16 v, int i) { return v[i & 15]; }
static inline signed char stub_ext_s8(vec_char16 v, int i) { return v[i & 15]; }
static inline unsigned short stub_ext_u16(vec_ushort8 v, int i) { return __builtin_bswap16(v[i & 7]); }
static inline short stub_ext_s16(vec_short8 v, int i) { return (short)__builtin_bswap16((unsigned short)v[i & 7]); }
static inline unsigned int stub_ext_u32(vec_uint4 v, int i) { return __builtin_bswap32(v[i & 3]); }
static inline int stub_ext_s32(vec_int4 v, int i) { return (int)__builtin_bswap32((unsigned int)v[i & 3]); }
#define spu_extract(v, i) _Generic((v), vec_uchar16: stub_ext_u8, vec_char16: stub_ext_s8, vec_ushort8: stub_ext_u16,        \
                                   vec_short8: stub_ext_s16, vec_uint4: stub_ext_u32, vec_int4: stub_ext_s32)((v), (int)(i))

static inline vec_uchar16 stub_ins_u8(int x, vec_uchar16 v, int i) { v[i & 15] = (unsigned char)x; return v; }
static inline vec_char16 stub_ins_s8(int x, vec_char16 v, int i) { v[i & 15] = (signed char)x; return v; }
static inline vec_ushort8 stub_ins_u16(int x, vec_ushort8 v, int i) { v[i & 7] = __builtin_bswap16((unsigned short)x); return v; }
static inline vec_short8 stub_ins_s16(int x, vec_short8 v, int i) { v[i & 7] = (short)__builtin_bswap16((unsigned short)x); return v; }
static inline vec_uint4 stub_ins_u32(unsigned int x, vec_uint4 v, int i) { v[i & 3] = __builtin_bswap32(x); return v; }
static inline vec_int4 stub_ins_s32(int x, vec_int4 v, int i) { v[i & 3] = (int)__builtin_bswap32((unsigned int)x); return v; }
#define spu_insert(x, v, i) _Generic((v), vec_uchar16: stub_ins_u8, vec_char16: stub_ins_s8, vec_ushort8: stub_ins_u16,      \
                                     vec_short8: stub_ins_s16, vec_uint4: stub_ins_u32, vec_int4: stub_ins_s32)((x), (v), (int)(i))

/* a scalar into lane i (the preferred slot for i = 0); the other lanes are undefined on the SPU, 0 here */
#define spu_promote(x, i) _Generic((x), unsigned char: stub_ins_u8((x), (vec_uchar16){ 0 }, (int)(i)),                       \
                                   signed char: stub_ins_s8((x), (vec_char16){ 0 }, (int)(i)),                               \
                                   unsigned short: stub_ins_u16((x), (vec_ushort8){ 0 }, (int)(i)),                          \
                                   short: stub_ins_s16((x), (vec_short8){ 0 }, (int)(i)),                                    \
                                   unsigned int: stub_ins_u32((unsigned int)(x), (vec_uint4){ 0 }, (int)(i)),                \
                                   int: stub_ins_s32((int)(x), (vec_int4){ 0 }, (int)(i)))

/* ---- what the kernels write through macros (see the head of this file) ----------------------------------------- */

/* a halfword a vector load reads: stored big-endian */
#define SPU_HALF_ST(x) ((int16_t)__builtin_bswap16((uint16_t)(int16_t)(x)))

/* a local store address in a word lane: its distance from an object of this program (the simulated local store's
   statics lie within a few MB of it), checked */
static uint8_t stub_ls_anchor __attribute__((aligned(16), unused));

static inline uint32_t stub_ls_word(const void *p)
{
	const intptr_t d = (intptr_t)((uintptr_t)p - (uintptr_t)&stub_ls_anchor);

	if (d != (intptr_t)(int32_t)d) {
		fprintf(stderr, "SPU stand-in (simd): %p is no local store address here (more than 2 GB from the program's data)\n", p);
		abort();
	}
	return (uint32_t)d;
}
#define SPU_LS_WORD(p) stub_ls_word(p)
#define SPU_LS_PTR(w)  ((uint8_t *)((uintptr_t)&stub_ls_anchor + (intptr_t)(int32_t)(w)))

#endif
