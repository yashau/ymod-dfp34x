/* What is not simply fine, or waits for a reboot: one list, which the
 * log, the traps, SNMP (ymodRebootState, ymodRebootReasons, ymodProblems),
 * /metrics, `odi show status` and the SSH login message all read, so
 * they cannot disagree.
 *
 * odi daemon keeps it. Whoever knows a state calls at_set() for it, as
 * often as it likes; an unchanged state says nothing. at_events() turns
 * the changes into events, with the repeats: every snmp.trap_repeat s for
 * a fault or a reboot that is required, once in AT_QUIET s for the rest.
 * Items with an event of their own (at_tab, own) have none here.
 * at_publish() writes the list to a run file (P_ATTN) for the commands:
 * key names, never values. docs/monitoring.md, "Events". */
#ifndef ODI_ATTN_H
#define ODI_ATTN_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include "events.h"

/* The items; at_tab gives each its name and its number in the MIB. */
enum {
	/* reboot: what a reboot is needed for */
	AT_CONFIG,     /* reboot-class keys wait */
	AT_IMAGE,      /* a bank is armed for a trial boot */
	AT_OLDVLAN,    /* the OLT moved the service; the old VLAN stays */
	AT_VLAN,       /* the OLT's VID did not take effect (PH_STOP) */
	AT_INIT,       /* odi init steps that failed */
	AT_MGMTTRAP,   /* the management trap is gone; no longer added again */
	AT_SAFE,       /* safe mode */
	/* problems */
	AT_TRIAL,      /* the running bank is not committed */
	AT_TRIALFAIL,  /* a trial went back to this bank */
	AT_CONFIRM,    /* config apply --confirm waits */
	AT_CFGFS,      /* the config partition did not mount */
	AT_CFGFILE,    /* odi.toml was not usable at boot */
	AT_NEXTCFG,    /* odi.toml is not usable now: the next boot */
	AT_CLOCK,      /* no NTP sync */
	AT_LOGTARGET,  /* a syslog target cannot be sent to */
	AT_BR0PORT,    /* br0 has no port */
	AT_RULES,      /* the OLT's VLAN rules cannot be read */
	AT_SNMPPORT,   /* the agent's port does not open */
	AT_METRICSPORT,
	AT_NOID,       /* no identity.gpon_sn at boot: no omci_app */
	AT_MGMTRULE,   /* the switch refuses a rule for management; tried again */
	/* problems with an event of their own */
	AT_RECEIVER,
	AT_PON,
	AT_ALARM,
	AT_OMCI,
	AT_RXLOW,
	AT_VLANFAULT,
	AT_HOSTLINK,
	AT_N
};

#define AT_TEXT 320        /* a text's size, its NUL included */
#define AT_QUIET 86400     /* s: the repeat of what can last by choice */
#define AT_PUBLISH 10      /* s: at least this often, so that */
#define AT_STALE 60        /* s: a list older than this is not believed */

/* Item id's state: on 1 or 0; < 0 not known (nothing changes, and a
 * state never known is not claimed). fmt: what is so, its cause, its
 * effect, and what odi does or needs, to be read alone; no secrets. */
void at_set(int id, int on, const char *fmt, ...) __attribute__((format(printf, 3, 4)));
/* The same, for a state that holds since a known time (monotonic s). */
void at_since(int id, long long since);
/* 1 on, 0 not, -1 not known. */
int at_on(int id);
const char *at_text(int id);
void at_reset(void);

/* The items' names (SD and SNMP: "oldVlan"; metrics: "old_vlan"). */
const char *at_name(int id);
const char *at_label(int id);  /* ymod_reboot's, ymod_problem's reason */
int at_num(int id);            /* ymodEventReason */
const char *at_title(int id);  /* FAULT, TRIAL, REBOOT REQUIRED... */
const char *at_need(int id);   /* required, advised, pending; "" a problem */
int at_reboot(int id);         /* a reason for a reboot */
int at_sev(int id);            /* LS_*, of its event */

/* The events for the changes since the last call, and the repeats due
 * (repeat s; 0 never): TRAP_REBOOT.. with arg the item. */
int at_events(long long now, unsigned repeat, struct ev *out, int n, int max);

/* ymodRebootState: 0 no, 1 yes (pending or advised), 2 required; -1 not
 * known. */
int at_reboot_state(void);
/* "config: ...; image: ..." of the reboot reasons (reboot 1) or the
 * problems (0); cut to cap - 1 bytes, "..." at the end then. */
void at_list(int reboot, char *b, size_t cap);

/* The run file. head: what the login message shows beside the logo. */
struct at_head {
	int pon, prev;      /* the O-state, and the one before (0 none seen) */
	int first;          /* pon was so at the daemon's first look */
	long long since;
	int rx_ok, rx_cdbm; /* rx_ok 0 not read, 1 read, 2 no light */
	int tx_ok, tx_cdbm; /* the same */
	char vlan[40];
};
void at_publish(const struct at_head *h, long long now);
/* What the run file says: 0 fresh, 1 no odi daemon, 2 too old. */
int at_load(struct at_head *h, long long now);

/* `odi show status`' lines, but for AT_CONFIG: show_reboot_line works it
 * out anew, right also in the second after an apply; the banks' items are
 * read anew from h (attnd_banks). When the list is not there or not fresh, a
 * line says so. */
void at_show(const struct hw_ro *h, FILE *out);
/* `odi __motd`, the SSH login message. cols: the terminal's width, 0 not
 * known. term: TERM when colours are wanted, else NULL. hw: where to read the
 * banks' items anew, NULL: the list has them right. */
void at_motd(const struct hw_ro *hw, FILE *out, int cols, const char *term, long long now);

/* "45s", "12m", "3h 5m", "3d 4h". */
void fmt_dur(long long s, char *b, size_t cap);

#endif
