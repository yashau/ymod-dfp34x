/* Unit tests of odi's command grammar (src/cli.c): abbreviation and Tab
 * completion. The cases are generated from the grammar and the key
 * registry, so every command, option and key is covered, new ones too:
 * each word at every prefix length, mixed abbreviation across a whole
 * command, every key by segments and by plain prefix, every enum value.
 * The expectations come from oracles that restate the rules of
 * docs/odi-cli.md ("Shorthand and completion") plainly.
 *
 * main.c is included, as fuzz/fuzz_cli.c does, so that the last check
 * can run the real command handlers: every word completion offers,
 * completed into a whole command, is one they accept. */
#include <ftw.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "check.h"
#include "fake_hw.h"

int odi_main(int argc, char **argv);
#define main odi_main
#include "../src/main.c" /* NOLINT(bugprone-suspicious-include): main.c's static commands */
#undef main

#define W_MAX 16 /* words in a generated command */

static const char *const bools[] = { "true", "false", NULL };

/* ---- oracles ---- */

struct sib { /* the words one position may take */
	const char *names[CLI_WORDS_MAX];
	unsigned char flags[CLI_WORDS_MAX];
	int n;
};

static int cmp_str(const void *a, const void *b)
{
	return strcmp(*(const char *const *)a, *(const char *const *)b);
}

/* Append s to out at o: toml_put_raw, so (size_t)-1 once it does not fit */
static size_t cat(char *out, size_t cap, size_t o, const char *s)
{
	return toml_put_raw(out, cap, o, s, strlen(s));
}

/* s into out[cap]; a test string that does not fit fails the test */
static void copy_in(char *out, size_t cap, const char *s)
{
	out[0] = 0;
	CHECK(cat(out, cap, 0, s) != (size_t)-1);
}

/* names, sorted, ", "-joined, appended to out at o */
static size_t join_sorted(const char **names, int n, char *out, size_t cap, size_t o)
{
	int i;

	qsort((void *)names, (size_t)n, sizeof(names[0]), cmp_str);
	for (i = 0; i < n; i++)
		o = cat(out, cap, cat(out, cap, o, i ? ", " : ""), names[i]);
	return o;
}

/* "<pre><w>": <names>" into err; one that does not fit fails the test */
static void list_msg(char *err, size_t cap, const char *pre, const char *w, const char **names, int n)
{
	size_t o = cat(err, cap, cat(err, cap, cat(err, cap, 0, pre), w), "\": ");

	CHECK(join_sorted(names, n, err, cap, o) != (size_t)-1);
}

static int starts(const char *s, const char *p)
{
	return !strncmp(s, p, strlen(p));
}

/* What cli_pick must give for w; err: the message it must set. */
static int oracle_pick(const char *w, const struct sib *s, char *err, size_t cap)
{
	const char *hit[CLI_WORDS_MAX], *full[CLI_WORDS_MAX];
	size_t o;
	int i, nh = 0, nf = 0, at = -1;

	err[0] = 0;
	for (i = 0; i < s->n; i++)
		if (!strcmp(s->names[i], w))
			return i;
	if (strspn(w, "-") == strlen(w))
		return CLI_NONE;
	for (i = 0; i < s->n; i++) {
		if ((s->names[i][0] == '-') != (w[0] == '-') || !starts(s->names[i], w) ||
		    s->flags[i] & CF_HIDDEN)
			continue;
		if (s->flags[i] & CF_FULL) {
			full[nf++] = s->names[i];
		} else {
			hit[nh++] = s->names[i];
			at = i;
		}
	}
	if (nh == 1)
		return at;
	if (nh) {
		list_msg(err, cap, "ambiguous \"", w, hit, nh);
		return CLI_AMBIG;
	}
	if (nf) {
		o = join_sorted(full, nf, err, cap, cat(err, cap, 0, "no abbreviation for "));
		o = cat(err, cap, cat(err, cap, cat(err, cap, o, ": type it in full, not \""), w),
			"\"");
		CHECK(o != (size_t)-1);
		return CLI_INFULL;
	}
	return CLI_NONE;
}

/* Segment i of a dotted path into out; 0 if there is none. */
static int seg(const char *path, int i, char *out, size_t cap)
{
	const char *p = path, *d;

	for (; i > 0; i--) {
		if (!(p = strchr(p, '.')))
			return 0;
		p++;
	}
	d = strchr(p, '.');
	snprintf(out, cap, "%.*s", d ? (int)(d - p) : (int)strlen(p), p);
	return 1;
}

static int nsegs(const char *path)
{
	int n = 1;

	for (; *path; path++)
		n += *path == '.';
	return n;
}

/* What cli_key must give for w. */
static int oracle_key(const char *w, char *err, size_t cap)
{
	const char *names[CLI_WORDS_MAX];
	char a[64] = "", b[64] = "";
	int keep[CLI_WORDS_MAX], m = 0, k, i, j, nw = nsegs(w), any;

	err[0] = 0;
	for (k = 0; k < reg_nkeys; k++)
		if (!strcmp(reg_keys[k].path, w))
			return k;
	if (!*w || nw > 8)
		return CLI_NONE;
	for (i = 0; i + 1 < nw; i++)
		if (seg(w, i, a, sizeof(a)) && !a[0])
			return CLI_NONE;
	for (k = 0; k < reg_nkeys; k++) {
		if (nsegs(reg_keys[k].path) < nw)
			continue;
		for (i = 0; i < nw; i++) {
			seg(w, i, a, sizeof(a));
			seg(reg_keys[k].path, i, b, sizeof(b));
			if (!starts(b, a))
				break;
		}
		if (i == nw)
			keep[m++] = k;
	}
	for (i = 0; i < nw; i++) {
		seg(w, i, a, sizeof(a));
		for (any = 0, j = 0; j < m; j++)
			any |= seg(reg_keys[keep[j]].path, i, b, sizeof(b)) && !strcmp(a, b);
		if (!any)
			continue;
		for (k = 0, j = 0; j < m; j++)
			if (seg(reg_keys[keep[j]].path, i, b, sizeof(b)) && !strcmp(a, b))
				keep[k++] = keep[j];
		m = k;
	}
	if (m == 1)
		return keep[0];
	if (!m)
		return CLI_NONE;
	for (j = 0; j < m; j++)
		names[j] = reg_keys[keep[j]].path;
	list_msg(err, cap, "ambiguous key \"", w, names, m);
	return CLI_AMBIG;
}

/* ---- resolving ---- */

/* cli_resolve on a copy of words[0..n-1]: rc; the result in out[]. */
static int resolve(char *const *words, int n, char **out, char *err, size_t cap)
{
	static char buf[4096];
	int i;

	for (i = 0; i < n; i++)
		out[i] = words[i];
	err[0] = 0;
	return cli_resolve(n, out, buf, sizeof(buf), err, cap);
}

static int resolve_checks;

