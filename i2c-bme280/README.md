# BME280 temperature sensor over I2C (Raspberry Pi 5)

Read a Bosch BME280 sensor from user space through the Linux `i2c-dev` interface
(`/dev/i2c-1`) on a Raspberry Pi 5 running a Buildroot image.

## Task

**Prepare Buildroot for I2C**
- Enable the I2C bus in the device tree by adding `dtparam=i2c_arm=on` to the boot
  loader configuration (`board/raspberrypi5/config_5.txt`, installed as `config.txt`).
- Load the I2C drivers at boot by listing them in `/etc/modules-load.d/i2c.conf`
  in the rootfs overlay:
  ```
  i2c_designware_platform
  i2c_designware_core
  i2c_dev
  ```

**Class exercise** (`bme280_id.c`)
- Wire the BME280 to the GPIO header: VCC to pin 1 (3.3V), SDA to pin 3 (GPIO2),
  SCL to pin 5 (GPIO3), GND to pin 9.
- Find the device address with `i2cdetect -y 1`.
- Read the ID register (`0xD0`) and print its value.

**Home exercise** (`bme280_temp.c`)
- Using the BME280 datasheet, map the registers involved and read the temperature.

## Design

Both programs open `/dev/i2c-1`, select the sensor with `ioctl(I2C_SLAVE)`, and read a
register by writing its address and then reading bytes back.

Registers used by `bme280_temp`:

| Register | Name | Use |
|---|---|---|
| `0xD0` | `id` | Chip ID, must be `0x60` |
| `0x88`–`0x8D` | `calib` | `dig_T1` (unsigned 16 bit), `dig_T2`, `dig_T3` (signed 16 bit), LSB first |
| `0xF4` | `ctrl_meas` | `osrs_t[7:5]`, `osrs_p[4:2]`, `mode[1:0]` |
| `0xF3` | `status` | Bit 3 `measuring` is 1 while a conversion runs |
| `0xFA`–`0xFC` | `temp` | Raw 20-bit value: `msb[19:12]`, `lsb[11:4]`, `xlsb[7:4]` |

Steps:
1. Check the chip ID.
2. Read the three temperature calibration words.
3. Write `ctrl_meas = 0x21`: temperature oversampling x1, pressure skipped, forced mode
   (one measurement, then the sensor goes back to sleep).
4. Poll `status` until the `measuring` bit clears.
5. Read the raw 20-bit temperature.
6. Convert it with the 32-bit integer compensation formula from datasheet section 4.2.3,
   which gives the temperature in units of 0.01 °C.

## Build

Cross-compiled with the Bootlin aarch64 glibc toolchain that the Buildroot image uses:

```bash
make                                   # toolchain in ~/toolchains/aarch64--glibc--stable-2025.08-1
make BR_HOST=/path/to/toolchain        # or point at another toolchain / buildroot output/host
make clean
```

## Test

```bash
scp bme280_id bme280_temp root@<pi-ip>:/root/
ssh root@<pi-ip>
./bme280_id                  # defaults: /dev/i2c-1, address 0x76
./bme280_temp
./bme280_temp /dev/i2c-1 0x77    # if i2cdetect shows the sensor at 0x77
```

Results on the Pi:

```
# i2cdetect -y 1
...
70: -- -- -- -- -- -- 76 --

# ./bme280_id
BME280 at /dev/i2c-1 address 0x76: ID register (0xD0) = 0x60 (BME280)

# ./bme280_temp
dig_T1=28408 dig_T2=26410 dig_T3=50 adc_T=511936
Temperature: 18.08 C
```

Holding a finger on the sensor raised the reading to 19.55 °C, so the value tracks
real temperature changes.
