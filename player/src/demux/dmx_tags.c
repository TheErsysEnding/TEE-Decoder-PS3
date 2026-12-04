/* dmx_tags.c - TEE Media Player PS3, containers: the tags of mp_demux_tag (TITLE, ARTIST, ALBUM, DATE, TRACKNUMBER) and
   the text they come in.
     Vorbis comments (Vorbis I 5.2.1, RFC 7845 5.2: OpusTags; also FLAC's VORBIS_COMMENT block): a vendor string and
       "KEY=value" fields, UTF-8, keys without regard to case.
     ID3v2.2 / 2.3 / 2.4 (id3.org's informal standards): a header ("ID3", version, flags, a 28-bit sync-safe size), an
       extended header, frames (v2.2: 3-character IDs and 24-bit sizes; v2.3: 4 characters, 32-bit sizes; v2.4:
       sync-safe sizes), unsynchronisation (v2.3: the whole tag, v2.4: per frame), text frames in ISO 8859-1, UTF-16
       with a byte order mark, UTF-16BE or UTF-8 (the first of several strings). Compressed or encrypted frames are
       skipped.
     ID3v1 (128 bytes at a file's end: "TAG", title, artist, album, year, comment with the ID3v1.1 track number).
   Every text becomes UTF-8 (control characters as spaces, the spaces at both ends off), cut at DMX_TAG_LEN bytes on
   a character's boundary. A tag is kept from the source with the highest priority (the first of equal ones), so that
   a format can prefer, say, a track-level Matroska tag to a global one. */
#include <string.h>
#include "dmx_int.h"

/* ---- text ------------------------------------------------------------------------------------------------------ */
/* the length of the valid UTF-8 sequence at s (n bytes left), 0 when there is none (overlong forms, surrogates and
   code points above U+10FFFF are not valid) */
static int utf8_seq(const uint8_t *s, int64_t n, uint32_t *cp)
{
	uint32_t c = s[0], v;
	int len;

	if (c < 0x80) {
		*cp = c;
		return 1;
	}
	if (c >= 0xC2 && c <= 0xDF)
		len = 2, v = c & 0x1F;
	else if (c >= 0xE0 && c <= 0xEF)
		len = 3, v = c & 0x0F;
	else if (c >= 0xF0 && c <= 0xF4)
		len = 4, v = c & 0x07;
	else
		return 0;
	if (n < len)
		return 0;
	for (int k = 1; k < len; k++) {
		if ((s[k] & 0xC0) != 0x80)
			return 0;
		v = v << 6 | (s[k] & 0x3F);
	}
	if ((len == 3 && v < 0x800) || (len == 4 && (v < 0x10000 || v > 0x10FFFF)) || (v >= 0xD800 && v <= 0xDFFF))
		return 0;
	*cp = v;
	return len;
}

/* appends code point cp to dst (o bytes used of cap - 1); returns the new length, or -1 when it does not fit */
static int put_cp(char *dst, int cap, int o, uint32_t cp)
{
	uint8_t b[4];
	int len;

	if (cp < 0x20 || cp == 0x7F)
		cp = ' ';                           /* (control characters: tabs, line breaks of multi-line tags) */
	if (cp < 0x80) {
		b[0] = (uint8_t)cp;
		len = 1;
	} else if (cp < 0x800) {
		b[0] = (uint8_t)(0xC0 | cp >> 6);
		b[1] = (uint8_t)(0x80 | (cp & 0x3F));
		len = 2;
	} else if (cp < 0x10000) {
		b[0] = (uint8_t)(0xE0 | cp >> 12);
		b[1] = (uint8_t)(0x80 | ((cp >> 6) & 0x3F));
		b[2] = (uint8_t)(0x80 | (cp & 0x3F));
		len = 3;
	} else {
		b[0] = (uint8_t)(0xF0 | cp >> 18);
		b[1] = (uint8_t)(0x80 | ((cp >> 12) & 0x3F));
		b[2] = (uint8_t)(0x80 | ((cp >> 6) & 0x3F));
		b[3] = (uint8_t)(0x80 | (cp & 0x3F));
		len = 4;
	}
	if (o + len > cap - 1)
		return -1;
	memcpy(dst + o, b, (size_t)len);
	return o + len;
}

