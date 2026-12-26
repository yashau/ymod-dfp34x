/* Event detection, the status snapshot and the host link drop; see
 * events.h. */
#include "events.h"

#include <math.h>
#include <string.h>

struct odi_stat ev_stat;

void ev_init(struct ev_det *d, long long now)
{
	memset(d, 0, sizeof(*d));
	d->start = now;
	d->omci_pid = -1;
	d->pon_bad = -1;
}

static int emit(struct ev *out, int n, int max, int trap, int arg, uint32_t repeat, long long after)
{
	if (n < max) {
		out[n].trap = (uint8_t)trap;
		out[n].arg = (uint8_t)arg;
		out[n].repeat = repeat;
		out[n].after = after;
		out[n].count = 0;
		n++;
	}
	return n;
}

/* One raised/cleared condition. active < 0: unknown this pass. */
static int cond(struct ev_det *d, int k, int active, int up, int down, int arg, int repeats,
		const struct ev_cfg *c, long long now, struct ev *out, int n, int max)
{
	if (active < 0)
		return n;
	if (active && !d->c[k].active) {
		d->c[k].active = 1;
		d->c[k].repeats = 0;
		d->c[k].sent = d->c[k].since = now;
		return emit(out, n, max, up, arg, 0, 0);
	}
	if (!active && d->c[k].active) {
		d->c[k].active = 0;
		return emit(out, n, max, down, arg, 0, now - d->c[k].since);
	}
	if (active && repeats && c->repeat && now - d->c[k].sent >= (long long)c->repeat) {
		d->c[k].sent = now;
		return emit(out, n, max, up, arg, ++d->c[k].repeats, 0);
	}
	return n;
}

/* Alarm type t: raised at once and cleared at once, unless it came back
 * within EV_FLAP s; then it stays raised until it has been clear that
 * long. One raised and cleared between two passes counts too. */
static int alarm_ev(struct ev_det *d, const struct odi_stat *s, int t, const struct ev_cfg *c,
		    long long now, struct ev *out, int n, int max)
{
	int k = EC_ALARM + t - 1, i = n, on = (int)(s->alarms >> t & 1), stay;
	unsigned up = s->alarm_n[t] - d->f[t - 1].n;

	if (s->alarm_rc || (!on && !up && !d->c[k].active))
		return n;
	d->f[t - 1].n = s->alarm_n[t];
	if (!d->c[k].active) {
		d->f[t - 1].count = 0;
		d->f[t - 1].held = d->f[t - 1].cleared && now - d->f[t - 1].cleared < EV_FLAP;
		up = up ? up : 1;
	}
	d->f[t - 1].count += up;
	if (d->f[t - 1].count > 1)
		d->f[t - 1].held = 1;
	if (on || up)
		d->f[t - 1].last = now;
	stay = on || (d->f[t - 1].held && now - d->f[t - 1].last < EV_FLAP);
	if (stay || !d->c[k].active)
		n = cond(d, k, 1, TRAP_ALARM_RAISED, 0, t, 1, c, now, out, n, max);
	if (!stay) {
		n = cond(d, k, 0, 0, TRAP_ALARM_CLEARED, t, 1, c, now, out, n, max);
		if (d->f[t - 1].held && n > i)
			out[n - 1].after = d->f[t - 1].last - d->c[k].since;
		d->f[t - 1].cleared = now ? now : 1;
	}
	for (; i < n; i++)
		out[i].count = d->f[t - 1].count;
	return n;
}

int ev_detect(struct ev_det *d, const struct odi_stat *s, const struct ev_cfg *c, long long now,
	      struct ev *out, int max)
{
	long long since = -1;
	int n = 0, t, a;

