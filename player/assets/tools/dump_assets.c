/* dump_assets.c - TEE Media Player PS3 asset tool (Mac): writes the generated assets as the program sees them -
   compiled from the C files of player/assets/gen through mp_font.h / mp_assets.h - as one JSON file for
   check_assets.mjs (gate G2). Byte arrays are base64, the sound samples little-endian int16 in base64 (written value
   by value, the same on any host). The icons beyond mp_assets.h (mp_icons_more.h, V0.0.2) follow mp_assets.h's in
   "pos" and are counted in "more_count".

     dump_assets <out.json> */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* mp_assets.h's first comment holds a slash followed by an asterisk, which -Wcomment (part of -Wall) reports; until
   the header words it otherwise, its include is wrapped (clang and GCC both honour this pragma) */
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wcomment"
#include "mp_assets.h"
#pragma GCC diagnostic pop
#include "mp_font.h"
#include "mp_icons_more.h"

static void b64(FILE *f, const unsigned char *p, size_t n)
{
	static const char t[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
	fputc('"', f);
	for (size_t i = 0; i < n; i += 3) {
		unsigned v = (unsigned)p[i] << 16 | (i + 1 < n ? (unsigned)p[i + 1] << 8 : 0) | (i + 2 < n ? p[i + 2] : 0);
		fputc(t[v >> 18 & 63], f);
		fputc(t[v >> 12 & 63], f);
		fputc(i + 1 < n ? t[v >> 6 & 63] : '=', f);
		fputc(i + 2 < n ? t[v & 63] : '=', f);
	}
	fputc('"', f);
}

static void jstr(FILE *f, const char *s)
{
	fputc('"', f);
	for (; s && *s; s++) {
		unsigned char c = (unsigned char)*s;
		if (c == '"' || c == '\\')
			fprintf(f, "\\%c", c);
		else if (c < 0x20)
			fprintf(f, "\\u%04x", c);
		else
			fputc(c, f);
	}
	fputc('"', f);
}

int main(int argc, char **argv)
{
	if (argc != 2) {
		fprintf(stderr, "usage: dump_assets <out.json>\n");
		return 2;
	}
	FILE *f = fopen(argv[1], "w");
	if (!f) {
		perror(argv[1]);
		return 1;
	}
	fprintf(f, "{\"font_count\":%d,\"fonts\":[", MP_FONT_COUNT);
	for (int i = 0; i < MP_FONT_COUNT; i++) {
		const mp_font_data *d = mp_fonts[i];
		if (i)
			fputc(',', f);
		if (!d) {
			fputs("null", f);
			continue;
		}
		fputs("{\"name\":", f);
		jstr(f, d->name);
		fprintf(f, ",\"base_size\":%d,\"spread\":%d,\"ascent\":%d,\"descent\":%d,\"line_gap\":%d,\"atlas_w\":%d,"
		           "\"atlas_h\":%d,\"nglyphs\":%d,\"nkern\":%d,\"glyphs\":[",
		        d->base_size, d->spread, d->ascent, d->descent, d->line_gap, d->atlas_w, d->atlas_h, d->nglyphs,
		        d->nkern);
		for (int g = 0; g < d->nglyphs; g++) {
			const mp_glyph *p = &d->glyphs[g];
			fprintf(f, "%s[%u,%u,%u,%u,%u,%d,%d,%u]", g ? "," : "", (unsigned)p->cp, p->x, p->y, p->w, p->h, p->left,
			        p->top, p->advance);
		}
		fputs("],\"kern\":[", f);
		for (int k = 0; k < d->nkern; k++)
			fprintf(f, "%s[%u,%u,%d]", k ? "," : "", (unsigned)d->kern[k].left, (unsigned)d->kern[k].right,
			        d->kern[k].adjust);
		fputs("],\"atlas\":", f);
		if (d->atlas && d->atlas_w > 0 && d->atlas_h > 0)
			b64(f, d->atlas, (size_t)d->atlas_w * d->atlas_h);
		else
			fputs("\"\"", f);
		fputc('}', f);
	}
	fprintf(f, "],\"icon_count\":%d,\"more_count\":%d,\"icons\":{\"atlas_w\":%d,\"atlas_h\":%d,\"cell\":%d,"
	           "\"spread\":%d,\"pos\":[",
	        MP_ICON_COUNT, MP_ICON_ALL_COUNT - MP_ICON_COUNT, mp_icons.atlas_w, mp_icons.atlas_h, mp_icons.cell,
	        mp_icons.spread);
	for (int i = 0; i < MP_ICON_COUNT; i++)
		fprintf(f, "%s[%u,%u]", i ? "," : "", mp_icons.pos[i].x, mp_icons.pos[i].y);
	for (int i = 0; i < MP_ICON_ALL_COUNT - MP_ICON_COUNT; i++)
		fprintf(f, ",[%u,%u]", mp_icons_more[i].x, mp_icons_more[i].y);
	fputs("],\"atlas\":", f);
	if (mp_icons.atlas && mp_icons.atlas_w > 0 && mp_icons.atlas_h > 0)
		b64(f, mp_icons.atlas, (size_t)mp_icons.atlas_w * mp_icons.atlas_h);
	else
		fputs("\"\"", f);
	fprintf(f, "},\"sound_count\":%d,\"sounds\":[", MP_SND_COUNT);
	for (int i = 0; i < MP_SND_COUNT; i++) {
		const mp_sound_data *s = &mp_sounds[i];
		fprintf(f, "%s{\"name\":", i ? "," : "");
		jstr(f, s->name);
		fprintf(f, ",\"frames\":%d,\"pcm\":", s->frames);
		size_t n = s->frames > 0 && s->pcm ? (size_t)s->frames * 2 : 0;
		unsigned char *le = malloc(n * 2 + 1);
		if (!le)
			return 1;
		for (size_t k = 0; k < n; k++) {
			unsigned v = (unsigned)(unsigned short)s->pcm[k];
			le[2 * k] = (unsigned char)(v & 255);
			le[2 * k + 1] = (unsigned char)(v >> 8);
		}
		b64(f, le, n * 2);
		free(le);
		fputc('}', f);
	}
	fputs("]}\n", f);
	if (ferror(f) | fclose(f)) {
		perror(argv[1]);
		return 1;
	}
	return 0;
}
