/* The datapath (datapath.h) with pf_rtk.ko, OMCI on the bare switch: no RG.
 * Addresses are the DFP-34X-2C3's stock kernel's and pf_rtk.ko's. */
#include <string.h>

#include "apply.h"
#include "boot.h"
#include "datapath.h"
#include "dp_rtk.h"
#include "dp_rtk_calls.h"
#include "events.h"
#include "pin.h"
#include "util.h"

#ifndef ODI_MODDIR
#define ODI_MODDIR "/lib/modules"
#endif

/* Before the modules only storm control, which stock does not set at boot:
 * pf_rtk.ko's init writes no share meter but 15 and no storm control. */
int dp_engine_start(const struct hw *h, const struct cfg *c, const unsigned char *macp, FILE *o)
{
	(void)macp;
	init_step_start(o, "forwarding engine");
	return apply_storm(c, &h->rt, o) != 0;
}

/* Stock's insdrv.sh: omcidrv.ko, then pf_rtk.ko, whose init sets the switch
 * up (pf_rtl96xx_InitPlatform). There is no patched pf_rtk.ko, so safe mode
 * loads the same. */
int dp_modules_start(const struct hw *h, int safe, FILE *o)
{
	int r, fails = 0;

	(void)safe;
	init_step_start(o, "OMCI driver");
	if ((r = h->insmod(h->ctx, ODI_MODDIR "/omcidrv.ko")))
		fails += init_bad(o, "insmod omcidrv.ko", r);
	if ((r = h->insmod(h->ctx, ODI_MODDIR "/pf_rtk.ko")))
		fails += init_bad(o, "insmod pf_rtk.ko", r);
	else
		init_omci_ctr(h, o);
	return fails;
}

/* ---- management ----
 *
 * pf_rtk makes br0 a static L2 entry for its MAC (omci_device_event) and, at
 * each address br0 is given, ingress ACL 3, ARP for that address, and 4, br0's
 * MAC with priority 2 (omci_ipv4_event), through rtk_switch_system_init. How
 * much of that there is differs by chip (dp_rtk_calls.c): on one without a
 * port 1 there is no 4, 3 compares the wrong bytes, and ARP reaches the CPU
 * because the CPU port is left in broadcast's flood mask; on the others it is
 * taken out and only ACL 3 brings ARP. So odi adds its own rules, which need
 * none of it, for:
 * - ACL 3 holds only the address br0 was given last, also after that one is
 *   removed;
 * - ACL 4 traps nothing, so br0's frames reach the CPU by the L2 table: the
 *   OLT's MAC filters drop them there (from a MAC they do not list:
 *   omci_mac_filter_hw_proc's rtk_l2_newMacOp_set) or by an ACL;
 * - with management.vlan they are tagged, and pf_rtk looks at no device but
 *   br0 and pon0.
 *
 * The switch has 96 entries. The kernel writes 1 and 3..8; pf_rtk takes free
 * ones from 95 down to 9 and deletes only those it recorded, also on a MIB
 * reset. The MAC's rule goes to 2, below all of those, and the ARP rules
 * from 9 up, away from the end pf_rtk starts at. That the lowest entry wins
 * is not proven. Writers odi leaves out: entry 0 is a proc debug handler's
 * (80103900), 2 the kernel's own under a flag pf_rtk never passes (8010c418),
 * and with 9..95 full omci_copyArpToCpu and omci_SetIgmpMldInternalPri look
 * on for a free one down to 0. */
#define SLOT_MAC 2
#define SLOT_ARP 9
#define ACL_ENTRIES 96

/* What odi added, in P_RGLAN for the processes after odi init: at most the
 * MAC's rule and ARP for management.address and 4 extra addresses, and as
 * many old ones that could not be deleted. */
struct slot {
	uint32_t index; /* ACL_ENTRIES: refused, in none */
	struct rtk_rule rule;
};
#define NSLOT 12
struct slots {
	unsigned n;
	struct slot s[NSLOT];
};

