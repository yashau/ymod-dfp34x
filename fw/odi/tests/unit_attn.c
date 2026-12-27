/* Tests of the list of what is not simply fine (attn.h) and what is made
 * of it: events, traps, metrics, show status, the login message. Included
 * by unit.c. */
#include "../src/attn.h"
#include "../src/attnd.h"
#include "../src/fw.h"

static void test_at_events(void)
{
	struct ev e[AT_N];
	long long t;

	at_reset();
	CHECK(at_reboot_state() == -1 && at_on(AT_CONFIG) == -1);
	CHECK(at_events(100, 300, e, 0, AT_N) == 0);
	/* not known is not "no" */
	at_set(AT_CONFIG, -1, "-");
	CHECK(at_on(AT_CONFIG) == -1);
	at_set(AT_CONFIG, 1, "changed settings: %s", "vlan.mode");
	t = mono_now();
	CHECK(at_events(t, 300, e, 0, AT_N) == 1);
	CHECK(e[0].trap == TRAP_REBOOT && e[0].arg == AT_CONFIG && e[0].repeat == 0);
	CHECK(at_reboot_state() == 1);
	/* unchanged: silent, but for once a day */
	at_set(AT_CONFIG, 1, "changed settings: vlan.mode");
	CHECK(at_events(t + 300, 300, e, 0, AT_N) == 0);
	CHECK(at_events(t + AT_QUIET - 1, 300, e, 0, AT_N) == 0);
	CHECK(at_events(t + AT_QUIET, 300, e, 0, AT_N) == 1 && e[0].repeat == 1);
	/* another key: said as new */
	at_set(AT_CONFIG, 1, "changed settings: vlan.mode, ssh.port");
	CHECK(at_events(t + AT_QUIET + 1, 300, e, 0, AT_N) == 1 && e[0].repeat == 0);
	/* a required reboot: a fault, every trap_repeat; a new text alone is
	 * no news for most */
	at_set(AT_INIT, 1, "odi init failed at: SSH");
	t = mono_now();
	CHECK(at_events(t, 300, e, 0, AT_N) == 1 && e[0].arg == AT_INIT);
	CHECK(at_reboot_state() == 2 && at_sev(AT_INIT) == LS_ERR);
	at_set(AT_INIT, 1, "odi init failed at: SSH, watchdog");
	CHECK(at_events(t + 299, 300, e, 0, AT_N) == 0);
	CHECK(at_events(t + 300, 300, e, 0, AT_N) == 1 && e[0].repeat == 1);
	CHECK(at_events(t + 400, 0, e, 0, AT_N) == 0); /* snmp.trap_repeat 0 */
	/* over: with how long it was */
	at_set(AT_INIT, 0, "-");
	CHECK(at_events(t + 500, 300, e, 0, AT_N) == 1);
	CHECK(e[0].trap == TRAP_REBOOT_CLEAR && e[0].after == 500);
	CHECK_STR(at_text(AT_INIT), "odi init failed at: SSH, watchdog");
	CHECK(at_events(t + 501, 300, e, 0, AT_N) == 0);
	/* what has an event of its own has none here, but is in the list */
	at_set(AT_PON, 1, "PON down: O1");
	at_set(AT_CLOCK, 1, "no NTP");
	CHECK(at_events(t + 502, 300, e, 0, AT_N) == 1);
	CHECK(e[0].trap == TRAP_PROBLEM && e[0].arg == AT_CLOCK);
	{
		char b[64], s[12];

		at_list(0, b, sizeof(b));
		CHECK_STR(b, "clock: no NTP; gponDown: PON down: O1");
		at_list(0, s, sizeof(s));
		CHECK_STR(s, "clock: n...");
		at_list(1, b, sizeof(b));
		CHECK_STR(b, "config: changed settings: vlan.mode, ssh.port");
	}
	at_reset();
}

