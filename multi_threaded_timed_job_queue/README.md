# multi_threaded_timed_job_queue

A multi-threaded **timed** job queue built on a **delta queue** (תור הפרשים), extended from
`job-queue3.c`. Jobs are submitted with a delay (`submit_job(id, delay_ms)`) and run on a
worker thread only once that delay has passed.

## Files

| File | Contents |
|---|---|
| `job-queue3.h` | `struct job` and the queue API |
| `job-queue3.c` | The queue: delta queue, worker threads, timer thread, shutdown |
| `test-job-queue3.c` | `process_job` (the work, declared `extern` by the queue as in the original template), statistics, one test function per test case, `main` |

## Design

- **Delta queue** (`delta_head`): pending jobs sorted by due time. Each node stores only
  `delta_ns`, the time after the node in front of it. Advancing time changes only the head.
- **Ready list** (`ready_head` / `ready_tail`): jobs whose time is up, in FIFO order. Workers
  take jobs only from this list, so a job that isn't due yet never reaches a worker.
- **One mutex** (`queue_mutex`) protects both lists. A **condition variable**
  (`ready_cond`) replaces the semaphore from the original job-queue3: workers
  `pthread_cond_wait` in a `while` loop until the ready list has a job, or until shutdown.
- **Timer thread**: wakes every 10 ms with `clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME)`.
  The absolute deadline keeps the ticks from drifting. On each tick it measures the real
  elapsed time with `clock_gettime` and advances the queue by that amount. In one step,
  `advance_locked` releases every job that has expired and subtracts the leftover time from
  the new head.
- **Submit catches up first**: `submit_job` advances the queue to "now" before inserting.
  Otherwise, time that passed since the last tick would also count toward the new job's
  delay, and the job could run early. Ties are inserted after equal jobs (FIFO). A 0 ms job
  is released immediately.
- **Shutdown** (`stop_system`): sets `shutting_down` and broadcasts. The timer thread exits.
  Workers finish the jobs that are already ready, plus any job they're in the middle of,
  then exit. All threads are joined, and jobs still pending in the delta queue are freed
  and counted as cancelled.
- Time is kept internally in nanoseconds (`CLOCK_MONOTONIC`), and the API takes ms.

Only material from the lecture slides is used: pthreads, mutex, condition variables,
`clock_gettime`, `clock_nanosleep`, `nanosleep`, and `pthread_cond_timedwait`
(used by the tests).

## Build and run

```bash
make                       # gcc -Wall -Wextra -Werror job-queue3.c test-job-queue3.c -o test-job-queue3 -pthread
./test-job-queue3          # run every test case
./test-job-queue3 1.2 3.1  # run selected tests (demo, 1.1 ... 3.3)
```

Race and leak checks with the sanitizers (as the guide asks). They need the runtime
libraries once: `sudo dnf install libtsan libasan libubsan`.

```bash
make tsan && ./test-job-queue3-tsan   # ThreadSanitizer: data races
make asan && ./test-job-queue3-asan   # AddressSanitizer + LeakSanitizer + UBSan:
                                      # leaks, double free, use-after-free, undefined behavior
```

The same checks with valgrind (no rebuild needed):

```bash
valgrind --leak-check=full ./test-job-queue3   # memory: leaks, double free
valgrind --tool=helgrind ./test-job-queue3     # threads: data races, lock order
```

The tests for TC-1.x and TC-2.x use a **manual clock** (`advance_time(ms)`), so their
results are exact and repeatable. TC-1.1 and 1.2 also run again on the real clock with one
worker, to check the order in which jobs actually execute. TC-3.x run on the real clock.

## Test results

Build: `-Wall -Wextra -Werror`, 0 warnings. The whole test program (all 10 tests) was run 20 times in a row: all 20 runs passed.
ThreadSanitizer (`-fsanitize=thread`): 0 warnings, all tests passed, 7 runs in a row clean.
AddressSanitizer + LeakSanitizer + UBSan (`-fsanitize=address,undefined`): 0 errors, no
leaks reported, all tests passed, 7 runs in a row clean.
Both tools were first checked on a small program with a deliberate race and a deliberate
leak, and caught both, so "no output" here really means "nothing found".
valgrind memcheck: 1,064 allocs, 1,064 frees, *All heap blocks were freed -- no leaks are possible*, 0 errors.
valgrind helgrind: 0 errors.