static void slots_load(struct slots *s)
{
	FILE *f = fopen(odi_path(P_RGLAN), "r");

	memset(s, 0, sizeof(*s));
	if (!f)
		return;
	if (fread(s, sizeof(*s), 1, f) != 1 || s->n > NSLOT)
		memset(s, 0, sizeof(*s));
	fclose(f);
}

static int slots_save(const struct slots *s, const char *pfx, FILE *o)
{
	if (atomic_write(odi_path(P_RGLAN), (const char *)s, sizeof(*s)) >= 0)
		return 0;
	fprintf(o, "%s%s not written; failed\n", pfx, odi_path(P_RGLAN));
	return 1;
}

static const char *rule_str(const struct rtk_rule *r, char *b, size_t cap)
{
	const unsigned char *m = r->mac;
	char vid[24] = "";

	if (r->kind == RTK_RULE_MAC) {
		snprintf(b, cap, "%02x:%02x:%02x:%02x:%02x:%02x", m[0], m[1], m[2], m[3], m[4], m[5]);
		return b;
	}
	if (r->kind == RTK_RULE_VLAN)
		snprintf(vid, sizeof(vid), " on VLAN %u", r->vid);
	snprintf(b, cap, "ARP for %u.%u.%u.%u%s", r->ip >> 24, r->ip >> 16 & 255, r->ip >> 8 & 255,
		 r->ip & 255, vid);
	return b;
}

/* Whether the entry is the rule's kind: 1, 0 (*valid: another rule is
 * there), or -1 not read. */
static int slot_look(const struct rtio *io, const struct slot *s, int *valid)
{
	uint8_t buf[RT_BUF_MAX];
	struct rt_acl_entry a;

	*valid = 0;
	if (s->index >= ACL_ENTRIES)
		return 0;
	rt_enc_acl_get(buf, s->index);
	if (rt_do_get(io, RT_ACL_ENTRY_GET, buf))
		return -1;
	rt_dec_acl(buf, &a);
	*valid = a.valid != 0;
	return rtk_rule_is(&a, s->rule.kind);
}

/* The rule into the switch: at its slot, or if another rule is there in the
 * next free one from SLOT_ARP up. 0, or 1 when it was refused. */
static int slot_put(const struct hw *h, struct slot *s, const char *pfx, FILE *o)
{
	char what[64], why[128], e[48];
	int valid = 0, rc;

	if (s->index >= ACL_ENTRIES)
		s->index = s->rule.kind == RTK_RULE_MAC ? SLOT_MAC : SLOT_ARP;
	while (slot_look(&h->rt.ro, s, &valid) < 0 || valid)
		if ((s->index = s->index < SLOT_ARP ? SLOT_ARP : s->index + 1) >= ACL_ENTRIES)
			break;
	rule_str(&s->rule, what, sizeof(what));
	if (s->index >= ACL_ENTRIES) {
		fprintf(o, "%s%s to the CPU: no free switch ACL entry; failed\n", pfx, what);
	} else if (rtk_rule_ready(&h->rt, s->rule.kind, why, sizeof(why)) < 0) {
		fprintf(o, "%s%s to the CPU: %s; failed\n", pfx, what, why);
	} else if ((rc = rtk_rule_add(&h->rt, s->index, &s->rule))) {
		fprintf(o, "%srtk_acl_igrRuleEntry_add %u (%s) failed: %s\n", pfx, s->index, what,
			rt_strerr(rc, e, sizeof(e)));
	} else {
		fprintf(o, "%sswitch ACL %u: LAN port, %s, to the CPU\n", pfx, s->index, what);
		return 0;
	}
	/* not the entry it was to have: the next rule may get that, and only
	 * the kind of a rule can be read back (slot_look) */
	s->index = ACL_ENTRIES;
	return 1;
}

/* The LAN port's frames go through the ACL: the kernel turns it on for every
 * port, but when the OLT takes back a MAC filter pf_rtk turns it off on the
 * filter's ports (omci_mac_filter_hw_proc+0x43c, +0x528), and br0's own rules
 * are lost with odi's. 0 it was on, 1 on again, -1 failed. */
