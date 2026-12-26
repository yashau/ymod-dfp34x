/* Unit tests for logging (ring, formats, parsers), DNS, SNTP and the
 * clock. Fixtures for the formats are written out in full here; the
 * same lines were checked against a real RFC 5424 parser (see the PR). */
#include <errno.h>
#include <fcntl.h>
#include <ftw.h>
#include <limits.h>
#include <netinet/in.h>
#include <poll.h>
#include <stdlib.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/timex.h>
#include <sys/un.h>
#include <unistd.h>

#include "../src/backup.h"
#include "../src/clock.h"
#include "../src/dns.h"
#include "../src/events.h"
#include "../src/l2hint.h"
#include "../src/log.h"
#include "../src/logd.h"
#include "../src/md5.h"
#include "../src/omci.h"
#include "../src/pvid.h"
#include "../src/safe.h"
#include "../src/sntp.h"
#include "../src/util.h"
#include "check.h"
#include "fake_hw.h"

static unsigned long long rnd = 0x9e3779b97f4a7c15ULL;

static int num(const char *s)
{
	return (int)str_num(s, INT_MIN, INT_MAX);
}

static unsigned rnd32(void)
{
	rnd ^= rnd << 13;
	rnd ^= rnd >> 7;
	rnd ^= rnd << 17;
	return (unsigned)(rnd >> 16);
}

static void tmpdir(char *dir, size_t cap, const char *name)
{
	const char *t = getenv("TMPDIR");

	snprintf(dir, cap, "%s/%s-XXXXXX", t ? t : ".", name);
	if (!mkdtemp(dir))
		dir[0] = 0;
}

static int rm_one(const char *path, const struct stat *st, int flag, struct FTW *ftw)
{
	(void)st;
	(void)flag;
	(void)ftw;
	return remove(path);
}

static void rmtree(const char *dir)
{
	nftw(dir, rm_one, 16, FTW_DEPTH | FTW_PHYS);
}

/* ---- the ring ---- */

static void rec(struct lrec *r, int n, int pad)
{
	memset(r, 0, sizeof(*r));
	r->pri = LF_DAEMON << 3 | LS_INFO;
	r->tq = LT_SYNCED;
	r->real_us = 1765879200000000LL + n;
	r->mono_ms = (unsigned)n;
	strcpy(r->app, "odi");
	snprintf(r->procid, sizeof(r->procid), "%d", n);
	snprintf(r->msg, sizeof(r->msg), "line %d %.*s", n, pad,
		 "xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx");
}

static void test_ring(void)
{
	static unsigned char mem[32 + 4096];
	struct ring r;
	struct lrec a, b;
	uint32_t pos;
	int n, k, lost, prev, count;

	CHECK(ring_attach(&r, mem, 1000, 1) < 0); /* not a power of two */
	CHECK(ring_attach(&r, mem, 1024, 1) < 0); /* below RING_MIN */
	CHECK(ring_attach(&r, mem, 2048, 1) == 0);
	pos = ring_tail(&r);
	CHECK(ring_get(&r, &pos, &b, NULL) == 0);
	rec(&a, 7, 3);
	strcpy(a.msgid, "gpon");
	strcpy(a.sd, "[gpon@1187710599 state=\"O5\" prev=\"O4\"]");
	ring_put(&r, &a);
	CHECK(ring_get(&r, &pos, &b, NULL) == 1);
	CHECK(b.pri == a.pri && b.tq == a.tq && b.real_us == a.real_us && b.mono_ms == 7);
	CHECK_STR(b.app, "odi");
	CHECK_STR(b.procid, "7");
	CHECK_STR(b.msgid, "gpon");
	CHECK_STR(b.sd, a.sd);
	CHECK_STR(b.msg, "line 7 xxx");
	CHECK(ring_get(&r, &pos, &b, NULL) == 0);

	/* wraparound: the newest records, whole and in order */
	for (n = 8; n < 300; n++) {
		rec(&a, n, n % 40);
		ring_put(&r, &a);
	}
	CHECK(ring_head(&r) - ring_tail(&r) <= 2048);
	CHECK(ring_head(&r) > 2048);
	pos = ring_tail(&r);
	prev = -1;
	count = 0;
	while (ring_get(&r, &pos, &b, NULL)) {
		k = num(b.procid);
		CHECK(prev < 0 || k == prev + 1);
		CHECK(b.mono_ms == (unsigned)k);
		prev = k;
		count++;
	}
	CHECK(prev == 299);
	CHECK(count > 20);
	/* a reader that fell behind is moved up and told */
	pos = 0;
	lost = 0;
	CHECK(ring_get(&r, &pos, &b, &lost) == 1);
	CHECK(lost == 1);
	CHECK(num(b.procid) == 299 - count + 1);

	/* the byte counters wrap at 2^32 */
	ring_attach(&r, mem, 4096, 1);
	{
		const uint32_t w[2] = { 0xffffff00u, 0xffffff00u }; /* head, tail */

		memcpy(mem + 8, w, sizeof(w));
	}
	for (n = 0; n < 100; n++) {
		rec(&a, n, 20);
		ring_put(&r, &a);
	}
	CHECK(ring_head(&r) < 0x10000);
	prev = -1;
	pos = ring_tail(&r);
	while (ring_get(&r, &pos, &b, NULL)) {
		CHECK(prev < 0 || num(b.procid) == prev + 1);
		prev = num(b.procid);
	}
	CHECK(prev == 99);

	/* a damaged length: no crash, nothing returned past it */
	mem[32 + (ring_tail(&r) & 4095)] = 0xff;
	pos = ring_tail(&r);
	CHECK(ring_get(&r, &pos, &b, NULL) == 0);
	CHECK(pos == ring_head(&r));
	rec(&a, 1, 0);
	ring_put(&r, &a); /* a reader past the damage goes on */
	CHECK(ring_get(&r, &pos, &b, NULL) == 1 && num(b.procid) == 1);
	for (n = 0; n < 200; n++)
		ring_put(&r, &a); /* the writer evicts the damage */
	pos = ring_tail(&r);
	CHECK(ring_get(&r, &pos, &b, NULL) == 1);

	/* `odi log -n`: the last records as of a snapshot of the head, not
	 * what the writer adds while the reader reads (across the 2^32 wrap) */
	ring_attach(&r, mem, 4096, 1);
	{
		const uint32_t w[2] = { 0xffffffc0u, 0xffffffc0u }; /* head, tail */

		memcpy(mem + 8, w, sizeof(w));
	}
	for (n = 0; n < 5; n++) {
		rec(&a, n, 0);
		ring_put(&r, &a);
	}
	{
		uint32_t end = ring_head(&r);

		rec(&a, 5, 0);
		ring_put(&r, &a); /* written after the snapshot */
		pos = ring_last(&r, end, 1);
		CHECK(ring_get_until(&r, &pos, end, &b, NULL) == 1 && num(b.procid) == 4);
		CHECK(ring_get_until(&r, &pos, end, &b, NULL) == 0);
		pos = ring_last(&r, end, 3);
		for (count = 0; ring_get_until(&r, &pos, end, &b, NULL); count++)
			CHECK(num(b.procid) == 2 + count);
		CHECK(count == 3);
		pos = ring_last(&r, end, 50); /* fewer than asked: all of them */
		CHECK(pos == ring_tail(&r));
		pos = ring_last(&r, end, 0);
		CHECK(ring_get_until(&r, &pos, end, &b, NULL) == 0);
		CHECK(ring_get(&r, &pos, &b, NULL) == 1 && num(b.procid) == 5);
	}
}

static void test_ring_file(void)
{
	char dir[256], path[300];
	struct ring r, ro;
	struct lrec a, b;
	struct stat st;
	uint32_t pos;
	int fresh, n, last;

	tmpdir(dir, sizeof(dir), "odi-ring");
	CHECK(dir[0]);
	snprintf(path, sizeof(path), "%s/log", dir);
	CHECK(ring_open_ro(&ro, path) < 0);
	CHECK(ring_open(&r, path, 4096, &fresh) == 0);
	CHECK(fresh == 1);
	for (n = 0; n < 10; n++) {
		rec(&a, n, 0);
		ring_put(&r, &a);
	}
	ring_close(&r);
	/* the daemon restarted: the ring is kept */
	CHECK(ring_open(&r, path, 4096, &fresh) == 0);
	CHECK(fresh == 0);
	CHECK(ring_open_ro(&ro, path) == 0);
	pos = ring_tail(&ro);
	for (n = 0; ring_get(&ro, &pos, &b, NULL); n++)
		CHECK(num(b.procid) == n);
	CHECK(n == 10);
	rec(&a, 10, 0);
	ring_put(&r, &a); /* seen by the reader's mapping */
	CHECK(ring_get(&ro, &pos, &b, NULL) == 1 && num(b.procid) == 10);
	ring_close(&ro);
	ring_close(&r);
	/* a smaller ring keeps the newest records that fit */
	CHECK(ring_open(&r, path, 4096, &fresh) == 0);
	for (n = 11; n < 200; n++) {
		rec(&a, n, 30);
		ring_put(&r, &a);
	}
	ring_close(&r);
	CHECK(ring_open(&r, path, 2048, &fresh) == 0);
	CHECK(fresh == 0);
	CHECK(stat(path, &st) == 0 && st.st_size == 32 + 2048);
	pos = ring_tail(&r);
	last = -1;
	while (ring_get(&r, &pos, &b, NULL))
		last = num(b.procid);
	CHECK(last == 199);
	ring_close(&r);
	/* not a ring: re-made */
	CHECK(ring_open_ro(&ro, "/dev/null") < 0);
	{
		FILE *f = fopen(path, "w");

		if (f) {
			fputs("garbage", f);
			fclose(f);
		}
	}
	CHECK(ring_open_ro(&ro, path) < 0);
	CHECK(ring_open(&r, path, 2048, &fresh) == 0);
	CHECK(fresh == 1);
	pos = ring_tail(&r);
	CHECK(ring_get(&r, &pos, &b, NULL) == 0);
	ring_close(&r);
	/* a ring-sized file with a bad header: re-made, and the old file's
	 * descriptor is closed once (twice closed the new ring's, which
	 * reused its number) */
	CHECK(truncate(path, 32 + 2048) == 0);
	{
		int fd = open(path, O_WRONLY);

		CHECK(fd >= 0 && write(fd, "notaring", 8) == 8);
		if (fd >= 0)
			close(fd);
	}
	CHECK(ring_open(&r, path, 2048, &fresh) == 0);
	CHECK(fresh == 1);
	CHECK(fcntl(r.fd, F_GETFD) >= 0);
	ring_close(&r);
	rmtree(dir);
}

/* ---- formats: fixtures ---- */

static void ev(struct lrec *r, int tq)
{
	memset(r, 0, sizeof(*r));
	r->pri = LF_DAEMON << 3 | LS_NOTICE;
	r->tq = tq;
	r->real_us = tq ? 1765879200123456LL : 12345000LL;
	r->mono_ms = 12345;
	strcpy(r->app, "odi");
	strcpy(r->procid, "321");
	strcpy(r->msgid, "gpon");
	strcpy(r->sd, "[gpon@1187710599 state=\"O2\" prev=\"O5\"]");
	strcpy(r->msg, "PON state O5 operation -> O2 standby");
}

static void test_fmt(void)
{
	char out[LOG_LINE_MAX], small[40];
	struct lrec r;

	ev(&r, LT_SYNCED);
	log_fmt5424(&r, "stick1", out, sizeof(out));
	CHECK_STR(
	    out, "<29>1 2025-12-16T10:00:00.123456Z stick1 odi 321 gpon "
		 "[gpon@1187710599 state=\"O2\" prev=\"O5\"] PON state O5 operation -> O2 standby");
	log_fmt3164(&r, "stick1", out, sizeof(out));
	CHECK_STR(out, "<29>Dec 16 10:00:00 stick1 odi[321]: PON state O5 operation -> O2 standby "
		       "[gpon@1187710599 state=\"O2\" prev=\"O5\"]");
	log_fmt_local(&r, out, sizeof(out));
	CHECK_STR(out, "2025-12-16 10:00:00 daemon.notice odi[321]: [gpon@1187710599 state=\"O2\" "
		       "prev=\"O5\"] "
		       "PON state O5 operation -> O2 standby");

	/* before the first sync: nil timestamp, uptime */
	ev(&r, 0);
	log_fmt5424(&r, "stick1", out, sizeof(out));
	CHECK_STR(out, "<29>1 - stick1 odi 321 gpon [gpon@1187710599 state=\"O2\" prev=\"O5\"]"
		       "[timeQuality tzKnown=\"1\" isSynced=\"0\"][meta sysUpTime=\"1234\"] "
		       "PON state O5 operation -> O2 standby");
	log_fmt3164(&r, "stick1", out, sizeof(out));
	CHECK_STR(out, "<29>Jan  1 00:00:12 stick1 odi[321]: [12.345] PON state O5 operation -> "
		       "O2 standby [gpon@1187710599 state=\"O2\" prev=\"O5\"]");
	log_fmt_local(&r, out, sizeof(out));
	CHECK_STR(out,
		  "[   12.345] daemon.notice odi[321]: [gpon@1187710599 state=\"O2\" prev=\"O5\"] "
		  "PON state O5 operation -> O2 standby");
	/* restored from the fake-hwclock: an estimate, still unsynced */
	ev(&r, LT_RESTORED);
	log_fmt5424(&r, "stick1", out, sizeof(out));
	CHECK(!strncmp(out, "<29>1 - stick1 odi 321 gpon ", 28));
	log_fmt_local(&r, out, sizeof(out));
	CHECK_STR(
	    out, "~2025-12-16 10:00:00 [   12.345] daemon.notice odi[321]: "
		 "[gpon@1187710599 state=\"O2\" prev=\"O5\"] PON state O5 operation -> O2 standby");

	/* a kernel line: nil fields, no SD */
	memset(&r, 0, sizeof(r));
	r.pri = LF_KERN << 3 | LS_ERR;
	r.tq = LT_SYNCED;
	r.real_us = 1765879200000001LL;
	strcpy(r.app, "kernel");
	strcpy(r.msg, "eth0: link down");
	log_fmt5424(&r, "", out, sizeof(out));
	CHECK_STR(out, "<3>1 2025-12-16T10:00:00.000001Z - kernel - - - eth0: link down");
	log_fmt3164(&r, "odi", out, sizeof(out));
	CHECK_STR(out, "<3>Dec 16 10:00:00 odi kernel: eth0: link down");
	log_fmt_local(&r, out, sizeof(out));
	CHECK_STR(out, "2025-12-16 10:00:00 kern.err kernel: eth0: link down");

	/* header fields are PRINTUSASCII; MSG has no control characters */
	strcpy(r.app, "my app");
	strcpy(r.msg, "a\tb\nc");
	r.msgid[0] = 0;
	log_fmt5424(&r, "host name", out, sizeof(out));
	CHECK_STR(out, "<3>1 2025-12-16T10:00:00.000001Z host_name my_app - - - a b c");
	/* cut, never overrun */
	log_fmt5424(&r, "stick1", small, sizeof(small));
	CHECK(strlen(small) == sizeof(small) - 1);
	fmt_time(0, TF_BSD, small, sizeof(small));
	CHECK_STR(small, "Jan  1 00:00:00");
	fmt_time(4102444799LL, TF_ISO, small, sizeof(small));
	CHECK_STR(small, "2099-12-31T23:59:59");
	fmt_secs(-3, 1, small, sizeof(small));
	CHECK_STR(small, "-0.000003");
	fmt_secs(1000250, 1, small, sizeof(small));
	CHECK_STR(small, "+1.000250");
	fmt_secs(0, 0, small, sizeof(small));
	CHECK_STR(small, "0.000000");
	CHECK_STR(log_facility_name(3), "daemon");
	CHECK_STR(log_severity_name(4), "warning");
}