/* words[0..pos-1] are whole, words[pos] is w among s: check what
 * cli_resolve makes of the word. */
static void check_word(char **words, int pos, const char *w, const struct sib *s)
{
	char *out[W_MAX], err[2048], want[2048];
	char *in[W_MAX];
	int i, x, rc;

	for (i = 0; i < pos; i++)
		in[i] = words[i];
	in[pos] = (char *)(uintptr_t)w; /* NOLINT: read only: resolve copies the pointers */
	x = oracle_pick(w, s, want, sizeof(want));
	rc = resolve(in, pos + 1, out, err, sizeof(err));
	resolve_checks++;
	if (x >= 0) {
		CHECK(rc == 0 && !strcmp(out[pos], s->names[x]));
	} else if (x == CLI_NONE) {
		CHECK(rc == 0 && !strcmp(out[pos], w));
	} else {
		CHECK(rc == -1);
		CHECK_STR(err, want);
	}
	if (x >= 0 && rc)
		fprintf(stderr, "  word %d \"%s\": %s\n", pos, w, err);
}

/* The candidate names `odi __complete words...` prints, sorted. */
static int complete(char *const *words, int n, const char **out)
{
	static char pool[65536];
	static size_t used;
	char *text = NULL, *p, *nl, *tab;
	size_t len = 0;
	FILE *o = open_memstream(&text, &len);
	int m = 0;

	if (!o)
		return 0;
	cli_complete(n, words, o);
	fclose(o);
	if (used > sizeof(pool) / 2)
		used = 0;
	for (p = text; p && (nl = strchr(p, '\n')); p = nl + 1) {
		size_t l;

		*nl = 0;
		tab = strchr(p, '\t');
		/* the format: a word, then perhaps a tab and a description */
		CHECK(p[0] && p[0] != '\t');
		CHECK(!tab || !strchr(tab + 1, '\t'));
		for (l = 0; p[l]; l++)
			CHECK((unsigned char)p[l] >= ' ' || p[l] == '\t');
		if (tab)
			*tab = 0;
		l = strlen(p) + 1;
		if (used + l > sizeof(pool) || m == CLI_WORDS_MAX)
			break;
		memcpy(pool + used, p, l);
		out[m++] = pool + used;
		used += l;
	}
	CHECK(!p || !*p); /* every line ends with a newline */
	free(text);
	qsort((void *)out, (size_t)m, sizeof(out[0]), cmp_str);
	return m;
}

static int complete_checks;

/* complete(words + p) is exactly want[0..nw-1] filtered by p */
static void check_complete(char **words, int n, const char *p, const char **want, int nw)
{
	const char *got[CLI_WORDS_MAX], *exp[CLI_WORDS_MAX];
	char *w[W_MAX + 1] = { NULL };
	int i, ng, ne = 0, same;

	for (i = 0; i < n; i++)
		w[i] = words[i];
	w[n] = (char *)(uintptr_t)p; /* NOLINT: read only */
	for (i = 0; i < nw; i++)
		if (starts(want[i], p))
			exp[ne++] = want[i];
	qsort((void *)exp, (size_t)ne, sizeof(exp[0]), cmp_str);
	ng = complete(w, n + 1, got);
	same = ng == ne;
	for (i = 0; same && i < ng; i++)
		same = !strcmp(got[i], exp[i]);
	complete_checks++;
	CHECK(same);
	if (!same) {
		fprintf(stderr, "  complete:");
		for (i = 0; i < n; i++)
			fprintf(stderr, " %s", words[i]);
		fprintf(stderr, " \"%s\": got %d, want %d:", p, ng, ne);
		for (i = 0; i < ng; i++)
			fprintf(stderr, " %s", got[i]);
		fprintf(stderr, " /");
		for (i = 0; i < ne; i++)
			fprintf(stderr, " %s", exp[i]);
		fprintf(stderr, "\n");
	}
}

/* ---- the commands, generated from the grammar ---- */

/* A position of a generated command: its word and what it was picked
 * from (n == 0: a value, taken verbatim). */
struct pos {
	const char *word;
	const struct sib *sib;
};

static struct sib sibs[512];
static int nsibs, npaths, nmixed;

/* What may follow a node: its options, and until one is given its
 * subcommands too */
static const struct sib *words_of(const struct cli_node *n, unsigned used)
{
	struct sib *s = &sibs[nsibs++];
	int i, m = 0;

	for (i = 0; !used && n->subs && n->subs[i].name; i++) {
		s->names[m] = n->subs[i].name;
		s->flags[m++] = n->subs[i].flags;
	}
	for (i = 0; n->opts && n->opts[i].name; i++) {
		s->names[m] = n->opts[i].name;
		s->flags[m++] = n->opts[i].flags;
	}
	s->n = m;
	return s;
}

/* Every prefix length of every word; then every mix of the prefixes that
 * name the right word, across all positions. */
static void check_path(const struct pos *p, int n)
{
	char *words[W_MAX] = { NULL }, *out[W_MAX], err[2048], pre[W_MAX][64], want[2048];
	int ok[W_MAX][64], nok[W_MAX], idx[W_MAX], i, l, x, combos = 0;

	npaths++;
	if (n < 1 || n > W_MAX)
		return;
	for (i = 0; i < n; i++)
		words[i] = (char *)(uintptr_t)p[i].word; /* NOLINT: read only */
	CHECK(resolve(words, n, out, err, sizeof(err)) == 0);
	for (i = 0; i < n; i++)
		CHECK(!strcmp(out[i], p[i].word));
	for (i = 0; i < n; i++) {
		nok[i] = 0;
		if (!p[i].sib || !p[i].sib->n) {
			ok[i][nok[i]++] = (int)strlen(p[i].word);
			continue;
		}
		for (l = 1; l <= (int)strlen(p[i].word) && l < 64; l++) {
			snprintf(pre[i], sizeof(pre[i]), "%.*s", l, p[i].word);
			check_word(words, i, pre[i], p[i].sib);
			x = oracle_pick(pre[i], p[i].sib, want, sizeof(want));
			if (x >= 0 && !strcmp(p[i].sib->names[x], p[i].word))
				ok[i][nok[i]++] = l;
		}
		CHECK(nok[i] > 0); /* the whole word always works */
	}
	/* the mixes: an odometer over the working lengths, 2000 at most */
	memset(idx, 0, sizeof(idx));
	for (i = 0; i < n; i++)
		if (!nok[i])
			return;
	for (;;) {
		char *mix[W_MAX] = { NULL };

		for (i = 0; i < n; i++) {
			snprintf(pre[i], sizeof(pre[i]), "%.*s", ok[i][idx[i]], p[i].word);
			mix[i] = pre[i];
		}
		x = resolve(mix, n, out, err, sizeof(err));
		CHECK(x == 0);
		for (i = 0; i < n && !x; i++)
			CHECK(!strcmp(out[i], p[i].word));
		nmixed++;
		if (++combos == 2000)
			break;
		for (i = n - 1; i >= 0 && ++idx[i] == nok[i]; i--)
			idx[i] = 0;
		if (i < 0)
			break;
	}
}

