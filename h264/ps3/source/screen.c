#include "screen.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include <ppu-types.h>
#include <sys/mutex.h>

#include "font_data.h"
#include "gfx.h"

static sys_mutex_t lock;
static char text[SCREEN_LINES][SCREEN_COLS + 1];
static uint32_t color[SCREEN_LINES];
static volatile int dirty;          /* pictures still to draw: both buffers get every change */

int screen_init(void)
{
	sys_mutex_attr_t attr;

	memset(&attr, 0, sizeof(attr));
	attr.attr_protocol = SYS_MUTEX_PROTOCOL_FIFO;
	attr.attr_recursive = SYS_MUTEX_ATTR_NOT_RECURSIVE;
	attr.attr_pshared = SYS_MUTEX_ATTR_NOT_PSHARED;
	attr.attr_adaptive = SYS_MUTEX_ATTR_NOT_ADAPTIVE;
	strcpy(attr.name, "teescrn");
	if (sysMutexCreate(&lock, &attr) != 0)
		return -1;
	dirty = 2;
	return 0;
}

void screen_line(int i, uint32_t rgb, const char *fmt, ...)
{
	va_list ap;

	if (i < 0 || i >= SCREEN_LINES)
		return;
	sysMutexLock(lock, 0);
	va_start(ap, fmt);
	vsnprintf(text[i], sizeof(text[i]), fmt, ap);
	va_end(ap);
	color[i] = rgb;
	dirty = 2;
	sysMutexUnlock(lock);
}

void screen_scroll(int top)
{
	int i;

	if (top < 0 || top >= SCREEN_LINES)
		return;
	sysMutexLock(lock, 0);
	for (i = top; i < SCREEN_LINES - 1; i++) {
		memcpy(text[i], text[i + 1], sizeof(text[i]));
		color[i] = color[i + 1];
	}
	text[SCREEN_LINES - 1][0] = 0;
	dirty = 2;
	sysMutexUnlock(lock);
}

void screen_clear_from(int i)
{
	sysMutexLock(lock, 0);
	for (; i < SCREEN_LINES; i++)
		text[i][0] = 0;
	dirty = 2;
	sysMutexUnlock(lock);
}

static inline uint32_t mix(uint32_t bg, uint32_t fg, unsigned a)
{
	uint32_t r = (((bg >> 16) & 255) * (255 - a) + ((fg >> 16) & 255) * a) / 255;
	uint32_t g = (((bg >> 8) & 255) * (255 - a) + ((fg >> 8) & 255) * a) / 255;
	uint32_t b = ((bg & 255) * (255 - a) + (fg & 255) * a) / 255;

	return r << 16 | g << 8 | b;
}

static void draw(uint32_t *buf, int pitch, int w, int h)
{
	int cols = w / FONT_W - 4, rows = h / FONT_H - 1, line, x, y;
	uint32_t bg = COL_BG;
	uint64_t bg2 = (uint64_t)bg << 32 | bg;

	/* the background, two pixels a store */
	for (y = 0; y < h; y++) {
		uint64_t *p = (uint64_t *)(buf + y * pitch);

		for (x = 0; x < w / 2; x++)
			p[x] = bg2;
	}
	if (rows > SCREEN_LINES)
		rows = SCREEN_LINES;
	if (cols > SCREEN_COLS)
		cols = SCREEN_COLS;
	for (line = 0; line < rows; line++) {
		const char *s = text[line];
		int c;

		for (c = 0; c < cols && s[c]; c++) {
			unsigned ch = (unsigned char)s[c];
			const unsigned char *g;
			uint32_t *dst = buf + (FONT_H / 2 + line * FONT_H) * pitch + (2 + c) * FONT_W;

			if (ch < FONT_FIRST || ch >= FONT_FIRST + FONT_COUNT || ch == ' ')
				continue;
			g = font_data[ch - FONT_FIRST];
			for (y = 0; y < FONT_H; y++)
				for (x = 0; x < FONT_W; x++) {
					unsigned a = g[y * FONT_W + x];

					if (a)
						dst[y * pitch + x] = mix(bg, color[line], a);
				}
		}
	}
}

void screen_frame(void)
{
	gfx_begin_frame();
	if (dirty) {
		sysMutexLock(lock, 0);
		dirty--;
		draw(gfx_buffer(), gfx_pitch(), gfx_width(), gfx_height());
		sysMutexUnlock(lock);
	}
	gfx_end_frame();
}
