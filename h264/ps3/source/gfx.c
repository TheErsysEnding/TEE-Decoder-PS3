/* Display - see gfx.h. Set-up and flipping after TEE Pixel SPU Test's gfx.c (which follows PSL1GHT's
   samples); the video path draws one screen quad with the shaders from ps3/shaders/ (assembled by cgcomp -a
   at build time): three 8-bit textures in main memory (the decoder's picture buffers, mapped for the RSX),
   the colour matrix in the fragment program. */
#include "gfx.h"

#include <malloc.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <ppu-types.h>
#include <lv2/systime.h>
#include <rsx/rsx.h>
#include <sysutil/video.h>

#include "log.h"
#include "recon.h"
#include "quad_vp_vpo.h"
#include "yuv_fp_fpo.h"

/* The RSX command buffer. TEE PS3 Live found libgcm's default callback hanging the PPU when the buffer wraps
   after its last segment; its fix rewinds to the first segment once half of the buffer is used. That is not
   enough for the video path: in RPCS3 the FIFO broke twice - once at such a rewind with a picture's draw
   still unflushed, once at a segment switch after a rewind (libgcm's own segment bookkeeping no longer
   matched, and the RSX ran into the middle of a vertex's data). So libgcm's segments are not used at all:
   the context's end is the buffer's end, the PPU writes it straight through, and the only jump back to the
   start is the rewind below, done with the RSX idle - between runs, and otherwise only ever near the end
   (16 MB hold a whole run: a video frame is about 1.2 KB of commands, 7393 frames about 9 MB). */
#define CB_SIZE          (16 * 1024 * 1024)
#define CB_REWIND_BYTES  (13 * 1024 * 1024)
#define CB_USABLE        (CB_SIZE - 0x2000 - 0x10000)    /* safely inside the buffer, whatever libgcm reserves */
#define WAIT_TIMEOUT_US  500000
#define HOST_SIZE        (CB_SIZE + 1024 * 1024)   /* main memory mapped for the RSX: the command buffer and libgcm's own */

#define LABEL_FINISH     255                /* labels 0-63 belong to the system */
#define LABEL_DRAW       254

#define ATTR_POS         0                  /* vertex attributes: position, texcoord 0, 1, 2 */
#define ATTR_TEX0        8
#define ATTR_K0          9
#define ATTR_K1          10

static gcmContextData *context;
static void *host_addr;
static u32 width, height;
static u32 color_pitch, color_offset[2], *color_buffer[2];
static u32 depth_pitch, depth_offset;
static u32 curr_fb, flip_pending;
static u32 sync_value = 1, draw_ticket;
static u32 *cb_first_begin, *cb_first_end;   /* the first segment, as gcmInit set it up; end: ours */
static u32 cb_first_offset;
static rsxVertexProgram *vpo;
static rsxFragmentProgram *fpo;
static void *vp_ucode;
static u32 fp_offset;
static uint8_t *map_base;
static u32 map_size, map_offset;

static void wait_label(u8 index, u32 value)
{
	s64 start = sysGetSystemTime();

	while (*(vu32 *)gcmGetLabelAddress(index) != value) {
		if (sysGetSystemTime() - start > WAIT_TIMEOUT_US)
			return;
		usleep(30);
	}
}

static void wait_idle(void)
{
	rsxSetWriteBackendLabel(context, LABEL_FINISH, sync_value);
	rsxSetWaitLabel(context, LABEL_FINISH, sync_value);
	sync_value++;
	rsxSetWriteBackendLabel(context, LABEL_FINISH, sync_value);
	rsxFlushBuffer(context);
	wait_label(LABEL_FINISH, sync_value);
	sync_value++;
}

void gfx_idle(void)
{
	wait_idle();
}

static u32 rewinds;

/* back to the first segment, with the RSX idle: everything written is flushed and done, then a jump to the
   start and PUT moved back to it (TEE PS3 Live's way, see CB_SIZE) */