/* The numbers are the MIB's, the names both unique. */
static void test_at_names(void)
{
	int i, k;

	for (i = 0; i < AT_N; i++) {
		CHECK(at_num(i) > 0 && (at_num(i) < 16) == at_reboot(i));
		for (k = 0; k < i; k++)
			CHECK(at_num(i) != at_num(k) && strcmp(at_name(i), at_name(k)) &&
			      strcmp(at_label(i), at_label(k)));
	}
}

static void test_fmt_dur(void)
{
	char b[24];

	fmt_dur(-1, b, sizeof(b));
	CHECK_STR(b, "0s");
	fmt_dur(59, b, sizeof(b));
	CHECK_STR(b, "59s");
	fmt_dur(3599, b, sizeof(b));
	CHECK_STR(b, "59m");
	fmt_dur(3 * 3600 + 300, b, sizeof(b));
	CHECK_STR(b, "3h 5m");
	fmt_dur(3 * 86400 + 4 * 3600, b, sizeof(b));
	CHECK_STR(b, "3d 4h");
}

static char motd_b[8192];

static const char *motd(int cols, const char *term, long long now)
{
	FILE *f = fmemopen(motd_b, sizeof(motd_b), "w");

	if (!f)
		return "";
	at_motd(NULL, f, cols, term, now);
	fclose(f);
	return motd_b;
}

/* The longest line of s. */
static size_t widest(const char *s)
{
	size_t w = 0, n;

	for (; *s; s += n + (s[n] == '\n')) {
		n = strcspn(s, "\n");
		if (n > w)
			w = n;
	}
	return w;
}

