/* render_rsx.c - TEE Media Player PS3: the renderer's PS3 backend (src/render/rinternal.h): the RSX through
   PSL1GHT's librsx / libgcm.

   The display: gcm at the display's current mode, two colour buffers (X8R8G8B8) in the RSX's local memory, a flip at
   the vertical blank (GCM_FLIP_VSYNC). mp_r_begin waits for the previous frame's flip (with a time limit, as TEE VP9's
   gfx.c: a lost flip must not hang the app) - so the PPU is never more than one frame ahead and the buffer it draws
   into is off the screen.

   Main memory mapped for the RSX (rsxInit's IO area): the command buffer, then two vertex regions (frame parity) the
   core writes its quads into directly. The command buffer is TEE VP9's gfx.c's: libgcm cuts it into 32 KB segments and
   calls a callback at each end - that callback once hung the RSX (TEE VP9 3.39), so the context's end is moved to the
   buffer's own end and the buffer starts over at its beginning before a frame whenever less than a frame's worst case
   is left (the RSX has read everything by then: the previous flip has happened). Every wait has a time limit; a wait
   sleeps (usleep), it does not spin.

   Programs: the vertex program quad.vpo and the fragment programs fill / shape / rgba / a8 / sdf / yuv .fpo of
   player/ps3/shaders, assembled by cgcomp -a and linked as data by the build (player/ps3/Makefile: <name>_fpo.h,
   <name>_vpo.h); the fragment programs' code is copied into local memory once. The viewport maps window = pixel
   exactly (scale = offset = 2048, the vertex program divides by 2048: TEE VP9's way). Blending: ONE,
   ONE_MINUS_SRC_ALPHA (the programs give premultiplied colour, as the Mac backend). The clip: the scissor (and the
   core clips the quads to it already).

   Textures: in local memory, linear, unnormalised coordinates, bilinear, clamped to the edge; RGBA8 stored as
   A8R8G8B8 premultiplied (rs_premul8, as the Mac), A8 / SDF8 as B8 remapped into all four channels. A texture the core
   frees stays until the frames that may draw it are done (a back-end label counts finished frames).

   Pictures: mp_r_register_memory maps the decoder's picture block for the RSX (gcmMapMainMemory over whole megabytes,
   as TEE VP9's vshow.c) and the planes are sampled where the decoder wrote them; planes outside a registered block, or
   at an offset / pitch the RSX cannot take, are copied into a staging area in local memory (one a frame parity, grown
   once to the size needed).

   mp_r_screenshot waits until the RSX is idle and reads the last finished colour buffer back into a 24-bit BMP. */
#include <malloc.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <ppu-types.h>
#include <lv2/systime.h>
#include <rsx/rsx.h>
#include <sysutil/video.h>

#include "../../core/mp_plat.h"
#include "../../render/rinternal.h"

#include "a8_fpo.h"
#include "fill_fpo.h"
#include "quad_vpo.h"
#include "rgba_fpo.h"
#include "sdf_fpo.h"
#include "shape_fpo.h"
#include "yuv_fpo.h"

#define MB (1024u * 1024u)
#define CB_SIZE MB                            /* the command buffer */
#define FRAME_CMD_MAX (512u * 1024u)          /* a frame's commands at most (1024 batches of <= 128 words) */
#define BATCH_CMD_MAX 512u                    /* bytes one batch writes at most */
#define VTX_BYTES ((uint32_t)(MP_RB_MAX_QUADS * 4 * sizeof(mp_rvtx)))
#define VTX_REGION ((VTX_BYTES + 127u) & ~127u)
#define HOST_SIZE ((CB_SIZE + 2u * VTX_REGION + MB - 1u) & ~(MB - 1u))
#define WAIT_US 500000
#define LABEL_IDLE 254                        /* (labels 0 - 63 belong to the system) */
#define LABEL_FRAME 253                       /* frame + 1 when the back end has finished the frame */
#define REMAP_ARGB 0x0000AAE4u                /* A, R, G, B from A, R, G, B */
#define REMAP_B_ALL 0x0000AAFFu               /* every channel from B (TEE VP9's vshow.c) */
#define TEX_PITCH_ALIGN 64u
#define COLOR_ALIGN 65536u

typedef struct {
	gcmTexture t;
	void *mem;
	int64_t freed;                        /* -1 alive; else the frame being built when the core freed it */
} rsx_tex;

typedef struct {
	const uint8_t *base;                  /* the mapped range: whole megabytes */
	uint32_t size, offset;
	int used, ours;                       /* ours: mapped here (else it lay in memory mapped already) */
} rsx_mem;

