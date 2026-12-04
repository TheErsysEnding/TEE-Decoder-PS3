/* TEE HEVC SPU Test - spu_entropy: the quadword helpers of the entropy program's SPU build (hevc_nb.h's window
   backend, hevc_bs.c, hevc_mv.c and hevc_ctu.c with HEVC_SPU). On the SPU each is one or two instructions (the
   intrinsics); on the Mac simulation (hevc/mac/spu_stub's stand-in vec_uchar16 / vec_uint4: lanes hold the SPU's lane
   values in the SPU's lane order) they are written out lane by lane, with the SPU's big-endian register wherever bytes
   cross lanes, so that the same code gives the same bytes on both machines. Names are spe_* (the stand-in header may
   grow its own spu_* for other programs).

   Types: spe_u8 (16 bytes), spe_u16 (8 halfwords), spe_u32 (4 words; = vec_uint4). Lane-wise arithmetic and logic
   may use C's operators on these types (both compilers implement them lane by lane); comparisons, selects, shuffles,
   quadword shifts, gathers and lane-width changes go through the helpers below. */
#ifndef SPE_SIMD_H
#define SPE_SIMD_H

#include <stdint.h>
#include <spu_intrinsics.h>

/* (may_alias: the program reads and writes structures - motion entries, records, the f4 map - as quadwords; GCC's
   type-based alias analysis would otherwise let it move a quadword access past a field access of the same bytes) */
typedef vec_uchar16 spe_u8 __attribute__((may_alias));
typedef vec_uint4 spe_u32 __attribute__((may_alias));

#ifdef __SPU__
typedef vec_ushort8 spe_u16 __attribute__((may_alias));

#define SPE_INLINE static inline __attribute__((always_inline, unused))

SPE_INLINE spe_u8 spe_splat8(unsigned v) { return spu_splats((unsigned char)v); }
SPE_INLINE spe_u16 spe_splat16(unsigned v) { return spu_splats((unsigned short)v); }
SPE_INLINE spe_u32 spe_splat32(uint32_t v) { return spu_splats(v); }
/* lane-width changes: the register's bytes stay */
SPE_INLINE spe_u8 spe_u8_of16(spe_u16 v) { return (spe_u8)v; }
SPE_INLINE spe_u8 spe_u8_of32(spe_u32 v) { return (spe_u8)v; }
SPE_INLINE spe_u16 spe_u16_of8(spe_u8 v) { return (spe_u16)v; }
SPE_INLINE spe_u32 spe_u32_of8(spe_u8 v) { return (spe_u32)v; }
SPE_INLINE spe_u32 spe_u32_of16(spe_u16 v) { return (spe_u32)v; }
SPE_INLINE spe_u16 spe_u16_of32(spe_u32 v) { return (spe_u16)v; }
/* comparisons: all ones where true */
SPE_INLINE spe_u8 spe_ceq8(spe_u8 a, spe_u8 b) { return spu_cmpeq(a, b); }
SPE_INLINE spe_u8 spe_cgt8u(spe_u8 a, spe_u8 b) { return spu_cmpgt(a, b); }            /* unsigned */
SPE_INLINE spe_u16 spe_ceq16(spe_u16 a, spe_u16 b) { return spu_cmpeq(a, b); }
SPE_INLINE spe_u16 spe_cgt16u(spe_u16 a, spe_u16 b) { return spu_cmpgt(a, b); }         /* unsigned */
SPE_INLINE spe_u32 spe_ceq32(spe_u32 a, spe_u32 b) { return spu_cmpeq(a, b); }
SPE_INLINE spe_u32 spe_cgt32u(spe_u32 a, spe_u32 b) { return spu_cmpgt(a, b); }
/* bits of m set: b's, else a's */
SPE_INLINE spe_u8 spe_sel8(spe_u8 a, spe_u8 b, spe_u8 m) { return spu_sel(a, b, m); }
SPE_INLINE spe_u16 spe_sel16(spe_u16 a, spe_u16 b, spe_u16 m) { return spu_sel(a, b, m); }
SPE_INLINE spe_u32 spe_sel32(spe_u32 a, spe_u32 b, spe_u32 m) { return spu_sel(a, b, m); }
/* shufb */
SPE_INLINE spe_u8 spe_shuf(spe_u8 a, spe_u8 b, spe_u8 p) { return spu_shuffle(a, b, p); }
/* the quadword rotated left by n bytes; shifted left (zeros in) by n bytes; shifted right by n bytes (n < 16) */
SPE_INLINE spe_u8 spe_rotq(spe_u8 v, int n) { return spu_rlqwbyte(v, n); }
SPE_INLINE spe_u8 spe_shlq(spe_u8 v, int n) { return spu_slqwbyte(v, n); }
SPE_INLINE spe_u8 spe_shrq(spe_u8 v, int n) { return spu_rlmaskqwbyte(v, -n); }
/* the low bit of every byte: bit 15 - i of the result for byte i (gbb) */
SPE_INLINE uint32_t spe_gather8(spe_u8 v) { return spu_extract(spu_gather(v), 0); }
/* byte i all ones when bit 15 - i of m is set (fsmb); word i when bit 3 - i is set (fsm); halfword i: bit 7 - i */
SPE_INLINE spe_u8 spe_maskb(uint32_t m) { return spu_maskb((unsigned short)m); }
SPE_INLINE spe_u32 spe_maskw(uint32_t m) { return spu_maskw(m); }
SPE_INLINE spe_u16 spe_maskh(uint32_t m) { return spu_maskh(m); }
/* the low bit of every halfword: bit 7 - i of the result for halfword i (gbh) */
SPE_INLINE uint32_t spe_gather16(spe_u16 v) { return spu_extract(spu_gather(v), 0); }
/* scalars (the preferred slot): selb (bits of m set: b's, else a's) and the unsigned a < b as all ones / zero, one
   instruction each (C's (a & ~m) | (b & m) and 0 - (a < b) take three or four) */
