/* helpers.c - the other half of build_check.sh's planted control: planted.c's accesses done the demuxers' way
 * (dmx_int.h's dmx_f32_bits / dmx_f64_bits / dmx_i2d / dmx_d2i, through an aligned local) - ppu_floats.mjs must pass
 * every one. */
#include <stdint.h>
#include <string.h>
#include "dmx_int.h"
float ok_f32(const uint8_t *p) { return dmx_f32_bits(rb32(p + 1)); }
double ok_f64(const uint8_t *p) { return dmx_f64_bits(rb64(p + 3)); }
double ok_i2d(const int64_t *v) { return dmx_i2d(v[1]) * 0.5; }
void ok_d2i(int64_t *v, double x) { v[1] = dmx_d2i(x); }
