/* Tests for the timed job queue (job-queue3.c): one function per test
   case of the assignment guide.  Run all: ./test-job-queue3
   Run some: ./test-job-queue3 1.2 3.1  */

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "job-queue3.h"

#define MAX_IDS 2000            /* job ids tracked by the statistics */

/* ---------- statistics (protected by stats_mutex) ---------- */

pthread_mutex_t stats_mutex = PTHREAD_MUTEX_INITIALIZER;
pthread_cond_t done_cond = PTHREAD_COND_INITIALIZER;  /* signalled per finished job */
int runs_per_id[MAX_IDS];    /* how many times each job id ran */
int run_order[MAX_IDS];      /* job ids in the order they ran */
int jobs_run = 0;
int early_count = 0;         /* jobs that ran before their due time */
long long max_late_ns = 0;

/* Set before the threads start, only read by them.  */
long long base_ns = 0;       /* start of the current test, for printing */
long job_work_ms = 0;        /* simulated work per job (TC-3.3) */
int verbose = 0;             /* print a line per job */

/* The work itself (declared extern in job-queue3.h, called by a worker).
   Records statistics so the tests can check that every job ran exactly
   once and never before its due time.  */
void process_job (struct job* job)
{
  long long late_ns = current_ns () - job->due_ns;

  job->run_count++;
  if (verbose)
    printf ("  job %d ran at %lld ms (due %lld ms, late %.2f ms)\n",
            job->id, (current_ns () - base_ns) / NS_PER_MS,
            (job->due_ns - base_ns) / NS_PER_MS, late_ns / 1e6);

  if (job_work_ms > 0)
    sleep_ms (job_work_ms);

  pthread_mutex_lock (&stats_mutex);
  if (job->id >= 0 && job->id < MAX_IDS)
    runs_per_id[job->id] += job->run_count;
  if (jobs_run < MAX_IDS)
    run_order[jobs_run] = job->id;
  jobs_run++;
  if (late_ns < 0)
    early_count++;
  if (late_ns > max_late_ns)
    max_late_ns = late_ns;
  pthread_cond_broadcast (&done_cond);
  pthread_mutex_unlock (&stats_mutex);
}

/* ---------- helpers ---------- */

int failures = 0;

static void check (int ok, const char* what)
{
  printf ("  [%s] %s\n", ok ? "PASS" : "FAIL", what);
  if (!ok)
    failures++;
}

static void reset_stats (void)
{
  pthread_mutex_lock (&stats_mutex);
  memset (runs_per_id, 0, sizeof (runs_per_id));
  jobs_run = early_count = 0;
  max_late_ns = 0;
  pthread_mutex_unlock (&stats_mutex);
  job_work_ms = 0;
  verbose = 0;
}

/* Start the queue on the real clock, remember the start for printing.  */
static void start_test (int workers)
{
  base_ns = now_ns ();
  start_system (workers);
}

/* Wait until `count` jobs ran.  Uses the timed wait from the lecture
   (slides 132/182): absolute CLOCK_REALTIME deadline = now + timeout,
   ETIMEDOUT when it passes.  Returns 0 or ETIMEDOUT.  */
static int wait_for_done (int count, long timeout_ms)
{
  struct timespec deadline;
  int rc = 0;

  clock_gettime (CLOCK_REALTIME, &deadline);
  deadline.tv_sec += timeout_ms / 1000;
  deadline.tv_nsec += (timeout_ms % 1000) * NS_PER_MS;
  if (deadline.tv_nsec >= 1000000000L) {
    deadline.tv_nsec -= 1000000000L;
    deadline.tv_sec++;
  }
  pthread_mutex_lock (&stats_mutex);
  while (jobs_run < count && rc == 0)
    rc = pthread_cond_timedwait (&done_cond, &stats_mutex, &deadline);
  if (jobs_run >= count)
    rc = 0;
  pthread_mutex_unlock (&stats_mutex);
  return rc;
}

/* The delta chain in ms, e.g. "100 0 150 150", or "(empty)".
   Returns 0 if any delta is negative.  */
