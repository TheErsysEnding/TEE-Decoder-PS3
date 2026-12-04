/* TEE HEVC building block - made by hevc/baustein/make_baustein.sh from hevc/common/hevc_dpb.c; do not edit here: change the
   project's file and run the script again. */
/* TEE HEVC - PPU side: RPS and reference marking (8.3.2), unavailable pictures (8.3.3), reference picture lists
 * (8.3.4), output order DPB (C.5.2) */
#include "hevc_dpb.h"

#include <string.h>

void hevc_dpb_init(hevc_dpb *d, hevc_dpb_out_fn out, void *user)
{
	memset(d->pic, 0, sizeof(d->pic));
	for (int i = 0; i < HEVC_MAX_DPB; i++)
		d->pic[i].pic.slot = i;
	d->max_num_reorder = 0;
	d->max_latency = 0;
	d->max_dec = 1;
	d->out = out;
	d->user = user;
}

void hevc_dpb_set_sps(hevc_dpb *d, const hevc_sps *sps)
{
	d->max_num_reorder = sps->max_num_reorder;
	/* 7-9: SpsMaxLatencyPictures = sps_max_num_reorder_pics + sps_max_latency_increase_plus1 - 1 */
	d->max_latency = sps->max_latency_increase_plus1 ? sps->max_num_reorder + sps->max_latency_increase_plus1 - 1 : 0;
	d->max_dec = sps->max_dec_pic_buffering;
}

int hevc_dpb_count(const hevc_dpb *d)
{
	int n = 0;

	for (int i = 0; i < HEVC_MAX_DPB; i++)
		n += d->pic[i].used;
	return n;
}

static int count_output(const hevc_dpb *d)
{
	int n = 0;

	for (int i = 0; i < HEVC_MAX_DPB; i++)
		n += d->pic[i].used && d->pic[i].output;
	return n;
}

static int latency_reached(const hevc_dpb *d)
{
	if (!d->max_latency)
		return 0;
	for (int i = 0; i < HEVC_MAX_DPB; i++)
		if (d->pic[i].used && d->pic[i].output && d->pic[i].latency >= (uint32_t)d->max_latency)
			return 1;
	return 0;
}

/* C.5.2.4 "bumping": the picture with the smallest PicOrderCntVal of those needed for output is output (cropped by
   the output function); its buffer is emptied when it is unused for reference */
static void bump(hevc_dpb *d)
{
	int best = -1;

	for (int i = 0; i < HEVC_MAX_DPB; i++)
		if (d->pic[i].used && d->pic[i].output && (best < 0 || d->pic[i].poc < d->pic[best].poc))
			best = i;
	if (best < 0)
		return;
	d->out(d->user, &d->pic[best], 0);
	d->pic[best].output = 0;
	if (d->pic[best].ref == HEVC_REF_UNUSED)
		d->pic[best].used = 0;
}

/* buffers holding a picture that is not needed for output and unused for reference are emptied */
static void remove_unused(hevc_dpb *d)
{
	for (int i = 0; i < HEVC_MAX_DPB; i++)
		if (d->pic[i].used && !d->pic[i].output && d->pic[i].ref == HEVC_REF_UNUSED && !d->pic[i].decoding)
			d->pic[i].used = 0;
}

