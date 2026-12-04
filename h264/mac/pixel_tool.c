/* pixel_tool - decodes an H.264 Annex B stream with the test's own parser + reconstruction and compares
   every picture with ffmpeg's decode, byte for byte.

   pixel_tool [-n] [-q] [-f max] [-r out.pref] [-d out.dref] [-m] stream.264
     -n        no deblocking (compared with ffmpeg -skip_loop_filter all)
     -f max    stop after max pictures
     -r file   per-picture reference for the PS3: index type hash-of-the-cropped-picture (decoding order)
     -d file   the same with the TEE Decoder's check hash (common/pichash.h)
     -m        time the reconstruction parts on the Mac
     -q        only the summary */
#include "../common/cabac_slice.h"
#include "../common/dpb.h"
#include "../common/h264_hdr.h"
#include "../common/recon.h"
#include "../common/pichash.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static h264_sps sps_tab[32];
static h264_pps pps_tab[256];

/* ---- the parser's output collected for one picture --------------------------------------------------- */

typedef struct {
	int16_t *all;
	size_t n, cap;
	int16_t buf[1 << 15];
} collect;

static void collect_flush(cabac_out *o)
{
	collect *k = o->user;
	size_t n = (size_t)(o->wp - k->buf);

	if (k->n + n > k->cap) {
		k->cap = (k->n + n) * 2;
		k->all = realloc(k->all, k->cap * sizeof(int16_t));
	}
	memcpy(k->all + k->n, k->buf, n * sizeof(int16_t));
	k->n += n;
	o->wp = k->buf;
}

static void *alloc128(size_t n)
{
	void *p = NULL;

	return posix_memalign(&p, 128, n) == 0 ? p : NULL;
}

/* ---- output order and the comparison --------------------------------------------------------------- */

typedef struct {
	int idr_seq, poc, index, type;
	uint8_t *yuv;                   /* cropped I420 */
} outpic;

static uint32_t fnv(uint32_t h, const uint8_t *p, size_t n)
{
	while (n--)
		h = (h ^ *p++) * 0x01000193u;
	return h;
}

