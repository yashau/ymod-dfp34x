/* odi's command grammar, the abbreviation of its words and Tab completion
 * (cli.h). One table drives all three, so completion cannot offer a word
 * the parser would not take, and the parser takes no abbreviation that
 * completion would not lead to. */
#include <string.h>

#include "cli.h"
#include "reg.h"

#define NAMES_MAX CLI_WORDS_MAX
#define SEGS_MAX 8    /* dotted segments in a key */

/* ---- the grammar ---- */

static const struct cli_node show_subs[] = {
	{ .name = "status", .help = "summary (the default)" },
	{ .name = "system", .help = "odi, firmware banks, safe mode" },
	{ .name = "identity", .help = "GPON identity and MAC" },
	{ .name = "pon", .help = "PON state and recovery" },
	{ .name = "optics", .help = "optical module readings" },
	{ .name = "omci", .help = "OMCI: omci_app and the OLT's settings" },
	{ .name = "time", .help = "clock and NTP" },
	{ .name = "dns", .help = "resolvers; resolve a name once", .arg = CA_FREE },
	{ .name = "counters",
	  .help = "port counters",
	  .opts = (const struct cli_opt[]){ { "lan", NULL, "the LAN port only", 0, 1 },
					    { "pon", NULL, "the PON port only", 0, 1 },
					    { "--all", NULL, "every counter, zeros too", 0, 0 },
					    { "--clear", NULL, "zero them after showing", CF_FULL, 0 },
					    { NULL, NULL, NULL, 0, 0 } } },
	{ .name = NULL },
};

static const struct cli_opt which_diff[] = {
	{ "applied", NULL, "against the applied config (the default)", 0, 1 },
	{ "startup", NULL, "against odi.toml", 0, 1 },
	{ NULL, NULL, NULL, 0, 0 },
};

static const struct cli_opt confirm_opt[] = {
	{ "--confirm", "<time>", "roll back unless confirmed in time (30s..24h)", 0, 0 },
	{ NULL, NULL, NULL, 0, 0 },
};

static const struct cli_node config_subs[] = {
	{ .name = "diff", .help = "pending changes", .opts = which_diff },
	{ .name = "apply", .help = "apply the pending config", .opts = confirm_opt },
	{ .name = "confirm", .help = "keep an apply --confirm" },
	{ .name = "rollback", .help = "undo an apply --confirm now", .flags = CF_FULL },
	{ .name = "save", .help = "write the applied config to odi.toml" },
	{ .name = "show",
	  .help = "a config as TOML",
	  .opts = (const struct cli_opt[]){ { "pending", NULL, "the pending one (the default)", 0, 1 },
					    { "applied", NULL, "the applied one", 0, 1 },
					    { "startup", NULL, "odi.toml", 0, 1 },
					    { "--all", NULL, "defaults too", 0, 0 },
					    { "--reveal", NULL, "secrets unmasked", 0, 0 },
					    { NULL, NULL, NULL, 0, 0 } } },
	{ .name = "keys",
	  .help = "every config key",
	  .opts = (const struct cli_opt[]){ { "--markdown", NULL, "as docs/odi-reference.md", 0, 0 },
					    { NULL, NULL, NULL, 0, 0 } } },
	{ .name = "boot", .help = "(for init)", .flags = CF_FULL },
	{ .name = "tick", .help = "(for the daemon)", .flags = CF_FULL },
	{ .name = NULL },
};

static const struct cli_node firmware_subs[] = {
	{ .name = "install",
	  .help = "write the other bank and trial-boot it",
	  .flags = CF_FULL,
	  .arg = CA_FREE,
	  .opts =
	      (const struct cli_opt[]){
		  { "--manifest", "<rootfs.bin.manifest>", "the build's manifest", 0, 1 },
		  { "--commit", NULL, "keep the bank running on trial", CF_FULL, 1 },
		  { NULL, NULL, NULL, 0, 0 } } },
	{ .name = "status", .help = "both banks" },
	{ .name = NULL },
};

