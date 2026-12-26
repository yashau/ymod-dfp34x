/* odi's command grammar, the abbreviation of its words and Tab completion
 * (cli.h). One table drives all three, so completion cannot offer a word
 * the parser would not take, and the parser takes no abbreviation that
 * completion would not lead to. */
#include <string.h>

#include "cli.h"
#include "reg.h"

#define NAMES_MAX CLI_WORDS_MAX
#define SEGS_MAX 8    /* dotted segments in a key */

/* ---- the grammar ----
 *
 * Every node and option is written with all its fields, in order: the
 * macro's arity (and -Wmissing-field-initializers on these positional
 * initializers) leaves no field to a compiler's view of designated
 * ones, which differs between gcc versions. Lists are named arrays, as
 * a compound literal's commas cannot sit inside a macro's argument. */
#define NODE(name, help, subs, opts, flags, arg, usage) \
	{ name, help, subs, opts, flags, arg, usage }
#define NODE_END NODE(NULL, NULL, NULL, NULL, 0, CA_NONE, NULL)
#define OPT(name, arg, help, flags, group) { name, arg, help, flags, group }
#define OPT_END OPT(NULL, NULL, NULL, 0, 0)

static const struct cli_opt counters_opts[] = {
	OPT("lan", NULL, "the LAN port only", 0, 1),
	OPT("pon", NULL, "the PON port only", 0, 1),
	OPT("--all", NULL, "every counter, zeros too", 0, 0),
	OPT("--clear", NULL, "zero them after showing", CF_FULL, 0),
	OPT_END,
};

/* the groups: rt_gpon_groups (rtdrv.h; a unit test compares) */
static const struct cli_opt gpon_opts[] = {
	OPT("active", NULL, "serial number and ranging requests", 0, 1),
	OPT("ds-phy", NULL, "BIP and FEC, with --clear only", 0, 1),
	OPT("ds-plm", NULL, "downstream PLOAM", 0, 1),
	OPT("ds-bw", NULL, "bandwidth maps", 0, 1),
	OPT("ds-gem", NULL, "downstream GEM", 0, 1),
	OPT("ds-eth", NULL, "downstream Ethernet", 0, 1),
	OPT("ds-omci", NULL, "downstream OMCI", 0, 1),
	OPT("us-phy", NULL, "upstream bursts", 0, 1),
	OPT("us-dbr", NULL, "upstream DBRu", 0, 1),
	OPT("us-plm", NULL, "upstream PLOAM", 0, 1),
	OPT("us-gem", NULL, "upstream GEM", 0, 1),
	OPT("us-eth", NULL, "none: per flow, --all", 0, 1),
	OPT("us-omci", NULL, "upstream OMCI", 0, 1),
	OPT("--all", NULL, "each GEM flow and T-CONT too", 0, 0),
	OPT("--clear", NULL, "take the counts the BER check and the OLT read too", CF_FULL, 0),
	OPT_END,
};

static const struct cli_node counters_subs[] = {
	NODE("gpon", "GPON MAC counters since the last read", NULL, gpon_opts, 0, CA_NONE, NULL),
	NODE_END,
};

static const struct cli_node show_subs[] = {
	NODE("status", "summary, the default", NULL, NULL, 0, CA_NONE, NULL),
	NODE("system", "odi, firmware banks, safe mode", NULL, NULL, 0, CA_NONE, NULL),
	NODE("identity", "GPON identity and MAC", NULL, NULL, 0, CA_NONE, NULL),
	NODE("pon", "PON state and recovery", NULL, NULL, 0, CA_NONE, NULL),
	NODE("optics", "optical module readings", NULL, NULL, 0, CA_NONE, NULL),
	NODE("omci", "OMCI: omci_app and the OLT's settings", NULL, NULL, 0, CA_NONE, NULL),
	NODE("time", "clock and NTP", NULL, NULL, 0, CA_NONE, NULL),
	NODE("dns", "resolvers; resolve a name once", NULL, NULL, 0, CA_FREE, NULL),
	NODE("counters", "port and GPON counters", counters_subs, counters_opts, 0, CA_NONE, NULL),
	NODE_END,
};

