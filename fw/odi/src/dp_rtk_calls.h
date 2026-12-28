/* The calls dp_rtk.c makes besides rtdrv.h's: rtk_* wrappers of the 2C3's
 * librtk.so, through the transport and by the rules of rtdrv.h. The
 * kernel with pf_rtk has no RG: an rtk_rg_* call answers -1 (EPERM). */
#ifndef ODI_DP_RTK_CALLS_H
#define ODI_DP_RTK_CALLS_H

#include "rtdrv.h"

enum rtk_call {
	/* gets */
	RTK_ACL_TMPL_GET,
	RTK_ACL_SEL_GET,
	RTK_L2_FLOOD_GET,
	/* sets */
	RTK_L2_LIMIT_SET,
	RTK_L2_LIMACT_SET,
	RTK_L2_FLOOD_SET,
	RTK_ACL_STATE_SET,
	RTK_ACL_TMPL_SET,
	RTK_ACL_SEL_SET,
	RTK_IGMP_TRAP_SET,
	RTK_MLD_TRAP_SET,
	RTK_NCALLS
};
extern const struct rtcall rtk_calls[RTK_NCALLS];
int rtk_do_get(const struct rtio *io, enum rtk_call c, uint8_t *buf);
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

/* An ACL template: the 8 fields its rules can read; and a field selector:
 * with raw 1 a field of 16 bits of the frame, off bytes from its start, else
 * the hardware's own. The sets answer an index or offset they refuse. */
#define RTK_ACL_TMPLS 8
#define RTK_ACL_SELS 16
#define RTK_TMPL_FIELDS 8
struct rtk_acl_sel {
	uint32_t raw, off;
};
int rtk_acl_tmpl_get(const struct rtio *io, uint32_t t, uint32_t f[RTK_TMPL_FIELDS]);
int rtk_acl_sel_get(const struct rtio *io, uint32_t n, struct rtk_acl_sel *s);

/* The ports a frame goes to whose destination the switch does not know. The
 * kernel holds three masks: unicast's, broadcast's, and one for the multicast
 * types (0, 3 and 4: 80123174). */
int rtk_l2_flood_get(const struct rtio *io, int type, uint32_t *ports);
void rtk_enc_l2_flood_set(uint8_t *buf, int type, uint32_t ports);

/* Types of rtk_l2_portLookupMissAction_set beside rtdrv.h's IPv4 one: the
 * kernel's 1 is unicast and 2, broadcast, it refuses. */
enum { RTK_LMISS_UC = 1, RTK_LMISS_BC = 2, RTK_LMISS_L2MC = 3, RTK_LMISS_IP6MC = 4 };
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
/* Whether the template and the selectors a rule of this kind reads the frame
 * through are as it needs: 0, 1 (why: what is missing), or -1 not read. */
int rtk_rule_reads(const struct rtio *io, enum rtk_rule_kind kind, char *why, size_t cap);
/* Make them so, for ARP: MAC's template is not odi's to write. 0 they were, 1
 * set and read back (why: what was missing), -1 failed (why). */
int rtk_rule_ready(const struct rtio_rw *io, enum rtk_rule_kind kind, char *why, size_t cap);
/* Add the rule at index, after rtk_rule_ready: each field, then the entry. As rt_do_*. */
int rtk_rule_add(const struct rtio_rw *io, uint32_t index, const struct rtk_rule *r);
/* 1 if an entry read (rt_dec_acl) is a rule of this kind, else 0: the get
 * does not return the fields. */
int rtk_rule_is(const struct rt_acl_entry *a, enum rtk_rule_kind kind);
int rtk_rule_del(const struct rtio_rw *io, uint32_t index);

#endif
