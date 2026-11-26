/* SPDX-License-Identifier: GPL-2.0 */
/*
 * hello_kmod_ioctl.h - ioctl interface shared by the hello_kmod driver
 * and the user-space test programs.
 */
#ifndef HELLO_KMOD_IOCTL_H
#define HELLO_KMOD_IOCTL_H

#include <linux/ioctl.h>
#include <linux/types.h>

/* Driver statistics, returned by HELLO_STATSGET. */
struct hello_kmod_stats {
	__u64 opens;		/* successful open() calls	*/
	__u64 releases;		/* release() calls (last close)	*/
	__u64 bytes_written;	/* bytes accepted by write()	*/
	__u64 bytes_read;	/* bytes returned by read()	*/
	__u32 buffered;		/* bytes currently in the ring	*/
	__u32 buf_size;		/* ring buffer capacity		*/
};

/* 'Y' is not registered in Documentation/userspace-api/ioctl/ioctl-number.rst */
#define HELLO_IOC_TYPE	'Y'

#define HELLO_STATSGET	_IOR(HELLO_IOC_TYPE, 1, struct hello_kmod_stats)
#define HELLO_STATSCLR	_IO(HELLO_IOC_TYPE, 2)

#endif /* HELLO_KMOD_IOCTL_H */
