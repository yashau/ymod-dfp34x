/* dp_rtk.c against a fake switch and pf_rtk.ko: what the 2C3's kernel does
 * with the calls, as read from its code. RG's calls answer -1, as there. */
#include <dirent.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

#include "../src/apply.h"
#include "../src/boot.h"
#include "../src/ctl.h"
#include "../src/dbg.h"
#include "../src/datapath.h"
#include "../src/dp_rtk_calls.h"
#include "../src/events.h"
#include "../src/hw.h"
#include "../src/ladder.h"
#include "../src/util.h"
#include "check.h"
#include "rtk_switch.h"

int fails, checks;

static const unsigned char mac[6] = { 0x02, 0, 0, 0, 0, 0x01 };

static struct {
	uint32_t force;             /* the LAN port's MAC force, register 0x1b4 */
	uint32_t ab[RT_MACAB_WORDS]; /* and what it forces */
	uint32_t br0_port; /* br0's MAC in the L2 table */
	uint32_t rate[16], mode[16];
	uint32_t storm_on[4][4];
	unsigned rg, nset;
	int refuse; /* this set's number answers -1 */
	int deaf;   /* every get answers -1 */
	int noko;   /* insmod fails */
	unsigned vlan; /* sets of a VLAN or a PVID */
	int loose;  /* calls the fake does not know just fail: the daemon's */
	char log[256];
	int uni;    /* frames to br0's MAC waiting there */
	/* odi daemon's passes, and what the OLT does in the third */
	int pass, lock, unlock;
	int every;        /* ... and again after so many */
} sw;

/* rtk_port_adminEnable_set, as pf_rtk calls it for the OLT: off forces the
 * link down, on takes the link out of the force and leaves it as it is. */
static void port_admin(int on)
{
	if (on) {
		sw.force &= ~0x10u;
	} else {
		sw.force |= 0x10;
		sw.ab[RT_MA_LINK] = 0;
	}
}

static int port_off(void)
{
	return sw.force & 0x10 && !sw.ab[RT_MA_LINK];
}