static void test_motd(void)
{
	/* briefed byte for byte (docs/design/ssh.md) */
	static const char logo[] = "                  __  ___          __\n"
				   "    ----   __  __/  |/  /___  ____/ /    yMod  dev\n";
	const char *t = getenv("TMPDIR");
	char dir[100], pid[16], tmp[160];
	struct at_head h = { 5, 0, 0, 1000, 1, -2160, 1, 264, "66 (from the OLT)" };
	struct at_head g;
	const char *m, *a, *b;
	int i;

	snprintf(dir, sizeof(dir), "%s/odi-attn.XXXXXX", t ? t : ".");
	CHECK(mkdtemp(dir) != NULL);
	setenv("ODI_RUN_DIR", dir, 1);
	odi_path_reset();
	/* no daemon: said, and no value shown */
	m = motd(0, NULL, 2000);
	CHECK(strstr(m, "state unknown") && !strstr(m, "rx/tx") && !strstr(m, "vlan "));
	CHECK(strstr(m, "model " ODI_MODEL_NAME "\n") && strstr(m, "/____/\n\nFAULT "));
	CHECK(
	    strstr(m, "FAULT           odi daemon is not running: no monitoring, log or traps\n"));
	snprintf(pid, sizeof(pid), "%d\n", (int)getpid());
	CHECK(atomic_write(odi_path(P_DAEMONPID), pid, strlen(pid)) == 0);
	/* all fine: the logo and who it is, nothing more */
	at_reset();
	at_publish(&h, 1000 + 3 * 86400 + 4 * 3600);
	m = motd(80, NULL, 1000 + 3 * 86400 + 4 * 3600);
	CHECK(!strncmp(m, logo, sizeof(logo) - 1));
	CHECK(strstr(m, "__  /     model " ODI_MODEL_NAME "\n") != NULL);
	CHECK(strstr(m, "/_/ /      pon   O5 for 3d 4h\n") != NULL);
	CHECK(strstr(m, "__,_/       rx/tx -21.6 / 2.6 dBm\n") != NULL);
	CHECK(strstr(m, "\n        /____/                           vlan  66 (from the OLT)\n\n") !=
	      NULL);
	CHECK(strstr(m, "\n\n") + 2 == m + strlen(m) && !strchr(m, '\033') && widest(m) <= 80);
	/* the most urgent first, wrapped under its text; control bytes and
	 * bytes above ASCII never reach the terminal */
	at_set(AT_CONFIG, 1, "changed settings: vlan.mode");
	at_set(AT_OLDVLAN, 1,
	       "the OLT moved the LAN port from VLAN 66 to 70; the LAN port stays a member of VLAN "
	       "66 until a reboot");
	at_set(AT_CLOCK, 1, "last: \033[2J\a\xc2\x9b");
	at_set(AT_SAFE, 1, "3 boots in a row were not healthy");
	at_set(AT_INIT, 1, "odi init failed at: SSH");
	at_set(AT_TRIAL, 1, "bank 1 runs on trial");
	h.pon = 1;
	h.prev = 5;
	h.rx_ok = 2;
	h.tx_ok = 2;
	at_publish(&h, 1060);
	m = motd(80, NULL, 1060);
	CHECK(strstr(m, "pon   O1 for 1m, was O5\n") && strstr(m, "rx/tx no light\n"));
	CHECK(strstr(m, "\n\nSAFE MODE       3 boots in a row were not healthy\nFAULT ") != NULL);
	CHECK(strstr(m, "last: ?[2J??? (for ") && !strchr(m, '\033') && !strchr(m, '\a'));
	CHECK((a = strstr(m, "\nREBOOT REQUIRED odi")) && (b = strstr(a, "\nTRIAL           bank")) &&
	      (a = strstr(b, "\nREBOOT ADVISED  the OLT")) &&
	      strstr(a, "\nREBOOT PENDING  changed settings: vlan.mode\n"));
	CHECK(strstr(m, "the LAN port\n                stays a member of VLAN 66") != NULL);
	CHECK(widest(m) <= 80);
	/* a narrow terminal: no logo, every line there */
	m = motd(60, NULL, 1060);
	CHECK(!strstr(m, "/____/") &&
	      !strncmp(m, "yMod  dev\nmodel " ODI_MODEL_NAME "\n", 17 + sizeof(ODI_MODEL_NAME) - 1) &&
	      strstr(m, "pon   O1") && strstr(m, "\nvlan  66 ") && strstr(m, "SAFE MODE ") &&
	      widest(m) <= 60);
	/* colours: the fade of a 256-colour terminal, plain cyan, none */
	m = motd(80, "xterm-256color", 1060);
	CHECK(!strncmp(m, "\033[38;5;51m", 10) && strstr(m, "\n\033[38;5;45m") &&
	      strstr(m, "\n\033[38;5;39m") && strstr(m, "\n\033[38;5;33m") &&
	      strstr(m, "\n\033[38;5;27m    ") && strstr(m, "\n\033[38;5;27m        /____/"));
	CHECK(strstr(m, "\033[31mSAFE MODE\033[0m       3") &&
	      strstr(m, "\033[33mREBOOT PENDING\033[0m  changed"));
	m = motd(80, "vt100", 1060);
	CHECK(!strncmp(m, "\033[36m", 5) && !strstr(m, "38;5"));
	CHECK(!strchr(motd(80, "dumb", 1060), '\033') && !strchr(motd(80, "", 1060), '\033'));
	/* the daemon hangs: old values are not shown as if they were new */
	m = motd(80, NULL, 1060 + AT_STALE + 1);
	CHECK(strstr(m, "state unknown") && strstr(m, "FAULT           odi daemon does not update") &&
	      !strstr(m, "pon ") && !strstr(m, "PENDING"));
	/* RX and TX each on its own; -0.04 dBm is 0.0 */
	{
		static const struct {
			int rx_ok, rx, tx_ok, tx;
			const char *want;
		} p[] = {
			{ 1, -2160, 1, -4, "\nrx/tx -21.6 / 0.0 dBm\n" },
			{ 1, -2160, 1, -14, "\nrx/tx -21.6 / -0.1 dBm\n" },
			{ 2, -4000, 1, 264, "\nrx/tx no light / 2.6 dBm\n" },
			{ 0, 0, 1, 264, "\nrx/tx not read / 2.6 dBm\n" },
			{ 1, -2160, 0, 0, "\nrx/tx -21.6 dBm / not read\n" },
			{ 1, -2160, 2, -4000, "\nrx/tx -21.6 dBm / no light\n" },
			{ 2, -4000, 0, 0, "\nrx/tx no light / not read\n" },
			{ 0, 0, 0, 0, "\nrx/tx not read\n" },
			{ 2, -4000, 2, -4000, "\nrx/tx no light\n" },
		};
		size_t k;
		FILE *f;

		for (k = 0; k < sizeof(p) / sizeof(p[0]); k++) {
			h.rx_ok = p[k].rx_ok;
			h.rx_cdbm = p[k].rx;
			h.tx_ok = p[k].tx_ok;
			h.tx_cdbm = p[k].tx;
			at_publish(&h, 1150);
			CHECK(strstr(motd(60, NULL, 1150), p[k].want) != NULL);
		}
		/* the file of an odi without TX in it */
		CHECK((f = fopen(odi_path(P_ATTN), "w")) != NULL);
		if (f) {
			fputs("pon 5 0 1 405\nrx 1 -2000\nvlan auto\nt 1150\n", f);
			fclose(f);
		}
		m = motd(60, NULL, 1150);
		CHECK(strstr(m, "\nrx/tx -20.0 dBm / not read\nvlan  auto\n") != NULL);
	}
	/* a write that fails (a full disk) is made at the next pass, not
	 * AT_PUBLISH later; one that keeps failing leaves the file as it was */
	at_reset();
	at_publish(&h, 1200);
	snprintf(tmp, sizeof(tmp), "%s.tmp", odi_path(P_ATTN));
	at_set(AT_CLOCK, 1, "no sync");
	for (i = 1; i <= 2; i++) {
		CHECK(symlink("/dev/full", tmp) == 0);
		at_publish(&h, 1200 + i);
		CHECK(access(tmp, F_OK) != 0); /* one attempt a pass */
		CHECK(!strstr(motd(80, NULL, 1200 + i), "no sync"));
		at_set(AT_CLOCK, 1, "no sync"); /* motd read the file's */
	}
	at_publish(&h, 1203);
	CHECK(strstr(motd(80, NULL, 1203), "no sync") != NULL);
	at_publish(&h, 1203 + AT_PUBLISH - 1); /* the same: not written */
	CHECK(at_load(&g, 1203 + AT_STALE) == 0 && at_load(&g, 1204 + AT_STALE) == 2);
	at_reset();
	unlink(odi_path(P_ATTN));
	unlink(odi_path(P_DAEMONPID));
	unsetenv("ODI_RUN_DIR");
	odi_path_reset();
	rmdir(dir);
}

