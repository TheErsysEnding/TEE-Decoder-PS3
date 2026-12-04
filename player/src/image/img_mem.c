/* img_mem.c - TEE Media Player PS3, the picture module's memory: every allocation of the module and of stb_image
   (img_decode.c routes STBI_MALLOC / STBI_REALLOC_SIZED / STBI_FREE here).

   Blocks of 1 MB and more (with their head) come from mp_big_alloc: pages of their own that go back to the system
   the moment they are freed. The PS3's heap never shrinks - a photo's 20 - 100 MB decoded in the heap would stay the
   app's for good and leave the video decoders without their picture block afterwards. Smaller blocks come from
   malloc. A 16-byte head before every block keeps its kind and size (and keeps the block 16-byte aligned).

   The module's bytes held and their peak are counted with atomics (pictures may be decoded on several threads at
   once), big blocks as the whole MB pages they take - what the system gives - so that the tests and the RPCS3 run can
   measure a decode's peak and check img_need_bytes against it.

   The decodes' shares of the budget: a load reserves what its decode needs (img_need_bytes, from the header) before
   it starts; decodes on several threads (the gallery's thumbnails, the viewer) wait their turn in the order they came
   while the budget is taken, so that together they never reserve more than it. And each decode's own allocations -
   found by its thread - are held to its reservation plus a margin: a file whose data inflate to far more than its
   header promises (a PNG's zlib bomb, an IDAT chunk claiming a gigabyte) fails as damaged before it takes the
   console's memory from the video decoders. The limits (pixels, the budget) and the module's locks live here too.
   Leaf 2.7: while the module is held (mp_image_hold) a decode's allocations fail - stb_image's work in memory (a PNG's
   inflate) ends at its next block.
   V0.0.2 (the driver, node-2): when the system has no memory for a block, the app's hook (mp_image_on_low_memory: the
   player gives back its picture block, kept after a video for the next one) is called and the block tried once more -
   a picture after a video found no pages for its decode on the console otherwise. */
#include <stdlib.h>
#include <string.h>

#include "img_int.h"
#include "img_sys.h"

#define HEAD        16
#define MB          ((uint64_t)1 << 20)
#define MAGIC_SMALL 0x494d4753u          /* "IMGS" */
#define MAGIC_BIG   0x494d4742u          /* "IMGB" */
#define MAGIC_FREED 0x46524545u          /* "FREE": a block given back (a second free is caught) */

typedef struct {
	uint32_t magic;
	uint32_t share;                      /* the tag of the decode share it was taken in (0: none) */
	uint64_t size;                       /* the user's bytes */
} blk_head;

static int64_t mem_live, mem_peak, mem_fails;

/* the decodes running with a share: a slot per decoding thread. Only the owning thread writes its slot's fields after
   claiming it (tid, by compare-and-swap); the others only compare tid with their own id. */
#define SHARES 16
typedef struct {
	uint64_t tid;                        /* the decoding thread; 0: the slot is free */
	uint32_t tag;                        /* the mark of its blocks */
	int over;                            /* an allocation went past the limit */
	int64_t limit, used;                 /* used: the footprints of its blocks held now */
} share_slot;

static share_slot shares[SHARES];

static share_slot *my_share(void)
{
	const uint64_t t = img_sys_thread();
	int i;

	if (!t)
		return NULL;
	for (i = 0; i < SHARES; i++)
		if (__atomic_load_n(&shares[i].tid, __ATOMIC_ACQUIRE) == t)
			return &shares[i];
	return NULL;
}

/* may a block of footprint fp be taken in share s? (no: the share is marked over) */
static int share_allows(share_slot *s, int64_t fp)
{
	if (!s || s->used + fp <= s->limit)
		return 1;
	s->over = 1;
	return 0;
}

int64_t img_mem_footprint(size_t n)
{
	const uint64_t t = (uint64_t)n + HEAD;

	if (t >= (uint64_t)IMG_BIG_MIN)
		return (int64_t)((t + MB - 1) & ~(MB - 1));
	return (int64_t)t;
}

static void count(int64_t delta)
{
	const int64_t now = __atomic_add_fetch(&mem_live, delta, __ATOMIC_RELAXED);
	int64_t p = __atomic_load_n(&mem_peak, __ATOMIC_RELAXED);

	while (now > p && !__atomic_compare_exchange_n(&mem_peak, &p, now, 1, __ATOMIC_RELAXED, __ATOMIC_RELAXED))
		;
}

/* the app's hook for a block the system has no memory for (mp_image_on_low_memory) */
static void (*low_memory)(void);

void mp_image_on_low_memory(void (*fn)(void))
{
	__atomic_store_n(&low_memory, fn, __ATOMIC_RELEASE);
}

/* the app's hook once, when there is one (called on the decoding thread, none of the module's locks held): 1 when
   it ran - the caller tries its block once more */