static void cb_rewind(int force)
{
	gcmControlRegister volatile *ctrl = gcmGetControlRegister();
	u32 used = (u32)((u8 *)context->current - (u8 *)cb_first_begin);
	s64 start;

	if ((!force && used < CB_REWIND_BYTES) || used < 256)
		return;
	rsxFlushBuffer(context);
	start = sysGetSystemTime();
	while (ctrl->get != ctrl->put) {
		if (sysGetSystemTime() - start > WAIT_TIMEOUT_US)
			break;
		usleep(30);
	}
	rsxSetJumpCommand(context, cb_first_offset);
	__asm__ volatile("sync" ::: "memory");
	ctrl->put = cb_first_offset;
	start = sysGetSystemTime();
	while (ctrl->get != cb_first_offset) {
		if (sysGetSystemTime() - start > WAIT_TIMEOUT_US)
			break;
		usleep(30);
	}
	context->begin = cb_first_begin;
	context->current = cb_first_begin;
	context->end = cb_first_end;
	rewinds++;
}

void gfx_rewind(void)
{
	cb_rewind(1);
}

u32 gfx_rewinds(void)
{
	return rewinds;
}

/* a cgcomp blob into memory of its own (aligned for the structs) */
static void *blob_copy(const void *src, u32 size)
{
	void *p = memalign(128, size);

	if (p)
		memcpy(p, src, size);
	return p;
}

int gfx_init(void)
{
	videoState state;
	videoResolution res;
	videoConfiguration vconfig;
	void *fp_ucode;
	u32 fp_size, vp_size;
	u32 *fp_buffer;

	host_addr = memalign(1024 * 1024, HOST_SIZE);
	if (!host_addr || rsxInit(&context, CB_SIZE, HOST_SIZE, host_addr) != 0)
		return -1;
	cb_first_begin = context->begin;
	rsxAddressToOffset(cb_first_begin, &cb_first_offset);
	log_line("RSX command buffer %u KB at offset 0x%08x, libgcm's first segment %u bytes; used straight through: %u KB", CB_SIZE >> 10,
	         cb_first_offset, (unsigned)((u8 *)context->end - (u8 *)cb_first_begin), CB_USABLE >> 10);
	cb_first_end = (u32 *)((u8 *)cb_first_begin + CB_USABLE);
	context->end = cb_first_end;        /* libgcm's callback (segment switching) is never called */

	videoGetState(0, 0, &state);
	videoGetResolution(state.displayMode.resolution, &res);
	memset(&vconfig, 0, sizeof(vconfig));
	vconfig.resolution = state.displayMode.resolution;
	vconfig.format = VIDEO_BUFFER_FORMAT_XRGB;
	vconfig.pitch = res.width * sizeof(u32);

	wait_idle();
	videoConfigure(0, &vconfig, NULL, 0);
	videoGetState(0, 0, &state);
	gcmSetFlipMode(GCM_FLIP_VSYNC);

	width = res.width;
	height = res.height;
	color_pitch = width * sizeof(u32);
	for (int i = 0; i < 2; i++) {
		color_buffer[i] = (u32 *)rsxMemalign(64, height * color_pitch);
		if (!color_buffer[i])
			return -1;
		memset(color_buffer[i], 0, height * color_pitch);
		rsxAddressToOffset(color_buffer[i], &color_offset[i]);
		gcmSetDisplayBuffer(i, color_offset[i], color_pitch, width, height);
	}
	depth_pitch = (width * 2 + 63) & ~63u;
	{
		void *depth = rsxMemalign(64, height * depth_pitch);

		if (!depth)
			return -1;
		rsxAddressToOffset(depth, &depth_offset);
	}
	/* the shaders: the vertex program's micro code stays in main memory (rsxLoadVertexProgram copies it into
	   the command buffer), the fragment program's goes to video memory */
	vpo = blob_copy(quad_vp_vpo, quad_vp_vpo_size);
	fpo = blob_copy(yuv_fp_fpo, yuv_fp_fpo_size);
	if (!vpo || !fpo)
		return -1;
	rsxVertexProgramGetUCode(vpo, &vp_ucode, &vp_size);
	rsxFragmentProgramGetUCode(fpo, &fp_ucode, &fp_size);
	fp_buffer = (u32 *)rsxMemalign(64, fp_size);
	if (!fp_buffer)
		return -1;
	memcpy(fp_buffer, fp_ucode, fp_size);
	rsxAddressToOffset(fp_buffer, &fp_offset);
	log_line("display %ux%u; shaders: vertex %u bytes, fragment %u bytes (%u instructions)", width, height, vp_size, fp_size,
	         (unsigned)fpo->num_insn);
	rsxSetWriteBackendLabel(context, LABEL_DRAW, 0);   /* the draw tickets start from 0 */
	wait_idle();
	gcmResetFlipStatus();
	return 0;
}

