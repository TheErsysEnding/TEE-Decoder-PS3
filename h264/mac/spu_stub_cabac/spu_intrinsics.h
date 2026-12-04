/* Mac stand-in for the few SPU intrinsics the CABAC parser uses, with the SPU's semantics: a quadword
   is 16 bytes in big-endian order, word 0 (the preferred slot) is bytes 0..3. Copied from TEE CABAC SPU Test for mac/spu_cabac_sim. */
#ifndef SPU_STUB_INTRINSICS_H
#define SPU_STUB_INTRINSICS_H

/* code that leans on the hardware (a quadword load ignores the address's low 4 bits) checks this */
#define SPU_STUB 1

#include <stdint.h>
#include <string.h>

typedef struct { uint8_t b[16]; } __attribute__((aligned(16))) vec_uint4;

static inline uint32_t stub_be32(const uint8_t *p)
{
	return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

static inline void stub_put32(uint8_t *p, uint32_t v)
{
	p[0] = (uint8_t)(v >> 24);
	p[1] = (uint8_t)(v >> 16);
	p[2] = (uint8_t)(v >> 8);
	p[3] = (uint8_t)v;
}

static inline vec_uint4 stub_vec4(uint32_t a, uint32_t b, uint32_t c, uint32_t d)
{
	vec_uint4 v;

	stub_put32(v.b, a);
	stub_put32(v.b + 4, b);
	stub_put32(v.b + 8, c);
	stub_put32(v.b + 12, d);
	return v;
}
#define VEC4(a, b, c, d) stub_vec4((a), (b), (c), (d))

static inline uint32_t spu_extract(vec_uint4 v, int i)
{
	return stub_be32(v.b + 4 * (i & 3));
}

/* the other slots are undefined on the SPU: here they get a pattern, so code that wrongly uses them
   shows up */
static inline vec_uint4 spu_promote(uint32_t x, int i)
{
	vec_uint4 v = stub_vec4(0xDEADBEEF, 0x5A5A5A5A, 0xA5A5A5A5, 0x01234567);

	stub_put32(v.b + 4 * (i & 3), x);
	return v;
}

static inline vec_uint4 spu_rlqwbyte(vec_uint4 v, int n)
{
	vec_uint4 r;

	for (int i = 0; i < 16; i++)
		r.b[i] = v.b[(i + n) & 15];
	return r;
}

#define STUB_WORDWISE(name, expr)                                     \
	static inline vec_uint4 name(vec_uint4 a, vec_uint4 b)            \
	{                                                                  \
		vec_uint4 r;                                                   \
		for (int i = 0; i < 4; i++) {                                  \
			uint32_t x = stub_be32(a.b + 4 * i), y = stub_be32(b.b + 4 * i); \
			stub_put32(r.b + 4 * i, (expr));                           \
		}                                                              \
		return r;                                                      \
	}
STUB_WORDWISE(spu_sub, x - y)
STUB_WORDWISE(spu_cmpgt, x > y ? 0xFFFFFFFFu : 0u)

static inline vec_uint4 spu_sel(vec_uint4 a, vec_uint4 b, vec_uint4 m)
{
	vec_uint4 r;

	for (int i = 0; i < 16; i++)
		r.b[i] = (uint8_t)((a.b[i] & ~m.b[i]) | (b.b[i] & m.b[i]));
	return r;
}

static inline vec_uint4 spu_cntlz(vec_uint4 a)
{
	vec_uint4 r;

	for (int i = 0; i < 4; i++) {
		uint32_t x = stub_be32(a.b + 4 * i);

		stub_put32(r.b + 4 * i, x ? (uint32_t)__builtin_clz(x) : 32u);
	}
	return r;
}

static inline vec_uint4 spu_sl(vec_uint4 a, uint32_t n)
{
	vec_uint4 r;

	for (int i = 0; i < 4; i++) {
		uint32_t x = stub_be32(a.b + 4 * i);

		stub_put32(r.b + 4 * i, (n & 63) >= 32 ? 0u : x << (n & 31));
	}
	return r;
}

static inline vec_uint4 spu_splats(uint32_t x)
{
	return stub_vec4(x, x, x, x);
}

/* byte-level operations for the macroblock layer (shufb patterns are 16-byte arrays) */
typedef struct { uint8_t b[16]; } __attribute__((aligned(16))) vec_uchar16;

static inline vec_uint4 spu_shuffle(vec_uint4 a, vec_uint4 b, vec_uchar16 p)
{
	vec_uint4 r;

	for (int i = 0; i < 16; i++) {
		uint8_t c = p.b[i];

		if (c >= 0xE0)
			r.b[i] = 0x80;
		else if (c >= 0xC0)
			r.b[i] = 0xFF;
		else if (c >= 0x80)
			r.b[i] = 0x00;
		else
			r.b[i] = (c & 16) ? b.b[c & 15] : a.b[c & 15];
	}
	return r;
}

static inline vec_uint4 spu_or(vec_uint4 a, vec_uint4 b)
{
	vec_uint4 r;

	for (int i = 0; i < 16; i++)
		r.b[i] = a.b[i] | b.b[i];
	return r;
}

/* count <= 0: shift right (towards higher byte numbers) by -count bytes, zeros in */
static inline vec_uint4 spu_rlmaskqwbyte(vec_uint4 a, int count)
{
	vec_uint4 r;
	int n = -count;

	for (int i = 0; i < 16; i++)
		r.b[i] = (n >= 0 && n < 16 && i - n >= 0) ? a.b[i - n] : 0;
	return r;
}

#endif