static const struct cli_node system_subs[] = {
	{ .name = "firmware", .help = "firmware banks", .subs = firmware_subs },
	{ .name = "safe-mode",
	  .help = "boot-loop safe mode",
	  .subs = (const struct cli_node[]){ { .name = "off",
					       .help = "the next boot is normal",
					       .flags = CF_FULL },
					     { .name = NULL } } },
	{ .name = "backup", .help = "odi.toml, identity, host key, stock XML", .arg = CA_FREE },
	{ .name = "restore",
	  .help = "restore a backup",
	  .flags = CF_FULL,
	  .arg = CA_FREE,
	  .opts = (const struct cli_opt[]){ { "--force", NULL, "without asking", CF_FULL, 0 },
					    { "--confirm", "<time>",
					      "roll back unless confirmed in time (30s..24h)", 0, 0 },
					    { NULL, NULL, NULL, 0, 0 } } },
	{ .name = NULL },
};

#ifdef ODI_DEBUG
/* --fresh is for the ring kinds only: a word of its own before them */
static const struct cli_node debug_log_rings[] = {
	{ .name = "snap", .help = "snapshots", .arg = CA_FREE },
	{ .name = "fast", .help = "the fast ring", .arg = CA_FREE },
	{ .name = "link", .help = "link events", .arg = CA_FREE },
	{ .name = NULL },
};

static const struct cli_node debug_log_subs[] = {
	{ .name = "--fresh", .help = "start the ring afresh", .flags = CF_FULL, .subs = debug_log_rings },
	{ .name = "boot", .help = "the boot log", .arg = CA_FREE },
	{ .name = "snap", .help = "snapshots", .arg = CA_FREE },
	{ .name = "fast", .help = "the fast ring", .arg = CA_FREE },
	{ .name = "link", .help = "link events", .arg = CA_FREE },
	{ .name = "pon", .help = "PON events", .arg = CA_FREE },
	{ .name = NULL },
};
#endif

