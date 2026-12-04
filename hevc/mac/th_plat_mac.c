/* TEE HEVC - the platform of hevc/ps3/source/thp_plat.h on the Mac (leaf 1.5.1), so that the PS3 block's PPU side
 * (hevc/ps3/source/tee_hevc.c) runs here unchanged, with the SPU programs as worker processes:
 *
 *   - main memory: thp_alloc's memory is one shared mapping (a POSIX shared memory object) at a fixed address inside
 *     one 4 GB window (ARENA_WINDOW + k * 4 GB): the same host pointer in the PPU process and in every worker, and one
 *     high half for every address, as the stand-in MFC's DMA lists want (hevc/mac/spu_stub/spu_mfcio.h);
 *   - an SPE: a process (hevc/mac/th_worker.c: th_worker_entropy, th_worker_pixel - the SPU program built with the
 *     stand-in SPU headers) started by thp_spe_start; its mailbox is a pipe of 32-bit words (the job's address, its
 *     low half; 0 stops it), its answers come through another pipe as two words (data0's 24 bits, data1);
 *   - thp_wait: poll() over the answer pipes and a wake-up pipe (thp_wake) - no busy waiting; a worker that dies
 *     (its answer pipe ends while it runs) is logged and answers once with THP_ANSWER(0xFFFF, 0xEE), so that the
 *     decoder stops at once instead of waiting for its time limit;
 *   - memory fences where the PS3 has its syncs (thp_spe_send, thp_sync, after an answer).
 *
 * The environment sets the run: THP_WORKERS (the folder of the worker executables; default: the folder of this
 * executable), THP_ARENA_MB (the shared memory, default 1024), THP_DELAY_US and THP_SEED (the workers' seeded random
 * delays: before each job up to THP_DELAY_US, and now and then inside a job; 0: none). Times: the timebase is the
 * monotonic clock in nanoseconds (thp_tick_mhz 1000). */
#include "thp_plat.h"

#include <errno.h>
#include <fcntl.h>
#include <mach-o/dyld.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <spawn.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

extern char **environ;

#define ARENA_WINDOW   0x7000000000ull          /* the first 4 GB window tried (448 GB) */
#define ARENA_TRIES    32
#define PEND_SIZE      256
#define LOG_SOME       8
#define DIED_WORD      THP_ANSWER(0xFFFF, 0xEE)
#define END_WORD       0xFFFFFFFFu              /* a worker's last record: { END_WORD, jobs } */

/* ---- the shared memory ------------------------------------------------------------------------------------------ */
typedef struct {
	size_t off, size;
} span;

static pthread_mutex_t mem_lock = PTHREAD_MUTEX_INITIALIZER;
static uint8_t *arena;
static size_t arena_size, arena_free;
static int arena_fd = -1;
static span *freel;                             /* free spans, by address */
static int nfree, cap_free;

static int arena_make(void)
{
	char name[32];
	const char *mb = getenv("THP_ARENA_MB");
	size_t size = (size_t)(mb && atoi(mb) > 0 ? atoi(mb) : 1024) << 20;
	int fd;

	if (arena)
		return 0;
	snprintf(name, sizeof(name), "/thevc.%d.%u", (int)getpid(), (unsigned)(clock_gettime_nsec_np(CLOCK_UPTIME_RAW) & 0xFFFF));
	fd = shm_open(name, O_RDWR | O_CREAT | O_EXCL, 0600);
	if (fd < 0) {
		fprintf(stderr, "thp (Mac): shm_open %s: %s\n", name, strerror(errno));
		return -1;
	}
	shm_unlink(name);                            /* (the descriptor keeps it: nothing is left behind) */
	if (ftruncate(fd, (off_t)size) != 0) {
		fprintf(stderr, "thp (Mac): ftruncate of %zu bytes: %s\n", size, strerror(errno));
		close(fd);
		return -1;
	}
	for (int k = 0; k < ARENA_TRIES && !arena; k++) {
		void *want = (void *)(uintptr_t)(ARENA_WINDOW + ((uint64_t)k << 32));
		void *p = mmap(want, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);

		if (p == MAP_FAILED)
			continue;
		if (p != want) {
			munmap(p, size);                     /* (taken there: the next window) */
			continue;
		}
		arena = p;
	}
	if (!arena) {
		fprintf(stderr, "thp (Mac): no free 4 GB window for the shared memory\n");
		close(fd);
		return -1;
	}
	fcntl(fd, F_SETFD, FD_CLOEXEC);
	arena_fd = fd;
	arena_size = size;
	arena_free = size;
	cap_free = 64;
	freel = malloc(sizeof(span) * (size_t)cap_free);
	if (!freel)
		return -1;
	freel[0].off = 0;
	freel[0].size = size;
	nfree = 1;
	return 0;
}

