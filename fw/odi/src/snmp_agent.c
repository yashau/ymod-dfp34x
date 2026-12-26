/* SNMP agent, trap sender, event log and host link drop for `odi
 * daemon`; see snmp_agent.h. All state is static; nothing is allocated
 * except the U-Boot environment copy, mapped for a moment every 5
 * minutes and unmapped again. */
#include "snmp_agent.h"

#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <time.h>
#include <unistd.h>

#include "attn.h"
#include "ctl.h"
#include "dns.h"
#include "events.h"
#include "log.h"
#include "metrics.h"
#include "pvid.h"
#include "reg.h"
#include "safe.h"
#include "show.h"
#include "snmp_mib.h"
#include "util.h"

#ifndef ODI_VERSION
#define ODI_VERSION "dev"
#endif

static int sock = -1;
static uint32_t cur_addr;
static unsigned cur_port;
static int bind_failed;
static long long start_ms;
static struct ev_det det;
static struct ld ld;
static long long restored_at = -1;
static int last_cfg_state = -1;
static int rolled_before; /* a rollback in the boot before, to report */
static int rolled_reload; /* the next reload is a rollback's */
static const struct hw *hw;
/* ODI_MODEL_NAME: from the Makefile (fw/models/<model>/model.conf) */
#define DESCR_FMT ODI_MODEL_NAME " GPON ONU stick, yMod %s, stock base %s"
static char base[40]; /* stock_base(): odi is the firmware; this is what it is built on */
/* room for the format with both strings at their longest */
static char descr[sizeof(DESCR_FMT) + sizeof(ODI_VERSION) + sizeof(base)];
static uint8_t inbuf[SNMP_MSG_MAX + 1], outbuf[SNMP_MSG_MAX];
static int32_t trap_id;
static struct metrics_in min;

/* Registry indices, looked up once. */
static int k_enable, k_comm, k_listen, k_port, k_src, k_name, k_loc, k_contact, k_recv, k_repeat,
    k_rxlow, k_ld, k_grace, k_hold, k_sn, k_olt;

static long long now_ms(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static uint32_t ticks(void)
{
	return (uint32_t)((now_ms() - start_ms) / 10);
}

/* ---- value checks ---- */

static int msg(char *m, size_t cap, const char *s)
{
	snprintf(m, cap, "%s", s);
	return -1;
}

int chk_community(const char *s, char *m, size_t cap)
{
	for (; *s; s++)
		if ((unsigned char)*s <= 0x20 || (unsigned char)*s >= 0x7f)
			return msg(m, cap, "only printable ASCII without spaces is allowed");
	return 0;
}

static int ip4(const char *s, size_t n, uint32_t *a)
{
	char b[16];
	unsigned long v;

	if (n >= sizeof(b))
		return -1;
	memcpy(b, s, n);
	b[n] = 0;
	if (parse_ipv4(b, &v))
		return -1;
	*a = (uint32_t)v;
	return 0;
}

/* Decimal 0..max after s, to the end. */
static int num(const char *s, unsigned max, unsigned *v)
{
	unsigned x = 0;

	if (!*s)
		return -1;
	for (; *s; s++) {
		if (*s < '0' || *s > '9' || (x = x * 10 + (unsigned)(*s - '0')) > max)
			return -1;
	}
	*v = x;
	return 0;
}

int parse_source(const char *s, uint32_t *net, uint32_t *mask)
{
	const char *sl = strchr(s, '/');
	unsigned p = 32;

	if (ip4(s, sl ? (size_t)(sl - s) : strlen(s), net) || (sl && num(sl + 1, 32, &p)))
		return -1;
	*mask = p ? 0xffffffffu << (32 - p) : 0;
	*net &= *mask;
	return 0;
}

/* host[:port], port 162 if not given; host is a name or an IPv4
 * address, not 0.0.0.0. */
int parse_receiver(const char *s, char *host, size_t hcap, unsigned *port)
{
	*port = 162;
	if (parse_host_port(s, host, hcap, port))
		return -1;
	return strcmp(host, "0.0.0.0") ? 0 : -1;
}

int parse_dbm(const char *s, int *cdbm)
{
	int neg = *s == '-', v = 0, d = 0;

	s += neg;
	if (*s < '0' || *s > '9')
		return -1;
	for (; *s >= '0' && *s <= '9' && v <= 100; s++)
		v = v * 10 + (*s - '0');
	if (*s == '.') {
		if (s[1] < '0' || s[1] > '9' || s[2])
			return -1;
		d = s[1] - '0';
		s += 2;
	}
	if (*s)
		return -1;
	v = v * 100 + d * 10;
	*cdbm = neg ? -v : v;
	return *cdbm < -5000 || *cdbm > 1000 ? -1 : 0;
}

int chk_source(const char *s, char *m, size_t cap)
{
	uint32_t n, k;

	return parse_source(s, &n, &k) ? msg(m, cap, "must be an IPv4 address or a.b.c.d/n") : 0;
}

int chk_receiver(const char *s, char *m, size_t cap)
{
	char h[DNS_NAME_MAX + 1];
	unsigned p;

	return parse_receiver(s, h, sizeof(h), &p)
		   ? msg(m, cap, "must be host[:port], a host name or IPv4 address")
		   : 0;
}

int chk_dbm(const char *s, char *m, size_t cap)
{
	int v;

	if (!*s || !parse_dbm(s, &v))
		return 0;
	return msg(m, cap,
		   "must be dBm from -50 to 10, at most one decimal (e.g. \"-28.5\"), or empty");
}

/* ---- the MIB context ---- */

static int octets(void *ctx, int dir, uint64_t *v)
{
	(void)ctx;
	return hw ? rt_stat(&hw->rt.ro, RT_PORT_PON, dir ? 5 : 0, v) : -1; /* ifIn/ifOutOctets */
}

static const struct res *resources(void)
{
	return res_get(hw, ev_stat.omci_pid, mono_ms());
}

static void mib(struct mib_ctx *c)
{
	memset(c, 0, sizeof(*c));
	c->community = cfg_str(&ca, k_comm);
	c->st = &ev_stat;
	c->ticks = ticks();
	c->descr = descr;
	c->name = cfg_str_or_host(&ca, k_name);
	c->location = cfg_str(&ca, k_loc);
	c->contact = cfg_str(&ca, k_contact);
	c->odi_version = ODI_VERSION;
	c->stock_base = base;
	c->gpon_sn = cfg_str(&ca, k_sn);
	c->olt_mode = enum_index(en_olt_mode, cfg_str(&ca, k_olt));
	c->octets = octets;
	c->res = resources;
}

/* ---- socket ---- */

static void sock_close(void)
{
	if (sock >= 0)
		close(sock);
	sock = -1;
}

static void sock_sync(FILE *o)
{
	unsigned long a = 0;
	unsigned port = (unsigned)cfg_int(&ca, k_port);
	struct sockaddr_in sa;

	if (!cfg_int(&ca, k_enable) || !*cfg_str(&ca, k_comm)) {
		if (sock >= 0)
			fprintf(o, "odi daemon: SNMP agent stopped\n");
		sock_close();
		cur_port = 0;
		return;
	}
	if (*cfg_str(&ca, k_listen))
		parse_ipv4(cfg_str(&ca, k_listen), &a);
	if (cur_addr == a && cur_port == port && (sock >= 0 || bind_failed))
		return; /* a failed bind is retried when the settings change */
	sock_close();
	cur_addr = (uint32_t)a;
	cur_port = port;
	bind_failed = 0;
	memset(&sa, 0, sizeof(sa));
	sa.sin_family = AF_INET;
	sa.sin_port = htons((uint16_t)port);
	sa.sin_addr.s_addr = htonl(cur_addr);
	if ((sock = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0)) < 0 ||
	    bind(sock, (struct sockaddr *)&sa, sizeof(sa)) < 0) {
		fprintf(o, "odi daemon: SNMP agent on udp port %u: %s\n", port, strerror(errno));
		sock_close();
		bind_failed = 1;
		return;
	}
	fprintf(o, "odi daemon: SNMP agent on udp port %u\n", port);
}

