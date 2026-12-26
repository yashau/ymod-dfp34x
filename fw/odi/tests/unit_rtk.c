/* dp_rtk.c against a fake switch and pf_rtk.ko: what the 2C3's kernel does
 * with the calls, as read from its code. RG's calls answer -1, as there. */
#include <stdlib.h>
#include <unistd.h>

#include "../src/apply.h"
#include "../src/datapath.h"
#include "../src/dp_rtk_calls.h"
#include "../src/events.h"
#include "../src/hw.h"
#include "../src/util.h"
#include "check.h"

int fails, checks;

#define ACLS 96
#define LEARN_MAX 1088

static const unsigned char mac[6] = { 0x02, 0, 0, 0, 0, 0x01 };

struct entry {
	uint8_t e[256];
	uint8_t f[8][40];
	unsigned nf;
};
static struct {
	struct entry acl[ACLS];
	struct entry add; /* the fields added so far, the list at list */
	uint32_t list;
	uint32_t tmpl[7][8];
	uint32_t aclon[4];
	uint32_t off; /* the LAN port's enable, 0 */
	uint32_t limit, limact;
	uint32_t rate[16], mode[16];
	uint32_t storm_on[4][4];
	uint32_t miss[4][4], trap[2];
	unsigned rg, nset;
	int refuse; /* this set's number answers -1 */
	int deaf;   /* every get answers -1 */
	int noko;   /* insmod fails */
	char log[256];
} sw;

/* pf_rtl96xx_InitPlatform and the kernel's rtk_switch_system_init. */
static void pf_rtk_load(void)
{
	static const uint32_t t2[8] = { 2, 3, 4, 0x12, 0x13, 9, 0xa, 0x4d };
	static const uint32_t t3[8] = { 6, 7, 8, 0x49, 0x4a, 0x4b, 0x4c, 0x4d };

	memcpy(sw.tmpl[2], t2, sizeof(t2));
	memcpy(sw.tmpl[3], t3, sizeof(t3));
	sw.rate[15] = 5000;
}

/* pf_rtl96xx_ResetMib. */
static void mib_reset(void)
{
	memset(sw.rate, 0, sizeof(sw.rate) - sizeof(sw.rate[0]));
}

/* Something the fake does not do. */
static void bad(const char *what)
{
	fails++;
	fprintf(stderr, "unit-rtk: %s\n", what);
}

static int tmpl_has(uint32_t t, uint32_t type)
{
	int i;

	for (i = 0; i < 8; i++)
		if (sw.tmpl[t][i] == type)
			return 1;
	return 0;
}

static int acl_add(const uint8_t *e)
{
	uint32_t idx = rt_be32(e) >> 16, t = rt_be32(e + 0x48) >> 16, act = rt_be32(e + 0xd0);
	struct entry *a = &sw.add;
	unsigned i;

	/* the kernel's fields are those of the list the entry points to */
	if (rt_be32(e + 4) != sw.list)
		a->nf = 0;
	sw.list = 0;
	if (idx >= ACLS || t > 6)
		return 12;
	for (i = 0; i < a->nf; i++) {
		uint32_t type = rt_be32(a->f[i]);

		if (type == 1 ? !tmpl_has(t, 2) || !tmpl_has(t, 3) || !tmpl_has(t, 4)
			      : !tmpl_has(t, type))
			return -1;
	}
	if (rt_be32(e + 0x98) && (act < 1 || act > 5))
		return 13;
	memcpy(a->e, e, 256);
	sw.acl[idx] = *a;
	return 0;
}