void gfx_shutdown(void)
{
	gcmSetWaitFlip(context);
	wait_idle();
}

int gfx_width(void)
{
	return (int)width;
}

int gfx_height(void)
{
	return (int)height;
}

static void flip_wait(void)
{
	s64 start = sysGetSystemTime();

	if (!flip_pending)
		return;
	while (gcmGetFlipStatus() != 0) {
		if (sysGetSystemTime() - start > WAIT_TIMEOUT_US)
			break;
		usleep(200);
	}
	gcmResetFlipStatus();
	flip_pending = 0;
}

void gfx_begin_frame(void)
{
	flip_wait();
	wait_idle();                        /* the RSX may still be drawing a picture into this buffer */
	cb_rewind(0);
}

uint32_t *gfx_buffer(void)
{
	return color_buffer[curr_fb];
}

int gfx_pitch(void)
{
	return (int)width;
}

static void flip(void)
{
	gcmSetFlip(context, curr_fb);
	rsxFlushBuffer(context);
	gcmSetWaitFlip(context);
	flip_pending = 1;
	curr_fb ^= 1;
}

void gfx_end_frame(void)
{
	__asm__ volatile("sync" ::: "memory");   /* the PPU's pixels are out before the flip */
	flip();
}

int gfx_flip_pending(void)
{
	if (flip_pending && gcmGetFlipStatus() == 0) {
		gcmResetFlipStatus();
		flip_pending = 0;
	}
	return flip_pending;
}

uint64_t gfx_vblank(void)
{
	return gcmGetVBlankCount();
}

int gfx_map(void *base, uint32_t size)
{
	s32 rc = gcmMapMainMemory(base, size, &map_offset);

	log_line("gcmMapMainMemory(%p, %u MB) = 0x%08x, offset 0x%08x", base, size >> 20, (unsigned)rc, map_offset);
	if (rc != 0)
		return -1;
	map_base = base;
	map_size = size;
	return 0;
}

