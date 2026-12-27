/* RG's part of the fake hardware (fake_dp.h): pf_rg.ko's interface, ACL and
 * VLAN tables behind the 2IY3's rtk_rg_* calls, and the switch as RG leaves
 * it. */
#include "fake_rg.h"

#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "../src/cfg.h"
#include "../src/dp_rg_calls.h"
#include "../src/pin.h"
#include "../src/util.h"
#include "fake_dp.h"
#include "fake_hw.h"

#define FAKE_RG_INTF 8 /* LAN interface indices the fake hands out */
/* switch ACL entries; 0..3 and 94..95 hold RG's rules. On a 2IY3 odi's
 * highest-free walk picked 93: 96 entries with the top two in use is
 * an inference from that, not read from a stick */
#define FAKE_ACLS 96

struct fake_rg fake_rg;

/* What only the calls below change. */
static struct {
	/* RG's LAN interfaces (rgif_*) */
	struct {
		int valid;
		uint8_t conf[RT_RG_LAN_CONF];
	} rgif[FAKE_RG_INTF];
	unsigned calls[RT_RG_END]; /* of each wrapper ($FAKE_RG_FAIL=<call>@<n>) */
	int acls;               /* RG ACLs added; the next one's index is acls + 2 */
	int dead[FAKE_MAXSETS]; /* that set's RG ACL was deleted (rtk_rg_aclFilterAndQos_del) */
	int v4009_set;
	uint32_t v4009_member, v4009_untag;
	int meter_set[32];
	uint32_t meter[32];
	int acl_adds;     /* RG ACL adds, for $FAKE_ACL_ADD_FAILS */
	int trap_readded; /* an RG ACL add with the trap's fields worked */
	/* the switch's ACL entries (rtk_acl_igrRuleEntry_add/_del) */
	struct {
		int valid;
		uint8_t entry[256];
		uint8_t field[40]; /* the entry add's one field (@0x130) */
	} hwacl[FAKE_ACLS];
} rg;

const int fake_dp_ncalls = RT_RG_END;
const uint32_t fake_dp_learn_max = 2048;

const struct rtcall *fake_dp_call(int k)
{
	return rt_rg_call((enum rg_call)k);
}

/* $FAKE_RG_FAIL=<wrapper name> fails every call of that RG wrapper;
 * <wrapper name>@<n> only its n-th call in this process (1 = the
 * first). */
static int rg_fail(int k)
{
	const char *f = getenv("FAKE_RG_FAIL");
	size_t len = strlen(fake_call(k)->name);
	unsigned nth = ++rg.calls[k];

	if (!f || strncmp(f, fake_call(k)->name, len))
		return 0;
	if (!f[len])
		return 1;
	return f[len] == '@' && str_num(f + len + 1, 0, 1000000) == nth;
}

/* RG's interface table, as rtk_rg_lanInterface_add and
 * rtk_rg_interface_del keep it: an add whose IP version, MAC, port
 * masks, VLAN, priority and IVL match a live interface answers that
 * interface's index (RG adds the address to it as another subnet), any
 * other add takes the first free index, and a delete of an index that
 * holds no interface fails with RT_ERR_RG_INVALID_PARAM. It outlives
 * the process, as RG's does, until the run directory goes (a reboot):
 * $ODI_RUN_DIR/fake-rg-intf. */
#define FAKE_RG_INVALID_PARAM 0x10008
#define FAKE_RG_ENTRY_FULL 0x10009
#define FAKE_RG_NOT_CVLAN 0x1005f
static int rgif_loaded;

static int rgif_path(char *p, size_t cap)
{
	const char *d = getenv("ODI_RUN_DIR");

	if (!d)
		return -1;
	snprintf(p, cap, "%s/fake-rg-intf", d);
	return 0;
}

static void rgif_load(void)
{
	char p[512];
	FILE *f;

	if (rgif_loaded)
		return;
	rgif_loaded = 1;
	if (rgif_path(p, sizeof(p)) || !(f = fopen(p, "rb")))
		return;
	if (fread(rg.rgif, sizeof(rg.rgif), 1, f) != 1)
		memset(rg.rgif, 0, sizeof(rg.rgif));
	fclose(f);
}