/* The candidates in the state a node is in with opts `used` given (no
 * hidden words) */
static int node_cands(const struct cli_node *n, unsigned used, const char **c)
{
	int m = 0, i, j, out;

	for (i = 0; !used && n->subs && n->subs[i].name; i++)
		if (!(n->subs[i].flags & CF_HIDDEN))
			c[m++] = n->subs[i].name;
	for (i = 0; n->opts && n->opts[i].name; i++) {
		out = (int)((used >> i) & 1u);
		for (j = 0; n->opts[i].group && n->opts[j].name && !out; j++)
			out = ((used >> j) & 1u) && n->opts[j].group == n->opts[i].group;
		if (!out)
			c[m++] = n->opts[i].name;
	}
	return m;
}

/* Completion in a state: at every prefix length of every candidate, an
 * unknown prefix, and nothing typed. */
static void check_state(const struct pos *p, int n, const struct cli_node *node, unsigned used)
{
	const char *c[CLI_WORDS_MAX];
	char *words[W_MAX] = { NULL }, pre[64];
	int m = node_cands(node, used, c), i, l;

	for (i = 0; i < n; i++)
		words[i] = (char *)(uintptr_t)p[i].word; /* NOLINT: read only */
	if (node->flags & CF_RAW || node->arg == CA_KEY || node->arg == CA_KEYVAL)
		return; /* the keys have their own checks; RAW: test_complete_edges */
	check_complete(words, n, "", c, m);
	check_complete(words, n, "zzz", c, m);
	for (i = 0; i < m; i++)
		for (l = 1; l <= (int)strlen(c[i]) && l < 64; l++) {
			snprintf(pre, sizeof(pre), "%.*s", l, c[i]);
			check_complete(words, n, pre, c, m);
		}
}

/* Walk the grammar: every path of subcommands, with up to two options
 * at each node (an option's value: a sample). */
/* NOLINTNEXTLINE(misc-no-recursion): the grammar's depth, a few levels */
static void gen(struct pos *p, int n, const struct cli_node *node, unsigned used, int nopt)
{
	const struct sib *ws = words_of(node, used);
	int i, j, grouped;

	CHECK(n + 3 <= W_MAX && nsibs + 2 < (int)(sizeof(sibs) / sizeof(sibs[0])));
	if (n + 3 > W_MAX || nsibs + 2 >= (int)(sizeof(sibs) / sizeof(sibs[0])))
		return;
	check_state(p, n, node, used);
	if (n)
		check_path(p, n);
	if (!used)
		for (i = 0; node->subs && node->subs[i].name; i++) {
			p[n].word = node->subs[i].name;
			p[n].sib = ws;
			gen(p, n + 1, &node->subs[i], 0, 0);
		}
	for (i = 0; nopt < 2 && node->opts && node->opts[i].name; i++) {
		const struct cli_opt *o = &node->opts[i];

		for (grouped = 0, j = 0; node->opts[j].name; j++)
			grouped |= ((used >> j) & 1u) &&
				   (j == i || (o->group && node->opts[j].group == o->group));
		if (grouped)
			continue;
		p[n].word = o->name;
		p[n].sib = ws;
		if (o->arg) {
			p[n + 1].word = "5m";
			p[n + 1].sib = NULL;
			gen(p, n + 2, node, used | 1u << i, nopt + 1);
		} else {
			gen(p, n + 1, node, used | 1u << i, nopt + 1);
		}
	}
}

/* A description is a plain phrase on one line: yash puts it in
 * parentheses itself, ash lists it after the word */
static void plain_help(const char *name, const char *help)
{
	CHECK(help && help[0]);
	if (help && strpbrk(help, "()\n\t")) {
		CHECK(0);
		fprintf(stderr, "  %s: description \"%s\"\n", name, help);
	}
}

/* NOLINTNEXTLINE(misc-no-recursion): the grammar's depth, a few levels */
static void test_grammar_shape(const struct cli_node *n, int top)
{
	const char *names[CLI_WORDS_MAX];
	int i, ns = 0, no = 0, dash_plain_opts = 0;

	for (i = 0; n->subs && n->subs[i].name; i++, ns++) {
		names[ns] = n->subs[i].name;
		CHECK(!top || n->subs[i].usage); /* a command has usage lines */
		CHECK(top || !n->subs[i].usage);
		plain_help(n->subs[i].name, n->subs[i].help);
		CHECK(!(n->subs[i].flags & CF_HIDDEN) || n->subs[i].flags & CF_FULL);
		test_grammar_shape(&n->subs[i], 0);
	}
	for (i = 0; n->opts && n->opts[i].name; i++, no++) {
		names[ns + no] = n->opts[i].name;
		plain_help(n->opts[i].name, n->opts[i].help);
		CHECK(!(n->opts[i].flags & CF_HIDDEN)); /* hidden is for commands */
		dash_plain_opts += n->opts[i].name[0] != '-';
		CHECK(!(n->opts[i].arg && n->opts[i].name[0] != '-')); /* only -x takes a value */
	}
	CHECK(no <= 32);              /* struct walk's used mask */
	CHECK(ns + no < CLI_WORDS_MAX);
	/* a plain option next to a free-form argument could not be reached */
	CHECK(!dash_plain_opts || n->arg == CA_NONE);
	CHECK(!(n->arg && ns));
	qsort((void *)names, (size_t)ns + (size_t)no, sizeof(names[0]), cmp_str);
	for (i = 0; i < ns + no; i++) {
		size_t l = strlen(names[i]);

		CHECK(l > 0 && names[i][l - 1] != '.' && !strpbrk(names[i], " \t\n"));
		CHECK(!i || strcmp(names[i - 1], names[i])); /* no word twice */
	}
}

static void test_commands(void)
{
	struct pos p[W_MAX] = { { NULL, NULL } };
	size_t i;
	int j, found;

	test_grammar_shape(&cli_root, 1);
	CHECK(reg_nkeys < CLI_WORDS_MAX);
	/* main.c handles exactly the grammar's commands */
	for (j = 0; cli_root.subs[j].name; j++) {
		for (found = 0, i = 0; i < NCOMMANDS; i++)
			found |= !strcmp(commands[i].name, cli_root.subs[j].name);
		CHECK(found);
	}
	CHECK((size_t)j == NCOMMANDS);
	gen(p, 0, &cli_root, 0, 0);
	printf("cli: %d command paths, %d mixed abbreviations, %d word checks\n", npaths, nmixed,
	       resolve_checks);
}

/* ---- keys and values ---- */

static void check_key(const char *w)
{
	char e1[4096], e2[4096];
	int want = oracle_key(w, e1, sizeof(e1)), got = cli_key(w, e2, sizeof(e2));

	CHECK(got == want);
	if (want == CLI_AMBIG)
		CHECK_STR(e2, e1);
	if (got != want)
		fprintf(stderr, "  key \"%s\": got %d, want %d\n", w, got, want);
}

