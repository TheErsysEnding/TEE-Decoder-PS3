/* vp9dec - TEE VP9 SPU Test: the whole decoder on the Mac (parse stage -> records -> pixel stage), every shown
   picture's MD5 compared with the reference (refs/<stream>.framemd5: ffmpeg's VP9 decoder, equal to libvpx).

   vp9dec stream.ivf [reference.framemd5] [-n max] [-w first_wrong.yuv] */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "md5.h"
#include "vp9_dec.h"
#include "vp9_ivf.h"
#include "vp9_recon.h"

static double now(void)
{
	struct timespec t;

	clock_gettime(CLOCK_MONOTONIC, &t);
	return (double)t.tv_sec + t.tv_nsec / 1e9;
}

static void frame_md5(const vp9_frame *f, char hex[33])
{
	md5_ctx c;
	int r;

	md5_init(&c);
	for (r = 0; r < f->height; r++)
		md5_update(&c, f->y + (size_t)r * (size_t)f->stride_y, (size_t)f->width);
	for (r = 0; r < (f->height + 1) / 2; r++)
		md5_update(&c, f->u + (size_t)r * (size_t)f->stride_c, (size_t)(f->width + 1) / 2);
	for (r = 0; r < (f->height + 1) / 2; r++)
		md5_update(&c, f->v + (size_t)r * (size_t)f->stride_c, (size_t)(f->width + 1) / 2);
	md5_final(&c, hex);
}

int main(int argc, char **argv)
{
	const char *path = NULL, *refpath = NULL, *dump = NULL;
	char (*refs)[33] = NULL, err[200];
	int nref = 0, maxp = 0, i, a, shown = 0, frames = 0, equal = 0, differ = 0, first_bad = -1;
	size_t cap = 64u << 20;
	uint8_t *records = malloc(cap);
	vp9_parser *p = calloc(1, sizeof(vp9_parser));
	vp9_recon *rc = calloc(1, sizeof(vp9_recon));
	ivf_file f;
	double t0, t_parse = 0, t_recon = 0;

	for (a = 1; a < argc; a++) {
		if (!strcmp(argv[a], "-n") && a + 1 < argc)
			maxp = atoi(argv[++a]);
		else if (!strcmp(argv[a], "-w") && a + 1 < argc)
			dump = argv[++a];
		else if (!path)
			path = argv[a];
		else
			refpath = argv[a];
	}
	if (!path || ivf_open(&f, path) != 0) {
		fprintf(stderr, "usage: vp9dec stream.ivf [reference.framemd5] [-n max] [-w first_wrong.yuv]\n");
		return 2;
	}
	if (refpath) {
		FILE *rf = fopen(refpath, "r");
		char line[256];
		int cap2 = 0;

		while (rf && fgets(line, sizeof(line), rf)) {
			char *h = strrchr(line, ',');

			if (line[0] == '#' || !h)
				continue;
			if (nref == cap2) {
				cap2 = cap2 ? cap2 * 2 : 1024;
				refs = realloc(refs, sizeof(*refs) * (size_t)cap2);
			}
			sscanf(h + 1, " %32s", refs[nref++]);
		}
		if (rf)
			fclose(rf);
	}
	vp9_parser_init(p);
	vp9_recon_init(rc);
	for (i = 0; i < f.count && (!maxp || shown < maxp); i++) {
		const uint8_t *fr[8];
		size_t fs[8];
		int n = vp9_superframe(f.pkt[i], f.pkt_size[i], fr, fs, 8), k;

		for (k = 0; k < n; k++) {
			long r;
			int out = -1;

			t0 = now();
			r = vp9_parse_frame(p, fr[k], fs[k], records, cap, err, sizeof(err));
			t_parse += now() - t0;
			if (r < 0) {
				fprintf(stderr, "packet %d frame %d: parse: %s\n", i, k, err);
				return 1;
			}
			if (p->h.show_existing_frame) {
				out = rc->slot[p->h.existing_idx];
			} else {
				int fi;

				t0 = now();
				fi = vp9_recon_frame(rc, &p->h, records, r, err, sizeof(err));
				t_recon += now() - t0;
				if (fi < 0) {
					fprintf(stderr, "packet %d frame %d: recon: %s\n", i, k, err);
					return 1;
				}
				frames++;
				rc->frames[fi].refs++;                       /* held while it is shown */
				vp9_recon_refresh(rc, &p->h, fi);
				if (p->h.show_frame)
					out = fi;
				rc->frames[fi].refs--;
			}
			if (out >= 0) {
				char hex[33];

				frame_md5(&rc->frames[out], hex);
				if (shown < nref) {
					if (!strcmp(hex, refs[shown])) {
						equal++;
					} else {
						if (differ++ < 5)
							fprintf(stderr, "picture %d (packet %d, %s): md5 %s, reference %s\n", shown, i,
							        p->h.frame_type == KEY_FRAME ? "key" : "inter", hex, refs[shown]);
						if (first_bad < 0) {
							first_bad = shown;
							if (dump) {
								FILE *df = fopen(dump, "wb");
								const vp9_frame *o = &rc->frames[out];
								int r2;

								for (r2 = 0; df && r2 < o->height; r2++)
									fwrite(o->y + (size_t)r2 * (size_t)o->stride_y, 1, (size_t)o->width, df);
								for (r2 = 0; df && r2 < o->height / 2; r2++)
									fwrite(o->u + (size_t)r2 * (size_t)o->stride_c, 1, (size_t)o->width / 2, df);
								for (r2 = 0; df && r2 < o->height / 2; r2++)
									fwrite(o->v + (size_t)r2 * (size_t)o->stride_c, 1, (size_t)o->width / 2, df);
								if (df)
									fclose(df);
							}
						}
					}
				}
				shown++;
			}
		}
	}
	printf("%s: %d frames decoded, %d pictures shown: %d equal to the reference, %d differ%s (first: %d); "
	       "Mac: parse %.1f ms, pixels %.1f ms per frame\n",
	       path, frames, shown, equal, differ, nref ? "" : " (no reference)", first_bad, frames ? t_parse * 1000 / frames : 0,
	       frames ? t_recon * 1000 / frames : 0);
	vp9_recon_free(rc);
	vp9_parser_free(p);
	return differ || !equal ? 1 : 0;
}
