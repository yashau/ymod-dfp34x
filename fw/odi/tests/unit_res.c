/* Resource use (res.c): the /proc parsers on this kernel's formats and on
 * cut and odd ones, the counters' wrap, one read a second, and both
 * outputs giving the same values. #included by unit.c. */

#define PIDSTAT(ut, st, start, rss) \
	"77 (odi) S 1 77 77 0 -1 256 9 0 0 0 " ut " " st " 0 0 20 0 1 0 " start " 100 " rss " 9\n"

static void test_res_parse(void)
{
	static const char mem[] = "MemTotal:          23296 kB\nMemFree:              0 kB\n"
				  "Buffers:            2516 kB\nCached:             6524 kB\n"
				  "SwapCached:            1 kB\nSReclaimable:        700 kB\n"
				  "SUnreclaim:         3432 kB\n";
	static const char stat[] = "cpu  4294967296 1 2 3 4 5 6 7 8\ncpu0 9 9 9 9 9 9 9 9 9\n";
	static const char *const bad[] = { "",
					   "77",
					   "77 (odi",
					   "77 )odi( S 1",
					   "77 (odi) ",
					   "77 (odi) S",
					   PIDSTAT("x", "2", "3", "4"),
					   PIDSTAT("-1", "2", "3", "4"),
					   PIDSTAT("1", "2", "3", "-4"),
					   PIDSTAT("99999999999999999999", "2", "3", "4") };
	char b[256];
	long long m[RM_N], c[RC_N], l[3];
	struct res_pid p;
	size_t k;

	res_meminfo(mem, m);
	CHECK(m[RM_TOTAL] == 23296 && m[RM_FREE] == 0 && m[RM_BUFFERS] == 2516);
	CHECK(m[RM_CACHED] == 6524 && m[RM_SRECLAIM] == 700 && m[RM_SUNRECLAIM] == 3432);
	/* cut anywhere, the last value is whole or not there */
	for (k = 0; k < sizeof(mem) - 1; k++) {
		snprintf(b, sizeof(b), "%.*s", (int)k, mem);
		res_meminfo(b, m);
		CHECK(m[RM_SUNRECLAIM] == -1 && (m[RM_TOTAL] == -1 || m[RM_TOTAL] == 23296) &&
		      (m[RM_CACHED] == -1 || m[RM_CACHED] == 6524));
	}
	res_meminfo("MemFree: 12 MB\nBuffers: x kB\nCached: -3 kB\nMemTotal:99999999999999999 kB\n",
		    m);
	for (k = 0; k < RM_N; k++)
		CHECK(m[k] == -1);

	res_stat(stat, c); /* 64 bits in the kernel */
	CHECK(c[RC_USER] == 4294967296LL && c[RC_NICE] == 1 && c[RC_SYSTEM] == 2 &&
	      c[RC_IDLE] == 3 && c[RC_IOWAIT] == 4 && c[RC_IRQ] == 5 && c[RC_SOFTIRQ] == 6);
	res_stat("cpu  10 20 30", c); /* cut: 30 may be more */
	CHECK(c[RC_USER] == 10 && c[RC_NICE] == 20 && c[RC_SYSTEM] == -1 && c[RC_SOFTIRQ] == -1);
	res_stat("cpu0 1 2 3 4 5 6 7 8 9\n", c);
	CHECK(c[RC_USER] == -1);
	res_stat("", c);
	CHECK(c[RC_USER] == -1);

	res_loadavg("0.07 0.12 11.05 1/41 612\n", l);
	CHECK(l[0] == 7 && l[1] == 12 && l[2] == 1105);
	res_loadavg("0.07 0.1", l);
	CHECK(l[0] == 7 && l[1] == -1 && l[2] == -1);
	res_loadavg("0.7 0.12 11.05 1/41 612\n", l);
	CHECK(l[0] == -1 && l[1] == -1 && l[2] == -1);
	CHECK(res_uptime("4294967.29 1.00\n") == 429496729LL);
	CHECK(res_uptime("996.4") == -1 && res_uptime("") == -1 && res_uptime(".50 ") == -1);

	CHECK(!res_pidstat(PIDSTAT("1", "2", "3", "4"), "odi", &p));
	CHECK(p.utime == 1 && p.stime == 2 && p.start == 3 && p.rss == 4);
	CHECK(res_pidstat(PIDSTAT("1", "2", "3", "4"), "omci_app", &p) == -1); /* pid reused */
	CHECK(res_pidstat(PIDSTAT("1", "2", "3", "4"), "ntp", &p) == -1);
	CHECK(!res_pidstat("5 (a) b) S -1 0 0 0 -1 0 0 0 0 0 1 2 0 0 -5 -5 1 0 3 4 5 6\n", "a) b",
			   &p));
	for (k = 0; k < sizeof(bad) / sizeof(bad[0]); k++)
		CHECK(res_pidstat(bad[k], "odi", &p) == -1);
	/* cut inside or right behind rss */
	CHECK(res_pidstat("7 (odi) S 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15 16 17 18 19 20 21", "odi",
			  &p) == -1);
}

