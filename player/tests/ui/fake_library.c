/* fake_library.c - the UI's test double of mp_library.h (leaf 2.4), linked into the UI's tests and their simulator
   runs - and into the app's builds of build_all.sh while player/src/library has no mp_library_start yet (leaf 2.1
   builds the real one). Never part of the player once the real library is there.

   A plain implementation of the header's contract over the real folders - so that a test can put a file into the
   library while the app runs and see it arrive: mp_library_root()/{video,audio,bilder} (made when missing), looked at
   by a thread of its own (MP_PRIO_LOW) at once and then every MP_LIB_SCAN_MS: every folder down to MP_LIB_DEPTH
   levels listed (names starting with "." left out), each file kept in the kind mp_library_kind_of gives it in its
   folder; folders first, then files, by name in the UI's natural order (ui_natural_cmp). Media files get the
   demuxer's quick look (mp_demux_probe) once - again when their size or mtime changed - one at a time after the look,
   each finished probe a new generation; pictures, as in the real library since leaf 2.7, the picture module's look
   at their header (mp_image_info_why: format, size as displayed, shown or why not). "New": a file the library has
   not seen at its very first start and that has not been opened since
   (mp_data_dir()/library.seen, this double's own format: a line a "<kind folder>/<rel>"); a folder is new while a
   new file is inside. take_news counts the files that appeared since the look before (not on the first look).
   hold: no looks, no probes. Every function returns at once (copies under the lock; the disk only in the thread).

   The environment of a test run:
     FAKE_LIBRARY_INFO=file   probe fields instead of the demuxer's: a TSV, one file a line,
                              "<kind folder>/<rel><TAB>key=value<TAB>..." (keys: format vcodec acodec width height fps
                              (num/den) duration (seconds) title artist album rate channels playable has_video reason);
                              a rel "<folder>/" and an asterisk covers the folder's files. A file named there is not probed - the
                              sound files the demuxer of V0.0.1 cannot read yet get their tags this way, the same every
                              run whatever state leaf 2.2's demuxer is in
     FAKE_LIBRARY_LATE=list   "<seconds>:<kind folder>/<rel>;..." - the file or folder stays invisible until the app's
                              clock has run <seconds> since mp_library_start: a file "put in" while the app runs, at a
                              moment the script knows (the real put: a test copies a file into the folder)
     FAKE_LIBRARY_SCAN_MS=n   the time between looks (default MP_LIB_SCAN_MS) */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "mp_demux.h"
#include "mp_image_more.h"
#include "mp_library.h"
#include "mp_plat.h"

int ui_natural_cmp(const char *a, const char *b);   /* (src/ui/ui_worker.c: the UI's order) */

#define NLATE  32
#define REL_MAX  ((int)sizeof(((mp_lib_item *)0)->rel))
#define PATH_MAX_ ((int)sizeof(((mp_lib_item *)0)->path))
#define NINFO  256
#define SEEN_MAX (3 * MP_LIB_MAX)

static const char *const kind_dir[MP_LIB_KINDS] = { "video", "audio", "bilder" };

typedef struct {
	mp_lib_item *v;                       /* sorted: by parent, then folders first, then by name (natural) */
	int *plen;                            /* each item's parent's rel length (0: in the kind's folder) */
	int n, cap;
	int truncated;
} klist;

typedef struct {
	char key[400];                        /* "<kind folder>/<rel>", or a folder's path, a slash and an asterisk */
	mp_probe_info info;
} info_t;

static struct {
	int running;
	mp_thread *th;
	mp_mutex *m;
	mp_cond *c;
	int quit, hold;
	uint32_t gen;
	klist k[MP_LIB_KINDS];
	int looked;                           /* looks done (0: the first not finished yet) */
	int added[MP_LIB_KINDS];              /* for take_news */
	int64_t t0;
	int64_t scan_us;
	char root[400];
	char folder[MP_LIB_KINDS][420];
	/* seen files (sorted "<kind folder>/<rel>" strings) */
	char **seen;
	int nseen, seen_dirty, seen_loaded, first_start;
	/* the environment's */
	struct { int64_t at_us; char key[400]; } late[NLATE];
	int nlate;
	info_t *info;
	int ninfo;
	mp_dirent *dir;                       /* the thread's listing buffer */
} L;