static int fk_set(void *ctx, int opt, const void *vbuf, unsigned len)
{
	const uint8_t *b = vbuf;
	void *back;
	uint32_t i;

	(void)ctx;
	(void)len;
	if (opt >= 13200 && opt < 13400) {
		sw.rg++;
		return -1;
	}
	if (++sw.nset == (unsigned)sw.refuse || sw.refuse < 0)
		return -1;
	switch (opt) {
	case 10220:
		if (rt_be32(b) > 6)
			return 12;
		for (i = 0; i < 8; i++)
			sw.tmpl[rt_be32(b)][i] = rt_be32(b + 4 + 4 * (size_t)i);
		return 0;
	case 10222:
		if (rt_be32(b + 0x34) != sw.list || !sw.list) {
			sw.add.nf = 0;
			sw.list = 0x83000000u;
		}
		memcpy(sw.add.f[sw.add.nf++], b + 0x130, 40);
		/* the kernel writes the list back through the set's pointer */
		memcpy((void *)&back, (const void *)&vbuf, sizeof(back));
		rt_put32((uint8_t *)back + 0x34, sw.list);
		return 0;
	case 10223: return acl_add(b + 0x30);
	case 10224:
		if (rt_be32(b + 0x158) >= ACLS)
			return 12;
		memset(&sw.acl[rt_be32(b + 0x158)], 0, sizeof(sw.acl[0]));
		return 0;
	case 10227: sw.aclon[rt_be32(b + 0x15c)] = rt_be32(b + 0x164); return 0;
	case 11439: sw.off = !rt_be32(b + 0x18); return 0;
	case 10827:
		if (rt_be32(b + 0x34) || rt_be32(b + 0x2c) > LEARN_MAX)
			return 1;
		sw.limit = rt_be32(b + 0x2c);
		return 0;
	case 10828:
		if (rt_be32(b + 0x34))
			return 1;
		sw.limact = rt_be32(b + 0x30);
		return 0;
	case 10832: sw.miss[rt_be32(b + 0x34)][rt_be32(b + 0x3c)] = rt_be32(b + 0x40); return 0;
	case 12221:
	case 12222: sw.trap[opt - 12221] = rt_be32(b + 8); return 0;
	default: break;
	}
	if (opt == rt_calls[RT_METER_SET].opt) {
		sw.rate[rt_be32(b + 0x1c)] = rt_be32(b + 4);
	} else if (opt == rt_calls[RT_METER_MODE_SET].opt) {
		sw.mode[rt_be32(b + 0x1c)] = rt_be32(b + 0x34);
	} else if (opt == rt_calls[RT_STORM_PORT_SET].opt) {
		sw.storm_on[rt_be32(b)][rt_be32(b + 0x18)] = rt_be32(b + 0xc);
	} else if (opt != rt_calls[RT_STORM_IDX_SET].opt) {
		bad("a set the fake does not know");
		return -1;
	}
	return 0;
}

static int fk_get(void *ctx, int opt, void *vbuf, unsigned len)
{
	uint8_t *b = vbuf;
	uint32_t i;

	(void)ctx;
	(void)len;
	if (opt >= 13200 && opt < 13400) {
		sw.rg++;
		return -1;
	}
	if (sw.deaf)
		return -1;
	if (opt == 10221) {
		i = rt_be32(b + 0x30) >> 16;
		if (i >= ACLS)
			return 12;
		memcpy(b + 0x30, sw.acl[i].e, 256);
		rt_put32(b + 0x34, 0);
	} else if (opt == 10223) {
		rt_put32(b + 0x164, sw.aclon[rt_be32(b + 0x15c)]);
	} else if (opt == 10828) {
		rt_put32(b + 0x2c, sw.limit);
	} else if (opt == 10829) {
		rt_put32(b + 0x30, sw.limact);
	} else if (opt == 12119) {
		rt_put32(b + 0x160, LEARN_MAX);
		rt_put32(b + 0xb4, 16); /* share meters */
	} else if (opt == 11442) {
		rt_put32(b + 0x18, !sw.off);
	} else if (opt == rt_calls[RT_METER_GET].opt) {
		i = rt_be32(b + 0x1c);
		rt_put32(b + 4, sw.mode[i] ? sw.rate[i] : sw.rate[i] & ~7u);
	} else {
		bad("a get the fake does not know");
		return -1;
	}
	return 0;
}

static int fk_insmod(void *ctx, const char *path)
{
	size_t n = strlen(sw.log);

	(void)ctx;
	snprintf(sw.log + n, sizeof(sw.log) - n, "%s ", strrchr(path, '/') + 1);
	if (sw.noko)
		return -2;
	if (strstr(path, "pf_rtk"))
		pf_rtk_load();
	return 0;
}

static const char *br0_mac;

