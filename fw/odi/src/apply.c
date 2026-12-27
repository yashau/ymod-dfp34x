/* Apply planning and the backends; see apply.h. */
#include "apply.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "ctl.h"
#include "board.h"
#include "datapath.h"
#include "dbg.h"
#include "omci.h"
#include "util.h"

void plan_build(const struct cfg *from, const struct cfg *to, struct plan *p)
{
	int k;

	memset(p, 0, sizeof(*p));
	for (k = 0; k < reg_nkeys; k++) {
		const struct key *kd = &reg_keys[k];

		if (cfg_key_equal(from, to, k))
			continue;
		p->keys[p->n++] = k;
		p->backends |= 1u << kd->backend;
		if (kd->aclass == AC_REBOOT)
			p->reboot = 1;
		if (kd->flags & KF_CONFIRM)
			p->confirm = 1;
		if (!strncmp(kd->path, "identity.mac", 12))
			p->mac = 1;
	}
	p->unknown = !cfg_unknown_equal(from, to);
}

/* Storm types odi manages, in rtk_rate_storm_group_t order. */
static const struct {
	int type;
	const char *key;
} storm_keys[] = {
	{ RT_STORM_UNKNOWN_UC, "switch.storm_control.unknown_unicast" },
	{ RT_STORM_UNKNOWN_MC, "switch.storm_control.unknown_multicast" },
	{ RT_STORM_MC, "switch.storm_control.multicast" },
	{ RT_STORM_BC, "switch.storm_control.broadcast" },
};
#define NSTORM 4

static int rtfail(FILE *out, const char *what, int rc)
{
	char e[48];

	fprintf(out, "  %s failed: %s\n", what, rt_strerr(rc, e, sizeof(e)));
	return -1;
}

static int port_listed(const struct cfg *c, const char *name)
{
	int k = K("switch.storm_control.ports");
	unsigned i;

	for (i = 0; i < cfg_list_n(c, k); i++)
		if (!strcmp(cfg_list_item(c, k, i), name))
			return 1;
	return 0;
}

static const struct {
	int port;
	const char *name;
} storm_ports[] = {
	{ RT_PORT_LAN, "lan" },
	{ RT_PORT_PON, "pon" },
};
#define NSTORMPORT 2

/* The storm plan: per type its rate (0 = off) and meter index, and the
 * distinct rates, one shared meter each, from METER_STORM_TOP down (the
 * meter map, apply.h). -1 if the switch has fewer meters than the map. */
struct storm_plan {
	uint32_t rate[NSTORM], mrate[NSTORM], nmeter;
	int midx[NSTORM], mode;
};

static int storm_plan(const struct cfg *c, uint32_t meters, struct storm_plan *s)
{
	int t, m;

	memset(s, 0, sizeof(*s));
	s->mode = !strcmp(cfg_str(c, K("switch.storm_control.unit")), "pps");
	for (t = 0; t < NSTORM; t++) {
		s->rate[t] = (uint32_t)cfg_int(c, K(storm_keys[t].key));
		s->midx[t] = -1;
		if (!s->rate[t])
			continue;
		for (m = 0; m < (int)s->nmeter && s->mrate[m] != s->rate[t]; m++)
			;
		if (m == (int)s->nmeter)
			s->mrate[s->nmeter++] = s->rate[t];
		s->midx[t] = METER_STORM_TOP - m;
	}
	return meters <= METER_OMCI || meters > 1024 ? -1 : 0;
}

/* As stock libmib RTK_Setup_Storm_Control, generalised to one shared
 * meter per distinct rate (storm_plan): meter mode, then rate (stock's
 * order, 0x2dabc then 0x2dad4, and pf_rg's: the switch's rate set scales
 * the rate by the meter's mode at that moment, rate >> 3 in bit mode, and
 * a mode set never rescales it), then per port the meter index and the
 * enable. Port 1 is left alone. Not the global
 * per-type enable (rtk_rate_stormControlEnable_set) stock also writes:
 * on the RTL9602C it does nothing (the SDK's dal sets nothing and its
 * get reports every type on; RG never calls it on this chip), so only
 * the ports' enables, their meter indexes and the meters count. */
