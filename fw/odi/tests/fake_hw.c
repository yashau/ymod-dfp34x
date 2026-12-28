/* Host fake of struct hw: serves RTDRV gets from fixed values, records
 * every set/write/restart/reboot. Used by the unit tests and linked
 * into odi-host for the CLI tests (ODI_FAKE_LOG names a log file). */
#include "fake_hw.h"

#include "fake_dp.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "../src/board.h"
#include "../src/clock.h"
#include "../src/guard.h"
#include "../src/omci.h"
#include "../src/ubootenv.h"
#include "../src/tool.h"
#include "../src/util.h"

struct fake fake;

const struct rtcall *fake_call(int k)
{
	return k < RT_NCALLS ? &rt_calls[k] : fake_dp_call(k);
}

void fake_log(const char *fmt, ...)
{
	const char *path = getenv("ODI_FAKE_LOG");
	char line[sizeof(fake.log[0])];
	va_list ap;
	FILE *f;

	va_start(ap, fmt);
	vsnprintf(line, sizeof(line), fmt, ap);
	va_end(ap);
	fake.nwrites++;
	if (fake.nlog < FAKE_MAXLOG)
		memcpy(fake.log[fake.nlog++], line, sizeof(line));
	if (path && (f = fopen(path, "a"))) {
		fprintf(f, "%s\n", line);
		fclose(f);
	}
}

static long root_file(const char *path, char *buf, unsigned long cap);

/* boa's 0x021808 = 0x70e0 write has been made (this process) */
static int fiber_reg;

/* The host behind the SerDes, for the search (sds.h): it links in the
 * LAN_SDS_MODE $FAKE_HOST_MODE, where its frames come in ($FAKE_QUIET:
 * none), and only locks the SerDes in $FAKE_HOST_LOCK. sds_mode is the
 * one written last (none by this process: $FAKE_SDS_MODE); 4..7 leave the MAC forced
 * and 4..6 the 2.5G line rate, as the 2IY3 kernel does, until odi or a
 * mode 7 clears them.
 *
 * mac_force and mac_link are port 0's register 0x1b4 (what is forced, bit
 * 4 the link) and its forced link, register 0x180's bit 4, as the 2IY3
 * kernel's calls change them: rtk_port_adminEnable_set 0 clears the link
 * and forces it, 1 stops forcing the link alone, so a MAC the mode had
 * forced is left without a link; rtk_port_macForceAbility_set and
 * ..State_set write each. fake.port_down is what
 * rtk_port_adminEnable_get makes of the two: the link forced down. */
#define MAC_FORCE_LINK 0x10u
static int sds_mode, mac_link, sds_rate, port_reads;
static uint32_t mac_force;

static void mac_admin(void)
{
	fake.port_down = mac_force & MAC_FORCE_LINK && !mac_link;
}

static void sds_mode_left(int mode)
{
	sds_mode = mode;
	if (mode >= 4) {
		mac_force = 0xfff;
		mac_link = 1;
		sds_rate = mode <= 6;
	}
	mac_admin();
}

static int host_in(const char *name)
{
	const char *q = getenv(name), *m = getenv("FAKE_SDS_MODE");
	int now = sds_mode ? sds_mode : m ? (int)str_num(m, 0, 9) : 0;

	return q && now && str_num(q, 0, 9) == now;
}

static int host_port(void)
{
	if (fake.port_down)
		return 0;
	if (mac_force)
		return mac_force & MAC_FORCE_LINK ? mac_link : 0;
	return host_in("FAKE_HOST_MODE") && !sds_rate;
}

/* The n-th read (0 first) of a sequence in $name: 'd' is down, anything
 * else up; past the end the last one repeats; unset is up. */
static int seq_up(const char *name, unsigned n)
{
	const char *q = getenv(name);
	size_t l = q ? strlen(q) : 0;

	if (!l)
		return 1;
	return q[n < l ? n : l - 1] != 'd';
}

/* The GPON MAC (odi show pon, odi show counters gpon). Counters clear on
 * read, as the chip's: the second read of one is 0. Each read is logged.
 * Two flows a direction: 1 Ethernet and 127 OMCI, downstream 2 multicast
 * instead. The OMCI module's insmod leaves the driver's us-omci words as the
 * memory was (raw_omci's file) until they are read. $FAKE_GPON_FAIL=<opt>:
 * that get fails; $FAKE_GPON_IDLE: before ranging, with no flow. */
static int raw_omci(char *p, size_t cap)
{
	const char *d = getenv("ODI_RUN_DIR");

	return snprintf(p, cap, "%s/fake-omci-raw", d ? d : ".") > 0 && d;
}

static int fk_gpon(int call, uint8_t *b)
{
	static const uint32_t words[12] = { 0x00110012, 0x00000013, 0x00000014, 0x00000015,
					    0x00000016, 0x00170018, 0x00000019, 0,
					    0,          0,          0,          0 };
	static unsigned char seen[3][RT_GPON_FLOWS][16];
	const char *fail = getenv("FAKE_GPON_FAIL");
	int idle = getenv("FAKE_GPON_IDLE") != NULL;
	uint32_t a = rt_be32(b), t = 0;
	unsigned i, cls;
	char raw[512];

	if (fail && str_num(fail, 0, 65535) == fake_call(call)->opt)
		return 0x1003;
	switch (call) {
	case RT_GPON_CTR_GET:
	case RT_GPON_TCONT_CTR_GET:
	case RT_GPON_FLOW_CTR_GET:
		cls = call == RT_GPON_CTR_GET ? 0 : call == RT_GPON_FLOW_CTR_GET ? 1 : 2;
		if (cls)
			t = rt_be32(b + 4);
		fake_log("get opt %d %u/%u", fake_call(call)->opt, a, t);
		if (a >= RT_GPON_FLOWS || t >= 16)
			return 12;
		if (seen[cls][a][t]++)
			break;
		if (cls == 2) {
			rt_put32(b + 8, 1);
			rt_put32(b + 12, 2 + a);
		} else if (cls == 1) {
			rt_put32(b + 8, 1000 * (t + 1) + a);
			rt_put32(b + 12, t == RT_FLOW_US_GEM ? 0 : 2000 * (t + 1) + a);
			if (t == RT_FLOW_US_GEM) {
				rt_put32(b + 16, 2);
				rt_put32(b + 20, 5);
			}
		} else {
			for (i = 0; i < 12; i++)
				rt_put32(b + 4 + (size_t)4 * i, words[i]);
			if (a == RT_GPON_US_OMCI && raw_omci(raw, sizeof(raw)) && !unlink(raw))
				for (i = 2; i < 5; i++)
					rt_put32(b + 4 + (size_t)4 * i, 0x5a5a5a5a);
		}
		break;
	case RT_GPON_USFLOW_GET:
	case RT_GPON_DSFLOW_GET:
		if (a >= RT_GPON_FLOWS)
			return 12;
		if (idle || (a != 1 && a != (call == RT_GPON_USFLOW_GET ? 127 : 2)))
			return 1;
		rt_put32(b + 4, 1000 + a);
		rt_put32(b + 8, a == 127 ? 0 : 1);
		rt_put32(b + 12, call == RT_GPON_USFLOW_GET ? (a == 1 ? 8 : 0) : a == 2);
		rt_put32(b + 16, call == RT_GPON_DSFLOW_GET && a == 1);
		break;
	case RT_GPON_RDI_GET: rt_put32(b, 0); break;
	case RT_GPON_DSFEC_GET: rt_put32(b, 1); break;
	case RT_GPON_USFEC_GET: rt_put32(b, 0); break;
	case RT_GPON_BER_GET: rt_put32(b, 1000); break;
	case RT_GPON_ROGUE_GET: { /* $FAKE_ROGUE="<too long> <mismatch>", or none */
		const char *q = getenv("FAKE_ROGUE"), *m = q ? strchr(q, ' ') : NULL;

		rt_put32(b, q ? (uint32_t)str_num(q, 0, 65535) : 0);
		rt_put32(b + 4, m ? (uint32_t)str_num(m + 1, 0, 65535) : 0);
		break;
	}
	case RT_PON_FLOWQ_GET: /* flow 127: past the table, as the driver says */
		if (rt_be32(b + 0x1c) == 127)
			return 1;
		rt_put32(b, 8);
		rt_put32(b + 4, getenv("FAKE_GPON_WFQ") ? 1 : 0);
		break;
	case RT_PON_QUEUE_GET:
		if (a != 8)
			return 0x1c;
		rt_put32(b + 8, 2);
		rt_put32(b + 12, 0x1ffff);
		rt_put32(b + 16, rt_be32(b + 4) ? 0 : 1);
		rt_put32(b + 20, 7);
		break;
	default: return -EINVAL;
	}
	return 0;
}

