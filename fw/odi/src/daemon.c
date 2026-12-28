/* `odi daemon`: one process, one thread, one poll() loop with a 1-second
 * pass.
 *
 *   always      log sources in, lines out to log.targets (logd.h), DNS
 *               and SNTP replies
 *   every 1 s   NTP: a query that is due (sntp.h); DNS timeouts
 *   every 1 s   br0's port (pin.h): added back to br0 when
 *               omci_app's mib_EthUni took it out (the OLT set the
 *               PPTP UNI to bridged), with br0's MAC; said with the
 *               uptime, counted for show status
 *   every 2 s   PON link: reset the SerDes CDR while there is signal
 *               without sync (pon.cdr_reset; what stock pondetect does);
 *               a PON state change is logged; host.sds_mode = auto:
 *               the host SerDes search (pass_sds, sds.h)
 *   every 5 s   a pending `config apply --confirm`: the MAC check and
 *               the deadline (the timer child is not forked while the
 *               daemon runs)
 *   every 5 s   omci_app supervision: restarted if it is gone for two
 *               checks in a row, at most once a minute, never during a
 *               MAC trial (there its exit means mac_check failed and
 *               the confirm rolls back)
 *   every 5 s   PON stall recovery: the ONU stuck in O2..O4 while
 *               omci_app runs -> restart omci_app, then re-activate the
 *               PON, the wait doubling (pon.recovery; events.h)
 *   every 10 s  the management trap (datapath.h) added again if RG's ACL
 *               table lost it; after 3 checks in a row that do not
 *               find it, the daemon stops and says so
 *   O5 +15, +45, +120 s, then every 600 s  the OLT's upstream VLAN
 *               rules for the LAN port read (/proc/omci/l2, into the
 *               kernel log) for odi show status and probe; a change is
 *               said (l2hint.h). New rules are looked at again 60 s
 *               later: seen twice, they are an event. vlan.mode pvid:
 *               the VID from the OLT's rule (pvid.h), a scan PV_SETTLE s
 *               after each change of omci_app's manual PVID; auto: its
 *               PON VID kept for pvid
 *   every 10 s  storm control re-asserted if OMCI changed a port
 *               enable, meter index or meter rate
 *               (switch.enforce_storm_control); RG's learning limit
 *               on lan likewise (switch.enforce_mac_table: pf_rg sends
 *               the OLT's MAC learning depth to the same RG call)
 *   every 60 s  fake-hwclock: the clock saved once a day (clock.h)
 *   every 1 s   the debug build only: the management ladder (ladder.h)
 *               counts br0's unicast and, once management is lost
 *               after O5, tries its steps
 *   every pass  user app 5 (stock sfpapp) taken and drained, so the
 *               kernel's redirect to it stops failing (pass_sfp_app)
 *   every pass  the status snapshot, events (syslog, SNMP traps) and the
 *               host link drop, outside the lock (snmp_agent.c); SNMP
 *               requests and /metrics scrapes are answered as they
 *               come (poll)
 *
 * The applied config is re-read only when applied.toml changes. The
 * hardware is touched only under the run-directory lock (skipped for a
 * pass while a command holds it). Everything is in static storage: no
 * allocation after start. */
#include "boot.h"

#include <errno.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "apply.h"
#include "attn.h"
#include "attnd.h"
#include "clock.h"
#include "ctl.h"
#include "datapath.h"
#include "dns.h"
#include "events.h"
#include "guard.h"
#ifdef ODI_DEBUG
#include "dbg.h"
#include "ladder.h"
#endif
#include "logd.h"
#include "metrics.h"
#include "omci.h"
#include "pin.h"
#include "l2hint.h"
#include "pvid.h"
#include "safe.h"
#include "sds.h"
#include "snmp_agent.h"
#include "sntp.h"
#include "util.h"

static volatile sig_atomic_t stop;

static void on_term(int sig)
{
	(void)sig;
	stop = 1;
}

struct dstate {
	long long applied_mtime;
	int have_cfg;
	int resolv_unsaved; /* the last write of resolv.conf failed */
	int omci_gone;
	long long last_restart;
	int cdr_resets;  /* in the current no-sync episode */
	int pon_state;   /* last seen, -1 unknown */
	/* host.sds_mode = auto (pass_sds) */
	struct sds sds;
	int sds_on;       /* sds has been set up */
	int sds_now;      /* its clock: s since the daemon started, less pauses */
	int sds_port_err; /* failed reads in a row, said once */
	int sds_reg_err;
	int sds_cnt_err;
	int sds_unsaved;       /* its run file: the last write failed, */
	long long sds_step_ms; /* and when the state in it began */
	int sds_unkept;        /* odi.sds: its last write failed */
	long long tick_ms; /* 0 under --passes: no real waits */
	int port_fails;    /* failed adds of br0's port in a row */
#ifdef ODI_DP_PORT_CHECK
	int port_bad;    /* pass_port: tries in a row that did not help */
	int port_unread; /* its last check could not read */
#endif
	/* the scan of the OLT's VLAN rules (l2hint.h) */
	int o5_at;   /* the pass the PON entered O5, 0 not in O5 */
	int scan_k;  /* the scans done since */
	int scan_at; /* the pass a scan started, 0 none running */
	int scan_soon; /* the pass an extra scan is due (pvid.h), 0 none */
	int scan_again; /* ... for a second look at new rules, 0 none */
	int unread;  /* scans in a row whose dump was not read whole */
	int over_said;
	struct l2watch watch; /* vlan.mode auto: the OLT's rules */
	int watch_unsaved;    /* its last write failed */
	int pv_unsaved;       /* odi.pvid: its last write failed */
	struct prec rec; /* PON stall recovery */
	char rec_file[128];
#ifdef ODI_DEBUG
	struct ladder ladder; /* ladder.h */
#endif
};

static long long started_ms, healthy_ms;
static int health_done;
/* vlan.mode pvid (pvid.h): on in pvid mode, not in safe mode */
static struct pvid pv;
static int pv_on, pv_safe;

/* omci_app started again: it has what the boot would give it. */
static void pv_omci_restarted(void)
{
	if (!pv_on)
		return;
	pv_restarted(&pv, pv_boot_vid(&ca));
	ev_stat.vlan_vid = pv.cur;
	(void)pv_publish(&pv);
}

static struct logd logs;
static struct dnsc dns;
static struct sntpc ntp;

static void on_sync(void)
{
	logs.tq = LT_SYNCED;
}

/* Returns 1 when applied.toml was (re)read. The daemon runs on the
 * running config (load_running): a reboot-class change waiting in
 * applied.toml never reaches an omci_app it restarts. */
