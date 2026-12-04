/* TEE Decoder: the CABAC benchmark - see bench.h. The PPU parses the stream's NAL units and slice headers
   (as TEE CABAC SPU Test's spu_sim did), unescapes each picture's slice data once, and hands the same job to
   the three variant SPEs; each writes its records into a ring of its own. The outputs are compared byte by
   byte; v0's is also hashed against the .cref lines. Times are each SPE's own decrementer ticks for the
   job, so running the three side by side does not mix them up. */
#include "bench.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cabac_job.h"
#include "h264_hdr.h"
#include "log.h"
#include "plat.h"

#define NVAR      3
#define SLICE_MAX (2u << 20)        /* unescaped slice data of one picture, padded */
#define OUT_RING  (8u << 20)        /* records of one picture: at most about 4 MB at 20 Mbit/s */

static const char *var_name[NVAR] = { "v0", "tuned", "profile" };

/* one line of a .cref: index type mbs dec byp term consumed values hash */
static int ref_next(FILE *f, unsigned *mbs, unsigned *cons, unsigned *vals, unsigned *hash)
{
	char line[256];
	unsigned i, t, d, b, tr;

	while (fgets(line, sizeof(line), f)) {
		if (line[0] == '#')
			continue;
		return sscanf(line, "%u %u %u %u %u %u %u %u %x", &i, &t, mbs, &d, &b, &tr, cons, vals, hash) == 9 ? 0 : -1;
	}
	return -1;
}

