/* vlan.mode = pvid with vlan.vid = 0: the VID from the OLT's own rule.
 *
 * In pvid mode omci_app's manual PVID (libomci_mib's PrivateVlanCfg row:
 * -iot_vt 1 -iot_vm 1 -iot_vid V at start) rewrites the LAN port's
 * bidirectional rule whose filter C-VID is V into "untagged in, add C
 * V" (omci_UpdateTrafficRuleByManual, 0x27d38: ManualTagVid at +4 of
 * the row against the rule's filter C-VID, 0x27dcc..0x27dd4). The row is
 * read at every rule build (omci_GetPrivateVlanCfgObj, 0x27d58). A rule
 * whose filter C-VID is not V is dropped (the function fails, and each
 * of its five callers frees the rule: 0x2edbc and the like), so a V
 * the OLT no longer uses leaves the LAN port with no rule at all.
 *
 * With the manual PVID off (type 0, as vlan.mode auto starts it) the
 * rules are built as the OLT gives them, and with the ME 171 attach
 * patch the LAN port's rule is the ANI side's VLAN filter (ME 84): a
 * tagged rule whose filter C-VID is exactly what the rewrite compares,
 * the OLT's PON VID. The daemon reads it from /proc/omci/l2 (l2hint.h).
 *
 * The manual PVID changes live: `omcicli set iotvlancfg` is command 20
 * (omcicli 0x403480) with type, mode, priority and VID at bytes 227,
 * 228, 229 and 230 of the 240-byte message (0x4034ac..0x403540), which
 * omci_app hands to OMCI_IotVlanCfgSet_Cmd (omci_app 0x40b0a8; libomci_mib
 * 0x3186c: MIB_Set, then OMCI_MeOperCfg); mib_PrivateVlanCfg's
 * PrivateVlanCfgDrvCfg (0x24b0) sees the row changed (memcmp, 0x2524)
 * and calls MIB_TreeConnUpdate on every MAC bridge (0x25d8), the
 * rebuild every OLT provisioning step runs. odi sends that message
 * itself (omci_iotvlan_msg).
 *
 * At boot omci_app starts with vlan.vid, else the VID last seen
 * (odi.pvid on the config partition), else with the manual PVID off.
 * In O5, after each scan of the rules:
 *   - the manual rule for the VID is there: the OLT agrees;
 *   - it is missing in PV_MISSING scans in a row: one learning cycle,
 *     at most every PV_CYCLE s: the manual PVID off, a scan PV_SETTLE s
 *     later, then the VID the OLT's rule gives (vlan.vid = 0; kept in
 *     odi.pvid, written only when it changes) or vlan.vid again
 *     (pinned: a mismatch is an event), and a scan to confirm it;
 *   - a VID that does not take effect is an event, and no further
 *     change is made this boot (it is used from the next one);
 *   - no rule, rules with several VIDs, or a VID that is
 *     management.vlan or reserved: an event, and the last known VID stays.
 *   - a learning cycle that is due but must wait (PV_CYCLE, or a trial)
 *     is an event at once: only the cycle waits;
 *   - a scan whose dump was not read whole says nothing: it counts for no
 *     missing rule and starts nothing. One in a learning cycle puts the
 *     known VID back; one that should check a VID leaves that to the next.
 * A mismatch, no usable VID, a VID that did not take effect and a cycle
 * that waits are faults: they hold (and are repeated) until the manual rule is there. A
 * VID learned in place of another is said again once its rule is there.
 * Nothing changes during a trial-guard window or a MAC trial. vlan.mode
 * auto keeps its single translation's PON VID in odi.pvid, so a switch
 * to pvid starts with it. */
#ifndef ODI_PVID_H
#define ODI_PVID_H

#include <stdio.h>

#include "cfg.h"
#include "l2hint.h"

#define PV_SETTLE 10 /* s from a change to the scan that checks it */
#define PV_CYCLE 600 /* s: at most one learning cycle in this time */
#define PV_MISSING 2 /* scans in a row without the manual rule */

/* What a scan of the LAN port's upstream rules says. */
enum {
	PVS_MANUAL,  /* the manual rule for the VID in use */
	PVS_MISSING, /* manual PVID on, its rule not there */
	PVS_ONE,     /* manual PVID off: one usable VID */
	PVS_NONE,    /* manual PVID off: no rule */
	PVS_MANY,    /* manual PVID off: n different VIDs */
	PVS_BAD,     /* manual PVID off: one VID, not usable (vid; -1 none) */
	PVS_UNREAD   /* the dump was not read whole, and shows no manual rule */
};

struct pv_scan {
	int kind;
	int vid;  /* PVS_MANUAL, PVS_ONE, PVS_BAD: the VID */
	int rule; /* the rule it is in, -1 none */
	int n;    /* PVS_MANY: the number of different VIDs */
};

/* The PON VID rule r sends: its C-VID action's VID, else (the tag goes
 * as is) its filter C-VID; -1 none (untagged as is). */