static int reload(struct dstate *d, FILE *o)
{
	struct stat st;
	long long m = stat(odi_path(P_APPLIED), &st) == 0
			  ? (long long)st.st_mtime * 1000000000LL + st.st_mtim.tv_nsec
			  : -1;

	if (d->have_cfg && m == d->applied_mtime) {
		if (d->resolv_unsaved)
			d->resolv_unsaved = dns_write_resolv(&dns) != 0;
		return 0;
	}
	if (load_running(&ca) < 0) {
		fprintf(o, "odi daemon: applied config unreadable; using defaults\n");
		cfg_init(&ca);
	}
	d->applied_mtime = m;
	d->have_cfg = 1;
	logd_config(&logs, &ca);
	dns_config(&dns, &ca);
	if ((d->resolv_unsaved = dns_write_resolv(&dns) != 0))
		fprintf(o, "odi daemon: %s: %s\n", odi_path(P_RESOLV), strerror(errno));
	sntp_config(&ntp, &ca);
	return 1;
}

/* The debug build: once the PON has been in O5, what each check found
 * goes into boot-<n>.log too (docs/models/dfp-34x-2iy3/first-flash.md, "Debug image"). A
 * result is noted when it differs from the last one of its kind, the
 * same one again at most every `every` seconds. A normal build notes
 * nothing. */
enum {
	DN_TRAP,
	DN_STORM,
	DN_L2,
#ifdef ODI_DP_PORT_CHECK
	DN_PORT,
#endif
	DN_N
};
#define DN_QUIET 300 /* s: an unchanged check result */
#define DN_ACTION 60 /* s: the same action again */

static void dnote(int kind, long long every, const char *fmt, ...)
    __attribute__((format(printf, 3, 4)));

#ifdef ODI_DEBUG
static int o5_seen;

/* Every line after a kind's first says how many checks of that kind ran
 * since its last line, and over how long: the rate limit holds the
 * lines back, not the checks, and this shows they ran (one per 10 s:
 * 30 in 300 s). ODI_DNOTE_QUIET_S (tests) shortens DN_QUIET. */
static void dnote(int kind, long long every, const char *fmt, ...)
{
	static char last[DN_N][160];
	static long long at[DN_N];
	static unsigned runs[DN_N];
	static const char *q;
	long long now = mono_now();
	char b[160];
	va_list ap;

	if (!o5_seen)
		return;
	if (every == DN_QUIET && (q || (q = getenv("ODI_DNOTE_QUIET_S"))))
		every = str_num(q, 0, DN_QUIET);
	runs[kind]++;
	va_start(ap, fmt);
	vsnprintf(b, sizeof(b), fmt, ap);
	va_end(ap);
	if (!strcmp(b, last[kind]) && now - at[kind] < every)
		return;
	if (last[kind][0])
		dbg_note("daemon: %s (%u check%s in %lld s since the last line)", b, runs[kind],
			 runs[kind] == 1 ? "" : "s", now - at[kind]);
	else
		dbg_note("daemon: %s", b);
	memcpy(last[kind], b, sizeof(b));
	at[kind] = now;
	runs[kind] = 0;
}
#else
static void dnote(int kind, long long every, const char *fmt, ...)
{
	(void)kind;
	(void)every;
	(void)fmt;
}
#endif
#define DNOTE(...) dnote(__VA_ARGS__)

static void pass_pon_state(const struct hw *h, struct dstate *d)
{
	uint32_t st;
	char sd[96] = "";

	if (rt_pon_status(&h->rt.ro, &st) || st > 7 || (int)st == d->pon_state)
		return;
#ifdef ODI_DEBUG
	if (st == 5 && !o5_seen) {
		o5_seen = 1;
		dbg_note("daemon: PON in O5: the daemon's checks are noted here from now");
	}
#endif
	if (d->pon_state >= 0) {
		char now[12], prev[12];

		snprintf(now, sizeof(now), "O%u", (unsigned)st);
		snprintf(prev, sizeof(prev), "O%d", d->pon_state);
		log_sd(sd, sizeof(sd), "gpon", "state", now, "prev", prev, LOG_SD_END);
		odi_log(st == 5 || d->pon_state == 5 ? LS_NOTICE : LS_INFO, "gpon", sd,
			"PON state %s -> %s", rt_pon_state_names[d->pon_state],
			rt_pon_state_names[st]);
	}
	d->pon_state = (int)st;
}

static void pass_link(const struct hw *h, struct dstate *d, FILE *o)
{
	uint32_t mode, sd, sync;
	uint8_t b[RT_BUF_MAX];

	if (!cfg_int(&ca, K("pon.cdr_reset")) || rt_link(&h->rt.ro, &mode, &sd, &sync))
		return;
	if (!sd || sync) {
		if (d->cdr_resets)
			fprintf(o, "odi daemon: PON sync after %d CDR reset%s\n", d->cdr_resets,
				d->cdr_resets == 1 ? "" : "s");
		d->cdr_resets = 0;
		return;
	}
	rt_enc(b, RT_CDR_RESET);
	if (rt_do_set(&h->rt, RT_CDR_RESET, b) == 0 && d->cdr_resets++ == 0)
		fprintf(o, "odi daemon: PON signal without sync: resetting the SerDes CDR\n");
}

/* A host SerDes line: odi's log, and the debug build's boot log, whose
 * share of the debug cap snapshots cannot take (dbg.h). */
static void sds_say(FILE *o, const char *fmt, ...) __attribute__((format(printf, 2, 3)));

static void sds_say(FILE *o, const char *fmt, ...)
{
	char line[320];
	va_list ap;

	va_start(ap, fmt);
	vsnprintf(line, sizeof(line), fmt, ap);
	va_end(ap);
	fprintf(o, "odi daemon: %s\n", line);
#ifdef ODI_DEBUG
	dbg_note("daemon: %s", line);
#endif
}

/* A failed read: said at the first failure and then every
 * SDS_FAIL_EVERY in a row; a read that works again says how many
 * failed. */
#define SDS_FAIL_EVERY 30

static void sds_fail(FILE *o, int *n, const char *what, int rc)
{
	char e[48];

	if ((*n)++ % SDS_FAIL_EVERY == 0)
		sds_say(o, "%s failed (%d in a row): %s", what, *n, rt_strerr(rc, e, sizeof(e)));
}

static void sds_ok(FILE *o, int *n, const char *what)
{
	if (*n)
		sds_say(o, "%s works again after %d failures", what, *n);
	*n = 0;
}

/* The host port's link (rt_host_port): 1 up, 0 down, -1 the call
 * failed, which is logged. */
static int sds_port(const struct hw *h, struct dstate *d, FILE *o)
{
	int up = 0, rc;

	if ((rc = rt_host_port(&h->rt.ro, &up))) {
		sds_fail(o, &d->sds_port_err, "rtk_port_link_get", rc);
		return -1;
	}
	sds_ok(o, &d->sds_port_err, "rtk_port_link_get");
	return up;
}

/* The SerDes status register (rt_host_sds): 1 linked (0x111), 0 not,
 * -1 the read failed, which is logged and which boa counts as not
 * linked (a failed diag leaves no 0x00000111 to compare). *v is the
 * value, 0 on a failure. */
static int sds_reg(const struct hw *h, struct dstate *d, FILE *o, uint32_t *v)
{
	int rc;

	if ((rc = rt_host_sds(&h->rt.ro, v))) {
		sds_fail(o, &d->sds_reg_err, "the SerDes status register read", rc);
		return -1;
	}
	sds_ok(o, &d->sds_reg_err, "the SerDes status register read");
	return *v == RT_SDS_LINK_UP;
}

