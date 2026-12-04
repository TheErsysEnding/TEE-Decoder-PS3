/* image.c - TEE Media Player PS3, the picture module (mp_image.h, leaf 2.6): mp_image_info, mp_image_load,
   mp_image_free; leaf 2.7 (mp_image_more.h): mp_image_load_region, the hold, the UI thread's guard.

   A load: the header (img_probe.c - the format, the size, the EXIF orientation of a JPEG); the limits (at most
   MP_IMAGE_MAX_PIXELS and 16384 pixels a side, and the memory the decode needs - img_need_bytes, worked out from the
   header - at most IMG_BUDGET_BYTES); the size that fits max_w x max_h in the picture's displayed orientation; the
   decode straight to that size (img_decode.c: a JPEG row by row into the box filter, the others whole and then
   filtered); last the orientation applied to the small picture. The decode runs with its share of the budget
   (img_mem.c): decodes on several threads wait their turn while the budget is taken (the gallery's thumbnails and the
   viewer never hold more than IMG_BUDGET_BYTES together on a 256 MB console), and a decode whose data want far more
   than its header promised fails as damaged. Everything runs on the caller's thread: a worker's, never the UI's.

   A region (leaf 2.7) is the same load with a window: the scaled size is the caller's (the viewer's zoom), the window
   is turned from the displayed orientation into the file's own (EXIF 2 - 8), only it is made, and the orientation is
   applied to it. The hold (a video plays): mp_image_hold(1) makes the decodes running stop (img_decode.c: the reader,
   the rows; img_mem.c: their allocations) and refuses new ones - "abgebrochen"; a decode that saw a hold start and
   end again while it ran says so too (its pixels may be cut short). */
#include <stdio.h>
#include <string.h>

#include "img_int.h"
#include "img_sys.h"

#define LOG_BIG_PIXELS (2 * 1000 * 1000) /* successful loads of pictures this large are logged (time, size) */

static int hold_on;                      /* (atomic) mp_image_hold */
static unsigned hold_gen;                /* (atomic) holds so far */
static uint64_t guard_tid;               /* (atomic) the thread that must not decode (0: none named) */
static int guard_hits;                   /* (atomic) */

int img_held(void)
{
	return __atomic_load_n(&hold_on, __ATOMIC_ACQUIRE);
}

unsigned img_hold_gen(void)
{
	return __atomic_load_n(&hold_gen, __ATOMIC_ACQUIRE);
}

void mp_image_hold(int on)
{
	if (on) {
		__atomic_add_fetch(&hold_gen, 1, __ATOMIC_ACQ_REL);
		__atomic_store_n(&hold_on, 1, __ATOMIC_RELEASE);
	} else {
		__atomic_store_n(&hold_on, 0, __ATOMIC_RELEASE);
	}
}

int mp_image_held(void)
{
	return img_held();
}

void mp_image_guard_thread(void)
{
	__atomic_store_n(&guard_tid, img_sys_thread(), __ATOMIC_RELEASE);
}

int mp_image_guard_hits(void)
{
	return __atomic_load_n(&guard_hits, __ATOMIC_ACQUIRE);
}

void img_guard(const char *what, const char *path)
{
	const uint64_t g = __atomic_load_n(&guard_tid, __ATOMIC_ACQUIRE);

	if (g && img_sys_thread() == g) {
		const int n = __atomic_add_fetch(&guard_hits, 1, __ATOMIC_ACQ_REL);

		mp_log("image: GUARD %d: %s(%s) on the UI thread - pictures belong in a worker", n, what,
		       path ? path : "(kein Pfad)");
	}
}

/* ---- V0.0.2 (TEE, 3 Dec): a picture too large says how large it may be ------------------------------------------- */

/* whether the viewer shows a picture of this header: its sides, its pixels, the memory of its decode into the largest
   display - the library's look (mp_image_info_why) */
int img_shown_ok(const img_hdr *h)
{
	const int ow = h->orient >= 5 ? h->h : h->w, oh = h->orient >= 5 ? h->w : h->h;
	int tw, th;

	if (h->w < 1 || h->h < 1 || h->w > IMG_MAX_SIDE || h->h > IMG_MAX_SIDE || (int64_t)h->w * h->h > img_max_pixels())
		return 0;
	img_fit(ow, oh, 1920, 1080, &tw, &th);
	return img_need_bytes(h, h->orient >= 5 ? th : tw, h->orient >= 5 ? tw : th) <= img_budget();
}

