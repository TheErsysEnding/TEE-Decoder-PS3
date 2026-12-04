/* miss.c - a planted control of build_check.sh, as the G7 reviewer of leaf 2.2 wrote it (V0.0.2, 3 Dec 2026): ppu-gcc
 * with the shipped flags reads a float at an odd offset of a stack buffer (miss_stack: lfs 1,113(1)) and a double at
 * a variable offset of one (miss_stack_d: the base is r1 plus an index) - ppu_floats.mjs must flag both (the check
 * of V0.0.1 let them pass: it took every address from the stack as safe). miss_store compiles to an integer store
 * (GCC moves the float through the stack): nothing to flag there. */
#include <stdint.h>
#include <string.h>
void fill(uint8_t *b, int n);
float miss_stack(void) { uint8_t b[16]; float f; fill(b, 16); memcpy(&f, b + 1, 4); return f; }
double miss_stack_d(int k) { uint8_t b[32]; double v; fill(b, 32); memcpy(&v, b + k, 8); return v; }
void miss_store(uint8_t *dst, float f) { memcpy(dst + 1, &f, 4); }