static void rgif_save(void)
{
	char p[512];
	FILE *f;

	if (rgif_path(p, sizeof(p)) || !(f = fopen(p, "wb")))
		return;
	fwrite(rg.rgif, sizeof(rg.rgif), 1, f);
	fclose(f);
}

/* the fields lanInterface_add compares; the addresses and MTU are not */
static int rgif_same(const uint8_t *a, const uint8_t *b)
{
	static const struct {
		unsigned off, len;
	} f[] = { { 0, 4 },    { 4, 6 },    { 0x28, 4 }, { 0x2c, 4 },
		  { 0x30, 4 }, { 0x34, 8 }, { 0x40, 4 } };
	unsigned i;

	for (i = 0; i < sizeof(f) / sizeof(f[0]); i++)
		if (memcmp(a + f[i].off, b + f[i].off, f[i].len))
			return 0;
	return 1;
}

/* $FAKE_PROVISIONED: the OLT's rules came in before this process, so
 * pf_rg has written every VID with rtk_rg_cvlan_add, the LAN interfaces'
 * too (but 4002, 4008 and those RG refuses). RG then refuses a LAN
 * interface there, another subnet on a live one included, until the VLAN
 * is deleted: by rtk_rg_cvlan_del, or with the last interface on it. */
static uint8_t cvlan_gone[4096];

static int cvlan_is(uint32_t vid)
{
	return getenv("FAKE_PROVISIONED") && vid < 4096 && vid != 4002 && vid != 4008 &&
	       (vid == RT_RG_LAN_VLAN || !mgmt_vlan_reserved(vid)) && !cvlan_gone[vid];
}

/* With $FAKE_PROVISIONED, what RG's LAN interfaces do to the switch (2IY3
 * kernel 802064d0): each add and delete sets the LAN and CPU ports' PVID
 * to the VLAN of the untagged interface, else of the first tagged one,
 * else RG's CPU VLAN. pf_rg has moved the LAN port's to $FAKE_LAN_PVID, if
 * set. A VLAN pf_rg wrote has the PON port; the entry an interface add
 * makes has not, until an rtk_rg_cvlan_add. */
static uint32_t rgif_pvid(void)
{
	uint32_t tagged = 0;
	int i;

	rgif_load();
	for (i = 0; i < FAKE_RG_INTF; i++) {
		if (!rg.rgif[i].valid)
			continue;
		if (rt_be32(rg.rgif[i].conf + 0x2c))
			return rt_be32(rg.rgif[i].conf + 0x30);
		if (!tagged)
			tagged = rt_be32(rg.rgif[i].conf + 0x30);
	}
	return tagged ? tagged : 4001;
}

static void rgif_ports(void)
{
	static const int ports[] = { RT_PORT_LAN, RT_PORT_CPU };
	unsigned i;

	if (!getenv("FAKE_PROVISIONED"))
		return;
	for (i = 0; i < 2; i++) {
		fake.pvid_set[ports[i]] = 1;
		fake.pvid[ports[i]] = rgif_pvid();
	}
	fake_log("switch pvid port 0 %u", fake.pvid[RT_PORT_LAN]);
}

/* rtk_rg_cvlan_get: 0 with the VLAN's masks, or not there */
static int cvlan_masks(uint32_t vid, uint8_t *b)
{
	int i;

	rgif_load();
	for (i = 0; i < FAKE_RG_INTF; i++)
		if (rg.rgif[i].valid && rt_be32(rg.rgif[i].conf + 0x30) == vid)
			break;
	if (i == FAKE_RG_INTF && !cvlan_is(vid))
		return RT_RG_ERR_NO_VLAN;
	rt_put32(b + 8, 0x19u | (cvlan_is(vid) ? 1u << RT_PORT_PON : 0));
	rt_put32(b + 12, i < FAKE_RG_INTF ? rt_be32(rg.rgif[i].conf + 0x2c) : 0);
	return 0;
}

