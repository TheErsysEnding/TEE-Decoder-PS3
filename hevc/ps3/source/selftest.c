/* TEE HEVC SPU Test - the self-test (selftest.h): thp_plat with the SPU program spu_echo on 1 - 6 SPEs.

   Every job is checked in full: the answer word (its job's number, in the SPE's order, status 0, the answer port),
   the result the program put (its own count of the jobs it took, the argument it was started with, its
   decrementer ticks equal to the answer's data1 and within the PPU's send-to-answer time), and for a copy job every
   output word against the transform of the input and the guard bytes behind the output. The spin jobs check the
   decrementer against the timebase (a spin of n decrementer ticks takes at least n and not much more than n
   timebase ticks) and that the SPEs run side by side. The SPEs get the jobs in flight as the stage-1 flow will:
   the job's address into the mailbox, the answer through the event queue. */
#include "selftest.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <ppu-types.h>
#include <sys/file.h>

#include "echo_job.h"
#include "log.h"
#include "thp_plat.h"
#include "spu_echo_bin.h"               /* spu_echo_bin[]: the SPU program (Makefile: build/spu/spu_echo.bin) */

#define DEPTH          2                /* jobs in flight per SPE (thp_plat.h allows 3) */
#define ANSWER_US      5000000          /* no answer for 5 s: the SPE hangs */
#define LAT_JOBS       50               /* round trip: 16-byte jobs per SPE, one job at a time over all SPEs */
#define DATA_JOBS      300              /* data: jobs per SPE, DEPTH in flight on each */
#define SHORT_JOBS     24               /* the data check after a stop, a restart, the reopening */
#define SPIN_US        20000            /* the side-by-side spin */
#define GUARD          128              /* bytes behind a job's output that its SPE must leave alone */
#define ARG_TAG        0x5EE00000u      /* the program's arg1: ARG_TAG | the SPE's number */
#define MAX_FAIL_LINES 40
#define ALL_SPES       ((1u << THP_MAX_SPES) - 1)

typedef struct {
	echo_job *job;
	echo_result *res;
	uint32_t *in, *out;
	uint32_t seq, op, size, key, spin_ticks;
	uint32_t nth;                       /* the program's count of jobs once it has taken this one */
	uint32_t sum_in;                    /* the sum of the input words */
	uint64_t t_send;
	int busy;
} slot_t;

typedef struct {
	slot_t slot[DEPTH];
	int fifo[DEPTH], head, n;           /* the slots in flight, oldest first (an SPE answers in order) */
	uint32_t sent;                      /* job words since its program started = its exit status at a stop */
} spe_t;

typedef struct {
	uint32_t n, rt_min, rt_max;         /* round trips in timebase ticks */
	uint64_t rt_sum, spu_sum, bytes;
	uint32_t *rts, rts_cap, rts_n;      /* the round trips kept for percentiles (or NULL) */
} stat_t;

typedef struct {                        /* one line of the summary per SPE count */
	double p50, p99, max, mbs, spin_ms;
} row_t;

static spe_t spes[THP_MAX_SPES];
static row_t rows[THP_MAX_SPES + 1];
static int prog = -1;
static uint32_t seq_next, jobs_checked;
static int fails, fail_lines, hung, incomplete;
static const volatile int *cancel_flag;
static double mhz = 79.8;

static const uint32_t sizes[] = { 16, 32, 48, 64, 128, 256, 512, 1024, 4096, 16384, 16400, 32768 };
#define NSIZES ((uint32_t)(sizeof(sizes) / sizeof(sizes[0])))