/* The host's frame count (rt_host_frames): 0, or -1 when the read
 * failed, which is logged. */
static int sds_count(const struct hw *h, struct dstate *d, FILE *o, uint64_t *n)
{
	int rc;

	if ((rc = rt_host_frames(&h->rt.ro, n))) {
		sds_fail(o, &d->sds_cnt_err, "the host port's frame counters", rc);
		return -1;
	}
	sds_ok(o, &d->sds_cnt_err, "the host port's frame counters");
	return 0;
}

/* Write the search's mode. The MAC force that goes with it is the state
 * host.* = auto stands for (port_snapshot); a host.* key that forces the
 * port goes on top again. */
static void sds_write(const struct hw *h, struct dstate *d, FILE *o)
{
	uint64_t n = 0;
	char e[320];

	if (sds_mode_set(h, d->sds.mode, 1, e, sizeof(e)))
		sds_say(o, "%s", e);
	unlink(odi_path(P_HOSTFORCE));
	(void)port_snapshot(&h->rt.ro, o);
	if (port_forced(&ca))
		(void)apply_port(&ca, &h->rt, o);
	(void)sds_count(h, d, o, &n);
	sds_written(&d->sds, n);
}

/* step: the state began now; else the last write failed: again. Said once. */
static void sds_state(struct dstate *d, int step, FILE *o)
{
	int was = d->sds_unsaved;

	if (step)
		d->sds_step_ms = mono_ms();
	d->sds_unsaved = sds_publish(&d->sds, d->sds_step_ms) != 0;
	if (d->sds_unsaved && !was)
		fprintf(o, "odi daemon: %s: %s\n", odi_path(P_SDSST), strerror(errno));
}

/* The search as odi init left it, its step counted from odi init's
 * write; or as an odi daemon before this one did. */
static void sds_begin(const struct hw *h, struct dstate *d, FILE *o)
{
	int try_s = (int)cfg_int(&ca, K("host.sds_try_2g5")), kept = sds_load();
	long long ms = 0, gone;
	struct sds was;

	d->sds_on = 1;
	if (kept < 0)
		kept = 0; /* odi init has said so */
	sds_start(&d->sds, try_s, kept);
	if (sds_read(&was, &ms)) {
		sds_say(o, "host SerDes: no word from odi init: %s (%d)",
			sds_mode_name(d->sds.mode), d->sds.mode);
		sds_write(h, d, o);
	} else if (was.state == SS_INIT && was.mode == d->sds.mode) {
		gone = (mono_ms() - ms) / 1000;
		d->sds.at = gone > 0 && gone < 3600 ? -(int)gone : 0;
		d->sds.base = was.base;
	} else {
		sds_resume(&d->sds, was.mode, kept, was.base);
	}
	sds_state(d, 1, o);
}

/* What a check saw, for the log. */
static void sds_why(const struct sds_in *in, uint32_t v, unsigned long long frames, char *b,
		    size_t cap)
{
	char f[40] = "frame count unreadable";

	if (in->frames_ok)
		snprintf(f, sizeof(f), "%llu frames", frames);
	if (in->port != 1)
		snprintf(b, cap, "port %s, %s", in->port ? "unreadable" : "down", f);
	else if (in->serdes < 0)
		snprintf(b, cap, "port up, SerDes status unreadable, %s", f);
	else
		snprintf(b, cap, "port up, SerDes status 0x%08x, %s", (unsigned)v, f);
}

/* boa's port flap: off, 1 s, on. */
static void sds_flap(const struct hw *h, const struct dstate *d, uint32_t v, FILE *o)
{
	sds_say(o, "host port up but SerDes status 0x%08x: port 0 off and on (%s)", (unsigned)v,
		sds_mode_name(d->sds.mode));
	if (ev_port_admin(h, 0))
		return;
	if (d->tick_ms) {
		struct timespec ts = { 1, 0 };

		nanosleep(&ts, NULL);
	}
	if (port_on(&ca, &h->rt, o))
		sds_say(o, "port 0 could not be turned back on");
}

/* host.sds_mode = auto, every 2 s: the search (sds.h). Nothing while the
 * host link drop holds the port down (pon.link_drop): that down is odi's
 * own, not the host's. */
static void pass_sds(const struct hw *h, struct dstate *d, FILE *o)
{
	struct sds *s = &d->sds, was;
	struct sds_in in;
	unsigned long long frames;
	char why[112];
	uint32_t v = 0;
	unsigned act;

	if (strcmp(cfg_str(&ca, K("host.sds_mode")), "auto"))
		return;
	if (!d->sds_on)
		sds_begin(h, d, o);
	if (ev_stat.link_dropped) {
		sds_pause(s);
		return;
	}
	d->sds_now += 2;
	memset(&in, 0, sizeof(in));
	in.now = d->sds_now;
	in.port = sds_port(h, d, o);
	in.forced = port_forced(&ca);
	in.serdes = sds_reg(h, d, o, &v);
	in.frames_ok = !sds_count(h, d, o, &in.frames);
	frames = sds_frames(s, &in);
	was = *s;
	act = sds_step(s, &in);
	if (act & SA_FLAP)
		sds_flap(h, d, v, o);
	if (act & SA_SET)
		sds_write(h, d, o);
	if (s->state != was.state || (act & SA_SET) || d->sds_unsaved)
		sds_state(d, s->state != was.state || (act & SA_SET), o);
	sds_why(&in, v, frames, why, sizeof(why));
	if (act & SA_UP)
		sds_say(o, "host SerDes: link up in %s (%d), from %s (%s)", sds_mode_name(s->mode),
			s->mode, sds_from[s->from], why);
	if (act & SA_HOLD)
		sds_say(o,
			"host SerDes: %s in %s (%d) (%s); staying in %s (%d) for %d s: SerDes link "
			"there, but no frames from the host",
			act & SA_LOST ? "link lost" : "no link", sds_mode_name(was.mode), was.mode,
			why, sds_mode_name(s->mode), s->mode, s->len);
	else if (was.paused && (act & SA_SET))
		sds_say(o, "host SerDes: the port was held down: %s (%d) again for %d s",
			sds_mode_name(s->mode), s->mode, s->len);
	else if (act & SA_SET)
		sds_say(o, "host SerDes: %s in %s (%d) (%s): trying %s (%d) for %d s (%s)",
			act & SA_LOST ? "link lost" : "no link", sds_mode_name(was.mode), was.mode,
			why, sds_mode_name(s->mode), s->mode, s->len, sds_from[s->from]);
	if (act & SA_KEEP) {
		if (!sds_save(s->mode)) {
			d->sds_unkept = 0;
			sds_say(o, "host SerDes: %s (%d) linked for %d s: kept for the next boot",
				sds_mode_name(s->mode), s->mode, SDS_KEEP_S);
		} else {
			if (!d->sds_unkept)
				sds_say(o, "host SerDes: keeping %s in %s: %s",
					sds_mode_name(s->mode), odi_path(P_SDS), strerror(errno));
			d->sds_unkept = 1;
			s->kept = was.kept; /* again after another SDS_KEEP_S */
			s->up_at = in.now;
		}
	}
}

