/* mp_image_more.h - TEE Media Player PS3: leaf 2.7's additions to the picture module (src/image) for the gallery's
   thumbnails and the viewer. Proposed to be folded into mp_image.h (the driver's); until then the UI includes this
   header beside it. The same rules as mp_image.h: call these from a worker thread, never from the UI thread; no
   floating point; decodes share the module's budget.

   mp_image_load_region: a part of the picture at a size of its own - the viewer's zoom. The picture is scaled (box
   filter, as mp_image_load) to sw x sh in its displayed orientation (at most its own size: never enlarged) and only
   the window x, y, w x h of that is made: the result is w x h, the same pixels as that part of a whole picture
   decoded to sw x sh. The memory is the decode's (a JPEG's component planes, a PNG's whole picture) plus the window,
   never the whole scaled picture: a 64-megapixel photo can be looked at pixel for pixel in display-sized windows.

   mp_image_hold: while a video plays the disk and the memory are the player's. hold(1) makes every decode running end
   at once (its reader feeds stb_image what makes it stop, its next allocation fails, its rows stop) with the reason
   "abgebrochen", and refuses new ones (mp_image_info still works); hold(0) lifts it. Callers treat "abgebrochen" as
   "try again later", never as a broken picture.

   mp_image_guard_thread: names the calling thread (the UI's) as one that must never decode or read a picture: every
   call of the module's functions from it is counted (mp_image_guard_hits) and logged "image: GUARD ...". The tests
   check that the count stays 0.

   mp_image_cover: a picture cut to a card's shape - the largest centred part with the aspect w : h, scaled down to
   w x h (box filter; a part smaller than that is kept at its own size and the GPU stretches it), its corners rounded
   with radius units of w x h (their alpha antialiased, 4 x 4 samples a pixel). For the gallery's tiles. */
#ifndef MP_IMAGE_MORE_H
#define MP_IMAGE_MORE_H
#include "mp_image.h"

/* mp_image_info with the reason (German, as mp_image_load's) and the limits of a decode into the largest display:
   0 readable and the viewer can show it; 1 readable but too large ("Bild zu groß (W x H)": the size, the format are
   filled); -1 the file cannot be opened, -2 not a picture the module reads (the reason). For the library's look at
   a picture (the gallery's chips, a refused picture's card). */
int  mp_image_info_why(const char *path, int *width, int *height, char *format, int flen, char *err, int errlen);
/* mp_image_thumb with the reason (German, as mp_image_load's) when it fails: 1 served from the cache, 0 made, < 0
   failed (mp_image_thumb is this without the reason) */
int  mp_image_thumb_why(const char *path, int size, mp_image *out, char *err, int errlen);
/* (V0.0.2, the console: a 12 MP photo's thumbnail costs on the PPU almost what its fitted picture costs - 1.8 s
   against 2.1 s) the thumbnail from the cache only: 1 and the thumbnail when the cache has it, 0 when not (nothing
   decoded), < 0 failed with the reason */
int  mp_image_thumb_cached(const char *path, int size, mp_image *out, char *err, int errlen);
/* the thumbnail of path at size made from a picture just decoded from it (src: the whole picture as displayed, at
   least as large as the thumbnail - the viewer's fitted one) and kept in the cache as mp_image_thumb would keep it:
   1 the cache had it already, 0 made, < 0 not (held, no memory, src too small, no cache) */
int  mp_image_thumb_store(const char *path, int size, const mp_image *src);
/* the window x, y, w x h of the picture scaled to sw x sh (displayed orientation, 1 <= sw <= its width, 1 <= sh <= its
   height, the window inside); 0 on success (out: w x h, src_width / src_height the picture's own size), < 0 with
   the reason in err */
int  mp_image_load_region(const char *path, int sw, int sh, int x, int y, int w, int h, mp_image *out, char *err,
                          int errlen);
void mp_image_hold(int on);
int  mp_image_held(void);
void mp_image_guard_thread(void);
int  mp_image_guard_hits(void);
/* src cut and scaled into out (a new picture); radius in out's units (0: square corners); 0 on success */
int  mp_image_cover(const mp_image *src, int w, int h, int radius, mp_image *out);

#endif