static void test_res_cputime(void)
{
	struct res_cpu c;
	struct res_pid p = { 0xfffffff0LL, 10, 500, 0 };

	memset(&c, 0, sizeof(c));
	CHECK(res_cputime(&c, 9, &p) == 0xfffffffaLL);
	p.utime = 5; /* wrapped at 32 bits */
	CHECK(res_cputime(&c, 9, &p) == 0x10000000fLL);
	p.stime = 8; /* a step back is no wrap */
	CHECK(res_cputime(&c, 9, &p) == 0x10000000fLL);
	p.stime = 12;
	CHECK(res_cputime(&c, 9, &p) == 0x100000011LL);
	p.start = 900; /* the pid is another process */
	CHECK(res_cputime(&c, 9, &p) == 17);
	p.utime = 0;
	CHECK(res_cputime(&c, 10, &p) == 12); /* a restart starts at its own */
}

static int res_reads, res_broken;

static long res_read(void *ctx, const char *path, char *buf, unsigned long cap)
{
	res_reads++;
	return res_broken ? -ENOENT : fake_hw()->read_file(ctx, path, buf, cap);
}

static int res_nodir(void *ctx, const char *path)
{
	(void)ctx;
	(void)path;
	return -ENOENT;
}

static int res_ramfs(void *ctx, const char *path, long long *size, long long *avail)
{
	(void)ctx;
	(void)path;
	*size = *avail = 0;
	return 0;
}

static struct hw res_hw;
static long long res_now;

static const struct res *res_src(void)
{
	return res_get(&res_hw, 1234, res_now);
}

/* Every ymodResources object by GetNext, k from 1: its value, or -1 when
 * the walk passes it by. */
static long long res_obj(const struct mib_ctx *c, unsigned k, uint8_t *type)
{
	static uint8_t in[300], out[SNMP_MSG_MAX];
	char oid[64];
	size_t l;

	snprintf(oid, sizeof(oid), "1.3.6.1.4.1.1187710599.1.5.%u", k);
	l = req(in, sizeof(in), "public", SNMP_PDU_GETNEXT, 0, 0, oid, OIDS_END);
	l = snmp_answer(in, l, out, sizeof(out), c);
	CHECK(l > 0 && snmp_parse(out, l, &sm) == 0 && sm.nvb == 1);
	*type = sm.vb[0].v.type;
	if (sm.vb[0].oid.n != 11 || sm.vb[0].oid.a[9] != k)
		return -1;
	return (long long)sm.vb[0].v.u;
}

