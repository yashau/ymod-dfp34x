/* The MIB table and request handling; see snmp_mib.h and YMOD-MIB.txt. */
#include "snmp_mib.h"

#include <string.h>

#include "attn.h"
#include "confirm.h"
#include "pvid.h"

/* The objects of ymodResources. */
#define RES_OBJS 27

/* Object ids; the table maps them to OIDs. G_ALARM.. is a range of 7. */
/* NOLINTNEXTLINE(cert-int09-c) */
enum {
	SYS_DESCR = 1,
	SYS_OBJECTID,
	SYS_UPTIME,
	SYS_CONTACT,
	SYS_NAME,
	SYS_LOCATION,
	G_STATE,
	G_DURATION,
	G_LASTCHANGE,
	G_ALARM, /* 7 alarms: G_ALARM + type - 1 */
	G_OLTMODE = G_ALARM + 7,
	G_SERIAL,
	G_SD,
	G_SYNC,
	G_INOCT,
	G_OUTOCT,
	G_RECSTATE,
	G_RECACTIONS,
	O_TEMP,
	O_VOLT,
	O_BIAS,
	O_TX,
	O_RX,
	S_VERSION,
	S_STOCKBASE,
	S_RUNBANK,
	S_COMMITBANK,
	S_FWTRIAL,
	S_UPTIME,
	S_OMCIRUN,
	S_OMCIRESTARTS,
	S_CFGSTATE,
	S_CFGEVENT,
	S_CFGEVENTTIME,
	S_LINKDROP,
	S_SAFEMODE,
	S_REBOOT,
	S_REASONS,
	S_PROBLEMS,
	G_PVID,
	G_OLTVID,
	G_VLANFAULT,
	G_VLANOLTVID,
	G_VLANCHANGES,
	R_RES, /* ymodResources: R_RES + its last arc - 1 */
	E_ALARM = R_RES + RES_OBJS,
	E_REPEAT,
	E_ACTION,
	E_ATTEMPT,
	E_VLAN,
	E_FROM,
	E_OLD,
	E_NEW,
	E_REASON,
	E_TEXT,
	E_AFTER /* E_*: accessible-for-notify, in traps only */
};

/* pfx 0: system (1.3.6.1.2.1.1.a.0); 1: ymodObjects (PEN.1.a.b.0). */
struct ent {
	uint8_t pfx, a, b, id;
};

