/* vlan.mode = pvid: the VID from the OLT's rule (pvid.h). */
#include "pvid.h"

#include <errno.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

#include "rtdrv.h"
#include "util.h"

int pv_rule_vid(const struct l2rule *r)
{
	return r->ponvid >= 0 ? r->ponvid : r->cvid;
}

int pv_usable(int v, int mgmt)
{
	return v >= 1 && v <= 4094 && v != mgmt && !rt_rg_vlan_use(v);
}

static void classify(const struct l2rule *r, int n, int cur, int mgmt, struct pv_scan *s)
{
	int vids[L2_MAX], nv = 0, k = n < L2_MAX ? n : L2_MAX, i, j;

	memset(s, 0, sizeof(*s));
	s->rule = -1;
	if (cur > 0) {
		s->kind = PVS_MISSING;
		for (i = 0; i < k; i++)
			if (r[i].cvid < 0 && r[i].ponvid == cur) {
				s->kind = PVS_MANUAL;
				s->vid = cur;
				s->rule = r[i].index;
				return;
			}
		return;
	}
	for (i = 0; i < k; i++) {
		int v = pv_rule_vid(&r[i]);

		for (j = 0; j < nv && vids[j] != v; j++)
			;
		if (j == nv) {
			vids[nv++] = v;
			if (nv == 1)
				s->rule = r[i].index;
		}
	}
	if (n <= 0) {
		s->kind = PVS_NONE;
	} else if (nv > 1 || n > L2_MAX) {
		/* rules beyond the ones kept: what they give is not known */
		s->kind = PVS_MANY;
		s->n = n > L2_MAX ? n : nv;
		s->rule = -1;
	} else {
		s->vid = vids[0];
		s->kind = pv_usable(vids[0], mgmt) ? PVS_ONE : PVS_BAD;
	}
}

void pv_classify(const struct l2rule *r, int n, int whole, int cur, int mgmt, struct pv_scan *s)
{
	classify(r, n, cur, mgmt, s);
	/* a rule that was read is there; any other answer needs them all */
	if (!whole && s->kind != PVS_MANUAL) {
		memset(s, 0, sizeof(*s));
		s->kind = PVS_UNREAD;
		s->rule = -1;
	}
}

void pv_init(struct pvid *p, int pinned, int known)
{
	memset(p, 0, sizeof(*p));
	p->pinned = pinned;
	p->known = pinned ? pinned : known;
	p->cur = p->known;
	p->seen = pinned ? 0 : known; /* a pinned VID says nothing of the OLT's */
	p->rule = -1;
	p->cycle_at = -1;
	p->status = PVST_WAIT;
}

void pv_restarted(struct pvid *p, int vid)
{
	p->cur = vid;
	p->missing = 0;
	/* a VID that did not take effect stays given up on: no change this
	 * boot; the restart itself tries it */
	if (p->phase != PH_STOP)
		p->phase = PH_RUN;
}

/* The OLT's VID, read (a manual rule that is there proves it too). */
static void olt_vid(struct pvid *p, int vid)
{
	p->olt = vid;
	if (p->seen && p->seen != vid)
		p->changes++;
	p->seen = vid;
}

static void ok(struct pvid *p, const struct pv_scan *s)
{
	p->missing = 0;
	olt_vid(p, s->vid);
	/* omci_app's manual rule is there: the OLT's rule takes cur (a
	 * ManualTagVid that is not its VID leaves no rule, pvid.h); which
	 * rule that is, only a learning cycle sees */
	p->status = PVST_OK;
	p->phase = PH_RUN;
	p->why = PVS_MANUAL;
	p->ev_olt = 0; /* the OLT agrees: a new mismatch is said again */
	p->fault = PVE_NONE;
	if (p->unsure && s->vid == p->known) {
		p->event = PVE_INEFFECT;
		p->ev_from = p->unsure;
	}
	p->unsure = 0;
}

/* The OLT gives no usable single VID: a new fault once per reason, not on each
 * learning cycle that finds it again. */
