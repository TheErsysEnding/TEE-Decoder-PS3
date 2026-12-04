/* plat_mac.c - TEE Media Player PS3, the Mac simulator: mp_plat.h with pthreads and POSIX files (leaf 1.5); the
   environment, the virtual clock, the input script and the renderer's hook are described in plat_mac.h.

   A program that links this file without calling mp_sim_init (another part's test) gets the real clock, no script,
   no volumes and the log on stderr - the plain services. */
#include "mp_plat.h"
#include "plat_mac.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/param.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define FRAME_NUM        60000           /* one refresh period: FRAME_DEN / FRAME_NUM s (59.94 Hz) */
#define FRAME_DEN        1001
#define PRESS_US         50000           /* "press": the key's time down */
#define DEAD_ZONE        0.24f           /* the stick's round dead zone, as on the pad */
#define THREAD_STACK_DEF (256 * 1024)    /* as on the PS3 (plat_ps3.c), so that a stack too small shows here too */
#define THREAD_STACK_MIN (64 * 1024)
#define EVENTS           256
#define SHOTS_MAX        64
#define MAX_VOLS         16
#define COMPLAIN_MAX     8
#define HOST_PATH        2048

/* ---- the run's state (lock) -------------------------------------------------------------------------------------- */

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static int realtime = 1;                 /* (without mp_sim_init: the real clock) */
static int initialized;
static pthread_t ui_thread;
static int64_t vclock = MP_SIM_CLOCK_BASE_US;   /* (atomic) the virtual clock */
static int64_t frames, slept_us;
static int64_t rt_first_us, rt_first_frame;     /* the real clock's frame pacing */
static uint64_t real_t0_ns;              /* (atomic) the real clock's start */
static int64_t limit_us = 600 * 1000000LL;
static int clock_base_min = 20 * 60 + 15;
static volatile sig_atomic_t sig_quit;
static int quit_flag, overlay_on, end_reached, limit_logged;
static const char *quit_why = "none";
static int enter_cross = 1;

/* ---- time -------------------------------------------------------------------------------------------------------- */

static int64_t real_us(void)             /* the real clock: microseconds since the first look */
{
	const uint64_t now = clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
	uint64_t t0 = __atomic_load_n(&real_t0_ns, __ATOMIC_ACQUIRE);

	if (!t0) {
		uint64_t want = 0;

		__atomic_compare_exchange_n(&real_t0_ns, &want, now, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE);
		t0 = __atomic_load_n(&real_t0_ns, __ATOMIC_ACQUIRE);
	}
	return (int64_t)((now - t0) / 1000);
}

int64_t mp_time_us(void)
{
	if (realtime)
		return MP_SIM_CLOCK_BASE_US + real_us();
	return __atomic_load_n(&vclock, __ATOMIC_ACQUIRE);
}

static void set_vclock(void)             /* with lock */
{
	const int64_t t = MP_SIM_CLOCK_BASE_US + frames * 1000000LL * FRAME_DEN / FRAME_NUM + slept_us;

	__atomic_store_n(&vclock, t, __ATOMIC_RELEASE);
}

static void real_sleep(int64_t us)
{
	struct timespec ts, rest;

	if (us <= 0) {
		sched_yield();
		return;
	}
	ts.tv_sec = (time_t)(us / 1000000);
	ts.tv_nsec = (long)(us % 1000000) * 1000;
	while (nanosleep(&ts, &rest) != 0 && errno == EINTR)
		ts = rest;
}

static void script_advance(void);

void mp_sleep_us(int64_t us)
{
	if (!realtime && us > 0 && pthread_equal(pthread_self(), ui_thread)) {
		pthread_mutex_lock(&lock);
		slept_us += us;
		set_vclock();
		script_advance();
		pthread_mutex_unlock(&lock);
	}
	real_sleep(us);
}

int mp_clock_local(int *hour, int *minute)
{
	int64_t m;

	if (realtime || !initialized) {
		const time_t now = time(NULL);
		struct tm tm;

		if (!localtime_r(&now, &tm))
			return -1;
		if (hour)
			*hour = tm.tm_hour;
		if (minute)
			*minute = tm.tm_min;
		return 0;
	}
	m = (clock_base_min + (mp_time_us() - MP_SIM_CLOCK_BASE_US) / 60000000) % (24 * 60);
	if (hour)
		*hour = (int)(m / 60);
	if (minute)
		*minute = (int)(m % 60);
	return 0;
}

/* ---- the log ----------------------------------------------------------------------------------------------------- */

static pthread_mutex_t log_lock = PTHREAD_MUTEX_INITIALIZER;
static FILE *log_file;
static int log_ended;

static void log_put(const char *line)
{
	pthread_mutex_lock(&log_lock);
	if (!log_ended) {
		fputs(line, stderr);
		if (log_file) {
			fputs(line, log_file);
			fflush(log_file);
		}
	}
	pthread_mutex_unlock(&log_lock);
}

void mp_log(const char *fmt, ...)
{
	char line[1024];
	const int64_t t = mp_time_us() - MP_SIM_CLOCK_BASE_US;
	va_list ap;
	int n;

	n = snprintf(line, sizeof(line), "[%5lld.%03lld] ", (long long)(t / 1000000), (long long)(t / 1000 % 1000));
	va_start(ap, fmt);
	vsnprintf(line + n, sizeof(line) - (size_t)n - 1, fmt, ap);
	va_end(ap);
	n = (int)strlen(line);
	line[n++] = '\n';
	line[n] = 0;
	log_put(line);
}

