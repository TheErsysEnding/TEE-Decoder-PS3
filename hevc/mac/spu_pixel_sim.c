/* spu_pixel_sim - TEE HEVC: the SPU pixel program (hevc/ps3/spu_pixel, built for the Mac in
 * hevc/mac/spu_stub/px_program.c with stand-in SPU headers) against the Mac model, picture by picture.
 *
 *   spu_pixel_sim [-n max_pictures] [-md5 FILE] [-prog] [-bands N] [-dump DIR -dumpat N[,N..]] [-v] stream.hevc
 *   spu_pixel_sim -kernels [ROUNDS]
 *
 * The Mac model decodes the stream (hevc_dec with its entropy side) with the pixel hook (hevc_px.h): for every
 * decoded picture the hook first runs the Mac model's pixel side on the picture's records (hevc_recon_picture,
 * hevc_deblock, hevc_sao, the references being the decoder's pictures), then the SPU program's job code on the same
 * records (spe_take_job: the job made by hevc_pjob_prepare exactly as the PS3 app's stage-2 flow makes it; DMA in and
 * out by the stand-in MFC, which checks the MFC's rules, completes a DMA only at its tag wait and refuses DMA outside
 * the job's buffers) into the decoder's picture, whose planes were filled with garbage first; then every sample of the
 * two must be equal. The SPU program's picture is the one the decoder keeps (the reference of later pictures, the
 * output), so the first difference is the first picture that differs. -md5 writes one line per output picture as
 * hevcdec -md5 does (hevc/tools/check_spu_pixel.mjs compares them with the stream's references). -prog gives the job
 * progress lines (its own, the references': complete) and checks the picture's last one. -bands N splits every picture
 * into N bands of CTB rows (as many as it has rows at most), one job each, run in order (stage 3's paths: the band's
 * records copied 16-aligned as tee_hevc does, row0 / row1, the carry area that the job of the band above wrote; with
 * -prog every band its own progress line, checked complete for its rows after its job and then set to "all done" as
 * tee_hevc's thread does, and the band above's line as above_prog_ea; the picture's line the last band's). -dump writes the jobs of the
 * pictures N (decoding order) for the SPU emulator (hevc/tools/emu_pixel.mjs): DIR/job<N>.bin, .mem, .out (the job,
 * the main memory it reads and the samples it must write, relocated to 32-bit addresses, big-endian: see dump_job).
 *
 * The decoder also checks the encoder's decoded picture hash SEI on the SPU program's pictures.
 *
 * The last line: "SIMRESULT stream=<name> pictures=<n> equal=<n> first_bad=<decode# or -1> output=<n> hash_checked=<n>
 * hash_mismatch=<n> boxes=<n> box_bytes=<n> list_elems=<n> dma_in=<bytes> dma_out=<bytes> dmas=<n> ls_static=<bytes>
 * ticks=<n> status=<OK|ERROR> <text>"; exit 0 only when every picture is equal, no picture hash SEI differs and the
 * decoder ends without error. -kernels: the kernel test (px_program.c), last line
 * "KERNELS PASS <n>" or "KERNELS FAIL <n>". */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "hevc_bits.h"
#include "hevc_dec.h"
#include "hevc_dpb.h"
#include "hevc_ejob.h"
#include "hevc_filter.h"
#include "hevc_pjob.h"
#include "hevc_px.h"
#include "hevc_recon.h"
#include "md5.h"
#include "spu_stub/px_program.h"
#include "thp_plat.h"

static void *alloc128(size_t n)
{
	void *p = NULL;

	return posix_memalign(&p, 128, n ? n : 128) ? NULL : p;
}

static uint64_t host_ea(const void *p)
{
	return (uint64_t)(uintptr_t)p;
}

/* ---- the Mac model's pixel side, for the comparison --------------------------------------------------------- */
typedef struct {
	int w, h;
	hevc_avail avail;
	int avail_ok;
	hevc_filter_info fi;
	uint8_t *scratch_mem, *ref_mem;
	hevc_pic scratch, ref;
} mac_px;

static void pic_layout(hevc_pic *p, uint8_t *mem, int w, int h)
{
	const int sy = hevc_px_stride(w), sc = hevc_px_stride(w / 2);

	p->w = w;
	p->h = h;
	p->stride[0] = sy;
	p->stride[1] = p->stride[2] = sc;
	p->plane[0] = mem;
	p->plane[1] = mem + (size_t)sy * h;
	p->plane[2] = p->plane[1] + (size_t)sc * (h / 2);
}

static size_t pic_size(int w, int h)
{
	return (size_t)hevc_px_stride(w) * h + 2 * (size_t)hevc_px_stride(w / 2) * (h / 2);
}

static void mac_free(mac_px *m)
{
	if (m->avail_ok)
		hevc_avail_free(&m->avail);
	free(m->fi.bs_v);
	free(m->fi.bs_h);
	free(m->fi.qp4);
	free(m->fi.nofilt4);
	free(m->fi.ctb_slice);
	free(m->fi.sao);
	free(m->scratch_mem);
	free(m->ref_mem);
	memset(m, 0, sizeof(*m));
}