SPE_INLINE uint32_t spe_sel(uint32_t a, uint32_t b, uint32_t m)
{
	return spu_extract(spu_sel(spu_promote(a, 0), spu_promote(b, 0), spu_promote(m, 0)), 0);
}
SPE_INLINE uint32_t spe_ltu(uint32_t a, uint32_t b) { return spu_extract(spu_cmpgt(spu_promote(b, 0), spu_promote(a, 0)), 0); }
/* the low 16 bits of a times the low 16 bits of b (mpyu; C's 32-bit multiply takes five instructions) */
SPE_INLINE uint32_t spe_mulu16(uint32_t a, uint32_t b)
{
	return spu_extract((vec_uint4)spu_mulo((vec_ushort8)spu_promote(a, 0), (vec_ushort8)spu_promote(b, 0)), 0);
}
/* the preferred word */
SPE_INLINE uint32_t spe_word0(spe_u32 v) { return spu_extract(v, 0); }
SPE_INLINE spe_u32 spe_promote32(uint32_t v) { return spu_promote(v, 0); }
/* the word of the preferred slot after the quadword rotated left by n bytes (n a multiple of 4 for a whole word) */
SPE_INLINE uint32_t spe_word_at(spe_u32 v, int n) { return spu_extract(spu_rlqwbyte(v, n), 0); }
SPE_INLINE uint32_t spe_byte(spe_u8 v, int i) { return spu_extract(spu_rlqwbyte((spe_u32)v, i - 3), 0) & 0xFF; }
/* word lanes shifted by the counts of n's lanes, as shl / rotm do it: counts 32 .. 63 give 0 */
SPE_INLINE spe_u32 spe_shl32(spe_u32 v, spe_u32 n) { return spu_sl(v, n); }
SPE_INLINE spe_u32 spe_shr32(spe_u32 v, spe_u32 n) { return spu_rlmask(v, (vec_int4)(spe_splat32(0) - n)); }
/* the low 16 bits of every lane of a times those of b (mpyu) */
SPE_INLINE spe_u32 spe_mpyu32(spe_u32 a, spe_u32 b) { return (spe_u32)spu_mulo((vec_ushort8)a, (vec_ushort8)b); }
/* the 128-bit register shifted left by n & 7 bits (shlqbi); by n bits, n = 0 .. 127 (shlqbybi, shlqbi); right by n
   bits, zeros in, n = 0 .. 127 (rotqmbybi by 7 - n: floor(n / 8) bytes, rotqmbi by -n: n % 8 bits) */
