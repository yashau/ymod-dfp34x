/* An SNTP client (RFC 4330) in odi daemon. One query in flight at a
 * time, ntp.servers in turn. The first sync of a boot steps the clock
 * (there is no RTC: it starts at 1970, or at the fake-hwclock time);
 * after that, every ntp.interval minutes, an offset above ntp.step_ms is
 * stepped and a smaller one slewed with adjtime(), and what the clock
 * drifted between syncs corrects its rate (sntp_rate()). A failed round backs
 * off from 16 s up to the interval (5 minutes at most until the first
 * sync). A reply must come from the server queried, to the source port
 * and with the transmit timestamp we sent, from a synchronised server;
 * a kiss-o'-death makes the client move on. */
#ifndef ODI_SNTP_H
#define ODI_SNTP_H

#include <stddef.h>
#include <stdint.h>

#include "cfg.h"
#include "clock.h"
#include "dns.h"
#include "hw.h"

#define NTP_PACKET 48
#define NTP_UNIX_DELTA 2208988800LL /* 1900 -> 1970 */
#define SNTP_TIMEOUT_MS 2000
#define SNTP_MAX_DIST_US 16000000LL /* root delay / 2 + root dispersion */

/* NTP timestamps <-> microseconds since the Unix epoch. Era 0 and era 1
 * (from 2036-02-07) by the top bit: good for 1968..2104. */
long long ntp_to_us(uint32_t sec, uint32_t frac);
void us_to_ntp(long long us, uint32_t *sec, uint32_t *frac);

/* A client request: version 4, mode 3, our transmit timestamp. */
void sntp_request(unsigned char p[NTP_PACKET], uint32_t xsec, uint32_t xfrac);

enum {
	SNTP_OK,
	SNTP_SHORT,
	SNTP_MODE,
	SNTP_VERSION,
	SNTP_KOD,
	SNTP_UNSYNC,
	SNTP_STRATUM,
	SNTP_ORIGIN,
	SNTP_ZERO,
	SNTP_DIST
};

struct sntp_reply {
	int stratum;
	long long t2_us, t3_us; /* server receive and transmit times */
	char kiss[5];           /* kiss code of a kiss-o'-death */
};

/* Check a reply against the transmit timestamp we sent (orig, 8 bytes
 * as sent). SNTP_ORIGIN: not the answer to our request, ignore it. */
int sntp_parse(const unsigned char *p, size_t n, const unsigned char orig[8], struct sntp_reply *r);
const char *sntp_strerr(int e);

/* offset = ((t2 - t1) + (t3 - t4)) / 2, delay = (t4 - t1) - (t3 - t2) */
void sntp_offset(long long t1, long long t2, long long t3, long long t4, long long *offset,
		 long long *delay);

/* The delay to report: the measured one, or res_us, the clock's step, when
 * it is below that (1 then: an upper bound, not a value measured). */
int sntp_delay(long long measured_us, long long res_us, long long *us);

enum { SA_STEP, SA_SLEW };
int sntp_action(int first, long long offset_us, long long step_us);
/* The wait after the fails-th failed round (fails >= 1). */
long long sntp_retry_ms(int fails, long long interval_ms, int synced);

/* Learning the clock's rate. The clock's own drift, drift_us since the
 * last sync (what the correction in force, *ppb, leaves), is added to the
 * span being measured, and once that is RATE_SPAN long the rate it shows
 * corrects *ppb: all of it at first, later by the span's share of the
 * drift the rate stands for (t->rate_s, up to RATE_MEMORY), so that one
 * noisy sync counts less. now: monotonic s. SR_SET: *ppb is the new
 * correction; SR_BAD: a drift no clock has (over RATE_ODD in all), the
 * server's error: dropped, *ppb stays. */
#define RATE_SPAN 900     /* s: the 10 ms tick is up to 11 ppm of it */
#define RATE_ODD 1000000L /* ppb */
enum { SR_WAIT, SR_SET, SR_BAD };
int sntp_rate(struct tstate *t, long long drift_us, long long now, long *ppb);

struct sntpc {
	int fd;
	int cur;               /* the server being tried */
	unsigned char orig[8]; /* our transmit timestamp, as sent */
	long long t1_us;       /* the wall clock then */
	long long sent_ms, next_ms;
	int round_fails;       /* servers failed in this round */
	int fails;             /* failed rounds in a row */
	int synced;            /* this boot */
	unsigned long addr;
	char server[81];
	/* from the config */
	int nsrv;
	char srv[4][81];
	long long interval_ms, step_us;
	/* called once the clock is set, before the sync is logged */
	void (*on_sync)(void);
};

void sntp_init(struct sntpc *c);
void sntp_config(struct sntpc *c, const struct cfg *cfg);
/* Each pass: send a query that is due, time out one that is late. */
void sntp_tick(struct sntpc *c, const struct hw *h, struct dnsc *d, long long now);
/* The socket is readable. 1 if the clock was synced (stepped or slewed). */
int sntp_input(struct sntpc *c, const struct hw *h, long long now);
/* Set the clock by the offset measured with c->server, learn its rate and
 * put both in t. now: monotonic s. 0, or -errno when it can't be set. */
int sntp_set(const struct sntpc *c, const struct hw *h, struct tstate *t, long long off_us,
	     long long now);
void sntp_close(struct sntpc *c);

#endif
