/* lib_ps3.c - leaf 2.1, gate G3: the PS3 test program (mp_main) of the media library (src/library), run in RPCS3 by
   tests/library/rpcs3_library.sh on RPCS3's virtual dev_hdd0 (lv2's file system: its listings, stat, mkdir and
   rename), built by player/ps3/Makefile from the platform (src/plat/ps3: main.c, plat_ps3.c), the containers
   (src/demux), the library and this file - no renderer, no sound (the stand-ins below).

   The script takes away the library's root (/dev_hdd0/TEE_mediaplayer) and library.seen before the boot and puts the
   media this program copies into <mp_data_dir()>/libsrc. Then, at the library's own pace (a look every
   MP_LIB_SCAN_MS), the program
     1. starts the library: the root and video/, audio/, bilder/ made, the first look done, library.seen written for
        the first start (FOLDERS, SEEN);
     2. copies media into the library while it runs, the larger ones in pieces as an FTP upload does (one piece a
        look: listed, not probed while the file grows - GROWING); each listed by the first look after its last piece
        and probed - as mp_demux_probe says, byte for byte - after the second (PROBED; a picture: LISTED and probed
        by the picture module's look at its header - mp_image_info_why: its size, format and whether the viewer shows
        it, since leaf 2.7); a text file left out (LEFTOUT); natural order, folders first (ORDER, FOLDER); the news
        and the counts (NEWS);
     3. opens one: no longer new, its folder still new for the other file in it, the path in library.seen (OPENED);
     4. holds the library: no look and no probe while held, a file copied meanwhile listed and probed within two looks
        of the release (HOLD);
     5. appends to a file: probed again (CHANGED);
     6. leaves the tree as it is: one listing a folder, nothing compared again, the looks' pace (QUIET);
     7. stops it: the thread joined, nothing held (STOP); nothing in the root but the copied files and the folders
        (TREE);
     8. starts it again with a file copied while it was stopped: the opened file not new, the others new (RESTART);
        opens another one, stops it again (OPENED, STOP).
   Every check that fails logs "LIBPS3 FAULT <what>"; the end: "LIBPS3 DONE checks=<n> failed=<n>" (mp_main returns 0
   only when none failed). The script checks the lines again, and library.seen and the tree from the Mac's side. */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <ppu-types.h>
#include <lv2/sysfs.h>
#include <sys/file.h>

#include "lib_int.h"
#include "mp_audio.h"
#include "mp_image_more.h"
#include "mp_library.h"
#include "mp_plat.h"
#include "mp_render.h"
#include "plat_ps3.h"

/* ---- no renderer, no sound: what main.c calls ----------------------------------------------------------------------- */
int mp_render_init(void)
{
	return 0;
}

void mp_render_shutdown(void)
{
}

void mp_render_display_size(int *w, int *h)
{
	if (w)
		*w = 1920;
	if (h)
		*h = 1080;
}

double mp_r_refresh_hz(void)
{
	return 60000.0 / 1001.0;
}

int mp_audio_init(void)
{
	return 0;
}

void mp_audio_shutdown(void)
{
}

/* ---- checks and waits ---------------------------------------------------------------------------------------------- */
#define WAIT_US      (20 * 1000000LL)    /* the longest one wait for the library */
#define POLL_US      10000
#define SEEN_HEADER  "# TEE Media Player PS3 library.seen"
#define MODE_FMT     0170000
#define MODE_DIR     0040000

static int checks, faults, broken;       /* broken: a wait timed out - the rest is left out */

