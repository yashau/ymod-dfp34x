/* RG's part of `odi show`, `odi probe` and the debug image's state dumps
 * (datapath.h, "output"). */
#include <errno.h>
#include <string.h>

#include "datapath.h"
#include "dbg.h"
#include "dns.h"
#include "dp_rg_calls.h"
#include "pin.h"
#include "pvid.h"
#include "show.h"
#include "util.h"

static const char *rterr(int rc)
{
	static char b[48];

	return rt_strerr(rc, b, sizeof(b));
}

/* probe_get for an RG call. */
static int rg_get(const struct rtio *rt, enum rg_call c, uint8_t *b, unsigned off, uint32_t v)
{
	rt_enc_rg(b, c);
	rt_put32(b + off, v);
	return rt_do_rg_get(rt, c, b);
}

/* MAC table: RG learns the LAN port's MACs in software, so the limit
 * is RG's (dp_rg_calls.h, rt_enc_rg_salimit_set); -1 is none. */
void dp_mac_table_line(const struct hw_ro *h, FILE *out)
{
	static uint8_t b[RT_BUF_MAX];
	uint32_t act;
	int32_t lim;
	int rc;

	fprintf(out, "%-12s", "mac table");
	rt_enc_rg_salimit_get(b, RT_PORT_LAN);
	if ((rc = rt_do_rg_get(&h->rt, RT_RG_SALIMIT_GET, b))) {
		fprintf(out, "RG learning limit on lan %s", rterr(rc));
	} else {
		rt_dec_rg_salimit(b, &lim, &act);
		if (lim < 0)
			fprintf(out, "RG learning limit on lan none");
		else
			fprintf(out, "RG learning limit on lan %d, then %s", (int)lim,
				act == RT_RG_SA_DROP ? "drop" : "action ?");
	}
	fprintf(out, "%s\n", rt_rg_call(RT_RG_SALIMIT_GET)->verified ? "" : "  [unverified]");
}

static void probe_learn(const struct hw_ro *h, int verbose, FILE *out)
{
	uint8_t b[RT_BUF_MAX];

	rt_enc_rg_salimit_get(b, RT_PORT_LAN);
	if (!probe_call(h, rt_rg_call(RT_RG_SALIMIT_GET), b, "port 0",
			"diag rg get softwareSourceAddrLearningLimit port_idx 0", verbose, out))
		fprintf(out, "    value limit=%d (@0x0, -1 none) action=%u (@0x4, 2 drop)\n",
			(int)(int32_t)rt_be32(b), rt_be32(b + 4));
}