static struct {
	int ok;
	gcmContextData *ctx;
	void *host;
	u32 *cb_begin, *cb_end;               /* the command buffer's first segment, its end moved to the buffer's end */
	u32 cb_offset;
	u32 w, h, pitch;
	u32 *color[2];
	u32 color_off[2];
	u32 cur;                              /* the buffer drawn next */
	int flip_pending, have_frame;
	int64_t frame;                        /* the frame being built */
	int64_t submitted;                    /* the last frame handed to the RSX (-1: none) */
	u32 sync;
	mp_rvtx *vtx[2];
	u32 vtx_off[2];
	void *fp_mem[MP_PROG_COUNT];
	u32 fp_off[MP_PROG_COUNT];
	const rsxFragmentProgram *fp[MP_PROG_COUNT];
	const rsxVertexProgram *vp;
	void *vp_ucode;
	rsxProgramConst *vc_scale, *vc_offset;
	rsx_tex *dead[MP_RB_MAX_TEX];
	int ndead;
	rsx_mem mem[MP_RB_MAX_MEM];
	void *stage[2];
	u32 stage_size[2], stage_off[2];
	int warned_wait, warned_cmd, warned_stage;
	int each_quad;                        /* mp_rsx_draw_each_quad */
} X;

void mp_rsx_draw_each_quad(int on)
{
	X.each_quad = on;
}

static u32 align_up(u32 v, u32 a)
{
	return (v + a - 1u) & ~(a - 1u);
}

/* ---- waiting -------------------------------------------------------------------------------------------------- */
static int wait_label(u8 index, u32 value)
{
	const s64 t0 = sysGetSystemTime();

	while ((s32)(*(vu32 *)gcmGetLabelAddress(index) - value) < 0) {
		if (sysGetSystemTime() - t0 > WAIT_US)
			return -1;
		usleep(30);
	}
	return 0;
}

/* the RSX has finished everything written so far (TEE VP9's gfx.c wait_idle) */
static void wait_idle(void)
{
	rsxSetWriteBackendLabel(X.ctx, LABEL_IDLE, X.sync);
	rsxSetWaitLabel(X.ctx, LABEL_IDLE, X.sync);
	X.sync++;
	rsxSetWriteBackendLabel(X.ctx, LABEL_IDLE, X.sync);
	rsxFlushBuffer(X.ctx);
	if (wait_label(LABEL_IDLE, X.sync) != 0 && !X.warned_wait++)
		mp_log("render_rsx: the RSX did not get idle within %d ms", WAIT_US / 1000);
	X.sync++;
}

static void wait_flip(void)
{
	const s64 t0 = sysGetSystemTime();

	if (!X.flip_pending)
		return;
	while (gcmGetFlipStatus() != 0) {
		if (sysGetSystemTime() - t0 > WAIT_US) {
			if (!X.warned_wait++)
				mp_log("render_rsx: no flip within %d ms - going on", WAIT_US / 1000);
			break;
		}
		usleep(200);
	}
	gcmResetFlipStatus();
	X.flip_pending = 0;
}

/* frames up to `frame` are finished by the RSX's back end */
static int frame_done(int64_t frame)
{
	return (s32)(*(vu32 *)gcmGetLabelAddress(LABEL_FRAME) - (u32)(frame + 1)) >= 0;
}

/* the command buffer starts over at its beginning when less than a frame's worst case is left: the jump, then the
   RSX reads up to it (it has, almost: the frame before has flipped) */
static void cb_rewind(void)
{
	gcmControlRegister volatile *ctrl = gcmGetControlRegister();
	const s64 t0 = sysGetSystemTime();

	if ((u32)((u8 *)X.ctx->end - (u8 *)X.ctx->current) >= FRAME_CMD_MAX)
		return;
	rsxSetJumpCommand(X.ctx, X.cb_offset);
	__asm__ volatile("sync" ::: "memory");
	ctrl->put = X.cb_offset;
	while (ctrl->get != X.cb_offset) {
		if (sysGetSystemTime() - t0 > WAIT_US) {
			if (!X.warned_wait++)
				mp_log("render_rsx: the RSX did not reach the command buffer's start within %d ms", WAIT_US / 1000);
			break;
		}
		usleep(30);
	}
	X.ctx->begin = X.cb_begin;
	X.ctx->current = X.cb_begin;
	X.ctx->end = X.cb_end;
}

static u32 cb_room(void)
{
	return (u32)((u8 *)X.ctx->end - (u8 *)X.ctx->current);
}

/* ---- life ----------------------------------------------------------------------------------------------------- */
static int program(int i, const u8 *fpo)
{
	void *ucode;
	u32 size;

	X.fp[i] = (const rsxFragmentProgram *)(const void *)fpo;
	rsxFragmentProgramGetUCode(X.fp[i], &ucode, &size);
	X.fp_mem[i] = rsxMemalign(64, size);
	if (!X.fp_mem[i] || rsxAddressToOffset(X.fp_mem[i], &X.fp_off[i]) != 0)
		return -1;
	memcpy(X.fp_mem[i], ucode, size);
	return 0;
}

