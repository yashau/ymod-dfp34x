/* The OLT's upstream rules for the LAN port, from pf_rg's dump in the
 * kernel log (l2hint.h). */
#include "l2hint.h"

#include <string.h>

#include "util.h"

static struct {
	int on, app_uni0, n;
	enum { D_NONE, D_RULES, D_END, D_AGGR, D_OVER } dump; /* the scan's own, below */
	int have, us, index, cvid, uni, assign, ponvid; /* the rule being read */
	struct l2rule r[L2_MAX];
	int whole; /* its dump's last line was read */
	struct l2set set;
} sc;

void l2_scan_start(void)
{
	memset(&sc, 0, sizeof(sc));
	sc.on = 1;
	sc.app_uni0 = 1;
}

/* the decimal number p starts with, after spaces; -1 none; capped well
 * above any VID, port or rule index */
static long lead_num(const char *p)
{
	long v = 0;
	int any = 0;

	while (*p == ' ')
		p++;
	for (; *p >= '0' && *p <= '9' && v < 10000000; p++, any = 1)
		v = v * 10 + (*p - '0');
	return any ? v : -1;
}

static const char *after(const char *line, const char *key)
{
	const char *p = strstr(line, key);

	return p ? p + strlen(key) : NULL;
}

static int vids_cmp(const struct l2vids *a, const struct l2vids *b)
{
	return a->cvid != b->cvid ? (a->cvid > b->cvid ? 1 : -1)
				  : (a->ponvid > b->ponvid) - (a->ponvid < b->ponvid);
}

static void set_add(struct l2set *s, int cvid, int ponvid)
{
	const struct l2vids v = { cvid, ponvid };
	int i = 0, k;

	while (i < s->n && vids_cmp(&s->v[i], &v) < 0)
		i++;
	if (i < s->n && !vids_cmp(&s->v[i], &v))
		return;
	if (s->n == L2_SET) {
		s->over = 1;
		return;
	}
	for (k = s->n++; k > i; k--)
		s->v[k] = s->v[k - 1];
	s->v[i] = v;
}

/* The rule read so far, kept when it is upstream and for UNI 0: its own
 * UNI filter, else its service's uniMask. */
static void commit(void)
{
	if (sc.have && sc.us && (sc.uni >= 0 ? sc.uni == 0 : sc.app_uni0)) {
		if (sc.n < L2_MAX) {
			sc.r[sc.n].index = sc.index;
			sc.r[sc.n].cvid = sc.cvid;
			sc.r[sc.n].ponvid = sc.ponvid;
		}
		sc.n++;
		set_add(&sc.set, sc.cvid, sc.ponvid);
	}
	sc.have = 0;
}

static int vid_ok(long v)
{
	return v >= 0 && v <= 4095;
}

/* An upstream Ctag VID action whose "Ctag VID: N" line is the VID the
 * rule sends to the PON: Assign, and the copies (pf_rg fills the VID
 * from omci_app's rule for them too); not Transparent. pf_rg prints the
 * VID line after every upstream action. */
static int vid_action(const char *p)
{
	static const char *const acts[] = { "Assign", "Copy from 1st tag", "Copy from 2nd tag",
					    "Assign from internal VID" };
	size_t i, k = strcspn(p, "\r\n");

	while (k && p[k - 1] == ' ')
		k--;
	for (i = 0; i < sizeof(acts) / sizeof(acts[0]); i++)
		if (strlen(acts[i]) == k && !strncmp(p, acts[i], k))
			return 1;
	return 0;
}

/* What a read of /proc/omci/l2 prints: omcidrv.ko's first line, then
 * pf_rtl96xx_DumpL2Serv's, of pf_rg.ko (2IY3) or pf_rtk.ko (2C3). %d: a
 * number, %x: a hex one, %p: a port list, %a: a word of dump_act, %c: a
 * column for each port. An "Application ID" line goes on with a
 * "usCf[%d]=%u " for each port. On the 2C3 a list with no last line of its
 * own (dump_aggr) follows the "End." line. */
