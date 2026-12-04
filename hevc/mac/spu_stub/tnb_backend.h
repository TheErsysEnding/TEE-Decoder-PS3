/* TEE HEVC - the two neighbour-map backends behind plain functions (tnb_backend.c), for test_nb.c */
#ifndef TNB_BACKEND_H
#define TNB_BACKEND_H

#include "hevc.h"

#define TNB_MAX_SLICES 256

#define TNB_DECLARE(p) \
	void p##setup(int pic_w, int pic_h, int log2_ctb, int log2_min_tb, int log2_min_cb, int pml); \
	void p##slice(int slice_idx, const hevc_slice_ent *se, int first_in_pic); \
	void p##slice_end(void); \
	int p##ctb_begin(int addr, int slice_idx); \
	void p##ctb_end(void); \
	void p##f4_or(int x, int y, int w, int h, unsigned all, unsigned left, unsigned top); \
	void p##set_mvf(int x, int y, int w, int h, const hevc_mvf *mv); \
	void p##set_cu(int x, int y, int log2, unsigned depth, unsigned skip); \
	void p##set_ipm(int x, int y, int w, int h, unsigned mode); \
	void p##set_qp(int x, int y, int w, int h, unsigned qp); \
	void p##sao_put(const hevc_sao_ctb *o); \
	void p##sao_left(hevc_sao_ctb *o); \
	void p##sao_up(hevc_sao_ctb *o); \
	int p##avail_lt(int xn, int yn); \
	int p##avail_zs(int xc, int yc, int xn, int yn); \
	int p##avail_pb(int x_cb, int y_cb, int n_cb_s, int x_pb, int y_pb, int w, int h, int part, int xn, int yn); \
	unsigned p##f4(int x, int y); \
	void p##mvf(int x, int y, hevc_mvf *out); \
	unsigned p##ct_depth(int x, int y); \
	unsigned p##skip(int x, int y); \
	unsigned p##ipm(int x, int y); \
	unsigned p##qp(int x, int y); \
	int p##lf_cross(int nb_addr);

TNB_DECLARE(tnb_pic_)
TNB_DECLARE(tnb_win_)

#endif
