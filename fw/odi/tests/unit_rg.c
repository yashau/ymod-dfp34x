/* The RG part of the unit tests: its calls, the learning limit, the
 * management trap. Included by unit.c for a model with RG. */
#include "../src/dp_rg.h"
#include "../src/dp_rg_calls.h"
#include "fake_rg.h"

/* A transport that records the last call and answers the RG index. */
static struct {
	int opt, gets, sets;
	unsigned len;
	uint8_t in[RT_BUF_MAX];
} rgio;

static int rgio_get(void *ctx, int opt, void *buf, unsigned len)
{
	(void)ctx;
	rgio.gets++;
	rgio.opt = opt;
	rgio.len = len;
	memcpy(rgio.in, buf, len);
	if (opt == 13220) /* librtk hands the index back from @0x48 */
		rt_put32((uint8_t *)buf + 0x48, 5);
	return 0;
}

static int rgio_set(void *ctx, int opt, const void *buf, unsigned len)
{
	(void)ctx;
	(void)opt;
	(void)buf;
	(void)len;
	rgio.sets++;
	return 0;
}

/* struct rt_rg_lan has padding after gmac: compare field by field. */
static int rg_lan_eq(const struct rt_rg_lan *a, const struct rt_rg_lan *b)
{
	return a->ip_version == b->ip_version && !memcmp(a->gmac, b->gmac, 6) && a->ip == b->ip &&
	       a->mask == b->mask && !memcmp(a->ipv6, b->ipv6, 16) &&
	       a->ipv6_prefix == b->ipv6_prefix && a->port_mask == b->port_mask &&
	       a->untag_mask == b->untag_mask && a->vlan == b->vlan &&
	       a->vlan_pri_enable == b->vlan_pri_enable && a->vlan_pri == b->vlan_pri &&
	       a->mtu == b->mtu && a->ivl == b->ivl && a->replace_subnet == b->replace_subnet;
}

/* The RG calls odi init makes, against libmib's Init_rg_api,
 * Init_RG_ELan and RTK_RG_gatewayService_add and the librtk wrappers
 * (2IY3): rtdrv.c and dp_rg.c give the addresses. */