static void unresolved(struct pvid *p, const struct pv_scan *s)
{
	int v = s->kind == PVS_MANY ? s->n : s->vid;

	if (p->why != s->kind || p->why_vid != v)
		p->event = PVE_UNRESOLVED;
	p->fault = PVE_UNRESOLVED;
	p->status = PVST_UNRESOLVED;
	p->why = s->kind;
	p->why_vid = v;
}

/* PVS_ONE: the VID the OLT's rule gives. Returns PVA_SET. */
static int take(struct pvid *p, const struct pv_scan *s)
{
	olt_vid(p, s->vid);
	p->rule = s->rule;
	p->missing = 0;
	p->why = PVS_MANUAL;
	if (p->pinned) {
		p->cur = p->pinned;
		if (s->vid != p->pinned) {
			if (p->ev_olt != s->vid || p->fault != PVE_MISMATCH)
				p->event = PVE_MISMATCH;
			p->fault = PVE_MISMATCH;
			p->ev_olt = s->vid;
			p->status = PVST_MISMATCH;
			p->phase = PH_RUN;
		} else {
			/* the OLT agrees, yet its rule was missing: once more */
			p->status = PVST_APPLY;
			p->phase = PH_APPLY;
		}
		return PVA_SET;
	}
	if (s->vid != p->known) {
		p->event = PVE_LEARNED;
		p->ev_from = p->unsure = p->known;
		p->known = s->vid;
	}
	p->cur = s->vid;
	p->status = PVST_APPLY;
	p->phase = PH_APPLY;
	return PVA_SET;
}

/* Manual PVID off: the OLT's own rules. */
static int learn(struct pvid *p, const struct pv_scan *s)
{
	if (s->kind == PVS_ONE)
		return take(p, s);
	unresolved(p, s);
	p->phase = PH_RUN;
	p->missing = 0;
	if (!p->known)
		return PVA_NONE; /* stays off */
	p->cur = p->known;
	return PVA_SET;
}

/* A learning cycle (or the VID it gave) waits: said at once, unless a
 * fault that says more holds. */
static void waiting(struct pvid *p, int blocked)
{
	p->blocked = blocked;
	if (p->fault == PVE_NONE)
		p->event = p->fault = PVE_WAITING;
}

/* A dump not read whole. In a learning cycle the manual PVID is off, so
 * the known VID goes back; the rule stays missing until a scan shows it. */
static int unread(struct pvid *p)
{
	if (p->phase != PH_LEARN)
		return PVA_NONE;
	p->phase = PH_RUN;
	p->status = PVST_GONE;
	p->missing = PV_MISSING;
	p->cur = p->known;
	return p->cur ? PVA_SET : PVA_NONE;
}

int pv_step(struct pvid *p, const struct pv_scan *s, int blocked, long long now)
{
	int limited;

	p->event = PVE_NONE;
	if (s->kind == PVS_UNREAD)
		return unread(p);
	p->blocked = PVB_NONE;
	switch (p->phase) {
	case PH_LEARN: return learn(p, s);
	case PH_APPLY:
		if (s->kind == PVS_MANUAL) {
			ok(p, s);
		} else {
			p->event = p->fault = PVE_NOTAPPLIED;
			p->status = PVST_NOTAPPLIED;
			p->phase = PH_STOP;
		}
		return PVA_NONE;
	case PH_STOP:
		if (s->kind == PVS_MANUAL)
			ok(p, s);
		return PVA_NONE;
	default: break;
	}
	if (p->cur == 0) {
		/* booted with the manual PVID off: nothing known yet */
		if (s->kind == PVS_ONE) {
			if (!blocked)
				return take(p, s);
			olt_vid(p, s->vid);
			p->rule = s->rule;
			waiting(p, blocked);
		} else if (++p->missing >= PV_MISSING) {
			unresolved(p, s);
		}
		return PVA_NONE;
	}
	if (s->kind == PVS_MANUAL) {
		ok(p, s);
		return PVA_NONE;
	}
	if (++p->missing < PV_MISSING)
		return PVA_NONE;
	limited = p->cycle_at >= 0 && now - p->cycle_at < PV_CYCLE;
	if (limited || blocked) {
		/* what the last cycle found (a mismatch, no usable VID) says more */
		if (p->status != PVST_MISMATCH && p->status != PVST_UNRESOLVED)
			p->status = PVST_GONE;
		waiting(p, limited ? PVB_NONE : blocked);
		return PVA_NONE;
	}
	p->cycle_at = now;
	p->cur = 0;
	p->phase = PH_LEARN;
	p->status = PVST_CHECK;
	return PVA_OFF;
}

