/* RG's calls: the rtk_rg_* wrappers of the 2IY3's librtk.so, which other
 * models' kernels refuse, through the transport and by the rules of
 * rtdrv.h. For dp_rg*.c and the tests. */
#ifndef ODI_DP_RG_CALLS_H
#define ODI_DP_RG_CALLS_H

#include "rtdrv.h"

/* Numbered after rt_calls', so that one number names a call (the tests'
 * record of sets). */
enum rg_call {
	RT_RG_FIRST = RT_NCALLS,
	RT_RG_INIT_GET = RT_RG_FIRST,
	RT_RG_INTF_FIND,
	RT_RG_ACL_FIND,
	RT_RG_PVID_GET,
	RT_RG_CVLAN_GET,
	RT_RG_STORM_FIND,
	RT_RG_METER_GET,
	/* switch.learning_limit: RG's software learning limit */
	RT_RG_SALIMIT_GET,
	RT_RG_SALIMIT_SET,
	/* Calls that change state. librtk issues every rtk_rg_* call as
	 * a getsockopt, so these are 'r': rt_do_rg() makes them through the
	 * read-write transport, and rt_do_rg_get() refuses them, so `odi
	 * probe` (read-only) cannot. */
	RT_RG_INIT_SET,
	RT_RG_LAN_ADD,
	RT_RG_GWSVC_ADD,
	RT_RG_ACL_ADD,
	RT_RG_METER_SET,
	RT_RG_INTF_DEL,
	RT_RG_CVLAN_ADD,
	RT_RG_CVLAN_DEL,
	RT_RG_ACL_DEL,
	RT_RG_END
};

const struct rtcall *rt_rg_call(enum rg_call c);

/* As rt_enc, rt_do_get and rt_do_set. */
void rt_enc_rg(uint8_t *buf, enum rg_call c);
int rt_do_rg_get(const struct rtio *io, enum rg_call c, uint8_t *buf);
int rt_do_rg_set(const struct rtio_rw *io, enum rg_call c, const uint8_t *buf);
/* An 'r' call: the buffer goes in and comes back (an index out). */
int rt_do_rg(const struct rtio_rw *io, enum rg_call c, uint8_t *buf);

/* RG learns the MACs of every port but the CPU's in software: at init
 * it sets the switch's own learning limit to 0 with trap to CPU on
 * them, turns the switch's ageing off on every port, ages its LUT
 * copy itself and flushes a port's learned MACs on link down. The
 * switch's rtk_l2_* learning, ageing and flush sets would change the
 * table behind RG's copy (rg_db), so odi makes none; a port's limit
 * goes through rtk_rg_softwareSourceAddrLearningLimit_set, as pf_rg's
 * pf_rtl96xx_SetMacLearnLimit sends OMCI's. The 12-byte buffer:
 * rtk_rg_saLearningLimitInfo_t (the limit @0, -1 = none; the action
 * @4, which RG takes only as drop) and the RG port index @8. */
enum { RT_RG_SA_UNLIMITED = -1 };
enum { RT_RG_SA_DROP = 2 }; /* rtk_rg_sa_learning_exceed_action_t */
void rt_enc_rg_salimit_set(uint8_t *buf, int port, int32_t limit);
void rt_enc_rg_salimit_get(uint8_t *buf, int port);
void rt_dec_rg_salimit(const uint8_t *buf, int32_t *limit, uint32_t *action);

/* rtk_rg_initParams_t, 156 bytes (libmib Init_rg_api, 2IY3 3714c..):
 * word 0 holds big-endian bitfields, then five VLAN ids, then 33
 * kernel callback pointers that userland leaves 0. */
struct rt_rg_init {
	uint32_t igmp_snooping;     /* bits 31:30 */
	uint32_t mac_based_tag;     /* bit 29 */
	uint32_t wan_gpon_mode;     /* bit 28 */
	uint32_t ivl_multicast;     /* bit 27 */
	uint32_t fwd_vlan_cpu;      /* @0x04 */
	uint32_t fwd_vlan_cpu_svlan; /* @0x08 */
	uint32_t fwd_vlan_proto_block; /* @0x0c */
	uint32_t fwd_vlan_bind_internet; /* @0x10 */
	uint32_t fwd_vlan_bind_other; /* @0x14 */
};
void rt_enc_rg_init(uint8_t *buf, const struct rt_rg_init *p);
void rt_dec_rg_init(const uint8_t *buf, struct rt_rg_init *p);

