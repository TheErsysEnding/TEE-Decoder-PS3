/* lib_util.c - TEE Media Player PS3: the media library's helpers (lib_int.h): counted allocation, the natural order
   of names, hashes, the probe's packed form and a set of strings. Portable C (mp_plat.h's world: no system call here). */
#include <stdlib.h>
#include <string.h>

#include "lib_int.h"

/* ---- allocation ------------------------------------------------------------------------------------------------ */

static int64_t live_blocks;              /* (atomic) */

void *lib_alloc(size_t n)
{
	void *p = calloc(1, n ? n : 1);

	if (p)
		__atomic_add_fetch(&live_blocks, 1, __ATOMIC_RELAXED);
	return p;
}

void *lib_realloc(void *p, size_t n)
{
	if (!p)
		return lib_alloc(n);
	return realloc(p, n ? n : 1);
}

void lib_free(void *p)
{
	if (!p)
		return;
	__atomic_sub_fetch(&live_blocks, 1, __ATOMIC_RELAXED);
	free(p);
}

char *lib_strdup(const char *s)
{
	const size_t n = strlen(s) + 1;
	char *d = lib_alloc(n);

	if (d)
		memcpy(d, s, n);
	return d;
}

int64_t lib_live(void)
{
	return __atomic_load_n(&live_blocks, __ATOMIC_RELAXED);
}

/* ---- the natural order --------------------------------------------------------------------------------------- */

/* U+00C0 .. U+00FF and U+0100 .. U+017F folded to their base letters (Æ, Œ, Ĳ, Þ to their first letter, as the
   browser does); the multiplication and division signs (U+00D7, U+00F7) as '*' and '/' */
static const char fold_c0[] = "aaaaaaaceeeeiiiidnooooo*ouuuuyts" "aaaaaaaceeeeiiiidnooooo/ouuuuyty";
static const char fold_100[] = "aaaaaaccccccccddddeeeeeeeeeegggggggghhhhiiiiiiiiiiiijjkkkllllllllllnnnnnnnnnoooooooo"
                               "rrrrrrssssssssttttttuuuuuuuuuuuuwwyyyzzzzzzs";
typedef char fold_c0_is_64[sizeof(fold_c0) == 65 ? 1 : -1];
typedef char fold_100_is_128[sizeof(fold_100) == 129 ? 1 : -1];

#define KEY_OTHER 0x10000                /* other code points: after every letter, in their own order */
#define KEY_STRAY 0x200000               /* a byte that starts no code point: after everything */

/* the code point at p and its length (2 - 4), or 0 for an invalid sequence (overlong, a surrogate, cut short - the
   NUL at the end stops every check before a byte beyond it is read) */
static int utf8_seq(const unsigned char *p, uint32_t *cp)
{
	uint32_t c;

	if (p[0] >= 0xC2u && p[0] <= 0xDFu) {
		if ((p[1] & 0xC0u) != 0x80u)
			return 0;
		*cp = (uint32_t)(p[0] & 0x1Fu) << 6 | (p[1] & 0x3Fu);
		return 2;
	}
	if (p[0] >= 0xE0u && p[0] <= 0xEFu) {
		if ((p[1] & 0xC0u) != 0x80u || (p[2] & 0xC0u) != 0x80u)
			return 0;
		c = (uint32_t)(p[0] & 0x0Fu) << 12 | (uint32_t)(p[1] & 0x3Fu) << 6 | (p[2] & 0x3Fu);
		if (c < 0x800u || (c >= 0xD800u && c <= 0xDFFFu))
			return 0;
		*cp = c;
		return 3;
	}
	if (p[0] >= 0xF0u && p[0] <= 0xF4u) {
		if ((p[1] & 0xC0u) != 0x80u || (p[2] & 0xC0u) != 0x80u || (p[3] & 0xC0u) != 0x80u)
			return 0;
		c = (uint32_t)(p[0] & 0x07u) << 18 | (uint32_t)(p[1] & 0x3Fu) << 12 | (uint32_t)(p[2] & 0x3Fu) << 6 |
		    (p[3] & 0x3Fu);
		if (c < 0x10000u || c > 0x10FFFFu)
			return 0;
		*cp = c;
		return 4;
	}
	return 0;
}

typedef struct {
	const unsigned char *p;
	int pend;                             /* a second letter still to give ("ß" -> "ss") */
} fold_it;

