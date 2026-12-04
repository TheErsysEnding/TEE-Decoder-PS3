/* vp9parse - TEE VP9 SPU Test: the parse stage alone over a stream (IVF), every frame: headers, all tiles into
   records, adaptation. Reports per stream what was parsed, the records' size and the tiles' slack (bits left
   unread at a tile's end: a parse that goes wrong reads past the end or stops far before it).
   With -r dir it writes dir/<stream>.ref, the reference the PS3 test checks every frame against: per frame (decode
   order, hidden ones too) its index, type (0 key, 1 inter, 2 intra-only, 3 show_existing_frame), show_frame, size in
   bytes, records in bytes, the records' hash (vp9_records_hash), blocks, transform blocks, coefficients.

   vp9parse [-r dir] stream.ivf [...] */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "vp9_dec.h"
#include "vp9_ivf.h"

int main(int argc, char **argv)
{
	int a, bad = 0;
	size_t cap = 64u << 20;
	uint8_t *records = malloc(cap);
	const char *refdir = NULL;

	for (a = 1; a < argc; a++) {
		FILE *ref = NULL;

		if (!strcmp(argv[a], "-r") && a + 1 < argc) {
			refdir = argv[++a];
			continue;
		}
		ivf_file f;
		vp9_parser *p = calloc(1, sizeof(vp9_parser));
		char err[200];
		int i, frames = 0, shown = 0, failed = 0;
		long slack_max = 0, rec_max = 0;
		double rec_sum = 0, blocks = 0, coefs = 0, txb = 0;
		struct timespec t0, t1;

		if (ivf_open(&f, argv[a]) != 0) {
			fprintf(stderr, "%s: not an IVF VP9 file\n", argv[a]);
			bad = 1;
			continue;
		}
		vp9_parser_init(p);
		if (refdir) {
			const char *base = strrchr(argv[a], '/') ? strrchr(argv[a], '/') + 1 : argv[a];
			char path[512];

			snprintf(path, sizeof(path), "%s/%.*s.ref", refdir, (int)(strlen(base) - (strstr(base, ".ivf") ? 4 : 0)), base);
			ref = fopen(path, "w");
			if (ref)
				fprintf(ref, "# %s: idx type show size bytes hash blocks txblocks coefs\n", base);
		}
		clock_gettime(CLOCK_MONOTONIC, &t0);
		for (i = 0; i < f.count && !failed; i++) {
			const uint8_t *fr[8];
			size_t fs[8];
			int n = vp9_superframe(f.pkt[i], f.pkt_size[i], fr, fs, 8), k;

			for (k = 0; k < n; k++) {
				long r = vp9_parse_frame(p, fr[k], fs[k], records, cap, err, sizeof(err));

				if (r < 0) {
					fprintf(stderr, "%s: packet %d frame %d: %s\n", argv[a], i, k, err);
					failed = 1;
					break;
				}
				if (ref)
					fprintf(ref, "%d %d %d %lu %ld %08x %u %u %u\n", frames,
					        p->h.show_existing_frame ? 3 : p->h.frame_type == KEY_FRAME ? 0 : p->h.intra_only ? 2 : 1, p->h.show_frame,
					        (unsigned long)fs[k], r, vp9_records_hash(VP9_HASH_INIT, records, (size_t)r), r ? p->blocks : 0,
					        r ? p->tx_blocks : 0, r ? p->coefs : 0);
				frames++;
				shown += p->h.show_frame;
				rec_sum += (double)r;
				if (r > rec_max)
					rec_max = r;
				if (p->tile_slack_bits_max > slack_max)
					slack_max = p->tile_slack_bits_max;
				blocks += p->blocks;
				coefs += p->coefs;
				txb += p->tx_blocks;
			}
		}
		clock_gettime(CLOCK_MONOTONIC, &t1);
		printf("%s: %d packets, %d frames parsed (%d shown)%s; records %.0f KB per frame (largest %ld KB); per frame %.0f blocks, "
		       "%.0f transform blocks, %.0f coefficients; largest tile slack %ld bits; %.1f frames/s on this Mac\n",
		       argv[a], f.count, frames, shown, failed ? " - FAILED" : "", frames ? rec_sum / frames / 1024 : 0, rec_max / 1024,
		       frames ? blocks / frames : 0, frames ? txb / frames : 0, frames ? coefs / frames : 0, slack_max,
		       frames / ((double)(t1.tv_sec - t0.tv_sec) + (t1.tv_nsec - t0.tv_nsec) / 1e9));
		bad |= failed;
		if (ref)
			fclose(ref);
		vp9_parser_free(p);
		free(p);
		free(f.data);
	}
	free(records);
	return bad;
}