static int fk_get(void *ctx, int opt, void *vbuf, unsigned len)
{
	uint8_t *b = vbuf;
	const char *q;
	uint32_t a;
	int k, rc;

	(void)ctx;
	fake.ngets++;
	for (k = 0; k < fake_dp_ncalls; k++)
		if ((fake_call(k)->dir == 'g' || fake_call(k)->dir == 'r') && fake_call(k)->opt == opt)
			break;
	if (k == fake_dp_ncalls || fake_call(k)->len != len)
		return -EINVAL;
	if (fake_dp_get(k, b, &rc))
		return rc;
	if (k >= RT_GPON_CTR_GET && k <= RT_PON_FLOWQ_GET)
		return fk_gpon(k, b);
	switch (k) {
	case RT_PON_STATUS: { /* fake.pon, ODI_FAKE_ROOT/fake/pon_state, $FAKE_PON, or O5 */
		char st[8];
		long n = fake.pon ? 0 : root_file("/fake/pon_state", st, sizeof(st) - 1);

		st[n > 0 ? n : 0] = 0;
		st[strcspn(st, "\n")] = 0;
		rt_put32(b, fake.pon             ? (uint32_t)fake.pon
			    : n > 0              ? (uint32_t)str_num(st, 0, 255)
			    : getenv("FAKE_PON") ? (uint32_t)str_num(getenv("FAKE_PON"), 0, 255)
						 : 5);
		/* $FAKE_PON_AFTER=<n>: O1 for the first n reads, then O5 */
		if (getenv("FAKE_PON_AFTER"))
			rt_put32(b, ++fake.pon_reads <= str_num(getenv("FAKE_PON_AFTER"), 0, 1000000)
					? 1
					: 5);
		/* $FAKE_PON_OUT="<n> <m>": O1 for m reads after the first n */
		q = getenv("FAKE_PON_OUT");
		if (q) {
			const char *m = strchr(q, ' ');
			long long from = str_num(q, 0, 1000000);
			long long at = ++fake.pon_reads - from;

			rt_put32(b, at > 0 && at <= (m ? str_num(m, 0, 1000000) : 0) ? 1 : 5);
		}
		fake.pon_now = (int)rt_be32(b);
		break;
	}
	case RT_ALARM: /* SD raised; $FAKE_TX_ALARMS: 6 and 7 too, as after a deactivation */
		a = rt_be32(b);
		rt_put32(b + 4, a == 5 || (a > 5 && getenv("FAKE_TX_ALARMS")) ? 1 : 0);
		break;
	case RT_SERIAL: memcpy(b, "ABCD\x12\x34\x56\x78", 8); break;
	case RT_PON_MODE: rt_put32(b + 0x40, 1); break;
	case RT_LINK: /* FAKE_NOSYNC: signal without sync (CDR reset case) */
		rt_put32(b + 0x44, 1);
		rt_put32(b + 0x48, getenv("FAKE_NOSYNC") || fake.nosync ? 0 : 1);
		break;
	case RT_TRCV: {
		/* $FAKE_TX and $FAKE_RX: "off" reads 0, "fail" fails */
		unsigned ty = rt_be32(b + 0x24);
		const char *e = ty == RT_TRCV_TXPWR   ? getenv("FAKE_TX")
				: ty == RT_TRCV_RXPWR ? getenv("FAKE_RX")
						      : NULL;

		if (e && !strcmp(e, "fail"))
			return -EIO;
		if (e)
			break;
		switch (rt_be32(b + 0x24)) {
		/* FAKE_TRCV_BAD: a control byte in the vendor name */
		case RT_TRCV_VENDOR:
			memcpy(b + 0x28,
			       getenv("FAKE_TRCV_BAD") ? "VENDOR\aNAME     " : "VENDOR NAME     ",
			       16);
			break;
		/* what the 2IY3's driver answers (the host sees DFP-34X-2IY3),
		 * padded as that module pads it: NULs, then a space */
		case RT_TRCV_PART: memcpy(b + 0x28, "DFP-34X-2C2\0\0\0\0 ", 16); break;
		case RT_TRCV_TEMP:
			b[0x28] = 0x2d;
			b[0x29] = 0x80;
			break;   /* 45.5 C */
		case RT_TRCV_VOLT:
			b[0x28] = 0x80;
			b[0x29] = 0xe8;
			break;   /* 3.3 V */
		case RT_TRCV_BIAS:
			b[0x28] = 0x1b;
			b[0x29] = 0x58;
			break;   /* 14 mA */
		case RT_TRCV_TXPWR:
			b[0x28] = 0x4e;
			b[0x29] = 0x20;
			break;  /* 2 mW: 3.01 dBm */
		case RT_TRCV_RXPWR:
			b[0x28] = 0x00;
			b[0x29] = 0x64;
			break;  /* 10 uW: -20 dBm */
		default: break;
		}
		break;
	}
	case RT_STAT_GET: {
		/* the counters stock librtk's dal_rtl9602c_stat_port_get
		 * answers RT_ERR_INPUT (1) for: the chip has none */
		static const unsigned char none[] = { 4,  10, 12, 15, 16, 17, 23, 27,
						      28, 29, 30, 31, 36, 37, 38, 39,
						      40, 41, 42, 54, 55, 56, 58 };
		uint64_t v = ((uint64_t)rt_be32(b) << 32) + 1000 * (uint64_t)rt_be32(b) +
			     rt_be32(b + 0x20);
		static unsigned host_frames;
		unsigned i;

		if (host_in("FAKE_HOST_MODE") && !getenv("FAKE_QUIET") && rt_be32(b) == RT_PORT_LAN)
			v += ++host_frames;

		for (i = 0; i < sizeof(none); i++)
			if (rt_be32(b + 0x20) == none[i])
				return 1;
		rt_put32(b + 0x10, (uint32_t)(v >> 32));
		rt_put32(b + 0x14, (uint32_t)v);
		break;
	}
	/* what the ladder set (fake.pvid); else the LAN port's:
	 * ODI_FAKE_ROOT/fake/lan_pvid, $FAKE_LAN_PVID; else the engine's */
	case RT_PVID_GET: {
		uint32_t p = rt_be32(b + 0x34);
		char pv[16];
		long n = p == RT_PORT_LAN ? root_file("/fake/lan_pvid", pv, sizeof(pv) - 1) : -1;
		const char *e = getenv("FAKE_LAN_PVID");

		if (p < 4 && fake.pvid_set[p]) {
			rt_put32(b + 0x44, fake.pvid[p]);
			break;
		}
		if (n > 0) {
			pv[n] = 0;
			e = pv;
		}
		rt_put32(b + 0x44,
			 p == RT_PORT_LAN && e ? (uint32_t)str_num(e, 0, 4095) : fake_dp_pvid());
		break;
	}
	case RT_VLAN_ACCEPT_GET: rt_put32(b + 0x38, 0); break;
	case RT_METER_GET:
		rt_put32(b + 4, getenv("FAKE_METER_RATE")
				    ? (uint32_t)str_num(getenv("FAKE_METER_RATE"), 0, 1048575)
				: fake.meter_rate ? fake.meter_rate
						  : 1000);
		break;
	case RT_METER_MODE_GET: /* $FAKE_METER_BITS: bit mode; $FAKE_METER_MODE_FAIL */
		if (getenv("FAKE_METER_MODE_FAIL"))
			return 0x1003;
		rt_put32(b + 0x34, fake.meter_bits || getenv("FAKE_METER_BITS") ? 0 : 1);
		break;
	case RT_METER_BUCKET_GET: rt_put32(b + 0x2c, 0x3fff); break;
	case RT_STORM_PORT_GET: { /* every port/type enabled, unless the test says */
		uint32_t p = rt_be32(b), t = rt_be32(b + 0x18);

		rt_put32(b + 0xc, p < 4 && t < 4 && fake.storm_set[p][t]       ? fake.storm[p][t]
				  : getenv("FAKE_STORM_OFF") || fake.storm_off ? 0
									       : 1);
		break;
	}
	case RT_STORM_IDX_GET:
		rt_put32(b + 0x1c, getenv("FAKE_STORM_IDX")
				       ? (uint32_t)str_num(getenv("FAKE_STORM_IDX"), 0, 1023)
				   : fake.storm_idx ? (uint32_t)fake.storm_idx
						    : 13);
		break;
	case RT_MAXPKT_GET: rt_put32(b + 0x24c, 1536); break;
	case RT_DEVINFO:
		/* shared meters: 16 (the RTL9602C's), or $FAKE_METERS */
		rt_put32(b + 0xb4, fake.meters ? fake.meters
				   : getenv("FAKE_METERS")
				       ? (uint32_t)str_num(getenv("FAKE_METERS"), 1, 256)
				       : 16);
		rt_put32(b + 0x160, fake.learn_max ? fake.learn_max : fake_dp_learn_max);
		break;
	case RT_PORT_ADMIN_GET: /* $FAKE_PORT_LOCKED=<n>: the OLT locks the UNI at the n-th read */
		if (getenv("FAKE_PORT_LOCKED") &&
		    ++port_reads == str_num(getenv("FAKE_PORT_LOCKED"), 1, 1000)) {
			mac_force |= MAC_FORCE_LINK;
			mac_link = 0;
			mac_admin();
		}
		rt_put32(b + 0x18, fake.port_down ? 0 : 1);
		break;
	case RT_MACFORCE_ST_GET:
		rt_put32(b + 0x18, getenv("FAKE_FORCED") || mac_force ? 1 : 0);
		break;
	/* the host port link: up, down with $FAKE_HOST_DOWN or while the
	 * file fake/port-down is there;
	 * with $FAKE_PORT_NEEDS_FIBER_REG down until boa's 0x021808 write;
	 * $FAKE_LINK_FAIL fails it */
	case RT_PORT_LINK_GET: {
		char down[1];

		if (getenv("FAKE_LINK_FAIL"))
			return -EIO;
		if (getenv("FAKE_HOST_MODE")) {
			rt_put32(b + 4, (uint32_t)host_port());
			break;
		}
		rt_put32(b + 4, getenv("FAKE_HOST_DOWN") ||
					root_file("/fake/port-down", down, sizeof(down)) >= 0 ||
					(getenv("FAKE_PORT_NEEDS_FIBER_REG") && !fiber_reg)
				    ? 0
				    : 1);
		break;
	}
	/* the host SerDes status register: 0x111 (linked), or read by read
	 * from $FAKE_SDS_SEQ ('u' 0x111, 'd' 0); $FAKE_REG_FAIL fails it */
	case RT_REG_GET: {
		static unsigned reads;

		fake_log("reg get 0x%08x", (unsigned)rt_be32(b));
		if (getenv("FAKE_REG_FAIL"))
			return -EIO;
		if (rt_be32(b) == RT_EQD_REG || rt_be32(b) == RT_EQD_FIXED_REG) {
			/* 1 frame and 1000 bits, 256 of them the driver's own */
			rt_put32(b + 4, getenv("FAKE_GPON_IDLE")   ? 0
					: rt_be32(b) == RT_EQD_REG ? 0x010003e8
								   : 0x100);
			break;
		}
		if (rt_be32(b) == RT_USINTR_MASK_REG) { /* $FAKE_US_MASK, or both on */
			q = getenv("FAKE_US_MASK");
			rt_put32(b + 4, q ? (uint32_t)str_num(q, 0, 65535)
					  : RT_USINTR_TOOLONG | RT_USINTR_MISMATCH);
			break;
		}
		if (rt_be32(b) == 0xbb0001b4u) {
			rt_put32(b + 4, mac_force);
			break;
		}
		if (rt_be32(b) == RT_LINERATE_REG) {
			rt_put32(b + 4, sds_rate ? RT_LINERATE_2500M | 5 : 5);
			break;
		}
		if (getenv("FAKE_HOST_MODE")) {
			rt_put32(b + 4, host_in("FAKE_HOST_MODE") || host_in("FAKE_HOST_LOCK")
					    ? RT_SDS_LINK_UP
					    : 0x100);
			break;
		}
		rt_put32(b + 4, rt_be32(b) == RT_SDS_LINK_REG && seq_up("FAKE_SDS_SEQ", reads++)
				    ? RT_SDS_LINK_UP
				    : 0);
		break;
	}
	case RT_MACFORCE_GET: /* 1000 (2500: the rate a host SerDes mode left) full, tx/rx
			       * pause on, nway on */
		rt_put32(b + 0xcc, sds_rate ? RT_SPEED_2500 : RT_SPEED_1000);
		rt_put32(b + 0xd0, 1);
		rt_put32(b + 0xd8, (uint32_t)mac_link);
		rt_put32(b + 0xdc, 1);
		rt_put32(b + 0xe0, 1);
		rt_put32(b + 0xe4, 1);
		break;
	default: break;
	}
	return 0;
}