static void probe_calls(const struct hw_ro *h, int verbose, FILE *out)
{
	uint8_t b[RT_BUF_MAX];
	char args[48];
	int p;

	/* The bridge-mode capture's calls, raw (the layouts are from diag
	 * disassembly), then the summary dp_state makes of them. */
	for (p = 0; p < 2; p++) {
		int port = p ? RT_PORT_CPU : RT_PORT_LAN;

		snprintf(args, sizeof(args), "port %d", port);
		rt_enc_rg(b, RT_RG_PVID_GET);
		rt_put32(b, (uint32_t)port);
		probe_call(h, rt_rg_call(RT_RG_PVID_GET), b, args, "pvid @0x4", verbose, out);
	}
	rt_enc(b, RT_VLAN_PORT_GET);
	rt_put32(b, 4009);
	probe_call(h, &rt_calls[RT_VLAN_PORT_GET], b, "vid 4009", "member @0x10, untag @0x14",
		   verbose, out);
	rt_enc(b, RT_VLAN_FID_GET);
	rt_put32(b, 4009);
	probe_call(h, &rt_calls[RT_VLAN_FID_GET], b, "vid 4009", "fid @0x8", verbose, out);
	rt_enc(b, RT_VLAN_EN_GET);
	probe_call(h, &rt_calls[RT_VLAN_EN_GET], b, "", "enable @0x2c", verbose, out);
	rt_enc_rg(b, RT_RG_CVLAN_GET);
	rt_put32(b, 4009);
	probe_call(h, rt_rg_call(RT_RG_CVLAN_GET), b, "vid 4009",
		   "ivl @0x4, member @0x8, untag @0xc", verbose, out);
	rt_enc_rg(b, RT_RG_STORM_FIND);
	if (!probe_call(h, rt_rg_call(RT_RG_STORM_FIND), b, "index 0 @0x10", NULL, verbose, out))
		fprintf(out,
			"    value rg storm index=%u valid=%u (@0x0) port=%u (@0x4) type=%u (@0x8) "
			"meter=%u (@0xc)\n",
			rt_be32(b + 0x10), rt_be32(b), rt_be32(b + 4), rt_be32(b + 8),
			rt_be32(b + 0xc));
	rt_enc_rg(b, RT_RG_METER_GET);
	if (!probe_call(h, rt_rg_call(RT_RG_METER_GET), b, "meter 0", NULL, verbose, out))
		fprintf(out, "    value rg meter 0 rate=%u (@0x4, kbps) ifg=%u (@0x8)\n",
			rt_be32(b + 4), rt_be32(b + 8));
	rt_enc_rg(b, RT_RG_ACL_FIND);
	probe_call(h, rt_rg_call(RT_RG_ACL_FIND), b, "index 0 @0x1a0", NULL, 1, out);
}

/* What omci_app last wrote to RG's hybrid PPTP port mask with its delif
 * (pin.h; mib_EthUni: 1 << the PON port, plus 1 << each UNI port set to
 * bridged). */
static void probe_port(const struct hw_ro *h, FILE *out)
{
	char b[32];
	long n;

	/* omci_app's mib_EthUni.so echoes the mask there and ignores the
	 * result; the 2IY3's kernel RG has no such entry (absent) */
	n = h->read_file(h->ctx, "/proc/rg/hybrid_pptp_portmask", b, sizeof(b) - 1);
	if (n == -ENOENT) {
		fprintf(out, "pin hybrid_pptp_portmask: absent\n");
		return;
	}
	if (n < 0) {
		fprintf(out, "pin hybrid_pptp_portmask: unreadable (%s)\n", strerror((int)-n));
		return;
	}
	b[n] = 0;
	b[strcspn(b, "\r\n")] = 0;
	fprintf(out, "pin hybrid_pptp_portmask: %s\n", b);
}

