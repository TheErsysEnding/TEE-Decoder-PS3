/* ui_pics.c - TEE Media Player PS3: pictures for the UI (leaf 2.7) - the gallery's thumbnails and the viewer's
   pictures.

   Two worker threads (MP_PRIO_LOW) decode with the picture module (src/image: mp_image.h, mp_image_more.h): one the
   gallery's thumbnails, one the viewer's pictures (so that a large photo does not keep the cards waiting, nor the
   cards the photo; the decodes share the module's memory budget). The UI thread - the drawing thread - only says what
   it wants, a list a frame with the most wanted first, makes the textures of what came (mp_render.h: on the drawing
   thread only) and draws them. No decode and no file read on the UI thread: the module's guard (mp_image_guard_thread,
   named at ui_init) counts and logs any.

   Thumbnails (the gallery's cards): an entry a picture (path, size, mtime), at most TH_SLOTS. The worker takes the
   most wanted entry that has nothing yet, fetches its thumbnail (mp_image_thumb: from the cache in the data folder,
   else decoded and cached) at the size that covers the card (ui_thumb_size), cuts it to the card's shape with its
   corners rounded at the focused card's display pixels (mp_image_cover) and hands the pixels over; the UI thread makes
   the texture (346 x 195 at 1080p: 0.27 MB) and frees the pixels. An entry no longer wanted goes after TH_IDLE_US (its
   card scrolled far away), and at most TH_TEX thumbnail textures live at once (the least recently wanted go first) -
   the renderer has MP_RB_MAX_TEX (256) in all, fonts and icons included. While the gallery is not on top (the viewer,
   a video, the music player over it) its entries stay and its worker rests; when it goes back home they all go.

   The viewer's pictures: an entry an ask - the thumbnail as the placeholder, the picture fitted to the display
   (mp_image_load), a window of it at a zoom's size (mp_image_load_region) - at most VP_SLOTS; the worker takes the most
   wanted; at most VP_WAITING decoded pictures wait for their textures (their memory is outside the module's budget).
   A picture's texture in one piece would cost the drawing thread one long frame (a 1080p picture is 8 MB of the
   RSX's local memory, written byte by byte), so it is made as bands of rows - BAND_BYTES each, with a row of overlap
   above and below so that the bilinear filter joins them without a seam -, a frame making a band or a thumbnail only
   while it fits in what is left of UPLOAD_BYTES (one at least): RPCS3 took 17.5 ms for 4 MB in one frame. An ask no
   longer wanted is freed at once; when its decode is running it is stopped: the module is held for the moment it
   takes to notice (the thumbnail's decode running then stops too and is made again).

   The hold: while a video plays the disk and the memory are the player's - ui_pics_hold(1) stops every running
   decode at once (mp_image_hold: "abgebrochen" - made again later), frees the decoded pixels waiting for their
   textures and starts nothing until ui_pics_hold(0); the textures stay.

   The log: "ui: thumbs: ..." and "ui: viewer: ..." at each decode's start and end, "ui: pictures: ..." for the hold
   and, at the end, the most textures at once. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "mp_image_more.h"
#include "ui.h"

#define TH_SLOTS     64
#define TH_TEX       48                   /* thumbnail textures alive at once, at most */
#define TH_IDLE_US   1500000              /* a thumbnail not wanted this long goes */
#define TH_WAITING   12                   /* made thumbnails waiting for their textures: the worker rests */
#define VP_SLOTS     12
#define VP_WAITING   2
#define MAX_BANDS    16
#define BAND_BYTES   (1024 * 1024)
#define UPLOAD_BYTES (5 * 256 * 1024)     /* texture bytes made a frame (at least one band or one thumbnail) */
#define CANCEL_MAX_US 3000000             /* a stop that is not noticed: the hold is lifted anyway */
#define ABORTED      "abgebrochen"        /* (the module's reason for a stopped decode) */
#define VP_NO_THUMB  "kein Vorschaubild im Cache"   /* (the viewer's placeholder: from the cache only) */

enum { S_FREE = 0, S_NEED, S_RUN, S_DONE /* decoded: the pixels wait for their textures (the UI thread's) */, S_READY,
       S_FAILED };

typedef struct {
	int state;                            /* S_* */
	char path[UI_PATH];
	int64_t size, mtime;
	int S, cw, ch, rad;                   /* the thumbnail's size, the cut's pixels and corner radius */
	int prio;                             /* the place in the last list (-1: not wanted) */
	int64_t unwanted;                     /* since when it is not wanted */
	int64_t t_ready;
	uint32_t gen;                         /* the slot's use: a decode's result for an older use is dropped */
	mp_image px;                          /* S_DONE: the cut */
	mp_tex *tex;
	char why[96];
} th_t;

