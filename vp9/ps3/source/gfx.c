/* Display setup and flipping, stripped down from TEE SPE Bench's gfx.c (which follows PSL1GHT's
   samples/graphics/blitting/source/rsxutil.cpp). The PPU draws the pictures itself; the RSX only
   flips them. */
#include "gfx.h"
#include "log.h"
#include "tv9_rsx_host.h"

#include <malloc.h>
#include <string.h>
#include <unistd.h>

#include <ppu-types.h>
#include <lv2/systime.h>
#include <rsx/rsx.h>
#include <sys/mutex.h>
#include <sysutil/video.h>

#define CB_SIZE          0x100000           /* RSX command buffer */
#define CB_REWIND_BYTES  (CB_SIZE / 2)      /* start over once this much of it is used */
#define WAIT_TIMEOUT_US  500000
/* main memory mapped for the RSX: the command buffer and libgcm's own megabyte (with no more than the command
   buffer's size gcmInitBody fails). Until 3.72 it was 4 MB: rsx_mc.c had its vertex ring behind the command buffer.
   Since 3.71 the ring is the building block's own memory, and the megabytes kept here were what the largest test
   clip had left - with the sound test before it, it ran out. */
#define HOST_SIZE        (CB_SIZE + 1024 * 1024)

#define LABEL_FINISH     255                /* labels 0-63 belong to the system */

static gcmContextData *context;
static void *host_addr;
static u32 width, height;
static u32 color_pitch, color_offset[2], *color_buffer[2];
static u32 curr_fb, flip_pending;
static u32 sync_value = 1;
static u32 *cb_first_begin, *cb_first_end;   /* the first segment, as gcmInit set it up */
static u32 cb_first_offset;
static sys_mutex_t cmd_lock;
static int cmd_lock_ok;
static volatile int quiet;

struct _gcmCtxData *gfx_context(void)
{
	return context;
}

void gfx_lock(void)
{
	if (cmd_lock_ok)
		sysMutexLock(cmd_lock, 0);
}

void gfx_unlock(void)
{
	if (cmd_lock_ok)
		sysMutexUnlock(cmd_lock);
}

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

/* The command buffer must never wrap (see TEE SPE Bench / TEE PS3 Live gfx.c): once half of it is
   used, the RSX reads up to here and the next frame starts again at the first segment. */
static void cb_rewind(void)
{
	gcmControlRegister volatile *ctrl = gcmGetControlRegister();
	s64 start = sysGetSystemTime();

	if ((u8 *)context->current - (u8 *)cb_first_begin < CB_REWIND_BYTES)
		return;
	rsxSetJumpCommand(context, cb_first_offset);
	__asm__ volatile("sync" ::: "memory");
	ctrl->put = cb_first_offset;
	while (ctrl->get != cb_first_offset) {
		if (sysGetSystemTime() - start > WAIT_TIMEOUT_US)
			break;
		usleep(30);
	}
	context->begin = cb_first_begin;
	context->current = cb_first_begin;
	context->end = cb_first_end;
}

void gfx_cb_check(void)
{
	cb_rewind();
}

/* the next commands from the buffer's beginning, once the RSX has read up to here; -1 when it did not within
   timeout_us (then nothing is reset: the caller gives up on the RSX) */
int gfx_cb_restart(int timeout_us)
{
	gcmControlRegister volatile *ctrl = gcmGetControlRegister();
	s64 start = sysGetSystemTime();

	if (context->current == cb_first_begin)
		return 0;
	rsxSetJumpCommand(context, cb_first_offset);
	__asm__ volatile("sync" ::: "memory");
	ctrl->put = cb_first_offset;
	while (ctrl->get != cb_first_offset) {
		if (sysGetSystemTime() - start > timeout_us)
			return -1;
		usleep(30);
	}
	context->begin = cb_first_begin;
	context->current = cb_first_begin;
	context->end = cb_first_end;
	return 0;
}

int gfx_cb_room(void)
{
	return (int)((u8 *)context->end - (u8 *)context->current);
}

void gfx_quiet(int on)
{
	quiet = on;
	__asm__ volatile("sync" ::: "memory");
	gfx_lock();                             /* (a screen frame under way is through) */
	gfx_unlock();
}

int gfx_is_quiet(void)
{
	return quiet;
}

static volatile unsigned state_gen;