static int allowed(uint32_t src)
{
	unsigned k, n = cfg_list_n(&ca, k_src);

	for (k = 0; k < n; k++) {
		uint32_t net, mask;

		if (!parse_source(cfg_list_item(&ca, k_src, k), &net, &mask) && (src & mask) == net)
			return 1;
	}
	return n == 0;
}

static void serve(void)
{
	int k;

	for (k = 0; k < 16; k++) { /* bounded work per wake-up */
		struct sockaddr_in from;
		socklen_t fl = sizeof(from);
		struct mib_ctx c;
		ssize_t n;
		size_t r;

		/* zeroed: what is checked below never depends on recvfrom
		 * having filled it */
		memset(&from, 0, sizeof(from));
		n = recvfrom(sock, inbuf, sizeof(inbuf), 0, (struct sockaddr *)&from, &fl);
		if (n < 0)
			return;
		if (fl != sizeof(from) || from.sin_family != AF_INET ||
		    !allowed(ntohl(from.sin_addr.s_addr)) || (size_t)n > SNMP_MSG_MAX)
			continue;
		mib(&c);
		if ((r = snmp_answer(inbuf, (size_t)n, outbuf, sizeof(outbuf), &c)) != 0)
			sendto(sock, outbuf, r, MSG_DONTWAIT, (struct sockaddr *)&from, fl);
	}
}

int agent_fd(void)
{
	return sock;
}

void agent_input(void)
{
	if (sock >= 0)
		serve();
}

/* ---- events ---- */

static const char *const alarm_ids[8] = { "",   "LOS", "LOF",       "LOM",
					  "SF", "SD",  "TxTooLong", "TxMismatch" };

static const char *const alarm_text[8] = { "",
					   "LOS (loss of signal)",
					   "LOF (loss of frame)",
					   "LOM (loss of multiframe)",
					   "SF (signal fail)",
					   "SD (signal degrade)",
					   "TxTooLong",
					   "TxMismatch" };

/* "LOS, SD": the alarms raised now (bit t of on), and those of held
 * that are clear between two times. */
