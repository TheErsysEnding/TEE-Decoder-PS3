/* rsx_emit_check.h : (-DRSX_EMIT_CHECK, PSL1GHT build only) every call of an rsx_emit.h function writes its words with
   librsx's function for real - what the RSX gets is what it always got - and with ours into a scratch buffer; the two
   are compared word by word. rec_report() logs how many calls and words were compared and how many calls differed
   (the first twelve differences are logged as they happen, lines "RSXEMIT ...").

   Included by rsx_mc.c after rsx_emit.h: the wrappers here take the emitter's names (#define at the end). */
#ifndef RSX_EMIT_CHECK_H
#define RSX_EMIT_CHECK_H

#include <stdio.h>

#include <rsx/rsx.h>

#include "log.h"

/* the emitter's values are libgcm's */
_Static_assert(RE_FALSE == GCM_FALSE && RE_TRUE == GCM_TRUE && RE_LOCATION_RSX == GCM_LOCATION_RSX &&
               RE_LOCATION_CELL == GCM_LOCATION_CELL, "rsx_emit.h: basic values");
_Static_assert(RE_TYPE_TRIANGLES == GCM_TYPE_TRIANGLES && RE_TYPE_QUADS == GCM_TYPE_QUADS && RE_INDEX_32B == GCM_INDEX_TYPE_32B &&
               RE_INDEX_16B == GCM_INDEX_TYPE_16B && RE_VERTEX_F32 == GCM_VERTEX_DATA_TYPE_F32, "rsx_emit.h: draw values");
_Static_assert(RE_ATTRIB_POS == GCM_VERTEX_ATTRIB_POS && RE_ATTRIB_TEX0 == GCM_VERTEX_ATTRIB_TEX0 &&
               RE_ATTRIB_TEX1 == GCM_VERTEX_ATTRIB_TEX1 && RE_ATTRIB_TEX2 == GCM_VERTEX_ATTRIB_TEX2, "rsx_emit.h: attributes");
_Static_assert(RE_SURFACE_LINEAR == GCM_SURFACE_TYPE_LINEAR && RE_SURFACE_CENTER_1 == GCM_SURFACE_CENTER_1 &&
               RE_SURFACE_B8 == GCM_SURFACE_B8 && RE_SURFACE_X8R8G8B8 == GCM_SURFACE_X8R8G8B8 && RE_SURFACE_Z24S8 == GCM_SURFACE_ZETA_Z24S8 &&
               RE_SURFACE_TARGET_0 == GCM_SURFACE_TARGET_0 && RE_MRT == GCM_MAX_MRT_COUNT, "rsx_emit.h: surface values");
/* (librsx's B8 is 1 and its texture function sets the format's top bit; libgcm's B8 is 0x81) */
_Static_assert((RE_TEX_B8 & 0x7f) == GCM_TEXTURE_FORMAT_B8 && RE_TEX_LIN == GCM_TEXTURE_FORMAT_LIN &&
               RE_TEX_UNRM == GCM_TEXTURE_FORMAT_UNRM && RE_TEX_2D == GCM_TEXTURE_DIMS_2D && RE_TEX_NEAREST == GCM_TEXTURE_NEAREST && RE_TEX_LINEAR == GCM_TEXTURE_LINEAR &&
               RE_TEX_QUINCUNX == GCM_TEXTURE_CONVOLUTION_QUINCUNX && RE_TEX_CLAMP_TO_EDGE == GCM_TEXTURE_CLAMP_TO_EDGE &&
               RE_TEX_ZFUNC_LESS == GCM_TEXTURE_ZFUNC_LESS && RE_TEX_ANISO_1 == GCM_TEXTURE_MAX_ANISO_1 &&
               RE_INVALIDATE_TEXTURE == GCM_INVALIDATE_TEXTURE, "rsx_emit.h: texture values");
_Static_assert(RE_TEX_REMAP_B_TO_ALL ==
               GCM_TEXTURE_REMAP_MODE(GCM_TEXTURE_REMAP_ORDER_XYXY, GCM_TEXTURE_REMAP_COLOR_B, GCM_TEXTURE_REMAP_COLOR_B,
                                      GCM_TEXTURE_REMAP_COLOR_B, GCM_TEXTURE_REMAP_COLOR_B, GCM_TEXTURE_REMAP_TYPE_REMAP,
                                      GCM_TEXTURE_REMAP_TYPE_REMAP, GCM_TEXTURE_REMAP_TYPE_REMAP, GCM_TEXTURE_REMAP_TYPE_REMAP),
               "rsx_emit.h: the texture remap");
