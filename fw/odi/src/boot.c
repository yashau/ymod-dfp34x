/* `odi init` and `odi sshd`; see boot.h. The order follows
 * docs/ymod-boot.md, "New boot sequence". Everything here runs
 * once per boot, in one process: no shell, no busybox applet per step. */
#include "boot.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "apply.h"
#include "clock.h"
#include "guard.h"
#include "ctl.h"
#include "dbg.h"
#include "extvlan.h"
#include "import.h"
#include "omci.h"
#include "pin.h"
#include "reg.h"
#include "safe.h"
#include "sds.h"
#include "util.h"

/* A step of odi init starts: what failed since the last one started is
 * that one's (step_end). */
#define STEP(o, name)                                    \
	do {                                             \
		step_end();                              \
		init_step = name;                        \
		fprintf(o, "odi init: %s\n", init_step); \
	} while (0)

static int init_fails;            /* init_steps: the failures so far */
static int init_told;             /* ... of the steps in init_names */
static const char *init_step;     /* the one running */
static char init_names[192];      /* "SSH, watchdog" */

static void step_end(void)
{
	size_t n = strlen(init_names);

	if (init_fails != init_told)
		snprintf(init_names + n, sizeof(init_names) - n, "%s%s", n ? ", " : "", init_step);
	init_told = init_fails;
}

static int bad(FILE *o, const char *what, int rc)
{
	fprintf(o, "odi init:   %s failed: %s\n", what, strerror(rc < 0 ? -rc : rc));
	return 1;
}

/* MTD number of the partition called name in /proc/mtd, or -1. */
static int mtd_by_name(const struct hw *h, const char *name)
{
	char mtd[2048], q[24];
	const char *line, *p;
	long n = h->read_file(h->ctx, "/proc/mtd", mtd, sizeof(mtd) - 1);
	unsigned long size;
	int idx;

	if (n <= 0)
		return -1;
	mtd[n] = 0;
	snprintf(q, sizeof(q), "\"%s\"", name);
	for (line = mtd; line; line = (p = strchr(line, '\n')) ? p + 1 : NULL)
		if (!mtd_line(line, &idx, &size, &p) && !strncmp(p, q, strlen(q)))
			return idx;
	return -1;
}

static int cmdline_has(const struct hw *h, const char *word)
{
	char c[1024];
	long n = h->read_file(h->ctx, "/proc/cmdline", c, sizeof(c) - 1);
	char *p;

	if (n <= 0)
		return 0;
	c[n] = 0;
	for (p = c; (p = strstr(p, word)); p++)
		if ((p == c || p[-1] == ' ') &&
		    (p[strlen(word)] == ' ' || p[strlen(word)] == '\n' || !p[strlen(word)]))
			return 1;
	return 0;
}

static int exists(int which)
{
	struct stat st;

	return stat(odi_path(which), &st) == 0;
}

/* 1. The config partition. Never formatted: it holds the identity and
 * MAC_KEY. On failure the stick runs on defaults with SSH up. */
static int step_config_fs(const struct hw *h, FILE *o)
{
	char dev[32];
	int m = mtd_by_name(h, "config"), rc;

	STEP(o, INIT_CFGFS);
	unlink(odi_path(P_CFGFAIL));
	if (m < 0) {
		fprintf(o, "odi init:   no \"config\" partition in /proc/mtd\n");
	} else {
		snprintf(dev, sizeof(dev), "/dev/mtdblock%d", m);
		if ((rc = ensure_dir(odi_path(P_CFGDIR)) ? -errno : 0) == 0)
			rc = h->mount(h->ctx, dev, odi_path(P_CFGDIR), "jffs2");
		if (!rc)
			return 0;
		bad(o, "mounting the config partition", rc);
	}
	fprintf(o, "odi init:   NOT formatting it; running on built-in defaults, SSH stays up\n");
	atomic_write(odi_path(P_CFGFAIL), "1\n", 2);
	return 1;
}

/* What an odi.toml written by an older odi may hold, said once at boot
 * so the rest of it still runs. Keys this odi no longer has load as
 * unknown keys: kept in the file, ignored, listed by `odi config show`.
 * A management.vlan this odi refuses (one RG keeps: its LAN interface
 * add fails there, so management never came up on it) would otherwise
 * fail validation and drop the whole file, management.address with it;
 * this boot runs management untagged instead. odi.toml keeps the VLAN
 * until the next `odi config save`, which writes what runs. */
static void stale_keys(struct cfg *c, FILE *o)
{
	long long vid = cfg_int(c, K("management.vlan"));
	const char *use = rt_rg_vlan_use(vid);
	int i;

	for (i = 0; i < c->nunk; i++)
		fprintf(o, "odi init:   odi.toml: unknown key %s, ignored (kept in the file)\n",
			c->unk[i].path);
	if (use) {
		fprintf(
		    o,
		    "odi init:   odi.toml: management.vlan %lld is %s; management runs untagged "
		    "this boot\n",
		    vid, use);
		cfg_unset(c, K("management.vlan"));
	}
}

/* 2-4. rst2dfl, first-boot import, a confirm across the reboot, then
 * the startup config (or defaults) becomes the applied config. */
static int step_config(const struct hw *h, FILE *o, int cfg_ok, int safe, struct cfg *c)
{
	char e[256];
	int r, fails = 0;

	STEP(o, "config");
	if (cfg_ok && cmdline_has(h, "rst2dfl=1") && exists(P_STARTUP)) {
		/* The stock reset_default.sh deletes lastgood.xml; odi only
		 * moves its file aside, so nothing is lost for good. */
		if (rename(odi_path(P_STARTUP), odi_path(P_STARTUP_RST)) == 0)
			fprintf(o, "odi init:   rst2dfl=1: odi.toml moved to %s\n",
				odi_path(P_STARTUP_RST));
		unlink(odi_path(P_MARKER));
	}
	if (cfg_ok && !exists(P_STARTUP) && !exists(P_STARTUP_RST) &&
	    (exists(P_XML_HS) || exists(P_XML_CS))) {
		static struct xmlvals x;
		int a, b;

		memset(&x, 0, sizeof(x));
		a = xml_read_file(odi_path(P_XML_HS), &x, e, sizeof(e));
		if (a < 0)
			fprintf(o, "odi init:   %s\n", e);
		b = xml_read_file(odi_path(P_XML_CS), &x, e, sizeof(e));
		if (b < 0)
			fprintf(o, "odi init:   %s\n", e);
		cfg_init(c);
		r = import_map(&x, c, o);
		if (cfg_validate(c, e, sizeof(e))) {
			fprintf(o, "odi init:   imported settings invalid (%s); not saved\n", e);
			fails++;
		} else if (write_cfg(P_STARTUP, c) == 0) {
			fprintf(o, "odi init:   imported %d stock settings into %s\n", r,
				odi_path(P_STARTUP));
		}
	}
	if (cfg_ok)
		fails += do_boot(o) != 0;
	if (safe) {
		/* odi.toml stays as it is: the owner fixes it (config save) */
		r = load(&cb, P_STARTUP);
		safe_config(c, r == 0 ? &cb : NULL, o);
		r = 2;
	} else {
		r = load(c, P_STARTUP);
	}
	if (r == 0)
		stale_keys(c, o);
	if (r == 2) {
		/* safe mode: c holds the defaults */
	} else if (r < 0 || (r == 0 && cfg_validate(c, e, sizeof(e)))) {
		if (r == 0)
			fprintf(o, "odi init:   odi.toml: %s\n", e);
		fprintf(o, "odi init:   running on built-in defaults\n");
		cfg_init(c);
		init_step = INIT_TOML; /* odi daemon has its own words for it */
		fails++;
	} else if (r == 1) {
		cfg_init(c);
		fprintf(o, "odi init:   no odi.toml: built-in defaults\n");
	}
	unlink(odi_path(P_PENDING));
	unlink(odi_path(P_FLASHSET));
	/* applied.toml moves with every apply; booted.toml keeps what this
	 * boot runs for the reboot-class keys (load_running) */
	if (write_cfg(P_APPLIED, c) || write_booted(c))
		fails++;
	return fails;
}