int pv_load(void)
{
	char b[16];
	FILE *f = fopen(odi_path(P_PVID), "r");
	int v = 0;

	if (!f)
		return 0;
	if (fgets(b, sizeof(b), f))
		v = (int)str_num(b, 0, 4095);
	fclose(f);
	return v >= 1 && v <= 4094 ? v : 0;
}

int pv_save(int v)
{
	char b[16];

	snprintf(b, sizeof(b), "%d\n", v);
	return atomic_write(odi_path(P_PVID), b, strlen(b)) < 0 ? -1 : 0;
}

int pv_boot_vid(const struct cfg *c)
{
	int v;

	if (strcmp(cfg_str(c, K("vlan.mode")), "pvid"))
		return 0;
	if ((v = (int)cfg_int(c, K("vlan.vid"))))
		return v;
	v = pv_load();
	return pv_usable(v, (int)cfg_int(c, K("management.vlan"))) ? v : 0;
}

/* The run file: the fields pv_text needs, in this order. */
#define PV_FIELDS 11

int pv_publish(const struct pvid *p)
{
	static char last[128];
	char b[128];

	snprintf(b, sizeof(b), "%d %d %d %d %d %d %d %d %d %d %d\n", p->status, p->pinned, p->cur,
		 p->known, p->olt, p->rule, p->phase, p->why, p->why_vid, p->blocked, p->ev_from);
	if (!strcmp(b, last))
		return 0;
	if (ensure_dir(odi_path(P_RUNDIR)) || atomic_write(odi_path(P_PVIDST), b, strlen(b)) < 0)
		return -1;
	memcpy(last, b, strlen(b) + 1);
	return 1;
}

int pv_read(struct pvid *p)
{
	char b[128];
	const char *s = b;
	int v[PV_FIELDS], k;
	FILE *f = fopen(odi_path(P_PVIDST), "r");

	if (!f)
		return -1;
	if (!fgets(b, sizeof(b), f)) {
		fclose(f);
		return -1;
	}
	fclose(f);
	for (k = 0; k < PV_FIELDS; k++) {
		char *e;
		long x;

		errno = 0;
		x = strtol(s, &e, 10);
		if (e == s || errno || x < -1 || x > 65535)
			return -1;
		v[k] = (int)x;
		s = e;
	}
	memset(p, 0, sizeof(*p));
	p->status = v[0];
	p->pinned = v[1];
	p->cur = v[2];
	p->known = v[3];
	p->olt = v[4];
	p->rule = v[5];
	p->phase = v[6];
	p->why = v[7];
	p->why_vid = v[8];
	p->blocked = v[9];
	p->ev_from = v[10];
	return p->status >= PVST_WAIT && p->status <= PVST_GONE ? 0 : -1;
}

static size_t put(char *b, size_t cap, size_t o, const char *fmt, ...)
    __attribute__((format(printf, 4, 5)));

static size_t put(char *b, size_t cap, size_t o, const char *fmt, ...)
{
	va_list ap;
	int n;

	if (o >= cap)
		return o;
	va_start(ap, fmt);
	n = vsnprintf(b + o, cap - o, fmt, ap);
	va_end(ap);
	return n < 0 ? o : o + (size_t)n;
}

