/* ui_worker.c - TEE Media Player PS3: the UI's worker thread (MP_PRIO_LOW, ARCHITECTURE.md "probe"): everything that
   touches a disk for the UI, one job at a time, so that the UI thread never waits for a slow USB stick.

   Jobs, the most urgent first:
     1. saving the settings (ui_worker_save: the newest text);
     2. listing a folder (ui_list_request): mp_listdir, hidden names (".*") dropped, system folders marked, every
        entry classified by its extension (folder, video, audio, other), sorted - folders first, then by name in a
        natural order (numbers by value: "Folge 2" before "Folge 10"; case and accents folded: "Ä" with "A", "ß" as
        "ss"); only the newest request is made, older ones are dropped;
     3. probes (ui_probe_want: the focused item first, then its neighbours): mp_demux_probe for files, the number of
        entries for folders, kept in a cache of 256 paths (the least recently used goes) - while playback runs
        (ui_worker_hold) none.
   Memory: the listings (4 buffers: the one shown, the one leaving in a transition, one being made, a spare) and the
   worker's mp_dirent buffer are allocated once at the start. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ui.h"

#define NLIST  4
#define CACHE  256
#define WANT   16

enum { L_FREE = 0, L_QUEUED, L_WORKING, L_READY, L_TAKEN };

typedef struct {
	char path[UI_PATH];
	uint32_t hash;
	int is_dir;
	int done;
	uint32_t used;
	ui_probe r;
} centry;

static struct {
	int running;
	mp_thread *th;
	mp_mutex *m;
	mp_cond *c;
	int quit, hold;
	/* listings */
	ui_listing *list[NLIST];
	int lstate[NLIST], lticket[NLIST], lcancel[NLIST];
	int tickets;
	/* probes */
	char want[WANT][UI_PATH];
	int want_dir[WANT], nwant;
	uint32_t stamp;
	/* the settings */
	char save_path[UI_PATH];
	char save_text[1024];
	int save_len, save_pending;
	/* the worker's own */
	mp_dirent *dir;
	char job_path[UI_PATH];
} W;

static centry cache[CACHE];

/* ---- names -------------------------------------------------------------------------------------------------------- */
static uint32_t hash_of(const char *s)    /* FNV-1a */
{
	uint32_t h = 2166136261u;

	while (*s)
		h = (h ^ (unsigned char)*s++) * 16777619u;
	return h;
}

static int ext_is(const char *name, const char *const *list)
{
	const char *dot = strrchr(name, '.');
	char e[8];
	int i;

	if (!dot || !dot[1] || strlen(dot + 1) >= sizeof(e))
		return 0;
	for (i = 0; dot[1 + i]; i++)
		e[i] = (char)(dot[1 + i] >= 'A' && dot[1 + i] <= 'Z' ? dot[1 + i] + 32 : dot[1 + i]);
	e[i] = 0;
	for (i = 0; list[i]; i++)
		if (!strcmp(e, list[i]))
			return 1;
	return 0;
}

static int kind_of(const char *name, int is_dir)
{
	static const char *const video[] = { "webm", "mkv", "mk3d", "mp4", "m4v", "mov", "ivf", "hevc", "h265", "265",
		                                 "h264", "264", "avi", "ts", "m2ts", "mts", "mpg", "mpeg", "m2v", "vob", "wmv",
		                                 "flv", "3gp", "ogv", "av1", "obu", "y4m", NULL };
	static const char *const audio[] = { "opus", "ogg", "oga", "m4a", "aac", "mp3", "flac", "wav", "ac3", "eac3",
		                                 "dts", "mka", "wma", NULL };

	if (is_dir)
		return UI_KIND_DIR;
	if (ext_is(name, video))
		return UI_KIND_VIDEO;
	if (ext_is(name, audio))
		return UI_KIND_AUDIO;
	return UI_KIND_OTHER;
}

static int system_folder(const char *name)
{
	static const char *const sys[] = { "system volume information", "$recycle.bin", "recycler", "found.000", NULL };
	char low[64];
	int i;

	if (strlen(name) >= sizeof(low))
		return 0;
	for (i = 0; name[i]; i++)
		low[i] = (char)(name[i] >= 'A' && name[i] <= 'Z' ? name[i] + 32 : name[i]);
	low[i] = 0;
	for (i = 0; sys[i]; i++)
		if (!strcmp(low, sys[i]))
			return 1;
	return 0;
}

