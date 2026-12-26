/* Fuzz everything that decodes what the kernel hands back: the RTDRV
 * struct decoders (rtdrv.c) through their users (`odi show`, `odi probe`,
 * show.c), /proc/mtd, the host-facing EEPROM (/proc/lan_sds/dump_eeprom,
 * sfp_eeprom_parse(), also on the whole input) and the U-Boot environment
 * partitions behind the bank lines (show.c env_load(), fw.c
 * fw_banks()). The input is the kernel's side of the conversation,
 * consumed in call order: per RTDRV get one byte choosing the result
 * (0 ok, 1 -errno, 2 RT_ERR) and on success the struct's bytes; per
 * file read a 16-bit length and the bytes. The whole input is also the
 * GPON driver's SD and SF messages (alarms()). */
#include "fuzz.h"

#include <errno.h>

#include "../src/board_2iy3.h"
#include "../src/cfg.h"
#include "../src/events.h"
#include "../src/fw.h"
#include "../src/hw.h"
#include "../src/show.h"

static struct fuzz_stream in;

static int get(void *ctx, int opt, void *buf, unsigned len)
{
	(void)ctx;
	(void)opt;
	switch (fuzz_u8(&in) % 3) {
	case 1: return -EIO;
	case 2: return 0x1003;
	default: break;
	}
	fuzz_take(&in, buf, len);
	return 0;
}

static long read_file(void *ctx, const char *path, char *buf, unsigned long cap)
{
	unsigned long n;

	(void)ctx;
	(void)path;
	n = (unsigned long)fuzz_u8(&in) << 8;
	n |= fuzz_u8(&in);
	if (n == 0xffff)
		return -ENOENT;
	if (n > cap)
		n = cap;
	return (long)fuzz_take(&in, buf, n);
}

static int find_pid(void *ctx, const char *comm)
{
	(void)ctx;
	(void)comm;
	return fuzz_u8(&in) & 1 ? 1234 : 0;
}

/* Per step: a byte for the message's length (0..11), its bytes, and one
 * for the seconds to the next pass (0: the same). An alarm's events are
 * raised (again only as a repeat), then cleared; each raise is counted. */
static void alarms(const uint8_t *data, size_t size)
{
	const struct ev_cfg c = { 300, 0, 0 };
	struct ev_det d;
	struct odi_stat s;
	struct ev ev[EV_MAX];
	long long now = 1000;
	int up[8] = { 0 }, k, n;

	memset(&s, 0, sizeof(s));
	s.pon = 5;
	s.omci_pid = -1;
	ev_init(&d, now);
	while (size > 1) {
		size_t len = data[0] % 12, dt;

		data++;
		size--;
		len = len < size ? len : size;
		ev_alarm(&s, data, len);
		data += len;
		size -= len;
		dt = size ? data[0] : 1;
		if (size) {
			data++;
			size--;
		}
		if (!dt)
			continue;
		now += (long long)dt;
		s.alarms = s.alarm_last;
		n = ev_detect(&d, &s, &c, now, ev, EV_MAX);
		FUZZ_ASSERT(n <= 5); /* coldStart, two types' two events */
		for (k = 0; k < n; k++) {
			if (ev[k].trap == TRAP_COLDSTART)
				continue;
			FUZZ_ASSERT(ev[k].arg == 4 || ev[k].arg == 5);
			FUZZ_ASSERT(ev[k].count >= 1 && ev[k].count <= s.alarm_n[ev[k].arg]);
			if (ev[k].trap == TRAP_ALARM_RAISED)
				FUZZ_ASSERT(up[ev[k].arg] == (ev[k].repeat > 0));
			else
				FUZZ_ASSERT(ev[k].trap == TRAP_ALARM_CLEARED && up[ev[k].arg] &&
					    ev[k].after >= 0);
			up[ev[k].arg] = ev[k].trap == TRAP_ALARM_RAISED;
		}
	}
}

/* The signature is libFuzzer's. */
int LLVMFuzzerInitialize(int *argc, char ***argv) /* NOLINT(readability-non-const-parameter) */
{
	const char *dir = fuzz_tmpdir("rtdrv");

	(void)argc;
	(void)argv;
	/* show_status() reads the confirm state from the run directory: an
	 * empty one of our own. */
	setenv("ODI_RUN_DIR", dir, 1);
	setenv("ODI_CONFIG_DIR", dir, 1);
	return 0;
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	struct hw_ro h;
	struct banks b;
	FILE *out = fuzz_devnull();
	char err[160];

	alarms(data, size);
	{
		uint8_t mem[SFP_EEPROM_MAX];
		size_t got = sfp_eeprom_parse((const char *)data, size, mem, sizeof(mem));

		FUZZ_ASSERT(got <= sizeof(mem));
	}
	in.p = data;
	in.n = size;
	memset(&h, 0, sizeof(h));
	h.rt.get = get;
	h.read_file = read_file;
	h.find_pid = find_pid;
	probe_run(&h, 1, out);
	show_status(&h, cfg_defaults(), out);
	show_identity(&h, cfg_defaults(), out);
	show_optics(&h, out);
	show_counters(&h, 3, 1, out);
	show_omci(&h, cfg_defaults(), out);
	if (fw_banks(&h, &b, err, sizeof(err)) == 0) {
		FUZZ_ASSERT(b.running == 0 || b.running == 1);
	}
	fw_status(&h, out);
	return 0;
}
