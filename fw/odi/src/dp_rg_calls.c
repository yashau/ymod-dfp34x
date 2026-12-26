/* RG's calls; see dp_rg_calls.h. The comment on each encoder or decoder
 * names the instructions the offsets come from, as in rtdrv.c. */
#include "dp_rg_calls.h"

#include <string.h>

/* A comment that starts with "kernel" is the proof, as in rtdrv.c's table. */
static const struct rtcall calls[RT_RG_END - RT_NCALLS] = {
	/* RG: librtk issues every rtk_rg_* call as a getsockopt, the mutating
	 * ones too ('r' below). Verified on yMod: diag's `rg get init`
	 * matched the four flags @0x0.. and the three callback pointers
	 * @0x5c..0x64 (diag prints no fwd_vlan words, @0x4..0x14, between
	 * them); `rg get intf entry 0` the LAN interface (all but the
	 * gateway MAC), entry 1 the same RG error, 0x10012. */
	[RT_RG_INIT_GET - RT_NCALLS] = { "rtk_rg_initParam_get", 'g', 13218, 156, 1 },
	[RT_RG_INTF_FIND - RT_NCALLS] = { "rtk_rg_intfInfo_find", 'g', 13235, 396, 1 },
	/* kernel 8017a800: every rule added comes back byte for byte with its index;
	 * librtk d140c */
	[RT_RG_ACL_FIND - RT_NCALLS] = { "rtk_rg_aclFilterAndQos_find", 'g', 13251, 424, 1 },
	/* The bridge-mode capture's (odi probe; the debug image's fast window).
	 * portBasedCVlanId_get: port @0, pvid @4. cvlan_get: vid @0, isIVL @4,
	 * member @8, untag @12 (addedAsCustomerVLAN @24 is never written). The
	 * finds take the index to start at and return the entry found:
	 * stormControl (valid @0, port @4, type @8, meter @0xc, index
	 * @0x10), aclFilterAndQos (index @0x1a0). shareMeter_get: idx
	 * @0, rate @4, ifg @8. */
	/* kernel 8017b9e8: the VID rtk_rg_portBasedCVlanId_set gave the port */
	[RT_RG_PVID_GET - RT_NCALLS] = { "rtk_rg_portBasedCVlanId_get", 'g', 13301, 8, 1 },
	/* kernel 8017a374: what cvlan_add wrote; no such VLAN is 0x100a6 */
	[RT_RG_CVLAN_GET - RT_NCALLS] = { "rtk_rg_cvlan_get", 'g', 13239, 28, 1 },
	/* kernel 8017b52c: two rules added come back in order; past the last, 0x1006b
	 * and index -1 */
	[RT_RG_STORM_FIND - RT_NCALLS] = { "rtk_rg_stormControl_find", 'g', 13288, 20, 1 },
	/* kernel 8017b58c: reads back what the set wrote */
	[RT_RG_METER_GET - RT_NCALLS] = { "rtk_rg_shareMeter_get", 'g', 13289, 12, 1 },
	/* switch.learning_limit (rt_enc_rg_salimit_set): the 2IY3's librtk
	 * wrappers c9f9c (set) and cf494 (get), which its diag imports for
	 * `rg add/get softwareSourceAddrLearningLimit`. The get matched diag
	 * on a 2IY3 (port 0: -1, action 2). */
	[RT_RG_SALIMIT_GET - RT_NCALLS] = { "rtk_rg_softwareSourceAddrLearningLimit_get", 'g',
					    13275, 12, 1 },
	/* kernel 8017cbdc: limit and action per port; an action other than 2 is
	 * refused (0x10007) */
	[RT_RG_SALIMIT_SET - RT_NCALLS] = { "rtk_rg_softwareSourceAddrLearningLimit_set", 's',
					    13239, 12, 1 },
	/* stock Init_rg_api and Init_RG_ELan, and startup's gateway service
	 * ports (dp_rg.c). The librtk wrappers (2IY3 d38a8, d3448, cd348)
	 * copy the caller's struct in whole, getsockopt, and copy it back. */
	/* kernel 80179c8c: the get returns it; the kernel prints word 0's flags and
	 * the five VLANs by name (8024ca60..8024cb04) */
	[RT_RG_INIT_SET - RT_NCALLS] = { "rtk_rg_initParam_set", 'r', 13219, 156, 1 },
	/* kernel 80179cc8: each field changed in turn changes the MAC, routing, VLAN
	 * or MTU tables as named (replace_subnet: none) */
	[RT_RG_LAN_ADD - RT_NCALLS] = { "rtk_rg_lanInterface_add", 'r', 13220, 76, 1 },
	/* kernel 8017bc20: type 0 traps the port as a frame's destination, 1 as its
	 * source (8020faac) */
	[RT_RG_GWSVC_ADD - RT_NCALLS] = { "rtk_rg_gatewayServicePortRegister_add", 'r', 13308, 16, 1 },
	/* Init_rg_api's control-packet ACLs (dp_rg.c): the wrapper (2IY3
	 * d1570) copies the 416-byte rule in with the index @0x1a0,
	 * getsockopt 13250 with length 424, and copies both back */
	/* kernel 8017a7a0: each field changed in turn changes that part of the
	 * hardware rule; the higher weight goes first */
	[RT_RG_ACL_ADD - RT_NCALLS] = { "rtk_rg_aclFilterAndQos_add", 'r', 13250, 424, 1 },
	/* rtk_rg_shareMeter_set(index, rate, ifg): setsockopt 13253, 12
	 * bytes, the three arguments in order (2IY3 c956c) */
	/* kernel 8017cf3c: the switch meter at the index takes the rate and ifg */
	[RT_RG_METER_SET - RT_NCALLS] = { "rtk_rg_shareMeter_set", 's', 13253, 12, 1 },
	/* rtk_rg_interface_del(idx): the wrapper (2IY3 cad1c) stores idx at
	 * the start of its buffer and calls setsockopt (the same GOT slot
	 * as shareMeter_set's) with 13219 and length 4: a set, whose
	 * number the get side gives initParam_set. libmib's
	 * RG_Del_All_LAN_Interfaces (334f0) calls it for every index
	 * Init_RG_ELan recorded in /var/rg_lan_inf_idx. */
	/* kernel 8017c75c: the interface is gone and its VLAN too */
	[RT_RG_INTF_DEL - RT_NCALLS] = { "rtk_rg_interface_del", 's', 13219, 4, 1 },
	/* rtk_rg_cvlan_add(&info): the wrapper (2IY3 d1f3c) sends
	 * rtk_rg_cvlan_get's 28 bytes, getsockopt 13238, and copies them
	 * back. The kernel writes the masks and marks the VLAN a customer's */
	/* kernel 8017a310: the masks land in the VLAN entry */
	[RT_RG_CVLAN_ADD - RT_NCALLS] = { "rtk_rg_cvlan_add", 'r', 13238, 28, 1 },
	/* rtk_rg_cvlan_del(vid): the wrapper (2IY3 cab08) is interface_del's
	 * with 13222. The kernel deletes only a VLAN rtk_rg_cvlan_add wrote. */
	/* kernel 8017c808: the VLAN entry goes; an interface's VLAN is refused
	 * (0x1005f) */
	[RT_RG_CVLAN_DEL - RT_NCALLS] = { "rtk_rg_cvlan_del", 's', 13222, 4, 1 },
	/* rtk_rg_aclFilterAndQos_del(idx): the wrapper (2IY3 ca8f8) stores
	 * idx at the start of its buffer and calls setsockopt with 13227
	 * and length 4, as interface_del. The debug build's ladder undoes
	 * its own rule with it. */
	/* kernel 8017c920: the rule at the index is gone */
	[RT_RG_ACL_DEL - RT_NCALLS] = { "rtk_rg_aclFilterAndQos_del", 's', 13227, 4, 1 },
};