void *thp_alloc(size_t size, size_t align)
{
	void *ret = NULL;

	if (align < 128)
		align = 128;
	size = (size + 127) & ~(size_t)127;
	if (!size)
		size = 128;
	pthread_mutex_lock(&mem_lock);
	if (arena_make() == 0)
		for (int i = 0; i < nfree; i++) {
			/* the block: a 128-byte header in front of the aligned pointer (its span in the header's last 16 bytes) */
			const size_t start = freel[i].off, end = freel[i].off + freel[i].size;
			const size_t p = ((start + 128 + align - 1) / align) * align;

			if (p + size > end)
				continue;
			((uint64_t *)(arena + p))[-2] = start;
			((uint64_t *)(arena + p))[-1] = p + size;
			if (p + size == end) {
				memmove(&freel[i], &freel[i + 1], sizeof(span) * (size_t)(nfree - i - 1));
				nfree--;
			} else {
				freel[i].off = p + size;
				freel[i].size = end - (p + size);
			}
			arena_free -= p + size - start;
			ret = arena + p;
			break;
		}
	pthread_mutex_unlock(&mem_lock);
	return ret;
}

void thp_free(void *ptr)
{
	size_t start, end;
	int i;

	if (!ptr)
		return;
	pthread_mutex_lock(&mem_lock);
	if (!arena || (uint8_t *)ptr < arena + 128 || (uint8_t *)ptr >= arena + arena_size) {
		pthread_mutex_unlock(&mem_lock);
		fprintf(stderr, "thp (Mac): thp_free of %p outside the shared memory\n", ptr);
		abort();
	}
	start = (size_t)((uint64_t *)ptr)[-2];
	end = (size_t)((uint64_t *)ptr)[-1];
	arena_free += end - start;
	for (i = 0; i < nfree && freel[i].off < start; i++)
		;
	if (i > 0 && freel[i - 1].off + freel[i - 1].size == start) {
		freel[i - 1].size += end - start;        /* joins the span before */
		if (i < nfree && freel[i].off == end) {
			freel[i - 1].size += freel[i].size;
			memmove(&freel[i], &freel[i + 1], sizeof(span) * (size_t)(nfree - i - 1));
			nfree--;
		}
	} else if (i < nfree && freel[i].off == end) {
		freel[i].off = start;                    /* joins the span after */
		freel[i].size += end - start;
	} else {
		if (nfree == cap_free) {
			span *n = realloc(freel, sizeof(span) * (size_t)cap_free * 2);

			if (!n) {
				pthread_mutex_unlock(&mem_lock);
				return;                          /* (lost: the arena is large) */
			}
			freel = n;
			cap_free *= 2;
		}
		memmove(&freel[i + 1], &freel[i], sizeof(span) * (size_t)(nfree - i));
		freel[i].off = start;
		freel[i].size = end - start;
		nfree++;
	}
	pthread_mutex_unlock(&mem_lock);
}