	if (!d->started) {
		d->started = 1;
		d->rollbacks = s->cfg_rollbacks;
		d->omci_checks = s->omci_checks;
		d->rec_actions = s->rec_actions;
		d->omci_planned = s->omci_planned;
		d->vlan_events = s->vlan_events;
		d->vlan_faults = s->vlan_faults;
		d->vlan_rule_events = s->vlan_rule_events;
		n = emit(out, n, max, TRAP_COLDSTART, 0, 0, 0);
	}
	/* GPON: out of O5, once O5 was seen or the boot grace is over. */
	a = -1;
	if (s->pon_rc == 0) {
		if (s->pon == 5)
			d->seen_o5 = 1;
		else if (d->pon_bad < 0)
			d->pon_bad = now;
		a = s->pon != 5 && (d->seen_o5 || now - d->start >= EV_BOOT_GRACE);
	}
	t = d->c[EC_GPON].active;
	n = cond(d, EC_GPON, a, TRAP_GPON_DOWN, TRAP_GPON_UP, 0, 1, c, now, out, n, max);
	if (!t && d->c[EC_GPON].active)
		d->c[EC_GPON].since = d->pon_bad; /* not when it was reported */
	if (s->pon_rc == 0 && s->pon == 5)
		d->pon_bad = -1;
	for (t = 1; t <= 7; t++)
		n = alarm_ev(d, s, t, c, now, out, n, max);
	/* omci_app: gone at a check; back, or a new pid between checks
	 * (not after a restart the recovery made: it has its own trap). */
	if (s->omci_planned != d->omci_planned) {
		d->omci_planned = s->omci_planned;
		d->omci_skip = 1;
	}
	if (s->omci_checks != d->omci_checks && s->omci_pid >= 0) {
		int was = d->c[EC_OMCI].active;

		n = cond(d, EC_OMCI, s->omci_pid == 0, TRAP_OMCI_DOWN, TRAP_OMCI_UP, 0, 1, c, now,
			 out, n, max);
		if (!was && s->omci_pid > 0 && d->omci_pid > 0 && s->omci_pid != d->omci_pid) {
			if (!d->omci_skip)
				n = emit(out, n, max, TRAP_OMCI_UP, 0, 0, 0);
			d->omci_skip = 0;
		}
		if (s->omci_pid == 0)
			d->omci_skip = 0;
		d->omci_pid = s->omci_pid;
	}
	d->omci_checks = s->omci_checks;
	while (d->rollbacks != s->cfg_rollbacks) {
		d->rollbacks++;
		n = emit(out, n, max, TRAP_CONFIG_ROLLBACK, 0, 0, 0);
	}
	a = -1;
	if (!c->rx_low_on)
		a = 0;
	else if (s->optics_rc == 0)
		a = s->rx_cdbm < c->rx_low + (d->c[EC_RXLOW].active ? EV_RX_HYST : 0);
	n = cond(d, EC_RXLOW, a, TRAP_RX_LOW, TRAP_RX_NORMAL, 0, 1, c, now, out, n, max);
	if (d->rec_actions != s->rec_actions) {
		d->rec_actions = s->rec_actions;
		n = emit(out, n, max, TRAP_PON_RECOVERY, s->rec_last, s->rec_attempt, 0);
	}
	/* no repeats: the link that would carry them is down */
	n = cond(d, EC_LINK, s->link_dropped != 0, TRAP_LINK_DROPPED, TRAP_LINK_RESTORED, 0, 0, c,
		 now, out, n, max);
	/* vlan.mode pvid: a VID learned or in effect is its own event, a fault
	 * a condition; another fault is raised anew (pvid.h) */
	if (d->vlan_events != s->vlan_events) {
		d->vlan_events = s->vlan_events;
		n = emit(out, n, max, TRAP_VLAN_VID, s->vlan_event, 0, 0);
	}
	if (d->vlan_faults != s->vlan_faults) {
		d->vlan_faults = s->vlan_faults;
		if (d->c[EC_VLAN].active)
			since = d->c[EC_VLAN].since;
		d->c[EC_VLAN].active = 0;
	}
	n = cond(d, EC_VLAN, s->vlan_fault != 0, TRAP_VLAN_VID, TRAP_VLAN_NORMAL, s->vlan_fault, 1,
		 c, now, out, n, max);
	if (since >= 0)
		d->c[EC_VLAN].since = since; /* no good VLAN since the first of them */
	/* vlan.mode auto: the OLT changed its rules */
	if (d->vlan_rule_events != s->vlan_rule_events) {
		d->vlan_rule_events = s->vlan_rule_events;
		n = emit(out, n, max, TRAP_VLAN_RULES, 0, 0, 0);
	}
	/* safe mode lasts the whole boot: raised once, repeated, never cleared */
	n = cond(d, EC_SAFE, s->safe_mode != 0, TRAP_SAFE_MODE, TRAP_SAFE_MODE, 0, 1, c, now, out,
		 n, max);
	return n;
}

int ld_step(struct ld *l, int enabled, int pon_known, uint32_t pon, long long now, unsigned grace,
	    unsigned hold)
{
	int held = !l->changed || now - l->change >= (long long)hold;

	if (pon_known) {
		if (pon == 5) {
			l->seen_o5 = 1;
			l->bad = 0;
		} else if (!l->bad) {
			l->bad = 1;
			l->bad_since = now;
		}
	}
	if (l->down) {
		if (enabled && !(pon_known && pon == 5 && held))
			return LD_NONE;
		l->down = 0;
	} else {
		if (!enabled || !pon_known || !l->seen_o5 || !l->bad ||
		    now - l->bad_since < (long long)grace || !held)
			return LD_NONE;
		l->down = 1;
	}
	l->changed = 1;
	l->change = now;
	return l->down ? LD_DROP : LD_RESTORE;
}

void pr_init(struct prec *p)
{
	memset(p, 0, sizeof(*p));
	p->state = PRS_IDLE;
	p->since = -1;
}