static void pass_omci(const struct hw *h, struct dstate *d, const struct cstate *s, FILE *o)
{
	long long now = mono_now();

	if (!*cfg_str(&ca, K("identity.gpon_sn")) || (s->st == CS_TRIAL && s->mac)) {
		d->omci_gone = 0;
		ev_stat.omci_pid = -1; /* not supervised: not reported */
		return;
	}
	ev_stat.omci_pid = h->find_pid(h->ctx, "omci_app");
	ev_stat.omci_checks++; /* events.c: a new check to look at */
	if (ev_stat.omci_pid > 0) {
		d->omci_gone = 0;
		return;
	}
	if (++d->omci_gone < 2 || (d->last_restart && now - d->last_restart < 60))
		return;
	fprintf(o, "odi daemon: omci_app is not running; starting it\n");
	apply_omci(&ca, h, o);
	pv_omci_restarted();
	ev_stat.omci_restarts++;
	d->last_restart = now;
	d->omci_gone = 0;
}

static const char *const pr_names[] = { "none", "omci-restart", "pon-reset" };
static const char *const prs_names[] = { "", "idle", "stalled", "recovering", "blocked", "disabled" };

/* The recovery state for `odi show pon`; written only when it changes. */
static void rec_publish(struct dstate *d)
{
	const struct prec *p = &d->rec;
	char b[sizeof(d->rec_file)];

	ev_stat.rec_state = p->state;
	ev_stat.rec_attempt = p->attempt;
	ev_stat.rec_next = p->next;
	snprintf(b, sizeof(b), "state=%s attempt=%u actions=%u last=%s since=%lld next=%lld\n",
		 prs_names[p->state], p->attempt, ev_stat.rec_actions, pr_names[ev_stat.rec_last],
		 p->since, p->attempt ? p->next : -1LL);
	if (strcmp(b, d->rec_file)) {
		if (atomic_write(odi_path(P_RECOVERY), b, strlen(b)) >= 0)
			memcpy(d->rec_file, b, sizeof(b));
	}
}

int rec_blocked(const char *gpon_sn, const struct cstate *s, const struct gstate *g)
{
	return !gpon_sn || !*gpon_sn || (s->st == CS_TRIAL && s->mac) || (g && g->st == G_ARMED);
}

/* Stock boa's PON restart (2IY3 0x41a33c): rtk_gpon_deActivate, then
 * system("omcicli mib reset"), then rtk_gpon_activate from O1. */
void rec_pon_reset(const struct hw *h, FILE *o)
{
	uint8_t b[RT_BUF_MAX];
	struct omci_msg m;
	int rc;

	rt_enc(b, RT_GPON_DEACT);
	if (rt_do_set(&h->rt, RT_GPON_DEACT, b))
		fprintf(o, "odi daemon: rtk_gpon_deActivate failed\n");
	omci_mib_reset_msg(&m);
	if ((rc = h->omci_send(h->ctx, &m)))
		fprintf(o, "odi daemon: OMCI MIB reset not sent: %s\n", strerror(-rc));
	rt_enc_gpon_activate(b, RT_GPON_INIT_O1);
	if (rt_do_set(&h->rt, RT_GPON_ACT, b))
		fprintf(o, "odi daemon: rtk_gpon_activate failed\n");
}

static void pass_recovery(const struct hw *h, struct dstate *d, const struct cstate *s, FILE *o)
{
	unsigned before = d->rec.attempt;
	struct gstate g;
	int blocked = rec_blocked(cfg_str(&ca, K("identity.gpon_sn")), s,
				  guard_load(&g) == 0 ? &g : NULL);
	int act = pr_step(&d->rec, (int)cfg_int(&ca, K("pon.recovery.enable")),
			  ev_stat.pon_rc == 0 && ev_stat.pon_known, ev_stat.pon, ev_stat.omci_pid > 0,
			  blocked, mono_now(), (unsigned)cfg_int(&ca, K("pon.recovery.stall")),
			  (unsigned)cfg_int(&ca, K("pon.recovery.max_backoff")));

	if (act == PR_OMCI) {
		fprintf(o, "odi daemon: PON stuck in O%u: restarting omci_app (attempt %u)\n",
			(unsigned)ev_stat.pon, d->rec.attempt);
		apply_omci(&ca, h, o);
		pv_omci_restarted();
		ev_stat.omci_planned++;
	} else if (act == PR_PON) {
		fprintf(o, "odi daemon: PON stuck in O%u: re-activating the PON (attempt %u)\n",
			(unsigned)ev_stat.pon, d->rec.attempt);
		rec_pon_reset(h, o);
	} else if (act == PR_RECOVERED) {
		fprintf(o, "odi daemon: PON back in O5 after %u recovery action%s\n", before,
			before == 1 ? "" : "s");
	}
	if (act == PR_OMCI || act == PR_PON) {
		ev_stat.rec_last = act;
		ev_stat.rec_actions++;
	}
	rec_publish(d);
}

/* odi put something back: counted, and said at the 1st, 2nd, 4th, 8th...
 * time, for the OLT may undo it at every provisioning. 1 when said. */
static int reasserted(int what, const char *id, const char *fmt, ...)
    __attribute__((format(printf, 3, 4)));

static int reasserted(int what, const char *id, const char *fmt, ...)
{
	unsigned n = ++ev_stat.reasserts[what];
	char sd[LOG_SD_MAX + 1] = "", c[12], b[240];
	va_list ap;

	if (n & (n - 1))
		return 0;
	va_start(ap, fmt);
	vsnprintf(b, sizeof(b), fmt, ap);
	va_end(ap);
	snprintf(c, sizeof(c), "%u", n);
	log_sd(sd, sizeof(sd), "reassert", "what", id, "count", c, LOG_SD_END);
	odi_log(LS_WARNING, "reassert", sd, "%s (time %u since odi daemon started)", b, n);
	return 1;
}

/* Where the details of a re-assertion that is not said go. */
static FILE *null_out;

static FILE *quiet(FILE *o)
{
	if (!null_out)
		null_out = fopen("/dev/null", "w");
	return null_out ? null_out : o;
}

#ifdef ODI_DP_PORT_CHECK
#define PORT_TRIES 3

/* The host port on, whatever the OLT did, and its MAC's force as it was. The
 * saved state may be gone or hold no link, which takes the port down: after
 * PORT_TRIES in a row that did not help, the port is still turned on, but
 * the force left alone until the port is in order or the config changes. */
