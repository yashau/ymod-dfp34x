/* The host SerDes search (sds.c) over a fake clock and host, and its two
 * files. #included by unit.c. */

/* A host: the modes it links in, those that only lock the SerDes (it
 * waits, for auto-negotiation or anything else), and whether it sends.
 * It takes HOST_S after a mode's write to link or lock. */
#define HOST_S 3
#define M(m) (1u << (m))

static struct {
	struct sds s;
	unsigned links, locks;
	int quiet, forced, now, set_at;
	uint64_t frames;
	char log[1200]; /* "6@0 7@6 up@10 " */
} sim;

static void sim_note(const char *what, int m)
{
	size_t o = strlen(sim.log);

	if (what)
		snprintf(sim.log + o, sizeof(sim.log) - o, "%s@%d ", what, sim.now);
	else
		snprintf(sim.log + o, sizeof(sim.log) - o, "%d@%d ", m, sim.now);
}

static void sim_host(unsigned links, unsigned locks)
{
	sim.links = links;
	sim.locks = locks;
}

static void sim_boot(int try_s, int kept, unsigned links, unsigned locks)
{
	memset(&sim, 0, sizeof(sim));
	sim.frames = 40; /* what came before the search */
	sim_host(links, locks);
	sds_start(&sim.s, try_s, kept);
	sds_written(&sim.s, sim.frames);
	sim_note(NULL, sim.s.mode);
}

/* The daemon's passes until the clock is at `to`. */
static void sim_to(int to)
{
	struct sds_in in;
	unsigned act;

	while (sim.now < to) {
		int there, link;

		sim.now += 2;
		there = sim.now - sim.set_at >= HOST_S;
		link = there && sim.links & M(sim.s.mode);
		if (link && !sim.quiet)
			sim.frames += 3;
		memset(&in, 0, sizeof(in));
		in.now = sim.now;
		in.forced = sim.forced;
		in.port = sds_forced(sim.s.mode) || sim.forced || link;
		in.serdes = link || (there && sim.locks & M(sim.s.mode));
		in.frames_ok = 1;
		in.frames = sim.frames;
		act = sds_step(&sim.s, &in);
		if (act & SA_LOST)
			sim_note("lost", 0);
		if (act & SA_UP)
			sim_note("up", 0);
		if (act & SA_HOLD)
			sim_note("hold", 0);
		if (act & SA_KEEP)
			sim_note("keep", 0);
		if (act & SA_FLAP)
			sim_note("flap", 0);
		if (act & SA_SET) {
			sim_note(NULL, sim.s.mode);
			sim.set_at = sim.now;
			sds_written(&sim.s, sim.frames);
		}
	}
}

/* What happened since the last look. */
#define SIM_IS(want)                      \
	do {                              \
		CHECK_STR(sim.log, want); \
		sim.log[0] = 0;           \
	} while (0)

static void test_sds_search(void)
{
	/* the owner's host: 1G, no auto-negotiation, links in 7 alone */
	sim_boot(5, 0, M(7), 0);
	sim_to(400);
	SIM_IS("6@0 1@6 3@28 4@50 7@72 up@76 keep@256 ");
	CHECK(sim.s.kept == 7);
	/* the next boot */
	sim_boot(5, 7, M(7), 0);
	sim_to(400);
	SIM_IS("6@0 7@6 up@10 ");
	/* without the try */
	sim_boot(0, 7, M(7), 0);
	sim_to(100);
	SIM_IS("7@0 up@4 ");
	sim_boot(0, 0, M(3), 0);
	sim_to(100);
	SIM_IS("1@0 3@22 up@26 ");
	/* no host at all: round and round, each mode once a round */
	sim_boot(5, 0, 0, 0);
	sim_to(230);
	SIM_IS("6@0 1@6 3@28 4@50 7@72 6@94 1@116 3@138 4@160 7@182 6@204 1@226 ");
	/* the kept mode is tried once, then the whole list */
	sim_boot(5, 3, 0, 0);
	sim_to(140);
	SIM_IS("6@0 3@6 6@28 1@50 3@72 4@94 7@116 6@138 ");
	/* a kept 2.5G mode comes first, and is not tried twice in a row */
	sim_boot(5, 6, 0, 0);
	sim_to(50);
	SIM_IS("6@0 1@22 3@44 ");
	sim_boot(5, 4, 0, 0);
	sim_to(50);
	SIM_IS("4@0 6@22 1@44 ");
	/* the daemon starts late: the step counts from odi init's write */
	sim_boot(5, 7, M(7), 0);
	sim.s.at = -8;
	sim_to(10);
	SIM_IS("6@0 7@2 up@6 ");
}

