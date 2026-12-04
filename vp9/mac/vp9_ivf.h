/* TEE VP9 SPU Test: IVF files (raw VP9 frames, as libvpx writes them) - the whole file in memory, its packets. */
#ifndef VP9_IVF_H
#define VP9_IVF_H

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
	uint8_t *data;
	size_t size;
	int width, height, rate, scale, count;
	const uint8_t **pkt;
	uint32_t *pkt_size;
} ivf_file;

static int ivf_open(ivf_file *f, const char *path)
{
	FILE *fp = fopen(path, "rb");
	size_t pos;
	int cap = 0;

	memset(f, 0, sizeof(*f));
	if (!fp)
		return -1;
	fseek(fp, 0, SEEK_END);
	f->size = (size_t)ftell(fp);
	fseek(fp, 0, SEEK_SET);
	f->data = malloc(f->size + 64);
	if (!f->data || fread(f->data, 1, f->size, fp) != f->size) {
		fclose(fp);
		return -1;
	}
	fclose(fp);
	memset(f->data + f->size, 0, 64);
	if (f->size < 32 || memcmp(f->data, "DKIF", 4) || memcmp(f->data + 8, "VP90", 4))
		return -1;
	f->width = f->data[12] | f->data[13] << 8;
	f->height = f->data[14] | f->data[15] << 8;
	f->rate = (int)(f->data[16] | f->data[17] << 8 | f->data[18] << 16 | (uint32_t)f->data[19] << 24);
	f->scale = (int)(f->data[20] | f->data[21] << 8 | f->data[22] << 16 | (uint32_t)f->data[23] << 24);
	pos = (size_t)(f->data[6] | f->data[7] << 8);
	while (pos + 12 <= f->size) {
		const uint32_t sz = f->data[pos] | f->data[pos + 1] << 8 | f->data[pos + 2] << 16 | (uint32_t)f->data[pos + 3] << 24;

		if (pos + 12 + sz > f->size)
			break;
		if (f->count == cap) {
			cap = cap ? cap * 2 : 1024;
			f->pkt = realloc(f->pkt, sizeof(*f->pkt) * (size_t)cap);
			f->pkt_size = realloc(f->pkt_size, sizeof(*f->pkt_size) * (size_t)cap);
		}
		f->pkt[f->count] = f->data + pos + 12;
		f->pkt_size[f->count++] = sz;
		pos += 12 + sz;
	}
	return 0;
}

#endif