int apply_storm(const struct cfg *c, const struct rtio_rw *rt, FILE *out)
{
	struct storm_plan s;
	uint32_t meters;
	uint8_t buf[RT_BUF_MAX];
	int t, m, p, rc;

	if ((rc = rt_meters(&rt->ro, &meters)))
		return rtfail(out, "reading the meter count", rc);
	if (storm_plan(c, meters, &s)) {
		fprintf(out, "  storm control needs %d shared meters, the switch reports %u\n",
			METER_OMCI + 1, meters);
		return -1;
	}
	for (m = 0; m < (int)s.nmeter; m++) {
		int idx = METER_STORM_TOP - m;

		rt_enc_meter_mode_set(buf, idx, s.mode);
		if ((rc = rt_do_set(rt, RT_METER_MODE_SET, buf)))
			return rtfail(out, "rtk_rate_shareMeterMode_set", rc);
		rt_enc_meter_set(buf, idx, s.mrate[m], 0);
		if ((rc = rt_do_set(rt, RT_METER_SET, buf)))
			return rtfail(out, "rtk_rate_shareMeter_set", rc);
	}
	for (p = 0; p < NSTORMPORT; p++) {
		int listed = port_listed(c, storm_ports[p].name);

		for (t = 0; t < NSTORM; t++) {
			int on = listed && s.rate[t];

			if (on) {
				rt_enc_storm_idx_set(buf, storm_ports[p].port, storm_keys[t].type,
						     s.midx[t]);
				if ((rc = rt_do_set(rt, RT_STORM_IDX_SET, buf)))
					return rtfail(out, "rtk_rate_stormControlMeterIdx_set", rc);
			}
			rt_enc_storm_port_set(buf, storm_ports[p].port, storm_keys[t].type, on);
			if ((rc = rt_do_set(rt, RT_STORM_PORT_SET, buf)))
				return rtfail(out, "rtk_rate_stormControlPortEnable_set", rc);
		}
	}
	fprintf(out, "  storm control set (%u meter%s)\n", s.nmeter, s.nmeter == 1 ? "" : "s");
	return 0;
}

#ifdef ODI_DP_STORM_CHECK
int storm_meters_back(const struct cfg *c, const struct rtio_rw *rt, const char *pfx, FILE *out)
{
	struct storm_plan s;
	uint8_t buf[RT_BUF_MAX];
	uint32_t meters, rate, ifg, m;
	int rc, n = 0;
	char e[48];

	if (rt_meters(&rt->ro, &meters) || storm_plan(c, meters, &s))
		return -1;
	for (m = 0; m < s.nmeter; m++) {
		int idx = METER_STORM_TOP - (int)m;

		/* in bit mode the switch holds a rate under 8 as 0 */
		if (!s.mode && s.mrate[m] < 8)
			continue;
		rt_enc_meter_get(buf, idx);
		if (rt_do_get(&rt->ro, RT_METER_GET, buf))
			return -1;
		rt_dec_meter(buf, &rate, &ifg);
		if (rate)
			continue;
		/* the mode first: apply_storm */
		rt_enc_meter_mode_set(buf, idx, s.mode);
		if (!(rc = rt_do_set(rt, RT_METER_MODE_SET, buf))) {
			rt_enc_meter_set(buf, idx, s.mrate[m], 0);
			rc = rt_do_set(rt, RT_METER_SET, buf);
		}
		if (rc) {
			fprintf(out, "%sstorm control: share meter %d not written: %s\n", pfx, idx,
				rt_strerr(rc, e, sizeof(e)));
			return -1;
		}
		n++;
	}
	return n;
}
#endif