const struct rtcall *rt_rg_call(enum rg_call c)
{
	return &calls[c - RT_NCALLS];
}

void rt_enc_rg(uint8_t *buf, enum rg_call c)
{
	memset(buf, 0, rt_rg_call(c)->len);
}

int rt_do_rg_get(const struct rtio *io, enum rg_call c, uint8_t *buf)
{
	return rt_call_get(io, rt_rg_call(c), buf);
}

int rt_do_rg_set(const struct rtio_rw *io, enum rg_call c, const uint8_t *buf)
{
	return rt_call_set(io, rt_rg_call(c), buf);
}

/* initParam_set: libmib Init_rg_api (2IY3) memsets the 156 bytes at
 * sp+36 (37198), then: bit 29 from MAC_BASED_TAG_DECISION & 1 (371c8..
 * 37200), the five VLAN ids at @4..@0x14 (sw 40..56(sp), 3723c..372b0),
 * bit 28 set or cleared by PON_MODE == 1 (372b8..372f8), bits 31:30 = 1
 * or 0 by MP_MODE & 4 (3730c..3734c). diag's `rg init callback`
 * handlers store the same fields the same way (56212c: igmpSnooping
 * <<30 masked 0x3fffffff, macBasedTag <<29, wanPortGponMode <<28,
 * ivlMulticastSupport bit 27; 562cf8: fwdVlan_CPU, _CPU_SVLAN,
 * _Proto_Block, _BD_Int, _BD_Oth at @4..@0x14). */