/* Which kernel lines are a VLAN rule scan's own dump: every line
 * omcidrv.ko with pf_rg.ko (2IY3) or pf_rtk.ko (2C3) can print for
 * /proc/omci/l2, whole. */
static void test_l2_dump(void)
{
	static const char first[] = "=======L2 Rule for UNI===========",
			  last[] = "=======================================End.";
	static const char *const own[] = {
		"======== OMCI L2 Service Rule ============",
		"Application ID: 0, uniMask: 1, dsCf=129 ",
		"Application ID: 0, uniMask: 1, dsCf=129 usCf[0]=128 usCf[1]=4294967295 ",
		"==========================================",
		"Index: 128",
		"      direction: Upstream",
		"      direction: Downstream",
		"         TagVID: 10",
		"         TagPri: 0",
		"        IntrPri: 7",
		"          S Bit: 0",
		"          C Bit: 1",
		"            UNI: 0",
		"  TOS/TC/GEMIDX: 3",
		"      EtherType: 0x88a8",
		"Upstream action: ",
		"Downstream action: ",
		"Stag action: VS_TPID",
		"Stag VID action: Copy from 2nd tag",
		"Stag VID: 100",
		"Stag PRI action: Assign from internal priority",
		"Stag PRI: 0",
		"Ctag action: No operation",
		"Ctag VID action: Assign from destination MAC",
		"Ctag VID: -1",
		"Ctag PRI action: Copy from 1st tag",
		"Ctag PRI: 0",
		"SID action: ASSIGN to SID",
		"Assign ID: 0",
		"Classf PRI action: Follow switch core",
		"CF PRI: 0",
		"UNI action: Force forward",
		"UNI ports: 0,3",
		"UNI ports: ",
		"DSCP remarking action: DISABLE",
		"Drop action: ENABLE",
		"logging action: ENABLE",
		"logging index: 31",
		"###################################",
		/* the 2C3's */
		"Application ID: 0, uniMask: 1, dsCf=129, dsACL=-1 usCf[0]=128 ",
		"Not: disable",
		"Direction: Upstream",
		"         TagVID: (7,0x7)",
		"         TagPri: (7,0x7)",
		"        IntrPri: (7,0x7)",
		"          S Bit: (7,0x7)",
		"          C Bit: (7,0x7)",
		"            UNI: (7,0x7)",
		"  TOS/TC/GEMIDX: (7,0x7)",
		"            DEI: (7,0x7)",
		"ACLHitLatchIndex: (7,0x7)",
		"  Inner Tag PRI: (7,0x7)",
		"  Inner Tag CFI: (7,0x7)",
		"  Inner Tag VID: (7,0x7)",
		"           IGMP: (7,0x7)",
		"            MLD: (7,0x7)",
		"         IP4 MC: (7,0x7)",
		"         IP6 MC: (7,0x7)",
		"         WAN IF: (7,0x7)",
		"       IP Range: (7,0x7)",
		"      PortRange: (7,0x7)",
		"  CFACLHitIndex: (7,0x7)",
		"    IntVidTagIf: (7,0x7)",
		"       IGMP/MLD: (7,0x7)",
		"           IPMC: (7,0x7)",
		"           IPv6: (7,0x7)",
		"           IPv4: (7,0x7)",
		"          PPPOE: (7,0x7)",
		"      EtherType: (0x7,0x7)",
		"      STPID Sel: (0x7,0x7)",
		"            DEI: (0x7,0x7)",
		" EtherType/Ctag: (0x7,0x7)",
		"Stag action: Stag_TPID",
		"Stag action: VS_TPID2",
		"Ctag action: Action disable",
		"Ctag VID action: LUT learning",
		"Ctag PRI action: Assign from DSCP priority",
		"SID action: ASSIGN to QID",
		"======== OMCI CF Rule Priority ============",
		"",
		"cfRule[128] rule_pri 3, level 1",
	};
	static const char *const aggr[] = {
		"======== OMCI L2 Aggregated Rule ============",
		"",
		"",
		"dsFlowId=1, id=0, uniMask=1f, cfIdx=129, outerVID=UNTAG",
		"DS UNI port:       0     1     2 ",
		"               ----- ----- ----- ",
		"Translate Mode:   N/A   LUT  SP2C   ERR ",
		"Translate VID: UNTAG    66       ",
		"LUT CF IDX   :   129             ",
		"",
		"dsFlowId=1, id=0, uniMask=1f, cfIdx=129, outerVID=66",
	};
	static const char *const other[] = {
		"eth0: link up",
		"Index: ",
		"Index: 128 ",
		"Index: 12x",
		"Index: 128Index: 128",
		"TagVID: 10",
		"Stag action: Assigned",
		"Stag action: ",
		"      EtherType: 88a8",
		"Application ID: 0, uniMask: 1, dsCf=129 usCf[0]=128",
		"Application ID: 0, uniMask: 1, dsCf=129 usCf[0]=128 eth0: link up",
		"========",
		"######################################################################",
	};
	struct l2rule r[L2_MAX];
	size_t i;

	CHECK(!l2_kmsg(first)); /* no scan */
	l2_scan_start();
	CHECK(!l2_kmsg(own[0])); /* not begun */
	CHECK(l2_kmsg(first));
	for (i = 0; i < sizeof(own) / sizeof(own[0]); i++)
		CHECK_STR(l2_kmsg(own[i]) ? "dump" : own[i], "dump");
	for (i = 0; i < sizeof(other) / sizeof(other[0]); i++)
		CHECK_STR(l2_kmsg(other[i]) ? "dump" : other[i], other[i]);
	CHECK(!l2_kmsg(aggr[0]));
	CHECK(l2_kmsg(last));
	CHECK(!l2_kmsg(own[0])); /* over, but for the 2C3's list */
	CHECK(!l2_kmsg(aggr[1]));
	for (i = 0; i < sizeof(aggr) / sizeof(aggr[0]); i++)
		CHECK_STR(l2_kmsg(aggr[i]) ? "dump" : aggr[i], "dump");
	CHECK(!l2_kmsg("Translate VID:    66 eth0: link up"));
	CHECK(!l2_kmsg("DS UNI port:   0 "));
	CHECK(!l2_kmsg(own[0]));
	CHECK(!l2_kmsg(first));
	CHECK(!l2_kmsg(own[0]));
	(void)l2_scan_end(r);
	/* the last line lost: a second first line ends the scan's dump */
	l2_scan_start();
	CHECK(l2_kmsg(first));
	CHECK(!l2_kmsg(first));
	CHECK(!l2_kmsg(own[0]));
	(void)l2_scan_end(r);
	CHECK(!l2_kmsg(own[0]));
}

static void l2_feed(const char *const *l)
{
	for (; *l; l++)
		(void)l2_kmsg(*l);
}

/* A scan reads one dump's rules, whatever else is in the window. */
static void test_l2_one_dump(void)
{
	static const char *const first[] = { "=======L2 Rule for UNI===========", NULL };
	static const char *const rule[] = { "Index: 128",          "      direction: Upstream",
					    "         TagVID: 10", "Ctag VID action: Assign",
					    "Ctag VID: 66",        NULL };
	static const char *const end[] = { "=======================================End.", NULL };
	struct l2rule r[L2_MAX];

	/* two dumps */
	l2_scan_start();
	l2_feed(first);
	l2_feed(rule);
	l2_feed(end);
	l2_feed(first);
	l2_feed(rule);
	l2_feed(end);
	CHECK(l2_scan_end(r) == 1 && r[0].index == 128 && r[0].cvid == 10 && r[0].ponvid == 66);
	/* the first one's last line lost: its last rule still counts, once */
	l2_scan_start();
	l2_feed(first);
	l2_feed(rule);
	l2_feed(first);
	l2_feed(rule);
	l2_feed(end);
	CHECK(l2_scan_end(r) == 1 && r[0].index == 128 && r[0].ponvid == 66);
	/* the first line lost */
	l2_scan_start();
	l2_feed(rule);
	l2_feed(end);
	CHECK(l2_scan_end(r) == 1 && r[0].index == 128);
	/* the end of an earlier dump, then the scan's own */
	l2_scan_start();
	l2_feed(rule);
	l2_feed(end);
	l2_feed(first);
	l2_feed(rule);
	l2_feed(end);
	CHECK(l2_scan_end(r) == 1 && r[0].index == 128);
}

static void test_parse(void)
{
	struct lrec r;
	long long kts;
	char t[32], sd[64];
	int k;

	log_parse_kmsg("<3>[   12.345678] eth0: link down", &r, &kts);
	CHECK(r.pri == 3 && kts == 12345);
	CHECK_STR(r.app, "kernel");
	CHECK_STR(r.msg, "eth0: link down");
	log_parse_kmsg("<6>odi init: config", &r, &kts);
	CHECK(r.pri == (LF_DAEMON << 3 | LS_INFO) && kts == -1);
	CHECK_STR(r.app, "odi");
	CHECK_STR(r.msg, "odi init: config");
	log_parse_kmsg("<2>odi: trial guard: rebooting", &r, &kts);
	CHECK(r.pri == (LF_DAEMON << 3 | LS_CRIT));
	log_parse_kmsg("plain text", &r, &kts);
	CHECK(r.pri == LS_WARNING); /* the kernel's default level */
	CHECK_STR(r.msg, "plain text");
	for (k = 0; k < 8; k++) { /* printk level = severity */
		snprintf(t, sizeof(t), "<%d>[    1.5] x", k);
		log_parse_kmsg(t, &r, &kts);
		CHECK(r.pri == k && kts == 1500);
	}
	log_parse_kmsg("<14>from user space", &r, &kts);
	CHECK(r.pri == 14 && !r.app[0]);
	log_parse_kmsg("<99999>x", &r, &kts);
	CHECK(r.pri == LS_WARNING);
	CHECK_STR(r.msg, "<99999>x");
	log_parse_kmsg("<4>[ bad] x", &r, &kts);
	CHECK(kts == -1);
	CHECK_STR(r.msg, "[ bad] x");

	/* what syslog(3) sends */
	log_parse_local("<30>Dec 16 10:00:00 dropbear[123]: Exit (root)\n", 46, &r);
	CHECK(r.pri == 30);
	CHECK_STR(r.app, "dropbear");
	CHECK_STR(r.procid, "123");
	CHECK_STR(r.msg, "Exit (root)");
	log_parse_local("<13>tag: hello", 14, &r);
	CHECK_STR(r.app, "tag");
	CHECK_STR(r.msg, "hello");
	log_parse_local("no pri here", 11, &r);
	CHECK(r.pri == (LF_USER << 3 | LS_NOTICE) && !r.app[0]);
	CHECK_STR(r.msg, "no pri here");
	log_parse_local("<13>x[12: y", 11, &r); /* no closing bracket: all text */
	CHECK(!r.app[0]);
	/* RFC 5424, as odi_log() sends it */
	log_parse_local("<29>1 - - odi 77 ntp [ntp@1187710599 offset=\"+0.1\" x=\"a\\]b\"] synced",
			67, &r);
	CHECK(r.pri == 29);
	CHECK_STR(r.app, "odi");
	CHECK_STR(r.procid, "77");
	CHECK_STR(r.msgid, "ntp");
	CHECK_STR(r.sd, "[ntp@1187710599 offset=\"+0.1\" x=\"a\\]b\"]");
	CHECK_STR(r.msg, "synced");
	log_parse_local("<29>1 2025-12-16T10:00:00Z h app - - - \xef\xbb\xbfhi", 45, &r);
	CHECK_STR(r.app, "app");
	CHECK_STR(r.msg, "hi");
	log_parse_local("<29>1 broken", 12, &r);
	CHECK(!r.sd[0]);
	CHECK_STR(r.msg, "1 broken");
	log_parse_local("<29>1 - - a - - [unterminated", 29, &r);
	CHECK(!r.sd[0]);
	/* random bytes: no crash, always terminated */
	for (k = 0; k < 20000; k++) {
		char b[80] = "";
		size_t n = rnd32() % sizeof(b), i;

		for (i = 0; i < n; i++)
			b[i] = (char)(k & 1 ? "<>[]\"\\ 1-:x9"[rnd32() % 13] : (char)rnd32());
		log_parse_local(b, n, &r);
		CHECK(strlen(r.msg) <= LOG_MSG_MAX);
		b[n] = 0;
		b[sizeof(b) - 1] = 0;
		log_parse_kmsg(b, &r, &kts);
	}

	/* SD-IDs are name@1187710599; SD values are escaped */
	sd[0] = 0;
	log_sd(sd, sizeof(sd), "x", "k", "a\"b\\c]d", "n", "1", LOG_SD_END);
	CHECK_STR(sd, "[x@1187710599 k=\"a\\\"b\\\\c\\]d\" n=\"1\"]");
	log_sd(sd, sizeof(sd), "y", "long", "0123456789012345678901234567890123456789", LOG_SD_END);
	CHECK_STR(sd, "[x@1187710599 k=\"a\\\"b\\\\c\\]d\" n=\"1\"]"); /* did not fit: unchanged */
}

static struct lrec sunk;
static int nsunk;

/* the sink type is not const: the daemon's sink stamps the record */
/* cppcheck-suppress constParameterCallback */
static void test_sink(struct lrec *r)
{
	sunk = *r;
	nsunk++;
}

