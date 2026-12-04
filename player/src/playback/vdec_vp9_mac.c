/* vdec_vp9_mac.c - TEE Media Player PS3, the Mac simulator: the VP9 backend of mp_video.h without TEE VP9 (which has
   no Mac platform), leaf 1.6. A stand-in with the same interface and ordering as vdec_vp9.c: the blocks fed are
   written as an IVF stream into the standard input of
       ffmpeg -f ivf -i pipe:0 -fps_mode passthrough -f rawvideo -pix_fmt yuv420p pipe:1
   and the raw pictures read from its standard output in order (one per block that shows a frame - VP9 does not
   reorder), each with the pts of its block.

   Like TEE VP9: a stream starts at its first key frame (blocks before it are dropped), the input holds at most
   6 MB / 256 blocks fed and not written yet (feed says "not now" beyond), the pictures live in one block of memory
   laid out for the size class (as many buffers as TEE VP9's first set-up step, vdec_plan - V0.0.2: 16 up to 1080p,
   13 up to 1440p, 7 at 4K; rows 64-byte aligned): a picture handed out keeps its buffer until it is
   released, and with no buffer free ffmpeg's output waits (and so its input, and so the feeding). flush ends the
   ffmpeg process (the next key frame starts a new one); end of stream closes ffmpeg's input, the rest of the
   pictures come out, then -1. A key frame of another size than the first is refused with a message (TEE VP9 changes
   over; the stand-in does not). The ffmpeg program: $MP_FFMPEG, else "ffmpeg" from the PATH. */
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#include "mp_plat.h"
#include "playback_int.h"

extern char **environ;

#define IN_BYTES  (6u << 20)
#define IN_N      256
#define NFRAMES   16                     /* the most buffers (TEE VP9's tvp9_config.pictures: 16) */
#define PTSQ      4096                    /* pts of shown blocks written and not out yet */
#define ALIGN     64

enum { FR_FREE = 0, FR_FILL, FR_READY, FR_HELD };

typedef struct {
	uint32_t off, len;
	int64_t pts;
	int shows;
} in_ent;

typedef struct {
	mp_mutex *m;
	mp_cond *c_in;                        /* the writer waits: input, room for pts, the end */
	mp_cond *c_free;                      /* the output reader waits: a free buffer */
	/* the ffmpeg instance */
	pid_t pid;
	int fd_in;                            /* its standard input (ours to write); -1 closed */
	FILE *out;                            /* its standard output */
	mp_thread *writer, *reader;
	int running, gen;
	int w, h, sy, sc;                     /* the stream's size, the rows' strides */
	/* the input */
	uint8_t *in;
	uint32_t in_wpos;
	in_ent q[IN_N];
	uint32_t q_r, q_w;
	int64_t ptsq[PTSQ];
	uint32_t p_r, p_w;
	/* the pictures */
	uint8_t *mem;
	size_t mem_size, frame_bytes;
	int max_w, max_h;
	int nframes;                          /* buffers of this stand-in (vdec_plan's first step, as TEE VP9) */
	int st[NFRAMES];
	int64_t pts[NFRAMES];
	int ready[NFRAMES];
	int rd_r, rd_w;                       /* the ready FIFO (counters) */
	/* state */
	int started, eos, out_eof, failed;
	char err[256];
	int64_t frames_out, t_start, blocks_in, dropped;
} vm;

static void vm_fail(vm *v, const char *fmt, const char *a)
{
	if (!v->failed) {
		v->failed = 1;
		snprintf(v->err, sizeof(v->err), fmt, a ? a : "");
		mp_log("vdec: VP9 stand-in: %s", v->err);
	}
}

/* ---- the threads ------------------------------------------------------------------------------------------------ */
static int write_all(int fd, const uint8_t *p, size_t n)
{
	while (n > 0) {
		const ssize_t k = write(fd, p, n);

		if (k < 0 && errno == EINTR)
			continue;
		if (k <= 0)
			return -1;
		p += k;
		n -= (size_t)k;
	}
	return 0;
}

static void put_le(uint8_t *p, uint64_t v, int n)
{
	int i;

	for (i = 0; i < n; i++)
		p[i] = (uint8_t)(v >> (8 * i));
}