static int32_t rgif_add(const uint8_t *conf)
{
	int i, free_at = -1;

	rgif_load();
	for (i = 0; i < FAKE_RG_INTF; i++) {
		if (rg.rgif[i].valid && rgif_same(rg.rgif[i].conf, conf))
			return i;
		if (!rg.rgif[i].valid && free_at < 0)
			free_at = i;
	}
	if (free_at < 0)
		return -1;
	rg.rgif[free_at].valid = 1;
	memcpy(rg.rgif[free_at].conf, conf, RT_RG_LAN_CONF);
	rgif_save();
	rgif_ports();
	return free_at;
}

static int rgif_del(int32_t idx)
{
	uint32_t vid;
	int i;

	rgif_load();
	if (idx < 0 || idx >= FAKE_RG_INTF || !rg.rgif[idx].valid)
		return FAKE_RG_INVALID_PARAM;
	rg.rgif[idx].valid = 0;
	vid = rt_be32(rg.rgif[idx].conf + 0x30);
	for (i = 0; i < FAKE_RG_INTF; i++)
		if (rg.rgif[i].valid && rt_be32(rg.rgif[i].conf + 0x30) == vid)
			break;
	if (i == FAKE_RG_INTF && vid < 4096)
		cvlan_gone[vid] = 1;
	rgif_save();
	rgif_ports();
	return 0;
}

/* An RG call that changes state ('r'): recorded like a set, logged as
 * its nonzero big-endian words (every other byte is zero, so the line
 * is the exact buffer). $FAKE_RG_FAIL fails it with an RT_ERR code. A
 * LAN interface gets its index from the fake interface table. */
static int fk_rg(int k, uint8_t *b)
{
	char line[640];
	unsigned o;
	int n = 0, rec = fake.nsets < FAKE_MAXSETS;

	if (rec) {
		fake.sets[fake.nsets].call = k;
		memcpy(fake.sets[fake.nsets].buf, b, fake_call(k)->len);
		fake.nsets++;
	}
	line[0] = 0;
	for (o = 0; o + 4 <= fake_call(k)->len; o += 4)
		if (rt_be32(b + o) && n < (int)sizeof(line) - 20)
			n += snprintf(line + n, sizeof(line) - (size_t)n, " @%x=%08x", o,
				      rt_be32(b + o));
	fake_log("rg %s%s", fake_call(k)->name, line);
	/* $FAKE_ACL_ADD_FAILS=<n>: the first n ACL adds fail too. A failed
	 * ACL add is not in the table (fk_acl_find). */
	if (k == RT_RG_ACL_ADD &&
	    ++rg.acl_adds <=
		(getenv("FAKE_ACL_ADD_FAILS") ? str_num(getenv("FAKE_ACL_ADD_FAILS"), 0, 1000) : 0)) {
		fake.nsets -= rec;
		return 0x1003;
	}
	if (rg_fail(k)) {
		if (k == RT_RG_ACL_ADD)
			fake.nsets -= rec;
		return 0x1003;
	}
	if (k == RT_RG_ACL_ADD && rt_be32(b + 4) == 0x81 && rt_be32(b + 0xc) == 500)
		rg.trap_readded = 1;
	if (k == RT_RG_LAN_ADD) {
		int32_t idx;

		if (cvlan_is(rt_be32(b + 0x30)))
			return RT_RG_ERR_USED_BY_CVLAN;
		idx = rgif_add(b);
		if (idx < 0)
			return FAKE_RG_ENTRY_FULL;
		rt_put32(b + RT_RG_LAN_CONF, (uint32_t)idx);
	}
	if (k == RT_RG_CVLAN_ADD && rt_be32(b) < 4096)
		cvlan_gone[rt_be32(b)] = 0;
	if (k == RT_RG_ACL_ADD)
		rt_put32(b + RT_RG_ACL_IDX, (uint32_t)++rg.acls + 1);
	return 0;
}

