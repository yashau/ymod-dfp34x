/* pf_rtk's calls; see dp_rtk_calls.h. Addresses are the DFP-34X-2C3's:
 * librtk.so's wrappers, and its kernel's code, run on these bytes. */
#include "dp_rtk_calls.h"

#include <stdio.h>
#include <string.h>

const struct rtcall rtk_calls[RTK_NCALLS] = {
	/* librtk 99614, 99514: rtk_acl_template_t (the index, 8 field types) @0;
	 * the selector's index, mode, offset 0x48(sp), the buffer at 0x24(sp).
	 * Kernel: each run, reads back what the sets wrote */
	[RTK_ACL_TMPL_GET] = { "rtk_acl_template_get", 'g', 10219, 500, 1 },
	[RTK_ACL_SEL_GET] = { "rtk_acl_fieldSelect_get", 'g', 10220, 500, 1 },
	/* librtk ad05c: type 0x60(sp), ports 0x68(sp), the buffer at 0x24(sp) */
	[RTK_L2_FLOOD_GET] = { "rtk_l2_lookupMissFloodPortMask_get", 'g', 10834, 516, 1 },
	/* librtk aaf48, aae94: port 0x54(sp), count 0x4c(sp), action 0x50(sp),
	 * the buffer at 0x20(sp). Kernel: reads back; a count over the maximum
	 * answers 1 */
	[RTK_L2_LIMIT_SET] = { "rtk_l2_portLimitLearningCnt_set", 's', 10827, 516, 1 },
	[RTK_L2_LIMACT_SET] = { "rtk_l2_portLimitLearningCntAction_set", 's', 10828, 516, 1 },
	/* librtk aab0c: as its get, and its kernel's refuses a port the chip has
	 * not. Kernel: reads back */
	[RTK_L2_FLOOD_SET] = { "rtk_l2_lookupMissFloodPortMask_set", 's', 10833, 516, 1 },
	/* librtk 99c08: port 0x17c(sp), state 0x184(sp). Kernel 8016c1ec: reads
	 * back */
	[RTK_ACL_STATE_SET] = { "rtk_acl_igrState_set", 's', 10227, 500, 1 },
	/* librtk 9a25c, 9a198: as their gets. Kernel: read back, and take the
	 * rules below */
	[RTK_ACL_TMPL_SET] = { "rtk_acl_template_set", 's', 10220, 500, 1 },
	[RTK_ACL_SEL_SET] = { "rtk_acl_fieldSelect_set", 's', 10221, 500, 1 },
	/* librtk c1514, c1464: enable 0x28(sp), as startup's 403314, 403328 */
	[RTK_IGMP_TRAP_SET] = { "rtk_trap_igmpCtrlPkt2CpuEnable_set", 's', 12221, 48, 1 },
	[RTK_MLD_TRAP_SET] = { "rtk_trap_mldCtrlPkt2CpuEnable_set", 's', 12222, 48, 1 },
};

static void enc(uint8_t *buf, enum rtk_call c)
{
	memset(buf, 0, rtk_calls[c].len);
}

int rtk_do_get(const struct rtio *io, enum rtk_call c, uint8_t *buf)
{
	return io->get(io->ctx, rtk_calls[c].opt, buf, rtk_calls[c].len);
}

int rtk_do_set(const struct rtio_rw *io, enum rtk_call c, const uint8_t *buf)
{
	return io->set(io->ro.ctx, rtk_calls[c].opt, buf, rtk_calls[c].len);
}

void rtk_enc_l2_limit_set(uint8_t *buf, int port, uint32_t count)
{
	enc(buf, RTK_L2_LIMIT_SET);
	rt_put32(buf + 0x34, (uint32_t)port);
	rt_put32(buf + 0x2c, count);
}

void rtk_enc_l2_limact_set(uint8_t *buf, int port, uint32_t action)
{
	enc(buf, RTK_L2_LIMACT_SET);
	rt_put32(buf + 0x34, (uint32_t)port);
	rt_put32(buf + 0x30, action);
}

void rtk_enc_acl_state_set(uint8_t *buf, int port, int on)
{
	enc(buf, RTK_ACL_STATE_SET);
	rt_put32(buf + 0x15c, (uint32_t)port);
	rt_put32(buf + 0x164, on != 0);
}