static void test_odi_log(void)
{
	char dir[256], path[300], b[LOG_LINE_MAX];
	struct sockaddr_un a;
	struct lrec r;
	char sd[64] = "";
	ssize_t n;
	int fd;

	/* in the daemon: the sink */
	odi_log_sink = test_sink;
	log_sd(sd, sizeof(sd), "gpon", "state", "O5", LOG_SD_END);
	odi_log(LS_NOTICE, "gpon", sd, "state %d", 5);
	CHECK(nsunk == 1);
	CHECK(sunk.pri == (LF_DAEMON << 3 | LS_NOTICE));
	CHECK_STR(sunk.msgid, "gpon");
	CHECK_STR(sunk.sd, "[gpon@1187710599 state=\"O5\"]");
	CHECK_STR(sunk.msg, "state 5");
	odi_log(LS_INFO, NULL, "[not sd", "x");
	CHECK(!sunk.sd[0]); /* malformed SD is dropped, the line kept */
	odi_log_sink = NULL;

	/* elsewhere: a datagram to /dev/log */
	tmpdir(dir, sizeof(dir), "odi-log");
	snprintf(path, sizeof(path), "%s/dev-log", dir);
	setenv("ODI_DEVLOG", path, 1);
	memset(&a, 0, sizeof(a));
	a.sun_family = AF_UNIX;
	CHECK(strlen(path) < sizeof(a.sun_path));
	memcpy(a.sun_path, path, strlen(path) < sizeof(a.sun_path) ? strlen(path) : 0);
	fd = socket(AF_UNIX, SOCK_DGRAM, 0);
	CHECK(fd >= 0 && bind(fd, (struct sockaddr *)&a, sizeof(a)) == 0);
	odi_log(LS_WARNING, "ntp", sd, "no reply from %s", "x.example");
	n = fd >= 0 ? recv(fd, b, sizeof(b) - 1, MSG_DONTWAIT) : -1;
	CHECK(n > 0);
	if (n > 0) {
		b[n] = 0;
		log_parse_local(b, (size_t)n, &r);
		CHECK(r.pri == (LF_DAEMON << 3 | LS_WARNING));
		CHECK_STR(r.app, "odi");
		CHECK(num(r.procid) == (int)getpid());
		CHECK_STR(r.msgid, "ntp");
		CHECK_STR(r.sd, "[gpon@1187710599 state=\"O5\"]");
		CHECK_STR(r.msg, "no reply from x.example");
	}
	if (fd >= 0)
		close(fd);
	unsetenv("ODI_DEVLOG");
	unlink(path);
	odi_log(LS_INFO, NULL, NULL, "nobody listens"); /* no error */
	rmtree(dir);
}

/* omci_app's lines through its pipe: n times the ANI-G one, or text. */
static void omci_out(struct logd *l, int fd, int n, const char *text)
{
	const char *line = text ? text : "Send alarm notify fail: Anig, 0x8001\n";
	const size_t len = strlen(line);

	while (n--)
		CHECK(write(fd, line, len) == (ssize_t)len);
	logd_input(l, l->omci);
}

/* The records not read yet; *b is the last. */
static int records(const struct logd *l, uint32_t *pos, struct lrec *b)
{
	int n = 0;

	while (ring_get(&l->ring, pos, b, NULL))
		n++;
	return n;
}

#define ANIG_FIRST                                                                          \
	"Rx power, Tx power or laser bias crossed an ANI-G threshold; not sent to the OLT " \
	"(omci.custom.me). omci_app doesn't say which or when, and its output comes late; "

static void test_anig(struct logd *l, int fd)
{
	static const char *const other[] = {
		"Send alarm notify fail: Ontg, 0x0",      "Send alarm notify fail: Anig, 0x8002",
		"Send alarm notify fail: Anig, 0x80011",  "Send alarm notify fail: Anig, 0x800",
		"Send alarm notify fail: Anig, 0x8001 x", "Send alarm notify fail:",
	};
	static struct cfg c;
	const struct odi_stat was = ev_stat;
	uint32_t pos;
	struct lrec b;
	char line[64], err[160], me_v[] = "32832", *me[] = { me_v };
	long long t;
	size_t i;
	int k;

	memset(&b, 0, sizeof(b));
	cfg_init(&c);
	logd_config(l, &c);
	pos = ring_head(&l->ring);
	/* the first line, before odi has read the optics */
	memset(&ev_stat, 0, sizeof(ev_stat));
	omci_out(l, fd, 1, NULL);
	CHECK(records(l, &pos, &b) == 1 && !strcmp(b.msg, ANIG_FIRST "odi has no reading"));
	logd_forward(l, NULL, l->anig_ms + 3600000);
	CHECK(records(l, &pos, &b) == 0 && !l->anig_ms);
	/* a full buffer of them: the first with the readings, nothing more
	 * for an hour, then the count */
	ev_stat.t = 1;
	ev_stat.rx_cdbm = -2540;
	ev_stat.tx_cdbm = 263;
	ev_stat.bias_ua = 12054;
	omci_out(l, fd, 111, NULL);
	CHECK(records(l, &pos, &b) == 1 &&
	      !strcmp(b.msg, ANIG_FIRST "odi last read Rx -25.40 dBm, Tx 2.63 dBm, bias 12.05 mA"));
	CHECK(!strcmp(b.app, "omci_app") && b.pri == (LF_DAEMON << 3 | LS_INFO));
	t = l->anig_ms;
	logd_forward(l, NULL, t + 3599999);
	CHECK(records(l, &pos, &b) == 0);
	logd_forward(l, NULL, t + 3600000);
	CHECK(records(l, &pos, &b) == 1 &&
	      !strcmp(b.msg, "ANI-G threshold crossings: 110 more read from omci_app in the last "
			     "1h 0m; they may be older"));
	/* it goes on: one line an hour */
	for (k = 2; k < 5; k++) {
		omci_out(l, fd, 60, NULL);
		logd_forward(l, NULL, t + k * 3600000LL);
		CHECK(records(l, &pos, &b) == 1 && strstr(b.msg, ": 60 more read "));
	}
	/* an hour without one ends it: the next is a first one again */
	logd_forward(l, NULL, t + 5 * 3600000LL);
	CHECK(records(l, &pos, &b) == 0);
	omci_out(l, fd, 1, NULL);
	CHECK(records(l, &pos, &b) == 1 && !strncmp(b.msg, ANIG_FIRST, sizeof(ANIG_FIRST) - 1));
	/* another ME, class or line: always as it is */
	for (i = 0; i < sizeof(other) / sizeof(other[0]); i++) {
		snprintf(line, sizeof(line), "%s\n", other[i]);
		omci_out(l, fd, 2, line);
		CHECK(records(l, &pos, &b) == 2 && !strcmp(b.msg, other[i]));
	}
	CHECK(l->anig_more == 0);
	/* omci.custom.me without the bit that keeps them: a send that failed */
	CHECK(cfg_set_args(&c, reg_find("omci.custom.me"), 1, me, err, sizeof(err)) == 0);
	logd_config(l, &c);
	omci_out(l, fd, 2, NULL);
	CHECK(records(l, &pos, &b) == 2 && !strcmp(b.msg, "Send alarm notify fail: Anig, 0x8001"));
	ev_stat = was;
}

static void test_omci_lines(void)
{
	static struct logd l;
	char dir[256], path[300];
	int fresh, p[2];

	memset(&l, 0, sizeof(l));
	l.h = fake_hw();
	l.devlog = l.kmsg = l.udp = -1;
	l.ring_kb = 16; /* the default: logd_config keeps this ring */
	tmpdir(dir, sizeof(dir), "odi-anig");
	snprintf(path, sizeof(path), "%s/log", dir);
	if (pipe(p)) {
		CHECK(0);
		return;
	}
	CHECK(fcntl(p[0], F_SETFL, O_NONBLOCK) == 0);
	CHECK(ring_open(&l.ring, path, 16384, &fresh) == 0);
	l.omci = p[0];
	if (l.ring.map)
		test_anig(&l, p[1]);
	ring_close(&l.ring);
	close(p[0]);
	close(p[1]);
	rmtree(dir);
}

void test_log(void)
{
	test_ring();
	test_ring_file();
	test_fmt();
	test_parse();
	test_l2_dump();
	test_l2_one_dump();
	test_odi_log();
	test_omci_lines();
}

/* ---- DNS ---- */

static size_t put_rr(unsigned char *b, size_t o, unsigned name_ptr, unsigned type,
		     unsigned long ttl, const unsigned char *rd, unsigned rdlen)
{
	b[o++] = (unsigned char)(0xc0 | name_ptr >> 8);
	b[o++] = (unsigned char)name_ptr;
	b[o++] = 0;
	b[o++] = (unsigned char)type;
	b[o++] = 0;
	b[o++] = 1;
	b[o++] = (unsigned char)(ttl >> 24);
	b[o++] = (unsigned char)(ttl >> 16);
	b[o++] = (unsigned char)(ttl >> 8);
	b[o++] = (unsigned char)ttl;
	b[o++] = (unsigned char)(rdlen >> 8);
	b[o++] = (unsigned char)rdlen;
	memcpy(b + o, rd, rdlen);
	return o + rdlen;
}

/* An answer to a query of q (n bytes): a CNAME to pool.example.net, then
 * its A record. */
static size_t answer(unsigned char *b, const unsigned char *q, size_t n, int rcode)
{
	static const unsigned char cname[] = "\x04pool\x07"
					     "example\x03net";
	static const unsigned char a[] = { 192, 0, 2, 7 };
	size_t o;

	memcpy(b, q, n);
	b[2] = 0x81;
	b[3] = (unsigned char)(0x80 | rcode);
	if (rcode)
		return n;
	b[7] = 2;
	o = put_rr(b, n, 12, 5, 600, cname, sizeof(cname));
	return put_rr(b, o, (unsigned)(n + 12), 1, 300, a, 4);
}

static void test_dns_wire(void)
{
	static const unsigned char want[] = "\x12\x34\x01\x00\x00\x01\x00\x00\x00\x00\x00\x00"
					    "\x03ntp\x07"
					    "example\x03org\x00\x00\x01\x00\x01";
	unsigned char q[300], b[600];
	unsigned long a = 0;
	unsigned ttl = 0;
	int n, len, k;
	size_t m;

	n = dns_query(q, sizeof(q), 0x1234, "ntp.example.org");
	CHECK(n == (int)sizeof(want) - 1 && !memcmp(q, want, sizeof(want) - 1));
	CHECK(dns_query(q, sizeof(q), 1, "ntp.example.org.") == n); /* a trailing dot */
	CHECK(dns_query(q, sizeof(q), 1, "") < 0);
	CHECK(dns_query(q, sizeof(q), 1, "a..b") < 0);
	CHECK(dns_query(q, sizeof(q), 1,
			"x0123456789012345678901234567890123456789012345678901234567890123.org") < 0);
	CHECK(dns_query(q, 20, 1, "ntp.example.org") < 0);

	n = dns_query(q, sizeof(q), 0x1234, "ntp.example.org");
	m = answer(b, q, (size_t)n, 0);
	CHECK(dns_answer(b, m, 0x1234, "ntp.example.org", &a, &ttl) == DNS_OK);
	CHECK(a == 0xc0000207UL && ttl == 300);
	CHECK(dns_answer(b, m, 0x1234, "NTP.Example.ORG", &a, &ttl) == DNS_OK);
	CHECK(dns_answer(b, m, 0x1235, "ntp.example.org", &a, &ttl) == DNS_BAD); /* ID */
	CHECK(dns_answer(b, m, 0x1234, "ntp.example.com", &a, &ttl) == DNS_BAD); /* question */
	b[2] = 0x01; /* not a reply */
	CHECK(dns_answer(b, m, 0x1234, "ntp.example.org", &a, &ttl) == DNS_BAD);
	b[2] = 0x83; /* truncated */
	CHECK(dns_answer(b, m, 0x1234, "ntp.example.org", &a, &ttl) == DNS_FAIL);
	b[2] = 0x81;
	b[n - 3] = 28; /* QTYPE AAAA: not our question */
	CHECK(dns_answer(b, m, 0x1234, "ntp.example.org", &a, &ttl) == DNS_BAD);
	b[n - 3] = 1;
	/* every truncation is rejected, none crashes */
	for (len = 0; len < (int)m; len++)
		CHECK(dns_answer(b, (size_t)len, 0x1234, "ntp.example.org", &a, &ttl) != DNS_OK);
	/* a compression loop */
	b[n + 0] = 0xc0;
	b[n + 1] = (unsigned char)n;
	CHECK(dns_answer(b, m, 0x1234, "ntp.example.org", &a, &ttl) == DNS_BAD);
	/* NXDOMAIN, SERVFAIL, no data */
	m = answer(b, q, (size_t)n, 3);
	CHECK(dns_answer(b, m, 0x1234, "ntp.example.org", &a, &ttl) == DNS_NXDOMAIN);
	m = answer(b, q, (size_t)n, 2);
	CHECK(dns_answer(b, m, 0x1234, "ntp.example.org", &a, &ttl) == DNS_FAIL);
	m = answer(b, q, (size_t)n, 0);
	b[7] = 1; /* only the CNAME: no address for the name */
	CHECK(dns_answer(b, m, 0x1234, "ntp.example.org", &a, &ttl) == DNS_NODATA);
	/* an A record for another name is not taken */
	{
		static const unsigned char ip[] = { 10, 0, 0, 1 };
		size_t o;

		memcpy(b, q, (size_t)n);
		b[2] = 0x81;
		b[3] = 0x80;
		b[7] = 1;
		o = (size_t)n;
		b[o++] = 1;
		b[o++] = 'x';
		b[o++] = 0xc0;
		b[o++] = 12;
		o -= 4;
		/* owner x.ntp.example.org */
		{
			/* type A, class IN, TTL 60, length 4 */
			static const unsigned char rr[10] = { 0, 1, 0, 1, 0, 0, 0, 0x3c, 0, 4 };

			memcpy(b + o + 4, rr, sizeof(rr));
		}
		memcpy(b + o + 14, ip, 4);
		CHECK(dns_answer(b, o + 18, 0x1234, "ntp.example.org", &a, &ttl) == DNS_NODATA);
	}
	/* a TTL with the top bit set counts as 0 (RFC 2181) */
	m = answer(b, q, (size_t)n, 0);
	b[n + 6] = 0x80; /* the CNAME's TTL */
	CHECK(dns_answer(b, m, 0x1234, "ntp.example.org", &a, &ttl) == DNS_OK && ttl == 0);
	/* mutations: never a crash, never an address outside the packet */
	for (k = 0; k < 30000; k++) {
		size_t i, len2;

		m = answer(b, q, (size_t)n, 0);
		for (i = 0; i < 1 + rnd32() % 4; i++)
			b[rnd32() % m] = (unsigned char)rnd32();
		len2 = k % 3 ? m : rnd32() % (m + 1);
		dns_answer(b, len2, 0x1234, "ntp.example.org", &a, &ttl);
	}
	CHECK(dns_answer(b, 11, 0x1234, "ntp.example.org", &a, &ttl) == DNS_BAD);
}

/* A fake resolver on 127.0.0.1: the next query, or -1. */
static int fake_query(int srv, unsigned char *q, struct sockaddr_in *from)
{
	struct pollfd p = { srv, POLLIN, 0 };
	socklen_t fl = sizeof(*from);

	if (poll(&p, 1, 2000) != 1)
		return -1;
	return (int)recvfrom(srv, q, 512, 0, (struct sockaddr *)from, &fl);
}

static void client_input(struct dnsc *d, long long now)
{
	struct pollfd pf[DNS_MAX_NAMES];
	int n = dns_pollfds(d, pf, DNS_MAX_NAMES), k;

	if (n && poll(pf, (nfds_t)n, 2000) > 0)
		for (k = 0; k < n; k++)
			if (pf[k].revents)
				dns_input(d, pf[k].fd, now);
}

