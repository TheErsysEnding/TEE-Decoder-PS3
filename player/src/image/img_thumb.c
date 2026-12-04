/* img_thumb.c - TEE Media Player PS3, the picture module: mp_image_thumb and its cache.

   A thumbnail fits in size x size (aspect kept, never enlarged) and is kept in mp_data_dir()/thumbs/ as one file per
   picture and size: <FNV-1a 64 of the path, 16 hex digits>-<size>.tmb, holding
       0  "TMB1"                    4  version (1)            8  size asked for         12 width        16 height
       20 the picture's width       24 its height (both as displayed)                    28 its format (4 bytes)
       32 the picture file's size (64 bits)                   40 its modification time (seconds, 64 bits)
       48 the path's length         52 FNV-1a 32 of the path and the pixels             56 0 (8 bytes)
       64 the path (padded to 4 bytes), then width x height x 4 bytes RGBA
   every number big-endian, written and read byte by byte. A file is used only when everything matches: the path
   itself (no hash can mix two pictures up), the size asked for, the picture's size and time (a changed picture is
   made again), the file's length and the checksum (a cut or damaged file is made again). It is written through
   mp_save_file (a temporary file, then renamed into place).

   The cache keeps at most MP_IMAGE_THUMBS files; the oldest (by the time they were written) go. The number of files
   is counted once (the first thumbnail made in a run lists the folder - stale temporary files of a cut write are
   removed then) and kept up to date; when a new file would pass the limit, the folder is listed again and the oldest
   removed down to 90 % of it, so that the listing (2000 files: a second on the PS3's HDD) happens once per 200 new
   thumbnails. Writing, counting and removing hold the cache lock; reading and decoding do not.
   Leaf 2.7: mp_image_thumb_why says why a thumbnail cannot be made (the gallery's card of a broken picture) and whether
   it came from the cache; while the module is held (a video plays) nothing is read, decoded or written. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "img_int.h"
#include "img_sys.h"

#define VERSION    1
#define HEAD       64
#define PATH_MAX_T 1024                  /* longer paths are not cached */
#define SIZE_MAX_T 512                   /* the largest thumbnail */
#define FILE_LEN   1200

static int thumb_cap = MP_IMAGE_THUMBS;
static int cache_count = -1;             /* the .tmb files in the folder (-1: not counted yet); cache lock */
static int n_hits, n_made, n_removed;    /* (atomic) */

void img_thumb_set_cap(int files)
{
	mp_mutex *m = img_lock(IMG_LOCK_CACHE);

	thumb_cap = files > 0 ? files : MP_IMAGE_THUMBS;
	cache_count = -1;                    /* (counted again by the next write) */
	img_unlock(m);
}

void img_thumb_stats(int *hits, int *made, int *removed)
{
	if (hits)
		*hits = __atomic_load_n(&n_hits, __ATOMIC_RELAXED);
	if (made)
		*made = __atomic_load_n(&n_made, __ATOMIC_RELAXED);
	if (removed)
		*removed = __atomic_load_n(&n_removed, __ATOMIC_RELAXED);
}

static uint64_t fnv64(const char *s)
{
	uint64_t h = 0xcbf29ce484222325ull;

	while (*s) {
		h ^= (uint8_t)*s++;
		h *= 0x100000001b3ull;
	}
	return h;
}

static uint32_t fnv32(uint32_t h, const uint8_t *p, size_t n)
{
	size_t i;

	for (i = 0; i < n; i++) {
		h ^= p[i];
		h *= 16777619u;
	}
	return h;
}

static void put32(uint8_t *p, uint32_t v)
{
	p[0] = (uint8_t)(v >> 24);
	p[1] = (uint8_t)(v >> 16);
	p[2] = (uint8_t)(v >> 8);
	p[3] = (uint8_t)v;
}

static void put64(uint8_t *p, uint64_t v)
{
	put32(p, (uint32_t)(v >> 32));
	put32(p + 4, (uint32_t)v);
}

static uint32_t get32(const uint8_t *p)
{
	return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | (uint32_t)p[3];
}

static uint64_t get64(const uint8_t *p)
{
	return (uint64_t)get32(p) << 32 | get32(p + 4);
}