typedef struct {
	int state;
	int kind;                             /* UI_VP_* */
	char path[UI_PATH];
	int64_t size, mtime;
	int w, h, sw, sh, x, y, rw, rh;       /* the ask (THUMB: sw = the thumbnail's size) */
	int prio;
	uint32_t gen;
	mp_image px;                          /* S_DONE: the pixels while the bands are made */
	int pw, ph, src_w, src_h;
	char format[8];
	int nband, made;                      /* bands in all, made so far */
	int band_y[MAX_BANDS + 1];            /* band k shows the rows band_y[k] .. band_y[k + 1] - 1 */
	mp_tex *band[MAX_BANDS];
	int64_t bytes;
	int64_t t_done, t_ready;
	int decode_ms, frames;
	char why[96];
} vp_t;

static struct {
	mp_mutex *mu;
	mp_cond *cv;                          /* (one cond with mu: the workers wait on it for work) */
	mp_thread *th_thread, *vp_thread;
	int started, quit, held;
	int cancel_req, cancel;               /* an unwanted decode is to stop / the module is held for it */
	int64_t cancel_t0;
	int th_active;                        /* the gallery asked this frame or the one before: its worker works */
	int64_t th_want_frame;
	int th_running, vp_running;           /* a decode in hand (its slot + 1; 0: none) */
	uint32_t gen;
	th_t th[TH_SLOTS];
	vp_t vp[VP_SLOTS];
	ui_pics_stats st;
} P;

static const char *base_name(const char *p)
{
	const char *s = strrchr(p, '/');

	return s ? s + 1 : p;
}

static int is_aborted(const char *why)
{
	return !strcmp(why, ABORTED);
}

/* ---- thumbnails: sizes ------------------------------------------------------------------------------------------ */
/* the focused card's display pixels (its texture is drawn at most that large) */
static void card_px(int *cw, int *ch, int *rad)
{
	const float px = ui_f.px > 0.0f ? ui_f.px : 1.0f;

	*cw = (int)(UI_TILE_W * UI_FOCUS_SCALE * px + 0.5f);
	*ch = (int)(UI_TILE_H * UI_FOCUS_SCALE * px + 0.5f);
	*rad = (int)(UI_TILE_R * UI_FOCUS_SCALE * px + 0.5f);
}

int ui_thumb_size(int w, int h)
{
	int cw, ch, rad, S;

	card_px(&cw, &ch, &rad);
	if (w <= 0 || h <= 0)
		S = 384;
	else if (w >= h) {                    /* the thumbnail is S wide: it must cover the card's width and height */
		const int need_h = (int)(((int64_t)ch * w + h - 1) / h);

		S = cw > need_h ? cw : need_h;
	} else {                              /* S high: its width S * w / h must cover the card's */
		const int need_w = (int)(((int64_t)cw * h + w - 1) / w);

		S = ch > need_w ? ch : need_w;
	}
	S = (S + 15) / 16 * 16;               /* (fewer sizes: the viewer's placeholder hits the same cache file) */
	return S < 64 ? 64 : S > 512 ? 512 : S;
}

/* ---- thumbnails: entries (the lock held) -------------------------------------------------------------------------- */
static void th_free(th_t *t)
{
	if (t->tex) {
		mp_tex_free(t->tex);
		t->tex = NULL;
		P.st.thumb_tex--;
	}
	if (t->state == S_DONE)
		mp_image_free(&t->px);
	t->state = S_FREE;
	t->gen = ++P.gen;                     /* (a running decode's result is dropped) */
}

static th_t *th_find(const char *path, int64_t size, int64_t mtime)
{
	int i;

	for (i = 0; i < TH_SLOTS; i++) {
		th_t *t = &P.th[i];

		if (t->state != S_FREE && t->size == size && t->mtime == mtime && !strcmp(t->path, path))
			return t;
	}
	return NULL;
}

/* a free slot - else the one longest not wanted goes (one being decoded only when nothing else can) */
static th_t *th_slot(void)
{
	int i, pick = -1;

	for (i = 0; i < TH_SLOTS; i++)
		if (P.th[i].state == S_FREE)
			return &P.th[i];
	for (i = 0; i < TH_SLOTS; i++) {
		const th_t *t = &P.th[i];

		if (t->prio >= 0)
			continue;
		if (pick < 0 || (t->state != S_RUN && P.th[pick].state == S_RUN) ||
		    ((t->state == S_RUN) == (P.th[pick].state == S_RUN) && t->unwanted < P.th[pick].unwanted))
			pick = i;
	}
	if (pick < 0)
		return NULL;
	th_free(&P.th[pick]);
	return &P.th[pick];
}

/* the textured thumbnail longest not wanted goes; 0 when every textured one is wanted */
static int th_evict_one(void)
{
	th_t *old = NULL;
	int i;

	for (i = 0; i < TH_SLOTS; i++) {
		th_t *t = &P.th[i];

		if (t->tex && t->prio < 0 && (!old || t->unwanted < old->unwanted))
			old = t;
	}
	if (!old)
		return 0;
	th_free(old);
	return 1;
}