static int give_back(uint64_t t)
{
	void (*fn)(void) = __atomic_load_n(&low_memory, __ATOMIC_ACQUIRE);

	if (!fn)
		return 0;
	mp_log("image: no memory for a block of %llu KB - the app gives back what it keeps, then once more",
	       (unsigned long long)(t >> 10));
	fn();
	return 1;
}

/* a block of t bytes (its head included) from the system - from mp_big_alloc when large, else from malloc - with its
   kind in its head; when there is no memory, once more after the app's hook */
static blk_head *sys_alloc(uint64_t t)
{
	const int big = t >= (uint64_t)IMG_BIG_MIN;
	int again;

	for (again = 0; again < 2; again++) {
		blk_head *h = big ? (blk_head *)mp_big_alloc((size_t)t) : (blk_head *)malloc((size_t)t);

		if (h) {
			h->magic = big ? MAGIC_BIG : MAGIC_SMALL;
			return h;
		}
		if (again || !give_back(t))
			break;
	}
	return NULL;
}

void *img_alloc(size_t n)
{
	const uint64_t t = (uint64_t)n + HEAD;
	share_slot *s;
	blk_head *h;

	if (t < (uint64_t)n || t > (uint64_t)0x7fffffff) {     /* (stb_image's sizes are ints) */
		__atomic_add_fetch(&mem_fails, 1, __ATOMIC_RELAXED);
		return NULL;
	}
	s = my_share();
	if (s && img_held())
		return NULL;                     /* (leaf 2.7: a decode while the module is held ends at its next block) */
	if (!share_allows(s, img_mem_footprint(n)))
		return NULL;                     /* (past the decode's share: not the system's memory failing) */
	h = sys_alloc(t);
	if (!h) {
		__atomic_add_fetch(&mem_fails, 1, __ATOMIC_RELAXED);
		return NULL;
	}
	h->share = s ? s->tag : 0;
	h->size = n;
	if (s)
		s->used += img_mem_footprint(n);
	count(img_mem_footprint(n));
	return (uint8_t *)h + HEAD;
}

void img_free(void *p)
{
	blk_head *h;

	if (!p)
		return;
	h = (blk_head *)((uint8_t *)p - HEAD);
	if (h->magic != MAGIC_SMALL && h->magic != MAGIC_BIG) {
		mp_log("image: img_free of a block that is not the module's (%p, head 0x%08x) - left alone", p,
		       (unsigned)h->magic);
		return;
	}
	if (h->share) {
		share_slot *s = my_share();

		if (s && s->tag == h->share)
			s->used -= img_mem_footprint((size_t)h->size);
	}
	count(-img_mem_footprint((size_t)h->size));
	if (h->magic == MAGIC_BIG) {
		h->magic = MAGIC_FREED;
		mp_big_free(h);
	} else {
		h->magic = MAGIC_FREED;
		free(h);
	}
}

void *img_realloc(void *p, size_t n)
{
	blk_head *h;
	uint8_t *q;
	size_t old;

	if (!p)
		return img_alloc(n);
	h = (blk_head *)((uint8_t *)p - HEAD);
	if (h->magic != MAGIC_SMALL && h->magic != MAGIC_BIG)
		return NULL;
	old = (size_t)h->size;
	/* small to small: the heap's own realloc (it may grow in place) */
	if (h->magic == MAGIC_SMALL && (uint64_t)n + HEAD < (uint64_t)IMG_BIG_MIN) {
		share_slot *s = my_share();
		const int64_t was = s && h->share == s->tag ? img_mem_footprint(old) : 0;
		blk_head *nh;

		if (!share_allows(s, img_mem_footprint(n) - was))
			return NULL;
		if (!(nh = (blk_head *)realloc(h, n + HEAD)) && give_back((uint64_t)n + HEAD))
			nh = (blk_head *)realloc(h, n + HEAD);           /* (a realloc that failed left the block as it was) */
		if (!nh) {
			__atomic_add_fetch(&mem_fails, 1, __ATOMIC_RELAXED);
			return NULL;
		}
		count(img_mem_footprint(n) - img_mem_footprint(old));
		nh->size = n;
		if (s) {
			s->used += img_mem_footprint(n) - was;
			nh->share = s->tag;
		}
		return (uint8_t *)nh + HEAD;
	}
	/* else a new block, the bytes over, the old one given back */
	q = (uint8_t *)img_alloc(n);
	if (!q)
		return NULL;
	memcpy(q, p, old < n ? old : n);
	img_free(p);
	return q;
}

void img_mem_stats(int64_t *live, int64_t *peak, int64_t *fails)
{
	if (live)
		*live = __atomic_load_n(&mem_live, __ATOMIC_RELAXED);
	if (peak)
		*peak = __atomic_load_n(&mem_peak, __ATOMIC_RELAXED);
	if (fails)
		*fails = __atomic_load_n(&mem_fails, __ATOMIC_RELAXED);
}

void img_mem_peak_reset(void)
{
	__atomic_store_n(&mem_peak, __atomic_load_n(&mem_live, __ATOMIC_RELAXED), __ATOMIC_RELAXED);
}