static int thumbs_dir(char *out, int len)
{
	const char *d = mp_data_dir();
	const size_t l = d ? strlen(d) : 0;
	int n;

	if (!l)
		return -1;
	n = snprintf(out, (size_t)len, "%s%sthumbs", d, d[l - 1] == '/' ? "" : "/");
	return n > 0 && n < len ? 0 : -1;
}

int img_thumb_file(const char *path, int size, char *out, int len)
{
	char dir[FILE_LEN];
	int n;

	if (!path || !path[0] || thumbs_dir(dir, (int)sizeof(dir)) != 0)
		return -1;
	n = snprintf(out, (size_t)len, "%s/%016llx-%d.tmb", dir, (unsigned long long)fnv64(path), size);
	return n > 0 && n < len ? 0 : -1;
}

static size_t pad4(size_t n)
{
	return (n + 3) & ~(size_t)3;
}

/* the cached thumbnail: 0 used (out filled); -1 none there; -2 there but not usable (old, damaged, another's) */
static int read_cached(const char *file, const char *path, int size, int64_t fsize, int64_t mtime, mp_image *out)
{
	const size_t plen = strlen(path);
	uint8_t head[HEAD], pbuf[PATH_MAX_T + 4];
	mp_file *f = mp_fopen(file);
	uint8_t *rgba = NULL;
	uint32_t w, h, sw, sh, sum;
	size_t npx;
	int ok = 0;

	if (!f)
		return -1;
	if (mp_fread(f, head, HEAD) != HEAD || memcmp(head, "TMB1", 4) != 0 || get32(head + 4) != VERSION ||
	    get32(head + 8) != (uint32_t)size || get32(head + 48) != plen)
		goto done;
	w = get32(head + 12);
	h = get32(head + 16);
	sw = get32(head + 20);
	sh = get32(head + 24);
	if (w < 1 || h < 1 || w > (uint32_t)size || h > (uint32_t)size || sw < w || sh < h ||
	    sw > IMG_MAX_SIDE || sh > IMG_MAX_SIDE || (int64_t)get64(head + 32) != fsize ||
	    (int64_t)get64(head + 40) != mtime)
		goto done;
	npx = (size_t)w * h * 4;
	if (mp_fsize(f) != (int64_t)(HEAD + pad4(plen) + npx))
		goto done;
	if (mp_fread(f, pbuf, (int64_t)pad4(plen)) != (int64_t)pad4(plen) || memcmp(pbuf, path, plen) != 0)
		goto done;
	if (!(rgba = (uint8_t *)img_alloc(npx)) || mp_fread(f, rgba, (int64_t)npx) != (int64_t)npx)
		goto done;
	sum = fnv32(fnv32(2166136261u, (const uint8_t *)path, plen), rgba, npx);
	if (sum != get32(head + 52))
		goto done;
	out->width = (int)w;
	out->height = (int)h;
	out->src_width = (int)sw;
	out->src_height = (int)sh;
	memcpy(out->format, head + 28, 4);
	out->format[4] = 0;
	out->rgba = rgba;
	rgba = NULL;
	ok = 1;
done:
	img_free(rgba);
	mp_fclose(f);
	return ok ? 0 : -2;
}

/* ---- the folder: counting and removing the oldest (cache lock held) -------------------------------------------- */

static const mp_dirent *sort_base;

static int by_age(const void *a, const void *b)
{
	const mp_dirent *x = &sort_base[*(const int *)a], *y = &sort_base[*(const int *)b];

	if (x->mtime != y->mtime)
		return x->mtime < y->mtime ? -1 : 1;
	return strcmp(x->name, y->name);
}

static int ends_with(const char *s, const char *tail)
{
	const size_t n = strlen(s), t = strlen(tail);

	return n >= t && strcmp(s + n - t, tail) == 0;
}

/* lists the folder, removes stale temporary files and the oldest thumbnails beyond keep (keep < 0: none); the
   thumbnails left */