static int mac_setup(mac_px *m, const hevc_sps *sps, hevc_err *err)
{
	const size_t w4 = (size_t)sps->pic_w / 4, h4 = (size_t)sps->pic_h / 4, w8 = w4 / 2, h8 = h4 / 2;
	int r;

	if (m->w == sps->pic_w && m->h == sps->pic_h && m->avail.log2_ctb == sps->log2_ctb &&
	    m->avail.log2_min_tb == sps->log2_min_tb)
		return 0;
	mac_free(m);
	if ((r = hevc_avail_init(&m->avail, sps, err)))
		return r;
	m->avail_ok = 1;
	m->fi.w4 = (int)w4;
	m->fi.h4 = (int)h4;
	m->fi.w8 = (int)w8;
	m->fi.h8 = (int)h8;
	m->fi.bs_v = calloc(h4 * w8, 1);
	m->fi.bs_h = calloc(h8 * w4, 1);
	m->fi.qp4 = calloc(w4 * h4, 1);
	m->fi.nofilt4 = calloc(w4 * h4, 1);
	m->fi.ctb_slice = calloc((size_t)sps->pic_size_ctb, sizeof(int16_t));
	m->fi.sao = calloc((size_t)sps->pic_size_ctb, sizeof(hevc_sao_ctb));
	m->scratch_mem = alloc128(pic_size(sps->pic_w, sps->pic_h));
	m->ref_mem = alloc128(pic_size(sps->pic_w, sps->pic_h));
	if (!m->fi.bs_v || !m->fi.bs_h || !m->fi.qp4 || !m->fi.nofilt4 || !m->fi.ctb_slice || !m->fi.sao ||
	    !m->scratch_mem || !m->ref_mem)
		return hevc_fail(err, HEVC_E_MEMORY, "Mac pixel side for %dx%d", sps->pic_w, sps->pic_h);
	pic_layout(&m->scratch, m->scratch_mem, sps->pic_w, sps->pic_h);
	pic_layout(&m->ref, m->ref_mem, sps->pic_w, sps->pic_h);
	m->w = sps->pic_w;
	m->h = sps->pic_h;
	return 0;
}

/* the Mac model's pixel side of the job into m->ref (as hevc_dec.c's pic_finish) */
static int mac_pixels(mac_px *m, const hevc_pixel_job *pj, hevc_err *err)
{
	hevc_recon_ctx rc;
	int r, sao = 0;

	if ((r = mac_setup(m, pj->sps, err)))
		return r;
	rc.sps = pj->sps;
	rc.pps = pj->pps;
	rc.avail = &m->avail;
	rc.slices = pj->slices;
	rc.nslices = pj->nslices;
	rc.dpb = pj->dpb;
	rc.cur = &m->scratch;
	rc.fi = &m->fi;
	if ((r = hevc_recon_picture(&rc, pj->rec, pj->rec_size, err)))
		return r;
	hevc_deblock(&m->scratch, &m->fi, pj->sps, pj->pps, pj->slices);
	for (int i = 0; i < pj->nslices; i++)
		sao |= pj->slices[i].sao_luma | pj->slices[i].sao_chroma;
	if (pj->sps->sao && sao)
		hevc_sao(&m->ref, &m->scratch, &m->fi, pj->sps, pj->pps, pj->slices, &m->avail);
	else
		memcpy(m->ref_mem, m->scratch_mem, pic_size(m->w, m->h));
	return 0;
}

/* ---- the SPU program's side ------------------------------------------------------------------------------------- */
typedef struct {
	hevc_pjob *job;
	hevc_pres *res;
	hevc_pslice *slices;
	hevc_pinter *inter;
	hevc_scaling *scaling;
	uint8_t *carry;
	size_t carry_cap;
	hevc_pprog *prog, *refprog;              /* -prog: this picture's line, the references' (complete) */
	uint8_t *rec;                            /* (the records as the SPE reads them: rec_dma bytes) */
	uint32_t seq;
	mac_px mac;
	int use_prog, verbose;
	int bands;                               /* -bands: CTB-row bands a picture (0 / 1: one job) */
	uint8_t *brec;                           /* a band's records, 16-aligned (as tee_hevc lays them out) */
	size_t brec_cap;
	hevc_pprog *bprog;                       /* -bands with -prog: the bands' progress lines */
	int bprog_n;
	/* statistics */
	uint32_t pictures, equal;
	long first_bad;
	char why[300];
	uint64_t boxes, box_bytes, list_elems, ticks;
	/* -dump */
	const char *dump_dir;
	long dump_at[16];
	int ndump, dump_pending;
	uint32_t dump_cur[3];
} sim_ctx;

static int plane_rows(int c, int h)
{
	return c ? h / 2 : h;
}

static void dump_job(sim_ctx *x, const hevc_pixel_job *pj, uint32_t decode_index);
static void dump_out(sim_ctx *x, const hevc_pixel_job *pj, uint32_t decode_index);

/* -bands: the byte offset of every CTB row's first CTU record (rowoff[r], r = 0 .. h_ctb; rowoff[h_ctb] the records'
   end), the records walked as hevc_rec.h describes them; 0, or -1 when they do not walk to their end */
