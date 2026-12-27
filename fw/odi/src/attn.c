/* The one list of what is not simply fine; see attn.h. */
#include "attn.h"

#include <errno.h>
#include <stdarg.h>
#include <string.h>

#include "attnd.h"
#include "ctl.h"
#include "log.h"
#include "safe.h"
#include "util.h"

#ifndef ODI_VERSION
#define ODI_VERSION "dev"
#endif

/* The label of a line, most urgent first (the login message's order). */
enum { L_SAFE, L_FAULT, L_REQUIRED, L_TRIAL, L_ADVISED, L_PENDING, L_N };
static const char *const labels[L_N] = { "SAFE MODE", "FAULT",          "REBOOT REQUIRED",
					 "TRIAL",     "REBOOT ADVISED", "REBOOT PENDING" };

static const struct {
	const char *name, *label;
	uint8_t num;    /* ymodEventReason: never renumbered */
	uint8_t kind;   /* L_* */
	uint8_t reboot;
	uint8_t sev;
	uint8_t quiet;  /* repeats every AT_QUIET s */
	uint8_t renew;  /* another text is another report */
	uint8_t own;
} at_tab[AT_N] = {
	[AT_CONFIG] = { "config", "config", 1, L_PENDING, 1, LS_NOTICE, 1, 1, 0 },
	[AT_IMAGE] = { "image", "image", 2, L_PENDING, 1, LS_NOTICE, 1, 1, 0 },
	[AT_OLDVLAN] = { "oldVlan", "old_vlan", 3, L_ADVISED, 1, LS_NOTICE, 1, 1, 0 },
	[AT_VLAN] = { "vlan", "vlan", 4, L_REQUIRED, 1, LS_ERR, 0, 1, 0 },
	[AT_INIT] = { "init", "init", 5, L_REQUIRED, 1, LS_ERR, 0, 0, 0 },
	[AT_MGMTTRAP] = { "mgmtTrap", "mgmt_trap", 6, L_REQUIRED, 1, LS_ERR, 0, 0, 0 },
	[AT_SAFE] = { "safeMode", "safe_mode", 7, L_SAFE, 1, LS_ERR, 0, 0, 0 },
	[AT_TRIAL] = { "trial", "trial", 16, L_TRIAL, 0, LS_NOTICE, 1, 0, 0 },
	[AT_TRIALFAIL] = { "trialFailed", "trial_failed", 17, L_TRIAL, 0, LS_WARNING, 1, 0, 0 },
	[AT_CONFIRM] = { "unconfirmed", "unconfirmed", 18, L_TRIAL, 0, LS_NOTICE, 0, 0, 0 },
	[AT_CFGFS] = { "configPartition", "config_partition", 19, L_FAULT, 0, LS_ERR, 0, 0, 0 },
	[AT_CFGFILE] = { "configFile", "config_file", 20, L_FAULT, 0, LS_ERR, 0, 0, 0 },
	[AT_NEXTCFG] = { "nextConfig", "next_config", 21, L_FAULT, 0, LS_ERR, 0, 0, 0 },
	[AT_CLOCK] = { "clock", "clock", 22, L_FAULT, 0, LS_WARNING, 0, 0, 0 },
	[AT_LOGTARGET] = { "logTarget", "log_target", 23, L_FAULT, 0, LS_WARNING, 0, 0, 0 },
	[AT_BR0PORT] = { "br0Port", "br0_port", 24, L_FAULT, 0, LS_ERR, 0, 0, 0 },
	[AT_RULES] = { "rulesUnread", "rules_unread", 25, L_FAULT, 0, LS_WARNING, 0, 0, 0 },
	[AT_SNMPPORT] = { "snmpPort", "snmp_port", 26, L_FAULT, 0, LS_ERR, 0, 0, 0 },
	[AT_METRICSPORT] = { "metricsPort", "metrics_port", 27, L_FAULT, 0, LS_ERR, 0, 0, 0 },
	[AT_NOID] = { "noIdentity", "no_identity", 35, L_FAULT, 0, LS_ERR, 0, 0, 0 },
	[AT_MGMTRULE] = { "mgmtRule", "mgmt_rule", 36, L_FAULT, 0, LS_ERR, 0, 0, 0 },
	[AT_RECEIVER] = { "trapReceiver", "trap_receiver", 28, L_FAULT, 0, LS_WARNING, 0, 0, 1 },
	[AT_PON] = { "gponDown", "gpon_down", 29, L_FAULT, 0, LS_CRIT, 0, 0, 1 },
	[AT_ALARM] = { "alarm", "alarm", 30, L_FAULT, 0, LS_ERR, 0, 0, 1 },
	[AT_OMCI] = { "omciApp", "omci_app", 31, L_FAULT, 0, LS_CRIT, 0, 0, 1 },
	[AT_RXLOW] = { "rxPowerLow", "rx_power_low", 32, L_FAULT, 0, LS_ERR, 0, 0, 1 },
	[AT_VLANFAULT] = { "vlanFault", "vlan_fault", 33, L_FAULT, 0, LS_ERR, 0, 0, 1 },
	[AT_HOSTLINK] = { "hostLink", "host_link", 34, L_FAULT, 0, LS_CRIT, 0, 0, 1 },
};

