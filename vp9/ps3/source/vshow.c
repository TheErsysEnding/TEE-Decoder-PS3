/* vshow.c : the decoder's pictures on the screen, drawn by the RSX (3.70) - a test of what a player needs: the RSX
   shows a picture at every vertical blank while it predicts for the decoder.

   A frame: the back buffer as the render target, the picture's three planes as textures in main memory (the decoder's
   picture block, mapped for the RSX), one rectangle with the fragment program yuv.fpasm (BT.709 to RGB, bilinear from
   the picture's size to the screen's), then a flip. The RSX does not wait for the flip (gfx_flip_nowait): the
   prediction's commands behind it go on. The PPU waits instead: a thread of its own draws the next frame when the flip
   has happened (then the other buffer is off the screen), so there is one frame a vertical blank at most.

   Sharing the RSX with rsx_mc.c: commands only with gfx_lock held, room made as rsx_mc does (gfx_cb_room /
   gfx_cb_restart), every state a frame needs set by the frame itself, and gfx_state_touch() afterwards: rsx_mc loads
   its programs again before its next row. The commands are rsx_emit.h's.

   Pictures: the caller (the thread that fetches the decoder's pictures) offers them and gets them back to release
   when the RSX has read them - the flip after a frame's draw says so. With `redraw` the picture on the screen is kept
   and drawn again at every vertical blank until the next one comes (a check pass fetches pictures slowly; the RSX is
   to be interrupted by a frame 60 times a second all the same). */
#include "vshow.h"

#include <string.h>
#include <unistd.h>

#include <ppu-types.h>
#include <lv2/systime.h>
#include <rsx/rsx.h>
#include <sys/mutex.h>
#include <sys/thread.h>

#include "gfx.h"
#include "log.h"
#include "vp_w2_vpo.h"
#include "yuv_fpo.h"

#define RE_CTX gcmContextData
#include "rsx_emit.h"

#define FRAME_CMD   8192                    /* command bytes asked for before a frame (it writes about 1100) */
#define WAIT_US     2000000
#define QMAX        2                       /* pictures waiting to be drawn */
#define DMAX        16                      /* pictures to give back */

typedef struct {
	float x, y, u, v, k[8];                 /* vp_w2's vertex: target pixel, luma texel, texcoord 4 (chroma texel), 5 */
} vtx;

static gcmContextData *ctx;
static const re_vp *vp;
static const void *vp_ucode;
static const re_const *vc_scale, *vc_offset, *vc_tap[4];
static const re_fp *fp;
static void *fp_mem;
static u32 fp_off;
static vtx *verts;
static u32 verts_off;
static sys_mutex_t lock;
static int ready, active;

static uint8_t *pic_base;                   /* the decoder's picture block ... */
static size_t pic_bytes;
static u32 pic_off;                         /* ... its RSX offset, once known */
static int pic_mapped, pic_ours;            /* (ours: mapped here, not by rsx_mc) */
static int vw, vh;                          /* the size the vertices are set up for */

/* under `lock` */
static tvp9_picture queue[QMAX];            /* offered and not drawn yet, oldest first */
static tvp9_picture done[DMAX];             /* the RSX is through with them: the caller releases them */
static s64 done_t[DMAX];                    /* (3.79) when each was flipped onto the screen; 0: it was not */
static int nq, nd;
static volatile int failed;
/* the thread's own */
static tvp9_picture drawn, shown;           /* drawn, its flip not seen yet; on the screen (kept with redraw) */
static int have_drawn, have_shown, drawn_is_shown, redraw;
static s64 t_drawn;                         /* when the drawn picture's commands went out */
static sys_ppu_thread_t thread;
static volatile int stop_flag, running;

static u32 st_offered, st_taken, st_frames, st_again, st_late, st_very_late, st_restarts;
static s64 st_first, st_last, st_gap_max, st_emit_us, st_emit_max, st_lat_us, st_lat_max;
static u64 st_cmd_bytes;

