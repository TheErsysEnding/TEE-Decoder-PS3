/* img_int.h - TEE Media Player PS3, the picture module (src/image, leaf 2.6): what its files share. Not for other
   parts - they use mp_image.h.

   The pieces:
     img_mem.c     every allocation of the module and of stb_image (big blocks from mp_big_alloc), counted
     img_read.c    the buffered reader over mp_plat.h's files (the console's file calls are slow: large blocks)
     img_probe.c   the header: format, size, channels, JPEG sampling / progressive, EXIF orientation
     img_decode.c  stb_image compiled in (static, its allocations routed to img_mem.c): JPEG streamed row by row
                   into the scaler (never a full-size RGB copy), PNG / BMP / GIF decoded whole then scaled
     img_scale.c   the box filter (an exact area average in integers), the fit, the EXIF orientation
     image.c       mp_image_info / mp_image_load / mp_image_free; leaf 2.7: mp_image_load_region, the hold, the
                   UI thread's guard (mp_image_more.h)
     img_thumb.c   mp_image_thumb and its cache in mp_data_dir()/thumbs (leaf 2.7: mp_image_thumb_why)
     img_cover.c   leaf 2.7: mp_image_cover - a thumbnail cut to a card's shape (box filter, rounded corners)
     img_sys_*.c   what mp_plat.h lacks (a file's size and time, removing a file) - see img_sys.h
   No floating point anywhere: integers only (the PPU's rule - a float load from an address that is not word-aligned
   stops the thread). */
#ifndef IMG_INT_H
#define IMG_INT_H
#include <stddef.h>
#include <stdint.h>

#include "mp_image.h"
#include "mp_image_more.h"
#include "mp_plat.h"

enum { IMG_NONE = 0, IMG_JPEG, IMG_PNG, IMG_GIF, IMG_BMP };

#define IMG_READ_BLOCK   (256 * 1024)    /* the reader's block for decoding */
#define IMG_INFO_BLOCK   (16 * 1024)     /* ... for a header only */
#define IMG_MAX_SIDE     16384           /* stb_image's STBI_MAX_DIMENSIONS (tp_config.h) */
#define IMG_BUDGET_BYTES (120LL << 20)   /* the decodes' memory together at most (the driver: under about 120 MB) */

/* ---- memory (img_mem.c) ------------------------------------------------------------------------------------------ */
#define IMG_BIG_MIN      (1 << 20)       /* blocks this large (with their head) come from mp_big_alloc */
void   *img_alloc(size_t n);             /* 16-byte aligned; NULL when there is not that much */
void   *img_realloc(void *p, size_t n);
void    img_free(void *p);
int64_t img_mem_footprint(size_t n);     /* what img_alloc(n) takes from the system (big blocks: whole MB) */
/* the module's bytes held now, the most held since img_mem_peak_reset, and allocations refused so far */
void    img_mem_stats(int64_t *live, int64_t *peak, int64_t *fails);
void    img_mem_peak_reset(void);
/* the limits (the tests change them; defaults MP_IMAGE_MAX_PIXELS and IMG_BUDGET_BYTES) */
int64_t img_max_pixels(void);
void    img_set_max_pixels(int64_t px);
int64_t img_budget(void);
void    img_set_budget(int64_t bytes);
/* a decode's share of the budget: img_share_begin waits until need fits beside the decodes running (first come,
   first served; a decode alone always starts) and holds the calling thread's allocations to need + need / 4 + 2 MB -
   past that they fail and img_share_over says so (data that inflate far beyond the header's promise: a damaged
   file). Returns a handle for img_share_end (-1: no slot or no thread id - the reservation still counts, without a
   limit). */
int     img_share_begin(int64_t need);
int     img_share_over(int handle);
void    img_share_end(int handle, int64_t need);
int64_t img_share_limit(int64_t need);   /* the limit of a decode that reserved need */
/* the module's locks, made on first use: 0 the shares, 1 the thumbnail cache; img_lock returns the mutex it holds
   (NULL if none could be made - then nothing is held) for img_unlock */
enum { IMG_LOCK_SHARE = 0, IMG_LOCK_CACHE = 1 };
mp_mutex *img_lock(int which);
void      img_unlock(mp_mutex *m);