/* ---- small helpers ------------------------------------------------------------------------------------------------ */
/* src into dst (n bytes), cut when longer (the callers checked the lengths: GCC cannot see that through snprintf) */
static void copy(char *dst, size_t n, const char *src)
{
	size_t l = strlen(src);

	if (l >= n)
		l = n - 1;
	memcpy(dst, src, l);
	dst[l] = 0;
}

static int ext_in(const char *name, const char *const *list)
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

int mp_library_kind_of(const char *name, int folder_kind)
{
	static const char *const video[] = { "webm", "mkv", "mk3d", "mp4", "m4v", "mov", "ivf", "hevc", "h265", "265", "avi",
		                                 "ts", "m2ts", "mpg", "mpeg", NULL };
	static const char *const audio[] = { "opus", "ogg", "oga", "m4a", "aac", "mka", "mp3", "flac", "wav", NULL };
	static const char *const sound_containers[] = { "webm", "mp4", "mkv", NULL };
	static const char *const pictures[] = { "jpg", "jpeg", "png", "bmp", "gif", NULL };

	if (!name)
		return -1;
	if (ext_in(name, audio) || (folder_kind == MP_LIB_AUDIO && ext_in(name, sound_containers)))
		return MP_LIB_AUDIO;
	if (ext_in(name, video))
		return MP_LIB_VIDEO;
	if (ext_in(name, pictures))
		return MP_LIB_PICTURES;
	return -1;
}

const char *mp_library_folder(int kind)
{
	if (kind < 0 || kind >= MP_LIB_KINDS)
		return "";
	if (!L.folder[kind][0]) {             /* (before mp_library_start: from the root as it is) */
		const char *r = mp_library_root();

		snprintf(L.folder[kind], sizeof(L.folder[kind]), "%s/%s", r ? r : "", kind_dir[kind]);
	}
	return L.folder[kind];
}

static int cmp_str(const void *a, const void *b)
{
	return strcmp(*(char *const *)a, *(char *const *)b);
}

static int seen_has(const char *key)
{
	const char *k = key;

	return L.nseen && bsearch(&k, L.seen, (size_t)L.nseen, sizeof(char *), cmp_str) != NULL;
}

static void seen_add(const char *key)
{
	char *d;
	int lo = 0, hi = L.nseen;

	if (seen_has(key) || L.nseen >= SEEN_MAX)
		return;
	while (lo < hi) {                     /* (the place that keeps them sorted) */
		const int mid = (lo + hi) / 2;

		if (strcmp(L.seen[mid], key) < 0)
			lo = mid + 1;
		else
			hi = mid;
	}
	d = malloc(strlen(key) + 1);
	if (!d)
		return;
	strcpy(d, key);
	memmove(&L.seen[lo + 1], &L.seen[lo], sizeof(char *) * (size_t)(L.nseen - lo));
	L.seen[lo] = d;
	L.nseen++;
	L.seen_dirty = 1;
}

static void key_of(char *b, int n, int kind, const char *rel)
{
	snprintf(b, (size_t)n, "%s/%s", kind_dir[kind], rel);
}

/* ---- the environment ------------------------------------------------------------------------------------------- */
static void parse_late(void)
{
	const char *e = getenv("FAKE_LIBRARY_LATE");

	while (e && *e && L.nlate < NLATE) {
		const char *semi = strchr(e, ';'), *colon = strchr(e, ':');
		const size_t len = semi ? (size_t)(semi - e) : strlen(e);

		if (colon && (size_t)(colon - e) < len) {
			const double s = atof(e);
			const size_t kl = len - (size_t)(colon + 1 - e);

			L.late[L.nlate].at_us = (int64_t)(s * 1e6);
			snprintf(L.late[L.nlate].key, sizeof(L.late[0].key), "%.*s", (int)kl, colon + 1);
			L.nlate++;
		}
		e = semi ? semi + 1 : NULL;
	}
}