/* The VLANs odi init gives RG (stock's MIB defaults, dp_rg.c), and the
 * one stock's LAN interface sits on. With MAC-based tag decision on,
 * rtk_rg_lanInterface_add refuses (RT_ERR_RG_VLAN_USED_BY_SYSTEM) the
 * CPU, CPU SVLAN, protocol-block and bind-internet VLANs and the bind
 * range from bind-other to bind-other + DEFAULT_BIND_LAN_OFFSET, which
 * is 5 on a kernel without RG's WLAN0 support (the 2IY3's pf_rg.ko
 * uses the 28-byte rtk_rg_cvlan_info_t that has no WLAN0 fields). */
enum {
	RT_RG_VLAN_PROTO_BLOCK = 4000,
	RT_RG_VLAN_CPU = 4001,
	RT_RG_VLAN_CPU_SVLAN = 4002,
	RT_RG_VLAN_BIND_INTERNET = 4005,
	RT_RG_LAN_VLAN = 4009,
	RT_RG_VLAN_BIND_OTHER = 4012,
	RT_RG_BIND_LAN_OFFSET = 5
};

/* rtk_rg_lanIntfConf_t, 72 bytes (libmib Init_RG_ELan, 2IY3 36778..),
 * then the interface index in and out @0x48: 76 on the wire. */
struct rt_rg_lan {
	uint32_t ip_version; /* 0 v4, 1 v6, 2 both */
	uint8_t gmac[6];     /* @0x04 */
	uint32_t ip, mask;   /* @0x0c, @0x10, host order */
	uint8_t ipv6[16];    /* @0x14 */
	uint32_t ipv6_prefix; /* @0x24 */
	uint32_t port_mask, untag_mask; /* @0x28, @0x2c */
	uint32_t vlan;       /* @0x30 */
	uint32_t vlan_pri_enable; /* @0x34 */
	int32_t vlan_pri;    /* @0x38 */
	uint32_t mtu;        /* @0x3c */
	uint32_t ivl;        /* @0x40 */
	uint32_t replace_subnet; /* @0x44 */
};
#define RT_RG_LAN_CONF 72
void rt_enc_rg_lan(uint8_t *buf, const struct rt_rg_lan *c, int32_t idx);
void rt_dec_rg_lan(const uint8_t *conf, struct rt_rg_lan *c); /* conf: the 72 bytes */
int32_t rt_dec_rg_lan_idx(const uint8_t *buf);
/* rtk_rg_intfInfo_find: the interface index in and out @0x188; a LAN
 * interface's rtk_rg_lanIntfConf_t is at @0x24 (libmib RG_reset_LAN,
 * 2IY3 36e18: memcpy(conf, info + 36, 72)). rtk_rg_intfInfo_t is
 * intf_name[32], int is_wan @0x20, then a union of the LAN conf and the
 * WAN info, whose rtk_rg_wanIntfConf_t starts with wan_type @0x24 and
 * gmac @0x28: a WAN interface's @0x24 is not a LAN conf. */
#define RT_RG_INTF_IS_WAN 0x20
#define RT_RG_INTF_LANCONF 0x24
int rt_dec_rg_intf_is_wan(const uint8_t *buf);
/* rtk_rg_wan_type_t: wan_type @0x24 and gmac @0x28 of a WAN interface. */
void rt_dec_rg_wan(const uint8_t *buf, uint32_t *type, uint8_t mac[6]);
extern const char *const rt_wan_type_names[8];
/* `odi probe` walks at most this many interfaces */
#define RT_RG_MAX_INTF 8
void rt_enc_rg_intf_find(uint8_t *buf, int32_t idx);
int32_t rt_dec_rg_intf_idx(const uint8_t *buf);
/* rtk_rg_interface_del(idx): the index, 4 bytes, by setsockopt. */
void rt_enc_rg_intf_del(uint8_t *buf, int32_t idx);
/* rtk_rg_cvlan_del(vid): the VID, 4 bytes, by setsockopt. */
void rt_enc_rg_cvlan_del(uint8_t *buf, int vid);
/* RT_ERR_RG_VLAN_USED_BY_CVLAN: rtk_rg_lanInterface_add on a VLAN that
 * rtk_rg_cvlan_add has written, as pf_rg.ko writes nearly every VID once
 * the OLT has given it rules. */
