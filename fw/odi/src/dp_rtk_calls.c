/* pf_rtk's calls; see dp_rtk_calls.h. Addresses are the DFP-34X-2C3's:
 * librtk.so's wrappers, and its kernel's code, run on these bytes. */
#include "dp_rtk_calls.h"

#include <string.h>

const struct rtcall rtk_calls[RTK_NCALLS] = {
	/* librtk aaf48, aae94: port 0x54(sp), count 0x4c(sp), action 0x50(sp),
	 * the buffer at 0x20(sp). Kernel: reads back; a count over the maximum
	 * answers 1 */
	[RTK_L2_LIMIT_SET] = { "rtk_l2_portLimitLearningCnt_set", 's', 10827, 516, 1 },
	[RTK_L2_LIMACT_SET] = { "rtk_l2_portLimitLearningCntAction_set", 's', 10828, 516, 1 },
	/* librtk 99c08: port 0x17c(sp), state 0x184(sp). Kernel 8016c1ec: reads
	 * back */
	[RTK_ACL_STATE_SET] = { "rtk_acl_igrState_set", 's', 10227, 500, 1 },
	/* librtk 9a25c: rtk_acl_template_t (the index, 8 field types) @0. Kernel:
	 * reads back, and takes the rule below */
	[RTK_ACL_TMPL_SET] = { "rtk_acl_template_set", 's', 10220, 500, 1 },
	/* librtk c1514, c1464: enable 0x28(sp), as startup's 403314, 403328 */
	[RTK_IGMP_TRAP_SET] = { "rtk_trap_igmpCtrlPkt2CpuEnable_set", 's', 12221, 48, 1 },
	[RTK_MLD_TRAP_SET] = { "rtk_trap_mldCtrlPkt2CpuEnable_set", 's', 12222, 48, 1 },
};

static void enc(uint8_t *buf, enum rtk_call c)
{
	memset(buf, 0, rtk_calls[c].len);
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

/* rtk_acl_field_t: type @0, next @0x24 (the kernel's), and by type
 * - DMAC: value @4, mask @0xa, 6 bytes each;
 * - CTAG: VID @0x14, its mask @0x18;
 * - USER11..15: value @4, mask @8, 16 bits.
 * The USER fields read what the kernel's rtk_switch_system_init (8010bfd4)
 * sets the field selectors to: the frame's bytes at 44 and 42 (USER11, 12)
 * and at 40 and 38 (USER13, 14), an ARP frame's target address, low half
 * first, with one tag and with none; and USER15 is bits the switch's parser
 * gives, 4 for ARP. The kernel's rules for ARP to br0's address (13..15)
 * and to pon0's, tagged (11, 12, 15), are made of these. */
enum {
	F_DMAC = 1,
	F_CTAG = 0xa,
	F_USER11 = 0x49,
	F_USER12 = 0x4a,
	F_USER13 = 0x4b,
	F_USER14 = 0x4c,
	F_USER15 = 0x4d
};
#define FRAME_ARP 4

/* Templates 2 (the DMAC among others) and 3 (USER11..15) are
 * rtk_switch_system_init's. No template it or pf_rtk uses (0..3) holds a
 * VID beside the target address, so odi makes one that does of 6, the last
 * the kernel lets be set (8011f3ac). */
#define TMPL_VLAN 6
static const uint8_t tmpls[RTK_NRULE] = {
	[RTK_RULE_MAC] = 2,
	[RTK_RULE_VLAN] = TMPL_VLAN,
	[RTK_RULE_ARP] = 3,
};
/* The internal priority the kernel's own rules for br0 give: 0 to ARP (its
 * entry 3), 2 to br0's MAC (4). */
static const uint8_t prios[RTK_NRULE] = { [RTK_RULE_MAC] = 2 };
#define RULE_PORTS (1u << RT_PORT_LAN)
#define ACT_TRAP 3 /* the forward action: to the CPU, and nowhere else */

void rtk_enc_acl_tmpl_set(uint8_t *buf)
{
	/* DMAC0..2 and the ethertype fill the rest */
	static const uint8_t f[] = { F_CTAG, F_USER11, F_USER12, F_USER15, 2, 3, 4, 9 };
	unsigned i;

	enc(buf, RTK_ACL_TMPL_SET);
	rt_put32(buf, TMPL_VLAN);
	for (i = 0; i < sizeof(f); i++)
		rt_put32(buf + 4 + 4 * (size_t)i, f[i]);
}

/* The kernel links a copy of the field into the entry's list and writes the
 * buffer back, though this is a set: the next field and the entry go in the
 * same buffer. */
static int field_add(const struct rtio_rw *io, uint8_t *buf, uint32_t type)
{
	rt_put32(buf + RT_ACL_FIELD, type);
	return rt_do_set(io, RT_ACL_FIELD_ADD, buf);
}

static int user_add(const struct rtio_rw *io, uint8_t *buf, uint32_t type, uint32_t v, uint32_t mask)
{
	memset(buf + RT_ACL_FIELD, 0, 40);
	rt_put32(buf + RT_ACL_FIELD + 4, v);
	rt_put32(buf + RT_ACL_FIELD + 8, mask);
	return field_add(io, buf, type);
}

static int fields_add(const struct rtio_rw *io, uint8_t *buf, const struct rtk_rule *r)
{
	int tagged = r->kind == RTK_RULE_VLAN, rc;

	if (r->kind == RTK_RULE_MAC) {
		memcpy(buf + RT_ACL_FIELD + 4, r->mac, 6);
		memset(buf + RT_ACL_FIELD + 0xa, 0xff, 6);
		return field_add(io, buf, F_DMAC);
	}
	if (tagged) {
		rt_put32(buf + RT_ACL_FIELD + 0x14, r->vid);
		rt_put32(buf + RT_ACL_FIELD + 0x18, 0xfff);
		if ((rc = field_add(io, buf, F_CTAG)))
			return rc;
	}
	if ((rc = user_add(io, buf, tagged ? F_USER11 : F_USER13, r->ip & 0xffff, 0xffff)) ||
	    (rc = user_add(io, buf, tagged ? F_USER12 : F_USER14, r->ip >> 16, 0xffff)))
		return rc;
	return user_add(io, buf, F_USER15, FRAME_ARP, FRAME_ARP);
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