static void complain(int *count, const char *what, int rc)
{
	if (++*count <= COMPLAIN_MAX)
		mp_log("plat: %s failed (%s)%s", what, strerror(rc), *count == COMPLAIN_MAX ? " - not logged again" : "");
}

/* ---- threads ----------------------------------------------------------------------------------------------------- */

struct mp_thread {
	pthread_t id;
	void (*fn)(void *arg);
	void *arg;
	char name[64];
};

static void *thread_entry(void *a)
{
	mp_thread *t = a;

	pthread_setname_np(t->name);
	t->fn(t->arg);
	return NULL;
}

mp_thread *mp_thread_start(void (*fn)(void *arg), void *arg, int prio, size_t stack, const char *name)
{
	pthread_attr_t attr;
	mp_thread *t;
	qos_class_t qos;
	size_t size;
	int rc;

	if (!fn || !(t = calloc(1, sizeof(*t))))
		return NULL;
	t->fn = fn;
	t->arg = arg;
	snprintf(t->name, sizeof(t->name), "%s", name && name[0] ? name : "mp_thread");
	size = stack ? stack : THREAD_STACK_DEF;
	if (size < THREAD_STACK_MIN)
		size = THREAD_STACK_MIN;
	size = (size + 0x3FFF) & ~(size_t)0x3FFF;
	qos = prio == MP_PRIO_AUDIO || prio == MP_PRIO_UI ? QOS_CLASS_USER_INTERACTIVE :
	      prio == MP_PRIO_READER ? QOS_CLASS_USER_INITIATED : QOS_CLASS_UTILITY;
	pthread_attr_init(&attr);
	pthread_attr_setstacksize(&attr, size);
	pthread_attr_set_qos_class_np(&attr, qos, 0);
	rc = pthread_create(&t->id, &attr, thread_entry, t);
	pthread_attr_destroy(&attr);
	if (rc != 0) {
		mp_log("plat: thread %s did not start (%s)", t->name, strerror(rc));
		free(t);
		return NULL;
	}
	return t;
}

void mp_thread_join(mp_thread *t)
{
	if (!t)
		return;
	pthread_join(t->id, NULL);
	free(t);
}

/* ---- mutexes and condition variables ----------------------------------------------------------------------------- */

struct mp_mutex {
	pthread_mutex_t m;
};

struct mp_cond {
	pthread_cond_t c;
};

static int mutex_errors, cond_errors;

mp_mutex *mp_mutex_new(void)
{
	pthread_mutexattr_t attr;
	mp_mutex *m = calloc(1, sizeof(*m));

	if (!m)
		return NULL;
	/* error checking: a second lock by the same thread or an unlock by another one is logged (on the PS3, lv2
	   refuses both alike) instead of hanging */
	pthread_mutexattr_init(&attr);
	pthread_mutexattr_settype(&attr, PTHREAD_MUTEX_ERRORCHECK);
	if (pthread_mutex_init(&m->m, &attr) != 0) {
		pthread_mutexattr_destroy(&attr);
		free(m);
		return NULL;
	}
	pthread_mutexattr_destroy(&attr);
	return m;
}

void mp_mutex_lock(mp_mutex *m)
{
	const int rc = pthread_mutex_lock(&m->m);

	if (rc != 0)
		complain(&mutex_errors, "mp_mutex_lock", rc);
}

void mp_mutex_unlock(mp_mutex *m)
{
	const int rc = pthread_mutex_unlock(&m->m);

	if (rc != 0)
		complain(&mutex_errors, "mp_mutex_unlock", rc);
}

void mp_mutex_free(mp_mutex *m)
{
	if (!m)
		return;
	pthread_mutex_destroy(&m->m);
	free(m);
}

mp_cond *mp_cond_new(void)
{
	mp_cond *c = calloc(1, sizeof(*c));

	if (c && pthread_cond_init(&c->c, NULL) != 0) {
		free(c);
		return NULL;
	}
	return c;
}

int mp_cond_wait(mp_cond *c, mp_mutex *m, int64_t timeout_us)
{
	struct timespec ts;
	int rc;

	if (timeout_us == 0)
		return 1;
	if (timeout_us < 0) {
		rc = pthread_cond_wait(&c->c, &m->m);
		if (rc != 0)
			complain(&cond_errors, "mp_cond_wait", rc);
		return 0;
	}
	/* (the real clock, relative: neither the virtual clock nor a change of the Mac's time moves it) */
	ts.tv_sec = (time_t)(timeout_us / 1000000);
	ts.tv_nsec = (long)(timeout_us % 1000000) * 1000;
	rc = pthread_cond_timedwait_relative_np(&c->c, &m->m, &ts);
	if (rc != 0 && rc != ETIMEDOUT)
		complain(&cond_errors, "mp_cond_wait", rc);
	return rc == ETIMEDOUT ? 1 : 0;
}

void mp_cond_signal(mp_cond *c)
{
	pthread_cond_signal(&c->c);
}

void mp_cond_broadcast(mp_cond *c)
{
	pthread_cond_broadcast(&c->c);
}

void mp_cond_free(mp_cond *c)
{
	if (!c)
		return;
	pthread_cond_destroy(&c->c);
	free(c);
}

/* ---- volumes and paths ------------------------------------------------------------------------------------------- */

typedef struct {
	char vpath[64];                      /* what the core sees: /dev_usb000 ... */
	char host[HOST_PATH];                /* the Mac's folder */
	char label[64];
	int kind;
} sim_volume;