static int once(void)
{
	sys_mutex_attr_t mattr;
	u32 size;
	const void *uc;

	if (ready)
		return 0;
	ctx = gfx_context();
	vp = (const re_vp *)(const void *)vp_w2_vpo;
	vp_ucode = re_vp_ucode(vp, &size);
	vc_scale = re_vp_const(vp, "posScale");
	vc_offset = re_vp_const(vp, "posOffset");
	vc_tap[0] = re_vp_const(vp, "tapOfs01");
	vc_tap[1] = re_vp_const(vp, "tapOfs23");
	vc_tap[2] = re_vp_const(vp, "tapOfs45");
	vc_tap[3] = re_vp_const(vp, "tapOfs67");
	if (!vc_scale || !vc_offset || !vc_tap[0] || !vc_tap[1] || !vc_tap[2] || !vc_tap[3])
		return -1;
	memset(&mattr, 0, sizeof(mattr));
	mattr.attr_protocol = SYS_MUTEX_PROTOCOL_FIFO;
	mattr.attr_recursive = SYS_MUTEX_ATTR_NOT_RECURSIVE;
	mattr.attr_pshared = SYS_MUTEX_ATTR_NOT_PSHARED;
	mattr.attr_adaptive = SYS_MUTEX_ATTR_NOT_ADAPTIVE;
	strcpy(mattr.name, "teeshow");
	if (sysMutexCreate(&lock, &mattr) != 0)
		return -1;
	fp = (const re_fp *)(const void *)yuv_fpo;
	uc = re_fp_ucode(fp, &size);
	fp_mem = rsxMemalign(64, size);
	verts = rsxMemalign(128, 4 * sizeof(vtx));
	if (!fp_mem || !verts || rsxAddressToOffset(fp_mem, &fp_off) != 0 || rsxAddressToOffset(verts, &verts_off) != 0)
		return -1;
	memcpy(fp_mem, uc, size);
	memset(verts, 0, 4 * sizeof(vtx));
	ready = 1;
	return 0;
}

/* the picture block's RSX offset: rsx_mc has mapped it when the RSX predicts; otherwise it is mapped here */
static int map_pictures(void)
{
	if (pic_mapped)
		return 0;
	if (rsxAddressToOffset(pic_base, &pic_off) != 0) {
		if (gcmMapMainMemory(pic_base, (u32)pic_bytes, &pic_off) != 0)
			return -1;
		pic_ours = 1;
	}
	pic_mapped = 1;
	return 0;
}

/* a B8 plane of the picture block as texture `unit`: unnormalised coordinates, bilinear, clamped */
static void plane(u8 unit, u32 offset, int w, int h, int pitch)
{
	re_texture t;

	memset(&t, 0, sizeof(t));
	t.format = RE_TEX_B8 | RE_TEX_LIN | RE_TEX_UNRM;
	t.mipmap = 1;
	t.dimension = RE_TEX_2D;
	t.cubemap = RE_FALSE;
	t.remap = RE_TEX_REMAP_B_TO_ALL;
	t.width = (uint16_t)w;
	t.height = (uint16_t)h;
	t.depth = 1;
	t.location = RE_LOCATION_CELL;
	t.pitch = (uint32_t)pitch;
	t.offset = offset;
	re_load_texture(ctx, unit, &t);
	re_texture_control(ctx, unit, RE_TRUE, 0 << 8, 12 << 8, RE_TEX_ANISO_1);
	re_texture_filter(ctx, unit, 0, RE_TEX_LINEAR, RE_TEX_LINEAR, RE_TEX_QUINCUNX);
	re_texture_wrap_mode(ctx, unit, RE_TEX_CLAMP_TO_EDGE, RE_TEX_CLAMP_TO_EDGE, RE_TEX_CLAMP_TO_EDGE, 0, RE_TEX_ZFUNC_LESS, 0);
}