static int rec_rows(const uint8_t *rec, size_t size, int log2_ctb, int w_ctb, int h_ctb, uint32_t *rowoff)
{
	hevc_recr r;
	const size_t bs = hevc_rec_bs_bytes(log2_ctb);

	hevc_recr_init(&r, rec, size);
	for (int ctb = 0; ctb < w_ctb * h_ctb; ctb++) {
		unsigned n_cu;

		if (ctb % w_ctb == 0)
			rowoff[ctb / w_ctb] = (uint32_t)r.pos;
		if (hevc_recr_u8(&r) != HEVC_REC_CTU || (hevc_recr_u8(&r), (int)hevc_recr_u16(&r) != ctb))
			return -1;
		n_cu = hevc_recr_u8(&r);
		r.pos += HEVC_REC_CTU_HDR - 5;
		for (unsigned c = 0; c < n_cu; c++) {
			const unsigned b0 = hevc_recr_u8(&r), b1 = hevc_recr_u8(&r);
			const unsigned pred = b0 >> 6, part = (b0 >> 3) & 7, pcm = (b0 >> 1) & 1;
			const size_t cb = (size_t)1 << ((b1 & 3) + 3);

			hevc_recr_u8(&r);                    /* (QpY) */
			if (pred == HEVC_PRED_INTRA) {
				if (pcm) {
					r.pos += cb * cb * 3 / 2;
					continue;
				}
				r.pos += (part == HEVC_PART_NxN ? 4 : 1) + 1;
			} else {
				const int npu = part == HEVC_PART_2Nx2N ? 1 : part == HEVC_PART_NxN ? 4 : 2;

				for (int u = 0; u < npu; u++) {
					const unsigned dir = hevc_recr_u8(&r);

					hevc_recr_u8(&r);
					r.pos += ((dir & 1) ? 4 : 0) + ((dir & 2) ? 4 : 0);
				}
			}
			if (b0 & 1) {
				const unsigned n_tu = hevc_recr_u16(&r);

				for (unsigned t = 0; t < n_tu; t++) {
					unsigned fl;

					hevc_recr_u8(&r);
					fl = hevc_recr_u8(&r);
					for (int k = 0; k < 3; k++)
						if ((fl >> (5 - k)) & 1) {
							const unsigned nsb = hevc_recr_u8(&r);

							for (unsigned b = 0; b < nsb; b++) {
								hevc_recr_u8(&r);
								r.pos += 2 * (size_t)__builtin_popcount(hevc_recr_u16(&r));
							}
						}
				}
			}
		}
		r.pos += bs;
		if (r.underflow || r.pos > size)
			return -1;
	}
	rowoff[h_ctb] = (uint32_t)r.pos;
	return r.pos == size ? 0 : -1;
}