static void test_sds_hosts(void)
{
	struct sds_in in;

	/* 7 kept, and now a host that waits for auto-negotiation: it locks
	 * the SerDes in 7 without a frame, and links in 1 */
	sim_boot(5, 7, M(1), M(7));
	sim_to(400);
	SIM_IS("6@0 7@6 6@28 1@50 up@54 keep@234 ");
	/* a 1G host swapped for a 2.5G one, and back */
	sim_boot(5, 7, M(7), 0);
	sim_to(300);
	SIM_IS("6@0 7@6 up@10 ");
	sim_host(M(6) | M(4), 0);
	sim_to(600);
	SIM_IS("lost@304 7@304 6@326 up@330 keep@510 ");
	sim_host(M(1), M(7));
	sim_to(900);
	SIM_IS("lost@604 6@604 1@626 up@630 keep@810 ");
	/* the same at a boot */
	sim_boot(5, 6, M(7), 0);
	sim_to(100);
	SIM_IS("6@0 1@22 3@44 4@66 7@88 up@92 ");
	sim_boot(5, 7, M(6), 0);
	sim_to(100);
	SIM_IS("6@0 up@4 ");

	/* a quiet host in 7: a round, then 7 is held; its first frame is the
	 * link, and only that is kept */
	sim_boot(5, 0, M(7), 0);
	sim.quiet = 1;
	sim_to(300);
	SIM_IS("6@0 1@6 3@28 4@50 7@72 hold@94 ");
	CHECK(sim.s.state == SS_HELD && sim.s.mode == 7);
	sim.quiet = 0;
	sim_to(500);
	SIM_IS("up@302 keep@482 ");
	/* silent for ever: one round in SDS_HOLD_S */
	sim_boot(5, 0, M(6), 0);
	sim.quiet = 1;
	sim_to(600);
	SIM_IS("6@0 1@6 3@28 4@50 7@72 hold@94 6@94 1@394 3@416 4@438 7@460 hold@482 6@482 ");
	/* the kept mode is the first choice */
	sim_boot(5, 4, M(4) | M(6), 0);
	sim.quiet = 1;
	sim_to(140);
	SIM_IS("4@0 6@22 1@44 3@66 4@88 7@110 hold@132 4@132 ");
	/* gone while held: the search again */
	sim_host(0, 0);
	sim_to(150);
	SIM_IS("6@144 ");

	/* a link lost at runtime: its own mode for a step, then the list */
	sim_boot(5, 1, M(1), 0);
	sim_to(100);
	SIM_IS("6@0 1@6 up@10 ");
	sim_host(0, 0);
	sim_to(160);
	SIM_IS("lost@102 1@102 6@124 1@146 ");
	/* one that comes and goes does not hold the search up */
	sim_boot(0, 1, M(1), 0);
	sim_to(4);
	sim_host(0, 0);
	sim_to(30);
	SIM_IS("1@0 up@4 lost@6 6@6 1@28 ");

	/* a forced mode takes a single bad or a failed read, but then the
	 * mode is not kept yet */
	sim_boot(5, 7, M(7), 0);
	sim.s.kept = 0;
	sim_to(100);
	SIM_IS("6@0 7@6 up@10 ");
	sim_host(0, 0);
	sim_to(102);
	sim_host(M(7), 0);
	sim_to(280);
	SIM_IS("");
	sim_to(284);
	SIM_IS("keep@282 ");
	memset(&in, 0, sizeof(in));
	in.port = in.serdes = -1;
	for (in.now = 286; in.now < 400; in.now += 2)
		CHECK(sds_step(&sim.s, &in) == 0);

	/* 1 and 3: the port up over a SerDes without link is boa's flap */
	memset(&in, 0, sizeof(in));
	sds_start(&sim.s, 0, 1);
	in.port = in.serdes = 1;
	CHECK(sds_step(&sim.s, &in) == SA_UP);
	in.serdes = 0;
	in.now = 60;
	CHECK(sds_step(&sim.s, &in) == 0);
	in.now = 61;
	CHECK(sds_step(&sim.s, &in) == SA_FLAP && sim.s.up_at == 61);
	in.now = 100;
	CHECK(sds_step(&sim.s, &in) == 0);
	in.now = 122;
	CHECK(sds_step(&sim.s, &in) == SA_FLAP);

	/* a host.* key forces the MAC: the port is up in 1 too, so 1 needs
	 * the frames, and a lost SerDes link is a lost link */
	sim_boot(0, 1, M(7), M(1));
	sim.forced = 1;
	sim_to(100);
	SIM_IS("1@0 6@22 1@44 3@66 4@88 ");
	sim_boot(0, 1, M(1), 0);
	sim.forced = 1;
	sim_to(100);
	sim_host(0, 0);
	sim_to(110);
	SIM_IS("1@0 up@4 lost@104 1@104 ");
	/* counters reset under the search */
	sds_start(&sim.s, 5, 0);
	sds_written(&sim.s, 1000);
	memset(&in, 0, sizeof(in));
	in.port = in.serdes = in.frames_ok = 1;
	in.frames = 1000;
	CHECK(sds_frames(&sim.s, &in) == 0 && sds_step(&sim.s, &in) == 0);
	in.frames = 0;
	CHECK(sds_frames(&sim.s, &in) == 0 && sds_step(&sim.s, &in) == 0);
	in.frames = 7;
	CHECK(sds_frames(&sim.s, &in) == 7);
	in.frames_ok = 0;
	CHECK(sds_frames(&sim.s, &in) == 0 && sds_step(&sim.s, &in) == 0);
}