static int scan(const char *dir, int keep)
{
	char file[FILE_LEN];
	mp_dirent *e;
	int *idx, max, n, i, nt = 0, left = 0, round;

	for (round = 0; round < 4; round++) {
		max = thumb_cap + 1024;
		e = (mp_dirent *)img_alloc((size_t)max * sizeof(mp_dirent));
		idx = (int *)img_alloc((size_t)max * sizeof(int));
		if (!e || !idx) {
			img_free(e);
			img_free(idx);
			return cache_count >= 0 ? cache_count : 0;
		}
		n = mp_listdir(dir, e, max);
		nt = 0;
		for (i = 0; i < n; i++) {
			if (e[i].is_dir)
				continue;
			if (ends_with(e[i].name, ".tmb"))
				idx[nt++] = i;
			else if (ends_with(e[i].name, ".tmb.tmp") &&
			         snprintf(file, sizeof(file), "%s/%s", dir, e[i].name) < (int)sizeof(file) &&
			         img_sys_remove(file) == 0)
				__atomic_add_fetch(&n_removed, 1, __ATOMIC_RELAXED);
		}
		left = nt;
		if (keep >= 0 && nt > keep) {
			sort_base = e;
			qsort(idx, (size_t)nt, sizeof(int), by_age);
			for (i = 0; i < nt && left > keep; i++)
				if (snprintf(file, sizeof(file), "%s/%s", dir, e[idx[i]].name) < (int)sizeof(file) &&
				    img_sys_remove(file) == 0) {
					left--;
					__atomic_add_fetch(&n_removed, 1, __ATOMIC_RELAXED);
				}
			mp_log("image: thumbnail cache: %d files, the oldest %d removed", nt, nt - left);
		}
		img_free(e);
		img_free(idx);
		if (n < max)                     /* (all seen; else more than max entries: again) */
			break;
	}
	return left;
}

static void write_cached(const char *file, const char *path, int size, int64_t fsize, int64_t mtime,
                         const mp_image *img, int existed)
{
	const size_t plen = strlen(path), npx = (size_t)img->width * img->height * 4;
	const size_t total = HEAD + pad4(plen) + npx;
	const int keep = thumb_cap - (thumb_cap / 10 > 1 ? thumb_cap / 10 : 1);
	char dir[FILE_LEN];
	uint8_t *buf;
	mp_mutex *m;
	int i;

	if (thumbs_dir(dir, (int)sizeof(dir)) != 0 || !(buf = (uint8_t *)img_alloc(total)))
		return;
	memset(buf, 0, HEAD + pad4(plen));
	memcpy(buf, "TMB1", 4);
	put32(buf + 4, VERSION);
	put32(buf + 8, (uint32_t)size);
	put32(buf + 12, (uint32_t)img->width);
	put32(buf + 16, (uint32_t)img->height);
	put32(buf + 20, (uint32_t)img->src_width);
	put32(buf + 24, (uint32_t)img->src_height);
	for (i = 0; i < 4 && img->format[i]; i++)
		buf[28 + i] = (uint8_t)img->format[i];
	put64(buf + 32, (uint64_t)fsize);
	put64(buf + 40, (uint64_t)mtime);
	put32(buf + 48, (uint32_t)plen);
	put32(buf + 52, fnv32(fnv32(2166136261u, (const uint8_t *)path, plen), img->rgba, npx));
	memcpy(buf + HEAD, path, plen);
	memcpy(buf + HEAD + pad4(plen), img->rgba, npx);

	m = img_lock(IMG_LOCK_CACHE);
	mp_mkdir(dir);                       /* (there already: one look) */
	if (cache_count < 0)
		cache_count = scan(dir, thumb_cap);
	if (!existed && cache_count + 1 > thumb_cap)
		cache_count = scan(dir, keep);
	if (mp_save_file(file, buf, (int64_t)total) == 0) {
		if (!existed)
			cache_count++;
		__atomic_add_fetch(&n_made, 1, __ATOMIC_RELAXED);
	} else {
		mp_log("image: thumbnail cache: %s cannot be written", file);
	}
	img_unlock(m);
	img_free(buf);
}

int mp_image_thumb_why(const char *path, int size, mp_image *out, char *err, int errlen)
{
	char file[FILE_LEN], why[160];
	int64_t fsize, mtime;
	int cached, rc, existed = 0;

	img_guard("mp_image_thumb", path);
	if (err && errlen > 0)
		err[0] = 0;
	if (!out)
		return img_fail(err, errlen, "kein Ziel");
	memset(out, 0, sizeof(*out));
	if (!path || !path[0])
		return img_fail(err, errlen, "kein Pfad");
	if (size < 1 || size > SIZE_MAX_T)
		return img_fail(err, errlen, "ungültige Größe %d", size);
	if (img_held())
		return img_fail(err, errlen, IMG_ABORTED);
	if (img_sys_stat(path, &fsize, &mtime) != 0)
		return img_fail(err, errlen, "Datei kann nicht geöffnet werden");
	cached = strlen(path) <= PATH_MAX_T && img_thumb_file(path, size, file, (int)sizeof(file)) == 0;
	if (cached) {
		rc = read_cached(file, path, size, fsize, mtime, out);
		if (rc == 0) {
			__atomic_add_fetch(&n_hits, 1, __ATOMIC_RELAXED);
			return 1;
		}
		existed = rc == -2;
	}
	if (mp_image_load(path, size, size, out, why, (int)sizeof(why)) != 0)
		return img_fail(err, errlen, "%s", why);
	/* (not written while held: the disk is the player's - and a hold that came and went made load say so) */
	if (cached && !img_held())
		write_cached(file, path, size, fsize, mtime, out, existed);
	return 0;
}