static const char dump_first[] = "=======L2 Rule for UNI===========";
static const char dump_end[] = "=======================================End.";
static const char dump_aggr_first[] = "======== OMCI L2 Aggregated Rule ============";
static const char dump_uscf[] = "usCf[%d]=%d ";
static const char *const dump_app[] = {
	"Application ID: %d, uniMask: %d, dsCf=%d ",
	"Application ID: %d, uniMask: %d, dsCf=%d, dsACL=%d ",
};
static const char *const dump_fmt[] = {
	"======== OMCI L2 Service Rule ============",
	"==========================================",
	"###################################",
	"Index: %d",
	"      direction: Upstream",
	"      direction: Downstream",
	"         TagVID: %d",
	"         TagPri: %d",
	"        IntrPri: %d",
	"          S Bit: %d",
	"          C Bit: %d",
	"            UNI: %d",
	"  TOS/TC/GEMIDX: %d",
	"      EtherType: 0x%x",
	"Upstream action: ",
	"Downstream action: ",
	"Stag action: %a",
	"Stag VID action: %a",
	"Stag VID: %d",
	"Stag PRI action: %a",
	"Stag PRI: %d",
	"Ctag action: %a",
	"Ctag VID action: %a",
	"Ctag VID: %d",
	"Ctag PRI action: %a",
	"Ctag PRI: %d",
	"SID action: %a",
	"Assign ID: %d",
	"Classf PRI action: %a",
	"CF PRI: %d",
	"UNI action: %a",
	"UNI ports: %p",
	"DSCP remarking action: %a",
	"Drop action: %a",
	"logging action: %a",
	"logging index: %d",
	/* the 2C3's */
	"",
	"Not: enable",
	"Not: disable",
	"Direction: Upstream",
	"Direction: Downstream",
	"         TagVID: (%d,0x%x)",
	"         TagPri: (%d,0x%x)",
	"        IntrPri: (%d,0x%x)",
	"          S Bit: (%d,0x%x)",
	"          C Bit: (%d,0x%x)",
	"            UNI: (%d,0x%x)",
	"  TOS/TC/GEMIDX: (%d,0x%x)",
	"            DEI: (%d,0x%x)",
	"ACLHitLatchIndex: (%d,0x%x)",
	"  Inner Tag PRI: (%d,0x%x)",
	"  Inner Tag CFI: (%d,0x%x)",
	"  Inner Tag VID: (%d,0x%x)",
	"           IGMP: (%d,0x%x)",
	"            MLD: (%d,0x%x)",
	"         IP4 MC: (%d,0x%x)",
	"         IP6 MC: (%d,0x%x)",
	"         WAN IF: (%d,0x%x)",
	"       IP Range: (%d,0x%x)",
	"      PortRange: (%d,0x%x)",
	"  CFACLHitIndex: (%d,0x%x)",
	"    IntVidTagIf: (%d,0x%x)",
	"       IGMP/MLD: (%d,0x%x)",
	"           IPMC: (%d,0x%x)",
	"           IPv6: (%d,0x%x)",
	"           IPv4: (%d,0x%x)",
	"          PPPOE: (%d,0x%x)",
	"      EtherType: (0x%x,0x%x)",
	"      STPID Sel: (0x%x,0x%x)",
	"            DEI: (0x%x,0x%x)",
	" EtherType/Ctag: (0x%x,0x%x)",
	"======== OMCI CF Rule Priority ============",
	"cfRule[%d] rule_pri %d, level %d",
};
static const char *const dump_aggr[] = {
	"",
	"dsFlowId=%d, id=%d, uniMask=%x, cfIdx=%d, outerVID=%d",
	"dsFlowId=%d, id=%d, uniMask=%x, cfIdx=%d, outerVID=UNTAG",
	"DS UNI port:   %c",
	"               %c",
	"Translate Mode: %c",
	"Translate VID: %c",
	"LUT CF IDX   : %c",
};
static const char *const dump_act[] = {
	"No operation",
	"VS_TPID",
	"TPID_8100",
	"Tagging",
	"C2S translate",
	"SP2C translate",
	"Delete",
	"Transparent",
	"Assign",
	"Copy from 1st tag",
	"Copy from 2nd tag",
	"Assign from internal VID",
	"Assign from internal priority",
	"Assign from destination MAC",
	"ASSIGN to SID",
	"Follow switch core",
	"Forward",
	"Force forward",
	"DISABLE",
	"ENABLE",
	/* the 2C3's */
	"Stag_TPID",
	"VS_TPID2",
	"Action disable",
	"LUT learning",
	"Assign from DSCP priority",
	"ASSIGN to QID",
};
static const char dump_col[][7] = { "      ", "----- ", "  N/A ", "  LUT ",
				    " SP2C ", "  ERR ", "UNTAG " };