static int chain_str (char* buf, size_t size)
{
  struct job* j;
  size_t len = 0;
  int ok = 1;

  buf[0] = '\0';
  pthread_mutex_lock (&queue_mutex);
  for (j = delta_head; j != NULL; j = j->next) {
    if (j->delta_ns < 0)
      ok = 0;
    len += snprintf (buf + len, size - len, "%s%lld",
                     len ? " " : "", j->delta_ns / NS_PER_MS);
    if (len >= size)
      break;
  }
  pthread_mutex_unlock (&queue_mutex);
  if (buf[0] == '\0')
    snprintf (buf, size, "(empty)");
  return ok;
}

/* Manual mode has no workers: pop every released job, store the ids.  */
static int take_released (int* ids, int max)
{
  int n = 0;
  pthread_mutex_lock (&queue_mutex);
  while (ready_head != NULL) {
    struct job* j = ready_head;
    ready_head = j->next;
    if (n < max)
      ids[n] = j->id;
    n++;
    free (j);
  }
  ready_tail = NULL;
  pthread_mutex_unlock (&queue_mutex);
  return n;
}

static int same_ids (const int* got, int n, const int* want, int m)
{
  return n == m && memcmp (got, want, n * sizeof (int)) == 0;
}

static void print_ids (const char* label, const int* ids, int n)
{
  int i;
  printf ("    %s:", label);
  for (i = 0; i < n; i++)
    printf (" %d", ids[i]);
  printf ("%s\n", n ? "" : " (none)");
}

/* Real clock, 1 worker (so the run order is observable): submit jobs
   0..n-1 with the given delays, check they run in `want` order and
   none runs early.  */
static void real_order_test (const long* delays, int n, const int* want)
{
  int i;

  reset_stats ();
  verbose = 1;
  start_test (1);
  for (i = 0; i < n; i++)
    submit_job (i, delays[i]);
  wait_for_done (n, 3000);
  stop_system ();

  check (jobs_run == n, "real clock: every job ran");
  check (same_ids (run_order, jobs_run, want, n), "real clock: ran in due-time order");
  check (early_count == 0, "real clock: no job ran before its due time");
  printf ("    max lateness %.2f ms\n", max_late_ns / 1e6);
}

/* ---------- the test cases from the guide ---------- */

/* Live example: submit_job(0, 100) plus out-of-order jobs.  */
static void test_demo (void)
{
  printf ("demo: 3 workers, submit_job(0,100), (1,400), (2,250), (3,0)\n");
  reset_stats ();
  verbose = 1;
  start_test (3);
  submit_job (0, 100);
  submit_job (1, 400);
  submit_job (2, 250);
  submit_job (3, 0);
  wait_for_done (4, 3000);
  stop_system ();
  check (jobs_run == 4 && early_count == 0, "all 4 ran, none early");
}

static void test_1_1 (void)
{
  char chain[256];
  int ids[8], n;
  const long delays[] = { 100, 250, 500 };
  const int order[] = { 0, 1, 2 };

  printf ("TC-1.1 ascending delays 100, 250, 500\n");
  reset_manual_clock ();
  submit_job (0, 100);
  submit_job (1, 250);
  submit_job (2, 500);
  chain_str (chain, sizeof chain);
  printf ("    deltas: %s\n", chain);
  check (strcmp (chain, "100 150 250") == 0, "deltas are 100 150 250");
  advance_time (500);
  n = take_released (ids, 8);
  print_ids ("released", ids, n);
  check (same_ids (ids, n, order, 3), "released in order 0 1 2");

  real_order_test (delays, 3, order);
}

