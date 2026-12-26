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

/* The most MACs the switch learns on a port, from
 * rtk_switch_deviceInfo_get; a larger count is refused. */
uint32_t rtk_dec_learn_max(const uint8_t *devinfo);
/* The count, and what happens to a frame from a MAC beyond it. */
enum { RTK_LEARN_FORWARD, RTK_LEARN_DROP };
void rtk_enc_l2_limit_set(uint8_t *buf, int port, uint32_t count);
void rtk_enc_l2_limact_set(uint8_t *buf, int port, uint32_t action);

/* Whether a port's frames go through the ingress ACL. */
void rtk_enc_acl_state_set(uint8_t *buf, int port, int on);
/* The template of RTK_RULE_VLAN. */
void rtk_enc_acl_tmpl_set(uint8_t *buf);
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