/* What follows the port column s starts with, a word of dump_col or a
 * "%5d "; NULL when it is none. */
static const char *column(const char *s)
{
	size_t k, d;

	for (k = 0; k < sizeof(dump_col) / sizeof(dump_col[0]); k++)
		if (!strncmp(s, dump_col[k], strlen(dump_col[k])))
			return s + strlen(dump_col[k]);
	k = strspn(s, " ");
	k += s[k] == '-';
	d = strspn(s + k, "0123456789");
	return d && k + d >= 5 && s[k + d] == ' ' ? s + k + d + 1 : NULL;
}

/* What follows the text fmt describes at the start of s; NULL when s does
 * not start with it. */
static const char *match(const char *s, const char *fmt)
{
	const char *p;
	size_t k;

	for (; *fmt; fmt++) {
		if (*fmt != '%') {
			if (*s++ != *fmt)
				return NULL;
			continue;
		}
		switch (*++fmt) {
		case 'a': /* the rest of the line */
			for (k = 0; k < sizeof(dump_act) / sizeof(dump_act[0]); k++)
				if (!strcmp(s, dump_act[k]))
					return s + strlen(s);
			return NULL;
		case 'p':
			s += strspn(s, "0123456789,"); /* none: no port */
			break;
		case 'c':
			while ((p = column(s)))
				s = p;
			break;
		default:
			if (*fmt == 'd' && *s == '-')
				s++;
			if (!(k = strspn(s, *fmt == 'x' ? "0123456789abcdef" : "0123456789")))
				return NULL;
			s += k;
		}
	}
	return s;
}

/* s is, to its last character, one of the n lines of fmt */
static int is_line(const char *s, const char *const *fmt, size_t n)
{
	const char *p;

	for (; n; n--, fmt++)
		if ((p = match(s, *fmt)) && !*p)
			return 1;
	return 0;
}

/* s is an "Application ID" line */
static int app_line(const char *s)
{
	const char *p, *q;
	size_t i;

	for (i = 0; i < sizeof(dump_app) / sizeof(dump_app[0]); i++) {
		for (p = match(s, dump_app[i]); p && (q = match(p, dump_uscf));)
			p = q;
		if (p && !*p)
			return 1;
	}
	return 0;
}

/* Whether line, not a first one, is of the dump the scan asked for: the
 * first in the scan. */
static int own_dump(const char *line)
{
	switch (sc.dump) {
	case D_RULES:
		if (strcmp(line, dump_end))
			return is_line(line, dump_fmt, sizeof(dump_fmt) / sizeof(dump_fmt[0])) ||
			       app_line(line);
		sc.dump = D_END;
		sc.whole = 1;
		return 1;
	case D_END:
		if (strcmp(line, dump_aggr_first))
			return 0;
		sc.dump = D_AGGR;
		return 1;
	case D_AGGR: return is_line(line, dump_aggr, sizeof(dump_aggr) / sizeof(dump_aggr[0]));
	default: return 0;
	}
}

