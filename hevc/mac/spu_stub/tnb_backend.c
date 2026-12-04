/* TEE HEVC - one neighbour-map backend of hevc/common/hevc_nb.h behind plain functions, for test_nb.c. Compiled
 * twice: without TNB_WINDOW the picture maps (functions tnb_pic_*), with TNB_WINDOW the SPU program's window maps on
 * the stand-in SPU headers of this folder (functions tnb_win_*), including the boundary state the SPU program keeps
 * between slice segments in main memory (hevc_ejob.h): stored at a slice segment's end, the window then scrambled,
 * loaded at the next slice segment's start - as on an SPE that ran other jobs in between. */
#ifdef TNB_WINDOW
#define HEVC_SPU        1
#define HEVC_NB_WINDOW  1
#define TNB(f)          tnb_win_##f
#else
#define TNB(f)          tnb_pic_##f
#endif

#include <stdlib.h>
#include <string.h>

#include "hevc_nb.h"
#include "tnb_backend.h"

#ifdef TNB_WINDOW
static hevc_nb *const nb = &hevc_nbw;
static uint8_t bnd_lmvf[sizeof(hevc_nbw.lmvf)], bnd_lf4[sizeof(hevc_nbw.lf4)];
static hevc_mvf bnd_rmvf[HEVC_NBW_N];
static uint8_t bnd_rf4[HEVC_NBW_N];
static int g_w, g_h, g_log2_ctb, g_log2_min_tb, g_pml;
#else
static hevc_nb nbp;
static hevc_nb *const nb = &nbp;
static hevc_avail av;
static hevc_picmaps maps;
static int av_ok;
static hevc_slice_ent slices[TNB_MAX_SLICES];
#endif

void TNB(setup)(int pic_w, int pic_h, int log2_ctb, int log2_min_tb, int log2_min_cb, int pml)
{
#ifdef TNB_WINDOW
	(void)log2_min_cb;
	g_w = pic_w;
	g_h = pic_h;
	g_log2_ctb = log2_ctb;
	g_log2_min_tb = log2_min_tb;
	g_pml = pml;
	memset(&hevc_nbw, 0x5A, sizeof(hevc_nbw));
#else
	hevc_sps sps;
	hevc_err err;
	const int w_ctb = (pic_w + (1 << log2_ctb) - 1) >> log2_ctb, h_ctb = (pic_h + (1 << log2_ctb) - 1) >> log2_ctb;
	const size_t w4 = (size_t)pic_w / 4, h4 = (size_t)pic_h / 4, ncb = (size_t)(pic_w >> log2_min_cb) * (pic_h >> log2_min_cb);

	if (av_ok)
		hevc_avail_free(&av);
	free(maps.mvf);
	free(maps.f4);
	free(maps.qp4);
	free(maps.ctb_slice);
	free(nb->ctb_slice_addr);
	free(nb->ct_depth);
	free(nb->skip);
	free(nb->ipm);
	free(nb->sao);
	memset(&sps, 0, sizeof(sps));
	memset(&err, 0, sizeof(err));
	sps.pic_w = pic_w;
	sps.pic_h = pic_h;
	sps.log2_ctb = log2_ctb;
	sps.log2_min_tb = log2_min_tb;
	sps.pic_w_ctb = w_ctb;
	sps.pic_h_ctb = h_ctb;
	sps.pic_size_ctb = w_ctb * h_ctb;
	av_ok = hevc_avail_init(&av, &sps, &err) == 0;
	memset(&maps, 0, sizeof(maps));
	maps.w4 = (int)w4;
	maps.h4 = (int)h4;
	maps.mvf = calloc(w4 * h4, sizeof(hevc_mvf));
	maps.f4 = calloc(w4 * h4, 1);
	maps.qp4 = calloc(w4 * h4, 1);
	maps.ctb_slice = malloc(sizeof(int16_t) * (size_t)(w_ctb * h_ctb));
	maps.slices = slices;
	memset(nb, 0, sizeof(*nb));
	nb->pic_w = pic_w;
	nb->pic_h = pic_h;
	nb->log2_ctb = log2_ctb;
	nb->pic_w_ctb = w_ctb;
	nb->w4 = (int)w4;
	nb->log2_min_cb = log2_min_cb;
	nb->w_cb = pic_w >> log2_min_cb;
	nb->pml = pml;
	nb->avail = &av;
	nb->maps = &maps;
	nb->ctb_slice_addr = malloc(sizeof(uint32_t) * (size_t)(w_ctb * h_ctb));
	nb->ct_depth = calloc(ncb, 1);
	nb->skip = calloc(ncb, 1);
	nb->ipm = calloc(w4 * h4, 1);
	nb->sao = calloc((size_t)(w_ctb * h_ctb), sizeof(hevc_sao_ctb));
	memset(nb->ctb_slice_addr, 0xFF, sizeof(uint32_t) * (size_t)(w_ctb * h_ctb));
	memset(maps.ctb_slice, 0xFF, sizeof(int16_t) * (size_t)(w_ctb * h_ctb));
#endif
}