| Test ID | Category | Scenario & Setup | Expected Behavior / Pass Criteria | Result |
| :--- | :--- | :--- | :--- | :--- |
| **TC-1.1** | Delta Ordering | Enqueue `100ms`, `250ms`, `500ms`. | Deltas `100, 150, 250`; run order 100 -> 250 -> 500. | **PASS**: deltas `100 150 250`; real clock ran 0, 1, 2 at 100/250/500 ms, max lateness 1.72 ms |
| **TC-1.2** | Delta Ordering | `400ms`, `100ms`, `250ms`, `100ms`. | Deltas `100, 0, 150, 150`; tied jobs first, none early. | **PASS**: deltas `100 0 150 150`; nothing released at 99 ms; jobs 1 and 3 at 100 ms, job 2 at 250 ms, job 0 at 400 ms; real clock order 1, 3, 2, 0 |
| **TC-1.3** | Delta Ordering | `0ms` job on an empty and on an active queue. | Accepted, runs promptly, deltas intact. | **PASS**: released immediately in both cases; other deltas unchanged (`70 100`); real clock lateness 0.10 ms |
| **TC-2.1** | Time & Expiration | Jobs at `100, 150, 200, 600`; advance `250ms` once. | First three released; 600 ms job has `350ms` left. | **PASS**: deltas `100 50 50 400` -> released 0, 1, 2; remaining `350` |
| **TC-2.2** | Time & Expiration | Jobs at `120, 300, 500`; `50ms` ticks. | No early firing; each fires once when due. | **PASS**: job 0 at tick 150 (due 120), job 1 at 300, job 2 at 500; each released once |
| **TC-2.3** | Time & Expiration | Advance an empty queue. | No crash, no bogus job, no negative delta. | **PASS**: nothing released, queue empty; a later 50 ms job still gets its full 50 ms |
| **TC-3.1** | Worker Sync | 8 workers, 4 submitter threads, 1000 jobs, random delays 0-500 ms. | Each job runs exactly once, at or after `submit + delay`, freed once. | **PASS**: 1000 ran, 0 cancelled, 0 early, every job exactly once; ASan/LSan and valgrind: no leaks, no double free; max lateness 10.49 ms (about one tick) |
| **TC-3.2** | Worker Sync | 4 workers started, jobs due in 1 s. | Workers block, no busy-spinning. | **PASS**: no job handed out early; CPU 0.87 ms over 801 ms wall time (0.11%, measured with `CLOCK_PROCESS_CPUTIME_ID`) |
| **TC-3.3** | Shutdown | Shutdown with 4 jobs mid-execution (200 ms of work), 4 ready, 5 pending (5 s). | No deadlock, leak or orphan thread. | **PASS**: all threads joined in 351 ms; 8 jobs ran, 5 pending cancelled and freed; both lists empty; TSan: no races, ASan/LSan and valgrind: no leaks |

## Test output

Full stdout of `./test-job-queue3` (exit code 0):