/* ---- the natural order -------------------------------------------------------------------------------------------- */
/* U+00C0 .. U+017F folded to their base letters (ß and the ligatures approximately) */
static const char fold_c0[] = "aaaaaaaceeeeiiiidnooooo*ouuuuytsaaaaaaaceeeeiiiidnooooo/ouuuuyty";
static const char fold_100[] = "aaaaaaccccccccddddeeeeeeeeeegggggggghhhhiiiiiiiiiiiijjkkkllllllllllnnnnnnnnnoooooooo"
                               "rrrrrrssssssssttttttuuuuuuuuuuuuwwyyyzzzzzzs";
typedef char fold_c0_has_64[sizeof(fold_c0) == 65 ? 1 : -1];
typedef char fold_100_has_128[sizeof(fold_100) == 129 ? 1 : -1];

typedef struct {
	const unsigned char *p;
	int pend;                             /* a second letter to give (ß -> "ss") */
} fold_it;

static int fold_next(fold_it *it)
{
	unsigned c;
	uint32_t cp;

	if (it->pend) {
		const int r = it->pend;

		it->pend = 0;
		return r;
	}
	c = *it->p;
	if (!c)
		return 0;
	if (c < 0x80u) {
		it->p++;
		return c >= 'A' && c <= 'Z' ? (int)c + 32 : (int)c;
	}
	if ((c & 0xE0u) == 0xC0u && (it->p[1] & 0xC0u) == 0x80u) {
		cp = (c & 0x1Fu) << 6 | (it->p[1] & 0x3Fu);
		it->p += 2;
		if (cp == 0xDFu) {
			it->pend = 's';
			return 's';
		}
		if (cp >= 0xC0u && cp < 0x100u)
			return fold_c0[cp - 0xC0u];
		if (cp >= 0x100u && cp < 0x180u)
			return fold_100[cp - 0x100u];
		return (int)cp + 0x10000;
	}
	/* longer sequences and stray bytes: after every letter, in byte order */
	it->p++;
	return (int)c + 0x20000;
}

static int is_digit(int c)
{
	return c >= '0' && c <= '9';
}

int ui_natural_cmp(const char *a, const char *b)
{
	fold_it ia = { (const unsigned char *)a, 0 }, ib = { (const unsigned char *)b, 0 };

	for (;;) {
		int ca = fold_next(&ia), cb = fold_next(&ib);

		if (is_digit(ca) && is_digit(cb)) {
			/* whole numbers: by value (leading zeros skipped), then by length */
			char na[32], nb[32];
			int la = 0, lb = 0, i;

			while (is_digit(ca)) {
				if (la < 31 && !(la == 0 && ca == '0'))
					na[la++] = (char)ca;
				ca = fold_next(&ia);
			}
			while (is_digit(cb)) {
				if (lb < 31 && !(lb == 0 && cb == '0'))
					nb[lb++] = (char)cb;
				cb = fold_next(&ib);
			}
			if (la != lb)
				return la - lb;
			for (i = 0; i < la; i++)
				if (na[i] != nb[i])
					return na[i] - nb[i];
		}
		if (ca != cb)
			return ca - cb;
		if (!ca)
			return 0;
	}
}

static const ui_listing *sort_list;

static int entry_cmp(const void *x, const void *y)
{
	const ui_entry *a = x, *b = y;
	const int da = a->kind == UI_KIND_DIR, db = b->kind == UI_KIND_DIR;
	int r;

	if (da != db)
		return db - da;
	r = ui_natural_cmp(sort_list->pool + a->name, sort_list->pool + b->name);
	return r ? r : strcmp(sort_list->pool + a->name, sort_list->pool + b->name);
}

/* src into dst, cut at a code point's start when it does not fit */
static void copy_utf8(char *dst, int n, const char *src)
{
	int l = (int)strlen(src);

	if (l >= n) {
		l = n - 1;
		while (l > 0 && ((unsigned char)src[l] & 0xC0u) == 0x80u)
			l--;
	}
	memcpy(dst, src, (size_t)l);
	dst[l] = 0;
}

