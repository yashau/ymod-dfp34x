/* What the OLT's VLAN rules expect on the LAN port: a hint for `odi show
 * status` and `odi probe`; it changes nothing.
 *
 * Reading /proc/omci/l2 makes pf_rg print the OMCI L2 service rules to the
 * kernel log (pf_rtl96xx_DumpL2Serv, rg_cf_show): an "Application ID: %d,
 * uniMask: %u, ..." line for each service, then for each of its rules
 * "Index: %d", "direction: Upstream", the filter ("TagVID: %d", "UNI:
 * %d", ...), "Upstream action: " and the actions ("Ctag VID action: %s",
 * "Ctag VID: %d", ...). odi daemon starts a scan and reads the file; logd
 * feeds it every kernel line and does not log those of the scan's own
 * dump; the daemon ends the scan a few seconds later and keeps the
 * upstream rules for the LAN port (UNI 0) in a run file. The line format
 * is a stick's: a rule's "Index: N" line is followed by a "=====" line and
 * only then by its "direction:" and filter lines, so a "=====" line ends
 * nothing; the next "Index:", "Application ID" line, "#####" or "...End."
 * does. */
#ifndef ODI_L2HINT_H
#define ODI_L2HINT_H

#include <stdio.h>

#define L2_MAX 8 /* rules kept; more are counted */

struct l2rule {
	int index;
	int cvid;   /* the C-VID the rule takes from the LAN, -1 untagged */
	int ponvid; /* the C-VID it sends to the PON (an Assign, Copy from
		     * 1st/2nd tag or Assign from internal VID action's "Ctag
		     * VID"), -1 none (Transparent, or no C-tag action) */
};

void l2_scan_start(void);
/* One kernel log line's text (without "<N>" and the time). 1 when it is a
 * line of the dump the scan asked for: not to be logged. 0 for any other
 * line (also one with other text glued to it, or of a second dump), and
 * when no scan is running. Only that dump's rules are read. */
int l2_kmsg(const char *line);
/* End the scan: the upstream rules for the LAN port (at most L2_MAX in r)
 * and their count, or -1 when no scan was running. */
int l2_scan_end(struct l2rule *r);
/* The last scan's rules from the run file (at most L2_MAX in r) and
 * their count, or -1 when there is none; *vid (may be NULL) omci_app's
 * manual PVID the scan was made under, 0 when vlan.mode was not pvid,
 * -1 when it was with the manual PVID off (pvid.h: the OLT's own rule). */
int l2_load(struct l2rule *r, int *vid);
/* Keep a scan's result and vid (as l2_load gives it) in the run file;
 * 0 or -1. */
int l2_save(const struct l2rule *r, int n, int vid);
/* The hint, one line: lead, then what the rules expect. Under vlan.mode
 * auto, when they are a single C-VID translation, the pvid setting that
 * makes an untagged router work; under pvid, the manual rule omci_app
 * made ("upstream untagged UNI 0 -> VID 66 (rule 255)"), and a warning
 * when it is not the one vlan.vid asks for. */
void l2_hint(const char *lead, FILE *out);

#endif
