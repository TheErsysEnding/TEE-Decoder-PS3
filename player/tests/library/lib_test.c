/* lib_test.c - leaf 2.1, gate G1: the media library (src/library) on the Mac, with the real platform (src/plat/mac:
   mp_listdir, mp_save_file, threads) and the real demuxer (src/demux: mp_demux_probe), against library trees this
   program makes and changes while the library runs, with clones of the project's test media
   (~/Library/Caches/tee-player-media) for the probes.

   lib_test DIR PHASE [notiming] - DIR (under ~/Library/Caches/tee-player-libtest, made anew) holds the run's library
   (DIR/lib/TEE_mediaplayer) and data folder (DIR/data). One phase a run: the library's root is read once a process.
     unit   mp_library_kind_of's table; the natural order (every pair of a list in its order); the probe's packed form
            (random structs back as they were); the string set; the allocation count back at 0
     make   the root missing: made with video/, audio/, bilder/ and the first start's seen file (its header only); a
            kind's folder deleted while the library runs: its items go, the folder is made again; at a restart a
            missing folder is made, the others are not touched
     first  a first start on a full tree: every list in its order (folders first, natural order, depth up to 4, other
            files and hidden names left out), sizes and file counts of the folders, the stats, recent, find, no new
            marks, every video / sound file probed as mp_demux_probe says (and as the media are); the pictures (fakes:
            not pictures) probed by the picture module and not shown, with its reason (leaf 2.7)
     live   while it runs: a file added, one added in a folder, one changed (its size; its mtime alone), one removed, a
            folder added and one removed - each seen within two looks (listed when the next look is done, probed when
            the one after is), the generation changed, take_news counting the files added (per kind, then 0); an
            unchanged file never probed again; opened: not new at once (its folders too), kept in library.seen; a
            restart: the files added still new, the opened ones not, nothing counted as news
     grow   a file growing look after look (FTP): listed at once with probed 0, never probed while it grows (the probe
            count stands), probed within two looks of its last write, as mp_demux_probe says for the whole file
     hold   held: no look, no listing, no probe (files waiting for theirs included) and a file added meanwhile not
            listed; after the release listed and probed within two looks; held from the start: no look until released
     big    3000 files in 33 folders: a look of the unchanged tree under 50 ms - the median of 9, the thread at the
            reader's priority for this phase (not with "notiming": the ThreadSanitizer build) - one listing a
            folder, no folder compared again, no probe; then more than MP_LIB_MAX
            items in a kind: truncated, MP_LIB_MAX listed (the first in natural order); room made in another folder:
            all listed, not truncated; a folder of more entries than a listing holds (8192): read in part, truncated -
            also when it grows past 8192 with every film already listed - and not truncated once it is back under
     seen   the seen file: CRLF lines, comments, a line with a NUL, no newline at the end; only the ".tmp" of a write
            cut short; one without the header (a first start: no new marks, rewritten with every file); gone paths
            dropped at the next write; its format (the header, one path a line, sorted)
     pace   the default interval: looks MP_LIB_SCAN_MS apart
     pics   (leaf 2.7) real pictures (clones of the picture module's test pictures): each probed by its header as
            mp_image_info_why says - JPEG / PNG / GIF / BMP, the size as displayed (an EXIF-turned photo upright),
            shown; one beyond the viewer's limits refused with "Bild zu groß (9000 x 9000; höchstens 8000 x 8000)"
            and its size; a cut header, a text file, an empty file refused with their reasons -, in the lists' copies
            (mp_lib_item width / height); a picture copied in while it runs listed, then probed with its size; one
            replaced by another probed again with the new size
   Every phase that makes a tree also checks at its end that the tree holds exactly what this program put there (the
   library wrote and deleted nothing in it - it only made the folders it must), and after the last mp_library_stop
   that the library holds no allocation. Prints "FAIL ..." lines and last "LIBTEST <phase> OK" or
   "LIBTEST <phase> FAILED (<n>)"; exit status 0 / 1, 2 when the test could not be set up. */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <ftw.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/clonefile.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <unistd.h>

#include "lib_int.h"
#include "mp_demux.h"
#include "mp_image_more.h"
#include "mp_library.h"
#include "mp_plat.h"
#include "plat_mac.h"

#define TEST_MS     120                  /* the looks' interval in these tests */
#define WAIT_MS     60000                /* the longest wait for a look (a slow ThreadSanitizer run included) */
#define MAXITEMS    (MP_LIB_MAX + 64)
#define SEEN_HEADER "# TEE Media Player PS3 library.seen"
#define T0          1700000000           /* the mtimes the tree's files get: T0 + n */

static char dir_run[1024], LIB[1024], DATA[1024], MEDIA[1024];
static const char *phase;
static int fails, timing = 1;
static int wait_ms = WAIT_MS;           /* (LIBTEST_WAIT_MS: shorter for the planted faults of run_check.sh) */
static mp_lib_item *items;

#define CHECK(cond, ...) \
	do { \
		if (!(cond)) { \
			fails++; \
			printf("FAIL %s:%d: ", phase, __LINE__); \
			printf(__VA_ARGS__); \
			printf("\n"); \
			fflush(stdout); \
		} \
	} while (0)

static void fatal(const char *fmt, ...) __attribute__((format(printf, 1, 2), noreturn));
static void fatal(const char *fmt, ...)
{
	va_list ap;

	printf("LIBTEST %s SETUP: ", phase ? phase : "?");
	va_start(ap, fmt);
	vprintf(fmt, ap);
	va_end(ap);
	printf("\n");
	exit(2);
}

static void pathf(char *dst, size_t n, const char *fmt, ...) __attribute__((format(printf, 3, 4)));
static void pathf(char *dst, size_t n, const char *fmt, ...)
{
	va_list ap;
	int r;

	va_start(ap, fmt);
	r = vsnprintf(dst, n, fmt, ap);
	va_end(ap);
	if (r < 0 || (size_t)r >= n)
		fatal("a path too long");
}

/* ---- the manifest: what this program put into the library (paths relative to LIB) ------------------------------- */

typedef struct {
	char *rel;
	int64_t size;
	int is_dir;
} ment;

static ment *man;
static int cman;                         /* slots (a power of two), open addressing */
static int nman;

static uint32_t mhash(const char *s)
{
	return lib_hash32(s);
}

static int man_slot(const char *rel)
{
	int i = (int)(mhash(rel) & (uint32_t)(cman - 1));

	while (man[i].rel && strcmp(man[i].rel, rel))
		i = (i + 1) & (cman - 1);
	return i;
}

static void man_put(const char *rel, int64_t size, int is_dir)
{
	int i;

	if ((nman + 1) * 2 > cman) {
		ment *old = man;
		int oc = cman, k;

		cman = cman ? cman * 2 : 1024;
		if (!(man = calloc((size_t)cman, sizeof(ment))))
			fatal("no memory");
		for (k = 0; k < oc; k++)
			if (old[k].rel)
				man[man_slot(old[k].rel)] = old[k];
		free(old);
	}
	i = man_slot(rel);
	if (!man[i].rel) {
		man[i].rel = strdup(rel);
		nman++;
	}
	man[i].size = size;
	man[i].is_dir = is_dir;
}

/* drops rel and everything under it (open addressing: rebuilt without them) */
static void man_drop(const char *rel)
{
	const size_t l = strlen(rel);
	ment *old = man;
	int oc = cman, k;

	if (!(man = calloc((size_t)cman, sizeof(ment))))
		fatal("no memory");
	nman = 0;
	for (k = 0; k < oc; k++) {
		if (!old[k].rel)
			continue;
		if (!strcmp(old[k].rel, rel) || (!strncmp(old[k].rel, rel, l) && old[k].rel[l] == '/')) {
			free(old[k].rel);
			continue;
		}
		man[man_slot(old[k].rel)] = old[k];
		nman++;
	}
	free(old);
}

static int verified_entries, verify_bad;

static void verify_walk(const char *rel)
{
	char p[2048], r[2048];
	struct dirent *e;
	DIR *d;

	pathf(p, sizeof(p), "%s%s%s", LIB, rel[0] ? "/" : "", rel);
	if (!(d = opendir(p))) {
		CHECK(0, "the library's folder %s cannot be read", p);
		return;
	}
	while ((e = readdir(d)) != NULL) {
		struct stat st;
		int i;

		if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, ".."))
			continue;
		pathf(r, sizeof(r), "%s%s%s", rel, rel[0] ? "/" : "", e->d_name);
		pathf(p, sizeof(p), "%s/%s", LIB, r);
		if (lstat(p, &st) != 0)
			continue;
		verified_entries++;
		i = cman ? man_slot(r) : 0;
		if (!cman || !man[i].rel) {
			if (++verify_bad <= 10)
				CHECK(0, "the library's tree has %s, which this test did not put there", r);
			continue;
		}
		if (man[i].is_dir != S_ISDIR(st.st_mode) || (!man[i].is_dir && man[i].size != (int64_t)st.st_size)) {
			if (++verify_bad <= 10)
				CHECK(0, "%s: %s %lld bytes in the tree, the test put a %s of %lld bytes", r,
				      S_ISDIR(st.st_mode) ? "a folder" : "a file", (long long)st.st_size, man[i].is_dir ? "folder" : "file",
				      (long long)man[i].size);
		}
		if (S_ISDIR(st.st_mode))
			verify_walk(r);
	}
	closedir(d);
}

/* the library's tree holds exactly the manifest */
static void verify_tree(void)
{
	struct stat st;

	verified_entries = verify_bad = 0;
	if (stat(LIB, &st) != 0) {
		CHECK(nman == 0, "the library's root is gone");
		return;
	}
	verify_walk("");
	CHECK(verified_entries == nman, "the tree holds %d entries, the test put %d there", verified_entries, nman);
}

/* ---- making the tree ------------------------------------------------------------------------------------------------ */

static void full(char *dst, size_t n, const char *rel)
{
	pathf(dst, n, "%s/%s", LIB, rel);
}

static void set_mtime(const char *rel, int64_t t)
{
	char p[2048];
	struct timeval tv[2];

	full(p, sizeof(p), rel);
	tv[0].tv_sec = tv[1].tv_sec = (time_t)t;
	tv[0].tv_usec = tv[1].tv_usec = 0;
	if (utimes(p, tv) != 0)
		fatal("utimes %s: %s", p, strerror(errno));
}

static void mkdirs(const char *rel)
{
	char p[2048], r[2048];
	size_t i;

	pathf(r, sizeof(r), "%s", rel);
	for (i = 0;; i++) {
		if (r[i] == '/' || !r[i]) {
			const char c = r[i];

			r[i] = 0;
			full(p, sizeof(p), r);
			if (mkdir(p, 0755) != 0 && errno != EEXIST)
				fatal("mkdir %s: %s", p, strerror(errno));
			man_put(r, 0, 1);
			r[i] = c;
			if (!c)
				break;
		}
	}
}

static int64_t size_of(const char *rel)
{
	char p[2048];
	struct stat st;

	full(p, sizeof(p), rel);
	return stat(p, &st) == 0 ? (int64_t)st.st_size : -1;
}

/* a file of n bytes that is no media file; mtime t (0: now) */
static void put_fake(const char *rel, size_t n, int64_t t)
{
	static const char pat[] = "TEE LIBTEST - not a media file. ";
	char p[2048], buf[4096];
	size_t done = 0, i;
	int fd;

	full(p, sizeof(p), rel);
	if ((fd = open(p, O_WRONLY | O_CREAT | O_TRUNC, 0644)) < 0)
		fatal("open %s: %s", p, strerror(errno));
	for (i = 0; i < sizeof(buf); i++)
		buf[i] = pat[i % (sizeof(pat) - 1)];
	while (done < n) {
		const size_t k = n - done < sizeof(buf) ? n - done : sizeof(buf);

		if (write(fd, buf, k) != (ssize_t)k)
			fatal("write %s", p);
		done += k;
	}
	close(fd);
	if (t)
		set_mtime(rel, t);
	man_put(rel, (int64_t)n, 0);
}