static void pass_port(const struct hw *h, struct dstate *d, FILE *o)
{
	int r = dp_port_check(h, d->port_unread ? quiet(o) : o);

	d->port_unread = r < 0;
	if (r > 0 && d->port_bad < PORT_TRIES) {
		const char *was = r == DP_PORT_OFF ? "the LAN port was off (the OLT locked the UNI)"
						   : "the LAN port's MAC force had lost the link";

		fprintf(o, "odi daemon: %s: set again\n", was);
		DNOTE(DN_PORT, DN_ACTION, "%s: set again", was);
		(void)port_on(&ca, &h->rt, o);
		r = dp_port_check(h, quiet(o));
		if (r && ++d->port_bad == PORT_TRIES) {
			fprintf(o,
				"odi daemon: the LAN port did not come right in %d tries; its MAC "
				"force is left alone\n",
				PORT_TRIES);
			DNOTE(DN_PORT, DN_ACTION,
			      "the LAN port did not come right in %d tries; its MAC force is left "
			      "alone",
			      PORT_TRIES);
		}
	}
	if (r == DP_PORT_OFF)
		(void)ev_port_admin(h, 1);
	if (!r)
		d->port_bad = 0;
}
#endif

#define TRAP_READDS 3

static void pass_trap(const struct hw *h, FILE *o)
{
	static int readds;

	int r;

	if (readds >= TRAP_READDS) {
		DNOTE(DN_TRAP, DN_QUIET, "check: the management trap is no longer checked");
		return;
	}
#ifdef ODI_DEBUG
	/* skip-rg: odi init added no trap (dp_rg.c) */
	if (dp_dbg_off())
		return;
#endif
#ifdef ODI_DP_MGMT_REFUSED
	/* what is refused is so at every try: the log has the first. Another
	 * failure (-1) leaves that open, until AT_MGMTTRAP takes over below */
	r = dp_mgmt_check(h, at_on(AT_MGMTRULE) == 1 ? quiet(o) : o);
	at_set(AT_MGMTRULE, r == -1 && readds + 1 < TRAP_READDS ? -1 : r == DP_MGMT_REFUSED,
	       "the switch refuses a rule that takes frames for the stick's address to the CPU "
	       "(odi probe names it): the OLT's MAC filters can cut that address off; odi tries "
	       "again every 10 s");
	if (r == DP_MGMT_REFUSED) {
		DNOTE(DN_TRAP, DN_QUIET, "check: the switch refuses a management rule");
		return;
	}
#else
	r = dp_mgmt_check(h, o);
#endif
	if (r == 0) {
		readds = 0;
		at_set(AT_MGMTTRAP, 0, "-");
		DNOTE(DN_TRAP, DN_QUIET, "check: the management trap is there (or off)");
		return;
	}
#ifdef ODI_DEBUG
	dbg_note("daemon: the management trap is gone; %s",
		 r > 0 ? "added again" : "not added again");
#endif
	if (r > 0)
		ev_stat.reasserts[RA_MGMTTRAP]++;
	at_set(AT_MGMTTRAP, readds + 1 >= TRAP_READDS,
	       "the management trap was gone at %d checks in a row and odi adds it no more: frames "
	       "for the stick's address may not reach it; odi init adds it again at a reboot",
	       TRAP_READDS);
	if (++readds == TRAP_READDS) {
		fprintf(o,
			"odi daemon: the management trap did not stay after %d tries; no longer "
			"checked\n",
			TRAP_READDS);
#ifdef ODI_DEBUG
		dbg_note("daemon: the management trap did not stay after %d tries; no longer "
			 "checked",
			 TRAP_READDS);
#endif
	}
}

static void pass_storm(const struct hw *h, FILE *o)
{
	int n;

#ifdef ODI_DP_STORM_CHECK
	if (dp_storm_check(h, &ca, o) > 0)
		DNOTE(DN_STORM, DN_ACTION,
		      "storm control: the engine cleared share meters; "
		      "written again");
#endif
	if (!cfg_int(&ca, K("switch.enforce_storm_control"))) {
		DNOTE(DN_STORM, DN_QUIET,
		      "check: storm control not enforced (switch.enforce_storm_control off)");
		return;
	}
	if ((n = storm_drift(&ca, &h->rt.ro)) > 0) {
		int said = reasserted(RA_STORM, "stormControl",
				      "storm control: %d setting%s in the switch differed from "
				      "switch.storm_control; written again",
				      n, n == 1 ? "" : "s");

		DNOTE(DN_STORM, DN_ACTION, "storm control: %d setting%s changed; re-asserted", n,
		      n == 1 ? "" : "s");
		if (apply_storm(&ca, &h->rt, said ? o : quiet(o)) && !said)
			fprintf(o, "odi daemon: storm control: writing it again failed\n");
	} else {
		DNOTE(DN_STORM, DN_QUIET, "check: storm control as configured, nothing to restore");
	}
}

/* Boot-loop safe mode (safe.h): once the daemon has run healthy_ms with
 * something listening on ssh.port, the boot was healthy. */
static void pass_health(const struct hw *h, long long now, int n)
{
	static int again; /* the pass to try a failed write again, a minute on: it is flash */
	struct hw_ro ro = hw_readonly(h);
	struct gstate g;
	struct ghealth x;
	int k;

	if (health_done || now - started_ms < healthy_ms || n < again)
		return;
	memset(&g, 0, sizeof(g));
	g.port = (int)cfg_int(&ca, K("ssh.port"));
	guard_health(&ro, &g, NULL, &x);
	if (!x.ssh)
		return;
	k = safe_healthy();
	health_done = k >= 0;
	again = n + 60;
	if (k > 0)
		odi_log(LS_INFO, "boot", NULL, "boot healthy: the boot-loop count is cleared");
}

static void pass_l2(const struct hw *h, FILE *o)
{
	if (!cfg_int(&ca, K("switch.enforce_mac_table")))
		return;
	if (dp_learn_drift(&ca, &h->rt.ro) > 0) {
		int said = reasserted(RA_MACTABLE, "macTable",
				      "MAC table: the learning limit on the LAN port differed from "
				      "switch.learning_limit (%lld); written again",
				      cfg_int(&ca, K("switch.learning_limit")));

		DNOTE(DN_L2, DN_ACTION,
		      "MAC table: the learning limit on lan changed; "
		      "re-asserted");
		if (dp_learn_apply(cfg_defaults(), &ca, &h->rt, said ? o : quiet(o)) && !said)
			fprintf(o, "odi daemon: MAC table: writing the limit again failed\n");
	}
}

/* The scans of the OLT's VLAN rules: their start in s after O5, then
 * every L2_SCAN_EVERY; the kernel lines reach logd within L2_SCAN_WAIT. */
static const int l2_scan_at[] = { 15, 45, 120 };
#define L2_SCAN_N 3
#define L2_SCAN_EVERY 600
#define L2_SCAN_WAIT 3
#define L2_UNREAD 3 /* unread scans in a row that are a problem */
#define L2_SCAN_AGAIN 60 /* s from a scan with other rules to the one that decides */

/* vlan.mode pvid, after each scan (pvid.h; whole: what l2_scan_set gave):
 * the step, the change of omci_app's manual PVID it asks for (and a scan
 * PV_SETTLE s later), the VID kept, the event, and the state for show
 * status. */
