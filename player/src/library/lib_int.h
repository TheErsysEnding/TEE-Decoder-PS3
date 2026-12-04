/* lib_int.h - TEE Media Player PS3: the media library's own header (src/library, leaf 2.1 of V0.0.2). What its two
   files share - lib_util.c (names in natural order, hashes, the probe's packed form, a set of strings, counted
   allocation) and library.c (the thread and the interface of mp_library.h) - and the hooks of its tests
   (player/tests/library). Not an interface of the player: nothing outside src/library and its tests includes it. */
#ifndef LIB_INT_H
#define LIB_INT_H
#include <stddef.h>
#include <stdint.h>
#include "mp_demux.h"

/* ---- allocation: counted, so that the tests can tell that a stopped library holds nothing ---------------------- */
void   *lib_alloc(size_t n);             /* zeroed; NULL when there is no memory */
void   *lib_realloc(void *p, size_t n);  /* as realloc (the new part is not zeroed); NULL: p is untouched */
void    lib_free(void *p);
char   *lib_strdup(const char *s);
int64_t lib_live(void);                  /* blocks allocated and not freed yet */

/* ---- names ------------------------------------------------------------------------------------------------------- */
/* the natural order of the lists (the same as the browser's, src/ui/ui_worker.c): whole numbers by their value
   ("Folge 2" before "Folge 10"), case and accents folded ("Ä" with "A", "ß" as "ss"; U+00C0 - U+017F to their base
   letters), other code points after the letters in their own order, stray bytes last; names equal so far by their
   bytes - 0 only for equal strings, so that the order is total */
int      lib_name_cmp(const char *a, const char *b);
uint32_t lib_hash32(const char *s);      /* FNV-1a */
uint64_t lib_hash64(const char *s);      /* FNV-1a, 64 bits */
uint64_t lib_mix64(uint64_t x);          /* a 64-bit finalizer (splitmix64's) */

/* ---- the probe's result, packed: an mp_probe_info is mostly the unused rest of its text fields; packed it keeps
   only the bytes that are not zero (runs of zeros skipped) - about a quarter of its size, whatever fields it has ------ */
typedef struct lib_blob lib_blob;
lib_blob *lib_probe_pack(const mp_probe_info *info);         /* NULL when there is no memory */
void      lib_probe_unpack(const lib_blob *b, mp_probe_info *info);   /* b NULL: info all zero */

/* ---- a set of strings (the seen paths): open addressing, the strings its own ------------------------------------- */
typedef struct {
	char **str;                           /* cap slots, NULL = empty */
	uint32_t *hash;
	uint32_t cap, n;                      /* cap a power of two, 0 = nothing allocated */
} lib_set;
int  lib_set_has(const lib_set *s, const char *str);
int  lib_set_add(lib_set *s, const char *str);   /* 1 added, 0 there already, < 0 no memory */
/* keeps the strings for which keep() says 1 and frees the others; 0, or < 0 (no memory: the set as it was) */
int  lib_set_keep(lib_set *s, int (*keep)(const char *str, void *ctx), void *ctx);
void lib_set_clear(lib_set *s);          /* frees everything */

/* ---- the tests' hooks -------------------------------------------------------------------------------------------- */
typedef struct {
	uint32_t looks_started;               /* looks begun */
	uint32_t looks_done;                  /* looks finished (their listings and probes; one cut short by hold or stop
	                                         does not count) */
	uint32_t listings;                    /* mp_listdir calls, all looks */
	uint32_t listings_last;               /* mp_listdir calls of the last finished look */
	uint32_t changed_last;                /* folders whose listing differed, the last finished look */
	uint32_t probes;                      /* mp_demux_probe calls */
	uint32_t seen_writes;                 /* library.seen written */
	int64_t look_us_last, look_us_max;    /* the listings of the last / the slowest finished look (microseconds) */
	int held;                             /* 1 while the thread waits in mp_library_hold */
	int nodes;                            /* items held, every kind, with the kinds' own folders */
	int64_t live;                         /* lib_live() */
} lib_test_info;
void lib_test_get(lib_test_info *t);
void lib_test_interval(int ms);          /* the time between looks (0: MP_LIB_SCAN_MS): the tests' pace */
void lib_test_prio(int prio);            /* the thread's priority from the next start (-1: MP_PRIO_LOW) - a test that
                                            times the looks' work on a busy Mac, where MP_PRIO_LOW waits for others */

#endif