int mp_rb_init(int *w, int *h, double *hz)
{
	videoState state;
	videoResolution res;
	videoConfiguration vc;
	u32 size;
	int i;

	{
		const int each = X.each_quad;

		memset(&X, 0, sizeof(X));
		X.each_quad = each;
	}
	X.sync = 1;
	X.submitted = -1;
	X.host = memalign(MB, HOST_SIZE);
	if (!X.host || rsxInit(&X.ctx, CB_SIZE, HOST_SIZE, X.host) != 0) {
		mp_log("render_rsx: rsxInit failed (%u bytes of main memory)", (unsigned)HOST_SIZE);
		return -1;
	}
	X.cb_begin = X.ctx->begin;
	X.cb_end = X.ctx->end;
	rsxAddressToOffset(X.cb_begin, &X.cb_offset);
	/* (gfx.c) the first segment's end moved to the buffer's: libgcm's segment callback is never reached */
	if ((u8 *)X.cb_begin == (u8 *)X.host + 0x1000 && (u8 *)X.cb_end < (u8 *)X.host + 0x8000) {
		X.cb_end = (u32 *)((u8 *)X.host + CB_SIZE - 256);
		X.ctx->end = X.cb_end;
	} else
		mp_log("render_rsx: unexpected command buffer layout (%p .. %p in %p) - libgcm's segments stay",
		       (void *)X.cb_begin, (void *)X.cb_end, X.host);
	for (i = 0; i < 2; i++) {
		X.vtx[i] = (mp_rvtx *)(void *)((u8 *)X.host + CB_SIZE + (u32)i * VTX_REGION);
		if (rsxAddressToOffset(X.vtx[i], &X.vtx_off[i]) != 0)
			return -1;
	}
	/* the display at its current mode */
	if (videoGetState(0, 0, &state) != 0 || videoGetResolution(state.displayMode.resolution, &res) != 0)
		return -1;
	memset(&vc, 0, sizeof(vc));
	vc.resolution = state.displayMode.resolution;
	vc.format = VIDEO_BUFFER_FORMAT_XRGB;
	vc.pitch = res.width * sizeof(u32);
	wait_idle();
	if (videoConfigure(0, &vc, NULL, 0) != 0)
		return -1;
	videoGetState(0, 0, &state);
	gcmSetFlipMode(GCM_FLIP_VSYNC);
	X.w = res.width;
	X.h = res.height;
	X.pitch = X.w * sizeof(u32);
	/* the colour buffers in whole 64 KB pages of their own (PSL1GHT allocates from the top down: whatever comes next
	   ends below a buffer's page): RPCS3 watches render targets and textures by page, and a texture sharing a page with
	   the buffer drawn into made it lose the rest of that frame - harmless on the RSX, kept apart all the same */
	for (i = 0; i < 2; i++) {
		X.color[i] = (u32 *)rsxMemalign(COLOR_ALIGN, align_up(X.h * X.pitch, COLOR_ALIGN));
		if (!X.color[i])
			return -1;
		memset(X.color[i], 0, X.h * X.pitch);
		rsxAddressToOffset(X.color[i], &X.color_off[i]);
		gcmSetDisplayBuffer((u32)i, X.color_off[i], X.pitch, X.w, X.h);
	}
	gcmResetFlipStatus();
	/* the programs */
	if (program(MP_PROG_FILL, fill_fpo) || program(MP_PROG_SHAPE, shape_fpo) || program(MP_PROG_RGBA, rgba_fpo) ||
	    program(MP_PROG_A8, a8_fpo) || program(MP_PROG_SDF, sdf_fpo) || program(MP_PROG_YUV, yuv_fpo)) {
		mp_log("render_rsx: no local memory for the fragment programs");
		return -1;
	}
	X.vp = (const rsxVertexProgram *)(const void *)quad_vpo;
	rsxVertexProgramGetUCode(X.vp, &X.vp_ucode, &size);
	X.vc_scale = rsxVertexProgramGetConst(X.vp, "posScale");
	X.vc_offset = rsxVertexProgramGetConst(X.vp, "posOffset");
	if (!X.vc_scale || !X.vc_offset) {
		mp_log("render_rsx: the vertex program has no posScale / posOffset");
		return -1;
	}
	/* the frame label starts at 0: no frame finished */
	rsxSetWriteBackendLabel(X.ctx, LABEL_FRAME, 0);
	wait_idle();
	X.ok = 1;
	*w = (int)X.w;
	*h = (int)X.h;
	*hz = (state.displayMode.refreshRates & VIDEO_REFRESH_50HZ) ? 50.0 : 60000.0 / 1001.0;
	mp_log("render_rsx: display %u x %u at %.2f Hz, %u KB of main memory mapped (commands %u KB, vertices 2 x %u KB), "
	       "colour buffers at local offsets 0x%x / 0x%x (%u KB each)", (unsigned)X.w, (unsigned)X.h, *hz,
	       (unsigned)(HOST_SIZE / 1024), (unsigned)(CB_SIZE / 1024), (unsigned)(VTX_REGION / 1024),
	       (unsigned)X.color_off[0], (unsigned)X.color_off[1], (unsigned)(X.h * X.pitch / 1024));
	return 0;
}