static void pv_after_scan(const struct hw *h, struct dstate *d, const struct cstate *cs,
			  const struct l2rule *r, int nr, int whole, int n, FILE *o)
{
	static int moved_from; /* the OLT's VID its rule had this boot */
	struct pvid was = pv;
	struct pv_scan s;
	struct gstate g;
	struct omci_msg m;
	char t[200];
	/* no change while a firmware trial's guard or a MAC trial runs: a
	 * PON or omci_app that changes under them would fail the trial */
	int act, rc,
	    blocked = cs->st == CS_TRIAL && cs->mac            ? PVB_MAC
		      : guard_load(&g) == 0 && g.st == G_ARMED ? PVB_FW
							       : PVB_NONE;

	pv_classify(r, nr, whole, pv.cur, (int)cfg_int(&ca, K("management.vlan")), &s);
	act = pv_step(&pv, &s, blocked, n); /* the scans' clock: passes, 1 s each */
	if (act != PVA_NONE) {
		omci_iotvlan_msg(&m, act == PVA_SET ? pv.cur : 0,
				 (int)cfg_int(&ca, K("vlan.priority")));
		if ((rc = h->omci_send(h->ctx, &m))) {
			fprintf(o, "odi daemon: pvid: omci_app's manual PVID not changed: %s\n",
				strerror(-rc));
			/* omci_app has what it had: so has the state, but the
			 * cycle counts (the rate limit holds) */
			was.cycle_at = pv.cycle_at;
			pv = was;
			pv.event = PVE_NONE;
		} else {
			if (act == PVA_OFF)
				fprintf(o, "odi daemon: pvid: omci_app's manual PVID off, to read "
					   "the OLT's rule\n");
			else
				fprintf(o, "odi daemon: pvid: omci_app's manual PVID set to VID %d\n",
					pv.cur);
			d->scan_soon = n + PV_SETTLE;
		}
	}
	if (s.kind == PVS_ONE || s.kind == PVS_MANUAL)
		moved_from = was.olt && was.olt != s.vid ? was.olt : moved_from;
	if (whole && !was.missing && pv.missing == 1)
		d->scan_again = n + L2_SCAN_AGAIN;
	if ((pv.known != was.known || d->pv_unsaved) && !pv.pinned) {
		int said = d->pv_unsaved && pv.known == was.known;

		d->pv_unsaved = pv_save(pv.known) != 0; /* again at the next scan */
		if (d->pv_unsaved && !said)
			fprintf(o, "odi daemon: pvid: keeping VID %d in %s: %s\n", pv.known,
				odi_path(P_PVID), strerror(errno));
	}
	ev_stat.vlan_vid = pv.cur;
	ev_stat.vlan_olt = pv.olt;
	ev_stat.vlan_rule = pv.rule;
	ev_stat.vlan_known = pv.known;
	ev_stat.vlan_checked = pv.status != PVST_WAIT;
	ev_stat.vlan_fault = pv.fault;
	ev_stat.vlan_pon = pv.fault == PVE_UNRESOLVED ? 0 : pv.olt;
	ev_stat.vlan_changes = pv.changes;
	if (pv.event == PVE_LEARNED || pv.event == PVE_INEFFECT) {
		ev_stat.vlan_from = pv.ev_from;
		ev_stat.vlan_event = pv.event;
		ev_stat.vlan_events++;
		if (pv.event == PVE_INEFFECT)
			attnd_moved(moved_from, pv.cur);
	} else if (pv.event != PVE_NONE) {
		ev_stat.vlan_faults++;
		pv_why(&pv, ev_stat.vlan_why, sizeof(ev_stat.vlan_why));
	}
	if (pv_publish(&pv) > 0) {
		pv_text(&pv, t, sizeof(t));
		fprintf(o, "odi daemon: pvid: %s\n", t);
	}
	/* the phase alone: a VID given up on, until its rule is there */
	at_set(AT_VLAN, pv.phase == PH_STOP,
	       "VID %d (%s) was set but the LAN port has no rule for it: no service on it; odi "
	       "does not try again before a reboot, which starts omci_app with it",
	       pv.known, pv.pinned ? "vlan.vid" : "from the OLT");
}

/* vlan.mode auto: a single translation's PON VID, kept (odi.pvid) for a
 * later switch to pvid with vlan.vid 0. */
static void pv_seed(const struct l2rule *r, int nr, FILE *o)
{
	int v = nr == 1 && r[0].cvid >= 0 ? r[0].ponvid : 0;

	if (pv_safe || strcmp(cfg_str(&ca, K("vlan.mode")), "auto") ||
	    !pv_usable(v, (int)cfg_int(&ca, K("management.vlan"))) || pv_load() == v)
		return;
	if (pv_save(v))
		fprintf(o, "odi daemon: vlan auto: keeping PON VID %d in %s: %s\n", v,
			odi_path(P_PVID), strerror(errno));
	else
		fprintf(o, "odi daemon: vlan auto: PON VID %d kept for vlan.mode pvid\n", v);
}

/* The PON VIDs of was that now has no more: the LAN port may stay in them
 * (attnd_moved). */
static void set_moved(const struct l2set *was, const struct l2set *now)
{
	int i, k;

	for (i = 0; i < was->n; i++) {
		int v = was->v[i].ponvid >= 0 ? was->v[i].ponvid : was->v[i].cvid;

		for (k = 0; k < now->n; k++)
			if ((now->v[k].ponvid >= 0 ? now->v[k].ponvid : now->v[k].cvid) == v)
				break;
		if (v > 0 && k == now->n && !now->over)
			attnd_moved(v, l2set_vid(now));
	}
	for (i = 0; i < now->n; i++) /* a VID that is back is in use */
		attnd_used(now->v[i].ponvid >= 0 ? now->v[i].ponvid : now->v[i].cvid);
}

/* vlan.mode auto (safe mode too), after each scan: whether the OLT
 * changed its rules for the LAN port (l2w_step). The first rules of a
 * boot are a change when they are a single translation to another PON VID
 * than the one an earlier boot kept. */
static void auto_after_scan(struct dstate *d, const struct l2rule *r, int nr, int n, FILE *o)
{
	struct l2set was = d->watch.base, now;
	int act, v = nr == 1 && r[0].cvid >= 0 ? r[0].ponvid : 0, kept;

	if (!l2_scan_set(&now))
		return; /* the rules were not read */
	ev_stat.vlan_pon = l2set_vid(&now);
	act = l2w_step(&d->watch, &now);
	if (act == L2W_WAIT) {
		d->scan_again = n + L2_SCAN_AGAIN;
		return;
	}
	if (act != L2W_SAME || d->watch_unsaved) {
		int said = d->watch_unsaved;

		d->watch_unsaved = l2w_save(&d->watch) != 0; /* again at the next scan */
		if (d->watch_unsaved && !said)
			fprintf(o, "odi daemon: %s: %s\n", odi_path(P_L2BASE), strerror(errno));
	}
	kept = act == L2W_FIRST && pv_usable(v, (int)cfg_int(&ca, K("management.vlan"))) ? pv_load()
											 : 0;
	if (act == L2W_CHANGED || (kept && kept != v)) {
		if (act == L2W_CHANGED)
			l2set_text(&was, &now, ev_stat.vlan_old, sizeof(ev_stat.vlan_old));
		else
			snprintf(ev_stat.vlan_old, sizeof(ev_stat.vlan_old),
				 "PON %d (in an earlier boot)", kept);
		l2set_text(&now, act == L2W_CHANGED ? &was : NULL, ev_stat.vlan_new,
			   sizeof(ev_stat.vlan_new));
		ev_stat.vlan_changes++;
		ev_stat.vlan_rule_events++;
		if (act == L2W_CHANGED)
			set_moved(&was, &now);
	}
	pv_seed(r, nr, o);
}