static void writer_main(void *arg)
{
	vm *v = arg;
	uint64_t serial = 0;
	int gen;

	mp_mutex_lock(v->m);
	gen = v->gen;
	for (;;) {
		in_ent e;
		uint8_t hd[12];

		while (v->gen == gen && !v->failed && v->q_r == v->q_w && !v->eos)
			mp_cond_wait(v->c_in, v->m, -1);
		if (v->gen != gen || v->failed)
			break;
		if (v->q_r == v->q_w) {          /* the end: ffmpeg's input closes, the rest comes out */
			if (v->fd_in >= 0) {
				close(v->fd_in);
				v->fd_in = -1;
			}
			break;
		}
		e = v->q[v->q_r % IN_N];
		if (e.shows) {
			while (v->gen == gen && !v->failed && v->p_w - v->p_r >= PTSQ)
				mp_cond_wait(v->c_in, v->m, -1);
			if (v->gen != gen || v->failed)
				break;
			v->ptsq[v->p_w % PTSQ] = e.pts;
			v->p_w++;
		}
		mp_mutex_unlock(v->m);
		put_le(hd, e.len, 4);
		put_le(hd + 4, serial++, 8);
		if (write_all(v->fd_in, hd, sizeof(hd)) != 0 || write_all(v->fd_in, v->in + e.off, e.len) != 0) {
			mp_mutex_lock(v->m);
			if (v->gen == gen)
				vm_fail(v, "ffmpeg nimmt keine Daten mehr an%s", NULL);
			break;
		}
		mp_mutex_lock(v->m);
		if (v->gen != gen)
			break;
		v->q_r++;
	}
	mp_cond_broadcast(v->c_free);
	mp_mutex_unlock(v->m);
}

static int read_rows(FILE *f, uint8_t *dst, int stride, int w, int h)
{
	int y;

	for (y = 0; y < h; y++)
		if (fread(dst + (size_t)y * (size_t)stride, 1, (size_t)w, f) != (size_t)w)
			return -1;
	return 0;
}

static void reader_main(void *arg)
{
	vm *v = arg;
	int gen;

	mp_mutex_lock(v->m);
	gen = v->gen;
	for (;;) {
		int s;
		uint8_t *y;
		const int cw = (v->w + 1) / 2, ch = (v->h + 1) / 2;
		int bad;

		for (;;) {
			for (s = 0; s < v->nframes && v->st[s] != FR_FREE; s++)
				;
			if (s < v->nframes || v->gen != gen || v->failed)
				break;
			mp_cond_wait(v->c_free, v->m, -1);
		}
		if (v->gen != gen || v->failed)
			break;
		v->st[s] = FR_FILL;
		mp_mutex_unlock(v->m);
		y = v->mem + (size_t)s * v->frame_bytes;
		bad = read_rows(v->out, y, v->sy, v->w, v->h) ||
		      read_rows(v->out, y + (size_t)v->sy * (size_t)v->h, v->sc, cw, ch) ||
		      read_rows(v->out, y + (size_t)v->sy * (size_t)v->h + (size_t)v->sc * (size_t)ch, v->sc, cw, ch);
		mp_mutex_lock(v->m);
		if (v->gen != gen) {
			v->st[s] = FR_FREE;
			break;
		}
		if (bad) {
			v->st[s] = FR_FREE;
			if (v->eos && v->q_r == v->q_w && v->fd_in < 0)
				v->out_eof = 1;              /* the end: every picture is out */
			else
				vm_fail(v, "ffmpeg endete mitten im Strom%s", NULL);
			break;
		}
		if (v->p_r == v->p_w) {
			v->pts[s] = INT64_MIN;           /* (more pictures than shown blocks: cannot happen with valid VP9) */
			if (v->dropped++ == 0)
				mp_log("vdec: VP9 stand-in: a picture without a block's pts");
		} else
			v->pts[s] = v->ptsq[v->p_r++ % PTSQ];
		v->st[s] = FR_READY;
		v->ready[v->rd_w++ % NFRAMES] = s;
		v->frames_out++;
		mp_cond_broadcast(v->c_in);       /* (room for pts) */
	}
	mp_mutex_unlock(v->m);
}

/* ---- the ffmpeg instance ---------------------------------------------------------------------------------------- */
static void cloexec(int fd)
{
	fcntl(fd, F_SETFD, fcntl(fd, F_GETFD) | FD_CLOEXEC);
}