/* ---- jobs (the worker thread, no lock held) ------------------------------------------------------------------------ */
static void do_list(ui_listing *l)
{
	int n, i;
	size_t used = 0;
	const int64_t t0 = mp_time_us();

	l->n = 0;
	l->truncated = 0;
	n = mp_listdir(l->path, W.dir, UI_LIST_MAX + 1);
	if (n < 0) {
		l->status = -1;
		mp_log("ui: listing %s failed", l->path);
		return;
	}
	l->status = 0;
	for (i = 0; i < n; i++) {
		const mp_dirent *d = &W.dir[i];
		const size_t len = strlen(d->name);
		ui_entry *e;

		if (!len || d->name[0] == '.')
			continue;
		if (l->n >= UI_LIST_MAX || used + len + 1 > sizeof(l->pool)) {
			l->truncated = 1;
			break;
		}
		e = &l->e[l->n++];
		memcpy(l->pool + used, d->name, len + 1);
		e->name = (uint32_t)used;
		used += len + 1;
		e->kind = (uint8_t)kind_of(d->name, d->is_dir);
		e->hidden = (uint8_t)(d->is_dir && system_folder(d->name));
		e->size = d->size;
		e->mtime = d->mtime;
	}
	if (n > UI_LIST_MAX)
		l->truncated = 1;
	sort_list = l;
	qsort(l->e, (size_t)l->n, sizeof(ui_entry), entry_cmp);
	mp_log("ui: listed %s: %d entries%s (%d ms)", l->path, l->n, l->truncated ? ", more not shown" : "",
	       (int)((mp_time_us() - t0) / 1000));
}

static void do_probe(const char *path, int is_dir, ui_probe *r)
{
	const int64_t t0 = mp_time_us();

	memset(r, 0, sizeof(*r));
	if (is_dir) {
		const int n = mp_listdir(path, W.dir, UI_LIST_MAX + 1);
		int i;

		r->ok = n >= 0;
		for (i = 0; i < n; i++) {
			const mp_dirent *d = &W.dir[i];
			int k, j, at;

			if (d->name[0] == '.' || !d->name[0])
				continue;
			r->count_all++;
			k = kind_of(d->name, d->is_dir);
			if (!((k == UI_KIND_DIR && !system_folder(d->name)) || k == UI_KIND_VIDEO || k == UI_KIND_AUDIO))
				continue;
			r->count++;
			/* the first four as the browser would list them: folders first, then by name */
			for (at = 0; at < r->nnames; at++) {
				const int da = k == UI_KIND_DIR, db = r->name_kind[at] == UI_KIND_DIR;

				if (da != db ? da : ui_natural_cmp(d->name, r->names[at]) < 0)
					break;
			}
			if (at >= 4)
				continue;
			for (j = (r->nnames < 4 ? r->nnames : 3); j > at; j--) {
				memcpy(r->names[j], r->names[j - 1], sizeof(r->names[j]));
				r->name_kind[j] = r->name_kind[j - 1];
			}
			copy_utf8(r->names[at], (int)sizeof(r->names[at]), d->name);
			r->name_kind[at] = (uint8_t)k;
			if (r->nnames < 4)
				r->nnames++;
		}
		if (n > UI_LIST_MAX)
			r->count_all = UI_LIST_MAX + 1;
	} else
		r->ok = mp_demux_probe(path, &r->info) == 0;
	r->done = 1;
	r->ms = (int)((mp_time_us() - t0) / 1000);
	if (is_dir)
		mp_log("ui: probe %s: folder, %d shown / %d entries", path, r->count, r->count_all);
	else
		mp_log("ui: probe %s: %s, %s %s %dx%d, %s%s%s", path, r->ok ? "ok" : "failed",
		       r->info.format[0] ? r->info.format : "-", r->info.vcodec[0] ? r->info.vcodec : "-", r->info.width,
		       r->info.height, r->info.playable ? "playable" : "not playable", r->info.reason[0] ? ": " : "",
		       r->info.reason);
}

/* ---- the cache (with the lock) ----------------------------------------------------------------------------------- */
static centry *cache_find(const char *path, uint32_t h)
{
	int i;

	for (i = 0; i < CACHE; i++)
		if (cache[i].done && cache[i].hash == h && !strcmp(cache[i].path, path))
			return &cache[i];
	return NULL;
}