static void probe_setup(const struct hw_ro *h, FILE *out)
{
	uint8_t b[RT_BUF_MAX];
	char args[48], diag[96];
	int t, p;

	/* RG: what odi init's rtk_rg_initParam_set and
	 * rtk_rg_lanInterface_add left (dp_rg.c). The same lines on a stock
	 * boot show what stock's Init_rg_api and Init_RG_ELan set. */
	rt_enc_rg(b, RT_RG_INIT_GET);
	if (!probe_call(h, rt_rg_call(RT_RG_INIT_GET), b, "", "diag rg get init", 1, out)) {
		struct rt_rg_init ri;

		rt_dec_rg_init(b, &ri);
		fprintf(out,
			"    value igmp_snooping=%u mac_based_tag=%u wan_gpon_mode=%u "
			"ivl_multicast=%u (@0x0)\n"
			"    value fwd_vlan cpu=%u cpu_svlan=%u proto_block=%u bind_internet=%u "
			"bind_other=%u (@0x4..0x14)\n",
			ri.igmp_snooping, ri.mac_based_tag, ri.wan_gpon_mode, ri.ivl_multicast,
			ri.fwd_vlan_cpu, ri.fwd_vlan_cpu_svlan, ri.fwd_vlan_proto_block,
			ri.fwd_vlan_bind_internet, ri.fwd_vlan_bind_other);
	}
	/* each interface from index 0 on: the call answers the index it
	 * found @0x188; stop at an error or an index that does not move on */
	for (t = 0, p = 0; t < RT_RG_MAX_INTF; t++) {
		struct rt_rg_lan l;
		char a[16], m[16];
		int32_t got;

		snprintf(args, sizeof(args), "index %d @0x188", p);
		rt_enc_rg_intf_find(b, p);
		snprintf(diag, sizeof(diag), "diag rg get intf entry %d", p);
		if (probe_call(h, rt_rg_call(RT_RG_INTF_FIND), b, args, diag, 1, out))
			break;
		got = rt_dec_rg_intf_idx(b);
		if (rt_dec_rg_intf_is_wan(b)) {
			uint32_t wt;
			uint8_t wm[6];

			rt_dec_rg_wan(b, &wt, wm);
			fprintf(out,
				"    value index=%d is a WAN interface (is_wan @0x20): wan_type=%u "
				"(%s) mac=%02x:%02x:%02x:%02x:%02x:%02x (@0x24, @0x28)\n",
				got, wt, wt < 8 ? rt_wan_type_names[wt] : "?", wm[0], wm[1], wm[2],
				wm[3], wm[4], wm[5]);
		} else {
			rt_dec_rg_lan(b + RT_RG_INTF_LANCONF, &l);
			fmt_ipv4(l.ip, a, sizeof(a));
			fmt_ipv4(l.mask, m, sizeof(m));
			fprintf(out,
				"    value index=%d as a LAN interface (@0x24..): ip_version=%u "
				"mac=%02x:%02x:%02x:%02x:%02x:%02x ip=%s mask=%s\n"
				"    value ports=0x%x untagged=0x%x vlan=%u pri_enable=%u pri=%d "
				"mtu=%u ivl=%u\n",
				got, l.ip_version, l.gmac[0], l.gmac[1], l.gmac[2], l.gmac[3],
				l.gmac[4], l.gmac[5], a, m, l.port_mask, l.untag_mask, l.vlan,
				l.vlan_pri_enable, l.vlan_pri, l.mtu, l.ivl);
		}
		if (got < p || got >= RT_RG_MAX_INTF || !rt_walk_next(got, &p))
			break;
	}
}

void dp_probe(const struct hw_ro *h, enum dp_probe_at at, int verbose, FILE *out)
{
	switch (at) {
	case DP_PROBE_LEARN: probe_learn(h, verbose, out); break;
	case DP_PROBE_CALLS: probe_calls(h, verbose, out); break;
	case DP_PROBE_PORT: probe_port(h, out); break;
	case DP_PROBE_SETUP: probe_setup(h, out); break;
	default: break;
	}
}

static uint32_t fnv32(const uint8_t *b, unsigned n)
{
	uint32_t h = 2166136261u;
	unsigned k;

	for (k = 0; k < n; k++)
		h = (h ^ b[k]) * 16777619u;
	return h;
}

/* The RG ACLs (#51's decoders), from index 0: the call answers the rule
 * at the index asked or the next one, and an error past the last. The
 * management trap is the one with fields 0x81 (ingress port, DMAC) and
 * br0's MAC. The checksum covers the whole entry, for what is not
 * decoded. */
static void rg_acls(const struct hw_ro *h, FILE *out)
{
	uint8_t b[RT_BUF_MAX];
	struct rt_rg_acl a;
	int32_t idx = 0, got;
	int n, rc = 0, last = 0;

	/* n counts the entries printed, the last one too */
	for (n = 0; n < 64 && !last; n++) {
		rt_enc_rg_acl_find(b, idx);
		if ((rc = rt_do_rg_get(&h->rt, RT_RG_ACL_FIND, b)))
			break;
		if ((got = rt_dec_rg_acl_idx(b)) < idx)
			break;
		rt_dec_rg_acl(b, &a);
		fprintf(out,
			"rg-acl %d weight=%u fields=0x%x/0x%x ports=0x%x ethertype=0x%x "
			"dmac=%02x:%02x:%02x:%02x:%02x:%02x action=%u qos=0x%x meter=%u "
			"sum=%08x\n",
			got, a.weight, a.fields_hi, a.fields_lo, a.port_mask, a.ethertype,
			a.dmac[0], a.dmac[1], a.dmac[2], a.dmac[3], a.dmac[4], a.dmac[5], a.action,
			a.qos_actions, a.share_meter, fnv32(b, RT_RG_ACL_IDX));
		last = !rt_walk_next(got, &idx);
	}
	if (!n)
		fprintf(out, "rg-acl none (%s)\n", rc ? rterr(rc) : "-");
}

