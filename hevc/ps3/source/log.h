/* TEE HEVC SPU Test - the log: /dev_hdd0/tmp/teehevc/hevc-YYYYMMDD-HHMMSS.log, one file per start, every line
   flushed at once so that a crash keeps what came before it. Lines carry the console's local time and the time since
   the start ("HH:MM:SS  +HH:MM:SS  text"). The last line is always the run end line (log_run_end): nothing is
   written after it - the console cycle (tools/ps3_cycle.sh) and the RPCS3 runs (tools/rpcs3_run.sh) wait for it.
   (After TEE VP9 SPU Test's log.) Any thread may log. */
#ifndef LOG_H
#define LOG_H

#define TEEHEVC_VERSION   "0.1.0"                   /* the app's version: in the first and in the run end line */
#define TEEHEVC_DIR       "/dev_hdd0/tmp/teehevc"   /* the working folder: the logs; streams/ holds streams and flags */

/* a run's outcome, the word in the run end line "TEEHEVC RUN END: <word> (version <v>)" */
#define RUN_OK              0     /* OK */
#define RUN_CHECKS_FAILED   1     /* CHECKS FAILED: it ran to the end, but a check failed */
#define RUN_INCOMPLETE      2     /* INCOMPLETE: it could not run to the end (an SPE hung, no memory, no streams ...) */
#define RUN_CANCELLED       3     /* CANCELLED: stopped early on request (START, the system's exit request) */

int  log_open(void);                    /* 0 = ok; without a log file the lines go nowhere */
void log_close(void);
void log_line(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
void log_run_end(int outcome);          /* the last line; log_line drops what comes later */
const char *log_run_word(int outcome);  /* "OK", "CHECKS FAILED", "INCOMPLETE", "CANCELLED" */
void log_clock(char *buf, int len);     /* "HH:MM:SS" of the console's local time */
const char *log_path(void);             /* the log file's path ("" without one) */

#endif
