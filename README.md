# embedded-bootcamp-exe

Exercises from an Embedded Linux course, written in C. Each exercise is in its own folder
with a README describing the task, how to build it, and how to test it.

## Exercises

### User-space programming

| Folder | Topic |
|---|---|
| [job-queue2](job-queue2) | Job queue processed by worker threads, protected by a mutex |
| [sockets](sockets) | Multi-client chat server and client over a Unix domain socket |
| [multi_threaded_timed_job_queue](multi_threaded_timed_job_queue) | Timed job queue: delayed jobs in a delta queue, timer thread, condition-variable workers |

### Character device driver (Raspberry Pi 5)

These evolve one kernel module, `hello_kmod`, step by step into a character device driver.
Each folder contains the complete module at that step.

| Folder | Topic |
|---|---|
| [chardev-1-device-numbers](chardev-1-device-numbers) | Allocate and release a dynamic device number |
| [chardev-2-driver-registration](chardev-2-driver-registration) | Register a character device (`cdev`) |
| [chardev-3-device-files](chardev-3-device-files) | Create `/dev` and `/sys/class` entries automatically |
| [chardev-4-open-read-write-ioctl](chardev-4-open-read-write-ioctl) | Open/release with private data, 4 KB ring buffer read/write, ioctl statistics |

## Build

User-space exercises build with gcc (or `make` where the folder has a Makefile).
Threaded ones need `-lpthread`:

```bash
gcc -Wall -Wextra <exercise>.c -o <exercise> -lpthread
```

Kernel module exercises are cross-compiled for the Raspberry Pi 5 against a
Buildroot-built kernel:

```bash
make BR_OUTPUT=/path/to/buildroot/output
```
