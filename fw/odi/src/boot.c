/* `odi init` and `odi sshd`; see boot.h. The order follows
 * docs/design/boot.md, "New boot sequence". Everything here runs
 * once per boot, in one process: no shell, no busybox applet per step. */
#include "boot.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "apply.h"
#include "board.h"
#include "clock.h"
#include "guard.h"
#include "ctl.h"
#include "datapath.h"
#include "dbg.h"
#include "import.h"
#include "logd.h"
#include "omci.h"
#include "reg.h"
#include "safe.h"
#include "sds.h"
#include "tool.h"
#include "util.h"

#define WATCHDOG_FLAG "/proc/watchdog/watchdog_flag"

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

void init_step_start(FILE *o, const char *name)
{
	step_end();
	init_step = name;
	fprintf(o, "odi init: %s\n", init_step);
}

int init_bad(FILE *o, const char *what, int rc)
{
	fprintf(o, "odi init:   %s failed: %s\n", what, strerror(rc < 0 ? -rc : rc));
	return 1;
}

/* The OMCI module's init allocates the GPON driver's state with kmalloc and
 * zeroes its counters one by one, but not the three of the us-omci group, which
 * rtk_gponapp_omci_tx counts in (2IY3 kernel 801836c4, 8018a3dc..8018a400,
 * 80185328; 2C3 the same, 8017ecec.., 80179c38): they start from what was in
 * that memory. The get clears them, and nothing has been sent yet. */
void init_omci_ctr(const struct hw *h, FILE *o)
{
	uint8_t b[RT_BUF_MAX];
	char e[48];
	int rc;

	rt_enc_gpon_ctr(b, RT_GPON_US_OMCI);
	if ((rc = rt_do_get(&h->rt.ro, RT_GPON_CTR_GET, b)))
		fprintf(o, "odi init:   the us-omci counters not cleared: %s\n",
			rt_strerr(rc, e, sizeof(e)));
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

	init_step_start(o, INIT_CFGFS);
	unlink(odi_path(P_CFGFAIL));
	if (m < 0) {
		fprintf(o, "odi init:   no \"config\" partition in /proc/mtd\n");
	} else {
		snprintf(dev, sizeof(dev), "/dev/mtdblock%d", m);
		if ((rc = ensure_dir(odi_path(P_CFGDIR)) ? -errno : 0) == 0)
			rc = h->mount(h->ctx, dev, odi_path(P_CFGDIR), "jffs2");
		if (!rc)
			return 0;
		init_bad(o, "mounting the config partition", rc);
	}
	fprintf(o, "odi init:   NOT formatting it; running on built-in defaults, SSH stays up\n");
	atomic_write(odi_path(P_CFGFAIL), "1\n", 2);
	return 1;
}

/* What an odi.toml written by an older odi may hold, said once at boot
 * so the rest of it still runs. Keys this odi no longer has load as
 * unknown keys: kept in the file, ignored, listed by `odi config show`.
 * A management.vlan this odi refuses (a reserved one: on the 2IY3 RG's
 * LAN interface add fails there, so management never came up on it)
 * would otherwise fail validation and drop the whole file,
 * management.address with it; this boot runs management untagged
 * instead. odi.toml keeps the VLAN until the next `odi config save`,
 * which writes what runs. */
