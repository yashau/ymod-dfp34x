/* pf_rtk's part of the fake hardware (fake_dp.h): the switch as the 2C3's
 * kernel and pf_rtk.ko drive it (rtk_switch.h). It has no RG. */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../src/dp_rtk_calls.h"
#include "../src/util.h"
#include "fake_dp.h"
#include "fake_hw.h"
#include "rtk_switch.h"

/* The ladder's rule and the management trap in the switch's ACL (dp_rtk.c) */
#define SLOT_LADDER 0
#define SLOT_MAC 2

/* pf_rtk's own calls after the shared ones (fake_dp.h) */
#define ENG(k) ((int)RT_NCALLS + (int)(k))

const int fake_dp_ncalls = ENG(RTK_NCALLS);
const uint32_t fake_dp_learn_max = RTK_SW_LEARN_MAX;

static int trap_readded; /* br0's MAC has its rule again, by this process */

const struct rtcall *fake_dp_call(int k)
{
	return &rtk_calls[k - RT_NCALLS];
}

/* What odi writes to the switch outlives the process, as in the chip, until
 * the run directory goes (a reboot): $ODI_RUN_DIR/fake-switch. */
static int sw_loaded;

static int sw_path(char *p, size_t cap)
{
	const char *d = getenv("ODI_RUN_DIR");

	if (!d)
		return -1;
	snprintf(p, cap, "%s/fake-switch", d);
	return 0;
}

static void sw_load(void)
{
	/* the kernel's */
	static const uint8_t used[] = { 1, 3 };
	char p[512];
	unsigned i;
	FILE *f;

	if (sw_loaded)
		return;
	sw_loaded = 1;
	rtk_sw_init(RTK_SW_NO_PORT1);
	for (i = 0; i < sizeof(used); i++) {
		rt_put32(rtk_sw.acl[used[i]].e, (uint32_t)used[i] << 16);
		rt_put32(rtk_sw.acl[used[i]].e + 0xfc, 1);
	}
	if (sw_path(p, sizeof(p)) || !(f = fopen(p, "rb")))
		return;
	if (fread(&rtk_sw, sizeof(rtk_sw), 1, f) != 1)
		abort();
	fclose(f);
}

/* Whole or not at all: odi init's trial guard reads it meanwhile. */
static void sw_save(void)
{
	char p[512];

	if (!sw_path(p, sizeof(p)))
		atomic_write(p, (const char *)&rtk_sw, sizeof(rtk_sw));
}

/* $FAKE_ACL_GONE: what odi added does not stay. */
static void acl_gone(uint8_t *b)
{
	unsigned idx = rt_be32(b + RT_ACL_ENTRY) >> 16;

	if (idx == SLOT_MAC || idx > 8)
		memset(b + RT_ACL_ENTRY + 2, 0, 254);
}

/* pf_rtk leaves the switch's VLANs alone: every VLAN get reads 0. br0's MAC
 * is its static L2 entry on the CPU port ($FAKE_L2_GONE: none). */
int fake_dp_get(int k, uint8_t *b, int *rc)
{
	const char *lim = getenv("FAKE_L2_LIMIT");

	sw_load();
	if (rtk_sw_get(fake_call(k)->opt, b, rc)) {
		if (k == RT_ACL_ENTRY_GET && getenv("FAKE_ACL_GONE"))
			acl_gone(b);
		if (k == RT_L2_LIMIT_GET && lim)
			rt_put32(b + 0x2c, (uint32_t)str_num(lim, 0, 65535));
		if (k == RT_L2_LIMACT_GET && lim)
			rt_put32(b + 0x30, RTK_LEARN_DROP);
		return 1;
	}
	*rc = 0;
	switch (k) {
	case RT_L2_AGING_GET: rt_put32(b + 0x38, 3000); break;
	case RT_L2_FLUSH_GET: rt_put32(b, 1); break;
	case RT_L2_ADDR_GET:
		if (getenv("FAKE_L2_GONE"))
			*rc = -ENOENT;
		rt_put32(b + RT_L2_UCAST + 0x14, RT_PORT_CPU);
		break;
	default: return 0;
	}
	return 1;
}