int bench_run(const uint8_t *stream, size_t size, const char *cref, int max_pictures, volatile int *cancel, bench_result *res)
{
	static h264_sps sps_tab[32];
	static h264_pps pps_tab[256];
	uint8_t *rbsp = malloc(SLICE_MAX + 64), *slice = plat_alloc(SLICE_MAX + 4096, 128);
	cabac_job *jobs = plat_alloc(sizeof(cabac_job) * NVAR, 128);
	cabac_result *results = plat_alloc(sizeof(cabac_result) * NVAR, 128);
	uint8_t *out[NVAR] = { NULL, NULL, NULL };
	FILE *rf = cref ? fopen(cref, "r") : NULL;
	double tick_ms = 1000.0 / 79.8e6;              /* the SPU decrementer: the timebase */
	size_t pos = 0, nal_len;
	const uint8_t *nal;
	uint64_t t_start = plat_ticks();
	int k, rc = 0;

	memset(res, 0, sizeof(*res));
	for (k = 0; k < NVAR; k++)
		out[k] = plat_alloc(OUT_RING, 128);
	if (!rbsp || !slice || !jobs || !results || !out[0] || !out[1] || !out[2]) {
		log_line("bench: no memory");
		rc = -1;
		goto done;
	}
	if (cref && !rf)
		log_line("bench: no reference %s, the outputs are only compared with each other", cref);
	tick_ms = 1000.0 / (plat_tick_mhz() * 1e6);
	if (plat_bench_start(NVAR) != 0) {
		log_line("bench: the SPEs did not start");
		rc = -1;
		goto done;
	}
	while ((nal = h264_next_nal(stream, size, &pos, &nal_len)) != NULL && !*cancel) {
		int type = nal[0] & 31, got = 0, t;
		size_t n;
		h264_slice_hdr sh;
		const h264_pps *pps;
		const h264_sps *sps;
		uint32_t len, padded;

		if (nal_len < 2 || nal_len > SLICE_MAX)
			continue;
		n = h264_unescape(nal, nal_len, rbsp);
		if (type == 7) {
			h264_sps sp;

			if (h264_parse_sps(rbsp, n, &sp) == 0 && sp.sps_id < 32)
				sps_tab[sp.sps_id] = sp;
			continue;
		}
		if (type == 8) {
			h264_pps pp;

			if (h264_parse_pps(rbsp, n, sps_tab, &pp) == 0)
				pps_tab[pp.pps_id] = pp;
			continue;
		}
		if (type != 1 && type != 5)
			continue;
		if (max_pictures > 0 && res->pictures >= max_pictures)
			break;
		if (h264_parse_slice_hdr(rbsp, n, sps_tab, pps_tab, &sh) != 0) {
			log_line("bench: picture %d: slice header not usable", res->pictures);
			rc = -1;
			break;
		}
		pps = &pps_tab[sh.pps_id];
		sps = &sps_tab[pps->sps_id];
		len = (uint32_t)(n - sh.data_byte);
		padded = (len + 64 + 15) & ~15u;
		memcpy(slice, rbsp + sh.data_byte, len);
		memset(slice + len, 0, padded - len);
		for (k = 0; k < NVAR; k++) {
			cabac_job *j = &jobs[k];

			memset(j, 0, sizeof(*j));
			j->seq = (uint32_t)res->pictures;
			j->data_ea = plat_ea(slice);
			j->data_size = padded;
			j->out_ea = plat_ea(out[k]);
			j->out_cap = OUT_RING;
			j->out_off = 0;
			j->out_ring = OUT_RING;
			j->result_ea = plat_ea(&results[k]);
			j->prm.slice_type = sh.slice_type;
			j->prm.slice_qp = sh.slice_qp;
			j->prm.cabac_init_idc = sh.cabac_init_idc;
			j->prm.num_ref_idx_l0 = sh.num_ref_idx_l0;
			j->prm.num_ref_idx_l1 = sh.num_ref_idx_l1;
			j->prm.transform_8x8_mode = pps->transform_8x8_mode;
			j->prm.direct_8x8_inference = sps->direct_8x8_inference;
			j->prm.mb_width = sps->mb_width;
			j->prm.mb_height = sps->mb_height;
			j->prm.first_mb = sh.first_mb;
			j->prm.data_bytes = (int32_t)len;
			j->prm.stop_bit = (int32_t)h264_stop_bit(slice, len);
		}
		plat_sync();
		for (k = 0; k < NVAR; k++)
			if (plat_spe_send(k, plat_ea(&jobs[k])) != 0) {
				log_line("bench: the mailbox of SPE %d refused a job", k);
				rc = -1;
				goto stop;
			}
		while (got < NVAR) {
			int spe;
			uint32_t word, value;
			int w = plat_wait(5000000, &spe, &word, &value);

			if (w == 1)
				got++;
			else if (w <= 0) {
				log_line("bench: picture %d: an SPE did not answer in 5 s", res->pictures);
				rc = -1;
				goto stop;
			}
		}
		t = sh.slice_type == SLICE_I ? 2 : sh.slice_type == SLICE_B ? 1 : 0;
		res->ntype[t]++;
		for (k = 0; k < NVAR; k++) {
			const cabac_result *r = &results[k];
			double ms = r->ticks_total * tick_ms;

			if (r->status != RES_OK || r->st.error || !r->st.end_ok) {
				if (res->failed++ < 5)
					log_line("bench: picture %d, %s: status %u error %d end %d", res->pictures, var_name[k], (unsigned)r->status,
					         (int)r->st.error, (int)r->st.end_ok);
			}
			res->ms[k] += ms;
			res->ms_type[k][t] += ms;
			if (ms > res->ms_max[k][t])
				res->ms_max[k][t] = ms;
		}
		for (k = 0; k < 6; k++)
			res->prof_ms[k] += results[2].st.class_bins[k] * tick_ms;
		for (k = 1; k < NVAR; k++)
			if (results[k].out_bytes != results[0].out_bytes || results[k].st.mbs != results[0].st.mbs ||
			    results[k].st.consumed_bits != results[0].st.consumed_bits ||
			    memcmp(out[k], out[0], results[0].out_bytes) != 0) {
				if (res->differ++ < 5)
					log_line("bench: picture %d: %s differs from v0 (%u / %u bytes, %u / %u bits)", res->pictures, var_name[k],
					         (unsigned)results[k].out_bytes, (unsigned)results[0].out_bytes, (unsigned)results[k].st.consumed_bits,
					         (unsigned)results[0].st.consumed_bits);
				break;
			}
		if (rf) {
			unsigned mbs, cons, vals, hash;
			uint32_t h = 0x811C9DC5u;
			const int16_t *v = (const int16_t *)out[0];
			uint32_t i, nv = results[0].out_bytes / 2;

			for (i = 0; i < nv; i++)
				h = (h ^ (uint16_t)v[i]) * 0x01000193u;
			if (ref_next(rf, &mbs, &cons, &vals, &hash) != 0) {
				log_line("bench: the reference ended at picture %d", res->pictures);
				fclose(rf);
				rf = NULL;
			} else {
				res->ref_checked++;
				if (mbs != results[0].st.mbs || cons != results[0].st.consumed_bits || vals != nv || hash != h)
					if (res->ref_differ++ < 5)
						log_line("bench: picture %d: v0 differs from the Mac reference (hash %08x / %08x)", res->pictures,
						         (unsigned)h, hash);
			}
		}
		res->pictures++;
	}
stop:
	plat_spes_stop(rc != 0);
done:
	res->seconds = (double)(plat_ticks() - t_start) / (plat_tick_mhz() * 1e6);
	if (rf)
		fclose(rf);
	for (k = 0; k < NVAR; k++)
		plat_free(out[k]);
	plat_free(results);
	plat_free(jobs);
	plat_free(slice);
	free(rbsp);
	return rc;
}