SPE_INLINE spe_u32 spe_shl128b(spe_u32 v, uint32_t n) { return spu_slqw(v, n); }
SPE_INLINE spe_u32 spe_shl128(spe_u32 v, uint32_t n) { return spu_slqw(spu_slqwbytebc(v, n), n); }
SPE_INLINE spe_u32 spe_shr128(spe_u32 v, uint32_t n)
{
	return spu_rlmaskqw(spu_rlmaskqwbytebc(v, (int)(7 - n)), -(int)n);
}

#else /* the Mac simulation */
typedef unsigned short spe_u16 __attribute__((vector_size(16), may_alias));

#define SPE_INLINE static inline __attribute__((unused))

SPE_INLINE spe_u8 spe_splat8(unsigned v)
{
	spe_u8 r;

	for (int i = 0; i < 16; i++)
		r[i] = (unsigned char)v;
	return r;
}

SPE_INLINE spe_u16 spe_splat16(unsigned v)
{
	spe_u16 r;

	for (int i = 0; i < 8; i++)
		r[i] = (unsigned short)v;
	return r;
}

SPE_INLINE spe_u32 spe_splat32(uint32_t v)
{
	return (spe_u32){ v, v, v, v };
}

SPE_INLINE spe_u8 spe_u8_of16(spe_u16 v)
{
	spe_u8 r;

	for (int i = 0; i < 8; i++) {
		r[2 * i] = (unsigned char)(v[i] >> 8);
		r[2 * i + 1] = (unsigned char)v[i];
	}
	return r;
}

SPE_INLINE spe_u8 spe_u8_of32(spe_u32 v)
{
	spe_u8 r;

	for (int i = 0; i < 4; i++)
		for (int k = 0; k < 4; k++)
			r[4 * i + k] = (unsigned char)(v[i] >> (24 - 8 * k));
	return r;
}

SPE_INLINE spe_u16 spe_u16_of8(spe_u8 v)
{
	spe_u16 r;

	for (int i = 0; i < 8; i++)
		r[i] = (unsigned short)(v[2 * i] << 8 | v[2 * i + 1]);
	return r;
}

SPE_INLINE spe_u32 spe_u32_of8(spe_u8 v)
{
	spe_u32 r;

	for (int i = 0; i < 4; i++)
		r[i] = (uint32_t)v[4 * i] << 24 | (uint32_t)v[4 * i + 1] << 16 | (uint32_t)v[4 * i + 2] << 8 | v[4 * i + 3];
	return r;
}

SPE_INLINE spe_u32 spe_u32_of16(spe_u16 v)
{
	return spe_u32_of8(spe_u8_of16(v));
}

SPE_INLINE spe_u16 spe_u16_of32(spe_u32 v)
{
	return spe_u16_of8(spe_u8_of32(v));
}

SPE_INLINE spe_u8 spe_ceq8(spe_u8 a, spe_u8 b)
{
	spe_u8 r;

	for (int i = 0; i < 16; i++)
		r[i] = a[i] == b[i] ? 0xFF : 0;
	return r;
}

SPE_INLINE spe_u8 spe_cgt8u(spe_u8 a, spe_u8 b)
{
	spe_u8 r;

	for (int i = 0; i < 16; i++)
		r[i] = a[i] > b[i] ? 0xFF : 0;
	return r;
}

SPE_INLINE spe_u16 spe_ceq16(spe_u16 a, spe_u16 b)
{
	spe_u16 r;

	for (int i = 0; i < 8; i++)
		r[i] = a[i] == b[i] ? 0xFFFF : 0;
	return r;
}

SPE_INLINE spe_u16 spe_cgt16u(spe_u16 a, spe_u16 b)
{
	spe_u16 r;

	for (int i = 0; i < 8; i++)
		r[i] = a[i] > b[i] ? 0xFFFF : 0;
	return r;
}

SPE_INLINE spe_u32 spe_ceq32(spe_u32 a, spe_u32 b)
{
	spe_u32 r;

	for (int i = 0; i < 4; i++)
		r[i] = a[i] == b[i] ? 0xFFFFFFFFu : 0;
	return r;
}