void ui_thumbs_want(const ui_thumb_ask *a, int n)
{
	const int64_t now = ui_f.now;
	int i, cw, ch, rad;

	if (!P.started)
		return;
	card_px(&cw, &ch, &rad);
	mp_mutex_lock(P.mu);
	P.th_want_frame = ui_f.frame;
	P.th_active = 1;
	for (i = 0; i < TH_SLOTS; i++)
		if (P.th[i].state != S_FREE && P.th[i].prio >= 0) {
			P.th[i].prio = -1;
			P.th[i].unwanted = now;
		}
	for (i = 0; i < n; i++) {
		th_t *t;

		if (!a[i].path || !a[i].path[0] || strlen(a[i].path) >= UI_PATH)
			continue;
		if (!(t = th_find(a[i].path, a[i].size, a[i].mtime))) {
			if (!(t = th_slot()))
				continue;
			memset(t->path, 0, sizeof(t->path));
			snprintf(t->path, sizeof(t->path), "%s", a[i].path);
			t->size = a[i].size;
			t->mtime = a[i].mtime;
			t->S = ui_thumb_size(a[i].w, a[i].h);
			t->cw = cw;
			t->ch = ch;
			t->rad = rad;
			t->why[0] = 0;
			t->tex = NULL;
			t->t_ready = 0;
			t->gen = ++P.gen;
			t->state = S_NEED;
		}
		t->prio = i;
		t->unwanted = 0;
	}
	mp_cond_broadcast(P.cv);
	mp_mutex_unlock(P.mu);
}

void ui_thumbs_release(void)
{
	int i, k = 0;

	if (!P.started)
		return;
	mp_mutex_lock(P.mu);
	for (i = 0; i < TH_SLOTS; i++)
		if (P.th[i].state != S_FREE) {
			th_free(&P.th[i]);
			k++;
		}
	P.th_active = 0;
	mp_mutex_unlock(P.mu);
	if (k)
		mp_log("ui: thumbs: released %d (the gallery went away)", k);
}

int ui_thumb_get(const char *path, int64_t size, int64_t mtime, ui_thumb_view *v)
{
	const th_t *t;

	memset(v, 0, sizeof(*v));
	if (!P.started || !path)
		return UI_PIC_NONE;
	mp_mutex_lock(P.mu);
	if ((t = th_find(path, size, mtime)) != NULL) {
		v->state = t->state == S_READY ? UI_PIC_READY : t->state == S_FAILED ? UI_PIC_FAILED : UI_PIC_LOADING;
		if (t->state == S_READY) {
			v->tex = t->tex;
			v->fade = ui_clampf((float)(ui_f.now - t->t_ready) / 220000.0f, 0.0f, 1.0f);
		} else if (t->state == S_FAILED)
			snprintf(v->why, sizeof(v->why), "%s", t->why);
	}
	mp_mutex_unlock(P.mu);
	return v->state;
}

/* ---- the viewer's pictures (the lock held) ------------------------------------------------------------------------ */
/* its textures and pixels go; the ask stays */
static void vp_drop(vp_t *v)
{
	int k;

	for (k = 0; k < v->nband; k++)
		if (v->band[k]) {
			mp_tex_free(v->band[k]);
			v->band[k] = NULL;
			P.st.view_tex--;
		}
	v->nband = v->made = 0;
	v->bytes = 0;
	if (v->state == S_DONE)
		mp_image_free(&v->px);
}

static void vp_free(vp_t *v)
{
	vp_drop(v);
	v->state = S_FREE;
	v->gen = ++P.gen;                     /* (a running decode's result is dropped) */
}

static int vp_match(const vp_t *v, const ui_view_ask *a, int S)
{
	if (v->state == S_FREE || v->kind != a->kind || v->size != a->size || v->mtime != a->mtime)
		return 0;
	if (a->kind == UI_VP_THUMB && v->sw != S)
		return 0;
	if (a->kind == UI_VP_FIT && (v->w != a->w || v->h != a->h))
		return 0;
	if (a->kind == UI_VP_REGION && (v->sw != a->sw || v->sh != a->sh || v->x != a->x || v->y != a->y ||
	                                v->rw != a->rw || v->rh != a->rh))
		return 0;
	return !strcmp(v->path, a->path);
}

static vp_t *vp_find(const ui_view_ask *a)
{
	const int S = a->kind == UI_VP_THUMB ? ui_thumb_size(a->w, a->h) : 0;
	int i;

	for (i = 0; i < VP_SLOTS; i++)
		if (vp_match(&P.vp[i], a, S))
			return &P.vp[i];
	return NULL;
}

static const char *const vp_kind[3] = { "thumbnail", "fit", "region" };