/* pon.link_drop: the daemon stops the clock and calls sds_pause. */
static void test_sds_pause(void)
{
	/* the same host: the mode written again, linked with the next frame */
	sim_boot(5, 7, M(7), 0);
	sim_to(150);
	SIM_IS("6@0 7@6 up@10 ");
	sds_pause(&sim.s);
	sim_to(156);
	SIM_IS("7@152 up@156 ");
	/* another one, that locks in 7 and waits */
	sds_pause(&sim.s);
	sim_host(M(1), M(7));
	sim_to(230);
	SIM_IS("7@158 6@180 1@202 up@206 ");
	/* 1 and 3: the port says it; three minutes start over */
	sds_pause(&sim.s);
	sim_to(500);
	SIM_IS("keep@412 ");
	/* a step under way goes on */
	sim_boot(5, 0, 0, 0);
	sim_to(10);
	sds_pause(&sim.s);
	sim_to(30);
	SIM_IS("6@0 1@6 3@28 ");

	/* a daemon started again: a whole step for the mode that runs, and
	 * frames since its write count */
	memset(&sim, 0, sizeof(sim));
	sim_host(M(7), 0);
	sim.frames = 50;
	sds_resume(&sim.s, 7, 7, 40);
	sim_to(40);
	SIM_IS("up@4 ");
	sds_resume(&sim.s, 7, 7, 40);
	CHECK(sim.s.at == 0 && sim.s.len == SDS_STEP_S && sim.s.state == SS_SEARCH);
}

/* 1 and 3 after each forced mode: port 0 not forced, no 2.5G line rate,
 * boa's 0x021808. A forced mode keeps its own force. */
static void test_sds_undo(void)
{
	static const int from[] = { 4, 6, 7 }, to[] = { 1, 3, 6, 7 };
	struct hw *h = fake_hw();
	const struct rtio *ro = &h->rt.ro;
	uint8_t b[RT_BUF_MAX];
	struct rt_macab m;
	char e[320];
	int i, k;

	for (i = 0; i < 12; i++) {
		int f = from[i / 4], t = to[i % 4];

		fake_reset();
		CHECK(sds_mode_set(h, f, 1, e, sizeof(e)) == 0);
		rt_enc_macforce_st_get(b, RT_PORT_LAN);
		CHECK(rt_do_get(ro, RT_MACFORCE_ST_GET, b) == 0 && rt_dec_macforce_st(b) == 1);
		CHECK(fake.nsets == 0);
		CHECK(sds_mode_set(h, t, 1, e, sizeof(e)) == 0 && !*e);
		rt_enc_macforce_st_get(b, RT_PORT_LAN);
		CHECK(rt_do_get(ro, RT_MACFORCE_ST_GET, b) == 0);
		CHECK(rt_dec_macforce_st(b) == (sds_forced(t) ? 1 : 0));
		rt_enc_macforce_get(b, RT_PORT_LAN);
		CHECK(rt_do_get(ro, RT_MACFORCE_GET, b) == 0);
		rt_dec_macforce(b, &m);
		CHECK(m.w[RT_MA_SPEED] == (t == 6 ? RT_SPEED_2500 : RT_SPEED_1000));
		k = fake.nsets;
		if (sds_forced(t))
			CHECK(k == 0);
		else
			CHECK(k >= 2 && fake.sets[k - 1].call == RT_REG_SET &&
			      rt_be32(fake.sets[k - 1].buf) == RT_SDS_FIBER_REG &&
			      rt_be32(fake.sets[k - 1].buf + 4) == RT_SDS_FIBER_VAL);
	}
	fake_reset();
}