static void parse(const char *line)
{
	const char *p;
	long v;

	if ((p = after(line, "uniMask: "))) {
		commit();
		sc.app_uni0 = (int)(lead_num(p) & 1);
	} else if ((p = after(line, "Index: "))) {
		commit();
		sc.have = 1;
		sc.us = sc.assign = 0;
		sc.index = (int)lead_num(p);
		sc.cvid = sc.uni = sc.ponvid = -1;
	} else if (strstr(line, "#####") || strstr(line, "End.")) {
		commit();
	} else if (!sc.have || strstr(line, "=====")) {
		/* pf_rg prints "=====" between "Index: N" and the rule's
		 * direction: it ends nothing */
		return;
	} else if ((p = after(line, "direction: "))) {
		sc.us = !strncmp(p, "Upstream", 8);
	} else if (strstr(line, "Upstream action:")) {
		sc.us = 1;
	} else if (strstr(line, "Downstream action:")) {
		sc.us = 0;
	} else if ((p = after(line, "TagVID: "))) {
		v = lead_num(p);
		sc.cvid = vid_ok(v) ? (int)v : -1;
	} else if ((p = after(line, "UNI: "))) {
		sc.uni = (int)lead_num(p);
	} else if ((p = after(line, "Ctag VID action: "))) {
		sc.assign = vid_action(p);
	} else if (sc.assign && (p = after(line, "Ctag VID: "))) {
		v = lead_num(p);
		sc.ponvid = vid_ok(v) ? (int)v : -1;
		sc.assign = 0;
	}
}

int l2_kmsg(const char *line)
{
	if (!sc.on)
		return 0;
	if (!strcmp(line, dump_first)) {
		if (sc.dump != D_NONE) { /* someone else's read */
			sc.dump = D_OVER; /* l2_scan_end keeps an open rule */
			return 0;
		}
		l2_scan_start(); /* drop what the end of an earlier dump gave */
		sc.dump = D_RULES;
		return 1;
	}
	if (sc.dump <= D_RULES) /* D_NONE: the first line may be lost */
		parse(line);
	return own_dump(line);
}

int l2_scan_end(struct l2rule *r)
{
	if (!sc.on)
		return -1;
	commit();
	sc.on = 0;
	memcpy(r, sc.r, sizeof(sc.r));
	return sc.n;
}

int l2_scan_set(struct l2set *s)
{
	*s = sc.set;
	return sc.whole;
}

int l2set_vid(const struct l2set *s)
{
	int i, v = 0;

	for (i = 0; i < s->n; i++) {
		int p = s->v[i].ponvid >= 0 ? s->v[i].ponvid : s->v[i].cvid;

		if (p < 1 || p > 4094 || (i && p != v))
			return 0;
		v = p;
	}
	return s->over ? 0 : v;
}

static int set_has(const struct l2set *s, const struct l2vids *v)
{
	int i;

	for (i = 0; i < s->n; i++)
		if (!vids_cmp(&s->v[i], v))
			return 1;
	return 0;
}

static int set_same(const struct l2set *a, const struct l2set *b)
{
	int i;

	if (a->over && b->over)
		return 1; /* which pairs were left out is not known */
	if (a->over != b->over || a->n != b->n)
		return 0;
	for (i = 0; i < a->n; i++)
		if (vids_cmp(&a->v[i], &b->v[i]))
			return 0;
	return 1;
}

static void vids_text(int cvid, int ponvid, char *b, size_t cap)
{
	char c[24] = "untagged", p[16] = "as is";

	if (cvid >= 0)
		snprintf(c, sizeof(c), "C-VID %d", cvid);
	if (ponvid >= 0)
		snprintf(p, sizeof(p), "%d", ponvid);
	snprintf(b, cap, "%s -> PON %s", c, p);
}

void l2set_text(const struct l2set *s, const struct l2set *other, char *b, size_t cap)
{
	static const char more[] = ", ...";
	size_t o = 0;
	int common, i;

	snprintf(b, cap, "%s", s->n ? "" : "no rule");
	for (common = 0; common < 2; common++)
		for (i = 0; i < s->n; i++) {
			char t[48];
			size_t l;

			if ((other && set_has(other, &s->v[i])) != common)
				continue;
			vids_text(s->v[i].cvid, s->v[i].ponvid, t, sizeof(t));
			l = strlen(t);
			/* room for a separator and, after it, for more */
			if (o + 2 + l + sizeof(more) > cap) {
				if (o)
					memcpy(b + o, more, sizeof(more));
				return;
			}
			if (o) {
				memcpy(b + o, ", ", 2);
				o += 2;
			}
			memcpy(b + o, t, l + 1);
			o += l;
		}
	if (s->over)
		memcpy(b + o, more, sizeof(more));
}