int hevc_dpb_rps(hevc_dpb *d, const hevc_slice_hdr *sh, int poc, int irap_no_rasl, int log2_max_poc_lsb,
                 hevc_rps *r, hevc_err *err)
{
	const int max_lsb = 1 << log2_max_poc_lsb;
	uint8_t keep[HEVC_MAX_DPB] = { 0 };

	memset(r, 0, sizeof(*r));
	/* an IRAP picture with NoRaslOutputFlag 1: every reference picture in the DPB is marked unused */
	if (irap_no_rasl)
		for (int i = 0; i < HEVC_MAX_DPB; i++)
			d->pic[i].ref = HEVC_REF_UNUSED;
	/* 8-5: PocStCurrBefore, PocStCurrAfter, PocStFoll, PocLtCurr, PocLtFoll (empty for an IDR picture) */
	for (int i = 0; i < sh->st_rps.num_negative; i++) {
		const int l = sh->st_rps.used_s0[i] ? HEVC_RPS_ST_CURR_BEFORE : HEVC_RPS_ST_FOLL;

		r->poc[l][r->n[l]] = poc + sh->st_rps.delta_poc_s0[i];
		r->msb[l][r->n[l]++] = 1;
	}
	for (int i = 0; i < sh->st_rps.num_positive; i++) {
		const int l = sh->st_rps.used_s1[i] ? HEVC_RPS_ST_CURR_AFTER : HEVC_RPS_ST_FOLL;

		r->poc[l][r->n[l]] = poc + sh->st_rps.delta_poc_s1[i];
		r->msb[l][r->n[l]++] = 1;
	}
	for (int i = 0; i < sh->num_lt; i++) {
		const int l = sh->lt_used[i] ? HEVC_RPS_LT_CURR : HEVC_RPS_LT_FOLL;

		r->poc[l][r->n[l]] = sh->lt_poc[i];         /* pocLt: made full by the slice header when MSB present */
		r->msb[l][r->n[l]++] = sh->lt_msb_present[i];
	}
	for (int l = 0; l < 5; l++)
		if (r->n[l] > HEVC_MAX_REFS)
			return hevc_fail(err, HEVC_E_BITSTREAM, "RPS list %d with %d pictures", l, r->n[l]);
	/* 8-6: the long-term entries among all reference pictures (by POC, or by POC LSB without MSB) */
	for (int l = HEVC_RPS_LT_CURR; l <= HEVC_RPS_LT_FOLL; l++)
		for (int i = 0; i < r->n[l]; i++) {
			r->slot[l][i] = -1;
			for (int s = 0; s < HEVC_MAX_DPB; s++) {
				const hevc_dpb_pic *p = &d->pic[s];

				if (!p->used || p->decoding || p->ref == HEVC_REF_UNUSED)
					continue;
				if (r->msb[l][i] ? p->poc == r->poc[l][i] : (p->poc & (max_lsb - 1)) == r->poc[l][i]) {
					r->slot[l][i] = (int8_t)s;
					break;
				}
			}
		}
	/* every reference picture in RefPicSetLtCurr / RefPicSetLtFoll is marked "used for long-term reference" */
	for (int l = HEVC_RPS_LT_CURR; l <= HEVC_RPS_LT_FOLL; l++)
		for (int i = 0; i < r->n[l]; i++)
			if (r->slot[l][i] >= 0) {
				d->pic[r->slot[l][i]].ref = HEVC_REF_LONG;
				keep[r->slot[l][i]] = 1;
			}
	/* 8-7: the short-term entries among the short-term reference pictures */
	for (int l = HEVC_RPS_ST_CURR_BEFORE; l <= HEVC_RPS_ST_FOLL; l++)
		for (int i = 0; i < r->n[l]; i++) {
			r->slot[l][i] = -1;
			for (int s = 0; s < HEVC_MAX_DPB; s++) {
				const hevc_dpb_pic *p = &d->pic[s];

				if (p->used && !p->decoding && p->ref == HEVC_REF_SHORT && p->poc == r->poc[l][i]) {
					r->slot[l][i] = (int8_t)s;
					keep[s] = 1;
					break;
				}
			}
		}
	/* every reference picture not in the RPS is marked "unused for reference" */
	for (int s = 0; s < HEVC_MAX_DPB; s++)
		if (d->pic[s].used && !keep[s])
			d->pic[s].ref = HEVC_REF_UNUSED;
	/* no entry of RefPicSetStCurrBefore, RefPicSetStCurrAfter or RefPicSetLtCurr may be "no reference picture" */
	for (int l = 0; l < 5; l++) {
		if (l == HEVC_RPS_ST_FOLL || l == HEVC_RPS_LT_FOLL)
			continue;
		for (int i = 0; i < r->n[l]; i++)
			if (r->slot[l][i] < 0)
				return hevc_fail(err, HEVC_E_BITSTREAM, "picture POC %d: reference picture POC %d%s is missing", poc,
				                 r->poc[l][i], l == HEVC_RPS_LT_CURR && !r->msb[l][i] ? " (LSB)" : "");
	}
	return HEVC_OK;
}