static int px_hook(void *user, const hevc_pixel_job *pj, hevc_err *err)
{
	sim_ctx *x = user;
	const hevc_sps *sps = pj->sps;
	const uint32_t carry = HEVC_PCARRY_BYTES(sps->pic_w, sps->pic_w_ctb);
	hevc_pjob_mem m;
	uint32_t word, d1;
	int r, ok = 1;

	/* the Mac model first (its references are the decoder's pictures, which the SPU program made) */
	if ((r = mac_pixels(&x->mac, pj, err)))
		return r;
	if (carry > x->carry_cap) {
		free(x->carry);
		x->carry_cap = carry;
		x->carry = alloc128(carry);
		if (!x->carry)
			return hevc_fail(err, HEVC_E_MEMORY, "carry area");
		memset(x->carry, 0x5A, carry);      /* (garbage: the program must write before it reads) */
	}
	memset(&m, 0, sizeof(m));
	m.seq = ++x->seq;
	m.pic_seq = pj->decode_index;
	m.rec_ea = host_ea(pj->rec);
	m.slices = x->slices;
	m.inter = x->inter;
	m.slices_ea = host_ea(x->slices);
	m.inter_ea = host_ea(x->inter);
	m.scaling = x->scaling;
	m.scaling_ea = host_ea(x->scaling);
	m.carry_ea = host_ea(x->carry);
	m.result_ea = host_ea(x->res);
	m.cur_prog_ea = x->use_prog ? host_ea(x->prog) : 0;
	m.ea = host_ea;
	if ((r = hevc_pjob_prepare(x->job, pj, &m, err)) < 0)
		return r;
	if (x->use_prog) {
		for (int s = 0; s < HEVC_MAX_DPB; s++)
			if (x->job->ref[s].plane[0].ea)
				x->job->ref[s].prog_ea = host_ea(x->refprog);
		memset(x->prog, 0, sizeof(*x->prog));
	}
	/* the picture: garbage first (every sample must be written) */
	for (int c = 0; c < 3; c++)
		memset(pj->cur->plane[c], 0xA5, (size_t)pj->cur->stride[c] * plane_rows(c, pj->cur->h));
	if (x->ndump)
		dump_job(x, pj, pj->decode_index);
	/* the jobs: the whole picture, or -bands N bands of CTB rows (each with its records copied 16-aligned) */
	{
		const int nb = x->bands < 2 ? 1 : x->bands < sps->pic_h_ctb ? x->bands : sps->pic_h_ctb;
		const hevc_pjob whole = *x->job;
		uint32_t rowoff[HEVC_MAX_H / 16 + 1];

		if (nb > 1) {
			if (rec_rows(pj->rec, pj->rec_size, sps->log2_ctb, sps->pic_w_ctb, sps->pic_h_ctb, rowoff))
				return hevc_fail(err, HEVC_E_STATE, "picture %u: the records do not walk to their end (-bands)",
				                 pj->decode_index);
			if (pj->rec_size + 16 > x->brec_cap) {
				free(x->brec);
				x->brec_cap = pj->rec_size + 16;
				if (!(x->brec = alloc128(x->brec_cap)))
					return hevc_fail(err, HEVC_E_MEMORY, "band records");
			}
			if (x->use_prog && nb > x->bprog_n) {
				free(x->bprog);
				x->bprog_n = nb;
				if (!(x->bprog = alloc128(sizeof(hevc_pprog) * (size_t)nb)))
					return hevc_fail(err, HEVC_E_MEMORY, "band progress lines");
			}
		}
		for (int k = 0; k < nb; k++) {
			hevc_pjob *j = x->job;

			if (nb > 1) {
				const int r0 = k * sps->pic_h_ctb / nb, r1 = (k + 1) * sps->pic_h_ctb / nb;
				const uint32_t n = rowoff[r1] - rowoff[r0];

				*j = whole;
				memcpy(x->brec, pj->rec + rowoff[r0], n);
				memset(x->brec + n, 0x5A, ((n + 15) & ~15u) - n + 0u);
				j->seq = k ? ++x->seq : whole.seq;
				j->rec_ea = host_ea(x->brec);
				j->rec_off = 0;
				j->rec_size = n;
				j->rec_dma = (n + 15) & ~15u;
				j->row0 = (uint16_t)r0;
				j->row1 = (uint16_t)r1;
				j->cur_prog_ea = 0;
				j->above_prog_ea = 0;
				if (x->use_prog) {
					memset(&x->bprog[k], 0, sizeof(hevc_pprog));
					j->cur_prog_ea = host_ea(&x->bprog[k]);
					j->above_prog_ea = k ? host_ea(&x->bprog[k - 1]) : 0;
				}
			}
			/* what the program may reach */
			stub_region_clear();
			stub_region_add(j, sizeof(*j));
			stub_region_add(x->res, sizeof(*x->res));
			if (nb > 1)
				stub_region_add(x->brec, j->rec_dma ? j->rec_dma : 16);
			else
				stub_region_add(pj->rec, j->rec_dma ? j->rec_dma : 16);
			stub_region_add(x->slices, (size_t)pj->nslices * sizeof(hevc_pslice));
			stub_region_add(x->inter, (size_t)pj->nslices * sizeof(hevc_pinter));
			if (j->scaling)
				stub_region_add(x->scaling, sizeof(hevc_scaling));
			stub_region_add(x->carry, carry);
			if (x->use_prog) {
				stub_region_add(x->refprog, sizeof(*x->refprog));
				if (nb > 1) {
					stub_region_add(&x->bprog[k], sizeof(hevc_pprog));
					if (k)
						stub_region_add(&x->bprog[k - 1], sizeof(hevc_pprog));
				} else
					stub_region_add(x->prog, sizeof(*x->prog));
			}
			for (int c = 0; c < 3; c++)
				stub_region_add(pj->cur->plane[c], (size_t)pj->cur->stride[c] * plane_rows(c, pj->cur->h));
			for (int s = 0; s < HEVC_MAX_DPB; s++) {
				const hevc_pic *rp = pj->dpb ? pj->dpb[s] : NULL;

				if (rp && j->ref[s].plane[0].ea)
					for (int c = 0; c < 3; c++)
						stub_region_add(rp->plane[c], (size_t)rp->stride[c] * plane_rows(c, rp->h));
			}
			memset(x->res, 0, sizeof(*x->res));
			word = px_sim_job(host_ea(j), &d1);
			if (THP_ANSWER_SEQ(word) != (j->seq & 0xFFFF) || THP_ANSWER_STATUS(word) != x->res->status ||
			    d1 != x->res->ticks_total)
				return hevc_fail(err, HEVC_E_STATE, "job %u: answer %06x / %u does not match the result (status %u)",
				                 j->seq, word, d1, x->res->status);
			if ((r = hevc_pjob_finish(x->res, j, err)))
				return r;
			x->boxes += x->res->boxes;
			x->box_bytes += x->res->box_bytes;
			x->list_elems += x->res->list_elems;
			x->ticks += x->res->ticks_total;
			if (nb > 1 && x->use_prog) {
				/* the band's line: complete for its rows; then the picture's line, and "all done" for the band below */
				hevc_pprog *bp = &x->bprog[k];
				const int last = j->row1 == sps->pic_h_ctb, yl = (j->row1 - 1) << sps->log2_ctb;
				const uint32_t ry = last ? (uint32_t)sps->pic_h : (uint32_t)(yl + sps->ctb_size - 5);
				const uint32_t rc = last ? (uint32_t)sps->pic_h / 2 : (uint32_t)(yl / 2 + sps->ctb_size / 2 - 3);

				if (bp->rows_y != ry || bp->rows_c != rc || bp->ctb_row != (uint32_t)j->row1 - 1 ||
				    bp->ctb_col != (uint32_t)sps->pic_w_ctb || bp->seq != j->seq)
					return hevc_fail(err, HEVC_E_STATE, "picture %u band %d: progress line says %u / %u rows, CTB %u of "
					                 "row %u (seq %u)", pj->decode_index, k, bp->rows_y, bp->rows_c, bp->ctb_col,
					                 bp->ctb_row, bp->seq);
				*x->prog = *bp;
				bp->rows_y = bp->rows_c = bp->ctb_row = bp->ctb_col = 0x7FFFFFFFu;
			}
		}
		*x->job = whole;
	}
	if (x->use_prog && (x->prog->rows_y != (uint32_t)sps->pic_h || x->prog->rows_c != (uint32_t)sps->pic_h / 2 ||
	                    x->prog->ctb_row != (uint32_t)sps->pic_h_ctb - 1 || x->prog->ctb_col != (uint32_t)sps->pic_w_ctb))
		return hevc_fail(err, HEVC_E_STATE, "picture %u: progress line says %u / %u rows, CTB %u of row %u",
		                 pj->decode_index, x->prog->rows_y, x->prog->rows_c, x->prog->ctb_col, x->prog->ctb_row);
	/* every sample */
	x->pictures++;
	for (int c = 0; c < 3 && ok; c++) {
		const int w = c ? pj->cur->w / 2 : pj->cur->w, h = plane_rows(c, pj->cur->h);

		for (int y = 0; y < h && ok; y++) {
			const uint8_t *a = pj->cur->plane[c] + (size_t)y * pj->cur->stride[c];
			const uint8_t *b = x->mac.ref.plane[c] + (size_t)y * x->mac.ref.stride[c];

			if (memcmp(a, b, (size_t)w)) {
				int k = 0;

				while (a[k] == b[k])
					k++;
				ok = 0;
				if (x->first_bad < 0) {
					const int s = c ? sps->ctb_size / 2 : sps->ctb_size;

					x->first_bad = (long)pj->decode_index;
					snprintf(x->why, sizeof(x->why), "picture %u (POC %d): component %d sample (%d,%d) is %u, the Mac "
					         "model's %u (CTB %d,%d)", pj->decode_index, pj->poc, c, k, y, a[k], b[k], k / s, y / s);
				}
			}
		}
	}
	x->equal += (uint32_t)ok;
	if (x->dump_pending)
		dump_out(x, pj, pj->decode_index);
	if (x->verbose)
		fprintf(stderr, "PIC %u poc=%d %s ctbs=%u cus=%u pus=%u bi=%u boxes=%u fixes=%u ahead=%u elems=%u ticks=%u\n",
		        pj->decode_index, pj->poc, ok ? "equal" : "DIFFERS", x->res->ctbs, x->res->cus, x->res->pus,
		        x->res->bi_pus, x->res->boxes, x->res->box_fixes, x->res->plan_ahead, x->res->list_elems,
		        x->res->ticks_total);
	return 0;
}

