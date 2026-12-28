/* The part of the switch dp_rtk.c drives, as the 2C3's kernel does it, read
 * from its code: the ingress ACL, the LAN port's learning limit, what
 * becomes of multicast it does not know. For fake_rtk.c and unit_rtk.c. */
#ifndef ODI_RTK_SWITCH_H
#define ODI_RTK_SWITCH_H

#include <stdint.h>

#define RTK_SW_ACLS 96
#define RTK_SW_LEARN_MAX 1088

struct rtk_sw_entry {
	uint8_t e[256];
	uint8_t f[8][40];
	unsigned nf;
};
struct rtk_switch {
	struct rtk_sw_entry acl[RTK_SW_ACLS];
	struct rtk_sw_entry add; /* the fields added so far, the list at list */
	uint32_t list;
	uint32_t tmpl[8][8];
	uint32_t sel[16][2]; /* a field selector's mode (1 raw) and offset */
	uint32_t flood[3];   /* the ports of each flood mask: unicast, broadcast, multicast */
	uint32_t aclon[4];
	uint32_t limit, limact;
	uint32_t miss[4][5], trap[2];
};
extern struct rtk_switch rtk_sw;

/* As the 2C3's kernel and pf_rtk leave it, but for their ACL entries: on a
 * chip without a port 1, where rtk_switch_system_init ends at its second call
 * (what was read from a stick), and on one where it runs whole. */
enum rtk_sw_chip { RTK_SW_NO_PORT1, RTK_SW_PORT1 };
void rtk_sw_init(enum rtk_sw_chip chip);
/* Whether the template holds the field, as both the add and a frame need. */
int rtk_sw_tmpl_has(uint32_t t, uint32_t type);
/* A set or get by its option: 1 with the kernel's answer in *rc, or 0 when it
 * is none of these. */
int rtk_sw_set(int opt, const uint8_t *b, int *rc);
int rtk_sw_get(int opt, uint8_t *b, int *rc);

#endif