static void test_rtdrv_rg(void)
{
	static const struct rt_rg_init stock = { 1, 1, 1, 0, 4001, 4002, 4000, 4005, 4012 };
	static const uint8_t mac[6] = { 0x02, 0xaa, 0xbb, 0xcc, 0xdd, 0x01 };
	struct rtio_rw io = { { NULL, rgio_get }, rgio_set };
	uint8_t b[RT_BUF_MAX];
	struct rt_rg_init ri;
	struct rt_rg_lan l, l2;

	/* every rtk_rg_* call is a getsockopt in and out ('r') */
	CHECK(rt_rg_call(RT_RG_INIT_SET)->opt == 13219 && rt_rg_call(RT_RG_INIT_SET)->len == 156 &&
	      rt_rg_call(RT_RG_INIT_SET)->dir == 'r');
	CHECK(rt_rg_call(RT_RG_LAN_ADD)->opt == 13220 && rt_rg_call(RT_RG_LAN_ADD)->len == 76 &&
	      rt_rg_call(RT_RG_LAN_ADD)->dir == 'r');
	CHECK(rt_rg_call(RT_RG_GWSVC_ADD)->opt == 13308 && rt_rg_call(RT_RG_GWSVC_ADD)->len == 16 &&
	      rt_rg_call(RT_RG_GWSVC_ADD)->dir == 'r');
	CHECK(RT_RG_LAN_CONF == 72 && RT_RG_INTF_LANCONF == 0x24);

	/* initParam: word 0 is igmpSnooping 31:30, macBasedTag 29,
	 * wanPortGponMode 28, ivlMulticast 27; then the five VLANs */
	memset(b, 0xee, sizeof(b));
	rt_enc_rg_init(b, &stock);
	BUF_IS(b, RT_RG_INIT_SET, { 0, 0x70000000 }, { 4, 4001 }, { 8, 4002 }, { 0xc, 4000 },
	       { 0x10, 4005 }, { 0x14, 4012 });
	{
		static const struct rt_rg_init all = { 3, 1, 1, 1, 1, 2, 3, 4, 5 };

		rt_enc_rg_init(b, &all);
		BUF_IS(b, RT_RG_INIT_SET, { 0, 0xf8000000 }, { 4, 1 }, { 8, 2 }, { 0xc, 3 },
		       { 0x10, 4 }, { 0x14, 5 });
		rt_dec_rg_init(b, &ri);
		CHECK(!memcmp(&ri, &all, sizeof(ri)));
	}
	rt_enc_rg_init(b, &stock);
	rt_dec_rg_init(b, &ri);
	CHECK(!memcmp(&ri, &stock, sizeof(ri)));

	/* lanIntfConf: 72 bytes, the index @0x48 */
	memset(&l, 0, sizeof(l));
	l.ip_version = 2;
	memcpy(l.gmac, mac, 6);
	l.ip = 0xc0a80101;
	l.mask = 0xffffff00;
	l.port_mask = 0x19;
	l.untag_mask = 0x01;
	l.vlan = 4009;
	l.vlan_pri = -1;
	l.mtu = 1500;
	memset(b, 0xee, sizeof(b));
	rt_enc_rg_lan(b, &l, -1);
	BUF_IS(b, RT_RG_LAN_ADD, { 0, 2 }, { 4, 0x02aabbcc }, { 8, 0xdd010000 },
	       { 0xc, 0xc0a80101 }, { 0x10, 0xffffff00 }, { 0x28, 0x19 }, { 0x2c, 1 },
	       { 0x30, 4009 }, { 0x38, 0xffffffff }, { 0x3c, 1500 }, { 0x48, 0xffffffff });
	rt_dec_rg_lan(b, &l2);
	CHECK(rg_lan_eq(&l, &l2) && rt_dec_rg_lan_idx(b) == -1);
	/* the fields stock leaves 0, each at its own offset */
	{
		static const uint8_t v6[16] = { 0x20, 0x01, 0x0d, 0xb8, [15] = 1 };

		memset(&l, 0, sizeof(l));
		memcpy(l.ipv6, v6, 16);
		l.ipv6_prefix = 64;
		l.vlan_pri_enable = 1;
		l.ivl = 1;
		l.replace_subnet = 1;
		rt_enc_rg_lan(b, &l, 3);
		BUF_IS(b, RT_RG_LAN_ADD, { 0x14, 0x20010db8 }, { 0x20, 1 }, { 0x24, 64 },
		       { 0x34, 1 }, { 0x40, 1 }, { 0x44, 1 }, { 0x48, 3 });
		rt_dec_rg_lan(b, &l2);
		CHECK(rg_lan_eq(&l, &l2) && rt_dec_rg_lan_idx(b) == 3);
	}

	/* gatewayServicePortRegister: valid @0, u16 port @4, type @8 */
	memset(b, 0xee, sizeof(b));
	rt_enc_rg_gwsvc(b, 53, 1);
	BUF_IS(b, RT_RG_GWSVC_ADD, { 0, 1 }, { 4, 0x00350000 }, { 8, 1 });
	rt_enc_rg_gwsvc(b, 0x1234, 2);
	BUF_IS(b, RT_RG_GWSVC_ADD, { 0, 1 }, { 4, 0x12340000 }, { 8, 2 });

	/* aclFilterAndQos_add: 416 bytes + index @0x1a0 = 424; every field
	 * at its own offset (the bits are dp_rg.c's to choose) */
	CHECK(rt_rg_call(RT_RG_ACL_ADD)->opt == 13250 && rt_rg_call(RT_RG_ACL_ADD)->len == 424 &&
	      rt_rg_call(RT_RG_ACL_ADD)->dir == 'r' && RT_RG_ACL_IDX == 0x1a0);
	CHECK(rt_rg_call(RT_RG_METER_SET)->opt == 13253 && rt_rg_call(RT_RG_METER_SET)->len == 12 &&
	      rt_rg_call(RT_RG_METER_SET)->dir == 's');
	{
		struct rt_rg_acl a;
		static const uint8_t m[6] = { 1, 2, 3, 4, 5, 6 }, mm[6] = { 7, 8, 9, 10, 11, 12 };
		uint8_t v6[16], v6m[16];
		int i;

		for (i = 0; i < 16; i++) {
			v6[i] = (uint8_t)(0x10 + i);
			v6m[i] = (uint8_t)(0x30 + i);
		}
		memset(&a, 0, sizeof(a));
		a.fields_hi = 0x11111111;
		a.fields_lo = 0x22222222;
		a.weight = 400;
		a.port_mask = 5;
		a.ethertype = 0x86dd;
		memcpy(a.dmac, m, 6);
		a.sport_lo = 0x0102;
		a.sport_hi = 0x0304;
		a.dport_lo = 0x0506;
		a.dport_hi = 0x0708;
		memcpy(a.dip6, v6, 16);
		a.ipv4_tagif = 0x0a0b;
		a.ipv6_tagif = 0x0c0d;
		memcpy(a.dmac_mask, mm, 6);
		a.ethertype_mask = 0xffff;
		memcpy(a.dip6_mask, v6m, 16);
		a.action = 3;
		a.qos_actions = 0xa0;
		a.share_meter = 14;
		a.priority = 7;
		memset(b, 0xee, sizeof(b));
		rt_enc_rg_acl(b, &a);
		/* dmac @0x6a..0x6f, dip6 @0xf6..0x105, dmac mask @0x11a..0x11f */
		BUF_IS(b, RT_RG_ACL_ADD, { 0, 0x11111111 }, { 4, 0x22222222 }, { 0xc, 400 },
		       { 0x10, 5 }, { 0x34, 0x86dd }, { 0x68, 0x0102 }, { 0x6c, 0x03040506 },
		       { 0xc0, 0x01020304 }, { 0xc4, 0x05060708 }, { 0xf4, 0x1011 },
		       { 0xf8, 0x12131415 }, { 0xfc, 0x16171819 }, { 0x100, 0x1a1b1c1d },
		       { 0x104, 0x1e1f0000 }, { 0x10c, 0x0a0b0c0d }, { 0x118, 0x0708 },
		       { 0x11c, 0x090a0b0c }, { 0x124, 0xffff }, { 0x140, 0x30313233 },
		       { 0x144, 0x34353637 }, { 0x148, 0x38393a3b }, { 0x14c, 0x3c3d3e3f },
		       { 0x154, 3 }, { 0x158, 0xa0 }, { 0x160, 0x0e000007 });
		/* the find answers the same struct: decoded field for field */
		{
			struct rt_rg_acl d;

			rt_dec_rg_acl(b, &d);
			CHECK(d.fields_hi == a.fields_hi && d.fields_lo == a.fields_lo &&
			      d.weight == a.weight && d.port_mask == a.port_mask &&
			      d.ethertype == a.ethertype && !memcmp(d.dmac, a.dmac, 6) &&
			      d.sport_lo == a.sport_lo && d.sport_hi == a.sport_hi &&
			      d.dport_lo == a.dport_lo && d.dport_hi == a.dport_hi &&
			      !memcmp(d.dip6, a.dip6, 16) && d.ipv4_tagif == a.ipv4_tagif &&
			      d.ipv6_tagif == a.ipv6_tagif && !memcmp(d.dmac_mask, a.dmac_mask, 6) &&
			      d.ethertype_mask == a.ethertype_mask &&
			      !memcmp(d.dip6_mask, a.dip6_mask, 16) && d.action == a.action &&
			      d.qos_actions == a.qos_actions && d.share_meter == a.share_meter &&
			      d.priority == a.priority);
		}
	}
	/* aclFilterAndQos_find: the index in and out @0x1a0 */
	memset(b, 0xee, sizeof(b));
	rt_enc_rg_acl_find(b, 3);
	BUF_IS(b, RT_RG_ACL_FIND, { 0x1a0, 3 });
	rt_put32(b + 0x1a0, 9);
	CHECK(rt_dec_rg_acl_idx(b) == 9);
	memset(b, 0xee, sizeof(b));
	rt_enc_rg_meter(b, 14, 80, 1);
	BUF_IS(b, RT_RG_METER_SET, { 0, 14 }, { 4, 80 }, { 8, 1 });

	/* intfInfo_find: the index in and out @0x188 */
	memset(b, 0xee, sizeof(b));
	rt_enc_rg_intf_find(b, 2);
	BUF_IS(b, RT_RG_INTF_FIND, { 0x188, 2 });
	rt_put32(b + 0x188, 0xffffffff);
	CHECK(rt_dec_rg_intf_idx(b) == -1);

	/* interface_del: a set, 13219 (initParam_set's number on the get
	 * side), the index alone */
	CHECK(rt_rg_call(RT_RG_INTF_DEL)->opt == 13219 && rt_rg_call(RT_RG_INTF_DEL)->len == 4 &&
	      rt_rg_call(RT_RG_INTF_DEL)->dir == 's');
	memset(b, 0xee, sizeof(b));
	rt_enc_rg_intf_del(b, 3);
	BUF_IS(b, RT_RG_INTF_DEL, { 0, 3 });
	/* cvlan_del: a set, 13222, the VID alone */
	CHECK(rt_rg_call(RT_RG_CVLAN_DEL)->opt == 13222 && rt_rg_call(RT_RG_CVLAN_DEL)->len == 4 &&
	      rt_rg_call(RT_RG_CVLAN_DEL)->dir == 's');
	memset(b, 0xee, sizeof(b));
	rt_enc_rg_cvlan_del(b, 4009);
	BUF_IS(b, RT_RG_CVLAN_DEL, { 0, 4009 });
	/* cvlan_add: a getsockopt, cvlan_get's struct */
	CHECK(rt_rg_call(RT_RG_CVLAN_ADD)->opt == 13238 && rt_rg_call(RT_RG_CVLAN_ADD)->len == 28 &&
	      rt_rg_call(RT_RG_CVLAN_ADD)->dir == 'r');

	/* an 'r' call goes out as a getsockopt with the whole struct and
	 * comes back with it; the get and set paths refuse it, and it
	 * refuses a get or a set */
	memset(&rgio, 0, sizeof(rgio));
	rt_enc_rg_lan(b, &l, -1);
	CHECK(rt_do_rg(&io, RT_RG_LAN_ADD, b) == 0);
	CHECK(rgio.gets == 1 && rgio.sets == 0 && rgio.opt == 13220 && rgio.len == 76);
	CHECK(rt_be32(rgio.in + 0x48) == 0xffffffff && rt_be32(rgio.in + 0x44) == 1);
	CHECK(rt_dec_rg_lan_idx(b) == 5);
	rt_enc_rg_init(b, &stock);
	CHECK(rt_do_rg(&io, RT_RG_INIT_SET, b) == 0 && rgio.opt == 13219 && rgio.len == 156);
	CHECK(rt_be32(rgio.in) == 0x70000000);
	rt_enc_rg_gwsvc(b, 123, 1);
	CHECK(rt_do_rg(&io, RT_RG_GWSVC_ADD, b) == 0 && rgio.opt == 13308 && rgio.len == 16);
	CHECK(rgio.gets == 3);
	CHECK(rt_do_rg_get(&io.ro, RT_RG_LAN_ADD, b) == -22);
	CHECK(rt_do_rg_set(&io, RT_RG_INIT_SET, b) == -22);
	CHECK(rt_do_rg(&io, RT_RG_INIT_GET, b) == -22);
	CHECK(rt_do_rg(&io, RT_RG_METER_SET, b) == -22);
	CHECK(rgio.gets == 3 && rgio.sets == 0);
}