int thp_mem_info(uint32_t *total, uint32_t *avail)
{
	pthread_mutex_lock(&mem_lock);
	if (arena_make() != 0) {
		pthread_mutex_unlock(&mem_lock);
		return -1;
	}
	if (total)
		*total = arena_size > 0xFFFFFFFFu ? 0xFFFFFFFFu : (uint32_t)arena_size;
	if (avail)
		*avail = arena_free > 0xFFFFFFFFu ? 0xFFFFFFFFu : (uint32_t)arena_free;
	pthread_mutex_unlock(&mem_lock);
	return 0;
}

uint32_t thp_ea(const void *p)
{
	return (uint32_t)(uintptr_t)p;
}

uint64_t thp_ea64(const void *p)
{
	return (uint64_t)(uintptr_t)p;
}

void thp_sync(void)
{
	__atomic_thread_fence(__ATOMIC_SEQ_CST);
}

/* ---- the SPEs ------------------------------------------------------------------------------------------------------ */
enum { SPE_IDLE = 0, SPE_RUNNING, SPE_LOST };

typedef struct {
	int state, prog;
	pid_t pid;
	int mb_fd, ans_fd;                           /* the mailbox's write end, the answers' read end */
	uint8_t buf[8];
	int nbuf;
	int ended;                                   /* its END record came: { END_WORD, jobs } */
	uint32_t jobs;
} spe_slot;

static spe_slot spes[THP_MAX_SPES];
static const char *prog_names[THP_MAX_PROGRAMS];
static int nprogs, ready;
static int wake_fd[2] = { -1, -1 };
static volatile int wake_pending;
static thp_stats stats;
static void (*log_fn)(const char *line);
static int pend_type[PEND_SIZE];
static thp_event pend_ev[PEND_SIZE];
static int pend_head, pend_count;
static int delay_us;
static uint32_t seed;

void thp_set_log(void (*fn)(const char *line))
{
	log_fn = fn;
}

void thp_log(const char *fmt, ...)
{
	char buf[1024];
	va_list ap;

	if (!log_fn)
		return;
	va_start(ap, fmt);
	vsnprintf(buf, sizeof(buf), fmt, ap);
	va_end(ap);
	log_fn(buf);
}

const char *thp_program_name(int prog)
{
	return prog >= 0 && prog < nprogs ? prog_names[prog] : "-";
}

static void pend_push(int type, const thp_event *ev)
{
	if (pend_count == PEND_SIZE) {
		stats.strays++;
		return;
	}
	pend_type[(pend_head + pend_count) % PEND_SIZE] = type;
	pend_ev[(pend_head + pend_count) % PEND_SIZE] = *ev;
	pend_count++;
}

static int pend_pop(thp_event *ev)
{
	const int type = pend_type[pend_head];

	*ev = pend_ev[pend_head];
	pend_head = (pend_head + 1) % PEND_SIZE;
	pend_count--;
	return type;
}

static void pend_remove_spe(int spe)
{
	int n = 0;

	for (int i = 0; i < pend_count; i++) {
		const int at = (pend_head + i) % PEND_SIZE;

		if (pend_type[at] == THP_EV_SPE && pend_ev[at].spe == spe) {
			stats.dropped++;
			continue;
		}
		pend_type[(pend_head + n) % PEND_SIZE] = pend_type[at];
		pend_ev[(pend_head + n) % PEND_SIZE] = pend_ev[at];
		n++;
	}
	pend_count = n;
}