static const struct ent tab[] = {
	{ 0, 1, 0, SYS_DESCR },     { 0, 2, 0, SYS_OBJECTID },   { 0, 3, 0, SYS_UPTIME },
	{ 0, 4, 0, SYS_CONTACT },   { 0, 5, 0, SYS_NAME },       { 0, 6, 0, SYS_LOCATION },
	{ 1, 1, 1, G_STATE },       { 1, 1, 2, G_DURATION },     { 1, 1, 3, G_LASTCHANGE },
	{ 1, 1, 4, G_ALARM },       { 1, 1, 5, G_ALARM + 1 },    { 1, 1, 6, G_ALARM + 2 },
	{ 1, 1, 7, G_ALARM + 3 },   { 1, 1, 8, G_ALARM + 4 },    { 1, 1, 9, G_ALARM + 5 },
	{ 1, 1, 10, G_ALARM + 6 },  { 1, 1, 11, G_OLTMODE },     { 1, 1, 12, G_SERIAL },
	{ 1, 1, 13, G_SD },         { 1, 1, 14, G_SYNC },        { 1, 1, 15, G_INOCT },
	{ 1, 1, 16, G_OUTOCT },     { 1, 1, 17, G_RECSTATE },    { 1, 1, 18, G_RECACTIONS },
	{ 1, 1, 19, G_PVID },       { 1, 1, 20, G_OLTVID },      { 1, 1, 21, G_VLANFAULT },
	{ 1, 1, 22, G_VLANOLTVID }, { 1, 1, 23, G_VLANCHANGES }, { 1, 2, 1, O_TEMP },
	{ 1, 2, 2, O_VOLT },        { 1, 2, 3, O_BIAS },         { 1, 2, 4, O_TX },
	{ 1, 2, 5, O_RX },          { 1, 3, 1, S_VERSION },      { 1, 3, 2, S_STOCKBASE },
	{ 1, 3, 3, S_RUNBANK },     { 1, 3, 4, S_COMMITBANK },   { 1, 3, 5, S_FWTRIAL },
	{ 1, 3, 6, S_UPTIME },      { 1, 3, 7, S_OMCIRUN },      { 1, 3, 8, S_OMCIRESTARTS },
	{ 1, 3, 9, S_CFGSTATE },    { 1, 3, 10, S_CFGEVENT },    { 1, 3, 11, S_CFGEVENTTIME },
	{ 1, 3, 12, S_LINKDROP },   { 1, 3, 13, S_SAFEMODE },    { 1, 3, 14, S_REBOOT },
	{ 1, 3, 15, S_REASONS },    { 1, 3, 16, S_PROBLEMS },    { 1, 5, 1, R_RES },
	{ 1, 5, 2, R_RES + 1 },     { 1, 5, 3, R_RES + 2 },      { 1, 5, 4, R_RES + 3 },
	{ 1, 5, 5, R_RES + 4 },     { 1, 5, 6, R_RES + 5 },      { 1, 5, 7, R_RES + 6 },
	{ 1, 5, 8, R_RES + 7 },     { 1, 5, 9, R_RES + 8 },      { 1, 5, 10, R_RES + 9 },
	{ 1, 5, 11, R_RES + 10 },   { 1, 5, 12, R_RES + 11 },    { 1, 5, 13, R_RES + 12 },
	{ 1, 5, 14, R_RES + 13 },   { 1, 5, 15, R_RES + 14 },    { 1, 5, 16, R_RES + 15 },
	{ 1, 5, 17, R_RES + 16 },   { 1, 5, 18, R_RES + 17 },    { 1, 5, 19, R_RES + 18 },
	{ 1, 5, 20, R_RES + 19 },   { 1, 5, 21, R_RES + 20 },    { 1, 5, 22, R_RES + 21 },
	{ 1, 5, 23, R_RES + 22 },   { 1, 5, 24, R_RES + 23 },    { 1, 5, 25, R_RES + 24 },
	{ 1, 5, 26, R_RES + 25 },   { 1, 5, 27, R_RES + 26 },
};
#define NTAB ((int)(sizeof(tab) / sizeof(tab[0])))

static const uint32_t sys_pfx[] = { 1, 3, 6, 1, 2, 1, 1 };
static const uint32_t ymod_pfx[] = { 1, 3, 6, 1, 4, 1, YMOD_PEN };

static void set_oid(struct snmp_oid *o, const uint32_t *p, unsigned n)
{
	memcpy(o->a, p, n * sizeof(*p));
	o->n = n;
}

static void ent_oid(const struct ent *e, struct snmp_oid *o)
{
	if (e->pfx == 0) {
		set_oid(o, sys_pfx, 7);
	} else {
		set_oid(o, ymod_pfx, 7);
		o->a[o->n++] = 1;
	}
	o->a[o->n++] = e->a;
	if (e->pfx)
		o->a[o->n++] = e->b;
	o->a[o->n++] = 0;
}

#ifdef ODI_FAKE_HW
int mib_size(void)
{
	return NTAB;
}

void mib_oid(int i, struct snmp_oid *o)
{
	ent_oid(&tab[i], o);
}
#endif

static void v_int(struct snmp_val *v, int64_t i)
{
	v->type = SNMP_INTEGER;
	v->i = i;
}

static void v_uint(struct snmp_val *v, uint8_t type, uint64_t u)
{
	v->type = type;
	v->u = u;
}

static void v_str(struct snmp_val *v, const char *s)
{
	v->type = SNMP_OCTETS;
	v->s = (const uint8_t *)(s ? s : "");
	v->len = (uint16_t)strlen((const char *)v->s);
}

/* TruthValue: true(1), false(2). */
static void v_bool(struct snmp_val *v, int b)
{
	v_int(v, b ? 1 : 2);
}

static struct snmp_oid ymod_root;
static char list[256]; /* a DisplayString, SIZE (0..255) */