static int lan_acl_on(const struct hw *h, const char *pfx, FILE *o)
{
	uint8_t buf[RT_BUF_MAX];
	char e[48];
	int rc;

	rt_enc_acl_state_get(buf, RT_PORT_LAN);
	if (!(rc = rt_do_get(&h->rt.ro, RT_ACL_STATE_GET, buf))) {
		if (rt_dec_acl_state(buf))
			return 0;
		rtk_enc_acl_state_set(buf, RT_PORT_LAN, 1);
		if (!(rc = rtk_do_set(&h->rt, RTK_ACL_STATE_SET, buf))) {
			fprintf(
			    o,
			    "%sthe LAN port's switch ACL was off, and the management trap with it: "
			    "on again\n",
			    pfx);
			return 1;
		}
	}
	fprintf(o, "%sthe LAN port's switch ACL not checked: %s; failed\n", pfx,
		rt_strerr(rc, e, sizeof(e)));
	return -1;
}

/* The OLT's lock of the UNI (the PPTP's Administrative State) forces the LAN
 * port's link down (mib_EthUni.so, pf_rtl96xx_SetPortState), and the stick
 * with it; pf_rg ignores it. Turning the port on, the OLT's unlock included,
 * takes the link out of the MAC's force, which a host may need: 4 and up of
 * LAN_SDS_MODE force it (80181038, 80181104). After an unlock alone only the
 * register shows that. */
int dp_port_check(const struct hw *h, FILE *o)
{
	struct hw_ro ro = hw_readonly(h);
	uint8_t buf[RT_BUF_MAX];
	uint32_t en, force;
	char e[48];
	int rc;

	if (ev_stat.link_dropped)
		return 0;
	if (!(rc = ev_port_admin_get(&ro, &en))) {
		if (!en)
			return DP_PORT_OFF;
		rt_enc_reg_get(buf, RTK_LAN_FORCE_REG);
		rc = rt_do_get(&h->rt.ro, RT_REG_GET, buf);
	}
	if (rc) {
		fprintf(o, "odi daemon: the LAN port's state not checked: %s; failed\n",
			rt_strerr(rc, e, sizeof(e)));
		return -1;
	}
	force = rt_dec_reg(buf);
	return force && !(force & RTK_LAN_FORCE_LINK) ? DP_PORT_NOLINK : 0;
}

static struct rtk_rule *slot_new(struct slots *s, uint32_t index, enum rtk_rule_kind kind)
{
	struct slot *n = &s->s[s->n++];

	n->index = index;
	n->rule.kind = kind;
	return &n->rule;
}

/* An address's ARP rule. */
static int want_arp(struct slots *s, uint32_t index, const char *cidr, int vlan, const char *pfx,
		    FILE *o)
{
	struct rtk_rule *r;
	unsigned long a;
	int p;

	if (parse_cidr(cidr, &a, &p)) {
		fprintf(o, "%sARP rule for %s: not an address; failed\n", pfx, cidr);
		return 1;
	}
	r = slot_new(s, index, vlan ? RTK_RULE_VLAN : RTK_RULE_ARP);
	r->ip = (uint32_t)a;
	r->vid = (uint32_t)vlan;
	return 0;
}

/* c's rules in place of those odi added before. One that is refused is
 * recorded too: dp_mgmt_check adds it. Returns what else failed. */