int thp_init(void)
{
	const char *d = getenv("THP_DELAY_US"), *s = getenv("THP_SEED");

	if (ready)
		return 0;
	pthread_mutex_lock(&mem_lock);
	if (arena_make() != 0) {
		pthread_mutex_unlock(&mem_lock);
		return -1;
	}
	pthread_mutex_unlock(&mem_lock);
	if (pipe(wake_fd) != 0)
		return -1;
	fcntl(wake_fd[0], F_SETFD, FD_CLOEXEC);
	fcntl(wake_fd[1], F_SETFD, FD_CLOEXEC);
	fcntl(wake_fd[0], F_SETFL, O_NONBLOCK);
	fcntl(wake_fd[1], F_SETFL, O_NONBLOCK);
	for (int k = 0; k < THP_MAX_SPES; k++)
		if (spes[k].state != SPE_LOST) {
			memset(&spes[k], 0, sizeof(spes[k]));
			spes[k].prog = -1;
			spes[k].mb_fd = spes[k].ans_fd = -1;
		}
	nprogs = 0;
	pend_head = pend_count = 0;
	wake_pending = 0;
	delay_us = d ? atoi(d) : 0;
	seed = s ? (uint32_t)strtoul(s, NULL, 0) : 1;
	ready = 1;
	thp_log("thp (Mac): shared memory %zu MB at %p; SPEs are worker processes%s", arena_size >> 20, (void *)arena,
	        delay_us ? " with random delays" : "");
	return 0;
}

void thp_shutdown(void)
{
	if (!ready)
		return;
	thp_spes_stop_all(THP_STOP_WAIT_US);
	close(wake_fd[0]);
	close(wake_fd[1]);
	wake_fd[0] = wake_fd[1] = -1;
	nprogs = 0;
	pend_head = pend_count = 0;
	ready = 0;
}

int thp_program_add(const void *elf, const char *name)
{
	(void)elf;                                   /* (the worker executable of the program's name runs it) */
	if (!ready || !name || nprogs >= THP_MAX_PROGRAMS)
		return -1;
	prog_names[nprogs] = name;
	thp_log("thp: SPU program %d is %s", nprogs, name);
	return nprogs++;
}

/* the worker executable of a program: th_worker_<name without spu_> in THP_WORKERS or beside this executable */
static int worker_path(int prog, char *out, size_t n)
{
	const char *dir = getenv("THP_WORKERS"), *name = prog_names[prog];
	char self[2048], *slash;
	uint32_t sz = sizeof(self);

	if (!strncmp(name, "spu_", 4))
		name += 4;
	if (dir && *dir) {
		snprintf(out, n, "%s/th_worker_%s", dir, name);
	} else {
		if (_NSGetExecutablePath(self, &sz) != 0)
			return -1;
		slash = strrchr(self, '/');
		if (!slash)
			return -1;
		*slash = 0;
		snprintf(out, n, "%s/th_worker_%s", self, name);
	}
	return access(out, X_OK) == 0 ? 0 : -1;
}