/* Every mix of segment prefix lengths of key k (1..len each). */
static int key_mixes(int k)
{
	const char *path = reg_keys[k].path;
	char segs[8][64], w[256];
	int len[8], cur[8], ns = nsegs(path), i, n = 0;
	size_t o;

	CHECK(ns <= 8);
	if (ns < 1 || ns > 8)
		return 0;
	for (i = 0; i < ns; i++) {
		seg(path, i, segs[i], sizeof(segs[i]));
		len[i] = (int)strlen(segs[i]);
		cur[i] = 1;
	}
	for (;;) {
		for (o = 0, i = 0; i < ns; i++) {
			char s1[64];

			snprintf(s1, sizeof(s1), "%.*s", cur[i], segs[i]);
			o = cat(w, sizeof(w), cat(w, sizeof(w), o, i ? "." : ""), s1);
		}
		CHECK(o != (size_t)-1);
		check_key(w);
		n++;
		for (i = ns - 1; i >= 0 && ++cur[i] > len[i]; i--)
			cur[i] = 1;
		if (i < 0)
			return n;
	}
}

static void test_keys(void)
{
	char w[256] = "", *out[W_MAX], err[4096], want[4096];
	int k, l, x, mixes = 0, prefixes = 0;

	for (k = 0; k < reg_nkeys; k++) {
		const char *path = reg_keys[k].path;
		int len = (int)strlen(path);

		mixes += key_mixes(k);
		for (l = 1; l <= len; l++) {
			char *words[3] = { exec_arg("set"), w, exec_arg("x") };

			snprintf(w, sizeof(w), "%.*s", l, path);
			check_key(w);
			prefixes++;
			/* and through the command line, set and unset */
			x = oracle_key(w, want, sizeof(want));
			CHECK(resolve(words, 3, out, err, sizeof(err)) == (x == CLI_AMBIG ? -1 : 0));
			if (x >= 0)
				CHECK_STR(out[1], reg_keys[x].path);
			else if (x == CLI_AMBIG)
				CHECK_STR(err, want);
			words[0] = exec_arg("unset");
			CHECK(resolve(words, 2, out, err, sizeof(err)) == (x == CLI_AMBIG ? -1 : 0));
			if (x >= 0)
				CHECK_STR(out[1], reg_keys[x].path);
		}
		/* -- before and after the key, as cmd_set takes them */
		{
			char *words[5] = { exec_arg("set"), exec_arg("--"), exec_arg(path),
					   exec_arg("--"), exec_arg("--") };

			CHECK(resolve(words, 5, out, err, sizeof(err)) == 0);
		}
	}
	printf("cli: %d keys, %d segment mixes, %d prefixes\n", reg_nkeys, mixes, prefixes);

	/* the oracles against hand-written answers */
	CHECK(cli_key("vl.mo", err, sizeof(err)) == K("vlan.mode"));
	CHECK(cli_key("system.safe", err, sizeof(err)) == K("system.safe_mode.boots"));
	CHECK(cli_key("omci.log", err, sizeof(err)) == K("omci.log"));
	CHECK(cli_key("o.log", err, sizeof(err)) == K("omci.log"));
	CHECK(cli_key("o.log_", err, sizeof(err)) == K("omci.log_mask"));
	CHECK(cli_key("s.p", err, sizeof(err)) == CLI_AMBIG);
	CHECK_STR(err, "ambiguous key \"s.p\": snmp.port, ssh.port");
	CHECK(cli_key("ntp.s", err, sizeof(err)) == CLI_AMBIG);
	CHECK_STR(err, "ambiguous key \"ntp.s\": ntp.servers, ntp.step_ms");
	CHECK(cli_key("", err, sizeof(err)) == CLI_NONE);
	CHECK(cli_key("vlan..mode", err, sizeof(err)) == CLI_NONE);
	CHECK(cli_key("no.such", err, sizeof(err)) == CLI_NONE);
	CHECK(cli_key("a.b.c.d.e.f.g.h.i", err, sizeof(err)) == CLI_NONE);

	/* enum and bool values: every value, every prefix length */
	for (k = 0; k < reg_nkeys; k++) {
		const char *const *v = reg_keys[k].type == VT_ENUM   ? reg_keys[k].enums
				       : reg_keys[k].type == VT_BOOL ? bools
								     : NULL;
		struct sib s;
		int i;

		if (!v) {
			/* a free-form value is never expanded */
			char *words[3] = { exec_arg("set"), exec_arg(reg_keys[k].path),
					   exec_arg("t") };

			CHECK(resolve(words, 3, out, err, sizeof(err)) == 0 && !strcmp(out[2], "t"));
			continue;
		}
		memset(&s, 0, sizeof(s));
		for (s.n = 0; v[s.n]; s.n++)
			s.names[s.n] = v[s.n];
		for (i = 0; v[i]; i++)
			for (l = 1; l <= (int)strlen(v[i]); l++) {
				char *words[3] = { exec_arg("set"), exec_arg(reg_keys[k].path), w };

				snprintf(w, sizeof(w), "%.*s", l, v[i]);
				check_word(words, 2, w, &s);
			}
	}
}

/* ---- hand-written cases: the rules as docs/odi-cli.md states them ---- */

static void expect(const char *line, int rc, const char *want)
{
	char copy[512], *words[W_MAX] = { NULL }, *out[W_MAX], err[2048], *t, *save = NULL;
	int n = 0, i;
	size_t o = 0;
	static char got[1024];

	copy_in(copy, sizeof(copy), line);
	for (t = strtok_r(copy, " ", &save); t && n < W_MAX; t = strtok_r(NULL, " ", &save))
		words[n++] = t;
	i = resolve(words, n, out, err, sizeof(err));
	CHECK(i == rc);
	if (rc) {
		CHECK_STR(err, want);
		return;
	}
	got[0] = 0;
	for (i = 0; i < n; i++)
		o = cat(got, sizeof(got), cat(got, sizeof(got), o, i ? " " : ""), out[i]);
	CHECK(o != (size_t)-1);
	CHECK_STR(got, want);
}

