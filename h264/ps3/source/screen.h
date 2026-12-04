/* The screen: lines of text the test thread sets and the main thread draws (16x32 Source Code Pro cells). */
#ifndef SCREEN_H
#define SCREEN_H

#include <stdint.h>

#define SCREEN_LINES  32
#define SCREEN_COLS   112

/* colours */
#define COL_TEXT   0xE8E8E8
#define COL_DIM    0x8C96A0
#define COL_HEAD   0xFFD24A
#define COL_GOOD   0x5CE07A
#define COL_BAD    0xFF5A5A
#define COL_BG     0x10161E

int  screen_init(void);
/* line i (0..SCREEN_LINES-1); printf-style */
void screen_line(int i, uint32_t rgb, const char *fmt, ...) __attribute__((format(printf, 3, 4)));
/* lines top..SCREEN_LINES-1 move up by one, the last one is cleared */
void screen_scroll(int top);
void screen_clear_from(int i);
/* the main thread: draws into the back buffer if something changed, flips every frame */
void screen_frame(void);

#endif
