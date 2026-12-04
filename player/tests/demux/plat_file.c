/* plat_file.c - the file functions of mp_plat.h for the demuxer's Mac tests (a stand-in of their own: the simulator's
   plat_mac.c is leaf 1.5's). stdio underneath; counts the calls so that a test can see how the demuxer reads.
   Fuzzing: the environment variable DMX_FUZZ makes every file a broken one without copying it:
     "t=N"   the file ends after N bytes (mp_fsize says N, reads stop there)
     "P:X"   the byte at offset P is XORed with X (hex), several separated by commas, e.g. "t=50000,112:ff,4000:01" */
#define _FILE_OFFSET_BITS 64
#include <stdio.h>
#include <stdlib.h>
#include <sys/types.h>
#include "mp_plat.h"

struct mp_file {
	FILE *f;
	int64_t size, pos;
};

static struct { int64_t pos; unsigned x; } fz[256];
static int nfz = -1;
static int64_t fz_trunc = -1;

static void fuzz_init(void)
{
	const char *e = getenv("DMX_FUZZ");

	nfz = 0;
	while (e && *e) {
		char *end;

		if (e[0] == 't' && e[1] == '=') {
			fz_trunc = strtoll(e + 2, &end, 10);
		} else {
			long long p = strtoll(e, &end, 10);

			if (*end == ':' && nfz < 256) {
				fz[nfz].pos = p;
				fz[nfz].x = (unsigned)strtoul(end + 1, &end, 16);
				nfz++;
			}
		}
		while (*end && *end != ',')
			end++;
		e = *end ? end + 1 : end;
	}
}

int64_t plat_file_reads, plat_file_bytes, plat_file_seeks;

mp_file *mp_fopen(const char *path)
{
	mp_file *f = calloc(1, sizeof(*f));

	if (!f)
		return NULL;
	f->f = fopen(path, "rb");
	if (!f->f || fseeko(f->f, 0, SEEK_END) != 0) {
		if (f->f)
			fclose(f->f);
		free(f);
		return NULL;
	}
	f->size = ftello(f->f);
	fseeko(f->f, 0, SEEK_SET);
	if (nfz < 0)
		fuzz_init();
	if (fz_trunc >= 0 && fz_trunc < f->size)
		f->size = fz_trunc;
	return f;
}

int64_t mp_fread(mp_file *f, void *buf, int64_t n)
{
	size_t r;

	if (n <= 0)
		return 0;
	if (n > f->size - f->pos)
		n = f->size - f->pos > 0 ? f->size - f->pos : 0;
	r = n ? fread(buf, 1, (size_t)n, f->f) : 0;
	plat_file_reads++;
	plat_file_bytes += (int64_t)r;
	if (r == 0 && n && ferror(f->f))
		return -1;
	for (int i = 0; i < nfz; i++)
		if (fz[i].pos >= f->pos && fz[i].pos < f->pos + (int64_t)r)
			((unsigned char *)buf)[fz[i].pos - f->pos] ^= (unsigned char)fz[i].x;
	f->pos += (int64_t)r;
	return (int64_t)r;
}

int mp_fseek(mp_file *f, int64_t offset)
{
	plat_file_seeks++;
	if (offset < 0 || fseeko(f->f, (off_t)offset, SEEK_SET) != 0)
		return -1;
	f->pos = offset;
	return 0;
}

int64_t mp_ftell(const mp_file *f) { return f->pos; }
int64_t mp_fsize(const mp_file *f) { return f->size; }

void mp_fclose(mp_file *f)
{
	if (!f)
		return;
	fclose(f->f);
	free(f);
}

/* mp_log for the demuxer's trace (mp_demux_trace): to stderr */
#include <stdarg.h>
void mp_log(const char *fmt, ...)
{
	va_list ap;

	va_start(ap, fmt);
	vfprintf(stderr, fmt, ap);
	va_end(ap);
	fputc('\n', stderr);
}