/* aclFilterAndQos_find: index 0 is the management trap odi init adds
 * (the fake br0's MAC, action 4), index 1 empty; then the ACLs this
 * process added and did not delete, from index 2 in order. Past the
 * last, an RT_ERR code. fake_rg.acl_gone 1 empties index
 * 0; 2 (or $FAKE_RG_ACL_GONE) the whole table. */
static int fk_acl_find(uint8_t *b)
{
	static const uint8_t mac[6] = { 0x00, 0xe0, 0x4c, 0x86, 0x70, 0x01 };
	int32_t want = (int32_t)rt_be32(b + RT_RG_ACL_IDX), at = 0;
	int i;

	if (fake_rg.acl_gone == 2 || getenv("FAKE_RG_ACL_GONE") || want < 0)
		return 0x1003;
	if (fake_rg.acl_gone == 3) {
		memset(b, 0, RT_RG_ACL_IDX);
		rt_put32(b + 0x04, RT_ACL_F_INGRESS_PORT);
		rt_put32(b + 0x10, 1);
		rt_put32(b + 0x154, RT_ACL_QOS);
		rt_put32(b + RT_RG_ACL_IDX, (uint32_t)INT32_MAX);
		return 0;
	}
	/* $FAKE_TRAP_GONE: index 0, odi init's trap, is gone (OMCI) */
	if (want == 0 && !fake_rg.acl_gone && !getenv("FAKE_TRAP_GONE")) {
		memset(b, 0, RT_RG_ACL_IDX);
		rt_put32(b + 0x04, 0x81);
		rt_put32(b + 0x0c, 500);
		rt_put32(b + 0x10, 1);
		memcpy(b + 0x6a, mac, 6);
		memset(b + 0x11a, 0xff, 6);
		rt_put32(b + 0x154, 4);
		rt_put32(b + RT_RG_ACL_IDX, 0);
		return 0;
	}
	at = 1;
	for (i = 0; i < fake.nsets; i++) {
		if (fake.sets[i].call != RT_RG_ACL_ADD || ++at < want || rg.dead[i])
			continue;
		memcpy(b, fake.sets[i].buf, RT_RG_ACL_IDX);
		rt_put32(b + RT_RG_ACL_IDX, (uint32_t)at);
		return 0;
	}
	return 0x1003;
}

/* The switch ACL entries odi writes outlive the process, as the chip's
 * do, until the run directory goes (a test's fresh boot):
 * $ODI_RUN_DIR/fake-switch. */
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
	char p[512];
	FILE *f;

	if (sw_loaded)
		return;
	sw_loaded = 1;
	if (sw_path(p, sizeof(p)) || !(f = fopen(p, "rb")))
		return;
	if (fread(rg.hwacl, sizeof(rg.hwacl), 1, f) != 1)
		memset(rg.hwacl, 0, sizeof(rg.hwacl));
	fclose(f);
}

static void sw_save(void)
{
	char p[512];
	FILE *f;

	if (sw_path(p, sizeof(p)) || !(f = fopen(p, "wb")))
		return;
	fwrite(rg.hwacl, sizeof(rg.hwacl), 1, f);
	fclose(f);
}

/* The L2 table: RG's static entry for br0's MAC on the CPU port, in the
 * FID every VLAN shares (LAN_FID 1), found by an SVL lookup (no 0x40
 * @0x1c). $FAKE_L2_GONE: no entry. */
static int fk_l2_get(uint8_t *b)
{
	if (getenv("FAKE_L2_GONE") || (rt_be32(b + RT_L2_UCAST + 0x1c) & 0x40) ||
	    rt_be32(b + RT_L2_UCAST + 0xc) != 1)
		return -ENOENT;
	rt_put32(b + RT_L2_UCAST + 0x14, 3);
	rt_put32(b + RT_L2_UCAST + 0x1c, 0x4);
	rt_put32(b + RT_L2_UCAST + 0x2c, 37);
	return 0;
}

/* The switch ACL: FAKE_ACLS entries, 0..3 and the top two RG's (valid),
 * the rest what was added; past the last an RT_ERR code.
 * $FAKE_ACL_GONE: what was added does not stay. */