/* The hardware state the fake has been told: the last value written to
 * each target (a set call and the port, type or index it names, a proc
 * file, the management address, an alias, omci_app's command line). */
static uint32_t fnv(const void *p, size_t n)
{
	const uint8_t *b = p;
	uint32_t h = 2166136261u;

	while (n--)
		h = (h ^ *b++) * 16777619u;
	return h;
}

void fake_state_set(const char *key, const void *val, size_t len)
{
	int i;

	for (i = 0; i < fake.nstate; i++)
		if (!strcmp(fake.state[i].key, key))
			break;
	if (i == fake.nstate) {
		if (i == FAKE_MAXSTATE)
			abort(); /* more targets than any apply writes */
		snprintf(fake.state[i].key, sizeof(fake.state[i].key), "%s", key);
		fake.nstate++;
	}
	fake.state[i].val = fnv(val, len);
}

int fake_state_diff(const struct fake *a, const struct fake *b, char *key, size_t cap)
{
	int i, j;

	for (i = 0; i < a->nstate; i++)
		for (j = 0; j < b->nstate; j++)
			if (!strcmp(a->state[i].key, b->state[j].key) &&
			    a->state[i].val != b->state[j].val) {
				snprintf(key, cap, "%s", a->state[i].key);
				return 1;
			}
	return 0;
}

/* What a set call's buffer names: its port, type or index (rtdrv.c's
 * encoders); calls with no lasting state return 0. */
static int rt_target(int k, const uint8_t *b, char *key, size_t cap)
{
	switch (k) {
	case RT_CDR_RESET:
	case RT_STAT_RESET:
	case RT_GPON_DEACT:
	case RT_GPON_ACT:
	case RT_ACL_FIELD_ADD:
	case RT_ACL_ENTRY_ADD:
	case RT_ACL_ENTRY_DEL: return 0;
	case RT_METER_SET:
	case RT_METER_MODE_SET: snprintf(key, cap, "rt%d idx %u", k, rt_be32(b + 0x1c)); break;
	case RT_STORM_PORT_SET:
	case RT_STORM_IDX_SET:
		snprintf(key, cap, "rt%d port %u type %u", k, rt_be32(b), rt_be32(b + 0x18));
		break;
	case RT_MAXPKT_SET: snprintf(key, cap, "rt%d port %u", k, rt_be32(b + 0x240)); break;
	case RT_L2_LMISS_SET:
		snprintf(key, cap, "rt%d port %u type %u", k, rt_be32(b + 0x34), rt_be32(b + 0x3c));
		break;
	case RT_PORT_ADMIN_SET:
	case RT_MACFORCE_SET:
	case RT_MACFORCE_ST_SET:
	case RT_GPIO_DATA_SET: snprintf(key, cap, "rt%d port %u", k, rt_be32(b)); break;
	default:
		if (k >= RT_NCALLS)
			return fake_dp_target(k, b, key, cap);
		snprintf(key, cap, "rt%d", k);
		break;
	}
	return 1;
}