static void test_examples(void)
{
	expect("s", -1, "ambiguous \"s\": set, show, system");
	expect("sh co --a", 0, "show counters --all");
	expect("sh co l", 0, "show counters lan");
	expect("sh co --c", -1, "no abbreviation for --clear: type it in full, not \"--c\"");
	expect("sh co --clear", 0, "show counters --clear");
	expect("sh co g", 0, "show counters gpon");
	expect("sh co g ds-pl --a", 0, "show counters gpon ds-plm --all");
	expect("sh co g ac", 0, "show counters gpon active");
	expect("sh co g ds", -1, "ambiguous \"ds\": ds-bw, ds-eth, ds-gem, ds-omci, ds-phy, ds-plm");
	expect("sh co g ds-ph --c", -1, "no abbreviation for --clear: type it in full, not \"--c\"");
	/* a subcommand comes before the options */
	expect("sh co --a g", 0, "show counters --all g");
	expect("sh co g l", 0, "show counters gpon l");
	expect("c d st", 0, "config diff startup");
	expect("c r", -1, "no abbreviation for rollback: type it in full, not \"r\"");
	expect("con rollback", 0, "config rollback");
	expect("c s", -1, "ambiguous \"s\": save, show");
	expect("c a --c 5m", 0, "config apply --confirm 5m");
	expect("sy f i", -1, "no abbreviation for install: type it in full, not \"i\"");
	expect("sy f install --c", -1, "no abbreviation for --commit: type it in full, not \"--c\"");
	expect("sy f install --m x", 0, "system firmware install --manifest x");
	expect("sy f st", 0, "system firmware status");
	expect("sy r", -1, "no abbreviation for restore: type it in full, not \"r\"");
	expect("sy sa", 0, "system safe-mode");
	expect("sy sa o", -1, "no abbreviation for off: type it in full, not \"o\"");
	expect("sy b f", 0, "system backup f");
	expect("se vl.mo pv", 0, "set vlan.mode pvid");
	expect("se vlan.mode p", 0, "set vlan.mode pvid");
	expect("se host.speed 1", -1, "ambiguous \"1\": 10, 100, 1000");
	expect("se host.speed 100", 0, "set host.speed 100");
	expect("se host.speed 10", 0, "set host.speed 10");
	expect("se snmp.en t", 0, "set snmp.enable true");
	expect("se snmp.en f", 0, "set snmp.enable false");
	expect("se snmp.rx -15", 0, "set snmp.rx_power_low -15");
	expect("se identity.gpon_sn AB", 0, "set identity.gpon_sn AB");
	expect("un vl.v", 0, "unset vlan.vid");
	expect("v", 0, "version");
	expect("--v", 0, "--version");
	expect("-", 0, "-");
	expect("--", 0, "--");
#ifdef ODI_DEBUG
	expect("d", -1, "ambiguous \"d\": debug-log, debug-probe");
	expect("debug-l --fresh s x y", 0, "debug-log --fresh snap x y");
	expect("debug-l --fresh b", 0, "debug-log --fresh b");
	expect("debug-l b x", 0, "debug-log boot x");
	expect("debug-l --f", -1, "no abbreviation for --fresh: type it in full, not \"--f\"");
	expect("debug-p sw", 0, "debug-probe switch");
#else
	expect("d", 0, "d"); /* daemon is hidden: no prefix names it */
#endif
	expect("da", 0, "da");
	expect("ss", 0, "ss");
	expect("s", -1, "ambiguous \"s\": set, show, system"); /* not sshd */
	expect("cl", 0, "cl");
	expect("in", 0, "in");
	expect("i", 0, "import"); /* not init */
	expect("c b", 0, "config b");
	expect("c t", 0, "config t");
	/* typed in full, hidden commands are taken */
	expect("init", 0, "init");
	expect("daemon --f --passes 1", 0, "daemon --foreground --passes 1");
	expect("sshd", 0, "sshd");
	expect("clock s", 0, "clock save");
	expect("c boot", 0, "config boot");
	expect("con tick", 0, "config tick");
	expect("i", 0, "import");
	expect("l -n 5 -f", 0, "log -n 5 -f");
	expect("l --f -f", 0, "log --f -f"); /* no --f: nothing after it expanded */
	expect("flash get x", 0, "flash get x");
	expect("fl", 0, "fl");
	expect("no-such-command s", 0, "no-such-command s");
	expect("sh dns s", 0, "show dns s");
	expect("p -v", 0, "probe -v");
}

/* ---- completion ---- */

/* Every key: the keys and tables that every prefix completes to. */
static void test_complete_keys(void)
{
	const char *want[CLI_WORDS_MAX];
	char *cmd[2][1] = { { exec_arg("set") }, { exec_arg("unset") } };
	char pre[256], tab[256];
	int k, l, j, nw, c;

	for (k = 0; k < reg_nkeys; k++) {
		const char *path = reg_keys[k].path;

		for (l = 0; l <= (int)strlen(path); l++) {
			snprintf(pre, sizeof(pre), "%.*s", l, path);
			/* what the rules give: each key starting with pre, cut
			 * after the dot that ends its next segment */
			for (nw = 0, j = 0; j < reg_nkeys; j++) {
				const char *q = reg_keys[j].path, *d;
				int dup = 0, i;

				if (!starts(q, pre))
					continue;
				d = strchr(q + l, '.');
				snprintf(tab, sizeof(tab), "%.*s",
					 d ? (int)(d - q) + 1 : (int)strlen(q), q);
				for (i = 0; i < nw && !dup; i++)
					dup = !strcmp(want[i], tab);
				if (!dup)
					want[nw++] = strdup(tab);
			}
			for (c = 0; c < 2; c++)
				check_complete(cmd[c], 1, pre, want, nw);
			for (j = 0; j < nw; j++)
				free((void *)(uintptr_t)want[j]); /* NOLINT: strdup'd above */
		}
	}
}

/* Every enum and bool key: its values at every prefix length. */
static void test_complete_values(void)
{
	char pre[64];
	int k, i, l;

	for (k = 0; k < reg_nkeys; k++) {
		const char *const *v = reg_keys[k].type == VT_ENUM   ? reg_keys[k].enums
				       : reg_keys[k].type == VT_BOOL ? bools
								     : NULL;
		const char *want[64];
		char *words[2] = { exec_arg("set"), exec_arg(reg_keys[k].path) };
		int n = 0;

		for (i = 0; v && v[i]; i++)
			want[n++] = v[i];
		check_complete(words, 2, "", want, n);
		for (i = 0; i < n; i++)
			for (l = 1; l <= (int)strlen(want[i]); l++) {
				snprintf(pre, sizeof(pre), "%.*s", l, want[i]);
				check_complete(words, 2, pre, want, n);
			}
		/* after the value, nothing */
		{
			char *w3[3] = { words[0], words[1], exec_arg("x") };

			check_complete(w3, 3, "", NULL, 0);
		}
		/* unset takes no value */
		words[0] = exec_arg("unset");
		check_complete(words, 2, "", NULL, 0);
	}
}

/* complete(line) is exactly want, both space-separated ("" in line: an
 * empty word; a line ending in a space: an empty last word). */
