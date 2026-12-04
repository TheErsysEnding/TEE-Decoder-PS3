/* TEE HEVC building block - made by hevc/baustein/make_baustein.sh from hevc/common/hevc_dec.c; do not edit here: change the
   project's file and run the script again. */
/* TEE HEVC - the whole decoder on one CPU (Mac reference model; the PPU side of the PS3 block follows its logic).
 *
 * Per NAL unit (7.4.2.4.4 order of NAL units): parameter sets are stored as received and activated by the first slice
 * segment of a picture; a picture ends at the first slice segment of the next picture, or at a NAL unit that starts
 * a new access unit (AUD, VPS, SPS, PPS, prefix SEI, reserved 41..44, unspecified 48..55), at EOS / EOB, or at the
 * end of the stream. Per picture (8.1.3): POC (8.3.1), RPS and marking (8.3.2), output and removal (C.5.2.2),
 * unavailable pictures (8.3.3), then for each slice segment the reference lists (8.3.4), the slice table entry and
 * hevc_parse_slice_data; when the picture is complete: hevc_mv_colmv_build, hevc_recon_picture, hevc_deblock,
 * hevc_sao, the decoded picture hash check (D.3.19), marking and bumping (C.5.2.3). RASL pictures associated with
 * an IRAP picture with NoRaslOutputFlag 1 are neither decoded nor output (as ffmpeg), pictures before the first
 * IRAP picture are skipped.
 *
 * The entropy hook (opts.entropy_slice, plan revision 3): the entropy side runs elsewhere (the SPU program on the PS3,
 * its Mac simulation): hevc_dec hands each slice segment over as a hevc_entropy_job instead of calling
 * hevc_parse_slice_data, does not keep the entropy side's maps at all, and does not call hevc_mv_colmv_build (the
 * callee writes the picture's TMVP motion). The record buffer is 128-byte aligned with a capacity that is a multiple of
 * 16 bytes, so that an SPU can write it by DMA. The picture-done hook (hevc_ejob.h) sees every decoded picture's
 * records and TMVP motion.
 *
 * The pixel hook (hevc_px.h, leaf 1.4.1): the pixel side done elsewhere (the SPU pixel program, its Mac simulation):
 * hevc_dec hands each decoded picture over as a hevc_pixel_job instead of calling hevc_recon_picture, hevc_deblock and
 * hevc_sao, and keeps no pixel-side buffers. Every picture's planes are 128-byte aligned with strides from
 * hevc_px_stride (in every mode), so that an SPU can reach them by DMA.
 *
 * Pictures in flight (hevc_dec_set_async, leaf 1.5.1; hevc_dec.h): the same per-NAL-unit and per-picture logic, but
 * the hooks only queue the work. The DPB slots hold the caller's buffers (pic_get / pic_put) through a table of the
 * pictures the decoder holds (apic[]: the buffer's handle, whether a DPB slot has it, whether it waits for output,
 * whether the caller reported it complete); a picture the DPB process outputs ("bumping", C.5.2) goes into an output
 * queue and leaves it, in order, once it is complete. What the synchronous decoder checks after a slice segment's
 * entropy work (its CTB count, the records' size) is then the caller's (hevc_dec.h). */
#include "hevc_dec.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "hevc_avail.h"
#include "hevc_bits.h"
#include "hevc_ctu.h"
#include "hevc_dpb.h"
#include "hevc_ejob.h"
#include "hevc_filter.h"
#include "hevc_mv.h"
#include "hevc_ps.h"
#include "hevc_px.h"
#include "hevc_rec.h"
#include "hevc_recon.h"
#include "hevc_sei.h"
#include "hevc_sh.h"

typedef struct {
	uint8_t *mem;                            /* Y, Cb, Cr (full decoding) */
	hevc_colmv *col;                         /* TMVP motion (parse and full decoding): 128-byte aligned in col_raw */
	void *col_raw;
	int w, h;                                /* geometry of mem / col */
} slot_mem;

/* (leaf 1.5.1) a picture whose buffer the decoder holds (async mode) */
#define APIC_MAX 64
typedef struct {
	void *handle;                            /* the caller's; NULL: the entry is free */
	hevc_pic pic;                            /* its planes (the hash check, the output) */
	uint32_t decode_index;
	int poc;
	int in_dpb;                              /* a DPB slot has it */
	int waiting;                             /* in the output queue */
	int complete;                            /* reported complete (or nothing to do: an unavailable picture) */
	int absent;                              /* an unavailable picture without planes */
	int crop[4];
	hevc_pic_hash hash;                      /* its decoded picture hash SEI (count 0: none or not checked) */
} apic_t;

struct hevc_dec {
	hevc_dec_opts opts;
	char *record_dir;
	hevc_out_fn out;
	void *user;
	hevc_err err;
	hevc_dec_stats st;
	/* hooks (hevc_dpb.h) */
	const hevc_trace *trace;
	void (*log)(void *user, const char *line);
	void *log_user;
	hevc_rec_writer recw;
	void *recw_user;
	hevc_pic_done_fn pic_done;
	void *pic_done_user;
	size_t rec_limit;                        /* hevc_dec_set_rec_limit (0: none) */
	hevc_pixel_fn pixel;                     /* hevc_dec_set_pixel (NULL: this CPU's pixel side) */
	void *pixel_user;

	/* parameter sets as received; unsup: why version 1 refuses one (code 0: supported) */
	hevc_sps sps[HEVC_MAX_SPS];
	hevc_pps pps[HEVC_MAX_PPS];
	uint8_t sps_have[HEVC_MAX_SPS], pps_have[HEVC_MAX_PPS];
	hevc_err sps_unsup[HEVC_MAX_SPS], pps_unsup[HEVC_MAX_PPS];
	hevc_sps tmp_sps;
	hevc_pps tmp_pps;
	/* active parameter sets (copies: a parameter set NAL unit may replace the table entry) */
	hevc_sps act_sps;
	hevc_pps act_pps;
	int have_act_sps;

	/* bitstream state */
	int seen_irap;                           /* an IRAP picture was decoded */
	int first_picture;                       /* the next decoded picture is picture 0 */
	int after_eos;                           /* the previous NAL unit of the base layer ended a sequence */
	int no_rasl_output;                      /* NoRaslOutputFlag of the last IRAP picture */
	int prev_tid0_poc;                       /* PicOrderCntVal of prevTid0Pic */
	uint32_t cvs;                            /* coded video sequences started */

	/* the current picture */
	int in_pic, skip_pic;
	int cur_slot, cur_poc, cur_output_flag, cur_nal_type, cur_pps_id, cur_irap_no_rasl;
	int nslices, next_addr, last_addr;
	unsigned slice_types;                    /* bit per slice type seen */
	hevc_slice_hdr sh, sh0;                  /* the current and the first slice segment header of the picture */
	hevc_sh_ctx shc;
	int num_pic_total_curr0;
	hevc_rps rps;
	hevc_slice_ent slices[HEVC_MAX_SLICES];
	hevc_pic_hash hash;
	uint32_t decode_count, out_count;

	/* pictures */
	hevc_dpb dpb;
	slot_mem mem[HEVC_MAX_DPB];
	uint8_t *grey;                           /* headers / parse modes: the one sample buffer of every picture */
	int grey_w, grey_h;
	hevc_pic scratch;                        /* full decoding: the picture before deblocking and SAO */
	uint8_t *scratch_mem;

	/* resources of the active SPS (parse / full) */
	int res_ok;
	hevc_sps res_sps;
	hevc_picmaps maps;
	uint32_t *ctb_slice_addr;
	hevc_ectx ec;
	int ec_ok;
	hevc_avail avail;
	int avail_ok;
	hevc_filter_info fi;
	uint8_t *rec_buf;                        /* 128-byte aligned inside rec_raw */
	void *rec_raw;
	size_t rec_cap;                          /* a multiple of 16 */
	hevc_recw rec;

	hevc_rbsp rbsp;

	/* (leaf 1.5.1) pictures in flight */
	int async;
	hevc_dec_pool pool;
	void *pool_user;
	apic_t apic[APIC_MAX];
	int slot_apic[HEVC_MAX_DPB];             /* the apic[] entry of each DPB slot's picture, -1: none */
	int outq[APIC_MAX];                      /* apic[] entries waiting for output, oldest first */
	int outq_head, outq_n;
};