/* The value of ymodResources k + 1; 0, or -1: not known. */
static int resource(const struct res *r, int k, struct snmp_val *v)
{
	uint8_t type = SNMP_GAUGE32;
	long long n;

	if (k < 6) {
		n = r->mem[k];
	} else if (k < 9) {
		n = r->load[k - 6];
	} else if (k < 16) {
		type = SNMP_COUNTER64;
		n = r->cpu[k - 9];
	} else if (k == 16) {
		type = SNMP_TIMETICKS;
		n = r->uptime;
	} else if (k == 17 || k == 18) {
		n = k == 17 ? r->cfg_size : r->cfg_free;
		n = n < 0 ? n : n / 1024;
	} else if (k == 19) {
		n = r->procs;
	} else if (k == 22) {
		n = r->fds;
	} else {
		static const uint8_t of[] = { RP_ODI,  RP_ODI,      0,          RP_OMCI,
					      RP_OMCI, RP_DROPBEAR, RP_DROPBEAR };
		int cpu = k == 21 || k == 24 || k == 26;

		type = cpu ? SNMP_COUNTER64 : SNMP_GAUGE32;
		n = cpu ? r->proc[of[k - 20]].cpu : r->proc[of[k - 20]].rss;
	}
	if (n < 0)
		return -1;
	if (type == SNMP_TIMETICKS)
		n &= 0xffffffffLL;
	else if (type == SNMP_GAUGE32 && n > 0xffffffffLL)
		n = 0xffffffffLL;
	v_uint(v, type, (uint64_t)n);
	return 0;
}

/* The value of object id; 0, or -1 when there is no instance now (the
 * reading failed). */
static int get(int id, const struct mib_ctx *c, struct snmp_val *v)
{
	const struct odi_stat *s = c->st;
	uint64_t u;

	memset(v, 0, sizeof(*v));
	if (id >= G_ALARM && id < G_ALARM + 7) {
		if (s->alarm_rc)
			return -1;
		v_bool(v, (s->alarms >> (id - G_ALARM + 1) & 1) != 0);
		return 0;
	}
	if (id >= R_RES && id < R_RES + RES_OBJS)
		return c->res ? resource(c->res(), id - R_RES, v) : -1;
	switch (id) {
	case SYS_DESCR: v_str(v, c->descr); break;
	case SYS_OBJECTID:
		set_oid(&ymod_root, ymod_pfx, 7);
		v->type = SNMP_OID;
		v->o = &ymod_root;
		break;
	case SYS_UPTIME:
	case S_UPTIME: v_uint(v, SNMP_TIMETICKS, c->ticks); break;
	case SYS_CONTACT: v_str(v, c->contact); break;
	case SYS_NAME: v_str(v, c->name); break;
	case SYS_LOCATION: v_str(v, c->location); break;
	case G_STATE:
		if (s->pon_rc || !s->pon_known)
			return -1;
		v_int(v, s->pon);
		break;
	case G_DURATION:
		if (!s->pon_known)
			return -1;
		v_uint(v, SNMP_GAUGE32, (uint64_t)(s->t - s->pon_since) & 0xffffffffu);
		break;
	case G_LASTCHANGE: v_uint(v, SNMP_TIMETICKS, s->pon_change); break;
	case G_RECSTATE:
		if (!s->rec_state)
			return -1;
		v_int(v, s->rec_state);
		break;
	case G_RECACTIONS: v_uint(v, SNMP_COUNTER32, s->rec_actions); break;
	case G_PVID: v_int(v, s->vlan_vid); break;
	case G_OLTVID: v_int(v, s->vlan_olt); break;
	case G_VLANFAULT:
		if (!s->vlan_checked)
			return -1;
		v_int(v, s->vlan_fault);
		break;
	case G_VLANOLTVID:
		if (!s->vlan_pon)
			return -1;
		v_int(v, s->vlan_pon);
		break;
	case G_VLANCHANGES: v_uint(v, SNMP_COUNTER32, s->vlan_changes); break;
	case G_OLTMODE: v_int(v, c->olt_mode); break;
	case G_SERIAL: v_str(v, c->gpon_sn); break;
	case G_SD:
	case G_SYNC:
		if (s->link_rc)
			return -1;
		v_bool(v, (id == G_SD ? s->sd : s->sync) != 0);
		break;
	case G_INOCT:
	case G_OUTOCT:
		if (!c->octets || c->octets(c->octx, id == G_OUTOCT, &u))
			return -1;
		v_uint(v, SNMP_COUNTER64, u);
		break;
	case O_TEMP:
	case O_VOLT:
	case O_BIAS:
	case O_TX:
	case O_RX:
		if (s->optics_rc)
			return -1;
		v_int(v, id == O_TEMP   ? s->temp_dc
			 : id == O_VOLT ? s->volt_mv
			 : id == O_BIAS ? s->bias_ua
			 : id == O_TX   ? s->tx_cdbm
					: s->rx_cdbm);
		break;
	case S_VERSION: v_str(v, c->odi_version); break;
	case S_STOCKBASE: v_str(v, c->stock_base); break;
	case S_RUNBANK: v_int(v, s->bank_running); break;
	case S_COMMITBANK: v_int(v, s->bank_committed); break;
	case S_FWTRIAL:
		if (s->bank_running < 0 || s->bank_committed < 0)
			return -1;
		v_bool(v, s->bank_running != s->bank_committed);
		break;
	case S_OMCIRUN:
		if (s->omci_pid < 0)
			return -1;
		v_bool(v, s->omci_pid > 0);
		break;
	case S_OMCIRESTARTS: v_uint(v, SNMP_COUNTER32, s->omci_restarts); break;
	case S_CFGSTATE: v_int(v, s->cfg_state); break;
	case S_CFGEVENT: v_int(v, s->cfg_event); break;
	case S_CFGEVENTTIME: v_uint(v, SNMP_TIMETICKS, s->cfg_event_ticks); break;
	case S_LINKDROP: v_bool(v, s->link_dropped); break;
	case S_SAFEMODE: v_bool(v, s->safe_mode); break;
	case S_REBOOT:
		if (at_reboot_state() < 0)
			return -1;
		v_int(v, at_reboot_state());
		break;
	case S_REASONS:
	case S_PROBLEMS:
		at_list(id == S_REASONS, list, sizeof(list));
		v_str(v, list);
		break;
	default: return -1;
	}
	return 0;
}

