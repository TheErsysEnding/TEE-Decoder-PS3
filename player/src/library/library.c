/* library.c - TEE Media Player PS3: the media library (mp_library.h; leaf 2.1 of V0.0.2), the gallery's content.

   The thread (MP_PRIO_LOW) makes <root>/video, <root>/audio and <root>/bilder (and the root) when they are missing,
   reads the seen file and then looks at the folders every MP_LIB_SCAN_MS:
   - a look lists every folder once (mp_listdir): the kinds' folders and, down to MP_LIB_DEPTH levels, every folder
     inside that belongs to the lists. A folder whose listing is the same as at the last look - the same entries that
     belong to the lists, by name, folder or file, size and mtime: an order-independent 64-bit signature and their
     number - costs nothing more. One that changed is compared entry by entry with the items the library holds: new
     entries are added, gone ones removed (a folder with everything inside), changed files updated;
   - what belongs: folders (folders inside folders down to MP_LIB_DEPTH levels: items of depth 0 - 3, files of depth
     0 - 4) and the files of the kind by their extension (mp_library_kind_of); names starting with "." and names with
     a line break are left out, and so is everything beyond MP_LIB_MAX items a kind (mp_lib_stats.truncated); a
     folder of more than LIST_MAX entries is read in part (what the listing holds is listed, nothing in it is taken
     away, and its kind is truncated as well);
   - a file is listed at once, with probed 0. A video or sound file is probed (mp_demux_probe) only when its size and
     mtime were the same at two looks in a row - TEE copies files in by FTP while the app runs, and a file still
     growing is not looked into - one file at a time after the look's listings, and again only when its size or
     mtime change. Pictures the same way, by the picture module's look at their header (leaf 2.7:
     mp_image_info_why - the format, the size as displayed, whether the viewer can show it and why not), kept in
     the probe's form (format, width, height, playable, reason) for the gallery's chips;
   - nothing inside the library is ever written or deleted: only the three folders (and the root) are made - at the
     start, and again when one goes missing (at most every REMAKE_LOOKS looks). A kind's folder that cannot be read
     while the root still lists it keeps its items; gone from the root at two looks in a row, its items go;
   - while mp_library_hold(1) the thread neither lists nor probes (the disk is the player's): it waits, and looks
     again as soon as the hold ends.
   New marks: library.seen in mp_data_dir(), plain text - a header line, then one path a line relative to the root
   ("video/Serien/Folge 1.mkv"): the files opened (mp_library_opened) and, at the very first start (no seen file, or
   one without the header), every file there at the end of the first look. A file not in it is new; files there
   before the first look of a start are new but not news (mp_library_take_news counts the files that appear while
   the library runs). The file is written whole by the thread through mp_save_file (a temporary file, then a rename:
   a write cut short loses nothing), never while held (an opened mark then waits for the hold's end or the stop), and
   on each write the paths whose files are gone are dropped - only when the library knows everything (its first look
   done, no kind truncated).
   Locking: one mutex. The thread lists and probes without it, prepares new items and sorted arrays without it (only
   it writes them, so it reads them without it too) and takes it to link what it prepared, to change what the
   interface reads, to recompute the folders' counts and to store a probe's result. The interface's functions take it
   for their copies (no allocation, no pointer into the library's memory handed out). The mutex and its condition
   variable are made by the first mp_library_start and kept, so that every function is safe at any time - before the
   start, after the stop; mp_library_generation is an atomic counter (no lock). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "lib_int.h"
#include "mp_demux.h"
#include "mp_image_more.h"
#include "mp_library.h"
#include "mp_plat.h"

#define SEEN_FILE     "library.seen"
#define SEEN_HEADER   "# TEE Media Player PS3 library.seen"
#define BLOCK_BITS    8
#define BLOCK_NODES   (1 << BLOCK_BITS)
/* every kind's items and own folder, twice over: a changed folder's new items are made before its gone ones are freed */
#define MAX_NODES     (2 * MP_LIB_KINDS * (MP_LIB_MAX + 1))
#define MAX_BLOCKS    ((MAX_NODES + BLOCK_NODES - 1) / BLOCK_NODES)
#define BUCKETS       8192               /* the items' hash table (a power of two) */
#define LIST_FIRST    256                /* the listing buffer's entries at first ... */
#define LIST_MAX      8192               /* ... and at most: a folder with more entries is read in part */
#define REMAKE_LOOKS  10                 /* a missing folder is made again at most every 10 looks */
#define GONE_LOOKS    2                  /* a kind's folder gone at two looks in a row: its items go */
#define STACK         (256 * 1024)
#define LOG_NAMES     8                  /* additions and removals named in the log, each, a look */
#define LOG_PROBES    16                 /* probes named in the log a look */
#define REL_MAX       384                /* mp_lib_item.rel */
#define PATH_MAX_     512                /* mp_lib_item.path */

typedef struct {
	char *rel;                            /* relative to its kind's folder ("" for that folder); NULL: a free slot */
	lib_blob *probe;                      /* video / sound files: the probe's result, NULL until probed */
	int32_t *child;                       /* folders: the items inside - folders first, then files, natural order */
	int64_t size, mtime;                  /* files: as listed; folders: size of the files inside, their own mtime */
	uint64_t sig;                         /* folders: the signature of the last listing compared */
	uint32_t hash, uid, mark;             /* hash of (kind, rel); a number of its own; the last look that listed it */
	int32_t hnext;                        /* the next item in its bucket (a free slot: the next free slot) */
	int32_t parent;                       /* the folder it is in (-1: a kind's own folder) */
	int32_t nchild;
	int32_t files, new_files, nitems;     /* folders: files inside (all levels), new ones, items inside */
	int32_t sig_n;                        /* folders: entries that belonged at the last listing (-1: never listed) */
	int32_t npending;                     /* folders: their media files (pictures too) not probed yet */
	uint16_t name;                        /* the name's offset in rel */
	int8_t kind, depth;                   /* depth -1: a kind's own folder */
	uint8_t is_dir, is_new, probed, playable;
	uint8_t stable;                       /* files: looks in a row with the same size and mtime (up to 255) */
	uint8_t skipped;                      /* folders: entries left out at the last change (no room, a listing in part) */
	uint8_t force;                        /* folders: compared at the next look even if the listing is the same */
	uint8_t gone;                         /* (with m) unlinked: out of the recent list before its slot is freed */
} node;

typedef struct {
	int32_t idx;
	uint32_t uid;
} queued;

typedef struct {
	int32_t idx;
	int64_t size, mtime;
} update;

static struct {
	/* made by the first mp_library_start and kept */
	mp_mutex *m;                          /* (atomic pointer) the state below */
	mp_cond *c;                           /* with m: the thread's waits */
	mp_mutex *life;                       /* mp_library_start and mp_library_stop one at a time */

	/* with m: what the interface reads (the thread writes it only with m held) */
	int running;
	node *block[MAX_BLOCKS];
	int32_t *bucket;
	int32_t root[MP_LIB_KINDS];           /* each kind's own folder */
	int32_t *recent[MP_LIB_KINDS];        /* the kind's files by mtime, newest first */
	int nrecent[MP_LIB_KINDS];
	mp_lib_stats stats[MP_LIB_KINDS];
	int news[MP_LIB_KINDS];               /* files that appeared since the last mp_library_take_news */
	lib_set seen;                         /* paths relative to the root */
	uint32_t seen_ver;                    /* changes of seen */
	int seen_dirty;                       /* seen differs from the file */
	int wake;                             /* the thread has something to write */

	/* the thread's own (and mp_library_start's / mp_library_stop's while no thread runs) */
	mp_thread *th;
	int nblocks;
	int32_t used, free_head;
	uint32_t uid_next, look;
	int items[MP_LIB_KINDS];              /* items held a kind (without its own folder) */
	int dirty[MP_LIB_KINDS];              /* changed in this look */
	int gone[MP_LIB_KINDS];               /* looks in a row the kind's folder was gone */
	uint32_t remade[MP_LIB_KINDS];        /* the look its folder was last made again (0: not yet) */
	int unreadable_logged;
	int first_start, first_done;
	int seen_failed;
	mp_dirent *ls;                        /* a folder's listing */
	int ls_cap;
	char path[PATH_MAX_ + 8];             /* the folder being looked at */
	int32_t *ent; int cent;               /* the listing's entries that belong */
	int32_t *add; int cadd;               /* entries to add */
	int32_t *rem; int crem;               /* items gone */
	int32_t *fresh; int cfresh;           /* the items made for the entries added */
	update *up; int cup;                  /* items changed */
	lib_blob **old; int cold;             /* probes of changed items, freed after the lock */
	queued *q; int nq, cq;                /* files to probe after this look's listings */
	int named_add, named_rem, n_added, n_removed, n_changed;   /* this look's, for the log */
	uint32_t listings_look, changed_look;
} S;

