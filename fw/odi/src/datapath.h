/* The datapath: the forwarding engine between the PON, the host port and
 * the CPU, which differs between stick models. Shared code starts it, and
 * sets management and the learning limit in it, only through this header;
 * dp_<MODEL_DATAPATH>.c (fw/models/<model>/model.conf) implements all of
 * it. What else differs between models is the board's (board.h).
 *
 * As a board, a datapath decides how a setting is carried out, never
 * whether it is valid: the config code does not include this header
 * (tools/test-models.sh).
 *
 * The functions print what failed on their FILE * and carry on; those
 * odi init calls return the number of failures it counts. */
#ifndef ODI_DATAPATH_H
#define ODI_DATAPATH_H

#include <stdio.h>

#include "cfg.h"
#include "hw.h"

/* ---- odi init, in the order it runs them ---- */

/* The start of a step: what the engine needs before its kernel module, and
 * storm control (apply_storm) at the point stock sets it. macp: br0's MAC
 * as it will be; NULL: the kernel's. */
int dp_engine_start(const struct hw *h, const struct cfg *c, const unsigned char *macp, FILE *o);
/* The rest of that step: the kernel modules. safe: safe mode, with the
 * stock ones only. */
int dp_modules_start(const struct hw *h, int safe, FILE *o);
/* br0 is up, without an address: what lets c's management addresses
 * reach the CPU (vlan: management.vlan), and the management trap. */
int dp_mgmt_start(const struct hw *h, const struct cfg *c, int vlan, const unsigned char *macp,
		  FILE *o);
/* Once omci_app runs, stock startup's last switch writes: what becomes of
 * multicast the switch does not know. */
int dp_flood_start(const struct hw *h, FILE *o);

/* ---- while odi runs ---- */

/* odi config apply (and a rollback) of management.address or
 * management.extra_addresses: what dp_mgmt_start set for the old addresses
 * goes, c's comes (management.address on vlan, the management.vlan this
 * boot runs), and the host port is as before. Lines start with pfx;
 * returns the number of steps that failed. */
int dp_mgmt_change(const struct hw *h, const struct cfg *c, int vlan, const char *pfx, FILE *o);
/* The management trap: frames from the LAN port to br0's MAC go to the
 * CPU, whatever the OLT's rules do. Added again when it is gone, as is
 * anything else for management that OMCI undoes in this engine: 0 it is
 * there (or off), 1 added again, -1 br0's MAC unknown or the add
 * failed. dp_mgmt_present() (the debug build's ladder) only looks: 1
 * there, 0 not, -1 off or br0's MAC unknown. */
int dp_mgmt_check(const struct hw *h, FILE *o);
#ifdef ODI_DEBUG
int dp_mgmt_present(const struct hw *h);
#endif
/* switch.learning_limit on the LAN port. from NULL (boot): set only a
 * limit; otherwise only when it differs from `from`, and back at 0 it is
 * none. 0 or -1. */
int dp_learn_apply(const struct cfg *from, const struct cfg *to, const struct rtio_rw *rt, FILE *out);
/* 1 if c sets switch.learning_limit and the LAN port's is not it (OMCI
 * can change it), else 0; -1 if it can't be read.
 * dp_learn_apply(cfg_defaults(), c, ...) sets it again. */
int dp_learn_drift(const struct cfg *c, const struct rtio *ro);
/* ODI_DP_STORM_CHECK (the Makefile): an engine that clears odi's storm
 * meters itself. They are written again, whatever
 * switch.enforce_storm_control says: 0 they are as c has them, 1 written
 * again, -1 not read or not written. */
#ifdef ODI_DP_STORM_CHECK
int dp_storm_check(const struct hw *h, const struct cfg *c, FILE *o);
#endif
/* ODI_DP_PORT_CHECK (the Makefile): an engine that lets the OLT turn the
 * host port off. On again, unless pon.link_drop has it off: 0, or 1 when the
 * MAC's force has lost the link, which apply_port() puts back; -1 not read
 * or not turned on. */
#ifdef ODI_DP_PORT_CHECK
int dp_port_check(const struct hw *h, FILE *o);
#endif

#endif