void rt_enc_rg_init(uint8_t *buf, const struct rt_rg_init *p)
{
	rt_enc_rg(buf, RT_RG_INIT_SET);
	rt_put32(buf, (p->igmp_snooping & 3) << 30 | (p->mac_based_tag & 1) << 29 |
			  (p->wan_gpon_mode & 1) << 28 | (p->ivl_multicast & 1) << 27);
	rt_put32(buf + 0x04, p->fwd_vlan_cpu);
	rt_put32(buf + 0x08, p->fwd_vlan_cpu_svlan);
	rt_put32(buf + 0x0c, p->fwd_vlan_proto_block);
	rt_put32(buf + 0x10, p->fwd_vlan_bind_internet);
	rt_put32(buf + 0x14, p->fwd_vlan_bind_other);
}

void rt_dec_rg_init(const uint8_t *buf, struct rt_rg_init *p)
{
	uint32_t w = rt_be32(buf);

	p->igmp_snooping = w >> 30;
	p->mac_based_tag = w >> 29 & 1;
	p->wan_gpon_mode = w >> 28 & 1;
	p->ivl_multicast = w >> 27 & 1;
	p->fwd_vlan_cpu = rt_be32(buf + 0x04);
	p->fwd_vlan_cpu_svlan = rt_be32(buf + 0x08);
	p->fwd_vlan_proto_block = rt_be32(buf + 0x0c);
	p->fwd_vlan_bind_internet = rt_be32(buf + 0x10);
	p->fwd_vlan_bind_other = rt_be32(buf + 0x14);
}

/* lanInterface_add: libmib Init_RG_ELan (2IY3) memsets 72 bytes at
 * sp+200 (367e8) and fills @0 ip_version (36818), @0x14 the IPv6
 * address and @0x24 its prefix (36888.., 368e0..), @0xc and @0x10 the
 * IPv4 address and mask (36a2c, 36a50), @4..9 the MAC (36a74..36a9c),
 * @0x30 the VLAN (36ac0), @0x38 -1 and @0x3c 1500 (36acc, 36ad8), @0x2c
 * the untagged ports and @0x28 the same | 0x18 (36b24, 36b2c). The
 * librtk wrapper (d3448) sends those 72 bytes and the caller's index
 * at @0x48 (d34f8: Init_RG_ELan passes -1), getsockopt 13220, and
 * hands the index back from @0x48. */
void rt_enc_rg_lan(uint8_t *buf, const struct rt_rg_lan *c, int32_t idx)
{
	rt_enc_rg(buf, RT_RG_LAN_ADD);
	rt_put32(buf + 0x00, c->ip_version);
	memcpy(buf + 0x04, c->gmac, 6);
	rt_put32(buf + 0x0c, c->ip);
	rt_put32(buf + 0x10, c->mask);
	memcpy(buf + 0x14, c->ipv6, 16);
	rt_put32(buf + 0x24, c->ipv6_prefix);
	rt_put32(buf + 0x28, c->port_mask);
	rt_put32(buf + 0x2c, c->untag_mask);
	rt_put32(buf + 0x30, c->vlan);
	rt_put32(buf + 0x34, c->vlan_pri_enable);
	rt_put32(buf + 0x38, (uint32_t)c->vlan_pri);
	rt_put32(buf + 0x3c, c->mtu);
	rt_put32(buf + 0x40, c->ivl);
	rt_put32(buf + 0x44, c->replace_subnet);
	rt_put32(buf + RT_RG_LAN_CONF, (uint32_t)idx);
}

void rt_dec_rg_lan(const uint8_t *conf, struct rt_rg_lan *c)
{
	c->ip_version = rt_be32(conf);
	memcpy(c->gmac, conf + 0x04, 6);
	c->ip = rt_be32(conf + 0x0c);
	c->mask = rt_be32(conf + 0x10);
	memcpy(c->ipv6, conf + 0x14, 16);
	c->ipv6_prefix = rt_be32(conf + 0x24);
	c->port_mask = rt_be32(conf + 0x28);
	c->untag_mask = rt_be32(conf + 0x2c);
	c->vlan = rt_be32(conf + 0x30);
	c->vlan_pri_enable = rt_be32(conf + 0x34);
	c->vlan_pri = (int32_t)rt_be32(conf + 0x38);
	c->mtu = rt_be32(conf + 0x3c);
	c->ivl = rt_be32(conf + 0x40);
	c->replace_subnet = rt_be32(conf + 0x44);
}