/* an 8-bit plane as a linear texture in main memory: every channel shows the one byte */
static void plane_texture(u8 unit, const uint8_t *row0, u32 pitch, u16 w, u16 h)
{
	gcmTexture t;

	memset(&t, 0, sizeof(t));
	t.format = GCM_TEXTURE_FORMAT_B8 | GCM_TEXTURE_FORMAT_LIN;
	t.mipmap = 1;
	t.dimension = GCM_TEXTURE_DIMS_2D;
	t.cubemap = GCM_FALSE;
	t.remap = GCM_TEXTURE_REMAP_MODE(GCM_TEXTURE_REMAP_ORDER_XYXY, GCM_TEXTURE_REMAP_COLOR_B, GCM_TEXTURE_REMAP_COLOR_B,
	                                 GCM_TEXTURE_REMAP_COLOR_B, GCM_TEXTURE_REMAP_COLOR_B, GCM_TEXTURE_REMAP_TYPE_REMAP,
	                                 GCM_TEXTURE_REMAP_TYPE_REMAP, GCM_TEXTURE_REMAP_TYPE_REMAP, GCM_TEXTURE_REMAP_TYPE_REMAP);
	t.width = w;
	t.height = h;
	t.depth = 1;
	t.location = GCM_LOCATION_CELL;
	t.pitch = pitch;
	t.offset = map_offset + (u32)(row0 - map_base);
	rsxLoadTexture(context, unit, &t);
	rsxTextureControl(context, unit, GCM_TRUE, 0 << 8, 12 << 8, GCM_TEXTURE_MAX_ANISO_1);
	rsxTextureFilter(context, unit, 0, GCM_TEXTURE_LINEAR, GCM_TEXTURE_LINEAR, GCM_TEXTURE_CONVOLUTION_QUINCUNX);
	rsxTextureWrapMode(context, unit, GCM_TEXTURE_CLAMP_TO_EDGE, GCM_TEXTURE_CLAMP_TO_EDGE, GCM_TEXTURE_CLAMP_TO_EDGE, 0,
	                   GCM_TEXTURE_ZFUNC_LESS, 0);
}

/* before a run's first picture: the command buffer back to its start, with the RSX idle */
void gfx_video_begin(void)
{
	flip_wait();
	cb_rewind(1);
}