static sim_volume vols[MAX_VOLS];
static int nvols;
static char data_dir[HOST_PATH];

const char *mp_sim_host_path(const char *path, char *buf, size_t len)
{
	int i, n;

	if (!path || !buf || !len)
		return NULL;
	for (i = 0; i < nvols; i++) {
		const size_t l = strlen(vols[i].vpath);

		if (!strncmp(path, vols[i].vpath, l) && (path[l] == 0 || path[l] == '/')) {
			n = snprintf(buf, len, "%s%s", vols[i].host, path + l);
			return n >= 0 && (size_t)n < len ? buf : NULL;
		}
	}
	n = snprintf(buf, len, "%s", path);
	return n >= 0 && (size_t)n < len ? buf : NULL;
}

int mp_volumes(mp_volume *out, int max)
{
	int i, n = 0;

	for (i = 0; i < nvols && n < max; i++) {
		struct statfs fs;
		struct stat st;
		mp_volume *v = &out[n];

		if (stat(vols[i].host, &st) != 0 || !S_ISDIR(st.st_mode) || access(vols[i].host, R_OK | X_OK) != 0)
			continue;
		memset(v, 0, sizeof(*v));
		snprintf(v->path, sizeof(v->path), "%s", vols[i].vpath);
		snprintf(v->label, sizeof(v->label), "%s", vols[i].label);
		v->kind = vols[i].kind;
		if (statfs(vols[i].host, &fs) == 0) {
			v->total_bytes = (int64_t)fs.f_blocks * (int64_t)fs.f_bsize;
			v->free_bytes = (int64_t)fs.f_bavail * (int64_t)fs.f_bsize;
		}
		n++;
	}
	return n;
}

static void expand_home(char *out, size_t len, const char *p)
{
	const char *home = getenv("HOME");

	if (p[0] == '~' && (p[1] == '/' || p[1] == 0) && home)
		snprintf(out, len, "%s%s", home, p + 1);
	else
		snprintf(out, len, "%s", p);
}

static void trim(char *s)
{
	size_t n = strlen(s), i = 0;

	while (n > 0 && (s[n - 1] == ' ' || s[n - 1] == '\t' || s[n - 1] == '\r' || s[n - 1] == '\n'))
		s[--n] = 0;
	while (s[i] == ' ' || s[i] == '\t')
		i++;
	if (i)
		memmove(s, s + i, n - i + 1);
}

/* MP_SIM_VOLUMES: "path=label:kind;..." */
static int volumes_setup(void)
{
	const char *env = getenv("MP_SIM_VOLUMES");
	char *list, *item, *save = NULL;
	int counts[3] = { 0, 0, 0 };

	nvols = 0;
	if (!env) {
		char def[HOST_PATH];
		struct stat st;

		expand_home(def, sizeof(def), "~/Library/Caches/tee-player-media");
		if (stat(def, &st) == 0 && S_ISDIR(st.st_mode)) {
			snprintf(vols[0].vpath, sizeof(vols[0].vpath), "/dev_usb000");
			snprintf(vols[0].host, sizeof(vols[0].host), "%s", def);
			snprintf(vols[0].label, sizeof(vols[0].label), "USB 1");
			vols[0].kind = MP_VOL_USB;
			nvols = 1;
		}
		return 0;
	}
	if (!(list = strdup(env)))
		return -1;
	for (item = strtok_r(list, ";", &save); item; item = strtok_r(NULL, ";", &save)) {
		sim_volume *v = &vols[nvols];
		char *eq, *colon, *label = NULL, *kind = NULL;

		trim(item);
		if (!item[0])
			continue;
		if (nvols == MAX_VOLS) {
			fprintf(stderr, "MP_SIM_VOLUMES: more than %d volumes\n", MAX_VOLS);
			free(list);
			return -1;
		}
		if ((eq = strchr(item, '=')) != NULL) {
			*eq = 0;
			label = eq + 1;
			if ((colon = strrchr(label, ':')) != NULL) {
				*colon = 0;
				kind = colon + 1;
				trim(kind);
			}
			trim(label);
		}
		trim(item);
		if (!item[0]) {
			fprintf(stderr, "MP_SIM_VOLUMES: a volume without a path\n");
			free(list);
			return -1;
		}
		memset(v, 0, sizeof(*v));
		expand_home(v->host, sizeof(v->host), item);
		if (!kind || !kind[0] || !strcmp(kind, "usb"))
			v->kind = MP_VOL_USB;
		else if (!strcmp(kind, "hdd"))
			v->kind = MP_VOL_HDD;
		else if (!strcmp(kind, "other"))
			v->kind = MP_VOL_OTHER;
		else {
			fprintf(stderr, "MP_SIM_VOLUMES: kind '%s' of %s is not usb, hdd or other\n", kind, v->host);
			free(list);
			return -1;
		}
		if (v->kind == MP_VOL_USB)
			snprintf(v->vpath, sizeof(v->vpath), "/dev_usb%03d", counts[0]);
		else if (v->kind == MP_VOL_HDD)
			snprintf(v->vpath, sizeof(v->vpath), "/dev_hdd%d", counts[1]);
		else
			snprintf(v->vpath, sizeof(v->vpath), "/dev_sim%d", counts[2]);
		counts[v->kind]++;
		if (label && label[0])
			snprintf(v->label, sizeof(v->label), "%s", label);
		else if (v->kind == MP_VOL_USB)
			snprintf(v->label, sizeof(v->label), "USB %d", counts[0]);
		else if (v->kind == MP_VOL_HDD)
			snprintf(v->label, sizeof(v->label), "Interne Festplatte");
		else {
			const char *b = strrchr(v->host, '/');

			snprintf(v->label, sizeof(v->label), "%s", b && b[1] ? b + 1 : v->host);
		}
		nvols++;
	}
	free(list);
	return 0;
}