int32_t rt_dec_rg_lan_idx(const uint8_t *buf)
{
	return (int32_t)rt_be32(buf + RT_RG_LAN_CONF);
}

void rt_enc_rg_intf_find(uint8_t *buf, int32_t idx)
{
	rt_enc_rg(buf, RT_RG_INTF_FIND);
	rt_put32(buf + 0x188, (uint32_t)idx);
}

int32_t rt_dec_rg_intf_idx(const uint8_t *buf)
{
	return (int32_t)rt_be32(buf + 0x188);
}

int rt_dec_rg_intf_is_wan(const uint8_t *buf)
{
	return rt_be32(buf + RT_RG_INTF_IS_WAN) != 0;
}

const char *const rt_wan_type_names[8] = {
	"static", "dhcp", "pppoe", "bridge", "pptp", "l2tp", "dslite", "pppoe-dslite",
};

void rt_dec_rg_wan(const uint8_t *buf, uint32_t *type, uint8_t mac[6])
{
	*type = rt_be32(buf + 0x24);
	memcpy(mac, buf + 0x28, 6);
}

void rt_enc_rg_intf_del(uint8_t *buf, int32_t idx)
{
	rt_enc_rg(buf, RT_RG_INTF_DEL);
	rt_put32(buf, (uint32_t)idx);
}

void rt_enc_rg_cvlan_del(uint8_t *buf, int vid)
{
	rt_enc_rg(buf, RT_RG_CVLAN_DEL);
	rt_put32(buf, (uint32_t)vid);
}

/* gatewayServicePortRegister_add: libmib RTK_RG_gatewayService_add
 * (2IY3 2de18..) fills valid = 1 @0 (sw 36(sp)), the port as a u16 @4
 * (sh 40(sp)) and type 1 @8 (sw 44(sp)); the wrapper (cd348) adds the
 * caller's index word @0xc, which stock leaves uninitialised (odi: 0),
 * getsockopt 13308. */
void rt_enc_rg_gwsvc(uint8_t *buf, unsigned port, uint32_t type)
{
	rt_enc_rg(buf, RT_RG_GWSVC_ADD);
	rt_put32(buf, 1);
	rt_put16(buf + 4, (uint16_t)port);
	rt_put32(buf + 8, type);
}

/* aclFilterAndQos_add: libmib RTK_RG_Control_Packet_Ingress/Egress_ACL_Rule_set
 * (2IY3 2f408, 2d0bc) memset the 416 bytes and fill these fields; the
 * offsets and bits match diag's `rg set acl-filter` handlers (filter
 * bits: ingress_port_mask 0x1 @0x10, ethertype 0x8 @0x34 with its mask
 * @0x124, dmac 0x80 @0x6a with its mask @0x11a, l4 protocol 0x200 tcp
 * 0x400 udp, l4 source range 0x8000 @0xc0, destination range 0x10000
 * @0xc4; high word: ipv4_tagif 0x40 @0x10c, ipv6_tagif 0x80 @0x10e,
 * destination IPv6 0x10 @0xf6; action_type @0x154, qos_actions @0x158,
 * share meter @0x160, acl priority @0x163; acl_weight @0xc). The
 * index stock passes in is 0. */
void rt_enc_rg_acl(uint8_t *buf, const struct rt_rg_acl *a)
{
	rt_enc_rg(buf, RT_RG_ACL_ADD);
	rt_put32(buf + 0x00, a->fields_hi);
	rt_put32(buf + 0x04, a->fields_lo);
	rt_put32(buf + 0x0c, a->weight);
	rt_put32(buf + 0x10, a->port_mask);
	rt_put32(buf + 0x34, a->ethertype);
	memcpy(buf + 0x6a, a->dmac, 6);
	rt_put16(buf + 0xc0, a->sport_lo);
	rt_put16(buf + 0xc2, a->sport_hi);
	rt_put16(buf + 0xc4, a->dport_lo);
	rt_put16(buf + 0xc6, a->dport_hi);
	memcpy(buf + 0xf6, a->dip6, 16);
	rt_put16(buf + 0x10c, a->ipv4_tagif);
	rt_put16(buf + 0x10e, a->ipv6_tagif);
	memcpy(buf + 0x11a, a->dmac_mask, 6);
	rt_put32(buf + 0x124, a->ethertype_mask);
	memcpy(buf + 0x140, a->dip6_mask, 16);
	rt_put32(buf + 0x154, a->action);
	rt_put32(buf + 0x158, a->qos_actions);
	buf[0x160] = a->share_meter;
	buf[0x163] = a->priority;
}