/* What apply_storm wrote and the switch no longer holds: each port/type
 * enable, the meter index of each enabled one, and each meter's rate and
 * mode. A rate in kbps (bit mode) is held in steps of 8 kbps (the switch
 * keeps rate >> 3 and reads back the stored value * 8), so it is compared
 * as the switch holds it. OMCI changes
 * these: Calix's Dot1RateLimiter becomes RG storm control with its own
 * share meter, rate CIR (0 kbps on that OLT), on the LAN port. */
int storm_drift(const struct cfg *c, const struct rtio *ro)
{
	struct storm_plan s;
	uint32_t meters, rate, ifg;
	uint8_t buf[RT_BUF_MAX];
	int p, t, m, n = 0;

	if (rt_meters(ro, &meters) || storm_plan(c, meters, &s))
		return -1;
	for (p = 0; p < NSTORMPORT; p++) {
		int listed = port_listed(c, storm_ports[p].name);

		for (t = 0; t < NSTORM; t++) {
			int on = listed && s.rate[t];

			rt_enc_storm_port_get(buf, storm_ports[p].port, storm_keys[t].type);
			if (rt_do_get(ro, RT_STORM_PORT_GET, buf))
				return -1;
			n += (rt_dec_storm_port(buf) != 0) != on;
			if (!on)
				continue;
			rt_enc_storm_idx_get(buf, storm_ports[p].port, storm_keys[t].type);
			if (rt_do_get(ro, RT_STORM_IDX_GET, buf))
				return -1;
			n += rt_dec_storm_idx(buf) != (uint32_t)s.midx[t];
		}
	}
	for (m = 0; m < (int)s.nmeter; m++) {
		rt_enc_meter_get(buf, METER_STORM_TOP - m);
		if (rt_do_get(ro, RT_METER_GET, buf))
			return -1;
		rt_dec_meter(buf, &rate, &ifg);
		n += rate != (s.mode ? s.mrate[m] : s.mrate[m] & ~7u);
		rt_enc_meter_mode_get(buf, METER_STORM_TOP - m);
		if (rt_do_get(ro, RT_METER_MODE_GET, buf))
			return -1;
		n += rt_dec_meter_mode(buf) != (uint32_t)s.mode;
	}
	return n;
}

/* rtk_switch_maxPktLenByPort_set once per length profile: the 9602C
 * has two, one for the PON port and one every other port shares (LAN,
 * port 1 and the CPU port), so the set on the LAN port is the length of
 * all three (dal_rtl9602c_switch_maxPktLenByPort_set: stock librtk's
 * copy, 4528c, writes the port's profile and points the port at it;
 * _maxPktLen_swap, 45074, flips every port's choice at once, so the
 * split stays PON against the rest). The
 * design named maxPktLenLinkSpeed_set, but diag answers "Not support"
 * for the link-speed form on this chip and uses ByPort. */
int apply_maxframe(const struct cfg *c, const struct rtio_rw *rt, FILE *out)
{
	uint32_t len = (uint32_t)cfg_int(c, K("switch.max_frame"));
	uint8_t buf[RT_BUF_MAX];
	int rc;

	rt_enc_maxpkt_set(buf, RT_PORT_LAN, len);
	if ((rc = rt_do_set(rt, RT_MAXPKT_SET, buf)))
		return rtfail(out, "rtk_switch_maxPktLenByPort_set (lan: the non-PON profile)", rc);
	rt_enc_maxpkt_set(buf, RT_PORT_PON, len);
	if ((rc = rt_do_set(rt, RT_MAXPKT_SET, buf)))
		return rtfail(out, "rtk_switch_maxPktLenByPort_set (pon: the PON profile)", rc);
	fprintf(out, "  max frame %u: the PON profile and the one lan, port 1 and cpu share\n", len);
	return 0;
}