/* The switch state the ladder's sets change (struct fake), logged as
 * "switch <what>" lines. Storm enables only with
 * $FAKE_MGMT (the ladder's tests): elsewhere the fake serves them fixed,
 * which the storm-control tests rely on. */
static void fake_switch(int k, const uint8_t *b)
{
	uint32_t p, t;

	if (k == RT_STORM_PORT_SET && !getenv("FAKE_MGMT"))
		return;
	switch (k) {
	case RT_PVID_SET:
		if ((p = rt_be32(b + 0x34)) < 4) {
			fake.pvid_set[p] = 1;
			fake.pvid[p] = rt_be32(b + 0x44);
			fake_log("switch pvid port %u %u", p, fake.pvid[p]);
		}
		break;
	case RT_VLAN_EN_SET:
		fake.vlan_off = !rt_be32(b + 0x2c);
		fake_log("switch vlan-function %u", rt_be32(b + 0x2c));
		break;
	case RT_VLAN_PORT_SET:
		fake_log("switch vlan %u member 0x%x untag 0x%x", rt_be32(b), rt_be32(b + 0x18),
			 rt_be32(b + 0x1c));
		break;
	case RT_STORM_PORT_SET:
		if ((p = rt_be32(b)) < 4 && (t = rt_be32(b + 0x18)) < 4) {
			fake.storm_set[p][t] = 1;
			fake.storm[p][t] = rt_be32(b + 0xc);
		}
		break;
	default: break;
	}
}

static int fk_set(void *ctx, int opt, const void *buf, unsigned len)
{
	char key[48];
	int k, rc;

	(void)ctx;
	for (k = 0; k < fake_dp_ncalls; k++)
		if (fake_call(k)->dir == 's' && fake_call(k)->opt == opt)
			break;
	if (k == fake_dp_ncalls || fake_call(k)->len != len)
		return -EINVAL;
	if (fake.nsets < FAKE_MAXSETS) {
		fake.sets[fake.nsets].call = k;
		memcpy(fake.sets[fake.nsets].buf, buf, len);
		fake.nsets++;
	}
	if (k == RT_PORT_ADMIN_SET && rt_be32((const uint8_t *)buf) == RT_PORT_LAN) {
		if (rt_be32((const uint8_t *)buf + 0x18)) {
			mac_force &= ~MAC_FORCE_LINK;
		} else {
			mac_force |= MAC_FORCE_LINK;
			mac_link = 0;
		}
		mac_admin();
	}
	if (k == RT_MACFORCE_SET && rt_be32((const uint8_t *)buf) == RT_PORT_LAN) {
		mac_link = rt_be32((const uint8_t *)buf + 0xd8) != 0;
		mac_admin();
	}
	fake_log("set %d len %u", opt, len);
	if (k == RT_MACFORCE_ST_SET && rt_be32((const uint8_t *)buf) == RT_PORT_LAN) {
		fake_log("force state %u", rt_be32((const uint8_t *)buf + 0x18));
		if (getenv("FAKE_REGSET_FAIL"))
			return 3; /* an RT_ERR code */
		mac_force = rt_be32((const uint8_t *)buf + 0x18) ? 0xfff : 0;
		mac_admin();
	}
	if (k == RT_REG_SET) {
		fake_log("reg set 0x%08x 0x%08x", rt_be32((const uint8_t *)buf),
			 rt_be32((const uint8_t *)buf + 4));
		if (getenv("FAKE_REGSET_FAIL"))
			return 3; /* an RT_ERR code */
		if (rt_be32((const uint8_t *)buf) == RT_LINERATE_REG)
			sds_rate = (rt_be32((const uint8_t *)buf + 4) & RT_LINERATE_2500M) != 0;
		fiber_reg |= rt_be32((const uint8_t *)buf) == RT_SDS_FIBER_REG &&
			     rt_be32((const uint8_t *)buf + 4) == RT_SDS_FIBER_VAL;
	}
	if (k == RT_GPIO_DATA_SET) {
		fake_log("gpio pin %u databit %u", rt_be32((const uint8_t *)buf),
			 rt_be32((const uint8_t *)buf + 12));
		if (getenv("FAKE_GPIO_FAIL"))
			return 3; /* an RT_ERR code */
	}
	if (k == RT_PON_LED_SET) {
		/* the whole 12-byte buffer, so the tests see every byte */
		fake_log("pon led buf %08x %08x %08x", rt_be32((const uint8_t *)buf),
			 rt_be32((const uint8_t *)buf + 4), rt_be32((const uint8_t *)buf + 8));
		if (getenv("FAKE_LED_FAIL"))
			return 3; /* an RT_ERR code */
	}
	/* $FAKE_SET_FAIL=<option>: that set fails with an RT_ERR code
	 * and changes nothing */
	if (getenv("FAKE_SET_FAIL") && str_num(getenv("FAKE_SET_FAIL"), 0, 65535) == opt)
		return 3;
	if ((rc = fake_dp_set(k, buf)))
		return rc;
	if (k == RT_L2_LMISS_SET)
		fake_log("lookup-miss port %u type %u action %u",
			 rt_be32((const uint8_t *)buf + 0x34), rt_be32((const uint8_t *)buf + 0x3c),
			 rt_be32((const uint8_t *)buf + 0x40));
	/* $FAKE_METER_FAIL=<rate>: a shared meter set to that rate fails */
	if (k == RT_METER_SET && getenv("FAKE_METER_FAIL") &&
	    str_num(getenv("FAKE_METER_FAIL"), 0, 1048575) ==
		(long long)rt_be32((const uint8_t *)buf + 4))
		return 3;
	if (!fake.set_rc) {
		fake_switch(k, buf);
		fake_dp_done(k, buf);
	}
	if (!fake.set_rc && rt_target(k, buf, key, sizeof(key)))
		fake_state_set(key, buf, len);
	return fake.set_rc;
}

static unsigned char envblob[1024];

/* ODI_FAKE_ROOT/<path>, if that file exists. */
static long root_file(const char *path, char *buf, unsigned long cap)
{
	const char *root = getenv("ODI_FAKE_ROOT");
	char p[512];
	long n = 0;
	int fd;

	if (!root)
		return -ENOENT;
	snprintf(p, sizeof(p), "%s%s", root, path);
	if ((fd = open(p, O_RDONLY)) < 0)
		return -errno;
	while ((unsigned long)n < cap) {
		ssize_t r = read(fd, buf + n, cap - (unsigned long)n);

		if (r <= 0)
			break;
		n += r;
	}
	close(fd);
	return n;
}

/* The LAN port's device is a port of br0 unless ODI_FAKE_ROOT/fake/brport-gone
 * is there: what omci_app's `brctl delif br0 eth0.2` leaves on the 2IY3 (a
 * test makes the file, even while odi daemon runs); fk_bridge adding it back
 * removes it. */
static int brport_gone(void)
{
	char b[4];

	return root_file("/fake/brport-gone", b, sizeof(b)) >= 0;
}

/* omci_app's manual PVID (pvid.h): "off" or the VID, in
 * ODI_FAKE_ROOT/fake/iotvlan; set by omci_app's start (-iot_vt, -iot_vid)
 * and by odi's iotvlancfg message. */
static void iot_set(const char *v)
{
	const char *root = getenv("ODI_FAKE_ROOT");
	char p[512];
	FILE *f;

	if (!root)
		return;
	snprintf(p, sizeof(p), "%s/fake", root);
	mkdir(p, 0700);
	snprintf(p, sizeof(p), "%s/fake/iotvlan", root);
	if ((f = fopen(p, "w"))) {
		fputs(v, f);
		fclose(f);
	}
}

/* a netdev's address in sysfs: br0's, its port's, eth0's */
static int netdev_address(const char *path)
{
	static const char *const ifn[] = { "br0", "eth0", ODI_LAN_DEV };
	char p[64];

	for (size_t i = 0; i < sizeof(ifn) / sizeof(ifn[0]); i++) {
		snprintf(p, sizeof(p), "/sys/class/net/%s/address", ifn[i]);
		if (!strcmp(path, p))
			return 1;
	}
	return 0;
}

