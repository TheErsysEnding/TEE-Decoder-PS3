/* TEE HEVC building block - made by hevc/baustein/make_baustein.sh from hevc/ps3/source/thp_plat_ps3.c; do not edit here: change the
   project's file and run the script again. */
/* TEE HEVC, the platform (thp_plat.h) on the PS3's PPU with PSL1GHT. After TEE VP9's tv9_plat_ps3.c: SPU threads
   (one group each), one lv2 event queue for all answers plus a local event port that other PPU threads use to wake
   the thread in thp_wait, PPU threads, the timebase. New: several SPU programs (each imported once; an SPE runs the
   one its start names) and SPEs started and stopped one by one.

   A stop never blocks for good: a helper thread joins the SPE's group while the caller waits with a time limit; a
   program that has not ended by then is terminated (lv2 then ends the join). The stopped SPE's answers still in the
   queue are taken out and dropped; the other SPEs' answers and the wake-ups taken out with them are kept (pend[])
   and handed out by thp_wait first, in their order - so a later program on the same SPE never sees an answer of the
   one before, and nobody else loses one. */
#include "thp_plat.h"

#include <malloc.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <ppu-lv2.h>
#include <ppu-types.h>
#include <lv2/spu.h>
#include <lv2/syscalls.h>
#include <lv2/systime.h>
#include <sys/event_queue.h>
#include <sys/spu.h>
#include <sys/systime.h>
#include <sys/thread.h>

#define SPU_PRIO       100                      /* SPU thread group priority (as TEE VP9) */
#define QUEUE_SIZE     127                      /* lv2's largest event queue */
#define PEND_SIZE      256                      /* events taken out of the queue at a stop, kept for thp_wait */
#define WAKE_NAME      0x5445454856574B45ull    /* "TEEHVWKE": the wake-up port's name = its events' source */
#define TERM_VALUE     0x7EE0DEAD               /* the status a terminated group's join reports */
#define JOIN_EXTRA_US  1000000                  /* after a terminate: how long the join may still take */
#define JOINER_STACK   0x4000
#define LOG_SOME       8                        /* repeated complaints: only the first few are logged */

#define E_TIMEDOUT     0x8001000Bu
#define E_ENOMEM       0x80010004u

enum { SPE_IDLE = 0, SPE_RUNNING, SPE_STOPPING, SPE_LOST };

typedef struct {
	int state;
	int prog;
	sys_spu_group_t group;
	sys_spu_thread_t thread;
	/* the stop: a helper thread joins the group */
	sys_ppu_thread_t joiner;
	int has_joiner;
	volatile int joined;
	s32 join_rc;
	u32 cause, status;
} spe_slot;

static spe_slot spes[THP_MAX_SPES];
static sysSpuImage images[THP_MAX_PROGRAMS];
static const char *prog_names[THP_MAX_PROGRAMS];
static int nprogs, ready, spu_initialized;
static sys_event_queue_t queue;
static sys_event_port_t wake_port;
static volatile int wake_pending;
static double tb_mhz;
static void (*log_fn)(const char *line);
static thp_stats stats;
static unsigned send_errors, wait_errors;

static int pend_type[PEND_SIZE];
static thp_event pend_ev[PEND_SIZE];
static int pend_head, pend_count;

static char thread_name[] = "teehevc";          /* every SPU thread's name (lv2 keeps a pointer, not a copy) */

void thp_set_log(void (*fn)(const char *line))
{
	log_fn = fn;
}

static const char *pname(int prog)
{
	return prog >= 0 && prog < nprogs ? prog_names[prog] : "-";
}

const char *thp_program_name(int prog)
{
	return pname(prog);
}

/* ---- the events kept from the queue (only the SPEs' thread touches them) ----------------------------------- */

