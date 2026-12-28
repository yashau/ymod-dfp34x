/* The daemon side of logging; see logd.h. */
#include "logd.h"

#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#include "attn.h"
#include "clock.h"
#include "events.h"
#include "l2hint.h"
#include "util.h"

static struct logd *cur; /* the sink's */

/* omci.custom.me: me_00001000.so, whose no_send_alarm keeps every alarm
 * from the OLT */
#define ANIG_KEPT 0x1000

static void stamp(struct logd *l, struct lrec *r, long long kts_ms)
{
	long long now = l->h->clock_now(l->h->ctx), m = mono_ms();

	r->tq = l->tq;
	if (kts_ms >= 0 && kts_ms <= m) { /* the kernel's own time of the line */
		r->mono_ms = (unsigned)kts_ms;
		r->real_us = now - (m - kts_ms) * 1000;
	} else {
		r->mono_ms = (unsigned)m;
		r->real_us = now;
	}
}

static FILE *echo_to;

static void sink(struct lrec *r)
{
	if (echo_to) { /* --foreground, --passes: what goes in, on stderr */
		fprintf(echo_to, "%s%s%s\n", r->msg, r->sd[0] ? " " : "", r->sd);
		fflush(echo_to);
	}
	if (!cur || !cur->ring.map)
		return;
	stamp(cur, r, -1);
	ring_put(&cur->ring, r);
	cur->lines++;
}

static int open_devlog(const char *path, FILE *err)
{
	struct sockaddr_un a;
	int fd;

	memset(&a, 0, sizeof(a));
	a.sun_family = AF_UNIX;
	if (strlen(path) >= sizeof(a.sun_path)) {
		fprintf(err, "odi daemon: %s: path too long\n", path);
		return -1;
	}
	memcpy(a.sun_path, path, strlen(path) + 1);
	unlink(path);
	if ((fd = socket(AF_UNIX, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0)) < 0 ||
	    bind(fd, (struct sockaddr *)&a, sizeof(a)) < 0) {
		fprintf(err, "odi daemon: %s: %s; local syslog is not collected\n", path,
			strerror(errno));
		if (fd >= 0)
			close(fd);
		return -1;
	}
	chmod(path, 0666);
	return fd;
}

static void boot_read(struct logd *l);