int dmx_text_utf8(char *dst, int cap, const uint8_t *s, int64_t n, int enc)
{
	int o = 0;
	int64_t i = 0;

	if (cap <= 0)
		return 0;
	dst[0] = 0;
	if (!s || n <= 0)
		return 0;
	if (enc == DMX_TXT_TEXT) {
		/* UTF-8 when all of it is (up to a terminating 0), else ISO 8859-1 */
		enc = DMX_TXT_UTF8;
		for (int64_t k = 0; k < n && s[k];) {
			uint32_t cp;
			int l = utf8_seq(s + k, n - k, &cp);

			if (!l) {
				enc = DMX_TXT_LATIN1;
				break;
			}
			k += l;
		}
	}
	if (enc == DMX_TXT_UTF16 || enc == DMX_TXT_UTF16BE) {
		int le = 0;

		if (enc == DMX_TXT_UTF16 && n >= 2 && ((s[0] == 0xFF && s[1] == 0xFE) || (s[0] == 0xFE && s[1] == 0xFF))) {
			le = s[0] == 0xFF;
			i = 2;
		}
		while (i + 1 < n) {
			uint32_t u = le ? (uint32_t)s[i + 1] << 8 | s[i] : (uint32_t)s[i] << 8 | s[i + 1], cp = u;

			i += 2;
			if (u == 0)
				break;
			if (u >= 0xD800 && u <= 0xDBFF && i + 1 < n) {
				uint32_t w = le ? (uint32_t)s[i + 1] << 8 | s[i] : (uint32_t)s[i] << 8 | s[i + 1];

				if (w >= 0xDC00 && w <= 0xDFFF) {
					cp = 0x10000 + ((u - 0xD800) << 10) + (w - 0xDC00);
					i += 2;
				} else {
					cp = '?';
				}
			} else if (u >= 0xD800 && u <= 0xDFFF) {
				cp = '?';                   /* (an unpaired surrogate) */
			}
			if ((o = put_cp(dst, cap, o, cp)) < 0)
				break;
			dst[o] = 0;
		}
		return (int)strlen(dst);
	}
	while (i < n && s[i]) {
		uint32_t cp;
		int l;

		if (enc == DMX_TXT_LATIN1) {
			cp = s[i];
			l = 1;
		} else if (!(l = utf8_seq(s + i, n - i, &cp))) {
			cp = '?';                       /* (a byte that is not UTF-8 in a text that should be) */
			l = 1;
		}
		i += l;
		if ((o = put_cp(dst, cap, o, cp)) < 0)
			break;
		dst[o] = 0;
	}
	return (int)strlen(dst);
}

void dmx_utf8_copy(char *dst, int cap, const char *src)
{
	size_t n = strlen(src);

	if (cap <= 0)
		return;
	if (n > (size_t)cap - 1) {
		n = (size_t)cap - 1;
		while (n > 0 && ((uint8_t)src[n] & 0xC0) == 0x80)
			n--;                            /* (src[n] is the first byte left out: not inside a character) */
	}
	memcpy(dst, src, n);
	dst[n] = 0;
}

/* ---- the tag store --------------------------------------------------------------------------------------------- */
int dmx_tag_key(const uint8_t *name, int64_t len)
{
	static const char *keys[DMX_NTAGS] = { "TITLE", "ARTIST", "ALBUM", "DATE", "TRACKNUMBER" };

	for (int k = 0; k < DMX_NTAGS; k++) {
		int64_t l = (int64_t)strlen(keys[k]), i;

		if (len != l)
			continue;
		for (i = 0; i < l; i++) {
			uint8_t c = name[i];

			if (c >= 'a' && c <= 'z')
				c = (uint8_t)(c - 32);
			if (c != (uint8_t)keys[k][i])
				break;
		}
		if (i == l)
			return k;
	}
	return -1;
}