static long fk_read_file(void *ctx, const char *path, char *buf, unsigned long cap)
{
	(void)ctx;
	CHECK_STR(path, "/sys/class/net/br0/address");
	if (!br0_mac)
		return -2;
	return snprintf(buf, cap, "%s\n", br0_mac);
}

/* ---- frames ---- */

static const unsigned char other[6] = { 0x02, 0, 0, 0, 0, 0x02 };
static const unsigned char bcast[6] = { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff };

/* What a field reads of a frame (vid 0: untagged). */
static uint32_t frame_be16(const uint8_t *f, unsigned at)
{
	return (uint32_t)f[at] << 8 | f[at + 1];
}

static int field_is(const uint8_t *fld, const uint8_t *f, int vid, int arp)
{
	uint32_t type = rt_be32(fld), v;
	unsigned i;

	if (type == 1) {
		for (i = 0; i < 6; i++)
			if ((f[i] ^ fld[4 + i]) & fld[0xa + i])
				return 0;
		return 1;
	}
	if (type == 0xa)
		return !(((uint32_t)vid ^ rt_be32(fld + 0x14)) & rt_be32(fld + 0x18));
	if (type < 0x49 || type > 0x4d) {
		bad("a field the fake does not know");
		return 0;
	}
	v = type == 0x4d
		? (arp ? 4 : 0)
		: frame_be16(f, type < 0x4b ? 44 - 2 * (type - 0x49) : 40 - 2 * (type - 0x4b));
	return !((v ^ rt_be32(fld + 4)) & rt_be32(fld + 8));
}

/* The entry that traps a frame from the port to the CPU, or -1. ip: where ARP
 * has the target address. */
static int trapped_by(unsigned port, const unsigned char *to, int vid, uint32_t ip, int arp)
{
	uint8_t f[64] = { 0 };
	unsigned i, k;

	memcpy(f, to, 6);
	/* the target address, 24 bytes into ARP */
	rt_put32(f + (vid ? 18 : 14) + 24, ip);
	if (!sw.aclon[port])
		return -1;
	for (i = 0; i < ACLS; i++) {
		const struct entry *a = &sw.acl[i];

		if (!rt_be32(a->e + 0xfc) || !(rt_be32(a->e + 0x84) & 1u << port) ||
		    !rt_be32(a->e + 0x98) || rt_be32(a->e + 0xd0) != 3)
			continue;
		for (k = 0; k < a->nf && field_is(a->f[k], f, vid, arp); k++)
			;
		if (k == a->nf)
			return (int)i;
	}
	return -1;
}

/* An ARP request for ip, or with ip 0 another frame. */
static int trapped(unsigned port, const unsigned char *to, int vid, uint32_t ip)
{
	return trapped_by(port, to, vid, ip, ip != 0);
}

static unsigned acls(void)
{
	unsigned i, n = 0;

	for (i = 0; i < ACLS; i++)
		n += rt_be32(sw.acl[i].e + 0xfc) != 0;
	return n;
}

/* ---- the tests ---- */

static struct hw hw;
static struct cfg c, c0;
static char out[4096];

/* What fn's prints: closes and reads the stream. */
static FILE *open_out(void)
{
	FILE *f = fmemopen(out, sizeof(out), "w");

	if (!f)
		abort();
	memset(out, 0, sizeof(out));
	return f;
}

static void reset(void)
{
	int i;

	memset(&sw, 0, sizeof(sw));
	for (i = 0; i < 4; i++)
		sw.aclon[i] = 1;
	sw.limit = LEARN_MAX;
	pf_rtk_load();
	unlink(odi_path(P_RGLAN));
	cfg_init(&c);
	br0_mac = "02:00:00:00:00:01";
	ev_stat.link_dropped = 0;
	hw.rt.ro.get = fk_get;
	hw.rt.set = fk_set;
	hw.insmod = fk_insmod;
	hw.read_file = fk_read_file;
}

static void set(struct cfg *cf, const char *key, const char *val)
{
	char err[200], a[200], *argv[1];

	snprintf(a, sizeof(a), "%s", val);
	argv[0] = a;
	if (cfg_set_args(cf, K(key), 1, argv, err, sizeof(err))) {
		fprintf(stderr, "%s = %s: %s\n", key, val, err);
		bad("cfg_set_args");
	}
}

