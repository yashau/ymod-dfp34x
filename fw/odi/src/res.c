/* Resource use; see res.h. */
#include "res.h"

#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "util.h"

/* ---- text ---- */

/* The largest value taken: times a page size it still fits. */
#define NUM_MAX (1LL << 50)

/* The number at *s, blanks before it skipped, and *s behind it. A text cut
 * inside a number ends right behind it: the callers want one more
 * character. 0, or -1. */
static int num(const char **s, long long *v)
{
	const char *p = *s;
	long long n = 0;

	while (*p == ' ')
		p++;
	if (*p < '0' || *p > '9')
		return -1;
	for (; *p >= '0' && *p <= '9'; p++)
		if ((n = n * 10 + (*p - '0')) > NUM_MAX)
			return -1;
	*s = p;
	*v = n;
	return 0;
}

/* "<n>.<2 digits>" and a blank: hundredths, or -1. */
static long long hundredths(const char **s)
{
	long long a;
	const char *p;

	if (num(s, &a) || **s != '.')
		return -1;
	p = ++*s;
	if (p[0] < '0' || p[0] > '9' || p[1] < '0' || p[1] > '9' || p[2] != ' ')
		return -1;
	*s = p + 2;
	return a * 100 + 10LL * (p[0] - '0') + (p[1] - '0');
}

void res_meminfo(const char *t, long long mem[RM_N])
{
	static const char *const keys[RM_N] = { "MemTotal:", "MemFree:",      "Buffers:",
						"Cached:",   "SReclaimable:", "SUnreclaim:" };
	int k;

	for (k = 0; k < RM_N; k++)
		mem[k] = -1;
	for (; t && *t; t = strchr(t, '\n'), t = t ? t + 1 : t) {
		for (k = 0; k < RM_N; k++) {
			size_t l = strlen(keys[k]);
			const char *p = t + l;
			long long v;

			if (strncmp(t, keys[k], l))
				continue;
			if (!num(&p, &v) && !strncmp(p, " kB\n", 4))
				mem[k] = v;
			break;
		}
	}
}

void res_stat(const char *t, long long cpu[RC_N])
{
	const char *p;
	long long v;
	int k;

	for (k = 0; k < RC_N; k++)
		cpu[k] = -1;
	if (strncmp(t, "cpu ", 4) != 0)
		return;
	p = t + 4;
	for (k = 0; k < RC_N && !num(&p, &v) && (*p == ' ' || *p == '\n'); k++)
		cpu[k] = v;
}

void res_loadavg(const char *t, long long load[3])
{
	int k;

	load[0] = load[1] = load[2] = -1;
	for (k = 0; k < 3 && (load[k] = hundredths(&t)) >= 0; k++)
		;
}

long long res_uptime(const char *t)
{
	return hundredths(&t);
}

/* "<pid> (<comm>) <state> <ppid> ...": after the state, utime is the 11th
 * number, stime the 12th, starttime the 19th, rss the 21st (proc(5)'s
 * fields 14, 15, 22 and 24). Some between may be negative. */
int res_pidstat(const char *t, const char *comm, struct res_pid *p)
{
	const char *l = strchr(t, '('), *r = strrchr(t, ')'); /* comm may hold a ')' */
	long long v = 0;
	int k;

	if (!l || !r || r < l || (size_t)(r - l - 1) != strlen(comm) ||
	    strncmp(l + 1, comm, strlen(comm)) != 0 || r[1] != ' ' || !r[2] || r[3] != ' ')
		return -1;
	t = r + 3;
	for (k = 1; k <= 21; k++) {
		int neg;

		while (*t == ' ')
			t++;
		neg = *t == '-';
		t += neg;
		if (num(&t, &v) || *t != ' ')
			return -1;
		if ((k == 11 || k == 12) && v >> 32) /* they have 32 bits */
			return -1;
		if (neg && (k == 11 || k == 12 || k == 19 || k == 21))
			return -1;
		if (k == 11)
			p->utime = v;
		else if (k == 12)
			p->stime = v;
		else if (k == 19)
			p->start = v;
	}
	p->rss = v;
	return 0;
}

long long res_cputime(struct res_cpu *c, int pid, const struct res_pid *p)
{
	long long now[2];
	int k;

	now[0] = p->utime;
	now[1] = p->stime;
	if (c->pid != pid || c->start != p->start) {
		memset(c, 0, sizeof(*c));
		c->pid = pid;
		c->start = p->start;
	}
	for (k = 0; k < 2; k++) {
		/* less than before: wrapped, when by half the range; else not
		 * believed */
		if (c->last[k] - now[k] > 1LL << 31)
			c->high[k] += 1LL << 32;
		else if (now[k] < c->last[k])
			now[k] = c->last[k];
		c->last[k] = now[k];
	}
	return c->high[0] + c->last[0] + c->high[1] + c->last[1];
}

/* ---- the reader ---- */

/* dropbear's default (DROPBEAR_PIDFILE); its listener writes it. */
#define SSHD_PID "/var/run/dropbear.pid"

static struct res res;
static struct res_cpu cpus[RP_N];
static long long read_at;
static int have;
static char text[2048]; /* the largest, meminfo, has about 800 bytes */

/* A file into text; "" when it can't be read. */
static const char *file(const struct hw *h, const char *path)
{
	long n = h->read_file(h->ctx, path, text, sizeof(text) - 1);

	text[n > 0 ? n : 0] = 0;
	return text;
}

/* pid 0: the caller itself. */
static void process(const struct hw *h, int k, int pid)
{
	static const char *const comm[RP_N] = { "odi", "omci_app", "dropbear" };
	char path[32];
	struct res_pid p;

	res.proc[k].rss = res.proc[k].cpu = -1;
	if (pid)
		snprintf(path, sizeof(path), "/proc/%d/stat", pid);
	else
		snprintf(path, sizeof(path), "/proc/self/stat");
	if (pid < 0 || res_pidstat(file(h, path), comm[k], &p))
		return;
	res.proc[k].rss = p.rss * (sysconf(_SC_PAGESIZE) / 1024);
	res.proc[k].cpu = res_cputime(&cpus[k], pid, &p);
}

const struct res *res_get(const struct hw *h, int omci_pid, long long now)
{
	long long size, avail;
	int n;

	if (have && now - read_at < 1000)
		return &res;
	have = 1;
	read_at = now;
	res_meminfo(file(h, "/proc/meminfo"), res.mem);
	res_stat(file(h, "/proc/stat"), res.cpu);
	res_loadavg(file(h, "/proc/loadavg"), res.load);
	res.uptime = res_uptime(file(h, "/proc/uptime"));
	n = h->count_dir(h->ctx, "/proc");
	res.procs = n > 0 ? n : -1;
	n = h->count_dir(h->ctx, "/proc/self/fd"); /* the listing's own is one */
	res.fds = n > 0 ? n - 1 : -1;
	res.cfg_size = res.cfg_free = -1;
	/* no size: not mounted, the ramfs below it (which has none) */
	if (!h->fs_space(h->ctx, odi_path(P_CFGDIR), &size, &avail) && size > 0) {
		res.cfg_size = size;
		res.cfg_free = avail;
	}
	process(h, RP_ODI, 0);
	process(h, RP_OMCI, omci_pid > 0 ? omci_pid : -1);
	n = (int)str_num(file(h, SSHD_PID), 0, 0x7fffffff);
	process(h, RP_DROPBEAR, n > 0 ? n : -1);
	return &res;
}

#ifdef ODI_FAKE_HW
void res_reset(void)
{
	have = 0;
	memset(cpus, 0, sizeof(cpus));
}
#endif
