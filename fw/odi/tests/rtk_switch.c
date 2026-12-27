/* rtk_switch.h */
#include "rtk_switch.h"

#include <string.h>

#include "../src/rtdrv.h"

struct rtk_switch rtk_sw;

void rtk_sw_init(void)
{
	static const uint32_t t2[8] = { 2, 3, 4, 0x12, 0x13, 9, 0xa, 0x4d };
	static const uint32_t t3[8] = { 6, 7, 8, 0x49, 0x4a, 0x4b, 0x4c, 0x4d };
	int i;

	memset(&rtk_sw, 0, sizeof(rtk_sw));
	memcpy(rtk_sw.tmpl[2], t2, sizeof(t2));
	memcpy(rtk_sw.tmpl[3], t3, sizeof(t3));
	for (i = 0; i < 4; i++)
		rtk_sw.aclon[i] = 1;
	rtk_sw.limit = RTK_SW_LEARN_MAX;
}

static int tmpl_has(uint32_t t, uint32_t type)
{
	int i;

	for (i = 0; i < 8; i++)
		if (rtk_sw.tmpl[t][i] == type)
			return 1;
	return 0;
}

static int acl_add(const uint8_t *e)
{
	uint32_t idx = rt_be32(e) >> 16, t = rt_be32(e + 0x48) >> 16, act = rt_be32(e + 0xd0);
	struct rtk_sw_entry *a = &rtk_sw.add;
	unsigned i;

	/* the kernel's fields are those of the list the entry points to */
	if (rt_be32(e + 4) != rtk_sw.list)
		a->nf = 0;
	rtk_sw.list = 0;
	if (idx >= RTK_SW_ACLS || t > 6)
		return 12;
	for (i = 0; i < a->nf; i++) {
		uint32_t type = rt_be32(a->f[i]);

		if (type == 1 ? !tmpl_has(t, 2) || !tmpl_has(t, 3) || !tmpl_has(t, 4)
			      : !tmpl_has(t, type))
			return -1;
	}
	if (rt_be32(e + 0x98) && (act < 1 || act > 5))
		return 13;
	memcpy(a->e, e, 256);
	rtk_sw.acl[idx] = *a;
	return 0;
}

static int field_add(const uint8_t *b)
{
	void *back;

	if (rt_be32(b + 0x34) != rtk_sw.list || !rtk_sw.list) {
		rtk_sw.add.nf = 0;
		rtk_sw.list = 0x83000000u;
	}
	if (rtk_sw.add.nf >= 8)
		return -1;
	memcpy(rtk_sw.add.f[rtk_sw.add.nf++], b + 0x130, 40);
	/* the kernel writes the list back through the set's pointer */
	memcpy((void *)&back, (const void *)&b, sizeof(back));
	rt_put32((uint8_t *)back + 0x34, rtk_sw.list);
	return 0;
}

int rtk_sw_set(int opt, const uint8_t *b, int *rc)
{
	uint32_t i;

	*rc = 0;
	switch (opt) {
	case 10220:
		if (rt_be32(b) > 6)
			*rc = 12;
		else
			for (i = 0; i < 8; i++)
				rtk_sw.tmpl[rt_be32(b)][i] = rt_be32(b + 4 + 4 * (size_t)i);
		break;
	case 10222: *rc = field_add(b); break;
	case 10223: *rc = acl_add(b + 0x30); break;
	case 10224:
		if (rt_be32(b + 0x158) >= RTK_SW_ACLS)
			*rc = 12;
		else
			memset(&rtk_sw.acl[rt_be32(b + 0x158)], 0, sizeof(rtk_sw.acl[0]));
		break;
	case 10227: rtk_sw.aclon[rt_be32(b + 0x15c)] = rt_be32(b + 0x164); break;
	case 10827:
		if (rt_be32(b + 0x34) || rt_be32(b + 0x2c) > RTK_SW_LEARN_MAX)
			*rc = 1;
		else
			rtk_sw.limit = rt_be32(b + 0x2c);
		break;
	case 10828:
		if (rt_be32(b + 0x34))
			*rc = 1;
		else
			rtk_sw.limact = rt_be32(b + 0x30);
		break;
	case 10832: rtk_sw.miss[rt_be32(b + 0x34)][rt_be32(b + 0x3c)] = rt_be32(b + 0x40); break;
	case 12221:
	case 12222: rtk_sw.trap[opt - 12221] = rt_be32(b + 8); break;
	default: return 0;
	}
	return 1;
}

int rtk_sw_get(int opt, uint8_t *b, int *rc)
{
	uint32_t i;

	*rc = 0;
	switch (opt) {
	case 10221:
		i = rt_be32(b + 0x30) >> 16;
		if (i >= RTK_SW_ACLS) {
			*rc = 12;
			break;
		}
		memcpy(b + 0x30, rtk_sw.acl[i].e, 256);
		rt_put32(b + 0x34, 0);
		break;
	case 10223: rt_put32(b + 0x164, rtk_sw.aclon[rt_be32(b + 0x15c)]); break;
	case 10828: rt_put32(b + 0x2c, rtk_sw.limit); break;
	case 10829: rt_put32(b + 0x30, rtk_sw.limact); break;
	default: return 0;
	}
	return 1;
}