_Static_assert(RE_COLOR_MASK_B == GCM_COLOR_MASK_B && RE_COLOR_MASK_G == GCM_COLOR_MASK_G && RE_COLOR_MASK_R == GCM_COLOR_MASK_R &&
               RE_COLOR_MASK_A == GCM_COLOR_MASK_A, "rsx_emit.h: colour masks");
_Static_assert(RE_PARAM_FLOAT == PARAM_FLOAT && RE_PARAM_FLOAT4 == PARAM_FLOAT4 && RE_PARAM_FLOAT3x4 == PARAM_FLOAT3x4 &&
               RE_PARAM_FLOAT4x3 == PARAM_FLOAT4x3, "rsx_emit.h: parameter types");
/* ... and its program structures are librsx's */
_Static_assert(sizeof(re_vp) == sizeof(rsxVertexProgram) && offsetof(re_vp, ucode_off) == offsetof(rsxVertexProgram, ucode_off) &&
               offsetof(re_vp, const_start) == offsetof(rsxVertexProgram, const_start) &&
               offsetof(re_vp, insn_start) == offsetof(rsxVertexProgram, insn_start), "rsx_emit.h: re_vp");
_Static_assert(sizeof(re_fp) == sizeof(rsxFragmentProgram) && offsetof(re_fp, fp_control) == offsetof(rsxFragmentProgram, fp_control) &&
               offsetof(re_fp, texcoord3d) == offsetof(rsxFragmentProgram, texcoord3D), "rsx_emit.h: re_fp");
_Static_assert(sizeof(re_const) == sizeof(rsxProgramConst) && offsetof(re_const, is_internal) == offsetof(rsxProgramConst, is_internal) &&
               offsetof(re_const, values) == offsetof(rsxProgramConst, values), "rsx_emit.h: re_const");

#define REC_WORDS 8192
static uint32_t rec_buf[REC_WORDS];
static unsigned rec_calls, rec_bad, rec_kinds;
static uint64_t rec_words;
static const char *rec_seen[40];            /* the functions called so far */

static void rec_compare(const char *name, const uint32_t *real, const uint32_t *real_end, const uint32_t *own_end)
{
	const size_t n = (size_t)(real_end - real), m = (size_t)(own_end - rec_buf);
	size_t i;
	int k;

	rec_calls++;
	rec_words += n;
	for (k = 0; k < 40 && rec_seen[k] && rec_seen[k] != name; k++)
		;
	if (k < 40 && !rec_seen[k]) {
		rec_seen[k] = name;
		rec_kinds++;
	}
	for (i = 0; i < n && i < m && real[i] == rec_buf[i]; i++)
		;
	if (n == m && i == n)
		return;
	if (rec_bad++ < 12)
		log_line("RSXEMIT %s: librsx wrote %u words, ours %u; the first difference at word %u: %08x / %08x", name, (unsigned)n,
		         (unsigned)m, (unsigned)i, i < n ? (unsigned)real[i] : 0u, i < m ? (unsigned)rec_buf[i] : 0u);
}

static void rec_report(const char *name)
{
	char list[900];
	int o = 0, k;

	log_line("%s: RSXEMIT check: %u calls of %u functions, %llu words compared with librsx's: %u calls differ%s", name, rec_calls,
	         rec_kinds, (unsigned long long)rec_words, rec_bad, rec_bad ? "  <== DIFFERS" : "");
	list[0] = 0;
	for (k = 0; k < 40 && rec_seen[k] && o < (int)sizeof(list) - 40; k++)
		o += snprintf(list + o, sizeof(list) - (size_t)o, " %s", rec_seen[k] + 3);   /* (without "rsx") */
	log_line("%s: RSXEMIT functions compared so far:%s", name, list);
}

