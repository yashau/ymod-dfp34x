/* What odi daemon watches for the list of what is not simply fine
 * (attn.h): settings and images that wait for a boot, trials, odi init's
 * failures, safe mode, the clock, the log's targets, VLANs left behind.
 * What another part of the daemon knows (PON, omci_app, VLAN faults,
 * ports) that part reports itself. Nothing here changes anything but
 * odi's own notes. */
#ifndef ODI_ATTND_H
#define ODI_ATTND_H

#include "clock.h"
#include "confirm.h"
#include "hw.h"
#include "logd.h"
#include "sntp.h"

/* At the daemon's start, after agent_start(). */
void attnd_start(const struct hw *h);
/* Each pass, before agent_pass(). s: the confirm state, NULL when a
 * command holds the lock: then what it may be writing is not read. */
void attnd_pass(const struct hw *h, int pass, const struct cstate *s, const struct logd *l,
		const struct sntpc *n);
/* The OLT's rules gave the LAN port VLAN from, seen this boot, and now
 * give to instead (0: none, or several). */
void attnd_moved(int from, int to);
/* VLAN v is in the OLT's rules (again). */
void attnd_used(int v);

/* The items about the banks (image, trial, trialFailed) as the U-Boot
 * environment and the markers have them now. For a command that shows the
 * daemon's list: after odi system firmware has changed a bank variable, the
 * list is behind until the daemon's next passes. */
void attnd_banks(const struct hw_ro *h);

/* Two of attnd_pass's items, for the tests too. The clock at now
 * (monotonic s; the daemon runs since from), and the log's targets at ms
 * (monotonic ms). */
void attnd_clock(const struct sntpc *n, const struct tstate *t, long long from, long long now);
void attnd_log(const struct logd *l, long long ms);

#endif