static struct item {
	int8_t known;        /* at_set was told */
	uint8_t on;
	uint8_t said;        /* its event was raised */
	uint8_t anew;        /* another text since */
	uint32_t repeats;
	long long since, sent;
	char text[AT_TEXT];
} items[AT_N];

const char *at_name(int id)
{
	return at_tab[id].name;
}

const char *at_label(int id)
{
	return at_tab[id].label;
}

const char *at_title(int id)
{
	return labels[at_tab[id].kind == L_SAFE ? L_REQUIRED : at_tab[id].kind];
}

int at_num(int id)
{
	return at_tab[id].num;
}

int at_reboot(int id)
{
	return at_tab[id].reboot;
}

int at_sev(int id)
{
	return at_tab[id].sev;
}

const char *at_need(int id)
{
	if (!at_tab[id].reboot)
		return "";
	return at_tab[id].kind == L_ADVISED   ? "advised"
	       : at_tab[id].kind == L_PENDING ? "pending"
					      : "required";
}

int at_on(int id)
{
	return items[id].known ? items[id].on : -1;
}

const char *at_text(int id)
{
	return items[id].text;
}

void at_reset(void)
{
	memset(items, 0, sizeof(items));
}

void at_set(int id, int on, const char *fmt, ...)
{
	struct item *t = &items[id];
	char b[AT_TEXT];
	va_list ap;

	if (on < 0)
		return;
	t->known = 1;
	if (!on) {
		t->on = 0; /* the text stays: the clearing event may name it */
		return;
	}
	va_start(ap, fmt);
	vsnprintf(b, sizeof(b), fmt, ap);
	va_end(ap);
	if (!t->on) {
		t->on = 1;
		t->since = mono_now();
	} else if (strcmp(t->text, b) && at_tab[id].renew) {
		t->anew = 1;
	}
	memcpy(t->text, b, sizeof(b));
}

void at_since(int id, long long since)
{
	items[id].since = since;
}

static int add(struct ev *out, int n, int max, int trap, int id, uint32_t repeat, long long after)
{
	if (n < max) {
		out[n].trap = (uint8_t)trap;
		out[n].arg = (uint8_t)id;
		out[n].repeat = repeat;
		out[n++].after = after;
	}
	return n;
}

int at_events(long long now, unsigned repeat, struct ev *out, int n, int max)
{
	int id;

	for (id = 0; id < AT_N; id++) {
		struct item *t = &items[id];
		int up = at_tab[id].reboot ? TRAP_REBOOT : TRAP_PROBLEM;
		long long every = at_tab[id].quiet ? AT_QUIET : (long long)repeat;

		if (at_tab[id].own)
			continue;
		if (t->on && (!t->said || t->anew)) {
			n = add(out, n, max, up, id, 0, 0);
			t->said = 1;
			t->repeats = 0;
			t->sent = now;
		} else if (t->on && repeat && now - t->sent >= every) {
			n = add(out, n, max, up, id, ++t->repeats, 0);
			t->sent = now;
		} else if (!t->on && t->said) {
			n = add(out, n, max, up + 1, id, 0, now - t->since);
			t->said = 0;
		}
		t->anew = 0;
	}
	return n;
}