int mp_mkdir(const char *path)
{
	struct stat st;
	char host[HOST_PATH];

	/* (a console path on a simulated volume - /dev_hdd0/TEE_mediaplayer/... - is made in its host folder, as the
	   other file functions read it there) */
	if (!path || !path[0] || !mp_sim_host_path(path, host, sizeof(host)))
		return -1;
	if (stat(host, &st) == 0 && S_ISDIR(st.st_mode))
		return 0;
	return mkdir(host, 0777) == 0 || (stat(host, &st) == 0 && S_ISDIR(st.st_mode)) ? 0 : -1;
}

const char *mp_library_root(void)
{
	static char root[1024];
	const char *e = getenv("MP_SIM_LIBRARY"), *d = getenv("MP_SIM_DATA");

	if (e && e[0])
		return e;
	snprintf(root, sizeof(root), "%s/TEE_mediaplayer", d && d[0] ? d : ".");
	return root;
}

const char *mp_data_dir(void)
{
	if (!data_dir[0])
		expand_home(data_dir, sizeof(data_dir), "~/Library/Caches/tee-player-sim");
	return data_dir;
}

static void make_dirs(const char *path)  /* mkdir -p */
{
	char p[HOST_PATH];
	size_t i;

	snprintf(p, sizeof(p), "%s", path);
	for (i = 1; p[i]; i++)
		if (p[i] == '/') {
			p[i] = 0;
			mkdir(p, 0755);
			p[i] = '/';
		}
	mkdir(p, 0755);
}

/* ---- files ------------------------------------------------------------------------------------------------------- */

struct mp_file {
	int fd;
	int64_t pos, size;
};

mp_file *mp_fopen(const char *path)
{
	char host[HOST_PATH];
	struct stat st;
	mp_file *f;
	int fd;

	if (!path || !path[0] || !mp_sim_host_path(path, host, sizeof(host)) || (fd = open(host, O_RDONLY)) < 0)
		return NULL;
	if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || !(f = malloc(sizeof(*f)))) {
		close(fd);
		return NULL;
	}
	f->fd = fd;
	f->pos = 0;
	f->size = (int64_t)st.st_size;
	return f;
}

int64_t mp_fread(mp_file *f, void *buf, int64_t n)
{
	int64_t total = 0;

	if (!f || !buf || n < 0)
		return -1;
	while (total < n) {
		const size_t want = (size_t)(n - total > (1 << 30) ? (1 << 30) : n - total);
		const ssize_t got = read(f->fd, (char *)buf + total, want);

		if (got < 0) {
			if (errno == EINTR)
				continue;
			return total > 0 ? total : -1;
		}
		if (got == 0)
			break;
		total += got;
		f->pos += got;
	}
	return total;
}

int mp_fseek(mp_file *f, int64_t offset)
{
	off_t pos;

	if (!f || offset < 0 || (pos = lseek(f->fd, (off_t)offset, SEEK_SET)) < 0)
		return -1;
	f->pos = (int64_t)pos;
	return 0;
}

int64_t mp_ftell(const mp_file *f)
{
	return f ? f->pos : -1;
}

int64_t mp_fsize(const mp_file *f)
{
	return f ? f->size : -1;
}

void mp_fclose(mp_file *f)
{
	if (!f)
		return;
	close(f->fd);
	free(f);
}

static int64_t load_one(const char *path, void *buf, int64_t max)
{
	mp_file *f = mp_fopen(path);
	int64_t n, size;

	if (!f)
		return -1;
	size = f->size;
	if (size > max) {
		mp_fclose(f);
		return -3;
	}
	n = mp_fread(f, buf, size);
	mp_fclose(f);
	return n == size ? n : -2;
}

/* as on the PS3: the size; -1 absent, -2 a read error, -3 larger than max; "<path>.tmp" when only that is there */
int64_t mp_load_file(const char *path, void *buf, int64_t max)
{
	char tmp[HOST_PATH];
	int64_t n;

	if (!path || !buf || max < 0)
		return -1;
	n = load_one(path, buf, max);
	if (n == -1 && snprintf(tmp, sizeof(tmp), "%s.tmp", path) < (int)sizeof(tmp))
		n = load_one(tmp, buf, max);
	return n;
}

int mp_save_file(const char *path, const void *buf, int64_t size)
{
	char host[HOST_PATH], tmp[HOST_PATH];
	int64_t done = 0;
	int fd, ok = 1;

	if (!path || (!buf && size > 0) || size < 0 || !mp_sim_host_path(path, host, sizeof(host)) ||
	    snprintf(tmp, sizeof(tmp), "%s.tmp", host) >= (int)sizeof(tmp))
		return -1;
	if ((fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0644)) < 0)
		return -1;
	while (ok && done < size) {
		const ssize_t w = write(fd, (const char *)buf + done, (size_t)(size - done));

		if (w < 0 && errno == EINTR)
			continue;
		ok = w > 0;
		if (ok)
			done += w;
	}
	ok = fsync(fd) == 0 && ok;
	ok = close(fd) == 0 && ok;
	if (!ok || rename(tmp, host) != 0) {
		unlink(tmp);
		return -1;
	}
	return 0;
}

