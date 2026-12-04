/* TEE Decoder, the platform (ps3/source/plat.h) for the Mac simulation: every SPE is a process of its own,
   forked when a run starts, on one shared arena that plays main memory (effective addresses are offsets
   into it). The pixel SPEs run the real SPU program (ps3/spu_pixel/source/main.c, plain C kernels, DMA as
   memcpy - see spu_stub/spu_mfcio.h); the CABAC SPEs run the same parser (common/cabac_slice.c, the Mac's
   fast engine) and write the records into the ring exactly as the CABAC SPU program does. Mailboxes are
   pipes; the answers go through one pipe like the PS3's event queue. */
#include "../ps3/source/plat.h"
#include "../ps3/source/cabac_job.h"
#include "../ps3/source/pixel_job.h"

#include <errno.h>
#include <pthread.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/select.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

uint8_t *stub_mem_base;
uint64_t stub_mem_size;
uint64_t stub_dma_in, stub_dma_out;
int stub_jitter;

static size_t arena_used = 4096;        /* EA 0 means "none" */
static int nspes, ncabac;
static pid_t pids[PLAT_MAX_SPES];
static int mbox_w[PLAT_MAX_SPES];
static int ans_r = -1, ans_w = -1, wake_r = -1, wake_w = -1;
static int child_mbox = -1, child_index = -1;
static pthread_mutex_t log_lock = PTHREAD_MUTEX_INITIALIZER;

typedef struct {
	uint32_t spe, word, value;
} answer_msg;

