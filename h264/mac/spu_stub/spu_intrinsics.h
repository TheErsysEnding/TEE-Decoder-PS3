/* Mac stand-in for the SPU intrinsics the pixel test's SPU program uses (only mac/pixel_spu_sim).
   Quadwords are 16 bytes in big-endian order like on the SPU. */
#ifndef SPU_STUB_INTRINSICS_H
#define SPU_STUB_INTRINSICS_H

#include <stdint.h>
#include <string.h>

typedef struct { uint8_t b[16]; } __attribute__((aligned(16))) vec_uint4;
typedef struct { uint8_t b[16]; } __attribute__((aligned(16))) vec_uchar16;

static inline vec_uint4 stub_splats_u32(uint32_t x)
{
	vec_uint4 v;

	for (int i = 0; i < 4; i++) {
		v.b[4 * i] = (uint8_t)(x >> 24);
		v.b[4 * i + 1] = (uint8_t)(x >> 16);
		v.b[4 * i + 2] = (uint8_t)(x >> 8);
		v.b[4 * i + 3] = (uint8_t)x;
	}
	return v;
}

static inline vec_uchar16 stub_splats_u8(uint8_t x)
{
	vec_uchar16 v;

	memset(v.b, x, 16);
	return v;
}

#define spu_splats(x) _Generic((x), unsigned char: stub_splats_u8, default: stub_splats_u32)(x)

#endif
