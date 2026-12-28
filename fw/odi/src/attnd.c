/* odi daemon's watch for attn.h's list; see attnd.h. */
#include "attnd.h"

#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include "attn.h"
#include "ctl.h"
#include "datapath.h"
#include "events.h"
#include "fw.h"
#include "guard.h"
#include "safe.h"
#include "show.h"
#include "util.h"

/* A file's identity: any write of odi's (a rename) changes it. */
struct fid {
	long long mtime, size, ino;
};

static struct fid fid(int which)
{
	struct fid f = { -1, -1, -1 };
	struct stat st;

	if (!stat(odi_path(which), &st)) {
		f.mtime = (long long)st.st_mtime * 1000000000LL + st.st_mtim.tv_nsec;
		f.size = (long long)st.st_size;
		f.ino = (long long)st.st_ino;
	}
	return f;
}

/* 1 when which is not as *was has it, which it then does. */
static int changed(int which, struct fid *was)
{
	struct fid now = fid(which);

	if (now.mtime == was->mtime && now.size == was->size && now.ino == was->ino)
		return 0;
	*was = now;
	return 1;
}

static int there(int which)
{
	return access(odi_path(which), F_OK) == 0;
}

/* ---- settings that wait: read only when a file changed ---- */

static struct fid f_startup, f_applied;
static int cfg_seen;

static void config_items(void)
{
	int keys[REG_MAX], n, k;
	char b[AT_TEXT];
	size_t o = 0;

	/* both looked at: no || between them */
	k = changed(P_STARTUP, &f_startup);
	k += changed(P_APPLIED, &f_applied);
	if (cfg_seen && !k)
		return;
	cfg_seen = 1;
	n = reboot_pending(keys);
	at_set(AT_NEXTCFG, n == -2,
	       "odi.toml cannot be used as it is: the next boot would run on built-in defaults, "
	       "without the identity (odi config diff startup says why)");
	b[0] = 0;
	for (k = 0; k < n && o < sizeof(b); k++)
		o += (size_t)snprintf(b + o, sizeof(b) - o, "%s%s", k ? ", " : "",
				      reg_keys[keys[k]].path);
	at_set(AT_CONFIG, n > 0, "changed settings: %.250s; a reboot puts them into use", b);
}

/* ---- images ---- */

static struct fid f_mark, f_lost, f_bankset;
static int fw_seen;

/* Running bank from /proc/cmdline, the others from the U-Boot
 * environment: 32 KB mapped only while it is read. */