/* a clone of a test medium (APFS: no copy), else a copy; mtime t (0: now) */
static void put_media(const char *rel, const char *medium, int64_t t)
{
	char p[2048], src[2048];
	struct stat st;

	full(p, sizeof(p), rel);
	pathf(src, sizeof(src), "%s/%s", MEDIA, medium);
	if (stat(src, &st) != 0)
		fatal("no test medium %s (player/tools/media makes them)", src);
	unlink(p);
	if (clonefile(src, p, 0) != 0) {
		FILE *in = fopen(src, "rb"), *out = fopen(p, "wb");
		char buf[1 << 16];
		size_t k;

		if (!in || !out)
			fatal("copy %s -> %s", src, p);
		while ((k = fread(buf, 1, sizeof(buf), in)) > 0)
			if (fwrite(buf, 1, k, out) != k)
				fatal("write %s", p);
		fclose(in);
		fclose(out);
	}
	set_mtime(rel, t ? t : (int64_t)time(NULL));
	man_put(rel, (int64_t)st.st_size, 0);
}

static void append_bytes(const char *rel, const void *data, size_t n)
{
	char p[2048];
	int fd;

	full(p, sizeof(p), rel);
	if ((fd = open(p, O_WRONLY | O_CREAT | O_APPEND, 0644)) < 0 || write(fd, data, n) != (ssize_t)n)
		fatal("append %s", p);
	close(fd);
	man_put(rel, size_of(rel), 0);
}

static int rm_one(const char *p, const struct stat *st, int flag, struct FTW *f)
{
	(void)st;
	(void)flag;
	(void)f;
	return remove(p);
}

static void rm_tree(const char *path)
{
	struct stat st;

	if (lstat(path, &st) != 0)
		return;
	if (!S_ISDIR(st.st_mode)) {
		if (unlink(path) != 0)
			fatal("removing %s: %s", path, strerror(errno));
		return;
	}
	if (nftw(path, rm_one, 32, FTW_DEPTH | FTW_PHYS) != 0)
		fatal("removing %s: %s", path, strerror(errno));
}

static void remove_rel(const char *rel)
{
	char p[2048];

	full(p, sizeof(p), rel);
	rm_tree(p);
	man_drop(rel);
}

