/* rtk_switch.h */
#include "rtk_switch.h"

#include <string.h>

#include "../src/rtdrv.h"

struct rtk_switch rtk_sw;

void rtk_sw_init(enum rtk_sw_chip chip)
{
	/* rtk_acl_init's, and 1 by pf_rtk's init */
	static const uint8_t boot[8][8] = {
		{ 0x02, 0x03, 0x04, 0x0b, 0x06, 0x07, 0x08, 0x09 },
		{ 0x02, 0x03, 0x04, 0x06, 0x07, 0x08, 0x0a, 0x0c },
		{ 0x3e, 0x3f, 0x40, 0x41, 0x42, 0x43, 0x44, 0x45 },
		{ 0x46, 0x47, 0x48, 0x49, 0x4a, 0x4b, 0x4c, 0x4d },
		{ 0x0f, 0x10, 0x12, 0x13, 0x14, 0x2f, 0x37, 0x4d },
		{ 0x1e, 0x1f, 0x20, 0x21, 0x22, 0x23, 0x24, 0x25 },
		{ 0x27, 0x28, 0x29, 0x2a, 0x2b, 0x2c, 0x2d, 0x2e },
		{ 0x3a, 0x3b, 0x38, 0x39, 0x02, 0x03, 0x04, 0x2f },
	};
	/* rtk_switch_system_init's 2 and 3, and selectors 11..14 */
	static const uint8_t sys[2][8] = { { 2, 3, 4, 0x12, 0x13, 9, 0xa, 0x4d },
					   { 6, 7, 8, 0x49, 0x4a, 0x4b, 0x4c, 0x4d } };
	static const uint8_t at[4] = { 44, 42, 40, 38 };
	const uint32_t whole = chip == RTK_SW_PORT1;
	int i, k;

	memset(&rtk_sw, 0, sizeof(rtk_sw));
	for (i = 0; i < 8; i++)
		for (k = 0; k < 8; k++)
			rtk_sw.tmpl[i][k] = whole && (i == 2 || i == 3) ? sys[i - 2][k] : boot[i][k];
	for (i = 0; i < 4 && whole; i++) {
		rtk_sw.sel[11 + i][0] = 1;
		rtk_sw.sel[11 + i][1] = at[i];
	}
	/* the CPU port's (3) is one of the calls that chip never gets to */
	for (i = 0; i < 3; i++)
		rtk_sw.flood[i] = whole ? 0x7 : 0xd;
	rtk_sw.aclon[0] = rtk_sw.aclon[2] = 1;
	rtk_sw.aclon[1] = rtk_sw.aclon[3] = whole;
	rtk_sw.limit = RTK_SW_LEARN_MAX;
}

int rtk_sw_tmpl_has(uint32_t t, uint32_t type)
{
	uint32_t i, k, n = type == 1 ? 3 : 1; /* the DMAC is fields 2..4 */

	for (k = 0; k < n; k++) {
		for (i = 0; i < 8 && rtk_sw.tmpl[t][i] != (type == 1 ? 2 + k : type); i++)
			;
		if (i == 8)
			return 0;
	}
	return 1;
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
	for (i = 0; i < a->nf; i++)
		if (!rtk_sw_tmpl_has(t, rt_be32(a->f[i])))
			return -1;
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

/* The kernel's types: 1 unicast, 2 broadcast; 0, 3 and 4, multicast, are one
 * register. */
static uint32_t *flood_mask(const uint8_t *b)
{
	uint32_t t = rt_be32(b + 0x3c);

	return &rtk_sw.flood[t == 1 || t == 2 ? t - 1 : 2];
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
	case 10221:
		i = rt_be32(b + 0x24);
		if (i >= 16 || rt_be32(b + 0x28) > 1) {
			*rc = 12;
		} else {
			rtk_sw.sel[i][0] = rt_be32(b + 0x28);
			rtk_sw.sel[i][1] = rt_be32(b + 0x2c);
		}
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
	case 10833: *flood_mask(b) = rt_be32(b + 0x44); break;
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
	case 10219:
		for (i = 0; i < 8 && rt_be32(b) < 8; i++)
			rt_put32(b + 4 + 4 * (size_t)i, rtk_sw.tmpl[rt_be32(b)][i]);
		break;
	case 10220:
		i = rt_be32(b + 0x24);
		rt_put32(b + 0x28, i < 16 ? rtk_sw.sel[i][0] : 0);
		rt_put32(b + 0x2c, i < 16 ? rtk_sw.sel[i][1] : 0);
		break;
	case 10834: rt_put32(b + 0x44, *flood_mask(b)); break;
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