static int is_late(const char *key)
{
	int i;

	for (i = 0; i < L.nlate; i++)
		if (!strcmp(L.late[i].key, key) && mp_time_us() - L.t0 < L.late[i].at_us)
			return 1;
	return 0;
}

static void parse_info(void)
{
	const char *f = getenv("FAKE_LIBRARY_INFO");
	char *buf, *line, *next;
	int64_t len;

	if (!f || !*f)
		return;
	buf = malloc(1 << 20);
	L.info = calloc(NINFO, sizeof(info_t));
	if (!buf || !L.info) {
		free(buf);
		return;
	}
	len = mp_load_file(f, buf, (1 << 20) - 1);
	if (len < 0) {
		mp_log("fake library: FAKE_LIBRARY_INFO %s cannot be read", f);
		free(buf);
		return;
	}
	buf[len] = 0;
	for (line = buf; line && *line && L.ninfo < NINFO; line = next) {
		info_t *in = &L.info[L.ninfo];
		char *tok, *tab;

		next = strchr(line, '\n');
		if (next)
			*next++ = 0;
		if (!*line || *line == '#')
			continue;
		tab = strchr(line, '\t');
		if (!tab)
			continue;
		*tab = 0;
		memset(in, 0, sizeof(*in));
		snprintf(in->key, sizeof(in->key), "%s", line);
		for (tok = tab + 1; tok && *tok; tok = tab) {
			char *eq;

			tab = strchr(tok, '\t');
			if (tab)
				*tab++ = 0;
			if (!(eq = strchr(tok, '=')))
				continue;
			*eq++ = 0;
#define STR(k, f) else if (!strcmp(tok, k)) snprintf(in->info.f, sizeof(in->info.f), "%s", eq)
			if (!strcmp(tok, "width"))
				in->info.width = atoi(eq);
			else if (!strcmp(tok, "height"))
				in->info.height = atoi(eq);
			else if (!strcmp(tok, "fps"))
				sscanf(eq, "%d/%d", &in->info.fps_num, &in->info.fps_den);
			else if (!strcmp(tok, "duration"))
				in->info.duration_us = (int64_t)(atof(eq) * 1e6 + 0.5);
			else if (!strcmp(tok, "rate"))
				in->info.audio_rate = atoi(eq);
			else if (!strcmp(tok, "channels"))
				in->info.audio_channels = atoi(eq);
			else if (!strcmp(tok, "playable"))
				in->info.playable = atoi(eq);
			else if (!strcmp(tok, "has_video"))
				in->info.has_video = atoi(eq);
			STR("format", format);
			STR("vcodec", vcodec);
			STR("acodec", acodec);
			STR("title", title);
			STR("artist", artist);
			STR("album", album);
			STR("reason", reason);
#undef STR
		}
		L.ninfo++;
	}
	free(buf);
	mp_log("fake library: %d probe overlays from %s", L.ninfo, f);
}

static const info_t *info_for(const char *key)
{
	const char *slash = strrchr(key, '/');
	int i;

	for (i = 0; i < L.ninfo; i++) {
		const char *k = L.info[i].key;
		const size_t kl = strlen(k);

		if (!strcmp(k, key))
			return &L.info[i];
		/* a folder, a slash and an asterisk: the files right in that folder */
		if (slash && kl >= 2 && k[kl - 1] == '*' && k[kl - 2] == '/' && (size_t)(slash - key) == kl - 2 &&
		    !strncmp(k, key, kl - 2))
			return &L.info[i];
	}
	return NULL;
}

/* ---- the seen file ------------------------------------------------------------------------------------------------- */
static void seen_path(char *b, int n)
{
	const char *d = mp_data_dir();
	const size_t l = d ? strlen(d) : 0;

	snprintf(b, (size_t)n, "%s%slibrary.seen", d ? d : "", l && d[l - 1] == '/' ? "" : "/");
}