/* PVIDs (switch and RG) of the LAN and CPU ports, VLAN
 * membership/untag/FID (switch and RG) of VIDs 4009, 4001, the OLT's (as
 * kept in odi.pvid) and the LAN PVID, the VLAN function, br0's MAC in the L2
 * table, RG storm control and its meters, the RG ACLs, the management trap
 * among them, each port's ingress, and the RG interfaces (as LAN
 * interfaces). */
void dp_state(const struct hw_ro *h, FILE *out)
{
	static const int ports[] = { RT_PORT_LAN, RT_PORT_CPU };
	uint8_t b[RT_BUF_MAX], mac[6];
	uint32_t vids[4] = { 4009, 4001 }, meters[64], lanpvid = 0;
	unsigned nv = 2, nm = 0, k, j, p;
	char s[3][16];
	int rc, r2;

	fprintf(out, "pvid");
	for (p = 0; p < 2; p++) {
		rc = probe_get(&h->rt, RT_PVID_GET, b, 0x34, (uint32_t)ports[p]);
		if (!rc && !p)
			lanpvid = rt_dec_pvid(b);
		fprintf(out, " %s=%s", p ? "cpu" : "lan",
			probe_num(rc, rt_dec_pvid(b), s[0], sizeof(s[0])));
	}
	for (p = 0; p < 2; p++) {
		rc = rg_get(&h->rt, RT_RG_PVID_GET, b, 0, (uint32_t)ports[p]);
		fprintf(out, " rg-%s=%s", p ? "cpu" : "lan",
			probe_num(rc, rt_be32(b + 4), s[0], sizeof(s[0])));
	}
	rt_enc(b, RT_VLAN_EN_GET);
	rc = rt_do_get(&h->rt, RT_VLAN_EN_GET, b);
	fprintf(out, " vlan-function=%s\n", probe_num(rc, rt_be32(b + 0x2c), s[0], sizeof(s[0])));
	if ((vids[nv] = (uint32_t)pv_load()))
		nv++;
	for (k = 0; k < nv && lanpvid && vids[k] != lanpvid; k++)
		;
	if (lanpvid && k == nv)
		vids[nv++] = lanpvid;
	for (k = 0; k < nv; k++) {
		rc = probe_get(&h->rt, RT_VLAN_PORT_GET, b, 0, vids[k]);
		fprintf(out, "vlan %u member=%s untag=%s", vids[k],
			probe_num(rc, rt_be32(b + 0x10), s[0], sizeof(s[0])),
			probe_num(rc, rt_be32(b + 0x14), s[1], sizeof(s[1])));
		rc = probe_get(&h->rt, RT_VLAN_FID_GET, b, 0, vids[k]);
		fprintf(out, " fid=%s", probe_num(rc, rt_be32(b + 8), s[0], sizeof(s[0])));
		rc = rg_get(&h->rt, RT_RG_CVLAN_GET, b, 0, vids[k]);
		fprintf(out, " rg ivl=%s member=%s untag=%s\n",
			probe_num(rc, rt_be32(b + 4), s[0], sizeof(s[0])),
			probe_num(rc, rt_be32(b + 8), s[1], sizeof(s[1])),
			probe_num(rc, rt_be32(b + 12), s[2], sizeof(s[2])));
	}
	if (pin_br0_mac(h->read_file, h->ctx, mac)) {
		fprintf(out, "l2 br0: no MAC\n");
	} else {
		for (k = 0; k < 2; k++) {
			uint32_t vid = k ? 4009 : lanpvid, fid;

			if (!vid || (k && vid == lanpvid))
				continue;
			/* RG keeps br0's MAC as an SVL entry in the VLAN's
			 * FID, so look it up there (flags 0: by FID) */
			if ((rc = probe_get(&h->rt, RT_VLAN_FID_GET, b, 0, vid))) {
				fprintf(out, "l2 br0 vid %u: no fid (%s)\n", vid, rterr(rc));
				continue;
			}
			fid = rt_be32(b + 8);
			rt_enc(b, RT_L2_ADDR_GET);
			memcpy(b + RT_L2_UCAST + 4, mac, 6);
			rt_put32(b + RT_L2_UCAST + 0xc, fid);
			if ((rc = rt_do_get(&h->rt, RT_L2_ADDR_GET, b)))
				fprintf(out, "l2 br0 vid %u fid %u: miss (%s)\n", vid, fid,
					rterr(rc));
			else
				/* no checksum: the entry's age would change it */
				fprintf(out, "l2 br0 vid %u fid %u: port=%u flags=0x%x index=%u\n",
					vid, fid, rt_be32(b + RT_L2_UCAST + 0x14),
					rt_be32(b + RT_L2_UCAST + 0x1c),
					rt_be32(b + RT_L2_UCAST + 0x2c));
		}
	}
	/* RG storm control, then the share meters it names */
	{
		int32_t idx = 0, got;
		int n, last = 0;

		rc = 0;
		for (n = 0; n < 64 && !last; n++) {
			if ((rc = rg_get(&h->rt, RT_RG_STORM_FIND, b, 0x10, (uint32_t)idx)))
				break;
			if ((got = (int32_t)rt_be32(b + 0x10)) < idx)
				break;
			fprintf(out, "rg-storm %d valid=%u port=%u type=%u meter=%u\n", got,
				rt_be32(b), rt_be32(b + 4), rt_be32(b + 8), rt_be32(b + 0xc));
			for (j = 0; j < nm && meters[j] != rt_be32(b + 0xc); j++)
				;
			if (j == nm)
				meters[nm++] = rt_be32(b + 0xc);
			last = !rt_walk_next(got, &idx);
		}
		if (!n)
			fprintf(out, "rg-storm none (%s)\n", rc ? rterr(rc) : "-");
	}
	/* each with the switch meter's unit and bucket (burst, bytes), which
	 * rtk_rg_shareMeter_get does not give. The rate's unit is the
	 * meter's mode: kbps in bit mode, held in steps of 8 kbps (the switch
	 * keeps rate >> 3), pps in packet mode */
	for (j = 0; j < nm; j++) {
		const char *unit;

		rt_enc_meter_mode_get(b, (int)meters[j]);
		unit = rt_do_get(&h->rt, RT_METER_MODE_GET, b) ? "(unit ?)"
		       : rt_dec_meter_mode(b)                  ? "pps"
							       : "kbps";
		r2 = rg_get(&h->rt, RT_RG_METER_GET, b, 0, meters[j]);
		fprintf(out, "rg-meter %u rate=%s %s ifg=%s ", meters[j],
			probe_num(r2, rt_be32(b + 4), s[0], sizeof(s[0])), unit,
			probe_num(r2, rt_be32(b + 8), s[1], sizeof(s[1])));
		rt_enc_meter_bucket_get(b, (int)meters[j]);
		r2 = rt_do_get(&h->rt, RT_METER_BUCKET_GET, b);
		fprintf(out, "bucket=%s\n",
			probe_num(r2, rt_dec_meter_bucket(b), s[0], sizeof(s[0])));
	}
	rg_acls(h, out);
	probe_ingress(h, out);
	/* the RG interfaces: LAN ones decoded (#50), WAN ones (is_wan) named */
	{
		int32_t idx = 0, got;
		int n, last = 0;

		rc = 0;
		for (n = 0; n < RT_RG_MAX_INTF && !last; n++) {
			struct rt_rg_lan l;
			char a[16], m[16];

			rt_enc_rg_intf_find(b, idx);
			if ((rc = rt_do_rg_get(&h->rt, RT_RG_INTF_FIND, b)))
				break;
			if ((got = rt_dec_rg_intf_idx(b)) < idx)
				break;
			if (rt_dec_rg_intf_is_wan(b)) {
				uint32_t wt;
				uint8_t wm[6];

				rt_dec_rg_wan(b, &wt, wm);
				fprintf(out, "rg-intf %d wan type=%s mac=%02x:%02x:%02x:%02x:%02x:%02x\n",
					got, wt < 8 ? rt_wan_type_names[wt] : "?", wm[0], wm[1],
					wm[2], wm[3], wm[4], wm[5]);
			} else {
				rt_dec_rg_lan(b + RT_RG_INTF_LANCONF, &l);
				fmt_ipv4(l.ip, a, sizeof(a));
				fmt_ipv4(l.mask, m, sizeof(m));
				fprintf(out,
					"rg-intf %d vlan=%u ports=0x%x untag=0x%x ivl=%u ip=%s/%s "
					"mtu=%u\n",
					got, l.vlan, l.port_mask, l.untag_mask, l.ivl, a, m, l.mtu);
			}
			last = !rt_walk_next(got, &idx);
		}
		if (!n)
			fprintf(out, "rg-intf none (%s)\n", rc ? rterr(rc) : "-");
	}
}