void rtk_enc_mc_trap_set(uint8_t *buf, enum rtk_call c, int on)
{
	enc(buf, c);
	rt_put32(buf + 8, on != 0);
}

int rtk_acl_tmpl_get(const struct rtio *io, uint32_t t, uint32_t f[RTK_TMPL_FIELDS])
{
	uint8_t buf[RT_BUF_MAX];
	size_t i;
	int rc;

	enc(buf, RTK_ACL_TMPL_GET);
	rt_put32(buf, t);
	if ((rc = rtk_do_get(io, RTK_ACL_TMPL_GET, buf)))
		return rc;
	for (i = 0; i < RTK_TMPL_FIELDS; i++)
		f[i] = rt_be32(buf + 4 + 4 * i);
	return 0;
}

int rtk_acl_sel_get(const struct rtio *io, uint32_t n, struct rtk_acl_sel *s)
{
	uint8_t buf[RT_BUF_MAX];
	int rc;

	enc(buf, RTK_ACL_SEL_GET);
	rt_put32(buf + 0x24, n);
	if ((rc = rtk_do_get(io, RTK_ACL_SEL_GET, buf)))
		return rc;
	s->raw = rt_be32(buf + 0x28);
	s->off = rt_be32(buf + 0x2c);
	return 0;
}

int rtk_l2_flood_get(const struct rtio *io, int type, uint32_t *ports)
{
	uint8_t buf[RT_BUF_MAX];
	int rc;

	enc(buf, RTK_L2_FLOOD_GET);
	rt_put32(buf + 0x3c, (uint32_t)type);
	if ((rc = rtk_do_get(io, RTK_L2_FLOOD_GET, buf)))
		return rc;
	*ports = rt_be32(buf + 0x44);
	return 0;
}

void rtk_enc_l2_flood_set(uint8_t *buf, int type, uint32_t ports)
{
	enc(buf, RTK_L2_FLOOD_SET);
	rt_put32(buf + 0x3c, (uint32_t)type);
	rt_put32(buf + 0x44, ports);
}

/* rtk_acl_field_t: type @0, next @0x24 (the kernel's), and by type
 * - DMAC: value @4, mask @0xa, 6 bytes each; a template holds it in three;
 * - CTAG: VID @0x14, its mask @0x18;
 * - a field selector's: value @4, mask @8, 16 bits. */
enum { F_DMAC = 1, F_DMAC0 = 2, F_ETHERTYPE = 9, F_CTAG = 0xa, F_SEL0 = 0x3e };

/* A rule's template must hold its fields, or the add answers -1 (8011cf9c).
 * What the kernel leaves differs by chip: rtk_switch_system_init (8010bfd4)
 * sets selectors 11..14 to an ARP frame's target address and makes templates
 * 3 and 2 of them and the DMAC, but on a chip without a port 1 it ends before
 * that, at port 1's ACL state, and nobody looks at its answer. So:
 * - br0's MAC goes by template 0, which holds the DMAC from rtk_acl_init
 *   (80120f60) on, on every chip. pf_rtk's rules use it too, so odi only
 *   reads it;
 * - ARP goes by template 6 and selectors 0..5, which nothing in the kernel,
 *   pf_rtk or omci_app writes or uses, set and read back by odi. 6 is the last
 *   template the kernel lets be set (8011f3ac). A selector counts from the
 *   destination MAC, a tag included, as the kernel's own four do. */
#define TMPL_MAC 0
#define TMPL_ARP 6
#define ETH_ARP 0x0806
/* the ethertype, and the target address's low and high half */
enum { S_TYPE, S_LOW, S_HIGH, S_N };
#define S_TAGGED S_N /* the same three behind one tag */
static const uint8_t sel_off[2 * S_N] = { 12, 40, 38, 16, 44, 42 };
/* the ethertype fills the last place */
static const uint8_t arp_tmpl[RTK_TMPL_FIELDS] = { F_CTAG,     F_SEL0,     F_SEL0 + 1, F_SEL0 + 2,
						   F_SEL0 + 3, F_SEL0 + 4, F_SEL0 + 5, F_ETHERTYPE };