void ui_view_want(const ui_view_ask *a, int n)
{
	int i, freed_run = 0;

	if (!P.started)
		return;
	mp_mutex_lock(P.mu);
	for (i = 0; i < VP_SLOTS; i++)
		P.vp[i].prio = -1;
	for (i = 0; i < n && i < VP_SLOTS; i++) {
		vp_t *v = vp_find(&a[i]);
		int k;

		if (!v) {
			if (!a[i].path || !a[i].path[0] || strlen(a[i].path) >= UI_PATH)
				continue;
			for (k = 0; k < VP_SLOTS && !v; k++)
				if (P.vp[k].state == S_FREE)
					v = &P.vp[k];
			/* (else one not wanted in this list goes: the lists are at most VP_SLOTS long, so one is there) */
			for (k = 0; k < VP_SLOTS && !v; k++)
				if (P.vp[k].prio < 0) {
					if (P.vp[k].state == S_RUN)
						freed_run |= P.vp[k].kind != UI_VP_THUMB;
					vp_free(&P.vp[k]);
					v = &P.vp[k];
				}
			if (!v)
				continue;
			memset(v->path, 0, sizeof(v->path));
			snprintf(v->path, sizeof(v->path), "%s", a[i].path);
			v->kind = a[i].kind;
			v->size = a[i].size;
			v->mtime = a[i].mtime;
			v->w = a[i].w;
			v->h = a[i].h;
			v->sw = a[i].kind == UI_VP_THUMB ? ui_thumb_size(a[i].w, a[i].h) : a[i].sw;
			v->sh = a[i].sh;
			v->x = a[i].x;
			v->y = a[i].y;
			v->rw = a[i].rw;
			v->rh = a[i].rh;
			v->why[0] = 0;
			v->format[0] = 0;
			v->pw = v->ph = v->src_w = v->src_h = 0;
			v->nband = v->made = 0;
			v->bytes = 0;
			v->t_done = v->t_ready = 0;
			v->decode_ms = v->frames = 0;
			v->gen = ++P.gen;
			v->state = S_NEED;
		}
		v->prio = i;
	}
	/* what is no longer wanted goes at once; a decode of it still running is stopped */
	for (i = 0; i < VP_SLOTS; i++) {
		vp_t *v = &P.vp[i];

		if (v->state == S_FREE || v->prio >= 0)
			continue;
		if (v->state == S_RUN)
			freed_run |= v->kind != UI_VP_THUMB;
		vp_free(v);
	}
	if (freed_run)
		P.cancel_req = 1;
	mp_cond_broadcast(P.cv);
	mp_mutex_unlock(P.mu);
}

int ui_view_get(const ui_view_ask *a, ui_view_pic *out)
{
	const vp_t *v;

	memset(out, 0, sizeof(*out));
	if (!P.started || !a->path)
		return UI_PIC_NONE;
	mp_mutex_lock(P.mu);
	if ((v = vp_find(a)) != NULL) {
		out->state = v->state == S_READY ? UI_PIC_READY : v->state == S_FAILED ? UI_PIC_FAILED : UI_PIC_LOADING;
		if (v->state == S_READY) {
			out->w = v->pw;
			out->h = v->ph;
			out->src_w = v->src_w;
			out->src_h = v->src_h;
			memcpy(out->format, v->format, sizeof(out->format));
			out->fade = ui_clampf((float)(ui_f.now - v->t_ready) / 200000.0f, 0.0f, 1.0f);
		} else if (v->state == S_FAILED)
			snprintf(out->why, sizeof(out->why), "%s", v->why);
	}
	mp_mutex_unlock(P.mu);
	return out->state;
}

void ui_view_draw(const ui_view_ask *a, float x, float y, float w, float h, uint32_t tint)
{
	const vp_t *v;
	int k;

	if (!P.started || !(w > 0.0f) || !(h > 0.0f))
		return;
	mp_mutex_lock(P.mu);
	v = vp_find(a);
	if (v && v->state == S_READY && v->ph > 0)
		for (k = 0; k < v->nband; k++) {
			const int r0 = v->band_y[k], r1 = v->band_y[k + 1];
			const int a0 = r0 > 0 ? r0 - 1 : 0, a1 = r1 < v->ph ? r1 + 1 : v->ph;
			const float th = (float)(a1 - a0), y0 = y + h * (float)r0 / (float)v->ph;
			const float y1 = y + h * (float)r1 / (float)v->ph;

			/* (the band's texture holds its rows and the one above and below: the filter joins the bands) */
			ui_image(v->band[k], x, y0, w, y1 - y0, 0.0f, (float)(r0 - a0) / th, 1.0f, (float)(r1 - a0) / th, tint);
		}
	mp_mutex_unlock(P.mu);
}