void gfx_back_buffer(uint32_t *offset, uint32_t *pitch)
{
	*offset = color_offset[curr_fb];
	*pitch = color_pitch;
}

void gfx_flip_nowait(void)
{
	gcmSetFlip(context, curr_fb);
	rsxFlushBuffer(context);                /* (no gcmSetWaitFlip: the RSX goes on with what follows) */
	flip_pending = 1;
	curr_fb ^= 1;
}

int gfx_flip_done(void)
{
	if (!flip_pending)
		return 1;
	if (gcmGetFlipStatus() != 0)
		return 0;
	gcmResetFlipStatus();
	flip_pending = 0;
	return 1;
}

void gfx_state_touch(void)
{
	state_gen++;
}

unsigned gfx_state_gen(void)
{
	return state_gen;
}

/* ---- what the building block's RSX part asks of the display code (tv9_rsx_host.h) ---- */

void *tv9h_context(void)
{
	return context;
}

void tv9h_lock(void)
{
	gfx_lock();
}

void tv9h_unlock(void)
{
	gfx_unlock();
}

int tv9h_cb_room(void)
{
	return gfx_cb_room();
}

int tv9h_cb_restart(int timeout_us)
{
	return gfx_cb_restart(timeout_us);
}

unsigned tv9h_state_gen(void)
{
	return state_gen;
}

void tv9h_predicting(int on)
{
	gfx_quiet(on);                          /* (the status screen's frames end with a flip wait: none meanwhile) */
}

void *tv9h_local_alloc(uint32_t align, uint32_t bytes)
{
	return rsxMemalign(align, bytes);
}

void tv9h_local_free(void *p)
{
	rsxFree(p);
}

void *gfx_host_free(size_t *bytes)
{
	*bytes = HOST_SIZE - CB_SIZE;
	return (u8 *)host_addr + CB_SIZE;
}

int gfx_init(void)
{
	sys_mutex_attr_t mattr;
	videoState state;
	videoResolution res;
	videoConfiguration vconfig;

	memset(&mattr, 0, sizeof(mattr));
	mattr.attr_protocol = SYS_MUTEX_PROTOCOL_FIFO;
	mattr.attr_recursive = SYS_MUTEX_ATTR_NOT_RECURSIVE;
	mattr.attr_pshared = SYS_MUTEX_ATTR_NOT_PSHARED;
	mattr.attr_adaptive = SYS_MUTEX_ATTR_NOT_ADAPTIVE;
	strcpy(mattr.name, "teegfx");
	cmd_lock_ok = sysMutexCreate(&cmd_lock, &mattr) == 0;
	host_addr = memalign(1024 * 1024, HOST_SIZE);
	if (!host_addr || rsxInit(&context, CB_SIZE, HOST_SIZE, host_addr) != 0)
		return -1;
	cb_first_begin = context->begin;
	cb_first_end = context->end;
	rsxAddressToOffset(cb_first_begin, &cb_first_offset);
	log_line("gfx: command buffer at %p, libgcm's first segment %p .. %p (offset 0x%x)", host_addr, (void *)cb_first_begin,
	         (void *)cb_first_end, (unsigned)cb_first_offset);
	/* libgcm cuts the command buffer into 32 KB segments and calls a callback at each one's end (3.39 E2: the RSX hung
	   there). With the end moved to the buffer's own, the callback is never reached: cb_rewind and gfx_cb_restart start
	   over long before */
	if ((u8 *)cb_first_begin == (u8 *)host_addr + 0x1000 && (u8 *)cb_first_end < (u8 *)host_addr + 0x8000) {
		cb_first_end = (u32 *)((u8 *)host_addr + CB_SIZE - 256);
		context->end = cb_first_end;
	} else {
		log_line("gfx: unexpected command buffer layout - libgcm's segments stay");
	}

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

void gfx_begin_frame(void)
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

uint32_t *gfx_buffer(void)
{
	return color_buffer[curr_fb];
}

int gfx_pitch(void)
{
	return (int)width;
}

void gfx_end_frame(void)
{
	__asm__ volatile("sync" ::: "memory");   /* the PPU's pixels are out before the flip */
	cb_rewind();
	gcmSetFlip(context, curr_fb);
	rsxFlushBuffer(context);
	gcmSetWaitFlip(context);
	flip_pending = 1;
	curr_fb ^= 1;
}