static long fk_read_file(void *ctx, const char *path, char *buf, unsigned long cap)
{
	const char *s = NULL;
	size_t n;
	long r;

	(void)ctx;
	/* pf_rg prints the OMCI L2 rules to the kernel log when the file is
	 * read: ODI_FAKE_ROOT/fake/omci-l2 goes into the fake /proc/kmsg, a
	 * FIFO the test holds open; the read itself returns nothing. The rules
	 * omci_app builds with its manual PVID at "off" or a VID
	 * (fake/iotvlan) are in fake/omci-l2.<that>, when there is one; the
	 * k-th read of a process gives fake/omci-l2.r<k>, when there is one. */
	if (!strcmp(path, "/proc/omci/l2")) {
		static char l2[49152];
		static int reads;
		char iot[16], alt[48];
		long got = -1;
		int fd;

		fake_log("read /proc/omci/l2");
		r = root_file("/fake/iotvlan", iot, sizeof(iot) - 1);
		snprintf(alt, sizeof(alt), "/fake/omci-l2.r%d", ++reads);
		got = root_file(alt, l2, sizeof(l2) - 1);
		if (got < 0 && r > 0) { /* the rules for that manual PVID, when there are */
			iot[r] = 0;
			snprintf(alt, sizeof(alt), "/fake/omci-l2.%s", iot);
			got = root_file(alt, l2, sizeof(l2) - 1);
		}
		if (got < 0)
			got = root_file("/fake/omci-l2", l2, sizeof(l2) - 1);
		if (got < 0)
			return 0;
		if ((fd = open(sys_path(SP_PROCKMSG), O_WRONLY | O_NONBLOCK | O_CLOEXEC)) < 0 ||
		    write(fd, l2, (size_t)got) != got)
			fake_log("fake /proc/kmsg: %s", strerror(errno));
		if (fd >= 0)
			close(fd);
		return 0;
	}
	if ((r = root_file(path, buf, cap)) >= 0)
		return r;
	if (!strcmp(path, "/proc/lan_sds/lan_sds_cfg"))
		s = "1\n";
	else if (netdev_address(path)) /* the kernel's MAC */
		s = "00:e0:4c:86:70:01\n";
	else if (!strcmp(path, "/sys/class/net/br0/brif/" ODI_LAN_DEV "/port_no"))
		s = brport_gone() ? NULL : "0x1\n";
	/* a bridge port is promiscuous ($FAKE_NOPROMISC: it is not) */
	else if (!strcmp(path, "/sys/class/net/" ODI_LAN_DEV "/flags"))
		s = brport_gone() || getenv("FAKE_NOPROMISC") ? "0x1003\n" : "0x1103\n";
	else if (!strcmp(path, "/etc/omci_mib.cfg"))
		s = "# image omci_mib.cfg\n";
	else if (!strcmp(path, "/proc/mtd"))
		s = "dev:    size   erasesize  name\n"
		    "mtd0: 00040000 00001000 \"boot\"\n"
		    "mtd1: 00000400 00001000 \"env\"\n";
	/* resource use (res.h), in the 2.6.30 kernel's formats */
	else if (!strcmp(path, "/proc/meminfo"))
		s = "MemTotal:          23296 kB\nMemFree:            7052 kB\n"
		    "Buffers:            2516 kB\nCached:             6524 kB\n"
		    "SwapCached:            0 kB\nActive:             4100 kB\n"
		    "Slab:               4132 kB\nSReclaimable:        700 kB\n"
		    "SUnreclaim:         3432 kB\nPageTables:          200 kB\n";
	else if (!strcmp(path, "/proc/stat"))
		s = "cpu  1500 0 2500 90000 12 34 5600 0 0\n"
		    "cpu0 1500 0 2500 90000 12 34 5600 0 0\nintr 1\n";
	else if (!strcmp(path, "/proc/loadavg"))
		s = "0.07 0.12 1.05 1/41 612\n";
	else if (!strcmp(path, "/proc/uptime"))
		s = "996.46 900.00\n";
	else if (!strcmp(path, "/proc/self/stat"))
		s = "300 (odi) R 1 300 300 0 -1 256 200 0 5 0 150 250 0 0 20 0 1 0 3000 1000000 "
		    "121 4294967295 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0\n";
	else if (!strcmp(path, "/proc/1234/stat"))
		s = "1234 (omci_app) S 300 1234 300 0 -1 256 900 0 9 0 1000 2345 0 0 20 0 9 0 3100 "
		    "9000000 400 4294967295 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0\n";
	else if (!strcmp(path, "/var/run/dropbear.pid"))
		s = "310\n";
	else if (!strcmp(path, "/proc/310/stat"))
		s = "310 (dropbear) S 1 310 310 0 -1 256 50 0 0 0 3 4 0 0 20 0 1 0 2900 800000 90 "
		    "4294967295 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0\n";
	if (!strcmp(path, "/dev/mtd1")) {
		/* FAKE_TRYACTIVE: sw_tryactive (stock: 2, no trial armed);
		 * FAKE_COMMIT: sw_commit (default 0) */
		static const char vars[] = "bootdelay=1\0sw_active=0\0sw_version0=V1\0";
		const char *ta = getenv("FAKE_TRYACTIVE"), *cm = getenv("FAKE_COMMIT");
		size_t o = 4 + sizeof(vars) - 1;
		char cf[8], tf[8];
		long cn;
		uint32_t c;

		/* or ODI_FAKE_ROOT/fake/sw_commit, which a test can change while
		 * a process runs */
		if ((cn = root_file("/fake/sw_commit", cf, sizeof(cf) - 1)) > 0) {
			cf[cn] = 0;
			cf[strcspn(cf, "\n")] = 0;
			cm = cf;
		}

		memset(envblob, 0, sizeof(envblob));
		memcpy(envblob + 4, vars, sizeof(vars));
		o += (size_t)snprintf((char *)envblob + o, 32, "sw_commit=%s", cm ? cm : "0") + 1;
		/* the same for sw_tryactive */
		if ((cn = root_file("/fake/sw_tryactive", tf, sizeof(tf) - 1)) > 0) {
			tf[cn] = 0;
			tf[strcspn(tf, "\n")] = 0;
			ta = tf;
		}
		if (ta)
			snprintf((char *)envblob + o, 32, "sw_tryactive=%s", ta);
		c = crc32_ieee(envblob + 4, sizeof(envblob) - 4);
		envblob[0] = (unsigned char)c;
		envblob[1] = (unsigned char)(c >> 8);
		envblob[2] = (unsigned char)(c >> 16);
		envblob[3] = (unsigned char)(c >> 24);
		n = cap < sizeof(envblob) ? cap : sizeof(envblob);
		memcpy(buf, envblob, n);
		return (long)n;
	}
	/* none: the root file's own error (-ENOENT, or a test's ELOOP) */
	if (!s)
		return r;
	n = strlen(s) < cap ? strlen(s) : cap;
	memcpy(buf, s, n);
	return (long)n;
}

static int fk_write_proc(void *ctx, const char *path, const char *data)
{
	(void)ctx;
	fake_log("write %s %s", path, data);
	if (!strcmp(path, "/proc/lan_sds/lan_sds_cfg")) {
		sds_mode_left((int)str_num(data, 0, 9));
	}
	if (strcmp(path, "/dev/kmsg"))
		fake_state_set(path, data, strlen(data));
	return 0;
}

static int fk_mgmt_set(void *ctx, const struct mgmt *m, char *err, unsigned cap)
{
	char a[64], b[32];

	(void)ctx;
	snprintf(a, sizeof(a), "%lu.%lu.%lu.%lu/%d", m->addr >> 24, (m->addr >> 16) & 255,
		 (m->addr >> 8) & 255, m->addr & 255, m->prefix);
	snprintf(b, sizeof(b), "vlan %d", m->vlan);
	fake_log("mgmt %s %s", a, b);
	if (!getenv("FAKE_MGMT_FAIL")) {
		snprintf(b, sizeof(b), " %d %lu", m->vlan, m->gateway);
		strncat(a, b, sizeof(a) - strlen(a) - 1);
		fake_state_set("mgmt", a, strlen(a));
	}
	if (getenv("FAKE_MGMT_FAIL")) {
		snprintf(err, cap, "fake failure");
		return -1;
	}
	return 0;
}