/* The calls after rt_calls', by the wrappers of the 2IY3's librtk.so. */
static void test_rg_calls(void)
{
	uint8_t b[RT_BUF_MAX];
	int k;

	CHECK(rt_rg_call(RT_RG_INIT_GET)->opt == 13218 && rt_rg_call(RT_RG_INIT_GET)->len == 156 &&
	      rt_rg_call(RT_RG_INIT_GET)->dir == 'g');
	CHECK(rt_rg_call(RT_RG_INTF_FIND)->opt == 13235 &&
	      rt_rg_call(RT_RG_INTF_FIND)->len == 396 && rt_rg_call(RT_RG_INTF_FIND)->dir == 'g');
	CHECK(rt_rg_call(RT_RG_ACL_FIND)->opt == 13251 && rt_rg_call(RT_RG_ACL_FIND)->len == 424 &&
	      rt_rg_call(RT_RG_ACL_FIND)->dir == 'g');
	for (k = RT_NCALLS; k < RT_RG_END; k++) {
		const struct rtcall *c = rt_rg_call((enum rg_call)k);

		CHECK(c->len <= RT_BUF_MAX && c->name && !strncmp(c->name, "rtk_rg_", 7));
		CHECK(c->verified);
	}

	/* RG's software learning limit (2IY3 librtk c9f9c, cf494) */
	CHECK(rt_rg_call(RT_RG_SALIMIT_SET)->opt == 13239 &&
	      rt_rg_call(RT_RG_SALIMIT_SET)->len == 12 && rt_rg_call(RT_RG_SALIMIT_SET)->dir == 's');
	CHECK(rt_rg_call(RT_RG_SALIMIT_GET)->opt == 13275 &&
	      rt_rg_call(RT_RG_SALIMIT_GET)->len == 12 && rt_rg_call(RT_RG_SALIMIT_GET)->dir == 'g');
	memset(b, 0xee, sizeof(b));
	rt_enc_rg_salimit_set(b, 0, 64);
	BUF_IS(b, RT_RG_SALIMIT_SET, { 0, 64 }, { 4, 2 }, { 8, 0 });
	rt_enc_rg_salimit_set(b, 0, RT_RG_SA_UNLIMITED);
	BUF_IS(b, RT_RG_SALIMIT_SET, { 0, 0xffffffffu }, { 4, 2 }, { 8, 0 });
	rt_enc_rg_salimit_get(b, 0);
	BUF_IS(b, RT_RG_SALIMIT_GET, { 8, 0 });
	{
		int32_t lim;
		uint32_t act;

		rt_put32(b, 0xffffffffu);
		rt_put32(b + 4, 2);
		rt_dec_rg_salimit(b, &lim, &act);
		CHECK(lim == -1 && act == 2);
	}
}

