#include <errno.h>
#include <malloc.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

#include "job-queue3.h"

/* Pending jobs, sorted by due time.  Each node keeps only the delta
   from the node in front of it (the delta queue).  */
struct job* delta_head = NULL;

/* Jobs whose time is up, waiting for a worker (FIFO).  Workers only
   ever take jobs from here, so an unmatured job can't reach them.  */
struct job* ready_head = NULL;
struct job* ready_tail = NULL;

/* One mutex protects both lists, the clock state and shutting_down.  */
pthread_mutex_t queue_mutex = PTHREAD_MUTEX_INITIALIZER;
/* Workers wait on this until ready_head is not NULL (or shutdown).  */
static pthread_cond_t ready_cond = PTHREAD_COND_INITIALIZER;
static int shutting_down = 0;

/* Time (ns) up to which the delta queue has been advanced.  */
static long long last_advance_ns = 0;

/* 1 = tests drive time by hand with advance_time(), 0 = real clock.  */
static int manual_clock = 0;
static long long virtual_now_ns = 0;

/* Threads.  */
static pthread_t timer_tid;
static pthread_t worker_tids[MAX_WORKERS];
static int num_workers = 0;

/* ---------- time ---------- */

/* Current time in ns from CLOCK_MONOTONIC (slide 229): never jumps
   backwards, unlike CLOCK_REALTIME.  */
long long now_ns (void)
{
  struct timespec ts;
  clock_gettime (CLOCK_MONOTONIC, &ts);
  return (long long) ts.tv_sec * 1000000000LL + ts.tv_nsec;
}

/* Real time, or the test's virtual time in manual mode.  */
long long current_ns (void)
{
  return manual_clock ? virtual_now_ns : now_ns ();
}

/* High-resolution sleep (slide 227), restarted if a signal cuts it short.  */
void sleep_ms (long ms)
{
  struct timespec req, rem;
  req.tv_sec = ms / 1000;
  req.tv_nsec = (ms % 1000) * NS_PER_MS;
  while (nanosleep (&req, &rem) == -1 && errno == EINTR)
    req = rem;
}

/* ---------- delta queue (call with queue_mutex locked) ---------- */

/* Append a matured job to the ready list and wake one worker.  */
static void release_job_locked (struct job* job)
{
  job->next = NULL;
  if (ready_tail != NULL)
    ready_tail->next = job;
  else
    ready_head = job;
  ready_tail = job;
  pthread_cond_signal (&ready_cond);
}

/* Time moved forward by elapsed_ns: release every job that matured,
   and charge the leftover time to the new head.  */
static void advance_locked (long long elapsed_ns)
{
  /* Several jobs can expire in one step.  */
  while (delta_head != NULL && elapsed_ns >= delta_head->delta_ns) {
    struct job* job = delta_head;
    elapsed_ns -= job->delta_ns;
    delta_head = job->next;
    job->delta_ns = 0;
    release_job_locked (job);
  }
  /* Leftover time goes to the first job that did not expire.  Only the
     head changes: the jobs behind it stay relative to it.  */
  if (delta_head != NULL)
    delta_head->delta_ns -= elapsed_ns;
}

/* Bring the delta queue up to the current time.  */
static void advance_to_now_locked (void)
{
  long long now = current_ns ();
  advance_locked (now - last_advance_ns);
  last_advance_ns = now;
}

/* Insert a job delay_ns from now, keeping the deltas correct.  */
static void insert_delta_locked (struct job* new_job, long long delay_ns)
{
  struct job* prev = NULL;
  struct job* cur = delta_head;

  /* Walk past every job due at or before ours, using up its delta.
     "<=" puts us after jobs with the same due time (FIFO for ties).  */
  while (cur != NULL && cur->delta_ns <= delay_ns) {
    delay_ns -= cur->delta_ns;
    prev = cur;
    cur = cur->next;
  }

  /* What's left is our delta from prev.  */
  new_job->delta_ns = delay_ns;
  new_job->next = cur;
  /* The job behind us is now relative to us, not to prev.  */
  if (cur != NULL)
    cur->delta_ns -= delay_ns;

  if (prev == NULL)
    delta_head = new_job;
  else
    prev->next = new_job;
}

/* Free a whole list, return how many jobs it held.  */
static int free_list (struct job* head)
{
  int count = 0;
  while (head != NULL) {
    struct job* next = head->next;
    free (head);
    head = next;
    count++;
  }
  return count;
}

/* ---------- public API ---------- */

/* Submit a job that may run delay_ms from now.  It goes into the delta
   queue, not to the workers.  Returns 0, or -1 if out of memory.  */
int submit_job (int id, long delay_ms)
{
  struct job* new_job;

  if (delay_ms < 0)
    delay_ms = 0;
  new_job = (struct job*) malloc (sizeof (struct job));
  if (new_job == NULL)
    return -1;
  new_job->id = id;
  new_job->run_count = 0;

  pthread_mutex_lock (&queue_mutex);

  /* First account for time that already passed since the last tick.
     Otherwise the new job would be credited with it and could run
     up to one tick early.  */
  advance_to_now_locked ();

  new_job->due_ns = last_advance_ns + delay_ms * NS_PER_MS;
  insert_delta_locked (new_job, delay_ms * NS_PER_MS);

  /* A 0 ms job (or one tied with an already-due head) is released now
     instead of waiting for the next tick.  */
  advance_locked (0);

  pthread_mutex_unlock (&queue_mutex);
  return 0;
}