int main(int argc, char **argv)
{
	const char *path = NULL, *ref_path = NULL, *dref_path = NULL;
	int nodeblock = 0, quiet = 0, max_pics = 1 << 30, timing = 0, i;
	FILE *f, *ff = NULL, *rf = NULL, *df = NULL;
	uint8_t *data, *rbsp;
	size_t size, pos = 0, nal_len, fsize = 0;
	const uint8_t *nal;
	static dpb d;
	int dpb_ready = 0, npics = 0, idr_seq = -1, bad_pics = 0, compared = 0, cw = 0, chh = 0, crop_x = 0, crop_y = 0;
	outpic q[16];
	int nq = 0;
	recon_dbk *dbk = NULL;
	uint8_t *ffbuf = NULL;
	uint64_t times[RT_PARTS] = { 0 };
	static collect col;

	for (i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "-n"))
			nodeblock = 1;
		else if (!strcmp(argv[i], "-q"))
			quiet = 1;
		else if (!strcmp(argv[i], "-m"))
			timing = 1;
		else if (!strcmp(argv[i], "-f") && i + 1 < argc)
			max_pics = atoi(argv[++i]);
		else if (!strcmp(argv[i], "-r") && i + 1 < argc)
			ref_path = argv[++i];
		else if (!strcmp(argv[i], "-d") && i + 1 < argc)
			dref_path = argv[++i];
		else
			path = argv[i];
	}
	if (!path) {
		fprintf(stderr, "usage: pixel_tool [-n] [-q] [-m] [-f max] [-r out.pref] stream.264\n");
		return 2;
	}
	f = fopen(path, "rb");
	if (!f) {
		perror(path);
		return 1;
	}
	fseek(f, 0, SEEK_END);
	size = (size_t)ftell(f);
	fseek(f, 0, SEEK_SET);
	data = malloc(size + 64);
	rbsp = malloc(size + 64);
	if (fread(data, 1, size, f) != size)
		return 1;
	fclose(f);
	{
		char cmd[1024];

		snprintf(cmd, sizeof(cmd), "ffmpeg -v quiet -threads 1 %s -i '%s' -f rawvideo -pix_fmt yuv420p -",
		         nodeblock ? "-skip_loop_filter all" : "", path);
		ff = popen(cmd, "r");
	}
	if (ref_path) {
		rf = fopen(ref_path, "w");
		if (rf)
			fprintf(rf, "# pixel_tool reference: index type hash (FNV-1a of the cropped Y, U, V planes)\n");
	}
	if (dref_path) {
		df = fopen(dref_path, "w");
		if (df)
			fprintf(df, "# TEE Decoder reference (pixel_tool -d): index type hash (common/pichash.h), decoding order\n");
	}

	while ((nal = h264_next_nal(data, size, &pos, &nal_len)) != NULL && npics < max_pics) {
		size_t n;
		int type = nal[0] & 31;

		if (nal_len < 2)
			continue;
		n = h264_unescape(nal, nal_len, rbsp);
		memset(rbsp + n, 0, 64);
		if (type == 7) {
			h264_sps s;

			if (h264_parse_sps(rbsp, n, &s) == 0 && s.sps_id < 32)
				sps_tab[s.sps_id] = s;
		} else if (type == 8) {
			h264_pps p;

			if (h264_parse_pps(rbsp, n, sps_tab, &p) == 0)
				pps_tab[p.pps_id] = p;
		} else if (type == 1 || type == 5) {
			h264_slice_hdr sh;
			const h264_sps *sps;
			const h264_pps *pps;
			cabac_slice_params prm;
			cabac_stats st;
			cabac_out out;
			static recon_params rp;
			int slot, rc, k;
			recon_pic *pic;

			if (h264_parse_slice_hdr(rbsp, n, sps_tab, pps_tab, &sh) != 0 || sh.first_mb != 0) {
				fprintf(stderr, "picture %d: slice header not usable\n", npics);
				return 1;
			}
			pps = &pps_tab[sh.pps_id];
			sps = &sps_tab[pps->sps_id];
			if (!dpb_ready) {
				if (dpb_init(&d, sps->mb_width * 16, sps->mb_height * 16, sps->num_ref_frames, 0, alloc128) != 0)
					return 1;
				dbk = calloc((size_t)(sps->mb_width * sps->mb_height), sizeof(recon_dbk));
				crop_x = sps->crop_left * 2;
				crop_y = sps->crop_top * 2;
				cw = sps->mb_width * 16 - 2 * (sps->crop_left + sps->crop_right);
				chh = sps->mb_height * 16 - 2 * (sps->crop_top + sps->crop_bottom);
				fsize = (size_t)cw * chh * 3 / 2;
				ffbuf = malloc(fsize);
				dpb_ready = 1;
			}
			if (sh.nal_unit_type == 5)
				idr_seq++;
			/* the parser */
			memset(&prm, 0, sizeof(prm));
			prm.slice_type = sh.slice_type;
			prm.slice_qp = sh.slice_qp;
			prm.cabac_init_idc = sh.cabac_init_idc;
			prm.num_ref_idx_l0 = sh.num_ref_idx_l0;
			prm.num_ref_idx_l1 = sh.num_ref_idx_l1;
			prm.transform_8x8_mode = pps->transform_8x8_mode;
			prm.direct_8x8_inference = sps->direct_8x8_inference;
			prm.mb_width = sps->mb_width;
			prm.mb_height = sps->mb_height;
			prm.data_bytes = (int32_t)(n - sh.data_byte);
			prm.stop_bit = (int32_t)h264_stop_bit(rbsp + sh.data_byte, n - sh.data_byte);
			col.n = 0;
			out.wp = col.buf;
			out.end = col.buf + (sizeof(col.buf) / sizeof(col.buf[0]));
			out.flush = collect_flush;
			out.user = &col;
			if (cabac_parse_slice_fast(&prm, rbsp + sh.data_byte, &out, &st) != 0 || !st.end_ok) {
				fprintf(stderr, "picture %d: parse error %d\n", npics, st.error);
				return 1;
			}
			/* the picture */
			memset(&rp, 0, sizeof(rp));
			slot = dpb_begin(&d, sps, pps, &sh, &rp);
			if (slot < 0) {
				fprintf(stderr, "picture %d: no DPB slot / reference list\n", npics);
				return 1;
			}
			pic = &d.s[slot].pic;
			rp.slice_type = sh.slice_type;
			rp.mb_w = sps->mb_width;
			rp.mb_h = sps->mb_height;
			rp.direct_spatial = sh.direct_spatial_mv_pred;
			rp.direct_8x8_inference = sps->direct_8x8_inference;
			rp.transform_8x8_mode = pps->transform_8x8_mode;
			rp.cqp_offset[0] = pps->chroma_qp_index_offset;
			rp.cqp_offset[1] = pps->second_chroma_qp_index_offset;
			rp.disable_deblock = sh.disable_deblocking;
			rp.alpha_offset = sh.alpha_offset;
			rp.beta_offset = sh.beta_offset;
			if (sh.slice_type == SLICE_P && pps->weighted_pred)
				rp.wp_mode = 1;
			else if (sh.slice_type == SLICE_B && pps->weighted_bipred_idc == 1)
				rp.wp_mode = 1;
			else if (sh.slice_type == SLICE_B && pps->weighted_bipred_idc == 2)
				rp.wp_mode = 2;
			if (rp.wp_mode == 1) {
				int l, r;

				rp.luma_log2 = sh.luma_log2_denom;
				rp.chroma_log2 = sh.chroma_log2_denom;
				for (l = 0; l < 2; l++)
					for (r = 0; r < RECON_MAX_REFS; r++) {
						rp.lw[l][r] = sh.luma_weight[l][r];
						rp.lo[l][r] = sh.luma_offset[l][r];
						rp.cw[l][r][0] = sh.chroma_weight[l][r][0];
						rp.cw[l][r][1] = sh.chroma_weight[l][r][1];
						rp.co[l][r][0] = sh.chroma_offset[l][r][0];
						rp.co[l][r][1] = sh.chroma_offset[l][r][1];
					}
			}
			rc = recon_picture(&rp, col.all, col.n, pic, dbk, !nodeblock, timing ? times : NULL);
			if (rc != 0) {
				fprintf(stderr, "picture %d (poc %d, %c): reconstruction error %d\n", npics, pic->poc,
				        "PBI"[sh.slice_type % 3], rc);
				return 1;
			}
			recon_extend_borders(pic, d.width, d.height);
			dpb_end(&d, sps, &sh);
			/* the cropped copy for the output order */
			{
				outpic *o = &q[nq++];
				uint8_t *dst;
				int y;

				o->idr_seq = idr_seq;
				o->poc = pic->poc;
				o->index = npics;
				o->type = sh.slice_type;
				o->yuv = malloc(fsize);
				dst = o->yuv;
				for (y = 0; y < chh; y++, dst += cw)
					memcpy(dst, pic->y + (crop_y + y) * pic->stride_y + crop_x, (size_t)cw);
				for (y = 0; y < chh / 2; y++, dst += cw / 2)
					memcpy(dst, pic->u + (crop_y / 2 + y) * pic->stride_c + crop_x / 2, (size_t)cw / 2);
				for (y = 0; y < chh / 2; y++, dst += cw / 2)
					memcpy(dst, pic->v + (crop_y / 2 + y) * pic->stride_c + crop_x / 2, (size_t)cw / 2);
				if (rf)
					fprintf(rf, "%d %d %08x\n", npics, sh.slice_type, fnv(0x811C9DC5u, o->yuv, fsize));
				if (df)
					fprintf(df, "%d %d %08x\n", npics, sh.slice_type % 3,
					        pichash_picture(pic->y + crop_y * pic->stride_y + crop_x, pic->stride_y,
					                        pic->u + (crop_y / 2) * pic->stride_c + crop_x / 2,
					                        pic->v + (crop_y / 2) * pic->stride_c + crop_x / 2, pic->stride_c, cw, chh));
			}
			dpb_release(&d, slot);
			npics++;
			/* output: the smallest (idr period, POC) once enough pictures wait */
			while (nq > 6 || (nq > 0 && (npics >= max_pics))) {
				int best = 0;

				for (k = 1; k < nq; k++)
					if (q[k].idr_seq < q[best].idr_seq || (q[k].idr_seq == q[best].idr_seq && q[k].poc < q[best].poc))
						best = k;
				if (ff && fread(ffbuf, 1, fsize, ff) == fsize) {
					compared++;
					if (memcmp(ffbuf, q[best].yuv, fsize) != 0) {
						int mbs = 0, first_x = -1, first_y = -1, x, y;

						for (y = 0; y < chh; y++)
							for (x = 0; x < cw; x++)
								if (ffbuf[y * cw + x] != q[best].yuv[y * cw + x] && first_x < 0) {
									first_x = x;
									first_y = y;
								}
						for (y = 0; y < chh; y += 16)
							for (x = 0; x < cw; x += 16) {
								int yy, xx, diff = 0;

								for (yy = y; yy < y + 16 && yy < chh && !diff; yy++)
									for (xx = x; xx < x + 16; xx++)
										if (ffbuf[yy * cw + xx] != q[best].yuv[yy * cw + xx]) {
											diff = 1;
											break;
										}
								mbs += diff;
							}
						if (bad_pics == 0 && first_x >= 0 && q[best].index == npics - 1) {
							int mbx = first_x / 16, mby = first_y / 16, addr = mby * (cw / 16 + (cw % 16 ? 1 : 0)) + mbx;
							size_t at = 0;
							int yy, xx;

							while (at < col.n && col.all[at] != addr)
								at += (size_t)(uint16_t)col.all[at + MBH_LEN];
							if (at < col.n) {
								const int16_t *hh = col.all + at;

								printf("  MB %d,%d: type %d cbp 0x%x qp %d flags %d cpred %d ipred %04x %04x %04x %04x cbf %04x/%03x\n",
								       mbx, mby, hh[MBH_TYPE], hh[MBH_CBP], hh[MBH_QP], hh[MBH_FLAGS], hh[MBH_CPRED],
								       (uint16_t)hh[MBH_IPRED0], (uint16_t)hh[MBH_IPRED0 + 1], (uint16_t)hh[MBH_IPRED0 + 2],
								       (uint16_t)hh[MBH_IPRED0 + 3], (uint16_t)hh[MBH_CBF_LUMA], (uint16_t)hh[MBH_CBF_CHROMA]);
							}
							for (yy = mby * 16 - 1; yy < mby * 16 + 16; yy++) {
								printf("   %4d ffmpeg:", yy);
								for (xx = mbx * 16 - 1; xx < mbx * 16 + 16; xx++)
									printf(" %3d", yy >= 0 && xx >= 0 ? ffbuf[yy * cw + xx] : -1);
								printf("\n          ours:");
								for (xx = mbx * 16 - 1; xx < mbx * 16 + 16; xx++)
									printf(" %3d", yy >= 0 && xx >= 0 ? q[best].yuv[yy * cw + xx] : -1);
								printf("\n");
							}
						}
						if (bad_pics < 10)
							printf("  picture %d (decode %d, poc %d, %c) differs: %d luma MBs, first luma diff at %d,%d (MB %d,%d)%s\n",
							       compared - 1, q[best].index, q[best].poc, "PBI"[q[best].type % 3], mbs, first_x, first_y,
							       first_x >= 0 ? first_x / 16 : -1, first_y >= 0 ? first_y / 16 : -1,
							       first_x < 0 ? " (chroma only)" : "");
						bad_pics++;
					} else if (!quiet && compared <= 3) {
						printf("  picture %d (poc %d, %c) equal\n", compared - 1, q[best].poc, "PBI"[q[best].type % 3]);
					}
				}
				free(q[best].yuv);
				q[best] = q[--nq];
			}
		}
	}
	while (nq > 0) {                    /* the rest */
		int best = 0, k;

		for (k = 1; k < nq; k++)
			if (q[k].idr_seq < q[best].idr_seq || (q[k].idr_seq == q[best].idr_seq && q[k].poc < q[best].poc))
				best = k;
		if (ff && fread(ffbuf, 1, fsize, ff) == fsize) {
			compared++;
			if (memcmp(ffbuf, q[best].yuv, fsize) != 0) {
				if (bad_pics < 10)
					printf("  picture %d (decode %d, poc %d) differs\n", compared - 1, q[best].index, q[best].poc);
				bad_pics++;
			}
		}
		free(q[best].yuv);
		q[best] = q[--nq];
	}
	if (ff)
		pclose(ff);
	if (rf)
		fclose(rf);
	if (df)
		fclose(df);
	printf("%s: %d pictures decoded, %d compared with ffmpeg%s, %d differ\n", path, npics, compared,
	       nodeblock ? " (no deblocking on both sides)" : "", bad_pics);
	if (timing && npics) {
		static const char *names[RT_PARTS] = { "mv", "mc", "dmawait", "intra", "resid", "store", "bs", "deblock", "border", "other",
                                            "refwait", "rowdma", "a_walk", "a_motion", "a_plan", "a_fetch" };
		double tot = 0;

		printf("  Mac per picture:");
		for (i = 0; i <= RT_A_FETCH; i++) {
			printf(" %s %.2f ms", names[i], times[i] / 1e6 / npics);
			if (i < RT_A_WALK)              /* the a_* parts lie inside mv */
				tot += times[i];
		}
		printf(", total %.2f ms\n", tot / 1e6 / npics);
	}
	return bad_pics ? 1 : 0;
}