static void seen_load(void)
{
	char path[600], *buf, *line, *next;
	int64_t len;

	seen_path(path, (int)sizeof(path));
	buf = malloc(4 << 20);
	if (!buf)
		return;
	len = mp_load_file(path, buf, (4 << 20) - 1);
	if (len < 0) {
		L.first_start = 1;                /* (no file: the very first start - what is there now counts as seen) */
		free(buf);
		return;
	}
	buf[len] = 0;
	for (line = buf; line && *line; line = next) {
		next = strchr(line, '\n');
		if (next)
			*next++ = 0;
		if (*line && strncmp(line, "#", 1))
			seen_add(line);
	}
	free(buf);
	L.seen_dirty = 0;
}

/* the file's text (with the lock held: the list is shared with mp_library_opened); NULL without memory */
static char *seen_text(size_t *len)
{
	size_t used, cap = 80;
	char *buf;
	int i;

	for (i = 0; i < L.nseen; i++)
		cap += strlen(L.seen[i]) + 1;
	if (!(buf = malloc(cap)))
		return NULL;
	used = (size_t)snprintf(buf, cap, "# TEE Media Player PS3 - the UI test double's library.seen\n");
	for (i = 0; i < L.nseen; i++) {
		const size_t l = strlen(L.seen[i]);

		memcpy(buf + used, L.seen[i], l);
		used += l;
		buf[used++] = '\n';
	}
	*len = used;
	return buf;
}

static void seen_write(char *text, size_t len)  /* (without the lock: the disk) */
{
	char path[600];

	if (!text)
		return;
	seen_path(path, (int)sizeof(path));
	if (mp_save_file(path, text, (int64_t)len) != 0)
		mp_log("fake library: %s cannot be written", path);
	free(text);
}

/* ---- a look ------------------------------------------------------------------------------------------------------- */
static int klist_room(klist *k)
{
	if (k->n < k->cap)
		return 1;
	{
		const int cap = k->cap ? k->cap * 2 : 256;
		mp_lib_item *v = realloc(k->v, sizeof(mp_lib_item) * (size_t)cap);
		int *p;

		if (!v)
			return 0;
		k->v = v;
		p = realloc(k->plen, sizeof(int) * (size_t)cap);
		if (!p)
			return 0;
		k->plen = p;
		k->cap = cap;
	}
	return 1;
}

static klist *sort_k;

static int item_cmp(const void *x, const void *y)
{
	const int a = *(const int *)x, b = *(const int *)y;
	const mp_lib_item *ia = &sort_k->v[a], *ib = &sort_k->v[b];
	const int pa = sort_k->plen[a], pb = sort_k->plen[b];
	int r;

	/* the parent's rel first (as bytes: only the grouping matters), then folders first, then the natural order */
	r = strncmp(ia->rel, ib->rel, (size_t)(pa < pb ? pa : pb));
	if (r || pa != pb)
		return r ? r : pa - pb;
	if (ia->is_dir != ib->is_dir)
		return ib->is_dir - ia->is_dir;
	r = ui_natural_cmp(ia->name, ib->name);
	return r ? r : strcmp(ia->name, ib->name);
}

static void klist_sort(klist *k)
{
	int *idx = malloc(sizeof(int) * (size_t)(k->n ? k->n : 1)), i;
	mp_lib_item *v = malloc(sizeof(mp_lib_item) * (size_t)(k->n ? k->n : 1));
	int *pl = malloc(sizeof(int) * (size_t)(k->n ? k->n : 1));

	if (!idx || !v || !pl) {
		free(idx);
		free(v);
		free(pl);
		return;
	}
	for (i = 0; i < k->n; i++)
		idx[i] = i;
	sort_k = k;
	qsort(idx, (size_t)k->n, sizeof(int), item_cmp);
	for (i = 0; i < k->n; i++) {
		v[i] = k->v[idx[i]];
		pl[i] = k->plen[idx[i]];
	}
	memcpy(k->v, v, sizeof(mp_lib_item) * (size_t)k->n);
	memcpy(k->plen, pl, sizeof(int) * (size_t)k->n);
	free(idx);
	free(v);
	free(pl);
}