static void sds_put(int which, const char *text)
{
	FILE *f = fopen(odi_path(which), "w");

	CHECK(f != NULL);
	if (!f)
		return;
	fputs(text, f);
	fclose(f);
}

static void test_sds_files(void)
{
	static const char *const bad[] = { "",
					   "\n",
					   "7\n",
					   "sgmii-force",
					   "auto\n",
					   "sgmii-phy\n",
					   "mode6\n",
					   "sgmii-force\n\n",
					   "?\n",
					   "hisgmii-mac\n",
					   "sgmii-force\nsgmii-mac\n",
					   "sgmii-force sgmii-force sgmii-force\n" };
	static const char *const bad_run[] = { "",
					       "7 1 0 5\n",
					       "0 1 0 5 9\n",
					       "2 1 0 5 9\n",
					       "7 4 0 5 9\n",
					       "7 1 5 5 9\n",
					       "7 -1 0 5 9\n",
					       "x 1 0 5 9\n" };
	char dir[128], cfgdir[160], run[160];
	static const struct timespec old[2] = { { 1000, 0 }, { 1000, 0 } };
	struct stat st;
	struct sds s, r;
	long long ms;
	size_t k;

	snprintf(dir, sizeof(dir), "%s/odi-sds.XXXXXX", getenv("TMPDIR") ? getenv("TMPDIR") : ".");
	CHECK(mkdtemp(dir) != NULL);
	snprintf(cfgdir, sizeof(cfgdir), "%s/cfg", dir);
	snprintf(run, sizeof(run), "%s/run", dir);
	CHECK(mkdir(cfgdir, 0700) == 0 && mkdir(run, 0700) == 0);
	setenv("ODI_CONFIG_DIR", cfgdir, 1);
	setenv("ODI_RUN_DIR", run, 1);
	odi_path_reset();
	CHECK(sds_load() == 0);
	for (k = 0; k < SDS_LIST_N; k++)
		CHECK(sds_save(sds_list[k]) == 0 && sds_load() == sds_list[k]);
	/* written only when it changes */
	CHECK(utimensat(AT_FDCWD, odi_path(P_SDS), old, 0) == 0 && sds_save(7) == 0);
	CHECK(stat(odi_path(P_SDS), &st) == 0 && st.st_mtime == old[1].tv_sec);
	/* not into the RAM under an unmounted config partition */
	sds_put(P_CFGFAIL, "1\n");
	CHECK(sds_save(1) == -1 && errno == ENODEV && sds_load() == 7);
	unlink(odi_path(P_CFGFAIL));
	for (k = 0; k < sizeof(bad) / sizeof(bad[0]); k++) {
		sds_put(P_SDS, bad[k]);
		CHECK(sds_load() == -1);
	}
	unlink(odi_path(P_SDS));

	unlink(odi_path(P_SDSST));
	CHECK(sds_read(&r, &ms) == -1);
	sds_start(&s, 5, 7);
	s.base = 1ULL << 40;
	CHECK(sds_publish(&s, 12345) == 0 && sds_read(&r, &ms) == 0);
	CHECK(r.mode == 6 && r.state == SS_SEARCH && r.from == SF_TRY && r.base == 1ULL << 40 &&
	      ms == 12345);
	for (k = 0; k < sizeof(bad_run) / sizeof(bad_run[0]); k++) {
		sds_put(P_SDSST, bad_run[k]);
		CHECK(sds_read(&r, &ms) == -1);
	}
	unlink(odi_path(P_SDSST));
	CHECK(rmdir(cfgdir) == 0 && rmdir(run) == 0 && rmdir(dir) == 0);
	unsetenv("ODI_CONFIG_DIR");
	unsetenv("ODI_RUN_DIR");
	odi_path_reset();
}
#undef M
#undef SIM_IS
