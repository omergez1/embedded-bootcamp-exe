# chardev 4: Open/Release, Read/Write (4 KB ring buffer), ioctl

Builds on [chardev-3-device-files](../chardev-3-device-files). Three exercises combined in one step:

> **Open / Release** (part 2, p.134): open should set the private data and update statistics;
> close should update statistics. Implement a test program that accesses the device.
>
> **Read / Write** (p.139): create a memory buffer embedded within the private data structure;
> write test programs that write to and read from the device.
> Implemented as a **4 KB cyclic (ring) buffer** with a head and a tail.
>
> **ioctl**: a command to retrieve the driver's statistics, and a command to clear them.

## Files

| File | Description |
|---|---|
| `hello_kmod.c` | The driver |
| `hello_kmod_ioctl.h` | ioctl commands and `struct hello_kmod_stats`, shared by the driver and the test programs |
| `hello_kmod_write.c` | Writes a string to `/dev/hello_kmod` (optionally N times) |
| `hello_kmod_read.c` | Reads `/dev/hello_kmod` until EOF (optionally at most N bytes) |
| `hello_kmod_stats.c` | Prints the statistics (`HELLO_STATSGET`); `clear` resets them first (`HELLO_STATSCLR`) |
| `Makefile` | Builds the module and the three test programs |

## Design

### Private data and open/release
```c
struct hello_kmod_priv {
	struct cdev cdev;                 /* embedded */
	char buf[4096];                   /* ring buffer */
	size_t head, tail, count;
	u64 opens, releases, bytes_written, bytes_read;
	struct mutex lock;
};
```
- `open()` finds the structure from the inode's cdev with
  `container_of(ino->i_cdev, struct hello_kmod_priv, cdev)` and stores it in
  `filp->private_data`, then counts the open. `release()` counts the release.
- `read`, `write` and `ioctl` get the structure from `filp->private_data`.
- A mutex protects the buffer and the statistics, since several processes can use the
  device at the same time.

### Ring buffer
- `write()` adds bytes at `head`; `read()` consumes bytes from `tail`. Both indices wrap
  around at 4096.
- When everything has been read, `head == tail` and `read()` returns 0 (EOF), so `cat`
  stops.
- `head == tail` is also true when the buffer is completely full, so a `count` of stored
  bytes tells the two cases apart and lets all 4096 bytes be used.
- A read or write that crosses the end of the array is copied in two chunks: up to the
  end, then from index 0.
- **Full buffer:** `write()` stores only what fits and returns that count; when nothing
  fits it returns `-ENOSPC`. Unread data is never overwritten.
- Reading removes data, so the device is a stream: `open()` calls `stream_open()`, and the
  file offset is not used for positioning.

### ioctl
Defined in `hello_kmod_ioctl.h`:
```c
#define HELLO_IOC_TYPE  'Y'
#define HELLO_STATSGET  _IOR(HELLO_IOC_TYPE, 1, struct hello_kmod_stats)
#define HELLO_STATSCLR  _IO(HELLO_IOC_TYPE, 2)
```
- `'Y'` is not registered in the kernel's `ioctl-number.rst`.
- Implemented as `unlocked_ioctl` with a `switch`. Statistics are copied to user space with
  `copy_to_user()`.
- Unknown commands return `-ENOTTY`, the kernel's convention for "not an ioctl this
  device supports" (the slides use `-EINVAL`).

## Build

```bash
make BR_OUTPUT=/path/to/buildroot/output    # module + test programs, cross-compiled
```

## Test (on the Pi)

```
# insmod hello_kmod.ko
hello_kmod: hello world, major=240 minor=0, 4096 byte ring buffer

# echo hello > /dev/hello_kmod
# cat /dev/hello_kmod
hello
# cat /dev/hello_kmod                       (empty: head == tail)

# ./hello_kmod_write "ring buffer test"
wrote 16 bytes in total
# ./hello_kmod_read
ring buffer test
read 16 bytes
```

**Wrap-around:** write 3000 bytes and read them (head = tail = 3000), then write 2000
bytes, which cross index 4096. Reading returns the same 2000 bytes.
```
# ./hello_kmod_write 0123456789 300 ; ./hello_kmod_read 3000 > /dev/null
# ./hello_kmod_write ABCDEFGHIJ 200
wrote 2000 bytes in total
# ./hello_kmod_read
ABCDEFGHIJABCDEFGHIJ...                     (200 x ABCDEFGHIJ)
read 2000 bytes
```

**Full buffer:**
```
# ./hello_kmod_write 0123456789 500
write #410: partial, 6 of 10 bytes (buffer full)
wrote 4096 bytes in total
# ./hello_kmod_write x
write #1: No space left on device
```

**Statistics:**
```
# ./hello_kmod_stats
opens:         17
releases:      16
bytes written: 9218
bytes read:    9218
buffered:      0 / 4096 bytes
# ./hello_kmod_stats clear
statistics cleared
opens:         0
...
```
`opens` is one more than `releases` because `hello_kmod_stats` itself has the device open
while it reads the statistics.
