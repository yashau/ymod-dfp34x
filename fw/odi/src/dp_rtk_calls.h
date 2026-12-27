/* The calls dp_rtk.c makes besides rtdrv.h's: rtk_* wrappers of the 2C3's
 * librtk.so, through the transport and by the rules of rtdrv.h. The
 * kernel with pf_rtk has no RG: an rtk_rg_* call answers -1 (EPERM). */
#ifndef ODI_DP_RTK_CALLS_H
#define ODI_DP_RTK_CALLS_H

#include "rtdrv.h"

enum rtk_call {
	RTK_L2_LIMIT_SET,
	RTK_L2_LIMACT_SET,
	RTK_ACL_STATE_SET,
	RTK_ACL_TMPL_SET,
	RTK_IGMP_TRAP_SET,
	RTK_MLD_TRAP_SET,
	RTK_NCALLS
};
extern const struct rtcall rtk_calls[RTK_NCALLS];
int rtk_do_set(const struct rtio_rw *io, enum rtk_call c, const uint8_t *buf);

/* Which of the LAN port's MAC settings are forced, a bit each: 0 none, 0xfff
 * all. rtk_port_macForceAbilityState_get answers 1 for any. */
#define RTK_LAN_FORCE_REG 0xbb0001b4u
#define RTK_LAN_FORCE_LINK 0x10u

/* The count (more than rt_dec_devinfo_learn_max is refused), and what happens to a frame from a MAC beyond it. */
enum { RTK_LEARN_FORWARD, RTK_LEARN_DROP };
void rtk_enc_l2_limit_set(uint8_t *buf, int port, uint32_t count);
void rtk_enc_l2_limact_set(uint8_t *buf, int port, uint32_t action);

/* Whether a port's frames go through the ingress ACL. */
void rtk_enc_acl_state_set(uint8_t *buf, int port, int on);
/* The template of RTK_RULE_VLAN. */
void rtk_enc_acl_tmpl_set(uint8_t *buf);
/* Types of rtk_l2_portLookupMissAction_set beside rtdrv.h's IPv4 one: the
 * kernel's 1 is unicast and 2, broadcast, it refuses. */
enum { RTK_LMISS_L2MC = 3, RTK_LMISS_IP6MC = 4 };
/* RTK_IGMP_TRAP_SET, RTK_MLD_TRAP_SET. */
void rtk_enc_mc_trap_set(uint8_t *buf, enum rtk_call c, int on);

/* An ingress ACL rule: frames from the LAN port to the CPU (the buffer:
 * rtdrv.h, RT_ACL_ENTRY). */
enum rtk_rule_kind {
	RTK_RULE_MAC,  /* to mac, tagged or not */
	RTK_RULE_VLAN, /* ARP for ip, tagged with vid */
	RTK_RULE_ARP,  /* ARP for ip, untagged */
	RTK_NRULE
};
struct rtk_rule {
	enum rtk_rule_kind kind;
	unsigned char mac[6];
	uint32_t vid;
	uint32_t ip; /* host order */
};
/* Add the rule at index: each field, then the entry. As rt_do_*. */
int rtk_rule_add(const struct rtio_rw *io, uint32_t index, const struct rtk_rule *r);
/* 1 if an entry read (rt_dec_acl) is a rule of this kind, else 0: the get
 * does not return the fields. */
int rtk_rule_is(const struct rt_acl_entry *a, enum rtk_rule_kind kind);
int rtk_rule_del(const struct rtio_rw *io, uint32_t index);

#endif