int port_forced(const struct cfg *c)
{
	return strcmp(cfg_str(c, K("host.speed")), "auto") ||
	       strcmp(cfg_str(c, K("host.duplex")), "auto") ||
	       strcmp(cfg_str(c, K("host.flow_control")), "auto");
}

/* P_HOSTFORCE: "<state> <the 11 ability words>\n" */
int port_snapshot(const struct rtio *ro, FILE *out)
{
	uint8_t buf[RT_BUF_MAX];
	struct rt_macab m;
	char t[160];
	uint32_t st;
	size_t n;
	int rc, k;

	if (access(odi_path(P_HOSTFORCE), F_OK) == 0)
		return 0;
	rt_enc_macforce_st_get(buf, RT_PORT_LAN);
	if ((rc = rt_do_get(ro, RT_MACFORCE_ST_GET, buf)))
		return rtfail(out, "rtk_port_macForceAbilityState_get", rc);
	st = rt_dec_macforce_st(buf);
	rt_enc_macforce_get(buf, RT_PORT_LAN);
	if ((rc = rt_do_get(ro, RT_MACFORCE_GET, buf)))
		return rtfail(out, "rtk_port_macForceAbility_get", rc);
	rt_dec_macforce(buf, &m);
	n = (size_t)snprintf(t, sizeof(t), "%u", st);
	for (k = 0; k < RT_MACAB_WORDS; k++)
		n += (size_t)snprintf(t + n, sizeof(t) - n, " %u", m.w[k]);
	n += (size_t)snprintf(t + n, sizeof(t) - n, "\n");
	if (ensure_dir(odi_path(P_RUNDIR)) || atomic_write(odi_path(P_HOSTFORCE), t, n) < 0) {
		fprintf(out, "  %s: %s\n", odi_path(P_HOSTFORCE), strerror(errno));
		return -1;
	}
	return 0;
}

/* The saved state, or -1 (no file, or not 12 numbers). */
static int port_saved(uint32_t *st, struct rt_macab *m)
{
	FILE *f = fopen(odi_path(P_HOSTFORCE), "r");
	uint32_t v[1 + RT_MACAB_WORDS];
	char line[160], *p, *end;
	unsigned long n;
	int k;

	if (!f)
		return -1;
	p = fgets(line, sizeof(line), f);
	fclose(f);
	if (!p)
		return -1;
	for (k = 0; k < 1 + RT_MACAB_WORDS; k++) {
		p += strspn(p, " ");
		if (*p < '0' || *p > '9')
			return -1;
		errno = 0;
		n = strtoul(p, &end, 10);
		if (errno || n > 0xffffffffUL)
			return -1;
		v[k] = (uint32_t)n;
		p = end;
	}
	if (strcmp(p, "\n") != 0)
		return -1;
	*st = v[0];
	for (k = 0; k < RT_MACAB_WORDS; k++)
		m->w[k] = v[1 + k];
	return 0;
}

/* Whether the host port is turned off (pon.link_drop). A failed read says no. */
static int port_off(const struct rtio *ro)
{
	uint8_t buf[RT_BUF_MAX];

	rt_enc_port_admin_get(buf, RT_PORT_LAN);
	return rt_do_get(ro, RT_PORT_ADMIN_GET, buf) == 0 && !rt_dec_port_admin(buf);
}

/* host.speed/duplex/flow_control (apply.h): all auto = the boot's state
 * back; otherwise read-modify-write of the forced ability (as the 2C3
 * diag's `port set mac-force` does), link up and no N-way, then force
 * on. */