static int rules_set(const struct hw *h, const struct cfg *c, int vlan, const unsigned char *macp,
		     const char *pfx, FILE *o, unsigned *refused)
{
	struct slots old, now;
	unsigned char mac[6];
	int k = K("management.extra_addresses"), fails = 0, valid, rc;
	unsigned x, kept;
	char e[48];

	memset(&now, 0, sizeof(now));
	slots_load(&old);
	for (x = 0; x < old.n; x++) {
		if (!slot_look(&h->rt.ro, &old.s[x], &valid))
			continue;
		if (!(rc = rtk_rule_del(&h->rt, old.s[x].index)))
			continue;
		fprintf(o, "%srtk_acl_igrRuleEntry_del %u failed: %s\n", pfx, old.s[x].index,
			rt_strerr(rc, e, sizeof(e)));
		fails++;
		if (now.n < NSLOT / 2)
			now.s[now.n++] = old.s[x];
	}
	kept = now.n;
	if (macp) {
		memcpy(mac, macp, 6);
		rc = 0;
	} else {
		rc = pin_br0_mac(h->read_file, h->ctx, mac);
	}
	if (rc) {
		fprintf(o, "%sbr0's MAC unknown: its rule not added; failed\n", pfx);
		fails++;
	} else {
		memcpy(slot_new(&now, SLOT_MAC, RTK_RULE_MAC)->mac, mac, 6);
	}
	fails += want_arp(&now, SLOT_ARP, cfg_str(c, K("management.address")), vlan, pfx, o);
	for (x = 0; x < cfg_list_n(c, k); x++)
		fails += want_arp(&now, SLOT_ARP + 1 + x, cfg_list_item(c, k, x), 0, pfx, o);
	*refused = 0;
	for (x = kept; x < now.n; x++)
		*refused += (unsigned)slot_put(h, &now.s[x], pfx, o);
	if (*refused)
		fprintf(o,
			"%sNOT in the switch: %u of %u rules that take management frames to the "
			"CPU: without them the OLT's MAC filters can cut the stick's address off; "
			"odi daemon tries again every 10 s\n",
			pfx, *refused, now.n - kept);
	fails += slots_save(&now, pfx, o);
	fails += lan_acl_on(h, pfx, o) < 0;
	return fails;
}

/* A refused rule is no failure: the kernel's own rules, br0's L2 entry or the
 * flood may do for management, and whether they do is the trial guard's to see.
 * A failure would make it go back at once. */
int dp_mgmt_start(const struct hw *h, const struct cfg *c, int vlan, const unsigned char *macp,
		  FILE *o)
{
	unsigned refused;

#ifdef ODI_DEBUG
	rtk_dbg_switch(h, "before odi's rules", o);
#endif
	return rules_set(h, c, vlan, macp, "odi init:   ", o, &refused);
}

int dp_mgmt_change(const struct hw *h, const struct cfg *c, int vlan, const char *pfx, FILE *o)
{
	unsigned refused;
	int fails = rules_set(h, c, vlan, NULL, pfx, o, &refused);

	return fails + (int)refused;
}

int dp_mgmt_check(const struct hw *h, FILE *o)
{
	static const char pfx[] = "odi daemon: ";
	int r = lan_acl_on(h, pfx, o), added = 0, bad = r < 0, refused = 0, valid;
	int moved = 0;
	struct slots s;
	char what[64], why[128];
	unsigned x;

	slots_load(&s);
	for (x = 0; x < s.n; x++) {
		int there = slot_look(&h->rt.ro, &s.s[x], &valid);
		uint32_t was = s.s[x].index;

		if (there > 0) {
			int k = rtk_rule_ready(&h->rt, s.s[x].rule.kind, why, sizeof(why));

			rule_str(&s.s[x].rule, what, sizeof(what));
			if (k < 0)
				fprintf(o, "%sthe management trap may match nothing (%s): %s; failed\n",
					pfx, what, why);
			else if (k)
				fprintf(o, "%sthe management trap matched nothing (%s): %s; set again\n",
					pfx, what, why);
			bad |= k < 0;
			r |= k > 0;
			continue;
		}
		if (!there)
			fprintf(o, "%sthe management trap is %s the switch's ACL (%s); adding it again\n",
				pfx, was < ACL_ENTRIES ? "gone from" : "not in",
				rule_str(&s.s[x].rule, what, sizeof(what)));
		if (there < 0)
			bad = 1;
		else if (slot_put(h, &s.s[x], pfx, o))
			refused = 1;
		else
			added = 1;
		moved |= s.s[x].index != was;
	}
	if (moved)
		bad |= slots_save(&s, pfx, o);
	return bad ? -1 : refused ? DP_MGMT_REFUSED : r > 0 || added;
}