int thp_spe_start(int spe, int prog, const uint64_t args[4])
{
	char path[2200], a_base[32], a_size[32], a_spe[16], a_delay[16], a_seed[16];
	char *argv[8];
	int mb[2] = { -1, -1 }, ans[2] = { -1, -1 }, hi[3];
	posix_spawn_file_actions_t fa;
	posix_spawnattr_t at;
	pid_t pid;
	int rc;

	(void)args;
	if (!ready || spe < 0 || spe >= THP_MAX_SPES || prog < 0 || prog >= nprogs || spes[spe].state != SPE_IDLE)
		return -1;
	if (worker_path(prog, path, sizeof(path)) != 0) {
		thp_log("thp (Mac): no worker executable for %s (%s)", prog_names[prog], path);
		return -1;
	}
	if (pipe(mb) != 0 || pipe(ans) != 0) {
		if (mb[0] >= 0) {
			close(mb[0]);
			close(mb[1]);
		}
		return -1;
	}
	snprintf(a_base, sizeof(a_base), "%llx", (unsigned long long)(uintptr_t)arena);
	snprintf(a_size, sizeof(a_size), "%llx", (unsigned long long)arena_size);
	snprintf(a_spe, sizeof(a_spe), "%d", spe);
	snprintf(a_delay, sizeof(a_delay), "%d", delay_us);
	snprintf(a_seed, sizeof(a_seed), "%u", seed * 2654435761u + (uint32_t)spe * 40503u + stats.started);
	argv[0] = path;
	argv[1] = a_base;
	argv[2] = a_size;
	argv[3] = a_spe;
	argv[4] = a_delay;
	argv[5] = a_seed;
	argv[6] = NULL;
	/* the child's descriptors 3, 4, 5 from copies above 9 (a source that is 3, 4 or 5 itself would be overwritten by
	   an earlier dup2 of the list, or stay closed) */
	hi[0] = fcntl(arena_fd, F_DUPFD_CLOEXEC, 10);
	hi[1] = fcntl(mb[0], F_DUPFD_CLOEXEC, 10);
	hi[2] = fcntl(ans[1], F_DUPFD_CLOEXEC, 10);
	close(mb[0]);
	close(ans[1]);
	if (hi[0] < 0 || hi[1] < 0 || hi[2] < 0) {
		for (int i = 0; i < 3; i++)
			if (hi[i] >= 0)
				close(hi[i]);
		close(mb[1]);
		close(ans[0]);
		return -1;
	}
	posix_spawn_file_actions_init(&fa);
	posix_spawn_file_actions_adddup2(&fa, hi[0], 3);
	posix_spawn_file_actions_adddup2(&fa, hi[1], 4);
	posix_spawn_file_actions_adddup2(&fa, hi[2], 5);
	posix_spawn_file_actions_adddup2(&fa, 2, 2);  /* (its complaints go where ours go) */
	posix_spawnattr_init(&at);
	posix_spawnattr_setflags(&at, POSIX_SPAWN_CLOEXEC_DEFAULT);
	rc = posix_spawn(&pid, path, &fa, &at, argv, environ);
	posix_spawn_file_actions_destroy(&fa);
	posix_spawnattr_destroy(&at);
	for (int i = 0; i < 3; i++)
		close(hi[i]);
	if (rc != 0) {
		thp_log("thp (Mac): SPE %d (%s) did not start: %s", spe, prog_names[prog], strerror(rc));
		close(mb[1]);
		close(ans[0]);
		return -1;
	}
	fcntl(mb[1], F_SETFD, FD_CLOEXEC);
	fcntl(ans[0], F_SETFD, FD_CLOEXEC);
	fcntl(mb[1], F_SETNOSIGPIPE, 1);
	memset(&spes[spe], 0, sizeof(spes[spe]));
	spes[spe].state = SPE_RUNNING;
	spes[spe].prog = prog;
	spes[spe].pid = pid;
	spes[spe].mb_fd = mb[1];
	spes[spe].ans_fd = ans[0];
	stats.started++;
	thp_log("thp: SPE %d runs %s (pid %d)", spe, prog_names[prog], (int)pid);
	return 0;
}

int thp_spe_send(int spe, uint32_t ea)
{
	if (!ready || spe < 0 || spe >= THP_MAX_SPES || spes[spe].state != SPE_RUNNING || ea == 0)
		return -1;
	__atomic_thread_fence(__ATOMIC_SEQ_CST);     /* the job and its data before the SPE can read them */
	return write(spes[spe].mb_fd, &ea, 4) == 4 ? 0 : -1;
}

/* the answers waiting in SPE k's pipe into pend[] (*eof set when the pipe ended); the bytes read, or -1 */
static ssize_t take_answers(int k, int *eof)
{
	spe_slot *s = &spes[k];
	uint8_t b[512];
	ssize_t n = read(s->ans_fd, b, sizeof(b));

	*eof = n == 0;
	for (ssize_t i = 0; i < n; i++) {
		s->buf[s->nbuf++] = b[i];
		if (s->nbuf == 8) {
			thp_event ev;
			uint32_t w[2];

			memcpy(w, s->buf, 8);
			s->nbuf = 0;
			if (w[0] == END_WORD) {
				s->ended = 1;
				s->jobs = w[1];
				continue;
			}
			ev.spe = k;
			ev.word = w[0] & 0xFFFFFFu;
			ev.data1 = w[1];
			ev.port = THP_EVENT_PORT;
			pend_push(THP_EV_SPE, &ev);
		}
	}
	return n;
}