static void alarms_now(char *b, size_t cap, unsigned on, unsigned held)
{
	size_t o = 0;
	int t;

	snprintf(b, cap, "%s", ev_stat.alarm_rc ? "not read" : "none");
	for (t = 1; t <= 7 && !ev_stat.alarm_rc && o < cap; t++)
		if ((on | held) >> t & 1)
			o += (size_t)snprintf(b + o, cap - o, "%s%s%s", o ? ", " : "", alarm_ids[t],
					      on >> t & 1 ? "" : " (comes and goes)");
}

/* 0.01 dBm as "-21.60". */
static void dbm(int v, char *b, size_t cap)
{
	unsigned a = (unsigned)(v < 0 ? -v : v);

	snprintf(b, cap, "%s%u.%02u", v < 0 ? "-" : "", a / 100, a % 100);
}

static char rolled_why[128]; /* the last config rollback's reason */

/* Trap receivers may be host names, resolved by odi daemon's
 * non-blocking DNS client: cached for the answer's TTL, asked again
 * after a send fails. A name that does not resolve is logged once per
 * reason, and again when it resolves. */
static struct dnsc *dnsp;
static char recv_err[4][48];

void agent_dns(struct dnsc *d)
{
	dnsp = d;
}

/* 0 and the receiver's address, 1 while it resolves, -1 if it does not. */
static int receiver(unsigned k, char *host, size_t hcap, unsigned long *a, unsigned *port)
{
	const char *why = "no DNS client";
	int rc;

	if (parse_receiver(cfg_list_item(&ca, k_recv, k), host, hcap, port))
		return -1;
	if (!dnsp)
		rc = parse_ipv4(host, a) ? -1 : 0;
	else
		rc = dns_get(dnsp, host, a, mono_ms(), &why);
	if (k >= sizeof(recv_err) / sizeof(recv_err[0]))
		return rc;
	if (rc < 0 && strcmp(recv_err[k], why)) {
		odi_log(LS_WARNING, "trapReceiver", "",
			"trap receiver %s does not resolve (%s): its traps are dropped", host, why);
		snprintf(recv_err[k], sizeof(recv_err[k]), "%s", why);
	} else if (rc == 0 && recv_err[k][0]) {
		odi_log(LS_NOTICE, "trapReceiver", "", "trap receiver %s resolves again", host);
		recv_err[k][0] = 0;
	}
	return rc;
}

/* outbuf's len bytes to receiver k; receiver()'s answer (sent if 0). */
static int send_to(unsigned k, size_t len)
{
	char host[DNS_NAME_MAX + 1];
	struct sockaddr_in to;
	unsigned long a;
	unsigned port;
	int rc = receiver(k, host, sizeof(host), &a, &port);

	if (rc)
		return rc;
	memset(&to, 0, sizeof(to));
	to.sin_family = AF_INET;
	to.sin_port = htons((uint16_t)port);
	to.sin_addr.s_addr = htonl((uint32_t)a);
	if (sendto(sock, outbuf, len, MSG_DONTWAIT, (struct sockaddr *)&to, sizeof(to)) < 0 && dnsp)
		dns_expire(dnsp, host);
	return 0;
}

/* The trap encoded into outbuf; its length, 0 if it does not fit. */
static size_t encode_trap(const struct ev *ev)
{
	struct mib_ctx c;

	mib(&c);
	return snmp_trap(outbuf, sizeof(outbuf), &c, ev, ++trap_id & 0x7fffffff);
}

/* Bit k: the coldStart waits for receiver k's name to resolve. coldStart
 * is the reboot signal, so it is held for a name still being looked up
 * at start; no other trap is. */
static unsigned cold_pending;

/* Every pass: start lookups before a trap needs them, and send a held
 * coldStart once its receiver resolves (dropped if it does not). */
static void resolve_receivers(void)
{
	char host[DNS_NAME_MAX + 1];
	unsigned k, port;
	unsigned long a;

	for (k = 0; k < cfg_list_n(&ca, k_recv); k++) {
		int rc = receiver(k, host, sizeof(host), &a, &port);

		if (k >= 8 * sizeof(cold_pending) || !(cold_pending & 1u << k) || rc == 1)
			continue;
		cold_pending &= ~(1u << k);
		if (rc == 0 && sock >= 0) {
			const struct ev cold = { TRAP_COLDSTART, 0, 0, 0, 0 };
			size_t len = encode_trap(&cold);

			if (len)
				(void)send_to(k, len);
		}
	}
}

static void send_trap(const struct ev *ev)
{
	unsigned k, n = cfg_list_n(&ca, k_recv);
	size_t len;

	if (sock < 0 || !n || !(len = encode_trap(ev)))
		return;
	for (k = 0; k < n; k++)
		if (send_to(k, len) == 1 && ev->trap == TRAP_COLDSTART && k < 8 * sizeof(cold_pending))
			cold_pending |= 1u << k;
}

/* ymodVlanVid (pvid.h): what the OLT's rule said, and what odi did; rep:
 * the repeat's suffix. */