void dmx_tag_set(mp_demux *d, int key, const uint8_t *s, int64_t n, int enc, int prio)
{
	char t[DMX_TAG_LEN];
	int a = 0, b;

	if (key < 0 || key >= DMX_NTAGS || (d->tag[key][0] && prio <= d->tag_prio[key]))
		return;
	b = dmx_text_utf8(t, sizeof(t), s, n, enc);
	while (a < b && t[a] == ' ')
		a++;
	while (b > a && t[b - 1] == ' ')
		b--;
	if (b <= a)
		return;
	memcpy(d->tag[key], t + a, (size_t)(b - a));
	d->tag[key][b - a] = 0;
	d->tag_prio[key] = prio;
}

/* ---- Vorbis comments ------------------------------------------------------------------------------------------- */
void dmx_vorbis_comments(mp_demux *d, const uint8_t *p, int64_t n, int prio)
{
	int64_t pos, count;

	if (!p || n < 8)
		return;
	pos = 4 + (int64_t)rl32(p);                 /* the vendor string */
	if (pos > n - 4)
		return;
	count = rl32(p + pos);
	pos += 4;
	for (int64_t i = 0; i < count && pos <= n - 4; i++) {
		int64_t len = rl32(p + pos);
		const uint8_t *c, *eq;

		pos += 4;
		if (len > n - pos)
			break;
		c = p + pos;
		eq = memchr(c, '=', (size_t)len);
		if (eq) {
			int key = dmx_tag_key(c, eq - c);

			if (key >= 0)
				dmx_tag_set(d, key, eq + 1, len - (eq - c) - 1, DMX_TXT_UTF8, prio);
		}
		pos += len;
	}
}

/* ---- ID3v2 ----------------------------------------------------------------------------------------------------- */
static uint32_t syncsafe(const uint8_t *p)
{
	return (uint32_t)(p[0] & 0x7F) << 21 | (uint32_t)(p[1] & 0x7F) << 14 | (uint32_t)(p[2] & 0x7F) << 7 | (p[3] & 0x7F);
}

int64_t dmx_id3v2_len(const uint8_t *p, int n)
{
	if (n < 10 || p[0] != 'I' || p[1] != 'D' || p[2] != '3' || p[3] < 2 || p[3] > 4 || p[4] == 0xFF)
		return 0;
	if ((p[6] | p[7] | p[8] | p[9]) & 0x80)
		return 0;
	return 10 + (int64_t)syncsafe(p + 6) + (p[3] == 4 && (p[5] & 0x10) ? 10 : 0);
}

/* removes unsynchronisation (every 0xFF 0x00 -> 0xFF) from n bytes in place; returns the new length */
static int64_t unsync(uint8_t *b, int64_t n)
{
	int64_t o = 0;

	for (int64_t i = 0; i < n; i++) {
		b[o++] = b[i];
		if (b[i] == 0xFF && i + 1 < n && b[i + 1] == 0)
			i++;
	}
	return o;
}

/* a text frame's content: the encoding byte, then the text (the first string) */
static void id3_text(mp_demux *d, int key, const uint8_t *f, int64_t n, int prio)
{
	static const int enc[4] = { DMX_TXT_LATIN1, DMX_TXT_UTF16, DMX_TXT_UTF16BE, DMX_TXT_UTF8 };

	if (n < 2 || f[0] > 3)
		return;
	dmx_tag_set(d, key, f + 1, n - 1, enc[f[0]], prio);
}

/* ID3v2.2 / 2.3's date in three frames: the year (TYER), the day and month (TDAT, DDMM), the time (TIME, HHMM) */
enum { ID3_YEAR = DMX_NTAGS, ID3_DAYMONTH, ID3_TIME };

