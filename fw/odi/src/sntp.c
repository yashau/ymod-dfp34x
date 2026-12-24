/* SNTP client; see sntp.h. */
#include "sntp.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include "log.h"
#include "util.h"

static uint32_t get32(const unsigned char *b)
{
	return (uint32_t)b[0] << 24 | (uint32_t)b[1] << 16 | (uint32_t)b[2] << 8 | b[3];
}

static void put32(unsigned char *b, uint32_t v)
{
	b[0] = (unsigned char)(v >> 24);
	b[1] = (unsigned char)(v >> 16);
	b[2] = (unsigned char)(v >> 8);
	b[3] = (unsigned char)v;
}

long long ntp_to_us(uint32_t sec, uint32_t frac)
{
	long long s = (long long)sec;

	if (!(sec & 0x80000000u))
		s += 1LL << 32; /* era 1 */
	return (s - NTP_UNIX_DELTA) * 1000000 + (long long)(((uint64_t)frac * 1000000) >> 32);
}

void us_to_ntp(long long us, uint32_t *sec, uint32_t *frac)
{
	long long s = us / 1000000, r = us % 1000000;

	if (r < 0) {
		r += 1000000;
		s--;
	}
	*sec = (uint32_t)(s + NTP_UNIX_DELTA);
	*frac = (uint32_t)(((uint64_t)r << 32) / 1000000);
}

void sntp_request(unsigned char p[NTP_PACKET], uint32_t xsec, uint32_t xfrac)
{
	memset(p, 0, NTP_PACKET);
	p[0] = 4 << 3 | 3; /* LI 0, VN 4, mode 3 (client) */
	put32(p + 40, xsec);
	put32(p + 44, xfrac);
}

static const char *const errs[] = { "ok",
				    "short reply",
				    "not a server reply",
				    "unknown NTP version",
				    "kiss-o'-death",
				    "server not synchronised",
				    "bad stratum",
				    "not our request",
				    "zero timestamp",
				    "server too far from its reference" };

const char *sntp_strerr(int e)
{
	return e >= 0 && e <= SNTP_DIST ? errs[e] : "?";
}

int sntp_parse(const unsigned char *p, size_t n, const unsigned char orig[8], struct sntp_reply *r)
{
	int vn, k;
	long long dist;

	memset(r, 0, sizeof(*r));
	if (n < NTP_PACKET)
		return SNTP_SHORT;
	if ((p[0] & 7) != 4)
		return SNTP_MODE;
	vn = p[0] >> 3 & 7;
	if (vn < 1 || vn > 4)
		return SNTP_VERSION;
	if (memcmp(p + 24, orig, 8))
		return SNTP_ORIGIN;
	r->stratum = p[1];
	if (p[1] == 0) {
		for (k = 0; k < 4; k++) {
			r->kiss[k] = '?';
			if (p[12 + k] >= 32 && p[12 + k] < 127)
				r->kiss[k] = (char)p[12 + k];
		}
		return SNTP_KOD;
	}
	if (p[0] >> 6 == 3)
		return SNTP_UNSYNC;
	if (p[1] > 15)
		return SNTP_STRATUM;
	if (!get32(p + 32) && !get32(p + 36))
		return SNTP_ZERO;
	if (!get32(p + 40) && !get32(p + 44))
		return SNTP_ZERO;
	dist = (long long)(((uint64_t)get32(p + 4) * 1000000) >> 16) / 2 +
	       (long long)(((uint64_t)get32(p + 8) * 1000000) >> 16);
	if (dist > SNTP_MAX_DIST_US)
		return SNTP_DIST;
	r->t2_us = ntp_to_us(get32(p + 32), get32(p + 36));
	r->t3_us = ntp_to_us(get32(p + 40), get32(p + 44));
	return SNTP_OK;
}

