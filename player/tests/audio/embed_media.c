/* embed_media.c - writes the RPCS3 test program's embedded streams (ppu_set.h: the first packets of some test
   streams with their OpusHead / AudioSpecificConfig) as C. Usage: embed_media <media folder> <out.c> */
#include <stdio.h>
#include <stdlib.h>
#include "../../src/core/mp_audio.h"
#include "media.h"
#include "ppu_set.h"

static void bytes(FILE *f, const unsigned char *p, long n)
{
	long i;

	for (i = 0; i < n; i++)
		fprintf(f, "%s%u,", i % 24 ? "" : "\n\t", p[i]);
	if (n == 0)
		fprintf(f, "0");
}

int main(int argc, char **argv)
{
	FILE *f;
	int s, k;

	if (argc != 3)
		return 2;
	f = fopen(argv[2], "w");
	if (!f)
		return 1;
	fprintf(f, "/* made by player/tests/audio/embed_media.c from the media of mkmedia.sh - do not edit */\n");
	fprintf(f, "#include \"embed.h\"\n");
	for (s = 0; s < PPU_SET_N; s++) {
		char path[1024];
		media m;
		long total = 0;

		snprintf(path, sizeof(path), "%s/%s", argv[1], ppu_set[s].file);
		if (media_load(path, &m) != 0 || m.n < ppu_set[s].packets) {
			fprintf(stderr, "embed_media: %s not read\n", path);
			return 1;
		}
		fprintf(f, "static const unsigned char %s_extra[] = {", ppu_set[s].name);
		bytes(f, m.extra, m.adts ? 0 : m.extra_len);
		fprintf(f, "\n};\nstatic const unsigned char %s_data[] = {", ppu_set[s].name);
		for (k = 0; k < ppu_set[s].packets; k++) {
			bytes(f, m.pkt[k], m.len[k]);
			total += m.len[k];
		}
		fprintf(f, "\n};\nstatic const int %s_lens[] = {", ppu_set[s].name);
		for (k = 0; k < ppu_set[s].packets; k++)
			fprintf(f, "%s%d,", k % 16 ? "" : "\n\t", m.len[k]);
		fprintf(f, "\n};\n");
		fprintf(stderr, "embed_media: %s %d packets, %ld bytes\n", ppu_set[s].name, ppu_set[s].packets, total);
		media_free(&m);
	}
	fprintf(f, "const emb_stream emb_streams[] = {\n");
	for (s = 0; s < PPU_SET_N; s++) {
		char path[1024];
		media m;

		snprintf(path, sizeof(path), "%s/%s", argv[1], ppu_set[s].file);
		media_load(path, &m);
		fprintf(f, "\t{ \"%s\", %d, %s_extra, %d, %d, %s_data, %s_lens, %d, %d, %d },\n", ppu_set[s].name, m.codec,
		        ppu_set[s].name, m.adts ? 0 : m.extra_len, m.adts, ppu_set[s].name, ppu_set[s].name,
		        ppu_set[s].packets, m.rate, m.channels);
		media_free(&m);
	}
	fprintf(f, "};\nconst int emb_nstreams = %d;\n", PPU_SET_N);
	fclose(f);
	return 0;
}