int thp_wait(int timeout_us, thp_event *ev)
{
	thp_event tmp;
	const uint64_t end = thp_time_us() + (uint64_t)(timeout_us < 1 ? 1 : timeout_us);

	if (!ev)
		ev = &tmp;
	if (!ready)
		return -1;
	for (;;) {
		struct pollfd fds[1 + THP_MAX_SPES];
		int who[1 + THP_MAX_SPES], n = 0, r;
		uint64_t now;

		if (pend_count > 0) {
			__atomic_thread_fence(__ATOMIC_SEQ_CST);   /* what the SPE wrote before its answer, read after it */
			return pend_pop(ev);
		}
		fds[n].fd = wake_fd[0];
		fds[n].events = POLLIN;
		who[n++] = -1;
		for (int k = 0; k < THP_MAX_SPES; k++)
			if (spes[k].state == SPE_RUNNING) {
				fds[n].fd = spes[k].ans_fd;
				fds[n].events = POLLIN;
				who[n++] = k;
			}
		now = thp_time_us();
		r = poll(fds, (nfds_t)n, now >= end ? 0 : (int)((end - now + 999) / 1000));
		if (r < 0) {
			if (errno == EINTR)
				continue;
			return -1;
		}
		if (r == 0) {
			if (thp_time_us() >= end)
				return THP_EV_NONE;
			continue;
		}
		for (int i = 0; i < n; i++) {
			if (!(fds[i].revents & (POLLIN | POLLHUP | POLLERR)))
				continue;
			if (who[i] < 0) {
				uint8_t b[64];
				thp_event w;

				while (read(wake_fd[0], b, sizeof(b)) > 0)
					;
				wake_pending = 0;
				w.spe = -1;
				w.word = w.data1 = w.port = 0;
				pend_push(THP_EV_WAKE, &w);
			} else {
				const int k = who[i];
				int eof = 0;

				take_answers(k, &eof);
				if (eof && spes[k].state == SPE_RUNNING && !spes[k].ended) {
					/* the worker died: say so once, as an answer no job has */
					int st = 0;
					thp_event d;

					waitpid(spes[k].pid, &st, 0);
					thp_log("thp (Mac): SPE %d (%s, pid %d) died: %s %d", k, thp_program_name(spes[k].prog),
					        (int)spes[k].pid, WIFSIGNALED(st) ? "signal" : "exit", WIFSIGNALED(st) ? WTERMSIG(st) :
					        WEXITSTATUS(st));
					spes[k].state = SPE_LOST;
					close(spes[k].mb_fd);
					close(spes[k].ans_fd);
					spes[k].mb_fd = spes[k].ans_fd = -1;
					stats.lost++;
					d.spe = k;
					d.word = DIED_WORD;
					d.data1 = 0xDEAD;
					d.port = THP_EVENT_PORT;
					pend_push(THP_EV_SPE, &d);
				}
			}
		}
	}
}

void thp_wake(void)
{
	const uint8_t b = 1;

	if (!ready)
		return;
	if (!__sync_bool_compare_and_swap(&wake_pending, 0, 1))
		return;
	if (write(wake_fd[1], &b, 1) != 1)
		wake_pending = 0;
}