void rtk_traps(const struct hw_ro *h, FILE *out)
{
	struct slots s;
	char what[64], why[128];
	unsigned x;
	int valid;

	slots_load(&s);
	for (x = 0; x < s.n; x++) {
		int there = slot_look(&h->rt, &s.s[x], &valid);
		int blind = there > 0 && rtk_rule_reads(&h->rt, s.s[x].rule.kind, why, sizeof(why));

		rule_str(&s.s[x].rule, what, sizeof(what));
		if (s.s[x].index >= ACL_ENTRIES) {
			fprintf(out, "trap acl - %s: refused\n", what);
			continue;
		}
		fprintf(out, "trap acl %u %s: %s%s%s\n", s.s[x].index, what,
			there > 0   ? "there"
			: there < 0 ? "?"
			: valid     ? "another rule"
				    : "gone",
			blind ? ", but " : "", blind ? why : "");
	}
}

#ifdef ODI_DEBUG
int dp_mgmt_present(const struct hw *h)
{
	struct slots s;
	char why[128];
	unsigned x;
	int valid;

	slots_load(&s);
	for (x = 0; x < s.n; x++)
		if (slot_look(&h->rt.ro, &s.s[x], &valid) != 1 ||
		    rtk_rule_reads(&h->rt.ro, s.s[x].rule.kind, why, sizeof(why)))
			return 0;
	return s.n ? 1 : -1;
}
#endif

/* ---- the switch ---- */

/* The CPU port out of the ports unknown multicast floods to, as stock's igmpd
 * takes it (44aa5c; read from a stick): on a chip without a port 1 the kernel
 * leaves it in, and every stream the OLT sends then costs CPU time on br0,
 * which reads no multicast. Broadcast's and unicast's masks stay: ARP and
 * br0's MAC may need them. */
static int mcast_off_cpu(const struct hw *h, FILE *o)
{
	uint8_t buf[RT_BUF_MAX];
	uint32_t ports;
	char e[48];
	int rc;

	if ((rc = rtk_l2_flood_get(&h->rt.ro, RTK_LMISS_L2MC, &ports))) {
		fprintf(o, "odi init:   rtk_l2_lookupMissFloodPortMask_get failed: %s\n",
			rt_strerr(rc, e, sizeof(e)));
		return 1;
	}
	if (!(ports & 1u << RT_PORT_CPU))
		return 0;
	rtk_enc_l2_flood_set(buf, RTK_LMISS_L2MC, ports & ~(1u << RT_PORT_CPU));
	if (!(rc = rtk_do_set(&h->rt, RTK_L2_FLOOD_SET, buf)))
		return 0;
	fprintf(o, "odi init:   rtk_l2_lookupMissFloodPortMask_set failed: %s\n",
		rt_strerr(rc, e, sizeof(e)));
	return 1;
}

/* Stock startup's branch for IGMP snooping off (4032d0..403338): multicast
 * the switch does not know, IPv4 and layer 2, floods from the PON port, and
 * IGMP and MLD go on their way. With snooping on stock drops it and leaves
 * the groups to igmpd, which odi does not run. The kernel has a type of its
 * own for IPv6 (80123414), which stock's startup does not write: odi does,
 * so that IPv6 multicast passes whatever the switch powers up with. */