/* Entry with exactly this OID, or -1. */
static int find(const struct snmp_oid *o)
{
	struct snmp_oid e;
	int k;

	for (k = 0; k < NTAB; k++) {
		ent_oid(&tab[k], &e);
		if (!snmp_oid_cmp(&e, o))
			return k;
	}
	return -1;
}

/* GetNext: the first readable entry after o; 0 with *out set, else -1. */
static int next(const struct snmp_oid *o, const struct mib_ctx *c, struct snmp_oid *out,
		struct snmp_val *v)
{
	int k;

	for (k = 0; k < NTAB; k++) {
		ent_oid(&tab[k], out);
		if (snmp_oid_cmp(out, o) > 0 && !get(tab[k].id, c, v))
			return 0;
	}
	return -1;
}

static void exact(const struct snmp_oid *o, const struct mib_ctx *c, struct snmp_val *v)
{
	int k = find(o);

	if (k >= 0 && !get(tab[k].id, c, v))
		return;
	memset(v, 0, sizeof(*v));
	v->type = SNMP_NOSUCHOBJECT;
	if (k >= 0) {
		v->type = SNMP_NOSUCHINSTANCE;
		return;
	}
	/* An object we have, with another instance: noSuchInstance. */
	for (k = 0; k < NTAB; k++) {
		struct snmp_oid e;

		ent_oid(&tab[k], &e);
		e.n--;
		if (o->n >= e.n && !memcmp(o->a, e.a, e.n * sizeof(e.a[0]))) {
			v->type = SNMP_NOSUCHINSTANCE;
			return;
		}
	}
}

static struct snmp_msg req;