static int start(int vlan)
{
	FILE *o = open_out();
	int r = dp_mgmt_start(&hw, &c, vlan, mac, o);

	fclose(o);
	return r;
}

static int change(int vlan)
{
	FILE *o = open_out();
	int r = dp_mgmt_change(&hw, &c, vlan, "  ", o);

	fclose(o);
	return r;
}

static int check(void)
{
	FILE *o = open_out();
	int r = dp_mgmt_check(&hw, o);

	fclose(o);
	return r;
}

static int storm(void)
{
	FILE *o = open_out();
	int r = dp_storm_check(&hw, &c, o);

	fclose(o);
	return r;
}

#define IP(a, b, c, d) \
	((uint32_t)(a) << 24 | (uint32_t)(b) << 16 | (uint32_t)(c) << 8 | (uint32_t)(d))

/* The internal priority an entry gives, or -1. */
static int prio(unsigned i)
{
	const uint8_t *e = sw.acl[i].e;

	return rt_be32(e + 0x90) && !rt_be32(e + 0xbc) ? e[0xc0] : -1;
}

static void test_start(void)
{
	FILE *o;

	reset();
	o = open_out();
	CHECK(dp_engine_start(&hw, &c, mac, o) == 0 && !*sw.log);
	CHECK(dp_modules_start(&hw, 0, o) == 0);
	fclose(o);
	CHECK_STR(sw.log, "omcidrv.ko pf_rtk.ko ");
	CHECK(sw.rate[13] == 1000 && sw.mode[13] == 1 && sw.rate[15] == 5000);
	CHECK(sw.storm_on[0][RT_STORM_BC] && sw.storm_on[2][RT_STORM_BC]);

	/* each failure counts, and the rest still runs */
	reset();
	sw.noko = 1;
	o = open_out();
	CHECK(dp_modules_start(&hw, 1, o) == 2);
	sw.refuse = -1;
	CHECK(dp_engine_start(&hw, &c, NULL, o) == 1);
	fclose(o);
	CHECK(strstr(out, "insmod omcidrv.ko failed") && strstr(out, "insmod pf_rtk.ko failed"));
}

static void test_mgmt(void)
{
	/* one untagged address: ARP for it, and br0's MAC */
	reset();
	set(&c, "management.address", "10.0.2.1/24");
	CHECK(start(0) == 0);
	CHECK(acls() == 2);
	CHECK(trapped(0, mac, 0, 0) == 2 && trapped(0, mac, 100, 0) == 2);
	CHECK(trapped(0, other, 0, 0) == -1 && trapped(2, mac, 0, 0) == -1);
	CHECK(trapped(0, bcast, 0, IP(10, 0, 2, 1)) == 9);
	CHECK(trapped(0, bcast, 0, IP(10, 0, 2, 2)) == -1);
	CHECK(trapped(0, bcast, 0, IP(10, 1, 2, 1)) == -1);
	CHECK(trapped(0, bcast, 100, IP(10, 0, 2, 1)) == -1);
	CHECK(trapped(2, bcast, 0, IP(10, 0, 2, 1)) == -1);
	CHECK(trapped_by(0, bcast, 0, IP(10, 0, 2, 1), 0) == -1);
	/* the kernel's priorities */
	CHECK(prio(2) == 2 && prio(9) == 0);
	CHECK(strstr(out, "odi init:   switch ACL 9: LAN port, ARP for 10.0.2.1, to the CPU"));
	CHECK(strstr(out, "odi init:   switch ACL 2: LAN port, 02:00:00:00:00:01, to the CPU"));
	CHECK(check() == 0);

	/* on a VLAN: ARP there, and for the extra addresses untagged */
	reset();
	set(&c, "management.address", "10.0.2.1/24");
	set(&c, "management.extra_addresses", "[\"192.0.2.1/24\", \"198.51.100.1/24\"]");
	CHECK(start(100) == 0);
	CHECK(acls() == 4);
	CHECK(trapped(0, mac, 100, 0) == 2 && trapped(0, mac, 0, 0) == 2);
	CHECK(trapped(0, other, 100, 0) == -1);
	CHECK(trapped(2, mac, 0, 0) == -1);
	CHECK(trapped(0, bcast, 100, IP(10, 0, 2, 1)) == 9);
	CHECK(trapped(0, bcast, 101, IP(10, 0, 2, 1)) == -1);
	CHECK(trapped(0, bcast, 0, IP(10, 0, 2, 1)) == -1);
	CHECK(trapped(0, bcast, 100, IP(10, 0, 2, 2)) == -1);
	CHECK(trapped(0, bcast, 0, IP(192, 0, 2, 1)) == 10);
	CHECK(trapped(0, bcast, 0, IP(198, 51, 100, 1)) == 11);
	CHECK(trapped_by(0, bcast, 100, IP(10, 0, 2, 1), 0) == -1);
	CHECK(strstr(out, "ARP for 10.0.2.1 on VLAN 100"));
	CHECK(check() == 0);

	/* another rule in a slot: the next free one, and the check knows */
	reset();
	set(&c, "management.address", "10.0.2.1/24");
	rt_put32(sw.acl[2].e + 0xfc, 1);
	rt_put32(sw.acl[9].e + 0xfc, 1);
	CHECK(start(100) == 0);
	CHECK(trapped(0, mac, 100, 0) == 10 && trapped(0, bcast, 100, IP(10, 0, 2, 1)) == 11);
	CHECK(check() == 0);

	/* the port's ACL found off */
	reset();
	sw.aclon[0] = 0;
	CHECK(start(0) == 0 && sw.aclon[0] == 1);
	CHECK(sw.rg == 0);
}