int mp_listdir(const char *path, mp_dirent *out, int max)
{
	char host[HOST_PATH];
	struct dirent *e;
	DIR *d;
	int n = 0;

	if (!path || !out || max < 0 || !mp_sim_host_path(path, host, sizeof(host)) || !(d = opendir(host)))
		return -1;
	while (n < max && (e = readdir(d)) != NULL) {
		mp_dirent *o = &out[n];
		const size_t len = strlen(e->d_name);
		struct stat st;

		if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, ".."))
			continue;
		if (len == 0 || len >= MP_NAME_MAX)
			continue;
		memcpy(o->name, e->d_name, len + 1);
		o->is_dir = e->d_type == DT_DIR;
		o->size = 0;
		o->mtime = 0;
		if (fstatat(dirfd(d), e->d_name, &st, 0) == 0) {
			o->is_dir = S_ISDIR(st.st_mode);
			o->size = o->is_dir ? 0 : (int64_t)st.st_size;
			o->mtime = (int64_t)st.st_mtime;
		}
		n++;
	}
	closedir(d);
	return n;
}

/* ---- input and the script ---------------------------------------------------------------------------------------- */

enum { A_KEY, A_STICK, A_SHOT, A_OVERLAY, A_QUIT, A_END };

typedef struct {
	int64_t t;                           /* microseconds from the start */
	int kind;
	int key, on;                         /* A_KEY: key, down; A_OVERLAY: on */
	float x, y;                          /* A_STICK */
	char *path;                          /* A_SHOT */
} action;

static action *acts;
static int nacts, cap_acts, next_act;
static mp_input_event events[EVENTS];
static int ev_head, ev_count, ev_dropped;
static char *shots[SHOTS_MAX];
static int shot_head, shot_count;
static float stick_x, stick_y;

static void ev_push(int key, int down, int64_t t)   /* with lock */
{
	if (ev_count == EVENTS) {
		if (++ev_dropped <= COMPLAIN_MAX)
			mp_log("plat: input events dropped (nobody reads them)");
		return;
	}
	events[(ev_head + ev_count) % EVENTS] = (mp_input_event){ key, down, t };
	ev_count++;
}

static void dead_zone(float *x, float *y)
{
	const float m2 = *x * *x + *y * *y;
	float m, k;

	if (m2 <= DEAD_ZONE * DEAD_ZONE) {
		*x = *y = 0.f;
		return;
	}
	m = sqrtf(m2);
	k = (m > 1.f ? 1.f : m) - DEAD_ZONE;
	k = k / (1.f - DEAD_ZONE) / m;
	*x *= k;
	*y *= k;
	*x = *x < -1.f ? -1.f : *x > 1.f ? 1.f : *x;
	*y = *y < -1.f ? -1.f : *y > 1.f ? 1.f : *y;
}

/* the script's actions whose time has come, in order (with lock) */
static void script_advance(void)
{
	const int64_t now = mp_time_us() - MP_SIM_CLOCK_BASE_US;

	while (next_act < nacts && acts[next_act].t <= now) {
		action *a = &acts[next_act++];

		switch (a->kind) {
		case A_KEY:
			ev_push(a->key, a->on, MP_SIM_CLOCK_BASE_US + a->t);
			break;
		case A_STICK:
			stick_x = a->x;
			stick_y = a->y;
			dead_zone(&stick_x, &stick_y);
			break;
		case A_SHOT:
			if (shot_count < SHOTS_MAX) {
				shots[(shot_head + shot_count) % SHOTS_MAX] = a->path;
				shot_count++;
			} else
				mp_log("plat: too many screenshots due at once - %s left out", a->path);
			break;
		case A_OVERLAY:
			overlay_on = a->on;
			break;
		case A_QUIT:
			if (!quit_flag) {
				quit_flag = 1;
				quit_why = "script";
				mp_log("plat: the script asks the app to end (quit)");
			}
			break;
		case A_END:
			end_reached = 1;
			mp_log("plat: the script's end");
			break;
		}
	}
	if (initialized && !quit_flag && now >= limit_us) {
		quit_flag = 1;
		quit_why = "limit";
		if (!limit_logged++)
			mp_log("plat: MP_SIM_LIMIT_S reached (%lld s) - the app is asked to end", (long long)(limit_us / 1000000));
	}
}

static int add_act(int64_t t, int kind)
{
	if (nacts == cap_acts) {
		const int cap = cap_acts ? cap_acts * 2 : 64;
		action *n = realloc(acts, sizeof(*n) * (size_t)cap);

		if (!n)
			return -1;
		acts = n;
		cap_acts = cap;
	}
	memset(&acts[nacts], 0, sizeof(acts[nacts]));
	acts[nacts].t = t;
	acts[nacts].kind = kind;
	nacts++;
	return 0;
}

static int act_key(int64_t t, int key, int down)
{
	if (add_act(t, A_KEY) != 0)
		return -1;
	acts[nacts - 1].key = key;
	acts[nacts - 1].on = down;
	return 0;
}

static int key_named(const char *s)
{
	static const char *const names[MP_KEY_COUNT] = {
		"up", "down", "left", "right", "ok", "back", "options", "extra", "play", "select",
		"l1", "r1", "l2", "r2", "l3", "r3"
	};
	int k;

	for (k = 0; k < MP_KEY_COUNT; k++)
		if (!strcmp(s, names[k]))
			return k;
	if (!strcmp(s, "cross"))
		return enter_cross ? MP_KEY_OK : MP_KEY_BACK;
	if (!strcmp(s, "circle"))
		return enter_cross ? MP_KEY_BACK : MP_KEY_OK;
	if (!strcmp(s, "triangle"))
		return MP_KEY_OPTIONS;
	if (!strcmp(s, "square"))
		return MP_KEY_EXTRA;
	if (!strcmp(s, "start"))
		return MP_KEY_PLAY;
	return -1;
}