/* ---- the workers ----------------------------------------------------------------------------------------------- */
static void th_worker(void *arg)
{
	(void)arg;
	mp_mutex_lock(P.mu);
	while (!P.quit) {
		int best = -1, waiting = 0, i;

		for (i = 0; i < TH_SLOTS; i++) {
			const th_t *t = &P.th[i];

			if (t->state == S_DONE)
				waiting++;
			else if (t->state == S_NEED && t->prio >= 0 && (best < 0 || t->prio < P.th[best].prio))
				best = i;
		}
		if (best < 0 || P.held || P.cancel || !P.th_active || waiting >= TH_WAITING) {
			mp_cond_wait(P.cv, P.mu, 250000);
			continue;
		}
		{
			th_t *t = &P.th[best];
			const uint32_t gen = t->gen;
			const int S = t->S, cw = t->cw, ch = t->ch, rad = t->rad;
			char path[UI_PATH], why[160];
			mp_image img, cut;
			int rc, ok = 0;
			int64_t t0, ms;

			t->state = S_RUN;
			P.th_running = best + 1;
			memcpy(path, t->path, sizeof(path));
			mp_mutex_unlock(P.mu);

			mp_log("ui: thumbs: start \"%s\"", base_name(path));
			t0 = mp_time_us();
			why[0] = 0;
			memset(&cut, 0, sizeof(cut));
			rc = mp_image_thumb_why(path, S, &img, why, (int)sizeof(why));
			if (rc >= 0) {
				ok = mp_image_cover(&img, cw, ch, rad, &cut) == 0;
				if (!ok)
					snprintf(why, sizeof(why), "zu wenig Speicher");
				mp_image_free(&img);
			} else if (!why[0])
				snprintf(why, sizeof(why), "Bild ist beschädigt");
			ms = (mp_time_us() - t0) / 1000;

			mp_mutex_lock(P.mu);
			if (ok)
				mp_log("ui: thumbs: \"%s\" %d x %d %s in %lld ms", base_name(path), cut.width, cut.height,
				       rc == 1 ? "from the cache" : "made", (long long)ms);
			else if (is_aborted(why))
				mp_log("ui: thumbs: \"%s\" stopped (%s) after %lld ms", base_name(path), P.held ? "a video plays" :
				       "a hold", (long long)ms);
			else
				mp_log("ui: thumbs: \"%s\": %s", base_name(path), why);
			P.th_running = 0;
			if (t->gen == gen && t->state == S_RUN) {
				if (ok) {
					t->px = cut;
					t->state = S_DONE;
					if (rc == 1)
						P.st.thumbs_cached++;
					else
						P.st.thumbs_made++;
				} else if (is_aborted(why))
					t->state = S_NEED;            /* (made again once the hold is lifted) */
				else {
					snprintf(t->why, sizeof(t->why), "%s", why);
					t->state = S_FAILED;
					P.st.thumbs_failed++;
				}
			} else if (ok)
				mp_image_free(&cut);              /* (no longer wanted) */
			mp_cond_broadcast(P.cv);
		}
	}
	mp_mutex_unlock(P.mu);
}

