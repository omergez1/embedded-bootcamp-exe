// SPDX-License-Identifier: GPL-2.0
/*
 * hello_kmod_stats - get the driver statistics with HELLO_STATSGET, or clear
 * them with HELLO_STATSCLR ("hello_kmod_stats clear").
 */
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include "hello_kmod_ioctl.h"

#define DEV "/dev/hello_kmod"

int main(int argc, char *argv[])
{
	struct hello_kmod_stats s;
	int fd;

	fd = open(DEV, O_RDONLY);
	if (fd < 0) {
		perror("open " DEV);
		return EXIT_FAILURE;
	}

	if (argc > 1 && strcmp(argv[1], "clear") == 0) {
		if (ioctl(fd, HELLO_STATSCLR, 0) < 0) {
			perror("ioctl HELLO_STATSCLR");
			close(fd);
			return EXIT_FAILURE;
		}
		printf("statistics cleared\n");
	}

	if (ioctl(fd, HELLO_STATSGET, &s) < 0) {
		perror("ioctl HELLO_STATSGET");
		close(fd);
		return EXIT_FAILURE;
	}

	printf("opens:         %llu\n", (unsigned long long)s.opens);
	printf("releases:      %llu\n", (unsigned long long)s.releases);
	printf("bytes written: %llu\n", (unsigned long long)s.bytes_written);
	printf("bytes read:    %llu\n", (unsigned long long)s.bytes_read);
	printf("buffered:      %u / %u bytes\n", s.buffered, s.buf_size);

	close(fd);
	return EXIT_SUCCESS;
}
