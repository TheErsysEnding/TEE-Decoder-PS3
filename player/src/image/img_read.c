/* img_read.c - TEE Media Player PS3, the picture module's reader: a file through mp_plat.h (mp_fopen / mp_fread /
   mp_fseek) in large blocks - every file call on the console is a system call and its HDD is slow, while stb_image
   asks for 128 bytes at a time. The buffer holds the file's bytes [base, base + len); the read position is base + at.
   Reads larger than the buffer go straight into the caller's memory. A failed read sets err (and reads as the end),
   so that the caller can tell a read error from a broken picture. */
#include <string.h>

#include "img_int.h"

int img_rd_open(img_reader *r, const char *path, int cap)
{
	memset(r, 0, sizeof(*r));
	if (!path || !path[0] || !(r->f = mp_fopen(path)))
		return -1;
	r->size = mp_fsize(r->f);
	if (r->size < 0)
		r->size = 0;
	if (cap < 4096)
		cap = 4096;
	if (!(r->buf = (uint8_t *)img_alloc((size_t)cap))) {
		mp_fclose(r->f);
		r->f = NULL;
		return -2;
	}
	r->cap = cap;
	return 0;
}

void img_rd_close(img_reader *r)
{
	if (r->f)
		mp_fclose(r->f);
	img_free(r->buf);
	memset(r, 0, sizeof(*r));
}

/* reads up to n bytes at file offset off into dst (moving the system's file pointer only when it is elsewhere) */
static int64_t raw_read(img_reader *r, int64_t off, void *dst, int64_t n)
{
	int64_t got;

	if (n <= 0 || off >= r->size)
		return 0;
	if (n > r->size - off)
		n = r->size - off;
	if (r->fpos != off) {
		if (mp_fseek(r->f, off) != 0) {
			r->err = 1;
			return 0;
		}
		r->fpos = off;
	}
	got = mp_fread(r->f, dst, n);
	if (got <= 0) {                      /* (an error, or the file shrank under us) */
		r->err = 1;
		r->fpos = -1;
		return 0;
	}
	r->fpos += got;
	return got;
}

/* the next block, once the buffer is used up */
static int refill(img_reader *r)
{
	int64_t got;

	r->base += r->len;
	r->len = r->at = 0;
	got = raw_read(r, r->base, r->buf, r->cap);
	r->len = (int)got;
	return got > 0;
}

int img_rd_read(img_reader *r, void *dst, int n)
{
	uint8_t *d = (uint8_t *)dst;
	int done = 0;

	while (done < n) {
		int k = r->len - r->at;

		if (k == 0) {
			if (n - done >= r->cap) {    /* a large read: straight into dst, past the buffer */
				const int64_t off = r->base + r->len;
				const int64_t got = raw_read(r, off, d + done, (int64_t)(n - done));

				if (got <= 0)
					break;
				r->base = off + got;
				r->len = r->at = 0;
				done += (int)got;
				continue;
			}
			if (!refill(r))
				break;
			k = r->len;
		}
		if (k > n - done)
			k = n - done;
		memcpy(d + done, r->buf + r->at, (size_t)k);
		r->at += k;
		done += k;
	}
	return done;
}

void img_rd_seek(img_reader *r, int64_t off)
{
	if (off < 0)
		off = 0;
	if (off > r->size)
		off = r->size;
	if (off >= r->base && off <= r->base + r->len) {
		r->at = (int)(off - r->base);
		return;
	}
	r->base = off;                       /* the next read fills the buffer from here */
	r->len = r->at = 0;
}

int64_t img_rd_tell(const img_reader *r)
{
	return r->base + r->at;
}

int img_rd_eof(const img_reader *r)
{
	return r->base + r->at >= r->size || (r->err && r->at >= r->len);
}

int img_rd_ensure(img_reader *r, int n)
{
	if (n > r->cap)
		n = r->cap;
	if (r->len - r->at >= n)
		return n;
	if (r->at > 0) {                     /* what is left to the front */
		memmove(r->buf, r->buf + r->at, (size_t)(r->len - r->at));
		r->base += r->at;
		r->len -= r->at;
		r->at = 0;
	}
	while (r->len < n) {
		const int64_t got = raw_read(r, r->base + r->len, r->buf + r->len, (int64_t)(r->cap - r->len));

		if (got <= 0)
			break;
		r->len += (int)got;
	}
	return r->len - r->at < n ? r->len - r->at : n;
}