static void cache_put(const char *path, int is_dir, const ui_probe *r)
{
	const uint32_t h = hash_of(path);
	centry *e = cache_find(path, h);
	int i;

	if (!e) {
		e = &cache[0];
		for (i = 0; i < CACHE; i++) {
			if (!cache[i].done) {
				e = &cache[i];
				break;
			}
			if (cache[i].used < e->used)
				e = &cache[i];
		}
	}
	snprintf(e->path, sizeof(e->path), "%s", path);
	e->hash = h;
	e->is_dir = is_dir;
	e->r = *r;
	e->done = 1;
	e->used = ++W.stamp;
}

/* ---- the thread --------------------------------------------------------------------------------------------------- */
static void worker(void *arg)
{
	(void)arg;
	mp_mutex_lock(W.m);
	for (;;) {
		int i, best = -1;

		if (W.save_pending) {             /* (before the quit: a save asked for last is written) */
			char path[UI_PATH], text[sizeof(W.save_text)];
			const int len = W.save_len;
			int rc;

			memcpy(path, W.save_path, sizeof(path));
			memcpy(text, W.save_text, (size_t)len);
			W.save_pending = 0;
			mp_mutex_unlock(W.m);
			rc = mp_save_file(path, text, len);
			if (rc != 0)
				mp_log("ui: %s could not be saved (%d)", path, rc);
			mp_mutex_lock(W.m);
			continue;
		}
		if (W.quit)
			break;
		/* the newest listing asked for; older ones are no longer wanted */
		for (i = 0; i < NLIST; i++)
			if (W.lstate[i] == L_QUEUED && (best < 0 || W.lticket[i] > W.lticket[best]))
				best = i;
		if (best >= 0) {
			for (i = 0; i < NLIST; i++)
				if (i != best && W.lstate[i] == L_QUEUED)
					W.lstate[i] = L_FREE;
			W.lstate[best] = L_WORKING;
			W.lcancel[best] = 0;
			mp_mutex_unlock(W.m);
			do_list(W.list[best]);
			mp_mutex_lock(W.m);
			W.lstate[best] = W.lcancel[best] ? L_FREE : L_READY;
			continue;
		}
		if (!W.hold) {
			int found = -1;

			for (i = 0; i < W.nwant && found < 0; i++)
				if (!cache_find(W.want[i], hash_of(W.want[i])))
					found = i;
			if (found >= 0) {
				ui_probe r;
				const int is_dir = W.want_dir[found];

				memcpy(W.job_path, W.want[found], sizeof(W.job_path));
				mp_mutex_unlock(W.m);
				do_probe(W.job_path, is_dir, &r);
				mp_mutex_lock(W.m);
				cache_put(W.job_path, is_dir, &r);
				continue;
			}
		}
		mp_cond_wait(W.c, W.m, -1);
	}
	mp_mutex_unlock(W.m);
}

int ui_worker_start(void)
{
	int i;

	memset(&W, 0, sizeof(W));
	memset(cache, 0, sizeof(cache));
	W.m = mp_mutex_new();
	W.c = W.m ? mp_cond_new() : NULL;
	W.dir = malloc(sizeof(mp_dirent) * (UI_LIST_MAX + 1));
	for (i = 0; i < NLIST; i++)
		W.list[i] = malloc(sizeof(ui_listing));
	for (i = 0; i < NLIST; i++)
		if (!W.list[i])
			break;
	if (!W.m || !W.c || !W.dir || i < NLIST) {
		mp_log("ui: the worker has no memory");
		ui_worker_stop();
		return -1;
	}
	W.th = mp_thread_start(worker, NULL, MP_PRIO_LOW, 256 * 1024, "ui worker");
	if (!W.th) {
		ui_worker_stop();
		return -1;
	}
	W.running = 1;
	return 0;
}