static void vlan_report(const struct ev *ev, const char *rep)
{
	static const char *const why[] = { "",           "learned",  "mismatch", "unresolved",
					   "notApplied", "inEffect", "waiting" };
	const struct odi_stat *s = &ev_stat;
	char sd[LOG_SD_MAX + 1] = "", vid[12], olt[12], from[12], rule[12], keep[48];
	int a = ev->arg <= PVE_WAITING ? ev->arg : PVE_NONE;
	int was = a == PVE_LEARNED || a == PVE_INEFFECT ? s->vlan_from : 0;

	snprintf(vid, sizeof(vid), "%d", s->vlan_vid);
	snprintf(olt, sizeof(olt), "%d", s->vlan_olt);
	snprintf(from, sizeof(from), "%d", was);
	snprintf(rule, sizeof(rule), "%d", s->vlan_rule);
	log_sd(sd, sizeof(sd), "vlanVid", "reason", why[a], "vid", vid, "olt", olt, "from", from,
	       "rule", rule, LOG_SD_END);
	switch (a) {
	case PVE_LEARNED:
		if (was)
			odi_log(
			    LS_WARNING, "vlanVid", sd,
			    "VLAN CHANGED by the OLT: its rule for the LAN port now gives VID %d "
			    "(rule %d), not %d; odi has set VID %d and checks it next",
			    s->vlan_olt, s->vlan_rule, was, s->vlan_known);
		else
			odi_log(
			    LS_NOTICE, "vlanVid", sd,
			    "the OLT's rule for the LAN port gives VID %d (rule %d): odi has set "
			    "it",
			    s->vlan_olt, s->vlan_rule);
		break;
	case PVE_INEFFECT:
		odi_log(LS_WARNING, "vlanVid", sd,
			"VLAN CHANGE in effect: the OLT moved the LAN port from VID %d to %d, and "
			"the rule for VID %d is there",
			was, s->vlan_vid, s->vlan_vid);
		break;
	case PVE_MISMATCH:
		odi_log(LS_ERR, "vlanVid", sd,
			"VLAN FAULT: vlan.vid %d is pinned, but the OLT's rule for the LAN port "
			"gives VID %d (rule %d): no service until vlan.vid is %d, or 0 to follow "
			"the OLT%s",
			s->vlan_known, s->vlan_olt, s->vlan_rule, s->vlan_olt, rep);
		break;
	case PVE_UNRESOLVED:
		if (s->vlan_known)
			snprintf(keep, sizeof(keep), "odi keeps VID %d", s->vlan_known);
		else
			snprintf(keep, sizeof(keep), "odi knows no VID to set");
		odi_log(LS_ERR, "vlanVid", sd,
			"VLAN FAULT: no single usable VID for the LAN port from the OLT: %s; %s%s",
			s->vlan_why, keep, rep);
		break;
	case PVE_NOTAPPLIED:
		odi_log(LS_ERR, "vlanVid", sd,
			"VLAN FAULT: VID %d was set but the LAN port has no rule for it: no "
			"service on it; odi changes nothing more before a reboot (required), "
			"which starts omci_app with it%s",
			s->vlan_known, rep);
		break;
	case PVE_WAITING:
		if (s->vlan_vid)
			odi_log(LS_ERR, "vlanVid", sd,
				"VLAN FAULT: the OLT's rule for VID %d on the LAN port is gone: no "
				"service on it; odi has yet to read the new one, and waits (%s)%s",
				s->vlan_vid, s->vlan_why, rep);
		else
			odi_log(
			    LS_ERR, "vlanVid", sd,
			    "VLAN FAULT: the OLT's rule for the LAN port gives VID %d (rule %d) "
			    "and no VID is set: no service; odi waits to set it (%s)%s",
			    s->vlan_olt, s->vlan_rule, s->vlan_why, rep);
		break;
	default: break;
	}
}

/* Each event is one log line: the MSGID and the SD-ID are the event's
 * name (as the YMOD-MIB notification), the SD-PARAMs its values. */