/* librsx's call on the real context c, ours on the scratch context s_ */
#define REC(name, real_call, own_call) do {                                                   \
	gcmContextData s_;                                                                            \
	const uint32_t *const a_ = (const uint32_t *)c->current;                                      \
	s_.begin = (__typeof__(s_.begin))rec_buf;                                                     \
	s_.current = (__typeof__(s_.current))rec_buf;                                                 \
	s_.end = (__typeof__(s_.end))(rec_buf + REC_WORDS);                                           \
	s_.callback = 0;                                                                              \
	real_call;                                                                                    \
	own_call;                                                                                     \
	rec_compare(name, a_, (const uint32_t *)c->current, (const uint32_t *)s_.current);            \
} while (0)

#define REC_VP(vp)  ((rsxVertexProgram *)(uintptr_t)(vp))

static inline void rec_set_write_backend_label(gcmContextData *c, uint8_t index, uint32_t value)
{
	REC("rsxSetWriteBackendLabel", rsxSetWriteBackendLabel(c, index, value), re_set_write_backend_label(&s_, index, value));
}

static inline void rec_set_wait_label(gcmContextData *c, uint8_t index, uint32_t value)
{
	REC("rsxSetWaitLabel", rsxSetWaitLabel(c, index, value), re_set_wait_label(&s_, index, value));
}

static void rec_surface(gcmSurface *g, const re_surface *s)
{
	int i;

	memset(g, 0, sizeof(*g));
	g->type = s->type;
	g->antiAlias = s->antialias;
	g->colorFormat = s->color_format;
	g->colorTarget = s->color_target;
	for (i = 0; i < RE_MRT; i++) {
		g->colorLocation[i] = s->color_location[i];
		g->colorOffset[i] = s->color_offset[i];
		g->colorPitch[i] = s->color_pitch[i];
	}
	g->depthFormat = s->depth_format;
	g->depthLocation = s->depth_location;
	g->depthOffset = s->depth_offset;
	g->depthPitch = s->depth_pitch;
	g->width = s->width;
	g->height = s->height;
	g->x = s->x;
	g->y = s->y;
}

static void rec_texture(gcmTexture *g, const re_texture *t)
{
	memset(g, 0, sizeof(*g));
	g->format = t->format;
	g->mipmap = t->mipmap;
	g->dimension = t->dimension;
	g->cubemap = t->cubemap;
	g->remap = t->remap;
	g->width = t->width;
	g->height = t->height;
	g->depth = t->depth;
	g->location = t->location;
	g->pitch = t->pitch;
	g->offset = t->offset;
}

static inline void rec_set_surface(gcmContextData *c, const re_surface *s)
{
	gcmSurface g;

	rec_surface(&g, s);
	REC("rsxSetSurface", rsxSetSurface(c, &g), re_set_surface(&s_, s));
}

static inline void rec_set_viewport(gcmContextData *c, uint16_t x, uint16_t y, uint16_t width, uint16_t height, float min, float max,
                                    const float scale[4], const float offset[4])
{
	REC("rsxSetViewport", rsxSetViewport(c, x, y, width, height, min, max, scale, offset),
	    re_set_viewport(&s_, x, y, width, height, min, max, scale, offset));
}

static inline void rec_set_scissor(gcmContextData *c, uint16_t x, uint16_t y, uint16_t w, uint16_t h)
{
	REC("rsxSetScissor", rsxSetScissor(c, x, y, w, h), re_set_scissor(&s_, x, y, w, h));
}

static inline void rec_set_viewport_clip(gcmContextData *c, uint8_t sel, uint16_t width, uint16_t height)
{
	REC("rsxSetViewportClip", rsxSetViewportClip(c, sel, width, height), re_set_viewport_clip(&s_, sel, width, height));
}