static void test_attn_mib(void)
{
	static uint8_t out[SNMP_MSG_MAX];
	static char mt[METRICS_OUT_MAX];
	struct metrics_in in;
	struct mib_ctx c;
	struct ev ev = { TRAP_REBOOT, AT_VLAN, 1, 0 };
	int i;

	ctx_init(&c);
	for (i = 0; i < AT_N; i++)
		at_set(i, 0, "-");
	at_set(AT_VLAN, 1, "VID 70 was set");
	CHECK(snmp_parse(out, snmp_trap(out, sizeof(out), &c, &ev, 1), &sm) == 0 && sm.nvb == 6);
	CHECK(oid_is(&sm.vb[2].oid, "1.3.6.1.4.1.1187710599.1.4.9.0") && sm.vb[2].v.i == 4);
	CHECK(oid_is(&sm.vb[3].oid, "1.3.6.1.4.1.1187710599.1.3.14.0") && sm.vb[3].v.i == 2);
	CHECK(oid_is(&sm.vb[4].oid, "1.3.6.1.4.1.1187710599.1.4.10.0") && sm.vb[4].v.len == 14 &&
	      !memcmp(sm.vb[4].v.s, "VID 70 was set", 14));
	CHECK(sm.vb[5].v.u == 1);
	ev.trap = TRAP_PROBLEM_CLEAR;
	ev.arg = AT_CLOCK;
	ev.repeat = 0;
	ev.after = 77;
	CHECK(snmp_parse(out, snmp_trap(out, sizeof(out), &c, &ev, 1), &sm) == 0 && sm.nvb == 5);
	CHECK(oid_is(&sm.vb[3].oid, "1.3.6.1.4.1.1187710599.1.4.11.0") && sm.vb[3].v.u == 77);
	/* the longest text still makes a trap */
	at_set(AT_VLAN, 1, "%0300d", 7);
	ev.trap = TRAP_REBOOT;
	ev.arg = AT_VLAN;
	CHECK(snmp_parse(out, snmp_trap(out, sizeof(out), &c, &ev, 1), &sm) == 0 &&
	      sm.vb[4].v.len == 255);

	memset(&in, 0, sizeof(in));
	in.st = c.st;
	in.odi_version = in.stock_base = "x";
	CHECK(metrics_render(mt, sizeof(mt) - HTTP_HEAD_MAX, &in) > 0);
	CHECK(has_line(mt, "ymod_reboot{reason=\"vlan\",need=\"required\"} 1"));
	CHECK(has_line(mt, "ymod_reboot{reason=\"config\",need=\"pending\"} 0"));
	CHECK(has_line(mt, "ymod_problem{reason=\"clock\"} 0"));
	CHECK(has_line(mt, "ymod_reasserts_total{what=\"br0_port\"} 0"));
	at_reset(); /* nothing known: nothing claimed */
	CHECK(metrics_render(mt, sizeof(mt) - HTTP_HEAD_MAX, &in) > 0);
	CHECK(!strstr(mt, "ymod_reboot{") && !strstr(mt, "ymod_problem{"));
}