static int start_instance(vm *v, int w, int h)
{
	int pin[2] = { -1, -1 }, pout[2] = { -1, -1 };
	posix_spawn_file_actions_t fa;
	const char *ff = getenv("MP_FFMPEG");
	char *argv[24];
	int n = 0, rc;
	uint8_t hd[32];

	if (!ff || !*ff)
		ff = "ffmpeg";
	if (pipe(pin) != 0 || pipe(pout) != 0) {
		if (pin[0] >= 0) {
			close(pin[0]);
			close(pin[1]);
		}
		vm_fail(v, "keine Pipe für ffmpeg%s", NULL);
		return -1;
	}
	cloexec(pin[0]);
	cloexec(pin[1]);
	cloexec(pout[0]);
	cloexec(pout[1]);
#ifdef F_SETNOSIGPIPE
	fcntl(pin[1], F_SETNOSIGPIPE, 1);
#else
	signal(SIGPIPE, SIG_IGN);
#endif
	argv[n++] = (char *)ff;
	argv[n++] = "-hide_banner";
	argv[n++] = "-loglevel";
	argv[n++] = "error";
	argv[n++] = "-f";
	argv[n++] = "ivf";
	argv[n++] = "-i";
	argv[n++] = "pipe:0";
	argv[n++] = "-map";
	argv[n++] = "0:v:0";
	argv[n++] = "-fps_mode";
	argv[n++] = "passthrough";
	argv[n++] = "-f";
	argv[n++] = "rawvideo";
	argv[n++] = "-pix_fmt";
	argv[n++] = "yuv420p";
	argv[n++] = "pipe:1";
	argv[n] = NULL;
	posix_spawn_file_actions_init(&fa);
	posix_spawn_file_actions_adddup2(&fa, pin[0], 0);
	posix_spawn_file_actions_adddup2(&fa, pout[1], 1);
	rc = posix_spawnp(&v->pid, ff, &fa, NULL, argv, environ);
	posix_spawn_file_actions_destroy(&fa);
	close(pin[0]);
	close(pout[1]);
	if (rc != 0) {
		close(pin[1]);
		close(pout[0]);
		v->pid = 0;
		vm_fail(v, "ffmpeg startet nicht (%s)", strerror(rc));
		return -1;
	}
	v->fd_in = pin[1];
	v->out = fdopen(pout[0], "rb");
	if (!v->out) {
		close(pout[0]);
		vm_fail(v, "ffmpeg: keine Ausgabe%s", NULL);
		return -1;
	}
	setvbuf(v->out, NULL, _IOFBF, 1 << 20);
	v->w = w;
	v->h = h;
	/* the IVF file header: DKIF, version 0, 32 bytes, VP90, size, time base 1/1000, frames (unknown), unused */
	memset(hd, 0, sizeof(hd));
	memcpy(hd, "DKIF", 4);
	put_le(hd + 6, 32, 2);
	memcpy(hd + 8, "VP90", 4);
	put_le(hd + 12, (uint64_t)w, 2);
	put_le(hd + 14, (uint64_t)h, 2);
	put_le(hd + 16, 1000, 4);
	put_le(hd + 20, 1, 4);
	if (write_all(v->fd_in, hd, sizeof(hd)) != 0) {
		vm_fail(v, "ffmpeg nimmt keine Daten an%s", NULL);
		return -1;
	}
	v->running = 1;
	v->t_start = mp_time_us();
	v->writer = mp_thread_start(writer_main, v, MP_PRIO_READER, 64 * 1024, "vp9-mac-in");
	v->reader = mp_thread_start(reader_main, v, MP_PRIO_READER, 64 * 1024, "vp9-mac-out");
	if (!v->writer || !v->reader) {
		vm_fail(v, "keine Threads für ffmpeg%s", NULL);
		return -1;
	}
	mp_log("vdec: VP9 stand-in: ffmpeg (pid %d) decodes %d x %d", (int)v->pid, w, h);
	return 0;
}

/* ends the instance (if any): the process killed, the threads joined, the queues empty; with v->m not held */
static void stop_instance(vm *v)
{
	mp_mutex_lock(v->m);
	v->gen++;
	mp_cond_broadcast(v->c_in);
	mp_cond_broadcast(v->c_free);
	mp_mutex_unlock(v->m);
	if (v->pid > 0) {
		int st;

		kill(v->pid, SIGKILL);
		while (waitpid(v->pid, &st, 0) < 0 && errno == EINTR)
			;
		v->pid = 0;
	}
	if (v->writer)
		mp_thread_join(v->writer);
	if (v->reader)
		mp_thread_join(v->reader);
	v->writer = v->reader = NULL;
	if (v->fd_in >= 0)
		close(v->fd_in);
	v->fd_in = -1;
	if (v->out)
		fclose(v->out);
	v->out = NULL;
	v->running = 0;
}