int at_reboot_state(void)
{
	int id, r = 0;

	for (id = 0; id < AT_N; id++) {
		if (!at_tab[id].reboot)
			continue;
		if (items[id].on)
			r = at_tab[id].kind == L_SAFE || at_tab[id].kind == L_REQUIRED ? 2
			    : r < 1                                                    ? 1
										       : r;
		else if (!items[id].known && r == 0)
			r = -1;
	}
	return r;
}

void at_list(int reboot, char *b, size_t cap)
{
	size_t o = 0;
	int id;

	b[0] = 0;
	for (id = 0; id < AT_N && o < cap; id++) {
		int w;

		if (!items[id].on || at_tab[id].reboot != reboot)
			continue;
		w = snprintf(b + o, cap - o, "%s%s: %s", o ? "; " : "", at_tab[id].name,
			     items[id].text);
		o += w < 0 ? 0 : (size_t)w;
	}
	if (o >= cap && cap > 4)
		memcpy(b + cap - 4, "...", 4);
}

void fmt_dur(long long s, char *b, size_t cap)
{
	if (s < 0)
		s = 0;
	if (s < 60)
		snprintf(b, cap, "%llds", s);
	else if (s < 3600)
		snprintf(b, cap, "%lldm", s / 60);
	else if (s < 86400)
		snprintf(b, cap, "%lldh %lldm", s / 3600, s / 60 % 60);
	else
		snprintf(b, cap, "%lldd %lldh", s / 86400, s / 3600 % 24);
}

/* ---- the run file ----
 * "t <now>", "pon <state> <prev> <first> <since>", "rx <ok> <cdBm>",
 * "tx <ok> <cdBm>" (not from an older odi), "vlan <text>", then
 * "i <item> <since> <text>" for each item that is on. */

#define FILE_MAX ((AT_TEXT + 32) * AT_N + 256)

void at_publish(const struct at_head *h, long long now)
{
	static char last[FILE_MAX], b[FILE_MAX];
	static long long wrote = -1;
	size_t o = 0;
	int id, t;

	o += (size_t)snprintf(b, sizeof(b), "pon %d %d %d %lld\nrx %d %d\ntx %d %d\nvlan %s\n",
			      h->pon, h->prev, h->first, h->since, h->rx_ok, h->rx_cdbm, h->tx_ok,
			      h->tx_cdbm, h->vlan);
	for (id = 0; id < AT_N; id++)
		if (items[id].on)
			o += (size_t)snprintf(b + o, sizeof(b) - o, "i %d %lld %s\n", id,
					      items[id].since, items[id].text);
	if (wrote >= 0 && now >= wrote && now - wrote < AT_PUBLISH && !strcmp(b, last))
		return;
	t = snprintf(b + o, sizeof(b) - o, "t %lld\n", now);
	if (atomic_write(odi_path(P_ATTN), b, o + (size_t)t) < 0)
		return; /* last and wrote are the file's: the next pass tries again */
	b[o] = 0;
	memcpy(last, b, o + 1);
	wrote = now;
}

int at_load(struct at_head *h, long long now)
{
	char line[AT_TEXT + 40];
	long long t = -1;
	FILE *f;

	memset(h, 0, sizeof(*h));
	at_reset();
	if (!daemon_pid() || !(f = fopen(odi_path(P_ATTN), "r")))
		return 1;
	while (fgets(line, sizeof(line), f)) {
		int id, n = 0;
		long long since;

		line[strcspn(line, "\n")] = 0;
		if (!strncmp(line, "vlan ", 5))
			snprintf(h->vlan, sizeof(h->vlan), "%.39s", line + 5);
		else if (!strncmp(line, "t ", 2))
			t = str_num(line + 2, -1, 1LL << 60);
		/* NOLINTNEXTLINE(cert-err34-c): odi's own file, and each value is checked */
		else if (sscanf(line, "pon %d %d %d %lld", &h->pon, &h->prev, &h->first,
				&h->since) == 4 ||
			 /* NOLINTNEXTLINE(cert-err34-c) */
			 sscanf(line, "rx %d %d", &h->rx_ok, &h->rx_cdbm) == 2 ||
			 /* NOLINTNEXTLINE(cert-err34-c) */
			 sscanf(line, "tx %d %d", &h->tx_ok, &h->tx_cdbm) == 2)
			continue;
		/* NOLINTNEXTLINE(cert-err34-c) */
		else if (sscanf(line, "i %d %lld %n", &id, &since, &n) == 2 && n && id >= 0 &&
			 id < AT_N) {
			items[id].known = 1;
			items[id].on = 1;
			items[id].since = since;
			snprintf(items[id].text, sizeof(items[id].text), "%.319s", line + n);
		}
	}
	fclose(f);
	return t < 0 || now < t || now - t > AT_STALE ? 2 : 0;
}

