/* The trial guard; see guard.h. */
#include "guard.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <signal.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <time.h>
#include <unistd.h>

#include "clock.h"
#include "ctl.h"
#include "dbg.h"
#include "fw.h"
#include "rtdrv.h"
#include "show.h"
#include "util.h"

static const char *const gname[] = { "none", "armed", "healthy", "committed", "rebooting" };

int guard_trial(const struct hw_ro *h, int *bank, char *err, size_t cap)
{
	static struct envpair ep;
	struct banks b;
	const char *c;

	if (fw_banks(h, &b, err, cap))
		return -1;
	*bank = b.running;
	if (env_load(h, &ep) || ep.pick < 0 || !(c = env_get(&ep.e[ep.pick], "sw_commit"))) {
		snprintf(err, cap, "the U-Boot environment has no sw_commit");
		return -1;
	}
	return str_num(c, INT_MIN, INT_MAX) != b.running;
}

int guard_load(struct gstate *g)
{
	char line[400];
	FILE *f = fopen(odi_path(P_GUARD), "r");
	int k;

	memset(g, 0, sizeof(*g));
	if (!f)
		return -1;
	while (fgets(line, sizeof(line), f)) {
		char *v = strchr(line, '=');

		if (!v)
			continue;
		*v++ = 0;
		v[strcspn(v, "\n")] = 0;
		if (!strcmp(line, "state")) {
			for (k = 0; k < (int)(sizeof(gname) / sizeof(gname[0])); k++)
				if (!strcmp(v, gname[k]))
					g->st = k;
		} else if (!strcmp(line, "bank")) {
			g->bank = (int)str_num(v, INT_MIN, INT_MAX);
		} else if (!strcmp(line, "armed")) {
			/* may be negative (a young monotonic clock, or a test
			 * faking elapsed time); bounded to +-2^62 so that
			 * armed + timeout and now - armed cannot overflow */
			g->armed = str_num(v, LLONG_MIN / 2, LLONG_MAX / 2);
		} else if (!strcmp(line, "timeout")) {
			g->timeout = (unsigned)str_num(v, 0, UINT_MAX);
		} else if (!strcmp(line, "omci")) {
			g->omci = (int)str_num(v, INT_MIN, INT_MAX);
		} else if (!strcmp(line, "port")) {
			g->port = (int)str_num(v, INT_MIN, INT_MAX);
		} else if (!strcmp(line, "initpid")) {
			g->initpid = (int)str_num(v, INT_MIN, INT_MAX);
		} else if (!strcmp(line, "unicast")) {
			g->unicast = str_num(v, 0, 1) != 0;
		} else if (!strcmp(line, "why")) {
			snprintf(g->why, sizeof(g->why), "%s", v);
		}
	}
	fclose(f);
	return g->st == G_NONE ? -1 : 0;
}

int guard_save(const struct gstate *g)
{
	char t[512];
	int n = snprintf(t, sizeof(t),
			 "state=%s\nbank=%d\narmed=%lld\ntimeout=%u\nomci=%d\nport=%d\n"
			 "initpid=%d\nunicast=%d\nwhy=%s\n",
			 gname[g->st], g->bank, g->armed, g->timeout, g->omci, g->port, g->initpid,
			 g->unicast, g->why);

	return atomic_write(odi_path(P_GUARD), t, (size_t)n) < 0 ? -1 : 0;
}

/* The state is written whole, from what its writer loaded: odi init's
 * guard_configure, `--commit`'s guard_stop and the guard's own checks
 * each load, change and save it under this lock, or one of them saves
 * over a change another made in between (the guard saving its first
 * unicast over the timeout odi init has just set). The fd, or -1. */
static int glock(void)
{
	int fd = open(odi_path(P_GUARDLOCK), O_RDWR | O_CREAT | O_CLOEXEC, 0600);

	if (fd >= 0 && flock(fd, LOCK_EX) < 0) {
		close(fd);
		return -1;
	}
	return fd;
}

/* A LISTEN socket on port in /proc/net/tcp or tcp6. */
static int listening(const struct hw_ro *h, int port)
{
	static const char *const files[] = { "/proc/net/tcp", "/proc/net/tcp6" };
	static char buf[8192];
	unsigned f;

	for (f = 0; f < 2; f++) {
		long n = h->read_file(h->ctx, files[f], buf, sizeof(buf) - 1);
		const char *line, *p;

		if (n <= 0)
			continue;
		buf[n] = 0;
		for (line = buf; line; line = (p = strchr(line, '\n')) ? p + 1 : NULL) {
			unsigned long lport, st;
			const char *c = strchr(line, ':'), *q;
			char *end;

			/* "  0: 00000000:0016 00000000:0000 0A ...": the local
			 * port, then (after the remote address) the state */
			if (!c || !(c = strchr(c + 1, ':')))
				continue;
			lport = strtoul(c + 1, &end, 16);
			if (end == c + 1 || *end != ' ' || !(q = strchr(end + 1, ' ')))
				continue;
			st = strtoul(q, &end, 16);
			if (end != q && port >= 0 && lport == (unsigned long)port && st == 0x0a)
				return 1;
		}
	}
	return 0;
}

