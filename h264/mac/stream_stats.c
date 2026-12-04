/* stream_stats - per-picture sizes of an H.264 Annex B stream as the TEE Decoder sees them: slice data
   (RBSP bytes after emulation prevention removal) and the CABAC parser's record output. Used to size
   the decoder's RBSP and record rings.

   stream_stats stream.264 [window]     window: pictures for the "largest sum over N consecutive" line */
#include "../common/cabac_slice.h"
#include "../common/h264_hdr.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static h264_sps sps_tab[32];
static h264_pps pps_tab[256];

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

int main(int argc, char **argv)
{
	FILE *f;
	uint8_t *data, *rbsp;
	size_t size, pos = 0, nal_len;
	const uint8_t *nal;
	static collect col;
	int npics = 0, window = argc > 2 ? atoi(argv[2]) : 24, i, n_type[3] = { 0 };
	size_t *recb = NULL, *slb = NULL, cap = 0, max_rec[3] = { 0 }, max_sl[3] = { 0 };
	double sum_rec[3] = { 0 }, sum_sl[3] = { 0 };
	int *types = NULL;

	if (argc < 2) {
		fprintf(stderr, "usage: stream_stats stream.264 [window]\n");
		return 2;
	}
	f = fopen(argv[1], "rb");
	if (!f) {
		perror(argv[1]);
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
	while ((nal = h264_next_nal(data, size, &pos, &nal_len)) != NULL) {
		int type = nal[0] & 31;
		size_t n;

		if (nal_len < 2)
			continue;
		n = h264_unescape(nal, nal_len, rbsp);
		memset(rbsp + n, 0, 64);
		if (type == 7) {
			h264_sps s;

			if (h264_parse_sps(rbsp, n, &s) == 0 && s.sps_id < 32) {
				sps_tab[s.sps_id] = s;
				printf("SPS: %dx%d MBs, crop %d %d %d %d, num_ref_frames %d, poc_type %d, max_num_reorder_frames %d, max_dec_frame_buffering %d, mv length %d/%d, fps %u/%u\n",
				       s.mb_width, s.mb_height, s.crop_left, s.crop_right, s.crop_top, s.crop_bottom, s.num_ref_frames,
				       s.poc_type, s.max_num_reorder_frames, s.max_dec_frame_buffering, s.log2_max_mv_length_h,
				       s.log2_max_mv_length_v, s.time_scale, 2 * s.num_units_in_tick);
			}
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
			int t;

			if (h264_parse_slice_hdr(rbsp, n, sps_tab, pps_tab, &sh) != 0 || sh.first_mb != 0) {
				fprintf(stderr, "picture %d: slice header not usable\n", npics);
				return 1;
			}
			pps = &pps_tab[sh.pps_id];
			sps = &sps_tab[pps->sps_id];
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
			if ((size_t)npics >= cap) {
				cap = cap ? cap * 2 : 1024;
				recb = realloc(recb, cap * sizeof(*recb));
				slb = realloc(slb, cap * sizeof(*slb));
				types = realloc(types, cap * sizeof(*types));
			}
			t = sh.slice_type % 3;
			recb[npics] = col.n * 2;
			slb[npics] = n - sh.data_byte;
			types[npics] = t;
			n_type[t]++;
			sum_rec[t] += (double)recb[npics];
			sum_sl[t] += (double)slb[npics];
			if (recb[npics] > max_rec[t])
				max_rec[t] = recb[npics];
			if (slb[npics] > max_sl[t])
				max_sl[t] = slb[npics];
			npics++;
		}
	}
	printf("%d pictures\n", npics);
	for (i = 0; i < 3; i++)
		if (n_type[i])
			printf("%c: %5d pictures, slice data mean %7.0f max %7zu bytes, records mean %8.0f max %8zu bytes\n", "PBI"[i],
			       n_type[i], sum_sl[i] / n_type[i], max_sl[i], sum_rec[i] / n_type[i], max_rec[i]);
	{
		size_t best = 0, bests = 0, s = 0, ss = 0;
		int at = 0, ats = 0;

		for (i = 0; i < npics; i++) {
			s += recb[i];
			ss += slb[i];
			if (i >= window) {
				s -= recb[i - window];
				ss -= slb[i - window];
			}
			if (s > best) {
				best = s;
				at = i;
			}
			if (ss > bests) {
				bests = ss;
				ats = i;
			}
		}
		printf("largest records over %d consecutive pictures: %zu bytes (ending at picture %d); slice data: %zu bytes (ending at %d)\n",
		       window, best, at, bests, ats);
	}
	return 0;
}