static void report(const struct ev *ev, unsigned grace)
{
	const struct odi_stat *s = &ev_stat;
	char sd[LOG_SD_MAX + 1], rep[40] = "", v1[24], v2[24], af[24], as[24], al[48];
	int t = ev->arg < 8 ? ev->arg : 0, a = t ? t - 1 : 0;

	sd[0] = 0;
	fmt_dur(ev->after, af, sizeof(af));
	snprintf(as, sizeof(as), "%lld", ev->after);
	if (ev->repeat)
		snprintf(rep, sizeof(rep), " (still active, report %u)", (unsigned)ev->repeat + 1);
	switch (ev->trap) {
	case TRAP_COLDSTART:
		snprintf(v1, sizeof(v1), "%d", s->bank_running);
		fmt_dur(s->t, v2, sizeof(v2));
		log_sd(sd, sizeof(sd), "coldStart", "version", ODI_VERSION, "bank",
		       s->bank_running < 0 ? "?" : v1, LOG_SD_END);
		odi_log(LS_INFO, "coldStart", sd,
			"odi daemon started: odi %s, bank %s, %s after the stick's boot",
			ODI_VERSION, s->bank_running < 0 ? "?" : v1, v2);
		break;
	case TRAP_GPON_DOWN:
	case TRAP_GPON_UP:
		snprintf(v1, sizeof(v1), "%u", (unsigned)s->pon);
		snprintf(v2, sizeof(v2), "%lld", s->t - s->pon_since);
		if (ev->trap == TRAP_GPON_DOWN) {
			char was[40] = ", no O5 since odi daemon started";
			char st[24], dn[24];

			alarms_now(al, sizeof(al), s->alarms, 0);
			if (s->pon_changed)
				snprintf(was, sizeof(was), ", %s before that",
					 rt_pon_state_names[s->pon_prev & 7]);
			fmt_dur(s->t - s->pon_since, st, sizeof(st));
			fmt_dur(s->t - det.c[EC_GPON].since, dn, sizeof(dn));
			log_sd(sd, sizeof(sd), "gponDown", "state", v1, "since", v2, "alarms", al,
			       LOG_SD_END);
			odi_log(
			    LS_CRIT, "gponDown", sd,
			    "GPON down for %s: the ONU is in %s, not O5, for %s%s; alarms: %s; no "
			    "service until O5%s",
			    dn, rt_pon_state_names[s->pon & 7], st, was, al, rep);
		} else {
			log_sd(sd, sizeof(sd), "gponUp", "state", v1, "since", v2, "after", as,
			       LOG_SD_END);
			odi_log(LS_NOTICE, "gponUp", sd, "GPON up: the ONU is in O5 again after %s",
				af);
		}
		break;
	case TRAP_ALARM_RAISED:
		snprintf(v1, sizeof(v1), "%u", (unsigned)ev->count);
		log_sd(sd, sizeof(sd), "alarmRaised", "alarm", alarm_ids[t], "count", v1, LOG_SD_END);
		fmt_dur(s->t - det.c[EC_ALARM + a].since, v2, sizeof(v2));
		if (ev->count > 1)
			odi_log(LS_ERR, "alarmRaised", sd,
				"GPON alarm %s comes and goes: raised %s times in %s, %s now, in "
				"O%u%s",
				alarm_text[t], v1, v2, s->alarms >> t & 1 ? "raised" : "clear",
				(unsigned)s->pon, rep);
		else
			odi_log(LS_ERR, "alarmRaised", sd, "GPON alarm %s raised, in O%u%s",
				alarm_text[t], (unsigned)s->pon, rep);
		break;
	case TRAP_ALARM_CLEARED:
		snprintf(v1, sizeof(v1), "%u", (unsigned)ev->count);
		fmt_dur(s->t - det.f[a].last, v2, sizeof(v2));
		log_sd(sd, sizeof(sd), "alarmCleared", "alarm", alarm_ids[t], "after", as, "count",
		       v1, LOG_SD_END);
		if (det.f[a].held)
			odi_log(LS_NOTICE, "alarmCleared", sd,
				"GPON alarm %s cleared: raised %s times in %s, and clear for %s",
				alarm_text[t], v1, af, v2);
		else
			odi_log(LS_NOTICE, "alarmCleared", sd, "GPON alarm %s cleared after %s",
				alarm_text[t], af);
		break;
	case TRAP_OMCI_DOWN:
		log_sd(sd, sizeof(sd), "omciAppDown", LOG_SD_END);
		odi_log(LS_CRIT, "omciAppDown", sd,
			"omci_app is not running: the OLT gets no answer; odi daemon starts it "
			"again, once a minute at most%s",
			rep);
		break;
	case TRAP_OMCI_UP:
		snprintf(v1, sizeof(v1), "%u", s->omci_restarts);
		log_sd(sd, sizeof(sd), "omciAppUp", "restarts", v1, "after", as, LOG_SD_END);
		if (ev->after)
			odi_log(
			    LS_NOTICE, "omciAppUp", sd,
			    "omci_app is running again after %s (restarted by odi %s times since "
			    "odi daemon started)",
			    af, v1);
		else
			odi_log(
			    LS_NOTICE, "omciAppUp", sd,
			    "omci_app is another process than at the last check: it ended and was "
			    "started again in between");
		break;
	case TRAP_CONFIG_ROLLBACK:
		log_sd(sd, sizeof(sd), "configRollback", "why", rolled_why, LOG_SD_END);
		odi_log(LS_WARNING, "configRollback", sd,
			"config rolled back to the one before the last apply: %s", rolled_why);
		break;
	case TRAP_RX_LOW:
	case TRAP_RX_NORMAL: {
		const char *id = ev->trap == TRAP_RX_LOW ? "rxPowerLow" : "rxPowerNormal";

		snprintf(v1, sizeof(v1), "%d", s->rx_cdbm);
		dbm(s->rx_cdbm, v2, sizeof(v2));
		if (ev->trap == TRAP_RX_LOW) {
			log_sd(sd, sizeof(sd), id, "rx_cdbm", v1, LOG_SD_END);
			odi_log(LS_ERR, id, sd,
				"optical RX power %s dBm is below snmp.rx_power_low (%s)%s", v2,
				cfg_str(&ca, k_rxlow), rep);
		} else {
			log_sd(sd, sizeof(sd), id, "rx_cdbm", v1, "after", as, LOG_SD_END);
			odi_log(LS_NOTICE, id, sd,
				"optical RX power %s dBm is normal again after %s", v2, af);
		}
		break;
	}
	case TRAP_LINK_DROPPED:
		snprintf(v1, sizeof(v1), "%u", (unsigned)s->pon);
		snprintf(v2, sizeof(v2), "%u", grace);
		log_sd(sd, sizeof(sd), "hostLinkDropped", "state", v1, "grace", v2, LOG_SD_END);
		odi_log(LS_CRIT, "hostLinkDropped",
			sd, "host link taken down by odi: no GPON for %u s (pon.link_drop); back up in O5",
			grace);
		break;
	case TRAP_LINK_RESTORED:
		log_sd(sd, sizeof(sd), "hostLinkRestored", "after", as, LOG_SD_END);
		odi_log(LS_NOTICE, "hostLinkRestored", sd, "host link up again after %s", af);
		break;
	case TRAP_SAFE_MODE: {
		char why[128] = "";

		safe_active(why, sizeof(why));
		snprintf(v1, sizeof(v1), "%d", s->safe_boots);
		log_sd(sd, sizeof(sd), "safeMode", "boots", v1, LOG_SD_END);
		odi_log(
		    LS_ALERT, "safeMode", sd,
		    "SAFE MODE: %s; odi.toml is not used and omci_app is not started: no service; "
		    "leave it: odi system safe-mode off, then reboot%s",
		    why, rep);
		break;
	}
	case TRAP_PON_RECOVERY: {
		char v3[24], v4[24];

		snprintf(v1, sizeof(v1), "%u", (unsigned)ev->repeat);
		snprintf(v2, sizeof(v2), "%u", (unsigned)s->pon);
		snprintf(v3, sizeof(v3), "%lld", s->rec_next - s->t);
		snprintf(v4, sizeof(v4), "%s", ev->arg == PR_PON ? "ponReset" : "omciRestart");
		log_sd(sd, sizeof(sd), "ponRecovery", "action", v4, "attempt", v1, "state", v2,
		       "next", v3, LOG_SD_END);
		odi_log(LS_ERR, "ponRecovery", sd,
			"PON stuck in O%u: %s (attempt %u, next in %s s)", (unsigned)s->pon,
			ev->arg == PR_PON ? "PON re-activated" : "omci_app restarted",
			(unsigned)ev->repeat, v3);
		break;
	}
	case TRAP_VLAN_VID: vlan_report(ev, rep); break;
	case TRAP_VLAN_NORMAL:
		snprintf(v1, sizeof(v1), "%d", s->vlan_vid);
		snprintf(v2, sizeof(v2), "%d", s->vlan_olt);
		log_sd(sd, sizeof(sd), "vlanVidNormal", "vid", v1, "olt", v2, "after", as,
		       LOG_SD_END);
		odi_log(
		    LS_NOTICE, "vlanVidNormal", sd,
		    "VLAN fault cleared after %s: the LAN port has the rule for VID %d again, the "
		    "OLT's",
		    af, s->vlan_vid);
		break;
	case TRAP_VLAN_RULES:
		log_sd(sd, sizeof(sd), "vlanRules", "old", s->vlan_old, "new", s->vlan_new,
		       LOG_SD_END);
		odi_log(LS_WARNING, "vlanRules", sd,
			"VLAN CHANGED by the OLT: its rules for the LAN port were: %s; now: %s "
			"(vlan.mode auto passes them on: the router's VLAN must match)",
			s->vlan_old, s->vlan_new);
		break;
	case TRAP_REBOOT:
	case TRAP_REBOOT_CLEAR:
	case TRAP_PROBLEM:
	case TRAP_PROBLEM_CLEAR: {
		static const char *const ids[] = { "rebootNeeded", "rebootCleared", "problem",
						   "problemCleared" };
		const char *id = ids[ev->trap - TRAP_REBOOT];
		int i = ev->arg < AT_N ? ev->arg : 0;

		if (ev->trap == TRAP_REBOOT)
			log_sd(sd, sizeof(sd), id, "reason", at_name(i), "need", at_need(i),
			       LOG_SD_END);
		else if (ev->trap == TRAP_PROBLEM)
			log_sd(sd, sizeof(sd), id, "reason", at_name(i), LOG_SD_END);
		else
			log_sd(sd, sizeof(sd), id, "reason", at_name(i), "after", as, LOG_SD_END);
		if (ev->trap == TRAP_REBOOT || ev->trap == TRAP_PROBLEM)
			odi_log(at_sev(i), id, sd, "%s: %s%s", at_title(i), at_text(i), rep);
		else
			odi_log(LS_NOTICE, id, sd, "%s over after %s; it was: %s", at_title(i), af,
				at_text(i));
		break;
	}
	default: /* TRAP_N or out of range: not a notification */ break;
	}
}