int mp_image_thumb_cached(const char *path, int size, mp_image *out, char *err, int errlen)
{
	char file[FILE_LEN];
	int64_t fsize, mtime;

	img_guard("mp_image_thumb_cached", path);
	if (err && errlen > 0)
		err[0] = 0;
	if (!out)
		return img_fail(err, errlen, "kein Ziel");
	memset(out, 0, sizeof(*out));
	if (!path || !path[0])
		return img_fail(err, errlen, "kein Pfad");
	if (size < 1 || size > SIZE_MAX_T)
		return img_fail(err, errlen, "ungültige Größe %d", size);
	if (img_held())
		return img_fail(err, errlen, IMG_ABORTED);
	if (img_sys_stat(path, &fsize, &mtime) != 0)
		return img_fail(err, errlen, "Datei kann nicht geöffnet werden");
	if (strlen(path) > PATH_MAX_T || img_thumb_file(path, size, file, (int)sizeof(file)) != 0)
		return 0;                         /* (no cache for it: as not there) */
	if (read_cached(file, path, size, fsize, mtime, out) != 0)
		return 0;
	__atomic_add_fetch(&n_hits, 1, __ATOMIC_RELAXED);
	return 1;
}

int mp_image_thumb_store(const char *path, int size, const mp_image *src)
{
	char file[FILE_LEN];
	int64_t fsize, mtime;
	int tw, th, rc, y;
	mp_image t, old;

	img_guard("mp_image_thumb_store", path);
	if (!path || !path[0] || !src || !src->rgba || size < 1 || size > SIZE_MAX_T || src->width < 1 ||
	    src->height < 1 || src->src_width < 1 || src->src_height < 1 || img_held())
		return -1;
	if (strlen(path) > PATH_MAX_T || img_thumb_file(path, size, file, (int)sizeof(file)) != 0 ||
	    img_sys_stat(path, &fsize, &mtime) != 0)
		return -1;
	memset(&old, 0, sizeof(old));
	rc = read_cached(file, path, size, fsize, mtime, &old);
	if (rc == 0) {
		mp_image_free(&old);
		return 1;                         /* (there already) */
	}
	/* the size mp_image_thumb gives: the picture fitted into size x size - from the decoded picture, which the
	   filter only makes smaller */
	img_fit(src->src_width, src->src_height, size, size, &tw, &th);
	if (tw > src->width || th > src->height)
		return -1;
	memset(&t, 0, sizeof(t));
	if (!(t.rgba = (uint8_t *)img_alloc((size_t)tw * (size_t)th * 4u)))
		return -1;
	if (tw == src->width && th == src->height) {
		memcpy(t.rgba, src->rgba, (size_t)tw * (size_t)th * 4u);
	} else {
		img_scaler *sc = img_scaler_new(src->width, src->height, tw, th, 4, t.rgba);

		if (!sc) {
			img_free(t.rgba);
			return -1;
		}
		for (y = 0; y < src->height; y++)
			img_scaler_row(sc, src->rgba + (size_t)y * (size_t)src->width * 4u);
		img_scaler_free(sc);
	}
	t.width = tw;
	t.height = th;
	t.src_width = src->src_width;
	t.src_height = src->src_height;
	memcpy(t.format, src->format, sizeof(t.format));
	if (!img_held())
		write_cached(file, path, size, fsize, mtime, &t, rc == -2);
	mp_image_free(&t);
	return 0;
}

int mp_image_thumb(const char *path, int size, mp_image *out)
{
	return mp_image_thumb_why(path, size, out, NULL, 0) >= 0 ? 0 : -1;
}