static void test_mgmt_change(void)
{
	/* pf_rtk's ACL 3 stays at the address br0 was given last: with the
	 * extra one gone, management.address still answers ARP */
	reset();
	set(&c, "management.address", "10.0.2.1/24");
	set(&c, "management.extra_addresses", "[\"192.0.2.1/24\"]");
	CHECK(start(0) == 0 && acls() == 3);
	set(&c, "management.extra_addresses", "[]");
	CHECK(change(0) == 0 && acls() == 2);
	CHECK(trapped(0, mac, 0, 0) == 2);
	CHECK(trapped(0, bcast, 0, IP(10, 0, 2, 1)) == 9);
	CHECK(trapped(0, bcast, 0, IP(192, 0, 2, 1)) == -1);

	/* br0's MAC read back from the kernel */
	reset();
	set(&c, "management.address", "10.0.2.1/24");
	CHECK(start(100) == 0);
	set(&c, "management.address", "10.0.2.9/24");
	CHECK(change(100) == 0 && acls() == 2);
	CHECK(trapped(0, mac, 100, 0) == 2);
	CHECK(trapped(0, bcast, 100, IP(10, 0, 2, 9)) == 9);
	CHECK(trapped(0, bcast, 100, IP(10, 0, 2, 1)) == -1);
	br0_mac = NULL;
	CHECK(change(100) == 1 && strstr(out, "br0's MAC unknown"));
	br0_mac = "";
	CHECK(change(100) == 1);
	CHECK(trapped(0, bcast, 100, IP(10, 0, 2, 9)) == 9);

	/* a rule of another's where odi's was is not deleted */
	reset();
	set(&c, "management.address", "10.0.2.1/24");
	CHECK(start(0) == 0);
	memset(&sw.acl[9], 0, sizeof(sw.acl[9]));
	rt_put32(sw.acl[9].e + 0xfc, 1);
	CHECK(change(0) == 0 && acls() == 3);
	CHECK(trapped(0, bcast, 0, IP(10, 0, 2, 1)) == 10);

	/* a delete that fails: counted, the new rules come, and the next
	 * change deletes it */
	sw.nset = 0;
	sw.refuse = 2;
	set(&c, "management.address", "10.0.2.9/24");
	CHECK(change(0) == 1 && strstr(out, "igrRuleEntry_del 10 failed"));
	CHECK(trapped(0, bcast, 0, IP(10, 0, 2, 9)) == 11);
	CHECK(trapped(0, bcast, 0, IP(10, 0, 2, 1)) == 10);
	CHECK(change(0) == 0 && trapped(0, bcast, 0, IP(10, 0, 2, 1)) == -1);
	CHECK(sw.rg == 0);
}