void sntp_offset(long long t1, long long t2, long long t3, long long t4, long long *offset,
		 long long *delay)
{
	long long a = t2 - t1, b = t3 - t4;

	/* halves first: no overflow, and the rounding is the same */
	*offset = a / 2 + b / 2 + (a % 2 + b % 2) / 2;
	*delay = (t4 - t1) - (t3 - t2);
}

int sntp_delay(long long measured_us, long long res_us, long long *us)
{
	*us = measured_us < res_us ? res_us : measured_us;
	return measured_us < res_us;
}

/* The wall clock's step (the stick's kernel has only its 10 ms tick). */
static long long clock_step_us(void)
{
	struct timespec ts;

	if (clock_getres(CLOCK_REALTIME, &ts))
		return 1;
	return (long long)ts.tv_sec * 1000000 + (ts.tv_nsec + 999) / 1000;
}

int sntp_action(int first, long long offset_us, long long step_us)
{
	if (first)
		return SA_STEP;
	return offset_us > step_us || offset_us < -step_us ? SA_STEP : SA_SLEW;
}

long long sntp_retry_ms(int fails, long long interval_ms, int synced)
{
	long long cap = synced ? interval_ms : interval_ms < 300000 ? interval_ms : 300000;
	long long w = 16000LL << (fails > 10 ? 10 : fails - 1);

	return w < cap ? w : cap;
}

int sntp_rate(struct tstate *t, long long drift_us, long long now, long *ppb)
{
	long long s = now - t->span_mono, sum = t->span_us + drift_us, rate, w;

	if (s < RATE_SPAN) {
		t->span_us = sum;
		return SR_WAIT;
	}
	t->span_mono = now;
	t->span_us = 0;
	/* 1 us in 1 s is 1000 ppb; the first check keeps sum * 1000 in range */
	if (sum / s > 2 * RATE_ODD / 1000 || sum / s < -2 * RATE_ODD / 1000)
		return SR_BAD;
	rate = sum * 1000 / s;
	if (*ppb + rate > RATE_ODD || *ppb + rate < -RATE_ODD)
		return SR_BAD;
	w = t->rate_s + s < RATE_MEMORY ? t->rate_s + s : RATE_MEMORY;
	rate = *ppb + (s < w ? rate * s / w : rate);
	*ppb = (long)(rate > RATE_MAX ? RATE_MAX : rate < -RATE_MAX ? -RATE_MAX : rate);
	t->rate_s = (int)w;
	return SR_SET;
}

/* ---- the client ---- */

void sntp_init(struct sntpc *c)
{
	memset(c, 0, sizeof(*c));
	c->fd = -1;
}

void sntp_config(struct sntpc *c, const struct cfg *cfg)
{
	unsigned i, n = cfg_list_n(cfg, K("ntp.servers"));
	int same = (int)n == c->nsrv;

	for (i = 0; i < n && i < 4; i++) {
		const char *s = cfg_list_item(cfg, K("ntp.servers"), i);

		same = same && !strcmp(c->srv[i], s);
		snprintf(c->srv[i], sizeof(c->srv[i]), "%s", s);
	}
	c->nsrv = n < 4 ? (int)n : 4;
	c->interval_ms = cfg_int(cfg, K("ntp.interval")) * 60000;
	c->step_us = cfg_int(cfg, K("ntp.step_ms")) * 1000;
	if (!same) { /* new servers: start over with the first, now */
		sntp_close(c);
		c->cur = c->round_fails = c->fails = 0;
		c->next_ms = 0;
	}
}

void sntp_close(struct sntpc *c)
{
	if (c->fd >= 0)
		close(c->fd);
	c->fd = -1;
}

static void save_state(const struct sntpc *c, const char *err)
{
	struct tstate t;

	tstate_load(&t);
	t.fails = c->fails;
	t.next_mono = mono_now() + (c->next_ms - mono_ms()) / 1000;
	snprintf(t.err, sizeof(t.err), "%s", err);
	tstate_save(&t);
}