static void complete_is(const char *line, const char *want)
{
	char copy[512], wcopy[1024], *words[W_MAX] = { NULL }, *t, *s;
	const char *exp[CLI_WORDS_MAX];
	int n = 0, ne = 0;
	size_t l = strlen(line);

	copy_in(copy, sizeof(copy), line);
	for (s = copy; n < W_MAX;) {
		t = strchr(s, ' ');
		if (t)
			*t = 0;
		words[n++] = !strcmp(s, "\"\"") ? exec_arg("") : s;
		if (!t)
			break;
		s = t + 1;
	}
	if (!l)
		n = 0;
	copy_in(wcopy, sizeof(wcopy), want);
	for (t = strtok_r(wcopy, " ", &s); t; t = strtok_r(NULL, " ", &s))
		exp[ne++] = t;
	/* the last word is the partial one */
	check_complete(words, n ? n - 1 : 0, n ? words[n - 1] : "", exp, ne);
}

/* show counters gpon offers exactly the groups the decoder has */
static void test_gpon_groups(void)
{
	const struct cli_node *n = cli_root.subs;
	int g;

	for (; n->name && strcmp(n->name, "show") != 0; n++)
		;
	for (n = n->subs; n && n->name && strcmp(n->name, "counters") != 0; n++)
		;
	CHECK(n && n->subs && !strcmp(n->subs[0].name, "gpon"));
	if (!n || !n->subs)
		return;
	for (g = 0; g < RT_GPON_NGROUPS; g++)
		CHECK_STR(n->subs[0].opts[g].name, rt_gpon_groups[g]);
	CHECK(n->subs[0].opts[g].name[0] == '-');
}

static void test_complete_edges(void)
{
	const char *got[CLI_WORDS_MAX];
	char *none[1] = { NULL };
	int n, i, j;

	/* nothing at all: every command, as after "odi " */
	n = complete(none, 0, got);
	for (i = 0, j = 0; cli_root.subs[i].name; i++)
		j += !(cli_root.subs[i].flags & CF_HIDDEN);
	CHECK(n == j);
	complete_is("", "show log set unset config import system probe version --version"
#ifdef ODI_DEBUG
			" debug-log debug-probe"
#endif
	);
	/* no trailing space: the word itself; with one: what follows it */
	complete_is("show", "show");
	complete_is("show ", "status system identity pon optics omci time dns counters");
	complete_is("s", "show set system");
	complete_is("config ", "diff apply confirm rollback save show keys");
	complete_is("config b", "");
	complete_is("clock ", "save"); /* typed in full, a hidden command's words are offered */
	complete_is("con", "config");
	complete_is("config", "config");
	/* abbreviated words before the cursor */
	complete_is("sh co ", "gpon lan pon --all --clear");
	complete_is("sh co l ", "--all --clear");
	complete_is("sh co --a ", "lan pon --clear");
	complete_is("sh co g ", "active ds-phy ds-plm ds-bw ds-gem ds-eth ds-omci us-phy us-dbr "
				"us-plm us-gem us-eth us-omci --all --clear");
	complete_is("sh co g us-p", "us-phy us-plm");
	complete_is("sh co g us-phy ", "--all --clear");
	complete_is("c sh p --r ", "--all");
	complete_is("se vl.mo ", "auto pvid");
	complete_is("se vl.mo p", "pvid");
	complete_is("se snmp.enable ", "true false");
	complete_is("se ", "identity. omci. vlan. host. management. ssh. switch. pon. snmp. log. "
			   "ntp. metrics. system.");
	complete_is("se omci.cu", "omci.custom.");
	complete_is("se omci.log", "omci.log omci.log_mask");
	complete_is("unset vlan.", "vlan.mode vlan.vid vlan.priority");
	/* nothing: unknown and ambiguous words, after a whole command, in a
	 * value, after a raw command */
	complete_is("bogus ", "");
	complete_is("s ", "");
	complete_is("sh x ", "");
	complete_is("version ", "");
	complete_is("import ", "");
	complete_is("show dns ", "");
	complete_is("config apply --confirm ", "");
	complete_is("config apply --confirm 5m ", "");
	complete_is("se vlan.vid ", "");
	complete_is("se no.such ", "");
	complete_is("flash ", "");
	complete_is("flash g", "");
	complete_is("config rollback ", "");
	/* exclusive options */
	complete_is("config diff ", "applied startup");
	complete_is("config diff applied ", "");
	complete_is("system firmware install ", "--manifest --commit");
	complete_is("system firmware install --commit ", "");
	complete_is("system firmware install --manifest m ", "");
	complete_is("system restore f ", "--force --confirm");
	complete_is("log -n 3 ", "-f");
	complete_is("zzz", "");
	/* a long line is fine */
	complete_is("sh co lan --all x x x x x x x x x ", "");

	/* the descriptions: a table's key count, the default value */
	{
		char *text = NULL,
		     *words[3] = { exec_arg("set"), exec_arg("vlan.mode"), exec_arg("") };
		size_t len = 0;
		FILE *o = open_memstream(&text, &len);

		if (o) {
			cli_complete(3, words, o);
			fclose(o);
			CHECK_STR(text, "auto\tthe default\npvid\n");
			free(text);
		}
		text = NULL;
		words[1] = exec_arg("vlan");
		o = open_memstream(&text, &len);
		if (o) {
			cli_complete(2, words, o);
			fclose(o);
			CHECK_STR(text, "vlan.\t3 keys\n");
			free(text);
		}
		/* a key's description: its help's first clause, asides left out */
		text = NULL;
		words[1] = exec_arg("identity.gpon_sn");
		o = open_memstream(&text, &len);
		if (o) {
			cli_complete(2, words, o);
			fclose(o);
			CHECK_STR(text, "identity.gpon_sn\tGPON serial, omci_app -s\n");
			free(text);
		}
		text = NULL;
		words[1] = exec_arg("snmp.rx");
		o = open_memstream(&text, &len);
		if (o) {
			cli_complete(2, words, o);
			fclose(o);
			CHECK_STR(text, "snmp.rx_power_low\toptical RX power below which "
					"rxPowerLow is raised\n");
			free(text);
		}
		text = NULL;
		words[1] = exec_arg("system.h");
		o = open_memstream(&text, &len);
		if (o) {
			cli_complete(2, words, o);
			fclose(o);
			CHECK_STR(text, "system.hostname\tthe stick's host name, one DNS label: "
					"shell prompts, syslog, SNMP sysName\n");
			free(text);
		}
		text = NULL;
		words[0] = exec_arg("config");
		words[1] = exec_arg("apply");
		o = open_memstream(&text, &len);
		if (o) {
			cli_complete(3, words, o);
			fclose(o);
			CHECK_STR(
			    text,
			    "--confirm\t<time>: roll back unless confirmed in time, 30s to 24h\n");
			free(text);
		}
	}
}

/* Whether word w is a hidden sub of the node words[0..n-1] (whole
 * names) lead to */
static int hidden_at(char *const *words, int n, const char *w)
{
	const struct cli_node *node = &cli_root;
	int i, j;

	for (i = 0; i <= n && node && node->subs; i++) {
		const char *name = i < n ? words[i] : w;

		for (j = 0; node->subs[j].name && strcmp(node->subs[j].name, name); j++)
			;
		if (!node->subs[j].name)
			return 0;
		if (i == n)
			return !!(node->subs[j].flags & CF_HIDDEN);
		node = &node->subs[j];
	}
	return 0;
}