/* The states that have an event of their own, for the list (attn.h):
 * after ev_detect, whose conditions they are. */
static void own_items(unsigned grace)
{
	const struct odi_stat *s = &ev_stat;
	char al[48], v[16];
	int t, a = 0;
	unsigned k;

	alarms_now(al, sizeof(al), s->alarms, 0);
	at_set(AT_PON, det.c[EC_GPON].active, "PON down: %s, not O5; alarms: %s",
	       rt_pon_state_names[s->pon & 7], al);
	if (det.c[EC_GPON].active)
		at_since(AT_PON, det.c[EC_GPON].since);
	for (t = 0; t < 7; t++)
		a |= det.c[EC_ALARM + t].active << (t + 1);
	alarms_now(al, sizeof(al), s->alarms, (unsigned)a);
	/* with the PON down they are in its line */
	at_set(AT_ALARM, a && !det.c[EC_GPON].active, "GPON alarms: %s", al);
	at_set(AT_OMCI, det.c[EC_OMCI].active,
	       "omci_app is not running: the OLT gets no answer; odi daemon starts it again, once "
	       "a minute at most");
	dbm(s->rx_cdbm, v, sizeof(v));
	at_set(AT_RXLOW, det.c[EC_RXLOW].active,
	       "optical RX power %s dBm is below snmp.rx_power_low (%s)", v, cfg_str(&ca, k_rxlow));
	t = det.c[EC_VLAN].active ? s->vlan_fault : 0;
	if (t == PVE_MISMATCH)
		at_set(
		    AT_VLANFAULT, 1,
		    "vlan.vid %d is pinned but the OLT gives the LAN port VID %d: no service until "
		    "vlan.vid is %d, or 0",
		    s->vlan_known, s->vlan_olt, s->vlan_olt);
	else if (t == PVE_WAITING)
		at_set(AT_VLANFAULT, 1,
		       "the OLT's rule for the LAN port is not the VID in use: no service; odi has "
		       "yet to put it right, and waits: %s",
		       s->vlan_why);
	else /* a VID that did not take effect is AT_VLAN */
		at_set(AT_VLANFAULT, t == PVE_UNRESOLVED,
		       "the OLT gives no single usable VID for the LAN port: %s", s->vlan_why);
	at_set(AT_HOSTLINK, det.c[EC_LINK].active,
	       "odi has taken the host link down: no GPON for %u s (pon.link_drop)", grace);
	for (k = 0; k < cfg_list_n(&ca, k_recv) && k < sizeof(recv_err) / sizeof(recv_err[0]); k++)
		if (recv_err[k][0])
			break;
	a = k < cfg_list_n(&ca, k_recv) && k < sizeof(recv_err) / sizeof(recv_err[0]);
	at_set(AT_RECEIVER, a, "trap receiver %s does not resolve (%s): its traps are dropped",
	       a ? cfg_list_item(&ca, k_recv, k) : "", a ? recv_err[k] : "");
	at_set(
	    AT_SNMPPORT, bind_failed,
	    "the SNMP agent could not open udp port %u%s%s: no SNMP and no traps until snmp.port "
	    "or snmp.listen changes, or odi daemon starts again",
	    cur_port, *cfg_str(&ca, k_listen) ? " on " : "", cfg_str(&ca, k_listen));
}