/* Why the OLT gives no usable VID. */
static size_t why_text(const struct pvid *p, char *b, size_t cap, size_t o)
{
	if (p->why == PVS_MANY)
		return put(b, cap, o, "the OLT's rules give %d VIDs", p->why_vid);
	if (p->why == PVS_BAD && p->why_vid >= 0)
		return put(b, cap, o, "the OLT's VID %d is management.vlan or RG's", p->why_vid);
	if (p->why == PVS_BAD)
		return put(b, cap, o, "the OLT's rule passes untagged frames as is");
	return put(b, cap, o, "no OLT rule for the LAN port");
}

void pv_why(const struct pvid *p, char *b, size_t cap)
{
	if (p->fault == PVE_WAITING && p->blocked)
		snprintf(b, cap, "%s",
			 p->blocked == PVB_FW ? "a firmware trial's guard runs" : "a MAC trial runs");
	else if (p->fault == PVE_WAITING)
		snprintf(b, cap, "one learning cycle in %d s at most", PV_CYCLE);
	else
		(void)why_text(p, b, cap, 0);
}

void pv_text(const struct pvid *p, char *b, size_t cap)
{
	size_t o = 0;

	b[0] = 0;
	switch (p->status) {
	case PVST_OK:
		if (p->pinned)
			o = put(b, cap, o, "vid %d (pinned; OLT agrees)", p->pinned);
		else if (p->rule >= 0)
			o = put(b, cap, o, "vid %d (from the OLT, rule %d)", p->cur, p->rule);
		else
			o = put(b, cap, o, "vid %d (from the OLT)", p->cur);
		break;
	case PVST_CHECK:
		o = put(b, cap, o,
			"vid %d: its rule is missing; reading the OLT's (manual PVID off for "
			"now)",
			p->known);
		break;
	case PVST_APPLY:
		o = put(b, cap, o, "vid %d (%s, rule %d): set, not checked yet", p->cur,
			p->pinned ? "pinned; OLT agrees" : "from the OLT", p->rule);
		break;
	case PVST_MISMATCH:
		o = put(b, cap, o, "vid %d (pinned; OLT now says %d, rule %d)", p->pinned, p->olt,
			p->rule);
		break;
	case PVST_NOTAPPLIED:
		o = put(b, cap, o,
			"vid %d (%s, rule %d): did not take effect; used from the next boot",
			p->cur, p->pinned ? "pinned" : "from the OLT", p->rule);
		break;
	case PVST_GONE:
		o = put(b, cap, o, "vid %d: its rule is missing", p->cur);
		if (!p->blocked)
			o = put(b, cap, o, "; the OLT's is read again within %d s", PV_CYCLE);
		break;
	case PVST_UNRESOLVED:
		if (p->pinned)
			o = put(b, cap, o, "vid %d (pinned; ", p->pinned);
		else if (p->known)
			o = put(b, cap, o, "vid %d (kept: ", p->known);
		else
			o = put(b, cap, o, "no vid (");
		o = why_text(p, b, cap, o);
		o = put(b, cap, o, "%s", p->known ? ")" : "; manual PVID off)");
		break;
	default:
		if (p->pinned)
			o = put(b, cap, o, "vid %d (pinned; OLT rule not read yet)", p->pinned);
		else if (p->known)
			o = put(b, cap, o, "vid %d (from the OLT earlier; not read yet)", p->known);
		else
			o = put(b, cap, o,
				"no vid yet: manual PVID off until the OLT's rule is read");
		break;
	}
	if (p->blocked)
		(void)put(b, cap, o, "; a change waits for %s",
			  p->blocked == PVB_FW ? "the trial guard" : "the MAC trial");
}

void pv_line(const struct cfg *c, const char *lead, FILE *out)
{
	struct pvid p;
	char t[200];

	if (c && strcmp(cfg_str(c, K("vlan.mode")), "pvid"))
		return;
	if (pv_read(&p)) {
		/* odi daemon has not run yet this boot */
		if (!c)
			return;
		pv_init(&p, (int)cfg_int(c, K("vlan.vid")), pv_boot_vid(c));
	}
	pv_text(&p, t, sizeof(t));
	fprintf(out, "%s%s\n", lead, t);
}