int pr_step(struct prec *p, int enabled, int pon_known, uint32_t pon, int omci_alive, int blocked,
	    long long now, unsigned stall, unsigned cap)
{
	int stuck = pon >= 2 && pon <= 4;

	if (!pon_known)
		return PR_NONE;
	if (pon == 5) {
		int was = p->attempt > 0;

		pr_init(p);
		p->state = enabled ? PRS_IDLE : PRS_DISABLED;
		return was ? PR_RECOVERED : PR_NONE;
	}
	if (!stuck)
		p->since = -1;
	else if (p->since < 0)
		p->since = now;
	if (!enabled) {
		p->state = PRS_DISABLED;
		return PR_NONE;
	}
	if (!stuck) {
		p->state = p->attempt ? PRS_RECOVERING : PRS_IDLE;
		return PR_NONE;
	}
	if (blocked || !omci_alive) {
		p->state = PRS_BLOCKED;
		return PR_NONE;
	}
	if (!p->attempt) {
		if (now - p->since < (long long)stall) {
			p->state = PRS_STALLED;
			return PR_NONE;
		}
		p->backoff = stall;
		p->last = PR_OMCI;
	} else {
		if (now < p->next) {
			p->state = PRS_RECOVERING;
			return PR_NONE;
		}
		p->backoff = p->backoff > cap / 2 ? cap : p->backoff * 2;
		p->last = p->last == PR_OMCI ? PR_PON : PR_OMCI;
	}
	p->attempt++;
	p->next = now + p->backoff;
	p->state = PRS_RECOVERING;
	return p->last;
}

int ev_power_cdbm(unsigned w)
{
	return w ? (int)lround(1000.0 * log10((double)w) - 4000.0) : -4000;
}

static unsigned word(const uint8_t *raw)
{
	return (unsigned)raw[0] << 8 | raw[1];
}

static void alarm_set(struct odi_stat *s, int t, int on)
{
	if ((int)(s->alarm_last >> t & 1) == on)
		return;
	s->alarm_last ^= 1u << t;
	s->alarm_n[t] += (unsigned)on;
	if (t == 4 || t == 5)
		s->sdsf_changes++;
}

void ev_alarm(struct odi_stat *s, const uint8_t *msg, size_t n)
{
	uint32_t t, on;

	if (n < 8)
		return;
	t = rt_be32(msg);
	on = rt_be32(msg + 4);
	if ((t == 4 || t == 5) && on <= 1)
		alarm_set(s, (int)t, (int)on);
}

void ev_collect(const struct hw_ro *h, struct odi_stat *s, int pass, long long now, uint32_t ticks)
{
	uint32_t st, v;
	uint8_t raw[24];
	int t, rc;

	s->t = now;
	rc = rt_pon_status(&h->rt, &st);
	if (rc == 0 && (!s->pon_known || st != s->pon)) {
		s->pon_changed = s->pon_known;
		s->pon_prev = s->pon;
		s->pon_known = 1;
		s->pon = st;
		s->pon_since = now;
		s->pon_change = ticks;
	}
	s->pon_rc = rc;
	s->alarms = 0;
	s->alarm_rc = 0;
	for (t = 1; t <= 7 && !s->alarm_rc; t++) {
		if ((s->alarm_rc = rt_alarm(&h->rt, t, &v)) == 0 && v)
			s->alarms |= 1u << t;
	}
	for (t = 1; t <= 7 && !s->alarm_rc; t++)
		alarm_set(s, t, (int)(s->alarms >> t & 1));
	{
		uint32_t mode;

		s->link_rc = rt_link(&h->rt, &mode, &s->sd, &s->sync);
	}
	if (pass % 5 != 1)
		return;
	if ((rc = rt_trcv(&h->rt, RT_TRCV_TEMP, raw)) == 0)
		s->temp_dc = (int16_t)word(raw) * 10 / 256;
	if (!rc && !(rc = rt_trcv(&h->rt, RT_TRCV_VOLT, raw)))
		s->volt_mv = (int)(word(raw) / 10);
	if (!rc && !(rc = rt_trcv(&h->rt, RT_TRCV_BIAS, raw)))
		s->bias_ua = (int)word(raw) * 2;
	if (!rc && !(rc = rt_trcv(&h->rt, RT_TRCV_TXPWR, raw)))
		s->tx_cdbm = ev_power_cdbm(word(raw));
	if (!rc && !(rc = rt_trcv(&h->rt, RT_TRCV_RXPWR, raw)))
		s->rx_cdbm = ev_power_cdbm(word(raw));
	s->optics_rc = rc;
}

int ev_port_admin_get(const struct hw_ro *h, uint32_t *en)
{
	uint8_t b[260];
	int rc;

	rt_enc_port_admin_get(b, RT_PORT_LAN);
	if (!(rc = rt_do_get(&h->rt, RT_PORT_ADMIN_GET, b)))
		*en = rt_dec_port_admin(b);
	return rc;
}

int ev_port_admin(const struct hw *h, int enable)
{
	uint8_t b[260];

	rt_enc_port_admin_set(b, RT_PORT_LAN, enable);
	return rt_do_set(&h->rt, RT_PORT_ADMIN_SET, b);
}