static void release_dead(int all)
{
	int i, n = 0;

	for (i = 0; i < X.ndead; i++) {
		rsx_tex *t = X.dead[i];

		if (all || frame_done(t->freed)) {
			rsxFree(t->mem);
			free(t);
		} else
			X.dead[n++] = t;
	}
	X.ndead = n;
}

void mp_rb_shutdown(void)
{
	int i;

	if (!X.ok)
		return;
	/* no app end with the RSX at work (TEE's rule): the flip under way, then idle */
	wait_flip();
	gcmSetWaitFlip(X.ctx);
	wait_idle();
	release_dead(1);
	for (i = 0; i < MP_RB_MAX_MEM; i++)
		if (X.mem[i].used && X.mem[i].ours)
			gcmUnmapEaIoAddress((void *)X.mem[i].base);
	for (i = 0; i < 2; i++)
		if (X.stage[i])
			rsxFree(X.stage[i]);
	for (i = 0; i < MP_PROG_COUNT; i++)
		if (X.fp_mem[i])
			rsxFree(X.fp_mem[i]);
	/* (the colour buffers stay: the display shows one of them until the app ends) */
	X.ok = 0;
}

/* ---- a frame -------------------------------------------------------------------------------------------------- */
mp_rvtx *mp_rb_begin(int64_t frame)
{
	if (!X.ok)
		return NULL;
	wait_flip();
	/* the vertex region of two frames ago is free once that frame is finished (it is: the last one has flipped) */
	if (frame >= 2 && !frame_done(frame - 2) && wait_label(LABEL_FRAME, (u32)(frame - 1)) != 0 && !X.warned_wait++)
		mp_log("render_rsx: frame %lld not finished by the RSX within %d ms", (long long)frame - 2, WAIT_US / 1000);
	release_dead(0);
	cb_rewind();
	X.frame = frame;
	return X.vtx[frame & 1];
}

static void set_surface(void)
{
	static const f32 scale[4] = { 2048.0f, 2048.0f, 0.5f, 0.0f }, offset[4] = { 2048.0f, 2048.0f, 0.5f, 0.0f };
	gcmSurface sf;
	int i;

	memset(&sf, 0, sizeof(sf));
	sf.type = GCM_SURFACE_TYPE_LINEAR;
	sf.antiAlias = GCM_SURFACE_CENTER_1;
	sf.colorFormat = GCM_SURFACE_X8R8G8B8;
	sf.colorTarget = GCM_SURFACE_TARGET_0;
	sf.colorLocation[0] = GCM_LOCATION_RSX;
	sf.colorOffset[0] = X.color_off[X.cur];
	sf.colorPitch[0] = X.pitch;
	for (i = 1; i < GCM_MAX_MRT_COUNT; i++) {
		sf.colorLocation[i] = GCM_LOCATION_RSX;
		sf.colorPitch[i] = 64;
	}
	sf.depthFormat = GCM_SURFACE_ZETA_Z24S8;
	sf.depthLocation = GCM_LOCATION_RSX;
	sf.depthPitch = 64;
	sf.width = (u16)X.w;
	sf.height = (u16)X.h;
	rsxSetSurface(X.ctx, &sf);
	rsxSetViewport(X.ctx, 0, 0, 4096, 4096, 0.0f, 1.0f, scale, offset);
	for (i = 0; i < 8; i++)
		rsxSetViewportClip(X.ctx, (u8)i, (u16)X.w, (u16)X.h);
	rsxSetScissor(X.ctx, 0, 0, (u16)X.w, (u16)X.h);
	rsxSetDepthTestEnable(X.ctx, GCM_FALSE);
	rsxSetDepthWriteEnable(X.ctx, GCM_FALSE);
	rsxSetStencilTestEnable(X.ctx, GCM_FALSE);
	rsxSetAlphaTestEnable(X.ctx, GCM_FALSE);
	rsxSetCullFaceEnable(X.ctx, GCM_FALSE);
	rsxSetDitherEnable(X.ctx, GCM_FALSE);
	rsxSetLogicOpEnable(X.ctx, GCM_FALSE);
	rsxSetZMinMaxControl(X.ctx, GCM_FALSE, GCM_TRUE, GCM_FALSE);
	rsxSetColorMask(X.ctx, GCM_COLOR_MASK_B | GCM_COLOR_MASK_G | GCM_COLOR_MASK_R | GCM_COLOR_MASK_A);
	rsxSetColorMaskMrt(X.ctx, 0);
}