static int wproc(const struct hw *h, FILE *o, const char *path, const char *val)
{
	int rc = h->write_proc(h->ctx, path, val);

	if (rc)
		return bad(o, path, rc);
	return 0;
}

static int sds_reg_set(const struct hw *h, uint32_t reg, uint32_t val, char *err, size_t cap)
{
	uint8_t b[RT_BUF_MAX];
	size_t o = strlen(err);
	char e[48];
	int rc;

	rt_enc_reg_set(b, reg, val);
	if (!(rc = rt_do_set(&h->rt, RT_REG_SET, b)))
		return 0;
	snprintf(err + o, cap - o, "%sregister 0x%08x = 0x%x failed: %s", o ? "; " : "",
		 (unsigned)reg, (unsigned)val, rt_strerr(rc, e, sizeof(e)));
	return 1;
}

int sds_mode_set(const struct hw *h, int mode, int search, char *err, size_t cap)
{
	uint8_t b[RT_BUF_MAX];
	char num[12], e[48];
	int rc, fails = 0, undo = search && !sds_forced(mode);
	size_t o;

	err[0] = 0;
	snprintf(num, sizeof(num), "%d", mode);
	if ((rc = h->write_proc(h->ctx, "/proc/lan_sds/lan_sds_cfg", num))) {
		snprintf(err, cap, "/proc/lan_sds/lan_sds_cfg %s failed: %s", num,
			 strerror(rc < 0 ? -rc : rc));
		fails++;
	}
	if (undo) {
		rt_enc_macforce_st_set(b, RT_PORT_LAN, 0);
		if ((rc = rt_do_set(&h->rt, RT_MACFORCE_ST_SET, b))) {
			o = strlen(err);
			snprintf(err + o, cap - o, "%srtk_port_macForceAbilityState_set failed: %s",
				 o ? "; " : "", rt_strerr(rc, e, sizeof(e)));
			fails++;
		}
		rt_enc_reg_get(b, RT_LINERATE_REG);
		if ((rc = rt_do_get(&h->rt.ro, RT_REG_GET, b))) {
			o = strlen(err);
			snprintf(err + o, cap - o, "%sregister 0x%08x read failed: %s",
				 o ? "; " : "", RT_LINERATE_REG, rt_strerr(rc, e, sizeof(e)));
			fails++;
		} else if (rt_dec_reg(b) & RT_LINERATE_2500M) {
			fails += sds_reg_set(h, RT_LINERATE_REG, rt_dec_reg(b) & ~RT_LINERATE_2500M,
					     err, cap);
		}
	}
	if (undo || mode == SDS_MODE_FIBER)
		fails += sds_reg_set(h, RT_SDS_FIBER_REG, RT_SDS_FIBER_VAL, err, cap);
	return fails;
}

/* host.sds_mode: a fixed mode, or auto's first (sds.h), whose time and
 * frame count odi daemon goes on from. */
static int step_host_sds(const struct hw *h, const struct cfg *c, FILE *o)
{
	const char *name = cfg_str(c, K("host.sds_mode"));
	int search = !strcmp(name, "auto"), kept = 0, fails, try_s;
	struct sds s;
	char e[320];

	memset(&s, 0, sizeof(s));
	unlink(odi_path(P_SDSST));
	if (search) {
		try_s = (int)cfg_int(c, K("host.sds_try_2g5"));
		if ((kept = sds_load()) < 0) {
			fprintf(o, "odi init:   %s holds no mode of the search: ignored\n",
				odi_path(P_SDS));
			kept = 0;
		}
		sds_start(&s, try_s, kept);
	} else {
		s.mode = sds_mode_value(name);
	}
	if ((fails = sds_mode_set(h, s.mode, search, e, sizeof(e))))
		fprintf(o, "odi init:   %s\n", e);
	if (!search) {
		fprintf(o, "odi init:   host SerDes: %s (%d), fixed\n", name, s.mode);
		return fails;
	}
	if (rt_host_frames(&h->rt.ro, &s.base))
		s.base = 0;
	s.state = SS_INIT;
	if (sds_publish(&s, mono_ms()))
		fails += bad(o, odi_path(P_SDSST), errno);
	fprintf(o, "odi init:   host SerDes: %s (%d) for %d s: %s; kept from an earlier boot: %s\n",
		sds_mode_name(s.mode), s.mode, s.len, sds_from[s.from],
		kept ? sds_mode_name(kept) : "none");
	return fails;
}

#ifdef ODI_DEBUG
/* Debug build, right after the trial guard is forked: the kernel feeds
 * the hardware watchdog U-Boot arms for a trial boot once this flag is
 * set (stock sets it late in its boot), so the guard's timeout decides
 * the trial rather than a watchdog reset. */
static int dbg_watchdog_early(const struct hw *h, FILE *o)
{
	static const char flag[] = "/proc/watchdog/watchdog_flag";
	char was[16];
	long n = h->read_file(h->ctx, flag, was, sizeof(was) - 1);

	if (n <= 0 || n >= (long)sizeof(was)) {
		snprintf(was, sizeof(was), "unreadable");
	} else {
		was[n] = 0;
		was[strcspn(was, "\n")] = 0;
	}
	fprintf(o, "odi init:   debug: %s was %s; set to 1 now\n", flag, was);
	return wproc(h, o, flag, "1");
}
#endif

/* 0. A trial boot of a new bank: the guard goes up before anything else
 * can hang or fail, with the defaults until the config is loaded. */
static int step_guard(const struct hw *h, FILE *o)
{
	struct hw_ro ro = hw_readonly(h);
	const struct cfg *d = cfg_defaults();
	char e[128];
	int bank, t;

	unlink(odi_path(P_GUARD));
	unlink(odi_path(P_INITDONE));
	t = guard_trial(&ro, &bank, e, sizeof(e));
	if (t == 0)
		return 0;
	STEP(o, "trial guard");
	if (t < 0) {
		fprintf(o, "odi init:   cannot tell whether this is a trial boot: %s\n", e);
		return 1;
	}
	if (guard_arm(h, bank, (unsigned)cfg_int(d, K("system.trial_timeout")),
		      (int)cfg_int(d, K("system.trial_omci")), (int)cfg_int(d, K("ssh.port")))) {
		fprintf(o, "odi init:   trial boot of bank %d, but the guard did not start: %s\n",
			bank, strerror(errno));
		return 1;
	}
	fprintf(o,
		"odi init:   trial boot of bank %d: rebooting to the committed bank unless "
		"healthy in time\n",
		bank);
	return 0;
}

/* Stock startup's PON LED spec, the step just before the laser pins on
 * both sticks: main calls startPON (2IY3 402c98, 2C3 402f70) right
 * after startDaemon, and startPON (2IY3 4019bc, 2C3 402b00) does
 * mib_get(PON_LED_SPEC) and rtk_pon_led_SpecType_set(value) (2IY3
 * 401a44, 2C3 402bc0). PON_LED_SPEC (MIB id 806) defaults to 0 in both
 * sticks' configd key table, and neither image's default XML overrides
 * it, so 0 is stock's value; odi offers no key for it. The chip's PON
 * LED outputs may be wired to SFP pins (LOS), so the write is made as
 * stock makes it. Stock prints a failure and carries on; odi logs it
 * and counts it for the trial guard, as for any step. */
#define PON_LED_SPEC_STOCK 0

static int step_pon_led(const struct hw *h, FILE *o)
{
	uint8_t buf[RT_BUF_MAX];
	char e[48];
	int rc;

	STEP(o, "PON LED");
	rt_enc_pon_led_set(buf, PON_LED_SPEC_STOCK);
	if (!(rc = rt_do_set(&h->rt, RT_PON_LED_SET, buf)))
		return 0;
	fprintf(o, "odi init:   rtk_pon_led_SpecType_set %d failed: %s\n", PON_LED_SPEC_STOCK,
		rt_strerr(rc, e, sizeof(e)));
	return 1;
}

