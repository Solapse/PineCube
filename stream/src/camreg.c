// SPDX-License-Identifier: GPL-2.0
/*
 * camreg: read or change a register of the PineCube's OV5640 camera while the
 * kernel driver uses it. For experiments: the driver doesn't know about the
 * change, and sets its own values when the camera starts again.
 *
 *   camreg register [value]
 */
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/ioctl.h>
#include <linux/i2c.h>
#include <linux/i2c-dev.h>

#define BUS "/dev/i2c-1"
#define CAMERA 0x3c

int main(int argc, char **argv)
{
	uint8_t out[3], in = 0;
	struct i2c_msg msg[2] = {
		{ .addr = CAMERA, .len = 2, .buf = out },
		{ .addr = CAMERA, .len = 1, .buf = &in, .flags = I2C_M_RD } };
	struct i2c_rdwr_ioctl_data data = { .msgs = msg, .nmsgs = 2 };
	unsigned long reg;
	int fd;

	if (argc != 2 && argc != 3) {
		fprintf(stderr, "usage: %s register [value]\n", argv[0]);
		return 2;
	}
	reg = strtoul(argv[1], NULL, 0);
	out[0] = reg >> 8;
	out[1] = reg;
	fd = open(BUS, O_RDWR);
	if (fd < 0) {
		perror(BUS);
		return 1;
	}
	if (argc == 3) {
		out[2] = strtoul(argv[2], NULL, 0);
		msg[0].len = 3;
		data.nmsgs = 1;
		if (ioctl(fd, I2C_RDWR, &data) < 0) {
			perror("write");
			return 1;
		}
		msg[0].len = 2;
		data.nmsgs = 2;
	}
	if (ioctl(fd, I2C_RDWR, &data) < 0) {
		perror("read");
		return 1;
	}
	printf("0x%04lx = 0x%02x\n", reg, in);
	return 0;
}