void hevc_dpb_before_decode(hevc_dpb *d, int new_cvs_not_first, int no_output_of_prior)
{
	if (new_cvs_not_first) {
		/* C.5.2.2 for an IRAP picture with NoRaslOutputFlag 1 that is not picture 0 (all pictures are unused for
		   reference after its RPS) */
		if (no_output_of_prior) {
			for (int i = 0; i < HEVC_MAX_DPB; i++) {
				if (d->pic[i].used && d->pic[i].output)
					d->out(d->user, &d->pic[i], 1);
				d->pic[i].used = d->pic[i].output = 0;
			}
		} else {
			remove_unused(d);
			while (count_output(d))
				bump(d);
			for (int i = 0; i < HEVC_MAX_DPB; i++)
				d->pic[i].used = 0;
		}
		return;
	}
	remove_unused(d);
	for (;;) {
		const int n_out = count_output(d);

		if (n_out == 0 || !(n_out > d->max_num_reorder || latency_reached(d) || hevc_dpb_count(d) >= d->max_dec))
			break;
		bump(d);
	}
}

int hevc_dpb_free_slot(const hevc_dpb *d)
{
	for (int i = 0; i < HEVC_MAX_DPB; i++)
		if (!d->pic[i].used)
			return i;
	return -1;
}

int hevc_dpb_generate(hevc_dpb *d, hevc_rps *r, int log2_max_poc_lsb, uint32_t cvs, int new_slots[], int *n_new,
                      hevc_err *err)
{
	*n_new = 0;
	for (int l = HEVC_RPS_ST_FOLL; l <= HEVC_RPS_LT_FOLL; l += HEVC_RPS_LT_FOLL - HEVC_RPS_ST_FOLL)
		for (int i = 0; i < r->n[l]; i++) {
			hevc_dpb_pic *p;
			int s;

			if (r->slot[l][i] >= 0)
				continue;
			s = hevc_dpb_free_slot(d);
			if (s < 0)
				return hevc_fail(err, HEVC_E_BITSTREAM, "DPB full when generating the unavailable picture POC %d",
				                 r->poc[l][i]);
			p = &d->pic[s];
			memset(p->crop, 0, sizeof(p->crop));
			p->used = 1;
			/* 8.3.3.1: PicOrderCntVal = PocStFoll[ i ] / PocLtFoll[ i ] (for an LSB-only entry its
			   slice_pic_order_cnt_lsb is PocLtFoll[ i ] & ( MaxPicOrderCntLsb - 1 )) */
			p->poc = l == HEVC_RPS_LT_FOLL && !r->msb[l][i] ? r->poc[l][i] & ((1 << log2_max_poc_lsb) - 1)
			                                                : r->poc[l][i];
			p->ref = l == HEVC_RPS_ST_FOLL ? HEVC_REF_SHORT : HEVC_REF_LONG;
			p->output = 0;                           /* PicOutputFlag 0 */
			p->latency = 0;
			p->cvs = cvs;
			p->generated = 1;
			p->decoding = 0;
			p->decode_index = 0;
			p->nal_type = -1;
			p->pic.poc = p->poc;
			r->slot[l][i] = (int8_t)s;
			new_slots[(*n_new)++] = s;
		}
	return HEVC_OK;
}