static void bind_vertices(void)
{
	static const u8 attr[6] = { GCM_VERTEX_ATTRIB_POS, 8, 9, 10, 11, 12 };
	static const u32 at[6] = { 0, 8, 24, 40, 56, 72 };
	static const u8 elems[6] = { 2, 4, 4, 4, 4, 4 };
	static const f32 sc[4] = { 1.0f / 2048.0f, 1.0f / 2048.0f, 0.0f, 0.0f }, of[4] = { -1.0f, -1.0f, 0.0f, 1.0f };
	const u32 base = X.vtx_off[X.frame & 1];
	int i;

	rsxLoadVertexProgram(X.ctx, X.vp, X.vp_ucode);
	rsxSetVertexProgramParameter(X.ctx, X.vp, X.vc_scale, sc);
	rsxSetVertexProgramParameter(X.ctx, X.vp, X.vc_offset, of);
	rsxInvalidateVertexCache(X.ctx);
	for (i = 0; i < 6; i++)
		rsxBindVertexArrayAttrib(X.ctx, attr[i], 0, base + at[i], (u8)sizeof(mp_rvtx), elems[i], GCM_VERTEX_DATA_TYPE_F32,
		                         GCM_LOCATION_CELL);
}

static void bind_texture(u8 unit, const gcmTexture *t)
{
	rsxLoadTexture(X.ctx, unit, t);
	rsxTextureControl(X.ctx, unit, GCM_TRUE, 0 << 8, 12 << 8, GCM_TEXTURE_MAX_ANISO_1);
	rsxTextureFilter(X.ctx, unit, 0, GCM_TEXTURE_LINEAR, GCM_TEXTURE_LINEAR, GCM_TEXTURE_CONVOLUTION_QUINCUNX);
	rsxTextureWrapMode(X.ctx, unit, GCM_TEXTURE_CLAMP_TO_EDGE, GCM_TEXTURE_CLAMP_TO_EDGE, GCM_TEXTURE_CLAMP_TO_EDGE, 0,
	                   GCM_TEXTURE_ZFUNC_LESS, 0);
}

static void plane_texture(gcmTexture *t, u32 offset, u8 location, int w, int h, u32 pitch)
{
	memset(t, 0, sizeof(*t));
	t->format = GCM_TEXTURE_FORMAT_B8 | GCM_TEXTURE_FORMAT_LIN | GCM_TEXTURE_FORMAT_UNRM;
	t->mipmap = 1;
	t->dimension = GCM_TEXTURE_DIMS_2D;
	t->cubemap = GCM_FALSE;
	t->remap = REMAP_B_ALL;
	t->width = (u16)w;
	t->height = (u16)h;
	t->depth = 1;
	t->location = location;
	t->pitch = pitch;
	t->offset = offset;
}

/* a plane where the RSX can read it: in a registered block at an offset and pitch it takes (16 bytes: TEE VP9's
   pictures, which vshow.c samples where they lie, have 16-byte offsets and 32-byte pitches), else -1 */
static int plane_mapped(const uint8_t *p, int w, int h, int pitch, u32 *offset)
{
	const uint8_t *end = p + (size_t)pitch * (size_t)(h - 1) + (size_t)w;
	int i;

	if (((uintptr_t)p & 15u) || (pitch & 15) || pitch >= (1 << 20))
		return -1;
	for (i = 0; i < MP_RB_MAX_MEM; i++) {
		const rsx_mem *m = &X.mem[i];

		if (m->used && p >= m->base && end <= m->base + m->size) {
			*offset = m->offset + (u32)(p - m->base);
			return 0;
		}
	}
	return -1;
}

/* the staging area of this frame parity: at least `need` bytes of local memory */
static uint8_t *stage(u32 need, u32 *offset)
{
	const int k = (int)(X.frame & 1);

	if (X.stage_size[k] < need) {
		if (X.stage[k])
			rsxFree(X.stage[k]);
		X.stage_size[k] = 0;
		X.stage[k] = rsxMemalign(128, need);
		if (!X.stage[k] || rsxAddressToOffset(X.stage[k], &X.stage_off[k]) != 0) {
			if (!X.warned_stage++)
				mp_log("render_rsx: no %u KB of local memory to copy a picture into", (unsigned)(need / 1024));
			X.stage[k] = NULL;
			return NULL;
		}
		X.stage_size[k] = need;
	}
	*offset = X.stage_off[k];
	return X.stage[k];
}

/* the three plane textures of a picture: where they lie, or copied into the staging area at `*stage_used` */
static int picture_textures(const mp_video_planes *p, gcmTexture t[3], u32 *stage_used, u32 stage_need)
{
	const int cw = (p->width + 1) / 2, ch = (p->height + 1) / 2;
	const uint8_t *src[3] = { p->y, p->u, p->v };
	const int pw[3] = { p->width, cw, cw }, ph[3] = { p->height, ch, ch };
	const int pp[3] = { p->stride_y, p->stride_c, p->stride_c };
	int k, r;

	for (k = 0; k < 3; k++) {
		u32 off;

		if (plane_mapped(src[k], pw[k], ph[k], pp[k], &off) == 0) {
			plane_texture(&t[k], off, GCM_LOCATION_CELL, pw[k], ph[k], (u32)pp[k]);
			continue;
		}
		{
			const u32 pitch = align_up((u32)pw[k], TEX_PITCH_ALIGN);
			u32 base;
			uint8_t *dst = stage(stage_need, &base);

			if (!dst)
				return -1;
			dst += *stage_used;
			for (r = 0; r < ph[k]; r++)
				memcpy(dst + (size_t)r * pitch, src[k] + (size_t)r * (size_t)pp[k], (size_t)pw[k]);
			plane_texture(&t[k], base + *stage_used, GCM_LOCATION_RSX, pw[k], ph[k], pitch);
			*stage_used += align_up(pitch * (u32)ph[k], 128u);
		}
	}
	return 0;
}