static void fail(struct sntpc *c, long long now, const char *why)
{
	sntp_close(c);
	odi_log(LS_DEBUG, "ntp", NULL, "%s: %s", c->srv[c->cur], why);
	c->cur = (c->cur + 1) % (c->nsrv ? c->nsrv : 1);
	if (++c->round_fails < c->nsrv) {
		c->next_ms = now; /* the next server, at the next pass */
	} else {
		char sd[160] = "";

		c->round_fails = 0;
		c->fails++;
		c->next_ms = now + sntp_retry_ms(c->fails, c->interval_ms, c->synced);
		log_sd(sd, sizeof(sd), "ntp", "error", why, LOG_SD_END);
		odi_log(LS_WARNING, "ntp", sd,
			"no NTP server answered (last: %s); next try in %lld s", why,
			(c->next_ms - now) / 1000);
	}
	save_state(c, why);
}

void sntp_tick(struct sntpc *c, const struct hw *h, struct dnsc *d, long long now)
{
	unsigned char p[NTP_PACKET];
	char host[81];
	unsigned port = 123;
	uint32_t s, f, r;
	const char *why;
	int rc;

	if (!c->nsrv) {
		sntp_close(c);
		return;
	}
	if (c->fd >= 0) {
		if (now - c->sent_ms >= SNTP_TIMEOUT_MS)
			fail(c, now, "no reply");
		return;
	}
	if (now < c->next_ms)
		return;
	snprintf(c->server, sizeof(c->server), "%s", c->srv[c->cur]);
	if (parse_host_port(c->server, host, sizeof(host), &port)) {
		fail(c, now, "not host[:port]");
		return;
	}
	if ((rc = dns_get(d, host, &c->addr, now, &why)) == 1)
		return; /* resolving: try again at the next pass */
	if (rc < 0) {
		char w[96];

		snprintf(w, sizeof(w), "cannot resolve: %s", why);
		fail(c, now, w);
		return;
	}
	if ((c->fd = udp_open(c->addr, port)) < 0) {
		fail(c, now, strerror(errno));
		return;
	}
	c->t1_us = h->clock_now(h->ctx);
	us_to_ntp(c->t1_us, &s, &f);
	rand_bytes(&r, sizeof(r));
	f ^= r & 0xfff; /* unguessable low bits (about a microsecond) */
	sntp_request(p, s, f);
	memcpy(c->orig, p + 40, 8);
	if (send(c->fd, p, sizeof(p), MSG_NOSIGNAL) < 0) {
		fail(c, now, strerror(errno));
		return;
	}
	c->sent_ms = now;
}

/* After the clock was set: correct its rate by the drift since the last
 * sync. A span is one server's: what two servers differ by is not drift. */
static void learn(struct tstate *t, const struct hw *h, long long drift_us, long long now, int same)
{
	long long span = now - t->span_mono, seen = t->span_us + drift_us;
	char b[24];
	long ppb;
	int rc;

	if (!same || h->clock_rate(h->ctx, &ppb)) {
		t->span_mono = now;
		t->span_us = 0;
		return;
	}
	rc = sntp_rate(t, drift_us, now, &ppb);
	if (rc == SR_BAD) {
		fmt_secs(seen, 1, b, sizeof(b));
		odi_log(LS_INFO, "ntp", NULL,
			"%s: %s s off after %lld s is no clock's drift: rate kept", t->server, b,
			span);
	}
	if (rc == SR_SET && (rc = h->clock_rate_set(h->ctx, ppb))) {
		t->rate_s = 0; /* not in force: nothing learned */
		odi_log(LS_WARNING, "ntp", NULL, "setting the clock's rate: %s", strerror(-rc));
	}
}

