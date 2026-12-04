/* common.h - TEE Media Player PS3 asset tools (Mac only, never part of the player): what mkfont, mkicons, mkimages
   and mkpreview share - errors, PNG files, the signed distance of a high-resolution mask, C source output.

   Everything here is deterministic: the same input gives the same bytes on every run (no time stamps, no
   randomness, zlib at a fixed level and version). */
#ifndef MPA_COMMON_H
#define MPA_COMMON_H
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

void  die(const char *fmt, ...) __attribute__((format(printf, 1, 2), noreturn));
void *xmalloc(size_t n);
void *xcalloc(size_t n, size_t size);
FILE *xfopen(const char *path, const char *mode);
void  xfclose(FILE *f, const char *path);  /* checks the write errors */

/* ---- PNG ------------------------------------------------------------------------------------------------------- */
/* 8 bits a channel, 3 (RGB) or 4 (RGBA) channels, rows tightly packed, not interlaced; per-row filters chosen by the
   usual minimum-sum heuristic, zlib level 6; no time or text chunks */
void     png_write(const char *path, const uint8_t *px, int w, int h, int channels);
/* reads an 8-bit RGB or RGBA PNG (not interlaced) into RGBA; NULL (and a message) if it is not such a file */
uint8_t *png_read_rgba(const char *path, int *w, int *h);

/* ---- signed distance from a high-resolution mask ---------------------------------------------------------------- */
/* mask: w x h bytes, non-zero = inside. For the sample pixels (x0 + i * step, y0 + j * step), i < nx, j < ny, stores
   in out[j * nx + i] the signed distance in mask pixels, positive inside: the exact Euclidean distance from the pixel's
   centre to the nearest pixel centre of the other kind, less one half (the edge lies half-way between the two).
   Exact for the mask (Felzenszwalb / Huttenlocher's separable transform); a sample without any pixel of the other
   kind in the mask gets +-1e9. */
void mask_sdf(const uint8_t *mask, int w, int h, int x0, int y0, int step, int nx, int ny, float *out);
/* the 8-bit SDF value of the player's formats (mp_font.h / mp_assets.h): 128 = the edge, one step = spread / 127 */
uint8_t sdf_byte(double dist, double spread);

/* ---- C source output -------------------------------------------------------------------------------------------- */
/* n values as "v," lines of `per_line` values, each line starting with a tab */
void c_bytes(FILE *f, const uint8_t *p, size_t n, int per_line);
void c_i16(FILE *f, const int16_t *p, size_t n, int per_line);

#endif