size_t snmp_answer(const uint8_t *in, size_t len, uint8_t *out, size_t cap, const struct mib_ctx *c)
{
	struct snmp_enc e;
	struct snmp_hdr h;
	struct snmp_val v;
	struct snmp_oid o;
	unsigned k, nonrep = 0;
	int r, err = 0, maxrep = 0;

	if (snmp_parse(in, len, &req) || req.version != SNMP_V2C || !c->community || !*c->community ||
	    req.commlen != strlen(c->community) || memcmp(req.comm, c->community, req.commlen))
		return 0;
	if (req.pdu != SNMP_PDU_GET && req.pdu != SNMP_PDU_GETNEXT && req.pdu != SNMP_PDU_GETBULK &&
	    req.pdu != SNMP_PDU_SET)
		return 0;
	snmp_enc_init(&e, out, cap);
	if (req.pdu == SNMP_PDU_SET) {
		/* read-only: every Set is refused, the varbinds echoed */
		snmp_enc_head(&e, &h, req.comm, req.commlen, SNMP_PDU_RESPONSE, req.reqid,
			      SNMP_ERR_NOACCESS, req.nvb ? 1 : 0);
		for (k = 0; k < req.nvb; k++)
			if (snmp_enc_vb(&e, &req.vb[k].oid, &req.vb[k].v))
				return 0;
		return snmp_enc_tail(&e, &h);
	}
	snmp_enc_head(&e, &h, req.comm, req.commlen, SNMP_PDU_RESPONSE, req.reqid, 0, 0);
	if (req.pdu == SNMP_PDU_GETBULK) {
		nonrep = req.e1 < 0 ? 0 : (unsigned)req.e1;
		if (nonrep > req.nvb)
			nonrep = req.nvb;
		maxrep = req.e2 < 0 ? 0 : req.e2 > SNMP_BULK_MAX ? SNMP_BULK_MAX : req.e2;
	} else {
		nonrep = req.nvb;
	}
	for (k = 0; k < nonrep && !err; k++) {
		if (req.pdu == SNMP_PDU_GET) {
			exact(&req.vb[k].oid, c, &v);
			err = snmp_enc_vb(&e, &req.vb[k].oid, &v);
			continue;
		}
		if (next(&req.vb[k].oid, c, &o, &v)) {
			memset(&v, 0, sizeof(v));
			v.type = SNMP_ENDOFMIBVIEW;
			o = req.vb[k].oid;
		}
		err = snmp_enc_vb(&e, &o, &v);
	}
	if (err && req.pdu != SNMP_PDU_GETBULK) {
		/* tooBig: the same response with no varbinds */
		snmp_enc_init(&e, out, cap);
		snmp_enc_head(&e, &h, req.comm, req.commlen, SNMP_PDU_RESPONSE, req.reqid,
			      SNMP_ERR_TOOBIG, 0);
		return snmp_enc_tail(&e, &h);
	}
	/* GetBulk repeaters: each advances from its own last OID; the
	 * response is cut at the last varbind that fits. */
	for (r = 0; r < maxrep && !err; r++) {
		int live = 0;

		for (k = nonrep; k < req.nvb && !err; k++) {
			struct snmp_oid *last = &req.vb[k].oid;

			if (next(last, c, &o, &v)) {
				memset(&v, 0, sizeof(v));
				v.type = SNMP_ENDOFMIBVIEW;
				o = *last;
			} else {
				live = 1;
			}
			if (!(err = snmp_enc_vb(&e, &o, &v)))
				*last = o;
		}
		if (!live)
			break;
	}
	return snmp_enc_tail(&e, &h);
}

/* Each notification's objects (besides sysUpTime.0 and snmpTrapOID.0;
 * ymodEventRepeat ends every one of ours; ymodVlanVid appends one more, as
 * RFC 3416 4.2.6 allows, since its OBJECTS can no longer change). */
#define TRAP_OBJS 3
static const uint8_t trap_objs[TRAP_N][TRAP_OBJS] = {
	[TRAP_GPON_DOWN] = { G_STATE, G_LASTCHANGE },
	[TRAP_GPON_UP] = { G_STATE, G_LASTCHANGE },
	[TRAP_ALARM_RAISED] = { E_ALARM, 0 },
	[TRAP_ALARM_CLEARED] = { E_ALARM, 0 },
	[TRAP_OMCI_DOWN] = { S_OMCIRESTARTS, 0 },
	[TRAP_OMCI_UP] = { S_OMCIRESTARTS, 0 },
	[TRAP_CONFIG_ROLLBACK] = { S_CFGSTATE, 0 },
	[TRAP_RX_LOW] = { O_RX, 0 },
	[TRAP_RX_NORMAL] = { O_RX, 0 },
	[TRAP_LINK_DROPPED] = { G_STATE, 0 },
	[TRAP_LINK_RESTORED] = { G_STATE, 0 },
	[TRAP_PON_RECOVERY] = { E_ACTION, E_ATTEMPT }, /* ev->repeat is the attempt */
	[TRAP_SAFE_MODE] = { S_SAFEMODE, 0 },
	[TRAP_VLAN_VID] = { E_VLAN, G_PVID, G_OLTVID }, /* and E_FROM */
	[TRAP_VLAN_NORMAL] = { G_PVID, G_OLTVID },
	[TRAP_VLAN_RULES] = { E_OLD, E_NEW },
	[TRAP_REBOOT] = { E_REASON, S_REBOOT, E_TEXT },
	[TRAP_REBOOT_CLEAR] = { E_REASON, S_REBOOT, E_AFTER },
	[TRAP_PROBLEM] = { E_REASON, E_TEXT },
	[TRAP_PROBLEM_CLEAR] = { E_REASON, E_AFTER },
};

