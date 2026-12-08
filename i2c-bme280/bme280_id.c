/*
 * Class exercise: read the BME280 chip ID register (0xD0) over I2C.
 *
 * Usage: bme280_id [i2c-device] [address]
 *   defaults: /dev/i2c-1  0x76
 *
 * A genuine BME280 returns 0x60.
 */
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <linux/i2c-dev.h>

#define BME280_REG_ID   0xD0
#define BME280_CHIP_ID  0x60

int main(int argc, char *argv[])
{
	const char *dev = (argc > 1) ? argv[1] : "/dev/i2c-1";
	int addr = (argc > 2) ? (int)strtol(argv[2], NULL, 0) : 0x76;
	uint8_t reg = BME280_REG_ID;
	uint8_t id;
	int fd;

	fd = open(dev, O_RDWR);
	if (fd < 0) {
		fprintf(stderr, "open %s: %s\n", dev, strerror(errno));
		return 1;
	}

	if (ioctl(fd, I2C_SLAVE, addr) < 0) {
		fprintf(stderr, "ioctl I2C_SLAVE 0x%02x: %s\n", addr, strerror(errno));
		close(fd);
		return 1;
	}

	/* Write the register address, then read one byte back. */
	if (write(fd, &reg, 1) != 1) {
		fprintf(stderr, "write register address: %s\n", strerror(errno));
		close(fd);
		return 1;
	}
	if (read(fd, &id, 1) != 1) {
		fprintf(stderr, "read register: %s\n", strerror(errno));
		close(fd);
		return 1;
	}

	printf("BME280 at %s address 0x%02x: ID register (0x%02X) = 0x%02X%s\n",
	       dev, addr, BME280_REG_ID, id,
	       id == BME280_CHIP_ID ? " (BME280)" : " (unexpected, BME280 is 0x60)");

	close(fd);
	return 0;
}