/* The VLANs management.vlan refuses are RG's. */
static void test_rg_vlans(void)
{
	int i;

	for (i = 0; i <= 4095; i++) {
		int taken = i == RT_RG_VLAN_PROTO_BLOCK || i == RT_RG_VLAN_CPU ||
			    i == RT_RG_VLAN_CPU_SVLAN || i == RT_RG_VLAN_BIND_INTERNET ||
			    i == RT_RG_LAN_VLAN ||
			    (i >= RT_RG_VLAN_BIND_OTHER &&
			     i <= RT_RG_VLAN_BIND_OTHER + RT_RG_BIND_LAN_OFFSET);

		CHECK((mgmt_vlan_reserved(i) != NULL) == taken);
	}
}

/* switch.learning_limit is RG's software limit on the LAN port (the
 * 12-byte rtk_rg_softwareSourceAddrLearningLimit_set: limit, drop, RG
 * port 0); odi makes no switch rtk_l2_* learning, ageing or flush set,
 * which would change the table behind RG's copy. */
static void test_learn_limit(void)
{
	struct hw *h = fake_hw();
	char err[200];
	FILE *null = fopen("/dev/null", "w");

	if (!null) {
		perror("/dev/null");
		abort();
	}
	/* boot, default: nothing at all, RG keeps its own (none) */
	fake_reset();
	cfg_init(&c1);
	CHECK(dp_learn_apply(NULL, &c1, &h->rt, null) == 0);
	CHECK(fake.nsets == 0 && fake.ngets == 0);

	/* boot with a limit */
	fake_reset();
	cfg_init(&c2);
	set1(&c2, "switch.learning_limit", "64", err, sizeof(err));
	CHECK(dp_learn_apply(NULL, &c2, &h->rt, null) == 0);
	CHECK(fake.nsets == 1);
	CHECK(set_is(0, RT_RG_SALIMIT_SET, 0, 64, 4, RT_RG_SA_DROP, 8, RT_PORT_LAN));

	/* live, back to 0: RG's none (-1) */
	fake_reset();
	CHECK(dp_learn_apply(&c2, &c1, &h->rt, null) == 0);
	CHECK(fake.nsets == 1);
	CHECK(set_is(0, RT_RG_SALIMIT_SET, 0, (uint32_t)RT_RG_SA_UNLIMITED, 4, RT_RG_SA_DROP, 8,
		     RT_PORT_LAN));

	/* live, unchanged: nothing */
	fake_reset();
	CHECK(dp_learn_apply(&c2, &c2, &h->rt, null) == 0 && fake.nsets == 0);

	/* a failing set is reported */
	fake_reset();
	fake.set_rc = 0x10008;
	CHECK(dp_learn_apply(&c1, &c2, &h->rt, null) != 0);
	fake.set_rc = 0;

	/* drift: only with a limit; the fake's RG reads none, or
	 * $FAKE_L2_LIMIT with drop */
	fake_reset();
	CHECK(dp_learn_drift(&c1, &h->rt.ro) == 0 && fake.ngets == 0);
	CHECK(dp_learn_drift(&c2, &h->rt.ro) == 1);
	setenv("FAKE_L2_LIMIT", "64", 1);
	CHECK(dp_learn_drift(&c2, &h->rt.ro) == 0);
	setenv("FAKE_L2_LIMIT", "63", 1);
	CHECK(dp_learn_drift(&c2, &h->rt.ro) == 1);
	unsetenv("FAKE_L2_LIMIT");
	fake_reset();
	CHECK(dp_learn_apply(cfg_defaults(), &c2, &h->rt, null) == 0);
	CHECK(fake.nsets == 1 && fake.ngets == 0);
	fclose(null);
}