static int check(int ok, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static int check(int ok, const char *fmt, ...)
{
	char msg[480];
	va_list ap;

	checks++;
	if (ok)
		return 1;
	va_start(ap, fmt);
	vsnprintf(msg, sizeof(msg), fmt, ap);
	va_end(ap);
	faults++;
	mp_log("LIBPS3 FAULT %s", msg);
	return 0;
}

static lib_test_info ti(void)
{
	lib_test_info t;

	lib_test_get(&t);
	return t;
}

/* a wait's turn, as the app's UI thread takes it: the system's callbacks (the exit request), the platform's watch */
static void tick(int64_t us)
{
	mp_plat_poll();
	mp_watch("the library test");
	mp_sleep_us(us);
}

static int timed_out(int64_t end, const char *what)
{
	if (mp_time_us() <= end && !mp_quit_requested())
		return 0;
	check(0, "%s: %s", what, mp_quit_requested() ? "the app was asked to end" : "not within 20 s");
	broken = 1;
	return 1;
}

/* until looks_started >= n */
static int wait_started(uint32_t n, const char *what)
{
	const int64_t end = mp_time_us() + WAIT_US;

	while (ti().looks_started < n)
		if (timed_out(end, what))
			return 0;
		else
			tick(POLL_US);
	return 1;
}

/* until a look has ended (its probes too): the thread then waits for the next one, so what is written now is first
   seen by the next look */
static int wait_gap(const char *what)
{
	const uint32_t d = ti().looks_done;
	const int64_t end = mp_time_us() + WAIT_US;

	while (ti().looks_done == d)
		if (timed_out(end, what))
			return 0;
		else
			tick(2000);
	return 1;
}

/* until the first look is done (every kind's scanning 0) */
static int wait_first(const char *what)
{
	const int64_t end = mp_time_us() + WAIT_US;

	for (;;) {
		mp_lib_stats s;
		int k, busy = 0;

		for (k = 0; k < MP_LIB_KINDS; k++) {
			mp_library_stats(k, &s);
			busy |= s.scanning;
		}
		if (!busy)
			return 1;
		if (timed_out(end, what))
			return 0;
		tick(POLL_US);
	}
}

/* ---- the library's files and this program's ------------------------------------------------------------------------ */
static char root[128], src_dir[300], seen_file[300];
static mp_lib_item items[16], it;        /* (about 1.7 KB each) */
static char seen_buf[8192];

static void lpath(char *out, size_t n, const char *rel)
{
	snprintf(out, n, "%s/%s", root, rel);
}

static int is_dir(const char *path)
{
	sysFSStat st;

	return sysLv2FsStat(path, &st) == 0 && (st.st_mode & MODE_FMT) == MODE_DIR;
}

static int found(const char *rel, mp_lib_item *out)
{
	char p[600];

	lpath(p, sizeof(p), rel);
	return mp_library_find(p, out);
}

static int new_files(int kind)
{
	mp_lib_stats s;

	mp_library_stats(kind, &s);
	return s.new_files;
}

/* library.seen: its size (< 0 absent) - its text in seen_buf */
static int64_t seen_load(void)
{
	const int64_t n = mp_load_file(seen_file, seen_buf, (int64_t)sizeof(seen_buf) - 1);

	seen_buf[n > 0 ? n : 0] = 0;
	return n;
}

static int seen_lines(void)              /* the paths after the header */
{
	const char *p = seen_buf;
	int n = 0;

	while ((p = strchr(p, '\n')) && p[1]) {
		p++;
		if (*p != '#')
			n++;
	}
	return n;
}

static int seen_has(const char *key)
{
	char line[400];

	snprintf(line, sizeof(line), "\n%s\n", key);
	return strstr(seen_buf, line) != NULL;
}

/* until library.seen holds key: the milliseconds, or -1 */
static int64_t wait_seen(const char *key)
{
	const int64_t t0 = mp_time_us(), end = t0 + WAIT_US;

	for (;;) {
		if (seen_load() > 0 && seen_has(key))
			return (mp_time_us() - t0) / 1000;
		if (mp_time_us() > end || mp_quit_requested())
			return -1;
		tick(50000);
	}
}

static uint8_t *load_src(const char *name, int64_t *size)
{
	char p[400];
	mp_file *f;
	uint8_t *buf = NULL;
	int64_t n, got = 0;

	snprintf(p, sizeof(p), "%s/%s", src_dir, name);
	if (!(f = mp_fopen(p)))
		return NULL;
	n = mp_fsize(f);
	if (n > 0 && n < (64 << 20) && (buf = malloc((size_t)n)))
		while (got < n) {
			const int64_t r = mp_fread(f, buf + got, n - got);

			if (r <= 0)
				break;
			got += r;
		}
	mp_fclose(f);
	if (!buf || got != n) {
		free(buf);
		return NULL;
	}
	*size = n;
	return buf;
}

static s32 wopen(const char *rel, int append)
{
	char p[600];
	s32 fd = -1;
	u64 pos = 0;

	lpath(p, sizeof(p), rel);
	if (sysLv2FsOpen(p, SYS_O_WRONLY | SYS_O_CREAT | (append ? 0 : SYS_O_TRUNC), &fd, 0666, NULL, 0) != 0)
		return -1;
	if (append && sysLv2FsLSeek64(fd, 0, 2, &pos) != 0) {   /* (2: from the end) */
		sysLv2FsClose(fd);
		return -1;
	}
	return fd;
}

static int wput(s32 fd, const void *p, int64_t n)
{
	u64 w = 0;

	return sysLv2FsWrite(fd, p, (u64)n, &w) == 0 && w == (u64)n && sysLv2FsFsync(fd) == 0 ? 0 : -1;
}

/* what this program put into the library (folders: size -1) - nothing else may be in the root */
#define TREE_MAX 24
static struct {
	char rel[128];
	int64_t size;
	int seen;
} tree[TREE_MAX];
static int ntree;

static void tree_add(const char *rel, int64_t size)
{
	int i;

	for (i = 0; i < ntree; i++)
		if (!strcmp(tree[i].rel, rel)) {
			tree[i].size = size;
			return;
		}
	if (ntree < TREE_MAX) {
		snprintf(tree[ntree].rel, sizeof(tree[ntree].rel), "%s", rel);
		tree[ntree++].size = size;
	}
}

/* a whole file in one piece (not waiting for a look) */
static int put_whole(const char *src, const char *rel, int64_t *size)
{
	uint8_t *data;
	s32 fd;
	int ok;

	if (!(data = load_src(src, size)))
		return check(0, "no source %s/%s", src_dir, src) - 1;
	fd = wopen(rel, 0);
	ok = fd >= 0 && wput(fd, data, *size) == 0;
	if (fd >= 0)
		sysLv2FsClose(fd);
	free(data);
	if (!check(ok, "writing %s/%s", root, rel))
		return -1;
	tree_add(rel, *size);
	return 0;
}

/* ---- 1. the start ------------------------------------------------------------------------------------------------ */
static void step_start(void)
{
	mp_lib_stats s[MP_LIB_KINDS];
	char p[600];
	const int before = is_dir(root);
	const int64_t seen_before = seen_load(), t0 = mp_time_us();
	int64_t first_ms, n;
	int made[MP_LIB_KINDS], k, rc, news[MP_LIB_KINDS];

	check(!before, "%s was there before the start (the script takes it away)", root);
	check(seen_before == -1, "%s was there before the start (the script takes it away)", seen_file);
	rc = mp_library_start();
	if (!check(rc == 0, "mp_library_start returned %d", rc) || !wait_first("the first look")) {
		broken = 1;
		return;
	}
	first_ms = (mp_time_us() - t0) / 1000;
	for (k = 0; k < MP_LIB_KINDS; k++) {
		made[k] = is_dir(mp_library_folder(k));
		mp_library_stats(k, &s[k]);
	}
	mp_log("LIBPS3 FOLDERS before=%d root=%d video=%d audio=%d bilder=%d first_look_ms=%lld files=%d,%d,%d", before,
	       is_dir(root), made[0], made[1], made[2], (long long)first_ms, s[0].files, s[1].files, s[2].files);
	check(is_dir(root) && made[0] && made[1] && made[2], "the folders were not made");
	lpath(p, sizeof(p), "video");
	check(!strcmp(mp_library_folder(MP_LIB_VIDEO), p), "mp_library_folder(video) %s", mp_library_folder(MP_LIB_VIDEO));
	check(!s[0].files && !s[1].files && !s[2].files, "files in an empty library");
	tree_add("video", -1);
	tree_add("audio", -1);
	tree_add("bilder", -1);
	/* the first start's seen file: written once the first look is done, the header and no path */
	{
		const int64_t end = mp_time_us() + WAIT_US;

		while ((n = seen_load()) <= 0 && mp_time_us() < end)
			tick(50000);
	}
	mp_log("LIBPS3 SEEN first_start=1 written=%d header=%d paths=%d", n > 0,
	       n > 0 && !strncmp(seen_buf, SEEN_HEADER "\n", strlen(SEEN_HEADER) + 1), n > 0 ? seen_lines() : -1);
	check(n > 0 && !strncmp(seen_buf, SEEN_HEADER "\n", strlen(SEEN_HEADER) + 1) && seen_lines() == 0,
	      "library.seen after the first start: %lld bytes", (long long)n);
	mp_library_take_news(news);
	check(!news[0] && !news[1] && !news[2], "news after the first look: %d %d %d", news[0], news[1], news[2]);
}

/* ---- 2. media copied in while it runs -------------------------------------------------------------------------------- */
typedef struct {
	const char *src, *rel;
	int pieces;
	int picture;                          /* probed by the picture module's look (mp_image_info_why, leaf 2.7) */
	int playable;                         /* what the probe must say */
} copy_t;

static const copy_t copies[] = {
	{ "vp9.webm", "video/Serie/Folge 10.webm", 4, 0, 1 },   /* VP9 + Opus */
	{ "hevc.mkv", "video/Serie/Folge 2.mkv", 3, 0, 1 },     /* HEVC + AAC */
	{ "h264.mp4", "video/Clip.mp4", 2, 0, 0 },              /* H.264: listed and probed, not playable */
	{ "snd.webm", "audio/Musik.webm", 1, 0, 1 },            /* a sound container in audio/: music */
	{ "song.opus", "audio/Lied.opus", 1, 0, 1 },            /* Ogg Opus */
	{ "bild.png", "bilder/Bild.png", 1, 1, 1 },             /* a picture: shown */
};

static void copy_in(const copy_t *c)
{
	mp_lib_item cur;
	mp_probe_info direct;
	char p[600];
	uint8_t *data;
	int64_t size = 0, done = 0, piece, n;
	uint32_t s0, g0;
	int i, listed_after = -1, probed_after = -1, same, rc;
	s32 fd;

	if (!(data = load_src(c->src, &size))) {
		check(0, "no source %s/%s", src_dir, c->src);
		broken = 1;
		return;
	}
	piece = (size + c->pieces - 1) / c->pieces;
	g0 = mp_library_generation();
	lpath(p, sizeof(p), c->rel);
	if (!wait_gap("a gap between two looks")) {
		free(data);
		return;
	}
	if ((fd = wopen(c->rel, 0)) < 0) {
		check(0, "%s cannot be made", p);
		free(data);
		broken = 1;
		return;
	}
	for (i = 0; i < c->pieces; i++) {
		n = size - done < piece ? size - done : piece;
		if (i > 0) {
			int listed;

			/* the look after the piece before: the file is there, not probed while it grows */
			if (!wait_gap("the look after a piece"))
				break;
			memset(&cur, 0, sizeof(cur));
			listed = found(c->rel, &cur);
			mp_log("LIBPS3 GROWING %s piece=%d/%d size=%lld listed=%d probed=%d listed_size=%lld", c->rel, i,
			       c->pieces, (long long)done, listed, cur.probed, (long long)cur.size);
			check(listed && !cur.probed && cur.size == done, "%s while it grows: listed %d, probed %d, %lld bytes "
			      "of %lld", c->rel, listed, cur.probed, (long long)cur.size, (long long)done);
		}
		if (wput(fd, data + done, n) != 0) {
			check(0, "writing %s", p);
			broken = 1;
			break;
		}
		done += n;
	}
	sysLv2FsClose(fd);
	free(data);
	if (broken)
		return;
	tree_add(c->rel, size);
	/* listed by the first look after the last piece, probed after the second */
	s0 = ti().looks_started;
	{
		const int64_t end = mp_time_us() + WAIT_US;

		for (;;) {
			const uint32_t now = ti().looks_started;
			const int listed = found(c->rel, &cur) && cur.size == size;

			if (listed && listed_after < 0)
				listed_after = (int)(now - s0);
			if (listed && cur.probed) {
				probed_after = (int)(now - s0);
				break;
			}
			if (c->picture && listed_after >= 0 && now >= s0 + 3)
				break;
			if (timed_out(end, c->rel))
				return;
			tick(POLL_US);
		}
	}
	check(mp_library_generation() != g0, "%s: the generation did not change", c->rel);
	if (c->picture) {
		/* (since leaf 2.7 the library looks at a picture's header as at a medium's: listed by the first look after its
		   last piece, probed after the second - its size and format as mp_image_info_why says them) */
		char fmt[16];
		int w = 0, h = 0, prc;

		fmt[0] = 0;
		prc = mp_image_info_why(p, &w, &h, fmt, (int)sizeof(fmt), NULL, 0);
		mp_log("LIBPS3 LISTED %s after=%d probed_after=%d size=%lld new=%d probed=%d playable=%d %dx%d %s (direct: "
		       "rc %d, %dx%d %s)", c->rel, listed_after, probed_after, (long long)cur.size, cur.is_new, cur.probed,
		       cur.playable, cur.width, cur.height, cur.info.format, prc, w, h, fmt);
		check(listed_after >= 0 && listed_after <= 1 && probed_after >= 0 && probed_after <= 2 && cur.is_new &&
		      cur.probed && !cur.is_dir, "%s: listed after %d looks, probed after %d, new %d, probed %d", c->rel,
		      listed_after, probed_after, cur.is_new, cur.probed);
		check(cur.width == w && cur.height == h && w > 0 && h > 0 && !strcmp(cur.info.format, fmt) &&
		      cur.playable == (prc == 0) && cur.playable == c->playable, "%s: %dx%d %s playable %d, the module's "
		      "look %dx%d %s rc %d", c->rel, cur.width, cur.height, cur.info.format, cur.playable, w, h, fmt, prc);
		return;
	}
	memset(&direct, 0, sizeof(direct));
	rc = mp_demux_probe(p, &direct);
	same = !memcmp(&direct, &cur.info, sizeof(direct));
	mp_log("LIBPS3 PROBED %s after=%d listed_after=%d size=%lld new=%d playable=%d same=%d rc=%d format=%s video=%s "
	       "audio=%s %dx%d dur_ms=%lld reason=%s", c->rel, probed_after, listed_after, (long long)cur.size, cur.is_new,
	       cur.playable, same, rc, cur.info.format[0] ? cur.info.format : "-", cur.info.vcodec[0] ? cur.info.vcodec : "-",
	       cur.info.acodec[0] ? cur.info.acodec : "-", cur.info.width, cur.info.height,
	       (long long)(cur.info.duration_us / 1000), cur.info.reason[0] ? cur.info.reason : "-");
	check(probed_after >= 0 && probed_after <= 2, "%s: probed after %d looks", c->rel, probed_after);
	check(cur.is_new && !cur.is_dir && cur.size == size, "%s: new %d, %lld bytes", c->rel, cur.is_new,
	      (long long)cur.size);
	check(same, "%s: the library's probe is not mp_demux_probe's (rc %d)", c->rel, rc);
	check(cur.info.format[0] && cur.playable == c->playable && cur.playable == cur.info.playable &&
	      (cur.playable || cur.info.reason[0]), "%s: format \"%s\", playable %d (want %d), reason \"%s\"", c->rel,
	      cur.info.format, cur.playable, c->playable, cur.info.reason);
}

static void step_copy(void)
{
	mp_lib_stats s[MP_LIB_KINDS];
	char p[600];
	uint32_t s0;
	s32 fd;
	unsigned i;
	int n, k, news[MP_LIB_KINDS];

	lpath(p, sizeof(p), "video/Serie");
	check(mp_mkdir(p) == 0, "%s cannot be made", p);
	tree_add("video/Serie", -1);
	for (i = 0; i < sizeof(copies) / sizeof(copies[0]) && !broken; i++)
		copy_in(&copies[i]);
	if (broken)
		return;

	/* a file of no kind: left out */
	if (wait_gap("a gap between two looks") && (fd = wopen("video/liesmich.txt", 0)) >= 0) {
		static const char text[] = "TEE Media Player PS3 - not a medium\n";

		check(wput(fd, text, (int64_t)sizeof(text) - 1) == 0, "writing video/liesmich.txt");
		sysLv2FsClose(fd);
		tree_add("video/liesmich.txt", (int64_t)sizeof(text) - 1);
		s0 = ti().looks_started;
		if (wait_started(s0 + 3, "two looks after liesmich.txt")) {
			const int listed = found("video/liesmich.txt", &it);

			mp_log("LIBPS3 LEFTOUT video/liesmich.txt listed=%d", listed);
			check(!listed, "video/liesmich.txt is listed");
		}
	}
	/* natural order, folders first */
	n = mp_library_list(MP_LIB_VIDEO, "Serie", items, 16);
	mp_log("LIBPS3 ORDER video/Serie: %d items: %s, %s", n, n > 0 ? items[0].name : "-", n > 1 ? items[1].name : "-");
	check(n == 2 && !strcmp(items[0].name, "Folge 2.mkv") && !strcmp(items[1].name, "Folge 10.webm") &&
	      !strcmp(items[0].rel, "Serie/Folge 2.mkv") && items[0].depth == 1, "the order in video/Serie");
	n = mp_library_list(MP_LIB_VIDEO, "", items, 16);
	mp_log("LIBPS3 FOLDER video: %d items: %s%s, %s; Serie files=%d bytes=%lld new=%d", n, n > 0 ? items[0].name : "-",
	       n > 0 && items[0].is_dir ? "/" : "", n > 1 ? items[1].name : "-", n > 0 ? items[0].files : -1,
	       (long long)(n > 0 ? items[0].size : -1), n > 0 ? items[0].is_new : -1);
	check(n == 2 && items[0].is_dir && !strcmp(items[0].name, "Serie") && items[0].files == 2 && items[0].is_new &&
	      !strcmp(items[1].name, "Clip.mp4") && !items[1].is_dir, "the list of video/");
	n = mp_library_list(MP_LIB_AUDIO, "", items, 16);
	mp_log("LIBPS3 ORDER audio: %d items: %s, %s", n, n > 0 ? items[0].name : "-", n > 1 ? items[1].name : "-");
	check(n == 2 && !strcmp(items[0].name, "Lied.opus") && !strcmp(items[1].name, "Musik.webm"), "the list of audio/");
	n = mp_library_recent(MP_LIB_VIDEO, items, 16);
	check(n == 3, "recent video: %d, want 3", n);
	mp_library_take_news(news);
	for (k = 0; k < MP_LIB_KINDS; k++)
		mp_library_stats(k, &s[k]);
	mp_log("LIBPS3 NEWS video=%d audio=%d pictures=%d; files %d,%d,%d new %d,%d,%d folders %d,%d,%d", news[0], news[1],
	       news[2], s[0].files, s[1].files, s[2].files, s[0].new_files, s[1].new_files, s[2].new_files, s[0].folders,
	       s[1].folders, s[2].folders);
	check(news[0] == 3 && news[1] == 2 && news[2] == 1, "news %d %d %d, want 3 2 1", news[0], news[1], news[2]);
	check(s[0].files == 3 && s[1].files == 2 && s[2].files == 1 && s[0].new_files == 3 && s[1].new_files == 2 &&
	      s[2].new_files == 1 && s[0].folders == 1 && !s[1].folders && !s[0].truncated && !s[0].scanning,
	      "the counts");
}

/* ---- 3. opened ----------------------------------------------------------------------------------------------------- */
static void step_opened(void)
{
	char p[600];
	int before, after, folder_new, n;
	int64_t ms;

	lpath(p, sizeof(p), "video/Serie/Folge 2.mkv");
	before = found("video/Serie/Folge 2.mkv", &it) ? it.is_new : -1;
	mp_library_opened(p);
	after = found("video/Serie/Folge 2.mkv", &it) ? it.is_new : -1;
	n = mp_library_list(MP_LIB_VIDEO, "", items, 16);
	folder_new = n > 0 && items[0].is_dir ? items[0].is_new : -1;
	ms = wait_seen("video/Serie/Folge 2.mkv");
	mp_log("LIBPS3 OPENED video/Serie/Folge 2.mkv new_before=%d new_after=%d folder_new=%d video_new=%d seen_line=%d "
	       "seen_ms=%lld", before, after, folder_new, new_files(MP_LIB_VIDEO), ms >= 0, (long long)ms);
	check(before == 1 && after == 0 && folder_new == 1 && new_files(MP_LIB_VIDEO) == 2 && ms >= 0,
	      "opened: new %d -> %d, folder new %d, video new %d, in library.seen after %lld ms", before, after, folder_new,
	      new_files(MP_LIB_VIDEO), (long long)ms);
}

/* ---- 4. hold ------------------------------------------------------------------------------------------------------- */
static void step_hold(void)
{
	lib_test_info a, b;
	int64_t size = 0;
	const int64_t end = mp_time_us() + WAIT_US;
	uint32_t s0;
	int listed, probed_after = -1;

	mp_library_hold(1);
	while (!ti().held)
		if (timed_out(end, "the thread held"))
			return;
		else
			tick(POLL_US);
	a = ti();
	if (put_whole("vp9.webm", "video/Waehrend.webm", &size) != 0)
		return;
	{
		const int64_t until = mp_time_us() + 2 * MP_LIB_SCAN_MS * 1000LL + 500000;

		while (mp_time_us() < until)
			tick(POLL_US);
	}
	b = ti();
	listed = found("video/Waehrend.webm", &it);
	mp_library_hold(0);
	s0 = ti().looks_started;
	{
		const int64_t end2 = mp_time_us() + WAIT_US;

		for (;;) {
			const uint32_t now = ti().looks_started;

			if (found("video/Waehrend.webm", &it) && it.probed && it.size == size) {
				probed_after = (int)(now - s0);
				break;
			}
			if (timed_out(end2, "video/Waehrend.webm after the hold"))
				return;
			tick(POLL_US);
		}
	}
	mp_log("LIBPS3 HOLD held=%d looks_during=%u probes_during=%u listed_during=%d after=%d probed=%d new=%d", a.held,
	       b.looks_started - a.looks_started, b.probes - a.probes, listed, probed_after, it.probed, it.is_new);
	check(a.held && b.looks_started == a.looks_started && b.probes == a.probes && !listed, "while held: %u looks, %u "
	      "probes, listed %d", b.looks_started - a.looks_started, b.probes - a.probes, listed);
	check(probed_after >= 0 && probed_after <= 2 && it.is_new, "after the hold: probed after %d looks", probed_after);
}

/* ---- 5. a file changed ------------------------------------------------------------------------------------------------ */
static void step_changed(void)
{
	static uint8_t tail[4096];
	int64_t was;
	uint32_t s0, p0;
	int after = -1;
	s32 fd;

	if (!found("video/Clip.mp4", &it) || !it.probed) {
		check(0, "video/Clip.mp4 is not there to be changed");
		return;
	}
	was = it.size;
	if (!wait_gap("a gap between two looks"))
		return;
	if ((fd = wopen("video/Clip.mp4", 1)) < 0) {
		check(0, "video/Clip.mp4 cannot be opened to append");
		return;
	}
	check(wput(fd, tail, (int64_t)sizeof(tail)) == 0, "appending to video/Clip.mp4");
	sysLv2FsClose(fd);
	tree_add("video/Clip.mp4", was + (int64_t)sizeof(tail));
	s0 = ti().looks_started;
	p0 = ti().probes;
	{
		const int64_t end = mp_time_us() + WAIT_US;

		for (;;) {
			const lib_test_info t = ti();

			if (found("video/Clip.mp4", &it) && it.size == was + (int64_t)sizeof(tail) && it.probed && t.probes > p0) {
				after = (int)(t.looks_started - s0);
				break;
			}
			if (timed_out(end, "video/Clip.mp4 probed again"))
				return;
			tick(POLL_US);
		}
	}
	mp_log("LIBPS3 CHANGED video/Clip.mp4 size=%lld reprobed=1 after=%d", (long long)it.size, after);
	check(after >= 0 && after <= 2, "video/Clip.mp4 probed again after %d looks", after);
}

/* ---- 6. an unchanged tree --------------------------------------------------------------------------------------------- */
static void step_quiet(void)
{
	int64_t at[4];
	lib_test_info t;
	uint32_t s;
	int i, ok = 1;
	const int64_t end = mp_time_us() + WAIT_US;

	if (!wait_gap("a gap between two looks"))
		return;
	s = ti().looks_started;
	for (i = 0; i < 4; i++) {
		while (ti().looks_started < s + 1 + (uint32_t)i)
			if (timed_out(end, "four looks of an unchanged tree"))
				return;
			else
				tick(2000);
		at[i] = mp_time_us();
	}
	if (!wait_gap("the last look"))
		return;
	t = ti();
	mp_log("LIBPS3 QUIET listings=%u changed=%u folders=4 look_ms=%.2f max_ms=%.2f apart_ms=%lld,%lld,%lld",
	       t.listings_last, t.changed_last, (double)t.look_us_last / 1000.0, (double)t.look_us_max / 1000.0,
	       (long long)((at[1] - at[0]) / 1000), (long long)((at[2] - at[1]) / 1000), (long long)((at[3] - at[2]) / 1000));
	for (i = 1; i < 4; i++)
		ok &= at[i] - at[i - 1] >= (MP_LIB_SCAN_MS - 100) * 1000LL && at[i] - at[i - 1] <= 2 * MP_LIB_SCAN_MS * 1000LL;
	check(t.listings_last == 4 && t.changed_last == 0, "an unchanged look: %u listings, %u folders compared again",
	      t.listings_last, t.changed_last);
	check(ok, "the looks are not MP_LIB_SCAN_MS apart");
}

/* ---- 7. stop and the tree ---------------------------------------------------------------------------------------------- */
static void step_stop(const char *word)
{
	mp_lib_stats s;
	lib_test_info t;
	const int64_t t0 = mp_time_us();
	int64_t ms;
	int list_after, find_after;

	mp_library_stop();
	ms = (mp_time_us() - t0) / 1000;
	t = ti();
	list_after = mp_library_list(MP_LIB_VIDEO, "", items, 16);
	find_after = found("video/Clip.mp4", &it);
	mp_library_stats(MP_LIB_VIDEO, &s);
	mp_log("LIBPS3 %s ms=%lld nodes=%d live=%lld list_after=%d find_after=%d files_after=%d", word, (long long)ms,
	       t.nodes, (long long)t.live, list_after, find_after, s.files);
	check(ms < 3000 && t.nodes == 0 && t.live == 0 && list_after == 0 && !find_after && s.files == 0,
	      "%s: %lld ms, %d items and %lld allocations held, %d listed", word, (long long)ms, t.nodes, (long long)t.live,
	      list_after);
}

static mp_dirent des[4][32];

static void walk(const char *rel, int depth, int *entries, int *foreign)
{
	char p[600], r[300];
	int n, i, j;

	if (depth >= 4)
		return;
	if (rel[0])
		lpath(p, sizeof(p), rel);
	else
		snprintf(p, sizeof(p), "%s", root);
	n = mp_listdir(p, des[depth], 32);
	for (i = 0; i < n; i++) {
		const mp_dirent *d = &des[depth][i];

		snprintf(r, sizeof(r), "%s%s%s", rel, rel[0] ? "/" : "", d->name);
		(*entries)++;
		for (j = 0; j < ntree; j++)
			if (!strcmp(tree[j].rel, r))
				break;
		if (j == ntree || (tree[j].size < 0) != (d->is_dir != 0) || (!d->is_dir && tree[j].size != d->size)) {
			(*foreign)++;
			mp_log("LIBPS3 TREE not this program's: %s%s (%lld bytes)", r, d->is_dir ? "/" : "", (long long)d->size);
		} else
			tree[j].seen = 1;
		if (d->is_dir)
			walk(r, depth + 1, entries, foreign);
	}
}

static void step_tree(void)
{
	int entries = 0, foreign = 0, missing = 0, i;

	for (i = 0; i < ntree; i++)
		tree[i].seen = 0;
	walk("", 0, &entries, &foreign);
	for (i = 0; i < ntree; i++)
		if (!tree[i].seen) {
			missing++;
			mp_log("LIBPS3 TREE missing: %s", tree[i].rel);
		}
	mp_log("LIBPS3 TREE entries=%d expected=%d foreign=%d missing=%d", entries, ntree, foreign, missing);
	check(!foreign && !missing && entries == ntree, "the library's root: %d entries, %d foreign, %d missing", entries,
	      foreign, missing);
}

/* ---- 8. the restart ---------------------------------------------------------------------------------------------------- */
static void step_restart(void)
{
	char p[600];
	int64_t size = 0, first_ms, ms;
	const int64_t t0 = mp_time_us();
	int opened_new, other_new, later_new, music_new, rc;

	if (put_whole("vp9.webm", "video/Spaeter.webm", &size) != 0)
		return;
	rc = mp_library_start();
	if (!check(rc == 0, "mp_library_start again returned %d", rc) || !wait_first("the first look of the restart"))
		return;
	first_ms = (mp_time_us() - t0) / 1000;
	opened_new = found("video/Serie/Folge 2.mkv", &it) ? it.is_new : -1;
	other_new = found("video/Serie/Folge 10.webm", &it) ? it.is_new : -1;
	later_new = found("video/Spaeter.webm", &it) ? it.is_new : -1;
	music_new = found("audio/Musik.webm", &it) ? it.is_new : -1;
	mp_log("LIBPS3 RESTART first_look_ms=%lld opened_new=%d other_new=%d later_new=%d music_new=%d video_new=%d",
	       (long long)first_ms, opened_new, other_new, later_new, music_new, new_files(MP_LIB_VIDEO));
	check(opened_new == 0 && other_new == 1 && later_new == 1 && music_new == 1 && new_files(MP_LIB_VIDEO) == 4,
	      "new marks after the restart: opened %d, other %d, later %d, music %d", opened_new, other_new, later_new,
	      music_new);
	lpath(p, sizeof(p), "audio/Musik.webm");
	mp_library_opened(p);
	ms = wait_seen("audio/Musik.webm");
	mp_log("LIBPS3 OPENED audio/Musik.webm new_after=%d seen_line=%d seen_ms=%lld",
	       found("audio/Musik.webm", &it) ? it.is_new : -1, ms >= 0, (long long)ms);
	check(found("audio/Musik.webm", &it) && !it.is_new && ms >= 0 && seen_has("video/Serie/Folge 2.mkv"),
	      "audio/Musik.webm opened after the restart");
}

int mp_main(int argc, char **argv)
{
	static const char *const steps[] = { "start", "copy", "opened", "hold", "changed", "quiet" };
	unsigned i;

	(void)argc;
	(void)argv;
	snprintf(root, sizeof(root), "%s", mp_library_root());
	snprintf(seen_file, sizeof(seen_file), "%s/library.seen", mp_data_dir());
	snprintf(src_dir, sizeof(src_dir), "%s/libsrc", mp_data_dir());
	mp_watch("the library test");
	mp_log("LIBPS3 START root=%s data=%s sources=%s interval_ms=%d", root, mp_data_dir(), src_dir, MP_LIB_SCAN_MS);
	lib_test_interval(0);
	for (i = 0; i < sizeof(steps) / sizeof(steps[0]) && !broken; i++) {
		switch (i) {
		case 0: step_start(); break;
		case 1: step_copy(); break;
		case 2: step_opened(); break;
		case 3: step_hold(); break;
		case 4: step_changed(); break;
		default: step_quiet(); break;
		}
	}
	step_stop("STOP");
	step_tree();
	if (!broken) {
		step_restart();
		step_stop("STOP");
		seen_load();
		{
			char *nl;

			for (nl = seen_buf; (nl = strchr(nl, '\n')); )
				*nl = '|';
		}
		mp_log("LIBPS3 SEENFILE %s", seen_buf);
	}
	mp_log("LIBPS3 DONE checks=%d failed=%d%s", checks, faults, broken ? " (cut short)" : "");
	return faults || broken ? 1 : 0;
}