/* Hidden words, all through the tree: offered at no prefix, a prefix
 * of none, and taken when typed in full. path[0..n-1]: whole words. */
static int hidden_checks;

/* NOLINTNEXTLINE(misc-no-recursion): the grammar is a tree */
static void check_hidden(const struct cli_node *node, char **path, int n)
{
	const char *got[CLI_WORDS_MAX];
	char pre[64], *out[W_MAX], err[1024], *words[W_MAX];
	int i, j, l, m;

	if (n + 1 >= W_MAX)
		return;
	for (j = 0; j < n; j++)
		words[j] = path[j];
	for (i = 0; node->subs && node->subs[i].name; i++) {
		const struct cli_node *c = &node->subs[i];

		if (c->flags & CF_HIDDEN) {
			for (l = 0; l <= (int)strlen(c->name); l++) {
				snprintf(pre, sizeof(pre), "%.*s", l, c->name);
				words[n] = pre;
				m = complete(words, n + 1, got);
				for (j = 0; j < m; j++)
					CHECK(strcmp(got[j], c->name));
				if (l && l < (int)strlen(c->name)) {
					/* a prefix is not the hidden word */
					err[0] = 0;
					CHECK(resolve(words, n + 1, out, err, sizeof(err)) != 0 ||
					      strcmp(out[n], c->name));
					CHECK(!strstr(err, c->name));
				}
				hidden_checks++;
			}
			words[n] = exec_arg(c->name);
			CHECK(resolve(words, n + 1, out, err, sizeof(err)) == 0 &&
			      !strcmp(out[n], c->name));
		}
		path[n] = exec_arg(c->name);
		check_hidden(c, path, n + 1);
	}
}

/* Every key's description: a plain phrase */
static void test_key_descriptions(void)
{
	int k;

	for (k = 0; k < reg_nkeys; k++) {
		char *text = NULL, *words[2] = { exec_arg("set"), exec_arg(reg_keys[k].path) };
		const char *d;
		size_t len = 0;
		FILE *o = open_memstream(&text, &len);

		if (!o)
			continue;
		cli_complete(2, words, o);
		fclose(o);
		d = text ? strchr(text, '\t') : NULL;
		CHECK(d && d[1] && d[1] != '\n' && d[1] != ' ');
		if (d && strpbrk(d, "()")) {
			CHECK(0);
			fprintf(stderr, "  %s: description \"%s\"\n", reg_keys[k].path, d + 1);
		}
		free(text);
	}
}

/* Every literal word of the usage text (so of docs/odi-reference.md) is
 * one completion offers where it stands, and every key is reachable
 * through the tables completion offers. */
static void test_reference_complete(void)
{
	const char *u = usage_text(), *nl, *got[CLI_WORDS_MAX];
	char line[512], *words[W_MAX] = { NULL }, *t, *s, *alt, *save, *save2;
	int lines = 0, k;

	if (!strncmp(u, "usage:\n", 7))
		u += 7;
	for (; *u; u = nl + 1) {
		char *dd, *q;
		int n = 0, path = 1, i, m;

		nl = strchr(u, '\n');
		snprintf(line, sizeof(line), "%.*s", (int)(nl - u), u);
		if ((dd = strstr(line + 2, "  ")))
			*dd = 0; /* the description */
		/* "a | b" is one word "a|b" */
		while ((q = strstr(line, " | "))) {
			q[0] = '|';
			memmove(q + 1, q + 3, strlen(q + 3) + 1);
		}
		t = strtok_r(line, " ", &save); /* "odi" */
		CHECK(t && !strcmp(t, "odi"));
		for (t = strtok_r(NULL, " ", &save); t; t = strtok_r(NULL, " ", &save)) {
			if (path && !strpbrk(t, "[]<>|.") && t[0] != '(') {
				words[n] = exec_arg("");
				m = complete(words, n + 1, got);
				for (i = 0; i < m && strcmp(got[i], t); i++)
					;
				CHECK(i < m || hidden_at(words, n, t));
				words[n++] = t;
				continue;
			}
			path = 0;
			if (n == 1 && !strcmp(words[0], "flash"))
				break; /* raw: its words are omci_app's */
			s = t;
			s += strspn(s, "[");
			s[strcspn(s, "]")] = 0;
			words[n] = exec_arg("");
			m = complete(words, n + 1, got);
			for (alt = strtok_r(s, "|", &save2); alt; alt = strtok_r(NULL, "|", &save2)) {
				if (alt[0] == '<' || alt[0] == '(' || strstr(alt, "..."))
					continue;
				for (i = 0; i < m && strcmp(got[i], alt); i++)
					;
				CHECK(i < m || hidden_at(words, n, alt));
				if (i == m && !hidden_at(words, n, alt))
					fprintf(stderr, "  usage word %s not completed\n", alt);
			}
		}
		lines++;
	}
	CHECK(lines >= 20);

	/* keys: down the tables from nothing */
	{
		char stack[64][128], *w[2] = { exec_arg("set"), NULL };
		int sp = 0, found = 0, i, m;

		stack[sp++][0] = 0;
		while (sp) {
			char cur[128];

			copy_in(cur, sizeof(cur), stack[--sp]);
			w[1] = cur;
			m = complete(w, 2, got);
			for (i = 0; i < m; i++) {
				size_t l = strlen(got[i]);

				if (got[i][l - 1] == '.') {
					CHECK(sp < 64);
					if (sp < 64)
						copy_in(stack[sp++], sizeof(stack[0]), got[i]);
				} else {
					CHECK(reg_find(got[i]) >= 0);
					found++;
				}
			}
		}
		k = found;
		CHECK(k == reg_nkeys);
	}
}

/* ---- every candidate is one the handlers take ---- */

static char sandbox[256];
static int runs;

/* odi words... in a child, against the fake backend in the sandbox: its
 * exit code (128 + signal if killed: a command that runs until stopped,
 * such as log -f, is killed after 2 s), its stderr in err. */