static int fk_addr_alias(void *ctx, const char *ifname, unsigned long addr, int prefix, char *err,
			 unsigned cap)
{
	(void)ctx;
	if (addr)
		fake_log("alias %s %lu.%lu.%lu.%lu/%d", ifname, addr >> 24, (addr >> 16) & 255,
			 (addr >> 8) & 255, addr & 255, prefix);
	else
		fake_log("alias %s del", ifname);
	if (!(addr && getenv("FAKE_ALIAS_FAIL")))
		fake_state_set(ifname, &addr, sizeof(addr));
	if (addr && getenv("FAKE_ALIAS_FAIL")) {
		snprintf(err, cap, "fake failure");
		return -1;
	}
	return 0;
}

/* The fk_* signatures are struct hw's. */
static int fk_omci_restart(void *ctx, char *const argv[],
			   char *err, /* NOLINT(readability-non-const-parameter) */
			   unsigned cap)
{
	char line[512];
	size_t o = 0;
	int i;

	(void)ctx;
	(void)err;
	(void)cap;
	line[0] = 0;
	for (i = 0; argv[i] && o < sizeof(line) - 1; i++)
		o += (size_t)snprintf(line + o, sizeof(line) - o, "%s%s", i ? " " : "", argv[i]);
	fake_log("omci_restart %s", line);
	fake_state_set("omci_app", line, o);
	for (i = 0; argv[i] && argv[i + 1]; i++)
		if (!strcmp(argv[i], "-iot_vt") && !strcmp(argv[i + 1], "0"))
			iot_set("off");
		else if (!strcmp(argv[i], "-iot_vid") && strcmp(argv[i + 1], "65535"))
			iot_set(argv[i + 1]);
	fake.restarts++;
	return 0;
}

static int fk_omci_send(void *ctx, const struct omci_msg *m)
{
	(void)ctx;
	if (getenv("FAKE_OMCI_SEND_FAIL"))
		return -EAGAIN;
	fake_log("omci_send mtype %ld type %u len %u cmd %u", m->mtype, m->type, m->len, m->data[0]);
	if (m->data[0] == OMCI_CMD_IOTVLAN) {
		const unsigned char *b = (const unsigned char *)m->data;
		uint16_t vid;
		char v[16];

		memcpy(&vid, b + OMCI_IOTVLAN_VID, sizeof(vid));
		fake_log("iotvlancfg type %u mode %u pri %u vid %u", b[OMCI_IOTVLAN_TYPE],
			 b[OMCI_IOTVLAN_MODE], b[OMCI_IOTVLAN_PRI], vid);
		snprintf(v, sizeof(v), "%u", vid);
		iot_set(b[OMCI_IOTVLAN_TYPE] ? v : "off");
	}
	return 0;
}

/* $FAKE_GUARD_LATE: odi init ends in the middle of one of the trial guard's
 * checks, after it read that init is not done. init waits at its first
 * insmod for a check (guard_late_init), which goes on once init has ended
 * (guard_late_check). 20 s at most, each. */
static int guard_late(char *p, size_t cap)
{
	const char *root = getenv("ODI_FAKE_ROOT");

	if (!root || !getenv("FAKE_GUARD_LATE"))
		return 0;
	snprintf(p, cap, "%s/fake/guard-late", root);
	return 1;
}

static void guard_late_init(void)
{
	const struct timespec ms = { 0, 1000000 };
	static int done;
	char p[512];
	int fd, i;

	if (done || !guard_late(p, sizeof(p)))
		return;
	done = 1;
	if ((fd = open(p, O_WRONLY | O_CREAT, 0600)) < 0)
		abort();
	close(fd);
	for (i = 0; i < 20000 && access(p, F_OK) == 0; i++)
		nanosleep(&ms, NULL);
}

static void guard_late_check(void)
{
	const struct timespec ms = { 0, 1000000 };
	pid_t init = getppid();
	char p[512];
	int i;

	if (!guard_late(p, sizeof(p)) || unlink(p))
		return;
	for (i = 0; i < 20000 && getppid() == init; i++)
		nanosleep(&ms, NULL);
}

/* A line for each look at omci_app in the file fake/omci-looks, when a test
 * made one: the trial guard looks once a check, so the test can wait for its
 * checks. */
static void note_look(void)
{
	const char *root = getenv("ODI_FAKE_ROOT");
	char p[512];
	int fd;

	if (!root)
		return;
	snprintf(p, sizeof(p), "%s/fake/omci-looks", root);
	if ((fd = open(p, O_WRONLY | O_APPEND)) < 0)
		return;
	if (write(fd, "look\n", 5) != 5)
		abort();
	close(fd);
}

static int fk_find_pid(void *ctx, const char *comm)
{
	const char *e = getenv("FAKE_OMCI");

	(void)ctx;
	if (strcmp(comm, "omci_app"))
		return 0;
	note_look();
	guard_late_check();
	if (e)
		return strcmp(e, "0") ? 1234 : 0;
	return fake.omci_down ? 0 : 1234;
}

static int fk_count_dir(void *ctx, const char *path)
{
	(void)ctx;
	return !strcmp(path, "/proc") ? 38 : 13;
}

static int fk_fs_space(void *ctx, const char *path, long long *size, long long *avail)
{
	(void)ctx;
	(void)path;
	*size = 245760;
	*avail = 118784;
	return 0;
}

static int fk_reboot(void *ctx)
{
	(void)ctx;
	fake_log("reboot");
	fake.reboots++;
	return 0;
}

static int fk_mount(void *ctx, const char *src, const char *dir, const char *type)
{
	char a[256];

	(void)ctx;
	snprintf(a, sizeof(a), "%s %s", src, type);
	fake_log("mount %s on %s", a, dir);
	return getenv("FAKE_MOUNT_FAIL") ? -EINVAL : 0;
}

/* A bind mount is a line in ODI_FAKE_ROOT/proc/mounts, so later odi
 * processes see it; $FAKE_BIND_FAIL fails it. */
static int fk_bind_mount(void *ctx, const char *src, const char *dir)
{
	const char *root = getenv("ODI_FAKE_ROOT");
	char p[512];
	FILE *f;

	(void)ctx;
	fake_log("bind %s on %s", src, dir);
	if (getenv("FAKE_BIND_FAIL"))
		return -EPERM;
	snprintf(p, sizeof(p), "%s/proc/mounts", root ? root : "");
	if (root && (f = fopen(p, "a"))) {
		fprintf(f, "/dev/root %s squashfs ro,relatime 0 0\n", dir);
		fclose(f);
	}
	return 0;
}

static int fk_umount(void *ctx, const char *dir)
{
	const char *root = getenv("ODI_FAKE_ROOT");
	char p[512], q[520], line[512];
	FILE *f, *g;

	(void)ctx;
	fake_log("umount %s", dir);
	if (!root)
		return 0;
	snprintf(p, sizeof(p), "%s/proc/mounts", root);
	snprintf(q, sizeof(q), "%s.new", p);
	if (!(f = fopen(p, "r")))
		return -EINVAL;
	if (!(g = fopen(q, "w"))) {
		fclose(f);
		return -EIO;
	}
	while (fgets(line, sizeof(line), f)) {
		const char *s = strchr(line, ' ');

		if (!s || strncmp(s + 1, dir, strlen(dir)) || s[1 + strlen(dir)] != ' ')
			fputs(line, g);
	}
	fclose(f);
	fclose(g);
	return rename(q, p) ? -errno : 0;
}

static int fk_insmod(void *ctx, const char *path)
{
	char raw[512];
	FILE *f;

	(void)ctx;
	fake_log("insmod %s", path);
	guard_late_init();
	fake_dp_insmod(path);
	if (strstr(path, "/pf_") && raw_omci(raw, sizeof(raw)) && (f = fopen(raw, "w")))
		fclose(f);
	if (getenv("FAKE_CRASH")) /* `odi init` dying half-way */
		_exit(139);
	return 0;
}

/* Wait for an armed trial guard to change its state: 1, or 0 when it has
 * not within 10 s (100 of the suite's ticks). */
static int guard_gone(void)
{
	const struct timespec ms = { 0, 1000000 };
	long long end = mono_ms() + 10000;
	struct gstate g;

	while (guard_load(&g) == 0 && g.st == G_ARMED) {
		if (mono_ms() > end)
			return 0;
		nanosleep(&ms, NULL);
	}
	return 1;
}