/* LAN_SDS_MODE: 4 and up force the MAC, the others leave it. */
static void sds_mode(int mode)
{
	if (mode < 4)
		return;
	memset(sw.ab, 0, sizeof(sw.ab));
	sw.ab[RT_MA_SPEED] = mode == 7 ? RT_SPEED_1000 : RT_SPEED_2500;
	sw.ab[RT_MA_DUPLEX] = sw.ab[RT_MA_LINK] = 1;
	sw.force = 0xfff;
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

static int fk_set(void *ctx, int opt, const void *vbuf, unsigned len)
{
	const uint8_t *b = vbuf;
	uint32_t i;
	int rc;

	(void)ctx;
	(void)len;
	if (opt >= 13200 && opt < 13400) {
		sw.rg++;
		return -1;
	}
	if (++sw.nset == (unsigned)sw.refuse || sw.refuse < 0)
		return -1;
	if (rtk_sw_set(opt, b, &rc))
		return rc;
	switch (opt) {
	case 11439: port_admin(rt_be32(b + 0x18) != 0); return 0;
	case 11445:
		for (i = 0; i < RT_MACAB_WORDS; i++)
			sw.ab[i] = rt_be32(b + 0xcc + 4 * (size_t)i);
		return 0;
	case 11446: sw.force = rt_be32(b + 0x18) ? 0xfff : 0; return 0;
	default: break;
	}
	if (opt == rt_calls[RT_METER_SET].opt) {
		sw.rate[rt_be32(b + 0x1c)] = rt_be32(b + 4);
	} else if (opt == rt_calls[RT_METER_MODE_SET].opt) {
		sw.mode[rt_be32(b + 0x1c)] = rt_be32(b + 0x34);
	} else if (opt == rt_calls[RT_STORM_PORT_SET].opt) {
		sw.storm_on[rt_be32(b)][rt_be32(b + 0x18)] = rt_be32(b + 0xc);
	} else if (opt == rt_calls[RT_VLAN_PORT_SET].opt || opt == rt_calls[RT_PVID_SET].opt ||
		   opt == rt_calls[RT_VLAN_EN_SET].opt) {
		sw.vlan++;
	} else if (opt != rt_calls[RT_STORM_IDX_SET].opt) {
		if (!sw.loose)
			bad("a set the fake does not know");
		return -1;
	}
	return 0;
}

static int fk_get(void *ctx, int opt, void *vbuf, unsigned len)
{
	uint8_t *b = vbuf;
	uint32_t i;
	int rc;

	(void)ctx;
	(void)len;
	if (opt >= 13200 && opt < 13400) {
		sw.rg++;
		return -1;
	}
	if (sw.deaf)
		return -1;
	if (rtk_sw_get(opt, b, &rc))
		return rc;
	if (opt == rt_calls[RT_GPON_CTR_GET].opt && !sw.loose) {
		CHECK(rt_be32(b) == RT_GPON_US_OMCI);
		snprintf(sw.log + strlen(sw.log), sizeof(sw.log) - strlen(sw.log), "us-omci ");
	} else if (opt == 12119) {
		rt_put32(b + 0x160, RTK_SW_LEARN_MAX);
		rt_put32(b + 0xb4, 16); /* share meters */
	} else if (opt == 11442) {
		rt_put32(b + 0x18, !port_off());
	} else if (opt == rt_calls[RT_STORM_PORT_GET].opt) {
		rt_put32(b + 0xc, sw.storm_on[rt_be32(b)][rt_be32(b + 0x18)]);
	} else if (opt == rt_calls[RT_PON_STATUS].opt) {
		rt_put32(b, 5);
	} else if (opt == 11451) {
		rt_put32(b + 0x18, sw.force != 0);
	} else if (opt == 11450) {
		for (i = 0; i < RT_MACAB_WORDS; i++)
			rt_put32(b + 0xcc + 4 * (size_t)i, sw.ab[i]);
	} else if (opt == 12822 && rt_be32(b) == 0xbb0001b4u) {
		rt_put32(b + 4, sw.force);
	} else if (opt == rt_calls[RT_L2_ADDR_GET].opt) {
		if (!sw.br0_port || memcmp(b + RT_L2_UCAST + 4, mac, 6))
			return 7;
		rt_put32(b + RT_L2_UCAST + 0x14, sw.br0_port);
	} else if (opt == rt_calls[RT_PVID_GET].opt || opt == rt_calls[RT_VLAN_EN_GET].opt ||
		   opt == rt_calls[RT_VLAN_PORT_GET].opt || opt == rt_calls[RT_VLAN_FID_GET].opt ||
		   opt == rt_calls[RT_VLAN_ACCEPT_GET].opt ||
		   opt == rt_calls[RT_VLAN_IGRFLT_GET].opt) {
		return 0; /* 0, as pf_rtk leaves them */
	} else if (opt == rt_calls[RT_METER_GET].opt) {
		if ((i = rt_be32(b + 0x1c)) >= 16)
			return 1;
		rt_put32(b + 4, sw.mode[i] ? sw.rate[i] : sw.rate[i] & ~7u);
	} else {
		if (!sw.loose)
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
		sw.rate[15] = 5000; /* pf_rtl96xx_InitPlatform */
	return 0;
}

static const char *br0_mac;

static long fk_read_file(void *ctx, const char *path, char *buf, unsigned long cap)
{
	(void)ctx;
	if (sw.loose && strcmp(path, "/sys/class/net/br0/address") != 0)
		return -2;
	CHECK_STR(path, "/sys/class/net/br0/address");
	if (!br0_mac)
		return -2;
	return snprintf(buf, cap, "%s\n", br0_mac);
}

static int fk_write_proc(void *ctx, const char *path, const char *data)
{
	size_t n = strlen(sw.log);

	(void)ctx;
	if (strcmp(path, "/proc/lan_sds/lan_sds_cfg") != 0)
		return -2;
	snprintf(sw.log + n, sizeof(sw.log) - n, "sds %s ", data);
	sds_mode((int)strtol(data, NULL, 10));
	return 0;
}

static int fk_find_pid(void *ctx, const char *comm)
{
	(void)ctx;
	(void)comm;
	return 0;
}

static int fk_bridge(void *ctx, const char *br, const char *port, const unsigned char *m, char *err,
		     unsigned cap)
{
	(void)ctx;
	(void)br;
	(void)port;
	(void)m;
	snprintf(err, cap, "none here");
	return -1;
}

static int fk_set_mac(void *ctx, const char *ifname, const unsigned char *m, char *err, unsigned cap)
{
	return fk_bridge(ctx, NULL, ifname, m, err, cap);
}

/* daemon_run's */
static int run_every;
static const char *run_save; /* host-force's text, NULL: as odi init has it, "": none */
static const char *run_reload;  /* the config committed at pass 65 */

/* No get or no set works in the passes from[k]..to[k]. */
static struct fault {
	int from[2], to[2];
} run_deaf, run_refuse;

static int faulty(const struct fault *f, int pass)
{
	return (pass >= f->from[0] && pass <= f->to[0]) || (pass >= f->from[1] && pass <= f->to[1]);
}

static void faults(int pass)
{
	sw.deaf = faulty(&run_deaf, pass);
	sw.refuse = faulty(&run_refuse, pass) ? -1 : 0;
}

/* odi daemon calls this once a pass, after its checks. */
static long fk_sfp_app(void *ctx, unsigned char *buf, unsigned long cap)
{
	(void)ctx;
	if (cap)
		buf[0] = 0;
	sw.pass++;
	if (sw.loose)
		faults(sw.pass + 1);
	if (run_reload && sw.pass == 65)
		CHECK(atomic_write(odi_path(P_APPLIED), run_reload, strlen(run_reload)) >= 0);
	if (sw.pass == 3 || (sw.every && sw.pass % sw.every == 3)) {
		if (sw.lock)
			port_admin(0);
		if (sw.unlock)
			port_admin(1);
	}
	return 0;
}

static long long fk_clock(void *ctx)
{
	(void)ctx;
	return 0;
}

static long fk_frame(void *ctx, const char *ifname, unsigned char *buf, unsigned long cap, int *host)
{
	(void)ctx;
	(void)ifname;
	if (cap)
		buf[0] = 0;
	*host = sw.uni > 0;
	if (sw.uni <= 0 || cap < 14)
		return 0;
	sw.uni--;
	memcpy(buf, mac, 6);
	return 14;
}

/* ---- frames ---- */

static const unsigned char other[6] = { 0x02, 0, 0, 0, 0, 0x02 };
static const unsigned char bcast[6] = { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff };

/* The tag a frame with a VID has. */
enum tag { CTAG, STAG };
static enum tag tag;

/* The entry's care for a tag: its value and mask, for the C-tag at 0x54 and
 * for the S-tag at 0x5c. */
static int tags_are(const uint8_t *e, int vid)
{
	int ctag = vid && tag == CTAG, stag = vid && tag == STAG;

	return (!rt_be32(e + 0x58) || !!rt_be32(e + 0x54) == ctag) &&
	       (!rt_be32(e + 0x60) || !!rt_be32(e + 0x5c) == stag);
}

/* The 16 bits a rule's field of this type reads of a frame: 1, or 0 when that
 * is the hardware's to know, or no field selector's. arp: what its parser
 * says, selector 15. */
static int sel_field(uint32_t type, const uint8_t *frame, int arp, uint32_t *v)
{
	const uint32_t *s;

	if (type < 0x3e || type > 0x4d)
		return 0;
	s = rtk_sw.sel[type - 0x3e];
	if (s[0] == 1)
		*v = (uint32_t)frame[s[1]] << 8 | frame[s[1] + 1];
	else if (type == 0x4d)
		*v = arp ? 4 : 0;
	else
		return 0;
	return 1;
}

/* t: the entry's template. A field it no longer holds matches nothing. */
static int field_is(uint32_t t, const uint8_t *fld, const uint8_t *f, int vid, int arp)
{
	uint32_t type = rt_be32(fld), v;
	unsigned i;

	if (!rtk_sw_tmpl_has(t, type))
		return 0;
	if (type == 1) {
		for (i = 0; i < 6; i++)
			if ((f[i] ^ fld[4 + i]) & fld[0xa + i])
				return 0;
		return 1;
	}
	if (type == 0xa)
		return !(((uint32_t)vid ^ rt_be32(fld + 0x14)) & rt_be32(fld + 0x18));
	if (type < 0x3e || type > 0x4d) {
		bad("a field the fake does not know");
		return 0;
	}
	return sel_field(type, f, arp, &v) && !((v ^ rt_be32(fld + 4)) & rt_be32(fld + 8));
}

/* The entry that traps a frame from the port to the CPU, or -1. ip: where ARP
 * has the target address. */
static int trapped_by(unsigned port, const unsigned char *to, int vid, uint32_t ip, int arp)
{
	uint8_t f[64] = { 0 }, *l3 = f + (vid ? 18 : 14);
	unsigned i, k;

	memcpy(f, to, 6);
	if (vid)
		rt_put32(f + 12, (tag == STAG ? 0x88a80000u : 0x81000000u) | (uint32_t)vid);
	l3[-2] = 8;
	l3[-1] = arp ? 6 : 0;
	/* the target address, 24 bytes into ARP */
	rt_put32(l3 + 24, ip);
	if (!rtk_sw.aclon[port])
		return -1;
	for (i = 0; i < RTK_SW_ACLS; i++) {
		const struct rtk_sw_entry *a = &rtk_sw.acl[i];

		if (!rt_be32(a->e + 0xfc) || !(rt_be32(a->e + 0x84) & 1u << port) ||
		    !rt_be32(a->e + 0x98) || rt_be32(a->e + 0xd0) != 3 || !tags_are(a->e, vid))
			continue;
		for (k = 0; k < a->nf && field_is(rt_be32(a->e + 0x48) >> 16, a->f[k], f, vid, arp);
		     k++)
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

	for (i = 0; i < RTK_SW_ACLS; i++)
		n += rt_be32(rtk_sw.acl[i].e + 0xfc) != 0;
	return n;
}

/* ---- the tests ---- */

static struct hw hw;
static enum rtk_sw_chip chip;
static struct cfg c, c0;
static char out[16384];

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
	memset(&sw, 0, sizeof(sw));
	rtk_sw_init(chip);
	sw.rate[15] = 5000;
	unlink(odi_path(P_RGLAN));
	cfg_init(&c);
	br0_mac = "02:00:00:00:00:01";
	ev_stat.link_dropped = 0;
	hw.rt.ro.get = fk_get;
	hw.rt.set = fk_set;
	hw.insmod = fk_insmod;
	hw.read_file = fk_read_file;
	hw.write_proc = fk_write_proc;
	hw.find_pid = fk_find_pid;
	hw.bridge = fk_bridge;
	hw.set_mac = fk_set_mac;
	hw.sfp_app_recv = fk_sfp_app;
	hw.frame_recv = fk_frame;
	hw.clock_now = fk_clock;
	tag = CTAG;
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

static int port(void)
{
	FILE *o = open_out();
	int r = dp_port_check(&hw, o);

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
	const uint8_t *e = rtk_sw.acl[i].e;

	return rt_be32(e + 0x90) && !rt_be32(e + 0xbc) ? e[0xc0] : -1;
}

/* What the tests left in dir. */
static void clear_dir(const char *dir)
{
	char p[600];
	const struct dirent *e;
	DIR *d = opendir(dir);

	while (d && (e = readdir(d))) {
		snprintf(p, sizeof(p), "%s/%s", dir, e->d_name);
		unlink(p); /* not . and .. */
	}
	if (d)
		closedir(d);
	rmdir(dir);
}

static void test_start(void)
{
	FILE *o;

	reset();
	o = open_out();
	CHECK(dp_engine_start(&hw, &c, mac, o) == 0 && !*sw.log);
	CHECK(dp_modules_start(&hw, 0, o) == 0);
	fclose(o);
	CHECK_STR(sw.log, "omcidrv.ko pf_rtk.ko us-omci ");
	/* a boot step each */
	CHECK(!strncmp(out, "odi init: forwarding engine\n", 28) &&
	      strstr(out, "\nodi init: OMCI driver\n"));
	CHECK(sw.rate[13] == 1000 && sw.mode[13] == 1 && sw.rate[15] == 5000);
	CHECK(sw.storm_on[0][RT_STORM_BC] && sw.storm_on[2][RT_STORM_BC]);

	/* each failure counts, and the rest still runs */
	reset();
	sw.noko = 1;
	o = open_out();
	CHECK(dp_modules_start(&hw, 1, o) == 2);
	CHECK_STR(sw.log, "omcidrv.ko pf_rtk.ko ");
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
	/* the VID counts in a C-tag alone; br0's MAC with any */
	tag = STAG;
	CHECK(trapped(0, bcast, 100, IP(10, 0, 2, 1)) == -1 && trapped(0, mac, 100, 0) == 2);
	tag = CTAG;
	/* and as the kernel's own rule for a tagged frame has it */
	CHECK(rt_be32(rtk_sw.acl[9].e + 0x54) == 1 && rt_be32(rtk_sw.acl[9].e + 0x58) == 1);
	CHECK(rt_be32(rtk_sw.acl[9].e + 0x5c) == 0 && rt_be32(rtk_sw.acl[9].e + 0x60) == 1);
	CHECK(rt_be32(rtk_sw.acl[10].e + 0x58) == 0 && rt_be32(rtk_sw.acl[2].e + 0x58) == 0);
	CHECK(check() == 0);

	/* another rule in a slot: the next free one, and the check knows */
	reset();
	set(&c, "management.address", "10.0.2.1/24");
	rt_put32(rtk_sw.acl[2].e + 0xfc, 1);
	rt_put32(rtk_sw.acl[9].e + 0xfc, 1);
	CHECK(start(100) == 0);
	CHECK(trapped(0, mac, 100, 0) == 10 && trapped(0, bcast, 100, IP(10, 0, 2, 1)) == 11);
	CHECK(check() == 0);

	/* the port's ACL found off */
	reset();
	rtk_sw.aclon[0] = 0;
	CHECK(start(0) == 0 && rtk_sw.aclon[0] == 1);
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
	memset(&rtk_sw.acl[9], 0, sizeof(rtk_sw.acl[9]));
	rt_put32(rtk_sw.acl[9].e + 0xfc, 1);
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

/* What the kernel leaves in the templates and selectors is not odi's to
 * count on, nor to change where others use it. */
static void test_mgmt_reads(void)
{
	static const uint32_t none[8] = { 0 };
	struct rtk_switch was;
	unsigned i;

	reset();
	was = rtk_sw;
	set(&c, "management.address", "10.0.2.1/24");
	set(&c, "management.extra_addresses", "[\"192.0.2.1/24\"]");
	CHECK(start(100) == 0 && acls() == 3);
	for (i = 0; i < 8; i++)
		CHECK(i == 6 || !memcmp(rtk_sw.tmpl[i], was.tmpl[i], sizeof(was.tmpl[i])));
	for (i = 6; i < 16; i++)
		CHECK(!memcmp(rtk_sw.sel[i], was.sel[i], sizeof(was.sel[i])));

	/* a selector or the template put back to the default: the entries are
	 * there and match nothing. The check says so and sets them again */
	memcpy(rtk_sw.sel[4], was.sel[4], sizeof(was.sel[4]));
	CHECK(trapped(0, bcast, 100, IP(10, 0, 2, 1)) == -1);
	CHECK(check() == 1 && strstr(out, "selector 4 is default 0, not raw 44; set again"));
	CHECK(trapped(0, bcast, 100, IP(10, 0, 2, 1)) == 9);
	rtk_sw.sel[2][1] = 40;
	CHECK(check() == 1 && strstr(out, "selector 2 is raw 40, not raw 38; set again"));
	memcpy(rtk_sw.tmpl[6], was.tmpl[6], sizeof(was.tmpl[6]));
	CHECK(trapped(0, bcast, 0, IP(192, 0, 2, 1)) == -1);
	CHECK(check() == 1 && strstr(out, "template 6: field 0 is 0x27, not 0xa; set again"));
	CHECK(trapped(0, bcast, 0, IP(192, 0, 2, 1)) == 10 && check() == 0 && !*out);

	/* no DMAC in the MAC's template: named, not written, and the rest runs */
	memcpy(rtk_sw.tmpl[0], none, sizeof(none));
	CHECK(check() == -1 && strstr(out, "template 0 has no DMAC0; failed"));
	reset();
	set(&c, "management.address", "10.0.2.1/24");
	memcpy(rtk_sw.tmpl[0], none, sizeof(none));
	rtk_sw.tmpl[0][5] = 2;
	CHECK(start(0) == 0);
	CHECK(strstr(out,
		     "02:00:00:00:00:01 to the CPU: switch ACL template 0 has no DMAC1; failed"));
	CHECK(strstr(out, "NOT in the switch: 1 of 2 rules"));
	CHECK(check() == DP_MGMT_REFUSED);
	CHECK(rtk_sw.tmpl[0][5] == 2 && rtk_sw.tmpl[0][0] == 0);
	CHECK(trapped(0, bcast, 0, IP(10, 0, 2, 1)) == 9 && acls() == 1);
	rtk_sw.tmpl[0][0] = 3;
	rtk_sw.tmpl[0][1] = 4;
	CHECK(check() == 1 && trapped(0, mac, 0, 0) == 2);
}

static void test_mgmt_check(void)
{
	unsigned k;

	/* pf_rtk turns the port's ACL off with the OLT's MAC filter */
	reset();
	set(&c, "management.address", "10.0.2.1/24");
	CHECK(start(100) == 0);
	rtk_sw.aclon[0] = 0;
	CHECK(check() == 1 && rtk_sw.aclon[0] == 1);
	CHECK(strstr(out, "the LAN port's switch ACL was off, and the management trap with it: on "
			  "again"));
	CHECK(check() == 0 && !*out);
#ifdef ODI_DEBUG
	CHECK(dp_mgmt_present(&hw) == 1);
#endif

	/* a rule gone comes back */
	memset(&rtk_sw.acl[9], 0, sizeof(rtk_sw.acl[9]));
#ifdef ODI_DEBUG
	CHECK(dp_mgmt_present(&hw) == 0);
#endif
	CHECK(check() == 1 && trapped(0, bcast, 100, IP(10, 0, 2, 1)) == 9);
	/* elsewhere when its slot was taken, and it is known there */
	memset(&rtk_sw.acl[2], 0, sizeof(rtk_sw.acl[2]));
	rt_put32(rtk_sw.acl[2].e + 0xfc, 1);
	CHECK(check() == 1 && trapped(0, mac, 100, 0) == 10);
	CHECK(check() == 0);

	/* a refused rule says so and is no failure of odi init's (the trial
	 * guard goes back for one); the daemon makes up for it. No refused
	 * field leaves an entry with fewer of them */
	for (k = 1; k <= 14; k++) {
		reset();
		set(&c, "management.address", "10.0.2.1/24");
		sw.refuse = (int)k;
		CHECK(start(100) == 0);
		CHECK(strstr(out, "odi init:   NOT in the switch: 1 of 2 rules"));
		CHECK(trapped(0, other, 100, IP(10, 0, 2, 2)) == -1);
		CHECK(trapped(0, other, 0, 0) == -1);
		CHECK(check() == 1);
		CHECK(trapped(0, mac, 100, 0) == 2 && trapped(0, bcast, 100, IP(10, 0, 2, 1)) == 9);
	}
	/* as long as it is refused, and only that */
	reset();
	set(&c, "management.address", "10.0.2.1/24");
	sw.refuse = -1;
	CHECK(start(100) == 0 && acls() == 0);
	CHECK(strstr(out, "NOT in the switch: 2 of 2 rules"));
	CHECK(check() == DP_MGMT_REFUSED && check() == DP_MGMT_REFUSED);
	CHECK(change(100) == 2); /* config apply fails, and rolls back */
	rtk_sw.aclon[0] = 0;
	CHECK(check() == -1);
	CHECK(start(100) == 1 && strstr(out, "switch ACL not checked"));
	sw.refuse = 0;
	sw.deaf = 1;
	CHECK(check() == -1);

	/* the first ARP rule's entry is another's, and it is refused in the
	 * next: that goes to the rule after it, which is not taken for the
	 * missing one */
	for (k = 1; k <= 24; k++) {
		reset();
		set(&c, "management.address", "10.0.2.1/24");
		set(&c, "management.extra_addresses", "[\"192.0.2.1/24\"]");
		rt_put32(rtk_sw.acl[9].e + 0xfc, 1);
		sw.refuse = (int)k;
		CHECK(start(0) == 0);
		CHECK(check() >= 0 && trapped(0, mac, 0, 0) == 2);
		CHECK(trapped(0, bcast, 0, IP(10, 0, 2, 1)) > 9);
		CHECK(trapped(0, bcast, 0, IP(192, 0, 2, 1)) > 9);
	}
}

static void test_port(void)
{
	/* nothing forced: off, and in order again once it is on */
	reset();
	CHECK(port() == 0 && !*out);
	port_admin(0);
	sw.nset = 0;
	CHECK(port() == DP_PORT_OFF && port_off() && !*out);
	port_admin(1);
	CHECK(port() == 0 && !*out);

	/* odi's own link drop is in order */
	port_admin(0);
	ev_stat.link_dropped = 1;
	CHECK(port() == 0 && port_off());
	ev_stat.link_dropped = 0;
	sw.deaf = 1;
	CHECK(port() == -1 && strstr(out, "the LAN port's state not checked"));

	/* forced: the link has left the force, also after an unlock alone */
	reset();
	sds_mode(7);
	CHECK(port() == 0 && !*out);
	port_admin(1);
	CHECK(port() == DP_PORT_NOLINK && !*out);
	sds_mode(7);
	port_admin(0);
	CHECK(port() == DP_PORT_OFF);
	port_admin(1);
	CHECK(port() == DP_PORT_NOLINK);
	CHECK(sw.nset == 0);
}

/* odi daemon for so many passes, on the config in text; the OLT locks or
 * unlocks the UNI in the third. */
static void daemon_run(const char *text, int mode, int lock, int unlock, int passes)
{
	static const int left[] = { P_RECOVERY, P_HOSTFORCE, P_SDSST, P_SDS, P_APPLIED };
	FILE *o = open_out();
	unsigned k;

	for (k = 0; k < sizeof(left) / sizeof(left[0]); k++)
		unlink(odi_path(left[k]));
	reset();
	CHECK(atomic_write(odi_path(P_APPLIED), text, strlen(text)) >= 0);
	sds_mode(mode);
	/* as odi init */
	CHECK(load_running(&c) == 0 && port_snapshot(&hw.rt.ro, o) == 0);
	if (port_forced(&c))
		CHECK(apply_port(&c, &hw.rt, o) == 0);
	if (run_save && !*run_save)
		unlink(odi_path(P_HOSTFORCE));
	else if (run_save)
		CHECK(atomic_write(odi_path(P_HOSTFORCE), run_save, strlen(run_save)) >= 0);
	sw.loose = 1;
	sw.every = run_every;
	faults(1);
	sw.lock = lock;
	sw.unlock = unlock;
	CHECK(odi_daemon(&hw, passes, o) == 0 && sw.pass == passes);
	fclose(o);
}

/* A host may link only in a mode that forces the MAC: the OLT's lock or
 * unlock of the UNI does not end that, and the SerDes is left alone. */
static void test_port_force(void)
{
	static const char fixed[] = "[host]\nsds_mode = \"sgmii-force\"\n";
	static const char slow[] = "[host]\nsds_mode = \"1000base-x\"\nspeed = \"100\"\n";
	int lock, unlock;

	for (lock = 0; lock < 2; lock++) {
		for (unlock = !lock; unlock < 2; unlock++) {
			daemon_run(fixed, 7, lock, unlock, 9);
			CHECK(port_off() == !unlock);
			CHECK(unlock ? sw.force == 0xfef : sw.force == 0xfff);
			daemon_run(fixed, 7, lock, unlock, 10);
			CHECK(sw.force == 0xfff && sw.ab[RT_MA_LINK] == 1 && !*sw.log);
			CHECK(sw.ab[RT_MA_SPEED] == RT_SPEED_1000);
			/* the search's mode, which it wrote at its start */
			daemon_run("[host]\nsds_try_2g5 = 60\n", 0, lock, unlock, 10);
			CHECK(sw.force == 0xfff && sw.ab[RT_MA_LINK] == 1);
			CHECK_STR(sw.log, "sds 6 ");
			/* host.speed forces in any mode */
			daemon_run(slow, 0, lock, unlock, 10);
			CHECK(sw.force == 0xfff && sw.ab[RT_MA_LINK] == 1);
			CHECK(sw.ab[RT_MA_SPEED] == RT_SPEED_100 && !*sw.log);
		}
	}
}

static int times(const char *what)
{
	const char *p = out;
	int n = 0;

	while ((p = strstr(p, what))) {
		p += strlen(what);
		n++;
	}
	return n;
}

/* A force that does not come back: three tries, one line, and the port is on
 * all the same. */
static void test_port_tries(void)
{
	static const char fixed[] = "[host]\nsds_mode = \"sgmii-force\"\n";
	static const char slow[] = "[host]\nsds_mode = \"sgmii-force\"\nspeed = \"100\"\n";
	/* saved with no link, which holds the port down; and not saved */
	static const char *const saved[] = { "1 2 1 0 0 0 0 0 0 0 0 0\n", "" };
	static const char lost[] = "MAC force had lost the link", off[] = "the LAN port was off",
			  end[] = "did not come right in 3 tries",
			  unread[] = "the LAN port's state not checked";
	unsigned k;
	int p;

	for (k = 0; k < 2; k++) {
		run_save = saved[k];
		/* never off at the end of a check */
		for (p = 10; p <= 50; p += 10) {
			daemon_run(fixed, 7, 0, 1, p);
			CHECK(times(lost) == (p < 30 ? p / 10 : 3) && times(end) == (p >= 30));
			CHECK(times(off) == 0 && !port_off());
			daemon_run(fixed, 7, 1, 0, p);
			CHECK(times(off) == 1 && times(lost) == (p < 30 ? p / 10 - 1 : 2));
			CHECK(times(end) == (p >= 30) && !port_off());
		}
		/* the OLT locks once more after that */
		run_every = 60;
		daemon_run(fixed, 7, 1, 0, 69);
		CHECK(port_off());
		daemon_run(fixed, 7, 1, 0, 70);
		CHECK(times(off) == 1 && times(lost) == 2 && times(end) == 1 && !port_off());
		/* a new config is tried, also with the port off then */
		run_reload = slow;
		daemon_run(fixed, 7, 1, 0, 70);
		CHECK(times(off) == 2 && times(end) == 1 && !port_off());
		CHECK(sw.force == 0xfff && sw.ab[RT_MA_LINK] == 1);
		CHECK(sw.ab[RT_MA_SPEED] == RT_SPEED_100);
		run_reload = NULL;
		run_every = 0;
	}
	run_save = NULL;

	/* what comes back each time is no failed try, however often */
	for (k = 0; k < 2; k++) {
		run_every = 10;
		daemon_run(fixed, 7, 1, (int)k, 130);
		CHECK(times(k ? lost : off) == 13 && times(end) == 0);
		CHECK(sw.force == 0xfff && !port_off());
		run_every = 0;
	}

	/* nothing can be read: said once, and no try. Once it can, it is put
	 * right, and the next time is said again */
	run_deaf = (struct fault){ { 1, 0 }, { 60, -1 } };
	daemon_run(fixed, 7, 1, 0, 60);
	CHECK(times(unread) == 1 && times(end) == 0 && port_off());
	daemon_run(fixed, 7, 1, 0, 70);
	CHECK(times(unread) == 1 && times(off) == 1 && sw.force == 0xfff && !port_off());
	run_deaf = (struct fault){ { 1, 75 }, { 60, 95 } };
	daemon_run(fixed, 7, 1, 0, 99);
	CHECK(times(unread) == 2 && times(off) == 1 && times(end) == 0);
	run_deaf = (struct fault){ { 0, 0 }, { 0, 0 } };

	/* no set is taken: three tries */
	run_refuse = (struct fault){ { 1, 0 }, { 99, -1 } };
	daemon_run(fixed, 7, 1, 0, 99);
	CHECK(times(off) == 3 && times(end) == 1 && port_off());
	/* the third helps, and they are counted anew */
	run_refuse = (struct fault){ { 1, 45 }, { 25, 55 } };
	run_every = 40;
	daemon_run(fixed, 7, 1, 0, 60);
	CHECK(times(off) == 5 && times(end) == 0 && sw.force == 0xfff && !port_off());
	run_every = 0;
	run_refuse = (struct fault){ { 0, 0 }, { 0, 0 } };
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
	CHECK(rtk_sw.limit == 64 && rtk_sw.limact == RTK_LEARN_DROP);
	CHECK(dp_learn_apply(&c, &c, &hw.rt, o) == 0 && sw.nset == 2);
	fclose(o);
	CHECK_STR(out, "  learning limit 64 on lan, then drop\n");
	/* OMCI's: another count, or another action */
	CHECK(dp_learn_drift(&c, &hw.rt.ro) == 0);
	rtk_sw.limit = 8;
	CHECK(dp_learn_drift(&c, &hw.rt.ro) == 1);
	rtk_sw.limit = 64;
	rtk_sw.limact = RTK_LEARN_FORWARD;
	CHECK(dp_learn_drift(&c, &hw.rt.ro) == 1);

	/* more than the switch learns, which it refuses: its most, and said */
	set(&c, "switch.learning_limit", "2048");
	o = open_out();
	CHECK(dp_learn_apply(&c0, &c, &hw.rt, o) == 0);
	fclose(o);
	CHECK(rtk_sw.limit == RTK_SW_LEARN_MAX && rtk_sw.limact == RTK_LEARN_DROP);
	CHECK_STR(
	    out,
	    "  learning limit 1088 on lan, then drop (2048 is more than this switch learns)\n");
	CHECK(dp_learn_drift(&c, &hw.rt.ro) == 0);

	/* back to none */
	o = open_out();
	CHECK(dp_learn_apply(&c, &c0, &hw.rt, o) == 0);
	CHECK(rtk_sw.limit == RTK_SW_LEARN_MAX && rtk_sw.limact == RTK_LEARN_FORWARD);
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

static void test_show(void)
{
	struct hw_ro ro;
	FILE *o;

	reset();
	ro = hw_readonly(&hw);
	o = open_out();
	dp_mac_table_line(&ro, o);
	rtk_sw.limit = 64;
	rtk_sw.limact = RTK_LEARN_DROP;
	dp_mac_table_line(&ro, o);
	rtk_sw.limact = RTK_LEARN_FORWARD;
	dp_mac_table_line(&ro, o);
	sw.deaf = 1;
	dp_mac_table_line(&ro, o);
	fclose(o);
	CHECK(strstr(out, "mac table   learning limit on lan none\n") == out);
	CHECK(strstr(out, "learning limit on lan 64, then drop\n"));
	CHECK(strstr(out, "learning limit on lan 64, then forward\n"));
	CHECK(strstr(out, "learning limit on lan Operation not permitted"));

	sw.deaf = 0;
	sw.br0_port = 3;
	o = open_out();
	dp_state(&ro, o);
	sw.br0_port = 0;
	port_admin(0);
	dp_state(&ro, o);
	br0_mac = NULL;
	dp_state(&ro, o);
	dp_probe(&ro, DP_PROBE_SETUP, 1, o);
	fclose(o);
	CHECK(strstr(out, "pvid lan=0 cpu=0 vlan-function=0\nvlan 0 member=0 untag=0 fid=0\n"
			  "l2 br0: port=3 flags=0x0 index=0\nlan port enabled=1\n"
			  "port lan accept=0 igr-filter=0 acl=1\n") == out);
	CHECK(strstr(out, "l2 br0: miss (") && strstr(out, "lan port enabled=0\n"));
	CHECK(strstr(out, "l2 br0: no MAC\n") && !strstr(out, "trap acl"));
	CHECK(strstr(out, "acl template 0: 0x2 0x3 0x4 0xb 0x6 0x7 0x8 0x9\nacl template 1: "));
	CHECK(strstr(out, "acl selectors: (the rest default)\n"
			  "flood ports unicast=0xd broadcast=0xd multicast=0xd\n"));
	CHECK(sw.rg == 0 && sw.nset == 0);

	/* odi's rules: there, there but blind, gone, another's, not read */
	reset();
	set(&c, "management.address", "10.0.2.1/24");
	CHECK(start(100) == 0);
	o = open_out();
	dp_state(&ro, o);
	fclose(o);
	CHECK(strstr(out, "trap acl 2 02:00:00:00:00:01: there\n"
			  "trap acl 9 ARP for 10.0.2.1 on VLAN 100: there\nlan port "));
	rtk_sw.sel[3][0] = 0;
	o = open_out();
	dp_state(&ro, o);
	dp_probe(&ro, DP_PROBE_SETUP, 0, o);
	fclose(o);
	CHECK(strstr(out,
		     "on VLAN 100: there, but switch ACL selector 3 is default 16, not raw 16\n"));
	CHECK(
	    strstr(out, "acl selectors: 0=raw12 1=raw40 2=raw38 3=?16 4=raw44 5=raw42 (the rest "));
	rtk_sw.acl[2] = rtk_sw.acl[9];
	memset(&rtk_sw.acl[9], 0, sizeof(rtk_sw.acl[9]));
	o = open_out();
	dp_state(&ro, o);
	sw.deaf = 1;
	dp_state(&ro, o);
	fclose(o);
	CHECK(strstr(out, "trap acl 2 02:00:00:00:00:01: another rule\n"));
	CHECK(strstr(out, "trap acl 9 ARP for 10.0.2.1 on VLAN 100: gone\n"));
	CHECK(strstr(out, "trap acl 2 02:00:00:00:00:01: ?\n"));
}

#ifdef ODI_DEBUG
static void test_dbg(void)
{
	uint32_t rate, ifg;
	char err[80] = "";
	struct hw_ro ro;
	int32_t id = -1;
	FILE *o;

	reset();
	ro = hw_readonly(&hw);
	CHECK(dp_dbg_off() == 0);
	CHECK(dp_dbg_rule_add(&hw, mac, &id, err, sizeof(err)) == 0 && id == 0);
	CHECK(trapped(0, mac, 0, 0) == 0 && dp_dbg_rule_present(&hw, id, mac) == 1);
	CHECK(dp_dbg_rule_del(&hw, id, err, sizeof(err)) == 0 && acls() == 0);
	CHECK(dp_dbg_rule_present(&hw, id, mac) == 0);
	rt_put32(rtk_sw.acl[0].e + 0xfc, 1);
	CHECK(dp_dbg_rule_add(&hw, mac, &id, err, sizeof(err)) == -1 && strstr(err, "in use"));
	memset(&rtk_sw.acl[0], 0, sizeof(rtk_sw.acl[0]));
	sw.refuse = -1;
	CHECK(dp_dbg_rule_add(&hw, mac, &id, err, sizeof(err)) == -1 && strstr(err, "Entry_add"));
	CHECK(dp_dbg_rule_del(&hw, 0, err, sizeof(err)) == -1 && strstr(err, "Entry_del"));
	sw.refuse = 0;
	CHECK(dp_dbg_meter_set(&hw, 5, 800, 1) == 0 && sw.rate[5] == 800);
	CHECK(dp_dbg_meter_get(&hw, 5, &rate, &ifg) == 0 && rate == 800);
	sw.deaf = 1;
	CHECK(dp_dbg_meter_get(&hw, 5, &rate, &ifg) == -1 && rate == 0);
	CHECK(dp_dbg_rule_add(&hw, mac, &id, err, sizeof(err)) == -1 && strstr(err, "not read"));
	o = open_out();
	dp_dbg_vlans(&ro, o);
	dp_dbg_meters(&ro, 16, o);
	fclose(o);
	CHECK(!*out);
}

/* The ladder with management lost: steps 4 and 5 are RG's, and leave the
 * switch's VLANs and PVIDs alone here. */
static void test_ladder(const char *dir)
{
	char d[320], on[340];
	struct ladder l;
	FILE *o, *f;
	int n;

	snprintf(d, sizeof(d), "%s/" DBG_DIR, dir);
	snprintf(on, sizeof(on), "%s/ladder", d);
	CHECK(mkdir(d, 0755) == 0 && (f = fopen(on, "w")) && fclose(f) == 0);
	reset();
	CHECK(start(0) == 0);
	sw.loose = 1;
	sw.uni = 1;
	ladder_init(&l);
	o = open_out();
	for (n = 0; n < 90 && l.st != LD_DONE; n++)
		ladder_pass(&hw, &l, 1, o);
	fclose(o);
	CHECK(strstr(out, "step 2 acl-trap: before rg acl none; after rg acl 0 present"));
	CHECK(
	    strstr(out, "step 4 vlan-4009: does not apply to this engine, which has no LAN VLAN"));
	CHECK(
	    strstr(out, "step 5 pvid-4009: does not apply to this engine, which has no LAN VLAN"));
	CHECK(l.st == LD_DONE && strstr(out, "no step restored management"));
	CHECK(sw.vlan == 0 && sw.rg == 0 && acls() == 2);
	clear_dir(d);
}
#endif

static void test_flood(void)
{
	FILE *o;

	reset();
	rtk_sw.miss[2][0] = rtk_sw.miss[2][1] = rtk_sw.miss[2][3] = rtk_sw.miss[2][4] = 1;
	rtk_sw.trap[0] = rtk_sw.trap[1] = 1;
	o = open_out();
	CHECK(dp_flood_start(&hw, o) == 0);
	/* IPv4, layer 2 and IPv6 multicast; unicast (1) is not odi's */
	CHECK(rtk_sw.miss[2][0] == 0 && rtk_sw.miss[2][3] == 0 && rtk_sw.miss[2][4] == 0);
	CHECK(rtk_sw.miss[2][1] == 1 && !rtk_sw.trap[0] && !rtk_sw.trap[1]);
	/* the CPU port out of multicast's mask and of no other, one write; none
	 * where the kernel has taken it out */
	CHECK(rtk_sw.flood[0] == 0xd && rtk_sw.flood[1] == 0xd && rtk_sw.flood[2] == 0x5);
	CHECK(sw.nset == 6);
	CHECK(dp_flood_start(&hw, o) == 0 && sw.nset == 11);
	rtk_sw_init(RTK_SW_PORT1);
	CHECK(dp_flood_start(&hw, o) == 0 && sw.nset == 16 && rtk_sw.flood[2] == 0x7);
	rtk_sw_init(RTK_SW_NO_PORT1);
	sw.deaf = 1;
	CHECK(dp_flood_start(&hw, o) == 1 && rtk_sw.flood[2] == 0xd);
	sw.deaf = 0;
	sw.refuse = -1;
	CHECK(dp_flood_start(&hw, o) == 1);
	fclose(o);
	CHECK(strstr(out, " ip-mcast failed") && strstr(out, " multicast failed") &&
	      strstr(out, " ip6-mcast failed") &&
	      strstr(out, "rtk_l2_lookupMissFloodPortMask_get failed") &&
	      strstr(out, "rtk_l2_lookupMissFloodPortMask_set failed") &&
	      strstr(out, "rtk_trap_mldCtrlPkt2CpuEnable_set failed"));
}

/* The daemon's devices: files of dir's, never the host's own. */
static void own_devices(const char *dir)
{
	static const char *const dev[] = { "ODI_DEVLOG", "ODI_PROCKMSG", "ODI_DEVKMSG" };
	char p[320];
	unsigned k;

	for (k = 0; k < sizeof(dev) / sizeof(dev[0]); k++) {
		snprintf(p, sizeof(p), "%s/%s", dir, dev[k]);
		if (setenv(dev[k], p, 1))
			abort();
	}
}

int main(void)
{
	char dir[300];
	const char *t = getenv("TMPDIR");

	snprintf(dir, sizeof(dir), "%s/unit-rtk.XXXXXX", t ? t : "/var/tmp");
	if (!mkdtemp(dir) || setenv("ODI_RUN_DIR", dir, 1) || setenv("ODI_CONFIG_DIR", dir, 1))
		return 2;
	own_devices(dir);
	for (chip = RTK_SW_NO_PORT1; chip <= RTK_SW_PORT1; chip++) {
		test_mgmt();
		test_mgmt_reads();
		test_mgmt_change();
		test_mgmt_check();
	}
	chip = RTK_SW_NO_PORT1;
	test_start();
	test_port();
	test_port_force();
	test_port_tries();
	test_learn();
	test_storm();
	test_flood();
	test_show();
#ifdef ODI_DEBUG
	test_dbg();
	test_ladder(dir);
#endif
	clear_dir(dir);
	printf("unit-rtk: %d checks, %d failed\n", checks, fails);
	return fails != 0;
}