int apply_port(const struct cfg *c, const struct rtio_rw *rt, FILE *out)
{
	static const uint32_t speeds[] = { RT_SPEED_1000, RT_SPEED_1000, RT_SPEED_100, RT_SPEED_10 };
	const char *fc = cfg_str(c, K("host.flow_control"));
	uint8_t buf[RT_BUF_MAX];
	struct rt_macab m;
	uint32_t st;
	int rc, sp;

	/* off is the MAC forced to no link (port_on): these writes would end it */
	if (port_off(&rt->ro)) {
		fprintf(out, "  host port off (pon.link_drop): set when it is turned on again\n");
		return 0;
	}
	if (!port_forced(c)) {
		if (port_saved(&st, &m)) {
			fprintf(out, "  host port auto: no saved boot state (%s), left as it is\n",
				odi_path(P_HOSTFORCE));
			return 0;
		}
		rt_enc_macforce_set(buf, RT_PORT_LAN, &m);
		if ((rc = rt_do_set(rt, RT_MACFORCE_SET, buf)))
			return rtfail(out, "rtk_port_macForceAbility_set", rc);
		rt_enc_macforce_st_set(buf, RT_PORT_LAN, st != 0);
		if ((rc = rt_do_set(rt, RT_MACFORCE_ST_SET, buf)))
			return rtfail(out, "rtk_port_macForceAbilityState_set", rc);
		fprintf(out, "  host port auto: as the host SerDes mode sets it (%s)\n",
			st ? "forced" : "not forced");
		return 0;
	}
	rt_enc_macforce_get(buf, RT_PORT_LAN);
	if ((rc = rt_do_get(&rt->ro, RT_MACFORCE_GET, buf)))
		return rtfail(out, "rtk_port_macForceAbility_get", rc);
	rt_dec_macforce(buf, &m);
	sp = enum_index(en_host_speed, cfg_str(c, K("host.speed")));
	/* a 2.5G host SerDes mode has no other speed */
	if (m.w[RT_MA_SPEED] != RT_SPEED_2500)
		m.w[RT_MA_SPEED] = speeds[sp < 0 ? 0 : sp];
	m.w[RT_MA_DUPLEX] = strcmp(cfg_str(c, K("host.duplex")), "half") != 0;
	if (strcmp(fc, "auto"))
		m.w[RT_MA_TXFC] = m.w[RT_MA_RXFC] = !strcmp(fc, "on");
	m.w[RT_MA_LINK] = 1;
	m.w[RT_MA_NWAY] = 0;
	rt_enc_macforce_set(buf, RT_PORT_LAN, &m);
	if ((rc = rt_do_set(rt, RT_MACFORCE_SET, buf)))
		return rtfail(out, "rtk_port_macForceAbility_set", rc);
	rt_enc_macforce_st_set(buf, RT_PORT_LAN, 1);
	if ((rc = rt_do_set(rt, RT_MACFORCE_ST_SET, buf)))
		return rtfail(out, "rtk_port_macForceAbilityState_set", rc);
	fprintf(out, "  host port forced: %s Mb/s %s duplex, pause %s\n",
		m.w[RT_MA_SPEED] == RT_SPEED_2500 ? "2500"
		: sp <= 1                         ? "1000"
						  : en_host_speed[sp],
		m.w[RT_MA_DUPLEX] ? "full" : "half", m.w[RT_MA_TXFC] ? "on" : "off");
	return 0;
}

/* The kernel's enable (2IY3 80173864) undoes its disable only for a MAC that
 * was not forced. Off clears the forced link (register 0x180 bit 4) and
 * forces it (0x1b4 bit 4); on stops forcing the link and leaves the rest,
 * so 0x1b4 = 0xfff of LAN_SDS_MODE 4 to 7 or a host.* key becomes 0xfef,
 * and 0x180 keeps no link. rtk_port_macForceAbilityState_get still says
 * forced. The mode itself is not written again: that resets the SerDes. */
int port_on(const struct cfg *c, const struct rtio_rw *rt, FILE *out)
{
	uint8_t buf[RT_BUF_MAX];
	int rc;

	rt_enc_port_admin_set(buf, RT_PORT_LAN, 1);
	if ((rc = rt_do_set(rt, RT_PORT_ADMIN_SET, buf)))
		return rtfail(out, "rtk_port_adminEnable_set", rc);
	return apply_port(c, rt, out);
}