void guard_frames(const struct hw *h, struct gframes *fr)
{
	unsigned char f[14], mac[6];
	char s[32];
	long n;
	int k, host;

	if (fr->seen)
		return;
	/* read each time: odi init sets the MAC after the guard starts */
	n = h->read_file(h->ctx, "/sys/class/net/br0/address", s, sizeof(s) - 1);
	if (n < 17) {
		fr->err = n < 0 ? (int)n : -EINVAL;
		return;
	}
	s[17] = 0;
	if (parse_mac(s, mac)) {
		fr->err = -EINVAL;
		return;
	}
	/* bounded: a busy port can't keep the guard from its other checks */
	for (k = 0; k < 256; k++) {
		host = 0;
		n = h->frame_recv(h->ctx, "br0", f, sizeof(f), &host);
		if (n <= 0) {
			fr->err = (int)n;
			return;
		}
		fr->err = 0;
		if (host && n >= 6 && !memcmp(f, mac, 6)) {
			fr->seen = 1;
			h->frame_recv(h->ctx, NULL, f, sizeof(f), &host);
			return;
		}
		fr->other++;
	}
}

void guard_init_read(struct ghealth *x)
{
	char b[16];
	FILE *f = fopen(odi_path(P_INITDONE), "r");

	x->init_done = x->init_fails = 0;
	x->init_steps[0] = 0;
	if (!f)
		return;
	if (fgets(b, sizeof(b), f)) {
		x->init_done = 1;
		x->init_fails = (int)str_num(b, INT_MIN, INT_MAX);
		if (fgets(x->init_steps, sizeof(x->init_steps), f))
			x->init_steps[strcspn(x->init_steps, "\n")] = 0;
	}
	fclose(f);
}

void guard_health(const struct hw_ro *h, const struct gstate *g, const struct gframes *fr,
		  struct ghealth *x)
{
	memset(x, 0, sizeof(*x));
	guard_init_read(x);
	x->ssh = listening(h, g->port);
	x->daemon = daemon_pid() > 0;
	x->omci = h->find_pid(h->ctx, "omci_app") > 0;
	x->link = rt_host_link(&h->rt, x->link_why, sizeof(x->link_why));
	x->unicast = g->unicast || (fr && fr->seen);
	if (fr && fr->err)
		snprintf(x->uni_why, sizeof(x->uni_why), "link %s, br0 unreadable: %s",
			 x->link ? "up" : "down", strerror(-fr->err));
	else
		snprintf(x->uni_why, sizeof(x->uni_why), "link %s, %lu other frame%s",
			 x->link ? "up" : "down", fr ? fr->other : 0UL,
			 fr && fr->other == 1 ? "" : "s");
}

/* Appends s to out, which holds o bytes, after ", " unless first. */
static size_t add(char *out, size_t cap, size_t o, const char *s)
{
	if (o < cap)
		o += (size_t)snprintf(out + o, cap - o, "%s%s", o ? ", " : "", s);
	return o;
}

static void missing(const struct gstate *g, const struct ghealth *x, char *out, size_t cap)
{
	char t[128];
	size_t o = 0;

	out[0] = 0;
	if (!x->init_done)
		o = add(out, cap, o, "odi init not finished");
	if (!x->ssh)
		o = add(out, cap, o, "nothing listening on the SSH port");
	if (!x->daemon)
		o = add(out, cap, o, "odi daemon not running");
	if (g->omci && !x->omci)
		o = add(out, cap, o, "omci_app not running");
	if (!x->link) {
		snprintf(t, sizeof(t), "no host link (%s)", x->link_why);
		o = add(out, cap, o, t);
	}
	if (!x->unicast) {
		snprintf(t, sizeof(t), "no unicast to br0 (%s)", x->uni_why);
		add(out, cap, o, t);
	}
}