/* ---- the backend ------------------------------------------------------------------------------------------------- */
static void *vm_open(const mp_track *t, int max_w, int max_h, char *err, int errlen)
{
	vm *v = calloc(1, sizeof(*v));
	const int sy = (max_w + ALIGN - 1) & ~(ALIGN - 1), sc = ((max_w + 1) / 2 + ALIGN - 1) & ~(ALIGN - 1);
	int plan[VDEC_STEPS];

	(void)t;
	if (!v) {
		snprintf(err, (size_t)errlen, "zu wenig Speicher");
		return NULL;
	}
	vdec_plan(MP_VCODEC_VP9, max_w, max_h, plan);
	v->nframes = plan[0] > 0 && plan[0] <= NFRAMES ? plan[0] : 10;
	v->fd_in = -1;
	v->max_w = max_w;
	v->max_h = max_h;
	v->sy = sy;
	v->sc = sc;
	v->frame_bytes = (size_t)sy * (size_t)max_h + 2 * (size_t)sc * (size_t)((max_h + 1) / 2);
	v->frame_bytes = (v->frame_bytes + 4095) & ~(size_t)4095;
	v->mem_size = v->frame_bytes * (size_t)v->nframes;
	v->mem = malloc(v->mem_size);
	v->in = malloc(IN_BYTES);
	v->m = mp_mutex_new();
	v->c_in = mp_cond_new();
	v->c_free = mp_cond_new();
	if (!v->mem || !v->in || !v->m || !v->c_in || !v->c_free) {
		free(v->mem);
		free(v->in);
		if (v->c_in)
			mp_cond_free(v->c_in);
		if (v->c_free)
			mp_cond_free(v->c_free);
		if (v->m)
			mp_mutex_free(v->m);
		free(v);
		snprintf(err, (size_t)errlen, "zu wenig Speicher");
		return NULL;
	}
	mp_log("vdec: VP9 stand-in (ffmpeg through pipes) for %d x %d: %d buffers, %u MB", max_w, max_h, v->nframes,
	       (unsigned)(v->mem_size >> 20));
	return v;
}

/* room for n bytes in the input ring (contiguous); the offset or -1. With v->m held. */
static int64_t in_room(const vm *v, uint32_t n)
{
	uint32_t r;

	if (v->q_r == v->q_w)
		return n <= IN_BYTES ? 0 : -1;
	if (v->q_w - v->q_r >= IN_N)
		return -1;
	r = v->q[v->q_r % IN_N].off;
	if (v->in_wpos >= r) {
		if (IN_BYTES - v->in_wpos >= n)
			return v->in_wpos;
		return r > n ? 0 : -1;
	}
	return r - v->in_wpos > n ? (int64_t)v->in_wpos : -1;
}

static int vm_feed(void *hp, const uint8_t *data, int size, int64_t pts, int key)
{
	vm *v = hp;
	vdec_vp9_info i;
	int64_t at;

	(void)key;
	if (vdec_vp9_parse(data, size, &i) != 0) {
		if (v->dropped++ < 4)
			mp_log("vdec: VP9 stand-in: a block that is no VP9 frame (%d bytes) - dropped", size);
		return 0;
	}
	mp_mutex_lock(v->m);
	if (v->failed) {
		mp_mutex_unlock(v->m);
		return -2;
	}
	if (!v->started) {
		if (!i.key || i.width <= 0) {
			mp_mutex_unlock(v->m);
			return 0;                    /* before the first key frame: dropped (as TEE VP9) */
		}
		if (i.profile != 0 || i.width > v->max_w || i.height > v->max_h) {
			char why[96];

			snprintf(why, sizeof(why), "VP9 Profil %d, %d x %d (eingerichtet für %d x %d)", i.profile, i.width,
			         i.height, v->max_w, v->max_h);
			vm_fail(v, "%s wird nicht unterstützt", why);
			mp_mutex_unlock(v->m);
			return -2;
		}
		mp_mutex_unlock(v->m);
		if (start_instance(v, i.width, i.height) != 0)
			return -2;
		mp_mutex_lock(v->m);
		v->started = 1;
	} else if (i.key && i.width > 0 && (i.width != v->w || i.height != v->h)) {
		vm_fail(v, "VP9: Größenwechsel im Mac-Ersatz nicht unterstützt%s", NULL);
		mp_mutex_unlock(v->m);
		return -2;
	}
	if ((uint32_t)size > IN_BYTES / 2) {
		mp_mutex_unlock(v->m);
		if (v->dropped++ < 4)
			mp_log("vdec: VP9 stand-in: a block of %d bytes is larger than half the input - dropped", size);
		return 0;
	}
	at = in_room(v, (uint32_t)size);
	if (at < 0) {
		mp_mutex_unlock(v->m);
		return 1;                        /* full: again later */
	}
	memcpy(v->in + at, data, (size_t)size);
	v->q[v->q_w % IN_N].off = (uint32_t)at;
	v->q[v->q_w % IN_N].len = (uint32_t)size;
	v->q[v->q_w % IN_N].pts = pts;
	v->q[v->q_w % IN_N].shows = i.shows;
	v->q_w++;
	v->in_wpos = (uint32_t)at + (uint32_t)size;
	v->blocks_in++;
	mp_cond_broadcast(v->c_in);
	mp_mutex_unlock(v->m);
	return 0;
}