SPE_INLINE spe_u32 spe_cgt32u(spe_u32 a, spe_u32 b)
{
	spe_u32 r;

	for (int i = 0; i < 4; i++)
		r[i] = a[i] > b[i] ? 0xFFFFFFFFu : 0;
	return r;
}

SPE_INLINE spe_u8 spe_sel8(spe_u8 a, spe_u8 b, spe_u8 m)
{
	return (a & ~m) | (b & m);
}

SPE_INLINE spe_u16 spe_sel16(spe_u16 a, spe_u16 b, spe_u16 m)
{
	return (a & ~m) | (b & m);
}

SPE_INLINE spe_u32 spe_sel32(spe_u32 a, spe_u32 b, spe_u32 m)
{
	return (a & ~m) | (b & m);
}

SPE_INLINE spe_u8 spe_shuf(spe_u8 a, spe_u8 b, spe_u8 p)
{
	return spu_shuffle(a, b, p);                 /* (the stand-in's: byte vectors, the SPU's patterns) */
}

SPE_INLINE spe_u8 spe_rotq(spe_u8 v, int n)
{
	spe_u8 r;

	for (int i = 0; i < 16; i++)
		r[i] = v[(i + n) & 15];
	return r;
}

SPE_INLINE spe_u8 spe_shlq(spe_u8 v, int n)
{
	spe_u8 r;

	for (int i = 0; i < 16; i++)
		r[i] = i + (n & 31) < 16 ? v[i + (n & 31)] : 0;
	return r;
}

SPE_INLINE spe_u8 spe_shrq(spe_u8 v, int n)
{
	spe_u8 r;

	for (int i = 0; i < 16; i++)
		r[i] = i - (n & 31) >= 0 ? v[i - (n & 31)] : 0;
	return r;
}

SPE_INLINE uint32_t spe_gather8(spe_u8 v)
{
	uint32_t m = 0;

	for (int i = 0; i < 16; i++)
		m = m << 1 | (v[i] & 1);
	return m;
}

SPE_INLINE spe_u8 spe_maskb(uint32_t m)
{
	return spu_maskb((unsigned short)m);
}

SPE_INLINE spe_u32 spe_maskw(uint32_t m)
{
	spe_u32 r;

	for (int i = 0; i < 4; i++)
		r[i] = (m >> (3 - i)) & 1 ? 0xFFFFFFFFu : 0;
	return r;
}

SPE_INLINE spe_u16 spe_maskh(uint32_t m)
{
	spe_u16 r;

	for (int i = 0; i < 8; i++)
		r[i] = (m >> (7 - i)) & 1 ? 0xFFFF : 0;
	return r;
}

SPE_INLINE uint32_t spe_gather16(spe_u16 v)
{
	uint32_t m = 0;

	for (int i = 0; i < 8; i++)
		m = m << 1 | (v[i] & 1);
	return m;
}

SPE_INLINE uint32_t spe_sel(uint32_t a, uint32_t b, uint32_t m)
{
	return (a & ~m) | (b & m);
}

SPE_INLINE uint32_t spe_ltu(uint32_t a, uint32_t b)
{
	return a < b ? 0xFFFFFFFFu : 0;
}

SPE_INLINE uint32_t spe_mulu16(uint32_t a, uint32_t b)
{
	return (a & 0xFFFFu) * (b & 0xFFFFu);
}

SPE_INLINE uint32_t spe_word0(spe_u32 v)
{
	return v[0];
}

SPE_INLINE spe_u32 spe_promote32(uint32_t v)
{
	/* (the SPU leaves the other lanes undefined: here they get garbage, so that code relying on them differs) */
	return (spe_u32){ v, 0xA5C3E1F7u ^ v, 0x5A3C1E0Fu, ~v };
}

SPE_INLINE uint32_t spe_word_at(spe_u32 v, int n)
{
	return spe_u32_of8(spe_rotq(spe_u8_of32(v), n))[0];
}

SPE_INLINE uint32_t spe_byte(spe_u8 v, int i)
{
	return v[i & 15];
}

