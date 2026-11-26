// SPDX-License-Identifier: GPL-2.0
/*
 * hello_kmod_write - write a string (argv[1]) to /dev/hello_kmod and report
 * how many bytes the driver accepted. Optional argv[2]: repeat count, to fill
 * the ring buffer with a larger amount of data.
 */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define DEV "/dev/hello_kmod"

int main(int argc, char *argv[])
{
	const char *text;
	long repeat = 1, i, total = 0;
	size_t len;
	ssize_t n;
	int fd;

	if (argc < 2) {
		fprintf(stderr, "usage: %s <text> [repeat]\n", argv[0]);
		return EXIT_FAILURE;
	}
	text = argv[1];
	len = strlen(text);
	if (argc > 2)
		repeat = strtol(argv[2], NULL, 10);

	fd = open(DEV, O_WRONLY);
	if (fd < 0) {
		perror("open " DEV);
		return EXIT_FAILURE;
	}

	for (i = 0; i < repeat; i++) {
		n = write(fd, text, len);
		if (n < 0) {
			printf("write #%ld: %s\n", i + 1, strerror(errno));
			break;
		}
		total += n;
		if ((size_t)n < len) {
			printf("write #%ld: partial, %zd of %zu bytes (buffer full)\n",
			       i + 1, n, len);
			break;
		}
	}

	printf("wrote %ld bytes in total\n", total);
	close(fd);
	return EXIT_SUCCESS;
}