/* A finished scan: kept for show status and probe, and said when the
 * rules are not the last scan's; then pvid's step, or auto's. */
static void l2_scan_done(const struct hw *h, struct dstate *d, const struct cstate *cs, int pass,
			 FILE *o)
{
	struct l2rule r[L2_MAX], was[L2_MAX];
	struct l2set set;
	char lead[64];
	/* what the scan was made under: omci_app's manual PVID, -1 off in pvid mode */
	int vid = !pv_on ? 0 : pv.cur ? pv.cur : -1;
	int was_vid, n = l2_scan_end(r), k = n < L2_MAX ? n : L2_MAX, m = l2_load(was, &was_vid);
	int whole;

	if (n < 0)
		return;
	whole = l2_scan_set(&set);
	if (set.over && !d->over_said) {
		d->over_said = 1;
		odi_log(
		    LS_WARNING, "vlanScan", NULL,
		    "the OLT gives the LAN port more than %d different VLAN rules: odi keeps %d "
		    "and does not see a change of the others",
		    L2_SET, L2_SET);
	}
	/* what was not read whole says nothing of the rules: the last whole
	 * scan's stay */
	if (whole && (n != m || vid != was_vid || memcmp(r, was, (size_t)k * sizeof(r[0])))) {
		if (l2_save(r, n, vid))
			fprintf(o, "odi daemon: keeping the OLT's VLAN rules: %s\n", strerror(errno));
		snprintf(lead, sizeof(lead), "odi daemon: vlan %s: ", cfg_str(&ca, K("vlan.mode")));
		l2_hint(lead, o);
	}
	d->scan_again = 0;
	d->unread = whole ? 0 : d->unread + 1;
	if (pv_on)
		pv_after_scan(h, d, cs, r, n, whole, pass, o);
	else
		auto_after_scan(d, r, n, pass, o);
	/* again soon, but not for ever at that pace */
	if (d->unread && d->unread <= L2_UNREAD && !d->scan_soon)
		d->scan_again = pass + L2_SCAN_AGAIN;
	at_set(AT_RULES, d->unread >= L2_UNREAD,
	       "the OLT's VLAN rules cannot be read: %d scans in a row or more got no whole dump "
	       "from /proc/omci/l2; a VLAN change by the OLT goes unseen until one does",
	       L2_UNREAD);
}

static void l2_scan_go(const struct hw *h, struct dstate *d, int n)
{
	char buf[64];

	d->scan_at = n;
	l2_scan_start();
	/* the read makes pf_rg print the rules (printk); what it returns is
	 * not the text */
	(void)h->read_file(h->ctx, "/proc/omci/l2", buf, sizeof(buf));
}

static void pass_l2scan(const struct hw *h, struct dstate *d, const struct cstate *cs, int n, FILE *o)
{
	struct l2rule none[L2_MAX];
	int age;

	if (d->pon_state != 5) {
		if (d->scan_at)
			(void)l2_scan_end(none);
		d->o5_at = d->scan_at = d->scan_k = d->scan_soon = d->scan_again = 0;
		d->watch.pending = 0; /* provisioned anew: two scans from here */
		return;
	}
	if (!d->o5_at)
		d->o5_at = n;
	age = n - d->o5_at;
	if (d->scan_at) {
		if (n - d->scan_at >= L2_SCAN_WAIT) {
			d->scan_at = 0;
			l2_scan_done(h, d, cs, n, o);
		}
		return;
	}
	if ((d->scan_soon && n >= d->scan_soon) || (d->scan_again && n >= d->scan_again)) {
		if (n >= d->scan_soon)
			d->scan_soon = 0;
		l2_scan_go(h, d, n);
		return;
	}
	if (age < (d->scan_k < L2_SCAN_N
		       ? l2_scan_at[d->scan_k]
		       : l2_scan_at[L2_SCAN_N - 1] + (d->scan_k - L2_SCAN_N + 1) * L2_SCAN_EVERY))
		return;
	d->scan_k++;
	l2_scan_go(h, d, n);
}

/* The kernel's packet redirect to user app 5, stock sfpapp (hw.h
 * sfp_app_recv): with no one registered it says "send to user app (5)
 * fail (-1)" every 1.2 s. The daemon takes app 5 and drops what comes.
 * Stock sfpapp's commands, the payload's first byte (libpr's receive
 * strips only the 16-byte netlink header, libpr 1064..10a4): 1 set the
 * LOID and its password (the 24 + 12 bytes after it, a payload of at
 * least 37; flash set, then omcicli set loid), 2 `flash default cs`, 3
 * the LOID auth status, which it answers with one byte to user app 7
 * (ptk_redirect_userApp_sendPkt(sock, 7, 0, 1, &status), sfpapp
 * 400b40..400be4): the first digit `omcicli get loidauth` prints, the
 * OLT's ONT-G credentials status. odi holds no LOID auth status and
 * offers none of the three in-band: the LOID is identity.loid, a reset
 * is odi's own, and a host that asks 3 gets no answer. Every pass (a
 * failed registration every 60), the count to P_SFPAPP for show status:
 * "<count> <last command> <errno>". */
static void pass_sfp_app(const struct hw *h, int n)
{
	static long long count;
	static int last = -1, err = -1; /* -1: not tried yet */
	static int unsaved;             /* the last write failed */
	unsigned char b[1];
	char line[64];
	int k, e;
	long r = 0;

	if (!h->sfp_app_recv || (err > 0 && n % 60))
		return;
	for (k = 0; k < 16 && (r = h->sfp_app_recv(h->ctx, b, sizeof(b))) > 0; k++) {
		count++;
		last = b[0];
	}
	e = r < 0 ? (int)-r : 0;
	if (e && e != err)
		odi_log(LS_WARNING, "sfpapp", NULL,
			"user app 5 (stock sfpapp) not taken: %s; the kernel's sends to it fail",
			strerror(e));
	if (!k && e == err && !unsaved)
		return;
	err = e;
	snprintf(line, sizeof(line), "%lld %d %d\n", count, last, err);
	unsaved = atomic_write(odi_path(P_SFPAPP), line, strlen(line)) < 0;
}