```text
demo: 3 workers, submit_job(0,100), (1,400), (2,250), (3,0)
  job 3 ran at 0 ms (due 0 ms, late 0.06 ms)
  job 0 ran at 100 ms (due 100 ms, late 0.42 ms)
  job 2 ran at 251 ms (due 250 ms, late 0.90 ms)
  job 1 ran at 400 ms (due 400 ms, late 0.56 ms)
  [PASS] all 4 ran, none early

TC-1.1 ascending delays 100, 250, 500
    deltas: 100 150 250
  [PASS] deltas are 100 150 250
    released: 0 1 2
  [PASS] released in order 0 1 2
  job 0 ran at 100 ms (due 100 ms, late 0.51 ms)
  job 1 ran at 251 ms (due 250 ms, late 1.72 ms)
  job 2 ran at 500 ms (due 500 ms, late 0.61 ms)
  [PASS] real clock: every job ran
  [PASS] real clock: ran in due-time order
  [PASS] real clock: no job ran before its due time
    max lateness 1.72 ms

TC-1.2 out-of-order and tied delays 400, 100, 250, 100 (ids 0-3)
    deltas: 100 0 150 150
  [PASS] deltas are 100 0 150 150
  [PASS] at 99 ms nothing is released (none early)
    at 100 ms: 1 3
  [PASS] at 100 ms both tied jobs (1, 3) released
  [PASS] at 249 ms nothing is released
  [PASS] at 250 ms job 2 released
  [PASS] at 400 ms job 0 released
  job 1 ran at 100 ms (due 100 ms, late 0.50 ms)
  job 3 ran at 100 ms (due 100 ms, late 0.54 ms)
  job 2 ran at 250 ms (due 250 ms, late 0.38 ms)
  job 0 ran at 400 ms (due 400 ms, late 0.55 ms)
  [PASS] real clock: every job ran
  [PASS] real clock: ran in due-time order
  [PASS] real clock: no job ran before its due time
    max lateness 0.55 ms

TC-1.3 0 ms delay on an empty and on an active queue
  [PASS] empty queue: 0 ms job released at once
  [PASS] empty queue: delta queue still empty
    deltas after 0 ms job: 70 100
  [PASS] active queue: 0 ms job released at once
  [PASS] active queue: other deltas untouched (70 100)
  [PASS] real clock: 0 ms job ran first
    0 ms job lateness 0.096 ms
  [PASS] real clock: ran promptly (< 5 ms)
  [PASS] real clock: other job still ran on time

TC-2.1 jobs at 100, 150, 200, 600; advance 250 in one step
    deltas before: 100 50 50 400
    released: 0 1 2
    deltas after: 350
  [PASS] first three jobs released together
  [PASS] 600 ms job left with 350 ms

TC-2.2 jobs at 120, 300, 500; advance in 50 ms ticks
    t=150 ms: job 0 (due 120)
    t=300 ms: job 1 (due 300)
    t=500 ms: job 2 (due 500)
  [PASS] each job fired once, on the first tick at/after its due time

TC-2.3 advance time on an empty delta queue
  [PASS] no bogus job released
  [PASS] queue empty, no negative delta
  [PASS] next job gets its full 50 ms (no stale time)

TC-3.1 stress: 8 workers, 4 submitters, 1000 jobs, delays 0-500 ms
    ran 1000, cancelled 0, early 0, max lateness 10.49 ms
  [PASS] every job executed exactly once
  [PASS] no job ran before submit_time + delay
  [PASS] no job lost or left behind (freeing: see valgrind)

TC-3.2 4 workers started, jobs not mature for 1 s
    CPU used 0.87 ms in 801 ms wall time (0.11%)
  [PASS] no job handed to a worker before it matured
  [PASS] workers block, no busy-spinning (CPU < 5%)
  [PASS] jobs ran once they matured

TC-3.3 shutdown with jobs mid-execution, ready and pending
    shutdown took 351 ms: ran 8, cancelled 5
  [PASS] stop_system returned: timer and all workers joined (no deadlock/orphan)
  [PASS] running and ready jobs finished
  [PASS] pending jobs cancelled and freed
  [PASS] both lists empty after shutdown
  [PASS] shutdown did not wait for the pending 5 s jobs

ALL PASSED: 0 failed check(s)
```

valgrind summary (memcheck, then helgrind):

```text
HEAP SUMMARY:
    in use at exit: 0 bytes in 0 blocks
  total heap usage: 1,064 allocs, 1,064 frees, 50,096 bytes allocated
All heap blocks were freed -- no leaks are possible
ERROR SUMMARY: 0 errors from 0 contexts (suppressed: 0 from 0)
ERROR SUMMARY: 0 errors from 0 contexts (suppressed: 18611 from 68)
```

Sanitizer runs (the tests print the same PASS lines as above; only the end is shown):

```text
$ ./test-job-queue3-tsan
...
ALL PASSED: 0 failed check(s)
$ echo $?
0
$ grep -c "WARNING: ThreadSanitizer" output
0

$ ./test-job-queue3-asan
...
ALL PASSED: 0 failed check(s)
$ echo $?
0
$ grep -cE "ERROR: |runtime error" output
0
```