/* The fake: after RG's init, as on every 2IY3, a raw switch ACL add whose
 * template lacks its field answers EPERM, as the stick did for an
 * ethertype rule in template 0. */
static void test_raw_acl(void)
{
	struct hw *h = fake_hw();
	uint8_t b[RT_BUF_MAX];

	fake_reset();
	memset(b, 0, sizeof(b));
	rt_enc(b, RT_ACL_ENTRY_ADD);
	rt_put32(b + RT_ACL_ENTRY, 10u << 16);
	rt_put32(b + RT_ACL_ENTRY + 0xfc, 1);
	rt_put32(b + RT_ACL_FIELD, 9);
	CHECK(rt_do_set(&h->rt, RT_ACL_ENTRY_ADD, b) == 0);
	fake_rg.pf_rg = 1;
	CHECK(rt_do_set(&h->rt, RT_ACL_ENTRY_ADD, b) == -EPERM);
	rt_put32(b + RT_ACL_ENTRY + 0x48, 1u << 16); /* template 1 */
	CHECK(rt_do_set(&h->rt, RT_ACL_ENTRY_ADD, b) == 0);
	rt_put32(b + RT_ACL_FIELD, 1); /* the DMAC is in template 0 */
	CHECK(rt_do_set(&h->rt, RT_ACL_ENTRY_ADD, b) == -EPERM);
	fake_reset();
}

