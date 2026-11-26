// SPDX-License-Identifier: GPL-2.0
/*
 * hello_kmod - a trivial kernel module, evolving into a character device driver.
 *
 * Device Numbers: allocate a device number dynamically on load and release it
 * on unload. The name and major number appear in /proc/devices.
 *
 * Driver Registration: register a cdev for that device number, so the kernel
 * routes file operations on it to this driver.
 *
 * Device Files: create a device class and a device, so /sys/class/hello_kmod
 * and /dev/hello_kmod appear on load and disappear on unload.
 *
 * Open/Release, Read/Write, ioctl:
 * - The cdev is embedded in a private data structure; open() finds it with
 *   container_of() and stores it in filp->private_data.
 * - The private data holds a 4 KB ring buffer: write() adds bytes at head,
 *   read() consumes bytes from tail. When everything has been read,
 *   head == tail (count == 0) and read() returns 0 (EOF). When the ring is
 *   full, write() stores only what fits, or fails with -ENOSPC.
 * - Statistics (opens, releases, bytes written/read) are kept in the private
 *   data and can be retrieved (HELLO_STATSGET) or cleared (HELLO_STATSCLR)
 *   with ioctl.
 */
#include <linux/module.h>
#include <linux/fs.h>
#include <linux/cdev.h>
#include <linux/device.h>
#include <linux/mutex.h>
#include <linux/uaccess.h>
#include <linux/minmax.h>

#include "hello_kmod_ioctl.h"

#define HELLO_KMOD_NAME		"hello_kmod"
#define HELLO_KMOD_COUNT	1
#define HELLO_KMOD_BUF_SIZE	4096

struct hello_kmod_priv {
	struct cdev cdev;		/* embedded: open() uses container_of */

	/* ring buffer */
	char buf[HELLO_KMOD_BUF_SIZE];
	size_t head;			/* next index to write	*/
	size_t tail;			/* next index to read	*/
	size_t count;			/* bytes stored, 0..BUF_SIZE */

	/* statistics */
	u64 opens;
	u64 releases;
	u64 bytes_written;
	u64 bytes_read;

	struct mutex lock;		/* protects everything above but cdev */
};

static dev_t hello_kmod_devno;
static struct class *hello_kmod_class;
static struct hello_kmod_priv hello_kmod_priv;

static int hello_kmod_open(struct inode *ino, struct file *filp)
{
	struct hello_kmod_priv *priv;

	priv = container_of(ino->i_cdev, struct hello_kmod_priv, cdev);
	filp->private_data = priv;

	/* A FIFO: positions come from head/tail, not from the file offset. */
	stream_open(ino, filp);

	mutex_lock(&priv->lock);
	priv->opens++;
	mutex_unlock(&priv->lock);

	pr_info("hello_kmod: open (%s%s)\n",
		(filp->f_mode & FMODE_READ) ? "r" : "",
		(filp->f_mode & FMODE_WRITE) ? "w" : "");
	return 0;
}

static int hello_kmod_release(struct inode *ino, struct file *filp)
{
	struct hello_kmod_priv *priv = filp->private_data;

	mutex_lock(&priv->lock);
	priv->releases++;
	mutex_unlock(&priv->lock);

	pr_info("hello_kmod: release\n");
	return 0;
}

static ssize_t hello_kmod_read(struct file *filp, char __user *ubuf,
			       size_t len, loff_t *offp)
{
	struct hello_kmod_priv *priv = filp->private_data;
	size_t n, first;
	ssize_t ret;

	if (mutex_lock_interruptible(&priv->lock))
		return -ERESTARTSYS;

	/* head == tail and nothing stored: everything was read */
	if (priv->count == 0) {
		ret = 0;
		goto out;
	}

	n = min(len, priv->count);
	/* first chunk: from tail up to the end of the array, then wrap to 0 */
	first = min(n, HELLO_KMOD_BUF_SIZE - priv->tail);

	if (copy_to_user(ubuf, priv->buf + priv->tail, first) ||
	    copy_to_user(ubuf + first, priv->buf, n - first)) {
		ret = -EFAULT;
		goto out;
	}

	priv->tail = (priv->tail + n) % HELLO_KMOD_BUF_SIZE;
	priv->count -= n;
	priv->bytes_read += n;
	ret = n;
out:
	mutex_unlock(&priv->lock);
	return ret;
}