static void test_1_2 (void)
{
  char chain[256];
  int ids[8], n;
  const long delays[] = { 400, 100, 250, 100 };
  const int first[] = { 1, 3 }, second[] = { 2 }, third[] = { 0 };
  const int order[] = { 1, 3, 2, 0 };

  printf ("TC-1.2 out-of-order and tied delays 400, 100, 250, 100 (ids 0-3)\n");
  reset_manual_clock ();
  submit_job (0, 400);
  submit_job (1, 100);
  submit_job (2, 250);
  submit_job (3, 100);
  chain_str (chain, sizeof chain);
  printf ("    deltas: %s\n", chain);
  check (strcmp (chain, "100 0 150 150") == 0, "deltas are 100 0 150 150");

  advance_time (99);
  n = take_released (ids, 8);
  check (n == 0, "at 99 ms nothing is released (none early)");
  advance_time (1);
  n = take_released (ids, 8);
  print_ids ("at 100 ms", ids, n);
  check (same_ids (ids, n, first, 2), "at 100 ms both tied jobs (1, 3) released");
  advance_time (149);
  n = take_released (ids, 8);
  check (n == 0, "at 249 ms nothing is released");
  advance_time (1);
  n = take_released (ids, 8);
  check (same_ids (ids, n, second, 1), "at 250 ms job 2 released");
  advance_time (150);
  n = take_released (ids, 8);
  check (same_ids (ids, n, third, 1), "at 400 ms job 0 released");

  real_order_test (delays, 4, order);
}

static void test_1_3 (void)
{
  char chain[256];
  int ids[8], n;
  long long late_ns;

  printf ("TC-1.3 0 ms delay on an empty and on an active queue\n");
  reset_manual_clock ();
  submit_job (0, 0);
  n = take_released (ids, 8);
  check (n == 1 && ids[0] == 0, "empty queue: 0 ms job released at once");
  chain_str (chain, sizeof chain);
  check (strcmp (chain, "(empty)") == 0, "empty queue: delta queue still empty");

  submit_job (1, 100);
  submit_job (2, 200);
  advance_time (30);
  submit_job (3, 0);
  n = take_released (ids, 8);
  chain_str (chain, sizeof chain);
  printf ("    deltas after 0 ms job: %s\n", chain);
  check (n == 1 && ids[0] == 3, "active queue: 0 ms job released at once");
  check (strcmp (chain, "70 100") == 0, "active queue: other deltas untouched (70 100)");
  reset_manual_clock ();                /* free jobs 1 and 2 */

  /* Real clock: 0 ms job with workers already running.  */
  reset_stats ();
  start_test (2);
  submit_job (10, 300);
  sleep_ms (50);
  submit_job (11, 0);
  wait_for_done (1, 1000);
  /* Workers are still running: read the statistics under their mutex.  */
  pthread_mutex_lock (&stats_mutex);
  n = jobs_run;
  ids[0] = run_order[0];
  late_ns = max_late_ns;
  pthread_mutex_unlock (&stats_mutex);
  check (n == 1 && ids[0] == 11, "real clock: 0 ms job ran first");
  printf ("    0 ms job lateness %.3f ms\n", late_ns / 1e6);
  check (late_ns < 5 * NS_PER_MS, "real clock: ran promptly (< 5 ms)");
  wait_for_done (2, 1000);
  stop_system ();
  check (jobs_run == 2 && early_count == 0, "real clock: other job still ran on time");
}

static void test_2_1 (void)
{
  char chain[256];
  int ids[8], n;
  const int want[] = { 0, 1, 2 };

  printf ("TC-2.1 jobs at 100, 150, 200, 600; advance 250 in one step\n");
  reset_manual_clock ();
  submit_job (0, 100);
  submit_job (1, 150);
  submit_job (2, 200);
  submit_job (3, 600);
  chain_str (chain, sizeof chain);
  printf ("    deltas before: %s\n", chain);
  advance_time (250);
  n = take_released (ids, 8);
  chain_str (chain, sizeof chain);
  print_ids ("released", ids, n);
  printf ("    deltas after: %s\n", chain);
  check (same_ids (ids, n, want, 3), "first three jobs released together");
  check (strcmp (chain, "350") == 0, "600 ms job left with 350 ms");
  reset_manual_clock ();                /* free job 3 */
}