void img_max_shown(const img_hdr *h, int *mw, int *mh)
{
	img_hdr t = *h;
	int lo = 0, hi, w = 0;                /* the stored width: lo shows (0: nothing yet), hi does not */

	*mw = *mh = 0;
	if (h->w < 1 || h->h < 1)
		return;
	t.h = h->h;
	if (img_shown_ok(&t)) {
		lo = h->w;
		hi = h->w + 1;
	} else {
		hi = h->w;
	}
	while (hi - lo > 1) {                 /* (the need grows with the size: the first width that does not show) */
		const int mid = lo + (hi - lo) / 2;

		t.w = mid;
		t.h = (int)(((int64_t)mid * h->h + h->w / 2) / h->w);
		if (t.h < 1)
			t.h = 1;
		if (img_shown_ok(&t))
			lo = mid;
		else
			hi = mid;
	}
	if (lo < 1)
		return;
	w = lo;
	t.h = (int)(((int64_t)w * h->h + h->w / 2) / h->w);
	if (t.h < 1)
		t.h = 1;
	*mw = h->orient >= 5 ? t.h : w;
	*mh = h->orient >= 5 ? w : t.h;
}

int img_fail_large(char *err, int errlen, const img_hdr *h)
{
	const int ow = h->orient >= 5 ? h->h : h->w, oh = h->orient >= 5 ? h->w : h->h;
	int mw, mh;

	img_max_shown(h, &mw, &mh);
	if (mw > 0 && mh > 0 && (mw < ow || mh < oh))
		return img_fail(err, errlen, "Bild zu groß (%d x %d; höchstens %d x %d)", ow, oh, mw, mh);
	return img_fail(err, errlen, "Bild zu groß (%d x %d)", ow, oh);
}

static void set_format(char *dst, int len, const char *name)
{
	if (dst && len > 0)
		snprintf(dst, (size_t)len, "%s", name ? name : "");
}

int mp_image_info_why(const char *path, int *width, int *height, char *format, int flen, char *err, int errlen)
{
	img_reader r;
	img_hdr h;
	char why[160];
	int rc, ow, oh, tw, th;

	if (width)
		*width = 0;
	if (height)
		*height = 0;
	set_format(format, flen, "");
	if (err && errlen > 0)
		err[0] = 0;
	img_guard("mp_image_info", path);
	if (!path || !path[0] || img_rd_open(&r, path, IMG_INFO_BLOCK) != 0) {
		img_fail(err, errlen, "Datei kann nicht geöffnet werden");
		return -1;
	}
	why[0] = 0;
	rc = img_probe(&r, &h, why, (int)sizeof(why));
	img_rd_close(&r);
	if (rc != 0) {
		img_fail(err, errlen, "%s", why[0] ? why : "Bild ist beschädigt");
		return -2;
	}
	ow = h.orient >= 5 ? h.h : h.w;
	oh = h.orient >= 5 ? h.w : h.h;
	if (width)
		*width = ow;
	if (height)
		*height = oh;
	set_format(format, flen, h.name);
	/* the limits of a decode into the largest display (what the viewer asks for) */
	img_fit(ow, oh, 1920, 1080, &tw, &th);
	if (h.w > IMG_MAX_SIDE || h.h > IMG_MAX_SIDE || (int64_t)h.w * h.h > img_max_pixels() ||
	    img_need_bytes(&h, h.orient >= 5 ? th : tw, h.orient >= 5 ? tw : th) > img_budget()) {
		img_fail_large(err, errlen, &h);  /* (with the largest of its kind the viewer shows) */
		return 1;
	}
	return 0;
}

int mp_image_info(const char *path, int *width, int *height, char *format, int flen)
{
	const int rc = mp_image_info_why(path, width, height, format, flen, NULL, 0);

	return rc > 0 ? 0 : rc;              /* (too large to decode is still a header read) */
}

/* a load's request: fit (the whole picture within max_w x max_h) or a region (the picture at sw x sh, the window
   x, y, w x h of it - all in the displayed orientation) */
typedef struct {
	int region;
	int max_w, max_h;
	int sw, sh, x, y, w, h;
} req;

