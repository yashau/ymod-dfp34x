/* Apply planning (what changed, which backends run, what it risks) and
 * the backends that carry it out through struct hw. */
#ifndef ODI_APPLY_H
#define ODI_APPLY_H

#include <stdio.h>

#include "cfg.h"
#include "hw.h"

struct plan {
	int n;
	int keys[REG_MAX];   /* changed keys, registry order */
	int unknown;         /* unknown keys differ */
	unsigned backends;   /* 1u << BK_* */
	int reboot;          /* a reboot-class key changed */
	int confirm;         /* needs --confirm */
	int mac;             /* identity.mac or mac_key changed */
};

void plan_build(const struct cfg *from, const struct cfg *to, struct plan *p);

/* Run the backends for the plan: live calls now; for omci_app only a
 * check that its arguments and files would build (never a restart).
 * Reboot-class keys only take effect from the startup config, which the
 * caller writes. Returns 0, or the number of backends that failed. */
int apply_run(const struct plan *p, const struct cfg *from, const struct cfg *to,
	      const struct hw *hw, FILE *out);

/* Individual backends (exported for tests). 0 or -1. */
/* The switch's 16 shared meters, as odi and OMCI's pf_rg use them:
 * - 15, METER_OMCI: pf_rg's own (platform_db_init: (cpu port % UTP
 *   ports) * 8 + 7); OMCI hands out the others from 0 upward (the OLT's
 *   rate limiters, Dot1RateLimiter's storm meters);
 * - 14, METER_ACL: the DHCPv6 control-packet ACLs' meter (dp_rg.c);
 * - 13 down to 10, METER_STORM_TOP - n: odi's storm control, one per
 *   distinct rate (at most NSTORM).
 * So odi's meters stay clear of each other and of OMCI's while OMCI uses
 * fewer than ten. */
#define METER_OMCI 15
#define METER_ACL 14
#define METER_STORM_TOP 13

int apply_storm(const struct cfg *c, const struct rtio_rw *rt, FILE *out);
#ifdef ODI_DP_STORM_CHECK
/* For dp_storm_check (datapath.h): c's storm meters that read 0, written
 * again. How many, or -1: one not read, or not written (a line after pfx). */
int storm_meters_back(const struct cfg *c, const struct rtio_rw *rt, const char *pfx, FILE *out);
#endif
int apply_maxframe(const struct cfg *c, const struct rtio_rw *rt, FILE *out);
/* host.speed/duplex/flow_control. All auto means the host MAC as odi
 * init found it, which may be forced: a 2IY3 running yMod with every
 * host key auto read state 1, 1000 full, link up. odi init saves that
 * (port_snapshot) before it forces anything, and auto puts it back; with
 * no saved state, auto leaves the MAC alone. While the port is off
 * nothing is written: port_on() does it. */
int apply_port(const struct cfg *c, const struct rtio_rw *rt, FILE *out);
/* Turn the host port on again (ev_port_admin turned it off), with the MAC
 * state apply_port gives c: the kernel's enable alone leaves a forced MAC
 * without a link. */
int port_on(const struct cfg *c, const struct rtio_rw *rt, FILE *out);
/* Save the host MAC's force state and ability to P_HOSTFORCE, once a
 * boot (an existing file is kept: it holds the boot's state). */
int port_snapshot(const struct rtio *ro, FILE *out);
/* Does c force the host port's MAC (a host.speed/duplex/flow_control
 * key not "auto")? */
int port_forced(const struct cfg *c);
/* br0's addresses and gateway; vlan is the management.vlan this boot
 * runs (reboot-class), which to's may not be. */
int apply_mgmt(const struct cfg *from, const struct cfg *to, int vlan, const struct hw *hw,
	       FILE *out);
int apply_sshkeys(const struct cfg *c, FILE *out);
/* system.hostname as the kernel's host name (/proc/sys/kernel/hostname). */
int apply_hostname(const struct cfg *c, const struct hw *hw, FILE *out);
int apply_omci(const struct cfg *c, const struct hw *hw, FILE *out);
/* A check that omci_app's files and arguments build from c; nothing is
 * written: odi init writes them from the startup config at the next
 * boot, and a restart in between uses the running config. */
int apply_omci_next_boot(const struct cfg *c, const struct hw *hw, FILE *out);
/* omci_custom_opt.conf and omci_mib.cfg in /var/config (omci.h); a copy
 * marked DEBUG_MODE non-zero is kept. apply_omci does it first. */
int apply_omci_files(const struct cfg *c, const struct hw *hw, FILE *out);

#ifndef ODI_OMCI_MIB_IMAGE
#define ODI_OMCI_MIB_IMAGE "/etc/omci_mib.cfg"
#endif
#define ODI_HOSTNAME_PROC "/proc/sys/kernel/hostname"

/* Port/type storm enables that differ from what c asks for (OMCI
 * provisioning can change them); -1 if they can't be read. */
int storm_drift(const struct cfg *c, const struct rtio *ro);

#endif