/* lists one folder of a kind into k (recursing below), without the lock */
static void walk(int kind, klist *k, const char *dir, const char *rel, int depth)
{
	mp_dirent *ents;
	int n, i;

	n = mp_listdir(dir, L.dir, MP_LIB_MAX + 1);
	if (n <= 0)
		return;
	ents = malloc(sizeof(mp_dirent) * (size_t)n);
	if (!ents)
		return;
	memcpy(ents, L.dir, sizeof(mp_dirent) * (size_t)n);
	for (i = 0; i < n; i++) {
		const mp_dirent *e = &ents[i];
		char crel[400], cpath[600], key[420];
		mp_lib_item *it;

		if (!e->name[0] || e->name[0] == '.')
			continue;
		if (snprintf(crel, sizeof(crel), "%s%s%s", rel, rel[0] ? "/" : "", e->name) >= REL_MAX)
			continue;                     /* (a path too long for an item) */
		if (snprintf(cpath, sizeof(cpath), "%s/%s", dir, e->name) >= PATH_MAX_)
			continue;
		key_of(key, (int)sizeof(key), kind, crel);
		if (is_late(key))
			continue;
		if (!e->is_dir && mp_library_kind_of(e->name, kind) != kind)
			continue;
		if (k->n >= MP_LIB_MAX) {
			k->truncated = 1;
			break;
		}
		if (!klist_room(k))
			break;
		it = &k->v[k->n];
		memset(it, 0, sizeof(*it));
		copy(it->path, sizeof(it->path), cpath);
		copy(it->rel, sizeof(it->rel), crel);
		copy(it->name, sizeof(it->name), e->name);
		it->is_dir = e->is_dir;
		it->depth = depth;
		it->size = e->is_dir ? 0 : e->size;
		it->mtime = e->mtime;
		k->plen[k->n] = depth ? (int)strlen(rel) : 0;
		k->n++;
		if (e->is_dir && depth + 1 < MP_LIB_DEPTH)
			walk(kind, k, cpath, crel, depth + 1);
	}
	free(ents);
}

static int find_rel(const klist *k, const char *rel)
{
	int i;

	for (i = 0; i < k->n; i++)
		if (!strcmp(k->v[i].rel, rel))
			return i;
	return -1;
}

/* the folders' file counts, sizes and new marks from their files */
static void folder_figures(klist *k)
{
	int i, j;

	for (i = 0; i < k->n; i++) {
		mp_lib_item *f = &k->v[i];
		const size_t l = strlen(f->rel);

		if (!f->is_dir)
			continue;
		f->files = 0;
		f->size = 0;
		f->is_new = 0;
		for (j = 0; j < k->n; j++) {
			const mp_lib_item *c = &k->v[j];

			if (c->is_dir || strncmp(c->rel, f->rel, l) || c->rel[l] != '/')
				continue;
			f->files++;
			f->size += c->size;
			if (c->is_new)
				f->is_new = 1;
		}
	}
}

static int same_items(const klist *a, const klist *b)
{
	int i;

	if (a->n != b->n || a->truncated != b->truncated)
		return 0;
	for (i = 0; i < a->n; i++) {
		const mp_lib_item *x = &a->v[i], *y = &b->v[i];

		if (strcmp(x->rel, y->rel) || x->is_dir != y->is_dir || x->size != y->size || x->mtime != y->mtime ||
		    x->is_new != y->is_new || x->probed != y->probed || x->files != y->files)
			return 0;
	}
	return 1;
}