#define REC_ENABLE(fn, rsxfn)                                                                 \
static inline void rec_##fn(gcmContextData *c, uint32_t v)                                    \
{                                                                                             \
	REC(#rsxfn, rsxfn(c, v), re_##fn(&s_, v));                                                    \
}
REC_ENABLE(set_depth_test_enable, rsxSetDepthTestEnable)
REC_ENABLE(set_depth_write_enable, rsxSetDepthWriteEnable)
REC_ENABLE(set_stencil_test_enable, rsxSetStencilTestEnable)
REC_ENABLE(set_alpha_test_enable, rsxSetAlphaTestEnable)
REC_ENABLE(set_blend_enable, rsxSetBlendEnable)
REC_ENABLE(set_logic_op_enable, rsxSetLogicOpEnable)
REC_ENABLE(set_cull_face_enable, rsxSetCullFaceEnable)
REC_ENABLE(set_dither_enable, rsxSetDitherEnable)
REC_ENABLE(set_color_mask, rsxSetColorMask)
REC_ENABLE(set_color_mask_mrt, rsxSetColorMaskMrt)
REC_ENABLE(invalidate_texture_cache, rsxInvalidateTextureCache)

static inline void rec_set_zminmax_control(gcmContextData *c, uint8_t cull_near_far, uint8_t z_clamp, uint8_t cull_ignore_w)
{
	REC("rsxSetZMinMaxControl", rsxSetZMinMaxControl(c, cull_near_far, z_clamp, cull_ignore_w),
	    re_set_zminmax_control(&s_, cull_near_far, z_clamp, cull_ignore_w));
}

static inline void rec_load_vertex_program(gcmContextData *c, const re_vp *vp, const void *ucode)
{
	REC("rsxLoadVertexProgram", rsxLoadVertexProgram(c, REC_VP(vp), (void *)(uintptr_t)ucode), re_load_vertex_program(&s_, vp, ucode));
}

static inline void rec_set_vp_parameter(gcmContextData *c, const re_vp *vp, const re_const *param, const float *value)
{
	REC("rsxSetVertexProgramParameter",
	    rsxSetVertexProgramParameter(c, REC_VP(vp), (rsxProgramConst *)(uintptr_t)param, (f32 *)(uintptr_t)value),
	    re_set_vp_parameter(&s_, vp, param, value));
}

static inline void rec_load_fragment_program_location(gcmContextData *c, const re_fp *fp, uint32_t offset, uint32_t location)
{
	REC("rsxLoadFragmentProgramLocation", rsxLoadFragmentProgramLocation(c, (rsxFragmentProgram *)(uintptr_t)fp, offset, location),
	    re_load_fragment_program_location(&s_, fp, offset, location));
}

static inline void rec_invalidate_vertex_cache(gcmContextData *c)
{
	REC("rsxInvalidateVertexCache", rsxInvalidateVertexCache(c), re_invalidate_vertex_cache(&s_));
}

static inline void rec_load_texture(gcmContextData *c, uint8_t unit, const re_texture *t)
{
	gcmTexture g;

	rec_texture(&g, t);
	REC("rsxLoadTexture", rsxLoadTexture(c, unit, &g), re_load_texture(&s_, unit, t));
}

static inline void rec_texture_control(gcmContextData *c, uint8_t unit, uint32_t enable, uint16_t minlod, uint16_t maxlod, uint8_t maxaniso)
{
	REC("rsxTextureControl", rsxTextureControl(c, unit, enable, minlod, maxlod, maxaniso),
	    re_texture_control(&s_, unit, enable, minlod, maxlod, maxaniso));
}

static inline void rec_texture_filter(gcmContextData *c, uint8_t unit, uint16_t bias, uint8_t min, uint8_t mag, uint8_t conv)
{
	REC("rsxTextureFilter", rsxTextureFilter(c, unit, bias, min, mag, conv), re_texture_filter(&s_, unit, bias, min, mag, conv));
}

static inline void rec_texture_wrap_mode(gcmContextData *c, uint8_t unit, uint8_t wraps, uint8_t wrapt, uint8_t wrapr,
                                         uint8_t unsigned_remap, uint8_t zfunc, uint8_t gamma)
{
	REC("rsxTextureWrapMode", rsxTextureWrapMode(c, unit, wraps, wrapt, wrapr, unsigned_remap, zfunc, gamma),
	    re_texture_wrap_mode(&s_, unit, wraps, wrapt, wrapr, unsigned_remap, zfunc, gamma));
}

static inline void rec_bind_vertex_array_attrib(gcmContextData *c, uint8_t attr, uint16_t frequency, uint32_t offset, uint8_t stride,
                                                uint8_t elems, uint8_t dtype, uint8_t location)
{
	REC("rsxBindVertexArrayAttrib", rsxBindVertexArrayAttrib(c, attr, frequency, offset, stride, elems, dtype, location),
	    re_bind_vertex_array_attrib(&s_, attr, frequency, offset, stride, elems, dtype, location));
}

static inline void rec_draw_vertex_array(gcmContextData *c, uint32_t type, uint32_t start, uint32_t count)
{
	REC("rsxDrawVertexArray", rsxDrawVertexArray(c, type, start, count), re_draw_vertex_array(&s_, type, start, count));
}

static inline void rec_draw_index_array(gcmContextData *c, uint8_t type, uint32_t offset, uint32_t count, uint8_t data_type,
                                        uint8_t location)
{
	REC("rsxDrawIndexArray", rsxDrawIndexArray(c, type, offset, count, data_type, location),
	    re_draw_index_array(&s_, type, offset, count, data_type, location));
}

/* ---- the self-test: every function with made-up arguments, librsx's into one scratch buffer and ours into another.
   It reaches what a decoding run does not: the wait label, vertex array draws, index draws that are large or start
   off a 128-byte boundary, the constant types the programs do not have --------------------------------------------- */

static uint32_t rec_buf2[REC_WORDS];
static unsigned rec_self_calls, rec_self_bad, rec_self_kinds;
static const char *rec_self_seen[40];

static void rec_scratch(gcmContextData *s, uint32_t *buf)
{
	s->begin = (__typeof__(s->begin))buf;
	s->current = (__typeof__(s->current))buf;
	s->end = (__typeof__(s->end))(buf + REC_WORDS);
	s->callback = 0;
}

static void rec_self_compare(const char *name, const gcmContextData *a, const gcmContextData *b)
{
	const size_t n = (size_t)((const uint32_t *)a->current - rec_buf), m = (size_t)((const uint32_t *)b->current - rec_buf2);
	size_t i;
	int k;

	rec_self_calls++;
	for (k = 0; k < 40 && rec_self_seen[k] && rec_self_seen[k] != name; k++)
		;
	if (k < 40 && !rec_self_seen[k]) {
		rec_self_seen[k] = name;
		rec_self_kinds++;
	}
	for (i = 0; i < n && i < m && rec_buf[i] == rec_buf2[i]; i++)
		;
	if (n == m && i == n)
		return;
	if (rec_self_bad++ < 12)
		log_line("RSXEMIT self-test %s (call %u): librsx wrote %u words, ours %u; the first difference at word %u: %08x / %08x",
		         name, rec_self_calls, (unsigned)n, (unsigned)m, (unsigned)i, i < n ? (unsigned)rec_buf[i] : 0u,
		         i < m ? (unsigned)rec_buf2[i] : 0u);
}

#define RECS(name, real_call, own_call) do {                                                  \
	gcmContextData a_, b_;                                                                        \
	rec_scratch(&a_, rec_buf);                                                                    \
	rec_scratch(&b_, rec_buf2);                                                                   \
	real_call;                                                                                    \
	own_call;                                                                                     \
	rec_self_compare(name, &a_, &b_);                                                             \
} while (0)