/* a text frame's content as 4 digits (ffmpeg's get_date_tag: exactly 4 of them) into out[4]; 1, 0 */
static int id3_digits4(char *out, const uint8_t *f, int64_t n)
{
	static const int enc[4] = { DMX_TXT_LATIN1, DMX_TXT_UTF16, DMX_TXT_UTF16BE, DMX_TXT_UTF8 };
	char t[16];

	if (n < 2 || f[0] > 3 || dmx_text_utf8(t, sizeof(t), f + 1, n - 1, enc[f[0]]) != 4)
		return 0;
	for (int k = 0; k < 4; k++)
		if (t[k] < '0' || t[k] > '9')
			return 0;
	memcpy(out, t, 4);
	return 1;
}

static int id3_key(const uint8_t *id, int idlen)
{
	static const struct { const char *id; int key; } map[] = {
		{ "TIT2", DMX_TAG_TITLE }, { "TPE1", DMX_TAG_ARTIST }, { "TALB", DMX_TAG_ALBUM }, { "TDRC", DMX_TAG_DATE },
		{ "TYER", ID3_YEAR }, { "TDAT", ID3_DAYMONTH }, { "TIME", ID3_TIME }, { "TDRL", DMX_TAG_DATE },
		{ "TRCK", DMX_TAG_TRACK }, { "TT2", DMX_TAG_TITLE }, { "TP1", DMX_TAG_ARTIST }, { "TAL", DMX_TAG_ALBUM },
		{ "TYE", ID3_YEAR }, { "TDA", ID3_DAYMONTH }, { "TIM", ID3_TIME }, { "TRK", DMX_TAG_TRACK },
	};

	for (size_t k = 0; k < sizeof(map) / sizeof(map[0]); k++)
		if ((int)strlen(map[k].id) == idlen && !memcmp(map[k].id, id, (size_t)idlen))
			return map[k].key;
	return -1;
}

/* 1 when a frame header, the padding or the end of the frames is at `at` */
static int id3_frame_follows(const uint8_t *body, int64_t size, int64_t at)
{
	if (at == size)
		return 1;
	if (at > size)
		return 0;
	if (body[at] == 0)
		return 1;
	if (at + 4 > size)
		return 0;
	for (int k = 0; k < 4; k++)
		if (!((body[at + k] >= 'A' && body[at + k] <= 'Z') || (body[at + k] >= '0' && body[at + k] <= '9')))
			return 0;
	return 1;
}

/* the size of the ID3v2.4 frame whose header is at pos: sync-safe as the standard says - but iTunes wrote plain
   32-bit sizes: those when the bytes cannot be sync-safe, or when only the plain size lands on the next frame, the
   padding or the end (ffmpeg's and TagLib's rule) */
static int64_t id3_v24_size(const uint8_t *body, int64_t size, int64_t pos)
{
	const uint8_t *h = body + pos;
	const int64_t ss = (int64_t)syncsafe(h + 4), raw = (int64_t)rb32(h + 4);

	if ((h[4] | h[5] | h[6] | h[7]) & 0x80)
		return raw;
	if (raw == ss || id3_frame_follows(body, size, pos + 10 + ss) || !id3_frame_follows(body, size, pos + 10 + raw))
		return ss;
	return raw;
}