/* the window of the displayed picture (sw x sh) in the file's own orientation (stored: dw x dh) */
static void stored_window(const req *q, int o, int dw, int dh, img_win *win)
{
	const int X = q->x, Y = q->y, W = q->w, H = q->h;

	win->dw = dw;
	win->dh = dh;
	switch (o) {
	case 2: win->wx = dw - X - W; win->wy = Y; win->ww = W; win->wh = H; break;
	case 3: win->wx = dw - X - W; win->wy = dh - Y - H; win->ww = W; win->wh = H; break;
	case 4: win->wx = X; win->wy = dh - Y - H; win->ww = W; win->wh = H; break;
	case 5: win->wx = Y; win->wy = X; win->ww = H; win->wh = W; break;
	case 6: win->wx = Y; win->wy = dh - X - W; win->ww = H; win->wh = W; break;
	case 7: win->wx = dw - Y - H; win->wy = dh - X - W; win->ww = H; win->wh = W; break;
	case 8: win->wx = dw - Y - H; win->wy = X; win->ww = H; win->wh = W; break;
	default: win->wx = X; win->wy = Y; win->ww = W; win->wh = H; break;
	}
}

/* the load itself; the reason into why */
static int load(const char *path, const req *q, mp_image *out, char *why, int wlen)
{
	img_reader r;
	img_hdr h;
	img_win win;
	uint8_t *px, *turned;
	int64_t need, t0 = mp_time_us(), tq, t1;
	const int64_t pace = img_sys_pace_start();
	const unsigned gen = img_hold_gen();
	int rc, ow, oh, tw, th, dw, dh, fw, fh, share;

	if (!path || !path[0])
		return img_fail(why, wlen, "kein Pfad");
	if (!q->region && (q->max_w < 1 || q->max_h < 1))
		return img_fail(why, wlen, "ungültige Zielgröße %d x %d", q->max_w, q->max_h);
	if (img_held())
		return img_fail(why, wlen, IMG_ABORTED);
	rc = img_rd_open(&r, path, IMG_READ_BLOCK);
	if (rc != 0)
		return img_fail(why, wlen, rc == -1 ? "Datei kann nicht geöffnet werden" : "zu wenig Speicher");
	if (img_probe(&r, &h, why, wlen) != 0) {
		img_rd_close(&r);
		return -1;
	}
	ow = h.orient >= 5 ? h.h : h.w;
	oh = h.orient >= 5 ? h.w : h.h;
	if (h.w > IMG_MAX_SIDE || h.h > IMG_MAX_SIDE || (int64_t)h.w * h.h > img_max_pixels()) {
		img_rd_close(&r);
		mp_log("image: %s: %d x %d is more than %lld pixels", path, ow, oh, (long long)img_max_pixels());
		return img_fail_large(why, wlen, &h);
	}
	if (q->region) {
		if (q->sw < 1 || q->sh < 1 || q->sw > ow || q->sh > oh || q->w < 1 || q->h < 1 || q->x < 0 || q->y < 0 ||
		    q->x > q->sw - q->w || q->y > q->sh - q->h) {
			img_rd_close(&r);
			return img_fail(why, wlen, "ungültiger Ausschnitt %d,%d %d x %d von %d x %d (Bild %d x %d)", q->x, q->y,
			                q->w, q->h, q->sw, q->sh, ow, oh);
		}
		tw = q->sw;
		th = q->sh;
	} else {
		img_fit(ow, oh, q->max_w, q->max_h, &tw, &th);
	}
	dw = h.orient >= 5 ? th : tw;        /* the scaled size in the file's own orientation */
	dh = h.orient >= 5 ? tw : th;
	if (q->region) {
		stored_window(q, h.orient, dw, dh, &win);
	} else {
		win.dw = win.ww = dw;
		win.dh = win.wh = dh;
		win.wx = win.wy = 0;
	}
	need = img_need_win(&h, &win);
	if (need > img_budget()) {
		img_rd_close(&r);
		mp_log("image: %s: %s %d x %d would need %lld MB to decode (at most %lld MB)", path, h.name, ow, oh,
		       (long long)(need >> 20), (long long)(img_budget() >> 20));
		/* (a whole picture: with the largest of its kind the viewer shows; a zoom's window: the size alone) */
		return q->region ? img_fail(why, wlen, "Bild zu groß (%d x %d)", ow, oh) : img_fail_large(why, wlen, &h);
	}
	tq = mp_time_us();
	share = img_share_begin(need);
	t1 = mp_time_us();
	r.abortable = h.fmt == IMG_JPEG ? IMG_ABORT_JPEG : IMG_ABORT_END;
	px = img_held() ? NULL : img_decode_win(&r, &h, &win, why, wlen);
	img_rd_close(&r);
	turned = px ? img_orient(px, win.ww, win.wh, h.orient, &fw, &fh) : NULL;
	if (img_share_over(share))
		mp_log("image: %s: the decode wanted more than its %lld MB (%s %d x %d): damaged data", path,
		       (long long)(img_share_limit(need) >> 20), h.name, ow, oh);
	img_share_end(share, need);
	img_sys_pace(path, pace);            /* (the tests' slow decode on the Mac: TEE_IMAGE_DELAY; nothing on the PS3) */
	if (t1 - tq > 200 * 1000)
		mp_log("image: %s waited %lld ms for its share of the memory", path, (long long)((t1 - tq) / 1000));
	if (img_held() || img_hold_gen() != gen) {
		/* (stopped by a hold - or a hold came and went while it ran: its pixels cannot be trusted) */
		img_free(turned ? turned : px);
		return img_fail(why, wlen, IMG_ABORTED);
	}
	if (!px)
		return -1;
	if (!turned) {
		img_free(px);
		return img_fail(why, wlen, "zu wenig Speicher");
	}
	out->width = fw;
	out->height = fh;
	out->src_width = ow;
	out->src_height = oh;
	out->rgba = turned;
	set_format(out->format, (int)sizeof(out->format), h.name);
	if ((int64_t)h.w * h.h >= LOG_BIG_PIXELS) {
		if (q->region)
			mp_log("image: %s: %s %d x %d (orientation %d) at %d x %d, window %d,%d %d x %d in %lld ms, about %lld MB",
			       path, h.name, ow, oh, h.orient, tw, th, q->x, q->y, fw, fh,
			       (long long)((mp_time_us() - t0) / 1000), (long long)(need >> 20));
		else
			mp_log("image: %s: %s %d x %d (orientation %d) -> %d x %d in %lld ms, about %lld MB", path, h.name, ow,
			       oh, h.orient, fw, fh, (long long)((mp_time_us() - t0) / 1000), (long long)(need >> 20));
	}
	return 0;
}

