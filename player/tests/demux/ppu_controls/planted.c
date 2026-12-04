/* planted.c - a planted control of build_check.sh: with the shipped flags ppu-gcc emits, in every function here, a
 * floating-point load or store at an address the code does not show word-aligned - ppu_floats.mjs must flag each
 * function (the PPU stops a thread on such an access when the address is not a multiple of 4). */
#include <stdint.h>
#include <string.h>
/* a float / a double straight off a byte buffer (GCC folds the memcpy into an lfs / lfd from the buffer's address:
   the console's freeze in ebml_float, 2 Dec 2026) */
float planted_f32(const uint8_t *p) { float f; memcpy(&f, p + 1, 4); return f; }
double planted_f64(const uint8_t *p) { double v; memcpy(&v, p + 3, 8); return v; }
/* an int64 in memory converted to double (lfd from its address, then fcfid) */
double planted_i2d(const int64_t *v) { return (double)v[1]; }
/* a double converted to an int64 in memory (fctidz, then stfd to the integer's address) */
void planted_d2i(int64_t *v, double x) { v[1] = (int64_t)x; }
/* a float stored through a byte pointer, and through a float pointer the code does not show aligned */
void planted_st(uint8_t *p, float f) { *(float *)(void *)(p + 1) = f; }
void planted_stf(float *p, int i, float f) { p[i] = f; }