/* management.extra_addresses: untagged aliases br0:0..3, like stock's
 * second LAN address (LAN_IP_ADDR2). The old ones go first, then every
 * new one is set again: mgmt_set may have cleared br0's addresses. */
static int apply_extra_addrs(const struct cfg *from, const struct cfg *to, const struct hw *hw,
			     FILE *out)
{
	int k = K("management.extra_addresses");
	char ifn[16], err[160];
	unsigned long a;
	unsigned i;
	int p;

	for (i = 0; i < cfg_list_n(from, k); i++) {
		snprintf(ifn, sizeof(ifn), "br0:%u", i);
		if (hw->addr_alias(hw->ctx, ifn, 0, 0, err, sizeof(err))) {
			fprintf(out, "  management: %s\n", err);
			return -1;
		}
	}
	for (i = 0; i < cfg_list_n(to, k); i++) {
		snprintf(ifn, sizeof(ifn), "br0:%u", i);
		if (parse_cidr(cfg_list_item(to, k, i), &a, &p)) {
			fprintf(out, "  management.extra_addresses is invalid\n");
			return -1;
		}
		if (hw->addr_alias(hw->ctx, ifn, a, p, err, sizeof(err))) {
			fprintf(out, "  management: %s\n", err);
			return -1;
		}
		fprintf(out, "  extra address %s on %s\n", cfg_list_item(to, k, i), ifn);
	}
	return 0;
}

int apply_mgmt(const struct cfg *from, const struct cfg *to, int vlan, const struct hw *hw, FILE *out)
{
	struct mgmt m;
	char err[160];

	memset(&m, 0, sizeof(m));
	m.ifname = "br0";
	m.vlan = vlan;
	if (parse_cidr(cfg_str(to, K("management.address")), &m.addr, &m.prefix)) {
		fprintf(out, "  management.address is invalid\n");
		return -1;
	}
	if (*cfg_str(to, K("management.gateway")))
		parse_ipv4(cfg_str(to, K("management.gateway")), &m.gateway);
	if (hw->mgmt_set(hw->ctx, &m, err, sizeof(err))) {
		fprintf(out, "  management: %s\n", err);
		return -1;
	}
	fprintf(out, "  management %s on br0%s%.0d\n", cfg_str(to, K("management.address")),
		m.vlan ? "." : "", m.vlan);
	return apply_extra_addrs(from, to, hw, out) ? -1 : 0;
}

/* The image's keys to fd, line by line; *n counts those neither blank nor a
 * comment. A line the read failed in is not written: half a key is none.
 * 0, or no such file; else the errno of the failed read (*wr 0) or write
 * (*wr 1). */
static int copy_baked_keys(int fd, unsigned *n, int *wr)
{
	FILE *f = fopen(odi_path(P_BAKED_KEYS), "r");
	char *line = NULL;
	size_t cap = 0;
	ssize_t len;
	int e = 0;

	*n = 0;
	*wr = 0;
	if (!f)
		return errno == ENOENT ? 0 : errno;
	for (;;) {
		errno = 0;
		len = getline(&line, &cap, f);
		if (ferror(f) || (len < 0 && !feof(f))) {
			e = errno ? errno : EIO;
			break;
		}
		if (len < 0)
			break;
		if (write_all(fd, line, (size_t)len) ||
		    (line[len - 1] != '\n' && write_all(fd, "\n", 1))) {
			e = errno;
			*wr = 1;
			break;
		}
		*n += line[0] != '\n' && line[0] != '#';
	}
	free(line);
	fclose(f);
	return e;
}