#ifdef ODI_DEBUG
void dp_dbg_vlans(const struct hw_ro *h, FILE *out)
{
	const struct rtio *rt = &h->rt;
	uint8_t b[RT_BUF_MAX];
	struct dbg_run r = { 0 };
	char line[160];
	unsigned k;
	int rc;

	r.out = out;
	r.what = "rg-vlan";
	for (k = 0; k < 4096; k++) {
		if ((rc = rg_get(rt, RT_RG_CVLAN_GET, b, 0, k)))
			snprintf(line, sizeof(line), "?(%s)", rterr(rc));
		else
			snprintf(line, sizeof(line), "ivl=%u member=0x%x untag=0x%x",
				 rt_be32(b + 4), rt_be32(b + 8), rt_be32(b + 12));
		dbg_run_add(&r, k, line);
	}
	dbg_run_end(&r);
}

void dp_dbg_meters(const struct hw_ro *h, uint32_t n, FILE *out)
{
	const struct rtio *rt = &h->rt;
	uint8_t b[RT_BUF_MAX];
	struct dbg_run r = { 0 };
	char line[160];
	unsigned k;
	int rc;

	r.out = out;
	/* RG's share meters are the switch's: only the indices the switch
	 * reports are read. RG logs every failed read in the kernel log
	 * (RT_ERR_RG_SHAREMETER_GET_FAILED: the switch's get failed under
	 * it); 64 reads flooded the kernel log the O5 capture keeps. Should
	 * RG still refuse one, the walk stops there: one line, not a flood. */
	r.what = "rg-meter";
	for (k = 0; k < n; k++) {
		if ((rc = rg_get(rt, RT_RG_METER_GET, b, 0, k))) {
			dbg_run_end(&r);
			fprintf(out, "rg-meter %u: ?(%s); the rest not read\n", k, rterr(rc));
			break;
		}
		snprintf(line, sizeof(line), "rate=%u ifg=%u", rt_be32(b + 4), rt_be32(b + 8));
		dbg_run_add(&r, k, line);
	}
	dbg_run_end(&r);
}
#endif