/* ---- -dump: a job for the SPU emulator ------------------------------------------------------------------------- */
/* Everything as an SPE on the PS3 sees it: 32-bit effective addresses (the buffers relocated to DUMP_BASE on), every
   multi-byte field big-endian.
     job<N>.bin  "TPJB", u32 1, u32 bytes (1280), the hevc_pjob (big-endian; to be put at DUMP_JOB)
     job<N>.mem  "TPMM", u32 n, n x { u32 address, u32 bytes, bytes }: the main memory the job reads - the records, the
                 slice tables, the scaling factors, the reference pictures' planes (the result block, the carry area and
                 the picture's planes are there too, filled with garbage)
     job<N>.out  "TPOU", u32 3, 3 x { u32 address, u32 stride, u32 width, u32 rows, rows x width bytes }: the samples
                 the job must have written (the Mac model's picture)
   (u32 fields of the dump files themselves are little-endian.) */
#define DUMP_JOB  0x00010000u
#define DUMP_BASE 0x00100000u

typedef struct {
	uint32_t at;
	FILE *mem;
	uint32_t n;
} dumper;

static uint32_t be32(uint32_t v)
{
	return __builtin_bswap32(v);
}

static uint16_t be16(uint16_t v)
{
	return __builtin_bswap16(v);
}

static uint64_t be64(uint64_t v)
{
	return __builtin_bswap64(v);
}

/* a region of n bytes at the next 128-aligned address: its address */
static uint32_t dump_region(dumper *d, const void *p, size_t n, int garbage)
{
	const uint32_t a = d->at, b = (uint32_t)n;

	d->at = (uint32_t)((d->at + n + 127) & ~(size_t)127);
	fwrite(&a, 4, 1, d->mem);
	fwrite(&b, 4, 1, d->mem);
	if (garbage) {
		static const uint8_t g[4096] = { 0x5A };

		for (size_t k = 0; k < n; k += sizeof(g))
			fwrite(g, 1, n - k < sizeof(g) ? n - k : sizeof(g), d->mem);
	} else
		fwrite(p, 1, n, d->mem);
	d->n++;
	return a;
}

