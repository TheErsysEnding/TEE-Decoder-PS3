/* TEE HEVC building block - made by hevc/baustein/make_baustein.sh from hevc/common/md5.c; do not edit here: change the
   project's file and run the script again. */
/* TEE HEVC - MD5 (RFC 1321, section 3: steps 1 - 5) */
#include "md5.h"

#include <string.h>

/* T[i] = floor(2^32 * abs(sin(i + 1))), RFC 1321 section 3.4 */
static const uint32_t md5_t[64] = {
	0xd76aa478, 0xe8c7b756, 0x242070db, 0xc1bdceee, 0xf57c0faf, 0x4787c62a, 0xa8304613, 0xfd469501,
	0x698098d8, 0x8b44f7af, 0xffff5bb1, 0x895cd7be, 0x6b901122, 0xfd987193, 0xa679438e, 0x49b40821,
	0xf61e2562, 0xc040b340, 0x265e5a51, 0xe9b6c7aa, 0xd62f105d, 0x02441453, 0xd8a1e681, 0xe7d3fbc8,
	0x21e1cde6, 0xc33707d6, 0xf4d50d87, 0x455a14ed, 0xa9e3e905, 0xfcefa3f8, 0x676f02d9, 0x8d2a4c8a,
	0xfffa3942, 0x8771f681, 0x6d9d6122, 0xfde5380c, 0xa4beea44, 0x4bdecfa9, 0xf6bb4b60, 0xbebfbc70,
	0x289b7ec6, 0xeaa127fa, 0xd4ef3085, 0x04881d05, 0xd9d4d039, 0xe6db99e5, 0x1fa27cf8, 0xc4ac5665,
	0xf4292244, 0x432aff97, 0xab9423a7, 0xfc93a039, 0x655b59c3, 0x8f0ccc92, 0xffeff47d, 0x85845dd1,
	0x6fa87e4f, 0xfe2ce6e0, 0xa3014314, 0x4e0811a1, 0xf7537e82, 0xbd3af235, 0x2ad7d2bb, 0xeb86d391
};

/* per-round rotation amounts (s values of the four rounds) */
static const uint8_t md5_s[4][4] = { { 7, 12, 17, 22 }, { 5, 9, 14, 20 }, { 4, 11, 16, 23 }, { 6, 10, 15, 21 } };

static uint32_t rotl(uint32_t x, unsigned n)
{
	return (x << n) | (x >> (32 - n));
}

/* one 64-byte block (section 3.4): the 16 words are taken little-endian, byte by byte */
static void md5_block(uint32_t st[4], const uint8_t *p)
{
	uint32_t x[16], a = st[0], b = st[1], c = st[2], d = st[3];

	for (int i = 0; i < 16; i++)
		x[i] = (uint32_t)p[4 * i] | (uint32_t)p[4 * i + 1] << 8 | (uint32_t)p[4 * i + 2] << 16 |
		       (uint32_t)p[4 * i + 3] << 24;
	for (int i = 0; i < 64; i++) {
		const int round = i >> 4;
		uint32_t f;
		int k;

		switch (round) {
		case 0:  f = (b & c) | (~b & d); k = i; break;                       /* F, X[i] */
		case 1:  f = (b & d) | (c & ~d); k = (1 + 5 * i) & 15; break;        /* G */
		case 2:  f = b ^ c ^ d;          k = (5 + 3 * i) & 15; break;        /* H */
		default: f = c ^ (b | ~d);       k = (7 * i) & 15; break;            /* I */
		}
		f = b + rotl(a + f + md5_t[i] + x[k], md5_s[round][i & 3]);
		a = d;
		d = c;
		c = b;
		b = f;
	}
	st[0] += a;
	st[1] += b;
	st[2] += c;
	st[3] += d;
}

void hevc_md5_init(hevc_md5 *m)
{
	/* section 3.3: word A 01 23 45 67, B 89 ab cd ef, C fe dc ba 98, D 76 54 32 10 (low-order bytes first) */
	m->state[0] = 0x67452301;
	m->state[1] = 0xefcdab89;
	m->state[2] = 0x98badcfe;
	m->state[3] = 0x10325476;
	m->bytes = 0;
}

void hevc_md5_update(hevc_md5 *m, const void *data, size_t size)
{
	const uint8_t *p = data;
	size_t have = (size_t)(m->bytes & 63);

	m->bytes += size;
	if (have) {
		const size_t take = 64 - have < size ? 64 - have : size;

		memcpy(m->block + have, p, take);
		p += take;
		size -= take;
		if (have + take < 64)
			return;
		md5_block(m->state, m->block);
	}
	for (; size >= 64; p += 64, size -= 64)
		md5_block(m->state, p);
	if (size)
		memcpy(m->block, p, size);
}

void hevc_md5_final(hevc_md5 *m, uint8_t digest[16])
{
	/* section 3.1 / 3.2: a 1 bit, zeros up to 448 mod 512 bits, then the bit length (64 bits, low byte first) */
	const uint64_t bits = m->bytes * 8;
	size_t have = (size_t)(m->bytes & 63);

	m->block[have++] = 0x80;
	if (have > 56) {
		memset(m->block + have, 0, 64 - have);
		md5_block(m->state, m->block);
		have = 0;
	}
	memset(m->block + have, 0, 56 - have);
	for (int i = 0; i < 8; i++)
		m->block[56 + i] = (uint8_t)(bits >> (8 * i));
	md5_block(m->state, m->block);
	/* section 3.5: A, B, C, D, each low-order byte first */
	for (int i = 0; i < 4; i++)
		for (int j = 0; j < 4; j++)
			digest[4 * i + j] = (uint8_t)(m->state[i] >> (8 * j));
}
