/* odi's command grammar: every command, subcommand and option, in one
 * table. main.c's usage text (and so docs/odi-reference.md), the
 * abbreviation of words (cli_resolve) and Tab completion (odi __complete)
 * all come from it; config keys and their values come from the registry
 * (reg.c). docs/odi-cli.md, "Shorthand and completion". */
#ifndef ODI_CLI_H
#define ODI_CLI_H

#include <stddef.h>
#include <stdio.h>

/* The most words a node, or the registry, may have (a unit test checks) */
#define CLI_WORDS_MAX 256

/* Word flags */
#define CF_FULL 0x1 /* never abbreviated: destructive or internal, typed in full */
#define CF_RAW 0x2  /* the words after it pass through untouched (the flash shim) */
#define CF_HIDDEN \
	0x4 /* run only by the image (init, the daemon, omci_app): never offered \
		       * by completion, never a prefix's match; taken when typed in full */

/* What a node takes after its subcommands and options */
enum cli_arg {
	CA_NONE = 0,
	CA_FREE,   /* free-form words (file, name, text): never expanded or completed */
	CA_KEY,    /* a config key (odi unset) */
	CA_KEYVAL, /* a config key, then its value(s) (odi set) */
};

/* An option: a word in any order after its node. Options in the same
 * nonzero group exclude each other. */
struct cli_opt {
	const char *name;
	const char *arg; /* the placeholder of the value it takes, or NULL */
	const char *help;
	unsigned char flags, group;
};

struct cli_node {
	const char *name;
	const char *help;
	const struct cli_node *subs; /* until a NULL name; NULL: none */
	const struct cli_opt *opts;  /* until a NULL name; NULL: none */
	unsigned char flags, arg;
	const char *usage; /* top-level commands: their usage lines */
};

/* The root: its subs are odi's commands. */
extern const struct cli_node cli_root;

/* Errors cli_pick and cli_key return */
enum { CLI_NONE = -1, CLI_AMBIG = -2, CLI_INFULL = -3 };

/* Word w among n names (flags[i]: CF_*, or NULL for none): the index of
 * the exact match, else of the one name it is a prefix of. A word that
 * starts with '-' only matches names that do, and the others likewise; a
 * word of dashes alone is never a prefix. CF_FULL names match only in
 * full; CF_HIDDEN ones too, and no prefix error names them. CLI_NONE: no match; CLI_AMBIG: several (err lists them,
 * sorted); CLI_INFULL: it abbreviates only CF_FULL names (err says so). */
int cli_pick(const char *w, const char *const *names, const unsigned char *flags, int n, char *err,
	     size_t cap);

/* Config key w: a full path, or dotted segments each a prefix of the
 * key's (vl.mo: vlan.mode), the last one possibly short of the key's
 * end (system.safe: system.safe_mode.boots). A segment equal to a key's
 * wins over longer ones. The key's index, CLI_NONE or CLI_AMBIG (err
 * lists the keys). */
int cli_key(const char *w, char *err, size_t cap);

/* Expand the abbreviated words of odi's argv[1..] (argc words at argv)
 * in place; expansions are copied into buf. 0, or -1 with err set (an
 * ambiguous word, or one that must be typed in full). Words it does not
 * know are left for the command to reject. */
int cli_resolve(int argc, char **argv, char *buf, size_t cap, char *err, size_t ecap);

/* odi __complete: the candidates for the last of the argc words (the
 * partial one; none: an empty one), one per line: the word, then a tab
 * and a description if it has one. A candidate ending in '.' is a key
 * table: no space goes after it. Prints nothing when nothing fits. */
void cli_complete(int argc, char *const *argv, FILE *o);

#endif
