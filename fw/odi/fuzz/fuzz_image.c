/* Fuzz the reader of what a firmware bank holds (image.c, fw_image_text in
 * fw.c) with the input as the bank's rootfs partition: anything can be on
 * one. Property: it never reads outside the partition, and what it says is
 * one short printable line. Seeds: tests/mkbank.py. */
#include "fuzz.h"

#include "../src/fw.h"

static const uint8_t *part;
static size_t part_n;

static long part_read(void *ctx, int num, unsigned long off, void *buf, unsigned long len)
{
	(void)ctx;
	FUZZ_ASSERT(num == 5);
	FUZZ_ASSERT(off <= part_n && len <= part_n - off);
	memcpy(buf, part + off, len);
	return (long)len;
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	struct hw_ro h;
	char t[FW_TEXT];
	size_t k, n;

	if (!size)
		return 0;
	memset(&h, 0, sizeof(h));
	h.mtd_read = part_read;
	part = data;
	part_n = size;
	memset(t, 'x', sizeof(t));
	fw_image_text(&h, 5, size, t, sizeof(t));
	n = strnlen(t, sizeof(t));
	FUZZ_ASSERT(n > 0 && n < sizeof(t));
	for (k = 0; k < n; k++)
		FUZZ_ASSERT(t[k] >= ' ' && t[k] <= '~');
	FUZZ_ASSERT(!strncmp(t, "yMod", 4) || !strncmp(t, "stock", 5) ||
		    !strncmp(t, "unknown", 7) || !strcmp(t, "no valid image"));
	return 0;
}