static void vp_worker(void *arg)
{
	(void)arg;
	mp_mutex_lock(P.mu);
	while (!P.quit) {
		int best = -1, waiting = 0, i;

		for (i = 0; i < VP_SLOTS; i++) {
			const vp_t *v = &P.vp[i];

			if (v->state == S_DONE)
				waiting++;
			else if (v->state == S_NEED && v->prio >= 0 && (best < 0 || v->prio < P.vp[best].prio))
				best = i;
		}
		if (best < 0 || P.held || P.cancel || waiting >= VP_WAITING) {
			mp_cond_wait(P.cv, P.mu, 250000);
			continue;
		}
		{
			vp_t *v = &P.vp[best];
			const uint32_t gen = v->gen;
			const int kind = v->kind, w = v->w, h = v->h, sw = v->sw, sh = v->sh, x = v->x, y = v->y, rw = v->rw,
			          rh = v->rh;
			char path[UI_PATH], why[160];
			mp_image img;
			int rc;
			int64_t t0, ms;

			v->state = S_RUN;
			P.vp_running = best + 1;
			memcpy(path, v->path, sizeof(path));
			mp_mutex_unlock(P.mu);

			if (kind == UI_VP_REGION)
				mp_log("ui: viewer: start region \"%s\" %d,%d %d x %d of %d x %d", base_name(path), x, y, rw, rh, sw,
				       sh);
			else
				mp_log("ui: viewer: start %s \"%s\"", vp_kind[kind], base_name(path));
			t0 = mp_time_us();
			why[0] = 0;
			memset(&img, 0, sizeof(img));
			if (kind == UI_VP_THUMB) {
				/* the placeholder from the cache only: decoded, it would cost on the PPU almost what the fitted
				   picture costs (console, 3 Dec: 1.8 s against 2.1 s for 12 MP) - the fitted one makes it instead */
				const int c = mp_image_thumb_cached(path, sw, &img, why, (int)sizeof(why));

				rc = c > 0 ? 0 : -1;
				if (c == 0)
					snprintf(why, sizeof(why), "%s", VP_NO_THUMB);
			} else if (kind == UI_VP_FIT)
				rc = mp_image_load(path, w, h, &img, why, (int)sizeof(why));
			else
				rc = mp_image_load_region(path, sw, sh, x, y, rw, rh, &img, why, (int)sizeof(why));
			if (rc != 0 && !why[0])
				snprintf(why, sizeof(why), "Bild ist beschädigt");
			ms = (mp_time_us() - t0) / 1000;
			/* the fitted picture's thumbnail for the cache, made from it (the gallery's card, the next placeholder) */
			if (rc == 0 && kind == UI_VP_FIT) {
				const int64_t ts = mp_time_us();

				if (mp_image_thumb_store(path, ui_thumb_size(img.src_width, img.src_height), &img) == 0)
					mp_log("ui: viewer: thumbnail \"%s\" made from the fitted picture in %lld ms", base_name(path),
					       (long long)((mp_time_us() - ts) / 1000));
			}

			mp_mutex_lock(P.mu);
			if (rc == 0)
				mp_log("ui: viewer: %s \"%s\" %d x %d (%s %d x %d) decoded in %lld ms", vp_kind[kind], base_name(path),
				       img.width, img.height, img.format, img.src_width, img.src_height, (long long)ms);
			else if (is_aborted(why))
				mp_log("ui: viewer: %s \"%s\" stopped (%s) after %lld ms", vp_kind[kind], base_name(path),
				       P.held ? "a video plays" : "no longer wanted", (long long)ms);
			else
				mp_log("ui: viewer: %s \"%s\": %s", vp_kind[kind], base_name(path), why);
			P.vp_running = 0;
			if (v->gen == gen && v->state == S_RUN) {
				if (rc == 0) {
					v->px = img;
					v->pw = img.width;
					v->ph = img.height;
					v->src_w = img.src_width;
					v->src_h = img.src_height;
					memcpy(v->format, img.format, sizeof(v->format));
					v->decode_ms = (int)ms;
					v->state = S_DONE;
					P.st.view_decodes++;
					if (kind == UI_VP_FIT) {
						P.st.win.fit_n++;
						P.st.win.fit_ms_sum += ms;
						if (ms > P.st.win.fit_ms_max)
							P.st.win.fit_ms_max = (int)ms;
					} else if (kind == UI_VP_REGION) {
						P.st.win.region_n++;
						P.st.win.region_ms_sum += ms;
						if (ms > P.st.win.region_ms_max)
							P.st.win.region_ms_max = (int)ms;
					}
				} else if (is_aborted(why))
					v->state = S_NEED;
				else {
					snprintf(v->why, sizeof(v->why), "%s", why);
					v->state = S_FAILED;
				}
			} else if (rc == 0)
				mp_image_free(&img);
			mp_cond_broadcast(P.cv);
		}
	}
	mp_mutex_unlock(P.mu);
}

/* ---- life ------------------------------------------------------------------------------------------------------ */
int ui_pics_start(void)
{
	if (P.started)
		return 0;
	memset(&P, 0, sizeof(P));
	P.mu = mp_mutex_new();
	P.cv = mp_cond_new();
	if (!P.mu || !P.cv) {
		mp_log("ui: pictures: no mutex - no thumbnails, no viewer");
		return -1;
	}
	P.started = 1;
	P.th_thread = mp_thread_start(th_worker, NULL, MP_PRIO_LOW, 512 * 1024, "thumbnails");
	P.vp_thread = mp_thread_start(vp_worker, NULL, MP_PRIO_LOW, 512 * 1024, "pictures");
	if (!P.th_thread || !P.vp_thread)
		mp_log("ui: pictures: a worker thread did not start (thumbnails %s, viewer %s)", P.th_thread ? "ok" : "no",
		       P.vp_thread ? "ok" : "no");
	return 0;
}

void ui_pics_stop(void)
{
	int i;

	if (!P.started)
		return;
	mp_mutex_lock(P.mu);
	P.quit = 1;
	mp_cond_broadcast(P.cv);
	mp_mutex_unlock(P.mu);
	mp_image_hold(1);                     /* (a decode in hand stops at once) */
	if (P.th_thread)
		mp_thread_join(P.th_thread);
	if (P.vp_thread)
		mp_thread_join(P.vp_thread);
	mp_image_hold(0);
	for (i = 0; i < TH_SLOTS; i++)
		if (P.th[i].state != S_FREE)
			th_free(&P.th[i]);
	for (i = 0; i < VP_SLOTS; i++)
		if (P.vp[i].state != S_FREE)
			vp_free(&P.vp[i]);
	mp_log("ui: pictures: the most textures at once: thumbnails %d (of %d), viewer %d (%lld KB), both %d; thumbnails "
	       "%d made, %d from the cache, %d failed; %d viewer decodes; the longest frame's textures %d us",
	       P.st.thumb_tex_max, TH_TEX, P.st.view_tex_max, (long long)(P.st.view_bytes_max / 1024), P.st.tex_max,
	       P.st.thumbs_made, P.st.thumbs_cached, P.st.thumbs_failed, P.st.view_decodes, P.st.upload_us_max);
	mp_cond_free(P.cv);
	mp_mutex_free(P.mu);
	P.started = 0;
}

