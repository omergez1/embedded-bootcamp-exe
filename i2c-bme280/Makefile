# Cross-compile for the RPi 5 with the Buildroot toolchain.
# Override on the command line, e.g. make CC=gcc for a host build.
# Bootlin toolchain (same one Buildroot uses), unpacked from dl/.
BR_HOST ?= $(HOME)/toolchains/aarch64--glibc--stable-2025.08-1
CC       = $(BR_HOST)/bin/aarch64-buildroot-linux-gnu-gcc
CFLAGS  ?= -O2 -Wall -Wextra

PROGS = bme280_id bme280_temp

all: $(PROGS)

%: %.c
	$(CC) $(CFLAGS) -o $@ $<

clean:
	rm -f $(PROGS)

.PHONY: all clean