static void test_mgmt_check(void)
{
	unsigned k;

	/* pf_rtk turns the port's ACL off with the OLT's MAC filter */
	reset();
	set(&c, "management.address", "10.0.2.1/24");
	CHECK(start(100) == 0);
	sw.aclon[0] = 0;
	CHECK(check() == 1 && sw.aclon[0] == 1);
	CHECK(strstr(out, "the LAN port's switch ACL was off: on again"));
	CHECK(check() == 0 && !*out);
#ifdef ODI_DEBUG
	CHECK(dp_mgmt_present(&hw) == 1);
#endif

	/* the OLT locks the UNI: the port is on again, but not while odi's
	 * own link drop has it down */
	sw.off = 1;
	CHECK(check() == 1 && !sw.off);
	CHECK(strstr(out, "the LAN port was off (the OLT locked the UNI): on again"));
	CHECK(check() == 0 && !*out);
	sw.off = 1;
	ev_stat.link_dropped = 1;
	CHECK(check() == 0 && sw.off);
	ev_stat.link_dropped = 0;
	sw.nset = 0;
	sw.refuse = 1;
	CHECK(check() == -1 && sw.off && strstr(out, "the LAN port's state not checked"));
	sw.refuse = 0;
	CHECK(check() == 1 && !sw.off);

	/* a rule gone comes back */
	memset(&sw.acl[9], 0, sizeof(sw.acl[9]));
#ifdef ODI_DEBUG
	CHECK(dp_mgmt_present(&hw) == 0);
#endif
	CHECK(check() == 1 && trapped(0, bcast, 100, IP(10, 0, 2, 1)) == 9);
	/* elsewhere when its slot was taken, and it is known there */
	memset(&sw.acl[2], 0, sizeof(sw.acl[2]));
	rt_put32(sw.acl[2].e + 0xfc, 1);
	CHECK(check() == 1 && trapped(0, mac, 100, 0) == 10);
	CHECK(check() == 0);

	/* what fails says so; an add that failed at boot is made up for. No
	 * failed field leaves an entry with fewer of them */
	for (k = 1; k <= 8; k++) {
		reset();
		set(&c, "management.address", "10.0.2.1/24");
		sw.refuse = (int)k;
		CHECK(start(100) == 1);
		CHECK(trapped(0, other, 100, IP(10, 0, 2, 2)) == -1);
		CHECK(trapped(0, other, 0, 0) == -1);
		CHECK(check() == 1);
		CHECK(trapped(0, mac, 100, 0) == 2 && trapped(0, bcast, 100, IP(10, 0, 2, 1)) == 9);
	}
	sw.aclon[0] = 0;
	sw.refuse = -1;
	CHECK(check() == -1);
	sw.refuse = 0;
	sw.deaf = 1;
	CHECK(check() == -1);
}

static void test_learn(void)
{
	FILE *o;

	reset();
	cfg_init(&c0);
	/* no limit at boot: nothing */
	o = open_out();
	CHECK(dp_learn_apply(NULL, &c, &hw.rt, o) == 0 && sw.nset == 0);
	CHECK(dp_learn_drift(&c, &hw.rt.ro) == 0);
	set(&c, "switch.learning_limit", "64");
	CHECK(dp_learn_apply(NULL, &c, &hw.rt, o) == 0);
	CHECK(sw.limit == 64 && sw.limact == RTK_LEARN_DROP);
	CHECK(dp_learn_apply(&c, &c, &hw.rt, o) == 0 && sw.nset == 2);
	fclose(o);
	CHECK_STR(out, "  learning limit 64 on lan, then drop\n");
	/* OMCI's: another count, or another action */
	CHECK(dp_learn_drift(&c, &hw.rt.ro) == 0);
	sw.limit = 8;
	CHECK(dp_learn_drift(&c, &hw.rt.ro) == 1);
	sw.limit = 64;
	sw.limact = RTK_LEARN_FORWARD;
	CHECK(dp_learn_drift(&c, &hw.rt.ro) == 1);

	/* more than the switch learns, which it refuses: its most, and said */
	set(&c, "switch.learning_limit", "2048");
	o = open_out();
	CHECK(dp_learn_apply(&c0, &c, &hw.rt, o) == 0);
	fclose(o);
	CHECK(sw.limit == LEARN_MAX && sw.limact == RTK_LEARN_DROP);
	CHECK_STR(
	    out,
	    "  learning limit 1088 on lan, then drop (2048 is more than this switch learns)\n");
	CHECK(dp_learn_drift(&c, &hw.rt.ro) == 0);

	/* back to none */
	o = open_out();
	CHECK(dp_learn_apply(&c, &c0, &hw.rt, o) == 0);
	CHECK(sw.limit == LEARN_MAX && sw.limact == RTK_LEARN_FORWARD);
	sw.refuse = -1;
	CHECK(dp_learn_apply(&c0, &c, &hw.rt, o) == -1);
	fclose(o);
	sw.deaf = 1;
	CHECK(dp_learn_drift(&c, &hw.rt.ro) == -1);
	CHECK(sw.rg == 0);
}