static void rec_selftest(const re_vp *const *vps, int nvp, const re_fp *const *fps, int nfp)
{
	static const uint32_t vals[8] = { 0, 1, 2, 0x100, 0x12345678u, 0x00ff00ffu, 0xff00ff00u, 0xffffffffu };
	static const uint8_t idxs[7] = { 0, 1, 64, 200, 201, 210, 255 };
	static const float fl[20] = { 0.0f, 1.0f, -1.0f, 0.5f, 2048.0f, -64.0f, 3.25f, 1.0f / 2048.0f, 7.0f, -3.0f,
		                          4096.0f, 0.125f, 9.0f, 10.0f, 11.0f, 12.0f, 13.0f, -14.0f, 15.5f, 16.0f };
	static const uint16_t dims[6][2] = { { 64, 64 }, { 2560, 280 }, { 2304, 2464 }, { 1, 1 }, { 4095, 4096 }, { 2720, 1472 } };
	static const uint32_t vcounts[10] = { 1, 4, 255, 256, 257, 16384, 0x7ff * 256, 0x7ff * 256 + 1, 0x7ff * 256 + 300, 1200000 };
	static const uint32_t icounts[12] = { 0, 1, 6, 62, 63, 64, 255, 256, 257, 24576, 0x7ff00, 0x7ff00 * 2 + 5 };
	static const uint32_t ioffs[6] = { 0, 128, 2, 126, 4, 0x100010 };
	unsigned i, j, k;

	for (i = 0; i < 7; i++)
		for (j = 0; j < 8; j++) {
			RECS("rsxSetWriteBackendLabel", rsxSetWriteBackendLabel(&a_, idxs[i], vals[j]),
			     re_set_write_backend_label(&b_, idxs[i], vals[j]));
			RECS("rsxSetWaitLabel", rsxSetWaitLabel(&a_, idxs[i], vals[j]), re_set_wait_label(&b_, idxs[i], vals[j]));
		}
	for (i = 0; i < 6; i++)
		for (j = 0; j < 4; j++) {
			re_surface s;
			gcmSurface g;

			memset(&s, 0, sizeof(s));
			s.type = (uint8_t)(1 + (j & 1));
			s.antialias = j == 3 ? 3 : 0;
			s.color_format = j ? 8 : 9;
			s.color_target = (uint8_t)j;
			for (k = 0; k < RE_MRT; k++) {
				s.color_location[k] = (uint8_t)((i + k) & 1);
				s.color_offset[k] = 0x1000 * (i + 1) + k * 0x40;
				s.color_pitch[k] = 64u << k;
			}
			s.depth_format = (uint8_t)(1 + (j & 1));
			s.depth_location = (uint8_t)(j & 1);
			s.depth_offset = 0x40 * j;
			s.depth_pitch = 64 * (j + 1);
			s.width = dims[i][0];
			s.height = dims[i][1];
			s.x = (uint16_t)(j * 3);
			s.y = (uint16_t)(j * 5);
			rec_surface(&g, &s);
			RECS("rsxSetSurface", rsxSetSurface(&a_, &g), re_set_surface(&b_, &s));
			RECS("rsxSetScissor", rsxSetScissor(&a_, s.x, s.y, s.width, s.height), re_set_scissor(&b_, s.x, s.y, s.width, s.height));
			RECS("rsxSetViewportClip", rsxSetViewportClip(&a_, (u8)(i + j) & 7, s.width, s.height),
			     re_set_viewport_clip(&b_, (uint8_t)(i + j) & 7, s.width, s.height));
			RECS("rsxSetViewport", rsxSetViewport(&a_, s.x, s.y, s.width, s.height, fl[i], fl[j + 1], fl + i, fl + 4 + j),
			     re_set_viewport(&b_, s.x, s.y, s.width, s.height, fl[i], fl[j + 1], fl + i, fl + 4 + j));
		}
	for (j = 0; j < 8; j++) {
		const uint32_t v = vals[j];

		RECS("rsxSetDepthTestEnable", rsxSetDepthTestEnable(&a_, v), re_set_depth_test_enable(&b_, v));
		RECS("rsxSetDepthWriteEnable", rsxSetDepthWriteEnable(&a_, v), re_set_depth_write_enable(&b_, v));
		RECS("rsxSetStencilTestEnable", rsxSetStencilTestEnable(&a_, v), re_set_stencil_test_enable(&b_, v));
		RECS("rsxSetAlphaTestEnable", rsxSetAlphaTestEnable(&a_, v), re_set_alpha_test_enable(&b_, v));
		RECS("rsxSetBlendEnable", rsxSetBlendEnable(&a_, v), re_set_blend_enable(&b_, v));
		RECS("rsxSetLogicOpEnable", rsxSetLogicOpEnable(&a_, v), re_set_logic_op_enable(&b_, v));
		RECS("rsxSetCullFaceEnable", rsxSetCullFaceEnable(&a_, v), re_set_cull_face_enable(&b_, v));
		RECS("rsxSetDitherEnable", rsxSetDitherEnable(&a_, v), re_set_dither_enable(&b_, v));
		RECS("rsxSetColorMask", rsxSetColorMask(&a_, v), re_set_color_mask(&b_, v));
		RECS("rsxSetColorMaskMrt", rsxSetColorMaskMrt(&a_, v), re_set_color_mask_mrt(&b_, v));
		RECS("rsxInvalidateTextureCache", rsxInvalidateTextureCache(&a_, v), re_invalidate_texture_cache(&b_, v));
		RECS("rsxSetZMinMaxControl", rsxSetZMinMaxControl(&a_, j & 1, (j >> 1) & 1, (j >> 2) & 1),
		     re_set_zminmax_control(&b_, j & 1, (j >> 1) & 1, (j >> 2) & 1));
	}
	RECS("rsxInvalidateVertexCache", rsxInvalidateVertexCache(&a_), re_invalidate_vertex_cache(&b_));
	/* the vertex programs, each of their constants, and constants of every type on the first program */
	for (i = 0; i < (unsigned)nvp; i++) {
		const re_vp *vp = vps[i];
		const re_const *kc = re_vp_consts(vp);
		uint32_t bytes;
		const void *uc = re_vp_ucode(vp, &bytes);

		RECS("rsxLoadVertexProgram", rsxLoadVertexProgram(&a_, REC_VP(vp), (void *)(uintptr_t)uc), re_load_vertex_program(&b_, vp, uc));
		for (j = 0; j < vp->num_const; j++)
			RECS("rsxSetVertexProgramParameter",
			     rsxSetVertexProgramParameter(&a_, REC_VP(vp), (rsxProgramConst *)(uintptr_t)&kc[j], (f32 *)(uintptr_t)(fl + (j & 3))),
			     re_set_vp_parameter(&b_, vp, &kc[j], fl + (j & 3)));
	}
	for (i = 0; i <= 18; i++)
		for (j = 1; j <= 4; j++) {
			re_const kc;

			memset(&kc, 0, sizeof(kc));
			kc.index = 3 + i;
			kc.type = (uint8_t)i;
			kc.count = (uint8_t)j;
			RECS("rsxSetVertexProgramParameter",
			     rsxSetVertexProgramParameter(&a_, REC_VP(vps[0]), (rsxProgramConst *)&kc, (f32 *)(uintptr_t)(fl + j)),
			     re_set_vp_parameter(&b_, vps[0], &kc, fl + j));
		}
	for (i = 0; i < (unsigned)nfp; i++)
		for (j = 0; j < 8; j++)
			RECS("rsxLoadFragmentProgramLocation",
			     rsxLoadFragmentProgramLocation(&a_, (rsxFragmentProgram *)(uintptr_t)fps[i], vals[j], j & 1),
			     re_load_fragment_program_location(&b_, fps[i], vals[j], j & 1));
	/* textures */
	for (i = 0; i < 6; i++)
		for (j = 0; j < 4; j++) {
			const uint8_t unit = (uint8_t)(j * 5);          /* 0, 5, 10, 15 */
			re_texture t;
			gcmTexture g;

			memset(&t, 0, sizeof(t));
			t.format = (uint8_t)(j == 3 ? 0xA5 : RE_TEX_B8 | RE_TEX_LIN | (j ? RE_TEX_UNRM : 0));
			t.mipmap = (uint8_t)(1 + j);
			t.dimension = (uint8_t)(1 + (j % 3));
			t.cubemap = (uint8_t)(j == 2);
			t.remap = j ? vals[4 + (i & 3)] : RE_TEX_REMAP_B_TO_ALL;
			t.width = dims[i][0];
			t.height = dims[i][1];
			t.depth = (uint16_t)(1 + j);
			t.location = (uint8_t)(i & 1);
			t.pitch = 64u * (i + 1) * (j + 1);
			t.offset = 0x400000u * i + 0x80 * j;
			rec_texture(&g, &t);
			RECS("rsxLoadTexture", rsxLoadTexture(&a_, unit, &g), re_load_texture(&b_, unit, &t));
			RECS("rsxTextureControl", rsxTextureControl(&a_, unit, i & 1, (u16)(j * 0x155), (u16)(i * 0x266), (u8)(j * 2)),
			     re_texture_control(&b_, unit, i & 1, (uint16_t)(j * 0x155), (uint16_t)(i * 0x266), (uint8_t)(j * 2)));
			RECS("rsxTextureFilter", rsxTextureFilter(&a_, unit, (u16)(i * 0x3333), (u8)(1 + i), (u8)(1 + (j & 1)), (u8)(1 + j)),
			     re_texture_filter(&b_, unit, (uint16_t)(i * 0x3333), (uint8_t)(1 + i), (uint8_t)(1 + (j & 1)), (uint8_t)(1 + j)));
			RECS("rsxTextureWrapMode", rsxTextureWrapMode(&a_, unit, (u8)(1 + i), (u8)(1 + j), (u8)(3 + (i & 3)), (u8)(j & 1), (u8)i, (u8)(j & 1)),
			     re_texture_wrap_mode(&b_, unit, (uint8_t)(1 + i), (uint8_t)(1 + j), (uint8_t)(3 + (i & 3)), (uint8_t)(j & 1), (uint8_t)i,
			                          (uint8_t)(j & 1)));
		}
	/* vertex attributes and draws */
	for (i = 0; i < 8; i++)
		for (j = 0; j < 4; j++) {
			static const uint8_t attrs[4] = { 0, 8, 10, 15 }, strides[4] = { 16, 48, 4, 255 }, types[4] = { 5, 7, 2, 1 };

			RECS("rsxBindVertexArrayAttrib",
			     rsxBindVertexArrayAttrib(&a_, attrs[j], (u16)(i & 1), vals[i] & 0x0fffffffu, strides[(i + j) & 3], (u8)(1 + (i & 3)), types[j], (u8)(i >> 2 & 1)),
			     re_bind_vertex_array_attrib(&b_, attrs[j], (uint16_t)(i & 1), vals[i] & 0x0fffffffu, strides[(i + j) & 3],
			                                 (uint8_t)(1 + (i & 3)), types[j], (uint8_t)(i >> 2 & 1)));
		}
	for (i = 0; i < 10; i++)
		for (j = 0; j < 2; j++)
			RECS("rsxDrawVertexArray", rsxDrawVertexArray(&a_, j ? RE_TYPE_QUADS : RE_TYPE_TRIANGLES, j * 7, vcounts[i]),
			     re_draw_vertex_array(&b_, j ? RE_TYPE_QUADS : RE_TYPE_TRIANGLES, j * 7, vcounts[i]));
	for (i = 0; i < 12; i++)
		for (j = 0; j < 6; j++)
			for (k = 0; k < 2; k++)
				RECS("rsxDrawIndexArray", rsxDrawIndexArray(&a_, k ? RE_TYPE_QUADS : RE_TYPE_TRIANGLES, ioffs[j], icounts[i], (u8)k, (u8)(j & 1)),
				     re_draw_index_array(&b_, k ? RE_TYPE_QUADS : RE_TYPE_TRIANGLES, ioffs[j], icounts[i], (uint8_t)k, (uint8_t)(j & 1)));
	log_line("RSXEMIT self-test: %u calls of %u functions with made-up arguments, ours against librsx's: %u differ%s", rec_self_calls,
	         rec_self_kinds, rec_self_bad, rec_self_bad ? "  <== DIFFERS" : "");
}