static const uint8_t tmpls[RTK_NRULE] = {
	[RTK_RULE_MAC] = TMPL_MAC,
	[RTK_RULE_VLAN] = TMPL_ARP,
	[RTK_RULE_ARP] = TMPL_ARP,
};

static int tmpl_has(const uint32_t f[RTK_TMPL_FIELDS], uint32_t type)
{
	int i;

	for (i = 0; i < RTK_TMPL_FIELDS; i++)
		if (f[i] == type)
			return 1;
	return 0;
}

int rtk_rule_reads(const struct rtio *io, enum rtk_rule_kind kind, char *why, size_t cap)
{
	uint32_t f[RTK_TMPL_FIELDS], t = tmpls[kind], i, n;
	struct rtk_acl_sel s;
	char e[48];
	int rc;

	if ((rc = rtk_acl_tmpl_get(io, t, f))) {
		snprintf(why, cap, "switch ACL template %u not read: %s", t,
			 rt_strerr(rc, e, sizeof(e)));
		return -1;
	}
	if (kind == RTK_RULE_MAC) {
		for (i = 0; i < 3; i++)
			if (!tmpl_has(f, F_DMAC0 + i)) {
				snprintf(why, cap, "switch ACL template %u has no DMAC%u", t, i);
				return 1;
			}
		return 0;
	}
	for (i = 0; i < RTK_TMPL_FIELDS; i++)
		if (f[i] != arp_tmpl[i]) {
			snprintf(why, cap, "switch ACL template %u: field %u is 0x%x, not 0x%x", t,
				 i, f[i], arp_tmpl[i]);
			return 1;
		}
	for (i = 0; i < S_N; i++) {
		n = i + (kind == RTK_RULE_VLAN ? S_TAGGED : 0);
		if ((rc = rtk_acl_sel_get(io, n, &s))) {
			snprintf(why, cap, "switch ACL selector %u not read: %s", n,
				 rt_strerr(rc, e, sizeof(e)));
			return -1;
		}
		if (s.raw != 1 || s.off != sel_off[n]) {
			snprintf(why, cap, "switch ACL selector %u is %s %u, not raw %u", n,
				 s.raw == 1 ? "raw" : "default", s.off, sel_off[n]);
			return 1;
		}
	}
	return 0;
}

/* The selectors before the template that shows them to a rule. */
static int arp_reads_set(const struct rtio_rw *io, char *why, size_t cap)
{
	uint8_t buf[RT_BUF_MAX];
	char e[48];
	uint32_t i;
	int rc;

	for (i = 0; i < sizeof(sel_off); i++) {
		enc(buf, RTK_ACL_SEL_SET);
		rt_put32(buf + 0x24, i);
		rt_put32(buf + 0x28, 1);
		rt_put32(buf + 0x2c, sel_off[i]);
		if ((rc = rtk_do_set(io, RTK_ACL_SEL_SET, buf))) {
			snprintf(why, cap, "rtk_acl_fieldSelect_set %u: %s", i,
				 rt_strerr(rc, e, sizeof(e)));
			return -1;
		}
	}
	enc(buf, RTK_ACL_TMPL_SET);
	rt_put32(buf, TMPL_ARP);
	for (i = 0; i < RTK_TMPL_FIELDS; i++)
		rt_put32(buf + 4 + 4 * (size_t)i, arp_tmpl[i]);
	if ((rc = rtk_do_set(io, RTK_ACL_TMPL_SET, buf))) {
		snprintf(why, cap, "rtk_acl_template_set %d: %s", TMPL_ARP,
			 rt_strerr(rc, e, sizeof(e)));
		return -1;
	}
	return 0;
}

int rtk_rule_ready(const struct rtio_rw *io, enum rtk_rule_kind kind, char *why, size_t cap)
{
	int r = rtk_rule_reads(&io->ro, kind, why, cap);
	char after[96];

	if (r <= 0)
		return r;
	if (kind == RTK_RULE_MAC || arp_reads_set(io, why, cap))
		return -1;
	if (rtk_rule_reads(&io->ro, kind, after, sizeof(after))) {
		snprintf(why, cap, "%s, after it was set", after);
		return -1;
	}
	return 1;
}

/* The internal priority the kernel's own rules for br0 give: 0 to ARP (its
 * entry 3), 2 to br0's MAC (4). */