static int fk_acl_get(uint8_t *b)
{
	unsigned idx = (unsigned)(b[RT_ACL_ENTRY] << 8 | b[RT_ACL_ENTRY + 1]);

	sw_load();
	if (idx >= FAKE_ACLS)
		return 0x1003;
	memset(b + RT_ACL_ENTRY, 0, 256);
	if (idx < 4 || idx >= FAKE_ACLS - 2) {
		rt_put32(b + RT_ACL_ENTRY + 0x84, 1u << RT_PORT_PON);
		rt_put32(b + RT_ACL_ENTRY + 0xfc, 1);
	} else if (rg.hwacl[idx].valid && !getenv("FAKE_ACL_GONE")) {
		memcpy(b + RT_ACL_ENTRY, rg.hwacl[idx].entry, 256);
	}
	b[RT_ACL_ENTRY] = (uint8_t)(idx >> 8);
	b[RT_ACL_ENTRY + 1] = (uint8_t)idx;
	return 0;
}

/* pf_rg.ko loaded: by this process (fake_rg.pf_rg) or, until the run
 * directory goes (a reboot), by an earlier one ($ODI_RUN_DIR/fake-pf_rg,
 * apart from the switch tables, which a test may start afresh) */
static int pf_rg_loaded(void)
{
	const char *d = getenv("ODI_RUN_DIR");
	char p[512];
	struct stat st;

	if (fake_rg.pf_rg)
		return 1;
	if (!d)
		return 0;
	snprintf(p, sizeof(p), "%s/fake-pf_rg", d);
	return stat(p, &st) == 0;
}

/* Whether template t holds field type f after RG's init, as the 2IY3's
 * kernel answers a raw add of each. */
static int tmpl_holds(uint32_t t, uint32_t f)
{
	if (f == 9 || f == 12 || (f >= 14 && f <= 19))
		return t == 1;
	return f == 20 ? t == 2 : f >= 1 && f <= 11 && t == 0;
}

static int fk_acl_set(int k, const uint8_t *b)
{
	struct rt_acl_entry a;
	unsigned idx;

	sw_load();
	rt_dec_acl(b, &a);
	if (k == RT_ACL_FIELD_ADD) {
		fake_log("acl field type %u word 0x%x", rt_be32(b + RT_ACL_FIELD),
			 rt_be32(b + RT_ACL_FIELD + 4));
		return 0;
	}
	if (k == RT_ACL_ENTRY_DEL) {
		idx = rt_be32(b + 0x158);
		fake_log("acl del %u", idx);
		if (idx < FAKE_ACLS)
			rg.hwacl[idx].valid = 0;
		sw_save();
		return 0;
	}
	fake_log("acl add %u template %u ports 0x%x act %u to 0x%x valid %u", a.index, a.tmpl,
		 a.ports, a.fwd_act, a.fwd_ports, a.valid);
	/* a field its template lacks: RT_ERR_FAILED (-1), errno EPERM */
	if (pf_rg_loaded() && !tmpl_holds(a.tmpl, rt_be32(b + RT_ACL_FIELD))) {
		fake_log("acl add %u refused: not in template %u", a.index, a.tmpl);
		return -EPERM;
	}
	if (a.index < FAKE_ACLS) {
		rg.hwacl[a.index].valid = 1;
		memcpy(rg.hwacl[a.index].entry, b + RT_ACL_ENTRY, 256);
		memcpy(rg.hwacl[a.index].field, b + RT_ACL_FIELD, 40);
	}
	sw_save();
	return 0;
}

static int fk_storm_find(uint8_t *b)
{
	if (fake_rg.find_last) {
		if ((int32_t)rt_be32(b + 0x10) < 0)
			return -ENOENT;
		rt_put32(b + 0x10, (uint32_t)INT32_MAX);
	} else if (rt_be32(b + 0x10) >= 2) {
		return -ENOENT;
	}
	rt_put32(b, 1);
	rt_put32(b + 4, rt_be32(b + 0x10) ? RT_PORT_CPU : RT_PORT_LAN);
	rt_put32(b + 8, 3);
	rt_put32(b + 0xc, 30);
	return 0;
}