static const struct cli_node commands[] = {
	{ .name = "show",
	  .help = "the stick's state",
	  .subs = show_subs,
	  .usage = "odi show [status|system|identity|pon|optics|omci|time]\n"
		   "odi show dns [<name>]         resolvers; resolve a name once\n"
		   "odi show counters [lan|pon] [--all] [--clear]\n" },
	{ .name = "log",
	  .help = "the log ring",
	  .opts = (const struct cli_opt[]){ { "-f", NULL, "follow", 0, 0 },
					    { "-n", "<lines>", "the last lines only", 0, 0 },
					    { NULL, NULL, NULL, 0, 0 } },
	  .usage = "odi log [-f] [-n <lines>]     the log ring (odi daemon keeps it in RAM)\n" },
	{ .name = "set",
	  .help = "change the pending config",
	  .arg = CA_KEYVAL,
	  .usage =
	      "odi set <key> <value>...      change the pending config (values literal: -15)\n" },
	{ .name = "unset",
	  .help = "a key back to its default",
	  .arg = CA_KEY,
	  .usage = "odi unset <key>               back to the default\n" },
	{ .name = "config",
	  .help = "diff, apply, confirm, save",
	  .subs = config_subs,
	  .usage = "odi config diff [applied|startup]\n"
		   "odi config apply [--confirm <time>]\n"
		   "odi config confirm | rollback | save\n"
		   "odi config show [pending|applied|startup] [--all] [--reveal]\n"
		   "odi config keys [--markdown]  --markdown: docs/odi-reference.md\n"
		   "odi config boot | tick        (for init and the daemon)\n" },
	{ .name = "import",
	  .help = "stock settings into the pending config",
	  .usage = "odi import                    stock lastgood*.xml -> pending config\n" },
	{ .name = "system",
	  .help = "firmware, safe mode, backup",
	  .subs = system_subs,
	  .usage = "odi system firmware install --manifest <rootfs.bin.manifest> [<image>]  (stdin "
		   "if no file)\n"
		   "odi system firmware install --commit\n"
		   "odi system firmware status\n"
		   "odi system safe-mode [off]    boot-loop safe mode; off: next boot normal\n"
		   "odi system backup [<file>]    odi.toml, identity, host key, stock XML\n"
		   "odi system restore [<file>] [--force] [--confirm <time>]\n" },
	{ .name = "probe",
	  .help = "read-only RTDRV layout check",
	  .opts = (const struct cli_opt[]){ { "-v", NULL, "verbose", 0, 0 },
					    { NULL, NULL, NULL, 0, 0 } },
	  .usage = "odi probe [-v]                read-only RTDRV layout check\n" },
	{ .name = "version",
	  .help = "version and image manifest",
	  .usage = "odi version                   odi's version and the image's manifest\n" },
	{ .name = "--version",
	  .help = "odi's version only",
	  .usage = "odi --version                 odi's version only\n" },
	{ .name = "init",
	  .help = "(run by the image's init)",
	  .flags = CF_FULL,
	  .usage = "odi init                      (run by the image's init)\n" },
	{ .name = "daemon",
	  .help = "(run by the image's init)",
	  .flags = CF_FULL,
	  .opts = (const struct cli_opt[]){ { "--foreground", NULL, "log to stderr too", 0, 0 },
					    { "--passes", "<n>", "stop after n passes (tests)", 0, 0 },
					    { NULL, NULL, NULL, 0, 0 } },
	  .usage = "odi daemon [--foreground] [--passes <n>]  (run by the image's init; --passes: "
		   "tests)\n" },
	{ .name = "sshd",
	  .help = "(run by the image's init)",
	  .flags = CF_FULL,
	  .usage = "odi sshd                      (run by the image's init)\n" },
	{ .name = "clock",
	  .help = "(at shutdown)",
	  .flags = CF_FULL,
	  .subs = (const struct cli_node[]){ { .name = "save", .help = "save the fake-hwclock" },
					     { .name = NULL } },
	  .usage = "odi clock save                (at shutdown: the fake-hwclock)\n" },
	{ .name = "flash",
	  .help = "(the flash shim omci_app calls)",
	  .flags = CF_FULL | CF_RAW,
	  .usage =
	      "odi flash get|set|all ...     the flash shim omci_app calls (also run as flash)\n" },
#ifdef ODI_DEBUG
	{ .name = "debug-log",
	  .help = "the debug log (debug image)",
	  .subs = debug_log_subs,
	  .usage = "odi debug-log [--fresh] boot|snap|fast|link|pon [text...]  (debug image)\n" },
	{ .name = "debug-probe",
	  .help = "debug probes (debug image)",
	  .subs = (const struct cli_node[]){ { .name = "state", .help = "the boot state" },
					     { .name = "switch", .help = "switch registers" },
					     { .name = "pon", .help = "PON registers" },
					     { .name = "counters", .help = "counters" },
					     { .name = NULL } },
	  .usage = "odi debug-probe state|switch|pon|counters  (debug image)\n" },
#endif
	{ .name = NULL },
};

const struct cli_node cli_root = { .subs = commands };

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

static int n_subs(const struct cli_node *n)
{
	int i = 0;

	while (n->subs && n->subs[i].name)
		i++;
	return i;
}

static int n_opts(const struct cli_node *n)
{
	int i = 0;

	while (n->opts && n->opts[i].name)
		i++;
	return i;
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
	if (dash ? has_opt(n, 1) : !n->subs && has_opt(n, 0)) {
		int no = n_opts(n);

		for (i = 0; i < no; i++) {
			names[i] = n->opts[i].name;
			flags[i] = n->opts[i].flags;
		}
		c = cli_pick(w, names, flags, no, err, cap);
		if (c == CLI_AMBIG || c == CLI_INFULL)
			return -1;
		if (c < 0) {
			s->stop = 1;
			return 0;
		}
		s->used |= 1u << c;
		s->optarg = n->opts[c].arg ? &n->opts[c] : NULL;
		*full = n->opts[c].name;
		return 0;
	}
	if (n->subs) {
		int ns = n_subs(n);

		for (i = 0; i < ns; i++) {
			names[i] = n->subs[i].name;
			flags[i] = n->subs[i].flags;
		}
		c = cli_pick(w, names, flags, ns, err, cap);
		if (c == CLI_AMBIG || c == CLI_INFULL)
			return -1;
		if (c < 0) {
			s->stop = 1;
			return 0;
		}
		s->node = &n->subs[c];
		s->used = 0;
		*full = n->subs[c].name;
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
			fprintf(o, "%s\t%s\n", path, reg_keys[k].help);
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
	if (n->subs)
		for (i = 0; n->subs[i].name; i++)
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