uint32_t gfx_show(const tdec_picture *pic)
{
	const int cw = pic->width, ch = pic->height;
	/* BT.709, limited range: k0 = { 255/219, -16/255, -128/255, 1 }, k1 = { Cr->R, Cb->G, Cr->G, Cb->B } */
	static const f32 k0[4] = { 1.1643836f, -0.0627451f, -0.5019608f, 1.0f };
	static const f32 k1[4] = { 1.7927411f, -0.2132486f, -0.5329093f, 2.1124018f };
	/* the textures begin RECON_BORDER (luma) / RECON_BORDER / 2 (chroma) left of the picture (the planes'
	   borders are there), so that both offsets are 128-byte aligned; with the luma texture twice as wide, one
	   coordinate fits all three */
	const uint8_t *y0 = pic->y - RECON_BORDER;
	const uint8_t *u0 = pic->u - RECON_BORDER / 2;
	const uint8_t *v0 = pic->v - RECON_BORDER / 2;
	const f32 tw = (f32)(cw + 2 * RECON_BORDER), u_lo = RECON_BORDER / tw, u_hi = (RECON_BORDER + cw) / tw;
	const f32 scale[4] = { width * 0.5f, height * -0.5f, 0.5f, 0.0f }, offset[4] = { width * 0.5f, height * 0.5f, 0.5f, 0.0f };
	const f32 pos[4][4] = { { -1, 1, 0, 1 }, { 1, 1, 0, 1 }, { 1, -1, 0, 1 }, { -1, -1, 0, 1 } };
	const f32 tc[4][2] = { { u_lo, 0 }, { u_hi, 0 }, { u_hi, 1 }, { u_lo, 1 } };
	gcmSurface sf;
	int i;

	flip_wait();                        /* the back buffer is no longer on screen, the RSX is past the last flip */
	cb_rewind(0);                       /* only ever near the buffer's end (see CB_SIZE) */
	memset(&sf, 0, sizeof(sf));
	sf.colorFormat = GCM_SURFACE_X8R8G8B8;
	sf.colorTarget = GCM_SURFACE_TARGET_0;
	sf.colorLocation[0] = GCM_LOCATION_RSX;
	sf.colorOffset[0] = color_offset[curr_fb];
	sf.colorPitch[0] = color_pitch;
	for (i = 1; i < GCM_MAX_MRT_COUNT; i++) {
		sf.colorLocation[i] = GCM_LOCATION_RSX;
		sf.colorOffset[i] = color_offset[curr_fb];
		sf.colorPitch[i] = 64;
	}
	sf.depthFormat = GCM_SURFACE_ZETA_Z16;
	sf.depthLocation = GCM_LOCATION_RSX;
	sf.depthOffset = depth_offset;
	sf.depthPitch = depth_pitch;
	sf.type = GCM_SURFACE_TYPE_LINEAR;
	sf.antiAlias = GCM_SURFACE_CENTER_1;
	sf.width = (u16)width;
	sf.height = (u16)height;
	sf.x = 0;
	sf.y = 0;
	/* all of the state, every frame: set once per run, the textures came out as zeros (a green screen) after
	   the first picture, on the console and in RPCS3 alike */
	rsxSetSurface(context, &sf);
	rsxSetColorMask(context, GCM_COLOR_MASK_R | GCM_COLOR_MASK_G | GCM_COLOR_MASK_B | GCM_COLOR_MASK_A);
	rsxSetColorMaskMrt(context, 0);
	rsxSetDepthTestEnable(context, GCM_FALSE);
	rsxSetCullFaceEnable(context, GCM_FALSE);
	rsxSetBlendEnable(context, GCM_FALSE);
	rsxSetViewport(context, 0, 0, (u16)width, (u16)height, 0.0f, 1.0f, scale, offset);
	for (i = 0; i < 8; i++)
		rsxSetViewportClip(context, (u8)i, (u16)width, (u16)height);
	rsxSetScissor(context, 0, 0, (u16)width, (u16)height);
	rsxInvalidateTextureCache(context, GCM_INVALIDATE_TEXTURE);
	plane_texture(0, y0, (u32)pic->stride_y, (u16)(cw + 2 * RECON_BORDER), (u16)ch);
	plane_texture(1, u0, (u32)pic->stride_c, (u16)(cw / 2 + RECON_BORDER), (u16)(ch / 2));
	plane_texture(2, v0, (u32)pic->stride_c, (u16)(cw / 2 + RECON_BORDER), (u16)(ch / 2));
	rsxLoadVertexProgram(context, vpo, vp_ucode);
	rsxLoadFragmentProgramLocation(context, fpo, fp_offset, GCM_LOCATION_RSX);
	rsxDrawVertexBegin(context, GCM_TYPE_QUADS);
	rsxDrawVertex4f(context, ATTR_K1, k1);
	rsxDrawVertex4f(context, ATTR_K0, k0);
	for (i = 0; i < 4; i++) {
		rsxDrawVertex2f(context, ATTR_TEX0, tc[i]);
		rsxDrawVertex4f(context, ATTR_POS, pos[i]);     /* the position last: it sends the vertex */
	}
	rsxDrawVertexEnd(context);
	rsxSetWriteBackendLabel(context, LABEL_DRAW, ++draw_ticket);
	flip();
	return draw_ticket;
}

int gfx_drawn(uint32_t ticket)
{
	return (int32_t)(*(vu32 *)gcmGetLabelAddress(LABEL_DRAW) - ticket) >= 0;
}

int gfx_snapshot(const char *path, int step)
{
	const u32 *buf = color_buffer[curr_fb ^ 1];      /* the one flipped last */
	int w = (int)width / step, h = (int)height / step, x, y;
	uint8_t *row = malloc((size_t)w * 3);
	FILE *f;

	flip_wait();
	wait_idle();
	f = fopen(path, "wb");
	if (!f || !row) {
		if (f)
			fclose(f);
		free(row);
		return -1;
	}
	fprintf(f, "P6\n%d %d\n255\n", w, h);
	for (y = 0; y < h; y++) {
		const vu32 *p = (const vu32 *)(buf + (size_t)y * step * (color_pitch / 4));

		for (x = 0; x < w; x++) {
			u32 c = p[x * step];

			row[3 * x] = (uint8_t)(c >> 16);
			row[3 * x + 1] = (uint8_t)(c >> 8);
			row[3 * x + 2] = (uint8_t)c;
		}
		fwrite(row, 3, (size_t)w, f);
	}
	fclose(f);
	free(row);
	return 0;
}
