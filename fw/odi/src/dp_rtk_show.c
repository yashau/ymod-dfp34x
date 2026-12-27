/* pf_rtk's part of `odi show`, `odi probe` and the debug image's state
 * dumps (datapath.h, "output"). */
#include <string.h>

#include "datapath.h"
#include "dp_rtk.h"
#include "dp_rtk_calls.h"
#include "events.h"
#include "pin.h"
#include "show.h"

/* The switch learns in hardware, so the limit is its own; its most is
 * none (dp_learn_apply). */
void dp_mac_table_line(const struct hw_ro *h, FILE *out)
{
	uint8_t b[RT_BUF_MAX];
	uint32_t max = 0, n = 0, act = 0;
	char e[48];
	int rc;

	fprintf(out, "%-12slearning limit on lan ", "mac table");
	rt_enc(b, RT_DEVINFO);
	if (!(rc = rt_do_get(&h->rt, RT_DEVINFO, b)))
		max = rt_dec_devinfo_learn_max(b);
	rt_enc_l2_limit_get(b, RT_L2_LIMIT_GET, RT_PORT_LAN);
	if (!rc && !(rc = rt_do_get(&h->rt, RT_L2_LIMIT_GET, b)))
		n = rt_dec_l2_limit(b);
	rt_enc_l2_limit_get(b, RT_L2_LIMACT_GET, RT_PORT_LAN);
	if (!rc && !(rc = rt_do_get(&h->rt, RT_L2_LIMACT_GET, b)))
		act = rt_dec_l2_limact(b);
	if (rc)
		fprintf(out, "%s\n", rt_strerr(rc, e, sizeof(e)));
	else if (n >= max && act == RTK_LEARN_FORWARD)
		fprintf(out, "none\n");
	else
		fprintf(out, "%u, then %s\n", n,
			act == RTK_LEARN_DROP      ? "drop"
			: act == RTK_LEARN_FORWARD ? "forward"
						   : "action ?");
}

/* No gets of its own: with pf_rtk the switch's, which odi probe makes, are
 * all there is. */
void dp_probe(const struct hw_ro *h, enum dp_probe_at at, int verbose, FILE *out)
{
	(void)h;
	(void)at;
	(void)verbose;
	(void)out;
}

/* PVIDs, the VLAN function and the LAN PVID's VLAN; br0's MAC in the L2
 * table (pf_rtk's static entry, FID 0); odi's rules to the CPU; whether the
 * LAN port is on; each port's ingress. The raw ACLs are switch_acls's. */
void dp_state(const struct hw_ro *h, FILE *out)
{
	uint8_t b[RT_BUF_MAX], mac[6];
	uint32_t vid, cpu, en = 0;
	char s[3][16], e[48];
	int rc, r2;

	rc = probe_get(&h->rt, RT_PVID_GET, b, 0x34, RT_PORT_LAN);
	vid = rt_dec_pvid(b);
	r2 = probe_get(&h->rt, RT_PVID_GET, b, 0x34, RT_PORT_CPU);
	cpu = rt_dec_pvid(b);
	fprintf(out, "pvid lan=%s cpu=%s", probe_num(rc, vid, s[0], sizeof(s[0])),
		probe_num(r2, cpu, s[1], sizeof(s[1])));
	rt_enc(b, RT_VLAN_EN_GET);
	r2 = rt_do_get(&h->rt, RT_VLAN_EN_GET, b);
	fprintf(out, " vlan-function=%s\n", probe_num(r2, rt_be32(b + 0x2c), s[0], sizeof(s[0])));
	if (!rc) {
		rc = probe_get(&h->rt, RT_VLAN_PORT_GET, b, 0, vid);
		fprintf(out, "vlan %u member=%s untag=%s", vid,
			probe_num(rc, rt_be32(b + 0x10), s[0], sizeof(s[0])),
			probe_num(rc, rt_be32(b + 0x14), s[1], sizeof(s[1])));
		rc = probe_get(&h->rt, RT_VLAN_FID_GET, b, 0, vid);
		fprintf(out, " fid=%s\n", probe_num(rc, rt_be32(b + 8), s[0], sizeof(s[0])));
	}
	if (pin_br0_mac(h->read_file, h->ctx, mac)) {
		fprintf(out, "l2 br0: no MAC\n");
	} else {
		rt_enc(b, RT_L2_ADDR_GET);
		memcpy(b + RT_L2_UCAST + 4, mac, 6);
		if ((rc = rt_do_get(&h->rt, RT_L2_ADDR_GET, b)))
			fprintf(out, "l2 br0: miss (%s)\n", rt_strerr(rc, e, sizeof(e)));
		else
			fprintf(out, "l2 br0: port=%u flags=0x%x index=%u\n",
				rt_be32(b + RT_L2_UCAST + 0x14), rt_be32(b + RT_L2_UCAST + 0x1c),
				rt_be32(b + RT_L2_UCAST + 0x2c));
	}
	rtk_traps(h, out);
	rc = ev_port_admin_get(h, &en);
	fprintf(out, "lan port enabled=%s\n", probe_num(rc, en, s[0], sizeof(s[0])));
	probe_ingress(h, out);
}

#ifdef ODI_DEBUG
/* pf_rtk keeps no VLAN table and no meters beside the switch's. */
void dp_dbg_vlans(const struct hw_ro *h, FILE *out)
{
	(void)h;
	(void)out;
}

void dp_dbg_meters(const struct hw_ro *h, uint32_t n, FILE *out)
{
	(void)h;
	(void)n;
	(void)out;
}
#endif