static const struct cli_opt which_diff[] = {
	OPT("applied", NULL, "against the applied config, the default", 0, 1),
	OPT("startup", NULL, "against odi.toml", 0, 1),
	OPT_END,
};

static const struct cli_opt confirm_opt[] = {
	OPT("--confirm", "<time>", "roll back unless confirmed in time, 30s to 24h", 0, 0),
	OPT_END,
};

static const struct cli_opt config_show_opts[] = {
	OPT("pending", NULL, "the pending one, the default", 0, 1),
	OPT("applied", NULL, "the applied one", 0, 1),
	OPT("startup", NULL, "odi.toml", 0, 1),
	OPT("--all", NULL, "defaults too", 0, 0),
	OPT("--reveal", NULL, "secrets unmasked", 0, 0),
	OPT_END,
};

static const struct cli_opt config_keys_opts[] = {
	OPT("--markdown", NULL, "as docs/odi-reference.md", 0, 0),
	OPT_END,
};

static const struct cli_node config_subs[] = {
	NODE("diff", "pending changes", NULL, which_diff, 0, CA_NONE, NULL),
	NODE("apply", "apply the pending config", NULL, confirm_opt, 0, CA_NONE, NULL),
	NODE("confirm", "keep an apply --confirm", NULL, NULL, 0, CA_NONE, NULL),
	NODE("rollback", "undo an apply --confirm now", NULL, NULL, CF_FULL, CA_NONE, NULL),
	NODE("save", "write the applied config to odi.toml", NULL, NULL, 0, CA_NONE, NULL),
	NODE("show", "a config as TOML", NULL, config_show_opts, 0, CA_NONE, NULL),
	NODE("keys", "every config key", NULL, config_keys_opts, 0, CA_NONE, NULL),
	NODE("boot", "run by init", NULL, NULL, CF_FULL | CF_HIDDEN, CA_NONE, NULL),
	NODE("tick", "run by the daemon", NULL, NULL, CF_FULL | CF_HIDDEN, CA_NONE, NULL),
	NODE_END,
};

static const struct cli_opt install_opts[] = {
	OPT("--manifest", "<rootfs.bin.manifest>", "the build's manifest", 0, 1),
	OPT("--commit", NULL, "keep the bank running on trial", CF_FULL, 1),
	OPT_END,
};

static const struct cli_node firmware_subs[] = {
	NODE("install", "write the other bank and trial-boot it", NULL, install_opts, CF_FULL,
	     CA_FREE, NULL),
	NODE("status", "both banks", NULL, NULL, 0, CA_NONE, NULL),
	NODE_END,
};

static const struct cli_node safe_mode_subs[] = {
	NODE("off", "the next boot is normal", NULL, NULL, CF_FULL, CA_NONE, NULL),
	NODE_END,
};

static const struct cli_opt restore_opts[] = {
	OPT("--force", NULL, "without asking", CF_FULL, 0),
	OPT("--confirm", "<time>", "roll back unless confirmed in time, 30s to 24h", 0, 0),
	OPT_END,
};

static const struct cli_node system_subs[] = {
	NODE("firmware", "firmware banks", firmware_subs, NULL, 0, CA_NONE, NULL),
	NODE("safe-mode", "boot-loop safe mode", safe_mode_subs, NULL, 0, CA_NONE, NULL),
	NODE("backup", "odi.toml, identity, host key, stock XML", NULL, NULL, 0, CA_FREE, NULL),
	NODE("restore", "restore a backup", NULL, restore_opts, CF_FULL, CA_FREE, NULL),
	NODE_END,
};

#ifdef ODI_DEBUG
/* --fresh is for the ring kinds only: a word of its own before them */
static const struct cli_node debug_log_rings[] = {
	NODE("snap", "snapshots", NULL, NULL, 0, CA_FREE, NULL),
	NODE("fast", "the fast ring", NULL, NULL, 0, CA_FREE, NULL),
	NODE("link", "link events", NULL, NULL, 0, CA_FREE, NULL),
	NODE_END,
};

