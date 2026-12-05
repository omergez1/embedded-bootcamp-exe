CFLAGS = -Wall -Wextra -Werror
SRCS   = job-queue3.c test-job-queue3.c
DEPS   = $(SRCS) job-queue3.h

all: test-job-queue3

test-job-queue3: $(DEPS)
	gcc $(CFLAGS) $(SRCS) -o test-job-queue3 -pthread

# ThreadSanitizer: finds data races
tsan: $(DEPS)
	gcc $(CFLAGS) -g -O1 -fsanitize=thread $(SRCS) -o test-job-queue3-tsan -pthread

# AddressSanitizer (+ LeakSanitizer): finds leaks, double free, use-after-free
asan: $(DEPS)
	gcc $(CFLAGS) -g -fsanitize=address,undefined $(SRCS) -o test-job-queue3-asan -pthread

clean:
	rm -f test-job-queue3 test-job-queue3-tsan test-job-queue3-asan

.PHONY: all tsan asan clean