void TNB(slice)(int slice_idx, const hevc_slice_ent *se, int first_in_pic)
{
#ifdef TNB_WINDOW
	static hevc_slice_ent cur;

	cur = *se;
	if (!first_in_pic) {
		/* another SPE (or this one after other jobs): the window is gone, the boundary state comes back */
		memset(&hevc_nbw, 0x5A, sizeof(hevc_nbw));
		memcpy(hevc_nbw.lmvf, bnd_lmvf, sizeof(bnd_lmvf));
		memcpy(hevc_nbw.lf4, bnd_lf4, sizeof(bnd_lf4));
		memcpy(hevc_nbw.rmvf, bnd_rmvf, sizeof(bnd_rmvf));
		memcpy(hevc_nbw.rf4, bnd_rf4, sizeof(bnd_rf4));
	}
	(void)slice_idx;
	hevc_nbw_slice(nb, g_w, g_h, g_log2_ctb, (g_w + (1 << g_log2_ctb) - 1) >> g_log2_ctb, g_log2_min_tb, g_pml,
	               se->slice_addr_rs, &cur);
#else
	(void)first_in_pic;
	slices[slice_idx] = *se;
	nb->slice_addr = se->slice_addr_rs;
	nb->se = &slices[slice_idx];
#endif
}

void TNB(slice_end)(void)
{
#ifdef TNB_WINDOW
	hevc_nbw_keep_right(nb);
	memcpy(bnd_lmvf, hevc_nbw.lmvf, sizeof(bnd_lmvf));
	memcpy(bnd_lf4, hevc_nbw.lf4, sizeof(bnd_lf4));
	memcpy(bnd_rmvf, hevc_nbw.rmvf, sizeof(bnd_rmvf));
	memcpy(bnd_rf4, hevc_nbw.rf4, sizeof(bnd_rf4));
#endif
}

int TNB(ctb_begin)(int addr, int slice_idx)
{
	const int w_ctb = (nb->pic_w + (1 << nb->log2_ctb) - 1) >> nb->log2_ctb;

	return hevc_nb_ctb_begin(nb, addr, addr % w_ctb, addr / w_ctb, slice_idx);
}

void TNB(ctb_end)(void)
{
	hevc_nb_ctb_end(nb);
}

void TNB(f4_or)(int x, int y, int w, int h, unsigned all, unsigned left, unsigned top)
{
	hevc_nb_f4_or(nb, x, y, w, h, all, left, top);
}

void TNB(set_mvf)(int x, int y, int w, int h, const hevc_mvf *mv)
{
	hevc_nb_set_mvf(nb, x, y, w, h, mv);
}

void TNB(set_cu)(int x, int y, int log2, unsigned depth, unsigned skip)
{
	hevc_nb_set_cu(nb, x, y, log2, depth, skip);
}

void TNB(set_ipm)(int x, int y, int w, int h, unsigned mode)
{
	hevc_nb_set_ipm(nb, x, y, w, h, mode);
}

void TNB(set_qp)(int x, int y, int w, int h, unsigned qp)
{
	hevc_nb_set_qp(nb, x, y, w, h, qp);
}

void TNB(sao_put)(const hevc_sao_ctb *o)
{
	hevc_nb_sao_put(nb, o);
}

void TNB(sao_left)(hevc_sao_ctb *o)
{
	*o = *hevc_nb_sao_left(nb);
}

void TNB(sao_up)(hevc_sao_ctb *o)
{
	*o = *hevc_nb_sao_up(nb);
}

int TNB(avail_lt)(int xn, int yn)
{
	return hevc_nb_avail_lt(nb, xn, yn);
}

int TNB(avail_zs)(int xc, int yc, int xn, int yn)
{
	return hevc_nb_avail_zs(nb, xc, yc, xn, yn);
}

int TNB(avail_pb)(int x_cb, int y_cb, int n_cb_s, int x_pb, int y_pb, int w, int h, int part, int xn, int yn)
{
	return hevc_nb_avail_pb(nb, x_cb, y_cb, n_cb_s, x_pb, y_pb, w, h, part, xn, yn);
}

unsigned TNB(f4)(int x, int y)
{
	return hevc_nb_f4(nb, x, y);
}

void TNB(mvf)(int x, int y, hevc_mvf *out)
{
	*out = *hevc_nb_mvf(nb, x, y);
}

unsigned TNB(ct_depth)(int x, int y)
{
	return hevc_nb_ct_depth(nb, x, y);
}

unsigned TNB(skip)(int x, int y)
{
	return hevc_nb_skip(nb, x, y);
}

unsigned TNB(ipm)(int x, int y)
{
	return hevc_nb_ipm(nb, x, y);
}

unsigned TNB(qp)(int x, int y)
{
	return hevc_nb_qp(nb, x, y);
}

int TNB(lf_cross)(int nb_addr)
{
	return hevc_nb_lf_cross(nb, nb_addr);
}