/* $ODI_FAKE_ROOT's own copy of the program (a script for /bin/sh, whatever
 * runs it on the stick) really runs, if a test put one there; $FAKE_TOOL_MS
 * is a shorter time limit. */
static int fk_run_tool(void *ctx, char *const argv[], int limit_ms, FILE *o)
{
	const char *root = getenv("ODI_FAKE_ROOT"), *ms = getenv("FAKE_TOOL_MS");
	char p[512], line[256] = "", sh[] = "/bin/sh", *av[8];
	int first = !strcmp(argv[0], sh), i = 0, n = 0; /* its name in argv */
	size_t l = 0;

	(void)ctx;
	do {
		l += (size_t)snprintf(line + l, sizeof(line) - l, "%s ", argv[i]);
	} while (argv[++i] && l < sizeof(line));
	fake_log("run_tool %slimit %d ms", line, limit_ms);
	snprintf(p, sizeof(p), "%s%s", root ? root : "", argv[first]);
	if (!root || access(p, R_OK))
		return 0;
	av[n++] = sh;
	av[n++] = p;
	for (i = first + 1; argv[i] && n < 7; i++)
		av[n++] = argv[i];
	av[n] = NULL;
	return tool_run(av, ms ? (int)str_num(ms, 0, INT_MAX) : limit_ms, o);
}

static int fk_run(void *ctx, char *const argv[])
{
	const char *root = getenv("ODI_FAKE_ROOT");
	char line[512], p[512];
	const char *rc;
	FILE *f;
	size_t o = 0;
	int i;

	(void)ctx;
	line[0] = 0;
	for (i = 0; argv[i] && o < sizeof(line) - 1; i++)
		o += (size_t)snprintf(line + o, sizeof(line) - o, "%s%s", i ? " " : "", argv[i]);
	fake_log("run %s", line);
	if ((rc = getenv("FAKE_RUN_RC")))
		return (int)str_num(rc, INT_MIN, INT_MAX);
	/* sw_commit is stored where /dev/mtd1 reads it from ($FAKE_NV_LOST: nv
	 * claims success, the environment keeps the old value) */
	if (root && i == 4 && !strcmp(argv[1], "setenv") && !strcmp(argv[2], "sw_commit") &&
	    !getenv("FAKE_NV_LOST")) {
		snprintf(p, sizeof(p), "%s/fake", root);
		(void)mkdir(p, 0755);
		snprintf(p, sizeof(p), "%s/fake/sw_commit", root);
		if (!(f = fopen(p, "w")))
			return 5; /* nv's own status when it can't store */
		fprintf(f, "%s\n", argv[3]);
		if (fclose(f))
			return 5;
		/* $FAKE_NV_GUARD: nv returns only once the trial guard has
		 * seen the new value and stopped by itself */
		if (getenv("FAKE_NV_GUARD") && !guard_gone())
			return 5;
	}
	/* sw_tryactive only where the test keeps that file */
	if (root && i == 4 && !strcmp(argv[1], "setenv") && !strcmp(argv[2], "sw_tryactive")) {
		snprintf(p, sizeof(p), "%s/fake/sw_tryactive", root);
		if ((f = fopen(p, "r+"))) {
			fprintf(f, "%s\n", argv[3]);
			if (fclose(f))
				return 5;
		}
	}
	return 0;
}

static int fk_bridge(void *ctx, const char *br, const char *port, const unsigned char *mac,
		     char *err, unsigned cap)
{
	const char *root = getenv("ODI_FAKE_ROOT");
	char a[64], m[24] = "kernel", p[512];

	(void)ctx;
	if (mac)
		snprintf(m, sizeof(m), "%02x:%02x:%02x:%02x:%02x:%02x", mac[0], mac[1], mac[2],
			 mac[3], mac[4], mac[5]);
	snprintf(a, sizeof(a), "%s %s", br, port);
	fake_log("bridge %s mac %s", a, m);
	/* $FAKE_ADDIF_FAIL: the kernel refuses the port */
	if (getenv("FAKE_ADDIF_FAIL")) {
		snprintf(err, cap, "add the port: %s", strerror(EINVAL));
		return -1;
	}
	if (root && !strcmp(br, "br0") && !strcmp(port, ODI_LAN_DEV)) {
		snprintf(p, sizeof(p), "%s/fake/brport-gone", root);
		(void)unlink(p);
	}
	return 0;
}

/* $FAKE_SETMAC_FAIL: the driver refuses it */
static int fk_set_mac(void *ctx, const char *ifname, const unsigned char *mac, char *err, unsigned cap)
{
	(void)ctx;
	fake_log("setmac %s %02x:%02x:%02x:%02x:%02x:%02x", ifname, mac[0], mac[1], mac[2], mac[3],
		 mac[4], mac[5]);
	if (getenv("FAKE_SETMAC_FAIL")) {
		snprintf(err, cap, "set the MAC: %s", strerror(EBUSY));
		return -1;
	}
	return 0;
}

static int fk_mtd_open(void *ctx, int num, int rw)
{
	const char *root = getenv("ODI_FAKE_ROOT");
	char p[512];
	int fd;

	(void)ctx;
	snprintf(p, sizeof(p), "%s/dev/mtd%d", root ? root : "", num);
	if ((fd = open(p, rw ? O_RDWR : O_RDONLY)) < 0)
		return -errno;
	return fd; /* the caller's to close */
}

static int fk_mtd_info(void *ctx, int fd, unsigned long *size, unsigned long *erase)
{
	struct stat st;

	(void)ctx;
	if (fstat(fd, &st) < 0)
		return -errno;
	*size = (unsigned long)st.st_size;
	*erase = 0x1000;
	return 0;
}

static int fk_mtd_erase(void *ctx, int fd, unsigned long off, unsigned long len)
{
	static char ff[0x1000];
	unsigned long o;

	(void)ctx;
	fake_log("erase 0x%lx", off);
	memset(ff, 0xff, sizeof(ff));
	if (off % sizeof(ff) || len % sizeof(ff))
		return -EINVAL;
	for (o = 0; o < len; o += sizeof(ff))
		if (pwrite(fd, ff, sizeof(ff), (off_t)(off + o)) != (ssize_t)sizeof(ff))
			return -EIO;
	return 0;
}

static long fk_mtd_read(void *ctx, int num, unsigned long off, void *buf, unsigned long len)
{
	int fd = fk_mtd_open(ctx, num, 0);
	long n;

	if (fd < 0)
		return fd;
	if ((n = pread(fd, buf, len, (off_t)off)) < 0)
		n = -errno;
	close(fd);
	return n;
}

/* The fake wall clock: the host's plus an offset, kept in
 * ODI_FAKE_ROOT/fake/clock (so that it carries across processes; a test
 * writes it to start a "boot" in 1970) or, without a root, in fake. */
static long long clock_off(void)
{
	char b[32];
	long n = root_file("/fake/clock", b, sizeof(b) - 1);

	if (n <= 0)
		return fake.clock_off;
	b[n] = 0;
	return strtoll(b, NULL, 10);
}

static long long fk_clock_now(void *ctx)
{
	struct timespec ts;

	(void)ctx;
	if (getenv("FAKE_CLOCK_FIXED")) /* a stopped clock: tests that compare output */
		return str_num(getenv("FAKE_CLOCK_FIXED"), 0, 4102444800LL) * 1000000;
	clock_gettime(CLOCK_REALTIME, &ts);
	return (long long)ts.tv_sec * 1000000 + ts.tv_nsec / 1000 + clock_off();
}

static int fk_clock_step(void *ctx, long long delta_us)
{
	const char *root = getenv("ODI_FAKE_ROOT");
	char p[512], a[32];
	FILE *f;

	(void)ctx;
	snprintf(a, sizeof(a), "%lld", delta_us);
	fake_log("clock step %s%s", a, "");
	fake.steps++;
	if (getenv("FAKE_CLOCK_FAIL"))
		return -EPERM;
	if (!root) {
		fake.clock_off += delta_us;
		fake.slew_left = 0; /* the kernel's ntp_clear(); the rate stays */
		return 0;
	}
	snprintf(a, sizeof(a), "%lld\n", clock_off() + delta_us);
	snprintf(p, sizeof(p), "%s/fake", root);
	mkdir(p, 0700);
	snprintf(p, sizeof(p), "%s/fake/clock", root);
	if (!(f = fopen(p, "w")))
		return -errno;
	fputs(a, f);
	fclose(f);
	return 0;
}