static const struct cli_node debug_log_subs[] = {
	NODE("--fresh", "start the ring afresh", debug_log_rings, NULL, CF_FULL, CA_NONE, NULL),
	NODE("boot", "the boot log", NULL, NULL, 0, CA_FREE, NULL),
	NODE("snap", "snapshots", NULL, NULL, 0, CA_FREE, NULL),
	NODE("fast", "the fast ring", NULL, NULL, 0, CA_FREE, NULL),
	NODE("link", "link events", NULL, NULL, 0, CA_FREE, NULL),
	NODE("pon", "PON events", NULL, NULL, 0, CA_FREE, NULL),
	NODE_END,
};

static const struct cli_node debug_probe_subs[] = {
	NODE("state", "the boot state", NULL, NULL, 0, CA_NONE, NULL),
	NODE("switch", "switch registers", NULL, NULL, 0, CA_NONE, NULL),
	NODE("pon", "PON registers", NULL, NULL, 0, CA_NONE, NULL),
	NODE("counters", "counters", NULL, NULL, 0, CA_NONE, NULL),
	NODE_END,
};
#endif

static const struct cli_opt log_opts[] = {
	OPT("-f", NULL, "follow", 0, 0),
	OPT("-n", "<lines>", "the last lines only", 0, 0),
	OPT_END,
};

static const struct cli_opt probe_opts[] = {
	OPT("-v", NULL, "verbose", 0, 0),
	OPT_END,
};

static const struct cli_opt daemon_opts[] = {
	OPT("--foreground", NULL, "log to stderr too", 0, 0),
	OPT("--passes", "<n>", "stop after n passes, for tests", 0, 0),
	OPT_END,
};

static const struct cli_node clock_subs[] = {
	NODE("save", "save the fake-hwclock", NULL, NULL, 0, CA_NONE, NULL),
	NODE_END,
};

static const struct cli_node commands[] = {
	NODE("show", "the stick's state", show_subs, NULL, 0, CA_NONE,
	     "odi show [status|system|identity|pon|optics|omci|time]\n"
	     "odi show dns [<name>]         resolvers; resolve a name once\n"
	     "odi show counters [lan|pon] [--all] [--clear]\n"
	     "odi show counters gpon [<group>] [--all] [--clear]  (reading clears them)\n"),
	NODE("log", "the log ring", NULL, log_opts, 0, CA_NONE,
	     "odi log [-f] [-n <lines>]     the log ring (odi daemon keeps it in RAM)\n"),
	NODE("set", "change the pending config", NULL, NULL, 0, CA_KEYVAL,
	     "odi set <key> <value>...      change the pending config (values literal: -15)\n"),
	NODE("unset", "a key back to its default", NULL, NULL, 0, CA_KEY,
	     "odi unset <key>               back to the default\n"),
	NODE("config", "diff, apply, confirm, save", config_subs, NULL, 0, CA_NONE,
	     "odi config diff [applied|startup]\n"
	     "odi config apply [--confirm <time>]\n"
	     "odi config confirm | rollback | save\n"
	     "odi config show [pending|applied|startup] [--all] [--reveal]\n"
	     "odi config keys [--markdown]  --markdown: docs/odi-reference.md\n"
	     "odi config boot | tick        (for init and the daemon)\n"),
	NODE("import", "stock settings into the pending config", NULL, NULL, 0, CA_NONE,
	     "odi import                    stock lastgood*.xml -> pending config\n"),
	NODE("system", "firmware, safe mode, backup", system_subs, NULL, 0, CA_NONE,
	     "odi system firmware install --manifest <rootfs.bin.manifest> [<image>]  (stdin "
	     "if no file)\n"
	     "odi system firmware install --commit\n"
	     "odi system firmware status\n"
	     "odi system safe-mode [off]    boot-loop safe mode; off: next boot normal\n"
	     "odi system backup [<file>]    odi.toml, identity, host key, stock XML\n"
	     "odi system restore [<file>] [--force] [--confirm <time>]\n"),
	NODE("probe", "read-only RTDRV layout check", NULL, probe_opts, 0, CA_NONE,
	     "odi probe [-v]                read-only RTDRV layout check\n"),
	NODE("version", "version and image manifest", NULL, NULL, 0, CA_NONE,
	     "odi version                   odi's version and the image's manifest\n"),
	NODE("--version", "odi's version only", NULL, NULL, 0, CA_NONE,
	     "odi --version                 odi's version only\n"),
	NODE("init", "run by the image's init", NULL, NULL, CF_FULL | CF_HIDDEN, CA_NONE,
	     "odi init                      (run by the image's init)\n"),
	NODE("daemon", "run by the image's init", NULL, daemon_opts, CF_FULL | CF_HIDDEN, CA_NONE,
	     "odi daemon [--foreground] [--passes <n>]  (run by the image's init; --passes: "
	     "tests)\n"),
	NODE("sshd", "run by the image's init", NULL, NULL, CF_FULL | CF_HIDDEN, CA_NONE,
	     "odi sshd                      (run by the image's init)\n"),
	NODE("clock", "run at shutdown", clock_subs, NULL, CF_FULL | CF_HIDDEN, CA_NONE,
	     "odi clock save                (at shutdown: the fake-hwclock)\n"),
	NODE("flash", "the flash shim omci_app calls", NULL, NULL, CF_FULL | CF_RAW | CF_HIDDEN,
	     CA_NONE,
	     "odi flash get|set|all ...     the flash shim omci_app calls (also run as flash)\n"),
#ifdef ODI_DEBUG
	NODE("debug-log", "the debug log, debug image", debug_log_subs, NULL, 0, CA_NONE,
	     "odi debug-log [--fresh] boot|snap|fast|link|pon [text...]  (debug image)\n"),
	NODE("debug-probe", "debug probes, debug image", debug_probe_subs, NULL, 0, CA_NONE,
	     "odi debug-probe state|switch|pon|counters  (debug image)\n"),
#endif
	NODE_END,
};