int sntp_set(const struct sntpc *c, const struct hw *h, struct tstate *t, long long off_us,
	     long long now)
{
	int act = sntp_action(!c->synced, off_us, c->step_us), rc, same;
	long long left = 0;

	/* what the last slew has still to apply is not drift; read it before
	 * the clock is set, which ends that slew */
	same = c->synced && t->span_mono && !strcmp(t->server, c->server) &&
	       !h->clock_slew_left(h->ctx, &left);
	rc = act == SA_STEP ? h->clock_step(h->ctx, off_us) : h->clock_slew(h->ctx, off_us);
	if (rc)
		return rc;
	learn(t, h, same ? off_us - left : 0, now, same);
	t->st = TS_SYNCED;
	snprintf(t->server, sizeof(t->server), "%s", c->server);
	t->offset_us = off_us;
	t->stepped = act == SA_STEP;
	return 0;
}

int sntp_input(struct sntpc *c, const struct hw *h, long long now)
{
	unsigned char p[512];
	struct sntp_reply r;
	struct tstate t;
	long long t4, off, delay;
	char sd[LOG_SD_MAX + 1] = "", o[24], dl[24], st[8], a[16], ppm[24] = "?";
	ssize_t n;
	long ppb;
	int e, rc, bound;

	for (;;) {
		if ((n = recv(c->fd, p, sizeof(p), 0)) < 0) {
			if (errno == EINTR)
				continue;
			if (errno != EAGAIN) /* EWOULDBLOCK is EAGAIN */
				fail(c, now, strerror(errno)); /* e.g. ICMP port unreachable */
			return 0;
		}
		t4 = h->clock_now(h->ctx);
		if ((e = sntp_parse(p, (size_t)n, c->orig, &r)) != SNTP_ORIGIN)
			break; /* a stray or forged datagram: keep waiting */
	}
	if (e == SNTP_KOD) {
		char k[48];

		snprintf(k, sizeof(k), "kiss-o'-death %s", r.kiss);
		fail(c, now, k);
		return 0;
	}
	if (e != SNTP_OK) {
		fail(c, now, sntp_strerr(e));
		return 0;
	}
	sntp_offset(c->t1_us, r.t2_us, r.t3_us, t4, &off, &delay);
	bound = sntp_delay(delay, clock_step_us(), &delay);
	tstate_load(&t);
	rc = sntp_set(c, h, &t, off, mono_now());
	if (rc) {
		char m[64];

		snprintf(m, sizeof(m), "setting the clock: %s", strerror(-rc));
		fail(c, now, m);
		return 0;
	}
	sntp_close(c);
	if (c->on_sync)
		c->on_sync(); /* the sync's own line is stamped synced */
	if (!h->clock_rate(h->ctx, &ppb))
		fmt_ppm(ppb, ppm, sizeof(ppm));
	fmt_ipv4(c->addr, t.addr, sizeof(t.addr));
	t.sync_real = h->clock_now(h->ctx) / 1000000;
	t.sync_mono = mono_now();
	t.next_mono = t.sync_mono + c->interval_ms / 1000;
	t.fails = 0;
	t.err[0] = 0;
	tstate_save(&t);
	fmt_secs(off, 1, o, sizeof(o));
	fmt_secs(delay, 0, dl, sizeof(dl));
	snprintf(st, sizeof(st), "%d", r.stratum);
	snprintf(a, sizeof(a), "%s", t.addr);
	log_sd(sd, sizeof(sd), "ntp", "server", c->server, "addr", a, "offset", o, "delay", dl,
	       "stratum", st, "action", t.stepped ? "step" : "slew", "rate", ppm,
	       /* last: what "delay" then is */
	       bound ? "delayIs" : LOG_SD_END, "upperBound", LOG_SD_END);
	odi_log(!c->synced || t.stepped ? LS_NOTICE : LS_INFO, "ntp", sd,
		"%s %s by %s s (%s), rate %s ppm", c->synced ? "clock" : "first sync: clock",
		t.stepped ? "stepped" : "slewed", o, c->server, ppm);
	c->synced = 1;
	c->fails = c->round_fails = 0;
	c->next_ms = now + c->interval_ms;
	return 1;
}