/* ---- small helpers ----------------------------------------------------------------------------------------------- */
static void logf_(hevc_dec *d, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void logf_(hevc_dec *d, const char *fmt, ...)
{
	char line[1024];
	va_list ap;

	if (!d->opts.verbose || !d->log)
		return;
	va_start(ap, fmt);
	vsnprintf(line, sizeof(line), fmt, ap);
	va_end(ap);
	d->log(d->log_user, line);
}

static const char *nal_name(int t)
{
	static const char *const n[22] = { "TRAIL_N", "TRAIL_R", "TSA_N", "TSA_R", "STSA_N", "STSA_R", "RADL_N", "RADL_R",
	                                   "RASL_N", "RASL_R", "RSV10", "RSV11", "RSV12", "RSV13", "RSV14", "RSV15",
	                                   "BLA_W_LP", "BLA_W_RADL", "BLA_N_LP", "IDR_W_RADL", "IDR_N_LP", "CRA" };

	return t >= 0 && t < 22 ? n[t] : "?";
}

static void *zalloc(size_t n)
{
	return calloc(1, n ? n : 1);
}

/* 128-byte aligned memory (the raw pointer just before it), freed with afree */
static void *amalloc(size_t n)
{
	uint8_t *raw = malloc(n + 128 + sizeof(void *)), *p;

	if (!raw)
		return NULL;
	p = (uint8_t *)(((uintptr_t)raw + sizeof(void *) + 127) & ~(uintptr_t)127);
	((void **)p)[-1] = raw;
	return p;
}

static void afree(void *p)
{
	if (p)
		free(((void **)p)[-1]);
}

/* ---- picture buffers --------------------------------------------------------------------------------------------- */
/* Y, Cb, Cr one after the other, each 128-byte aligned (strides from hevc_px_stride, multiples of 128) */
static void set_planes(hevc_pic *p, uint8_t *mem, int w, int h)
{
	const int sy = hevc_px_stride(w), sc = hevc_px_stride(w / 2);

	p->w = w;
	p->h = h;
	p->stride[0] = sy;
	p->stride[1] = p->stride[2] = sc;
	p->plane[0] = mem;
	p->plane[1] = mem ? mem + (size_t)sy * h : NULL;
	p->plane[2] = mem ? p->plane[1] + (size_t)sc * (h / 2) : NULL;
}

static size_t pic_bytes(int w, int h)
{
	return (size_t)hevc_px_stride(w) * h + 2 * (size_t)hevc_px_stride(w / 2) * (h / 2);
}

/* the buffers of DPB slot s for the active SPS */
static int slot_prepare(hevc_dec *d, int s)
{
	const hevc_sps *sps = &d->act_sps;
	const int w = sps->pic_w, h = sps->pic_h, cw = (w + 15) / 16, ch = (h + 15) / 16;
	slot_mem *m = &d->mem[s];
	hevc_pic *p = &d->dpb.pic[s].pic;

	if (m->w != w || m->h != h) {
		afree(m->mem);
		free(m->col_raw);
		m->mem = NULL;
		m->col = NULL;
		m->col_raw = NULL;
		m->w = m->h = 0;
		if (!d->opts.headers_only) {
			/* 128-byte aligned: the SPU program reads and writes it by DMA */
			m->col_raw = malloc(sizeof(hevc_colmv) * (size_t)cw * ch + 128);
			if (!m->col_raw)
				return hevc_fail(&d->err, HEVC_E_MEMORY, "TMVP motion of a picture");
			m->col = (hevc_colmv *)(((uintptr_t)m->col_raw + 127) & ~(uintptr_t)127);
		}
		if (!d->opts.headers_only && !d->opts.parse_only) {
			m->mem = amalloc(pic_bytes(w, h));
			if (!m->mem)
				return hevc_fail(&d->err, HEVC_E_MEMORY, "picture buffer %dx%d", w, h);
		}
		m->w = w;
		m->h = h;
	}
	if (!m->mem && (d->grey_w != w || d->grey_h != h)) {
		/* headers / parse modes: one grey sample buffer serves every picture */
		afree(d->grey);
		d->grey = amalloc(pic_bytes(w, h));
		if (!d->grey)
			return hevc_fail(&d->err, HEVC_E_MEMORY, "picture buffer %dx%d", w, h);
		memset(d->grey, 128, pic_bytes(w, h));
		d->grey_w = w;
		d->grey_h = h;
	}
	set_planes(p, m->mem ? m->mem : d->grey, w, h);
	p->col = m->col;
	p->col_w = cw;
	p->slot = s;
	return HEVC_OK;
}

/* ---- (leaf 1.5.1) the caller's picture buffers (async mode) --------------------------------------------------------- */
/* the decoder holds a buffer no longer once no DPB slot has it, it does not wait for output and it is complete */
static void apic_maybe_put(hevc_dec *d, int a)
{
	apic_t *p = &d->apic[a];

	if (!p->handle || p->in_dpb || p->waiting || !p->complete)
		return;
	d->pool.pic_put(d->pool_user, p->handle);
	memset(p, 0, sizeof(*p));
}

/* DPB slots the DPB process emptied give their pictures back */
static void async_sync(hevc_dec *d)
{
	for (int s = 0; s < HEVC_MAX_DPB; s++) {
		const int a = d->slot_apic[s];

		if (a < 0 || d->dpb.pic[s].used)
			continue;
		d->slot_apic[s] = -1;
		d->apic[a].in_dpb = 0;
		apic_maybe_put(d, a);
	}
}

/* the complete pictures at the head of the output queue go out (C.5.2.4 cropping) */
static void async_drain(hevc_dec *d)
{
	while (d->outq_n > 0 && !d->err.code) {
		const int a = d->outq[d->outq_head];
		apic_t *p = &d->apic[a];
		hevc_out_pic o;

		if (!p->complete)
			break;
		o.w = p->pic.w - p->crop[0] - p->crop[1];
		o.h = p->pic.h - p->crop[2] - p->crop[3];
		for (int c = 0; c < 3; c++)
			o.stride[c] = p->pic.stride[c];
		o.plane[0] = p->pic.plane[0] + (size_t)p->crop[2] * o.stride[0] + p->crop[0];
		o.plane[1] = p->pic.plane[1] + (size_t)(p->crop[2] / 2) * o.stride[1] + p->crop[0] / 2;
		o.plane[2] = p->pic.plane[2] + (size_t)(p->crop[2] / 2) * o.stride[2] + p->crop[0] / 2;
		o.poc = p->poc;
		o.index = (int)d->out_count++;
		o.handle = p->handle;
		o.decode_index = p->decode_index;
		d->st.pictures_output++;
		logf_(d, "OUT %d poc=%d decode=%u %dx%d", o.index, o.poc, p->decode_index, o.w, o.h);
		d->outq_head = (d->outq_head + 1) % APIC_MAX;
		d->outq_n--;
		p->waiting = 0;
		if (d->out)
			d->out(d->user, &o);
		apic_maybe_put(d, a);
	}
}

/* DPB slot s gets a buffer of the caller for its new picture (grey: an unavailable picture, 8.3.3) */
static int async_take(hevc_dec *d, int s, int grey, int poc)
{
	const hevc_sps *sps = &d->act_sps;
	hevc_dpb_pic *dp = &d->dpb.pic[s];
	hevc_pic pic;
	void *h = NULL;
	int a, ret;

	if (d->slot_apic[s] >= 0) {
		/* (the slot was emptied and taken again within one DPB step) */
		const int old = d->slot_apic[s];

		d->slot_apic[s] = -1;
		d->apic[old].in_dpb = 0;
		apic_maybe_put(d, old);
	}
	for (a = 0; a < APIC_MAX && d->apic[a].handle; a++)
		;
	if (a == APIC_MAX)
		return hevc_fail(&d->err, HEVC_E_STATE, "picture POC %d: the decoder holds %d pictures already", poc, APIC_MAX);
	memset(&pic, 0, sizeof(pic));
	pic.w = sps->pic_w;
	pic.h = sps->pic_h;
	ret = d->pool.pic_get(d->pool_user, sps->pic_w, sps->pic_h, grey, d->decode_count, poc, &pic, &h);
	if (ret || !h)
		return hevc_fail(&d->err, ret ? ret : HEVC_E_MEMORY, "no picture buffer for picture POC %d", poc);
	for (int c = 0; c < 3; c++) {
		dp->pic.plane[c] = pic.plane[c];
		dp->pic.stride[c] = pic.stride[c];
	}
	dp->pic.w = sps->pic_w;
	dp->pic.h = sps->pic_h;
	dp->pic.col = pic.col;
	dp->pic.col_w = (sps->pic_w + 15) / 16;
	dp->pic.slot = s;
	dp->pic.poc = poc;
	memset(&d->apic[a], 0, sizeof(d->apic[a]));
	d->apic[a].handle = h;
	d->apic[a].pic = dp->pic;
	d->apic[a].decode_index = d->decode_count;
	d->apic[a].poc = poc;
	d->apic[a].in_dpb = 1;
	d->apic[a].absent = !pic.plane[0];
	d->apic[a].complete = grey;              /* (nothing to make) */
	d->slot_apic[s] = a;
	return HEVC_OK;
}

/* the picture of DPB slot s cannot be referred to (an unavailable picture without planes) */
static int async_absent(const hevc_dec *d, int s)
{
	return d->async && s >= 0 && s < HEVC_MAX_DPB && d->slot_apic[s] >= 0 && d->apic[d->slot_apic[s]].absent;
}

static void *async_handle(const hevc_dec *d, int s)
{
	return d->async && s >= 0 && s < HEVC_MAX_DPB && d->slot_apic[s] >= 0 ? d->apic[d->slot_apic[s]].handle : NULL;
}

static void free_resources(hevc_dec *d)
{
	if (d->ec_ok)
		hevc_ectx_free(&d->ec);
	if (d->avail_ok)
		hevc_avail_free(&d->avail);
	d->ec_ok = d->avail_ok = 0;
	free(d->maps.mvf);
	free(d->maps.f4);
	free(d->maps.qp4);
	free(d->maps.ctb_slice);
	free(d->ctb_slice_addr);
	free(d->fi.bs_v);
	free(d->fi.bs_h);
	free(d->fi.qp4);
	free(d->fi.nofilt4);
	free(d->fi.ctb_slice);
	free(d->fi.sao);
	free(d->rec_raw);
	afree(d->scratch_mem);
	memset(&d->maps, 0, sizeof(d->maps));
	memset(&d->fi, 0, sizeof(d->fi));
	d->ctb_slice_addr = NULL;
	d->rec_buf = NULL;
	d->rec_raw = NULL;
	d->rec_cap = 0;
	d->scratch_mem = NULL;
	d->res_ok = 0;
}

/* the per-SPS resources of the entropy and pixel sides (the DPB is empty when this runs: a new CVS) */
static int setup_resources(hevc_dec *d)
{
	const hevc_sps *s = &d->act_sps;
	const size_t w4 = (size_t)s->pic_w / 4, h4 = (size_t)s->pic_h / 4, w8 = (size_t)s->pic_w / 8, h8 = (size_t)s->pic_h / 8;
	const size_t nctb = (size_t)s->pic_size_ctb;
	const int hook = d->opts.entropy_slice != NULL;
	int ret;

	if (d->res_ok && !memcmp(&d->res_sps, s, sizeof(*s)))
		return HEVC_OK;
	free_resources(d);
	if (d->opts.headers_only || d->async) {
		/* (async: the records and both sides' buffers are the caller's) */
		d->res_sps = *s;
		d->res_ok = 1;
		return HEVC_OK;
	}
	/* the record stream of a picture: below 4 bytes per luma sample (8x8 CUs with 4x4 TUs whose 16 coefficients
	   are all nonzero: 241 bytes per 64 samples) plus the CTU headers; 6 bytes per sample leave margin. 128-byte
	   aligned, a multiple of 16 bytes (DMA) */
	d->rec_cap = (size_t)s->pic_w * s->pic_h * 6 + nctb * (HEVC_REC_CTU_HDR + hevc_rec_bs_bytes(s->log2_ctb)) + 65536;
	if (d->rec_limit && d->rec_cap > d->rec_limit)
		d->rec_cap = d->rec_limit;
	d->rec_cap &= ~(size_t)15;
	d->rec_raw = malloc(d->rec_cap + 128);
	d->rec_buf = d->rec_raw ? (uint8_t *)(((uintptr_t)d->rec_raw + 127) & ~(uintptr_t)127) : NULL;
	if (!d->rec_buf)
		return hevc_fail(&d->err, HEVC_E_MEMORY, "record buffer for %dx%d (%zu bytes)", s->pic_w, s->pic_h, d->rec_cap);
	if (!hook || !d->opts.parse_only) {
		/* the availability table: the entropy side (this CPU's) and the pixel side */
		if ((ret = hevc_avail_init(&d->avail, s, &d->err)))
			return ret;
		d->avail_ok = 1;
	}
	if (hook)
		goto pixel_side;                     /* the entropy side's maps live with the callee */
	d->maps.w4 = (int)w4;
	d->maps.h4 = (int)h4;
	d->maps.mvf = zalloc(sizeof(hevc_mvf) * w4 * h4);
	d->maps.f4 = zalloc(w4 * h4);
	d->maps.qp4 = zalloc(w4 * h4);
	d->maps.ctb_slice = zalloc(sizeof(int16_t) * nctb);
	d->maps.slices = d->slices;
	d->ctb_slice_addr = zalloc(sizeof(uint32_t) * nctb);
	if (!d->maps.mvf || !d->maps.f4 || !d->maps.qp4 || !d->maps.ctb_slice || !d->ctb_slice_addr)
		return hevc_fail(&d->err, HEVC_E_MEMORY, "entropy side maps for %dx%d", s->pic_w, s->pic_h);
	memset(&d->ec, 0, sizeof(d->ec));
	d->ec.sps = s;
	d->ec.pps = &d->act_pps;
	d->ec.avail = &d->avail;
	d->ec.maps = &d->maps;
	d->ec.ctb_slice_addr = d->ctb_slice_addr;
	d->ec.slices = d->slices;
	d->ec.rec = &d->rec;
	if ((ret = hevc_ectx_init(&d->ec, s, &d->err)))
		return ret;
	d->ec_ok = 1;
	/* the caller's fields again, whatever the init did with the structure */
	d->ec.sps = s;
	d->ec.pps = &d->act_pps;
	d->ec.avail = &d->avail;
	d->ec.maps = &d->maps;
	d->ec.ctb_slice_addr = d->ctb_slice_addr;
	d->ec.slices = d->slices;
	d->ec.rec = &d->rec;
pixel_side:
	if (!d->opts.parse_only && !d->pixel) {
		d->fi.w4 = (int)w4;
		d->fi.h4 = (int)h4;
		d->fi.w8 = (int)w8;
		d->fi.h8 = (int)h8;
		d->fi.bs_v = zalloc(h4 * w8);
		d->fi.bs_h = zalloc(h8 * w4);
		d->fi.qp4 = zalloc(w4 * h4);
		d->fi.nofilt4 = zalloc(w4 * h4);
		d->fi.ctb_slice = zalloc(sizeof(int16_t) * nctb);
		d->fi.sao = zalloc(sizeof(hevc_sao_ctb) * nctb);
		d->scratch_mem = amalloc(pic_bytes(s->pic_w, s->pic_h));
		if (!d->fi.bs_v || !d->fi.bs_h || !d->fi.qp4 || !d->fi.nofilt4 || !d->fi.ctb_slice || !d->fi.sao ||
		    !d->scratch_mem)
			return hevc_fail(&d->err, HEVC_E_MEMORY, "pixel side buffers for %dx%d", s->pic_w, s->pic_h);
		set_planes(&d->scratch, d->scratch_mem, s->pic_w, s->pic_h);
	}
	d->res_sps = *s;
	d->res_ok = 1;
	return HEVC_OK;
}

/* ---- output (C.5.2.4 cropping) ------------------------------------------------------------------------------------ */
static void dpb_out(void *user, hevc_dpb_pic *p, int discard)
{
	hevc_dec *d = user;
	hevc_out_pic o;

	if (discard) {
		logf_(d, "DISCARD poc=%d cvs=%u decode=%u (NoOutputOfPriorPicsFlag)", p->poc, p->cvs, p->decode_index);
		d->st.pictures_discarded++;
		return;
	}
	if (d->async) {
		/* the picture waits in the output queue until it is complete (and the ones before it are out) */
		const int s = (int)(p - d->dpb.pic), a = s >= 0 && s < HEVC_MAX_DPB ? d->slot_apic[s] : -1;

		if (a < 0 || d->outq_n >= APIC_MAX) {
			hevc_fail(&d->err, HEVC_E_STATE, "picture POC %d for output has no buffer of the caller", p->poc);
			return;
		}
		memcpy(d->apic[a].crop, p->crop, sizeof(p->crop));
		d->apic[a].waiting = 1;
		d->outq[(d->outq_head + d->outq_n) % APIC_MAX] = a;
		d->outq_n++;
		async_drain(d);
		return;
	}
	o.handle = NULL;
	o.decode_index = p->decode_index;
	o.w = p->pic.w - p->crop[0] - p->crop[1];
	o.h = p->pic.h - p->crop[2] - p->crop[3];
	o.stride[0] = p->pic.stride[0];
	o.stride[1] = p->pic.stride[1];
	o.stride[2] = p->pic.stride[2];
	o.plane[0] = p->pic.plane[0] + (size_t)p->crop[2] * o.stride[0] + p->crop[0];
	o.plane[1] = p->pic.plane[1] + (size_t)(p->crop[2] / 2) * o.stride[1] + p->crop[0] / 2;
	o.plane[2] = p->pic.plane[2] + (size_t)(p->crop[2] / 2) * o.stride[2] + p->crop[0] / 2;
	o.poc = p->poc;
	o.index = (int)d->out_count++;
	d->st.pictures_output++;
	logf_(d, "OUT %d poc=%d cvs=%u decode=%u %dx%d", o.index, o.poc, p->cvs, p->decode_index, o.w, o.h);
	if (d->out)
		d->out(d->user, &o);
}

/* ---- open / close ------------------------------------------------------------------------------------------------ */
hevc_dec *hevc_dec_open(const hevc_dec_opts *opts, hevc_out_fn out, void *user, hevc_err *err)
{
	hevc_dec *d = zalloc(sizeof(*d));

	if (!d) {
		hevc_fail(err, HEVC_E_MEMORY, "decoder state");
		return NULL;
	}
	if (opts)
		d->opts = *opts;
	if (d->opts.headers_only)
		d->opts.parse_only = 0;
	if (d->opts.record_dir) {
		const size_t n = strlen(d->opts.record_dir) + 1;

		d->record_dir = malloc(n);
		if (!d->record_dir) {
			free(d);
			hevc_fail(err, HEVC_E_MEMORY, "decoder state");
			return NULL;
		}
		memcpy(d->record_dir, d->opts.record_dir, n);
		d->opts.record_dir = d->record_dir;
	}
	d->out = out;
	d->user = user;
	d->first_picture = 1;
	hevc_dpb_init(&d->dpb, dpb_out, d);
	return d;
}

void hevc_dec_set_trace(hevc_dec *d, const hevc_trace *trace)
{
	d->trace = trace;
}

void hevc_dec_set_log(hevc_dec *d, void (*log)(void *user, const char *line), void *user)
{
	d->log = log;
	d->log_user = user;
}

void hevc_dec_set_rec_writer(hevc_dec *d, hevc_rec_writer w, void *user)
{
	d->recw = w;
	d->recw_user = user;
}

void hevc_dec_set_pic_done(hevc_dec *d, hevc_pic_done_fn fn, void *user)
{
	d->pic_done = fn;
	d->pic_done_user = user;
}

void hevc_dec_set_rec_limit(hevc_dec *d, size_t max_bytes)
{
	d->rec_limit = max_bytes;
}

void hevc_dec_set_pixel(hevc_dec *d, hevc_pixel_fn fn, void *user)
{
	d->pixel = fn;
	d->pixel_user = user;
}

/* ---- (leaf 1.5.1) pictures in flight -------------------------------------------------------------------------------- */
void hevc_dec_set_async(hevc_dec *d, const hevc_dec_pool *pool, void *user)
{
	if (!pool || !pool->pic_get || !pool->pic_put) {
		hevc_fail(&d->err, HEVC_E_STATE, "hevc_dec_set_async: no picture pool");
		return;
	}
	if (!d->opts.entropy_slice || d->opts.headers_only || d->opts.parse_only || d->opts.record_dir) {
		hevc_fail(&d->err, HEVC_E_STATE, "hevc_dec_set_async: needs the entropy hook, no record files, full decoding");
		return;
	}
	d->pool = *pool;
	d->pool_user = user;
	d->async = 1;
	for (int s = 0; s < HEVC_MAX_DPB; s++)
		d->slot_apic[s] = -1;
	d->outq_head = d->outq_n = 0;
}

int hevc_dec_pic_done(hevc_dec *d, void *handle, int status, const char *msg)
{
	int a;
	apic_t *p;

	for (a = 0; a < APIC_MAX && (!handle || d->apic[a].handle != handle); a++)
		;
	if (a == APIC_MAX) {
		/* (a picture the decoder gave back already, e.g. after hevc_dec_reset) */
		if (status < 0)
			hevc_fail(&d->err, status, "a picture: %s", msg ? msg : "failed");
		return d->err.code;
	}
	p = &d->apic[a];
	if (status < 0) {
		hevc_fail(&d->err, status, "picture POC %d (decode %u): %s", p->poc, p->decode_index, msg ? msg : "failed");
		p->complete = 1;
		apic_maybe_put(d, a);
		return d->err.code;
	}
	if (p->complete)
		return d->err.code;
	p->complete = 1;
	if (d->opts.check_hash && p->hash.count && !p->absent && !d->err.code) {
		const int bad = hevc_pic_hash_check(&p->hash, &p->pic);

		d->st.hash_checked++;
		if (bad) {
			d->st.hash_mismatch++;
			logf_(d, "HASH MISMATCH decode=%u poc=%d component %d", p->decode_index, p->poc, bad - 1);
		}
	}
	async_drain(d);
	apic_maybe_put(d, a);
	return d->err.code;
}

void hevc_dec_pending(const hevc_dec *d, int *incomplete, int *waiting_output)
{
	int n = 0;

	for (int a = 0; a < APIC_MAX; a++)
		n += d->apic[a].handle && !d->apic[a].complete;
	if (incomplete)
		*incomplete = n;
	if (waiting_output)
		*waiting_output = d->outq_n;
}

void hevc_dec_reset(hevc_dec *d)
{
	d->in_pic = 0;
	d->skip_pic = 0;
	for (int i = 0; i < HEVC_MAX_DPB; i++) {
		hevc_dpb_pic *p = &d->dpb.pic[i];

		p->used = p->output = p->decoding = 0;
		p->ref = HEVC_REF_UNUSED;
	}
	if (d->async) {
		for (; d->outq_n > 0; d->outq_n--) {
			d->apic[d->outq[d->outq_head]].waiting = 0;
			d->outq_head = (d->outq_head + 1) % APIC_MAX;
		}
		d->outq_head = 0;
		async_sync(d);
		for (int a = 0; a < APIC_MAX; a++)
			if (d->apic[a].handle) {
				d->apic[a].complete = 1;     /* (dropped: no hash check, no output) */
				apic_maybe_put(d, a);
			}
	}
	d->first_picture = 1;
	d->seen_irap = 0;
	d->after_eos = 0;
	d->no_rasl_output = 0;
}

int hevc_dec_reserve(hevc_dec *d, size_t max_nal)
{
	hevc_rbsp *r = &d->rbsp;
	const size_t n = max_nal + 8, ne = max_nal / 3 + 1;

	if (n > r->cap) {
		uint8_t *b = realloc(r->buf, n);

		if (!b)
			return hevc_fail(&d->err, HEVC_E_MEMORY, "RBSP buffer of %zu bytes", n);
		r->buf = b;
		r->cap = n;
	}
	if (ne > r->cap_epb) {
		uint32_t *e = realloc(r->epb, ne * sizeof(uint32_t));

		if (!e)
			return hevc_fail(&d->err, HEVC_E_MEMORY, "emulation prevention list of %zu entries", ne);
		r->epb = e;
		r->cap_epb = ne;
	}
	return HEVC_OK;
}

void hevc_dec_close(hevc_dec *d)
{
	if (!d)
		return;
	if (d->async)
		for (int a = 0; a < APIC_MAX; a++)
			if (d->apic[a].handle) {
				d->pool.pic_put(d->pool_user, d->apic[a].handle);
				d->apic[a].handle = NULL;
			}
	free_resources(d);
	for (int i = 0; i < HEVC_MAX_DPB; i++) {
		afree(d->mem[i].mem);
		free(d->mem[i].col_raw);
	}
	afree(d->grey);
	free(d->record_dir);
	hevc_rbsp_free(&d->rbsp);
	free(d);
}

const hevc_err *hevc_dec_error(const hevc_dec *d)
{
	return &d->err;
}

void hevc_dec_get_stats(const hevc_dec *d, hevc_dec_stats *st)
{
	*st = d->st;
}

/* ---- the end of a picture ------------------------------------------------------------------------------------------ */
/* (leaf 1.5.1) async: the pixel work is queued (its records are the caller's), the picture's hash SEI kept for the check
   at completion; marking and bumping as always (a bumped picture waits in the output queue) */
static int pic_finish_async(hevc_dec *d, hevc_dpb_pic *dp)
{
	const int a = d->slot_apic[d->cur_slot];
	hevc_pic *dpbp[HEVC_MAX_DPB];
	void *dph[HEVC_MAX_DPB];
	hevc_pixel_job pj;
	int ret;

	if (a < 0 || !d->pixel)
		return hevc_fail(&d->err, HEVC_E_STATE, "picture POC %d: no buffer of the caller / no pixel hook", d->cur_poc);
	for (int i = 0; i < HEVC_MAX_DPB; i++) {
		const hevc_dpb_pic *q = &d->dpb.pic[i];

		dpbp[i] = q->used && !q->decoding && q->pic.plane[0] ? (hevc_pic *)&q->pic : NULL;
		dph[i] = dpbp[i] ? async_handle(d, i) : NULL;
	}
	memset(&pj, 0, sizeof(pj));
	pj.sps = &d->act_sps;
	pj.pps = &d->act_pps;
	pj.slices = d->slices;
	pj.nslices = d->nslices;
	pj.dpb = dpbp;
	pj.cur = &dp->pic;
	pj.rec = NULL;
	pj.rec_size = 0;
	pj.decode_index = d->decode_count;
	pj.poc = d->cur_poc;
	pj.cur_handle = d->apic[a].handle;
	pj.dpb_handle = dph;
	if ((ret = d->pixel(d->pixel_user, &pj, &d->err)))
		return hevc_fail(&d->err, ret, "pixel side of picture POC %d", d->cur_poc);
	if (d->opts.check_hash && d->hash.count)
		d->apic[a].hash = d->hash;
	else
		d->apic[a].hash.count = 0;
	if (d->opts.verbose)
		logf_(d, "PIC %u poc=%d cvs=%u nal=%s types=%s%s%s slices=%d hashsei=%d (queued)", d->decode_count,
		      d->cur_poc, d->cvs, nal_name(d->cur_nal_type), d->slice_types & 4 ? "I" : "",
		      d->slice_types & 2 ? "P" : "", d->slice_types & 1 ? "B" : "", d->nslices, d->hash.count);
	d->st.pictures_decoded++;
	d->decode_count++;
	/* C.5.2.3: marking, "needed for output", additional bumping */
	hevc_dpb_after_decode(&d->dpb, d->cur_slot, d->cur_output_flag);
	async_sync(d);
	return d->err.code;
}

static int pic_finish(hevc_dec *d)
{
	hevc_dpb_pic *dp;
	const hevc_sps *s = &d->act_sps;
	const char *check = "-";
	uint64_t bins = 0;
	int ret;

	if (!d->in_pic)
		return HEVC_OK;
	d->in_pic = 0;
	if (d->skip_pic)
		return HEVC_OK;
	dp = &d->dpb.pic[d->cur_slot];
	if (d->async)
		return pic_finish_async(d, dp);
	if (!d->opts.headers_only) {
		const int col_h = (s->pic_h + 15) / 16;

		if (d->next_addr != s->pic_size_ctb)
			return hevc_fail(&d->err, HEVC_E_BITSTREAM, "picture POC %d incomplete: CTBs 0 .. %d of %d decoded",
			                 d->cur_poc, d->next_addr - 1, s->pic_size_ctb);
		if (d->rec.overflow)
			return hevc_fail(&d->err, HEVC_E_MEMORY, "records of picture POC %d: %zu bytes, buffer %zu", d->cur_poc,
			                 d->rec.pos, d->rec_cap);
		/* the 16x16 motion for TMVP of later pictures (with the entropy hook the callee wrote it) */
		if (!d->opts.entropy_slice) {
			hevc_mv_colmv_build(&d->maps, s->log2_ctb, s->pic_w_ctb, d->cur_poc, dp->pic.col, dp->pic.col_w, col_h);
			bins = d->ec.bins_ctx + d->ec.bins_bypass + d->ec.bins_term;
			d->st.bins_ctx += d->ec.bins_ctx;
			d->st.bins_bypass += d->ec.bins_bypass;
			d->st.bins_term += d->ec.bins_term;
		}
		d->st.record_bytes += d->rec.pos;
		if (d->opts.record_dir) {
			if (!d->recw)
				return hevc_fail(&d->err, HEVC_E_STATE, "record_dir set, but no record writer (hevc_dec_set_rec_writer)");
			if ((ret = d->recw(d->recw_user, d->opts.record_dir, d->decode_count, d->rec_buf, d->rec.pos)))
				return hevc_fail(&d->err, ret, "writing the records of picture %u", d->decode_count);
		}
		if (d->pic_done) {
			hevc_pic_info pi;

			pi.decode_index = d->decode_count;
			pi.poc = d->cur_poc;
			pi.nal_type = d->cur_nal_type;
			pi.slice_types = d->slice_types;
			pi.nslices = d->nslices;
			pi.slices = d->slices;
			pi.rec = d->rec_buf;
			pi.rec_size = d->rec.pos;
			pi.pic = &dp->pic;
			pi.bins_ctx = d->opts.entropy_slice ? 0 : d->ec.bins_ctx;
			pi.bins_bypass = d->opts.entropy_slice ? 0 : d->ec.bins_bypass;
			pi.bins_term = d->opts.entropy_slice ? 0 : d->ec.bins_term;
			d->pic_done(d->pic_done_user, &pi);
		}
	}
	if (!d->opts.headers_only && !d->opts.parse_only) {
		hevc_pic *dpbp[HEVC_MAX_DPB];
		hevc_recon_ctx rc;
		int sao = 0;

		for (int i = 0; i < HEVC_MAX_DPB; i++)
			dpbp[i] = d->dpb.pic[i].used && !d->dpb.pic[i].decoding ? &d->dpb.pic[i].pic : NULL;
		if (d->pixel) {
			/* the pixel side elsewhere: it writes the final samples into the picture's planes */
			hevc_pixel_job pj;

			pj.sps = s;
			pj.pps = &d->act_pps;
			pj.slices = d->slices;
			pj.nslices = d->nslices;
			pj.dpb = dpbp;
			pj.cur = &dp->pic;
			pj.rec = d->rec_buf;
			pj.rec_size = d->rec.pos;
			pj.decode_index = d->decode_count;
			pj.poc = d->cur_poc;
			if ((ret = d->pixel(d->pixel_user, &pj, &d->err)))
				return hevc_fail(&d->err, ret, "pixel side of picture POC %d", d->cur_poc);
			goto pixels_done;
		}
		d->scratch.poc = d->cur_poc;
		d->scratch.slot = d->cur_slot;
		d->scratch.col = dp->pic.col;
		d->scratch.col_w = dp->pic.col_w;
		rc.sps = s;
		rc.pps = &d->act_pps;
		rc.avail = &d->avail;
		rc.slices = d->slices;
		rc.nslices = d->nslices;
		rc.dpb = dpbp;
		rc.cur = &d->scratch;
		rc.fi = &d->fi;
		if ((ret = hevc_recon_picture(&rc, d->rec_buf, d->rec.pos, &d->err)))
			return ret;
		hevc_deblock(&d->scratch, &d->fi, s, &d->act_pps, d->slices);
		for (int i = 0; i < d->nslices; i++)
			sao |= d->slices[i].sao_luma | d->slices[i].sao_chroma;
		if (s->sao && sao)
			hevc_sao(&dp->pic, &d->scratch, &d->fi, s, &d->act_pps, d->slices, &d->avail);
		else {
			/* no SAO in the picture: the deblocked picture is the decoded picture (swap the buffers) */
			uint8_t *t = d->mem[d->cur_slot].mem;

			d->mem[d->cur_slot].mem = d->scratch_mem;
			d->scratch_mem = t;
			set_planes(&dp->pic, d->mem[d->cur_slot].mem, s->pic_w, s->pic_h);
			set_planes(&d->scratch, d->scratch_mem, s->pic_w, s->pic_h);
		}
pixels_done:
		if (d->opts.check_hash && d->hash.count) {
			const int bad = hevc_pic_hash_check(&d->hash, &dp->pic);

			d->st.hash_checked++;
			check = "ok";
			if (bad) {
				d->st.hash_mismatch++;
				check = "MISMATCH";
				logf_(d, "HASH MISMATCH decode=%u poc=%d component %d", d->decode_count, d->cur_poc, bad - 1);
			}
		}
	}
	if (d->opts.verbose) {
		char l0[200] = "", l1[200] = "";

		for (int x = 0; x < 2; x++) {
			char *o = x ? l1 : l0;
			size_t n = 0;

			for (int i = 0; i < d->slices[0].num_ref[x] && n < 180; i++)
				n += (size_t)snprintf(o + n, 200 - n, "%s%d%s", i ? "," : "", (int)d->slices[0].ref_poc[x][i],
				                      d->slices[0].ref_lt[x][i] ? "L" : "");
		}
		logf_(d, "PIC %u poc=%d cvs=%u nal=%s types=%s%s%s slices=%d L0=[%s] L1=[%s] hashsei=%d hash=%s check=%s "
		      "bins=%llu rec=%zu", d->decode_count, d->cur_poc, d->cvs, nal_name(d->cur_nal_type),
		      d->slice_types & 4 ? "I" : "", d->slice_types & 2 ? "P" : "", d->slice_types & 1 ? "B" : "",
		      d->nslices, l0, l1, d->hash.count,
		      !d->hash.count ? "none" : d->hash.type == HEVC_HASH_MD5 ? "md5" : d->hash.type == HEVC_HASH_CRC ? "crc" :
		      "checksum", check, (unsigned long long)bins, d->opts.headers_only ? (size_t)0 : d->rec.pos);
	}
	d->st.pictures_decoded++;
	d->decode_count++;
	/* C.5.2.3: marking, "needed for output", additional bumping */
	hevc_dpb_after_decode(&d->dpb, d->cur_slot, d->cur_output_flag);
	return HEVC_OK;
}

/* ---- the start of a picture --------------------------------------------------------------------------------------- */
static int pic_begin(hevc_dec *d, const hevc_nal_hdr *nh, int irap_no_rasl)
{
	const hevc_slice_hdr *sh = &d->sh;
	const hevc_pps *pps = &d->pps[sh->pps_id];
	const hevc_sps *sps = &d->sps[pps->sps_id];
	const int irap = HEVC_NAL_IS_IRAP(nh->type);
	int new_slots[HEVC_MAX_DPB], n_new = 0, slot, ret;
	hevc_dpb_pic *p;

	/* activation of the SPS (a new CVS) or the check that the CVS keeps its SPS */
	if (irap && irap_no_rasl) {
		d->act_sps = *sps;
		d->have_act_sps = 1;
	} else if (!d->have_act_sps || pps->sps_id != d->act_sps.id || memcmp(sps, &d->act_sps, sizeof(*sps)))
		return hevc_fail(&d->err, HEVC_E_BITSTREAM, "picture POC %d: SPS %d is not the active SPS of the coded video "
		                 "sequence", d->shc.poc, pps->sps_id);
	d->act_pps = *pps;
	if ((ret = hevc_pps_check(&d->act_pps, &d->act_sps, &d->err)))
		return ret;
	d->cur_poc = d->shc.poc;
	d->cur_nal_type = nh->type;
	d->cur_pps_id = sh->pps_id;
	d->cur_irap_no_rasl = irap && irap_no_rasl;
	/* 8.3.2: RPS of the picture, reference marking */
	if ((ret = hevc_dpb_rps(&d->dpb, sh, d->cur_poc, irap && irap_no_rasl, d->act_sps.log2_max_poc_lsb, &d->rps,
	                        &d->err)))
		return ret;
	/* C.5.2.2: output and removal of pictures before decoding the current picture */
	if (irap && irap_no_rasl) {
		/* NoOutputOfPriorPicsFlag: 1 for a CRA picture, else no_output_of_prior_pics_flag (the decoder does not
		   use the freedom to set it when the SPS changes) */
		const int noop = nh->type == HEVC_NAL_CRA ? 1 : sh->no_output_of_prior_pics;

		hevc_dpb_before_decode(&d->dpb, !d->first_picture, noop);
		d->cvs++;
		hevc_dpb_set_sps(&d->dpb, &d->act_sps);
		if ((ret = setup_resources(d)))
			return ret;
	} else
		hevc_dpb_before_decode(&d->dpb, 0, 0);
	if (d->async) {
		async_sync(d);                       /* (the slots C.5.2.2 emptied give their buffers back) */
		if (d->err.code)
			return d->err.code;
	}
	/* 8.3.3: unavailable reference pictures for a BLA picture or a CRA picture with NoRaslOutputFlag 1 */
	if (irap && irap_no_rasl && nh->type != HEVC_NAL_IDR_W_RADL && nh->type != HEVC_NAL_IDR_N_LP) {
		if ((ret = hevc_dpb_generate(&d->dpb, &d->rps, d->act_sps.log2_max_poc_lsb, d->cvs, new_slots, &n_new, &d->err)))
			return ret;
		for (int i = 0; i < n_new; i++) {
			hevc_dpb_pic *g = &d->dpb.pic[new_slots[i]];

			if (d->async) {
				/* the caller's grey picture (or none: only RASL pictures, which are skipped, may refer to it) */
				if ((ret = async_take(d, new_slots[i], 1, g->poc)))
					return ret;
				logf_(d, "GENERATED poc=%d %s", g->poc, g->ref == HEVC_REF_LONG ? "long-term" : "short-term");
				continue;
			}
			if ((ret = slot_prepare(d, new_slots[i])))
				return ret;
			g->pic.poc = g->poc;
			/* 8.3.3.2: every sample 1 << (BitDepth - 1), prediction mode MODE_INTRA (no TMVP motion) */
			if (d->mem[new_slots[i]].mem)
				memset(d->mem[new_slots[i]].mem, 128, pic_bytes(d->act_sps.pic_w, d->act_sps.pic_h));
			if (g->pic.col)
				memset(g->pic.col, 0, sizeof(hevc_colmv) * (size_t)g->pic.col_w * ((d->act_sps.pic_h + 15) / 16));
			logf_(d, "GENERATED poc=%d %s", g->poc, g->ref == HEVC_REF_LONG ? "long-term" : "short-term");
		}
	}
	/* the current picture's buffer */
	slot = hevc_dpb_free_slot(&d->dpb);
	if (slot < 0)
		return hevc_fail(&d->err, HEVC_E_BITSTREAM, "picture POC %d: no free picture buffer (DPB of %d pictures)",
		                 d->cur_poc, HEVC_MAX_DPB);
	for (int i = 0; i < HEVC_MAX_DPB; i++)
		if (d->dpb.pic[i].used && d->dpb.pic[i].poc == d->cur_poc)
			return hevc_fail(&d->err, HEVC_E_BITSTREAM, "two pictures with POC %d in the DPB", d->cur_poc);
	if ((ret = d->async ? async_take(d, slot, 0, d->cur_poc) : slot_prepare(d, slot)))
		return ret;
	p = &d->dpb.pic[slot];
	p->used = 1;
	p->decoding = 1;
	p->poc = d->cur_poc;
	p->ref = HEVC_REF_UNUSED;
	p->output = 0;
	p->latency = 0;
	p->cvs = d->cvs;
	p->generated = 0;
	p->decode_index = d->decode_count;
	p->nal_type = nh->type;
	p->crop[0] = d->act_sps.conf_left;
	p->crop[1] = d->act_sps.conf_right;
	p->crop[2] = d->act_sps.conf_top;
	p->crop[3] = d->act_sps.conf_bottom;
	p->pic.poc = d->cur_poc;
	d->cur_slot = slot;
	/* 8.1.3: PicOutputFlag (RASL pictures of an IRAP with NoRaslOutputFlag 1 are not decoded at all) */
	d->cur_output_flag = sh->pic_output_flag;
	/* 8.3.1: prevTid0Pic is the previous TemporalId 0 picture that is not RASL, RADL or a sub-layer non-reference
	   picture */
	if (nh->temporal_id == 0 && !HEVC_NAL_IS_RASL(nh->type) && nh->type != HEVC_NAL_RADL_N &&
	    nh->type != HEVC_NAL_RADL_R && !HEVC_NAL_IS_SLNR(nh->type))
		d->prev_tid0_poc = d->cur_poc;
	if (irap) {
		d->no_rasl_output = irap_no_rasl;
		d->seen_irap = 1;
	}
	d->first_picture = 0;
	d->after_eos = 0;
	d->in_pic = 1;
	d->skip_pic = 0;
	d->nslices = 0;
	d->next_addr = 0;
	d->last_addr = -1;
	d->slice_types = 0;
	d->sh0 = *sh;
	d->num_pic_total_curr0 = d->shc.num_pic_total_curr;
	memset(&d->hash, 0, sizeof(d->hash));
	if (!d->opts.headers_only) {
		if (!d->opts.entropy_slice) {
			hevc_ectx_new_picture(&d->ec);
			d->ec.pps = &d->act_pps;
			d->ec.cur_poc = d->cur_poc;
			d->ec.col_pic = NULL;
		}
		hevc_recw_init(&d->rec, d->rec_buf, d->rec_cap);
	}
	return HEVC_OK;
}

/* ---- one slice segment of the current picture ----------------------------------------------------------------------- */
static int same_rps(const hevc_slice_hdr *a, const hevc_slice_hdr *b)
{
	if (memcmp(&a->st_rps, &b->st_rps, sizeof(a->st_rps)) || a->num_lt != b->num_lt)
		return 0;
	for (int i = 0; i < a->num_lt; i++)
		if (a->lt_poc[i] != b->lt_poc[i] || a->lt_used[i] != b->lt_used[i] || a->lt_msb_present[i] != b->lt_msb_present[i])
			return 0;
	return 1;
}

static int slice_decode(hevc_dec *d, const hevc_nal_hdr *nh)
{
	const hevc_slice_hdr *sh = &d->sh;
	const hevc_sps *s = &d->act_sps;
	hevc_slice_ent *se;
	int ret;

	if (nh->type != d->cur_nal_type || d->shc.poc != d->cur_poc || !same_rps(sh, &d->sh0) ||
	    sh->pic_output_flag != d->sh0.pic_output_flag || sh->temporal_mvp != d->sh0.temporal_mvp)
		return hevc_fail(&d->err, HEVC_E_BITSTREAM, "slice segment at CTB %d differs from the first slice segment of "
		                 "its picture (NAL type, POC, RPS, pic_output_flag or slice_temporal_mvp_enabled_flag)",
		                 sh->segment_addr);
	/* (async: the CTB count of the slice segment before is not known yet - the caller checks it) */
	if (d->opts.headers_only || d->async ? sh->segment_addr <= d->last_addr : sh->segment_addr != d->next_addr)
		return hevc_fail(&d->err, HEVC_E_BITSTREAM, "slice segment at CTB %d, expected CTB %d", sh->segment_addr,
		                 d->opts.headers_only || d->async ? d->last_addr + 1 : d->next_addr);
	if (d->nslices >= HEVC_MAX_SLICES)
		return hevc_fail(&d->err, HEVC_E_UNSUPPORTED, "more than %d slice segments in a picture", HEVC_MAX_SLICES);
	d->last_addr = sh->segment_addr;
	se = &d->slices[d->nslices];
	memset(se, 0, sizeof(*se));
	se->type = (uint8_t)sh->type;
	se->sao_luma = (uint8_t)sh->sao_luma;
	se->sao_chroma = (uint8_t)sh->sao_chroma;
	se->deblocking_disabled = (uint8_t)sh->deblocking_disabled;
	se->beta_offset_div2 = (int8_t)sh->beta_offset_div2;
	se->tc_offset_div2 = (int8_t)sh->tc_offset_div2;
	se->lf_across_slices = (uint8_t)sh->lf_across_slices;
	se->temporal_mvp = (uint8_t)sh->temporal_mvp;
	se->collocated_from_l0 = (uint8_t)sh->collocated_from_l0;
	se->collocated_ref_idx = (uint8_t)sh->collocated_ref_idx;
	se->max_num_merge_cand = (uint8_t)sh->max_num_merge_cand;
	se->mvd_l1_zero = (uint8_t)sh->mvd_l1_zero;
	se->qp = (int8_t)sh->qp;
	/* cQpPicOffset + the slice's offset (8.6.1: qPiCb = Clip3( -QpBdOffsetC, 57, QpY + pps_cb_qp_offset +
	   slice_cb_qp_offset + CuQpOffsetCb )) */
	se->cb_qp_offset = (int8_t)(d->act_pps.cb_qp_offset + sh->cb_qp_offset);
	se->cr_qp_offset = (int8_t)(d->act_pps.cr_qp_offset + sh->cr_qp_offset);
	for (int x = 0; x < 2; x++)
		for (int i = 0; i < HEVC_MAX_REFS; i++)
			se->ref_slot[x][i] = -1;
	if (sh->type != HEVC_SLICE_I &&
	    (ret = hevc_dpb_ref_lists(&d->dpb, &d->rps, sh, d->shc.num_pic_total_curr, se, &d->err)))
		return ret;
	if (d->async)
		for (int x = 0; x < 2; x++)
			for (int i = 0; i < se->num_ref[x]; i++)
				if (async_absent(d, se->ref_slot[x][i]))
					return hevc_fail(&d->err, HEVC_E_BITSTREAM, "picture POC %d refers to the unavailable picture POC "
					                 "%d (8.3.3: only a RASL picture may)", d->cur_poc, (int)se->ref_poc[x][i]);
	/* explicit weighted prediction: weighted_pred_flag for P slices, weighted_bipred_flag for B slices */
	se->wp = (uint8_t)((sh->type == HEVC_SLICE_P && d->act_pps.weighted_pred) ||
	                   (sh->type == HEVC_SLICE_B && d->act_pps.weighted_bipred));
	se->luma_log2_wd = (uint8_t)sh->luma_log2_wd;
	se->chroma_log2_wd = (uint8_t)sh->chroma_log2_wd;
	memcpy(se->luma_w, sh->luma_w, sizeof(se->luma_w));
	memcpy(se->luma_o, sh->luma_o, sizeof(se->luma_o));
	memcpy(se->chroma_w, sh->chroma_w, sizeof(se->chroma_w));
	memcpy(se->chroma_o, sh->chroma_o, sizeof(se->chroma_o));
	se->slice_addr_rs = (uint32_t)sh->segment_addr;    /* SliceAddrRs: no dependent slice segments in version 1 */
	se->segment_addr = (uint32_t)sh->segment_addr;
	d->slice_types |= sh->type == HEVC_SLICE_I ? 4u : sh->type == HEVC_SLICE_P ? 2u : 1u;
	if (!d->opts.headers_only) {
		const hevc_pic *col = NULL;
		int col_slot = -1;

		if (sh->temporal_mvp && sh->type != HEVC_SLICE_I) {
			/* the collocated picture: RefPicList1[ collocated_ref_idx ] for a B slice with collocated_from_l0_flag 0,
			   else RefPicList0[ collocated_ref_idx ] (8.5.3.2.8) */
			const int x = sh->type == HEVC_SLICE_B && !sh->collocated_from_l0;

			col_slot = se->ref_slot[x][sh->collocated_ref_idx];
			col = &d->dpb.pic[col_slot].pic;
		}
		if (d->opts.entropy_slice) {
			hevc_entropy_job j;

			memset(&j, 0, sizeof(j));
			j.cur_handle = async_handle(d, d->cur_slot);
			j.col_handle = col ? async_handle(d, col_slot) : NULL;
			j.decode_index = d->decode_count;
			j.nal_type = d->cur_nal_type;
			j.sps = s;
			j.pps = &d->act_pps;
			j.sh = sh;
			j.slice_idx = d->nslices;
			j.slices = d->slices;
			j.data = d->rbsp.buf + sh->data_offset;
			j.size = d->rbsp.size - sh->data_offset;
			j.cur_poc = d->cur_poc;
			j.col_pic = col;
			j.cur = &d->dpb.pic[d->cur_slot].pic;
			j.rec = d->async ? NULL : &d->rec;
			if ((ret = d->opts.entropy_slice(d->opts.entropy_user, &j, &d->err)))
				return hevc_fail(&d->err, ret, "entropy side of the slice segment at CTB %d", sh->segment_addr);
			if (d->async) {
				/* (queued: its CTB count is the caller's to check) */
				d->next_addr = sh->segment_addr + 1;
				d->nslices++;
				return HEVC_OK;
			}
		} else {
			d->ec.col_pic = col;
			d->ec.cur_poc = d->cur_poc;
			if ((ret = hevc_parse_slice_data(&d->ec, sh, d->nslices, d->rbsp.buf + sh->data_offset,
			                                 d->rbsp.size - sh->data_offset, &d->err)))
				return ret;
		}
		if (se->num_ctb == 0 || sh->segment_addr + (int)se->num_ctb > s->pic_size_ctb)
			return hevc_fail(&d->err, HEVC_E_STATE, "slice segment at CTB %d: %u CTBs", sh->segment_addr, se->num_ctb);
		d->next_addr = sh->segment_addr + (int)se->num_ctb;
	}
	d->nslices++;
	return HEVC_OK;
}

/* ---- NAL units ------------------------------------------------------------------------------------------------------ */
static int slice_nal(hevc_dec *d, const uint8_t *nal, size_t size, hevc_nal_hdr *nh)
{
	const int irap = HEVC_NAL_IS_IRAP(nh->type);
	const hevc_pps *pps;
	const hevc_sps *sps;
	hevc_br b;
	int ret, no_rasl = 0, skip = 0, id;

	if ((ret = hevc_rbsp_extract(&d->rbsp, nal, size, &d->err)))
		return ret;
	if (d->trace) {
		hevc_nal_hdr h2;

		if (d->trace->begin)
			d->trace->begin(d->trace->user, "Slice Segment Header");
		if ((ret = hevc_nal_header(nal, size, d->trace, &h2, &d->err)))
			return ret;
	}
	hevc_br_init(&b, d->rbsp.buf, d->rbsp.size, d->trace, 16);
	if ((ret = hevc_sh_parse_start(&b, nh, &d->sh, &d->err)))
		return ret;
	if (d->sh.first_slice_in_pic) {
		if ((ret = pic_finish(d)))
			return ret;
	} else if (!d->in_pic) {
		if (!d->seen_irap)
			return HEVC_OK;                      /* the rest of a picture before the first IRAP picture */
		return hevc_fail(&d->err, HEVC_E_BITSTREAM, "slice segment without the first slice segment of its picture");
	}
	id = d->sh.pps_id;
	if (!d->pps_have[id] || !d->sps_have[d->pps[id].sps_id]) {
		if (!d->seen_irap) {
			/* a stream starting in the middle: nothing to decode before the parameter sets and an IRAP picture */
			logf_(d, "SKIP slice: no %s yet", d->pps_have[id] ? "SPS" : "PPS");
			return HEVC_OK;
		}
		return hevc_fail(&d->err, HEVC_E_BITSTREAM, "slice refers to PPS %d%s that was not received", id,
		                 d->pps_have[id] ? "'s SPS" : "");
	}
	if (d->pps_unsup[id].code)
		return hevc_fail(&d->err, d->pps_unsup[id].code, "%s", d->pps_unsup[id].msg);
	if (d->sps_unsup[d->pps[id].sps_id].code)
		return hevc_fail(&d->err, d->sps_unsup[d->pps[id].sps_id].code, "%s", d->sps_unsup[d->pps[id].sps_id].msg);
	pps = &d->pps[id];
	sps = &d->sps[pps->sps_id];
	if (d->sh.first_slice_in_pic) {
		/* NoRaslOutputFlag of an IRAP picture: 1 for IDR and BLA, for the first picture of the bitstream and the
		   first after an end of sequence NAL unit (HandleCraAsBlaFlag is 0) */
		no_rasl = irap && (HEVC_NAL_IS_IDR(nh->type) || (nh->type >= HEVC_NAL_BLA_W_LP && nh->type <= HEVC_NAL_BLA_N_LP) ||
		                   d->first_picture || d->after_eos);
		if (!irap && !d->seen_irap)
			skip = 1;
		else if (HEVC_NAL_IS_RASL(nh->type) && d->no_rasl_output)
			skip = 2;
	} else {
		if (!d->skip_pic && id != d->cur_pps_id)
			return hevc_fail(&d->err, HEVC_E_BITSTREAM, "slice segments of a picture refer to PPS %d and %d",
			                 d->cur_pps_id, id);
		no_rasl = d->cur_irap_no_rasl;
		skip = d->skip_pic;
	}
	d->shc.prev_tid0_poc = d->prev_tid0_poc;
	d->shc.no_rasl_output = no_rasl;
	if ((ret = hevc_sh_parse_rest(&b, nh, sps, pps, &d->rbsp, &d->shc, &d->sh, &d->err)))
		return ret;
	if (d->sh.first_slice_in_pic) {
		if (skip) {
			d->in_pic = 1;
			d->skip_pic = 1;
			d->st.pictures_skipped++;
			logf_(d, "SKIP poc=%d nal=%s (%s)", d->shc.poc, nal_name(nh->type),
			      skip == 1 ? "before the first IRAP picture" : "RASL picture of an IRAP picture with NoRaslOutputFlag 1");
			return HEVC_OK;
		}
		if ((ret = pic_begin(d, nh, no_rasl)))
			return ret;
	} else if (d->skip_pic)
		return HEVC_OK;
	return slice_decode(d, nh);
}

static int ps_nal(hevc_dec *d, const uint8_t *nal, size_t size, const hevc_nal_hdr *nh)
{
	hevc_err unsup = { 0, { 0 } };
	hevc_br b;
	int ret;

	if ((ret = hevc_rbsp_extract(&d->rbsp, nal, size, &d->err)))
		return ret;
	if (d->trace) {
		hevc_nal_hdr h2;

		if (d->trace->begin)
			d->trace->begin(d->trace->user, nh->type == HEVC_NAL_SPS ? "Sequence Parameter Set" : "Picture Parameter Set");
		if ((ret = hevc_nal_header(nal, size, d->trace, &h2, &d->err)))
			return ret;
	}
	hevc_br_init(&b, d->rbsp.buf, d->rbsp.size, d->trace, 16);
	if (nh->type == HEVC_NAL_SPS) {
		if ((ret = hevc_sps_parse(&b, &d->tmp_sps, &unsup, &d->err)))
			return ret;
		d->sps[d->tmp_sps.id] = d->tmp_sps;
		d->sps_have[d->tmp_sps.id] = 1;
		d->sps_unsup[d->tmp_sps.id] = unsup;
	} else {
		if ((ret = hevc_pps_parse(&b, &d->tmp_pps, &unsup, &d->err)))
			return ret;
		d->pps[d->tmp_pps.id] = d->tmp_pps;
		d->pps_have[d->tmp_pps.id] = 1;
		d->pps_unsup[d->tmp_pps.id] = unsup;
	}
	return HEVC_OK;
}

int hevc_dec_nal(hevc_dec *d, const uint8_t *nal, size_t size)
{
	hevc_nal_hdr nh;
	int ret;

	if (d->err.code)
		return d->err.code;
	if ((ret = hevc_nal_header(nal, size, NULL, &nh, &d->err)))
		return ret;
	if (nh.layer_id > 0)
		return HEVC_OK;                          /* version 1 decodes the base layer */
	/* the NAL unit types that start a new access unit end the current picture (7.4.2.4.4) */
	if ((nh.type >= HEVC_NAL_VPS && nh.type <= HEVC_NAL_EOB) || nh.type == HEVC_NAL_SEI_PREFIX ||
	    (nh.type >= 41 && nh.type <= 44) || (nh.type >= 48 && nh.type <= 55))
		if ((ret = pic_finish(d)))
			return ret;
	switch (nh.type) {
	case HEVC_NAL_TRAIL_N: case HEVC_NAL_TRAIL_R: case HEVC_NAL_TSA_N: case HEVC_NAL_TSA_R:
	case HEVC_NAL_STSA_N: case HEVC_NAL_STSA_R: case HEVC_NAL_RADL_N: case HEVC_NAL_RADL_R:
	case HEVC_NAL_RASL_N: case HEVC_NAL_RASL_R: case HEVC_NAL_BLA_W_LP: case HEVC_NAL_BLA_W_RADL:
	case HEVC_NAL_BLA_N_LP: case HEVC_NAL_IDR_W_RADL: case HEVC_NAL_IDR_N_LP: case HEVC_NAL_CRA:
		ret = slice_nal(d, nal, size, &nh);
		break;
	case HEVC_NAL_SPS:
	case HEVC_NAL_PPS:
		ret = ps_nal(d, nal, size, &nh);
		break;
	case HEVC_NAL_EOS:
		d->after_eos = 1;                        /* the next picture is an IRAP picture with NoRaslOutputFlag 1 */
		ret = HEVC_OK;
		break;
	case HEVC_NAL_EOB:
		/* the end of the bitstream: what follows is a new bitstream */
		hevc_dpb_flush(&d->dpb);
		if (d->async)
			async_sync(d);
		d->first_picture = 1;
		d->seen_irap = 0;
		d->after_eos = 1;
		ret = HEVC_OK;
		break;
	case HEVC_NAL_SEI_SUFFIX:
		if (d->in_pic && !d->skip_pic) {
			hevc_err serr = { 0, { 0 } };
			hevc_br b;

			if ((ret = hevc_rbsp_extract(&d->rbsp, nal, size, &d->err)))
				return ret;
			hevc_br_init(&b, d->rbsp.buf, d->rbsp.size, NULL, 16);
			if (hevc_sei_parse(&b, 1, d->act_sps.chroma_format_idc, &d->hash, &serr))
				logf_(d, "SEI ignored: %s", serr.msg);
		}
		ret = HEVC_OK;
		break;
	default:
		/* VPS (not needed for the base layer), AUD, filler data, prefix SEI, reserved and unspecified types */
		ret = HEVC_OK;
		break;
	}
	return ret;
}

/* ---- (leaf 1.5.2) what the next picture needs, its end -------------------------------------------------------------- */
int hevc_dec_peek_picture(const hevc_dec *d, const uint8_t *nal, size_t size, hevc_next_pic *np)
{
	uint8_t b[8];
	uint32_t n = 0, pos = 0, zeros = 0, lead = 0, id = 0;
	int type, irap, no_rasl, no_output = 0;
	const hevc_sps *sps;

	memset(np, 0, sizeof(*np));
	if (!d || !nal || size < 3 || (nal[0] & 0x80) || (((nal[0] & 1) << 5) | (nal[1] >> 3)))
		return 0;
	type = (nal[0] >> 1) & 63;
	if (type > HEVC_NAL_CRA || (type > HEVC_NAL_RASL_R && type < HEVC_NAL_BLA_W_LP))
		return 0;                            /* (not a slice segment hevc_dec_nal decodes) */
	/* the slice segment header's first bytes, emulation prevention bytes taken out */
	for (size_t i = 2; i < size && n < sizeof(b); i++) {
		if (zeros >= 2 && nal[i] == 3) {
			zeros = 0;
			continue;
		}
		zeros = nal[i] ? 0 : zeros + 1;
		b[n++] = nal[i];
	}
#define PEEK_BIT() (pos < 8 * n ? (uint32_t)(b[pos >> 3] >> (7 - (pos & 7))) & 1u : 0u)
	if (!PEEK_BIT())
		return 0;                            /* first_slice_segment_in_pic_flag 0 */
	pos++;
	irap = HEVC_NAL_IS_IRAP(type);
	if (irap) {
		no_output = (int)PEEK_BIT();         /* no_output_of_prior_pics_flag */
		pos++;
	}
	/* slice_pic_parameter_set_id ue(v) */
	while (pos < 8 * n && !PEEK_BIT() && lead < 16) {
		lead++;
		pos++;
	}
	if (pos >= 8 * n || lead >= 16)
		return 0;
	pos++;
	for (uint32_t k = 0; k < lead; k++, pos++) {
		if (pos >= 8 * n)
			return 0;
		id = id << 1 | PEEK_BIT();
	}
	id += (1u << lead) - 1;
#undef PEEK_BIT
	if (id >= HEVC_MAX_PPS || !d->pps_have[id] || d->pps_unsup[id].code || !d->sps_have[d->pps[id].sps_id] ||
	    d->sps_unsup[d->pps[id].sps_id].code)
		return 0;
	/* NoRaslOutputFlag as slice_nal derives it; the SPS a coded video sequence activates, else the active one */
	no_rasl = irap && (HEVC_NAL_IS_IDR(type) || (type >= HEVC_NAL_BLA_W_LP && type <= HEVC_NAL_BLA_N_LP) ||
	                   d->first_picture || d->after_eos);
	if (no_rasl)
		sps = &d->sps[d->pps[id].sps_id];
	else if (d->have_act_sps)
		sps = &d->act_sps;
	else
		return 0;
	np->w = sps->pic_w;
	np->h = sps->pic_h;
	np->dpb = sps->max_dec_pic_buffering;
	np->new_cvs = no_rasl && !d->first_picture;
	np->no_output_of_prior = type == HEVC_NAL_CRA ? 1 : no_output;
	return 1;
}

int hevc_dec_holds_for_output(const hevc_dec *d, const void *handle)
{
	if (!d || !d->async || !handle)
		return 0;
	for (int a = 0; a < APIC_MAX; a++) {
		if (d->apic[a].handle != handle)
			continue;
		if (d->apic[a].waiting)
			return 1;
		for (int s = 0; s < HEVC_MAX_DPB; s++)
			if (d->slot_apic[s] == a && d->dpb.pic[s].used && d->dpb.pic[s].output)
				return 1;
		return 0;
	}
	return 0;
}

int hevc_dec_end_picture(hevc_dec *d)
{
	if (d->err.code)
		return d->err.code;
	return pic_finish(d);
}

int hevc_dec_flush(hevc_dec *d)
{
	int ret;

	if (d->err.code)
		return d->err.code;
	if ((ret = pic_finish(d)))
		return ret;
	hevc_dpb_flush(&d->dpb);
	if (d->async)
		async_sync(d);                       /* (the pictures bumped wait in the output queue until complete) */
	d->first_picture = 1;
	d->seen_irap = 0;
	return d->err.code;
}