static void test_dns_client(void)
{
	static struct dnsc d;
	unsigned char q[512], b[600];
	struct pollfd pf[4];
	struct sockaddr_in sa, from, me;
	socklen_t sl = sizeof(sa);
	unsigned long a = 0;
	const char *why = NULL;
	int srv = socket(AF_INET, SOCK_DGRAM, 0), n, ports[4], k, fd;
	size_t m;

	memset(&sa, 0, sizeof(sa));
	memset(&from, 0, sizeof(from));
	sa.sin_family = AF_INET;
	sa.sin_addr.s_addr = htonl(0x7f000001);
	CHECK(srv >= 0 && bind(srv, (struct sockaddr *)&sa, sizeof(sa)) == 0);
	if (srv < 0)
		return;
	CHECK(getsockname(srv, (struct sockaddr *)&sa, &sl) == 0);
	dns_init(&d);
	d.srv[0] = 0x7f000001;
	d.port[0] = ntohs(sa.sin_port);
	d.nsrv = 1;

	CHECK(dns_get(&d, "192.0.2.1", &a, 1000, &why) == 0 && a == 0xc0000201UL);
	CHECK(dns_get(&d, "bad_name", &a, 1000, &why) == -1);
	CHECK(dns_get(&d, "ntp.example.org", &a, 1000, &why) == 1);
	n = fake_query(srv, q, &from);
	CHECK(n > 12);
	if (n <= 12)
		return;
	ports[0] = ntohs(from.sin_port);
	/* a forged answer (wrong ID) is ignored */
	m = answer(b, q, (size_t)n, 0);
	b[1] ^= 1;
	sendto(srv, b, m, 0, (struct sockaddr *)&from, sizeof(from));
	client_input(&d, 1000);
	CHECK(dns_get(&d, "ntp.example.org", &a, 1000, &why) == 1);
	b[1] ^= 1;
	sendto(srv, b, m, 0, (struct sockaddr *)&from, sizeof(from));
	client_input(&d, 1000);
	CHECK(dns_get(&d, "ntp.example.org", &a, 1001, &why) == 0 && a == 0xc0000207UL);
	CHECK(d.e[0].next_ms == 1000 + 300 * 1000); /* the TTL, inside the clamp */
	CHECK(dns_pollfds(&d, pf, 4) == 0); /* socket closed */
	/* a send to it failed: asked again at the next lookup, any case */
	dns_expire(&d, "NTP.Example.org");
	CHECK(d.e[0].next_ms == 0);
	dns_expire(&d, "other.example.org");
	d.e[0].next_ms = 1000 + 300 * 1000;

	/* the refresh fails: the last good address stays */
	CHECK(dns_get(&d, "ntp.example.org", &a, 301000, &why) == 0 && a == 0xc0000207UL);
	n = fake_query(srv, q, &from); /* not answered */
	CHECK(n > 0);
	ports[1] = ntohs(from.sin_port);
	dns_tick(&d, 303000); /* timed out: the (only) resolver again */
	n = fake_query(srv, q, &from);
	CHECK(n > 0);
	ports[2] = ntohs(from.sin_port);
	dns_tick(&d, 305000); /* given up for 10 s */
	CHECK(dns_get(&d, "ntp.example.org", &a, 305001, &why) == 0 && a == 0xc0000207UL);
	CHECK_STR(why, "no answer");
	CHECK(dns_pollfds(&d, pf, 4) == 0);
	CHECK(d.e[0].next_ms == 315000);

	/* NXDOMAIN: no address */
	CHECK(dns_get(&d, "nx.example.org", &a, 400000, &why) == 1);
	n = fake_query(srv, q, &from);
	CHECK(n > 0);
	ports[3] = ntohs(from.sin_port);
	m = answer(b, q, (size_t)(n > 0 ? n : 0), 3);
	sendto(srv, b, m, 0, (struct sockaddr *)&from, sizeof(from));
	client_input(&d, 400000);
	CHECK(dns_get(&d, "nx.example.org", &a, 400001, &why) == -1); /* no second query */
	CHECK_STR(why, "no such name");
	CHECK(dns_pollfds(&d, pf, 4) == 0);
	/* the retry 10 s later is in flight: the caller waits for its
	 * answer, not the last attempt's failure */
	CHECK(dns_get(&d, "nx.example.org", &a, 410000, &why) == 1);
	CHECK_STR(why, "resolving");
	n = fake_query(srv, q, &from);
	CHECK(n > 0);
	m = answer(b, q, (size_t)(n > 0 ? n : 0), 0);
	sendto(srv, b, m, 0, (struct sockaddr *)&from, sizeof(from));
	client_input(&d, 410000);
	CHECK(dns_get(&d, "nx.example.org", &a, 410001, &why) == 0 && a == 0xc0000207UL);
	/* each query from its own random port */
	CHECK(ports[0] != ports[1] && ports[1] != ports[2] && ports[2] != ports[3]);
	/* TTL clamped below */
	CHECK(dns_get(&d, "short.example.org", &a, 500000, &why) == 1);
	n = fake_query(srv, q, &from);
	m = answer(b, q, (size_t)(n > 0 ? n : 0), 0);
	b[n + 9] = 5; /* CNAME TTL 600 -> 5 */
	b[n + 8] = 0;
	sendto(srv, b, m, 0, (struct sockaddr *)&from, sizeof(from));
	client_input(&d, 500000);
	CHECK(dns_get(&d, "short.example.org", &a, 500001, &why) == 0);
	for (k = 0; k < DNS_MAX_NAMES; k++)
		if (!strcmp(d.e[k].name, "short.example.org"))
			CHECK(d.e[k].next_ms == 500000 + DNS_TTL_MIN * 1000);
	dns_close(&d);
	close(srv);
	/* no resolver at all: a failure, not a wait */
	dns_init(&d);
	CHECK(dns_get(&d, "ntp.example.org", &a, 1000, &why) == -1);
	CHECK(!strncmp(why, "no DNS resolver", 15));
	/* udp_open: connected, random port */
	fd = udp_open(0x7f000001, 9);
	sl = sizeof(me);
	CHECK(fd >= 0 && getsockname(fd, (struct sockaddr *)&me, &sl) == 0 &&
	      ntohs(me.sin_port) >= 1024);
	if (fd >= 0)
		close(fd);
}

void test_dns(void)
{
	test_dns_wire();
	test_dns_client();
}

/* ---- SNTP ---- */

static void put32(unsigned char *b, uint32_t v)
{
	b[0] = (unsigned char)(v >> 24);
	b[1] = (unsigned char)(v >> 16);
	b[2] = (unsigned char)(v >> 8);
	b[3] = (unsigned char)v;
}

static void reply(unsigned char *p, const unsigned char orig[8], long long t2, long long t3)
{
	uint32_t s, f;

	memset(p, 0, NTP_PACKET);
	p[0] = 4 << 3 | 4; /* LI 0, VN 4, mode 4 (server) */
	p[1] = 2;
	put32(p + 4, 0x00000800); /* root delay 1/32 s */
	put32(p + 8, 0x00000400); /* root dispersion */
	{
		static const unsigned char refid[4] = { 0xc0, 0x00, 0x02, 0x01 };

		memcpy(p + 12, refid, sizeof(refid));
	}
	memcpy(p + 24, orig, 8);
	us_to_ntp(t2, &s, &f);
	put32(p + 32, s);
	put32(p + 36, f);
	us_to_ntp(t3, &s, &f);
	put32(p + 40, s);
	put32(p + 44, f);
}

void test_sntp(void)
{
	static const long long times[] = { 0, 1765879200123456LL, 2085978495999999LL,
					   2085978496000000LL, 4102444800000000LL };
	unsigned char p[NTP_PACKET + 4], orig[8], q[NTP_PACKET];
	struct sntp_reply r;
	long long off, delay, t;
	uint32_t s, f;
	int k;

	for (k = 0; k < 5; k++) {
		us_to_ntp(times[k], &s, &f);
		t = ntp_to_us(s, f);
		CHECK(t <= times[k] && times[k] - t <= 1);
	}
	us_to_ntp(0, &s, &f);
	CHECK(s == 2208988800u && f == 0);
	CHECK(ntp_to_us(0, 0) == 2085978496000000LL); /* era 1 starts 2036-02-07 */
	CHECK(ntp_to_us(0xffffffffu, 0) == 2085978495000000LL);
	CHECK(ntp_to_us(2208988800u, 0x80000000u) == 500000);

	sntp_request(q, 0x01020304, 0x05060708);
	CHECK(q[0] == 0x23 && q[1] == 0);
	CHECK(!memcmp(q + 40, "\x01\x02\x03\x04\x05\x06\x07\x08", 8));
	memcpy(orig, q + 40, 8);

	reply(p, orig, 1765879200000000LL, 1765879200000100LL);
	CHECK(sntp_parse(p, NTP_PACKET, orig, &r) == SNTP_OK);
	CHECK(r.stratum == 2 && r.t2_us == 1765879200000000LL);
	CHECK(r.t3_us >= 1765879200000099LL && r.t3_us <= 1765879200000100LL);
	CHECK(sntp_parse(p, NTP_PACKET + 4, orig, &r) == SNTP_OK); /* extension bytes */
	CHECK(sntp_parse(p, NTP_PACKET - 1, orig, &r) == SNTP_SHORT);
	p[0] = 0x23;
	CHECK(sntp_parse(p, NTP_PACKET, orig, &r) == SNTP_MODE);
	p[0] = 0x04;
	CHECK(sntp_parse(p, NTP_PACKET, orig, &r) == SNTP_VERSION);
	p[0] = 0x1c; /* VN 3 is fine */
	CHECK(sntp_parse(p, NTP_PACKET, orig, &r) == SNTP_OK);
	p[0] = 0xe4;
	CHECK(sntp_parse(p, NTP_PACKET, orig, &r) == SNTP_UNSYNC);
	p[0] = 0x24;
	p[24] ^= 1;
	CHECK(sntp_parse(p, NTP_PACKET, orig, &r) == SNTP_ORIGIN);
	p[24] ^= 1;
	p[1] = 0;
	memcpy(p + 12, "RATE", 4);
	CHECK(sntp_parse(p, NTP_PACKET, orig, &r) == SNTP_KOD);
	CHECK_STR(r.kiss, "RATE");
	p[1] = 16;
	CHECK(sntp_parse(p, NTP_PACKET, orig, &r) == SNTP_STRATUM);
	p[1] = 2;
	memset(p + 40, 0, 8);
	CHECK(sntp_parse(p, NTP_PACKET, orig, &r) == SNTP_ZERO);
	reply(p, orig, 1, 2);
	put32(p + 8, 17u << 16); /* 17 s of dispersion */
	CHECK(sntp_parse(p, NTP_PACKET, orig, &r) == SNTP_DIST);
	CHECK_STR(sntp_strerr(SNTP_KOD), "kiss-o'-death");
	/* mutations: no crash; whatever is accepted echoes our timestamp */
	for (k = 0; k < 30000; k++) {
		int i;

		reply(p, orig, 1765879200000000LL, 1765879200000100LL);
		for (i = 0; i < 1 + (int)(rnd32() % 3); i++)
			p[rnd32() % NTP_PACKET] = (unsigned char)rnd32();
		if (sntp_parse(p, k % 5 ? NTP_PACKET : rnd32() % NTP_PACKET, orig, &r) == SNTP_OK)
			CHECK(!memcmp(p + 24, orig, 8) && p[1] && p[1] <= 15);
	}

	/* offset and delay */
	/* a round trip below the clock's step was not measured: say its bound */
	CHECK(sntp_delay(0, 10000, &delay) == 1 && delay == 10000);
	CHECK(sntp_delay(-40, 10000, &delay) == 1 && delay == 10000);
	CHECK(sntp_delay(10000, 10000, &delay) == 0 && delay == 10000);
	CHECK(sntp_delay(20000, 10000, &delay) == 0 && delay == 20000);
	sntp_offset(0, 1000500, 1000600, 1100, &off, &delay);
	CHECK(off == 1000000 && delay == 1000);
	sntp_offset(2000000, 1000000, 1000010, 2000110, &off, &delay);
	CHECK(off == -1000050 && delay == 100);
	/* a 1970 clock against 2025: no overflow */
	sntp_offset(100000000LL, 1765879200000000LL, 1765879200000040LL, 100000100LL, &off, &delay);
	CHECK(off == 1765879100000000LL - 30 && delay == 60);

	CHECK(sntp_action(1, 5, 128000) == SA_STEP); /* the first sync always steps */
	CHECK(sntp_action(0, 128000, 128000) == SA_SLEW);
	CHECK(sntp_action(0, -128000, 128000) == SA_SLEW);
	CHECK(sntp_action(0, 128001, 128000) == SA_STEP);
	CHECK(sntp_action(0, -128001, 128000) == SA_STEP);
	CHECK(sntp_retry_ms(1, 1800000, 0) == 16000);
	CHECK(sntp_retry_ms(3, 1800000, 0) == 64000);
	CHECK(sntp_retry_ms(9, 1800000, 0) == 300000); /* unsynced: 5 min at most */
	CHECK(sntp_retry_ms(9, 1800000, 1) == 1800000);
	CHECK(sntp_retry_ms(40, 60000, 1) == 60000);
}

/* ---- the clock ---- */

static void write_file(const char *path, const char *s)
{
	FILE *f = fopen(path, "w");

	if (f) {
		fputs(s, f);
		fclose(f);
	}
}