int l2w_step(struct l2watch *w, const struct l2set *s)
{
	int had = w->have;

	/* no rule before the first ones: the OLT has not provisioned yet */
	if (had ? set_same(&w->base, s) : !s->n) {
		w->pending = 0;
		return L2W_SAME;
	}
	if (!w->pending || !set_same(&w->pend, s)) {
		w->pend = *s;
		w->pending = 1;
		return L2W_WAIT;
	}
	w->pending = 0;
	w->base = *s;
	w->have = 1;
	return had ? L2W_CHANGED : L2W_FIRST;
}

int l2w_save(const struct l2watch *w)
{
	char b[32 + 12 * L2_SET];
	size_t o;
	int i;

	o = (size_t)snprintf(b, sizeof(b), "%d %d\n", w->base.n, w->base.over);
	for (i = 0; i < w->base.n; i++)
		o += (size_t)snprintf(b + o, sizeof(b) - o, "%d %d\n", w->base.v[i].cvid,
				      w->base.v[i].ponvid);
	if (ensure_dir(odi_path(P_RUNDIR)))
		return -1;
	return atomic_write(odi_path(P_L2BASE), b, o) < 0 ? -1 : 0;
}

int l2_save(const struct l2rule *r, int n, int vid)
{
	char b[64 + 40 * L2_MAX];
	size_t o;
	int i;

	o = (size_t)snprintf(b, sizeof(b), "rules %d vid %d\n", n, vid);
	for (i = 0; i < n && i < L2_MAX; i++)
		o += (size_t)snprintf(b + o, sizeof(b) - o, "%d %d %d\n", r[i].index, r[i].cvid,
				      r[i].ponvid);
	if (ensure_dir(odi_path(P_RUNDIR)))
		return -1;
	return atomic_write(odi_path(P_L2RULES), b, o) < 0 ? -1 : 0;
}

/* The next space-separated number of *p, -1 or more; 0 when there is
 * none. */
static int field(const char **p, int *v)
{
	const char *s = *p;
	int neg;

	while (*s == ' ')
		s++;
	neg = *s == '-';
	if (lead_num(s + neg) < 0)
		return 0;
	*v = (int)lead_num(s + neg) * (neg ? -1 : 1);
	s += neg;
	while (*s >= '0' && *s <= '9')
		s++;
	*p = s;
	return *v >= -1;
}

int l2w_load(struct l2watch *w)
{
	char line[96];
	const char *p = line;
	FILE *f = fopen(odi_path(P_L2BASE), "r");
	struct l2set s;
	int n, over, i;

	memset(w, 0, sizeof(*w));
	memset(&s, 0, sizeof(s));
	if (!f)
		return -1;
	if (!fgets(line, sizeof(line), f) || !field(&p, &n) || !field(&p, &over) || n < 0 ||
	    n > L2_SET) {
		fclose(f);
		return -1;
	}
	for (i = 0; i < n; i++) {
		int c, v;

		p = line;
		if (!fgets(line, sizeof(line), f) || !field(&p, &c) || !field(&p, &v))
			break;
		set_add(&s, c, v);
	}
	fclose(f);
	if (s.n != n)
		return -1;
	s.over = over > 0;
	w->base = s;
	w->have = 1;
	return 0;
}