/* Stock startup's two laser pin writes, made the same way, at the same
 * point, on both sticks (docs/ymod-decisions.md, decision 17). After
 * startELan succeeds, /bin/startup (run from rc32, once omci_app is up)
 * does system("diag debug gpio set pin %d databit 0") for pin 0, then
 * pin 13: 2IY3 402cb8 (a2 = 0) and 402cdc (a2 = 13), 2C3 402fa0 and
 * 402fe8, format string at 0x3a54 / 0x3cb8. That diag command (2C3
 * handler 539d9c) checks pin < 72 and value < 2 and makes one call,
 * rtk_gpio_databit_set(pin, value). Pins 13 and 0 are the laser's TX
 * disable and TX power (insert_europa.sh: TXDIS_PIN=13 TXPWR_PIN=0).
 * The 2IY3's kernel drives pin 13 to 0 itself when pf_rg.ko loads
 * (8018a9a8..8018a9d0) but never touches pin 0, so a failed write may
 * leave the laser off and the PON short of O5: loud on the console,
 * the kernel log at KERN_CRIT, and a failure for the trial guard. */
static int step_laser_pins(const struct hw *h, FILE *o)
{
	static const int pins[] = { 0, 13 };
	uint8_t buf[RT_BUF_MAX];
	char e[48], line[160], kmsg[176];
	unsigned k;
	int rc, fails = 0;

	STEP(o, "laser pins");
	for (k = 0; k < sizeof(pins) / sizeof(pins[0]); k++) {
		rt_enc_gpio_data_set(buf, pins[k], 0);
		if (!(rc = rt_do_set(&h->rt, RT_GPIO_DATA_SET, buf)))
			continue;
		snprintf(line, sizeof(line),
			 "rtk_gpio_databit_set pin %d databit 0 failed: %s; the laser may stay "
			 "off and the PON short of O5",
			 pins[k], rt_strerr(rc, e, sizeof(e)));
		fprintf(o, "odi init:   CRIT: %s\n", line);
		snprintf(kmsg, sizeof(kmsg), "<2>odi: %s\n", line);
		(void)h->write_proc(h->ctx, "/dev/kmsg", kmsg);
		fails++;
	}
	return fails != 0;
}

/* Stock 2IY3 startup's last switch writes, after the laser pins and
 * /proc/power_flag: system("/bin/diag l2-table set lookup-miss port 2
 * ip-mcast action flood-in-vlan"), then port 0 (402f34, 402f48;
 * strings at 0x3b08, 0x3b50). Its diag handler (4ed9b8) maps ip-mcast
 * to lookup-miss type 0 and flood-in-vlan to action 0 (forward, which
 * floods in the VLAN), and calls rtk_l2_portLookupMissAction_set(port,
 * 0, 0). It keeps unknown IPv4 multicast flowing through the bridge: RG's
 * init sets it to drop (kernel 8020a0cc). The 2C3's startup does something
 * else (port 2 only, tied to its igmpd snooping setting), so this is
 * the 2IY3's. */
static int step_lookup_miss(const struct hw *h, FILE *o)
{
	static const int ports[] = { RT_PORT_PON, RT_PORT_LAN };
	uint8_t buf[RT_BUF_MAX];
	char e[48];
	unsigned k;
	int rc, fails = 0;

	for (k = 0; k < sizeof(ports) / sizeof(ports[0]); k++) {
		rt_enc_l2_lmiss_set(buf, ports[k], RT_LMISS_IPMC, RT_ACTION_FORWARD);
		if (!(rc = rt_do_set(&h->rt, RT_L2_LMISS_SET, buf)))
			continue;
		fprintf(o,
			"odi init:   rtk_l2_portLookupMissAction_set port %d ip-mcast failed: %s\n",
			ports[k], rt_strerr(rc, e, sizeof(e)));
		fails++;
	}
	return fails != 0;
}

/* RG (the Realtek "Rome Gateway" engine in this kernel) decides what
 * reaches the CPU: with no LAN interface it answers ARP for br0's
 * address and drops the IP traffic. These three steps are stock's
 * (docs/ymod-management.md, "RG init and the LAN interface"); every
 * value is stock's factory default (configd's key table, PON_MODE from
 * config_default_hs.xml), or comes from the config where stock takes
 * it from the MIB. */

/* Stock rc3 initRGapi -> libmib Init_rg_api (2IY3 3714c), with the MIB
 * defaults MP_MODE 4 (& 4: IGMP snooping 1), MAC_BASED_TAG_DECISION 1,
 * PON_MODE 1 (GPON; stock's startup skips its own second Init_rg_api
 * for it, 402408), FWD_CPU_VLAN_ID 4001, FWD_CPU_SVLAN_ID 4002,
 * FWD_PROTO_BLOCK_VLAN_ID 4000, FWD_BIND_INTERNET_VLAN_ID 4005 and
 * FWD_BIND_OTHER_VLAN_ID 4012. Word 0 is 0x70000000. */
static int step_rg_init(const struct hw *h, FILE *o)
{
	static const struct rt_rg_init p = { 1, 1, 1, 0, 4001, 4002, 4000, 4005, 4012 };
	uint8_t buf[RT_BUF_MAX];
	char e[48];
	int rc;

	rt_enc_rg_init(buf, &p);
	if (!(rc = rt_do_rg(&h->rt, RT_RG_INIT_SET, buf)))
		return 0;
	fprintf(o, "odi init:   rtk_rg_initParam_set failed: %s\n", rt_strerr(rc, e, sizeof(e)));
	return 1;
}

/* A device's MAC: the one odi set for br0, else the kernel's for dev
 * (/sys/class/net/<dev>/address). */
static int dev_mac(const struct hw *h, const unsigned char *set, const char *path,
		   unsigned char mac[6])
{
	char s[32];
	long n;

	if (set) {
		memcpy(mac, set, 6);
		return 0;
	}
	n = h->read_file(h->ctx, path, s, sizeof(s) - 1);
	if (n < 17)
		return -1;
	s[17] = 0;
	return parse_mac(s, mac);
}

/* Init_rg_api's control-packet ACLs (2IY3 libmib: 37474
 * assign_loopback_detect_to_high_queue, 37484 RTK_RG_Control_Packet_
 * Ingress_ACL_Rule_set 2f408, 37494 ..._Egress_ACL_Rule_set 2d0bc).
 * Every one is action QoS: it sets the internal priority (7) or a share
 * meter, and none traps, drops or permits. odi adds, byte for byte and
 * in stock's order, the ones whose packets exist on this bridge: ARP
 * to the stick (its MAC, broadcast) from the LAN port, DHCP, DHCPv6
 * (metered, then priority), the IPv6 solicited-node and all-nodes
 * multicast from the PON, PPPoE discovery and session from the LAN and
 * PON ports, and ARP the CPU sends. The rest match packets nothing here
 * sends or receives; docs/ymod-management.md ("Control-packet ACLs")
 * lists each with the reason. */
#define RG_ACL_LAN (1u << RT_PORT_LAN)
#define RG_ACL_PON (1u << RT_PORT_PON) /* RG_get_wan_phyPortMask */
#define RG_ACL_CPU 0x8u
#define RG_ACL_WEIGHT 400
/* the DHCPv6 rules' share meter: rtk_rg_shareMeter_set(14, 80, 1)
 * (apply.h, the meter map) */
#define RG_ACL_METER METER_ACL
#define RG_ACL_METER_RATE 80

static int acl_add(const struct hw *h, FILE *o, const char *what, const struct rt_rg_acl *a)
{
	uint8_t buf[RT_BUF_MAX];
	char e[48];
	int rc;

	rt_enc_rg_acl(buf, a);
	if (!(rc = rt_do_rg(&h->rt, RT_RG_ACL_ADD, buf)))
		return 0;
	fprintf(o, "odi init:   rtk_rg_aclFilterAndQos_add (%s) failed: %s\n", what,
		rt_strerr(rc, e, sizeof(e)));
	return 1;
}