static const char *const kind_dir[MP_LIB_KINDS] = { "video", "audio", "bilder" };
static char root_dir[PATH_MAX_];
static char folder[MP_LIB_KINDS][PATH_MAX_];
static int folders_state;                /* (atomic) 0 not made, 1 being made, 2 made */
static uint32_t generation;              /* (atomic) */
static int hold_flag, stop_flag;         /* (atomic) */
static int interval_ms;                  /* (atomic) the tests' pace; 0: MP_LIB_SCAN_MS */
static int thread_prio = -1;             /* (atomic) the tests' priority for the thread; -1: MP_PRIO_LOW */
static struct {                          /* (atomic) the tests' counters */
	uint32_t looks_started, looks_done, listings, listings_last, changed_last, probes, seen_writes;
	int64_t look_us_last, look_us_max;
	int held, nodes;
} T;

/* ---- small things ------------------------------------------------------------------------------------------------ */

static node *N(int32_t i)
{
	return &S.block[i >> BLOCK_BITS][i & (BLOCK_NODES - 1)];
}

static mp_mutex *lockp(void)
{
	return __atomic_load_n(&S.m, __ATOMIC_ACQUIRE);
}

static void bump(void)
{
	__atomic_add_fetch(&generation, 1, __ATOMIC_ACQ_REL);
}

static int held(void)
{
	return __atomic_load_n(&hold_flag, __ATOMIC_ACQUIRE);
}

static int stopping(void)
{
	return __atomic_load_n(&stop_flag, __ATOMIC_ACQUIRE);
}

static int64_t interval_us(void)
{
	const int ms = __atomic_load_n(&interval_ms, __ATOMIC_RELAXED);

	return (int64_t)(ms > 0 ? ms : MP_LIB_SCAN_MS) * 1000;
}

static void count(uint32_t *c)
{
	__atomic_add_fetch(c, 1, __ATOMIC_RELAXED);
}

/* dst = a "/" b (b alone when a is empty); -1 when it does not fit into cap */
static int join(char *dst, size_t cap, const char *a, const char *b)
{
	const size_t la = strlen(a), lb = strlen(b), sep = la ? 1 : 0;

	if (la + sep + lb + 1 > cap)
		return -1;
	memmove(dst, a, la);
	if (sep)
		dst[la] = '/';
	memcpy(dst + la + sep, b, lb + 1);
	return 0;
}

/* an array p of cap elements of size elem with room for n (made when p is NULL, grown by doubling); NULL only when
   there is no memory (p and cap then untouched) */
static void *grow(void *p, int *cap, int n, size_t elem)
{
	int c;

	if (p && n <= *cap)
		return p;
	c = *cap > 0 ? *cap : 64;
	while (c < n)
		c *= 2;
	if (!(p = lib_realloc(p, (size_t)c * elem)))
		return NULL;
	*cap = c;
	return p;
}