static const uint8_t prios[RTK_NRULE] = { [RTK_RULE_MAC] = 2 };
#define RULE_PORTS (1u << RT_PORT_LAN)
#define ACT_TRAP 3 /* the forward action: to the CPU, and nowhere else */

/* The kernel links a copy of the field into the entry's list and writes the
 * buffer back, though this is a set: the next field and the entry go in the
 * same buffer. */
static int field_add(const struct rtio_rw *io, uint8_t *buf, uint32_t type)
{
	rt_put32(buf + RT_ACL_FIELD, type);
	return rt_do_set(io, RT_ACL_FIELD_ADD, buf);
}

static int sel_add(const struct rtio_rw *io, uint8_t *buf, uint32_t n, uint32_t v)
{
	memset(buf + RT_ACL_FIELD, 0, 40);
	rt_put32(buf + RT_ACL_FIELD + 4, v);
	rt_put32(buf + RT_ACL_FIELD + 8, 0xffff);
	return field_add(io, buf, F_SEL0 + n);
}

static int fields_add(const struct rtio_rw *io, uint8_t *buf, const struct rtk_rule *r)
{
	uint32_t at = r->kind == RTK_RULE_VLAN ? S_TAGGED : 0;
	int rc;

	if (r->kind == RTK_RULE_MAC) {
		memcpy(buf + RT_ACL_FIELD + 4, r->mac, 6);
		memset(buf + RT_ACL_FIELD + 0xa, 0xff, 6);
		return field_add(io, buf, F_DMAC);
	}
	if (r->kind == RTK_RULE_VLAN) {
		rt_put32(buf + RT_ACL_FIELD + 0x14, r->vid);
		rt_put32(buf + RT_ACL_FIELD + 0x18, 0xfff);
		if ((rc = field_add(io, buf, F_CTAG)))
			return rc;
	}
	if ((rc = sel_add(io, buf, at + S_LOW, r->ip & 0xffff)) ||
	    (rc = sel_add(io, buf, at + S_HIGH, r->ip >> 16)))
		return rc;
	return sel_add(io, buf, at + S_TYPE, ETH_ARP);
}

/* After a field that failed the entry is not added: with fewer fields it
 * would match more. */
int rtk_rule_add(const struct rtio_rw *io, uint32_t index, const struct rtk_rule *r)
{
	uint8_t buf[RT_BUF_MAX], *e = buf + RT_ACL_ENTRY;
	int rc;

	rt_enc(buf, RT_ACL_ENTRY_ADD);
	e[0] = (uint8_t)(index >> 8);
	e[1] = (uint8_t)index;
	e[0x49] = tmpls[r->kind];
	rt_put32(e + 0x84, RULE_PORTS);
	rt_put32(e + 0x90, 1); /* the priority: type 0 @0xbc, value @0xc0 */
	e[0xc0] = prios[r->kind];
	if (r->kind == RTK_RULE_VLAN) {
		/* as the kernel's rule for a tagged frame (its entry 6): a
		 * C-tag (value @0x54, mask @0x58) and no S-tag (@0x5c, @0x60) */
		rt_put32(e + 0x54, 1);
		rt_put32(e + 0x58, 1);
		rt_put32(e + 0x60, 1);
	}
	rt_put32(e + 0x98, 1);
	rt_put32(e + 0xd0, ACT_TRAP);
	rt_put32(e + 0xfc, 1);
	if ((rc = fields_add(io, buf, r)))
		return rc;
	return rt_do_set(io, RT_ACL_ENTRY_ADD, buf);
}

int rtk_rule_is(const struct rt_acl_entry *a, enum rtk_rule_kind kind)
{
	return a->valid && a->tmpl == tmpls[kind] && a->ports == RULE_PORTS && a->fwd_en &&
	       a->fwd_act == ACT_TRAP;
}

/* librtk 99e18, the index @0x158. */
int rtk_rule_del(const struct rtio_rw *io, uint32_t index)
{
	uint8_t buf[RT_BUF_MAX];

	rt_enc(buf, RT_ACL_ENTRY_DEL);
	rt_put32(buf + 0x158, index);
	return rt_do_set(io, RT_ACL_ENTRY_DEL, buf);
}