/* The fields every stock rule shares: QoS, priority 7, weight 400. */
static void acl_prio(struct rt_rg_acl *a, uint32_t hi, uint32_t lo, uint32_t ports)
{
	memset(a, 0, sizeof(*a));
	a->fields_hi = hi;
	a->fields_lo = lo;
	a->weight = RG_ACL_WEIGHT;
	a->port_mask = ports;
	a->action = RT_ACL_QOS;
	a->qos_actions = RT_ACL_QOS_PRIORITY;
	a->priority = 7;
}

static void acl_eth(struct rt_rg_acl *a, uint32_t hi, uint32_t ports, uint32_t type)
{
	acl_prio(a, hi, RT_ACL_F_INGRESS_PORT | RT_ACL_F_ETHERTYPE, ports);
	a->ethertype = type;
	a->ethertype_mask = 0xffff;
}

/* DHCPv6 between ports sport and dport (546 client, 547 server); the
 * metered pair has the meter in place of the priority. */
static void acl_dhcp6(struct rt_rg_acl *a, uint16_t sport, uint16_t dport, int metered)
{
	acl_prio(a, RT_ACL_FH_IPV6_TAGIF,
		 RT_ACL_F_INGRESS_PORT | RT_ACL_F_ETHERTYPE | RT_ACL_F_SPORT | RT_ACL_F_DPORT,
		 RG_ACL_LAN | RG_ACL_PON);
	a->ethertype = 0x86dd;
	a->sport_lo = a->sport_hi = sport;
	a->dport_lo = a->dport_hi = dport;
	a->ipv6_tagif = 1;
	if (metered) {
		a->qos_actions = RT_ACL_QOS_SHARE_METER;
		a->share_meter = RG_ACL_METER;
		a->priority = 0;
	}
}

/* ICMPv6 to an IPv6 destination with its mask, from the PON: stock
 * libmib sets the destination and IPv6 bits (0x90, 2IY3 2ee5c), then
 * INGRESS_L4_ICMPV6 (0x100, 2ee7c), so only ICMPv6 (neighbour
 * discovery) to these groups is prioritised, not all IPv6 to them. */
static void acl_dip6(struct rt_rg_acl *a, const uint8_t dip[16], const uint8_t mask[16])
{
	acl_prio(a, RT_ACL_FH_DIP6 | RT_ACL_FH_IPV6_TAGIF | RT_ACL_FH_ICMPV6, RT_ACL_F_INGRESS_PORT,
		 RG_ACL_PON);
	memcpy(a->dip6, dip, 16);
	memcpy(a->dip6_mask, mask, 16);
	a->ipv6_tagif = 1;
}

static int step_rg_acls(const struct hw *h, FILE *o, const unsigned char *macp)
{
	static const uint8_t bcast[6] = { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff };
	/* ff02::1:ff00:0/104 and ff02::1/128 (2IY3 libmib 44580, 44550) */
	static const uint8_t sn[16] = { 0xff, 0x02, [11] = 1, [12] = 0xff };
	static const uint8_t sn_mask[16] = { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
					     0xff, 0xff, 0xff, 0xff, 0xff, 0xff };
	static const uint8_t all[16] = { 0xff, 0x02, [15] = 1 };
	static const uint8_t all_mask[16] = { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
					      0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff };
	struct rt_rg_acl a;
	uint8_t buf[RT_BUF_MAX];
	unsigned char mac[6];
	char e[48];
	int rc, fails = 0;

	/* ingress: ARP from the LAN port to the stick's MAC, then to
	 * broadcast (stock: ELAN_MAC_ADDR; odi: br0's, as it will be) */
	acl_eth(&a, 0, RG_ACL_LAN, 0x0806);
	a.fields_lo |= RT_ACL_F_DMAC;
	memcpy(a.dmac_mask, bcast, 6);
	if (dev_mac(h, macp, "/sys/class/net/eth0/address", mac)) {
		fprintf(o, "odi init:   eth0's MAC unknown: ARP to the stick not prioritised; "
			   "failed\n");
		fails++;
	} else {
		memcpy(a.dmac, mac, 6);
		fails += acl_add(h, o, "ARP to the stick", &a);
	}
	memcpy(a.dmac, bcast, 6);
	fails += acl_add(h, o, "ARP broadcast", &a);
	/* DHCP, IPv4 UDP: stock sets the source-port bit with 67..68 in the
	 * destination range (2f8c4..), so the rule matches source port 0;
	 * kept as stock has it */
	acl_prio(&a, RT_ACL_FH_IPV4_TAGIF, RT_ACL_F_INGRESS_PORT | RT_ACL_F_UDP | RT_ACL_F_SPORT,
		 RG_ACL_LAN | RG_ACL_PON);
	a.dport_lo = 67;
	a.dport_hi = 68;
	a.ipv4_tagif = 1;
	fails += acl_add(h, o, "DHCP", &a);
	/* DHCPv6 server to client and back: metered, then priority 7 */
	rt_enc_rg_meter(buf, RG_ACL_METER, RG_ACL_METER_RATE, 1);
	if ((rc = rt_do_set(&h->rt, RT_RG_METER_SET, buf))) {
		fprintf(o, "odi init:   rtk_rg_shareMeter_set %d failed: %s\n", RG_ACL_METER,
			rt_strerr(rc, e, sizeof(e)));
		fails++;
	}
	acl_dhcp6(&a, 547, 546, 1);
	fails += acl_add(h, o, "DHCPv6 to the client, metered", &a);
	acl_dhcp6(&a, 546, 547, 1);
	fails += acl_add(h, o, "DHCPv6 to the server, metered", &a);
	acl_dhcp6(&a, 547, 546, 0);
	fails += acl_add(h, o, "DHCPv6 to the client", &a);
	acl_dhcp6(&a, 546, 547, 0);
	fails += acl_add(h, o, "DHCPv6 to the server", &a);
	/* neighbour discovery from the PON: ICMPv6 to the solicited-node
	 * and all-nodes groups */
	acl_dip6(&a, sn, sn_mask);
	fails += acl_add(h, o, "ICMPv6 to solicited-node multicast", &a);
	acl_dip6(&a, all, all_mask);
	fails += acl_add(h, o, "ICMPv6 to all-nodes", &a);
	/* PPPoE discovery, then session (stock also sets the IPv4 and IPv6
	 * tagif bits with both values 0: not IP) */
	acl_eth(&a, 0, RG_ACL_LAN | RG_ACL_PON, 0x8863);
	fails += acl_add(h, o, "PPPoE discovery", &a);
	acl_eth(&a, RT_ACL_FH_IPV4_TAGIF | RT_ACL_FH_IPV6_TAGIF, RG_ACL_LAN | RG_ACL_PON, 0x8864);
	fails += acl_add(h, o, "PPPoE session", &a);
	/* egress: ARP the CPU sends */
	acl_eth(&a, 0, RG_ACL_CPU, 0x0806);
	fails += acl_add(h, o, "ARP from the stick", &a);
	return fails != 0;
}

/* Stock Init_RG_ELan's VLAN: it writes LAN_VLAN_ID1 = 4009 into the MIB
 * and into the interface on every boot (2IY3 367cc, 36aa0, 36ac0). The
 * host port is an untagged member. It is not private to RG: in bridge
 * mode pf_rg's omci_MaintainVlanTable adds the PON port to every VLAN
 * RG already has, 4009 too (it skips only 4002 and 4008). */
#define RG_LAN_VLAN RT_RG_LAN_VLAN
/* The LAN (host) port, plus 0x18 (CPU port 3 and port 4) as stock adds
 * them (36b20). Untagged: the LAN port and, as stock leaves it, the CPU
 * port. Startup calls Init_RG_ELan(0, 0) (402420), then on every normal
 * boot Init_RG_ELan(1, 1) (402d1c), which deletes the interfaces and
 * adds them again with the CPU port untagged too (36b30). On
 * management.vlan nothing is untagged: br0.<vid> needs the tag. */