void ui_pics_hold(int on, const char *why)
{
	int i, running, freed = 0;

	if (!P.started)
		return;
	on = on != 0;
	mp_mutex_lock(P.mu);
	if (on == P.held) {
		mp_mutex_unlock(P.mu);
		return;
	}
	P.held = on;
	running = (P.th_running != 0) + (P.vp_running != 0);
	if (on) {
		mp_image_hold(1);
		/* the decoded pixels waiting for their textures: the memory is the player's now (made again later) */
		for (i = 0; i < TH_SLOTS; i++)
			if (P.th[i].state == S_DONE) {
				mp_image_free(&P.th[i].px);
				P.th[i].state = S_NEED;
				freed++;
			}
		for (i = 0; i < VP_SLOTS; i++)
			if (P.vp[i].state == S_DONE) {
				vp_drop(&P.vp[i]);            /* (the ask stays: decoded again after the hold) */
				P.vp[i].state = S_NEED;
				P.vp[i].gen = ++P.gen;
				freed++;
			}
	} else if (!P.cancel)
		mp_image_hold(0);
	mp_cond_broadcast(P.cv);
	mp_mutex_unlock(P.mu);
	if (on)
		mp_log("ui: pictures: held (%s): %d decode%s stopped, %d decoded picture%s freed", why ? why : "", running,
		       running == 1 ? "" : "s", freed, freed == 1 ? "" : "s");
	else
		mp_log("ui: pictures: released (%s)", why ? why : "");
}

int ui_pics_idle(void)
{
	int idle;

	if (!P.started)
		return 1;
	mp_mutex_lock(P.mu);
	idle = !P.th_running && !P.vp_running;
	mp_mutex_unlock(P.mu);
	return idle;
}

void ui_pics_get_stats(ui_pics_stats *s)
{
	if (!P.started) {
		memset(s, 0, sizeof(*s));
		s->thumb_tex_cap = TH_TEX;
		return;
	}
	mp_mutex_lock(P.mu);
	*s = P.st;
	mp_mutex_unlock(P.mu);
	s->thumb_tex_cap = TH_TEX;
}

void ui_pics_mark(void)
{
	if (!P.started)
		return;
	mp_mutex_lock(P.mu);
	memset(&P.st.win, 0, sizeof(P.st.win));
	mp_mutex_unlock(P.mu);
}

/* ---- the frame: textures, ageing ------------------------------------------------------------------------------- */
static void vp_plan_bands(vp_t *v)
{
	const int64_t row = (int64_t)v->pw * 4;
	int rows = row > 0 ? (int)(BAND_BYTES / row) : v->ph, k, y;

	if (rows < 8)
		rows = 8;
	if (rows * MAX_BANDS < v->ph)
		rows = (v->ph + MAX_BANDS - 1) / MAX_BANDS;
	if (rows > 4094)                      /* (with the two rows of overlap at most 4096: the renderer's limit) */
		rows = 4094;
	for (k = 0, y = 0; y < v->ph && k < MAX_BANDS; k++, y += rows)
		v->band_y[k] = y;
	v->band_y[k] = v->ph;
	v->nband = k;
	v->made = 0;
}

/* makes the textures of what came, the viewer's first (in their order), then the thumbnails', within the frame's
   share; returns the bytes made */