#define RT_RG_ERR_USED_BY_CVLAN 0x1005e
/* rtk_rg_cvlan_get on a VLAN that is not there (2IY3 kernel 801dd8c4) */
#define RT_RG_ERR_NO_VLAN 0x100a6
/* rtk_rg_gatewayServicePortRegister_add: 12-byte struct (valid @0,
 * u16 port @4, type @8), then the index out @0xc. */
void rt_enc_rg_gwsvc(uint8_t *buf, unsigned port, uint32_t type);

/* rtk_rg_aclFilterAndQos_t, 416 bytes, then the index @0x1a0: the
 * fields stock's control-packet rules use. The offsets and the
 * filter_fields bits are where diag's `rg set acl-filter` handlers
 * store them (rtdrv.c). */
#define RT_ACL_F_INGRESS_PORT 0x1u        /* low word (@4) */
#define RT_ACL_F_ETHERTYPE 0x8u
#define RT_ACL_F_DMAC 0x80u
#define RT_ACL_F_TCP 0x200u
#define RT_ACL_F_UDP 0x400u
#define RT_ACL_F_SPORT 0x8000u
#define RT_ACL_F_DPORT 0x10000u
/* high word (@0): filter_fields bits 32 and up */
#define RT_ACL_FH_DIP6 0x10u        /* bit 36 INGRESS_IPV6_DIP */
#define RT_ACL_FH_IPV4_TAGIF 0x40u  /* bit 38 */
#define RT_ACL_FH_IPV6_TAGIF 0x80u  /* bit 39 */
#define RT_ACL_FH_ICMPV6 0x100u     /* bit 40 INGRESS_L4_ICMPV6: ICMPv6 only */
enum { RT_ACL_DROP, RT_ACL_PERMIT, RT_ACL_TRAP, RT_ACL_QOS, RT_ACL_TRAP_TO_PS };
#define RT_ACL_QOS_SHARE_METER 0x20u
#define RT_ACL_QOS_PRIORITY 0x80u
struct rt_rg_acl {
	uint32_t fields_hi, fields_lo; /* @0x0, @0x4 */
	uint32_t weight;               /* @0xc */
	uint32_t port_mask;            /* @0x10 */
	uint32_t ethertype;            /* @0x34 */
	uint8_t dmac[6];               /* @0x6a */
	uint16_t sport_lo, sport_hi;   /* @0xc0, @0xc2 */
	uint16_t dport_lo, dport_hi;   /* @0xc4, @0xc6 */
	uint8_t dip6[16];              /* @0xf6 */
	uint16_t ipv4_tagif, ipv6_tagif; /* @0x10c, @0x10e */
	uint8_t dmac_mask[6];          /* @0x11a */
	uint32_t ethertype_mask;       /* @0x124 */
	uint8_t dip6_mask[16];         /* @0x140 */
	uint32_t action;               /* @0x154 */
	uint32_t qos_actions;          /* @0x158 */
	uint8_t share_meter;           /* @0x160 */
	uint8_t priority;              /* @0x163 */
};
#define RT_RG_ACL_IDX 0x1a0
void rt_enc_rg_acl(uint8_t *buf, const struct rt_rg_acl *a);
/* rtk_rg_aclFilterAndQos_find: the rule at index idx or the next valid
 * one after it; the index it found comes back @0x1a0 (diag's `rg get
 * acl-filter entry` compares it with the one it asked for). */
void rt_enc_rg_acl_find(uint8_t *buf, int32_t idx);
void rt_dec_rg_acl(const uint8_t *buf, struct rt_rg_acl *a);
int32_t rt_dec_rg_acl_idx(const uint8_t *buf);
void rt_enc_rg_meter(uint8_t *buf, uint32_t idx, uint32_t rate, uint32_t ifg);

/* Add ports to a VLAN RG has, the rest as it is, as pf_rg.ko's
 * omci_MaintainVlanTable does: rtk_rg_cvlan_get, then _add. */
int rt_rg_cvlan_join(const struct rtio_rw *io, int vid, uint32_t ports);

/* The index after got in a find walk (each find answers the first entry
 * at or after the index asked): 1 and *idx = got + 1, or 0 when got is
 * INT32_MAX, the last index there can be (no signed overflow). Every
 * `got + 1` walk goes through it. */
int rt_walk_next(int32_t got, int32_t *idx);

#endif