#define RG_LAN_PORTS (1u << RT_PORT_LAN)
#define RG_EXTRA_PORTS 0x18u
#define RG_UNTAG_PORTS (RG_LAN_PORTS | RG_ACL_CPU)
/* management.address and up to 4 extra addresses */
#define RG_LAN_MAX 5

/* Once the OLT has given it rules, pf_rg.ko has written nearly every VID
 * with rtk_rg_cvlan_add, 4009 too, and lanInterface_add refuses a VLAN so
 * written. An interface_del deletes its VLAN with it, so an address
 * changes live on the VLAN it is on; with no interface on 4009 (the first
 * extra address beside a management.vlan) pf_rg's 4009 is in the way.
 * free4009: no LAN interface is on 4009, so what pf_rg wrote there can go
 * first, as an interface_del there does. Never another VID: it may be the
 * service's, which is why management.vlan waits for a boot, where the
 * interface comes before pf_rg's rules. */
static int rg_lan_add(const struct hw *h, FILE *o, const char *pfx, const unsigned char mac[6],
		      const char *cidr, int vlan, int free4009, int32_t *idx, int *n)
{
	struct rt_rg_lan c;
	uint8_t buf[RT_BUF_MAX];
	unsigned long a;
	int32_t got;
	char e[48];
	int p, rc, i, dup = 0;

	if (parse_cidr(cidr, &a, &p)) {
		fprintf(o, "%sRG LAN interface for %s: not an address; failed\n", pfx, cidr);
		return 1;
	}
	memset(&c, 0, sizeof(c));
	/* LAN_IP_VERSION1 = 2 (v4 and v6) as stock; with no IPv6 address
	 * the v6 fields stay 0 */
	c.ip_version = 2;
	memcpy(c.gmac, mac, 6);
	c.ip = (uint32_t)a;
	c.mask = p ? (uint32_t)(0xffffffffu << (32 - p)) : 0;
	c.port_mask = RG_LAN_PORTS | RG_EXTRA_PORTS;
	c.untag_mask = vlan ? 0 : RG_UNTAG_PORTS;
	c.vlan = vlan ? (uint32_t)vlan : RG_LAN_VLAN;
	c.vlan_pri = -1;
	c.mtu = 1500;
	rt_enc_rg_lan(buf, &c, -1);
	rc = rt_do_rg(&h->rt, RT_RG_LAN_ADD, buf);
	if (rc == RT_RG_ERR_USED_BY_CVLAN && !vlan && free4009) {
		rt_enc_rg_cvlan_del(buf, RG_LAN_VLAN);
		if ((rc = rt_do_set(&h->rt, RT_RG_CVLAN_DEL, buf))) {
			fprintf(o, "%srtk_rg_cvlan_del %d failed: %s\n", pfx, RG_LAN_VLAN,
				rt_strerr(rc, e, sizeof(e)));
			return 1;
		}
		rt_enc_rg_lan(buf, &c, -1);
		rc = rt_do_rg(&h->rt, RT_RG_LAN_ADD, buf);
	}
	if (rc) {
		fprintf(o, "%srtk_rg_lanInterface_add %s vlan %u failed: %s\n", pfx, cidr, c.vlan,
			rt_strerr(rc, e, sizeof(e)));
		return 1;
	}
	/* RG answers an add that matches a live interface in everything but
	 * the address (IP version, MAC, ports, VLAN, priority, IVL) with
	 * that interface's index, the address added to it as another
	 * subnet; one interface_del of the index removes every subnet. So
	 * an index is recorded once. */
	got = rt_dec_rg_lan_idx(buf);
	for (i = 0; i < *n; i++)
		dup |= idx[i] == got;
	if (!dup)
		idx[(*n)++] = got;
	fprintf(o, "%sRG LAN interface %d: %s, vlan %u, %s%s\n", pfx, (int)got, cidr, c.vlan,
		vlan ? "tagged on the host port" : "untagged on the host port",
		dup ? ", another subnet" : "");
	return 0;
}

/* The indices in P_RGLAN, one per line (stock: /var/rg_lan_inf_idx). */
static int rg_lan_load(int32_t *idx, int cap)
{
	char line[32];
	FILE *f = fopen(odi_path(P_RGLAN), "r");
	int n = 0;

	if (!f)
		return 0;
	while (n < cap && fgets(line, sizeof(line), f))
		if (line[0] >= '0' && line[0] <= '9')
			idx[n++] = (int32_t)str_num(line, 0, INT32_MAX);
	fclose(f);
	return n;
}

static int rg_lan_save(const int32_t *idx, int n)
{
	char t[RG_LAN_MAX * 2 * 12];
	size_t o = 0;
	int i;

	if (!n)
		return unlink(odi_path(P_RGLAN)) < 0 && errno != ENOENT ? -1 : 0;
	for (i = 0; i < n; i++)
		o += (size_t)snprintf(t + o, sizeof(t) - o, "%d\n", (int)idx[i]);
	return atomic_write(odi_path(P_RGLAN), t, o) < 0 ? -1 : 0;
}

/* Stock startup -> Init_RG_ELan (402420), which first deletes the LAN
 * interfaces an earlier call added (RG_Del_All_LAN_Interfaces, libmib
 * 334f0: rtk_rg_interface_del for each index in /var/rg_lan_inf_idx),
 * then adds one, LAN_IP_ADDR, and records its index. odi does the same
 * with P_RGLAN, and adds one interface for every address that must
 * reach the CPU: management.address (tagged on management.vlan if that
 * is set, else untagged), then each of management.extra_addresses,
 * untagged. A second subnet on a VLAN goes in with replace_subnet 0,
 * which diag's help calls "add new subnet": RG adds it to the interface
 * already on that VLAN and answers that interface's index, and deleting
 * the index removes every subnet on it, so the list holds each index
 * once (a second delete of an index answers RT_ERR_RG_INVALID_PARAM).
 * An interface whose delete fails stays recorded, so the next call
 * tries it again. */
static int rg_lan_set(const struct hw *h, const struct cfg *c, int vlan, const unsigned char *macp,
		      const char *pfx, FILE *o)
{
	/* now[i] is written before it is read: n counts what is set */
	int32_t old[RG_LAN_MAX * 2], now[RG_LAN_MAX * 2] = { 0 };
	uint8_t buf[RT_BUF_MAX];
	unsigned char mac[6];
	char e[48];
	int k = K("management.extra_addresses"), nold = rg_lan_load(old, RG_LAN_MAX * 2), n = 0;
	int fails = 0, i, rc, free4009;
	unsigned x;

	for (i = 0; i < nold; i++) {
		rt_enc_rg_intf_del(buf, old[i]);
		if ((rc = rt_do_set(&h->rt, RT_RG_INTF_DEL, buf))) {
			fprintf(o, "%srtk_rg_interface_del %d failed: %s\n", pfx, (int)old[i],
				rt_strerr(rc, e, sizeof(e)));
			if (n < RG_LAN_MAX)
				now[n++] = old[i];
			fails++;
		} else {
			fprintf(o, "%sRG LAN interface %d deleted\n", pfx, (int)old[i]);
		}
	}
	free4009 = !fails;
	if (dev_mac(h, macp, "/sys/class/net/br0/address", mac)) {
		fprintf(o, "%sbr0's MAC unknown: RG LAN interface not added; failed\n", pfx);
		fails++;
	} else {
		fails += rg_lan_add(h, o, pfx, mac, cfg_str(c, K("management.address")), vlan,
				    free4009, now, &n);
		for (x = 0; x < cfg_list_n(c, k); x++)
			fails += rg_lan_add(h, o, pfx, mac, cfg_list_item(c, k, x), 0,
					    free4009 && vlan && !x, now, &n);
	}
	if (rg_lan_save(now, n)) {
		fprintf(o, "%s%s: %s\n", pfx, odi_path(P_RGLAN), strerror(errno));
		fails++;
	}
	return fails;
}