/* the folders' paths, made once (any thread; one makes them, the others wait the moment it takes) */
static void folders_init(void)
{
	int expected = 0, k;

	if (__atomic_load_n(&folders_state, __ATOMIC_ACQUIRE) == 2)
		return;
	if (!__atomic_compare_exchange_n(&folders_state, &expected, 1, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
		while (__atomic_load_n(&folders_state, __ATOMIC_ACQUIRE) != 2)
			mp_sleep_us(100);
		return;
	}
	{
		const char *r = mp_library_root();
		size_t n = r ? strlen(r) : 0;

		while (n > 1 && r[n - 1] == '/')          /* (no '/' at its end) */
			n--;
		if (!r || !n || n + 8 >= sizeof(root_dir))
			r = "TEE_mediaplayer", n = strlen(r);
		memcpy(root_dir, r, n);
		root_dir[n] = 0;
	}
	for (k = 0; k < MP_LIB_KINDS; k++)
		join(folder[k], sizeof(folder[k]), root_dir, kind_dir[k]);
	__atomic_store_n(&folders_state, 2, __ATOMIC_RELEASE);
}

/* the mutexes, the condition variable and the paths, made once: the first caller makes them, a caller meanwhile
   waits the moment it takes; 0, or -1 when they cannot be made (a later call tries again) */
static int objects_state;                /* (atomic) 0 not made, 1 being made, 2 made */

static int lib_once(void)
{
	mp_mutex *m, *life;
	mp_cond *c;

	folders_init();
	for (;;) {
		int st = __atomic_load_n(&objects_state, __ATOMIC_ACQUIRE);

		if (st == 2)
			return 0;
		if (st == 0 && __atomic_compare_exchange_n(&objects_state, &st, 1, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
			break;
		mp_sleep_us(100);
	}
	m = mp_mutex_new();
	life = mp_mutex_new();
	c = mp_cond_new();
	if (!m || !life || !c) {
		mp_cond_free(c);
		mp_mutex_free(life);
		mp_mutex_free(m);
		__atomic_store_n(&objects_state, 0, __ATOMIC_RELEASE);
		return -1;
	}
	S.c = c;                              /* (before m: whoever sees m sees c and life) */
	S.life = life;
	__atomic_store_n(&S.m, m, __ATOMIC_RELEASE);
	__atomic_store_n(&objects_state, 2, __ATOMIC_RELEASE);
	return 0;
}

/* ---- the items: slots, the hash table --------------------------------------------------------------------------- */

static uint32_t node_hash(int kind, const char *rel)
{
	return lib_hash32(rel) ^ (uint32_t)(kind + 1) * 0x9E3779B1u;
}

/* the item (kind, rel), or -1 (with m, or the thread) */
static int32_t find(int kind, const char *rel)
{
	const uint32_t h = node_hash(kind, rel);
	int32_t i = S.bucket[h & (BUCKETS - 1)];

	while (i >= 0) {
		const node *n = N(i);

		if (n->hash == h && n->kind == kind && !strcmp(n->rel, rel))
			return i;
		i = n->hnext;
	}
	return -1;
}

static void link_node(int32_t i)         /* with m */
{
	node *n = N(i);
	int32_t *b = &S.bucket[n->hash & (BUCKETS - 1)];

	n->hnext = *b;
	*b = i;
}

static void unlink_node(int32_t i)       /* with m */
{
	node *n = N(i);
	int32_t *p = &S.bucket[n->hash & (BUCKETS - 1)];

	while (*p >= 0 && *p != i)
		p = &N(*p)->hnext;
	if (*p == i)
		*p = n->hnext;
	n->hnext = -1;
}

/* a free slot, zeroed (the thread; mp_library_start before it) - -1 when there is none or no memory */
static int32_t node_new(void)
{
	int32_t i;
	node *n;

	if (S.free_head >= 0) {
		i = S.free_head;
		n = N(i);
		S.free_head = n->hnext;
		memset(n, 0, sizeof(*n));
	} else {
		if (S.used == S.nblocks * BLOCK_NODES) {
			node *b;

			if (S.nblocks == MAX_BLOCKS || !(b = lib_alloc(sizeof(node) * BLOCK_NODES)))
				return -1;
			mp_mutex_lock(S.m);
			S.block[S.nblocks] = b;
			mp_mutex_unlock(S.m);
			S.nblocks++;
		}
		i = S.used++;
		n = N(i);
	}
	n->hnext = -1;
	n->parent = -1;
	n->sig_n = -1;
	n->uid = ++S.uid_next;
	__atomic_add_fetch(&T.nodes, 1, __ATOMIC_RELAXED);
	return i;
}

/* back to the free slots (the thread; the item no longer linked) */
static void node_free(int32_t i)
{
	node *n = N(i);

	lib_free(n->rel);
	lib_free(n->probe);
	lib_free(n->child);
	memset(n, 0, sizeof(*n));
	n->hnext = S.free_head;
	S.free_head = i;
	__atomic_sub_fetch(&T.nodes, 1, __ATOMIC_RELAXED);
}

static int count_tree(int32_t i)
{
	const node *n = N(i);
	int k, c = 1;

	for (k = 0; k < n->nchild; k++)
		c += count_tree(n->child[k]);
	return c;
}

static void unlink_tree(int32_t i)       /* with m */
{
	node *n = N(i);
	int k;

	for (k = 0; k < n->nchild; k++)
		unlink_tree(n->child[k]);
	unlink_node(i);
	n->gone = 1;
	S.items[n->kind]--;
}

/* with m, after unlink_tree: the kind's recent list without the items gone - it is made anew only at the end of the
   look, and their slots are freed (and may be used again) before that */
static void recent_drop_gone(int kind)
{
	int32_t *r = S.recent[kind];
	int i, j = 0;

	for (i = 0; i < S.nrecent[kind]; i++)
		if (!N(r[i])->gone)
			r[j++] = r[i];
	S.nrecent[kind] = j;
}

static void free_tree(int32_t i)         /* the thread, after unlink_tree */
{
	const node *n = N(i);
	int k;

	for (k = 0; k < n->nchild; k++)
		free_tree(n->child[k]);
	node_free(i);
}

/* "video/<rel>": the item's path in the seen file */
static int seen_key(char *dst, size_t cap, int kind, const char *rel)
{
	return join(dst, cap, kind_dir[kind], rel);
}

static int seen_has(int kind, const char *rel)   /* with m */
{
	char key[REL_MAX + 16];

	return seen_key(key, sizeof(key), kind, rel) == 0 && lib_set_has(&S.seen, key);
}

/* ---- the copies the interface hands out ---------------------------------------------------------------------------- */

static void copy_text(char *dst, size_t cap, const char *src)
{
	size_t n = strlen(src);

	if (n >= cap)
		n = cap - 1;
	memcpy(dst, src, n);
	dst[n] = 0;
}

static void fill(mp_lib_item *o, const node *n)   /* with m */
{
	if (join(o->path, sizeof(o->path), folder[n->kind], n->rel) != 0)
		o->path[0] = 0;                   /* (cannot be: every item's path was checked when it was made) */
	copy_text(o->rel, sizeof(o->rel), n->rel);
	copy_text(o->name, sizeof(o->name), n->rel + n->name);
	o->is_dir = n->is_dir;
	o->depth = n->depth;
	o->size = n->size;
	o->mtime = n->mtime;
	o->files = n->is_dir ? n->files : 0;
	o->is_new = n->is_new;
	o->probed = n->probed;
	lib_probe_unpack(n->probe, &o->info);
	o->width = n->kind == MP_LIB_PICTURES ? o->info.width : 0;   /* (pictures: their header's size, displayed) */
	o->height = n->kind == MP_LIB_PICTURES ? o->info.height : 0;
	o->playable = n->playable;
}

/* a path of the interface -> its kind and its part relative to the kind's folder (no '/' at either end); -1 when it
   is not inside one of the three folders */
static int split_path(const char *path, int *kind, char *rel)
{
	int k;

	for (k = 0; k < MP_LIB_KINDS; k++) {
		const size_t len = strlen(folder[k]);

		if (!strncmp(path, folder[k], len) && path[len] == '/') {
			const char *r = path + len;
			size_t n;

			while (*r == '/')
				r++;
			n = strlen(r);
			while (n && r[n - 1] == '/')
				n--;
			if (!n || n >= REL_MAX)
				return -1;
			memcpy(rel, r, n);
			rel[n] = 0;
			*kind = k;
			return 0;
		}
	}
	return -1;
}

/* ---- a look ---------------------------------------------------------------------------------------------------- */

static int list_folder(const char *path, int *partial)
{
	int n;

	*partial = 0;
	for (;;) {
		n = mp_listdir(path, S.ls, S.ls_cap);
		S.listings_look++;
		count(&T.listings);
		if (n < S.ls_cap || S.ls_cap >= LIST_MAX)
			break;
		{                                 /* full: a larger buffer, and again */
			int cap = S.ls_cap;
			mp_dirent *p = grow(S.ls, &cap, S.ls_cap * 2 > LIST_MAX ? LIST_MAX : S.ls_cap * 2, sizeof(mp_dirent));

			if (!p)
				break;
			S.ls = p;
			S.ls_cap = cap > LIST_MAX ? LIST_MAX : cap;
		}
	}
	if (n >= S.ls_cap)
		*partial = 1;
	return n;
}

/* 1 when entry e of folder f (its path plen long) belongs to the lists */
static int belongs(const node *f, const mp_dirent *e, size_t plen)
{
	const size_t ln = strlen(e->name), lr = strlen(f->rel);

	if (!ln || e->name[0] == '.' || strpbrk(e->name, "\r\n"))
		return 0;
	if (plen + 1 + ln >= PATH_MAX_ || lr + (lr ? 1 : 0) + ln >= REL_MAX)
		return 0;
	if (e->is_dir)
		return f->depth + 1 < MP_LIB_DEPTH;
	return mp_library_kind_of(e->name, f->kind) == f->kind;
}

static uint64_t entry_sig(const mp_dirent *e)
{
	uint64_t h = lib_hash64(e->name);

	h ^= (uint64_t)e->size * 0x9E3779B97F4A7C15ull;
	h ^= (uint64_t)e->mtime * 0xC2B2AE3D27D4EB4Full;
	if (e->is_dir)
		h ^= 0x165667B19E3779F9ull;
	return lib_mix64(h);
}

static int ent_cmp(const void *x, const void *y)
{
	const mp_dirent *a = &S.ls[*(const int32_t *)x], *b = &S.ls[*(const int32_t *)y];

	if (a->is_dir != b->is_dir)
		return a->is_dir ? -1 : 1;
	return lib_name_cmp(a->name, b->name);
}

static int node_cmp(const void *x, const void *y)
{
	const node *a = N(*(const int32_t *)x), *b = N(*(const int32_t *)y);

	if (a->is_dir != b->is_dir)
		return a->is_dir ? -1 : 1;
	return lib_name_cmp(a->rel + a->name, b->rel + b->name);
}

static void log_name(const char *what, int kind, const char *rel, int *named)
{
	if (++*named <= LOG_NAMES)
		mp_log("library: %s %s/%s", what, kind_dir[kind], rel);
}

/* folder fi changed: its listing's entries that belong (S.ent[0 .. nent) into S.ls) against its items - added, gone,
   changed - and the difference applied. 0, or -1 when there was no memory (nothing changed; compared again at the
   next look) */
static int apply(int32_t fi, int nent, int partial)
{
	node *f = N(fi);
	const int kind = f->kind;
	const uint32_t L = S.look;
	int nadd = 0, nrem = 0, nnew = 0, nup = 0, nold = 0, gone_items = 0, room, skipped = partial, cnt, k;
	int32_t *arr = NULL, *was = NULL;
	char crel[REL_MAX];

	{
		int32_t *a = grow(S.add, &S.cadd, nent, sizeof(int32_t));
		int32_t *r = a ? grow(S.rem, &S.crem, f->nchild, sizeof(int32_t)) : NULL;
		int32_t *fr = r ? grow(S.fresh, &S.cfresh, nent, sizeof(int32_t)) : NULL;
		update *u = fr ? grow(S.up, &S.cup, nent, sizeof(update)) : NULL;
		lib_blob **o = u ? grow(S.old, &S.cold, nent, sizeof(lib_blob *)) : NULL;

		S.add = a ? a : S.add;
		S.rem = r ? r : S.rem;
		S.fresh = fr ? fr : S.fresh;
		S.up = u ? u : S.up;
		S.old = o ? o : S.old;
		if (!o) {
			f->force = 1;
			return -1;
		}
	}
	/* 1. the entries the folder holds already */
	for (k = 0; k < nent; k++) {
		const mp_dirent *e = &S.ls[S.ent[k]];
		int32_t ci;

		join(crel, sizeof(crel), f->rel, e->name);
		ci = find(kind, crel);
		if (ci >= 0 && N(ci)->is_dir == (e->is_dir ? 1 : 0)) {
			node *c = N(ci);

			c->mark = L;
			if (c->mtime != e->mtime || (!c->is_dir && c->size != e->size)) {
				S.up[nup].idx = ci;
				S.up[nup].size = c->is_dir ? c->size : e->size;
				S.up[nup].mtime = e->mtime;
				nup++;
			} else if (!c->is_dir && !c->probed && c->stable < 255)
				c->stable++;
		} else
			S.add[nadd++] = S.ent[k];
	}
	/* 2. the items gone (after a listing in part none: what it did not reach may be there) */
	for (k = 0; k < f->nchild; k++) {
		node *c = N(f->child[k]);

		if (c->mark == L)
			continue;
		if (partial) {
			c->mark = L;
			continue;
		}
		S.rem[nrem++] = f->child[k];
		gone_items += count_tree(f->child[k]);
	}
	/* 3. the new ones - folders first, natural order - as many as the kind has room for */
	if (nadd > 1)
		qsort(S.add, (size_t)nadd, sizeof(int32_t), ent_cmp);
	room = MP_LIB_MAX - (S.items[kind] - gone_items);
	for (k = 0; k < nadd; k++) {
		const mp_dirent *e = &S.ls[S.add[k]];
		int32_t ni;
		node *c;

		if (room <= 0 || (ni = node_new()) < 0) {
			skipped = 1;
			continue;
		}
		c = N(ni);
		join(crel, sizeof(crel), f->rel, e->name);
		if (!(c->rel = lib_strdup(crel))) {
			node_free(ni);
			skipped = 1;
			continue;
		}
		c->name = (uint16_t)(strlen(crel) - strlen(e->name));
		c->kind = (int8_t)kind;
		c->depth = (int8_t)(f->depth + 1);
		c->is_dir = e->is_dir ? 1 : 0;
		c->size = e->is_dir ? 0 : e->size;
		c->mtime = e->mtime;
		c->parent = fi;
		c->hash = node_hash(kind, crel);
		c->mark = L;
		S.fresh[nnew++] = ni;
		room--;
	}
	/* 4. the folder's new list of items */
	cnt = f->nchild - nrem + nnew;
	if (nrem || nnew) {
		int j = 0;

		if (cnt > 0 && !(arr = lib_alloc((size_t)cnt * sizeof(int32_t)))) {
			for (k = 0; k < nnew; k++)
				node_free(S.fresh[k]);
			f->force = 1;
			return -1;
		}
		for (k = 0; k < f->nchild; k++)
			if (N(f->child[k])->mark == L)
				arr[j++] = f->child[k];
		for (k = 0; k < nnew; k++)
			arr[j++] = S.fresh[k];
		if (cnt > 1)
			qsort(arr, (size_t)cnt, sizeof(int32_t), node_cmp);
	}
	/* 5. into the lists (whatever reaches an item - the hash table, its folder's list, its kind's recent list - changes
	   here, with the lock) */
	mp_mutex_lock(S.m);
	for (k = 0; k < nrem; k++)
		unlink_tree(S.rem[k]);
	if (nrem)
		recent_drop_gone(kind);
	for (k = 0; k < nup; k++) {
		node *c = N(S.up[k].idx);

		c->size = S.up[k].size;
		c->mtime = S.up[k].mtime;
		if (!c->is_dir) {
			if (c->probe)
				S.old[nold++] = c->probe;
			c->probe = NULL;
			c->probed = 0;
			c->playable = 0;
			c->stable = 0;
		}
	}
	for (k = 0; k < nnew; k++) {
		node *c = N(S.fresh[k]);

		link_node(S.fresh[k]);
		S.items[kind]++;
		if (!c->is_dir) {
			/* (a first start: what is there before the first look is done counts as seen) */
			c->is_new = !(S.first_start && !S.first_done) && !seen_has(kind, c->rel);
			if (c->is_new && S.first_done)
				S.news[kind]++;
		}
	}
	if (nrem || nnew) {
		was = f->child;
		f->child = arr;
		f->nchild = cnt;
	}
	mp_mutex_unlock(S.m);
	/* 6. what went, freed (no one reaches it now); a folder that now leaves entries out (read in part, or no room) or no
	   longer does changes its kind's "truncated" even when no item came or went */
	if (f->skipped != (uint8_t)skipped) {
		f->skipped = (uint8_t)skipped;
		S.dirty[kind] = 1;
	}
	for (k = 0; k < nnew && S.first_done; k++)
		log_name("+", kind, N(S.fresh[k])->rel, &S.named_add);
	for (k = 0; k < nrem; k++) {
		log_name("-", kind, N(S.rem[k])->rel, &S.named_rem);
		free_tree(S.rem[k]);
	}
	for (k = 0; k < nold; k++)
		lib_free(S.old[k]);
	lib_free(was);
	if (nrem || nnew || nup)
		S.dirty[kind] = 1;
	S.n_added += nnew;
	S.n_removed += nrem;
	S.n_changed += nup;
	return 0;
}

/* the folder's media files not probed yet; those whose size and mtime stood for two looks go into the queue */
static void queue_ready(int32_t fi)
{
	node *f = N(fi);
	int k, pending = 0;

	for (k = 0; k < f->nchild; k++) {
		const node *c = N(f->child[k]);

		if (c->is_dir || c->probed)
			continue;
		pending++;
		if (c->stable >= 1) {
			queued *q = grow(S.q, &S.cq, S.nq + 1, sizeof(queued));

			if (!q)
				break;
			S.q = q;
			S.q[S.nq].idx = f->child[k];
			S.q[S.nq].uid = c->uid;
			S.nq++;
		}
	}
	f->npending = pending;
}

static int scan_folder(int32_t fi, size_t plen);

/* a kind's own folder could not be listed: gone, or only unreadable now? (the root's listing tells) */
static void kind_unreadable(int32_t fi)
{
	node *f = N(fi);
	const int kind = f->kind;
	int n, k, there = 0, partial;

	n = list_folder(root_dir, &partial);
	for (k = 0; k < n; k++)
		if (S.ls[k].is_dir && !strcmp(S.ls[k].name, kind_dir[kind]))
			there = 1;
	if (there) {                          /* there but unreadable now: its items stay */
		if (!(S.unreadable_logged & 1 << kind)) {
			S.unreadable_logged |= 1 << kind;
			mp_log("library: %s cannot be read now - its items stay", folder[kind]);
		}
		return;
	}
	if (++S.gone[kind] >= GONE_LOOKS && f->nchild) {
		mp_log("library: %s is gone - its %d items with it", folder[kind], S.items[kind]);
		if (apply(fi, 0, 0) == 0) {
			f->sig = 0;
			f->sig_n = 0;
		}
	}
	if (!S.remade[kind] || S.look - S.remade[kind] >= REMAKE_LOOKS) {
		const int r = mp_mkdir(root_dir), d = mp_mkdir(folder[kind]);

		S.remade[kind] = S.look ? S.look : 1;
		mp_log("library: %s made again: %s", folder[kind], r == 0 && d == 0 ? "done" : "failed");
	}
}

/* looks at folder fi (its path S.path, plen long) and the folders inside; 1 when cut short (stop or hold) */
static int scan_folder(int32_t fi, size_t plen)
{
	node *f = N(fi);
	int n, k, nent = 0, partial;
	uint64_t sig = 0;

	if (stopping() || held())
		return 1;
	n = list_folder(S.path, &partial);
	if (n < 0) {
		if (f->depth < 0)
			kind_unreadable(fi);
		return 0;                         /* (a folder inside: its parent lists it, so it stays as it was) */
	}
	if (f->depth < 0) {
		S.gone[f->kind] = 0;
		S.unreadable_logged &= ~(1 << f->kind);
	}
	{
		int32_t *e = grow(S.ent, &S.cent, n, sizeof(int32_t));

		if (!e)
			return 0;                     /* (no memory: as it was, again at the next look) */
		S.ent = e;
	}
	for (k = 0; k < n; k++)
		if (belongs(f, &S.ls[k], plen)) {
			S.ent[nent++] = k;
			sig += entry_sig(&S.ls[k]);
		}
	if (!f->force && !partial && f->sig_n == nent && f->sig == sig) {
		/* the same as at the last look: entries are left out only for want of room now (one read in part before -
		   since grown back under a listing's size - holds them all); the files waiting for their probe stood one
		   more look */
		const uint8_t skipped = nent > f->nchild;

		if (f->skipped != skipped) {
			f->skipped = skipped;
			S.dirty[f->kind] = 1;
		}
		if (f->npending) {
			for (k = 0; k < f->nchild; k++) {
				node *c = N(f->child[k]);

				if (!c->is_dir && !c->probed && c->stable < 255)
					c->stable++;
			}
			queue_ready(fi);
		}
	} else {
		if (apply(fi, nent, partial) == 0) {
			f->sig = sig;
			f->sig_n = nent;
			f->force = 0;
		}
		queue_ready(fi);
		S.changed_look++;
	}
	for (k = 0; k < f->nchild; k++) {
		const int32_t ci = f->child[k];
		const node *c = N(ci);
		const size_t ln = strlen(c->rel + c->name);

		if (!c->is_dir)
			break;                        /* (folders first) */
		S.path[plen] = '/';
		memcpy(S.path + plen + 1, c->rel + c->name, ln + 1);
		if (scan_folder(ci, plen + 1 + ln)) {
			S.path[plen] = 0;
			return 1;
		}
		S.path[plen] = 0;
	}
	return 0;
}

static void aggregate(int32_t fi, int *folders, int *skipped)   /* with m */
{
	node *f = N(fi);
	int64_t size = 0;
	int files = 0, fresh = 0, items = 0, k;

	for (k = 0; k < f->nchild; k++) {
		const node *c = N(f->child[k]);

		if (c->is_dir) {
			aggregate(f->child[k], folders, skipped);
			++*folders;
			files += c->files;
			size += c->size;
			fresh += c->new_files;
			items += 1 + c->nitems;
		} else {
			files++;
			size += c->size;
			fresh += c->is_new;
			items++;
		}
	}
	if (f->skipped)
		*skipped = 1;
	f->files = files;
	f->size = size;
	f->new_files = fresh;
	f->is_new = fresh > 0;
	f->nitems = items;
}

static int recent_cmp(const void *x, const void *y)
{
	const node *a = N(*(const int32_t *)x), *b = N(*(const int32_t *)y);

	if (a->mtime != b->mtime)
		return a->mtime > b->mtime ? -1 : 1;
	return lib_name_cmp(a->rel, b->rel);
}

static void collect_files(int32_t fi, int32_t *out, int *n)
{
	const node *f = N(fi);
	int k;

	for (k = 0; k < f->nchild; k++) {
		if (N(f->child[k])->is_dir)
			collect_files(f->child[k], out, n);
		else
			out[(*n)++] = f->child[k];
	}
}

static void count_files(int32_t fi, int *n)
{
	const node *f = N(fi);
	int k;

	for (k = 0; k < f->nchild; k++) {
		if (N(f->child[k])->is_dir)
			count_files(f->child[k], n);
		else
			++*n;
	}
}

/* the kind's files, newest first (made without the lock: only the thread writes what it reads) */
static int32_t *make_recent(int kind, int *n)
{
	int32_t *a;
	int total = 0;

	*n = 0;
	count_files(S.root[kind], &total);
	if (!total || !(a = lib_alloc((size_t)total * sizeof(int32_t))))
		return NULL;
	collect_files(S.root[kind], a, n);
	if (*n > 1)
		qsort(a, (size_t)*n, sizeof(int32_t), recent_cmp);
	return a;
}

static void add_seen_tree(int32_t fi)    /* with m: the first start - every file there counts as seen */
{
	const node *f = N(fi);
	int k;

	for (k = 0; k < f->nchild; k++) {
		const node *c = N(f->child[k]);

		if (c->is_dir)
			add_seen_tree(f->child[k]);
		else {
			char key[REL_MAX + 16];

			if (seen_key(key, sizeof(key), c->kind, c->rel) == 0 && lib_set_add(&S.seen, key) > 0)
				S.seen_ver++;
		}
	}
}

static void force_skipped(int32_t fi)    /* the folders that left entries out: compared again at the next look */
{
	node *f = N(fi);
	int k;

	if (f->skipped)
		f->force = 1;
	for (k = 0; k < f->nchild && N(f->child[k])->is_dir; k++)
		force_skipped(f->child[k]);
}

/* the end of a look (also of one cut short): the counts of the kinds that changed, their recent lists, the first
   look's work, the generation */
static void finish_look(int cut, int64_t t0)
{
	int32_t *rec[MP_LIB_KINDS] = { NULL }, *was[MP_LIB_KINDS] = { NULL };
	int nrec[MP_LIB_KINDS] = { 0 }, k, any = 0, first = !cut && !S.first_done;
	const int64_t us = mp_time_us() - t0;

	for (k = 0; k < MP_LIB_KINDS; k++)
		if (S.dirty[k])
			rec[k] = make_recent(k, &nrec[k]);
	mp_mutex_lock(S.m);
	for (k = 0; k < MP_LIB_KINDS; k++) {
		mp_lib_stats *s = &S.stats[k];
		int folders = 0, skipped = 0;
		const node *r;

		if (!S.dirty[k])
			continue;
		aggregate(S.root[k], &folders, &skipped);
		r = N(S.root[k]);
		was[k] = S.recent[k];
		S.recent[k] = rec[k];
		S.nrecent[k] = nrec[k];
		s->files = r->files;
		s->folders = folders;
		s->new_files = r->new_files;
		s->bytes = r->size;
		s->truncated = skipped;
		any = 1;
	}
	if (first) {
		S.first_done = 1;
		for (k = 0; k < MP_LIB_KINDS; k++)
			S.stats[k].scanning = 0;
		if (S.first_start) {
			for (k = 0; k < MP_LIB_KINDS; k++)
				add_seen_tree(S.root[k]);
			S.seen_dirty = 1;
		}
		any = 1;
	}
	mp_mutex_unlock(S.m);
	for (k = 0; k < MP_LIB_KINDS; k++) {
		lib_free(was[k]);
		/* entries left out for want of room: compared again once there is room */
		if (S.dirty[k] && S.stats[k].truncated && S.items[k] < MP_LIB_MAX)
			force_skipped(S.root[k]);
		S.dirty[k] = 0;
	}
	if (any)
		bump();
	if (first)
		mp_log("library: first look in %lld ms (%u listings): video %d files in %d folders, audio %d in %d, "
		       "pictures %d in %d%s", (long long)(us / 1000), S.listings_look, S.stats[0].files, S.stats[0].folders,
		       S.stats[1].files, S.stats[1].folders, S.stats[2].files, S.stats[2].folders,
		       S.first_start ? " - the first start: every file there counts as seen" : "");
	else if (S.n_added || S.n_removed || S.n_changed) {
		mp_log("library: look %u: %d new, %d gone, %d changed (%lld ms, %u listings)%s", S.look, S.n_added,
		       S.n_removed, S.n_changed, (long long)(us / 1000), S.listings_look, cut ? " - cut short" : "");
		if (S.named_add > LOG_NAMES || S.named_rem > LOG_NAMES)
			mp_log("library: (%d new and %d gone not named)", S.named_add > LOG_NAMES ? S.named_add - LOG_NAMES : 0,
			       S.named_rem > LOG_NAMES ? S.named_rem - LOG_NAMES : 0);
	}
	if (!cut) {
		__atomic_store_n(&T.look_us_last, us, __ATOMIC_RELAXED);
		if (us > __atomic_load_n(&T.look_us_max, __ATOMIC_RELAXED))
			__atomic_store_n(&T.look_us_max, us, __ATOMIC_RELAXED);
		__atomic_store_n(&T.listings_last, S.listings_look, __ATOMIC_RELAXED);
		__atomic_store_n(&T.changed_last, S.changed_look, __ATOMIC_RELAXED);
	}
}

/* one look: every folder listed; 1 when cut short */
static int look(void)
{
	const int64_t t0 = mp_time_us();
	int k, cut = 0;

	count(&T.looks_started);
	S.look++;
	S.nq = 0;
	S.listings_look = S.changed_look = 0;
	S.named_add = S.named_rem = S.n_added = S.n_removed = S.n_changed = 0;
	for (k = 0; k < MP_LIB_KINDS && !cut; k++) {
		const size_t len = strlen(folder[k]);

		memcpy(S.path, folder[k], len + 1);
		cut = scan_folder(S.root[k], len);
	}
	finish_look(cut, t0);
	return cut;
}

/* the files whose size stood, one at a time, until the queue is empty, the next look is due (but at least half an
   interval of probes a look), a hold or the stop */
static void probe_queue(int64_t t0)
{
	const int64_t p0 = mp_time_us(), end = t0 + interval_us() > p0 + interval_us() / 2 ?
	                                       t0 + interval_us() : p0 + interval_us() / 2;
	int k, named = 0, done = 0;

	for (k = 0; k < S.nq; k++) {
		node *c = N(S.q[k].idx);
		char path[PATH_MAX_];
		mp_probe_info info;
		lib_blob *b;
		int64_t t;
		int rc;

		if (stopping() || held() || mp_time_us() >= end)
			break;
		if (!c->rel || c->uid != S.q[k].uid || c->is_dir || c->probed)
			continue;
		if (join(path, sizeof(path), folder[c->kind], c->rel) != 0)
			continue;
		t = mp_time_us();
		if (c->kind == MP_LIB_PICTURES) {
			/* a picture: its header (the picture module); shown when the viewer can decode it, else why not */
			memset(&info, 0, sizeof(info));
			rc = mp_image_info_why(path, &info.width, &info.height, info.format, (int)sizeof(info.format),
			                       info.reason, (int)sizeof(info.reason));
			info.playable = rc == 0;
			if (rc != 0 && !info.reason[0])
				snprintf(info.reason, sizeof(info.reason), "%s", "Bild ist beschädigt");
			rc = rc > 0 ? 0 : rc;
		} else {
			rc = mp_demux_probe(path, &info);
		}
		t = mp_time_us() - t;
		count(&T.probes);
		if (!(b = lib_probe_pack(&info)))
			continue;                     /* (no memory: probed again at a later look) */
		mp_mutex_lock(S.m);
		c->probe = b;
		c->probed = 1;
		c->playable = info.playable ? 1 : 0;
		mp_mutex_unlock(S.m);
		if (c->parent >= 0 && N(c->parent)->npending > 0)
			N(c->parent)->npending--;
		bump();
		done++;
		if (++named <= LOG_PROBES) {
			if (c->kind == MP_LIB_PICTURES)
				mp_log("library: probe %s/%s: %s %dx%d - %s (%lld ms)", kind_dir[c->kind], c->rel,
				       info.format[0] ? info.format : "?", info.width, info.height,
				       info.playable ? "shown" : info.reason, (long long)(t / 1000));
			else if (rc == 0 && info.playable && info.vcodec[0])
				mp_log("library: probe %s/%s: %s %s %dx%d %s %lld ms - playable (%lld ms)", kind_dir[c->kind], c->rel,
				       info.format, info.vcodec, info.width, info.height, info.acodec[0] ? info.acodec : "-",
				       (long long)(info.duration_us / 1000), (long long)(t / 1000));
			else if (rc == 0 && info.playable)    /* (music: no picture) */
				mp_log("library: probe %s/%s: %s %s %d Hz %d ch %lld ms - playable (%lld ms)", kind_dir[c->kind],
				       c->rel, info.format, info.acodec[0] ? info.acodec : "-", info.audio_rate, info.audio_channels,
				       (long long)(info.duration_us / 1000), (long long)(t / 1000));
			else
				mp_log("library: probe %s/%s: %s - %s (%lld ms)", kind_dir[c->kind], c->rel,
				       info.format[0] ? info.format : "?", info.reason[0] ? info.reason : "not playable",
				       (long long)(t / 1000));
		}
	}
	if (named > LOG_PROBES)
		mp_log("library: %d probes in %lld ms (%d not named)", done, (long long)((mp_time_us() - p0) / 1000),
		       named - LOG_PROBES);
	S.nq = 0;
}

/* ---- the seen file ------------------------------------------------------------------------------------------------- */

static int seen_present(const char *key, void *ctx)   /* with m: the key names a file the library holds */
{
	int k;

	(void)ctx;
	for (k = 0; k < MP_LIB_KINDS; k++) {
		const size_t len = strlen(kind_dir[k]);

		if (!strncmp(key, kind_dir[k], len) && key[len] == '/') {
			const int32_t i = find(k, key + len + 1);

			return i >= 0 && !N(i)->is_dir;
		}
	}
	return 0;
}

static int str_cmp(const void *x, const void *y)
{
	return strcmp(*(char *const *)x, *(char *const *)y);
}

static void seen_path(char *dst, size_t cap)
{
	if (join(dst, cap, mp_data_dir(), SEEN_FILE) != 0)
		copy_text(dst, cap, SEEN_FILE);
}

/* writes library.seen when it differs from what the library holds (not while held unless always) */
static void seen_write(int always)
{
	char path[PATH_MAX_ + 32], **list = NULL, *text = NULL;
	uint32_t ver, i, n = 0;
	size_t len = 0, cap;
	int complete, k, rc = -1;

	mp_mutex_lock(S.m);
	if (!S.seen_dirty || (!always && held())) {
		mp_mutex_unlock(S.m);
		return;
	}
	/* the paths whose files are gone go - when the library knows everything */
	complete = S.first_done;
	for (k = 0; k < MP_LIB_KINDS; k++)
		if (S.stats[k].truncated)
			complete = 0;
	if (complete)
		lib_set_keep(&S.seen, seen_present, NULL);
	ver = S.seen_ver;
	if (S.seen.n && !(list = lib_alloc((size_t)S.seen.n * sizeof(char *)))) {
		mp_mutex_unlock(S.m);
		return;                           /* (no memory: again later) */
	}
	cap = sizeof(SEEN_HEADER) + 2;
	for (i = 0; i < S.seen.cap; i++)
		if (S.seen.str[i]) {
			list[n++] = S.seen.str[i];
			cap += strlen(S.seen.str[i]) + 1;
		}
	mp_mutex_unlock(S.m);
	/* (the strings stay: only this thread frees them - lib_set_keep above, the stop) */
	if (n > 1)
		qsort(list, n, sizeof(char *), str_cmp);
	if ((text = lib_alloc(cap))) {
		len = (size_t)snprintf(text, cap, "%s\n", SEEN_HEADER);
		for (i = 0; i < n; i++) {
			const size_t l = strlen(list[i]);

			memcpy(text + len, list[i], l);
			text[len + l] = '\n';
			len += l + 1;
		}
		seen_path(path, sizeof(path));
		rc = mp_save_file(path, text, (int64_t)len);
	}
	lib_free(text);
	lib_free(list);
	mp_mutex_lock(S.m);
	if (rc == 0 && S.seen_ver == ver)
		S.seen_dirty = 0;
	mp_mutex_unlock(S.m);
	if (rc == 0) {
		count(&T.seen_writes);
		S.seen_failed = 0;
	} else if (!S.seen_failed) {
		S.seen_failed = 1;
		mp_log("library: %s/%s cannot be written - tried again at the next looks", mp_data_dir(), SEEN_FILE);
	}
}

static void seen_load(void)
{
	static const int64_t sizes[] = { 64 << 10, 1 << 20, 8 << 20, 32 << 20 };
	char path[PATH_MAX_ + 32], *buf = NULL;
	lib_set tmp = { NULL, NULL, 0, 0 };
	int64_t rc = -1, at;
	uint32_t i, added = 0;
	unsigned k;

	seen_path(path, sizeof(path));
	for (k = 0; k < sizeof(sizes) / sizeof(sizes[0]); k++) {
		if (!(buf = lib_alloc((size_t)sizes[k] + 1)))
			break;
		if ((rc = mp_load_file(path, buf, sizes[k])) != -3)
			break;
		lib_free(buf);
		buf = NULL;
	}
	if (!buf || rc < 0 || rc < (int64_t)strlen(SEEN_HEADER) || memcmp(buf, SEEN_HEADER, strlen(SEEN_HEADER)) != 0) {
		S.first_start = 1;
		mp_log("library: %s %s - the first start: the files there now count as seen", path,
		       rc == -1 ? "is not there" : rc < 0 ? "cannot be read" : "has no header of its own");
		lib_free(buf);
		return;
	}
	/* a path a line after the header; lines with a NUL in them (a damaged file) are left out */
	for (at = 0; at < rc && buf[at] != '\n'; at++)
		;
	while (at < rc) {
		int64_t end = ++at;
		int64_t len;

		while (end < rc && buf[end] != '\n')
			end++;
		len = end - at;
		if (len > 0 && buf[at + len - 1] == '\r')
			len--;
		if (len > 0 && buf[at] != '#' && len < REL_MAX + 16 && !memchr(buf + at, 0, (size_t)len)) {
			buf[at + len] = 0;
			lib_set_add(&tmp, buf + at);
		}
		at = end;
	}
	lib_free(buf);
	mp_mutex_lock(S.m);
	for (i = 0; i < tmp.cap; i++)
		if (tmp.str[i] && lib_set_add(&S.seen, tmp.str[i]) > 0)
			added++;
	mp_mutex_unlock(S.m);
	lib_set_clear(&tmp);
	S.first_start = 0;
	mp_log("library: %s: %u paths opened or there before", path, added);
}

/* ---- the thread ------------------------------------------------------------------------------------------------------ */

static void make_folders(void)
{
	int ok = mp_mkdir(root_dir) == 0, k;

	for (k = 0; k < MP_LIB_KINDS; k++)
		ok = mp_mkdir(folder[k]) == 0 && ok;
	mp_log("library: %s with video/, audio/, bilder/%s", root_dir, ok ? "" : " - NOT every folder could be made");
}

static void lib_main(void *arg)
{
	(void)arg;
	make_folders();
	seen_load();
	for (;;) {
		int64_t t0;

		mp_mutex_lock(S.m);
		while (!stopping() && held()) {
			__atomic_store_n(&T.held, 1, __ATOMIC_RELEASE);
			mp_cond_wait(S.c, S.m, -1);
		}
		__atomic_store_n(&T.held, 0, __ATOMIC_RELEASE);
		mp_mutex_unlock(S.m);
		if (stopping())
			break;
		t0 = mp_time_us();
		if (!look()) {
			probe_queue(t0);
			count(&T.looks_done);
		}
		seen_write(0);
		mp_mutex_lock(S.m);
		while (!stopping() && !held()) {
			const int64_t left = t0 + interval_us() - mp_time_us();

			if (S.wake) {
				S.wake = 0;
				mp_mutex_unlock(S.m);
				seen_write(0);
				mp_mutex_lock(S.m);
				continue;
			}
			if (left <= 0)
				break;
			mp_cond_wait(S.c, S.m, left);
		}
		mp_mutex_unlock(S.m);
	}
	seen_write(1);                        /* (the app ends: an opened mark is kept even while held) */
}

/* ---- start and stop ---------------------------------------------------------------------------------------------- */

static void state_free(void)             /* the thread gone (or never started) */
{
	node *blocks[MAX_BLOCKS];
	int32_t *bucket, *recent[MP_LIB_KINDS];
	lib_set seen;
	int nblocks = S.nblocks, used = S.used, k, i;

	mp_mutex_lock(S.m);
	S.running = 0;
	memcpy(blocks, S.block, sizeof(blocks));
	memset(S.block, 0, sizeof(S.block));
	bucket = S.bucket;
	S.bucket = NULL;
	for (k = 0; k < MP_LIB_KINDS; k++) {
		recent[k] = S.recent[k];
		S.recent[k] = NULL;
		S.nrecent[k] = 0;
		S.news[k] = 0;
	}
	memset(S.stats, 0, sizeof(S.stats));
	seen = S.seen;
	memset(&S.seen, 0, sizeof(S.seen));
	S.seen_dirty = S.wake = 0;
	mp_mutex_unlock(S.m);
	for (i = 0; i < used; i++) {
		node *n = &blocks[i >> BLOCK_BITS][i & (BLOCK_NODES - 1)];

		if (n->rel) {
			lib_free(n->rel);
			lib_free(n->probe);
			lib_free(n->child);
		}
	}
	for (k = 0; k < nblocks; k++)
		lib_free(blocks[k]);
	lib_free(bucket);
	for (k = 0; k < MP_LIB_KINDS; k++)
		lib_free(recent[k]);
	lib_set_clear(&seen);
	lib_free(S.ls);
	lib_free(S.ent);
	lib_free(S.add);
	lib_free(S.rem);
	lib_free(S.fresh);
	lib_free(S.up);
	lib_free(S.old);
	lib_free(S.q);
	S.ls = NULL;
	S.ent = S.add = S.rem = S.fresh = NULL;
	S.up = NULL;
	S.old = NULL;
	S.q = NULL;
	S.ls_cap = S.cent = S.cadd = S.crem = S.cfresh = S.cup = S.cold = S.cq = S.nq = 0;
	S.nblocks = 0;
	S.used = 0;
	S.free_head = -1;
	__atomic_store_n(&T.nodes, 0, __ATOMIC_RELAXED);
}

/* the empty state and the kinds' own folders (no thread runs) */
static int state_init(void)
{
	int32_t *bucket = lib_alloc(BUCKETS * sizeof(int32_t));
	int k;

	S.nblocks = 0;
	S.used = 0;
	S.free_head = -1;
	S.look = 0;
	S.first_start = S.first_done = S.seen_failed = 0;
	S.unreadable_logged = 0;
	S.nq = 0;
	memset(S.items, 0, sizeof(S.items));
	memset(S.dirty, 0, sizeof(S.dirty));
	memset(S.gone, 0, sizeof(S.gone));
	memset(S.remade, 0, sizeof(S.remade));
	if (!bucket || !(S.ls = lib_alloc(LIST_FIRST * sizeof(mp_dirent)))) {
		lib_free(bucket);
		return -1;
	}
	S.ls_cap = LIST_FIRST;
	for (k = 0; k < BUCKETS; k++)
		bucket[k] = -1;
	mp_mutex_lock(S.m);
	S.bucket = bucket;
	mp_mutex_unlock(S.m);
	for (k = 0; k < MP_LIB_KINDS; k++) {
		const int32_t i = node_new();
		node *n;

		if (i < 0)
			return -1;
		n = N(i);
		if (!(n->rel = lib_strdup("")))
			return -1;
		n->kind = (int8_t)k;
		n->depth = -1;
		n->is_dir = 1;
		n->hash = node_hash(k, "");
		S.root[k] = i;
		mp_mutex_lock(S.m);
		link_node(i);
		mp_mutex_unlock(S.m);
	}
	mp_mutex_lock(S.m);
	for (k = 0; k < MP_LIB_KINDS; k++) {
		memset(&S.stats[k], 0, sizeof(S.stats[k]));
		S.stats[k].scanning = 1;
		S.news[k] = 0;
	}
	S.seen_dirty = S.wake = 0;
	S.seen_ver = 0;
	S.running = 1;
	mp_mutex_unlock(S.m);
	return 0;
}

int mp_library_start(void)
{
	mp_thread *th;

	if (lib_once() != 0) {
		mp_log("library: no mutex - the library does not start");
		return -1;
	}
	mp_mutex_lock(S.life);
	if (S.th) {
		mp_mutex_unlock(S.life);
		return 0;
	}
	__atomic_store_n(&stop_flag, 0, __ATOMIC_RELEASE);
	if (state_init() != 0) {
		state_free();
		mp_mutex_unlock(S.life);
		mp_log("library: no memory - the library does not start");
		return -1;
	}
	if (!(th = mp_thread_start(lib_main, NULL, __atomic_load_n(&thread_prio, __ATOMIC_RELAXED) >= 0 ?
	                           __atomic_load_n(&thread_prio, __ATOMIC_RELAXED) : MP_PRIO_LOW, STACK, "library"))) {
		state_free();
		mp_mutex_unlock(S.life);
		mp_log("library: the thread did not start");
		return -1;
	}
	S.th = th;
	mp_mutex_unlock(S.life);
	bump();
	return 0;
}

void mp_library_stop(void)
{
	if (!lockp())
		return;
	mp_mutex_lock(S.life);
	if (!S.th) {
		mp_mutex_unlock(S.life);
		return;
	}
	mp_mutex_lock(S.m);
	__atomic_store_n(&stop_flag, 1, __ATOMIC_RELEASE);
	mp_cond_broadcast(S.c);
	mp_mutex_unlock(S.m);
	mp_thread_join(S.th);
	S.th = NULL;
	state_free();
	mp_mutex_unlock(S.life);
	bump();
	mp_log("library: stopped");
}

void mp_library_hold(int on)
{
	mp_mutex *m = lockp();
	const int v = on ? 1 : 0, was = __atomic_exchange_n(&hold_flag, v, __ATOMIC_ACQ_REL);

	if (m) {
		mp_mutex_lock(m);
		mp_cond_broadcast(S.c);
		mp_mutex_unlock(m);
	}
	if (was != v)
		mp_log("library: %s", v ? "held - no looks, no probes" : "on again");
}

/* ---- the interface's copies ------------------------------------------------------------------------------------------ */

uint32_t mp_library_generation(void)
{
	return __atomic_load_n(&generation, __ATOMIC_ACQUIRE);
}

void mp_library_stats(int kind, mp_lib_stats *s)
{
	mp_mutex *m = lockp();

	if (!s)
		return;
	memset(s, 0, sizeof(*s));
	if (kind < 0 || kind >= MP_LIB_KINDS || !m)
		return;
	mp_mutex_lock(m);
	if (S.running)
		*s = S.stats[kind];
	mp_mutex_unlock(m);
}

int mp_library_list(int kind, const char *rel, mp_lib_item *out, int max)
{
	mp_mutex *m = lockp();
	char key[REL_MAX];
	const char *r = rel ? rel : "";
	size_t n;
	int total = 0, k;

	if (kind < 0 || kind >= MP_LIB_KINDS || !m)
		return 0;
	while (*r == '/')
		r++;
	n = strlen(r);
	while (n && r[n - 1] == '/')
		n--;
	if (n >= sizeof(key))
		return 0;
	memcpy(key, r, n);
	key[n] = 0;
	mp_mutex_lock(m);
	if (S.running) {
		const int32_t i = find(kind, key);

		if (i >= 0 && N(i)->is_dir) {
			const node *f = N(i);

			total = f->nchild;
			for (k = 0; out && k < total && k < max; k++)
				fill(&out[k], N(f->child[k]));
		}
	}
	mp_mutex_unlock(m);
	return total;
}

int mp_library_recent(int kind, mp_lib_item *out, int max)
{
	mp_mutex *m = lockp();
	int n = 0, k;

	if (kind < 0 || kind >= MP_LIB_KINDS || !m || !out || max <= 0)
		return 0;
	mp_mutex_lock(m);
	if (S.running) {
		n = S.nrecent[kind] < max ? S.nrecent[kind] : max;
		for (k = 0; k < n; k++)
			fill(&out[k], N(S.recent[kind][k]));
	}
	mp_mutex_unlock(m);
	return n;
}

int mp_library_find(const char *path, mp_lib_item *out)
{
	mp_mutex *m = lockp();
	char rel[REL_MAX];
	int kind, found = 0;

	if (!path || !m || split_path(path, &kind, rel) != 0)
		return 0;
	mp_mutex_lock(m);
	if (S.running) {
		const int32_t i = find(kind, rel);

		if (i >= 0 && N(i)->depth >= 0) {
			if (out)
				fill(out, N(i));
			found = 1;
		}
	}
	mp_mutex_unlock(m);
	return found;
}

void mp_library_opened(const char *path)
{
	mp_mutex *m = lockp();
	char rel[REL_MAX], key[REL_MAX + 16];
	int kind, changed = 0;

	if (!path || !m || split_path(path, &kind, rel) != 0 || strpbrk(rel, "\r\n") ||
	    seen_key(key, sizeof(key), kind, rel) != 0)
		return;
	mp_mutex_lock(m);
	if (S.running) {
		const int32_t i = find(kind, rel);

		if (lib_set_add(&S.seen, key) > 0) {
			S.seen_ver++;
			S.seen_dirty = 1;
			S.wake = 1;
			mp_cond_broadcast(S.c);
		}
		if (i >= 0 && !N(i)->is_dir && N(i)->is_new) {
			node *n = N(i);
			int32_t p;

			n->is_new = 0;
			for (p = n->parent; p >= 0; p = N(p)->parent) {
				node *f = N(p);

				if (f->new_files > 0)
					f->new_files--;
				f->is_new = f->new_files > 0;
			}
			if (S.stats[kind].new_files > 0)
				S.stats[kind].new_files--;
			changed = 1;
		}
	}
	mp_mutex_unlock(m);
	if (changed)
		bump();
}

const char *mp_library_folder(int kind)
{
	folders_init();
	return kind >= 0 && kind < MP_LIB_KINDS ? folder[kind] : "";
}

static int ext_in(const char *ext, const char *const *list, size_t n)
{
	size_t i;

	for (i = 0; i < n; i++)
		if (!strcmp(ext, list[i]))
			return 1;
	return 0;
}

#define IN(ext, list) ext_in(ext, list, sizeof(list) / sizeof(list[0]))

int mp_library_kind_of(const char *name, int folder_kind)
{
	static const char *const video[] = { "webm", "mkv", "mk3d", "mp4", "m4v", "mov", "ivf", "hevc", "h265", "265",
	                                     "avi", "ts", "m2ts", "mpg", "mpeg" };
	static const char *const sound[] = { "opus", "ogg", "oga", "m4a", "aac", "mka", "mp3", "mp2", "flac", "wav" };
	static const char *const pictures[] = { "jpg", "jpeg", "png", "bmp", "gif" };
	static const char *const music_too[] = { "webm", "mp4", "mkv" };   /* sound containers: music in audio/ */
	const char *dot;
	char ext[8];
	size_t n, i;

	if (!name || !(dot = strrchr(name, '.')) || dot == name || !dot[1])
		return -1;
	if ((n = strlen(dot + 1)) >= sizeof(ext))
		return -1;
	for (i = 0; i <= n; i++) {
		const char c = dot[1 + i];

		ext[i] = c >= 'A' && c <= 'Z' ? (char)(c + 32) : c;
	}
	if (folder_kind == MP_LIB_AUDIO && IN(ext, music_too))
		return MP_LIB_AUDIO;
	if (IN(ext, video))
		return MP_LIB_VIDEO;
	if (IN(ext, sound))
		return MP_LIB_AUDIO;
	if (IN(ext, pictures))
		return MP_LIB_PICTURES;
	return -1;
}

void mp_library_take_news(int added[MP_LIB_KINDS])
{
	mp_mutex *m = lockp();
	int k;

	if (!added)
		return;
	if (!m) {
		for (k = 0; k < MP_LIB_KINDS; k++)
			added[k] = 0;
		return;
	}
	mp_mutex_lock(m);
	for (k = 0; k < MP_LIB_KINDS; k++) {
		added[k] = S.news[k];
		S.news[k] = 0;
	}
	mp_mutex_unlock(m);
}

/* ---- the tests' hooks (lib_int.h) ---------------------------------------------------------------------------------- */

void lib_test_get(lib_test_info *t)
{
	memset(t, 0, sizeof(*t));
	t->looks_started = __atomic_load_n(&T.looks_started, __ATOMIC_ACQUIRE);
	t->looks_done = __atomic_load_n(&T.looks_done, __ATOMIC_ACQUIRE);
	t->listings = __atomic_load_n(&T.listings, __ATOMIC_ACQUIRE);
	t->listings_last = __atomic_load_n(&T.listings_last, __ATOMIC_ACQUIRE);
	t->changed_last = __atomic_load_n(&T.changed_last, __ATOMIC_ACQUIRE);
	t->probes = __atomic_load_n(&T.probes, __ATOMIC_ACQUIRE);
	t->seen_writes = __atomic_load_n(&T.seen_writes, __ATOMIC_ACQUIRE);
	t->look_us_last = __atomic_load_n(&T.look_us_last, __ATOMIC_ACQUIRE);
	t->look_us_max = __atomic_load_n(&T.look_us_max, __ATOMIC_ACQUIRE);
	t->held = __atomic_load_n(&T.held, __ATOMIC_ACQUIRE);
	t->nodes = __atomic_load_n(&T.nodes, __ATOMIC_ACQUIRE);
	t->live = lib_live();
}

void lib_test_interval(int ms)
{
	mp_mutex *m = lockp();

	__atomic_store_n(&interval_ms, ms > 0 ? ms : 0, __ATOMIC_RELAXED);
	if (m) {
		mp_mutex_lock(m);
		mp_cond_broadcast(S.c);
		mp_mutex_unlock(m);
	}
}

void lib_test_prio(int prio)
{
	__atomic_store_n(&thread_prio, prio >= 0 ? prio : -1, __ATOMIC_RELAXED);
}