/* The management trap: its action (only the debug build reads a file),
 * and the daemon's check against RG's ACL table. */
static void test_mgmt_trap(void)
{
	static const uint8_t kmac[6] = { 0x00, 0xe0, 0x4c, 0x86, 0x70, 0x01 };
	const char *t = getenv("TMPDIR");
	struct hw *h = fake_hw();
	struct rt_rg_acl a;
	char dir[256], p[300];
	FILE *f, *o = fopen("/dev/null", "w");
	int i;
	static const struct {
		const char *text;
		int want;
	} files[] = {
		{ "2\n", RT_ACL_TRAP },
		{ "4", RT_ACL_TRAP_TO_PS },
		{ "off\n", -1 },
		{ "", RT_ACL_TRAP_TO_PS },
		{ "3", RT_ACL_TRAP_TO_PS },
		{ "offf", RT_ACL_TRAP_TO_PS },
	};

	CHECK(o != NULL);
	if (!o)
		return;
	CHECK(mgmt_trap_action(NULL) == RT_ACL_TRAP_TO_PS);
	snprintf(dir, sizeof(dir), "%s/odi-trap-XXXXXX", t ? t : ".");
	CHECK(mkdtemp(dir) != NULL);
	snprintf(p, sizeof(p), "%s/trap-action", dir);
	CHECK(mgmt_trap_action(p) == RT_ACL_TRAP_TO_PS); /* no file */
	for (i = 0; i < (int)(sizeof(files) / sizeof(files[0])); i++) {
		CHECK((f = fopen(p, "w")) != NULL);
		if (!f)
			continue;
		fputs(files[i].text, f);
		fclose(f);
		CHECK(mgmt_trap_action(p) == files[i].want);
	}
	unlink(p);
	rmdir(dir);

	/* rtk_rg_aclFilterAndQos_del(idx): set 13227, the index in 4 bytes */
	{
		uint8_t b[RT_BUF_MAX];

		CHECK(rt_rg_call(RT_RG_ACL_DEL)->opt == 13227 &&
		      rt_rg_call(RT_RG_ACL_DEL)->len == 4 && rt_rg_call(RT_RG_ACL_DEL)->dir == 's');
		memset(b, 0xee, sizeof(b));
		rt_enc_rg(b, RT_RG_ACL_DEL);
		CHECK(b[0] == 0 && b[3] == 0);
	}
	/* in the table (the fake's index 0): nothing added */
	fake_reset();
	CHECK(dp_mgmt_check(h, o) == 0);
	CHECK(fake.nsets == 0);
	/* gone (index 0 empty, a QoS rule at 2): the walk
	 * passes the rules that are not it, then the trap is added again, LAN
	 * port to the kernel's br0 MAC, action 4, and the next check finds it
	 * (index 3) */
	fake_rg.acl_gone = 1;
	{
		uint8_t b[RT_BUF_MAX];

		memset(&a, 0, sizeof(a));
		a.fields_lo = RT_ACL_F_INGRESS_PORT;
		a.port_mask = 1;
		a.action = RT_ACL_QOS;
		rt_enc_rg_acl(b, &a);
		CHECK(rt_do_rg(&h->rt, RT_RG_ACL_ADD, b) == 0 && rt_dec_rg_acl_idx(b) == 2);
	}
	CHECK(dp_mgmt_check(h, o) == 1);
	CHECK(fake.nsets == 2 && fake.sets[1].call == RT_RG_ACL_ADD);
	rt_dec_rg_acl(fake.sets[1].buf, &a);
	CHECK(a.fields_hi == 0 && a.fields_lo == (RT_ACL_F_INGRESS_PORT | RT_ACL_F_DMAC) &&
	      a.weight == 500 && a.port_mask == 1 && !memcmp(a.dmac, kmac, 6) &&
	      !memcmp(a.dmac_mask, "\xff\xff\xff\xff\xff\xff", 6) &&
	      a.action == RT_ACL_TRAP_TO_PS && a.qos_actions == 0);
	CHECK(dp_mgmt_check(h, o) == 0);
	CHECK(fake.nsets == 2);
	/* an empty table: added every time */
	fake_reset();
	fake_rg.acl_gone = 2;
	CHECK(dp_mgmt_check(h, o) == 1 && dp_mgmt_check(h, o) == 1 && fake.nsets == 2);
	/* a find that answers the last possible index: the walks stop there
	 * (no index + 1 overflow), the trap walk and `odi probe bridge`'s */
	fake_reset();
	fake_rg.acl_gone = 3;
	CHECK(dp_mgmt_check(h, o) == 1 && fake.nsets == 1);
	{
		struct hw_ro ro = hw_readonly(h);
		char *pb = NULL;
		size_t pn = 0;
		FILE *po = open_memstream(&pb, &pn);

		CHECK(po != NULL);
		if (po) {
			probe_bridge(&ro, po);
			fclose(po);
			CHECK(pb && strstr(pb, "rg-acl 2147483647 ") != NULL);
			CHECK(pb && !strstr(pb, "rg-acl -2147483648 "));
			CHECK(pb && !strstr(pb, "rg-acl none"));
			free(pb);
		}
	}
	/* the add fails: -1 */
	setenv("FAKE_RG_FAIL", "rtk_rg_aclFilterAndQos_add", 1);
	CHECK(dp_mgmt_check(h, o) == -1);
	unsetenv("FAKE_RG_FAIL");
	fake_reset();
	/* RG storm and interface finds that answer the last possible index:
	 * `odi probe bridge`'s walks and `odi probe`'s interface walk print
	 * that entry once and stop (no index + 1 overflow or wrap) */
	fake_reset();
	fake_rg.find_last = 1;
	{
		struct hw_ro ro = hw_readonly(h);
		char *pb = NULL;
		size_t pn = 0;
		FILE *po = open_memstream(&pb, &pn);
		const char *p1;

		CHECK(po != NULL);
		if (po) {
			probe_bridge(&ro, po);
			fclose(po);
			p1 = pb ? strstr(pb, "\nrg-storm 2147483647 ") : NULL;
			CHECK(p1 != NULL && !strstr(p1 + 1, "\nrg-storm "));
			p1 = pb ? strstr(pb, "\nrg-intf 2147483647 ") : NULL;
			CHECK(p1 != NULL && !strstr(p1 + 1, "\nrg-intf "));
			CHECK(pb && !strstr(pb, "-2147483648"));
			free(pb);
		}
		pb = NULL;
		pn = 0;
		po = open_memstream(&pb, &pn);
		CHECK(po != NULL);
		if (po) {
			(void)probe_run(&ro, 0, po);
			fclose(po);
			p1 = pb ? strstr(pb, "value index=2147483647 as a LAN interface") : NULL;
			CHECK(p1 != NULL && !strstr(p1 + 1, "value index="));
			free(pb);
		}
	}
	/* a WAN interface (is_wan @0x20) is named as one, not decoded as
	 * a LAN interface */
	fake_reset();
	fake_rg.wan_intf = 1;
	{
		struct hw_ro ro = hw_readonly(h);
		char *pb = NULL;
		size_t pn = 0;
		FILE *po = open_memstream(&pb, &pn);

		CHECK(po != NULL);
		if (po) {
			probe_bridge(&ro, po);
			fclose(po);
			CHECK(pb && strstr(pb, "\nrg-intf 0 vlan=4009 ") != NULL);
			CHECK(pb &&
			      strstr(pb, "\nrg-intf 1 wan type=bridge mac=00:e0:4c:86:70:02\n"));
			CHECK(pb && !strstr(pb, "\nrg-intf 1 vlan="));
			free(pb);
		}
		pb = NULL;
		pn = 0;
		po = open_memstream(&pb, &pn);
		CHECK(po != NULL);
		if (po) {
			(void)probe_run(&ro, 0, po);
			fclose(po);
			CHECK(pb && strstr(pb, "value index=1 is a WAN interface (is_wan @0x20): "
					       "wan_type=3 (bridge) mac=00:e0:4c:86:70:02"));
			CHECK(pb && !strstr(pb, "value index=1 as a LAN interface"));
			free(pb);
		}
	}
	fake_reset();
	fclose(o);
}

static void test_rg(void)
{
	test_rtdrv_rg();
	test_rg_calls();
	test_rg_vlans();
	test_mgmt_trap();
	test_learn_limit();
	test_raw_acl();
}