/* What a LAN interface's delete and add take from the host port once
 * pf_rg.ko has the OLT's rules (2IY3 kernel; pf_rg writes neither back
 * before the rules change again):
 * - the PON port's membership of the interface's VLAN. The delete clears
 *   the VLAN's entry and the add makes it with RG_LAN_PORTS |
 *   RG_EXTRA_PORTS, without the PON port pf_rg had added. Untagged
 *   frames from the host are on that VLAN when an OLT rule takes them.
 * - the LAN port's PVID. RG sets it, and the CPU port's, to the
 *   interface's VLAN (802064d0). pf_rg starts from the CPU port's and
 *   moves it to an OLT rule's VID, so only one that differs from the CPU
 *   port's is put back: the other is RG's own choice.
 * Also after a failed add, so that a rollback, which comes through here
 * again, starts from the same PVID. */
int rg_lan_apply(const struct hw *h, const struct cfg *c, int vlan, const char *pfx, FILE *o)
{
	const int vids[2] = { vlan ? vlan : RG_LAN_VLAN, RG_LAN_VLAN };
	int nv = vlan && cfg_list_n(c, K("management.extra_addresses")) ? 2 : 1;
	uint32_t lan, cpu;
	int fails, rc, i;
	char e[48];

	if ((rc = rt_pvid_get(&h->rt.ro, RT_PORT_LAN, &lan)) ||
	    (rc = rt_pvid_get(&h->rt.ro, RT_PORT_CPU, &cpu))) {
		fprintf(o, "%sPVID not read: %s; RG LAN interfaces left alone; failed\n", pfx,
			rt_strerr(rc, e, sizeof(e)));
		return 1;
	}
	fails = rg_lan_set(h, c, vlan, NULL, pfx, o);
	for (i = 0; i < nv; i++) {
		rc = rt_rg_cvlan_join(&h->rt, vids[i], 1u << RT_PORT_PON);
		/* no such VLAN: its add failed, and said so */
		if (!rc || rc == RT_RG_ERR_NO_VLAN)
			continue;
		fprintf(o, "%sPON port not added to VLAN %d: %s\n", pfx, vids[i],
			rt_strerr(rc, e, sizeof(e)));
		fails++;
	}
	if (lan != cpu && (rc = rt_pvid_set(&h->rt, RT_PORT_LAN, lan))) {
		fprintf(o, "%sLAN port's PVID %u not put back: %s\n", pfx, lan,
			rt_strerr(rc, e, sizeof(e)));
		fails++;
	}
	return fails;
}

/* Stock startup -> RTK_RG_gatewayService_add (40243c; libmib 2dd2c):
 * ports 53, 123, 5060 and 67, type 1, so that RG hands their packets
 * to the kernel. odi registers the two its own clients use, DNS and
 * NTP; it runs no SIP and no DHCP. */
static int step_rg_gwsvc(const struct hw *h, FILE *o)
{
	static const unsigned ports[] = { 53, 123 };
	uint8_t buf[RT_BUF_MAX];
	char e[48];
	unsigned k;
	int rc, fails = 0;

	for (k = 0; k < sizeof(ports) / sizeof(ports[0]); k++) {
		rt_enc_rg_gwsvc(buf, ports[k], 1);
		if (!(rc = rt_do_rg(&h->rt, RT_RG_GWSVC_ADD, buf)))
			continue;
		fprintf(o, "odi init:   rtk_rg_gatewayServicePortRegister_add port %u failed: %s\n",
			ports[k], rt_strerr(rc, e, sizeof(e)));
		fails++;
	}
	return fails != 0;
}

/* The management trap: one RG ACL that sends frames from the LAN port
 * to br0's MAC to the protocol stack, whatever the VLAN pf_rg's
 * omci_MaintainVlanTable moves the port's untagged ingress to or the
 * meters the OLT's Dot1RateLimiter puts on it (0 kbps on a Calix line).
 * It matches only frames for the stick, so it takes nothing from the
 * PON. Its weight is above stock's control-packet rules (400). Action 4
 * (trap to the protocol stack) by default; 2 is the plain trap. Which
 * one reaches Linux only a stick can show, so the debug build reads it
 * from <config dir>/odi-debug/trap-action: "2", "4" or "off". ARP to
 * the stick is broadcast and does not match: RG hands ARP for a LAN
 * interface address to the stack itself (pin.h) once the LAN port's
 * broadcast meter lets it through. With the omci rate limiter and
 * libomci_mib patches mounted (rl_sync, lm_sync) that meter takes
 * max(CIR,PIR), not 0 kbps from a PIR-only limit, so the router needs
 * no static ARP entry. Only a boot whose odi init says one of those
 * patches is not mounted runs the stock limiter; on a Calix line that
 * leaves a 0-kbps broadcast meter that drops the router's ARP, and
 * only then does a static entry matter (docs/calix-axos.md). */
#define MGMT_TRAP_WEIGHT 500

int mgmt_trap_action(const char *path)
{
	char s[16];
	size_t n;
	FILE *f;

	if (!path || !(f = fopen(path, "r")))
		return RT_ACL_TRAP_TO_PS;
	n = fread(s, 1, sizeof(s) - 1, f);
	fclose(f);
	s[n] = 0;
	s[strcspn(s, " \t\r\n")] = 0;
	if (!strcmp(s, "2"))
		return RT_ACL_TRAP;
	if (!strcmp(s, "off"))
		return -1;
	return RT_ACL_TRAP_TO_PS;
}

static int trap_action(void)
{
#ifdef ODI_DEBUG
	char p[512];

	snprintf(p, sizeof(p), "%s/odi-debug/trap-action", odi_path(P_CFGDIR));
	return mgmt_trap_action(p);
#else
	return mgmt_trap_action(NULL);
#endif
}

static void trap_rule(struct rt_rg_acl *a, const unsigned char mac[6], int action)
{
	memset(a, 0, sizeof(*a));
	a->fields_lo = RT_ACL_F_INGRESS_PORT | RT_ACL_F_DMAC;
	a->weight = MGMT_TRAP_WEIGHT;
	a->port_mask = RG_ACL_LAN;
	memcpy(a->dmac, mac, 6);
	memset(a->dmac_mask, 0xff, 6);
	a->action = (uint32_t)action;
}

static int step_mgmt_trap(const struct hw *h, FILE *o, const unsigned char *macp)
{
	struct rt_rg_acl a;
	unsigned char mac[6];
	int act = trap_action();

	if (act < 0) {
		fprintf(o, "odi init:   management trap: off (odi-debug/trap-action)\n");
		return 0;
	}
	if (dev_mac(h, macp, "/sys/class/net/br0/address", mac)) {
		fprintf(o, "odi init:   br0's MAC unknown: management trap not added; failed\n");
		return 1;
	}
	trap_rule(&a, mac, act);
	if (acl_add(h, o, "management trap", &a))
		return 1;
	fprintf(o,
		"odi init:   management trap: LAN port -> %02x:%02x:%02x:%02x:%02x:%02x to the "
		"CPU (action %d)\n",
		mac[0], mac[1], mac[2], mac[3], mac[4], mac[5], act);
	return 0;
}

/* Whether RG's ACL table holds the rule (pin.c's walk). */
static int trap_present(const struct hw *h, const struct rt_rg_acl *want)
{
	return pin_rg_find(&h->rt.ro, want) >= 0;
}

#ifdef ODI_DEBUG
int mgmt_trap_present(const struct hw *h)
{
	struct rt_rg_acl a;
	unsigned char mac[6];
	int act = trap_action();

	if (act < 0 || dev_mac(h, NULL, "/sys/class/net/br0/address", mac))
		return -1;
	trap_rule(&a, mac, act);
	return trap_present(h, &a);
}
#endif

int mgmt_trap_check(const struct hw *h, FILE *o)
{
	struct rt_rg_acl a;
	unsigned char mac[6];
	int act = trap_action();

	if (act < 0)
		return 0;
	if (dev_mac(h, NULL, "/sys/class/net/br0/address", mac))
		return -1;
	trap_rule(&a, mac, act);
	if (trap_present(h, &a))
		return 0;
	fprintf(o, "odi daemon: the management trap is gone from RG; adding it again\n");
	return acl_add(h, o, "management trap", &a) ? -1 : 1;
}