SPE_INLINE spe_u32 spe_shl32(spe_u32 v, spe_u32 n)
{
	spe_u32 r;

	for (int i = 0; i < 4; i++)
		r[i] = (n[i] & 63) >= 32 ? 0 : v[i] << (n[i] & 31);
	return r;
}

SPE_INLINE spe_u32 spe_shr32(spe_u32 v, spe_u32 n)
{
	spe_u32 r;

	for (int i = 0; i < 4; i++)
		r[i] = (n[i] & 63) >= 32 ? 0 : v[i] >> (n[i] & 31);
	return r;
}

SPE_INLINE spe_u32 spe_mpyu32(spe_u32 a, spe_u32 b)
{
	spe_u32 r;

	for (int i = 0; i < 4; i++)
		r[i] = (a[i] & 0xFFFFu) * (b[i] & 0xFFFFu);
	return r;
}

/* the SPU's 128-bit register: lane 0 its most significant word */
SPE_INLINE unsigned __int128 spe_u128_of(spe_u32 v)
{
	return (unsigned __int128)v[0] << 96 | (unsigned __int128)v[1] << 64 | (unsigned __int128)v[2] << 32 | v[3];
}

SPE_INLINE spe_u32 spe_of_u128(unsigned __int128 x)
{
	return (spe_u32){ (uint32_t)(x >> 96), (uint32_t)(x >> 64), (uint32_t)(x >> 32), (uint32_t)x };
}

SPE_INLINE spe_u32 spe_shl128b(spe_u32 v, uint32_t n)
{
	return (n & 7) ? spe_of_u128(spe_u128_of(v) << (n & 7)) : v;
}

SPE_INLINE spe_u32 spe_shl128(spe_u32 v, uint32_t n)
{
	/* (shlqbybi takes bits 24..28 of the count: bytes (n >> 3) & 31, 16 and more give 0; shlqbi n & 7 bits) */
	const uint32_t bytes = (n >> 3) & 31;
	const unsigned __int128 x = bytes >= 16 ? 0 : spe_u128_of(v) << (8 * bytes);

	return spe_of_u128((n & 7) ? x << (n & 7) : x);
}

SPE_INLINE spe_u32 spe_shr128(spe_u32 v, uint32_t n)
{
	/* (rotqmbybi by 7 - n: (0 - ((7 - n) >> 3)) & 31 bytes; rotqmbi by -n: n & 7 bits) */
	const uint32_t bytes = (0u - ((7u - n) >> 3)) & 31;
	const unsigned __int128 x = bytes >= 16 ? 0 : spe_u128_of(v) >> (8 * bytes);

	return spe_of_u128((n & 7) ? x >> (n & 7) : x);
}
#endif

/* ---- the same on both: built from the above ------------------------------------------------------------------- */
/* a byte mask of the bytes [lo, lo + n) (0 <= lo, n, lo + n <= 16) */
SPE_INLINE spe_u8 spe_bytes(int lo, int n)
{
	return spe_maskb(((0xFFFFu << (16 - n)) & 0xFFFFu) >> lo);
}

/* the 16 bytes at p (any alignment) */
SPE_INLINE spe_u8 spe_load_u(const uint8_t *p)
{
	const uintptr_t a = (uintptr_t)p;
	const spe_u8 *q = (const spe_u8 *)(a & ~(uintptr_t)15);
	const int o = (int)(a & 15);

	return o ? spe_sel8(spe_rotq(q[0], o), spe_rotq(q[1], o), spe_bytes(16 - o, o)) : q[0];
}

/* the first n bytes of v (0 < n <= 16) to p (any alignment); the bytes around them stay */
SPE_INLINE void spe_store_u(uint8_t *p, spe_u8 v, int n)
{
	const uintptr_t a = (uintptr_t)p;
	spe_u8 *q = (spe_u8 *)(a & ~(uintptr_t)15);
	const int o = (int)(a & 15);
	const spe_u8 r = spe_rotq(v, 16 - o);        /* byte i of v at byte (i + o) mod 16 */

	q[0] = spe_sel8(q[0], r, spe_bytes(o, n < 16 - o ? n : 16 - o));
	if (o + n > 16)
		q[1] = spe_sel8(q[1], r, spe_bytes(0, o + n - 16));
}

#endif