/* $FAKE_ACL_ADD_FAILS=<n>: the first n entry adds fail; $FAKE_ACL_ADD_LOST=<n>:
 * they succeed, and the entries are not there. */
int fake_dp_set(int k, const uint8_t *b)
{
	const char *fails = getenv("FAKE_ACL_ADD_FAILS"), *lost = getenv("FAKE_ACL_ADD_LOST");
	static int adds;
	int rc;

	sw_load();
	if (k == RT_ACL_ENTRY_ADD && fails && ++adds <= str_num(fails, 0, 1000))
		return 0x1003;
	if (k == RT_ACL_ENTRY_ADD && lost && ++adds <= str_num(lost, 0, 1000))
		return 0;
	if (!rtk_sw_set(fake_call(k)->opt, b, &rc))
		return 0;
	switch (k) {
	case ENG(RTK_ACL_TMPL_SET): fake_log("acl template %u set", rt_be32(b)); break;
	case ENG(RTK_ACL_SEL_SET):
		fake_log("acl selector %u raw %u", rt_be32(b + 0x24), rt_be32(b + 0x2c));
		break;
	case RT_ACL_FIELD_ADD:
		fake_log("acl field type 0x%x word 0x%x", rt_be32(b + RT_ACL_FIELD),
			 rt_be32(b + RT_ACL_FIELD + 4));
		break;
	case RT_ACL_ENTRY_ADD:
		fake_log("acl add %u template %u ports 0x%x act %u",
			 rt_be32(b + RT_ACL_ENTRY) >> 16, b[RT_ACL_ENTRY + 0x49],
			 rt_be32(b + RT_ACL_ENTRY + 0x84), rt_be32(b + RT_ACL_ENTRY + 0xd0));
		trap_readded |= rt_be32(b + RT_ACL_ENTRY) >> 16 == SLOT_MAC;
		break;
	case RT_ACL_ENTRY_DEL: fake_log("acl del %u", rt_be32(b + 0x158)); break;
	case ENG(RTK_L2_LIMIT_SET): fake_log("learn limit %u", rt_be32(b + 0x2c)); break;
	case ENG(RTK_L2_LIMACT_SET): fake_log("learn action %u", rt_be32(b + 0x30)); break;
	case ENG(RTK_ACL_STATE_SET):
		fake_log("acl port %u %u", rt_be32(b + 0x15c), rt_be32(b + 0x164));
		break;
	case ENG(RTK_IGMP_TRAP_SET): fake_log("igmp trap %u", rt_be32(b + 8)); break;
	case ENG(RTK_MLD_TRAP_SET): fake_log("mld trap %u", rt_be32(b + 8)); break;
	default: break;
	}
	sw_save();
	return rc;
}

void fake_dp_done(int k, const uint8_t *b)
{
	(void)k;
	(void)b;
}

int fake_dp_target(int k, const uint8_t *b, char *key, size_t cap)
{
	(void)b;
	if (k != ENG(RTK_L2_LIMIT_SET) && k != ENG(RTK_L2_LIMACT_SET))
		return 0;
	snprintf(key, cap, "rt%d", k);
	return 1;
}

void fake_dp_insmod(const char *path)
{
	(void)path;
}

void fake_dp_reset(void)
{
	sw_loaded = trap_readded = 0;
}

uint32_t fake_dp_pvid(void)
{
	return 0;
}

int fake_dp_mgmt(const char *m, int storm_off)
{
	if (!strcmp(m, "trap"))
		return trap_readded;
	if (!strcmp(m, "acl"))
		return rt_be32(rtk_sw.acl[SLOT_LADDER].e + 0xfc) != 0;
	return !strcmp(m, "meters") && storm_off;
}