/* local memory a frame's pictures need when copied (all of them: an upper bound, so that the area is grown once) */
static u32 stage_bytes(const mp_rframe *f)
{
	u32 n = 0;
	int i;

	for (i = 0; i < f->nvideo; i++) {
		const mp_video_planes *p = &f->video[i];
		const u32 cw = (u32)(p->width + 1) / 2, ch = (u32)(p->height + 1) / 2;

		n += align_up(align_up((u32)p->width, TEX_PITCH_ALIGN) * (u32)p->height, 128u) +
		     2u * align_up(align_up(cw, TEX_PITCH_ALIGN) * ch, 128u);
	}
	return n;
}

static s64 to_mp_time(s64 sys_us)
{
	return sys_us + (mp_time_us() - (s64)sysGetSystemTime());
}

int64_t mp_rb_end(const mp_rframe *f)
{
	const s64 prev = X.have_frame ? to_mp_time(gcmGetLastFlipTime()) : mp_time_us();
	const u32 stage_need = stage_bytes(f);
	u32 stage_used = 0;
	int i, prog = -1, units = 0, drawn = 0;
	const mp_tex *tex = NULL;
	mp_rirect clip = { 0, 0, -1, -1 };

	if (!X.ok)
		return mp_time_us();
	set_surface();
	rsxSetClearColor(X.ctx, 0xFF000000u | f->clear >> 8);
	rsxClearSurface(X.ctx, GCM_CLEAR_R | GCM_CLEAR_G | GCM_CLEAR_B | GCM_CLEAR_A);
	rsxSetBlendEnable(X.ctx, GCM_TRUE);
	rsxSetBlendFunc(X.ctx, GCM_ONE, GCM_ONE_MINUS_SRC_ALPHA, GCM_ONE, GCM_ONE_MINUS_SRC_ALPHA);
	rsxSetBlendEquation(X.ctx, GCM_FUNC_ADD, GCM_FUNC_ADD);
	bind_vertices();
	rsxInvalidateTextureCache(X.ctx, GCM_INVALIDATE_TEXTURE);
	for (i = 0; i < f->nbatches; i++) {
		const mp_rbatch *b = &f->batch[i];
		int need_units = 0;

		if (cb_room() < BATCH_CMD_MAX + 4096u) {
			if (!X.warned_cmd++)
				mp_log("render_rsx: the frame's commands do not fit - %d batches not drawn", f->nbatches - i);
			break;
		}
		if (b->prog < 0 || b->prog >= MP_PROG_COUNT || b->count <= 0)
			continue;
		if (b->clip.x0 != clip.x0 || b->clip.y0 != clip.y0 || b->clip.x1 != clip.x1 || b->clip.y1 != clip.y1) {
			clip = b->clip;
			rsxSetScissor(X.ctx, (u16)clip.x0, (u16)clip.y0, (u16)(clip.x1 - clip.x0), (u16)(clip.y1 - clip.y0));
		}
		if (b->prog != prog) {
			prog = b->prog;
			rsxLoadFragmentProgramLocation(X.ctx, X.fp[prog], X.fp_off[prog], GCM_LOCATION_RSX);
		}
		if (prog == MP_PROG_RGBA || prog == MP_PROG_A8 || prog == MP_PROG_SDF) {
			if (!b->tex || !b->tex->be)
				continue;
			need_units = 1;
			if (b->tex != tex) {
				tex = b->tex;
				bind_texture(0, &((const rsx_tex *)tex->be)->t);
			}
		} else if (prog == MP_PROG_YUV) {
			gcmTexture t[3];

			if (b->video < 0 || b->video >= f->nvideo ||
			    picture_textures(&f->video[b->video], t, &stage_used, stage_need) != 0)
				continue;
			need_units = 3;
			bind_texture(0, &t[0]);
			bind_texture(1, &t[1]);
			bind_texture(2, &t[2]);
			tex = NULL;
		}
		/* units the program does not read are switched off again */
		while (units > need_units && units > 1) {
			units--;
			rsxTextureControl(X.ctx, (u8)units, GCM_FALSE, 0, 0, GCM_TEXTURE_MAX_ANISO_1);
		}
		if (need_units > units)
			units = need_units;
		if (!X.each_quad)
			rsxDrawVertexArray(X.ctx, GCM_TYPE_QUADS, (u32)b->first * 4u, (u32)b->count * 4u);
		else {
			int q;

			for (q = 0; q < b->count && cb_room() > 4096u; q++)
				rsxDrawVertexArray(X.ctx, GCM_TYPE_QUADS, (u32)(b->first + q) * 4u, 4u);
		}
		drawn++;
	}
	while (units > 1) {
		units--;
		rsxTextureControl(X.ctx, (u8)units, GCM_FALSE, 0, 0, GCM_TEXTURE_MAX_ANISO_1);
	}
	(void)drawn;
	rsxSetWriteBackendLabel(X.ctx, LABEL_FRAME, (u32)(f->frame + 1));
	/* (the vertices and copied planes are out before the RSX reads them: rsxFlushBuffer syncs) */
	gcmSetFlip(X.ctx, X.cur);
	rsxFlushBuffer(X.ctx);
	gcmSetWaitFlip(X.ctx);
	X.flip_pending = 1;
	X.have_frame = 1;
	X.submitted = f->frame;
	X.cur ^= 1;
	return prev;
}