static int fk_clock_slew(void *ctx, long long delta_us)
{
	char a[32];

	(void)ctx;
	snprintf(a, sizeof(a), "%lld", delta_us);
	fake_log("clock slew %s%s", a, "");
	fake.slews++;
	fake.slew_left = delta_us; /* replaces what the last one had left */
	return 0;
}

static int fk_clock_slew_left(void *ctx, long long *us)
{
	(void)ctx;
	*us = fake.slew_left;
	return 0;
}

/* The rate is in ODI_FAKE_ROOT/fake/rate, for it outlives odi's processes. */
static int fk_clock_rate(void *ctx, long *ppb)
{
	char b[32];
	long n = root_file("/fake/rate", b, sizeof(b) - 1);

	(void)ctx;
	*ppb = fake.rate;
	if (n > 0) {
		b[n] = 0;
		*ppb = (long)str_num(b, -RATE_MAX, RATE_MAX);
	}
	return 0;
}

static int fk_clock_rate_set(void *ctx, long ppb)
{
	const char *root = getenv("ODI_FAKE_ROOT");
	char p[512], a[32];
	FILE *f;

	(void)ctx;
	snprintf(a, sizeof(a), "%ld", ppb);
	fake_log("clock rate %s%s", a, "");
	fake.rate_sets++;
	if (getenv("FAKE_RATE_FAIL"))
		return -EPERM;
	fake.rate = ppb > RATE_MAX ? RATE_MAX : ppb < -RATE_MAX ? -RATE_MAX : ppb;
	if (!root)
		return 0;
	snprintf(p, sizeof(p), "%s/fake/rate", root);
	if (!(f = fopen(p, "w")))
		return -errno;
	fprintf(f, "%ld\n", fake.rate);
	fclose(f);
	return 0;
}

/* s seconds go by for a clock that runs ppb fast on its own: the kernel
 * adds the rate correction and at most 500 us of a slew per second. */
void fake_clock_run(long long s, long ppb)
{
	long long max = s * 500, a = fake.slew_left;

	a = a > max ? max : a < -max ? -max : a;
	fake.slew_left -= a;
	fake.clock_off += a + s * (ppb + fake.rate) / 1000;
}

/* Frames on any interface: ODI_FAKE_ROOT/fake/frames, one per line,
 * "<host|other> <destination MAC>" (host: PACKET_HOST), read in order;
 * a test may append lines while a process reads. ifname NULL starts
 * over. $FAKE_FRAME_FAIL: the socket can't be opened (no such device). */
static long frame_off;

/* $FAKE_MGMT=<what fixes it>: management (unicast to br0) works before
 * O5, and from O5 on only once the ladder's step that fixes it is in
 * place: trap, acl, vlan-off, vlan-4009, pvid-4009, meters; none never,
 * always never breaks. $FAKE_MGMT_GRACE=<n>: it still works for n reads
 * of br0 (daemon passes) after O5. */
static int fake_mgmt(void)
{
	const char *m = getenv("FAKE_MGMT");
	const char *g = getenv("FAKE_MGMT_GRACE");
	int t, off = 1;

	if (!m || fake.pon_now != 5 || !strcmp(m, "always") ||
	    (g && fake.drains5 < str_num(g, 0, 1000000)))
		return 1;
	if (!strcmp(m, "vlan-off"))
		return fake.vlan_off && fake.pvid_set[0] && !fake.pvid[0];
	for (t = 0; t < 4; t++)
		off &= fake.storm_set[0][t] && !fake.storm[0][t];
	return fake_dp_mgmt(m, off);
}

/* The kernel's messages for user app 5: ODI_FAKE_ROOT/fake/sfp-app holds
 * their first bytes as decimal words, each served once per process;
 * "err" fails the registration. */
static long fk_sfp_app_recv(void *ctx, unsigned char *buf, unsigned long cap)
{
	static unsigned served;
	char b[256], *e;
	const char *p;
	long n = root_file("/fake/sfp-app", b, sizeof(b) - 1);
	unsigned k = 0;

	(void)ctx;
	if (n <= 0)
		return 0;
	b[n] = 0;
	if (!strncmp(b, "err", 3))
		return -EPROTONOSUPPORT;
	for (p = b;; p = e) {
		unsigned long v = strtoul(p, &e, 10);

		if (e == p)
			return 0;
		if (k++ == served) {
			served++;
			if (cap)
				buf[0] = (unsigned char)v;
			return 1;
		}
	}
}

static long fk_frame_recv(void *ctx, const char *ifname, unsigned char *buf, unsigned long cap,
			  int *host)
{
	char b[4096];
	const char *line, *sp;
	unsigned char f[60];
	size_t len;
	long n;

	(void)ctx;
	*host = 0;
	if (!ifname) {
		frame_off = 0;
		return 0;
	}
	if (getenv("FAKE_FRAME_FAIL"))
		return -ENODEV;
	if (getenv("FAKE_MGMT")) {
		/* one frame to br0's MAC per read-until-empty while
		 * management works (fake_mgmt) */
		static int sent;
		static const uint8_t mac[6] = { 0x00, 0xe0, 0x4c, 0x86, 0x70, 0x01 };

		if (sent || !fake_mgmt()) {
			sent = 0;
			fake.drains5 += fake.pon_now == 5;
			return 0;
		}
		sent = 1;
		*host = 1;
		memcpy(buf, mac, cap < 6 ? cap : 6);
		return cap < 6 ? (long)cap : 6;
	}
	if ((n = root_file("/fake/frames", b, sizeof(b) - 1)) <= 0 || n <= frame_off)
		return 0;
	b[n] = 0;
	line = b + frame_off;
	len = strcspn(line, "\n");
	if (!line[len]) /* a line still being written */
		return 0;
	b[frame_off + (long)len] = 0;
	frame_off += (long)len + 1;
	memset(f, 0, sizeof(f));
	if (!(sp = strchr(line, ' ')) || parse_mac(sp + 1, f))
		return -EINVAL; /* a broken fixture */
	*host = !strncmp(line, "host ", 5);
	n = cap < sizeof(f) ? (long)cap : (long)sizeof(f);
	memcpy(buf, f, (size_t)n);
	return n;
}

struct hw *fake_hw(void)
{
	static struct hw h;

	h.rt.ro.get = fk_get;
	h.rt.set = fk_set;
	h.read_file = fk_read_file;
	h.write_proc = fk_write_proc;
	h.mgmt_set = fk_mgmt_set;
	h.addr_alias = fk_addr_alias;
	h.omci_restart = fk_omci_restart;
	h.omci_send = fk_omci_send;
	h.find_pid = fk_find_pid;
	h.count_dir = fk_count_dir;
	h.fs_space = fk_fs_space;
	h.reboot = fk_reboot;
	h.mount = fk_mount;
	h.bind_mount = fk_bind_mount;
	h.umount = fk_umount;
	h.insmod = fk_insmod;
	h.run = fk_run;
	h.run_tool = fk_run_tool;
	h.bridge = fk_bridge;
	h.set_mac = fk_set_mac;
	h.mtd_open = fk_mtd_open;
	h.mtd_info = fk_mtd_info;
	h.mtd_erase = fk_mtd_erase;
	h.mtd_read = fk_mtd_read;
	h.clock_now = fk_clock_now;
	h.clock_step = fk_clock_step;
	h.clock_slew = fk_clock_slew;
	h.clock_slew_left = fk_clock_slew_left;
	h.clock_rate = fk_clock_rate;
	h.clock_rate_set = fk_clock_rate_set;
	h.frame_recv = fk_frame_recv;
	h.sfp_app_recv = fk_sfp_app_recv;
	return &h;
}

void fake_reset(void)
{
	memset(&fake, 0, sizeof(fake));
	sds_mode = mac_link = sds_rate = 0;
	mac_force = 0;
	fake_dp_reset();
}

#ifdef ODI_FAKE_HW
struct hw *odi_hw(void)
{
	return fake_hw();
}
#endif