static ssize_t hello_kmod_write(struct file *filp, const char __user *ubuf,
				size_t len, loff_t *offp)
{
	struct hello_kmod_priv *priv = filp->private_data;
	size_t n, first;
	ssize_t ret;

	if (len == 0)
		return 0;

	if (mutex_lock_interruptible(&priv->lock))
		return -ERESTARTSYS;

	/* full: unread data is never overwritten */
	if (priv->count == HELLO_KMOD_BUF_SIZE) {
		ret = -ENOSPC;
		goto out;
	}

	/* store only what fits (partial write) */
	n = min(len, HELLO_KMOD_BUF_SIZE - priv->count);
	/* first chunk: from head up to the end of the array, then wrap to 0 */
	first = min(n, HELLO_KMOD_BUF_SIZE - priv->head);

	if (copy_from_user(priv->buf + priv->head, ubuf, first) ||
	    copy_from_user(priv->buf, ubuf + first, n - first)) {
		ret = -EFAULT;
		goto out;
	}

	priv->head = (priv->head + n) % HELLO_KMOD_BUF_SIZE;
	priv->count += n;
	priv->bytes_written += n;
	ret = n;
out:
	mutex_unlock(&priv->lock);
	return ret;
}

static long hello_kmod_ioctl(struct file *filp, unsigned int cmd,
			     unsigned long arg)
{
	struct hello_kmod_priv *priv = filp->private_data;
	struct hello_kmod_stats stats = { 0 };

	switch (cmd) {
	case HELLO_STATSGET:
		mutex_lock(&priv->lock);
		stats.opens = priv->opens;
		stats.releases = priv->releases;
		stats.bytes_written = priv->bytes_written;
		stats.bytes_read = priv->bytes_read;
		stats.buffered = priv->count;
		stats.buf_size = HELLO_KMOD_BUF_SIZE;
		mutex_unlock(&priv->lock);

		if (copy_to_user((void __user *)arg, &stats, sizeof(stats)))
			return -EFAULT;
		return 0;

	case HELLO_STATSCLR:
		mutex_lock(&priv->lock);
		priv->opens = 0;
		priv->releases = 0;
		priv->bytes_written = 0;
		priv->bytes_read = 0;
		mutex_unlock(&priv->lock);
		return 0;

	default:
		/* unknown command; -ENOTTY is the kernel convention for this */
		return -ENOTTY;
	}
}

static const struct file_operations hello_kmod_fops = {
	.owner		= THIS_MODULE,
	.open		= hello_kmod_open,
	.release	= hello_kmod_release,
	.read		= hello_kmod_read,
	.write		= hello_kmod_write,
	.unlocked_ioctl	= hello_kmod_ioctl,
};

static int __init hello_kmod_init(void)
{
	struct device *dev;
	int ret;

	mutex_init(&hello_kmod_priv.lock);

	ret = alloc_chrdev_region(&hello_kmod_devno, 0, HELLO_KMOD_COUNT,
				  HELLO_KMOD_NAME);
	if (ret < 0) {
		pr_err("hello_kmod: alloc_chrdev_region failed: %d\n", ret);
		return ret;
	}

	cdev_init(&hello_kmod_priv.cdev, &hello_kmod_fops);
	ret = cdev_add(&hello_kmod_priv.cdev, hello_kmod_devno, HELLO_KMOD_COUNT);
	if (ret < 0) {
		pr_err("hello_kmod: cdev_add failed: %d\n", ret);
		goto err_unregister;
	}

	/* Kernel >= 6.4: class_create() takes only the name (no THIS_MODULE). */
	hello_kmod_class = class_create(HELLO_KMOD_NAME);
	if (IS_ERR(hello_kmod_class)) {
		ret = PTR_ERR(hello_kmod_class);
		pr_err("hello_kmod: class_create failed: %d\n", ret);
		goto err_cdev_del;
	}

	dev = device_create(hello_kmod_class, NULL, hello_kmod_devno, NULL,
			    HELLO_KMOD_NAME);
	if (IS_ERR(dev)) {
		ret = PTR_ERR(dev);
		pr_err("hello_kmod: device_create failed: %d\n", ret);
		goto err_class_destroy;
	}

	pr_info("hello_kmod: hello world, major=%d minor=%d, %d byte ring buffer\n",
		MAJOR(hello_kmod_devno), MINOR(hello_kmod_devno),
		HELLO_KMOD_BUF_SIZE);
	return 0;

err_class_destroy:
	class_destroy(hello_kmod_class);
err_cdev_del:
	cdev_del(&hello_kmod_priv.cdev);
err_unregister:
	unregister_chrdev_region(hello_kmod_devno, HELLO_KMOD_COUNT);
	return ret;
}

static void __exit hello_kmod_exit(void)
{
	device_destroy(hello_kmod_class, hello_kmod_devno);
	class_destroy(hello_kmod_class);
	cdev_del(&hello_kmod_priv.cdev);
	unregister_chrdev_region(hello_kmod_devno, HELLO_KMOD_COUNT);
	pr_info("hello_kmod: bye bye world, released major=%d\n",
		MAJOR(hello_kmod_devno));
}

module_init(hello_kmod_init);
module_exit(hello_kmod_exit);

MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Trivial hello world kernel module");
MODULE_AUTHOR("Omer Gez");