/* The run file; -1 when there is none (no scan yet this boot). */
int l2_load(struct l2rule *r, int *vid)
{
	char line[96];
	const char *v;
	FILE *f = fopen(odi_path(P_L2RULES), "r");
	int n = -1, k = 0;

	if (vid)
		*vid = 0;
	if (!f)
		return -1;
	if (fgets(line, sizeof(line), f) && !strncmp(line, "rules ", 6)) {
		n = (int)lead_num(line + 6);
		v = after(line, " vid ");
		if (vid && v && !strncmp(v, "-1", 2))
			*vid = -1; /* vlan.mode pvid, manual PVID off */
		else if (vid && v && vid_ok(lead_num(v)))
			*vid = (int)lead_num(v);
	}
	while (k < n && k < L2_MAX && fgets(line, sizeof(line), f)) {
		const char *p = line;

		if (!field(&p, &r[k].index) || !field(&p, &r[k].cvid) || !field(&p, &r[k].ponvid))
			break;
		k++;
	}
	fclose(f);
	/* a short file: the rules it has */
	return n < 0 ? -1 : k < n && k < L2_MAX ? k : n;
}

static void rule_text(const struct l2rule *r, FILE *out)
{
	char t[48];

	vids_text(r->cvid, r->ponvid, t, sizeof(t));
	fprintf(out, "%s", t);
}

/* vlan.mode pvid: the rules as omci_app's manual rewrite left them, and
 * whether they are the one vlan.vid asks for (untagged -> vid). */
static void hint_pvid(const struct l2rule *r, int n, int vid, FILE *out)
{
	int i;

	if (n == 0) {
		fprintf(out, "no upstream rule for the LAN port; want untagged -> VID %d\n", vid);
		return;
	}
	for (i = 0; i < n && i < L2_MAX; i++) {
		fprintf(out, "%supstream ", i ? ", " : "");
		if (r[i].cvid >= 0)
			fprintf(out, "C-VID %d", r[i].cvid);
		else
			fprintf(out, "untagged");
		fprintf(out, " UNI 0 -> ");
		if (r[i].ponvid >= 0)
			fprintf(out, "VID %d", r[i].ponvid);
		else
			fprintf(out, "as is");
		fprintf(out, " (rule %d)", r[i].index);
	}
	if (n > L2_MAX)
		fprintf(out, ", ...");
	if (n != 1 || r[0].cvid >= 0 || r[0].ponvid != vid)
		fprintf(out, "; not the manual PVID rule: want untagged -> VID %d", vid);
	fprintf(out, "\n");
}

void l2_hint(const char *lead, FILE *out)
{
	struct l2rule r[L2_MAX];
	int vid, n = l2_load(r, &vid), i;

	fprintf(out, "%s", lead);
	if (n < 0) {
		fprintf(out, "OLT rules not read yet (odi daemon reads /proc/omci/l2 in O5)\n");
		return;
	}
	if (vid > 0) {
		hint_pvid(r, n, vid, out);
		return;
	}
	if (vid < 0)
		fprintf(out, "manual PVID off, the OLT's own rules: ");
	if (n == 0) {
		fprintf(out, "no upstream OLT rule for the LAN port\n");
		return;
	}
	if (n == 1) {
		if (r[0].cvid >= 0)
			fprintf(out, "OLT expects C-VID %d on LAN (rule %d -> PON ", r[0].cvid,
				r[0].index);
		else
			fprintf(out, "OLT expects untagged on LAN (rule %d -> PON ", r[0].index);
		if (r[0].ponvid >= 0)
			fprintf(out, "%d)", r[0].ponvid);
		else
			fprintf(out, "as is)");
		if (r[0].cvid >= 0 && r[0].ponvid > 0 && vid == 0)
			fprintf(out,
				"; untagged router possible: vlan.mode pvid (vid %d from the OLT)",
				r[0].ponvid);
		fprintf(out, "\n");
		return;
	}
	fprintf(out, "OLT has %d upstream rules for the LAN port: ", n);
	for (i = 0; i < n && i < L2_MAX; i++) {
		fprintf(out, "%s", i ? ", " : "");
		rule_text(&r[i], out);
		fprintf(out, " (rule %d)", r[i].index);
	}
	fprintf(out, "%s\n", n > L2_MAX ? ", ..." : "");
}