static void vm_end(void *hp)
{
	vm *v = hp;

	mp_mutex_lock(v->m);
	v->eos = 1;
	if (!v->started)
		v->out_eof = 1;                  /* (no key frame ever: nothing comes) */
	mp_cond_broadcast(v->c_in);
	mp_mutex_unlock(v->m);
}

static int vm_get(void *hp, mp_vframe *f)
{
	vm *v = hp;
	int s, r;

	mp_mutex_lock(v->m);
	if (v->rd_r == v->rd_w) {
		r = v->failed ? -2 : v->out_eof ? -1 : 0;
		mp_mutex_unlock(v->m);
		return r;
	}
	s = v->ready[v->rd_r++ % NFRAMES];
	v->st[s] = FR_HELD;
	f->planes.y = v->mem + (size_t)s * v->frame_bytes;
	f->planes.stride_y = v->sy;
	f->planes.stride_c = v->sc;
	f->planes.u = f->planes.y + (size_t)f->planes.stride_y * (size_t)v->h;
	f->planes.v = f->planes.u + (size_t)f->planes.stride_c * (size_t)((v->h + 1) / 2);
	f->planes.width = v->w;
	f->planes.height = v->h;
	f->pts_us = v->pts[s];
	f->key = -1;
	f->priv[0] = (void *)(intptr_t)(s + 1);
	mp_mutex_unlock(v->m);
	return 1;
}

static void vm_release(void *hp, const mp_vframe *f)
{
	vm *v = hp;
	const int s = (int)(intptr_t)f->priv[0] - 1;

	if (s < 0 || s >= v->nframes)
		return;
	mp_mutex_lock(v->m);
	if (v->st[s] == FR_HELD) {
		v->st[s] = FR_FREE;
		mp_cond_broadcast(v->c_free);
	}
	mp_mutex_unlock(v->m);
}

static int vm_flush(void *hp)
{
	vm *v = hp;
	int i;

	stop_instance(v);
	mp_mutex_lock(v->m);
	v->q_r = v->q_w = 0;
	v->in_wpos = 0;
	v->p_r = v->p_w = 0;
	v->rd_r = v->rd_w = 0;
	for (i = 0; i < v->nframes; i++)
		v->st[i] = FR_FREE;
	v->started = v->eos = v->out_eof = 0;
	i = v->failed ? -1 : 0;
	mp_mutex_unlock(v->m);
	return i;
}

static void vm_memory(void *hp, void **base, size_t *size)
{
	vm *v = hp;

	*base = v->mem;
	*size = v->mem_size;
}

static const char *vm_error(void *hp)
{
	vm *v = hp;

	return v->failed ? v->err : NULL;
}

static void vm_info(void *hp, vdec_info *i)
{
	vm *v = hp;
	int64_t dt;

	mp_mutex_lock(v->m);
	dt = v->running ? mp_time_us() - v->t_start : 0;
	snprintf(i->name, sizeof(i->name), "VP9 (ffmpeg, Mac)");
	i->fps = dt > 0 ? (double)v->frames_out * 1e6 / (double)dt : 0.0;
	i->buffers = v->nframes;
	i->memory = v->mem_size;
	mp_mutex_unlock(v->m);
}

static void vm_close(void *hp)
{
	vm *v = hp;

	stop_instance(v);
	mp_log("vdec: VP9 stand-in closes: %lld blocks in, %lld pictures out", (long long)v->blocks_in,
	       (long long)v->frames_out);
	mp_cond_free(v->c_in);
	mp_cond_free(v->c_free);
	mp_mutex_free(v->m);
	free(v->in);
	free(v->mem);
	free(v);
}

const vdec_ops vdec_vp9_ops = {
	"VP9", vm_open, vm_feed, vm_end, vm_get, vm_release, vm_flush, NULL, vm_memory, vm_error, vm_info, vm_close
};