static void stale_keys(struct cfg *c, FILE *o)
{
	long long vid = cfg_int(c, K("management.vlan"));
	const char *use = mgmt_vlan_reserved(vid);
	int i;

	for (i = 0; i < c->nunk; i++)
		fprintf(o, "odi init:   odi.toml: unknown key %s, ignored (kept in the file)\n",
			c->unk[i].path);
	if (use) {
		fprintf(o,
			"odi init:   odi.toml: management.vlan %lld is reserved (%s); management "
			"runs untagged "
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

	init_step_start(o, "config");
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

int init_wproc(const struct hw *h, FILE *o, const char *path, const char *val)
{
	int rc = h->write_proc(h->ctx, path, val);

	if (rc)
		return init_bad(o, path, rc);
	return 0;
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
		fails += init_bad(o, odi_path(P_SDSST), errno);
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
	static const char flag[] = WATCHDOG_FLAG;
	char was[16];
	long n = h->read_file(h->ctx, flag, was, sizeof(was) - 1);

	if (n <= 0 || n >= (long)sizeof(was)) {
		snprintf(was, sizeof(was), "unreadable");
	} else {
		was[n] = 0;
		was[strcspn(was, "\n")] = 0;
	}
	fprintf(o, "odi init:   debug: %s was %s; set to 1 now\n", flag, was);
	return init_wproc(h, o, flag, "1");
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
	init_step_start(o, "trial guard");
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

/* The laser chip's setup, if this board does it at this point; not in safe
 * mode. It may take longer than the hardware watchdog, which U-Boot arms for
 * a trial boot (about 43 s) and nothing feeds until odi init's last step.
 * While the trial guard is up it reboots a boot that hangs, so the kernel may
 * feed the watchdog from here on. Returns the failures to count: the
 * watchdog's. */
static int laser_step(const struct hw *h, enum laser_point at, int safe, FILE *o)
{
	int fails = 0;

	if (!board_laser_at(at))
		return 0;
	if (safe) {
		fprintf(o, "odi init:   SAFE MODE: the laser driver's setup is left out\n");
		return 0;
	}
	if (guard_active())
		fails = init_wproc(h, o, WATCHDOG_FLAG, "1");
	board_laser_driver(h, at, o);
	return fails;
}

static int init_steps(const struct hw *h, FILE *o)
{
	struct cfg *c = &ca;
	struct omci_argv av;
	char e[200], why[128];
	unsigned char mac[6], *macp = NULL;
	int cfg_ok, safe = 0, r, vlan;

	init_fails = 0;
	init_told = 0;
	init_names[0] = 0;
	init_step = "start";

	setenv("PATH", "/bin:/sbin:/usr/bin:/usr/sbin:/etc/scripts", 0);
	if (ensure_dir(odi_path(P_RUNDIR)))
		return init_bad(o, odi_path(P_RUNDIR), errno);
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
			init_fails += init_bad(o, odi_path(P_SAFE), errno);
	}
	/* before omci_app and the daemons: their lines carry this time */
	init_step_start(o, "clock");
	init_fails += clock_restore(h, o);
	init_fails += step_config(h, o, cfg_ok, safe, c);
	/* before the shells, the daemon's syslog and SNMP */
	init_step_start(o, "host name");
	init_fails += apply_hostname(c, h, o) != 0;
	guard_configure((unsigned)cfg_int(c, K("system.trial_timeout")),
			(int)cfg_int(c, K("system.trial_omci")), (int)cfg_int(c, K("ssh.port")));

	init_step_start(o, "host SerDes");
	init_fails += step_host_sds(h, c, o);

	/* br0's MAC: identity.mac, or with auto the stock XML's ELAN_MAC_ADDR, else the kernel's */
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
	init_fails += dp_engine_start(h, c, macp, o);
	init_fails += laser_step(h, LASER_BEFORE_MODULES, safe, o);
	init_fails += dp_modules_start(h, safe, o);
	init_fails += board_sfp_start(h, o);

	/* Management, in the order of the 2IY3's stock startup: br0 with
	 * the LAN port's device (ODI_LAN_DEV, the model's) and its MAC
	 * (402088..402294), dev_port_mapping (4022f8), the RG LAN interface
	 * (402420), the gateway service ports (40243c), then the address on
	 * br0 (4024a0). */
	init_step_start(o, "management");
	vlan = (int)cfg_int(c, K("management.vlan"));
	/* br0's MAC onto its port first, before it joins br0. Linux 2.6.30's
	 * bridge passes a unicast frame up to br0 only when its forwarding
	 * database has a local entry for the destination, and local entries
	 * come from the ports' own MACs alone (br_add_if); a MAC set on br0
	 * itself gets none. The port otherwise keeps the driver's placeholder
	 * MAC, so unicast to br0's MAC (ping, SSH) is flooded back out of
	 * the bridge, never received; broadcasts still are. A failure is
	 * counted and the bridge still made: broadcasts and the trap work. */
	if (macp) {
		if (h->set_mac(h->ctx, ODI_LAN_DEV, macp, e, sizeof(e))) {
			fprintf(o, "odi init:   " ODI_LAN_DEV "'s MAC: %s; failed\n", e);
			init_fails++;
		} else {
			fprintf(o,
				"odi init:   " ODI_LAN_DEV
				"'s MAC %02x:%02x:%02x:%02x:%02x:%02x (br0's, so "
				"the bridge receives unicast to it)\n",
				macp[0], macp[1], macp[2], macp[3], macp[4], macp[5]);
		}
	}
	if (h->bridge(h->ctx, "br0", ODI_LAN_DEV, macp, e, sizeof(e))) {
		fprintf(o, "odi init:   br0: %s\n", e);
		init_fails++;
	} else {
		init_fails += init_wproc(h, o, "/sys/class/net/br0/bridge/forward_delay", "0");
#ifdef ODI_LAN_MAP
		/* the 2IY3's startup 4022a0..4022f8: "/bin/echo %d %s >" it with
		 * RG_get_lan_phyPortId(0) (LAN port 0) and ELANVIF[0], libmib's
		 * "eth0.2". libmib's "%d nas0" write is the WAN connection
		 * start's (21dac), and odi makes no WAN interface. eth0 has the
		 * LAN port from the kernel's start, and the 2C3's stock maps
		 * nothing (docs/models/dfp-34x-2c3/management.md). */
		init_fails += init_wproc(h, o, "/proc/rtl8686gmac/dev_port_mapping",
					 "0 " ODI_LAN_DEV);
#endif
		init_fails += dp_mgmt_start(h, c, vlan, macp, o);
		init_fails += apply_mgmt(cfg_defaults(), c, vlan, h, o) != 0;
	}
	/* stock startup 402e94..402ecc writes "0" here; boa's "echo 3 >
	 * /proc/power_flag" is the first thing its firmware upload handler
	 * does (431428), not part of the start */
	init_fails += init_wproc(h, o, "/proc/power_flag", "0");

	init_step_start(o, "switch");
	init_fails += apply_maxframe(c, &h->rt, o) != 0;
#ifdef ODI_DEBUG
	if (!dp_dbg_off()) /* the learning limit is the engine's */
#endif
		init_fails += dp_learn_apply(NULL, c, &h->rt, o) != 0;
	/* the host MAC as the SerDes mode above set it, for host.* auto
	 * (apply.h); only touched when configured */
	init_fails += port_snapshot(&h->rt.ro, o) != 0;
	if (port_forced(c))
		init_fails += apply_port(c, &h->rt, o) != 0;

	init_step_start(o, "OMCI");
	init_fails += apply_omci_files(c, h, o) != 0;
	if (!safe)
		init_fails += board_omci_patches(c, h, "odi init:   ", o);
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
	init_fails += laser_step(h, LASER_AFTER_OMCI, safe, o);
	init_fails += board_pon_led(h, o);
	init_fails += board_laser_pins(h, o);
	init_fails += dp_flood_start(h, o);

	init_step_start(o, "SSH");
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

	/* Last, after the guard: until this write (or laser_step's) a hang
	 * is the hardware watchdog's, which U-Boot arms for a trial boot. The
	 * 2IY3's kernel never touches it before the write (its module init,
	 * 806c9dcc, only makes the /proc files), so nothing kicks it either and
	 * leaving the flag alone would reset a healthy trial. 1 starts the
	 * thread that kicks it (8000a264); 0 clears its enable bit
	 * (8000a2a8..8000a2c4), which is safe with no thread running
	 * (80009d44). */
	init_step_start(o, "watchdog");
	init_fails += init_wproc(h, o, WATCHDOG_FLAG, cfg_int(c, K("system.watchdog")) ? "1" : "0");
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
		logd_boot_save(); /* before this line takes the room */
		kmsg_line(!strncmp(tee_buf, TOOL_PFX, sizeof(TOOL_PFX) - 1)      ? 6
			  : strstr(tee_buf, "SAFE MODE")                         ? 2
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
	logd_boot_save();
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
