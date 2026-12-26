/* The board: what differs between stick models in odi's hardware work.
 * Everything else in src/ is shared by every stick and reaches the board
 * only through this header; board_<MODEL_BOARD>.c (fw/models/<model>/
 * model.conf) implements all of it.
 *
 * A board decides how a setting is carried out, never whether it is valid:
 * one odi.toml is good on every model, so the config code (cfg.c, reg.c and
 * what else checks values) does not include this header
 * (tools/test-models.sh).
 *
 * The functions print what failed on their FILE * and carry on; those
 * odi init calls return the number of failures it counts. */
#ifndef ODI_BOARD_H
#define ODI_BOARD_H

#include <stdio.h>

#include "cfg.h"
#include "hw.h"

/* ---- the host SerDes and EEPROM ---- */

/* Put the host SerDes in LAN_SDS_MODE mode, with all the mode needs
 * besides. search: host.sds_mode = auto, where any mode may follow any
 * other: also undo what the kernel leaves of the one before. Every write
 * is made even when one fails. Returns the number that failed and says
 * which into err (empty if none). */
int sds_mode_set(const struct hw *h, int mode, int search, char *err, size_t cap);
/* odi init, a step of its own once the laser driver and the kernel
 * modules are up: the EEPROM and DDM the host reads. */
int board_sfp_start(const struct hw *h, FILE *o);
/* odi show optics: the vendor and part lines, as the host reads them,
 * labels w wide. */
void board_host_eeprom_lines(const struct hw_ro *h, int w, FILE *out);

/* ---- odi init's steps, in the order it runs them ---- */

/* A step of its own: the forwarding engine's init, with storm control
 * (apply_storm) at the point stock sets it. macp: br0's MAC as it will be;
 * NULL: the kernel's. */
int board_rg(const struct hw *h, const struct cfg *c, const unsigned char *macp, FILE *o);
/* The laser chip's setup, a step of its own, done as the model's stock
 * firmware does it and at the same point: odi init comes by each of these,
 * and the board acts at one. board_laser_at: whether that is at. What goes
 * wrong is logged, not counted: stock goes on too. */
enum laser_point {
	LASER_BEFORE_MODULES, /* board_rg is done, board_drivers is not */
	LASER_AFTER_OMCI      /* omci_app has started; before the laser pins */
};
int board_laser_at(enum laser_point at);
void board_laser_driver(const struct hw *h, enum laser_point at, FILE *o);
/* A step of its own: the kernel modules. safe: safe mode, with the stock ones only. */
int board_drivers(const struct hw *h, int safe, FILE *o);
/* br0 is up, without an address: what lets c's management addresses
 * reach the CPU (vlan: management.vlan), and the management trap. */
int board_mgmt(const struct hw *h, const struct cfg *c, int vlan, const unsigned char *macp, FILE *o);
/* Stock startup's writes once omci_app runs. The first two are steps of
 * their own; without the laser pins the PON may stay short of O5. */
int board_pon_led(const struct hw *h, FILE *o);
int board_laser_pins(const struct hw *h, FILE *o);
int board_switch_last(const struct hw *h, FILE *o);

/* ---- management and the switch, while odi runs ---- */

/* odi config apply (and a rollback) of management.address or
 * management.extra_addresses: what board_mgmt set for the old addresses
 * goes, c's comes (management.address on vlan, the management.vlan this
 * boot runs), and the host port is as before. Lines start with pfx;
 * returns the number of steps that failed. */
int board_lan_apply(const struct hw *h, const struct cfg *c, int vlan, const char *pfx, FILE *o);
/* The management trap: frames from the LAN port to br0's MAC go to the
 * CPU, whatever the OLT's rules do. Added again when it is gone: 0 it is
 * there (or off), 1 added again, -1 br0's MAC unknown or the add
 * failed. mgmt_trap_present() (the debug build's ladder) only looks: 1
 * there, 0 not, -1 off or br0's MAC unknown. */
int mgmt_trap_check(const struct hw *h, FILE *o);
#ifdef ODI_DEBUG
int mgmt_trap_present(const struct hw *h);
#endif
/* switch.learning_limit on the LAN port. from NULL (boot): set only a
 * limit; otherwise only when it differs from `from`, and back at 0 it is
 * none. 0 or -1. */
int apply_l2(const struct cfg *from, const struct cfg *to, const struct rtio_rw *rt, FILE *out);
/* 1 if c sets switch.learning_limit and the LAN port's is not it (OMCI
 * can change it), else 0; -1 if it can't be read. apply_l2(cfg_defaults(),
 * c, ...) sets it again. */
int l2_drift(const struct cfg *c, const struct rtio *ro);

/* ---- the patched vendor files (docs/models/dfp-34x-2iy3/patches.md) ---- */

/* Before omci_app starts (not in safe mode): the patched copies of its
 * files that c wants mounted, and no others. Changes are logged on o
 * after pfx. The number that failed. */
int board_omci_patches(const struct cfg *c, const struct hw *h, const char *pfx, FILE *o);
/* Which run patched and which stock, a line each: odi show status with
 * its running config c, odi probe with c NULL. */
void board_patch_lines(const struct hw_ro *h, const struct cfg *c, FILE *out);

#endif