static void obj_oid(int id, struct snmp_oid *o)
{
	int k;

	if (id >= E_ALARM) {
		set_oid(o, ymod_pfx, 7);
		o->a[o->n++] = 1;
		o->a[o->n++] = 4;
		o->a[o->n++] = (uint32_t)(id - E_ALARM + 1);
		o->a[o->n++] = 0;
		return;
	}
	for (k = 0; k < NTAB && tab[k].id != id; k++)
		;
	ent_oid(&tab[k < NTAB ? k : 0], o);
}

size_t snmp_trap(uint8_t *out, size_t cap, const struct mib_ctx *c, const struct ev *ev, int32_t reqid)
{
	static const uint32_t uptime0[] = { 1, 3, 6, 1, 2, 1, 1, 3, 0 };
	static const uint32_t trapoid0[] = { 1, 3, 6, 1, 6, 3, 1, 1, 4, 1, 0 };
	static const uint32_t coldstart[] = { 1, 3, 6, 1, 6, 3, 1, 1, 5, 1 };
	struct snmp_enc e;
	struct snmp_hdr h;
	struct snmp_oid o, t;
	struct snmp_val v;
	int k, bad;

	if (ev->trap >= TRAP_N)
		return 0;
	snmp_enc_init(&e, out, cap);
	snmp_enc_head(&e, &h, c->community, c->community ? strlen(c->community) : 0, SNMP_PDU_TRAP2,
		      reqid, 0, 0);
	set_oid(&o, uptime0, 9);
	memset(&v, 0, sizeof(v));
	v_uint(&v, SNMP_TIMETICKS, c->ticks);
	bad = snmp_enc_vb(&e, &o, &v);
	if (ev->trap == TRAP_COLDSTART) {
		set_oid(&t, coldstart, 10);
	} else {
		set_oid(&t, ymod_pfx, 7);
		t.a[t.n++] = 2;
		t.a[t.n++] = 0;
		t.a[t.n++] = ev->trap;
	}
	set_oid(&o, trapoid0, 11);
	v.type = SNMP_OID;
	v.o = &t;
	bad |= snmp_enc_vb(&e, &o, &v);
	if (ev->trap != TRAP_COLDSTART) {
		for (k = 0; k <= TRAP_OBJS + 1; k++) {
			int id = k < TRAP_OBJS               ? trap_objs[ev->trap][k]
				 : k == TRAP_OBJS            ? E_REPEAT
				 : ev->trap == TRAP_VLAN_VID ? E_FROM
							     : 0;

			if (!id)
				continue;
			obj_oid(id, &o);
			if (id == E_ALARM || id == E_ACTION || id == E_VLAN)
				v_int(&v, ev->arg);
			else if (id == E_FROM)
				v_int(&v, ev->arg == PVE_LEARNED || ev->arg == PVE_INEFFECT
					      ? c->st->vlan_from
					      : 0);
			else if (id == E_REASON)
				v_int(&v, at_num(ev->arg < AT_N ? ev->arg : 0));
			else if (id == E_AFTER)
				v_uint(&v, SNMP_GAUGE32, (uint64_t)ev->after & 0xffffffffu);
			else if (id == E_TEXT) {
				snprintf(list, sizeof(list), "%.255s",
					 at_text(ev->arg < AT_N ? ev->arg : 0));
				v_str(&v, list);
			} else if (id == E_OLD || id == E_NEW)
				v_str(&v, id == E_OLD ? c->st->vlan_old : c->st->vlan_new);
			else if (id == E_ATTEMPT)
				v_uint(&v, SNMP_GAUGE32, ev->repeat);
			else if (id == E_REPEAT)
				v_uint(&v, SNMP_GAUGE32,
				       ev->trap == TRAP_PON_RECOVERY ? 0 : ev->repeat);
			else if (get(id, c, &v))
				v.type = SNMP_NULL; /* unreadable now: still say which */
			bad |= snmp_enc_vb(&e, &o, &v);
		}
	}
	return bad ? 0 : snmp_enc_tail(&e, &h);
}