const struct cli_node cli_root = NODE(NULL, NULL, commands, NULL, 0, CA_NONE, NULL);

static const char *const bools[] = { "true", "false", NULL };

/* ---- matching ---- */

static int is_dash(const char *s)
{
	return s[0] == '-';
}

/* Indices idx[0..n-1] of names, sorted by name. */
static void sort_idx(int *idx, int n, const char *const *names)
{
	int i, j, t;

	for (i = 1; i < n; i++)
		for (j = i; j > 0 && strcmp(names[idx[j - 1]], names[idx[j]]) > 0; j--) {
			t = idx[j];
			idx[j] = idx[j - 1];
			idx[j - 1] = t;
		}
}

/* Append s to the message in err (cap > 0) at o, cut to fit; the new o. */
static size_t put(char *err, size_t cap, size_t o, const char *s)
{
	size_t l = strlen(s);

	if (o >= cap - 1)
		return o;
	if (l > cap - 1 - o)
		l = cap - 1 - o;
	memcpy(err + o, s, l);
	err[o + l] = 0;
	return o + l;
}

/* names[idx[0..n-1]], ", "-joined, appended at o; the new o */
static size_t put_list(char *err, size_t cap, size_t o, const int *idx, int n,
		       const char *const *names)
{
	int i;

	for (i = 0; i < n; i++)
		o = put(err, cap, put(err, cap, o, i ? ", " : ""), names[idx[i]]);
	return o;
}

/* "<what> "<w>": a, b, c" into err */
static void list_err(char *err, size_t cap, const char *what, const char *w, const int *idx, int n,
		     const char *const *names)
{
	size_t o;

	if (!cap)
		return;
	err[0] = 0;
	o = put(err, cap, put(err, cap, put(err, cap, put(err, cap, 0, what), " \""), w), "\": ");
	put_list(err, cap, o, idx, n, names);
}