static void dump_job(sim_ctx *x, const hevc_pixel_job *pj, uint32_t decode_index)
{
	char path[600];
	FILE *f;
	dumper d;
	hevc_pjob j = *x->job;
	hevc_pslice ps[HEVC_MAX_SLICES];
	hevc_pinter pi[HEVC_MAX_SLICES];
	const uint32_t magic_n = 0, one = 1, three = 3, jbytes = sizeof(hevc_pjob);
	int want = 0;

	for (int i = 0; i < x->ndump; i++)
		want |= x->dump_at[i] == (long)decode_index;
	if (!want)
		return;
	(void)magic_n;
	mkdir(x->dump_dir, 0755);
	snprintf(path, sizeof(path), "%s/job%u.mem", x->dump_dir, decode_index);
	if (!(d.mem = fopen(path, "wb")))
		return;
	d.at = DUMP_BASE;
	d.n = 0;
	fwrite("TPMM", 1, 4, d.mem);
	fwrite(&d.n, 4, 1, d.mem);                          /* (patched below) */
	/* the slice tables, big-endian */
	for (int i = 0; i < pj->nslices; i++) {
		ps[i] = x->slices[i];
		ps[i].slice_addr_rs = be32(ps[i].slice_addr_rs);
		pi[i] = x->inter[i];
		for (int l = 0; l < 2; l++)
			for (int r = 0; r < HEVC_MAX_REFS; r++) {
				pi[i].luma_w[l][r] = (int16_t)be16((uint16_t)pi[i].luma_w[l][r]);
				pi[i].luma_o[l][r] = (int16_t)be16((uint16_t)pi[i].luma_o[l][r]);
				for (int c = 0; c < 2; c++) {
					pi[i].chroma_w[l][r][c] = (int16_t)be16((uint16_t)pi[i].chroma_w[l][r][c]);
					pi[i].chroma_o[l][r][c] = (int16_t)be16((uint16_t)pi[i].chroma_o[l][r][c]);
				}
			}
	}
	j.rec_ea = dump_region(&d, pj->rec, x->job->rec_dma ? x->job->rec_dma : 16, 0);
	j.slices_ea = dump_region(&d, ps, ((size_t)pj->nslices * sizeof(hevc_pslice) + 15) & ~(size_t)15, 0);
	j.inter_ea = dump_region(&d, pi, (size_t)pj->nslices * sizeof(hevc_pinter), 0);
	if (x->job->scaling)
		j.scaling_ea = dump_region(&d, x->scaling, sizeof(hevc_scaling), 0);
	j.carry_ea = dump_region(&d, NULL, HEVC_PCARRY_BYTES(pj->sps->pic_w, pj->sps->pic_w_ctb), 1);
	j.result_ea = dump_region(&d, NULL, sizeof(hevc_pres), 1);
	j.cur_prog_ea = 0;
	for (int c = 0; c < 3; c++)
		j.cur[c].ea = dump_region(&d, NULL, (size_t)pj->cur->stride[c] * plane_rows(c, pj->cur->h), 1);
	for (int s = 0; s < HEVC_MAX_DPB; s++) {
		const hevc_pic *rp = pj->dpb ? pj->dpb[s] : NULL;

		j.ref[s].prog_ea = 0;
		if (rp && x->job->ref[s].plane[0].ea)
			for (int c = 0; c < 3; c++)
				j.ref[s].plane[c].ea = dump_region(&d, rp->plane[c], (size_t)rp->stride[c] * plane_rows(c, rp->h), 0);
	}
	fseek(d.mem, 4, SEEK_SET);
	fwrite(&d.n, 4, 1, d.mem);
	fclose(d.mem);
	/* the job, big-endian */
	{
		hevc_pjob b = j;

		b.magic = be32(j.magic);
		b.version = be32(j.version);
		b.seq = be32(j.seq);
		b.flags = be32(j.flags);
		b.pic_w = be16(j.pic_w);
		b.pic_h = be16(j.pic_h);
		b.pic_w_ctb = be16(j.pic_w_ctb);
		b.pic_h_ctb = be16(j.pic_h_ctb);
		b.row0 = be16(j.row0);
		b.row1 = be16(j.row1);
		b.nslices = be32(j.nslices);
		b.pic_seq = be32(j.pic_seq);
		b.rec_ea = be64(j.rec_ea);
		b.rec_off = be32(j.rec_off);
		b.rec_size = be32(j.rec_size);
		b.rec_dma = be32(j.rec_dma);
		b.slices_ea = be64(j.slices_ea);
		b.inter_ea = be64(j.inter_ea);
		b.scaling_ea = be64(j.scaling_ea);
		b.carry_ea = be64(j.carry_ea);
		b.result_ea = be64(j.result_ea);
		b.cur_prog_ea = be64(j.cur_prog_ea);
		b.above_prog_ea = be64(j.above_prog_ea);
		for (int c = 0; c < 3; c++) {
			b.cur[c].ea = be64(j.cur[c].ea);
			b.cur[c].stride = be32(j.cur[c].stride);
		}
		for (int s = 0; s < HEVC_MAX_DPB; s++) {
			b.ref[s].prog_ea = be64(j.ref[s].prog_ea);
			for (int c = 0; c < 3; c++) {
				b.ref[s].plane[c].ea = be64(j.ref[s].plane[c].ea);
				b.ref[s].plane[c].stride = be32(j.ref[s].plane[c].stride);
			}
		}
		snprintf(path, sizeof(path), "%s/job%u.bin", x->dump_dir, decode_index);
		if (!(f = fopen(path, "wb")))
			return;
		fwrite("TPJB", 1, 4, f);
		fwrite(&one, 4, 1, f);
		fwrite(&jbytes, 4, 1, f);
		fwrite(&b, 1, sizeof(b), f);
		fclose(f);
	}
	/* what it must write: after the job (dump_out) */
	x->dump_pending = 1;
	for (int c = 0; c < 3; c++)
		x->dump_cur[c] = (uint32_t)j.cur[c].ea;
	(void)three;
}