void dmx_id3v2_tags(mp_demux *d, const uint8_t *p, int64_t n, int prio)
{
	int ver, flags, idlen, hlen, have[3] = { 0, 0, 0 };
	int64_t size, pos;
	uint8_t *body;
	char dt[3][4];

	if (n < 10 || !dmx_id3v2_len(p, (int)(n < 16 ? n : 16)))
		return;
	ver = p[3];
	flags = p[5];
	size = syncsafe(p + 6);
	if (size > n - 10)
		size = n - 10;                      /* (a cut tag: the frames that are there) */
	if (ver == 2 && (flags & 0x40))
		return;                             /* (v2.2 "compression": never defined - the tag cannot be read) */
	body = dmx_alloc((size_t)(size ? size : 1));
	if (!body)
		return;
	memcpy(body, p + 10, (size_t)size);
	if (ver < 4 && (flags & 0x80))
		size = unsync(body, size);          /* (v2.2 / v2.3: the whole tag) */
	pos = 0;
	if (ver >= 3 && (flags & 0x40) && size >= 4) {
		/* the extended header: v2.3 its size without the size's own 4 bytes, v2.4 a sync-safe size with them */
		pos = ver == 3 ? 4 + (int64_t)rb32(body) : (int64_t)syncsafe(body);
		if (pos < 4 || pos > size)
			pos = size;
	}
	idlen = ver == 2 ? 3 : 4;
	hlen = ver == 2 ? 6 : 10;
	while (pos + hlen <= size) {
		const uint8_t *h = body + pos;
		int64_t fs;
		int ff = 0, key;

		if (h[0] == 0)
			break;                          /* (padding) */
		for (int k = 0; k < idlen; k++)
			if (!((h[k] >= 'A' && h[k] <= 'Z') || (h[k] >= '0' && h[k] <= '9')))
				goto done;                  /* (not a frame: broken, or the padding of a bad writer) */
		fs = ver == 2 ? (int64_t)rb24(h + 3) : ver == 3 ? (int64_t)rb32(h + 4) : id3_v24_size(body, size, pos);
		if (ver >= 3)
			ff = h[9];
		pos += hlen;
		if (fs > size - pos)
			break;
		key = id3_key(h, idlen);
		if (key >= 0) {
			uint8_t *f = body + pos;
			int64_t fl = fs;

			if (ver == 3) {
				if (ff & 0xC0)              /* compression, encryption */
					key = -1;
				else if (ff & 0x20) {       /* grouping identity */
					f++;
					fl--;
				}
			} else if (ver == 4) {
				if (ff & 0x0C)              /* compression, encryption */
					key = -1;
				else {
					/* unsynchronisation first - the frame's flag, or the header's for every frame (ID3v2.4 3.1):
					   it covers everything behind the frame header, the group byte and the data length indicator
					   too (4.1.2) */
					if ((ff & 0x02) || (flags & 0x80))
						fl = unsync(f, fl);  /* (in place: this frame's bytes are not read again) */
					if (ff & 0x40) {        /* grouping identity */
						f++;
						fl--;
					}
					if (ff & 0x01) {        /* data length indicator */
						f += 4;
						fl -= 4;
					}
				}
			}
			if (key >= ID3_YEAR && fl > 0)
				have[key - ID3_YEAR] = id3_digits4(dt[key - ID3_YEAR], f, fl);
			else if (key >= 0 && fl > 0)
				id3_text(d, key, f, fl, prio);
		}
		pos += fs;
	}
done:
	dmx_free(body);
	/* the date as ffmpeg's merge_date makes it: "YYYY", "YYYY-MM-DD" with TDAT, "YYYY-MM-DD hh:mm" with TIME too */
	if (have[0]) {
		uint8_t t[16];
		int k = 4;

		memcpy(t, dt[0], 4);
		if (have[1]) {
			t[k++] = '-';
			memcpy(t + k, dt[1] + 2, 2);
			t[k + 2] = '-';
			memcpy(t + k + 3, dt[1], 2);
			k += 5;
			if (have[2]) {
				t[k++] = ' ';
				memcpy(t + k, dt[2], 2);
				t[k + 2] = ':';
				memcpy(t + k + 3, dt[2] + 2, 2);
				k += 5;
			}
		}
		dmx_tag_set(d, DMX_TAG_DATE, t, k, DMX_TXT_LATIN1, prio);
	}
}

/* ---- ID3v1 ----------------------------------------------------------------------------------------------------- */
void dmx_id3v1_tags(mp_demux *d, const uint8_t *p, int prio)
{
	if (p[0] != 'T' || p[1] != 'A' || p[2] != 'G')
		return;
	dmx_tag_set(d, DMX_TAG_TITLE, p + 3, 30, DMX_TXT_LATIN1, prio);
	dmx_tag_set(d, DMX_TAG_ARTIST, p + 33, 30, DMX_TXT_LATIN1, prio);
	dmx_tag_set(d, DMX_TAG_ALBUM, p + 63, 30, DMX_TXT_LATIN1, prio);
	dmx_tag_set(d, DMX_TAG_DATE, p + 93, 4, DMX_TXT_LATIN1, prio);
	if (p[125] == 0 && p[126] != 0) {           /* ID3v1.1: the comment's last byte is the track */
		uint8_t t[4];
		int n = 0, v = p[126];

		if (v >= 100)
			t[n++] = (uint8_t)('0' + v / 100);
		if (v >= 10)
			t[n++] = (uint8_t)('0' + v / 10 % 10);
		t[n++] = (uint8_t)('0' + v % 10);
		dmx_tag_set(d, DMX_TAG_TRACK, t, n, DMX_TXT_LATIN1, prio);
	}
}