/* ---- the limits ---------------------------------------------------------------------------------------------------- */

static int64_t max_pixels = MP_IMAGE_MAX_PIXELS;
static int64_t budget = IMG_BUDGET_BYTES;

int64_t img_max_pixels(void)
{
	return __atomic_load_n(&max_pixels, __ATOMIC_RELAXED);
}

void img_set_max_pixels(int64_t px)
{
	__atomic_store_n(&max_pixels, px > 0 ? px : (int64_t)MP_IMAGE_MAX_PIXELS, __ATOMIC_RELAXED);
}

int64_t img_budget(void)
{
	return __atomic_load_n(&budget, __ATOMIC_RELAXED);
}

void img_set_budget(int64_t bytes)
{
	__atomic_store_n(&budget, bytes > 0 ? bytes : IMG_BUDGET_BYTES, __ATOMIC_RELAXED);
}

/* ---- the locks (made on first use; a thread that loses the race to make one frees its own) ----------------------- */

static mp_mutex *locks[2];
static mp_cond *share_cond;              /* with locks[IMG_LOCK_SHARE] */

static mp_mutex *lock_of(int which)
{
	mp_mutex *m = __atomic_load_n(&locks[which], __ATOMIC_ACQUIRE);
	mp_mutex *expect = NULL;

	if (m)
		return m;
	m = mp_mutex_new();
	if (!m)
		return NULL;
	if (!__atomic_compare_exchange_n(&locks[which], &expect, m, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
		mp_mutex_free(m);
		return expect;
	}
	return m;
}

mp_mutex *img_lock(int which)
{
	mp_mutex *m = lock_of(which & 1);

	if (m)
		mp_mutex_lock(m);
	else
		mp_log("image: no mutex for lock %d - going on without it", which & 1);
	return m;
}

void img_unlock(mp_mutex *m)
{
	if (m)
		mp_mutex_unlock(m);
}

/* ---- the decodes' shares ------------------------------------------------------------------------------------------ */

static int64_t reserved;                 /* the needs of the decodes running (under IMG_LOCK_SHARE) */
static uint32_t ticket_next, ticket_now; /* the order of arrival (under IMG_LOCK_SHARE) */
static uint32_t tag_seq;

static mp_cond *cond_of(void)
{
	mp_cond *c = __atomic_load_n(&share_cond, __ATOMIC_ACQUIRE);
	mp_cond *expect = NULL;

	if (c)
		return c;
	if (!(c = mp_cond_new()))
		return NULL;
	if (!__atomic_compare_exchange_n(&share_cond, &expect, c, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
		mp_cond_free(c);
		return expect;
	}
	return c;
}

int64_t img_share_limit(int64_t need)
{
	return need + need / 4 + (2LL << 20);
}

int img_share_begin(int64_t need)
{
	mp_mutex *m = lock_of(IMG_LOCK_SHARE);
	mp_cond *c = m ? cond_of() : NULL;
	const uint64_t t = img_sys_thread();
	int i;

	if (m) {
		uint32_t mine;

		mp_mutex_lock(m);
		mine = ticket_next++;
		/* (with a time limit: a lost wake-up costs a tenth of a second, never a hang) */
		while (c && (mine != ticket_now || (reserved > 0 && reserved + need > img_budget())))
			mp_cond_wait(c, m, 100 * 1000);
		ticket_now = mine + 1;
		reserved += need;
		if (c)
			mp_cond_broadcast(c);        /* (the next in line may fit beside this one) */
		mp_mutex_unlock(m);
	} else {
		__atomic_add_fetch(&reserved, need, __ATOMIC_RELAXED);
	}
	if (!t)
		return -1;
	for (i = 0; i < SHARES; i++) {
		uint64_t expect = 0;

		if (__atomic_compare_exchange_n(&shares[i].tid, &expect, t, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
			share_slot *s = &shares[i];
			uint32_t tag;

			do
				tag = __atomic_add_fetch(&tag_seq, 1, __ATOMIC_RELAXED);
			while (!tag);
			s->tag = tag;
			s->over = 0;
			s->used = 0;
			s->limit = img_share_limit(need);
			return i;
		}
	}
	mp_log("image: more than %d decodes at once - this one without a memory limit", SHARES);
	return -1;
}

int img_share_over(int handle)
{
	return handle >= 0 && handle < SHARES && shares[handle].over;
}

void img_share_end(int handle, int64_t need)
{
	mp_mutex *m = lock_of(IMG_LOCK_SHARE);

	if (handle >= 0 && handle < SHARES) {
		shares[handle].tag = 0;
		__atomic_store_n(&shares[handle].tid, 0, __ATOMIC_RELEASE);
	}
	if (m) {
		mp_cond *c = cond_of();

		mp_mutex_lock(m);
		reserved -= need;
		if (c)
			mp_cond_broadcast(c);
		mp_mutex_unlock(m);
	} else {
		__atomic_add_fetch(&reserved, -need, __ATOMIC_RELAXED);
	}
}