static void test_2_2 (void)
{
  const long due[] = { 120, 300, 500 };
  const long want_at[] = { 150, 300, 500 };   /* first 50 ms tick >= due */
  long released_at[3] = { -1, -1, -1 };
  int ids[8], n, i, t, ok = 1;

  printf ("TC-2.2 jobs at 120, 300, 500; advance in 50 ms ticks\n");
  reset_manual_clock ();
  for (i = 0; i < 3; i++)
    submit_job (i, due[i]);
  for (t = 50; t <= 600; t += 50) {
    advance_time (50);
    n = take_released (ids, 8);
    for (i = 0; i < n; i++) {
      printf ("    t=%d ms: job %d (due %ld)\n", t, ids[i], due[ids[i]]);
      if (released_at[ids[i]] != -1)
        ok = 0;                         /* released twice */
      released_at[ids[i]] = t;
    }
  }
  for (i = 0; i < 3; i++)
    if (released_at[i] < due[i] || released_at[i] != want_at[i])
      ok = 0;
  check (ok, "each job fired once, on the first tick at/after its due time");
}

static void test_2_3 (void)
{
  char chain[256];
  int ids[8], n, ok;

  printf ("TC-2.3 advance time on an empty delta queue\n");
  reset_manual_clock ();
  advance_time (100);
  advance_time (0);
  n = take_released (ids, 8);
  ok = chain_str (chain, sizeof chain);
  check (n == 0, "no bogus job released");
  check (ok && strcmp (chain, "(empty)") == 0, "queue empty, no negative delta");
  submit_job (0, 50);
  chain_str (chain, sizeof chain);
  check (strcmp (chain, "50") == 0, "next job gets its full 50 ms (no stale time)");
  reset_manual_clock ();                /* free job 0 */
}

/* --- TC-3.1 stress --- */

#define STRESS_JOBS       1000
#define STRESS_SUBMITTERS 4
long stress_delay[STRESS_JOBS];

struct submit_range { int first; int count; };

static void* submitter_thread (void* arg)
{
  struct submit_range* r = (struct submit_range*) arg;
  int i;
  for (i = r->first; i < r->first + r->count; i++) {
    submit_job (i, stress_delay[i]);
    if (i % 25 == 0)
      sleep_ms (1);                  /* spread submissions across ticks */
  }
  return NULL;
}

static void test_3_1 (void)
{
  pthread_t sub[STRESS_SUBMITTERS];
  struct submit_range range[STRESS_SUBMITTERS];
  int i, once = 1, cancelled;
  int per = STRESS_JOBS / STRESS_SUBMITTERS;

  printf ("TC-3.1 stress: 8 workers, %d submitters, %d jobs, delays 0-500 ms\n",
          STRESS_SUBMITTERS, STRESS_JOBS);
  srand (42);
  for (i = 0; i < STRESS_JOBS; i++)
    stress_delay[i] = rand () % 501;

  reset_stats ();
  start_test (8);
  for (i = 0; i < STRESS_SUBMITTERS; i++) {
    range[i].first = i * per;
    range[i].count = per;
    pthread_create (&sub[i], NULL, submitter_thread, &range[i]);
  }
  for (i = 0; i < STRESS_SUBMITTERS; i++)
    pthread_join (sub[i], NULL);
  wait_for_done (STRESS_JOBS, 5000);
  cancelled = stop_system ();

  for (i = 0; i < STRESS_JOBS; i++)
    if (runs_per_id[i] != 1)
      once = 0;
  printf ("    ran %d, cancelled %d, early %d, max lateness %.2f ms\n",
          jobs_run, cancelled, early_count, max_late_ns / 1e6);
  check (once, "every job executed exactly once");
  check (early_count == 0, "no job ran before submit_time + delay");
  check (jobs_run == STRESS_JOBS && cancelled == 0,
         "no job lost or left behind (freeing: see valgrind)");
}