/* ---- the reader (img_read.c) ------------------------------------------------------------------------------------- */
typedef struct {
	mp_file *f;
	int64_t size;                        /* the file's size */
	int64_t base;                        /* the file offset of buf[0] */
	int64_t fpos;                        /* where the system's file pointer stands */
	uint8_t *buf;
	int cap, len, at;                    /* buf's size, the bytes in it, the read position in it */
	int err;                             /* a read failed */
	/* what stb_image reads at patch_at .. patch_at + patch_len - 1 comes from patch (img_decode.c's callbacks: a
	   top-down BMP's height shown positive) */
	int64_t patch_at;
	int patch_len;
	uint8_t patch[4];
	/* leaf 2.7: a decode's reader ends at once when the module is held (mp_image_hold): stb_image is fed what makes it
	   stop - IMG_ABORT_JPEG: "FF 00" pairs (all-ones bits: no Huffman code, so the entropy decoding fails at the next
	   symbol) and the end of the file; IMG_ABORT_END: the end of the file at once. aborted: that happened. */
	int abortable;
	int aborted;
	unsigned fill_at;                    /* the "FF 00" bytes fed so far (their pairs go on across calls) */
} img_reader;
enum { IMG_ABORT_NONE = 0, IMG_ABORT_JPEG, IMG_ABORT_END };
/* 0; -1 the file cannot be opened; -2 no memory */
int     img_rd_open(img_reader *r, const char *path, int cap);
void    img_rd_close(img_reader *r);
int     img_rd_read(img_reader *r, void *dst, int n);    /* the bytes copied (fewer at the end) */
void    img_rd_seek(img_reader *r, int64_t off);         /* from the start (clamped to the file) */
int64_t img_rd_tell(const img_reader *r);
int     img_rd_eof(const img_reader *r);
/* makes n bytes at the read position contiguous in buf (as many as the file has): how many there are */
int     img_rd_ensure(img_reader *r, int n);

/* ---- the header (img_probe.c) ------------------------------------------------------------------------------------ */
typedef struct {
	int fmt;                             /* IMG_* */
	const char *name;                    /* "JPEG", "PNG", "GIF", "BMP" */
	int w, h;                            /* as stored */
	int comp;                            /* channels of the decoded data: 1 gray, 2 gray + alpha, 3 RGB, 4 RGBA */
	int orient;                          /* EXIF orientation 1 - 8 (JPEG), else 1 */
	int64_t file_size;
	/* JPEG */
	int progressive, ncomp, hs[4], vs[4];
	/* PNG */
	int depth, color, interlace, is16;
	/* BMP: rows stored top-down (a negative height) */
	int topdown;
} img_hdr;
/* reads the header at the start of r (and leaves r at 0); 0 or < 0 with the reason in err */
int     img_probe(img_reader *r, img_hdr *h, char *err, int errlen);
/* the EXIF orientation of an APP1 payload ("Exif\0\0" + TIFF); 1 when there is none */
int     img_exif_orientation(const uint8_t *p, int n);

/* ---- stb_image (img_decode.c) ------------------------------------------------------------------------------------ */
/* stb_image's own header check of the file in r (from the start; r is left anywhere): 1 when it reads it, with the
   size, the channels and whether it has 16 bits a channel */
int     img_stb_info(img_reader *r, int fmt, int *w, int *h, int *comp, int *is16);
/* the decode of the file in r (from the start) as h describes it, scaled to dw x dh (stored orientation): the RGBA
   pixels (img_alloc) or NULL with the reason in err */
uint8_t *img_decode(img_reader *r, const img_hdr *h, int dw, int dh, char *err, int errlen);
/* the most memory a decode of h to dw x dh takes (the module's peak, as img_mem counts it) */
int64_t img_need_bytes(const img_hdr *h, int dw, int dh);
/* leaf 2.7: a part of the scaled picture - the picture scaled to dw x dh (stored orientation), of which only the
   window wx, wy, ww x wh is made (rows above it are not converted, the decode stops below it); img_decode is the
   whole window */
typedef struct {
	int dw, dh;
	int wx, wy, ww, wh;
} img_win;
uint8_t *img_decode_win(img_reader *r, const img_hdr *h, const img_win *w, char *err, int errlen);
int64_t img_need_win(const img_hdr *h, const img_win *w);
/* tests: stb_image's own whole-picture decode (stbi_load's way, 8 bits, the file's channels) of a file in memory */
uint8_t *img_stb_load_mem(const uint8_t *data, int len, int *w, int *h, int *comp);