/* the next folded key of a name, 0 at its end */
static int fold_next(fold_it *it)
{
	const unsigned char *p = it->p;
	uint32_t cp = 0;
	int len;

	if (it->pend) {
		const int r = it->pend;

		it->pend = 0;
		return r;
	}
	if (!p[0])
		return 0;
	if (p[0] < 0x80u) {
		it->p++;
		return p[0] >= 'A' && p[0] <= 'Z' ? p[0] + 32 : p[0];
	}
	if (!(len = utf8_seq(p, &cp))) {
		it->p++;
		return KEY_STRAY + p[0];
	}
	it->p += len;
	if (cp == 0xDFu) {
		it->pend = 's';
		return 's';
	}
	if (cp >= 0xC0u && cp < 0x100u)
		return (unsigned char)fold_c0[cp - 0xC0u];
	if (cp >= 0x100u && cp < 0x180u)
		return (unsigned char)fold_100[cp - 0x100u];
	return KEY_OTHER + (int)cp;
}

static int is_digit(unsigned c)
{
	return c >= '0' && c <= '9';
}

/* two runs of ASCII digits by their value (leading zeros skipped, then the number of digits, then the digits); moves
   both pointers past their runs */
static int num_cmp(const unsigned char **pa, const unsigned char **pb)
{
	const unsigned char *a = *pa, *b = *pb, *ea, *eb;
	size_t la, lb;
	int r;

	while (*a == '0')
		a++;
	while (*b == '0')
		b++;
	for (ea = a; is_digit(*ea); ea++)
		;
	for (eb = b; is_digit(*eb); eb++)
		;
	*pa = ea;
	*pb = eb;
	la = (size_t)(ea - a);
	lb = (size_t)(eb - b);
	if (la != lb)
		return la < lb ? -1 : 1;
	r = memcmp(a, b, la);
	return r < 0 ? -1 : r > 0;
}

int lib_name_cmp(const char *a, const char *b)
{
	fold_it x = { (const unsigned char *)a, 0 }, y = { (const unsigned char *)b, 0 };
	int r;

	for (;;) {
		int ca, cb;

		if (!x.pend && !y.pend && is_digit(*x.p) && is_digit(*y.p)) {
			if ((r = num_cmp(&x.p, &y.p)) != 0)
				return r;
			continue;
		}
		ca = fold_next(&x);
		cb = fold_next(&y);
		if (ca != cb)
			return ca < cb ? -1 : 1;
		if (!ca)
			break;
	}
	r = strcmp(a, b);
	return r < 0 ? -1 : r > 0;
}

/* ---- hashes -------------------------------------------------------------------------------------------------------- */

uint32_t lib_hash32(const char *s)
{
	uint32_t h = 2166136261u;

	while (*s) {
		h ^= (unsigned char)*s++;
		h *= 16777619u;
	}
	return h;
}

uint64_t lib_hash64(const char *s)
{
	uint64_t h = 1469598103934665603ull;

	while (*s) {
		h ^= (unsigned char)*s++;
		h *= 1099511628211ull;
	}
	return h;
}

uint64_t lib_mix64(uint64_t x)
{
	x ^= x >> 30;
	x *= 0xBF58476D1CE4E5B9ull;
	x ^= x >> 27;
	x *= 0x94D049BB133111EBull;
	x ^= x >> 31;
	return x;
}

/* ---- the probe's packed form ---------------------------------------------------------------------------------------
   Segments over the struct's bytes: skip (16 bits, big-endian) zero bytes, then count (16 bits) bytes as they are.
   A run of fewer than ZRUN zeros inside the bytes is kept in a segment; the zeros at the end are not stored. The
   struct's own bytes are packed and put back as they were (the probe zeroes it first), so every field - also those
   a later mp_demux.h adds - comes back without this file knowing them. */
#define INFO_SIZE sizeof(mp_probe_info)
#define ZRUN 8
typedef char info_fits_16_bits[INFO_SIZE < 65536 ? 1 : -1];

struct lib_blob {
	uint16_t len;                         /* bytes in seg */
	uint8_t seg[];
};

static void put16(uint8_t *p, size_t v)
{
	p[0] = (uint8_t)(v >> 8);
	p[1] = (uint8_t)v;
}

static size_t get16(const uint8_t *p)
{
	return (size_t)p[0] << 8 | p[1];
}