static void fail(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

static void fail(const char *fmt, ...)
{
	char buf[512];
	va_list ap;

	fails++;
	if (fail_lines >= MAX_FAIL_LINES) {
		if (fail_lines++ == MAX_FAIL_LINES)
			log_line("SELFTEST FAIL: (more failures, not logged)");
		return;
	}
	fail_lines++;
	va_start(ap, fmt);
	vsnprintf(buf, sizeof(buf), fmt, ap);
	va_end(ap);
	log_line("SELFTEST FAIL: %s", buf);
}

static int cancelled(void)
{
	return cancel_flag && *cancel_flag;
}

static int stop_now(void)
{
	return hung || incomplete || cancelled();
}

static double us(uint64_t ticks)
{
	return (double)ticks / mhz;
}

static int flag(const char *dir, const char *name)
{
	char path[256];
	sysFSStat st;

	snprintf(path, sizeof(path), "%s/%s", dir, name);
	return sysLv2FsStat(path, &st) == 0;
}

static void stat_init(stat_t *s, uint32_t *rts, uint32_t cap)
{
	memset(s, 0, sizeof(*s));
	s->rt_min = 0xFFFFFFFFu;
	s->rts = rts;
	s->rts_cap = cap;
}

static int cmp_u32(const void *a, const void *b)
{
	const uint32_t x = *(const uint32_t *)a, y = *(const uint32_t *)b;

	return x < y ? -1 : x > y;
}

/* ---- the jobs' memory ---------------------------------------------------------------------------------------- */

static int alloc_all(void)
{
	int k, s;

	for (k = 0; k < THP_MAX_SPES; k++)
		for (s = 0; s < DEPTH; s++) {
			slot_t *sl = &spes[k].slot[s];

			sl->job = thp_alloc(sizeof(echo_job), 128);
			sl->res = thp_alloc(sizeof(echo_result), 128);
			sl->in = thp_alloc(ECHO_MAX_BYTES, 128);
			sl->out = thp_alloc(ECHO_MAX_BYTES + GUARD, 128);
			if (!sl->job || !sl->res || !sl->in || !sl->out)
				return -1;
		}
	return 0;
}

static void free_all(void)
{
	int k, s;

	for (k = 0; k < THP_MAX_SPES; k++)
		for (s = 0; s < DEPTH; s++) {
			slot_t *sl = &spes[k].slot[s];

			thp_free(sl->job);
			thp_free(sl->res);
			thp_free(sl->in);
			thp_free(sl->out);
			memset(sl, 0, sizeof(*sl));
		}
}

/* ---- SPEs and jobs ------------------------------------------------------------------------------------------- */

static void forget_jobs(int k)
{
	int s;

	spes[k].head = spes[k].n = 0;
	for (s = 0; s < DEPTH; s++)
		spes[k].slot[s].busy = 0;
}

static int inflight(uint32_t mask)
{
	int k, n = 0;

	for (k = 0; k < THP_MAX_SPES; k++)
		if (mask & (1u << k))
			n += spes[k].n;
	return n;
}

static int st_start(int k)
{
	const uint64_t args[4] = { ARG_TAG | (uint32_t)k, 0, 0, 0 };

	if (thp_spe_start(k, prog, args) != 0) {
		fail("SPE %d did not start", k);
		incomplete = 1;
		return -1;
	}
	spes[k].sent = 0;
	forget_jobs(k);
	return 0;
}

/* a stop the program must answer by ending, with its count of jobs as the exit status */
static int st_stop(int k)
{
	int st = -1;
	const int r = thp_spe_stop(k, THP_STOP_WAIT_US, &st);

	if (r != 0)
		fail("SPE %d: its stop gave %d (expected 0: the program ends by itself)", k, r);
	else if ((uint32_t)st != spes[k].sent)
		fail("SPE %d: exit status %d, but %u jobs went to it", k, st, (unsigned)spes[k].sent);
	if (thp_spe_state(k) != 0)
		fail("SPE %d: state %d after its stop", k, thp_spe_state(k));
	forget_jobs(k);
	return r;
}

static uint32_t xorshift(uint32_t *x)
{
	*x ^= *x << 13;
	*x ^= *x >> 17;
	*x ^= *x << 5;
	return *x;
}

static int send_job(int k, uint32_t op, uint32_t size, uint32_t spin_ticks)
{
	spe_t *p = &spes[k];
	slot_t *sl = NULL;
	uint32_t i, x, sum = 0;
	int s;

	for (s = 0; s < DEPTH; s++)
		if (!p->slot[s].busy) {
			sl = &p->slot[s];
			break;
		}
	if (!sl) {
		fail("SPE %d: no free job slot (the self-test's own bookkeeping)", k);
		incomplete = 1;
		return -1;
	}
	sl->seq = ++seq_next;
	sl->op = op;
	sl->size = op == ECHO_OP_COPY ? size : 0;
	sl->spin_ticks = op == ECHO_OP_SPIN ? spin_ticks : 0;
	sl->key = (sl->seq * 0x01000193u) ^ 0xA5A5A5A5u;
	if (op == ECHO_OP_COPY) {
		x = (sl->seq * 0x9E3779B9u) ^ ((uint32_t)(k + 1) * 0x85EBCA6Bu);
		if (x == 0)
			x = 1;
		for (i = 0; i < sl->size / 4; i++) {
			sl->in[i] = xorshift(&x);
			sum += sl->in[i];
		}
		memset(sl->out, 0xA5, sl->size);
		memset((uint8_t *)sl->out + sl->size, 0x5A, GUARD);
	}
	sl->sum_in = sum;
	memset(sl->res, 0, sizeof(*sl->res));
	memset(sl->job, 0, sizeof(*sl->job));
	sl->job->magic = ECHO_JOB_MAGIC;
	sl->job->seq = sl->seq;
	sl->job->op = op;
	sl->job->size = sl->size;
	sl->job->key = sl->key;
	sl->job->spin_ticks = sl->spin_ticks;
	sl->job->in_ea = thp_ea(sl->in);
	sl->job->out_ea = thp_ea(sl->out);
	sl->job->result_ea = thp_ea(sl->res);
	sl->nth = p->sent + 1;
	sl->t_send = thp_ticks();
	if (thp_spe_send(k, thp_ea(sl->job)) != 0) {    /* (thp_spe_send makes the stores above visible first) */
		fail("SPE %d: job %u did not go into its mailbox", k, (unsigned)sl->seq);
		incomplete = 1;
		return -1;
	}
	p->sent++;
	sl->busy = 1;
	p->fifo[(p->head + p->n) % DEPTH] = s;
	p->n++;
	return 0;
}

/* the next answer: its SPE (ev, *t_recv), or -1 when none came within ANSWER_US (hung) */
static int wait_answer(thp_event *ev, uint64_t *t_recv)
{
	char where[96];
	int r, k, len;

	for (;;) {
		r = thp_wait(ANSWER_US, ev);
		*t_recv = thp_ticks();
		if (r == THP_EV_SPE)
			return ev->spe;
		if (r == THP_EV_WAKE) {
			fail("a wake-up that nobody sent");
			continue;
		}
		where[0] = 0;
		for (k = 0, len = 0; k < THP_MAX_SPES; k++)
			if (spes[k].n && len < (int)sizeof(where) - 24)
				len += snprintf(where + len, sizeof(where) - (size_t)len, " SPE %d: %d", k, spes[k].n);
		if (r == THP_EV_NONE)
			fail("no answer within %d s (in flight:%s) - an SPE hangs", ANSWER_US / 1000000, where);
		else
			fail("waiting for the answers failed (in flight:%s)", where);
		hung = 1;
		return -1;
	}
}

static void check_answer(const thp_event *ev, uint64_t t_recv, stat_t *st)
{
	const int k = ev->spe;
	spe_t *p;
	slot_t *sl;
	const echo_result *r;
	uint32_t rt, i, bad = 0, first = 0, sum = 0;

	if (k < 0 || k >= THP_MAX_SPES || spes[k].n == 0) {
		fail("SPE %d answered (word 0x%06x) with no job of it in flight", k, (unsigned)ev->word);
		return;
	}
	p = &spes[k];
	sl = &p->slot[p->fifo[p->head]];
	p->head = (p->head + 1) % DEPTH;
	p->n--;
	sl->busy = 0;
	jobs_checked++;
	r = sl->res;
	rt = (uint32_t)(t_recv - sl->t_send);
	st->n++;
	st->rt_sum += rt;
	st->spu_sum += r->ticks_total;
	st->bytes += sl->size;
	if (rt < st->rt_min)
		st->rt_min = rt;
	if (rt > st->rt_max)
		st->rt_max = rt;
	if (st->rts && st->rts_n < st->rts_cap)
		st->rts[st->rts_n++] = rt;

	if (ev->port != THP_EVENT_PORT)
		fail("SPE %d: job %u answered through port %u", k, (unsigned)sl->seq, (unsigned)ev->port);
	if (THP_ANSWER_SEQ(ev->word) != (sl->seq & 0xFFFFu) || THP_ANSWER_STATUS(ev->word) != ECHO_OK) {
		fail("SPE %d: answer word 0x%06x for job %u (expected number 0x%04x, status 0) - lost, doubled or out of "
		     "order", k, (unsigned)ev->word, (unsigned)sl->seq, (unsigned)(sl->seq & 0xFFFFu));
		return;
	}
	if (r->magic != ECHO_RESULT_MAGIC || r->seq != sl->seq || r->op != sl->op || r->status != ECHO_OK ||
	    r->size != sl->size) {
		fail("SPE %d: job %u's result: magic 0x%08x, number %u, operation %u, status %u, size %u", k,
		     (unsigned)sl->seq, (unsigned)r->magic, (unsigned)r->seq, (unsigned)r->op, (unsigned)r->status,
		     (unsigned)r->size);
		return;
	}
	if (r->arg != (ARG_TAG | (uint32_t)k))
		fail("SPE %d: its program says it was started as 0x%08x", k, (unsigned)r->arg);
	if (r->jobs != sl->nth)
		fail("SPE %d: job %u was its program's job %u, expected %u (one lost or taken twice)", k, (unsigned)sl->seq,
		     (unsigned)r->jobs, (unsigned)sl->nth);
	if (ev->data1 != r->ticks_total)
		fail("SPE %d: job %u: the answer says %u ticks, the result %u", k, (unsigned)sl->seq, (unsigned)ev->data1,
		     (unsigned)r->ticks_total);
	if (r->ticks_total > rt + 800)   /* (10 us of slack) */
		fail("SPE %d: job %u: %u decrementer ticks on the SPE, but only %u timebase ticks from its send to its "
		     "answer", k, (unsigned)sl->seq, (unsigned)r->ticks_total, (unsigned)rt);
	if (sl->op == ECHO_OP_COPY) {
		const uint32_t nw = sl->size / 4;
		const uint8_t *g = (const uint8_t *)sl->out + sl->size;

		if (r->sum_in != sl->sum_in)
			fail("SPE %d: job %u: the SPE read other data (sum 0x%08x, expected 0x%08x)", k, (unsigned)sl->seq,
			     (unsigned)r->sum_in, (unsigned)sl->sum_in);
		for (i = 0; i < nw; i++) {
			const uint32_t want = echo_word(sl->in[i], sl->key, i);

			sum += want;
			if (sl->out[i] != want) {
				if (bad++ == 0)
					first = i;
			}
		}
		if (bad)
			fail("SPE %d: job %u (%u bytes): %u of %u words wrong, the first at word %u (0x%08x, expected 0x%08x)",
			     k, (unsigned)sl->seq, (unsigned)sl->size, (unsigned)bad, (unsigned)nw, (unsigned)first,
			     (unsigned)sl->out[first], (unsigned)echo_word(sl->in[first], sl->key, first));
		if (r->sum_out != sum)
			fail("SPE %d: job %u: the SPE's sum of its output 0x%08x, expected 0x%08x", k, (unsigned)sl->seq,
			     (unsigned)r->sum_out, (unsigned)sum);
		for (i = 0; i < GUARD; i++)
			if (g[i] != 0x5A) {
				fail("SPE %d: job %u wrote behind its %u bytes (byte %u after them)", k, (unsigned)sl->seq,
				     (unsigned)sl->size, (unsigned)i);
				break;
			}
	} else {
		const uint32_t slack = sl->spin_ticks / 4 + (uint32_t)(50000 * mhz);   /* a quarter more, + 50 ms */

		if (r->ticks_work < sl->spin_ticks)
			fail("SPE %d: job %u spun %u of %u ticks", k, (unsigned)sl->seq, (unsigned)r->ticks_work,
			     (unsigned)sl->spin_ticks);
		if (rt < sl->spin_ticks)
			fail("SPE %d: a spin of %u decrementer ticks came back after %u timebase ticks: the decrementer runs "
			     "faster than the timebase", k, (unsigned)sl->spin_ticks, (unsigned)rt);
		else if (rt - sl->spin_ticks > slack)
			fail("SPE %d: a spin of %u decrementer ticks came back after %u timebase ticks: the decrementer runs "
			     "slower than the timebase", k, (unsigned)sl->spin_ticks, (unsigned)rt);
	}
}

/* answers until no job of the SPEs in mask is in flight (or one hangs) */
static void collect(uint32_t mask, stat_t *st)
{
	thp_event ev;
	uint64_t t;

	while (!hung && inflight(mask) > 0) {
		if (wait_answer(&ev, &t) < 0)
			return;
		check_answer(&ev, t, st);
	}
}

/* ---- the phases ---------------------------------------------------------------------------------------------- */

/* the round trip of a 16-byte job, one job at a time, the SPEs in turn */
static void phase_latency(const char *what, uint32_t mask, int nspe, row_t *row)
{
	uint32_t rts[LAT_JOBS * THP_MAX_SPES];
	stat_t st;
	int i, k = -1;

	stat_init(&st, rts, LAT_JOBS * THP_MAX_SPES);
	for (i = 0; i < LAT_JOBS * nspe && !stop_now(); i++) {
		do
			k = (k + 1) % THP_MAX_SPES;
		while (!(mask & (1u << k)));
		if (send_job(k, ECHO_OP_COPY, 16, 0) != 0)
			break;
		collect(mask, &st);
	}
	if (st.rts_n == 0)
		return;
	qsort(rts, st.rts_n, sizeof(rts[0]), cmp_u32);
	row->p50 = us(rts[(st.rts_n - 1) * 50 / 100]);
	row->p99 = us(rts[(st.rts_n - 1) * 99 / 100]);
	row->max = us(rts[st.rts_n - 1]);
	log_line("SELFTEST %s round trip: %u jobs of 16 bytes, one at a time: min %.1f us, p50 %.1f, p99 %.1f, max %.1f; "
	         "%.2f us of it on the SPE", what, (unsigned)st.n, us(rts[0]), row->p50, row->p99, row->max,
	         us(st.spu_sum) / st.n);
}

/* jobs_per_spe copy jobs of every size on each SPE in mask, DEPTH in flight on each */
static void phase_data(const char *what, uint32_t mask, int jobs_per_spe, row_t *row)
{
	int left[THP_MAX_SPES], k, d;
	uint32_t c[THP_MAX_SPES];
	thp_event ev;
	stat_t st;
	uint64_t t0, t1, t;
	double ms;

	stat_init(&st, NULL, 0);
	for (k = 0; k < THP_MAX_SPES; k++) {
		left[k] = mask & (1u << k) ? jobs_per_spe : 0;
		c[k] = (uint32_t)k;              /* every SPE starts at another size */
	}
	t0 = thp_ticks();
	for (k = 0; k < THP_MAX_SPES && !stop_now(); k++)
		for (d = 0; d < DEPTH && left[k] > 0 && !stop_now(); d++)
			if (send_job(k, ECHO_OP_COPY, sizes[c[k]++ % NSIZES], 0) == 0)
				left[k]--;
	while (!hung && inflight(mask) > 0) {
		k = wait_answer(&ev, &t);
		if (k < 0)
			break;
		check_answer(&ev, t, &st);
		if (k < THP_MAX_SPES && left[k] > 0 && !stop_now() && send_job(k, ECHO_OP_COPY, sizes[c[k]++ % NSIZES], 0) == 0)
			left[k]--;
	}
	t1 = thp_ticks();
	if (st.n == 0)
		return;
	ms = us(t1 - t0) / 1000.0;
	if (row)
		row->mbs = ms > 0 ? (double)st.bytes / 1e3 / ms : 0;
	log_line("SELFTEST %s data: %u jobs (16 B .. 32 KB, %d in flight per SPE), %.2f MB each way checked in %.1f ms; "
	         "turnaround min %.1f us, mean %.1f, max %.1f; %.1f us a job on the SPE", what, (unsigned)st.n, DEPTH,
	         (double)st.bytes / 1e6, ms, us(st.rt_min), us(st.rt_sum) / st.n, us(st.rt_max), us(st.spu_sum) / st.n);
}

/* every SPE in mask spins SPIN_US at the same time: about SPIN_US in all, not nspe times it */
static void phase_spin(const char *what, uint32_t mask, int nspe, row_t *row)
{
	const uint32_t spin = (uint32_t)(SPIN_US * mhz);
	stat_t st;
	uint64_t t0, t1;
	double el;
	int k;

	stat_init(&st, NULL, 0);
	for (k = 0; k < THP_MAX_SPES && !stop_now(); k++)    /* (once on every SPE first: RPCS3 compiles the code) */
		if (mask & (1u << k))
			send_job(k, ECHO_OP_SPIN, 0, (uint32_t)(500 * mhz));
	collect(mask, &st);
	stat_init(&st, NULL, 0);
	t0 = thp_ticks();
	for (k = 0; k < THP_MAX_SPES && !stop_now(); k++)
		if (mask & (1u << k))
			send_job(k, ECHO_OP_SPIN, 0, spin);
	collect(mask, &st);
	t1 = thp_ticks();
	if (st.n == 0)
		return;
	el = us(t1 - t0) / 1000.0;
	if (row)
		row->spin_ms = el;
	if (nspe >= 2 && el >= 0.9 * nspe * (SPIN_US / 1000.0))
		fail("%s: the SPEs did not spin side by side: %d x %.1f ms took %.1f ms", what, nspe, SPIN_US / 1000.0, el);
	log_line("SELFTEST %s spin: %u x %.1f ms side by side in %.2f ms (the decrementer kept the timebase's pace)", what,
	         (unsigned)st.n, SPIN_US / 1000.0, el);
}

/* ---- the single tests ---------------------------------------------------------------------------------------- */

static void test_timebase(void)
{
	uint64_t t0, t1, u0, u1, prev, t;
	double rate;
	int i, back = 0;

	mhz = thp_tick_mhz();
	if (!(mhz > 10.0 && mhz < 1000.0)) {
		fail("the timebase says %.3f MHz", mhz);
		mhz = 79.8;                      /* (only for the numbers below) */
	}
	prev = thp_ticks();
	for (i = 0; i < 10000; i++) {
		t = thp_ticks();
		if (t < prev)
			back++;
		prev = t;
	}
	if (back)
		fail("the timebase went back %d times in 10000 reads", back);
	t0 = thp_ticks();
	u0 = thp_time_us();
	thp_sleep_us(200000);
	t1 = thp_ticks();
	u1 = thp_time_us();
	rate = u1 > u0 ? (double)(t1 - t0) / (double)(u1 - u0) : 0;
	if (rate < mhz * 0.98 || rate > mhz * 1.02)
		fail("over %.1f ms of system time the timebase ran at %.3f MHz, not %.3f", (double)(u1 - u0) / 1000.0, rate,
		     mhz);
	log_line("SELFTEST timebase: %.3f MHz; over %.1f ms of system time it ran at %.3f MHz; it never went back", mhz,
	         (double)(u1 - u0) / 1000.0, rate);
}

static void wake_later(void *arg)
{
	(void)arg;
	thp_sleep_us(30000);
	thp_wake();
}

static void test_waits(void)
{
	thp_event ev;
	uint64_t t0;
	double none_ms = 0, wake_ms = 0;
	void *th;
	int r, r2;

	t0 = thp_time_us();
	r = thp_wait(20000, &ev);
	none_ms = (double)(thp_time_us() - t0) / 1000.0;
	if (r != THP_EV_NONE || none_ms < 10.0 || none_ms > 2000.0)
		fail("a wait of 20 ms with nothing to come gave %d after %.1f ms", r, none_ms);
	th = thp_thread_start(wake_later, NULL, 1000, 0, "st_wake");
	if (!th) {
		fail("no thread for the wake-up test");
	} else {
		t0 = thp_time_us();
		r = thp_wait(2000000, &ev);
		wake_ms = (double)(thp_time_us() - t0) / 1000.0;
		thp_thread_join(th);
		if (r != THP_EV_WAKE || wake_ms < 15.0 || wake_ms > 1500.0)
			fail("a wake-up from another thread 30 ms later: %d after %.1f ms", r, wake_ms);
	}
	thp_wake();
	thp_wake();
	r = thp_wait(100000, &ev);
	r2 = thp_wait(20000, &ev);
	if (r != THP_EV_WAKE || r2 != THP_EV_NONE)
		fail("two wake-ups in a row gave %d, then %d (expected one wake-up only)", r, r2);
	log_line("SELFTEST waits: nothing for 20 ms -> none after %.1f ms; a wake-up from another thread after %.1f ms; "
	         "two in a row -> one", none_ms, wake_ms);
}

/* with every SPE running: one stopped and started again while the others work; an answer left in the queue at a
   stop is dropped there and never handed out later */
static void test_stop_restart(void)
{
	thp_stats a, b;
	thp_event ev;
	int r;

	st_stop(2);
	phase_data("without SPE 2", ALL_SPES & ~(1u << 2), SHORT_JOBS, NULL);
	if (stop_now() || st_start(2) != 0)
		return;
	phase_data("SPE 2 again", ALL_SPES, SHORT_JOBS, NULL);
	if (stop_now())
		return;
	thp_get_stats(&a);
	if (send_job(5, ECHO_OP_COPY, 4096, 0) != 0)
		return;
	st_stop(5);                          /* (the program answers the job, then takes the stop word) */
	thp_get_stats(&b);
	if (b.dropped - a.dropped != 1)
		fail("SPE 5's stop dropped %u answers (expected its 1)", (unsigned)(b.dropped - a.dropped));
	r = thp_wait(50000, &ev);
	if (r != THP_EV_NONE)
		fail("after SPE 5's stop thp_wait gave %d (SPE %d, word 0x%06x): an old answer came out", r, ev.spe,
		     (unsigned)ev.word);
	if (stop_now() || st_start(5) != 0)
		return;
	phase_data("SPE 5 again", ALL_SPES, SHORT_JOBS, NULL);
	if (!stop_now())
		log_line("SELFTEST stop/restart: SPE 2 stopped while the others ran (exit status = its jobs) and started "
		         "again; SPE 5's answer still in the queue at its stop dropped there, none came out later");
}

static void test_refusals_and_stop_all(void)
{
	thp_stats a, b;
	int k, r, bad = fails;

	if (thp_spe_send(0, 0) != -1)        /* (0 is the stop word: only thp_spe_stop sends it) */
		fail("thp_spe_send took the stop word 0 as a job");
	thp_get_stats(&a);
	r = thp_spes_stop_all(THP_STOP_WAIT_US);
	thp_get_stats(&b);
	if (r != 0 || b.stopped - a.stopped != THP_MAX_SPES || b.terminated != a.terminated || b.lost != a.lost)
		fail("stopping all %d SPEs: %d not by themselves; %u ended, %u terminated, %u lost", THP_MAX_SPES, r,
		     (unsigned)(b.stopped - a.stopped), (unsigned)(b.terminated - a.terminated),
		     (unsigned)(b.lost - a.lost));
	for (k = 0; k < THP_MAX_SPES; k++) {
		if (thp_spe_state(k) != 0)
			fail("SPE %d: state %d after the stop of all", k, thp_spe_state(k));
		forget_jobs(k);
	}
	if (thp_spe_send(3, 0x10000) != -1)
		fail("thp_spe_send to a stopped SPE did not refuse");
	if (thp_spe_stop(3, 1000, NULL) != -1)
		fail("thp_spe_stop of a stopped SPE did not refuse");
	if (fails == bad)
		log_line("SELFTEST stop of all: %d SPEs ended by themselves at once; the stop word as a job, a job for a "
		         "stopped SPE and the stop of a stopped SPE refused", THP_MAX_SPES);
}

/* SELFTEST_TERM: programs that do not end are terminated, and the SPE works again afterwards */
static void test_terminate(void)
{
	thp_stats a, b;
	thp_event ev;
	uint64_t t0;
	double ms1, ms2;
	int r, st, bad = fails;

	log_line("SELFTEST terminate: two spins on SPE 0 that do not end in time (the thp lines on terminating them are "
	         "this test's)");
	thp_get_stats(&a);
	/* no time given: terminated at once */
	if (st_start(0) != 0 || send_job(0, ECHO_OP_SPIN, 0, (uint32_t)(10e6 * mhz)) != 0)
		return;
	thp_sleep_us(2000);
	t0 = thp_time_us();
	r = thp_spe_stop(0, 0, &st);
	ms1 = (double)(thp_time_us() - t0) / 1000.0;
	if (r != 1 || ms1 > 1500.0)
		fail("a 10 s spin stopped at once: %d after %.1f ms (expected 1: terminated)", r, ms1);
	forget_jobs(0);
	/* more than the time given: terminated after it */
	if (st_start(0) != 0 || send_job(0, ECHO_OP_SPIN, 0, (uint32_t)(3e6 * mhz)) != 0)
		return;
	t0 = thp_time_us();
	r = thp_spe_stop(0, 200000, &st);
	ms2 = (double)(thp_time_us() - t0) / 1000.0;
	if (r != 1 || ms2 < 150.0 || ms2 > 2500.0)
		fail("a 3 s spin given 200 ms to end: %d after %.1f ms (expected 1: terminated after 200 ms)", r, ms2);
	forget_jobs(0);
	/* the SPE works again */
	if (st_start(0) != 0)
		return;
	phase_data("SPE 0 after the terminates", 1u, SHORT_JOBS, NULL);
	st_stop(0);
	thp_get_stats(&b);
	if (b.terminated - a.terminated != 2 || b.lost != a.lost)
		fail("the terminate tests: %u terminated (expected 2), %u lost", (unsigned)(b.terminated - a.terminated),
		     (unsigned)(b.lost - a.lost));
	r = thp_wait(50000, &ev);
	if (r != THP_EV_NONE)
		fail("after the terminates thp_wait gave %d (SPE %d, word 0x%06x)", r, ev.spe, (unsigned)ev.word);
	if (fails == bad)
		log_line("SELFTEST terminate: a 10 s spin terminated at once (%.1f ms), a 3 s spin given 200 ms terminated "
		         "after %.1f ms; SPE 0 works again", ms1, ms2);
}

/* the platform shut down and opened again (as a player does from stream to stream) */
static void test_reopen(void)
{
	thp_shutdown();
	if (thp_init() != 0) {
		fail("thp_init after thp_shutdown failed");
		incomplete = 1;
		return;
	}
	prog = thp_program_add(spu_echo_bin, "spu_echo");
	if (prog < 0) {
		fail("spu_echo did not load after thp_shutdown");
		incomplete = 1;
		return;
	}
	if (st_start(0) != 0 || st_start(1) != 0)
		return;
	phase_data("reopened", 3u, SHORT_JOBS, NULL);
	if (!stop_now()) {
		st_stop(0);
		st_stop(1);
		log_line("SELFTEST reopen: thp_shutdown, thp_init, the program again, 2 SPEs with their jobs");
	}
}

/* ---- the run ------------------------------------------------------------------------------------------------- */

int selftest_run(const char *dir, const volatile int *cancel)
{
	const int term = flag(dir, "SELFTEST_TERM");
	thp_stats s;
	int n, outcome;

	memset(spes, 0, sizeof(spes));
	memset(rows, 0, sizeof(rows));
	seq_next = jobs_checked = 0;
	fails = fail_lines = hung = incomplete = 0;
	cancel_flag = cancel;
	log_line("SELFTEST start: spu_echo (%u bytes) on 1 - %d SPEs, %d jobs in flight per SPE%s", (unsigned)spu_echo_bin_size,
	         THP_MAX_SPES, DEPTH, term ? "; with the terminate tests (SELFTEST_TERM)" : "");
	if (thp_init() != 0) {
		fail("thp_init failed");
		incomplete = 1;
		goto end;
	}
	prog = thp_program_add(spu_echo_bin, "spu_echo");
	if (prog < 0) {
		fail("spu_echo did not load");
		incomplete = 1;
		goto end;
	}
	if (alloc_all() != 0) {
		fail("no memory for the jobs");
		incomplete = 1;
		goto end;
	}
	test_timebase();
	test_waits();
	for (n = 1; n <= THP_MAX_SPES && !stop_now(); n++) {
		const uint32_t mask = (1u << n) - 1;
		char what[16];
		stat_t warm;

		snprintf(what, sizeof(what), "spes=%d", n);
		if (st_start(n - 1) != 0)
			break;
		/* the new SPE's first jobs - checked, not timed (RPCS3 compiles an SPU program's code on first use) */
		stat_init(&warm, NULL, 0);
		if (send_job(n - 1, ECHO_OP_COPY, 16, 0) == 0 && send_job(n - 1, ECHO_OP_COPY, ECHO_MAX_BYTES, 0) == 0)
			collect(1u << (n - 1), &warm);
		if (!stop_now() && send_job(n - 1, ECHO_OP_SPIN, 0, (uint32_t)(10 * mhz)) == 0)
			collect(1u << (n - 1), &warm);
		if (stop_now())
			break;
		phase_latency(what, mask, n, &rows[n]);
		if (!stop_now())
			phase_data(what, mask, DATA_JOBS, &rows[n]);
		if (!stop_now())
			phase_spin(what, mask, n, &rows[n]);
	}
	if (!stop_now())
		test_stop_restart();
	if (!stop_now())
		test_refusals_and_stop_all();
	if (term && !stop_now())
		test_terminate();
	if (!stop_now())
		test_reopen();
	for (n = 1; n <= THP_MAX_SPES; n++)
		if (rows[n].p50 > 0)
			log_line("SELFTEST summary spes=%d: round trip p50 %.1f us, p99 %.1f, max %.1f; data %.0f MB/s each way "
			         "(checked by the PPU); %d x 20 ms spin in %.2f ms", n, rows[n].p50, rows[n].p99, rows[n].max,
			         rows[n].mbs, n, rows[n].spin_ms);
end:
	thp_spes_stop_all(hung ? 0 : THP_STOP_WAIT_US);   /* (a hung SPE is terminated at once) */
	thp_get_stats(&s);
	log_line("SELFTEST platform: %u SPE starts, %u ended by themselves, %u terminated, %u lost; %u answers dropped at "
	         "stops, %u stray events", (unsigned)s.started, (unsigned)s.stopped, (unsigned)s.terminated,
	         (unsigned)s.lost, (unsigned)s.dropped, (unsigned)s.strays);
	if (s.strays)
		fail("%u events from no running SPE", (unsigned)s.strays);
	if (s.lost)
		fail("%u SPEs could not be stopped", (unsigned)s.lost);
	thp_shutdown();
	free_all();
	if (cancelled()) {
		log_line("SELFTEST CANCELLED after %u checked jobs", (unsigned)jobs_checked);
		outcome = RUN_CANCELLED;
	} else if (hung || incomplete) {
		log_line("SELFTEST FAILED: incomplete (%s), %d failures, %u jobs checked",
		         hung ? "an SPE did not answer" : "a step could not run", fails, (unsigned)jobs_checked);
		outcome = RUN_INCOMPLETE;
	} else if (fails) {
		log_line("SELFTEST FAILED: %d failures (the SELFTEST FAIL lines), %u jobs checked", fails, (unsigned)jobs_checked);
		outcome = RUN_CHECKS_FAILED;
	} else {
		log_line("SELFTEST OK: %u jobs checked on 1 - %d SPEs, every answer right", (unsigned)jobs_checked,
		         THP_MAX_SPES);
		outcome = RUN_OK;
	}
	return outcome;
}