static int parse_ms(const char *s, int64_t *us)
{
	char *end;
	long long v;

	if (!s)
		return -1;
	errno = 0;
	v = strtoll(s, &end, 10);
	if (errno || *end || end == s || v < 0 || v > 24LL * 3600 * 1000)
		return -1;
	*us = (int64_t)v * 1000;
	return 0;
}

static int parse_unit(const char *s, float *f)   /* -1 .. 1 */
{
	char *end;
	float v;

	if (!s)
		return -1;
	v = strtof(s, &end);
	if (*end || end == s || !(v >= -1.f && v <= 1.f))
		return -1;
	*f = v;
	return 0;
}

static int script_load(const char *file)
{
	const char *shot_dir = getenv("MP_SIM_SHOT_DIR");
	char line[HOST_PATH + 64];
	FILE *fp = fopen(file, "r");
	int64_t t = 0;
	int ln = 0;

	if (!fp) {
		fprintf(stderr, "MP_SIM_SCRIPT %s: %s\n", file, strerror(errno));
		return -1;
	}
	while (fgets(line, sizeof(line), fp)) {
		char raw[sizeof(line)], *cmd, *a1, *a2, *a3, *save = NULL, *hash;
		int64_t ms = 0;
		int key = -1, bad = 0;

		ln++;
		if ((hash = strchr(line, '#')) != NULL)
			*hash = 0;
		trim(line);
		if (!line[0])
			continue;
		memcpy(raw, line, strlen(line) + 1);
		cmd = strtok_r(line, " \t", &save);
		a1 = strtok_r(NULL, " \t", &save);
		a2 = strtok_r(NULL, " \t", &save);
		a3 = strtok_r(NULL, " \t", &save);
		if (!strcmp(cmd, "wait")) {
			bad = a2 || parse_ms(a1, &ms) != 0;
			if (!bad)
				t += ms;
		} else if (!strcmp(cmd, "press")) {
			bad = a2 || !a1 || (key = key_named(a1)) < 0;
			if (!bad) {
				bad |= act_key(t, key, 1) != 0;
				bad |= act_key(t + PRESS_US, key, 0) != 0;
				t += PRESS_US;
			}
		} else if (!strcmp(cmd, "hold")) {
			bad = a3 || !a1 || (key = key_named(a1)) < 0 || parse_ms(a2, &ms) != 0;
			if (!bad) {
				bad |= act_key(t, key, 1) != 0;
				bad |= act_key(t + ms, key, 0) != 0;     /* the release, MS later */
				t += ms;
			}
		} else if (!strcmp(cmd, "down") || !strcmp(cmd, "up")) {
			bad = a2 || !a1 || (key = key_named(a1)) < 0;
			if (!bad)
				bad = act_key(t, key, cmd[0] == 'd') != 0;
		} else if (!strcmp(cmd, "stick")) {
			float x = 0.f, y = 0.f;

			bad = a3 || parse_unit(a1, &x) != 0 || parse_unit(a2, &y) != 0 || add_act(t, A_STICK) != 0;
			if (!bad) {
				acts[nacts - 1].x = x;
				acts[nacts - 1].y = y;
			}
		} else if (!strcmp(cmd, "shot")) {
			char path[HOST_PATH];
			char *name = raw + 4;        /* the rest of the line: the name may have blanks */

			trim(name);
			bad = !a1 || !name[0];
			if (!bad) {
				if (name[0] == '/')
					snprintf(path, sizeof(path), "%s", name);
				else
					snprintf(path, sizeof(path), "%s/%s", shot_dir && shot_dir[0] ? shot_dir : ".", name);
				bad = add_act(t, A_SHOT) != 0 || !(acts[nacts - 1].path = strdup(path));
			}
		} else if (!strcmp(cmd, "overlay")) {
			bad = a2 || !a1 || (strcmp(a1, "on") && strcmp(a1, "off")) || add_act(t, A_OVERLAY) != 0;
			if (!bad)
				acts[nacts - 1].on = !strcmp(a1, "on");
		} else if (!strcmp(cmd, "quit")) {
			bad = a1 || add_act(t, A_QUIT) != 0;
		} else if (!strcmp(cmd, "end")) {
			bad = a1 || add_act(t, A_END) != 0;
			if (!bad)
				break;
		} else {
			fprintf(stderr, "MP_SIM_SCRIPT %s:%d: unknown command '%s'\n", file, ln, cmd);
			fclose(fp);
			return -1;
		}
		if (bad) {
			fprintf(stderr, "MP_SIM_SCRIPT %s:%d: '%s' is not right (see plat_mac.h)\n", file, ln, cmd);
			fclose(fp);
			return -1;
		}
	}
	fclose(fp);
	return 0;
}

int mp_input_poll(mp_input_event *ev, int max)
{
	int n = 0;

	pthread_mutex_lock(&lock);
	script_advance();
	while (n < max && ev_count > 0) {
		ev[n++] = events[ev_head];
		ev_head = (ev_head + 1) % EVENTS;
		ev_count--;
	}
	pthread_mutex_unlock(&lock);
	return n;
}

