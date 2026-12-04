/* mp_image.h - TEE Media Player PS3: pictures (src/image/, V0.0.2) for the gallery's "Bilder": JPEG, PNG, BMP and GIF
   (its first frame), decoded on the PPU by a static copy of stb_image (player/third_party, public domain) with the
   module's own memory accounting, scaled down with a box filter to a size that fits (the viewer: the display; the
   gallery: thumbnails), a JPEG's EXIF orientation applied. No full-size RGB copy is ever made: rows are scaled as
   they come. A large photo takes a while on the PPU (a 12-megapixel JPEG: about 0.3 s in RPCS3, the console's time
   is measured in node-2) - call these from a worker thread, never from the UI thread.
   Memory (measured in RPCS3, 3 Dec): a 12 MP baseline JPEG 4:2:0 needs 24 MB while it is decoded, 4:4:4 42 MB,
   progressive 59 MB, a 12 MP PNG RGB 70 MB, RGBA 92 MB; an 8000 x 8000 JPEG 4:2:0 100 MB. So two limits: a picture
   larger than MP_IMAGE_MAX_PIXELS is refused, and so is one whose decode the header says would need more than the
   module's budget (120 MB: about 78 MP for baseline 4:2:0, 39 MP for 4:4:4, 25 MP progressive, 20 MP PNG RGB,
   15 MP PNG RGBA). Decodes on several threads share that budget - one waits while the others hold it.
   Thread-safe (no shared state but the budget and the thumbnail cache's folder). Never reinterprets file bytes as
   float, and the module uses no floating point at all (the PPU's alignment rule; the same results on the PPU and the
   Mac, byte for byte). */
#ifndef MP_IMAGE_H
#define MP_IMAGE_H
#include <stdint.h>

#define MP_IMAGE_MAX_PIXELS (64 * 1000 * 1000)   /* 64 megapixels: 8000 x 8000 (and 16384 pixels a side at most) */

typedef struct {
	int width, height;                    /* the pixels in rgba (after scaling and orientation) */
	int src_width, src_height;            /* the file's own size (oriented) */
	uint8_t *rgba;                        /* width x height x 4: R, G, B, A not premultiplied, rows packed */
	char format[8];                       /* "JPEG", "PNG", "BMP", "GIF" */
} mp_image;

/* the header only: the size (oriented) and the format; 0 on success, < 0 if it is no picture it can read */
int  mp_image_info(const char *path, int *width, int *height, char *format, int flen);
/* decodes the file and scales it to fit within max_w x max_h (aspect kept, never enlarged); 0 on success, < 0 with
   the reason in err (German, as the demuxer's): "Bild zu groß (W x H)", "kein Bild", "Datei ist leer",
   "Datei kann nicht geöffnet werden", "Datei kann nicht gelesen werden", "Bild ist beschädigt",
   "<what> wird noch nicht unterstützt" (e.g. "JPEG mit 12 Bit wird noch nicht unterstützt") */
int  mp_image_load(const char *path, int max_w, int max_h, mp_image *out, char *err, int errlen);
void mp_image_free(mp_image *img);
/* a square-ish thumbnail fitting in size x size: from the cache mp_data_dir()/thumbs/ (made on the first call, made
   again when the file's size or mtime changed; the cache keeps at most MP_IMAGE_THUMBS files, the oldest go; about
   0.25 MB a thumbnail at 256 px), else decoded; 0 on success */
#define MP_IMAGE_THUMBS 2000
int  mp_image_thumb(const char *path, int size, mp_image *out);
/* (V0.0.2) when the system has no memory for a block of the module (a decode's buffers, its rows), the module calls
   fn - on the decoding thread, holding none of its locks - and tries that block once more. The app gives back there
   what it keeps for later: the player's picture block, kept after a video for the next one (up to 146 MB: on the
   console a picture opened after a video found no pages for its decode otherwise). Any thread; NULL: none. */
void mp_image_on_low_memory(void (*fn)(void));

#endif