void hevc_dpb_after_decode(hevc_dpb *d, int slot, int output_flag)
{
	hevc_dpb_pic *c = &d->pic[slot];

	/* C.5.2.3: the pictures waiting for output that follow the current picture in output order */
	if (output_flag)
		for (int i = 0; i < HEVC_MAX_DPB; i++)
			if (i != slot && d->pic[i].used && d->pic[i].output && d->pic[i].poc > c->poc)
				d->pic[i].latency++;
	c->decoding = 0;
	c->output = output_flag;
	c->latency = 0;
	c->ref = HEVC_REF_SHORT;
	for (;;) {
		const int n_out = count_output(d);

		if (n_out == 0 || !(n_out > d->max_num_reorder || latency_reached(d)))
			break;
		bump(d);
	}
}

void hevc_dpb_flush(hevc_dpb *d)
{
	while (count_output(d))
		bump(d);
	for (int i = 0; i < HEVC_MAX_DPB; i++)
		d->pic[i].used = d->pic[i].output = 0, d->pic[i].ref = HEVC_REF_UNUSED;
}

int hevc_dpb_ref_lists(const hevc_dpb *d, const hevc_rps *r, const hevc_slice_hdr *sh, int num_pic_total_curr,
                       hevc_slice_ent *se, hevc_err *err)
{
	/* RefPicListTemp0 / 1 (8-8, 8-10): NumRpsCurrTempListX = Max( num_ref_idx_lX_active_minus1 + 1, NumPicTotalCurr ) */
	static const int order[2][3] = {
		{ HEVC_RPS_ST_CURR_BEFORE, HEVC_RPS_ST_CURR_AFTER, HEVC_RPS_LT_CURR },
		{ HEVC_RPS_ST_CURR_AFTER, HEVC_RPS_ST_CURR_BEFORE, HEVC_RPS_LT_CURR }
	};
	const int total = r->n[HEVC_RPS_ST_CURR_BEFORE] + r->n[HEVC_RPS_ST_CURR_AFTER] + r->n[HEVC_RPS_LT_CURR];

	if (total != num_pic_total_curr || total == 0)
		return hevc_fail(err, HEVC_E_BITSTREAM, "NumPicTotalCurr %d of the slice, the picture's RPS has %d",
		                 num_pic_total_curr, total);
	for (int x = 0; x < 2; x++) {
		int8_t temp[2 * HEVC_MAX_REFS];
		uint8_t temp_lt[2 * HEVC_MAX_REFS];
		const int nact = sh->num_ref_idx[x];
		const int ntemp = nact > total ? nact : total;
		int ridx = 0;

		se->num_ref[x] = (uint8_t)nact;
		for (int i = 0; i < HEVC_MAX_REFS; i++) {
			se->ref_slot[x][i] = -1;
			se->ref_poc[x][i] = 0;
			se->ref_lt[x][i] = 0;
		}
		if (nact == 0)
			continue;
		while (ridx < ntemp)
			for (int k = 0; k < 3; k++) {
				const int l = order[x][k];

				for (int i = 0; i < r->n[l] && ridx < ntemp; i++, ridx++) {
					temp[ridx] = r->slot[l][i];
					temp_lt[ridx] = l == HEVC_RPS_LT_CURR;
				}
			}
		for (int i = 0; i < nact; i++) {
			/* 8-9 / 8-11: RefPicListX[ rIdx ] = RefPicListTempX[ list_entry_lX[ rIdx ] ] with modification */
			const int e = sh->list_mod[x] ? sh->list_entry[x][i] : i;

			if (e >= ntemp || temp[e] < 0)
				return hevc_fail(err, HEVC_E_BITSTREAM, "RefPicList%d[%d]: entry %d of %d", x, i, e, ntemp);
			se->ref_slot[x][i] = temp[e];
			se->ref_poc[x][i] = d->pic[temp[e]].poc;
			se->ref_lt[x][i] = temp_lt[e];
		}
	}
	return HEVC_OK;
}