/* ---- textures ------------------------------------------------------------------------------------------------- */
/* one RGBA8 pixel as the texture's A8R8G8B8 word, premultiplied (an opaque one - every photo's - only turned) */
static inline uint32_t tex_argb(const uint8_t *s)
{
	const unsigned a = s[3];

	if (a == 255u)
		return 0xFF000000u | (uint32_t)s[0] << 16 | (uint32_t)s[1] << 8 | s[2];
	return (uint32_t)a << 24 | (uint32_t)rs_premul8(s[0], (uint8_t)a) << 16 |
	       (uint32_t)rs_premul8(s[1], (uint8_t)a) << 8 | rs_premul8(s[2], (uint8_t)a);
}

void *mp_rb_tex_create(int w, int h, int format, const void *pixels)
{
	static uint64_t row8[4096 / 8];       /* (an 8-bit row, doubleword-aligned; the core takes 4096 texels at most) */
	const uint8_t *src = pixels;
	const u32 bpp = format == MP_TEX_RGBA8 ? 4u : 1u, pitch = align_up((u32)w * bpp, TEX_PITCH_ALIGN);
	rsx_tex *t = calloc(1, sizeof(*t));
	const s64 t0 = mp_time_us();
	uint8_t *dst;
	u32 off;
	int x, y;

	if (!t)
		return NULL;
	t->freed = -1;
	t->mem = rsxMemalign(128, pitch * (u32)h);
	if (!t->mem || rsxAddressToOffset(t->mem, &off) != 0) {
		if (t->mem)
			rsxFree(t->mem);
		free(t);
		mp_log("render_rsx: no local memory for a %d x %d texture", w, h);
		return NULL;
	}
	dst = t->mem;
	/* a row at a time into local memory, written once and never read back by the PPU - in doublewords: each store
	   crosses to the RSX on its own, so bytes would cost eight times the stores. The rows start at a multiple of
	   TEX_PITCH_ALIGN; the PPU is big-endian (a doubleword's high word is its first pixel); an 8-bit row's last
	   doubleword may reach past w, never past the pitch */
	for (y = 0; y < h; y++) {
		uint64_t *d8 = (uint64_t *)(void *)(dst + (size_t)y * pitch);
		const uint8_t *s = src + (size_t)y * (size_t)w * bpp;

		if (bpp == 4) {
			for (x = 0; x + 1 < w; x += 2)
				d8[x >> 1] = (uint64_t)tex_argb(s + 4 * x) << 32 | tex_argb(s + 4 * x + 4);
			if (x < w)
				((uint32_t *)(void *)d8)[x] = tex_argb(s + 4 * x);
		} else {
			memcpy(row8, s, (size_t)w);
			for (x = 0; x < (w + 7) >> 3; x++)
				d8[x] = row8[x];
		}
	}
	t->t.format = (u8)((bpp == 4 ? GCM_TEXTURE_FORMAT_A8R8G8B8 : GCM_TEXTURE_FORMAT_B8) | GCM_TEXTURE_FORMAT_LIN |
	                   GCM_TEXTURE_FORMAT_UNRM);
	t->t.mipmap = 1;
	t->t.dimension = GCM_TEXTURE_DIMS_2D;
	t->t.cubemap = GCM_FALSE;
	t->t.remap = bpp == 4 ? REMAP_ARGB : REMAP_B_ALL;
	t->t.width = (u16)w;
	t->t.height = (u16)h;
	t->t.depth = 1;
	t->t.location = GCM_LOCATION_RSX;
	t->t.pitch = pitch;
	t->t.offset = off;
	if (pitch * (u32)h >= 65536u)                 /* (the large ones: atlases, thumbnails, a picture's bands) */
		mp_log("render_rsx: texture %d x %d (%s) at local offset 0x%x, %u KB, %lld us", w, h,
		       bpp == 4 ? "RGBA8" : "8 bit", (unsigned)off, (unsigned)(pitch * (u32)h / 1024),
		       (long long)(mp_time_us() - t0));
	return t;
}

void mp_rb_tex_free(void *be)
{
	rsx_tex *t = be;

	if (!t)
		return;
	t->freed = X.frame;                   /* (the frame being built may still draw it) */
	if (X.ndead < MP_RB_MAX_TEX)
		X.dead[X.ndead++] = t;
	else {                                /* (cannot happen: at most MP_RB_MAX_TEX textures) */
		wait_idle();
		rsxFree(t->mem);
		free(t);
	}
}