/* the PS3 decrementer's rate (79.8 MHz) from the Mac's clock, counting down */
static uint32_t spu_read_decrementer_mac(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return 0xFFFFFFFFu - (uint32_t)(((uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec) * 798ull / 10000ull);
}

int sim_arena_init(size_t bytes)
{
	void *p = mmap(NULL, bytes, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANON, -1, 0);

	if (p == MAP_FAILED)
		return -1;
	stub_mem_base = p;
	stub_mem_size = bytes;
	stub_jitter = getenv("STUB_JITTER") != NULL;
	return 0;
}

size_t sim_arena_used(void)
{
	return arena_used;
}

/* ---- the SPEs' side ------------------------------------------------------------------------------------------ */

static void read_all(int fd, void *buf, size_t n)
{
	uint8_t *p = buf;

	while (n) {
		ssize_t r = read(fd, p, n);

		if (r <= 0) {
			if (r < 0 && errno == EINTR)
				continue;
			_exit(3);
		}
		p += r;
		n -= (size_t)r;
	}
}

uint32_t stub_read_mbox(void)
{
	uint32_t v;

	read_all(child_mbox, &v, 4);
	return v;
}

void stub_throw_event(uint32_t port, uint32_t data0, uint32_t data1)
{
	answer_msg m = { (uint32_t)child_index, data0, data1 };

	(void)port;
	if (write(ans_w, &m, sizeof(m)) != (ssize_t)sizeof(m))
		_exit(4);
}

int spu_pixel_main(uint64_t a, uint64_t b, uint64_t c, uint64_t d);

/* the CABAC SPU program's job, on the Mac */
typedef struct {
	const cabac_job *job;
	uint32_t off;
	int full;
	int16_t buf[8192];
} cabac_sink;

static void cabac_flush(cabac_out *o)
{
	cabac_sink *s = o->user;
	uint32_t bytes = (uint32_t)((uint8_t *)o->wp - (uint8_t *)s->buf);

	if (bytes && !s->full) {
		if (s->off + bytes > s->job->out_cap) {
			s->full = 1;
		} else {
			uint32_t ring = s->job->out_ring, p = (s->job->out_off + s->off) & (ring - 1), first = ring - p;
			uint8_t *base = stub_mem_base + s->job->out_ea;

			if (first >= bytes) {
				memcpy(base + p, s->buf, bytes);
			} else {
				memcpy(base + p, s->buf, first);
				memcpy(base, (uint8_t *)s->buf + first, bytes - first);
			}
		}
	}
	s->off += bytes;
	o->wp = s->buf;
	o->end = s->buf + 8192;
}

static void cabac_child(void)
{
	static cabac_job job;
	static cabac_result res;
	static cabac_sink sink;

	for (;;) {
		uint32_t ea = stub_read_mbox(), t0;
		cabac_out out;

		if (ea == 0)
			_exit(0);
		t0 = spu_read_decrementer_mac();
		__atomic_thread_fence(__ATOMIC_SEQ_CST);
		memcpy(&job, stub_mem_base + ea, sizeof(job));
		memset(&res, 0, sizeof(res));
		sink.job = &job;
		sink.off = 0;
		sink.full = 0;
		out.wp = sink.buf;
		out.end = sink.buf + 8192;
		out.flush = cabac_flush;
		out.user = &sink;
		if (job.data_ea % 128 || job.out_ea % 128 || job.data_size % 16 || job.out_off % 128 || (job.out_ring & (job.out_ring - 1)) ||
		    job.out_cap > job.out_ring) {
			res.status = RES_BAD_JOB;
		} else {
			cabac_parse_slice_fast(&job.prm, stub_mem_base + job.data_ea, &out, &res.st);
			res.out_bytes = sink.off;
			res.status = sink.full ? RES_OUT_FULL : RES_OK;
		}
		res.seq = job.seq;
		res.ticks_total = t0 - spu_read_decrementer_mac();
		memcpy(stub_mem_base + job.result_ea, &res, sizeof(res));
		__atomic_thread_fence(__ATOMIC_SEQ_CST);
		stub_throw_event(CABAC_EVENT_PORT, CABAC_ANSWER(job.seq, res.status), res.out_bytes);
	}
}

/* ---- the PPU's side ---------------------------------------------------------------------------------------- */

int plat_spes_start(int nc, int np)
{
	int k, fds[2];

	if (nc + np > PLAT_MAX_SPES)
		return -1;
	if (ans_r < 0) {
		if (pipe(fds) != 0)
			return -1;
		ans_r = fds[0];
		ans_w = fds[1];
		if (pipe(fds) != 0)
			return -1;
		wake_r = fds[0];
		wake_w = fds[1];
	}
	fflush(stdout);
	fflush(stderr);
	nspes = nc + np;
	ncabac = nc;
	for (k = 0; k < nspes; k++) {
		pid_t pid;

		if (pipe(fds) != 0)
			return -1;
		pid = fork();
		if (pid < 0)
			return -1;
		if (pid == 0) {
			child_index = k;
			child_mbox = fds[0];
			close(fds[1]);
			srand((unsigned)(k * 7919 + 17));
			if (k < nc)
				cabac_child();
			spu_pixel_main(0, 0, 0, 0);
			_exit(0);
		}
		close(fds[0]);
		mbox_w[k] = fds[1];
		pids[k] = pid;
	}
	return 0;
}

void plat_spes_stop(int hung)
{
	int k;

	for (k = 0; k < nspes; k++) {
		uint32_t zero = 0;

		if (hung)
			kill(pids[k], SIGKILL);
		else if (write(mbox_w[k], &zero, 4) != 4)
			kill(pids[k], SIGKILL);
	}
	for (k = 0; k < nspes; k++) {
		int status;

		waitpid(pids[k], &status, 0);
		close(mbox_w[k]);
	}
	nspes = 0;
	/* nothing left over for the next run (as the PS3 drains its event queue): answers of jobs that were still
	   running when the run stopped, and wake-ups */
	for (k = 0; k < 2; k++) {
		int fd = k ? wake_r : ans_r;

		for (;;) {
			fd_set rd;
			struct timeval tv = { 0, 0 };
			char buf[256];

			FD_ZERO(&rd);
			FD_SET(fd, &rd);
			if (select(fd + 1, &rd, NULL, NULL, &tv) <= 0 || read(fd, buf, sizeof(buf)) <= 0)
				break;
		}
	}
}

int plat_spe_send(int spe, uint32_t ea)
{
	return write(mbox_w[spe], &ea, 4) == 4 ? 0 : -1;
}

int plat_wait(int timeout_us, int *spe, uint32_t *word, uint32_t *value)
{
	fd_set rd;
	struct timeval tv;
	int m = ans_r > wake_r ? ans_r : wake_r, r;

	FD_ZERO(&rd);
	FD_SET(ans_r, &rd);
	FD_SET(wake_r, &rd);
	tv.tv_sec = timeout_us / 1000000;
	tv.tv_usec = timeout_us % 1000000;
	r = select(m + 1, &rd, NULL, NULL, &tv);
	if (r < 0)
		return errno == EINTR ? 0 : -1;
	if (r == 0)
		return 0;
	if (FD_ISSET(ans_r, &rd)) {
		answer_msg a;
		uint8_t *p = (uint8_t *)&a;
		size_t n = sizeof(a);

		while (n) {
			ssize_t got = read(ans_r, p, n);

			if (got <= 0)
				return -1;
			p += got;
			n -= (size_t)got;
		}
		*spe = (int)a.spe;
		*word = a.word;
		*value = a.value;
		__atomic_thread_fence(__ATOMIC_SEQ_CST);
		return 1;
	}
	{
		char buf[64];

		if (read(wake_r, buf, sizeof(buf)) < 0)
			return -1;
	}
	return 2;
}

void plat_wake(void)
{
	char c = 1;

	if (write(wake_w, &c, 1) < 0)
		return;
}

uint64_t plat_ticks(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

double plat_tick_mhz(void)
{
	return 1000.0;
}

uint32_t plat_ea(const void *p)
{
	return (uint32_t)((const uint8_t *)p - stub_mem_base);
}

void plat_sync(void)
{
	__atomic_thread_fence(__ATOMIC_SEQ_CST);
}

void *plat_alloc(size_t size, size_t align)
{
	size_t at = (arena_used + align - 1) & ~(align - 1);

	if (at + size > stub_mem_size)
		return NULL;
	arena_used = at + size;
	return stub_mem_base + at;
}

void plat_free(void *p)
{
	(void)p;                            /* the arena lives as long as the process */
}

typedef struct {
	plat_thread_fn fn;
	void *arg;
} thread_start;

static void *thread_main(void *a)
{
	thread_start s = *(thread_start *)a;

	free(a);
	s.fn(s.arg);
	return NULL;
}

void *plat_thread_start(plat_thread_fn fn, void *arg, int prio, const char *name)
{
	pthread_t *t = malloc(sizeof(pthread_t));
	thread_start *s = malloc(sizeof(thread_start));

	(void)prio;
	(void)name;
	if (!t || !s)
		return NULL;
	s->fn = fn;
	s->arg = arg;
	if (pthread_create(t, NULL, thread_main, s) != 0) {
		free(t);
		free(s);
		return NULL;
	}
	return t;
}

void plat_thread_join(void *thread)
{
	pthread_join(*(pthread_t *)thread, NULL);
	free(thread);
}

void plat_sleep_us(int us)
{
	usleep((useconds_t)us);
}

static void (*log_fn)(const char *line);

int plat_init(void)
{
	return 0;                           /* the SPEs are processes, made by plat_spes_start */
}

void plat_shutdown(void)
{
}

void plat_set_log(void (*fn)(const char *line))
{
	log_fn = fn;
}

/* to the hook when there is one, else to stderr */
void plat_log(const char *fmt, ...)
{
	va_list ap;
	char buf[512];

	pthread_mutex_lock(&log_lock);
	va_start(ap, fmt);
	vsnprintf(buf, sizeof(buf), fmt, ap);
	va_end(ap);
	if (log_fn)
		log_fn(buf);
	else
		fprintf(stderr, "%s\n", buf);
	pthread_mutex_unlock(&log_lock);
}
