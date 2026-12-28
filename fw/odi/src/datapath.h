/* The datapath: the forwarding engine between the PON, the host port and
 * the CPU, which differs between stick models. Shared code starts it, sets
 * management and the learning limit in it and shows its state only through
 * this header; dp_<MODEL_DATAPATH>.c and dp_<MODEL_DATAPATH>_*.c
 * (fw/models/<model>/model.conf) implement all of it, and the engine's own
 * calls and files are named nowhere else (make boundary). What else differs between models is the board's (board.h).
 *
 * As a board, a datapath decides how a setting is carried out, never
 * whether it is valid: the config code does not include this header
 * (tools/test-models.sh).
 *
 * The functions print what failed on their FILE * and carry on; those
 * odi init calls return the number of failures it counts. */
#ifndef ODI_DATAPATH_H
#define ODI_DATAPATH_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include "cfg.h"
#include "hw.h"

/* ---- odi init, in the order it runs them ---- */

/* A step of its own: what the engine needs before its kernel module, and
 * storm control (apply_storm) at the point stock sets it. macp: br0's MAC
 * as it will be; NULL: the kernel's. */
int dp_engine_start(const struct hw *h, const struct cfg *c, const unsigned char *macp, FILE *o);
/* A step of its own, as the laser chip's setup may come between the two
 * (board.h): the kernel modules. safe: safe mode, with the stock ones only. */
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
/* ODI_DP_MGMT_REFUSED (the Makefile): an engine that may refuse a rule to the
 * CPU, and whose management may work without it. dp_mgmt_start then says so
 * and counts no failure, and dp_mgmt_check, which tries again, returns this
 * while nothing else is wrong. */
#ifdef ODI_DP_MGMT_REFUSED
#define DP_MGMT_REFUSED (-2)
#endif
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
/* 1: the LAN port stays a member of a VLAN that the OLT moved it from, and that
 * matters, until a reboot; 0: nothing of it is left. */
int dp_vlan_stays(void);
/* ODI_DP_STORM_CHECK (the Makefile): an engine that clears odi's storm
 * meters itself. They are written again, whatever
 * switch.enforce_storm_control says: 0 they are as c has them, 1 written
 * again, -1 not read or not written. */
#ifdef ODI_DP_STORM_CHECK
int dp_storm_check(const struct hw *h, const struct cfg *c, FILE *o);
#endif
/* ODI_DP_PORT_CHECK (the Makefile): an engine that lets the OLT turn the
 * host port off. Reads alone: 0 in order, or pon.link_drop has it off; what
 * is wrong with it, for port_on() (apply.h) to put right; -1 not read. */
#ifdef ODI_DP_PORT_CHECK
enum {
	DP_PORT_NOLINK = 1, /* on, but its MAC is forced without a link */
	DP_PORT_OFF = 2
};
int dp_port_check(const struct hw *h, FILE *o);
#endif

/* ---- output (show.h has the helpers the shared part uses too) ---- */

/* odi show status: the "mac table" line, the limit in force. */
void dp_mac_table_line(const struct hw_ro *h, FILE *out);
/* odi probe calls it at each of these points for the engine's own gets, in
 * probe_call's form; a point the engine has nothing for prints nothing. */
enum dp_probe_at {
	DP_PROBE_LEARN, /* after the switch's learning limit and ageing */
	DP_PROBE_CALLS, /* after the switch's storm control */
	DP_PROBE_PORT,  /* after br0's port (pin_port_status) */
	DP_PROBE_SETUP, /* after dp_state and the switch's ACLs */
};
void dp_probe(const struct hw_ro *h, enum dp_probe_at at, int verbose, FILE *out);
/* What decides whether a frame for br0 gets to the CPU, one compact line
 * each (probe_bridge, show.h). */
void dp_state(const struct hw_ro *h, FILE *out);

#ifdef ODI_DEBUG
/* ---- the debug image ---- */

/* 1: odi-debug/ holds the file that keeps the engine off, so odi init
 * did not set it up and nothing may be asked of it. */
int dp_dbg_off(void);
/* 1 if the engine keeps its LAN interface in a VLAN of its own, which the
 * ladder's steps 4 and 5 put back; 0: it has none, and they do nothing. */
int dp_dbg_lan_vlan(void);
/* The ladder's rule: frames from the LAN port to mac go to the CPU, ahead
 * of every other rule. add: 0 and its id, or -1 and why in err. present: 1
 * if the rule at id is it. del: 0, or -1 and why. */
int dp_dbg_rule_add(const struct hw *h, const unsigned char mac[6], int32_t *id, char *err,
		    size_t cap);
int dp_dbg_rule_present(const struct hw *h, int32_t id, const unsigned char mac[6]);
int dp_dbg_rule_del(const struct hw *h, int32_t id, char *err, size_t cap);
/* A share meter as the engine sets it; 0 or the call's error. */
int dp_dbg_meter_get(const struct hw *h, uint32_t i, uint32_t *rate, uint32_t *ifg);
int dp_dbg_meter_set(const struct hw *h, uint32_t i, uint32_t rate, uint32_t ifg);
/* odi debug-probe pon: the engine's VLAN table, and its view of the first
 * n share meters, each after the switch's own, as runs (dbg.h). */
void dp_dbg_vlans(const struct hw_ro *h, FILE *out);
void dp_dbg_meters(const struct hw_ro *h, uint32_t n, FILE *out);
#endif

#endif