int cli_pick(const char *w, const char *const *names, const unsigned char *flags, int n, char *err,
	     size_t cap)
{
	int idx[NAMES_MAX], full[NAMES_MAX], m = 0, f = 0, i;
	size_t len = strlen(w);

	for (i = 0; i < n; i++)
		if (!strcmp(w, names[i]))
			return i;
	if (!w[strspn(w, "-")])
		return CLI_NONE; /* empty, or dashes alone */
	for (i = 0; i < n && i < NAMES_MAX; i++) {
		if (is_dash(names[i]) != is_dash(w) || strncmp(names[i], w, len))
			continue;
		if (flags && flags[i] & CF_HIDDEN)
			continue;
		if (flags && flags[i] & CF_FULL)
			full[f++] = i;
		else
			idx[m++] = i;
	}
	if (m == 1)
		return idx[0];
	if (m > 1) {
		sort_idx(idx, m, names);
		list_err(err, cap, "ambiguous", w, idx, m, names);
		return CLI_AMBIG;
	}
	if (f) {
		sort_idx(full, f, names);
		if (cap) {
			size_t o;

			err[0] = 0;
			o = put_list(err, cap, put(err, cap, 0, "no abbreviation for "), full, f,
				     names);
			put(err, cap,
			    put(err, cap, put(err, cap, o, ": type it in full, not \""), w), "\"");
		}
		return CLI_INFULL;
	}
	return CLI_NONE;
}

/* Split s (cap bytes at most) into dot-separated segments: their count,
 * or -1 if there are too many. */
static int split(const char *s, const char **seg, size_t *len)
{
	int n = 0;
	const char *d;

	for (;;) {
		if (n == SEGS_MAX)
			return -1;
		d = strchr(s, '.');
		seg[n] = s;
		len[n++] = d ? (size_t)(d - s) : strlen(s);
		if (!d)
			return n;
		s = d + 1;
	}
}

int cli_key(const char *w, char *err, size_t cap)
{
	static const char *names[NAMES_MAX]; /* static: zeroed, off the stack */
	const char *ws[SEGS_MAX], *ks[SEGS_MAX];
	size_t wl[SEGS_MAX], kl[SEGS_MAX];
	int cand[NAMES_MAX], m = 0, nw, k, i, j, exact;

	if ((k = reg_find(w)) >= 0)
		return k;
	if (!*w || (nw = split(w, ws, wl)) < 0)
		return CLI_NONE;
	for (i = 0; i + 1 < nw; i++)
		if (!wl[i])
			return CLI_NONE; /* an empty segment before the last */
	for (k = 0; k < reg_nkeys && m < NAMES_MAX; k++) {
		int nk = split(reg_keys[k].path, ks, kl);

		if (nk < nw)
			continue;
		for (i = 0; i < nw; i++)
			if (wl[i] > kl[i] || strncmp(ks[i], ws[i], wl[i]))
				break;
		if (i == nw)
			cand[m++] = k;
	}
	/* a segment typed in full wins over the longer ones it begins */
	for (i = 0; i < nw && m > 1; i++) {
		for (exact = 0, j = 0; j < m && !exact; j++) {
			split(reg_keys[cand[j]].path, ks, kl);
			exact = kl[i] == wl[i];
		}
		if (!exact)
			continue;
		for (exact = 0, j = 0; j < m; j++) {
			split(reg_keys[cand[j]].path, ks, kl);
			if (kl[i] == wl[i])
				cand[exact++] = cand[j];
		}
		m = exact;
	}
	if (m == 1)
		return cand[0];
	if (!m)
		return CLI_NONE;
	for (k = 0; k < reg_nkeys && k < NAMES_MAX; k++)
		names[k] = reg_keys[k].path;
	sort_idx(cand, m, names);
	list_err(err, cap, "ambiguous key", w, cand, m, names);
	return CLI_AMBIG;
}

/* The values of key k that can be abbreviated: its enum names, true and
 * false, or NULL (free-form). */
static const char *const *key_values(int k)
{
	return reg_keys[k].type == VT_ENUM   ? reg_keys[k].enums
	       : reg_keys[k].type == VT_BOOL ? bools
					     : NULL;
}