/* with gfx_lock held: the commands of one frame, the flip, the flush. 0, or -1 when there was no room */
static int frame(const tvp9_picture *p)
{
	static const float scale[4] = { 2048.0f, 2048.0f, 0.5f, 0.0f }, offs[4] = { 2048.0f, 2048.0f, 0.5f, 0.0f };
	static const float sc[4] = { 1.0f / 2048.0f, 1.0f / 2048.0f, 0.0f, 0.0f }, of[4] = { -1.0f, -1.0f, 0.0f, 1.0f };
	static const float zero[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
	const int sw = gfx_width(), sh = gfx_height(), cw = (p->width + 1) / 2, ch = (p->height + 1) / 2;
	const u8 *c0;
	uint32_t target, pitch;
	re_surface sf;
	int i;

	if (gfx_cb_room() < FRAME_CMD + 256) {  /* (as rsx_mc's cmd_room: the RSX reads all so far, the buffer starts over) */
		rsxFlushBuffer(ctx);
		if (gfx_cb_restart(WAIT_US) != 0)
			return -1;
		st_restarts++;
	}
	if (p->width != vw || p->height != vh) {
		const float x1 = (float)sw, y1 = (float)sh, u1 = (float)p->width, v1 = (float)p->height;
		const float xs[4] = { 0, x1, x1, 0 }, ys[4] = { 0, 0, y1, y1 }, us[4] = { 0, u1, u1, 0 }, vs[4] = { 0, 0, v1, v1 };

		for (i = 0; i < 4; i++) {
			verts[i].x = xs[i];
			verts[i].y = ys[i];
			verts[i].u = us[i];
			verts[i].v = vs[i];
			verts[i].k[0] = us[i] * 0.5f;   /* (the chroma planes' texel) */
			verts[i].k[1] = vs[i] * 0.5f;
		}
		__asm__ volatile("sync" ::: "memory");
		vw = p->width;
		vh = p->height;
	}
	c0 = (const u8 *)ctx->current;
	gfx_back_buffer(&target, &pitch);
	/* the target and every state a frame depends on (rsx_mc sets its own before its rows) */
	memset(&sf, 0, sizeof(sf));
	sf.type = RE_SURFACE_LINEAR;
	sf.antialias = RE_SURFACE_CENTER_1;
	sf.color_format = RE_SURFACE_X8R8G8B8;
	sf.color_target = RE_SURFACE_TARGET_0;
	sf.color_location[0] = RE_LOCATION_RSX;
	sf.color_offset[0] = target;
	sf.color_pitch[0] = pitch;
	for (i = 1; i < RE_MRT; i++) {
		sf.color_location[i] = RE_LOCATION_RSX;
		sf.color_pitch[i] = 64;
	}
	sf.depth_format = RE_SURFACE_Z24S8;
	sf.depth_location = RE_LOCATION_RSX;
	sf.depth_pitch = 64;
	sf.width = (uint16_t)sw;
	sf.height = (uint16_t)sh;
	re_set_surface(ctx, &sf);
	re_set_viewport(ctx, 0, 0, 4096, 4096, 0.0f, 1.0f, scale, offs);
	re_set_scissor(ctx, 0, 0, (uint16_t)sw, (uint16_t)sh);
	for (i = 0; i < 8; i++)
		re_set_viewport_clip(ctx, (uint8_t)i, (uint16_t)sw, (uint16_t)sh);
	re_set_depth_test_enable(ctx, RE_FALSE);
	re_set_depth_write_enable(ctx, RE_FALSE);
	re_set_stencil_test_enable(ctx, RE_FALSE);
	re_set_alpha_test_enable(ctx, RE_FALSE);
	re_set_blend_enable(ctx, RE_FALSE);
	re_set_logic_op_enable(ctx, RE_FALSE);
	re_set_cull_face_enable(ctx, RE_FALSE);
	re_set_dither_enable(ctx, RE_FALSE);
	re_set_zminmax_control(ctx, RE_FALSE, RE_TRUE, RE_FALSE);
	re_set_color_mask(ctx, RE_COLOR_MASK_B | RE_COLOR_MASK_G | RE_COLOR_MASK_R | RE_COLOR_MASK_A);
	re_set_color_mask_mrt(ctx, 0);
	/* the programs */
	re_load_vertex_program(ctx, vp, vp_ucode);
	re_set_vp_parameter(ctx, vp, vc_scale, sc);
	re_set_vp_parameter(ctx, vp, vc_offset, of);
	for (i = 0; i < 4; i++)
		re_set_vp_parameter(ctx, vp, vc_tap[i], zero);
	re_load_fragment_program_location(ctx, fp, fp_off, RE_LOCATION_RSX);
	/* the picture */
	re_invalidate_texture_cache(ctx, RE_INVALIDATE_TEXTURE);
	plane(0, pic_off + p->offset_y, p->width, p->height, p->stride_y);
	plane(1, pic_off + p->offset_u, cw, ch, p->stride_c);
	plane(2, pic_off + p->offset_v, cw, ch, p->stride_c);
	/* one rectangle */
	re_invalidate_vertex_cache(ctx);
	re_bind_vertex_array_attrib(ctx, RE_ATTRIB_POS, 0, verts_off, sizeof(vtx), 2, RE_VERTEX_F32, RE_LOCATION_RSX);
	re_bind_vertex_array_attrib(ctx, RE_ATTRIB_TEX0, 0, verts_off + 8, sizeof(vtx), 2, RE_VERTEX_F32, RE_LOCATION_RSX);
	re_bind_vertex_array_attrib(ctx, RE_ATTRIB_TEX1, 0, verts_off + 16, sizeof(vtx), 4, RE_VERTEX_F32, RE_LOCATION_RSX);
	re_bind_vertex_array_attrib(ctx, RE_ATTRIB_TEX2, 0, verts_off + 32, sizeof(vtx), 4, RE_VERTEX_F32, RE_LOCATION_RSX);
	re_draw_vertex_array(ctx, RE_TYPE_QUADS, 0, 4);
	/* the units rsx_mc does not use are off again */
	re_texture_control(ctx, 1, RE_FALSE, 0, 0, RE_TEX_ANISO_1);
	re_texture_control(ctx, 2, RE_FALSE, 0, 0, RE_TEX_ANISO_1);
	if (re_overflow)
		return -1;
	st_cmd_bytes += (u64)((const u8 *)ctx->current - c0);
	gfx_state_touch();
	gfx_flip_nowait();                      /* (flushes) */
	return 0;
}

/* (under `lock`) a picture goes back to the caller; t: the flip that put it onto the screen (0: none) */
static void give_back(const tvp9_picture *p, s64 t)
{
	if (nd < DMAX) {
		done_t[nd] = t;
		done[nd++] = *p;
	}
}

/* the drawing thread's step: the flip of the frame drawn last, then the next frame */
static void step(void)
{
	tvp9_picture p;
	s64 t0, us;
	int again = 0, rc;

	if (!gfx_flip_done())                   /* (also the status screen's last flip, before the first frame) */
		return;
	if (have_drawn) {
		const s64 t = gcmGetLastFlipTime();

		if (st_frames == 0)
			st_first = t;
		else {
			const s64 gap = t - st_last;

			if (gap > st_gap_max)
				st_gap_max = gap;
			if (gap > 25000)                /* (more than one vertical blank later) */
				st_late++;
			if (gap > 41700)                /* (more than two) */
				st_very_late++;
		}
		st_last = t;
		st_frames++;
		if (t > t_drawn) {                  /* from the frame's commands to its flip */
			st_lat_us += t - t_drawn;
			if (t - t_drawn > st_lat_max)
				st_lat_max = t - t_drawn;
		}
		/* the RSX has read the picture's planes: the flip came after the draw */
		sysMutexLock(lock, 0);
		if (!redraw)
			give_back(&drawn, t);
		else if (!drawn_is_shown) {
			if (have_shown)
				give_back(&shown, 0);
			shown = drawn;
			have_shown = 1;
		}
		sysMutexUnlock(lock);
		have_drawn = 0;
	}
	sysMutexLock(lock, 0);
	if (nq) {
		p = queue[0];
		memmove(queue, queue + 1, sizeof(queue[0]) * (size_t)(--nq));
	} else if (redraw && have_shown) {
		p = shown;
		again = 1;
	} else {
		sysMutexUnlock(lock);
		return;
	}
	sysMutexUnlock(lock);
	t0 = sysGetSystemTime();
	rc = failed || map_pictures() != 0 ? -2 : 0;
	if (rc == 0) {
		gfx_lock();
		rc = frame(&p);
		gfx_unlock();
	}
	t_drawn = sysGetSystemTime();
	us = t_drawn - t0;
	if (rc != 0) {
		if (!failed)
			log_line(rc == -2 ? "vshow: the picture block could not be mapped for the RSX - nothing is shown" :
			         "vshow: no room in the command buffer for a frame - nothing more is shown");
		failed = 1;
		if (!again) {
			sysMutexLock(lock, 0);
			give_back(&p, 0);
			sysMutexUnlock(lock);
		}
		return;
	}
	st_emit_us += us;
	if (us > st_emit_max)
		st_emit_max = us;
	st_again += (u32)again;
	drawn = p;
	drawn_is_shown = again;
	have_drawn = 1;
}

static void show_thread(void *arg)
{
	s64 t0;

	(void)arg;
	while (!stop_flag) {
		step();
		usleep(300);
	}
	/* the end: the flip under way, then everything held goes back */
	t0 = sysGetSystemTime();
	while (have_drawn && !gfx_flip_done() && sysGetSystemTime() - t0 < WAIT_US)
		usleep(500);
	sysMutexLock(lock, 0);
	if (have_drawn && !drawn_is_shown)
		give_back(&drawn, gfx_flip_done() ? gcmGetLastFlipTime() : 0);
	if (have_shown)
		give_back(&shown, 0);
	while (nq)
		give_back(&queue[--nq], 0);
	sysMutexUnlock(lock);
	have_drawn = have_shown = 0;
	sysThreadExit(0);
}

int vshow_begin(void *picture_base, size_t picture_bytes, int redraw_last)
{
	if (once() != 0) {
		log_line("vshow: not set up (a program's constant, a mutex or RSX memory is missing)");
		return -1;
	}
	pic_base = picture_base;
	pic_bytes = picture_bytes;
	pic_mapped = pic_ours = 0;
	vw = vh = 0;
	nq = nd = have_drawn = have_shown = drawn_is_shown = 0;
	failed = 0;
	redraw = redraw_last;
	st_offered = st_taken = st_frames = st_again = st_late = st_very_late = st_restarts = 0;
	st_first = st_last = st_gap_max = st_emit_us = st_emit_max = st_lat_us = st_lat_max = 0;
	st_cmd_bytes = 0;
	gfx_quiet(1);                           /* the status screen leaves the RSX and the flips alone */
	stop_flag = 0;
	if (sysThreadCreate(&thread, show_thread, NULL, 1000, 0x10000, THREAD_JOINABLE, "teeshow") != 0) {
		log_line("vshow: its thread did not start");
		gfx_quiet(0);
		return -1;
	}
	running = 1;
	active = 1;
	return 0;
}

int vshow_offer(const tvp9_picture *pic)
{
	int taken = 0;

	if (!active)
		return 0;
	sysMutexLock(lock, 0);
	st_offered++;
	if (nq < QMAX && !failed && running) {
		queue[nq++] = *pic;
		st_taken++;
		taken = 1;
	}
	sysMutexUnlock(lock);
	return taken;
}

int vshow_room(void)
{
	return !active || !running || failed || nq < QMAX;
}

int vshow_poll_at(tvp9_picture *out, int64_t *flip_us)
{
	int got = 0;

	if (!active)
		return 0;
	sysMutexLock(lock, 0);
	if (nd) {
		*out = done[0];
		if (flip_us)
			*flip_us = done_t[0];
		--nd;
		memmove(done, done + 1, sizeof(done[0]) * (size_t)nd);
		memmove(done_t, done_t + 1, sizeof(done_t[0]) * (size_t)nd);
		got = 1;
	}
	sysMutexUnlock(lock);
	return got;
}

int vshow_poll(tvp9_picture *out)
{
	return vshow_poll_at(out, NULL);
}

int vshow_drain_at(tvp9_picture *out, int64_t *flip_us)
{
	if (!active)
		return 0;
	if (running) {                          /* the thread ends: it gives back all it holds */
		u64 ret;

		stop_flag = 1;
		__asm__ volatile("sync" ::: "memory");
		sysThreadJoin(thread, &ret);
		running = 0;
	}
	if (vshow_poll_at(out, flip_us))
		return 1;
	if (pic_ours) {
		gcmUnmapEaIoAddress(pic_base);
		pic_ours = 0;
	}
	pic_mapped = 0;
	return 0;
}

int vshow_drain(tvp9_picture *out)
{
	return vshow_drain_at(out, NULL);
}

void vshow_end(const char *name)
{
	if (!active)
		return;
	active = 0;
	gfx_quiet(0);
	log_line("%s: shown by the RSX: %u of %u pictures offered, %u frames flipped (%u of them a picture drawn again) in %.2f s = "
	         "%.1f a second; a flip more than one vertical blank after the one before: %u times, more than two: %u times "
	         "(longest gap %.1f ms); from a frame's commands to its flip %.1f ms (max %.1f); a frame's commands: %.0f bytes, "
	         "written in %.0f us (max %.0f, with the wait for the lock); command buffer started over %u times%s", name,
	         (unsigned)st_taken, (unsigned)st_offered, (unsigned)st_frames, (unsigned)st_again, (double)(st_last - st_first) / 1e6,
	         st_last > st_first ? (st_frames - 1) * 1e6 / (double)(st_last - st_first) : 0.0, (unsigned)st_late,
	         (unsigned)st_very_late, st_gap_max / 1e3, st_frames ? st_lat_us / 1e3 / st_frames : 0.0, st_lat_max / 1e3,
	         st_frames ? (double)st_cmd_bytes / st_frames : 0.0, st_frames ? (double)st_emit_us / st_frames : 0.0,
	         (double)st_emit_max, (unsigned)st_restarts, failed ? "; FAILED" : "");
}