/* 2000, or 0 for meter $FAKE_RG_METER_ZERO, until set */
static int fk_rg_meter(uint8_t *b)
{
	uint32_t i = rt_be32(b);
	const char *z = getenv("FAKE_RG_METER_ZERO");

	/* RG's table: 32 meters here (the stick's RG refuses an index
	 * the switch lacks, RT_ERR_RG_SHAREMETER_GET_FAILED) */
	if (i >= 32)
		return 0x1003;
	rt_put32(b + 4, rg.meter_set[i]                            ? rg.meter[i]
			: z && str_num(z, 0, 1000) == (long long)i ? 0
								   : 2000);
	rt_put32(b + 8, 1);
	return 0;
}

/* One LAN interface, index 0, as stock's. */
static int fk_intf_find(uint8_t *b)
{
	static const uint8_t mac[6] = { 0x00, 0xe0, 0x4c, 0x86, 0x70, 0x01 };
	uint8_t *l = b + RT_RG_INTF_LANCONF;

	int32_t want = (int32_t)rt_be32(b + 0x188);

	if (want == 1 && fake_rg.wan_intf && !fake_rg.find_last) {
		/* rtk_rg_intfInfo_t: is_wan @0x20, wan_type @0x24 (3
		 * bridge), gmac @0x28 */
		rt_put32(b + RT_RG_INTF_IS_WAN, 1);
		rt_put32(b + 0x24, 3);
		memcpy(b + 0x28, mac, 6);
		b[0x2d] = 0x02;
		return 0;
	}
	if (want > 0 && !fake_rg.find_last)
		return 0x1003;
	if (want < 0)
		return 0x1003;
	rt_put32(l, 2);
	memcpy(l + 0x04, mac, 6);
	rt_put32(l + 0x0c, 0xc0a80101);
	rt_put32(l + 0x10, 0xffffff00);
	rt_put32(l + 0x28, 0x19);
	rt_put32(l + 0x2c, 0x09);
	rt_put32(l + 0x30, 4009);
	rt_put32(l + 0x38, 0xffffffff);
	rt_put32(l + 0x3c, 1500);
	rt_put32(b + 0x188, fake_rg.find_last ? (uint32_t)INT32_MAX : 0);
	return 0;
}

/* The bridge capture: LAN and CPU in VLAN 1 untagged, 4009 tagged; br0's MAC
 * learnt in VLAN 1 only; two RG storm entries on meter 30, the finds fail
 * past the last one (the RG ACLs: fk_acl_find). */