static void look(void)
{
	klist fresh[MP_LIB_KINDS];
	int kind, changed = 0, first;

	memset(fresh, 0, sizeof(fresh));
	for (kind = 0; kind < MP_LIB_KINDS; kind++) {
		walk(kind, &fresh[kind], L.folder[kind], "", 0);
		klist_sort(&fresh[kind]);
	}
	mp_mutex_lock(L.m);
	first = L.looked == 0;
	for (kind = 0; kind < MP_LIB_KINDS; kind++) {
		klist *f = &fresh[kind], *o = &L.k[kind];
		int i;

		for (i = 0; i < f->n; i++) {
			mp_lib_item *it = &f->v[i];
			char key[420];
			int j;

			if (it->is_dir)
				continue;
			key_of(key, (int)sizeof(key), kind, it->rel);
			if (first && L.first_start)
				seen_add(key);
			it->is_new = !seen_has(key);
			j = find_rel(o, it->rel);
			if (j >= 0 && !o->v[j].is_dir && o->v[j].size == it->size && o->v[j].mtime == it->mtime &&
			    o->v[j].probed) {
				it->probed = 1;
				it->info = o->v[j].info;
				it->width = o->v[j].width;
				it->height = o->v[j].height;
				it->playable = o->v[j].playable;
			}
			if (!first && j < 0 && it->is_new)
				L.added[kind]++;
		}
		folder_figures(f);
		if (!same_items(f, o))
			changed = 1;
		free(o->v);
		free(o->plen);
		*o = *f;
	}
	if (first && L.first_start)
		mp_log("fake library: the very first start - %d files count as seen", L.nseen);
	L.looked++;
	if (changed || first)
		L.gen++;
	mp_mutex_unlock(L.m);
}

/* the probes the look left, one at a time (none while held) */
static void probes(void)
{
	for (;;) {
		char path[600], key[420], rel[400];
		mp_probe_info info;
		const info_t *ov;
		int kind, i, found = 0, ok;

		mp_mutex_lock(L.m);
		if (L.quit || L.hold) {
			mp_mutex_unlock(L.m);
			return;
		}
		for (kind = 0; kind < MP_LIB_KINDS && !found; kind++)
			for (i = 0; i < L.k[kind].n && !found; i++)
				if (!L.k[kind].v[i].is_dir && !L.k[kind].v[i].probed) {
					snprintf(path, sizeof(path), "%s", L.k[kind].v[i].path);
					snprintf(rel, sizeof(rel), "%s", L.k[kind].v[i].rel);
					key_of(key, (int)sizeof(key), kind, rel);
					found = kind + 1;
				}
		mp_mutex_unlock(L.m);
		if (!found)
			return;
		kind = found - 1;
		memset(&info, 0, sizeof(info));
		if ((ov = info_for(key)) != NULL) {
			info = ov->info;
			ok = 1;
		} else if (kind == MP_LIB_PICTURES) {
			/* (as the real library: the picture module's header look; shown when the viewer can decode it) */
			const int rc = mp_image_info_why(path, &info.width, &info.height, info.format, (int)sizeof(info.format),
			                                 info.reason, (int)sizeof(info.reason));

			info.playable = rc == 0;
			ok = rc >= 0;
			if (rc != 0 && !info.reason[0])
				snprintf(info.reason, sizeof(info.reason), "Bild ist besch\xc3\xa4" "digt");
		} else {
			ok = mp_demux_probe(path, &info) == 0;
			if (!ok && !info.reason[0])
				snprintf(info.reason, sizeof(info.reason), "Datei kann nicht gelesen werden");
		}
		mp_mutex_lock(L.m);
		i = find_rel(&L.k[kind], rel);
		if (i >= 0 && !L.k[kind].v[i].probed) {
			mp_lib_item *it = &L.k[kind].v[i];

			it->info = info;
			it->probed = 1;
			it->playable = ok && info.playable;
			it->width = info.width;
			it->height = info.height;
			L.gen++;
		}
		mp_mutex_unlock(L.m);
	}
}