int dp_flood_start(const struct hw *h, FILE *o)
{
	static const struct {
		int type;
		const char *name;
	} miss[] = { { RT_LMISS_IPMC, "ip-mcast" },
		     { RTK_LMISS_L2MC, "multicast" },
		     { RTK_LMISS_IP6MC, "ip6-mcast" } };
	static const enum rtk_call traps[] = { RTK_IGMP_TRAP_SET, RTK_MLD_TRAP_SET };
	uint8_t buf[RT_BUF_MAX];
	char e[48];
	int rc, fails = 0;
	unsigned k;

	for (k = 0; k < sizeof(miss) / sizeof(miss[0]); k++) {
		rt_enc_l2_lmiss_set(buf, RT_PORT_PON, miss[k].type, RT_ACTION_FORWARD);
		if ((rc = rt_do_set(&h->rt, RT_L2_LMISS_SET, buf))) {
			fprintf(o, "odi init:   rtk_l2_portLookupMissAction_set %s failed: %s\n",
				miss[k].name, rt_strerr(rc, e, sizeof(e)));
			fails++;
		}
	}
	for (k = 0; k < 2; k++) {
		rtk_enc_mc_trap_set(buf, traps[k], 0);
		if ((rc = rtk_do_set(&h->rt, traps[k], buf))) {
			fprintf(o, "odi init:   %s failed: %s\n", rtk_calls[traps[k]].name,
				rt_strerr(rc, e, sizeof(e)));
			fails++;
		}
	}
	fails += mcast_off_cpu(h, o);
#ifdef ODI_DEBUG
	rtk_dbg_switch(h, "after odi's writes", o);
#endif
	return fails != 0;
}

/* The OLT's MIB reset, at each registration, sets the rate of every share
 * meter but 15 to 0 (pf_rtl96xx_ResetMib+0xdc4), and a storm meter of 0
 * drops all it meters. The ports' enables and meters stay as the OLT has
 * them: those are switch.enforce_storm_control's. */
int dp_storm_check(const struct hw *h, const struct cfg *c, FILE *o)
{
	int n = storm_meters_back(c, &h->rt, "odi daemon: ", o);

	if (n > 0)
		fprintf(o,
			"odi daemon: storm control: %d share meter%s read 0 (the OLT's MIB reset "
			"clears them); written again\n",
			n, n == 1 ? "" : "s");
	return n < 0 ? -1 : n > 0;
}

/* The count the switch gets for switch.learning_limit: at most what it can
 * learn, which is also what no limit is. */
static int learn_count(const struct rtio *ro, long long lim, uint32_t *count, uint32_t *max)
{
	uint8_t buf[RT_BUF_MAX];
	int rc;

	rt_enc(buf, RT_DEVINFO);
	if ((rc = rt_do_get(ro, RT_DEVINFO, buf)))
		return rc;
	*max = rt_dec_devinfo_learn_max(buf);
	*count = !lim || lim > *max ? *max : (uint32_t)lim;
	return 0;
}

/* pf_rtk.ko keeps the switch's VLAN function off, so no membership is asked of
 * a frame, and clears the VLAN table and writes it anew at each change of the
 * OLT's rules (omci_MaintainVlanTable). */
int dp_vlan_stays(void)
{
	return 0;
}

/* The count, then what becomes of frames from more MACs, as pf_rtk's
 * pf_rtl96xx_SetMacLearnLimit does for OMCI. */
int dp_learn_apply(const struct cfg *from, const struct cfg *to, const struct rtio_rw *rt, FILE *out)
{
	long long lim = cfg_int(to, K("switch.learning_limit"));
	uint8_t buf[RT_BUF_MAX];
	uint32_t count, max;
	char e[48];
	int rc;

	if ((from && cfg_key_equal(from, to, K("switch.learning_limit"))) || (!from && !lim))
		return 0;
	if (!(rc = learn_count(&rt->ro, lim, &count, &max))) {
		rtk_enc_l2_limit_set(buf, RT_PORT_LAN, count);
		rc = rtk_do_set(rt, RTK_L2_LIMIT_SET, buf);
	}
	if (!rc) {
		rtk_enc_l2_limact_set(buf, RT_PORT_LAN, lim ? RTK_LEARN_DROP : RTK_LEARN_FORWARD);
		rc = rtk_do_set(rt, RTK_L2_LIMACT_SET, buf);
	}
	if (rc) {
		fprintf(out, "  the learning limit on lan failed: %s\n", rt_strerr(rc, e, sizeof(e)));
		return -1;
	}
	if (!lim)
		fprintf(out, "  learning limit off on lan\n");
	else if (lim > max)
		fprintf(out, "  learning limit %u on lan, then drop (%lld is more than this switch learns)\n",
			count, lim);
	else
		fprintf(out, "  learning limit %u on lan, then drop\n", count);
	return 0;
}