/* Manual mode only (tests): empty both lists, clock back to 0.  */
void reset_manual_clock (void)
{
  pthread_mutex_lock (&queue_mutex);
  free_list (delta_head);
  free_list (ready_head);
  delta_head = ready_head = ready_tail = NULL;
  manual_clock = 1;
  virtual_now_ns = 0;
  last_advance_ns = 0;
  shutting_down = 0;
  pthread_mutex_unlock (&queue_mutex);
}

/* Manual mode only (tests): move the virtual clock forward.  */
void advance_time (long ms)
{
  pthread_mutex_lock (&queue_mutex);
  virtual_now_ns += ms * NS_PER_MS;
  advance_to_now_locked ();
  pthread_mutex_unlock (&queue_mutex);
}

/* ---------- threads ---------- */

/* Take ready jobs until shutdown.  Blocks on ready_cond (no spinning)
   while the ready list is empty.  On shutdown it first finishes the
   jobs that are already ready, then exits.  */
static void* worker_thread (void* arg)
{
  (void) arg;
  while (1) {
    struct job* job;

    pthread_mutex_lock (&queue_mutex);
    /* "while", not "if": wake-ups can be spurious, and another worker
       may have taken the job first.  */
    while (ready_head == NULL && !shutting_down)
      pthread_cond_wait (&ready_cond, &queue_mutex);
    if (ready_head == NULL) {          /* shutting down, nothing left */
      pthread_mutex_unlock (&queue_mutex);
      break;
    }
    /* Remove the job under the mutex: no other worker can see it now,
       so it runs exactly once.  */
    job = ready_head;
    ready_head = job->next;
    if (ready_head == NULL)
      ready_tail = NULL;
    pthread_mutex_unlock (&queue_mutex);

    /* Run and free outside the lock, so workers run in parallel.  */
    process_job (job);
    free (job);
  }
  return NULL;
}

/* The dedicated timer: wakes every TICK_MS and advances the delta queue
   by the real time that passed.  Sleeping to an absolute deadline
   (TIMER_ABSTIME, slide 230) keeps the ticks from drifting.  */
static void* timer_thread (void* arg)
{
  struct timespec next;

  (void) arg;
  clock_gettime (CLOCK_MONOTONIC, &next);
  while (1) {
    next.tv_nsec += TICK_MS * NS_PER_MS;
    if (next.tv_nsec >= 1000000000L) {     /* carry into seconds */
      next.tv_nsec -= 1000000000L;
      next.tv_sec++;
    }
    /* clock_nanosleep returns the error number itself (not -1/errno).  */
    while (clock_nanosleep (CLOCK_MONOTONIC, TIMER_ABSTIME, &next, NULL) == EINTR)
      ;

    pthread_mutex_lock (&queue_mutex);
    if (shutting_down) {
      pthread_mutex_unlock (&queue_mutex);
      break;
    }
    /* Measure the real elapsed time instead of assuming TICK_MS: a late
       tick then releases everything that matured meanwhile.  */
    advance_to_now_locked ();
    pthread_mutex_unlock (&queue_mutex);
  }
  return NULL;
}

/* Start the timer thread and n workers on the real clock.  */
void start_system (int n)
{
  int i;

  if (n < 1 || n > MAX_WORKERS) {
    fprintf (stderr, "start_system: 1..%d workers\n", MAX_WORKERS);
    exit (1);
  }
  manual_clock = 0;
  shutting_down = 0;
  last_advance_ns = now_ns ();
  num_workers = n;
  if (pthread_create (&timer_tid, NULL, timer_thread, NULL) != 0) {
    perror ("pthread_create timer");
    exit (1);
  }
  for (i = 0; i < n; i++)
    if (pthread_create (&worker_tids[i], NULL, worker_thread, NULL) != 0) {
      perror ("pthread_create worker");
      exit (1);
    }
}

/* Stop everything: no new jobs are released, workers finish the jobs
   already ready (and any job mid-execution), all threads are joined,
   and the jobs still waiting in the delta queue are freed.
   Returns how many waiting jobs were cancelled.  */
int stop_system (void)
{
  int i, cancelled;

  pthread_mutex_lock (&queue_mutex);
  shutting_down = 1;
  pthread_cond_broadcast (&ready_cond);    /* wake every waiting worker */
  pthread_mutex_unlock (&queue_mutex);

  pthread_join (timer_tid, NULL);
  for (i = 0; i < num_workers; i++)
    pthread_join (worker_tids[i], NULL);
  num_workers = 0;

  /* Only this thread is left, but lock anyway for consistency.  */
  pthread_mutex_lock (&queue_mutex);
  cancelled = free_list (delta_head);
  delta_head = NULL;
  pthread_mutex_unlock (&queue_mutex);
  return cancelled;
}
