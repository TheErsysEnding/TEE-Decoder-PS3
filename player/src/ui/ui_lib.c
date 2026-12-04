/* ui_lib.c - TEE Media Player PS3: the UI's live view of the media library (mp_library.h, V0.0.2).

   Once a frame (ui_lib_update, from ui_frame_update) the library's generation is compared with the one read last;
   when it changed, the counts of the three kinds (mp_library_stats) and the newest new files (mp_library_recent) are
   read again - at most every UI_LIB_READ_US, so that a library busy probing many files does not cost the UI a copy
   every frame - and ui_lib_seq() changes: the home screen and the gallery compare it and re-read what they show.

   The news (mp_library_take_news) become the note "2 neue Videos" (a toast with the gallery's icon) wherever the user
   is - except in the video player (the library holds still then anyway): kept until the player has gone. The first
   full look's files are no news: while any kind is still being looked at for the first time, what take_news says is
   dropped.

   The tints: twelve colour pairs around the colour wheel; a file's name picks its pair (FNV-1a, mixed), so a tile or a
   cover looks the same every time - laid over a cool slate for the gallery's tiles, full for the music's covers. */
#include <stdio.h>
#include <string.h>

#include "ui.h"

#define NEWEST 3
#define RECENT 8                          /* the newest files a kind looked at for the new ones among them */

static struct {
	uint32_t gen, seq;
	int have, dirty, ready;
	int64_t read_t;
	mp_lib_stats st[MP_LIB_KINDS];
	mp_lib_item newest[NEWEST];
	const mp_lib_item *newest_p[NEWEST];
	int nnewest;
	int pending[MP_LIB_KINDS];
	mp_lib_item recent[RECENT];
} B;

static void read_newest(void)
{
	int kind, i, j;

	B.nnewest = 0;
	for (kind = 0; kind < MP_LIB_KINDS; kind++) {
		const int n = mp_library_recent(kind, B.recent, RECENT);

		for (i = 0; i < n; i++) {
			const mp_lib_item *it = &B.recent[i];
			int at;

			if (!it->is_new || it->is_dir)
				continue;
			for (at = 0; at < B.nnewest; at++)
				if (it->mtime > B.newest[at].mtime)
					break;
			if (at >= NEWEST)
				continue;
			for (j = (B.nnewest < NEWEST ? B.nnewest : NEWEST - 1); j > at; j--)
				B.newest[j] = B.newest[j - 1];
			B.newest[at] = *it;
			if (B.nnewest < NEWEST)
				B.nnewest++;
		}
	}
	for (i = 0; i < B.nnewest; i++)
		B.newest_p[i] = &B.newest[i];
}

static void read_all(void)
{
	int kind, added[MP_LIB_KINDS], scanning = 0, any = 0;

	for (kind = 0; kind < MP_LIB_KINDS; kind++) {
		mp_library_stats(kind, &B.st[kind]);
		scanning |= B.st[kind].scanning;
	}
	read_newest();
	mp_library_take_news(added);
	for (kind = 0; kind < MP_LIB_KINDS; kind++)
		if (added[kind] > 0) {
			any = 1;
			if (!scanning)
				B.pending[kind] += added[kind];
		}
	if (!scanning && !B.ready)
		mp_log("ui: library: the first look is done");
	B.ready = !scanning;
	B.seq++;
	B.have = 1;
	B.read_t = ui_f.now;
	mp_log("ui: library gen %u: %d videos (%d new), %d tracks (%d new), %d pictures (%d new)%s%s", (unsigned)B.gen,
	       B.st[0].files, B.st[0].new_files, B.st[1].files, B.st[1].new_files, B.st[2].files, B.st[2].new_files,
	       scanning ? ", looking" : "", any ? (scanning ? ", news dropped (the first look)" : ", news") : "");
}

void ui_lib_update(void)
{
	const uint32_t g = mp_library_generation();

	if (g != B.gen || !B.have) {
		B.gen = g;
		B.dirty = 1;
	}
	if (B.dirty && (!B.have || ui_f.now - B.read_t >= UI_LIB_READ_US)) {
		B.dirty = 0;
		read_all();
	}
	if ((B.pending[0] || B.pending[1] || B.pending[2]) && ui_nav_top() != &scr_player && ui_nav_top() != &scr_start) {
		char b[192];

		if (ui_fmt_news(b, (int)sizeof(b), B.pending) > 0) {
			ui_toast(UI_TOAST_NEWS, b);
			ui_sound(UI_SND_NEWS, "new files");
		}
		memset(B.pending, 0, sizeof(B.pending));
	}
}

uint32_t ui_lib_seq(void)
{
	return B.seq;
}

const mp_lib_stats *ui_lib_stats(int kind)
{
	static const mp_lib_stats none = { 0, 0, 0, 0, 0, 1 };

	return kind >= 0 && kind < MP_LIB_KINDS && B.have ? &B.st[kind] : &none;
}

int ui_lib_ready(void)
{
	return B.have && B.ready;
}

int ui_lib_newest(const mp_lib_item **out, int max)
{
	int i, n = B.nnewest < max ? B.nnewest : max;

	for (i = 0; i < n; i++)
		out[i] = B.newest_p[i];
	return n;
}

/* ---- tints ---------------------------------------------------------------------------------------------------- */
static const uint32_t palette[12][2] = {
	{ 0xFB7185FFu, 0xBE123CFFu },         /* coral */
	{ 0xFB923CFFu, 0xC2410CFFu },         /* orange */
	{ 0xFBBF24FFu, 0xB45309FFu },         /* amber */
	{ 0x9CCB45FFu, 0x3F6212FFu },         /* lime */
	{ 0x34D399FFu, 0x047857FFu },         /* emerald */
	{ 0x2DD4BFFFu, 0x0F766EFFu },         /* teal */
	{ 0x22D3EEFFu, 0x0E7490FFu },         /* cyan */
	{ 0x38BDF8FFu, 0x1D4ED8FFu },         /* sky */
	{ 0x818CF8FFu, 0x3730A3FFu },         /* indigo */
	{ 0xA78BFAFFu, 0x6D28D9FFu },         /* violet */
	{ 0xE879F9FFu, 0xA21CAFFFu },         /* fuchsia */
	{ 0xF472B6FFu, 0x9D174DFFu },         /* rose */
};

static const uint8_t tile_hues[9] = { 0, 4, 5, 6, 7, 8, 9, 10, 11 };

void ui_tint(const char *seed, int full, uint32_t *top, uint32_t *bottom)
{
	uint32_t h = 2166136261u;
	const uint32_t *pair;

	for (; seed && *seed; seed++)
		h = (h ^ (unsigned char)*seed) * 16777619u;
	h ^= h >> 15;                         /* (the low bits of FNV-1a mix poorly) */
	h *= 0x2C1B3C6Du;
	h ^= h >> 12;
	/* (muted, the warm yellows turn to mud: the tiles take the other nine) */
	pair = full ? palette[h % 12u] : palette[tile_hues[h % 9u]];
	if (full) {
		*top = pair[0];
		*bottom = pair[1];
	} else {
		/* the gallery's tiles: the hue over a cool slate, light at the top - calm, but each file its own */
		*top = ui_mix(0x2A3550FFu, pair[0], 0.34f);
		*bottom = ui_mix(0x161E32FFu, pair[1], 0.30f);
	}
}