/* ---- tags behind a stream -------------------------------------------------------------------------------------- */
int64_t dmx_end_tags(mp_demux *d, int64_t first, int64_t end, int prio)
{
	dmx_io *io = &d->io;
	const uint8_t *p;
	int got, v1 = 0;

	for (int round = 0; round < 8; round++) {
		const int64_t room = end - first;
		int64_t n = 0;

		/* ID3v1 (the last 128 bytes: "TAG"), an Enhanced TAG ("TAG+", 227 bytes) right in front of it */
		if (room >= 128) {
			dmx_seek(io, end - 128);
			p = dmx_peek(io, 128, &got);
			if (got == 128 && p[0] == 'T' && p[1] == 'A' && p[2] == 'G') {
				if (!v1++)
					dmx_id3v1_tags(d, p, prio);
				n = 128;
				if (room >= 128 + 227) {
					dmx_seek(io, end - 128 - 227);
					p = dmx_peek(io, 4, &got);
					if (got == 4 && p[0] == 'T' && p[1] == 'A' && p[2] == 'G' && p[3] == '+')
						n += 227;
				}
			}
		}
		/* APEv2 / v1: the footer (32 bytes, "APETAGEX"; its flag 29 clear) gives the tag's size with the footer, flag 31
		   says a header of 32 bytes is in front */
		if (!n && room >= 32) {
			dmx_seek(io, end - 32);
			p = dmx_peek(io, 32, &got);
			if (got == 32 && !memcmp(p, "APETAGEX", 8) && !(rl32(p + 20) & 0x20000000u)) {
				const int64_t size = (int64_t)rl32(p + 12) + ((rl32(p + 20) & 0x80000000u) ? 32 : 0);

				if (size >= 32 && size <= room)
					n = size;
			}
		}
		/* Lyrics3 v2: "LYRICSBEGIN" ... a 6-digit size of all that, "LYRICS200" */
		if (!n && room >= 15 + 11) {
			dmx_seek(io, end - 15);
			p = dmx_peek(io, 15, &got);
			if (got == 15 && !memcmp(p + 6, "LYRICS200", 9)) {
				int64_t size = 0;
				int k;

				for (k = 0; k < 6 && p[k] >= '0' && p[k] <= '9'; k++)
					size = size * 10 + (p[k] - '0');
				if (k == 6 && size >= 11 && size + 15 <= room) {
					dmx_seek(io, end - 15 - size);
					p = dmx_peek(io, 11, &got);
					if (got == 11 && !memcmp(p, "LYRICSBEGIN", 11))
						n = size + 15;
				}
			}
		}
		/* an ID3v2.4 tag appended with its footer ("3DI", the header's fields) */
		if (!n && room >= 20) {
			dmx_seek(io, end - 10);
			p = dmx_peek(io, 10, &got);
			if (got == 10 && p[0] == '3' && p[1] == 'D' && p[2] == 'I' && p[3] == 4 && !((p[6] | p[7] | p[8] | p[9]) & 0x80)) {
				const int64_t size = (int64_t)syncsafe(p + 6) + 20;

				if (size <= room) {
					dmx_seek(io, end - size);
					p = dmx_peek(io, 3, &got);
					if (got == 3 && p[0] == 'I' && p[1] == 'D' && p[2] == '3')
						n = size;
				}
			}
		}
		if (!n)
			break;
		end -= n;
	}
	return end;
}