void test_clock(void)
{
	const struct hw *h = fake_hw();
	FILE *o = fopen("/dev/null", "w");
	char dir[256], cfgdir[300], b[64];
	struct tstate t;
	long long now, v;

	CHECK(o != NULL);
	if (!o)
		return;
	/* the rate limit */
	CHECK(!clock_should_save(TS_UNSYNCED, 1765879200, -1, 1));
	CHECK(!clock_should_save(TS_UNSYNCED, 1765879200, -1, 0));
	CHECK(clock_should_save(TS_SYNCED, 1765879200, -1, 1));
	CHECK(!clock_should_save(TS_SYNCED, 1765879200, 1765879200 - 86399, 1));
	CHECK(clock_should_save(TS_SYNCED, 1765879200, 1765879200 - 86400, 1));
	CHECK(clock_should_save(TS_RESTORED, 1765879200, 1765879200 - 86400, 1));
	CHECK(!clock_should_save(TS_RESTORED, 1765879200, 1765879200 - 3600, 1));
	CHECK(clock_should_save(TS_SYNCED, 1765879200, 1765879200 + 3600, 1)); /* file ahead */
	CHECK(!clock_should_save(TS_RESTORED, 1765879200, 1765879200 + 3600, 1));
	CHECK(clock_should_save(TS_RESTORED, 1765879200, 1765879200 - 5, 0)); /* a reboot */
	CHECK(!clock_should_save(TS_SYNCED, 1765879200, 1765879200, 0)); /* the same value */
	CHECK(!clock_should_save(TS_SYNCED, 100, -1, 0)); /* 1970 is never saved */

	tmpdir(dir, sizeof(dir), "odi-clock");
	snprintf(cfgdir, sizeof(cfgdir), "%s/cfg", dir);
	mkdir(cfgdir, 0700);
	setenv("ODI_RUN_DIR", dir, 1);
	setenv("ODI_CONFIG_DIR", cfgdir, 1);
	odi_path_reset();
	fake_reset();

	/* nothing saved: unsynced, no save */
	CHECK(clock_restore(h, o) == 0 && fake.steps == 0);
	tstate_load(&t);
	CHECK(t.st == TS_UNSYNCED);
	CHECK(clock_save(h, 0) == 0 && clock_saved() < 0);
	/* a saved time ahead: stepped there, restored */
	now = h->clock_now(h->ctx) / 1000000;
	snprintf(b, sizeof(b), "%lld\n", now + 100000);
	write_file(odi_path(P_CLOCK), b);
	CHECK(clock_saved() == now + 100000);
	CHECK(clock_restore(h, o) == 0 && fake.steps == 1);
	v = h->clock_now(h->ctx) / 1000000;
	CHECK(v >= now + 100000 && v <= now + 100002);
	tstate_load(&t);
	CHECK(t.st == TS_RESTORED && t.restored == now + 100000);
	/* the daily save: not within a day of the file, then once */
	CHECK(clock_save(h, 1) == 0);
	fake.clock_off += 86400LL * 1000000;
	CHECK(clock_save(h, 1) == 1);
	CHECK(clock_saved() >= now + 100000 + 86400);
	CHECK(clock_save(h, 1) == 0);
	/* a reboot saves whatever moved */
	fake.clock_off += 5000000;
	CHECK(clock_save(h, 0) == 1);
	v = h->clock_now(h->ctx) / 1000000;
	CHECK(clock_save(h, 0) == 0 || clock_saved() >= v);
	/* every reboot odi does saves first */
	fake.clock_off += 5000000;
	v = h->clock_now(h->ctx) / 1000000;
	CHECK(sys_reboot(h) == 0 && fake.reboots == 1);
	CHECK(clock_saved() >= v && clock_saved() <= h->clock_now(h->ctx) / 1000000);
	/* a saved time behind the clock: kept, still restored */
	fake.steps = 0;
	snprintf(b, sizeof(b), "%lld\n", now - 1000);
	write_file(odi_path(P_CLOCK), b);
	CHECK(clock_restore(h, o) == 0 && fake.steps == 0);
	tstate_load(&t);
	CHECK(t.st == TS_RESTORED);
	/* the learned rate is saved with the time, and back at the boot */
	t.rate_s = 1800;
	tstate_save(&t);
	fake.rate = -121649;
	fake.clock_off += 5000000;
	CHECK(clock_save(h, 0) == 1);
	fake.rate = 0;
	CHECK(clock_restore(h, o) == 0 && fake.rate == -121649);
	tstate_load(&t);
	CHECK(t.st == TS_RESTORED && t.rate_s == 1800 && t.span_mono == 0);
	fake.rate = 0;
	setenv("FAKE_RATE_FAIL", "1", 1);
	CHECK(clock_restore(h, o) == 1 && fake.rate == 0);
	unsetenv("FAKE_RATE_FAIL");
	tstate_load(&t);
	CHECK(t.st == TS_RESTORED && t.rate_s == 0);
	/* a time without one, and nonsense for one */
	{
		static const char *const bad[] = { "",
						   "rate ",
						   "rate 500001 1800\n",
						   "rate -5 0\n",
						   "rate -5 14401\n",
						   "rate -5\n",
						   "rate -5 1800x\n",
						   "rat -5 1800\n" };
		size_t k;

		for (k = 0; k < sizeof(bad) / sizeof(bad[0]); k++) {
			snprintf(b, sizeof(b), "%lld\n%s", now, bad[k]);
			write_file(odi_path(P_CLOCK), b);
			fake.rate_sets = 0;
			CHECK(clock_saved() == now);
			CHECK(clock_restore(h, o) == 0 && fake.rate_sets == 0);
		}
	}
	/* nonsense in the file */
	write_file(odi_path(P_CLOCK), "12345\n");
	CHECK(clock_saved() < 0);
	write_file(odi_path(P_CLOCK), "1765879200x\n");
	CHECK(clock_saved() < 0);
	CHECK(clock_restore(h, o) == 0 && fake.steps == 0);
	tstate_load(&t);
	CHECK(t.st == TS_UNSYNCED);
	/* the state file round trip */
	memset(&t, 0, sizeof(t));
	t.st = TS_SYNCED;
	strcpy(t.server, "time.example:123");
	strcpy(t.addr, "192.0.2.1");
	t.offset_us = -1234;
	t.stepped = 1;
	t.sync_real = 1765879200;
	t.fails = 2;
	strcpy(t.err, "no reply");
	t.span_mono = 1234;
	t.span_us = -567;
	t.rate_s = 7200;
	CHECK(tstate_save(&t) == 0);
	memset(&t, 0, sizeof(t));
	tstate_load(&t);
	CHECK(t.st == TS_SYNCED && t.offset_us == -1234 && t.stepped && t.fails == 2 &&
	      t.sync_real == 1765879200 && t.span_mono == 1234 && t.span_us == -567 &&
	      t.rate_s == 7200);
	CHECK_STR(t.server, "time.example:123");
	CHECK_STR(t.err, "no reply");
	fake_reset();
	unsetenv("ODI_CONFIG_DIR");
	unsetenv("ODI_RUN_DIR");
	odi_path_reset();
	rmtree(dir);
	fclose(o);
}

/* One sync of the clock against a server with the right time, s seconds
 * after the last one, the clock running ppb fast on its own. The fake's
 * clock_off is the clock's error. Returns the offset measured, us. */
static long long sim_sync(struct sntpc *c, struct tstate *t, long long *mono, int s, long ppb)
{
	long long off;

	fake_clock_run(s, ppb);
	*mono += s;
	off = -fake.clock_off;
	CHECK(sntp_set(c, fake_hw(), t, off, *mono) == 0);
	c->synced = 1;
	return off;
}

static void sim_boot(struct sntpc *c, struct tstate *t, long long *mono)
{
	fake_reset();
	memset(t, 0, sizeof(*t));
	sntp_init(c);
	strcpy(c->server, "a.example");
	c->step_us = 1000000; /* the default */
	*mono = 100;
	fake.clock_off = -1765879200000000LL;
	sim_sync(c, t, mono, 0, 0); /* the first sync of the boot */
	CHECK(fake.steps == 1 && fake.rate_sets == 0 && fake.clock_off == 0);
}

/* Learning the clock's rate, on a simulated clock. */
void test_rate(void)
{
	/* a stick's own rate over seven intervals of 30 min, ppb fast */
	static const long own[] = { 150556, 166667, 117222, 95000, 110556, 131667, 79444 };
	struct sntpc c;
	struct tstate t;
	long long mono, off, last;
	long ppb;
	char b[24];
	int k;

	fmt_ppm(-121649, b, sizeof(b));
	CHECK_STR(b, "-121.6");
	fmt_ppm(50, b, sizeof(b));
	CHECK_STR(b, "+0.1");
	fmt_ppm(-49, b, sizeof(b));
	CHECK_STR(b, "0.0");

	/* a clock 122 ppm fast: 0.22 s ahead once, then right; the kernel
	 * slews nothing away that is taken for drift */
	sim_boot(&c, &t, &mono);
	off = sim_sync(&c, &t, &mono, 1800, 122000);
	CHECK(off == -219600);
	CHECK(fake.rate == -122000);
	for (k = 0; k < 20; k++) {
		off = sim_sync(&c, &t, &mono, 1800, 122000);
		CHECK(off >= -10 && off <= 10);
	}
	/* 60 ppm warmer: every offset is smaller than the last, none past 0 */
	last = -200000;
	for (k = 0; k < 40; k++) {
		off = sim_sync(&c, &t, &mono, 1800, 182000);
		CHECK(off > last && off <= 10);
		last = off;
	}
	CHECK(last > -2000);

	/* the noise of a real one: small offsets of both signs, no growth */
	sim_boot(&c, &t, &mono);
	sim_sync(&c, &t, &mono, 1800, own[0]);
	for (k = 1; k < 700; k++) {
		off = sim_sync(&c, &t, &mono, 1800, own[k % 7]);
		CHECK(off > -100000 && off < 100000);
		CHECK(fake.rate < -79444 && fake.rate > -166667);
	}
	/* the boot's step only: time never went back */
	CHECK(fake.steps == 1 && fake.slews == 700);

	/* a correction adds to the one in force */
	sim_boot(&c, &t, &mono);
	fake.rate = -100000;
	sim_sync(&c, &t, &mono, 1800, 122000);
	CHECK(fake.rate == -122000);
	/* and is limited */
	sim_boot(&c, &t, &mono);
	sim_sync(&c, &t, &mono, 1800, 700000);
	CHECK(fake.rate == -500000);
	memset(&t, 0, sizeof(t));
	ppb = 400000;
	CHECK(sntp_rate(&t, 360000, 1800, &ppb) == SR_SET && ppb == RATE_MAX);

	/* a slew that is not done at the next sync: what is left of it is
	 * not drift */
	sim_boot(&c, &t, &mono);
	fake.clock_off = 100000;
	t.span_mono = 0;
	sim_sync(&c, &t, &mono, 1, 0); /* a new span, 100 ms to slew */
	CHECK(fake.slews == 1 && fake.slew_left == -100000);
	for (k = 0; k < 15; k++)
		sim_sync(&c, &t, &mono, 60, 0);
	CHECK(fake.rate_sets == 1 && fake.rate == 0 && fake.clock_off == 0);

	/* the same with the clock drifting: 0.9 s to slew, 30 min of it, over
	 * syncs 10 min apart; what is done and what is left both count right */
	sim_boot(&c, &t, &mono);
	fake.clock_off = 900000;
	t.span_mono = 0;
	sim_sync(&c, &t, &mono, 1, 122000);
	for (k = 0; k < 2; k++) {
		sim_sync(&c, &t, &mono, 600, 122000);
		CHECK(fake.slew_left < -300000);
	}
	CHECK(fake.steps == 1 && fake.rate_sets == 1 && fake.rate == -122000);
	/* a slew that ended between two syncs */
	sim_boot(&c, &t, &mono);
	fake.clock_off = 300000;
	t.span_mono = 0;
	sim_sync(&c, &t, &mono, 1, 122000);
	sim_sync(&c, &t, &mono, 1800, 122000);
	CHECK(fake.steps == 1 && fake.rate_sets == 1 && fake.rate == -122000);

	/* short intervals are measured together */
	sim_boot(&c, &t, &mono);
	for (k = 0; k < 14; k++)
		sim_sync(&c, &t, &mono, 60, 122000);
	CHECK(fake.rate_sets == 0);
	sim_sync(&c, &t, &mono, 60, 122000);
	CHECK(fake.rate == -122000);

	/* a wrong server: its error is no drift, there or back */
	fake.clock_off = 5000000;
	sim_sync(&c, &t, &mono, 1800, 122000);
	CHECK(fake.rate == -122000 && fake.rate_sets == 1);
	CHECK(t.span_mono == mono && t.span_us == 0);
	/* another server: a new span, then learning goes on */
	strcpy(c.server, "b.example");
	fake.clock_off = 50000;
	sim_sync(&c, &t, &mono, 1800, 122000);
	CHECK(fake.rate == -122000 && fake.rate_sets == 1 && t.span_mono == mono);
	sim_sync(&c, &t, &mono, 1800, 122000);
	CHECK(fake.rate_sets == 2);
	/* the clock's own error is the drift less the correction in force:
	 * with -300 ppm, 1000 ppm too fast is 1300 (dropped), 1222 too slow 922 */
	memset(&t, 0, sizeof(t));
	ppb = -300000;
	CHECK(sntp_rate(&t, -900000, 900, &ppb) == SR_BAD && ppb == -300000);
	CHECK(sntp_rate(&t, 1100000, 1800, &ppb) == SR_SET && ppb == RATE_MAX);
	/* far out of range: no overflow */
	memset(&t, 0, sizeof(t));
	ppb = 5;
	CHECK(sntp_rate(&t, 4000000000000000LL, 1800, &ppb) == SR_BAD && ppb == 5);
	CHECK(sntp_rate(&t, -4000000000000000LL, 3600, &ppb) == SR_BAD && ppb == 5);

	/* the kernel refuses: the clock is set all the same, nothing learned */
	sim_boot(&c, &t, &mono);
	setenv("FAKE_RATE_FAIL", "1", 1);
	sim_sync(&c, &t, &mono, 1800, 122000);
	unsetenv("FAKE_RATE_FAIL");
	CHECK(fake.rate == 0 && t.rate_s == 0 && t.st == TS_SYNCED && fake.slew_left == -219600);
	fake_reset();
}

/* adjtimex() and adjtime() of the stick, in place of the host's, which
 * would touch the host's clock: Linux 2.6.30's do_adjtimex() for the modes
 * odi uses, and musl's adjtime() on top. */
static struct {
	long adjust; /* what a slew has left, us */
	long freq; /* 2^-16 ppm */
	unsigned modes;
} kernel;

int adjtimex(struct timex *tx)
{
	long left = kernel.adjust;

	kernel.modes = tx->modes;
	if (tx->modes & 0x8000) {
		if (!(tx->modes & ADJ_OFFSET)) {
			errno = EINVAL;
			return -1;
		}
		if (!(tx->modes & 0x2000)) /* else ADJ_OFFSET_SS_READ */
			kernel.adjust = tx->offset;
	} else {
		if (tx->modes & ADJ_FREQUENCY)
			kernel.freq = tx->freq > 500L << 16      ? 500L << 16
				      : tx->freq < -500L * 65536 ? -500L * 65536
								 : tx->freq;
		left = 0; /* the PLL's offset, not the slew's */
	}
	tx->offset = left;
	tx->freq = kernel.freq;
	return 5; /* TIME_ERROR: STA_UNSYNC is set. Not a failure */
}

/* NOLINTNEXTLINE(readability-inconsistent-declaration-parameter-name): glibc's are reserved */
int adjtime(const struct timeval *in, struct timeval *out)
{
	struct timex tx;

	memset(&tx, 0, sizeof(tx));
	if (in) {
		tx.offset = in->tv_sec * 1000000 + in->tv_usec;
		tx.modes = ADJ_OFFSET_SINGLESHOT;
	}
	if (adjtimex(&tx) < 0)
		return -1;
	if (out) {
		out->tv_sec = tx.offset / 1000000;
		out->tv_usec = tx.offset % 1000000;
	}
	return 0;
}

/* hw_linux.c's clock calls, on that kernel. */
void test_hw_clock(void)
{
	static const long rates[] = { -121649, 121649, 1, -1, 0, 500000, -500000 };
	const struct hw *h = hw_linux();
	long long left = 1;
	long ppb;
	size_t k;

	memset(&kernel, 0, sizeof(kernel));
	CHECK(h->clock_slew_left(h->ctx, &left) == 0 && left == 0);
	CHECK(h->clock_slew(h->ctx, -1300000) == 0 && kernel.adjust == -1300000);
	kernel.adjust = -1250000; /* 100 s later */
	left = 0;
	CHECK(h->clock_slew_left(h->ctx, &left) == 0 && left == -1250000);
	CHECK(kernel.adjust == -1250000); /* read, not ended */
	for (k = 0; k < sizeof(rates) / sizeof(rates[0]); k++) {
		CHECK(h->clock_rate_set(h->ctx, rates[k]) == 0);
		CHECK(kernel.modes == ADJ_FREQUENCY);
		CHECK(h->clock_rate(h->ctx, &ppb) == 0 && ppb == rates[k]);
	}
	/* -500 ppm is the kernel's -500 << 16; a rate leaves the slew alone */
	CHECK(kernel.modes == 0 && kernel.freq == -32768000 && kernel.adjust == -1250000);
}