void mp_input_stick(float *x, float *y)
{
	pthread_mutex_lock(&lock);
	script_advance();
	if (x)
		*x = stick_x;
	if (y)
		*y = stick_y;
	pthread_mutex_unlock(&lock);
}

int mp_quit_requested(void)
{
	int q;

	pthread_mutex_lock(&lock);
	script_advance();
	if (sig_quit && !quit_flag) {
		quit_flag = 1;
		quit_why = "signal";
		mp_log("plat: a signal asks the app to end");
	}
	q = quit_flag;
	pthread_mutex_unlock(&lock);
	return q;
}

int mp_overlay_active(void)
{
	int o;

	pthread_mutex_lock(&lock);
	script_advance();
	o = overlay_on;
	pthread_mutex_unlock(&lock);
	return o;
}

static int shot_now, shot_now_n;

void mp_test_shot_now(void)
{
	pthread_mutex_lock(&lock);
	shot_now = 1;
	pthread_mutex_unlock(&lock);
}

void mp_watch(const char *stage)
{
	(void)stage;
}

/* the large blocks: 1 MB aligned from posix_memalign. With MP_SIM_BIG_MB=<n> in the environment (read at every call)
   the blocks alive together stay within n MB - the console's memory, for the tests of what happens when there is no
   more (player/tests/plat/test_reclaim.c: a picture after the player's kept picture block) */
#define BIG_TRACK 256
static struct { void *p; size_t n; } big_live[BIG_TRACK];
static size_t big_bytes;                  /* the blocks alive, counted in big_live */
static pthread_mutex_t big_lock = PTHREAD_MUTEX_INITIALIZER;

void *mp_big_alloc(size_t bytes)
{
	const size_t mb = (size_t)1 << 20;
	const char *lim = getenv("MP_SIM_BIG_MB");
	void *p = NULL;
	int i;

	bytes = (bytes + mb - 1) & ~(mb - 1);
	if (!bytes)
		return NULL;
	pthread_mutex_lock(&big_lock);
	if (lim && lim[0] && big_bytes + bytes > (size_t)strtoul(lim, NULL, 10) * mb) {
		pthread_mutex_unlock(&big_lock);
		return NULL;
	}
	if (posix_memalign(&p, mb, bytes) != 0)
		p = NULL;
	for (i = 0; p && i < BIG_TRACK; i++)
		if (!big_live[i].p) {
			big_live[i].p = p;
			big_live[i].n = bytes;
			big_bytes += bytes;
			break;                        /* (more than BIG_TRACK at once: the rest not counted) */
		}
	pthread_mutex_unlock(&big_lock);
	return p;
}

void mp_big_free(void *p)
{
	int i;

	if (!p)
		return;
	pthread_mutex_lock(&big_lock);
	for (i = 0; i < BIG_TRACK; i++)
		if (big_live[i].p == p) {
			big_bytes -= big_live[i].n;
			big_live[i].p = NULL;
			break;
		}
	pthread_mutex_unlock(&big_lock);
	free(p);
}

const char *mp_test_playlist(void)
{
	const char *p = getenv("MP_SIM_PLAYLIST");

	return p && p[0] ? p : NULL;
}

int mp_test_shot_request(char *path, int len)
{
	int r = 0;

	pthread_mutex_lock(&lock);
	script_advance();
	if (shot_now && path && len > 0) {
		const char *dir = getenv("MP_SIM_SHOT_DIR");

		shot_now = 0;
		snprintf(path, (size_t)len, "%s/test-%03d.png", dir && dir[0] ? dir : ".", ++shot_now_n);
		mp_log("shot: %s", path);
		r = 1;
	} else if (shot_count > 0 && path && len > 0) {
		const char *p = shots[shot_head];

		shot_head = (shot_head + 1) % SHOTS_MAX;
		shot_count--;
		if ((int)strlen(p) < len) {
			memcpy(path, p, strlen(p) + 1);
			mp_log("shot: %s", p);
			r = 1;
		} else
			mp_log("plat: the screenshot path %s is longer than %d bytes - left out", p, len - 1);
	}
	pthread_mutex_unlock(&lock);
	return r;
}

int mp_test_script_done(void)
{
	int d;

	pthread_mutex_lock(&lock);
	script_advance();
	d = end_reached && shot_count == 0;
	pthread_mutex_unlock(&lock);
	return d;
}

/* ---- frames: the renderer's hook --------------------------------------------------------------------------------- */

int64_t mp_sim_frame_done(void)
{
	int64_t t;

	if (!realtime) {
		pthread_mutex_lock(&lock);
		frames++;
		set_vclock();
		t = mp_time_us();
		script_advance();
		pthread_mutex_unlock(&lock);
		return t;
	}
	/* the real clock: the frame goes on screen at the next period after the last one (a renderer slower than that
	   starts the count again, as a display that drops frames) */
	pthread_mutex_lock(&lock);
	frames++;
	{
		const int64_t now = mp_time_us();
		int64_t due;

		if (!rt_first_us) {
			rt_first_us = now;
			rt_first_frame = frames;
		}
		due = rt_first_us + (frames - rt_first_frame + 1) * 1000000LL * FRAME_DEN / FRAME_NUM;
		if (due < now) {
			rt_first_us = now;
			rt_first_frame = frames;
			due = now + 1000000LL * FRAME_DEN / FRAME_NUM;
		}
		t = due;
	}
	pthread_mutex_unlock(&lock);
	real_sleep(t - mp_time_us());
	pthread_mutex_lock(&lock);
	script_advance();
	pthread_mutex_unlock(&lock);
	return t;
}