lib_blob *lib_probe_pack(const mp_probe_info *info)
{
	const uint8_t *s = (const uint8_t *)info;
	uint8_t tmp[INFO_SIZE + 4 * (INFO_SIZE / ZRUN + 2)];
	size_t pos = 0, len = 0;
	lib_blob *b;

	while (pos < INFO_SIZE) {
		size_t start = pos, end;

		while (start < INFO_SIZE && !s[start])
			start++;
		if (start == INFO_SIZE)
			break;
		end = start;
		while (end < INFO_SIZE) {
			size_t z = end;

			if (s[end]) {
				end++;
				continue;
			}
			while (z < INFO_SIZE && !s[z])
				z++;
			if (z - end >= ZRUN || z == INFO_SIZE)
				break;
			end = z;
		}
		put16(tmp + len, start - pos);
		put16(tmp + len + 2, end - start);
		len += 4;
		memcpy(tmp + len, s + start, end - start);
		len += end - start;
		pos = end;
	}
	if (!(b = lib_alloc(sizeof(lib_blob) + len)))
		return NULL;
	b->len = (uint16_t)len;
	memcpy(b->seg, tmp, len);
	return b;
}

void lib_probe_unpack(const lib_blob *b, mp_probe_info *info)
{
	uint8_t *d = (uint8_t *)info;
	size_t pos = 0, i = 0;

	memset(info, 0, sizeof(*info));
	if (!b)
		return;
	while (i + 4 <= b->len) {
		const size_t skip = get16(b->seg + i), n = get16(b->seg + i + 2);

		i += 4;
		if (pos + skip + n > INFO_SIZE || i + n > b->len)
			break;
		pos += skip;
		memcpy(d + pos, b->seg + i, n);
		pos += n;
		i += n;
	}
}

/* ---- a set of strings -------------------------------------------------------------------------------------------- */

static uint32_t set_slot(const lib_set *s, const char *str, uint32_t h)
{
	uint32_t i = h & (s->cap - 1);

	while (s->str[i] && (s->hash[i] != h || strcmp(s->str[i], str) != 0))
		i = (i + 1) & (s->cap - 1);
	return i;
}

/* the strings of s into new arrays of cap slots (cap > s->n, a power of two); keep: NULL = all */
static int set_rebuild(lib_set *s, uint32_t cap, int (*keep)(const char *str, void *ctx), void *ctx)
{
	char **str = lib_alloc((size_t)cap * sizeof(char *));
	uint32_t *hash = lib_alloc((size_t)cap * sizeof(uint32_t));
	uint32_t i, n = 0;

	if (!str || !hash) {
		lib_free(str);
		lib_free(hash);
		return -1;
	}
	for (i = 0; i < s->cap; i++) {
		uint32_t j;

		if (!s->str[i])
			continue;
		if (keep && !keep(s->str[i], ctx)) {
			lib_free(s->str[i]);
			continue;
		}
		j = s->hash[i] & (cap - 1);
		while (str[j])
			j = (j + 1) & (cap - 1);
		str[j] = s->str[i];
		hash[j] = s->hash[i];
		n++;
	}
	lib_free(s->str);
	lib_free(s->hash);
	s->str = str;
	s->hash = hash;
	s->cap = cap;
	s->n = n;
	return 0;
}

int lib_set_has(const lib_set *s, const char *str)
{
	if (!s->cap || !str)
		return 0;
	return s->str[set_slot(s, str, lib_hash32(str))] != NULL;
}

int lib_set_add(lib_set *s, const char *str)
{
	uint32_t h, i;
	char *d;

	if (!str)
		return -1;
	if ((s->n + 1) * 2 > s->cap && set_rebuild(s, s->cap ? s->cap * 2 : 64, NULL, NULL) != 0)
		return -1;
	h = lib_hash32(str);
	i = set_slot(s, str, h);
	if (s->str[i])
		return 0;
	if (!(d = lib_strdup(str)))
		return -1;
	s->str[i] = d;
	s->hash[i] = h;
	s->n++;
	return 1;
}

int lib_set_keep(lib_set *s, int (*keep)(const char *str, void *ctx), void *ctx)
{
	if (!s->cap)
		return 0;
	return set_rebuild(s, s->cap, keep, ctx);
}

void lib_set_clear(lib_set *s)
{
	uint32_t i;

	for (i = 0; i < s->cap; i++)
		lib_free(s->str[i]);
	lib_free(s->str);
	lib_free(s->hash);
	memset(s, 0, sizeof(*s));
}