int guard_decide(const struct gstate *g, const struct ghealth *x, int init_gone, long long now,
		 char *why, size_t cap)
{
	char m[320];

	if (x->init_done && x->init_fails != 0) {
		snprintf(why, cap, "odi init finished with %d failure%s%s%s", x->init_fails,
			 x->init_fails == 1 ? "" : "s", x->init_steps[0] ? ": " : "", x->init_steps);
		return GA_REBOOT;
	}
	if (!x->init_done && init_gone) {
		snprintf(why, cap, "odi init died before finishing");
		return GA_REBOOT;
	}
	if (x->init_done && x->ssh && x->daemon && (!g->omci || x->omci) && x->link && x->unicast)
		return GA_OK;
	if (now >= g->armed + (long long)g->timeout) {
		missing(g, x, m, sizeof(m));
		snprintf(why, cap, "not healthy after %u s: %s", g->timeout, m);
		return GA_REBOOT;
	}
	return GA_WAIT;
}

enum { TICK_WAIT, TICK_STOP, TICK_REBOOT };

/* One check, under glock(), by the guard odi init initpid armed:
 * TICK_REBOOT once the state says so. */
static int guard_tick(const struct hw *h, int initpid, struct gframes *fr, int *good)
{
	struct hw_ro ro = hw_readonly(h);
	struct gstate g;
	struct ghealth x;
	char err[128], why[320];
	int bank, a, gone;

	/* not armed, or armed by another odi init: not this guard's */
	if (guard_load(&g) || g.st != G_ARMED || g.initpid != initpid)
		return TICK_STOP;
	/* committed meanwhile (sw_commit is the running bank now) */
	if (guard_trial(&ro, &bank, err, sizeof(err)) == 0) {
		g.st = G_COMMITTED;
		guard_save(&g);
		return TICK_STOP;
	}
	/* before init-done is read: odi init writes that, then exits, so one
	 * that was gone here and left none died */
	gone = getppid() != g.initpid;
	/* once seen, kept in the state for `odi system firmware status` */
	guard_frames(h, fr);
	if (fr->seen && !g.unicast) {
		g.unicast = 1;
		guard_save(&g);
	}
	guard_health(&ro, &g, fr, &x);
	a = guard_decide(&g, &x, gone, mono_now(), why, sizeof(why));
	if (a == GA_OK) {
		if (++*good < 2)
			return TICK_WAIT;
		g.st = G_HEALTHY;
		guard_save(&g);
		kmsg_line(5,
			  "odi: trial guard: bank %d is healthy; make it permanent with "
			  "`odi system firmware install --commit`",
			  g.bank);
		return TICK_STOP;
	}
	*good = 0;
	if (a != GA_REBOOT)
		return TICK_WAIT;
	g.st = G_REBOOT;
	snprintf(g.why, sizeof(g.why), "%s", why);
	guard_save(&g);
	trial_why(g.bank, why);
	kmsg_line(2, "odi: trial guard: %s; rebooting to the committed bank (trial bank %d)", why,
		  g.bank);
#ifdef ODI_DEBUG
	{
		char r[352];

		snprintf(r, sizeof(r), "trial guard: %s", why);
		dbg_reboot(r);
	}
#endif
	return TICK_REBOOT;
}

static void guard_loop(const struct hw *h, int initpid)
{
	const char *e = getenv("ODI_GUARD_TICK_MS");
	long ms = e ? (long)str_num(e, 1, 3600000) : 5000;
	struct timespec ts;
	struct gframes fr;
	int good = 0, lk, t;

	ts.tv_sec = ms / 1000;
	ts.tv_nsec = (ms % 1000) * 1000000L;
	memset(&fr, 0, sizeof(fr));
	for (;;) {
		nanosleep(&ts, NULL);
		if ((lk = glock()) < 0)
			return;
		t = guard_tick(h, initpid, &fr, &good);
		close(lk);
		if (t == TICK_REBOOT)
			sys_reboot(h);
		if (t != TICK_WAIT)
			return;
	}
}

/* Closes every fd above 2 that the process has open, as /proc/self/fd
 * lists them: only those, so no close lands on a number that is not
 * open. Below the fd limit: a tool watching the process (valgrind) may
 * keep its own above it. */
static void close_inherited(void)
{
	long max = sysconf(_SC_OPEN_MAX);
	int fds[64], n, k;

	do {
		DIR *d = opendir("/proc/self/fd");
		const struct dirent *e;

		if (!d)
			return;
		n = 0;
		while (n < (int)(sizeof(fds) / sizeof(fds[0])) && (e = readdir(d))) {
			int fd = e->d_name[0] >= '0' && e->d_name[0] <= '9'
				     ? (int)str_num(e->d_name, -1, INT_MAX)
				     : -1;

			if (fd > 2 && fd != dirfd(d) && (max < 0 || fd < max))
				fds[n++] = fd;
		}
		closedir(d);
		for (k = 0; k < n; k++)
			close(fds[k]);
	} while (n == (int)(sizeof(fds) / sizeof(fds[0])));
}