static int64_t upload(void)
{
	int64_t budget = UPLOAD_BYTES, made = 0;
	int i;

	for (;;) {
		vp_t *v = NULL;

		for (i = 0; i < VP_SLOTS; i++)
			if (P.vp[i].state == S_DONE && P.vp[i].prio >= 0 && (!v || P.vp[i].prio < v->prio))
				v = &P.vp[i];
		if (!v)
			break;
		if (!v->nband) {
			vp_plan_bands(v);
			v->t_done = ui_f.now;
			v->frames = 0;
		}
		v->frames++;
		while (v->made < v->nband) {
			const int r0 = v->band_y[v->made], r1 = v->band_y[v->made + 1];
			const int a0 = r0 > 0 ? r0 - 1 : 0, a1 = r1 < v->ph ? r1 + 1 : v->ph;
			const int64_t bytes = (int64_t)v->pw * (a1 - a0) * 4;
			mp_tex *t;

			if (made > 0 && bytes > budget)
				break;                        /* (the frame's share is spent: the next band in the next frame) */
			t = mp_tex_create(v->pw, a1 - a0, MP_TEX_RGBA8, v->px.rgba + (size_t)a0 * (size_t)v->pw * 4);
			if (!t) {
				mp_log("ui: viewer: %s \"%s\": no texture for %d x %d (band %d of %d)", vp_kind[v->kind],
				       base_name(v->path), v->pw, a1 - a0, v->made + 1, v->nband);
				mp_image_free(&v->px);
				for (i = 0; i < v->made; i++) {
					mp_tex_free(v->band[i]);
					v->band[i] = NULL;
					P.st.view_tex--;
				}
				v->nband = v->made = 0;
				v->bytes = 0;
				snprintf(v->why, sizeof(v->why), "zu wenig Grafikspeicher");
				v->state = S_FAILED;
				break;
			}
			v->band[v->made++] = t;
			v->bytes += bytes;
			P.st.view_tex++;
			budget -= bytes;
			made += bytes;
		}
		if (v->state != S_DONE)
			continue;
		if (v->made < v->nband)
			break;                            /* (the frame's share is spent) */
		mp_image_free(&v->px);
		v->state = S_READY;
		v->t_ready = ui_f.now;
		mp_log("ui: viewer: %s \"%s\" %d x %d on screen: %d texture%s, %lld KB in %d frame%s", vp_kind[v->kind],
		       base_name(v->path), v->pw, v->ph, v->nband, v->nband == 1 ? "" : "s", (long long)(v->bytes / 1024),
		       v->frames, v->frames == 1 ? "" : "s");
		if (budget <= 0)
			break;
	}
	for (;;) {
		th_t *t = NULL;
		int64_t bytes;

		for (i = 0; i < TH_SLOTS; i++)
			if (P.th[i].state == S_DONE && P.th[i].prio >= 0 && (!t || P.th[i].prio < t->prio))
				t = &P.th[i];
		if (!t)
			break;                            /* (made but no longer wanted: no texture until wanted again) */
		bytes = (int64_t)t->px.width * t->px.height * 4;
		if (made > 0 && bytes > budget)
			break;                            /* (the frame's share is spent) */
		if (P.st.thumb_tex >= TH_TEX && !th_evict_one())
			break;                            /* (at most TH_TEX: every one alive is wanted - this one waits) */
		t->tex = mp_tex_create(t->px.width, t->px.height, MP_TEX_RGBA8, t->px.rgba);
		budget -= bytes;
		made += bytes;
		mp_image_free(&t->px);
		if (!t->tex) {
			snprintf(t->why, sizeof(t->why), "zu wenig Grafikspeicher");
			t->state = S_FAILED;
			mp_log("ui: thumbs: \"%s\": no texture", base_name(t->path));
			continue;
		}
		P.st.thumb_tex++;
		t->state = S_READY;
		t->t_ready = ui_f.now;
	}
	return made;
}

void ui_pics_update(void)
{
	const int64_t now = ui_f.now;
	int i;
	int64_t t0, bytes, view_bytes = 0;

	if (!P.started)
		return;
	mp_mutex_lock(P.mu);
	/* the gallery asked this frame or the one before: its worker works and its entries age */
	P.th_active = P.th_want_frame >= ui_f.frame - 1;
	if (P.th_active) {
		for (i = 0; i < TH_SLOTS; i++) {
			th_t *t = &P.th[i];

			if (t->state != S_FREE && t->prio < 0 && now - t->unwanted >= TH_IDLE_US)
				th_free(t);
		}
	}
	/* an unwanted decode still running: the module held until it has stopped */
	if (P.cancel_req && !P.cancel && !P.held && (P.vp_running || P.th_running)) {
		P.cancel = 1;
		P.cancel_t0 = now;
		mp_image_hold(1);
		mp_log("ui: viewer: a decode no longer wanted is stopped");
	}
	P.cancel_req = 0;
	if (P.cancel && ((!P.vp_running && !P.th_running) || now - P.cancel_t0 >= CANCEL_MAX_US)) {
		P.cancel = 0;
		if (!P.held)
			mp_image_hold(0);
		mp_cond_broadcast(P.cv);
	}
	t0 = mp_time_us();
	bytes = upload();
	if (bytes > 0) {
		const int us = (int)(mp_time_us() - t0);

		if (us > P.st.upload_us_max)
			P.st.upload_us_max = us;
		if (us > P.st.win.upload_us_max)
			P.st.win.upload_us_max = us;
		mp_cond_broadcast(P.cv);              /* (a worker may wait for the pictures to be taken) */
	}
	for (i = 0; i < VP_SLOTS; i++)
		view_bytes += P.vp[i].bytes;
	if (P.st.thumb_tex > P.st.thumb_tex_max)
		P.st.thumb_tex_max = P.st.thumb_tex;
	if (P.st.view_tex > P.st.view_tex_max)
		P.st.view_tex_max = P.st.view_tex;
	if (P.st.thumb_tex + P.st.view_tex > P.st.tex_max)
		P.st.tex_max = P.st.thumb_tex + P.st.view_tex;
	if (view_bytes > P.st.view_bytes_max)
		P.st.view_bytes_max = view_bytes;
	if (P.st.view_tex > P.st.win.view_tex_max)
		P.st.win.view_tex_max = P.st.view_tex;
	if (P.st.thumb_tex + P.st.view_tex > P.st.win.tex_max)
		P.st.win.tex_max = P.st.thumb_tex + P.st.view_tex;
	if (view_bytes > P.st.win.view_bytes_max)
		P.st.win.view_bytes_max = view_bytes;
	mp_mutex_unlock(P.mu);
}