static void pend_push(int type, const thp_event *ev)
{
	if (pend_count == PEND_SIZE) {
		stats.strays++;
		if (stats.strays <= LOG_SOME)
			thp_log("thp: no room to keep an event of SPE %d: dropped", ev->spe);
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

/* SPE spe's kept answers go (it was stopped) */
static void pend_remove_spe(int spe)
{
	int i, n = 0;

	for (i = 0; i < pend_count; i++) {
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

/* ---- events ------------------------------------------------------------------------------------------------ */

static void stray(const sys_event_t *e)
{
	stats.strays++;
	if (stats.strays <= LOG_SOME)
		thp_log("thp: an event of no running SPE skipped (source 0x%llx, 0x%llx 0x%llx 0x%llx)",
		        (unsigned long long)e->source, (unsigned long long)e->data_1, (unsigned long long)e->data_2,
		        (unsigned long long)e->data_3);
}

/* an event from the queue: THP_EV_SPE / THP_EV_WAKE with *ev filled, THP_EV_NONE for one to skip */
static int decode(const sys_event_t *e, thp_event *ev)
{
	int k;

	if (e->source == SPU_THREAD_EVENT_USER_KEY) {
		/* data_1: the SPU thread; data_2: the port << 32 | data0's 24 bits; data_3: data1 */
		for (k = 0; k < THP_MAX_SPES; k++)
			if ((spes[k].state == SPE_RUNNING || spes[k].state == SPE_STOPPING) &&
			    spes[k].thread == (sys_spu_thread_t)e->data_1) {
				ev->spe = k;
				ev->word = (uint32_t)(e->data_2 & 0xFFFFFFu);
				ev->port = (uint32_t)(e->data_2 >> 32);
				ev->data1 = (uint32_t)e->data_3;
				return THP_EV_SPE;
			}
		stray(e);
		return THP_EV_NONE;
	}
	if (e->source == WAKE_NAME) {
		wake_pending = 0;               /* it is out of the queue: the next thp_wake may send again */
		ev->spe = -1;
		ev->word = ev->data1 = ev->port = 0;
		return THP_EV_WAKE;
	}
	stray(e);
	return THP_EV_NONE;
}

/* after SPE spe's program ended (its thread old destroyed): its answers out of the queue and of pend[]. All of them
   were in the queue before its group ended, and the queue holds at most QUEUE_SIZE events: taking out that many
   (or until it is empty) reaches every one; what the other SPEs send meanwhile stays behind them, in order. */
static void drain(int spe, sys_spu_thread_t old)
{
	sys_event_t e;
	thp_event ev;
	int n, r;

	pend_remove_spe(spe);
	for (n = 0; n < QUEUE_SIZE; n++) {
		if (sysEventQueueReceive(queue, &e, 1) != 0)
			break;                      /* (timed out: the queue is empty) */
		if (e.source == SPU_THREAD_EVENT_USER_KEY && (sys_spu_thread_t)e.data_1 == old) {
			stats.dropped++;
			continue;
		}
		r = decode(&e, &ev);
		if (r != THP_EV_NONE)
			pend_push(r, &ev);
	}
}

/* ---- init / shutdown ----------------------------------------------------------------------------------------- */

int thp_init(void)
{
	sys_event_queue_attr_t qattr;
	s32 rc;
	int k;

	if (ready)
		return 0;
	tb_mhz = (double)sysGetTimebaseFrequency() / 1e6;
	if (!spu_initialized) {              /* once per process (an app that set the SPUs up itself keeps its setting) */
		rc = sysSpuInitialize(THP_MAX_SPES, 0);
		thp_log("thp: sysSpuInitialize(%d, 0) = 0x%08x, timebase %.3f MHz", THP_MAX_SPES, (unsigned)rc, tb_mhz);
		spu_initialized = 1;
	}
	for (k = 0; k < THP_MAX_SPES; k++)
		if (spes[k].state != SPE_LOST) {   /* a lost SPE keeps its SPE: its slot stays out of use */
			memset(&spes[k], 0, sizeof(spes[k]));
			spes[k].prog = -1;
		}
	nprogs = 0;
	pend_head = pend_count = 0;
	wake_pending = 0;
	memset(&qattr, 0, sizeof(qattr));
	qattr.attr_protocol = SYS_EVENT_QUEUE_FIFO;
	qattr.type = SYS_EVENT_QUEUE_PPU;
	memcpy(qattr.name, "teehevc", 8);    /* 7 letters and the 0: the field holds 8 bytes */
	rc = sysEventQueueCreate(&queue, &qattr, SYS_EVENT_QUEUE_KEY_LOCAL, QUEUE_SIZE);
	if (rc != 0) {
		thp_log("thp: the event queue did not come: 0x%08x", (unsigned)rc);
		return -1;
	}
	rc = sysEventPortCreate(&wake_port, SYS_EVENT_PORT_LOCAL, WAKE_NAME);
	if (rc == 0) {
		rc = sysEventPortConnectLocal(wake_port, queue);
		if (rc != 0)
			sysEventPortDestroy(wake_port);
	}
	if (rc != 0) {
		thp_log("thp: the wake-up port did not connect: 0x%08x", (unsigned)rc);
		sysEventQueueDestroy(queue, 0);
		return -1;
	}
	ready = 1;
	return 0;
}

void thp_shutdown(void)
{
	s32 rc;
	int i;

	if (!ready)
		return;
	thp_spes_stop_all(THP_STOP_WAIT_US);
	sysEventPortDisconnect(wake_port);
	sysEventPortDestroy(wake_port);
	rc = sysEventQueueDestroy(queue, 0);
	if (rc != 0) {                       /* (a lost SPE's thread is still connected to it) */
		thp_log("thp: the event queue did not go (0x%08x): destroying it by force", (unsigned)rc);
		sysEventQueueDestroy(queue, SYS_EVENT_QUEUE_FORCE_DESTROY);
	}
	for (i = 0; i < nprogs; i++)
		sysSpuImageClose(&images[i]);
	nprogs = 0;
	pend_head = pend_count = 0;
	wake_pending = 0;
	ready = 0;
}

int thp_program_add(const void *elf, const char *name)
{
	const uint8_t *b = elf;
	s32 rc;

	if (!ready || !elf)
		return -1;
	if (!name)
		name = "?";
	if (nprogs >= THP_MAX_PROGRAMS) {
		thp_log("thp: SPU program %s: already %d programs loaded", name, nprogs);
		return -1;
	}
	/* an SPU ELF: 32-bit, big-endian, machine 23 (SPU), aligned for lv2's DMA into the local store */
	if (b[0] != 0x7F || b[1] != 'E' || b[2] != 'L' || b[3] != 'F' || b[4] != 1 || b[5] != 2 || b[18] != 0 ||
	    b[19] != 23 || ((uintptr_t)elf & 15) != 0) {
		thp_log("thp: SPU program %s: not an SPU ELF image at a 16-byte boundary", name);
		return -1;
	}
	rc = sysSpuImageImport(&images[nprogs], elf, 0);
	if (rc != 0) {
		thp_log("thp: SPU program %s did not load: 0x%08x", name, (unsigned)rc);
		return -1;
	}
	prog_names[nprogs] = name;
	thp_log("thp: SPU program %d is %s", nprogs, name);
	return nprogs++;
}

/* ---- SPEs ---------------------------------------------------------------------------------------------------- */

int thp_spe_start(int spe, int prog, const uint64_t args[4])
{
	sysSpuThreadGroupAttribute gattr;
	sysSpuThreadAttribute tattr;
	sysSpuThreadArgument targ;
	sys_spu_group_t group;
	sys_spu_thread_t thread;
	char gname[16];
	s32 rc;

	if (!ready)
		return -1;
	if (spe < 0 || spe >= THP_MAX_SPES || prog < 0 || prog >= nprogs) {
		thp_log("thp: no SPE %d / program %d (SPEs 0 .. %d, %d programs)", spe, prog, THP_MAX_SPES - 1, nprogs);
		return -1;
	}
	if (spes[spe].state != SPE_IDLE) {
		thp_log("thp: SPE %d is %s (%s): not started again", spe, spes[spe].state == SPE_LOST ? "lost" : "running",
		        pname(spes[spe].prog));
		return -1;
	}
	snprintf(gname, sizeof(gname), "teehevc%d", spe);
	memset(&gattr, 0, sizeof(gattr));
	gattr.nsize = (u32)strlen(gname) + 1;
	gattr.name = gname;
	gattr.type = SPU_THREAD_GROUP_TYPE_NORMAL;
	rc = sysSpuThreadGroupCreate(&group, 1, SPU_PRIO, &gattr);
	if (rc != 0) {
		thp_log("thp: SPE %d: the SPU thread group did not come: 0x%08x%s", spe, (unsigned)rc,
		        (u32)rc == E_ENOMEM ? " (no user memory left for its local store context)" : "");
		return -1;
	}
	tattr.name = thread_name;
	tattr.nsize = (u32)sizeof(thread_name);
	tattr.option = SPU_THREAD_ATTR_NONE;
	targ.arg0 = args ? args[0] : 0;
	targ.arg1 = args ? args[1] : 0;
	targ.arg2 = args ? args[2] : 0;
	targ.arg3 = args ? args[3] : 0;
	rc = sysSpuThreadInitialize(&thread, group, 0, &images[prog], &tattr, &targ);
	if (rc == 0) {
		rc = sysSpuThreadConnectEvent(thread, queue, SPU_THREAD_EVENT_USER, THP_EVENT_PORT);
		if (rc == 0) {
			rc = sysSpuThreadGroupStart(group);
			if (rc != 0)
				sysSpuThreadDisconnectEvent(thread, SPU_THREAD_EVENT_USER, THP_EVENT_PORT);
		}
	}
	if (rc != 0) {
		thp_log("thp: SPE %d (%s) did not start: 0x%08x", spe, pname(prog), (unsigned)rc);
		sysSpuThreadGroupDestroy(group);   /* (its thread goes with it) */
		return -1;
	}
	memset(&spes[spe], 0, sizeof(spes[spe]));
	spes[spe].state = SPE_RUNNING;
	spes[spe].prog = prog;
	spes[spe].group = group;
	spes[spe].thread = thread;
	stats.started++;
	thp_log("thp: SPE %d runs %s", spe, pname(prog));
	return 0;
}

static void joiner_entry(void *arg)
{
	spe_slot *s = arg;
	u32 cause = 0, status = 0;
	const s32 rc = sysSpuThreadGroupJoin(s->group, &cause, &status);

	s->cause = cause;
	s->status = status;
	s->join_rc = rc;
	__asm__ volatile("sync" ::: "memory");
	s->joined = 1;
	sysThreadExit(0);
}

/* the stop word (unless wait_us is 0: then it is terminated anyway) and the helper thread that joins the group */
static void stop_begin(int spe, int wait_us)
{
	spe_slot *s = &spes[spe];
	s32 rc;

	s->state = SPE_STOPPING;
	s->joined = 0;
	s->has_joiner = 0;
	if (wait_us > 0) {
		rc = sysSpuThreadWriteMb(s->thread, 0);
		if (rc != 0)
			thp_log("thp: SPE %d (%s): the stop word did not go in (0x%08x)", spe, pname(s->prog), (unsigned)rc);
	}
	__asm__ volatile("sync" ::: "memory");
	rc = sysThreadCreate(&s->joiner, joiner_entry, s, 1000, JOINER_STACK, THREAD_JOINABLE, (char *)"thp_join");
	if (rc == 0)
		s->has_joiner = 1;
	else
		thp_log("thp: SPE %d: no helper thread for the stop (0x%08x)", spe, (unsigned)rc);
}

static void wait_joined(spe_slot *s, uint64_t end_us)
{
	while (!s->joined && thp_time_us() < end_us)
		usleep(200);
	__asm__ volatile("sync" ::: "memory");
}

/* the rest of a stop: wait for the program's end until end_us, terminate it if needed, clean up.
   0 ended by itself, 1 terminated, -1 lost */
static int stop_finish(int spe, uint64_t end_us, int *exit_status)
{
	spe_slot *s = &spes[spe];
	const sys_spu_thread_t old = s->thread;
	int itself;
	s32 rc, st = -1;
	u64 ret;

	if (s->has_joiner) {
		wait_joined(s, end_us);
		if (!s->joined) {
			rc = sysSpuThreadGroupTerminate(s->group, TERM_VALUE);
			thp_log("thp: SPE %d (%s) had not ended: terminated (0x%08x)", spe, pname(s->prog), (unsigned)rc);
			wait_joined(s, thp_time_us() + JOIN_EXTRA_US);
			if (!s->joined) {
				s->state = SPE_LOST;
				stats.lost++;
				thp_log("thp: SPE %d (%s) could not be stopped: left as it is, its SPE stays taken", spe,
				        pname(s->prog));
				return -1;
			}
		}
		sysThreadJoin(s->joiner, &ret);
	} else {
		/* no helper: its own exit status tells whether it ended; else terminate it, then join (a terminated group,
		   or one that has ended, does not keep the join waiting) */
		while (thp_time_us() < end_us && sysSpuThreadGetExitStatus(s->thread, &st) != 0)
			usleep(200);
		if (sysSpuThreadGetExitStatus(s->thread, &st) != 0) {
			rc = sysSpuThreadGroupTerminate(s->group, TERM_VALUE);
			thp_log("thp: SPE %d (%s) had not ended: terminated (0x%08x)", spe, pname(s->prog), (unsigned)rc);
		}
		s->join_rc = sysSpuThreadGroupJoin(s->group, &s->cause, &s->status);
	}
	if (s->join_rc != 0)
		thp_log("thp: SPE %d: the group's join gave 0x%08x", spe, (unsigned)s->join_rc);
	/* the join's cause: 2 all threads ended (spu_thread_exit), 1 the group ended itself, 4 terminated */
	itself = !(s->cause & SPU_THREAD_GROUP_JOIN_TERMINATED) &&
	         (s->cause & (SPU_THREAD_GROUP_JOIN_ALL_THREADS_EXIT | SPU_THREAD_GROUP_JOIN_GROUP_EXIT));
	if (itself) {
		if (sysSpuThreadGetExitStatus(s->thread, &st) != 0)
			st = -1;
		stats.stopped++;
	} else {
		st = -1;
		stats.terminated++;
		thp_log("thp: SPE %d (%s) ended by terminate (join cause 0x%x, status 0x%x)", spe, pname(s->prog),
		        (unsigned)s->cause, (unsigned)s->status);
	}
	rc = sysSpuThreadDisconnectEvent(s->thread, SPU_THREAD_EVENT_USER, THP_EVENT_PORT);
	if (rc != 0)
		thp_log("thp: SPE %d: disconnecting its event port gave 0x%08x", spe, (unsigned)rc);
	rc = sysSpuThreadGroupDestroy(s->group);
	if (rc != 0)
		thp_log("thp: SPE %d: its group did not go (0x%08x)", spe, (unsigned)rc);
	s->state = SPE_IDLE;
	s->prog = -1;
	drain(spe, old);
	if (exit_status)
		*exit_status = st;
	return itself ? 0 : 1;
}

int thp_spe_stop(int spe, int wait_us, int *exit_status)
{
	if (exit_status)
		*exit_status = -1;
	if (!ready || spe < 0 || spe >= THP_MAX_SPES || spes[spe].state != SPE_RUNNING)
		return -1;
	if (wait_us < 0)
		wait_us = 0;
	stop_begin(spe, wait_us);
	return stop_finish(spe, thp_time_us() + (uint64_t)wait_us, exit_status);
}

int thp_spes_stop_all(int wait_us)
{
	uint64_t end;
	int k, bad = 0;

	if (!ready)
		return 0;
	if (wait_us < 0)
		wait_us = 0;
	for (k = 0; k < THP_MAX_SPES; k++)
		if (spes[k].state == SPE_RUNNING)
			stop_begin(k, wait_us);
	end = thp_time_us() + (uint64_t)wait_us;   /* one time limit for all: they end side by side */
	for (k = 0; k < THP_MAX_SPES; k++)
		if (spes[k].state == SPE_STOPPING && stop_finish(k, end, NULL) != 0)
			bad++;
	return bad;
}

int thp_spe_state(int spe)
{
	if (spe < 0 || spe >= THP_MAX_SPES)
		return 0;
	switch (spes[spe].state) {
	case SPE_RUNNING:
	case SPE_STOPPING:
		return 1;
	case SPE_LOST:
		return -1;
	default:
		return 0;
	}
}

int thp_spe_program(int spe)
{
	return spe >= 0 && spe < THP_MAX_SPES && spes[spe].state == SPE_RUNNING ? spes[spe].prog : -1;
}

int thp_spe_send(int spe, uint32_t ea)
{
	s32 rc;

	if (!ready || spe < 0 || spe >= THP_MAX_SPES || spes[spe].state != SPE_RUNNING)
		return -1;
	if (ea == 0) {                       /* the stop word: thp_spe_stop sends it */
		thp_log("thp: SPE %d: a job address 0 refused (0 is the stop word)", spe);
		return -1;
	}
	__asm__ volatile("sync" ::: "memory");   /* the job and its data reach memory before the SPE can read them */
	rc = sysSpuThreadWriteMb(spes[spe].thread, ea);
	if (rc != 0) {
		if (++send_errors <= LOG_SOME)
			thp_log("thp: SPE %d (%s): a job did not go into its mailbox: 0x%08x", spe, pname(spes[spe].prog),
			        (unsigned)rc);
		return -1;
	}
	return 0;
}

int thp_wait(int timeout_us, thp_event *ev)
{
	thp_event tmp;
	sys_event_t e;
	uint64_t end, now;
	s32 rc;
	int r;

	if (!ev)
		ev = &tmp;
	if (!ready)
		return -1;
	if (pend_count > 0)
		return pend_pop(ev);
	end = thp_time_us() + (uint64_t)(timeout_us < 1 ? 1 : timeout_us);
	for (;;) {
		now = thp_time_us();
		/* (0 would mean no time limit) */
		rc = sysEventQueueReceive(queue, &e, now < end ? end - now : 1);
		if ((u32)rc == E_TIMEDOUT)
			return THP_EV_NONE;
		if (rc != 0) {
			if (++wait_errors <= LOG_SOME)
				thp_log("thp: waiting on the event queue failed: 0x%08x", (unsigned)rc);
			return -1;
		}
		r = decode(&e, ev);
		if (r != THP_EV_NONE) {
			__asm__ volatile("sync" ::: "memory");   /* no load of what the SPE wrote before its answer goes early */
			return r;
		}
		if (thp_time_us() >= end)
			return THP_EV_NONE;
	}
}

void thp_wake(void)
{
	if (!ready)
		return;
	if (!__sync_bool_compare_and_swap(&wake_pending, 0, 1))
		return;                          /* one is already waiting in the queue */
	if (sysEventPortSend(wake_port, 0, 0, 0) != 0)
		wake_pending = 0;
}

void thp_get_stats(thp_stats *st)
{
	*st = stats;
}

/* ---- time, memory, threads ----------------------------------------------------------------------------------- */

uint64_t thp_ticks(void)
{
	uint64_t t;

	/* the Cell's timebase can read 0 in its low word for a moment (Linux: CPU_FTR_CELL_TB_BUG): read again */
	do
		__asm__ volatile("mftb %0" : "=r"(t));
	while ((uint32_t)t == 0);
	return t;
}

double thp_tick_mhz(void)
{
	if (tb_mhz <= 0)
		tb_mhz = (double)sysGetTimebaseFrequency() / 1e6;
	return tb_mhz;
}

uint64_t thp_time_us(void)
{
	return (uint64_t)sysGetSystemTime();
}

uint32_t thp_ea(const void *p)
{
	return (uint32_t)(uintptr_t)p;
}

uint64_t thp_ea64(const void *p)
{
	return (uint64_t)(uint32_t)(uintptr_t)p;
}

void thp_sync(void)
{
	__asm__ volatile("sync" ::: "memory");
}

void *thp_alloc(size_t size, size_t align)
{
	if (align < 128)
		align = 128;
	size = (size + 127) & ~(size_t)127;
	return memalign(align, size ? size : 128);
}

void thp_free(void *p)
{
	free(p);
}

typedef struct {
	u32 total;                           /* lv2's sys_memory_info_t */
	u32 avail;
} mem_info;

LV2_SYSCALL mem_get_user_memory_size(mem_info *mi)
{
	lv2syscall1(SYSCALL_MEMORY_GET_USER_MEMORY_SIZE, (u64)(uintptr_t)mi);
	return_to_user_prog(s32);
}

int thp_mem_info(uint32_t *total, uint32_t *avail)
{
	mem_info mi = { 0, 0 };

	if (mem_get_user_memory_size(&mi) != 0)
		return -1;
	if (total)
		*total = mi.total;
	if (avail)
		*avail = mi.avail;
	return 0;
}

typedef struct {
	sys_ppu_thread_t id;
	thp_thread_fn fn;
	void *arg;
} thread_box;

static void thread_entry(void *a)
{
	thread_box *b = a;

	b->fn(b->arg);
	sysThreadExit(0);
}

void *thp_thread_start(thp_thread_fn fn, void *arg, int prio, size_t stack, const char *name)
{
	thread_box *b = malloc(sizeof(thread_box));

	if (!b)
		return NULL;
	b->fn = fn;
	b->arg = arg;
	if (sysThreadCreate(&b->id, thread_entry, b, prio, stack ? stack : 0x10000, THREAD_JOINABLE,
	                    (char *)(name ? name : "thp")) != 0) {
		free(b);
		return NULL;
	}
	return b;
}

void thp_thread_join(void *thread)
{
	thread_box *b = thread;
	u64 ret;

	if (!b)
		return;
	sysThreadJoin(b->id, &ret);
	free(b);
}

void thp_sleep_us(int us)
{
	usleep((useconds_t)(us > 0 ? us : 0));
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