/* Safe mode: root logs in over SSH with the image's safe passwd
 * (ODI_PASSWD_SAFE, BusyBox ash), mounted over ODI_PASSWD (yash): the
 * fewest programs between a broken boot and a shell. A failure is
 * counted and leaves yash, which works too. 0, or 1 when it failed. */
static int safe_login_shell(const struct hw *h, FILE *o)
{
	int rc = h->bind_mount(h->ctx, ODI_PASSWD_SAFE, ODI_PASSWD);

	if (rc) {
		fprintf(o, "odi init:   SAFE MODE: mounting %s over %s: %s; root's shell is unchanged\n",
			ODI_PASSWD_SAFE, ODI_PASSWD, strerror(-rc));
		return 1;
	}
	fprintf(o, "odi init:   SAFE MODE: %s mounted over %s: SSH logins get BusyBox ash\n",
		ODI_PASSWD_SAFE, ODI_PASSWD);
	return 0;
}

static int init_steps(const struct hw *h, FILE *o)
{
	struct cfg *c = &ca;
	struct omci_argv av;
	char e[200], why[128];
	unsigned char mac[6], *macp = NULL;
	int cfg_ok, safe = 0, r, vlan;
#ifdef ODI_DEBUG
	int skip_rg;
#endif

	init_fails = 0;
	init_told = 0;
	init_names[0] = 0;
	init_step = "start";

	setenv("PATH", "/bin:/sbin:/usr/bin:/usr/sbin:/etc/scripts", 0);
	if (ensure_dir(odi_path(P_RUNDIR)))
		return bad(o, odi_path(P_RUNDIR), errno);
	init_fails += step_guard(h, o);
#ifdef ODI_DEBUG
	init_fails += dbg_watchdog_early(h, o);
#endif

	cfg_ok = step_config_fs(h, o) == 0;
	init_fails += !cfg_ok;
#ifdef ODI_DEBUG
	if (!cfg_ok) {
		dbg_off();
	} else if (dbg_open()) {
		fprintf(o, "odi init:   debug: no persistent log this boot: %s\n", strerror(errno));
		dbg_off();
	}
#endif
	unlink(odi_path(P_SAFE));
	if (cfg_ok && (safe = safe_boot(o, why, sizeof(why)))) {
		fprintf(o, "odi init:   SAFE MODE: %s\n", why);
		fprintf(o,
			"odi init:   SAFE MODE: odi.toml is not used: built-in defaults, the baked "
			"SSH keys, no omci_app; fix the config and run odi system safe-mode off\n");
		if (safe_mark(why))
			init_fails += bad(o, odi_path(P_SAFE), errno);
	}
	/* before omci_app and the daemons: their lines carry this time */
	STEP(o, "clock");
	init_fails += clock_restore(h, o);
	init_fails += step_config(h, o, cfg_ok, safe, c);
	/* before the shells, the daemon's syslog and SNMP */
	STEP(o, "host name");
	init_fails += apply_hostname(c, h, o) != 0;
	guard_configure((unsigned)cfg_int(c, K("system.trial_timeout")),
			(int)cfg_int(c, K("system.trial_omci")), (int)cfg_int(c, K("ssh.port")));

	STEP(o, "host SerDes");
	init_fails += step_host_sds(h, c, o);
	/* stock runlansds.sh's next line (2IY3; the 2C3 has no such entry).
	 * 1 starts the kernel's SFP emulation thread, 0 stops it (8018d68c):
	 * the host's EEPROM and DDM. sfpapp, which stock
	 * starts next, only handles the host's in-band LOID set, factory
	 * reset and LOID auth status query, and stays out; odi daemon takes
	 * its user app 5 (pass_sfp_app). */
	init_fails += wproc(h, o, "/proc/lan_sds/sfp_app", "1");

	/* RG and the OMCI driver, in stock's order: rc3's initRGapi
	 * (Init_rg_api: 371fc flood2CPU, 37358 initParam_set, 373c4
	 * port_range, 37428 proc_to_pipe, 37448 storm control, 37474..
	 * 37494 the control-packet ACLs), then
	 * insdrv.sh (omcidrv.ko, pf_rg.ko). */
	STEP(o, "RG and OMCI driver");
#ifdef ODI_DEBUG
	skip_rg = dbg_skip_rg();
#endif
	/* br0's MAC, which the first ACL matches: identity.mac, or with
	 * auto the stock XML's ELAN_MAC_ADDR, else the kernel's */
	if (!strcmp(cfg_str(c, K("identity.mac")), "auto")) {
		static struct xmlvals x;
		char m17[18];

		memset(&x, 0, sizeof(x));
		if (xml_read_file(odi_path(P_XML_HS), &x, e, sizeof(e)) == 0 && x.found[X_MAC] &&
		    !mac_from_hex12(x.v[X_MAC], m17, sizeof(m17)) && !parse_mac(m17, mac))
			macp = mac;
	} else if (!parse_mac(cfg_str(c, K("identity.mac")), mac)) {
		macp = mac;
	}
#ifdef ODI_DEBUG
	/* Debug build: odi-debug/skip-rg boots without RG, to test it: no
	 * /proc/rg writes, no RG calls (initParam_set, the control-packet
	 * ACLs and their share meter here; the LAN interface, the gateway
	 * service ports, the management trap and the learning limit below,
	 * and the daemon's trap check), no pf_rg.ko. Storm control is the
	 * switch's. */
	if (skip_rg) {
		fprintf(
		    o,
		    "odi init:   debug: skip-rg: no /proc/rg writes, no RG calls, no pf_rg.ko\n");
		init_fails += apply_storm(c, &h->rt, o) != 0;
		if ((r = h->insmod(h->ctx, ODI_MODDIR "/omcidrv.ko")))
			init_fails += bad(o, "insmod omcidrv.ko", r);
		goto rg_done;
	}
#endif
	init_fails += wproc(h, o, "/proc/rg/layer2LookupMissFlood2CPU", "1");
	init_fails += step_rg_init(h, o);
	init_fails += wproc(h, o, "/proc/rg/port_range_used_by_ps", "10000 12000");
	init_fails += wproc(h, o, "/proc/rg/proc_to_pipe", "1");
	init_fails += apply_storm(c, &h->rt, o) != 0;
	init_fails += step_rg_acls(h, o, macp);
	if ((r = h->insmod(h->ctx, ODI_MODDIR "/omcidrv.ko")))
		init_fails += bad(o, "insmod omcidrv.ko", r);
	/* the patched copy (extvlan.h), but the stock module in safe mode */
	if (!safe)
		init_fails += rg_sync(h, "odi init:   ", o) != 0;
	if ((r = h->insmod(h->ctx, ODI_MODDIR "/pf_rg.ko")))
		init_fails += bad(o, "insmod pf_rg.ko", r);
#ifdef ODI_DEBUG
rg_done:
#endif

	/* Management, in stock startup's order: br0 with eth0.2 and its
	 * MAC (402088..402294), dev_port_mapping (4022f8), the RG LAN
	 * interface (402420), the gateway service ports (40243c), then the
	 * address on br0 (4024a0). */
	STEP(o, "management");
	vlan = (int)cfg_int(c, K("management.vlan"));
	/* br0's MAC onto eth0.2 first, before it joins br0. Linux 2.6.30's
	 * bridge passes a unicast frame up to br0 only when its forwarding
	 * database has a local entry for the destination, and local entries
	 * come from the ports' own MACs alone (br_add_if); a MAC set on br0
	 * itself gets none. eth0.2 otherwise keeps the driver's placeholder
	 * MAC, so unicast to br0's MAC (ping, SSH) is flooded back out of
	 * the bridge, never received; broadcasts still are. A failure is
	 * counted and the bridge still made: broadcasts and the trap work. */
	if (macp) {
		if (h->set_mac(h->ctx, "eth0.2", macp, e, sizeof(e))) {
			fprintf(o, "odi init:   eth0.2's MAC: %s; failed\n", e);
			init_fails++;
		} else {
			fprintf(o,
				"odi init:   eth0.2's MAC %02x:%02x:%02x:%02x:%02x:%02x (br0's, so "
				"the bridge receives unicast to it)\n",
				macp[0], macp[1], macp[2], macp[3], macp[4], macp[5]);
		}
	}
	if (h->bridge(h->ctx, "br0", "eth0.2", macp, e, sizeof(e))) {
		fprintf(o, "odi init:   br0: %s\n", e);
		init_fails++;
	} else {
		init_fails += wproc(h, o, "/sys/class/net/br0/bridge/forward_delay", "0");
		/* stock startup 4022a0..4022f8: "/bin/echo %d %s >" it with
		 * RG_get_lan_phyPortId(0) (LAN port 0) and ELANVIF[0], libmib's
		 * "eth0.2". libmib's "%d nas0" write is the WAN connection
		 * start's (21dac), and odi makes no WAN interface. */
		init_fails += wproc(h, o, "/proc/rtl8686gmac/dev_port_mapping", "0 eth0.2");
#ifdef ODI_DEBUG
		if (!skip_rg)
#endif
		{
			init_fails += rg_lan_set(h, c, vlan, macp, "odi init:   ", o);
			init_fails += step_rg_gwsvc(h, o);
			init_fails += step_mgmt_trap(h, o, macp);
		}
		init_fails += apply_mgmt(cfg_defaults(), c, vlan, h, o) != 0;
	}
	/* stock startup 402e94..402ecc writes "0" here; boa's "echo 3 >
	 * /proc/power_flag" is the first thing its firmware upload handler
	 * does (431428), not part of the start */
	init_fails += wproc(h, o, "/proc/power_flag", "0");

	STEP(o, "switch");
	init_fails += apply_maxframe(c, &h->rt, o) != 0;
#ifdef ODI_DEBUG
	if (!skip_rg) /* the learning limit is RG's */
#endif
		init_fails += apply_l2(NULL, c, &h->rt, o) != 0;
	/* the host MAC as the SerDes mode above set it, for host.* auto
	 * (apply.h); only touched when configured */
	init_fails += port_snapshot(&h->rt.ro, o) != 0;
	if (port_forced(c))
		init_fails += apply_port(c, &h->rt, o) != 0;

	STEP(o, "OMCI");
	init_fails += apply_omci_files(c, h, o) != 0;
	if (!safe)
		init_fails +=
		    (ev_sync(c, h, "odi init:   ", o) != 0) + (rl_sync(h, "odi init:   ", o) != 0) +
		    (lm_sync(h, "odi init:   ", o) != 0) + (oa_sync(h, "odi init:   ", o) != 0);
	if (!*cfg_str(c, K("identity.gpon_sn"))) {
		step_end();
		init_step = INIT_NOID; /* no failure that a reboot mends */
	}
	if (safe) {
		fprintf(o, "odi init:   SAFE MODE: omci_app not started\n");
	} else if (omci_build_argv(c, &av, e, sizeof(e))) {
		fprintf(o, "odi init:   omci_app not started: %s\n", e);
		init_fails++;
	} else if (h->omci_restart(h->ctx, av.argv, e, sizeof(e))) {
		fprintf(o, "odi init:   omci_app: %s\n", e);
		init_fails++;
	} else {
		fprintf(o, "odi init:   omci_app started\n");
	}
	init_fails += step_pon_led(h, o);
	init_fails += step_laser_pins(h, o);
	init_fails += step_lookup_miss(h, o);

	STEP(o, "SSH");
	init_fails += apply_sshkeys(c, o) != 0;
	if (safe)
		init_fails += safe_login_shell(h, o);
	if (!exists(P_HOSTKEY)) {
		char *argv[] = { exec_arg(ODI_DROPBEARKEY),     exec_arg("-t"),
				 exec_arg("ed25519"),           exec_arg("-f"),
				 exec_arg(odi_path(P_HOSTKEY)), NULL };

		if ((r = h->run(h->ctx, argv)) != 0) {
			fprintf(o, "odi init:   dropbearkey failed (%d)\n", r);
			init_fails++;
		}
	}

	/* Last, after the guard: until this write a hang is the hardware
	 * watchdog's, which U-Boot arms for a trial boot. The 2IY3's kernel
	 * never touches it before the write (its module init, 806c9dcc, only
	 * makes the /proc files), so nothing kicks it either and leaving the
	 * flag alone would reset a healthy trial. 1 starts the thread that
	 * kicks it (8000a264); 0 clears its enable bit (8000a2a8..8000a2c4),
	 * which is safe with no thread running (80009d44). */
	STEP(o, "watchdog");
	init_fails += wproc(h, o, "/proc/watchdog/watchdog_flag",
			    cfg_int(c, K("system.watchdog")) ? "1" : "0");
	step_end();
	fprintf(o, "odi init: done, %d failure%s\n", init_fails, init_fails == 1 ? "" : "s");
	return init_fails;
}

