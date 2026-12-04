/* dmx_io.c - TEE Media Player PS3, containers: buffered reading over mp_plat.h's files. The PS3's file calls cost
   much per call, so the demuxers never read small pieces from the file: a refill asks for a whole block (256 KB, 64 KB
   while probing) and keeps what the buffer still holds of it; reads of a block or more go straight to the caller's
   memory. */
#include <string.h>
#include "dmx_int.h"

int dmx_io_open(dmx_io *io, const char *path, int block)
{
	memset(io, 0, sizeof(*io));
	io->f = mp_fopen(path);
	if (!io->f)
		return -1;
	io->size = mp_fsize(io->f);
	io->buf = dmx_alloc((size_t)block);
	if (io->size < 0 || !io->buf) {
		dmx_io_close(io);
		return -1;
	}
	io->cap = io->block = block;
	io->fpos = 0;
	return 0;
}

void dmx_io_close(dmx_io *io)
{
	if (io->f)
		mp_fclose(io->f);
	dmx_free(io->buf);
	io->f = NULL;
	io->buf = NULL;
}

void dmx_io_block(dmx_io *io, int block)
{
	io->block = block < 4096 ? 4096 : block > io->cap ? io->cap : block;
}

/* reads n bytes at file offset `at` into dst; returns the bytes read */
static int64_t file_read(dmx_io *io, int64_t at, uint8_t *dst, int64_t n)
{
	int64_t got = 0;

	if (io->err)
		return 0;
	if (at != io->fpos) {
		if (mp_fseek(io->f, at) < 0) {
			io->err = 1;
			return 0;
		}
		io->fpos = at;
	}
	while (got < n) {
		int64_t r = mp_fread(io->f, dst + got, n - got);

		io->calls++;
		if (r <= 0) {
			if (r < 0)
				io->err = 1;
			break;
		}
		got += r;
	}
	io->fpos += got;
	io->bytes += got;
	if (got < n)
		io->fpos = -1;              /* (a short read: where the file stands is not certain) */
	DMX_TRACE("dmx: read %lld at %lld: %lld%s", (long long)n, (long long)at, (long long)got, io->err ? " (error)" : "");
	return got;
}

/* makes the buffer hold the bytes from io->pos on: as many as a block (at least `want`, at most cap), keeping what
   the buffer already has of them */
static void refill(dmx_io *io, int want)
{
	int64_t at = io->pos, end;
	int keep = 0, n;

	if (want > io->cap)
		want = io->cap;
	n = io->block > want ? io->block : want;
	if (at >= io->buf_pos && at < io->buf_pos + io->buf_len) {
		keep = (int)(io->buf_pos + io->buf_len - at);
		memmove(io->buf, io->buf + (at - io->buf_pos), (size_t)keep);
	}
	io->buf_pos = at;
	io->buf_len = keep;
	end = at + n;
	if (end > io->size)
		end = io->size;
	if (end > at + keep)
		io->buf_len += (int)file_read(io, at + keep, io->buf + keep, end - (at + keep));
}

int64_t dmx_read(dmx_io *io, void *dst, int64_t n)
{
	uint8_t *out = dst;
	int64_t done = 0;

	if (n <= 0)
		return 0;
	if (io->pos >= io->size)
		return 0;
	if (n > io->size - io->pos)
		n = io->size - io->pos;
	while (done < n) {
		if (io->pos >= io->buf_pos && io->pos < io->buf_pos + io->buf_len) {
			int64_t c = io->buf_pos + io->buf_len - io->pos;

			if (c > n - done)
				c = n - done;
			memcpy(out + done, io->buf + (io->pos - io->buf_pos), (size_t)c);
			done += c;
			io->pos += c;
		} else if (n - done >= io->block) {
			int64_t r = file_read(io, io->pos, out + done, n - done);

			done += r;
			io->pos += r;
			if (r < 1)
				break;
		} else {
			refill(io, 0);
			if (io->buf_len == 0)
				break;
		}
	}
	return done;
}

const uint8_t *dmx_peek(dmx_io *io, int n, int *got)
{
	int64_t avail, want_end;

	if (n > io->cap)
		n = io->cap;
	if (n < 0)
		n = 0;
	if (io->pos >= io->size) {
		*got = 0;
		return io->buf;
	}
	want_end = io->pos + n > io->size ? io->size : io->pos + n;
	if (!(io->pos >= io->buf_pos && want_end <= io->buf_pos + io->buf_len))
		refill(io, n);
	avail = io->pos >= io->buf_pos && io->pos < io->buf_pos + io->buf_len ? io->buf_pos + io->buf_len - io->pos : 0;
	*got = (int)(avail < n ? avail : n);
	return avail > 0 ? io->buf + (io->pos - io->buf_pos) : io->buf;
}