/* For the login message (attn.h). */
static void publish(void)
{
	const struct odi_stat *s = &ev_stat;
	struct at_head h;

	memset(&h, 0, sizeof(h));
	if (s->pon_known && !s->pon_rc) {
		h.pon = (int)s->pon;
		h.prev = s->pon_changed ? (int)s->pon_prev : 0;
		h.first = !s->pon_changed;
		h.since = s->pon_since;
	}
	if (!s->optics_rc && s->t) {
		h.rx_ok = s->rx_cdbm <= -4000 ? 2 : 1;
		h.rx_cdbm = s->rx_cdbm;
	}
	if (strcmp(cfg_str(&ca, K("vlan.mode")), "pvid") || s->safe_mode)
		snprintf(h.vlan, sizeof(h.vlan), s->vlan_pon ? "%s, %d from the OLT" : "%s",
			 s->safe_mode ? "not set (safe mode)" : cfg_str(&ca, K("vlan.mode")),
			 s->vlan_pon);
	else if (at_on(AT_VLAN) == 1)
		snprintf(h.vlan, sizeof(h.vlan), "%d NOT APPLIED", s->vlan_known);
	else if (s->vlan_vid)
		snprintf(h.vlan, sizeof(h.vlan), "%d (%s)", s->vlan_vid,
			 cfg_int(&ca, K("vlan.vid")) ? "vlan.vid" : "from the OLT");
	else
		snprintf(h.vlan, sizeof(h.vlan), "none set");
	at_publish(&h, s->t);
}

static void events(unsigned grace)
{
	struct ev evs[EV_MAX + AT_N];
	struct ev_cfg c;
	int n, k;

	c.repeat = (unsigned)cfg_int(&ca, k_repeat);
	c.rx_low_on = *cfg_str(&ca, k_rxlow) && !parse_dbm(cfg_str(&ca, k_rxlow), &c.rx_low);
	if (!c.rx_low_on)
		c.rx_low = 0;
	n = ev_detect(&det, &ev_stat, &c, ev_stat.t, evs, EV_MAX);
	own_items(grace);
	n = at_events(ev_stat.t, c.repeat, evs, n, EV_MAX + AT_N);
	for (k = 0; k < n; k++) {
		report(&evs[k], grace);
		send_trap(&evs[k]);
	}
	publish();
}