static void test_attnd(void)
{
	static struct logd l;
	static struct sntpc n;
	struct tstate t;

	memset(&t, 0, sizeof(t));
	at_reset();
	/* NTP off: no fault */
	attnd_clock(&n, &t, 100, 10000);
	CHECK(at_on(AT_CLOCK) == 0);
	/* never synced: 300 s from the start on, with the last error */
	n.nsrv = 1;
	n.interval_ms = 1800000;
	t.st = TS_UNSYNCED;
	snprintf(t.err, sizeof(t.err), "no answer");
	attnd_clock(&n, &t, 100, 399);
	CHECK(at_on(AT_CLOCK) == 0);
	attnd_clock(&n, &t, 100, 400);
	CHECK(at_on(AT_CLOCK) == 1 && strstr(at_text(AT_CLOCK), "since boot (last: no answer)"));
	/* synced, then nobody for two intervals and 15 minutes */
	t.st = TS_SYNCED;
	t.sync_mono = 500;
	attnd_clock(&n, &t, 100, 500 + 4500);
	CHECK(at_on(AT_CLOCK) == 0);
	attnd_clock(&n, &t, 100, 501 + 4500);
	CHECK(at_on(AT_CLOCK) == 1 && strstr(at_text(AT_CLOCK), "more than two ntp.interval"));

	/* a target that cannot be sent to: after a minute, and until it can */
	l.nt = 2;
	snprintf(l.t[1].spec, sizeof(l.t[1].spec), "log.example");
	snprintf(l.t[1].err, sizeof(l.t[1].err), "no answer");
	l.t[1].bad_since = 5000;
	attnd_log(&l, 64999);
	CHECK(at_on(AT_LOGTARGET) == 0);
	attnd_log(&l, 65000);
	CHECK(at_on(AT_LOGTARGET) == 1);
	CHECK(!strncmp(at_text(AT_LOGTARGET), "no log line can be sent to log.example (no answer): ",
		       strlen("no log line can be sent to log.example (no answer): ")));
	l.t[1].bad_since = 0;
	attnd_log(&l, 66000);
	CHECK(at_on(AT_LOGTARGET) == 0);
	at_reset();
}

static void test_attn(void)
{
	test_attnd();
	test_at_events();
	test_at_names();
	test_fmt_dur();
	test_motd();
	test_attn_mib();
}