static void thread_main(void *arg)
{
	int kind;

	(void)arg;
	if (mp_mkdir(L.root) != 0)
		mp_log("fake library: %s cannot be made", L.root);
	for (kind = 0; kind < MP_LIB_KINDS; kind++)
		if (mp_mkdir(L.folder[kind]) != 0)
			mp_log("fake library: %s cannot be made", L.folder[kind]);
	parse_info();
	mp_mutex_lock(L.m);
	seen_load();
	mp_mutex_unlock(L.m);
	for (;;) {
		char *text = NULL;
		size_t len = 0;

		mp_mutex_lock(L.m);
		while (L.hold && !L.quit)
			mp_cond_wait(L.c, L.m, -1);
		if (L.quit) {
			mp_mutex_unlock(L.m);
			break;
		}
		mp_mutex_unlock(L.m);
		look();
		probes();
		mp_mutex_lock(L.m);
		if (L.seen_dirty) {
			L.seen_dirty = 0;
			text = seen_text(&len);
		}
		mp_mutex_unlock(L.m);
		seen_write(text, len);
		mp_mutex_lock(L.m);
		if (!L.quit && !L.seen_dirty)
			mp_cond_wait(L.c, L.m, L.scan_us);
		mp_mutex_unlock(L.m);
	}
	mp_mutex_lock(L.m);
	if (L.seen_dirty) {
		char *text;
		size_t len = 0;

		L.seen_dirty = 0;
		text = seen_text(&len);
		mp_mutex_unlock(L.m);
		seen_write(text, len);
	} else
		mp_mutex_unlock(L.m);
}

/* ---- the interface ------------------------------------------------------------------------------------------------- */
int mp_library_start(void)
{
	const char *r = mp_library_root(), *e = getenv("FAKE_LIBRARY_SCAN_MS");
	int kind;

	if (L.running)
		return 0;
	memset(&L, 0, sizeof(L));
	snprintf(L.root, sizeof(L.root), "%s", r ? r : "");
	for (kind = 0; kind < MP_LIB_KINDS; kind++)
		snprintf(L.folder[kind], sizeof(L.folder[kind]), "%s/%s", L.root, kind_dir[kind]);
	L.scan_us = (int64_t)(e && atoi(e) > 0 ? atoi(e) : MP_LIB_SCAN_MS) * 1000;
	L.t0 = mp_time_us();
	parse_late();
	L.m = mp_mutex_new();
	L.c = L.m ? mp_cond_new() : NULL;
	L.dir = malloc(sizeof(mp_dirent) * (MP_LIB_MAX + 1));
	L.seen = malloc(sizeof(char *) * SEEN_MAX);
	if (!L.m || !L.c || !L.dir || !L.seen) {
		mp_log("fake library: no memory");
		mp_library_stop();
		return -1;
	}
	L.running = 1;
	L.th = mp_thread_start(thread_main, NULL, MP_PRIO_LOW, 256 * 1024, "library (test double)");
	if (!L.th) {
		mp_library_stop();
		return -1;
	}
	mp_log("fake library: %s (the UI's test double of mp_library.h)%s", L.root, L.nlate ? ", with late files" : "");
	return 0;
}

void mp_library_stop(void)
{
	int kind, i;

	if (L.th) {
		mp_mutex_lock(L.m);
		L.quit = 1;
		mp_cond_broadcast(L.c);
		mp_mutex_unlock(L.m);
		mp_thread_join(L.th);
		L.th = NULL;
	}
	if (L.c)
		mp_cond_free(L.c);
	if (L.m)
		mp_mutex_free(L.m);
	for (kind = 0; kind < MP_LIB_KINDS; kind++) {
		free(L.k[kind].v);
		free(L.k[kind].plen);
	}
	for (i = 0; i < L.nseen; i++)
		free(L.seen[i]);
	free(L.seen);
	free(L.dir);
	free(L.info);
	memset(&L, 0, sizeof(L));
}

void mp_library_hold(int on)
{
	if (!L.running)
		return;
	mp_mutex_lock(L.m);
	L.hold = on != 0;
	mp_cond_broadcast(L.c);
	mp_mutex_unlock(L.m);
	mp_log("fake library: hold %s", on ? "on" : "off");
}

uint32_t mp_library_generation(void)
{
	uint32_t g;

	if (!L.running)
		return 0;
	mp_mutex_lock(L.m);
	g = L.gen;
	mp_mutex_unlock(L.m);
	return g;
}

