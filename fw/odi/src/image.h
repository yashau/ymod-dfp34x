/* What a firmware bank holds, read from its rootfs MTD in user space.
 *
 * A bank may hold anything: a half-written or corrupt image must not
 * reach the kernel's squashfs, so nothing is mounted. This is a reader
 * for just enough of squashfs 4.0 with LZMA (stock's and odi's format) to
 * find /etc/odi/manifest, or else /etc/version. Every position and size is
 * checked against the partition, every loop is bounded, and a compressed
 * block counts only if it ends exactly where it says. The image has no
 * checksum over the whole of it: damage in files not read here goes
 * unseen. */
#ifndef ODI_IMAGE_H
#define ODI_IMAGE_H

#include <stddef.h>

#include "hw.h"

enum img {
	IMG_ODI,     /* /etc/odi is there: buf has its manifest, "" if none */
	IMG_STOCK,   /* it is not: buf has /etc/version */
	IMG_OTHER,   /* a filesystem with neither */
	IMG_BAD,     /* no image, or a broken one */
	IMG_FORMAT,  /* squashfs, but not one this reads */
	IMG_UNREAD   /* the MTD cannot be read, or no memory */
};

/* The image on mtd<num> (size bytes): the file's text, NUL-terminated, in
 * buf. The MTD is open only during each read, so an install can write it
 * meanwhile: what is read then is IMG_BAD. Takes 45 KB and one unpacked
 * squashfs block (128 KB in odi's images, up to 1 MB) until it returns. */
enum img img_read(const struct hw_ro *h, int num, unsigned long size, char *buf, size_t cap);

#endif
