/* TEE HEVC building block - made by hevc/baustein/make_baustein.sh from hevc/ps3/source/thp_plat.h; do not edit here: change the
   project's file and run the script again. */
/* TEE HEVC: what the decoder needs from the system on the PS3 - the SPEs, the timebase, memory the SPEs can reach,
   threads, sleep and a log hook. TEE VP9's tv9_plat.h with other names (tv9p_ -> thp_), so that both decoders can be
   linked into one program, and with two additions: several SPU programs (the caller says which program each SPE
   runs) and SPEs started and stopped one by one. Implementation: thp_plat_ps3.c (PSL1GHT).

   The SPEs: one SPU thread group of one thread per SPE (the system can then stop one without stopping the others),
   at most THP_MAX_SPES ever; the programs come as SPU ELF images in main memory (an array linked into the app, e.g.
   spu_echo_bin[] from the Makefile). All answers arrive through one lv2 event queue, which also carries the wake-ups
   other PPU threads send with thp_wake.

   The protocol between the PPU and an SPU program (every program of this app keeps it; spu_echo/source/main.c is
   the model):
     - jobs: the PPU writes a job's 32-bit effective address into the SPE's inbound mailbox (thp_spe_send); the
       program reads it with spu_read_in_mbox() and fetches the job by DMA. The word 0 ends the program: it finishes
       the jobs before it and calls spu_thread_exit(status) (thp_spe_stop's *exit_status);
     - answers: spu_thread_throw_event(THP_EVENT_PORT, data0, data1) - data0's low 24 bits arrive as
       thp_event.word (by convention THP_ANSWER(seq, status)), data1 as thp_event.data1. Thrown, never sent: a
       program waiting in a system call (spu_thread_send_event waits for lv2's reply in the mailbox) cannot be
       terminated, and a thrown event cannot block it;
     - at most THP_MAILBOX_DEPTH - 1 = 3 words unread in an SPE's mailbox, so that the stop word always finds room;
     - on the console the local store is not cleared when a program starts (RPCS3 starts with zeros): clear .bss
       before anything relies on zeros; and write the decrementer once before reading it (it only runs once
       written). Both as in spu_echo/source/main.c.

   Threads: thp_spe_start / thp_spe_stop / thp_spes_stop_all / thp_spe_send / thp_wait belong to one thread (the one
   that runs the SPEs); thp_wake, thp_ticks, thp_log and the memory functions work from any thread.

   This header is also read by the SPU programs (THP_EVENT_PORT, THP_ANSWER): everything after the #ifndef __SPU__
   is the PPU's.

   (leaf 1.5.1) A second implementation runs the same PPU code on the Mac: hevc/mac/th_plat_mac.c - every SPE a worker
   process (hevc/mac/th_worker.c) that runs an SPU program built with the Mac stand-in SPU headers, the memory of
   thp_alloc one shared mapping at a fixed address inside one 4 GB window (so that an effective address is the same
   host pointer in every process), mailboxes and answers through pipes. thp_ea64 gives the 64-bit field of a job (the
   32-bit address on the PS3, the host pointer on the Mac); thp_ea the 32-bit word of a mailbox (on the Mac the low
   half: the worker puts the window's high half in front). */
#ifndef THP_PLAT_H
#define THP_PLAT_H

#include <stddef.h>
#include <stdint.h>

#define THP_MAX_SPES       6           /* never more: asking for 7 froze the console (TEE PS3 Live, 2026-11-04) */
#define THP_MAX_PROGRAMS   4           /* SPU programs loaded at a time */
#define THP_EVENT_PORT     16          /* the SPU port every program throws its answers on */
#define THP_MAILBOX_DEPTH  4           /* entries of an SPE's inbound mailbox */
#define THP_STOP_WAIT_US   2000000     /* thp_spe_stop: how long a program may take to end after the stop word */

/* the usual answer word: the low 16 bits of the job's number and an 8-bit status */
#define THP_ANSWER(seq, status)   ((((uint32_t)(seq) & 0xFFFFu) << 8) | ((uint32_t)(status) & 0xFFu))
#define THP_ANSWER_SEQ(word)      (((uint32_t)(word) >> 8) & 0xFFFFu)
#define THP_ANSWER_STATUS(word)   ((uint32_t)(word) & 0xFFu)

#ifndef __SPU__

/* thp_wait's results */
#define THP_EV_NONE   0                /* nothing within the time */
#define THP_EV_SPE    1                /* an SPE's answer */
#define THP_EV_WAKE   2                /* a wake-up from another thread (thp_wake) */

typedef struct {
	int      spe;                      /* THP_EV_SPE: the SPE that answered (0 .. THP_MAX_SPES - 1), else -1 */
	uint32_t word;                     /* data0's 24 bits */
	uint32_t data1;                    /* data1 */
	uint32_t port;                     /* the SPU port it came through (THP_EVENT_PORT) */
} thp_event;