static int run_odi(char **words, int n, char *err, size_t cap)
{
	char ef[300], *argv[W_MAX + 2], odi[] = "odi";
	struct timespec ts = { 0, 2000000 };
	int st = 0, i, waited;
	pid_t pid;
	FILE *f;
	size_t r;

	snprintf(ef, sizeof(ef), "%s/stderr", sandbox);
	argv[0] = odi;
	for (i = 0; i < n; i++)
		argv[i + 1] = words[i];
	argv[n + 1] = NULL;
	fflush(stdout);
	fflush(stderr);
	runs++;
	pid = fork();
	if (pid == 0) {
		char p[300];

		snprintf(p, sizeof(p), "%s/cfg", sandbox);
		setenv("ODI_CONFIG_DIR", p, 1);
		snprintf(p, sizeof(p), "%s/run", sandbox);
		setenv("ODI_RUN_DIR", p, 1);
		snprintf(p, sizeof(p), "%s/root", sandbox);
		setenv("ODI_FAKE_ROOT", p, 1);
		snprintf(p, sizeof(p), "%s/baked_keys", sandbox);
		setenv("ODI_BAKED_KEYS", p, 1);
		snprintf(p, sizeof(p), "%s/log", sandbox);
		setenv("ODI_FAKE_LOG", p, 1);
		setenv("ODI_NO_TIMER", "1", 1);
		setenv("ODI_SSHD_DRYRUN", "1", 1);
		if (!freopen("/dev/null", "r", stdin) || !freopen("/dev/null", "w", stdout) ||
		    !freopen(ef, "w", stderr))
			_exit(99);
		unlock_run();
		odi_path_reset();
		fake_reset();
		_exit(odi_main(n + 1, argv)); /* no atexit, no leak check of the parent's heap */
	}
	CHECK(pid > 0);
	if (pid < 0)
		return -1;
	for (waited = 0; waitpid(pid, &st, WNOHANG) == 0; waited++) {
		if (waited == 1000) { /* 2 s */
			kill(pid, SIGKILL);
			waitpid(pid, &st, 0);
			break;
		}
		nanosleep(&ts, NULL);
	}
	err[0] = 0;
	if ((f = fopen(ef, "r"))) {
		r = fread(err, 1, cap - 1, f);
		err[r] = 0;
		fclose(f);
	}
	return WIFEXITED(st) ? WEXITSTATUS(st) : 128 + WTERMSIG(st);
}

static int taken(int rc, const char *err)
{
	return rc != 2 && !strstr(err, "usage:") && !strstr(err, "unknown key") &&
	       !strstr(err, "ambiguous") && !strstr(err, "type it in full");
}

/* A value for a free-form word a command cannot do without. */
static const char *sample(char **w, int n)
{
	static const char *const tab[][2] = {
		{ "--confirm", "5m" }, { "-n", "3" },      { "--passes", "1" },
		{ "--manifest", "x" }, { "flash", "all" },
	};
	static char def[256];
	size_t i;

	for (i = 0; i < sizeof(tab) / sizeof(tab[0]); i++)
		if (!strcmp(w[n - 1], tab[i][0]))
			return tab[i][1];
	if (n == 2 && !strcmp(w[0], "set") && reg_find(w[1]) >= 0) {
		const char *d = reg_keys[reg_find(w[1])].def;

		snprintf(def, sizeof(def), "%.*s",
			 d[0] == '"' ? (int)strlen(d) - 2 : (int)strlen(d), d + (d[0] == '"'));
		return def;
	}
	return NULL;
}

static void walk(char **w, int n, const char **peers, int npeers, const char *after);

/* w[0..n-1] then c: taken, or a prefix of a longer command; then on */
/* NOLINTNEXTLINE(misc-no-recursion): bounded by W_MAX words */
static void try_word(char **w, int n, char *c, const char **cands, int nc, int recurse)
{
	const char *got[CLI_WORDS_MAX], *s;
	char err[4096];
	int rc, m;

	w[n] = c;
	rc = run_odi(w, n + 1, err, sizeof(err));
	w[n + 1] = exec_arg("");
	m = complete(w, n + 2, got);
	if (taken(rc, err)) {
		CHECK(1);
	} else if (m > 0) {
		CHECK(1); /* needs one of the words completion offers next */
	} else if ((s = sample(w, n + 1))) {
		w[n + 1] = exec_arg(s);
		rc = run_odi(w, n + 2, err, sizeof(err));
		CHECK(taken(rc, err));
		if (!taken(rc, err))
			fprintf(stderr, "  odi ... %s %s -> %d: %s", c, s, rc, err);
		if (recurse && n + 3 < W_MAX)
			walk(w, n + 2, cands, nc, c);
		return;
	} else {
		CHECK(0);
		fprintf(stderr, "  odi ... %s (%d words) -> %d: %s", c, n + 1, rc, err);
	}
	if (recurse && n + 2 < W_MAX)
		walk(w, n + 1, cands, nc, c);
}

/* Run every candidate in this state; go on from each, taking options
 * (words also offered one state up) in sorted order only, so that each
 * set of them is walked once. */
/* NOLINTNEXTLINE(misc-no-recursion): bounded by W_MAX words */
static void walk(char **w, int n, const char **peers, int npeers, const char *after)
{
	const char *c[CLI_WORDS_MAX];
	char buf[CLI_WORDS_MAX][128];
	int m, i, j, peer;

	w[n] = exec_arg("");
	m = complete(w, n + 1, c);
	for (i = 0; i < m; i++)
		copy_in(buf[i], sizeof(buf[i]), c[i]);
	for (i = 0; i < m; i++) {
		size_t l = strlen(buf[i]);

		c[i] = buf[i];
		if (buf[i][l - 1] == '.')
			continue; /* a key table: its keys come below */
		for (peer = 0, j = 0; j < npeers && !peer; j++)
			peer = !strcmp(peers[j], buf[i]);
		try_word(w, n, buf[i], c, m, !peer || strcmp(buf[i], after) > 0);
	}
	/* keys: every one, through the tables */
	if (m && n == 1 && (!strcmp(w[0], "set") || !strcmp(w[0], "unset"))) {
		int k;

		for (k = 0; k < reg_nkeys; k++)
			try_word(w, n, exec_arg(reg_keys[k].path), NULL, 0, 1);
	}
}

static int rm_one(const char *path, const struct stat *st, int flag, struct FTW *ftw)
{
	(void)st;
	(void)flag;
	(void)ftw;
	return remove(path);
}

static void test_parse_all(void)
{
	char *w[W_MAX + 2] = { NULL }, p[300];
	const char *t = getenv("TMPDIR");

	snprintf(sandbox, sizeof(sandbox), "%s/odi-unit-cli-XXXXXX", t && *t ? t : ".");
	CHECK(mkdtemp(sandbox) != NULL);
	snprintf(p, sizeof(p), "%s/cfg", sandbox);
	CHECK(mkdir(p, 0700) == 0);
	snprintf(p, sizeof(p), "%s/root", sandbox);
	CHECK(mkdir(p, 0700) == 0);
	walk(w, 0, NULL, 0, "");
	printf("cli: %d commands run, every completed word taken\n", runs);
	nftw(sandbox, rm_one, 16, FTW_DEPTH | FTW_PHYS);
}

void test_cli(void)
{
	test_commands();
	test_keys();
	test_examples();
	test_complete_keys();
	test_complete_values();
	test_gpon_groups();
	test_complete_edges();
	test_key_descriptions();
	{
		char *path[W_MAX];

		check_hidden(&cli_root, path, 0);
		CHECK(hidden_checks > 0);
	}
	printf("cli: %d completion checks, %d of hidden words\n", complete_checks, hidden_checks);
	test_reference_complete();
	test_parse_all();
}