static int stop_one(int k, uint64_t end, int *exit_status)
{
	spe_slot *s = &spes[k];
	int st = 0, itself = 0;

	for (;;) {
		const pid_t r = waitpid(s->pid, &st, WNOHANG);

		if (r == s->pid) {
			itself = WIFEXITED(st) && WEXITSTATUS(st) == 0;
			break;
		}
		if (thp_time_us() >= end) {
			kill(s->pid, SIGKILL);
			waitpid(s->pid, &st, 0);
			thp_log("thp: SPE %d (%s) had not ended: terminated", k, thp_program_name(s->prog));
			break;
		}
		usleep(500);
	}
	/* its last record (the jobs it took): everything it wrote is in the pipe now */
	fcntl(s->ans_fd, F_SETFL, O_NONBLOCK);
	for (;;) {
		int eof = 0;

		if (take_answers(k, &eof) <= 0)
			break;
	}
	close(s->mb_fd);
	close(s->ans_fd);
	pend_remove_spe(k);
	if (exit_status)
		*exit_status = itself && s->ended ? (int)s->jobs : -1;
	if (itself)
		stats.stopped++;
	else
		stats.terminated++;
	memset(s, 0, sizeof(*s));
	s->prog = -1;
	s->mb_fd = s->ans_fd = -1;
	return itself ? 0 : 1;
}

int thp_spe_stop(int spe, int wait_us, int *exit_status)
{
	const uint32_t zero = 0;

	if (exit_status)
		*exit_status = -1;
	if (!ready || spe < 0 || spe >= THP_MAX_SPES || spes[spe].state != SPE_RUNNING)
		return -1;
	if (wait_us > 0 && write(spes[spe].mb_fd, &zero, 4) != 4)
		wait_us = 0;
	return stop_one(spe, thp_time_us() + (uint64_t)(wait_us > 0 ? wait_us : 0), exit_status);
}

int thp_spes_stop_all(int wait_us)
{
	const uint32_t zero = 0;
	uint64_t end;
	int bad = 0;

	if (!ready)
		return 0;
	for (int k = 0; k < THP_MAX_SPES; k++)
		if (spes[k].state == SPE_RUNNING && wait_us > 0 && write(spes[k].mb_fd, &zero, 4) != 4)
			wait_us = 0;
	end = thp_time_us() + (uint64_t)(wait_us > 0 ? wait_us : 0);
	for (int k = 0; k < THP_MAX_SPES; k++)
		if (spes[k].state == SPE_RUNNING && stop_one(k, end, NULL) != 0)
			bad++;
	return bad;
}

int thp_spe_state(int spe)
{
	if (spe < 0 || spe >= THP_MAX_SPES)
		return 0;
	return spes[spe].state == SPE_RUNNING ? 1 : spes[spe].state == SPE_LOST ? -1 : 0;
}

int thp_spe_program(int spe)
{
	return spe >= 0 && spe < THP_MAX_SPES && spes[spe].state == SPE_RUNNING ? spes[spe].prog : -1;
}

void thp_get_stats(thp_stats *st)
{
	*st = stats;
}

/* ---- time, threads ------------------------------------------------------------------------------------------------ */
uint64_t thp_ticks(void)
{
	return clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
}

double thp_tick_mhz(void)
{
	return 1000.0;
}

uint64_t thp_time_us(void)
{
	return clock_gettime_nsec_np(CLOCK_UPTIME_RAW) / 1000;
}

typedef struct {
	pthread_t id;
	thp_thread_fn fn;
	void *arg;
} thread_box;

static void *thread_entry(void *a)
{
	thread_box *b = a;

	b->fn(b->arg);
	return NULL;
}

void *thp_thread_start(thp_thread_fn fn, void *arg, int prio, size_t stack, const char *name)
{
	thread_box *b = malloc(sizeof(*b));
	pthread_attr_t at;

	(void)prio;
	(void)name;
	if (!b)
		return NULL;
	b->fn = fn;
	b->arg = arg;
	pthread_attr_init(&at);
	pthread_attr_setstacksize(&at, stack > 65536 ? stack : 1 << 20);
	if (pthread_create(&b->id, &at, thread_entry, b) != 0) {
		pthread_attr_destroy(&at);
		free(b);
		return NULL;
	}
	pthread_attr_destroy(&at);
	return b;
}

void thp_thread_join(void *thread)
{
	thread_box *b = thread;

	if (!b)
		return;
	pthread_join(b->id, NULL);
	free(b);
}

void thp_sleep_us(int us)
{
	usleep((useconds_t)(us > 0 ? us : 0));
}