int apply_sshkeys(const struct cfg *c, FILE *out)
{
	const char *path = odi_path(P_AUTHKEYS);
	int k = K("ssh.authorized_keys"), fd, rd, wr;
	unsigned i, keys, baked;
	char tmp[160];

	if (ensure_dir(odi_path(P_RUNDIR)) || (fd = atomic_open(path, tmp, sizeof(tmp))) < 0) {
		fprintf(out, "  %s: %s\n", path, strerror(errno));
		return -1;
	}
	rd = copy_baked_keys(fd, &baked, &wr);
	if (wr) {
		errno = rd;
	} else if (rd) {
		/* Keep the keys in use. At boot there are none yet: then
		 * those read so far and the config's are better than no login. */
		int kept = access(path, F_OK) == 0;

		fprintf(out, "  CRIT: %s: %s; %s\n", odi_path(P_BAKED_KEYS), strerror(rd),
			kept ? "the authorized keys stay as they were"
			     : "keys of the image are missing");
		if (kept) {
			atomic_abort(fd, tmp);
			return -1;
		}
	}
	for (i = 0; !wr && i < cfg_list_n(c, k); i++) {
		const char *s = cfg_list_item(c, k, i);

		wr = write_all(fd, s, strlen(s)) || write_all(fd, "\n", 1);
	}
	if (wr)
		atomic_abort(fd, tmp);
	if (wr || atomic_commit(fd, tmp, path)) {
		fprintf(out, "  %s: %s\n", path, strerror(errno));
		return -1;
	}
	keys = baked + cfg_list_n(c, k);
	fprintf(out, "  %u authorized key%s written (%u baked, %u from ssh.authorized_keys)\n",
		keys, keys == 1 ? "" : "s", baked, cfg_list_n(c, k));
	return rd ? -1 : 0;
}

int apply_hostname(const struct cfg *c, const struct hw *hw, FILE *out)
{
	const char *n = cfg_str(c, K("system.hostname"));
	int rc = hw->write_proc(hw->ctx, ODI_HOSTNAME_PROC, n);

	if (rc) {
		fprintf(out, "  host name %s: %s\n", n, strerror(-rc));
		return -1;
	}
	fprintf(out, "  host name %s\n", n);
	return 0;
}

/* A copy someone marked "# DEBUG_MODE=<non-zero>" is kept, as stock
 * runomci.sh does. */
static int debug_copy(int which)
{
	char line[128];
	const char *p;
	FILE *f = fopen(odi_path(which), "r");
	int keep = 0;

	if (!f)
		return 0;
	while (!keep && fgets(line, sizeof(line), f))
		if ((p = strstr(line, "DEBUG_MODE=")))
			keep = p[11] && p[11] != '0' && p[11] != '\n';
	fclose(f);
	return keep;
}

/* write 0: only check that the rendered file fits */
static int put_file(int which, const char *data, size_t n, int write, FILE *out)
{
	if (write && debug_copy(which)) {
		fprintf(out, "  %s has DEBUG_MODE set: kept\n", odi_path(which));
		return 0;
	}
	if (n == (size_t)-1) {
		fprintf(out, "  %s: too large\n", odi_path(which));
		return -1;
	}
	if (write && atomic_write(odi_path(which), data, n) < 0) {
		fprintf(out, "  %s: %s\n", odi_path(which), strerror(errno));
		return -1;
	}
	return 0;
}

static int omci_files(const struct cfg *c, const struct hw *hw, int write, FILE *out)
{
	/* the image's file (8 KB on stock) plus up to 32 lines of 160 */
	static char buf[12288 + 32 * 168];
	enum { IMG_MAX = 12288 };
	int bad = put_file(P_OMCI_OPT, buf, omci_render_opt(c, buf, sizeof(buf)), write, out) != 0;
	long n = hw->read_file(hw->ctx, ODI_OMCI_MIB_IMAGE, buf, IMG_MAX);

	if (n < 0 || n == IMG_MAX) {
		fprintf(out, "  %s: %s\n", ODI_OMCI_MIB_IMAGE,
			n < 0 ? strerror((int)-n) : "too large");
		return -1;
	}
	bad += put_file(P_OMCI_MIB, buf, omci_render_mib(c, buf, (size_t)n, sizeof(buf)), write,
			out) != 0;
	return bad ? -1 : 0;
}

