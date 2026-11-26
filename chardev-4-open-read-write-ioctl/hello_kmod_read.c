// SPDX-License-Identifier: GPL-2.0
/*
 * hello_kmod_read - read /dev/hello_kmod until EOF (ring buffer empty),
 * print the data and the number of bytes read. Optional argv[1]: maximum
 * number of bytes to read.
 */
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

#define DEV "/dev/hello_kmod"

int main(int argc, char *argv[])
{
	char buf[512];
	long max = -1, total = 0;
	size_t want;
	ssize_t n;
	int fd;

	if (argc > 1)
		max = strtol(argv[1], NULL, 10);

	fd = open(DEV, O_RDONLY);
	if (fd < 0) {
		perror("open " DEV);
		return EXIT_FAILURE;
	}

	for (;;) {
		want = sizeof(buf);
		if (max >= 0 && (size_t)(max - total) < want)
			want = max - total;
		if (want == 0)
			break;

		n = read(fd, buf, want);
		if (n < 0) {
			perror("read");
			close(fd);
			return EXIT_FAILURE;
		}
		if (n == 0)		/* EOF: head == tail */
			break;
		fwrite(buf, 1, n, stdout);
		total += n;
	}

	printf("\nread %ld bytes\n", total);
	close(fd);
	return EXIT_SUCCESS;
}