/* Boot-loop safe mode: the counter, the threshold, what clears it, and
 * the [log]/[snmp] tables taken over from odi.toml. */
void test_safe(void)
{
	static struct cfg st, c;
	FILE *o = fopen("/dev/null", "w");
	char dir[256], cfgdir[300], why[128], e[128];
	int k;

	tmpdir(dir, sizeof(dir), "odi-safe");
	snprintf(cfgdir, sizeof(cfgdir), "%s/cfg", dir);
	mkdir(cfgdir, 0700);
	setenv("ODI_RUN_DIR", dir, 1);
	setenv("ODI_CONFIG_DIR", cfgdir, 1);
	odi_path_reset();

	CHECK(safe_boots() == 0 && !safe_active(NULL, 0));
	for (k = 0; k < SAFE_AFTER; k++) /* boots 1..3 run normally */
		CHECK(safe_boot(o, why, sizeof(why)) == 0 && safe_boots() == k + 1);
	CHECK(safe_boot(o, why, sizeof(why)) == 1 && safe_boots() == SAFE_AFTER + 1);
	CHECK(strstr(why, "3 boots in a row") != NULL);
	/* a healthy boot clears the count, but not in safe mode */
	CHECK(safe_mark(why) == 0 && safe_active(e, sizeof(e)) && !strcmp(e, why));
	CHECK(safe_healthy() == 0 && safe_boots() == SAFE_AFTER + 1);
	unlink(odi_path(P_SAFE));
	CHECK(safe_healthy() == 1 && safe_boots() == 0);
	CHECK(safe_healthy() == 0); /* nothing to do: no write */
	CHECK(safe_boot(o, why, sizeof(why)) == 0 && safe_off() == 0 && safe_boots() == 0);
	/* a damaged count file is read as a number or 0, never negative */
	CHECK(atomic_write(odi_path(P_BOOTS), "junk\n", 5) == 0 && safe_boots() == 0);
	CHECK(atomic_write(odi_path(P_BOOTS), "-7\n", 3) == 0 && safe_boots() == 0);

	/* the threshold: system.safe_mode.boots in odi.toml; 0 = never; a file
	 * that does not parse, or a bad value, means the default 3 */
	{
		static const struct {
			const char *toml;
			int after; /* boots before safe mode; 0 never */
		} tc[] = {
			{ NULL, 3 },
			{ "[system.safe_mode]\nboots = 0\n", 0 },
			{ "[system.safe_mode]\nboots = 1\n", 1 },
			{ "[system.safe_mode]\nboots = 3\n", 3 },
			{ "[system.safe_mode]\nboots = 5\n", 5 },
			{ "[system.safe_mode]\nboots = 21\n", 3 }, /* out of range */
			{ "[system.safe_mode]\nboots = -1\n", 3 },
			{ "[system.safe_mode]\nboots = \"two\"\n", 3 }, /* wrong type */
			{ "[system.safe_mode]\nboots = 0\n[[[broken\n", 3 }, /* does not parse */
			{ "[identity]\ngpon_sn = \"ABCD12345678\"\n", 3 }, /* not set */
		};
		unsigned t;

		for (t = 0; t < sizeof(tc) / sizeof(tc[0]); t++) {
			int b, got = -1;

			unlink(odi_path(P_STARTUP));
			if (tc[t].toml)
				atomic_write(odi_path(P_STARTUP), tc[t].toml, strlen(tc[t].toml));
			safe_off();
			for (b = 1; b <= 12 && got < 0; b++)
				if (safe_boot(o, why, sizeof(why)))
					got = b - 1; /* unhealthy boots before this one */
			if (got < 0)
				got = 0;
			CHECK(got == tc[t].after);
			if (got != tc[t].after)
				fprintf(stderr, "  case %u: safe mode after %d boots, want %d\n", t,
					got, tc[t].after);
			CHECK(safe_boots() >= (tc[t].after ? tc[t].after + 1 : 12)); /* still counted */
			CHECK(safe_threshold() == tc[t].after);
		}
		unlink(odi_path(P_STARTUP));
		safe_off();
	}

	/* only [log] and [snmp] come from odi.toml, and only when valid */
	{
		static const char t[] = "[management]\naddress = \"10.9.9.9/24\"\n"
					"[log]\ntargets = [\"192.0.2.7\"]\nformat = \"rfc3164\"\n"
					"[snmp]\nenable = true\ncommunity = \"c0mm\"\n"
					"trap_receivers = [\"192.0.2.8\"]\n";

		cfg_init(&st);
		CHECK(cfg_load_text(&st, t, strlen(t), "t", NULL, e, sizeof(e)) == 0);
	}
	safe_config(&c, &st, o);
	CHECK_STR(cfg_str(&c, K("management.address")),
		  cfg_str(cfg_defaults(), K("management.address")));
	CHECK(cfg_list_n(&c, K("log.targets")) == 1);
	CHECK_STR(cfg_list_item(&c, K("log.targets"), 0), "192.0.2.7");
	CHECK_STR(cfg_str(&c, K("log.format")), "rfc3164");
	CHECK(cfg_int(&c, K("snmp.enable")) == 1);
	CHECK_STR(cfg_str(&c, K("snmp.community")), "c0mm");
	CHECK_STR(cfg_list_item(&c, K("snmp.trap_receivers"), 0), "192.0.2.8");
	CHECK(cfg_validate(&c, e, sizeof(e)) == 0);
	/* no startup config: plain defaults */
	safe_config(&c, NULL, o);
	CHECK(cfg_list_n(&c, K("log.targets")) == 0 && cfg_int(&c, K("snmp.enable")) == 0);

	unsetenv("ODI_CONFIG_DIR");
	unsetenv("ODI_RUN_DIR");
	odi_path_reset();
	rmtree(dir);
	fclose(o);
}

/* The backup archive: a round trip, then every kind of damage. */
static int bk_from(const char *a, size_t n, const char *stage, struct bk_info *i, char *e, size_t cap)
{
	char *copy = malloc(n ? n : 1); /* fmemopen takes a non-const buffer */
	FILE *f;
	int r;

	if (!copy)
		return -2;
	memcpy(copy, a, n);
	if (!(f = fmemopen(copy, n, "rb"))) {
		free(copy);
		return -2;
	}
	r = bk_read(f, stage, i, e, cap);
	fclose(f);
	free(copy);
	return r;
}

static void bk_damage(const char *a, size_t n, const char *from, const char *to, const char *want,
		      const char *stage)
{
	static char b[8192];
	struct bk_info i;
	char e[256] = "";
	const char *p = memmem(a, n, from, strlen(from));
	size_t j, k, m, fl = strlen(from), tl = strlen(to);

	CHECK(p != NULL);
	if (!p)
		return;
	k = (size_t)(p - a);
	m = 0;
	memcpy(b, a, k);
	m += k;
	for (j = 0; j < tl; j++) /* the text only, no NUL: b is an archive, not a string */
		b[m++] = to[j];
	memcpy(b + m, p + fl, n - k - fl);
	m += n - k - fl;
	CHECK(bk_from(b, m, stage, &i, e, sizeof(e)) == -1 && strstr(e, want));
	if (!strstr(e, want))
		fprintf(stderr, "  damage %s -> %s: %s\n", from, to, e);
}

void test_backup(void)
{
	static char a[8192], b[8192];
	struct bk_info info = { 0 };
	char dir[256], cfgdir[300], stage[320], sp[400], e[256];
	FILE *f;
	size_t n, k;
	int it;

	tmpdir(dir, sizeof(dir), "odi-backup");
	snprintf(cfgdir, sizeof(cfgdir), "%s/cfg", dir);
	snprintf(stage, sizeof(stage), "%s/stage", dir);
	mkdir(cfgdir, 0700);
	setenv("ODI_RUN_DIR", dir, 1);
	setenv("ODI_CONFIG_DIR", cfgdir, 1);
	odi_path_reset();
	CHECK(atomic_write(odi_path(P_STARTUP), "[identity]\ngpon_sn = \"ABCD12345678\"\n", 36) == 0);
	CHECK(atomic_write(odi_path(P_HOSTKEY), "KEY\n\0bin", 8) == 0);
	CHECK(atomic_write(odi_path(P_XML_HS), "<Config>\n</Config>", 18) == 0);

	f = fmemopen(a, sizeof(a), "wb");
	CHECK(f != NULL);
	if (!f)
		return;
	CHECK(bk_write(f, "2026-12-16T10:00:00Z odi test", e, sizeof(e)) == 0);
	n = (size_t)ftell(f);
	fclose(f);
	CHECK(!strncmp(a, "odi-backup 1\ncreated 2026-12-16T10:00:00Z odi test\nfile odi.toml 36 ",
		       66));
	CHECK(memmem(a, n, "file lastgood.xml", 17) == NULL); /* not there: not in it */
	CHECK(bk_from(a, n, stage, &info, e, sizeof(e)) == 0);
	CHECK(info.have[BKF_TOML] && info.have[BKF_HOSTKEY] && info.have[BKF_XML_HS] &&
	      !info.have[BKF_XML_CS]);
	CHECK_STR(info.created, "2026-12-16T10:00:00Z odi test");
	bk_stage_path(stage, BKF_HOSTKEY, sp, sizeof(sp));
	{
		char k8[16];
		FILE *g = fopen(sp, "rb");

		CHECK(g && fread(k8, 1, sizeof(k8), g) == 8 && !memcmp(k8, "KEY\n\0bin", 8));
		if (g)
			fclose(g);
	}

	bk_damage(a, n, "odi-backup 1", "odi-backup 2", "format 2", stage);
	bk_damage(a, n, "odi-backup 1", "tar", "not an odi backup", stage);
	bk_damage(a, n, "created ", "made ", "no created line", stage);
	bk_damage(a, n, "ABCD1234", "ABCD1235", "odi.toml checksum", stage);
	bk_damage(a, n, "file lastgood_hs.xml", "file passwd", "unknown file passwd", stage);
	bk_damage(a, n, "file odi.toml 36", "file odi.toml 3600000", "larger than 128 KiB", stage);
	bk_damage(a, n, "file odi.toml 36", "file odi.toml 3x", "bad line", stage);
	bk_damage(a, n, "\nend ", "\nend 0", "checksum", stage);
	bk_damage(a, n, "</Config>", "</Config>\n", "bad line", stage);
	/* the whole-archive checksum catches a consistent edit of one file */
	{
		struct md5 m;
		char hex[33], *p;
		size_t off;

		memcpy(b, a, n);
		p = memmem(b, n, "ABCD12345678", 12);
		off = (size_t)(p - b);
		b[off + 11] = '9';
		md5_init(&m);
		md5_update(&m, "[identity]\ngpon_sn = \"ABCD12345679\"\n", 36);
		md5_hex(&m, hex);
		p = memmem(b, n, "file odi.toml 36 ", 17);
		memcpy(p + 17, hex, 32);
		CHECK(bk_from(b, n, stage, &info, e, sizeof(e)) == -1 &&
		      strstr(e, "damaged backup: checksum"));
	}
	/* cut short anywhere, data after the end, a duplicate, no odi.toml */
	for (k = 0; k < n; k += 7)
		CHECK(bk_from(a, k, stage, &info, e, sizeof(e)) == -1);
	memcpy(b, a, n);
	b[n] = 'x';
	CHECK(bk_from(b, n + 1, stage, &info, e, sizeof(e)) == -1 && strstr(e, "after the end"));
	unlink(odi_path(P_STARTUP));
	f = fmemopen(b, sizeof(b), "wb");
	CHECK(f != NULL);
	if (!f)
		return;
	CHECK(bk_write(f, "x", e, sizeof(e)) == 0);
	k = (size_t)ftell(f);
	fclose(f);
	CHECK(bk_from(b, k, stage, &info, e, sizeof(e)) == -1 && strstr(e, "no odi.toml"));
	/* random damage: never accepted unless the bytes are unchanged, never a crash */
	for (it = 0; it < 20000; it++) {
		int j, nm = 1 + (int)(rnd32() % 3), changed = 0;

		memcpy(b, a, n);
		for (j = 0; j < nm; j++) {
			size_t at = rnd32() % n;
			char c = (char)(rnd32() & 0xff);

			changed |= b[at] != c;
			b[at] = c;
		}
		/* a damaged archive must not be accepted */
		CHECK(!(changed && bk_from(b, n, stage, &info, e, sizeof(e)) == 0 && memcmp(a, b, n)));
	}
	unsetenv("ODI_CONFIG_DIR");
	unsetenv("ODI_RUN_DIR");
	odi_path_reset();
	rmtree(dir);
}

/* ---- vlan.mode pvid: the VID from the OLT's rule (pvid.h) ---- */

static int classify(const struct l2rule *r, int n, int cur, struct pv_scan *s)
{
	pv_classify(r, n, 1, cur, 0, s);
	return s->kind;
}

/* One scan through the step. */
static int step(struct pvid *p, int kind, int vid, int rule, int n, long long now)
{
	struct pv_scan s;

	memset(&s, 0, sizeof(s));
	s.kind = kind;
	s.vid = vid;
	s.rule = rule;
	s.n = n;
	return pv_step(p, &s, 0, now);
}

/* What a dump that was not read whole says: nothing, but for a manual rule
 * that it did show. */
static void test_pvid_unread(void)
{
	const struct l2rule ours = { 255, -1, 66 }, olts = { 128, 10, 70 };
	struct pv_scan s;
	struct pvid p;

	pv_classify(NULL, 0, 0, 66, 0, &s);
	CHECK(s.kind == PVS_UNREAD);
	pv_classify(&olts, 1, 0, 0, 0, &s); /* others may be missing */
	CHECK(s.kind == PVS_UNREAD);
	pv_classify(&ours, 1, 0, 66, 0, &s);
	CHECK(s.kind == PVS_MANUAL && s.vid == 66);

	/* no missing rule, and no learning cycle, however many there are */
	pv_init(&p, 0, 66);
	CHECK(step(&p, PVS_UNREAD, 0, -1, 0, 15) == PVA_NONE);
	CHECK(step(&p, PVS_UNREAD, 0, -1, 0, 45) == PVA_NONE);
	CHECK(step(&p, PVS_UNREAD, 0, -1, 0, 120) == PVA_NONE);
	CHECK(p.missing == 0 && p.cur == 66 && p.fault == PVE_NONE && p.status == PVST_WAIT);
	/* between two that miss it, it takes nothing back either */
	CHECK(step(&p, PVS_MISSING, 0, -1, 0, 700) == PVA_NONE && p.missing == 1);
	CHECK(step(&p, PVS_UNREAD, 0, -1, 0, 760) == PVA_NONE && p.missing == 1);
	CHECK(step(&p, PVS_MISSING, 0, -1, 0, 820) == PVA_OFF && p.phase == PH_LEARN);
	/* in the cycle: the known VID back, and not "the OLT gives none" */
	CHECK(step(&p, PVS_UNREAD, 0, -1, 0, 830) == PVA_SET && p.cur == 66);
	CHECK(p.event == PVE_NONE && p.fault == PVE_NONE && p.phase == PH_RUN);
	/* its rule is still missing: said at the next scan, the cycle waits */
	CHECK(step(&p, PVS_MISSING, 0, -1, 0, 890) == PVA_NONE && p.event == PVE_WAITING);
	CHECK(step(&p, PVS_MISSING, 0, -1, 0, 1420) == PVA_OFF);
	/* the VID set, its check unread: not "did not take effect" */
	CHECK(step(&p, PVS_ONE, 70, 128, 0, 1430) == PVA_SET && p.cur == 70);
	CHECK(step(&p, PVS_UNREAD, 0, -1, 0, 1440) == PVA_NONE && p.phase == PH_APPLY);
	CHECK(p.fault != PVE_NOTAPPLIED);
	CHECK(step(&p, PVS_MANUAL, 70, 255, 0, 1500) == PVA_NONE && p.event == PVE_INEFFECT);
}