typedef struct {
	uint32_t started, stopped;         /* SPE starts; stops of a program that ended by itself */
	uint32_t terminated;               /* stops that had to terminate the program */
	uint32_t lost;                     /* SPEs that could not be stopped at all (their SPE stays taken) */
	uint32_t dropped;                  /* answers of an SPE taken out of the queue when it was stopped */
	uint32_t strays;                   /* events from no running SPE or of an unknown source, skipped */
} thp_stats;

/* the event queue and the wake-up port (again after thp_shutdown); 0 = ok */
int  thp_init(void);
/* every SPE stopped (thp_spes_stop_all(THP_STOP_WAIT_US)), the programs closed, the queue gone */
void thp_shutdown(void);
void thp_set_log(void (*fn)(const char *line));    /* where thp_log's lines go (NULL: nowhere) */

/* an SPU program (an SPU ELF image in main memory that stays there while the program is loaded): its number for
   thp_spe_start (0 .. THP_MAX_PROGRAMS - 1), -1 on failure. name: for the log (a string that stays). */
int         thp_program_add(const void *elf, const char *name);
const char *thp_program_name(int prog);

/* SPE spe (0 .. THP_MAX_SPES - 1) runs program prog; args: its main(arg1, arg2, arg3, arg4) (NULL: zeros).
   0 = ok, -1 = failure (logged; nothing left behind) */
int  thp_spe_start(int spe, int prog, const uint64_t args[4]);
/* stops SPE spe: the stop word 0 into its mailbox, then up to wait_us for the program's end; a program that has not
   ended by then - or at once with wait_us = 0 - is terminated. Its answers still in the queue are dropped.
   Returns 0 if it ended by itself (*exit_status: its spu_thread_exit value; exit_status may be NULL), 1 if it was
   terminated, -1 if the SPE was not running or could not be stopped (then it stays taken: thp_spe_state -1). */
int  thp_spe_stop(int spe, int wait_us, int *exit_status);
/* every running SPE as thp_spe_stop, all at once; returns how many had to be terminated or were lost */
int  thp_spes_stop_all(int wait_us);
int  thp_spe_state(int spe);                       /* 1 running, 0 not, -1 lost (could not be stopped) */
int  thp_spe_program(int spe);                     /* the program it runs, -1 if none */
/* a job's address into the SPE's inbound mailbox (stores before it are made visible first); 0 = ok */
int  thp_spe_send(int spe, uint32_t ea);

/* the next event within timeout_us (>= 1): THP_EV_SPE (an SPE's answer in *ev), THP_EV_WAKE, THP_EV_NONE when
   nothing came in time, -1 on an error. After THP_EV_SPE the SPE's DMA writes before its answer are visible. */
int  thp_wait(int timeout_us, thp_event *ev);
/* wakes the thread in thp_wait (from any thread); at most one wake-up waits in the queue at a time, so that the
   SPEs' answers always find room (a full queue would lose a thrown answer) */
void thp_wake(void);

void thp_get_stats(thp_stats *st);

uint64_t thp_ticks(void);                          /* the PPU timebase */
double   thp_tick_mhz(void);                       /* timebase ticks per microsecond (79.8 on the PS3) */
uint64_t thp_time_us(void);                        /* the system time in microseconds */
uint32_t thp_ea(const void *p);                    /* an address as the SPEs see it */
uint64_t thp_ea64(const void *p);                  /* (leaf 1.5.1) ... in a 64-bit field of a job (Mac: the pointer) */
void     thp_sync(void);                           /* stores so far are visible to the SPEs and other threads */
/* memory the SPEs can reach: aligned to at least 128 bytes, the size rounded up to whole 128-byte lines; NULL
   when there is none. (lv2 takes each SPU thread group's local store context from the same user memory, 256 KB a
   group, and the heap never shrinks: start the SPEs before big allocations.) */
void    *thp_alloc(size_t size, size_t align);
void     thp_free(void *p);
/* the user memory lv2 grants the app and what of it is still free (bytes); 0 = ok */
int      thp_mem_info(uint32_t *total, uint32_t *avail);

typedef void (*thp_thread_fn)(void *arg);
/* a joinable PPU thread (prio: 0 highest .. 3071, 1000 is usual; stack 0 = 64 KB); NULL on failure */
void *thp_thread_start(thp_thread_fn fn, void *arg, int prio, size_t stack, const char *name);
void  thp_thread_join(void *thread);
void  thp_sleep_us(int us);

/* the platform's and the decoder's log lines */
void thp_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

#endif /* !__SPU__ */

#endif
