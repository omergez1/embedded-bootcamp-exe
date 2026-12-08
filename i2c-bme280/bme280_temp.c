/*
 * Home exercise: read the temperature from a BME280 over I2C.
 *
 * Usage: bme280_temp [i2c-device] [address]
 *   defaults: /dev/i2c-1  0x76
 *
 * Registers used (BME280 datasheet, chapters 4 and 5):
 *   0xD0        id         - chip ID, must be 0x60
 *   0x88..0x8D  calib      - dig_T1 (unsigned 16), dig_T2, dig_T3 (signed 16),
 *                            little endian (LSB first)
 *   0xF4        ctrl_meas  - osrs_t[7:5], osrs_p[4:2], mode[1:0]
 *   0xF3        status     - bit 3 "measuring" is 1 while a conversion runs
 *   0xFA..0xFC  temp       - raw 20-bit value: msb[19:12], lsb[11:4], xlsb[7:4]
 *
 * Flow: check ID -> read calibration -> start a forced-mode measurement
 *       -> wait until done -> read raw value -> compensate (datasheet 4.2.3).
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

#define BME280_REG_CALIB_T  0x88
#define BME280_REG_ID       0xD0
#define BME280_REG_STATUS   0xF3
#define BME280_REG_CTRL     0xF4
#define BME280_REG_TEMP     0xFA

#define BME280_CHIP_ID      0x60
#define STATUS_MEASURING    0x08

/* ctrl_meas: temperature oversampling x1, pressure skipped, forced mode */
#define OSRS_T_X1           (1 << 5)
#define OSRS_P_SKIP         (0 << 2)
#define MODE_FORCED         0x01

static int fd;

/* Read len bytes starting at register reg. */
static int read_regs(uint8_t reg, uint8_t *buf, size_t len)
{
	if (write(fd, &reg, 1) != 1)
		return -1;
	if (read(fd, buf, len) != (ssize_t)len)
		return -1;
	return 0;
}

static int write_reg(uint8_t reg, uint8_t val)
{
	uint8_t buf[2] = { reg, val };

	return write(fd, buf, 2) == 2 ? 0 : -1;
}

/*
 * Compensation formula from the datasheet, section 4.2.3.
 * Returns temperature in units of 0.01 degC, e.g. 5123 = 51.23 degC.
 */
static int32_t compensate_temp(int32_t adc_T, uint16_t dig_T1,
			       int16_t dig_T2, int16_t dig_T3)
{
	int32_t var1, var2, t_fine;

	var1 = ((((adc_T >> 3) - ((int32_t)dig_T1 << 1))) *
		((int32_t)dig_T2)) >> 11;
	var2 = (((((adc_T >> 4) - ((int32_t)dig_T1)) *
		  ((adc_T >> 4) - ((int32_t)dig_T1))) >> 12) *
		((int32_t)dig_T3)) >> 14;
	t_fine = var1 + var2;
	return (t_fine * 5 + 128) >> 8;
}

static void die(const char *what)
{
	fprintf(stderr, "%s: %s\n", what, strerror(errno));
	if (fd >= 0)
		close(fd);
	exit(1);
}

int main(int argc, char *argv[])
{
	const char *dev = (argc > 1) ? argv[1] : "/dev/i2c-1";
	int addr = (argc > 2) ? (int)strtol(argv[2], NULL, 0) : 0x76;
	uint8_t id, calib[6], raw[3], status;
	uint16_t dig_T1;
	int16_t dig_T2, dig_T3;
	int32_t adc_T, temp;
	int tries;

	fd = open(dev, O_RDWR);
	if (fd < 0)
		die(dev);
	if (ioctl(fd, I2C_SLAVE, addr) < 0)
		die("ioctl I2C_SLAVE");

	/* 1. Make sure we are talking to a BME280. */
	if (read_regs(BME280_REG_ID, &id, 1) < 0)
		die("read id");
	if (id != BME280_CHIP_ID) {
		fprintf(stderr, "unexpected chip id 0x%02X (BME280 is 0x60)\n", id);
		close(fd);
		return 1;
	}

	/* 2. Read the temperature calibration words (LSB first). */
	if (read_regs(BME280_REG_CALIB_T, calib, sizeof(calib)) < 0)
		die("read calibration");
	dig_T1 = (uint16_t)(calib[1] << 8 | calib[0]);
	dig_T2 = (int16_t)(calib[3] << 8 | calib[2]);
	dig_T3 = (int16_t)(calib[5] << 8 | calib[4]);

	/* 3. Start one measurement in forced mode. */
	if (write_reg(BME280_REG_CTRL, OSRS_T_X1 | OSRS_P_SKIP | MODE_FORCED) < 0)
		die("write ctrl_meas");

	/* 4. Wait until the "measuring" bit clears (x1 takes about 2-3 ms). */
	for (tries = 0; tries < 100; tries++) {
		usleep(2000);
		if (read_regs(BME280_REG_STATUS, &status, 1) < 0)
			die("read status");
		if (!(status & STATUS_MEASURING))
			break;
	}
	if (tries == 100) {
		fprintf(stderr, "timeout waiting for measurement\n");
		close(fd);
		return 1;
	}

	/* 5. Read the raw 20-bit temperature: msb, lsb, xlsb[7:4]. */
	if (read_regs(BME280_REG_TEMP, raw, sizeof(raw)) < 0)
		die("read temperature");
	adc_T = ((int32_t)raw[0] << 12) | ((int32_t)raw[1] << 4) | (raw[2] >> 4);

	/* 6. Convert to degrees Celsius. */
	temp = compensate_temp(adc_T, dig_T1, dig_T2, dig_T3);

	printf("dig_T1=%u dig_T2=%d dig_T3=%d adc_T=%d\n",
	       dig_T1, dig_T2, dig_T3, adc_T);
	printf("Temperature: %s%d.%02d C\n", temp < 0 ? "-" : "",
	       abs(temp) / 100, abs(temp) % 100);

	close(fd);
	return 0;
}