static int is_folder(const char *path)
{
	struct stat st;

	return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

/* ---- the library's side ------------------------------------------------------------------------------------------- */

static lib_test_info ti(void)
{
	lib_test_info t;

	lib_test_get(&t);
	return t;
}

static void nap(int ms)
{
	usleep((useconds_t)ms * 1000);
}

static int item(const char *rel, mp_lib_item *out);

/* until looks_started >= n: then look n - 1 is over (looks run one after the other) */
static int wait_started(uint32_t n)
{
	int waited = 0;

	while (ti().looks_started < n) {
		if (waited >= wait_ms) {
			CHECK(0, "no look %u within %d s", n, wait_ms / 1000);
			return -1;
		}
		nap(1);
		waited++;
	}
	return 0;
}

/* two looks after now: the second one began after this call, so the first one that saw a change made before this
   call is over (a change is listed by then); three: also the look after that one (a file that stood is probed) */
static void after_looks(int n)
{
	wait_started(ti().looks_started + (uint32_t)n);
}

/* until looks_done >= n (no look is cut short in the phases that use it: looks_done then numbers the looks as
   looks_started does) */
static void wait_done(uint32_t n)
{
	int waited = 0;

	while (ti().looks_done < n) {
		if (waited >= wait_ms) {
			CHECK(0, "look %u not done within %d s", n, wait_ms / 1000);
			return;
		}
		nap(1);
		waited++;
	}
}


static int first_done(void)
{
	mp_lib_stats s;
	int k;

	for (k = 0; k < MP_LIB_KINDS; k++) {
		mp_library_stats(k, &s);
		if (s.scanning)
			return 0;
	}
	return 1;
}

static void wait_first(void)
{
	int waited = 0;

	while (!first_done()) {
		if (waited >= wait_ms)
			fatal("the first look did not end within %d s", wait_ms / 1000);
		nap(1);
		waited++;
	}
}

static int all_probed(void)
{
	int k, i, n;

	for (k = MP_LIB_VIDEO; k <= MP_LIB_PICTURES; k++) {   /* (leaf 2.7: pictures are probed too) */
		n = mp_library_recent(k, items, MAXITEMS);
		for (i = 0; i < n; i++)
			if (!items[i].probed)
				return 0;
	}
	return 1;
}

static void wait_probed(void)
{
	int waited = 0;

	while (!all_probed()) {
		if (waited >= wait_ms * 2)
			fatal("not every file was probed within %d s", wait_ms * 2 / 1000);
		nap(5);
		waited += 5;
	}
}

static void start(void)
{
	if (mp_library_start() != 0)
		fatal("mp_library_start failed");
}

static void stop_and_count(void)
{
	mp_library_stop();
	CHECK(lib_live() == 0, "after mp_library_stop the library still holds %lld allocations", (long long)lib_live());
}

/* the item of a path relative to LIB (1) or 0 */
static int item(const char *rel, mp_lib_item *out)
{
	char p[2048];

	full(p, sizeof(p), rel);
	return mp_library_find(p, out);
}

static int kind_files(int kind)
{
	mp_lib_stats s;

	mp_library_stats(kind, &s);
	return s.files;
}

static int new_count(int kind)
{
	mp_lib_stats s;

	mp_library_stats(kind, &s);
	return s.new_files;
}

/* the kind's list of the folder rel equals want (names in this order; the first nfolders are folders) */
static void expect_list(int kind, const char *rel, const char *const *want, int n, int nfolders)
{
	const int got = mp_library_list(kind, rel, items, MAXITEMS);
	int i;

	CHECK(got == n, "%s/%s: %d items, want %d", mp_library_folder(kind), rel, got, n);
	for (i = 0; i < got && i < n; i++) {
		CHECK(!strcmp(items[i].name, want[i]), "%s/%s: item %d is \"%s\", want \"%s\"", mp_library_folder(kind), rel, i,
		      items[i].name, want[i]);
		CHECK(items[i].is_dir == (i < nfolders), "%s/%s: \"%s\" %s a folder", mp_library_folder(kind), rel,
		      items[i].name, items[i].is_dir ? "is" : "is not");
	}
}

/* the item's probe equals mp_demux_probe's of its file */
static void expect_probe(const char *rel)
{
	char p[2048];
	mp_lib_item it;
	mp_probe_info direct;

	full(p, sizeof(p), rel);
	if (!item(rel, &it)) {
		CHECK(0, "%s is not listed", rel);
		return;
	}
	CHECK(it.probed == 1, "%s: not probed", rel);
	mp_demux_probe(p, &direct);
	CHECK(!memcmp(&it.info, &direct, sizeof(direct)),
	      "%s: the library's probe (%s %s %dx%d %s, playable %d, \"%s\") differs from mp_demux_probe's (%s %s %dx%d %s, "
	      "playable %d, \"%s\")", rel, it.info.format, it.info.vcodec, it.info.width, it.info.height, it.info.acodec,
	      it.info.playable, it.info.reason, direct.format, direct.vcodec, direct.width, direct.height, direct.acodec,
	      direct.playable, direct.reason);
	CHECK(it.playable == (direct.playable ? 1 : 0), "%s: playable %d, the probe says %d", rel, it.playable,
	      direct.playable);
	CHECK(!strcmp(it.path, p), "%s: path \"%s\"", rel, it.path);
}

static char *read_text(const char *path, size_t *len)
{
	FILE *f = fopen(path, "rb");
	char *b;
	long n;

	if (!f)
		return NULL;
	fseek(f, 0, SEEK_END);
	n = ftell(f);
	fseek(f, 0, SEEK_SET);
	if (n < 0 || !(b = malloc((size_t)n + 1))) {
		fclose(f);
		return NULL;
	}
	if (fread(b, 1, (size_t)n, f) != (size_t)n) {
		fclose(f);
		free(b);
		return NULL;
	}
	fclose(f);
	b[n] = 0;
	if (len)
		*len = (size_t)n;
	return b;
}

static void write_text(const char *path, const char *text, size_t n)
{
	FILE *f = fopen(path, "wb");

	if (!f || fwrite(text, 1, n, f) != n)
		fatal("writing %s", path);
	fclose(f);
}

/* 1 when library.seen has the line */
static int seen_has_line(const char *line)
{
	char p[2048], *t, *s;
	size_t l = strlen(line);
	int found = 0;

	pathf(p, sizeof(p), "%s/library.seen", DATA);
	if (!(t = read_text(p, NULL)))
		return 0;
	for (s = t; *s; ) {
		char *e = strchr(s, '\n');
		const size_t n = e ? (size_t)(e - s) : strlen(s);

		if (n == l && !memcmp(s, line, l))
			found = 1;
		if (!e)
			break;
		s = e + 1;
	}
	free(t);
	return found;
}

/* ===== the phases ================================================================================================== */

/* ---- unit --------------------------------------------------------------------------------------------------------- */

static int keep_even(const char *s, void *ctx)
{
	(void)ctx;
	return (s[strlen(s) - 1] - '0') % 2 == 0;
}

static void phase_unit(void)
{
	static const struct {
		const char *name;
		int folder, kind;
	} kt[] = {
		{ "a.webm", MP_LIB_VIDEO, MP_LIB_VIDEO }, { "a.mkv", MP_LIB_VIDEO, MP_LIB_VIDEO },
		{ "a.mk3d", MP_LIB_VIDEO, MP_LIB_VIDEO }, { "a.mp4", MP_LIB_VIDEO, MP_LIB_VIDEO },
		{ "a.m4v", MP_LIB_VIDEO, MP_LIB_VIDEO }, { "a.mov", MP_LIB_VIDEO, MP_LIB_VIDEO },
		{ "a.ivf", MP_LIB_VIDEO, MP_LIB_VIDEO }, { "a.hevc", MP_LIB_VIDEO, MP_LIB_VIDEO },
		{ "a.h265", MP_LIB_VIDEO, MP_LIB_VIDEO }, { "a.265", MP_LIB_VIDEO, MP_LIB_VIDEO },
		{ "a.avi", MP_LIB_VIDEO, MP_LIB_VIDEO }, { "a.ts", MP_LIB_VIDEO, MP_LIB_VIDEO },
		{ "a.m2ts", MP_LIB_VIDEO, MP_LIB_VIDEO }, { "a.mpg", MP_LIB_VIDEO, MP_LIB_VIDEO },
		{ "a.mpeg", MP_LIB_VIDEO, MP_LIB_VIDEO }, { "Film.MKV", MP_LIB_VIDEO, MP_LIB_VIDEO },
		{ "x.y.Mp4", -1, MP_LIB_VIDEO },
		/* sound containers: music in audio/, video elsewhere */
		{ "a.webm", MP_LIB_AUDIO, MP_LIB_AUDIO }, { "a.mp4", MP_LIB_AUDIO, MP_LIB_AUDIO },
		{ "a.mkv", MP_LIB_AUDIO, MP_LIB_AUDIO }, { "a.WEBM", MP_LIB_AUDIO, MP_LIB_AUDIO },
		{ "a.webm", -1, MP_LIB_VIDEO }, { "a.webm", MP_LIB_PICTURES, MP_LIB_VIDEO },
		{ "a.mov", MP_LIB_AUDIO, MP_LIB_VIDEO }, { "a.m4v", MP_LIB_AUDIO, MP_LIB_VIDEO },
		{ "a.ivf", MP_LIB_AUDIO, MP_LIB_VIDEO }, { "a.mk3d", MP_LIB_AUDIO, MP_LIB_VIDEO },
		{ "a.opus", MP_LIB_AUDIO, MP_LIB_AUDIO }, { "a.ogg", MP_LIB_AUDIO, MP_LIB_AUDIO },
		{ "a.oga", MP_LIB_AUDIO, MP_LIB_AUDIO }, { "a.m4a", MP_LIB_AUDIO, MP_LIB_AUDIO },
		{ "a.aac", MP_LIB_AUDIO, MP_LIB_AUDIO }, { "a.mka", MP_LIB_AUDIO, MP_LIB_AUDIO },
		{ "a.mp3", MP_LIB_AUDIO, MP_LIB_AUDIO }, { "a.flac", MP_LIB_AUDIO, MP_LIB_AUDIO },
		{ "a.wav", MP_LIB_AUDIO, MP_LIB_AUDIO }, { "a.mp3", MP_LIB_VIDEO, MP_LIB_AUDIO },
		{ "a.FLAC", -1, MP_LIB_AUDIO },
		{ "a.jpg", MP_LIB_PICTURES, MP_LIB_PICTURES }, { "a.jpeg", MP_LIB_PICTURES, MP_LIB_PICTURES },
		{ "a.png", MP_LIB_PICTURES, MP_LIB_PICTURES }, { "a.bmp", MP_LIB_PICTURES, MP_LIB_PICTURES },
		{ "a.gif", MP_LIB_PICTURES, MP_LIB_PICTURES }, { "IMG.JPG", MP_LIB_VIDEO, MP_LIB_PICTURES },
		{ "a.txt", MP_LIB_VIDEO, -1 }, { "a", MP_LIB_VIDEO, -1 }, { ".mkv", MP_LIB_VIDEO, -1 },
		{ "a.", MP_LIB_VIDEO, -1 }, { "a.tiff", MP_LIB_PICTURES, -1 }, { "a.webp", MP_LIB_PICTURES, -1 },
		{ "a.mkv.part", MP_LIB_VIDEO, -1 }, { "a.jpeg2", MP_LIB_PICTURES, -1 }, { "a.wma", MP_LIB_AUDIO, -1 },
		{ "a.mkvx", MP_LIB_VIDEO, -1 }, { "a.verylongextension", MP_LIB_VIDEO, -1 }, { "mkv", MP_LIB_VIDEO, -1 },
	};
	/* in their order (see lib_util.c: numbers by value, case and accents folded, ß as ss, ties by the bytes) */
	static const char *const order[] = {
		"", " a", "01", "1", "1a", "2", "10", "100", "99999999999999999999999999",
		"a", "\xc3\x84", "A1", "a2", "a10", "Apfel", "apfel", "\xc3\x84pfel", "\xc3\x84rger",
		"Folge 1", "folge 1", "Folge 2", "Folge 10", "Folge 10a", "Folge 10b", "Folge 11",
		"Fuss", "Fu\xc3\x9f", "Fust", "Staffel 2", "Staffel 10", "\xc5\xa0tefan",
		"Uber", "uber", "\303\234ber", "Zebra", "zebra",
		"\xc2\xa9", "\xce\xa9", "\xe6\x97\xa5\xe6\x9c\xac", "\xf0\x9f\x98\x80", "\xff",
	};
	const int norder = (int)(sizeof(order) / sizeof(order[0]));
	unsigned seed = 12345;
	lib_set set = { NULL, NULL, 0, 0 };
	char s[64];
	int i, j, bad = 0;

	for (i = 0; i < (int)(sizeof(kt) / sizeof(kt[0])); i++) {
		const int k = mp_library_kind_of(kt[i].name, kt[i].folder);

		CHECK(k == kt[i].kind, "kind_of(\"%s\", %d) = %d, want %d", kt[i].name, kt[i].folder, k, kt[i].kind);
	}
	CHECK(mp_library_kind_of(NULL, MP_LIB_VIDEO) == -1, "kind_of(NULL)");
	for (i = 0; i < norder; i++)
		for (j = 0; j < norder; j++) {
			const int r = lib_name_cmp(order[i], order[j]), want = i < j ? -1 : i > j;

			if ((r < 0 ? -1 : r > 0) != want && ++bad <= 12)
				CHECK(0, "name order: cmp(\"%s\", \"%s\") = %d, want %d", order[i], order[j], r, want);
		}
	CHECK(bad == 0, "%d pairs out of the natural order", bad);

	/* the probe's packed form: random structs (zero runs, text, numbers) come back as they were */
	for (i = 0; i < 2000; i++) {
		mp_probe_info a, b;
		uint8_t *p = (uint8_t *)&a;
		lib_blob *blob;
		size_t k;

		memset(&a, 0, sizeof(a));
		for (k = 0; k < sizeof(a); k++) {
			seed = seed * 1103515245u + 12345u;
			if ((seed >> 16) % 4 == 0)
				p[k] = (uint8_t)(seed >> 8);
			if (i % 3 == 0 && (seed >> 20) % 16 == 0)
				k += (seed >> 10) % 40;       /* (long zero runs) */
		}
		if (i == 1)
			memset(&a, 0xFF, sizeof(a));
		if (i == 2)
			memset(&a, 0, sizeof(a));
		if (!(blob = lib_probe_pack(&a))) {
			CHECK(0, "lib_probe_pack: no memory");
			break;
		}
		memset(&b, 0x5A, sizeof(b));
		lib_probe_unpack(blob, &b);
		lib_free(blob);
		if (memcmp(&a, &b, sizeof(a)) && ++bad <= 3)
			CHECK(0, "the probe's packed form changed struct %d", i);
	}
	{
		mp_probe_info a;

		memset(&a, 0x33, sizeof(a));
		lib_probe_unpack(NULL, &a);
		for (i = 0; i < (int)sizeof(a); i++)
			if (((uint8_t *)&a)[i])
				break;
		CHECK(i == (int)sizeof(a), "lib_probe_unpack(NULL) does not zero the struct");
	}

	/* the string set */
	for (i = 0; i < 20000; i++) {
		snprintf(s, sizeof(s), "video/Ordner %d/Datei %d", i % 97, i);
		CHECK(lib_set_add(&set, s) == 1, "set: \"%s\" not added", s);
	}
	for (i = 0; i < 20000; i += 7) {
		snprintf(s, sizeof(s), "video/Ordner %d/Datei %d", i % 97, i);
		CHECK(lib_set_has(&set, s), "set: \"%s\" lost", s);
		CHECK(lib_set_add(&set, s) == 0, "set: \"%s\" added twice", s);
	}
	CHECK(!lib_set_has(&set, "video/Ordner 1/Datei 20000"), "set: has what it never got");
	CHECK(lib_set_keep(&set, keep_even, NULL) == 0, "set: keep failed");
	CHECK(set.n == 10000, "set: %u kept, want 10000", set.n);
	for (i = 0; i < 20000; i += 3) {
		snprintf(s, sizeof(s), "video/Ordner %d/Datei %d", i % 97, i);
		CHECK(lib_set_has(&set, s) == (i % 2 == 0), "set: after keep \"%s\" %s", s, i % 2 ? "kept" : "lost");
	}
	lib_set_clear(&set);
	CHECK(lib_live() == 0, "the helpers leave %lld allocations", (long long)lib_live());
	/* the interface before any start: nothing, at once */
	{
		mp_lib_stats st;
		int added[MP_LIB_KINDS] = { 7, 7, 7 };

		mp_library_stats(MP_LIB_VIDEO, &st);
		CHECK(st.files == 0 && st.scanning == 0, "stats before the start");
		CHECK(mp_library_list(MP_LIB_VIDEO, "", items, 10) == 0, "a list before the start");
		CHECK(mp_library_recent(MP_LIB_AUDIO, items, 10) == 0, "recent before the start");
		CHECK(!mp_library_find("/x/y", items), "find before the start");
		mp_library_take_news(added);
		CHECK(!added[0] && !added[1] && !added[2], "news before the start");
		mp_library_opened("/x/y.mkv");
		mp_library_hold(1);
		mp_library_hold(0);
		mp_library_stop();
		CHECK(!strcmp(mp_library_folder(MP_LIB_PICTURES) + strlen(LIB), "/bilder"), "the pictures' folder is %s",
		      mp_library_folder(MP_LIB_PICTURES));
		CHECK(mp_library_folder(7)[0] == 0, "a folder for kind 7");
	}
}

/* ---- make --------------------------------------------------------------------------------------------------------- */

static void phase_make(void)
{
	static const char *const dirs[] = { "video", "audio", "bilder" };
	char p[2048], *t;
	struct stat v0, b0, v1, b1;
	size_t len;
	int k;

	CHECK(!is_folder(LIB), "the library's root is there before the test");
	start();
	wait_first();
	CHECK(is_folder(LIB), "the root %s was not made", LIB);
	for (k = 0; k < MP_LIB_KINDS; k++) {
		full(p, sizeof(p), dirs[k]);
		CHECK(is_folder(p), "%s was not made", p);
		CHECK(!strcmp(mp_library_folder(k), p), "mp_library_folder(%d) = %s, want %s", k, mp_library_folder(k), p);
		man_put(dirs[k], 0, 1);
	}
	after_looks(2);
	pathf(p, sizeof(p), "%s/library.seen", DATA);
	t = read_text(p, &len);
	CHECK(t && !strcmp(t, SEEN_HEADER "\n"), "the first start's seen file (nothing there) is \"%s\"", t ? t : "(none)");
	free(t);

	/* a kind's folder deleted while the library runs: its items go, the folder is made again */
	put_fake("bilder/a.png", 100, T0 + 1);
	put_fake("bilder/b.png", 100, T0 + 2);
	after_looks(2);
	CHECK(kind_files(MP_LIB_PICTURES) == 2, "pictures: %d files, want 2", kind_files(MP_LIB_PICTURES));
	remove_rel("bilder");
	after_looks(4);
	full(p, sizeof(p), "bilder");
	CHECK(kind_files(MP_LIB_PICTURES) == 0, "pictures: %d files after bilder/ was deleted", kind_files(MP_LIB_PICTURES));
	CHECK(mp_library_list(MP_LIB_PICTURES, "", items, MAXITEMS) == 0, "pictures still listed after bilder/ was deleted");
	CHECK(is_folder(p), "bilder/ was not made again");
	man_put("bilder", 0, 1);

	/* a folder that cannot be read keeps its items: one inside (its parent lists it), a kind's own (the root lists it) */
	mkdirs("video/Innen");
	put_fake("video/v.mkv", 100, T0 + 3);
	put_fake("video/Innen/w.mkv", 100, T0 + 4);
	after_looks(2);
	CHECK(kind_files(MP_LIB_VIDEO) == 2, "video: %d files, want 2", kind_files(MP_LIB_VIDEO));
	full(p, sizeof(p), "video/Innen");
	chmod(p, 0);
	after_looks(3);
	CHECK(kind_files(MP_LIB_VIDEO) == 2 && item("video/Innen/w.mkv", NULL), "an unreadable folder lost its items");
	chmod(p, 0755);
	full(p, sizeof(p), "video");
	chmod(p, 0);
	after_looks(3);
	CHECK(kind_files(MP_LIB_VIDEO) == 2 && item("video/v.mkv", NULL), "the unreadable video/ lost its items");
	chmod(p, 0755);
	after_looks(2);
	CHECK(kind_files(MP_LIB_VIDEO) == 2, "video: %d files after it is readable again", kind_files(MP_LIB_VIDEO));

	/* a second start while it runs and a second stop change nothing */
	CHECK(mp_library_start() == 0, "a second mp_library_start failed");
	stop_and_count();
	mp_library_stop();
	CHECK(lib_live() == 0, "a second stop: %lld allocations", (long long)lib_live());

	/* a missing folder made at the next start, the others untouched */
	remove_rel("audio");
	full(p, sizeof(p), "video");
	stat(p, &v0);
	full(p, sizeof(p), "bilder");
	stat(p, &b0);
	start();
	wait_first();
	full(p, sizeof(p), "audio");
	CHECK(is_folder(p), "audio/ was not made at the start");
	man_put("audio", 0, 1);
	full(p, sizeof(p), "video");
	stat(p, &v1);
	full(p, sizeof(p), "bilder");
	stat(p, &b1);
	CHECK(v0.st_ino == v1.st_ino && v0.st_mtime == v1.st_mtime, "video/ was touched");
	CHECK(b0.st_ino == b1.st_ino && b0.st_mtime == b1.st_mtime, "bilder/ was touched");
	stop_and_count();
}

/* ---- first -------------------------------------------------------------------------------------------------------- */

static void first_tree(void)
{
	mkdirs("video/Leer");
	mkdirs("video/Serien/Staffel 1");
	mkdirs("video/Serien/Staffel 2");
	mkdirs("video/Serien/Staffel 10");
	mkdirs("video/Tief/A/B/C/D");
	mkdirs("video/.versteckt");
	mkdirs("audio/Album");
	mkdirs("bilder/Urlaub");
	put_media("video/Folge 1.webm", "webm_vp9_opus.webm", T0 + 10);
	put_media("video/Folge 2.mkv", "mkv_hevc_opus.mkv", T0 + 20);
	put_media("video/folge 3.webm", "webm_vp9_profile2.webm", T0 + 30);
	put_media("video/Folge 10.mp4", "mp4_h264_aac.mp4", T0 + 40);
	put_media("video/Apfel.mkv", "mkv_dense.mkv", T0 + 50);
	put_fake("video/\xc3\x84pfel.mkv", 1000, T0 + 60);
	put_media("video/clip.WEBM", "webm_av1_opus.webm", T0 + 70);
	put_media("video/Zebra.ivf", "ivf_vp9.ivf", T0 + 80);
	put_fake("video/notes.txt", 50, T0 + 81);
	put_fake("video/.hidden.mkv", 50, T0 + 82);
	put_fake("video/song.mp3", 50, T0 + 83);
	put_fake("video/pic.jpg", 50, T0 + 84);
	put_fake("video/Serien/Staffel 1/Folge 1.mkv", 2000, T0 + 90);
	put_fake("video/Serien/Staffel 1/Folge 2.mkv", 2100, T0 + 100);
	put_fake("video/Serien/Staffel 2/Folge 1.mkv", 2200, T0 + 110);
	put_fake("video/Serien/Trailer.mov", 2300, T0 + 120);
	put_fake("video/Tief/A/B/C/c.mkv", 2400, T0 + 130);
	put_fake("video/Tief/A/B/C/D/d.mkv", 2500, T0 + 140);
	put_fake("video/.versteckt/x.mkv", 100, T0 + 150);
	put_media("audio/Album/01 Intro.opus", "audio/op_st128_20.opus", T0 + 200);
	put_media("audio/Album/02 Song.m4a", "audio/aac_st48_192.m4a", T0 + 210);
	put_media("audio/Album/10 Outro.wav", "audio/speech.wav", T0 + 220);
	put_fake("audio/Album/cover.jpg", 300, T0 + 221);
	put_media("audio/track.aac", "audio/aac_st44_128.aac", T0 + 230);
	put_media("audio/clip.webm", "webm_audio_only.webm", T0 + 240);
	put_media("audio/film.mkv", "mkv_mpeg2.mkv", T0 + 250);
	put_fake("audio/video.mov", 300, T0 + 251);
	put_fake("bilder/Urlaub/IMG_2.jpg", 400, T0 + 300);
	put_fake("bilder/Urlaub/IMG_10.JPG", 410, T0 + 310);
	put_fake("bilder/Urlaub/IMG_1.png", 420, T0 + 330);   /* (the mtime of a.png: recent orders them by their paths) */
	put_fake("bilder/a.png", 430, T0 + 330);
	put_fake("bilder/b.gif", 440, T0 + 340);
	put_fake("bilder/c.bmp", 450, T0 + 350);
	put_fake("bilder/d.jpeg", 460, T0 + 360);
	put_fake("bilder/e.tiff", 470, T0 + 370);
	put_fake("bilder/f.webp", 480, T0 + 380);
}

/* a folder's size and file count as this test knows them: the files of the kind under rel, all levels, depth <= 4 */
static void expect_folder(int kind, const char *rel, int files, int64_t size)
{
	mp_lib_item it;

	if (!item(rel, &it)) {
		CHECK(0, "%s is not listed", rel);
		return;
	}
	CHECK(it.is_dir, "%s is not a folder", rel);
	CHECK(it.files == files, "%s: %d files, want %d", rel, it.files, files);
	CHECK(it.size == size, "%s: %lld bytes, want %lld", rel, (long long)it.size, (long long)size);
	(void)kind;
}

static void phase_first(void)
{
	static const char *const v_root[] = { "Leer", "Serien", "Tief", "Apfel.mkv", "\xc3\x84pfel.mkv", "clip.WEBM",
	                                      "Folge 1.webm", "Folge 2.mkv", "folge 3.webm", "Folge 10.mp4", "Zebra.ivf" };
	static const char *const v_serien[] = { "Staffel 1", "Staffel 2", "Staffel 10", "Trailer.mov" };
	static const char *const v_s1[] = { "Folge 1.mkv", "Folge 2.mkv" };
	static const char *const v_a[] = { "B" }, *const v_b[] = { "C" }, *const v_c[] = { "c.mkv" }, *const v_tief[] = { "A" };
	static const char *const a_root[] = { "Album", "clip.webm", "film.mkv", "track.aac" };
	static const char *const a_album[] = { "01 Intro.opus", "02 Song.m4a", "10 Outro.wav" };
	static const char *const b_root[] = { "Urlaub", "a.png", "b.gif", "c.bmp", "d.jpeg" };
	static const char *const b_urlaub[] = { "IMG_1.png", "IMG_2.jpg", "IMG_10.JPG" };
	static const char *const v_media[] = { "video/Folge 1.webm", "video/Folge 2.mkv", "video/folge 3.webm",
	                                       "video/Folge 10.mp4", "video/Apfel.mkv", "video/\xc3\x84pfel.mkv",
	                                       "video/clip.WEBM", "video/Zebra.ivf", "video/Serien/Staffel 1/Folge 1.mkv",
	                                       "video/Serien/Trailer.mov", "video/Tief/A/B/C/c.mkv",
	                                       "audio/Album/01 Intro.opus", "audio/Album/02 Song.m4a",
	                                       "audio/Album/10 Outro.wav", "audio/track.aac", "audio/clip.webm",
	                                       "audio/film.mkv" };
	/* the recent order of the pictures (mtime, newest first) */
	static const char *const b_recent[] = { "d.jpeg", "c.bmp", "b.gif", "a.png", "IMG_1.png", "IMG_10.JPG", "IMG_2.jpg" };
	mp_lib_stats st;
	mp_lib_item it;
	char p[2048];
	int64_t vsize;
	int i, n;

	first_tree();
	start();
	wait_first();
	expect_list(MP_LIB_VIDEO, "", v_root, 11, 3);
	expect_list(MP_LIB_VIDEO, "Serien", v_serien, 4, 3);
	expect_list(MP_LIB_VIDEO, "/Serien/", v_serien, 4, 3);
	expect_list(MP_LIB_VIDEO, "Serien/Staffel 1", v_s1, 2, 0);
	expect_list(MP_LIB_VIDEO, "Serien/Staffel 10", NULL, 0, 0);
	expect_list(MP_LIB_VIDEO, "Leer", NULL, 0, 0);
	expect_list(MP_LIB_VIDEO, "Tief", v_tief, 1, 1);
	expect_list(MP_LIB_VIDEO, "Tief/A", v_a, 1, 1);
	expect_list(MP_LIB_VIDEO, "Tief/A/B", v_b, 1, 1);
	expect_list(MP_LIB_VIDEO, "Tief/A/B/C", v_c, 1, 0);
	expect_list(MP_LIB_VIDEO, "Tief/A/B/C/D", NULL, 0, 0);
	expect_list(MP_LIB_AUDIO, "", a_root, 4, 1);
	expect_list(MP_LIB_AUDIO, "Album", a_album, 3, 0);
	expect_list(MP_LIB_PICTURES, "", b_root, 5, 1);
	expect_list(MP_LIB_PICTURES, "Urlaub", b_urlaub, 3, 0);
	CHECK(mp_library_list(MP_LIB_VIDEO, "Apfel.mkv", items, MAXITEMS) == 0, "a file listed as a folder");
	CHECK(mp_library_list(MP_LIB_VIDEO, "Nichts", items, MAXITEMS) == 0, "a folder that is not there listed");
	CHECK(mp_library_list(MP_LIB_VIDEO, ".versteckt", items, MAXITEMS) == 0, "a hidden folder listed");
	CHECK(mp_library_list(-1, "", items, MAXITEMS) == 0 && mp_library_list(3, "", items, MAXITEMS) == 0, "bad kinds");
	CHECK(mp_library_list(MP_LIB_VIDEO, "", items, 2) == 11, "the count with max 2");
	CHECK(mp_library_list(MP_LIB_VIDEO, "", NULL, 0) == 11, "the count without a buffer");

	/* the items' fields: depth, paths, the deepest file, what is left out */
	CHECK(item("video/Tief/A/B/C/c.mkv", &it) && it.depth == 4, "c.mkv: depth %d, want 4", it.depth);
	CHECK(item("video/Tief/A/B/C", &it) && it.depth == 3 && it.is_dir, "C: depth %d, want 3", it.depth);
	CHECK(item("video/Serien/Staffel 1/Folge 2.mkv", &it) && it.depth == 2 && !strcmp(it.rel, "Serien/Staffel 1/Folge 2.mkv") &&
	      !strcmp(it.name, "Folge 2.mkv") && it.size == 2100 && it.mtime == T0 + 100,
	      "Staffel 1/Folge 2.mkv: depth %d rel \"%s\" name \"%s\" size %lld mtime %lld", it.depth, it.rel, it.name,
	      (long long)it.size, (long long)it.mtime);
	CHECK(!item("video/Tief/A/B/C/D", NULL), "a folder of depth 4 listed");
	CHECK(!item("video/Tief/A/B/C/D/d.mkv", NULL), "a file of depth 5 listed");
	CHECK(!item("video/notes.txt", NULL) && !item("video/.hidden.mkv", NULL) && !item("video/song.mp3", NULL) &&
	      !item("video/pic.jpg", NULL) && !item("video/.versteckt/x.mkv", NULL) && !item("audio/video.mov", NULL) &&
	      !item("audio/Album/cover.jpg", NULL) && !item("bilder/e.tiff", NULL) && !item("bilder/f.webp", NULL),
	      "a file that does not belong is listed");
	CHECK(!item("video", NULL) && !item("", NULL), "a kind's own folder found as an item");
	full(p, sizeof(p), "video/Apfel.mkv/");
	CHECK(mp_library_find(p, &it) && !strcmp(it.name, "Apfel.mkv"), "find with a '/' at the end");
	CHECK(!mp_library_find("/somewhere/else/video/Apfel.mkv", &it), "find outside the library");

	/* sizes and file counts of the folders */
	expect_folder(MP_LIB_VIDEO, "video/Serien", 4, 2000 + 2100 + 2200 + 2300);
	expect_folder(MP_LIB_VIDEO, "video/Serien/Staffel 1", 2, 4100);
	expect_folder(MP_LIB_VIDEO, "video/Serien/Staffel 10", 0, 0);
	expect_folder(MP_LIB_VIDEO, "video/Tief", 1, 2400);
	expect_folder(MP_LIB_VIDEO, "video/Leer", 0, 0);
	expect_folder(MP_LIB_AUDIO, "audio/Album", 3, size_of("audio/Album/01 Intro.opus") + size_of("audio/Album/02 Song.m4a") +
	              size_of("audio/Album/10 Outro.wav"));
	vsize = 0;
	for (i = 0; i < 11; i++)
		if (!strncmp(v_media[i], "video/", 6))
			vsize += size_of(v_media[i]);
	vsize += 2100 + 2200;                 /* (Staffel 1/Folge 2.mkv, Staffel 2/Folge 1.mkv) */
	mp_library_stats(MP_LIB_VIDEO, &st);
	CHECK(st.files == 13 && st.folders == 9 && st.bytes == vsize && st.new_files == 0 && !st.truncated && !st.scanning,
	      "video stats: %d files, %d folders, %lld bytes, %d new, truncated %d, scanning %d - want 13, 9, %lld, 0, 0, 0",
	      st.files, st.folders, (long long)st.bytes, st.new_files, st.truncated, st.scanning, (long long)vsize);
	mp_library_stats(MP_LIB_AUDIO, &st);
	CHECK(st.files == 6 && st.folders == 1 && st.new_files == 0, "audio stats: %d files, %d folders, %d new", st.files,
	      st.folders, st.new_files);
	mp_library_stats(MP_LIB_PICTURES, &st);
	CHECK(st.files == 7 && st.folders == 1 && st.bytes == 400 + 410 + 420 + 430 + 440 + 450 + 460 && st.new_files == 0,
	      "pictures stats: %d files, %d folders, %lld bytes, %d new", st.files, st.folders, (long long)st.bytes,
	      st.new_files);

	/* recent: newest first, all levels */
	n = mp_library_recent(MP_LIB_PICTURES, items, MAXITEMS);
	CHECK(n == 7, "pictures recent: %d", n);
	for (i = 0; i < n && i < 7; i++)
		CHECK(!strcmp(items[i].name, b_recent[i]), "pictures recent %d: %s, want %s", i, items[i].name, b_recent[i]);
	CHECK(mp_library_recent(MP_LIB_VIDEO, items, 3) == 3 && !strcmp(items[0].name, "c.mkv") &&
	      !strcmp(items[1].name, "Trailer.mov") && !strcmp(items[2].name, "Folge 1.mkv"),
	      "video recent: %s, %s, %s", items[0].name, items[1].name, items[2].name);

	/* no new marks at the first start */
	for (i = 0; i < MP_LIB_KINDS; i++) {
		int k;

		n = mp_library_recent(i, items, MAXITEMS);
		for (k = 0; k < n; k++)
			CHECK(!items[k].is_new, "%s is new at the first start", items[k].path);
		n = mp_library_list(i, "", items, MAXITEMS);
		for (k = 0; k < n; k++)
			CHECK(!items[k].is_new, "%s is new at the first start", items[k].path);
	}

	/* the probes */
	wait_probed();
	for (i = 0; i < (int)(sizeof(v_media) / sizeof(v_media[0])); i++)
		expect_probe(v_media[i]);
	CHECK(item("video/Folge 1.webm", &it) && !strcmp(it.info.format, "WebM") && !strcmp(it.info.vcodec, "VP9") &&
	      !strcmp(it.info.acodec, "Opus") && it.info.width == 2560 && it.info.height == 1440 && it.playable &&
	      it.info.duration_us > 0, "Folge 1.webm: %s %s %s %dx%d playable %d", it.info.format, it.info.vcodec,
	      it.info.acodec, it.info.width, it.info.height, it.playable);
	CHECK(item("video/Folge 2.mkv", &it) && !strcmp(it.info.format, "Matroska") && !strcmp(it.info.vcodec, "HEVC") &&
	      it.info.width == 1920 && it.info.height == 1080 && it.playable, "Folge 2.mkv: %s %s %dx%d playable %d",
	      it.info.format, it.info.vcodec, it.info.width, it.info.height, it.playable);
	CHECK(item("video/Folge 10.mp4", &it) && !strcmp(it.info.format, "MP4") && !strcmp(it.info.vcodec, "H.264") &&
	      !it.playable && it.info.reason[0], "Folge 10.mp4: %s %s playable %d \"%s\"", it.info.format, it.info.vcodec,
	      it.playable, it.info.reason);
	CHECK(item("video/folge 3.webm", &it) && !it.playable && it.info.reason[0], "folge 3.webm (VP9 profile 2) playable");
	CHECK(item("video/\xc3\x84pfel.mkv", &it) && it.probed && !it.playable && it.info.reason[0],
	      "\xc3\x84pfel.mkv (no media file): probed %d playable %d \"%s\"", it.probed, it.playable, it.info.reason);
	/* (leaf 2.7) the pictures - fakes, no picture inside - probed by the picture module: not shown, its reason */
	n = mp_library_recent(MP_LIB_PICTURES, items, MAXITEMS);
	CHECK(n == 7, "pictures: %d recent, want 7", n);
	for (i = 0; i < n; i++)
		CHECK(items[i].probed && !items[i].playable && !items[i].width && !strcmp(items[i].info.reason, "kein Bild"),
		      "%s (no picture): probed %d playable %d %dx%d \"%s\"", items[i].path, items[i].probed, items[i].playable,
		      items[i].width, items[i].height, items[i].info.reason);
	stop_and_count();
}

/* ---- live --------------------------------------------------------------------------------------------------------- */

/* a second caller of every getter, over and over, the whole live phase long - through the restart and both stops -
   while the tree changes and the thread lists and probes (ThreadSanitizer sees the interface against the thread);
   its copies go to a buffer of its own */
static int hammer_stop;                  /* (atomic) */
static long hammer_calls;

static void *hammer(void *arg)
{
	static mp_lib_item own[64];
	mp_lib_stats st;
	char p[2048];
	int k;

	(void)arg;
	full(p, sizeof(p), "video/Neu 1.mkv");
	while (!__atomic_load_n(&hammer_stop, __ATOMIC_ACQUIRE)) {
		(void)mp_library_generation();
		for (k = 0; k < MP_LIB_KINDS; k++) {
			mp_library_stats(k, &st);
			mp_library_list(k, "", own, 64);
			mp_library_recent(k, own, 64);
		}
		mp_library_list(MP_LIB_VIDEO, "Serien/Staffel 2", own, 64);
		mp_library_find(p, own);
		hammer_calls++;
		usleep(200);
	}
	return NULL;
}

/* a third caller that takes the news over and over and calls nothing else - nothing that would order it after the
   library thread's changes the way the getters' lock does for the second reader - so that ThreadSanitizer sees a
   missing lock in mp_library_take_news (the planted fault 'race'); what it takes is kept for the test's own
   take_news, so the counts the checks see stay the same */
static pthread_mutex_t news_lock = PTHREAD_MUTEX_INITIALIZER;
static int news_kept[MP_LIB_KINDS];      /* (news_lock) */
static int news_stop;                    /* (atomic) */
static long news_calls;

static void *news_reader(void *arg)
{
	int a[MP_LIB_KINDS], k;

	(void)arg;
	while (!__atomic_load_n(&news_stop, __ATOMIC_ACQUIRE)) {
		pthread_mutex_lock(&news_lock);
		mp_library_take_news(a);
		for (k = 0; k < MP_LIB_KINDS; k++)
			news_kept[k] += a[k];
		pthread_mutex_unlock(&news_lock);
		news_calls++;
		usleep(100);
	}
	return NULL;
}

static void take_news(int out[MP_LIB_KINDS])
{
	int k;

	pthread_mutex_lock(&news_lock);
	mp_library_take_news(out);
	for (k = 0; k < MP_LIB_KINDS; k++) {
		out[k] += news_kept[k];
		news_kept[k] = 0;
	}
	pthread_mutex_unlock(&news_lock);
}

static void phase_live(void)
{
	int news[MP_LIB_KINDS];
	mp_lib_item it, f1, f2;
	uint32_t g, probes;
	char p[2048];
	int64_t sz;
	pthread_t reader, taker;

	mkdirs("video/Serien/Staffel 1");
	mkdirs("video/Serien/Staffel 2");
	mkdirs("audio");
	mkdirs("bilder");
	put_media("video/Alt 1.mkv", "mkv_dense.mkv", T0 + 1);
	put_fake("video/Alt 2.mkv", 3000, T0 + 2);
	put_fake("video/Zebra.ivf", 3100, T0 + 3);
	put_fake("video/Serien/Staffel 1/E1.mkv", 3200, T0 + 4);
	put_fake("video/Serien/Staffel 2/E1.mkv", 3300, T0 + 5);
	put_media("audio/a.opus", "audio/op_st64_60.opus", T0 + 6);
	put_fake("bilder/p.jpg", 3400, T0 + 7);
	if (pthread_create(&reader, NULL, hammer, NULL) != 0 || pthread_create(&taker, NULL, news_reader, NULL) != 0)
		fatal("no second reader thread");
	start();
	wait_first();
	wait_probed();
	take_news(news);
	CHECK(!news[0] && !news[1] && !news[2], "news after the first look: %d %d %d", news[0], news[1], news[2]);

	/* 1. a file added: listed when the next look is done, probed when the one after is */
	g = mp_library_generation();
	put_media("video/Neu 1.mkv", "mkv_dense.mkv", 0);
	after_looks(2);
	CHECK(item("video/Neu 1.mkv", &it) && it.is_new && it.size == size_of("video/Neu 1.mkv"),
	      "Neu 1.mkv added: listed %d, new %d", item("video/Neu 1.mkv", NULL), it.is_new);
	CHECK(mp_library_generation() != g, "the generation did not change with a file added");
	CHECK(new_count(MP_LIB_VIDEO) == 1, "video: %d new, want 1", new_count(MP_LIB_VIDEO));
	after_looks(1);
	expect_probe("video/Neu 1.mkv");

	/* 2. one added in a folder: the folders above are new */
	put_fake("video/Serien/Staffel 2/E2.mkv", 3500, 0);
	after_looks(2);
	CHECK(item("video/Serien/Staffel 2/E2.mkv", &it) && it.is_new, "Staffel 2/E2.mkv added");
	CHECK(item("video/Serien", &it) && it.is_new && it.files == 3 && it.size == 3200 + 3300 + 3500,
	      "Serien: new %d, %d files, %lld bytes", it.is_new, it.files, (long long)it.size);
	CHECK(item("video/Serien/Staffel 2", &it) && it.is_new && it.files == 2, "Staffel 2: new %d, %d files", it.is_new,
	      it.files);
	CHECK(item("video/Serien/Staffel 1", &it) && !it.is_new, "Staffel 1 new without a new file");
	after_looks(1);
	CHECK(item("video/Serien/Staffel 2/E2.mkv", &it) && it.probed, "E2.mkv not probed within two looks");

	/* 3. a file changed: its size (Alt 2.mkv, no media file, becomes a real one) */
	probes = ti().probes;
	g = mp_library_generation();
	full(p, sizeof(p), "video/Alt 2.mkv");
	unlink(p);
	put_media("video/Alt 2.mkv", "mkv_hevc_opus.mkv", T0 + 50);
	after_looks(2);
	CHECK(item("video/Alt 2.mkv", &it) && it.size == size_of("video/Alt 2.mkv") && it.mtime == T0 + 50,
	      "Alt 2.mkv changed: size %lld mtime %lld", (long long)it.size, (long long)it.mtime);
	CHECK(mp_library_generation() != g, "the generation did not change with a file changed");
	after_looks(1);
	expect_probe("video/Alt 2.mkv");
	CHECK(item("video/Alt 2.mkv", &it) && !strcmp(it.info.vcodec, "HEVC") && it.playable,
	      "Alt 2.mkv changed: %s playable %d", it.info.vcodec, it.playable);
	CHECK(!it.is_new, "a changed file became new");

	/* its mtime alone: probed again; an unchanged file never */
	set_mtime("video/Alt 1.mkv", T0 + 60);
	after_looks(3);
	CHECK(item("video/Alt 1.mkv", &it) && it.mtime == T0 + 60 && it.probed, "Alt 1.mkv touched: mtime %lld probed %d",
	      (long long)it.mtime, it.probed);
	CHECK(ti().probes == probes + 2, "%u probes for two files changed, want 2", ti().probes - probes);
	probes = ti().probes;
	after_looks(4);
	CHECK(ti().probes == probes, "%u probes of an unchanged tree", ti().probes - probes);

	/* 4. removed */
	g = mp_library_generation();
	sz = kind_files(MP_LIB_VIDEO);
	remove_rel("video/Zebra.ivf");
	after_looks(2);
	CHECK(!item("video/Zebra.ivf", NULL), "Zebra.ivf removed, still listed");
	CHECK(kind_files(MP_LIB_VIDEO) == sz - 1, "video: %d files, want %lld", kind_files(MP_LIB_VIDEO), (long long)sz - 1);
	CHECK(mp_library_generation() != g, "the generation did not change with a file removed");
	{
		const int n = mp_library_recent(MP_LIB_VIDEO, items, MAXITEMS);
		int i;

		for (i = 0; i < n; i++)
			CHECK(strcmp(items[i].name, "Zebra.ivf"), "Zebra.ivf in recent after its removal");
	}

	/* 5. a folder added with two files, one removed with its file */
	mkdirs("video/Neue Staffel");
	put_fake("video/Neue Staffel/N1.mkv", 3600, 0);
	put_fake("video/Neue Staffel/N2.mkv", 3700, 0);
	put_fake("audio/neu.mp3", 3800, 0);
	put_fake("bilder/neu.png", 3900, 0);
	remove_rel("video/Serien/Staffel 1");
	after_looks(2);
	CHECK(item("video/Neue Staffel", &it) && it.is_dir && it.is_new && it.files == 2 && it.size == 7300,
	      "Neue Staffel: folder %d new %d files %d size %lld", it.is_dir, it.is_new, it.files, (long long)it.size);
	CHECK(!item("video/Serien/Staffel 1", NULL) && !item("video/Serien/Staffel 1/E1.mkv", NULL),
	      "Staffel 1 removed, still listed");
	CHECK(item("video/Serien", &it) && it.files == 2, "Serien: %d files after Staffel 1 went", it.files);
	take_news(news);
	CHECK(news[0] == 4 && news[1] == 1 && news[2] == 1, "news: %d videos, %d sounds, %d pictures - want 4, 1, 1",
	      news[0], news[1], news[2]);
	take_news(news);
	CHECK(!news[0] && !news[1] && !news[2], "news again: %d %d %d", news[0], news[1], news[2]);

	/* 5b. left out: a line break in a name, a path longer than an item holds; a file replaced by a folder of its name */
	{
		char dir200[256], name190[256], rel[700];

		memset(dir200, 'L', 200);
		dir200[200] = 0;
		memset(name190, 'n', 190);
		name190[190] = 0;
		put_fake("video/zwei\nZeilen.mkv", 490, 0);
		pathf(rel, sizeof(rel), "video/%s", dir200);
		mkdirs(rel);
		pathf(rel, sizeof(rel), "video/%s/kurz.mkv", dir200);
		put_fake(rel, 500, 0);
		pathf(rel, sizeof(rel), "video/%s/%s.mkv", dir200, name190);
		put_fake(rel, 510, 0);
		put_fake("video/Typ.mkv", 520, 0);
		after_looks(2);
		CHECK(!item("video/zwei\nZeilen.mkv", NULL), "a name with a line break is listed");
		pathf(rel, sizeof(rel), "video/%s/kurz.mkv", dir200);
		CHECK(item(rel, &it) && strlen(it.rel) == 209, "a path of 209 characters is not listed");
		pathf(rel, sizeof(rel), "video/%s/%s.mkv", dir200, name190);
		CHECK(!item(rel, NULL), "a path of 395 characters (an item holds 383) is listed");
		CHECK(item("video/Typ.mkv", &it) && !it.is_dir && it.size == 520, "Typ.mkv (a file) not listed");
		remove_rel("video/Typ.mkv");
		mkdirs("video/Typ.mkv");
		put_fake("video/Typ.mkv/innen.mkv", 530, 0);
		after_looks(2);
		CHECK(item("video/Typ.mkv", &it) && it.is_dir && it.files == 1 && it.size == 530,
		      "Typ.mkv replaced by a folder: listed %d, folder %d, %d files", item("video/Typ.mkv", NULL), it.is_dir,
		      it.files);
		CHECK(item("video/Typ.mkv/innen.mkv", NULL), "Typ.mkv/innen.mkv not listed");
		take_news(news);
		CHECK(news[0] == 3 && !news[1] && !news[2], "news: %d %d %d - want 3 (kurz.mkv, Typ.mkv, innen.mkv), 0, 0",
		      news[0], news[1], news[2]);
		pathf(rel, sizeof(rel), "%s/video/%s/kurz.mkv", LIB, dir200);
		mp_library_opened(rel);
		full(rel, sizeof(rel), "video/Typ.mkv/innen.mkv");
		mp_library_opened(rel);
	}

	/* 6. opened: not new at once, the folders above with it, kept in library.seen */
	g = mp_library_generation();
	full(p, sizeof(p), "video/Neu 1.mkv");
	mp_library_opened(p);
	CHECK(item("video/Neu 1.mkv", &it) && !it.is_new, "Neu 1.mkv opened, still new");
	CHECK(mp_library_generation() != g, "the generation did not change with a file opened");
	full(p, sizeof(p), "video/Serien/Staffel 2/E2.mkv");
	mp_library_opened(p);
	CHECK(item("video/Serien", &f1) && !f1.is_new && item("video/Serien/Staffel 2", &f2) && !f2.is_new,
	      "the folders of the opened file still new: Serien %d, Staffel 2 %d", f1.is_new, f2.is_new);
	full(p, sizeof(p), "video/Neue Staffel/N1.mkv");
	CHECK(item("video/Neue Staffel", &it) && it.is_new, "Neue Staffel not new");
	CHECK(new_count(MP_LIB_VIDEO) == 2, "video: %d new after two opened, want 2 (N1, N2)", new_count(MP_LIB_VIDEO));
	mp_library_opened("/elsewhere/video/x.mkv");
	mp_library_opened("");
	after_looks(2);
	CHECK(seen_has_line("video/Neu 1.mkv") && seen_has_line("video/Serien/Staffel 2/E2.mkv"),
	      "the opened files are not in library.seen");
	CHECK(seen_has_line("video/Alt 1.mkv") && seen_has_line("bilder/p.jpg"), "the first start's files are not in library.seen");
	CHECK(!seen_has_line("video/Neue Staffel/N1.mkv"), "a file not opened is in library.seen");
	CHECK(!seen_has_line("video/Zebra.ivf") && !seen_has_line("video/Serien/Staffel 1/E1.mkv"),
	      "library.seen keeps the paths of files that are gone");
	stop_and_count();

	/* 7. a restart: what was added and not opened is still new; nothing is news */
	start();
	wait_first();
	CHECK(item("video/Alt 1.mkv", &it) && !it.is_new, "Alt 1.mkv new after the restart");
	CHECK(item("video/Neu 1.mkv", &it) && !it.is_new, "Neu 1.mkv (opened) new after the restart");
	CHECK(item("video/Serien/Staffel 2/E2.mkv", &it) && !it.is_new, "E2.mkv (opened) new after the restart");
	CHECK(item("video/Neue Staffel/N1.mkv", &it) && it.is_new, "N1.mkv (not opened) not new after the restart");
	CHECK(item("video/Neue Staffel/N2.mkv", &it) && it.is_new, "N2.mkv (not opened) not new after the restart");
	CHECK(item("audio/neu.mp3", &it) && it.is_new, "neu.mp3 not new after the restart");
	CHECK(item("bilder/neu.png", &it) && it.is_new, "neu.png not new after the restart");
	CHECK(item("video/Neue Staffel", &it) && it.is_new, "Neue Staffel not new after the restart");
	CHECK(new_count(MP_LIB_VIDEO) == 2 && new_count(MP_LIB_AUDIO) == 1 && new_count(MP_LIB_PICTURES) == 1,
	      "new after the restart: %d %d %d, want 2 1 1", new_count(0), new_count(1), new_count(2));
	after_looks(2);
	take_news(news);
	CHECK(!news[0] && !news[1] && !news[2], "news after the restart: %d %d %d", news[0], news[1], news[2]);
	stop_and_count();
	__atomic_store_n(&hammer_stop, 1, __ATOMIC_RELEASE);
	__atomic_store_n(&news_stop, 1, __ATOMIC_RELEASE);
	pthread_join(reader, NULL);
	pthread_join(taker, NULL);
	CHECK(hammer_calls > 100, "the second reader made only %ld rounds", hammer_calls);
	CHECK(news_calls > 100, "the third caller took the news only %ld times", news_calls);
	printf("live: the second reader made %ld rounds of every getter, the third took the news %ld times\n",
	       hammer_calls, news_calls);
}

/* ---- grow --------------------------------------------------------------------------------------------------------- */

static void phase_grow(void)
{
	static const char *const rel = "video/Gross.mkv";
	char src[2048];
	uint8_t *data;
	size_t len, done, part;
	uint32_t probes;
	mp_lib_item it;
	int step = 0, raced = 0;
	FILE *f;

	mkdirs("video");
	mkdirs("audio");
	mkdirs("bilder");
	put_fake("video/Fertig.mkv", 500, T0);
	pathf(src, sizeof(src), "%s/mkv_dense.mkv", MEDIA);
	if (!(f = fopen(src, "rb")))
		fatal("no %s", src);
	fseek(f, 0, SEEK_END);
	len = (size_t)ftell(f);
	fseek(f, 0, SEEK_SET);
	if (!(data = malloc(len)) || fread(data, 1, len, f) != len)
		fatal("reading %s", src);
	fclose(f);
	lib_test_interval(300);               /* (time enough between two looks to write the next part) */
	start();
	wait_first();
	wait_probed();
	probes = ti().probes;
	part = len / 6;
	append_bytes(rel, data, part);
	done = part;
	while (done < len) {
		/* a look that began after the last part was written is over (it saw that size); the next part right away,
		   before the next look begins: no two looks in a row see the same size */
		const uint32_t s = ti().looks_started;
		const size_t k = len - done < part ? len - done : part;

		wait_done(s + 1);
		step++;
		CHECK(item(rel, &it) && !it.probed && !it.info.format[0] && it.size == (int64_t)done,
		      "the growing file at step %d: listed %d, probed %d, %lld bytes of %lld", step, item(rel, NULL), it.probed,
		      (long long)it.size, (long long)done);
		append_bytes(rel, data + done, k);
		done += k;
		if (ti().looks_started != s + 1)
			raced++;                      /* (the next look had begun: it may have seen the size before this part) */
	}
	CHECK(raced == 0, "%d parts were written while a look ran (the test's timing, not the library's)", raced);
	CHECK(ti().probes == probes, "%u probes while the file grew - a growing file must not be probed", ti().probes - probes);
	after_looks(3);
	expect_probe(rel);
	CHECK(item(rel, &it) && it.size == (int64_t)len && it.probed, "Gross.mkv: %lld bytes, probed %d",
	      (long long)it.size, it.probed);
	CHECK(ti().probes == probes + 1, "%u probes for the grown file, want 1", ti().probes - probes);
	free(data);
	stop_and_count();
}

/* ---- hold --------------------------------------------------------------------------------------------------------- */

static void wait_held(int on)
{
	int waited = 0;

	while (ti().held != on) {
		if (waited >= wait_ms) {
			CHECK(0, "the thread is not %s within %d s", on ? "held" : "free", wait_ms / 1000);
			return;
		}
		nap(1);
		waited++;
	}
}

static void phase_hold(void)
{
	lib_test_info a, b;
	mp_lib_item it;
	char rel[64];
	int i, listed = 0;

	mkdirs("video");
	mkdirs("audio");
	mkdirs("bilder");
	put_media("video/A.mkv", "mkv_dense.mkv", T0 + 1);
	put_fake("video/B.mkv", 500, T0 + 2);
	lib_test_interval(300);
	start();
	wait_first();
	wait_probed();
	/* files listed and not probed yet when the hold begins */
	for (i = 1; i <= 5; i++) {
		snprintf(rel, sizeof(rel), "video/h%d.mkv", i);
		put_fake(rel, (size_t)(600 + i), 0);
	}
	/* (held the moment the look that found them has listed them: they wait for their probe) */
	for (i = 0; !listed && i < wait_ms; i++) {
		listed = item("video/h5.mkv", NULL) && item("video/h1.mkv", NULL);
		if (!listed)
			nap(1);
	}
	mp_library_hold(1);
	CHECK(listed, "h1 .. h5 not listed");
	wait_held(1);
	a = ti();
	put_media("video/w.mkv", "mkv_dense.mkv", 0);
	nap(300 * 8);
	b = ti();
	CHECK(b.looks_started == a.looks_started && b.listings == a.listings && b.probes == a.probes,
	      "while held: %u looks, %u listings, %u probes", b.looks_started - a.looks_started, b.listings - a.listings,
	      b.probes - a.probes);
	CHECK(!item("video/w.mkv", NULL), "a file added while held is listed");
	for (i = 1; i <= 5; i++) {
		snprintf(rel, sizeof(rel), "video/h%d.mkv", i);
		CHECK(item(rel, &it) && !it.probed, "%s probed while held", rel);
	}
	mp_library_hold(0);
	wait_held(0);
	after_looks(2);
	CHECK(item("video/w.mkv", NULL), "w.mkv not listed after the hold");
	for (i = 1; i <= 5; i++) {
		snprintf(rel, sizeof(rel), "video/h%d.mkv", i);
		CHECK(item(rel, &it) && it.probed, "%s not probed after the hold", rel);
	}
	after_looks(1);
	expect_probe("video/w.mkv");
	stop_and_count();

	/* held from the start: the folders are made, but no look until the release */
	mp_library_hold(1);
	a = ti();
	start();
	wait_held(1);
	nap(300 * 5);
	b = ti();
	CHECK(b.looks_started == a.looks_started && b.listings == a.listings, "held from the start: %u looks, %u listings",
	      b.looks_started - a.looks_started, b.listings - a.listings);
	CHECK(!first_done(), "held from the start: the first look is done");
	CHECK(mp_library_list(MP_LIB_VIDEO, "", items, MAXITEMS) == 0, "held from the start: items listed");
	mp_library_hold(0);
	wait_first();
	CHECK(item("video/w.mkv", NULL) && item("video/A.mkv", NULL), "after the release: not listed");
	stop_and_count();
}

/* ---- pics (leaf 2.7) ----------------------------------------------------------------------------------------------- */

/* a picture's item: probed, as want says, and as mp_image_info_why says for its file */
static void expect_picture(const char *rel, const char *fmt, int w, int h, int shown, const char *reason)
{
	char p[2048], dfmt[16], dwhy[96];
	mp_lib_item it;
	int dw = 0, dh = 0, rc;

	full(p, sizeof(p), rel);
	if (!item(rel, &it)) {
		CHECK(0, "%s is not listed", rel);
		return;
	}
	CHECK(it.probed == 1, "%s: not probed", rel);
	CHECK(!strcmp(it.info.format, fmt) && it.width == w && it.height == h && it.info.width == w &&
	      it.info.height == h && it.playable == shown && it.info.playable == shown && !strcmp(it.info.reason, reason),
	      "%s: %s %dx%d shown %d \"%s\" - want %s %dx%d shown %d \"%s\"", rel, it.info.format, it.width, it.height,
	      it.playable, it.info.reason, fmt, w, h, shown, reason);
	CHECK(!it.info.vcodec[0] && !it.info.acodec[0] && !it.info.has_video && !it.info.duration_us,
	      "%s: a picture with video / sound fields (%s %s)", rel, it.info.vcodec, it.info.acodec);
	rc = mp_image_info_why(p, &dw, &dh, dfmt, (int)sizeof(dfmt), dwhy, (int)sizeof(dwhy));
	CHECK((rc == 0) == (it.playable == 1) && (rc < 0 || (dw == it.width && dh == it.height && !strcmp(dfmt, fmt))) &&
	      (rc == 0 || !strcmp(dwhy, it.info.reason)), "%s: the library's look differs from mp_image_info_why's (%d "
	      "%dx%d %s \"%s\")", rel, rc, dw, dh, dfmt, dwhy);
}

static void phase_pics(void)
{
	static const struct {
		const char *rel, *medium, *fmt;
		int w, h, shown;
		const char *reason;
	} P[] = {
		{ "bilder/Urlaub/Costa Rica.jpg", "images/photo_12mp.jpg", "JPEG", 4000, 3000, 1, "" },
		{ "bilder/Urlaub/Hochformat.jpg", "images/photo_12mp_o6.jpg", "JPEG", 3000, 4000, 1, "" },
		{ "bilder/Transparenz.png", "images/png_rgba_640x480.png", "PNG", 640, 480, 1, "" },
		{ "bilder/Testbild.gif", "images/gif_640x480.gif", "GIF", 640, 480, 1, "" },
		{ "bilder/Skizze.bmp", "images/bmp24_640x480.bmp", "BMP", 640, 480, 1, "" },
		{ "bilder/Diagramm hoch.png", "images/chart_480x640.png", "PNG", 480, 640, 1, "" },
		{ "bilder/Riesig.jpg", "images/jpeg420_9000x9000.jpg", "JPEG", 9000, 9000, 0, "Bild zu gro\xc3\x9f (9000 x 9000; h\xc3\xb6" "chstens 8000 x 8000)" },
		{ "bilder/Kaputt.jpg", "images/trunc_hdr.jpg", "", 0, 0, 0, "Bild ist besch\xc3\xa4" "digt" },
		{ "bilder/Notiz.jpg", "images/text.jpg", "", 0, 0, 0, "kein Bild" },
		{ "bilder/Leer.png", "images/zero.jpg", "", 0, 0, 0, "Datei ist leer" },
	};
	const int np = (int)(sizeof(P) / sizeof(P[0]));
	mp_lib_item it;
	int i, n, with_size = 0;

	mkdirs("video");
	mkdirs("audio");
	mkdirs("bilder/Urlaub");
	for (i = 0; i < np; i++)
		put_media(P[i].rel, P[i].medium, T0 + i);
	start();
	wait_first();
	wait_probed();
	for (i = 0; i < np; i++)
		expect_picture(P[i].rel, P[i].fmt, P[i].w, P[i].h, P[i].shown, P[i].reason);
	/* the lists' copies carry the size: the gallery's chips */
	n = mp_library_list(MP_LIB_PICTURES, "Urlaub", items, MAXITEMS);
	for (i = 0; i < n; i++)
		with_size += items[i].width > 0 && items[i].height > 0 && items[i].probed;
	CHECK(n == 2 && with_size == 2, "Urlaub: %d listed, %d with their size", n, with_size);
	CHECK(kind_files(MP_LIB_PICTURES) == np, "pictures: %d files, want %d", kind_files(MP_LIB_PICTURES), np);

	/* copied in while it runs: listed, then probed with its size */
	mkdirs("bilder/Neu");
	put_media("bilder/Neu/Sp\xc3\xa4ter.jpg", "images/photo_12mp_o6.jpg", 0);
	after_looks(2);
	CHECK(item("bilder/Neu/Sp\xc3\xa4ter.jpg", &it), "a picture copied in is not listed after two looks");
	after_looks(3);
	expect_picture("bilder/Neu/Sp\xc3\xa4ter.jpg", "JPEG", 3000, 4000, 1, "");
	/* replaced by another picture (its size and mtime change): probed again */
	put_media("bilder/Transparenz.png", "images/chart_480x640.png", T0 + 500);
	after_looks(3);
	expect_picture("bilder/Transparenz.png", "PNG", 480, 640, 1, "");
	stop_and_count();
}

/* ---- big ---------------------------------------------------------------------------------------------------------- */

static void phase_big(void)
{
	static const struct {
		const char *dir, *fmt;
		int folders;
	} plan[] = {
		{ "video", "video/Ordner %02d/Film %03d.mkv", 15 },
		{ "audio", "audio/Album %02d/Lied %03d.opus", 10 },
		{ "bilder", "bilder/Ordner %02d/IMG_%03d.jpg", 5 },
	};
	char rel[256];
	int64_t us[9], median;
	uint32_t probes, g;
	mp_lib_stats st;
	int k, i, j, n;

	for (k = 0; k < 3; k++) {
		mkdirs(plan[k].dir);
		for (i = 0; i < plan[k].folders; i++) {
			snprintf(rel, sizeof(rel), plan[k].fmt, i, 0);
			*strrchr(rel, '/') = 0;
			mkdirs(rel);
			for (j = 0; j < 100; j++) {
				snprintf(rel, sizeof(rel), plan[k].fmt, i, j);
				put_fake(rel, 16, T0 + i * 100 + j);
			}
		}
	}
	/* the looks' work is timed with the thread at the reader's priority: on a Mac busy with other work a thread of
	   MP_PRIO_LOW (QoS "utility") waits for the others - its wall time would time the scheduler, not the look */
	lib_test_prio(MP_PRIO_READER);
	start();
	wait_first();
	wait_probed();
	after_looks(2);
	probes = ti().probes;
	g = mp_library_generation();
	for (i = 0; i < 9; i++) {
		lib_test_info t;
		int64_t v;

		wait_done(ti().looks_done + 1);
		t = ti();
		CHECK(t.listings_last == 33, "a look of the unchanged tree: %u listings, want 33 (one a folder)", t.listings_last);
		CHECK(t.changed_last == 0, "a look of the unchanged tree compared %u folders again", t.changed_last);
		for (v = t.look_us_last, j = i; j > 0 && us[j - 1] > v; j--)   /* (sorted as they come) */
			us[j] = us[j - 1];
		us[j] = v;
	}
	median = us[4];
	CHECK(ti().probes == probes, "%u probes in looks of the unchanged tree", ti().probes - probes);
	CHECK(mp_library_generation() == g, "the generation changed in looks of the unchanged tree");
	printf("big: 3000 files in 33 folders - a look of the unchanged tree %.2f ms (median of 9 looks; %.2f .. %.2f), 33 "
	       "listings\n", median / 1000.0, us[0] / 1000.0, us[8] / 1000.0);
	if (timing)
		CHECK(median < 50000, "a look of 3000 unchanged files took %.2f ms (the median of 9; limit 50)", median / 1000.0);
	for (k = 0; k < MP_LIB_KINDS; k++) {
		mp_library_stats(k, &st);
		CHECK(st.files == plan[k].folders * 100 && st.folders == plan[k].folders && !st.truncated,
		      "%s: %d files, %d folders, truncated %d - want %d, %d, 0", plan[k].dir, st.files, st.folders, st.truncated,
		      plan[k].folders * 100, plan[k].folders);
	}

	/* more than MP_LIB_MAX items in a kind: 500 + 5 folders + Viele + 3650 = 4156, there at once (made while the
	   library is held: a listing taken while files are being made is no snapshot - which of them fill the last room
	   would depend on the timing) */
	mp_library_hold(1);
	wait_held(1);
	mkdirs("bilder/Viele");
	for (j = 0; j < 3650; j++) {
		snprintf(rel, sizeof(rel), "bilder/Viele/Bild %04d.png", j);
		put_fake(rel, 8, T0 + 10000 + j);
	}
	mp_library_hold(0);
	after_looks(2);
	mp_library_stats(MP_LIB_PICTURES, &st);
	CHECK(st.truncated && st.files + st.folders == MP_LIB_MAX, "pictures: %d files + %d folders, truncated %d - want %d, 1",
	      st.files, st.folders, st.truncated, MP_LIB_MAX);
	n = mp_library_list(MP_LIB_PICTURES, "Viele", items, MAXITEMS);
	CHECK(n == MP_LIB_MAX - 506, "Viele: %d listed, want %d", n, MP_LIB_MAX - 506);
	CHECK(n > 0 && !strcmp(items[n - 1].name, "Bild 3589.png"), "Viele's last listed: %s, want Bild 3589.png",
	      n > 0 ? items[n - 1].name : "-");
	/* room again (another folder removed): every picture listed */
	remove_rel("bilder/Ordner 00");
	after_looks(3);
	mp_library_stats(MP_LIB_PICTURES, &st);
	n = mp_library_list(MP_LIB_PICTURES, "Viele", items, MAXITEMS);
	CHECK(!st.truncated && st.files == 400 + 3650 && n == 3650, "after room was made: truncated %d, %d files, %d in Viele",
	      st.truncated, st.files, n);

	/* a folder with more entries than a listing holds (8192), there at once (made while the library is held): read in
	   part - what it holds is listed, nothing goes from look to look, the kind is marked truncated; gone again: not
	   truncated */
	mp_library_hold(1);
	wait_held(1);
	mkdirs("video/Riesig");
	for (j = 0; j < 8200; j++) {
		snprintf(rel, sizeof(rel), j % 164 == 0 ? "video/Riesig/Film %04d.mkv" : "video/Riesig/notiz %04d.txt", j);
		put_fake(rel, 4, T0 + 20000 + j);
	}
	mp_library_hold(0);
	after_looks(2);
	mp_library_stats(MP_LIB_VIDEO, &st);
	n = mp_library_list(MP_LIB_VIDEO, "Riesig", items, MAXITEMS);
	CHECK(st.truncated && n >= 1 && n <= 50, "a folder of 8200 entries: truncated %d, %d of its 50 films listed",
	      st.truncated, n);
	after_looks(3);
	CHECK(mp_library_list(MP_LIB_VIDEO, "Riesig", items, MAXITEMS) == n, "the folder read in part: %d films, then %d",
	      n, mp_library_list(MP_LIB_VIDEO, "Riesig", items, MAXITEMS));
	remove_rel("video/Riesig");
	after_looks(2);
	mp_library_stats(MP_LIB_VIDEO, &st);
	CHECK(!st.truncated && st.files == 1500 && !item("video/Riesig", NULL), "Riesig gone: truncated %d, %d files",
	      st.truncated, st.files);

	/* a folder that grows past what a listing holds after all its films are listed: the look that reads it in part
	   finds nothing new, and still the kind is marked truncated; back under 8192 entries: not truncated. The folder's
	   own time is put back after each change (a FAT32 disk's folder often keeps it): its parent's listing then sees
	   it unchanged however the changes fall on the clock's seconds - only the read in part can mark the kind */
	mp_library_hold(1);
	wait_held(1);
	mkdirs("video/Wachsend");
	for (j = 0; j < 8100; j++) {
		snprintf(rel, sizeof(rel), j % 164 == 0 ? "video/Wachsend/Film %04d.mkv" : "video/Wachsend/notiz %04d.txt", j);
		put_fake(rel, 4, T0 + 30000 + j);
	}
	set_mtime("video/Wachsend", T0 + 39000);
	mp_library_hold(0);
	after_looks(2);
	mp_library_stats(MP_LIB_VIDEO, &st);
	n = mp_library_list(MP_LIB_VIDEO, "Wachsend", items, MAXITEMS);
	CHECK(!st.truncated && n == 50, "a folder of 8100 entries: truncated %d, %d of its 50 films listed", st.truncated, n);
	mp_library_hold(1);
	wait_held(1);
	for (j = 8100; j < 8200; j++) {
		snprintf(rel, sizeof(rel), "video/Wachsend/notiz %04d.txt", j);
		put_fake(rel, 4, T0 + 30000 + j);
	}
	set_mtime("video/Wachsend", T0 + 39000);
	mp_library_hold(0);
	after_looks(2);
	mp_library_stats(MP_LIB_VIDEO, &st);
	n = mp_library_list(MP_LIB_VIDEO, "Wachsend", items, MAXITEMS);
	CHECK(st.truncated && n == 50, "the folder grown to 8200 entries: truncated %d, %d of its 50 films listed",
	      st.truncated, n);
	mp_library_hold(1);
	wait_held(1);
	for (j = 8100; j < 8200; j++) {
		snprintf(rel, sizeof(rel), "video/Wachsend/notiz %04d.txt", j);
		remove_rel(rel);
	}
	set_mtime("video/Wachsend", T0 + 39000);
	mp_library_hold(0);
	after_looks(2);
	mp_library_stats(MP_LIB_VIDEO, &st);
	n = mp_library_list(MP_LIB_VIDEO, "Wachsend", items, MAXITEMS);
	CHECK(!st.truncated && n == 50, "the folder back at 8100 entries: truncated %d, %d of its 50 films listed",
	      st.truncated, n);
	remove_rel("video/Wachsend");
	after_looks(2);
	mp_library_stats(MP_LIB_VIDEO, &st);
	CHECK(!st.truncated && st.files == 1500, "Wachsend gone: truncated %d, %d files", st.truncated, st.files);
	stop_and_count();
}

/* ---- seen --------------------------------------------------------------------------------------------------------- */

static void phase_seen(void)
{
	static const char crlf[] = SEEN_HEADER "\r\nvideo/a.mkv\r\n# a comment\r\n\r\nvideo/c\0.mkv\nvideo/b.mkv";
	char p[2048], tmp[2048], *t;
	mp_lib_item it;
	size_t len;

	mkdirs("video");
	mkdirs("audio");
	mkdirs("bilder");
	put_fake("video/a.mkv", 100, T0 + 1);
	put_fake("video/b.mkv", 100, T0 + 2);
	put_fake("video/c.mkv", 100, T0 + 3);
	put_fake("video/d.mkv", 100, T0 + 4);
	if (mkdir(DATA, 0755) != 0 && errno != EEXIST)
		fatal("mkdir %s", DATA);
	pathf(p, sizeof(p), "%s/library.seen", DATA);
	pathf(tmp, sizeof(tmp), "%s/library.seen.tmp", DATA);

	/* CRLF, a comment, an empty line, a line with a NUL, no newline at the end */
	write_text(p, crlf, sizeof(crlf) - 1);
	start();
	wait_first();
	CHECK(item("video/a.mkv", &it) && !it.is_new, "a.mkv (seen, CRLF) new");
	CHECK(item("video/b.mkv", &it) && !it.is_new, "b.mkv (seen, last line without newline) new");
	CHECK(item("video/c.mkv", &it) && it.is_new, "c.mkv (only on the line with a NUL) not new");
	CHECK(item("video/d.mkv", &it) && it.is_new, "d.mkv (not seen) not new");
	stop_and_count();

	/* only the ".tmp" of a write cut short */
	unlink(p);
	write_text(tmp, SEEN_HEADER "\nvideo/c.mkv\n", strlen(SEEN_HEADER "\nvideo/c.mkv\n"));
	start();
	wait_first();
	CHECK(item("video/c.mkv", &it) && !it.is_new, "c.mkv (in the .tmp only) new");
	CHECK(item("video/a.mkv", &it) && it.is_new, "a.mkv (not in the .tmp) not new");
	stop_and_count();
	unlink(tmp);

	/* no header: taken as the first start - no new marks, the file written anew with every file */
	write_text(p, "garbage\nvideo/d.mkv\n", strlen("garbage\nvideo/d.mkv\n"));
	start();
	wait_first();
	CHECK(item("video/a.mkv", &it) && !it.is_new && item("video/d.mkv", &it) && !it.is_new,
	      "a file without the header: new marks");
	after_looks(2);
	t = read_text(p, &len);
	CHECK(t && !strcmp(t, SEEN_HEADER "\nvideo/a.mkv\nvideo/b.mkv\nvideo/c.mkv\nvideo/d.mkv\n"),
	      "the seen file written anew: \"%s\"", t ? t : "(none)");
	free(t);

	/* gone paths dropped at the next write */
	remove_rel("video/b.mkv");
	put_fake("video/e.mkv", 100, T0 + 5);
	after_looks(2);
	full(p, sizeof(p), "video/e.mkv");
	mp_library_opened(p);
	after_looks(2);
	pathf(p, sizeof(p), "%s/library.seen", DATA);
	t = read_text(p, &len);
	CHECK(t && !strcmp(t, SEEN_HEADER "\nvideo/a.mkv\nvideo/c.mkv\nvideo/d.mkv\nvideo/e.mkv\n"),
	      "the seen file after b.mkv went and e.mkv was opened: \"%s\"", t ? t : "(none)");
	free(t);
	CHECK(access(tmp, F_OK) != 0, "a .tmp is left beside the seen file");
	stop_and_count();
}

/* ---- pace --------------------------------------------------------------------------------------------------------- */

static void phase_pace(void)
{
	int64_t at[5];
	uint32_t s;
	int i;

	mkdirs("video");
	mkdirs("audio");
	mkdirs("bilder");
	put_fake("video/a.mkv", 100, T0 + 1);
	lib_test_interval(0);
	start();
	wait_first();
	for (i = 0; i < 5; i++) {
		s = ti().looks_started;
		while (ti().looks_started == s)
			nap(1);
		at[i] = mp_time_us();
	}
	/* never sooner than MP_LIB_SCAN_MS (the 2 ms: this loop's polling); later by the Mac's timer coalescing, which
	   wakes a thread of MP_PRIO_LOW (QoS "utility") up to some 150 ms late - the PS3's lv2 timers do not */
	for (i = 1; i < 5; i++) {
		const int64_t ms = (at[i] - at[i - 1]) / 1000;

		CHECK(ms >= MP_LIB_SCAN_MS - 2 && ms <= MP_LIB_SCAN_MS + 400, "looks %lld ms apart, want %d (up to 400 later)",
		      (long long)ms, MP_LIB_SCAN_MS);
	}
	printf("pace: looks %.3f, %.3f, %.3f, %.3f s apart\n", (at[1] - at[0]) / 1e6, (at[2] - at[1]) / 1e6,
	       (at[3] - at[2]) / 1e6, (at[4] - at[3]) / 1e6);
	stop_and_count();
}

/* ===== the run ======================================================================================================= */

int main(int argc, char **argv)
{
	const char *home = getenv("HOME");
	int tree = 1;

	phase = argc > 2 ? argv[2] : "?";
	if (argc < 3)
		fatal("usage: lib_test DIR PHASE [notiming]");
	if (argc > 3 && !strcmp(argv[3], "notiming"))
		timing = 0;
	if (getenv("LIBTEST_WAIT_MS") && atoi(getenv("LIBTEST_WAIT_MS")) > 0)
		wait_ms = atoi(getenv("LIBTEST_WAIT_MS"));
	if (!strstr(argv[1], "/tee-player-libtest/"))
		fatal("DIR must lie under ~/Library/Caches/tee-player-libtest (it is emptied)");
	if (!home)
		fatal("no HOME");
	pathf(dir_run, sizeof(dir_run), "%s", argv[1]);
	pathf(LIB, sizeof(LIB), "%s/lib/TEE_mediaplayer", dir_run);
	pathf(DATA, sizeof(DATA), "%s/data", dir_run);
	pathf(MEDIA, sizeof(MEDIA), "%s/Library/Caches/tee-player-media", home);
	rm_tree(dir_run);
	{
		char p[2048];
		size_t i;

		pathf(p, sizeof(p), "%s/lib", dir_run);
		for (i = 1; p[i]; i++)            /* (mkdir -p) */
			if (p[i] == '/') {
				p[i] = 0;
				if (mkdir(p, 0755) != 0 && errno != EEXIST)
					fatal("mkdir %s: %s", p, strerror(errno));
				p[i] = '/';
			}
		if (mkdir(p, 0755) != 0)
			fatal("mkdir %s: %s", p, strerror(errno));
	}
	if (!is_folder(MEDIA))
		fatal("no %s (player/tools/media makes the test media)", MEDIA);
	if (!(items = calloc(MAXITEMS, sizeof(mp_lib_item))))
		fatal("no memory");
	if (strcmp(phase, "make") && mkdir(LIB, 0755) != 0)   /* (make: the library makes its root itself) */
		fatal("mkdir %s: %s", LIB, strerror(errno));
	setenv("MP_SIM_LIBRARY", LIB, 1);
	setenv("MP_SIM_DATA", DATA, 1);
	setenv("MP_SIM_REALTIME", "1", 1);
	unsetenv("MP_SIM_SCRIPT");
	if (mp_sim_init(argc, argv) != 0)
		fatal("mp_sim_init");
	lib_test_interval(TEST_MS);
	if (!strcmp(phase, "unit")) {
		phase_unit();
		tree = 0;
	} else if (!strcmp(phase, "make"))
		phase_make();
	else if (!strcmp(phase, "first"))
		phase_first();
	else if (!strcmp(phase, "live"))
		phase_live();
	else if (!strcmp(phase, "grow"))
		phase_grow();
	else if (!strcmp(phase, "hold"))
		phase_hold();
	else if (!strcmp(phase, "big"))
		phase_big();
	else if (!strcmp(phase, "seen"))
		phase_seen();
	else if (!strcmp(phase, "pace"))
		phase_pace();
	else if (!strcmp(phase, "pics"))
		phase_pics();
	else
		fatal("no phase \"%s\"", phase);
	if (tree)
		verify_tree();
	CHECK(lib_live() == 0, "the library holds %lld allocations at the end", (long long)lib_live());
	mp_sim_finish(fails ? "ERROR" : "OK", fails ? 1 : 0);
	free(items);
	{
		int k;

		for (k = 0; k < cman; k++)
			free(man[k].rel);
		free(man);
	}
	if (fails)
		printf("LIBTEST %s FAILED (%d)\n", phase, fails);
	else
		printf("LIBTEST %s OK\n", phase);
	return fails ? 1 : 0;
}