/* the expected samples of the dumped job (the Mac model's picture) */
static void dump_out(sim_ctx *x, const hevc_pixel_job *pj, uint32_t decode_index)
{
	char path[600];
	FILE *f;
	const uint32_t three = 3;

	x->dump_pending = 0;
	snprintf(path, sizeof(path), "%s/job%u.out", x->dump_dir, decode_index);
	if (!(f = fopen(path, "wb")))
		return;
	fwrite("TPOU", 1, 4, f);
	fwrite(&three, 4, 1, f);
	for (int c = 0; c < 3; c++) {
		const uint32_t st = (uint32_t)pj->cur->stride[c], w = (uint32_t)(c ? pj->cur->w / 2 : pj->cur->w);
		const uint32_t h = (uint32_t)plane_rows(c, pj->cur->h);

		fwrite(&x->dump_cur[c], 4, 1, f);
		fwrite(&st, 4, 1, f);
		fwrite(&w, 4, 1, f);
		fwrite(&h, 4, 1, f);
		for (uint32_t y = 0; y < h; y++)
			fwrite(x->mac.ref.plane[c] + (size_t)y * x->mac.ref.stride[c], 1, w, f);
	}
	fclose(f);
}

/* ---- the output -------------------------------------------------------------------------------------------------- */
typedef struct {
	FILE *md5;
	uint32_t outputs;
} out_ctx;

static void on_output(void *user, const hevc_out_pic *p)
{
	out_ctx *o = user;
	hevc_md5 m;
	uint8_t dig[16];

	o->outputs++;
	if (!o->md5)
		return;
	hevc_md5_init(&m);
	for (int y = 0; y < p->h; y++)
		hevc_md5_update(&m, p->plane[0] + (size_t)y * p->stride[0], (size_t)p->w);
	for (int c = 1; c < 3; c++)
		for (int y = 0; y < (p->h + 1) / 2; y++)
			hevc_md5_update(&m, p->plane[c] + (size_t)y * p->stride[c], (size_t)(p->w + 1) / 2);
	hevc_md5_final(&m, dig);
	for (int i = 0; i < 16; i++)
		fprintf(o->md5, "%02x", dig[i]);
	fputc('\n', o->md5);
}

static const char *code_name(int code)
{
	switch (code) {
	case HEVC_E_BITSTREAM: return "HEVC_E_BITSTREAM";
	case HEVC_E_UNSUPPORTED: return "HEVC_E_UNSUPPORTED";
	case HEVC_E_MEMORY: return "HEVC_E_MEMORY";
	case HEVC_E_STATE: return "HEVC_E_STATE";
	default: return "HEVC_E_?";
	}
}