/* ---- text for people ---- */

/* Printable ASCII only: a name from the config or a reply must not reach
 * the terminal as a control sequence. */
static int clean(char c)
{
	return c >= 0x20 && c < 0x7f ? c : '?';
}

#define LABEL_W 16

/* s after its label, broken at spaces to cols, the rest under it. */
static void wrapped(FILE *out, const char *s, int cols)
{
	int width = cols - LABEL_W, col = 0;

	while (*s) {
		int w = (int)strcspn(s, " "), k;

		if (col && col + 1 + w > width) {
			fprintf(out, "\n%*s", LABEL_W, "");
			col = 0;
		}
		if (col) {
			fputc(' ', out);
			col++;
		}
		for (k = 0; k < w; k++)
			fputc(clean(s[k]), out);
		col += w;
		s += w;
		while (*s == ' ')
			s++;
	}
	fputc('\n', out);
}

/* The item's text, with how long a fault has lasted. */
static void item_text(int id, long long now, char *b, size_t cap)
{
	char d[24];

	if (at_tab[id].kind != L_FAULT) {
		snprintf(b, cap, "%s", items[id].text);
		return;
	}
	fmt_dur(now - items[id].since, d, sizeof(d));
	snprintf(b, cap, "%s (for %s)", items[id].text, d);
}

void at_show(const struct hw_ro *h, FILE *out)
{
	static const char *const names[L_N] = { "safe mode", "fault",  "reboot",
						"trial",     "reboot", "reboot" };
	long long now = mono_now();
	struct at_head head;
	char b[AT_TEXT + 40];
	int l, id, r = at_load(&head, now);
	const char *p;

	if (r) {
		fprintf(out, "%-12s%s\n", "fault",
			r == 1 ? "odi daemon is not running: no monitoring, log or traps"
			       : "odi daemon does not update its state: it hangs or is stopped");
		return;
	}
	attnd_banks(h);
	for (l = 0; l < L_N; l++)
		for (id = 0; id < AT_N; id++) {
			if (!items[id].on || at_tab[id].kind != l || id == AT_CONFIG)
				continue;
			item_text(id, now, b, sizeof(b));
			fprintf(out, "%-12s%s%s", names[l], at_need(id), *at_need(id) ? ": " : "");
			for (p = b; *p; p++)
				fputc(clean(*p), out);
			fputc('\n', out);
		}
}

#define LOGO_N 6
#define LOGO_W 41 /* the column of what stands beside it */
/* clang-format off */
static const char *const logo[LOGO_N] = {
	"                  __  ___          __",
	"    ----   __  __/  |/  /___  ____/ /",
	"   -----  / / / / /|_/ / __ \\/ __  /",
	"  -----  / /_/ / /  / / /_/ / /_/ /",
	" ----    \\__, /_/  /_/\\____/\\__,_/",
	"        /____/",
};
/* clang-format on */
static const uint8_t fade[LOGO_N] = { 51, 45, 39, 33, 27, 27 };

static int ends_with(const char *s, const char *end)
{
	size_t n = strlen(s), m = strlen(end);

	return n >= m && !strcmp(s + n - m, end);
}

static void put_label(FILE *out, int l, int color)
{
	if (color)
		fprintf(out, "\033[%dm", l == L_SAFE || l == L_FAULT || l == L_REQUIRED ? 31 : 33);
	fputs(labels[l], out);
	if (color)
		fputs("\033[0m", out);
	fprintf(out, "%*s", LABEL_W - (int)strlen(labels[l]), "");
}

/* A power's value in dBm, or why there is none. */
static void power(int ok, int cdbm, char *b, size_t cap)
{
	int a = (cdbm < 0 ? -cdbm : cdbm) / 10;

	if (ok == 1)
		snprintf(b, cap, "%s%d.%d", cdbm < 0 && a ? "-" : "", a / 10, a % 10);
	else
		snprintf(b, cap, "%s", ok ? "no light" : "not read");
}