int guard_arm(const struct hw *h, int bank, unsigned timeout, int omci, int port)
{
	struct gstate g;
	pid_t c;
	int fd, r;

	memset(&g, 0, sizeof(g));
	g.st = G_ARMED;
	g.bank = bank;
	g.armed = mono_now();
	g.timeout = timeout;
	g.omci = omci;
	g.port = port;
	g.initpid = (int)getpid();
	if ((fd = glock()) < 0)
		return -1;
	r = guard_save(&g);
	close(fd);
	if (r)
		return -1;
	fflush(NULL);
	if ((c = fork()) < 0)
		return -1;
	if (c > 0)
		return 0;
	/* The guard: no terminal, nothing inherited it could block on. */
	signal(SIGHUP, SIG_IGN);
	signal(SIGINT, SIG_IGN);
	if ((fd = open("/dev/null", O_RDWR)) >= 0) {
		dup2(fd, 0);
		dup2(fd, 1);
		dup2(fd, 2);
	}
	/* Nothing else from odi init (the /dev/null fd above included), above
	 * all not the run-directory lock (a guard holding it would block every
	 * odi command, --commit too): that one by its owner, whatever
	 * /proc says. */
	unlock_run();
	close_inherited();
	guard_loop(h, g.initpid);
	_exit(0);
}

void guard_configure(unsigned timeout, int omci, int port)
{
	struct gstate g;
	int lk = glock();

	if (lk < 0)
		return;
	if (guard_load(&g) == 0 && g.st == G_ARMED) {
		g.timeout = timeout;
		g.omci = omci;
		g.port = port;
		guard_save(&g);
	}
	close(lk);
}

void guard_init_done(int fails, const char *steps)
{
	char t[224];
	int n = snprintf(t, sizeof(t), "%d\n%.191s%s", fails, steps, *steps ? "\n" : "");

	atomic_write(odi_path(P_INITDONE), t, (size_t)n);
}

int guard_active(void)
{
	struct gstate g;

	return guard_load(&g) == 0 && (g.st == G_ARMED || g.st == G_HEALTHY);
}

int guard_stop(void)
{
	struct gstate g;
	int lk = glock(), r = 0;

	if (lk < 0)
		return 0;
	if (guard_load(&g) == 0) {
		r = g.st == G_COMMITTED;
		if (g.st == G_ARMED || g.st == G_HEALTHY) {
			g.st = G_COMMITTED;
			r = guard_save(&g) == 0;
		}
	}
	close(lk);
	return r;
}

void guard_status(const struct hw_ro *h, int running, int commit, FILE *o)
{
	struct gstate g;
	struct ghealth x;

	if (running == commit) {
		fprintf(o, "trial       no (bank %d is committed)\n", running);
		return;
	}
	fprintf(o, "trial       yes: bank %d runs once; a reboot returns to bank %d\n", running,
		commit);
	if (guard_load(&g)) {
		fprintf(o, "guard       not armed (no %s)\n", odi_path(P_GUARD));
		return;
	}
	switch (g.st) {
	case G_ARMED: {
		long long left = g.armed + (long long)g.timeout - mono_now();

		guard_health(h, &g, NULL, &x);
		fprintf(o, "guard       armed: reboots in %lld s unless healthy (timeout %u s)\n",
			left > 0 ? left : 0, g.timeout);
		fprintf(o,
			"  health    init %s, ssh %s, daemon %s, omci_app %s%s, host link %s%s%s, "
			"host unicast %s\n",
			!x.init_done   ? "running"
			: x.init_fails ? "failed"
				       : "ok",
			x.ssh ? "ok" : "missing", x.daemon ? "ok" : "missing",
			x.omci ? "ok" : "missing", g.omci ? "" : " (not required)",
			x.link ? "ok" : "down (", x.link ? "" : x.link_why, x.link ? "" : ")",
			x.unicast ? "ok" : "none yet");
		break;
	}
	case G_HEALTHY: fprintf(o, "guard       stood down: the boot was healthy\n"); break;
	case G_COMMITTED: fprintf(o, "guard       stopped: committed\n"); break;
	default: fprintf(o, "guard       rebooting: %s\n", g.why); break;
	}
	if (g.st == G_ARMED || g.st == G_HEALTHY)
		fprintf(o, "  keep it:  odi system firmware install --commit\n");
}