/* ---- picture memory ------------------------------------------------------------------------------------------- */
int mp_rb_register_memory(void *base, uint32_t size)
{
	const uintptr_t b0 = (uintptr_t)base & ~(uintptr_t)(MB - 1u);
	const uintptr_t b1 = ((uintptr_t)base + size + MB - 1u) & ~(uintptr_t)(MB - 1u);
	u32 off, off_end;
	int i;

	for (i = 0; i < MP_RB_MAX_MEM && X.mem[i].used; i++)
		;
	if (!X.ok || i == MP_RB_MAX_MEM || b1 - b0 > 0xFFFFFFFFu)
		return -1;
	/* memory the RSX sees already (e.g. inside this backend's own IO area) needs no mapping */
	if (rsxAddressToOffset(base, &off) == 0 &&
	    rsxAddressToOffset((const uint8_t *)base + size - 1, &off_end) == 0 && off_end - off == size - 1) {
		X.mem[i].base = base;
		X.mem[i].size = size;
		X.mem[i].offset = off;
		X.mem[i].ours = 0;
	} else {
		if (gcmMapMainMemory((const void *)b0, (u32)(b1 - b0), &off) != 0) {
			mp_log("render_rsx: %u KB at %p could not be mapped for the RSX - its pictures are copied",
			       (unsigned)(size / 1024), base);
			return -1;
		}
		X.mem[i].base = (const uint8_t *)b0;
		X.mem[i].size = (u32)(b1 - b0);
		X.mem[i].offset = off;
		X.mem[i].ours = 1;
	}
	__asm__ volatile("lwsync" ::: "memory");   /* (the entry is complete before it counts) */
	X.mem[i].used = 1;
	return i;
}

/* (no command is written here: the frames handed to the RSX are waited for by their label) */
void mp_rb_unregister_memory(int id)
{
	if (!X.ok || id < 0 || id >= MP_RB_MAX_MEM || !X.mem[id].used)
		return;
	if (X.submitted >= 0 && wait_label(LABEL_FRAME, (u32)(X.submitted + 1)) != 0 && !X.warned_wait++)
		mp_log("render_rsx: frame %lld not finished within %d ms before a picture block was unmapped",
		       (long long)X.submitted, WAIT_US / 1000);
	X.mem[id].used = 0;
	__asm__ volatile("lwsync" ::: "memory");
	if (X.mem[id].ours)
		gcmUnmapEaIoAddress((void *)X.mem[id].base);
	memset(&X.mem[id], 0, sizeof(X.mem[id]));
}

/* ---- screenshots ---------------------------------------------------------------------------------------------- */
static void le32(uint8_t *p, u32 v)
{
	p[0] = (uint8_t)v;
	p[1] = (uint8_t)(v >> 8);
	p[2] = (uint8_t)(v >> 16);
	p[3] = (uint8_t)(v >> 24);
}

int mp_rb_screenshot(const char *path)
{
	const u32 row = align_up(X.w * 3u, 4u);
	uint8_t hdr[54], *line;
	const u32 *fb;
	FILE *f;
	int y, rc = 0;
	u32 x;

	if (!X.ok || !X.have_frame)
		return -1;
	wait_idle();                          /* the last frame drawn (its flip may still wait for the blank) */
	fb = X.color[X.cur ^ 1u];
	line = malloc(row);
	f = fopen(path, "wb");
	if (!line || !f) {
		free(line);
		if (f)
			fclose(f);
		return -1;
	}
	memset(hdr, 0, sizeof(hdr));
	hdr[0] = 'B';
	hdr[1] = 'M';
	le32(hdr + 2, 54u + row * X.h);
	le32(hdr + 10, 54u);
	le32(hdr + 14, 40u);
	le32(hdr + 18, X.w);
	le32(hdr + 22, X.h);                  /* (positive: the rows bottom-up) */
	hdr[26] = 1;
	hdr[28] = 24;
	le32(hdr + 34, row * X.h);
	le32(hdr + 38, 2835u);
	le32(hdr + 42, 2835u);
	if (fwrite(hdr, 1, sizeof(hdr), f) != sizeof(hdr))
		rc = -1;
	memset(line, 0, row);
	for (y = (int)X.h - 1; y >= 0 && rc == 0; y--) {
		const u32 *s = fb + (size_t)y * (X.pitch / 4u);

		for (x = 0; x < X.w; x++) {
			const u32 p = s[x];               /* X8R8G8B8: 0x00RRGGBB */

			line[3 * x + 0] = (uint8_t)p;
			line[3 * x + 1] = (uint8_t)(p >> 8);
			line[3 * x + 2] = (uint8_t)(p >> 16);
		}
		if (fwrite(line, 1, row, f) != row)
			rc = -1;
	}
	if (fclose(f) != 0)
		rc = -1;
	free(line);
	return rc;
}