int pv_rule_vid(const struct l2rule *r);
/* Whether v can be the PVID: 1..4094, not mgmt (management.vlan) and
 * none of the reserved ones (mgmt_vlan_reserved()). */
int pv_usable(int v, int mgmt);
/* A scan (r, n as l2_scan_end gives them, whole as l2_scan_set) made
 * while omci_app's manual PVID was cur (0 off). */
void pv_classify(const struct l2rule *r, int n, int whole, int cur, int mgmt, struct pv_scan *s);

enum { PH_RUN, PH_LEARN, PH_APPLY, PH_STOP };
enum {
	PVST_WAIT,       /* no scan yet */
	PVST_OK,         /* the manual rule is there */
	PVST_CHECK,      /* learning: manual PVID off */
	PVST_APPLY,      /* a VID set, not checked yet */
	PVST_MISMATCH,   /* pinned; the OLT's rule gives olt */
	PVST_UNRESOLVED, /* the OLT gives no usable single VID */
	PVST_NOTAPPLIED, /* the VID set did not take effect */
	PVST_GONE        /* the manual rule is missing; a cycle is not due yet */
};
/* The events (ymodEventVlan): */
enum {
	PVE_NONE,
	PVE_LEARNED,    /* the OLT's VID, new to odi */
	PVE_MISMATCH,   /* a fault, as the next two are */
	PVE_UNRESOLVED,
	PVE_NOTAPPLIED,
	PVE_INEFFECT,   /* a VID learned in place of another has its rule */
	PVE_WAITING     /* a fault: a learning cycle is due, and must wait */
};
/* What a change of omci_app's manual PVID waits for (blocked): */
enum { PVB_NONE, PVB_FW, PVB_MAC }; /* a firmware trial's guard, a MAC trial */
/* What pv_step asks for: */
enum { PVA_NONE, PVA_OFF, PVA_SET };

struct pvid {
	int pinned;  /* vlan.vid; 0: from the OLT */
	int cur;     /* omci_app's manual PVID now; 0 off */
	int known;   /* the VID to use: pinned, else the OLT's last; 0 none */
	int olt;     /* the OLT's VID as seen this boot; 0 not yet */
	int rule;    /* the rule olt was seen in; -1 none */
	int phase;   /* PH_* */
	int status;  /* PVST_* */
	int why;     /* PVST_UNRESOLVED: the scan's kind; PVS_MANUAL none */
	int why_vid; /* ... its vid (PVS_BAD) or n (PVS_MANY) */
	int missing; /* scans in a row without the rule wanted */
	int blocked; /* the last step wanted a change it could not make: PVB_* */
	long long cycle_at; /* the last learning cycle started; -1 none */
	int event;   /* the last step's PVE_* */
	int ev_from; /* PVE_LEARNED, PVE_INEFFECT: the VID before; 0 none */
	int ev_olt;  /* the OLT's VID the last mismatch event named */
	int fault;   /* the PVE_* fault that holds, until the VID is right again */
	int unsure;  /* a changed VID not yet seen in effect: the VID before; 0 none */
	int seen;    /* the OLT's VID last known (from an earlier boot too); 0 none */
	unsigned changes; /* times the OLT's VID became another one */
};

/* pinned: vlan.vid; known: what omci_app was started with. */
void pv_init(struct pvid *p, int pinned, int known);
/* A finished scan at now (s; the daemon's pass). blocked: PVB_*, no
 * change to omci_app allowed.
 * Returns PVA_OFF (turn the manual PVID off), PVA_SET (set it to
 * p->cur) or PVA_NONE; p->event the event to report. */
int pv_step(struct pvid *p, const struct pv_scan *s, int blocked, long long now);
/* omci_app was started again, with the manual PVID at vid. */
void pv_restarted(struct pvid *p, int vid);

/* odi.pvid: the OLT's VID last seen; 0 when there is none. */
int pv_load(void);
/* Keep v; 0 (unchanged too), or -1 (errno set). */
int pv_save(int v);
/* What omci_app starts with in vlan.mode pvid: vlan.vid, else odi.pvid;
 * 0 means the manual PVID off. 0 in any other mode. */
int pv_boot_vid(const struct cfg *c);

/* The state for odi show status (run file), written when it changed:
 * 1 when it did. */
int pv_publish(const struct pvid *p);
/* The run file; -1 when there is none. */
int pv_read(struct pvid *p);
/* Why the OLT gives no usable VID (PVE_UNRESOLVED). */
void pv_why(const struct pvid *p, char *b, size_t cap);
/* One line, without the newline: "vid 66 (from the OLT, rule 128)". */
void pv_text(const struct pvid *p, char *b, size_t cap);
/* lead and that line, in vlan.mode pvid (c NULL: when the run file is
 * there); before odi daemon's first scan, what the boot started with. */
void pv_line(const struct cfg *c, const char *lead, FILE *out);

#endif