#define re_set_write_backend_label        rec_set_write_backend_label
#define re_set_wait_label                 rec_set_wait_label
#define re_set_surface                    rec_set_surface
#define re_set_viewport                   rec_set_viewport
#define re_set_scissor                    rec_set_scissor
#define re_set_viewport_clip              rec_set_viewport_clip
#define re_set_depth_test_enable          rec_set_depth_test_enable
#define re_set_depth_write_enable         rec_set_depth_write_enable
#define re_set_stencil_test_enable        rec_set_stencil_test_enable
#define re_set_alpha_test_enable          rec_set_alpha_test_enable
#define re_set_blend_enable               rec_set_blend_enable
#define re_set_logic_op_enable            rec_set_logic_op_enable
#define re_set_cull_face_enable           rec_set_cull_face_enable
#define re_set_dither_enable              rec_set_dither_enable
#define re_set_color_mask                 rec_set_color_mask
#define re_set_color_mask_mrt             rec_set_color_mask_mrt
#define re_set_zminmax_control            rec_set_zminmax_control
#define re_load_vertex_program            rec_load_vertex_program
#define re_set_vp_parameter               rec_set_vp_parameter
#define re_load_fragment_program_location rec_load_fragment_program_location
#define re_invalidate_vertex_cache        rec_invalidate_vertex_cache
#define re_invalidate_texture_cache       rec_invalidate_texture_cache
#define re_load_texture                   rec_load_texture
#define re_texture_control                rec_texture_control
#define re_texture_filter                 rec_texture_filter
#define re_texture_wrap_mode              rec_texture_wrap_mode
#define re_bind_vertex_array_attrib       rec_bind_vertex_array_attrib
#define re_draw_vertex_array              rec_draw_vertex_array
#define re_draw_index_array               rec_draw_index_array

#endif