static void test_res_out(void)
{
	static const long long want[] = { 23296, 7052, 2516, 6524,  700, 3432, 7,    12,    105,
					  1500,  0,    2500, 90000, 12,  34,   5600, 99646, 240,
					  116,   38,   0,    400,   12,  0,    3345, 0,     7 };
	static const char *const lines[] = {
		"ymod_memory_total_bytes 23855104",
		"ymod_memory_free_bytes 7221248",
		"ymod_memory_buffers_bytes 2576384",
		"ymod_memory_cached_bytes 6680576",
		"ymod_memory_slab_reclaimable_bytes 716800",
		"ymod_memory_slab_unreclaimable_bytes 3514368",
		"ymod_load1 0.07",
		"ymod_load5 0.12",
		"ymod_load15 1.05",
		"# TYPE ymod_cpu_seconds_total counter",
		"ymod_cpu_seconds_total{mode=\"user\"} 15.00",
		"ymod_cpu_seconds_total{mode=\"nice\"} 0.00",
		"ymod_cpu_seconds_total{mode=\"system\"} 25.00",
		"ymod_cpu_seconds_total{mode=\"idle\"} 900.00",
		"ymod_cpu_seconds_total{mode=\"iowait\"} 0.12",
		"ymod_cpu_seconds_total{mode=\"irq\"} 0.34",
		"ymod_cpu_seconds_total{mode=\"softirq\"} 56.00",
		"ymod_uptime_seconds 996.46",
		"ymod_filesystem_size_bytes{mount=\"/var/config\"} 245760",
		"ymod_filesystem_free_bytes{mount=\"/var/config\"} 118784",
		"ymod_processes 38",
		"ymod_process_cpu_seconds_total{process=\"odi\"} 4.00",
		"ymod_process_cpu_seconds_total{process=\"omci_app\"} 33.45",
		"ymod_process_cpu_seconds_total{process=\"dropbear\"} 0.07",
		"ymod_process_open_fds{process=\"odi\"} 12",
	};
	static const unsigned rss_pages[RP_N] = { 121, 400, 90 }, rss_obj[RP_N] = { 21, 24, 26 };
	static const char *const names[RP_N] = { "odi", "omci_app", "dropbear" };
	static char txt[METRICS_OUT_MAX];
	static uint8_t in[300], out[SNMP_MSG_MAX];
	struct metrics_in m;
	struct mib_ctx c;
	long long page = sysconf(_SC_PAGESIZE);
	uint8_t type;
	char b[96];
	unsigned k;
	size_t l;

	res_hw = *fake_hw();
	res_hw.read_file = res_read;
	res_reset();
	res_reads = res_broken = 0;
	res_now = 5000;
	ctx_init(&c);
	c.res = res_src;
	memset(&m, 0, sizeof(m));
	m.st = &tst;
	m.res = res_src;
	/* what does not ask for them reads nothing */
	l = req(in, sizeof(in), "public", SNMP_PDU_GETBULK, 0, 20, "1.3.6.1.2.1", OIDS_END);
	CHECK(snmp_answer(in, l, out, sizeof(out), &c) > 0 && res_reads == 0);
	for (k = 1; k <= sizeof(want) / sizeof(want[0]); k++) {
		long long v = res_obj(&c, k, &type);

		if (k != 21 && k != 24 && k != 26)
			CHECK(v == want[k - 1]);
		CHECK(type == (k == 17 ? SNMP_TIMETICKS
			       : (k >= 10 && k <= 16) || k == 22 || k == 25 || k == 27
				   ? SNMP_COUNTER64
				   : SNMP_GAUGE32));
	}
	CHECK(metrics_render(txt, sizeof(txt), &m) > 0 && well_formed(txt));
	for (k = 0; k < sizeof(lines) / sizeof(lines[0]); k++)
		if (!has_line(txt, lines[k])) {
			fprintf(stderr, "missing: %s\n", lines[k]);
			CHECK(0);
		}
	for (k = 0; k < RP_N; k++) {
		CHECK(res_obj(&c, rss_obj[k], &type) == rss_pages[k] * page / 1024);
		snprintf(b, sizeof(b), "ymod_process_resident_memory_bytes{process=\"%s\"} %lld",
			 names[k], rss_pages[k] * page);
		CHECK(has_line(txt, b));
	}
	/* all of that from one read: meminfo, stat, loadavg, uptime, three
	 * processes and dropbear's pid file; again only a second later */
	CHECK(res_reads == 8);
	res_now = 5999;
	(void)res_src();
	CHECK(res_reads == 8);
	res_now = 6000;
	(void)res_src();
	CHECK(res_reads == 16);

	/* omci_app not running: its own are gone, no others */
	res_now = 8000;
	CHECK(res_get(&res_hw, 0, res_now)->proc[RP_OMCI].rss == -1);
	CHECK(res_obj(&c, 24, &type) == -1 && res_obj(&c, 25, &type) == -1);
	CHECK(res_obj(&c, 27, &type) == 7);

	/* nothing can be read: no instance and no line, never 0 */
	res_now = 10000;
	res_broken = 1;
	res_hw.count_dir = res_nodir;
	res_hw.fs_space = res_ramfs;
	for (k = 1; k <= sizeof(want) / sizeof(want[0]); k++)
		CHECK(res_obj(&c, k, &type) == -1 && type == SNMP_ENDOFMIBVIEW);
	l = req(in, sizeof(in), "public", SNMP_PDU_GET, 0, 0, "1.3.6.1.4.1.1187710599.1.5.2.0",
		OIDS_END);
	l = snmp_answer(in, l, out, sizeof(out), &c);
	CHECK(l > 0 && snmp_parse(out, l, &sm) == 0 && sm.vb[0].v.type == SNMP_NOSUCHINSTANCE);
	CHECK(metrics_render(txt, sizeof(txt), &m) > 0);
	CHECK(!strstr(txt, "ymod_memory_") && !strstr(txt, "ymod_load") &&
	      !strstr(txt, "ymod_cpu_") && !strstr(txt, "ymod_uptime") &&
	      !strstr(txt, "ymod_filesystem_") && !strstr(txt, "ymod_process"));
	res_reset();
}

/* The real calls, on this host: one more descriptor is one more entry. */
static void test_res_linux(void)
{
	const struct hw *h = hw_linux();
	long long size = 0, avail = -1;
	int n[2], fd;

	n[0] = h->count_dir(NULL, "/proc/self/fd");
	fd = open("/dev/null", O_RDONLY);
	n[1] = h->count_dir(NULL, "/proc/self/fd");
	CHECK(fd >= 0);
	if (fd >= 0)
		close(fd);
	CHECK(n[0] >= 1 && n[1] == n[0] + 1);
	CHECK(h->count_dir(NULL, "/proc") > 0 && h->count_dir(NULL, "/nonexistent") == -ENOENT);
	CHECK(!h->fs_space(NULL, ".", &size, &avail) && size > 0 && avail >= 0 && avail <= size);
	CHECK(h->fs_space(NULL, "/nonexistent", &size, &avail) == -ENOENT);
}
