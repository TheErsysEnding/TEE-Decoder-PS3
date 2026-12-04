/* TEE VP9 SPU Test, pixel SPU: libvpx's 1-D inverse transforms as SIMD, 8 side by side (one per halfword lane).
   Written by tools/gen_itx.py from the C in common/vp9_refdsp.c - do not edit. Products in 32 bits (mpyhha / mpya),
   (sum + 2^13) >> 14, stored as 16 bits like libvpx's int16 steps. Needs qh, qw, qb and itx_pk (simd_itx.h).
   (M3.6) After the full ones the partial kernels: idct16/idct32 for inputs that are zero beyond the first 4 or 8. */

/* idct4 (libvpx's idct4_c), 8 lanes */
static void itx_idct4(const qh *in, qh *out)
{
	const qh i0 = in[0];
	const qh i1 = in[1];
	const qh i2 = in[2];
	const qh i3 = in[3];
	const qw rnd = spu_splats((int)8192);
	const qb pk = itx_pk;
	const qh km15137 = spu_splats((short)-15137);
	const qh km11585 = spu_splats((short)-11585);
	const qh k6270 = spu_splats((short)6270);
	const qh k11585 = spu_splats((short)11585);
	const qh k15137 = spu_splats((short)15137);
	qh t1, t2, t3, t4, t5, t6, t7, t8;
	{ qw e, o; e = spu_mhhadd(i0, k11585, rnd); o = spu_madd(i0, k11585, rnd); e = spu_mhhadd(i2, k11585, e); o = spu_madd(i2, k11585, o); t1 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(i0, k11585, rnd); o = spu_madd(i0, k11585, rnd); e = spu_mhhadd(i2, km11585, e); o = spu_madd(i2, km11585, o); t2 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(i1, k6270, rnd); o = spu_madd(i1, k6270, rnd); e = spu_mhhadd(i3, km15137, e); o = spu_madd(i3, km15137, o); t3 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(i1, k15137, rnd); o = spu_madd(i1, k15137, rnd); e = spu_mhhadd(i3, k6270, e); o = spu_madd(i3, k6270, o); t4 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	t5 = spu_add(t1, t4);
	t6 = spu_add(t2, t3);
	t7 = spu_sub(t2, t3);
	t8 = spu_sub(t1, t4);
	out[0] = t5;
	out[1] = t6;
	out[2] = t7;
	out[3] = t8;
}

/* iadst4 (libvpx's iadst4_c), 8 lanes */
static void itx_iadst4(const qh *in, qh *out)
{
	const qh i0 = in[0];
	const qh i1 = in[1];
	const qh i2 = in[2];
	const qh i3 = in[3];
	const qw rnd = spu_splats((int)8192);
	const qb pk = itx_pk;
	const qh km15212 = spu_splats((short)-15212);
	const qh km13377 = spu_splats((short)-13377);
	const qh km5283 = spu_splats((short)-5283);
	const qh k5283 = spu_splats((short)5283);
	const qh k9929 = spu_splats((short)9929);
	const qh k13377 = spu_splats((short)13377);
	const qh k15212 = spu_splats((short)15212);
	qh t1, t2, t3, t4, t5;
	t1 = spu_sub(spu_add(i0, i3), i2);
	{ qw e, o; e = spu_mhhadd(i0, k5283, rnd); o = spu_madd(i0, k5283, rnd); e = spu_mhhadd(i1, k13377, e); o = spu_madd(i1, k13377, o); e = spu_mhhadd(i2, k15212, e); o = spu_madd(i2, k15212, o); e = spu_mhhadd(i3, k9929, e); o = spu_madd(i3, k9929, o); t2 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(i0, k9929, rnd); o = spu_madd(i0, k9929, rnd); e = spu_mhhadd(i1, k13377, e); o = spu_madd(i1, k13377, o); e = spu_mhhadd(i2, km5283, e); o = spu_madd(i2, km5283, o); e = spu_mhhadd(i3, km15212, e); o = spu_madd(i3, km15212, o); t3 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(t1, k13377, rnd); o = spu_madd(t1, k13377, rnd); t4 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(i0, k15212, rnd); o = spu_madd(i0, k15212, rnd); e = spu_mhhadd(i1, km13377, e); o = spu_madd(i1, km13377, o); e = spu_mhhadd(i2, k9929, e); o = spu_madd(i2, k9929, o); e = spu_mhhadd(i3, km5283, e); o = spu_madd(i3, km5283, o); t5 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	out[0] = t2;
	out[1] = t3;
	out[2] = t4;
	out[3] = t5;
}

/* idct8 (libvpx's idct8_c), 8 lanes */
static void itx_idct8(const qh *in, qh *out)
{
	const qh i0 = in[0];
	const qh i1 = in[1];
	const qh i2 = in[2];
	const qh i3 = in[3];
	const qh i4 = in[4];
	const qh i5 = in[5];
	const qh i6 = in[6];
	const qh i7 = in[7];
	const qw rnd = spu_splats((int)8192);
	const qb pk = itx_pk;
	const qh km16069 = spu_splats((short)-16069);
	const qh km15137 = spu_splats((short)-15137);
	const qh km11585 = spu_splats((short)-11585);
	const qh km9102 = spu_splats((short)-9102);
	const qh k3196 = spu_splats((short)3196);
	const qh k6270 = spu_splats((short)6270);
	const qh k9102 = spu_splats((short)9102);
	const qh k11585 = spu_splats((short)11585);
	const qh k13623 = spu_splats((short)13623);
	const qh k15137 = spu_splats((short)15137);
	const qh k16069 = spu_splats((short)16069);
	qh t1, t2, t3, t4, t5, t6, t7, t8, t9, t10, t11, t12, t13, t14, t15, t16, t17, t18, t19, t20, t21, t22, t23, t24, t25, t26;
	{ qw e, o; e = spu_mhhadd(i1, k3196, rnd); o = spu_madd(i1, k3196, rnd); e = spu_mhhadd(i7, km16069, e); o = spu_madd(i7, km16069, o); t1 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(i1, k16069, rnd); o = spu_madd(i1, k16069, rnd); e = spu_mhhadd(i7, k3196, e); o = spu_madd(i7, k3196, o); t2 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(i3, km9102, rnd); o = spu_madd(i3, km9102, rnd); e = spu_mhhadd(i5, k13623, e); o = spu_madd(i5, k13623, o); t3 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(i3, k13623, rnd); o = spu_madd(i3, k13623, rnd); e = spu_mhhadd(i5, k9102, e); o = spu_madd(i5, k9102, o); t4 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(i0, k11585, rnd); o = spu_madd(i0, k11585, rnd); e = spu_mhhadd(i4, k11585, e); o = spu_madd(i4, k11585, o); t5 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(i0, k11585, rnd); o = spu_madd(i0, k11585, rnd); e = spu_mhhadd(i4, km11585, e); o = spu_madd(i4, km11585, o); t6 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(i2, k6270, rnd); o = spu_madd(i2, k6270, rnd); e = spu_mhhadd(i6, km15137, e); o = spu_madd(i6, km15137, o); t7 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(i2, k15137, rnd); o = spu_madd(i2, k15137, rnd); e = spu_mhhadd(i6, k6270, e); o = spu_madd(i6, k6270, o); t8 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	t9 = spu_add(t1, t3);
	t10 = spu_sub(t1, t3);
	t11 = spu_sub(t2, t4);
	t12 = spu_add(t2, t4);
	t13 = spu_add(t5, t8);
	t14 = spu_add(t6, t7);
	t15 = spu_sub(t6, t7);
	t16 = spu_sub(t5, t8);
	{ qw e, o; e = spu_mhhadd(t10, km11585, rnd); o = spu_madd(t10, km11585, rnd); e = spu_mhhadd(t11, k11585, e); o = spu_madd(t11, k11585, o); t17 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(t10, k11585, rnd); o = spu_madd(t10, k11585, rnd); e = spu_mhhadd(t11, k11585, e); o = spu_madd(t11, k11585, o); t18 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	t19 = spu_add(t12, t13);
	t20 = spu_add(t14, t18);
	t21 = spu_add(t15, t17);
	t22 = spu_add(t16, t9);
	t23 = spu_sub(t16, t9);
	t24 = spu_sub(t15, t17);
	t25 = spu_sub(t14, t18);
	t26 = spu_sub(t13, t12);
	out[0] = t19;
	out[1] = t20;
	out[2] = t21;
	out[3] = t22;
	out[4] = t23;
	out[5] = t24;
	out[6] = t25;
	out[7] = t26;
}

/* iadst8 (libvpx's iadst8_c), 8 lanes */
static void itx_iadst8(const qh *in, qh *out)
{
	const qh i0 = in[0];
	const qh i1 = in[1];
	const qh i2 = in[2];
	const qh i3 = in[3];
	const qh i4 = in[4];
	const qh i5 = in[5];
	const qh i6 = in[6];
	const qh i7 = in[7];
	const qw rnd = spu_splats((int)8192);
	const qb pk = itx_pk;
	const qh zero = spu_splats((short)0);
	const qh km16305 = spu_splats((short)-16305);
	const qh km15679 = spu_splats((short)-15679);
	const qh km15137 = spu_splats((short)-15137);
	const qh km14449 = spu_splats((short)-14449);
	const qh km12665 = spu_splats((short)-12665);
	const qh km11585 = spu_splats((short)-11585);
	const qh km10394 = spu_splats((short)-10394);
	const qh km6270 = spu_splats((short)-6270);
	const qh km4756 = spu_splats((short)-4756);
	const qh k1606 = spu_splats((short)1606);
	const qh k4756 = spu_splats((short)4756);
	const qh k6270 = spu_splats((short)6270);
	const qh k7723 = spu_splats((short)7723);
	const qh k10394 = spu_splats((short)10394);
	const qh k11585 = spu_splats((short)11585);
	const qh k12665 = spu_splats((short)12665);
	const qh k14449 = spu_splats((short)14449);
	const qh k15137 = spu_splats((short)15137);
	const qh k15679 = spu_splats((short)15679);
	const qh k16305 = spu_splats((short)16305);
	qh t1, t2, t3, t4, t5, t6, t7, t8, t9, t10, t11, t12, t13, t14, t15, t16, t17, t18, t19, t20, t21, t22, t23, t24;
	{ qw e, o; e = spu_mhhadd(i0, k1606, rnd); o = spu_madd(i0, k1606, rnd); e = spu_mhhadd(i3, k10394, e); o = spu_madd(i3, k10394, o); e = spu_mhhadd(i4, k12665, e); o = spu_madd(i4, k12665, o); e = spu_mhhadd(i7, k16305, e); o = spu_madd(i7, k16305, o); t1 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(i0, km16305, rnd); o = spu_madd(i0, km16305, rnd); e = spu_mhhadd(i3, k12665, e); o = spu_madd(i3, k12665, o); e = spu_mhhadd(i4, km10394, e); o = spu_madd(i4, km10394, o); e = spu_mhhadd(i7, k1606, e); o = spu_madd(i7, k1606, o); t2 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(i1, k4756, rnd); o = spu_madd(i1, k4756, rnd); e = spu_mhhadd(i2, k7723, e); o = spu_madd(i2, k7723, o); e = spu_mhhadd(i5, k14449, e); o = spu_madd(i5, k14449, o); e = spu_mhhadd(i6, k15679, e); o = spu_madd(i6, k15679, o); t3 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(i1, k15679, rnd); o = spu_madd(i1, k15679, rnd); e = spu_mhhadd(i2, km14449, e); o = spu_madd(i2, km14449, o); e = spu_mhhadd(i5, k7723, e); o = spu_madd(i5, k7723, o); e = spu_mhhadd(i6, km4756, e); o = spu_madd(i6, km4756, o); t4 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(i0, k1606, rnd); o = spu_madd(i0, k1606, rnd); e = spu_mhhadd(i3, km10394, e); o = spu_madd(i3, km10394, o); e = spu_mhhadd(i4, km12665, e); o = spu_madd(i4, km12665, o); e = spu_mhhadd(i7, k16305, e); o = spu_madd(i7, k16305, o); t5 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(i0, km16305, rnd); o = spu_madd(i0, km16305, rnd); e = spu_mhhadd(i3, km12665, e); o = spu_madd(i3, km12665, o); e = spu_mhhadd(i4, k10394, e); o = spu_madd(i4, k10394, o); e = spu_mhhadd(i7, k1606, e); o = spu_madd(i7, k1606, o); t6 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(i1, km4756, rnd); o = spu_madd(i1, km4756, rnd); e = spu_mhhadd(i2, k7723, e); o = spu_madd(i2, k7723, o); e = spu_mhhadd(i5, k14449, e); o = spu_madd(i5, k14449, o); e = spu_mhhadd(i6, km15679, e); o = spu_madd(i6, km15679, o); t7 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(i1, km15679, rnd); o = spu_madd(i1, km15679, rnd); e = spu_mhhadd(i2, km14449, e); o = spu_madd(i2, km14449, o); e = spu_mhhadd(i5, k7723, e); o = spu_madd(i5, k7723, o); e = spu_mhhadd(i6, k4756, e); o = spu_madd(i6, k4756, o); t8 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	t9 = spu_add(t1, t3);
	t10 = spu_add(t2, t4);
	t11 = spu_sub(t1, t3);
	t12 = spu_sub(t2, t4);
	{ qw e, o; e = spu_mhhadd(t5, k15137, rnd); o = spu_madd(t5, k15137, rnd); e = spu_mhhadd(t6, k6270, e); o = spu_madd(t6, k6270, o); e = spu_mhhadd(t7, km6270, e); o = spu_madd(t7, km6270, o); e = spu_mhhadd(t8, k15137, e); o = spu_madd(t8, k15137, o); t13 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(t5, k6270, rnd); o = spu_madd(t5, k6270, rnd); e = spu_mhhadd(t6, km15137, e); o = spu_madd(t6, km15137, o); e = spu_mhhadd(t7, k15137, e); o = spu_madd(t7, k15137, o); e = spu_mhhadd(t8, k6270, e); o = spu_madd(t8, k6270, o); t14 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(t5, k15137, rnd); o = spu_madd(t5, k15137, rnd); e = spu_mhhadd(t6, k6270, e); o = spu_madd(t6, k6270, o); e = spu_mhhadd(t7, k6270, e); o = spu_madd(t7, k6270, o); e = spu_mhhadd(t8, km15137, e); o = spu_madd(t8, km15137, o); t15 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(t5, k6270, rnd); o = spu_madd(t5, k6270, rnd); e = spu_mhhadd(t6, km15137, e); o = spu_madd(t6, km15137, o); e = spu_mhhadd(t7, km15137, e); o = spu_madd(t7, km15137, o); e = spu_mhhadd(t8, km6270, e); o = spu_madd(t8, km6270, o); t16 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(t11, k11585, rnd); o = spu_madd(t11, k11585, rnd); e = spu_mhhadd(t12, k11585, e); o = spu_madd(t12, k11585, o); t17 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(t11, k11585, rnd); o = spu_madd(t11, k11585, rnd); e = spu_mhhadd(t12, km11585, e); o = spu_madd(t12, km11585, o); t18 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(t15, k11585, rnd); o = spu_madd(t15, k11585, rnd); e = spu_mhhadd(t16, k11585, e); o = spu_madd(t16, k11585, o); t19 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(t15, k11585, rnd); o = spu_madd(t15, k11585, rnd); e = spu_mhhadd(t16, km11585, e); o = spu_madd(t16, km11585, o); t20 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	t21 = spu_sub(zero, t13);
	t22 = spu_sub(zero, t17);
	t23 = spu_sub(zero, t20);
	t24 = spu_sub(zero, t10);
	out[0] = t9;
	out[1] = t21;
	out[2] = t19;
	out[3] = t22;
	out[4] = t18;
	out[5] = t23;
	out[6] = t14;
	out[7] = t24;
}

/* idct16 (libvpx's idct16_c), 8 lanes */
static void itx_idct16(const qh *in, qh *out)
{
	const qh i0 = in[0];
	const qh i1 = in[1];
	const qh i2 = in[2];
	const qh i3 = in[3];
	const qh i4 = in[4];
	const qh i5 = in[5];
	const qh i6 = in[6];
	const qh i7 = in[7];
	const qh i8 = in[8];
	const qh i9 = in[9];
	const qh i10 = in[10];
	const qh i11 = in[11];
	const qh i12 = in[12];
	const qh i13 = in[13];
	const qh i14 = in[14];
	const qh i15 = in[15];
	const qw rnd = spu_splats((int)8192);
	const qb pk = itx_pk;
	const qh km16305 = spu_splats((short)-16305);
	const qh km16069 = spu_splats((short)-16069);
	const qh km15137 = spu_splats((short)-15137);
	const qh km14449 = spu_splats((short)-14449);
	const qh km11585 = spu_splats((short)-11585);
	const qh km10394 = spu_splats((short)-10394);
	const qh km9102 = spu_splats((short)-9102);
	const qh km6270 = spu_splats((short)-6270);
	const qh km4756 = spu_splats((short)-4756);
	const qh k1606 = spu_splats((short)1606);
	const qh k3196 = spu_splats((short)3196);
	const qh k4756 = spu_splats((short)4756);
	const qh k6270 = spu_splats((short)6270);
	const qh k7723 = spu_splats((short)7723);
	const qh k9102 = spu_splats((short)9102);
	const qh k10394 = spu_splats((short)10394);
	const qh k11585 = spu_splats((short)11585);
	const qh k12665 = spu_splats((short)12665);
	const qh k13623 = spu_splats((short)13623);
	const qh k14449 = spu_splats((short)14449);
	const qh k15137 = spu_splats((short)15137);
	const qh k15679 = spu_splats((short)15679);
	const qh k16069 = spu_splats((short)16069);
	const qh k16305 = spu_splats((short)16305);
	qh t1, t2, t3, t4, t5, t6, t7, t8, t9, t10, t11, t12, t13, t14, t15, t16, t17, t18, t19, t20, t21, t22, t23, t24, t25, t26, t27, t28, t29, t30, t31, t32, t33, t34, t35, t36, t37, t38, t39, t40, t41, t42, t43, t44, t45, t46, t47, t48, t49, t50, t51, t52, t53, t54, t55, t56, t57, t58, t59, t60, t61, t62, t63, t64, t65, t66, t67, t68, t69, t70, t71, t72, t73, t74;
	{ qw e, o; e = spu_mhhadd(i1, k1606, rnd); o = spu_madd(i1, k1606, rnd); e = spu_mhhadd(i15, km16305, e); o = spu_madd(i15, km16305, o); t1 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(i1, k16305, rnd); o = spu_madd(i1, k16305, rnd); e = spu_mhhadd(i15, k1606, e); o = spu_madd(i15, k1606, o); t2 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(i7, km10394, rnd); o = spu_madd(i7, km10394, rnd); e = spu_mhhadd(i9, k12665, e); o = spu_madd(i9, k12665, o); t3 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(i7, k12665, rnd); o = spu_madd(i7, k12665, rnd); e = spu_mhhadd(i9, k10394, e); o = spu_madd(i9, k10394, o); t4 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(i11, km14449, rnd); o = spu_madd(i11, km14449, rnd); e = spu_mhhadd(i5, k7723, e); o = spu_madd(i5, k7723, o); t5 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(i11, k7723, rnd); o = spu_madd(i11, k7723, rnd); e = spu_mhhadd(i5, k14449, e); o = spu_madd(i5, k14449, o); t6 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(i13, k15679, rnd); o = spu_madd(i13, k15679, rnd); e = spu_mhhadd(i3, km4756, e); o = spu_madd(i3, km4756, o); t7 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(i13, k4756, rnd); o = spu_madd(i13, k4756, rnd); e = spu_mhhadd(i3, k15679, e); o = spu_madd(i3, k15679, o); t8 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(i14, km16069, rnd); o = spu_madd(i14, km16069, rnd); e = spu_mhhadd(i2, k3196, e); o = spu_madd(i2, k3196, o); t9 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(i14, k3196, rnd); o = spu_madd(i14, k3196, rnd); e = spu_mhhadd(i2, k16069, e); o = spu_madd(i2, k16069, o); t10 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(i10, k13623, rnd); o = spu_madd(i10, k13623, rnd); e = spu_mhhadd(i6, km9102, e); o = spu_madd(i6, km9102, o); t11 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(i10, k9102, rnd); o = spu_madd(i10, k9102, rnd); e = spu_mhhadd(i6, k13623, e); o = spu_madd(i6, k13623, o); t12 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	t13 = spu_add(t1, t3);
	t14 = spu_sub(t1, t3);
	t15 = spu_sub(t7, t5);
	t16 = spu_add(t5, t7);
	t17 = spu_add(t6, t8);
	t18 = spu_sub(t8, t6);
	t19 = spu_sub(t2, t4);
	t20 = spu_add(t2, t4);
	{ qw e, o; e = spu_mhhadd(i0, k11585, rnd); o = spu_madd(i0, k11585, rnd); e = spu_mhhadd(i8, k11585, e); o = spu_madd(i8, k11585, o); t21 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(i0, k11585, rnd); o = spu_madd(i0, k11585, rnd); e = spu_mhhadd(i8, km11585, e); o = spu_madd(i8, km11585, o); t22 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(i12, km15137, rnd); o = spu_madd(i12, km15137, rnd); e = spu_mhhadd(i4, k6270, e); o = spu_madd(i4, k6270, o); t23 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(i12, k6270, rnd); o = spu_madd(i12, k6270, rnd); e = spu_mhhadd(i4, k15137, e); o = spu_madd(i4, k15137, o); t24 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	t25 = spu_add(t11, t9);
	t26 = spu_sub(t9, t11);
	t27 = spu_sub(t10, t12);
	t28 = spu_add(t10, t12);
	{ qw e, o; e = spu_mhhadd(t14, km15137, rnd); o = spu_madd(t14, km15137, rnd); e = spu_mhhadd(t19, k6270, e); o = spu_madd(t19, k6270, o); t29 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(t14, k6270, rnd); o = spu_madd(t14, k6270, rnd); e = spu_mhhadd(t19, k15137, e); o = spu_madd(t19, k15137, o); t30 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(t15, km6270, rnd); o = spu_madd(t15, km6270, rnd); e = spu_mhhadd(t18, km15137, e); o = spu_madd(t18, km15137, o); t31 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(t15, km15137, rnd); o = spu_madd(t15, km15137, rnd); e = spu_mhhadd(t18, k6270, e); o = spu_madd(t18, k6270, o); t32 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	t33 = spu_add(t21, t24);
	t34 = spu_add(t22, t23);
	t35 = spu_sub(t22, t23);
	t36 = spu_sub(t21, t24);
	{ qw e, o; e = spu_mhhadd(t26, km11585, rnd); o = spu_madd(t26, km11585, rnd); e = spu_mhhadd(t27, k11585, e); o = spu_madd(t27, k11585, o); t37 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(t26, k11585, rnd); o = spu_madd(t26, k11585, rnd); e = spu_mhhadd(t27, k11585, e); o = spu_madd(t27, k11585, o); t38 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	t39 = spu_add(t13, t16);
	t40 = spu_add(t29, t31);
	t41 = spu_sub(t29, t31);
	t42 = spu_sub(t13, t16);
	t43 = spu_sub(t20, t17);
	t44 = spu_sub(t30, t32);
	t45 = spu_add(t30, t32);
	t46 = spu_add(t17, t20);
	t47 = spu_add(t28, t33);
	t48 = spu_add(t34, t38);
	t49 = spu_add(t35, t37);
	t50 = spu_add(t25, t36);
	t51 = spu_sub(t36, t25);
	t52 = spu_sub(t35, t37);
	t53 = spu_sub(t34, t38);
	t54 = spu_sub(t33, t28);
	{ qw e, o; e = spu_mhhadd(t41, km11585, rnd); o = spu_madd(t41, km11585, rnd); e = spu_mhhadd(t44, k11585, e); o = spu_madd(t44, k11585, o); t55 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(t41, k11585, rnd); o = spu_madd(t41, k11585, rnd); e = spu_mhhadd(t44, k11585, e); o = spu_madd(t44, k11585, o); t56 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(t42, km11585, rnd); o = spu_madd(t42, km11585, rnd); e = spu_mhhadd(t43, k11585, e); o = spu_madd(t43, k11585, o); t57 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(t42, k11585, rnd); o = spu_madd(t42, k11585, rnd); e = spu_mhhadd(t43, k11585, e); o = spu_madd(t43, k11585, o); t58 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	t59 = spu_add(t46, t47);
	t60 = spu_add(t45, t48);
	t61 = spu_add(t49, t56);
	t62 = spu_add(t50, t58);
	t63 = spu_add(t51, t57);
	t64 = spu_add(t52, t55);
	t65 = spu_add(t40, t53);
	t66 = spu_add(t39, t54);
	t67 = spu_sub(t54, t39);
	t68 = spu_sub(t53, t40);
	t69 = spu_sub(t52, t55);
	t70 = spu_sub(t51, t57);
	t71 = spu_sub(t50, t58);
	t72 = spu_sub(t49, t56);
	t73 = spu_sub(t48, t45);
	t74 = spu_sub(t47, t46);
	out[0] = t59;
	out[1] = t60;
	out[2] = t61;
	out[3] = t62;
	out[4] = t63;
	out[5] = t64;
	out[6] = t65;
	out[7] = t66;
	out[8] = t67;
	out[9] = t68;
	out[10] = t69;
	out[11] = t70;
	out[12] = t71;
	out[13] = t72;
	out[14] = t73;
	out[15] = t74;
}

/* iadst16 (libvpx's iadst16_c), 8 lanes */
static void itx_iadst16(const qh *in, qh *out)
{
	const qh i0 = in[0];
	const qh i1 = in[1];
	const qh i2 = in[2];
	const qh i3 = in[3];
	const qh i4 = in[4];
	const qh i5 = in[5];
	const qh i6 = in[6];
	const qh i7 = in[7];
	const qh i8 = in[8];
	const qh i9 = in[9];
	const qh i10 = in[10];
	const qh i11 = in[11];
	const qh i12 = in[12];
	const qh i13 = in[13];
	const qh i14 = in[14];
	const qh i15 = in[15];
	const qw rnd = spu_splats((int)8192);
	const qb pk = itx_pk;
	const qh zero = spu_splats((short)0);
	const qh km16364 = spu_splats((short)-16364);
	const qh km16207 = spu_splats((short)-16207);
	const qh km16069 = spu_splats((short)-16069);
	const qh km15893 = spu_splats((short)-15893);
	const qh km15426 = spu_splats((short)-15426);
	const qh km15137 = spu_splats((short)-15137);
	const qh km14811 = spu_splats((short)-14811);
	const qh km14053 = spu_splats((short)-14053);
	const qh km13623 = spu_splats((short)-13623);
	const qh km13160 = spu_splats((short)-13160);
	const qh km12140 = spu_splats((short)-12140);
	const qh km11585 = spu_splats((short)-11585);
	const qh km11003 = spu_splats((short)-11003);
	const qh km9102 = spu_splats((short)-9102);
	const qh km8423 = spu_splats((short)-8423);
	const qh km6270 = spu_splats((short)-6270);
	const qh km5520 = spu_splats((short)-5520);
	const qh km3196 = spu_splats((short)-3196);
	const qh km2404 = spu_splats((short)-2404);
	const qh k804 = spu_splats((short)804);
	const qh k2404 = spu_splats((short)2404);
	const qh k3196 = spu_splats((short)3196);
	const qh k3981 = spu_splats((short)3981);
	const qh k5520 = spu_splats((short)5520);
	const qh k6270 = spu_splats((short)6270);
	const qh k7005 = spu_splats((short)7005);
	const qh k8423 = spu_splats((short)8423);
	const qh k9102 = spu_splats((short)9102);
	const qh k9760 = spu_splats((short)9760);
	const qh k11003 = spu_splats((short)11003);
	const qh k11585 = spu_splats((short)11585);
	const qh k12140 = spu_splats((short)12140);
	const qh k13160 = spu_splats((short)13160);
	const qh k13623 = spu_splats((short)13623);
	const qh k14053 = spu_splats((short)14053);
	const qh k14811 = spu_splats((short)14811);
	const qh k15137 = spu_splats((short)15137);
	const qh k15426 = spu_splats((short)15426);
	const qh k15893 = spu_splats((short)15893);
	const qh k16069 = spu_splats((short)16069);
	const qh k16207 = spu_splats((short)16207);
	const qh k16364 = spu_splats((short)16364);
	qh t1, t2, t3, t4, t5, t6, t7, t8, t9, t10, t11, t12, t13, t14, t15, t16, t17, t18, t19, t20, t21, t22, t23, t24, t25, t26, t27, t28, t29, t30, t31, t32, t33, t34, t35, t36, t37, t38, t39, t40, t41, t42, t43, t44, t45, t46, t47, t48, t49, t50, t51, t52, t53, t54, t55, t56, t57, t58, t59, t60;
	{ qw e, o; e = spu_mhhadd(i0, k804, rnd); o = spu_madd(i0, k804, rnd); e = spu_mhhadd(i15, k16364, e); o = spu_madd(i15, k16364, o); e = spu_mhhadd(i7, k11003, e); o = spu_madd(i7, k11003, o); e = spu_mhhadd(i8, k12140, e); o = spu_madd(i8, k12140, o); t1 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(i0, km16364, rnd); o = spu_madd(i0, km16364, rnd); e = spu_mhhadd(i15, k804, e); o = spu_madd(i15, k804, o); e = spu_mhhadd(i7, k12140, e); o = spu_madd(i7, k12140, o); e = spu_mhhadd(i8, km11003, e); o = spu_madd(i8, km11003, o); t2 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(i10, k14053, rnd); o = spu_madd(i10, k14053, rnd); e = spu_mhhadd(i13, k15893, e); o = spu_madd(i13, k15893, o); e = spu_mhhadd(i2, k3981, e); o = spu_madd(i2, k3981, o); e = spu_mhhadd(i5, k8423, e); o = spu_madd(i5, k8423, o); t3 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(i10, km8423, rnd); o = spu_madd(i10, km8423, rnd); e = spu_mhhadd(i13, k3981, e); o = spu_madd(i13, k3981, o); e = spu_mhhadd(i2, km15893, e); o = spu_madd(i2, km15893, o); e = spu_mhhadd(i5, k14053, e); o = spu_madd(i5, k14053, o); t4 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(i11, k14811, rnd); o = spu_madd(i11, k14811, rnd); e = spu_mhhadd(i12, k15426, e); o = spu_madd(i12, k15426, o); e = spu_mhhadd(i3, k5520, e); o = spu_madd(i3, k5520, o); e = spu_mhhadd(i4, k7005, e); o = spu_madd(i4, k7005, o); t5 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(i11, k7005, rnd); o = spu_madd(i11, k7005, rnd); e = spu_mhhadd(i12, km5520, e); o = spu_madd(i12, km5520, o); e = spu_mhhadd(i3, k15426, e); o = spu_madd(i3, k15426, o); e = spu_mhhadd(i4, km14811, e); o = spu_madd(i4, km14811, o); t6 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(i1, k2404, rnd); o = spu_madd(i1, k2404, rnd); e = spu_mhhadd(i14, k16207, e); o = spu_madd(i14, k16207, o); e = spu_mhhadd(i6, k9760, e); o = spu_madd(i6, k9760, o); e = spu_mhhadd(i9, k13160, e); o = spu_madd(i9, k13160, o); t7 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(i1, k16207, rnd); o = spu_madd(i1, k16207, rnd); e = spu_mhhadd(i14, km2404, e); o = spu_madd(i14, km2404, o); e = spu_mhhadd(i6, km13160, e); o = spu_madd(i6, km13160, o); e = spu_mhhadd(i9, k9760, e); o = spu_madd(i9, k9760, o); t8 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(i0, k804, rnd); o = spu_madd(i0, k804, rnd); e = spu_mhhadd(i15, k16364, e); o = spu_madd(i15, k16364, o); e = spu_mhhadd(i7, km11003, e); o = spu_madd(i7, km11003, o); e = spu_mhhadd(i8, km12140, e); o = spu_madd(i8, km12140, o); t9 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(i0, km16364, rnd); o = spu_madd(i0, km16364, rnd); e = spu_mhhadd(i15, k804, e); o = spu_madd(i15, k804, o); e = spu_mhhadd(i7, km12140, e); o = spu_madd(i7, km12140, o); e = spu_mhhadd(i8, k11003, e); o = spu_madd(i8, k11003, o); t10 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(i10, km14053, rnd); o = spu_madd(i10, km14053, rnd); e = spu_mhhadd(i13, k15893, e); o = spu_madd(i13, k15893, o); e = spu_mhhadd(i2, k3981, e); o = spu_madd(i2, k3981, o); e = spu_mhhadd(i5, km8423, e); o = spu_madd(i5, km8423, o); t11 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(i10, k8423, rnd); o = spu_madd(i10, k8423, rnd); e = spu_mhhadd(i13, k3981, e); o = spu_madd(i13, k3981, o); e = spu_mhhadd(i2, km15893, e); o = spu_madd(i2, km15893, o); e = spu_mhhadd(i5, km14053, e); o = spu_madd(i5, km14053, o); t12 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(i11, k14811, rnd); o = spu_madd(i11, k14811, rnd); e = spu_mhhadd(i12, km15426, e); o = spu_madd(i12, km15426, o); e = spu_mhhadd(i3, km5520, e); o = spu_madd(i3, km5520, o); e = spu_mhhadd(i4, k7005, e); o = spu_madd(i4, k7005, o); t13 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(i11, k7005, rnd); o = spu_madd(i11, k7005, rnd); e = spu_mhhadd(i12, k5520, e); o = spu_madd(i12, k5520, o); e = spu_mhhadd(i3, km15426, e); o = spu_madd(i3, km15426, o); e = spu_mhhadd(i4, km14811, e); o = spu_madd(i4, km14811, o); t14 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(i1, km2404, rnd); o = spu_madd(i1, km2404, rnd); e = spu_mhhadd(i14, km16207, e); o = spu_madd(i14, km16207, o); e = spu_mhhadd(i6, k9760, e); o = spu_madd(i6, k9760, o); e = spu_mhhadd(i9, k13160, e); o = spu_madd(i9, k13160, o); t15 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(i1, km16207, rnd); o = spu_madd(i1, km16207, rnd); e = spu_mhhadd(i14, k2404, e); o = spu_madd(i14, k2404, o); e = spu_mhhadd(i6, km13160, e); o = spu_madd(i6, km13160, o); e = spu_mhhadd(i9, k9760, e); o = spu_madd(i9, k9760, o); t16 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	t17 = spu_add(t1, t5);
	t18 = spu_add(t2, t6);
	t19 = spu_add(t3, t7);
	t20 = spu_add(t4, t8);
	t21 = spu_sub(t1, t5);
	t22 = spu_sub(t2, t6);
	t23 = spu_sub(t3, t7);
	t24 = spu_sub(t4, t8);
	{ qw e, o; e = spu_mhhadd(t10, k3196, rnd); o = spu_madd(t10, k3196, rnd); e = spu_mhhadd(t13, km3196, e); o = spu_madd(t13, km3196, o); e = spu_mhhadd(t14, k16069, e); o = spu_madd(t14, k16069, o); e = spu_mhhadd(t9, k16069, e); o = spu_madd(t9, k16069, o); t25 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(t10, km16069, rnd); o = spu_madd(t10, km16069, rnd); e = spu_mhhadd(t13, k16069, e); o = spu_madd(t13, k16069, o); e = spu_mhhadd(t14, k3196, e); o = spu_madd(t14, k3196, o); e = spu_mhhadd(t9, k3196, e); o = spu_madd(t9, k3196, o); t26 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(t11, k9102, rnd); o = spu_madd(t11, k9102, rnd); e = spu_mhhadd(t12, k13623, e); o = spu_madd(t12, k13623, o); e = spu_mhhadd(t15, km13623, e); o = spu_madd(t15, km13623, o); e = spu_mhhadd(t16, k9102, e); o = spu_madd(t16, k9102, o); t27 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(t11, k13623, rnd); o = spu_madd(t11, k13623, rnd); e = spu_mhhadd(t12, km9102, e); o = spu_madd(t12, km9102, o); e = spu_mhhadd(t15, k9102, e); o = spu_madd(t15, k9102, o); e = spu_mhhadd(t16, k13623, e); o = spu_madd(t16, k13623, o); t28 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(t10, k3196, rnd); o = spu_madd(t10, k3196, rnd); e = spu_mhhadd(t13, k3196, e); o = spu_madd(t13, k3196, o); e = spu_mhhadd(t14, km16069, e); o = spu_madd(t14, km16069, o); e = spu_mhhadd(t9, k16069, e); o = spu_madd(t9, k16069, o); t29 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(t10, km16069, rnd); o = spu_madd(t10, km16069, rnd); e = spu_mhhadd(t13, km16069, e); o = spu_madd(t13, km16069, o); e = spu_mhhadd(t14, km3196, e); o = spu_madd(t14, km3196, o); e = spu_mhhadd(t9, k3196, e); o = spu_madd(t9, k3196, o); t30 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(t11, k9102, rnd); o = spu_madd(t11, k9102, rnd); e = spu_mhhadd(t12, k13623, e); o = spu_madd(t12, k13623, o); e = spu_mhhadd(t15, k13623, e); o = spu_madd(t15, k13623, o); e = spu_mhhadd(t16, km9102, e); o = spu_madd(t16, km9102, o); t31 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(t11, k13623, rnd); o = spu_madd(t11, k13623, rnd); e = spu_mhhadd(t12, km9102, e); o = spu_madd(t12, km9102, o); e = spu_mhhadd(t15, km9102, e); o = spu_madd(t15, km9102, o); e = spu_mhhadd(t16, km13623, e); o = spu_madd(t16, km13623, o); t32 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	t33 = spu_add(t17, t19);
	t34 = spu_add(t18, t20);
	t35 = spu_sub(t17, t19);
	t36 = spu_sub(t18, t20);
	{ qw e, o; e = spu_mhhadd(t21, k15137, rnd); o = spu_madd(t21, k15137, rnd); e = spu_mhhadd(t22, k6270, e); o = spu_madd(t22, k6270, o); e = spu_mhhadd(t23, km6270, e); o = spu_madd(t23, km6270, o); e = spu_mhhadd(t24, k15137, e); o = spu_madd(t24, k15137, o); t37 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(t21, k6270, rnd); o = spu_madd(t21, k6270, rnd); e = spu_mhhadd(t22, km15137, e); o = spu_madd(t22, km15137, o); e = spu_mhhadd(t23, k15137, e); o = spu_madd(t23, k15137, o); e = spu_mhhadd(t24, k6270, e); o = spu_madd(t24, k6270, o); t38 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(t21, k15137, rnd); o = spu_madd(t21, k15137, rnd); e = spu_mhhadd(t22, k6270, e); o = spu_madd(t22, k6270, o); e = spu_mhhadd(t23, k6270, e); o = spu_madd(t23, k6270, o); e = spu_mhhadd(t24, km15137, e); o = spu_madd(t24, km15137, o); t39 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(t21, k6270, rnd); o = spu_madd(t21, k6270, rnd); e = spu_mhhadd(t22, km15137, e); o = spu_madd(t22, km15137, o); e = spu_mhhadd(t23, km15137, e); o = spu_madd(t23, km15137, o); e = spu_mhhadd(t24, km6270, e); o = spu_madd(t24, km6270, o); t40 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	t41 = spu_add(t25, t27);
	t42 = spu_add(t26, t28);
	t43 = spu_sub(t25, t27);
	t44 = spu_sub(t26, t28);
	{ qw e, o; e = spu_mhhadd(t29, k15137, rnd); o = spu_madd(t29, k15137, rnd); e = spu_mhhadd(t30, k6270, e); o = spu_madd(t30, k6270, o); e = spu_mhhadd(t31, km6270, e); o = spu_madd(t31, km6270, o); e = spu_mhhadd(t32, k15137, e); o = spu_madd(t32, k15137, o); t45 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(t29, k6270, rnd); o = spu_madd(t29, k6270, rnd); e = spu_mhhadd(t30, km15137, e); o = spu_madd(t30, km15137, o); e = spu_mhhadd(t31, k15137, e); o = spu_madd(t31, k15137, o); e = spu_mhhadd(t32, k6270, e); o = spu_madd(t32, k6270, o); t46 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(t29, k15137, rnd); o = spu_madd(t29, k15137, rnd); e = spu_mhhadd(t30, k6270, e); o = spu_madd(t30, k6270, o); e = spu_mhhadd(t31, k6270, e); o = spu_madd(t31, k6270, o); e = spu_mhhadd(t32, km15137, e); o = spu_madd(t32, km15137, o); t47 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(t29, k6270, rnd); o = spu_madd(t29, k6270, rnd); e = spu_mhhadd(t30, km15137, e); o = spu_madd(t30, km15137, o); e = spu_mhhadd(t31, km15137, e); o = spu_madd(t31, km15137, o); e = spu_mhhadd(t32, km6270, e); o = spu_madd(t32, km6270, o); t48 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(t35, km11585, rnd); o = spu_madd(t35, km11585, rnd); e = spu_mhhadd(t36, km11585, e); o = spu_madd(t36, km11585, o); t49 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(t35, k11585, rnd); o = spu_madd(t35, k11585, rnd); e = spu_mhhadd(t36, km11585, e); o = spu_madd(t36, km11585, o); t50 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(t39, k11585, rnd); o = spu_madd(t39, k11585, rnd); e = spu_mhhadd(t40, k11585, e); o = spu_madd(t40, k11585, o); t51 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(t39, km11585, rnd); o = spu_madd(t39, km11585, rnd); e = spu_mhhadd(t40, k11585, e); o = spu_madd(t40, k11585, o); t52 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(t43, k11585, rnd); o = spu_madd(t43, k11585, rnd); e = spu_mhhadd(t44, k11585, e); o = spu_madd(t44, k11585, o); t53 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(t43, km11585, rnd); o = spu_madd(t43, km11585, rnd); e = spu_mhhadd(t44, k11585, e); o = spu_madd(t44, k11585, o); t54 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(t47, km11585, rnd); o = spu_madd(t47, km11585, rnd); e = spu_mhhadd(t48, km11585, e); o = spu_madd(t48, km11585, o); t55 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(t47, k11585, rnd); o = spu_madd(t47, k11585, rnd); e = spu_mhhadd(t48, km11585, e); o = spu_madd(t48, km11585, o); t56 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	t57 = spu_sub(zero, t41);
	t58 = spu_sub(zero, t37);
	t59 = spu_sub(zero, t46);
	t60 = spu_sub(zero, t34);
	out[0] = t33;
	out[1] = t57;
	out[2] = t45;
	out[3] = t58;
	out[4] = t51;
	out[5] = t55;
	out[6] = t53;
	out[7] = t49;
	out[8] = t50;
	out[9] = t54;
	out[10] = t56;
	out[11] = t52;
	out[12] = t38;
	out[13] = t59;
	out[14] = t42;
	out[15] = t60;
}

/* idct32 (libvpx's idct32_c), 8 lanes */
static void itx_idct32(const qh *in, qh *out)
{
	const qh i0 = in[0];
	const qh i1 = in[1];
	const qh i2 = in[2];
	const qh i3 = in[3];
	const qh i4 = in[4];
	const qh i5 = in[5];
	const qh i6 = in[6];
	const qh i7 = in[7];
	const qh i8 = in[8];
	const qh i9 = in[9];
	const qh i10 = in[10];
	const qh i11 = in[11];
	const qh i12 = in[12];
	const qh i13 = in[13];
	const qh i14 = in[14];
	const qh i15 = in[15];
	const qh i16 = in[16];
	const qh i17 = in[17];
	const qh i18 = in[18];
	const qh i19 = in[19];
	const qh i20 = in[20];
	const qh i21 = in[21];
	const qh i22 = in[22];
	const qh i23 = in[23];
	const qh i24 = in[24];
	const qh i25 = in[25];
	const qh i26 = in[26];
	const qh i27 = in[27];
	const qh i28 = in[28];
	const qh i29 = in[29];
	const qh i30 = in[30];
	const qh i31 = in[31];
	const qw rnd = spu_splats((int)8192);
	const qb pk = itx_pk;
	const qh km16364 = spu_splats((short)-16364);
	const qh km16305 = spu_splats((short)-16305);
	const qh km16069 = spu_splats((short)-16069);
	const qh km15893 = spu_splats((short)-15893);
	const qh km15137 = spu_splats((short)-15137);
	const qh km14811 = spu_splats((short)-14811);
	const qh km14449 = spu_splats((short)-14449);
	const qh km13623 = spu_splats((short)-13623);
	const qh km13160 = spu_splats((short)-13160);
	const qh km11585 = spu_splats((short)-11585);
	const qh km11003 = spu_splats((short)-11003);
	const qh km10394 = spu_splats((short)-10394);
	const qh km9102 = spu_splats((short)-9102);
	const qh km8423 = spu_splats((short)-8423);
	const qh km6270 = spu_splats((short)-6270);
	const qh km5520 = spu_splats((short)-5520);
	const qh km4756 = spu_splats((short)-4756);
	const qh km3196 = spu_splats((short)-3196);
	const qh km2404 = spu_splats((short)-2404);
	const qh k804 = spu_splats((short)804);
	const qh k1606 = spu_splats((short)1606);
	const qh k2404 = spu_splats((short)2404);
	const qh k3196 = spu_splats((short)3196);
	const qh k3981 = spu_splats((short)3981);
	const qh k4756 = spu_splats((short)4756);
	const qh k5520 = spu_splats((short)5520);
	const qh k6270 = spu_splats((short)6270);
	const qh k7005 = spu_splats((short)7005);
	const qh k7723 = spu_splats((short)7723);
	const qh k8423 = spu_splats((short)8423);
	const qh k9102 = spu_splats((short)9102);
	const qh k9760 = spu_splats((short)9760);
	const qh k10394 = spu_splats((short)10394);
	const qh k11003 = spu_splats((short)11003);
	const qh k11585 = spu_splats((short)11585);
	const qh k12140 = spu_splats((short)12140);
	const qh k12665 = spu_splats((short)12665);
	const qh k13160 = spu_splats((short)13160);
	const qh k13623 = spu_splats((short)13623);
	const qh k14053 = spu_splats((short)14053);
	const qh k14449 = spu_splats((short)14449);
	const qh k14811 = spu_splats((short)14811);
	const qh k15137 = spu_splats((short)15137);
	const qh k15426 = spu_splats((short)15426);
	const qh k15679 = spu_splats((short)15679);
	const qh k15893 = spu_splats((short)15893);
	const qh k16069 = spu_splats((short)16069);
	const qh k16207 = spu_splats((short)16207);
	const qh k16305 = spu_splats((short)16305);
	const qh k16364 = spu_splats((short)16364);
	qh t1, t2, t3, t4, t5, t6, t7, t8, t9, t10, t11, t12, t13, t14, t15, t16, t17, t18, t19, t20, t21, t22, t23, t24, t25, t26, t27, t28, t29, t30, t31, t32, t33, t34, t35, t36, t37, t38, t39, t40, t41, t42, t43, t44, t45, t46, t47, t48, t49, t50, t51, t52, t53, t54, t55, t56, t57, t58, t59, t60, t61, t62, t63, t64, t65, t66, t67, t68, t69, t70, t71, t72, t73, t74, t75, t76, t77, t78, t79, t80, t81, t82, t83, t84, t85, t86, t87, t88, t89, t90, t91, t92, t93, t94, t95, t96, t97, t98, t99, t100, t101, t102, t103, t104, t105, t106, t107, t108, t109, t110, t111, t112, t113, t114, t115, t116, t117, t118, t119, t120, t121, t122, t123, t124, t125, t126, t127, t128, t129, t130, t131, t132, t133, t134, t135, t136, t137, t138, t139, t140, t141, t142, t143, t144, t145, t146, t147, t148, t149, t150, t151, t152, t153, t154, t155, t156, t157, t158, t159, t160, t161, t162, t163, t164, t165, t166, t167, t168, t169, t170, t171, t172, t173, t174, t175, t176, t177, t178, t179, t180, t181, t182, t183, t184, t185, t186, t187, t188, t189, t190, t191, t192, t193, t194;
	{ qw e, o; e = spu_mhhadd(i1, k804, rnd); o = spu_madd(i1, k804, rnd); e = spu_mhhadd(i31, km16364, e); o = spu_madd(i31, km16364, o); t1 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(i1, k16364, rnd); o = spu_madd(i1, k16364, rnd); e = spu_mhhadd(i31, k804, e); o = spu_madd(i31, k804, o); t2 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(i15, km11003, rnd); o = spu_madd(i15, km11003, rnd); e = spu_mhhadd(i17, k12140, e); o = spu_madd(i17, k12140, o); t3 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(i15, k12140, rnd); o = spu_madd(i15, k12140, rnd); e = spu_mhhadd(i17, k11003, e); o = spu_madd(i17, k11003, o); t4 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(i23, km14811, rnd); o = spu_madd(i23, km14811, rnd); e = spu_mhhadd(i9, k7005, e); o = spu_madd(i9, k7005, o); t5 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(i23, k7005, rnd); o = spu_madd(i23, k7005, rnd); e = spu_mhhadd(i9, k14811, e); o = spu_madd(i9, k14811, o); t6 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(i25, k15426, rnd); o = spu_madd(i25, k15426, rnd); e = spu_mhhadd(i7, km5520, e); o = spu_madd(i7, km5520, o); t7 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(i25, k5520, rnd); o = spu_madd(i25, k5520, rnd); e = spu_mhhadd(i7, k15426, e); o = spu_madd(i7, k15426, o); t8 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(i27, km15893, rnd); o = spu_madd(i27, km15893, rnd); e = spu_mhhadd(i5, k3981, e); o = spu_madd(i5, k3981, o); t9 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(i27, k3981, rnd); o = spu_madd(i27, k3981, rnd); e = spu_mhhadd(i5, k15893, e); o = spu_madd(i5, k15893, o); t10 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(i11, km8423, rnd); o = spu_madd(i11, km8423, rnd); e = spu_mhhadd(i21, k14053, e); o = spu_madd(i21, k14053, o); t11 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(i11, k14053, rnd); o = spu_madd(i11, k14053, rnd); e = spu_mhhadd(i21, k8423, e); o = spu_madd(i21, k8423, o); t12 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(i13, k9760, rnd); o = spu_madd(i13, k9760, rnd); e = spu_mhhadd(i19, km13160, e); o = spu_madd(i19, km13160, o); t13 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(i13, k13160, rnd); o = spu_madd(i13, k13160, rnd); e = spu_mhhadd(i19, k9760, e); o = spu_madd(i19, k9760, o); t14 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(i29, k16207, rnd); o = spu_madd(i29, k16207, rnd); e = spu_mhhadd(i3, km2404, e); o = spu_madd(i3, km2404, o); t15 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(i29, k2404, rnd); o = spu_madd(i29, k2404, rnd); e = spu_mhhadd(i3, k16207, e); o = spu_madd(i3, k16207, o); t16 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(i2, k1606, rnd); o = spu_madd(i2, k1606, rnd); e = spu_mhhadd(i30, km16305, e); o = spu_madd(i30, km16305, o); t17 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(i2, k16305, rnd); o = spu_madd(i2, k16305, rnd); e = spu_mhhadd(i30, k1606, e); o = spu_madd(i30, k1606, o); t18 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(i14, km10394, rnd); o = spu_madd(i14, km10394, rnd); e = spu_mhhadd(i18, k12665, e); o = spu_madd(i18, k12665, o); t19 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(i14, k12665, rnd); o = spu_madd(i14, k12665, rnd); e = spu_mhhadd(i18, k10394, e); o = spu_madd(i18, k10394, o); t20 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(i10, k7723, rnd); o = spu_madd(i10, k7723, rnd); e = spu_mhhadd(i22, km14449, e); o = spu_madd(i22, km14449, o); t21 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(i10, k14449, rnd); o = spu_madd(i10, k14449, rnd); e = spu_mhhadd(i22, k7723, e); o = spu_madd(i22, k7723, o); t22 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(i26, k15679, rnd); o = spu_madd(i26, k15679, rnd); e = spu_mhhadd(i6, km4756, e); o = spu_madd(i6, km4756, o); t23 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(i26, k4756, rnd); o = spu_madd(i26, k4756, rnd); e = spu_mhhadd(i6, k15679, e); o = spu_madd(i6, k15679, o); t24 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	t25 = spu_add(t1, t3);
	t26 = spu_sub(t1, t3);
	t27 = spu_sub(t7, t5);
	t28 = spu_add(t5, t7);
	t29 = spu_add(t11, t9);
	t30 = spu_sub(t9, t11);
	t31 = spu_sub(t15, t13);
	t32 = spu_add(t13, t15);
	t33 = spu_add(t14, t16);
	t34 = spu_sub(t16, t14);
	t35 = spu_sub(t10, t12);
	t36 = spu_add(t10, t12);
	t37 = spu_add(t6, t8);
	t38 = spu_sub(t8, t6);
	t39 = spu_sub(t2, t4);
	t40 = spu_add(t2, t4);
	{ qw e, o; e = spu_mhhadd(i28, km16069, rnd); o = spu_madd(i28, km16069, rnd); e = spu_mhhadd(i4, k3196, e); o = spu_madd(i4, k3196, o); t41 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(i28, k3196, rnd); o = spu_madd(i28, k3196, rnd); e = spu_mhhadd(i4, k16069, e); o = spu_madd(i4, k16069, o); t42 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(i12, km9102, rnd); o = spu_madd(i12, km9102, rnd); e = spu_mhhadd(i20, k13623, e); o = spu_madd(i20, k13623, o); t43 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(i12, k13623, rnd); o = spu_madd(i12, k13623, rnd); e = spu_mhhadd(i20, k9102, e); o = spu_madd(i20, k9102, o); t44 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	t45 = spu_add(t17, t19);
	t46 = spu_sub(t17, t19);
	t47 = spu_sub(t23, t21);
	t48 = spu_add(t21, t23);
	t49 = spu_add(t22, t24);
	t50 = spu_sub(t24, t22);
	t51 = spu_sub(t18, t20);
	t52 = spu_add(t18, t20);
	{ qw e, o; e = spu_mhhadd(t26, km16069, rnd); o = spu_madd(t26, km16069, rnd); e = spu_mhhadd(t39, k3196, e); o = spu_madd(t39, k3196, o); t53 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(t26, k3196, rnd); o = spu_madd(t26, k3196, rnd); e = spu_mhhadd(t39, k16069, e); o = spu_madd(t39, k16069, o); t54 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(t27, km3196, rnd); o = spu_madd(t27, km3196, rnd); e = spu_mhhadd(t38, km16069, e); o = spu_madd(t38, km16069, o); t55 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(t27, km16069, rnd); o = spu_madd(t27, km16069, rnd); e = spu_mhhadd(t38, k3196, e); o = spu_madd(t38, k3196, o); t56 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(t30, km9102, rnd); o = spu_madd(t30, km9102, rnd); e = spu_mhhadd(t35, k13623, e); o = spu_madd(t35, k13623, o); t57 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(t30, k13623, rnd); o = spu_madd(t30, k13623, rnd); e = spu_mhhadd(t35, k9102, e); o = spu_madd(t35, k9102, o); t58 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(t31, km13623, rnd); o = spu_madd(t31, km13623, rnd); e = spu_mhhadd(t34, km9102, e); o = spu_madd(t34, km9102, o); t59 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(t31, km9102, rnd); o = spu_madd(t31, km9102, rnd); e = spu_mhhadd(t34, k13623, e); o = spu_madd(t34, k13623, o); t60 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(i0, k11585, rnd); o = spu_madd(i0, k11585, rnd); e = spu_mhhadd(i16, k11585, e); o = spu_madd(i16, k11585, o); t61 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(i0, k11585, rnd); o = spu_madd(i0, k11585, rnd); e = spu_mhhadd(i16, km11585, e); o = spu_madd(i16, km11585, o); t62 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(i24, km15137, rnd); o = spu_madd(i24, km15137, rnd); e = spu_mhhadd(i8, k6270, e); o = spu_madd(i8, k6270, o); t63 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(i24, k6270, rnd); o = spu_madd(i24, k6270, rnd); e = spu_mhhadd(i8, k15137, e); o = spu_madd(i8, k15137, o); t64 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	t65 = spu_add(t41, t43);
	t66 = spu_sub(t41, t43);
	t67 = spu_sub(t42, t44);
	t68 = spu_add(t42, t44);
	{ qw e, o; e = spu_mhhadd(t46, km15137, rnd); o = spu_madd(t46, km15137, rnd); e = spu_mhhadd(t51, k6270, e); o = spu_madd(t51, k6270, o); t69 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(t46, k6270, rnd); o = spu_madd(t46, k6270, rnd); e = spu_mhhadd(t51, k15137, e); o = spu_madd(t51, k15137, o); t70 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(t47, km6270, rnd); o = spu_madd(t47, km6270, rnd); e = spu_mhhadd(t50, km15137, e); o = spu_madd(t50, km15137, o); t71 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(t47, km15137, rnd); o = spu_madd(t47, km15137, rnd); e = spu_mhhadd(t50, k6270, e); o = spu_madd(t50, k6270, o); t72 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	t73 = spu_add(t25, t28);
	t74 = spu_add(t53, t55);
	t75 = spu_sub(t53, t55);
	t76 = spu_sub(t25, t28);
	t77 = spu_sub(t32, t29);
	t78 = spu_sub(t59, t57);
	t79 = spu_add(t57, t59);
	t80 = spu_add(t29, t32);
	t81 = spu_add(t33, t36);
	t82 = spu_add(t58, t60);
	t83 = spu_sub(t60, t58);
	t84 = spu_sub(t33, t36);
	t85 = spu_sub(t40, t37);
	t86 = spu_sub(t54, t56);
	t87 = spu_add(t54, t56);
	t88 = spu_add(t37, t40);
	t89 = spu_add(t61, t64);
	t90 = spu_add(t62, t63);
	t91 = spu_sub(t62, t63);
	t92 = spu_sub(t61, t64);
	{ qw e, o; e = spu_mhhadd(t66, km11585, rnd); o = spu_madd(t66, km11585, rnd); e = spu_mhhadd(t67, k11585, e); o = spu_madd(t67, k11585, o); t93 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(t66, k11585, rnd); o = spu_madd(t66, k11585, rnd); e = spu_mhhadd(t67, k11585, e); o = spu_madd(t67, k11585, o); t94 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	t95 = spu_add(t45, t48);
	t96 = spu_add(t69, t71);
	t97 = spu_sub(t69, t71);
	t98 = spu_sub(t45, t48);
	t99 = spu_sub(t52, t49);
	t100 = spu_sub(t70, t72);
	t101 = spu_add(t70, t72);
	t102 = spu_add(t49, t52);
	{ qw e, o; e = spu_mhhadd(t75, km15137, rnd); o = spu_madd(t75, km15137, rnd); e = spu_mhhadd(t86, k6270, e); o = spu_madd(t86, k6270, o); t103 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(t75, k6270, rnd); o = spu_madd(t75, k6270, rnd); e = spu_mhhadd(t86, k15137, e); o = spu_madd(t86, k15137, o); t104 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(t76, km15137, rnd); o = spu_madd(t76, km15137, rnd); e = spu_mhhadd(t85, k6270, e); o = spu_madd(t85, k6270, o); t105 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(t76, k6270, rnd); o = spu_madd(t76, k6270, rnd); e = spu_mhhadd(t85, k15137, e); o = spu_madd(t85, k15137, o); t106 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(t77, km6270, rnd); o = spu_madd(t77, km6270, rnd); e = spu_mhhadd(t84, km15137, e); o = spu_madd(t84, km15137, o); t107 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(t77, km15137, rnd); o = spu_madd(t77, km15137, rnd); e = spu_mhhadd(t84, k6270, e); o = spu_madd(t84, k6270, o); t108 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(t78, km6270, rnd); o = spu_madd(t78, km6270, rnd); e = spu_mhhadd(t83, km15137, e); o = spu_madd(t83, km15137, o); t109 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(t78, km15137, rnd); o = spu_madd(t78, km15137, rnd); e = spu_mhhadd(t83, k6270, e); o = spu_madd(t83, k6270, o); t110 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	t111 = spu_add(t68, t89);
	t112 = spu_add(t90, t94);
	t113 = spu_add(t91, t93);
	t114 = spu_add(t65, t92);
	t115 = spu_sub(t92, t65);
	t116 = spu_sub(t91, t93);
	t117 = spu_sub(t90, t94);
	t118 = spu_sub(t89, t68);
	{ qw e, o; e = spu_mhhadd(t100, k11585, rnd); o = spu_madd(t100, k11585, rnd); e = spu_mhhadd(t97, km11585, e); o = spu_madd(t97, km11585, o); t119 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(t100, k11585, rnd); o = spu_madd(t100, k11585, rnd); e = spu_mhhadd(t97, k11585, e); o = spu_madd(t97, k11585, o); t120 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(t98, km11585, rnd); o = spu_madd(t98, km11585, rnd); e = spu_mhhadd(t99, k11585, e); o = spu_madd(t99, k11585, o); t121 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(t98, k11585, rnd); o = spu_madd(t98, k11585, rnd); e = spu_mhhadd(t99, k11585, e); o = spu_madd(t99, k11585, o); t122 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	t123 = spu_add(t73, t80);
	t124 = spu_add(t74, t79);
	t125 = spu_add(t103, t109);
	t126 = spu_add(t105, t107);
	t127 = spu_sub(t105, t107);
	t128 = spu_sub(t103, t109);
	t129 = spu_sub(t74, t79);
	t130 = spu_sub(t73, t80);
	t131 = spu_sub(t88, t81);
	t132 = spu_sub(t87, t82);
	t133 = spu_sub(t104, t110);
	t134 = spu_sub(t106, t108);
	t135 = spu_add(t106, t108);
	t136 = spu_add(t104, t110);
	t137 = spu_add(t82, t87);
	t138 = spu_add(t81, t88);
	t139 = spu_add(t102, t111);
	t140 = spu_add(t101, t112);
	t141 = spu_add(t113, t120);
	t142 = spu_add(t114, t122);
	t143 = spu_add(t115, t121);
	t144 = spu_add(t116, t119);
	t145 = spu_add(t117, t96);
	t146 = spu_add(t118, t95);
	t147 = spu_sub(t118, t95);
	t148 = spu_sub(t117, t96);
	t149 = spu_sub(t116, t119);
	t150 = spu_sub(t115, t121);
	t151 = spu_sub(t114, t122);
	t152 = spu_sub(t113, t120);
	t153 = spu_sub(t112, t101);
	t154 = spu_sub(t111, t102);
	{ qw e, o; e = spu_mhhadd(t127, km11585, rnd); o = spu_madd(t127, km11585, rnd); e = spu_mhhadd(t134, k11585, e); o = spu_madd(t134, k11585, o); t155 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(t127, k11585, rnd); o = spu_madd(t127, k11585, rnd); e = spu_mhhadd(t134, k11585, e); o = spu_madd(t134, k11585, o); t156 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(t128, km11585, rnd); o = spu_madd(t128, km11585, rnd); e = spu_mhhadd(t133, k11585, e); o = spu_madd(t133, k11585, o); t157 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(t128, k11585, rnd); o = spu_madd(t128, k11585, rnd); e = spu_mhhadd(t133, k11585, e); o = spu_madd(t133, k11585, o); t158 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(t129, km11585, rnd); o = spu_madd(t129, km11585, rnd); e = spu_mhhadd(t132, k11585, e); o = spu_madd(t132, k11585, o); t159 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(t129, k11585, rnd); o = spu_madd(t129, k11585, rnd); e = spu_mhhadd(t132, k11585, e); o = spu_madd(t132, k11585, o); t160 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(t130, km11585, rnd); o = spu_madd(t130, km11585, rnd); e = spu_mhhadd(t131, k11585, e); o = spu_madd(t131, k11585, o); t161 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(t130, k11585, rnd); o = spu_madd(t130, k11585, rnd); e = spu_mhhadd(t131, k11585, e); o = spu_madd(t131, k11585, o); t162 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	t163 = spu_add(t138, t139);
	t164 = spu_add(t137, t140);
	t165 = spu_add(t136, t141);
	t166 = spu_add(t135, t142);
	t167 = spu_add(t143, t156);
	t168 = spu_add(t144, t158);
	t169 = spu_add(t145, t160);
	t170 = spu_add(t146, t162);
	t171 = spu_add(t147, t161);
	t172 = spu_add(t148, t159);
	t173 = spu_add(t149, t157);
	t174 = spu_add(t150, t155);
	t175 = spu_add(t126, t151);
	t176 = spu_add(t125, t152);
	t177 = spu_add(t124, t153);
	t178 = spu_add(t123, t154);
	t179 = spu_sub(t154, t123);
	t180 = spu_sub(t153, t124);
	t181 = spu_sub(t152, t125);
	t182 = spu_sub(t151, t126);
	t183 = spu_sub(t150, t155);
	t184 = spu_sub(t149, t157);
	t185 = spu_sub(t148, t159);
	t186 = spu_sub(t147, t161);
	t187 = spu_sub(t146, t162);
	t188 = spu_sub(t145, t160);
	t189 = spu_sub(t144, t158);
	t190 = spu_sub(t143, t156);
	t191 = spu_sub(t142, t135);
	t192 = spu_sub(t141, t136);
	t193 = spu_sub(t140, t137);
	t194 = spu_sub(t139, t138);
	out[0] = t163;
	out[1] = t164;
	out[2] = t165;
	out[3] = t166;
	out[4] = t167;
	out[5] = t168;
	out[6] = t169;
	out[7] = t170;
	out[8] = t171;
	out[9] = t172;
	out[10] = t173;
	out[11] = t174;
	out[12] = t175;
	out[13] = t176;
	out[14] = t177;
	out[15] = t178;
	out[16] = t179;
	out[17] = t180;
	out[18] = t181;
	out[19] = t182;
	out[20] = t183;
	out[21] = t184;
	out[22] = t185;
	out[23] = t186;
	out[24] = t187;
	out[25] = t188;
	out[26] = t189;
	out[27] = t190;
	out[28] = t191;
	out[29] = t192;
	out[30] = t193;
	out[31] = t194;
}

/* idct16_4: idct16 for in[4..15] zero - reads in[0..3] only (libvpx's idct16_c), 8 lanes */
static void itx_idct16_4(const qh *in, qh *out)
{
	const qh i0 = in[0];
	const qh i1 = in[1];
	const qh i2 = in[2];
	const qh i3 = in[3];
	const qw rnd = spu_splats((int)8192);
	const qb pk = itx_pk;
	const qh km15137 = spu_splats((short)-15137);
	const qh km11585 = spu_splats((short)-11585);
	const qh km6270 = spu_splats((short)-6270);
	const qh km4756 = spu_splats((short)-4756);
	const qh k1606 = spu_splats((short)1606);
	const qh k3196 = spu_splats((short)3196);
	const qh k6270 = spu_splats((short)6270);
	const qh k11585 = spu_splats((short)11585);
	const qh k15137 = spu_splats((short)15137);
	const qh k15679 = spu_splats((short)15679);
	const qh k16069 = spu_splats((short)16069);
	const qh k16305 = spu_splats((short)16305);
	qh t1, t2, t3, t4, t5, t6, t7, t8, t9, t10, t11, t12, t13, t14, t15, t16, t17, t18, t19, t20, t21, t22, t23, t24, t25, t26, t27, t28, t29, t30, t31, t32, t33, t34, t35, t36, t37, t38, t39, t40, t41, t42, t43, t44, t45, t46, t47, t48, t49;
	{ qw e, o; e = spu_mhhadd(i1, k1606, rnd); o = spu_madd(i1, k1606, rnd); t1 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(i1, k16305, rnd); o = spu_madd(i1, k16305, rnd); t2 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(i3, km4756, rnd); o = spu_madd(i3, km4756, rnd); t3 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(i3, k15679, rnd); o = spu_madd(i3, k15679, rnd); t4 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(i2, k3196, rnd); o = spu_madd(i2, k3196, rnd); t5 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(i2, k16069, rnd); o = spu_madd(i2, k16069, rnd); t6 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(i0, k11585, rnd); o = spu_madd(i0, k11585, rnd); t7 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(t1, km15137, rnd); o = spu_madd(t1, km15137, rnd); e = spu_mhhadd(t2, k6270, e); o = spu_madd(t2, k6270, o); t8 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(t1, k6270, rnd); o = spu_madd(t1, k6270, rnd); e = spu_mhhadd(t2, k15137, e); o = spu_madd(t2, k15137, o); t9 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(t3, km6270, rnd); o = spu_madd(t3, km6270, rnd); e = spu_mhhadd(t4, km15137, e); o = spu_madd(t4, km15137, o); t10 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(t3, km15137, rnd); o = spu_madd(t3, km15137, rnd); e = spu_mhhadd(t4, k6270, e); o = spu_madd(t4, k6270, o); t11 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(t5, km11585, rnd); o = spu_madd(t5, km11585, rnd); e = spu_mhhadd(t6, k11585, e); o = spu_madd(t6, k11585, o); t12 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(t5, k11585, rnd); o = spu_madd(t5, k11585, rnd); e = spu_mhhadd(t6, k11585, e); o = spu_madd(t6, k11585, o); t13 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	t14 = spu_add(t1, t3);
	t15 = spu_add(t10, t8);
	t16 = spu_sub(t8, t10);
	t17 = spu_sub(t1, t3);
	t18 = spu_sub(t2, t4);
	t19 = spu_sub(t9, t11);
	t20 = spu_add(t11, t9);
	t21 = spu_add(t2, t4);
	t22 = spu_add(t6, t7);
	t23 = spu_add(t13, t7);
	t24 = spu_add(t12, t7);
	t25 = spu_add(t5, t7);
	t26 = spu_sub(t7, t5);
	t27 = spu_sub(t7, t12);
	t28 = spu_sub(t7, t13);
	t29 = spu_sub(t7, t6);
	{ qw e, o; e = spu_mhhadd(t16, km11585, rnd); o = spu_madd(t16, km11585, rnd); e = spu_mhhadd(t19, k11585, e); o = spu_madd(t19, k11585, o); t30 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(t16, k11585, rnd); o = spu_madd(t16, k11585, rnd); e = spu_mhhadd(t19, k11585, e); o = spu_madd(t19, k11585, o); t31 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(t17, km11585, rnd); o = spu_madd(t17, km11585, rnd); e = spu_mhhadd(t18, k11585, e); o = spu_madd(t18, k11585, o); t32 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(t17, k11585, rnd); o = spu_madd(t17, k11585, rnd); e = spu_mhhadd(t18, k11585, e); o = spu_madd(t18, k11585, o); t33 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	t34 = spu_add(t21, t22);
	t35 = spu_add(t20, t23);
	t36 = spu_add(t24, t31);
	t37 = spu_add(t25, t33);
	t38 = spu_add(t26, t32);
	t39 = spu_add(t27, t30);
	t40 = spu_add(t15, t28);
	t41 = spu_add(t14, t29);
	t42 = spu_sub(t29, t14);
	t43 = spu_sub(t28, t15);
	t44 = spu_sub(t27, t30);
	t45 = spu_sub(t26, t32);
	t46 = spu_sub(t25, t33);
	t47 = spu_sub(t24, t31);
	t48 = spu_sub(t23, t20);
	t49 = spu_sub(t22, t21);
	out[0] = t34;
	out[1] = t35;
	out[2] = t36;
	out[3] = t37;
	out[4] = t38;
	out[5] = t39;
	out[6] = t40;
	out[7] = t41;
	out[8] = t42;
	out[9] = t43;
	out[10] = t44;
	out[11] = t45;
	out[12] = t46;
	out[13] = t47;
	out[14] = t48;
	out[15] = t49;
}

/* idct16_8: idct16 for in[8..15] zero - reads in[0..7] only (libvpx's idct16_c), 8 lanes */
static void itx_idct16_8(const qh *in, qh *out)
{
	const qh i0 = in[0];
	const qh i1 = in[1];
	const qh i2 = in[2];
	const qh i3 = in[3];
	const qh i4 = in[4];
	const qh i5 = in[5];
	const qh i6 = in[6];
	const qh i7 = in[7];
	const qw rnd = spu_splats((int)8192);
	const qb pk = itx_pk;
	const qh km15137 = spu_splats((short)-15137);
	const qh km11585 = spu_splats((short)-11585);
	const qh km10394 = spu_splats((short)-10394);
	const qh km9102 = spu_splats((short)-9102);
	const qh km6270 = spu_splats((short)-6270);
	const qh km4756 = spu_splats((short)-4756);
	const qh k1606 = spu_splats((short)1606);
	const qh k3196 = spu_splats((short)3196);
	const qh k6270 = spu_splats((short)6270);
	const qh k7723 = spu_splats((short)7723);
	const qh k11585 = spu_splats((short)11585);
	const qh k12665 = spu_splats((short)12665);
	const qh k13623 = spu_splats((short)13623);
	const qh k14449 = spu_splats((short)14449);
	const qh k15137 = spu_splats((short)15137);
	const qh k15679 = spu_splats((short)15679);
	const qh k16069 = spu_splats((short)16069);
	const qh k16305 = spu_splats((short)16305);
	qh t1, t2, t3, t4, t5, t6, t7, t8, t9, t10, t11, t12, t13, t14, t15, t16, t17, t18, t19, t20, t21, t22, t23, t24, t25, t26, t27, t28, t29, t30, t31, t32, t33, t34, t35, t36, t37, t38, t39, t40, t41, t42, t43, t44, t45, t46, t47, t48, t49, t50, t51, t52, t53, t54, t55, t56, t57, t58, t59, t60, t61, t62, t63, t64, t65, t66, t67, t68, t69, t70, t71, t72, t73;
	{ qw e, o; e = spu_mhhadd(i1, k1606, rnd); o = spu_madd(i1, k1606, rnd); t1 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(i1, k16305, rnd); o = spu_madd(i1, k16305, rnd); t2 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(i7, km10394, rnd); o = spu_madd(i7, km10394, rnd); t3 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(i7, k12665, rnd); o = spu_madd(i7, k12665, rnd); t4 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(i5, k7723, rnd); o = spu_madd(i5, k7723, rnd); t5 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(i5, k14449, rnd); o = spu_madd(i5, k14449, rnd); t6 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(i3, km4756, rnd); o = spu_madd(i3, km4756, rnd); t7 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(i3, k15679, rnd); o = spu_madd(i3, k15679, rnd); t8 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(i2, k3196, rnd); o = spu_madd(i2, k3196, rnd); t9 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(i2, k16069, rnd); o = spu_madd(i2, k16069, rnd); t10 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(i6, km9102, rnd); o = spu_madd(i6, km9102, rnd); t11 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(i6, k13623, rnd); o = spu_madd(i6, k13623, rnd); t12 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	t13 = spu_add(t1, t3);
	t14 = spu_sub(t1, t3);
	t15 = spu_sub(t7, t5);
	t16 = spu_add(t5, t7);
	t17 = spu_add(t6, t8);
	t18 = spu_sub(t8, t6);
	t19 = spu_sub(t2, t4);
	t20 = spu_add(t2, t4);
	{ qw e, o; e = spu_mhhadd(i0, k11585, rnd); o = spu_madd(i0, k11585, rnd); t21 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(i4, k6270, rnd); o = spu_madd(i4, k6270, rnd); t22 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(i4, k15137, rnd); o = spu_madd(i4, k15137, rnd); t23 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	t24 = spu_add(t11, t9);
	t25 = spu_sub(t9, t11);
	t26 = spu_sub(t10, t12);
	t27 = spu_add(t10, t12);
	{ qw e, o; e = spu_mhhadd(t14, km15137, rnd); o = spu_madd(t14, km15137, rnd); e = spu_mhhadd(t19, k6270, e); o = spu_madd(t19, k6270, o); t28 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(t14, k6270, rnd); o = spu_madd(t14, k6270, rnd); e = spu_mhhadd(t19, k15137, e); o = spu_madd(t19, k15137, o); t29 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(t15, km6270, rnd); o = spu_madd(t15, km6270, rnd); e = spu_mhhadd(t18, km15137, e); o = spu_madd(t18, km15137, o); t30 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(t15, km15137, rnd); o = spu_madd(t15, km15137, rnd); e = spu_mhhadd(t18, k6270, e); o = spu_madd(t18, k6270, o); t31 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	t32 = spu_add(t21, t23);
	t33 = spu_add(t21, t22);
	t34 = spu_sub(t21, t22);
	t35 = spu_sub(t21, t23);
	{ qw e, o; e = spu_mhhadd(t25, km11585, rnd); o = spu_madd(t25, km11585, rnd); e = spu_mhhadd(t26, k11585, e); o = spu_madd(t26, k11585, o); t36 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(t25, k11585, rnd); o = spu_madd(t25, k11585, rnd); e = spu_mhhadd(t26, k11585, e); o = spu_madd(t26, k11585, o); t37 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	t38 = spu_add(t13, t16);
	t39 = spu_add(t28, t30);
	t40 = spu_sub(t28, t30);
	t41 = spu_sub(t13, t16);
	t42 = spu_sub(t20, t17);
	t43 = spu_sub(t29, t31);
	t44 = spu_add(t29, t31);
	t45 = spu_add(t17, t20);
	t46 = spu_add(t27, t32);
	t47 = spu_add(t33, t37);
	t48 = spu_add(t34, t36);
	t49 = spu_add(t24, t35);
	t50 = spu_sub(t35, t24);
	t51 = spu_sub(t34, t36);
	t52 = spu_sub(t33, t37);
	t53 = spu_sub(t32, t27);
	{ qw e, o; e = spu_mhhadd(t40, km11585, rnd); o = spu_madd(t40, km11585, rnd); e = spu_mhhadd(t43, k11585, e); o = spu_madd(t43, k11585, o); t54 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(t40, k11585, rnd); o = spu_madd(t40, k11585, rnd); e = spu_mhhadd(t43, k11585, e); o = spu_madd(t43, k11585, o); t55 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(t41, km11585, rnd); o = spu_madd(t41, km11585, rnd); e = spu_mhhadd(t42, k11585, e); o = spu_madd(t42, k11585, o); t56 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(t41, k11585, rnd); o = spu_madd(t41, k11585, rnd); e = spu_mhhadd(t42, k11585, e); o = spu_madd(t42, k11585, o); t57 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	t58 = spu_add(t45, t46);
	t59 = spu_add(t44, t47);
	t60 = spu_add(t48, t55);
	t61 = spu_add(t49, t57);
	t62 = spu_add(t50, t56);
	t63 = spu_add(t51, t54);
	t64 = spu_add(t39, t52);
	t65 = spu_add(t38, t53);
	t66 = spu_sub(t53, t38);
	t67 = spu_sub(t52, t39);
	t68 = spu_sub(t51, t54);
	t69 = spu_sub(t50, t56);
	t70 = spu_sub(t49, t57);
	t71 = spu_sub(t48, t55);
	t72 = spu_sub(t47, t44);
	t73 = spu_sub(t46, t45);
	out[0] = t58;
	out[1] = t59;
	out[2] = t60;
	out[3] = t61;
	out[4] = t62;
	out[5] = t63;
	out[6] = t64;
	out[7] = t65;
	out[8] = t66;
	out[9] = t67;
	out[10] = t68;
	out[11] = t69;
	out[12] = t70;
	out[13] = t71;
	out[14] = t72;
	out[15] = t73;
}

/* idct32_4: idct32 for in[4..31] zero - reads in[0..3] only (libvpx's idct32_c), 8 lanes */
static void itx_idct32_4(const qh *in, qh *out)
{
	const qh i0 = in[0];
	const qh i1 = in[1];
	const qh i2 = in[2];
	const qh i3 = in[3];
	const qw rnd = spu_splats((int)8192);
	const qb pk = itx_pk;
	const qh km16069 = spu_splats((short)-16069);
	const qh km15137 = spu_splats((short)-15137);
	const qh km13623 = spu_splats((short)-13623);
	const qh km11585 = spu_splats((short)-11585);
	const qh km9102 = spu_splats((short)-9102);
	const qh km6270 = spu_splats((short)-6270);
	const qh km2404 = spu_splats((short)-2404);
	const qh k804 = spu_splats((short)804);
	const qh k1606 = spu_splats((short)1606);
	const qh k3196 = spu_splats((short)3196);
	const qh k6270 = spu_splats((short)6270);
	const qh k11585 = spu_splats((short)11585);
	const qh k13623 = spu_splats((short)13623);
	const qh k15137 = spu_splats((short)15137);
	const qh k16069 = spu_splats((short)16069);
	const qh k16207 = spu_splats((short)16207);
	const qh k16305 = spu_splats((short)16305);
	const qh k16364 = spu_splats((short)16364);
	qh t1, t2, t3, t4, t5, t6, t7, t8, t9, t10, t11, t12, t13, t14, t15, t16, t17, t18, t19, t20, t21, t22, t23, t24, t25, t26, t27, t28, t29, t30, t31, t32, t33, t34, t35, t36, t37, t38, t39, t40, t41, t42, t43, t44, t45, t46, t47, t48, t49, t50, t51, t52, t53, t54, t55, t56, t57, t58, t59, t60, t61, t62, t63, t64, t65, t66, t67, t68, t69, t70, t71, t72, t73, t74, t75, t76, t77, t78, t79, t80, t81, t82, t83, t84, t85, t86, t87, t88, t89, t90, t91, t92, t93, t94, t95, t96, t97;
	{ qw e, o; e = spu_mhhadd(i1, k804, rnd); o = spu_madd(i1, k804, rnd); t1 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(i1, k16364, rnd); o = spu_madd(i1, k16364, rnd); t2 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(i3, km2404, rnd); o = spu_madd(i3, km2404, rnd); t3 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(i3, k16207, rnd); o = spu_madd(i3, k16207, rnd); t4 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(i2, k1606, rnd); o = spu_madd(i2, k1606, rnd); t5 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(i2, k16305, rnd); o = spu_madd(i2, k16305, rnd); t6 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(t1, km16069, rnd); o = spu_madd(t1, km16069, rnd); e = spu_mhhadd(t2, k3196, e); o = spu_madd(t2, k3196, o); t7 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(t1, k3196, rnd); o = spu_madd(t1, k3196, rnd); e = spu_mhhadd(t2, k16069, e); o = spu_madd(t2, k16069, o); t8 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(t3, km13623, rnd); o = spu_madd(t3, km13623, rnd); e = spu_mhhadd(t4, km9102, e); o = spu_madd(t4, km9102, o); t9 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(t3, km9102, rnd); o = spu_madd(t3, km9102, rnd); e = spu_mhhadd(t4, k13623, e); o = spu_madd(t4, k13623, o); t10 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(i0, k11585, rnd); o = spu_madd(i0, k11585, rnd); t11 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(t5, km15137, rnd); o = spu_madd(t5, km15137, rnd); e = spu_mhhadd(t6, k6270, e); o = spu_madd(t6, k6270, o); t12 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(t5, k6270, rnd); o = spu_madd(t5, k6270, rnd); e = spu_mhhadd(t6, k15137, e); o = spu_madd(t6, k15137, o); t13 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(t7, km15137, rnd); o = spu_madd(t7, km15137, rnd); e = spu_mhhadd(t8, k6270, e); o = spu_madd(t8, k6270, o); t14 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(t7, k6270, rnd); o = spu_madd(t7, k6270, rnd); e = spu_mhhadd(t8, k15137, e); o = spu_madd(t8, k15137, o); t15 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(t1, km15137, rnd); o = spu_madd(t1, km15137, rnd); e = spu_mhhadd(t2, k6270, e); o = spu_madd(t2, k6270, o); t16 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(t1, k6270, rnd); o = spu_madd(t1, k6270, rnd); e = spu_mhhadd(t2, k15137, e); o = spu_madd(t2, k15137, o); t17 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(t3, km6270, rnd); o = spu_madd(t3, km6270, rnd); e = spu_mhhadd(t4, km15137, e); o = spu_madd(t4, km15137, o); t18 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(t3, km15137, rnd); o = spu_madd(t3, km15137, rnd); e = spu_mhhadd(t4, k6270, e); o = spu_madd(t4, k6270, o); t19 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(t10, km15137, rnd); o = spu_madd(t10, km15137, rnd); e = spu_mhhadd(t9, km6270, e); o = spu_madd(t9, km6270, o); t20 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(t10, k6270, rnd); o = spu_madd(t10, k6270, rnd); e = spu_mhhadd(t9, km15137, e); o = spu_madd(t9, km15137, o); t21 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(t12, km11585, rnd); o = spu_madd(t12, km11585, rnd); e = spu_mhhadd(t13, k11585, e); o = spu_madd(t13, k11585, o); t22 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(t12, k11585, rnd); o = spu_madd(t12, k11585, rnd); e = spu_mhhadd(t13, k11585, e); o = spu_madd(t13, k11585, o); t23 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(t5, km11585, rnd); o = spu_madd(t5, km11585, rnd); e = spu_mhhadd(t6, k11585, e); o = spu_madd(t6, k11585, o); t24 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(t5, k11585, rnd); o = spu_madd(t5, k11585, rnd); e = spu_mhhadd(t6, k11585, e); o = spu_madd(t6, k11585, o); t25 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	t26 = spu_add(t1, t3);
	t27 = spu_add(t7, t9);
	t28 = spu_add(t14, t20);
	t29 = spu_add(t16, t18);
	t30 = spu_sub(t16, t18);
	t31 = spu_sub(t14, t20);
	t32 = spu_sub(t7, t9);
	t33 = spu_sub(t1, t3);
	t34 = spu_sub(t2, t4);
	t35 = spu_sub(t8, t10);
	t36 = spu_sub(t15, t21);
	t37 = spu_sub(t17, t19);
	t38 = spu_add(t17, t19);
	t39 = spu_add(t15, t21);
	t40 = spu_add(t10, t8);
	t41 = spu_add(t2, t4);
	t42 = spu_add(t11, t6);
	t43 = spu_add(t11, t13);
	t44 = spu_add(t11, t23);
	t45 = spu_add(t11, t25);
	t46 = spu_add(t11, t24);
	t47 = spu_add(t11, t22);
	t48 = spu_add(t11, t12);
	t49 = spu_add(t11, t5);
	t50 = spu_sub(t11, t5);
	t51 = spu_sub(t11, t12);
	t52 = spu_sub(t11, t22);
	t53 = spu_sub(t11, t24);
	t54 = spu_sub(t11, t25);
	t55 = spu_sub(t11, t23);
	t56 = spu_sub(t11, t13);
	t57 = spu_sub(t11, t6);
	{ qw e, o; e = spu_mhhadd(t30, km11585, rnd); o = spu_madd(t30, km11585, rnd); e = spu_mhhadd(t37, k11585, e); o = spu_madd(t37, k11585, o); t58 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(t30, k11585, rnd); o = spu_madd(t30, k11585, rnd); e = spu_mhhadd(t37, k11585, e); o = spu_madd(t37, k11585, o); t59 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(t31, km11585, rnd); o = spu_madd(t31, km11585, rnd); e = spu_mhhadd(t36, k11585, e); o = spu_madd(t36, k11585, o); t60 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(t31, k11585, rnd); o = spu_madd(t31, k11585, rnd); e = spu_mhhadd(t36, k11585, e); o = spu_madd(t36, k11585, o); t61 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(t32, km11585, rnd); o = spu_madd(t32, km11585, rnd); e = spu_mhhadd(t35, k11585, e); o = spu_madd(t35, k11585, o); t62 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(t32, k11585, rnd); o = spu_madd(t32, k11585, rnd); e = spu_mhhadd(t35, k11585, e); o = spu_madd(t35, k11585, o); t63 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(t33, km11585, rnd); o = spu_madd(t33, km11585, rnd); e = spu_mhhadd(t34, k11585, e); o = spu_madd(t34, k11585, o); t64 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(t33, k11585, rnd); o = spu_madd(t33, k11585, rnd); e = spu_mhhadd(t34, k11585, e); o = spu_madd(t34, k11585, o); t65 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	t66 = spu_add(t41, t42);
	t67 = spu_add(t40, t43);
	t68 = spu_add(t39, t44);
	t69 = spu_add(t38, t45);
	t70 = spu_add(t46, t59);
	t71 = spu_add(t47, t61);
	t72 = spu_add(t48, t63);
	t73 = spu_add(t49, t65);
	t74 = spu_add(t50, t64);
	t75 = spu_add(t51, t62);
	t76 = spu_add(t52, t60);
	t77 = spu_add(t53, t58);
	t78 = spu_add(t29, t54);
	t79 = spu_add(t28, t55);
	t80 = spu_add(t27, t56);
	t81 = spu_add(t26, t57);
	t82 = spu_sub(t57, t26);
	t83 = spu_sub(t56, t27);
	t84 = spu_sub(t55, t28);
	t85 = spu_sub(t54, t29);
	t86 = spu_sub(t53, t58);
	t87 = spu_sub(t52, t60);
	t88 = spu_sub(t51, t62);
	t89 = spu_sub(t50, t64);
	t90 = spu_sub(t49, t65);
	t91 = spu_sub(t48, t63);
	t92 = spu_sub(t47, t61);
	t93 = spu_sub(t46, t59);
	t94 = spu_sub(t45, t38);
	t95 = spu_sub(t44, t39);
	t96 = spu_sub(t43, t40);
	t97 = spu_sub(t42, t41);
	out[0] = t66;
	out[1] = t67;
	out[2] = t68;
	out[3] = t69;
	out[4] = t70;
	out[5] = t71;
	out[6] = t72;
	out[7] = t73;
	out[8] = t74;
	out[9] = t75;
	out[10] = t76;
	out[11] = t77;
	out[12] = t78;
	out[13] = t79;
	out[14] = t80;
	out[15] = t81;
	out[16] = t82;
	out[17] = t83;
	out[18] = t84;
	out[19] = t85;
	out[20] = t86;
	out[21] = t87;
	out[22] = t88;
	out[23] = t89;
	out[24] = t90;
	out[25] = t91;
	out[26] = t92;
	out[27] = t93;
	out[28] = t94;
	out[29] = t95;
	out[30] = t96;
	out[31] = t97;
}

/* idct32_8: idct32 for in[8..31] zero - reads in[0..7] only (libvpx's idct32_c), 8 lanes */
static void itx_idct32_8(const qh *in, qh *out)
{
	const qh i0 = in[0];
	const qh i1 = in[1];
	const qh i2 = in[2];
	const qh i3 = in[3];
	const qh i4 = in[4];
	const qh i5 = in[5];
	const qh i6 = in[6];
	const qh i7 = in[7];
	const qw rnd = spu_splats((int)8192);
	const qb pk = itx_pk;
	const qh km16069 = spu_splats((short)-16069);
	const qh km15137 = spu_splats((short)-15137);
	const qh km13623 = spu_splats((short)-13623);
	const qh km11585 = spu_splats((short)-11585);
	const qh km9102 = spu_splats((short)-9102);
	const qh km6270 = spu_splats((short)-6270);
	const qh km5520 = spu_splats((short)-5520);
	const qh km4756 = spu_splats((short)-4756);
	const qh km3196 = spu_splats((short)-3196);
	const qh km2404 = spu_splats((short)-2404);
	const qh k804 = spu_splats((short)804);
	const qh k1606 = spu_splats((short)1606);
	const qh k3196 = spu_splats((short)3196);
	const qh k3981 = spu_splats((short)3981);
	const qh k6270 = spu_splats((short)6270);
	const qh k9102 = spu_splats((short)9102);
	const qh k11585 = spu_splats((short)11585);
	const qh k13623 = spu_splats((short)13623);
	const qh k15137 = spu_splats((short)15137);
	const qh k15426 = spu_splats((short)15426);
	const qh k15679 = spu_splats((short)15679);
	const qh k15893 = spu_splats((short)15893);
	const qh k16069 = spu_splats((short)16069);
	const qh k16207 = spu_splats((short)16207);
	const qh k16305 = spu_splats((short)16305);
	const qh k16364 = spu_splats((short)16364);
	qh t1, t2, t3, t4, t5, t6, t7, t8, t9, t10, t11, t12, t13, t14, t15, t16, t17, t18, t19, t20, t21, t22, t23, t24, t25, t26, t27, t28, t29, t30, t31, t32, t33, t34, t35, t36, t37, t38, t39, t40, t41, t42, t43, t44, t45, t46, t47, t48, t49, t50, t51, t52, t53, t54, t55, t56, t57, t58, t59, t60, t61, t62, t63, t64, t65, t66, t67, t68, t69, t70, t71, t72, t73, t74, t75, t76, t77, t78, t79, t80, t81, t82, t83, t84, t85, t86, t87, t88, t89, t90, t91, t92, t93, t94, t95, t96, t97, t98, t99, t100, t101, t102, t103, t104, t105, t106, t107, t108, t109, t110, t111, t112, t113, t114, t115, t116, t117, t118, t119, t120, t121, t122, t123, t124, t125, t126, t127, t128, t129, t130, t131, t132, t133, t134, t135, t136, t137, t138, t139, t140, t141, t142, t143, t144, t145;
	{ qw e, o; e = spu_mhhadd(i1, k804, rnd); o = spu_madd(i1, k804, rnd); t1 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(i1, k16364, rnd); o = spu_madd(i1, k16364, rnd); t2 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(i7, km5520, rnd); o = spu_madd(i7, km5520, rnd); t3 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(i7, k15426, rnd); o = spu_madd(i7, k15426, rnd); t4 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(i5, k3981, rnd); o = spu_madd(i5, k3981, rnd); t5 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(i5, k15893, rnd); o = spu_madd(i5, k15893, rnd); t6 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(i3, km2404, rnd); o = spu_madd(i3, km2404, rnd); t7 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(i3, k16207, rnd); o = spu_madd(i3, k16207, rnd); t8 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(i2, k1606, rnd); o = spu_madd(i2, k1606, rnd); t9 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(i2, k16305, rnd); o = spu_madd(i2, k16305, rnd); t10 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(i6, km4756, rnd); o = spu_madd(i6, km4756, rnd); t11 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(i6, k15679, rnd); o = spu_madd(i6, k15679, rnd); t12 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(i4, k3196, rnd); o = spu_madd(i4, k3196, rnd); t13 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(i4, k16069, rnd); o = spu_madd(i4, k16069, rnd); t14 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(t1, km16069, rnd); o = spu_madd(t1, km16069, rnd); e = spu_mhhadd(t2, k3196, e); o = spu_madd(t2, k3196, o); t15 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(t1, k3196, rnd); o = spu_madd(t1, k3196, rnd); e = spu_mhhadd(t2, k16069, e); o = spu_madd(t2, k16069, o); t16 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(t3, km3196, rnd); o = spu_madd(t3, km3196, rnd); e = spu_mhhadd(t4, km16069, e); o = spu_madd(t4, km16069, o); t17 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(t3, km16069, rnd); o = spu_madd(t3, km16069, rnd); e = spu_mhhadd(t4, k3196, e); o = spu_madd(t4, k3196, o); t18 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(t5, km9102, rnd); o = spu_madd(t5, km9102, rnd); e = spu_mhhadd(t6, k13623, e); o = spu_madd(t6, k13623, o); t19 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(t5, k13623, rnd); o = spu_madd(t5, k13623, rnd); e = spu_mhhadd(t6, k9102, e); o = spu_madd(t6, k9102, o); t20 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(t7, km13623, rnd); o = spu_madd(t7, km13623, rnd); e = spu_mhhadd(t8, km9102, e); o = spu_madd(t8, km9102, o); t21 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(t7, km9102, rnd); o = spu_madd(t7, km9102, rnd); e = spu_mhhadd(t8, k13623, e); o = spu_madd(t8, k13623, o); t22 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(i0, k11585, rnd); o = spu_madd(i0, k11585, rnd); t23 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(t10, k6270, rnd); o = spu_madd(t10, k6270, rnd); e = spu_mhhadd(t9, km15137, e); o = spu_madd(t9, km15137, o); t24 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(t10, k15137, rnd); o = spu_madd(t10, k15137, rnd); e = spu_mhhadd(t9, k6270, e); o = spu_madd(t9, k6270, o); t25 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(t11, km6270, rnd); o = spu_madd(t11, km6270, rnd); e = spu_mhhadd(t12, km15137, e); o = spu_madd(t12, km15137, o); t26 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(t11, km15137, rnd); o = spu_madd(t11, km15137, rnd); e = spu_mhhadd(t12, k6270, e); o = spu_madd(t12, k6270, o); t27 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	t28 = spu_add(t1, t3);
	t29 = spu_add(t15, t17);
	t30 = spu_sub(t15, t17);
	t31 = spu_sub(t1, t3);
	t32 = spu_sub(t7, t5);
	t33 = spu_sub(t21, t19);
	t34 = spu_add(t19, t21);
	t35 = spu_add(t5, t7);
	t36 = spu_add(t6, t8);
	t37 = spu_add(t20, t22);
	t38 = spu_sub(t22, t20);
	t39 = spu_sub(t8, t6);
	t40 = spu_sub(t2, t4);
	t41 = spu_sub(t16, t18);
	t42 = spu_add(t16, t18);
	t43 = spu_add(t2, t4);
	{ qw e, o; e = spu_mhhadd(t13, km11585, rnd); o = spu_madd(t13, km11585, rnd); e = spu_mhhadd(t14, k11585, e); o = spu_madd(t14, k11585, o); t44 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(t13, k11585, rnd); o = spu_madd(t13, k11585, rnd); e = spu_mhhadd(t14, k11585, e); o = spu_madd(t14, k11585, o); t45 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	t46 = spu_add(t11, t9);
	t47 = spu_add(t24, t26);
	t48 = spu_sub(t24, t26);
	t49 = spu_sub(t9, t11);
	t50 = spu_sub(t10, t12);
	t51 = spu_sub(t25, t27);
	t52 = spu_add(t25, t27);
	t53 = spu_add(t10, t12);
	{ qw e, o; e = spu_mhhadd(t30, km15137, rnd); o = spu_madd(t30, km15137, rnd); e = spu_mhhadd(t41, k6270, e); o = spu_madd(t41, k6270, o); t54 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(t30, k6270, rnd); o = spu_madd(t30, k6270, rnd); e = spu_mhhadd(t41, k15137, e); o = spu_madd(t41, k15137, o); t55 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(t31, km15137, rnd); o = spu_madd(t31, km15137, rnd); e = spu_mhhadd(t40, k6270, e); o = spu_madd(t40, k6270, o); t56 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(t31, k6270, rnd); o = spu_madd(t31, k6270, rnd); e = spu_mhhadd(t40, k15137, e); o = spu_madd(t40, k15137, o); t57 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(t32, km6270, rnd); o = spu_madd(t32, km6270, rnd); e = spu_mhhadd(t39, km15137, e); o = spu_madd(t39, km15137, o); t58 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(t32, km15137, rnd); o = spu_madd(t32, km15137, rnd); e = spu_mhhadd(t39, k6270, e); o = spu_madd(t39, k6270, o); t59 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(t33, km6270, rnd); o = spu_madd(t33, km6270, rnd); e = spu_mhhadd(t38, km15137, e); o = spu_madd(t38, km15137, o); t60 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(t33, km15137, rnd); o = spu_madd(t33, km15137, rnd); e = spu_mhhadd(t38, k6270, e); o = spu_madd(t38, k6270, o); t61 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	t62 = spu_add(t14, t23);
	t63 = spu_add(t23, t45);
	t64 = spu_add(t23, t44);
	t65 = spu_add(t13, t23);
	t66 = spu_sub(t23, t13);
	t67 = spu_sub(t23, t44);
	t68 = spu_sub(t23, t45);
	t69 = spu_sub(t23, t14);
	{ qw e, o; e = spu_mhhadd(t48, km11585, rnd); o = spu_madd(t48, km11585, rnd); e = spu_mhhadd(t51, k11585, e); o = spu_madd(t51, k11585, o); t70 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(t48, k11585, rnd); o = spu_madd(t48, k11585, rnd); e = spu_mhhadd(t51, k11585, e); o = spu_madd(t51, k11585, o); t71 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(t49, km11585, rnd); o = spu_madd(t49, km11585, rnd); e = spu_mhhadd(t50, k11585, e); o = spu_madd(t50, k11585, o); t72 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(t49, k11585, rnd); o = spu_madd(t49, k11585, rnd); e = spu_mhhadd(t50, k11585, e); o = spu_madd(t50, k11585, o); t73 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	t74 = spu_add(t28, t35);
	t75 = spu_add(t29, t34);
	t76 = spu_add(t54, t60);
	t77 = spu_add(t56, t58);
	t78 = spu_sub(t56, t58);
	t79 = spu_sub(t54, t60);
	t80 = spu_sub(t29, t34);
	t81 = spu_sub(t28, t35);
	t82 = spu_sub(t43, t36);
	t83 = spu_sub(t42, t37);
	t84 = spu_sub(t55, t61);
	t85 = spu_sub(t57, t59);
	t86 = spu_add(t57, t59);
	t87 = spu_add(t55, t61);
	t88 = spu_add(t37, t42);
	t89 = spu_add(t36, t43);
	t90 = spu_add(t53, t62);
	t91 = spu_add(t52, t63);
	t92 = spu_add(t64, t71);
	t93 = spu_add(t65, t73);
	t94 = spu_add(t66, t72);
	t95 = spu_add(t67, t70);
	t96 = spu_add(t47, t68);
	t97 = spu_add(t46, t69);
	t98 = spu_sub(t69, t46);
	t99 = spu_sub(t68, t47);
	t100 = spu_sub(t67, t70);
	t101 = spu_sub(t66, t72);
	t102 = spu_sub(t65, t73);
	t103 = spu_sub(t64, t71);
	t104 = spu_sub(t63, t52);
	t105 = spu_sub(t62, t53);
	{ qw e, o; e = spu_mhhadd(t78, km11585, rnd); o = spu_madd(t78, km11585, rnd); e = spu_mhhadd(t85, k11585, e); o = spu_madd(t85, k11585, o); t106 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(t78, k11585, rnd); o = spu_madd(t78, k11585, rnd); e = spu_mhhadd(t85, k11585, e); o = spu_madd(t85, k11585, o); t107 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(t79, km11585, rnd); o = spu_madd(t79, km11585, rnd); e = spu_mhhadd(t84, k11585, e); o = spu_madd(t84, k11585, o); t108 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(t79, k11585, rnd); o = spu_madd(t79, k11585, rnd); e = spu_mhhadd(t84, k11585, e); o = spu_madd(t84, k11585, o); t109 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(t80, km11585, rnd); o = spu_madd(t80, km11585, rnd); e = spu_mhhadd(t83, k11585, e); o = spu_madd(t83, k11585, o); t110 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(t80, k11585, rnd); o = spu_madd(t80, k11585, rnd); e = spu_mhhadd(t83, k11585, e); o = spu_madd(t83, k11585, o); t111 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(t81, km11585, rnd); o = spu_madd(t81, km11585, rnd); e = spu_mhhadd(t82, k11585, e); o = spu_madd(t82, k11585, o); t112 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	{ qw e, o; e = spu_mhhadd(t81, k11585, rnd); o = spu_madd(t81, k11585, rnd); e = spu_mhhadd(t82, k11585, e); o = spu_madd(t82, k11585, o); t113 = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk); }
	t114 = spu_add(t89, t90);
	t115 = spu_add(t88, t91);
	t116 = spu_add(t87, t92);
	t117 = spu_add(t86, t93);
	t118 = spu_add(t107, t94);
	t119 = spu_add(t109, t95);
	t120 = spu_add(t111, t96);
	t121 = spu_add(t113, t97);
	t122 = spu_add(t112, t98);
	t123 = spu_add(t110, t99);
	t124 = spu_add(t100, t108);
	t125 = spu_add(t101, t106);
	t126 = spu_add(t102, t77);
	t127 = spu_add(t103, t76);
	t128 = spu_add(t104, t75);
	t129 = spu_add(t105, t74);
	t130 = spu_sub(t105, t74);
	t131 = spu_sub(t104, t75);
	t132 = spu_sub(t103, t76);
	t133 = spu_sub(t102, t77);
	t134 = spu_sub(t101, t106);
	t135 = spu_sub(t100, t108);
	t136 = spu_sub(t99, t110);
	t137 = spu_sub(t98, t112);
	t138 = spu_sub(t97, t113);
	t139 = spu_sub(t96, t111);
	t140 = spu_sub(t95, t109);
	t141 = spu_sub(t94, t107);
	t142 = spu_sub(t93, t86);
	t143 = spu_sub(t92, t87);
	t144 = spu_sub(t91, t88);
	t145 = spu_sub(t90, t89);
	out[0] = t114;
	out[1] = t115;
	out[2] = t116;
	out[3] = t117;
	out[4] = t118;
	out[5] = t119;
	out[6] = t120;
	out[7] = t121;
	out[8] = t122;
	out[9] = t123;
	out[10] = t124;
	out[11] = t125;
	out[12] = t126;
	out[13] = t127;
	out[14] = t128;
	out[15] = t129;
	out[16] = t130;
	out[17] = t131;
	out[18] = t132;
	out[19] = t133;
	out[20] = t134;
	out[21] = t135;
	out[22] = t136;
	out[23] = t137;
	out[24] = t138;
	out[25] = t139;
	out[26] = t140;
	out[27] = t141;
	out[28] = t142;
	out[29] = t143;
	out[30] = t144;
	out[31] = t145;
}