void rt_enc_rg_acl_find(uint8_t *buf, int32_t idx)
{
	rt_enc_rg(buf, RT_RG_ACL_FIND);
	rt_put32(buf + RT_RG_ACL_IDX, (uint32_t)idx);
}

void rt_dec_rg_acl(const uint8_t *buf, struct rt_rg_acl *a)
{
	memset(a, 0, sizeof(*a));
	a->fields_hi = rt_be32(buf + 0x00);
	a->fields_lo = rt_be32(buf + 0x04);
	a->weight = rt_be32(buf + 0x0c);
	a->port_mask = rt_be32(buf + 0x10);
	a->ethertype = rt_be32(buf + 0x34);
	memcpy(a->dmac, buf + 0x6a, 6);
	a->sport_lo = rt_be16(buf + 0xc0);
	a->sport_hi = rt_be16(buf + 0xc2);
	a->dport_lo = rt_be16(buf + 0xc4);
	a->dport_hi = rt_be16(buf + 0xc6);
	memcpy(a->dip6, buf + 0xf6, 16);
	a->ipv4_tagif = rt_be16(buf + 0x10c);
	a->ipv6_tagif = rt_be16(buf + 0x10e);
	memcpy(a->dmac_mask, buf + 0x11a, 6);
	a->ethertype_mask = rt_be32(buf + 0x124);
	memcpy(a->dip6_mask, buf + 0x140, 16);
	a->action = rt_be32(buf + 0x154);
	a->qos_actions = rt_be32(buf + 0x158);
	a->share_meter = buf[0x160];
	a->priority = buf[0x163];
}

int32_t rt_dec_rg_acl_idx(const uint8_t *buf)
{
	return (int32_t)rt_be32(buf + RT_RG_ACL_IDX);
}

void rt_enc_rg_meter(uint8_t *buf, uint32_t idx, uint32_t rate, uint32_t ifg)
{
	rt_enc_rg(buf, RT_RG_METER_SET);
	rt_put32(buf, idx);
	rt_put32(buf + 4, rate);
	rt_put32(buf + 8, ifg);
}

/* rtk_rg_softwareSourceAddrLearningLimit_set(info, port) (2IY3 librtk
 * c9f9c): the struct comes by value in a0/a1 and is stored at 0x20(sp)
 * and 0x24(sp), the port from a2 at 0x28(sp), then setsockopt 13239
 * with sp+0x20 and length 12. The _get (cf494) stores the struct's two
 * words at 0x24(sp) and 0x28(sp) and the port at 0x2c(sp), getsockopt
 * 13275 with sp+0x24 and length 12, and copies @0 and @4 back. */
void rt_enc_rg_salimit_set(uint8_t *buf, int port, int32_t limit)
{
	rt_enc_rg(buf, RT_RG_SALIMIT_SET);
	rt_put32(buf, (uint32_t)limit);
	rt_put32(buf + 4, RT_RG_SA_DROP);
	rt_put32(buf + 8, (uint32_t)port);
}
void rt_enc_rg_salimit_get(uint8_t *buf, int port)
{
	rt_enc_rg(buf, RT_RG_SALIMIT_GET);
	rt_put32(buf + 8, (uint32_t)port);
}
void rt_dec_rg_salimit(const uint8_t *buf, int32_t *limit, uint32_t *action)
{
	*limit = (int32_t)rt_be32(buf);
	*action = rt_be32(buf + 4);
}

int rt_do_rg(const struct rtio_rw *io, enum rg_call c, uint8_t *buf)
{
	const struct rtcall *k = rt_rg_call(c);

	if (k->dir != 'r')
		return -22;
	return io->ro.get(io->ro.ctx, k->opt, buf, k->len);
}

int rt_rg_cvlan_join(const struct rtio_rw *io, int vid, uint32_t ports)
{
	uint8_t b[RT_BUF_MAX];
	int rc;

	rt_enc_rg(b, RT_RG_CVLAN_GET);
	rt_put32(b, (uint32_t)vid);
	if ((rc = rt_do_rg_get(&io->ro, RT_RG_CVLAN_GET, b)))
		return rc;
	rt_put32(b + 8, rt_be32(b + 8) | ports);
	return rt_do_rg(io, RT_RG_CVLAN_ADD, b);
}

int rt_walk_next(int32_t got, int32_t *idx)
{
	if (got == INT32_MAX)
		return 0;
	*idx = got + 1;
	return 1;
}