static void test_storm(void)
{
	FILE *o;

	reset();
	set(&c, "switch.storm_control.broadcast", "500");
	o = open_out();
	CHECK(apply_storm(&c, &hw.rt, o) == 0);
	fclose(o);
	CHECK(storm() == 0 && !*out);
	/* the OLT's own enable is not odi's to undo here */
	sw.storm_on[0][RT_STORM_MC] = 1;
	mib_reset();
	CHECK(sw.rate[13] == 0 && sw.rate[15] == 5000);
	CHECK(storm() == 1);
	CHECK(strstr(out, "storm control: 2 share meters read 0"));
	CHECK(sw.rate[13] == 1000 && sw.rate[12] == 500 && sw.rate[11] == 0);
	CHECK(sw.storm_on[0][RT_STORM_MC] == 1);
	CHECK(storm() == 0);
	/* a rate the OLT chose is enforce_storm_control's */
	sw.rate[13] = 7;
	CHECK(storm() == 0 && sw.rate[13] == 7);
	mib_reset();
	sw.refuse = -1;
	CHECK(storm() == -1);
	sw.refuse = 0;
	sw.deaf = 1;
	CHECK(storm() == -1);

	/* bits: a rate under 8 reads 0 whatever is written */
	reset();
	set(&c, "switch.storm_control.unit", "kbps");
	set(&c, "switch.storm_control.broadcast", "7");
	set(&c, "switch.storm_control.unknown_unicast", "0");
	set(&c, "switch.storm_control.unknown_multicast", "0");
	CHECK(storm() == 0 && sw.nset == 0);
	/* off: no meter */
	set(&c, "switch.storm_control.broadcast", "0");
	CHECK(storm() == 0 && sw.nset == 0);
}

static void test_flood(void)
{
	FILE *o;

	reset();
	sw.miss[2][0] = sw.miss[2][3] = 1;
	sw.trap[0] = sw.trap[1] = 1;
	o = open_out();
	CHECK(dp_flood_start(&hw, o) == 0);
	CHECK(sw.miss[2][0] == 0 && sw.miss[2][3] == 0 && !sw.trap[0] && !sw.trap[1]);
	sw.refuse = -1;
	CHECK(dp_flood_start(&hw, o) == 1);
	fclose(o);
	CHECK(strstr(out, "ip6-mcast failed") &&
	      strstr(out, "rtk_trap_mldCtrlPkt2CpuEnable_set failed"));
}

int main(void)
{
	char dir[300];
	const char *t = getenv("TMPDIR");

	snprintf(dir, sizeof(dir), "%s/unit-rtk.XXXXXX", t ? t : "/var/tmp");
	if (!mkdtemp(dir) || setenv("ODI_RUN_DIR", dir, 1))
		return 2;
	test_start();
	test_mgmt();
	test_mgmt_change();
	test_mgmt_check();
	test_learn();
	test_storm();
	test_flood();
	unlink(odi_path(P_RGLAN));
	rmdir(dir);
	printf("unit-rtk: %d checks, %d failed\n", checks, fails);
	return fails != 0;
}