/* Two scans without the rule wanted: the second may start a cycle. */
static int cycle(struct pvid *p, long long now)
{
	if (step(p, PVS_MISSING, 0, -1, 0, now - 5) != PVA_NONE)
		return -1;
	return step(p, PVS_MISSING, 0, -1, 0, now);
}

static int load(struct cfg *c, const char *text)
{
	char e[128];

	return cfg_load_text(c, text, strlen(text), "t", NULL, e, sizeof(e));
}

static const char *pvtext(const struct pvid *p)
{
	static char t[200];

	pv_text(p, t, sizeof(t));
	return t;
}

static void rule(struct l2rule *r, int index, int cvid, int ponvid)
{
	r->index = index;
	r->cvid = cvid;
	r->ponvid = ponvid;
}

static void test_pvid_classify(void)
{
	struct l2rule r[L2_MAX];
	struct pv_scan s;
	int k;

	/* the PON VID: the C-VID action's, else the filter's (as is) */
	rule(&r[0], 128, 10, 66);
	CHECK(pv_rule_vid(&r[0]) == 66);
	r[0].ponvid = -1;
	CHECK(pv_rule_vid(&r[0]) == 10);
	/* manual PVID on: its own rule (untagged -> the VID), or missing */
	rule(&r[0], 255, -1, 66);
	CHECK(classify(r, 1, 66, &s) == PVS_MANUAL && s.vid == 66 && s.rule == 255);
	CHECK(classify(r, 1, 67, &s) == PVS_MISSING && s.rule == -1);
	CHECK(classify(r, 0, 66, &s) == PVS_MISSING);
	r[0].cvid = 10; /* a translation is not the manual rule */
	CHECK(classify(r, 1, 66, &s) == PVS_MISSING);
	/* manual PVID off: the OLT's rules as its MEs give them */
	rule(&r[0], 128, 66, -1);
	CHECK(classify(r, 1, 0, &s) == PVS_ONE && s.vid == 66 && s.rule == 128);
	rule(&r[1], 130, 66, -1); /* the same VID twice */
	CHECK(classify(r, 2, 0, &s) == PVS_ONE && s.vid == 66 && s.rule == 128);
	r[1].cvid = 67;
	CHECK(classify(r, 2, 0, &s) == PVS_MANY && s.n == 2 && s.rule == -1);
	CHECK(classify(r, 0, 0, &s) == PVS_NONE);
	r[0].cvid = -1; /* untagged as is: no VID */
	CHECK(classify(r, 1, 0, &s) == PVS_BAD && s.vid == -1);
	r[0].cvid = 4009; /* RG's LAN VLAN: never */
	CHECK(classify(r, 1, 0, &s) == PVS_BAD && s.vid == 4009);
	r[0].cvid = 0; /* priority-tagged */
	CHECK(classify(r, 1, 0, &s) == PVS_BAD);
	r[0].cvid = 77;
	pv_classify(r, 1, 1, 0, 77, &s); /* management.vlan: never */
	CHECK(s.kind == PVS_BAD && s.vid == 77);
	/* more rules than kept: what the others give is not known */
	for (k = 0; k < L2_MAX; k++)
		rule(&r[k], 128 + k, 66, -1);
	CHECK(classify(r, L2_MAX + 1, 0, &s) == PVS_MANY && s.n == L2_MAX + 1);
	CHECK(pv_usable(1, 0) && pv_usable(4094, 0) && !pv_usable(4095, 0) && !pv_usable(0, 0));
	CHECK(!pv_usable(4000, 0) && !pv_usable(4005, 0) && !pv_usable(4012, 0));
}

static void test_pvid_auto(void)
{
	struct pvid p;
	int k;

	/* from the OLT, 66 known: its manual rule is there */
	pv_init(&p, 0, 66);
	CHECK(p.cur == 66 && p.status == PVST_WAIT);
	CHECK_STR(pvtext(&p), "vid 66 (from the OLT earlier; not read yet)");
	CHECK(step(&p, PVS_MANUAL, 66, 255, 0, 100) == PVA_NONE && p.event == PVE_NONE);
	CHECK_STR(pvtext(&p), "vid 66 (from the OLT)"); /* its rule not seen this boot */
	/* the OLT moves to 67: two scans without the rule, then one cycle */
	CHECK(step(&p, PVS_MISSING, 0, -1, 0, 200) == PVA_NONE);
	CHECK(step(&p, PVS_MISSING, 0, -1, 0, 230) == PVA_OFF && p.cur == 0 && p.phase == PH_LEARN);
	CHECK_STR(pvtext(&p),
		  "vid 66: its rule is missing; reading the OLT's (manual PVID off for now)");
	CHECK(step(&p, PVS_ONE, 67, 128, 0, 240) == PVA_SET && p.cur == 67 && p.known == 67);
	CHECK(p.event == PVE_LEARNED && p.ev_from == 66 && p.olt == 67 && p.rule == 128);
	CHECK_STR(pvtext(&p), "vid 67 (from the OLT, rule 128): set, not checked yet");
	CHECK(p.fault == PVE_NONE && p.changes == 1);
	/* its rule is there: said once more, once */
	CHECK(step(&p, PVS_MANUAL, 67, 255, 0, 250) == PVA_NONE && p.event == PVE_INEFFECT);
	CHECK(p.ev_from == 66 && p.changes == 1);
	CHECK(p.status == PVST_OK && p.phase == PH_RUN);
	CHECK(step(&p, PVS_MANUAL, 67, 255, 0, 251) == PVA_NONE && p.event == PVE_NONE);
	CHECK_STR(pvtext(&p), "vid 67 (from the OLT, rule 128)");
	/* the rate limit: no second cycle within PV_CYCLE of the first */
	CHECK(step(&p, PVS_MISSING, 0, -1, 0, 300) == PVA_NONE);
	CHECK(step(&p, PVS_MISSING, 0, -1, 0, 230 + PV_CYCLE - 1) == PVA_NONE);
	CHECK_STR(pvtext(&p), "vid 67: its rule is missing; the OLT's is read again within 600 s");
	CHECK(step(&p, PVS_MISSING, 0, -1, 0, 230 + PV_CYCLE) == PVA_OFF);
	/* a VID that does not take effect: an event, then no change at all */
	CHECK(step(&p, PVS_ONE, 68, 128, 0, 840) == PVA_SET && p.cur == 68);
	CHECK(step(&p, PVS_MISSING, 0, -1, 0, 850) == PVA_NONE && p.event == PVE_NOTAPPLIED);
	CHECK(p.phase == PH_STOP && p.fault == PVE_NOTAPPLIED && p.changes == 2);
	CHECK_STR(pvtext(&p),
		  "vid 68 (from the OLT, rule 128): did not take effect; used from the next boot");
	for (k = 0; k < 10; k++)
		CHECK(step(&p, PVS_MISSING, 0, -1, 0, 1000 + k * PV_CYCLE) == PVA_NONE &&
		      p.event == PVE_NONE && p.fault == PVE_NOTAPPLIED);
	/* an omci_app restart (with 68) does not start it again */
	pv_restarted(&p, 68);
	CHECK(p.phase == PH_STOP && step(&p, PVS_MISSING, 0, -1, 0, 9000) == PVA_NONE);
	CHECK(step(&p, PVS_MISSING, 0, -1, 0, 9900) == PVA_NONE);
	/* ... a rule that comes after all is taken */
	CHECK(p.fault == PVE_NOTAPPLIED);
	CHECK(step(&p, PVS_MANUAL, 68, 255, 0, 9910) == PVA_NONE && p.status == PVST_OK);
	CHECK(p.fault == PVE_NONE && p.event == PVE_INEFFECT && p.ev_from == 67);
}

static void test_pvid_pinned(void)
{
	struct pvid p;

	pv_init(&p, 66, 0);
	CHECK(p.cur == 66 && p.known == 66);
	CHECK_STR(pvtext(&p), "vid 66 (pinned; OLT rule not read yet)");
	CHECK(step(&p, PVS_MANUAL, 66, 255, 0, 100) == PVA_NONE);
	CHECK_STR(pvtext(&p), "vid 66 (pinned; OLT agrees)");
	/* the OLT now says 67: an event (once per VID), vlan.vid set again */
	CHECK(step(&p, PVS_MISSING, 0, -1, 0, 200) == PVA_NONE);
	CHECK(step(&p, PVS_MISSING, 0, -1, 0, 210) == PVA_OFF);
	CHECK(step(&p, PVS_ONE, 67, 128, 0, 220) == PVA_SET && p.cur == 66 && p.known == 66);
	CHECK(p.event == PVE_MISMATCH && p.olt == 67 && p.changes == 1);
	CHECK_STR(pvtext(&p), "vid 66 (pinned; OLT now says 67, rule 128)");
	CHECK(step(&p, PVS_MISSING, 0, -1, 0, 230) == PVA_NONE && p.status == PVST_MISMATCH);
	CHECK(cycle(&p, 210 + PV_CYCLE) == PVA_OFF && p.fault == PVE_MISMATCH);
	CHECK(step(&p, PVS_ONE, 67, 128, 0, 220 + PV_CYCLE) == PVA_SET && p.event == PVE_NONE);
	CHECK(p.fault == PVE_MISMATCH && p.changes == 1);
	CHECK(cycle(&p, 210 + 2 * PV_CYCLE) == PVA_OFF);
	CHECK(step(&p, PVS_ONE, 68, 128, 0, 220 + 2 * PV_CYCLE) == PVA_SET);
	CHECK(p.event == PVE_MISMATCH && p.olt == 68);
	/* back to 66: the OLT agrees again, the fault is over */
	CHECK(step(&p, PVS_MANUAL, 66, 255, 0, 230 + 2 * PV_CYCLE) == PVA_NONE);
	CHECK(p.fault == PVE_NONE && p.event == PVE_NONE && p.changes == 3);
	CHECK_STR(pvtext(&p), "vid 66 (pinned; OLT agrees)");
	/* ... and 68 once more: said again */
	CHECK(cycle(&p, 210 + 3 * PV_CYCLE) == PVA_OFF);
	CHECK(step(&p, PVS_ONE, 68, 128, 0, 220 + 3 * PV_CYCLE) == PVA_SET);
	CHECK(p.event == PVE_MISMATCH && p.olt == 68);
	CHECK(step(&p, PVS_MANUAL, 66, 255, 0, 230 + 3 * PV_CYCLE) == PVA_NONE);
	/* the OLT gives 66 yet the rule was missing: once more, then given up */
	CHECK(step(&p, PVS_MISSING, 0, -1, 0, 210 + 4 * PV_CYCLE) == PVA_NONE);
	CHECK(step(&p, PVS_MISSING, 0, -1, 0, 220 + 4 * PV_CYCLE) == PVA_OFF);
	CHECK(step(&p, PVS_ONE, 66, 128, 0, 230 + 4 * PV_CYCLE) == PVA_SET && p.phase == PH_APPLY);
	CHECK(step(&p, PVS_MISSING, 0, -1, 0, 240 + 4 * PV_CYCLE) == PVA_NONE);
	CHECK(p.event == PVE_NOTAPPLIED && p.phase == PH_STOP);

	/* a mismatch, no VID, the same mismatch: each is a fault of its own.
	 * A pinned VID the OLT never had is no change by the OLT */
	pv_init(&p, 66, 0);
	CHECK(cycle(&p, 110) == PVA_OFF);
	CHECK(step(&p, PVS_ONE, 67, 128, 0, 120) == PVA_SET && p.event == PVE_MISMATCH);
	CHECK(p.changes == 0);
	CHECK(cycle(&p, 110 + PV_CYCLE) == PVA_OFF);
	CHECK(step(&p, PVS_NONE, 0, -1, 0, 120 + PV_CYCLE) == PVA_SET);
	CHECK(p.event == PVE_UNRESOLVED && p.fault == PVE_UNRESOLVED);
	CHECK(cycle(&p, 110 + 2 * PV_CYCLE) == PVA_OFF);
	CHECK(step(&p, PVS_ONE, 67, 128, 0, 120 + 2 * PV_CYCLE) == PVA_SET);
	CHECK(p.event == PVE_MISMATCH && p.fault == PVE_MISMATCH);
}

static void test_pvid_unresolved(void)
{
	struct pvid p;

	/* the OLT gives no single usable VID: the known one stays */
	pv_init(&p, 0, 66);
	CHECK(step(&p, PVS_MISSING, 0, -1, 0, 100) == PVA_NONE);
	CHECK(step(&p, PVS_MISSING, 0, -1, 0, 110) == PVA_OFF);
	CHECK(step(&p, PVS_MANY, 0, -1, 2, 120) == PVA_SET && p.cur == 66 && p.known == 66);
	CHECK(p.event == PVE_UNRESOLVED);
	CHECK_STR(pvtext(&p), "vid 66 (kept: the OLT's rules give 2 VIDs)");
	CHECK(cycle(&p, 110 + PV_CYCLE) == PVA_OFF && p.fault == PVE_UNRESOLVED);
	CHECK(step(&p, PVS_MANY, 0, -1, 2, 120 + PV_CYCLE) == PVA_SET && p.event == PVE_NONE);
	CHECK(cycle(&p, 110 + 2 * PV_CYCLE) == PVA_OFF);
	CHECK(step(&p, PVS_NONE, 0, -1, 0, 120 + 2 * PV_CYCLE) == PVA_SET);
	CHECK(p.event == PVE_UNRESOLVED);
	CHECK_STR(pvtext(&p), "vid 66 (kept: no OLT rule for the LAN port)");
	CHECK(cycle(&p, 110 + 3 * PV_CYCLE) == PVA_OFF);
	CHECK(step(&p, PVS_BAD, 4009, 128, 0, 120 + 3 * PV_CYCLE) == PVA_SET && p.cur == 66);
	CHECK_STR(pvtext(&p), "vid 66 (kept: the OLT's VID 4009 is management.vlan or reserved)");
	CHECK(cycle(&p, 110 + 4 * PV_CYCLE) == PVA_OFF);
	CHECK(step(&p, PVS_BAD, -1, 128, 0, 120 + 4 * PV_CYCLE) == PVA_SET);
	CHECK_STR(pvtext(&p), "vid 66 (kept: the OLT's rule passes untagged frames as is)");
	/* a usable VID clears it: the same reason later is said again */
	CHECK(cycle(&p, 110 + 5 * PV_CYCLE) == PVA_OFF);
	CHECK(step(&p, PVS_ONE, 66, 128, 0, 120 + 5 * PV_CYCLE) == PVA_SET && p.event == PVE_NONE);
	CHECK(p.fault == PVE_UNRESOLVED); /* until its rule is there */
	CHECK(step(&p, PVS_MANUAL, 66, 255, 0, 130 + 5 * PV_CYCLE) == PVA_NONE);
	CHECK(p.fault == PVE_NONE && p.changes == 0);
	CHECK(cycle(&p, 110 + 6 * PV_CYCLE) == PVA_OFF);
	CHECK(step(&p, PVS_BAD, -1, 128, 0, 120 + 6 * PV_CYCLE) == PVA_SET);
	CHECK(p.event == PVE_UNRESOLVED);

	/* nothing known (first boot, manual PVID off): waits for a rule */
	pv_init(&p, 0, 0);
	CHECK(p.cur == 0);
	CHECK_STR(pvtext(&p), "no vid yet: manual PVID off until the OLT's rule is read");
	CHECK(step(&p, PVS_NONE, 0, -1, 0, 15) == PVA_NONE && p.event == PVE_NONE);
	CHECK(step(&p, PVS_NONE, 0, -1, 0, 45) == PVA_NONE && p.event == PVE_UNRESOLVED);
	CHECK_STR(pvtext(&p), "no vid (no OLT rule for the LAN port; manual PVID off)");
	CHECK(step(&p, PVS_NONE, 0, -1, 0, 120) == PVA_NONE && p.event == PVE_NONE);
	CHECK(step(&p, PVS_ONE, 66, 128, 0, 720) == PVA_SET && p.cur == 66 && p.known == 66);
	CHECK(p.event == PVE_LEARNED && p.ev_from == 0);
	CHECK(step(&p, PVS_MANUAL, 66, 255, 0, 730) == PVA_NONE && p.status == PVST_OK);
	/* the first VID ever: one notice */
	CHECK(p.event == PVE_NONE && p.fault == PVE_NONE && p.changes == 0);
	/* nothing known and nothing found while learning: it stays off */
	pv_init(&p, 0, 0);
	p.phase = PH_LEARN;
	CHECK(step(&p, PVS_NONE, 0, -1, 0, 10) == PVA_NONE && p.cur == 0);
}