void logd_boot_save(void)
{
	char b[1024];
	struct stat st;
	size_t left;
	ssize_t n;
	int in, out;

	if (access(odi_path(P_LOGRING), F_OK) == 0)
		return;
	out = open(odi_path(P_BOOTKMSG), O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0600);
	if (out < 0)
		return; /* the lines stay in the kernel's ring */
	in = open(sys_path(SP_PROCKMSG), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
	if (in >= 0 && !fstat(out, &st) && st.st_size < BOOT_KMSG_MAX) {
		left = (size_t)(BOOT_KMSG_MAX - st.st_size);
		while (left && (n = read(in, b, left < sizeof(b) ? left : sizeof(b))) > 0 &&
		       !write_all(out, b, (size_t)n))
			left -= (size_t)n;
	}
	if (in >= 0)
		close(in);
	close(out);
}

int logd_start(struct logd *l, const struct hw *h, const struct cfg *c, FILE *err)
{
	struct tstate t;
	const char *p;

	memset(l, 0, sizeof(*l));
	l->h = h;
	l->devlog = l->kmsg = l->omci = l->udp = -1;
	l->ring.fd = -1;
	tstate_load(&t);
	l->tq = t.st == TS_SYNCED ? LT_SYNCED : t.st == TS_RESTORED ? LT_RESTORED : 0;
	l->ring_kb = (unsigned)cfg_int(c, K("log.ring_kb"));
	cur = l;
	odi_log_sink = sink; /* also without a ring: the echo, and no loop through /dev/log */
	if (ring_open(&l->ring, odi_path(P_LOGRING), l->ring_kb * 1024, &l->fresh) < 0) {
		fprintf(err, "odi daemon: %s: %s; no log ring\n", odi_path(P_LOGRING),
			strerror(errno));
		l->ring.map = NULL;
		return -1;
	}
	boot_read(l);
	l->devlog = open_devlog(sys_path(SP_DEVLOG), err);
	p = sys_path(SP_PROCKMSG);
	if ((l->kmsg = open(p, O_RDONLY | O_NONBLOCK | O_CLOEXEC)) < 0 && errno != ENOENT)
		fprintf(err, "odi daemon: %s: %s; the kernel log is not collected\n", p,
			strerror(errno));
	p = odi_path(P_OMCIOUT);
	if ((mkfifo(p, 0600) < 0 && errno != EEXIST) ||
	    (l->omci = open(p, O_RDWR | O_NONBLOCK | O_CLOEXEC)) < 0)
		fprintf(err, "odi daemon: %s: %s; omci_app's output is not collected\n", p,
			strerror(errno));
	if ((l->udp = socket(AF_INET, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0)) < 0)
		fprintf(err, "odi daemon: syslog socket: %s\n", strerror(errno));
	logd_config(l, c);
	return 0;
}

void logd_config(struct logd *l, const struct cfg *c)
{
	struct logd_target nt[LOGD_TARGETS];
	unsigned kb = (unsigned)cfg_int(c, K("log.ring_kb")), i, n;
	const char *hn = cfg_str_or_host(c, K("log.hostname"));
	int k, first = !l->nt && !l->host[0];

	if (kb != l->ring_kb && l->ring.map) {
		struct ring nr;
		int fresh;

		if (ring_open(&nr, odi_path(P_LOGRING), kb * 1024, &fresh) == 0) {
			ring_close(&l->ring);
			l->ring = nr;
			l->ring_kb = kb;
			for (k = 0; k < l->nt; k++)
				l->t[k].pos = ring_head(&l->ring);
			odi_log(LS_NOTICE, "log", NULL, "log ring is now %u KiB", kb);
		}
	}
	l->fmt = enum_index(en_log_format, cfg_str(c, K("log.format")));
	l->level = enum_index(en_log_level, cfg_str(c, K("log.level")));
	l->anig_kept = (cfg_int(c, K("omci.custom.me")) & ANIG_KEPT) != 0;
	/* never the GPON serial: it would go to every collector */
	snprintf(l->host, sizeof(l->host), "%s", hn);
	n = cfg_list_n(c, K("log.targets"));
	memset(nt, 0, sizeof(nt));
	for (i = 0; i < n && i < LOGD_TARGETS; i++) {
		struct logd_target *t = &nt[i];

		snprintf(t->spec, sizeof(t->spec), "%s", cfg_list_item(c, K("log.targets"), i));
		t->port = 514;
		if (parse_host_port(t->spec, t->host, sizeof(t->host), &t->port))
			t->host[0] = 0;
		/* a target this daemon already had keeps its place; at boot
		 * (the daemon's first config, a fresh ring) a target starts
		 * with what the ring holds, so the boot's lines reach it;
		 * otherwise with new lines only: after a restart the old ones
		 * went out before, and a target added by config apply would
		 * get the whole ring at once */
		t->pos = first && l->fresh ? ring_tail(&l->ring) : ring_head(&l->ring);
		for (k = 0; k < l->nt; k++)
			if (!strcmp(l->t[k].spec, t->spec))
				*t = l->t[k];
	}
	memcpy(l->t, nt, sizeof(nt));
	l->nt = (int)i;
}

int logd_pollfds(const struct logd *l, struct pollfd *pf, int max)
{
	const int fds[3] = { l->devlog, l->kmsg, l->omci };
	int k, n = 0;

	for (k = 0; k < 3 && n < max; k++)
		if (fds[k] >= 0) {
			pf[n].fd = fds[k];
			pf[n].events = POLLIN;
			pf[n++].revents = 0;
		}
	return n;
}

/* read_lines() callback: omci_line_in edits its line, so s is not const */
/* cppcheck-suppress constParameterCallback */
static void kmsg_line_in(struct logd *l, char *s)
{
	struct lrec r;
	long long kts;

	log_parse_kmsg(s, &r, &kts);
	if (l2_kmsg(r.msg)) /* the scan of the OLT's VLAN rules (l2hint.h) */
		return;
	stamp(l, &r, kts);
	ring_put(&l->ring, &r);
	l->lines++;
}

/* What omci_app prints when its transceiver monitor finds Rx power, Tx
 * power or laser bias on the other side of an ANI-G threshold (compared
 * every second in O5, without hysteresis) and ANIG_KEPT is set. No line says which reading, which way or when: they wait in
 * its 4 KiB stdout buffer, 111 of them if nothing else is printed.
 * Without that bit it is a send that failed, and logged as it is. */
#define ANIG_LINE "Send alarm notify fail: Anig, 0x8001"
#define ANIG_EVERY 3600000 /* ms */

static void omci_put(struct logd *l, const char *s)
{
	struct lrec r;

	memset(&r, 0, sizeof(r));
	r.pri = LF_DAEMON << 3 | LS_INFO;
	strcpy(r.app, "omci_app");
	if (l->omci_pid > 0)
		snprintf(r.procid, sizeof(r.procid), "%d", l->omci_pid);
	snprintf(r.msg, sizeof(r.msg), "%s", s);
	stamp(l, &r, -1);
	ring_put(&l->ring, &r);
	l->lines++;
}

/* The first in its own words, then a count every ANIG_EVERY. */
static void anig_line(struct logd *l, long long now)
{
	const struct odi_stat *s = &ev_stat;
	char b[LOG_MSG_MAX + 1], rx[24], tx[24], at[128] = "odi has no reading";

	if (l->anig_ms) {
		l->anig_more++;
		return;
	}
	if (s->optics_rc == 0 && s->t) {
		ev_fmt_dbm(s->rx_cdbm, rx, sizeof(rx));
		ev_fmt_dbm(s->tx_cdbm, tx, sizeof(tx));
		snprintf(at, sizeof(at), "odi last read Rx %s dBm, Tx %s dBm, bias %d.%02d mA", rx,
			 tx, s->bias_ua / 1000, s->bias_ua % 1000 / 10);
	}
	snprintf(b, sizeof(b),
		 "Rx power, Tx power or laser bias crossed an ANI-G threshold; not sent to the OLT "
		 "(omci.custom.me). omci_app doesn't say which or when, and its output comes late; "
		 "%s",
		 at);
	omci_put(l, b);
	l->anig_ms = now ? now : 1;
}

static void anig_flush(struct logd *l, long long now, int stop)
{
	char b[LOG_MSG_MAX + 1], d[24];

	if (!l->anig_ms || (!stop && now - l->anig_ms < ANIG_EVERY))
		return;
	if (l->anig_more) {
		fmt_dur((now - l->anig_ms) / 1000, d, sizeof(d));
		snprintf(b, sizeof(b),
			 "ANI-G threshold crossings: %u more read from omci_app in the last %s; "
			 "they may be older",
			 l->anig_more, d);
		omci_put(l, b);
	}
	l->anig_ms = l->anig_more && !stop ? now : 0;
	l->anig_more = 0;
}

static void omci_line_in(struct logd *l, char *s)
{
	long long now = mono_ms();
	size_t n = strlen(s);

	while (n && (s[n - 1] == '\r' || s[n - 1] == ' '))
		s[--n] = 0;
	if (!n)
		return;
	if (!l->omci_pid_ms || now - l->omci_pid_ms > 5000) {
		l->omci_pid = l->h->find_pid(l->h->ctx, "omci_app");
		l->omci_pid_ms = now;
	}
	if (l->anig_kept && !strcmp(s, ANIG_LINE))
		anig_line(l, now);
	else
		omci_put(l, s);
}

/* Read what fd has and hand each line to fn. -1 at end of file. */
static int read_lines(struct logd *l, int fd, char *buf, size_t *n, size_t cap,
		      void (*fn)(struct logd *, char *))
{
	int k;

	for (k = 0; k < 16; k++) {
		ssize_t r = read(fd, buf + *n, cap - 1 - *n);
		char *s, *nl;

		if (r < 0) {
			if (errno == EINTR)
				continue;
			return 0;
		}
		if (r == 0) {
			if (*n) {
				buf[*n] = 0;
				fn(l, buf);
				*n = 0;
			}
			return -1;
		}
		*n += (size_t)r;
		buf[*n] = 0;
		for (s = buf; (nl = memchr(s, '\n', (size_t)(buf + *n - s))); s = nl + 1) {
			*nl = 0;
			fn(l, s);
		}
		*n = (size_t)(buf + *n - s);
		memmove(buf, s, *n);
		if (*n == cap - 1) { /* a line too long: cut */
			buf[*n] = 0;
			fn(l, buf);
			*n = 0;
		}
	}
	return 0;
}

/* What odi init saved, before what the kernel's ring still holds. Removed
 * first: the lines go into the ring once, whatever happens here. */
static void boot_read(struct logd *l)
{
	int fd = open(odi_path(P_BOOTKMSG), O_RDONLY | O_CLOEXEC), k;

	if (fd < 0)
		return;
	unlink(odi_path(P_BOOTKMSG));
	/* a pass is 16 reads of up to a line, so this ends on a read error too */
	for (k = 0; k < BOOT_KMSG_MAX / 256; k++)
		if (read_lines(l, fd, l->kbuf, &l->kn, sizeof(l->kbuf), kmsg_line_in) < 0)
			break;
	close(fd);
}

int logd_input(struct logd *l, int fd)
{
	if (!l->ring.map)
		return 0;
	if (fd == l->devlog) {
		char b[LOG_LINE_MAX];
		int k;

		for (k = 0; k < 32; k++) {
			struct lrec r;
			ssize_t n = recv(fd, b, sizeof(b), 0);

			if (n < 0) {
				if (errno == EINTR)
					continue;
				break;
			}
			log_parse_local(b, (size_t)n, &r);
			stamp(l, &r, -1);
			ring_put(&l->ring, &r);
			l->lines++;
		}
		return 1;
	}
	if (fd == l->kmsg) {
		if (read_lines(l, fd, l->kbuf, &l->kn, sizeof(l->kbuf), kmsg_line_in) < 0) {
			close(l->kmsg); /* /proc/kmsg never ends; a test's file does */
			l->kmsg = -1;
		}
		return 1;
	}
	if (fd == l->omci) {
		read_lines(l, fd, l->obuf, &l->on, sizeof(l->obuf), omci_line_in);
		return 1;
	}
	return 0;
}

void logd_forward(struct logd *l, struct dnsc *d, long long now)
{
	char line[LOG_LINE_MAX];
	struct lrec r;
	int k;

	if (!l->ring.map)
		return;
	anig_flush(l, now, 0);
	if (l->udp < 0)
		return;
	for (k = 0; k < l->nt; k++) {
		struct logd_target *t = &l->t[k];
		struct sockaddr_in to;
		const char *why = NULL;
		int sent = 0;

		if (!t->host[0] || dns_get(d, t->host, &t->addr, now, &why) != 0) {
			t->ok = 0;
			if (!t->bad_since)
				t->bad_since = now;
			snprintf(t->err, sizeof(t->err), "%s",
				 !t->host[0] ? "bad target"
				 : why       ? why
					     : "resolving");
			continue;
		}
		memset(&to, 0, sizeof(to));
		to.sin_family = AF_INET;
		to.sin_addr.s_addr = htonl((uint32_t)t->addr);
		to.sin_port = htons((unsigned short)t->port);
		while (sent < LOGD_BURST) {
			uint32_t p = t->pos;
			size_t n;

			if (!ring_get(&l->ring, &p, &r, NULL))
				break;
			if ((r.pri & 7) > l->level) {
				t->pos = p;
				continue;
			}
			n = l->fmt == 1 ? log_fmt3164(&r, l->host, line, sizeof(line))
					: log_fmt5424(&r, l->host, line, sizeof(line));
			if (sendto(l->udp, line, n, MSG_DONTWAIT | MSG_NOSIGNAL,
				   (struct sockaddr *)&to, sizeof(to)) < 0) {
				t->ok = 0;
				snprintf(t->err, sizeof(t->err), "%s", strerror(errno));
				if (!t->bad_since)
					t->bad_since = now;
				break; /* again later, from the same line */
			}
			t->pos = p;
			t->ok = 1;
			t->bad_since = 0;
			sent++;
		}
	}
}

void logd_stop(struct logd *l)
{
	int *fds[4] = { &l->devlog, &l->kmsg, &l->omci, &l->udp }, k;

	if (l->ring.map)
		anig_flush(l, mono_ms(), 1);
	if (l->devlog >= 0)
		unlink(sys_path(SP_DEVLOG));
	for (k = 0; k < 4; k++)
		if (*fds[k] >= 0) {
			close(*fds[k]);
			*fds[k] = -1;
		}
	if (cur == l) {
		odi_log_sink = NULL;
		cur = NULL;
	}
	ring_close(&l->ring);
}

/* ---- the daemon's stdout ----
 * The stream's buffer is ours (sio), as with odi init's tee (boot.c):
 * MemorySanitizer cannot see glibc fill a buffer it malloc'd itself. */

static char sio[1024];
static char sbuf[LOG_MSG_MAX + 1];
static size_t sn;

static ssize_t swrite(void *c, const char *b, size_t n)
{
	size_t k;

	(void)c;
	for (k = 0; k < n; k++) {
		if (b[k] != '\n' && sn < sizeof(sbuf) - 1) {
			sbuf[sn++] = b[k];
			if (sn < sizeof(sbuf) - 1)
				continue;
		}
		sbuf[sn] = 0;
		odi_log(LS_INFO, NULL, NULL, "%s", sbuf);
		sn = 0;
	}
	return (ssize_t)n;
}

FILE *logd_stream(FILE *echo)
{
	cookie_io_functions_t io = { NULL, swrite, NULL, NULL };
	FILE *f;

	echo_to = echo;
	sn = 0;
	if ((f = fopencookie(NULL, "w", io)))
		setvbuf(f, sio, _IOLBF, sizeof(sio));
	return f;
}
