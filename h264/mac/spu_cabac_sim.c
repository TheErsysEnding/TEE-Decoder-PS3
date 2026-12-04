/* spu_cabac_sim - the CABAC SPU program (ps3/spu_cabac/source/main.c) built for the Mac with stand-in headers
   (mac/spu_stub_cabac: SPU intrinsics with big-endian quadword semantics, DMA as memcpy with the MFC's
   alignment rules checked). Every slice of a stream goes through the SPU's run_job() - the DMA ring, the output
   double buffer, the intrinsics engine - and each picture is compared with the reference lines of TEE CABAC SPU
   Test's cabac_tool -r (streams_ref/cabac/<name>.ref: macroblocks, consumed bits, output values, output hash).
   Built twice: spu_cabac_sim (the tuned parser, common/cabac_slice.c) and spu_cabac_sim_v0 (-DCABAC_V0: the
   frozen parser in ps3/spu_cabac/v0). Its time is the Mac's, not the SPU's.

   spu_cabac_sim stream.264 stream.ref */
#define main spu_program_main
#include "../ps3/spu_cabac/source/main.c"
#undef main

#include "../common/h264_hdr.h"

#include <stdio.h>
#include <stdlib.h>
#include <time.h>

uint32_t stub_decrementer;
uint64_t stub_dma_bytes_in, stub_dma_bytes_out;

static h264_sps sps_tab[32];
static h264_pps pps_tab[256];

#define OUT_RING (8u << 20)

int main(int argc, char **argv)
{
	FILE *f, *rf;
	uint8_t *data, *rbsp, *slice;
	int16_t *outmem;
	size_t size, pos = 0, nal_len;
	const uint8_t *nal;
	int pic = 0, bad = 0;
	char line[256];
	struct timespec t0, t1;
	double secs = 0;

	if (argc < 3) {
		fprintf(stderr, "usage: spu_cabac_sim stream.264 stream.ref\n");
		return 2;
	}
	f = fopen(argv[1], "rb");
	rf = fopen(argv[2], "r");
	if (!f || !rf) {
		perror("open");
		return 1;
	}
	fseek(f, 0, SEEK_END);
	size = (size_t)ftell(f);
	fseek(f, 0, SEEK_SET);
	data = malloc(size + 64);
	rbsp = malloc(size + 64);
	slice = aligned_alloc(128, (size + 4096) & ~(size_t)127);
	outmem = aligned_alloc(128, OUT_RING);
	if (!data || !rbsp || !slice || !outmem || fread(data, 1, size, f) != size)
		return 1;
	fclose(f);
	while ((nal = h264_next_nal(data, size, &pos, &nal_len)) != NULL) {
		int type = nal[0] & 31;
		size_t n;

		if (nal_len < 2)
			continue;
		n = h264_unescape(nal, nal_len, rbsp);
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
			const h264_pps *pps;
			const h264_sps *sps;
			uint32_t len, padded, h = 0x811C9DC5u;
			unsigned ri, rt, rmbs, rdec, rbyp, rterm, rcons, rvals, rhash;

			if (h264_parse_slice_hdr(rbsp, n, sps_tab, pps_tab, &sh) != 0)
				return 1;
			pps = &pps_tab[sh.pps_id];
			sps = &sps_tab[pps->sps_id];
			len = (uint32_t)(n - sh.data_byte);
			padded = (len + 64 + 15) & ~15u;
			memcpy(slice, rbsp + sh.data_byte, len);
			memset(slice + len, 0, padded - len);
			memset(&job, 0, sizeof(job));
			job.seq = (uint32_t)pic;
			job.data_ea = (uint64_t)(uintptr_t)slice;
			job.data_size = padded;
			job.out_ea = (uint64_t)(uintptr_t)outmem;
			job.out_cap = OUT_RING;
			job.out_off = 0;
			job.out_ring = OUT_RING;
			job.prm.slice_type = sh.slice_type;
			job.prm.slice_qp = sh.slice_qp;
			job.prm.cabac_init_idc = sh.cabac_init_idc;
			job.prm.num_ref_idx_l0 = sh.num_ref_idx_l0;
			job.prm.num_ref_idx_l1 = sh.num_ref_idx_l1;
			job.prm.transform_8x8_mode = pps->transform_8x8_mode;
			job.prm.direct_8x8_inference = sps->direct_8x8_inference;
			job.prm.mb_width = sps->mb_width;
			job.prm.mb_height = sps->mb_height;
			job.prm.first_mb = sh.first_mb;
			job.prm.data_bytes = (int32_t)len;
			job.prm.stop_bit = (int32_t)h264_stop_bit(slice, len);
			clock_gettime(CLOCK_MONOTONIC, &t0);
			run_job();
			clock_gettime(CLOCK_MONOTONIC, &t1);
			secs += (double)(t1.tv_sec - t0.tv_sec) + (double)(t1.tv_nsec - t0.tv_nsec) / 1e9;
			/* int16 values in the host's order, as cabac_tool hashed them */
			for (uint32_t v = 0; v < result.out_bytes / 2; v++)
				h = (h ^ (uint16_t)outmem[v]) * 0x01000193u;
			do {
				if (!fgets(line, sizeof(line), rf)) {
					fprintf(stderr, "reference ended at picture %d\n", pic);
					return 1;
				}
			} while (line[0] == '#');
			if (sscanf(line, "%u %u %u %u %u %u %u %u %x", &ri, &rt, &rmbs, &rdec, &rbyp, &rterm, &rcons, &rvals, &rhash) != 9)
				return 1;
			if (ri != (unsigned)pic || result.status != RES_OK || result.st.error || !result.st.end_ok ||
			    result.st.mbs != rmbs || result.st.consumed_bits != rcons || result.st.out_values != rvals || h != rhash) {
				bad++;
				if (bad <= 5)
					printf("picture %d differs: status %u err %d end %d mbs %u/%u consumed %u/%u values %u/%u hash %08x/%08x\n",
					       pic, result.status, result.st.error, result.st.end_ok, result.st.mbs, rmbs,
					       result.st.consumed_bits, rcons, result.st.out_values, rvals, h, rhash);
			}
			pic++;
		}
	}
	printf("%s: %d pictures through the SPU program (simulated%s), %d differ from the reference; %.3f ms per picture on this Mac\n",
	       argv[1], pic,
#ifdef CABAC_V0
	       ", frozen parser",
#else
	       ", tuned parser",
#endif
	       bad, pic ? secs * 1000.0 / pic : 0.0);
	return bad ? 1 : 0;
}