static void test_3_2 (void)
{
  struct timespec c0, c1;
  long long cpu_ns, wall0, wall_ns;
  int ran;

  printf ("TC-3.2 4 workers started, jobs not mature for 1 s\n");
  reset_stats ();
  start_test (4);
  submit_job (0, 1000);
  submit_job (1, 1000);
  submit_job (2, 1000);

  /* Per-process CPU clock (slide 229): CPU time of ALL our threads.  */
  clock_gettime (CLOCK_PROCESS_CPUTIME_ID, &c0);
  wall0 = now_ns ();
  sleep_ms (800);
  clock_gettime (CLOCK_PROCESS_CPUTIME_ID, &c1);
  wall_ns = now_ns () - wall0;
  cpu_ns = (c1.tv_sec - c0.tv_sec) * 1000000000LL + (c1.tv_nsec - c0.tv_nsec);

  pthread_mutex_lock (&stats_mutex);
  ran = jobs_run;
  pthread_mutex_unlock (&stats_mutex);

  printf ("    CPU used %.2f ms in %.0f ms wall time (%.2f%%)\n",
          cpu_ns / 1e6, wall_ns / 1e6, 100.0 * cpu_ns / wall_ns);
  check (ran == 0, "no job handed to a worker before it matured");
  check (cpu_ns < wall_ns / 20, "workers block, no busy-spinning (CPU < 5%)");
  wait_for_done (3, 2000);
  stop_system ();
  check (jobs_run == 3 && early_count == 0, "jobs ran once they matured");
}

static void test_3_3 (void)
{
  int i, cancelled;
  long long t0, stop_ms;

  printf ("TC-3.3 shutdown with jobs mid-execution, ready and pending\n");
  reset_stats ();
  job_work_ms = 200;
  start_test (4);
  for (i = 0; i < 4; i++)
    submit_job (i, 0);          /* 0-3: taken by the 4 workers, running */
  for (i = 4; i < 8; i++)
    submit_job (i, 0);          /* 4-7: ready, waiting for a free worker */
  for (i = 8; i < 13; i++)
    submit_job (i, 5000);       /* 8-12: still pending in the delta queue */
  sleep_ms (50);

  t0 = now_ns ();
  cancelled = stop_system ();
  stop_ms = (now_ns () - t0) / NS_PER_MS;

  printf ("    shutdown took %lld ms: ran %d, cancelled %d\n",
          stop_ms, jobs_run, cancelled);
  check (1, "stop_system returned: timer and all workers joined (no deadlock/orphan)");
  check (jobs_run == 8, "running and ready jobs finished");
  check (cancelled == 5, "pending jobs cancelled and freed");
  check (delta_head == NULL && ready_head == NULL, "both lists empty after shutdown");
  check (stop_ms < 1000, "shutdown did not wait for the pending 5 s jobs");
  job_work_ms = 0;
}

struct test { const char* name; void (*fn) (void); };

int main (int argc, char* argv[])
{
  const struct test tests[] = {
    { "demo", test_demo },
    { "1.1", test_1_1 }, { "1.2", test_1_2 }, { "1.3", test_1_3 },
    { "2.1", test_2_1 }, { "2.2", test_2_2 }, { "2.3", test_2_3 },
    { "3.1", test_3_1 }, { "3.2", test_3_2 }, { "3.3", test_3_3 },
  };
  int n = sizeof (tests) / sizeof (tests[0]);
  int i, a, ran = 0;

  /* No arguments: run everything.  Otherwise run the named tests.  */
  for (i = 0; i < n; i++) {
    int wanted = (argc == 1);
    for (a = 1; a < argc; a++)
      if (strcmp (argv[a], tests[i].name) == 0)
        wanted = 1;
    if (wanted) {
      tests[i].fn ();
      printf ("\n");
      ran++;
    }
  }
  if (ran == 0) {
    fprintf (stderr, "usage: %s [demo 1.1 1.2 1.3 2.1 2.2 2.3 3.1 3.2 3.3]\n", argv[0]);
    return 2;
  }
  printf ("%s: %d failed check(s)\n", failures ? "FAILED" : "ALL PASSED", failures);
  return failures ? 1 : 0;
}