/* ---- scaling and orientation (img_scale.c) ----------------------------------------------------------------------- */
typedef struct img_scaler img_scaler;
/* a box filter from sw x sh to dw x dh (dw <= sw, dh <= sh) of rows with comp channels (1 gray, 2 gray + alpha,
   3 RGB, 4 RGBA) into out (dw x dh RGBA); NULL when there is no memory. Rows come top to bottom, sh of them. */
img_scaler *img_scaler_new(int sw, int sh, int dw, int dh, int comp, uint8_t *out);
void        img_scaler_row(img_scaler *s, const uint8_t *row);
int         img_scaler_rows_done(const img_scaler *s);    /* the output rows finished */
void        img_scaler_free(img_scaler *s);
int64_t     img_scaler_bytes(int sw, int sh, int dw, int dh, int comp);   /* its memory (img_mem's footprint) */
/* leaf 2.7: only the window wx, wy, ww x wh of the dw x dh output is made, into out (ww x wh RGBA) - the same pixels
   as the whole output's there. Rows still come top to bottom; a row the window does not need may be NULL
   (img_scaler_wants says whether the next one is needed); img_scaler_window_done: the window is complete (the rest
   of the rows need not come) */
img_scaler *img_scaler_new_win(int sw, int sh, int dw, int dh, int comp, uint8_t *out, int wx, int wy, int ww, int wh);
int         img_scaler_wants(const img_scaler *s);
int         img_scaler_window_done(const img_scaler *s);
int64_t     img_scaler_win_bytes(int sw, int sh, int dw, int dh, int comp, int ww);
/* the size within max_w x max_h of a picture of w x h (aspect kept, at least 1, never larger than w x h) */
void        img_fit(int w, int h, int max_w, int max_h, int *ow, int *oh);
/* the EXIF orientation o applied to rgba (w x h): the result (rgba itself for 1 - 4, else a new block; rgba is then
   freed) and its size; NULL when there is no memory (rgba is left alone) */
uint8_t    *img_orient(uint8_t *rgba, int w, int h, int o, int *ow, int *oh);

/* ---- thumbnails (img_thumb.c), for the tests --------------------------------------------------------------------- */
void    img_thumb_set_cap(int files);    /* the cache's limit (default MP_IMAGE_THUMBS) */
/* calls served from the cache, thumbnails made, cache files removed (old or bad) since the start */
void    img_thumb_stats(int *hits, int *made, int *removed);
/* the cache file of a picture's thumbnail of that size (for the tests); 0 when it fits in len */
int     img_thumb_file(const char *path, int size, char *out, int len);

/* ---- the reasons --------------------------------------------------------------------------------------------- */
int     img_fail(char *err, int errlen, const char *fmt, ...) __attribute__((format(printf, 3, 4)));
/* (V0.0.2, TEE 3 Dec: a picture too large says how large it may be) the largest picture of the same kind - format,
   JPEG's sampling and progressive, PNG's colour, depth and interlacing - and the same aspect that the viewer shows (the
   sides, the pixels, the memory of its decode into the largest display), in the displayed orientation; 0 x 0 if none */
void    img_max_shown(const img_hdr *h, int *mw, int *mh);
/* 1 when the viewer shows a picture of this header (the test of img_max_shown: the library's look) */
int     img_shown_ok(const img_hdr *h);
/* "Bild zu groß (W x H; höchstens MW x MH)" - "Bild zu groß (W x H)" when nothing of its kind shows; -1 */
int     img_fail_large(char *err, int errlen, const img_hdr *h);

/* ---- leaf 2.7: the hold and the guard (image.c) ------------------------------------------------------------------- */
#define IMG_ABORTED "abgebrochen"        /* the reason of a decode the hold stopped (the UI tries again later) */
int      img_held(void);                 /* mp_image_hold(1) is in force */
unsigned img_hold_gen(void);             /* counts the holds: a decode that saw it change was stopped */
/* the calling thread is the one mp_image_guard_thread named: counted and logged (what names the entry point) */
void     img_guard(const char *what, const char *path);

#endif