int fake_dp_get(int k, uint8_t *b, int *rc)
{
	*rc = 0;
	if (fake_call(k)->dir == 'r') {
		*rc = fk_rg(k, b);
		return 1;
	}
	switch (k) {
	case RT_ACL_ENTRY_GET: *rc = fk_acl_get(b); break;
	case RT_ACL_STATE_GET: rt_put32(b + 0x164, 1); break;
	/* the switch's MAC table as RG leaves it on the LAN port: 300 s
	 * ageing, flush on, limit 0 with trap to CPU (RG learns in
	 * software) */
	case RT_L2_AGING_GET: rt_put32(b + 0x38, 3000); break;
	case RT_L2_FLUSH_GET: rt_put32(b, 1); break;
	case RT_L2_LIMIT_GET: rt_put32(b + 0x2c, 0); break;
	case RT_L2_LIMACT_GET: rt_put32(b + 0x30, 2); break;
	/* RG's software limit on the port: none (-1), or $FAKE_L2_LIMIT;
	 * the action drop */
	case RT_RG_SALIMIT_GET:
		rt_put32(b, getenv("FAKE_L2_LIMIT")
				? (uint32_t)str_num(getenv("FAKE_L2_LIMIT"), 0, 65535)
				: (uint32_t)RT_RG_SA_UNLIMITED);
		rt_put32(b + 4, RT_RG_SA_DROP);
		break;
	case RT_RG_PVID_GET: rt_put32(b + 4, 1); break;
	case RT_VLAN_IGRFLT_GET: rt_put32(b + 0x2c, 1); break;
	case RT_VLAN_PORT_GET:
		if (rt_be32(b) == 4009 && rg.v4009_set) {
			rt_put32(b + 0x10, rg.v4009_member);
			rt_put32(b + 0x14, rg.v4009_untag);
			break;
		}
		rt_put32(b + 0x10, 0x9);
		rt_put32(b + 0x14, rt_be32(b) == 1 ? 0x9 : 0);
		break;
	case RT_VLAN_FID_GET: rt_put32(b + 8, 1); break; /* RG's LAN_FID */
	case RT_VLAN_EN_GET: rt_put32(b + 0x2c, fake.vlan_off ? 0 : 1); break;
	case RT_RG_CVLAN_GET:
		if (getenv("FAKE_PROVISIONED")) {
			*rc = cvlan_masks(rt_be32(b), b);
			break;
		}
		rt_put32(b + 4, 1);
		rt_put32(b + 8, 0x9);
		rt_put32(b + 12, rt_be32(b) == 1 ? 0x9 : 0);
		break;
	case RT_L2_ADDR_GET: *rc = fk_l2_get(b); break;
	case RT_RG_STORM_FIND: *rc = fk_storm_find(b); break;
	case RT_RG_METER_GET: *rc = fk_rg_meter(b); break;
	case RT_RG_INIT_GET: /* what stock's Init_rg_api sets (dp_rg.c) */
		rt_put32(b, 0x70000000);
		rt_put32(b + 0x04, 4001);
		rt_put32(b + 0x08, 4002);
		rt_put32(b + 0x0c, 4000);
		rt_put32(b + 0x10, 4005);
		rt_put32(b + 0x14, 4012);
		break;
	case RT_RG_ACL_FIND: *rc = fk_acl_find(b); break;
	case RT_RG_INTF_FIND: *rc = fk_intf_find(b); break;
	default: return 0;
	}
	return 1;
}

/* The rtk_rg_* sets are logged and fail as the 'r' calls. */
int fake_dp_set(int k, const uint8_t *b)
{
	int rc;

	if (k == RT_RG_METER_SET) { /* the RG meter: $FAKE_RG_FAIL as an 'r' call */
		fake_log("rg rtk_rg_shareMeter_set %u %u %u", rt_be32(b), rt_be32(b + 4),
			 rt_be32(b + 8));
		if (rg_fail(k))
			return 0x1003;
	}
	if (k == RT_RG_INTF_DEL) { /* as an 'r' call: logged, $FAKE_RG_FAIL */
		fake_log("rg rtk_rg_interface_del %d", (int)rt_be32(b));
		if (rg_fail(k))
			return 0x1003;
		if ((rc = rgif_del((int32_t)rt_be32(b))))
			return rc;
	}
	if (k == RT_RG_CVLAN_DEL) { /* as an 'r' call: logged, $FAKE_RG_FAIL */
		uint32_t vid = rt_be32(b);

		fake_log("rg rtk_rg_cvlan_del %u", vid);
		if (rg_fail(k))
			return 0x1003;
		if (!cvlan_is(vid))
			return FAKE_RG_NOT_CVLAN;
		cvlan_gone[vid] = 1;
	}
	if (k == RT_RG_ACL_DEL) { /* as an 'r' call: logged, $FAKE_RG_FAIL */
		int32_t want = (int32_t)rt_be32(b), at = 1;
		int i;

		fake_log("rg rtk_rg_aclFilterAndQos_del %d", (int)want);
		if (rg_fail(k))
			return 0x1003;
		for (i = 0; i < fake.nsets; i++)
			if (fake.sets[i].call == RT_RG_ACL_ADD && ++at == want)
				rg.dead[i] = 1;
	}
	if (k == RT_ACL_FIELD_ADD || k == RT_ACL_ENTRY_ADD || k == RT_ACL_ENTRY_DEL) {
		rc = fk_acl_set(k, b);

		if (rc)
			return rc;
	}
	/* As the 2IY3's kernel: PVID 0 is refused with the VLAN function on
	 * or off, as RG's init leaves no VLAN 0. $FAKE_VLAN0: there is one. */
	if (k == RT_PVID_SET && !rt_be32(b + 0x44) && !getenv("FAKE_VLAN0"))
		return 0x10005;
	return 0;
}