static void test_pvid_blocked(void)
{
	struct pvid p;
	char why[64];
	struct pv_scan miss = { PVS_MISSING, 0, -1, 0 }, one = { PVS_ONE, 66, 128, 0 };

	/* a trial-guard window or a MAC trial: no change, and status says so */
	pv_init(&p, 0, 66);
	CHECK(pv_step(&p, &miss, 1, 100) == PVA_NONE && !p.blocked);
	CHECK(pv_step(&p, &miss, PVB_FW, 110) == PVA_NONE && p.blocked && p.cur == 66);
	/* said at once, once, with what it waits for; only the cycle waits */
	CHECK(p.event == PVE_WAITING && p.fault == PVE_WAITING);
	pv_why(&p, why, sizeof(why));
	CHECK_STR(why, "a firmware trial's guard runs");
	CHECK(pv_step(&p, &miss, PVB_MAC, 111) == PVA_NONE && p.event == PVE_NONE);
	pv_why(&p, why, sizeof(why));
	CHECK_STR(why, "a MAC trial runs");
	CHECK(pv_step(&p, &miss, PVB_FW, 112) == PVA_NONE && p.event == PVE_NONE);
	CHECK_STR(pvtext(&p), "vid 66: its rule is missing; a change waits for the trial guard");
	CHECK(pv_step(&p, &miss, 0, 120) == PVA_OFF && !p.blocked);
	/* omci_app restarted in the middle: back to what it started with */
	pv_restarted(&p, 66);
	CHECK(p.phase == PH_RUN && p.cur == 66 && p.missing == 0);
	pv_init(&p, 0, 0);
	CHECK(pv_step(&p, &one, 1, 15) == PVA_NONE && p.blocked && p.cur == 0);
	CHECK(p.event == PVE_WAITING && p.olt == 66 && p.rule == 128);
	CHECK(pv_step(&p, &one, 0, 45) == PVA_SET && p.cur == 66);
}

/* The pairs of a scan of these rules, <cvid> <ponvid> each; whole: the
 * dump's last line is read. */
static int scan_set(struct l2set *s, const int (*v)[2], int n, int whole)
{
	struct l2rule r[L2_MAX];
	char b[64];
	int i;

	l2_scan_start();
	(void)l2_kmsg("=======L2 Rule for UNI===========");
	for (i = 0; i < n; i++) {
		snprintf(b, sizeof(b), "Index: %d", 128 + 2 * i);
		(void)l2_kmsg(b);
		(void)l2_kmsg("      direction: Upstream");
		if (v[i][0] >= 0) {
			snprintf(b, sizeof(b), "         TagVID: %d", v[i][0]);
			(void)l2_kmsg(b);
		}
		if (v[i][1] >= 0) {
			(void)l2_kmsg("Ctag VID action: Assign");
			snprintf(b, sizeof(b), "Ctag VID: %d", v[i][1]);
			(void)l2_kmsg(b);
		}
	}
	if (whole)
		(void)l2_kmsg("=======================================End.");
	(void)l2_scan_end(r);
	return l2_scan_set(s);
}

static const char *settext(const struct l2set *s, const struct l2set *other)
{
	static char t[L2_TEXT];

	l2set_text(s, other, t, sizeof(t));
	return t;
}

static void test_l2_watch(void)
{
	static const int a[][2] = { { 10, 66 } }, b[][2] = { { 10, 67 } };
	static const int two[][2] = { { 20, 77 }, { 10, 66 }, { 10, 66 }, { 20, 77 } };
	static const int owt[][2] = { { 10, 66 }, { 20, 77 } };
	static const int asis[][2] = { { 66, -1 }, { 10, 66 } }, unt[][2] = { { -1, -1 } };
	static int many[40][2];
	struct l2set s, t, none;
	struct l2watch w, x;
	int i;

	/* the pairs: order, number and indices of the rules do not count */
	CHECK(scan_set(&s, two, 4, 1) == 1 && s.n == 2 && !s.over);
	CHECK(scan_set(&t, owt, 2, 1) == 1 && !memcmp(&s, &t, sizeof(s)));
	CHECK_STR(settext(&s, NULL), "C-VID 10 -> PON 66, C-VID 20 -> PON 77");
	CHECK(l2set_vid(&s) == 0);
	CHECK(scan_set(&t, a, 1, 1) == 1 && l2set_vid(&t) == 66);
	CHECK_STR(settext(&s, &t), "C-VID 20 -> PON 77, C-VID 10 -> PON 66"); /* the new first */
	CHECK(scan_set(&t, asis, 2, 1) == 1 && l2set_vid(&t) == 66);
	CHECK(scan_set(&t, unt, 1, 1) == 1 && l2set_vid(&t) == 0);
	CHECK_STR(settext(&t, NULL), "untagged -> PON as is");
	/* a dump cut short, or not seen at all, tells nothing */
	CHECK(scan_set(&t, a, 1, 0) == 0);
	l2_scan_start();
	{
		struct l2rule r[L2_MAX];

		CHECK(l2_scan_end(r) == 0 && l2_scan_set(&t) == 0);
	}
	CHECK(scan_set(&none, NULL, 0, 1) == 1 && none.n == 0 && l2set_vid(&none) == 0);
	CHECK_STR(settext(&none, NULL), "no rule");
	for (i = 0; i < 40; i++)
		many[i][0] = many[i][1] = 4000 + i;
	CHECK(scan_set(&t, (const int (*)[2])many, 40, 1) == 1 && t.n == L2_SET && t.over);
	CHECK(strlen(settext(&t, NULL)) < L2_TEXT);
	CHECK(strstr(settext(&t, NULL), "C-VID 4000 -> PON 4000, ") &&
	      strstr(settext(&t, NULL), ", ..."));

	/* the first rules: none yet, half of them, all: no change */
	memset(&w, 0, sizeof(w));
	CHECK(l2w_step(&w, &none) == L2W_SAME && l2w_step(&w, &none) == L2W_SAME && !w.have);
	CHECK(scan_set(&t, a, 1, 1) == 1);
	CHECK(l2w_step(&w, &t) == L2W_WAIT);
	CHECK(l2w_step(&w, &s) == L2W_WAIT);
	CHECK(l2w_step(&w, &s) == L2W_FIRST);
	CHECK(l2w_step(&w, &s) == L2W_SAME);
	/* provisioned again: none, half, the same: silent */
	CHECK(l2w_step(&w, &none) == L2W_WAIT && l2w_step(&w, &t) == L2W_WAIT);
	CHECK(l2w_step(&w, &s) == L2W_SAME);
	CHECK(l2w_step(&w, &t) == L2W_WAIT); /* not in a row with the last one */
	CHECK(l2w_step(&w, &t) == L2W_CHANGED && w.base.n == 1);
	/* kept for a daemon started again */
	CHECK(l2w_load(&x) == -1 && !x.have);
	CHECK(l2w_save(&w) == 0 && l2w_load(&x) == 0 && x.have);
	CHECK(!memcmp(&x.base, &w.base, sizeof(x.base)));
	CHECK(atomic_write(odi_path(P_L2BASE), "2 0\n10 66\n", 10) == 0 && l2w_load(&x) == -1);
	CHECK(atomic_write(odi_path(P_L2BASE), "33 0\n", 5) == 0 && l2w_load(&x) == -1 && !x.have);
	/* gone, and back with another VID */
	CHECK(l2w_step(&w, &none) == L2W_WAIT);
	CHECK(l2w_step(&w, &none) == L2W_CHANGED);
	CHECK(scan_set(&t, b, 1, 1) == 1);
	CHECK(l2w_step(&w, &t) == L2W_WAIT);
	CHECK(l2w_step(&w, &t) == L2W_CHANGED);
}

/* What pv_line prints for status (c) and, with probe, for odi probe.
 * open_memstream, not fmemopen into a stack buffer: MSan sees the
 * bytes the stream hands back, not the ones libc writes behind it. */
static void pvlines(const struct cfg *c, int probe, char *out, size_t cap)
{
	char *t = NULL;
	size_t len = 0;
	FILE *f = open_memstream(&t, &len);

	out[0] = 0;
	if (!f)
		return;
	pv_line(c, "pvid ", f);
	if (probe)
		pv_line(NULL, "probe ", f);
	if (fclose(f) == 0 && t)
		snprintf(out, cap, "%s", t);
	free(t);
}

void test_pvid(void)
{
	static struct cfg c;
	struct pvid p, q;
	struct omci_msg m;
	const unsigned char *b = (const unsigned char *)m.data;
	char dir[256], cfgdir[300], e[128], out[256];
	uint16_t v;

	test_pvid_classify();
	test_pvid_auto();
	test_pvid_pinned();
	test_pvid_unresolved();
	test_pvid_blocked();
	test_pvid_unread();

	/* omcicli's iotvlancfg message (omcicli 0x403480..0x403540) */
	omci_iotvlan_msg(&m, 66, 5);
	memcpy(&v, b + 230, sizeof(v));
	CHECK(m.mtype == 2 && m.type == 4 && m.len == 260 && m.data[0] == 20);
	CHECK(b[227] == 1 && b[228] == 1 && b[229] == 5 && v == 66);
	omci_iotvlan_msg(&m, 0, 5);
	memcpy(&v, b + 230, sizeof(v));
	CHECK(b[227] == 0 && b[228] == 0xff && b[229] == 0xff && v == 0xffff);

	tmpdir(dir, sizeof(dir), "odi-pvid");
	snprintf(cfgdir, sizeof(cfgdir), "%s/cfg", dir);
	mkdir(cfgdir, 0700);
	setenv("ODI_RUN_DIR", dir, 1);
	setenv("ODI_CONFIG_DIR", cfgdir, 1);
	odi_path_reset();
	test_l2_watch();
	/* odi.pvid: written only when it changes */
	CHECK(pv_load() == 0);
	CHECK(pv_save(66) == 0 && pv_load() == 66);
	CHECK(atomic_write(odi_path(P_PVID), "66\n", 3) == 1);
	CHECK(atomic_write(odi_path(P_PVID), "junk\n", 5) == 0 && pv_load() == 0);
	CHECK(atomic_write(odi_path(P_PVID), "5000\n", 5) == 0 && pv_load() == 0);
	CHECK(pv_save(66) == 0);
	/* what omci_app boots with */
	cfg_init(&c);
	CHECK(pv_boot_vid(&c) == 0); /* auto */
	CHECK(load(&c, "[vlan]\nmode = \"pvid\"\n") == 0);
	CHECK(cfg_validate(&c, e, sizeof(e)) == 0); /* vlan.vid 0: from the OLT */
	CHECK(pv_boot_vid(&c) == 66);
	CHECK(load(&c, "[vlan]\nmode = \"pvid\"\nvid = 70\n") == 0);
	CHECK(pv_boot_vid(&c) == 70); /* pinned */
	CHECK(load(&c, "[vlan]\nmode = \"pvid\"\n[management]\nvlan = 66\n") == 0);
	CHECK(pv_boot_vid(&c) == 0); /* never management's VLAN */
	CHECK(load(&c, "[vlan]\nvid = 66\n") == 0);
	CHECK(cfg_validate(&c, e, sizeof(e)) != 0); /* a VID without pvid */

	/* the state for show status: published when it changes */
	pv_init(&p, 0, 66);
	CHECK(pv_read(&q) == -1);
	CHECK(pv_publish(&p) == 1);
	CHECK(pv_publish(&p) == 0); /* unchanged: not written again */
	CHECK(pv_read(&q) == 0 && q.cur == 66 && q.known == 66 && q.status == PVST_WAIT);
	p.status = PVST_OK;
	p.rule = 255;
	CHECK(pv_publish(&p) == 1 && pv_read(&q) == 0);
	CHECK_STR(pvtext(&q), "vid 66 (from the OLT, rule 255)");
	CHECK(atomic_write(odi_path(P_PVIDST), "9 0 0\n", 6) == 0 && pv_read(&q) == -1);
	CHECK(atomic_write(odi_path(P_PVIDST), "x\n", 2) == 0 && pv_read(&q) == -1);
	CHECK(atomic_write(odi_path(P_PVIDST), "9 0 0 0 0 0 0 0 0 0 0\n", 22) == 0 &&
	      pv_read(&q) == -1);
	unlink(odi_path(P_PVIDST));
	/* the line: the run file, else what the boot started with */
	CHECK(load(&c, "[vlan]\nmode = \"pvid\"\n") == 0);
	pvlines(&c, 1, out, sizeof(out));
	CHECK_STR(out, "pvid vid 66 (from the OLT earlier; not read yet)\n");
	p.cur = 67; /* a change: published again */
	CHECK(pv_publish(&p) == 1);
	pvlines(&c, 1, out, sizeof(out));
	CHECK_STR(out, "pvid vid 67 (from the OLT, rule 255)\n"
		       "probe vid 67 (from the OLT, rule 255)\n");
	cfg_init(&c);
	pvlines(&c, 0, out, sizeof(out)); /* auto: no line */
	CHECK_STR(out, "");

	unsetenv("ODI_CONFIG_DIR");
	unsetenv("ODI_RUN_DIR");
	odi_path_reset();
	rmtree(dir);
}