int main(int argc, char **argv)
{
	const char *path = NULL, *name, *md5_path = NULL;
	long max_pictures = -1;
	int ret = 0, eof = 0;
	hevc_dec_opts o;
	hevc_err err = { 0, { 0 } };
	hevc_dec *d;
	sim_ctx x;
	out_ctx oc;
	FILE *in;
	uint8_t *buf;
	size_t cap = (size_t)1 << 23, len = 0, pos = 0;
	uint64_t dma_in, dma_out, dmas;
	hevc_dec_stats st;
	char text[400];

	memset(&x, 0, sizeof(x));
	x.first_bad = -1;
	for (int i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "-kernels")) {
			const int rounds = i + 1 < argc ? atoi(argv[i + 1]) : 2000;
			const int bad = px_sim_kernel_test(12345u, rounds > 0 ? rounds : 2000);

			printf("%s %d\n", bad ? "KERNELS FAIL" : "KERNELS PASS", bad);
			return bad ? 1 : 0;
		} else if (!strcmp(argv[i], "-n") && i + 1 < argc)
			max_pictures = atol(argv[++i]);
		else if (!strcmp(argv[i], "-md5") && i + 1 < argc)
			md5_path = argv[++i];
		else if (!strcmp(argv[i], "-prog"))
			x.use_prog = 1;
		else if (!strcmp(argv[i], "-bands") && i + 1 < argc)
			x.bands = atoi(argv[++i]);
		else if (!strcmp(argv[i], "-v"))
			x.verbose = 1;
		else if (!strcmp(argv[i], "-dump") && i + 1 < argc)
			x.dump_dir = argv[++i];
		else if (!strcmp(argv[i], "-dumpat") && i + 1 < argc) {
			for (char *t = strtok(argv[++i], ","); t && x.ndump < 16; t = strtok(NULL, ","))
				x.dump_at[x.ndump++] = atol(t);
		} else if (argv[i][0] == '-' || path) {
			fprintf(stderr, "usage: spu_pixel_sim [-n max] [-md5 FILE] [-prog] [-bands N] [-dump DIR -dumpat N,..] [-v] stream.hevc"
			                " | -kernels [ROUNDS]\n");
			return 2;
		} else
			path = argv[i];
	}
	if (!path || (x.ndump && !x.dump_dir) || (x.ndump && x.bands > 1) || x.bands < 0) {
		fprintf(stderr, "usage: spu_pixel_sim [-n max] [-md5 FILE] [-prog] [-bands N] [-dump DIR -dumpat N,..] [-v] stream.hevc"
		        " (-dump: whole-picture jobs only)\n");
		return 2;
	}
	name = strrchr(path, '/') ? strrchr(path, '/') + 1 : path;
	in = fopen(path, "rb");
	if (!in) {
		fprintf(stderr, "spu_pixel_sim: cannot open %s: %s\n", path, strerror(errno));
		return 1;
	}
	memset(&oc, 0, sizeof(oc));
	if (md5_path && !(oc.md5 = fopen(md5_path, "w"))) {
		fprintf(stderr, "spu_pixel_sim: cannot write %s\n", md5_path);
		return 1;
	}
	x.job = alloc128(sizeof(hevc_pjob));
	x.res = alloc128(sizeof(hevc_pres));
	x.slices = alloc128(sizeof(hevc_pslice) * HEVC_MAX_SLICES);
	x.inter = alloc128(sizeof(hevc_pinter) * HEVC_MAX_SLICES);
	x.scaling = alloc128(sizeof(hevc_scaling));
	x.prog = alloc128(sizeof(hevc_pprog));
	x.refprog = alloc128(sizeof(hevc_pprog));
	buf = malloc(cap);
	if (!x.job || !x.res || !x.slices || !x.inter || !x.scaling || !x.prog || !x.refprog || !buf) {
		fprintf(stderr, "spu_pixel_sim: out of memory\n");
		return 1;
	}
	memset(x.refprog, 0, sizeof(*x.refprog));
	x.refprog->rows_y = x.refprog->rows_c = 0x7FFFFFFFu;     /* (the references: complete) */
	x.refprog->ctb_row = x.refprog->ctb_col = 0x7FFFFFFFu;
	memset(&o, 0, sizeof(o));
	o.check_hash = 1;                        /* the encoder's picture hash SEI against the SPU program's pictures */
	d = hevc_dec_open(&o, on_output, &oc, &err);
	if (!d) {
		fprintf(stderr, "spu_pixel_sim: out of memory\n");
		return 1;
	}
	hevc_dec_set_pixel(d, px_hook, &x);
	for (;;) {
		size_t s, e, next;

		if (max_pictures >= 0 && x.pictures >= (uint32_t)max_pictures)
			break;
		if (hevc_annexb_next(buf + pos, len - pos, eof, &s, &e, &next)) {
			ret = hevc_dec_nal(d, buf + pos + s, e - s);
			pos += next;
			if (ret)
				break;
			continue;
		}
		pos += next;
		if (eof)
			break;
		memmove(buf, buf + pos, len - pos);
		len -= pos;
		pos = 0;
		if (len == cap) {
			uint8_t *nb = realloc(buf, cap * 2);

			if (!nb) {
				fprintf(stderr, "spu_pixel_sim: out of memory\n");
				return 1;
			}
			buf = nb;
			cap *= 2;
		}
		{
			const size_t got = fread(buf + len, 1, cap - len, in);

			len += got;
			if (got == 0)
				eof = 1;
		}
	}
	if (!ret && (max_pictures < 0 || x.pictures < (uint32_t)max_pictures))
		ret = hevc_dec_flush(d);
	px_sim_dma_stats(&dma_in, &dma_out, &dmas);
	hevc_dec_get_stats(d, &st);
	if (!ret && st.hash_mismatch && x.first_bad < 0)
		snprintf(x.why, sizeof(x.why), "%u pictures differ from their picture hash SEI", st.hash_mismatch);
	if (ret)
		snprintf(text, sizeof(text), "%s %s", code_name(ret), hevc_dec_error(d)->msg);
	else if (x.first_bad >= 0 || st.hash_mismatch)
		snprintf(text, sizeof(text), "%s", x.why);
	else
		snprintf(text, sizeof(text), "equal");
	ret = ret || x.first_bad >= 0 || x.equal != x.pictures || x.pictures == 0 || st.hash_mismatch;
	printf("SIMRESULT stream=%s pictures=%u equal=%u first_bad=%ld output=%u hash_checked=%u hash_mismatch=%u "
	       "boxes=%llu box_bytes=%llu list_elems=%llu dma_in=%llu dma_out=%llu dmas=%llu ls_static=%zu ticks=%llu "
	       "status=%s %s\n", name, x.pictures, x.equal, x.first_bad, oc.outputs, st.hash_checked, st.hash_mismatch,
	       (unsigned long long)x.boxes, (unsigned long long)x.box_bytes, (unsigned long long)x.list_elems,
	       (unsigned long long)dma_in, (unsigned long long)dma_out, (unsigned long long)dmas, px_sim_ls_bytes(),
	       (unsigned long long)x.ticks, ret ? "ERROR" : "OK", text);
	hevc_dec_close(d);
	if (oc.md5)
		fclose(oc.md5);
	fclose(in);
	free(buf);
	free(x.brec);
	free(x.bprog);
	mac_free(&x.mac);
	return ret ? 1 : 0;
}
