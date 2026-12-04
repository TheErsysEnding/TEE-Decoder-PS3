/* plat_files.c - the file functions of mp_plat.h for the sound tests that read through the demuxer (test_adec's
   sound files): stdio underneath (the demuxer's own tests have theirs, with fuzzing: tests/demux/plat_file.c). */
#define _FILE_OFFSET_BITS 64
#include <stdio.h>
#include <stdlib.h>
#include <sys/types.h>
#include "../../src/core/mp_plat.h"

struct mp_file {
	FILE *f;
	int64_t size;
};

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
	return f;
}

int64_t mp_fread(mp_file *f, void *buf, int64_t n)
{
	size_t r;

	if (n <= 0)
		return 0;
	r = fread(buf, 1, (size_t)n, f->f);
	if (r == 0 && ferror(f->f))
		return -1;
	return (int64_t)r;
}

int mp_fseek(mp_file *f, int64_t offset)
{
	return offset < 0 || fseeko(f->f, (off_t)offset, SEEK_SET) != 0 ? -1 : 0;
}

int64_t mp_ftell(const mp_file *f) { return (int64_t)ftello(f->f); }
int64_t mp_fsize(const mp_file *f) { return f->size; }

void mp_fclose(mp_file *f)
{
	if (!f)
		return;
	fclose(f->f);
	free(f);
}