int64_t mp_sim_frames(void)
{
	int64_t f;

	pthread_mutex_lock(&lock);
	f = frames;
	pthread_mutex_unlock(&lock);
	return f;
}

int mp_sim_virtual(void)
{
	return !realtime;
}

/* ---- the start and the end --------------------------------------------------------------------------------------- */

static void on_signal(int sig)
{
	(void)sig;
	sig_quit = 1;
}

static void reset_run(void)              /* with lock */
{
	int i;

	for (i = 0; i < nacts; i++)
		free(acts[i].path);
	free(acts);
	acts = NULL;
	nacts = cap_acts = next_act = 0;
	ev_head = ev_count = ev_dropped = 0;
	shot_head = shot_count = 0;
	shot_now = shot_now_n = 0;
	stick_x = stick_y = 0.f;
	frames = slept_us = 0;
	rt_first_us = rt_first_frame = 0;
	quit_flag = overlay_on = end_reached = limit_logged = 0;
	quit_why = "none";
	sig_quit = 0;
	__atomic_store_n(&vclock, MP_SIM_CLOCK_BASE_US, __ATOMIC_RELEASE);
}

int mp_sim_init(int argc, char **argv)
{
	const char *rt = getenv("MP_SIM_REALTIME"), *en = getenv("MP_SIM_ENTER"), *ck = getenv("MP_SIM_CLOCK");
	const char *lim = getenv("MP_SIM_LIMIT_S"), *sc = getenv("MP_SIM_SCRIPT"), *dd = getenv("MP_SIM_DATA");
	const char *lf = getenv("MP_SIM_LOG");
	struct sigaction sa;
	int hh, mm, i;

	pthread_mutex_lock(&lock);
	reset_run();
	ui_thread = pthread_self();
	realtime = rt && !strcmp(rt, "1");
	__atomic_store_n(&real_t0_ns, clock_gettime_nsec_np(CLOCK_UPTIME_RAW), __ATOMIC_RELEASE);
	enter_cross = !(en && !strcmp(en, "circle"));
	clock_base_min = 20 * 60 + 15;
	if (ck && sscanf(ck, "%d:%d", &hh, &mm) == 2 && hh >= 0 && hh < 24 && mm >= 0 && mm < 60)
		clock_base_min = hh * 60 + mm;
	limit_us = 600 * 1000000LL;
	if (lim && atoll(lim) > 0)
		limit_us = atoll(lim) * 1000000LL;
	pthread_mutex_unlock(&lock);

	pthread_mutex_lock(&log_lock);
	log_ended = 0;
	if (log_file)
		fclose(log_file);
	log_file = lf && lf[0] ? fopen(lf, "w") : NULL;
	pthread_mutex_unlock(&log_lock);

	if (dd && dd[0])
		expand_home(data_dir, sizeof(data_dir), dd);
	else
		expand_home(data_dir, sizeof(data_dir), "~/Library/Caches/tee-player-sim");
	make_dirs(data_dir);
	if (volumes_setup() != 0)
		return -1;
	pthread_mutex_lock(&lock);
	i = sc && sc[0] ? script_load(sc) : 0;
	pthread_mutex_unlock(&lock);
	if (i != 0)
		return -1;

	memset(&sa, 0, sizeof(sa));
	sa.sa_handler = on_signal;
	sigemptyset(&sa.sa_mask);
	sigaction(SIGINT, &sa, NULL);
	sigaction(SIGTERM, &sa, NULL);
	initialized = 1;

	mp_log("TEE Media Player PS3 V%s (Mac simulator) start: %s clock, %s confirms, data %s", MP_SIM_VERSION,
	       realtime ? "the real" : "the virtual", enter_cross ? "cross" : "circle", data_dir);
	mp_log("plat: program %s; script %s (%d actions); app clock limit %lld s", argc > 0 && argv ? argv[0] : "?",
	       sc && sc[0] ? sc : "none", nacts, (long long)(limit_us / 1000000));
	for (i = 0; i < nvols; i++)
		mp_log("plat: volume %s = %s (\"%s\", %s)", vols[i].vpath, vols[i].host, vols[i].label,
		       vols[i].kind == MP_VOL_USB ? "usb" : vols[i].kind == MP_VOL_HDD ? "hdd" : "other");
	return 0;
}

void mp_sim_finish(const char *word, int main_rc)
{
	char line[256];
	const int64_t t = mp_time_us() - MP_SIM_CLOCK_BASE_US;

	snprintf(line, sizeof(line), "[%5lld.%03lld] TEEMP RUN END: %s (version %s, mp_main %d, quit %s)\n",
	         (long long)(t / 1000000), (long long)(t / 1000 % 1000), word ? word : "OK", MP_SIM_VERSION, main_rc,
	         quit_why);
	log_put(line);
	pthread_mutex_lock(&log_lock);
	log_ended = 1;
	if (log_file)
		fclose(log_file);
	log_file = NULL;
	pthread_mutex_unlock(&log_lock);
	pthread_mutex_lock(&lock);
	reset_run();
	initialized = 0;
	realtime = 1;
	nvols = 0;
	pthread_mutex_unlock(&lock);
}

/* mp_plat.h (the driver, 2 Dec): the simulator confirms with cross unless MP_SIM_ENTER=circle */
int mp_input_enter_cross(void)
{
	const char *e = getenv("MP_SIM_ENTER");
	return !(e && strcmp(e, "circle") == 0);
}