int dp_learn_drift(const struct cfg *c, const struct rtio *ro)
{
	long long lim = cfg_int(c, K("switch.learning_limit"));
	uint8_t buf[RT_BUF_MAX];
	uint32_t want, max, got;

	if (!lim)
		return 0;
	if (learn_count(ro, lim, &want, &max))
		return -1;
	rt_enc_l2_limit_get(buf, RT_L2_LIMIT_GET, RT_PORT_LAN);
	if (rt_do_get(ro, RT_L2_LIMIT_GET, buf))
		return -1;
	got = rt_dec_l2_limit(buf);
	rt_enc_l2_limit_get(buf, RT_L2_LIMACT_GET, RT_PORT_LAN);
	if (rt_do_get(ro, RT_L2_LIMACT_GET, buf))
		return -1;
	return got != want || rt_dec_l2_limact(buf) != RTK_LEARN_DROP;
}

#ifdef ODI_DEBUG
/* ---- the ladder (ladder.h) ---- */

/* The lowest, and free but for the cases above (SLOT_MAC). */
#define SLOT_DBG 0

/* Nothing keeps pf_rtk off: skip-rg is RG's. */
int dp_dbg_off(void)
{
	return 0;
}

/* br0's frames are in no VLAN of pf_rtk's. */
int dp_dbg_lan_vlan(void)
{
	return 0;
}

int dp_dbg_rule_add(const struct hw *h, const unsigned char mac[6], int32_t *id, char *err, size_t cap)
{
	struct slot s = { SLOT_DBG, { RTK_RULE_MAC, { 0 }, 0, 0 } };
	int valid = 0, there = slot_look(&h->rt.ro, &s, &valid), rc;
	char e[48];

	if (there < 0 || (valid && !there)) {
		snprintf(err, cap, "switch ACL %d %s", SLOT_DBG, valid ? "in use" : "not read");
		return -1;
	}
	if (rtk_rule_ready(&h->rt, s.rule.kind, err, cap) < 0)
		return -1;
	memcpy(s.rule.mac, mac, 6);
	if ((rc = rtk_rule_add(&h->rt, s.index, &s.rule))) {
		snprintf(err, cap, "rtk_acl_igrRuleEntry_add: %s", rt_strerr(rc, e, sizeof(e)));
		return -1;
	}
	*id = SLOT_DBG;
	return 0;
}

/* By its kind: the get returns no MAC. */
int dp_dbg_rule_present(const struct hw *h, int32_t id, const unsigned char mac[6])
{
	struct slot s = { (uint32_t)id, { RTK_RULE_MAC, { 0 }, 0, 0 } };
	int valid;

	(void)mac;
	return slot_look(&h->rt.ro, &s, &valid) == 1;
}

int dp_dbg_rule_del(const struct hw *h, int32_t id, char *err, size_t cap)
{
	char e[48];
	int rc = rtk_rule_del(&h->rt, (uint32_t)id);

	if (rc)
		snprintf(err, cap, "rtk_acl_igrRuleEntry_del: %s", rt_strerr(rc, e, sizeof(e)));
	return rc ? -1 : 0;
}

/* pf_rtk has no meters of its own: the switch's. */
int dp_dbg_meter_get(const struct hw *h, uint32_t i, uint32_t *rate, uint32_t *ifg)
{
	uint8_t b[RT_BUF_MAX];
	int rc;

	*rate = *ifg = 0;
	rt_enc_meter_get(b, (int)i);
	if (!(rc = rt_do_get(&h->rt.ro, RT_METER_GET, b)))
		rt_dec_meter(b, rate, ifg);
	return rc;
}

int dp_dbg_meter_set(const struct hw *h, uint32_t i, uint32_t rate, uint32_t ifg)
{
	uint8_t b[RT_BUF_MAX];

	rt_enc_meter_set(b, (int)i, rate, ifg != 0);
	return rt_do_set(&h->rt, RT_METER_SET, b);
}
#endif