/* RG's meters are set only with $FAKE_MGMT, as the switch's storm enables
 * (fake_switch()). */
void fake_dp_done(int k, const uint8_t *b)
{
	uint32_t i;

	if (k == RT_VLAN_PORT_SET && rt_be32(b) == 4009) {
		rg.v4009_set = 1;
		rg.v4009_member = rt_be32(b + 0x18);
		rg.v4009_untag = rt_be32(b + 0x1c);
	}
	if (k == RT_RG_METER_SET && getenv("FAKE_MGMT") && (i = rt_be32(b)) < 32) {
		rg.meter_set[i] = 1;
		rg.meter[i] = rt_be32(b + 4);
	}
}

/* The deletes, as the adds, are not tracked. */
int fake_dp_target(int k, const uint8_t *b, char *key, size_t cap)
{
	if (k == RT_RG_CVLAN_DEL || k == RT_RG_INTF_DEL)
		return 0;
	if (k == RT_RG_SALIMIT_SET)
		snprintf(key, cap, "rt%d port %u", k, rt_be32(b + 8));
	else
		snprintf(key, cap, "rt%d", k);
	return 1;
}

void fake_dp_insmod(const char *path)
{
	const char *d = getenv("ODI_RUN_DIR");
	char p[512];
	FILE *f;

	if (!strstr(path, "pf_rg.ko"))
		return;
	fake_rg.pf_rg = 1;
	snprintf(p, sizeof(p), "%s/fake-pf_rg", d ? d : ".");
	if (d && (f = fopen(p, "w")))
		fclose(f);
}

void fake_dp_reset(void)
{
	memset(&rg, 0, sizeof(rg));
	memset(&fake_rg, 0, sizeof(fake_rg));
}

uint32_t fake_dp_pvid(void)
{
	return getenv("FAKE_PROVISIONED") ? rgif_pvid() : 1;
}

int fake_dp_mgmt(const char *m, int storm_off)
{
	static const uint8_t mac[6] = { 0x00, 0xe0, 0x4c, 0x86, 0x70, 0x01 };
	const char *z = getenv("FAKE_RG_METER_ZERO");
	int i;

	if (!strcmp(m, "trap"))
		return rg.trap_readded;
	if (!strcmp(m, "acl")) { /* the ladder's RG ACL: LAN port, DMAC=br0, trap, weight 1000 */
		for (i = 0; i < fake.nsets; i++) {
			const uint8_t *b = fake.sets[i].buf;

			if (fake.sets[i].call == RT_RG_ACL_ADD && !rg.dead[i] &&
			    rt_be32(b + 4) == (RT_ACL_F_INGRESS_PORT | RT_ACL_F_DMAC) &&
			    rt_be32(b + 0xc) == 1000 && rt_be32(b + 0x10) == 1 &&
			    rt_be32(b + 0x154) == RT_ACL_TRAP && !memcmp(b + 0x6a, mac, 6))
				return 1;
		}
		return 0;
	}
	if (!strcmp(m, "vlan-4009"))
		return rg.v4009_set && (rg.v4009_untag & 1) && (rg.v4009_member & 9) == 9;
	if (!strcmp(m, "pvid-4009"))
		return fake.pvid_set[0] && fake.pvid[0] == 4009;
	if (!strcmp(m, "meters")) {
		i = z ? (int)str_num(z, 0, 31) : -1;
		return storm_off && (i < 0 || (rg.meter_set[i] && rg.meter[i]));
	}
	return 0;
}