/* One pass: the timed work, every tick. */
static void pass(const struct hw *h, struct dstate *d, int n, FILE *o)
{
	long long now = mono_ms();
	struct cstate s;
	int locked = 0, reloaded = 0, k;

	if (lock_try_run() == 0) {
		locked = 1;
		reloaded = reload(d, o);
#ifdef ODI_DP_PORT_CHECK
		if (reloaded)
			d->port_bad = 0;
#endif
		state_load(&s);
		/* br0's port first: without it nothing else reaches the host */
		k = pin_port(h, "odi daemon: ", o, &d->port_fails);
		if (k > 0)
			ev_stat.reasserts[RA_BR0PORT]++;
		at_set(AT_BR0PORT, k < 0,
		       ODI_LAN_DEV
		       " is not a port of br0 and cannot be added back: the stick's address "
		       "does not answer; odi tries every second");
		if (n % 2 == 0) {
			pass_link(h, d, o);
			pass_pon_state(h, d);
			pass_sds(h, d, o);
		}
		pass_l2scan(h, d, &s, n, o);
		if (n % 5 == 0) {
			if (s.st != CS_IDLE) {
				do_tick(o);
				state_load(&s);
			}
			pass_omci(h, d, &s, o);
			pass_recovery(h, d, &s, o);
		}
		if (n % 10 == 0) {
#ifdef ODI_DP_PORT_CHECK
			pass_port(h, d, o);
#endif
			pass_trap(h, o);
			pass_storm(h, o);
			pass_l2(h, o);
		}
#ifdef ODI_DEBUG
		ladder_pass(h, &d->ladder, 1, o);
#endif
		unlock_run();
	}
#ifdef ODI_DEBUG
	else
		ladder_pass(h, &d->ladder, 0, o);
#endif
	pass_sfp_app(h, n);
	attnd_pass(h, n, locked ? &s : NULL, &logs, &ntp);
	agent_pass(h, n, mono_now(), locked ? &s : NULL, reloaded, o);
	if (n % 5 == 0)
		pass_health(h, now, n);
	dns_tick(&dns, now);
	sntp_tick(&ntp, h, &dns, now);
	if (n % 60 == 0 && clock_save(h, 1) > 0)
		odi_log(LS_INFO, "clock", NULL, "clock saved to %s", odi_path(P_CLOCK));
}

/* The readable sockets and files. */
static void input(const struct hw *h, const struct pollfd *pf, int n)
{
	int k;

	for (k = 0; k < n; k++) {
		if (!(pf[k].revents & (POLLIN | POLLERR | POLLHUP)))
			continue;
		if (logd_input(&logs, pf[k].fd))
			continue;
		if (pf[k].fd == agent_fd()) {
			agent_input();
			continue;
		}
		if (pf[k].fd == ntp.fd) {
			if (sntp_input(&ntp, h, mono_ms()) && clock_save(h, 1) > 0)
				odi_log(LS_INFO, "clock", NULL, "clock saved to %s",
					odi_path(P_CLOCK));
			continue;
		}
		dns_input(&dns, pf[k].fd, mono_ms());
	}
}

/* ODI_DAEMON_TICK_MS: the pass length (tests); --passes without it runs
 * the passes back to back. */
static long long tick_ms(int passes)
{
	const char *t = getenv("ODI_DAEMON_TICK_MS");

	if (t)
		return str_num(t, 0, 3600000);
	return passes ? 0 : 1000;
}

int odi_daemon(const struct hw *h, int passes, FILE *echo)
{
	struct dstate d;
	struct pollfd pf[3 + DNS_MAX_NAMES + 3]; /* + ntp, agent, metrics */
	struct tstate t;
	long long tick = tick_ms(passes), next;
	char pid[16];
	FILE *o;
	int n, np;

	memset(&d, 0, sizeof(d));
	d.pon_state = -1;
	d.tick_ms = tick;
	pr_init(&d.rec);
#ifdef ODI_DEBUG
	ladder_init(&d.ladder);
#endif
	stop = 0;
	signal(SIGTERM, on_term);
	signal(SIGINT, on_term);
	signal(SIGHUP, SIG_IGN);
	signal(SIGPIPE, SIG_IGN);
	if (ensure_dir(odi_path(P_RUNDIR)))
		return err1("%s: %s", odi_path(P_RUNDIR), strerror(errno));
	snprintf(pid, sizeof(pid), "%d\n", (int)getpid());
	if (atomic_write(odi_path(P_DAEMONPID), pid, strlen(pid)) < 0)
		return err1("%s: %s", odi_path(P_DAEMONPID), strerror(errno));
	if (!(o = logd_stream(echo)))
		return err1("logd_stream: %s", strerror(errno));
	if (load_running(&ca) < 0)
		cfg_init(&ca);
	/* the running config: vlan.* change only with a reboot */
	pv_safe = safe_active(NULL, 0);
	pv_on = !pv_safe && !strcmp(cfg_str(&ca, K("vlan.mode")), "pvid");
	if (pv_on) {
		pv_init(&pv, (int)cfg_int(&ca, K("vlan.vid")), pv_boot_vid(&ca));
		(void)pv_publish(&pv);
	} else {
		(void)l2w_load(&d.watch); /* a daemon started again in this boot */
	}
	dns_init(&dns);
	agent_dns(&dns);
	sntp_init(&ntp);
	ntp.on_sync = on_sync;
	tstate_load(&t);
	ntp.synced = t.st == TS_SYNCED; /* a restarted daemon: slew from now on */
	logd_start(&logs, h, &ca, o);
	fprintf(o, "odi daemon: started\n");
	started_ms = mono_ms();
	health_done = safe_active(NULL, 0); /* safe mode is cleared by hand only */
	{
		const char *hs = getenv("ODI_SAFE_HEALTHY_S"); /* tests */

		healthy_ms = (hs ? str_num(hs, 0, 86400) : SAFE_HEALTHY_S) * 1000;
	}
	agent_start(h, o);
	attnd_start(h);
	if (pv_on)
		ev_stat.vlan_vid = pv.cur; /* after agent_start, which clears ev_stat */
	next = mono_ms();
	for (n = 1; !stop && (!passes || n <= passes);) {
		long long now = mono_ms();

		np = logd_pollfds(&logs, pf, 3);
		np += dns_pollfds(&dns, pf + np, DNS_MAX_NAMES);
		if (ntp.fd >= 0) {
			pf[np].fd = ntp.fd;
			pf[np].events = POLLIN;
			pf[np++].revents = 0;
		}
		if (agent_fd() >= 0) {
			pf[np].fd = agent_fd();
			pf[np].events = POLLIN;
			pf[np++].revents = 0;
		}
		metrics_pollfd(&pf[np]); /* last, and not input()'s: fd -1 when none */
		if (poll(pf, (nfds_t)np + 1, next > now ? (int)(next - now) : 0) > 0)
			input(h, pf, np);
		metrics_io(&pf[np]);
		if ((now = mono_ms()) >= next) {
			pass(h, &d, n++, o);
			next += tick;
			if (next < now)
				next = now + tick; /* a slow pass: no catching up */
		}
		logd_forward(&logs, &dns, mono_ms());
	}
	agent_stop(h, o);
	unlink(odi_path(P_RECOVERY));
	unlink(odi_path(P_DAEMONPID));
	unlink(odi_path(P_ATTN));
	if (null_out)
		fclose(null_out);
	null_out = NULL;
	fprintf(o, "odi daemon: stopped\n");
	fclose(o);
	sntp_close(&ntp);
	dns_close(&dns);
	logd_stop(&logs);
	return 0;
}