void mp_library_stats(int kind, mp_lib_stats *s)
{
	int i;

	memset(s, 0, sizeof(*s));
	if (!L.running || kind < 0 || kind >= MP_LIB_KINDS) {
		s->scanning = 1;
		return;
	}
	mp_mutex_lock(L.m);
	s->scanning = L.looked == 0;
	s->truncated = L.k[kind].truncated;
	for (i = 0; i < L.k[kind].n; i++) {
		const mp_lib_item *it = &L.k[kind].v[i];

		if (it->is_dir)
			s->folders++;
		else {
			s->files++;
			s->bytes += it->size;
			s->new_files += it->is_new;
		}
	}
	mp_mutex_unlock(L.m);
}

int mp_library_list(int kind, const char *rel, mp_lib_item *out, int max)
{
	const size_t rl = rel ? strlen(rel) : 0;
	int i, n = 0;

	if (!L.running || kind < 0 || kind >= MP_LIB_KINDS)
		return 0;
	mp_mutex_lock(L.m);
	for (i = 0; i < L.k[kind].n; i++) {
		const mp_lib_item *it = &L.k[kind].v[i];

		if ((size_t)L.k[kind].plen[i] != rl || (rl && (strncmp(it->rel, rel, rl) || it->rel[rl] != '/')))
			continue;
		if (n < max && out)
			out[n] = *it;
		n++;
	}
	mp_mutex_unlock(L.m);
	return n;
}

int mp_library_recent(int kind, mp_lib_item *out, int max)
{
	int i, n = 0;

	if (!L.running || kind < 0 || kind >= MP_LIB_KINDS || max <= 0 || !out)
		return 0;
	mp_mutex_lock(L.m);
	/* the newest files by mtime (ties: by rel), all levels: an insertion into out, kept sorted */
	for (i = 0; i < L.k[kind].n; i++) {
		const mp_lib_item *it = &L.k[kind].v[i];
		int at, j;

		if (it->is_dir)
			continue;
		for (at = 0; at < n; at++)
			if (it->mtime > out[at].mtime || (it->mtime == out[at].mtime && strcmp(it->rel, out[at].rel) < 0))
				break;
		if (at >= max)
			continue;
		for (j = (n < max ? n : max - 1); j > at; j--)
			out[j] = out[j - 1];
		out[at] = *it;
		if (n < max)
			n++;
	}
	mp_mutex_unlock(L.m);
	return n;
}

int mp_library_find(const char *path, mp_lib_item *out)
{
	int kind, i, r = 0;

	if (!L.running || !path)
		return 0;
	mp_mutex_lock(L.m);
	for (kind = 0; kind < MP_LIB_KINDS && !r; kind++)
		for (i = 0; i < L.k[kind].n && !r; i++)
			if (!strcmp(L.k[kind].v[i].path, path)) {
				if (out)
					*out = L.k[kind].v[i];
				r = 1;
			}
	mp_mutex_unlock(L.m);
	return r;
}

void mp_library_opened(const char *path)
{
	int kind, i, hit = 0;

	if (!L.running || !path)
		return;
	mp_mutex_lock(L.m);
	for (kind = 0; kind < MP_LIB_KINDS && !hit; kind++)
		for (i = 0; i < L.k[kind].n && !hit; i++) {
			mp_lib_item *it = &L.k[kind].v[i];
			char key[420];

			if (it->is_dir || strcmp(it->path, path))
				continue;
			hit = 1;
			key_of(key, (int)sizeof(key), kind, it->rel);
			seen_add(key);
			if (it->is_new) {
				it->is_new = 0;
				folder_figures(&L.k[kind]);
				L.gen++;
			}
			mp_cond_broadcast(L.c);           /* (the thread saves library.seen) */
		}
	mp_mutex_unlock(L.m);
	mp_log("fake library: opened %s%s", path, hit ? "" : " (not in the library)");
}

void mp_library_take_news(int added[MP_LIB_KINDS])
{
	int kind;

	if (!L.running) {
		for (kind = 0; kind < MP_LIB_KINDS; kind++)
			added[kind] = 0;
		return;
	}
	mp_mutex_lock(L.m);
	for (kind = 0; kind < MP_LIB_KINDS; kind++) {
		added[kind] = L.added[kind];
		L.added[kind] = 0;
	}
	mp_mutex_unlock(L.m);
}