/* a load with its reason and its log line (what names the entry point) */
static int load_why(const char *what, const char *path, const req *q, mp_image *out, char *err, int errlen)
{
	char why[160];
	int rc;

	why[0] = 0;
	img_guard(what, path);
	if (!out) {
		if (err && errlen > 0)
			snprintf(err, (size_t)errlen, "kein Ziel");
		return -1;
	}
	memset(out, 0, sizeof(*out));
	rc = load(path, q, out, why, (int)sizeof(why));
	if (rc != 0) {
		if (!why[0])
			snprintf(why, sizeof(why), "Bild ist beschädigt");
		mp_log("image: %s: %s", path ? path : "(kein Pfad)", why);
	}
	if (err && errlen > 0)
		snprintf(err, (size_t)errlen, "%s", rc == 0 ? "" : why);
	return rc == 0 ? 0 : -1;
}

int mp_image_load(const char *path, int max_w, int max_h, mp_image *out, char *err, int errlen)
{
	req q;

	memset(&q, 0, sizeof(q));
	q.max_w = max_w;
	q.max_h = max_h;
	return load_why("mp_image_load", path, &q, out, err, errlen);
}

int mp_image_load_region(const char *path, int sw, int sh, int x, int y, int w, int h, mp_image *out, char *err,
                         int errlen)
{
	req q;

	memset(&q, 0, sizeof(q));
	q.region = 1;
	q.sw = sw;
	q.sh = sh;
	q.x = x;
	q.y = y;
	q.w = w;
	q.h = h;
	return load_why("mp_image_load_region", path, &q, out, err, errlen);
}

void mp_image_free(mp_image *img)
{
	if (!img)
		return;
	img_free(img->rgba);
	memset(img, 0, sizeof(*img));
}