int apply_omci_files(const struct cfg *c, const struct hw *hw, FILE *out)
{
	return omci_files(c, hw, 1, out);
}

int apply_omci(const struct cfg *c, const struct hw *hw, FILE *out)
{
	struct omci_argv a;
	char err[160];
	int bad;

	if (apply_omci_files(c, hw, out))
		return -1;
	if (omci_build_argv(c, &a, err, sizeof(err))) {
		fprintf(out, "  omci_app: %s\n", err);
		return -1;
	}
	/* a failure is said; omci_app still restarts */
	bad = board_omci_patches(c, hw, "  ", out);
	if (hw->omci_restart(hw->ctx, a.argv, err, sizeof(err))) {
		fprintf(out, "  omci_app restart failed: %s\n", err);
		return -1;
	}
	fprintf(out, "  omci_app restarted\n");
	return bad ? -1 : 0;
}

int apply_omci_next_boot(const struct cfg *c, const struct hw *hw, FILE *out)
{
	struct omci_argv a;
	char err[160];

	if (omci_files(c, hw, 0, out))
		return -1;
	if (omci_build_argv(c, &a, err, sizeof(err))) {
		fprintf(out, "  omci_app: %s\n", err);
		return -1;
	}
	fprintf(out, "  omci_app: takes effect at the next boot\n");
	return 0;
}

int apply_run(const struct plan *p, const struct cfg *from, const struct cfg *to,
	      const struct hw *hw, FILE *out)
{
	long long vlan = 0;
	int bad = 0;

#define HAS(b) (p->backends & (1u << (b)))
	if (HAS(BK_STORM))
		bad += apply_storm(to, &hw->rt, out) != 0;
	if (HAS(BK_MAXFRAME))
		bad += apply_maxframe(to, &hw->rt, out) != 0;
	if (HAS(BK_L2)) {
#ifdef ODI_DEBUG
		/* skip-rg: no RG, so no RG learning limit (dp_rg.c) */
		if (dp_dbg_off())
			fprintf(out, "  debug: skip-rg: the learning limit left alone\n");
		else
#endif
			bad += dp_learn_apply(from, to, &hw->rt, out) != 0;
	}
	if (HAS(BK_PORT))
		bad += apply_port(to, &hw->rt, out) != 0;
	if (HAS(BK_SSHKEYS))
		bad += apply_sshkeys(to, out) != 0;
	if (HAS(BK_HOSTNAME))
		bad += apply_hostname(to, hw, out) != 0;
	if (HAS(BK_MGMT) && running_int(from, K("management.vlan"), &vlan)) {
		bad++;
	} else if (HAS(BK_MGMT)) {
		/* the board's part, then br0, as odi init orders them;
		 * not for management.gateway alone. br0's MAC (identity.mac)
		 * changes only at a boot, so the management trap stays. */
		if (!cfg_key_equal(from, to, K("management.address")) ||
		    !cfg_key_equal(from, to, K("management.extra_addresses")))
			bad += dp_mgmt_change(hw, to, (int)vlan, "  ", out) != 0;
		bad += apply_mgmt(from, to, (int)vlan, hw, out) != 0;
	}
	/* a check only: stock never restarts omci_app and reads its
	 * settings at boot; odi init writes the files then */
	if (HAS(BK_OMCI))
		bad += apply_omci_next_boot(to, hw, out) != 0;
	if (HAS(BK_DAEMON))
		fprintf(out, "  odi daemon picks up the change on its next pass\n");
	if (HAS(BK_BOOT))
		fprintf(out, "  takes effect at the next boot\n");
#undef HAS
	return bad;
}
