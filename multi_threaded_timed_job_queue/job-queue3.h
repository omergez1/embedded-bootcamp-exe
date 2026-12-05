#ifndef JOB_QUEUE3_H
#define JOB_QUEUE3_H

#include <pthread.h>

#define NS_PER_MS   1000000LL   /* nanoseconds in one millisecond */
#define TICK_MS     10          /* timer thread period */
#define MAX_WORKERS 8

struct job {
  /* Link field for linked list.  */
  struct job* next;

  int id;
  /* Delta queue only: time (ns) after the job in front of it.  */
  long long delta_ns;
  /* Absolute time (ns) when the job may run: submit time + delay.  */
  long long due_ns;
  /* How many times a worker ran this job.  Must end at exactly 1.  */
  int run_count;
};

/* The work itself.  Not part of the queue: the program using the queue
   provides it (here the test program).  Called by a worker thread.  */
extern void process_job (struct job*);

/* ---------- queue API ---------- */

/* Submit a job that may run delay_ms from now.  Returns 0, or -1 if out
   of memory.  Safe to call from any thread.  */
int submit_job (int id, long delay_ms);

/* Start the timer thread and num_workers (<= MAX_WORKERS) worker threads
   on the real clock.  */
void start_system (int num_workers);

/* Stop and join every thread.  Jobs already due still run; jobs still
   waiting in the delta queue are freed.  Returns how many were cancelled.  */
int stop_system (void);

/* ---------- time ---------- */

long long now_ns (void);       /* CLOCK_MONOTONIC in ns */
long long current_ns (void);   /* real time, or the manual clock in tests */
void sleep_ms (long ms);

/* ---------- manual clock, for deterministic tests (no threads) ---------- */

/* Empty both lists and switch to a manual clock starting at 0.  */
void reset_manual_clock (void);
/* Move the manual clock forward and release the jobs that matured.  */
void advance_time (long ms);

/* Internals, exported only so the tests can look at the lists.
   Lock queue_mutex before touching them.  */
extern struct job* delta_head;
extern struct job* ready_head;
extern struct job* ready_tail;
extern pthread_mutex_t queue_mutex;

#endif