static int count_list(const char *const *l)
{
	int n = 0;

	while (l[n])
		n++;
	return n;
}

/* ---- walking a command line ---- */

struct walk {
	const struct cli_node *node;
	const struct cli_opt *optarg; /* its value is the next word */
	unsigned used;                /* bit i: node->opts[i] given */
	int key, nvals, dd_pre, dd_post, stop;
};

static void walk_init(struct walk *s)
{
	memset(s, 0, sizeof(*s));
	s->node = &cli_root;
	s->key = -1;
}

static int has_opt(const struct cli_node *n, int dash)
{
	int i;

	for (i = 0; n->opts && n->opts[i].name; i++)
		if (is_dash(n->opts[i].name) == dash)
			return 1;
	return 0;
}

/* One word: *full is what it stands for (w itself unless abbreviated).
 * 0, or -1 with err set. */
static int step(struct walk *s, const char *w, const char **full, char *err, size_t cap)
{
	const struct cli_node *n = s->node;
	static const char *names[NAMES_MAX]; /* static: zeroed, off the stack */
	static unsigned char flags[NAMES_MAX];
	int i, c, dash = is_dash(w);

	*full = w;
	if (s->stop)
		return 0;
	if (n->flags & CF_RAW) {
		s->stop = 1;
		return 0;
	}
	if (s->optarg) {
		s->optarg = NULL;
		return 0;
	}
	if (n->arg == CA_KEY || n->arg == CA_KEYVAL) {
		const char *const *vals;

		if (s->key < 0) {
			if (!s->dd_pre && !strcmp(w, "--")) {
				s->dd_pre = 1;
				return 0;
			}
			c = cli_key(w, err, cap);
			if (c == CLI_AMBIG)
				return -1;
			if (c < 0) {
				s->stop = 1;
				return 0;
			}
			s->key = c;
			*full = reg_keys[c].path;
			return 0;
		}
		if (n->arg == CA_KEY) {
			s->stop = 1;
			return 0;
		}
		if (!s->nvals && !s->dd_post && !strcmp(w, "--")) {
			s->dd_post = 1;
			return 0;
		}
		if (s->nvals++ || !(vals = key_values(s->key)))
			return 0;
		c = cli_pick(w, vals, NULL, count_list(vals), err, cap);
		if (c == CLI_AMBIG)
			return -1;
		if (c >= 0)
			*full = vals[c];
		return 0;
	}
	if (n->subs || has_opt(n, dash)) {
		/* a subcommand comes before any option */
		int ns = 0, no = 0;

		for (i = 0; !s->used && n->subs && n->subs[i].name; i++, ns++) {
			names[ns] = n->subs[i].name;
			flags[ns] = n->subs[i].flags;
		}
		for (i = 0; n->opts && n->opts[i].name; i++, no++) {
			names[ns + no] = n->opts[i].name;
			flags[ns + no] = n->opts[i].flags;
		}
		c = cli_pick(w, names, flags, ns + no, err, cap);
		if (c == CLI_AMBIG || c == CLI_INFULL)
			return -1;
		if (c < 0) {
			s->stop = 1;
			return 0;
		}
		*full = names[c];
		if (c < ns) {
			s->node = &n->subs[c];
			s->used = 0;
			return 0;
		}
		s->used |= 1u << (c - ns);
		s->optarg = n->opts[c - ns].arg ? &n->opts[c - ns] : NULL;
		return 0;
	}
	if (n->arg != CA_FREE)
		s->stop = 1;
	return 0;
}

int cli_resolve(int argc, char **argv, char *buf, size_t cap, char *err, size_t ecap)
{
	struct walk s;
	const char *full;
	size_t o = 0, l;
	int i;

	walk_init(&s);
	for (i = 0; i < argc; i++) {
		if (step(&s, argv[i], &full, err, ecap))
			return -1;
		if (full == argv[i] || !strcmp(full, argv[i]))
			continue;
		l = strlen(full) + 1;
		if (l > cap - o) {
			snprintf(err, ecap, "too many abbreviated words");
			return -1;
		}
		memcpy(buf + o, full, l);
		argv[i] = buf + o;
		o += l;
	}
	return 0;
}

