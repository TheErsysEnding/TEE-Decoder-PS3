/* img_md5.h - leaf 2.6's tests: MD5 (RFC 1321) of a decoded picture, the same code on the Mac (img_test.c) and on the
   PPU (ps3/image_ps3.c), so that the RPCS3 run's sums compare with the Mac's. Bytes are read one by one (no word
   loads: the PPU is big-endian, MD5 little-endian). rpcs3_image.sh checks this code against python's hashlib. */
#ifndef IMG_MD5_H
#define IMG_MD5_H
#include <stddef.h>
#include <stdint.h>

/* the 32 hex digits and a 0 into out[33] */
void img_md5_hex(const uint8_t *data, size_t n, char out[33]);

#endif