/* "rx/tx -21.6 / 2.6 dBm"; the unit goes with the last value. */
static void rxtx(const struct at_head *h, char *b, size_t cap)
{
	char rx[16], tx[16];

	power(h->rx_ok, h->rx_cdbm, rx, sizeof(rx));
	power(h->tx_ok, h->tx_cdbm, tx, sizeof(tx));
	if (h->rx_ok != 1 && h->tx_ok == h->rx_ok)
		snprintf(b, cap, "rx/tx %s", rx);
	else
		snprintf(b, cap, "rx/tx %s%s / %s%s", rx,
			 h->rx_ok == 1 && h->tx_ok != 1 ? " dBm" : "", tx,
			 h->tx_ok == 1 ? " dBm" : "");
}

void at_motd(const struct hw_ro *hw, FILE *out, int cols, const char *term, long long now)
{
	char side[LOGO_N][AT_TEXT], b[AT_TEXT + 40], d[24];
	struct at_head h;
	int color = term && *term && strcmp(term, "dumb"), k, l, id, r = at_load(&h, now);
	int wide = !cols || cols >= 80, width = !cols || cols > 80 ? 80 : cols < 40 ? 40 : cols;
	const char *p, *s;

	memset(side, 0, sizeof(side));
	snprintf(side[0], sizeof(side[0]), "yMod  %s", ODI_VERSION);
	/* what the image was built for (model.conf), not read from the stick */
	snprintf(side[1], sizeof(side[1]), "model %s", ODI_MODEL_NAME);
	if (r) {
		snprintf(side[2], sizeof(side[2]), "state unknown");
	} else {
		fmt_dur(now - h.since, d, sizeof(d));
		if (!h.pon)
			snprintf(side[2], sizeof(side[2]), "pon   not read");
		else if (h.prev)
			snprintf(side[2], sizeof(side[2]), "pon   O%d for %s, was O%d", h.pon, d,
				 h.prev);
		else
			snprintf(side[2], sizeof(side[2]), "pon   O%d for %s%s", h.pon,
				 h.first ? "at least " : "", d);
		rxtx(&h, side[3], sizeof(side[3]));
		snprintf(side[4], sizeof(side[4]), "vlan  %.38s", h.vlan);
	}
	for (k = 0; k < LOGO_N; k++) {
		/* the logo's first row is only underscores, low in the line: beside
		 * it the text starts one row down, level with what the eye sees */
		s = !wide ? side[k] : k ? side[k - 1] : "";
		if (!wide && !*s)
			continue;
		if (wide) {
			if (color && ends_with(term, "256color"))
				fprintf(out, "\033[38;5;%dm", fade[k]);
			else if (color)
				fputs("\033[36m", out);
			fputs(logo[k], out);
			if (color)
				fputs("\033[0m", out);
			if (*s)
				fprintf(out, "%*s", LOGO_W - (int)strlen(logo[k]), "");
		}
		/* within 80 columns, or the terminal's */
		for (p = s; *p && p - s < (wide ? 80 - LOGO_W : width); p++)
			fputc(clean(*p), out);
		fputc('\n', out);
	}
	fputc('\n', out);
	if (r) {
		put_label(out, L_FAULT, color);
		wrapped(out,
			r == 1 ? "odi daemon is not running: no monitoring, log or traps"
			       : "odi daemon does not update its state: it hangs or is stopped; no "
				 "monitoring, log or traps",
			width);
		if (safe_active(NULL, 0)) {
			put_label(out, L_SAFE, color);
			wrapped(out,
				"odi.toml is not in use; leave it: odi system safe-mode off, "
				"then reboot",
				width);
		}
		return;
	}
	if (hw)
		attnd_banks(hw);
	k = 0;
	for (l = 0; l < L_N; l++)
		for (id = 0; id < AT_N; id++) {
			if (!items[id].on || at_tab[id].kind != l)
				continue;
			put_label(out, l, color);
			item_text(id, now, b, sizeof(b));
			wrapped(out, b, width);
			k++;
		}
	if (k)
		fputc('\n', out);
}