/* ---- completion ---- */

static void cand(FILE *o, const char *p, const char *name, const char *arg, const char *help)
{
	if (strncmp(name, p, strlen(p)))
		return;
	fputs(name, o);
	if (arg && help)
		fprintf(o, "\t%s: %s", arg, help);
	else if (help)
		fprintf(o, "\t%s", help);
	fputc('\n', o);
}

/* A key's help as a completion description: a plain phrase, so a shell
 * that wraps it in parentheses shows no doubled ones. Its first clause
 * (up to "; "), the asides in parentheses left out with the space
 * before them. */
static void put_brief(FILE *o, const char *h)
{
	int depth = 0;

	for (; *h && !(!depth && h[0] == ';' && h[1] == ' '); h++) {
		if (*h == '(' || (!depth && h[0] == ' ' && h[1] == '('))
			depth += *h == '(';
		else if (*h == ')' && depth)
			depth--;
		else if (!depth)
			fputc(*h, o);
	}
}

/* Keys beginning with p, up to the end of their next segment: a key, or
 * a table ending in '.' (once, with its key count). */
static void complete_key(FILE *o, const char *p)
{
	size_t pl = strlen(p);
	int k, j;

	for (k = 0; k < reg_nkeys; k++) {
		const char *path = reg_keys[k].path, *dot;
		size_t l;
		int dup = 0, nk = 0;

		if (strncmp(path, p, pl))
			continue;
		dot = strchr(path + pl, '.');
		if (!dot) {
			fprintf(o, "%s\t", path);
			put_brief(o, reg_keys[k].help);
			fputc('\n', o);
			continue;
		}
		l = (size_t)(dot - path) + 1;
		for (j = 0; j < k && !dup; j++)
			dup = !strncmp(reg_keys[j].path, path, l);
		if (dup)
			continue;
		for (j = k; j < reg_nkeys; j++)
			nk += !strncmp(reg_keys[j].path, path, l);
		fprintf(o, "%.*s\t%d keys\n", (int)l, path, nk);
	}
}

static void complete_value(FILE *o, const char *p, int k)
{
	const char *const *v = key_values(k);
	const char *def = reg_keys[k].def;
	size_t dl = strlen(def);
	int i;

	for (i = 0; v && v[i]; i++) {
		/* the default, a TOML literal: "auto" or true */
		int is_def = dl && (def[0] == '"'
					? dl == strlen(v[i]) + 2 && !strncmp(def + 1, v[i], dl - 2)
					: !strcmp(def, v[i]));

		cand(o, p, v[i], NULL, is_def ? "the default" : NULL);
	}
}

void cli_complete(int argc, char *const *argv, FILE *o)
{
	struct walk s;
	const struct cli_node *n;
	const char *full, *p = argc > 0 ? argv[argc - 1] : "";
	char err[16];
	int i, j;

	walk_init(&s);
	for (i = 0; i + 1 < argc; i++)
		if (step(&s, argv[i], &full, err, sizeof(err)))
			return;
	n = s.node;
	if (s.stop || s.optarg || n->flags & CF_RAW)
		return;
	if (n->arg == CA_KEY || n->arg == CA_KEYVAL) {
		if (s.key < 0)
			complete_key(o, p);
		else if (n->arg == CA_KEYVAL && !s.nvals)
			complete_value(o, p, s.key);
		return;
	}
	if (n->subs && !s.used)
		for (i = 0; n->subs[i].name; i++)
			if (!(n->subs[i].flags & CF_HIDDEN))
				cand(o, p, n->subs[i].name, NULL, n->subs[i].help);
	for (i = 0; n->opts && n->opts[i].name; i++) {
		const struct cli_opt *op = &n->opts[i];
		int out = (int)((s.used >> i) & 1u);

		for (j = 0; op->group && n->opts[j].name && !out; j++)
			out = ((s.used >> j) & 1u) && n->opts[j].group == op->group;
		if (!out)
			cand(o, p, op->name, op->arg, op->help);
	}
}