void ui_worker_stop(void)
{
	int i;

	if (W.th) {
		mp_mutex_lock(W.m);
		W.quit = 1;
		mp_cond_signal(W.c);
		mp_mutex_unlock(W.m);
		mp_thread_join(W.th);             /* (a pending save is written first: it is the loop's first job) */
		W.th = NULL;
	}
	if (W.c)
		mp_cond_free(W.c);
	if (W.m)
		mp_mutex_free(W.m);
	for (i = 0; i < NLIST; i++) {
		free(W.list[i]);
		W.list[i] = NULL;
	}
	free(W.dir);
	W.dir = NULL;
	W.c = NULL;
	W.m = NULL;
	W.running = 0;
}

void ui_worker_hold(int on)
{
	if (!W.running)
		return;
	mp_mutex_lock(W.m);
	W.hold = on;
	mp_cond_signal(W.c);
	mp_mutex_unlock(W.m);
}

int ui_list_request(const char *path)
{
	int i, slot = -1, t;

	if (!W.running)
		return 0;
	mp_mutex_lock(W.m);
	for (i = 0; i < NLIST && slot < 0; i++)
		if (W.lstate[i] == L_FREE)
			slot = i;
	for (i = 0; i < NLIST && slot < 0; i++)    /* a listing asked for earlier and not taken: nobody wants it */
		if (W.lstate[i] == L_QUEUED || W.lstate[i] == L_READY)
			slot = i;
	for (i = 0; i < NLIST; i++)
		if (W.lstate[i] == L_WORKING)
			W.lcancel[i] = 1;
	if (slot < 0) {
		mp_mutex_unlock(W.m);
		mp_log("ui: no listing buffer free for %s", path);
		return 0;
	}
	t = ++W.tickets;
	snprintf(W.list[slot]->path, sizeof(W.list[slot]->path), "%s", path);
	W.lstate[slot] = L_QUEUED;
	W.lticket[slot] = t;
	mp_cond_signal(W.c);
	mp_mutex_unlock(W.m);
	return t;
}

ui_listing *ui_list_take(int ticket)
{
	ui_listing *l = NULL;
	int i;

	if (!W.running || ticket <= 0)
		return NULL;
	mp_mutex_lock(W.m);
	for (i = 0; i < NLIST; i++)
		if (W.lticket[i] == ticket && W.lstate[i] == L_READY) {
			W.lstate[i] = L_TAKEN;
			l = W.list[i];
		}
	mp_mutex_unlock(W.m);
	return l;
}

void ui_list_release(ui_listing *l)
{
	int i;

	if (!W.running || !l)
		return;
	mp_mutex_lock(W.m);
	for (i = 0; i < NLIST; i++)
		if (W.list[i] == l && W.lstate[i] == L_TAKEN)
			W.lstate[i] = L_FREE;
	mp_mutex_unlock(W.m);
}

int ui_probe_get(const char *path, ui_probe *out)
{
	centry *e;
	int r = 0;

	if (!W.running || !path)
		return 0;
	mp_mutex_lock(W.m);
	e = cache_find(path, hash_of(path));
	if (e) {
		e->used = ++W.stamp;
		if (out)
			*out = e->r;
		r = 1;
	}
	mp_mutex_unlock(W.m);
	return r;
}

void ui_probe_want(const char *const *paths, const int *is_dir, int n)
{
	int i, same;

	if (!W.running)
		return;
	if (n > WANT)
		n = WANT;
	mp_mutex_lock(W.m);
	same = n == W.nwant;
	for (i = 0; i < n && same; i++)
		same = W.want_dir[i] == is_dir[i] && !strcmp(W.want[i], paths[i]);
	if (!same) {
		for (i = 0; i < n; i++) {
			snprintf(W.want[i], sizeof(W.want[i]), "%s", paths[i]);
			W.want_dir[i] = is_dir[i];
		}
		W.nwant = n;
		mp_cond_signal(W.c);
	}
	mp_mutex_unlock(W.m);
}

void ui_worker_save(const char *path, const char *text, int len)
{
	if (!W.running) {                     /* (no worker: write it here) */
		mp_save_file(path, text, len);
		return;
	}
	if (len < 0 || len > (int)sizeof(W.save_text))
		return;
	mp_mutex_lock(W.m);
	snprintf(W.save_path, sizeof(W.save_path), "%s", path);
	memcpy(W.save_text, text, (size_t)len);
	W.save_len = len;
	W.save_pending = 1;
	mp_cond_signal(W.c);
	mp_mutex_unlock(W.m);
}