void agent_start(const struct hw *h, FILE *o)
{
	struct hw_ro ro = hw_readonly(h);
	char vf[128];
	uint32_t en;
	long n;

	hw = h;
	start_ms = now_ms();
	k_enable = K("snmp.enable");
	k_comm = K("snmp.community");
	k_listen = K("snmp.listen");
	k_port = K("snmp.port");
	k_src = K("snmp.allowed_sources");
	k_name = K("snmp.sys_name");
	k_loc = K("snmp.sys_location");
	k_contact = K("snmp.sys_contact");
	k_recv = K("snmp.trap_receivers");
	k_repeat = K("snmp.trap_repeat");
	k_rxlow = K("snmp.rx_power_low");
	k_ld = K("pon.link_drop.enable");
	k_grace = K("pon.link_drop.grace");
	k_hold = K("pon.link_drop.hold_down");
	k_sn = K("identity.gpon_sn");
	k_olt = K("omci.olt_mode");
	memset(&ev_stat, 0, sizeof(ev_stat));
	memset(&ld, 0, sizeof(ld));
	ev_stat.omci_pid = -1;
	ev_stat.bank_running = ev_stat.bank_committed = ev_stat.bank_try = -1; /* attnd.c reads */
	ev_stat.safe_mode = safe_active(NULL, 0);
	ev_stat.safe_boots = safe_boots();
	restored_at = -1;
	last_cfg_state = -1;
	/* now, not later: one made while this daemon runs is for the next
	 * boot, and the reboot takes a few passes */
	rolled_before = rolled_read(1, rolled_why, sizeof(rolled_why));
	ev_init(&det, mono_now());
	n = h->read_file(h->ctx, "/etc/version", vf, sizeof(vf) - 1);
	vf[n > 0 ? n : 0] = 0;
	stock_base(vf, base, sizeof(base));
	snprintf(descr, sizeof(descr), DESCR_FMT, ODI_VERSION, base);
	memset(&min, 0, sizeof(min));
	min.st = &ev_stat;
	min.odi_version = ODI_VERSION;
	min.stock_base = base;
	min.octets = octets;
	min.res = resources;
	/* A daemon that died with the host link down must not leave it so. */
	if (ev_port_admin_get(&ro, &en) == 0 && !en) {
		fprintf(o, "odi daemon: the host link was left down; bringing it up\n");
		ev_port_admin(h, 1);
	}
}

void agent_pass(const struct hw *h, int pass, const struct cstate *s, int reloaded, FILE *o)
{
	long long now = mono_now();
	unsigned grace = (unsigned)cfg_int(&ca, k_grace);
	struct hw_ro ro = hw_readonly(h);
	int act;

	sock_sync(o);
	resolve_receivers();
	min.uptime = (now_ms() - start_ms) / 1000;
	metrics_sync(o, &min);
	ev_collect(&ro, &ev_stat, pass, now, ticks());
	if (s) {
		int over = last_cfg_state > CS_IDLE && s->st == CS_IDLE;

		if (reloaded && pass > 1 && !rolled_reload) {
			ev_stat.cfg_event = CFGEV_APPLIED;
			ev_stat.cfg_event_ticks = ticks();
		}
		rolled_reload = 0;
		/* the note a rollback leaves (ctl.h), one made by a reboot too;
		 * not at the first pass, ev_detect's base */
		if (pass > 1 && (rolled_read(0, rolled_why, sizeof(rolled_why)) || rolled_before)) {
			rolled_before = 0;
			ev_stat.cfg_event = CFGEV_ROLLEDBACK;
			ev_stat.cfg_event_ticks = ticks();
			ev_stat.cfg_rollbacks++;
			/* odi daemon's own (the deadline) is made after this
			 * pass's reload: the next one's is no apply */
			rolled_reload = over && !reloaded;
		} else if (over) {
			ev_stat.cfg_event = CFGEV_CONFIRMED;
			ev_stat.cfg_event_ticks = ticks();
		}
		last_cfg_state = ev_stat.cfg_state = s->st;
	}
	act = ld_step(&ld, (int)cfg_int(&ca, k_ld), ev_stat.pon_rc == 0, ev_stat.pon, now, grace,
		      (unsigned)cfg_int(&ca, k_hold));
	if (act == LD_DROP)
		ev_stat.link_dropped = 1;
	if (act == LD_RESTORE) {
		if (ev_port_admin(h, 1))
			fprintf(o, "odi daemon: host link: rtk_port_adminEnable_set failed\n");
		restored_at = now;
	}
	if (restored_at >= 0 && now - restored_at >= EV_LINK_SETTLE) {
		ev_stat.link_dropped = 0;
		restored_at = -1;
	}
	/* traps first: once the link is down they could not leave */
	events(grace);
	if (act == LD_DROP && ev_port_admin(h, 0))
		fprintf(o, "odi daemon: host link: rtk_port_adminEnable_set failed\n");
}

void agent_stop(const struct hw *h, FILE *o)
{
	if (ld.down || ev_stat.link_dropped) {
		fprintf(o, "odi daemon: stopping: host link up again\n");
		ev_port_admin(h, 1);
	}
	sock_close();
	metrics_stop();
}