static void banks(const struct hw_ro *h)
{
	struct banks b;
	struct envpair *ep;
	char err[128];
	const char *v;

	ev_stat.bank_running = fw_banks(h, &b, err, sizeof(err)) ? -1 : b.running;
	ev_stat.bank_committed = ev_stat.bank_try = -1;
	/* fd -1: what MAP_ANONYMOUS asks for (cppcheck's posix model wants >= 0) */
	/* cppcheck-suppress invalidFunctionArg */
	ep = mmap(NULL, sizeof(*ep), PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	if (ep == MAP_FAILED)
		return;
	if (!env_load(h, ep) && ep->pick >= 0) {
		if ((v = env_get(&ep->e[ep->pick], "sw_commit")) && (v[0] == '0' || v[0] == '1') &&
		    !v[1])
			ev_stat.bank_committed = v[0] - '0';
		if ((v = env_get(&ep->e[ep->pick], "sw_tryactive")) &&
		    (v[0] == '0' || v[0] == '1') && !v[1])
			ev_stat.bank_try = v[0] - '0';
	}
	munmap(ep, sizeof(*ep));
}

/* The marker (fw.h) once sw_tryactive is used up: the trial runs, or
 * was, or was called off before any boot. -1 when a trial that was could
 * not be kept in the run file: to be tried again. */
static int trial_marker(const struct trial *m)
{
	int run = ev_stat.bank_running, com = ev_stat.bank_committed;

	if (run < 0 || com < 0 || ev_stat.bank_try >= 0)
		return 0;
	if (run == m->bank) {
		if (com == run) /* committed by hand */
			unlink(odi_path(P_TRIALMARK));
		return 0;
	}
	/* Only at the first look of a boot: later, no boot came between. The
	 * run file first, so that a power cut loses nothing. */
	if (!fw_seen && !there(P_TRIALLOST) && trial_save(P_TRIALLOST, m))
		return -1;
	unlink(odi_path(P_TRIALMARK));
	return 0;
}

/* The items of the banks, as banks() read them. */
static void bank_items(void)
{
	int run = ev_stat.bank_running, com = ev_stat.bank_committed, armed = ev_stat.bank_try, k;
	struct trial m, l;
	int have = !trial_load(P_TRIALMARK, &m);

	at_set(AT_IMAGE, com < 0 ? -1 : armed >= 0,
	       "%s in bank %d is armed: the next boot tries it once; the boot after that goes back "
	       "to bank %d unless it is committed",
	       have && m.bank == armed && m.version[0] ? m.version : "an image (version not recorded)",
	       armed, com);
	at_set(AT_TRIAL, com < 0 || run < 0 ? -1 : run != com,
	       "bank %d runs on trial, not committed: a reboot goes back to bank %d; keep it: "
	       "odi system firmware install --commit",
	       run, com);
	k = trial_load(P_TRIALLOST, &l) == 0;
	at_set(AT_TRIALFAIL, k,
	       "%s in bank %d was booted on trial and is not running: bank %d is back; %s%.200s",
	       l.version[0] ? l.version : "an image (version not recorded)", l.bank, l.from,
	       l.why[0] ? "its trial guard rebooted: "
			: "its trial guard recorded no failure, and it was not committed",
	       l.why);
}

void attnd_banks(const struct hw_ro *h)
{
	banks(h);
	bank_items();
}

static void fw_items(const struct hw *h, int pass)
{
	struct hw_ro ro = hw_readonly(h);
	struct trial m;
	int k, kept = 0;

	k = changed(P_TRIALMARK, &f_mark);
	k += changed(P_TRIALLOST, &f_lost);
	k += changed(P_BANKSET, &f_bankset);
	if (fw_seen && !k && pass % 300)
		return;
	banks(&ro);
	if (!trial_load(P_TRIALMARK, &m))
		kept = trial_marker(&m);
	if (ev_stat.bank_committed >= 0 && !kept)
		fw_seen = 1;
	bank_items();
}

/* ---- this boot ---- */

static int init_seen;

static void init_items(void)
{
	struct ghealth x;

	if (init_seen)
		return;
	guard_init_read(&x);
	if (!x.init_done)
		return;
	init_seen = 1;
	at_set(AT_CFGFILE, strstr(x.init_steps, INIT_TOML) != NULL,
	       "odi.toml could not be used at boot: this boot runs on built-in defaults, without "
	       "the identity; the lines of odi init in the log say why");
	/* with neither of those the identity is gone too: that is said */
	at_set(AT_NOID,
	       strstr(x.init_steps, INIT_NOID) && at_on(AT_CFGFILE) != 1 && at_on(AT_CFGFS) != 1,
	       "identity.gpon_sn was not set at boot, so omci_app was not started: no service; set "
	       "it, then reboot");
	/* these have items of their own */
	{
		char b[sizeof(x.init_steps)] = "";
		char *s, *save = NULL;
		size_t o = 0;

		for (s = strtok_r(x.init_steps, ",", &save); s; s = strtok_r(NULL, ",", &save)) {
			s += *s == ' ';
			if (!strcmp(s, INIT_TOML) || !strcmp(s, INIT_CFGFS) || !strcmp(s, INIT_NOID))
				continue;
			o += (size_t)snprintf(b + o, sizeof(b) - o, "%s%s", o ? ", " : "", s);
		}
		at_set(
		    AT_INIT, o > 0,
		    "odi init failed at: %s; what it did not set up stays so until a reboot runs "
		    "it again (odi log has the errors)",
		    b);
	}
}

static void boot_items(void)
{
	char why[128] = "";

	at_set(AT_SAFE, safe_active(why, sizeof(why)),
	       "%.110s; odi.toml is not in use and omci_app is not started: no service; "
	       "leave it: odi system safe-mode off, then reboot",
	       why);
	at_set(AT_CFGFS, there(P_CFGFAIL),
	       "the config partition did not mount at boot: this boot runs on built-in defaults, "
	       "without the identity, and saves nothing; odi does not format it");
}

static void confirm_item(const struct cstate *s)
{
	if (s->st == CS_TRIAL)
		at_set(AT_CONFIRM, 1,
		       "this boot tries a changed config: odi reboots with the one before it %u s "
		       "after boot unless odi config confirm comes first",
		       s->timeout);
	else
		at_set(
		    AT_CONFIRM, s->st == CS_ARMED,
		    "a config apply is not confirmed: odi goes back to the config before it %u s "
		    "after the apply unless odi config confirm comes first",
		    s->timeout);
}

/* ---- the clock, the log ---- */

#define CLOCK_GRACE 300 /* s from the daemon's start to the first sync */

static long long started;

void attnd_clock(const struct sntpc *n, const struct tstate *t, long long from, long long now)
{
	int was = at_on(AT_CLOCK) == 1;

	if (!n->nsrv) {
		at_set(AT_CLOCK, 0, "-");
		return;
	}
	if (t->st != TS_SYNCED) {
		if (now - from >= CLOCK_GRACE && !was) {
			at_set(AT_CLOCK, 1,
			       "no NTP server has set the clock since boot (last: %s): log lines "
			       "carry the uptime, not the time",
			       t->err[0] ? t->err : "no attempt finished");
			at_since(AT_CLOCK, from);
		}
		return;
	}
	if (now - t->sync_mono <= 2 * n->interval_ms / 1000 + 900) {
		at_set(AT_CLOCK, 0, "-");
	} else if (!was) {
		at_set(AT_CLOCK, 1,
		       "no NTP server has answered for more than two ntp.interval (last: %s): the "
		       "clock runs on its own",
		       t->err[0] ? t->err : "no attempt finished");
		at_since(AT_CLOCK, t->sync_mono);
	}
}

#define TARGET_GRACE 60 /* s: a boot's first lookups, a link that comes up */

void attnd_log(const struct logd *l, long long ms)
{
	const struct logd_target *bad = NULL;
	long long since = 0;
	int k, n = 0;

	for (k = 0; k < l->nt; k++) {
		const struct logd_target *t = &l->t[k];

		if (!t->bad_since || ms - t->bad_since < TARGET_GRACE * 1000LL)
			continue;
		if (!n++) {
			bad = t;
			since = t->bad_since / 1000;
		}
	}
	if (!bad) {
		at_set(AT_LOGTARGET, 0, "-");
		return;
	}
	k = at_on(AT_LOGTARGET) == 1;
	at_set(AT_LOGTARGET, 1,
	       "no log line can be sent to %s (%s)%s: they wait in the ring in RAM, the oldest are "
	       "lost when it is full",
	       bad->spec, bad->err, n > 1 ? " and other log.targets" : "");
	if (!k)
		at_since(AT_LOGTARGET, since);
}

/* ---- VLANs left behind ----
 * With a forwarding engine that only ever adds the LAN port to a VLAN
 * (dp_vlan_stays): one that a rule of the OLT gave it stays until a reboot. */

#define OLD_MAX 8
static int old[OLD_MAX], nold, vid_now;
static int old_unsaved; /* the last write failed: again at the next pass */

static void old_item(void)
{
	char b[64] = "", to[32] = "";
	size_t o = 0;
	int k;

	for (k = 0; k < nold; k++)
		o += (size_t)snprintf(b + o, sizeof(b) - o, "%s%d", k ? ", " : "", old[k]);
	if (vid_now)
		snprintf(to, sizeof(to), " to %d", vid_now);
	at_set(AT_OLDVLAN, nold > 0,
	       "the OLT moved the LAN port from VLAN %s%s; the LAN port stays a member of VLAN %s "
	       "until a reboot, which is all it is for",
	       b, to, b);
}

/* The list without v; 1 when it was in it. */
static int old_drop(int v)
{
	int k, n = 0, r;

	for (k = 0; k < nold; k++)
		if (old[k] != v)
			old[n++] = old[k];
	r = n != nold;
	nold = n;
	return r;
}

static void old_save(void)
{
	char b[80];
	size_t o = (size_t)snprintf(b, sizeof(b), "%d", vid_now);
	int k;

	for (k = 0; k < nold; k++)
		o += (size_t)snprintf(b + o, sizeof(b) - o, " %d", old[k]);
	b[o++] = '\n';
	old_unsaved = atomic_write(odi_path(P_OLDVID), b, o) < 0;
	old_item();
}

void attnd_moved(int from, int to)
{
	if (!dp_vlan_stays())
		return;
	(void)old_drop(to);
	(void)old_drop(from);
	if (from && from != to && nold < OLD_MAX)
		old[nold++] = from;
	vid_now = to;
	old_save();
}

void attnd_used(int v)
{
	if (old_drop(v))
		old_save();
}

/* A daemon started again in the same boot. */
static void old_load(void)
{
	char b[80], *save = NULL;
	const char *s;
	FILE *f = fopen(odi_path(P_OLDVID), "r");

	nold = vid_now = old_unsaved = 0;
	if (f) {
		if (fgets(b, sizeof(b), f) && (s = strtok_r(b, " \n", &save))) {
			vid_now = (int)str_num(s, 0, 4095);
			while (nold < OLD_MAX && (s = strtok_r(NULL, " \n", &save)))
				old[nold++] = (int)str_num(s, 0, 4095);
		}
		fclose(f);
	}
	old_item();
}

void attnd_start(const struct hw *h)
{
	at_reset();
	/* given up on nothing yet */
	at_set(AT_VLAN, 0, "-");
	at_set(AT_MGMTTRAP, 0, "-");
	at_set(AT_RULES, 0, "-");
	cfg_seen = fw_seen = init_seen = 0;
	started = mono_now();
	old_load();
	boot_items();
	fw_items(h, 0);
}

void attnd_pass(const struct hw *h, int pass, const struct cstate *s, const struct logd *l,
		const struct sntpc *n)
{
	if (s) {
		config_items();
		fw_items(h, pass);
		confirm_item(s);
	}
	init_items();
	if (old_unsaved)
		old_save();
	if (pass % 10 == 1) {
		struct tstate t;

		tstate_load(&t);
		attnd_clock(n, &t, started, mono_now());
	}
	attnd_log(l, mono_ms());
}