/* odi init's output goes to the console and, line by line, to the
 * kernel log, where odi daemon finds it (the daemon starts after).
 * The stream's buffer is ours (tee_io): glibc formats into it and hands
 * tee_write exactly the bytes it wrote. With glibc's own malloc'd
 * buffer MemorySanitizer cannot see those writes (libc is not
 * instrumented) and reports every byte as uninitialised; the format
 * arguments are still checked by its printf interceptors. */
static FILE *tee_out;
static char tee_io[1024];
static char tee_buf[480];
static size_t tee_n;

static ssize_t tee_write(void *c, const char *b, size_t n)
{
	size_t k;

	(void)c;
	fwrite(b, 1, n, tee_out);
	for (k = 0; k < n; k++) {
		if (b[k] != '\n' && tee_n < sizeof(tee_buf) - 1) {
			tee_buf[tee_n++] = b[k];
			continue;
		}
		tee_buf[tee_n] = 0;
#ifdef ODI_DEBUG
		dbg_init_line(tee_buf);
#endif
		kmsg_line(strstr(tee_buf, "SAFE MODE")                           ? 2
			  : strstr(tee_buf, "failed") || strstr(tee_buf, "NOT ") ? 3
										 : 6,
			  "%s", tee_buf);
		tee_n = 0;
		if (b[k] != '\n')
			tee_buf[tee_n++] = b[k];
	}
	return (ssize_t)n;
}

int odi_init(const struct hw *h, FILE *out)
{
	cookie_io_functions_t io = { NULL, tee_write, NULL, NULL };
	FILE *o;
	int fails;

	tee_out = out;
	tee_n = 0;
	if (!(o = fopencookie(NULL, "w", io)))
		o = out;
	else
		setvbuf(o, tee_io, _IOLBF, sizeof(tee_io));
	fails = init_steps(h, o);
	/* The guard reboots a trial boot at once for any failure. */
	fflush(o);
	fflush(out);
#ifdef ODI_DEBUG
	/* before the guard hears it: a failure makes it reboot at once */
	dbg_note("debug: odi init finished: init-done %d (%d failures)", fails, fails);
#endif
	guard_init_done(fails, init_names);
	if (o != out)
		fclose(o);
	return fails;
}

int odi_sshd(const struct hw *h)
{
	char port[8];
	char *argv[] = { exec_arg(ODI_DROPBEAR),
			 exec_arg("-F"),
			 exec_arg("-E"),
			 exec_arg("-s"),
			 exec_arg("-p"),
			 port,
			 exec_arg("-r"),
			 exec_arg(odi_path(P_HOSTKEY)),
			 NULL };
	int k;

	(void)h;
	if (load_running(&ca)) /* ssh.port is reboot-class */
		cfg_init(&ca);
	snprintf(port, sizeof(port), "%lld", cfg_int(&ca, K("ssh.port")));
	if (getenv("ODI_SSHD_DRYRUN")) {
		for (k = 0; argv[k]; k++)
			printf("%s%s", k ? " " : "", argv[k]);
		printf("\n");
		return 0;
	}
	execv(argv[0], argv);
	return err1("%s: %s", argv[0], strerror(errno));
}
